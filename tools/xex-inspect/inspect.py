import struct
import sys

from Crypto.Cipher import AES

path = sys.argv[1]
data = open(path, "rb").read()

magic, module_flags, header_size, reserved, security_offset, header_count = struct.unpack_from(">6I", data, 0)
headers = {}
for i in range(header_count):
    key, value = struct.unpack_from(">II", data, 0x18 + i * 8)
    headers[key] = value

RET = bytes.fromhex("20B185A59D28FDC340583FBB0896BF91")
security = data[security_offset:security_offset + 0x184]
image_size = struct.unpack_from(">I", security, 4)[0]
load_address = struct.unpack_from(">I", security, 0x110)[0]
if 0x00010201 in headers:
    load_address = headers[0x00010201]
aes_key = security[0x150:0x160]
session_key = AES.new(RET, AES.MODE_ECB).decrypt(aes_key)

fmt_off = headers[0x000003FF]
info_size, enc, comp = struct.unpack_from(">IHH", data, fmt_off)
block_count = (info_size - 8) // 8
blocks = [struct.unpack_from(">II", data, fmt_off + 8 + n * 8) for n in range(block_count)]

image = bytearray()
cipher = AES.new(session_key, AES.MODE_CBC, iv=bytes(16))
src = header_size
for data_size, zero_size in blocks:
    image.extend(cipher.decrypt(data[src:src + (data_size & ~15)]))
    image.extend(b"\x00" * zero_size)
    src += data_size

base = load_address
print(f"base={base:08X} image={len(image):X}")

for needle in (b"cg_fov\x00", b"cg_fovScale\x00", b"cg_fovMin\x00"):
    start = 0
    found = []
    while True:
        i = image.find(needle, start)
        if i < 0:
            break
        found.append(base + i)
        start = i + 1
    print(needle[:-1].decode(), "at", [f"{a:08X}" for a in found[:8]])

pe_off = struct.unpack_from("<I", image, 0x3C)[0]
machine, nsec, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", image, pe_off + 4)
sec_off = pe_off + 24 + opt_size
text_ranges = []
print("PE sections", nsec)
for i in range(nsec):
    name = image[sec_off + i * 40:sec_off + i * 40 + 8].rstrip(b"\x00")
    vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", image, sec_off + i * 40 + 8)
    flags = struct.unpack_from("<I", image, sec_off + i * 40 + 36)[0]
    print(f"  {name.decode(errors='replace')} va={base + vaddr:08X} vsize={vsize:X} rsize={rsize:X} flags={flags:08X}")
    if b"text" in name or name == b"BINK":
        text_ranges.append((vaddr, vaddr + rsize))

OPS = {15: "addis", 14: "addi", 24: "ori", 32: "lwz", 36: "stw", 38: "lbz", 40: "lhz", 44: "sth", 18: "li", 16: "bc", 10: "cmpli", 11: "cmpi", 3: "twi", 31: None}

def disasm(at, count):
    out = []
    for off in range(at, at + count * 4, 4):
        w = struct.unpack_from(">I", image, off)[0]
        op = w >> 26
        rd = (w >> 21) & 31
        ra = (w >> 16) & 31
        imm = w & 0xFFFF
        simm = imm - 0x10000 if imm & 0x8000 else imm
        if op == 31:
            xo = (w >> 1) & 0x3FF
            text = f"op31 xo={xo:X} r{rd},r{ra},r{(w >> 11) & 31}"
        else:
            text = f"{OPS.get(op, str(op))} r{rd},r{ra},{simm:X}"
        out.append(f"{base + off:08X} {w:08X} {text}")
    return " | ".join(out)

for target_name in (b"cg_fov\x00", b"cg_fovScale\x00", b"cg_fovMin\x00"):
    i = image.find(target_name)
    if i < 0:
        continue
    target = base + i
    hi = (target >> 16) & 0xFFFF
    lo = target & 0xFFFF
    print(f"refs to {target_name[:-1].decode()} {target:08X}:")
    shown = 0
    for vaddr, end in text_ranges:
        for off in range(vaddr, min(end, len(image)) - 40, 4):
            w = struct.unpack_from(">I", image, off)[0]
            if (w >> 26) == 15 and (w & 0xFFFF) == hi:
                hit = -1
                for k in range(0, 8):
                    p = off + k * 4
                    w2 = struct.unpack_from(">I", image, p)[0]
                    if (w2 >> 26) in (14, 24) and (w2 & 0xFFFF) == lo:
                        hit = k
                        break
                if hit >= 0:
                    print("  at", f"{base + off:08X}")
                    print("   ", disasm(off - 8, 14))
                    shown += 1
            if shown >= 3:
                break
        if shown >= 3:
            break
