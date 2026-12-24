#!/bin/sh
# Faz o disco de teste (pasta "teste-dreamcast"). Pede: gcc-sh4-linux-gnu, genisoimage e python3
set -e
cd "$(dirname "$0")"; O=$(mktemp -d)
sh4-linux-gnu-gcc -ml -m4-nofpu -O2 -ffreestanding -fno-pic -no-pie -fno-stack-protector -fno-builtin -fno-tree-loop-distribute-patterns -mno-inline-ic_invalidate -Wall -nostdlib -static -Wl,--build-id=none -T liga.ld comeco.S teste.c -lgcc -o "$O/teste.elf"
sh4-linux-gnu-objcopy -O binary "$O/teste.elf" "$O/1ST_READ.BIN"
E=$(sh4-linux-gnu-nm "$O/teste.elf" | awk '$3=="estado"{print $1}'); printf '{ "estado": "%s" }\n' "$E" > estado.json; cat estado.json
mkdir -p "$O/iso" teste-dreamcast; cp "$O/1ST_READ.BIN" "$O/iso/"; echo "Programa de teste do AdvanceRetro" > "$O/iso/LEIA.TXT"
python3 - "$O" <<'P'
import struct, sys
o = sys.argv[1]
# setor de partida (IP.BIN): só o cabeçalho com os nomes e um pulo para o programa
ip = bytearray(b'\0' * 32768)
def poe(p, t, n): ip[p:p + n] = t.encode().ljust(n)[:n]
poe(0, 'SEGA SEGAKATANA', 16); poe(16, 'SEGA ENTERPRISES', 16); poe(32, '0000 GD-ROM1/1', 16); poe(48, 'JUE', 8); poe(56, 'E000F10', 8)
poe(64, 'ARTE-00001', 10); poe(74, 'V1.000', 6); poe(80, '20261224', 16); poe(96, '1ST_READ.BIN', 16); poe(112, 'ADVANCERETRO', 16); poe(128, 'Teste do AdvanceRetro', 128)
# mov.l @(4,pc),r0 ; jmp @r0 ; nop ; nop ; .long 0x8c010000
ip[0x300:0x30c] = struct.pack('<HHHHI', 0xD001, 0x402B, 0x0009, 0x0009, 0x8C010000)
open(o + '/IP.BIN', 'wb').write(ip)
P
genisoimage -quiet -V TESTE -G "$O/IP.BIN" -C 0,45000 -l -o teste-dreamcast/track03.iso "$O/iso"
python3 - <<'P'
import os
d = 'teste-dreamcast/'
open(d + 'track01.iso', 'wb').write(b'\0' * 2048 * 300)
open(d + 'track02.raw', 'wb').write(b'\0' * 2352 * 300)
t = open(d + 'track03.iso', 'rb').read(); falta = max(0, 2048 * 300 - len(t)); open(d + 'track03.iso', 'ab').write(b'\0' * falta)
open(d + 'teste-dreamcast.gdi', 'w', newline='\n').write('3\n1 0 4 2048 track01.iso 0\n2 450 0 2352 track02.raw 0\n3 45000 4 2048 track03.iso 0\n')
P
rm -r "$O"; ls -l teste-dreamcast
