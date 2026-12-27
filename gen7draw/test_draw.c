#include "j19_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef j19_u32 U;
typedef unsigned char B;
#define CHECK(e) do { if (!(e)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#e); exit(1); } } while (0)
#define LE(v) (B)(v),(B)((v)>>8),(B)((v)>>16),(B)((v)>>24)

static struct {
    U head[4];
    j19_draw_fragment f;
    U tail[4];
} guarded;
static U attempts;

static int encode(const j19_dp2_triangle *t, const j19_draw_region *r, U cap)
{
    B saved[sizeof guarded];
    int rc;
    memset(&guarded, 0xa5, sizeof guarded);
    memcpy(saved, &guarded, sizeof guarded);
    rc = j19_draw_encode(t, r, &guarded.f, cap);
    if (rc != J19_DRAW_OK) CHECK(!memcmp(saved, &guarded, sizeof guarded));
    CHECK(guarded.head[3] == 0xa5a5a5a5u && guarded.tail[0] == 0xa5a5a5a5u);
    ++attempts;
    return rc;
}

static void screens(const j19_dp2_triangle *src,j19_draw_region r)
{
    struct { U head; j19_screen_fragment out; U tail; } obj,save;
    j19_dp2_draw v={0};
    v.triangle=*src;
    for (U i=0;i<3;i++) v.triangle.v[i].rhw=0x3f000000+(i<<23);
    for (U tex=0;tex<2;tex++) {
        U n=tex?84:60;
        v.triangle.fvf=tex?J19_XYZRHW_DIFFUSE_TEX1:J19_XYZRHW_DIFFUSE;
        memset(&obj,0x5a,sizeof obj);
        save=obj;
        r.byte_offset=0;
        for (U i=0;i<sizeof obj.out;i++) {
            CHECK(j19_draw_screen(&v,&r,&obj.out,i)==J19_DRAW_CAPACITY);
            CHECK(!memcmp(&obj,&save,sizeof obj));
        }
        for (U i=0;i<=4096;i++) {
            r.byte_offset=i;
            obj=save;
            int ok=!(i%16) && i+n<=4096;
            CHECK(j19_draw_screen(&v,&r,&obj.out,sizeof obj.out)==(ok?0:J19_DRAW_RANGE));
            if (!ok) CHECK(!memcmp(&obj,&save,sizeof obj));
            else {
                CHECK(obj.head==save.head && obj.tail==save.tail);
                CHECK(obj.out.dw[2]==r.gpu_base+i && obj.out.dw[3]==r.gpu_base+i+n-1);
                CHECK(obj.out.dw[6]==0x02000000 && obj.out.dw[7]==0x11110000);
                if (!tex) CHECK(!obj.out.dw[17] && !obj.out.dw[18]);
                for (U j=n;j<J19_RHW_BYTES;j++) CHECK(!obj.out.vertices[j]);
            }
            attempts++;
        }
        r.byte_offset=0;
        for (U i=0;i<3;i++) {
            j19_dp2_draw bad=v;
            bad.triangle.v[i].rhw=0;
            CHECK(j19_draw_screen(&bad,&r,&obj.out,sizeof obj.out)==J19_DRAW_VERTEX);
            CHECK(!memcmp(&obj,&save,sizeof obj));
        }
    }
}

int main(void)
{
    static const B commands[] = {
        8,0,3,0, LE(7),LE(0), LE(22),LE(1), LE(137),LE(0),
        25,0,2,0, LE(0x10000),LE(2), LE(0x20000),LE(0),
        18,0,1,0, 1,0
    };
    static const B stream[] = {
        LE(0xffffffffu), LE(0xffffffffu), LE(0xffffffffu), LE(0xffffffffu),
        LE(0xbf000000u), LE(0xbf000000u), LE(0x3e800000u), LE(0x80ff1020u),
        LE(0x00000000u), LE(0x3f000000u), LE(0x3f000000u), LE(0xff00ff00u),
        LE(0x3f000000u), LE(0xbf000000u), LE(0x80000000u), LE(0x401122ffu)
    };
    static const B expected_vertices[] = {
        0,0,0,0xbf, 0,0,0,0xbf, 0,0,0x80,0x3e, 0xff,0x10,0x20,0x80,
        0,0,0,0,    0,0,0,0x3f, 0,0,0,0x3f,    0,0xff,0,0xff,
        0,0,0,0x3f, 0,0,0,0xbf, 0,0,0,0x80,    0x11,0x22,0xff,0x40
    };
    static const U expected_commands[] = {
        0x78080003u, 0x00014010u, 0x00123040u, 0x0012306fu, 0,
        0x78090003u, 0x02400000u, 0x11130000u, 0x02c7000cu, 0x11110000u,
        0x7b000005u, 4, 3, 0, 1, 0, 0
    };
    static const j19_draw_region region = { 0x123000u, 4096, 0x10000000u, 64 };
    j19_draw_region r;
    j19_dp2_triangle t, bad;
    U i, written, offset, cap = sizeof guarded.f;
    CHECK(!j19_dp2_decode(commands, sizeof commands, stream, sizeof stream,
                         J19_XYZ_DIFFUSE, &t, 1, &written, &offset));
    CHECK(written == 1 && offset == sizeof commands && t.vertex_offset == 16);
    CHECK(t.command_offset == 48 && t.state.known == 31 && t.state.cullmode == 1);
    CHECK(!encode(&t, &region, cap));
    CHECK(sizeof expected_commands == sizeof guarded.f.dw);
    CHECK(sizeof expected_vertices == sizeof guarded.f.vertices);
    CHECK(!memcmp(guarded.f.dw, expected_commands, sizeof expected_commands));
    CHECK(!memcmp(guarded.f.vertices, expected_vertices, sizeof expected_vertices));
    for (i = 0; i < cap; ++i) CHECK(encode(&t, &region, i) == J19_DRAW_CAPACITY);
    CHECK(encode(NULL, &region, cap) == J19_DRAW_ARGUMENT);
    CHECK(encode(&t, NULL, cap) == J19_DRAW_ARGUMENT);
    CHECK(j19_draw_encode(&t, &region, NULL, cap) == J19_DRAW_ARGUMENT);
    bad = t; bad.fvf = J19_XYZRHW_DIFFUSE;
    CHECK(encode(&bad, &region, cap) == J19_DRAW_FORMAT);
    for (i = 0; i < 3; ++i) {
        bad = t; bad.v[i].x = 0x7f800000u;
        CHECK(encode(&bad, &region, cap) == J19_DRAW_VERTEX);
        bad = t; bad.v[i].y = 0xff800000u;
        CHECK(encode(&bad, &region, cap) == J19_DRAW_VERTEX);
        bad = t; bad.v[i].z = 0x7fc00000u;
        CHECK(encode(&bad, &region, cap) == J19_DRAW_VERTEX);
        bad = t; bad.v[i].rhw = 1;
        CHECK(encode(&bad, &region, cap) == J19_DRAW_VERTEX);
    }
#define INVALID(member,value) do { r=region; r.member=(value); \
    CHECK(encode(&t,&r,cap)==J19_DRAW_RANGE); } while (0)
    INVALID(gpu_base,0u);
    INVALID(gpu_base,0xfffff000u);
    INVALID(gpu_base,0x123001u);
    INVALID(gpu_base,region.gtt_bytes);
    INVALID(gtt_bytes,region.gpu_base);
    INVALID(gtt_bytes,0x80001000u);
    INVALID(gtt_bytes,0x200001u);
    INVALID(mapped_bytes,0);
    INVALID(mapped_bytes,4095);
    INVALID(mapped_bytes,0xfffff000u);
    INVALID(byte_offset,0xfffffff0u);
    INVALID(byte_offset,0xffffffffu);
    r = region;
    r.gtt_bytes = 0x80000000u;
    r.gpu_base = r.gtt_bytes - 4096;
    for (i = 0; i <= 4096; ++i) {
        r.byte_offset = i;
        if (i % 16 == 0 && i + 48 <= 4096) {
            CHECK(!encode(&t, &r, cap));
            CHECK(guarded.f.dw[2] == r.gpu_base + i);
            CHECK(guarded.f.dw[3] == r.gpu_base + i + 47u);
        } else CHECK(encode(&t, &r, cap) == J19_DRAW_RANGE);
    }
    r.byte_offset = 4096 - 48;
    bad = t; bad.command_offset = bad.vertex_offset = UINT_MAX;
    CHECK(!encode(&bad, &r, cap));
    CHECK(guarded.f.dw[3] == 0x7fffffffu);
    CHECK(!memcmp(guarded.f.vertices, expected_vertices, sizeof expected_vertices));
    screens(&t,region);
    printf("Gen7 DRAW PASS (%u guarded encodes, XYZ and XYZRHW)\n",attempts);
    return 0;
}
