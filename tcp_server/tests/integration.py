"""Real TCP integration tests; standard library only, no FPGA required."""
import os
import re
import selectors
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest

SERVER = os.path.abspath(sys.argv.pop(1))
FRAME = 1048576

def packet(kind, payload=b"", sequence=0):
    return struct.pack("<III", kind, len(payload), sequence) + payload

def receive_exact(sock, size):
    parts = bytearray()
    while len(parts) < size:
        data = sock.recv(min(size-len(parts), 65536))
        if not data:
            raise EOFError("TCP connection closed")
        parts.extend(data)
    return bytes(parts)

def message(sock):
    kind, size, sequence = struct.unpack("<III", receive_exact(sock, 12))
    if kind == 0x21:
        if size != FRAME:
            raise AssertionError(f"DATA length {size}")
    elif size != 4 or sequence != 0:
        raise AssertionError(f"invalid result frame {kind=}, {size=}, {sequence=}")
    payload = receive_exact(sock, size)
    return kind, sequence, payload if kind == 0x21 else struct.unpack("<i", payload)[0]

def ack(sock, kind, expected=0):
    msg = message(sock)
    if msg != (kind, 0, expected):
        raise AssertionError(f"expected {kind:#x}/{expected}, got {msg[0]:#x}/{msg[1:2]}/{str(msg[2])[:50]}")

def configure(sock, rate=10000000, mask=0xff, expected=0):
    sock.sendall(packet(1, struct.pack("<II", rate, mask)))
    ack(sock, 0x11, expected)

def start(sock, expected=0):
    sock.sendall(packet(2)); ack(sock, 0x12, expected)

def stop(sock, expected=0, send=True):
    if send:
        sock.sendall(packet(3))
    received = []
    for _ in range(20):
        msg = message(sock)
        if msg[0] == 0x13:
            if msg[2] != expected:
                raise AssertionError(f"STOP_ACK {msg[2]}, expected {expected}")
            return received
        if msg[0] not in (0x21, 0x31):
            raise AssertionError(f"unexpected packet while stopping: {msg[0]:#x}")
        received.append(msg)
    raise AssertionError("STOP_ACK not received")

class RunningServer:
    def __init__(self, *options):
        self.options = options
        self.logfile = tempfile.TemporaryFile()
        self.proc = None
        self.sockets = []
    def __enter__(self):
        self.proc = subprocess.Popen([SERVER, "--mock", "--bind", "127.0.0.1", "--port", "0", *self.options],
                                     stdout=subprocess.PIPE, stderr=self.logfile)
        with selectors.DefaultSelector() as selector:
            selector.register(self.proc.stdout, selectors.EVENT_READ)
            if not selector.select(5):
                self.proc.kill(); self.proc.wait()
                raise AssertionError("server did not announce its port")
        line = self.proc.stdout.readline().decode().strip()
        match = re.fullmatch(r"LISTEN 127\.0\.0\.1 (\d+) mock", line)
        if not match:
            raise AssertionError(f"startup failed: {line!r}\n{self.logs()}")
        self.port = int(match[1])
        return self
    def connect(self, receive_buffer=None):
        sock = socket.socket()
        if receive_buffer:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, receive_buffer)
        sock.settimeout(5)
        sock.connect(("127.0.0.1", self.port))
        self.sockets.append(sock)
        return sock
    def logs(self):
        # pread does not move the shared file offset used by the server's stderr.
        return os.pread(self.logfile.fileno(), 1000000, 0).decode(errors="replace")
    def wait_log(self, text, timeout=6):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if text in self.logs():
                return
            time.sleep(.01)
        raise AssertionError(f"missing log: {text}\n{self.logs()}")
    def finish(self):
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill(); self.proc.wait()
                raise AssertionError(f"server failed to stop\n{self.logs()}")
        if self.proc.returncode != 0:
            raise AssertionError(f"server exit {self.proc.returncode}\n{self.logs()}")
    def summary(self):
        self.finish()
        match = re.search(r"DEVICE_SUMMARY stop_calls=(\d+) verdict_calls=(\d+)", self.logs())
        if not match:
            raise AssertionError(self.logs())
        return tuple(map(int, match.groups()))
    def __exit__(self, typ, value, traceback):
        try:
            self.finish()
        finally:
            for sock in self.sockets:
                sock.close()
            self.proc.stdout.close()
            self.logfile.close()

class Integration(unittest.TestCase):
    def test_01_counter_and_ten_restarts(self):
        truth = bytes(range(256)) * (FRAME // 256)
        with RunningServer("--mock-chunk", "65537") as server:
            sock = server.connect()
            for _ in range(10):
                configure(sock); start(sock)
                for seq in range(2):
                    kind, actual, payload = message(sock)
                    self.assertEqual((kind, actual), (0x21, seq))
                    self.assertEqual(payload, truth)
                stop(sock)
                sock.settimeout(.025)
                with self.assertRaises(socket.timeout): sock.recv(1)
                sock.settimeout(5)
            self.assertEqual(server.summary(), (11, 10))

    def test_02_fragmented_commands_and_invalid_config(self):
        with RunningServer() as server:
            sock = server.connect()
            for byte in packet(1, struct.pack("<II", 10000000, 0xff)):
                sock.sendall(bytes([byte]))
            ack(sock, 0x11)
            start(sock); stop(sock)
            configure(sock, rate=100000000, expected=-1)
            start(sock, expected=-2)
            configure(sock, mask=1, expected=-1)
            configure(sock); start(sock); stop(sock)

    def test_03_rejected_pipelining_does_not_complete_pending_command(self):
        with RunningServer("--mock-control-delay-ms", "100") as server:
            sock = server.connect()
            config = packet(1, struct.pack("<II", 10000000, 0xff))
            sock.sendall(config + config + packet(2))
            replies = [message(sock) for _ in range(3)]
            self.assertCountEqual(replies, [(0x11, 0, 0), (0x11, 0, -2), (0x12, 0, -2)])
            start(sock); stop(sock)

    def test_04_stop_during_config(self):
        with RunningServer("--mock-control-delay-ms", "200") as server:
            sock = server.connect()
            sock.sendall(packet(1, struct.pack("<II", 10000000, 0xff)) + packet(3))
            kind, _, result = message(sock)
            self.assertEqual(kind, 0x11); self.assertIn(result, (0, -2))
            ack(sock, 0x13)
            self.assertEqual(server.summary(), (2, 0))

    def test_05_stop_during_start(self):
        with RunningServer("--mock-control-delay-ms", "200") as server:
            sock = server.connect(); configure(sock)
            sock.sendall(packet(2) + packet(3))
            kind, _, result = message(sock)
            self.assertEqual(kind, 0x12); self.assertIn(result, (0, -2))
            ack(sock, 0x13)
            self.assertEqual(server.summary(), (2, int(result == 0)))

    def test_06_capture_error_and_late_duplicate_stop(self):
        for error, expected in (("overrun", -5), ("io", -3)):
            with self.subTest(error=error), RunningServer("--mock-error-after", "1", "--mock-error", error) as server:
                sock = server.connect(); configure(sock); start(sock)
                self.assertEqual(message(sock)[0], 0x21)
                ack(sock, 0x31, expected)
                server.wait_log("STOP_DONE")
                sock.sendall(packet(3) + packet(3))
                ack(sock, 0x13)
                sock.settimeout(.05)
                with self.assertRaises(socket.timeout): sock.recv(1)
                self.assertEqual(server.summary(), (2, 1))

    def test_07_stop_retry_and_failure_quarantine(self):
        for fault, expected, calls, verdicts in (("timeout-once", 0, 3, 1), ("timeout-always", -6, 3, 0), ("io", -4, 2, 0)):
            with self.subTest(fault=fault), RunningServer("--mock-stop-error", fault) as server:
                sock = server.connect(); configure(sock); start(sock)
                self.assertEqual(message(sock)[0], 0x21)
                self.assertFalse(any(msg[0] == 0x31 for msg in stop(sock, expected)))
                if expected:
                    configure(sock, expected=-2); start(sock, expected=-2)
                self.assertEqual(server.summary(), (calls, verdicts))

    def test_08_start_failure_cleanup_has_no_verdict(self):
        for fault, stop_fault, expected, calls in (("io", None, -3, 2), ("busy", None, -2, 1),
                ("invalid", None, -2, 1), ("nodev", None, -3, 1),
                ("io", "io", -4, 2), ("io", "timeout-once", -3, 3), ("io", "timeout-always", -6, 3)):
            options = ["--mock-start-error", fault]
            if stop_fault: options += ["--mock-stop-error", stop_fault]
            with self.subTest(fault=fault, stop=stop_fault), RunningServer(*options) as server:
                sock = server.connect(); configure(sock); start(sock, expected)
                self.assertEqual(server.summary(), (calls, 0))

    def test_09_invalid_headers_close_connection(self):
        for header in (struct.pack("<III", 0x99, 0, 0), struct.pack("<III", 1, 0xffffffff, 0), packet(2, sequence=1)):
            with self.subTest(header=header), RunningServer() as server:
                sock = server.connect(); sock.sendall(header)
                try: self.assertEqual(sock.recv(1), b"")
                except ConnectionResetError: pass

    def test_10_disconnect_cleanup_then_reconnect(self):
        with RunningServer() as server:
            sock = server.connect(); configure(sock); start(sock)
            self.assertEqual(message(sock)[0], 0x21); sock.close()
            server.wait_log("STOP_DONE"); time.sleep(.12)
            next_sock = server.connect(); configure(next_sock); start(next_sock)
            self.assertEqual(message(next_sock)[:2], (0x21, 0)); stop(next_sock)
            self.assertEqual(server.summary(), (3, 2))

    def test_11_second_client_is_rejected(self):
        with RunningServer() as server:
            first = server.connect(); configure(first)
            second = server.connect()
            try: self.assertEqual(second.recv(1), b"")
            except ConnectionResetError: pass
            start(first); stop(first)

    def test_12_slow_receiver_overrun_finishes_current_frame(self):
        with RunningServer("--mock-interval-us", "20000", "--send-buffer", "4096") as server:
            sock = server.connect(receive_buffer=65536); configure(sock); start(sock)
            header = struct.unpack("<III", receive_exact(sock, 12))
            self.assertEqual(header, (0x21, FRAME, 0))
            server.wait_log("STOP_DONE") # Stop reading until all four buffers have filled.
            sock.sendall(packet(3))
            payload = receive_exact(sock, FRAME)
            self.assertEqual(payload[:256], bytes(range(256)))
            trailing = stop(sock, send=False)
            self.assertTrue(any(msg == (0x31, 0, -5) for msg in trailing))
            self.assertFalse(any(msg[0] == 0x21 for msg in trailing))
            self.assertEqual(server.summary(), (2, 1))

    def test_13_send_timeout_keeps_device_cleanup(self):
        with RunningServer("--send-buffer", "4096") as server:
            sock = server.connect(receive_buffer=4096); configure(sock); start(sock)
            self.assertEqual(struct.unpack("<III", receive_exact(sock, 12))[0], 0x21)
            server.wait_log("SEND_TIMEOUT", 7)
            self.assertEqual(server.summary(), (2, 1))

    def test_14_stop_wait_exceeds_three_seconds(self):
        with RunningServer("--mock-stop-delay-ms", "3300") as server:
            sock = server.connect(); configure(sock); start(sock)
            self.assertEqual(message(sock)[0], 0x21)
            before = time.monotonic(); stop(sock)
            self.assertGreater(time.monotonic()-before, 3.1)
            self.assertEqual(server.summary(), (2, 1))

    def test_15_sequence_wrap(self):
        with RunningServer("--mock-sequence-start", "4294967294") as server:
            sock = server.connect(); configure(sock); start(sock)
            for expected in (0xfffffffe, 0xffffffff, 0): self.assertEqual(message(sock)[:2], (0x21, expected))
            stop(sock)

    def test_16_protocol_pattern_is_contiguous(self):
        with RunningServer("--pattern", "protocols", "--mock-chunk", "1021") as server:
            sock = server.connect(); configure(sock); start(sock)
            first, second = message(sock)[2], message(sock)[2]
            period = first[:20000]
            self.assertEqual(first, (period * ((FRAME+19999)//20000))[:FRAME])
            offset = FRAME % 20000
            self.assertEqual(second, (period * ((FRAME+offset+19999)//20000))[offset:offset+FRAME])
            stop(sock)

    def test_17_real_backend_absent_device_fails_before_listen(self):
        result = subprocess.run([SERVER, "--device", "--device-path", "/dev/lucky_kernel_missing_test_device"],
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 1)
        self.assertNotIn(b"LISTEN", result.stdout)
        self.assertIn(b"Startup failed before listen", result.stderr)

    def test_18_shutdown_while_running(self):
        with RunningServer() as server:
            sock = server.connect(); configure(sock); start(sock)
            self.assertEqual(message(sock)[0], 0x21)
            self.assertEqual(server.summary(), (2, 1))

    def test_19_stop_while_control_call_is_already_executing(self):
        for operation in (1, 2):
            with self.subTest(operation=operation), RunningServer("--mock-control-delay-ms", "200") as server:
                sock = server.connect()
                if operation == 2: configure(sock)
                payload = struct.pack("<II", 10000000, 0xff) if operation == 1 else b""
                sock.sendall(packet(operation, payload))
                server.wait_log(f"CONTROL_BEGIN type={operation}")
                sock.sendall(packet(3))
                ack(sock, operation+0x10)
                ack(sock, 0x13)
                self.assertEqual(server.summary(), (2, int(operation == 2)))

    def test_20_public_smoke_client(self):
        client = os.path.join(os.path.dirname(__file__), "..", "tools", "smoke_client.py")
        with RunningServer() as server:
            result = subprocess.run([sys.executable, client, "--host", "127.0.0.1", "--port", str(server.port),
                                     "--frames", "3", "--counter8"], capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            self.assertIn(b"STOP_ACK=0", result.stdout)
            self.assertEqual(server.summary(), (2, 1))

if __name__ == "__main__":
    unittest.main(verbosity=2)
