#!/usr/bin/env python3
"""Coloca o modo integrado do AdvanceRetro no Dolphin. Uso: python3 aplicar.py <pasta do Dolphin>

Copia src/AdvanceRetro.{h,cpp} e os filtros de imagem, e põe os ganchos. Cada gancho precisa achar o trecho exato uma vez só:
se o Dolphin mudou, para com aviso em vez de aplicar pela metade. Rodar de novo na mesma pasta só atualiza os arquivos.
"""
import os
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
NOGUI = 'Source/Core/DolphinNoGUI/'
INC = '#include "DolphinNoGUI/AdvanceRetro.h"\n'
MAIN, PLAT, WIN, X11 = NOGUI + 'MainNoGUI.cpp', NOGUI + 'Platform.cpp', NOGUI + 'PlatformWin32.cpp', NOGUI + 'PlatformX11.cpp'
INP = 'Source/Core/InputCommon/InputConfig'

# arquivo, trecho original, trecho novo
GANCHOS = [
    # linha de comando: tira os nossos argumentos antes de o Dolphin ler os dele, e conecta ao app
    (MAIN, '#include "DolphinNoGUI/Platform.h"\n', '#include "DolphinNoGUI/Platform.h"\n' + INC),
    (MAIN, 'int main(const int argc, char* argv[])\n{\n', 'int main(int argc, char* argv[])\n{\n  AdvanceRetro::Start(argc, argv);\n\n'),
    (MAIN, '  UICommon::Init();\n  UICommon::InitControllers(wsi);\n', '  UICommon::Init();\n  AdvanceRetro::Configure();\n  UICommon::InitControllers(wsi);\n'),
    (MAIN, '    fprintf(stderr, "Could not boot the specified file\\n");\n', '    fprintf(stderr, "Could not boot the specified file\\n");\n    AdvanceRetro::BootFailed();\n'),
    (MAIN, '  return main(argc, argv.data());\n', '  const int code = main(argc, argv.data());\n  AdvanceRetro::End(code);\n  return code;\n'),
    # controles: quando o Dolphin vai ler a configuração dele, a do app entra no lugar
    (INP + '.h', '  bool LoadConfig();\n', '  bool LoadConfig();\n  static inline bool (*s_load_instead)(InputConfig& config) = nullptr; // AdvanceRetro\n'),
    (INP + '.cpp', 'bool InputConfig::LoadConfig()\n{\n', 'bool InputConfig::LoadConfig()\n{\n  if (s_load_instead && s_load_instead(*this))\n    return true;\n\n'),
    # laço principal: os comandos do app
    (PLAT, '#include "DolphinNoGUI/Platform.h"\n', '#include "DolphinNoGUI/Platform.h"\n' + INC),
    (PLAT, 'void Platform::UpdateRunningFlag()\n{\n', 'void Platform::UpdateRunningFlag()\n{\n  if (!AdvanceRetro::Tick())\n    m_running.Clear();\n'),
    # janela do jogo no Windows: nasce escondida e vira filha da janela do app
    (WIN, '#include "DolphinNoGUI/Platform.h"\n', '#include "DolphinNoGUI/Platform.h"\n' + INC),
    (WIN, '  ShowWindow(m_hwnd, SW_SHOW);\n', '  AdvanceRetro::AttachWindow(nullptr, m_hwnd);\n  if (!AdvanceRetro::IsEmbedded())\n    ShowWindow(m_hwnd, SW_SHOW);\n'),
    (WIN, '  switch (msg)\n  {\n  case WM_NCCREATE:\n', '  long long result = 0;\n  if (AdvanceRetro::HandleMessage(hwnd, msg, wParam, lParam, &result))\n    return static_cast<LRESULT>(result);\n  switch (msg)\n  {\n  case WM_NCCREATE:\n'),
    # a mesma coisa no Linux (só nos testes)
    (X11, '#include "DolphinNoGUI/Platform.h"\n', '#include "DolphinNoGUI/Platform.h"\n' + INC),
    (X11, '  XMapRaised(m_display, m_window);\n', '  AdvanceRetro::AttachWindow(m_display, reinterpret_cast<void*>(m_window));\n  if (!AdvanceRetro::IsEmbedded())\n    XMapRaised(m_display, m_window);\n'),
    (X11, '    XNextEvent(m_display, &event);\n', '    XNextEvent(m_display, &event);\n    if (AdvanceRetro::HandleX11Event(&event))\n      continue;\n'),
    # estado salvo que não abriu: o Dolphin só escreve na tela; aqui também avisa, e o "pronto" só vale quando abriu mesmo
    ('Source/Core/Core/State.cpp', '  if (s_on_after_load_callback)\n    s_on_after_load_callback();\n',
     '  if (!loaded_successfully)\n    PanicAlertFmt("AdvanceRetro: savestate");\n  else if (s_on_after_load_callback)\n    s_on_after_load_callback();\n'),
    # janela do jogo com imagem própria dentro da do app: o Windows só deixa se o programa disser que conhece o Windows 8
    (NOGUI + 'DolphinNoGUI.exe.manifest', '    <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>\n',
     '    <supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>\n    <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>\n    <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>\n'),
    # arquivos de compilação
    (NOGUI + 'CMakeLists.txt', 'add_executable(dolphin-nogui\n', 'add_executable(dolphin-nogui\n  AdvanceRetro.cpp\n  AdvanceRetro.h\n'),
]
COPIAS = {
    'src/AdvanceRetro.h': NOGUI + 'AdvanceRetro.h',
    'src/AdvanceRetro.cpp': NOGUI + 'AdvanceRetro.cpp',
    'filtros/AdvanceRetro-TV.glsl': 'Data/Sys/Shaders/AdvanceRetro-TV.glsl',
    'filtros/AdvanceRetro-TV-antiga.glsl': 'Data/Sys/Shaders/AdvanceRetro-TV-antiga.glsl',
}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    raiz = sys.argv[1]
    if not os.path.isfile(os.path.join(raiz, MAIN)):
        sys.exit(f'{raiz} não parece o código do Dolphin')
    if not os.path.exists(os.path.join(raiz, NOGUI, 'AdvanceRetro.cpp')):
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
            sys.exit('O Dolphin mudou e os ganchos precisam de revisão:\n  ' + '\n  '.join(erros))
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
