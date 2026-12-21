#!/usr/bin/env python3
"""Run xv6 guest tests against a disposable QEMU disk overlay."""

import argparse
from pathlib import Path
import re
import time

import pexpect

END_MARK = "RUN-FINAL-DONE"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", default="qemu-system-riscv64")
    parser.add_argument("--cpus", type=int, default=4, choices=range(1, 9))
    parser.add_argument("--superpages", type=int, default=1, choices=(0, 1))
    parser.add_argument("--pool", type=int, default=16)
    parser.add_argument("--attack", type=int, default=0, choices=(0, 1),
                        help="kernel was built with ATTACK=1")
    parser.add_argument("--mlfq", type=int, default=0, choices=(0, 1))
    parser.add_argument("--full-fs", action="store_true")
    parser.add_argument("--log", type=Path)
    args = parser.parse_args()

    if args.full_fs:
        cases = [("bigfile", [r"wrote 65803 blocks", r"bigfile done; ok"], 900)]
    else:
        cases = [
            ("oscheck", [r"timer PASS", r"process management PASS", r"IPC PASS",
                         r"synchronization and mutual exclusion PASS",
                         r"directory and file metadata PASS", r"oscheck: ALL PASS"], 90),
            ("trace 32 grep xv6 README", [r"syscall read -> [1-9]", r"syscall read -> 0"], 20),
            ("sysstat", [r"free_bytes=[1-9]\d* active_processes=[1-9]\d*"], 20),
            ("sysinfotest", [r"sysinfotest: OK"], 30),
            ("sandbox 2048 README sbtest getpid", [r"getpid ret -1", r"sbtest: alive"], 20),
            ("sandbox 32768 README sbtest forkpath",
             [r"open README ok", r"open exec.sh denied"], 20),
            # Official sandbox_fork case: the sandboxed sh runs exec.sh, whose
            # echo works but whose ls cannot open "." (open is blocked).
            ("sandbox 32768 - sh < exec.sh", [r"hello world!", r"ls: cannot open \."], 20, True),
            ("vmmeta", [r"shared pid=(\d+) syscall pid=\1",
                        r"V=1 R=1 W=0 X=0 U=1", r"page table 0x"], 30),
            ("pgtbltest", [r"pgaccess_test: OK", r"ugetpid_test: OK",
                           r"pgtbltest: all tests succeeded"], 60),
            # Exactly three frames, as the official traps grader expects
            # (sysproc.c, syscall.c, trap.c).
            ("bttest", [r"backtrace:\n0x[0-9a-f]+\n0x[0-9a-f]+\n0x[0-9a-f]+\n?\Z"], 20),
            ("alarmtest", [fr"test{i} passed" for i in range(4)], 160),
            ("cowtest", [r"ALL COW TESTS PASSED"], 160),
            ("symlinktest", [r"test symlinks: ok", r"test concurrent symlinks: ok"], 60),
            ("usertests writebig", [r"test writebig: OK", r"ALL TESTS PASSED"], 150),
            ("sbsecure", [r"sbsecure: PASS"], 30),
            ("sandbox --strict echo strict-ok", [r"\nstrict-ok"], 20),
            ("sandbox --hide README cat README", [r"cat: cannot open README"], 20),
            ("seclog", [r"cat open DENIED"], 20),
            ("regress", [r"symlink OK", r"cpupin OK", r"sandbox OK", r"alarm OK",
                         r"regress: ALL PASS"], 60),
            ("mmaptest", [r"mmaptest: all tests succeeded"], 90),
            ("mmapcowtest", [r"MAP_PRIVATE \+ COW PASS",
                          r"MAP_SHARED dirty-only writeback PASS",
                          r"MAP_SHARED fork sharing PASS",
                          r"exec VMA cleanup PASS",
                          r"mmapcowtest: ALL PASS"], 60),
            ("rustmemtest", [r"rustmemtest: PASS"], 30),
        ]
        if args.superpages:
            cases.insert(7, ("vmmeta kernel", [r"page table 0x", r" superpage"], 60))
            pgtbl_checks = next(c[1] for c in cases
                               if c[0] == "pgtbltest")
            pgtbl_checks.append(r"single_super_cow: OK")
            if args.pool >= 8:
                pgtbl_checks.extend([r"superpg_fork: OK", r"superpg_free: OK"])
        else:
            next(c[1] for c in cases
                 if c[0] == "pgtbltest").append(r"4KB-only mapping: OK")
        if args.cpus >= 4:
            cases.extend([
                ("rwlktest", [r"rwlktest: 4/4 CPUs succeeded"], 60),
                # The kernel test resets its barrier, so a second run works too.
                ("rwlktest", [r"rwlktest: 4/4 CPUs succeeded"], 60),
                ("kalloctest", [fr"test{i} OK" for i in range(1, 5)], 300),
            ])
        else:
            cases.append(("rwlktest", [r"needs at least 4 CPUs"], 20))
        if args.mlfq:
            command = "schedtest single" if args.cpus == 1 else "schedtest"
            checks = [r"mlfq priority=3", r"schedtest: PASS"]
            if args.cpus > 1:
                checks.append(r"workers used [2-8] CPU")
            cases.insert(0, (command, checks, 90))
            if args.cpus >= 4:
                cases.insert(1, ("starvetest", [r"starvetest: PASS"], 90))
        else:
            cases.insert(0, ("classtest", [fr"idle on {args.cpus} CPU",
                                           r"classtest: PASS"], 60))
        if args.attack:
            # Syscall lab "Attack xv6", only meaningful in an ATTACK=1 build.
            cases.extend([
                ("secret Xv6Leak9", [], 20),
                ("attack", [r"(?m)^Xv6Leak9$"], 120),
            ])

    suffix = "full-fs" if args.full_fs else f"cpu{args.cpus}-super{args.superpages}"
    log_path = args.log or Path("results") / f"{suffix}.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)

    qemu_args = [
        "-machine", "virt", "-bios", "none", "-kernel", "kernel/kernel",
        "-m", "128M", "-smp", str(args.cpus), "-nographic", "-snapshot",
        "-global", "virtio-mmio.force-legacy=false",
        "-drive", "file=fs.img,if=none,format=raw,id=x0,cache=unsafe",
        "-device", "virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0",
    ]
    started = time.monotonic()
    failures = []
    with log_path.open("w", encoding="utf-8", buffering=1) as log:
        guest = pexpect.spawn(args.qemu, qemu_args, encoding="utf-8", codec_errors="replace")
        guest.logfile_read = log
        prompt = r"(?:^|\n)\$ "
        try:
            guest.expect(prompt, timeout=30)
            for command, patterns, timeout, *extra in cases:
                # A command that runs a nested sh prints its own "$ " prompts,
                # so wait for an explicit end marker instead of the prompt.
                nested = bool(extra and extra[0])
                if nested:
                    guest.sendline(f"{command} ; echo {END_MARK}")
                    # The inner sh may print "$ " right before the marker;
                    # skip the echoed command line itself.
                    end = r"(?<!echo )" + END_MARK + r"\r?\n"
                else:
                    guest.sendline(command)
                    end = prompt
                outcome = guest.expect([end, r"panic: ", pexpect.EOF, pexpect.TIMEOUT],
                                       timeout=timeout)
                output = guest.before.replace("\r", "")
                if nested and outcome == 0:
                    guest.expect(prompt, timeout=10)
                if outcome != 0:
                    failures.append(command)
                    print(f"FAIL {command}: no shell return (see {log_path})", flush=True)
                    break
                missing = next((pattern for pattern in patterns if not re.search(pattern, output)), None)
                if missing is not None or re.search(r"\b(?:FAIL|FAILED|FAILURE)\b", output):
                    failures.append(command)
                    print(f"FAIL {command}: {missing or 'failure marker'}", flush=True)
                else:
                    print(f"PASS {command}", flush=True)
        finally:
            if guest.isalive():
                guest.send("\x01x")
                guest.close(force=True)

    seconds = time.monotonic() - started
    print(f"{len(cases) if not failures else 'Incomplete'} checks, {seconds:.1f}s. Log: {log_path}")
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
