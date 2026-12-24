"""Forca do ceu do Sky Overhaul (sky.cpp kSunIntensity, original 41.4; constante unica, 1 uso). forca_ceu.py valor arquivo.dll [...]"""
import sys,struct
v=float(sys.argv[1])
for f in sys.argv[2:]:
    d=bytearray(open(f,'rb').read());O=0xa8d50
    atual=struct.unpack_from('<f',d,O)[0];assert 5<atual<60 and struct.unpack_from('<I',d,0xbb67)[0]==0x100aa750,(f,atual)
    struct.pack_into('<f',d,O,v);open(f,'wb').write(d);print(f,'forca do ceu %.1f -> %.1f'%(atual,v))
