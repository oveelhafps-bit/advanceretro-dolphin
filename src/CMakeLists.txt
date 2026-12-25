# AdvanceRetro: o programa do 3DS para dentro do app, sem a interface do Azahar
add_executable(advanceretro
    AdvanceRetro.cpp
    AdvanceRetro.h
    Presenter.cpp
)
set_target_properties(advanceretro PROPERTIES OUTPUT_NAME "Azahar-AdvanceRetro")
target_link_libraries(advanceretro PRIVATE citra_common citra_core video_core audio_core input_common network lodepng fmt)
target_link_libraries(advanceretro PRIVATE ${PLATFORM_LIBRARIES} SDL2::SDL2 Threads::Threads)
if (ENABLE_OPENGL)
    target_link_libraries(advanceretro PRIVATE glad)
endif()
if (WIN32)
    target_sources(advanceretro PRIVATE advanceretro.rc)
    target_link_libraries(advanceretro PRIVATE d3d11 dxgi)
    if (MSVC)
        # as mensagens do SDL e dos arquivos com acento pedem UTF-8; e o manifesto é o nosso
        target_compile_options(advanceretro PRIVATE /utf-8)
        target_link_options(advanceretro PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /MANIFEST:NO)
    endif()
else()
    target_link_libraries(advanceretro PRIVATE X11)
endif()
