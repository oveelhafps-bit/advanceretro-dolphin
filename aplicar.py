#!/usr/bin/env python3
"""Coloca o modo integrado do AdvanceRetro no código do Azahar (a versão está no arquivo BASE).

uso: python3 aplicar.py <pasta do código do Azahar>

Pode rodar de novo: o que já está no lugar fica como está. Escrito com ajuda de IA (AI-assisted).
"""
import pathlib
import shutil
import sys

AQUI = pathlib.Path(__file__).resolve().parent

# (arquivo, texto do Azahar, texto novo)
GANCHOS = [
    (
        "src/CMakeLists.txt",
        "if (ENABLE_QT)\n    add_subdirectory(citra_qt)\n",
        "if (NOT ENABLE_QT AND NOT ANDROID AND NOT ENABLE_LIBRETRO) # AdvanceRetro\n"
        "    add_subdirectory(advanceretro)\n"
        "endif()\n\n"
        "if (ENABLE_QT)\n    add_subdirectory(citra_qt)\n",
    ),
    # avisa antes de desmontar o console: a thread da imagem precisa parar de olhar para ele
    (
        "src/core/core.h",
        "    void RegisterOnInitCallback(const std::function<void(bool)>& init_callback) {\n",
        "    std::function<void()> before_shutdown; // AdvanceRetro\n\n"
        "    void RegisterOnInitCallback(const std::function<void(bool)>& init_callback) {\n",
    ),
    (
        "src/core/core.cpp",
        "void System::Shutdown(bool is_deserializing) {\n",
        "void System::Shutdown(bool is_deserializing) {\n"
        "    if (before_shutdown) { // AdvanceRetro\n        before_shutdown();\n    }\n",
    ),
]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    raiz = pathlib.Path(sys.argv[1]).resolve()
    if not (raiz / "src" / "citra_qt").is_dir():
        sys.exit("não parece a pasta do código do Azahar: " + str(raiz))
    destino = raiz / "src" / "advanceretro"
    destino.mkdir(exist_ok=True)
    for arquivo in sorted((AQUI / "src").iterdir()):
        novo = destino / arquivo.name
        if not novo.exists() or novo.read_bytes() != arquivo.read_bytes():
            shutil.copyfile(arquivo, novo)
    for nome, antes, depois in GANCHOS:
        caminho = raiz / nome
        texto = caminho.read_bytes().decode("utf-8")
        fim = "\r\n" if "\r\n" in texto else "\n"
        antes, depois = antes.replace("\n", fim), depois.replace("\n", fim)
        if depois in texto:
            continue
        if texto.count(antes) != 1:
            sys.exit(f"o Azahar mudou: não achei o lugar em {nome}")
        caminho.write_bytes(texto.replace(antes, depois).encode("utf-8"))
        print("mudou", nome)
    print("pronto")


if __name__ == "__main__":
    main()
