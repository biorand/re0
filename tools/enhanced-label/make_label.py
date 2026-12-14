# Builds the "Enhanced" label of the Options menu (biorand/re0#138) from glyphs of the game's own option labels and
# writes src/loader/src/enhanced/enhanced_label.h (DXT5 block patches that the loader draws into op_wd00 and op_wd06).
# See the Options Menu wiki page.
#
#   python tools/enhanced-label/make_label.py <Resident Evil 0 folder> src/loader/src/enhanced/enhanced_label.h
#
# Needs numpy and Pillow. The game folder is only read.
import io, struct, sys, zlib
import numpy as np
from PIL import Image

def read_arc(path):
    d = open(path, 'rb').read()
    n = struct.unpack_from('<H', d, 6)[0]
    for i in range(n):
        o = 8 + i * 80
        p = d[o:o + 64].split(b'\0')[0].decode()
        t, cs, sf, off = struct.unpack_from('<IIII', d, o + 64)
        yield p, t, d[off:off + cs]

def decode_tex(d):
    w0 = struct.unpack_from('<I', d, 8)[0]
    w, h = (w0 >> 6) & 0x1FFF, (w0 >> 19) & 0x1FFF
    assert d[0x0D] == 0x18, 'expected DXT5'
    data = d[0x14:0x14 + w * h]
    dds = struct.pack('<4sIIIIIII44s', b'DDS ', 124, 0x81007, h, w, len(data), 0, 1, b'\0' * 44)
    dds += struct.pack('<II4sIIIII', 32, 4, b'DXT5', 0, 0, 0, 0, 0) + struct.pack('<IIIII', 0x1000, 0, 0, 0, 0)
    return np.array(Image.open(io.BytesIO(dds + data)).convert('RGBA'))

t = {}
for p, typ, c in read_arc(sys.argv[1] + '/nativePC/arc/ui/option.arc'):
    name = p.split('\\')[-1]
    if name in ('op_wd00_eng_ID', 'op_wd05_eng_ID'):
        t[name] = decode_tex(zlib.decompress(c))
W5='op_wd05_eng_ID'; W0='op_wd00_eng_ID'
G={'E':(W5,91,116,306,358),'n':(W5,150,170,366,412),'h':(W5,186,207,366,412),'a':(W5,113,132,64,116),
   'c':(W5,170,186,366,412),'e':(W5,135,150,366,412),'d':(W0,159,178,218,262)}
def glyph(ch):
    tex,x0,x1,y0,y1=G[ch]
    a=t[tex][y0:y1,x0:x1].copy()
    rows=(a[:,:,3]>20).any(axis=1)
    # keep the run of rows holding the glyph's core (the longest run); drop bits of neighbouring lines
    runs=[];y=0
    while y<len(rows):
        if rows[y]:
            s=y
            while y<len(rows) and rows[y]: y+=1
            runs.append((s,y))
        y+=1
    s,e=max(runs,key=lambda r:r[1]-r[0])
    a[:s]=0; a[e:]=0
    a=main_component(a)
    bottom=np.where((a[:,:,3]>60).any(axis=1))[0].max()
    return a,bottom
def main_component(a, thr=50, halo=2):
    # Keep the largest connected shape (alpha > thr) and its soft edge; drop slivers of neighbouring letters.
    m=a[:,:,3]>thr; H,W=m.shape; lab=np.zeros((H,W),int); n=0; sizes={}
    for y in range(H):
        for x in range(W):
            if m[y,x] and not lab[y,x]:
                n+=1; st=[(y,x)]; lab[y,x]=n; c=0
                while st:
                    cy,cx=st.pop(); c+=1
                    for dy in (-1,0,1):
                        for dx in (-1,0,1):
                            yy,xx=cy+dy,cx+dx
                            if 0<=yy<H and 0<=xx<W and m[yy,xx] and not lab[yy,xx]:
                                lab[yy,xx]=n; st.append((yy,xx))
                sizes[n]=c
    keep=lab==max(sizes,key=sizes.get)
    for _ in range(halo):
        k=keep.copy(); k[1:]|=keep[:-1]; k[:-1]|=keep[1:]; k[:,1:]|=keep[:,:-1]; k[:,:-1]|=keep[:,1:]; keep=k
    a=a.copy(); a[~keep]=0
    return a
def compose(word,gap=-1):
    parts=[glyph(c) for c in word]
    asc=max(b for a,b in parts); desc=max(a.shape[0]-1-b for a,b in parts)
    H=asc+desc+1; W=sum(a.shape[1] for a,b in parts)+gap*(len(parts)-1)
    out=np.zeros((H,W,4),np.uint8); x=0
    for a,b in parts:
        y=asc-b; h,w=a.shape[:2]; r=out[y:y+h,x:x+w]
        take=a[:,:,3:4]>r[:,:,3:4]; r[:]=np.where(take,a,r); x+=w+gap
    ys=np.where((out[:,:,3]>20).any(axis=1))[0]; xs=np.where((out[:,:,3]>20).any(axis=0))[0]
    out=out[ys[0]:ys[-1]+1, xs[0]:xs[-1]+1]
    return out, asc-ys[0]          # image, baseline row
def scaled(img,base,s):
    if s==1: return img,base
    a=img.astype(np.float32); a[:,:,:3]*=a[:,:,3:4]/255.0   # premultiply
    h,w=img.shape[:2]; nw,nh=round(w*s),round(h*s)
    ch=[np.array(Image.fromarray(a[:,:,i]).resize((nw,nh),Image.LANCZOS)) for i in range(4)]
    b=np.stack(ch,axis=2); al=np.clip(b[:,:,3],0,255)
    rgb=np.where(al[:,:,None]>0, b[:,:,:3]*255.0/np.maximum(al[:,:,None],1), 0)
    return np.dstack([np.clip(rgb,0,255),al]).astype(np.uint8), round(base*s)
def place(canvasH, img, base, baseline, x0=None, cx=None):
    c=np.zeros((canvasH,512,4),np.uint8); h,w=img.shape[:2]
    if cx is not None: x0=int(round(cx-w/2))
    y0=baseline-base; c[y0:y0+h,x0:x0+w]=img; return c
# --- DXT5 encoder (simple: min/max endpoints) ---
def c565(c): return ((int(c[0])>>3)<<11)|((int(c[1])>>2)<<5)|(int(c[2])>>3)
def u565(v): return np.array([((v>>11)&31)*255//31,((v>>5)&63)*255//63,(v&31)*255//31],np.float32)
def block(px):  # px 4x4x4
    p=px.reshape(16,4).astype(np.float32)
    a=p[:,3]; a0,a1=int(a.max()),int(a.min())
    if a0==a1: aidx=[0]*16; a1=a0-1 if a0>0 else 0; a0=max(a0,a1+1) if a0==a1 else a0
    pal=[a0,a1]+[((6-i)*a0+(i+1)*a1)/7 for i in range(6)] if a0>a1 else None
    if pal is None: pal=[a0,a1,a0,a0,a0,a0,a0,a0]
    aidx=[int(np.argmin([abs(v-q) for q in pal])) for v in a]
    bits=0
    for i,ix in enumerate(aidx): bits|=ix<<(3*i)
    ab=bytes([a0,a1])+bits.to_bytes(6,'little')
    vis=p[a>8,:3]
    if len(vis)==0: vis=p[:,:3]
    lum=vis@np.array([0.299,0.587,0.114])
    hi=vis[np.argmax(lum)]; lo=vis[np.argmin(lum)]
    c0,c1=c565(hi),c565(lo)
    if c0==c1:
        cb=c0.to_bytes(2,'little')+c1.to_bytes(2,'little')+b'\0\0\0\0'
        return ab+cb
    if c0<c1: c0,c1=c1,c0
    e0,e1=u565(c0),u565(c1)
    cp=[e0,e1,(2*e0+e1)/3,(e0+2*e1)/3]
    idx=0
    for i in range(16):
        ix=int(np.argmin([((p[i,:3]-q)**2).sum() for q in cp])); idx|=ix<<(2*i)
    return ab+c0.to_bytes(2,'little')+c1.to_bytes(2,'little')+idx.to_bytes(4,'little')
def encode(region):  # HxW (multiples of 4)
    H,W=region.shape[:2]; out=bytearray()
    for by in range(0,H,4):
        for bx in range(0,W,4): out+=block(region[by:by+4,bx:bx+4])
    return bytes(out)
img,base=compose('Enhanced')
# Top list: op_wd00 band 6 (rows 264..308), centred on x 170, baseline 37 rows into the band (as "Video" in band 5).
lst=place(44,img,base,37,cx=170)
# Page title: op_wd06 rows 420..476 (the title rect is 400x54), left at x 4, baseline at 42, scaled to the title's size.
timg,tbase=scaled(img,base,36/33)
ttl=place(56,timg,tbase,42,x0=4)
dl=encode(lst); dt=encode(ttl)
def arr(name,b):
    s=f'    inline constexpr unsigned char {name}[{len(b)}] = {{\n'
    for i in range(0,len(b),24): s+='        '+', '.join(f'0x{x:02X}' for x in b[i:i+24])+',\n'
    return s+'    };\n'
hdr=f'''#pragma once

// Generated: the "Enhanced" label for the Options menu (biorand/re0#138), built from glyphs of the game's own
// option labels (E from "English", n c h e from "French", a from "Language" in op_wd05; d from "Video" in op_wd00)
// and encoded as DXT5 blocks (see the Options Menu wiki page). Same art in every language.

namespace enhanced::label
{{
    // op_wd00_<lang>_ID (512x512): band 6 of the top list (id 6 = Auto Upload, never shown on PC), rows 264-307.
    inline constexpr int kListBlockX = 0, kListBlockY = 66, kListBlocksW = 128, kListBlocksH = 11;
{arr("kList", dl)}
    // op_wd06_<lang>_ID (512x512): an empty area under "Off", rows 420-475; the page title rect is (0, 420, 400, 474).
    inline constexpr int kTitleBlockX = 0, kTitleBlockY = 105, kTitleBlocksW = 128, kTitleBlocksH = 14;
    inline constexpr float kTitleRect[4] = {{0.0f, 420.0f, 400.0f, 474.0f}};
{arr("kTitle", dt)}
}}
'''
open(sys.argv[2],'w',newline='\r\n').write(hdr)
print('list',len(dl),'title',len(dt), img.shape, timg.shape)
