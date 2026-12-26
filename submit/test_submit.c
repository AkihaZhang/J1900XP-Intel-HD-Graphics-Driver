/* Host-only checks. No driver loading or device access. */
#include "j19_submit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define OK(x) CHECK((x) == J19_Q_OK)

enum { W = 11, H = 7, STRIDE = 16, RING = 0x300000, STATUS = 0x301000 };
static const j19_blt_surface fb = {0x200000, 8192, 0x40000000, W, H, 64,
                                   J19_BLT_LINEAR_XRGB8888};
static const j19_blt_rect all = {0, 0, W, H};
static j19_word pix[STRIDE*H];
static j19_queue q;

static void init(void)
{
    OK(j19_submit_init(&q, &fb, RING, STATUS, 50));
    memset(pix, 0x5a, sizeof(pix));
}

static void validation(void)
{
    j19_fence f = {100,100};
    j19_blt_surface bad = fb;
    bad.format = 0;
    init();
    CHECK(j19_submit_init(&q, NULL, RING, STATUS, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(NULL, &fb, RING, STATUS, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &bad, RING, STATUS, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, RING, STATUS, 0) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, RING, STATUS, UINT_MAX) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, RING+4, STATUS, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, RING, STATUS+32, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, RING, RING, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, 0x20000000, STATUS, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, RING, fb.gtt_bytes, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, RING, fb.gpu_base+4096, 50) == J19_Q_BAD);
    CHECK(j19_submit_init(&q, &fb, fb.gpu_base, STATUS, 50) == J19_Q_BAD);
    CHECK(j19_submit_fill(&q, (j19_blt_rect){0,1,3,UINT_MAX}, 1, 0, &f) == J19_Q_BAD);
    CHECK(j19_submit_copy(&q, all, 1, 0, 0, &f) == J19_Q_BAD);
    CHECK(j19_submit_fill(&q, all, 1, 0, NULL) == J19_Q_BAD);
    CHECK(!q.sent && !q.head && !q.tail && f.seq == 100);
    CHECK(j19_submit_step(&q, 0, pix, sizeof pix) == J19_Q_IDLE);
    CHECK(j19_submit_poll(&q, f, 0) == J19_Q_STALE);
}

static void packets(void)
{
    const j19_word golden[] = {
        0x54300004, 0x03f00040, 0, 0x0007000b, 0x200000, 0xfedcba98,
        0x13004002, 0x301004, 1, 1,
        0x54f00006, 0x03cc0040, 0x00010002, 0x00040007, 0x200000,
        0x00020001, 0x40, 0x200000, 0x13004002, 0x301004, 2, 1
    };
    j19_fence first, second;
    init();
    OK(j19_submit_fill(&q, all, 0xfedcba98u, 1, &first));
    OK(j19_submit_copy(&q, (j19_blt_rect){2,1,5,3}, 1, 2, 47, &second));
    CHECK(q.head == 0 && q.tail == 22 && !memcmp(q.ring, golden, sizeof golden));
    CHECK(j19_submit_poll(&q, first, 48) == J19_Q_PENDING);
    CHECK(j19_submit_step(&q, 49, NULL, sizeof pix) == J19_Q_BAD);
    CHECK(j19_submit_step(&q, 49, pix, sizeof pix - 1) == J19_Q_BAD);
    CHECK(!q.completed && !q.head && pix[0] == 0x5a5a5a5a);
    OK(j19_submit_step(&q, 50, pix, sizeof pix));
    CHECK(q.head == 10 && q.completed == 1 && pix[0] == 0xfedcba98u);
    OK(j19_submit_poll(&q, first, 98));
    CHECK(j19_submit_poll(&q, second, 98) == J19_Q_PENDING);
    OK(j19_submit_step(&q, 99, pix, sizeof pix));
    OK(j19_submit_poll(&q, second, 5000));
    CHECK(q.head == q.tail);
}

static void watchdog(void)
{
    j19_fence a, b;
    init();
    OK(j19_submit_fill(&q, all, 0, UINT_MAX-20, &a));
    OK(j19_submit_fill(&q, all, 1, 18, &b));
    CHECK(j19_submit_poll(&q, a, 28) == J19_Q_PENDING);
    CHECK(j19_submit_poll(&q, b, 29) == J19_Q_TIMEOUT);
    CHECK(j19_submit_step(&q, 30, pix, sizeof pix) == J19_Q_TIMEOUT);
    CHECK(j19_submit_fill(&q, all, 1, 31, &b) == J19_Q_TIMEOUT);
    CHECK(q.completed == 0 && q.sent == 2 && pix[0] == 0x5a5a5a5a);
    OK(j19_submit_recover(&q));
    CHECK(!q.ring[0] && !q.head && !q.tail && !q.fault);
    OK(j19_submit_fill(&q, all, 42, 32, &b));
    CHECK(b.seq == a.seq && b.epoch == a.epoch + 1);
    OK(j19_submit_step(&q, 33, pix, sizeof pix));
    CHECK(j19_submit_poll(&q, a, 34) == J19_Q_STALE);
    OK(j19_submit_poll(&q, b, 34));
    CHECK(pix[0] == 42);
    q.sent = q.completed = UINT_MAX-1;
    OK(j19_submit_fill(&q, all, 43, 35, &b));
    CHECK(j19_submit_fill(&q, all, 44, 36, &a) == J19_Q_LIMIT);
    OK(j19_submit_step(&q, 37, pix, sizeof pix));
    OK(j19_submit_poll(&q, b, 38));
    CHECK(pix[0] == 43 && b.seq == UINT_MAX);
    q.epoch = UINT_MAX;
    CHECK(j19_submit_recover(&q) == J19_Q_LIMIT);
}

static void corrupt(void)
{
    j19_fence a;
    for (unsigned i = 0; i < 17; ++i) {
        init();
        OK(j19_submit_copy(&q, all, 0, 0, 1, &a));
        if (i < 12) q.ring[i] ^= (i == 2 || i == 3) ? 0x8000u : 1u;
        else if (i == 12) q.head = UINT_MAX;
        else if (i == 13) q.tail = J19_RING_WORDS;
        else if (i == 14) q.tail = 10;
        else if (i == 15) q.completed = 1;
        else q.head = 1012;
        CHECK(j19_submit_step(&q, 2, pix, sizeof pix) == J19_Q_CORRUPT);
        CHECK(j19_submit_poll(&q, a, 3) == J19_Q_CORRUPT);
        CHECK(pix[0] == 0x5a5a5a5a);
        OK(j19_submit_recover(&q));
        CHECK(j19_submit_poll(&q, a, 4) == J19_Q_STALE);
    }
}

static void full_and_wrap(void)
{
    j19_queue saved;
    j19_fence f, last;
    init();
    for (unsigned i = 1; i <= 100; ++i)
        OK(j19_submit_fill(&q, all, i, 1, &f));
    saved = q;
    CHECK(j19_submit_fill(&q, all, 101, 2, &f) == J19_Q_FULL);
    CHECK(!memcmp(&saved, &q, sizeof q) && f.seq == 100);
    for (unsigned i = 1; i <= 3; ++i) {
        OK(j19_submit_step(&q, 3, pix, sizeof pix));
        CHECK(pix[0] == i);
    }
    OK(j19_submit_fill(&q, all, 101, 4, &f));
    OK(j19_submit_fill(&q, all, 102, 4, &f));
    CHECK(q.tail == 1020);
    for (unsigned i = 1020; i < 1024; ++i) q.ring[i] = UINT_MAX;
    OK(j19_submit_fill(&q, all, 103, 4, &last));
    CHECK(q.tail == 10 && q.head == 30);
    for (unsigned i = 1020; i < 1024; ++i) CHECK(!q.ring[i]);
    for (unsigned i = 4; i <= 103; ++i) {
        OK(j19_submit_step(&q, 5, pix, sizeof pix));
        CHECK(pix[0] == i);
    }
    OK(j19_submit_poll(&q, last, 6));
    CHECK(q.head == 10 && q.head == q.tail);
    /* 84 copies use exactly 1008 DWORDs. Consuming first leaves enough
     * space for a subsequent job without changing the protected gap. */
    init();
    for (unsigned i = 0; i < 84; ++i)
        OK(j19_submit_copy(&q, all, 0, 0, 1, &f));
    CHECK(j19_submit_copy(&q, all, 0, 0, 1, &f) == J19_Q_FULL);
}

static unsigned random32(void)
{
    static unsigned v = 0x6c426a8b;
    v ^= v << 13;
    v ^= v >> 17;
    v ^= v << 5;
    return v;
}

/* Exercise mixed, repeated wraps. The independent CPU reference copies from
 * a snapshot to avoid assuming the model's traversal or overlap algorithm. */
static void stress(void)
{
    j19_word before[STRIDE*H], expected[STRIDE*H], wraps = 0;
    init();
    for (unsigned i = 0; i < STRIDE*H; ++i) expected[i] = pix[i] = i;
    for (unsigned i = 0; i < 20000; ++i) {
        unsigned w = 1 + random32()%W, h = 1 + random32()%H;
        unsigned sx = random32()%(W+1-w), sy = random32()%(H+1-h);
        unsigned dx = random32()%(W+1-w), dy = random32()%(H+1-h);
        unsigned color = random32(), copy = i%4, tail = q.tail;
        j19_blt_rect dst = {dx,dy,w,h};
        j19_fence f;
        if (copy) OK(j19_submit_copy(&q, dst, sx, sy, i, &f));
        else OK(j19_submit_fill(&q, dst, color, i, &f));
        wraps += q.tail < tail;
        CHECK(!(q.tail & 1u));
        memcpy(before, expected, sizeof before);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                expected[(dy+y)*STRIDE+dx+x] = copy ? before[(sy+y)*STRIDE+sx+x] : color;
        OK(j19_submit_step(&q, i, pix, sizeof pix));
        OK(j19_submit_poll(&q, f, i));
        CHECK(!memcmp(pix, expected, sizeof pix));
    }
    CHECK(wraps > 220);
    printf("PASS: Gen7 CPU ring, bounds, watchdog, recovery, 20000 draws, %u wraps\n", wraps);
}


static void transfer(void)
{
    j19_word src[32*H], saved[32*H], expected[STRIDE*H];
    j19_fence f={0,0};
    j19_blt_rect rect={3,2,7,4};
    for (unsigned bpp=2;bpp<=4;bpp+=2) {
        j19_blt_surface dst=fb, from, bad;
        unsigned char *to=(unsigned char *)expected, *data=(unsigned char *)src;
        if (bpp==2) dst.format=J19_BLT_LINEAR_RGB565;
        from=dst; from.gpu_base=0x220000; from.pitch_bytes=128;
        OK(j19_submit_init(&q,&dst,RING,STATUS,50));
        CHECK(j19_submit_transfer(&q,rect,1,0,1,&f)==J19_Q_BAD);
        CHECK(j19_submit_set_source(&q,&dst)==J19_Q_BAD);
        bad=from; bad.format^=3;
        CHECK(j19_submit_set_source(&q,&bad)==J19_Q_BAD);
        bad=from; bad.gpu_base=STATUS;
        CHECK(j19_submit_set_source(&q,&bad)==J19_Q_BAD);
        bad.gpu_base=RING;
        CHECK(j19_submit_set_source(&q,&bad)==J19_Q_BAD);
        OK(j19_submit_set_source(&q,&from));
        memset(pix,0xa7,sizeof pix);
        memcpy(expected,pix,sizeof pix);
        for (unsigned i=0;i<sizeof src;++i) data[i]=(unsigned char)(i*23+i/128);
        memcpy(saved,src,sizeof src);
        CHECK(j19_submit_transfer(&q,rect,5,0,1,&f)==J19_Q_BAD);
        OK(j19_submit_transfer(&q,rect,1,1,1,&f));
        CHECK(q.ring[7]==from.gpu_base && q.ring[6]==128);
        CHECK(j19_submit_set_source(&q,&from)==J19_Q_PENDING);
        CHECK(j19_submit_step(&q,2,pix,sizeof pix)==J19_Q_BAD);
        CHECK(j19_submit_step_pair(&q,2,pix,sizeof pix,src,sizeof src-1)==J19_Q_BAD);
        CHECK(j19_submit_step_pair(&q,2,src+1,sizeof pix,src,sizeof src)==J19_Q_BAD);
        CHECK(j19_submit_step_pair(&q,2,q.ring,sizeof pix,src,sizeof src)==J19_Q_BAD);
        CHECK(!memcmp(pix,expected,sizeof pix) && !q.completed);
        OK(j19_submit_step_pair(&q,2,pix,sizeof pix,src,sizeof src));
        for (unsigned y=0;y<4;++y)
            memcpy(to+(y+2)*64+3*bpp,data+(y+1)*128+bpp,7*bpp);
        CHECK(!memcmp(pix,expected,sizeof pix) && !memcmp(src,saved,sizeof src));
        OK(j19_submit_poll(&q,f,3));
        OK(j19_submit_fill(&q,rect,0x1234,4,&f));
        OK(j19_submit_step(&q,4,pix,sizeof pix));
        for (unsigned y=2;y<6;++y)
            for (unsigned x=3;x<10;++x)
                for (unsigned k=0;k<bpp;++k)
                    to[y*64+x*bpp+k]=(unsigned char)(0x1234u>>(8*k));
        CHECK(!memcmp(pix,expected,sizeof pix));
        OK(j19_submit_copy(&q,rect,2,1,5,&f));
        OK(j19_submit_step(&q,6,pix,sizeof pix));
        for (unsigned y=6;y-->2;) memmove(to+y*64+3*bpp,to+(y-1)*64+2*bpp,7*bpp);
        CHECK(!memcmp(pix,expected,sizeof pix));
        OK(j19_submit_transfer(&q,rect,1,1,7,&f));
        q.ring[q.head+7]=dst.gpu_base;
        q.ring[q.head+6]=dst.pitch_bytes;
        CHECK(j19_submit_step_pair(&q,8,pix,sizeof pix,src,sizeof src)==J19_Q_CORRUPT);
        OK(j19_submit_recover(&q));
        CHECK(!q.source_bound && j19_submit_poll(&q,f,9)==J19_Q_STALE);
        OK(j19_submit_set_source(&q,&from));
        OK(j19_submit_transfer(&q,rect,1,1,10,&f));
        CHECK(j19_submit_step_pair(&q,60,pix,sizeof pix,src,sizeof src)==J19_Q_TIMEOUT);
        CHECK(!memcmp(pix,expected,sizeof pix));
    }
    puts("PASS: guarded cross-surface transfers, RGB565 / XRGB, fault and timeout");
}

static void keyed(void)
{
    j19_blt_surface other=fb;
    j19_fence f;
    j19_word src[STRIDE*H], saved[STRIDE*H];
    other.gpu_base+=0x10000;
    init();
    CHECK(j19_submit_key(&q,all,0,0,1,1,0,&f)==J19_Q_BAD);
    OK(j19_submit_set_source(&q,&other));
    CHECK(j19_submit_key(&q,all,0,0,1,2,0,&f)==J19_Q_BAD);
    CHECK(j19_submit_key(&q,all,0,0,0x1000000,1,0,&f)==J19_Q_BAD);
    for (unsigned i=0;i<STRIDE*H;i++) src[i]=(i&1)?0x12345678:0x9999aabb;
    for (unsigned i=0;i<1600;i++) {
        unsigned key=(i&1)?0x345678:0x99aabb;
        memset(pix,0x5a,sizeof pix);
        OK(j19_submit_key(&q,all,0,0,key,1,i,&f));
        CHECK(j19_submit_step(&q,i,pix,sizeof pix)==J19_Q_BAD);
        OK(j19_submit_step_pair(&q,i,pix,sizeof pix,src,sizeof src));
        for (unsigned k=0;k<STRIDE*H;k++)
            CHECK(pix[k]==((k%STRIDE>=W || (src[k]&0xffffff)==key)?0x5a5a5a5a:src[k]));
        OK(j19_submit_poll(&q,f,i));
    }
    memcpy(saved,pix,sizeof pix);
    for (unsigned i=0;i<14;i++) {
        OK(j19_submit_recover(&q));
        OK(j19_submit_set_source(&q,&other));
        OK(j19_submit_key(&q,all,0,0,0x999999,1,0,&f));
        CHECK(q.ring[0]==0x5cf20008 && q.ring[1]==0x03cc0040 &&
              q.ring[8]==q.ring[9] && q.ring[10]==0x13004002 && q.tail==14);
        q.ring[i]^=i==0?0x20000u:0x80000000u;
        CHECK(j19_submit_step_pair(&q,1,pix,sizeof pix,src,sizeof src)==J19_Q_CORRUPT);
        CHECK(!memcmp(saved,pix,sizeof pix));
    }
    puts("PASS: 1600 wrapped color-key jobs, source and padding checks, 14 rejected mutations");
}

int main(void)
{
    validation();
    packets();
    watchdog();
    corrupt();
    full_and_wrap();
    transfer();
    keyed();
    stress();
    return 0;
}
