# PS2 do AdvanceRetro

O PS2 próprio do AdvanceRetro é o [PCSX2](https://github.com/PCSX2/pcsx2) (versão em `BASE`) com o **modo integrado**: o jogo é desenhado dentro da janela do app, que controla o emulador por um canal local (pausar, estados salvos, resolução, volume, velocidade, controles, jogar de longe).

Esta parte do repositório tem só as nossas mudanças, a receita de compilação para Windows e um teste. Não é o PCSX2 oficial e não tem ligação com a equipe dele. O código foi escrito com ajuda de IA (Claude): **não leve problemas desta versão para o PCSX2**.

| Arquivo | O que é |
| --- | --- |
| `src/AdvanceRetro.h`, `src/AdvanceRetro.cpp` | O modo integrado. O protocolo está no começo do `.h` |
| `aplicar.py` | `python aplicar.py <pasta do PCSX2>`: copia os dois arquivos e coloca os ganchos |
| `.github/workflows/compilar.yml` | Compila para Windows e testa num Windows de verdade |
| `teste/` | Um disco de teste nosso, feito com o PS2SDK, e a [OpenPS2BIOS](https://github.com/TamaribaEmu/OpenPS2BIOS), uma BIOS livre (MIT) |

Nada da Sony vai junto: nem BIOS, nem jogo.

## Licença

GPL-3.0 ou posterior, como o PCSX2 (`LICENSE`). Os módulos `.IRX` do disco de teste são do PS2SDK (`teste/disco/LICENCA-PS2SDK.txt`), e a OpenPS2BIOS é MIT (`teste/LICENCA-OpenPS2BIOS.txt`).
