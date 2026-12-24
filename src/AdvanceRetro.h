// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do Dreamcast. O jogo é desenhado dentro da janela do AdvanceRetro (janela filha) e o app controla
// o Flycast por um canal local (named pipe no Windows, socket Unix nos outros sistemas). É o mesmo canal do PS2, do PS3, do PS4,
// do GameCube e Wii e do PSP.
//
// Linha de comando:
//   --ar-ipc <endereço>      endereço do canal criado pelo app (obrigatório para o modo integrado)
//   --ar-parent <número>     janela do app onde o jogo é desenhado (opcional; sem ele o Flycast usa a própria janela)
//   --ar-controles <arquivo> teclas e botões escolhidos no app
//   --ar-saves <pasta>       pasta dos memory cards (opcional). Os que já existiam no lugar comum do Flycast são lidos de lá
//   --ar-video <nome>        d3d11 (o comum no Windows), vulkan ou opengl
// A senha de uso único vem na variável de ambiente AR_IPC_TOKEN (nunca na linha de comando).
//
// Protocolo (linhas UTF-8, no máximo 4 KB):
//   app → emulador: pause | resume | stop | show | hide | ping | reset | screenshot | bounds X Y W H | savestate N | loadstate N (1..10)
//                   | set scale 1..8 (vezes a resolução do console) | set vsync 0|1 | set show_fps 0|1 | set speed 0..400 (0: sem
//                   limite) | set volume 0..100 | set aspect 0..2 (4:3, 16:9 de verdade, esticado) | set texture 1..4 (texturas
//                   refeitas maiores) | set exact 0|1 (transparências exatas: pede placa de vídeo boa)
//                   | set cursor 0|1 (seta do mouse) | pads (lê de novo o arquivo de controles) | peek ENDEREÇO TAMANHO
//                   | input JOGADOR BOTOES LX LY RX RY (quem joga de longe: 16 botões num número, alavancas 0..255 com o centro em
//                   128; sem resposta) | input JOGADOR off (saiu)
//   emulador → app: JSON por linha: hello, state (com o código do jogo), perf, progress (abrindo o jogo), escape,
//                   key (F1 a F12), saved e loaded (estado salvo pronto), mem, ack, error, bye
//
// Arquivo de controles: uma ligação por linha, com TAB entre as partes:
//   dc  JOGADOR  Controle  fonte...
//   portas  JOGADORES                    (quantos controles o jogo vê, no mínimo; um controle a mais no PC entra sozinho)
// Controles: A B X Y Start L R Up Down Left Right Stick/Up Stick/Down Stick/Left Stick/Right.
// Fontes: key:<tecla, com o nome que o app usa: K, Return, Up...>, pad:<botão ou eixo do controle: S, LB, LX+, RT...>,
// longe:<botão (0 a 15) ou eixo de quem joga de longe>.

#pragma once

#include <string>

struct SDL_Window;
union SDL_Event;

namespace AdvanceRetro
{
// Tira da linha de comando o que é nosso, antes de o Flycast ler o resto, e conecta ao app
void Start(int& argc, char** argv);

// O app pediu o modo integrado (veio --ar-ipc)?
bool IsActive();

// O jogo deve ser desenhado dentro da janela do app (veio --ar-parent)?
bool IsEmbedded();

// O Flycast já leu a configuração dele: põe por cima o que o modo integrado precisa (nada disso é gravado)
void Configure();

// A janela do jogo foi criada: vira filha da janela do app
void AttachWindow(SDL_Window* window);

// Evento da janela ou de um controle. Devolve true se o modo integrado cuidou
bool HandleEvent(const SDL_Event* event);

// O jogo terminou de abrir (ou de reiniciar). Devolve false se ele deve ficar em pausa
bool Booted();

// O jogo mostrou um quadro
void Flipped();

// Uma volta do laço principal: trata os comandos do app
void Tick();

// Fim de um quadro do console, na thread dele: segura a velocidade escolhida
void VBlank();

// O estado foi mesmo gravado ou aberto
void StateDone();

// o PC não tem saída de som: o jogo roda mudo, sem esperar por uma
bool NoSoundCard();

// O jogo parou por um erro (ou não abriu), ou a placa de vídeo não abriu. Devolvem true se o modo integrado cuidou
bool GameStopped(const std::string& message);
bool GraphicsFailed(const std::string& message);

// O programa terminou e já guardou tudo: despede-se do app e sai na hora
void End(int code);
}  // namespace AdvanceRetro
