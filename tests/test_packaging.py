"""Embedding spore in another project: vendored sources, and as a subproject."""

import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
CORE = ["buf.c", "http.c", "json.c", "server.c", "static.c"]
WS = ["sha1.c", "ws.c"]


def run(*cmd):
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    assert p.returncode == 0, p.stdout + p.stderr


@pytest.mark.skipif(not shutil.which("cc"), reason="no cc")
@pytest.mark.parametrize("defs", [[], ["-DSPORE_WITH_WS"]])
@pytest.mark.parametrize("ws", [False, True])
def test_sources_need_only_their_own_headers(tmp_path, ws, defs):
    if defs and not ws:
        pytest.skip("SPORE_WITH_WS needs spore_ws.h")
    headers = ["spore.h", "spore_json.h"] + (["spore_ws.h"] if ws else [])
    for h in headers:
        shutil.copy(ROOT / "include" / h, tmp_path)
    for f in CORE + (WS if ws else []) + ["internal.h", "port.h"]:
        shutil.copy(ROOT / "src" / f, tmp_path)
    for c in tmp_path.glob("*.c"):
        run("cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", "-I", tmp_path, c)


@pytest.mark.skipif(not shutil.which("cmake"), reason="no cmake")
@pytest.mark.parametrize("install", [None, "ON"])
def test_subproject_installs_only_on_request(tmp_path, install):
    (tmp_path / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.21)\n"
        "project(parent LANGUAGES C)\n"
        f'add_subdirectory("{ROOT}" spore)\n'
    )
    build, prefix = tmp_path / "build", tmp_path / "prefix"
    run("cmake", "-S", tmp_path, "-B", build, *([f"-DSPORE_INSTALL={install}"] if install else []))
    run("cmake", "--build", build)
    run("cmake", "--install", build, "--prefix", prefix)
    assert (prefix / "include" / "spore.h").exists() == bool(install)
    assert any(prefix.rglob("*spore*")) == bool(install)
