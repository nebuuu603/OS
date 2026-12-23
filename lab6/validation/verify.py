"""Run Lab 6 in disposable build trees using the existing Ubuntu tools."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
CODE = HERE.parent / "code"
GCC = "GCCPREFIX=/usr/bin/riscv64-unknown-elf-"
QEMU = "/usr/bin/qemu-system-riscv64"


def run(cwd, *args):
    result = subprocess.run(args, cwd=cwd, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=60)
    if result.returncode:
        print(result.stdout)
        result.check_returncode()
    return result.stdout


def boot(work, name, *markers):
    image, = (work / "bin").rglob("ucore.img")
    log = run(work, QEMU, "-machine", "virt", "-nographic", "-bios", "default",
              "-kernel", image)
    expected = (f"sched class: {name}", "all user-mode processes have quit.",
                "init check memory pass.", *markers)
    if any(marker not in log for marker in expected) or "panic at" in log:
        raise RuntimeError(log)
    return log


def check_processes(work):
    for program, marker in [
        ("yield", "yield pass."), ("exit", "exit pass."),
        ("forktest", "forktest pass."), ("spin", "spin may pass."),
        ("waitkill", "kill child1 ok."),
    ]:
        run(work, "make", "-j2", GCC, f"build-{program}")
        boot(work, "stride_scheduler", f'name = "{program}".', marker)
        print(f"Stride / {program}: OK")


def verify(root, processes_only):
    work = root / "code"
    shutil.copytree(CODE, work, ignore=shutil.ignore_patterns("obj", "bin", ".gdb.in", ".qemu.out"))
    if processes_only:
        check_processes(work)
        return
    run(work, "gcc", "-std=gnu99", "-Wall", "-O2", "-nostdinc", "-fno-builtin",
        "-D__riscv_xlen=64", "-Ilibs", "-Ikern/debug", "-Ikern/process", "-Ikern/mm",
        "-Ikern/trap", "-Ikern/schedule", HERE / "stride_test.c",
        "kern/schedule/default_sched_stride.c", "-o", root / "stride_test")
    print(run(work, root / "stride_test"), end="")

    # The supplied grade.sh loads the image via a device. OpenSBI also needs
    # -kernel to supply its jump address on this machine.
    print(run(work, "make", "grade", GCC, "GDB=/usr/bin/gdb-multiarch",
              f"QEMU={QEMU} -kernel bin/ucore.img", f"GRADE_TMP={root / 'grade'}"), end="")
    for name, flags in [
        ("stride_scheduler", []), ("RR_scheduler", ["DEFS=-DSCHED_RR"]),
        ("CFS", ["DEFS=-DSCHED_CFS"]), ("FIFO", ["CHALLENGE_SCHED=CHALLENGE_FIFO"]),
        ("SJF", ["CHALLENGE_SCHED=CHALLENGE_SJF"]), ("HRRN", ["CHALLENGE_SCHED=CHALLENGE_HRRN"]),
    ]:
        run(work, "make", "clean")
        run(work, "make", "-j2", GCC, *flags)
        benchmark = name in ("FIFO", "SJF", "HRRN")
        log = boot(work, name, "schedbench pass." if benchmark else "sched result:")
        for line in log.splitlines():
            if line.startswith(("sched class:", "main: pid", "sched result:", "schedbench pass.",
                                "init check memory pass.")) or "avg_wait=" in line:
                print(line)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--processes-only", action="store_true",
                        help="run only Stride process tests without GDB or grade.sh")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="lab6-") as directory:
        verify(Path(directory), args.processes_only)
