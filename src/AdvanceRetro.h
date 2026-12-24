// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later

// AdvanceRetro: modo integrado do PSP. O jogo é desenhado dentro da janela do AdvanceRetro (janela filha) e o app controla o
// PPSSPP por um canal local (named pipe no Windows, socket Unix nos outros sistemas). É o mesmo canal do PS2, do PS3, do PS4 e
// do GameCube e Wii.
//
// Linha de comando:
//   --ar-ipc <endereço>      endereço do canal criado pelo app (obrigatório para o modo integrado)
//   --ar-parent <número>     janela do app onde o jogo é desenhado (opcional; sem ele o PPSSPP usa a própria janela)
//   --ar-controles <arquivo> teclas e botões escolhidos no app
//   --ar-video <nome>        d3d11 (o comum no Windows), vulkan ou opengl
// A senha de uso único vem na variável de ambiente AR_IPC_TOKEN (nunca na linha de comando).
//
// Protocolo (linhas UTF-8, no máximo 4 KB):
//   app → emulador: pause | resume | stop | show | hide | ping | reset | screenshot | bounds X Y W H | savestate N | loadstate N (1..10)
//                   | set scale 1..8 | set vsync 0|1 | set show_fps 0|1 | set speed 0..400 (0: sem limite) | set volume 0..100
//                   | set stretch 0|1 | set shader 0..4 (nenhum, cores da tela do PSP, FSR, suave, TV antiga)
//                   | set cursor 0|1 (seta do mouse) | pads (lê de novo o arquivo de controles) | peek ENDEREÇO TAMANHO
//                   | input JOGADOR BOTOES LX LY RX RY (quem joga de longe: 16 botões num número, alavancas 0..255 com o centro em
//                   128; sem resposta) | input JOGADOR off (saiu)
//   emulador → app: JSON por linha: hello, state (com o código do jogo), perf, progress (abrindo o jogo), escape,
//                   key (F1 a F12), saved e loaded (estado salvo pronto), mem, ack, error, bye
//
// Arquivo de controles: uma ligação por linha, com TAB entre as partes:
//   psp  Controle  fonte...
// Controles: Cross Circle Square Triangle L R Start Select Up Down Left Right Stick/Up Stick/Down Stick/Left Stick/Right.
// Fontes: key:<tecla, com o nome que o app usa: K, Return, Up...>, pad:<botão ou eixo do controle: S, LB, LX+, RT...>,
// longe:<botão (0 a 15) ou eixo de quem joga de longe>.

#pragma once

#include <cstddef>
#include <string>
#include <vector>

class ScreenManager;
struct KeyInput;
struct AxisInput;

namespace AdvanceRetro
{
// Tira da linha de comando o que é nosso e, na primeira vez, conecta ao app
void Start(std::vector<std::string>& args);
#ifdef _WIN32
std::vector<std::wstring> Start(const std::vector<std::wstring>& args);
#endif

// O app pediu o modo integrado (veio --ar-ipc)?
bool IsActive();

// O jogo deve ser desenhado dentro da janela do app (veio --ar-parent)?
bool IsEmbedded();

// O PPSSPP já leu a configuração dele: põe por cima o que o modo integrado precisa (nada disso é gravado)
void Configure();

// A janela do jogo foi criada: vira filha da janela do app. Windows: HWND. Linux: SDL_Window
void AttachWindow(void* window);

// A placa de vídeo não abriu, ou o jogo não abriu: avisa o app. BootFailed devolve true se o modo integrado cuidou disso
void GraphicsFailed(const std::string& message);
bool BootFailed(const std::string& message);

// O jogo terminou de abrir (ou de reiniciar), e o jogo mostrou um quadro
void Booted();
void Flipped();

// O jogo deve andar neste quadro? (não, em pausa)
bool ShouldRun();

// Uma vez por quadro, na thread do jogo: trata os comandos do app
void Tick(const ScreenManager* screens);

// O programa terminou e já guardou tudo: despede-se do app e sai na hora
void End(int code);

// Botão ou eixo de um controle. Devolvem true se o modo integrado cuidou (sempre, quando ele está ligado)
bool HandleKey(const KeyInput& key);
bool HandleAxis(const AxisInput* axes, size_t count);

// Mensagem da janela do jogo, na thread dela. Devolvem true se o modo integrado tratou
#ifdef _WIN32
bool HandleMessage(void* hwnd, unsigned message, unsigned long long wparam, long long lparam, long long* result);
#else
bool HandleSDLEvent(const void* event);
#endif
}  // namespace AdvanceRetro
