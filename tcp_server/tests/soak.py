"""Optional sustained 10MHz transport test: python3 soak.py SERVER [SECONDS]."""
import json
import sys
import time
import integration as tcp

duration = float(sys.argv[1]) if len(sys.argv) > 1 else 60.0
truth = bytes(range(256)) * (tcp.FRAME // 256)
with tcp.RunningServer() as server:
    sock = server.connect()
    tcp.configure(sock)
    tcp.start(sock)
    before = time.monotonic()
    frames = 0
    while time.monotonic() - before < duration:
        kind, sequence, payload = tcp.message(sock)
        if kind != 0x21 or sequence != frames % (2**32) or payload != truth:
            raise AssertionError(f"transport mismatch at frame {frames}: type={kind:#x}, seq={sequence}")
        frames += 1
    elapsed = time.monotonic() - before
    tcp.stop(sock)
    summary = server.summary()
    if summary != (2, 1):
        raise AssertionError(f"unexpected STOP/verdict count: {summary}")
    throughput = frames * tcp.FRAME / elapsed / 1_000_000
    if throughput < 9:
        raise AssertionError(f"nominal 10MB/s stream ran at {throughput:.3f}MB/s")
    print(json.dumps({"seconds": round(elapsed, 3), "frames": frames,
                      "bytes": frames*tcp.FRAME, "MB_per_second": round(throughput, 3),
                      "sequence_errors": 0, "payload_errors": 0,
                      "stop_calls_including_initial": summary[0], "verdict_reads": summary[1]}, indent=2))
