# AdvanceRetro Dreamcast

> Versão do [Flycast](https://github.com/flyinghead/flycast) para uso dentro do AdvanceRetro. **Não é o Flycast oficial** e não tem ligação com a equipe dele: problemas daqui não devem ser levados a eles. Não inclui jogos nem arquivos da SEGA.
>
> *This is an unofficial Flycast build with an "integrated mode" for the AdvanceRetro app. It is not affiliated with or supported by the Flycast team. No games or SEGA files included.*

É o Flycast com o **modo integrado** do AdvanceRetro: o jogo é desenhado dentro da janela do app, e o app controla o emulador. O canal é local (named pipe no Windows) e pede uma senha de uso único. Sem o modo integrado, ele é o Flycast de sempre.

A base é o commit do Flycast em `BASE` (versão 2.7).

Este código fica na parte (*branch*) `dreamcast` do repositório do GameCube e Wii próprio, sem relação com o Dolphin: a parte `principal` é a de lá.

## Arquivos

| Arquivo | O que é |
| --- | --- |
| `BASE` | Commit do Flycast usado como base |
| `src/AdvanceRetro.h`, `src/AdvanceRetro.cpp` | O modo integrado: canal, comandos, controles e janela dentro do app (a lista dos comandos está no `.h`) |
| `src/advanceretro.manifest` | Diz ao Windows que o programa conhece as versões novas dele e as telas com escala |
| `aplicar.py` | Copia os arquivos e põe os ganchos no Flycast. Para com aviso se o Flycast mudou |
| `teste/programas/` | Programa livre de Dreamcast, feito aqui do zero, que mostra se imagem, som, controles e memory card funcionam (`teste-dreamcast/teste-dreamcast.gdi`) |
| `teste/janela.cjs` | O emulador compilado dentro de uma janela do Electron, no Windows e no Linux |
| `.github/workflows/compilar.yml` | Compila para Windows e roda o teste |

## O que o app controla com o jogo aberto

Pausar, continuar, reiniciar, sair, estados salvos, captura, posição e tamanho, resolução, velocidade, volume, 16:9, texturas, transparências, FPS na tela, seta do mouse, teclas e botões, e os botões de quem joga de longe. Nada disso é gravado na configuração do Flycast.

## Compilar

```sh
git clone https://github.com/flyinghead/flycast && cd flycast && git checkout $(cat ../BASE) && git submodule update --init --recursive
python3 ../aplicar.py .
```

Depois, como o Flycast explica, com `cmake`. No GitHub, a compilação roda sozinha a cada mudança e o resultado fica em "Artifacts".

## Licença

O Flycast é GPL-2.0 (`LICENSE`), e as nossas mudanças também podem ser usadas nela. Quem receber o emulador tem direito ao código. Este código foi escrito com ajuda de IA, e nada daqui é enviado ao Flycast.
