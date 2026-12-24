"""Trovao so de tempestades perto: na SkyOverhaul.dll, a comparacao do Rumble (lightning.cpp: metres > kHeard, 15 km)
passa a ler a constante 4000.0f que ja existe na .rdata. A constante 15000 continua (o ceu usa: kOzoneWidth).
trovao.py arquivo.dll [arquivo.dll ...]  (aplica no lugar; ja aplicado = nada muda)"""
import sys,struct,re
OFF=0x8a39;NOVO=4000.0
for f in sys.argv[1:]:
    d=bytearray(open(f,'rb').read())
    pe=struct.unpack_from('<I',d,0x3c)[0];ib=struct.unpack_from('<I',d,pe+0x34)[0];n=struct.unpack_from('<H',d,pe+6)[0];so=pe+0x18+struct.unpack_from('<H',d,pe+0x14)[0]
    S=[struct.unpack_from('<8sIIII',d,so+40*k) for k in range(n)]
    def A(o):return next(ib+va+o-ro for nm,vs,va,rs,ro in S if ro<=o<ro+rs)
    def unico(v):m=[x.start() for x in re.finditer(re.escape(struct.pack('<f',v)),d)];assert len(m)==1,(f,v,len(m));return A(m[0])
    velho,novo=unico(15000.0),unico(NOVO)
    assert d[OFF-3:OFF-1]==b'\x0f\x2f',(f,'nao e o comiss esperado',d[OFF-4:OFF+6].hex())
    atual=struct.unpack_from('<I',d,OFF)[0]
    if atual==novo:print(f,'ja aplicado');continue
    assert atual==velho,(f,'operando inesperado',hex(atual))
    struct.pack_into('<I',d,OFF,novo);open(f,'wb').write(d);print(f,'trovao ate %.0f m'%NOVO)
