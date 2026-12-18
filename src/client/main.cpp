// CoOpEvolvedClient: app de los jugadores 2, 3 y 4. Se conecta al host por Radmin VPN, muestra su cuadrante del
// juego a pantalla completa y le manda su mando o teclado y mouse.

#include "audio_player.h"
#include "decoder.h"
#include "input.h"
#include "log.h"
#include "net_client.h"
#include "renderer.h"
#include "settings.h"

#include "../common/lang.h"
#include "../common/ui_armor_color.h"
#include "../common/ui_halo.h"
#include "../common/ui_mode.h"
#include "../common/ui_skin.h"
#include "../common/ui_style.h"

#include <d3d11.h>
#include <dxgi1_5.h>
#include <windows.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {


ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swap_chain = nullptr;
ID3D11RenderTargetView* g_target = nullptr;
HWND g_window = nullptr;
bool g_tearing = false;  // presentar sin esperar al refresco del monitor (menos retraso)
UINT g_swap_flags = 0;
UINT g_width = 0, g_height = 0;

Settings g_settings;
ULONGLONG g_sensitivity_changed = 0;  // != 0: cuándo se cambió con + / - por última vez y todavía falta guardarla
char g_host_text[64] = {};
char g_name_text[proto::k_nickname_size] = {};
float g_toast_until = 0;
char g_toast[128] = {};

std::unique_ptr<Decoder> g_decoder;
std::string g_decoder_error;
VideoRenderer g_renderer;
bool g_has_video = false;
bool g_show_stats = false;
bool g_show_menu = false;
bool g_fullscreen = false;
bool g_fullscreen_pending = false;  // llegó el video: pasar a pantalla completa en cuanto la ventana no esté minimizada
WINDOWPLACEMENT g_windowed_placement{sizeof(WINDOWPLACEMENT)};

// Si falla (pasa con el dispositivo gráfico perdido: el driver se reinició o se actualizó), g_target queda en null
// y no se dibuja; el bucle principal lo detecta al presentar.
void create_target() {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(g_swap_chain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return;
    if (FAILED(g_device->CreateRenderTargetView(back, nullptr, &g_target))) g_target = nullptr;
    back->Release();
}

bool create_device(HWND hwnd) {
    // ¿El sistema permite "tearing"? (Windows 10 con drivers recientes) Y en laptops con dos GPU, la NVIDIA:
    // el decodificador NVDEC tiene que estar en la misma GPU que dibuja.
    IDXGIFactory5* factory = nullptr;
    IDXGIAdapter1* nvidia = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        BOOL allow = FALSE;
        g_tearing = SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow))) &&
                    allow;
        for (UINT i = 0; !nvidia; ++i) {
            IDXGIAdapter1* adapter = nullptr;
            if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 adapter_desc;
            adapter->GetDesc1(&adapter_desc);
            if (adapter_desc.VendorId == 0x10DE) {
                nvidia = adapter;
                char name[128];
                WideCharToMultiByte(CP_UTF8, 0, adapter_desc.Description, -1, name, sizeof(name), nullptr, nullptr);
                log_write("GPU: %s", name);
            } else {
                adapter->Release();
            }
        }
        factory->Release();
    }
    if (!nvidia) log_write("No se encontró una GPU NVIDIA");
    g_swap_flags = g_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Flags = g_swap_flags;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nvidia, nvidia ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                               nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &g_swap_chain,
                                               &g_device, nullptr, &g_context);
    if (nvidia) nvidia->Release();
    if (FAILED(hr)) return false;
    // Alt+Enter de DXGI no: la pantalla completa la maneja F11 (sin bordes, sin cambio de modo).
    IDXGIFactory1* parent = nullptr;
    if (SUCCEEDED(g_swap_chain->GetParent(IID_PPV_ARGS(&parent)))) {
        parent->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        parent->Release();
    }
    create_target();
    return true;
}

void toast(const char* text, float seconds = 2.5f) {
    snprintf(g_toast, sizeof(g_toast), "%s", text);
    g_toast_until = float(ImGui::GetTime()) + seconds;
}

void set_fullscreen(bool fullscreen) {
    if (fullscreen == g_fullscreen) return;
    g_fullscreen = fullscreen;
    DWORD style = GetWindowLongW(g_window, GWL_STYLE);
    if (fullscreen) {
        GetWindowPlacement(g_window, &g_windowed_placement);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(g_window, MONITOR_DEFAULTTONEAREST), &monitor);
        SetWindowLongW(g_window, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        const RECT& r = monitor.rcMonitor;
        SetWindowPos(g_window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(g_window, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(g_window, &g_windowed_placement);
        SetWindowPos(g_window, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

void apply_audio_settings() {
    audio_set_volume(g_settings.volume / 100.0f);
    audio_set_muted(g_settings.muted);
}

void toggle_mute() {
    g_settings.muted = !g_settings.muted;
    apply_audio_settings();
    settings_save(g_settings);
    toast(g_settings.muted ? T("Sound muted (F3)", "Sonido silenciado (F3)") : T("Sound on (F3)", "Sonido activado (F3)"));
}

void change_sensitivity(float factor) {
    g_settings.sensitivity = std::clamp(g_settings.sensitivity * factor, k_min_sensitivity, k_max_sensitivity);
    net_update_settings(g_settings);
    // Con + o - mantenida esto se repite muchas veces por segundo, y guardar reescribe todo el .ini en el hilo que
    // también dibuja el video: lo guarda el bucle principal cuando pasa medio segundo sin cambios.
    g_sensitivity_changed = GetTickCount64();
    char text[64];
    snprintf(text, sizeof(text), T("Sensitivity: %.2fx", "Sensibilidad: %.2fx"), g_settings.sensitivity);
    toast(text);
}

// ¿Es la repetición de una tecla que sigue presionada? (lparam de WM_KEYDOWN / WM_SYSKEYDOWN: el bit 30 dice si
// ya estaba abajo.)
bool key_repeat(LPARAM lparam) {
    return (lparam & (LPARAM(1) << 30)) != 0;
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_INPUT) input_on_raw_input(lparam);
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return true;
    switch (msg) {
    case WM_SIZE:
        g_width = LOWORD(lparam);
        g_height = HIWORD(lparam);
        if (g_device && wparam != SIZE_MINIMIZED) {
            if (g_target) g_target->Release();
            g_target = nullptr;
            HRESULT hr = g_swap_chain->ResizeBuffers(0, g_width, g_height, DXGI_FORMAT_UNKNOWN, g_swap_flags);
            if (FAILED(hr)) log_write("Direct3D: no se pudo cambiar el tamaño de la imagen (0x%08lX)", hr);
            create_target();
        }
        input_set_captured(false);  // se vuelve a capturar con un clic, ya con el tamaño nuevo
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE) input_set_captured(false);
        return 0;
    case WM_KEYDOWN: {
        if (wparam == VK_ESCAPE && input_captured()) {
            input_set_captured(false);
            return 0;
        }
        // Con la tecla mantenida Windows repite el mensaje: F1, F2, F3 y F11 cambiarían una y otra vez. Valen una
        // vez por pulsación; + y - sí se repiten.
        const bool repeat = key_repeat(lparam);
        if (wparam == VK_F11 && !repeat) set_fullscreen(!g_fullscreen);
        if (wparam == VK_F1 && !repeat) g_show_stats = !g_show_stats;
        if (wparam == VK_F3 && !repeat) toggle_mute();
        if (wparam == VK_F2 && !repeat && net_status().state == NetState::connected) {
            g_show_menu = !g_show_menu;
            if (g_show_menu) input_set_captured(false);
        }
        if (input_captured() && (wparam == VK_OEM_PLUS || wparam == VK_ADD)) change_sensitivity(1.1f);
        if (input_captured() && (wparam == VK_OEM_MINUS || wparam == VK_SUBTRACT)) change_sensitivity(1 / 1.1f);
        break;
    }
    case WM_SYSKEYDOWN:
        if (wparam == VK_RETURN) {  // Alt+Enter: pantalla completa
            if (!key_repeat(lparam)) set_fullscreen(!g_fullscreen);
            return 0;
        }
        break;
    case WM_SYSCOMMAND:
        if ((wparam & 0xfff0) == SC_KEYMENU) return 0;  // Alt no abre el menú de la ventana
        // En partida, ni protector de pantalla ni apagar el monitor: SetThreadExecutionState (bucle principal) no
        // frena el protector, y con mando Windows no ve actividad.
        if (((wparam & 0xfff0) == SC_SCREENSAVE || (wparam & 0xfff0) == SC_MONITORPOWER) &&
            net_status().state == NetState::connected)
            return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void sensitivity_slider() {
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##sens", &g_settings.sensitivity, k_min_sensitivity, k_max_sensitivity,
                           T("Mouse sensitivity: %.2fx", "Sensibilidad del mouse: %.2fx"), ImGuiSliderFlags_Logarithmic))
        net_update_settings(g_settings);
    if (ImGui::IsItemDeactivatedAfterEdit()) settings_save(g_settings);
}

// Mira directa (soporte de mouse): solo para teclado y mouse. Si el host no la puede usar, sigue el stick.
void direct_aim_control(const NetStatus& status) {
    if (ImGui::Checkbox(T("Direct Mouse Aim (Mouse Support)", "Mira directa (soporte de mouse)"), &g_settings.direct_aim)) {
        net_update_settings(g_settings);
        settings_save(g_settings);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("The mouse turns your camera directly, like Halo on PC, instead of moving the\n"
                                  "controller's right stick. If the host's game cannot do it, the stick is used.",
                                  "El mouse gira tu cámara directo, como Halo en PC, en vez de mover el stick derecho\n"
                                  "del mando. Si el juego del host no puede, se usa el stick."));
    if (!g_settings.direct_aim || status.state != NetState::connected) return;
    ImGui::SameLine();
    if (status.direct_aim)
        ImGui::TextColored(k_green, "%s", T("active", "activa"));
    else
        ImGui::TextColored(k_orange, "%s", T("not available yet: using the stick", "todavía no disponible: se usa el stick"));
}

// Subtítulos: la copia de la línea de MCC en su video. Si el host los ocultó, nadie los puede activar.
void subtitles_control(const NetStatus& status) {
    bool host_off = status.state == NetState::connected && !status.host_subtitles;
    bool shown = g_settings.subtitles && !host_off;
    ImGui::BeginDisabled(host_off);
    if (ImGui::Checkbox(T("Subtitles", "Subtítulos"), &shown)) {
        g_settings.subtitles = shown;
        net_update_settings(g_settings);
        settings_save(g_settings);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", host_off ? T("The host turned subtitles off for everyone.",
                                             "El host desactivó los subtítulos para todos.")
                                         : T("MCC's subtitle line, copied into your part of the screen.",
                                             "La línea de subtítulos de MCC, copiada en tu parte de la pantalla."));
}

void volume_controls() {
    if (ImGui::Checkbox(T("Mute (F3)", "Silenciar (F3)"), &g_settings.muted)) {
        apply_audio_settings();
        settings_save(g_settings);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(g_settings.muted);
    if (ImGui::SliderInt("##volume", &g_settings.volume, 0, 100, T("Game volume: %d%%", "Volumen del juego: %d%%"))) apply_audio_settings();
    if (ImGui::IsItemDeactivatedAfterEdit()) settings_save(g_settings);
    ImGui::EndDisabled();
}

// Etiqueta con la fuente de Halo, centrada en la altura de la casilla que sigue en la misma línea.
void field_label(const char* key) {
    constexpr float k_label = 22;
    float y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + (ImGui::GetFrameHeight() - k_label) / 2);
    ui_halo_text(key, k_label, k_text);
    // Las casillas de color y de skin empiezan en la misma columna.
    float column = std::max(ui_halo_text_width("armor_color", k_label), ui_halo_text_width("skin", k_label)) +
                   ImGui::GetStyle().ItemSpacing.x * 2;
    ImGui::SameLine(column + ImGui::GetStyle().WindowPadding.x);
    ImGui::SetCursorPosY(y);
}

// Color de armadura: se guarda y, si ya está conectado, le llega al host en menos de un segundo.
void armor_color_control() {
    field_label("armor_color");
    if (ui_armor_color_combo("##armor", &g_settings.armor_color, -1)) {
        net_update_settings(g_settings);
        settings_save(g_settings);
    }
}

// Skin: se guarda y, si ya está conectado, le llega al host en menos de un segundo.
void skin_control(const NetStatus& status) {
    field_label("skin");
    if (ui_skin_combo("##skin", &g_settings.skin, -1, status.skins_available)) {
        net_update_settings(g_settings);
        settings_save(g_settings);
    }
}

void draw_menu(const NetStatus& status) {
    float y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + (k_tab_h - 30) / 2);
    ui_halo_logo(30, k_text);
    // Modo (crear partida / unirse) e idioma, arriba a la derecha.
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ui_mode_tabs_width());
    ImGui::SetCursorPosY(y);
    if (ui_mode_tabs(false, &g_settings.lang)) settings_save(g_settings);
    // El formulario en una columna centrada (la ventana suele estar maximizada).
    float width = std::min(760.0f, ImGui::GetContentRegionAvail().x);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - width) / 2);
    ui_halo_panel_begin("##join", "join_title", ImVec2(width, 0));
    ImGui::TextDisabled("%s", T("Connect to the host through Radmin VPN.", "Conéctate al host por Radmin VPN."));

    ui_halo_text("host_ip", 22, k_text);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##host", T("The host gives it to you (shown at the top of their Co Op Evolved)",
                                         "Te la da el host (sale arriba en su Co Op Evolved)"),
                             g_host_text, sizeof(g_host_text), ImGuiInputTextFlags_CharsNoBlank);
    ui_halo_text("your_name", 22, k_text);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##name", T("How the others will see you", "Cómo te verán los demás"), g_name_text,
                             sizeof(g_name_text));
    armor_color_control();
    skin_control(status);

    ui_halo_text("player", 22, k_text);
    for (int p = 2; p <= 4; ++p) {
        if (p > 2) ImGui::SameLine();
        char label[32];
        snprintf(label, sizeof(label), T("Player %d", "Jugador %d"), p);
        if (ImGui::RadioButton(label, g_settings.player == p)) g_settings.player = p;
    }
    ImGui::TextDisabled("%s", T("P2 = top right · P3 = bottom left · P4 = bottom right",
                                "J2 = arriba a la derecha · J3 = abajo a la izquierda · J4 = abajo a la derecha"));

    ui_halo_text("control", 22, k_text);
    if (ImGui::RadioButton(T("Controller", "Mando"), g_settings.control == ControlMode::gamepad))
        g_settings.control = ControlMode::gamepad;
    ImGui::SameLine();
    if (ImGui::RadioButton(T("Keyboard and mouse", "Teclado y mouse"), g_settings.control == ControlMode::keyboard_mouse))
        g_settings.control = ControlMode::keyboard_mouse;
    if (g_settings.control == ControlMode::gamepad && !input_gamepad_connected())
        ImGui::TextColored(k_orange, "%s", T("No controller detected.", "No se detecta ningún mando conectado."));
    if (g_settings.control == ControlMode::keyboard_mouse) {
        sensitivity_slider();
        direct_aim_control(status);
    }
    volume_controls();

    if (status.state == NetState::failed && !status.message.empty()) ImGui::TextColored(k_red, "%s", status.message.c_str());

    ImGui::Spacing();
    ImGui::BeginDisabled(g_host_text[0] == '\0');
    if (ui_halo_button("connect", ImVec2(ImGui::GetContentRegionAvail().x, 48), k_blue)) {
        g_settings.host = g_host_text;
        g_settings.nickname = g_name_text;
        settings_save(g_settings);
        net_connect(g_settings);
    }
    ImGui::EndDisabled();
    ui_halo_panel_end();
}

void draw_connecting() {
    ImGui::TextColored(k_green, "%s", T("Connecting...", "Conectando..."));
    ImGui::Text(T("Host %s  ·  Player %d", "Host %s  ·  Jugador %d"), g_settings.host.c_str(), g_settings.player);
    ImGui::Spacing();
    if (ImGui::Button(T("Cancel", "Cancelar"), ImVec2(-1, 40))) net_disconnect();
}

// Ir junto a otro jugador o suicidarse (con confirmación): lo hace el mod del host en el juego. Un host con una
// versión anterior ignora el pedido.
void actions_control(const NetStatus& status) {
    bool can = g_has_video && !status.watching && !status.video_stopped;
    ImGui::BeginDisabled(!can);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("Go to", "Ir junto a"));
    // Solo si el host deja que los amigos se teletransporten (casilla de su panel; apagada de fábrica).
    bool hovered = false;
    ImGui::BeginDisabled(!status.can_teleport);
    for (int target = 1; target <= 4; ++target) {
        if (target == g_settings.player) continue;
        ImGui::SameLine();
        char label[16];
        snprintf(label, sizeof(label), "P%d##go", target);
        if (ImGui::Button(label, ImVec2(60, 0))) {
            net_player_action(proto::Action::teleport, target);
            toast(T("Going to the other player...", "Yendo junto al otro jugador..."));
            g_show_menu = false;
        }
        hovered |= ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    }
    ImGui::EndDisabled();
    if (hovered && can && !status.can_teleport)
        ImGui::SetTooltip("%s", T("Only the host can teleport. They can allow it in their panel.",
                                  "Solo el host puede teletransportar. Puede permitirlo en su panel."));
    ImGui::SameLine();
    // Si quedó "fuera del mapa" (los demás no lo ven y no recibe daño): lo vuelve a meter.
    if (ImGui::Button(T("Reappear", "Reaparecer"))) {
        net_player_action(proto::Action::reappear);
        toast(T("Putting you back on the map...", "Volviendo a meterte en el mapa..."));
        g_show_menu = false;
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, k_kick);
    bool ask = ImGui::Button(T("Suicide", "Suicidarse"));
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !can)
        ImGui::SetTooltip("%s", T("Only while you play in the mission.", "Solo mientras juegas en la misión."));
    // La confirmación se abre solo con el clic. No se recuerda el pedido en una variable: si el menú se cerraba con
    // F2 quedaba puesta, y la confirmación volvía a salir sola al abrirlo otra vez. (ImGui cierra la que estaba
    // abierta cuando el menú deja de dibujarse.)
    if (ask) ImGui::OpenPopup("##suicide");
    if (ImGui::BeginPopup("##suicide")) {
        ImGui::TextUnformatted(T("Your character dies and comes back like after any death.",
                                 "Tu personaje muere y reaparece como después de cualquier muerte."));
        ImGui::BeginDisabled(!can);  // dejó de jugar en la misión con la confirmación ya abierta
        if (ImGui::Button(T("Suicide", "Suicidarse"), ImVec2(140, 0))) {
            net_player_action(proto::Action::suicide);
            g_show_menu = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel", "Cancelar"), ImVec2(140, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// Panel de partida (F2, o mientras no llega el video).
void draw_ingame_panel(const NetStatus& status) {
    ImGui::TextColored(k_green, T("CONNECTED  ·  PLAYER %d", "CONECTADO  ·  JUGADOR %d"), g_settings.player);
    if (status.ping_ms >= 0)
        ImGui::Text("Ping %d ms  ·  video %u fps", status.ping_ms, status.video_fps);
    else
        ImGui::TextUnformatted(T("Measuring ping...", "Midiendo ping..."));
    if (!g_has_video) {
        if (!g_decoder_error.empty())
            ImGui::TextColored(k_red, "%s", g_decoder_error.c_str());
        else
            ImGui::TextColored(k_orange, "%s", T("Waiting for video... The host must have MCC open with Co Op Evolved.",
                                                 "Esperando el video... El host tiene que tener MCC abierto con Co Op Evolved."));
        // El sonido llega (MCC está abierto) pero el video no. El video sale del juego por otro puerto del host: o el
        // juego del host no lo produce (su panel dice 0 fps), o lo frena el firewall de este PC.
        if (status.video_blocked) {
            ImGui::PushTextWrapPos(0.0f);  // texto largo: que se corte en el borde de la ventana
            ImGui::TextColored(k_orange, "%s",
                               T("Sound from the host is arriving but video is not. Ask the host to look at your card "
                                 "in their panel: if it says \"no video yet\" or \"video 0 fps\", the problem is on the "
                                 "host's PC. If it shows more than 0 fps, the firewall on this PC is probably blocking "
                                 "the video: allow CoOpEvolved.exe (private and public networks).",
                                 "Llega el sonido del host pero no el video. Pídele al host que mire tu tarjeta en su "
                                 "panel: si dice \"sin video todavía\" o \"video 0 fps\", el problema está en el PC del "
                                 "host. Si muestra más de 0 fps, seguramente lo bloquea el firewall de este PC: "
                                 "permite CoOpEvolved.exe (redes privadas y públicas)."));
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::Separator();
    actions_control(status);
    ImGui::Separator();
    armor_color_control();
    skin_control(status);
    volume_controls();
    subtitles_control(status);
    if (g_settings.control == ControlMode::gamepad) {
        if (input_gamepad_connected())
            ImGui::TextUnformatted(T("Using your controller.", "Usando tu mando."));
        else
            ImGui::TextColored(k_orange, "%s", T("No controller detected: plug it in.", "No se detecta ningún mando: conéctalo."));
    } else {
        ImGui::TextDisabled("%s", T("Click the video to capture the mouse · Esc releases it · + / - sensitivity",
                                    "Clic en el video para capturar el mouse · Esc lo suelta · + / - sensibilidad"));
        sensitivity_slider();
        direct_aim_control(status);
        if (ImGui::CollapsingHeader(T("Keyboard controls", "Controles del teclado"))) {
            ImGui::PushTextWrapPos(0.0f);  // en el menú F2 (560 de ancho) dos líneas se cortaban
            ImGui::TextDisabled("%s", T(
                "WASD move · Mouse aim · Left click shoot · Right click grenade\n"
                "Space jump · E action (vehicles, pick up) · R reload · F/V melee · Q or wheel switch weapon\n"
                "G switch grenade · Ctrl/C crouch · Z or middle click zoom\n"
                "1 or Up flashlight · 2-4 or other arrows d-pad · Tab scoreboard · only the host can pause",
                "WASD moverse · Mouse apuntar · Clic izq. disparar · Clic der. granada\n"
                "Espacio saltar · E acción (vehículos, recoger) · R recargar · F/V golpe · Q o rueda cambiar arma\n"
                "G cambiar granada · Ctrl/C agacharse · Z o clic central zoom\n"
                "1 o flecha arriba linterna · 2-4 o las otras flechas cruceta · Tab marcador · solo el host puede pausar"));
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::TextDisabled("%s", T("F1 stats · F2 this menu · F3 mute · F11 full screen",
                                "F1 estadísticas · F2 este menú · F3 silenciar · F11 pantalla completa"));
    ImGui::Spacing();
    if (ImGui::Button(T("Disconnect", "Desconectar"), ImVec2(-1, 40))) {
        input_set_captured(false);
        net_disconnect();
    }
}

void draw_stats(const NetStatus& status) {
    ImGui::SetNextWindowPos(ImVec2(12, 12));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##stats", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::Text("Ping %d ms", status.ping_ms);
    ImGui::Text("Video %u fps · %.1f Mbps", status.video_fps, status.video_kbps / 1000.0);
    if (g_decoder) ImGui::Text(T("Decode %.1f ms · %ux%u", "Decodificar %.1f ms · %ux%u"), g_decoder->last_decode_ms(), g_decoder->width(), g_decoder->height());
    ImGui::Text(T("Lost frames %u", "Fotogramas perdidos %u"), status.frames_lost);
    ImGui::Text(T("Inputs %u/s", "Controles %u/s"), status.sent_per_second);
    ImGui::End();
}

void decode_pending_frames() {
    static std::vector<VideoFrame> frames;
    net_take_frames(frames);
    if (frames.empty()) return;
    if (!g_decoder && g_decoder_error.empty()) {
        auto decoder = std::make_unique<Decoder>();
        if (decoder->init(g_device, g_decoder_error)) {
            g_decoder = std::move(decoder);
            log_write("Decodificador NVDEC listo");
        } else {
            log_write("Decodificador: %s", g_decoder_error.c_str());
        }
    }
    if (!g_decoder) return;
    // Hay que decodificarlos todos y en orden (cada uno depende del anterior); solo se ve el último.
    for (VideoFrame& frame : frames) {
        if (g_decoder->decode(frame.data.data(), frame.data.size())) {
            if (!g_has_video) {
                log_write("Primer fotograma de video: %ux%u", g_decoder->width(), g_decoder->height());
                g_has_video = true;
                g_fullscreen_pending = true;  // lo hace el bucle principal (ver ahí)
                g_show_menu = false;
                toast(T("F2 menu · F1 stats · F3 mute · F11 full screen", "F2 menú · F1 estadísticas · F3 silenciar · F11 pantalla completa"));
            }
        } else if (frame.keyframe || g_has_video) {
            net_request_keyframe();
        }
    }
    frames.clear();
}

}  // namespace

int client_main(HINSTANCE instance) {
    log_init(L"coopevolved-cliente.log");
    log_write("Co Op Evolved Cliente iniciado (protocolo %u)", proto::k_version);
    // Windows 11 ignora timeBeginPeriod en apps tapadas o minimizadas: el control saldría cada ~16 ms en vez
    // de cada 4. Esto le pide que lo respete siempre.
    PROCESS_POWER_THROTTLING_STATE throttling{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                              PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling, sizeof(throttling));
    g_settings = settings_load();
    g_lang = g_settings.lang;
    audio_start();
    apply_audio_settings();
    strncpy_s(g_host_text, g_settings.host.c_str(), _TRUNCATE);
    strncpy_s(g_name_text, g_settings.nickname.c_str(), _TRUNCATE);

    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, window_proc, 0, 0, instance, LoadIconW(instance, MAKEINTRESOURCEW(1)),
                   LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"CoOpEvolvedClient", nullptr};
    RegisterClassExW(&wc);
    g_window = CreateWindowW(wc.lpszClassName, T(L"Halo: Co Op Evolved - Client", L"Halo: Co Op Evolved - Cliente"), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 640, 740,
                             nullptr, nullptr, instance, nullptr);
    if (!create_device(g_window)) {
        MessageBoxW(nullptr, T(L"Could not start Direct3D 11.", L"No se pudo iniciar Direct3D 11."), L"Halo: Co Op Evolved", MB_ICONERROR);
        audio_stop();  // su hilo ya está corriendo: salir sin esperarlo termina el programa de forma anormal
        return 1;
    }
    g_renderer.init(g_device);
    ShowWindow(g_window, SW_SHOWMAXIMIZED);  // siempre maximizada
    input_init(g_window);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ui_load_font(19.0f);
    ui_halo_set_tab_font(ui_load_tab_font(20.0f));
    ui_apply_style();
    ImGui_ImplWin32_Init(g_window);
    ImGui_ImplDX11_Init(g_device, g_context);
    ui_halo_init(g_device);

    // Pruebas automáticas: COOPEVOLVED_AUTOCONNECT=1 conecta al abrir con lo guardado en el .ini.
    if (GetEnvironmentVariableW(L"COOPEVOLVED_AUTOCONNECT", nullptr, 0) && !g_settings.host.empty())
        net_connect(g_settings);

    NetState previous_state = NetState::idle;
    bool running = true;
    while (running) {
        // Conectado: despertar en cuanto llega un fotograma. En el menú, ~60 veces por segundo.
        NetStatus status = net_status();
        bool connected = status.state == NetState::connected;
        HANDLE frame_event = net_frame_event();
        MsgWaitForMultipleObjects(1, &frame_event, FALSE, connected ? 8 : 16, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;

        status = net_status();
        connected = status.state == NetState::connected;
        if (status.state != previous_state) {
            static const char* k_names[] = {"desconectado", "conectando", "conectado", "error"};
            log_write("Estado: %s%s%s", k_names[int(status.state)], status.message.empty() ? "" : " - ",
                      status.message.c_str());
        }
        // En partida, que Windows no apague la pantalla ni suspenda el PC: jugando con mando no hay teclado ni mouse,
        // y el mando no le cuenta como actividad. Siempre desde este hilo: el pedido queda a nombre del hilo.
        if (connected != (previous_state == NetState::connected))
            SetThreadExecutionState(connected ? ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED
                                              : ES_CONTINUOUS);
        // Sensibilidad cambiada con + / -: se guarda cuando pasa medio segundo sin más cambios.
        if (g_sensitivity_changed && GetTickCount64() - g_sensitivity_changed >= 500) {
            g_sensitivity_changed = 0;
            settings_save(g_settings);
        }
        static ULONGLONG last_stats = 0;
        if (connected && GetTickCount64() - last_stats > 5000) {
            last_stats = GetTickCount64();
            AudioStats audio = audio_take_stats();
            log_write("Ping %d ms · video %u fps %.1f Mbps · perdidos %u · decodificar %.1f ms · controles %u/s · "
                      "audio %u paquetes en 5 s, %u rellenados, colchón %u ms",
                      status.ping_ms, status.video_fps, status.video_kbps / 1000.0, status.frames_lost,
                      g_decoder ? g_decoder->last_decode_ms() : 0.0, status.sent_per_second, audio.packets,
                      audio.concealed, audio.buffered_ms);
        }
        if (!connected && previous_state == NetState::connected) {
            // Fin de la partida: volver al menú en ventana.
            input_set_captured(false);
            set_fullscreen(false);
            g_decoder.reset();
            g_decoder_error.clear();
            g_has_video = false;
            g_fullscreen_pending = false;
            g_show_menu = false;
        }
        previous_state = status.state;
        if (connected) decode_pending_frames();
        // Pantalla completa al llegar el video. Con la ventana minimizada no: se guardaría "minimizada" como el
        // estado al que volver (al terminar la partida la ventana se minimizaría sola) y se le cambiaría el tamaño
        // estando minimizada. Queda pendiente hasta que el usuario la vuelva a abrir.
        if (g_fullscreen_pending && !IsIconic(g_window)) {
            g_fullscreen_pending = false;
            set_fullscreen(true);
        }
        // Aviso cuando la mira directa empieza a funcionar (el host encontró las cámaras), también si vuelve después
        // de un cambio de nivel o de recargar la misión.
        static bool aim_was_active = false;
        bool aim_active = connected && status.direct_aim;
        if (aim_active && !aim_was_active && g_has_video)
            toast(T("Mouse enabled: you can aim with the mouse", "Mouse activado: puedes apuntar con el mouse"), 4.0f);
        if (aim_active || !connected) aim_was_active = aim_active;

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        if (!connected || !g_has_video) {
            ui_halo_background();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::SetNextWindowBgAlpha(0);
            ImGui::Begin("##main", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoBringToFrontOnFocus);
            switch (status.state) {
            case NetState::idle:
            case NetState::failed: draw_menu(status); break;
            case NetState::connecting: draw_connecting(); break;
            case NetState::connected: draw_ingame_panel(status); break;
            }
            ImGui::End();
        } else if (g_show_menu) {
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y / 2), ImGuiCond_Always,
                                    ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(std::min(560.0f, io.DisplaySize.x - 40), 0));
            ImGui::Begin(T("Menu###menu", "Menú###menu"), &g_show_menu, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
            draw_ingame_panel(status);
            ImGui::End();
        }
        if (connected && g_show_stats) draw_stats(status);
        if (connected && g_has_video && (status.watching || status.video_stopped)) {
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x / 2, 20), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
            ImGui::SetNextWindowBgAlpha(0.75f);
            ImGui::Begin("##watching", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoSavedSettings);
            // Sin video la imagen queda congelada en el último fotograma: que se sepa por qué. Desde acá no se
            // distingue si el host cerró MCC o si solo está cargando, así que no se afirma ninguna de las dos.
            if (status.video_stopped)
                ImGui::TextColored(k_orange, "%s",
                                   T("The host's game is not sending video: it may be closed or loading.",
                                     "El juego del host no está mandando video: puede estar cerrado o cargando."));
            else
                ImGui::TextColored(k_orange, "%s",
                                   T("You joined with the mission already started: you are watching. You will play "
                                     "when the host reloads the mission (F2 > Reload Mission).",
                                     "Entraste con la misión ya empezada: estás mirando. Jugarás cuando el host "
                                     "recargue la misión (F2 > Recargar misión)."));
            ImGui::End();
        }
        if (ImGui::GetTime() < g_toast_until) {
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y - 30), ImGuiCond_Always,
                                    ImVec2(0.5f, 1.0f));
            ImGui::SetNextWindowBgAlpha(0.7f);
            ImGui::Begin("##toast", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoSavedSettings);
            ImGui::TextUnformatted(g_toast);
            ImGui::End();
        }

        // Clic en el video con teclado y mouse: capturar.
        if (connected && g_has_video && !g_show_menu && g_settings.control == ControlMode::keyboard_mouse &&
            !input_captured() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse)
            input_set_captured(true);

        ImGui::Render();
        if (g_target) {  // null si no se pudo crear (dispositivo gráfico perdido): no hay dónde dibujar
            const float clear[4] = {0.0f, 0.0f, 0.0f, 1};
            g_context->OMSetRenderTargets(1, &g_target, nullptr);
            g_context->ClearRenderTargetView(g_target, g_has_video ? clear : k_background);
            if (g_has_video && g_decoder)
                g_renderer.draw(g_context, g_decoder->luma(), g_decoder->chroma(), g_decoder->width(),
                                g_decoder->height(), g_width, g_height);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }
        // Con video: presentar ya (sin esperar al refresco del monitor). En el menú: sincronizado.
        HRESULT presented = g_has_video ? g_swap_chain->Present(0, g_tearing ? DXGI_PRESENT_ALLOW_TEARING : 0)
                                        : g_swap_chain->Present(1, 0);
        if (presented == DXGI_ERROR_DEVICE_REMOVED || presented == DXGI_ERROR_DEVICE_RESET) {
            // El driver gráfico se reinició o se actualizó (o se quitó la GPU): con este dispositivo ya no se puede
            // dibujar nada más. Se avisa y se cierra por el camino normal, que le avisa al host. No se vuelve a
            // abrir solo: con un driver que falla siempre sería un bucle.
            log_write("Direct3D: se perdió el dispositivo gráfico (0x%08lX, motivo 0x%08lX)", presented,
                      g_device->GetDeviceRemovedReason());
            input_set_captured(false);
            net_disconnect();  // antes del aviso: que el personaje no siga jugando a ciegas mientras se lee
            MessageBoxW(g_window,
                        T(L"The graphics device stopped working (the graphics driver was restarted or updated).\n"
                          L"Co Op Evolved has to close: open it again to keep playing.",
                          L"El dispositivo gráfico dejó de funcionar (el driver gráfico se reinició o se actualizó).\n"
                          L"Co Op Evolved tiene que cerrarse: ábrelo de nuevo para seguir jugando."),
                        L"Halo: Co Op Evolved", MB_ICONERROR);
            running = false;
        }
        if (IsIconic(g_window)) Sleep(30);
    }

    SetThreadExecutionState(ES_CONTINUOUS);  // por si se cerró estando en partida
    if (g_sensitivity_changed) settings_save(g_settings);
    input_set_captured(false);
    net_disconnect();
    audio_stop();
    g_decoder.reset();
    ui_halo_release();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_target) g_target->Release();
    g_swap_chain->Release();
    g_context->Release();
    g_device->Release();
    return 0;
}
