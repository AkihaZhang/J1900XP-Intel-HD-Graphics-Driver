/* Intel Valleyview PRM Vol. 2b pp. 574-575, 626-631, Vol. 9 pp. 30-33.
 * Each success encodes one XY command, not an executable batch. */
#include "j19_blt.h"

#define CLIENT_2D          (2u << 29)
#define XY_COLOR_BLT       (0x50u << 22)
#define XY_SRC_COPY_BLT    (0x53u << 22)
#define XY_SRC_CHROMA_BLT  (0x73u << 22)
/* Command DW0[19:17], value 001 from BR00 (VLV PRM Vol. 2d p.29).
 * Generic BR00 bit positions do not describe the XY packet. */
#define KEY_SOURCE_RGB     (1u << 17)
#define WRITE_ALPHA_RGB    (3u << 20)
#define DEPTH_32           (3u << 24)
#define ROP_PATCOPY        (0xf0u << 16)
#define ROP_SRCCOPY        (0xccu << 16)
#define VLV_GTT_LIMIT      0x80000000u
#define MAX_POSITIVE_I16   0x7fffu

static int surface_ok(const j19_blt_surface *fb)
{
    if (!fb || (fb->format != J19_BLT_LINEAR_XRGB8888 && fb->format != J19_BLT_LINEAR_RGB565))
        return 0;

    /* Keep the entire allocation in a bounded GPU address space. Require a
     * page-aligned allocation, sufficient even for the last row of padding. */
    if ((fb->gpu_base | fb->mapped_bytes | fb->gtt_bytes) & 4095u)
        return 0;
    if (fb->gtt_bytes > VLV_GTT_LIMIT || fb->gpu_base >= fb->gtt_bytes ||
        fb->mapped_bytes > fb->gtt_bytes - fb->gpu_base)
        return 0;

    /* Positive signed pitch, in bytes for untiled surfaces. Require 64-byte strides. */
    if (!fb->width || !fb->height || fb->height > MAX_POSITIVE_I16 ||
        fb->pitch_bytes > MAX_POSITIVE_I16 || (fb->pitch_bytes & 63u) ||
        fb->width > fb->pitch_bytes / (fb->format == J19_BLT_LINEAR_RGB565 ? 2u : 4u))
        return 0;
    /* Both factors are <= 32767. The unsigned product cannot overflow. */
    return fb->pitch_bytes * fb->height <= fb->mapped_bytes;
}

static int fits(const j19_blt_surface *fb, j19_blt_u32 x, j19_blt_u32 y,
                j19_blt_u32 w, j19_blt_u32 h)
{
    return w && h && x < fb->width && y < fb->height &&
           w <= fb->width - x && h <= fb->height - y;
}

static j19_blt_u32 xy(j19_blt_u32 x, j19_blt_u32 y)
{
    return (y << 16) | x;
}

static void put_destination(const j19_blt_surface *fb, j19_blt_rect dst,
                            j19_blt_u32 *out)
{
    out[2] = xy(dst.x, dst.y);
    out[3] = xy(dst.x + dst.width, dst.y + dst.height);
    out[4] = fb->gpu_base;
}

j19_blt_u32 j19_blt_fill(const j19_blt_surface *fb, j19_blt_rect dst,
                         j19_blt_u32 pixel, j19_blt_u32 *out,
                         j19_blt_u32 capacity_dwords)
{
    if (!out || capacity_dwords < J19_BLT_FILL_DWORDS || !surface_ok(fb) ||
        !fits(fb, dst.x, dst.y, dst.width, dst.height))
        return 0;

    if (fb->format == J19_BLT_LINEAR_RGB565 && pixel > 65535u) return 0;
    out[0] = CLIENT_2D | XY_COLOR_BLT |
             (fb->format == J19_BLT_LINEAR_RGB565 ? 0u : WRITE_ALPHA_RGB) |
             (J19_BLT_FILL_DWORDS - 2u);
    out[1] = (fb->format == J19_BLT_LINEAR_RGB565 ? 1u << 24 : DEPTH_32) |
             ROP_PATCOPY | fb->pitch_bytes;
    put_destination(fb, dst, out);
    out[5] = pixel;
    return J19_BLT_FILL_DWORDS;
}

static j19_blt_u32 copy_packet(const j19_blt_surface *fb, j19_blt_rect dst,
                                const j19_blt_surface *src, j19_blt_u32 sx,
                                j19_blt_u32 sy, j19_blt_u32 *out, j19_blt_u32 cap)
{
    if (!out || cap < J19_BLT_COPY_DWORDS || !surface_ok(fb) || !surface_ok(src) ||
        fb->format != src->format || fb->gtt_bytes != src->gtt_bytes ||
        !fits(fb,dst.x,dst.y,dst.width,dst.height) ||
        !fits(src,sx,sy,dst.width,dst.height)) return 0;
    if (fb != src && fb->gpu_base < src->gpu_base + src->mapped_bytes &&
        src->gpu_base < fb->gpu_base + fb->mapped_bytes) return 0;
    out[0] = CLIENT_2D | XY_SRC_COPY_BLT |
             (fb->format == J19_BLT_LINEAR_RGB565 ? 0u : WRITE_ALPHA_RGB) |
             (J19_BLT_COPY_DWORDS - 2u);
    out[1] = (fb->format == J19_BLT_LINEAR_RGB565 ? 1u << 24 : DEPTH_32) |
             ROP_SRCCOPY | fb->pitch_bytes;
    put_destination(fb,dst,out);
    out[5] = xy(sx,sy);
    out[6] = src->pitch_bytes;
    out[7] = src->gpu_base;
    return J19_BLT_COPY_DWORDS;
}

j19_blt_u32 j19_blt_copy(const j19_blt_surface *fb, j19_blt_rect dst,
                         j19_blt_u32 sx, j19_blt_u32 sy, j19_blt_u32 *out,
                         j19_blt_u32 capacity_dwords)
{
    return copy_packet(fb,dst,fb,sx,sy,out,capacity_dwords);
}

j19_blt_u32 j19_blt_transfer(const j19_blt_surface *fb, j19_blt_rect dst,
                             const j19_blt_surface *src, j19_blt_u32 sx,
                             j19_blt_u32 sy, j19_blt_u32 *out,
                             j19_blt_u32 capacity_dwords)
{
    if (fb==src) return 0;
    return copy_packet(fb,dst,src,sx,sy,out,capacity_dwords);
}

j19_blt_u32 j19_blt_key(const j19_blt_surface *fb,j19_blt_rect dst,
                        const j19_blt_surface *src,j19_blt_u32 sx,j19_blt_u32 sy,
                        j19_blt_u32 key,j19_blt_u32 *out,j19_blt_u32 cap)
{
    if (!fb || cap<J19_BLT_KEY_DWORDS ||
        key>(fb->format==J19_BLT_LINEAR_RGB565?0xffffu:0xffffffu) ||
        !copy_packet(fb,dst,src,sx,sy,out,cap)) return 0;
    out[0]=CLIENT_2D|XY_SRC_CHROMA_BLT|KEY_SOURCE_RGB|
           (fb->format==J19_BLT_LINEAR_RGB565?0u:WRITE_ALPHA_RGB)|(J19_BLT_KEY_DWORDS-2);
    out[8]=out[9]=key;
    return J19_BLT_KEY_DWORDS;
}
