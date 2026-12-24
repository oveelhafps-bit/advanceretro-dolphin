#!/usr/bin/env python3
"""Coloca o modo integrado do AdvanceRetro no Cemu. Uso: python3 aplicar.py <pasta do Cemu>

Copia src/ e põe os ganchos. Cada gancho precisa achar o trecho exato uma vez só: se o Cemu mudou, para com aviso em vez de aplicar
pela metade. Rodar de novo na mesma pasta só atualiza os arquivos.
"""
import os
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
INC = '#include "AdvanceRetro.h"\n'
MAIN, CORE = 'src/main.cpp', 'src/Cafe/HW/Latte/Core/'
ALVO, FIO, TEMPO, CACHE = CORE + 'LatteRenderTarget.cpp', CORE + 'LatteThread.cpp', CORE + 'LatteTiming.cpp', CORE + 'LatteShaderCache.cpp'
VK = 'src/Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.cpp'
RELOGIO, AGENDA, FIOS = 'src/Cafe/HW/Espresso/PPCTimer.cpp', 'src/Cafe/HW/Espresso/PPCScheduler.cpp', 'src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp'
SOM, CONTROLE = 'src/Cafe/OS/libs/snd_core/ax_out.cpp', 'src/input/InputManager.cpp'

# o começo do programa: a linha de comando vai inteira para o modo integrado
ENTRADA_WIN = '''	auto parse_rc = LaunchSettings::HandleCommandline(lpCmdLine);
	if (parse_rc.has_value())
		return *parse_rc;
	WindowSystem::Create();
	return 0;
'''
ENTRADA_WIN_NOVA = '''	std::vector<std::string> args;
	int count = 0;
	if (LPWSTR* const words = CommandLineToArgvW(GetCommandLineW(), &count))
	{
		for (int i = 1; i < count; i++)
			args.push_back(boost::nowide::narrow(words[i]));
		LocalFree(words);
	}
	return AdvanceRetro::Main(args);
'''
ENTRADA = '''	auto parse_rc = LaunchSettings::HandleCommandline(argc, argv);
  if (parse_rc.has_value())
		return *parse_rc;
	WindowSystem::Create();
	return 0;
'''

# arquivo, trecho original, trecho novo
GANCHOS = [
    # começo, e a lista de jogos (daqui, para não estragar a do Cemu comum, que é de outra versão)
    (MAIN, '#include "WindowSystem.h"\n', '#include "WindowSystem.h"\n' + INC),
    (MAIN, '#include <objbase.h>\n', '#include <objbase.h>\n#include <shellapi.h>\n'),
    (MAIN, ENTRADA_WIN, ENTRADA_WIN_NOVA),
    (MAIN, ENTRADA, '\treturn AdvanceRetro::Main(std::vector<std::string>(argv + 1, argv + argc));\n'),
    (MAIN, 'ActiveSettings::GetUserDataPath("title_list_cache.xml")', 'ActiveSettings::GetCachePath("title_list_cache.xml")'),
    # a interface é a nossa
    ('src/gui/CMakeLists.txt', '    target_link_libraries(CemuGui INTERFACE CemuWxGui)\nendif()\n', '    target_link_libraries(CemuGui INTERFACE CemuWxGui)\nelse()\n    add_subdirectory(advanceretro)\n    target_link_libraries(CemuGui INTERFACE CemuArGui)\nendif()\n'),
    # controles: quem liga é o app. Os perfis e os aparelhos do Cemu ficam de fora
    (CONTROLE, '#include "util/EventService.h"\n', '#include "util/EventService.h"\n' + INC),
    (CONTROLE, '#if HAS_KEYBOARD\n\tcreate_provider<KeyboardControllerProvider>();\n', '\tif (!AdvanceRetro::IsActive()) {\n#if HAS_KEYBOARD\n\tcreate_provider<KeyboardControllerProvider>();\n'),
    (CONTROLE, '\tcreate_provider<WiimoteControllerProvider>();\n#endif\n', '\tcreate_provider<WiimoteControllerProvider>();\n#endif\n\t}\n'),
    (CONTROLE, 'void InputManager::load() noexcept\n{\n', 'void InputManager::load() noexcept\n{\n\tif (AdvanceRetro::IsActive())\n\t\treturn;\n'),
    (CONTROLE, 'void InputManager::apply_game_profile()\n{\n', 'void InputManager::apply_game_profile()\n{\n\tif (AdvanceRetro::IsActive())\n\t\treturn;\n'),
    # pausa: as três partes do processador esperam entre uma fatia e outra, e o relógio do console para junto
    (FIOS, '#include "util/helpers/helpers.h"\n', '#include "util/helpers/helpers.h"\n' + INC),
    (FIOS, '\t\t\tif (isMainCore)\n\t\t\t{\n\t\t\t\t__OSCheckSystemEvents();\n', '\t\t\tif (isMainCore)\n\t\t\t{\n\t\t\t\tAdvanceRetro::WaitWhilePaused();\n\t\t\t\t__OSCheckSystemEvents();\n'),
    (FIOS, '\t\t\t// reschedule\n\t\t\t__OSLockScheduler();\n', '\t\t\t// reschedule\n\t\t\tAdvanceRetro::WaitWhilePaused();\n\t\t\t__OSLockScheduler();\n'),
    (AGENDA, 'uint32 ppcThreadQuantum = ', INC + '\nuint32 ppcThreadQuantum = '),
    (AGENDA, '\t__OSLockScheduler();\n\tcoreinit::__OSThreadSwitchToNext();\n', '\tAdvanceRetro::WaitWhilePaused();\n\t__OSLockScheduler();\n\tcoreinit::__OSThreadSwitchToNext();\n'),
    # pausa e velocidade do relógio do console
    (RELOGIO, '#include "Common/cpu_features.h"\n', '#include "Common/cpu_features.h"\n' + INC),
    (RELOGIO, '\tuint64 rdtscCurrentMeasure = __rdtsc();\n', '\tuint64 rdtscCurrentMeasure = __rdtsc();\n\tif (AdvanceRetro::IsPaused())\n\t{\n\t\t_rdtscLastMeasure = std::max(_rdtscLastMeasure, rdtscCurrentMeasure);\n\t\tsTimerSpinlock.unlock();\n\t\treturn _tickSummary;\n\t}\n'),
    (RELOGIO, '\telapsedTick >>= timerShiftFactor;\n', '\telapsedTick >>= timerShiftFactor;\n\tif (const uint64 speed = AdvanceRetro::Speed(); speed != 100)\n\t{\n\t\tstatic uint64 speedRemainder = 0;\n\t\tconst uint64 scaled = elapsedTick * speed + speedRemainder;\n\t\telapsedTick = scaled / 100;\n\t\tspeedRemainder = scaled % 100;\n\t}\n'),
    # o tempo da tela
    (TEMPO, '#include "Cafe/CafeSystem.h"\n', '#include "Cafe/CafeSystem.h"\n' + INC),
    (TEMPO, 'void LatteTiming_NotifyHostVSync();\n', 'void LatteTiming_NotifyHostVSync();\nvoid LatteRenderTarget_RedrawLast();\n'),
    (TEMPO, '\t\ttick /= 1002ull;\n\t\ttick /= 60ull;\n\t}\n', '\t\ttick /= 1002ull;\n\t\ttick /= 60ull;\n\t}\n\tif (const unsigned speed = AdvanceRetro::Speed(); speed != 100)\n\t\ttick = tick * 100 / speed;\n'),
    (TEMPO, 'void LatteTiming_HandleTimedVsync()\n{\n', 'void LatteTiming_HandleTimedVsync()\n{\n\tif (AdvanceRetro::IsPaused())\n\t{\n\t\tif (AdvanceRetro::TakeRedraw())\n\t\t\tLatteRenderTarget_RedrawLast();\n\t\tstd::this_thread::sleep_for(std::chrono::milliseconds(2));\n\t\treturn;\n\t}\n'),
    # o som acompanha a velocidade
    (SOM, '#include "Common/CafeStaticVar.h"\n', '#include "Common/CafeStaticVar.h"\n' + INC),
    (SOM, '\tvoid AXOut_update()\n\t{\n', '\tvoid AXOut_update()\n\t{\n\t\tconst auto atSpeed = [](auto time) { return time * 100 / AdvanceRetro::Speed(); };\n'),
    (SOM, '\t\tconst auto wait_duration = additional_blocks_required ? kWaitDurationFast : kWaitDuration;\n', '\t\tconst auto wait_duration = atSpeed(additional_blocks_required ? kWaitDurationFast : kWaitDuration);\n'),
    (SOM, '\t\tif ((now - s_last_check) < kWaitDurationMinimum)\n', '\t\tif ((now - s_last_check) < atSpeed(kWaitDurationMinimum))\n'),
    # as duas telas na mesma janela
    (ALVO, 'void LatteRenderTarget_itHLESwapScanBuffer()\n{\n', 'void LatteRenderTarget_FinishFrame();\n\nvoid LatteRenderTarget_itHLESwapScanBuffer()\n{\n\tLatteRenderTarget_FinishFrame();\n'),
    (ALVO, 'sint32 _currentOutputImageWidth = 0;\n', INC + '''
void LatteThread_HandleOSScreen();

// a última imagem que o jogo mandou para a TV e para o GamePad: é mostrada de novo quando a janela muda com o jogo em pausa
struct LastScreen
{
	bool valid = false;
	MPTR colorBufferPtr;
	uint32 width, height, slice, format, pitch;
	Latte::E_HWTILEMODE tilemode;
	uint32 swizzle;
};
static LastScreen s_lastScreen[2];

static void LatteRenderTarget_showAgain(int which, uint32 renderTarget)
{
	const LastScreen s = s_lastScreen[which];
	if (s.valid)
		LatteRenderTarget_itHLECopyColorBufferToScanBuffer(s.colorBufferPtr, s.width, s.height, s.slice, s.format, s.pitch, s.tilemode, s.swizzle, renderTarget);
}

void LatteRenderTarget_ForgetScreens()
{
	s_lastScreen[0].valid = s_lastScreen[1].valid = false;
}

// fim do quadro: há jogos que só mandam a tela do GamePad quando ela muda
void LatteRenderTarget_FinishFrame()
{
	if (AdvanceRetro::GamepadMissing() && s_lastScreen[1].valid && s_lastScreen[1].colorBufferPtr != s_lastScreen[0].colorBufferPtr)
		LatteRenderTarget_showAgain(1, RENDER_TARGET_DRC);
}

void LatteRenderTarget_RedrawLast()
{
	for (auto& screen : LatteGPUState.osScreen.screen)
	{
		if (screen.isEnabled)
			screen.flipExecuteCount.store(screen.flipRequestCount - 1);
	}
	LatteThread_HandleOSScreen();
	if (!s_lastScreen[0].valid && !s_lastScreen[1].valid)
		return;
	LatteRenderTarget_showAgain(0, RENDER_TARGET_TV);
	LatteRenderTarget_showAgain(1, RENDER_TARGET_DRC);
	g_renderer->SwapBuffers(true, false);
}

sint32 _currentOutputImageWidth = 0;
'''),
    (ALVO, 'void LatteRenderTarget_getScreenImageArea(sint32* x, sint32* y, sint32* width, sint32* height, sint32* fullWidth, sint32* fullHeight, bool padView)\n{\n\tint w, h;\n',
     'void LatteRenderTarget_getScreenImageArea(sint32* x, sint32* y, sint32* width, sint32* height, sint32* fullWidth, sint32* fullHeight, bool padView)\n{\n\tint w, h;\n' + '''	if (AdvanceRetro::IsActive())
	{
		// quem pergunta quer saber onde está a tela do GamePad (o toque)
		WindowSystem::GetWindowPhysSize(w, h);
		const auto screen = AdvanceRetro::Place(true, 854, 480);
		const AdvanceRetro::Area area = screen.cells ? screen.image : AdvanceRetro::Area{0, 0, w, h};
		*x = area.x;
		*y = area.y;
		*width = area.w;
		*height = area.h;
		if (fullWidth)
			*fullWidth = w;
		if (fullHeight)
			*fullHeight = h;
		return;
	}
'''),
    (ALVO, '\tsint32 fullscreenWidth, fullscreenHeight;\n\n\tLatteRenderTarget_getScreenImageArea(&imageX, &imageY, &imageWidth, &imageHeight, &fullscreenWidth, &fullscreenHeight, isPadView);\n',
     '''	sint32 fullscreenWidth, fullscreenHeight;

	LatteRenderTarget_getScreenImageArea(&imageX, &imageY, &imageWidth, &imageHeight, &fullscreenWidth, &fullscreenHeight, isPadView);
	AdvanceRetro::Screen place{};
	if (AdvanceRetro::IsActive())
	{
		AdvanceRetro::Drawn(isPadView);
		place = AdvanceRetro::Place(isPadView, effectiveWidth, effectiveHeight);
		if (!place.cells)
			return;
		imageX = place.image.x;
		imageY = place.image.y;
		imageWidth = place.image.w;
		imageHeight = place.image.h;
		isPadView = false; // as duas vão na mesma janela
	}
'''),
    (ALVO, '\tg_renderer->DrawBackbufferQuad(textureView, shader, filter==LatteTextureView::MagFilter::kLinear, imageX, imageY, imageWidth, imageHeight, isPadView, clearBackground);\n',
     '''	if (AdvanceRetro::IsActive())
	{
		for (int i = 0; i < place.cells; i++)
		{
			AdvanceRetro::SetClip(&place.cell[i]);
			g_renderer->DrawBackbufferQuad(textureView, shader, filter==LatteTextureView::MagFilter::kLinear, imageX, imageY, imageWidth, imageHeight, false, true);
		}
		AdvanceRetro::SetClip(nullptr);
		if (!place.main)
			return;
	}
	else
	g_renderer->DrawBackbufferQuad(textureView, shader, filter==LatteTextureView::MagFilter::kLinear, imageX, imageY, imageWidth, imageHeight, isPadView, clearBackground);
'''),
    (ALVO, '\tauto getVPADScreenActive = [](size_t n) -> std::pair<bool, bool> {\n',
     '''	if (AdvanceRetro::IsActive())
	{
		const LastScreen last{true, colorBufferPtr, colorBufferWidth, colorBufferHeight, colorBufferSliceIndex, colorBufferFormat, colorBufferPitch, colorBufferTilemode, colorBufferSwizzle};
		if (renderTarget & RENDER_TARGET_TV)
		{
			s_lastScreen[0] = last;
			LatteRenderTarget_copyToBackbuffer(texView, false);
		}
		if (renderTarget & RENDER_TARGET_DRC)
		{
			s_lastScreen[1] = last;
			LatteRenderTarget_copyToBackbuffer(texView, true);
		}
		return;
	}

	auto getVPADScreenActive = [](size_t n) -> std::pair<bool, bool> {
'''),
    (FIO, 'void LatteThread_Exit();\n\nvoid Latte_LoadInitialRegisters()', INC + '\nvoid LatteThread_Exit();\nvoid LatteRenderTarget_ForgetScreens();\n\nvoid Latte_LoadInitialRegisters()'),
    (FIO, '\tLatteTiming_Init();\n\tLatteTexture_init();\n', '\tLatteRenderTarget_ForgetScreens();\n\tLatteTiming_Init();\n\tLatteTexture_init();\n'),
    (FIO, 'void LatteThread_HandleOSScreen()\n{\n', '''void LatteThread_HandleOSScreen()
{
	if (AdvanceRetro::IsActive())
	{
		// as duas telas vão na mesma janela: quando uma muda, a outra é desenhada de novo junto
		auto& screens = LatteGPUState.osScreen.screen;
		const auto pending = [&](int i) { return screens[i].isEnabled && screens[i].flipExecuteCount != screens[i].flipRequestCount; };
		if (pending(0) != pending(1))
		{
			auto& other = screens[pending(0) ? 1 : 0];
			if (other.isEnabled && other.flipRequestCount != 0)
				other.flipExecuteCount.store(other.flipRequestCount - 1);
		}
	}
'''),
    # só um pedaço da janela, e só mostra quando há o que mostrar
    (VK, '#include "WindowSystem.h"\n', '#include "WindowSystem.h"\n' + INC),
    (VK, '\tSubmitCommandBuffer();\n\n\tif (swapTV && IsSwapchainInfoValid(true))\n', '\tSubmitCommandBuffer();\n\tif (AdvanceRetro::IsActive())\n\t{\n\t\tif (!AdvanceRetro::FrameReady())\n\t\t\treturn;\n\t\tswapTV = true;\n\t\tswapDRC = false;\n\t}\n\n\tif (swapTV && IsSwapchainInfoValid(true))\n'),
    (VK, '\tVkRect2D scissor{};\n\tscissor.extent = chainInfo.getExtent();\n\tvkCmdSetScissor(m_state.currentCommandBuffer, 0, 1, &scissor);\n\n\tauto descriptSet = backbufferBlit_createDescriptorSet(', '''	VkRect2D scissor{};
	scissor.extent = chainInfo.getExtent();
	if (const auto* clip = AdvanceRetro::Clip())
	{
		// a janela pode ter mudado de tamanho desde a conta: nada pode passar da borda
		const VkExtent2D full = scissor.extent;
		scissor.offset = {std::clamp<sint32>(clip->x, 0, full.width - 1), std::clamp<sint32>(clip->y, 0, full.height - 1)};
		scissor.extent = {std::min<uint32>(std::max(clip->w, 1), full.width - scissor.offset.x), std::min<uint32>(std::max(clip->h, 1), full.height - scissor.offset.y)};
	}
	vkCmdSetScissor(m_state.currentCommandBuffer, 0, 1, &scissor);

	auto descriptSet = backbufferBlit_createDescriptorSet('''),
    (VK, '\t\tVkClearRect clearExtent = {{{0,0},chainInfo.m_actualExtent}, 0, 1};\n\t\tvkCmdClearAttachments(m_state.currentCommandBuffer, 1, &clearAttachment, 1, &clearExtent);\n\t}\n\n\tvkCmdBindPipeline(m_state.currentCommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);\n\tm_state.currentPipeline = pipeline;\n\n\tauto outputUniforms',
     '\t\tVkClearRect clearExtent = {{{0,0},chainInfo.m_actualExtent}, 0, 1};\n\t\tif (AdvanceRetro::Clip())\n\t\t\tclearExtent.rect = scissor;\n\t\tvkCmdClearAttachments(m_state.currentCommandBuffer, 1, &clearAttachment, 1, &clearExtent);\n\t}\n\n\tvkCmdBindPipeline(m_state.currentCommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);\n\tm_state.currentPipeline = pipeline;\n\n\tauto outputUniforms'),
    # quanto falta para abrir
    (CACHE, 'void LatteShaderCache_ShowProgress(const std::function <bool(void)>& loadUpdateFunc, bool isPipelines);\n', INC + 'void LatteShaderCache_ShowProgress(const std::function <bool(void)>& loadUpdateFunc, bool isPipelines);\n'),
    (CACHE, '\t\tbool r = loadUpdateFunc();\n\t\tif (!r)\n\t\t\tbreak;\n', '\t\tbool r = loadUpdateFunc();\n\t\tif (!r)\n\t\t\tbreak;\n\t\tif (AdvanceRetro::IsActive())\n\t\t{\n\t\t\tif (isPipelines)\n\t\t\t\tAdvanceRetro::Preparing(g_shaderCacheLoaderState.loadedPipelines, g_shaderCacheLoaderState.pipelineFileCount);\n\t\t\telse\n\t\t\t\tAdvanceRetro::Preparing(g_shaderCacheLoaderState.loadedShaderFiles, g_shaderCacheLoaderState.shaderFileCount);\n\t\t\tcontinue; // a janela ainda não aparece\n\t\t}\n'),
    # sem a interface do Cemu, o wxWidgets não faz falta
    ('vcpkg.json', '    {\n      "name": "wxwidgets",\n      "default-features": false,\n      "features": [\n        "debug-support"\n      ]\n    },\n', ''),
    ('vcpkg.json', '      "version": "15.1.0"\n    },\n    {\n      "name": "wxwidgets",\n      "version": "3.3.3"\n    }\n', '      "version": "15.1.0"\n    }\n'),
]
COPIAS = {'src/AdvanceRetro.h': 'src/gui/interface/AdvanceRetro.h', 'src/AdvanceRetro.cpp': 'src/gui/advanceretro/AdvanceRetro.cpp',
          'src/CMakeLists.txt': 'src/gui/advanceretro/CMakeLists.txt', 'src/advanceretro.manifest': 'dist/windows/Cemu.manifest'}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    raiz = sys.argv[1]
    if not os.path.isfile(os.path.join(raiz, MAIN)):
        sys.exit(f'{raiz} não parece o código do Cemu')
    if not os.path.exists(os.path.join(raiz, 'src/gui/advanceretro/AdvanceRetro.cpp')):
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
            sys.exit('O Cemu mudou e os ganchos precisam de revisão:\n  ' + '\n  '.join(erros))
        for arq, (t, crlf) in textos.items():
            with open(os.path.join(raiz, arq), 'w', encoding='utf-8', newline='') as f:
                f.write(t.replace('\n', '\r\n') if crlf else t)
        print(f'aplicado: {len(GANCHOS)} ganchos em {len(textos)} arquivos')
    for origem, destino in COPIAS.items():
        with open(os.path.join(AQUI, origem), encoding='utf-8') as f:
            t = f.read()
        alvo = os.path.join(raiz, destino)
        os.makedirs(os.path.dirname(alvo), exist_ok=True)
        if not os.path.exists(alvo) or open(alvo, encoding='utf-8', newline='').read() != t: # sem mudança, não recompila
            with open(alvo, 'w', encoding='utf-8', newline='') as f:
                f.write(t)


main()
