/* Inline arena fast-free tail for js_free_string0. MIT. */
{
    JSMallocBlockHeader *b = container_of(str, JSMallocBlockHeader, user_data);
    if (likely(b->u.block_idx != JS_ARENA_FREE_NIL)) {
        unsigned int block_idx = b->u.block_idx;
        unsigned int block_size_idx = b->block_size_idx;
        unsigned int block_size = arena_block_sizes[block_size_idx];
        size_t free_size = (size_t)block_size - sizeof(JSMallocBlockHeader) + MALLOC_OVERHEAD;
        JSArena *ar = (JSArena *)((uint8_t *)b - (size_t)block_size * block_idx - sizeof(JSArena));
        JSMallocState *s = &rt->malloc_state;
        if (likely(free_size <= s->malloc_size && ar->n_used_blocks > 1)) {
            s->malloc_count--;
            s->malloc_size -= free_size;
#ifdef QJS_ASAN_CHECK_NOT_POISONED
            QJS_ASAN_CHECK_NOT_POISONED(b->user_data);
#endif
            b->u.free_next = ar->first_free_block;
            ar->first_free_block = block_idx;
#ifdef QJS_ASAN_POISON_REGION
            QJS_ASAN_POISON_REGION(b->user_data, (size_t)block_size - sizeof(JSMallocBlockHeader));
#endif
            if (unlikely(ar->n_used_blocks == ar->n_blocks))
                list_add(&ar->free_link, &rt->arena_state.free_arena_list[block_size_idx]);
            ar->n_used_blocks--;
            return;
        }
    }
    js_free_rt(rt, str);
}
