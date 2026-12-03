import subprocess
from pathlib import Path

from tools.ota_cli import find_addr2line, symbolicate_addrs


def test_symbolicate_real_elf_app_main() -> None:
    elf = Path("firmware/build/delta_ota.elf")
    if not elf.exists():
        return
    addr2line = find_addr2line()
    assert addr2line is not None
    nm = Path(addr2line).with_name("xtensa-esp32s3-elf-nm.exe")
    res = subprocess.run([str(nm), "-n", str(elf)], capture_output=True, text=True, check=True)
    app_main_addr = None
    for line in res.stdout.splitlines():
        if line.endswith(" T app_main"):
            app_main_addr = int(line.split()[0], 16)
            break
    assert app_main_addr is not None
    syms = symbolicate_addrs(elf, [app_main_addr])
    assert len(syms) == 1
    assert "app_main" in syms[0]
    assert "main.c" in syms[0]
