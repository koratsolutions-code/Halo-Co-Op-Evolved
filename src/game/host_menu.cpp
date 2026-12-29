#include <winsock2.h>
#include <ws2tcpip.h>

#include "host_menu.h"
#include "coop_follow.h"
#include "friendly_fire.h"
#include "halo1_players.h"
#include "local_players.h"
#include "log.h"
#include "p1_view.h"
#include "skins.h"
#include "split_layout.h"
#include "video.h"

#include "../common/lang.h"
#include "../common/protocol.h"
#include "../common/ui_armor_color.h"
#include "../common/ui_skin.h"
#include "../common/ui_style.h"

#include <d3d11.h>
#include <xinput.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <cstring>

namespace {

// ImGui propio del menú (los nombres tienen el suyo: cada uno con su contexto y su estado).
ImGuiContext* g_imgui = nullptr;
ID3D11Device* g_device = nullptr;
ImGuiStyle g_base_style;  // el estilo a 1080p; se escala a la resolución del juego en cada cuadro
ULONGLONG g_imgui_retry = 0;  // el dibujo no se pudo armar: no se intenta otra vez antes de este momento

bool g_open = false;
bool g_f2_down = false, g_esc_down = false, g_b_down = false, g_back_used = false;
ULONGLONG g_back_since = 0;
bool g_popup_open = false;  // una lista o el selector de color abierto (B cierra eso, no el menú)
bool g_just_opened = false;  // el primer cuadro después de abrir: el menú toma el foco
LARGE_INTEGER g_last_frame{};

// Confirmaciones que se están preguntando. Están aquí y no dentro de las funciones que las dibujan porque set_open()
// las olvida cada vez que el menú se abre o se cierra: si no, una que quedó abierta al cerrarlo volvía sola al
// abrirlo otra vez (la de expulsar con el nombre de antes, y HostKick solo lleva el número del jugador).
int g_kick = 0;  // jugador a expulsar (2..4)
char g_kick_name[proto::k_nickname_size + 1] = {};
bool g_reload = false, g_suicide = false;

// Ancho de la columna de etiquetas de "Tú" a 1080p. "Color de armadura" mide 150 px y empieza después del margen de la
// ventana (18 px): con una columna de 150 terminaba debajo de su propia lista.
constexpr float k_label_width = 180;

// El mando físico del host. XINPUT1_3 está desviado (sus slots son los de los amigos): se lee con xinput1_4.
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XInputGetStateFn g_pad_get = nullptr;

SOCKET g_socket = INVALID_SOCKET;

// Lo que muestra el menú. Lo que llega del launcher solo se adopta cuando cambia (si no, un VideoConfig viejo que
// llega justo después de tocar algo lo volvería a su valor anterior por un momento).
struct Values {
    uint32_t armor = 0;
    int skin = 0;
    bool p1_subtitles = true, name_tags = true, full_cinematics = true, hide_subtitles = false,
         copy_subtitles = true, friends_teleport = false;
    unsigned friendly_fire = 0x0F;  // bit 0..3: jugadores 1..4 que pueden herir a los otros
};
Values g_shown, g_last_config;
bool g_have_config = false;

Values from_config(const proto::VideoConfig& config, const proto::HostRules& rules) {
    Values v;
    v.armor = armor_sanitize(config.armor_colors[0]);
    v.skin = config.skins[0] < k_skin_count ? config.skins[0] : 0;
    v.p1_subtitles = config.subtitles_for[0] != 0;
    v.name_tags = config.name_tags != 0;
    v.full_cinematics = config.full_cinematics != 0;
    v.hide_subtitles = config.hide_subtitles != 0;
    v.copy_subtitles = config.copy_subtitles != 0;
    v.friends_teleport = rules.friends_teleport != 0;
    v.friendly_fire = ~friendly_fire_off() & 0x0Fu;
    return v;
}

void adopt(const Values& incoming) {
    if (!g_have_config) {
        g_shown = incoming;
    } else {
        auto take = [&](auto field) {
            if (incoming.*field != g_last_config.*field) g_shown.*field = incoming.*field;
        };
        take(&Values::armor);
        take(&Values::skin);
        take(&Values::p1_subtitles);
        take(&Values::name_tags);
        take(&Values::full_cinematics);
        take(&Values::hide_subtitles);
        take(&Values::copy_subtitles);
        take(&Values::friends_teleport);
        take(&Values::friendly_fire);
    }
    g_last_config = incoming;
    g_have_config = true;
}

// Al launcher (el mismo puerto donde recibe el estado del video). Es local, pero por las dudas dos veces.
template <typename T>
void send_to_launcher(const T& message) {
    if (g_socket == INVALID_SOCKET) g_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_socket == INVALID_SOCKET) return;
    sockaddr_in launcher{};
    launcher.sin_family = AF_INET;
    launcher.sin_port = htons(proto::k_port);
    launcher.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < 2; ++i)
        sendto(g_socket, reinterpret_cast<const char*>(&message), sizeof(message), 0,
               reinterpret_cast<sockaddr*>(&launcher), sizeof(launcher));
}

void send_values() {
    proto::HostMenu menu;
    menu.armor_color = g_shown.armor;
    menu.skin = uint8_t(g_shown.skin);
    menu.p1_subtitles = g_shown.p1_subtitles ? 1 : 0;
    menu.name_tags = g_shown.name_tags ? 1 : 0;
    menu.full_cinematics = g_shown.full_cinematics ? 1 : 0;
    menu.hide_subtitles = g_shown.hide_subtitles ? 1 : 0;
    menu.copy_subtitles = g_shown.copy_subtitles ? 1 : 0;
    send_to_launcher(menu);
    proto::HostRules rules;
    rules.friends_teleport = g_shown.friends_teleport ? 1 : 0;
    send_to_launcher(rules);
    proto::FriendlyFire fire;
    fire.off = uint8_t(~g_shown.friendly_fire & 0x0Fu);
    send_to_launcher(fire);
}

bool game_in_foreground() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

bool read_pad(XINPUT_STATE& state) {
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        if (HMODULE xinput = LoadLibraryW(L"xinput1_4.dll"))
            g_pad_get = reinterpret_cast<XInputGetStateFn>(GetProcAddress(xinput, "XInputGetState"));
    }
    // Solo si los mandos de los amigos pasan por este DLL: si no, el slot 0 podría ser el mando de un amigo.
    if (!g_pad_get || !local_players_own_input()) return false;
    memset(&state, 0, sizeof(state));
    return g_pad_get(0, &state) == ERROR_SUCCESS;
}

void set_open(bool open) {
    if (open == g_open) return;
    g_open = open;
    g_just_opened = open;
    g_popup_open = false;
    g_kick = 0;  // ninguna confirmación sobrevive a abrir o cerrar el menú
    g_reload = g_suicide = false;
    local_players_block_host(open);
    log_write("Menú F2 del host: %s", open ? "abierto" : "cerrado");
}

// F2 / View 1 s abren y cierran; Esc cierra; B cierra (si no hay una lista abierta). Solo con el juego en primer
// plano.
void poll_toggle(bool pad_ok, const XINPUT_STATE& pad) {
    bool foreground = game_in_foreground();
    bool f2 = (GetAsyncKeyState(VK_F2) & 0x8000) != 0;
    if (f2 && !g_f2_down && foreground) set_open(!g_open);
    g_f2_down = f2;

    // Esc solo cierra (al pulsarla, no mientras sigue apretada): el jugador 1 recupera sus controles y, si MCC abre
    // su pausa con esa misma tecla, ya no queda debajo del menú recibiendo los mismos clics.
    bool esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    if (esc && !g_esc_down && g_open && foreground) set_open(false);
    g_esc_down = esc;

    bool back = pad_ok && (pad.Gamepad.wButtons & XINPUT_GAMEPAD_BACK);
    ULONGLONG now = GetTickCount64();
    if (!back) {
        g_back_since = 0;
        g_back_used = false;
    } else if (!g_back_since) {
        g_back_since = now;
    } else if (!g_back_used && now - g_back_since >= 1000 && foreground) {
        g_back_used = true;
        set_open(!g_open);
    }

    bool b = pad_ok && (pad.Gamepad.wButtons & XINPUT_GAMEPAD_B);
    if (b && !g_b_down && g_open && !g_popup_open && foreground) set_open(false);
    g_b_down = b;
}

bool ensure_imgui(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (g_imgui && g_device == device) return true;
    if (g_imgui) {  // el juego recreó el dispositivo
        ImGui::SetCurrentContext(g_imgui);
        ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(g_imgui);
        g_imgui = nullptr;
    }
    // Falló hace poco: no se arma todo otra vez en cada cuadro (cada intento lee la fuente y compila los shaders).
    if (GetTickCount64() < g_imgui_retry) return false;
    g_imgui = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_imgui);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.MouseDrawCursor = true;  // el cursor de Windows está escondido dentro del juego
    ui_apply_style();
    g_base_style = ImGui::GetStyle();
    ui_load_font(24);
    g_device = device;
    // La fuente, los shaders y la textura de la fuente se arman ya. ImGui los deja para el primer cuadro, y ahí un
    // fallo no se ve: ImGui::NewFrame() seguía con la fuente sin armar y leía un puntero nulo.
    bool ok = ImGui_ImplDX11_Init(device, context) && io.Fonts->Build() && ImGui_ImplDX11_CreateDeviceObjects();
    log_write("Menú F2 del host: dibujo %s", ok ? "listo" : "FALLÓ");
    if (!ok) {
        // Nada a medias: con g_imgui y g_device puestos, el cuadro siguiente daba true y el menú usaba un ImGui sin
        // su parte de DirectX.
        if (io.BackendRendererUserData) ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(g_imgui);
        g_imgui = nullptr;
        g_device = nullptr;
        g_imgui_retry = GetTickCount64() + 5000;
    }
    return ok;
}

// Teclado, mouse y mando del host hacia ImGui (sin desviar la ventana del juego: se leen directo).
void feed_input(IDXGISwapChain* swap_chain, const D3D11_TEXTURE2D_DESC& desc, bool pad_ok, const XINPUT_STATE& pad) {
    ImGuiIO& io = ImGui::GetIO();
    bool foreground = game_in_foreground();
    DXGI_SWAP_CHAIN_DESC sc{};
    swap_chain->GetDesc(&sc);
    POINT cursor;
    RECT client;
    if (foreground && sc.OutputWindow && GetCursorPos(&cursor) && ScreenToClient(sc.OutputWindow, &cursor) &&
        GetClientRect(sc.OutputWindow, &client) && client.right > 0 && client.bottom > 0) {
        io.AddMousePosEvent(float(cursor.x) * desc.Width / client.right, float(cursor.y) * desc.Height / client.bottom);
    }
    io.AddMouseButtonEvent(0, foreground && (GetAsyncKeyState(VK_LBUTTON) & 0x8000));

    // Esc no se le pasa a ImGui: cierra el menú entero (poll_toggle) y además puede abrir la pausa de MCC. Retroceso
    // hace de "volver" (cierra una lista abierta).
    static const struct {
        int vk;
        ImGuiKey key;
    } k_keys[] = {{VK_UP, ImGuiKey_UpArrow},     {VK_DOWN, ImGuiKey_DownArrow}, {VK_LEFT, ImGuiKey_LeftArrow},
                  {VK_RIGHT, ImGuiKey_RightArrow}, {VK_RETURN, ImGuiKey_Enter},  {VK_SPACE, ImGuiKey_Space},
                  {VK_TAB, ImGuiKey_Tab},         {VK_BACK, ImGuiKey_Escape},    {VK_SHIFT, ImGuiMod_Shift}};
    for (const auto& k : k_keys) io.AddKeyEvent(k.key, foreground && (GetAsyncKeyState(k.vk) & 0x8000));

    WORD buttons = pad_ok && foreground ? pad.Gamepad.wButtons : 0;
    io.AddKeyEvent(ImGuiKey_GamepadDpadUp, buttons & XINPUT_GAMEPAD_DPAD_UP);
    io.AddKeyEvent(ImGuiKey_GamepadDpadDown, buttons & XINPUT_GAMEPAD_DPAD_DOWN);
    io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, buttons & XINPUT_GAMEPAD_DPAD_LEFT);
    io.AddKeyEvent(ImGuiKey_GamepadDpadRight, buttons & XINPUT_GAMEPAD_DPAD_RIGHT);
    io.AddKeyEvent(ImGuiKey_GamepadFaceDown, buttons & XINPUT_GAMEPAD_A);
    io.AddKeyEvent(ImGuiKey_GamepadFaceRight, buttons & XINPUT_GAMEPAD_B);
    float lx = pad_ok && foreground ? pad.Gamepad.sThumbLX / 32767.0f : 0;
    float ly = pad_ok && foreground ? pad.Gamepad.sThumbLY / 32767.0f : 0;
    auto stick = [&](ImGuiKey key, float v) {
        float amount = std::clamp((v - 0.35f) / 0.65f, 0.0f, 1.0f);
        io.AddKeyAnalogEvent(key, amount > 0.1f, amount);
    };
    stick(ImGuiKey_GamepadLStickUp, ly);
    stick(ImGuiKey_GamepadLStickDown, -ly);
    stick(ImGuiKey_GamepadLStickLeft, -lx);
    stick(ImGuiKey_GamepadLStickRight, lx);
}

void section(const char* text) {
    ImGui::Spacing();
    ImGui::TextColored(k_cyan, "%s", text);
    ImGui::Separator();
}

// Lo que mide un botón con ese texto: el texto más el relleno del marco, como los botones a los que ImGui no se les da
// tamaño. Los anchos fijos en píxeles cortaban el texto en español ("Reaparecer" en un botón de 80).
float button_width(const char* label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
}

// Suicidarse (con confirmación) o ir junto a otro jugador de la misión. Se hace en el próximo cuadro del juego
// (coop_follow.cpp) y el menú se cierra para que se vea.
void draw_actions(float scale) {
    float label_w = k_label_width * scale;
    const char* reappear_label = T("Reappear", "Reaparecer");
    const char* suicide_label = T("Suicide", "Suicidarse");
    // Tres columnas iguales, del ancho que pida el texto más largo: P2, P3 y P4 arriba; abajo "Reaparecer" ocupa una
    // y "Suicidarse" las otras dos.
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    float column_w = std::max({button_width("P2"), button_width("P3"), button_width("P4"),
                               button_width(reappear_label), (button_width(suicide_label) - spacing) / 2});
    int players = split_player_count();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("Go to", "Ir junto a"));
    ImGui::SameLine(label_w);
    for (int target = 2; target <= 4; ++target) {
        if (target > 2) ImGui::SameLine();
        ImGui::BeginDisabled(target > players);
        char label[16];
        snprintf(label, sizeof(label), "P%d##go", target);
        if (ImGui::Button(label, ImVec2(column_w, 0))) {
            coop_follow_teleport(1, target);
            log_write("Menú F2 del host: J1 va junto a J%d", target);
            set_open(false);
        }
        ImGui::EndDisabled();
    }
    ImGui::SetCursorPosX(label_w);  // debajo de los botones de "Ir junto a"
    // Volver a meterse en el mapa (si quedó "fuera del mapa": los demás no lo ven y no recibe daño).
    if (ImGui::Button(reappear_label, ImVec2(column_w, 0))) {
        coop_follow_reappear(1);
        log_write("Menú F2 del host: J1 vuelve a entrar en el mapa");
        set_open(false);
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, k_kick);
    // La pregunta se abre solo al tocar el botón. Abrirla en cada cuadro la volvía a abrir después de cerrarla con B o
    // haciendo clic afuera, con el cursor otra vez en "Suicidarse" (igual en expulsar y recargar).
    if (ImGui::Button(suicide_label, ImVec2(column_w * 2 + spacing, 0))) {
        g_suicide = true;
        ImGui::OpenPopup("##suicide");
    }
    ImGui::PopStyleColor();
    // Solo si se sigue preguntando: un cuadro que hubiera quedado abierto en ImGui no se dibuja (igual abajo).
    if (g_suicide && ImGui::BeginPopup("##suicide")) {
        ImGui::TextUnformatted(T("Your character dies and comes back like after any death.",
                                 "Tu personaje muere y reaparece como después de cualquier muerte."));
        if (ImGui::Button(T("Suicide", "Suicidarse"), ImVec2(140 * scale, 0))) {
            coop_follow_suicide(1);
            log_write("Menú F2 del host: J1 se suicida");
            g_suicide = false;
            ImGui::CloseCurrentPopup();
            set_open(false);
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel", "Cancelar"), ImVec2(140 * scale, 0))) {
            g_suicide = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else {
        g_suicide = false;
    }
}

// true si algo cambió (hay que avisar al launcher).
bool draw_menu(const proto::VideoConfig& config, bool have_config, float scale) {
    bool changed = false;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Size.x / 2, viewport->Size.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(780 * scale, 0), ImGuiCond_Always);
    if (g_just_opened) ImGui::SetNextWindowFocus();
    g_just_opened = false;
    ImGui::Begin("##host_menu", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::TextColored(k_cyan, "CO OP EVOLVED");
    ImGui::SameLine();
    ImGui::TextColored(k_muted, "%s", T("·  Player 1", "·  Jugador 1"));
    ImGui::TextColored(k_muted, "%s",
                       T("F2, Esc or B: close  ·  arrows / D-pad and Enter / A to move",
                         "F2, Esc o B: cerrar  ·  flechas / cruceta y Enter / A para moverte"));

    section(T("You", "Tú"));
    float label_w = k_label_width * scale;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("Armor color", "Color de armadura"));
    ImGui::SameLine(label_w);
    if (ui_armor_color_combo("##armor", &g_shown.armor, -1)) changed = true;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("Skin", "Skin"));
    ImGui::SameLine(label_w);
    if (ui_skin_combo("##skin", &g_shown.skin, -1, skins_available())) changed = true;
    draw_actions(scale);

    section(T("Screen", "Pantalla"));
    bool full = p1_view_enabled();
    if (ImGui::Checkbox(T("Player 1 full screen (F6)", "Jugador 1 a pantalla completa (F6)"), &full)) p1_view_set(full);
    ImGui::SameLine(0, 24 * scale);  // en la misma fila: a 1080p, con otra más, "Recargar misión" quedaba fuera
    changed |= ImGui::Checkbox(T("Show names over players", "Mostrar nombres sobre los jugadores"), &g_shown.name_tags);
    changed |= ImGui::Checkbox(T("Full-screen cutscenes for friends", "Cinemáticas completas para los amigos"),
                               &g_shown.full_cinematics);

    section(T("Subtitles", "Subtítulos"));
    changed |= ImGui::Checkbox(T("Hide MCC subtitles (everyone)", "Ocultar los subtítulos de MCC (todos)"),
                               &g_shown.hide_subtitles);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("Applies when a mission starts.", "Vale al empezar una misión."));
    ImGui::BeginDisabled(g_shown.hide_subtitles);
    changed |= ImGui::Checkbox(T("Subtitles for each player", "Subtítulos para cada jugador"), &g_shown.copy_subtitles);
    ImGui::BeginDisabled(!g_shown.copy_subtitles);
    changed |= ImGui::Checkbox(T("Also in my part (full screen F6)", "También en mi parte (pantalla completa F6)"),
                               &g_shown.p1_subtitles);
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    section(T("Players", "Jugadores"));
    changed |= ImGui::Checkbox(T("Friends can teleport", "Los amigos pueden teletransportarse"),
                               &g_shown.friends_teleport);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("On: your friends can use \"Go to\" in their F2 menu. You always can.",
                                  "Activado: tus amigos pueden usar \"Ir junto a\" en su menú F2. Tú siempre puedes."));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Friendly fire");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("Unticked: that player cannot hurt the other players.",
                                  "Sin marcar: ese jugador no puede herir a los otros jugadores."));
    for (int p = 0; p < 4; ++p) {
        ImGui::SameLine(label_w + p * 110 * scale);
        char label[16];
        snprintf(label, sizeof(label), "P%d##fire", p + 1);
        changed |= ImGui::CheckboxFlags(label, &g_shown.friendly_fire, 1u << p);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(g_shown.friendly_fire & (1u << p)
                                  ? T("P%d can hurt the other players.", "P%d puede herir a los otros jugadores.")
                                  : T("P%d cannot hurt the other players.", "P%d no puede herir a los otros jugadores."),
                              p + 1);
    }
    bool ask_kick = false;
    for (int i = 0; i < 3; ++i) {
        bool connected = have_config && config.targets[i].active;
        char name[proto::k_nickname_size + 1] = {};
        memcpy(name, config.names[i + 1], proto::k_nickname_size);
        // El amigo se fue (o entró otro en su lugar) con la pregunta de expulsarlo abierta: ya no vale. HostKick solo
        // lleva el número del jugador, así que confirmarla expulsaría a quien esté ahora en ese lugar.
        if (g_kick == i + 2 && (!connected || strcmp(name, g_kick_name) != 0)) g_kick = 0;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("P%d", i + 2);
        ImGui::SameLine(60 * scale);
        // Si se desconectó con la misión empezada, su personaje sigue ahí: también se lo puede mover o matar.
        bool in_mission = i + 2 <= split_player_count() && halo1_mission_loaded();
        if (connected || in_mission) {
            // Botones a la derecha, cada uno del ancho de su texto: Reaparecer, Teletransportar, Matar, Expulsar.
            const char* reappear_label = T("Reappear", "Reaparecer");
            const char* teleport_label = T("Teleport", "Teletransportar");
            const char* kill_label = T("Kill", "Matar");
            const char* kick_label = T("Kick", "Expulsar");
            const ImGuiStyle& style = ImGui::GetStyle();
            float buttons = button_width(reappear_label) + button_width(teleport_label) + button_width(kill_label) +
                            button_width(kick_label) + style.ItemSpacing.x * 3;
            float buttons_x = ImGui::GetContentRegionMax().x - buttons;
            // El nombre llega hasta donde empiezan los botones: uno muy largo se corta ahí en vez de quedar debajo.
            ImVec2 name_at = ImGui::GetCursorScreenPos();
            ImGui::PushClipRect(name_at,
                                ImVec2(ImGui::GetWindowPos().x + buttons_x - style.ItemSpacing.x,
                                       name_at.y + ImGui::GetFrameHeight()),
                                true);
            if (connected)
                ImGui::TextColored(k_green, "%s", name[0] ? name : T("connected", "conectado"));
            else
                ImGui::TextColored(k_muted, "%s", T("not connected", "sin conectar"));
            ImGui::PopClipRect();
            ImGui::SameLine(buttons_x);
            ImGui::PushID(i);
            ImGui::BeginDisabled(!in_mission);
            // Volver a meterlo en el mapa (si quedó invisible para los demás y sin recibir daño).
            if (ImGui::Button(reappear_label)) {
                coop_follow_reappear(i + 2);
                log_write("Menú F2 del host: J%d vuelve a entrar en el mapa", i + 2);
            }
            ImGui::SameLine();
            // Llevarlo junto al jugador 1 (por ejemplo, si quedó atascado o fuera del mapa).
            if (ImGui::Button(teleport_label)) {
                coop_follow_teleport(i + 2, 1);
                log_write("Menú F2 del host: llevar a J%d junto a J1", i + 2);
            }
            ImGui::SameLine();
            // Matar a su personaje: reaparece como después de cualquier muerte.
            if (ImGui::Button(kill_label)) {
                coop_follow_suicide(i + 2);
                log_write("Menú F2 del host: matar a J%d", i + 2);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!connected);
            ImGui::PushStyleColor(ImGuiCol_Button, k_kick);
            if (ImGui::Button(kick_label)) {
                g_kick = i + 2;
                memcpy(g_kick_name, name, sizeof(g_kick_name));
                ask_kick = true;
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::PopID();
        } else {
            ImGui::TextColored(k_muted, "%s", T("not connected", "sin conectar"));
        }
    }
    if (ask_kick) ImGui::OpenPopup("##kick");  // afuera del PushID de cada amigo: el cuadro se busca con este nombre
    if (g_kick && ImGui::BeginPopup("##kick")) {
        ImGui::Text(T("Kick P%d (%s)? They can connect again.", "¿Expulsar a P%d (%s)? Puede volver a conectarse."),
                    g_kick, g_kick_name[0] ? g_kick_name : "?");
        if (ImGui::Button(T("Kick", "Expulsar"), ImVec2(140 * scale, 0))) {
            proto::HostKick kick;
            kick.player = uint8_t(g_kick);
            send_to_launcher(kick);
            log_write("Menú F2 del host: expulsar a J%d", g_kick);
            g_kick = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel", "Cancelar"), ImVec2(140 * scale, 0))) {
            g_kick = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else {
        g_kick = 0;  // se cerró con B o haciendo clic afuera
    }
    // Recargar la misión: así entran los amigos que se conectaron con la misión empezada.
    ImGui::Spacing();
    if (int waiting = local_players_waiting())
        ImGui::TextColored(k_orange, T("%d friend(s) waiting to join the mission.", "%d amigo(s) esperando entrar a la misión."),
                           waiting);
    // Solo con alguien esperando: si la cantidad de jugadores no cambia, MCC deja su pantalla de carga encima.
    bool can_reload = local_players_waiting() > 0;
    ImGui::BeginDisabled(!can_reload);
    if (ImGui::Button(T("Reload Mission", "Recargar misión"), ImVec2(-1, 0))) {
        g_reload = true;
        ImGui::OpenPopup("##reload");
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", can_reload ? T("Starts the mission again with everyone connected.",
                                               "Empieza la misión otra vez con todos los conectados.")
                                           : T("Available during a mission when a friend is waiting to join.\n"
                                               "To restart without new friends, use Restart in MCC's pause menu.",
                                               "Disponible en una misión cuando un amigo espera entrar.\n"
                                               "Para reiniciar sin amigos nuevos, usa Reiniciar en la pausa de MCC."));
    if (!can_reload) g_reload = false;
    if (g_reload && ImGui::BeginPopup("##reload")) {
        ImGui::TextUnformatted(T("The mission starts again from the beginning with everyone connected.",
                                 "La misión empieza otra vez desde el principio con todos los conectados."));
        ImGui::TextColored(k_muted, "%s",
                           T("Progress since the start of the mission is lost.",
                             "Se pierde lo avanzado desde el inicio de la misión."));
        if (ImGui::Button(T("Reload", "Recargar"), ImVec2(140 * scale, 0))) {
            local_players_reload_mission();
            log_write("Menú F2 del host: recargar la misión");
            g_reload = false;
            ImGui::CloseCurrentPopup();
            set_open(false);
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel", "Cancelar"), ImVec2(140 * scale, 0))) {
            g_reload = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else {
        g_reload = false;
    }
    if (!have_config)
        ImGui::TextColored(k_orange, "%s",
                           T("Co Op Evolved is closed: changes are not saved.",
                             "Co Op Evolved está cerrado: los cambios no se guardan."));

    g_popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    ImGui::End();
    return changed;
}

// Con el menú cerrado: aviso arriba al centro si hay amigos esperando entrar (solo lo ve el host).
void draw_waiting_notice(int waiting, float scale) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Size.x / 2, 40 * scale), ImGuiCond_Always, ImVec2(0.5f, 0));
    ImGui::SetNextWindowBgAlpha(0.75f);
    ImGui::Begin("##waiting", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextColored(k_orange,
                       T("%d friend(s) waiting to join  ·  F2 > Reload Mission",
                         "%d amigo(s) esperando entrar  ·  F2 > Recargar misión"),
                       waiting);
    ImGui::End();
}

}  // namespace

void host_menu_draw(IDXGISwapChain* swap_chain) {
    XINPUT_STATE pad{};
    bool pad_ok = read_pad(pad);
    poll_toggle(pad_ok, pad);

    proto::VideoConfig config;
    bool have_config = video_config(config);
    if (have_config) {
        proto::HostRules rules;
        video_host_rules(rules);  // si todavía no llegó: apagado, como de fábrica
        adopt(from_config(config, rules));
        g_lang = config.lang == 1 ? Lang::es : Lang::en;
    } else {
        // Co Op Evolved Host no está (cerrado, o callado más de 1,5 s): lo que se toque ahora no se guarda. Cuando
        // vuelva, el menú toma entero lo que él diga; si no, se quedaba mostrando esos cambios (distinto de lo que
        // hace el juego) y el próximo cambio los mandaba todos.
        g_have_config = false;
    }
    int waiting = g_open ? 0 : local_players_waiting();
    if (!g_open && !waiting) return;

    ID3D11Device* device = nullptr;
    if (FAILED(swap_chain->GetDevice(IID_PPV_ARGS(&device)))) return;
    ID3D11DeviceContext* context = nullptr;
    device->GetImmediateContext(&context);
    ID3D11Texture2D* backbuffer = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    if (ensure_imgui(device, context) && SUCCEEDED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&backbuffer))) &&
        SUCCEEDED(device->CreateRenderTargetView(backbuffer, nullptr, &rtv))) {
        D3D11_TEXTURE2D_DESC desc;
        backbuffer->GetDesc(&desc);
        ImGui::SetCurrentContext(g_imgui);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(desc.Width), float(desc.Height));
        LARGE_INTEGER now, frequency;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        float dt = g_last_frame.QuadPart ? float(now.QuadPart - g_last_frame.QuadPart) / float(frequency.QuadPart) : 0;
        g_last_frame = now;
        io.DeltaTime = std::clamp(dt, 0.001f, 0.1f);
        float scale = std::clamp(float(desc.Height) / 1080.0f, 0.7f, 2.0f);
        ImGui::GetStyle() = g_base_style;
        ImGui::GetStyle().ScaleAllSizes(scale);
        io.FontGlobalScale = scale;
        io.MouseDrawCursor = g_open;  // el aviso no usa el mouse
        if (g_open) feed_input(swap_chain, desc, pad_ok, pad);

        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        if (!g_open)
            draw_waiting_notice(waiting, scale);
        else if (draw_menu(config, have_config, scale))
            send_values();
        ImGui::Render();
        // Guardamos y restauramos los render targets del juego (el backend de ImGui restaura el resto del estado).
        ID3D11RenderTargetView* old_rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
        ID3D11DepthStencilView* old_dsv = nullptr;
        context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtvs, &old_dsv);
        context->OMSetRenderTargets(1, &rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtvs, old_dsv);
        for (auto* old : old_rtvs)
            if (old) old->Release();
        if (old_dsv) old_dsv->Release();
    }
    if (rtv) rtv->Release();
    if (backbuffer) backbuffer->Release();
    context->Release();
    device->Release();
}
