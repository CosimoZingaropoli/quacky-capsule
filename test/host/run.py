#!/usr/bin/env python3
"""Compila ed esegue sul PC le prove della logica portabile (components/qk_core).

Uso:  python test/host/run.py [filtro]

Serve un compilatore C++17: g++ o clang++ se sono nel PATH, altrimenti Zig installato con
"pip install ziglang" (su Windows è il modo più semplice, non richiede altro).
"""
from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
CORE = ROOT / "components" / "qk_core"
CJSON = ROOT / "components" / "cjson"
BUILD = HERE / "_build"


def compilers() -> tuple[list[str], list[str]]:
    """Comandi per compilare C e C++."""
    for cc, cxx in (("gcc", "g++"), ("clang", "clang++")):
        if shutil.which(cc) and shutil.which(cxx):
            return [cc], [cxx]
    try:
        import ziglang  # noqa: F401
    except ImportError:
        sys.exit("Nessun compilatore trovato: installa g++ oppure esegui 'pip install ziglang'.")
    return [sys.executable, "-m", "ziglang", "cc"], [sys.executable, "-m", "ziglang", "c++"]


def run(cmd: list[str]) -> None:
    result = subprocess.run(cmd, cwd=BUILD)
    if result.returncode != 0:
        sys.exit(result.returncode)


def main() -> None:
    cc, cxx = compilers()
    BUILD.mkdir(exist_ok=True)
    includes = ["-I", str(CORE / "include"), "-I", str(CJSON), "-I", str(HERE)]

    cjson_obj = BUILD / "cJSON.o"
    cjson_src = CJSON / "cJSON.c"
    if not cjson_obj.exists() or cjson_obj.stat().st_mtime < cjson_src.stat().st_mtime:
        run(cc + ["-O1", "-c", str(cjson_src), "-o", str(cjson_obj)])

    sources = sorted(CORE.glob("src/*.cpp")) + sorted(HERE.glob("*.cpp"))
    exe = BUILD / ("prove.exe" if sys.platform == "win32" else "prove")
    vectors = (HERE.parent / "vettori").as_posix()
    run(cxx + ["-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter", *includes,
               f'-DQK_VETTORI_DIR="{vectors}"',
               *map(str, sources), str(cjson_obj), "-o", str(exe)])
    sys.exit(subprocess.run([str(exe), *sys.argv[1:]], cwd=BUILD).returncode)


if __name__ == "__main__":
    main()
