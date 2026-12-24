#!/bin/sh
# Monta os programas de teste: precisa do PSPSDK livre (psp-config no PATH) e do genisoimage
set -e
cd "$(dirname "$0")"
make -s -B PSP_EBOOT_ICON=ICON0.PNG > /dev/null
psp-strip teste.elf -o teste_strip.elf
D=$(mktemp -d); mkdir -p "$D/PSP_GAME/SYSDIR"
cp PARAM.SFO ICON0.PNG "$D/PSP_GAME/"; cp teste_strip.elf "$D/PSP_GAME/SYSDIR/EBOOT.BIN"; cp teste_strip.elf "$D/PSP_GAME/SYSDIR/BOOT.BIN"
printf 'ARTE-00001|0000000000000001|0001|G' > "$D/UMD_DATA.BIN"
genisoimage -quiet -sysid 'PSP GAME' -V 'ARTE00001' -iso-level 4 -o teste-psp.iso "$D"
mv EBOOT.PBP teste-psp.pbp
printf '{ "estado": "%s" }\n' "$(psp-nm teste.elf | awk '$3=="estado"{print $1}')" > estado.json
rm -r "$D"; rm -f teste.o teste.elf teste_strip.elf PARAM.SFO
