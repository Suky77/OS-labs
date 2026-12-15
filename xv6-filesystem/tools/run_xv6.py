#!/usr/bin/env python3
"""Run xv6-lab9-v1 under QEMU, inject test commands and check the result.

Modes:
  smoke : boot to xv6 shell and run a trivial echo
  quick : symlinkedge, symlinktest, and ls display of a symlink to a directory
  full  : quick tests + bigfile + usertests -q

The full QEMU output is written to tools/qemu_<mode>.log.
Exit status is 0 only if every command succeeds and no panic/failure marker
appears in the output.
"""

import os
import re
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, "xv6-lab9-v1")

QEMU = "qemu-system-riscv64"
QEMU_ARGS = [
    "-machine", "virt",
    "-bios", "none",
    "-kernel", os.path.join("kernel", "kernel"),
    "-m", "128M",
    "-smp", "3",
    "-nographic",
    "-global", "virtio-mmio.force-legacy=false",
    "-drive", "file=fs.img,if=none,format=raw,id=x0",
    "-device", "virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0",
]

# (command, expected output line regex, timeout in seconds)
QUICK_TESTS = [
    ("symlinkedge", r"^symlinkedge: ok$", 30),
    ("symlinktest", r"^test symlinks: ok$", 30),
    ("mkdir /ldir; ln -s /ldir /llink; ls /",
     r"^llink\s+4\s+\d+\s+5$", 30),
]
FULL_TESTS = QUICK_TESTS + [
    ("bigfile", r"^bigfile done; ok$", 900),
    ("usertests -q", r"^ALL TESTS PASSED$", 1800),
]
MODES = {
    "smoke": ([("echo smoke-ok", r"^smoke-ok$", 30)], "qemu_smoke.log"),
    "quick": (QUICK_TESTS, "qemu_quick.log"),
    "full": (FULL_TESTS, "qemu_full.log"),
}
FAIL_RE = re.compile(rb"panic:|\bfailed\b|FAILED")


class QemuSession:
    def __init__(self, log_path):
        self.log_path = log_path
        self.buf = bytearray()
        self.lock = threading.Lock()
        self.proc = None

    def start(self):
        for path in ("kernel/kernel", "fs.img"):
            if not os.path.exists(os.path.join(SRC, path)):
                raise RuntimeError(
                    "missing %s; run tools/build.sh first" % path
                )
        self.proc = subprocess.Popen(
            [QEMU] + QEMU_ARGS,
            cwd=SRC,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        while True:
            chunk = self.proc.stdout.read(4096)
            if not chunk:
                break
            with self.lock:
                self.buf.extend(chunk)

    def snapshot(self):
        with self.lock:
            return bytes(self.buf)

    def send(self, data):
        self.proc.stdin.write(data)
        self.proc.stdin.flush()

    def wait_for_prompt(self, start, timeout, check_fail=True):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc.poll() is not None and b"$ " not in self.snapshot()[start:]:
                break
            segment = self.snapshot()[start:]
            if b"$ " in segment:
                return segment
            if check_fail and FAIL_RE.search(segment):
                raise RuntimeError("failure marker in output")
            time.sleep(0.05)
        raise TimeoutError("timeout waiting for shell prompt")

    def run_command(self, command, marker, timeout):
        start = len(self.snapshot())
        self.send((command + "\n").encode())
        segment = self.wait_for_prompt(start, timeout)
        lines = [line.strip() for line in
                 segment.decode(errors="replace").replace("\r", "").splitlines()]
        if not any(re.search(marker, line) for line in lines):
            raise RuntimeError(
                "missing expected output %r for command %r"
                % (marker, command)
            )

    def close(self):
        if self.proc is None:
            return
        try:
            if self.proc.poll() is None:
                self.send(b"\x01x")  # QEMU -nographic: Ctrl-A x quits
                try:
                    self.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.proc.terminate()
        finally:
            try:
                with self.lock:
                    with open(self.log_path, "wb") as f:
                        f.write(self.buf)
            except OSError:
                pass


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "quick"
    if mode not in MODES:
        print("usage: python tools/run_xv6.py [smoke|quick|full]",
              file=sys.stderr)
        return 2
    tests, log_name = MODES[mode]
    log_path = os.path.join(HERE, log_name)
    session = QemuSession(log_path)
    ok = False
    try:
        session.start()
        session.wait_for_prompt(0, 30, check_fail=False)
        for command, marker, timeout in tests:
            print("[%s] %s" % (mode, command), flush=True)
            session.run_command(command, marker, timeout)
        ok = True
        print("[%s] all checks passed; log: %s" % (mode, log_path))
    except Exception as e:
        print("[%s] FAILED: %s" % (mode, e), file=sys.stderr)
        print("log: %s" % log_path, file=sys.stderr)
    finally:
        session.close()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
