// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do PSP (veja AdvanceRetro.h). Escrito com ajuda de IA (AI-assisted).

#include "ppsspp_config.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

#include "Common/CommonTypes.h"
#include "Common/File/FileUtil.h"
#include "Common/Input/InputState.h"
#include "Common/Input/KeyCodes.h"
#include "Common/Log.h"
#include "Common/System/Display.h"
#include "Common/System/OSD.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Common/UI/Screen.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/Core.h"
#include "Core/CoreParameter.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HW/Display.h"
#include "Core/MemMap.h"
#include "Core/SaveState.h"
#include "Core/Screenshot.h"
#include "Core/System.h"
#include "UI/AdvanceRetro.h"

#ifdef _WIN32
#include "Common/CommonWindows.h"
#include <windowsx.h>
#include <dbt.h>
#include "Common/Data/Encoding/Utf8.h"
#else
#define Screen X11Screen // o "Screen" do PPSSPP é outra coisa
#include <SDL.h>
#include <SDL_syswm.h>
#undef Screen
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

extern const char* PPSSPP_GIT_VERSION;

namespace
{
	constexpr size_t MAX_LINE = 4096;
	constexpr int PROTOCOL_VERSION = 1; // do canal do PSP (o "emu" do hello diz de quem é)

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
		std::string video;
		unsigned long long parent = 0;
		bool started = false; // já leu a linha de comando
		bool requested = false;

		Transport transport;
		std::atomic_bool connected{false};
		std::atomic_bool finished{false}; // já mandou o "bye"
		std::atomic_bool drawn{false}; // o jogo já mostrou o primeiro quadro
		std::atomic_bool ticking{false}; // o laço principal já está rodando
		std::atomic_bool channel_lost{false};
		std::atomic_bool paused{false};
		std::atomic_bool hidden{false};
		std::atomic_bool hide_cursor{false};
		std::atomic_bool boot_failed{false};

		// comandos lidos do canal, esperando a thread do jogo
		std::mutex queue_mutex;
		std::deque<std::string> queue;

		// lugar da janela: pixels físicos, relativos à área do app. A thread do jogo escreve e a da janela lê
		std::atomic_int bx{0}, by{0}, bw{1}, bh{1};
		void* display = nullptr;
		void* window = nullptr;

		// só a thread do jogo mexe daqui para baixo
		std::atomic_bool stopping{false};
		bool shown = false;
		bool have_bounds = false;
		bool running_sent = false;
		bool crashed = false; // o jogo travou e o app já sabe
		std::atomic_int steps{0}; // quadros que ainda rodam, mesmo em pausa (depois de abrir um estado salvo)
		Clock::time_point last_click{};
		std::map<std::string, int, std::less<>> settings; // o que o app pediu: vale de novo quando o jogo (re)começa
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

	void SendState(const char* state)
	{
		// só o código do jogo (ex.: ULUS10041); qualquer outra coisa vai vazia
		std::string id = PSP_GetBootState() == BootState::Complete ? g_paramSFO.GetDiscID() : std::string();
		if (id.size() != 9 || !std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }))
			id.clear();
		Send(std::string("{\"ev\":\"state\",\"state\":\"") + state + "\",\"game\":" + JsonString(id) + "}");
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
	// Controles. O teclado chega pela janela do jogo; os controles de verdade (XInput, DirectInput, PlayStation, Switch Pro)
	// chegam pelo PPSSPP; e quem joga de longe, pelo canal. Tudo passa pela lista de ligações do app e vira os botões do PSP. A
	// configuração de controles do PPSSPP não é usada nem mudada. O PSP é de um jogador só: todos mexem no mesmo controle.
	// ---------------------------------------------------------------------------------------------------------------
	constexpr size_t REMOTES = 4, PADS = 14;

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

	struct Inputs
	{
		std::array<std::atomic_bool, KEY_COUNT> keys{};
		std::array<std::array<std::atomic_bool, PAD_BUTTONS>, PADS> pad{};
		std::array<std::array<std::atomic<float>, PAD_AXES>, PADS> pad_axis{}; // nos verticais, + é para cima
		std::array<std::atomic<int>, REMOTES> remote{};
		std::array<std::array<std::atomic<int>, 4>, REMOTES> remote_axis{}; // 0..255, com o 0 em cima e à esquerda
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
		u32 button; // 0: um lado da alavanca
	};
	enum Side : size_t { SideUp, SideDown, SideLeft, SideRight, SIDES };
	constexpr Target TARGETS[] = {
		{"Stick/Up", 0}, {"Stick/Down", 0}, {"Stick/Left", 0}, {"Stick/Right", 0}, // na ordem de "Side"
		{"Cross", CTRL_CROSS}, {"Circle", CTRL_CIRCLE}, {"Square", CTRL_SQUARE}, {"Triangle", CTRL_TRIANGLE}, {"L", CTRL_LTRIGGER},
		{"R", CTRL_RTRIGGER}, {"Start", CTRL_START}, {"Select", CTRL_SELECT}, {"Up", CTRL_UP}, {"Down", CTRL_DOWN}, {"Left", CTRL_LEFT},
		{"Right", CTRL_RIGHT},
	};
	constexpr size_t TARGET_COUNT = std::size(TARGETS);

	std::mutex& s_controls_mutex = *new std::mutex; // vale para as ligações e para a hora de mandar os botões ao jogo
	std::array<std::vector<Source>, TARGET_COUNT>& s_bindings = *new std::array<std::vector<Source>, TARGET_COUNT>;

	double SideValue(double axis, size_t side) { return std::max(0.0, side % 2 ? axis : -axis); }

	double Read(const Source& source)
	{
		double v = 0.0;
		switch (source.kind)
		{
			case Kind::Key:
				return s_in.keys[source.index].load(std::memory_order_relaxed) ? 1.0 : 0.0;
			case Kind::PadButton:
				for (const auto& pad : s_in.pad)
					v = std::max(v, pad[source.index].load(std::memory_order_relaxed) ? 1.0 : 0.0);
				return v;
			case Kind::PadSide:
				for (const auto& pad : s_in.pad_axis)
					v = std::max(v, source.index >= 8 ? static_cast<double>(pad[AxisLT + source.index - 8].load(std::memory_order_relaxed)) :
						SideValue(pad[source.index / 2].load(std::memory_order_relaxed), source.index));
				return v;
			case Kind::RemoteButton:
				for (const auto& mask : s_in.remote)
					v = std::max(v, (mask.load(std::memory_order_relaxed) >> source.index) & 1 ? 1.0 : 0.0);
				return v;
			case Kind::RemoteSide:
				for (const auto& axes : s_in.remote_axis)
				{
					const double axis = (axes[source.index / 2].load(std::memory_order_relaxed) - 128) / 127.0;
					v = std::max(v, SideValue((source.index / 2) % 2 ? -axis : axis, source.index));
				}
				return v;
		}
		return v;
	}

	// junta tudo e entrega ao PSP
	void ApplyInputs()
	{
		std::lock_guard lock(s_controls_mutex);
		const bool playing = !s_state.paused.load() && !s_state.stopping.load();
		std::array<double, TARGET_COUNT> value{};
		if (playing)
		{
			for (size_t i = 0; i < TARGET_COUNT; i++)
			{
				for (const Source& source : s_bindings[i])
					value[i] = std::max(value[i], Read(source));
			}
		}
		u32 buttons = 0;
		for (size_t i = SIDES; i < TARGET_COUNT; i++)
			buttons |= value[i] > 0.4 ? TARGETS[i].button : 0;
		double x = value[SideRight] - value[SideLeft], y = value[SideUp] - value[SideDown];
		// folga no meio (controle gasto não anda sozinho) e o curso todo até a borda. A alavanca do PSP anda num círculo
		constexpr double DEADZONE = 0.15;
		const double size = std::sqrt(x * x + y * y);
		const double scale = size <= DEADZONE ? 0.0 : std::min(1.0, (size - DEADZONE) / (0.95 - DEADZONE)) / size;
		__CtrlUpdateButtons(buttons, CTRL_MASK_USER & ~buttons);
		__CtrlSetAnalogXY(CTRL_STICK_LEFT, static_cast<float>(x * scale), static_cast<float>(y * scale));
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

	// lê o arquivo de controles do app
	bool BuildControls()
	{
		std::string text;
		if (s_state.controls_file.empty() || !File::ReadTextFileToString(Path(s_state.controls_file), &text))
			return s_state.controls_file.empty();
		std::array<std::vector<Source>, TARGET_COUNT> bindings;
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
			if (part.size() < 3 || part[0] != "psp")
				continue;
			for (size_t i = 0; i < TARGET_COUNT; i++)
			{
				for (size_t p = 2; TARGETS[i].name == part[1] && p < part.size(); p++)
				{
					if (const auto source = ParseSource(part[p]))
						bindings[i].push_back(*source);
				}
			}
		}
		{
			std::lock_guard lock(s_controls_mutex);
			s_bindings = std::move(bindings);
		}
		ApplyInputs();
		return true;
	}

	void ReleaseKeys()
	{
		for (auto& key : s_in.keys)
			key.store(false);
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
				s_in.keys[i].store(down);
		}
		ApplyInputs();
	}

	// controle de verdade → lugar dele nas listas
	std::optional<size_t> PadSlot(InputDeviceID device)
	{
		if (device >= DEVICE_ID_XINPUT_0 && device <= DEVICE_ID_XINPUT_3)
			return static_cast<size_t>(device - DEVICE_ID_XINPUT_0);
		if (device >= DEVICE_ID_PAD_0 && device <= DEVICE_ID_PAD_9)
			return static_cast<size_t>(device - DEVICE_ID_PAD_0) + 4;
		return std::nullopt;
	}

	// o botão, com o nome do PPSSPP → posição em PAD_NAMES
	std::optional<size_t> PadButton(int code)
	{
		enum { S, E, W, N, Back, Start, L3, R3, LB, RB, Up, Down, Left, Right };
		static constexpr std::pair<int, int> CODES[] = {
			{NKCODE_DPAD_UP, Up}, {NKCODE_DPAD_DOWN, Down}, {NKCODE_DPAD_LEFT, Left}, {NKCODE_DPAD_RIGHT, Right},
			// XInput (Xbox)
			{NKCODE_BUTTON_A, S}, {NKCODE_BUTTON_B, E}, {NKCODE_BUTTON_X, W}, {NKCODE_BUTTON_Y, N}, {NKCODE_BUTTON_SELECT, Back},
			{NKCODE_BUTTON_START, Start}, {NKCODE_BUTTON_THUMBL, L3}, {NKCODE_BUTTON_THUMBR, R3}, {NKCODE_BUTTON_L1, LB}, {NKCODE_BUTTON_R1, RB},
			// os outros: PlayStation e Switch Pro usam 7 e 8 em cima; os comuns, 5 e 6 (e 7 e 8 são os de baixo). No PSP só há um L e um R
			{NKCODE_BUTTON_1, N}, {NKCODE_BUTTON_2, S}, {NKCODE_BUTTON_3, E}, {NKCODE_BUTTON_4, W}, {NKCODE_BUTTON_5, LB}, {NKCODE_BUTTON_6, RB},
			{NKCODE_BUTTON_7, LB}, {NKCODE_BUTTON_8, RB}, {NKCODE_BUTTON_9, Back}, {NKCODE_BUTTON_10, Start}, {NKCODE_BUTTON_L2, LB},
			{NKCODE_BUTTON_R2, RB},
		};
		for (const auto& [ours, button] : CODES)
		{
			if (ours == code)
				return static_cast<size_t>(button);
		}
		return std::nullopt;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Janela do jogo dentro da do app
	// ---------------------------------------------------------------------------------------------------------------
#ifdef _WIN32
	// a janela é da thread principal, e o jogo roda em outra: os pedidos vão como mensagens
	constexpr UINT WM_AR_PLACE = WM_APP + 0x4A1, WM_AR_SHOW = WM_APP + 0x4A2, WM_AR_CURSOR = WM_APP + 0x4A3;

	HWND NativeWindow() { return static_cast<HWND>(s_state.window); }

	bool EmbedWindow()
	{
		const HWND hwnd = NativeWindow(), parent = reinterpret_cast<HWND>(static_cast<uintptr_t>(s_state.parent));
		if (!hwnd || !IsWindow(parent))
			return false;
		LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
		style &= ~static_cast<LONG_PTR>(WS_POPUP | WS_OVERLAPPEDWINDOW);
		SetWindowLongPtrW(hwnd, GWL_STYLE, style | WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & ~static_cast<LONG_PTR>(WS_EX_CLIENTEDGE));
		if (!SetParent(hwnd, parent))
			return false;
		SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
		return true;
	}

	// a janela do app (Chromium) não guarda uma imagem própria no Windows, e o que o Vulkan desenha do jeito comum numa janela
	// dentro dela não aparece. "Em camadas", a do jogo passa a ter a imagem dela (pede o Windows 8 no manifesto do programa)
	void GiveOwnImage()
	{
		const HWND hwnd = NativeWindow();
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
		if (!SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA))
			ERROR_LOG(Log::System, "AdvanceRetro: a janela do jogo ficou sem imagem própria (erro %d)", (int)GetLastError());
	}

	void PlaceWindow() { PostMessageW(NativeWindow(), WM_AR_PLACE, 0, 0); }
	void ShowNative(bool show) { PostMessageW(NativeWindow(), WM_AR_SHOW, show, 0); }
	void ApplyCursor() { PostMessageW(NativeWindow(), WM_AR_CURSOR, 0, 0); }

	void FocusNative()
	{
		if (GetFocus() != NativeWindow())
			SetFocus(NativeWindow());
	}
#else
	// o X11 só é usado nos testes. A ligação com ele é nossa (a do SDL é de outra thread)
	Display* X() { return static_cast<Display*>(s_state.display); }
	Window XWindow() { return reinterpret_cast<Window>(s_state.window); }

	bool EmbedWindow()
	{
		XUnmapWindow(X(), XWindow());
		XSetWindowAttributes a{};
		a.override_redirect = 1;
		XChangeWindowAttributes(X(), XWindow(), CWOverrideRedirect, &a);
		XReparentWindow(X(), XWindow(), static_cast<Window>(s_state.parent), 0, 0);
		XSync(X(), 0);
		return true;
	}

	void PlaceWindow()
	{
		XMoveResizeWindow(X(), XWindow(), s_state.bx, s_state.by, static_cast<unsigned>(s_state.bw), static_cast<unsigned>(s_state.bh));
		XSync(X(), 0);
	}

	void ShowNative(bool show)
	{
		if (show)
		{
			XMapRaised(X(), XWindow());
			XSync(X(), 0);
			XSetInputFocus(X(), XWindow(), RevertToParent, CurrentTime);
		}
		else
		{
			XUnmapWindow(X(), XWindow());
		}
		XSync(X(), 0);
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

	void SendKey(int number) { Send("{\"ev\":\"key\",\"key\":\"F" + std::to_string(number) + "\"}"); }
	void SendEscape() { Send("{\"ev\":\"escape\"}"); }

	// clicar no jogo devolve o teclado a ele; dois cliques valem a tela cheia do app. Só a thread da janela chama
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
		UpdateUIState(UISTATE_EXIT);
#ifndef _WIN32
		System_ExitApp();
#endif
	}

	void Notice(std::string_view message)
	{
		Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString(Shorten(std::string(message), 180)) + "}");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Pausa e estados salvos
	// ---------------------------------------------------------------------------------------------------------------
	void Pause()
	{
		if (!s_state.paused.exchange(true))
			ApplyInputs(); // solta tudo
		System_AudioClear();
		if (s_state.running_sent)
			SendState("paused");
	}

	void Resume()
	{
		if (s_state.paused.exchange(false))
			ApplyInputs();
		if (s_state.running_sent)
			SendState("running");
	}

	void SaveSlot(int slot)
	{
		const std::string prefix = SaveState::GetGamePrefix(g_paramSFO);
		const Path image = SaveState::GenerateSaveSlotPath(prefix, slot - 1, SaveState::SCREENSHOT_EXTENSION);
		File::Delete(image, true);
		SaveState::SaveSlot(prefix, slot - 1, [slot, image](SaveState::Status status, std::string_view) {
			if (status == SaveState::Status::FAILURE)
			{
				SendError("savestate", "não foi possível salvar o estado");
				return;
			}
			// a miniatura fica pronta logo depois; o app só mostra o estado na lista quando ela chega (ou desiste dela)
			std::thread([slot, image] {
				for (int i = 0; i < 20 && !File::Exists(image); i++)
					std::this_thread::sleep_for(std::chrono::milliseconds(50));
				Send("{\"ev\":\"saved\",\"slot\":" + std::to_string(slot) + "}");
			}).detach();
		});
	}

	void LoadSlot(int slot)
	{
		SaveState::LoadSlot(SaveState::GetGamePrefix(g_paramSFO), slot - 1, [](SaveState::Status status, std::string_view) {
			if (status == SaveState::Status::FAILURE)
			{
				SendError("loadstate", "este estado salvo não abriu: ele é de outra versão do emulador ou está estragado");
				return;
			}
			s_state.crashed = false;
			if (s_state.paused)
				s_state.steps = 2; // mostra a imagem do estado que abriu
			Send("{\"ev\":\"loaded\"}");
		});
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Ajustes que mudam com o jogo aberto. Nada é gravado na configuração do PPSSPP: quem lembra é o app
	// ---------------------------------------------------------------------------------------------------------------
	struct Setting
	{
		std::string_view key;
		int min, max;
		void (*apply)(int);
	};

	const Setting SETTINGS[] = {
		{"scale", 1, 8, [](int v) {
			g_Config.iInternalResolution = v;
			System_PostUIMessage(UIMessage::GPU_RENDER_RESIZED);
		}},
		{"vsync", 0, 1, [](int v) { g_Config.bVSync = v != 0; }},
		{"show_fps", 0, 1, [](int v) { g_Config.iShowStatusFlags = v ? static_cast<int>(ShowStatusFlags::FPS_COUNTER) : 0; }},
		{"speed", 0, 400, [](int v) {
			CoreParameter& core = PSP_CoreParameter();
			core.fastForward = v == 0;
			g_Config.iFpsLimit1 = std::max(1, v * 60 / 100);
			core.fpsLimit = v == 0 || v == 100 ? FPSLimit::NORMAL : FPSLimit::CUSTOM1;
		}},
		{"volume", 0, 100, [](int v) { g_Config.iGameVolume = v; }},
		{"stretch", 0, 1, [](int v) {
			g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation()).bDisplayStretch = v != 0;
			System_PostUIMessage(UIMessage::GPU_DISPLAY_RESIZED);
		}},
		{"shader", 0, 4, [](int v) {
			static const std::vector<std::string> CHAINS[] = {{}, {"PSPColor"}, {"FSR-EASU", "FSR-RCAS"}, {"FXAA"}, {"CRT"}};
			g_Config.vPostShaderNames = CHAINS[v];
			System_PostUIMessage(UIMessage::GPU_CONFIG_CHANGED);
			System_PostUIMessage(UIMessage::GPU_RENDER_RESIZED);
		}},
		{"cursor", 0, 1, [](int v) { s_state.hide_cursor = v == 0; ApplyCursor(); }},
	};

	// o PPSSPP refaz os ajustes dele a cada começo de jogo (e pode ler uma configuração só daquele jogo): os do app vêm por cima
	void ApplySettings()
	{
		for (const Setting& setting : SETTINGS)
		{
			if (const auto it = s_state.settings.find(setting.key); it != s_state.settings.end())
				setting.apply(it->second);
		}
	}

	// leitura da memória do console para o placar dos torneios: só a memória dos jogos
	void Peek(u32 addr, int len)
	{
		if (addr < 0x08800000 || addr + static_cast<u32>(len) > 0x0A000000)
		{
			SendError("peek", "endereço fora da memória do console");
			return;
		}
		if (!PSP_IsInited() || !Memory::IsValidRange(addr, static_cast<u32>(len)))
		{
			SendError("peek", "nenhum jogo aberto");
			return;
		}
		const u8* data = Memory::GetPointerUnchecked(addr);
		std::string hex;
		char b[9];
		for (int i = 0; i < len; i++)
		{
			std::snprintf(b, sizeof(b), "%02x", data[i]);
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
		const bool playing = s_state.running_sent && PSP_IsInited();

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
			s_state.crashed = false;
			System_PostUIMessage(UIMessage::REQUEST_GAME_RESET);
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
			const auto player = ParseInt(w[1], 1, static_cast<int>(REMOTES));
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
			s_in.remote[who].store(*mask);
			for (size_t i = 0; i < 4; i++)
				s_in.remote_axis[who][i].store(axes[i]);
			ApplyInputs();
		}
		else if (n == 1 && cmd == "screenshot")
		{
			if (!playing)
			{
				SendError(cmd, "nenhum jogo aberto");
				return;
			}
			TakeUserScreenshot();
			SendAck(cmd);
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
				SaveSlot(*slot);
				SendAck(cmd);
			}
			else if (!File::Exists(SaveState::GenerateSaveSlotPath(SaveState::GetGamePrefix(g_paramSFO), *slot - 1, "ppst")))
			{
				SendError(cmd, "não há estado salvo neste espaço");
			}
			else
			{
				LoadSlot(*slot);
				SendAck(cmd);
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
			WARN_LOG(Log::System, "AdvanceRetro: o canal com o app fechou; encerrando o jogo");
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
	void PerfThread()
	{
		Send("{\"ev\":\"progress\",\"text\":\"opening\",\"done\":0,\"total\":0}");
		for (;;)
		{
			std::this_thread::sleep_for(std::chrono::seconds(1));
			if (!s_state.drawn.load() || s_state.paused.load() || s_state.finished.load() || s_state.stopping.load())
				continue;
			float vps = 0.0f, fps = 0.0f, actual = 0.0f;
			__DisplayGetFPS(&vps, &fps, &actual);
			Send("{\"ev\":\"perf\",\"fps\":" + JsonNumber(actual) + ",\"vps\":" + JsonNumber(vps) +
				 ",\"speed\":" + JsonNumber(vps / 59.94 * 100.0) + "}");
		}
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
		Send("{\"ev\":\"hello\",\"token\":" + JsonString(token) + ",\"emu\":\"ppsspp\",\"version\":" +
			JsonString(Shorten(PPSSPP_GIT_VERSION, 60)) + ",\"embedded\":" + (AdvanceRetro::IsEmbedded() ? "true" : "false") +
			",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");
		return true;
	}
}  // namespace

void AdvanceRetro::Start(std::vector<std::string>& args)
{
	std::vector<std::string> rest;
	for (size_t i = 0; i < args.size(); i++)
	{
		std::string* const value = args[i] == "--ar-ipc" ? &s_state.address : args[i] == "--ar-controles" ? &s_state.controls_file :
			args[i] == "--ar-video" ? &s_state.video : nullptr;
		if (i > 0 && value && i + 1 < args.size())
		{
			*value = args[++i];
		}
		else if (i > 0 && args[i] == "--ar-parent" && i + 1 < args.size())
		{
			char* end = nullptr;
			const unsigned long long handle = std::strtoull(args[++i].c_str(), &end, 10);
			s_state.parent = end && !*end ? handle : 0;
		}
		else
		{
			rest.push_back(args[i]);
		}
	}
	args = std::move(rest);
	// o PPSSPP lê a linha de comando mais de uma vez: só na primeira conecta
	if (std::exchange(s_state.started, true) || s_state.address.empty())
		return;
	s_state.requested = true;
#ifdef _WIN32
	_putenv_s("CI", "1"); // num erro grave, o PPSSPP fecha em vez de abrir uma caixa em inglês atrás do app
#endif
	for (auto& axes : s_in.remote_axis)
	{
		for (auto& axis : axes)
			axis.store(128);
	}
	if (!Connect())
	{
		std::fprintf(stderr, "AdvanceRetro: could not connect to the app\n");
		s_state.requested = false;
		return;
	}
	Send("{\"ev\":\"state\",\"state\":\"starting\",\"game\":\"\"}");
	std::thread(ReaderThread).detach();
	std::thread(PerfThread).detach();
	std::atexit(Finish);
}

#ifdef _WIN32
std::vector<std::wstring> AdvanceRetro::Start(const std::vector<std::wstring>& wide)
{
	std::vector<std::string> args;
	for (const std::wstring& arg : wide)
		args.push_back(ConvertWStringToUTF8(arg));
	Start(args);
	std::vector<std::wstring> rest;
	for (const std::string& arg : args)
		rest.push_back(ConvertUTF8ToWString(arg));
	return rest;
}
#endif

bool AdvanceRetro::IsActive() { return s_state.requested; }
bool AdvanceRetro::IsEmbedded() { return s_state.requested && s_state.parent != 0; }

namespace
{
// o que o modo integrado precisa por cima da configuração da pessoa. O PPSSPP lê a dela de novo quando o jogo tem uma só dele
void ForceConfig()
{
	g_Config.bSaveSettings = false; // nada do que muda aqui fica na configuração do PPSSPP
#ifdef _WIN32
	g_Config.iGPUBackend = static_cast<int>(s_state.video == "vulkan" ? GPUBackend::VULKAN : s_state.video == "opengl" ? GPUBackend::OPENGL : GPUBackend::DIRECT3D11);
#else
	g_Config.iGPUBackend = static_cast<int>(s_state.video == "opengl" ? GPUBackend::OPENGL : GPUBackend::VULKAN);
#endif
	g_Config.bSoftwareRendering = false;
	g_Config.bSkipBufferEffects = false; // sem ele, a pausa não teria imagem
	g_Config.bFullScreen = false;
	g_Config.bFirstRun = false;
	g_Config.bAutoRun = true;
	g_Config.sLanguageIni = "pt_BR"; // as caixas do próprio console: salvar, carregar, teclado
	g_Config.bCheckForNewVersion = false;
	g_Config.bDiscordRichPresence = false; // quem mostra o jogo no Discord é o app
	g_Config.bRemoteDebuggerOnStartup = false;
	g_Config.bRemoteShareOnStartup = false;
	g_Config.bPauseOnLostFocus = false;
	g_Config.bPauseWhenMinimized = false;
	g_Config.bRunBehindPauseMenu = false;
	g_Config.bShowTouchControls = false;
	g_Config.bShowImDebugger = false;
	g_Config.bShowDeveloperMenu = false;
	g_Config.iDebugOverlay = 0;
	g_Config.bBypassOSKWithKeyboard = false; // o teclado do console, desenhado no jogo, e não uma caixa do Windows
	g_Config.bSystemControls = false; // os atalhos são os do app
	g_Config.bGamepadOnlyFocused = false; // os controles valem sempre, como nos outros consoles do app
	g_Config.bEnableStateUndo = false;
	g_Config.iAutoLoadSaveState = 0;
	g_Config.iSaveStateSlotCount = std::max(g_Config.iSaveStateSlotCount, 10);
	g_Config.bScreenshotsAsPNG = true;
}
}  // namespace

void AdvanceRetro::Configure()
{
	if (!IsActive())
		return;
	ForceConfig();
	OnScreenDisplay::s_quiet = true; // avisos em inglês por cima do jogo
	BuildControls();
}

void AdvanceRetro::GraphicsFailed(const std::string& message)
{
	if (!IsActive())
		return;
	std::fprintf(stderr, "PPSSPP: %s\n", message.c_str());
	Notice("A placa de vídeo não conseguiu abrir o jogo. Atualize o programa da placa de vídeo e tente de novo.");
	End(1);
}

bool AdvanceRetro::BootFailed(const std::string& message)
{
	if (!IsActive())
		return false;
	std::fprintf(stderr, "PPSSPP: %s\n", message.c_str());
	if (!s_state.boot_failed.exchange(true))
	{
		Notice("Este jogo não abriu: o arquivo está incompleto ou não é um jogo de PSP.");
		StopGame();
	}
	return true;
}

void AdvanceRetro::Booted()
{
	if (!IsActive())
		return;
	ForceConfig();
	ApplySettings();
}

void AdvanceRetro::Flipped()
{
	if (!s_state.drawn.load(std::memory_order_relaxed))
		s_state.drawn.store(true);
}

bool AdvanceRetro::ShouldRun() { return !s_state.paused.load() || s_state.steps.load() > 0; }

void AdvanceRetro::Tick(const ScreenManager* screens)
{
	if (!IsActive() || s_state.stopping)
		return;
	s_state.ticking.store(true);
	if (s_state.steps.load() > 0 && s_state.paused)
		s_state.steps--;
	DrainCommands();
	if (s_state.stopping)
		return;
	if (s_state.drawn.load() && !s_state.running_sent)
	{
		s_state.running_sent = true;
		Send("{\"ev\":\"progress\",\"text\":\"\",\"done\":0,\"total\":0}");
		SendState("running");
		ShowIfReady();
		if (s_state.paused)
			SendState("paused");
	}
	if (coreState == CORE_RUNTIME_ERROR && !s_state.crashed)
	{
		s_state.crashed = true;
		Notice("O jogo travou. Volte a um estado salvo ou reinicie o jogo.");
		if (!s_state.running_sent)
			StopGame();
	}
	// o próprio jogo terminou (a opção "sair" dele): o PPSSPP voltaria para a lista de jogos
	const Screen* const top = screens ? screens->topScreen() : nullptr;
	if (top && std::strcmp(top->tag(), "Main") == 0)
		StopGame();
	// escondido e em pausa não há o que desenhar: não gasta a placa de vídeo à toa
	if (s_state.hidden && s_state.paused && s_state.steps.load() == 0)
		std::this_thread::sleep_for(std::chrono::milliseconds(15));
}

void AdvanceRetro::End(int code)
{
	if (!IsActive())
		return;
	Finish();
	std::fflush(nullptr);
	std::_Exit(code);
}

bool AdvanceRetro::HandleKey(const KeyInput& key)
{
	if (!IsActive())
		return false;
	const auto slot = PadSlot(key.deviceId);
	if (!slot) // o teclado e o mouse chegam pela janela
		return true;
	const bool down = !!(key.flags & KeyInputFlags::DOWN);
	if (!down && !(key.flags & KeyInputFlags::UP))
		return true;
	if (key.keyCode == NKCODE_HOME) // botão do meio (PS, Xbox): abre o menu do app
	{
		if (down)
			SendEscape();
		return true;
	}
	if (const auto button = PadButton(key.keyCode))
	{
		s_in.pad[*slot][*button].store(down);
		ApplyInputs();
	}
	return true;
}

bool AdvanceRetro::HandleAxis(const AxisInput* axes, size_t count)
{
	if (!IsActive())
		return false;
	bool changed = false;
	for (size_t i = 0; i < count; i++)
	{
		const auto slot = PadSlot(axes[i].deviceId);
		if (!slot)
			continue;
		// só no XInput o + já é para cima
		const float value = std::clamp(axes[i].value, -1.0f, 1.0f), up = *slot < 4 ? value : -value;
		auto& pad = s_in.pad_axis[*slot];
		switch (axes[i].axisId)
		{
			case JOYSTICK_AXIS_X: pad[AxisLX].store(value); break;
			case JOYSTICK_AXIS_Y: pad[AxisLY].store(up); break;
			case JOYSTICK_AXIS_Z: pad[AxisRX].store(value); break;
			case JOYSTICK_AXIS_RX:
			case JOYSTICK_AXIS_RZ: pad[AxisRY].store(up); break;
			case JOYSTICK_AXIS_LTRIGGER: pad[AxisLT].store(std::max(0.0f, value)); break;
			case JOYSTICK_AXIS_RTRIGGER: pad[AxisRT].store(std::max(0.0f, value)); break;
			default: continue;
		}
		changed = true;
	}
	if (changed)
		ApplyInputs();
	return true;
}

#ifdef _WIN32
void AdvanceRetro::AttachWindow(void* window)
{
	if (!IsActive())
		return;
	const HWND hwnd = static_cast<HWND>(window);
	SetMenu(hwnd, nullptr);
	s_state.window = window;
	if (IsEmbedded() && EmbedWindow())
	{
		if (g_Config.iGPUBackend != static_cast<int>(GPUBackend::DIRECT3D11))
			GiveOwnImage();
		SetWindowPos(hwnd, HWND_TOP, 0, 0, 960, 544, SWP_NOACTIVATE | SWP_NOZORDER);
	}
	else
	{
		ERROR_LOG(Log::System, "AdvanceRetro: a janela do app não aceitou a do jogo; ele abre na janela do PPSSPP");
		s_state.parent = 0;
		SetWindowPos(hwnd, HWND_TOP, 80, 80, 976, 583, 0);
		ShowWindow(hwnd, SW_SHOW);
	}
	// uma janela dentro de outra não recebe sozinha o aviso de controle ligado ou desligado
	DEV_BROADCAST_DEVICEINTERFACE_W filter{};
	filter.dbcc_size = sizeof(filter);
	filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
	RegisterDeviceNotificationW(hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE | DEVICE_NOTIFY_ALL_INTERFACE_CLASSES);
}

bool AdvanceRetro::HandleMessage(void* window, unsigned message, unsigned long long wparam, long long lparam, long long* result)
{
	if (!IsActive() || !s_state.window || window != s_state.window)
		return false;
	const HWND hwnd = static_cast<HWND>(window);
	*result = 0;
	switch (message)
	{
	case WM_AR_PLACE:
		// HWND_TOP: ao mudar de tamanho, o Chromium do app põe a janela invisível dele por cima da nossa, e os cliques iriam para o app
		SetWindowPos(hwnd, HWND_TOP, s_state.bx, s_state.by, s_state.bw, s_state.bh, SWP_NOOWNERZORDER | SWP_NOACTIVATE);
		return true;
	case WM_AR_SHOW:
		ShowWindow(hwnd, wparam ? SW_SHOWNA : SW_HIDE);
		if (wparam)
			SetFocus(hwnd);
		return true;
	case WM_AR_CURSOR:
	{
		POINT p;
		if (GetCursorPos(&p) && WindowFromPoint(p) == hwnd)
			SetCursor(s_state.hide_cursor ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
		return true;
	}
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
			return true;
		}
		if (!repeat)
			SetKey(wparam, down);
		return true;
	}
	case WM_CHAR:
	case WM_SYSCHAR: // sem isto o Windows apita a cada Alt+tecla
	case WM_INPUT:
	case WM_TIMER:
	case WM_COMMAND:
	case WM_DROPFILES:
	case WM_TOUCH:
	case WM_MOUSEWHEEL:
	case WM_MOUSEMOVE:
	case WM_LBUTTONUP:
	case WM_RBUTTONUP:
	case WM_MBUTTONUP:
		return true;
	case WM_KILLFOCUS:
		ReleaseKeys();
		return true;
	case WM_LBUTTONDOWN:
	case WM_RBUTTONDOWN:
	case WM_MBUTTONDOWN:
		Click(message == WM_LBUTTONDOWN);
		return true;
	case WM_SETCURSOR:
		if (LOWORD(lparam) != HTCLIENT)
			return false;
		SetCursor(s_state.hide_cursor ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
		*result = TRUE;
		return true;
	case WM_ERASEBKGND:
	{
		RECT area;
		GetClientRect(hwnd, &area);
		FillRect(reinterpret_cast<HDC>(wparam), &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
		*result = 1;
		return true;
	}
	case WM_CLOSE:
		SendKey(10);
		return true;
	default:
		return false;
	}
}

#else
void AdvanceRetro::AttachWindow(void* window)
{
	SDL_SysWMinfo info;
	SDL_VERSION(&info.version);
	if (!IsActive() || !window || !SDL_GetWindowWMInfo(static_cast<SDL_Window*>(window), &info) || info.subsystem != SDL_SYSWM_X11)
		return;
	s_state.display = XOpenDisplay(nullptr);
	s_state.window = reinterpret_cast<void*>(info.info.x11.window);
	if (IsEmbedded())
		EmbedWindow();
}

bool AdvanceRetro::HandleSDLEvent(const void* pointer)
{
	if (!IsActive() || !s_state.window)
		return false;
	const SDL_Event& event = *static_cast<const SDL_Event*>(pointer);
	switch (event.type)
	{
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
	case SDL_MOUSEBUTTONUP:
	case SDL_MOUSEMOTION:
	case SDL_MOUSEWHEEL:
	case SDL_TEXTINPUT:
	case SDL_DROPFILE:
		return true;
	case SDL_WINDOWEVENT:
		if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
			ReleaseKeys();
		// escondida pelo app não é minimizada: o jogo decide sozinho quando parar
		return event.window.event != SDL_WINDOWEVENT_SIZE_CHANGED;
	default:
		return false;
	}
}
#endif
