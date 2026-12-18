#include "audio_player.h"
#include "log.h"

#include "../common/protocol.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#include <opus.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <deque>
#include <mutex>
#include <thread>

namespace {

constexpr size_t k_channels = proto::k_audio_channels;
constexpr size_t k_samples_per_ms = proto::k_audio_rate / 1000 * k_channels;
constexpr size_t k_start_level = 30 * k_samples_per_ms;  // colchón antes de empezar a sonar
constexpr size_t k_max_level = 100 * k_samples_per_ms;   // si pasa esto, el retraso creció: recortar
constexpr size_t k_trim_level = 40 * k_samples_per_ms;

std::mutex g_mutex;
std::deque<int16_t> g_buffer;
bool g_playing = false;  // false mientras se llena el colchón (al empezar o tras quedarse sin audio)

OpusDecoder* g_decoder = nullptr;  // solo el hilo de red
uint32_t g_last_sequence = 0;
std::atomic<bool> g_has_sequence{false};

std::atomic<unsigned> g_packets{0};
std::atomic<unsigned> g_concealed{0};
std::atomic<float> g_volume{1.0f};
std::atomic<bool> g_muted{false};
std::atomic<bool> g_stop{false};
std::thread g_thread;
// Windows cambió de salida de sonido por defecto (p. ej. se enchufaron audífonos). La levanta el aviso de Windows
// desde un hilo suyo; la lee el hilo de audio.
std::atomic<bool> g_output_changed{false};

// Aviso de Windows sobre los dispositivos de sonido. Solo levanta la bandera: desde estos avisos no hay que
// esperar ni llamar a nada más. Es un objeto estático que vive todo el programa, por eso no cuenta referencias.
class OutputWatcher : public IMMNotificationClient {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *out = static_cast<IMMNotificationClient*>(this);
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) override {
        // Sin id no quedó ninguna salida: no hay a dónde mudarse.
        if (flow == eRender && role == eConsole && id) g_output_changed = true;
        return S_OK;
    }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};
OutputWatcher g_output_watcher;

void push(const int16_t* pcm, size_t samples) {
    std::lock_guard lock(g_mutex);
    g_buffer.insert(g_buffer.end(), pcm, pcm + samples);
    if (g_buffer.size() > k_max_level) g_buffer.erase(g_buffer.begin(), g_buffer.end() - k_trim_level);
}

// Llena `out` con `frames` del colchón (o silencio si no hay).
void pull(int16_t* out, size_t frames) {
    size_t samples = frames * k_channels;
    float volume = g_muted ? 0.0f : g_volume.load();
    std::lock_guard lock(g_mutex);
    if (!g_playing && g_buffer.size() >= k_start_level) g_playing = true;
    size_t available = g_playing ? std::min(samples, g_buffer.size()) : 0;
    for (size_t i = 0; i < available; ++i) out[i] = int16_t(g_buffer[i] * volume);
    g_buffer.erase(g_buffer.begin(), g_buffer.begin() + available);
    if (available < samples) {
        std::fill(out + available, out + samples, int16_t(0));
        if (g_playing) g_playing = false;  // se vació: volver a juntar colchón
    }
}

// ¿La salida por defecto de Windows ya no es `current`? false también si justo ahora no hay ninguna: se sigue con
// la que está abierta.
bool default_output_differs(IMMDeviceEnumerator* enumerator, const wchar_t* current) {
    IMMDevice* device = nullptr;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) return false;
    LPWSTR id = nullptr;
    bool differs = SUCCEEDED(device->GetId(&id)) && id && (!current || wcscmp(id, current) != 0);
    CoTaskMemFree(id);
    device->Release();
    return differs;
}

// Reproduce hasta que falle el dispositivo (p. ej. se desconectaron los audífonos), Windows cambie de salida por
// defecto o se pida parar. Devuelve true si salió por el cambio de salida: la nueva se abre enseguida.
bool play_once() {
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    LPWSTR device_id = nullptr;
    bool watching = false, switched = false;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    WAVEFORMATEX format{WAVE_FORMAT_PCM, WORD(k_channels), proto::k_audio_rate,
                        DWORD(proto::k_audio_rate * k_channels * 2), WORD(k_channels * 2), 16, 0};
    UINT32 buffer_frames = 0;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (SUCCEEDED(hr)) {
        // Un flujo abierto sigue en su dispositivo aunque Windows cambie de salida por defecto: hay que enterarse
        // del cambio. La bandera se baja antes de preguntar cuál es la salida, así un cambio posterior no se pierde.
        watching = SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(&g_output_watcher));
        g_output_changed = false;
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    }
    if (SUCCEEDED(hr)) device->GetId(&device_id);  // si falla queda en null: cualquier cambio cuenta como otra salida
    if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    if (SUCCEEDED(hr))
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                200000 /* 20 ms */, 0, &format, nullptr);
    if (SUCCEEDED(hr)) hr = client->SetEventHandle(ready);
    if (SUCCEEDED(hr)) hr = client->GetBufferSize(&buffer_frames);
    if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&render));
    if (SUCCEEDED(hr)) hr = client->Start();
    if (FAILED(hr)) {
        log_write("Audio: no se pudo abrir la salida de sonido (0x%08lX)", hr);
    } else {
        log_write("Audio: reproduciendo");
        while (!g_stop) {
            WaitForSingleObject(ready, 100);
            // Solo cuando Windows avisa (no en cada vuelta: son llamadas al servicio de audio y el búfer es de 20 ms).
            if (g_output_changed.exchange(false) && default_output_differs(enumerator, device_id)) {
                switched = true;
                break;
            }
            UINT32 padding = 0;
            if (FAILED(client->GetCurrentPadding(&padding))) break;  // dispositivo desconectado
            UINT32 frames = buffer_frames - padding;
            if (!frames) continue;
            BYTE* data = nullptr;
            if (FAILED(render->GetBuffer(frames, &data))) break;
            pull(reinterpret_cast<int16_t*>(data), frames);
            render->ReleaseBuffer(frames, 0);
        }
        client->Stop();
        if (switched) log_write("Audio: Windows cambió de salida de sonido, se abre la nueva");
    }
    if (render) render->Release();
    if (client) client->Release();
    if (device) device->Release();
    // Antes de soltar el enumerador: al volver de esta llamada ya no hay ningún aviso en curso.
    if (watching) enumerator->UnregisterEndpointNotificationCallback(&g_output_watcher);
    if (enumerator) enumerator->Release();
    CoTaskMemFree(device_id);
    CloseHandle(ready);
    return switched;
}

}  // namespace

void audio_start() {
    int error = 0;
    g_decoder = opus_decoder_create(proto::k_audio_rate, int(k_channels), &error);
    if (!g_decoder) log_write("Audio: no se pudo crear el decodificador Opus (%d)", error);
    g_stop = false;
    g_thread = std::thread([] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (!g_stop) {
            if (play_once()) continue;  // cambió la salida de Windows: abrir la nueva ya, sin la espera
            for (int i = 0; i < 10 && !g_stop; ++i) Sleep(100);  // reintentar (p. ej. al cambiar de audífonos)
        }
        CoUninitialize();
    });
}

void audio_stop() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    if (g_decoder) opus_decoder_destroy(g_decoder);
    g_decoder = nullptr;
}

void audio_on_packet(uint32_t sequence, const uint8_t* data, size_t size) {
    if (!g_decoder) return;
    int16_t pcm[proto::k_audio_frame * k_channels];
    if (g_has_sequence) {
        int32_t gap = int32_t(sequence - g_last_sequence);
        // Repetido o desordenado. Pero un salto atrás de más de un segundo no es desorden: el host volvió a contar
        // desde 1 (hasta la 1.0.1 pasa cada vez que reabre MCC) y descartarlo dejaría sin sonido hasta alcanzar
        // la cuenta anterior. Se sigue desde el número nuevo (sin relleno: la prueba de abajo es para saltos chicos).
        if (gap <= 0 && gap > -100) return;
        // Paquetes perdidos (pocos): que Opus invente un relleno suave en vez de un corte.
        if (gap > 1 && gap <= 4) {
            for (int32_t i = 1; i < gap; ++i) {
                ++g_concealed;
                int samples = opus_decode(g_decoder, nullptr, 0, pcm, proto::k_audio_frame, 0);
                if (samples > 0) push(pcm, size_t(samples) * k_channels);
            }
        }
    }
    g_has_sequence = true;
    g_last_sequence = sequence;
    ++g_packets;
    int samples = opus_decode(g_decoder, data, opus_int32(size), pcm, proto::k_audio_frame, 0);
    if (samples > 0) push(pcm, size_t(samples) * k_channels);
}

void audio_reset() {
    std::lock_guard lock(g_mutex);
    g_buffer.clear();
    g_playing = false;
    g_has_sequence = false;
}

AudioStats audio_take_stats() {
    AudioStats stats;
    stats.packets = g_packets.exchange(0);
    stats.concealed = g_concealed.exchange(0);
    std::lock_guard lock(g_mutex);
    stats.buffered_ms = unsigned(g_buffer.size() / k_samples_per_ms);
    return stats;
}

void audio_set_volume(float volume) {
    g_volume = std::clamp(volume, 0.0f, 1.0f);
}

void audio_set_muted(bool muted) {
    g_muted = muted;
}
