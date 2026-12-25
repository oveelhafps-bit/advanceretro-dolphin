#!/usr/bin/env python3
"""Monta o programa livre de teste do 3DS: teste-3ds.3ds e teste-3ds.cia (o instalador dele). Pede clang e lld. uso: python3 monta.py"""
import hashlib, pathlib, struct, subprocess, tempfile

AQUI = pathlib.Path(__file__).resolve().parent
CODIGO = 0x0004000000FADE00  # número inventado, na faixa dos programas de aplicativo
PAG = 0x1000


def compila(pasta):
    alvo = ["clang", "--target=armv6k-none-eabihf", "-mcpu=mpcore", "-mfpu=vfpv2", "-mfloat-abi=hard", "-marm", "-O2", "-ffreestanding", "-fno-builtin", "-nostdlib", "-fno-stack-protector", "-Wall"]
    subprocess.run(alvo + ["-c", str(AQUI / "teste.c"), "-o", str(pasta / "t.o")], check=True)
    subprocess.run(alvo + ["-c", str(AQUI / "comeco.S"), "-o", str(pasta / "c.o")], check=True)
    subprocess.run(["ld.lld", "-T", str(AQUI / "liga.ld"), "-o", str(pasta / "t.elf"), str(pasta / "c.o"), str(pasta / "t.o")], check=True)
    return (pasta / "t.elf").read_bytes()


def partes(elf):  # nome -> (endereço, tamanho, dados)
    onde, = struct.unpack_from("<I", elf, 32)
    tam, quantas, nomes = struct.unpack_from("<HHH", elf, 46)
    lista = [struct.unpack_from("<10I", elf, onde + i * tam) for i in range(quantas)]
    base = lista[nomes][4]
    saida = {}
    for nome, tipo, _, endereco, pos, tamanho, *_ in lista:
        texto = elf[base + nome:elf.index(b"\0", base + nome)].decode()
        saida[texto] = (endereco, tamanho, b"" if tipo == 8 else elf[pos:pos + tamanho])
    return saida


def cheio(dados, bloco):
    return dados + bytes(-len(dados) % bloco)


def icone():  # um controle amarelo sobre o azul do AdvanceRetro, do jeito que o 3DS guarda: blocos de 8x8 em zigue-zague
    def ponto(x, y, lado):
        u, v = x / lado, y / lado
        corpo = 0.12 < u < 0.88 and 0.34 < v < 0.70
        cruz = (0.22 < u < 0.42 and 0.48 < v < 0.56) or (0.28 < u < 0.36 and 0.42 < v < 0.62)
        bola = (u - 0.68) ** 2 + (v - 0.52) ** 2 < 0.007
        r, g, b = (20, 26, 46) if cruz or bola else (255, 200, 60) if corpo else (30, 60, 160)
        return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3

    saida = b""
    for lado in (24, 48):
        for by in range(0, lado, 8):
            for bx in range(0, lado, 8):
                for i in range(64):
                    x = (i & 1) | (i >> 1 & 2) | (i >> 2 & 4)
                    y = (i >> 1 & 1) | (i >> 2 & 2) | (i >> 3 & 4)
                    saida += struct.pack("<H", ponto(bx + x, by + y, lado))
    return saida


def smdh():
    texto = lambda t, letras: t.encode("utf-16le").ljust(letras * 2, b"\0")
    titulos = (texto("Teste do 3DS", 64) + texto("Programa de teste do AdvanceRetro", 128) + texto("AdvanceRetro", 64)) * 16
    ajustes = bytes(16) + struct.pack("<IIQIHHfI", 0x7FFFFFFF & 0x6, 0, 0, 1, 0, 0, 0.0, 0)
    return (b"SMDH" + bytes(4) + titulos + ajustes.ljust(0x38, b"\0")).ljust(0x2040, b"\0") + icone()


def ncch(p):
    texto, consts, dados, zerados = (p.get(n, (0, 0, b"")) for n in (".text", ".rodata", ".data", ".bss"))
    codigo = b"".join(cheio(x[2], PAG) for x in (texto, consts, dados))
    trecho = lambda x: struct.pack("<III", x[0], len(cheio(x[2], PAG)) // PAG, len(x[2]))
    ex = b"arteste\0" + bytes(8) + trecho(texto) + struct.pack("<I", 0x4000) + trecho(consts) + bytes(4) + trecho(dados) + struct.pack("<I", zerados[1])
    ex = ex.ljust(0x1C0, b"\0") + struct.pack("<QQ", 0, CODIGO) + bytes(0x30)
    limites = struct.pack("<QIBBBB", CODIGO, 2, 0, 0, 0, 0x30)
    limites = limites.ljust(0x170 - 1, b"\0") + b"\0"
    nucleo = [0xF0FFFFFF | i << 24 for i in range(6)] + [0xFE000200, 0xFC000226, 0xFF000100]
    for inicio, fim in ((0x1F000000, 0x1F600000), (0x1FF00000, 0x1FF80000)):  # memória da placa de vídeo e do som
        nucleo += [0xFF800000 | inicio >> 12, 0xFF800000 | fim >> 12]
    nucleo += [0xFFFFFFFF] * (28 - len(nucleo))
    acesso = limites + struct.pack("<28I", *nucleo) + bytes(16) + bytes(16)
    ex = (ex + acesso).ljust(0x400, b"\0") + (bytes(0x200) + acesso).ljust(0x400, b"\0")
    arquivos = [(b".code", codigo), (b"icon", smdh())]
    tabela, corpo = b"", b""
    for nome, d in arquivos:
        tabela += struct.pack("<8sII", nome, len(corpo), len(d))
        corpo += cheio(d, 0x200)
    exefs = tabela.ljust(0x200, b"\0") + corpo
    inicio = 0x200 + len(ex)
    total = inicio + len(exefs)
    cab = bytearray(0x200)
    struct.pack_into("<4sI", cab, 0x100, b"NCCH", total // 0x200)
    struct.pack_into("<QHH", cab, 0x108, CODIGO, 0x3030, 2)
    struct.pack_into("<Q", cab, 0x118, CODIGO)
    cab[0x150:0x15A] = b"CTR-P-ARTE"
    struct.pack_into("<I", cab, 0x180, 0x400)
    cab[0x18C], cab[0x18D], cab[0x18F] = 1, 3, 4 | 2  # console comum; programa; aberto, sem arquivos soltos
    struct.pack_into("<III", cab, 0x1A0, inicio // 0x200, len(exefs) // 0x200, 1)
    return bytes(cab) + ex + exefs


def cia(jogo):  # o instalador: cabeçalho, bilhete, ficha, o programa aberto (sem proteção) e o SMDH
    m64 = lambda d: cheio(d, 64)
    assina = struct.pack(">I", 0x10004) + bytes(0x100 + 0x3C)  # sem assinatura de ninguém
    bilhete = bytearray(0x164)
    bilhete[0x7C] = 1
    struct.pack_into(">QIQ", bilhete, 0x90, 1, 0, CODIGO)
    bilhete = assina + bytes(bilhete) + struct.pack(">II", 0x00010014, 0xAC).ljust(0xAC, b"\0")
    ficha = bytearray(0xC4)
    ficha[0x40] = 1
    struct.pack_into(">QQI", ficha, 0x44, 0, CODIGO, 0x40)
    struct.pack_into(">HHH", ficha, 0x9C, 0, 1, 0)
    pedaco = struct.pack(">IHHQ", 0, 0, 0, len(jogo)) + hashlib.sha256(jogo).digest()
    ficha = assina + bytes(ficha) + (struct.pack(">HH", 0, 1) + hashlib.sha256(pedaco).digest()).ljust(64 * 0x24, b"\0") + pedaco
    extra = bytes(0x400) + smdh()
    cab = struct.pack("<IHHIIIIQ", 0x2020, 0, 0, 0, len(bilhete), len(ficha), len(extra), len(jogo)) + b"\x80" + bytes(0x1FFF)
    return m64(cab) + m64(bilhete) + m64(ficha) + m64(jogo) + extra


def main():
    with tempfile.TemporaryDirectory() as t:
        jogo = ncch(partes(compila(pathlib.Path(t))))
    cab = bytearray(0x4000)  # o "cartucho": uma parte só
    struct.pack_into("<4sI", cab, 0x100, b"NCSD", (0x4000 + len(jogo)) // 0x200)
    struct.pack_into("<Q", cab, 0x108, CODIGO)
    struct.pack_into("<II", cab, 0x120, 0x4000 // 0x200, len(jogo) // 0x200)
    (AQUI / "teste-3ds.3ds").write_bytes(bytes(cab) + jogo)
    (AQUI / "teste-3ds.cia").write_bytes(cia(jogo))
    print("teste-3ds.3ds", 0x4000 + len(jogo), "bytes,", f"{CODIGO:016X}")


if __name__ == "__main__":
    main()
