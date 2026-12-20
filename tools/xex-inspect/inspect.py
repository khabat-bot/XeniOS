import struct
import sys

from Crypto.Cipher import AES

path = sys.argv[1]
focus = int(sys.argv[2], 16) if len(sys.argv) > 2 else None

data = open(path, "rb").read()
magic, module_flags, header_size, reserved, security_offset, header_count = struct.unpack_from(">6I", data, 0)
headers = {}
for i in range(header_count):
    key, value = struct.unpack_from(">II", data, 0x18 + i * 8)
    headers[key] = value

RET = bytes.fromhex("20B185A59D28FDC340583FBB0896BF91")
security = data[security_offset:security_offset + 0x184]
load_address = struct.unpack_from(">I", security, 0x110)[0]
if 0x00010201 in headers:
    load_address = headers[0x00010201]
session_key = AES.new(RET, AES.MODE_ECB).decrypt(security[0x150:0x160])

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

OPS = {
    14: "addi", 15: "addis", 16: "bc", 18: "b", 19: "bclr", 20: "rlwimi",
    21: "rlwinm", 23: "rlwnm", 24: "ori", 25: "oris", 26: "xori",
    27: "xoris", 28: "andi.", 29: "andis.", 31: "op31", 32: "lwz",
    33: "lwzu", 34: "lbz", 35: "lbzu", 36: "stw", 37: "stwu", 38: "stb",
    39: "stbu", 40: "lhz", 41: "lhzu", 42: "lha", 43: "lhau", 44: "sth",
    45: "sthu", 46: "lmw", 47: "stmw", 48: "lfs", 49: "lfsu", 50: "lfd",
    51: "lfdu", 52: "stfs", 53: "stfsu", 54: "stfd", 55: "stfdu", 63: "op63",
}
XO63 = {18: "fdiv", 20: "fsub", 21: "fadd", 24: "fres", 25: "fmul",
        26: "frsqrte", 28: "fmsub", 29: "fmadd", 30: "fnmsub", 31: "fnmadd",
        12: "frsp", 14: "fctiw", 15: "fctiwz", 0: "fcmpu", 32: "fcmpo"}
XO31 = {23: "lwzx", 87: "lbzx", 119: "lbzux", 151: "stwx", 215: "stbx",
        279: "lhzx", 343: "lhax", 407: "sthx", 266: "lwzux", 24: "slw",
        28: "and", 60: "andc", 124: "nor", 284: "eqv", 316: "xor", 412: "orc",
        444: "or", 476: "nand", 0: "cmp", 32: "cmpl", 4: "tw", 459: "divwu",
        491: "divw", 235: "mullw", 266: "add", 40: "subf", 10: "addc",
        138: "adde", 200: "subfc", 202: "subfe", 444: "or", 954: "extsb",
        922: "extsh", 986: "extsw", 26: "cntlzw", 922: "extsh"}

def dis(w, at):
    op = w >> 26
    rd = (w >> 21) & 31
    ra = (w >> 16) & 31
    imm = w & 0xFFFF
    simm = imm - 0x10000 if imm & 0x8000 else imm
    if op == 18:
        li = w & 0x03FFFFFC
        li = li - 0x04000000 if li & 0x02000000 else li
        lk = "l" if w & 1 else ""
        return f"b{lk} {at + li:08X}"
    if op == 63:
        frd = (w >> 21) & 31
        fra = (w >> 16) & 31
        frb = (w >> 11) & 31
        frc = (w >> 6) & 31
        xo = (w >> 1) & 0x1F
        return f"{XO63.get(xo, 'fop' + str(xo))} f{frd},f{fra},f{frb},f{frc}"
    if op == 31:
        xo = (w >> 1) & 0x3FF
        rb = (w >> 11) & 31
        name = XO31.get(xo, "op31_" + hex(xo))
        if xo in (23, 87, 151, 279, 343, 407, 119, 215, 266):
            return f"{name} r{rd},r{ra},r{rb}"
        if xo in (28, 60, 124, 284, 316, 412, 444, 476):
            return f"{name} r{ra},r{rd},r{rb}"
        if xo in (24, 235, 491, 266, 40, 10, 138, 200, 202, 459):
            return f"{name} r{rd},r{ra},r{rb}"
        return f"{name} r{rd},r{ra},r{rb}"
    return f"{OPS.get(op, 'op' + str(op))} r{rd},r{ra},{simm:X}"

def dump(start_va, count):
    off = start_va - base
    for k in range(count):
        w = struct.unpack_from(">I", image, off + k * 4)[0]
        print(f"{start_va + k * 4:08X}: {w:08X} {dis(w, start_va + k * 4)}")

if focus:
    dump(focus - 0x40, 160)
    sys.exit(0)

load_store_ops = {32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45,
                  48, 49, 50, 51, 52, 53, 54, 55}
wanted_imms = {0xEAEC, 0xEAE8, 0xEAF0, 0xEAE4}
matches = []
code_start = base + 0x0D0000
code_end = code_start + 0x3A0EBC
for va in range(code_start, min(code_end, base + len(image)) - 4, 4):
    off = va - base
    w = struct.unpack_from(">I", image, off)[0]
    op = w >> 26
    imm = w & 0xFFFF
    if imm in wanted_imms and op in load_store_ops:
        matches.append(va)
print(f"field offset matches: {len(matches)}")
clusters = []
for va in matches:
    if any(abs(va - c) < 0x40 for c in clusters):
        continue
    clusters.append(va)
print("clusters:", " ".join(f"{c:08X}" for c in clusters[:80]))
for va in clusters[:6]:
    print(f"--- around {va:08X} ---")
    dump(va - 0x30, 40)

# Find code referring to the camera block (TU7 0x824DE840 -> TU0 guess
# 0x8249E840) or the mousehook pointer variable (TU7 0x849355D4 -> TU0 guess
# 0x848F55D4). Build addis + addi/load/store pairs.
RANGES = [(0x8249E700, 0x8249E980), (0x848F5400, 0x848F5800)]
refs = []
for va in range(code_start, min(code_end, base + len(image)) - 4, 4):
    off = va - base
    w = struct.unpack_from(">I", image, off)[0]
    op = w >> 26
    if op != 15:
        continue
    rd = (w >> 21) & 31
    ra = (w >> 16) & 31
    imm = w & 0xFFFF
    if ra != 0:
        continue
    base_val = (imm << 16) & 0xFFFFFFFF
    if base_val < 0x82000000 or base_val > 0x85000000:
        continue
    for k in range(1, 10):
        w2 = struct.unpack_from(">I", image, off + k * 4)[0]
        op2 = w2 >> 26
        rd2 = (w2 >> 21) & 31
        ra2 = (w2 >> 16) & 31
        imm2 = w2 & 0xFFFF
        if ra2 != rd or (op2 not in (14, 24) and op2 not in load_store_ops):
            continue
        simm = imm2 - 0x10000 if imm2 & 0x8000 else imm2
        if op2 == 24:
            target = base_val | imm2
        else:
            target = (base_val + simm) & 0xFFFFFFFF
        for lo, hi in RANGES:
            if lo <= target <= hi:
                refs.append((va + k * 4, target))
                break
print(f"data block refs: {len(refs)}")
for va, target in refs[:40]:
    print(f"ref {va:08X} -> {target:08X}")
seen = []
for va, target in refs:
    if any(abs(va - v) < 0x60 for v in seen):
        continue
    seen.append(va)
    print(f"--- ref {va:08X} -> {target:08X} ---")
    dump(va - 0x30, 32)
    if len(seen) >= 8:
        break
