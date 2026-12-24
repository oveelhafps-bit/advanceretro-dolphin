# AdvanceRetro Wii U

> Versão do [Cemu](https://github.com/cemu-project/Cemu) para uso dentro do AdvanceRetro. **Não é o Cemu oficial** e não tem ligação com a equipe dele: problemas daqui não devem ser levados a eles. Não inclui jogos, chaves nem arquivos da Nintendo.
>
> *This is an unofficial Cemu build with an "integrated mode" for the AdvanceRetro app. It is not affiliated with or supported by the Cemu team. No games, keys or Nintendo files included.*

É o motor do Cemu com o **modo integrado** do AdvanceRetro no lugar da interface dele: o jogo é desenhado dentro da janela do app, e o app controla o emulador. O canal é local (named pipe no Windows) e pede uma senha de uso único. Este programa só abre pelo AdvanceRetro.

A base é o commit do Cemu em `BASE` (depois da versão 2.6).

Este código fica na parte (*branch*) `wiiu` do repositório do GameCube e Wii próprio, sem relação com o Dolphin: a parte `principal` é a de lá.

## Arquivos

| Arquivo | O que é |
| --- | --- |
| `BASE` | Commit do Cemu usado como base |
| `src/AdvanceRetro.h`, `src/AdvanceRetro.cpp` | O modo integrado: canal, comandos, controles, as duas telas e a janela dentro do app (a lista dos comandos está no `.h`) |
| `src/advanceretro.manifest` | Diz ao Windows que o programa conhece as versões novas dele e as telas com escala |
| `aplicar.py` | Copia os arquivos e põe os ganchos no Cemu. Para com aviso se o Cemu mudou |
| `teste/programas/` | Programa livre de Wii U, feito aqui do zero, que mostra se imagem, som, controles, toque e save funcionam (`teste-wiiu/code/teste.rpx`) |
| `teste/janela.cjs` | O emulador compilado dentro de uma janela do Electron, no Windows e no Linux |
| `.github/workflows/compilar.yml` | Compila para Windows e roda o teste |

## O que o app controla com o jogo aberto

Pausar, continuar, reiniciar, sair, captura, posição e tamanho, as telas da TV e do GamePad (uma, a outra, as duas), toque com o mouse, velocidade, volume de cada tela, proporção, filtro da imagem, sincronia, que controle cada jogador segura, teclas e botões, e os botões de quem joga de longe. Nada disso é gravado na configuração do Cemu. O Cemu não tem estados salvos.

Os saves, as atualizações e os pacotes gráficos são os do Cemu comum, na mesma pasta. O cache de imagens fica separado (pasta `AdvanceRetro`).

## Compilar

```sh
git clone --recursive https://github.com/cemu-project/Cemu cemu && cd cemu && git checkout $(cat ../BASE) && git submodule update --init --recursive
python3 ../aplicar.py .
```

Depois, como o Cemu explica, com `cmake`, mais `-DENABLE_WXWIDGETS=OFF -DENABLE_OPENGL=OFF -DENABLE_SDL=OFF -DENABLE_HIDAPI=OFF -DENABLE_DISCORD_RPC=OFF`. No GitHub, a compilação roda sozinha a cada mudança e o resultado fica em "Artifacts".

## Licença

O Cemu é MPL-2.0 (`LICENSE`), e as nossas mudanças também. Quem receber o emulador tem direito ao código. Este código foi escrito com ajuda de IA, e nada daqui é enviado ao Cemu.
