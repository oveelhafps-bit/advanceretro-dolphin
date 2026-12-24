`teste.c` é montado com o devkitPPC e a libogc (devkitPro), uma vez para o GameCube e outra para o Wii, com
`LIBS := -lasnd -logc -lm` (e `-lwiiuse -lbte` no Wii). `estado.json` guarda o endereço da variável `estado` em cada um
(`powerpc-eabi-nm`), que o teste lê pelo comando `peek`.
