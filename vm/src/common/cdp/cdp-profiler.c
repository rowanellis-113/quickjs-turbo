/* Layer 2 CDP Profiler (CPU safepoint sampling) & HeapProfiler (streaming V8 .heapsnapshot).
 *
 * Strictly platform-neutral C11: Windows uses QueryPerformanceCounter (KERNEL32.dll only);
 * POSIX uses clock_gettime(CLOCK_MONOTONIC).
 */

#include "cdp-internal.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

#define CDP_PROF_DEFAULT_INTERVAL_US 1000u
#define CDP_PROF_MIN_INTERVAL_US 50u
#define CDP_PROF_MAX_INTERVAL_US 10000000u
#define CDP_PROF_MAX_STACK_DEPTH 128u
#define CDP_PROF_MAX_NODES 262144u
#define CDP_PROF_MAX_CHILDREN 65536u
#define CDP_PROF_MAX_POS_TICKS 65536u
#define CDP_PROF_MAX_SAMPLES 1048576u

/* --- Monotonic Microsecond Clock (KERNEL32.dll-only on Windows) --- */

uint64_t cdp_monotonic_us(void)
{
#if defined(_WIN32)
    LARGE_INTEGER freq, ctr;
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0 && QueryPerformanceCounter(&ctr)) {
        uint64_t f = (uint64_t)freq.QuadPart;
        uint64_t c = (uint64_t)ctr.QuadPart;
        uint64_t q = c / f;
        uint64_t r = c % f;
        return q * UINT64_C(1000000) + (r * UINT64_C(1000000)) / f;
    }
    return (uint64_t)GetTickCount64() * UINT64_C(1000);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (uint64_t)ts.tv_sec * UINT64_C(1000000) + (uint64_t)(ts.tv_nsec / 1000);
    return 0;
#endif
}

/* --- CPU Profiler Prefix Call Tree --- */

typedef struct CdpProfPosTick {
    int line; /* 1-based line number per V8 CpuProfile positionTicks spec */
    uint32_t ticks;
} CdpProfPosTick;

typedef struct CdpProfNode {
    uint32_t id; /* 1-based; 1 = (root), 2 = (idle) */
    uint32_t script_id;
    int line; /* 0-based CDP lineNumber (-1 for root/idle) */
    int col;  /* 0-based CDP columnNumber (-1 for root/idle) */
    char *function_name;
    char *url;
    uint32_t hit_count;
    uint32_t *children;
    uint32_t child_len;
    uint32_t child_cap;
    CdpProfPosTick *pos_ticks;
    uint32_t pos_tick_len;
    uint32_t pos_tick_cap;
} CdpProfNode;

typedef struct CdpProfilerState {
    uint8_t enabled;
    uint8_t running;
    uint32_t interval_us;
    uint64_t start_time_us;
    uint64_t last_sample_time_us;

    CdpProfNode *nodes;
    uint32_t node_len;
    uint32_t node_cap;

    uint32_t *samples;
    uint64_t *time_deltas;
    uint32_t sample_len;
    uint32_t sample_cap;
} CdpProfilerState;

static void cdp_prof_clear_data(CdpProfilerState *p)
{
    uint32_t i;
    if (!p)
        return;
    for (i = 0; i < p->node_len; i++) {
        free(p->nodes[i].function_name);
        free(p->nodes[i].url);
        free(p->nodes[i].children);
        free(p->nodes[i].pos_ticks);
    }
    free(p->nodes);
    p->nodes = NULL;
    p->node_len = 0;
    p->node_cap = 0;

    free(p->samples);
    free(p->time_deltas);
    p->samples = NULL;
    p->time_deltas = NULL;
    p->sample_len = 0;
    p->sample_cap = 0;
    p->start_time_us = 0;
    p->last_sample_time_us = 0;
}

static uint32_t cdp_prof_next_cap(uint32_t cur, uint32_t init_cap, uint32_t max_cap,
                                  size_t elem_size)
{
    uint32_t ncap;
    size_t ncap_sz;
    if (elem_size == 0u || max_cap == 0u || cur >= max_cap)
        return 0u;
    if (cur == 0u) {
        ncap = init_cap <= max_cap ? init_cap : max_cap;
    } else if (cur > max_cap / 2u) {
        ncap = max_cap;
    } else {
        ncap = cur * 2u;
    }
    ncap_sz = (size_t)ncap;
    if (ncap_sz > SIZE_MAX / elem_size)
        return 0u;
    return ncap;
}

static void *cdp_prof_grow_array(void *ptr, uint32_t *cap, uint32_t init_cap, uint32_t max_cap,
                                 size_t elem_size)
{
    uint32_t ncap = cdp_prof_next_cap(*cap, init_cap, max_cap, elem_size);
    void *np;
    if (ncap == 0u)
        return NULL;
    np = realloc(ptr, (size_t)ncap * elem_size);
    if (!np)
        return NULL;
    *cap = ncap;
    return np;
}

static uint32_t cdp_prof_add_node(CdpProfilerState *p, uint32_t script_id, const char *func_name,
                                  const char *url, int line_0based, int col_0based)
{
    CdpProfNode *nd;
    if (p->node_len == p->node_cap) {
        CdpProfNode *nn = (CdpProfNode *)cdp_prof_grow_array(p->nodes, &p->node_cap, 32u,
                                                             CDP_PROF_MAX_NODES, sizeof(*nn));
        if (!nn)
            return 0;
        p->nodes = nn;
    }
    nd = &p->nodes[p->node_len];
    memset(nd, 0, sizeof(*nd));
    nd->id = p->node_len + 1u;
    nd->script_id = script_id;
    nd->line = line_0based;
    nd->col = col_0based;
    nd->function_name = cdp_strdup(func_name ? func_name : "");
    nd->url = cdp_strdup(url ? url : "");
    if (!nd->function_name || !nd->url) {
        free(nd->function_name);
        free(nd->url);
        return 0;
    }
    p->node_len++;
    return nd->id;
}

static int cdp_prof_add_child(CdpProfilerState *p, uint32_t parent_id, uint32_t child_id)
{
    CdpProfNode *parent;
    if (parent_id == 0 || parent_id > p->node_len || child_id == 0 || child_id > p->node_len)
        return -1;
    parent = &p->nodes[parent_id - 1u];
    if (parent->child_len == parent->child_cap) {
        uint32_t *nc = (uint32_t *)cdp_prof_grow_array(parent->children, &parent->child_cap, 4u,
                                                       CDP_PROF_MAX_CHILDREN, sizeof(*nc));
        if (!nc)
            return -1;
        parent->children = nc;
    }
    parent->children[parent->child_len++] = child_id;
    return 0;
}

static uint32_t cdp_prof_find_or_add_child(CdpProfilerState *p, uint32_t parent_id,
                                           uint32_t script_id, const char *func_name,
                                           const char *url, int line_0based, int col_0based)
{
    CdpProfNode *parent;
    uint32_t i, new_id;
    if (parent_id == 0 || parent_id > p->node_len)
        return 0;
    if (!func_name)
        func_name = "";
    if (!url)
        url = "";
    parent = &p->nodes[parent_id - 1u];
    for (i = 0; i < parent->child_len; i++) {
        uint32_t cid = parent->children[i];
        const CdpProfNode *cn = &p->nodes[cid - 1u];
        if (cn->script_id == script_id && cn->line == line_0based && cn->col == col_0based &&
            strcmp(cn->function_name, func_name) == 0 && strcmp(cn->url, url) == 0) {
            return cid;
        }
    }
    new_id = cdp_prof_add_node(p, script_id, func_name, url, line_0based, col_0based);
    if (new_id == 0)
        return 0;
    if (cdp_prof_add_child(p, parent_id, new_id) < 0) {
        if (new_id == p->node_len && p->node_len > 0u) {
            CdpProfNode *orphan = &p->nodes[p->node_len - 1u];
            free(orphan->function_name);
            free(orphan->url);
            free(orphan->children);
            free(orphan->pos_ticks);
            memset(orphan, 0, sizeof(*orphan));
            p->node_len--;
        }
        return 0;
    }
    return new_id;
}

static void cdp_prof_add_pos_tick(CdpProfNode *nd, int line_1based)
{
    uint32_t i;
    if (!nd || line_1based <= 0)
        return;
    for (i = 0; i < nd->pos_tick_len; i++) {
        if (nd->pos_ticks[i].line == line_1based) {
            nd->pos_ticks[i].ticks++;
            return;
        }
    }
    if (nd->pos_tick_len == nd->pos_tick_cap) {
        CdpProfPosTick *nt = (CdpProfPosTick *)cdp_prof_grow_array(
            nd->pos_ticks, &nd->pos_tick_cap, 4u, CDP_PROF_MAX_POS_TICKS, sizeof(*nt));
        if (!nt)
            return;
        nd->pos_ticks = nt;
    }
    nd->pos_ticks[nd->pos_tick_len].line = line_1based;
    nd->pos_ticks[nd->pos_tick_len].ticks = 1u;
    nd->pos_tick_len++;
}

static int cdp_prof_init_tree(CdpProfilerState *p)
{
    uint32_t root_id, idle_id;
    cdp_prof_clear_data(p);
    root_id = cdp_prof_add_node(p, 0, "(root)", "", -1, -1);
    idle_id = cdp_prof_add_node(p, 0, "(idle)", "", -1, -1);
    if (root_id != 1u || idle_id != 2u) {
        cdp_prof_clear_data(p);
        return -1;
    }
    if (cdp_prof_add_child(p, root_id, idle_id) < 0) {
        cdp_prof_clear_data(p);
        return -1;
    }
    return 0;
}

void cdp_profiler_init(QJSCdpSession *s)
{
    CdpProfilerState *p;
    if (!s || s->profiler)
        return;
    p = (CdpProfilerState *)calloc(1, sizeof(*p));
    if (!p)
        return;
    p->interval_us = CDP_PROF_DEFAULT_INTERVAL_US;
    s->profiler = p;
}

void cdp_profiler_reset(QJSCdpSession *s)
{
    if (!s)
        return;
    cdp_notify_sampling(s, 0, 0);
    if (s->profiler) {
        s->profiler->running = 0;
        s->profiler->enabled = 0;
        cdp_prof_clear_data(s->profiler);
    }
    s->heap_profiler_enabled = 0;
}

void cdp_profiler_free(QJSCdpSession *s)
{
    if (!s)
        return;
    cdp_profiler_reset(s);
    free(s->profiler);
    s->profiler = NULL;
}

void cdp_on_sample(JSContext *ctx, void *opaque)
{
    QJSCdpSession *s = (QJSCdpSession *)opaque;
    CdpProfilerState *p;
    QJSDebugSampleFrame frames[CDP_PROF_MAX_STACK_DEPTH];
    uint32_t count = 0;
    uint32_t cur_id = 1u; /* (root) */
    uint64_t now_us, delta_us;
    int top_line = 0;

    (void)ctx;
    if (!s || !s->profiler || !s->profiler->running)
        return;
    p = s->profiler;
    if (p->node_len < 2u)
        return;

    now_us = cdp_monotonic_us();
    if (now_us < p->last_sample_time_us)
        now_us = p->last_sample_time_us;
    delta_us = now_us - p->last_sample_time_us;
    p->last_sample_time_us = now_us;

    (void)QJS_DebugCaptureSampleStack(s->rt, frames, CDP_PROF_MAX_STACK_DEPTH, &count);
    if (count == 0) {
        cur_id = 2u; /* (idle) */
    } else {
        uint32_t i = count;
        while (i > 0) {
            const QJSDebugSampleFrame *fr = &frames[--i];
            int fline =
                (fr->func_line > 0) ? (fr->func_line - 1) : (fr->line > 0 ? fr->line - 1 : 0);
            int fcol = (fr->func_col > 0) ? (fr->func_col - 1) : (fr->col > 0 ? fr->col - 1 : 0);
            uint32_t next_id = cdp_prof_find_or_add_child(p, cur_id, fr->script_id,
                                                          fr->function_name, fr->url, fline, fcol);
            if (next_id == 0)
                return;
            cur_id = next_id;
        }
        top_line = frames[0].line;
    }

    if (p->sample_len == p->sample_cap) {
        size_t max_elem = sizeof(*p->time_deltas) >= sizeof(*p->samples) ? sizeof(*p->time_deltas)
                                                                         : sizeof(*p->samples);
        uint32_t ncap = cdp_prof_next_cap(p->sample_cap, 256u, CDP_PROF_MAX_SAMPLES, max_elem);
        uint32_t *ns;
        uint64_t *nt;
        if (ncap == 0u)
            return;
        ns = (uint32_t *)realloc(p->samples, (size_t)ncap * sizeof(*ns));
        nt = (uint64_t *)realloc(p->time_deltas, (size_t)ncap * sizeof(*nt));
        if (!ns || !nt) {
            if (ns)
                p->samples = ns;
            if (nt)
                p->time_deltas = nt;
            return;
        }
        p->samples = ns;
        p->time_deltas = nt;
        p->sample_cap = ncap;
    }
    p->nodes[cur_id - 1u].hit_count++;
    if (top_line > 0)
        cdp_prof_add_pos_tick(&p->nodes[cur_id - 1u], top_line);
    p->samples[p->sample_len] = cur_id;
    p->time_deltas[p->sample_len] = delta_us;
    p->sample_len++;
}

static void cdp_prof_serialize_result(CdpStrBuf *sb, const CdpProfilerState *p, uint64_t end_us)
{
    uint32_t i, j;
    char sid_buf[24];

    cdp_sb_puts(sb, "{\"profile\":{\"nodes\":[");
    for (i = 0; i < p->node_len; i++) {
        const CdpProfNode *nd = &p->nodes[i];
        if (i > 0)
            cdp_sb_putc(sb, ',');
        cdp_sb_puts(sb, "{\"id\":");
        cdp_sb_put_u64(sb, nd->id);
        cdp_sb_puts(sb, ",\"callFrame\":{\"functionName\":");
        cdp_sb_json_cstr(sb, nd->function_name ? nd->function_name : "");
        cdp_sb_puts(sb, ",\"scriptId\":");
        snprintf(sid_buf, sizeof(sid_buf), "%" PRIu32, nd->script_id);
        cdp_sb_json_cstr(sb, sid_buf);
        cdp_sb_puts(sb, ",\"url\":");
        cdp_sb_json_cstr(sb, nd->url ? nd->url : "");
        cdp_sb_puts(sb, ",\"lineNumber\":");
        cdp_sb_put_i64(sb, nd->line);
        cdp_sb_puts(sb, ",\"columnNumber\":");
        cdp_sb_put_i64(sb, nd->col);
        cdp_sb_puts(sb, "},\"hitCount\":");
        cdp_sb_put_u64(sb, nd->hit_count);
        if (nd->child_len > 0) {
            cdp_sb_puts(sb, ",\"children\":[");
            for (j = 0; j < nd->child_len; j++) {
                if (j > 0)
                    cdp_sb_putc(sb, ',');
                cdp_sb_put_u64(sb, nd->children[j]);
            }
            cdp_sb_putc(sb, ']');
        }
        if (nd->pos_tick_len > 0) {
            cdp_sb_puts(sb, ",\"positionTicks\":[");
            for (j = 0; j < nd->pos_tick_len; j++) {
                if (j > 0)
                    cdp_sb_putc(sb, ',');
                cdp_sb_puts(sb, "{\"line\":");
                cdp_sb_put_i64(sb, nd->pos_ticks[j].line);
                cdp_sb_puts(sb, ",\"ticks\":");
                cdp_sb_put_u64(sb, nd->pos_ticks[j].ticks);
                cdp_sb_putc(sb, '}');
            }
            cdp_sb_putc(sb, ']');
        }
        cdp_sb_putc(sb, '}');
    }
    cdp_sb_puts(sb, "],\"startTime\":");
    cdp_sb_put_u64(sb, p->start_time_us);
    cdp_sb_puts(sb, ",\"endTime\":");
    cdp_sb_put_u64(sb, end_us);
    cdp_sb_puts(sb, ",\"samples\":[");
    for (i = 0; i < p->sample_len; i++) {
        if (i > 0)
            cdp_sb_putc(sb, ',');
        cdp_sb_put_u64(sb, p->samples[i]);
    }
    cdp_sb_puts(sb, "],\"timeDeltas\":[");
    for (i = 0; i < p->sample_len; i++) {
        if (i > 0)
            cdp_sb_putc(sb, ',');
        cdp_sb_put_u64(sb, p->time_deltas[i]);
    }
    cdp_sb_puts(sb, "]}}");
}

int cdp_dispatch_profiler(QJSCdpSession *s, const char *method, const CdpJsonVal *id_val,
                          const CdpJsonVal *params)
{
    CdpProfilerState *p;
    if (strncmp(method, "Profiler.", 9) != 0)
        return 0;
    if (!s->profiler)
        cdp_profiler_init(s);
    p = s->profiler;
    if (!p) {
        cdp_send_error(s, id_val, -32000, "Profiler out of memory");
        return 1;
    }

    if (strcmp(method, "Profiler.enable") == 0) {
        p->enabled = 1;
        cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "Profiler.disable") == 0) {
        if (p->running) {
            p->running = 0;
            cdp_notify_sampling(s, 0, 0);
        }
        cdp_prof_clear_data(p);
        p->enabled = 0;
        cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "Profiler.setSamplingInterval") == 0) {
        int found = 0;
        int interval;
        uint32_t clamped;
        if (p->running) {
            cdp_send_error(s, id_val, -32000,
                           "Sampling interval cannot be changed while profiler is active");
            return 1;
        }
        interval = cdp_json_get_int(params, "interval", 0, &found);
        if (!found || interval <= 0) {
            cdp_send_error(s, id_val, -32602, "Invalid sampling interval");
            return 1;
        }
        clamped = (uint32_t)interval;
        if (clamped < CDP_PROF_MIN_INTERVAL_US)
            clamped = CDP_PROF_MIN_INTERVAL_US;
        if (clamped > CDP_PROF_MAX_INTERVAL_US)
            clamped = CDP_PROF_MAX_INTERVAL_US;
        p->interval_us = clamped;
        cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "Profiler.start") == 0) {
        if (p->running) {
            cdp_send_error(s, id_val, -32000, "Profiler already started");
            return 1;
        }
        if (cdp_prof_init_tree(p) < 0) {
            cdp_send_error(s, id_val, -32000, "Out of memory");
            return 1;
        }
        p->start_time_us = cdp_monotonic_us();
        p->last_sample_time_us = p->start_time_us;
        p->running = 1;
        cdp_notify_sampling(s, 1, p->interval_us);
        cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "Profiler.stop") == 0) {
        uint64_t end_us;
        CdpStrBuf sb;
        if (!p->running) {
            cdp_send_error(s, id_val, -32000, "Profiler wasn't started");
            return 1;
        }
        p->running = 0;
        cdp_notify_sampling(s, 0, 0);
        end_us = cdp_monotonic_us();
        if (end_us < p->last_sample_time_us)
            end_us = p->last_sample_time_us;
        cdp_sb_init(&sb);
        cdp_prof_serialize_result(&sb, p, end_us);
        if (sb.err)
            cdp_send_error(s, id_val, -32000, "Out of memory");
        else
            cdp_send_result(s, id_val, sb.data, sb.len);
        cdp_sb_free(&sb);
        cdp_prof_clear_data(p);
    } else {
        return 0;
    }
    return 1;
}

/* --- HeapProfiler Domain --- */

typedef struct CdpHeapStreamCtx {
    QJSCdpSession *s;
    CdpStrBuf raw;
    uint32_t progress_total;
    int stream_started;
} CdpHeapStreamCtx;

static size_t cdp_utf8_trailing_incomplete(const char *buf, size_t len)
{
    size_t back = 0;
    uint8_t lead;
    size_t need;

    if (len == 0)
        return 0;
    while (back < len && back < 3u && (((uint8_t)buf[len - 1u - back]) & 0xC0u) == 0x80u)
        back++;
    if (back == len)
        return 0;
    lead = (uint8_t)buf[len - 1u - back];
    if ((lead & 0x80u) == 0)
        return 0;
    if ((lead & 0xE0u) == 0xC0u)
        need = 2u;
    else if ((lead & 0xF0u) == 0xE0u)
        need = 3u;
    else if ((lead & 0xF8u) == 0xF0u)
        need = 4u;
    else
        return 0;
    return (back + 1u < need) ? (back + 1u) : 0u;
}

static void cdp_heap_send_progress(QJSCdpSession *s, uint32_t done, uint32_t total, int finished)
{
    CdpStrBuf sb;
    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"done\":");
    cdp_sb_put_u64(&sb, done);
    cdp_sb_puts(&sb, ",\"total\":");
    cdp_sb_put_u64(&sb, total);
    if (finished)
        cdp_sb_puts(&sb, ",\"finished\":true");
    cdp_sb_putc(&sb, '}');
    if (!sb.err)
        cdp_send_event(s, "HeapProfiler.reportHeapSnapshotProgress", sb.data, sb.len);
    cdp_sb_free(&sb);
}

static int cdp_heap_emit_chunk(CdpHeapStreamCtx *hc, const char *data, size_t len)
{
    QJSCdpSession *s = hc->s;
    CdpStrBuf sb;
    if (!s || !s->client_connected)
        return -1;
    if (len == 0)
        return 0;
    cdp_sb_init(&sb);
    cdp_sb_puts(&sb, "{\"chunk\":");
    cdp_sb_json_str(&sb, data, len);
    cdp_sb_putc(&sb, '}');
    if (sb.err) {
        cdp_sb_free(&sb);
        return -1;
    }
    if (!hc->stream_started) {
        /* DevTools opens its snapshot reader on finished progress, before the first chunk. */
        hc->stream_started = 1;
        if (hc->progress_total)
            cdp_heap_send_progress(s, hc->progress_total, hc->progress_total, 1);
    }
    cdp_send_event(s, "HeapProfiler.addHeapSnapshotChunk", sb.data, sb.len);
    cdp_sb_free(&sb);
    return 0;
}

static int cdp_heap_chunk_cb(const char *chunk, size_t len, void *opaque)
{
    CdpHeapStreamCtx *hc = (CdpHeapStreamCtx *)opaque;
    size_t carry, emit_len;
    if (!hc || !hc->s || !hc->s->client_connected)
        return -1;
    if (len == 0)
        return 0;
    cdp_sb_put(&hc->raw, chunk, len);
    if (hc->raw.err)
        return -1;
    carry = cdp_utf8_trailing_incomplete(hc->raw.data, hc->raw.len);
    emit_len = hc->raw.len - carry;
    if (emit_len > 0) {
        if (cdp_heap_emit_chunk(hc, hc->raw.data, emit_len) < 0)
            return -1;
        if (carry > 0)
            memmove(hc->raw.data, hc->raw.data + emit_len, carry);
        hc->raw.len = carry;
    }
    return 0;
}

static void cdp_heap_progress_cb(uint32_t done, uint32_t total, int finished, void *opaque)
{
    CdpHeapStreamCtx *hc = (CdpHeapStreamCtx *)opaque;
    if (!hc || !hc->s || !hc->s->client_connected || hc->stream_started || finished)
        return;
    hc->progress_total = total;
    cdp_heap_send_progress(hc->s, done, total, 0);
}

static int cdp_parse_u64_str(const char *s, uint64_t *out)
{
    uint64_t v = 0;
    if (!s || !s[0])
        return -1;
    while (*s) {
        if (*s < '0' || *s > '9')
            return -1;
        if (v > (UINT64_MAX - (uint64_t)(*s - '0')) / 10u)
            return -1;
        v = v * 10u + (uint64_t)(*s - '0');
        s++;
    }
    *out = v;
    return 0;
}

static int cdp_take_heap_snapshot_common(QJSCdpSession *s, const CdpJsonVal *params)
{
    QJSDebugHeapSnapshotOptions opts;
    CdpHeapStreamCtx hc;
    int rc;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.report_progress = cdp_json_get_bool(params, "reportProgress", 0) ? 1u : 0u;
    opts.treat_global_objects_as_roots =
        cdp_json_get_bool(params, "treatGlobalObjectsAsRoots", 0) ? 1u : 0u;
    opts.capture_numeric_value = cdp_json_get_bool(params, "captureNumericValue", 0) ? 1u : 0u;
    if (s->has_embedder_hooks) {
        opts.max_native_bytes = s->embedder_hooks.max_snapshot_native_bytes;
        opts.allocator = s->embedder_hooks.snapshot_allocator;
        opts.should_abort = s->embedder_hooks.should_abort_snapshot;
        opts.abort_opaque = s->embedder_opaque;
    }
    if (!s || !s->ctx)
        return -1;
    memset(&hc, 0, sizeof(hc));
    hc.s = s;
    cdp_sb_init(&hc.raw);
    rc = QJS_DebugTakeHeapSnapshot(s->rt, s->ctx, &opts, cdp_heap_chunk_cb,
                                   opts.report_progress ? cdp_heap_progress_cb : NULL, &hc);
    if (rc == 0 && hc.raw.len > 0) {
        if (cdp_heap_emit_chunk(&hc, hc.raw.data, hc.raw.len) < 0)
            rc = -1;
    }
    cdp_sb_free(&hc.raw);
    return rc;
}

int cdp_dispatch_heap_profiler(QJSCdpSession *s, const char *method, const CdpJsonVal *id_val,
                               const CdpJsonVal *params)
{
    if (strncmp(method, "HeapProfiler.", 13) != 0)
        return 0;

    if (strcmp(method, "HeapProfiler.enable") == 0) {
        s->heap_profiler_enabled = 1;
        cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "HeapProfiler.disable") == 0) {
        s->heap_profiler_enabled = 0;
        cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "HeapProfiler.collectGarbage") == 0) {
        JS_RunGC(s->rt);
        cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "HeapProfiler.takeHeapSnapshot") == 0) {
        if (cdp_take_heap_snapshot_common(s, params) < 0)
            cdp_send_error(s, id_val, -32000, "Failed to take heap snapshot");
        else
            cdp_send_result(s, id_val, "{}", 2);
    } else if (strcmp(method, "HeapProfiler.getHeapObjectId") == 0) {
        const char *oid = cdp_json_get_str(params, "objectId", NULL);
        CdpHandleEntry *e;
        uint64_t heap_id = 0;
        char id_buf[32];
        CdpStrBuf sb;
        if (!oid) {
            cdp_send_error(s, id_val, -32602, "Missing objectId");
            return 1;
        }
        e = cdp_handle_find(s, oid);
        if (!e) {
            cdp_send_error(s, id_val, -32000, "Could not find object with given id");
            return 1;
        }
        if (QJS_DebugGetHeapObjectId(s->rt, e->val, &heap_id) < 0) {
            cdp_send_error(s, id_val, -32000, "Object is not a heap object");
            return 1;
        }
        snprintf(id_buf, sizeof(id_buf), "%" PRIu64, heap_id);
        cdp_sb_init(&sb);
        cdp_sb_puts(&sb, "{\"heapSnapshotObjectId\":");
        cdp_sb_json_cstr(&sb, id_buf);
        cdp_sb_putc(&sb, '}');
        cdp_send_result(s, id_val, sb.data, sb.len);
        cdp_sb_free(&sb);
    } else if (strcmp(method, "HeapProfiler.getObjectByHeapObjectId") == 0) {
        const char *hid_str = cdp_json_get_str(params, "objectId", NULL);
        const char *group = cdp_json_get_str(params, "objectGroup", NULL);
        uint64_t heap_id = 0;
        JSValue val = JS_UNDEFINED;
        CdpStrBuf sb;
        if (!hid_str || cdp_parse_u64_str(hid_str, &heap_id) < 0 || heap_id == 0) {
            cdp_send_error(s, id_val, -32602, "Invalid objectId");
            return 1;
        }
        if (!s->ctx) {
            cdp_send_error(s, id_val, -32000, "Execution context is no longer available");
            return 1;
        }
        if (QJS_DebugGetHeapObjectById(s->rt, s->ctx, heap_id, &val) < 0) {
            cdp_send_error(s, id_val, -32000, "Object is not available");
            return 1;
        }
        cdp_sb_init(&sb);
        cdp_sb_puts(&sb, "{\"result\":");
        (void)cdp_write_remote_object(&sb, s, s->ctx, val, group, 0, 0);
        cdp_sb_putc(&sb, '}');
        JS_FreeValue(s->ctx, val);
        cdp_send_result(s, id_val, sb.data, sb.len);
        cdp_sb_free(&sb);
    } else {
        return 0;
    }
    return 1;
}
