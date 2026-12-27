# make.py OUTDIR FONTDIR: PDFs that try one thing each (locked ones, broken ones, all kinds of
# colours, pictures, fonts and shadings), for the fuzzer, and to compare with another program.
import sys,zlib,struct,io,hashlib,os
from PIL import Image
out,fonts=sys.argv[1:3]
class P:
    def __init__(s): s.o=[]
    def add(s,b,stream=None):
        if isinstance(b,str): b=b.encode('latin-1')
        s.o.append((b,stream)); return len(s.o)
    def put(s,i,b): s.o[i-1]=(b.encode('latin-1') if isinstance(b,str) else b,None)
    def save(s,name,root,packed=False,extra='',crypt=None,brk=False):
        d=b'%PDF-1.7\n%\xe2\xe3\xcf\xd3\n'; at=[]
        pack=[]
        for i,(b,st) in enumerate(s.o):
            n=i+1
            if packed and st is None and n!=getattr(s,'enc',0): pack.append((n,b)); at.append(None); continue
            at.append(len(d)); d+=b'%d 0 obj\n'%n
            if st is not None:
                if crypt: st=crypt(n,st)
                b=b.rstrip(); assert b.endswith(b'>>'); b=b[:-2]+b' /Length %d>>'%len(st)
                d+=b+b'\nstream\n'+st+b'\nendstream'
            else: d+=b
            d+=b'\nendobj\n'
        if not packed:
            x=len(d); d+=b'xref\n0 %d\n0000000000 65535 f \n'%(len(at)+1)
            for a in at: d+=b'%010d 00000 n \n'%(a+(37 if brk else 0))
            d+=b'trailer\n<</Size %d/Root %d 0 R %s>>\nstartxref\n%d\n%%%%EOF\n'%(len(at)+1,root,extra.encode('latin-1'),x+(99 if brk else 0))
        else:
            n=len(at)+1; head=b'';body=b''
            for k,b in pack: head+=b'%d %d '%(k,len(body)); body+=b+b' '
            z=zlib.compress(head+body); a=len(d)
            if crypt: z=crypt(n,z)
            d+=b'%d 0 obj\n<</Type/ObjStm/N %d/First %d/Filter/FlateDecode/Length %d>>\nstream\n'%(n,len(pack),len(head),len(z))+z+b'\nendstream\nendobj\n'
            rows=[(0,0,65535)]; pi={k:i for i,(k,_) in enumerate(pack)}
            for i,q in enumerate(at): rows.append((2,n,pi[i+1]) if q is None else (1,q,0))
            rows.append((1,a,0)); x=len(d); rows.append((1,x,0))
            raw=[struct.pack('>BIH',*r) for r in rows]; prev=bytes(7); pr=b''
            for r in raw: pr+=b'\x02'+bytes((q-w)&255 for q,w in zip(r,prev)); prev=r
            z=zlib.compress(pr)
            d+=b'%d 0 obj\n<</Type/XRef/Size %d/W[1 4 2]/Root %d 0 R/Filter/FlateDecode/DecodeParms<</Predictor 12/Columns 7>>%s/Length %d>>\nstream\n'%(n+1,n+2,root,extra.encode('latin-1'),len(z))+z+b'\nendstream\nendobj\nstartxref\n%d\n%%%%EOF\n'%x
        open(os.path.join(out,name),'wb').write(d)
def page(name,content,res='',box='0 0 400 300',setup=None,more='',**k):
    p=P(); r=setup(p) if setup else ''
    c=p.add('<<>>',content if isinstance(content,bytes) else content.encode('latin-1')); pg=p.add(''); ps=p.add('<</Type/Pages/Count 1/Kids[%d 0 R]>>'%pg)
    p.put(pg,'<</Type/Page/Parent %d 0 R/MediaBox[%s]/Contents %d 0 R/Resources<<%s%s>>%s>>'%(ps,box,c,res,r or '',more))
    root=p.add('<</Type/Catalog/Pages %d 0 R>>'%ps); p.save(name,root,**k)
F14='/Font<</A<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>/B<</Type/Font/Subtype/Type1/BaseFont/Times-BoldItalic/Encoding/WinAnsiEncoding>>/C<</Type/Font/Subtype/Type1/BaseFont/Courier>>/D<</Type/Font/Subtype/Type1/BaseFont/Symbol>>/E<</Type/Font/Subtype/Type1/BaseFont/ZapfDingbats>>>>'
page('text14.pdf','BT /A 24 Tf 20 260 Td (Helvetica: \\344\\366\\374 AVA) Tj /B 24 Tf 0 -30 Td (Times bold italic) Tj /C 18 Tf 0 -30 Td (Courier (text) here) Tj /D 20 Tf 0 -30 Td (abgdS) Tj /E 20 Tf 0 -30 Td (abc4!) Tj /A 14 Tf 3 Tc 0 -25 Td (spaced) Tj 0 Tc 10 Tw 0 -20 Td (word word word) Tj 0 Tw 60 Tz 0 -20 Td (narrow text) Tj 100 Tz 5 Ts (up) Tj 0 Ts [(T) 120 (J) -500 (kern)] TJ ET',F14)
page('modes.pdf','BT /A 60 Tf 1 0 0 rg 0 0 1 RG 2 w 20 220 Td 0 Tr (F) Tj 1 Tr (S) Tj 2 Tr (B) Tj 3 Tr (I) Tj ET q BT 7 Tr /A 90 Tf 20 100 Td (Clip) Tj ET 0 1 0 rg 0 90 400 40 re f 1 0 1 rg 0 130 400 60 re f Q 0.5 g BT /A 20 Tf .9 .4 -.4 .9 250 40 Tm (turned) Tj ET',F14)
page('lines.pdf','10 w 0 J 0 j 20 20 m 80 120 l 140 20 l S 1 J 1 j 160 20 m 220 120 l 280 20 l S 2 J 2 j 300 20 m 340 120 l 380 20 l S 0 J 0 j 1 M 20 160 m 60 200 l 100 160 l s 10 M 3 w [12 6] 0 d 120 160 100 60 re S [1 8] 0 d 1 J 240 160 m 300 260 360 100 390 200 c S [] 0 d 0 w 20 230 m 380 290 l S 0.3 w 20 240 m 380 300 l S 1 0 0 RG 4 0 0 1 0 0 cm 4 w 10 250 m 10 290 l 30 290 l S')
page('fills.pdf','1 .5 0 rg 100 250 m 160 80 l 20 190 l 180 190 l 40 80 l h f 0 .5 1 rg 300 250 m 360 80 l 220 190 l 380 190 l 240 80 l h f* q 20 10 100 50 re W n .2 g 0 0 200 200 re f Q 0 0 0 1 k 150 10 40 40 re f 1 0 0 0 k 190 10 40 40 re f 0 1 0 0 k 230 10 40 40 re f 0 0 1 0 k 270 10 40 40 re f .5 .2 .8 .1 k 310 10 40 40 re f 1 1 0 0 k 350 10 40 40 re f')
def grads(p):
    g=p.add('<</ShadingType 4/ColorSpace/DeviceRGB/BitsPerCoordinate 16/BitsPerComponent 8/BitsPerFlag 8/Decode[0 400 0 300 0 1 0 1 0 1]>>',b''.join(struct.pack('>BHHBBB',f,int(x/400*65535),int(y/300*65535),*c) for f,x,y,c in [(0,20,20,(255,0,0)),(0,120,20,(0,255,0)),(0,70,100,(0,0,255)),(1,170,100,(255,255,0))]))
    def pt(x,y): return struct.pack('>HH',int(x/400*65535),int(y/300*65535))
    co=[(220,20),(210,50),(230,80),(220,110),(260,130),(300,90),(340,110),(350,80),(330,50),(340,20),(300,0),(260,40)]
    h=p.add('<</ShadingType 6/ColorSpace/DeviceRGB/BitsPerCoordinate 16/BitsPerComponent 8/BitsPerFlag 8/Decode[0 400 0 300 0 1 0 1 0 1]>>',b'\0'+b''.join(pt(*c) for c in co)+bytes([255,0,0, 0,255,0, 0,0,255, 255,255,0]))
    f4=p.add('<</FunctionType 4/Domain[0 1 0 1]/Range[0 1 0 1 0 1]>>',b'{ 2 copy mul 3 1 roll 360 mul sin 2 div 0.5 add exch dup 0.5 gt { pop 1 } { 2 mul } ifelse }')
    return '/Shading<</A<</ShadingType 2/ColorSpace/DeviceRGB/Coords[20 200 180 250]/Function<</FunctionType 3/Domain[0 1]/Bounds[.3 .6]/Encode[0 1 1 0 0 1]/Functions[<</FunctionType 2/Domain[0 1]/N 1/C0[1 0 0]/C1[1 1 0]>><</FunctionType 2/Domain[0 1]/N 2/C0[0 0 1]/C1[1 1 0]>><</FunctionType 2/Domain[0 1]/N 1/C0[0 0 1]/C1[0 1 1]>>]>>/Extend[false true]>>/B<</ShadingType 3/ColorSpace/DeviceRGB/Coords[250 220 10 330 220 50]/Function<</FunctionType 2/Domain[0 1]/N 1/C0[1 1 1]/C1[.5 0 .5]>>/Extend[true false]>>/C %d 0 R/D %d 0 R/E<</ShadingType 1/ColorSpace/DeviceRGB/Matrix[60 0 0 40 150 130]/Function %d 0 R>>>>'%(g,h,f4)
page('shade.pdf','q 10 180 180 110 re W n /A sh Q q 200 150 200 140 re W n /B sh Q /C sh /D sh /E sh',setup=grads)
def tiles(p):
    a=p.add('<</PatternType 1/PaintType 1/TilingType 1/BBox[0 0 20 20]/XStep 20/YStep 20/Resources<<>>>>',b'1 0 0 rg 0 0 10 10 re f 0 0 1 rg 10 10 10 10 re f')
    b=p.add('<</PatternType 1/PaintType 2/TilingType 1/BBox[0 0 10 10]/XStep 12/YStep 12/Matrix[.7 .7 -.7 .7 0 0]/Resources<<>>>>',b'1 1 5 8 re f')
    return '/Pattern<</A %d 0 R/B %d 0 R>>/ColorSpace<</U[/Pattern/DeviceRGB]>>'%(a,b)
page('tiles.pdf','/Pattern cs /A scn 20 20 160 200 re f /U cs 0 .6 .2 /B scn 200 20 180 200 re f /U CS 1 .4 0 /B SCN 20 w 40 260 m 360 260 l S',setup=tiles)
def trans(p):
    g=p.add('<</Type/XObject/Subtype/Form/BBox[0 0 400 300]/Group<</S/Transparency/CS/DeviceRGB>>/Resources<<>>>>',b'1 0 0 rg 20 20 60 60 re f 0 1 0 rg 50 50 60 60 re f')
    m=p.add('<</Type/XObject/Subtype/Form/BBox[0 0 400 300]/Group<</S/Transparency/CS/DeviceGray>>/Resources<</Shading<</S<</ShadingType 2/ColorSpace/DeviceGray/Coords[150 0 380 0]/Function<</FunctionType 2/Domain[0 1]/N 1/C0[0]/C1[1]>>/Extend[true true]>>>>>>>>',b'/S sh')
    names='Multiply Screen Overlay Darken Lighten ColorDodge ColorBurn HardLight SoftLight Difference Exclusion Hue Saturation Color Luminosity'.split()
    return '/XObject<</G %d 0 R>>/ExtGState<</H<</ca .5/CA .5>>/M<</SMask<</S/Luminosity/G %d 0 R>>>>/N<</SMask/None>>%s>>'%(g,m,''.join('/B%d<</BM/%s>>'%(i,n) for i,n in enumerate(names)))
page('trans.pdf','.8 g 0 40 400 20 re f q /H gs /G Do Q q /M gs 0 0 1 rg 150 20 230 100 re f Q '+' '.join('q 1 0 0 1 %d %d cm .9 .6 .2 rg 0 0 40 40 re f /B%d gs .3 .5 .9 rg 15 15 40 40 re f Q'%(5+i%6*66,230-i//6*50,i) for i in range(15)),setup=trans)
im=Image.new('RGB',(64,48)); im.putdata([((x*4)&255,(y*5)&255,((x^y)*8)&255) for y in range(48) for x in range(64)])
def jpg(i,**k): b=io.BytesIO(); i.save(b,'JPEG',**k); return b.getvalue()
def pics(p):
    raw=im.tobytes(); pred=b''.join(b'\x01'+bytes((raw[y*192+x]-(raw[y*192+x-3] if x>=3 else 0))&255 for x in range(192)) for y in range(48))
    L=[p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceRGB/Filter/FlateDecode>>',zlib.compress(raw)),
     p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceRGB/Filter/FlateDecode/DecodeParms<</Predictor 15/Colors 3/Columns 64>>>>',zlib.compress(pred)),
     p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceRGB/Filter/DCTDecode>>',jpg(im,quality=90)),
     p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceGray/Filter/DCTDecode>>',jpg(im.convert('L'),quality=90)),
     p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceCMYK/Filter/DCTDecode/Decode[1 0 1 0 1 0 1 0]>>',jpg(im.convert('CMYK'),quality=90)),
     p.add('<</Subtype/Image/Width 8/Height 8/BitsPerComponent 1/ImageMask true>>',bytes([0x81,0x42,0x24,0x18,0x18,0x24,0x42,0x81])),
     p.add('<</Subtype/Image/Width 4/Height 4/BitsPerComponent 2/ColorSpace[/Indexed/DeviceRGB 3<ff000000ff000000ffffff00>]>>',bytes([0x1b,0x6c,0xb1,0xc6])),
    ]
    sm=p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceGray>>',bytes((x*4) for y in range(48) for x in range(64)))
    L.append(p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceRGB/Filter/FlateDecode/SMask %d 0 R>>'%sm,zlib.compress(raw)))
    L.append(p.add('<</Subtype/Image/Width 64/Height 48/BitsPerComponent 8/ColorSpace/DeviceRGB/Mask[0 128 0 255 0 255]>>',raw))
    big=Image.new('1',(600,200),1)
    from PIL import ImageDraw,ImageFont
    ImageDraw.Draw(big).text((10,40),'Fax group 4',font=ImageFont.truetype(fonts+'/liberationsans-bold.ttf',90),fill=0)
    b=io.BytesIO(); big.save(b,'TIFF',compression='group4'); t=Image.open(io.BytesIO(b.getvalue())); tg=t.tag_v2; fx=b''.join(b.getvalue()[o:o+n] for o,n in zip(tg[273],tg[279]))
    rows=tg.get(278,200)
    if len(tg[273])==1: L.append(p.add('<</Subtype/Image/Width 600/Height 200/BitsPerComponent 1/ColorSpace/DeviceGray/Filter/CCITTFaxDecode/DecodeParms<</K -1/Columns 600/Rows 200/BlackIs1 %s>>>>'%('true' if tg[262]==1 else 'false'),fx))
    else: print('fax in strips',len(tg[273]))
    return '/XObject<<%s>>'%''.join('/I%d %d 0 R'%(i,n) for i,n in enumerate(L))
page('pics.pdf','.9 g 0 0 400 300 re f 0 .5 0 rg '+' '.join('q 90 0 0 65 %d %d cm /I%d Do Q'%(5+i%4*98,225-i//4*75,i) for i in range(9))+' q 180 0 0 60 110 75 cm /I9 Do Q q 60 30 -30 40 330 10 cm /I0 Do Q q 60 0 0 60 10 5 cm BI /W 4 /H 4 /BPC 8 /CS /G /F /AHx ID 004080c0 4080c0ff 80c0ff00 c0ff0040> EI Q q 1 0 0 rg BT ET 80 5 20 20 re f Q',setup=pics)
def tt(p):
    d=open(fonts+'/liberationserif-regular.ttf','rb').read(); f=p.add('<</Length1 %d/Filter/FlateDecode>>'%len(d),zlib.compress(d))
    from fontTools.ttLib import TTFont
    t=TTFont(io.BytesIO(d)); cm=t.getBestCmap(); u=t['head'].unitsPerEm; hm=t['hmtx']
    w=' '.join(str(round(hm[cm.get(c,'.notdef')][0]*1000/u)) for c in range(32,127))
    ds=p.add('<</Type/FontDescriptor/FontName/LS/Flags 32/FontBBox[0 -200 1000 900]/ItalicAngle 0/Ascent 900/Descent -200/CapHeight 700/StemV 80/FontFile2 %d 0 R>>'%f)
    a=p.add('<</Type/Font/Subtype/TrueType/BaseFont/LS/FirstChar 32/LastChar 126/Widths[%s]/Encoding/WinAnsiEncoding/FontDescriptor %d 0 R>>'%(w,ds))
    gl=[t.getGlyphID(cm[ord(c)]) for c in 'Ωmegaж']; cw=' '.join('%d[%d]'%(g,round(hm[t.getGlyphName(g)][0]*1000/u)) for g in gl)
    cd=p.add('<</Type/Font/Subtype/CIDFontType2/BaseFont/LS/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)/Supplement 0>>/DW 500/W[%s]/CIDToGIDMap/Identity/FontDescriptor %d 0 R>>'%(cw,ds))
    tu=p.add('<<>>',b'/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /X def 1 begincodespacerange <0000> <ffff> endcodespacerange %d beginbfchar\n'%len(gl)+b''.join(b'<%04x> <%04x>\n'%(g,ord(c)) for g,c in zip(gl,'Ωmegaж'))+b'endbfchar endcmap end end')
    b=p.add('<</Type/Font/Subtype/Type0/BaseFont/LS/Encoding/Identity-H/DescendantFonts[%d 0 R]/ToUnicode %d 0 R>>'%(cd,tu))
    global gids; gids=''.join('%04x'%g for g in gl)
    e=p.add('<<>>',b'1000 0 0 0 750 750 d1 0 0 750 750 re f'); g=p.add('<<>>',b'1000 0 0 0 750 750 d1 0 0 m 375 750 l 750 0 l f')
    c=p.add('<</Type/Font/Subtype/Type3/FontBBox[0 0 750 750]/FontMatrix[.001 0 0 .001 0 0]/CharProcs<</sq %d 0 R/tr %d 0 R>>/Encoding<</Differences[97/sq/tr]>>/FirstChar 97/LastChar 98/Widths[1000 1000]/Resources<<>>>>'%(e,g))
    return '/Font<</A %d 0 R/B %d 0 R/C %d 0 R>>'%(a,b,c)
p0=P(); tt(p0)
page('fonts.pdf','BT /A 30 Tf 20 250 Td (TrueType whole font) Tj 0 -40 Td /B 30 Tf <%s> Tj 0 -50 Td /C 30 Tf 1 0 0 rg (abab) Tj ET'%gids,setup=tt)
T='BT /A 30 Tf 20 200 Td (Text in here) Tj ET'
page('packed.pdf',T,F14,packed=True)
page('broken.pdf',T,F14,brk=True)
page('turned.pdf',T,F14,more='/Rotate 90/CropBox[10 100 390 290]')
# locked: RC4 128 (3), AES 128 (4), AES 256 (6)
PAD=bytes.fromhex('28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A')
def rc4(k,d):
    s=list(range(256));j=0
    for i in range(256): j=(j+s[i]+k[i%len(k)])&255; s[i],s[j]=s[j],s[i]
    i=j=0;o=bytearray()
    for b in d: i=(i+1)&255;j=(j+s[i])&255;s[i],s[j]=s[j],s[i];o.append(b^s[(s[i]+s[j])&255])
    return bytes(o)
import subprocess
def aes(k,iv,d,pad=True): return subprocess.run(['openssl','enc','-aes-%d-cbc'%(len(k)*8),'-K',k.hex(),'-iv',iv.hex()]+([] if pad else ['-nopad']),input=d,capture_output=True,check=True).stdout
md=lambda b:hashlib.md5(b).digest()
hx=lambda b:'<'+b.hex()+'>'
def locked(name,v,user,owner):
    ID=b'0123456789abcdef'; perm=-4
    if v<5:
        k=md((owner+PAD)[:32])
        for _ in range(50): k=md(k)
        O=(user+PAD)[:32]
        for i in range(20): O=rc4(bytes(b^i for b in k),O)
        K=md((user+PAD)[:32]+O+struct.pack('<i',perm)+ID)
        for _ in range(50): K=md(K)
        U=md(PAD+ID)
        for i in range(20): U=rc4(bytes(b^i for b in K),U)
        U+=bytes(16)
        if v==2: enc='/V 2/R 3/Length 128'; cr=lambda n,d: rc4(md(K+struct.pack('<I',n)[:3]+b'\0\0'),d)
        else: enc='/V 4/R 4/Length 128/CF<</StdCF<</CFM/AESV2/Length 16/AuthEvent/DocOpen>>>>/StmF/StdCF/StrF/StdCF'; cr=lambda n,d: b'I'*16+aes(md(K+struct.pack('<I',n)[:3]+b'\0\0sAlT'),b'I'*16,d)
        enc+='/O%s/U%s'%(hx(O),hx(U))
    else:
        def H(pw,salt,u=b''):
            K=hashlib.sha256(pw+salt+u).digest();i=0
            while 1:
                E=aes(K[:16],K[16:32],(pw+K+u)*64,False); K=[hashlib.sha256,hashlib.sha384,hashlib.sha512][sum(E[:16])%3](E).digest(); i+=1
                if i>=64 and E[-1]<=i-32: return K[:32]
        K=hashlib.sha256(b'key').digest()
        U=H(user,b'usaltval')+b'usaltval'+b'usaltkey'; UE=aes(H(user,b'usaltkey'),bytes(16),K,False)
        O=H(owner,b'osaltval',U)+b'osaltval'+b'osaltkey'; OE=aes(H(owner,b'osaltkey',U),bytes(16),K,False)
        r=struct.pack('<i',perm)+b'\xff'*4+b'Tadbabcd'; Pe=subprocess.run(['openssl','enc','-aes-256-ecb','-K',K.hex(),'-nopad'],input=r,capture_output=True).stdout
        enc='/V 5/R 6/Length 256/CF<</StdCF<</CFM/AESV3/Length 32/AuthEvent/DocOpen>>>>/StmF/StdCF/StrF/StdCF/O%s/U%s/OE%s/UE%s/Perms%s'%tuple(map(hx,(O,U,OE,UE,Pe)))
        cr=lambda n,d:b'I'*16+aes(K,b'I'*16,d)
    holder={}
    def su(p): p.enc=p.add('<</Filter/Standard%s/P %d>>'%(enc,perm)); return ''
    page(name,T,F14,setup=su,extra='/Encrypt 1 0 R/ID[%s%s]'%(hx(ID),hx(ID)),crypt=cr,packed=v==5)
locked('rc4.pdf',2,b'',b'boss'); locked('aes128.pdf',4,b'secret',b'boss'); locked('aes256.pdf',5,b'secret',b'boss')

def book():
    p=P(); p.add('<</Type/Catalog/Pages 2 0 R/Outlines 3 0 R/PageLabels<</Nums[0<</S/r>>1<</S/D>>]>>/Names<</Dests<</Names[(end)[6 0 R/XYZ 0 90 0]]>>>>>>'); p.add('<</Type/Pages/Count 3/Kids[4 0 R 5 0 R 6 0 R]/MediaBox[0 0 200 150]/Resources<<%s>>>>'%F14)
    p.add('<</First 7 0 R/Last 9 0 R/Count 2>>')
    for i in range(3): p.add('<</Type/Page/Parent 2 0 R/Contents %d 0 R%s>>'%(10+i,'/Annots[13 0 R 14 0 R]' if not i else ''))
    p.add('<</Title(One)/Parent 3 0 R/Next 9 0 R/First 8 0 R/Last 8 0 R/Count 1/Dest[4 0 R/Fit]>>'); p.add('<</Title<feff0045006c00660020263a>/Parent 7 0 R/A<</S/GoTo/D[5 0 R/FitH 100]>>>>'); p.add('<</Title(The end)/Parent 3 0 R/Prev 7 0 R/Dest(end)>>')
    for c in ('1 0 0 rg 0 0 50 50 re f 0 g BT /A 16 Tf 20 100 Td (The first page) Tj 0 -20 Td [(of a sm) 20 (all book)] TJ ET','BT /B 16 Tf 20 100 Td (Second: a rabbit) Tj ET 0 0 1 rg 150 0 50 50 re f','BT /C 12 Tf 20 100 Td (Third: the end, rabbit) Tj ET'): p.add('<<>>',c.encode())
    p.add('<</Subtype/Link/Rect[20 90 120 120]/Dest(end)>>'); p.add('<</Subtype/Link/Rect[20 70 120 90]/A<</S/URI/URI(https://example.com/book)>>>>')
    p.save('book.pdf',1,extra='/Info 16 0 R') if p.add('<<>>',b'')==15 and p.add('<</Title(A small book)/Author(Nobody)>>')==16 else None
book()
