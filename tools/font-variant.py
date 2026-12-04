# -*- coding: utf-8 -*-
import struct
import sys

USAGE = 'usage: python3 tools/font-variant.py <in.ttf> <out.ttf> <family> <style> <postscript> <weight>'


def checksum(data):
    padded = data + b'\0' * (-len(data) % 4)
    return sum(struct.unpack('>%dI' % (len(padded) // 4), padded)) & 0xFFFFFFFF


def name_table(family, style, postscript):
    full = family + ' ' + style
    names = [(1, full), (2, 'Regular'), (3, postscript), (4, full), (5, 'Version 1.0'), (6, postscript), (16, family), (17, style)]
    records = b''
    strings = b''
    for name_id, text in names:
        encoded = text.encode('utf-16-be')
        records += struct.pack('>6H', 3, 1, 0x409, name_id, len(encoded), len(strings))
        strings += encoded
    header = struct.pack('>3H', 0, len(names), 6 + len(records))
    return header + records + strings


def main():
    if len(sys.argv) != 7:
        sys.exit(USAGE)
    src, dst, family, style, postscript, weight = sys.argv[1:]
    font = open(src, 'rb').read()
    count = struct.unpack('>H', font[4:6])[0]
    tables = {}
    for i in range(count):
        tag, _, offset, length = struct.unpack('>4sIII', font[12 + 16 * i:28 + 16 * i])
        tables[tag] = bytearray(font[offset:offset + length])
    tables[b'name'] = bytearray(name_table(family, style, postscript))
    struct.pack_into('>H', tables[b'OS/2'], 4, int(weight))
    struct.pack_into('>I', tables[b'head'], 8, 0)
    tags = sorted(tables)
    offset = 12 + 16 * len(tags)
    directory = font[:12]
    body = b''
    for tag in tags:
        data = bytes(tables[tag])
        directory += struct.pack('>4sIII', tag, checksum(data), offset + len(body), len(data))
        body += data + b'\0' * (-len(data) % 4)
    out = bytearray(directory + body)
    head = 0
    for i, tag in enumerate(tags):
        if tag == b'head':
            head = struct.unpack('>I', out[12 + 16 * i + 8:12 + 16 * i + 12])[0]
    struct.pack_into('>I', out, head + 8, (0xB1B0AFBA - checksum(bytes(out))) & 0xFFFFFFFF)
    open(dst, 'wb').write(out)


main()
