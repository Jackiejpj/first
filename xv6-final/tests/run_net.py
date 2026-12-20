#!/usr/bin/env python3
"""Task 2 (Tulip NIC + UDP) end-to-end test.

Starts `make qemu-net`, runs `udpcheck` inside xv6, then runs udp_host.py on
the host once xv6 prints READY. QEMU's user-mode network forwards host UDP
ports 32000/32001 to xv6 ports 2000/2001.

Pass criteria (all three must appear):
  tulip: ready ...           driver found the NIC at boot
  udpcheck: PASS             guest side saw A B C D in order and replied
  host: PASS                 host side received all four echoes
"""
import argparse
import subprocess
import sys
from pathlib import Path

import pexpect


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cpus", type=int, default=4)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--log", type=Path)
    args = parser.parse_args()

    root = Path(__file__).resolve().parent.parent
    child = pexpect.spawn("make", ["qemu-net", f"CPUS={args.cpus}"], cwd=root,
                          encoding="utf-8", timeout=args.timeout)
    if args.log:
        args.log.parent.mkdir(parents=True, exist_ok=True)
        child.logfile_read = args.log.open("w")

    def fail(msg):
        print("FAIL", msg)
        child.close(force=True)
        sys.exit(1)

    try:
        child.expect(r"tulip: ready")
        print("PASS tulip: ready")
        child.expect(r"init: starting sh")
        child.expect(r"\$ ")
        child.sendline("udpcheck")
        child.expect(r"udpcheck: READY")
        host = subprocess.run([sys.executable, str(root / "udp_host.py")],
                              capture_output=True, text=True, timeout=30)
        print(host.stdout.strip())
        if "host: PASS" not in host.stdout:
            fail("host side: " + host.stderr.strip())
        print("PASS host: PASS")
        child.expect(r"udpcheck: PASS")
        print("PASS udpcheck: PASS")
    except pexpect.TIMEOUT:
        fail("timeout waiting for output")
    except pexpect.EOF:
        fail("QEMU exited early")
    child.close(force=True)
    print("net test: ALL PASS")


if __name__ == "__main__":
    main()
