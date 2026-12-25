// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do Xbox (veja advanceretro.h). Escrito com ajuda de IA (AI-assisted).

#include "xui/common.hh"
#include "xui/gl-helpers.hh"
#include "xui/xemu-hud.h"
#include "xemu-input.h"
#include "xemu-snapshots.h"
#include "xemu-version.h"
#include "advanceretro.h"


#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <X11/Xlib.h>
#undef None
#undef Bool
#undef Status
#undef Success
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace AdvanceRetro
{
	void Finish();
}

namespace
{
	constexpr size_t MAX_LINE = 4096;
	constexpr int PROTOCOL_VERSION = 1; // do canal do Xbox (o "emu" do hello diz de quem é)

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

	struct State_
	{
		std::string address;
		std::string controls_file;
		std::string mcpx, bios, hdd, data; // os dois arquivos do console da pessoa, o disco rígido deste jogo e a nossa pasta
		std::string code; // o código do jogo, dito pelo app
		int wide = 0; // o console diz ao jogo que a TV é 16:9
		int intro = 0; // 1: a abertura inteira do console
		int language = 9; // 9: português
		unsigned long long parent = 0;
		bool requested = false;

		Transport transport;
		std::atomic_bool connected{false};
		std::atomic_bool finished{false}; // já mandou o "bye"
		std::atomic_bool ticking{false}; // o laço principal já está rodando
		std::atomic_bool channel_lost{false};
		std::atomic_bool stopping{false};
		std::atomic_uint vblanks{0};

		// comandos lidos do canal, esperando a thread principal
		std::mutex queue_mutex;
		std::deque<std::string> queue;

		// erro do xemu antes de o jogo começar (vem de outra thread)
		std::mutex error_mutex;
		std::string error;

		// só a thread principal mexe daqui para baixo
		SDL_Window* window = nullptr;
		int bx = 0, by = 0, bw = 1, bh = 1; // lugar da janela: pixels físicos, relativos à área do app
		bool have_bounds = false;
		bool shown = false;
		bool hidden = false;
		bool hide_cursor = false;
		bool paused = false;
		bool running_sent = false;
		int players = 1; // controles ligados no console
		GLuint texture = 0; // a imagem do jogo, neste quadro
		bool flip = false;
		Clock::time_point last_click{};

		Clock::time_point perf_at{};
		unsigned perf_vblanks = 0;
		unsigned perf_frames = 0;
	};

	// nunca é destruído: as threads daqui podem estar no meio de alguma coisa quando o programa termina
	State_& s_state = *new State_;

	fs::path Path(const std::string& utf8) { return fs::u8path(utf8); }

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

	void Send(const std::string& json)
	{
		if (!s_state.connected.load(std::memory_order_acquire) || json.size() + 1 > MAX_LINE)
			return;
		std::string line = json;
		line.push_back('\n');
		if (!s_state.transport.Write(line))
			s_state.connected.store(false, std::memory_order_release);
	}

	void SendAck(std::string_view cmd) { Send("{\"ev\":\"ack\",\"cmd\":" + JsonString(cmd) + "}"); }

	void SendError(std::string_view cmd, std::string_view message)
	{
		// o comando volta sem caracteres estranhos e curto (o app mostra só um resumo)
		std::string safe;
		for (const char c : cmd.substr(0, 32))
			safe.push_back((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ? c : '?');
		Send("{\"ev\":\"error\",\"cmd\":" + JsonString(safe) + ",\"message\":" + JsonString(message.substr(0, 200)) + "}");
	}

	void SendState(const char* state)
	{
		Send(std::string("{\"ev\":\"state\",\"state\":\"") + state + "\",\"game\":" + JsonString(s_state.code) + "}");
	}

	// "bye" e fim do canal, uma vez só
	void Finish()
	{
		if (s_state.finished.exchange(true))
			return;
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

	// ---------------------------------------------------------------------------------------------------------------
	// Controles. O teclado chega pela janela do jogo; os controles de verdade, pelo SDL (Xbox, PlayStation, Switch Pro...); e quem
	// joga de longe, pelo canal. Tudo passa pela lista de ligações do app e vira os botões do Xbox. A configuração de controles do
	// xemu não é usada nem mudada. O console lê os botões quando quer (ControllerState).
	// ---------------------------------------------------------------------------------------------------------------
	constexpr size_t PLAYERS = 4;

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

	struct Pad
	{
		SDL_Gamepad* handle = nullptr;
		SDL_JoystickID id = 0;
		std::array<bool, PAD_BUTTONS> button{};
		std::array<double, PAD_AXES> axis{}; // nos verticais, + é para cima
		uint16_t rumble_l = 0, rumble_r = 0;
		Clock::time_point rumble_at{};
	};
	struct Remote
	{
		bool on = false;
		int mask = 0;
		std::array<int, 4> axis{128, 128, 128, 128}; // 0..255, com o 0 em cima e à esquerda
	};
	struct Inputs
	{
		std::array<bool, KEY_COUNT> keys{};
		std::array<Pad, PLAYERS> pads;
		std::array<Remote, PLAYERS> remotes;
	};
	Inputs& s_in = *new Inputs;

	enum class Kind { Key, PadButton, PadSide, RemoteButton, RemoteSide };
	struct Source
	{
		Kind kind;
		size_t index;
	};
	struct Target
	{
		std::string_view name;
		int button; // 0: um lado da alavanca ou um gatilho
	};
	enum Analog : size_t { LeftUp, LeftDown, LeftLeft, LeftRight, RightUp, RightDown, RightLeft, RightRight, TriggerL, TriggerR, ANALOGS };
	constexpr Target TARGETS[] = {
		{"LS/Up", 0}, {"LS/Down", 0}, {"LS/Left", 0}, {"LS/Right", 0}, {"RS/Up", 0}, {"RS/Down", 0}, {"RS/Left", 0}, {"RS/Right", 0},
		{"L", 0}, {"R", 0}, // na ordem de "Analog"
		{"A", CONTROLLER_BUTTON_A}, {"B", CONTROLLER_BUTTON_B}, {"X", CONTROLLER_BUTTON_X}, {"Y", CONTROLLER_BUTTON_Y},
		{"White", CONTROLLER_BUTTON_WHITE}, {"Black", CONTROLLER_BUTTON_BLACK}, {"Back", CONTROLLER_BUTTON_BACK},
		{"Start", CONTROLLER_BUTTON_START}, {"L3", CONTROLLER_BUTTON_LSTICK}, {"R3", CONTROLLER_BUTTON_RSTICK},
		{"Up", CONTROLLER_BUTTON_DPAD_UP}, {"Down", CONTROLLER_BUTTON_DPAD_DOWN}, {"Left", CONTROLLER_BUTTON_DPAD_LEFT},
		{"Right", CONTROLLER_BUTTON_DPAD_RIGHT},
	};
	constexpr size_t TARGET_COUNT = std::size(TARGETS);
	using Bindings = std::array<std::vector<Source>, TARGET_COUNT>;
	std::array<Bindings, PLAYERS>& s_bindings = *new std::array<Bindings, PLAYERS>;
	int s_min_players = 1;
	// os controles que o console vê: não são do teclado nem do SDL do xemu, então ele não mexe neles
	std::array<ControllerState, PLAYERS>& s_ports = *new std::array<ControllerState, PLAYERS>{};
	bool s_ports_ready = false;

	double SideValue(double axis, size_t side) { return std::max(0.0, side % 2 ? axis : -axis); }

	double Read(const Source& source, size_t player)
	{
		const Pad& pad = s_in.pads[player];
		const Remote& remote = s_in.remotes[player];
		switch (source.kind)
		{
			case Kind::Key:
				return s_in.keys[source.index] ? 1.0 : 0.0;
			case Kind::PadButton:
				return pad.button[source.index] ? 1.0 : 0.0;
			case Kind::PadSide:
				return source.index >= 8 ? pad.axis[AxisLT + source.index - 8] : SideValue(pad.axis[source.index / 2], source.index);
			case Kind::RemoteButton:
				return (remote.mask >> source.index) & 1 ? 1.0 : 0.0;
			case Kind::RemoteSide:
			{
				const double axis = (remote.axis[source.index / 2] - 128) / 127.0;
				return SideValue((source.index / 2) % 2 ? -axis : axis, source.index);
			}
		}
		return 0.0;
	}

	// junta tudo e entrega ao Xbox
	void ApplyInputs()
	{
		const bool playing = !s_state.paused && !s_state.stopping;
		for (size_t player = 0; player < PLAYERS; player++)
		{
			std::array<double, TARGET_COUNT> value{};
			for (size_t i = 0; playing && i < TARGET_COUNT; i++)
			{
				for (const Source& source : s_bindings[player][i])
					value[i] = std::max(value[i], Read(source, player));
			}
			int buttons = 0;
			for (size_t i = ANALOGS; i < TARGET_COUNT; i++)
				buttons |= value[i] > 0.4 ? TARGETS[i].button : 0;
			ControllerState& port = s_ports[player];
			port.buttons = static_cast<uint16_t>(buttons);
			port.axis[CONTROLLER_AXIS_LTRIG] = static_cast<int16_t>(std::lround(std::min(1.0, value[TriggerL]) * 32767.0));
			port.axis[CONTROLLER_AXIS_RTRIG] = static_cast<int16_t>(std::lround(std::min(1.0, value[TriggerR]) * 32767.0));
			// folga no meio (controle gasto não anda sozinho) e o curso todo até a borda
			const auto stick = [&](size_t up, int axis_x, int axis_y) {
				constexpr double DEADZONE = 0.10;
				const double x = value[up + 3] - value[up + 2], y = value[up] - value[up + 1], size = std::sqrt(x * x + y * y);
				const double scale = size <= DEADZONE ? 0.0 : std::min(1.0, (size - DEADZONE) / (0.97 - DEADZONE)) / size;
				port.axis[axis_x] = static_cast<int16_t>(std::lround(std::clamp(x * scale, -1.0, 1.0) * 32767.0));
				port.axis[axis_y] = static_cast<int16_t>(std::lround(std::clamp(y * scale, -1.0, 1.0) * 32767.0));
			};
			stick(LeftUp, CONTROLLER_AXIS_LSTICK_X, CONTROLLER_AXIS_LSTICK_Y);
			stick(RightUp, CONTROLLER_AXIS_RSTICK_X, CONTROLLER_AXIS_RSTICK_Y);
		}
	}

	template <size_t N>
	std::optional<size_t> Find(const char* const (&names)[N], std::string_view name)
	{
		for (size_t i = 0; i < N; i++)
		{
			if (name == names[i])
				return i;
		}
		return std::nullopt;
	}

	std::optional<Source> ParseSource(std::string_view token)
	{
		const size_t colon = token.find(':');
		if (colon == std::string_view::npos)
			return std::nullopt;
		const std::string_view kind = token.substr(0, colon), name = token.substr(colon + 1);
		if (kind == "key")
		{
			if (const auto key = Find(KEYS, name))
				return Source{Kind::Key, *key};
		}
		else if (kind == "pad")
		{
			if (const auto button = Find(PAD_NAMES, name))
				return Source{Kind::PadButton, *button};
			if (const auto side = Find(SIDE_NAMES, name))
				return Source{Kind::PadSide, *side};
		}
		else if (kind == "longe")
		{
			if (const auto button = ParseInt(name, 0, 15))
				return Source{Kind::RemoteButton, static_cast<size_t>(*button)};
			if (const auto side = Find(SIDE_NAMES, name); side && *side < 8)
				return Source{Kind::RemoteSide, *side};
		}
		return std::nullopt;
	}

	// quantos controles o jogo vê: o que o app pediu, os ligados no PC e quem joga de longe
	void CountPlayers()
	{
		int players = s_min_players;
		for (size_t i = 0; i < PLAYERS; i++)
		{
			if (s_in.pads[i].handle || s_in.remotes[i].on)
				players = std::max(players, static_cast<int>(i) + 1);
		}
		s_state.players = players;
	}

	int Plugged()
	{
		int n = 0;
		while (n < static_cast<int>(PLAYERS) && xemu_input_get_bound(n))
			n++;
		return n;
	}

	// deixa ligados no console os controles 1 a `players`. Pede a trava do console (a thread principal já está com ela)
	void PlugPorts(int players)
	{
		if (!s_ports_ready)
			return;
		for (int i = 0; i < static_cast<int>(PLAYERS); i++)
		{
			const bool on = xemu_input_get_bound(i) != nullptr;
			if (on != (i < players))
				xemu_input_bind(i, i < players ? &s_ports[static_cast<size_t>(i)] : nullptr, 0);
		}
	}

	// um controle que sai não é desligado do console: muitos jogos param e reclamam
	void UpdatePorts() { CountPlayers(); }

	// lê o arquivo de controles do app
	bool BuildControls()
	{
		if (s_state.controls_file.empty())
			return true;
		std::string text;
		FILE* const file = qemu_fopen(s_state.controls_file.c_str(), "rb");
		if (!file)
			return false;
		char chunk[4096];
		for (size_t got; text.size() < 200000 && (got = std::fread(chunk, 1, sizeof(chunk), file)) > 0;)
			text.append(chunk, got);
		std::fclose(file);
		std::array<Bindings, PLAYERS> bindings;
		int players = 1;
		const std::string_view all = text;
		size_t start = 0;
		for (int count = 0; count < 500 && start < all.size(); count++)
		{
			size_t end = all.find('\n', start);
			if (end == std::string_view::npos)
				end = all.size();
			std::string_view line = all.substr(start, end - start);
			start = end + 1;
			if (!line.empty() && line.back() == '\r')
				line.remove_suffix(1);
			std::vector<std::string_view> part;
			for (size_t from = 0; line.size() <= 400 && from <= line.size();)
			{
				const size_t tab = std::min(line.find('\t', from), line.size());
				part.push_back(line.substr(from, tab - from));
				from = tab + 1;
			}
			if (part.size() == 2 && part[0] == "portas")
				players = ParseInt(part[1], 1, static_cast<int>(PLAYERS)).value_or(1);
			const auto player = part.size() >= 4 && part[0] == "xbox" ? ParseInt(part[1], 1, static_cast<int>(PLAYERS)) : std::nullopt;
			if (!player)
				continue;
			for (size_t i = 0; i < TARGET_COUNT; i++)
			{
				for (size_t p = 3; TARGETS[i].name == part[2] && p < part.size(); p++)
				{
					if (const auto source = ParseSource(part[p]))
						bindings[static_cast<size_t>(*player) - 1][i].push_back(*source);
				}
			}
		}
		s_bindings = std::move(bindings);
		s_min_players = players;
		ApplyInputs();
		return true;
	}

	void ReleaseKeys()
	{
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

	void SetKey(unsigned long long code, bool down)
	{
		const char* const name = KeyName(code);
		for (size_t i = 0; name && i < KEY_COUNT; i++)
		{
			if (std::strcmp(KEYS[i], name) == 0)
				s_in.keys[i] = down;
		}
		ApplyInputs();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Janela do jogo dentro da do app
	// ---------------------------------------------------------------------------------------------------------------
	void SendKey(int number) { Send("{\"ev\":\"key\",\"key\":\"F" + std::to_string(number) + "\"}"); }
	void SendEscape() { Send("{\"ev\":\"escape\"}"); }
	void Click(bool left);

#ifdef _WIN32
	HWND s_hwnd = nullptr;
	WNDPROC s_sdl_proc = nullptr;
	HWND NativeWindow() { return s_hwnd; }

	bool s_painting = false;

	// a janela é do SDL, mas quem atende o teclado e o mouse somos nós: dentro de outra janela, o SDL não percebe o foco
	LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
	{
		switch (message)
		{
			case WM_KEYDOWN:
			case WM_SYSKEYDOWN:
			case WM_KEYUP:
			case WM_SYSKEYUP:
			{
				const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN, repeat = down && (lparam & (1 << 30));
				// Esc (menu do app) e F1 a F12 (sair, tela cheia...) vão para o app; as outras teclas são do jogo
				if (wparam == VK_ESCAPE || (wparam >= VK_F1 && wparam <= VK_F12))
				{
					if (down && !repeat)
					{
						if (wparam == VK_ESCAPE)
							SendEscape();
						else if (wparam == VK_F4 && message == WM_SYSKEYDOWN)
							SendKey(10); // Alt+F4 no jogo: quem decide é o app
						else
							SendKey(static_cast<int>(wparam - VK_F1) + 1);
					}
					return 0;
				}
				if (!repeat)
					SetKey(wparam, down);
				return 0;
			}
			case WM_CHAR:
			case WM_SYSCHAR: // sem isto o Windows apita a cada Alt+tecla
			case WM_INPUT:
			case WM_DROPFILES:
			case WM_TOUCH:
			case WM_MOUSEWHEEL:
			case WM_MOUSEMOVE:
			case WM_LBUTTONUP:
			case WM_RBUTTONUP:
			case WM_MBUTTONUP:
				return 0;
			case WM_KILLFOCUS:
				ReleaseKeys();
				break;
			case WM_LBUTTONDOWN:
			case WM_RBUTTONDOWN:
			case WM_MBUTTONDOWN:
				Click(message == WM_LBUTTONDOWN);
				return 0;
			case WM_SETCURSOR:
				if (LOWORD(lparam) != HTCLIENT)
					break;
				SetCursor(s_state.hide_cursor ? nullptr : LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
				return TRUE;
			// dentro de outra janela, só o ValidateRect do SDL não basta: o Windows pede para redesenhar sem parar
			case WM_PAINT:
			{
				PAINTSTRUCT paint;
				s_painting = true; // sem apagar o fundo: a imagem é a que a placa de vídeo desenhou
				BeginPaint(hwnd, &paint);
				EndPaint(hwnd, &paint);
				s_painting = false;
				return 0;
			}
			case WM_ERASEBKGND:
			{
				if (s_painting)
					return 1;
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

	bool FindNative()
	{
		s_hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(s_state.window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
		if (!s_hwnd)
			return false;
		s_sdl_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(s_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WindowProc)));
		return true;
	}

	bool EmbedWindow()
	{
		const HWND hwnd = NativeWindow(), parent = reinterpret_cast<HWND>(static_cast<uintptr_t>(s_state.parent));
		if (!hwnd || !IsWindow(parent))
			return false;
		LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
		style &= ~static_cast<LONG_PTR>(WS_POPUP | WS_OVERLAPPEDWINDOW);
		SetWindowLongPtrW(hwnd, GWL_STYLE, style | WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
		if (!SetParent(hwnd, parent))
			return false;
		// a janela do app (Chromium) não guarda uma imagem própria no Windows, e o que a placa desenha numa janela dentro dela pode não
		// aparecer. "Em camadas", a do jogo passa a ter a imagem dela (pede o Windows 8 no manifesto do programa)
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
		if (!SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA))
			std::fprintf(stderr, "AdvanceRetro: a janela do jogo ficou sem imagem própria (erro %d)\n", static_cast<int>(GetLastError()));
		SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
		return true;
	}

	// HWND_TOP: ao mudar de tamanho, o Chromium do app põe a janela invisível dele por cima da nossa, e os cliques iriam para o app
	void PlaceWindow()
	{
		SetWindowPos(NativeWindow(), HWND_TOP, s_state.bx, s_state.by, s_state.bw, s_state.bh, SWP_NOOWNERZORDER | SWP_NOACTIVATE);
	}

	void ShowNative(bool show)
	{
		ShowWindow(NativeWindow(), show ? SW_SHOWNA : SW_HIDE);
		if (show)
			SetFocus(NativeWindow());
	}

	void FocusNative()
	{
		if (GetFocus() != NativeWindow())
			SetFocus(NativeWindow());
	}

	void ApplyCursor()
	{
		POINT p;
		if (NativeWindow() && GetCursorPos(&p) && WindowFromPoint(p) == NativeWindow())
			SetCursor(s_state.hide_cursor ? nullptr : LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
	}
#else
	// o X11 só é usado nos testes. A ligação com ele é nossa
	Display* s_display = nullptr;
	Window s_xwindow = 0;

	bool FindNative()
	{
		if (!s_display)
			s_display = XOpenDisplay(nullptr);
		s_xwindow = static_cast<Window>(SDL_GetNumberProperty(SDL_GetWindowProperties(s_state.window), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
		return s_display != nullptr && s_xwindow != 0;
	}

	bool EmbedWindow()
	{
		XUnmapWindow(s_display, s_xwindow);
		XSetWindowAttributes a{};
		a.override_redirect = 1;
		XChangeWindowAttributes(s_display, s_xwindow, CWOverrideRedirect, &a);
		XReparentWindow(s_display, s_xwindow, static_cast<Window>(s_state.parent), 0, 0);
		XSync(s_display, 0);
		return true;
	}

	void PlaceWindow()
	{
		XMoveResizeWindow(s_display, s_xwindow, s_state.bx, s_state.by, static_cast<unsigned>(s_state.bw), static_cast<unsigned>(s_state.bh));
		XSync(s_display, 0);
	}

	void ShowNative(bool show)
	{
		if (show)
		{
			XMapRaised(s_display, s_xwindow);
			XSync(s_display, 0);
			XSetInputFocus(s_display, s_xwindow, RevertToParent, CurrentTime);
		}
		else
		{
			XUnmapWindow(s_display, s_xwindow);
		}
		XSync(s_display, 0);
	}

	void FocusNative() {}
	void ApplyCursor() {}
#endif

	// a janela aparece quando o jogo já tem imagem, o app já disse o lugar dela e o menu do app não está aberto
	void ShowIfReady()
	{
		if (!s_state.window || !s_state.parent || !s_state.running_sent || !s_state.have_bounds || s_state.hidden)
			return;
		PlaceWindow();
		if (!s_state.shown)
		{
			s_state.shown = true;
			ShowNative(true);
		}
	}

	// clicar no jogo devolve o teclado a ele; dois cliques valem a tela cheia do app
	void Click(bool left)
	{
		FocusNative();
		if (!left)
			return;
		const auto now = Clock::now();
		if (now - s_state.last_click < std::chrono::milliseconds(450))
		{
			SendKey(11);
			s_state.last_click = {};
			return;
		}
		s_state.last_click = now;
	}

	void Notice(std::string_view message)
	{
		Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString(Shorten(std::string(message), 180)) + "}");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Pausa, saída e estados salvos. Tudo na thread principal, com a trava do console
	// ---------------------------------------------------------------------------------------------------------------
	void StopGame()
	{
		if (s_state.stopping.exchange(true))
			return;
		SendState("stopping");
		ApplyInputs();
		// se a saída travar, não deixa um programa invisível aberto atrás do app
		std::thread([] {
			std::this_thread::sleep_for(std::chrono::seconds(12));
			AdvanceRetro::Finish();
			std::_Exit(0);
		}).detach();
		ar_console_off(); // o disco rígido é fechado direito
	}

	void Pause()
	{
		if (!std::exchange(s_state.paused, true))
			ApplyInputs(); // solta tudo
		if (runstate_is_running())
			vm_stop(RUN_STATE_PAUSED);
		if (s_state.running_sent)
			SendState("paused");
	}

	void Resume()
	{
		if (std::exchange(s_state.paused, false))
			ApplyInputs();
		if (!runstate_is_running())
			vm_start();
		if (s_state.running_sent)
			SendState("running");
	}

	// ao lado do disco rígido do jogo: uma miniatura por estado, para o app mostrar sem abrir o disco. "3.png" é a do espaço 3, e o
	// "3.portas" guarda quantos controles estavam ligados: o console só aceita o estado com os mesmos
	fs::path StatesDir() { return Path(s_state.hdd + ".estados"); }
	fs::path StatesFile() { return StatesDir() / "estados.qcow2"; }
	std::string StateName(int slot) { return "advanceretro-" + std::to_string(slot); }

	bool WriteFile(const fs::path& path, const void* data, size_t size)
	{
#ifdef _WIN32
		FILE* const file = _wfopen(path.c_str(), L"wb");
#else
		FILE* const file = std::fopen(path.c_str(), "wb");
#endif
		if (!file)
			return false;
		const bool ok = std::fwrite(data, 1, size, file) == size;
		return std::fclose(file) == 0 && ok;
	}

	// a memória do console de cada estado (uns 64 MB) fica num arquivo só dela, e não no disco rígido do jogo: assim o disco continua
	// pequeno, e o app consegue guardar cópias dele. É um disco vazio, no formato do QEMU (qcow2)
	bool PrepareStates()
	{
		std::error_code ec;
		if (fs::file_size(StatesFile(), ec) >= 0x40000 && !ec)
			return true;
		std::vector<uint8_t> f(0x40000);
		const auto put = [&](size_t at, uint64_t v, int bytes) { for (int i = 0; i < bytes; i++) f[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * (bytes - 1 - i))); };
		put(0, 0x514649FB, 4); // "QFI" 0xFB
		put(4, 3, 4); // versão
		put(20, 16, 4); // blocos de 64 KB
		put(24, 1024 * 1024, 8); // tamanho do disco
		put(36, 1, 4); // tabela de blocos: uma linha
		put(40, 0x30000, 8);
		put(48, 0x10000, 8); // tabela de uso
		put(56, 1, 4);
		put(96, 4, 4); // contagens de 16 bits
		put(100, 104, 4); // tamanho do cabeçalho
		put(0x10000, 0x20000, 8);
		for (size_t i = 0; i < 4; i++)
			put(0x20000 + i * 2, 1, 2); // os quatro primeiros blocos já estão em uso
		fs::create_directories(StatesDir(), ec);
		return WriteFile(StatesFile(), f.data(), f.size());
	}

	// quais espaços têm estado neste disco rígido
	bool StateInDisk(int slot) { return ar_console_states("advanceretro-") >> slot & 1; }

	// a lista do app nunca mostra um estado que o disco não tem
	void CleanStates()
	{
		std::error_code ec;
		if (!fs::exists(StatesDir(), ec))
			return;
		const unsigned has = ar_console_states("advanceretro-");
		for (int slot = 1; slot <= 10; slot++)
		{
			if (has >> slot & 1)
				continue;
			fs::remove(StatesDir() / (std::to_string(slot) + ".png"), ec);
			fs::remove(StatesDir() / (std::to_string(slot) + ".portas"), ec);
		}
	}

	bool Failed(Error* err, std::string_view cmd, std::string_view message)
	{
		if (!err)
			return false;
		std::fprintf(stderr, "AdvanceRetro: %s\n", error_get_pretty(err));
		error_free(err);
		SendError(cmd, message);
		return true;
	}

	void SaveSlot(int slot)
	{
		std::vector<uint8_t> png;
		if (s_state.texture)
			RenderFramebufferToPng(s_state.texture, s_state.flip, png, 640, 480);
		Error* err = nullptr;
		ar_console_save(StateName(slot).c_str(), &err);
		if (Failed(err, "savestate", "não foi possível salvar o estado"))
			return;
		std::error_code ec;
		fs::create_directories(StatesDir(), ec);
		const std::string players(1, static_cast<char>('0' + Plugged())), name = std::to_string(slot);
		if (!WriteFile(StatesDir() / (name + ".portas"), players.data(), 1) || !WriteFile(StatesDir() / (name + ".png"), png.data(), png.size()))
			SendError("savestate", "o disco está cheio: o estado foi salvo sem a miniatura");
		Send("{\"ev\":\"saved\",\"slot\":" + name + "}");
	}

	void LoadSlot(int slot)
	{
		int players = Plugged();
#ifdef _WIN32
		FILE* const file = _wfopen((StatesDir() / (std::to_string(slot) + ".portas")).c_str(), L"rb");
#else
		FILE* const file = std::fopen((StatesDir() / (std::to_string(slot) + ".portas")).c_str(), "rb");
#endif
		if (file)
		{
			const int c = std::fgetc(file);
			if (c >= '1' && c <= '4')
				players = c - '0';
			std::fclose(file);
		}
		PlugPorts(players);
		Error* err = nullptr;
		ar_console_load(StateName(slot).c_str(), &err);
		if (err)
		{
			std::fprintf(stderr, "AdvanceRetro: %s\n", error_get_pretty(err));
			error_free(err);
			// a memória pode ter ficado pela metade: o console liga de novo
			SendError("loadstate", "este estado salvo não abriu: ele é de outra versão do emulador ou está estragado. O jogo recomeçou");
			qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
			if (!s_state.paused)
				vm_start();
			return;
		}
		if (!s_state.paused && !runstate_is_running())
			vm_start();
		ApplyInputs();
		Send("{\"ev\":\"loaded\"}");
	}

	void TakeScreenshot()
	{
		std::vector<uint8_t> png;
		char name[64];
		const std::time_t now = std::time(nullptr);
		std::strftime(name, sizeof(name), "Xbox-%Y-%m-%d_%H-%M-%S", std::localtime(&now));
		std::error_code ec;
		const fs::path dir = Path(s_state.data) / "capturas";
		fs::create_directories(dir, ec);
		fs::path path = dir / (std::string(name) + ".png");
		for (int i = 2; i < 20 && fs::exists(path, ec); i++)
			path = dir / (std::string(name) + "_" + std::to_string(i) + ".png");
		if (s_state.texture && RenderFramebufferToPng(s_state.texture, s_state.flip, png) && WriteFile(path, png.data(), png.size()))
			SendAck("screenshot");
		else
			SendError("screenshot", "não foi possível salvar a captura");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// A memória de ajustes do console (EEPROM): idioma, tela larga e vídeo progressivo. O xemu cria a nossa, com números sorteados
	// ---------------------------------------------------------------------------------------------------------------
	std::string EepromPath() { return (Path(s_state.data) / "eeprom.bin").u8string(); }

	void PrepareEeprom()
	{
		constexpr size_t SIZE = 256, SUM = 0x60, USER = 0x64, USER_SIZE = 0x5C, LANGUAGE = 0x90, VIDEO = 0x94;
		std::array<uint8_t, SIZE> e{};
		if (!fs::exists(Path(EepromPath())))
		{
			ar_console_new_eeprom(EepromPath().c_str()); // os números do console são sorteados aqui, uma vez só
		}
		FILE* file = qemu_fopen(EepromPath().c_str(), "rb");
		if (!file)
			return;
		const bool read = std::fread(e.data(), 1, SIZE, file) == SIZE;
		std::fclose(file);
		if (!read)
			return;
		const auto get = [&](size_t at) { return static_cast<uint32_t>(e[at]) | static_cast<uint32_t>(e[at + 1]) << 8 | static_cast<uint32_t>(e[at + 2]) << 16 | static_cast<uint32_t>(e[at + 3]) << 24; };
		const auto put = [&](size_t at, uint32_t v) { for (size_t i = 0; i < 4; i++) e[at + i] = static_cast<uint8_t>(v >> (8 * i)); };
		constexpr uint32_t WIDE = 0x00010000, PROGRESSIVE = 0x00080000;
		const uint32_t language = static_cast<uint32_t>(s_state.language), video = (get(VIDEO) & ~WIDE) | PROGRESSIVE | (s_state.wide ? WIDE : 0);
		if (get(LANGUAGE) == language && get(VIDEO) == video)
			return;
		put(LANGUAGE, language);
		put(VIDEO, video);
		uint64_t sum = 0; // a conta de conferência do console: a soma com o que passou de 32 bits de volta, invertida
		for (size_t i = 0; i < USER_SIZE; i += 4)
			sum += get(USER + i);
		put(SUM, ~static_cast<uint32_t>((sum >> 32) + (sum & 0xFFFFFFFFu)));
		file = qemu_fopen(EepromPath().c_str(), "wb");
		if (!file)
			return;
		std::fwrite(e.data(), 1, SIZE, file);
		std::fclose(file);
		ar_console_set_eeprom(e.data()); // com o jogo aberto, vale quando ele reiniciar
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Ajustes que mudam com o jogo aberto. Nada é gravado na configuração do xemu: quem lembra é o app
	// ---------------------------------------------------------------------------------------------------------------
	struct Setting
	{
		std::string_view key;
		int min, max;
		void (*apply)(int);
	};

	const Setting SETTINGS[] = {
		{"scale", 1, 8, [](int v) { nv2a_set_surface_scale_factor(static_cast<unsigned>(v)); }},
		{"vsync", 0, 1, [](int v) { g_config.display.window.vsync = v != 0; }},
		{"volume", 0, 100, [](int v) { g_config.audio.volume_limit = static_cast<float>(std::pow(v / 100.0, 1.0 / M_E)); }}, // 50 é a metade
		// 1: o console diz ao jogo que a TV é 16:9 (o jogo só pergunta quando começa); 2: a imagem ocupa a tela toda
		{"aspect", 0, 2, [](int v) {
			g_config.display.ui.fit = v == 2 ? CONFIG_DISPLAY_UI_FIT_STRETCH : CONFIG_DISPLAY_UI_FIT_SCALE;
			s_state.wide = v == 1;
			PrepareEeprom();
		}},
		{"filter", 0, 1, [](int v) { g_config.display.filtering = v ? CONFIG_DISPLAY_FILTERING_NEAREST : CONFIG_DISPLAY_FILTERING_LINEAR; }},
		{"renderer", 0, 1, [](int v) { g_config.display.renderer = v ? CONFIG_DISPLAY_RENDERER_VULKAN : CONFIG_DISPLAY_RENDERER_OPENGL; }},
		{"cursor", 0, 1, [](int v) {
			s_state.hide_cursor = v == 0;
			ApplyCursor();
		}},
	};

	// leitura da memória do console para o placar dos torneios: os 64 MB dele, pelo endereço físico
	void Peek(uint32_t addr, int len)
	{
		if (addr > 0x04000000u - static_cast<uint32_t>(len))
		{
			SendError("peek", "endereço fora da memória do console");
			return;
		}
		if (!s_state.running_sent)
		{
			SendError("peek", "nenhum jogo aberto");
			return;
		}
		std::array<uint8_t, 16> data{};
		ar_console_read(addr, data.data(), static_cast<unsigned>(len));
		std::string hex;
		char b[9];
		for (int i = 0; i < len; i++)
		{
			std::snprintf(b, sizeof(b), "%02x", data[static_cast<size_t>(i)]);
			hex += b;
		}
		std::snprintf(b, sizeof(b), "%08x", addr);
		Send(std::string("{\"ev\":\"mem\",\"addr\":\"") + b + "\",\"hex\":\"" + hex + "\"}");
	}

	void HandleCommand(const std::string& line)
	{
		const std::vector<std::string_view> w = SplitWords(line);
		if (w.empty())
			return;
		const std::string_view cmd = w[0];
		const size_t n = w.size();
		const bool playing = s_state.running_sent;

		if (n == 1 && cmd == "pause")
		{
			SendAck(cmd);
			Pause();
		}
		else if (n == 1 && cmd == "resume")
		{
			SendAck(cmd);
			Resume();
		}
		else if (n == 1 && cmd == "stop")
		{
			SendAck(cmd);
			StopGame();
		}
		else if (n == 1 && (cmd == "show" || cmd == "hide"))
		{
			s_state.hidden = (cmd == "hide");
			if (s_state.hidden)
			{
				// as teclas apertadas vão ser soltas na janela do app: sem isto, ficariam presas no jogo na volta
				ReleaseKeys();
				if (s_state.shown)
				{
					s_state.shown = false;
					ShowNative(false);
				}
			}
			else
			{
				ShowIfReady();
			}
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "ping")
		{
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "reset")
		{
			if (!playing)
			{
				SendError(cmd, "nenhum jogo aberto");
				return;
			}
			qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
			SendAck(cmd);
			if (s_state.paused)
				Resume();
		}
		else if (n == 1 && cmd == "pads")
		{
			if (BuildControls())
			{
				UpdatePorts();
				SendAck(cmd);
			}
			else
				SendError(cmd, "o arquivo de controles não abriu");
		}
		else if ((n == 7 || (n == 3 && w[2] == "off")) && cmd == "input")
		{
			// sem "ack": chegam dezenas por segundo
			const auto player = ParseInt(w[1], 1, static_cast<int>(PLAYERS));
			const auto mask = n == 3 ? std::optional<int>(0) : ParseInt(w[2], 0, 65535);
			std::array<int, 4> axes = {128, 128, 128, 128};
			bool ok = player && mask;
			for (size_t i = 3; ok && i < n; i++)
			{
				const auto v = ParseInt(w[i], 0, 255);
				ok = v.has_value();
				axes[i - 3] = v.value_or(128);
			}
			if (!ok)
			{
				SendError(cmd, "botões inválidos");
				return;
			}
			Remote& remote = s_in.remotes[static_cast<size_t>(*player - 1)];
			const bool arrived = n == 7 && !remote.on;
			remote.on = n == 7;
			remote.mask = *mask;
			remote.axis = axes;
			if (arrived)
				UpdatePorts();
			ApplyInputs();
		}
		else if (n == 1 && cmd == "screenshot")
		{
			if (!playing)
			{
				SendError(cmd, "nenhum jogo aberto");
				return;
			}
			TakeScreenshot();
		}
		else if (n == 5 && cmd == "bounds")
		{
			const auto x = ParseInt(w[1], -16384, 16384), y = ParseInt(w[2], -16384, 16384);
			const auto width = ParseInt(w[3], 1, 16384), height = ParseInt(w[4], 1, 16384);
			if (!x || !y || !width || !height)
			{
				SendError(cmd, "posição inválida");
				return;
			}
			s_state.bx = *x;
			s_state.by = *y;
			s_state.bw = *width;
			s_state.bh = *height;
			s_state.have_bounds = true;
			if (s_state.window && s_state.parent)
				PlaceWindow();
			ShowIfReady();
			SendAck(cmd);
		}
		else if (n == 3 && cmd == "set")
		{
			const auto* it = std::find_if(std::begin(SETTINGS), std::end(SETTINGS), [&](const Setting& s) { return s.key == w[1]; });
			if (it == std::end(SETTINGS))
			{
				SendError(cmd, "configuração desconhecida");
				return;
			}
			const auto value = ParseInt(w[2], it->min, it->max);
			if (!value)
			{
				SendError(cmd, "valor fora do limite");
				return;
			}
			it->apply(*value);
			SendAck(cmd);
		}
		else if (n == 2 && (cmd == "savestate" || cmd == "loadstate"))
		{
			const auto slot = ParseInt(w[1], 1, 10);
			if (!slot)
			{
				SendError(cmd, "espaço inválido");
			}
			else if (!playing)
			{
				SendError(cmd, "nenhum jogo aberto");
			}
			else if (cmd == "savestate")
			{
				SendAck(cmd);
				SaveSlot(*slot);
			}
			else if (!StateInDisk(*slot))
			{
				SendError(cmd, "não há estado salvo neste espaço");
			}
			else
			{
				SendAck(cmd);
				LoadSlot(*slot);
			}
		}
		else if (n == 3 && cmd == "peek")
		{
			const auto addr = ParseHex8(w[1]);
			const auto len = ParseInt(w[2], 1, 16);
			if (!addr || !len)
				SendError(cmd, "endereço inválido");
			else
				Peek(*addr, *len);
		}
		else
		{
			SendError(cmd, "comando desconhecido");
		}
	}

	void DrainCommands()
	{
		while (!s_state.stopping)
		{
			std::string line;
			{
				std::lock_guard lock(s_state.queue_mutex);
				if (s_state.queue.empty())
					break;
				line = std::move(s_state.queue.front());
				s_state.queue.pop_front();
			}
			HandleCommand(line);
		}
		if (s_state.channel_lost.load() && !s_state.stopping)
		{
			std::fprintf(stderr, "AdvanceRetro: o canal com o app fechou; encerrando o jogo\n");
			StopGame();
		}
	}

	void ReaderThread()
	{
		std::string buffer;
		char chunk[1024];
		bool bad = false;
		while (!bad)
		{
			const int got = s_state.transport.Read(chunk, sizeof(chunk));
			if (got <= 0)
				break;
			buffer.append(chunk, static_cast<size_t>(got));
			size_t pos;
			while (!bad && (pos = buffer.find('\n')) != std::string::npos)
			{
				std::string line = buffer.substr(0, pos);
				buffer.erase(0, pos + 1);
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				bad = line.size() > MAX_LINE;
				if (bad || line.empty())
					continue;
				// ainda abrindo (o laço principal não começou): sair não pode esperar
				if (line == "stop" && !s_state.ticking.load())
				{
					SendAck("stop");
					Finish();
					std::_Exit(0);
				}
				std::lock_guard lock(s_state.queue_mutex);
				s_state.queue.push_back(std::move(line));
			}
			bad = bad || buffer.size() > MAX_LINE;
		}
		// o app fechou o canal (ou caiu): fecha o jogo
		s_state.connected.store(false, std::memory_order_release);
		if (!s_state.ticking.load())
			std::_Exit(0);
		s_state.channel_lost.store(true);
	}


	// a cada segundo: os quadros que o jogo desenhou e os que a TV mostrou
	void ReportPerf()
	{
		const auto now = Clock::now();
		const double seconds = std::chrono::duration<double>(now - s_state.perf_at).count();
		if (seconds < 1.0)
			return;
		const unsigned vblanks = s_state.vblanks.load(std::memory_order_relaxed), frames = g_nv2a_stats.frame_count;
		if (seconds < 1.5 && s_state.running_sent && !s_state.paused)
		{
			const double vps = (vblanks - s_state.perf_vblanks) / seconds;
			Send("{\"ev\":\"perf\",\"fps\":" + JsonNumber((frames - s_state.perf_frames) / seconds) + ",\"vps\":" + JsonNumber(vps) + ",\"speed\":" + JsonNumber(vps / 0.6) + "}");
		}
		s_state.perf_at = now;
		s_state.perf_vblanks = vblanks;
		s_state.perf_frames = frames;
	}

	bool Connect()
	{
		// a senha vem do ambiente e sai dele logo depois (não passa para outros programas nem para o jogo)
		const char* env = std::getenv("AR_IPC_TOKEN");
		const std::string token = env ? env : "";
#ifdef _WIN32
		_putenv_s("AR_IPC_TOKEN", "");
#else
		unsetenv("AR_IPC_TOKEN");
#endif
		if (token.empty() || token.size() > 128 || !s_state.transport.Open(s_state.address))
			return false;
		s_state.connected.store(true, std::memory_order_release);
		Send("{\"ev\":\"hello\",\"token\":" + JsonString(token) + ",\"emu\":\"xemu\",\"version\":" + JsonString(Shorten(xemu_version, 60)) +
			",\"embedded\":" + (s_state.parent ? "true" : "false") + ",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");
		return true;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Controles de verdade: cada um que chega ocupa o primeiro lugar livre
	// ---------------------------------------------------------------------------------------------------------------
	Pad* FindPad(SDL_JoystickID id)
	{
		for (Pad& pad : s_in.pads)
		{
			if (pad.handle && pad.id == id)
				return &pad;
		}
		return nullptr;
	}

	void OpenPad(SDL_JoystickID id)
	{
		if (FindPad(id))
			return;
		for (Pad& pad : s_in.pads)
		{
			if (pad.handle)
				continue;
			if (SDL_Gamepad* const handle = SDL_OpenGamepad(id))
			{
				pad = {};
				pad.handle = handle;
				pad.id = id;
				UpdatePorts();
			}
			return;
		}
	}

	void PadButton(const SDL_GamepadButtonEvent& event)
	{
		// na ordem de PAD_NAMES
		static constexpr int CODES[PAD_BUTTONS] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
			SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
			SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
			SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
		if (event.button == SDL_GAMEPAD_BUTTON_GUIDE) // botão do meio (PS, Xbox): abre o menu do app
		{
			if (event.down)
				SendEscape();
			return;
		}
		Pad* const pad = FindPad(event.which);
		for (size_t i = 0; pad && i < PAD_BUTTONS; i++)
		{
			if (CODES[i] == event.button)
				pad->button[i] = event.down;
		}
		ApplyInputs();
	}

	void PadMove(const SDL_GamepadAxisEvent& event)
	{
		Pad* const pad = FindPad(event.which);
		if (!pad)
			return;
		const double value = std::clamp(event.value / 32767.0, -1.0, 1.0);
		switch (event.axis)
		{
			case SDL_GAMEPAD_AXIS_LEFTX: pad->axis[AxisLX] = value; break;
			case SDL_GAMEPAD_AXIS_LEFTY: pad->axis[AxisLY] = -value; break;
			case SDL_GAMEPAD_AXIS_RIGHTX: pad->axis[AxisRX] = value; break;
			case SDL_GAMEPAD_AXIS_RIGHTY: pad->axis[AxisRY] = -value; break;
			case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: pad->axis[AxisLT] = std::max(0.0, value); break;
			case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: pad->axis[AxisRT] = std::max(0.0, value); break;
			default: return;
		}
		ApplyInputs();
	}

	// a vibração que o jogo pede, no controle de verdade de cada jogador
	void Rumble()
	{
		const auto now = Clock::now();
		for (size_t i = 0; i < PLAYERS; i++)
		{
			Pad& pad = s_in.pads[i];
			const bool on = !s_state.paused && !s_state.stopping;
			const uint16_t l = on ? s_ports[i].rumble_l : 0, r = on ? s_ports[i].rumble_r : 0;
			const bool changed = l != pad.rumble_l || r != pad.rumble_r;
			if (!pad.handle || (!changed && (!(l | r) || now - pad.rumble_at < std::chrono::milliseconds(150))))
				continue;
			SDL_RumbleGamepad(pad.handle, l, r, 250);
			pad.rumble_l = l;
			pad.rumble_r = r;
			pad.rumble_at = now;
		}
	}
}  // namespace

void AdvanceRetro::Finish() { ::Finish(); }

char** ar_start(int* argc, char** argv)
{
#ifdef _WIN32
	// o Windows entrega as opções na página de código dele (ç e é viram outra coisa); o xemu espera UTF-8 nos nomes de arquivos
	static std::vector<std::string> texts;
	static std::vector<char*> pointers;
	int wide_count = 0;
	if (wchar_t** const wide = CommandLineToArgvW(GetCommandLineW(), &wide_count))
	{
		for (int i = 0; i < wide_count; i++)
		{
			std::string text(static_cast<size_t>(std::max(WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr), 1)), '\0');
			WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), static_cast<int>(text.size()), nullptr, nullptr);
			text.pop_back(); // o zero do fim
			texts.push_back(std::move(text));
		}
		LocalFree(wide);
		for (std::string& text : texts)
			pointers.push_back(text.data());
		*argc = wide_count;
		pointers.push_back(nullptr);
		argv = pointers.data();
	}
#endif
	int kept = 0;
	const int count = *argc;
	const std::pair<std::string_view, std::string*> TEXTS[] = {{"--ar-ipc", &s_state.address}, {"--ar-controles", &s_state.controls_file},
		{"--ar-mcpx", &s_state.mcpx}, {"--ar-bios", &s_state.bios}, {"--ar-hd", &s_state.hdd}, {"--ar-dados", &s_state.data}, {"--ar-jogo", &s_state.code}};
	const std::pair<std::string_view, int*> NUMBERS[] = {{"--ar-larga", &s_state.wide}, {"--ar-abertura", &s_state.intro}, {"--ar-idioma", &s_state.language}};
	for (int i = 0; i < count; i++)
	{
		const std::string_view arg = argv[i];
		bool ours = false;
		for (const auto& [name, value] : TEXTS)
		{
			if (i > 0 && arg == name && i + 1 < count)
			{
				*value = argv[++i];
				ours = true;
				break;
			}
		}
		for (const auto& [name, value] : NUMBERS)
		{
			if (!ours && i > 0 && arg == name && i + 1 < count)
			{
				*value = ParseInt(argv[++i], 0, 9).value_or(*value);
				ours = true;
				break;
			}
		}
		if (!ours && i > 0 && arg == "--ar-parent" && i + 1 < count)
		{
			char* end = nullptr;
			const unsigned long long handle = std::strtoull(argv[++i], &end, 10);
			s_state.parent = end && !*end ? handle : 0;
			ours = true;
		}
		if (!ours)
			argv[kept++] = argv[i];
	}
	*argc = kept;
	argv[kept] = nullptr;
	if (s_state.address.empty())
		return argv;
	s_state.requested = true;
	if (s_state.code.size() > 32 || !std::all_of(s_state.code.begin(), s_state.code.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; }))
		s_state.code.clear();
	if (s_state.data.empty() || s_state.hdd.empty() || !Connect())
	{
		std::fprintf(stderr, "AdvanceRetro: could not connect to the app\n");
		std::_Exit(2);
	}
	Send("{\"ev\":\"state\",\"state\":\"starting\",\"game\":\"\"}");
	Send("{\"ev\":\"progress\",\"text\":\"opening\",\"done\":0,\"total\":0}");
	std::thread(ReaderThread).detach();
	std::atexit(Finish);
	if (!PrepareStates())
	{
		Notice("O disco está cheio, ou o app não consegue gravar na pasta dos emuladores.");
		std::_Exit(1);
	}
	// o arquivo dos estados entra no console como um disco que ninguém usa
	static std::vector<char*> all(argv, argv + kept);
	static std::string drive = "if=none,media=disk,format=qcow2,id=" AR_STATES ",node-name=" AR_STATES "-no,file=";
	for (const char c : StatesFile().u8string())
		drive += c == ',' ? ",," : std::string(1, c);
	static char option[] = "-drive";
	all.push_back(option);
	all.push_back(drive.data());
	*argc = static_cast<int>(all.size());
	all.push_back(nullptr);
	return all.data();
}

bool ar_active(void) { return s_state.requested; }

// no Windows, o xemu mostra a imagem pelo DXGI. AR_XBOX_DXGI=0: pelo OpenGL direto, se numa placa a imagem não aparecer dentro da janela do app
bool ar_use_dxgi(void)
{
	const char* const env = ar_active() ? std::getenv("AR_XBOX_DXGI") : nullptr;
	return !env || std::strcmp(env, "0") != 0;
}

const char* ar_data_dir(void)
{
	static const std::string dir = [] {
		std::string d = s_state.data;
		if (d.back() != '/' && d.back() != '\\')
			d.push_back('/');
		return d;
	}();
	return dir.c_str();
}

// o que o modo integrado usa. A configuração do xemu comum não é lida nem gravada (xemu_settings_save não escreve nada)
void ar_configure(void)
{
	if (!ar_active())
		return;
	g_config.general.show_welcome = false;
	g_config.general.updates.check = false;
	g_config.general.skip_boot_anim = !s_state.intro;
	g_config.display.ui.show_menubar = false;
	g_config.display.ui.show_notifications = false;
	g_config.display.window.fullscreen_on_startup = false;
	g_config.display.window.startup_size = CONFIG_DISPLAY_WINDOW_STARTUP_SIZE_640X480;
	g_config.display.setup_nvidia_profile = false; // mexeria nos ajustes da placa de vídeo da pessoa
	g_config.net.enable = false;
	xemu_settings_set_string(&g_config.sys.files.bootrom_path, s_state.mcpx.c_str());
	xemu_settings_set_string(&g_config.sys.files.flashrom_path, s_state.bios.c_str());
	xemu_settings_set_string(&g_config.sys.files.hdd_path, s_state.hdd.c_str());
	xemu_settings_set_string(&g_config.sys.files.eeprom_path, EepromPath().c_str());
	PrepareEeprom();
	SDL_SetHint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "0");
	SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"); // dentro de outra janela, o SDL não percebe o foco
	BuildControls();
	CountPlayers();
}

void ar_attach_window(SDL_Window* window)
{
	if (!ar_active())
		return;
	s_state.window = window;
	SDL_SetWindowMinimumSize(window, 1, 1);
	const bool found = FindNative();
	if (s_state.parent && (!found || !EmbedWindow()))
	{
		std::fprintf(stderr, "AdvanceRetro: a janela do app não aceitou a do jogo; ele abre na janela do xemu\n");
		s_state.parent = 0;
		SDL_ShowWindow(window);
	}
}

void ar_input_init(void)
{
	if (!SDL_Init(SDL_INIT_GAMEPAD)) // os controles já ligados chegam como eventos
		std::fprintf(stderr, "AdvanceRetro: %s\n", SDL_GetError());
	for (ControllerState& port : s_ports)
	{
		port.type = static_cast<controller_input_device_type>(99); // nem teclado nem controle do xemu
		port.name = "AdvanceRetro";
		port.bound = -1;
	}
	s_ports_ready = true;
	PlugPorts(s_state.players);
	CleanStates();
}

bool ar_handle_event(const SDL_Event* pointer)
{
	if (!ar_active())
		return false;
	const SDL_Event& event = *pointer;
	switch (event.type)
	{
#ifndef _WIN32
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
		{
			const SDL_Keycode code = event.key.key;
			if (event.key.repeat)
				return true;
			if (code == SDLK_ESCAPE || (code >= SDLK_F1 && code <= SDLK_F12))
			{
				if (event.key.down && code == SDLK_ESCAPE)
					SendEscape();
				else if (event.key.down)
					SendKey(static_cast<int>(code - SDLK_F1) + 1);
				return true;
			}
			SetKey(static_cast<unsigned long long>(code), event.key.down);
			return true;
		}
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			Click(event.button.button == SDL_BUTTON_LEFT);
			return true;
#endif
		case SDL_EVENT_GAMEPAD_ADDED:
			OpenPad(event.gdevice.which);
			return true;
		case SDL_EVENT_GAMEPAD_REMOVED:
			if (Pad* const pad = FindPad(event.gdevice.which))
			{
				SDL_CloseGamepad(pad->handle);
				*pad = {};
				ApplyInputs();
			}
			return true;
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
			PadButton(event.gbutton);
			return true;
		case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			PadMove(event.gaxis);
			return true;
		case SDL_EVENT_QUIT:
		case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
			if (!s_state.stopping)
				SendKey(10); // quem decide é o app
			return true;
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			ReleaseKeys();
			return true;
		case SDL_EVENT_WINDOW_RESIZED:
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			return false; // o tamanho da imagem é com o xemu
		default:
			return true; // o resto (mouse, texto, arquivos soltos na janela) não é do jogo
	}
}

void ar_tick(unsigned texture, bool flip)
{
	if (!ar_active() || s_state.stopping)
		return;
	s_state.texture = texture;
	s_state.flip = flip;
	s_state.ticking.store(true);
	{
		std::lock_guard lock(s_state.error_mutex);
		if (!s_state.error.empty() && !s_state.running_sent)
		{
			Notice(s_state.error);
			s_state.error.clear();
			StopGame();
			return;
		}
	}
	DrainCommands();
	if (s_state.stopping)
		return;
	if (s_state.players > Plugged())
		PlugPorts(s_state.players);
	if (!s_state.running_sent && runstate_is_running())
	{
		s_state.running_sent = true;
		Send("{\"ev\":\"progress\",\"text\":\"\",\"done\":0,\"total\":0}");
		SendState("running");
		ShowIfReady();
	}
	Rumble();
	ReportPerf();
}

void ar_vblank(void) { s_state.vblanks.fetch_add(1, std::memory_order_relaxed); }

// as mensagens de erro do xemu, que iriam para uma janela em inglês
void ar_error(const char* message)
{
	std::fprintf(stderr, "xemu: %s\n", message);
	const std::string_view text = message;
	const auto has = [&](const char* part) { return text.find(part) != std::string_view::npos; };
	if (has("Vulkan") || has("renderer"))
		return; // a placa não aceita esse jeito de desenhar: o xemu já voltou para o outro sozinho
	std::lock_guard lock(s_state.error_mutex);
	if (!s_state.error.empty())
		return;
	s_state.error = has("DVD") ? "Este jogo não abriu: o arquivo está incompleto ou não é um jogo de Xbox." :
		has("BootROM") ? "O arquivo MCPX do Xbox não abriu: ele tem 512 bytes. Escolha o arquivo certo nas Configurações." :
		has("flash") ? "A BIOS do Xbox não abriu. Escolha o arquivo certo nas Configurações." :
		has("hard disk") ? "O disco rígido do Xbox não abriu. Feche outros programas que usem a pasta dos emuladores e tente de novo." :
		"O jogo parou por um erro do emulador. Abra de novo e volte a um estado salvo.";
}

void ar_graphics_failed(const char* message)
{
	if (!ar_active())
		return;
	std::fprintf(stderr, "xemu: %s\n", message);
	Notice("A placa de vídeo não conseguiu abrir o jogo. Atualize o programa da placa de vídeo e tente de novo.");
	Finish();
	std::fflush(nullptr);
	std::_Exit(1);
}
