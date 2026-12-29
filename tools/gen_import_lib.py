"""Write a .def file with the names a DLL exports, for making an import library.

usage: gen_import_lib.py <dll> <output .def>
"""
import os
import struct
import sys


def exports(data):
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    sections, opt = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    if struct.unpack_from('<H', data, pe + 24)[0] != 0x10B:
        sys.exit('not a 32-bit DLL')
    table = pe + 24 + opt

    def at(rva):
        for i in range(sections):
            size, start, raw, offset = struct.unpack_from('<IIII', data, table + 40 * i + 8)
            if start <= rva < start + max(size, raw):
                return rva - start + offset
        sys.exit('bad address in the DLL')

    def name(rva):
        a = at(rva)
        return data[a:data.index(b'\0', a)].decode('ascii')

    directory = at(struct.unpack_from('<I', data, pe + 24 + 96)[0])
    count = struct.unpack_from('<I', data, directory + 24)[0]
    names = at(struct.unpack_from('<I', data, directory + 32)[0])
    return [name(struct.unpack_from('<I', data, names + 4 * i)[0]) for i in range(count)]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], 'rb') as f:
        found = exports(f.read())
    with open(sys.argv[2], 'w', newline='\n') as f:
        f.write('LIBRARY %s\nEXPORTS\n' % os.path.splitext(os.path.basename(sys.argv[1]))[0])
        f.writelines('  %s\n' % n for n in found)


main()
