# AdvanceRetro GameCube e Wii

> Versão do [Dolphin](https://github.com/dolphin-emu/dolphin) para uso dentro do AdvanceRetro. **Não é o Dolphin oficial** e não tem ligação com a equipe dele: problemas daqui não devem ser levados a eles. Não inclui jogos nem arquivos da Nintendo.
>
> *This is an unofficial Dolphin build with an "integrated mode" for the AdvanceRetro app. It is not affiliated with or supported by the Dolphin team. No games or Nintendo files included.*

É o Dolphin sem a janela própria (`DolphinNoGUI`) e com o **modo integrado** do AdvanceRetro: o jogo é desenhado dentro da janela do app, e o app controla o emulador. O canal é local (named pipe no Windows) e pede uma senha de uso único.

A base é o commit do Dolphin em `BASE` (versão 2609a).

## Arquivos

| Arquivo | O que é |
| --- | --- |
| `BASE` | Commit do Dolphin usado como base |
| `src/AdvanceRetro.h`, `src/AdvanceRetro.cpp` | O modo integrado: canal, comandos, controles e janela dentro do app (a lista dos comandos está no `.h`) |
| `filtros/` | Filtros de imagem de TV, feitos aqui |
| `aplicar.py` | Copia os arquivos e põe os ganchos no Dolphin. Para com aviso se o Dolphin mudou |
| `teste/programas/` | Programas livres, feitos aqui, que mostram se imagem e controles funcionam (GameCube e Wii) |
| `teste/janela.cjs` | O emulador compilado dentro de uma janela do Electron, no Windows e no Linux |
| `.github/workflows/compilar.yml` | Compila para Windows e roda o teste |

## O que o app controla com o jogo aberto

Pausar, continuar, sair, estados salvos, captura, posição e tamanho, resolução, velocidade, volume, formato da tela, filtros, FPS na tela, seta do mouse, teclas e botões (controle do GameCube, controle do Wii, Nunchuk e controle clássico) e os botões de quem joga de longe.

## Compilar

```sh
git clone https://github.com/dolphin-emu/dolphin && cd dolphin && git checkout $(cat ../BASE) && git submodule update --init --recursive
python3 ../aplicar.py .
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DENABLE_NOGUI=ON -DENABLE_QT=OFF -DENABLE_TESTS=OFF && cmake --build build
```

No GitHub, a compilação roda sozinha a cada mudança e o resultado fica em "Artifacts".

## Licença

O Dolphin é GPL-2.0 ou posterior (`LICENSE`; as peças de outros autores estão na pasta `LICENSES` do Dolphin), e as nossas mudanças também. Quem receber o emulador tem direito ao código. Este código foi escrito com ajuda de IA, e nada daqui é enviado ao Dolphin.
