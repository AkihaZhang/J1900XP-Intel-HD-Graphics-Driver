/* Single-owner CPU model. No register access, mapped addresses, DMA, device
 * callbacks, user-supplied opcodes or pointers to executable batches. */
#include "j19_submit.h"

#define PAGE_BYTES 4096u
#define KEEP_FREE 16u  /* keep one cache line free, including when wrapping */
#define MI_NOOP 0u
/* VLV PRM 2b pp. 462-464: BlitterCS, post-sync immediate QWord. */
#define MI_FLUSH_STORE_QW ((0x26u << 23) | (1u << 14) | 2u)
#define GGTT (1u << 2)
#define FLUSH_WORDS 4u
#define MIN_JOB (J19_BLT_FILL_DWORDS + FLUSH_WORDS)
#define MAX_JOB (J19_BLT_COPY_DWORDS + FLUSH_WORDS)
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
    return fb && fb->format==J19_BLT_LINEAR_XRGB8888 && timeout && timeout <= 0x7fffffffu &&
           j19_blt_fill(fb, one, 0, buf, J19_BLT_FILL_DWORDS) &&
           ring != status && ring < 0x20000000u &&
           separate_page(fb, ring) && separate_page(fb, status);
}

static void restart(j19_queue *q, j19_word epoch)
{
    j19_word i;
    for (i = 0; i < J19_RING_WORDS; ++i)
        q->ring[i] = MI_NOOP;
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
        !config_ok(&q->fb, q->ring_base, q->status_base, q->timeout_ms))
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

/* Private entry point, only the two typed wrappers below can insert work.
 * Calculate the full cost before modifying ring storage or sequence state. */
static int enqueue(j19_queue *q, const j19_word *cmd, j19_word len,
                   j19_word now, j19_fence *out)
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
    return enqueue(q, cmd, len, now_ms, out);
}

int j19_submit_copy(j19_queue *q, j19_blt_rect dst, j19_word sx, j19_word sy,
                    j19_word now_ms, j19_fence *out)
{
    j19_word cmd[J19_BLT_COPY_DWORDS], len;
    int result = check_queue(q, now_ms);
    if (result)
        return result;
    len = j19_blt_copy(&q->fb, dst, sx, sy, cmd, J19_BLT_COPY_DWORDS);
    return enqueue(q, cmd, len, now_ms, out);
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
    if ((n != MIN_JOB && n != MAX_JOB) || pad >= n ||
        at + n > J19_RING_WORDS || pad + n > used)
        return 0;
    if ((used == pad + n) != (q->sent == q->completed + 1) ||
        q->sent - q->completed - 1 > (used - pad - n) / MIN_JOB)
        return 0;
    *start = at;
    *len = n - FLUSH_WORDS;
    return 1;
}

/* Re-encode independently from the coordinates. Reject unknown commands,
 * unsupported bits, wrong addresses and stale completion data before drawing. */
static int simulate(const j19_queue *q, j19_word at, j19_word len, j19_word *pixels)
{
    const j19_word *cmd = q->ring + at;
    j19_word expect[J19_BLT_COPY_DWORDS], i, x, y;
    j19_word x2 = cmd[3] & 65535u, y2 = cmd[3] >> 16;
    j19_word sx = cmd[5] & 65535u, sy = cmd[5] >> 16;
    j19_word pitch = q->fb.pitch_bytes / 4u;
    int copy = len == J19_BLT_COPY_DWORDS;
    j19_blt_rect d;
    d.x = cmd[2] & 65535u;
    d.y = cmd[2] >> 16;
    if (x2 <= d.x || y2 <= d.y)
        return 0;
    d.width = x2 - d.x;
    d.height = y2 - d.y;
    if (len != (copy ? j19_blt_copy(&q->fb, d, sx, sy, expect, len)
                     : j19_blt_fill(&q->fb, d, cmd[5], expect, len)))
        return 0;
    for (i = 0; i < len; ++i)
        if (expect[i] != cmd[i])
            return 0;
    if (cmd[len] != MI_FLUSH_STORE_QW || cmd[len+1] != (q->status_base | GGTT) ||
        cmd[len+2] != q->completed + 1 || cmd[len+3] != q->epoch)
        return 0;
    for (y = 0; y < d.height; ++y) {
        j19_word row = copy && sy < d.y ? d.height - 1 - y : y;
        for (x = 0; x < d.width; ++x) {
            j19_word col = copy && sx < d.x ? d.width - 1 - x : x;
            pixels[(row+d.y)*pitch + col+d.x] =
                copy ? pixels[(row+sy)*pitch + col+sx] : cmd[5];
        }
    }
    return 1;
}

int j19_submit_step(j19_queue *q, j19_word now_ms, j19_word *pixels,
                    j19_word pixel_bytes)
{
    j19_word at, len;
    int result = check_queue(q, now_ms);
    if (result)
        return result;
    if (q->head == q->tail)
        return J19_Q_IDLE;
    if (!pixels || pixel_bytes < q->fb.pitch_bytes * q->fb.height)
        return J19_Q_BAD;
    if (!next_job(q, &at, &len) || !simulate(q, at, len, pixels))
        return fail(q, J19_Q_CORRUPT);
    /* Synthetic status write occurs only after the entire draw succeeded. */
    q->completed = q->ring[at + len + 2];
    q->head = (at + len + FLUSH_WORDS) % J19_RING_WORDS;
    q->last_progress_ms = now_ms;
    return J19_Q_OK;
}
