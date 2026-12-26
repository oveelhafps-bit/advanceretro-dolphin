#!/usr/bin/env python3
# AdvanceRetro: aplica o modo integrado num código-fonte do PCSX2 (a versão em ps2/BASE).
#
#   python ps2/aplicar.py <pasta do PCSX2>
#
# Copia ps2/src/AdvanceRetro.{h,cpp} para pcsx2-qt/ e coloca os ganchos nos arquivos do PCSX2. Cada troca confere
# que o trecho original existe exatamente uma vez; se o PCSX2 mudou, o script para com a mensagem do trecho que
# não achou (assim uma versão nova do PCSX2 nunca recebe um gancho no lugar errado).
# Funciona com quebras de linha LF ou CRLF (o Windows do GitHub entrega CRLF).
import shutil
import sys
from pathlib import Path

AQUI = Path(__file__).resolve().parent

EDITS = {
    'pcsx2-qt/QtHost.cpp': [
        ('#include "QtHost.h"\n', '#include "QtHost.h"\n#include "AdvanceRetro.h"\n'),
        ('''			else if (CHECK_ARG(QStringLiteral("-batch")))
			{
				s_batch_mode = true;
				continue;
			}''', '''			else if (AdvanceRetro::ParseCommandLineArg(args, it))
			{
				// AdvanceRetro: the integrated mode always runs without the PCSX2 main window (AI-assisted, needs proper testing).
				if (AdvanceRetro::IsActive())
				{
					s_batch_mode = true;
					s_nogui_mode = true;
				}
				continue;
			}
			else if (CHECK_ARG(QStringLiteral("-batch")))
			{
				s_batch_mode = true;
				continue;
			}'''),
        ('''	// Skip the update check if we're booting a game directly.
	if (autoboot)''', '''	// AdvanceRetro: connect to the app before booting, so it sees every state change.
	if (AdvanceRetro::IsActive())
		AdvanceRetro::Start();

	// Skip the update check if we're booting a game directly.
	if (autoboot)'''),
        ('''shutdown_and_exit:
	// Shutting down.
	EmuThread::stop();''', '''shutdown_and_exit:
	// Shutting down.
	AdvanceRetro::Shutdown();
	EmuThread::stop();'''),
    ],
    'pcsx2-qt/MainWindow.cpp': [
        ('#include "MainWindow.h"\n', '#include "MainWindow.h"\n#include "AdvanceRetro.h"\n'),
        ('''	DevCon.WriteLn("acquireRenderWindow() recreate=%s fullscreen=%s render_to_main=%s surfaceless=%s", recreate_window ? "true" : "false",''',
         '''	// AdvanceRetro: inside the app's window there is no fullscreen of our own (the app decides the size).
	if (AdvanceRetro::IsEmbedded())
		fullscreen = false;

	DevCon.WriteLn("acquireRenderWindow() recreate=%s fullscreen=%s render_to_main=%s surfaceless=%s", recreate_window ? "true" : "false",'''),
        ('''#ifdef __APPLE__
	if (!render_to_main && (fullscreen || g_emu_thread->isExclusiveFullscreen()))
#else
	if (fullscreen || g_emu_thread->isExclusiveFullscreen())
#endif
	{
		// On Wayland, while move/restoreGeometry can't position the window, it can influence which screen they show up on.''',
         '''	if (AdvanceRetro::IsEmbedded() && !render_to_main)
	{
		// AdvanceRetro: the game is drawn inside the app's window (child window), positioned by the app.
		AdvanceRetro::AttachDisplay(m_display_surface);
	}
	else
#ifdef __APPLE__
	if (!render_to_main && (fullscreen || g_emu_thread->isExclusiveFullscreen()))
#else
	if (fullscreen || g_emu_thread->isExclusiveFullscreen())
#endif
	{
		// On Wayland, while move/restoreGeometry can't position the window, it can influence which screen they show up on.'''),
        ('''void MainWindow::displayResizeRequested(qint32 width, qint32 height)
{
	if (!m_display_surface)
		return;''', '''void MainWindow::displayResizeRequested(qint32 width, qint32 height)
{
	if (!m_display_surface || AdvanceRetro::IsEmbedded())
		return;'''),
        ('''void MainWindow::destroyDisplayWidget(bool show_game_list)
{
	if (!m_display_surface)
		return;
''', '''void MainWindow::destroyDisplayWidget(bool show_game_list)
{
	if (!m_display_surface)
		return;

	AdvanceRetro::DetachDisplay(m_display_surface);
'''),
        ('''void MainWindow::saveDisplayWindowGeometryToConfig()
{
	if (m_display_surface->isFullScreen())''', '''void MainWindow::saveDisplayWindowGeometryToConfig()
{
	// AdvanceRetro: the position inside the app's window is not a window geometry worth keeping.
	if (AdvanceRetro::IsEmbedded())
		return;

	if (m_display_surface->isFullScreen())'''),
        ('''	// If we're closing or in batch mode, quit the whole application now.
	if (m_is_closing || Host::InBatchMode())
	{
		quit();''', '''	// If we're closing or in batch mode, quit the whole application now.
	if (m_is_closing || Host::InBatchMode())
	{
		// AdvanceRetro: the game didn't open and the reason comes right after this. Our side sends it to the app, then quits.
		if (!m_is_closing && AdvanceRetro::QuitsAfterError())
			return;

		quit();'''),
        ('''void MainWindow::reportError(const QString& title, const QString& message)
{
''', '''void MainWindow::reportError(const QString& title, const QString& message)
{
	// AdvanceRetro: errors go to the app instead of a loose window behind it.
	if (AdvanceRetro::ReportError(title, message))
		return;

'''),
    ],
    'pcsx2-qt/DisplayWidget.cpp': [
        ('#include "DisplayWidget.h"\n', '#include "DisplayWidget.h"\n#include "AdvanceRetro.h"\n'),
        ('''			const QKeyEvent* key_event = static_cast<QKeyEvent*>(event);

			// Forward text input to imgui.''', '''			const QKeyEvent* key_event = static_cast<QKeyEvent*>(event);

			// AdvanceRetro: Esc goes to the app, which opens its own pause menu.
			if (AdvanceRetro::HandleKey(key_event->key(), key_event->type() == QEvent::KeyPress && !key_event->isAutoRepeat()))
				return;

			// Forward text input to imgui.'''),
        ('''				g_emu_thread->toggleFullscreen();
''', '''				// AdvanceRetro: a double click puts the whole app in fullscreen, same as F11.
				if (!AdvanceRetro::HandleKey(Qt::Key_F11, true))
					g_emu_thread->toggleFullscreen();
'''),
        ('''void DisplaySurface::handleCloseEvent(QCloseEvent* event)
{
''', '''void DisplaySurface::handleCloseEvent(QCloseEvent* event)
{
	// AdvanceRetro: closing the game goes through the app, same as F10 (a question of ours would hide behind it).
	if (AdvanceRetro::HandleKey(Qt::Key_F10, true))
	{
		event->ignore();
		return;
	}

'''),
    ],
    'pcsx2/Input/SDLInputSource.h': [
        ('''	bool m_use_raw_input = false;
''', '''	bool m_use_raw_input = false;
	bool m_players_in_order = false; // AdvanceRetro
'''),
    ],
    'pcsx2/Input/SDLInputSource.cpp': [
        ('''	m_use_raw_input = si.GetBoolValue("InputSources", "SDLRawInput", false);
''', '''	m_use_raw_input = si.GetBoolValue("InputSources", "SDLRawInput", false);
	// AdvanceRetro: players in order of arrival. Windows may number the only controller plugged in as the second one.
	m_players_in_order = si.GetBoolValue("InputSources", "AdvanceRetroOrder", false);
'''),
        ('''	if (player_id < 0 || GetControllerDataForPlayerId(player_id) != m_controllers.end())
''', '''	if (m_players_in_order)
	{
		// AdvanceRetro: only gamepads count as players. Other joystick-like devices stay out of the way (8 and up).
		player_id = gamepad ? 0 : 8;
		while (GetControllerDataForPlayerId(player_id) != m_controllers.end())
			player_id++;
	}
	else if (player_id < 0 || GetControllerDataForPlayerId(player_id) != m_controllers.end())
'''),
    ],
    'pcsx2-qt/CMakeLists.txt': [
        ('''target_sources(pcsx2-qt PRIVATE
	AboutDialog.cpp''', '''target_sources(pcsx2-qt PRIVATE
	AdvanceRetro.cpp
	AdvanceRetro.h
	AboutDialog.cpp'''),
    ],
    'pcsx2-qt/pcsx2-qt.vcxproj': [
        ('    <ClCompile Include="AboutDialog.cpp" />\n', '    <ClCompile Include="AboutDialog.cpp" />\n    <ClCompile Include="AdvanceRetro.cpp" />\n'),
        ('    <ClInclude Include="AsyncDialogs.h" />\n', '    <ClInclude Include="AsyncDialogs.h" />\n    <ClInclude Include="AdvanceRetro.h" />\n'),
    ],
    'pcsx2-qt/pcsx2-qt.vcxproj.filters': [
        ('    <ClCompile Include="AboutDialog.cpp" />\n', '    <ClCompile Include="AboutDialog.cpp" />\n    <ClCompile Include="AdvanceRetro.cpp" />\n'),
        ('    <ClInclude Include="AsyncDialogs.h" />\n', '    <ClInclude Include="AsyncDialogs.h" />\n    <ClInclude Include="AdvanceRetro.h" />\n'),
    ],
}


def aplicar(raiz: Path) -> None:
    if not (raiz / 'pcsx2-qt' / 'QtHost.cpp').is_file():
        sys.exit(f'Não parece o código do PCSX2: {raiz}')
    if 'AdvanceRetro::' in (raiz / 'pcsx2-qt' / 'QtHost.cpp').read_text(encoding='utf-8', errors='replace'):
        sys.exit('O modo integrado já está aplicado nesta pasta (comece de um código limpo do PCSX2).')
    for nome in ('AdvanceRetro.h', 'AdvanceRetro.cpp'):
        shutil.copyfile(AQUI / 'src' / nome, raiz / 'pcsx2-qt' / nome)
    for rel, trocas in EDITS.items():
        arq = raiz / rel
        bruto = arq.read_bytes().decode('utf-8')
        crlf = '\r\n' in bruto
        texto = bruto.replace('\r\n', '\n')
        for velho, novo in trocas:
            n = texto.count(velho)
            if n != 1:
                primeira = velho.strip().splitlines()[0]
                sys.exit(f'{rel}: o trecho "{primeira}" apareceu {n} vezes (esperado 1). O PCSX2 mudou: revise ps2/aplicar.py.')
            texto = texto.replace(velho, novo)
        if crlf:
            texto = texto.replace('\n', '\r\n')
        arq.write_bytes(texto.encode('utf-8'))
        print(f'  ok  {rel} ({len(trocas)} trocas)')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('uso: python ps2/aplicar.py <pasta do PCSX2>')
    aplicar(Path(sys.argv[1]).resolve())
    print('Modo integrado do AdvanceRetro aplicado.')
