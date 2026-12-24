// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do Dreamcast (veja AdvanceRetro.h). Escrito com ajuda de IA (AI-assisted).

#include "types.h"

#include "AdvanceRetro.h"
#include "audio/audiostream.h"
#include "cfg/cfg.h"
#include "cfg/option.h"
#include "emulator.h"
#include "hw/maple/maple_if.h"
#include "hw/pvr/Renderer_if.h"
#include "hw/sh4/sh4_mem.h"
#include "hw/sh4/sh4_sched.h"
#include "input/gamepad.h"
#include "input/gamepad_device.h"
#include "oslib/directory.h"
#include "oslib/oslib.h"
#include "stdclass.h"
#include "ui/gui.h"
#include "ui/mainui.h"
#include "version.h"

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
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <stb_image_write.h>

#include <SDL.h>
#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <SDL_syswm.h>
#else
#include <SDL_syswm.h>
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

namespace
{
	constexpr size_t MAX_LINE = 4096;
	constexpr int PROTOCOL_VERSION = 1; // do canal do Dreamcast (o "emu" do hello diz de quem é)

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
		std::string saves_dir;
		std::string video;
		unsigned long long parent = 0;
		bool requested = false;

		Transport transport;
		std::atomic_bool connected{false};
		std::atomic_bool finished{false}; // já mandou o "bye"
		std::atomic_bool ticking{false}; // o laço principal já está rodando
		std::atomic_bool channel_lost{false};
		std::atomic_bool stopping{false};
		std::atomic_int speed{100}; // 0: sem limite

		// comandos lidos do canal, esperando a thread principal
		std::mutex queue_mutex;
		std::deque<std::string> queue;

		// só a thread principal mexe daqui para baixo
		SDL_Window* window = nullptr;
		int bx = 0, by = 0, bw = 1, bh = 1; // lugar da janela: pixels físicos, relativos à área do app
		bool have_bounds = false;
		bool shown = false;
		bool hidden = false;
		bool hide_cursor = false;
		bool paused = false;
		bool drawn = false; // o jogo já mostrou o primeiro quadro
		bool running_sent = false;
		bool state_done = false; // o estado foi gravado ou aberto
		int steps = 0; // quadros que ainda rodam, mesmo em pausa (depois de abrir um estado salvo)
		int players = 1; // controles ligados no console
		Clock::time_point last_click{};
		std::map<std::string, int, std::less<>> settings; // o que o app pediu: vale de novo quando o jogo (re)começa

		Clock::time_point perf_at{};
		unsigned long long perf_cycles = 0;
		unsigned perf_frames = 0;
	};

	// nunca é destruído: as threads daqui podem estar no meio de alguma coisa quando o programa termina
	State_& s_state = *new State_;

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

	// o código do jogo, como está no disco ("MK-51035", "T1401N"). Alguns têm espaços: viram "_"
	std::string GameCode()
	{
		std::string code;
		for (const char c : settings.content.gameId)
			code.push_back((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ? c : '_');
		return code.size() > 32 ? std::string() : code;
	}

	void SendState(const char* state)
	{
		Send(std::string("{\"ev\":\"state\",\"state\":\"") + state + "\",\"game\":" + JsonString(GameCode()) + "}");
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

	std::optional<u32> ParseHex8(std::string_view s)
	{
		if (s.size() != 8)
			return std::nullopt;
		u32 v = 0;
		for (const char c : s)
		{
			v <<= 4;
			if (c >= '0' && c <= '9')
				v |= static_cast<u32>(c - '0');
			else if (c >= 'a' && c <= 'f')
				v |= static_cast<u32>(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F')
				v |= static_cast<u32>(c - 'A' + 10);
			else
				return std::nullopt;
		}
		return v;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Controles. O teclado chega pela janela do jogo; os controles de verdade, pelo SDL (Xbox, PlayStation, Switch Pro...); e quem
	// joga de longe, pelo canal. Tudo passa pela lista de ligações do app e vira os botões do Dreamcast. A configuração de
	// controles do Flycast não é usada nem mudada. Só a thread principal mexe aqui.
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
		SDL_GameController* handle = nullptr;
		SDL_JoystickID id = -1;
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
	struct Target
	{
		std::string_view name;
		u32 button; // 0: um lado da alavanca ou um gatilho
	};
	enum Analog : size_t { StickUp, StickDown, StickLeft, StickRight, TriggerL, TriggerR, ANALOGS };
	constexpr Target TARGETS[] = {
		{"Stick/Up", 0}, {"Stick/Down", 0}, {"Stick/Left", 0}, {"Stick/Right", 0}, {"L", 0}, {"R", 0}, // na ordem de "Analog"
		{"A", DC_BTN_A}, {"B", DC_BTN_B}, {"X", DC_BTN_X}, {"Y", DC_BTN_Y}, {"Start", DC_BTN_START}, {"Up", DC_DPAD_UP},
		{"Down", DC_DPAD_DOWN}, {"Left", DC_DPAD_LEFT}, {"Right", DC_DPAD_RIGHT},
	};
	constexpr size_t TARGET_COUNT = std::size(TARGETS);
	using Bindings = std::array<std::vector<Source>, TARGET_COUNT>;
	std::array<Bindings, PLAYERS>& s_bindings = *new std::array<Bindings, PLAYERS>;
	int s_min_players = 1;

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

	// junta tudo e entrega ao Dreamcast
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
			u32 buttons = ~0u; // apertado = 0
			for (size_t i = ANALOGS; i < TARGET_COUNT; i++)
				buttons &= value[i] > 0.4 ? ~TARGETS[i].button : ~0u;
			const double x = value[StickRight] - value[StickLeft], y = value[StickDown] - value[StickUp];
			// folga no meio (controle gasto não anda sozinho) e o curso todo até a borda. A alavanca do Dreamcast anda num círculo
			constexpr double DEADZONE = 0.12;
			const double size = std::sqrt(x * x + y * y);
			const double scale = size <= DEADZONE ? 0.0 : std::min(1.0, (size - DEADZONE) / (0.95 - DEADZONE)) / size;
			kcode[player] = buttons;
			joyx[player] = static_cast<s16>(std::lround(x * scale * 32767.0));
			joyy[player] = static_cast<s16>(std::lround(y * scale * 32767.0));
			lt[player] = static_cast<u16>(std::lround(std::min(1.0, value[TriggerL]) * 65535.0));
			rt[player] = static_cast<u16>(std::lround(std::min(1.0, value[TriggerR]) * 65535.0));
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

	// liga no console o que falta: controle, memory card (VMU) e, no segundo encaixe, a vibração. Quem já tem um segundo memory card
	// com o Flycast comum continua com ele. Um controle que sai não é desligado: muitos jogos param e reclamam
	bool PlugPorts()
	{
		bool changed = false;
		for (int i = 0; i < static_cast<int>(PLAYERS); i++)
		{
			if (i < s_state.players)
			{
				changed = changed || config::MapleMainDevices[i] != MDT_SegaController;
				const std::string port(1, static_cast<char>('A' + i));
				const MapleDeviceType second = file_exists(hostfs::getVmuPath(port + "2", false)) ? MDT_SegaVMU : MDT_PurupuruPack;
				config::MapleMainDevices[i].override(MDT_SegaController);
				config::MapleExpansionDevices[i][0].override(MDT_SegaVMU);
				config::MapleExpansionDevices[i][1].override(second);
				// e de novo quando o Flycast reler a configuração, a cada começo de jogo
				const std::string device = "device" + std::to_string(i + 1);
				config::setTransient("input", device, std::to_string(static_cast<int>(MDT_SegaController)));
				config::setTransient("input", device + ".1", std::to_string(static_cast<int>(MDT_SegaVMU)));
				config::setTransient("input", device + ".2", std::to_string(static_cast<int>(second)));
			}
		}
		return changed;
	}

	void UpdatePorts()
	{
		CountPlayers();
		if (gui_state == GuiState::Loading)
			return; // entra no começo do jogo
		if (!PlugPorts() || !emu.running())
			return;
		// com o jogo andando: o console vê o controle novo chegar, como na vida real
		try
		{
			emu.stop();
			maple_ReconnectDevices();
			emu.start();
		}
		catch (const FlycastException& e)
		{
			AdvanceRetro::GameStopped(e.what());
		}
	}

	// lê o arquivo de controles do app
	bool BuildControls()
	{
		if (s_state.controls_file.empty())
			return true;
		std::string text;
		FILE* const file = nowide::fopen(s_state.controls_file.c_str(), "rb");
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
			const auto player = part.size() >= 4 && part[0] == "dc" ? ParseInt(part[1], 1, static_cast<int>(PLAYERS)) : std::nullopt;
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
		SDL_SysWMinfo info;
		SDL_VERSION(&info.version);
		if (!SDL_GetWindowWMInfo(s_state.window, &info))
			return false;
		s_hwnd = info.info.win.window;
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
			ERROR_LOG(COMMON, "AdvanceRetro: a janela do jogo ficou sem imagem própria (erro %d)", static_cast<int>(GetLastError()));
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
		SDL_SysWMinfo info;
		SDL_VERSION(&info.version);
		if (!SDL_GetWindowWMInfo(s_state.window, &info) || info.subsystem != SDL_SYSWM_X11)
			return false;
		if (!s_display)
			s_display = XOpenDisplay(nullptr);
		s_xwindow = info.info.x11.window;
		return s_display != nullptr;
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
		if (!s_state.window || !AdvanceRetro::IsEmbedded() || !s_state.running_sent || !s_state.have_bounds || s_state.hidden)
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
	// Pausa, saída e estados salvos. Tudo na thread principal; o jogo roda em outra, que o "stop" do Flycast faz parar
	// ---------------------------------------------------------------------------------------------------------------
	void StopGame()
	{
		if (s_state.stopping.exchange(true))
			return;
		SendState("stopping");
		// se a saída travar, não deixa um programa invisível aberto atrás do app
		std::thread([] {
			std::this_thread::sleep_for(std::chrono::seconds(10));
			Finish();
			std::_Exit(0);
		}).detach();
		if (gui_state == GuiState::Loading)
			gui_cancel_load();
		else
			emu.unloadGame(); // grava os memory cards
		AdvanceRetro::End(0);
	}

	// faz alguma coisa com o jogo parado e volta a como estava
	template <typename F>
	void WhileStopped(F&& work)
	{
		const bool was_running = emu.running();
		try
		{
			if (was_running)
				emu.stop();
			work();
			if (was_running)
				emu.start();
		}
		catch (const FlycastException& e)
		{
			AdvanceRetro::GameStopped(e.what());
		}
	}

	void Halt()
	{
		try
		{
			emu.stop();
			gui_setState(GuiState::Pause);
		}
		catch (const FlycastException& e)
		{
			AdvanceRetro::GameStopped(e.what());
		}
	}

	void Go()
	{
		gui_setState(GuiState::Closed);
		emu.start();
	}

	void Pause()
	{
		if (!std::exchange(s_state.paused, true))
			ApplyInputs(); // solta tudo
		if (gui_state == GuiState::Closed)
			Halt();
		if (s_state.running_sent)
			SendState("paused");
	}

	void Resume()
	{
		s_state.steps = 0;
		settings.aica.muteAudio = false;
		if (std::exchange(s_state.paused, false))
			ApplyInputs();
		if (gui_state == GuiState::Pause)
			Go();
		if (s_state.running_sent)
			SendState("running");
	}

	void AppendBytes(void* context, void* data, int size)
	{
		const u8* const bytes = static_cast<const u8*>(data);
		static_cast<std::vector<u8>*>(context)->insert(static_cast<std::vector<u8>*>(context)->end(), bytes, bytes + size);
	}

	// a imagem do jogo, sem nada por cima. largura 0: a do jogo
	std::vector<u8> Picture(int width)
	{
		std::vector<u8> raw, png;
		int height = 0;
		if (!renderer || !renderer->GetLastFrame(raw, width, height) || raw.empty())
			return png;
		stbi_flip_vertically_on_write(0);
		stbi_write_png_to_func(AppendBytes, &png, width, height, 3, raw.data(), 0);
		return png;
	}

	// a miniatura vai dentro do próprio estado, como no Flycast comum
	void SaveSlot(int slot)
	{
		WhileStopped([slot] {
			const std::vector<u8> png = Picture(640);
			s_state.state_done = false;
			dc_savestate(slot - 1, png.empty() ? nullptr : png.data(), static_cast<u32>(png.size()));
		});
		if (s_state.state_done)
			Send("{\"ev\":\"saved\",\"slot\":" + std::to_string(slot) + "}");
		else
			SendError("savestate", "não foi possível salvar o estado");
	}

	void LoadSlot(int slot)
	{
		WhileStopped([slot] {
			s_state.state_done = false;
			dc_loadstate(slot - 1);
		});
		if (!s_state.state_done)
		{
			SendError("loadstate", "este estado salvo não abriu: ele é de outra versão do emulador ou está estragado");
			return;
		}
		if (s_state.paused && !emu.running() && !s_state.stopping)
		{
			// mostra a imagem do estado que abriu: uns quadros, sem som
			settings.aica.muteAudio = true;
			s_state.steps = 4;
			Go();
		}
		Send("{\"ev\":\"loaded\"}");
	}

	void TakeScreenshot()
	{
		std::vector<u8> png;
		WhileStopped([&png] { png = Picture(0); });
		char name[64];
		const std::time_t now = std::time(nullptr);
		std::strftime(name, sizeof(name), "Dreamcast-%Y-%m-%d_%H-%M-%S", std::localtime(&now));
		const std::string dir = get_writable_data_path("capturas");
		flycast::mkdir(dir.c_str(), 0755);
		std::string path = dir + "/" + name + ".png";
		for (int i = 2; i < 20 && file_exists(path); i++)
			path = dir + "/" + name + "_" + std::to_string(i) + ".png";
		FILE* const file = png.empty() ? nullptr : nowide::fopen(path.c_str(), "wb");
		const bool ok = file && std::fwrite(png.data(), 1, png.size(), file) == png.size();
		if (file)
			std::fclose(file);
		if (ok)
			SendAck("screenshot");
		else
			SendError("screenshot", "não foi possível salvar a captura");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Ajustes que mudam com o jogo aberto. Nada é gravado na configuração do Flycast: quem lembra é o app
	// ---------------------------------------------------------------------------------------------------------------
	struct Setting
	{
		std::string_view key;
		int min, max;
		void (*apply)(int);
	};

	RenderType Renderer3D(bool exact)
	{
#ifdef _WIN32
		if (s_state.video != "vulkan" && s_state.video != "opengl")
			return exact ? RenderType::DirectX11_OIT : RenderType::DirectX11;
#endif
		if (s_state.video == "opengl")
			return exact ? RenderType::OpenGL_OIT : RenderType::OpenGL;
		return exact ? RenderType::Vulkan_OIT : RenderType::Vulkan;
	}

	const Setting SETTINGS[] = {
		{"scale", 1, 8, [](int v) { config::RenderResolution.override(480 * v); }},
		{"vsync", 0, 1, [](int v) { config::VSync.override(v != 0); }},
		{"show_fps", 0, 1, [](int v) { config::ShowFPS.override(v != 0); }},
		{"speed", 0, 400, [](int v) {
			s_state.speed = v;
			settings.input.fastForwardMode = v != 100; // sem o som mandando no tempo: quem segura é o VBlank
		}},
		{"volume", 0, 100, [](int v) {
			config::AudioVolume.override(v);
			config::AudioVolume.logarithmic_volume_scale = v / 100.0f; // como nos outros consoles do app: 50 é a metade
		}},
		{"aspect", 0, 2, [](int v) {
			config::Widescreen.override(v == 1);
			config::ScreenStretching.override(v == 2 ? 133 : 100);
		}},
		{"texture", 1, 4, [](int v) { config::TextureUpscale.override(v); }},
		{"exact", 0, 1, [](int v) { config::RendererType.override(Renderer3D(v != 0)); }},
		{"cursor", 0, 1, [](int v) {
			s_state.hide_cursor = v == 0;
			ApplyCursor();
		}},
	};

	// o Flycast refaz os ajustes dele a cada começo de jogo (e pode ler uma configuração só daquele jogo): os do app vêm por cima
	void ApplySettings()
	{
		for (const Setting& setting : SETTINGS)
		{
			if (const auto it = s_state.settings.find(setting.key); it != s_state.settings.end())
				setting.apply(it->second);
		}
	}

	// leitura da memória do console para o placar dos torneios: só a memória dos jogos (16 MB)
	void Peek(u32 addr, int len)
	{
		const u32 offset = addr - 0x8C000000u;
		if (addr < 0x8C000000u || offset + static_cast<u32>(len) > 0x01000000u)
		{
			SendError("peek", "endereço fora da memória do console");
			return;
		}
		if (!s_state.running_sent)
		{
			SendError("peek", "nenhum jogo aberto");
			return;
		}
		std::string hex;
		char b[9];
		for (int i = 0; i < len; i++)
		{
			std::snprintf(b, sizeof(b), "%02x", mem_b[offset + static_cast<u32>(i)]);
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
		const bool playing = s_state.running_sent && gui_state != GuiState::Loading;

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
			// desliga e liga: o disco é aberto de novo e os memory cards são gravados antes
			const std::string path = settings.content.path;
			settings.aica.muteAudio = false;
			s_state.steps = 0;
			gui_start_game(path);
			SendAck(cmd);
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
			const size_t who = static_cast<size_t>(*player - 1);
			Remote& remote = s_in.remotes[who];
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
			if (s_state.window && AdvanceRetro::IsEmbedded())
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
			s_state.settings.insert_or_assign(std::string(w[1]), *value);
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
			else if (!file_exists(hostfs::getSavestatePath(*slot - 1, false)))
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
			WARN_LOG(COMMON, "AdvanceRetro: o canal com o app fechou; encerrando o jogo");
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


	// a cada segundo: quadros por segundo e velocidade (100 = a do console)
	void ReportPerf()
	{
		const auto now = Clock::now();
		const double seconds = std::chrono::duration<double>(now - s_state.perf_at).count();
		if (seconds < 1.0)
			return;
		const unsigned long long cycles = sh4_sched_now64();
		const bool counts = seconds < 1.5 && cycles > s_state.perf_cycles && s_state.running_sent && !s_state.paused && gui_state == GuiState::Closed;
		const double speed = static_cast<double>(cycles - s_state.perf_cycles) / static_cast<double>(SH4_MAIN_CLOCK) / seconds;
		if (counts)
			Send("{\"ev\":\"perf\",\"fps\":" + JsonNumber(s_state.perf_frames / seconds) + ",\"vps\":" + JsonNumber(speed * 60.0) +
				",\"speed\":" + JsonNumber(speed * 100.0) + "}");
		s_state.perf_at = now;
		s_state.perf_cycles = cycles;
		s_state.perf_frames = 0;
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
		Send("{\"ev\":\"hello\",\"token\":" + JsonString(token) + ",\"emu\":\"flycast\",\"version\":" + JsonString(Shorten(GIT_VERSION, 60)) +
			",\"embedded\":" + (AdvanceRetro::IsEmbedded() ? "true" : "false") + ",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");
		return true;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Controles de verdade: cada um que chega ocupa o primeiro lugar livre
	// ---------------------------------------------------------------------------------------------------------------
	void OpenPad(int index)
	{
		const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
		for (const Pad& pad : s_in.pads)
		{
			if (pad.handle && pad.id == id)
				return;
		}
		for (Pad& pad : s_in.pads)
		{
			if (pad.handle)
				continue;
			if (SDL_GameController* const handle = SDL_GameControllerOpen(index))
			{
				pad = {};
				pad.handle = handle;
				pad.id = id;
				UpdatePorts();
			}
			return;
		}
	}

	Pad* FindPad(SDL_JoystickID id)
	{
		for (Pad& pad : s_in.pads)
		{
			if (pad.handle && pad.id == id)
				return &pad;
		}
		return nullptr;
	}

	void PadButton(const SDL_ControllerButtonEvent& event)
	{
		// na ordem de PAD_NAMES
		static constexpr int CODES[PAD_BUTTONS] = {SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
			SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK,
			SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
			SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT};
		const bool down = event.type == SDL_CONTROLLERBUTTONDOWN;
		if (event.button == SDL_CONTROLLER_BUTTON_GUIDE) // botão do meio (PS, Xbox): abre o menu do app
		{
			if (down)
				SendEscape();
			return;
		}
		Pad* const pad = FindPad(event.which);
		for (size_t i = 0; pad && i < PAD_BUTTONS; i++)
		{
			if (CODES[i] == event.button)
				pad->button[i] = down;
		}
		ApplyInputs();
	}

	void PadMove(const SDL_ControllerAxisEvent& event)
	{
		Pad* const pad = FindPad(event.which);
		if (!pad)
			return;
		const double value = std::clamp(event.value / 32767.0, -1.0, 1.0);
		switch (event.axis)
		{
			case SDL_CONTROLLER_AXIS_LEFTX: pad->axis[AxisLX] = value; break;
			case SDL_CONTROLLER_AXIS_LEFTY: pad->axis[AxisLY] = -value; break;
			case SDL_CONTROLLER_AXIS_RIGHTX: pad->axis[AxisRX] = value; break;
			case SDL_CONTROLLER_AXIS_RIGHTY: pad->axis[AxisRY] = -value; break;
			case SDL_CONTROLLER_AXIS_TRIGGERLEFT: pad->axis[AxisLT] = std::max(0.0, value); break;
			case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: pad->axis[AxisRT] = std::max(0.0, value); break;
			default: return;
		}
		ApplyInputs();
	}
}  // namespace

void AdvanceRetro::Start(int& argc, char** argv)
{
	int kept = 0;
	for (int i = 0; i < argc; i++)
	{
		const std::string_view arg = argv[i];
		std::string* const value = arg == "--ar-ipc" ? &s_state.address : arg == "--ar-controles" ? &s_state.controls_file :
			arg == "--ar-video" ? &s_state.video : arg == "--ar-saves" ? &s_state.saves_dir : nullptr;
		if (i > 0 && value && i + 1 < argc)
		{
			*value = argv[++i];
		}
		else if (i > 0 && arg == "--ar-parent" && i + 1 < argc)
		{
			char* end = nullptr;
			const unsigned long long handle = std::strtoull(argv[++i], &end, 10);
			s_state.parent = end && !*end ? handle : 0;
		}
		else
		{
			argv[kept++] = argv[i];
		}
	}
	argc = kept;
	if (s_state.address.empty())
		return;
	s_state.requested = true;
	if (!Connect())
	{
		std::fprintf(stderr, "AdvanceRetro: could not connect to the app\n");
		s_state.requested = false;
		return;
	}
	Send("{\"ev\":\"state\",\"state\":\"starting\",\"game\":\"\"}");
	Send("{\"ev\":\"progress\",\"text\":\"opening\",\"done\":0,\"total\":0}");
	std::thread(ReaderThread).detach();
	std::atexit(Finish);
}

bool AdvanceRetro::IsActive() { return s_state.requested; }
bool AdvanceRetro::IsEmbedded() { return s_state.requested && s_state.parent != 0; }

// o que o modo integrado precisa por cima da configuração da pessoa. São valores de passagem: o Flycast não os grava, e o
// config::saveFile não escreve nada enquanto o app estiver no comando
void AdvanceRetro::Configure()
{
	if (!IsActive())
		return;
	static constexpr const char* FORCED[][3] = {
		{"window", "fullscreen", "no"}, {"window", "maximized", "no"}, {"window", "left", "80"}, {"window", "top", "80"},
		{"window", "width", "640"}, {"window", "height", "480"},
		{"config", "rend.ThreadedRendering", "yes"}, // o jogo numa thread e a janela na outra
		{"config", "rend.FloatVMUs", "no"}, {"config", "rend.WidescreenGameHacks", "no"}, {"config", "rend.Rotate90", "no"},
		{"config", "Dreamcast.AutoLoadState", "no"}, {"config", "Dreamcast.AutoSaveState", "no"},
		{"config", "FetchBoxart", "no"}, {"config", "UploadCrashLogs", "no"}, {"config", "DiscordPresence", "no"}, // isso é do app
		{"config", "Debug.GDBEnabled", "no"}, {"config", "Debug.SerialConsoleEnabled", "no"},
		{"config", "Profiler.Enabled", "no"}, {"input", "RawInput", "no"},
		{"network", "GGPO", "no"}, {"network", "Enable", "no"}, {"network", "BattleCable", "no"}, {"network", "Stats", "no"},
	};
	for (const auto& [section, key, value] : FORCED)
		config::setTransient(section, key, value);
	config::setTransient("config", "pvr.rend", std::to_string(static_cast<int>(Renderer3D(false))));
	if (!s_state.saves_dir.empty())
		config::setTransient("config", "Dreamcast.VMUPath", s_state.saves_dir);
	SDL_SetHint(SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4, "1");
	SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
	BuildControls();
	CountPlayers();
	PlugPorts();
}

void AdvanceRetro::AttachWindow(SDL_Window* window)
{
	if (!IsActive())
		return;
	s_state.window = window;
	s_state.shown = false;
	const bool found = FindNative();
	if (IsEmbedded() && (!found || !EmbedWindow()))
	{
		ERROR_LOG(COMMON, "AdvanceRetro: a janela do app não aceitou a do jogo; ele abre na janela do Flycast");
		s_state.parent = 0;
		SDL_ShowWindow(window);
	}
	ShowIfReady(); // a placa de vídeo pode ter pedido uma janela nova com o jogo aberto
}

bool AdvanceRetro::HandleEvent(const SDL_Event* pointer)
{
	if (!IsActive())
		return false;
	const SDL_Event& event = *pointer;
	switch (event.type)
	{
#ifndef _WIN32
		case SDL_KEYDOWN:
		case SDL_KEYUP:
		{
			const bool down = event.type == SDL_KEYDOWN;
			const SDL_Keycode code = event.key.keysym.sym;
			if (event.key.repeat)
				return true;
			if (code == SDLK_ESCAPE || (code >= SDLK_F1 && code <= SDLK_F12))
			{
				if (down && code == SDLK_ESCAPE)
					SendEscape();
				else if (down)
					SendKey(static_cast<int>(code - SDLK_F1) + 1);
				return true;
			}
			SetKey(static_cast<unsigned long long>(code), down);
			return true;
		}
		case SDL_MOUSEBUTTONDOWN:
			Click(event.button.button == SDL_BUTTON_LEFT);
			return true;
#else
		case SDL_KEYDOWN:
		case SDL_KEYUP:
		case SDL_MOUSEBUTTONDOWN:
			return true; // chegam pela janela (WindowProc)
#endif
		case SDL_CONTROLLERDEVICEADDED:
			OpenPad(event.cdevice.which);
			return true;
		case SDL_CONTROLLERDEVICEREMOVED:
			if (Pad* const pad = FindPad(event.cdevice.which))
			{
				SDL_GameControllerClose(pad->handle);
				*pad = {};
				ApplyInputs();
			}
			return true;
		case SDL_CONTROLLERBUTTONDOWN:
		case SDL_CONTROLLERBUTTONUP:
			PadButton(event.cbutton);
			return true;
		case SDL_CONTROLLERAXISMOTION:
			PadMove(event.caxis);
			return true;
		case SDL_QUIT:
			if (!s_state.stopping)
				SendKey(10); // quem decide é o app
			return true;
		case SDL_WINDOWEVENT:
			if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
				ReleaseKeys();
			return event.window.event != SDL_WINDOWEVENT_SIZE_CHANGED;
		case SDL_JOYDEVICEADDED: // o Flycast ainda cuida da vibração
		case SDL_JOYDEVICEREMOVED:
			return false;
		default:
			return true; // o resto (mouse, texto, arquivos soltos na janela, botões repetidos) não é do jogo
	}
}

bool AdvanceRetro::Booted()
{
	if (!IsActive())
		return true;
	ApplySettings();
	ApplyInputs();
	return !s_state.paused;
}

void AdvanceRetro::Flipped()
{
	if (!IsActive())
		return;
	s_state.drawn = true;
	s_state.perf_frames++;
	if (s_state.steps > 0 && --s_state.steps == 0 && s_state.paused)
	{
		Halt();
		settings.aica.muteAudio = false;
	}
}

void AdvanceRetro::Tick()
{
	if (!IsActive() || s_state.stopping)
		return;
	if (!s_state.ticking.exchange(true))
		SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER); // os controles já ligados chegam como eventos
	DrainCommands();
	if (s_state.stopping)
		return;
	if (s_state.drawn && !s_state.running_sent)
	{
		s_state.running_sent = true;
		Send("{\"ev\":\"progress\",\"text\":\"\",\"done\":0,\"total\":0}");
		SendState("running");
		ShowIfReady();
		if (s_state.paused)
			SendState("paused");
	}
	ReportPerf();
}

void AdvanceRetro::VBlank()
{
	const int speed = s_state.speed.load(std::memory_order_relaxed);
	if (!IsActive() || speed == 0)
		return;
	// na velocidade normal quem marca o tempo é o som, que corre um pouco à frente para encher a reserva dele. Sem saída de som no PC,
	// ninguém marcaria: aí a folga acaba e quem segura é isto aqui
	const double slack = speed == 100 ? 0.1 : 0.0;
	// só a thread do console chama
	static Clock::time_point start{};
	static unsigned long long start_cycles = 0;
	static int start_speed = -1;
	const unsigned long long cycles = sh4_sched_now64();
	const auto now = Clock::now();
	const double due = static_cast<double>(cycles - start_cycles) / static_cast<double>(SH4_MAIN_CLOCK) * 100.0 / speed;
	const double late = std::chrono::duration<double>(now - start).count() - due;
	// começo, volta da pausa, estado aberto, ou um PC que não dá conta: conta de novo a partir daqui
	if (speed != start_speed || cycles < start_cycles || late > 0.1 || late < -0.1 - slack)
	{
		start = now;
		start_cycles = cycles;
		start_speed = speed;
		return;
	}
	if (late < -slack)
		std::this_thread::sleep_for(std::chrono::duration<double>(-slack - late));
}

void AdvanceRetro::StateDone() { s_state.state_done = true; }

bool AdvanceRetro::NoSoundCard()
{
#ifdef _WIN32
	return IsActive() && waveOutGetNumDevs() == 0;
#else
	return false;
#endif
}

bool AdvanceRetro::GameStopped(const std::string& message)
{
	if (!IsActive())
		return false;
	std::fprintf(stderr, "Flycast: %s\n", message.c_str());
	if (!s_state.stopping)
		Notice(s_state.running_sent ? "O jogo parou por um erro do emulador. Abra de novo e volte a um estado salvo." :
			"Este jogo não abriu: o arquivo está incompleto ou não é um jogo de Dreamcast.");
	StopGame();
	return true;
}

bool AdvanceRetro::GraphicsFailed(const std::string& message)
{
	if (!IsActive())
		return false;
	std::fprintf(stderr, "Flycast: %s\n", message.c_str());
	Notice("A placa de vídeo não conseguiu abrir o jogo. Atualize o programa da placa de vídeo e tente de novo.");
	End(1);
	return true;
}

void AdvanceRetro::End(int code)
{
	if (!IsActive())
		return;
	Finish();
	std::fflush(nullptr);
	std::_Exit(code);
}
