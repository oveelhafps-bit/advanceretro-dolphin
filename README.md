# AdvanceRetro Xbox

> Versão do [xemu](https://github.com/xemu-project/xemu) para uso dentro do AdvanceRetro. **Não é o xemu oficial** e não tem ligação com a equipe dele: problemas daqui não devem ser levados a eles. Não inclui jogos, BIOS nem arquivos da Microsoft.
>
> *This is an unofficial xemu build with an "integrated mode" for the AdvanceRetro app. It is not affiliated with or supported by the xemu team. No games, BIOS or Microsoft files included.*

É o xemu com o **modo integrado** do AdvanceRetro: o jogo é desenhado dentro da janela do app, e o app controla o emulador. O canal é local (named pipe no Windows) e pede uma senha de uso único. Sem o modo integrado, ele é o xemu de sempre.

A base é o commit do xemu em `BASE` (versão 0.8.141).

## Arquivos

| Arquivo | O que é |
| --- | --- |
| `BASE` | Commit do xemu usado como base |
| `src/advanceretro.h`, `src/advanceretro.cc`, `src/advanceretro-console.c` | O modo integrado: canal, comandos, controles, estados salvos e janela dentro do app |
| `src/advanceretro.manifest` | Diz ao Windows que o programa conhece as versões novas dele e as telas com escala |
| `aplicar.py` | Copia os arquivos e põe os ganchos no xemu. Para com aviso se o xemu mudou |
| `teste/programas/` | Programa livre de Xbox, feito aqui do zero, que ocupa o lugar da BIOS e mostra se imagem, controles e disco rígido funcionam |
| `teste/janela.cjs` | O emulador compilado dentro de uma janela do Electron, no Windows e no Linux |

O disco rígido vazio usado pelo app e pelo teste é o do [xemu-dashboard](https://github.com/xemu-project/xemu-dashboard) (licença MIT), sem nada da Microsoft.

## O que o app controla com o jogo aberto

Pausar, continuar, reiniciar, sair, estados salvos, captura, posição e tamanho, resolução, volume, 16:9, filtro, OpenGL ou Vulkan, seta do mouse, teclas e botões, vibração, e os botões de quem joga de longe. Nada disso é gravado na configuração do xemu.

## Licença

O xemu é GPL-2.0 (`LICENSE`), e as nossas mudanças também podem ser usadas nela. Quem receber o emulador tem direito ao código. Este código foi escrito com ajuda de IA, e nada daqui é enviado ao xemu.
