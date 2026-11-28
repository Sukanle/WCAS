#!/usr/bin/env python3
"""Build the Windows/Proton demo executables from Linux with Zig.

Usage:
    ./build-windows.py

Outputs under the selected --build-dir (default: demos/game/build/windows/):
    wcas-demo-gl.exe
    wcas-demo-vk.exe
    wcas-demo-d3d11.exe
    wcas-demo-d3d12.exe
    SDL3.dll

Environment:
    SDL_VERSION   SDL3 release to download (default: 3.4.20)
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SDL_VERSION = os.environ.get("SDL_VERSION", "3.4.20")
SDL_URL = (
    f"https://github.com/libsdl-org/SDL/releases/download/"
    f"release-{SDL_VERSION}/SDL3-devel-{SDL_VERSION}-mingw.tar.gz"
)


def run(command: list[str], *, env: dict[str, str]) -> None:
    print("+", " ".join(command), flush=True)
    subprocess.run(command, check=True, cwd=ROOT, env=env)


def download(url: str, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    for attempt in range(1, 4):
        try:
            with urllib.request.urlopen(url, timeout=120) as response, destination.open("wb") as output:
                shutil.copyfileobj(response, output)
            return
        except Exception:
            if attempt == 3:
                raise
            print(f"download failed, retrying ({attempt}/3)...", file=sys.stderr)
            time.sleep(1)


def extract_sdl(archive: Path, sdl_dir: Path) -> None:
    if sdl_dir.is_dir():
        shutil.rmtree(sdl_dir)
    sdl_dir.mkdir(parents=True)
    with tarfile.open(archive, "r:gz") as tar:
        members = []
        for member in tar.getmembers():
            parts = Path(member.name).parts
            if len(parts) <= 1:
                continue
            member.name = str(Path(*parts[1:]))
            members.append(member)
        try:
            tar.extractall(sdl_dir, members=members, filter="data")
        except TypeError:
            tar.extractall(sdl_dir, members=members)


def copy_tree(source: Path, destination: Path) -> None:
    if not source.is_dir():
        return
    if destination.exists():
        shutil.rmtree(destination)
    shutil.copytree(source, destination)


def copy_file(source: Path, destination: Path) -> None:
    if source.is_file():
        shutil.copy2(source, destination)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=ROOT / "build" / "windows",
        help="output/cache directory (default: demos/game/build/windows)",
    )
    args = parser.parse_args()
    build_dir = args.build_dir
    if not build_dir.is_absolute():
        build_dir = (ROOT / build_dir).resolve()
    sdl_archive = build_dir / f"SDL3-devel-{SDL_VERSION}-mingw.tar.gz"
    sdl_dir = build_dir / "sdl3-mingw"

    # Do not inherit host C/C++ include paths (e.g. Zig Windows libc).
    env = os.environ.copy()
    for name in ("CPLUS_INCLUDE_PATH", "C_INCLUDE_PATH", "CPATH"):
        env.pop(name, None)

    build_dir.mkdir(parents=True, exist_ok=True)
    (build_dir / "include").mkdir(parents=True, exist_ok=True)

    glslc = shutil.which("glslc")
    if glslc is None:
        print("error: glslc (shaderc) is required to build the Vulkan demo", file=sys.stderr)
        return 1

    sdl_prefix = sdl_dir / "x86_64-w64-mingw32"
    if not sdl_prefix.is_dir():
        if not sdl_archive.is_file():
            print(f"Downloading SDL3 {SDL_VERSION} mingw package...")
            download(SDL_URL, sdl_archive)
        print(f"Extracting {sdl_archive.name}...")
        extract_sdl(sdl_archive, sdl_dir)

    sdl_inc = sdl_prefix / "include"
    sdl_lib = sdl_prefix / "lib"
    sdl_bin = sdl_prefix / "bin"

    # Copy platform-neutral headers into the build tree. Adding /usr/include
    # directly would shadow mingw libc/libc++ headers for Zig.
    copy_tree(Path("/usr/include/vulkan"), build_dir / "include" / "vulkan")
    copy_file(Path("/usr/include/volk.h"), build_dir / "include" / "volk.h")
    copy_file(Path("/usr/include/volk.c"), build_dir / "include" / "volk.c")
    copy_tree(Path("/usr/include/vk_video"), build_dir / "include" / "vk_video")
    copy_tree(Path("/usr/include/glm"), build_dir / "include" / "glm")

    shader_dir = build_dir / "generated"
    shader_dir.mkdir(parents=True, exist_ok=True)
    run(
        [
            sys.executable,
            str(ROOT / "tools" / "embed_spirv.py"),
            "--glslc",
            glslc,
            "--vert",
            str(ROOT / "shaders" / "scene.vert"),
            "--frag",
            str(ROOT / "shaders" / "scene.frag"),
            "--out",
            str(shader_dir / "vk_shaders.h"),
        ],
        env=env,
    )

    common = [str(ROOT / "app.cpp"), str(ROOT / "platform_sdl.cpp")]
    includes = [f"-I{shader_dir}", f"-I{ROOT}", f"-I{build_dir / 'include'}", f"-I{sdl_inc}"]
    flags = [
        "-target",
        "x86_64-windows-gnu",
        "-std=c++20",
        "-O2",
        "-DNDEBUG",
        "-DNOMINMAX",
        "-DWIN32_LEAN_AND_MEAN",
    ]
    link = [f"-L{sdl_lib}", str(sdl_lib / "libSDL3.dll.a")]

    print("Building Windows demos...")
    glad_include = ROOT / "third_party" / "glad" / "include"
    glad_object = build_dir / "glad.o"
    run(
        [
            "zig",
            "cc",
            "-target",
            "x86_64-windows-gnu",
            "-O2",
            f"-I{glad_include}",
            "-c",
            str(ROOT / "third_party" / "glad" / "src" / "glad.c"),
            "-o",
            str(glad_object),
        ],
        env=env,
    )

    run(
        [
            "zig",
            "c++",
            *flags,
            *includes,
            f"-I{glad_include}",
            *common,
            str(ROOT / "render" / "GL.cpp"),
            str(glad_object),
            *link,
            "-lopengl32",
            "-lgdi32",
            "-luser32",
            "-o",
            str(build_dir / "wcas-demo-gl.exe"),
        ],
        env=env,
    )

    run(
        [
            "zig",
            "c++",
            *flags,
            *includes,
            *common,
            str(ROOT / "render" / "VK.cpp"),
            *link,
            "-lgdi32",
            "-luser32",
            "-o",
            str(build_dir / "wcas-demo-vk.exe"),
        ],
        env=env,
    )

    run(
        [
            "zig",
            "c++",
            *flags,
            *includes,
            *common,
            str(ROOT / "render" / "D3D11.cpp"),
            *link,
            "-ld3d11",
            "-ldxgi",
            "-ld3dcompiler_47",
            "-lgdi32",
            "-luser32",
            "-lole32",
            "-o",
            str(build_dir / "wcas-demo-d3d11.exe"),
        ],
        env=env,
    )

    run(
        [
            "zig",
            "c++",
            *flags,
            *includes,
            *common,
            str(ROOT / "render" / "D3D12.cpp"),
            *link,
            "-ld3d12",
            "-ldxgi",
            "-ld3dcompiler_47",
            "-lgdi32",
            "-luser32",
            "-lole32",
            "-o",
            str(build_dir / "wcas-demo-d3d12.exe"),
        ],
        env=env,
    )

    copy_file(sdl_bin / "SDL3.dll", build_dir / "SDL3.dll")

    print("Built:")
    for path in [
        build_dir / "wcas-demo-gl.exe",
        build_dir / "wcas-demo-vk.exe",
        build_dir / "wcas-demo-d3d11.exe",
        build_dir / "wcas-demo-d3d12.exe",
        build_dir / "SDL3.dll",
    ]:
        print(f"  {path}  ({path.stat().st_size // 1024} KiB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
