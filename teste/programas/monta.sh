#!/bin/sh
# Faz a BIOS de teste (teste-xbox.bin, 256 KB, e os últimos 512 bytes dela, teste-xbox-mcpx.bin) e um disco de jogo vazio com nome (teste-xbox.iso). Pede: gcc com -m32, objcopy e python3
set -e
cd "$(dirname "$0")"; O=$(mktemp -d)
gcc -m32 -march=pentium3 -mno-sse -mno-mmx -O2 -std=gnu11 -ffreestanding -fno-pic -no-pie -fno-stack-protector -fno-builtin -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables -fcf-protection=none -Wall -nostdlib -static -Wl,--build-id=none -Wl,-T,liga.ld -Wl,--no-warn-rwx-segments comeco.S teste.c -o "$O/teste.elf"
objcopy -O binary -j .text "$O/teste.elf" "$O/texto"; objcopy -O binary -j .fim "$O/teste.elf" "$O/fim"
printf '{ "estado": "00080000" }\n' > estado.json
python3 - "$O" <<'P'
import struct, sys
o = sys.argv[1]; t, f = open(o + '/texto', 'rb').read(), open(o + '/fim', 'rb').read(); assert len(t) <= 0x3FE00 and len(f) == 512, (len(t), len(f))
open('teste-xbox.bin', 'wb').write(t.ljust(0x3FE00, b'\xFF') + f); open('teste-xbox-mcpx.bin', 'wb').write(f); print(len(t), 'bytes de programa')
# disco de Xbox: a lista de arquivos (XDVDFS) com um default.xbe que só tem a ficha do jogo (nome e código), sem programa nenhum
xbe = bytearray(4096); xbe[0:4] = b'XBEH'; base = 0x10000
struct.pack_into('<IIII', xbe, 0x104, base, 0x1000, 0x1000, 0x178); struct.pack_into('<I', xbe, 0x118, base + 0x200)
struct.pack_into('<III', xbe, 0x200, 0x1D0, 0, 0x41520001); nome = 'Teste do AdvanceRetro'.encode('utf-16-le'); xbe[0x20C:0x20C + len(nome)] = nome
struct.pack_into('<III', xbe, 0x200 + 0x9C, 0x3, 0x7, 0) # mídia, região (todas) e classificação
SET = 2048; img = bytearray(SET * 64); vol = SET * 32
img[vol:vol + 20] = b'MICROSOFT*XBOX*MEDIA'; struct.pack_into('<II', img, vol + 20, 33, SET); img[vol + SET - 20:vol + SET] = b'MICROSOFT*XBOX*MEDIA'
img[SET * 33:SET * 34] = b'\xFF' * SET; struct.pack_into('<HHIIBB', img, SET * 33, 0, 0, 34, len(xbe), 0x20, 11); img[SET * 33 + 14:SET * 33 + 25] = b'default.xbe'
img[SET * 34:SET * 34 + len(xbe)] = xbe; open('teste-xbox.iso', 'wb').write(img)
P
rm -r "$O"; ls -l teste-xbox.*
