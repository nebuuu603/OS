#!/usr/bin/env python3
"""在临时副本中编译并运行成员 B 的测试；需要 Linux/WSL、交叉 GCC 和 QEMU。"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--logs", type=Path, default=Path("module2-logs"))
    parser.add_argument("--case", choices=["internals", "hello", "yield", "pgdir", "module2"])
    args = parser.parse_args()
    args.logs.mkdir(parents=True, exist_ok=True)
    source = Path(__file__).resolve().parents[1]
    programs = {
        "hello": ["Hello world!!.", "I am process 2.", "hello pass."],
        "yield": ["Back in process 2, iteration 4.", "yield pass."],
        "pgdir": ["I am 2, print pgdir.", "pgdir pass."],
        "module2": ["[Module B] user BSS data deep stack and invalid exec PASS",
                    "[Module B] user exec replacement PASS"],
    }
    with tempfile.TemporaryDirectory(prefix="lab5-module2-") as temp:
        root = Path(temp) / "code"
        shutil.copytree(source, root, ignore=shutil.ignore_patterns("obj", "bin", "module2-logs", "__pycache__"))
        subprocess.run(["python3", str(root / "tools/inject.py"), str(root)], check=True)
        proc = root / "kern/process/proc.c"
        original = proc.read_text(encoding="utf-8")
        for name, expected in [("internals", [
            "[Module B] ELF rejection and cleanup PASS",
            "[Module B] ELF data BSS permissions stack and teardown PASS",
            "[Module B] ELF out-of-memory rollback PASS",
            "[Module B] wait sleep wakeup status and zombie reap PASS",
            "[Test Process Create] PASS", "[Test Syscall] PASS", "[Test Process Control] PASS",
        ])] + list(programs.items()):
            if args.case and name != args.case:
                continue
            text = original
            if name == "internals":
                harness = (root / "tools/test_module2.c").read_text(encoding="utf-8")
                pattern = r"(static int\s+init_main\(void \*arg\)\s*\{)"
                text, count = re.subn(pattern, lambda m: harness + "\n" + m[1] + "\n    test_module2();", text)
                assert count == 1
            proc.write_text(text, encoding="utf-8")
            target = "hello" if name == "internals" else name
            build = subprocess.run(["make", "-j2", f"build-{target}"], cwd=root, text=True,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            (args.logs / f"{name}-build.log").write_text(build.stdout, encoding="utf-8")
            if build.returncode:
                raise RuntimeError(f"{name}: build failed; see {args.logs}")
            command = ["qemu-system-riscv64", "-machine", "virt", "-nographic", "-bios", "default",
                       "-kernel", "bin/ucore.img"]
            try:
                run = subprocess.run(command, cwd=root, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, timeout=25)
                output = run.stdout.decode("utf-8", errors="replace")
            except subprocess.TimeoutExpired as error:
                output = (error.stdout or b"").decode("utf-8", errors="replace")
            (args.logs / f"{name}-qemu.log").write_text(output, encoding="utf-8")
            expected += ["all user-mode processes have quit.", "init check memory pass."]
            missing = [item for item in expected if item not in output]
            if missing or "kernel panic" in output or "user panic" in output:
                raise RuntimeError(f"{name}: missing {missing}; see {args.logs / (name + '-qemu.log')}")
            print(f"{name}: PASS", flush=True)


if __name__ == "__main__":
    main()
