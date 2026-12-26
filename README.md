# AdvanceRetro Xbox 360

> Versão do [Xenia Canary](https://github.com/xenia-canary/xenia-canary) para uso dentro do AdvanceRetro. **Não é o Xenia oficial** e não tem ligação com a equipe dele: problemas daqui não devem ser levados a eles. Não inclui jogos, chaves nem arquivos da Microsoft.
>
> *This is an unofficial Xenia Canary build with an "integrated mode" for the AdvanceRetro app. It is not affiliated with, endorsed or supported by the Xenia team. No games, keys or Microsoft files included.*

É o Xenia Canary com o **modo integrado** do AdvanceRetro: o jogo é desenhado dentro da janela do app, e o app controla o emulador. O canal é local (named pipe no Windows) e pede uma senha de uso único. Este programa só abre pelo app. A base é o commit em `BASE`.

## Arquivos

| Arquivo | O que é |
| --- | --- |
| `BASE` | Commit do Xenia Canary usado como base |
| `src/advanceretro.h`, `src/advanceretro.cc` | O modo integrado: canal, comandos, controles (teclado, controle e quem joga de longe), pausa, captura |
| `mudancas.patch` | Os ganchos no Xenia: janela dentro de outra, tecla que vai para o app, volume, pausa sem travar, relógio parado na pausa, avisos |
| `teste/teste.c`, `teste/montar.py` | Programa livre de Xbox 360, feito aqui do zero, que mostra se imagem, som e controles funcionam. Sem segredo e sem assinatura: não roda num console |
| `teste/janela.cjs` | O emulador compilado dentro de uma janela do Electron, no Windows e no Linux |

Para compilar: baixe o Xenia Canary no commit de `BASE`, com os submódulos; rode `git apply mudancas.patch`; copie `src/*` para `src/xenia/app/`; e siga as instruções dele.

## O que o app controla com o jogo aberto

Pausar, continuar, sair, captura, posição e tamanho, proporção, nitidez, suavização, velocidade, volume, vibração, seta do mouse, teclas e botões, e os botões de quem joga de longe. Saves, perfis e configuração são os do Xenia comum, na pasta dele.

## Licença

BSD de 3 cláusulas, como o Xenia (`LICENSE` e `LICENSE-Xenia`). Este código foi escrito com ajuda de IA (AI-assisted), e nada daqui é enviado ao Xenia.
