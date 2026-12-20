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
        138: "adde", 200: "subfc", 202: "subfe", 954: "extsb",
        922: "extsh", 986: "extsw", 26: "cntlzw"}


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
        return f"{name} r{rd},r{ra},r{rb}"
    return f"{OPS.get(op, 'op' + str(op))} r{rd},r{ra},{simm:X}"


def dump(start_va, count):
    off = start_va - base
    for k in range(count):
        w = struct.unpack_from(">I", image, off + k * 4)[0]
        print(f"{start_va + k * 4:08X}: {w:08X} {dis(w, start_va + k * 4)}")


def hexdump(va, size):
    off = va - base
    for row in range(0, size, 16):
        chunk = image[off + row:off + row + 16]
        text = "".join(chr(c) if 32 <= c < 127 else "." for c in chunk)
        print(f"{va + row:08X}: {chunk.hex()} {text}")


load_ops = {32, 33, 34, 35, 40, 41, 42, 43, 48, 49, 50, 51}
store_ops = {36, 37, 38, 39, 44, 45, 46, 47, 52, 53, 54, 55}
code_start = base + 0x0D0000
code_end = min(code_start + 0x3A0EBC, base + len(image))
print(f"base {base:08X} image_size {len(image):X}")

hexdump(0x82052F20, 0x80)
hexdump(0x82057530, 0xA0)

# Code references to the cg_fov dvar handles and the viewangles strings.
RANGES = [(0x844C9C00, 0x844C9C10), (0x844C8270, 0x844C8288),
          (0x82057558, 0x82057568), (0x820575A0, 0x820575C8)]
hi = {}
refs = []
for va in range(code_start, code_end - 4, 4):
    w = struct.unpack_from(">I", image, va - base)[0]
    op = w >> 26
    rd = (w >> 21) & 31
    ra = (w >> 16) & 31
    imm = w & 0xFFFF
    simm = imm - 0x10000 if imm & 0x8000 else imm
    if op == 15 and ra == 0:
        hi[rd] = (imm << 16) & 0xFFFFFFFF
        continue
    if op == 24 and ra in hi:
        val = hi[ra] | imm
        for lo, hi_bound in RANGES:
            if lo <= val <= hi_bound:
                refs.append((va, val))
        hi[rd] = val
        continue
    if op == 25 and ra in hi:
        hi[rd] = hi[ra] | (imm << 16)
        continue
    if op == 14 and ra in hi:
        val = (hi[ra] + simm) & 0xFFFFFFFF
        for lo, hi_bound in RANGES:
            if lo <= val <= hi_bound:
                refs.append((va, val))
        hi[rd] = val
        continue
    if (op in load_ops or op in store_ops) and ra in hi:
        val = (hi[ra] + simm) & 0xFFFFFFFF
        for lo, hi_bound in RANGES:
            if lo <= val <= hi_bound:
                refs.append((va, val))
        if op in load_ops:
            hi.pop(rd, None)
        continue
    if op in (16, 18, 19):
        continue
    hi.pop(rd, None)

print(f"refs {len(refs)}")
seen = []
for va, target in refs:
    if any(abs(va - v) < 0x80 for v in seen):
        continue
    seen.append(va)
    print(f"--- ref {va:08X} -> {target:08X} ---")
    dump(va - 0x50, 44)
    if len(seen) >= 8:
        break

# Float accesses to pointer+offset patterns: track addis+addi sums per register
# and report any total offset near 0xEAE8/0xEAEC, or static float addresses
# that appear near code also touching the cg_fov dvar handle.
recent = {}
hits = []
for va in range(code_start, code_end - 4, 4):
    w = struct.unpack_from(">I", image, va - base)[0]
    op = w >> 26
    rd = (w >> 21) & 31
    ra = (w >> 16) & 31
    imm = w & 0xFFFF
    simm = imm - 0x10000 if imm & 0x8000 else imm
    if op == 15:
        recent[rd] = (va, simm << 16, 0)
    elif op == 14 and ra in recent:
        start, total, _ = recent[ra]
        if va - start <= 0x18:
            recent[rd] = (start, total + simm, 0)
    elif op in load_ops or op in store_ops:
        if ra in recent:
            start, total, _ = recent[ra]
            if va - start <= 0x18:
                full = (total + simm) & 0xFFFFFFFF
                if 0xEA00 <= full <= 0xEB80 or 0xE000 <= full <= 0xF000:
                    hits.append((va, full, op))
print(f"offset_hits {len(hits)}")
seen = []
for va, total, op in hits:
    if any(abs(va - v) < 0x30 for v in seen):
        continue
    seen.append(va)
    print(f"--- offset {va:08X} total {total:X} op {OPS.get(op)} ---")
    dump(va - 0x40, 30)
    if len(seen) >= 6:
        break
