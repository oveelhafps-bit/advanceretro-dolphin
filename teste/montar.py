# Monta o "Teste do Xbox 360" (teste.c) como um programa .xex sem compressão, sem segredo e sem assinatura: só roda no emulador.
# Uso: python3 montar.py saida.xex     (precisa do clang, do ld.lld e do llvm-objcopy)
import os, struct, subprocess, sys, tempfile
A = os.path.dirname(os.path.abspath(__file__)); BASE = 0x82000000; P = 0x10000
PEDE = {'xboxkrnl.exe': {'VdSwap': 0x25B, 'VdInitializeEngines': 0x1C2, 'VdInitializeRingBuffer': 0x1C3, 'VdEnableRingBufferRPtrWriteBack': 0x1B6, 'MmAllocatePhysicalMemoryEx': 0xBA, 'KeDelayExecutionThread': 0x5A, 'DbgPrint': 3,
	'XAudioRegisterRenderDriverClient': 0x1F3, 'XAudioSubmitRenderDriverFrame': 0x1F5, 'VdSetGraphicsInterruptCallback': 0x1D5, 'MmGetPhysicalAddress': 0xBE}, 'xam.xex': {'XamInputGetState': 0x191, 'XamInputSetState': 0x192, 'XamLoaderLaunchTitle': 0x1A4}}
def b32(*v): return b''.join(struct.pack('>I', x & 0xFFFFFFFF) for x in v)
with tempfile.TemporaryDirectory() as T:
	s = '.section .comeco,"ax"\n.globl _start\n_start: lis 1,pilha_fim@ha\n addi 1,1,pilha_fim@l\n b principal\n'
	for lib, fs in PEDE.items():
		for f, o in fs.items(): s += f'.globl {f}\n.balign 16\n{f}: .long {0x01000000 | o}, {0x02000000 | o}, 0x7D6903A6, 0x4E800420\n'
	s += '.section .pede,"aw"\n'
	for lib, fs in PEDE.items():
		for f, o in fs.items(): s += f'.globl v_{f}\nv_{f}: .long {o}\n'
	s += '.section .bss\n.balign 16\n.space 65536\npilha_fim: .space 256\n'; open(T + '/a.s', 'w').write(s)
	open(T + '/l.ld', 'w').write('SECTIONS { . = 0x%x; .text : { *(.comeco) *(.text*) } . = ALIGN(0x%x); .data : { *(.pede) *(.rodata*) *(.data*) *(.sdata*) *(.got*) } .bss : { *(.sbss*) *(.bss*) *(COMMON) . = ALIGN(0x%x); } fim = .; /DISCARD/ : { *(.comment*) *(.eh_frame*) *(.gnu*) *(.PPC*) *(.note*) } }' % (BASE + 0x1000, P, P))
	C = 'clang --target=powerpc-unknown-elf -mcpu=pwr4 -mno-altivec -O2 -ffreestanding -fno-builtin -fno-pic -Wall -c'.split()
	subprocess.check_call(C + [A + '/teste.c', '-o', T + '/t.o']); subprocess.check_call(C + [T + '/a.s', '-o', T + '/a.o']); subprocess.check_call(['ld.lld', '-m', 'elf32ppc', '-T', T + '/l.ld', T + '/a.o', T + '/t.o', '-o', T + '/t.elf'])
	nm = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.check_output(['llvm-nm', T + '/t.elf'], text=True).splitlines() if len(l.split()) == 3}
	subprocess.check_call(['llvm-objcopy', '-O', 'binary', '--set-section-flags', '.bss=alloc,load,contents', T + '/t.elf', T + '/t.bin']); corpo = open(T + '/t.bin', 'rb').read()
tam = nm['fim'] - BASE; codigo = (min(v for k, v in nm.items() if k.startswith('v_')) - BASE) // P
# o cabeçalho de programa do Windows que o console espera no começo da imagem
pe = bytearray(0x1000); pe[0:4] = b'MZ\x90\0'; struct.pack_into('<I', pe, 0x3C, 0x80); pe[0x80:0x84] = b'PE\0\0'; struct.pack_into('<HHIIIHH', pe, 0x84, 0x1F2, 2, 0, 0, 0, 0xE0, 0x0102)
struct.pack_into('<HBBIIIIIIIIIHHHHHHIIIIHHIIIIII', pe, 0x98, 0x10B, 8, 0, codigo * P - 0x1000, tam - codigo * P, 0, 0x1000, 0x1000, codigo * P, BASE, P, 0x200, 4, 0, 0, 0, 4, 0, 0, tam, 0x1000, 0, 14, 0, 0x40000, 0x1000, 0x100000, 0x1000, 0, 16)
for i, (nome, de, ate, m) in enumerate([(b'.text', 0x1000, codigo * P, 0x60000020), (b'.data', codigo * P, tam, 0xC0000040)]): struct.pack_into('<8sIIIIIIHHI', pe, 0x178 + i * 40, nome, ate - de, de, ate - de, de, 0, 0, 0, 0, m)
imagem = (bytes(pe) + corpo).ljust(tam, b'\0'); assert len(imagem) == tam
textos = b''; nomes = list(PEDE)
for n in nomes: t = n.encode() + b'\0'; textos += t.ljust((len(t) + 3) & ~3, b'\0')
libs = b''
for i, n in enumerate(nomes):
	tab = b''.join(b32(nm['v_' + f], nm[f]) for f in PEDE[n]); libs += b32(0x28 + len(tab)) + bytes(20) + b32(0x12345678, 0x20000000 | 21256 << 8, 0x20000000 | 21256 << 8) + struct.pack('>HH', i, len(PEDE[n]) * 2) + tab
pede = b32(12 + len(textos) + len(libs), len(textos), len(nomes)) + textos + libs
fixos = [(0x10100, nm['_start']), (0x10201, BASE), (0x30000, 0), (0x20200, 0x40000)]; blocos = [(0x3FF, b32(8, 0, 0)[:4] + struct.pack('>HH', 0, 0)), (0x103FF, pede), (0x40006, b32(0, 0x01000000, 0x01000000, 0x41520001, 0x00000101, 0))]
# formato do arquivo: tamanho 8, sem segredo (0), sem compressão (0)
blocos[0] = (0x3FF, b32(8) + struct.pack('>HH', 0, 1 - 1))
n = len(fixos) + len(blocos); pos = 0x18 + n * 8; cab = b''; dados = b''
for k, v in fixos: cab += b32(k, v)
for k, d in blocos: cab += b32(k, pos + len(dados)); dados += d.ljust((len(d) + 3) & ~3, b'\0')
seg = (pos + len(dados) + 7) & ~7; paginas = [(1, codigo), (2, tam // P - codigo)]; inf = 0x184 + len(paginas) * 24 # 1 = código, 2 = dados
sec = b32(inf, tam) + bytes(0x100) + b32(0x174, 0, BASE) + bytes(20) + b32(len(nomes)) + bytes(20 + 16 + 16) + b32(0) + bytes(20) + b32(0xFFFFFFFF, 0xFFFFFFFF, len(paginas)) + b''.join(b32(q << 4 | t) + bytes(20) for t, q in paginas); assert len(sec) == inf
total = (seg + len(sec) + 0xFFF) & ~0xFFF; x = b'XEX2' + b32(1, total, 0, seg, n) + cab + dados; x = x.ljust(seg, b'\0') + sec; open(sys.argv[1], 'wb').write(x.ljust(total, b'\0') + imagem)
print('pronto:', sys.argv[1], total + tam, 'bytes; placar em %08x' % nm['placar'])
