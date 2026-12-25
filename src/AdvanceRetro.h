// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-3.0-or-later

// AdvanceRetro: modo integrado do 3DS. O jogo é desenhado dentro da janela do AdvanceRetro (janela filha) e o app controla o emulador
// por um canal local (named pipe no Windows, socket Unix nos outros sistemas). É o mesmo canal dos outros consoles. Este programa não tem
// a interface comum do Azahar (menus, lista de jogos): só abre pelo app. Escrito com ajuda de IA (AI-assisted).
//
// Linha de comando:
//   --ar-ipc <endereço>      endereço do canal criado pelo app (obrigatório)
//   --ar-parent <número>     janela do app onde o jogo é desenhado (opcional; sem ele, abre numa janela própria)
//   --ar-controles <arquivo> teclas e botões escolhidos no app
//   --ar-dados <pasta>       a pasta do Azahar comum: saves, cartão SD, atualizações, texturas e trapaças são os mesmos
//   --ar-sdmc / --ar-nand <pasta> se a pessoa escolheu outro lugar no Azahar (opcional)
//   --ar-estados <pasta>     estados salvos deste jogo ("0000000000000000.03.cst" e a miniatura "3.png")
//   --ar-capturas <pasta>    onde vão as capturas de tela
//   --ar-desenho 0|1         OpenGL ou Vulkan (vale para a abertura inteira)
//   --ar-idioma <0 a 11>     idioma do console, só na primeira vez (1 inglês, 9 português)
//   <caminho do jogo>
// A senha de uso único vem na variável de ambiente AR_IPC_TOKEN (nunca na linha de comando).
//
// Protocolo (linhas UTF-8, no máximo 4 KB):
//   app → emulador: pause | resume | stop | show | hide | ping | reset | screenshot | bounds X Y W H
//                   | set screen 0..4 (uma em cima da outra; a grande com a pequena no canto; lado a lado; as três: grande e as duas
//                   pequenas; uma só) | set swap 0|1 (troca as telas de lugar) | set scale 1..10 | set filter 0..5 (texturas: nenhum,
//                   Anime4K, bicúbico, ScaleForce, xBRZ, MMPX) | set smooth 0|1 | set stereo 0..2 (3D: não, óculos vermelho e azul,
//                   lado a lado) | set depth 0..100 | set speed 0..400 (0: o mais rápido) | set volume 0..100 | set vsync 0|1
//                   | set cursor 0|1 | savestate 1..10 | loadstate 1..10 | pads (lê de novo o arquivo de controles)
//                   | peek ENDEREÇO TAMANHO | input 1 BOTOES LX LY RX RY (quem joga de longe) | input 1 off
//                   | touch X Y (0..1000, na tela de baixo) | touch off | text BOTAO HEX (resposta do teclado; HEX: o texto em UTF-8)
//   emulador → app: JSON por linha: hello, state (com o código do jogo), perf, progress (preparando), screen (a pessoa trocou as telas),
//                   touch (onde a tela de toque está na janela, de 0 a 10000), keyboard (o jogo pede um texto), saved, loaded, escape, key (F1 a F12), mem, ack, error, bye
//
// Arquivo de controles: uma ligação por linha, com TAB entre as partes:
//   n3ds  1  Controle  fonte...
// Controles: A B X Y L R ZL ZR Start Select Up Down Left Right Circle/Up (Down, Left, Right) CStick/Up (...) Screen (troca as telas).
// Fontes: key:<tecla, com o nome que o app usa>, pad:<botão ou eixo do controle>, longe:<botão (0 a 15) ou eixo de quem joga de longe>.

#pragma once

#include <memory>
#include <string>
#include <vector>

struct SDL_Window;

namespace AdvanceRetro {

// O programa inteiro: conecta ao app, abre a janela e o jogo, e só volta quando acaba. args: sem o nome do programa
int Main(const std::vector<std::string>& args);

// Mostra a imagem do OpenGL na janela. No Windows, pelo Direct3D (dentro de outra janela, a troca de imagem do OpenGL da NVIDIA fica
// preta). As três funções rodam sempre na mesma thread, com o contexto da janela ligado
class Presenter {
public:
    virtual ~Presenter() = default;
    // liga o quadro onde o emulador vai desenhar
    virtual void Begin(int width, int height) = 0;
    virtual void End(bool vsync) = 0;
};
std::unique_ptr<Presenter> CreatePresenter(SDL_Window* window);

} // namespace AdvanceRetro
