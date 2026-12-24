#!/usr/bin/env python3
"""Transforma o programa ligado pelo ld (com --emit-relocs) no formato de programa do Wii U (.rpx). Feito do zero.
Uso: python3 rpx.py entrada.elf saida.rpx"""
import struct
import sys
import zlib

elf = open(sys.argv[1], 'rb').read()
shoff, = struct.unpack_from('>I', elf, 0x20)
entrada, = struct.unpack_from('>I', elf, 0x18)
n, nomes = struct.unpack_from('>HH', elf, 0x30)
sec = [struct.unpack_from('>10I', elf, shoff + i * 40) for i in range(n)]
texto = lambda b, o: b[o:b.index(b'\0', o)].decode()
strs = elf[sec[nomes][4]:sec[nomes][4] + sec[nomes][5]]
por = {texto(strs, s[0]): s for s in sec}
corpo = lambda s: elf[s[4]:s[4] + s[5]]
codigo, dados = corpo(por['.text']), corpo(por['.data'])
assert por['.text'][3] == 0x02000000 and por['.data'][3] == 0x10000000 and por['.data'][1] == 1

# tabela de nomes e de símbolos: um para cada parte, e um para cada função importada
tabela, nome_em = bytearray(b'\0'), {}


def nome(t):
    if t not in nome_em:
        nome_em[t] = len(tabela)
        tabela.extend(t.encode() + b'\0')
    return nome_em[t]


simbolos = [(0, 0, 0, 0, 0, 0), (nome('$TEXT'), 0x02000000, 0, 3, 0, 1), (nome('$DATA'), 0x10000000, 0, 3, 0, 2)]
TXT, DAT, IMP = 1, 2, 3
importa = {}
symtab, strtab = corpo(por['.symtab']), corpo(por['.strtab'])


def alvo(indice, soma):
    st_nome, valor, _, _, _, _ = struct.unpack_from('>IIIBBH', symtab, indice * 16)
    if valor >= 0xC0000000:
        t = texto(strtab, st_nome)
        if t not in importa:
            importa[t] = len(simbolos)
            simbolos.append((nome(t), 0xC0000010 + 8 * (len(importa) - 1), 0, 0x12, 0, IMP))
        return importa[t], soma
    fim = (valor + soma) & 0xFFFFFFFF
    return (TXT, fim - 0x02000000) if fim < 0x10000000 else (DAT, fim - 0x10000000)


def relocacoes(s):
    out = b''
    for i in range(0, s[5] if s else 0, 12):
        onde, info, soma = struct.unpack_from('>IIi', elf, s[4] + i)
        tipo = info & 0xFF
        if tipo in (10, 11, 26):  # saltos dentro do próprio código: o ld já resolveu
            continue
        assert tipo in (1, 4, 5, 6), f'relocação {tipo} não prevista'
        qual, soma = alvo(info >> 8, soma)
        out += struct.pack('>III', onde, qual << 8 | tipo, soma & 0xFFFFFFFF)
    return out


rel_txt, rel_dat = relocacoes(por.get('.rela.text')), relocacoes(por.get('.rela.data'))
imp = struct.pack('>II', len(importa), 0) + b'coreinit.rpl\0'.ljust(24, b'\0') + bytes(8 * len(importa))
sims = b''.join(struct.pack('>IIIBBH', *s) for s in simbolos)
rotulos = {t: nome(t) for t in ('.text', '.data', '.fimport_coreinit', '.symtab', '.strtab', '.rela.text', '.rela.data')}
info = bytearray(0x60)
struct.pack_into('>14I', info, 0, 0xCAFE0402, (len(codigo) + 0xFFF) & ~0xFFF, 0x20, (len(dados) + 0xFFF) & ~0xFFF, 0x1000, (len(imp) + 0xFFF) & ~0xFFF, 4, 0, 0, 0x10008000, 0x10008000, 0x10000, 0, 2)
struct.pack_into('>I', info, 0x40, 0x5335)
struct.pack_into('>h', info, 0x58, -1)

# seção: nome, tipo, marcas, endereço, conteúdo, símbolos, alvo, alinhamento, tamanho de cada item
partes = [None, ('.text', 1, 6, 0x02000000, codigo, 0, 0, 32, 0), ('.data', 1, 3, 0x10000000, dados, 0, 0, 4096, 0), ('.fimport_coreinit', 0x80000002, 6, 0xC0000000, imp, 0, 0, 4, 0),
          ('.symtab', 2, 0, 0, sims, 5, 1, 4, 16), ('.strtab', 3, 0, 0, bytes(tabela), 0, 0, 1, 0), ('.rela.text', 4, 0, 0, rel_txt, 4, 1, 4, 12), ('.rela.data', 4, 0, 0, rel_dat, 4, 2, 4, 12)]
crcs = [0] + [zlib.crc32(p[4]) for p in partes[1:]] + [0, zlib.crc32(bytes(info))]
partes += [('', 0x80000003, 0, 0, struct.pack(f'>{len(crcs)}I', *crcs), 0, 0, 4, 4), ('', 0x80000004, 0, 0, bytes(info), 0, 0, 4, 0)]
lugar = 0x40 + 40 * len(partes)
cabecas, corpo_todo = [bytes(40)], b''
for p in partes[1:]:
    falta = -(lugar + len(corpo_todo)) % 64
    corpo_todo += bytes(falta)
    cabecas.append(struct.pack('>10I', rotulos.get(p[0], 0), p[1], p[2], p[3], (lugar + len(corpo_todo)) if p[4] else 0, len(p[4]), p[5], p[6], p[7], p[8]))
    corpo_todo += p[4]
cabeca = b'\x7fELF\x01\x02\x01\xca\xfe' + bytes(7) + struct.pack('>HHIIIIIHHHHHH', 0xFE01, 20, 1, entrada, 0, 0x40, 0, 52, 0, 0, 40, len(partes), 5)
open(sys.argv[2], 'wb').write(cabeca.ljust(0x40, b'\0') + b''.join(cabecas) + corpo_todo)
