#include "net_client.h"
#include "audio_player.h"
#include "input.h"

#include "../common/armor_colors.h"
#include "../common/lang.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <timeapi.h>

#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace {

std::mutex g_mutex;          // protege g_status y g_settings
NetStatus g_status;
Settings g_settings;
std::thread g_thread;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_keyframe_wanted{false};
// Menú F2: pedido pendiente para el host (acción << 8 | jugador destino; 0 = nada). Lo manda el hilo de red.
std::atomic<uint32_t> g_action_pending{0};

std::mutex g_frames_mutex;
std::vector<VideoFrame> g_frames;
HANDLE g_frame_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

uint64_t now_us() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return uint64_t(counter.QuadPart) * 1000000 / uint64_t(frequency.QuadPart);
}

void set_status(NetState state, const std::string& message = {}) {
    std::lock_guard lock(g_mutex);
    g_status = NetStatus{};
    g_status.state = state;
    g_status.message = message;
}

const char* reason_text(proto::Reason reason) {
    switch (reason) {
    case proto::Reason::slot_taken: return T("That player is already taken by someone else. Pick another number.", "Ese jugador ya está ocupado por otra persona. Elige otro número.");
    case proto::Reason::bad_version: return T("Your client and the host's are different versions. Update both.", "Tu cliente y el del host son de versiones distintas. Actualicen los dos.");
    case proto::Reason::bad_player: return T("Invalid player number (it must be 2, 3 or 4).", "Número de jugador inválido (tiene que ser 2, 3 o 4).");
    case proto::Reason::kicked: return T("The host kicked you. You can connect again in a minute.", "El host te expulsó. Puedes volver a conectarte en un minuto.");
    case proto::Reason::host_closed: return T("The host closed Co Op Evolved.", "El host cerró Co Op Evolved.");
    case proto::Reason::too_many: return T("This PC connected too many times in a few seconds. Wait 10 seconds and connect again.", "Este PC se conectó demasiadas veces en pocos segundos. Espera 10 segundos y vuelve a conectarte.");
    default: return T("Connection refused.", "Conexión rechazada.");
    }
}

// Arma fotogramas a partir de los fragmentos. Como el video no tiene fotogramas completos periódicos,
// si se pierde uno hay que pedir uno completo y descartar hasta que llegue.
class FrameAssembler {
public:
    // Devuelve true si hay que pedir un fotograma completo.
    bool add(const proto::VideoHeader& h, const uint8_t* payload, size_t size, uint64_t now) {
        // Paquetes mal formados (o de alguien que no es el host): no se escribe fuera del búfer ni se reserva de más.
        if (h.fragment_count == 0 || h.fragment_count > k_max_fragments || h.fragment_index >= h.fragment_count ||
            size == 0 || size > proto::k_video_payload)
            return false;
        bool restarted = false;
        if (m_has_delivered && int32_t(h.frame_id - m_last_delivered) <= 0) {
            // Viejo o repetido. Pero si hace rato que solo llegan viejos, el juego del host se reinició y volvió a
            // contar desde 1 (versiones hasta la 1.0.1): se empieza de nuevo.
            if (now - m_last_new < 1000000) return false;
            m_partials.clear();
            m_has_delivered = false;
            m_waiting_keyframe = restarted = true;
        }
        m_last_new = now;
        if (add_fragment(h, payload, size, now)) return true;
        return restarted;
    }

    bool waiting_keyframe() const { return m_waiting_keyframe; }
    void set_waiting_keyframe() { m_waiting_keyframe = true; }
    unsigned lost() const { return m_lost; }
    unsigned delivered() const { return m_delivered; }

private:
    bool add_fragment(const proto::VideoHeader& h, const uint8_t* payload, size_t size, uint64_t now) {
        Partial& p = m_partials[h.frame_id];
        if (p.received.empty()) {
            p.received.assign(h.fragment_count, false);
            p.data.resize(size_t(h.fragment_count) * proto::k_video_payload);
            p.keyframe = h.keyframe;
            p.width = h.width;
            p.height = h.height;
        }
        if (p.received.size() != h.fragment_count || p.received[h.fragment_index]) return false;
        p.received[h.fragment_index] = true;
        ++p.count;
        memcpy(p.data.data() + size_t(h.fragment_index) * proto::k_video_payload, payload, size);
        if (h.fragment_index == h.fragment_count - 1)
            p.size = size_t(h.fragment_index) * proto::k_video_payload + size;
        if (p.count < h.fragment_count) {
            // Si ya hay dos fotogramas más nuevos en camino, este no se va a completar.
            if (m_partials.size() > 3) return drop_oldest();
            return false;
        }

        bool in_order = !m_has_delivered || h.frame_id == m_last_delivered + 1;
        bool want_keyframe = false;
        if (p.keyframe) {
            m_waiting_keyframe = false;
        } else if (!in_order) {
            ++m_lost;
            m_waiting_keyframe = true;
            want_keyframe = true;
        }
        if (!m_waiting_keyframe) {
            VideoFrame frame;
            p.data.resize(p.size);
            frame.data = std::move(p.data);
            frame.keyframe = p.keyframe;
            frame.width = p.width;
            frame.height = p.height;
            frame.received_us = now;
            {
                std::lock_guard lock(g_frames_mutex);
                // Si la ventana no da abasto (minimizada), mejor empezar de nuevo desde un fotograma completo.
                if (g_frames.size() > 30) {
                    g_frames.clear();
                    m_waiting_keyframe = true;
                    want_keyframe = true;
                } else {
                    g_frames.push_back(std::move(frame));
                    ++m_delivered;
                }
            }
            SetEvent(g_frame_event);
        }
        m_has_delivered = true;
        m_last_delivered = h.frame_id;
        // Todo lo anterior a este ya no sirve.
        for (auto it = m_partials.begin(); it != m_partials.end();)
            it = int32_t(it->first - h.frame_id) <= 0 ? m_partials.erase(it) : std::next(it);
        return want_keyframe;
    }

    static constexpr uint16_t k_max_fragments = 4096;  // ~4.8 MB: más que cualquier fotograma completo real

    struct Partial {
        std::vector<uint8_t> data;
        std::vector<bool> received;
        unsigned count = 0;
        size_t size = 0;
        bool keyframe = false;
        uint16_t width = 0, height = 0;
    };

    bool drop_oldest() {
        auto oldest = m_partials.begin();
        for (auto it = m_partials.begin(); it != m_partials.end(); ++it)
            if (int32_t(it->first - oldest->first) < 0) oldest = it;
        m_last_delivered = oldest->first;  // se da por perdido
        m_has_delivered = true;
        m_partials.erase(oldest);
        ++m_lost;
        m_waiting_keyframe = true;
        return true;
    }

    std::map<uint32_t, Partial> m_partials;
    bool m_has_delivered = false;
    uint32_t m_last_delivered = 0;
    uint64_t m_last_new = 0;  // cuándo llegó el último fragmento que no era viejo
    bool m_waiting_keyframe = true;  // el primero que se muestra tiene que ser completo
    unsigned m_lost = 0;
    unsigned m_delivered = 0;
};

// getaddrinfo para UDP sobre IPv4. Con AI_NUMERICHOST solo convierte una IP escrita en números, al instante.
bool lookup_ipv4(const std::string& text, int flags, sockaddr_in& out) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = flags;
    addrinfo* result = nullptr;
    if (getaddrinfo(text.c_str(), std::to_string(proto::k_port).c_str(), &hints, &result) != 0 || !result) return false;
    out = *reinterpret_cast<sockaddr_in*>(result->ai_addr);
    freeaddrinfo(result);
    return true;
}

// Búsqueda del nombre del host en un hilo aparte. La comparten ese hilo y quien espera el resultado: la libera el
// último que la suelta, así que quien espera puede irse cuando quiera.
struct HostLookup {
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool found = false;  // esto y address: los escribe el hilo antes de activar done; se leen solo después
    sockaddr_in address{};
    ~HostLookup() { CloseHandle(done); }
};

// Dirección del host a partir de lo que se escribió. false si no se reconoce o si se pidió parar (g_stop).
bool resolve_host(const std::string& text, sockaddr_in& host) {
    // Lo normal es una IP: no hay nada que consultar.
    if (lookup_ipv4(text, AI_NUMERICHOST, host)) return true;
    // Solo números y puntos pero mal escrita: tampoco es un nombre que se pueda buscar.
    if (text.find_first_not_of("0123456789.") == std::string::npos) return false;
    // Un nombre (o una IP con una letra de más): buscarlo puede tardar segundos y getaddrinfo no se puede
    // interrumpir. Lo hace un hilo suelto con su copia del texto, y acá se espera de a 50 ms mirando g_stop, para
    // que Cancelar o cerrar la ventana no se queden esperando. Si se abandona, ese hilo termina solo.
    auto lookup = std::make_shared<HostLookup>();
    std::thread([lookup, text] {
        lookup->found = lookup_ipv4(text, 0, lookup->address);
        SetEvent(lookup->done);
    }).detach();
    for (;;) {
        DWORD waited = WaitForSingleObject(lookup->done, 50);
        if (waited == WAIT_OBJECT_0) break;
        if (waited != WAIT_TIMEOUT || g_stop) return false;
    }
    if (lookup->found) host = lookup->address;
    return lookup->found;
}

void run(Settings settings) {
    sockaddr_in host{};
    if (!resolve_host(settings.host, host)) {
        if (g_stop)
            set_status(NetState::idle);  // cancelado mientras se buscaba el nombre: no hay error que mostrar
        else
            set_status(NetState::failed, T("The host IP is not valid. Check that it is typed correctly.", "No se reconoce la IP del host. Revisa que esté bien escrita."));
        return;
    }

    // Socket sin "connect": el video llega desde otro puerto del host (el del juego).
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    BOOL off = FALSE;
    DWORD returned = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &returned, nullptr, nullptr);
    int buffer_size = 4 * 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer_size), sizeof(buffer_size));
    sockaddr_in any{};
    any.sin_family = AF_INET;
    bind(s, reinterpret_cast<sockaddr*>(&any), sizeof(any));
    // Evento que se activa al llegar datos: esperar en él respeta timeBeginPeriod(1) (WSAPoll no).
    WSAEVENT readable = WSACreateEvent();
    WSAEventSelect(s, readable, FD_READ);  // deja el socket en modo no bloqueante
    auto send_message = [&](const auto& message) {
        sendto(s, reinterpret_cast<const char*>(&message), sizeof(message), 0, reinterpret_cast<sockaddr*>(&host),
               sizeof(host));
    };

    proto::Hello hello;
    hello.player = uint8_t(settings.player);
    strncpy_s(hello.nickname, settings.nickname.c_str(), _TRUNCATE);

    timeBeginPeriod(1);
    set_status(NetState::connecting);
    {
        std::lock_guard lock(g_frames_mutex);
        g_frames.clear();
    }
    FrameAssembler assembler;
    uint64_t start = now_us(), last_hello = 0, last_ping = 0, last_heard = now_us(), next_send = 0,
             last_rate = now_us(), last_keyframe_request = 0, last_video = 0;
    uint32_t sequence = 0;
    unsigned sent = 0, video_bytes = 0, frames_completed = 0;
    unsigned audio_before_video = 0;  // paquetes de sonido recibidos sin que haya llegado nunca video
    bool connected = false;
    std::string end_message;
    g_keyframe_wanted = false;

    while (!g_stop) {
        // Esperar datos como mucho 1 ms: el input tiene que salir cada 4 ms.
        WaitForSingleObject(readable, 1);
        WSAResetEvent(readable);
        uint64_t now = now_us();
        char buffer[1600];
        sockaddr_in from{};
        int from_size = sizeof(from);
        int size;
        while ((size = recvfrom(s, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr*>(&from), &from_size)) > 0) {
            from_size = sizeof(from);
            if (from.sin_addr.s_addr != host.sin_addr.s_addr) continue;  // solo del host
            const proto::Header* header = proto::header_of(buffer, size);
            if (!header) continue;
            last_heard = now;
            switch (header->type) {
            case proto::Type::welcome:
                if (auto* welcome = proto::as<proto::Welcome>(buffer, size)) {
                    // "Ocupado" en los primeros segundos puede ser por la conexión anterior de este mismo PC (otro
                    // puerto): el host la da por perdida a los 3 s. "Demasiadas conexiones" se pasa solo a los 10 s.
                    // Se sigue saludando en vez de fallar.
                    uint64_t patience = welcome->reason == proto::Reason::slot_taken  ? 3500000
                                        : welcome->reason == proto::Reason::too_many ? 11000000
                                                                                     : 0;
                    bool may_pass = now - start < patience;
                    if (welcome->accepted) {
                        if (!connected) {
                            connected = true;
                            set_status(NetState::connected);
                        }
                    } else if (!connected && !may_pass) {
                        // (Ya conectado no se saluda más: un rechazo sería la respuesta atrasada a un saludo viejo.)
                        end_message = reason_text(welcome->reason);
                        g_stop = true;
                    }
                }
                break;
            case proto::Type::pong:
                if (auto* pong = proto::as<proto::Pong>(buffer, size)) {
                    std::lock_guard lock(g_mutex);
                    g_status.ping_ms = int((now - pong->client_time_us + 500) / 1000);
                    g_status.host_aim_ready = pong->direct_aim_ready != 0;
                    g_status.skins_available = pong->skins_available;
                    g_status.watching = pong->watching != 0;
                    g_status.host_subtitles = pong->host_subtitles != 0;
                }
                break;
            case proto::Type::host_rules:
                if (auto* rules = proto::as<proto::HostRules>(buffer, size)) {
                    std::lock_guard lock(g_mutex);
                    g_status.can_teleport = rules->friends_teleport != 0;
                }
                break;
            case proto::Type::kicked:
                if (auto* kicked = proto::as<proto::Kicked>(buffer, size)) end_message = reason_text(kicked->reason);
                g_stop = true;
                break;
            case proto::Type::audio:
                if (connected && size > int(sizeof(proto::AudioHeader))) {
                    auto* h = reinterpret_cast<const proto::AudioHeader*>(buffer);
                    audio_on_packet(h->sequence, reinterpret_cast<const uint8_t*>(buffer) + sizeof(proto::AudioHeader),
                                    size - sizeof(proto::AudioHeader));
                    if (!last_video) ++audio_before_video;
                }
                break;
            case proto::Type::video:
                if (connected && size > int(sizeof(proto::VideoHeader))) {
                    auto* h = reinterpret_cast<const proto::VideoHeader*>(buffer);
                    video_bytes += unsigned(size);
                    last_video = now;
                    if (assembler.add(*h, reinterpret_cast<const uint8_t*>(buffer) + sizeof(proto::VideoHeader),
                                      size - sizeof(proto::VideoHeader), now))
                        g_keyframe_wanted = true;
                }
                break;
            default:
                break;
            }
            if (g_stop) break;
        }
        if (g_stop) break;

        if (!connected) {
            if (now - last_hello > 500000) {
                send_message(hello);
                last_hello = now;
            }
            if (now - start > 6000000) {
                end_message = T("The host is not responding. Check the IP, that Radmin VPN is connected and that the host "
                                "has Co Op Evolved open in \"Host a game\".",
                                "El host no responde. Revisa la IP, que Radmin VPN esté conectado y que el host tenga "
                                "Co Op Evolved abierto en \"Crear partida\".");
                break;
            }
            continue;
        }
        if (now - last_heard > uint64_t(proto::k_timeout_ms) * 1000) {
            end_message = T("Lost the connection to the host.", "Se perdió la conexión con el host.");
            break;
        }
        if (now >= next_send) {
            ControlMode mode;
            float sensitivity;
            bool direct_aim;
            {
                std::lock_guard lock(g_mutex);
                mode = g_settings.control;
                sensitivity = g_settings.sensitivity;
                // Solo si el host confirmó que puede mover la cámara; si no, el mouse sigue moviendo el stick.
                direct_aim = mode == ControlMode::keyboard_mouse && g_settings.direct_aim && g_status.host_aim_ready;
                g_status.direct_aim = direct_aim;
            }
            proto::Input input;
            input.sequence = ++sequence;
            input.pad = input_read(mode, sensitivity, direct_aim);
            send_message(input);
            if (direct_aim) {
                proto::MouseLook look;  // totales: si se pierde uno, el siguiente trae todo el movimiento
                look.sequence = sequence;
                input_aim_totals(&look.yaw_total, &look.pitch_total);
                send_message(look);
            }
            ++sent;
            // Ritmo fijo (no "ahora + 4 ms"): si no, el retraso de cada espera se acumula.
            next_send += k_send_interval_ms * 1000;
            if (next_send < now) next_send = now + k_send_interval_ms * 1000;
        }
        // Menú F2: suicidarse / ir junto a otro. Dos veces con el mismo id (UDP); el host pasa uno solo.
        if (uint32_t pending = g_action_pending.exchange(0); pending && connected) {
            static uint32_t action_id = 0;
            proto::PlayerAction action;
            action.id = ++action_id;
            action.action = proto::Action(pending >> 8);
            action.target = uint8_t(pending & 0xFF);
            send_message(action);
            send_message(action);
        }
        // Fotograma completo: si se perdió algo (con reintento si no llega), o si el decodificador lo pide.
        if (g_keyframe_wanted.exchange(false)) assembler.set_waiting_keyframe();
        if (assembler.waiting_keyframe() && last_video && now - last_keyframe_request > 300000) {
            send_message(proto::KeyframeRequest{});
            last_keyframe_request = now;
        }
        if (now - last_ping > 500000) {
            proto::Ping ping;
            ping.client_time_us = now;
            send_message(ping);
            proto::PlayerOptions options;  // se repite: si se pierde uno, llega el siguiente
            {
                std::lock_guard lock(g_mutex);
                options.armor_color = armor_sanitize(g_settings.armor_color);
                options.skin = uint8_t(g_settings.skin);
                options.subtitles = g_settings.subtitles ? 1 : 0;
            }
            send_message(options);
            last_ping = now;
        }
        if (now - last_rate >= 1000000) {
            double seconds = (now - last_rate) / 1e6;
            std::lock_guard lock(g_mutex);
            g_status.sent_per_second = sent;
            g_status.video_fps = unsigned((assembler.delivered() - frames_completed) / seconds + 0.5);
            frames_completed = assembler.delivered();
            g_status.video_kbps = unsigned(video_bytes * 8 / 1000 / seconds);
            g_status.frames_lost = assembler.lost();
            // Había video y hace más de 3 s que no llega nada: el juego del host se cerró o está cargando. La
            // conexión sigue (el programa del host contesta los pings aunque MCC esté cerrado), así que hay que avisar.
            g_status.video_stopped = last_video && now - last_video > 3000000;
            // Unos 15 s de sonido (o sea, MCC está abierto y el mod tuvo tiempo de arrancar) y ni un paquete de
            // video: el video sale del juego por otro puerto del host, y eso el firewall de este PC lo puede frenar
            // aunque deje pasar lo demás.
            g_status.video_blocked = !last_video && audio_before_video >= 1500;
            sent = 0;
            video_bytes = 0;
            last_rate = now;
        }
    }

    // Tres veces (UDP no asegura que llegue) y también si se cortó la conexión: si el host no se entera, el lugar
    // sigue a nombre de esta conexión hasta 3 s y un reintento enseguida recibe "jugador ocupado". Si el host ya lo
    // soltó (expulsión, cierre), ignora estos paquetes.
    if (connected)
        for (int i = 0; i < 3; ++i) send_message(proto::Bye{});
    closesocket(s);
    WSACloseEvent(readable);
    audio_reset();
    timeEndPeriod(1);
    set_status(end_message.empty() ? NetState::idle : NetState::failed, end_message);
}

}  // namespace

void net_connect(const Settings& settings) {
    net_disconnect();
    static bool wsa_ready = [] {
        WSADATA wsa;
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    (void)wsa_ready;
    {
        std::lock_guard lock(g_mutex);
        g_settings = settings;
    }
    g_stop = false;
    set_status(NetState::connecting);
    g_thread = std::thread(run, settings);
}

void net_update_settings(const Settings& settings) {
    std::lock_guard lock(g_mutex);
    g_settings = settings;
}

void net_disconnect() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
}

NetStatus net_status() {
    std::lock_guard lock(g_mutex);
    return g_status;
}

HANDLE net_frame_event() {
    return g_frame_event;
}

void net_take_frames(std::vector<VideoFrame>& out) {
    std::lock_guard lock(g_frames_mutex);
    out.swap(g_frames);
    g_frames.clear();
}

void net_request_keyframe() {
    g_keyframe_wanted = true;
}

void net_player_action(proto::Action action, int target) {
    g_action_pending = (uint32_t(action) << 8) | uint32_t(target & 0xFF);
}
