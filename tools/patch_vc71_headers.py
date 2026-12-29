"""Copy the Visual C++ Toolkit 2003 headers and make them compile with clang.

The game's C++ library is from 2003; objects that cross into the game DLL must
have its layout, so the host is built with its headers. They may not be
redistributed. clang rejects two expressions in them, which this script changes
in the copy.

usage: patch_vc71_headers.py <toolkit include folder> <output folder>
"""
import os
import re
import shutil
import sys

CHANGES = {
    # a literal 1 is ambiguous between two overloads
    'string': (r'(_Str\.append\()1,', r'\1(size_t)1,'),
    # a dependent type name needs "typename"
    'xstring': (r'\((basic_string<_Elem, _Traits, _Alloc>::size_type)\)\(-1\)', r'(typename \1)(-1)'),
}


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1:]
    shutil.rmtree(dst, ignore_errors=True)
    shutil.copytree(src, dst)
    for name, (old, new) in CHANGES.items():
        path = os.path.join(dst, name)
        os.chmod(path, 0o666)
        with open(path, encoding='latin-1', newline='') as f:
            text, count = re.subn(old, new, f.read())
        if count != 1:
            sys.exit('%s: expected one place to change, found %d. Is this the Toolkit 2003?' % (path, count))
        with open(path, 'w', encoding='latin-1', newline='') as f:
            f.write(text)


main()
