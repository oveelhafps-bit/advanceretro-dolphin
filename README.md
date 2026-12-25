# AdvanceRetro 3DS

> Versão do [Azahar](https://github.com/azahar-emu/azahar) para uso dentro do AdvanceRetro. **Não é o Azahar oficial** e não tem ligação com a equipe dele: problemas daqui não devem ser levados a eles. Não inclui jogos, chaves nem arquivos da Nintendo.
>
> *This is an unofficial Azahar build with an "integrated mode" for the AdvanceRetro app. It is not affiliated with or supported by the Azahar team. No games, keys or Nintendo files included.*

É o Azahar sem a interface dele e com o **modo integrado** do AdvanceRetro: o jogo é desenhado dentro da janela do app, e o app controla o emulador. O canal é local (named pipe no Windows) e pede uma senha de uso único. Este programa só abre pelo app.

A base é o commit do Azahar em `BASE` (versão 2127.1.1). Só abre cópias sem proteção: as chaves que o Azahar pode levar dentro ficam de fora desta versão (`ENABLE_BUILTIN_KEYBLOB=OFF`).

## Arquivos

| Arquivo | O que é |
| --- | --- |
| `BASE` | Commit do Azahar usado como base |
| `src/AdvanceRetro.h`, `src/AdvanceRetro.cpp` | O programa: canal, comandos, controles, estados salvos, teclado do console e janela dentro do app |
| `src/Presenter.cpp` | Leva a imagem do OpenGL para a janela; no Windows, pelo Direct3D |
| `src/advanceretro.manifest` | Diz ao Windows que o programa conhece as versões novas dele e as telas com escala |
| `aplicar.py` | Copia os arquivos e põe os ganchos no Azahar. Para com aviso se o Azahar mudou |
| `teste/programas/` | Programa livre de 3DS, feito aqui do zero, que mostra se imagem, som, controles, toque, cartão SD e teclado funcionam. `monta.py` faz o `.3ds` e o `.cia` dele |
| `teste/janela.cjs` | O emulador compilado dentro de uma janela do Electron, no Windows e no Linux |

## O que o app controla com o jogo aberto

Pausar, continuar, reiniciar, sair, estados salvos, captura, posição e tamanho, arrumação e troca das telas, resolução, filtro das texturas, 3D, velocidade, volume, seta do mouse, teclas e botões, toque, o texto que o jogo pede e os botões de quem joga de longe. O cartão SD e os saves são os do Azahar comum. A configuração dele não é lida nem gravada.

## Licença

O Azahar é GPL-2.0-or-later, com partes GPL-3.0; o conjunto sai na GPL-3.0-or-later (`LICENSE`), e as nossas mudanças também. A ideia do `Presenter.cpp` é a do xemu (GPL-2.0-or-later). Quem receber o emulador tem direito ao código. Este código foi escrito com ajuda de IA, e nada daqui é enviado ao Azahar.
