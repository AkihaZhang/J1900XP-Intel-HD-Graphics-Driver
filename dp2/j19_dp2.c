#include "j19_dp2.h"

typedef j19_u32 U;
typedef unsigned char B;

/* Numeric D3DDP2OP_* constants from Microsoft's WDK. */
enum { RS = 8, TRI = 18, TSS = 25, STREAM_UM = 50, DRAW = 52, DRAW2 = 59 };

static U word(const B *p)
{
    return (U)p[0] | ((U)p[1] << 8);
}

static U dword(const B *p)
{
    return word(p) | (word(p + 2) << 16);
}

static int state_change(j19_dp2_state *s, U op, const B *p)
{
    U key = dword(p), value = dword(p + 4);
    if (op == TSS) {
        if (word(p) != 0) return J19_DP2_UNSUPPORTED;
        key = word(p + 2);
        if (key == 1 && value == 2) s->known |= J19_HAS_SELECTARG1;
        else if (key == 2 && value == 0) s->known |= J19_HAS_DIFFUSE;
        else return J19_DP2_UNSUPPORTED;
    } else if (key == 7) {
        if (value > 2) return J19_DP2_BAD_STATE;
        s->zenable = value;
        s->known |= J19_HAS_ZENABLE;
    } else if (key == 22) {
        if (value < 1 || value > 3) return J19_DP2_BAD_STATE;
        s->cullmode = value;
        s->known |= J19_HAS_CULLMODE;
    } else if (key == 137) {
        if (value > 1) return J19_DP2_BAD_STATE;
        s->lighting = value;
        s->known |= J19_HAS_LIGHTING;
    } else return J19_DP2_UNSUPPORTED;
    return J19_DP2_OK;
}

static void unpack(j19_dp2_triangle *t, const B *v, U stride, U pos, U start,
                   const j19_dp2_state *s)
{
    U i;
    t->command_offset = pos;
    t->vertex_offset = start;
    t->fvf = stride == 16 ? J19_XYZ_DIFFUSE : J19_XYZRHW_DIFFUSE;
    t->state = *s;
    for (i = 0; i < 3; ++i) {
        const B *p = v + start + i * stride;
        t->v[i].x = dword(p);
        t->v[i].y = dword(p + 4);
        t->v[i].z = dword(p + 8);
        t->v[i].rhw = stride == 20 ? dword(p + 12) : 0;
        t->v[i].argb = dword(p + stride - 4);
    }
}

static int walk(const B *c, U n, const B *v, U bytes, U stride,
                j19_dp2_triangle *out, U cap, U *written, U *offset)
{
    U at = 0, total = 0, stream = 0;
    j19_dp2_state state = {0, 0, 0, 0};
    while (at < n) {
        U op, count, i, records;
        *offset = at;
        if (n - at < 4) return J19_DP2_TRUNCATED;
        op = c[at];
        count = word(c + at + 2); /* bReserved is explicitly ignored. */
        at += 4;
        if (!count) return J19_DP2_BAD_COUNT;
        if (op == RS || op == TSS) {
            if (count > (n - at) / 8) return J19_DP2_TRUNCATED;
            for (i = 0; i < count; ++i, at += 8) {
                int rc = state_change(&state, op, c + at);
                if (rc != J19_DP2_OK) return rc;
            }
            continue;
        }
        if (op == STREAM_UM) {
            if (count != 1) return J19_DP2_BAD_COUNT;
            if (n - at < 8) return J19_DP2_TRUNCATED;
            if (dword(c + at) || dword(c + at + 4) != stride)
                return J19_DP2_STREAM;
            stream = 1;
            at += 8;
            continue;
        }
        if (op == TRI) {
            if (n - at < 2) return J19_DP2_TRUNCATED;
            records = 1; /* One WORD start index for the entire list. */
        } else if (op == DRAW || op == DRAW2) {
            if (count > (n - at) / 12) return J19_DP2_TRUNCATED;
            if (!stream || (op == DRAW2 && stride != 20))
                return J19_DP2_STREAM;
            records = count;
        } else return J19_DP2_UNSUPPORTED;
        for (i = 0; i < records; ++i) {
            U start, tris, j;
            if (op == TRI) {
                start = word(c + at);
                tris = count;
                at += 2;
            } else {
                if (dword(c + at) != 4) return J19_DP2_UNSUPPORTED;
                start = dword(c + at + 4);
                tris = dword(c + at + 8);
                if (!tris) return J19_DP2_BAD_COUNT;
                at += 12;
            }
            /* DRAW2 uses a byte offset. TRI and DRAW use vertex indices. */
            if (op != DRAW2) {
                if (start > bytes / stride) return J19_DP2_VERTEX_RANGE;
                start *= stride;
            }
            if (start > bytes || tris > (bytes - start) / (3 * stride))
                return J19_DP2_VERTEX_RANGE;
            if (tris > cap - total) return J19_DP2_CAPACITY;
            if (out) {
                for (j = 0; j < tris; ++j)
                    unpack(out + total + j, v, stride, *offset, start + j * 3 * stride, &state);
            }
            total += tris;
        }
    }
    *offset = at;
    *written = total;
    return J19_DP2_OK;
}

int j19_dp2_decode(const B *commands, U command_bytes, const B *vertices,
                   U vertex_bytes, U fvf, j19_dp2_triangle *out, U capacity,
                   U *written, U *offset)
{
    U stride, ignored;
    int rc;
    if (!written || !offset || written == offset) return J19_DP2_ARGUMENT;
    *written = *offset = 0;
    if ((!commands && command_bytes) || (!vertices && vertex_bytes) ||
        (!out && capacity) || capacity > UINT_MAX / sizeof(*out))
        return J19_DP2_ARGUMENT;
    if (fvf == J19_XYZ_DIFFUSE) stride = 16;
    else if (fvf == J19_XYZRHW_DIFFUSE) stride = 20;
    else return J19_DP2_UNSUPPORTED;

    /* Validate the complete immutable stream before publishing any triangle. */
    rc = walk(commands, command_bytes, vertices, vertex_bytes, stride,
              0, capacity, &ignored, offset);
    if (rc != J19_DP2_OK) return rc;
    return walk(commands, command_bytes, vertices, vertex_bytes, stride,
                out, capacity, written, offset);
}
