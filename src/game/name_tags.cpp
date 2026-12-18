#include "name_tags.h"
#include "cinematic.h"
#include "halo1_players.h"
#include "log.h"
#include "split_layout.h"
#include "video.h"

#include <d3d11.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>

namespace {

// Altura de los ojos sobre los pies (cámara en primera persona de Master Chief, de pie) y del nombre sobre
// el centro del cuerpo, en unidades de Halo (1 unidad ≈ 3 m).
constexpr float k_eye_height = 0.62f;
constexpr float k_label_height = 0.42f;
// Sentado en un vehículo, la posición de los pies es relativa al vehículo y no sirve: los ojos se calculan desde el
// centro del cuerpo, que siempre está en coordenadas del mundo. Es una aproximación (la cámara del conductor va
// detrás del vehículo): los nombres de los que están lejos quedan bien, los del mismo vehículo no tanto.
constexpr float k_seated_eye_height = 0.3f;

// ImGui propio (otro DLL cargado en el juego puede tener el suyo; cada uno usa su contexto).
ImGuiContext* g_imgui = nullptr;
ID3D11Device* g_device = nullptr;
ImFont* g_font = nullptr;
ULONGLONG g_imgui_retry = 0;  // después de un fallo, no antes de este momento (GetTickCount64)

bool ensure_imgui(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (g_imgui && g_device == device) return true;
    if (g_imgui) {  // el juego recreó el dispositivo
        ImGui::SetCurrentContext(g_imgui);
        ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(g_imgui);
        g_imgui = nullptr;
        g_font = nullptr;
    }
    // Falló hace poco: no se arma todo otra vez en cada cuadro (cada intento lee la fuente y compila los shaders).
    if (GetTickCount64() < g_imgui_retry) return false;
    g_imgui = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_imgui);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0};
    char font[MAX_PATH] = "";
    GetWindowsDirectoryA(font, MAX_PATH);
    strcat_s(font, "\\Fonts\\segoeuib.ttf");
    g_font = io.Fonts->AddFontFromFileTTF(font, 30.0f, nullptr, ranges);
    if (!g_font) g_font = io.Fonts->AddFontDefault();
    g_device = device;
    // La fuente, los shaders y la textura de la fuente se arman ya (ImGui los deja para el primer cuadro, y ahí un
    // fallo no se ve). Si algo falla no queda nada a medias: con g_imgui y g_device puestos, el cuadro siguiente daba
    // true y se dibujaba con un ImGui sin su parte de DirectX.
    bool ok = ImGui_ImplDX11_Init(device, context) && io.Fonts->Build() && ImGui_ImplDX11_CreateDeviceObjects();
    log_write("Nombres: dibujo %s", ok ? "listo" : "FALLÓ");
    if (!ok) {
        if (io.BackendRendererUserData) ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(g_imgui);
        g_imgui = nullptr;
        g_device = nullptr;
        g_font = nullptr;
        g_imgui_retry = GetTickCount64() + 5000;
    }
    return ok;
}

struct Vec3 {
    float x, y, z;
};
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 normalize(Vec3 v) {
    float l = std::sqrt(dot(v, v));
    return l > 1e-6f ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0, 0, 0};
}

// Texto con borde oscuro para que se lea sobre cualquier fondo.
void outlined_text(ImDrawList* draw, ImVec2 center, const char* text, float alpha, float scale) {
    float size = g_font->FontSize * scale;
    ImVec2 extent = g_font->CalcTextSizeA(size, FLT_MAX, 0, text);
    ImVec2 pos(center.x - extent.x / 2, center.y - extent.y);
    ImU32 shadow = IM_COL32(0, 0, 0, int(200 * alpha));
    for (int dx = -2; dx <= 2; dx += 2)
        for (int dy = -2; dy <= 2; dy += 2)
            if (dx || dy) draw->AddText(g_font, size, ImVec2(pos.x + dx, pos.y + dy), shadow, text);
    draw->AddText(g_font, size, pos, IM_COL32(150, 220, 255, int(255 * alpha)), text);
}

}  // namespace

void name_tags_start() {
    halo1_players_start();
}

void name_tags_draw(IDXGISwapChain* swap_chain) {
    proto::VideoConfig config;
    if (!video_config(config) || !config.name_tags) return;
    // En las cinemáticas el juego dibuja una sola imagen sobre toda la pantalla: no hay cámaras de jugadores con las
    // que ubicar los nombres (y saldrían encima de la cinemática, también en el video de los amigos).
    if (cinematic_now()) return;
    Halo1Player players[4];
    if (!halo1_players_read(players)) return;
    int alive = 0;
    for (const auto& p : players) alive += p.alive ? 1 : 0;
    if (alive < 2) return;  // nadie a quien ponerle nombre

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
        io.DeltaTime = 1.0f / 60.0f;
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        ImDrawList* draw = ImGui::GetForegroundDrawList();

        const int count = split_player_count();
        const float fov = std::clamp<float>(config.name_fov, 40, 150);
        // El FOV del panel es el horizontal con 4 jugadores (cada cuarto tiene la proporción de la pantalla). Con
        // menos jugadores Halo mantiene el ángulo vertical y abre el horizontal en las franjas anchas.
        const float tan_vertical = std::tan(fov * 3.14159265f / 360.0f) / (float(desc.Width) / float(desc.Height));
        const Vec3 world_up{0, 0, 1};
        std::string names[4];
        for (int p = 0; p < 4; ++p) {
            names[p].assign(config.names[p], strnlen(config.names[p], proto::k_nickname_size));
            if (names[p].empty()) names[p] = "Player " + std::to_string(p + 1);
        }

        for (int viewer = 0; viewer < 4; ++viewer) {
            const Halo1Player& v = players[viewer];
            ViewRect view;
            if (!v.alive || !split_view(viewer, count, desc.Width, desc.Height, view)) continue;
            const float qx = float(view.x), qy = float(view.y), qw = float(view.width), qh = float(view.height);
            const float aspect = qw / qh;
            // Cámara en primera persona del jugador que mira (su parte de la pantalla dividida).
            Vec3 eye = v.seated ? Vec3{v.center[0], v.center[1], v.center[2] + k_seated_eye_height}
                                : Vec3{v.position[0], v.position[1], v.position[2] + k_eye_height};
            Vec3 forward = normalize({v.look[0], v.look[1], v.look[2]});
            Vec3 right = normalize(cross(forward, world_up));
            Vec3 up = cross(right, forward);
            draw->PushClipRect(ImVec2(qx, qy), ImVec2(qx + qw, qy + qh), false);
            for (int target = 0; target < count; ++target) {
                const Halo1Player& t = players[target];
                if (target == viewer || !t.alive) continue;
                Vec3 anchor{t.center[0], t.center[1], t.center[2] + k_label_height};
                Vec3 d = sub(anchor, eye);
                float depth = dot(d, forward);
                if (depth < 0.2f) continue;  // detrás de la cámara o encima de ella
                float sx = dot(d, right) / (depth * tan_vertical * aspect);
                float sy = dot(d, up) / (depth * tan_vertical);
                if (std::fabs(sx) > 1.2f || std::fabs(sy) > 1.2f) continue;
                ImVec2 screen(qx + (sx * 0.5f + 0.5f) * qw, qy + (0.5f - sy * 0.5f) * qh);
                // Más chico y tenue a la distancia (siempre visible, también a través de paredes).
                float distance = std::sqrt(dot(d, d));
                float scale = std::clamp(1.2f / std::sqrt(std::max(distance, 0.3f)), 0.55f, 1.0f);
                float alpha = std::clamp(1.3f - distance / 40.0f, 0.55f, 1.0f);
                outlined_text(draw, screen, names[target].c_str(), alpha, scale * qh / 720.0f);
            }
            draw->PopClipRect();
        }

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
