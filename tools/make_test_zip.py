"""Writes tests/data/sample.zip: a stored text file, a deflated PNG (16x32 strip) and a deflated JSON."""
import struct, zlib, zipfile, sys, os

def png(w, h, pixel):
    raw = b''.join(b'\x00' + b''.join(bytes(pixel(x, y)) for x in range(w)) for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))

out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'tests', 'data', 'sample.zip')
with zipfile.ZipFile(out, 'w') as z:
    z.writestr(zipfile.ZipInfo('hello.txt'), b'hello zip', compress_type=zipfile.ZIP_STORED)
    # Top frame red/green checker, bottom frame blue: the icon must come from the top square.
    img = png(16, 32, lambda x, y: (255, 0, 0, 255) if y < 16 and (x + y) % 2 == 0 else
              (0, 255, 0, 255) if y < 16 else (0, 0, 255, 255))
    z.writestr('assets/resource_packs/vanilla/textures/blocks/stone.png', img, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr('assets/resource_packs/vanilla/blocks.json',
               b'{ // comment\n "stone": {"textures": "stone"},\n "grass_block": {"textures": {"up": "grass_top", "side": "grass_side"}, "carried_textures": {"side": "grass_side_carried"}}\n}',
               compress_type=zipfile.ZIP_DEFLATED)
