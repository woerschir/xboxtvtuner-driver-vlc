#!/usr/bin/env python3
"""Calcola e scrive il campo CheckSum dell'header PE (algoritmo di
CheckSumMappedFile / imagehlp): somma a 16 bit con riporto + lunghezza file."""
import struct, sys

def main(path):
    data = bytearray(open(path, 'rb').read())
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    if data[pe:pe+4] != b'PE\0\0':
        sys.exit('non e\' un file PE')
    off = pe + 4 + 20 + 64          # OptionalHeader.CheckSum
    struct.pack_into('<I', data, off, 0)
    s = 0
    n = len(data)
    padded = data + (b'\0' if n % 2 else b'')
    for (w,) in struct.iter_unpack('<H', padded):
        s += w
        s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    s = (s + n) & 0xFFFFFFFF
    struct.pack_into('<I', data, off, s)
    open(path, 'wb').write(data)
    print('CheckSum PE = 0x%08X' % s)

if __name__ == '__main__':
    main(sys.argv[1])
