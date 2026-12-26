#include "j19_dp2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char B;
typedef j19_u32 U;
#define CHECK(e) do { if (!(e)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#e); exit(1); } } while (0)
#define D(x) (B)(x),(B)((x)>>8),(B)((x)>>16),(B)((x)>>24)
static j19_dp2_triangle out[3];
static U count, offset, checks;
static B v[160];

static int decode(const B *c, U n, U bytes, U fvf, U cap)
{
    int rc;
    j19_dp2_triangle saved[3];
    CHECK(cap <= 3 && bytes <= sizeof(v));
    memset(out, 0xa5, sizeof(out));
    memcpy(saved, out, sizeof(out));
    count = offset = 0xffffffffu;
    rc = j19_dp2_decode(c,n,v,bytes,fvf,out,cap,&count,&offset);
    if (rc) {
        CHECK(!count && offset <= n && memcmp(saved,out,sizeof(out)) == 0);
    } else {
        CHECK(count <= cap && offset == n);
        if (count < 3) CHECK(!memcmp(saved+count,out+count,(3-count)*sizeof(*out)));
    }
    ++checks;
    return rc;
}

/* Exact-sized input copies exercise actual bounds under AddressSanitizer.
 * Every rejection must leave both context and full output buffer intact. */
static j19_dp2_context ctx;
static j19_dp2_event events[8];
static U event_checks;

static int batch(const B *c, U n, U bytes, U fvf, U cap)
{
    U i;
    int rc;
    B *commands = NULL, *vb = NULL;
    j19_dp2_context saved;
    j19_dp2_event sentinel[8];
    CHECK(cap <= 8 && bytes <= sizeof(v));
    if (n) {
        commands = (B *)malloc(n);
        CHECK(commands);
        memcpy(commands,c,n);
    }
    if (bytes) {
        vb = (B *)malloc(bytes);
        CHECK(vb);
        memcpy(vb,v,bytes);
    }
    memset(events,0x5a,sizeof(events));
    memcpy(sentinel,events,sizeof(events));
    memcpy(&saved,&ctx,sizeof(ctx));
    count = offset = 0xffffffffu;
    rc = j19_dp2_decode_events(&ctx,commands,n,vb,bytes,fvf,cap ? events : NULL,
                               cap,&count,&offset);
    free(commands);
    free(vb);
    CHECK(count <= cap && offset <= n);
    if (rc) {
        CHECK(!count && !memcmp(&ctx,&saved,sizeof(ctx)));
    } else {
        CHECK(offset == n);
        for (i=0;i<count;++i) {
            CHECK(events[i].command_offset < n);
            if (events[i].kind == J19_DP2_DRAW) {
                U j, stride = fvf == 0x42 ? 16 : fvf==0x142 ? 24 : 20;
                const j19_dp2_draw *d = &events[i].data.draw;
                CHECK(d->triangle.command_offset == events[i].command_offset);
                CHECK(d->triangle.vertex_offset == d->vertex_offsets[0]);
                CHECK(d->triangle.fvf == fvf);
                for (j=0;j<3;++j) {
                    U at = d->vertex_offsets[j];
                    CHECK(bytes >= stride && at <= bytes - stride);
                    CHECK((d->triangle.v[j].x & 255u) == v[at]);
                    CHECK((d->triangle.v[j].argb >> 24) == v[at+(stride==20?19:15)]);
                }
            } else {
                const j19_dp2_rect *r = &events[i].data.clear.rect;
                CHECK(events[i].kind == J19_DP2_CLEAR);
                CHECK(r->left < r->right && r->right <= ctx.width);
                CHECK(r->top < r->bottom && r->bottom <= ctx.height);
            }
        }
    }
    for (i=count;i<8;++i) CHECK(!memcmp(events+i,sentinel+i,sizeof(events[i])));
    ++event_checks;
    return rc;
}

static void test_indexed_topology(void)
{
    /* WDK examples, including a nonzero base, a repeated vertex and a
     * non-DWORD aligned following command. All indices are WORDs. */
    B strip[]={20,0,3,0,0,0, 1,0,3,0,6,0,4,0,5,0};
    B fan[]={22,0,3,0,4,0, 3,0,0,0,1,0,2,0,5,0};
    B mixed[]={20,0,2,0,0,0, 0,0,0,0,1,0,2,0, 22,0,1,0,1,0, 1,0,0,0,2,0};
    static const U want[][3]={{1,3,6},{3,4,6},{6,4,5},{4,5,7},{5,6,7},{6,9,7}};
    CHECK(!j19_dp2_init(&ctx,64,64));
    for (U k=0;k<2;k++) {
        B *packet=k?fan:strip;
        U stride=k?16:20, fvf=k?0x42:0x44;
        CHECK(!batch(packet,16,160,fvf,3) && count==3);
        for (U i=0;i<3;i++) for (U j=0;j<3;j++)
            CHECK(events[i].data.draw.vertex_offsets[j]==want[k*3+i][j]*stride);
        for (U n=1;n<16;n++) CHECK(batch(packet,n,160,fvf,3)==J19_DP2_TRUNCATED);
        CHECK(batch(packet,16,160,fvf,2)==J19_DP2_CAPACITY);
        CHECK(batch(packet,16,k?159:139,fvf,3)==J19_DP2_VERTEX_RANGE);
        packet[4]=packet[5]=255;
        CHECK(batch(packet,16,160,fvf,3)==J19_DP2_VERTEX_RANGE);
        packet[2]=packet[3]=255;
        CHECK(batch(packet,16,160,fvf,3)==J19_DP2_TRUNCATED);
    }
    CHECK(!batch(mixed,sizeof mixed,64,0x42,3) && count==3);
    CHECK(events[2].command_offset==14 && events[2].data.draw.vertex_offsets[0]==16);
    mixed[25]=1;
    CHECK(batch(mixed,sizeof mixed,64,0x42,3)==J19_DP2_VERTEX_RANGE && offset==14);
}

static void test_fixed_shader(void)
{
    B vs[]={47,0,1,0,D(0x42),56,0,1,0,D(0)};
    B um[]={50,0,1,0,D(0),D(16),52,0,1,0,D(4),D(0),D(1)};
    CHECK(!j19_dp2_init(&ctx,64,64));
    CHECK(!batch(vs,sizeof vs,0,0x42,0));
    CHECK(!batch(um,sizeof um,48,0x42,1) && count==1);
    vs[12]=7;
    CHECK(batch(vs,sizeof vs,0,0x42,0)==J19_DP2_UNSUPPORTED && offset==8);
    vs[12]=0; vs[4]=0;
    CHECK(!batch(vs,sizeof vs,0,0x42,0) && !ctx.stream_stride);
    CHECK(batch(um,sizeof um,48,0x42,1)==J19_DP2_STREAM);
    vs[4]=0x44;
    CHECK(batch(vs,sizeof vs,0,0x42,0)==J19_DP2_STREAM);
    vs[4]=0x43;
    CHECK(batch(vs,sizeof vs,0,0x42,0)==J19_DP2_UNSUPPORTED);
    vs[4]=0x42;
    CHECK(batch(vs,7,0,0x42,0)==J19_DP2_TRUNCATED);
    CHECK(!batch(vs,sizeof vs,0,0x42,0));
    CHECK(!batch(um,sizeof um,48,0x42,1));
    CHECK(!j19_dp2_init(&ctx,64,64));
}

static void test_texture_stage(void)
{
    B packet[]={
        25,0,6,0, 0,0,0,0,D(17), 0,0,13,0,D(3), 0,0,14,0,D(2),
        0,0,17,0,D(2), 0,0,16,0,D(1), 1,0,1,0,D(1),
        47,0,1,0,D(0x142), 50,0,1,0,D(0),D(24),
        52,0,1,0,D(5),D(0),D(2),
        25,0,2,0, 0,0,0,0,D(18), 0,0,4,0,D(4),
        22,0,1,0, 1,0, 0,0,1,0,2,0};
    CHECK(!j19_dp2_init(&ctx,64,64));
    CHECK(decode(packet,sizeof packet,96,0x142,3)==J19_DP2_UNSUPPORTED);
    CHECK(!batch(packet,sizeof packet,96,0x142,3) && count==3);
    for (U i=0;i<3;i++) {
        j19_dp2_draw *d=&events[i].data.draw;
        CHECK(d->texture.handle==(i<2?17u:18u));
        CHECK(j19_stage_mode(&d->triangle.state,&d->texture)==(i<2?J19_TEX_RGB:J19_TEX_RGBA));
        CHECK(d->texture.address_u==3 && d->texture.address_v==2);
        CHECK(d->texture.min_filter==2 && d->texture.mag_filter==1);
        for (U j=0;j<3;j++) {
            U a=d->vertex_offsets[j];
            CHECK(!d->triangle.v[j].rhw && (d->triangle.v[j].argb&255)==v[a+12]);
            CHECK((d->uv[j][0]&255)==v[a+16] && (d->uv[j][1]&255)==v[a+20]);
        }
    }
    CHECK(batch(packet,sizeof packet,95,0x142,3)==J19_DP2_VERTEX_RANGE);
    CHECK(batch(packet,sizeof packet-1,96,0x142,3)==J19_DP2_TRUNCATED);
    packet[16]=4;
    CHECK(batch(packet,sizeof packet,96,0x142,3)==J19_DP2_UNSUPPORTED);
    packet[16]=3; packet[46]=1; packet[48]=4;
    CHECK(batch(packet,sizeof packet,96,0x142,3)==J19_DP2_UNSUPPORTED);
    CHECK(!j19_dp2_init(&ctx,64,64));
}

static void test_indexed(void)
{
    /* The two examples in Microsoft's D3DHAL_DP2INDEXEDTRIANGLELIST docs. */
    static const B direct[] = {3,0,2,0, 3,0,4,0,5,0,0,7, 0,0,1,0,2,0,0,7};
    static const B relative[] = {26,0,2,0, 2,0, 3,0,4,0,5,0, 0,0,1,0,2,0};
    static const B sparse[] = {3,0,1,0, 7,0,2,0,7,0,0,5};
    static const B wrap[] = {26,0,1,0, 255,255, 1,0,2,0,3,0};
    B b[32];
    U i, j;
    CHECK(!j19_dp2_init(&ctx,640,480));
    CHECK(!decode(direct,sizeof direct,96,0x42,2) && count==2);
    CHECK(out[0].vertex_offset==48 && out[1].vertex_offset==0);
    CHECK(!decode(relative,sizeof relative,128,0x42,2) && count==2);
    CHECK(out[0].vertex_offset==80 && out[1].vertex_offset==32);
    CHECK(!batch(direct,sizeof direct,96,0x42,2));
    CHECK(count==2 && events[0].data.draw.edge_flags==J19_EDGE_ALL);
    for (i=0;i<2;++i) for (j=0;j<3;++j)
        CHECK(events[i].data.draw.vertex_offsets[j] == (3-3*i+j)*16);
    CHECK(!batch(relative,sizeof relative,160,0x44,2));
    for (i=0;i<2;++i) for (j=0;j<3;++j)
        CHECK(events[i].data.draw.vertex_offsets[j] == (5-3*i+j)*20);
    CHECK(events[1].data.draw.edge_flags == J19_EDGE_ALL);
    CHECK(!batch(sparse,sizeof sparse,128,0x42,1));
    CHECK(events[0].data.draw.edge_flags==0x500);
    CHECK(events[0].data.draw.vertex_offsets[1]==32 && events[0].data.draw.vertex_offsets[2]==112);
    CHECK(batch(wrap,sizeof wrap,128,0x42,1)==J19_DP2_VERTEX_RANGE);
    CHECK(batch(relative,sizeof relative,159,0x44,2)==J19_DP2_VERTEX_RANGE);
    CHECK(batch(direct,sizeof direct,95,0x42,2)==J19_DP2_VERTEX_RANGE);
    CHECK(batch(relative,sizeof relative,160,0x44,1)==J19_DP2_CAPACITY);
    for (i=1;i<sizeof direct;++i)
        CHECK(batch(direct,i,128,0x42,2)==J19_DP2_TRUNCATED);
    for (i=1;i<sizeof relative;++i)
        CHECK(batch(relative,i,128,0x42,2)==J19_DP2_TRUNCATED);
    for (i=0;i<3;++i) {
        memcpy(b,direct,sizeof direct);
        b[12+2*i] = 6;
        CHECK(batch(b,sizeof direct,96,0x42,2)==J19_DP2_VERTEX_RANGE);
        memcpy(b,relative,sizeof relative);
        b[12+2*i] = 6;
        CHECK(batch(b,sizeof relative,128,0x42,2)==J19_DP2_VERTEX_RANGE);
    }
    memcpy(b,direct,sizeof direct);
    b[18]=1;
    CHECK(batch(b,sizeof direct,96,0x42,2)==J19_DP2_BAD_STATE);
    b[2]=b[3]=255;
    CHECK(batch(b,sizeof direct,96,0x42,2)==J19_DP2_TRUNCATED);
    /* A sum exceeding 65535 is valid if the actual input span is large enough. */
    {
        U length = 65539u * 16;
        B *large = (B *)calloc(1,length);
        CHECK(large != NULL);
        large[65538u*16] = 42;
        CHECK(!j19_dp2_decode(wrap,sizeof wrap,large,length,0x42,out,1,&count,&offset));
        CHECK(out[0].vertex_offset==65536u*16 && out[0].v[2].x==42);
        free(large);
    }
}

static void test_context(void)
{
    static const B initial[] = {
        50,0,1,0, D(0),D(16),
        8,0,9,0, D(7),D(0),D(22),D(1),D(137),D(0),D(8),D(3),D(9),D(2),
        D(14),D(1),D(23),D(4),D(27),D(0),D(168),D(15),
        25,0,2,0, D(0x20000),D(0), D(0x10000),D(2)
    };
    static const B series[] = {
        52,0,1,0, D(4),D(0),D(1),
        8,0,2,0, D(22),D(2), D(27),D(1),
        42,0,0,0, D(9),D(0xff120034u),D(0),D(0),
        26,0,1,0, 1,0, 2,0,0,0,1,0
    };
    static const B rebound[] = {
        50,0,1,0, D(0),D(20), 59,0,1,0, D(4),D(0),D(1), 8,0,1,0, D(27),D(2)
    };
    static const B bad[][2] = {{8,0},{8,4},{9,0},{9,3},{14,2},{23,0},{23,9},{27,2},{168,16}};
    B b[128];
    U i;
    const j19_dp2_draw *a;
    CHECK(!j19_dp2_init(&ctx,64,32));
    CHECK(batch(series,sizeof series,64,0x42,3)==J19_DP2_STREAM);
    CHECK(!batch(initial,sizeof initial,0,0x42,0) && !count);
    CHECK(ctx.state.known==31 && ctx.extra.known==63 && ctx.stream_stride==16);
    CHECK(ctx.extra.fillmode==3 && ctx.extra.shademode==2 && ctx.extra.zwriteenable==1);
    CHECK(ctx.extra.zfunc==4 && ctx.extra.colorwriteenable==15);
    CHECK(batch(series,sizeof series,64,0x42,2)==J19_DP2_CAPACITY && offset==56);
    CHECK(batch(series,sizeof series,63,0x42,3)==J19_DP2_VERTEX_RANGE && offset==56);
    CHECK(batch(series,sizeof series,80,0x44,3)==J19_DP2_STREAM);
    CHECK(batch(rebound,sizeof rebound,60,0x44,1)==J19_DP2_BAD_STATE && offset==28);
    CHECK(ctx.stream_stride==16);
    memcpy(b,series,sizeof series);
    memset(b+sizeof series,0xff,4);
    CHECK(batch(b,sizeof series+4,64,0x42,4)==J19_DP2_UNSUPPORTED && offset==sizeof series);
    CHECK(!batch(series,sizeof series,64,0x42,3) && count==3);
    a=&events[0].data.draw;
    CHECK(a->extra.alphablendenable==0 && a->triangle.state.cullmode==1);
    CHECK(events[1].kind==J19_DP2_CLEAR && events[1].command_offset==36);
    CHECK(events[1].data.clear.argb==0xff120034u && events[1].data.clear.rect.bottom==32);
    CHECK(events[2].kind==J19_DP2_DRAW && events[2].data.draw.vertex_offsets[0]==48);
    CHECK(events[2].data.draw.extra.alphablendenable==1 && ctx.state.cullmode==2);
    CHECK(!batch(series,16,48,0x42,1));
    CHECK(events[0].data.draw.extra.alphablendenable==1);
    CHECK(events[0].data.draw.triangle.state.cullmode==2);
    CHECK(!batch(rebound,28,60,0x44,1) && ctx.stream_stride==20);
    CHECK(batch(series,16,48,0x42,1)==J19_DP2_STREAM);
    for (i=0;i<sizeof bad / sizeof bad[0];++i) {
        memset(b,0,12);
        b[0]=8; b[2]=1; b[4]=bad[i][0]; b[8]=bad[i][1];
        CHECK(batch(b,12,0,0x42,0)==J19_DP2_BAD_STATE);
    }
    CHECK(j19_dp2_decode_events(&ctx,NULL,0,NULL,0,0x42,events,UINT_MAX,
                                &count,&offset)==J19_DP2_ARGUMENT);
    CHECK(j19_dp2_decode_events(NULL,NULL,0,NULL,0,0x42,events,1,
                                &count,&offset)==J19_DP2_ARGUMENT);
    CHECK(j19_dp2_init(&ctx,0,8)==J19_DP2_ARGUMENT);
    CHECK(j19_dp2_init(&ctx,8,0x80000000u)==J19_DP2_ARGUMENT);
    CHECK(ctx.stream_stride==20);
    ctx.viewport.right=65;
    CHECK(batch(NULL,0,0,0x42,0)==J19_DP2_ARGUMENT);
}

static void test_mutations(void)
{
    static const B seed[] = {
        8,0,3,0, D(8),D(3),D(22),D(1),D(14),D(0),
        28,0,1,0, D(2),D(1),D(56),D(28),
        42,0,1,0, D(9),D(0x01020304),D(0),D(0), D(1),D(2),D(16),D(12),
        3,0,1,0, 2,0,1,0,3,0,0,1,
        26,0,1,0, 2,0, 1,0,0,0,2,0,
        50,0,1,0, D(0),D(16),
        52,0,1,0, D(4),D(1),D(2)
    };
    B b[sizeof seed];
    U i, bit;
    CHECK(!j19_dp2_init(&ctx,64,32));
    CHECK(!batch(seed,sizeof seed,112,0x42,5) && count==5);
    CHECK(events[1].data.draw.viewport.left==2 && events[4].data.draw.viewport.bottom==29);
    for (i=0;i<sizeof seed;++i) {
        for (bit=0;bit<8;++bit) {
            memcpy(b,seed,sizeof seed);
            b[i]^=(B)(1u<<bit);
            CHECK(!j19_dp2_init(&ctx,64,32));
            /* A bit flip can leave the input valid. Check either result
             * using batch's range, state rollback, and output guards. */
            (void)batch(b,sizeof b,112,0x42,5);
        }
    }
}

static void test_clear(void)
{
    static const B vp[] = {28,0,1,0, D(4),D(8),D(20),D(16)};
    static const B full[] = {42,0,0,0, D(9),D(0xaabbccddu),D(0x3f800000),D(0)};
    static const B clips[] = {
        42,0,4,0, D(9),D(0x1234),D(0),D(0),
        D(0x80000000u),D(0xffffffffu),D(10),D(12),
        D(24),D(10),D(28),D(15),
        D(13),D(16),D(0x7fffffffu),D(27),
        D(0xfffffff0u),D(4),D(0xffffffffu),D(8)
    };
    static const B plain[] = {42,0,1,0, D(1),D(0x5678),D(0),D(0),
                              D(0),D(0),D(64),D(32)};
    B b[128];
    U i;
    j19_dp2_rect r;
    CHECK(!j19_dp2_init(&ctx,64,32));
    CHECK(decode(plain,sizeof plain,0,0x42,1)==J19_DP2_UNSUPPORTED);
    memcpy(b,vp,sizeof vp);
    memcpy(b+sizeof vp,clips,sizeof clips);
    CHECK(batch(b,sizeof vp+sizeof clips,0,0x42,1)==J19_DP2_CAPACITY && offset==20);
    CHECK(ctx.viewport.left==0);
    CHECK(!batch(vp,sizeof vp,0,0x42,0));
    CHECK(!batch(full,sizeof full,0,0x42,1) && count==1);
    r=events[0].data.clear.rect;
    CHECK(r.left==4 && r.top==8 && r.right==24 && r.bottom==24);
    CHECK(!batch(clips,sizeof clips,0,0x42,2) && count==2);
    r=events[0].data.clear.rect;
    CHECK(r.left==4 && r.top==8 && r.right==10 && r.bottom==12);
    r=events[1].data.clear.rect;
    CHECK(r.left==13 && r.top==16 && r.right==24 && r.bottom==24);
    CHECK(!batch(plain,sizeof plain,0,0x42,1) && count==1);
    CHECK(events[0].data.clear.rect.right==64 && events[0].data.clear.rect.top==0);
    for (i=1;i<sizeof vp;++i) CHECK(batch(vp,i,0,0x42,0)==J19_DP2_TRUNCATED);
    for (i=1;i<sizeof clips;++i) CHECK(batch(clips,i,0,0x42,4)==J19_DP2_TRUNCATED);
    memcpy(b,plain,sizeof plain);
    b[28]=65;
    CHECK(batch(b,sizeof plain,0,0x42,1)==J19_DP2_BAD_STATE);
    b[28]=0;
    CHECK(batch(b,sizeof plain,0,0x42,1)==J19_DP2_BAD_STATE);
    b[2]=0;
    CHECK(batch(b,20,0,0x42,1)==J19_DP2_BAD_COUNT);
    b[4]=11;
    CHECK(batch(b,20,0,0x42,1)==J19_DP2_UNSUPPORTED);
    b[2]=b[3]=255;
    CHECK(batch(b,20,0,0x42,1)==J19_DP2_TRUNCATED);
    memcpy(b,vp,sizeof vp);
    memset(b+12,0xff,4);
    CHECK(batch(b,sizeof vp,0,0x42,0)==J19_DP2_BAD_STATE);
    b[2]=2;
    CHECK(batch(b,sizeof vp,0,0x42,0)==J19_DP2_BAD_COUNT);
}


static void test_topology(void)
{
    B strip[]={19,0,3,0, 1,0};
    B fan[]={21,0,3,0, 1,0};
    B modern[]={50,0,1,0,D(0),D(16),
                52,0,2,0,D(5),D(1),D(2), D(6),D(2),D(2)};
    B at_byte[]={50,0,1,0,D(0),D(20),59,0,1,0,D(6),D(4),D(3)};
    U expected_strip[][3]={{16,32,48},{32,64,48},{48,64,80}};
    U expected_fan[][3]={{32,48,16},{48,64,16},{64,80,16}};
    CHECK(!j19_dp2_init(&ctx,64,64));
    CHECK(!batch(strip,sizeof strip,96,0x42,3) && count==3);
    for (U i=0;i<3;i++)
        CHECK(!memcmp(events[i].data.draw.vertex_offsets,expected_strip[i],12));
    CHECK(!batch(fan,sizeof fan,96,0x42,3) && count==3);
    for (U i=0;i<3;i++)
        CHECK(!memcmp(events[i].data.draw.vertex_offsets,expected_fan[i],12));
    CHECK(batch(fan,sizeof fan,95,0x42,3)==J19_DP2_VERTEX_RANGE);
    CHECK(batch(strip,sizeof strip,96,0x42,2)==J19_DP2_CAPACITY);
    CHECK(batch(strip,sizeof strip-1,96,0x42,3)==J19_DP2_TRUNCATED);
    CHECK(!batch(modern,sizeof modern,96,0x42,4) && count==4);
    CHECK(!memcmp(events[1].data.draw.vertex_offsets,expected_strip[1],12));
    CHECK(events[3].data.draw.vertex_offsets[2]==32);
    memset(modern+36,0xff,4);
    CHECK(batch(modern,sizeof modern,96,0x42,4)==J19_DP2_VERTEX_RANGE && offset==12);
    CHECK(!batch(at_byte,sizeof at_byte,104,0x44,3) && count==3);
    CHECK(events[2].data.draw.vertex_offsets[0]==64 && events[2].data.draw.vertex_offsets[2]==4);
    CHECK(batch(at_byte,sizeof at_byte,103,0x44,3)==J19_DP2_VERTEX_RANGE);
    CHECK(!decode(fan,sizeof fan,96,0x42,3) && out[0].vertex_offset==32);
}

static void test_transform(void)
{
    B matrix[72]={36,0,1,0,D(256)};
    B tri[]={18,0,1,0,0,0};
    B stream[84];
    CHECK(!j19_dp2_init(&ctx,64,64) && !ctx.transforms.known);
    for (U i=0; i<16; ++i) {
        U bits=i%5==0 ? 0x3f800000u : 0;
        CHECK(ctx.transforms.view[i]==bits && ctx.transforms.projection[i]==bits &&
              ctx.transforms.world[i]==bits);
        matrix[8+i*4+2]=(B)(bits>>16); matrix[8+i*4+3]=(B)(bits>>24);
    }
    matrix[58]=0x80; matrix[59]=0xbf; /* m41 = -1 */
    memcpy(stream,tri,6); memcpy(stream+6,matrix,72); memcpy(stream+78,tri,6);
    CHECK(!batch(stream,sizeof stream,48,0x42,2) && count==2);
    CHECK(!events[0].data.draw.transforms.known && !events[0].data.draw.transforms.world[12]);
    CHECK(events[1].data.draw.transforms.known==J19_HAS_WORLD &&
          events[1].data.draw.transforms.world[12]==0xbf800000u);
    CHECK(ctx.transforms.world[12]==0xbf800000u);
    CHECK(decode(matrix,sizeof matrix,48,0x42,1)==J19_DP2_UNSUPPORTED);
    for (U n=1;n<sizeof matrix;n++) CHECK(batch(matrix,n,0,0x42,0)==J19_DP2_TRUNCATED);
    matrix[5]=0; matrix[4]=1;
    CHECK(!batch(matrix,sizeof matrix,0,0x42,0));
    matrix[4]=2;
    CHECK(!batch(matrix,sizeof matrix,0,0x42,0));
    matrix[4]=3;
    CHECK(!batch(matrix,sizeof matrix,0,0x42,0));
    CHECK(ctx.transforms.known==7 && ctx.transforms.projection[12]==ctx.transforms.view[12]);
    matrix[4]=4;
    CHECK(batch(matrix,sizeof matrix,0,0x42,0)==J19_DP2_UNSUPPORTED);
    matrix[4]=3; matrix[71]=0x7f;
    CHECK(batch(matrix,sizeof matrix,0,0x42,0)==J19_DP2_BAD_STATE);
    stream[77]=0xff; stream[76]=0xc0;
    CHECK(batch(stream,sizeof stream,48,0x42,2)==J19_DP2_BAD_STATE && offset==6);
}

int main(void)
{
    static const B legacy[] = {
        8,0xfe,3,0, D(7),D(0), D(22),D(1), D(137),D(0),
        25,0,2,0, D(0x20000),D(0), D(0x10000),D(2),
        18,0,2,0, 2,0,
        8,0,1,0, D(22),D(3),
        18,0,1,0, 0,0
    };
    static const B modern[] = {
        50,0,1,0, D(0),D(16),
        52,0,2,0, D(4),D(1),D(1), D(4),D(3),D(2)
    };
    static const B transformed[] = {
        50,0,1,0, D(0),D(20), 59,0,1,0, D(4),D(4),D(1)
    };
    B b[128];
    U i;
    for (i=0;i<sizeof(v);++i) v[i]=(B)i;
    CHECK(!decode(legacy,sizeof(legacy),128,0x42,3));
    CHECK(count==3 && out[0].vertex_offset==32 && out[1].vertex_offset==80);
    CHECK(out[0].state.known==31 && out[1].state.cullmode==1 && out[2].state.cullmode==3);
    CHECK(out[1].v[2].argb==0x7f7e7d7cu && out[1].v[2].rhw==0 && out[2].command_offset==66);
    CHECK(decode(legacy,sizeof(legacy),127,0x42,3)==J19_DP2_VERTEX_RANGE && offset==48);
    CHECK(decode(legacy,sizeof(legacy),128,0x42,2)==J19_DP2_CAPACITY && offset==66);
    CHECK(!decode(modern,sizeof(modern),144,0x42,3));
    CHECK(count==3 && out[0].v[0].x==0x13121110u && out[2].vertex_offset==96);
    CHECK(!decode(transformed,sizeof(transformed),64,0x44,1));
    CHECK(out[0].v[0].x==0x07060504u && out[0].v[0].rhw==0x13121110u);
    CHECK(out[0].v[2].argb==0x3f3e3d3cu && out[0].fvf==0x44);
    CHECK(decode(transformed,sizeof(transformed),63,0x44,1)==J19_DP2_VERTEX_RANGE);
    CHECK(decode(modern+12,sizeof(modern)-12,144,0x42,3)==J19_DP2_STREAM);
    CHECK(decode(modern,sizeof(modern),144,0x44,3)==J19_DP2_STREAM);
    CHECK(decode(modern,sizeof(modern),144,0x112,3)==J19_DP2_UNSUPPORTED);
    for (i=1;i<sizeof(modern);++i) {
        if (i==12) CHECK(!decode(modern,i,144,0x42,0) && !count);
        else CHECK(decode(modern,i,144,0x42,3)==J19_DP2_TRUNCATED);
    }
    for (i=1;i<sizeof(legacy);++i) {
        if (i==28 || i==48 || i==54 || i==66) continue;
        CHECK(decode(legacy,i,128,0x42,3)==J19_DP2_TRUNCATED);
    }
    memcpy(b+1,modern,sizeof(modern));
    CHECK(!decode(b+1,sizeof(modern),144,0x42,3));
    memcpy(b,modern,sizeof(modern));
    b[sizeof(modern)]=0xff;
    CHECK(decode(b,sizeof(modern)+1,144,0x42,3)==J19_DP2_TRUNCATED && offset==40);
    memset(b+36,255,4);
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_VERTEX_RANGE);
    memset(b+36,0,4);
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_BAD_COUNT);
    memset(b+20,255,4);
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_VERTEX_RANGE);
    b[16]=3;
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_UNSUPPORTED);
    b[4]=1;
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_STREAM);
    memcpy(b,legacy,sizeof(legacy));
    b[62]=4;
    CHECK(decode(b,72,128,0x42,3)==J19_DP2_BAD_STATE && offset==54);
    b[54]=99;
    CHECK(decode(b,72,128,0x42,3)==J19_DP2_UNSUPPORTED && offset==54);
    b[2]=b[3]=255;
    CHECK(decode(b,72,128,0x42,3)==J19_DP2_TRUNCATED);
    CHECK(decode(NULL,1,0,0x42,0)==J19_DP2_ARGUMENT);
    CHECK(!decode(NULL,0,0,0x42,0));
    CHECK(j19_dp2_decode(legacy,72,NULL,128,0x42,out,3,&count,&offset)==J19_DP2_ARGUMENT);
    CHECK(j19_dp2_decode(legacy,72,v,128,0x42,out,UINT_MAX,&count,&offset)==J19_DP2_ARGUMENT);
    test_indexed(); test_indexed_topology(); test_fixed_shader(); test_texture_stage();
    test_context();
    test_clear();
    test_topology();
    test_transform();
    test_mutations();
    printf("DP2 events PASS (%u guarded decodes)\n", event_checks);
    printf("DP2 PASS (%u guarded decodes + argument checks)\n", checks);
    return 0;
}
