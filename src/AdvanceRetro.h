// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: MPL-2.0

// AdvanceRetro: modo integrado do Wii U. O jogo é desenhado dentro da janela do AdvanceRetro (janela filha) e o app controla o
// Cemu por um canal local (named pipe no Windows, socket Unix nos outros sistemas). É o mesmo canal do PS2, do PS3, do PS4, do
// GameCube e Wii, do PSP e do Dreamcast. Este programa não tem a interface comum do Cemu (menus, lista de jogos): só abre pelo app.
//
// Linha de comando:
//   --ar-ipc <endereço>      endereço do canal criado pelo app (obrigatório)
//   --ar-parent <número>     janela do app onde o jogo é desenhado (opcional; sem ele, abre numa janela própria)
//   --ar-controles <arquivo> teclas e botões escolhidos no app
//   --ar-idioma <sigla>      idioma do console: ja en fr de it es zh ko nl pt ru tw (opcional)
//   <caminho do jogo>        .wua, .wux, .wud, .rpx, .elf ou a pasta do jogo
// A senha de uso único vem na variável de ambiente AR_IPC_TOKEN (nunca na linha de comando).
//
// Protocolo (linhas UTF-8, no máximo 4 KB):
//   app → emulador: pause | resume | stop | show | hide | ping | reset | screenshot | bounds X Y W H
//                   | set screen 0..3 (TV, GamePad, TV com o GamePad no canto, as duas lado a lado) | set speed 0..400 (0: o mais
//                   rápido) | set volume 0..100 | set volume_pad 0..100 (som do GamePad) | set aspect 0..1 (proporção certa,
//                   esticado) | set filter 0..3 (linear, bicúbico, hermite, pontos) | set vsync 0|1 | set controls 0..3 (o que cada
//                   jogador segura: veja abaixo) | set cursor 0|1 | pads (lê de novo o arquivo de controles) | peek ENDEREÇO TAMANHO
//                   | input JOGADOR BOTOES LX LY RX RY (quem joga de longe: 16 botões num número, alavancas 0..255 com o centro em
//                   128; sem resposta) | input JOGADOR off (saiu) | touch X Y (toque na tela do GamePad, de 0 a 1000; sem
//                   resposta) | touch off
//   emulador → app: JSON por linha: hello, state (com o código do jogo), perf, progress (abrindo o jogo), screen (a pessoa trocou de
//                   tela pelo controle), touch (onde a tela do GamePad está na janela, de 0 a 10000; largura 0: fora de vista), escape, key (F1 a F12), mem, ack, error, bye
// O Wii U não tem estados salvos: o Cemu não sabe guardar o console no meio do jogo.
//
// Arquivo de controles: uma ligação por linha, com TAB entre as partes:
//   wiiu  JOGADOR  Controle  fonte...
//   portas  JOGADORES                    (quantos controles o jogo vê, no mínimo; um controle a mais no PC entra sozinho)
// Controles: A B X Y L R ZL ZR Plus Minus Up Down Left Right StickL StickR LStick/Up (Down, Left, Right) RStick/Up (...) Home Mic
// Screen (troca entre a tela da TV e a do GamePad).
// Fontes: key:<tecla, com o nome que o app usa: K, Return, Up...>, pad:<botão ou eixo do controle: S, LB, LX+, RT...>,
// longe:<botão (0 a 15) ou eixo de quem joga de longe>.
// "set controls": 0 o jogador 1 tem o GamePad e os outros o Pro Controller; 1 os outros têm o Wii Remote deitado; 2 os outros têm o Wii
// Remote com o Nunchuk; 3 todos têm o Pro Controller.

#pragma once

#include <string>
#include <vector>

namespace AdvanceRetro
{
// O programa inteiro: conecta ao app, abre a janela e o jogo, e só volta quando acaba. args: sem o nome do programa
int Main(const std::vector<std::string>& args);

bool IsActive();
bool IsPaused();

// Uma thread do console (com `core`) ou a que cuida dos alarmes dele: fica aqui enquanto o jogo está em pausa
void WaitWhilePaused();

// Velocidade escolhida, em porcentagem
unsigned Speed();

// Placa de vídeo, em pausa: devolve true se é para mostrar de novo a última imagem (a janela mudou de tamanho, ou a tela escolhida)
bool TakeRedraw();

struct Area
{
	int x, y, w, h;
};
struct Screen
{
	Area image; // onde a imagem vai, na janela
	Area cell[4]; // os pedaços da janela que são desta tela (a TV dá a volta no GamePad do canto)
	int cells; // 0: esta tela não aparece
	bool main; // é a tela principal: avisos e teclado do console vão nela
};
// Onde vai a tela da TV (ou a do GamePad), com a imagem deste tamanho
Screen Place(bool gamepad, int width, int height);

// O pedaço que está sendo desenhado agora (nullptr: a janela toda)
const Area* Clip();
void SetClip(const Area* area);

// O jogo mandou esta tela
void Drawn(bool gamepad);
// Fim do quadro: o GamePad devia aparecer e o jogo não mandou a tela dele desta vez?
bool GamepadMissing();
// Fim do quadro: há alguma coisa para mostrar?
bool FrameReady();

// Abrindo o jogo: quantos programas de imagem já foram preparados
void Preparing(int done, int total);
}  // namespace AdvanceRetro
