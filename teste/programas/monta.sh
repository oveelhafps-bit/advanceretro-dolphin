#!/bin/sh
# Monta o programa de teste. Precisa do gcc para PowerPC (no Ubuntu: apt install gcc-powerpc-linux-gnu)
set -e
cd "$(dirname "$0")"
powerpc-linux-gnu-gcc -O2 -ffreestanding -fno-pic -fno-pie -no-pie -fno-stack-protector -fno-builtin -fno-asynchronous-unwind-tables -mcpu=750 -msdata=none -G0 \
	-fno-tree-loop-distribute-patterns -nostdlib -static -Wall -Wl,-T,liga.ld,--emit-relocs,--build-id=none,--no-warn-rwx-segments -o teste.elf teste.c
python3 rpx.py teste.elf teste.rpx
# um jogo inteiro, como o console guarda: pasta com code, content e meta
T=teste-wiiu; mkdir -p $T/code $T/content $T/meta
mv teste.rpx $T/code/teste.rpx
echo "programa de teste do AdvanceRetro" > $T/content/leia.txt
cat > $T/code/app.xml <<X
<?xml version="1.0" encoding="utf-8"?>
<app type="complex" access="777"><version type="unsignedInt" length="4">16</version><os_version type="hexBinary" length="8">000500101000400A</os_version><title_id type="hexBinary" length="8">000500001AD7E570</title_id><title_version type="hexBinary" length="2">0000</title_version><sdk_version type="unsignedInt" length="4">21204</sdk_version><app_type type="hexBinary" length="4">80000000</app_type><group_id type="hexBinary" length="4">0000AD7E</group_id></app>
X
cat > $T/code/cos.xml <<X
<?xml version="1.0" encoding="utf-8"?>
<app type="complex" access="777"><version type="unsignedInt" length="4">16</version><cmdFlags type="unsignedInt" length="4">0</cmdFlags><argstr type="string" length="4096">teste.rpx</argstr><avail_size type="hexBinary" length="4">00000000</avail_size><codegen_size type="hexBinary" length="4">00000000</codegen_size><codegen_core type="hexBinary" length="4">00000000</codegen_core><max_size type="hexBinary" length="4">40000000</max_size><max_codesize type="hexBinary" length="4">00800000</max_codesize></app>
X
cat > $T/meta/meta.xml <<X
<?xml version="1.0" encoding="utf-8"?>
<menu type="complex" access="777"><version type="unsignedInt" length="4">33</version><product_code type="string" length="32">WUP-N-ARTE</product_code><title_id type="hexBinary" length="8">000500001AD7E570</title_id><title_version type="hexBinary" length="2">0000</title_version><region type="hexBinary" length="4">00000002</region><longname_en type="string" length="512">Teste do AdvanceRetro</longname_en><shortname_en type="string" length="256">Teste do AdvanceRetro</shortname_en><longname_pt type="string" length="512">Teste do AdvanceRetro</longname_pt><shortname_pt type="string" length="256">Teste do AdvanceRetro</shortname_pt><publisher_en type="string" length="256">AdvanceRetro</publisher_en></menu>
X
rm teste.elf
