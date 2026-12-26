// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: BSD-3-Clause

// AdvanceRetro: modo integrado do Xbox 360. O jogo é desenhado dentro da janela do AdvanceRetro (janela filha) e o app controla o Xenia
// por um canal local (named pipe no Windows, socket Unix no Linux, que só serve para os testes). É o mesmo canal dos outros consoles.
// Escrito com ajuda de IA (AI-assisted). Não é uma versão oficial do Xenia: problemas daqui não devem ir para o projeto deles.
//
// Linha de comando (além das opções normais do Xenia):
//   --ar_ipc=<endereço>      endereço do canal criado pelo app (obrigatório)
//   --ar_parent=<número>     janela do app onde o jogo é desenhado (sem ele, abre numa janela própria)
//   --ar_controles=<arquivo> teclas e botões escolhidos no app
//   --ar_idioma=<sigla>      idioma do console: en ja de fr es it ko zh pt (opcional)
//   <caminho do jogo>
// A senha de uso único vem na variável de ambiente AR_IPC_TOKEN (nunca na linha de comando).
//
// Protocolo (linhas UTF-8, no máximo 4 KB):
//   app → emulador: pause | resume | stop | show | hide | ping | screenshot | bounds X Y W H | pads (lê de novo o arquivo de controles)
//                   | set volume 0..100 | set speed 25..400 | set aspect 0..1 (proporção certa, esticado) | set filter 0..2 (simples, nítido,
//                   FSR) | set aa 0..2 (sem, suave, mais suave) | set vibration 0|1 | set cursor 0|1 | peek ENDEREÇO TAMANHO
//                   | input JOGADOR BOTOES LX LY RX RY (quem joga de longe: 16 botões num número, alavancas 0..255 com o centro em 128;
//                   sem resposta) | input JOGADOR off (saiu)
//   emulador → app: JSON por linha: hello, state (com o código do jogo), perf, progress (abrindo o jogo), escape, key (F1 a F12), mem, ack,
//                   error, bye
//
// Arquivo de controles: uma ligação por linha, com TAB entre as partes:
//   x360  JOGADOR  Controle  fonte...
//   portas  JOGADORES                    (quantos controles o jogo vê, no mínimo; um controle a mais no PC entra sozinho)
// Controles: A B X Y LB RB LT RT Start Back Up Down Left Right L3 R3 Guide LStick/Up (Down, Left, Right) RStick/Up (...)
// Fontes: key:<tecla, com o nome que o app usa: K, Return, Up...>, pad:<botão ou eixo do controle: S, LB, LX+, RT...>,
// longe:<botão (0 a 15) ou eixo de quem joga de longe>.

#ifndef XENIA_APP_ADVANCERETRO_H_
#define XENIA_APP_ADVANCERETRO_H_

#include <cstddef>
#include <memory>
#include <string_view>

#include "xenia/hid/input_driver.h"
#include "xenia/ui/windowed_app_context.h"

namespace xe {
class Emulator;
namespace app {
class EmulatorWindow;
namespace advanceretro {

// Conecta ao app. false: não foi aberto por ele, ou ele não respondeu
bool Start();
bool IsActive();
void Attach(Emulator* emulator, EmulatorWindow* window, ui::WindowedAppContext& context);
std::unique_ptr<hid::InputDriver> CreateInputDriver(ui::Window* window, size_t z_order);
// Sem nenhum perfil no console, cria um: sem ele muitos jogos não salvam. true: já há um perfil
bool PrepareProfile();
void Preparing(bool on);
void TitleEnded();
void Fail(std::string_view message);
void Finish();

}  // namespace advanceretro
}  // namespace app
}  // namespace xe

#endif  // XENIA_APP_ADVANCERETRO_H_
