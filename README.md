# AdvanceRetro PSP

> Versão do [PPSSPP](https://github.com/hrydgard/ppsspp) para uso dentro do AdvanceRetro. **Não é o PPSSPP oficial** e não tem ligação com a equipe dele: problemas daqui não devem ser levados a eles. Não inclui jogos nem arquivos da Sony.
>
> *This is an unofficial PPSSPP build with an "integrated mode" for the AdvanceRetro app. It is not affiliated with or supported by the PPSSPP team. No games or Sony files included.*

É o PPSSPP com o **modo integrado** do AdvanceRetro: o jogo é desenhado dentro da janela do app, e o app controla o emulador. O canal é local (named pipe no Windows) e pede uma senha de uso único. Sem o modo integrado, ele é o PPSSPP de sempre.

A base é o commit do PPSSPP em `BASE` (versão 1.20.4).

Este código fica na parte (*branch*) `psp` do repositório do GameCube e Wii próprio, sem relação com o Dolphin: a parte `principal` é a de lá.

## Arquivos

| Arquivo | O que é |
| --- | --- |
| `BASE` | Commit do PPSSPP usado como base |
| `src/AdvanceRetro.h`, `src/AdvanceRetro.cpp` | O modo integrado: canal, comandos, controles e janela dentro do app (a lista dos comandos está no `.h`) |
| `aplicar.py` | Copia os arquivos e põe os ganchos no PPSSPP. Para com aviso se o PPSSPP mudou |
| `teste/programas/` | Programa livre de PSP, feito aqui, que mostra se imagem, som e controles funcionam (`teste-psp.iso` e `teste-psp.pbp`) |
| `teste/janela.cjs` | O emulador compilado dentro de uma janela do Electron, no Windows e no Linux |
| `.github/workflows/compilar.yml` | Compila para Windows e roda o teste |

## O que o app controla com o jogo aberto

Pausar, continuar, reiniciar, sair, estados salvos, captura, posição e tamanho, resolução, velocidade, volume, tela esticada, filtros, FPS na tela, seta do mouse, teclas e botões, e os botões de quem joga de longe. Nada disso é gravado na configuração do PPSSPP.

## Compilar

```sh
git clone https://github.com/hrydgard/ppsspp && cd ppsspp && git checkout $(cat ../BASE) && git submodule update --init --recursive
python3 ../aplicar.py .
```

Depois, como o PPSSPP explica: no Windows, `Windows/PPSSPP.sln` no Visual Studio 2022; no Linux, `cmake -B build && cmake --build build`. No GitHub, a compilação roda sozinha a cada mudança e o resultado fica em "Artifacts".

## Licença

O PPSSPP é GPL-2.0 ou posterior (`LICENSE`; as peças de outros autores estão no `LICENSE.TXT` dele), e as nossas mudanças também. Quem receber o emulador tem direito ao código. Este código foi escrito com ajuda de IA, e nada daqui é enviado ao PPSSPP.
