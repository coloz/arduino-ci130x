#!/usr/bin/env python3
"""Build and run SD, HardwareSerial and Wire regressions without a board.

Use host g++ (or CXX) by default. Pass --riscv-bin DIR to use Nuclei GCC
and the RISC-V simulator instead. Each test gets isolated hardware fakes.
"""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parents[1]


def stub_headers(work, names):
    for name in names:
        (work / (name + ".h")).touch()


def sd(work, init=False):
    src = ROOT / "libraries/SD/src"
    harness = TESTS / "sd_integrity"
    (work / "Print.h").write_text('#include <Arduino.h>\n', encoding="ascii")
    # The FAT tests replace Sd2Card. Exercise the real driver separately with
    # only SPI and GPIO simulated, including its failed-mount cleanup path.
    driver = (["-I", harness / "init", harness / "init/test.cpp", src / "utility/Sd2Card.cpp"]
              if init else [harness / "test.cpp"])
    # Skip the unrelated MCU free-RAM helper that casts pointers to int.
    return ["-DARDUINO_ARCH_CI13XX", "-DSdFatUtil_h",
            *driver, "-I", harness, "-I", src, src / "File.cpp",
            src / "SD.cpp", src / "utility/SdFile.cpp", src / "utility/SdVolume.cpp"]


def serial(work):
    core = ROOT / "cores/chipintelli"
    # Quoted includes in the driver must resolve to the simulated UART SDK.
    for name in ("HardwareSerial.h", "HardwareSerial.cpp"):
        shutil.copyfile(core / name, work / name)
    stub_headers(work, ["Stream", "ArduinoEvent", "PeripheralManager", "FreeRTOS",
                        "task", "ci130x_core_eclic", "ci130x_dma", "ci130x_scu", "ci130x_uart"])
    config = (core / "Arduino.h").read_text(encoding="utf-8").splitlines()
    (work / "Arduino.h").write_text(
        "\n".join(line for line in config if line.startswith("#define SERIAL_")),
        encoding="utf-8")
    return ["-Wall", "-Wextra", "-Werror", TESTS / "serial_rx_lifetime/test.cpp"]


def wire(work):
    src = ROOT / "libraries/Wire/src"
    harness = TESTS / "wire_async"
    stub_headers(work, ["ArduinoEvent", "PeripheralManager", "FreeRTOS", "task",
                        "timers", "ci130x_core_eclic", "ci130x_dpmu", "ci130x_iic", "ci130x_scu"])
    return ["-I", harness, "-I", src, harness / "test.cpp"]


def main():
    suites = {"sd": sd, "sd-init": lambda work: sd(work, init=True),
              "serial": serial, "wire": wire}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--riscv-bin", type=Path, help="Nuclei GCC bin directory")
    parser.add_argument("--suite", choices=suites, help="run one suite (default: all)")
    args = parser.parse_args()
    compiler = [os.environ.get("CXX", "g++")]
    runner = []
    if args.riscv_bin:
        prefix = str(args.riscv_bin.resolve() / "riscv-nuclei-elf-")
        compiler = [prefix + "g++", "-march=rv32im", "-mabi=ilp32",
                    "--specs=nano.specs", "-ffunction-sections", "-fdata-sections",
                    "-Wl,--gc-sections"]
        runner = [prefix + "run"]
    for name in ([args.suite] if args.suite else suites):
        with tempfile.TemporaryDirectory(prefix="ci13xx-" + name + "-") as temp:
            work = Path(temp)
            output = work / (name + (".elf" if runner else "-test.exe"))
            flags = ["-std=c++11", "-O2", "-fno-exceptions", "-fno-rtti", "-I", work]
            subprocess.run(compiler + flags + suites[name](work) + ["-o", output],
                           cwd=work, check=True, timeout=60)
            subprocess.run(runner + [output], cwd=work, check=True, timeout=15)


if __name__ == "__main__":
    main()
