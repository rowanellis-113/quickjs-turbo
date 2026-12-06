/* Single-chase L1-cached MSD radix sort for 8-bit strings on macOS ARM64. MIT. */
typedef struct JSDefaultStringSortTask {
    uint32_t start, count, depth;
} JSDefaultStringSortTask;

static inline __attribute__((always_inline)) int
js_default_string_ptr_compare(JSString *sa, JSString *sb, uint32_t depth)
{
    uint32_t la = sa->len, lb = sb->len;
    uint32_t len = la < lb ? la : lb;
    const uint8_t *pa = str8(sa) + depth;
    const uint8_t *pb = str8(sb) + depth;
    uint32_t rem = len - depth;
    uint32_t k = 0;
    if (rem <= 16) {
        for (; k < rem; k++) {
            if (pa[k] != pb[k])
                return (int)pa[k] - (int)pb[k];
        }
    } else {
        int result = memcmp(pa, pb, rem);
        if (result)
            return result;
    }
    return (la > lb) - (la < lb);
}

static inline __attribute__((always_inline)) int
js_default_string_index_compare(JSString *const *strs, uint32_t a, uint32_t b, uint32_t depth)
{
    int cmp = js_default_string_ptr_compare(strs[a], strs[b], depth);
    if (cmp)
        return cmp;
    return (a > b) - (a < b);
}

static void js_default_string_index_insertion(JSString *const *strs, uint32_t *order,
                                              uint32_t count, uint32_t depth)
{
    uint32_t i, j, value;
    for (i = 1; i < count; i++) {
        value = order[i];
        JSString *sv = strs[value];
        for (j = i; j; j--) {
            uint32_t prev = order[j - 1];
            int cmp = js_default_string_ptr_compare(strs[prev], sv, depth);
            if (cmp < 0 || (cmp == 0 && prev < value))
                break;
            order[j] = prev;
        }
        order[j] = value;
    }
}

static void js_default_string_index_sift(JSString *const *strs, uint32_t *order, uint32_t root,
                                         uint32_t count, uint32_t depth)
{
    uint32_t value = order[root], child;
    while (root < count / 2) {
        child = root * 2 + 1;
        if (child + 1 < count &&
            js_default_string_index_compare(strs, order[child], order[child + 1], depth) < 0)
            child++;
        if (js_default_string_index_compare(strs, value, order[child], depth) >= 0)
            break;
        order[root] = order[child];
        root = child;
    }
    order[root] = value;
}

static void js_default_string_index_heap(JSString *const *strs, uint32_t *order, uint32_t count,
                                         uint32_t depth)
{
    uint32_t i, temp;
    for (i = count / 2; i; i--)
        js_default_string_index_sift(strs, order, i - 1, count, depth);
    for (i = count; i > 1; i--) {
        temp = order[0];
        order[0] = order[i - 1];
        order[i - 1] = temp;
        js_default_string_index_sift(strs, order, 0, i - 1, depth);
    }
}

/* Single-chase L1-cached MSD radix sort for 8-bit strings. No allocation,
 * polling, callback or refcount operation is allowed while slots are moved. */
static no_inline void js_default_string_sort_kernel(ValueSlot *values, JSString **strs, uint32_t n,
                                                    uint32_t *order, uint32_t *scratch,
                                                    uint16_t *keys, JSDefaultStringSortTask *tasks,
                                                    uint32_t capacity)
{
    uint32_t counts[257], cursor[257], top = 1, i, j, bucket, begin, end;
    JSDefaultStringSortTask task;
    memset(counts, 0, sizeof(counts));
    tasks[0] = (JSDefaultStringSortTask){0, n, 0};
    for (i = 0; i < n; i++)
        order[i] = i;
    while (top) {
        task = tasks[--top];
        uint32_t start = task.start;
        uint32_t tcount = task.count;
        uint32_t depth = task.depth;
        if (depth > 32) {
            js_default_string_index_heap(strs, order + start, tcount, depth);
            continue;
        }
        end = start + tcount;
        uint32_t min_b = 257, max_b = 0;
        for (i = start; i < end; i++) {
            JSString *s = strs[order[i]];
            bucket = depth < s->len ? (uint32_t)str8(s)[depth] + 1 : 0;
            keys[i] = (uint16_t)bucket;
            counts[bucket]++;
            if (bucket) {
                if (bucket < min_b)
                    min_b = bucket;
                if (bucket > max_b)
                    max_b = bucket;
            }
        }
        if (counts[0] == tcount) {
            counts[0] = 0;
            continue;
        }
        if (counts[0] == 0 && min_b == max_b) {
            counts[min_b] = 0;
            if (top < capacity)
                tasks[top++] = (JSDefaultStringSortTask){start, tcount, depth + 1};
            else
                js_default_string_index_heap(strs, order + start, tcount, depth + 1);
            continue;
        }
        begin = start;
        cursor[0] = begin;
        begin += counts[0];
        for (bucket = min_b; bucket <= max_b; bucket++) {
            cursor[bucket] = begin;
            begin += counts[bucket];
        }
        for (i = start; i < end; i++) {
            uint32_t b = keys[i];
            scratch[cursor[b]++] = order[i];
        }
        memcpy(order + start, scratch + start, tcount * sizeof(*order));
        begin = start + counts[0];
        counts[0] = 0;
        for (bucket = min_b; bucket <= max_b; bucket++) {
            uint32_t count = counts[bucket];
            counts[bucket] = 0;
            if (count > 1) {
                if (count < 24)
                    js_default_string_index_insertion(strs, order + begin, count, depth + 1);
                else if (top < capacity)
                    tasks[top++] = (JSDefaultStringSortTask){begin, count, depth + 1};
                else
                    js_default_string_index_heap(strs, order + begin, count, depth + 1);
            }
            begin += count;
        }
    }
    for (i = 0; i < n; i++) {
        ValueSlot temp;
        if (order[i] == i)
            continue;
        temp = values[i];
        j = i;
        while ((begin = order[j]) != i) {
            values[j] = values[begin];
            order[j] = j;
            j = begin;
        }
        values[j] = temp;
        order[j] = j;
    }
}

static bool js_default_string_sort_try(ValueSlot *values, size_t n, struct array_sort_context *asc)
{
    uint32_t i, capacity;
    size_t order_bytes, keys_off, strs_off, tasks_off, bytes;
    uint8_t *workspace;
    bool non_decreasing = true;
    bool strictly_desc = true;
    JSString *prev_s = NULL;
    if (n < 64 || n > 1048576 || asc->has_method || asc->exception ||
        !js_default_string_sort_enabled() || js_check_stack_overflow(asc->ctx->rt, 4096))
        return false;
    for (i = 0; i < n; i++) {
        JSString *s;
        if (JS_VALUE_GET_TAG(values[i].val) != JS_TAG_STRING || values[i].str)
            return false;
        s = JS_VALUE_GET_STRING(values[i].val);
        if (s->is_wide_char)
            return false;
        if (prev_s) {
            if (non_decreasing || strictly_desc) {
                int cmp = js_default_string_ptr_compare(prev_s, s, 0);
                if (cmp > 0)
                    non_decreasing = false;
                if (cmp <= 0)
                    strictly_desc = false;
            }
        }
        prev_s = s;
    }
    if (non_decreasing)
        return true;
    if (strictly_desc) {
        uint32_t lo = 0, hi = (uint32_t)n - 1;
        while (lo < hi) {
            ValueSlot tmp = values[lo];
            values[lo++] = values[hi];
            values[hi--] = tmp;
        }
        return true;
    }
    capacity = (uint32_t)n / 16 + 1;
    order_bytes = 2 * n * sizeof(uint32_t);
    keys_off = order_bytes;
    strs_off = (keys_off + n * sizeof(uint16_t) + 7) & ~(size_t)7;
    tasks_off = strs_off + n * sizeof(JSString *);
    bytes = tasks_off + capacity * sizeof(JSDefaultStringSortTask);
    workspace = js_malloc_rt(asc->ctx->rt, bytes);
    if (!workspace)
        return false;
    uint32_t *order = (uint32_t *)workspace;
    uint32_t *scratch = order + n;
    uint16_t *keys = (uint16_t *)(workspace + keys_off);
    JSString **strs = (JSString **)(workspace + strs_off);
    JSDefaultStringSortTask *tasks = (JSDefaultStringSortTask *)(workspace + tasks_off);
    for (i = 0; i < n; i++)
        strs[i] = JS_VALUE_GET_STRING(values[i].val);
    js_default_string_sort_kernel(values, strs, (uint32_t)n, order, scratch, keys, tasks, capacity);
    js_free_rt(asc->ctx->rt, workspace);
    return true;
}
