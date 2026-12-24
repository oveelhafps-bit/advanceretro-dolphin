# Interface do AdvanceRetro no lugar da do Cemu: a janela do jogo, o canal com o app, os controles
find_package(SDL3 REQUIRED CONFIG REQUIRED COMPONENTS SDL3)

add_library(CemuArGui STATIC
	AdvanceRetro.cpp
	../interface/AdvanceRetro.h
)

set_property(TARGET CemuArGui PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

cemu_use_precompiled_header(CemuArGui)

target_include_directories(CemuArGui PUBLIC "../interface" "../../")

target_link_libraries(CemuArGui PRIVATE
	CemuCommon
	CemuComponents
	CemuCafe
	CemuConfig
	CemuInput
	CemuAudio
	CemuUtil
	CemuResource
	PNG::PNG
	pugixml::pugixml
	SDL3::SDL3
)

if(UNIX AND NOT APPLE)
	target_link_libraries(CemuArGui PRIVATE X11::X11)
endif()
