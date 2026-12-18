#include "cinematic.h"
#include "blit.h"
#include "log.h"

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace {

constexpr uint32_t k_halo1_timestamp = 0x68A0E4CF;  // cabecera PE de halo1.dll de MCC 1.3528
constexpr uintptr_t k_flag_rva = 0x1B87A20;

// Sin destructor al cerrarse MCC (como en video.cpp): soltar D3D desde la salida del proceso podía dejarlo colgado.
Blitter& g_blitter = *new Blitter;
OwnTexture& g_full = *new OwnTexture;   // copia de la pantalla entera (el back buffer no siempre se puede leer en un shader)
OwnTexture& g_small = *new OwnTexture;  // la pantalla entera reducida al tamaño de un cuarto

// MCC descarga y vuelve a cargar halo1.dll en cada misión, también mientras otro hilo lo está mirando: su memoria se
// lee con ReadProcessMemory (leerla directo justo en ese momento cerraba el juego).
bool safe_read(uintptr_t address, void* out, size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), out, size, &read) && read == size;
}

// El halo1.dll ya revisado: su dirección si es la versión esperada, y la dirección con el bit 0 puesto si es otra (un
// módulo nunca está en una dirección impar). Un solo valor atómico: cinematic_now se llama desde varios hilos.
std::atomic<uintptr_t> g_checked{0};

}  // namespace

bool cinematic_now() {
    uintptr_t halo1 = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll"));
    if (!halo1) return false;
    uintptr_t checked = g_checked.load();
    if ((checked & ~uintptr_t(1)) != halo1) {
        // Si la cabecera no se pudo leer (se está descargando) no se anota nada y se mira otra vez la próxima vez:
        // halo1.dll suele volver a la misma dirección, y un "no es la esperada" anotado ahí dejaría sin detectar las
        // cinemáticas toda la sesión.
        IMAGE_DOS_HEADER dos;
        IMAGE_NT_HEADERS64 nt;
        if (!safe_read(halo1, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
            !safe_read(halo1 + dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE)
            return false;
        const bool valid = nt.FileHeader.TimeDateStamp == k_halo1_timestamp;
        checked = valid ? halo1 : halo1 | 1;
        // Primero se calcula y después se guarda todo junto. Si varios hilos llegan a la vez, avisa uno solo.
        if (g_checked.exchange(checked) != checked && !valid)
            log_write("Cinemáticas: esta versión de halo1.dll no es la esperada: se ven por cuartos");
    }
    if (checked & 1) return false;
    uint8_t flag[2];
    return safe_read(halo1 + k_flag_rva, flag, sizeof(flag)) && flag[0] == 1 && flag[1] == 0;
}

ID3D11Texture2D* cinematic_frame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back_buffer,
                                 UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC desc;
    back_buffer->GetDesc(&desc);
    if (desc.SampleDesc.Count != 1 || !g_full.ensure(device, desc.Width, desc.Height, desc.Format, false) ||
        !g_small.ensure(device, width, height, desc.Format, true)) {
        static bool logged = false;
        if (!logged) log_write("Cinemáticas: formato de pantalla no compatible (%d)", int(desc.Format));
        logged = true;
        return nullptr;
    }
    context->CopyResource(g_full.texture, back_buffer);
    if (!g_blitter.draw(device, context, g_full.view, g_small.target, width, height)) return nullptr;
    return g_small.texture;
}
