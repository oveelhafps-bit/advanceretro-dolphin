// SPDX-FileCopyrightText: 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-3.0+

// AdvanceRetro: modo integrado (veja AdvanceRetro.h). Escrito com ajuda de IA (AI-assisted): needs proper testing
// em Windows com o AdvanceRetro antes de cada versão.

#include "AdvanceRetro.h"
#include "QtHost.h"

#include "pcsx2/BuildVersion.h"
#include "pcsx2/Host.h"
#include "pcsx2/Input/InputManager.h"
#include "pcsx2/MemoryTypes.h"
#include "pcsx2/PerformanceMetrics.h"
#include "pcsx2/SIO/Pad/Pad.h"
#include "pcsx2/SIO/Pad/PadBase.h"
#include "pcsx2/SIO/Pad/PadDualshock2.h"
#include "pcsx2/SIO/Sio.h"
#include "pcsx2/VMManager.h"

#include "common/Console.h"
#include "common/StringUtil.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtGui/QCursor>
#include <QtGui/QWindow>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#include "common/RedtapeWindows.h"
#else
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
	constexpr int PROTOCOL_VERSION = 6;
	constexpr int NUM_SLOTS = 10;
	constexpr u32 PEEK_END = 0x02000000; // só os 32 MB de RAM principal do EE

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
			const std::wstring wide = StringUtil::UTF8StringToWideString(address);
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

	struct State
	{
		std::string address;
		quintptr parent = 0;
		bool requested = false;

		Transport transport;
		std::thread reader;
		std::atomic_bool connected{false};
		std::atomic_bool shutting_down{false};

		QObject* context = nullptr; // vive na thread da interface: os comandos rodam nela
		QTimer* perf_timer = nullptr;
		QWindow* surface = nullptr;
		QWindow* foreign_parent = nullptr;

		bool had_game = false; // o jogo chegou a começar nesta execução
		bool stopping = false; // o app pediu para sair
		bool have_bounds = false;
		bool hidden = false;
		bool hide_cursor = false;
		int bx = 0, by = 0, bw = 1, bh = 1; // pixels físicos, relativos à área do app
	};

	State s_state;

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

	std::string JsonNumber(double v)
	{
		if (!std::isfinite(v) || v < 0.0)
			v = 0.0;
		// sem snprintf: no Windows em português ele escreve 59,94, com vírgula
		const unsigned long long cents = static_cast<unsigned long long>(std::llround(std::min(v, 1e9) * 100.0));
		const std::string frac = std::to_string(cents % 100);
		return std::to_string(cents / 100) + (frac.size() < 2 ? ".0" : ".") + frac;
	}

	void Send(const std::string& json)
	{
		if (!s_state.connected.load(std::memory_order_acquire))
			return;
		if (json.size() + 1 > MAX_LINE)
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
		std::string serial = VMManager::GetDiscSerial();
		// só o código do disco (ex.: SLUS-20062); qualquer outra coisa vai vazia
		const bool ok = !serial.empty() && serial.size() <= 16 &&
						std::all_of(serial.begin(), serial.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'; });
		if (!ok)
			serial.clear();
		// o CRC do jogo separa as versões do mesmo disco: é por ele que as correções (16:9, por exemplo) são escolhidas
		char crc[9];
		std::snprintf(crc, sizeof(crc), "%08X", VMManager::GetDiscCRC());
		Send(std::string("{\"ev\":\"state\",\"state\":\"") + state + "\",\"game\":" + JsonString(serial) + ",\"crc\":\"" + crc + "\"}");
	}

	void SendPerf()
	{
		if (VMManager::GetState() != VMState::Running)
			return;
		Send("{\"ev\":\"perf\",\"fps\":" + JsonNumber(PerformanceMetrics::GetInternalFPS()) +
			 ",\"vps\":" + JsonNumber(PerformanceMetrics::GetFPS()) +
			 ",\"speed\":" + JsonNumber(PerformanceMetrics::GetSpeed()) + "}");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Comandos do app (validados aqui de novo, mesmo que o app já valide)
	// ---------------------------------------------------------------------------------------------------------------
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

	void ApplyBounds()
	{
		QWindow* surface = s_state.surface;
		if (!surface || !s_state.have_bounds || !AdvanceRetro::IsEmbedded())
			return;
#ifdef _WIN32
		// o app manda pixels físicos: vão direto para o Windows, sem arredondar pela escala da tela (que muda de um
		// monitor para outro). O Qt acompanha pelas mensagens de posição e tamanho da própria janela.
		// HWND_TOP: ao mudar de tamanho, o Chromium do app põe a janela invisível dele por cima da nossa, e os cliques no
		// jogo iriam para o app
		if (SetWindowPos(reinterpret_cast<HWND>(surface->winId()), HWND_TOP, s_state.bx, s_state.by, s_state.bw, s_state.bh,
				SWP_NOOWNERZORDER | SWP_NOACTIVATE))
			return;
#endif
		// fora do Windows a janela filha usa pixels lógicos do Qt
		const qreal dpr = std::max<qreal>(surface->devicePixelRatio(), 0.25);
		const QRect logical(static_cast<int>(std::lround(s_state.bx / dpr)), static_cast<int>(std::lround(s_state.by / dpr)),
			std::max(1, static_cast<int>(std::lround(s_state.bw / dpr))), std::max(1, static_cast<int>(std::lround(s_state.bh / dpr))));
		surface->setGeometry(logical);
	}

	// em tela cheia o app esconde a barra dele e pede para esconder também a seta do mouse
	void ApplyCursor()
	{
		if (!s_state.surface || !AdvanceRetro::IsEmbedded())
			return;
		if (s_state.hide_cursor)
			s_state.surface->setCursor(Qt::BlankCursor);
		else
			s_state.surface->unsetCursor();
	}

	// fecha o programa. quit() pede às janelas; se alguma segurar (um aviso aberto, por exemplo), exit() sai de vez
	void QuitApp()
	{
		QTimer::singleShot(1500, qApp, []() { QCoreApplication::exit(0); });
		QCoreApplication::quit();
	}

	// "stop": desliga o jogo. Se ele acabou de gravar no memory card (o PCSX2 conta 300 quadros depois da última gravação),
	// espera terminar, porque desligar no meio estraga o save. Os quadros que faltam rodam sem limite de velocidade
	void StopGame()
	{
		// sem jogo aberto (jogo que não abriu, tela de menu) não há o que desligar: fecha o programa direto
		if (VMManager::GetState() == VMState::Shutdown)
		{
			QuitApp();
			return;
		}
		if (s_state.stopping)
			return;
		s_state.stopping = true;
		if (!VMManager::HasValidVM() || !MemcardBusy::IsBusy())
		{
			g_emu_thread->shutdownVM(false);
			return;
		}
		Send("{\"ev\":\"memcard\"}");
		Host::RunOnCPUThread([]() {
			if (VMManager::HasValidVM())
				VMManager::SetLimiterMode(LimiterModeType::Unlimited);
		});
		g_emu_thread->setVMPaused(false);
		QTimer* timer = new QTimer(s_state.context);
		QObject::connect(timer, &QTimer::timeout, s_state.context, [timer, deadline = QDeadlineTimer(6000)]() {
			if (MemcardBusy::IsBusy() && !deadline.hasExpired())
				return;
			timer->stop();
			timer->deleteLater();
			g_emu_thread->shutdownVM(false);
		});
		timer->start(50);
	}

	void ApplySetting(std::string_view key, int value)
	{
		if (key == "scale" || key == "efb_scale")
		{
			Host::SetBaseFloatSettingValue("EmuCore/GS", "upscale_multiplier", static_cast<float>(value));
		}
		else if (key == "vsync")
		{
			Host::SetBaseBoolSettingValue("EmuCore/GS", "VsyncEnable", value != 0);
		}
		else if (key == "show_fps")
		{
			Host::SetBaseBoolSettingValue("EmuCore/GS", "OsdShowFPS", value != 0);
		}
		else if (key == "volume")
		{
			// o PCSX2 tem um volume à parte para quando a velocidade não é a normal; aqui é um volume só
			Host::SetBaseIntSettingValue("SPU2/Output", "StandardVolume", value);
			Host::SetBaseIntSettingValue("SPU2/Output", "FastForwardVolume", value);
		}
		else if (key == "aspect")
		{
			static constexpr const char* NAMES[] = {"Auto 4:3/3:2", "16:9", "Stretch"};
			Host::SetBaseStringSettingValue("EmuCore/GS", "AspectRatio", NAMES[value]);
			// 16:9 de verdade: o PCSX2 traz correções de tela larga para milhares de jogos (mostram mais cenário). Nos
			// outros jogos a imagem só estica
			Host::SetBaseBoolSettingValue("EmuCore", "EnableWideScreenPatches", value == 1);
		}
		else if (key == "shader")
		{
			Host::SetBaseIntSettingValue("EmuCore/GS", "TVShader", value);
		}
		else if (key == "speed")
		{
			if (value > 0)
				Host::SetBaseFloatSettingValue("Framerate", "NominalScalar", static_cast<float>(value) / 100.0f);
			Host::CommitBaseSettingChanges();
			g_emu_thread->applySettings();
			const LimiterModeType mode = (value == 0) ? LimiterModeType::Unlimited : LimiterModeType::Nominal;
			Host::RunOnCPUThread([mode]() {
				if (VMManager::HasValidVM())
					VMManager::SetLimiterMode(mode);
			});
			return;
		}
		Host::CommitBaseSettingChanges();
		g_emu_thread->applySettings();
	}

	// botões do DualShock 2, com os nomes da configuração do PCSX2
	constexpr std::array<std::string_view, 24> PAD_BUTTONS = {"Up", "Right", "Down", "Left", "Triangle", "Circle", "Cross", "Square",
		"Select", "Start", "L1", "L2", "L3", "R1", "R2", "R3", "LUp", "LRight", "LDown", "LLeft", "RUp", "RRight", "RDown", "RLeft"};

	// "bind": troca a tecla ("Keyboard/K") ou o botão do controle ("SDL-0/FaceSouth"; o jogador 2 usa o SDL-1) de um
	// botão do PS2. Só mexe nas ligações desse tipo: tecla e controle convivem no mesmo botão, uma linha para cada
	bool BindButton(std::string_view player, std::string_view button, std::string_view source, std::string_view name)
	{
		if ((player != "1" && player != "2") || (source != "key" && source != "pad"))
			return false;
		if (std::find(PAD_BUTTONS.begin(), PAD_BUTTONS.end(), button) == PAD_BUTTONS.end())
			return false;
		const auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
		// eixos e gatilhos têm o sinal na frente: "+LeftTrigger", "-LeftY"
		const std::string_view word = (source == "pad" && !name.empty() && (name[0] == '+' || name[0] == '-')) ? name.substr(1) : name;
		if (name != "-" && (word.empty() || word.size() > 24 || !std::all_of(word.begin(), word.end(), letter)))
			return false;

		const std::string section = "Pad" + std::string(player);
		const std::string key(button);
		const std::string prefix = (source == "key") ? "Keyboard/" : (player == "1") ? "SDL-0/" : "SDL-1/";
		std::vector<std::string> list = Host::GetBaseStringListSetting(section.c_str(), key.c_str());
		// combinações ("Keyboard/Shift & Keyboard/K") foram feitas por fora do app: ficam como estão
		list.erase(std::remove_if(list.begin(), list.end(),
					   [&prefix](const std::string& v) { return v.compare(0, prefix.size(), prefix) == 0 && v.find('&') == std::string::npos; }),
			list.end());
		if (name != "-")
			list.push_back(prefix + std::string(name));
		Host::SetBaseStringListSettingValue(section.c_str(), key.c_str(), list);
		return true;
	}

	// "input": botões de quem está jogando de longe (o amigo ou o celular). Vem o estado inteiro; soltar só vale para o que
	// ele mesmo tinha apertado, para não atrapalhar quem está com as mãos no PC
	void RemoteInput(int player, int mask, const std::array<int, 4>& axes)
	{
		Host::RunOnCPUThread([player, mask, axes]() {
			using P = PadDualshock2::Inputs;
			// na ordem do protocolo: ✕ □ SELECT START ↑ ↓ ← → ○ △ L1 R1 L2 R2 L3 R3
			static constexpr std::array<P, 16> BUTTONS = {P::PAD_CROSS, P::PAD_SQUARE, P::PAD_SELECT, P::PAD_START, P::PAD_UP, P::PAD_DOWN,
				P::PAD_LEFT, P::PAD_RIGHT, P::PAD_CIRCLE, P::PAD_TRIANGLE, P::PAD_L1, P::PAD_R1, P::PAD_L2, P::PAD_R2, P::PAD_L3, P::PAD_R3};
			static constexpr std::array<std::pair<P, P>, 4> STICKS = {{{P::PAD_L_LEFT, P::PAD_L_RIGHT}, {P::PAD_L_UP, P::PAD_L_DOWN},
				{P::PAD_R_LEFT, P::PAD_R_RIGHT}, {P::PAD_R_UP, P::PAD_R_DOWN}}};
			static std::array<int, 2> last_mask{};
			static std::array<std::array<int, 4>, 2> last_axes = {{{128, 128, 128, 128}, {128, 128, 128, 128}}};
			const u32 pad = static_cast<u32>(player - 1);
			const PadBase* const info = VMManager::HasValidVM() ? Pad::GetPad(static_cast<u8>(pad)) : nullptr;
			if (!info || info->GetType() != Pad::ControllerType::DualShock2)
				return;
			for (size_t i = 0; i < BUTTONS.size(); i++)
			{
				const bool now = (mask >> i) & 1;
				if (now || ((last_mask[pad] >> i) & 1))
					Pad::SetControllerState(pad, BUTTONS[i], now ? 1.0f : 0.0f);
			}
			for (size_t i = 0; i < STICKS.size(); i++)
			{
				if (axes[i] == last_axes[pad][i])
					continue;
				const float v = std::clamp(static_cast<float>(axes[i] - 128) / 127.0f, -1.0f, 1.0f);
				Pad::SetControllerState(pad, STICKS[i].first, v < 0.0f ? -v : 0.0f);
				Pad::SetControllerState(pad, STICKS[i].second, v > 0.0f ? v : 0.0f);
			}
			last_mask[pad] = mask;
			last_axes[pad] = axes;
		});
	}

	void Peek(u32 addr, int len)
	{
		Host::RunOnCPUThread([addr, len]() {
			if (!VMManager::HasValidVM() || !eeMem)
			{
				SendError("peek", "nenhum jogo aberto");
				return;
			}
			std::string hex;
			hex.reserve(static_cast<size_t>(len) * 2);
			for (int i = 0; i < len; i++)
			{
				char b[3];
				std::snprintf(b, sizeof(b), "%02x", eeMem->Main[addr + static_cast<u32>(i)]);
				hex += b;
			}
			char a[9];
			std::snprintf(a, sizeof(a), "%08x", addr);
			Send(std::string("{\"ev\":\"mem\",\"addr\":\"") + a + "\",\"hex\":\"" + hex + "\"}");
		});
	}

	void HandleCommand(const std::string& line)
	{
		const std::vector<std::string_view> w = SplitWords(line);
		if (w.empty())
			return;
		const std::string_view cmd = w[0];
		const size_t n = w.size();

		if (n == 1 && (cmd == "pause" || cmd == "resume"))
		{
			g_emu_thread->setVMPaused(cmd == "pause");
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "stop")
		{
			SendAck(cmd);
			StopGame();
		}
		else if (n == 1 && cmd == "reset")
		{
			// reiniciar no meio de uma gravação estraga o save, como no console: o app avisa e a pessoa tenta de novo
			if (!VMManager::HasValidVM())
			{
				SendError(cmd, "nenhum jogo aberto");
			}
			else if (MemcardBusy::IsBusy())
			{
				SendError(cmd, "gravando no memory card");
			}
			else
			{
				g_emu_thread->resetVM();
				SendAck(cmd);
			}
		}
		else if (n == 1 && (cmd == "show" || cmd == "hide"))
		{
			s_state.hidden = (cmd == "hide");
			if (s_state.hidden)
			{
				// a tecla que estava apertada vai ser solta na janela do app: sem isto, ela ficaria presa no jogo na volta
				Host::RunOnCPUThread([]() {
					if (VMManager::HasValidVM())
						InputManager::ClearBindStateFromSource(InputManager::MakeHostKeyboardKey(0));
				});
			}
			if (s_state.surface && AdvanceRetro::IsEmbedded())
			{
				if (s_state.hidden)
				{
					s_state.surface->hide();
				}
				else
				{
					ApplyBounds();
					s_state.surface->show();
					s_state.surface->requestActivate();
				}
			}
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "ping")
		{
			SendAck(cmd);
		}
		else if (n == 1 && cmd == "screenshot")
		{
			g_emu_thread->queueSnapshot(0);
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
			const bool first = !s_state.have_bounds;
			s_state.have_bounds = true;
			ApplyBounds();
			// a tela só aparece depois de saber o lugar dela (antes seria um quadrado preto no canto do app)
			if (first && s_state.surface && !s_state.hidden && AdvanceRetro::IsEmbedded())
			{
				s_state.surface->show();
				s_state.surface->requestActivate();
			}
			SendAck(cmd);
		}
		else if (n == 3 && cmd == "set")
		{
			const std::string_view key = w[1];
			int min = 0, max = 1;
			if (key == "scale" || key == "efb_scale")
			{
				min = 1;
				max = 8;
			}
			else if (key == "speed")
			{
				max = 400;
			}
			else if (key == "volume")
			{
				max = 100;
			}
			else if (key == "aspect")
			{
				max = 2;
			}
			else if (key == "shader")
			{
				max = 7;
			}
			else if (key != "vsync" && key != "show_fps" && key != "cursor")
			{
				SendError(cmd, "configuração desconhecida");
				return;
			}
			const auto value = ParseInt(w[2], min, max);
			if (!value)
			{
				SendError(cmd, "valor fora do limite");
				return;
			}
			if (key == "cursor") // não é configuração: vale só para a janela aberta
			{
				s_state.hide_cursor = (*value == 0);
				ApplyCursor();
			}
			else
			{
				ApplySetting(key, *value);
			}
			SendAck(cmd);
		}
		else if ((n == 7 || (n == 3 && w[2] == "off")) && cmd == "input")
		{
			// sem "ack": chegam dezenas por segundo
			const auto player = ParseInt(w[1], 1, 2);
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
				SendError(cmd, "botões inválidos");
			else
				RemoteInput(*player, *mask, axes);
		}
		else if (n == 5 && cmd == "bind")
		{
			if (BindButton(w[1], w[2], w[3], w[4]))
				SendAck(cmd);
			else
				SendError(cmd, "ligação inválida");
		}
		else if (n == 1 && cmd == "rebind")
		{
			Host::CommitBaseSettingChanges();
			g_emu_thread->reloadInputBindings();
			SendAck(cmd);
		}
		else if (n == 2 && (cmd == "savestate" || cmd == "loadstate"))
		{
			const auto slot = ParseInt(w[1], 1, NUM_SLOTS);
			if (!slot)
			{
				SendError(cmd, "espaço inválido");
				return;
			}
			if (cmd == "savestate")
				g_emu_thread->saveStateToSlot(*slot);
			else
				g_emu_thread->loadStateFromSlot(*slot);
			SendAck(cmd);
		}
		else if (n == 3 && cmd == "peek")
		{
			const auto addr = ParseHex8(w[1]);
			const auto len = ParseInt(w[2], 1, 16);
			if (!addr || !len || *addr >= PEEK_END || static_cast<u64>(*addr) + static_cast<u64>(*len) > PEEK_END)
			{
				SendError(cmd, "endereço fora da RAM do PS2");
				return;
			}
			Peek(*addr, *len);
		}
		else
		{
			SendError(cmd, "comando desconhecido");
		}
	}

	// o app fechou o canal (ou caiu): fecha o jogo; no modo integrado o PCSX2 sai sozinho depois disso
	void OnChannelLost()
	{
		if (s_state.shutting_down.load())
			return;
		Console.Warning("(AdvanceRetro) O canal com o app fechou; encerrando o jogo.");
		s_state.connected.store(false, std::memory_order_release);
		if (VMManager::HasValidVM())
			g_emu_thread->shutdownVM(false);
		else
			QuitApp();
	}

	void ReaderThread()
	{
		std::string buffer;
		char chunk[1024];
		for (;;)
		{
			const int got = s_state.transport.Read(chunk, sizeof(chunk));
			if (got <= 0)
				break;
			buffer.append(chunk, static_cast<size_t>(got));
			size_t pos;
			bool bad = false;
			while ((pos = buffer.find('\n')) != std::string::npos)
			{
				std::string line = buffer.substr(0, pos);
				buffer.erase(0, pos + 1);
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (line.size() > MAX_LINE)
				{
					bad = true;
					break;
				}
				if (line.empty())
					continue;
				QMetaObject::invokeMethod(s_state.context, [line = std::move(line)]() { HandleCommand(line); }, Qt::QueuedConnection);
			}
			if (bad || buffer.size() > MAX_LINE)
			{
				Console.Error("(AdvanceRetro) Linha grande demais no canal; fechando.");
				break;
			}
		}
		if (!s_state.shutting_down.load())
			QMetaObject::invokeMethod(s_state.context, []() { OnChannelLost(); }, Qt::QueuedConnection);
	}
} // namespace

bool AdvanceRetro::ParseCommandLineArg(const QStringList& args, QStringList::const_iterator& it)
{
	const bool has_value = (std::next(it) != args.end());
	if (*it == QStringLiteral("--ar-ipc") && has_value)
	{
		s_state.address = (++it)->toStdString();
		s_state.requested = !s_state.address.empty();
		return true;
	}
	if (*it == QStringLiteral("--ar-parent") && has_value)
	{
		bool ok = false;
		const qulonglong handle = (++it)->toULongLong(&ok, 10);
		s_state.parent = ok ? static_cast<quintptr>(handle) : 0;
		return true;
	}
	return false;
}

bool AdvanceRetro::IsActive()
{
	return s_state.requested;
}

bool AdvanceRetro::IsEmbedded()
{
	return s_state.requested && s_state.parent != 0;
}

bool AdvanceRetro::Start()
{
	if (!s_state.requested || s_state.connected.load())
		return false;

	// a senha vem do ambiente e sai dele logo depois (não passa para outros programas abertos pelo PCSX2)
	const QByteArray token = qgetenv("AR_IPC_TOKEN");
	qunsetenv("AR_IPC_TOKEN");
	if (token.isEmpty() || token.size() > 128)
	{
		Console.Error("(AdvanceRetro) Modo integrado sem senha do app; seguindo na janela do PCSX2.");
		s_state.requested = false;
		return false;
	}
	if (!s_state.transport.Open(s_state.address))
	{
		Console.Error("(AdvanceRetro) Não foi possível conectar ao app; seguindo na janela do PCSX2.");
		s_state.requested = false;
		return false;
	}

	s_state.context = new QObject(QCoreApplication::instance());
	s_state.connected.store(true, std::memory_order_release);

	Send("{\"ev\":\"hello\",\"token\":" + JsonString(token.toStdString()) + ",\"emu\":\"pcsx2\",\"version\":" +
		 JsonString(BuildVersion::GitRev ? BuildVersion::GitRev : "") + ",\"embedded\":" + (IsEmbedded() ? "true" : "false") +
		 ",\"proto\":" + std::to_string(PROTOCOL_VERSION) + "}");

	QObject::connect(g_emu_thread, &EmuThread::onVMStarting, s_state.context, []() { SendState("starting"); });
	QObject::connect(g_emu_thread, &EmuThread::onVMStarted, s_state.context, []() {
		s_state.had_game = true;
		SendState("running");
	});
	QObject::connect(g_emu_thread, &EmuThread::onVMResumed, s_state.context, []() { SendState("running"); });
	QObject::connect(g_emu_thread, &EmuThread::onVMPaused, s_state.context, []() { SendState("paused"); });
	QObject::connect(g_emu_thread, &EmuThread::onVMStopped, s_state.context, []() {
		SendState("uninitialized");
		// no modo integrado o programa só existe enquanto há jogo. Se o jogo nem abriu, o PCSX2 diz o motivo logo depois
		// deste aviso: espera um pouco para ele chegar ao app (ReportError) antes de fechar
		if (s_state.had_game)
			QuitApp();
		else
			QTimer::singleShot(400, s_state.context, []() { QuitApp(); });
	});

	s_state.perf_timer = new QTimer(s_state.context);
	s_state.perf_timer->setInterval(1000);
	QObject::connect(s_state.perf_timer, &QTimer::timeout, s_state.context, []() { SendPerf(); });
	s_state.perf_timer->start();

	s_state.reader = std::thread(ReaderThread);
	Console.WriteLn("(AdvanceRetro) Modo integrado ligado%s.", IsEmbedded() ? " (dentro da janela do app)" : "");
	return true;
}

void AdvanceRetro::Shutdown()
{
	if (!s_state.context)
		return;
	s_state.shutting_down.store(true);
	Send("{\"ev\":\"bye\"}");
	s_state.connected.store(false, std::memory_order_release);
	s_state.transport.CancelRead();
	if (s_state.reader.joinable())
		s_state.reader.join();
	s_state.transport.Close();
	if (s_state.perf_timer)
		s_state.perf_timer->stop();
	delete s_state.context; // leva junto o timer e as conexões
	s_state.context = nullptr;
	s_state.perf_timer = nullptr;
}

void AdvanceRetro::AttachDisplay(QWindow* surface)
{
	s_state.surface = surface;
	if (!surface || !IsEmbedded())
		return;

	// a janela do app vira a "mãe" da superfície do jogo; o Qt não toma posse dela (não fecha nem apaga a janela do app)
	if (!s_state.foreign_parent)
		s_state.foreign_parent = QWindow::fromWinId(static_cast<WId>(s_state.parent));
	if (!s_state.foreign_parent)
	{
		Console.Error("(AdvanceRetro) Janela do app inválida; o jogo abre na janela do PCSX2.");
		surface->showNormal();
		return;
	}
	surface->setFlags(surface->flags() | Qt::FramelessWindowHint);
	surface->setParent(s_state.foreign_parent);
	ApplyBounds();
	ApplyCursor();
	if (!s_state.hidden && s_state.have_bounds)
	{
		surface->show();
		surface->requestActivate();
	}
	else
	{
		surface->create(); // o desenho precisa da janela criada, mesmo escondida
	}
}

void AdvanceRetro::DetachDisplay(QWindow* surface)
{
	if (s_state.surface == surface)
		s_state.surface = nullptr;
}

bool AdvanceRetro::ReportError(const QString& title, const QString& message)
{
	if (!IsActive())
		return false;
	// canal já fechado (o programa está saindo): uma janela de aviso aqui ficaria escondida e seguraria o fechamento
	if (!s_state.connected.load())
		return true;
	// "aviso" não é resposta a um comando: o app mostra o texto na tela
	const std::string text = (title.isEmpty() ? message : title + QStringLiteral(": ") + message).simplified().left(180).toStdString();
	Send("{\"ev\":\"error\",\"cmd\":\"aviso\",\"message\":" + JsonString(text) + "}");
	return true;
}

bool AdvanceRetro::QuitsAfterError()
{
	return IsActive() && s_state.context && !s_state.had_game;
}

bool AdvanceRetro::HandleKey(int qt_key, bool pressed)
{
	if (!IsActive() || !s_state.connected.load())
		return false;
	const bool function_key = (qt_key >= Qt::Key_F1 && qt_key <= Qt::Key_F12);
	if (qt_key != Qt::Key_Escape && !function_key)
		return false;
	if (pressed)
		Send(function_key ? "{\"ev\":\"key\",\"key\":\"F" + std::to_string(qt_key - Qt::Key_F1 + 1) + "\"}" : std::string("{\"ev\":\"escape\"}"));
	return true;
}
