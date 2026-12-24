"""Gera a camada Lab/v06/visual: luz nova de personagens e materiais, nitidez, ceu (Sky Overhaul) e plugin da imagem."""
import shutil,struct,binascii,re,collections
from multiprocessing import Pool
from psolib import *
import luz,materiais,halo
D_=RAIZ/'Lab/v06/visual';S_=RAIZ/'Lab/v06/visual_shaders';B=RAIZ/'Lab/baixados/sky_overhaul';C0=RAIZ/'Lab/visual/common'
TIPOS=['skin','cloth','hair',*materiais.FAM,'halo']
OLHOS={l.split('\t')[0].split('\\')[-1] for l in (RAIZ/'Lab/visual/labels.tsv').read_text(encoding='utf-8').splitlines() if ', EYES' in l.split('\t')[2] or ' EYES,' in l.split('\t')[2]}
def um(a):
    t,f,h=a;p=OBJ/h/f
    if not p.exists():return t,None,0,0
    cab,bc,par=abrir(p);s=desmontar(bc)
    n,_=luz.transformar(s,t,par,crc) if t in('skin','cloth','hair') else materiais.transformar(s,'olho' if f in OLHOS else t)
    if t in materiais.FAM:
        if not n and t in materiais.RELEVO and max([int(x) for x in re.findall(r'\bc(\d+)\b',s)]+[0])<210:n=s
        if n:
            n0=n;n,_r=materiais.relevo(n,t)
            if n0 is s and not _r:n=None
            if n and t=='mesh_vehicle':n,_v=materiais.verniz(n)
    if not n:return t,None,0,0
    nb=montar(n);o=S_/h/f;o.parent.mkdir(parents=True,exist_ok=True);o.write_bytes(cab+nb)
    return t,f,binascii.crc32(bc)&0xffffffff,binascii.crc32(nb)&0xffffffff
def trocar(s,a,b,n=1):
    assert s.count(a)==n,(a,s.count(a));return s.replace(a,b)
if __name__=='__main__':
    shutil.rmtree(D_,ignore_errors=True);shutil.rmtree(S_,ignore_errors=True)   # S_: modo.py grava no shadersobj.dat
    shutil.copytree(B/'mods',D_/'mods')
    T=[(t,f,h) for t in('skin','cloth','hair') for f,h,_ in lista(t)]+[(t,f,h) for t in materiais.FAM for f,h,_ in materiais.lista(t,RAIZ)]
    novo={};c=collections.Counter();tipo={}
    with Pool(12) as p:
        for t,f,a,b in p.imap_unordered(um,T,64):
            if f:c[t]+=1;assert novo.setdefault(a,b)==b;tipo[a]=TIPOS.index(t)
    grade={}
    for f,h,cab,a,b in halo.todos():
        o=S_/h/f;o.parent.mkdir(parents=True,exist_ok=True);o.write_bytes(cab+b)
        x,y=binascii.crc32(a)&0xffffffff,binascii.crc32(b)&0xffffffff;novo[x]=y;tipo[x]=TIPOS.index('halo');c['halo']+=1
        if f[13:21] in halo.FINAL:grade[x]=y
    print('shaders',sum(c.values()),dict(c))
    # lista para o imagem.dll contar no fcse.log o que o jogo usa: crc, tipo (+100 = original que devia ter sido trocado)
    L=sorted({y:tipo[x] for x,y in novo.items()}.items())+[(x,100+tipo[x]) for x in novo]
    (RAIZ/'Game/bin/plugins/imagem_crc.bin').write_bytes(b''.join(struct.pack('<II',*q) for q in sorted(L)))
    # Sky Overhaul reconhece os materiais pelo CRC do shader (superficies molhadas): ensinar os novos
    inc=(RAIZ/'Sources/farcry-sdk-main/mods/sky-overhaul/src/engine/shine_registers.inc').read_text()
    rows=[(int(a,16),bytes(int(x) for x in b.split(','))) for a,b in re.findall(r'\{0x([0-9A-Fa-f]{8})u, \{([^}]*)\}',inc)]
    d=bytearray((B/'plugins/SkyOverhaul.dll').read_bytes());n=len(rows);q=lambda r:struct.pack('<I17s3x',*r);tab=b''.join(map(q,rows))
    assert n==18524 and d.count(tab)==1
    k=d.index(tab);troc=sum(a in novo for a,_ in rows);rn=sorted((novo.get(a,a),r) for a,r in rows)
    assert len({a for a,_ in rn})==n;d[k:k+len(tab)]=b''.join(map(q,rn))
    for x,y in grade.items():                     # os passes finais, que o ceu reconhece para a cor
        a=struct.pack('<III',x,3,73);assert d.count(a)==1,hex(x);d[d.index(a):d.index(a)+4]=struct.pack('<I',y)
    (D_/'plugins').mkdir();(D_/'plugins/SkyOverhaul.dll').write_bytes(__import__('clima').muda(d));print('reconhecidos pelo ceu:',troc,'de',n)
    shutil.copy2(RAIZ/'Lab/imagem/imagem.dll',D_/'plugins/imagem.dll')
    # vista mais longe: a neblina fechava em 500 m ao meio-dia e o terreno ja e desenhado ate 1000 m
    for w in(1,2):
        for a in (D_/f'mods/worlds/world{w}/generated/world{w}.managers.fcb').glob('*.xml'):
            s=a.read_bytes().decode('utf-8');k=0
            for nome,fi,ff in(('Clear',1.5,1.6),('Desert',1.5,1.6),('Default',1.5,1.6),('Jungle',1.3,1.3)):
                i=s.index(f'>Default.{nome}.Fog<')
                for curva,f in(('curveStart',fi),('curveEnd',ff)):
                    x=s.index(f'<object type="{curva}">',i);y=s.index('<object type="curve',x+10);assert y-i<200000
                    def mul(m):
                        global mk;mk+=1;return m[1]+f'{float(m[2])*f:g}'+m[3]
                    mk=0;b=re.sub(r'(<value name="Value" type="Vector4">\s*<x>[^<]*</x>\s*<y>)([^<]*)(</y>)',mul,s[x:y])
                    assert mk==int(re.search(r'hidNumKnots" type="UInt32">(\d+)',b)[1]),(nome,curva,mk);s=s[:x]+b+s[y:];k+=mk
            a.write_bytes(s.encode('utf-8'));print('neblina mundo',w,k,'pontos')
    # nitidez: sombras 4096, textura maxima sempre carregada, filtro anisotropico 16x
    E=D_/'mods/engine';(E/'settings').mkdir(parents=True);(E/'shaders').mkdir()
    s=(C0/'engine/settings/defaultrenderconfig.xml').read_bytes().decode('utf-8')
    s=trocar(s,'ShadowMapSize="2048"','ShadowMapSize="4096"',2)
    m=re.search(r'<TextureResolution>.*?</TextureResolution>',s,re.S);l=re.search(r'<quality id="ultrahigh"[^>]*>',m[0])[0]
    s=s.replace(m[0],m[0].replace(l,trocar(l,'AlwaysMip0Loading="0"','AlwaysMip0Loading="1"')))
    m=re.search(r'<Geometry>.*?</Geometry>',s,re.S);l=re.search(r'<quality id="ultrahigh".*?>',m[0],re.S)[0]
    s=s.replace(m[0],m[0].replace(l,trocar(l,'KillLodScale="1.0"','KillLodScale="0.8"')))     # objetos somem mais longe
    s=s.replace('MaxDecalCount="200"','MaxDecalCount="1000"').replace('MaxDecalCountPerType="50"','MaxDecalCountPerType="400"')   # marcas de sangue ficam
    s=s.replace('SpotDepthBias="0.001"','SpotDepthBias="0.003"')  # lanterna: com 0.001 a roupa fazia sombra em si mesma (triangulos)
    (E/'settings/defaultrenderconfig.xml').write_bytes(s.encode('utf-8'))
    s=(C0/'engine/shaders/samplerstates.xml').read_bytes().decode('utf-8');v=s.count('maxanisotropy="8"')
    (E/'shaders/samplerstates.xml').write_bytes(s.replace('maxanisotropy="8"','maxanisotropy="16"').encode('utf-8'));print('filtros 16x',v)
    import marca_frente;marca_frente.fazer(S_)
