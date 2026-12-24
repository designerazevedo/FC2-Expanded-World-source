"""Menos chuva: troca duas tabelas da SkyOverhaul.dll instalada (familias do tempo e forca das celulas). Simulado em Lab/clima/sim3.cpp: 29% -> 10% do tempo."""
import struct
F=lambda a:struct.pack('<%df'%len(a),*a)
V=((35,55,65),(10,5,0),(25,10,2),(8,5,1),(5,15,30));N=((55,63,66),(10,5,0),(8,4,1),(5,3,1),(5,15,30))
T=lambda t:b''.join(struct.pack('<i',k)+F(r) for k,r in enumerate(t))
def muda(d):
    for a,b in((T(V),T(N)),(F((1,.2,.5,.5,.3)),F((.35,.07,.2,.3,.1)))):
        assert d.count(a)==1 and len(a)==len(b);d=d.replace(a,b)
    return d
if __name__=='__main__':
    a=open('Lab/v06/visual/plugins/SkyOverhaul.dll','rb').read();b=muda(a);open('Lab/proxima/clima/SkyOverhaul.dll','wb').write(b);print('bytes trocados',sum(x!=y for x,y in zip(a,b)),len(a)==len(b))
