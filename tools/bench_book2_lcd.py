#!/usr/bin/env python3
"""Compare Book2 LCD refresh time with the guest stopped (no firmware needed)."""

import argparse
import json
import os
from pathlib import Path
import socket
import statistics
import struct
import subprocess
import tempfile
import time


LCD = 0x13050000
WIDTH, HEIGHT = 800, 480
FB = 0x10000
DESC = 0x4000


def qmp(proc, command, **arguments):
    request = {"execute": command, "arguments": arguments}
    proc.stdin.write(json.dumps(request) + "\n")
    proc.stdin.flush()
    for line in proc.stdout:
        response = json.loads(line)
        if "return" in response or "error" in response:
            return response
    raise RuntimeError(f"QEMU exited during {command}: {proc.poll()}")


def measure(binary, count):
    with tempfile.TemporaryDirectory(prefix="b2lcd-", dir="/tmp") as tmp:
        root = Path(tmp)
        image = root / "boot.img"
        image.write_bytes(bytes(8192))
        addr = str(root / "qtest")
        # A listening test socket avoids racing QEMU's socket initialization.
        with socket.socket(socket.AF_UNIX) as server:
            server.settimeout(15)
            server.bind(addr)
            server.listen(1)
            command = [str(binary), "-M", f"book2,msc0-image={image}",
                       "-m", "64M", "-display", "none", "-serial", "none",
                       "-monitor", "none", "-audiodev", "none,id=audio0",
                       "-global", "book2-aic.audiodev=audio0",
                       "-accel", "qtest", "-qtest", f"unix:{addr}",
                       "-qtest-log", os.devnull, "-qmp", "stdio"]
            with subprocess.Popen(command, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True) as proc:
                try:
                    with server.accept()[0] as conn, conn.makefile("rwb") as io:
                        def mmio(cmd):
                            io.write(cmd.encode() + b"\n")
                            io.flush()
                            reply = io.readline()
                            if not reply.startswith(b"OK"):
                                raise RuntimeError(f"{cmd[:32]}: {reply!r}")

                        def writel(reg, value):
                            mmio(f"writel {reg:#x} {value:#x}")

                        reply = qmp(proc, "qmp_capabilities")
                        if "return" not in reply:
                            raise RuntimeError(f"QMP setup failed: {reply}")
                        row = struct.pack("<800H", *(x * 53 for x in range(WIDTH)))
                        for y in range(HEIGHT):
                            mmio(f"write {FB + y * len(row):#x} {len(row):#x} "
                                 f"0x{row.hex()}")
                        for i, word in enumerate((DESC, FB, 0, WIDTH * HEIGHT // 2)):
                            writel(DESC + i * 4, word)
                        writel(LCD + 0x10, WIDTH)
                        writel(LCD + 0x14, HEIGHT)
                        writel(LCD + 0x40, DESC)
                        writel(LCD + 0x30, 8 | 4)
                        mmio("clock_step 20000000")

                        frame = root / "frame.ppm"
                        reply = qmp(proc, "screendump", filename=str(frame))
                        header = f"P6\n{WIDTH} {HEIGHT}\n255\n".encode()
                        if "return" not in reply:
                            raise RuntimeError(f"Screenshot failed: {reply}")
                        with frame.open("rb") as ppm:
                            if ppm.read(len(header) + 6) != header + b"\0\0\0\0\x04\xad":
                                raise RuntimeError("LCD did not render the expected pixels")

                        # The QMP command refreshes before attempting to open
                        # the file. A missing parent keeps PPM encoding and
                        # file I/O out of the samples.
                        screenshot = str(root / "missing" / "frame.ppm")

                        def refresh():
                            reply = qmp(proc, "screendump", filename=screenshot)
                            if screenshot not in reply.get("error", {}).get("desc", ""):
                                raise RuntimeError(f"Unexpected screendump result: {reply}")

                        for _ in range(50):
                            refresh()
                        samples = []
                        for changed in (False, True):
                            times = []
                            for i in range(count):
                                if changed:
                                    writel(FB, 0xffff if i % 2 == 0 else 0)
                                start = time.perf_counter_ns()
                                refresh()
                                times.append(time.perf_counter_ns() - start)
                            samples.append(statistics.median(times) / 1000)
                        return samples
                finally:
                    if proc.poll() is None:
                        proc.terminate()
                        try:
                            proc.wait(timeout=15)
                        except subprocess.TimeoutExpired:
                            proc.kill()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--samples", type=int, default=300)
    args = parser.parse_args()
    if args.rounds < 1 or args.samples < 1:
        parser.error("--rounds and --samples must be positive")
    results = [[], []]
    for i in range(args.rounds):
        for n in ((0, 1) if i % 2 == 0 else (1, 0)):
            binary = (args.baseline, args.candidate)[n].resolve()
            results[n].append(measure(binary, args.samples))
        print(f"round {i + 1}: baseline {results[0][-1]}, "
              f"candidate {results[1][-1]} µs (unchanged, modified)")
    for label, series in zip(("baseline", "candidate"), results):
        unchanged, modified = map(statistics.median, zip(*series))
        print(f"{label}: unchanged {unchanged:.1f} µs, modified {modified:.1f} µs")


if __name__ == "__main__":
    main()
