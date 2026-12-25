#!/usr/bin/env python3
"""Coloca o modo integrado do AdvanceRetro no xemu. Uso: python3 aplicar.py <pasta do xemu>

Copia src/advanceretro* e põe os ganchos. Cada gancho precisa achar o trecho exato uma vez só: se o xemu mudou, para com
aviso em vez de aplicar pela metade. Rodar de novo na mesma pasta só atualiza os arquivos.
"""
import os
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
XEMU, MESON, SET, INPUT = 'ui/xemu.c', 'ui/meson.build', 'ui/xemu-settings.cc', 'ui/xemu-input.c'
HUD, AVISOS, RC = 'ui/xui/main.cc', 'ui/xui/notifications.cc', 'version.rc'
PGRAPH, DXGI = 'hw/xbox/nv2a/pgraph/pgraph.c', 'ui/xui/win32-dxgi-present.cc'
INC = '#include "advanceretro.h"\n'

# arquivo, trecho original, trecho novo
GANCHOS = [
    (MESON, "  'xemu-widescreen.c',\n))\n", "  'xemu-widescreen.c',\n  'advanceretro.cc',\n  'advanceretro-console.c',\n))\n"),
    (MESON, "  xemu_ss.add([gtk, files('xemu-os-utils-linux.c')])\n", "  xemu_ss.add([gtk, cc.find_library('X11'), files('xemu-os-utils-linux.c')])\n"),
    (XEMU, '#include "xemu-os-utils.h"\n', '#include "xemu-os-utils.h"\n' + INC),
    # começo: a nossa parte da linha de comando, e os nossos valores no lugar da configuração
    (XEMU, '    setlocale(LC_NUMERIC, "C");\n\n#ifdef _WIN32\n    if (AttachConsole', '    setlocale(LC_NUMERIC, "C");\n    argv = ar_start(&argc, argv);\n\n#ifdef _WIN32\n    if (ar_active()) {\n        // quem recebe as mensagens é o app, se quiser\n    } else if (AttachConsole'),
    (XEMU, '    atexit(xemu_settings_save);\n', '    atexit(xemu_settings_save);\n    ar_configure();\n'),
    (SET, '#include "xemu-settings.h"\n', '#include "xemu-settings.h"\n' + INC),
    (SET, '    if (base_path != NULL) {\n        return base_path;\n    }\n', '    if (base_path != NULL) {\n        return base_path;\n    }\n    if (ar_active()) {\n        base_path = ar_data_dir();\n        return base_path;\n    }\n'),
    (SET, 'bool xemu_settings_load(void)\n{\n', 'bool xemu_settings_load(void)\n{\n    if (ar_active()) { // a do xemu comum não é lida\n        config_tree.store_to_struct(&g_config);\n        return true;\n    }\n'),
    (SET, 'void xemu_settings_save(void)\n{\n', 'void xemu_settings_save(void)\n{\n    if (ar_active()) {\n        return;\n    }\n'),
    # janela dentro da do app
    (XEMU, '    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");\n', '    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, ar_active() ? "x11" : "wayland,x11");\n'),
    (XEMU, 'SDL_WINDOW_HIGH_PIXEL_DENSITY);\n', 'SDL_WINDOW_HIGH_PIXEL_DENSITY |\n        (ar_active() ? SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS : 0));\n'),
    (XEMU, '    if (m_context == NULL) {\n', '    if (m_context == NULL) {\n        ar_graphics_failed("no OpenGL 4.0");\n'),
    (XEMU, '    // Initialize offscreen rendering context now\n', '    ar_attach_window(m_window);\n\n    // Initialize offscreen rendering context now\n'),
    (XEMU, '    win32_dxgi_present_init(m_window);\n', '    if (ar_use_dxgi()) {\n        win32_dxgi_present_init(m_window);\n    }\n'),
    (XEMU, '        // HUD must process events first so that', '        if (ar_handle_event(ev)) {\n            xemu_main_loop_unlock();\n            continue;\n        }\n\n        // HUD must process events first so that'),
    (XEMU, '    update_fps();\n\n#if 0\n', '    update_fps();\n    ar_vblank();\n\n#if 0\n'),
    # os controles são os do app
    (INPUT, '#include "xemu-settings.h"\n', '#include "xemu-settings.h"\n' + INC),
    (INPUT, 'void xemu_input_init(void)\n{\n', 'void xemu_input_init(void)\n{\n    if (ar_active()) {\n        ar_input_init();\n        return;\n    }\n\n'),
    # a memória de ajustes do console: trocar para tela larga com o jogo aberto
    ('hw/xbox/smbus_storage.c', '#include "smbus.h"\n', '#include "smbus.h"\n#include "ui/advanceretro.h"\n'),
    ('hw/xbox/smbus_storage.c', '        close(fd);\n    } else {\n', '        close(fd);\n        ar_console_eeprom(s->data, s->size);\n    } else {\n'),
    # salvar com o jogo já pausado: o xemu só avisa as partes do console quando o jogo está andando. Sem o aviso, a placa de vídeo não
    # guarda a imagem na memória e solta uma trava que não pegou: no Windows, tudo para
    ('migration/savevm.c', '    global_state_store();\n    vm_stop(RUN_STATE_SAVE_VM);\n', '    global_state_store();\n    if (!runstate_is_live(saved_state)) {\n        vm_state_notify(false, RUN_STATE_SAVE_VM);\n    }\n    vm_stop(RUN_STATE_SAVE_VM);\n'),
    # NVIDIA: a imagem dividida com o Direct3D só pode ser usada pelo OpenGL depois de travada. Sem isso, a placa recusa, e o que sobra
    # (OpenGL direto numa janela que já foi do DXGI) fica preto
    (DXGI, '    if (!create_fbo(m_interop_fbo, m_interop_tex)) {\n        return false;\n    }\n',
     '    if (!m_wgl_dx_lock_objects_nv(m_wgl_device, 1, &m_wgl_object)) {\n        fprintf(stderr, "win32_dxgi_present: wglDXLockObjectsNV failed (WinError=0x%X)\\n",\n                static_cast<unsigned int>(GetLastError()));\n        ReleaseSharedResources();\n        return false;\n    }\n    if (!create_fbo(m_interop_fbo, m_interop_tex)) {\n        return false;\n    }\n    m_wgl_dx_unlock_objects_nv(m_wgl_device, 1, &m_wgl_object);\n'),
    (DXGI, '        return;\n    }\n    m_wgl_dx_lock_objects_nv(m_wgl_device, 1, &m_wgl_object);\n', '        return;\n    }\n'),
    # trocar entre OpenGL e Vulkan enquanto outra parte mexe na resolução: cada uma esperava a outra para sempre
    (PGRAPH, '    if (pg->renderer_switch_phase == PGRAPH_RENDERER_SWITCH_PHASE_CPU_WAITING) {\n        qemu_mutex_lock(&d->pgraph.renderer_lock);\n',
     '    if (pg->renderer_switch_phase == PGRAPH_RENDERER_SWITCH_PHASE_CPU_WAITING &&\n        qemu_mutex_trylock(&d->pgraph.renderer_lock)) {\n        // in use: let it finish, and try again\n        qemu_mutex_unlock(&d->pfifo.lock);\n        g_usleep(200);\n        qemu_mutex_lock(&d->pfifo.lock);\n        d->pfifo.fifo_kick = true;\n    } else if (pg->renderer_switch_phase == PGRAPH_RENDERER_SWITCH_PHASE_CPU_WAITING) {\n'),
    # as telas do xemu não aparecem: só a imagem do jogo
    (HUD, '#include "compat.hh"\n', '#include "compat.hh"\n#include "../advanceretro.h"\n'),
    (HUD, 'void xemu_hud_update(void)\n{\n', 'void xemu_hud_update(void)\n{\n    if (ar_active()) {\n        int aw, ah;\n        SDL_GetWindowSizeInPixels(xemu_get_window(), &aw, &ah);\n        RenderFramebuffer(g_tex, aw, ah, g_flip_req);\n        ar_tick(g_tex, g_flip_req);\n        return;\n    }\n\n'),
    (HUD, '    ImGui::Render();\n    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());\n', '    if (!ar_active()) {\n        ImGui::Render();\n        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());\n    }\n'),
    (AVISOS, 'void xemu_queue_notification(const char *msg)\n{\n', 'void xemu_queue_notification(const char *msg)\n{\n    if (ar_active()) {\n        return;\n    }\n'),
    (AVISOS, 'void xemu_queue_error_message(const char *msg)\n{\n', 'void xemu_queue_error_message(const char *msg)\n{\n    if (ar_active()) {\n        ar_error(msg);\n        return;\n    }\n'),
    (AVISOS, '#include "notifications.hh"\n', '#include "notifications.hh"\n#include "../advanceretro.h"\n'),
    # Windows: janela com imagem própria dentro da do app (o Windows só deixa se o programa disser que conhece o Windows 8) e pixels
    # de verdade, sem a escala da tela
    (RC, 'IDI_ICON1 ICON "ui/icons/xemu-icon.ico"\n', 'IDI_ICON1 ICON "ui/icons/xemu-icon.ico"\n1 24 "ui/advanceretro.manifest"\n'),
]
COPIAS = {'src/advanceretro.h': 'ui/advanceretro.h', 'src/advanceretro.cc': 'ui/advanceretro.cc', 'src/advanceretro-console.c': 'ui/advanceretro-console.c', 'src/advanceretro.manifest': 'ui/advanceretro.manifest'}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    raiz = sys.argv[1]
    if not os.path.isfile(os.path.join(raiz, XEMU)):
        sys.exit(f'{raiz} não parece o código do xemu')
    if not os.path.exists(os.path.join(raiz, 'ui/advanceretro.cc')):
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
            sys.exit('O xemu mudou e os ganchos precisam de revisão:\n  ' + '\n  '.join(erros))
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
