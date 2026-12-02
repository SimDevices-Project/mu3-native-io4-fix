"""Build the x64 Windows Mod with MinGW-w64. No game binaries are needed."""
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def build(output: Path, strip: bool = True) -> None:
    cc = shutil.which("x86_64-w64-mingw32-gcc") or "gcc"
    if not subprocess.check_output([cc, "-dumpmachine"], text=True).startswith("x86_64-w64-mingw32"):
        raise SystemExit("Use the x86-64 MinGW-w64 toolchain.")
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-shared",
                    "-static-libgcc", *(["-s"] if strip else []),
                    "-Wl,--no-insert-timestamp,--exclude-all-symbols",
                    str(ROOT / "native" / "amdaemon.c"), str(ROOT / "native" / "io4_paths.c"),
                    "-lcrypt32", "-o", output.name], cwd=output.parent, check=True)


if __name__ == "__main__":
    output = ROOT / "dist" / "mu3-native-io4-fix.dll"
    build(output)
    print(output)
