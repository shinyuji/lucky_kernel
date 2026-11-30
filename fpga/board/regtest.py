#!/usr/bin/env python3
"""
logiccap_ip register test without the kernel driver (uses /dev/mem).
Run on the KR260 after `xmutil loadapp logiccap`:

    sudo python3 regtest.py            # base 0xA0000000
    sudo python3 regtest.py 0xA0000000

Checks IP_ID / ABI / CHUNK_BYTES, SCRATCH read-write, then a short START/STOP
with counter8 to see STATE and CHUNKS_SENT move. Without DMA running, the
IP fills both banks and goes to ERROR (overrun) - that is expected here.
"""
import mmap, os, struct, sys, time

BASE = int(sys.argv[1], 0) if len(sys.argv) > 1 else 0xA0000000
REGS = dict(IP_ID=0x000, ABI=0x004, CAPS=0x008, ACLK_HZ=0x00C, CHUNK_BYTES=0x010,
            CONTROL=0x014, SAMPLE_DIV=0x018, CHANNEL_MASK=0x01C, SRC_SEL=0x020,
            STATE=0x024, ERR_FLAGS=0x028, IRQ_STATUS=0x02C, IRQ_ENABLE=0x030,
            CHUNKS_SENT=0x034, SCRATCH=0x048)
STATE_NAMES = ["IDLE", "INIT", "FILL", "RUN", "STOPPING", "ERROR", "?", "?"]

fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
mm = mmap.mmap(fd, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=BASE)

def rd(name):
    return struct.unpack("<I", mm[REGS[name]:REGS[name] + 4])[0]

def wr(name, val):
    mm[REGS[name]:REGS[name] + 4] = struct.pack("<I", val & 0xFFFFFFFF)

ok = True
def expect(name, val):
    global ok
    v = rd(name)
    flag = "OK " if v == val else "BAD"
    if v != val:
        ok = False
    print(f"  [{flag}] {name:12s} = 0x{v:08X}  (expect 0x{val:08X})")

print(f"logiccap_ip @ 0x{BASE:08X}")
expect("IP_ID", 0x4C4B4C41)
expect("ABI", 0x00020000)
expect("CHUNK_BYTES", 65536)
print(f"  ACLK_HZ = {rd('ACLK_HZ')}")

wr("SCRATCH", 0x12345678); expect("SCRATCH", 0x12345678)
wr("SCRATCH", 0xA5A5A5A5); expect("SCRATCH", 0xA5A5A5A5)

print("START (counter8, 10 MHz) for 50 ms without DMA ...")
wr("CONTROL", 0x2)
wr("ERR_FLAGS", 0x7); wr("IRQ_STATUS", 0x1)
wr("SAMPLE_DIV", 10); wr("CHANNEL_MASK", 0xFF); wr("SRC_SEL", 1)
wr("CONTROL", 0x1)
for i in range(5):
    time.sleep(0.01)
    s = rd("STATE")
    print(f"  t={10*(i+1):3d} ms  STATE={STATE_NAMES[s & 7]:8s} banks(full)={(s >> 10) & 3:02b}"
          f"  ERR_FLAGS=0x{rd('ERR_FLAGS'):X}  CHUNKS_SENT={rd('CHUNKS_SENT')}")
wr("CONTROL", 0x2)
time.sleep(0.001)
s = rd("STATE") & 7
print(f"  after STOP: STATE={STATE_NAMES[s]}")
ok = ok and s == 0
wr("ERR_FLAGS", 0x7); wr("IRQ_STATUS", 0x1); wr("SRC_SEL", 0)

print("RESULT:", "PASS" if ok else "FAIL")
mm.close(); os.close(fd)
