"""Minimal Windows/Linux client for the Lucky Kernel binary protocol."""
import argparse
import socket
import struct
import sys
import time

FRAME = 1048576

def receive_exact(sock, size):
    result = bytearray()
    while len(result) < size:
        data = sock.recv(min(size-len(result), 65536))
        if not data:
            raise EOFError("server closed the connection")
        result.extend(data)
    return bytes(result)

def receive(sock):
    kind, size, sequence = struct.unpack("<III", receive_exact(sock, 12))
    if kind == 0x21:
        if size != FRAME:
            raise ValueError(f"invalid DATA size: {size}")
        return kind, sequence, receive_exact(sock, size)
    if kind not in (0x11, 0x12, 0x13, 0x31) or size != 4 or sequence:
        raise ValueError("invalid response header")
    return kind, 0, struct.unpack("<i", receive_exact(sock, 4))[0]

def command(sock, kind, payload=b""):
    sock.sendall(struct.pack("<III", kind, len(payload), 0) + payload)

def expect_ack(sock, kind):
    response = receive(sock)
    if response != (kind, 0, 0):
        raise ValueError(f"expected successful ACK {kind:#x}, got {response}")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=5000)
    parser.add_argument("--frames", type=int, default=10)
    parser.add_argument("--counter8", action="store_true", help="also validate every payload byte")
    args = parser.parse_args()
    if args.frames < 1:
        parser.error("--frames must be positive")
    truth = bytes(range(256)) * (FRAME//256) if args.counter8 else None
    with socket.create_connection((args.host, args.port), timeout=5) as sock:
        sock.settimeout(3)
        command(sock, 1, struct.pack("<II", 10000000, 0xff)); expect_ack(sock, 0x11)
        command(sock, 2); expect_ack(sock, 0x12)
        print("CONFIG_ACK=0 START_ACK=0", flush=True)
        begin = time.monotonic()
        failed = False
        frames = 0
        for sequence in range(args.frames):
            kind, actual, payload = receive(sock)
            if kind == 0x31:
                print(f"Capture ERROR={payload}", file=sys.stderr); failed = True; break
            if kind != 0x21 or actual != sequence % (2**32):
                print(f"Invalid DATA sequence/type at frame {sequence}", file=sys.stderr); failed = True; break
            if truth is not None and payload != truth:
                print(f"Payload mismatch at frame {sequence}", file=sys.stderr); failed = True; break
            frames += 1
        elapsed = time.monotonic()-begin
        print(f"DATA frames={frames} bytes={frames*FRAME} MB/s={frames*FRAME/max(elapsed,.001)/1e6:.3f}")
        command(sock, 3)
        sock.settimeout(None) # STOP_ACK has no absolute deadline in the agreed contract.
        print("Waiting for final STOP_ACK...", flush=True)
        while True:
            kind, _, payload = receive(sock)
            if kind == 0x13:
                print(f"STOP_ACK={payload}")
                return int(failed or payload != 0)
            if kind == 0x31:
                print(f"Capture ERROR={payload}", file=sys.stderr); failed = True
            elif kind != 0x21:
                raise ValueError(f"unexpected message during STOP: {kind:#x}")

if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("Disconnected; server continues device cleanup.", file=sys.stderr); sys.exit(130)
    except (OSError, ValueError, EOFError) as error:
        print(f"smoke_client: {error}", file=sys.stderr); sys.exit(1)
