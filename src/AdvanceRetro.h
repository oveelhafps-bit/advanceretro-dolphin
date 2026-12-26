// SPDX-FileCopyrightText: 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-3.0+

// AdvanceRetro: modo integrado. O jogo é desenhado dentro da janela do AdvanceRetro (janela filha) e o app controla o
// emulador por um canal local (named pipe no Windows, socket Unix nos outros sistemas).
//
// Linha de comando:
//   --ar-ipc <endereço>   endereço do canal criado pelo app (obrigatório para o modo integrado)
//   --ar-parent <número>  janela do app onde o jogo é desenhado (opcional; sem ele o PCSX2 usa a própria janela)
// A senha de uso único vem na variável de ambiente AR_IPC_TOKEN (nunca na linha de comando).
//
// Protocolo (linhas UTF-8, no máximo 4 KB):
//   app → emulador: pause | resume | stop | reset | show | hide | ping | screenshot | bounds X Y W H
//                   | set scale 1..8 | set vsync 0|1 | set show_fps 0|1 | set speed 0..400
//                   | set volume 0..100 | set aspect 0..2 (automático, 16:9 com as correções de tela larga, esticado) | set cursor 0|1 (seta do mouse)
//                   | set shader 0..7 (filtro de TV do PCSX2: 0 nenhum, 1 linhas, 5 TV antiga)
//                   | bind JOGADOR(1..2) BOTAO key|pad NOME (troca uma tecla ou um botão do controle; NOME "-" tira) | rebind
//                     (aplica as trocas, com o jogo aberto)
//                   | input JOGADOR(1..2) BOTOES LX LY RX RY (quem joga de longe: 16 botões num número, alavancas 0..255 com o
//                   centro em 128; sem resposta) | input JOGADOR off (saiu)
//                   | savestate 1..10 | loadstate 1..10 | peek ENDEREÇO(8 hex) TAMANHO(1..16)
//   emulador → app: JSON por linha: hello, state (com o código e o CRC do jogo), perf, mem, escape, key (F1 a F12),
//                   memcard (gravando antes de sair), ack, error, bye

#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

class QWindow;

namespace AdvanceRetro
{
	/// Lê um argumento da linha de comando. Devolve true se era nosso (e avança o iterador se tinha valor).
	bool ParseCommandLineArg(const QStringList& args, QStringList::const_iterator& it);

	/// O app pediu o modo integrado (veio --ar-ipc)?
	bool IsActive();

	/// O jogo deve ser desenhado dentro da janela do app (veio --ar-parent)?
	bool IsEmbedded();

	/// Conecta ao canal e manda o "hello". Chamar depois de criar a janela principal e a thread do emulador.
	/// Devolve false se o canal não abriu (o PCSX2 segue normal, na própria janela).
	bool Start();

	/// Manda o "bye" e fecha o canal.
	void Shutdown();

	/// A superfície do jogo foi criada: vira filha da janela do app e segue os comandos de posição.
	void AttachDisplay(QWindow* surface);

	/// A superfície do jogo vai ser destruída.
	void DetachDisplay(QWindow* surface);

	/// Erro que o PCSX2 mostraria numa janela própria. No modo integrado vai para o app, que avisa na tela dele
	/// (uma janela solta ficaria escondida atrás do app e travaria o fechamento). Devolve true se foi tratado.
	bool ReportError(const QString& title, const QString& message);

	/// O jogo não abriu e o motivo ainda vai chegar (o PCSX2 desliga primeiro e avisa depois). Nesse caso o PCSX2 não deve
	/// fechar na hora: o modo integrado manda o motivo ao app e fecha o programa logo em seguida.
	bool QuitsAfterError();

	/// Tecla na janela do jogo. Devolve true se o modo integrado tratou: Esc (menu do app) e F1 a F12 (sair, tela cheia,
	/// salvar estado...) vão para o app; as outras são do jogo. O clique duplo no jogo vale F11 e fechar a janela do jogo (Alt+F4) vale F10.
	bool HandleKey(int qt_key, bool pressed);
} // namespace AdvanceRetro
