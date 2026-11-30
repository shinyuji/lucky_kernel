#!/usr/bin/env python3
"""
Convert a Vivado .bit to the .bit.bin that xmutil / fpga_manager (ZynqMP) loads.
Same result as:  bootgen -arch zynqmp -image x.bif -process_bitstream bin

    python3 bit2bin.py logiccap.bit logiccap.bit.bin

What it does: drop the .bit header (fields a..d), keep the raw config data
(field 'e'), and swap the byte order of every 32-bit word.
Check: the output contains the sync word as 66 55 99 AA.
"""
import struct
import sys


def read_bit(path):
    with open(path, "rb") as f:
        d = f.read()
    # header: 2-byte len + magic, then 0x0001 'a' ...
    pos = 2 + struct.unpack(">H", d[0:2])[0]   # skip first field
    pos += 2                                   # 0x0001
    info = {}
    while pos < len(d):
        key = chr(d[pos]); pos += 1
        if key == "e":
            n = struct.unpack(">I", d[pos:pos + 4])[0]; pos += 4
            return info, d[pos:pos + n]
        n = struct.unpack(">H", d[pos:pos + 2])[0]; pos += 2
        info[key] = d[pos:pos + n].rstrip(b"\0").decode(errors="replace"); pos += n
    raise ValueError("no data field 'e' in .bit file")


def main():
    if len(sys.argv) != 3:
        print(__doc__); sys.exit(1)
    info, data = read_bit(sys.argv[1])
    if len(data) % 4:
        data += b"\xff" * (4 - len(data) % 4)
    out = bytearray(len(data))
    for i in range(0, len(data), 4):
        out[i:i + 4] = data[i:i + 4][::-1]
    with open(sys.argv[2], "wb") as f:
        f.write(out)
    print(f"design : {info.get('a', '?')}")
    print(f"part   : {info.get('b', '?')}")
    print(f"date   : {info.get('c', '?')} {info.get('d', '?')}")
    print(f"wrote  : {sys.argv[2]} ({len(out)} bytes)")
    ok = bytes.fromhex("665599AA") in out[:4096]
    print("sync word 665599AA:", "found (OK)" if ok else "NOT FOUND - check input")
    sys.exit(0 if ok else 2)


if __name__ == "__main__":
    main()
