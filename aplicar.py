#!/usr/bin/env python3
"""Coloca o modo integrado do AdvanceRetro no Flycast. Uso: python3 aplicar.py <pasta do Flycast>

Copia src/AdvanceRetro.{h,cpp} e põe os ganchos. Cada gancho precisa achar o trecho exato uma vez só: se o Flycast mudou, para
com aviso em vez de aplicar pela metade. Rodar de novo na mesma pasta só atualiza os arquivos.
"""
import os
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
INC = '#include "AdvanceRetro.h"\n'
NULLDC, UI, GUI, SDL = 'core/nullDC.cpp', 'core/ui/mainui.cpp', 'core/ui/gui.cpp', 'core/sdl/sdl.cpp'
EMU, CFG, WIN = 'core/emulator.cpp', 'core/cfg/cfg.cpp', 'core/windows/winmain.cpp'
AUDIO = 'core/audio/audiostream.cpp'

# arquivo, trecho original, trecho novo
GANCHOS = [
    # começo: a nossa parte da linha de comando, e os nossos valores por cima da configuração
    (NULLDC, '#include "input/maplelink.h"\n', '#include "input/maplelink.h"\n' + INC),
    (NULLDC, '\t\tconfig::parseCommandLine(argc, argv);\n', '\t\tAdvanceRetro::Start(argc, argv);\n\t\tconfig::parseCommandLine(argc, argv);\n'),
    (NULLDC, '\t\t\tLogManager::Init();\n\t\t\tconfig::Settings::instance().load(false);\n', '\t\t\tLogManager::Init();\n\t\t\tAdvanceRetro::Configure();\n\t\t\tconfig::Settings::instance().load(false);\n'),
    (NULLDC, '\t\tERROR_LOG(BOOT, "flycast_init failed: %s", e.what());\n', '\t\tERROR_LOG(BOOT, "flycast_init failed: %s", e.what());\n\t\tAdvanceRetro::GraphicsFailed(e.what());\n'),
    (NULLDC, '\tNOTICE_LOG(SAVESTATE, "Saved state to %s size %d"', '\tAdvanceRetro::StateDone();\n\tNOTICE_LOG(SAVESTATE, "Saved state to %s size %d"'),
    (NULLDC, '\t    NOTICE_LOG(SAVESTATE, "Loaded state ver %d', '\t\tAdvanceRetro::StateDone();\n\t    NOTICE_LOG(SAVESTATE, "Loaded state ver %d'),
    # o pedido de redesenhar só vem com a fila vazia: seguir depois dele, para a janela nunca prender o emulador
    (WIN, '\t\tDispatchMessage(&msg);\n\t}\n#endif\n}\n', '\t\tDispatchMessage(&msg);\n\t\tif (msg.message == WM_PAINT)\n\t\t\tbreak;\n\t}\n#endif\n}\n'),
    # PC sem saída de som: o SDL esperaria 8 segundos por uma a cada pausa. Quando a pessoa ligar um fone, o próximo começo já acha
    (AUDIO, '#include "emulator.h"\n', '#include "emulator.h"\n' + INC),
    (AUDIO, '\tTermAudio();\n\n\tstd::string slug = config::AudioBackend;\n', '\tTermAudio();\n\tif (AdvanceRetro::NoSoundCard())\n\t\treturn;\n\n\tstd::string slug = config::AudioBackend;\n'),
    # nada do que muda aqui fica na configuração do Flycast
    (CFG, '#include "stdclass.h"\n', '#include "stdclass.h"\n' + INC),
    (CFG, 'static void saveFile()\n{\n', 'static void saveFile()\n{\n\tif (AdvanceRetro::IsActive())\n\t\treturn;\n'),
    # o memory card que a pessoa já tinha no lugar comum é copiado para a pasta do app, e não movido
    ('core/hw/maple/maple_devs.cpp', '#include "maple_devs.h"\n', '#include "maple_devs.h"\n' + INC),
    ('core/hw/maple/maple_devs.cpp', '\t\t\t\tif (fullSave())\n', '\t\t\t\tif (fullSave() && !AdvanceRetro::IsActive())\n'),
    # laço principal
    (UI, '#include "oslib/i18n.h"\n', '#include "oslib/i18n.h"\n' + INC),
    (UI, '\tos_UpdateInputState();\n', '\tos_UpdateInputState();\n\tAdvanceRetro::Tick();\n'),
    (UI, '\t\t\tif (!emu.render())\n\t\t\t\treturn false;\n', '\t\t\tif (!emu.render())\n\t\t\t\treturn false;\n\t\t\tAdvanceRetro::Flipped();\n'),
    (UI, '\t\tERROR_LOG(RENDERER, "Renderer initialization failed");\n', '\t\tERROR_LOG(RENDERER, "Renderer initialization failed");\n\t\tAdvanceRetro::GraphicsFailed("renderer initialization failed");\n'),
    # as telas do Flycast não aparecem: carregando, pausa, avisos em inglês e a volta para a lista de jogos
    (GUI, 'bool game_started;\n', INC + '\nbool game_started;\n'),
    (GUI, 'void gui_stop_game(const std::string& message)\n{\n', 'void gui_stop_game(const std::string& message)\n{\n\tif (AdvanceRetro::GameStopped(message))\n\t\treturn;\n'),
    (GUI, 'void os_notify(const char *msg, int durationMs, const char *details)\n{\n', 'void os_notify(const char *msg, int durationMs, const char *details)\n{\n\tif (AdvanceRetro::IsActive()) {\n\t\tNOTICE_LOG(COMMON, "%s", msg);\n\t\treturn;\n\t}\n'),
    (GUI, '\tdrawBoxartBackground();\n\tcenterNextWindow();\n\tImGui::SetNextWindowSize(ScaledVec2(330, 0));\n', '\tif (!AdvanceRetro::IsActive())\n\t\tdrawBoxartBackground();\n\tcenterNextWindow();\n\tif (AdvanceRetro::IsActive())\n\t\tImGui::SetNextWindowPos(ImVec2(-10000.f, -10000.f));\n\tImGui::SetNextWindowSize(ScaledVec2(330, 0));\n'),
    (GUI, '\t\t\t\t\tgui_setState(GuiState::Closed);\n\t\t\t\t\tImGui::Text("%s", label);\n', '\t\t\t\t\tgui_setState(AdvanceRetro::Booted() ? GuiState::Closed : GuiState::Pause);\n\t\t\t\t\tImGui::Text("%s", label);\n'),
    (GUI, '\t\ttoast.draw();\n\t\tdrawPauseIcon();\n', '\t\tif (!AdvanceRetro::IsActive()) {\n\t\t\ttoast.draw();\n\t\t\tdrawPauseIcon();\n\t\t}\n'),
    # janela dentro da do app
    (SDL, '#include "oslib/i18n.h"\n', '#include "oslib/i18n.h"\n' + INC),
    (SDL, '\twhile (SDL_PollEvent(&event))\n\t{\n', '\twhile (SDL_PollEvent(&event))\n\t{\n\t\tif (AdvanceRetro::HandleEvent(&event))\n\t\t\tcontinue;\n'),
    (SDL, '\twindow = SDL_CreateWindow("Flycast", ', '\tif (AdvanceRetro::IsActive())\n\t\tflags |= SDL_WINDOW_HIDDEN;\n\twindow = SDL_CreateWindow("Flycast", '),
    (SDL, '\tif (flags & SDL_WINDOW_RESIZABLE)\n', '\tif ((flags & SDL_WINDOW_RESIZABLE) && !AdvanceRetro::IsActive())\n'),
    (SDL, '\tvoid *windowCtx = window;\n', '\tAdvanceRetro::AttachWindow(window);\n\tvoid *windowCtx = window;\n'),
    (SDL, '\t} catch (const FlycastException& e) {\n\t\tSDL_ShowSimpleMessageBox(', '\t} catch (const FlycastException& e) {\n\t\tAdvanceRetro::GraphicsFailed(e.what());\n\t\tSDL_ShowSimpleMessageBox('),
    # a velocidade escolhida
    (EMU, '#include "emulator.h"\n', '#include "emulator.h"\n' + INC),
    (EMU, '\tEventManager::event(Event::VBlank);\n', '\tEventManager::event(Event::VBlank);\n\tAdvanceRetro::VBlank();\n'),
    # Windows: um erro sem conserto fecha, em vez de abrir uma caixa em inglês atrás do app
    (WIN, '#include "stdclass.h"\n', '#include "stdclass.h"\n' + INC),
    (WIN, '#ifndef TARGET_UWP\n\t\tMessageBox(NULL, i18n::T("Flycast Error")', '\t\tAdvanceRetro::GraphicsFailed(e.what());\n#ifndef TARGET_UWP\n\t\tMessageBox(NULL, i18n::T("Flycast Error")'),
    ('CMakeLists.txt', '\t\tcore/nullDC.cpp\n', '\t\tcore/nullDC.cpp\n\t\tcore/AdvanceRetro.h\n\t\tcore/AdvanceRetro.cpp\n'),
    # arquivos de compilação, e o manifesto: janela com imagem própria dentro da do app (o Windows só deixa se o programa disser que
    # conhece o Windows 8) e pixels de verdade, sem a escala da tela
    ('CMakeLists.txt', '\t\t\ttarget_sources(${PROJECT_NAME} PRIVATE shell/windows/flycast.rc)\n', '\t\t\ttarget_sources(${PROJECT_NAME} PRIVATE shell/windows/flycast.rc shell/windows/advanceretro.manifest)\n'),
]
COPIAS = {'src/AdvanceRetro.h': 'core/AdvanceRetro.h', 'src/AdvanceRetro.cpp': 'core/AdvanceRetro.cpp', 'src/advanceretro.manifest': 'shell/windows/advanceretro.manifest'}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    raiz = sys.argv[1]
    if not os.path.isfile(os.path.join(raiz, NULLDC)):
        sys.exit(f'{raiz} não parece o código do Flycast')
    if not os.path.exists(os.path.join(raiz, 'core/AdvanceRetro.cpp')):
        textos, erros = {}, []
        for arq, velho, novo in GANCHOS:
            if arq not in textos:
                with open(os.path.join(raiz, arq), encoding='utf-8', newline='') as f:
                    t = f.read()
                textos[arq] = [t.replace('\r\n', '\n'), '\r\n' in t]
            n = textos[arq][0].count(velho)
            if n != 1:
                erros.append(f'{arq}: o trecho "{velho.strip().splitlines()[0]}" apareceu {n} vezes (esperado: 1)')
                continue
            textos[arq][0] = textos[arq][0].replace(velho, novo)
        if erros:
            sys.exit('O Flycast mudou e os ganchos precisam de revisão:\n  ' + '\n  '.join(erros))
        for arq, (t, crlf) in textos.items():
            with open(os.path.join(raiz, arq), 'w', encoding='utf-8', newline='') as f:
                f.write(t.replace('\n', '\r\n') if crlf else t)
        print(f'aplicado: {len(GANCHOS)} ganchos em {len(textos)} arquivos')
    for origem, destino in COPIAS.items():
        with open(os.path.join(AQUI, origem), encoding='utf-8') as f:
            t = f.read()
        with open(os.path.join(raiz, destino), 'w', encoding='utf-8', newline='') as f:
            f.write(t)


main()
