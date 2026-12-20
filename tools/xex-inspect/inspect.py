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


def hexdump(va, size):
    off = va - base
    for row in range(0, size, 16):
        chunk = image[off + row:off + row + 16]
        text = "".join(chr(c) if 32 <= c < 127 else "." for c in chunk)
        print(f"{va + row:08X}: {text}")


hexdump(0x82057500, 0x100)
hexdump(0x82052F20, 0x60)
