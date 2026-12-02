#!/usr/bin/env python3
"""在 Linux/WSL 临时副本中执行模块三的内核和用户态测试。"""
import argparse
from pathlib import Path
import re
import selectors
import shutil
import subprocess
import tempfile
import time


def run_qemu(root):
    command = ["qemu-system-riscv64", "-machine", "virt", "-nographic",
               "-bios", "default", "-kernel", "bin/ucore.img"]
    output = bytearray()
    with subprocess.Popen(command, cwd=root, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            with selectors.DefaultSelector() as sel:
                sel.register(proc.stdout, selectors.EVENT_READ)
                deadline = time.monotonic() + 40
                while time.monotonic() < deadline:
                    if sel.select(0.2):
                        data = proc.stdout.read1(65536)
                        if not data:
                            break
                        output.extend(data)
                        if b"init check memory pass." in output or (b"kernel panic" in output and output.endswith(b"\n")):
                            break
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    return output.decode(errors="replace")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--logs", type=Path, default=Path("../validation/module3"))
    parser.add_argument("--case", choices=["internals", "module3", "forktest", "forktree",
                                          "exit", "badarg", "spin", "waitkill"],
                        help="仅运行一个用例")
    args = parser.parse_args()
    args.logs.mkdir(parents=True, exist_ok=True)
    source = Path(__file__).resolve().parents[1]
    cases = {
        "internals": ["[Module C] ordinary and COW allocation rollback PASS",
                      "[Module C] do_fork context limits and allocation rollback PASS",
                      "[Module C] COW sharing permissions repeated fork and teardown PASS",
                      "[Module C] COW write fault split reuse and allocation failure PASS",
                      "[Module C] COW cross-page copyout rejects partial writes PASS",
                      "[Module C] copy_mm references and full memory recovery PASS"],
        "module3": ["module3 isolation and nested fork PASS", "module3 COW copyout and read-only fault PASS"],
        "forktest": ["I am child 31", "forktest pass."],
        "forktree": ["I am '0000'", "I am '1111'"],
        "exit": ["exit pass."], "badarg": ["badarg pass."],
        "spin": ["spin may pass."], "waitkill": [],
    }
    with tempfile.TemporaryDirectory(prefix="lab5-module3-") as temp:
        root = Path(temp) / "code"
        shutil.copytree(source, root, ignore=shutil.ignore_patterns("obj", "bin", "__pycache__"))
        proc = root / "kern/process/proc.c"
        original = proc.read_text()
        failures = []
        for name, expected in cases.items():
            if args.case and args.case != name:
                continue
            text = original
            if name == "internals":
                harness = (root / "tools/test_module3.c").read_text()
                text, count = re.subn(r"(static int\s+init_main\(void \*arg\)\s*\{)",
                                     lambda m: harness + "\n" + m[1] + "\n    test_module3();", text)
                assert count == 1
            proc.write_text(text)
            target = "hello" if name == "internals" else name
            build = subprocess.run(["make", "-j2", f"build-{target}"], cwd=root,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            (args.logs / f"{name}-build.log").write_bytes(build.stdout)
            if build.returncode:
                raise RuntimeError(f"{name}: build failed, see {args.logs}")
            output = run_qemu(root)
            (args.logs / f"{name}-qemu.log").write_text(output)
            missing = [s for s in expected + ["all user-mode processes have quit.",
                       "init check memory pass."] if s not in output]
            failed = missing or "kernel panic" in output or "user panic" in output
            print(f"{name}: {'FAIL ' + str(missing) if failed else 'PASS'}", flush=True)
            if failed:
                failures.append(name)
        if failures:
            raise RuntimeError(f"Failed cases: {failures}; see {args.logs}")


if __name__ == "__main__":
    main()
