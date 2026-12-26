// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: BSD-3-Clause

// AdvanceRetro: modo integrado do Xbox 360 (veja advanceretro.h). Escrito com ajuda de IA (AI-assisted).

#include "xenia/app/advanceretro.h"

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
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include "xenia/base/platform_win.h"
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include <SDL3/SDL.h>

#include "xenia/app/emulator_window.h"
#include "xenia/apu/apu_flags.h"
#include "xenia/base/clock.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/system.h"
#include "xenia/emulator.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/helper/sdl/sdl_helper.h"
#include "xenia/hid/input_system.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/ui/presenter.h"
#include "xenia/ui/virtual_key.h"
#include "xenia/ui/window.h"
#include "xenia/ui/window_listener.h"

DEFINE_transient_string(ar_ipc, "", "Endereço do canal do AdvanceRetro.", "AdvanceRetro");
DEFINE_transient_string(ar_parent, "", "Janela do AdvanceRetro.", "AdvanceRetro");
DEFINE_transient_path(ar_controles, "", "Teclas e botões escolhidos no app.", "AdvanceRetro");
DEFINE_transient_string(ar_idioma, "", "Idioma do console.", "AdvanceRetro");

DECLARE_bool(present_letterbox)
DECLARE_string(postprocess_antialiasing)
DECLARE_string(postprocess_scaling_and_sharpening)

namespace xe
{
namespace app
{
namespace advanceretro
{
namespace
{
	using u32 = uint32_t;
	using Clock_ = std::chrono::steady_clock;

	constexpr size_t MAX_LINE = 4096;
	constexpr int PROTOCOL_VERSION = 1; // do canal do Xbox 360 (o "emu" do hello diz de quem é)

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

	struct State_
	{
		unsigned long long parent = 0;
		bool active = false;
		Emulator* emulator = nullptr;
		EmulatorWindow* emulator_window = nullptr;
		ui::WindowedAppContext* context = nullptr;

		Transport transport;
		std::atomic_bool connected{false};
		std::atomic_bool finished{false}; // já mandou o "bye"
		std::atomic_bool stopping{false};
		std::atomic_bool ended{false}; // o próprio jogo terminou
		std::atomic_bool failed{false}; // não abriu: a mensagem já foi
		std::atomic_bool tick_queued{false};

		std::mutex queue_mutex; // comandos lidos do canal, esperando a thread da janela
		std::deque<std::string> queue;

		// quem para e solta o jogo é uma thread só para isso: parar pode esperar pela placa de vídeo, que pode esperar pela janela
		std::mutex pause_mutex;
		std::condition_variable pause_wake;
		bool pause_wanted = false, pause_done = false;

		// só a thread da janela mexe daqui para baixo
		int bx = 0, by = 0, bw = 1, bh = 1; // lugar da janela: pixels físicos, relativos à área do app
		bool have_bounds = false;
		bool shown = false;
		bool hidden = false;
		bool paused = false;
		bool running_sent = false;
		Clock_::time_point last_click{}, last_perf{};
	};

	// nunca é destruído: as threads daqui podem estar no meio de alguma coisa quando o programa termina
	State_& s_state = *new State_;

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
		if (!s_state.transport.Write(json + "\n"))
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

	// o código do jogo no console: 8 letras e números, como "4D5307E6"
	std::string GameCode()
	{
		if (!s_state.emulator || !s_state.emulator->is_title_open())
			return {};
		char code[9];
		std::snprintf(code, sizeof(code), "%08X", s_state.emulator->title_id());
		return code;
	}

	void SendState(const char* state) { Send(std::string("{\"ev\":\"state\",\"state\":\"") + state + "\",\"game\":" + JsonString(GameCode()) + "}"); }
	void SendProgress(const char* text) { Send(std::string("{\"ev\":\"progress\",\"text\":\"") + text + "\",\"done\":0,\"total\":0}"); }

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

	void Notice(std::string_view message)
	{
		Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString(Shorten(std::string(message), 180)) + "}");
	}

	[[noreturn]] void Quit(int code)
	{
		Finish();
		xe::FlushLog();
		std::_Exit(code);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Controles. O teclado chega pela janela do jogo; os controles de verdade, pelo SDL (Xbox, PlayStation, Switch Pro...); e quem
	// joga de longe, pelo canal. Tudo passa pela lista de ligações do app e vira um controle de Xbox 360. A configuração de controles
	// do Xenia não é usada nem mudada. Só a thread da janela mexe aqui; o jogo lê o resultado pronto (s_out)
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
	enum Control : size_t
	{
		LUp, LDown, LLeft, LRight, RUp, RDown, RLeft, RRight, TriggerL, TriggerR, ANALOGS, // valem de 0 a 1
		FIRST_BUTTON = ANALOGS, CONTROLS = ANALOGS + 15
	};
	constexpr const char* CONTROL_NAMES[] = {"LStick/Up", "LStick/Down", "LStick/Left", "LStick/Right", "RStick/Up", "RStick/Down", "RStick/Left", "RStick/Right", "LT", "RT",
		"A", "B", "X", "Y", "LB", "RB", "Start", "Back", "Up", "Down", "Left", "Right", "L3", "R3", "Guide"};
	static_assert(std::size(CONTROL_NAMES) == CONTROLS);
	constexpr uint16_t BUTTON_BITS[] = {hid::X_INPUT_GAMEPAD_A, hid::X_INPUT_GAMEPAD_B, hid::X_INPUT_GAMEPAD_X, hid::X_INPUT_GAMEPAD_Y, hid::X_INPUT_GAMEPAD_LEFT_SHOULDER, hid::X_INPUT_GAMEPAD_RIGHT_SHOULDER,
		hid::X_INPUT_GAMEPAD_START, hid::X_INPUT_GAMEPAD_BACK, hid::X_INPUT_GAMEPAD_DPAD_UP, hid::X_INPUT_GAMEPAD_DPAD_DOWN, hid::X_INPUT_GAMEPAD_DPAD_LEFT, hid::X_INPUT_GAMEPAD_DPAD_RIGHT,
		hid::X_INPUT_GAMEPAD_LEFT_THUMB, hid::X_INPUT_GAMEPAD_RIGHT_THUMB, hid::X_INPUT_GAMEPAD_GUIDE};
	static_assert(std::size(BUTTON_BITS) == CONTROLS - FIRST_BUTTON);
	using Bindings = std::array<std::vector<Source>, CONTROLS>;
	std::array<Bindings, PLAYERS>& s_bindings = *new std::array<Bindings, PLAYERS>;
	int s_min_players = 1;

	// as teclas que o console vê num controle (há jogos que só leem os menus por elas), na ordem dos bits de Player::held
	constexpr std::pair<uint16_t, ui::VirtualKey> PAD_KEYS[] = {{hid::X_INPUT_GAMEPAD_A, ui::VirtualKey::kXInputPadA}, {hid::X_INPUT_GAMEPAD_B, ui::VirtualKey::kXInputPadB}, {hid::X_INPUT_GAMEPAD_X, ui::VirtualKey::kXInputPadX}, {hid::X_INPUT_GAMEPAD_Y, ui::VirtualKey::kXInputPadY},
		{hid::X_INPUT_GAMEPAD_LEFT_SHOULDER, ui::VirtualKey::kXInputPadLShoulder}, {hid::X_INPUT_GAMEPAD_RIGHT_SHOULDER, ui::VirtualKey::kXInputPadRShoulder}, {hid::X_INPUT_GAMEPAD_DPAD_UP, ui::VirtualKey::kXInputPadDpadUp}, {hid::X_INPUT_GAMEPAD_DPAD_DOWN, ui::VirtualKey::kXInputPadDpadDown},
		{hid::X_INPUT_GAMEPAD_DPAD_LEFT, ui::VirtualKey::kXInputPadDpadLeft}, {hid::X_INPUT_GAMEPAD_DPAD_RIGHT, ui::VirtualKey::kXInputPadDpadRight}, {hid::X_INPUT_GAMEPAD_START, ui::VirtualKey::kXInputPadStart}, {hid::X_INPUT_GAMEPAD_BACK, ui::VirtualKey::kXInputPadBack},
		{hid::X_INPUT_GAMEPAD_LEFT_THUMB, ui::VirtualKey::kXInputPadLThumbPress}, {hid::X_INPUT_GAMEPAD_RIGHT_THUMB, ui::VirtualKey::kXInputPadRThumbPress}};
	constexpr ui::VirtualKey SIDE_KEYS[] = {ui::VirtualKey::kXInputPadLThumbUp, ui::VirtualKey::kXInputPadLThumbDown, ui::VirtualKey::kXInputPadLThumbLeft, ui::VirtualKey::kXInputPadLThumbRight, ui::VirtualKey::kXInputPadRThumbUp,
		ui::VirtualKey::kXInputPadRThumbDown, ui::VirtualKey::kXInputPadRThumbLeft, ui::VirtualKey::kXInputPadRThumbRight, ui::VirtualKey::kXInputPadLTrigger, ui::VirtualKey::kXInputPadRTrigger};
	constexpr size_t ALL_KEYS = std::size(PAD_KEYS) + std::size(SIDE_KEYS);

	struct Player
	{
		bool on = false;
		uint32_t packet = 0;
		uint16_t buttons = 0;
		uint8_t lt = 0, rt = 0;
		std::array<int16_t, 4> axis{}; // LX LY RX RY, com + para cima
		uint32_t held = 0; // teclas apertadas
		std::deque<std::pair<uint16_t, uint16_t>> strokes; // tecla, o que aconteceu
		size_t last = ALL_KEYS; // a que se repete, segurada
		Clock_::time_point repeat_at{};
		uint16_t low = 0, high = 0; // força da vibração que o jogo pediu
	};
	struct Out
	{
		std::mutex mutex;
		std::array<Player, PLAYERS> player;
	};
	Out& s_out = *new Out;
	struct Rumbling
	{
		uint16_t low = 0, high = 0;
		Clock_::time_point until{};
	};
	std::array<Rumbling, PLAYERS>& s_rumbling = *new std::array<Rumbling, PLAYERS>;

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
				const double axis = std::clamp((remote.axis[source.index / 2] - 128) / 127.0, -1.0, 1.0);
				return SideValue((source.index / 2) % 2 ? -axis : axis, source.index);
			}
		}
		return 0.0;
	}

	// junta tudo e deixa pronto para o jogo
	void ApplyInputs()
	{
		const bool playing = !s_state.paused && !s_state.stopping.load();
		std::lock_guard lock(s_out.mutex);
		for (size_t n = 0; n < PLAYERS; n++)
		{
			std::array<double, CONTROLS> value{};
			for (size_t i = 0; playing && i < CONTROLS; i++)
			{
				for (const Source& source : s_bindings[n][i])
					value[i] = std::max(value[i], Read(source, n));
			}
			Player next;
			next.on = n < static_cast<size_t>(s_min_players) || s_in.pads[n].handle || s_in.remotes[n].on;
			for (size_t i = FIRST_BUTTON; i < CONTROLS; i++)
				next.buttons |= value[i] > 0.4 ? BUTTON_BITS[i - FIRST_BUTTON] : 0;
			next.lt = static_cast<uint8_t>(std::lround(std::min(1.0, value[TriggerL]) * 255));
			next.rt = static_cast<uint8_t>(std::lround(std::min(1.0, value[TriggerR]) * 255));
			for (size_t side = 0; side < 2; side++)
			{
				const size_t from = side * 4;
				double x = value[from + LRight] - value[from + LLeft], y = value[from + LUp] - value[from + LDown];
				const double size = std::sqrt(x * x + y * y);
				if (size > 1.0) // duas teclas juntas: a alavanca anda num círculo
				{
					x /= size;
					y /= size;
				}
				next.axis[side * 2] = static_cast<int16_t>(std::lround(x * 32767));
				next.axis[side * 2 + 1] = static_cast<int16_t>(std::lround(y * 32767));
			}
			for (size_t k = 0; k < std::size(PAD_KEYS); k++)
				next.held |= next.buttons & PAD_KEYS[k].first ? 1u << k : 0u;
			for (size_t k = 0; k < std::size(SIDE_KEYS); k++)
				next.held |= value[k] > (k < 8 ? 0.5 : 0.15) ? 1u << (k + std::size(PAD_KEYS)) : 0u;
			Player& out = s_out.player[n];
			for (size_t k = 0; k < ALL_KEYS; k++)
			{
				const bool was = (out.held >> k) & 1, is = (next.held >> k) & 1;
				if (was == is || out.strokes.size() >= 32)
					continue;
				const ui::VirtualKey key = k < std::size(PAD_KEYS) ? PAD_KEYS[k].second : SIDE_KEYS[k - std::size(PAD_KEYS)];
				out.strokes.emplace_back(static_cast<uint16_t>(key), is ? hid::X_INPUT_KEYSTROKE_KEYDOWN : hid::X_INPUT_KEYSTROKE_KEYUP);
				if (is)
				{
					out.last = k;
					out.repeat_at = Clock_::now() + std::chrono::milliseconds(400);
				}
			}
			if (next.on != out.on || next.buttons != out.buttons || next.lt != out.lt || next.rt != out.rt || next.axis != out.axis)
				out.packet++;
			out.on = next.on;
			out.buttons = next.buttons;
			out.lt = next.lt;
			out.rt = next.rt;
			out.axis = next.axis;
			out.held = next.held;
		}
	}

	class AppInputDriver final : public hid::InputDriver
	{
	public:
		AppInputDriver(ui::Window* window, size_t z_order) : InputDriver(window, z_order) {}
		X_STATUS Setup() override { return X_STATUS_SUCCESS; }

		X_RESULT GetCapabilities(uint32_t user, uint32_t flags, hid::X_INPUT_CAPABILITIES* caps) override
		{
			std::lock_guard lock(s_out.mutex);
			if (user >= PLAYERS || !s_out.player[user].on)
				return X_ERROR_DEVICE_NOT_CONNECTED;
			std::memset(caps, 0, sizeof(*caps));
			caps->type = hid::XINPUT_DEVTYPE_GAMEPAD;
			caps->sub_type = hid::XINPUT_DEVSUBTYPE_GAMEPAD;
			caps->gamepad.buttons = 0xF3FF;
			caps->gamepad.left_trigger = caps->gamepad.right_trigger = 0xFF;
			caps->gamepad.thumb_lx = caps->gamepad.thumb_ly = caps->gamepad.thumb_rx = caps->gamepad.thumb_ry = int16_t(0x7FFF);
			caps->vibration.left_motor_speed = caps->vibration.right_motor_speed = 0xFFFF;
			return X_ERROR_SUCCESS;
		}

		X_RESULT GetState(uint32_t user, hid::X_INPUT_STATE* state) override
		{
			std::lock_guard lock(s_out.mutex);
			if (user >= PLAYERS || !s_out.player[user].on)
				return X_ERROR_DEVICE_NOT_CONNECTED;
			const Player& p = s_out.player[user];
			state->packet_number = p.packet;
			state->gamepad.buttons = p.buttons;
			state->gamepad.left_trigger = p.lt;
			state->gamepad.right_trigger = p.rt;
			state->gamepad.thumb_lx = p.axis[0];
			state->gamepad.thumb_ly = p.axis[1];
			state->gamepad.thumb_rx = p.axis[2];
			state->gamepad.thumb_ry = p.axis[3];
			return X_ERROR_SUCCESS;
		}

		X_RESULT SetState(uint32_t user, hid::X_INPUT_VIBRATION* vibration) override
		{
			std::lock_guard lock(s_out.mutex);
			if (user >= PLAYERS || !s_out.player[user].on)
				return X_ERROR_DEVICE_NOT_CONNECTED;
			s_out.player[user].low = vibration->left_motor_speed;
			s_out.player[user].high = vibration->right_motor_speed;
			return X_ERROR_SUCCESS;
		}

		X_RESULT GetKeystroke(uint32_t user, uint32_t flags, hid::X_INPUT_KEYSTROKE* stroke) override
		{
			std::lock_guard lock(s_out.mutex);
			bool any = false;
			for (size_t n = 0; n < PLAYERS; n++)
			{
				Player& p = s_out.player[n];
				if (!p.on || (user != XUserIndexAny && user != n))
					continue;
				any = true;
				uint16_t key = 0, what = 0;
				const auto now = Clock_::now();
				if (!p.strokes.empty())
				{
					key = p.strokes.front().first;
					what = p.strokes.front().second;
					p.strokes.pop_front();
				}
				else if (p.last < ALL_KEYS && ((p.held >> p.last) & 1) && now >= p.repeat_at)
				{
					key = static_cast<uint16_t>(p.last < std::size(PAD_KEYS) ? PAD_KEYS[p.last].second : SIDE_KEYS[p.last - std::size(PAD_KEYS)]);
					what = hid::X_INPUT_KEYSTROKE_KEYDOWN | hid::X_INPUT_KEYSTROKE_REPEAT;
					p.repeat_at = now + std::chrono::milliseconds(100);
				}
				else
				{
					continue;
				}
				stroke->virtual_key = key;
				stroke->unicode = 0;
				stroke->flags = what;
				stroke->user_index = static_cast<uint8_t>(n);
				stroke->hid_code = 0;
				return X_ERROR_SUCCESS;
			}
			return any ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
		}

		hid::InputType GetInputType() const override { return hid::InputType::Controller; }
	};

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

	// lê o arquivo de controles do app
	bool BuildControls()
	{
		if (cvars::ar_controles.empty())
			return true;
		std::string text;
		{
			std::ifstream file(cvars::ar_controles, std::ios::binary);
			if (!file)
				return false;
			text.resize(200000);
			file.read(text.data(), static_cast<std::streamsize>(text.size()));
			text.resize(static_cast<size_t>(file.gcount()));
		}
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
			const auto player = part.size() >= 4 && part[0] == "x360" ? ParseInt(part[1], 1, static_cast<int>(PLAYERS)) : std::nullopt;
			if (!player)
				continue;
			const auto control = Find(CONTROL_NAMES, part[2]);
			for (size_t p = 3; control && p < part.size(); p++)
			{
				if (const auto source = ParseSource(part[p]))
					bindings[static_cast<size_t>(*player) - 1][*control].push_back(*source);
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
	const char* KeyName(ui::VirtualKey key)
	{
		using K = ui::VirtualKey;
		static constexpr std::pair<K, const char*> SPECIAL[] = {{K::kUp, "Up"}, {K::kDown, "Down"}, {K::kLeft, "Left"}, {K::kRight, "Right"}, {K::kReturn, "Return"}, {K::kBack, "Backspace"}, {K::kSpace, "Space"},
			{K::kShift, "Shift"}, {K::kLShift, "Shift"}, {K::kRShift, "Shift"}, {K::kControl, "Control"}, {K::kLControl, "Control"}, {K::kRControl, "Control"}, {K::kInsert, "Insert"}, {K::kDelete, "Delete"}, {K::kHome, "Home"},
			{K::kEnd, "End"}, {K::kPrior, "PageUp"}, {K::kNext, "PageDown"}};
		const unsigned code = static_cast<unsigned>(key);
		if (code >= 0x60 && code <= 0x69)
			return KEYS[36 + code - 0x60];
		for (const auto& [special, name] : SPECIAL)
		{
			if (special == key)
				return name;
		}
		if (code < 0x30 || (code >= 0x60 && code < 0xBA) || code > 0xFE)
			return nullptr;
#ifdef _WIN32
		return KeyFromCharacter(MapVirtualKeyW(code, MAPVK_VK_TO_CHAR) & 0x7FFF);
#else
		return code <= 0x5A ? KeyFromCharacter(code) : nullptr;
#endif
	}

	void SendKey(int number) { Send("{\"ev\":\"key\",\"key\":\"F" + std::to_string(number) + "\"}"); }
	void SendEscape() { Send("{\"ev\":\"escape\"}"); }

	// toda tecla que chega na janela. Esc (menu do app) e F1 a F12 (sair, tela cheia...) vão para o app; as outras são do jogo
	bool OnKey(ui::VirtualKey key, bool down, bool repeat, bool alt)
	{
		using K = ui::VirtualKey;
		if (key == K::kEscape || (key >= K::kF1 && key <= K::kF12))
		{
			if (down && !repeat)
			{
				if (key == K::kEscape)
					SendEscape();
				else if (key == K::kF4 && alt)
					SendKey(10); // Alt+F4 no jogo: quem decide é o app
				else
					SendKey(static_cast<int>(key) - static_cast<int>(K::kF1) + 1);
			}
			return true;
		}
		// o console está pedindo um texto (nome do jogador...): as letras são dele
		const bool typing = s_state.emulator_window && s_state.emulator_window->imgui_drawer() && s_state.emulator_window->imgui_drawer()->GetIO().WantTextInput;
		const char* const name = repeat || (typing && down) ? nullptr : KeyName(key);
		for (size_t i = 0; name && i < KEY_COUNT; i++)
		{
			if (std::strcmp(KEYS[i], name) == 0)
				s_in.keys[i] = down;
		}
		if (name)
			ApplyInputs();
		return !typing;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Janela do jogo dentro da do app
	// ---------------------------------------------------------------------------------------------------------------
	ui::Window* GameWindow() { return s_state.emulator_window ? s_state.emulator_window->window() : nullptr; }
	bool IsEmbedded() { return s_state.parent != 0; }

	// clicar no jogo devolve o teclado a ele; dois cliques valem a tela cheia do app
	class Listener final : public ui::WindowListener, public ui::WindowInputListener
	{
	public:
		void OnLostFocus(ui::UISetupEvent& e) override { ReleaseKeys(); }
		void OnMouseDown(ui::MouseEvent& e) override
		{
			if (ui::Window* const window = GameWindow(); window && !window->HasFocus())
				window->Focus();
			if (e.button() != ui::MouseEvent::Button::kLeft || s_state.emulator_window->imgui_drawer()->IsAnyDialogOpen())
				return;
			const auto now = Clock_::now();
			if (now - s_state.last_click < std::chrono::milliseconds(450))
			{
				SendKey(11);
				s_state.last_click = {};
			}
			else
				s_state.last_click = now;
			e.set_handled(true);
		}
	};
	Listener& s_listener = *new Listener;

	// a janela aparece quando o jogo já tem imagem, o app já disse o lugar dela e o menu do app não está aberto
	void ShowIfReady()
	{
		if (!IsEmbedded() || !s_state.running_sent || !s_state.have_bounds || s_state.hidden)
			return;
		GameWindow()->PlaceEmbedded(s_state.bx, s_state.by, static_cast<u32>(s_state.bw), static_cast<u32>(s_state.bh));
		if (!s_state.shown)
		{
			s_state.shown = true;
			GameWindow()->ShowEmbedded(true);
		}
		GameWindow()->RequestPaint();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Comandos
	// ---------------------------------------------------------------------------------------------------------------
	void PauseThread()
	{
		std::unique_lock lock(s_state.pause_mutex);
		for (;;)
		{
			s_state.pause_wake.wait(lock, [] { return s_state.pause_wanted != s_state.pause_done; });
			const bool stop = s_state.pause_wanted;
			lock.unlock();
			if (stop)
				s_state.emulator->Pause();
			else
				s_state.emulator->Resume();
			lock.lock();
			s_state.pause_done = stop;
			// parar leva um instante: se a pessoa já mudou de ideia, avisar agora faria o app pausar de novo
			if (s_state.pause_wanted == stop)
			{
				lock.unlock();
				SendState(stop ? "paused" : "running");
				lock.lock();
			}
		}
	}

	void SetPaused(bool on)
	{
		if (s_state.paused == on)
			return;
		s_state.paused = on;
		ApplyInputs(); // solta tudo
		if (s_state.running_sent)
		{
			{
				std::lock_guard lock(s_state.pause_mutex);
				s_state.pause_wanted = on;
			}
			s_state.pause_wake.notify_all();
		}
	}

	void StopGame()
	{
		if (s_state.stopping.exchange(true))
			return;
		SendState("stopping");
		// os saves já estão no disco: o Xenia grava direto, sem guardar nada para o fim. O próprio Xenia também sai assim
		Quit(0);
	}

	void Screenshot()
	{
		constexpr std::string_view cmd = "screenshot";
		gpu::GraphicsSystem* const gpu = s_state.emulator->graphics_system();
		ui::Presenter* const presenter = gpu ? gpu->presenter() : nullptr;
		ui::RawImage image;
		if (!s_state.running_sent || !presenter || !presenter->CaptureGuestOutput(image))
		{
			SendError(cmd, "nenhum jogo aberto");
			return;
		}
		std::error_code ec;
		const std::filesystem::path dir = s_state.emulator->storage_root() / "capturas";
		std::filesystem::create_directories(dir, ec);
		char name[64];
		const std::time_t now = std::time(nullptr);
		std::strftime(name, sizeof(name), "Xbox360-%Y-%m-%d_%H-%M-%S", std::localtime(&now));
		std::filesystem::path path = dir / (std::string(name) + ".png");
		for (int i = 2; i < 20 && std::filesystem::exists(path, ec); i++)
			path = dir / (std::string(name) + "_" + std::to_string(i) + ".png");
		if (s_state.emulator_window->SaveImage(path, image))
			SendAck(cmd);
		else
			SendError(cmd, "não foi possível salvar a captura");
	}

	// leitura da memória do console para o placar dos torneios
	void Peek(u32 addr, int len)
	{
		uint32_t protect = 0;
		Memory* const memory = s_state.emulator->memory();
		const BaseHeap* const heap = memory->LookupHeap(addr);
		if (addr > 0xFFFFFFF0u || !heap || !const_cast<BaseHeap*>(heap)->QueryProtect(addr, &protect) || !(protect & kMemoryProtectRead) || (addr & 0xFFF) + static_cast<u32>(len) > 0x1000)
		{
			SendError("peek", "endereço fora da memória do console");
			return;
		}
		const uint8_t* const from = memory->TranslateVirtual<const uint8_t*>(addr);
		std::string hex;
		char b[9];
		for (int i = 0; i < len; i++)
		{
			std::snprintf(b, sizeof(b), "%02x", from[i]);
			hex += b;
		}
		std::snprintf(b, sizeof(b), "%08x", addr);
		Send(std::string("{\"ev\":\"mem\",\"addr\":\"") + b + "\",\"hex\":\"" + hex + "\"}");
	}

	std::optional<u32> ParseHex8(std::string_view s)
	{
		u32 v = 0;
		if (s.size() != 8)
			return std::nullopt;
		for (const char c : s)
		{
			const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
			if (digit < 0)
				return std::nullopt;
			v = v << 4 | static_cast<u32>(digit);
		}
		return v;
	}

	struct Setting
	{
		std::string_view key;
		int min, max;
		void (*apply)(int);
	};
	const Setting SETTINGS[] = {
		{"volume", 0, 100, [](int v) { apu::app_volume = static_cast<float>(v) / 100.0f; }},
		{"speed", 25, 400, [](int v) { Clock::set_guest_time_scalar(v / 100.0); }},
		{"aspect", 0, 1, [](int v) { cvars::present_letterbox = v == 0; }},
		{"filter", 0, 2, [](int v) { cvars::postprocess_scaling_and_sharpening = v == 1 ? "cas" : v == 2 ? "fsr" : "bilinear"; }},
		{"aa", 0, 2, [](int v) { cvars::postprocess_antialiasing = v == 1 ? "fxaa" : v == 2 ? "fxaa_extreme" : "none"; }},
		{"vibration", 0, 1, [](int v) { if (hid::InputSystem* const input = s_state.emulator->input_system(); input && input->GetVibrationCvar() != (v == 1)) input->ToggleVibration(); }},
		{"cursor", 0, 1, [](int v) { GameWindow()->SetCursorVisibility(v ? ui::Window::CursorVisibility::kVisible : ui::Window::CursorVisibility::kHidden); }},
	};

	void HandleCommand(const std::string& line)
	{
		const std::vector<std::string_view> w = SplitWords(line);
		if (w.empty())
			return;
		const std::string_view cmd = w[0];
		const size_t n = w.size();

		if (n == 1 && (cmd == "pause" || cmd == "resume"))
		{
			SendAck(cmd);
			SetPaused(cmd == "pause");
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
					GameWindow()->ShowEmbedded(false);
				}
			}
			else
				ShowIfReady();
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "ping")
		{
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "pads")
		{
			if (BuildControls())
				SendAck(cmd);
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
			remote.on = n == 7;
			remote.mask = *mask;
			remote.axis = axes;
			ApplyInputs();
		}
		else if (n == 1 && cmd == "screenshot")
		{
			Screenshot();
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
			if (IsEmbedded())
				GameWindow()->PlaceEmbedded(*x, *y, static_cast<u32>(*width), static_cast<u32>(*height));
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
			if (w[1] == "aspect" || w[1] == "filter" || w[1] == "aa")
			{
				s_state.emulator_window->ApplyDisplayConfigForCvars();
				GameWindow()->RequestPaint();
			}
			SendAck(cmd);
		}
		else if (n == 3 && cmd == "peek")
		{
			const auto addr = ParseHex8(w[1]);
			const auto len = ParseInt(w[2], 1, 16);
			if (!addr || !len)
				SendError(cmd, "endereço inválido");
			else if (!s_state.running_sent)
				SendError(cmd, "nenhum jogo aberto");
			else
				Peek(*addr, *len);
		}
		else
		{
			SendError(cmd, "comando desconhecido");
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
				// sair não espera a janela, que pode estar ocupada abrindo o jogo
				if (line == "stop")
				{
					SendAck("stop");
					StopGame();
				}
				std::lock_guard lock(s_state.queue_mutex);
				s_state.queue.push_back(std::move(line));
			}
			bad = bad || buffer.size() > MAX_LINE;
		}
		// o app fechou o canal (ou caiu): fecha o jogo
		s_state.connected.store(false, std::memory_order_release);
		XELOGI("AdvanceRetro: o canal com o app fechou; encerrando o jogo");
		StopGame();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Controles de verdade: cada um que chega ocupa o primeiro lugar livre
	// ---------------------------------------------------------------------------------------------------------------
	void OpenPad(SDL_JoystickID id)
	{
		for (const Pad& pad : s_in.pads)
		{
			if (pad.handle && pad.id == id)
				return;
		}
		for (Pad& pad : s_in.pads)
		{
			if (pad.handle)
				continue;
			if (SDL_Gamepad* const handle = SDL_OpenGamepad(id))
			{
				pad = {};
				pad.handle = handle;
				pad.id = id;
				ApplyInputs();
			}
			return;
		}
	}

	std::optional<size_t> FindPad(SDL_JoystickID id)
	{
		for (size_t i = 0; i < PLAYERS; i++)
		{
			if (s_in.pads[i].handle && s_in.pads[i].id == id)
				return i;
		}
		return std::nullopt;
	}

	void HandleEvent(const SDL_Event& event)
	{
		// na ordem de PAD_NAMES
		static constexpr int CODES[PAD_BUTTONS] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK,
			SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
		static constexpr size_t AXES[] = {AxisLX, AxisLY, AxisRX, AxisRY, AxisLT, AxisRT}; // na ordem do SDL
		switch (event.type)
		{
			case SDL_EVENT_GAMEPAD_ADDED:
				OpenPad(event.gdevice.which);
				return;
			case SDL_EVENT_GAMEPAD_REMOVED:
				if (const auto who = FindPad(event.gdevice.which))
				{
					SDL_CloseGamepad(s_in.pads[*who].handle);
					s_in.pads[*who] = {};
					s_rumbling[*who] = {};
					ApplyInputs();
				}
				return;
			case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
			case SDL_EVENT_GAMEPAD_BUTTON_UP:
			{
				if (event.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) // botão do meio (PS, Xbox): abre o menu do app
				{
					if (event.gbutton.down)
						SendEscape();
					return;
				}
				const auto who = FindPad(event.gbutton.which);
				for (size_t i = 0; who && i < PAD_BUTTONS; i++)
				{
					if (CODES[i] == event.gbutton.button)
						s_in.pads[*who].button[i] = event.gbutton.down;
				}
				ApplyInputs();
				return;
			}
			case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			{
				const auto who = FindPad(event.gaxis.which);
				if (!who || event.gaxis.axis >= std::size(AXES))
					return;
				const size_t axis = AXES[event.gaxis.axis];
				const double value = std::clamp(event.gaxis.value / 32767.0, -1.0, 1.0);
				s_in.pads[*who].axis[axis] = axis == AxisLY || axis == AxisRY ? -value : axis >= AxisLT ? std::max(0.0, value) : value;
				ApplyInputs();
				return;
			}
			default:
				return;
		}
	}

	void Rumble()
	{
		const auto now = Clock_::now();
		for (size_t i = 0; i < PLAYERS; i++)
		{
			uint16_t low = 0, high = 0;
			{
				std::lock_guard lock(s_out.mutex);
				if (!s_state.paused)
				{
					low = s_out.player[i].low;
					high = s_out.player[i].high;
				}
			}
			Rumbling& r = s_rumbling[i];
			if (!s_in.pads[i].handle || (r.low == low && r.high == high && (!(low | high) || now < r.until)))
				continue;
			r = {low, high, now + std::chrono::seconds(2)};
			SDL_RumbleGamepad(s_in.pads[i].handle, low, high, low | high ? 3000 : 0);
		}
	}

	// na thread da janela, umas 200 vezes por segundo
	void Tick()
	{
		SDL_Event event;
		while (SDL_PollEvent(&event))
			HandleEvent(event);
		for (;;)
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
		if (s_state.ended.load())
		{
			SendProgress("");
			SendState("stopping");
			Quit(s_state.failed.load() ? 1 : 0);
		}
		gpu::GraphicsSystem* const gpu = s_state.emulator->graphics_system();
		if (!gpu || !s_state.emulator->is_title_open())
			return;
		if (!s_state.running_sent && gpu->guest_swap_count() > 0)
		{
			s_state.running_sent = true;
			SendProgress("");
			SendState("running");
			ShowIfReady();
			if (std::exchange(s_state.paused, false))
				SetPaused(true);
		}
		const auto now = Clock_::now();
		if (s_state.running_sent && !s_state.paused && now - s_state.last_perf >= std::chrono::milliseconds(500))
		{
			s_state.last_perf = now;
			const std::string fps = JsonNumber(gpu->GetFramesPerSecond());
			Send("{\"ev\":\"perf\",\"fps\":" + fps + ",\"vps\":" + fps + ",\"speed\":" + JsonNumber(Clock::guest_time_scalar() * 100) + "}");
		}
		Rumble();
	}

	bool OnMessageBox(SimpleMessageBoxType type, std::string_view message)
	{
		XELOGE("AdvanceRetro: {}", message);
		if (type == SimpleMessageBoxType::Help)
			return true;
		const auto has = [&](std::string_view text) { return message.find(text) != std::string_view::npos; };
		Notice(has("graphics device was lost") ? "A placa de vídeo parou de responder, e o jogo fechou." : has("Exception encountered") || has("fatal error") ? "O emulador parou por um erro neste jogo." : message);
		return true;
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
		if (token.empty() || token.size() > 128 || !s_state.transport.Open(cvars::ar_ipc))
			return false;
		s_state.connected.store(true, std::memory_order_release);
		Send("{\"ev\":\"hello\",\"token\":" + JsonString(token) + ",\"emu\":\"xenia\",\"version\":" + JsonString("AR 1") + ",\"embedded\":" + (IsEmbedded() ? "true" : "false") + ",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");
		return true;
	}
}  // namespace

bool IsActive() { return s_state.active; }

bool Start()
{
	if (cvars::ar_ipc.empty())
	{
		xe::ShowSimpleMessageBox(SimpleMessageBoxType::Help, "Este programa é a parte de Xbox 360 do AdvanceRetro e só abre por ele.\n\nThis is the Xbox 360 part of AdvanceRetro, based on Xenia Canary (https://github.com/xenia-canary/xenia-canary). "
			"It is not an official version of Xenia, and can only be opened by the app.");
		return false;
	}
	char* end = nullptr;
	const unsigned long long parent = std::strtoull(cvars::ar_parent.c_str(), &end, 10);
	s_state.parent = !cvars::ar_parent.empty() && end && !*end ? parent : 0;
	if (!Connect())
	{
		std::fprintf(stderr, "AdvanceRetro: could not connect to the app\n");
		return false;
	}
	s_state.active = true;
	simple_message_box_hook = OnMessageBox;
	Send("{\"ev\":\"state\",\"state\":\"starting\",\"game\":\"\"}");
	SendProgress("opening");
	std::atexit(Finish);
	std::thread(ReaderThread).detach();
	ui::Window::app_parent = s_state.parent;
	ui::Window::app_key_hook = OnKey;
	return true;
}

void Attach(Emulator* emulator, EmulatorWindow* window, ui::WindowedAppContext& context)
{
	s_state.emulator = emulator;
	s_state.emulator_window = window;
	s_state.context = &context;
	GameWindow()->AddListener(&s_listener);
	GameWindow()->AddInputListener(&s_listener, EmulatorWindow::kZOrderEmulatorWindowInput + 1);
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
	if (!helper::sdl::SDLHelper::Prepare() || !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
		XELOGE("AdvanceRetro: sem controles ({})", SDL_GetError());
	BuildControls();
	std::thread(PauseThread).detach();
	std::thread([] {
		for (;;)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
			if (!s_state.tick_queued.exchange(true))
				s_state.context->CallInUIThread([] {
					s_state.tick_queued = false;
					Tick();
				});
		}
	}).detach();
}

std::unique_ptr<hid::InputDriver> CreateInputDriver(ui::Window* window, size_t z_order) { return std::make_unique<AppInputDriver>(window, z_order); }

bool PrepareProfile()
{
	if (!IsActive())
		return false;
	kernel::KernelState* const kernel = s_state.emulator->kernel_state();
	static constexpr std::pair<std::string_view, uint32_t> LANGUAGES[] = {{"en", 1}, {"ja", 2}, {"de", 3}, {"fr", 4}, {"es", 5}, {"it", 6}, {"ko", 7}, {"zh", 8}, {"pt", 9}};
	for (const auto& [code, number] : LANGUAGES)
	{
		if (code == cvars::ar_idioma)
		{
			const be<uint32_t> value = number;
			kernel->xconfig()->WriteSetting(kernel::XCONFIG_USER_CATEGORY, kernel::XCONFIG_USER_LANGUAGE, &value);
		}
	}
	kernel::xam::ProfileManager* const profiles = kernel->xam_state()->profile_manager();
	return profiles->GetAccountCount() || profiles->CreateProfile("Jogador", true, true);
}

void Preparing(bool on)
{
	if (IsActive() && !s_state.running_sent)
		SendProgress(on ? "shaders" : "opening");
}

void TitleEnded()
{
	if (IsActive())
		s_state.ended = true;
}

// não abriu: diz por quê e sai
void Fail(std::string_view message)
{
	if (!IsActive() || s_state.failed.exchange(true))
		return;
	XELOGE("AdvanceRetro: {}", message);
	if (!s_state.stopping.load())
		Notice(message);
	s_state.ended = true;
}

// "bye" e fim do canal, uma vez só
void Finish()
{
	if (s_state.finished.exchange(true))
		return;
	Send("{\"ev\":\"bye\"}");
	s_state.connected.store(false, std::memory_order_release);
}

}  // namespace advanceretro
}  // namespace app
}  // namespace xe
