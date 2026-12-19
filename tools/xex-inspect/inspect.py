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
