"""The phone page gzip-compressed for the firmware (Phase 4.4, docs/PHASE4_4-PLAN.md item 3; main/CMakeLists.txt).

  python -I gzip_page.py IN OUT

Level 9, mtime 0 and no file name in the header, so the output depends only on IN (and the zlib build). Standard
library only.
"""
import gzip
import sys


def main():
    if len(sys.argv) != 3:
        print('usage: gzip_page.py IN OUT', file=sys.stderr)
        return 2
    with open(sys.argv[1], 'rb') as f:
        data = f.read()
    gz = gzip.compress(data, compresslevel=9, mtime=0)
    if gzip.decompress(gz) != data:
        print('gzip_page.py: the compressed page does not decompress to the page', file=sys.stderr)
        return 1
    with open(sys.argv[2], 'wb') as f:
        f.write(gz)
    return 0


if __name__ == '__main__':
    sys.exit(main())
