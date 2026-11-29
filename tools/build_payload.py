"""Rebuild mod/collect.bin using GNU x86-64 binutils (MinGW or native)."""

from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]


def main():
    prefix = "x86_64-w64-mingw32-" if shutil.which("x86_64-w64-mingw32-as") else ""
    with TemporaryDirectory() as work:
        obj = Path(work) / "collect.o"
        blob = Path(work) / "collect.bin"
        subprocess.run(
            [prefix + "as", "--64", "-o", obj, ROOT / "src" / "collect.S"], check=True
        )
        subprocess.run(
            [prefix + "objcopy", "-j", ".text", "-O", "binary", obj, blob], check=True
        )
        output = ROOT / "mod" / "collect.bin"
        output.parent.mkdir(exist_ok=True)
        output.write_bytes(blob.read_bytes())
        print(f"{output} ({output.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
