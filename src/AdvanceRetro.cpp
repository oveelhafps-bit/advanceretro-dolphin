// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do GameCube e do Wii (veja AdvanceRetro.h). Escrito com ajuda de IA (AI-assisted).

#include "DolphinNoGUI/AdvanceRetro.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "AudioCommon/AudioCommon.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/IniFile.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"
#include "Common/Version.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/WiimoteSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/Memmap.h"
#include "Core/HW/SI/SI_Device.h"
#include "Core/HW/Wiimote.h"
#include "Core/State.h"
#include "Core/System.h"
#include "InputCommon/ControllerEmu/ControllerEmu.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/ControllerInterface/CoreDevice.h"
#include "InputCommon/InputConfig.h"
#include "UICommon/UICommon.h"
#include "VideoCommon/FrameDumper.h"
#include "VideoCommon/PerformanceMetrics.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/VideoEvents.h"

#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>
#else
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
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
	constexpr int PROTOCOL_VERSION = 1; // do canal do GameCube e do Wii (o "emu" do hello diz de quem é)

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
		unsigned long long parent = 0;
		bool requested = false;

		Transport transport;
		std::atomic_bool connected{false};
		std::atomic_bool finished{false}; // já mandou o "bye"
		std::atomic_bool drawn{false}; // o jogo já mostrou o primeiro quadro
		std::atomic_bool ticking{false}; // o laço principal já está rodando
		std::atomic_bool channel_lost{false};
		std::atomic_bool controls_dirty{false}; // os controles precisam ser montados de novo
		std::atomic_bool paused{false};
		std::atomic<double> fps{0.0};

		// comandos lidos do canal, esperando a thread principal
		std::mutex queue_mutex;
		std::deque<std::string> queue;

		// só a thread principal mexe daqui para baixo
		void* display = nullptr;
		void* window = nullptr;
		bool stopping = false;
		bool shown = false;
		bool have_bounds = false;
		bool hidden = false;
		bool hide_cursor = false;
		bool running_sent = false;
		bool mouse_plays = false; // o mouse é do jogo (aponta ou aperta botões): dois cliques não são "tela cheia"
		Clock::time_point last_click{};
		bool pausing = false; // esperando a imagem do jogo ficar pronta para pausar
		Clock::time_point pause_deadline{};
		Clock::time_point last_tick{};
		int aspect = 0;
		int bx = 0, by = 0, bw = 1, bh = 1; // pixels físicos, relativos à área do app
	};

	// nunca é destruído: as threads daqui podem estar no meio de alguma coisa quando o programa termina
	State_& s_state = *new State_;

	// avisos do Dolphin ("hooks"): ficam vivos até o fim do programa
	std::vector<Common::EventHook>& s_hooks = *new std::vector<Common::EventHook>;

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
		// só o código do jogo (ex.: GALE01); qualquer outra coisa vai vazia
		std::string id = SConfig::GetInstance().GetGameID();
		const bool game = id.size() >= 4 && id.size() <= 6 && id != "000000" &&
			std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
		// programa livre (.dol, .elf): o Dolphin usa "ID-" e o nome do arquivo
		if (!game && (!id.starts_with("ID-") || id.size() > 80))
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
	// Controles. O teclado e o mouse chegam pela janela do jogo e viram um controle nosso dentro do Dolphin (aparelho
	// "AdvanceRetro/0/App"), junto com os botões de quem joga de longe e com o lugar para onde o controle do Wii aponta.
	// Os controles de verdade (USB, Bluetooth) são os do Dolphin, pelo SDL.
	// ---------------------------------------------------------------------------------------------------------------
	constexpr const char* DEVICE = "AdvanceRetro/0/App";
	constexpr int PLAYERS = 4;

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
	constexpr size_t MOUSE_BUTTONS = 3;
	constexpr std::array<const char*, 8> STICKS = {"LX-", "LX+", "LY-", "LY+", "RX-", "RX+", "RY-", "RY+"};
	constexpr std::array<const char*, 4> SIDES_OF_POINT = {"X-", "X+", "Y-", "Y+"};

	struct Remote
	{
		std::atomic_bool on{false};
		std::atomic<int> buttons{0};
		std::array<std::atomic<int>, 4> axes{128, 128, 128, 128};
	};

	struct Inputs
	{
		std::array<std::atomic_bool, KEY_COUNT> keys{};
		std::array<std::atomic_bool, MOUSE_BUTTONS> mouse{};
		std::array<Remote, PLAYERS> remote{};
		// para onde o controle do Wii aponta: -1 (esquerda, cima) a 1 (direita, baixo)
		std::array<std::atomic<float>, PLAYERS> px{}, py{};
	};
	Inputs& s_in = *new Inputs;

	// alavancas de quem joga de longe: 0..255, com o 0 em cima e à esquerda
	double RemoteAxis(const Remote& r, size_t i)
	{
		const double v = std::clamp((r.axes[i / 2].load(std::memory_order_relaxed) - 128) / 127.0, -1.0, 1.0);
		// nos eixos verticais o "+" é para cima, como nos controles de verdade do Dolphin
		const bool vertical = (i / 2) % 2 == 1, plus = i % 2 == 1;
		return std::max(0.0, (plus != vertical) ? v : -v);
	}

	class AppDevice final : public ciface::Core::Device
	{
	public:
		class Reader final : public Input
		{
		public:
			Reader(std::string name, std::function<double()> read) : m_name(std::move(name)), m_read(std::move(read)) {}
			std::string GetName() const override { return m_name; }
			ControlState GetState() const override { return m_read(); }
			bool IsDetectable() const override { return false; }

		private:
			const std::string m_name;
			const std::function<double()> m_read;
		};

		AppDevice()
		{
			for (size_t i = 0; i < KEY_COUNT; i++)
				AddInput(new Reader(KEYS[i], [i] { return s_in.keys[i].load(std::memory_order_relaxed) ? 1.0 : 0.0; }));
			for (size_t i = 0; i < MOUSE_BUTTONS; i++)
				AddInput(new Reader("Mouse" + std::to_string(i), [i] { return s_in.mouse[i].load(std::memory_order_relaxed) ? 1.0 : 0.0; }));
			for (size_t p = 0; p < PLAYERS; p++)
			{
				const std::string number = std::to_string(p + 1) + " ";
				for (int b = 0; b < 16; b++)
					AddInput(new Reader("Longe" + number + std::to_string(b),
						[p, b] { return (s_in.remote[p].buttons.load(std::memory_order_relaxed) >> b) & 1 ? 1.0 : 0.0; }));
				for (size_t a = 0; a < STICKS.size(); a++)
					AddInput(new Reader("Longe" + number + STICKS[a], [p, a] { return RemoteAxis(s_in.remote[p], a); }));
				for (size_t a = 0; a < SIDES_OF_POINT.size(); a++)
					AddInput(new Reader("Ponto" + number + SIDES_OF_POINT[a], [p, a] {
						const double v = (a < 2 ? s_in.px : s_in.py)[p].load(std::memory_order_relaxed);
						return std::max(0.0, a % 2 ? v : -v);
					}));
			}
		}
		std::string GetName() const override { return "App"; }
		std::string GetSource() const override { return "AdvanceRetro"; }
		bool IsVirtualDevice() const override { return true; }
		int GetSortPriority() const override { return -10; }
	};

	// controles de verdade ligados, na ordem em que o Dolphin os conhece: o primeiro é o do jogador 1
	std::vector<std::shared_ptr<ciface::Core::Device>>& s_pads = *new std::vector<std::shared_ptr<ciface::Core::Device>>;

	// o que empurra o lugar para onde o controle do Wii aponta ("Ponto/Up" e os outros três, no arquivo do app)
	struct Push
	{
		std::shared_ptr<ciface::Core::Device> device; // o aparelho não some enquanto o botão dele estiver em uso
		ciface::Core::Device::Input* input;
		double strength;
	};
	enum Side : size_t { SideLeft, SideRight, SideUp, SideDown, SideCount };
	using Pushes = std::array<std::array<std::vector<Push>, SideCount>, PLAYERS>;
	Pushes& s_pushes = *new Pushes;

	// o que saiu do arquivo do app, pronto para os controles do Dolphin. O Dolphin lê a configuração dele em outra thread ao
	// começar o jogo: ali entra a nossa no lugar (senão o Nunchuk, por exemplo, sairia e voltaria por um instante)
	std::recursive_mutex& s_controls_mutex = *new std::recursive_mutex; // vale também para s_pads e s_pushes
	std::array<Common::IniFile::Section, PLAYERS>& s_gc = *new std::array<Common::IniFile::Section, PLAYERS>;
	std::array<Common::IniFile::Section, PLAYERS>& s_wii = *new std::array<Common::IniFile::Section, PLAYERS>;
	bool s_controls_built = false;

	// botão do controle no arquivo do app → nome dele no SDL do Dolphin
	struct PadName
	{
		std::string_view ours, sdl;
	};
	constexpr PadName PAD_NAMES[] = {
		{"S", "Button S"}, {"E", "Button E"}, {"W", "Button W"}, {"N", "Button N"}, {"Back", "Back"}, {"Start", "Start"},
		{"L3", "Thumb L"}, {"R3", "Thumb R"}, {"LB", "Shoulder L"}, {"RB", "Shoulder R"}, {"Up", "Pad N"}, {"Down", "Pad S"},
		{"Left", "Pad W"}, {"Right", "Pad E"}, {"LT", "Trigger L"}, {"RT", "Trigger R"}, {"LX-", "Left X-"}, {"LX+", "Left X+"},
		{"LY-", "Left Y-"}, {"LY+", "Left Y+"}, {"RX-", "Right X-"}, {"RX+", "Right X+"}, {"RY-", "Right Y-"}, {"RY+", "Right Y+"},
		{"Motor", "Motor"},
	};

	// "key:K" → `K`; "pad:S" → `SDL/0/Nome do controle:Button S`. Vazio: a fonte não existe (ou o controle não está ligado)
	std::string SourceExpression(std::string_view token, size_t player)
	{
		const size_t colon = token.find(':');
		if (colon == std::string_view::npos)
			return {};
		const std::string_view kind = token.substr(0, colon), name = token.substr(colon + 1);
		const std::string number = std::to_string(player + 1) + " ";
		const auto quote = [](const std::string& s) { return "`" + s + "`"; };
		if (kind == "key")
		{
			const bool known = std::any_of(std::begin(KEYS), std::end(KEYS), [&](const char* k) { return name == k; });
			return known ? quote(std::string(name)) : std::string{};
		}
		if (kind == "mouse")
			return ParseInt(name, 0, MOUSE_BUTTONS - 1) ? quote("Mouse" + std::string(name)) : std::string{};
		if (kind == "ponto")
			return std::find(SIDES_OF_POINT.begin(), SIDES_OF_POINT.end(), name) != SIDES_OF_POINT.end() ? quote("Ponto" + number + std::string(name)) : std::string{};
		if (kind == "longe")
		{
			const bool known = ParseInt(name, 0, 15) || std::find(STICKS.begin(), STICKS.end(), name) != STICKS.end();
			return known ? quote("Longe" + number + std::string(name)) : std::string{};
		}
		if (kind == "pad" && player < s_pads.size())
		{
			const auto* it = std::find_if(std::begin(PAD_NAMES), std::end(PAD_NAMES), [&](const PadName& p) { return p.ours == name; });
			const std::string device = s_pads[player]->GetQualifiedName();
			if (it != std::end(PAD_NAMES) && device.find('`') == std::string::npos)
				return quote(device + ":" + std::string(it->sdl));
		}
		return {};
	}

	// a mesma fonte, para ler daqui: `aparelho:botão` ou só `botão` (o nosso aparelho)
	void AddPush(std::vector<Push>& list, const std::string& expression, const std::shared_ptr<ciface::Core::Device>& ours)
	{
		if (expression.size() < 3)
			return;
		const std::string name = expression.substr(1, expression.size() - 2);
		const size_t colon = name.rfind(':');
		Push push{ours, nullptr, name.starts_with("Longe") ? 1.0 : 0.6}; // tecla é tudo ou nada: anda mais devagar que a alavanca
		if (colon != std::string::npos)
		{
			for (const auto& pad : s_pads)
			{
				if (pad->GetQualifiedName() == name.substr(0, colon))
					push = {pad, nullptr, 1.0};
			}
		}
		if (push.device)
			push.input = push.device->FindInput(colon == std::string::npos ? name : name.substr(colon + 1));
		if (push.input)
			list.push_back(std::move(push));
	}

	template <typename T>
	void SetIfChanged(const Config::Info<T>& info, const T& value)
	{
		if (Config::Get(info) != value)
			Config::SetCurrent(info, value);
	}

	std::vector<std::string> SplitTabs(const std::string& line)
	{
		std::vector<std::string> parts;
		size_t start = 0;
		for (;;)
		{
			const size_t tab = line.find('\t', start);
			parts.push_back(line.substr(start, tab == std::string::npos ? tab : tab - start));
			if (tab == std::string::npos)
				return parts;
			start = tab + 1;
		}
	}

	// lê o arquivo do app e monta os controles. Roda de novo quando um controle é ligado ou desligado, quando o jogo muda e
	// quando o app pede ("pads")
	void ApplyControls(InputConfig* config, std::array<Common::IniFile::Section, PLAYERS>& sections)
	{
		if (config->ControllersNeedToBeCreated())
			return;
		for (int i = 0; i < std::min(config->GetControllerCount(), PLAYERS); i++)
		{
			ControllerEmu::EmulatedController* const controller = config->GetController(i);
			controller->LoadConfig(&sections[i]);
			controller->UpdateReferences(g_controller_interface);
		}
	}

	bool BuildControls()
	{
		if (!g_controller_interface.IsInit())
			return true;
		std::lock_guard lock(s_controls_mutex);
		const ciface::Core::DeviceQualifier ours("AdvanceRetro", 0, "App");
		if (!g_controller_interface.FindDevice(ours))
			g_controller_interface.AddDevice(std::make_shared<AppDevice>());
		const std::shared_ptr<ciface::Core::Device> device_ours = g_controller_interface.FindDevice(ours);

		s_pushes = {};
		s_pads.clear();
		for (const auto& device : g_controller_interface.GetAllDevices())
		{
			// só os que o SDL reconhece como controle (têm os botões com nome); volantes e outros ficam para o Dolphin comum
			if (device->GetSource() == "SDL" && device->FindInput("Button S") && s_pads.size() < PLAYERS)
				s_pads.push_back(device);
		}
		if (s_state.controls_file.empty())
			return true;

		std::ifstream file;
		File::OpenFStream(file, s_state.controls_file, std::ios_base::in);
		if (!file)
			return false;
		auto& gc = s_gc;
		auto& wii = s_wii;
		gc = {};
		wii = {};
		s_controls_built = true;
		for (size_t i = 0; i < PLAYERS; i++)
		{
			gc[i].Set("Device", std::string(DEVICE));
			wii[i].Set("Device", std::string(DEVICE));
		}
		bool use_gc = true, use_wii = true, mouse_plays = false;
		int players = 1;
		std::string line;
		for (int count = 0; count < 2000 && std::getline(file, line); count++)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line.empty() || line[0] == '#' || line.size() > 400)
				continue;
			const std::vector<std::string> part = SplitTabs(line);
			if (part.size() == 3 && part[0] == "portas")
			{
				use_gc = part[1] != "wii";
				use_wii = part[1] != "gc";
				players = ParseInt(part[2], 1, PLAYERS).value_or(1);
				continue;
			}
			const auto player = part.size() >= 4 ? ParseInt(part[1], 1, PLAYERS) : std::nullopt;
			if (!player || (part[0] != "gc" && part[0] != "wii"))
				continue;
			const auto plain = [](const std::string& s, std::string_view extra) {
				return !s.empty() && std::all_of(s.begin(), s.end(), [&](char c) {
					return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || extra.find(c) != std::string_view::npos;
				});
			};
			if (!plain(part[2], " /+-"))
				continue;
			Common::IniFile::Section& section = (part[0] == "gc" ? gc : wii)[*player - 1];
			if (part[3].size() > 1 && part[3][0] == '=')
			{
				if (plain(part[3].substr(1), " .-"))
					section.Set(part[2], part[3].substr(1));
				continue;
			}
			static constexpr std::array<std::string_view, SideCount> SIDES = {"Ponto/Left", "Ponto/Right", "Ponto/Up", "Ponto/Down"};
			if (const auto side = std::find(SIDES.begin(), SIDES.end(), part[2]); side != SIDES.end())
			{
				for (size_t i = 3; i < part.size(); i++)
					AddPush(s_pushes[*player - 1][side - SIDES.begin()], SourceExpression(part[i], static_cast<size_t>(*player - 1)), device_ours);
				continue;
			}
			std::string expression;
			for (size_t i = 3; i < part.size(); i++)
			{
				mouse_plays |= part[i].starts_with("mouse:") || part[i].starts_with("ponto:");
				const std::string source = SourceExpression(part[i], static_cast<size_t>(*player - 1));
				if (!source.empty())
					expression += (expression.empty() ? "" : " | ") + source;
			}
			section.Set(part[2], expression);
		}

		s_state.mouse_plays = mouse_plays;
		players = std::max(players, static_cast<int>(s_pads.size()));
		for (int i = 0; i < PLAYERS; i++)
		{
			if (s_in.remote[i].on.load())
				players = std::max(players, i + 1);
		}
		ApplyControls(Pad::GetConfig(), gc);
		ApplyControls(Wiimote::GetConfig(), wii);
		for (int i = 0; i < PLAYERS; i++)
		{
			SetIfChanged(Config::GetInfoForSIDevice(i),
				use_gc && i < players ? SerialInterface::SIDEVICE_GC_CONTROLLER : SerialInterface::SIDEVICE_NONE);
			SetIfChanged(Config::GetInfoForWiimoteSource(i), use_wii && i < players ? WiimoteSource::Emulated : WiimoteSource::None);
		}
		return true;
	}

	// o Dolphin vai ler a configuração de controles dele: a do app entra no lugar. false = deixa ele ler a dele
	bool LoadInstead(InputConfig& config)
	{
		std::lock_guard lock(s_controls_mutex);
		const bool is_gc = &config == Pad::GetConfig(), is_wii = &config == Wiimote::GetConfig();
		if (s_state.controls_file.empty() || (!is_gc && !is_wii))
			return false;
		if (!s_controls_built)
			return BuildControls();
		ApplyControls(&config, is_gc ? s_gc : s_wii);
		return true;
	}

	void ReleaseKeys()
	{
		for (auto& key : s_in.keys)
			key.store(false);
		for (auto& button : s_in.mouse)
			button.store(false);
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
		static constexpr std::pair<int, const char*> SPECIAL[] = {{XK_Up, "Up"}, {XK_Down, "Down"}, {XK_Left, "Left"}, {XK_Right, "Right"},
			{XK_Return, "Return"}, {XK_BackSpace, "Backspace"}, {XK_space, "Space"}, {XK_Shift_L, "Shift"}, {XK_Shift_R, "Shift"},
			{XK_Control_L, "Control"}, {XK_Control_R, "Control"}, {XK_Insert, "Insert"}, {XK_Delete, "Delete"}, {XK_Home, "Home"},
			{XK_End, "End"}, {XK_Page_Up, "PageUp"}, {XK_Page_Down, "PageDown"}};
		if (code >= XK_KP_0 && code <= XK_KP_9)
			return KEYS[36 + code - XK_KP_0];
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
	}

	// o mouse aponta direto para o lugar dele na tela do jogo
	void PointWithMouse(int x, int y)
	{
		if (s_state.bw < 2 || s_state.bh < 2)
			return;
		const Common::Vec2 scale = g_controller_interface.GetWindowInputScale();
		s_in.px[0].store(std::clamp((2.0f * x / s_state.bw - 1.0f) * scale.x, -1.5f, 1.5f));
		s_in.py[0].store(std::clamp((2.0f * y / s_state.bh - 1.0f) * scale.y, -1.5f, 1.5f));
	}

	// a alavanca (ou as teclas) empurra o ponto, como num mouse de controle: soltou, ele fica onde está
	void PointWithSticks(float seconds)
	{
		std::lock_guard lock(s_controls_mutex);
		for (size_t p = 0; p < PLAYERS; p++)
		{
			const auto pushed = [p](Side side) {
				double v = 0.0;
				for (const Push& push : s_pushes[p][side])
					v = std::max(v, std::clamp(push.input->GetState(), 0.0, 1.0) * push.strength);
				return v;
			};
			const double x = pushed(SideRight) - pushed(SideLeft), y = pushed(SideDown) - pushed(SideUp);
			const double size = std::sqrt(x * x + y * y);
			if (size < 0.15)
				continue;
			// devagar no começo, para acertar um botão pequeno; de ponta a ponta em menos de um segundo com a alavanca toda
			const double speed = (std::min(size, 1.0) - 0.15) / 0.85, step = (0.25 + 2.6 * speed) * speed * seconds / size;
			s_in.px[p].store(std::clamp(static_cast<float>(s_in.px[p].load() + x * step), -1.0f, 1.0f));
			s_in.py[p].store(std::clamp(static_cast<float>(s_in.py[p].load() + y * step), -1.0f, 1.0f));
		}
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Janela do jogo dentro da do app
	// ---------------------------------------------------------------------------------------------------------------
#ifdef _WIN32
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
			ERROR_LOG_FMT(COMMON, "AdvanceRetro: a janela do jogo ficou sem imagem própria (erro {})", GetLastError());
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
		if (GetCursorPos(&p) && WindowFromPoint(p) == NativeWindow())
			SetCursor(s_state.hide_cursor ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
	}
#else
	// o X11 só é usado nos testes
	Display* X() { return static_cast<Display*>(s_state.display); }
	Window XWindow() { return reinterpret_cast<Window>(s_state.window); }

	bool EmbedWindow()
	{
		XReparentWindow(X(), XWindow(), static_cast<Window>(s_state.parent), 0, 0);
		XFlush(X());
		return true;
	}

	void GiveOwnImage() {}

	void PlaceWindow()
	{
		XMoveResizeWindow(X(), XWindow(), s_state.bx, s_state.by, static_cast<unsigned>(s_state.bw), static_cast<unsigned>(s_state.bh));
		XFlush(X());
	}

	void FocusNative()
	{
		XSetInputFocus(X(), XWindow(), RevertToParent, CurrentTime);
		XFlush(X());
	}

	void ShowNative(bool show)
	{
		if (show)
		{
			XMapRaised(X(), XWindow());
			XSync(X(), False);
			FocusNative();
		}
		else
		{
			XUnmapWindow(X(), XWindow());
			XFlush(X());
		}
	}

	void ApplyCursor() {}
#endif

	// a janela aparece quando o jogo já tem imagem, o app já disse o lugar dela e o menu do app não está aberto
	void ShowIfReady()
	{
		if (!s_state.window || !AdvanceRetro::IsEmbedded() || !s_state.drawn.load() || !s_state.have_bounds || s_state.hidden)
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

	// clicar no jogo devolve o teclado a ele; dois cliques valem a tela cheia do app
	void Click(bool left)
	{
		FocusNative();
		if (!left || s_state.mouse_plays)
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
		if (s_state.stopping)
			return;
		s_state.stopping = true;
		SendState("stopping");
		// se a saída travar, não deixa um programa invisível aberto atrás do app. O tempo dá para terminar de gravar o memory card
		std::thread([] {
			std::this_thread::sleep_for(std::chrono::seconds(12));
			Finish();
			std::_Exit(0);
		}).detach();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Pausa e estados salvos. Antes de pausar guarda uma imagem do jogo: é a miniatura do estado que a pessoa salvar no menu
	// ---------------------------------------------------------------------------------------------------------------
	std::string PauseImage() { return File::GetUserPath(D_CACHE_IDX) + "AdvanceRetro-pausa.png"; }

	std::string StateFile(int slot)
	{
		char number[8];
		std::snprintf(number, sizeof(number), ".s%02d", slot);
		return File::GetUserPath(D_STATESAVES_IDX) + SConfig::GetInstance().GetGameID() + number;
	}

	// o começo do arquivo confere? Um arquivo estragado (disco cheio, queda de luz) faria o Dolphin fechar ao tentar ler
	bool StateLooksGood(const std::string& file)
	{
		struct
		{
			State::StateHeaderLegacy legacy;
			State::StateHeaderVersion version;
		} header;
		File::IOFile f(file, "rb");
		if (!f.IsOpen() || !f.ReadBytes(&header, sizeof(header)))
			return false;
		constexpr u32 COOKIE = 0xBAADBABE; // o do Dolphin, somado à versão do estado
		const std::string id = SConfig::GetInstance().GetGameID();
		return header.legacy.lzo_size == 0 && header.version.version_cookie >= COOKIE && header.version.version_cookie < COOKIE + 1000 &&
			header.version.version_string_length < 256 && std::string_view(header.legacy.game_id, 6).starts_with(std::string_view(id).substr(0, 6));
	}

	void PauseNow()
	{
		s_state.pausing = false;
		Core::SetState(Core::System::GetInstance(), Core::State::Paused);
	}

	void StartPause()
	{
		if (s_state.pausing || s_state.stopping)
			return;
		if (Core::GetState(Core::System::GetInstance()) != Core::State::Running)
		{
			// ainda abrindo: quando começar, já começa pausado
			s_state.paused = true;
			if (Core::GetState(Core::System::GetInstance()) == Core::State::Paused)
				SendState("paused");
			return;
		}
		s_state.paused = true;
		File::Delete(PauseImage(), File::IfAbsentBehavior::NoConsoleWarning);
		if (!g_frame_dumper || !s_state.drawn.load())
		{
			PauseNow();
			return;
		}
		g_frame_dumper->SaveScreenshot(PauseImage());
		s_state.pausing = true;
		s_state.pause_deadline = Clock::now() + std::chrono::milliseconds(250);
	}

	void Resume()
	{
		s_state.paused = false;
		if (s_state.pausing)
		{
			s_state.pausing = false;
			SendState("running");
			return;
		}
		if (Core::GetState(Core::System::GetInstance()) == Core::State::Paused)
			Core::SetState(Core::System::GetInstance(), Core::State::Running);
		else if (s_state.running_sent)
			SendState("running");
	}

	void SaveSlot(int slot)
	{
		const std::string file = StateFile(slot), image = PauseImage();
		const bool with_image = s_state.paused && File::Exists(image);
		File::Delete(file + ".png", File::IfAbsentBehavior::NoConsoleWarning);
		State::Save(Core::System::GetInstance(), static_cast<u32>(slot));
		std::thread([slot, file, image, with_image] {
			// espera a gravação terminar: o app só mostra o estado na lista depois
			State::GetUnixTimeOfSlot(static_cast<u32>(slot));
			if (!File::Exists(file))
			{
				SendError("savestate", "não foi possível salvar o estado");
				return;
			}
			if (with_image)
				File::CopyRegularFile(image, file + ".png");
			Send("{\"ev\":\"saved\",\"slot\":" + std::to_string(slot) + "}");
		}).detach();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Ajustes que mudam com o jogo aberto. Nada é gravado na configuração do Dolphin: quem lembra é o app
	// ---------------------------------------------------------------------------------------------------------------
	struct Setting
	{
		std::string_view key;
		int min, max;
		void (*apply)(int);
	};

	const Setting SETTINGS[] = {
		{"efb_scale", 1, 8, [](int v) { Config::SetCurrent(Config::GFX_EFB_SCALE, v); }},
		{"vsync", 0, 1, [](int v) { Config::SetCurrent(Config::GFX_VSYNC, v != 0); }},
		{"show_fps", 0, 1, [](int v) { Config::SetCurrent(Config::GFX_SHOW_FPS, v != 0); }},
		{"speed", 0, 400, [](int v) { Config::SetCurrent(Config::MAIN_EMULATION_SPEED, static_cast<float>(v) / 100.0f); }},
		{"volume", 0, 100, [](int v) {
			Config::SetCurrent(Config::MAIN_AUDIO_VOLUME, v);
			AudioCommon::UpdateSoundStream(Core::System::GetInstance());
		}},
		{"aspect", 0, 2, [](int v) {
			s_state.aspect = v;
			static constexpr AspectMode MODES[] = {AspectMode::Auto, AspectMode::ForceWide, AspectMode::Stretch};
			Config::SetCurrent(Config::GFX_ASPECT_RATIO, MODES[v]);
			// 16:9 de verdade no GameCube: mostra mais cenário em vez de só esticar. O Wii já sabe fazer 16:9 sozinho
			Config::SetCurrent(Config::GFX_WIDESCREEN_HACK, v == 1 && !Core::System::GetInstance().IsWii());
		}},
		{"shader", 0, 3, [](int v) {
			static constexpr const char* NAMES[] = {"", "AdvanceRetro-TV", "AdvanceRetro-TV-antiga", "FXAA"};
			Config::SetCurrent(Config::GFX_ENHANCE_POST_SHADER, std::string(NAMES[v]));
		}},
		{"cursor", 0, 1, [](int v) { s_state.hide_cursor = v == 0; ApplyCursor(); }},
	};

	// leitura da memória do console para o placar dos torneios: só a memória principal (MEM1 e, no Wii, MEM2)
	void Peek(u32 addr, int len)
	{
		auto& system = Core::System::GetInstance();
		const u32 end = addr + static_cast<u32>(len);
		const bool mem1 = addr >= 0x80000000 && end <= 0x81800000, mem2 = addr >= 0x90000000 && end <= 0x94000000 && system.IsWii();
		if (!mem1 && !mem2)
		{
			SendError("peek", "endereço fora da memória do console");
			return;
		}
		const u8* data = Core::IsRunning(system) ? system.GetMemory().GetPointerForRange(addr & 0x3FFFFFFF, static_cast<size_t>(len)) : nullptr;
		if (!data)
		{
			SendError("peek", "nenhum jogo aberto");
			return;
		}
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

	void RemoteInput(int player, bool on, int mask, const std::array<int, 4>& axes)
	{
		Remote& r = s_in.remote[static_cast<size_t>(player - 1)];
		r.buttons.store(mask);
		for (size_t i = 0; i < 4; i++)
			r.axes[i].store(axes[i]);
		// entrou ou saiu: o controle dele é ligado (ou desligado) no console
		if (r.on.exchange(on) != on)
			s_state.controls_dirty = true;
	}

	void HandleCommand(const std::string& line)
	{
		const std::vector<std::string_view> w = SplitWords(line);
		if (w.empty())
			return;
		const std::string_view cmd = w[0];
		const size_t n = w.size();

		if (n == 1 && cmd == "pause")
		{
			SendAck(cmd);
			StartPause();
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
		else if (n == 1 && cmd == "pads")
		{
			s_state.controls_dirty = true;
			SendAck(cmd);
		}
		else if ((n == 7 || (n == 3 && w[2] == "off")) && cmd == "input")
		{
			// sem "ack": chegam dezenas por segundo
			const auto player = ParseInt(w[1], 1, PLAYERS);
			const auto mask = n == 3 ? std::optional<int>(0) : ParseInt(w[2], 0, 65535);
			std::array<int, 4> axes = {128, 128, 128, 128};
			bool ok = player && mask;
			for (size_t i = 3; ok && i < n; i++)
			{
				const auto v = ParseInt(w[i], 0, 255);
				ok = v.has_value();
				axes[i - 3] = v.value_or(128);
			}
			if (ok)
				RemoteInput(*player, n == 7, *mask, axes);
			else
				SendError(cmd, "botões inválidos");
		}
		else if (n == 1 && cmd == "screenshot")
		{
			if (Core::IsRunning(Core::System::GetInstance()))
			{
				Core::SaveScreenShot();
				SendAck(cmd);
			}
			else
			{
				SendError(cmd, "nenhum jogo aberto");
			}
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
			const bool first = !s_state.have_bounds;
			s_state.have_bounds = true;
			if (s_state.window && AdvanceRetro::IsEmbedded())
				PlaceWindow();
			if (first)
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
			else if (!Core::IsRunning(Core::System::GetInstance()))
			{
				SendError(cmd, "nenhum jogo aberto");
			}
			else if (cmd == "savestate")
			{
				SaveSlot(*slot);
				SendAck(cmd);
			}
			else if (!File::Exists(StateFile(*slot)))
			{
				SendError(cmd, "não há estado salvo neste espaço");
			}
			else if (!StateLooksGood(StateFile(*slot)))
			{
				SendError(cmd, "este estado salvo está estragado");
			}
			else
			{
				State::Load(Core::System::GetInstance(), static_cast<u32>(*slot));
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
		if (s_state.channel_lost.load() && !s_state.stopping)
		{
			WARN_LOG_FMT(COMMON, "AdvanceRetro: o canal com o app fechou; encerrando o jogo");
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
		const PerformanceMetrics& perf = Core::System::GetInstance().GetPerfMetrics();
		for (;;)
		{
			std::this_thread::sleep_for(std::chrono::seconds(1));
			if (s_state.drawn.load() && !s_state.paused.load() && !s_state.finished.load())
				Send("{\"ev\":\"perf\",\"fps\":" + JsonNumber(perf.GetFPS()) + ",\"vps\":" + JsonNumber(perf.GetVPS()) +
					 ",\"speed\":" + JsonNumber(perf.GetSpeed() * 100.0) + "}");
		}
	}

	// avisos do Dolphin: no lugar de uma caixa em inglês atrás do app, viram um aviso curto dentro dele
	bool OnAlert(const char*, const char* text, bool, Common::MsgType style)
	{
		static std::mutex mutex;
		static std::string last;
		static Clock::time_point when{};
		const std::string_view message = text;
		std::fprintf(stderr, "Dolphin: %s\n", text);
		if (style == Common::MsgType::Information)
			return true;
		const auto has = [message](std::string_view word) { return message.find(word) != std::string_view::npos; };
		if (has("AdvanceRetro: savestate"))
		{
			SendError("loadstate", "este estado salvo não abriu: ele é de outra versão do emulador ou está estragado");
			return true;
		}
		std::string ours = "O emulador deu um aviso neste jogo. Se a imagem parar, volte a um estado salvo ou abra o jogo de novo.";
		if (has("could not be opened") || has("is an invalid file") || has("not a valid") || has("not recognized"))
			ours = "Este arquivo não abriu: ele está incompleto ou não é um jogo de GameCube ou Wii.";
		else if (has("Vulkan") || has("Direct3D") || has("OpenGL") || has("graphics") || has("video backend"))
			ours = "A placa de vídeo não conseguiu abrir o jogo. Atualize o programa da placa de vídeo e tente de novo.";
		else if (has("IntCPU") || has("Invalid read") || has("Invalid write") || has("Unknown Opcode") || has("Unknown instruction"))
			ours = "O jogo travou. Se a imagem parar, volte a um estado salvo ou abra o jogo de novo.";
		else if (has("memory card") || has("Memory Card") || has("GCI"))
			ours = "O Dolphin teve um problema com o memory card. Confira os saves antes de continuar.";
		std::lock_guard lock(mutex);
		const auto now = Clock::now();
		if (ours == last && now - when < std::chrono::seconds(20))
			return true;
		last = ours;
		when = now;
		Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString(Shorten(ours, 180)) + "}");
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
		if (token.empty() || token.size() > 128 || !s_state.transport.Open(s_state.address))
			return false;
		s_state.connected.store(true, std::memory_order_release);
		Send("{\"ev\":\"hello\",\"token\":" + JsonString(token) + ",\"emu\":\"dolphin\",\"version\":" +
			JsonString(Shorten(Common::GetScmDescStr(), 60)) + ",\"embedded\":" + (AdvanceRetro::IsEmbedded() ? "true" : "false") +
			",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");
		return true;
	}
}  // namespace

void AdvanceRetro::Start(int& argc, char** argv)
{
	int out = 1;
	for (int i = 1; i < argc; i++)
	{
		const std::string_view arg = argv[i];
		if (arg == "--")
		{
			while (i < argc)
				argv[out++] = argv[i++];
		}
		else if (arg == "--ar-ipc" && i + 1 < argc)
		{
			s_state.address = argv[++i];
			s_state.requested = !s_state.address.empty();
		}
		else if (arg == "--ar-controles" && i + 1 < argc)
		{
			s_state.controls_file = argv[++i];
		}
		else if (arg == "--ar-parent" && i + 1 < argc)
		{
			char* end = nullptr;
			const unsigned long long handle = std::strtoull(argv[++i], &end, 10);
			s_state.parent = end && !*end ? handle : 0;
		}
		else
		{
			argv[out++] = argv[i];
		}
	}
	argc = out;
	if (!s_state.requested)
		return;
#ifdef _WIN32
	// o app manda pixels de verdade; sem isto o Windows os multiplicaria pela escala da tela (125%, 150%...)
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#endif
	if (!Connect())
	{
		std::fprintf(stderr, "AdvanceRetro: could not connect to the app\n");
		s_state.requested = false;
		return;
	}
	Common::RegisterMsgAlertHandler(OnAlert); // já agora: o Dolphin confere o arquivo do jogo antes de ler a configuração
	Send("{\"ev\":\"state\",\"state\":\"starting\",\"game\":\"\"}");
	std::thread(ReaderThread).detach();
	std::thread(PerfThread).detach();
	std::atexit(Finish);
}

bool AdvanceRetro::IsActive()
{
	return s_state.requested;
}

bool AdvanceRetro::IsEmbedded()
{
	return s_state.requested && s_state.parent != 0;
}

void AdvanceRetro::AttachWindow(void* display, void* window)
{
	if (!IsActive())
		return;
	s_state.display = display;
	s_state.window = window;
#ifndef _WIN32
	XSelectInput(X(), XWindow(), StructureNotifyMask | KeyPressMask | KeyReleaseMask | FocusChangeMask | PointerMotionMask |
		ButtonPressMask | ButtonReleaseMask);
	XkbSetDetectableAutoRepeat(X(), True, nullptr);
#endif
	if (IsEmbedded() && !EmbedWindow())
	{
		ERROR_LOG_FMT(COMMON, "AdvanceRetro: a janela do app não aceitou a do jogo; ele abre na janela do Dolphin");
		s_state.parent = 0;
		ShowNative(true);
	}
}

void AdvanceRetro::Configure()
{
	if (!IsActive())
		return;
	UICommon::CreateDirectories(); // estados salvos, capturas...: sem a janela do Dolphin, ninguém cria estas pastas
	Common::RegisterMsgAlertHandler(OnAlert);
	Config::SetCurrent(Config::MAIN_OSD_MESSAGES, false); // avisos em inglês por cima do jogo
	Config::SetCurrent(Config::MAIN_FULLSCREEN, false);
	// quem controla se o jogo ouve o teclado é a janela (o nosso aparelho); os controles valem sempre, como nos outros consoles do app
	Config::SetCurrent(Config::MAIN_INPUT_BACKGROUND_INPUT, true);
	if (IsEmbedded() && Config::Get(Config::MAIN_GFX_BACKEND).find("D3D") == std::string::npos)
		GiveOwnImage();

	s_hooks.push_back(Core::AddOnStateChangedCallback([](Core::State state) {
		if (state == Core::State::Paused)
			SendState("paused");
		else if (state == Core::State::Running && s_state.running_sent)
			SendState("running");
	}));
	s_hooks.push_back(GetVideoEvents().after_present_event.Register([](PresentInfo&) {
		if (!s_state.drawn.load(std::memory_order_relaxed))
			s_state.drawn.store(true);
	}));
	InputConfig::s_load_instead = LoadInstead;
	s_hooks.push_back(g_controller_interface.RegisterDevicesChangedCallback([] { s_state.controls_dirty = true; }));
	State::SetOnAfterLoadCallback([] { Send("{\"ev\":\"loaded\"}"); });
}

bool AdvanceRetro::Tick()
{
	if (!IsActive())
		return true;
	const auto now = Clock::now();
	if (!s_state.ticking.exchange(true))
		s_state.last_tick = now;
	const float seconds = std::min(std::chrono::duration<float>(now - s_state.last_tick).count(), 0.1f);
	s_state.last_tick = now;

	DrainCommands();
	if (s_state.stopping)
		return false;
	if (s_state.controls_dirty.exchange(false) && !BuildControls())
		SendError("pads", "o arquivo de controles não abriu");
	PointWithSticks(seconds);
	if (s_state.pausing && (now > s_state.pause_deadline || File::Exists(PauseImage())))
		PauseNow();
	if (s_state.drawn.load() && !s_state.running_sent)
	{
		s_state.running_sent = true;
		if (s_state.aspect == 1)
			std::find_if(std::begin(SETTINGS), std::end(SETTINGS), [](const Setting& s) { return s.key == "aspect"; })->apply(1); // só agora se sabe se é Wii
		Send("{\"ev\":\"progress\",\"text\":\"\",\"done\":0,\"total\":0}");
		SendState("running");
		ShowIfReady();
		if (s_state.paused)
			PauseNow();
	}
	return true;
}

void AdvanceRetro::BootFailed()
{
	if (!IsActive())
		return;
	Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString("Este jogo não abriu: o arquivo está incompleto ou não é de GameCube ou Wii.") + "}");
	Finish();
}

void AdvanceRetro::End(int code)
{
	if (!IsActive())
		return;
	Finish();
	std::fflush(nullptr);
	std::_Exit(code);
}

#ifdef _WIN32
bool AdvanceRetro::HandleMessage(void* window, unsigned message, unsigned long long wparam, long long lparam, long long* result)
{
	if (!IsActive() || !s_state.window || window != s_state.window)
		return false;
	const HWND hwnd = static_cast<HWND>(window);
	*result = 0;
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
			return true;
		}
		SetKey(wparam, down);
		return true;
	}
	case WM_CHAR:
	case WM_SYSCHAR: // sem isto o Windows apita a cada Alt+tecla
		return true;
	case WM_KILLFOCUS:
		ReleaseKeys();
		return true;
	case WM_MOUSEMOVE:
		PointWithMouse(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
		return true;
	case WM_LBUTTONDOWN:
	case WM_RBUTTONDOWN:
	case WM_MBUTTONDOWN:
	{
		Click(message == WM_LBUTTONDOWN);
		SetCapture(hwnd);
		s_in.mouse[message == WM_LBUTTONDOWN ? 0 : message == WM_RBUTTONDOWN ? 1 : 2].store(true);
		return true;
	}
	case WM_LBUTTONUP:
	case WM_RBUTTONUP:
	case WM_MBUTTONUP:
		s_in.mouse[message == WM_LBUTTONUP ? 0 : message == WM_RBUTTONUP ? 1 : 2].store(false);
		if (!s_in.mouse[0].load() && !s_in.mouse[1].load() && !s_in.mouse[2].load())
			ReleaseCapture();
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
bool AdvanceRetro::HandleX11Event(void* pointer)
{
	if (!IsActive() || !s_state.window)
		return false;
	XEvent& event = *static_cast<XEvent*>(pointer);
	switch (event.type)
	{
	case KeyPress:
	case KeyRelease:
	{
		const bool down = event.type == KeyPress;
		const KeySym symbol = XLookupKeysym(&event.xkey, 0);
		if (symbol == XK_Escape || (symbol >= XK_F1 && symbol <= XK_F12))
		{
			if (down && symbol == XK_Escape)
				SendEscape();
			else if (down)
				SendKey(static_cast<int>(symbol - XK_F1) + 1);
			return true;
		}
		SetKey(symbol, down);
		return true;
	}
	case FocusOut:
		ReleaseKeys();
		return true;
	case FocusIn:
		return true;
	case MotionNotify:
		PointWithMouse(event.xmotion.x, event.xmotion.y);
		return true;
	case ButtonPress:
	case ButtonRelease:
	{
		const unsigned button = event.xbutton.button;
		if (event.type == ButtonPress)
			Click(button == 1);
		if (button >= 1 && button <= 3)
			s_in.mouse[button == 1 ? 0 : button == 3 ? 1 : 2].store(event.type == ButtonPress);
		return true;
	}
	default:
		return false;
	}
}
#endif
