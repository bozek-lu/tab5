"""Pandora in pixel art, 32 x 32 dots, drawn from code so every picture shares one palette and one head.

python scripts/pandora_art.py header firmware/main/pandora_art.h   the pictures for the firmware (face.c)
python scripts/pandora_art.py stickers <folder>                    WebP, for Pandora on Telegram (raspberry-projects)
python scripts/pandora_art.py png <folder>                         PNGs: tiles, stickers with a white edge, other styles
                                                                   (needs Pillow)
"""
import os
import sys
PAL={'K':(23,20,18),'S':(62,53,47),'I':(110,66,62),'W':(243,237,228),'N':(216,120,116),'E':(200,214,78),'D':(120,136,40),
'L':(255,255,255),'M':(138,128,120),'R':(176,74,74),'A':(242,169,59),'B':(92,168,222),'b':(52,104,160),'G':(126,196,110),
'g':(70,128,66),'Y':(250,214,96),'O':(226,120,52),'P':(226,150,190),'T':(122,84,56),'t':(84,56,38),'Z':(150,190,240),
'V':(60,52,92),'v':(38,34,62),'C':(206,206,214),'c':(140,142,154),'F':(86,60,60),'H':(232,80,90)}
class Pic:
    def __init__(s,bg='A'):
        s.eyes=(0,0,'nap'); s.mouth=(0,0,'none') # what face.c animates
        s.n=32; s.p={}; s.bg=bg
        if bg:
            for y in range(32):
                for x in range(32):
                    d=min(x,31-x)+min(y,31-y)
                    if d>=3 and not(min(x,31-x)==0 and min(y,31-y)<3): s.p[x,y]=bg
    def dot(s,x,y,c):
        if c in '. ': return
        if 0<=x<32 and 0<=y<32 and ((x,y) in s.p or not s.bg): s.p[x,y]=c
    def rect(s,x1,y1,x2,y2,c):
        for y in range(y1,y2+1):
            for x in range(x1,x2+1): s.dot(x,y,c)
    def art(s,x,y,rows,flip=False):
        for j,r in enumerate(rows):
            for i,c in enumerate(r[::-1] if flip else r): s.dot(x+i,y+j,c)
    def image(s,scale=1):
        from PIL import Image
        im=Image.new('RGBA',(32,32),(0,0,0,0))
        for (x,y),c in s.p.items(): im.putpixel((x,y),PAL[c]+(255,))
        return im.resize((32*scale,32*scale),Image.NEAREST)
# head: 16 wide, 14 tall; e: eyes 3x3
HEAD=["K..............K",
"KK............KK",
"KIK..........KIK",
"KIIKKKKKKKKKKIIK",
"KIKKKSKSSKSKKKIK",
"KKKKKSKSSKSKKKKK",
"KKKKKKKKKKKKKKKK",
"KKKKKKKKKKKKKKKK",
"KKKKKKKKKKKKKKKK",
"KKKKKKKKKKKKKKKK",
"KKKKKKKNNKKKKKKK",
"KKKKKKKKKKKKKKKK",
".KKKKKKKKKKKKKK.",
"...KKKKKKKKKK..."]
EYES={'open':["EKE","EKE","DKD"],'big':["EEEE","ELKE","EKKE","DDDD"],'happy':[".E.","E.E","..."],'closed':["...","E.E",".E."],
'half':["KKK","EKE","DKD"],'left':["KEE","KEE","KDD"],'up':["EKE","EEE","DDD"],'angry':None,'heart':["H.H","HHH",".H."],'star':[".Y.","YYY",".Y."]}
def head(p,x,y,eyes='open',mouth='w',whisk=True):
    p.art(x,y,HEAD); p.eyes=(x+(2 if eyes=='big' else 3),y+6,eyes); p.mouth=(x+5,y+11,mouth)
    if eyes=='angry':
        p.art(x+3,y+6,["K..","EE.","DKD"]); p.art(x+10,y+6,["..K",".EE","DKD"])
    elif eyes=='big':
        p.art(x+2,y+6,EYES['big']); p.art(x+10,y+6,EYES['big'])
    else:
        e=EYES[eyes]; p.art(x+3,y+6,e); p.art(x+10,y+6,e if eyes!='left' else e)
    if mouth=='w': p.art(x+5,y+11,['MKMMKM','KMKKMK'])
    elif mouth=='o': p.rect(x+7,y+11,x+8,y+12,'R'); p.dot(x+6,y+11,'K'); p.dot(x+9,y+11,'K')
    elif mouth=='sad': p.rect(x+7,y+11,x+8,y+11,'M'); p.dot(x+6,y+12,'M'); p.dot(x+9,y+12,'M')
    elif mouth=='tongue': p.rect(x+7,y+12,x+8,y+13,'N')
    if whisk:
        for yy in(9,11):
            p.rect(x-2,y+yy,x,y+yy,'W'); p.rect(x+15,y+yy,x+17,y+yy,'W')
def sit_body(p,x,y):
    """under a head at x: 14 tall"""
    p.art(x,y,["....KKKKKKKK....","...KKKKKKKKKK...","...KKKKKKKKKK...","..KKKKKKKKKKKK..","..KKKKKKKKKKKK..","..KKKKKSSKKKKK..","..KKKKKSSKKKKK..","..KKKKKSSKKKKK..",".KKKKKKSSKKKKKK.",".KKKSKKSSKKSKKK."])
ART={}
def art(name):
    def d(f): ART[name]=f; return f
    return d
@art('sit')
def _(p):
    p.art(23,15,["..KK","...K","...K","..KK","..K.",".KK.",".KK.","KK..","KK..","KK..","KK..","K..."])
    sit_body(p,8,18); head(p,8,5); 
@art('wave')
def _(p):
    p.art(3,19,["KK...",".K...",".K...",".KK..","..K..","..KK.","...KK","....K"])
    sit_body(p,7,18); head(p,7,5,'happy','o')
    p.art(20,11,["....KKK","....KNK","....KKK","....KKK","...KKK.","...KKK.","..KKK..",".KKKK..","KKKK...","KKK...."])
    p.rect(20,17,21,19,'K')
@art('sleep')
def _(p):
    p.rect(3,26,28,28,'P'); p.rect(4,29,27,29,'I')
    p.art(6,13,["......KKKKKKKKK.......","....KKKKKKKKKKKKK.....","..KKKKKKKKKKKKKKKKK...",".KKKKKKKSKSKSKKKKKKK..",".KKKKKKKSKSKSKKKKKKKK.","KKKKKKKKKKKKKKKKKKKKK.","KKKKKKKKKKKKKKKKKKKKKK","KKKKKKKKKKKKKKKKKKKKKK","KKKKKKKKKKKKKKKKKKKKKK","KKKKKKKKKKKKKKKKKKKKKK",".KKKKKKKKKKKKKKKKKKKK.",".KKKKKKKKKKKKKKKKKKKK.","...KKKKKKKKKKKKKKKK..."])
    p.eyes=(5,19,'nap'); p.art(4,14,["K........K","KK......KK","KIKKKKKKIK","KKKKKKKKKK","KKKKKKKKKK","KEKEKKEKEK","KKEKKKKEKK","KKKKNNKKKK","KKMKMMKMKK",".KKMKKMKK."])
    p.art(13,23,["SSSSSSSSSSSS.",".KKKKKKKKKKKS"])
    p.art(19,8,["ZZZ",".Z.","ZZZ"]); p.art(24,4,["ZZZZ","..Z.",".Z..","ZZZZ"])
@art('loaf')
def _(p):
    p.art(4,17,["......KKKKKKKKKKKK......","...KKKKKKKKKKKKKKKKKK...","..KKKKKKKKKKKKKKKKKKKK..",".KKKKKKKKKKKKKKKKKKKKKK.",".KKKKKKKKKKKKKKKKKKKKKK.","KKKKKKKKKKKKKKKKKKKKKKKK","KKKKKKKKKKKKKKKKKKKKKKKK","KKKKKKKKKKKKKKKKKKKKKKKK",".KKKKKKKKKKKKKKKKKKKKKK."])
    head(p,8,7,'half'); p.rect(12,24,14,24,'S'); p.rect(17,24,19,24,'S'); p.rect(3,26,28,26,'O')
@art('stretch')
def _(p):
    p.art(23,4,["..KK",".KK.",".K..",".K..",".K..",".KK.","..K.","..K.","..K."])
    p.art(9,11,[".............KKKK","...........KKKKKKK",".........KKKKKKKKK","......KKKKKKKKKKKK","....KKKKKKKKKKKKKK","..KKKKKKKKKKKKKKKK",".KKKKKKKKKKKKKKKKK","KKKKKKKKKKKKKKKKKK","KKKKKKKKKKKK..KKKK","KKKKKKKKK.....KKKK","KKKKK.........KKKK","..............KKK.","..............KKK.","..............KKK.","..............KKKK"])
    p.rect(3,24,14,25,'K'); p.rect(3,25,4,25,'S')
    p.eyes=(5,17,'nap'); p.art(4,12,HEAD_S); p.rect(3,26,28,26,'O')
HEAD_S=["K........K","KK......KK","KIKKKKKKIK","KIKKSSKKIK","KKKKKKKKKK","KEKEKKEKEK","KKEKKKKEKK","KKKKNNKKKK","KKMKMMKMKK",".KKMKKMKK."]
@art('rain')
def _(p):
    for x,y in((3,12),(5,20),(27,14),(28,22),(4,26),(26,27),(2,17),(29,8),(27,19)): p.rect(x,y,x,y+1,'B')
    p.art(3,2,["............HH............",".......HHHHHHHHHHHH.......","....HHHHWWHHHHHHWWHHHH....","..HHHHHHWWHHHHHHWWHHHHHH..",".HHHHHHHHHHHHHHHHHHHHHHHH.",".HH..HHHH..HHHH..HHHH..HH."])
    p.rect(26,7,26,24,'T'); p.rect(20,22,26,23,'K')
    sit_body(p,8,21); head(p,8,8,'half','sad')
@art('piano')
def _(p):
    p.art(23,3,["YY",".Y",".Y","YY","YY"]); p.art(4,5,[".YY",".Y.",".Y.","YY.","YY."])
    head(p,8,6,'happy','o'); p.rect(9,19,22,21,'K')
    p.rect(2,22,29,29,'t'); p.rect(3,23,28,27,'W')
    for x in range(6,29,4): p.rect(x,23,x,27,'c')
    for x in(5,6,9,10,17,18,21,22,25,26): p.rect(x,23,x,25,'K')
    p.rect(9,21,12,24,'K'); p.rect(19,21,22,24,'K'); p.rect(10,24,10,24,'S'); p.rect(20,24,20,24,'S')
@art('hungry')
def _(p):
    sit_body(p,8,16); head(p,8,3,'big','sad')
    p.rect(9,25,22,25,'C'); p.rect(10,26,21,26,'c'); p.rect(8,27,23,28,'H'); p.rect(9,29,22,29,'R'); p.art(14,27,["W.W","WWW"])
@art('money')
def _(p):
    sit_body(p,8,18); head(p,8,5,'half')
    for cx,cy in((4,25),(24,25)):
        p.art(cx,cy,[".YYY.","YOYOY","YOOOY","YYYYY",".YYY."] if 0 else ["YYYY","YOOY","YYYY","OOOO"])
    p.rect(24,21,27,23,'Y'); p.rect(24,24,27,24,'O'); p.rect(25,22,26,22,'O'); p.rect(4,29,7,29,'Y'); p.rect(24,29,27,29,'Y')
@art('alarm')
def _(p):
    head(p,8,11,'big','o'); sit_body(p,8,24)
    p.art(13,1,["..HH..",".HHHH.",".HWHH.",".HHHH.","HHHHHH","cccccc"])
    for x1,y1 in((8,3),(9,5)): p.dot(x1,y1,'Y'); p.dot(31-x1,y1,'Y')
    p.rect(6,2,7,2,'Y'); p.rect(24,2,25,2,'Y'); p.rect(6,6,8,6,'Y'); p.rect(23,6,25,6,'Y')
@art('box')
def _(p):
    head(p,8,5,'big'); p.rect(9,17,11,19,'K'); p.rect(20,17,22,19,'K')
    p.rect(4,19,27,29,'T'); p.rect(3,18,28,19,'t'); p.rect(14,20,17,29,'O'); p.rect(9,18,12,20,'K'); p.rect(19,18,22,20,'K'); p.dot(10,20,'S'); p.dot(20,20,'S')
@art('love')
def _(p):
    sit_body(p,8,18); head(p,8,6,'heart')
    for x,y in((3,5),(24,2),(26,11)): p.art(x,y,["H.H","HHH",".H."])
@art('night')
def _(p):
    for x,y in((4,6),(9,3),(13,8),(5,14),(28,16),(27,12),(17,4)): p.dot(x,y,'W')
    p.art(25,3,["..YYY",".YY..","YYY..","YYY..",".YYY.","..YYY"])
    p.rect(2,27,29,29,'v'); p.art(22,16,["...KK","....K","....K","...KK","...K.","..KK.","..K..",".KK..","KK...","KK...","K...."])
    sit_body(p,8,17); head(p,8,5)
@art('party')
def _(p):
    sit_body(p,8,20); head(p,8,8,'happy','o')
    p.art(12,4,["...WW...","...HH...","..HBBH..","..HHHH..",".BHHHHB.",".HHHHHH.","HHBHHBHH"])
    for x,y,c in((4,5,'H'),(27,6,'B'),(3,12,'G'),(28,13,'P'),(5,20,'B'),(26,21,'G'),(4,26,'P'),(27,27,'H'),(8,3,'G'),(23,3,'P')): p.rect(x,y,x+(y%2),y+((y+1)%2),c)
@art('computer')
def _(p):
    head(p,8,4,'half'); p.rect(8,17,23,20,'K')
    p.rect(5,18,26,27,'c'); p.rect(6,19,25,26,'v'); p.rect(3,28,28,29,'C'); p.art(8,20,["GGGG.GG......","","G.GGGGGG.G...","","GG.GG........"])
    p.rect(8,17,11,18,'K'); p.rect(20,17,23,18,'K')
@art('grumpy')
def _(p):
    p.art(21,18,["...KKK","..KK..","..K...","..K...",".KK...",".K....",".K....","KK....","KK...."]) ; sit_body(p,7,18); head(p,7,5,'angry','sad'); p.art(24,4,["H.H",".H.","H.H"])
@art('code')
def _(p):
    p.rect(2,1,29,20,'c'); p.rect(3,2,28,19,'v')
    for y,l in((3,"PPP.BBBBB.YY"),(5,"..GGG.WWWW.OOOO.BB"),(7,"..PP.YYYYY.GG"),(9,"....BBBB.WWW.OO"),(11,"....GG"),(13,"....PP"),(15,"..YY"),(17,"PP")): p.art(4,y,[l])
    for y,l in((11,"WWW"),(13,"GG"),(15,"BBB")): p.art(25,y,[l])
    p.rect(26,17,26,18,'W')
    p.rect(1,27,30,30,'T'); p.rect(1,30,30,30,'t')
    head(p,8,12,'open','w',False); p.rect(9,25,22,27,'K')
    for x in(10,17):
        p.rect(x,17,x+4,17,'C'); p.rect(x,21,x+4,21,'C'); p.rect(x,17,x,21,'C'); p.rect(x+4,17,x+4,21,'C')
    p.rect(15,18,16,18,'C')
    p.rect(6,27,25,29,'C')
    for x in range(7,25,2): p.dot(x,28,'c'); p.dot(x+1,27,'c')
    p.rect(9,25,12,28,'K'); p.rect(19,25,22,28,'K'); p.dot(10,28,'S'); p.dot(20,28,'S')
    p.rect(26,23,29,27,'H'); p.rect(26,23,29,23,'t'); p.rect(30,24,30,25,'H'); p.dot(27,21,'W'); p.dot(28,20,'W')
BG=dict(code='V',sleep='V',night='V',rain='b',alarm='O',love='P',computer='G',money='G',box='Y',hungry='A')
def make(n):
    p=Pic(BG.get(n,'A')); ART[n](p); return p

def outline(im):
    from PIL import Image
    """white edge around the figure, as Telegram stickers have"""
    w=Image.new('RGBA',(36,36),(0,0,0,0)); w.paste(im,(2,2),im); o=w.copy()
    for y in range(36):
        for x in range(36):
            if w.getpixel((x,y))[3]==0 and any(0<=x+a<36 and 0<=y+b<36 and w.getpixel((x+a,y+b))[3] for a in(-1,0,1) for b in(-1,0,1)): o.putpixel((x,y),(255,255,255,255))
    return o
def sticker(n):
    p=Pic(None); ART[n](p); return outline(p.image())
def lum(c): return .3*c[0]+.59*c[1]+.11*c[2]
def gameboy(im):
    G=[(15,56,15),(48,98,48),(139,172,15),(155,188,15)]; o=im.copy()
    for y in range(32):
        for x in range(32):
            c=im.getpixel((x,y))
            if c[3]: l=lum(c); o.putpixel((x,y),(G[0] if l<30 else G[1] if l<120 else G[2] if l<172 else (202,220,120))+(255,))
    return o
def neon(n):
    from PIL import Image
    p=Pic(None); ART[n](p); im=p.image(); o=Image.new('RGBA',(32,32),(16,12,32,255)); dark=lambda x,y: 0<=x<32 and 0<=y<32 and im.getpixel((x,y))[3]
    for y in range(32):
        for x in range(32):
            if not dark(x,y): continue
            c=im.getpixel((x,y))[:3]
            if c==PAL['K'] : o.putpixel((x,y),(255,70,190,255) if not all(dark(x+a,y+b) for a,b in((1,0),(-1,0),(0,1),(0,-1))) else (28,18,50,255))
            elif c==PAL['S']: o.putpixel((x,y),(90,40,130,255))
            elif c in(PAL['E'],PAL['D']): o.putpixel((x,y),(60,255,230,255))
            elif c==PAL['I']: o.putpixel((x,y),(150,50,170,255))
            else: o.putpixel((x,y),c+(255,))
    return o
def ink(n):
    from PIL import Image
    p=Pic(None); ART[n](p); im=p.image(); o=Image.new('RGBA',(32,32),(244,238,226,255))
    for y in range(32):
        for x in range(32):
            c=im.getpixel((x,y))
            if c[3]: o.putpixel((x,y),((34,30,40) if lum(c)<80 else (244,238,226) if lum(c)>150 else (200,60,50))+(255,))
    return o
def big_sticker(n):
    from PIL import Image
    f=Image.new('RGBA',(512,512),(0,0,0,0)); f.paste(sticker(n).resize((504,504),0),(4,4))
    return f
def stickers(out):
    os.makedirs(out,exist_ok=True)
    for n in ART: big_sticker(n).save(f'{out}/{n}.webp',lossless=True)
def pngs(out):
    from PIL import Image
    names=list(ART)
    for d in('tiles','stickers','styles'): os.makedirs(f'{out}/{d}',exist_ok=True)
    c=6; W=Image.new('RGB',(c*330,-(-len(names)//c)*330),(24,22,19))
    for i,n in enumerate(names):
        t=make(n).image(); t.resize((512,512),0).save(f'{out}/tiles/{n}.png')
        big_sticker(n).save(f'{out}/stickers/{n}.png')
        im=t.resize((320,320),0); W.paste(im,(i%c*330+5,i//c*330+5),im)
    W.save(f'{out}/pictures.png')
    S=Image.new('RGB',(4*330,3*330),(70,90,110))
    for j,n in enumerate(('sit','piano','rain')):
        for i,im in enumerate((sticker(n),gameboy(make(n).image()),neon(n),ink(n))):
            k=im.resize((320,320),0) if im.size[0]==32 else im.resize((324,324),0); S.paste(k,(i*330+5,j*330+5),k)
            if i: im.resize((512,512),0).save(f'{out}/styles/{n}_{("","gameboy","neon","ink")[i]}.png')
    S.save(f'{out}/styles.png')
def header(path):
    o=['/* Pandora in pixel art, made by scripts/pandora_art.py: do not edit. One letter per dot, colours in face.c. */','#pragma once','',
       '#define ART_DOTS 32','','typedef enum {']
    o+=[f'\tART_{n.upper()},' for n in ART]+['\tART_COUNT','} art_t;','','#ifdef PANDORA_ART_DATA',
       'enum { EYES_NAP, EYES_OPEN, EYES_HALF, EYES_BIG, EYES_HAPPY, EYES_ANGRY, EYES_HEART };','enum { MOUTH_NONE, MOUTH_W, MOUTH_O, MOUTH_SAD };','',
       'static const struct {','\tuint8_t eyes_x, eyes_y, eyes, mouth_x, mouth_y, mouth;','\tchar dots[ART_DOTS][ART_DOTS + 1];','} ART[ART_COUNT] = {']
    for n in ART:
        p=make(n)
        o.append(f'\t[ART_{n.upper()}] = {{{p.eyes[0]}, {p.eyes[1]}, EYES_{p.eyes[2].upper()}, {p.mouth[0]}, {p.mouth[1]}, MOUTH_{p.mouth[2].upper()}, {{')
        o+=['\t\t"'+''.join(p.p.get((x,y),'.') for x in range(32))+'",' for y in range(32)]+['\t}},']
    o+=['};','#endif','']
    open(path,'w',newline='\n').write('\n'.join(o))
if __name__=='__main__':
    {'header':header,'png':pngs,'stickers':stickers}[sys.argv[1]](sys.argv[2])
