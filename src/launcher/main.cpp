// CoOpEvolvedHost: launcher del host.
// Manda los mandos de los jugadores 2-4 al mod del juego y muestra el panel del host.

#include "audio_capture.h"
#include "game_install.h"
#include "log.h"
#include "net_server.h"
#include "pads.h"

#include "../common/ini_utf16.h"
#include "../common/lang.h"
#include "../common/ui_armor_color.h"
#include "../common/ui_halo.h"
#include "../common/ui_mode.h"
#include "../common/ui_skin.h"
#include "../common/ui_style.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <d3d11.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

constexpr wchar_t k_title[] = L"Halo: Co Op Evolved - Host";
constexpr wchar_t k_mcc_exe[] = L"MCC-Win64-Shipping.exe";
constexpr wchar_t k_mcc_steam_url[] = L"steam://rungameid/976730";

// ---------------------------------------------------------------- configuración (coopevolved-host.ini)

struct HostSettings {
    Lang lang = Lang::en;
    char nickname[proto::k_nickname_size] = {};
    bool name_tags = true;
    int fov = 70;
    int fps = 60;
    uint32_t armor_color = 0;  // jugador 1, ArmorRgb
    int skin = 0;         // jugador 1, índice en k_skins
    bool p1_fullscreen = false;
    bool full_cinematics = true;
    bool hide_subtitles = false;  // los subtítulos de MCC cruzan toda la pantalla dividida: los amigos los ven cortados
    bool copy_subtitles = true;   // la línea de subtítulos se copia en la parte de cada jugador
    bool p1_subtitles = true;     // esa copia también en la parte del jugador 1 (se ve con F6); solo en el menú F2
    bool friends_teleport = false;  // los amigos pueden usar "Ir junto a" en su menú F2 (el host siempre puede)
    bool friendly_fire[4] = {true, true, true, true};  // jugadores 1..4: false si no puede herir a los otros
};
HostSettings g_settings;

std::wstring ini_path() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring folder = path;
    folder = folder.substr(0, folder.find_last_of(L"\\/") + 1);
    std::wstring p = folder + L"coopevolved-host.ini";
    // Antes el proyecto se llamaba HaloCoop: se conservan los datos guardados.
    if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES)
        MoveFileW((folder + L"halocoop-host.ini").c_str(), p.c_str());
    return p;
}

void settings_load() {
    std::wstring ini = ini_path();
    g_settings.lang = GetPrivateProfileIntW(L"host", L"lang", 0, ini.c_str()) == 1 ? Lang::es : Lang::en;
    wchar_t name[proto::k_nickname_size] = {};
    GetPrivateProfileStringW(L"host", L"nickname", L"", name, proto::k_nickname_size, ini.c_str());
    WideCharToMultiByte(CP_UTF8, 0, name, -1, g_settings.nickname, sizeof(g_settings.nickname), nullptr, nullptr);
    // Un nombre editado a mano en el .ini que no entra deja el búfer lleno y sin el '\0' final.
    g_settings.nickname[sizeof(g_settings.nickname) - 1] = '\0';
    g_settings.name_tags = GetPrivateProfileIntW(L"host", L"name_tags", 1, ini.c_str()) != 0;
    g_settings.fov = GetPrivateProfileIntW(L"host", L"fov", 70, ini.c_str());
    if (g_settings.fov < 40 || g_settings.fov > 150) g_settings.fov = 70;
    g_settings.fps = GetPrivateProfileIntW(L"host", L"fps", 60, ini.c_str());
    bool valid_fps = false;
    for (int fps : proto::k_fps_options) valid_fps |= fps == g_settings.fps;
    if (!valid_fps) g_settings.fps = 60;
    // "armor" = ArmorRgb en hexadecimal; las versiones anteriores guardaban "armor_color" = índice en la lista.
    wchar_t armor[16] = {};
    GetPrivateProfileStringW(L"host", L"armor", L"", armor, 16, ini.c_str());
    if (armor[0])
        g_settings.armor_color = armor_sanitize(uint32_t(wcstoul(armor, nullptr, 16)));
    else
        g_settings.armor_color = armor_preset(GetPrivateProfileIntW(L"host", L"armor_color", 0, ini.c_str()));
    g_settings.skin = GetPrivateProfileIntW(L"host", L"skin", 0, ini.c_str());
    if (g_settings.skin < 0 || g_settings.skin >= k_skin_count) g_settings.skin = 0;
    g_settings.p1_fullscreen = GetPrivateProfileIntW(L"host", L"p1_fullscreen", 0, ini.c_str()) != 0;
    g_settings.full_cinematics = GetPrivateProfileIntW(L"host", L"full_cinematics", 1, ini.c_str()) != 0;
    g_settings.hide_subtitles = GetPrivateProfileIntW(L"host", L"hide_subtitles", 0, ini.c_str()) != 0;
    g_settings.copy_subtitles = GetPrivateProfileIntW(L"host", L"copy_subtitles", 1, ini.c_str()) != 0;
    g_settings.p1_subtitles = GetPrivateProfileIntW(L"host", L"p1_subtitles", 1, ini.c_str()) != 0;
    g_settings.friends_teleport = GetPrivateProfileIntW(L"host", L"friends_teleport", 0, ini.c_str()) != 0;
    for (int p = 0; p < 4; ++p)
        g_settings.friendly_fire[p] =
            GetPrivateProfileIntW(L"host", (L"friendly_fire_" + std::to_wstring(p + 1)).c_str(), 1, ini.c_str()) != 0;
    g_lang = g_settings.lang;
}

void settings_save() {
    std::wstring ini = ini_path();
    // Antes de escribir: en un .ini sin la marca de UTF-16, un nombre con letras de otro alfabeto se guarda como "?".
    ini_make_utf16(ini);
    wchar_t name[proto::k_nickname_size] = {};
    MultiByteToWideChar(CP_UTF8, 0, g_settings.nickname, -1, name, proto::k_nickname_size);
    WritePrivateProfileStringW(L"host", L"lang", g_settings.lang == Lang::es ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"host", L"nickname", name, ini.c_str());
    WritePrivateProfileStringW(L"host", L"name_tags", g_settings.name_tags ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"host", L"fov", std::to_wstring(g_settings.fov).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"host", L"fps", std::to_wstring(g_settings.fps).c_str(), ini.c_str());
    wchar_t armor[16];
    swprintf(armor, 16, L"%08X", g_settings.armor_color);
    WritePrivateProfileStringW(L"host", L"armor", armor, ini.c_str());
    WritePrivateProfileStringW(L"host", L"armor_color", nullptr, ini.c_str());
    WritePrivateProfileStringW(L"host", L"skin", std::to_wstring(g_settings.skin).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"host", L"p1_fullscreen", g_settings.p1_fullscreen ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"host", L"full_cinematics", g_settings.full_cinematics ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"host", L"hide_subtitles", g_settings.hide_subtitles ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"host", L"copy_subtitles", g_settings.copy_subtitles ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"host", L"p1_subtitles", g_settings.p1_subtitles ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"host", L"friends_teleport", g_settings.friends_teleport ? L"1" : L"0", ini.c_str());
    for (int p = 0; p < 4; ++p)
        WritePrivateProfileStringW(L"host", (L"friendly_fire_" + std::to_wstring(p + 1)).c_str(),
                                   g_settings.friendly_fire[p] ? L"1" : L"0", ini.c_str());
}

void apply_host_options() {
    HostOptions options;
    options.enabled = g_settings.name_tags;
    options.fov = g_settings.fov;
    memcpy(options.host_name, g_settings.nickname, sizeof(options.host_name));
    options.host_armor_color = g_settings.armor_color;
    options.host_skin = g_settings.skin;
    options.p1_fullscreen = g_settings.p1_fullscreen;
    options.full_cinematics = g_settings.full_cinematics;
    options.hide_subtitles = g_settings.hide_subtitles;
    options.copy_subtitles = g_settings.copy_subtitles;
    options.p1_subtitles = g_settings.p1_subtitles;
    options.friends_teleport = g_settings.friends_teleport;
    memcpy(options.friendly_fire, g_settings.friendly_fire, sizeof(options.friendly_fire));
    options.lang = g_settings.lang == Lang::es ? 1 : 0;
    net_server_set_host_options(options);
}

// Cambios hechos en el menú F2 dentro del juego: se guardan como si se hubieran hecho en el panel.
void apply_host_menu() {
    proto::HostMenu menu;
    proto::HostRules rules;
    proto::FriendlyFire fire;
    bool menu_changed = net_server_take_host_menu(menu), rules_changed = net_server_take_host_rules(rules),
         fire_changed = net_server_take_friendly_fire(fire);
    if (!menu_changed && !rules_changed && !fire_changed) return;
    if (menu_changed) {
        g_settings.armor_color = armor_sanitize(menu.armor_color);
        g_settings.skin = menu.skin < k_skin_count ? menu.skin : 0;
        g_settings.p1_subtitles = menu.p1_subtitles != 0;
        g_settings.name_tags = menu.name_tags != 0;
        g_settings.full_cinematics = menu.full_cinematics != 0;
        g_settings.hide_subtitles = menu.hide_subtitles != 0;
        g_settings.copy_subtitles = menu.copy_subtitles != 0;
    }
    if (rules_changed) g_settings.friends_teleport = rules.friends_teleport != 0;
    if (fire_changed)
        for (int p = 0; p < 4; ++p) g_settings.friendly_fire[p] = !(fire.off & (1 << p));
    apply_host_options();
    settings_save();
}

// ---------------------------------------------------------------- MCC, Radmin y el mod

std::wstring g_binaries_dir;  // carpeta mcc\binaries\win64 del juego
// Ya hay otro host abierto en este PC: esta ventana se muestra pero no hace nada (dos crearían 6 mandos y se
// pelearían el puerto). Se puede pasar a "Unirse" desde el selector de modo.
bool g_inactive = false;

std::string find_radmin_ip() {
    ULONG size = 32 * 1024;
    std::string buffer(size, '\0');
    auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                             nullptr, adapters, &size) != NO_ERROR)
        return "";
    for (auto* a = adapters; a; a = a->Next) {
        if (!wcsstr(a->Description, L"Radmin") || a->OperStatus != IfOperStatusUp || !a->FirstUnicastAddress)
            continue;
        auto* sin = reinterpret_cast<sockaddr_in*>(a->FirstUnicastAddress->Address.lpSockaddr);
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &sin->sin_addr, ip, INET_ADDRSTRLEN);
        return ip;
    }
    return "";
}

DWORD find_mcc_pid() {
    DWORD pid = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, k_mcc_exe) != 0) continue;
        // Un MCC colgado que ya no tiene ventana no cuenta como abierto.
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        DWORD code = 0;
        bool alive = process && GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
        if (process) CloseHandle(process);
        if (alive) {
            pid = entry.th32ProcessID;
            break;
        }
    }
    CloseHandle(snapshot);
    return pid;
}

struct WindowSearch {
    DWORD pid;
    HWND best;
    long best_area;
};

BOOL CALLBACK find_largest_window(HWND hwnd, LPARAM param) {
    auto* search = reinterpret_cast<WindowSearch*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
    RECT rect;
    GetWindowRect(hwnd, &rect);
    long area = (rect.right - rect.left) * (rect.bottom - rect.top);
    if (area > search->best_area) {
        search->best = hwnd;
        search->best_area = area;
    }
    return TRUE;
}

HWND find_mcc_window() {
    WindowSearch search{find_mcc_pid(), nullptr, 0};
    if (!search.pid) return nullptr;
    EnumWindows(find_largest_window, reinterpret_cast<LPARAM>(&search));
    return search.best;
}

// MCC ignora los mandos cuando su ventana no está en primer plano.
void focus_mcc() {
    if (HWND mcc = find_mcc_window()) {
        if (IsIconic(mcc)) ShowWindow(mcc, SW_RESTORE);
        SetForegroundWindow(mcc);
    }
}

// Estado que se revisa una vez por segundo (buscar procesos y adaptadores es lento para hacerlo en cada cuadro).
struct Status {
    bool mcc_open = false;
    ModState mod = ModState::game_not_found;
    std::string radmin_ip;
    bool video_ok = false;
    proto::VideoStatus video;
    bool audio = false;
    PlayerInfo players[k_remote_players];
};
Status g_status;

void refresh_status() {
    static ULONGLONG last = 0, last_ip = 0;
    ULONGLONG now = GetTickCount64();
    if (last && now - last < 1000) return;
    last = now;
    g_status.mcc_open = find_mcc_window() != nullptr;
    g_status.mod = game_mod_state(g_binaries_dir);
    g_status.video_ok = net_server_video_status(g_status.video);
    g_status.audio = audio_capture_active();
    for (int i = 0; i < k_remote_players; ++i) g_status.players[i] = net_server_player(i + k_first_remote_player);
    if (!last_ip || now - last_ip > 5000) {
        last_ip = now;
        g_status.radmin_ip = find_radmin_ip();
    }
}

// ---------------------------------------------------------------- panel

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swap_chain = nullptr;
ID3D11RenderTargetView* g_target = nullptr;
HWND g_window = nullptr;
ImFont* g_big_font = nullptr;
constexpr UINT_PTR k_menu_timer = 1;  // temporizador de la ventana: ver WM_TIMER en window_proc

// Si no se puede (el dispositivo de video se perdió), g_target queda en nullptr y no se dibuja.
void create_target() {
    ID3D11Texture2D* back = nullptr;
    if (!g_device || !g_swap_chain || FAILED(g_swap_chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return;
    g_device->CreateRenderTargetView(back, nullptr, &g_target);
    back->Release();
}

// Suelta todo lo de Direct3D y deja los punteros en nullptr: WM_SIZE y run_panel los revisan antes de usarlos.
void release_device() {
    // Direct3D destruye con retraso lo que se suelta, y el swap chain es FLIP_DISCARD: mientras el viejo siga vivo,
    // crear otro para la misma ventana puede fallar con E_ACCESSDENIED. ClearState y Flush lo destruyen ya.
    if (g_context) g_context->ClearState();
    if (g_target) g_target->Release();
    g_target = nullptr;
    if (g_swap_chain) g_swap_chain->Release();
    g_swap_chain = nullptr;
    if (g_context) {
        g_context->Flush();
        g_context->Release();
    }
    g_context = nullptr;
    if (g_device) g_device->Release();
    g_device = nullptr;
}

bool create_device(HWND hwnd) {
    // GPU por defecto (en laptops, la integrada): el panel no le quita nada a la GPU del juego.
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &desc, &g_swap_chain, &g_device, nullptr, &g_context);
    if (FAILED(hr))  // sin GPU utilizable: render por software
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                           &desc, &g_swap_chain, &g_device, nullptr, &g_context);
    if (FAILED(hr)) {
        release_device();  // por si quedó algo a medio crear
        return false;
    }
    create_target();
    return true;
}

// El dispositivo de video dejó de servir: el controlador se reinició o se actualizó, o se quitó la GPU. Antes el
// panel quedaba muerto hasta reiniciar el programa. Se suelta todo lo que dependía de él (también lo de ImGui y las
// imágenes de la interfaz) y run_panel crea otro.
void lose_device() {
    log_write("Panel: se perdió el dispositivo de video (0x%08lX)",
              static_cast<unsigned long>(g_device->GetDeviceRemovedReason()));
    ui_halo_release();
    ImGui_ImplDX11_Shutdown();
    release_device();
}

// Vuelve a crear el dispositivo y lo que depende de él. false: todavía no se puede (run_panel reintenta).
bool restore_device() {
    if (!create_device(g_window)) return false;
    ImGui_ImplDX11_Init(g_device, g_context);  // la textura de las fuentes la rehace solo en el próximo cuadro
    ui_halo_init(g_device);
    // Lo que se pulsó sobre el panel mientras no se dibujaba no se ejecuta ahora todo junto.
    ImGuiIO& io = ImGui::GetIO();
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
    log_write("Panel: dispositivo de video creado de nuevo");
    return true;
}

// Punto de color + texto, para los estados.
void status_dot(const ImVec4& color, const char* text) {
    ui_halo_status(color, text);
}

// Lo que viene sigue en la misma fila si entra (ancho 'width'); si no, pasa a la de abajo.
void flow(float width, float spacing) {
    ImGui::SameLine(0, spacing);
    if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
}

void flow_status(const ImVec4& color, const char* text) {
    flow(18 + ImGui::CalcTextSize(text).x, 18);  // 18: el punto y su separación (ver ui_halo_status)
    status_dot(color, text);
}

float checkbox_width(const char* label) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
}

// Otra casilla en la fila de las anteriores, si entra.
bool flow_checkbox(const char* label, bool* value) {
    flow(checkbox_width(label), 36);
    return ImGui::Checkbox(label, value);
}

// Texto gris que sigue en la fila, si entra.
void flow_text(const ImVec4& color, const char* text) {
    flow(ImGui::CalcTextSize(text).x, ImGui::GetStyle().ItemSpacing.x);
    ImGui::TextColored(color, "%s", text);
}

float g_card_need = 0;  // alto que necesitó la tarjeta de jugador más alta del último cuadro

// Cerrar el host (o pasarlo a "Unirse") desconecta a los amigos: con MCC abierto se pregunta antes. La segunda
// ventana de host (g_inactive) no atiende a nadie, así que no pregunta.
bool confirm_close() {
    if (g_inactive || !find_mcc_pid()) return true;
    return MessageBoxW(g_window,
                       T(L"MCC is still open. If you close Co Op Evolved, players 2, 3 and 4 disconnect and lose "
                         L"their controllers.\n\nClose anyway?",
                         L"MCC sigue abierto. Si cierras Co Op Evolved, los jugadores 2, 3 y 4 se desconectan y "
                         L"pierden sus mandos.\n\n¿Cerrar de todas formas?"),
                       k_title, MB_YESNO | MB_ICONWARNING) == IDYES;
}

void draw_header() {
    // El logo a la izquierda y las pestañas a la derecha. Si la ventana no da para los dos, el logo se achica; si
    // quedaría demasiado chico, va en su propia fila, encima de las pestañas.
    const float logo_ratio = ui_halo_logo_width(1), row_w = ImGui::GetContentRegionAvail().x;
    const float beside_h = (row_w - ui_mode_tabs_width() - 24) / logo_ratio;
    const bool own_row = beside_h < 24;
    const float logo_h = std::floor(std::min(34.0f, own_row ? row_w / logo_ratio : beside_h));
    float y = ImGui::GetCursorPosY();
    if (!own_row) ImGui::SetCursorPosY(y + (k_tab_h - logo_h) / 2);
    ui_halo_logo(logo_h, k_text);
    if (own_row) y = ImGui::GetCursorPosY();
    // Modo (crear partida / unirse) e idioma, arriba a la derecha.
    ImGui::SetCursorPos(ImVec2(ImGui::GetWindowContentRegionMax().x - ui_mode_tabs_width(), y));
    if (ui_mode_tabs(true, &g_settings.lang, confirm_close)) {
        settings_save();
        apply_host_options();  // el menú F2 dentro del juego usa el mismo idioma
    }
}

void draw_connection_card() {
    ui_halo_panel_begin("##connection", "connection");
    // Todo en una línea, centrado en la altura del botón Copiar.
    const float row_h = 34;
    float row_x = ImGui::GetCursorPosX(), row_y = ImGui::GetCursorPosY();
    auto center = [&](float h) { ImGui::SetCursorPosY(row_y + (row_h - h) / 2); };
    center(22);
    ui_halo_text("radmin_ip", 22, k_text);
    ImGui::SameLine(0, 16);
    if (g_status.radmin_ip.empty()) {
        center(ImGui::GetTextLineHeight());
        ImGui::TextColored(k_red, "%s", T("Radmin VPN is not connected: your friends will not be able to join.",
                                          "Radmin VPN no está conectado: tus amigos no podrán entrar."));
    } else {
        ImGui::PushFont(g_big_font);
        center(ImGui::GetTextLineHeight());
        ImGui::TextUnformatted(g_status.radmin_ip.c_str());
        ImGui::PopFont();
        ImGui::SameLine(0, 14);
        center(row_h);
        if (ui_halo_button("copy", ImVec2(110, row_h), k_blue)) ImGui::SetClipboardText(g_status.radmin_ip.c_str());
        ImGui::SameLine(0, 14);
        char port[96];
        snprintf(port, sizeof(port), T("UDP port %u  ·  give it to your friends", "puerto UDP %u  ·  pásasela a tus amigos"),
                 proto::k_port);
        if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(port).x) {  // no entra: en la línea de abajo
            row_y += row_h;
            ImGui::SetCursorPosX(row_x);
        }
        center(ImGui::GetTextLineHeight());
        ImGui::TextColored(k_muted, "%s", port);
    }
    ImGui::SetCursorPosY(row_y + row_h + ImGui::GetStyle().ItemSpacing.y);

    ImGui::Separator();
    // Estados en una línea (en más, si la ventana es angosta).
    switch (g_status.mod) {
    case ModState::installed: status_dot(k_green, T("Game mod", "Mod del juego")); break;
    case ModState::outdated: status_dot(k_orange, T("Game mod: update it", "Mod del juego: actualízalo")); break;
    case ModState::not_installed: status_dot(k_red, T("Game mod: NOT installed", "Mod del juego: NO instalado")); break;
    case ModState::game_not_found: status_dot(k_red, T("MCC not found in Steam", "No se encontró MCC en Steam")); break;
    case ModState::foreign: status_dot(k_red, T("Game mod: another mod's VERSION.dll", "Mod del juego: VERSION.dll de otro mod")); break;
    }
    flow_status(k_green, T("4 players: built in", "4 jugadores: integrado"));  // los pone el mod del juego
    flow_status(g_status.mcc_open ? k_green : k_muted, g_status.mcc_open ? T("MCC open", "MCC abierto") : T("MCC closed", "MCC cerrado"));
    flow_status(g_status.audio ? k_green : k_muted, g_status.audio ? T("Audio active", "Audio activo") : T("Audio: waiting for MCC", "Audio: esperando a MCC"));

    // Video.
    char video[200];
    ImVec4 video_color = k_muted;
    if (!g_status.video_ok) {
        snprintf(video, sizeof(video), "%s",
                 g_status.mcc_open ? T("Video: the game is not responding (starts ~10 s after MCC opens)",
                                       "Video: el juego no responde (se activa ~10 s después de abrir MCC)")
                                   : T("Video: starts when MCC opens", "Video: se activa al abrir MCC"));
        if (g_status.mcc_open) video_color = k_orange;
    } else if (g_status.video.error != proto::VideoError::none) {
        const char* error = "";
        switch (g_status.video.error) {
        case proto::VideoError::nvenc_failed: error = T("could not start NVENC (see coopevolved-juego.log)", "no se pudo iniciar NVENC (revisa coopevolved-juego.log)"); break;
        case proto::VideoError::no_d3d11_4: error = T("the game does not use D3D11.4", "el juego no usa D3D11.4"); break;
        case proto::VideoError::msaa: error = T("the game uses MSAA antialiasing", "el juego usa antialiasing MSAA"); break;
        default: break;
        }
        snprintf(video, sizeof(video), "Video: %s", error);
        video_color = k_red;
    } else {
        snprintf(video, sizeof(video), T("Video ready  ·  game at %ux%u", "Video listo  ·  juego a %ux%u"),
                 g_status.video.game_width, g_status.video.game_height);
        video_color = k_green;
    }
    flow_status(video_color, video);

    ImGui::Separator();
    const float gap = ImGui::GetStyle().ItemSpacing.x, row_w = ImGui::GetContentRegionAvail().x;
    const ImVec2 button(std::min(230.0f, (row_w - 2 * gap) / 3), 46);
    ImGui::BeginDisabled(g_status.mcc_open);
    if (ui_halo_button("open_mcc", button, k_blue)) {
        log_write("Abriendo MCC desde Steam");
        ShellExecuteW(nullptr, L"open", k_mcc_steam_url, nullptr, nullptr, SW_SHOWNORMAL);
    }
    ImGui::EndDisabled();
    // Instalar y quitar siempre a la vista; cada uno se apaga cuando no aplica o con MCC abierto (el archivo está
    // en uso). Quitar sirve para jugar MCC normal: con el mod en la carpeta, el anticheat no deja abrir el juego
    // (error 0xc000007b).
    bool game_found = g_status.mod != ModState::game_not_found;
    ImGui::SameLine();
    ImGui::BeginDisabled(g_status.mcc_open || !game_found || g_status.mod == ModState::installed);
    if (ui_halo_button("install_mod", button, k_blue)) {
        // Si en la carpeta hay un VERSION.dll de otro mod, se pregunta antes de reemplazarlo (se perdería).
        bool go = g_status.mod != ModState::foreign ||
                  MessageBoxW(g_window,
                              T(L"The game folder already has a VERSION.dll from another mod. Installing Co Op "
                                L"Evolved replaces it and that mod stops working.\n\nReplace it?",
                                L"La carpeta del juego ya tiene un VERSION.dll de otro mod. Instalar Co Op Evolved "
                                L"lo reemplaza y ese mod deja de funcionar.\n\n¿Reemplazarlo?"),
                              k_title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
        std::wstring error;
        if (!go) {
            // el host decidió no reemplazarlo
        } else if (game_install_mod(g_binaries_dir, error)) {
            g_status.mod = game_mod_state(g_binaries_dir);
            MessageBoxW(g_window, T(L"Mod installed in the game.", L"Mod instalado en el juego."), k_title,
                        MB_ICONINFORMATION);
        } else {
            MessageBoxW(g_window, error.c_str(), k_title, MB_ICONERROR);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(g_status.mcc_open || !game_found || g_status.mod == ModState::not_installed ||
                         g_status.mod == ModState::foreign);
    {
        if (ui_halo_button("remove_mod", button, k_red)) {
            int answer = MessageBoxW(
                g_window,
                T(L"Remove the mod from the game?\n\nDo it to play normal MCC with the anti-cheat on (online "
                  L"matchmaking): with the mod in the game folder, MCC does not start with the anti-cheat.\n\nTo "
                  L"play Co Op Evolved again, press \"Install mod\" or open Co Op Evolved as host again: it "
                  L"installs it by itself.",
                  L"¿Quitar el mod del juego?\n\nHazlo para jugar MCC normal con el anticheat (partidas en línea): "
                  L"con el mod en la carpeta del juego, MCC no abre con el anticheat.\n\nPara volver a jugar Co Op "
                  L"Evolved, presiona \"Instalar mod\" o vuelve a abrir Co Op Evolved como host: lo instala solo."),
                k_title, MB_YESNO | MB_ICONQUESTION);
            if (answer == IDYES) {
                std::wstring error;
                if (game_remove_mod(g_binaries_dir, error)) {
                    g_status.mod = game_mod_state(g_binaries_dir);
                    MessageBoxW(g_window,
                                T(L"Mod removed. You can now open MCC normally, with the anti-cheat.",
                                  L"Mod quitado. Ya puedes abrir MCC normal, con el anticheat."),
                                k_title, MB_ICONINFORMATION);
                } else {
                    MessageBoxW(g_window, error.c_str(), k_title, MB_ICONERROR);
                }
            }
        }
    }
    ImGui::EndDisabled();
    // Dos líneas cortas al lado de los botones (sin pisar el selector de FPS de la derecha) o debajo, si al lado quedarían
    // muy apretadas.
    float combo_width = 170;
    if (row_w - 3 * (button.x + gap) - combo_width - 12 >= 400) ImGui::SameLine();
    float hint_x = ImGui::GetCursorPosX(), buttons_y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(buttons_y + std::max(0.0f, 23 - ImGui::GetTextLineHeightWithSpacing()));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetWindowContentRegionMax().x - combo_width - 12);
    ImGui::TextColored(k_muted, "%s",
                       T("With the mod: \"without anti-cheat\"  ·  classic graphics (Tab)",
                         "Con el mod: \"sin anticheat\"  ·  gráficos clásicos (Tab)"));
    ImGui::SetCursorPosX(hint_x);
    ImGui::TextColored(k_orange, "%s",
                       T("Normal MCC (with anti-cheat): close it and press Remove mod first",
                         "MCC normal (con anticheat): ciérralo y presiona Quitar mod antes"));
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - combo_width);
    ImGui::SetCursorPosY(buttons_y + (46 - ImGui::GetFrameHeight()) / 2);
    ImGui::SetNextItemWidth(combo_width);
    char preview[32];
    snprintf(preview, sizeof(preview), T("Video at %d FPS", "Video a %d FPS"), g_settings.fps);
    if (ImGui::BeginCombo("##fps", preview)) {
        for (int fps : proto::k_fps_options) {
            char option[32];
            snprintf(option, sizeof(option), T("Video at %d FPS", "Video a %d FPS"), fps);
            if (ImGui::Selectable(option, fps == g_settings.fps)) {
                g_settings.fps = fps;
                net_server_set_fps(fps);
                settings_save();
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("More FPS = less delay, but more upload (about 10 Mbps per friend at 60 FPS).",
                                  "Más FPS = menos retraso, pero más subida (unos 10 Mbps por amigo a 60 FPS)."));
    ui_halo_panel_end();
}

void draw_name_tags_card() {
    ui_halo_panel_begin("##names", "options");
    if (ImGui::Checkbox(T("Show names over players", "Mostrar nombres sobre los jugadores"), &g_settings.name_tags)) {
        apply_host_options();
        settings_save();
    }
    ImGui::SameLine(0, 24);
    ImGui::BeginDisabled(!g_settings.name_tags);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderInt("##fov", &g_settings.fov, 40, 150, T("Game FOV: %d°", "FOV del juego: %d°"))) apply_host_options();
    if (ImGui::IsItemDeactivatedAfterEdit()) settings_save();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("If the names do not sit right over the players, match this to the game's FOV.",
                                  "Si los nombres no quedan justo sobre los jugadores, ajústalo al FOV del juego."));
    ImGui::EndDisabled();
    if (ImGui::Checkbox(T("Player 1 full screen (F6 in game)", "Jugador 1 a pantalla completa (F6 en el juego)"),
                        &g_settings.p1_fullscreen)) {
        apply_host_options();
        settings_save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("You see only your part of the screen, stretched to your whole monitor. Your friends\n"
                                  "still get their own part. F6 switches it on and off while playing (menus are\n"
                                  "easier to use in split screen). Tip: a higher game resolution looks sharper.",
                                  "Ves solo tu parte de la pantalla, estirada a todo tu monitor. Tus amigos siguen\n"
                                  "recibiendo la suya. F6 lo activa y lo desactiva mientras juegas (los menús se usan\n"
                                  "mejor en pantalla dividida). Consejo: con más resolución en el juego se ve más nítido."));
    if (flow_checkbox(T("Full-screen cutscenes for friends", "Cinemáticas completas para los amigos"),
                      &g_settings.full_cinematics)) {
        apply_host_options();
        settings_save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("During cutscenes each friend sees the whole screen instead of their part.",
                                  "Durante las cinemáticas cada amigo ve la pantalla entera en vez de su parte."));
    if (flow_checkbox(T("Hide MCC subtitles", "Ocultar los subtítulos de MCC"), &g_settings.hide_subtitles)) {
        apply_host_options();
        settings_save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("MCC draws subtitles across the whole split screen, so your friends see them cut.\n"
                                  "Your MCC settings are not changed. Applies when a mission starts.",
                                  "MCC dibuja los subtítulos sobre toda la pantalla dividida, así que tus amigos los ven\n"
                                  "cortados. No cambia tu configuración de MCC. Vale al empezar una misión."));
    ImGui::BeginDisabled(g_settings.hide_subtitles);
    if (flow_checkbox(T("Subtitles for each player", "Subtítulos para cada jugador"), &g_settings.copy_subtitles)) {
        apply_host_options();
        settings_save();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("MCC draws each subtitle line once, centered on the whole split screen. This copies\n"
                                  "the line into each player's part (friends' video and player 1 with F6), over a\n"
                                  "dark band. It needs subtitles turned on in MCC.",
                                  "MCC dibuja cada línea de subtítulos una vez, centrada en toda la pantalla dividida.\n"
                                  "Esto la copia en la parte de cada jugador (video de los amigos y jugador 1 con F6),\n"
                                  "sobre una banda oscura. Necesita los subtítulos activados en MCC."));
    ui_halo_panel_end();
}

// Skins de la misión cargada (0: no se sabe).
uint16_t mission_skins() { return g_status.video_ok ? g_status.video.skins_available : 0; }

// Fuego amigo de un jugador, en la fila del título de su tarjeta (o debajo, si no entra). Encendido como una pestaña
// elegida: puede herir a los otros.
void friendly_fire_button(int player, float title_y) {
    bool& on = g_settings.friendly_fire[player - 1];
    ImVec2 size(314, 30);
    const float x = ImGui::GetWindowContentRegionMax().x - size.x;
    ImGui::SameLine(0, 18);
    if (ImGui::GetCursorPosX() <= x) {
        ImGui::SetCursorPos(ImVec2(x, title_y + 2));
    } else {
        ImGui::NewLine();
        size.x = ImGui::GetContentRegionAvail().x;
    }
    if (ui_halo_tab("friendly_fire", on ? T("DISABLE FRIENDLY FIRE", "DESACTIVAR FRIENDLY FIRE")
                                        : T("ENABLE FRIENDLY FIRE", "ACTIVAR FRIENDLY FIRE"), size, on)) {
        on = !on;
        apply_host_options();
        settings_save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(on ? T("Now P%d can hurt the other players.", "Ahora J%d puede herir a los otros jugadores.")
                             : T("Now P%d cannot hurt the other players: shots, grenades, melee and vehicles.",
                                 "Ahora J%d no puede herir a los otros jugadores: disparos, granadas, golpes ni vehículos."),
                          player);
}

// Tarjeta de un jugador. player 1 es el host; 2-4 son los clientes.
void draw_player_card(int player, float width, float height) {
    char id[16];
    snprintf(id, sizeof(id), "##player%d", player);
    ui_halo_panel_begin(id, nullptr, ImVec2(width, height));

    // Dónde está en la pantalla dividida: depende de cuántos jugadores tiene la misión en curso.
    int count = g_status.video_ok && g_status.video.local_players ? g_status.video.local_players : 4;
    static const char* k_quadrants_en[] = {"top left", "top right", "bottom left", "bottom right"};
    static const char* k_quadrants_es[] = {"arriba izq.", "arriba der.", "abajo izq.", "abajo der."};
    const char* place = T(k_quadrants_en[player - 1], k_quadrants_es[player - 1]);
    if (player > count) place = T("not in this mission", "fuera de esta misión");
    else if (count < 4 && player == 1) place = T("top", "arriba");
    else if (count == 2) place = T("bottom", "abajo");
    else if (count == 3) place = player == 2 ? T("bottom left", "abajo izq.") : T("bottom right", "abajo der.");
    const char* tags[] = {"p1", "p2", "p3", "p4"};
    const float title_y = ImGui::GetCursorPosY();
    ui_halo_text(tags[player - 1], 34, k_cyan);
    ImGui::SameLine(0, 14);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 8);
    ImGui::TextColored(k_muted, "%s", place);

    if (player == 1) {
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 8);
        ImGui::TextColored(k_muted, "·  %s", T("you, on this PC", "tú, en este PC"));
        friendly_fire_button(player, title_y);
        // Etiquetas con la fuente de Halo, centradas en la altura de la casilla y alineadas en una columna.
        const float label_h = 22;
        float column = std::max({ui_halo_text_width("nickname", label_h), ui_halo_text_width("armor", label_h),
                                 ui_halo_text_width("skin", label_h)}) +
                       ImGui::GetStyle().ItemSpacing.x * 3;
        auto label = [&](const char* key) {
            float y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(y + (ImGui::GetFrameHeight() - label_h) / 2);
            ui_halo_text(key, label_h, k_text);
            ImGui::SameLine(column);
            ImGui::SetCursorPosY(y);
        };
        label("nickname");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##nickname", T("Your name over your character", "Tu nombre sobre tu personaje"),
                                     g_settings.nickname, sizeof(g_settings.nickname)))
            apply_host_options();
        if (ImGui::IsItemDeactivatedAfterEdit()) settings_save();
        label("armor");
        if (ui_armor_color_combo("##armor", &g_settings.armor_color, -1)) {
            apply_host_options();
            settings_save();
        }
        label("skin");
        if (ui_skin_combo("##skin", &g_settings.skin, -1, mission_skins())) {
            apply_host_options();
            settings_save();
        }
        const ImGuiStyle& style = ImGui::GetStyle();
        g_card_need = std::max(g_card_need, ImGui::GetCursorPosY() - style.ItemSpacing.y + style.WindowPadding.y);
        ui_halo_panel_end();
        return;
    }

    int index = player - k_first_remote_player;
    const PlayerInfo& info = g_status.players[index];
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 8);
    ImGui::TextColored(k_muted, T("·  Controller %d", "·  Mando %d"), pads_slot(player) + 1);
    friendly_fire_button(player, title_y);

    if (info.connected) {
        status_dot(k_green, info.nickname[0] ? info.nickname : T("(no name)", "(sin nombre)"));
        char text[200];
        snprintf(text, sizeof(text), "·  %s", info.address);
        flow_text(k_muted, text);
        const char* armor = armor_name(info.armor_color);
        flow(ImGui::CalcTextSize("·").x + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x * 2 +
                 ImGui::CalcTextSize(armor).x,
             ImGui::GetStyle().ItemSpacing.x);
        ImGui::TextColored(k_muted, "·");
        ImGui::SameLine();
        ui_armor_swatch(info.armor_color);
        ImGui::SameLine();
        ImGui::TextColored(k_muted, "%s", armor);
        if (info.skin > 0 && info.skin < k_skin_count) {
            char label[160];
            snprintf(text, sizeof(text), "·  %s", ui_skin_label(info.skin, mission_skins(), label, sizeof(label)));
            flow_text(k_muted, text);
        }
        if (g_status.video_ok)
            ImGui::TextColored(k_muted, T("%u inputs/s  ·  video %u fps  ·  %.1f Mbps", "%u controles/s  ·  video %u fps  ·  %.1f Mbps"),
                               info.inputs_per_second, g_status.video.fps_sent[index],
                               g_status.video.kbps_sent[index] / 1000.0);
        else
            ImGui::TextColored(k_muted, T("%u inputs/s  ·  no video yet", "%u controles/s  ·  sin video todavía"),
                               info.inputs_per_second);
        if (info.direct_aim) flow_text(k_green, T("·  mouse aim", "·  mira con mouse"));
        if (player > count) {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(k_orange, "%s",
                               T("Joined mid-mission: watching. To let them in: F2 > Reload Mission in the game.",
                                 "Entró con la misión empezada: mira. Para que entre: F2 > Recargar misión en el juego."));
            ImGui::PopTextWrapPos();
        }
    } else {
        status_dot(k_muted, T("Free", "Libre"));
        ImGui::TextColored(k_muted, "%s", T("Waiting for a friend to connect", "Esperando que se conecte un amigo"));
    }

    g_card_need = std::max(g_card_need, ImGui::GetCursorPosY() + 36 + ImGui::GetStyle().WindowPadding.y);
    float button = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - 36 - ImGui::GetStyle().WindowPadding.y));
    if (ui_halo_button("move", ImVec2(button, 36), k_blue)) {
        pads_move_test(player);
        focus_mcc();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("Walks, turns and jumps for ~10 s to test this controller.",
                                  "Camina, gira y salta ~10 s para probar este mando."));
    ImGui::SameLine();
    ImGui::BeginDisabled(!info.connected);
    if (ui_halo_button("kick", ImVec2(button, 36), k_kick)) {
        net_server_kick(player);  // puede volver a conectarse en un minuto
        g_status.players[index] = PlayerInfo{};
        focus_mcc();
    }
    ImGui::EndDisabled();
    ui_halo_panel_end();
}

void draw_panel() {
    refresh_status();
    ImGuiIO& io = ImGui::GetIO();
    ui_halo_background();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::SetNextWindowBgAlpha(0);
    ImGui::Begin("##panel", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    // Todo en una columna centrada de ancho máximo. Entra en una pantalla normal sin desplazarse; en una ventana baja (o
    // con el zoom de Windows, que deja menos lugar) se desplaza con la rueda o con la barra.
    float column_w = std::min(1480.0f, ImGui::GetContentRegionAvail().x);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - column_w) / 2);
    ImGui::BeginChild("##column", ImVec2(column_w, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    draw_header();
    if (g_inactive) {
        ImGui::TextColored(k_red, "%s",
                           T("Another Co Op Evolved host is already open on this PC: this window does nothing. Use "
                             "that one, or switch this one to \"Join a game\".",
                             "Ya hay otro host de Co Op Evolved abierto en este PC: esta ventana no hace nada. Usa "
                             "ese, o cambia esta a \"Unirse\"."));
        ImGui::BeginDisabled();
    }
    draw_connection_card();
    draw_name_tags_card();

    // Jugadores y controles de prueba (mover a un jugador, expulsar). A la derecha, en la misma línea, la casilla del
    // teletransporte: con una fila propia en "opciones" empujaba los botones de J3 y J4 fuera de la ventana.
    const char* teleport_label = T("Friends can teleport", "Los amigos pueden teletransportarse");
    const char* players_label = T("Players and test controls", "Jugadores y controles de prueba");
    float teleport_w = checkbox_width(teleport_label);
    float title_y = ImGui::GetCursorPosY();
    ui_halo_text("admin_panel", 28, k_cyan);
    ImGui::SameLine(0, 14);
    if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(players_label).x + 24 + teleport_w) {
        ImGui::SetCursorPosY(title_y + 6);
        ImGui::TextColored(k_muted, "%s", players_label);
        ImGui::SameLine(0, 24);
    }
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - teleport_w),
                               title_y));
    if (ImGui::Checkbox(teleport_label, &g_settings.friends_teleport)) {
        apply_host_options();
        settings_save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("On: your friends can use \"Go to P1-P4\" in their F2 menu. Off: only you can.\n"
                                  "You can always go to a friend or bring one to you from your F2 menu in the game.",
                                  "Activado: tus amigos pueden usar \"Ir junto a P1-P4\" en su menú F2. Apagado: solo tú.\n"
                                  "Tú siempre puedes ir junto a un amigo o traerlo, desde tu menú F2 en el juego."));
    // Jugadores en cuadrícula 2x2, como la pantalla dividida, ocupando el alto que queda (como mínimo el que
    // necesita la tarjeta del jugador 1, título y tres casillas, o la más alta del cuadro anterior).
    const ImGuiStyle& style = ImGui::GetStyle();
    float spacing = style.ItemSpacing.x;
    float card_w = (ImGui::GetContentRegionAvail().x - spacing) / 2;
    float card_min = 10 * 2 + 34 + ImGui::GetFrameHeight() * 3 + style.ItemSpacing.y * 4 + 6;
    card_min = std::max(card_min, g_card_need);
    g_card_need = 0;
    // Sin decimales: un resto de medio punto bastaba para mostrar la barra de desplazamiento sin necesidad.
    float card_h = std::floor(std::max(card_min, (ImGui::GetContentRegionAvail().y - style.ItemSpacing.y) / 2));
    draw_player_card(1, card_w, card_h);
    ImGui::SameLine();
    draw_player_card(2, card_w, card_h);
    draw_player_card(3, card_w, card_h);
    ImGui::SameLine();
    draw_player_card(4, card_w, card_h);

    if (g_inactive) ImGui::EndDisabled();
    ImGui::EndChild();
    ImGui::End();
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return true;
    switch (msg) {
    case WM_SIZE:
        if (g_device && g_swap_chain && wparam != SIZE_MINIMIZED) {
            if (g_target) g_target->Release();
            g_target = nullptr;
            g_swap_chain->ResizeBuffers(0, LOWORD(lparam), HIWORD(lparam), DXGI_FORMAT_UNKNOWN, 0);
            create_target();  // si el dispositivo se perdió no crea nada: run_panel lo nota y lo rehace
        }
        return 0;
    case WM_TIMER:
        // Con un cuadro de mensaje abierto (el de cerrar, los de instalar y quitar el mod) el bucle de run_panel no
        // corre, pero este temporizador sí: lo que el host cambia en el menú F2 del juego se aplica igual.
        if (wparam == k_menu_timer) apply_host_menu();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        info->ptMinTrackSize = POINT{820, 480};  // lo que no entra se alcanza desplazándose (ver draw_panel)
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wparam & 0xfff0) == SC_KEYMENU) return 0;  // Alt no abre el menú de la ventana
        break;
    case WM_CLOSE:
        if (!confirm_close()) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

bool run_panel(HINSTANCE instance) {
    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, window_proc, 0, 0, instance, LoadIconW(instance, MAKEINTRESOURCEW(1)),
                   LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"CoOpEvolvedHost", nullptr};
    RegisterClassExW(&wc);
    g_window = CreateWindowW(wc.lpszClassName, k_title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 900, 930,
                             nullptr, nullptr, instance, nullptr);
    if (!create_device(g_window)) {
        MessageBoxW(nullptr, T(L"Could not start Direct3D 11.", L"No se pudo iniciar Direct3D 11."), k_title,
                    MB_ICONERROR);
        return false;
    }
    ShowWindow(g_window, SW_SHOWMAXIMIZED);  // siempre maximizada

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ui_load_font(19.0f);
    g_big_font = ui_load_font(26.0f, true);
    ui_halo_set_tab_font(ui_load_tab_font(20.0f));
    ui_apply_style();
    ImGui_ImplWin32_Init(g_window);
    ImGui_ImplDX11_Init(g_device, g_context);
    ui_halo_init(g_device);
    SetTimer(g_window, k_menu_timer, 250, nullptr);

    bool running = true;
    ULONGLONG device_tried = 0;  // último intento de volver a crear el dispositivo de video
    while (running) {
        // Con el panel en primer plano ~30 cuadros/s; si no, pocos (el host está jugando en otra ventana).
        bool foreground = GetForegroundWindow() == g_window;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, foreground ? 33 : 250, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;
        apply_host_menu();  // también con el panel minimizado
        if (IsIconic(g_window)) continue;

        // Sin dispositivo de video (ver lose_device) no se dibuja nada y se intenta crear otro una vez por segundo.
        // La red, el audio, los mandos y el menú F2 no dependen del panel: siguen andando.
        if (!g_device) {
            ULONGLONG now = GetTickCount64();
            if (now - device_tried < 1000) continue;
            device_tried = now;
            if (!restore_device()) continue;
        }
        if (g_device->GetDeviceRemovedReason() != S_OK) {
            lose_device();
            continue;
        }
        if (!g_target) create_target();  // WM_SIZE no pudo crearla
        if (!g_target) continue;

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        draw_panel();
        ImGui::Render();
        if (!g_target) continue;  // WM_SIZE dentro de draw_panel (con un cuadro de mensaje abierto) no pudo crearla
        g_context->OMSetRenderTargets(1, &g_target, nullptr);
        g_context->ClearRenderTargetView(g_target, k_background);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        HRESULT presented = g_swap_chain->Present(0, 0);
        if (presented == DXGI_ERROR_DEVICE_REMOVED || presented == DXGI_ERROR_DEVICE_RESET) lose_device();
    }
    KillTimer(g_window, k_menu_timer);

    ui_halo_release();
    if (g_device) ImGui_ImplDX11_Shutdown();  // sin dispositivo ya lo cerró lose_device
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    release_device();
    return true;
}

}  // namespace

int host_main(HINSTANCE instance) {
    settings_load();
    // Un solo host por PC: dos mandarían dos veces los mandos al juego. El segundo se abre inactivo.
    HANDLE single = CreateMutexW(nullptr, TRUE, L"CoOpEvolvedHost.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        g_inactive = true;
        g_binaries_dir = game_binaries_dir();
        run_panel(instance);
        if (single) CloseHandle(single);
        return 0;
    }
    log_init(L"coopevolved-host.log");
    log_write("Co Op Evolved Host iniciado");

    pads_init();

    // El DLL del juego (video y nombres): instalarlo o actualizarlo ahora que MCC está cerrado.
    g_binaries_dir = game_binaries_dir();
    log_write("Carpeta del juego: %s", g_binaries_dir.empty() ? "no encontrada" : "encontrada");
    ModState mod = game_mod_state(g_binaries_dir);
    bool auto_install = !GetEnvironmentVariableW(L"COOPEVOLVED_NO_INSTALL", nullptr, 0);  // pruebas: no tocar el juego
    if (auto_install && (mod == ModState::not_installed || mod == ModState::outdated)) {
        std::wstring error;
        if (!game_install_mod(g_binaries_dir, error))
            MessageBoxW(nullptr,
                        (std::wstring(T(L"Could not install the game mod (video):\n\n",
                                        L"No se pudo instalar el mod del juego (video):\n\n")) +
                         error)
                            .c_str(),
                        k_title, MB_ICONWARNING);
    } else if (auto_install && mod == ModState::foreign) {
        // No se pisa el VERSION.dll de otro mod: el host decide con "Instalar mod" (pregunta antes).
        log_write("En la carpeta del juego hay un VERSION.dll de otro mod: no se instaló");
        MessageBoxW(nullptr,
                    T(L"The game folder already has a VERSION.dll from another mod, so Co Op Evolved was not "
                      L"installed.\n\nTo play Co Op Evolved, press \"Install mod\" in the panel (it replaces that "
                      L"file).",
                      L"La carpeta del juego ya tiene un VERSION.dll de otro mod, así que Co Op Evolved no se "
                      L"instaló.\n\nPara jugar Co Op Evolved, presiona \"Instalar mod\" en el panel (reemplaza ese "
                      L"archivo)."),
                    k_title, MB_ICONWARNING);
    }

    net_server_set_fps(g_settings.fps);
    apply_host_options();
    if (!net_server_start()) {
        MessageBoxW(nullptr,
                    T(L"Could not open UDP port 27960: another program is using it.\n\nThe controllers work, but your "
                      L"friends will not be able to connect.",
                      L"No se pudo abrir el puerto UDP 27960: otro programa lo está usando.\n\nLos mandos "
                      L"funcionan, pero tus amigos no podrán conectarse."),
                    k_title, MB_ICONWARNING);
    }

    // Audio de MCC para los clientes. El pid se toma de la ventana del juego: un MCC colgado sin ventana no sirve.
    audio_capture_start(
        [] {
            DWORD pid = 0;
            if (HWND mcc = find_mcc_window()) GetWindowThreadProcessId(mcc, &pid);
            // Pruebas: COOPEVOLVED_AUDIO_PID=n captura otro proceso en lugar de MCC.
            wchar_t test_pid[16];
            if (GetEnvironmentVariableW(L"COOPEVOLVED_AUDIO_PID", test_pid, 16)) pid = DWORD(_wtoi(test_pid));
            return static_cast<unsigned long>(pid);
        },
        [](const uint8_t* packet, size_t size) { net_server_send_audio(packet, size); });

    run_panel(instance);
    settings_save();  // el apodo se guarda al salir del cuadro de texto: cerrar la ventana antes lo perdía
    audio_capture_stop();
    net_server_stop();
    log_write("Co Op Evolved Host cerrado");
    if (single) CloseHandle(single);
    return 0;
}
