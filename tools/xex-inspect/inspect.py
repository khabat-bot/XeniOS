import struct
import sys

from Crypto.Cipher import AES

path = sys.argv[1]
data = open(path, "rb").read()
print("file size", len(data))

magic, module_flags, header_size, reserved, security_offset, header_count = struct.unpack_from(">6I", data, 0)
print(f"magic={magic:08X} flags={module_flags:08X} header_size={header_size:X} sec_off={security_offset:X} headers={header_count}")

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
print(f"image_size={image_size:X} load_address={load_address:08X} aes_key={aes_key.hex()}")
session_key = AES.new(RET, AES.MODE_ECB).decrypt(aes_key)
print("session_key", session_key.hex())

fmt_off = headers[0x000003FF]
info_size, enc, comp = struct.unpack_from(">IHH", data, fmt_off)
print(f"format off={fmt_off:X} info_size={info_size} enc={enc} comp={comp}")

if comp != 1:
    print("not basic compression")
    sys.exit(0)

block_count = (info_size - 8) // 8
blocks = [struct.unpack_from(">II", data, fmt_off + 8 + n * 8) for n in range(block_count)]
print("blocks", blocks[:8], "count", block_count)

payload_off = header_size
image = bytearray()
cipher = AES.new(session_key, AES.MODE_CBC, iv=bytes(16))
src = payload_off
for data_size, zero_size in blocks:
    chunk = data[src:src + (data_size & ~15)]
    image.extend(cipher.decrypt(chunk))
    image.extend(b"\x00" * zero_size)
    src += data_size

print("image built", len(image), "expected", image_size)
base = load_address

for name in (b"cg_fov\x00", b"cg_fovscale\x00", b"cg_fov", b"cg_fovscale"):
    start = 0
    found = []
    while True:
        i = image.find(name, start)
        if i < 0:
            break
        found.append(f"{base + i:08X}")
        start = i + 1
    print(name.decode(errors="replace"), "at", found[:12])

for needle in (b"fovscale", b"fovScale", b"cg_fov"):
    i = image.find(needle)
    print("first", needle, "at", f"{base + i:08X}" if i >= 0 else "none")

for needle in (b"cg_fov",):
    start = 0
    while True:
        i = image.find(needle, start)
        if i < 0:
            break
        s = i
        while s > 0 and 32 <= image[s - 1] < 127:
            s -= 1
        e = i + len(needle)
        while e < len(image) and 32 <= image[e] < 127:
            e += 1
        print(f"  string near {base + i:08X}: {image[s:e][:80]!r}")
        start = i + 1

# XEX page descriptors grouped into ranges.
sec = data[security_offset:security_offset + 0x184]
desc_count = struct.unpack_from(">I", sec, 0x180)[0]
print("page descriptors", desc_count)
pages = []
p = security_offset + 0x184
for i in range(desc_count):
    value = struct.unpack_from(">I", data, p)[0]
    info = value & 0xF
    count = value >> 4
    pages.append((info, count))
    p += 4 + 0x14
addr = base
last = None
for info, count in pages:
    if info != last:
        if last is not None:
            print(f"  type={last} {start:08X}-{addr:08X} pages={acc}")
        start = addr
        acc = 0
        last = info
    addr += count * 0x10000
    acc += count
if last is not None:
    print(f"  type={last} {start:08X}-{addr:08X} pages={acc}")

# PE sections from the image.
pe_off = struct.unpack_from("<I", image, 0x3C)[0]
if image[pe_off:pe_off + 4] == b"PE\x00\x00":
    machine, nsec, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", image, pe_off + 4)
    sec_off = pe_off + 24 + opt_size
    print("PE sections", nsec, "machine", hex(machine))
    for i in range(nsec):
        name = image[sec_off + i * 40:sec_off + i * 40 + 8].rstrip(b"\x00")
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", image, sec_off + i * 40 + 8)
        flags = struct.unpack_from("<I", image, sec_off + i * 40 + 36)[0]
        print(f"  {name.decode(errors='replace')} va={base + vaddr:08X} vsize={vsize:X} rsize={rsize:X} flags={flags:08X}")


# References (big-endian 32-bit) to the first cg_fov string.
cg = image.find(b"cg_fov\x00")
if cg >= 0:
    addr = base + cg
    pat = struct.pack(">I", addr)
    refs = []
    start = 0
    while True:
        i = image.find(pat, start)
        if i < 0:
            break
        refs.append(i)
        start = i + 1
    print(f"BE32 refs to cg_fov {addr:08X}:", [f"{base + i:08X}" for i in refs[:20]], "count", len(refs))
    for i in refs[:6]:
        p = (i - 16) & ~3
        words = []
        for k in range(0, 48, 4):
            w = struct.unpack_from(">I", image, p + k)[0]
            f = struct.unpack_from(">f", image, p + k)[0]
            note = ""
            if 0x82000000 <= w < 0x86000000:
                note = " PTR"
            elif abs(f) < 1e6 and f == f and f not in (0.0,):
                note = f" f={f:g}"
            words.append(f"{base + p + k:08X}:{w:08X}{note}")
        print("  around", f"{base + i:08X}", " ".join(words))

fovscale = image.find(b"cg_fovscale\x00")
if fovscale >= 0:
    addr = base + fovscale
    pat = struct.pack(">I", addr)
    refs = []
    start = 0
    while True:
        i = image.find(pat, start)
        if i < 0:
            break
        refs.append(i)
        start = i + 1
    print(f"BE32 refs to cg_fovscale {addr:08X}:", [f"{base + i:08X}" for i in refs[:20]], "count", len(refs))
    for i in refs[:6]:
        p = (i - 16) & ~3
        words = []
        for k in range(0, 48, 4):
            w = struct.unpack_from(">I", image, p + k)[0]
            f = struct.unpack_from(">f", image, p + k)[0]
            note = ""
            if 0x82000000 <= w < 0x86000000:
                note = " PTR"
            elif abs(f) < 1e6 and f == f and f not in (0.0,):
                note = f" f={f:g}"
            words.append(f"{base + p + k:08X}:{w:08X}{note}")
        print("  around", f"{base + i:08X}", " ".join(words))
