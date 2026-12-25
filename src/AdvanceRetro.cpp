// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: MPL-2.0

// AdvanceRetro: modo integrado do Wii U (veja AdvanceRetro.h). Escrito com ajuda de IA (AI-assisted).

#include "AdvanceRetro.h"
#include "WindowSystem.h"

#include "Cafe/Account/Account.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/TitleList/TitleInfo.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cemu/ncrypto/ncrypto.h"
#include "audio/IAudioAPI.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/NetworkSettings.h"
#include "input/InputManager.h"
#include "input/api/Controller.h"
#include "input/emulated/ProController.h"
#include "input/emulated/VPADController.h"
#include "input/emulated/WiimoteController.h"
#include "input/motion/MotionHandler.h"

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
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <png.h>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <X11/Xlib.h>
#undef None
#undef Bool
#undef Status
#undef Success
#endif

// do main.cpp do Cemu
void CemuCommonInit();

// o relógio do console
uint64 PPCTimer_getFromRDTSC();

// quem recebe o som do jogo (snd_core)
namespace snd_core
{
	void AXOut_updateDevicePlayState(bool isPlaying);
}

namespace
{
	using u32 = uint32_t;

	constexpr size_t MAX_LINE = 4096;
	constexpr int PROTOCOL_VERSION = 1; // do canal do Wii U (o "emu" do hello diz de quem é)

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

	enum Layout : int { TvOnly, GamepadOnly, Corner, SideBySide, LAYOUTS };

	struct State_
	{
		std::string address;
		std::string controls_file;
		std::string language;
		std::string game;
		unsigned long long parent = 0;
		bool requested = false;

		Transport transport;
		std::atomic_bool connected{false};
		std::atomic_bool finished{false}; // já mandou o "bye"
		std::atomic_bool ticking{false}; // o laço principal já está rodando
		std::atomic_bool channel_lost{false};
		std::atomic_bool stopping{false};
		std::atomic_uint speed{100};
		std::atomic_int layout{TvOnly};
		std::atomic_bool redraw{false};

		// pausa: as threads do console esperam aqui
		std::atomic_bool paused{false};
		std::mutex pause_mutex;
		std::condition_variable pause_wake;

		// comandos lidos do canal, esperando a thread principal
		std::mutex queue_mutex;
		std::deque<std::string> queue;

		// o que as outras threads pedem à principal
		std::atomic_bool drawn{false}; // o jogo já mostrou o primeiro quadro
		std::atomic_bool booting{false}; // abrindo (ou reabrindo) o jogo
		std::atomic_bool game_over{false}; // o próprio jogo terminou
		std::atomic_bool failed{false}; // não abriu: a mensagem já foi

		// só a thread da placa de vídeo mexe
		bool frame_tv = false, frame_gamepad = false;
		const AdvanceRetro::Area* clip = nullptr;

		// só a thread principal mexe daqui para baixo
		SDL_Window* window = nullptr;
		int bx = 0, by = 0, bw = 1, bh = 1; // lugar da janela: pixels físicos, relativos à área do app
		bool have_bounds = false;
		bool shown = false;
		bool hidden = false;
		bool hide_cursor = false;
		bool running_sent = false;
		bool touching = false; // o clique que está apertado é um toque na tela do GamePad
		bool far_touch = false; // o toque é de quem joga pelo celular
		int players = 1; // controles ligados no console
		Clock::time_point last_click{};
		std::map<std::string, int, std::less<>> settings;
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
	// o código do jogo no console, como os do Wii U são escritos: "00050000-101C9500"
	std::string GameCode()
	{
		if (!CafeSystem::IsTitleRunning())
			return {};
		const uint64 id = CafeSystem::GetForegroundTitleId();
		char code[24];
		std::snprintf(code, sizeof(code), "%08X-%08X", static_cast<u32>(id >> 32), static_cast<u32>(id));
		return code;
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

	void Notice(std::string_view message)
	{
		Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString(Shorten(std::string(message), 180)) + "}");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Controles. O teclado chega pela janela do jogo; os controles de verdade, pelo SDL (Xbox, PlayStation, Switch Pro...); e quem
	// joga de longe, pelo canal. Tudo passa pela lista de ligações do app e vira os botões do Wii U. A configuração de controles do
	// Cemu não é usada nem mudada. Só a thread principal mexe aqui; o console lê o resultado pronto (s_out)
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
		LUp, LDown, LLeft, LRight, RUp, RDown, RLeft, RRight, ANALOGS, // alavancas: valem de 0 a 1
		CA = ANALOGS, CB, CX, CY, CL, CR, CZL, CZR, CPlus, CMinus, CUp, CDown, CLeft, CRight, CStickL, CStickR, CHome, CMic, CScreen, CONTROLS
	};
	constexpr const char* CONTROL_NAMES[] = {"LStick/Up", "LStick/Down", "LStick/Left", "LStick/Right", "RStick/Up", "RStick/Down", "RStick/Left",
		"RStick/Right", "A", "B", "X", "Y", "L", "R", "ZL", "ZR", "Plus", "Minus", "Up", "Down", "Left", "Right", "StickL", "StickR", "Home", "Mic", "Screen"};
	static_assert(std::size(CONTROL_NAMES) == CONTROLS);
	using Bindings = std::array<std::vector<Source>, CONTROLS>;
	std::array<Bindings, PLAYERS>& s_bindings = *new std::array<Bindings, PLAYERS>;
	int s_min_players = 1;
	bool s_screen_down = false; // o botão de trocar de tela já estava apertado

	// o que o console vê de cada jogador
	struct Out
	{
		std::atomic<u32> buttons{0};
		std::array<std::atomic<float>, 4> axis{}; // LX LY RX RY, com + para cima
		std::atomic_bool rumble{false};
		bool rumbling = false; // só a thread principal
		std::mutex motion_mutex;
		bool motion = false;
		WiiUMotionHandler handler;
		MotionSample sample;
		uint64 motion_at = 0;
		std::array<float, 3> accel{}, gyro{};
	};
	std::array<Out, PLAYERS>& s_out = *new std::array<Out, PLAYERS>;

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

	void ChangeLayout(int layout);

	// junta tudo e deixa pronto para o console
	void ApplyInputs()
	{
		const bool playing = !s_state.paused.load() && !s_state.stopping.load() && !CafeSystem::IsTextInputActive();
		bool screen = false;
		for (size_t player = 0; player < PLAYERS; player++)
		{
			std::array<double, CONTROLS> value{};
			for (size_t i = 0; playing && i < CONTROLS; i++)
			{
				for (const Source& source : s_bindings[player][i])
					value[i] = std::max(value[i], Read(source, player));
			}
			u32 buttons = 0;
			for (size_t i = ANALOGS; i < CONTROLS; i++)
				buttons |= value[i] > 0.4 ? 1u << (i - ANALOGS) : 0u;
			screen = screen || value[CScreen] > 0.4;
			Out& out = s_out[player];
			for (size_t side = 0; side < 2; side++)
			{
				const size_t from = side * 4;
				const double x = value[from + LRight] - value[from + LLeft], y = value[from + LUp] - value[from + LDown];
				// folga no meio (controle gasto não anda sozinho) e o curso todo até a borda. A alavanca do Wii U anda num círculo
				constexpr double DEADZONE = 0.12;
				const double size = std::sqrt(x * x + y * y);
				const double scale = size <= DEADZONE ? 0.0 : std::min(1.0, (size - DEADZONE) / (0.95 - DEADZONE)) / size;
				out.axis[side * 2].store(static_cast<float>(x * scale));
				out.axis[side * 2 + 1].store(static_cast<float>(y * scale));
			}
			out.buttons.store(buttons);
		}
		if (screen && !s_screen_down)
		{
			const int next = s_state.layout.load() == GamepadOnly ? TvOnly : GamepadOnly;
			ChangeLayout(next);
			Send("{\"ev\":\"screen\",\"layout\":" + std::to_string(next) + "}");
		}
		s_screen_down = screen;
	}

	// um controle do Cemu que lê o que o app juntou
	class AppController final : public ControllerBase
	{
	public:
		explicit AppController(size_t player) : ControllerBase(fmt::format("advanceretro{}", player + 1), "AdvanceRetro"), m_player(player)
		{
			Settings settings;
			settings.axis.deadzone = settings.rotation.deadzone = settings.trigger.deadzone = 0.0f; // a folga já foi tirada
			settings.motion = true;
			settings.rumble = 1.0f;
			set_settings(settings);
		}
		std::string_view api_name() const override { return "Keyboard"; }
		InputAPI::Type api() const override { return InputAPI::Keyboard; }
		bool is_connected() override { return true; }
		ControllerState raw_state() override
		{
			ControllerState state;
			if (!is_calibrated()) // a primeira leitura vira o "parado" dele: não pode ter nada apertado
				return state;
			const Out& out = s_out[m_player];
			const u32 buttons = out.buttons.load();
			for (u32 i = 0; i < CONTROLS - ANALOGS; i++)
			{
				if ((buttons >> i) & 1)
					state.buttons.SetButtonState(kButton0 + i, true);
			}
			state.axis = {out.axis[0].load(), out.axis[1].load()};
			state.rotation = {out.axis[2].load(), out.axis[3].load()};
			return state;
		}
		bool has_motion() override { return s_out[m_player].motion; }
		MotionSample get_motion_sample() override
		{
			std::lock_guard lock(s_out[m_player].motion_mutex);
			return s_out[m_player].sample;
		}
		bool has_rumble() override { return true; }
		void start_rumble() override { s_out[m_player].rumble.store(true); }
		void stop_rumble() override { s_out[m_player].rumble.store(false); }

	private:
		size_t m_player;
	};

	constexpr uint64 Button(Control control) { return kButton0 + (control - ANALOGS); }

	template <typename T>
	void MapPad(const EmulatedControllerPtr& pad, const ControllerPtr& from)
	{
		const std::pair<uint64, uint64> map[] = {{T::kButtonId_A, Button(CA)}, {T::kButtonId_B, Button(CB)}, {T::kButtonId_X, Button(CX)},
			{T::kButtonId_Y, Button(CY)}, {T::kButtonId_L, Button(CL)}, {T::kButtonId_R, Button(CR)}, {T::kButtonId_ZL, Button(CZL)},
			{T::kButtonId_ZR, Button(CZR)}, {T::kButtonId_Plus, Button(CPlus)}, {T::kButtonId_Minus, Button(CMinus)}, {T::kButtonId_Up, Button(CUp)},
			{T::kButtonId_Down, Button(CDown)}, {T::kButtonId_Left, Button(CLeft)}, {T::kButtonId_Right, Button(CRight)},
			{T::kButtonId_StickL, Button(CStickL)}, {T::kButtonId_StickR, Button(CStickR)}, {T::kButtonId_Home, Button(CHome)},
			{T::kButtonId_StickL_Up, kAxisYP}, {T::kButtonId_StickL_Down, kAxisYN}, {T::kButtonId_StickL_Left, kAxisXN}, {T::kButtonId_StickL_Right, kAxisXP},
			{T::kButtonId_StickR_Up, kRotationYP}, {T::kButtonId_StickR_Down, kRotationYN}, {T::kButtonId_StickR_Left, kRotationXN},
			{T::kButtonId_StickR_Right, kRotationXP}};
		for (const auto& [to, button] : map)
			pad->set_mapping(to, from, button);
	}

	void MapRemote(const EmulatedControllerPtr& pad, const ControllerPtr& from, bool nunchuk)
	{
		using T = WiimoteController;
		// deitado, o direcional do Wii Remote fica virado: para cima na mão de quem joga é o "direita" dele
		const std::pair<uint64, uint64> map[] = {{T::kButtonId_A, Button(CA)}, {T::kButtonId_B, Button(CZR)}, {T::kButtonId_1, Button(CY)},
			{T::kButtonId_2, Button(CB)}, {T::kButtonId_Plus, Button(CPlus)}, {T::kButtonId_Minus, Button(CMinus)}, {T::kButtonId_Home, Button(CHome)},
			{T::kButtonId_Up, Button(nunchuk ? CUp : CLeft)}, {T::kButtonId_Down, Button(nunchuk ? CDown : CRight)},
			{T::kButtonId_Left, Button(nunchuk ? CLeft : CDown)}, {T::kButtonId_Right, Button(nunchuk ? CRight : CUp)},
			{T::kButtonId_Nunchuck_Z, Button(CZL)}, {T::kButtonId_Nunchuck_C, Button(CL)}, {T::kButtonId_Nunchuck_Up, kAxisYP},
			{T::kButtonId_Nunchuck_Down, kAxisYN}, {T::kButtonId_Nunchuck_Left, kAxisXN}, {T::kButtonId_Nunchuck_Right, kAxisXP}};
		for (const auto& [to, button] : map)
			pad->set_mapping(to, from, button);
		std::static_pointer_cast<WiimoteController>(pad)->set_device_type(nunchuk ? kWAPDevFreestyle : kWAPDevCore);
	}

	int Chosen(std::string_view key, int common)
	{
		const auto it = s_state.settings.find(key);
		return it == s_state.settings.end() ? common : it->second;
	}

	std::string s_plugged; // o que está ligado no console agora, para não desligar e ligar sem precisar

	// liga no console o controle de cada jogador
	void PlugControllers()
	{
		int players = s_min_players;
		for (size_t i = 0; i < PLAYERS; i++)
		{
			if (s_in.pads[i].handle || s_in.remotes[i].on)
				players = std::max(players, static_cast<int>(i) + 1);
		}
		s_state.players = std::max(s_state.players, players); // um controle que sai não é desligado: muitos jogos param e reclamam
		const int mode = Chosen("controls", 0);
		const std::string plugged = std::to_string(mode) + "/" + std::to_string(s_state.players);
		if (plugged == s_plugged)
			return;
		s_plugged = plugged;
		auto& input = InputManager::instance();
		for (size_t i = 0; i < PLAYERS; i++)
		{
			if (i >= static_cast<size_t>(s_state.players))
			{
				if (input.get_controller(i))
					input.delete_controller(i);
				continue;
			}
			const auto type = i == 0 && mode != 3 ? EmulatedController::Type::VPAD : mode == 1 || mode == 2 ? EmulatedController::Type::Wiimote : EmulatedController::Type::Pro;
			if (const auto now = input.get_controller(i); now && now->type() == type && type != EmulatedController::Type::Wiimote)
				continue;
			const auto from = std::make_shared<AppController>(i);
			const auto pad = input.set_controller(i, type, from);
			if (!pad)
				continue;
			pad->clear_mappings();
			if (type == EmulatedController::Type::VPAD)
			{
				MapPad<VPADController>(pad, from);
				pad->set_mapping(VPADController::kButtonId_Mic, from, Button(CMic));
			}
			else if (type == EmulatedController::Type::Pro)
				MapPad<ProController>(pad, from);
			else
				MapRemote(pad, from, mode == 2);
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
	// lê o arquivo de controles do app
	bool BuildControls()
	{
		if (s_state.controls_file.empty())
			return true;
		std::string text;
		{
			std::ifstream file(_utf8ToPath(s_state.controls_file), std::ios::binary);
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
			const auto player = part.size() >= 4 && part[0] == "wiiu" ? ParseInt(part[1], 1, static_cast<int>(PLAYERS)) : std::nullopt;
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
	WindowSystem::WindowInfo& s_info = *new WindowSystem::WindowInfo{};

	void SendKey(int number) { Send("{\"ev\":\"key\",\"key\":\"F" + std::to_string(number) + "\"}"); }
	void SendEscape() { Send("{\"ev\":\"escape\"}"); }

	void NewSize(int w, int h)
	{
		if (w < 1 || h < 1)
			return;
		s_info.width = s_info.phys_width = w;
		s_info.height = s_info.phys_height = h;
		s_state.redraw = true;
	}

	void Press(CafeSystem::MouseButton button, bool down, int x, int y);
	void Move(int x, int y)
	{
		if (!s_state.far_touch) // o dedo de quem joga pelo celular está na tela: o mouse não o arrasta
			CafeSystem::NotifyMouseMove(false, x, y);
	}

#ifdef _WIN32
	HWND s_hwnd = nullptr;
	WNDPROC s_sdl_proc = nullptr;
	HWND NativeWindow() { return s_hwnd; }

	bool s_painting = false;

	// a janela é do SDL, mas quem atende o teclado e o mouse somos nós: dentro de outra janela, o SDL não percebe o foco
	LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
	{
		static WCHAR high = 0;
		const int x = GET_X_LPARAM(lparam), y = GET_Y_LPARAM(lparam);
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
				if (message == WM_KEYDOWN && CafeSystem::IsTextInputActive())
				{
					MSG typed{hwnd, message, wparam, lparam, GetMessageTime(), {}};
					TranslateMessage(&typed); // vira WM_CHAR, já com acento e maiúscula
				}
				if (!repeat)
					SetKey(wparam, down);
				return 0;
			}
			case WM_CHAR:
			{
				if (!CafeSystem::IsTextInputActive())
					return 0;
				const WCHAR c = static_cast<WCHAR>(wparam);
				if (IS_HIGH_SURROGATE(c))
				{
					high = c;
					return 0;
				}
				const u32 letter = IS_LOW_SURROGATE(c) && high ? 0x10000u + ((high - 0xD800u) << 10) + (c - 0xDC00u) : c;
				high = 0;
				CafeSystem::NotifyTextInput(letter);
				return 0;
			}
			case WM_SYSCHAR: // sem isto o Windows apita a cada Alt+tecla
			case WM_INPUT:
			case WM_DROPFILES:
			case WM_TOUCH:
				return 0;
			case WM_KILLFOCUS:
				ReleaseKeys();
				break;
			case WM_MOUSEMOVE:
				Move(x, y);
				return 0;
			case WM_MOUSEWHEEL:
				CafeSystem::NotifyMouseWheel(GET_WHEEL_DELTA_WPARAM(wparam));
				return 0;
			case WM_LBUTTONDOWN:
			case WM_RBUTTONDOWN:
			case WM_MBUTTONDOWN:
				if (message != WM_MBUTTONDOWN)
					SetCapture(hwnd);
				Press(message == WM_LBUTTONDOWN ? CafeSystem::MouseButton::Left : message == WM_RBUTTONDOWN ? CafeSystem::MouseButton::Right : CafeSystem::MouseButton::Middle, true, x, y);
				return 0;
			case WM_LBUTTONUP:
			case WM_RBUTTONUP:
			case WM_MBUTTONUP:
				if (!(wparam & (MK_LBUTTON | MK_RBUTTON)))
					ReleaseCapture();
				Press(message == WM_LBUTTONUP ? CafeSystem::MouseButton::Left : message == WM_RBUTTONUP ? CafeSystem::MouseButton::Right : CafeSystem::MouseButton::Middle, false, x, y);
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
			case WM_SIZE:
				NewSize(LOWORD(lparam), HIWORD(lparam));
				break;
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
		s_info.window_main.backend = WindowSystem::WindowHandleInfo::Backend::Windows;
		s_info.window_main.surface = s_hwnd;
		RECT area;
		GetClientRect(s_hwnd, &area);
		NewSize(area.right, area.bottom);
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
			cemuLog_log(LogType::Force, "AdvanceRetro: a janela do jogo ficou sem imagem própria (erro {})", GetLastError());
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
		const SDL_PropertiesID props = SDL_GetWindowProperties(s_state.window);
		s_xwindow = static_cast<Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
		if (!s_display)
			s_display = XOpenDisplay(nullptr);
		if (!s_display || !s_xwindow)
			return false;
		s_info.window_main.backend = WindowSystem::WindowHandleInfo::Backend::X11;
		s_info.window_main.display = s_display;
		s_info.window_main.surface = reinterpret_cast<void*>(s_xwindow);
		int w = 0, h = 0;
		SDL_GetWindowSizeInPixels(s_state.window, &w, &h);
		NewSize(w, h);
		return true;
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
		NewSize(s_state.bw, s_state.bh);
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

	bool IsEmbedded() { return s_state.requested && s_state.parent != 0; }

	// a janela aparece quando o jogo já tem imagem, o app já disse o lugar dela e o menu do app não está aberto
	void ShowIfReady()
	{
		if (!s_state.window || !IsEmbedded() || !s_state.running_sent || !s_state.have_bounds || s_state.hidden)
			return;
		PlaceWindow();
		if (!s_state.shown)
		{
			s_state.shown = true;
			ShowNative(true);
		}
	}

	// clicar no jogo devolve o teclado a ele. Na imagem do GamePad é um toque na tela dele; na da TV, dois cliques valem a tela cheia
	// do app. O botão direito, segurado, inclina o GamePad (como no Cemu comum)
	void Press(CafeSystem::MouseButton button, bool down, int x, int y)
	{
		if (down)
			FocusNative();
		if (button == CafeSystem::MouseButton::Middle)
			return;
		if (button == CafeSystem::MouseButton::Left && down)
		{
			sint32 ax = 0, ay = 0, aw = 0, ah = 0;
			LatteRenderTarget_getScreenImageArea(&ax, &ay, &aw, &ah, nullptr, nullptr, false);
			const bool visible = s_state.layout.load() != TvOnly;
			s_state.touching = !s_state.paused.load() && (CafeSystem::IsTextInputActive() || (visible && x >= ax && y >= ay && x < ax + aw && y < ay + ah));
			if (!s_state.touching)
			{
				const auto now = Clock::now();
				if (now - s_state.last_click < std::chrono::milliseconds(450))
				{
					SendKey(11);
					s_state.last_click = {};
				}
				else
					s_state.last_click = now;
				return;
			}
		}
		if (button == CafeSystem::MouseButton::Left && !std::exchange(s_state.touching, down))
			return;
		CafeSystem::NotifyMouseButton(false, button, down, x, y);
	}

	// a imagem do GamePad na janela. Largura 0: não está à vista
	void PadImage(sint32& x, sint32& y, sint32& w, sint32& h)
	{
		x = y = w = h = 0;
		if (s_state.layout.load() != TvOnly)
			LatteRenderTarget_getScreenImageArea(&x, &y, &w, &h, nullptr, nullptr, false);
	}

	// toque de quem joga pelo celular: x e y de 0 a 1000 dentro da tela do GamePad
	void FarTouch(bool down, int px, int py)
	{
		sint32 x, y, w, h;
		PadImage(x, y, w, h);
		down = down && w > 0 && h > 0 && !s_state.paused.load();
		if (!down && !s_state.far_touch)
			return;
		const sint32 mx = x + w * px / 1000, my = y + h * py / 1000;
		if (down && s_state.far_touch)
			CafeSystem::NotifyMouseMove(false, mx, my);
		else
			CafeSystem::NotifyMouseButton(false, CafeSystem::MouseButton::Left, down, mx, my);
		s_state.far_touch = down;
	}

	// onde a tela do GamePad está na janela, de 0 a 10000: quem joga pelo celular toca nela. w 0: não está à vista
	void SendTouchArea()
	{
		static std::array<sint32, 4> last{-1, 0, 0, 0};
		const sint32 width = s_info.phys_width, height = s_info.phys_height;
		std::array<sint32, 4> now{};
		sint32 x, y, w, h;
		PadImage(x, y, w, h);
		if (w > 0 && h > 0 && width > 0 && height > 0)
			now = {x * 10000 / width, y * 10000 / height, w * 10000 / width, h * 10000 / height};
		if (std::exchange(last, now) != now)
			Send("{\"ev\":\"touch\",\"x\":" + std::to_string(now[0]) + ",\"y\":" + std::to_string(now[1]) + ",\"w\":" + std::to_string(now[2]) + ",\"h\":" + std::to_string(now[3]) + "}");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Pausa, abertura, saída. O console roda em threads dele; abrir e fechar, que demoram, vão numa thread à parte: a principal não
	// pode parar de atender a janela, senão a do app pararia junto
	// ---------------------------------------------------------------------------------------------------------------
	void ReleasePause()
	{
		PPCTimer_getFromRDTSC(); // ainda em pausa: o relógio do console recomeça de agora, sem contar o tempo parado
		{
			std::lock_guard lock(s_state.pause_mutex);
			s_state.paused = false;
		}
		s_state.pause_wake.notify_all();
	}

	void SoundPlays(bool on)
	{
		if (s_state.running_sent)
			snd_core::AXOut_updateDevicePlayState(on);
	}

	void Pause()
	{
		if (s_state.running_sent)
			PPCTimer_getFromRDTSC(); // conta até aqui
		{
			std::lock_guard lock(s_state.pause_mutex);
			s_state.paused = true;
		}
		ApplyInputs(); // solta tudo
		SoundPlays(false);
		if (s_state.running_sent)
			SendState("paused");
	}

	void Resume()
	{
		ReleasePause();
		ApplyInputs();
		SoundPlays(true);
		if (s_state.running_sent)
			SendState("running");
	}

	void Quit(int code)
	{
		Finish();
		std::fflush(nullptr);
		std::_Exit(code);
	}

	void StopGame()
	{
		if (s_state.stopping.exchange(true))
			return;
		SendState("stopping");
		// se a saída travar, não deixa um programa invisível aberto atrás do app
		std::thread([] {
			std::this_thread::sleep_for(std::chrono::seconds(10));
			Quit(0);
		}).detach();
		ReleasePause();
		if (s_state.booting.load() || !s_state.drawn.load())
			Quit(0); // ainda abrindo: não há nada para guardar
		std::thread([] {
			CafeSystem::ShutdownTitle(); // fecha os arquivos do jogo e do save
			Quit(0);
		}).detach();
	}

	// não abriu: diz por quê e sai
	void Fail(std::string_view message)
	{
		if (s_state.failed.exchange(true))
			return;
		std::fprintf(stderr, "AdvanceRetro: %s\n", std::string(message).c_str());
		if (!s_state.stopping.load())
			Notice(message);
		s_state.game_over = true;
	}

	// a imagem do Cemu é ligada à janela a cada jogo que abre
	bool OpenGraphics()
	{
		if (!g_vulkan_available)
		{
			Fail("A placa de vídeo deste PC não tem o Vulkan, que o Wii U usa. Atualize o programa da placa de vídeo e tente de novo.");
			return false;
		}
		try
		{
			s_info.canvas_main = s_info.window_main;
			g_renderer = std::make_unique<VulkanRenderer>();
			VulkanRenderer::GetInstance()->InitializeSurface({s_info.phys_width.load(), s_info.phys_height.load()}, true);
			return true;
		}
		catch (const std::exception& e)
		{
			cemuLog_log(LogType::Force, "Error when initializing Vulkan renderer: {}", e.what());
			Fail("A placa de vídeo não conseguiu abrir o jogo. Atualize o programa da placa de vídeo e tente de novo.");
			return false;
		}
	}

	bool PrepareGame()
	{
		const fs::path path = _utf8ToPath(s_state.game);
		std::error_code ec;
		if (!fs::exists(path, ec))
		{
			Fail("O arquivo do jogo não foi encontrado.");
			return false;
		}
		TitleInfo title{path};
		CafeSystem::PREPARE_STATUS_CODE result;
		if (title.IsValid())
		{
			CafeTitleList::AddTitleFromPath(path);
			TitleId base;
			if (!CafeTitleList::FindBaseTitleId(title.GetAppTitleId(), base))
			{
				Fail("Isto é só uma atualização ou um extra: falta o jogo em si.");
				return false;
			}
			result = CafeSystem::PrepareForegroundTitle(base);
		}
		else
		{
			const CafeTitleFileType type = DetermineCafeSystemFileType(path);
			if (type != CafeTitleFileType::RPX && type != CafeTitleFileType::ELF)
			{
				Fail(title.GetInvalidReason() == TitleInfo::InvalidReason::NO_DISC_KEY || title.GetInvalidReason() == TitleInfo::InvalidReason::NO_TITLE_TIK ?
					"Este jogo está trancado e falta a chave dele. Use a cópia feita do seu disco, já aberta (.wua)." :
					"Este jogo não abriu: o arquivo está incompleto ou não é um jogo de Wii U.");
				return false;
			}
			result = CafeSystem::PrepareForegroundTitleFromStandaloneRPX(path);
		}
		if (result != CafeSystem::PREPARE_STATUS_CODE::SUCCESS)
		{
			Fail("Este jogo não abriu: o arquivo está incompleto ou não é um jogo de Wii U.");
			return false;
		}
		return true;
	}

	void Launch()
	{
		if (!PrepareGame() || !OpenGraphics())
			return;
		CafeSystem::LaunchForegroundTitle();
		s_state.booting = false;
	}

	bool MakeFolders(const fs::path& mlc)
	{
		std::error_code ec;
		for (const char* folder : {"sys", "usr", "usr/title/00050000", "usr/title/0005000c", "usr/title/0005000e",
				 "usr/save/00050010/1004a000/user/common/db", "usr/save/00050010/1004a100/user/common/db", "usr/save/00050010/1004a200/user/common/db",
				 "sys/title/0005001b/1005c000/content"})
		{
			fs::create_directories(mlc / folder, ec);
			if (!fs::is_directory(mlc / folder, ec))
				return false;
		}
		// os mesmos arquivos de idioma e país que o Cemu comum cria
		const fs::path lists = mlc / "sys/title/0005001b/1005c000/content";
		if (!fs::exists(lists / "language.txt", ec))
		{
			std::ofstream file(lists / "language.txt");
			for (const char* lang : {"ja", "en", "fr", "de", "it", "es", "zh", "ko", "nl", "pt", "ru", "zh"})
				file << '"' << lang << "\",\n";
		}
		if (!fs::exists(lists / "country.txt", ec))
		{
			std::ofstream file(lists / "country.txt");
			for (sint32 i = 0; i < NCrypto::GetCountryCount(); i++)
			{
				const std::string code = NCrypto::GetCountryAsString(i);
				if (code == "NN")
					file << "NULL,\n";
				else
					file << '"' << code << "\",\n";
			}
		}
		const fs::path test = mlc / "writetestdummy";
		const bool ok = std::ofstream(test).is_open();
		fs::remove(test, ec);
		return ok;
	}

	fs::path ProgramPath()
	{
#ifdef _WIN32
		std::wstring path(4096, L'\0');
		path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
		return path;
#else
		std::error_code ec;
		return fs::read_symlink("/proc/self/exe", ec);
#endif
	}

	// as mesmas pastas do Cemu comum: os saves, as atualizações, os pacotes gráficos e o keys.txt da pessoa são os mesmos. Só o cache de
	// imagens e a lista de jogos são daqui, porque a versão é outra e um estragaria o do outro
	bool FindFolders()
	{
		const fs::path exe = ProgramPath(), here = exe.parent_path();
		std::error_code ec;
		bool portable = true;
		fs::path user = here / "portable";
		if (!fs::is_directory(user, ec))
		{
			portable = fs::exists(here / "settings.xml", ec);
			user = here;
		}
		if (!portable)
		{
#ifdef _WIN32
			PWSTR roaming = nullptr;
			if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming)))
				return false;
			user = fs::path(roaming) / "Cemu";
			CoTaskMemFree(roaming);
#else
			const char* const data = std::getenv("XDG_DATA_HOME");
			const char* const home = std::getenv("HOME");
			user = (data && *data ? fs::path(data) : fs::path(home ? home : "/tmp") / ".local/share") / "Cemu";
#endif
		}
		std::set<fs::path> failed;
		ActiveSettings::SetPaths(portable, exe, user, user, user / "AdvanceRetro", here, failed);
		return failed.empty();
	}

	struct Language
	{
		std::string_view code;
		CafeConsoleLanguage value;
	};
	constexpr Language LANGUAGES[] = {{"ja", CafeConsoleLanguage::JA}, {"en", CafeConsoleLanguage::EN}, {"fr", CafeConsoleLanguage::FR}, {"de", CafeConsoleLanguage::DE},
		{"it", CafeConsoleLanguage::IT}, {"es", CafeConsoleLanguage::ES}, {"zh", CafeConsoleLanguage::ZH}, {"ko", CafeConsoleLanguage::KO},
		{"nl", CafeConsoleLanguage::NL}, {"pt", CafeConsoleLanguage::PT}, {"ru", CafeConsoleLanguage::RU}, {"tw", CafeConsoleLanguage::TW}};

	// o que o modo integrado precisa por cima da configuração da pessoa. Nada disso é gravado: o nome do arquivo passa a ser outro
	void ForceConfig()
	{
		auto& config = GetConfig();
		config.graphic_api = kVulkan;
		config.play_boot_sound = false;
		config.render_upside_down = false;
		config.crash_dump = CrashDump::Disabled;
		config.overlay.position = ScreenPosition::kDisabled; // o contador é do app
		config.notification.position = ScreenPosition::kDisabled; // os avisos do Cemu são em inglês
		config.emulated_usb_devices.emulate_keyboard = false; // o teclado é dos controles
		config.emulated_usb_devices.emulate_mouse = false;
#ifdef _WIN32
		if (config.audio_api != IAudioAPI::XAudio2)
			config.tv_device = L"default"; // o nome da saída escolhida é de outro tipo de som
		config.audio_api = IAudioAPI::XAudio2;
#else
		config.audio_api = IAudioAPI::Cubeb;
		config.tv_device = L"default";
#endif
		if (config.tv_device.empty())
			config.tv_device = L"default";
		config.pad_device = L"default"; // o som que sai do GamePad: no volume que o app pedir
		config.pad_volume = 0;
		config.tv_volume = 100;
		for (const Language& language : LANGUAGES)
		{
			if (language.code == s_state.language)
				config.console_language = language.value;
		}
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Ajustes que mudam com o jogo aberto. Nada é gravado na configuração do Cemu: quem lembra é o app
	// ---------------------------------------------------------------------------------------------------------------
	void SetVolume(int volume, bool gamepad)
	{
		(gamepad ? GetConfig().pad_volume : GetConfig().tv_volume) = volume;
		if (gamepad)
			g_padVolume = volume;
		std::shared_lock lock(g_audioMutex);
		if (const auto& out = gamepad ? g_padAudio : g_tvAudio)
			out->SetVolume(volume);
	}

	void ChangeLayout(int layout)
	{
		s_state.layout = layout;
		s_state.redraw = true;
	}

	struct Setting
	{
		std::string_view key;
		int min, max;
		void (*apply)(int);
	};
	const Setting SETTINGS[] = {
		{"screen", 0, LAYOUTS - 1, ChangeLayout},
		{"speed", 0, 400, [](int v) { s_state.speed = v == 0 ? 300u : static_cast<unsigned>(std::max(v, 10)); }},
		{"volume", 0, 100, [](int v) { SetVolume(v, false); }},
		{"volume_pad", 0, 100, [](int v) { SetVolume(v, true); }},
		{"aspect", 0, 1, [](int v) {
			GetConfig().fullscreen_scaling = v == 1 ? kStretch : kKeepAspectRatio;
			s_state.redraw = true;
		}},
		{"filter", 0, 3, [](int v) {
			constexpr int FILTERS[] = {kLinearFilter, kBicubicFilter, kBicubicHermiteFilter, kNearestNeighborFilter};
			GetConfig().upscale_filter = FILTERS[v];
			s_state.redraw = true;
		}},
		{"vsync", 0, 1, [](int v) { GetConfig().vsync = v; }},
		{"controls", 0, 3, [](int) { PlugControllers(); }},
		{"cursor", 0, 1, [](int v) {
			s_state.hide_cursor = v == 0;
			ApplyCursor();
		}},
	};

	// abre tudo: roda numa thread própria
	void Boot()
	{
#ifdef _WIN32
		(void)CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
#endif
		SetThreadName("AdvanceRetro");
		if (!FindFolders())
		{
			Fail("O emulador não conseguiu gravar na pasta dele.");
			return;
		}
		const fs::path settings = ActiveSettings::GetConfigPath("settings.xml");
		GetConfigHandle().SetFilename(settings.generic_wstring());
		std::error_code ec;
		if (fs::exists(settings, ec))
			GetConfigHandle().Load();
		NetworkConfig::LoadOnce();
		if (!MakeFolders(ActiveSettings::GetMlcPath()))
		{
			Fail("O emulador não conseguiu gravar na pasta do console (mlc01).");
			return;
		}
		ActiveSettings::Init();
		LatteOverlay_init();
		CemuCommonInit(); // lê a configuração de novo
		GetConfigHandle().SetFilename(ActiveSettings::GetCachePath("settings.xml").generic_wstring());
		ForceConfig();
		InitializeGlobalVulkan();
		{
			// o que o app já tinha pedido, com a configuração pronta. A thread principal espera (s_state.booting)
			for (const Setting& setting : SETTINGS)
			{
				if (setting.key == "cursor" || setting.key == "controls")
					continue;
				if (const auto it = s_state.settings.find(setting.key); it != s_state.settings.end())
					setting.apply(it->second);
			}
			PlugControllers();
		}
		Launch();
	}

	// desliga e liga: roda numa thread própria
	void Reboot()
	{
		SetThreadName("AdvanceRetro");
		CafeSystem::ShutdownTitle();
		Launch();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Captura: a imagem inteira do jogo, sem nada por cima
	// ---------------------------------------------------------------------------------------------------------------
	std::optional<std::string> SavePicture(const std::vector<uint8>& rgb, int width, int height, bool)
	{
		const auto fail = [] {
			SendError("screenshot", "não foi possível salvar a captura");
			return std::nullopt;
		};
		std::error_code ec;
		const fs::path dir = ActiveSettings::GetUserDataPath("capturas");
		fs::create_directories(dir, ec);
		char name[64];
		const std::time_t now = std::time(nullptr);
		std::strftime(name, sizeof(name), "WiiU-%Y-%m-%d_%H-%M-%S", std::localtime(&now));
		fs::path path = dir / (std::string(name) + ".png");
		for (int i = 2; i < 20 && fs::exists(path, ec); i++)
			path = dir / (std::string(name) + "_" + std::to_string(i) + ".png");
		png_image image{};
		image.version = PNG_IMAGE_VERSION;
		image.width = static_cast<png_uint_32>(width);
		image.height = static_cast<png_uint_32>(height);
		image.format = PNG_FORMAT_RGB;
		if (width < 1 || height < 1 || rgb.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 3)
			return fail();
		std::vector<char> png(PNG_IMAGE_PNG_SIZE_MAX(image));
		png_alloc_size_t size = png.size();
		if (!png_image_write_to_memory(&image, png.data(), &size, 0, rgb.data(), 0, nullptr))
			return fail();
		std::ofstream file(path, std::ios::binary);
		file.write(png.data(), static_cast<std::streamsize>(size));
		file.close();
		if (!file)
			return fail();
		SendAck("screenshot");
		return std::nullopt;
	}

	// leitura da memória do console para o placar dos torneios: só a memória dos jogos
	void Peek(u32 addr, int len)
	{
		if (addr < 0x10000000u || addr >= 0x50000000u || !memory_isAddressRangeAccessible(addr, static_cast<u32>(len)))
		{
			SendError("peek", "endereço fora da memória do console");
			return;
		}
		const uint8* const from = memory_getPointerFromVirtualOffset(addr);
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

	void HandleCommand(const std::string& line)
	{
		const std::vector<std::string_view> w = SplitWords(line);
		if (w.empty())
			return;
		const std::string_view cmd = w[0];
		const size_t n = w.size();
		const bool playing = s_state.running_sent && !s_state.booting.load();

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
				s_state.redraw = true;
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
			s_state.booting = true;
			s_state.drawn = false;
			ReleasePause();
			std::thread(Reboot).detach();
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "pads")
		{
			if (BuildControls())
			{
				if (!s_state.booting.load())
					PlugControllers();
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
			if (arrived && !s_state.booting.load())
				PlugControllers();
			ApplyInputs();
		}
		else if ((n == 3 || (n == 2 && w[1] == "off")) && cmd == "touch")
		{
			// sem "ack", como os botões
			const auto x = n == 3 ? ParseInt(w[1], 0, 1000) : std::optional<int>(0), y = n == 3 ? ParseInt(w[2], 0, 1000) : std::optional<int>(0);
			if (!x || !y)
			{
				SendError(cmd, "toque inválido");
				return;
			}
			FarTouch(n == 3, *x, *y);
		}
		else if (n == 1 && cmd == "screenshot")
		{
			if (!playing || !g_renderer)
			{
				SendError(cmd, "nenhum jogo aberto");
				return;
			}
			g_renderer->RequestScreenshot(SavePicture);
			s_state.redraw = true;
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
			if (s_state.window && IsEmbedded())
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
		else if (n == 3 && cmd == "peek")
		{
			const auto addr = ParseHex8(w[1]);
			const auto len = ParseInt(w[2], 1, 16);
			if (!addr || !len)
				SendError(cmd, "endereço inválido");
			else if (!playing)
				SendError(cmd, "nenhum jogo aberto");
			else
				Peek(*addr, *len);
		}
		else
		{
			SendError(cmd, "comando desconhecido");
		}
	}

	// os ajustes mexem na configuração do Cemu, que a thread que abre o jogo está lendo: enquanto ela trabalha, só passa o que não mexe
	bool CanRunNow(const std::string& line)
	{
		return !s_state.booting.load() || !(line.rfind("set ", 0) == 0 || line == "pads" || line == "screenshot" || line == "reset");
	}

	void DrainCommands()
	{
		while (!s_state.stopping.load())
		{
			std::string line;
			{
				std::lock_guard lock(s_state.queue_mutex);
				const auto it = std::find_if(s_state.queue.begin(), s_state.queue.end(), CanRunNow);
				if (it == s_state.queue.end())
					break;
				line = std::move(*it);
				s_state.queue.erase(it);
			}
			HandleCommand(line);
		}
		if (s_state.channel_lost.load() && !s_state.stopping.load())
		{
			cemuLog_log(LogType::Force, "AdvanceRetro: o canal com o app fechou; encerrando o jogo");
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
		Send("{\"ev\":\"hello\",\"token\":" + JsonString(token) + ",\"emu\":\"cemu\",\"version\":" + JsonString(Shorten(BUILD_VERSION_WITH_NAME_STRING, 60)) +
			",\"embedded\":" + (IsEmbedded() ? "true" : "false") + ",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");
		return true;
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
		for (size_t i = 0; i < PLAYERS; i++)
		{
			Pad& pad = s_in.pads[i];
			if (pad.handle)
				continue;
			if (SDL_Gamepad* const handle = SDL_OpenGamepad(id))
			{
				pad = {};
				pad.handle = handle;
				pad.id = id;
				// inclinar o controle (DualSense, DualShock 4, Switch Pro) inclina o GamePad
				const bool motion = SDL_GamepadHasSensor(handle, SDL_SENSOR_ACCEL) && SDL_GamepadHasSensor(handle, SDL_SENSOR_GYRO) &&
					SDL_SetGamepadSensorEnabled(handle, SDL_SENSOR_ACCEL, true) && SDL_SetGamepadSensorEnabled(handle, SDL_SENSOR_GYRO, true);
				s_out[i].motion = motion;
				if (!s_state.booting.load())
					PlugControllers();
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
		const auto who = FindPad(event.which);
		for (size_t i = 0; who && i < PAD_BUTTONS; i++)
		{
			if (CODES[i] == event.button)
				s_in.pads[*who].button[i] = event.down;
		}
		ApplyInputs();
	}

	void PadMove(const SDL_GamepadAxisEvent& event)
	{
		const auto who = FindPad(event.which);
		if (!who)
			return;
		Pad& pad = s_in.pads[*who];
		const double value = std::clamp(event.value / 32767.0, -1.0, 1.0);
		switch (event.axis)
		{
			case SDL_GAMEPAD_AXIS_LEFTX: pad.axis[AxisLX] = value; break;
			case SDL_GAMEPAD_AXIS_LEFTY: pad.axis[AxisLY] = -value; break;
			case SDL_GAMEPAD_AXIS_RIGHTX: pad.axis[AxisRX] = value; break;
			case SDL_GAMEPAD_AXIS_RIGHTY: pad.axis[AxisRY] = -value; break;
			case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: pad.axis[AxisLT] = std::max(0.0, value); break;
			case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: pad.axis[AxisRT] = std::max(0.0, value); break;
			default: return;
		}
		ApplyInputs();
	}

	void PadTilt(const SDL_GamepadSensorEvent& event)
	{
		const auto who = FindPad(event.which);
		if (!who || (event.sensor != SDL_SENSOR_ACCEL && event.sensor != SDL_SENSOR_GYRO))
			return;
		Out& out = s_out[*who];
		if (event.sensor == SDL_SENSOR_ACCEL)
		{
			for (size_t i = 0; i < 3; i++)
				out.accel[i] = event.data[i] / 9.81f;
			return;
		}
		std::lock_guard lock(out.motion_mutex);
		for (size_t i = 0; i < 3; i++)
			out.gyro[i] = event.data[i];
		const double seconds = std::clamp((static_cast<double>(event.timestamp) - static_cast<double>(out.motion_at)) / 1e9, 0.0, 1.0);
		out.motion_at = event.timestamp;
		out.handler.processMotionSample(static_cast<float>(seconds), out.gyro[0], out.gyro[1], out.gyro[2], out.accel[0], -out.accel[1], -out.accel[2]);
		out.sample = out.handler.getMotionSample();
	}

	void Rumble()
	{
		for (size_t i = 0; i < PLAYERS; i++)
		{
			Out& out = s_out[i];
			const bool on = out.rumble.load() && !s_state.paused.load() && !s_state.stopping.load();
			if (on == out.rumbling)
				continue;
			out.rumbling = on;
			if (s_in.pads[i].handle)
				SDL_RumbleGamepad(s_in.pads[i].handle, on ? 0x9000 : 0, on ? 0x9000 : 0, on ? 5000 : 0);
		}
	}

	void HandleEvent(const SDL_Event& event)
	{
		switch (event.type)
		{
#ifndef _WIN32
			case SDL_EVENT_KEY_DOWN:
			case SDL_EVENT_KEY_UP:
			{
				const SDL_Keycode code = event.key.key;
				if (event.key.repeat)
					return;
				if (code == SDLK_ESCAPE || (code >= SDLK_F1 && code <= SDLK_F12))
				{
					if (event.key.down && code == SDLK_ESCAPE)
						SendEscape();
					else if (event.key.down)
						SendKey(static_cast<int>(code - SDLK_F1) + 1);
					return;
				}
				if (event.key.down && code < 0x80 && CafeSystem::IsTextInputActive())
					CafeSystem::NotifyTextInput(code);
				SetKey(static_cast<unsigned long long>(code), event.key.down);
				return;
			}
			case SDL_EVENT_MOUSE_MOTION:
				Move(static_cast<int>(event.motion.x), static_cast<int>(event.motion.y));
				return;
			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP:
				Press(event.button.button == SDL_BUTTON_LEFT ? CafeSystem::MouseButton::Left : event.button.button == SDL_BUTTON_RIGHT ? CafeSystem::MouseButton::Right : CafeSystem::MouseButton::Middle,
					event.button.down, static_cast<int>(event.button.x), static_cast<int>(event.button.y));
				return;
			case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
				if (!IsEmbedded())
					NewSize(event.window.data1, event.window.data2);
				return;
#endif
			case SDL_EVENT_GAMEPAD_ADDED:
				OpenPad(event.gdevice.which);
				return;
			case SDL_EVENT_GAMEPAD_REMOVED:
				if (const auto who = FindPad(event.gdevice.which))
				{
					SDL_CloseGamepad(s_in.pads[*who].handle);
					s_in.pads[*who] = {};
					s_out[*who].motion = false;
					ApplyInputs();
				}
				return;
			case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
			case SDL_EVENT_GAMEPAD_BUTTON_UP:
				PadButton(event.gbutton);
				return;
			case SDL_EVENT_GAMEPAD_AXIS_MOTION:
				PadMove(event.gaxis);
				return;
			case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
				PadTilt(event.gsensor);
				return;
			case SDL_EVENT_QUIT:
			case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
				if (!s_state.stopping.load())
					SendKey(10); // quem decide é o app
				return;
			case SDL_EVENT_WINDOW_FOCUS_LOST:
				ReleaseKeys();
				return;
			default:
				return;
		}
	}

	void Tick()
	{
		if (s_state.stopping.load())
			return;
		DrainCommands();
		if (s_state.stopping.load())
			return;
		if (s_state.running_sent)
			SendTouchArea();
		if (s_state.game_over.load())
		{
			Send("{\"ev\":\"progress\",\"text\":\"\",\"done\":0,\"total\":0}");
			SendState("stopping");
			Quit(s_state.failed.load() ? 1 : 0);
		}
		if (s_state.drawn.load() && !s_state.running_sent && !s_state.booting.load())
		{
			s_state.running_sent = true;
			Send("{\"ev\":\"progress\",\"text\":\"\",\"done\":0,\"total\":0}");
			SendState("running");
			ShowIfReady();
			ApplyInputs();
			if (s_state.paused.load())
			{
				SoundPlays(false);
				SendState("paused");
			}
		}
		Rumble();
	}

	// quem o Cemu avisa quando o jogo troca de programa ou termina
	class Console final : public CafeSystem::SystemImplementation
	{
		void CafeRecreateCanvas() override { OpenGraphics(); }
		void CafePPCProcessExit() override { s_state.game_over = true; }
		void CafeUSBInputChanged() override {}
	};

	void Explain()
	{
		constexpr const char* TEXT = "Este programa faz parte do AdvanceRetro e só abre por ele.";
#ifdef _WIN32
		MessageBoxW(nullptr, L"Este programa faz parte do AdvanceRetro e s\u00f3 abre por ele.", L"AdvanceRetro", MB_OK | MB_ICONINFORMATION);
#endif
		std::fprintf(stderr, "%s\n", TEXT);
	}
}  // namespace

bool AdvanceRetro::IsActive() { return s_state.requested; }
bool AdvanceRetro::IsPaused() { return s_state.paused.load(std::memory_order_relaxed); }
unsigned AdvanceRetro::Speed() { return s_state.speed.load(std::memory_order_relaxed); }

void AdvanceRetro::WaitWhilePaused()
{
	if (!s_state.paused.load(std::memory_order_relaxed))
		return;
	std::unique_lock lock(s_state.pause_mutex);
	s_state.pause_wake.wait(lock, [] { return !s_state.paused.load(); });
}

bool AdvanceRetro::TakeRedraw() { return s_state.redraw.exchange(false); }

AdvanceRetro::Screen AdvanceRetro::Place(bool gamepad, int width, int height)
{
	const int w = std::max(1, s_info.phys_width.load()), h = std::max(1, s_info.phys_height.load());
	const int layout = s_state.layout.load();
	const bool stretch = GetConfig().fullscreen_scaling == kStretch;
	width = std::max(1, width);
	height = std::max(1, height);
	const auto fit = [&](const Area& in) {
		int fw = in.w, fh = static_cast<int>(static_cast<long long>(height) * in.w / width);
		if (fh > in.h)
		{
			fh = in.h;
			fw = static_cast<int>(static_cast<long long>(width) * in.h / height);
		}
		return Area{in.x + (in.w - fw) / 2, in.y + (in.h - fh) / 2, std::max(1, fw), std::max(1, fh)};
	};
	const Area all{0, 0, w, h};
	Screen screen{};
	if (layout == TvOnly || layout == GamepadOnly)
	{
		screen.main = true;
		screen.cells = gamepad == (layout == GamepadOnly) ? 1 : 0;
		screen.cell[0] = all;
		screen.image = stretch ? all : fit(all);
		return screen;
	}
	screen.main = !gamepad;
	if (layout == SideBySide)
	{
		const int left = w * 62 / 100;
		const Area side = gamepad ? Area{left, 0, w - left, h} : Area{0, 0, left, h};
		screen.cells = 1;
		screen.cell[0] = side;
		screen.image = fit(side);
		return screen;
	}
	// o GamePad (16:9) no canto de baixo, à direita; a TV desenha em volta dele
	const int gap = std::max(4, h / 48), pw = std::max(16, w * 27 / 100), ph = std::max(9, pw * 480 / 854);
	const Area corner{std::max(0, w - pw - gap), std::max(0, h - ph - gap), std::min(pw, w), std::min(ph, h)};
	if (gamepad)
	{
		screen.cells = 1;
		screen.cell[0] = corner;
		screen.image = corner;
		return screen;
	}
	screen.image = stretch ? all : fit(all);
	const int right = corner.x + corner.w, bottom = corner.y + corner.h;
	for (const Area& piece : {Area{0, 0, w, corner.y}, Area{0, corner.y, corner.x, h - corner.y}, Area{right, corner.y, w - right, corner.h}, Area{corner.x, bottom, w - corner.x, h - bottom}})
	{
		if (piece.w > 0 && piece.h > 0)
			screen.cell[screen.cells++] = piece;
	}
	return screen;
}

const AdvanceRetro::Area* AdvanceRetro::Clip() { return s_state.clip; }
void AdvanceRetro::SetClip(const Area* area) { s_state.clip = area; }

void AdvanceRetro::Drawn(bool gamepad)
{
	(gamepad ? s_state.frame_gamepad : s_state.frame_tv) = true;
}

bool AdvanceRetro::GamepadMissing()
{
	return s_state.layout.load() >= Corner && s_state.frame_tv && !s_state.frame_gamepad;
}

bool AdvanceRetro::FrameReady()
{
	const int layout = s_state.layout.load();
	const bool ready = layout == TvOnly ? s_state.frame_tv : layout == GamepadOnly ? s_state.frame_gamepad : s_state.frame_tv || s_state.frame_gamepad;
	if (s_state.frame_tv || s_state.frame_gamepad)
		s_state.drawn = true;
	s_state.frame_tv = s_state.frame_gamepad = false;
	return ready;
}

void AdvanceRetro::Preparing(int done, int total)
{
	static Clock::time_point last{};
	const auto now = Clock::now();
	if (now - last < std::chrono::milliseconds(200))
		return;
	last = now;
	Send("{\"ev\":\"progress\",\"text\":\"shaders\",\"done\":" + std::to_string(std::max(0, done)) + ",\"total\":" + std::to_string(std::max(0, total)) + "}");
}

int AdvanceRetro::Main(const std::vector<std::string>& args)
{
	for (size_t i = 0; i < args.size(); i++)
	{
		const std::string& arg = args[i];
		std::string* const value = arg == "--ar-ipc" ? &s_state.address : arg == "--ar-controles" ? &s_state.controls_file :
			arg == "--ar-idioma" ? &s_state.language : nullptr;
		if (value && i + 1 < args.size())
		{
			*value = args[++i];
		}
		else if (arg == "--ar-parent" && i + 1 < args.size())
		{
			char* end = nullptr;
			const unsigned long long handle = std::strtoull(args[++i].c_str(), &end, 10);
			s_state.parent = end && !*end ? handle : 0;
		}
		else
		{
			s_state.game = arg;
		}
	}
	if (s_state.address.empty() || s_state.game.empty())
	{
		Explain();
		return 1;
	}
	s_state.requested = true;
	if (!Connect())
	{
		std::fprintf(stderr, "AdvanceRetro: could not connect to the app\n");
		return 1;
	}
	Send("{\"ev\":\"state\",\"state\":\"starting\",\"game\":\"\"}");
	Send("{\"ev\":\"progress\",\"text\":\"opening\",\"done\":0,\"total\":0}");
	std::thread(ReaderThread).detach();
	std::atexit(Finish);

	SDL_SetMainReady();
	SDL_SetHint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "0");
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
		s_state.window = SDL_CreateWindow("AdvanceRetro", 1280, 720, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
	if (!s_state.window || !FindNative())
	{
		std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
		Notice("O emulador não conseguiu abrir a janela do jogo.");
		Quit(1);
	}
	if (IsEmbedded() && !EmbedWindow())
	{
		std::fprintf(stderr, "AdvanceRetro: a janela do app não aceitou a do jogo; ele abre numa janela própria\n");
		s_state.parent = 0;
	}
	if (!IsEmbedded())
		SDL_ShowWindow(s_state.window);
	s_info.app_active = true;
	s_info.dpi_scale = s_info.pad_dpi_scale = 1.0;
	BuildControls();

	static Console console;
	CafeSystem::SetImplementation(&console);
	s_state.ticking = true;
	s_state.booting = true;
	std::thread(Boot).detach();
	for (;;)
	{
		SDL_Event event;
		if (SDL_WaitEventTimeout(&event, 4))
		{
			do
				HandleEvent(event);
			while (SDL_PollEvent(&event));
		}
		Tick();
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// O que o resto do Cemu pede à interface dele
// ---------------------------------------------------------------------------------------------------------------------
void WindowSystem::Create() {}
WindowSystem::WindowInfo& WindowSystem::GetWindowInfo() { return s_info; }

void WindowSystem::ShowErrorDialog(std::string_view message, std::string_view, std::optional<WindowSystem::ErrorCategory> category)
{
	cemuLog_log(LogType::Force, "{}", message);
	if (category == ErrorCategory::GRAPHIC_PACKS)
		Notice("Um dos pacotes gráficos deste jogo não funcionou.");
	else if (category != ErrorCategory::KEYS_TXT_CREATION)
		Notice("O emulador avisou de um problema: " + std::string(message));
}

void WindowSystem::UpdateWindowTitles(bool isIdle, bool isLoading, double fps)
{
	if (!isIdle && !isLoading && fps > 0.0 && s_state.drawn.load() && !s_state.paused.load())
		Send("{\"ev\":\"perf\",\"fps\":" + JsonNumber(fps) + "}");
}

void WindowSystem::GetWindowSize(int& w, int& h) { w = s_info.width, h = s_info.height; }
void WindowSystem::GetWindowPhysSize(int& w, int& h) { w = s_info.phys_width, h = s_info.phys_height; }
void WindowSystem::GetPadWindowSize(int& w, int& h) { w = h = 0; }
void WindowSystem::GetPadWindowPhysSize(int& w, int& h) { w = h = 0; }
double WindowSystem::GetWindowDPIScale() { return 1.0; }
double WindowSystem::GetPadDPIScale() { return 1.0; }
bool WindowSystem::IsPadWindowOpen() { return false; } // a tela do GamePad vai na mesma janela
bool WindowSystem::IsKeyDown(uint32) { return false; }
bool WindowSystem::IsKeyDown(PlatformKeyCodes) { return false; }
std::string WindowSystem::GetKeyCodeName(uint32 key) { return fmt::format("key_{}", key); }
bool WindowSystem::InputConfigWindowHasFocus() { return false; }
void WindowSystem::NotifyGameLoaded() {}
void WindowSystem::NotifyGameExited() {}
void WindowSystem::RefreshGameList() {}
bool WindowSystem::IsFullScreen() { return true; }
void WindowSystem::CaptureInput(const ControllerState&, const ControllerState&) {}
