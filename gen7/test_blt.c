/* Host test only. Never compile this file into a driver. */
#include "j19_blt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "BLT failure at line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); } } while (0)

typedef j19_blt_u32 word;
static const j19_blt_surface hd = {
    0x01234000u, 0x007e9000u, 0x10000000u, 1920, 1080, 7680,
    J19_BLT_LINEAR_XRGB8888
};
static const j19_blt_rect full = {0, 0, 1920, 1080};
static const j19_blt_rect dot = {0, 0, 1, 1};

static void golden_vectors(void)
{
    const word fill[] = {
        0x54300004, 0x03f01e00, 0x00000000, 0x04380780,
        0x01234000, 0xaabbccdd
    };
    const word copy[] = {
        0x54f00006, 0x03cc1e00, 0x00080006, 0x00800146,
        0x01234000, 0x00070005, 0x00001e00, 0x01234000
    };
    const j19_blt_rect dst = {6, 8, 320, 120};
    const j19_blt_rect corner = {1919, 1079, 1, 1};
    word buf[10], *out = buf + 1;
    memset(buf, 0xff, sizeof(buf));
    CHECK(j19_blt_fill(&hd, full, 0xaabbccdd, out, 6) == 6);
    CHECK(!memcmp(out, fill, sizeof(fill)));
    CHECK(buf[0] == UINT_MAX && buf[7] == UINT_MAX && buf[8] == UINT_MAX);
    CHECK(j19_blt_copy(&hd, dst, 5, 7, out, 8) == 8);
    CHECK(!memcmp(out, copy, sizeof(copy)));
    CHECK(buf[0] == UINT_MAX && buf[9] == UINT_MAX);
    CHECK(j19_blt_copy(&hd, corner, 0, 0, out, 8) == 8);
    CHECK(out[2] == 0x0437077f && out[3] == 0x04380780);
}

static void reject_both(const j19_blt_surface *fb, j19_blt_rect dst)
{
    word out[8], before[8];
    memset(before, 0xa5, sizeof(before));
    memcpy(out, before, sizeof(out));
    CHECK(!j19_blt_fill(fb, dst, 0, out, 8));
    CHECK(!memcmp(before, out, sizeof(out)));
    CHECK(!j19_blt_copy(fb, dst, 0, 0, out, 8));
    CHECK(!memcmp(before, out, sizeof(out)));
}

static void reject_invalid(void)
{
    word keyed[10];
    memset(keyed,0x5a,sizeof keyed);
    for (word n=0;n<10;n++) CHECK(!j19_blt_key(&hd,dot,&hd,0,0,0,keyed,n));
    CHECK(!j19_blt_key(&hd,dot,&hd,0,0,0x01000000,keyed,10));
    CHECK(!j19_blt_key(&hd,dot,&hd,1920,0,0,keyed,10));
    for (word n=0;n<10;n++) CHECK(keyed[n]==0x5a5a5a5a);
    CHECK(j19_blt_key(&hd,dot,&hd,10,1,0xff00ff,keyed,10)==10);
    CHECK(keyed[0]==0x5cf20008 && keyed[1]==0x03cc1e00 &&
          keyed[5]==0x1000a && keyed[8]==0xff00ff && keyed[9]==keyed[8]);
    j19_blt_surface rgb=hd;
    rgb.format=J19_BLT_LINEAR_RGB565;
    CHECK(!j19_blt_key(&rgb,dot,&rgb,0,0,0x10000,keyed,10));
    CHECK(j19_blt_key(&rgb,dot,&rgb,0,0,0xf81f,keyed,10)==10);
    CHECK(keyed[0]==0x5cc20008 && keyed[1]==0x01cc1e00 &&
          keyed[8]==0xf81f && keyed[9]==keyed[8]);
    word out[8], before[8];
    j19_blt_surface fb;
    const j19_blt_rect bad[] = {
        {0,0,0,1}, {0,0,1,0}, {1920,0,1,1}, {0,1080,1,1},
        {1919,0,2,1}, {0,1079,1,2}, {UINT_MAX,0,2,1}, {0,UINT_MAX,1,2},
        {5,0,UINT_MAX,1}, {0,3,1,UINT_MAX}
    };
    size_t i;
    reject_both(NULL, dot);
    CHECK(!j19_blt_fill(&hd, dot, 0, NULL, 6));
    CHECK(!j19_blt_copy(&hd, dot, 0, 0, NULL, 8));
    memset(before, 0x5a, sizeof(before));
    memcpy(out, before, sizeof(out));
    for (i = 0; i < 8; ++i) {
        if (i < 6)
            CHECK(!j19_blt_fill(&hd, dot, 0, out, (word)i));
        CHECK(!j19_blt_copy(&hd, dot, 0, 0, out, (word)i));
        CHECK(!memcmp(out, before, sizeof(out)));
    }
    CHECK(!j19_blt_copy(&hd, full, 1, 0, out, 8));
    CHECK(!j19_blt_copy(&hd, full, 0, 1, out, 8));
    CHECK(!j19_blt_copy(&hd, full, UINT_MAX, 0, out, 8));
    CHECK(!j19_blt_copy(&hd, full, 0, UINT_MAX, out, 8));
    CHECK(!memcmp(out, before, sizeof(out)));
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        reject_both(&hd, bad[i]);

#define BAD(field, value) do { fb = hd; fb.field = (value); \
                                reject_both(&fb, dot); } while (0)
    BAD(gpu_base, hd.gpu_base + 64);
    BAD(gpu_base, 0xfffff000u);
    BAD(gpu_base, hd.gtt_bytes);
    BAD(gpu_base, hd.gtt_bytes - hd.mapped_bytes + 4096);
    BAD(mapped_bytes, hd.mapped_bytes - 4096);
    BAD(mapped_bytes, hd.mapped_bytes + 4);
    BAD(mapped_bytes, 0xfffff000u);
    BAD(gtt_bytes, hd.gtt_bytes + 4);
    BAD(gtt_bytes, 0x80001000u);
    BAD(gtt_bytes, 0);
    BAD(width, 0);
    BAD(width, 1921);
    BAD(width, 0x40000001u);
    BAD(height, 0);
    BAD(height, 0x04000000u);
    BAD(pitch_bytes, 0);
    BAD(pitch_bytes, 0xfffff000u);
    BAD(format, 0);
    BAD(format, 2);
#undef BAD
    /* Check each upper boundary independently of the allocation limit. */
    fb = hd;
    fb.gtt_bytes = 0x80000000u;
    fb.mapped_bytes = 0x40000000u;
    fb.gpu_base = 0x40000000u;
    fb.pitch_bytes = 32704;
    fb.height = 32767;
    CHECK(j19_blt_fill(&fb, (j19_blt_rect){0,32766,1,1}, 0, out, 6) == 6);
    CHECK(out[3] == 0x7fff0001);
    fb.height = 32768;
    reject_both(&fb, dot);
    fb.height = 1080;
    fb.pitch_bytes = 32768;
    reject_both(&fb, dot);
    fb.pitch_bytes = 7684;
    reject_both(&fb, dot);
}

/* Independently interpret just the two packet layouts. Compare the resulting
 * pixels (including row padding) to a snapshot-based reference operation.
 * This models the PRM overlap rules, not an actual GPU or its caches. */
enum { W = 5, H = 4, STRIDE = 16, COUNT = STRIDE * H };
static const j19_blt_surface small_fb = {
    0x1000, 0x1000, 0x2000, W, H, STRIDE * 4, J19_BLT_LINEAR_XRGB8888
};
static void check_pixels(j19_blt_rect dst, word sx, word sy, int copy)
{
    word before[COUNT], actual[COUNT], out[8];
    word dx, dy, x2, y2, scx, scy, x, y, w, h, i;
    for (i = 0; i < COUNT; ++i)
        actual[i] = before[i] = 0xabcdef00u + i;
    if (copy) {
        CHECK(j19_blt_copy(&small_fb, dst, sx, sy, out, 8) == 8);
        CHECK(out[0] == 0x54f00006 && out[1] == 0x03cc0040);
        CHECK(out[6] == 64 && out[7] == 0x1000);
    } else {
        CHECK(j19_blt_fill(&small_fb, dst, 0x12345678, out, 8) == 6);
        CHECK(out[0] == 0x54300004 && out[1] == 0x03f00040);
    }
    CHECK(out[4] == 0x1000);
    dx = out[2] & 0xffffu;
    dy = out[2] >> 16;
    x2 = out[3] & 0xffffu;
    y2 = out[3] >> 16;
    scx = out[5] & 0xffffu;
    scy = out[5] >> 16;
    CHECK(dx < x2 && dy < y2 && x2 <= W && y2 <= H);
    w = x2 - dx;
    h = y2 - dy;
    CHECK(!copy || (scx + w <= W && scy + h <= H));
    for (y = 0; y < h; ++y) {
        word row = copy && dy > scy ? h - 1 - y : y;
        for (x = 0; x < w; ++x) {
            word col = copy && dx > scx ? w - 1 - x : x;
            actual[(dy+row)*STRIDE + dx+col] = copy ?
                actual[(scy+row)*STRIDE + scx+col] : out[5];
        }
    }
    for (i = 0; i < COUNT; ++i) {
        word expected = before[i];
        x = i % STRIDE;
        y = i / STRIDE;
        if (x >= dst.x && x < dst.x + dst.width &&
            y >= dst.y && y < dst.y + dst.height)
            expected = copy ? before[(sy+y-dst.y)*STRIDE + sx+x-dst.x]
                            : 0x12345678u;
        CHECK(actual[i] == expected);
    }
}

int main(void)
{
    j19_blt_rect d;
    word sx, sy, fills = 0, copies = 0;
    golden_vectors();
    reject_invalid();
    for (d.height = 1; d.height <= H; ++d.height)
        for (d.width = 1; d.width <= W; ++d.width)
            for (d.y = 0; d.y + d.height <= H; ++d.y)
                for (d.x = 0; d.x + d.width <= W; ++d.x) {
                    check_pixels(d, 0, 0, 0);
                    ++fills;
                    for (sy = 0; sy + d.height <= H; ++sy)
                        for (sx = 0; sx + d.width <= W; ++sx) {
                            check_pixels(d, sx, sy, 1);
                            ++copies;
                        }
                }
    CHECK(fills == 150 && copies == 1650);
    printf("PASS: Gen7 BLT vectors, bounds, %u fills, %u copies (CPU model only)\n",
           fills, copies);
    return 0;
}
