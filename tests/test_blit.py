"""Pixel-accurate checks against the linked XPDM binaries, with synthetic VRAM."""
import random
import unittest
from test_driver import Mini, Display, SCREEN, IN, OUT, MEM, NUM, SET, word

SURF, RECT, POINT, CLIP, PEN, XLATE = (MEM+0x10000+i*128 for i in range(6))
MODES=((800,600),(1920,1080),(800,600))

def boot(depth, fault=''):
    d=Mini()
    d.modes[0x111]=(800,600,1664) # 64 bytes of padding
    d.depth16.add(0x111)
    d.fault=fault
    assert d.find()==0
    g=Display(d)
    p=g.start(2 if depth==16 else 0,MODES)
    assert g.get(OUT+(440 if depth==16 else 0)+168)[0]==depth
    assert g.get(IN+24)[0]==depth
    assert g.call(g.f[3],p)==77
    stride=g.bitmaps[-1][2]
    g.uc.mem_map(SCREEN,0x200000)
    g.put(SURF,word(0,77,p,66,800,600,stride*600,SCREEN,SCREEN,stride,0,4 if depth==16 else 6,65536))
    return d,g,p,stride

class BlitTests(unittest.TestCase):
    def test_rgb565_negotiation(self):
        for version in ('','v2'):
            d,g,p,pitch=boot(16,version)
            self.assertEqual((g.palette,pitch,d.calls[-1]),((0xf800,0x7e0,31),1664,(0x4f02,0x4111)))
            g.end(p)
        for fault in ('555','wrong_format'):
            d=Mini()
            d.depth16.add(0x110)
            d.fault=fault
            self.assertEqual(d.find(),0)
            if fault=='555':
                self.assertEqual(d.io(NUM,cap=8),(0,word(2,80)))
            else:
                self.assertEqual(d.io(SET,word(0)),(55,b''))
                self.assertEqual(d.calls[-1],(3,0))
    def test_default_prefers_32_and_rejects_24(self):
        d=Mini()
        d.depth16.add(0x110)
        self.assertEqual(d.find(),0)
        g=Display(d)
        for bits in (24,0):
            g.put(OUT,bytes(220))
            g.put(OUT+168,word(bits,800,600))
            p=g.call(g.f[0],OUT,0,0,0,512,IN,512,IN+512,0,0,55)
            if bits==24:
                self.assertFalse(p)
                self.assertFalse(g.live)
            else:
                self.assertTrue(p)
                self.assertEqual(g.get(IN+24)[0],32)
                g.end(p)
    def test_clipped_overlap_and_padding(self):
        for bits in (16,32):
            d,g,p,pitch=boot(bits)
            bpp=bits//8
            rng=random.Random(780)
            image=bytearray(rng.getrandbits(8) for _ in range(18*pitch))
            g.put(SCREEN,image)
            for i in range(180):
                w,h=rng.randint(2,12),rng.randint(2,10)
                x,y,sx,sy=(rng.randint(0,6) for _ in range(4))
                g.put(RECT,word(x,y,x+w,y+h))
                g.put(POINT,word(sx,sy))
                clip=CLIP if i%2 else 0
                bounds=(3,4,16,12) if clip else (0,0,800,600)
                g.put(CLIP,word(17,*bounds,1))
                color=rng.getrandbits(24)
                g.put(PEN,word(color))
                mode=i%5
                if mode==0:
                    ok=g.call(g.f[19],SURF,SURF,clip,0,RECT,POINT)
                else:
                    rop=[None,0xcccc,0xf0f0,0,0xffff][mode]
                    ok=g.call(g.f[18],SURF,SURF if mode==1 else 0,0,clip,0,RECT,POINT,0,PEN,0,rop)
                self.assertEqual(ok,1)
                self.assertFalse(g.fallback)
                # Reference always reads the old image, independent of copy direction.
                old=bytes(image)
                for row in range(max(y,bounds[1]),min(y+h,bounds[3])):
                    for col in range(max(x,bounds[0]),min(x+w,bounds[2])):
                        start=row*pitch+col*bpp
                        at=(sy+row-y)*pitch+(sx+col-x)*bpp
                        image[start:start+bpp]=(old[at:at+bpp] if mode<2 else
                            word([color,0,0xffffffff][mode-2])[:bpp])
                self.assertEqual(g.uc.mem_read(SCREEN,len(image)),image)
            g.end(p)
    def test_fallback_and_inactive(self):
        d,g,p,pitch=boot(16)
        g.put(RECT,word(0,0,8,8))
        g.put(POINT,word(1,0))
        g.put(CLIP,word(0,0,0,1,1,3))
        g.put(PEN,word(0xffffffff))
        g.put(XLATE,bytes(32))
        for clip,xlate in [(CLIP,0),(0,XLATE)]:
            self.assertEqual(g.call(g.f[19],SURF,SURF,clip,xlate,RECT,POINT),1)
            self.assertEqual(g.fallback.pop(),('copy',SURF,SURF,clip,xlate,RECT,POINT))
        for rop in (0xaaaa,0xf0f0):
            self.assertEqual(g.call(g.f[18],SURF,0,0,0,0,RECT,0,0,PEN,0,rop),1)
            self.assertEqual(g.fallback.pop(),('blt',SURF,0,0,0,RECT,0,rop))
        for coords in ((799,0),(0,599),(0xffffffff,0),(0,0x7fffffff)):
            g.put(POINT,word(*coords))
            self.assertEqual(g.call(g.f[19],SURF,SURF,0,0,RECT,POINT),1)
            self.assertEqual(g.fallback.pop()[0],'copy')
        self.assertEqual(g.call(g.f[5],p,0),1)
        self.assertEqual(g.call(g.f[18],SURF,0,0,0,0,RECT,0,0,0,0,0xffff),0)
        self.assertEqual(g.uc.mem_read(SCREEN,pitch*8),bytes(pitch*8))
        self.assertFalse(g.fallback)
        g.end(p)

if __name__=='__main__':
    unittest.main(verbosity=2)
