// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-3.0-or-later

// AdvanceRetro: modo integrado do 3DS (veja AdvanceRetro.h). Escrito com ajuda de IA (AI-assisted).
// Três threads: a principal cuida da janela, dos controles e do canal com o app (nunca espera pelo jogo); a do jogo roda o console; e a
// da imagem mostra cada quadro.

#include "AdvanceRetro.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <iterator>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>

#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <glad/glad.h>
#include <lodepng.h>

#include "audio_core/sink_details.h"
#include "common/detached_tasks.h"
#include "common/file_util.h"
#include "common/logging/backend.h"
#include "common/logging/log.h"
#include "common/scm_rev.h"
#include "common/settings.h"
#include "common/string_util.h"
#include "core/core.h"
#include "core/file_sys/cia_container.h"
#include "core/frontend/applets/default_applets.h"
#include "core/frontend/applets/swkbd.h"
#include "core/frontend/emu_window.h"
#include "core/frontend/input.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/process.h"
#include "core/hle/service/am/am.h"
#include "core/hle/service/cfg/cfg.h"
#include "core/hle/service/service.h"
#include "core/loader/loader.h"
#include "core/memory.h"
#include "network/network.h"
#include "video_core/gpu.h"
#include "video_core/rasterizer_interface.h"
#include "video_core/renderer_base.h"

// por último: o X11 e o Windows dão outro sentido a nomes comuns
#include <SDL_syswm.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <X11/Xlib.h>
#undef None
#undef Bool
#undef Status
#undef Success
#undef Always
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace AdvanceRetro {
namespace {

constexpr std::size_t MAX_LINE = 4096;
constexpr int PROTOCOL_VERSION = 1; // do canal do 3DS (o "emu" do hello diz de quem é)

// ---------------------------------------------------------------------------------------------------------------
// Canal local: o app é o servidor, nós somos o cliente. Leitura numa thread própria, escrita de qualquer thread.
// ---------------------------------------------------------------------------------------------------------------
class Transport
{
public:
    ~Transport() { Close(); }

    bool Open(const std::string& address)
    {
#ifdef _WIN32
        static constexpr std::string_view prefix = "\\\\.\\pipe\\advanceretro-";
        if (address.size() <= prefix.size() || address.compare(0, prefix.size(), prefix) != 0 || address.size() > 200)
            return false;
        const std::wstring wide(address.begin(), address.end()); // só letras comuns
        for (int attempt = 0; attempt < 2; attempt++)
        {
            m_pipe = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (m_pipe != INVALID_HANDLE_VALUE)
                break;
            if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(wide.c_str(), 2000))
                return false;
        }
        if (m_pipe == INVALID_HANDLE_VALUE)
            return false;
        m_read_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_write_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_cancel_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!m_read_event || !m_write_event || !m_cancel_event)
        {
            Close();
            return false;
        }
        return true;
#else
        static constexpr std::string_view marker = "advanceretro-";
        if (address.empty() || address.front() != '/' || address.find(marker) == std::string::npos)
            return false;
        sockaddr_un sa = {};
        if (address.size() >= sizeof(sa.sun_path))
            return false;
        sa.sun_family = AF_UNIX;
        std::memcpy(sa.sun_path, address.c_str(), address.size());
        m_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (m_fd < 0)
            return false;
        fcntl(m_fd, F_SETFD, FD_CLOEXEC);
        if (connect(m_fd, reinterpret_cast<const sockaddr*>(&sa), sizeof(sa)) != 0 || pipe(m_cancel_pipe) != 0)
        {
            Close();
            return false;
        }
        return true;
#endif
    }

    void Close()
    {
#ifdef _WIN32
        if (m_pipe != INVALID_HANDLE_VALUE)
            CloseHandle(m_pipe);
        m_pipe = INVALID_HANDLE_VALUE;
        for (HANDLE* h : {&m_read_event, &m_write_event, &m_cancel_event})
        {
            if (*h)
                CloseHandle(*h);
            *h = nullptr;
        }
#else
        if (m_fd >= 0)
            close(m_fd);
        m_fd = -1;
        for (int& fd : m_cancel_pipe)
        {
            if (fd >= 0)
                close(fd);
            fd = -1;
        }
#endif
    }

    // >0: bytes lidos; 0: o app fechou o canal; -1: erro ou leitura cancelada
    int Read(char* buf, int size)
    {
#ifdef _WIN32
        for (;;)
        {
            OVERLAPPED ov = {};
            ov.hEvent = m_read_event;
            ResetEvent(m_read_event);
            DWORD got = 0;
            if (!ReadFile(m_pipe, buf, static_cast<DWORD>(size), nullptr, &ov))
            {
                const DWORD err = GetLastError();
                if (err == ERROR_BROKEN_PIPE)
                    return 0;
                if (err != ERROR_IO_PENDING)
                    return -1;
                const HANDLE waits[2] = {m_read_event, m_cancel_event};
                if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0)
                {
                    CancelIoEx(m_pipe, &ov);
                    GetOverlappedResult(m_pipe, &ov, &got, TRUE);
                    return -1;
                }
            }
            if (!GetOverlappedResult(m_pipe, &ov, &got, FALSE))
                return (GetLastError() == ERROR_BROKEN_PIPE) ? 0 : -1;
            if (got > 0)
                return static_cast<int>(got);
        }
#else
        for (;;)
        {
            pollfd fds[2] = {{m_fd, POLLIN, 0}, {m_cancel_pipe[0], POLLIN, 0}};
            if (poll(fds, 2, -1) < 0)
            {
                if (errno == EINTR)
                    continue;
                return -1;
            }
            if (fds[1].revents)
                return -1;
            const ssize_t got = recv(m_fd, buf, static_cast<size_t>(size), 0);
            if (got < 0 && errno == EINTR)
                continue;
            return (got < 0) ? -1 : static_cast<int>(got);
        }
#endif
    }

    void CancelRead()
    {
#ifdef _WIN32
        if (m_cancel_event)
            SetEvent(m_cancel_event);
#else
        if (m_cancel_pipe[1] >= 0)
        {
            const char b = 1;
            [[maybe_unused]] const ssize_t ignored = write(m_cancel_pipe[1], &b, 1);
        }
#endif
    }

    bool Write(std::string_view data)
    {
        std::unique_lock lock(m_write_mutex);
        size_t off = 0;
        while (off < data.size())
        {
#ifdef _WIN32
            if (m_pipe == INVALID_HANDLE_VALUE)
                return false;
            OVERLAPPED ov = {};
            ov.hEvent = m_write_event;
            ResetEvent(m_write_event);
            DWORD written = 0;
            if (!WriteFile(m_pipe, data.data() + off, static_cast<DWORD>(data.size() - off), nullptr, &ov) &&
                GetLastError() != ERROR_IO_PENDING)
                return false;
            if (!GetOverlappedResult(m_pipe, &ov, &written, TRUE))
                return false;
            off += written;
#else
            if (m_fd < 0)
                return false;
#ifdef MSG_NOSIGNAL
            const ssize_t written = send(m_fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
#else
            const ssize_t written = send(m_fd, data.data() + off, data.size() - off, 0);
#endif
            if (written < 0)
            {
                if (errno == EINTR)
                    continue;
                return false;
            }
            off += static_cast<size_t>(written);
#endif
        }
        return true;
    }

private:
#ifdef _WIN32
    HANDLE m_pipe = INVALID_HANDLE_VALUE;
    HANDLE m_read_event = nullptr;
    HANDLE m_write_event = nullptr;
    HANDLE m_cancel_event = nullptr;
#else
    int m_fd = -1;
    int m_cancel_pipe[2] = {-1, -1};
#endif
    std::mutex m_write_mutex;
};

using Clock = std::chrono::steady_clock;

struct State_ {
    std::string address, controls_file, data, sdmc, nand, states, shots, rom;
    std::string code; // o código do jogo (16 algarismos), lido dele
    unsigned long long parent = 0;
    int vulkan = 0;
    int language = 9;

    Transport transport;
    std::atomic_bool connected{false};
    std::atomic_bool finished{false}; // já mandou o "bye"
    std::atomic_bool channel_lost{false};
    std::atomic_bool stopping{false};

    // comandos lidos do canal, esperando a thread principal
    std::mutex queue_mutex;
    std::deque<std::string> queue;

    // tarefas para a thread do jogo, e se ela deve rodar
    std::mutex job_mutex;
    std::condition_variable job_cv;
    std::deque<std::function<void()>> jobs;
    bool paused = false; // com job_mutex
    std::atomic_bool running{false}; // o jogo já começou
    std::atomic_bool quit{false}; // a thread do jogo deve parar
    std::atomic_bool present{true}; // a da imagem continua

    // só a thread principal mexe daqui para baixo
    SDL_Window* window = nullptr;
    int bx = 0, by = 0, bw = 1, bh = 1; // lugar da janela: pixels físicos, relativos à área do app
    bool have_bounds = false;
    bool shown = false;
    bool hidden = false;
    bool hide_cursor = false;
    bool running_sent = false;
    bool touching = false;
    Clock::time_point last_click{};
    Clock::time_point perf_at{};
};

// nunca é destruído: as threads daqui podem estar no meio de alguma coisa quando o programa termina
State_& s_state = *new State_;

std::string WithSlash(std::string path) {
    if (!path.empty() && path.back() != '/' && path.back() != '\\') {
        path.push_back('/');
    }
    return path;
}

fs::path Path(const std::string& utf8) {
#ifdef __cpp_char8_t
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return fs::u8path(utf8);
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// JSON (só o que mandamos: textos curtos, números e booleanos)
// ---------------------------------------------------------------------------------------------------------------
std::string JsonString(std::string_view v)
{
    std::string out;
    out.reserve(v.size() + 2);
    out.push_back('"');
    for (const char ch : v)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c)
        {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20)
                {
                    char esc[8];
                    std::snprintf(esc, sizeof(esc), "\\u%04x", c);
                    out += esc;
                }
                else
                {
                    out.push_back(ch);
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

// sem printf: no Windows em português ele escreveria a vírgula no lugar do ponto, e o app recusaria a linha
std::string JsonNumber(double v)
{
    if (!std::isfinite(v) || v < 0.0 || v > 1e9)
        v = 0.0;
    const unsigned long long cents = static_cast<unsigned long long>(std::llround(v * 100.0));
    const std::string frac = std::to_string(cents % 100);
    return std::to_string(cents / 100) + (frac.size() < 2 ? ".0" : ".") + frac;
}

void Send(const std::string& json) {
    if (!s_state.connected.load(std::memory_order_acquire) || json.size() + 1 > MAX_LINE) {
        return;
    }
    if (!s_state.transport.Write(json + '\n')) {
        s_state.connected.store(false, std::memory_order_release);
    }
}

void SendAck(std::string_view cmd) {
    Send("{\"ev\":\"ack\",\"cmd\":" + JsonString(cmd) + "}");
}

void SendError(std::string_view cmd, std::string_view message) {
    // o comando volta sem caracteres estranhos e curto (o app mostra só um resumo)
    std::string safe;
    for (const char c : cmd.substr(0, 32)) {
        safe.push_back((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ? c : '?');
    }
    Send("{\"ev\":\"error\",\"cmd\":" + JsonString(safe) + ",\"message\":" + JsonString(message.substr(0, 200)) + "}");
}

void SendState(const char* state) {
    Send(std::string("{\"ev\":\"state\",\"state\":\"") + state + "\",\"game\":" + JsonString(s_state.code) + "}");
}

// "bye" e fim do canal, uma vez só
void Finish() {
    if (s_state.finished.exchange(true)) {
        return;
    }
    Send("{\"ev\":\"bye\"}");
    s_state.connected.store(false, std::memory_order_release);
}

// corta em no máximo `max` bytes sem partir uma letra acentuada no meio
std::string Shorten(std::string text, size_t max)
{
    if (text.size() <= max)
        return text;
    while (max > 0 && (static_cast<unsigned char>(text[max]) & 0xC0) == 0x80)
        max--;
    text.resize(max);
    return text;
}

std::optional<int> ParseInt(std::string_view s, int min, int max)
{
    if (s.empty() || s.size() > 6)
        return std::nullopt;
    bool neg = false;
    size_t i = 0;
    if (s[0] == '-')
    {
        neg = true;
        i = 1;
        if (s.size() == 1)
            return std::nullopt;
    }
    int v = 0;
    for (; i < s.size(); i++)
    {
        if (s[i] < '0' || s[i] > '9')
            return std::nullopt;
        v = v * 10 + (s[i] - '0');
    }
    if (neg)
        v = -v;
    if (v < min || v > max)
        return std::nullopt;
    return v;
}

std::vector<std::string_view> SplitWords(std::string_view line)
{
    std::vector<std::string_view> words;
    size_t i = 0;
    while (i < line.size() && words.size() < 8)
    {
        while (i < line.size() && line[i] == ' ')
            i++;
        const size_t start = i;
        while (i < line.size() && line[i] != ' ')
            i++;
        if (i > start)
            words.push_back(line.substr(start, i - start));
    }
    return words;
}

std::optional<uint32_t> ParseHex8(std::string_view s)
{
    if (s.size() != 8)
        return std::nullopt;
    uint32_t v = 0;
    for (const char c : s)
    {
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= static_cast<uint32_t>(c - 'A' + 10);
        else
            return std::nullopt;
    }
    return v;
}

void Notice(std::string_view message) {
    Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString(Shorten(std::string(message), 180)) + "}");
}

// ---------------------------------------------------------------------------------------------------------------
// Controles. O teclado chega pela janela do jogo; os controles de verdade, pelo SDL (Xbox, PlayStation, Switch Pro...); e quem joga de
// longe, pelo canal. Tudo passa pela lista de ligações do app e vira os botões do 3DS. A configuração de controles do Azahar não é usada
// nem mudada. O console lê os botões quando quer, de outra thread: por isso o resultado fica em números atômicos.
// ---------------------------------------------------------------------------------------------------------------
// teclas, com os nomes que o app usa em todos os consoles. As de pontuação valem pelo que está escrito nelas (e não pelo
// lugar), para o Ç e o ponto e vírgula funcionarem no teclado brasileiro
constexpr const char* KEYS[] = {
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5", "Numpad6", "Numpad7", "Numpad8", "Numpad9",
    "Up", "Down", "Left", "Right", "Return", "Backspace", "Space", "Shift", "Control", "Insert", "Delete", "Home", "End", "PageUp",
    "PageDown", "Comma", "Period", "Slash", "Semicolon", "Apostrophe", "BracketLeft", "BracketRight", "Minus", "Equal", "Backslash", "Ccedilla",
};
constexpr size_t KEY_COUNT = std::size(KEYS);

// botões dos controles, com os nomes que o app usa; depois, os eixos (cada lado é uma fonte)
constexpr const char* PAD_NAMES[] = {"S", "E", "W", "N", "Back", "Start", "L3", "R3", "LB", "RB", "Up", "Down", "Left", "Right"};
constexpr size_t PAD_BUTTONS = std::size(PAD_NAMES);
enum PadAxis : size_t { AxisLX, AxisLY, AxisRX, AxisRY, AxisLT, AxisRT, PAD_AXES };
constexpr const char* SIDE_NAMES[] = {"LX-", "LX+", "LY-", "LY+", "RX-", "RX+", "RY-", "RY+", "LT", "RT"};

struct Pad {
    SDL_GameController* handle = nullptr;
    SDL_JoystickID id = 0;
    std::array<bool, PAD_BUTTONS> button{};
    std::array<double, PAD_AXES> axis{}; // nos verticais, + é para cima
};
struct Remote {
    int mask = 0;
    std::array<int, 4> axis{128, 128, 128, 128}; // 0..255, com o 0 em cima e à esquerda
};
struct Inputs {
    std::array<bool, KEY_COUNT> keys{};
    std::vector<Pad> pads; // o 3DS é de um jogador só: todos os controles do PC valem
    std::array<Remote, 4> remotes; // quem joga de longe, um lugar para cada
};
Inputs& s_in = *new Inputs;

// o que o console lê
struct Output {
    std::array<std::atomic_bool, Settings::NativeButton::NumButtons> buttons{};
    std::array<std::atomic<float>, 4> sticks{}; // direcional circular (x, y) e alavanca C (x, y)
    std::array<std::atomic<float>, 6> motion{0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f}; // parado na mesa: só a gravidade
};
Output& s_out = *new Output;

enum class Kind { Key, PadButton, PadSide, RemoteButton, RemoteSide };
struct Source {
    Kind kind;
    std::size_t index;
};
struct Target {
    std::string_view name;
    int button; // -1: um lado da alavanca; -2: ação do app
};
enum Analog : std::size_t { CircleUp, CircleDown, CircleLeft, CircleRight, CUp, CDown, CLeft, CRight, ANALOGS };
namespace NB = Settings::NativeButton;
constexpr Target TARGETS[] = {
    {"Circle/Up", -1}, {"Circle/Down", -1}, {"Circle/Left", -1}, {"Circle/Right", -1}, {"CStick/Up", -1}, {"CStick/Down", -1},
    {"CStick/Left", -1}, {"CStick/Right", -1}, // na ordem de "Analog"
    {"Screen", -2}, {"A", NB::A}, {"B", NB::B}, {"X", NB::X}, {"Y", NB::Y}, {"L", NB::L}, {"R", NB::R}, {"ZL", NB::ZL}, {"ZR", NB::ZR},
    {"Start", NB::Start}, {"Select", NB::Select}, {"Up", NB::Up}, {"Down", NB::Down}, {"Left", NB::Left}, {"Right", NB::Right},
};
constexpr std::size_t TARGET_COUNT = std::size(TARGETS);
using Bindings = std::array<std::vector<Source>, TARGET_COUNT>;
Bindings& s_bindings = *new Bindings;
bool s_screen_held = false;
void SwapScreens();

double SideValue(double axis, std::size_t side) {
    return std::max(0.0, side % 2 ? axis : -axis);
}

double Read(const Source& source) {
    double value = 0.0;
    switch (source.kind) {
    case Kind::Key:
        return s_in.keys[source.index] ? 1.0 : 0.0;
    case Kind::PadButton:
        for (const Pad& pad : s_in.pads) {
            value = std::max(value, pad.button[source.index] ? 1.0 : 0.0);
        }
        return value;
    case Kind::PadSide:
        for (const Pad& pad : s_in.pads) {
            value = std::max(value, source.index >= 8 ? pad.axis[AxisLT + source.index - 8] : SideValue(pad.axis[source.index / 2], source.index));
        }
        return value;
    case Kind::RemoteButton:
        for (const Remote& remote : s_in.remotes) {
            value = std::max(value, (remote.mask >> source.index) & 1 ? 1.0 : 0.0);
        }
        return value;
    case Kind::RemoteSide:
        for (const Remote& remote : s_in.remotes) {
            const double axis = (remote.axis[source.index / 2] - 128) / 127.0;
            value = std::max(value, SideValue((source.index / 2) % 2 ? -axis : axis, source.index));
        }
        return value;
    }
    return 0.0;
}

bool Paused() {
    std::lock_guard lock(s_state.job_mutex);
    return s_state.paused;
}

// junta tudo e entrega ao 3DS
void ApplyInputs() {
    const bool playing = !Paused() && !s_state.stopping;
    std::array<double, TARGET_COUNT> value{};
    for (std::size_t i = 0; playing && i < TARGET_COUNT; i++) {
        for (const Source& source : s_bindings[i]) {
            value[i] = std::max(value[i], Read(source));
        }
    }
    bool screen = false;
    for (std::size_t i = ANALOGS; i < TARGET_COUNT; i++) {
        if (TARGETS[i].button >= 0) {
            s_out.buttons[static_cast<std::size_t>(TARGETS[i].button)] = value[i] > 0.4;
        } else {
            screen = value[i] > 0.4;
        }
    }
    // folga no meio (controle gasto não anda sozinho) e o curso todo até a borda; o conjunto nunca passa do círculo
    const auto stick = [&](std::size_t up, std::size_t out) {
        constexpr double DEADZONE = 0.10;
        const double x = value[up + 3] - value[up + 2], y = value[up] - value[up + 1], size = std::sqrt(x * x + y * y);
        const double scale = size <= DEADZONE ? 0.0 : std::min(1.0, (size - DEADZONE) / (0.97 - DEADZONE)) / size;
        s_out.sticks[out] = static_cast<float>(x * scale);
        s_out.sticks[out + 1] = static_cast<float>(y * scale);
    };
    stick(CircleUp, 0);
    stick(CUp, 2);
    if (screen && !s_screen_held) {
        SwapScreens();
    }
    s_screen_held = screen;
}

class ArButton final : public Input::ButtonDevice {
public:
    explicit ArButton(int index_) : index{static_cast<std::size_t>(index_)} {}
    bool GetStatus() const override {
        return s_out.buttons[index];
    }

private:
    std::size_t index;
};
class ArStick final : public Input::AnalogDevice {
public:
    explicit ArStick(int index_) : index{static_cast<std::size_t>(index_) * 2} {}
    std::tuple<float, float> GetStatus() const override {
        return {s_out.sticks[index], s_out.sticks[index + 1]};
    }

private:
    std::size_t index;
};
class ArMotion final : public Input::MotionDevice {
public:
    std::tuple<Common::Vec3<float>, Common::Vec3<float>> GetStatus() const override {
        const auto& m = s_out.motion;
        return {Common::MakeVec<float>(m[0], m[1], m[2]), Common::MakeVec<float>(m[3], m[4], m[5])};
    }
};
template <typename Device, typename Ours>
class ArFactory final : public Input::Factory<Device> {
public:
    std::unique_ptr<Device> Create(const Common::ParamPackage& params) override {
        if constexpr (std::is_same_v<Ours, ArMotion>) {
            return std::make_unique<Ours>();
        } else {
            return std::make_unique<Ours>(std::max(0, params.Get("n", 0)));
        }
    }
};

void RegisterInputs() {
    Input::RegisterFactory<Input::ButtonDevice>("advanceretro", std::make_shared<ArFactory<Input::ButtonDevice, ArButton>>());
    Input::RegisterFactory<Input::AnalogDevice>("advanceretro", std::make_shared<ArFactory<Input::AnalogDevice, ArStick>>());
    Input::RegisterFactory<Input::MotionDevice>("advanceretro", std::make_shared<ArFactory<Input::MotionDevice, ArMotion>>());
    auto& profile = Settings::values.current_input_profile;
    for (std::size_t i = 0; i < profile.buttons.size(); i++) {
        profile.buttons[i] = "engine:advanceretro,n:" + std::to_string(i);
    }
    for (std::size_t i = 0; i < profile.analogs.size(); i++) {
        profile.analogs[i] = "engine:advanceretro,n:" + std::to_string(i);
    }
    profile.motion_device = "engine:advanceretro";
    profile.touch_device = "engine:emu_window"; // o mouse na tela de baixo
}

template <std::size_t N>
std::optional<std::size_t> Find(const char* const (&names)[N], std::string_view name) {
    for (std::size_t i = 0; i < N; i++) {
        if (name == names[i]) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<Source> ParseSource(std::string_view token) {
    const std::size_t colon = token.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view kind = token.substr(0, colon), name = token.substr(colon + 1);
    if (kind == "key") {
        if (const auto key = Find(KEYS, name)) {
            return Source{Kind::Key, *key};
        }
    } else if (kind == "pad") {
        if (const auto button = Find(PAD_NAMES, name)) {
            return Source{Kind::PadButton, *button};
        }
        if (const auto side = Find(SIDE_NAMES, name)) {
            return Source{Kind::PadSide, *side};
        }
    } else if (kind == "longe") {
        if (const auto button = ParseInt(name, 0, 15)) {
            return Source{Kind::RemoteButton, static_cast<std::size_t>(*button)};
        }
        if (const auto side = Find(SIDE_NAMES, name); side && *side < 8) {
            return Source{Kind::RemoteSide, *side};
        }
    }
    return std::nullopt;
}

// lê o arquivo de controles do app
bool BuildControls() {
    if (s_state.controls_file.empty()) {
        return true;
    }
    std::string text;
    if (FileUtil::ReadFileToString(true, s_state.controls_file, text) == 0 && !FileUtil::Exists(s_state.controls_file)) {
        return false;
    }
    text.resize(std::min<std::size_t>(text.size(), 200000));
    Bindings bindings;
    const std::string_view all = text;
    std::size_t start = 0;
    for (int count = 0; count < 500 && start < all.size(); count++) {
        const std::size_t end = std::min(all.find('\n', start), all.size());
        std::string_view line = all.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        std::vector<std::string_view> part;
        for (std::size_t from = 0; line.size() <= 400 && from <= line.size();) {
            const std::size_t tab = std::min(line.find('\t', from), line.size());
            part.push_back(line.substr(from, tab - from));
            from = tab + 1;
        }
        if (part.size() < 4 || part[0] != "n3ds" || part[1] != "1") {
            continue;
        }
        for (std::size_t i = 0; i < TARGET_COUNT; i++) {
            for (std::size_t p = 3; TARGETS[i].name == part[2] && p < part.size(); p++) {
                if (const auto source = ParseSource(part[p])) {
                    bindings[i].push_back(*source);
                }
            }
        }
    }
    s_bindings = std::move(bindings);
    ApplyInputs();
    return true;
}

void ReleaseKeys() {
    s_in.keys.fill(false);
    ApplyInputs();
}

// letra, número ou sinal escrito na tecla → nome dela
const char* KeyFromCharacter(unsigned c)
{
    static constexpr std::pair<unsigned, const char*> SIGNS[] = {{',', "Comma"}, {'.', "Period"}, {'/', "Slash"}, {';', "Semicolon"},
        {'\'', "Apostrophe"}, {'[', "BracketLeft"}, {']', "BracketRight"}, {'-', "Minus"}, {'=', "Equal"}, {'\\', "Backslash"},
        {0xC7, "Ccedilla"}, {0xE7, "Ccedilla"}};
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    if (c >= 'A' && c <= 'Z')
        return KEYS[c - 'A'];
    if (c >= '0' && c <= '9')
        return KEYS[26 + c - '0'];
    for (const auto& [sign, name] : SIGNS)
    {
        if (sign == c)
            return name;
    }
    return nullptr;
}

// tecla do sistema → nome dela (nullptr: não é usada nos jogos)
const char* KeyName(unsigned long long code)
{
#ifdef _WIN32
    static constexpr std::pair<int, const char*> SPECIAL[] = {{VK_UP, "Up"}, {VK_DOWN, "Down"}, {VK_LEFT, "Left"}, {VK_RIGHT, "Right"},
        {VK_RETURN, "Return"}, {VK_BACK, "Backspace"}, {VK_SPACE, "Space"}, {VK_SHIFT, "Shift"}, {VK_CONTROL, "Control"},
        {VK_INSERT, "Insert"}, {VK_DELETE, "Delete"}, {VK_HOME, "Home"}, {VK_END, "End"}, {VK_PRIOR, "PageUp"}, {VK_NEXT, "PageDown"}};
    if (code >= VK_NUMPAD0 && code <= VK_NUMPAD9)
        return KEYS[36 + code - VK_NUMPAD0];
#else
    static constexpr std::pair<int, const char*> SPECIAL[] = {{SDLK_UP, "Up"}, {SDLK_DOWN, "Down"}, {SDLK_LEFT, "Left"}, {SDLK_RIGHT, "Right"},
        {SDLK_RETURN, "Return"}, {SDLK_BACKSPACE, "Backspace"}, {SDLK_SPACE, "Space"}, {SDLK_LSHIFT, "Shift"}, {SDLK_RSHIFT, "Shift"},
        {SDLK_LCTRL, "Control"}, {SDLK_RCTRL, "Control"}, {SDLK_INSERT, "Insert"}, {SDLK_DELETE, "Delete"}, {SDLK_HOME, "Home"},
        {SDLK_END, "End"}, {SDLK_PAGEUP, "PageUp"}, {SDLK_PAGEDOWN, "PageDown"}};
#endif
    for (const auto& [special, name] : SPECIAL)
    {
        if (static_cast<unsigned long long>(special) == code)
            return name;
    }
#ifdef _WIN32
    if (code < 0x30 || (code >= 0x60 && code < 0xBA))
        return nullptr;
    return KeyFromCharacter(MapVirtualKeyW(static_cast<UINT>(code), MAPVK_VK_TO_CHAR) & 0x7FFF);
#else
    return code < 0x100 ? KeyFromCharacter(static_cast<unsigned>(code)) : nullptr;
#endif
}

void SetKey(unsigned long long code, bool down) {
    const char* const name = KeyName(code);
    for (std::size_t i = 0; name && i < KEY_COUNT; i++) {
        if (std::strcmp(KEYS[i], name) == 0) {
            s_in.keys[i] = down;
        }
    }
    ApplyInputs();
}

// ---------------------------------------------------------------------------------------------------------------
// A janela do jogo e a ligação dela com o emulador
// ---------------------------------------------------------------------------------------------------------------
class Context final : public Frontend::GraphicsContext {
public:
    // pede um contexto ligado nesta thread: os dois dividem as texturas
    Context() {
        window = SDL_CreateWindow("", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 1, 1, SDL_WINDOW_HIDDEN | SDL_WINDOW_OPENGL);
        SDL_Window* const old_window = SDL_GL_GetCurrentWindow();
        const SDL_GLContext old_context = SDL_GL_GetCurrentContext();
        context = window ? SDL_GL_CreateContext(window) : nullptr;
        SDL_GL_MakeCurrent(old_window, old_context);
    }
    ~Context() override {
        if (context) {
            SDL_GL_DeleteContext(context);
        }
        if (window) {
            SDL_DestroyWindow(window);
        }
    }
    void MakeCurrent() override {
        SDL_GL_MakeCurrent(window, context);
    }
    void DoneCurrent() override {
        SDL_GL_MakeCurrent(window, nullptr);
    }
    bool Ok() const {
        return context != nullptr;
    }

private:
    SDL_Window* window = nullptr;
    SDL_GLContext context = nullptr;
};
class NoContext final : public Frontend::GraphicsContext {};

// enquanto o console é desmontado e montado de novo, a thread da imagem não pode olhar para ele (HoldPresent)
std::mutex s_present_mutex;
std::atomic_bool s_present_wait{false};

class GameWindow final : public Frontend::EmuWindow {
public:
    explicit GameWindow(bool vulkan_) : vulkan{vulkan_} {}

    // abre a janela, escondida. Falso: a placa não serve
    bool Open() {
        if (!vulkan) {
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
            SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
        }
        s_state.window = SDL_CreateWindow("AdvanceRetro", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 800, 480,
                                          SDL_WINDOW_HIDDEN | (vulkan ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL) | SDL_WINDOW_ALLOW_HIGHDPI |
                                              (s_state.parent ? SDL_WINDOW_BORDERLESS : SDL_WINDOW_RESIZABLE));
        if (!s_state.window && vulkan) { // sem o carregador do Vulkan no SDL, a janela comum também serve
            s_state.window = SDL_CreateWindow("AdvanceRetro", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 800, 480,
                                              SDL_WINDOW_HIDDEN | (s_state.parent ? SDL_WINDOW_BORDERLESS : SDL_WINDOW_RESIZABLE));
        }
        if (!s_state.window) {
            return false;
        }
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(s_state.window, &info)) {
            return false;
        }
#ifdef _WIN32
        window_info.type = Frontend::WindowSystemType::Windows;
        window_info.render_surface = reinterpret_cast<void*>(info.info.win.window);
#else
        window_info.type = Frontend::WindowSystemType::X11;
        window_info.display_connection = info.info.x11.display;
        window_info.render_surface = reinterpret_cast<void*>(info.info.x11.window);
#endif
        UpdateCurrentFramebufferLayout(800, 480);
        // os programas da placa guardados no disco são preparados no contexto do jogo. Em contextos de outras threads, as cores saem
        // erradas em algumas placas (visto no Mesa: o que vem dos vértices chega branco)
        strict_context_required = true;
        if (vulkan) {
            return true;
        }
        window_context = SDL_GL_CreateContext(s_state.window);
        if (!window_context || !gladLoadGLLoader(static_cast<GLADloadproc>(SDL_GL_GetProcAddress))) {
            return false;
        }
        auto core = std::make_unique<Context>();
        const bool ok = core->Ok();
        core_context = std::move(core);
        SDL_GL_MakeCurrent(s_state.window, nullptr);
        return ok;
    }

    void Resize(int w, int h) {
        UpdateCurrentFramebufferLayout(static_cast<unsigned>(std::max(w, 1)), static_cast<unsigned>(std::max(h, 1)));
    }
    void Relayout() {
        const auto& layout = GetFramebufferLayout();
        UpdateCurrentFramebufferLayout(layout.width, layout.height);
    }

    void PollEvents() override {} // quem cuida da janela é a thread principal

    std::unique_ptr<Frontend::GraphicsContext> CreateSharedContext() const override {
        if (vulkan) {
            return std::make_unique<NoContext>();
        }
        return std::make_unique<Context>();
    }
    void MakeCurrent() override {
        if (core_context) {
            core_context->MakeCurrent();
        }
    }
    void DoneCurrent() override {
        if (core_context) {
            core_context->DoneCurrent();
        }
    }
    void SaveContext() override {
        saved_window = SDL_GL_GetCurrentWindow();
        saved_context = SDL_GL_GetCurrentContext();
    }
    void RestoreContext() override {
        SDL_GL_MakeCurrent(saved_window, saved_context);
    }

    // a thread da imagem
    void PresentLoop(Core::System& system) {
        if (vulkan) {
            return; // o Vulkan do emulador mostra sozinho
        }
        SDL_GL_MakeCurrent(s_state.window, window_context);
        {
            const auto presenter = CreatePresenter(s_state.window);
            while (s_state.present) {
                const auto& layout = GetFramebufferLayout();
                presenter->Begin(static_cast<int>(layout.width), static_cast<int>(layout.height));
                {
                    std::lock_guard lock(s_present_mutex);
                    if (system.IsPoweredOn()) {
                        system.GPU().Renderer().TryPresent(30, false);
                    }
                }
                presenter->End(Settings::values.use_vsync.GetValue());
                while (s_present_wait && s_state.present) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        }
        SDL_GL_MakeCurrent(s_state.window, nullptr);
    }

private:
    bool vulkan;
    SDL_GLContext window_context = nullptr;
    std::unique_ptr<Frontend::GraphicsContext> core_context;
    SDL_Window* saved_window = nullptr;
    SDL_GLContext saved_context = nullptr;
};
GameWindow* s_game_window = nullptr; // nunca é destruída: o emulador pode estar usando quando o programa termina

void SendKey(int number) {
    Send("{\"ev\":\"key\",\"key\":\"F" + std::to_string(number) + "\"}");
}
void SendEscape() {
    Send("{\"ev\":\"escape\"}");
}
void MouseDown(bool left, int x, int y);
void MouseMove(int x, int y);
void MouseUp();

#ifdef _WIN32
HWND s_hwnd = nullptr;
WNDPROC s_sdl_proc = nullptr;
bool s_painting = false;

// a janela é do SDL, mas quem atende o teclado e o mouse somos nós: dentro de outra janela, o SDL não percebe o foco
LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    const int x = static_cast<short>(LOWORD(lparam)), y = static_cast<short>(HIWORD(lparam));
    switch (message) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN, repeat = down && (lparam & (1 << 30));
        // Esc (menu do app) e F1 a F12 (sair, tela cheia...) vão para o app; as outras teclas são do jogo
        if (wparam == VK_ESCAPE || (wparam >= VK_F1 && wparam <= VK_F12)) {
            if (down && !repeat) {
                if (wparam == VK_ESCAPE) {
                    SendEscape();
                } else if (wparam == VK_F4 && message == WM_SYSKEYDOWN) {
                    SendKey(10); // Alt+F4 no jogo: quem decide é o app
                } else {
                    SendKey(static_cast<int>(wparam - VK_F1) + 1);
                }
            }
            return 0;
        }
        if (!repeat) {
            SetKey(wparam, down);
        }
        return 0;
    }
    case WM_CHAR:
    case WM_SYSCHAR: // sem isto o Windows apita a cada Alt+tecla
    case WM_INPUT:
    case WM_DROPFILES:
    case WM_TOUCH:
    case WM_MOUSEWHEEL:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
        return 0;
    case WM_MOUSEMOVE:
        MouseMove(x, y);
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        MouseUp();
        return 0;
    case WM_KILLFOCUS:
        ReleaseKeys();
        break;
    case WM_CAPTURECHANGED:
        MouseUp();
        return 0;
    case WM_LBUTTONDOWN:
        SetCapture(hwnd);
        MouseDown(true, x, y);
        return 0;
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        MouseDown(false, x, y);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) != HTCLIENT) {
            break;
        }
        SetCursor(s_state.hide_cursor ? nullptr : LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
        return TRUE;
    // numa janela sem borda, o SDL diz ao Windows que a área de dentro tem sempre o tamanho com que ela nasceu
    case WM_NCCALCSIZE:
        if (s_state.parent && wparam) {
            return 0; // a área de dentro é a janela toda
        }
        break;
    // dentro de outra janela, só o ValidateRect do SDL não basta: o Windows pede para redesenhar sem parar
    case WM_PAINT: {
        PAINTSTRUCT paint;
        s_painting = true; // sem apagar o fundo: a imagem é a que a placa de vídeo desenhou
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        s_painting = false;
        return 0;
    }
    case WM_ERASEBKGND: {
        if (s_painting) {
            return 1;
        }
        RECT area;
        GetClientRect(hwnd, &area);
        FillRect(reinterpret_cast<HDC>(wparam), &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
    }
    case WM_CLOSE:
        SendKey(10);
        return 0;
    default:
        break;
    }
    return CallWindowProcW(s_sdl_proc, hwnd, message, wparam, lparam);
}

bool FindNative() {
    s_hwnd = static_cast<HWND>(s_game_window->GetWindowInfo().render_surface);
    if (!s_hwnd) {
        return false;
    }
    s_sdl_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(s_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WindowProc)));
    return true;
}

bool EmbedWindow() {
    const HWND parent = reinterpret_cast<HWND>(static_cast<uintptr_t>(s_state.parent));
    if (!IsWindow(parent)) {
        return false;
    }
    LONG_PTR style = GetWindowLongPtrW(s_hwnd, GWL_STYLE);
    style &= ~static_cast<LONG_PTR>(WS_POPUP | WS_OVERLAPPEDWINDOW);
    SetWindowLongPtrW(s_hwnd, GWL_STYLE, style | WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
    if (!SetParent(s_hwnd, parent)) {
        return false;
    }
    // a janela do app (Chromium) não guarda uma imagem própria no Windows, e o que a placa desenha numa janela dentro dela pode não
    // aparecer. "Em camadas", a do jogo passa a ter a imagem dela (pede o Windows 8 no manifesto do programa)
    SetWindowLongPtrW(s_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(s_hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
    if (!SetLayeredWindowAttributes(s_hwnd, 0, 255, LWA_ALPHA)) {
        std::fprintf(stderr, "AdvanceRetro: a janela do jogo ficou sem imagem propria (erro %d)\n", static_cast<int>(GetLastError()));
    }
    SetWindowPos(s_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    return true;
}

// HWND_TOP: ao mudar de tamanho, o Chromium do app põe a janela invisível dele por cima da nossa, e os cliques iriam para o app
void PlaceNative() {
    SetWindowPos(s_hwnd, HWND_TOP, s_state.bx, s_state.by, s_state.bw, s_state.bh, SWP_NOOWNERZORDER | SWP_NOACTIVATE);
}

void ShowNative(bool show) {
    ShowWindow(s_hwnd, show ? SW_SHOWNA : SW_HIDE);
    if (show) {
        SetFocus(s_hwnd);
    }
}

void FocusNative() {
    if (GetFocus() != s_hwnd) {
        SetFocus(s_hwnd);
    }
}

void ApplyCursor() {
    POINT p;
    if (s_hwnd && GetCursorPos(&p) && WindowFromPoint(p) == s_hwnd) {
        SetCursor(s_state.hide_cursor ? nullptr : LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
    }
}
#else
// o X11 só é usado nos testes. A ligação com ele é nossa
Display* s_display = nullptr;
Window s_xwindow = 0;

bool FindNative() {
    if (!s_display) {
        s_display = XOpenDisplay(nullptr);
    }
    s_xwindow = reinterpret_cast<Window>(s_game_window->GetWindowInfo().render_surface);
    return s_display != nullptr && s_xwindow != 0;
}

bool EmbedWindow() {
    XUnmapWindow(s_display, s_xwindow);
    XSetWindowAttributes a{};
    a.override_redirect = 1;
    XChangeWindowAttributes(s_display, s_xwindow, CWOverrideRedirect, &a);
    XReparentWindow(s_display, s_xwindow, static_cast<Window>(s_state.parent), 0, 0);
    XSync(s_display, 0);
    return true;
}

void PlaceNative() {
    XMoveResizeWindow(s_display, s_xwindow, s_state.bx, s_state.by, static_cast<unsigned>(s_state.bw), static_cast<unsigned>(s_state.bh));
    XSync(s_display, 0);
}

void ShowNative(bool show) {
    if (show) {
        XMapRaised(s_display, s_xwindow);
        XSync(s_display, 0);
        XSetInputFocus(s_display, s_xwindow, RevertToParent, CurrentTime);
    } else {
        XUnmapWindow(s_display, s_xwindow);
    }
    XSync(s_display, 0);
}

void FocusNative() {}
void ApplyCursor() {}
#endif

void PlaceWindow() {
    PlaceNative();
    s_game_window->Resize(s_state.bw, s_state.bh);
#ifndef _WIN32
    SDL_Event e;
    SDL_PumpEvents();
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT) > 0) {
    }
#endif
}

// a janela aparece quando o jogo já tem imagem, o app já disse o lugar dela e o menu do app não está aberto
void ShowIfReady() {
    if (!s_state.parent || !s_state.running_sent || !s_state.have_bounds || s_state.hidden) {
        return;
    }
    PlaceWindow();
    if (!s_state.shown) {
        s_state.shown = true;
        ShowNative(true);
    }
}

// na tela de baixo, o mouse é a caneta do 3DS. Fora dela, dois cliques valem a tela cheia do app
void MouseDown(bool left, int x, int y) {
    FocusNative();
    if (!left) {
        return;
    }
    if (s_state.running && x >= 0 && y >= 0 && s_game_window->TouchPressed(static_cast<unsigned>(x), static_cast<unsigned>(y))) {
        s_state.touching = true;
        s_state.last_click = {};
        return;
    }
    const auto now = Clock::now();
    if (now - s_state.last_click < std::chrono::milliseconds(450)) {
        SendKey(11);
        s_state.last_click = {};
        return;
    }
    s_state.last_click = now;
}

void MouseMove(int x, int y) {
    if (s_state.touching) {
        s_game_window->TouchMoved(static_cast<unsigned>(std::max(x, 0)), static_cast<unsigned>(std::max(y, 0)));
    }
}

void MouseUp() {
    if (std::exchange(s_state.touching, false)) {
        s_game_window->TouchReleased();
    }
}

// ---------------------------------------------------------------------------------------------------------------
// A thread do jogo
// ---------------------------------------------------------------------------------------------------------------
Core::System& System() {
    return Core::System::GetInstance();
}

// pede para a thread do jogo fazer uma coisa, entre dois pedaços do jogo (ou com ele em pausa)
void Post(std::function<void()> job) {
    {
        std::lock_guard lock(s_state.job_mutex);
        s_state.jobs.push_back(std::move(job));
    }
    s_state.job_cv.notify_all();
}

// enquanto o console é desmontado e montado de novo (reiniciar, abrir um estado salvo), a thread da imagem não pode olhar para ele
bool s_present_held = false; // só a thread do jogo
void HoldPresent() {
    if (!s_present_held) {
        s_present_wait = true;
        s_present_mutex.lock();
        s_present_held = true;
    }
}
void ReleasePresent() {
    if (std::exchange(s_present_held, false)) {
        s_present_mutex.unlock();
        s_present_wait = false;
    }
}

struct Picture {
    int width = 0, height = 0;
    std::vector<u8> pixels; // BGRA
    bool flip = false;
    std::atomic_bool done{false};
};
std::shared_ptr<Picture> s_last_picture; // a do momento da pausa. Só a thread do jogo mexe

void HandleResult(Core::System::ResultStatus result);

// a imagem das duas telas, como estão arrumadas. Ela é desenhada junto com o próximo quadro: o jogo anda um pouquinho
std::shared_ptr<Picture> TakePicture() {
    auto& renderer = System().GPU().Renderer();
    if (renderer.IsScreenshotPending()) {
        return nullptr;
    }
    const auto layout = Layout::FrameLayoutFromResolutionScale(std::max(1u, renderer.GetResolutionScaleFactor()));
    auto picture = std::make_shared<Picture>();
    picture->width = static_cast<int>(layout.width);
    picture->height = static_cast<int>(layout.height);
    picture->pixels.resize(static_cast<std::size_t>(layout.width) * layout.height * 4);
    renderer.RequestScreenshot(
        picture->pixels.data(),
        [picture](bool flip) {
            picture->flip = flip;
            picture->done = true;
        },
        layout);
    const auto limit = Clock::now() + std::chrono::milliseconds(500);
    while (!picture->done && Clock::now() < limit && !s_state.quit) {
        const auto result = System().RunLoop();
        if (result != Core::System::ResultStatus::Success) {
            HandleResult(result);
            break;
        }
    }
    return picture->done ? picture : nullptr;
}

// max: largura máxima (0: do tamanho que está)
std::vector<u8> EncodePng(const Picture& picture, int max) {
    const int step = max > 0 ? std::max(1, (picture.width + max - 1) / max) : 1, w = picture.width / step, h = picture.height / step;
    std::vector<u8> rgb(static_cast<std::size_t>(w) * h * 3), png;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            std::array<unsigned, 3> sum{};
            for (int j = 0; j < step; j++) {
                const int from = picture.flip ? picture.height - 1 - (y * step + j) : y * step + j;
                const u8* p = &picture.pixels[(static_cast<std::size_t>(from) * picture.width + static_cast<std::size_t>(x) * step) * 4];
                for (int i = 0; i < step; i++, p += 4) {
                    sum[0] += p[2];
                    sum[1] += p[1];
                    sum[2] += p[0];
                }
            }
            for (std::size_t c = 0; c < 3; c++) {
                rgb[(static_cast<std::size_t>(y) * w + x) * 3 + c] = static_cast<u8>(sum[c] / static_cast<unsigned>(step * step));
            }
        }
    }
    if (lodepng::encode(png, rgb, static_cast<unsigned>(w), static_cast<unsigned>(h), LCT_RGB, 8) != 0) {
        png.clear();
    }
    return png;
}

bool WriteFile(const fs::path& path, const std::vector<u8>& data) {
#ifdef _WIN32
    FILE* const file = _wfopen(path.c_str(), L"wb");
#else
    FILE* const file = std::fopen(path.c_str(), "wb");
#endif
    if (!file) {
        return false;
    }
    const bool ok = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    return std::fclose(file) == 0 && ok && !data.empty();
}

// o arquivo do estado, com o nome que o Azahar dá: código do jogo e espaço
fs::path StateFile(int slot) {
    char number[8];
    std::snprintf(number, sizeof(number), ".%02d.cst", slot);
    return Path(s_state.states) / (s_state.code + number);
}

// pedidos do jogo que ainda não terminaram (gravar um arquivo, por exemplo) impedem de salvar o estado: espera um pouco
bool WaitQuiet() {
    const auto limit = Clock::now() + std::chrono::seconds(5);
    while (System().Kernel().AreAsyncOperationsPending()) {
        if (Clock::now() > limit || System().RunLoop() != Core::System::ResultStatus::Success) {
            return false;
        }
    }
    return true;
}

void SaveSlot(int slot, bool paused) {
    const auto picture = paused && s_last_picture ? s_last_picture : TakePicture();
    try {
        if (!WaitQuiet()) {
            SendError("savestate", "o jogo está ocupado agora. Tente de novo daqui a pouco");
            return;
        }
        System().SaveState(static_cast<u32>(slot));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "AdvanceRetro: %s\n", e.what());
        SendError("savestate", "não foi possível salvar o estado");
        return;
    }
    if (picture && !WriteFile(Path(s_state.states) / (std::to_string(slot) + ".png"), EncodePng(*picture, 400))) {
        SendError("savestate", "o estado foi salvo sem a miniatura");
    }
    Send("{\"ev\":\"saved\",\"slot\":" + std::to_string(slot) + "}");
}

void LoadSlot(int slot) {
    try {
        if (!WaitQuiet()) {
            SendError("loadstate", "o jogo está ocupado agora. Tente de novo daqui a pouco");
            return;
        }
        System().LoadState(static_cast<u32>(slot));
    } catch (const std::exception& e) {
        ReleasePresent();
        std::fprintf(stderr, "AdvanceRetro: %s\n", e.what());
        // de outra versão, ele é recusado antes de mexer no jogo; estragado, a memória pode ter ficado pela metade: o console liga de novo
        const bool intact = std::string_view(e.what()) == "Invalid savestate";
        SendError("loadstate", intact ? "este estado salvo é de outra versão do emulador e não abre nesta" : "este estado salvo está estragado. O jogo recomeçou");
        if (!intact) {
            System().RequestReset();
        }
        return;
    }
    s_last_picture = nullptr;
    System().frame_limiter.WaitOnce();
    Send("{\"ev\":\"loaded\"}");
}

void TakeScreenshot(bool paused) {
    const auto picture = paused && s_last_picture ? s_last_picture : TakePicture();
    char name[64];
    const std::time_t now = std::time(nullptr);
    std::strftime(name, sizeof(name), "3DS-%Y-%m-%d_%H-%M-%S", std::localtime(&now));
    std::error_code ec;
    const fs::path dir = Path(s_state.shots);
    fs::create_directories(dir, ec);
    fs::path path = dir / (std::string(name) + ".png");
    for (int i = 2; i < 20 && fs::exists(path, ec); i++) {
        path = dir / (std::string(name) + "_" + std::to_string(i) + ".png");
    }
    if (picture && WriteFile(path, EncodePng(*picture, 0))) {
        SendAck("screenshot");
    } else {
        SendError("screenshot", "não foi possível salvar a captura");
    }
}

// leitura da memória do jogo para o placar dos torneios, pelo endereço que o jogo usa
void Peek(u32 address, int length) {
    const auto process = System().Kernel().GetCurrentProcess();
    std::array<u8, 16> data{};
    auto& memory = System().Memory();
    if (!process || !memory.IsValidVirtualAddress(*process, address) ||
        !memory.IsValidVirtualAddress(*process, address + static_cast<u32>(length) - 1)) {
        SendError("peek", "endereço fora da memória do jogo");
        return;
    }
    memory.ReadBlock(*process, address, data.data(), static_cast<std::size_t>(length));
    std::string hex;
    char b[9];
    for (int i = 0; i < length; i++) {
        std::snprintf(b, sizeof(b), "%02x", data[static_cast<std::size_t>(i)]);
        hex += b;
    }
    std::snprintf(b, sizeof(b), "%08x", address);
    Send(std::string("{\"ev\":\"mem\",\"addr\":\"") + b + "\",\"hex\":\"" + hex + "\"}");
}

// a cada segundo: os quadros que o jogo desenhou e os que a tela mostrou
void ReportPerf() {
    const auto r = System().GetAndResetPerfStats();
    Send("{\"ev\":\"perf\",\"fps\":" + JsonNumber(r.game_fps) + ",\"vps\":" + JsonNumber(r.system_fps) + ",\"speed\":" + JsonNumber(r.emulation_speed * 100.0) + "}");
}

// O teclado do console: o jogo pede um texto, e quem mostra o campo é o app
class Keyboard final : public Frontend::SoftwareKeyboard {
public:
    void Execute(const Frontend::KeyboardConfig& config_) override {
        SoftwareKeyboard::Execute(config_);
        waiting = true;
        Ask("");
    }
    void ShowError(const std::string& error) override {
        waiting = true;
        Ask(error);
    }
    // a resposta do app, já na thread do jogo. button: 0 desistir, 1 pronto
    void Answer(const std::string& text, int button) {
        if (!waiting) {
            return;
        }
        const bool numbers = config.type == Frontend::KeyboardType::NumPad;
        const u8 last = config.button_config == Frontend::ButtonConfig::Triple ? 2 : config.button_config == Frontend::ButtonConfig::Dual ? 1 : 0;
        const auto error = Finalize(text, button == 1 ? last : 0);
        using E = Frontend::ValidationError;
        if (error == E::None) {
            waiting = false;
            return;
        }
        Ask(error == E::MaxLengthExceeded ? "O texto ficou comprido demais."
            : error == E::FixedLengthRequired ? "Este texto precisa ter " + std::to_string(config.max_text_length) + " letras."
            : error == E::EmptyInputNotAllowed || error == E::BlankInputNotAllowed ? std::string("Escreva alguma coisa.")
            : error == E::MaxDigitsExceeded ? std::string("Tem números demais.")
            : numbers ? std::string("Só números.") : std::string("O jogo não aceita este texto."));
    }

private:
    void Ask(const std::string& error) {
        Send("{\"ev\":\"keyboard\",\"max\":" + std::to_string(config.max_text_length) + ",\"hint\":" + JsonString(Shorten(config.hint_text, 300)) +
             ",\"numbers\":" + (config.type == Frontend::KeyboardType::NumPad ? "true" : "false") + ",\"lines\":" + (config.multiline_mode ? "true" : "false") +
             ",\"cancel\":" + (config.button_config == Frontend::ButtonConfig::Single || config.button_config == Frontend::ButtonConfig::None ? "false" : "true") +
             ",\"error\":" + JsonString(Shorten(error, 200)) + "}");
    }
    bool waiting = false;
};
std::shared_ptr<Keyboard> s_keyboard;

void WakeMain() {
    SDL_Event e{};
    e.type = SDL_USEREVENT;
    SDL_PushEvent(&e);
}

// fecha tudo e sai. Pode vir de qualquer thread; quem faz é a principal
void AskStop() {
    s_state.channel_lost = true;
    WakeMain();
}

void HandleResult(Core::System::ResultStatus result) {
    using R = Core::System::ResultStatus;
    switch (result) {
    case R::Success:
        return;
    case R::ShutdownRequested: // o jogo acabou por conta própria
        s_state.quit = true;
        AskStop();
        return;
    case R::ErrorSystemFiles:
        Notice("Este jogo pediu um arquivo do sistema do 3DS que não está aqui. Se ele parar, copie os arquivos de sistema do seu 3DS pelo Azahar.");
        return;
    case R::ErrorCoreExceptionRaised:
        Notice("O jogo parou por um erro. Reinicie ou volte a um estado salvo.");
        break;
    default:
        Notice("O jogo parou por um erro do emulador. Abra de novo e volte a um estado salvo.");
        break;
    }
    std::fprintf(stderr, "AdvanceRetro: o jogo parou: %s\n", System().GetStatusDetails().c_str());
    std::lock_guard lock(s_state.job_mutex);
    s_state.paused = true;
}

const char* LoadProblem(Core::System::ResultStatus result) {
    using R = Core::System::ResultStatus;
    switch (result) {
    case R::ErrorLoader_ErrorEncrypted:
        return "Este arquivo está protegido e não abre. Use uma cópia aberta (descriptografada) do seu próprio jogo.";
    case R::ErrorLoader_ErrorGbaTitle:
        return "Este é um jogo de Game Boy Advance vendido para o 3DS, que este emulador não abre. Use a versão de GBA dele.";
    case R::ErrorGetLoader:
    case R::ErrorSystemMode:
    case R::ErrorLoader_ErrorInvalidFormat:
        return "Este arquivo não parece um jogo de 3DS, ou está incompleto.";
    case R::ErrorLoader_ErrorPatches:
    case R::ErrorLoader_ErrorPatchesInvalidTitle:
        return "A modificação instalada neste jogo não serve para ele. Tire da pasta de mods do Azahar e tente de novo.";
    default:
        return "O jogo não abriu. O arquivo pode estar incompleto.";
    }
}

[[noreturn]] void Quit(int code) {
    Finish();
    std::fflush(nullptr);
    std::_Exit(code);
}

void SendProgress(std::size_t done, std::size_t total) {
    static Clock::time_point last{};
    const auto now = Clock::now();
    if (total == 0 || now - last < std::chrono::milliseconds(150)) {
        return;
    }
    last = now;
    Send("{\"ev\":\"progress\",\"text\":\"preparing\",\"done\":" + std::to_string(done * 10000 / total) + ",\"total\":10000}");
}

// Um .cia é um instalador: na primeira vez ele vai para o cartão SD do console, e daí em diante o jogo abre de lá
std::string OpenCia(const std::string& file) {
    FileSys::CIAContainer container;
    FileUtil::IOFile input(file, "rb");
    if (container.Load(&input) != Loader::ResultStatus::Success) {
        Notice(LoadProblem(Core::System::ResultStatus::ErrorLoader_ErrorInvalidFormat));
        Quit(1);
    }
    const u64 id = container.GetTitleMetadata().GetTitleID();
    const auto place = Service::AM::GetTitleMediaType(id);
    char name[32];
    std::snprintf(name, sizeof(name), "instalando-%016llX", static_cast<unsigned long long>(id));
    const std::string mark = WithSlash(s_state.data) + "advanceretro/" + name; // ficou pela metade da outra vez: instala de novo
    if (!FileUtil::Exists(Service::AM::GetTitleContentPath(place, id)) || FileUtil::Exists(mark)) {
        FileUtil::CreateFullPath(mark);
        FileUtil::CreateEmptyFile(mark);
        using I = Service::AM::InstallStatus;
        const auto result = Service::AM::InstallCIA(file, SendProgress);
        if (result != I::Success) {
            Notice(result == I::ErrorEncrypted ? LoadProblem(Core::System::ResultStatus::ErrorLoader_ErrorEncrypted)
                                               : "Este arquivo .cia não instalou. Ele pode estar incompleto, ou falta espaço no disco.");
            Quit(1);
        }
        FileUtil::Delete(mark);
    }
    if ((id >> 32) == 0x0004000E || (id >> 32) == 0x0004008C) {
        Notice("Pronto: a atualização ou o conteúdo extra está instalado. Agora abra o jogo.");
        Quit(1);
    }
    return Service::AM::GetTitleContentPath(place, id);
}

void GameThread() {
    auto& system = System();
    s_game_window->MakeCurrent();
    const std::string nand_config = FileUtil::GetUserPath(FileUtil::UserPath::NANDDir) + "data/00000000000000000000000000000000/sysdata/00010017/00000000/config";
    const bool new_console = !FileUtil::Exists(nand_config);
    const auto loaded = system.Load(*s_game_window, s_state.rom);
    if (loaded != Core::System::ResultStatus::Success) {
        std::fprintf(stderr, "AdvanceRetro: o jogo nao abriu (%u) %s\n", static_cast<unsigned>(loaded), system.GetStatusDetails().c_str());
        Notice(LoadProblem(loaded));
        Quit(1);
    }
    if (new_console) { // ninguém escolheu o idioma ainda: o do app
        if (const auto cfg = Service::CFG::GetModule(system)) {
            cfg->SetSystemLanguage(static_cast<Service::CFG::SystemLanguage>(s_state.language));
            cfg->UpdateConfigNANDSavegame();
        }
    }
    u64 program = 0;
    system.GetAppLoader().ReadProgramId(program);
    system.GPU().ApplyPerProgramSettings(program);
    const auto progress = [](VideoCore::LoadCallbackStage stage, std::size_t value, std::size_t total, const std::string&) {
        if (stage != VideoCore::LoadCallbackStage::Complete) {
            SendProgress(value, total);
        }
    };
    if (!system.GPU().Renderer().Rasterizer()->DiskResourcesLoadCrashed(program)) {
        system.GPU().Renderer().Rasterizer()->LoadDefaultDiskResources(s_state.quit, progress);
    }
    s_game_window->MakeCurrent();
    system.RegisterCoreLoopThreadId();

    while (!s_state.quit) {
        std::function<void()> job;
        bool paused;
        {
            std::unique_lock lock(s_state.job_mutex);
            if (s_state.paused) {
                s_state.job_cv.wait(lock, [] { return !s_state.jobs.empty() || !s_state.paused || s_state.quit; });
            }
            if (!s_state.jobs.empty()) {
                job = std::move(s_state.jobs.front());
                s_state.jobs.pop_front();
            }
            paused = s_state.paused;
        }
        if (job) {
            job();
            continue;
        }
        if (paused) {
            continue;
        }
        HandleResult(system.RunLoop());
        if (!s_state.running && system.IsPoweredOn() && system.GPU().Renderer().GetCurrentFrame() > 0) {
            s_state.running = true;
            WakeMain();
        }
    }
    ReleasePresent();
    s_game_window->DoneCurrent(); // quem fecha o console é a thread principal
}

// ---------------------------------------------------------------------------------------------------------------
// Pausa, saída e ajustes. Na thread principal
// ---------------------------------------------------------------------------------------------------------------
void StopGame() {
    if (s_state.stopping.exchange(true)) {
        return;
    }
    SendState("stopping");
    ApplyInputs();
    // se a saída travar, não deixa um programa invisível aberto atrás do app
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(12));
        Quit(0);
    }).detach();
}

void Pause() {
    const bool running = s_state.running;
    Post([running] {
        {
            std::lock_guard lock(s_state.job_mutex);
            if (s_state.paused) {
                return;
            }
        }
        // a imagem do momento da pausa serve para a captura e para a miniatura dos estados salvos
        s_last_picture = running ? TakePicture() : nullptr;
        {
            std::lock_guard lock(s_state.job_mutex);
            s_state.paused = true;
        }
        WakeMain();
        if (running) {
            SendState("paused");
        }
    });
}

void Resume() {
    Post([] {
        {
            std::lock_guard lock(s_state.job_mutex);
            s_state.paused = false;
        }
        s_last_picture = nullptr;
        if (System().IsPoweredOn()) {
            System().frame_limiter.WaitOnce();
        }
        WakeMain();
        if (s_state.running) {
            SendState("running");
        }
    });
}

void Relayout() {
    s_game_window->Relayout();
}

void SwapScreens() {
    const bool swap = !Settings::values.swap_screen.GetValue();
    Settings::values.swap_screen = swap;
    Relayout();
    Send(std::string("{\"ev\":\"screen\",\"swap\":") + (swap ? "1}" : "0}"));
}

// onde a tela de toque está na janela, de 0 a 10000: quem joga pelo celular toca nela. w 0: não está à vista
void SendTouchArea() {
    static std::array<unsigned, 4> last{1, 0, 0, 0};
    const auto& layout = s_game_window->GetFramebufferLayout();
    std::array<unsigned, 4> now{};
    if (layout.bottom_screen_enabled && layout.width && layout.height) {
        const auto& r = layout.bottom_screen;
        now = {r.left * 10000 / layout.width, r.top * 10000 / layout.height, r.GetWidth() * 10000 / layout.width, r.GetHeight() * 10000 / layout.height};
    }
    if (std::exchange(last, now) != now) {
        Send("{\"ev\":\"touch\",\"x\":" + std::to_string(now[0]) + ",\"y\":" + std::to_string(now[1]) + ",\"w\":" + std::to_string(now[2]) + ",\"h\":" + std::to_string(now[3]) + "}");
    }
}

struct Setting {
    std::string_view key;
    int min, max;
    void (*apply)(int);
};

void UpdateShaders() {
    Post([] {
        if (System().IsPoweredOn()) {
            System().GPU().Renderer().Settings().shader_update_requested = true;
        }
    });
}

const Setting SETTINGS[] = {
    {"screen", 0, 4,
     [](int v) {
         using L = Settings::LayoutOption;
         static constexpr L LAYOUTS[] = {L::Default, L::LargeScreen, L::SideScreen, L::HybridScreen, L::SingleScreen};
         Settings::values.layout_option = LAYOUTS[v];
         Relayout();
     }},
    {"swap", 0, 1,
     [](int v) {
         Settings::values.swap_screen = v != 0;
         Relayout();
     }},
    {"scale", 1, 10, [](int v) { Settings::values.resolution_factor = static_cast<u32>(v); }},
    {"filter", 0, 5, [](int v) { Settings::values.texture_filter = static_cast<Settings::TextureFilter>(v); }},
    {"smooth", 0, 1,
     [](int v) {
         Settings::values.filter_mode = v != 0;
         UpdateShaders();
     }},
    {"stereo", 0, 2,
     [](int v) {
         using S = Settings::StereoRenderOption;
         static constexpr S MODES[] = {S::Off, S::Anaglyph, S::SideBySide};
         Settings::values.render_3d = MODES[v];
         Relayout();
         UpdateShaders();
     }},
    {"depth", 0, 100, [](int v) { Settings::values.factor_3d = static_cast<u32>(v); }},
    {"speed", 0, 400, [](int v) { Settings::values.frame_limit = static_cast<double>(v); }},
    {"volume", 0, 100, [](int v) { Settings::values.volume = static_cast<float>(v) / 100.0f; }},
    {"vsync", 0, 1, [](int v) { Settings::values.use_vsync = v != 0; }},
    {"cursor", 0, 1,
     [](int v) {
         s_state.hide_cursor = v == 0;
         ApplyCursor();
     }},
};

std::optional<std::string> ParseText(std::string_view hex) {
    std::string text;
    if (hex.size() % 2 || hex.size() > 2000) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const auto v = ParseHex8("000000" + std::string(hex.substr(i, 2)));
        if (!v) {
            return std::nullopt;
        }
        text.push_back(static_cast<char>(*v));
    }
    return text;
}

void HandleCommand(const std::string& line) {
    const std::vector<std::string_view> w = SplitWords(line);
    if (w.empty()) {
        return;
    }
    const std::string_view cmd = w[0];
    const std::size_t n = w.size();
    const bool playing = s_state.running_sent;
    if (n == 1 && cmd == "pause") {
        SendAck(cmd);
        Pause();
    } else if (n == 1 && cmd == "resume") {
        SendAck(cmd);
        Resume();
    } else if (n == 1 && cmd == "stop") {
        SendAck(cmd);
        StopGame();
    } else if (n == 1 && (cmd == "show" || cmd == "hide")) {
        s_state.hidden = cmd == "hide";
        if (s_state.hidden) {
            // as teclas apertadas vão ser soltas na janela do app: sem isto, ficariam presas no jogo na volta
            ReleaseKeys();
            MouseUp();
            if (std::exchange(s_state.shown, false)) {
                ShowNative(false);
            }
        } else {
            ShowIfReady();
        }
        SendAck(cmd);
    } else if (n == 1 && cmd == "ping") {
        SendAck(cmd);
    } else if (n == 1 && cmd == "pads") {
        if (BuildControls()) {
            SendAck(cmd);
        } else {
            SendError(cmd, "o arquivo de controles não abriu");
        }
    } else if ((n == 7 || (n == 3 && w[2] == "off")) && cmd == "input") {
        // sem "ack": chegam dezenas por segundo
        const auto player = ParseInt(w[1], 1, 4);
        const auto mask = n == 3 ? std::optional<int>(0) : ParseInt(w[2], 0, 65535);
        std::array<int, 4> axes = {128, 128, 128, 128};
        bool ok = player && mask;
        for (std::size_t i = 3; ok && i < n; i++) {
            const auto v = ParseInt(w[i], 0, 255);
            ok = v.has_value();
            axes[i - 3] = v.value_or(128);
        }
        if (!ok) {
            SendError(cmd, "botões inválidos");
            return;
        }
        s_in.remotes[static_cast<std::size_t>(*player - 1)] = {*mask, axes}; // o 3DS é de um jogador só: todos no mesmo controle
        ApplyInputs();
    } else if (cmd == "touch" && (n == 3 || (n == 2 && w[1] == "off"))) {
        if (n == 2) {
            MouseUp();
            return;
        }
        const auto x = ParseInt(w[1], 0, 1000), y = ParseInt(w[2], 0, 1000);
        const auto& layout = s_game_window->GetFramebufferLayout();
        if (!x || !y || !playing) {
            SendError(cmd, "toque inválido");
        } else if (layout.bottom_screen_enabled) {
            const auto& r = layout.bottom_screen;
            const unsigned px = r.left + r.GetWidth() * static_cast<unsigned>(*x) / 1001, py = r.top + r.GetHeight() * static_cast<unsigned>(*y) / 1001;
            if (s_state.touching) {
                s_game_window->TouchMoved(px, py);
            } else {
                s_state.touching = s_game_window->TouchPressed(px, py);
            }
        }
    } else if (n == 5 && cmd == "bounds") {
        const auto x = ParseInt(w[1], -16384, 16384), y = ParseInt(w[2], -16384, 16384);
        const auto width = ParseInt(w[3], 1, 16384), height = ParseInt(w[4], 1, 16384);
        if (!x || !y || !width || !height) {
            SendError(cmd, "posição inválida");
            return;
        }
        s_state.bx = *x;
        s_state.by = *y;
        s_state.bw = *width;
        s_state.bh = *height;
        s_state.have_bounds = true;
        if (s_state.parent) {
            PlaceWindow();
        }
        ShowIfReady();
        SendAck(cmd);
    } else if (n == 3 && cmd == "set") {
        const auto* it = std::find_if(std::begin(SETTINGS), std::end(SETTINGS), [&](const Setting& s) { return s.key == w[1]; });
        if (it == std::end(SETTINGS)) {
            SendError(cmd, "configuração desconhecida");
            return;
        }
        const auto value = ParseInt(w[2], it->min, it->max);
        if (!value) {
            SendError(cmd, "valor fora do limite");
            return;
        }
        it->apply(*value);
        SendAck(cmd);
    } else if ((n == 2 || n == 3) && cmd == "text") {
        const auto button = ParseInt(w[1], 0, 1);
        const auto text = ParseText(n == 3 ? w[2] : std::string_view{});
        if (!button || !text) {
            SendError(cmd, "texto inválido");
            return;
        }
        SendAck(cmd);
        Post([text = *text, button = *button] { s_keyboard->Answer(text, button); });
    } else if (n == 1 && (cmd == "reset" || cmd == "screenshot")) {
        if (!playing) {
            SendError(cmd, "nenhum jogo aberto");
        } else if (cmd == "reset") {
            SendAck(cmd);
            Post([] { System().RequestReset(); });
            Resume();
        } else {
            Post([] { TakeScreenshot(Paused()); });
        }
    } else if (n == 2 && (cmd == "savestate" || cmd == "loadstate")) {
        const auto slot = ParseInt(w[1], 1, 10);
        std::error_code ec;
        if (!slot) {
            SendError(cmd, "espaço inválido");
        } else if (!playing) {
            SendError(cmd, "nenhum jogo aberto");
        } else if (cmd == "savestate") {
            SendAck(cmd);
            Post([slot = *slot] { SaveSlot(slot, Paused()); });
        } else if (!fs::exists(StateFile(*slot), ec)) {
            SendError(cmd, "não há estado salvo neste espaço");
        } else {
            SendAck(cmd);
            Post([slot = *slot] { LoadSlot(slot); });
        }
    } else if (n == 3 && cmd == "peek") {
        const auto address = ParseHex8(w[1]);
        const auto length = ParseInt(w[2], 1, 16);
        if (!address || !length) {
            SendError(cmd, "endereço inválido");
        } else if (!playing) {
            SendError(cmd, "nenhum jogo aberto");
        } else {
            Post([address = *address, length = *length] { Peek(address, length); });
        }
    } else {
        SendError(cmd, "comando desconhecido");
    }
}

void DrainCommands() {
    while (!s_state.stopping) {
        std::string line;
        {
            std::lock_guard lock(s_state.queue_mutex);
            if (s_state.queue.empty()) {
                break;
            }
            line = std::move(s_state.queue.front());
            s_state.queue.pop_front();
        }
        HandleCommand(line);
    }
    if (s_state.channel_lost && !s_state.stopping) {
        StopGame();
    }
}

void ReaderThread() {
    std::string buffer;
    char chunk[1024];
    bool bad = false;
    while (!bad) {
        const int got = s_state.transport.Read(chunk, sizeof(chunk));
        if (got <= 0) {
            break;
        }
        buffer.append(chunk, static_cast<std::size_t>(got));
        std::size_t pos;
        while (!bad && (pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            bad = line.size() > MAX_LINE;
            if (bad || line.empty()) {
                continue;
            }
            // ainda abrindo: sair não pode esperar
            if (line == "stop" && !s_state.running) {
                SendAck("stop");
                Quit(0);
            }
            {
                std::lock_guard lock(s_state.queue_mutex);
                s_state.queue.push_back(std::move(line));
            }
            WakeMain();
        }
        bad = bad || buffer.size() > MAX_LINE;
    }
    // o app fechou o canal (ou caiu): fecha o jogo
    s_state.connected.store(false, std::memory_order_release);
    std::fprintf(stderr, "AdvanceRetro: o canal com o app fechou; encerrando o jogo\n");
    if (!s_state.running) {
        std::_Exit(0);
    }
    AskStop();
}

bool Connect() {
    // a senha vem do ambiente e sai dele logo depois (não passa para outros programas nem para o jogo)
    const char* env = std::getenv("AR_IPC_TOKEN");
    const std::string token = env ? env : "";
#ifdef _WIN32
    _putenv_s("AR_IPC_TOKEN", "");
#else
    unsetenv("AR_IPC_TOKEN");
#endif
    if (token.empty() || token.size() > 128 || !s_state.transport.Open(s_state.address)) {
        return false;
    }
    s_state.connected.store(true, std::memory_order_release);
    Send("{\"ev\":\"hello\",\"token\":" + JsonString(token) + ",\"emu\":\"azahar\",\"version\":" + JsonString(Shorten(Common::g_build_fullname, 60)) +
         ",\"embedded\":" + (s_state.parent ? "true" : "false") + ",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Controles de verdade, pelo SDL
// ---------------------------------------------------------------------------------------------------------------
Pad* FindPad(SDL_JoystickID id) {
    for (Pad& pad : s_in.pads) {
        if (pad.id == id) {
            return &pad;
        }
    }
    return nullptr;
}

void OpenPad(int device) {
    SDL_GameController* const handle = SDL_GameControllerOpen(device);
    if (!handle) {
        return;
    }
    const SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(handle));
    if (FindPad(id)) {
        SDL_GameControllerClose(handle); // o SDL conta quantas vezes abriu
        return;
    }
    // sensores de movimento (PlayStation, Switch): valem como inclinar o console
    for (const SDL_SensorType sensor : {SDL_SENSOR_ACCEL, SDL_SENSOR_GYRO}) {
        if (SDL_GameControllerHasSensor(handle, sensor)) {
            SDL_GameControllerSetSensorEnabled(handle, sensor, SDL_TRUE);
        }
    }
    Pad pad;
    pad.handle = handle;
    pad.id = id;
    s_in.pads.push_back(pad);
}

void ClosePad(SDL_JoystickID id) {
    for (auto it = s_in.pads.begin(); it != s_in.pads.end(); ++it) {
        if (it->id == id) {
            SDL_GameControllerClose(it->handle);
            s_in.pads.erase(it);
            const std::array<float, 6> still{0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
            for (std::size_t i = 0; i < still.size(); i++) {
                s_out.motion[i] = still[i];
            }
            ApplyInputs();
            return;
        }
    }
}

void PadButton(const SDL_ControllerButtonEvent& event) {
    // na ordem de PAD_NAMES
    static constexpr int CODES[PAD_BUTTONS] = {SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
                                               SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_LEFTSTICK,
                                               SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
                                               SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
                                               SDL_CONTROLLER_BUTTON_DPAD_RIGHT};
    if (event.button == SDL_CONTROLLER_BUTTON_GUIDE) { // botão do meio (PS, Xbox): abre o menu do app
        if (event.state == SDL_PRESSED) {
            SendEscape();
        }
        return;
    }
    Pad* const pad = FindPad(event.which);
    for (std::size_t i = 0; pad && i < PAD_BUTTONS; i++) {
        if (CODES[i] == event.button) {
            pad->button[i] = event.state == SDL_PRESSED;
        }
    }
    ApplyInputs();
}

void PadMove(const SDL_ControllerAxisEvent& event) {
    Pad* const pad = FindPad(event.which);
    if (!pad) {
        return;
    }
    const double value = std::clamp(event.value / 32767.0, -1.0, 1.0);
    switch (event.axis) {
    case SDL_CONTROLLER_AXIS_LEFTX:
        pad->axis[AxisLX] = value;
        break;
    case SDL_CONTROLLER_AXIS_LEFTY:
        pad->axis[AxisLY] = -value;
        break;
    case SDL_CONTROLLER_AXIS_RIGHTX:
        pad->axis[AxisRX] = value;
        break;
    case SDL_CONTROLLER_AXIS_RIGHTY:
        pad->axis[AxisRY] = -value;
        break;
    case SDL_CONTROLLER_AXIS_TRIGGERLEFT:
        pad->axis[AxisLT] = std::max(0.0, value);
        break;
    case SDL_CONTROLLER_AXIS_TRIGGERRIGHT:
        pad->axis[AxisRT] = std::max(0.0, value);
        break;
    default:
        return;
    }
    ApplyInputs();
}

void PadSensor(const SDL_ControllerSensorEvent& event) {
    if (s_in.pads.empty() || s_in.pads.front().id != event.which) {
        return;
    }
    constexpr float DEGREES = 57.29578f;
    if (event.sensor == SDL_SENSOR_ACCEL) {
        s_out.motion[0] = event.data[0] / SDL_STANDARD_GRAVITY;
        s_out.motion[1] = -event.data[1] / SDL_STANDARD_GRAVITY;
        s_out.motion[2] = event.data[2] / SDL_STANDARD_GRAVITY;
    } else if (event.sensor == SDL_SENSOR_GYRO) {
        s_out.motion[3] = -event.data[0] * DEGREES;
        s_out.motion[4] = event.data[1] * DEGREES;
        s_out.motion[5] = -event.data[2] * DEGREES;
    }
}

void HandleEvent(const SDL_Event& event) {
    switch (event.type) {
#ifndef _WIN32
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        const SDL_Keycode code = event.key.keysym.sym;
        const bool down = event.type == SDL_KEYDOWN;
        if (event.key.repeat) {
            return;
        }
        if (code == SDLK_ESCAPE || (code >= SDLK_F1 && code <= SDLK_F12)) {
            if (down && code == SDLK_ESCAPE) {
                SendEscape();
            } else if (down) {
                SendKey(static_cast<int>(code - SDLK_F1) + 1);
            }
            return;
        }
        SetKey(static_cast<unsigned long long>(code), down);
        return;
    }
    case SDL_MOUSEBUTTONDOWN:
        MouseDown(event.button.button == SDL_BUTTON_LEFT, event.button.x, event.button.y);
        return;
    case SDL_MOUSEBUTTONUP:
        MouseUp();
        return;
    case SDL_MOUSEMOTION:
        MouseMove(event.motion.x, event.motion.y);
        return;
#endif
    case SDL_CONTROLLERDEVICEADDED:
        OpenPad(event.cdevice.which);
        return;
    case SDL_CONTROLLERDEVICEREMOVED:
        ClosePad(event.cdevice.which);
        return;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
        PadButton(event.cbutton);
        return;
    case SDL_CONTROLLERAXISMOTION:
        PadMove(event.caxis);
        return;
    case SDL_CONTROLLERSENSORUPDATE:
        PadSensor(event.csensor);
        return;
    case SDL_QUIT:
        if (!s_state.stopping) {
            SendKey(10); // quem decide é o app
        }
        return;
    case SDL_WINDOWEVENT:
        if (event.window.event == SDL_WINDOWEVENT_CLOSE && !s_state.stopping) {
            SendKey(10);
        } else if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            ReleaseKeys();
        } else if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && !s_state.parent) {
            s_game_window->Resize(event.window.data1, event.window.data2);
        }
        return;
    default:
        return;
    }
}

// o que o modo integrado usa. A configuração do Azahar comum não é lida nem gravada
void Configure() {
    auto& v = Settings::values;
    v.graphics_api = s_state.vulkan ? Settings::GraphicsAPI::Vulkan : Settings::GraphicsAPI::OpenGL;
    v.layout_option = Settings::LayoutOption::LargeScreen;
    v.large_screen_proportion = 2.5f;
    v.use_vsync = true;
    v.input_type = AudioCore::InputType::Null; // o microfone do PC nunca é aberto
    v.audio_muted = false;
    v.battery_state_source = Settings::BatteryLevelSource::Fixed; // a do PC é lida pela parte do Azahar que não usamos
    v.battery_level = 4;
    v.battery_charging = true;
    for (const auto& module : Service::service_module_map) {
        v.lle_modules[module.name] = false; // as partes do sistema são as do emulador
    }
    for (std::size_t i = 0; i < v.camera_name.size(); i++) {
        v.camera_name[i] = "blank";
    }
    RegisterInputs();
}

} // namespace

int Main(const std::vector<std::string>& args) {
    const std::pair<std::string_view, std::string*> TEXTS[] = {
        {"--ar-ipc", &s_state.address}, {"--ar-controles", &s_state.controls_file}, {"--ar-dados", &s_state.data}, {"--ar-sdmc", &s_state.sdmc},
        {"--ar-nand", &s_state.nand}, {"--ar-estados", &s_state.states}, {"--ar-capturas", &s_state.shots}};
    const std::pair<std::string_view, int*> NUMBERS[] = {{"--ar-desenho", &s_state.vulkan}, {"--ar-idioma", &s_state.language}};
    for (std::size_t i = 0; i < args.size(); i++) {
        bool ours = false;
        for (const auto& [name, value] : TEXTS) {
            if (!ours && args[i] == name && i + 1 < args.size()) {
                *value = args[++i];
                ours = true;
            }
        }
        for (const auto& [name, value] : NUMBERS) {
            if (!ours && args[i] == name && i + 1 < args.size()) {
                *value = ParseInt(args[++i], 0, 11).value_or(*value);
                ours = true;
            }
        }
        if (!ours && args[i] == "--ar-parent" && i + 1 < args.size()) {
            char* end = nullptr;
            const unsigned long long handle = std::strtoull(args[++i].c_str(), &end, 10);
            s_state.parent = end && !*end ? handle : 0;
            ours = true;
        }
        if (!ours) {
            s_state.rom = args[i];
        }
    }
    if (s_state.address.empty() || s_state.data.empty() || s_state.states.empty() || s_state.rom.empty() || !Connect()) {
        std::fprintf(stderr, "AdvanceRetro: este programa abre pelo AdvanceRetro\n");
        return 2;
    }
    Send("{\"ev\":\"state\",\"state\":\"starting\",\"game\":\"\"}");
    Send("{\"ev\":\"progress\",\"text\":\"opening\",\"done\":0,\"total\":0}");

    Common::DetachedTasks tasks;
    FileUtil::SetUserPath(WithSlash(s_state.data));
    for (const auto& [kind, path] : {std::pair{FileUtil::UserPath::SDMCDir, s_state.sdmc}, std::pair{FileUtil::UserPath::NANDDir, s_state.nand},
                                     std::pair{FileUtil::UserPath::StatesDir, s_state.states}}) {
        if (!path.empty()) {
            FileUtil::CreateFullPath(WithSlash(path));
            FileUtil::UpdateUserPath(kind, path);
        }
    }
    // os programas da placa preparados e o diário são só desta versão: os do Azahar comum não se misturam
    for (const auto& [kind, name] : {std::pair{FileUtil::UserPath::ShaderDir, "shaders"}, std::pair{FileUtil::UserPath::LogDir, "log"}}) {
        const std::string path = WithSlash(s_state.data) + "advanceretro/" + name + "/";
        if (FileUtil::CreateFullPath(path)) {
            FileUtil::UpdateUserPath(kind, path);
        }
    }
    Common::Log::Initialize();
#ifndef _WIN32
    Common::Log::SetColorConsoleBackendEnabled(true); // nos testes
#endif
    Common::Log::Start();

    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4, "1");
    SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"); // dentro de outra janela, o SDL não percebe o foco
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE, "1"); // liga os sensores dos controles PlayStation sem fio
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "AdvanceRetro: %s\n", SDL_GetError());
        Notice("O Windows não deixou abrir a janela do jogo.");
        Quit(1);
    }
    std::thread(ReaderThread).detach();

    if (const auto dot = s_state.rom.rfind('.'); dot != std::string::npos && Common::ToLower(s_state.rom.substr(dot)) == ".cia") {
        s_state.rom = OpenCia(s_state.rom);
    }
    // o código do jogo, antes de abrir: as texturas trocadas por ele e o nome dos estados salvos dependem disso
    u64 program = 0;
    if (const auto loader = Loader::GetLoader(s_state.rom)) {
        loader->ReadProgramId(program);
    }
    char code[17];
    std::snprintf(code, sizeof(code), "%016llX", static_cast<unsigned long long>(program));
    s_state.code = code;
    Configure();
    Settings::values.custom_textures = FileUtil::Exists(FileUtil::GetUserPath(FileUtil::UserPath::LoadDir) + "textures/" + code);
    BuildControls();

    s_game_window = new GameWindow(s_state.vulkan != 0);
    if (!s_game_window->Open()) {
        std::fprintf(stderr, "AdvanceRetro: %s\n", SDL_GetError());
        Notice("A placa de vídeo não conseguiu abrir o jogo. Atualize o programa da placa de vídeo e tente de novo.");
        Quit(1);
    }
    if (!FindNative() || (s_state.parent && !EmbedWindow())) {
        std::fprintf(stderr, "AdvanceRetro: a janela do app nao aceitou a do jogo; ele abre numa janela propria\n");
        s_state.parent = 0;
    }
    if (!s_state.parent) {
        SDL_ShowWindow(s_state.window);
    }

    auto& system = System();
    system.ApplySettings();
    Frontend::RegisterDefaultApplets(system);
    s_keyboard = std::make_shared<Keyboard>();
    system.RegisterSoftwareKeyboard(s_keyboard);
    system.before_shutdown = HoldPresent;
    system.RegisterOnInitCallback([](bool starting) {
        if (!starting) {
            ReleasePresent();
        }
    });
    Network::Init();

    std::thread game(GameThread);
    std::thread picture;
    bool ended = false;
    while (!ended) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, 100)) {
            do {
                HandleEvent(event);
            } while (SDL_PollEvent(&event));
        }
        ApplyInputs(); // a pausa pode ter mudado
        DrainCommands();
        if (s_state.running && !s_state.running_sent && !s_state.stopping) {
            s_state.running_sent = true;
            picture = std::thread([&system] { s_game_window->PresentLoop(system); });
            Send("{\"ev\":\"progress\",\"text\":\"\",\"done\":0,\"total\":0}");
            SendState("running");
            ShowIfReady();
        }
        if (s_state.running_sent && !s_state.stopping) {
            SendTouchArea();
        }
        const auto now = Clock::now();
        if (s_state.running_sent && now - s_state.perf_at >= std::chrono::seconds(1)) {
            s_state.perf_at = now;
            if (!Paused()) {
                Post(ReportPerf);
            }
        }
        ended = s_state.stopping;
    }
    s_state.present = false;
    if (picture.joinable()) {
        picture.join();
    }
    s_state.quit = true;
    s_state.job_cv.notify_all();
    game.join();
    // o cartão SD e os saves são fechados aqui, nesta thread, com o contexto do jogo
    s_game_window->MakeCurrent();
    system.before_shutdown = {};
    system.RegisterOnInitCallback({});
    system.Shutdown();
    Network::Shutdown();
    tasks.WaitForAllTasks();
    Quit(0);
}

} // namespace AdvanceRetro

int main(int argc, char** argv) {
    std::vector<std::string> args;
#ifdef _WIN32
    // o Windows entrega as opções na página de código dele (ç e é viram outra coisa); aqui tudo é UTF-8
    int count = 0;
    if (wchar_t** const wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; i++) {
            const int size = std::max(WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr), 1);
            std::string text(static_cast<std::size_t>(size), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), size, nullptr, nullptr);
            text.pop_back(); // o zero do fim
            args.push_back(std::move(text));
        }
        LocalFree(wide);
    }
    (void)argc;
    (void)argv;
#else
    args.assign(argv + 1, argv + argc);
#endif
    return AdvanceRetro::Main(args);
}
