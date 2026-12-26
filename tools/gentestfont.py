"""Makes tools/webtests/rdxtest.ttc, a font with PostScript outlines for tests: 日 looks like R, 本 D, 語 X, 中 g, 文 &.
    python tools/gentestfont.py tools/webtests/"""
import sys
from fontTools.ttLib import TTFont, TTCollection
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.pens.qu2cuPen import Qu2CuPen
src=TTFont('user/files/LiberationSans-Regular.ttf'); gs=src.getGlyphSet(); cm=src.getBestCmap()
MAP={'日':'R','本':'D','語':'X','中':'g','文':'&'}
names=['.notdef']+['g%d'%i for i in range(len(MAP))]
fb=FontBuilder(2048,isTTF=False); fb.setupGlyphOrder(names)
fb.setupCharacterMap({ord(c):names[i+1] for i,c in enumerate(MAP)})
cs={}; 
for n,c in zip(names,[None]+list(MAP.values())):
    p=T2CharStringPen(2048,gs)
    if c:
        q=Qu2CuPen(p,1.0,all_cubic=True,reverse_direction=True); gs[cm[ord(c)]].draw(q)
    cs[n]=p.getCharString()
fb.setupCFF('Test',{'FullName':'Test'},cs,{})
fb.setupHorizontalMetrics({n:(1536,0) for n in names}); fb.setupHorizontalHeader(ascent=1800,descent=-400)
fb.setupNameTable({'familyName':'Test','styleName':'Regular'}); fb.setupOS2(); fb.setupPost()
fb.save(sys.argv[1]+'rdxtest.otf')
t=TTCollection(); t.fonts=[TTFont(sys.argv[1]+'rdxtest.otf'),TTFont(sys.argv[1]+'rdxtest.otf')]; t.save(sys.argv[1]+'rdxtest.ttc')

import os
os.remove(sys.argv[1]+'rdxtest.otf')
