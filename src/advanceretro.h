// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do Xbox. O app abre o emulador com --ar-ipc (o canal local) e --ar-parent (a janela dele), e o jogo é
// desenhado dentro do app: menu, estados salvos, controles e ajustes são de lá. Sem --ar-ipc, nada muda e é o xemu comum.

#ifndef ADVANCERETRO_H
#define ADVANCERETRO_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

char** ar_start(int* argc, char** argv); // primeira coisa do programa: tira da linha de comando o que é nosso
bool ar_active(void);
bool ar_use_dxgi(void); // Windows: mostrar a imagem pelo DXGI, como o xemu comum
const char* ar_data_dir(void); // a pasta do app, no lugar da do xemu
void ar_configure(void); // depois de a configuração ser lida
void ar_attach_window(SDL_Window* window);
void ar_input_init(void); // no lugar dos controles do xemu
bool ar_handle_event(const SDL_Event* event); // true: já foi atendido
void ar_tick(unsigned texture, bool flip); // uma vez por imagem, na thread principal e com a trava do console
void ar_vblank(void);
void ar_error(const char* message);
void ar_graphics_failed(const char* message);

// advanceretro-console.c
void ar_console_read(unsigned address, void* data, unsigned size); // memória do console, pelo endereço físico
void ar_console_off(void);
bool ar_console_new_eeprom(const char* path);
#define AR_STATES "estados" // o arquivo onde fica a memória do console de cada estado salvo
struct Error;
unsigned ar_console_states(const char* prefix); // um bit por espaço (1 a 10) com estado salvo
bool ar_console_save(const char* name, struct Error** error);
bool ar_console_load(const char* name, struct Error** error); // o console fica parado
void ar_console_eeprom(unsigned char* data, unsigned size); // onde o console guarda a memória de ajustes dele
void ar_console_set_eeprom(const unsigned char* data);

#ifdef __cplusplus
}
#endif

#endif
