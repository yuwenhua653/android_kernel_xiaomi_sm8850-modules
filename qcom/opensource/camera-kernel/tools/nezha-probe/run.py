#!/usr/bin/env python3
"""Compile the changed driver functions with controlled transport and memory callbacks."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
DRIVERS = HERE.parents[1] / "drivers/cam_sensor_module"
FILES = {
    "eeprom": DRIVERS / "cam_eeprom/cam_eeprom_core.c",
    "sensor": DRIVERS / "cam_sensor/cam_sensor_core.c",
    "cci": DRIVERS / "cam_sensor_io/cam_sensor_cci_i2c.c",
}


def function(key, name):
    src = FILES[key].read_text(encoding="utf-8")
    start = re.search(r"^(?:static )?(?:int|int32_t) " + re.escape(name) + r"\(", src, re.M)
    if not start:
        raise ValueError(name)
    end = src.index("\n}", start.end()) + 2
    return src[start.start():end]


def compile_and_run(directory, name, content, board):
    src = directory / (name + ".c")
    src.write_text(content, encoding="utf-8")
    flag = "CONFIG_TARGET_PRODUCT_NEZHA=" + str(board)
    if os.name == "nt":
        locator = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        installed = subprocess.check_output(
            [str(locator), "-latest", "-products", "*", "-requires",
             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
            text=True).strip()
        setup = Path(installed) / "VC/Auxiliary/Build/vcvars64.bat"
        cmd = directory / "compile.cmd"
        cmd.write_text(f'@call "{setup}" >nul\n@if errorlevel 1 exit /b 1\n'
                       f'@cl /nologo /std:c11 /W3 /Od /RTC1 /GS /D{flag} {src.name} /Fe:{name}.exe\n')
        subprocess.run(["cmd", "/d", "/c", cmd.name], cwd=directory, check=True)
        binary = directory / (name + ".exe")
    else:
        cc = os.environ.get("CC", "cc")
        binary = directory / name
        subprocess.run([cc, "-std=c11", "-Wall", "-Werror=implicit-function-declaration",
                        "-Werror=incompatible-pointer-types", "-D" + flag, str(src),
                        "-o", str(binary)], check=True)
    subprocess.run([str(binary)], cwd=directory, check=True)


def main():
    with tempfile.TemporaryDirectory(prefix="camera-probe-test-", ignore_cleanup_errors=os.name == "nt") as tmp:
        directory = Path(tmp)
        shutil.copyfile(HERE / "checks.h", directory / "checks.h")
        for template in sorted(HERE.glob("*.in.c")):
            name = template.name.split(".")[0]
            body = re.sub(r"/\* DRIVER (\w+) (\w+) \*/",
                          lambda m: function(m[1], m[2]), template.read_text(encoding="utf-8"))
            for board in ([0, 1] if name == "waits" else [1]):
                compile_and_run(directory, name, body, board)


if __name__ == "__main__":
    main()
