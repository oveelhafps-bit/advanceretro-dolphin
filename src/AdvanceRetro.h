// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do GameCube e do Wii. O jogo é desenhado dentro da janela do AdvanceRetro (janela filha) e o
// app controla o Dolphin por um canal local (named pipe no Windows, socket Unix nos outros sistemas). É o mesmo canal do PS2,
// do PS3 e do PS4.
//
// Linha de comando:
//   --ar-ipc <endereço>     endereço do canal criado pelo app (obrigatório para o modo integrado)
//   --ar-parent <número>    janela do app onde o jogo é desenhado (opcional; sem ele o Dolphin usa a própria janela)
//   --ar-controles <arquivo> teclas e botões escolhidos no app (opcional; sem ele valem os da configuração do Dolphin)
// A senha de uso único vem na variável de ambiente AR_IPC_TOKEN (nunca na linha de comando).
//
// Protocolo (linhas UTF-8, no máximo 4 KB):
//   app → emulador: pause | resume | stop | show | hide | ping | screenshot | bounds X Y W H | savestate N | loadstate N (1..10)
//                   | set efb_scale 1..8 | set vsync 0|1 | set show_fps 0|1 | set speed 0..400 (0: sem limite) | set volume 0..100
//                   | set aspect 0..2 (automático, 16:9, esticado) | set shader 0..3 (nenhum, TV, TV antiga, suave)
//                   | set cursor 0|1 (seta do mouse) | pads (lê de novo o arquivo de controles) | peek ENDEREÇO TAMANHO
//                   | input JOGADOR BOTOES LX LY RX RY (quem joga de longe: 16 botões num número, alavancas 0..255 com o centro em
//                   128; sem resposta) | input JOGADOR off (saiu)
//   emulador → app: JSON por linha: hello, state (com o código do jogo), perf, progress (abrindo o jogo), escape,
//                   key (F1 a F12), saved e loaded (estado salvo pronto), mem, ack, error, bye
//
// Arquivo de controles: uma ligação por linha, com TAB entre as partes:
//   gc|wii  JOGADOR  Grupo/Controle  fonte...    (os nomes de grupo e controle são os da configuração do Dolphin)
//   gc|wii  JOGADOR  Grupo/Ajuste    =valor
//   portas  gc|wii|ambos  JOGADORES              (o que está ligado no console e quantos jogadores, no mínimo)
// Fontes: key:<tecla, com o nome que o app usa: K, Return, Up...>, mouse:0..2, pad:<botão do controle>, longe:<botão de quem joga de
// longe>, ponto:X- X+ Y- Y+ (para onde o controle do Wii aponta). O mouse leva o ponto direto para o lugar dele; "Ponto/Up",
// "Ponto/Down", "Ponto/Left" e "Ponto/Right" dizem quais teclas e alavancas o empurram.

#pragma once

namespace AdvanceRetro
{
// Tira da linha de comando o que é nosso, antes de o Dolphin ler o resto, e conecta ao app
void Start(int& argc, char** argv);

// O app pediu o modo integrado (veio --ar-ipc)?
bool IsActive();

// O jogo deve ser desenhado dentro da janela do app (veio --ar-parent)?
bool IsEmbedded();

// A janela do jogo foi criada: vira filha da janela do app. Windows: HWND. X11: Display* e Window
void AttachWindow(void* display, void* window);

// O Dolphin já leu a configuração dele: põe por cima o que o modo integrado precisa (nada disso é gravado)
void Configure();

// Uma volta do laço principal: trata os comandos do app. Devolve false quando é para fechar o jogo
bool Tick();

// O jogo não abriu: avisa o app
void BootFailed();

// O programa terminou e já guardou tudo. No modo integrado despede-se do app e sai na hora: no Windows, a biblioteca de som
// (cubeb) às vezes cai durante a limpeza final do programa
void End(int code);

// Mensagem da janela do jogo, na thread principal. Devolvem true se o modo integrado tratou
#ifdef _WIN32
bool HandleMessage(void* hwnd, unsigned message, unsigned long long wparam, long long lparam, long long* result);
#else
bool HandleX11Event(void* event);
#endif
}  // namespace AdvanceRetro
