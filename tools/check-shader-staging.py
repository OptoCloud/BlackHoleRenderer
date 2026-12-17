#!/usr/bin/env python3
"""Test shader-only rebuilds with Ninja and DXC, without a GPU."""
import os
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory


def check(root):
    modules = Path(__file__).resolve().parents[1] / "cmake"
    (root / "main.c").write_text("int main(void) { return 0; }")
    (root / "CMakeLists.txt").write_text("""
cmake_minimum_required(VERSION 3.25)
project(Staging C)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
include("${modules}/CompileShaders.cmake")
include("${modules}/BhrTargets.cmake")
if(NOT DXC_EXECUTABLE)
    message(FATAL_ERROR "The shader staging test requires DXC")
endif()
foreach(shader IN LISTS BHR_SHADERS)
    file(WRITE "${CMAKE_SOURCE_DIR}/Shaders/${shader}" "[numthreads(1,1,1)] void main() {}\n")
endforeach()
add_executable(probe main.c)
bhr_copy_shaders(probe)
""")
    run(["cmake", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-S", ".", "-B", "build", f"-Dmodules={modules}"],
        cwd=root, check=True)

    def build():
        run(["cmake", "--build", "build", "--target", "probe", "--parallel"], cwd=root, check=True)

    build()
    exe = root / "build/bin" / ("probe.exe" if os.name == "nt" else "probe")
    linked = exe.stat().st_mtime_ns
    runtime = root / "build/bin/Shaders/Composite"
    shader = runtime / "BloomDown.spv"
    stale = runtime / "obsolete.spv"
    original = shader.read_bytes()
    compiled = root / "build/Shaders/Composite/BloomDown.spv"
    assert original == compiled.read_bytes()
    stale.write_text("obsolete")
    (root / "Shaders/Composite/BloomDown.hlsl").write_text("[numthreads(2,1,1)] void main() {}\n")
    build()
    changed = compiled.read_bytes()
    assert changed != original
    assert shader.read_bytes() == changed and not stale.exists()
    shader.unlink()
    build()
    assert shader.read_bytes() == changed
    assert exe.stat().st_mtime_ns == linked, "shader edit relinked the program"


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        check(Path(tmp))
