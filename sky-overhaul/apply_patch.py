"""Applies skyoverhaul-1.7.0-expanded-world.patch to the official SkyOverhaul.dll 1.7.0 and checks both hashes.
usage: python apply_patch.py <official SkyOverhaul.dll> <output.dll>"""
import sys,hashlib
from pathlib import Path
src=Path(sys.argv[1]).read_bytes();lines=(Path(__file__).with_name('skyoverhaul-1.7.0-expanded-world.patch')).read_text().split('\n')
import re;want_in,want_out=re.findall('md5 ([0-9a-f]{32})',lines[0])
assert hashlib.md5(src).hexdigest()==want_in,'this is not the official SkyOverhaul.dll 1.7.0'
d=bytearray(src)
for l in lines[2:]:
    if not l:continue
    o,old,new=l.split();o=int(o,16);old=bytes.fromhex(old);new=bytes.fromhex(new)
    assert d[o:o+len(old)]==old,hex(o);d[o:o+len(new)]=new
assert hashlib.md5(d).hexdigest()==want_out;Path(sys.argv[2]).write_bytes(d);print('ok',want_out)
