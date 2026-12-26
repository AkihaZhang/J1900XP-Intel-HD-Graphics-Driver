/* Single-owner CPU model. No register access, mapped addresses, DMA, device
 * callbacks, user-supplied opcodes or pointers to executable batches. */
#include "j19_submit.h"
#include <stdint.h>

enum operation { JOB_FILL = 1, JOB_COPY, JOB_TRANSFER, JOB_KEY_SELF, JOB_KEY_OTHER };

#define PAGE_BYTES 4096u
#define KEEP_FREE 16u  /* keep one cache line free, including when wrapping */
#define MI_NOOP 0u
/* VLV PRM 2b pp. 462-464: BlitterCS, post-sync immediate QWord. */
#define MI_FLUSH_STORE_QW ((0x26u << 23) | (1u << 14) | 2u)
#define GGTT (1u << 2)
#define FLUSH_WORDS 4u
#define MIN_JOB (J19_BLT_FILL_DWORDS + FLUSH_WORDS)
#define MAX_JOB (J19_BLT_KEY_DWORDS + FLUSH_WORDS)
_Static_assert(sizeof(j19_word) * J19_RING_WORDS == PAGE_BYTES, "ring size");
_Static_assert((MIN_JOB | MAX_JOB) % 2u == 0, "tail must be QWord aligned");

static int separate_page(const j19_blt_surface *fb, j19_word base)
{
    return (base & (PAGE_BYTES - 1u)) == 0 && base < fb->gtt_bytes &&
           (base < fb->gpu_base || base - fb->gpu_base >= fb->mapped_bytes);
}

static int config_ok(const j19_blt_surface *fb, j19_word ring, j19_word status,
                     j19_word timeout)
{
    /* Reuse all surface bounds checks, including page-aligned FB and GTT.
     * BCS ring start requires bits 31:29 zero (VLV PRM 2c p. 279).
     * A dedicated status page also avoids the bit-5 QWord erratum. */
    const j19_blt_rect one = {0, 0, 1, 1};
    j19_word buf[J19_BLT_FILL_DWORDS];
    return fb && timeout && timeout <= 0x7fffffffu &&
           j19_blt_fill(fb, one, 0, buf, J19_BLT_FILL_DWORDS) &&
           ring != status && ring < 0x20000000u &&
           separate_page(fb, ring) && separate_page(fb, status);
}

/* Both mappings must fit in the same GGTT, use the same pixel format and
 * exclude each other and the two reserved pages. The owner must also rule
 * out physical aliases via its page allocator before binding. */
static int source_ok(const j19_queue *q, const j19_blt_surface *src)
{
    const j19_blt_rect one = {0, 0, 1, 1};
    j19_word cmd[J19_BLT_COPY_DWORDS];
    return src && j19_blt_transfer(&q->fb, one, src, 0, 0, cmd, J19_BLT_COPY_DWORDS) &&
           separate_page(src, q->ring_base) && separate_page(src, q->status_base);
}

static void restart(j19_queue *q, j19_word epoch)
{
    j19_word i;
    for (i = 0; i < J19_RING_WORDS; ++i)
        q->ring[i] = MI_NOOP;
    for (i = 0; i < J19_RING_WORDS / 2u; ++i)
        q->jobs[i] = 0;
    q->source = q->fb; /* harmless placeholder until explicitly bound */
    q->source_bound = 0;
    q->epoch = epoch;
    q->head = q->tail = q->sent = q->completed = 0;
    q->last_progress_ms = q->fault = 0;
}

int j19_submit_init(j19_queue *q, const j19_blt_surface *fb, j19_word ring_base,
                    j19_word status_base, j19_word timeout_ms)
{
    if (!q || !config_ok(fb, ring_base, status_base, timeout_ms))
        return J19_Q_BAD;
    q->fb = *fb;
    q->ring_base = ring_base;
    q->status_base = status_base;
    q->timeout_ms = timeout_ms;
    restart(q, 1);
    return J19_Q_OK;
}

int j19_submit_recover(j19_queue *q)
{
    if (!q || !q->epoch ||
        !config_ok(&q->fb, q->ring_base, q->status_base, q->timeout_ms))
        return J19_Q_BAD;
    if (q->epoch == UINT_MAX)
        return J19_Q_LIMIT;
    restart(q, q->epoch + 1);
    return J19_Q_OK;
}

static j19_word used_words(const j19_queue *q)
{
    return (J19_RING_WORDS + q->tail - q->head) % J19_RING_WORDS;
}

static int fail(j19_queue *q, int cause)
{
    q->fault = (j19_word)cause;
    return cause;
}

/* Modular millisecond clock. Caller samples more often than every 2^31 ms.
 * Additional submissions do not grant the current job more execution time. */
static int check_queue(j19_queue *q, j19_word now)
{
    j19_word used, last, elapsed;
    if (!q || !q->epoch)
        return J19_Q_BAD;
    if (q->fault == J19_Q_TIMEOUT)
        return J19_Q_TIMEOUT;
    if (q->fault || q->head >= J19_RING_WORDS || q->tail >= J19_RING_WORDS ||
        ((q->head | q->tail) & 1u) || q->completed > q->sent ||
        !config_ok(&q->fb, q->ring_base, q->status_base, q->timeout_ms) ||
        q->source_bound > 1 || (q->source_bound && !source_ok(q, &q->source)))
        return fail(q, J19_Q_CORRUPT);
    used = used_words(q);
    if (used > J19_RING_WORDS - KEEP_FREE ||
        q->sent - q->completed > used / MIN_JOB ||
        ((used == 0) != (q->sent == q->completed)))
        return fail(q, J19_Q_CORRUPT);
    last = q->last_progress_ms;
    elapsed = now >= last ? now - last : UINT_MAX - last + 1u + now;
    if (used && elapsed >= q->timeout_ms)
        return fail(q, J19_Q_TIMEOUT);
    return J19_Q_OK;
}

int j19_submit_poll(j19_queue *q, j19_fence fence, j19_word now_ms)
{
    int result = check_queue(q, now_ms);
    if (result)
        return result;
    if (fence.epoch != q->epoch || !fence.seq || fence.seq > q->sent)
        return J19_Q_STALE;
    return fence.seq <= q->completed ? J19_Q_OK : J19_Q_PENDING;
}

int j19_submit_set_source(j19_queue *q, const j19_blt_surface *source)
{
    /* This call has no time argument. It cannot reset or extend the watchdog. */
    int result = check_queue(q, q ? q->last_progress_ms : 0);
    if (result)
        return result;
    if (q->sent != q->completed)
        return J19_Q_PENDING;
    if (!source_ok(q, source))
        return J19_Q_BAD;
    q->source = *source;
    q->source_bound = 1;
    return J19_Q_OK;
}

/* Private entry point, only the typed wrappers below can insert work.
 * Calculate the full cost before modifying ring storage or sequence state. */
static int enqueue(j19_queue *q, enum operation kind, const j19_word *cmd,
                   j19_word len, j19_word now, j19_fence *out)
{
    j19_word i, at = q->tail, n = len + FLUSH_WORDS;
    j19_word left = J19_RING_WORDS - at;
    j19_word padding = left < n ? left : 0;
    if (!len || !out)
        return J19_Q_BAD;
    if (q->sent == UINT_MAX)
        return J19_Q_LIMIT;
    if (padding + n > J19_RING_WORDS - KEEP_FREE - used_words(q))
        return J19_Q_FULL;
    if (padding) {
        for (i = at; i < J19_RING_WORDS; ++i)
            q->ring[i] = MI_NOOP;
        at = 0;
    }
    q->jobs[at / 2u] = (unsigned char)kind;
    for (i = 0; i < len; ++i)
        q->ring[at++] = cmd[i];
    q->ring[at++] = MI_FLUSH_STORE_QW;
    q->ring[at++] = q->status_base | GGTT;
    q->ring[at++] = q->sent + 1;
    q->ring[at++] = q->epoch;
    if (q->sent == q->completed)
        q->last_progress_ms = now;
    out->epoch = q->epoch;
    out->seq = ++q->sent;
    q->tail = at % J19_RING_WORDS;
    return J19_Q_OK;
}

int j19_submit_fill(j19_queue *q, j19_blt_rect dst, j19_word color,
                    j19_word now_ms, j19_fence *out)
{
    j19_word cmd[J19_BLT_FILL_DWORDS], len;
    int result = check_queue(q, now_ms);
    if (result)
        return result;
    len = j19_blt_fill(&q->fb, dst, color, cmd, J19_BLT_FILL_DWORDS);
    return enqueue(q, JOB_FILL, cmd, len, now_ms, out);
}

int j19_submit_copy(j19_queue *q, j19_blt_rect dst, j19_word sx, j19_word sy,
                    j19_word now_ms, j19_fence *out)
{
    j19_word cmd[J19_BLT_COPY_DWORDS], len;
    int result = check_queue(q, now_ms);
    if (result)
        return result;
    len = j19_blt_copy(&q->fb, dst, sx, sy, cmd, J19_BLT_COPY_DWORDS);
    return enqueue(q, JOB_COPY, cmd, len, now_ms, out);
}

int j19_submit_transfer(j19_queue *q, j19_blt_rect dst, j19_word sx, j19_word sy,
                        j19_word now_ms, j19_fence *out)
{
    j19_word cmd[J19_BLT_COPY_DWORDS], len;
    int result = check_queue(q, now_ms);
    if (result)
        return result;
    if (!q->source_bound)
        return J19_Q_BAD;
    len = j19_blt_transfer(&q->fb, dst, &q->source, sx, sy, cmd, J19_BLT_COPY_DWORDS);
    return enqueue(q, JOB_TRANSFER, cmd, len, now_ms, out);
}

int j19_submit_key(j19_queue *q,j19_blt_rect dst,j19_word sx,j19_word sy,
                   j19_word key,j19_word external,j19_word now_ms,j19_fence *out)
{
    j19_word cmd[J19_BLT_KEY_DWORDS],len;
    int result=check_queue(q,now_ms);
    if (result) return result;
    if (external>1 || (external && !q->source_bound)) return J19_Q_BAD;
    len=j19_blt_key(&q->fb,dst,external?&q->source:&q->fb,sx,sy,key,cmd,J19_BLT_KEY_DWORDS);
    return enqueue(q,external?JOB_KEY_OTHER:JOB_KEY_SELF,cmd,len,now_ms,out);
}

/* Check boundaries before reading even one padded or wrapped packet. */
static int next_job(const j19_queue *q, j19_word *start, j19_word *len)
{
    j19_word at = q->head, used = used_words(q), pad = 0, n;
    if (q->ring[at] == MI_NOOP) {
        pad = J19_RING_WORDS - at;
        if (pad >= MAX_JOB || pad + MIN_JOB > used)
            return 0;
        while (at < J19_RING_WORDS)
            if (q->ring[at++] != MI_NOOP)
                return 0;
        at = 0;
    }
    n = (q->ring[at] & 0xffu) + 2u + FLUSH_WORDS;
    if ((n != MIN_JOB && n != J19_BLT_COPY_DWORDS+FLUSH_WORDS && n != MAX_JOB) || pad >= n ||
        at + n > J19_RING_WORDS || pad + n > used)
        return 0;
    if ((used == pad + n) != (q->sent == q->completed + 1) ||
        q->sent - q->completed - 1 > (used - pad - n) / MIN_JOB)
        return 0;
    *start = at;
    *len = n - FLUSH_WORDS;
    return 1;
}

/* Check the entire caller-declared CPU spans rather than just the rectangles.
 * Integer addresses avoid relational comparisons of unrelated C pointers.
 * They cannot prove the accessibility or physical identity of a mapping. */
static int disjoint(const void *a, j19_word an, const void *b, j19_word bn)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x < y ? y - x >= an : x - y >= bn;
}

static int cpu_buffer(const j19_queue *q, const j19_blt_surface *fb,
                      const j19_word *p, j19_word bytes)
{
    return p && (uintptr_t)p % _Alignof(j19_word) == 0 &&
           bytes >= fb->pitch_bytes * fb->height &&
           (uintptr_t)p <= UINTPTR_MAX - (bytes - 1u) &&
           disjoint(q, sizeof *q, p, bytes);
}

/* An operation tag is never inferred solely from a GPU address. Reject a
 * damaged transfer that has been changed into an otherwise valid self copy. */
static int decode(const j19_queue *q, j19_word at, j19_word len, j19_blt_rect *d)
{
    const j19_word *cmd = q->ring + at;
    j19_word expect[J19_BLT_KEY_DWORDS], written, i;
    j19_word x2 = cmd[3] & 65535u, y2 = cmd[3] >> 16;
    j19_word sx = cmd[5] & 65535u, sy = cmd[5] >> 16;
    d->x = cmd[2] & 65535u;
    d->y = cmd[2] >> 16;
    if (x2 <= d->x || y2 <= d->y)
        return 0;
    d->width = x2 - d->x;
    d->height = y2 - d->y;
    switch (q->jobs[at / 2u]) {
    case JOB_FILL:
        written = j19_blt_fill(&q->fb, *d, cmd[5], expect, len);
        break;
    case JOB_COPY:
        written = j19_blt_copy(&q->fb, *d, sx, sy, expect, len);
        break;
    case JOB_TRANSFER:
        if (!q->source_bound)
            return 0;
        written = j19_blt_transfer(&q->fb, *d, &q->source, sx, sy, expect, len);
        break;
    case JOB_KEY_SELF:
    case JOB_KEY_OTHER: {
        int external=q->jobs[at/2u]==JOB_KEY_OTHER;
        if (len!=J19_BLT_KEY_DWORDS || (external && !q->source_bound)) return 0;
        written=j19_blt_key(&q->fb,*d,external?&q->source:&q->fb,sx,sy,cmd[8],expect,len);
        break;
    }
    default:
        return 0;
    }
    if (written != len)
        return 0;
    for (i = 0; i < len; ++i)
        if (expect[i] != cmd[i])
            return 0;
    return cmd[len] == MI_FLUSH_STORE_QW && cmd[len+1] == (q->status_base | GGTT) &&
           cmd[len+2] == q->completed + 1 && cmd[len+3] == q->epoch;
}

/* Work in bytes to handle odd RGB565 x coordinates without misaligned
 * 32-bit operations, strict-aliasing violations or adjacent-pixel writes. */
static void simulate(const j19_queue *q, j19_word at, j19_blt_rect d,
                     unsigned char *dst, const unsigned char *src)
{
    const j19_word data = q->ring[at+5];
    const j19_word kind = q->jobs[at / 2u];
    const j19_word bpp = q->fb.format == J19_BLT_LINEAR_RGB565 ? 2u : 4u;
    const j19_word sx = data & 65535u, sy = data >> 16;
    const int self=kind==JOB_COPY || kind==JOB_KEY_SELF;
    const int keyed=kind==JOB_KEY_SELF || kind==JOB_KEY_OTHER;
    const j19_word pitch = self ? q->fb.pitch_bytes : q->source.pitch_bytes;
    j19_word x, y, b;
    if (self)
        src = dst;
    for (y = 0; y < d.height; ++y) {
        j19_word row = self && sy < d.y ? d.height - 1 - y : y;
        for (x = 0; x < d.width; ++x) {
            j19_word col = self && sx < d.x ? d.width - 1 - x : x;
            j19_word to = (row + d.y)*q->fb.pitch_bytes + (col + d.x)*bpp;
            if (kind == JOB_FILL) {
                for (b = 0; b < bpp; ++b)
                    dst[to+b] = (unsigned char)(data >> (8u*b));
            } else {
                j19_word from = (row + sy)*pitch + (col + sx)*bpp;
                if (keyed) {
                    j19_word rgb=src[from]|((j19_word)src[from+1]<<8);
                    if (bpp==4) rgb|=(j19_word)src[from+2]<<16;
                    if (rgb==q->ring[at+8]) continue;
                }
                for (b = 0; b < bpp; ++b)
                    dst[to+b] = src[from+b];
            }
        }
    }
}

int j19_submit_step_pair(j19_queue *q, j19_word now_ms,
                         j19_word *dst_pixels, j19_word dst_bytes,
                         const j19_word *src_pixels, j19_word src_bytes)
{
    j19_word at, len;
    j19_blt_rect dst;
    int result = check_queue(q, now_ms);
    if (result)
        return result;
    if (q->head == q->tail)
        return J19_Q_IDLE;
    if (!next_job(q, &at, &len) || !decode(q, at, len, &dst))
        return fail(q, J19_Q_CORRUPT);
    if (!cpu_buffer(q, &q->fb, dst_pixels, dst_bytes))
        return J19_Q_BAD;
    if (src_pixels || src_bytes || q->jobs[at / 2u] == JOB_TRANSFER ||
        q->jobs[at / 2u]==JOB_KEY_OTHER) {
        if (!q->source_bound || !cpu_buffer(q, &q->source, src_pixels, src_bytes) ||
            !disjoint(dst_pixels, dst_bytes, src_pixels, src_bytes))
            return J19_Q_BAD;
    }
    simulate(q, at, dst, (unsigned char *)dst_pixels, (const unsigned char *)src_pixels);
    /* Synthetic status write occurs only after the entire draw succeeded. */
    q->completed = q->ring[at + len + 2];
    q->jobs[at / 2u] = 0;
    q->head = (at + len + FLUSH_WORDS) % J19_RING_WORDS;
    q->last_progress_ms = now_ms;
    return J19_Q_OK;
}

int j19_submit_step(j19_queue *q, j19_word now_ms, j19_word *pixels,
                    j19_word pixel_bytes)
{
    return j19_submit_step_pair(q, now_ms, pixels, pixel_bytes, 0, 0);
}
