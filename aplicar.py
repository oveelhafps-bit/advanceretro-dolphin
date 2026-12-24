#!/usr/bin/env python3
"""Coloca o modo integrado do AdvanceRetro no PPSSPP. Uso: python3 aplicar.py <pasta do PPSSPP>

Copia src/AdvanceRetro.{h,cpp} e põe os ganchos. Cada gancho precisa achar o trecho exato uma vez só: se o PPSSPP mudou, para
com aviso em vez de aplicar pela metade. Rodar de novo na mesma pasta só atualiza os arquivos.
"""
import os
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
INC = '#include "UI/AdvanceRetro.h"\n'
APP, EMU, SDL = 'UI/NativeApp.cpp', 'UI/EmuScreen.cpp', 'SDL/SDLMain.cpp'
OSD, OSDH = 'Common/System/OSD.cpp', 'Common/System/OSD.h'
WMAIN, WWIN, WEMU = 'Windows/main.cpp', 'Windows/MainWindow.cpp', 'Windows/EmuThread.cpp'

# arquivo, trecho original, trecho novo
GANCHOS = [
    # o programa em si (igual em todos os sistemas)
    (APP, '#include "UI/EmuScreen.h"\n', INC + '#include "UI/EmuScreen.h"\n'),
    (APP, '\tPostLoadConfig();\n\n#if PPSSPP_PLATFORM(ANDROID)\n', '\tAdvanceRetro::Configure();\n\tPostLoadConfig();\n\n#if PPSSPP_PLATFORM(ANDROID)\n'),
    # a memória de placas de vídeo que falharam é a do PPSSPP comum: aqui quem escolhe é o app
    (APP, '\tCheckFailedGPUBackends();\n\tSetGPUBackend(', '\tif (!AdvanceRetro::IsActive())\n\t\tCheckFailedGPUBackends();\n\tSetGPUBackend('),
    (APP, '\tPROFILE_END_FRAME();\n\n\tif (System_GetPropertyInt(', '\tPROFILE_END_FRAME();\n\tAdvanceRetro::Tick(g_screenManager);\n\n\tif (System_GetPropertyInt('),
    (APP, 'bool NativeKey(const KeyInput &key) {\n', 'bool NativeKey(const KeyInput &key) {\n\tif (AdvanceRetro::HandleKey(key))\n\t\treturn true;\n'),
    (APP, 'void NativeAxis(const AxisInput *axes, size_t count) {\n', 'void NativeAxis(const AxisInput *axes, size_t count) {\n\tif (AdvanceRetro::HandleAxis(axes, count))\n\t\treturn;\n'),
    # a tela do jogo: abriu, não abriu, mostrou um quadro, e a pausa do app
    (EMU, '#include "UI/EmuScreen.h"\n', INC + '#include "UI/EmuScreen.h"\n'),
    (EMU, '\tif (!errorMessage_.empty()) {\n\t\tauto err', '\tif (!errorMessage_.empty() && AdvanceRetro::BootFailed(errorMessage_)) {\n\t\terrorMessage_.clear();\n\t\treturn;\n\t}\n\n\tif (!errorMessage_.empty()) {\n\t\tauto err'),
    (EMU, '\tbootIsReset_ = false;\n\n\t// Reset views', '\tbootIsReset_ = false;\n\tAdvanceRetro::Booted();\n\n\t// Reset views'),
    (EMU, 'void EmuScreen::HandleFlip() {\n', 'void EmuScreen::HandleFlip() {\n\tAdvanceRetro::Flipped();\n'),
    (EMU, 'bool EmuScreen::ShouldRunEmulation(ScreenRenderMode mode) const {\n', 'bool EmuScreen::ShouldRunEmulation(ScreenRenderMode mode) const {\n\tif (!AdvanceRetro::ShouldRun()) {\n\t\treturn false;\n\t}\n'),
    (EMU, '\t\t\t// Need to check for gpu here, we might be in reset.\n', '\t\t\t// Need to check for gpu here, we might be in reset.\n\t\t\tif (AdvanceRetro::IsActive())\n\t\t\t\tSaveState::Process(); // salvar e abrir um estado com o menu do app aberto\n'),
    (EMU, 'void EmuScreen::darken() {\n\tif (', 'void EmuScreen::darken() {\n\tif (AdvanceRetro::IsActive() || '),
    # avisos curtos em inglês por cima do jogo (as conquistas continuam)
    (OSDH, 'class OnScreenDisplay {\npublic:\n', 'class OnScreenDisplay {\npublic:\n\tstatic inline bool s_quiet = false; // AdvanceRetro\n\n'),
    (OSD, 'std::string_view icon, float duration_s, const char *id) {\n', 'std::string_view icon, float duration_s, const char *id) {\n\tif (s_quiet && type <= OSDType::MESSAGE_CENTERED_ERROR)\n\t\treturn;\n\n'),
    # Windows: linha de comando, janela dentro da do app, saída
    (WMAIN, '#include "Windows/MainWindow.h"\n', '#include "Windows/MainWindow.h"\n' + INC),
    (WMAIN, '\tLocalFree(wargv);\n\n\treturn wideArgs;\n', '\tLocalFree(wargv);\n\n\treturn AdvanceRetro::Start(wideArgs);\n'),
    (WMAIN, '#ifndef _DEBUG\n\t// See #11719 - too many Vulkan drivers crash on basic init.\n\tif (', '\tAdvanceRetro::Configure();\n\n#ifndef _DEBUG\n\t// See #11719 - too many Vulkan drivers crash on basic init.\n\tif (!AdvanceRetro::IsActive() && '),
    (WWIN, '#include "Windows/MainWindow.h"\n', '#include "Windows/MainWindow.h"\n' + INC),
    (WWIN, '\t\tg_hMenu = GetMenu(hwndMain);\n', '\t\tg_hMenu = GetMenu(hwndMain);\n\n\t\tif (AdvanceRetro::IsActive()) {\n\t\t\tAdvanceRetro::AttachWindow(hwndMain);\n\t\t\tg_inForcedResize = false;\n\t\t\tHandleSizeChange();\n\t\t\treturn TRUE;\n\t\t}\n'),
    (WWIN, '\t\tstatic bool firstErase = true;\n', '\t\tstatic bool firstErase = true;\n\t\tlong long ours = 0;\n\t\tif (message == WM_USER_UPDATE_UI || message == WM_USER_APPLY_FULLSCREEN || message == WM_USER_WINDOW_TITLE_CHANGED) {\n\t\t\tif (AdvanceRetro::IsActive())\n\t\t\t\treturn 0;\n\t\t} else if (AdvanceRetro::HandleMessage(hWnd, message, wParam, lParam, &ours)) {\n\t\t\treturn (LRESULT)ours;\n\t\t}\n'),
    (WEMU, '#include "Windows/MainWindow.h"\n', '#include "Windows/MainWindow.h"\n' + INC),
    (WEMU, '\tif (!success) {\n\t\t// Before anything', '\tif (!success) {\n\t\tAdvanceRetro::GraphicsFailed(error_string);\n\t\t// Before anything'),
    (WEMU, '\tNativeShutdown();\n\n\tPostMessage(', '\tNativeShutdown();\n\tAdvanceRetro::End(0);\n\n\tPostMessage('),
    # janela do jogo com imagem própria dentro da do app (Vulkan): o Windows só deixa se o programa disser que conhece o Windows 8
    ('Windows/PPSSPP.manifest', '  <application xmlns="urn:schemas-microsoft-com:asm.v3">\n',
     '  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">\n    <application>\n      <supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>\n      <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>\n      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>\n    </application>\n  </compatibility>\n  <application xmlns="urn:schemas-microsoft-com:asm.v3">\n'),
    # o app manda pixels de verdade; sem isto o Windows os multiplicaria pela escala da tela (125%, 150%...)
    ('Windows/PPSSPP.manifest', '      <longPathAware ', '      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2, PerMonitor</dpiAwareness>\n      <longPathAware '),
    # Linux (só nos testes). A tela virtual diz ter 0 Hz, e com isso a imagem pararia acima da velocidade normal
    (SDL, '\tg_RefreshRate = displayMode.refresh_rate;\n', '\tg_RefreshRate = displayMode.refresh_rate > 0 ? displayMode.refresh_rate : 60;\n'),
    (SDL, '#include "SDL/SDLJoystick.h"\n', '#include "SDL/SDLJoystick.h"\n' + INC),
    (SDL, '\tTimeInit();\n\n\tg_logManager.EnableOutput(', '\tTimeInit();\n\n\tstatic std::vector<std::string> arArgs(argv, argv + argc);\n\tAdvanceRetro::Start(arArgs);\n\tstatic std::vector<char *> arArgv;\n\tfor (auto &arg : arArgs)\n\t\tarArgv.push_back(arg.data());\n\targc = (int)arArgv.size();\n\targv = arArgv.data();\n\n\tg_logManager.EnableOutput('),
    (SDL, '\tEnableFZ();\n\n\tEmuThreadStart(graphicsContext);\n', '\tEnableFZ();\n\n\tAdvanceRetro::AttachWindow(window);\n\tEmuThreadStart(graphicsContext);\n'),
    (SDL, 'InputStateTracker *inputTracker) {\n\t// We have', 'InputStateTracker *inputTracker) {\n\tif (AdvanceRetro::HandleSDLEvent(&event))\n\t\treturn;\n\t// We have'),
    (SDL, '\tfprintf(stderr, "Leaving main\\n");\n', '\tAdvanceRetro::End(0);\n\tfprintf(stderr, "Leaving main\\n");\n'),
    # arquivos de compilação
    ('CMakeLists.txt', '\tUI/EmuScreen.cpp\n', '\tUI/EmuScreen.cpp\n\tUI/AdvanceRetro.h\n\tUI/AdvanceRetro.cpp\n'),
    ('UI/UI.vcxproj', '    <ClCompile Include="EmuScreen.cpp" />\n', '    <ClCompile Include="EmuScreen.cpp" />\n    <ClCompile Include="AdvanceRetro.cpp" />\n'),
    ('UI/UI.vcxproj', '    <ClInclude Include="EmuScreen.h" />\n', '    <ClInclude Include="EmuScreen.h" />\n    <ClInclude Include="AdvanceRetro.h" />\n'),
]
COPIAS = {'src/AdvanceRetro.h': 'UI/AdvanceRetro.h', 'src/AdvanceRetro.cpp': 'UI/AdvanceRetro.cpp'}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    raiz = sys.argv[1]
    if not os.path.isfile(os.path.join(raiz, APP)):
        sys.exit(f'{raiz} não parece o código do PPSSPP')
    if not os.path.exists(os.path.join(raiz, 'UI/AdvanceRetro.cpp')):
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
            sys.exit('O PPSSPP mudou e os ganchos precisam de revisão:\n  ' + '\n  '.join(erros))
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
