/* Bounded stack-depth bytecode scanner for OP_object literal field pre-sizing.
 * Pure read-only capacity hint (0 extra isolate memory, semantically invisible).
 * Counts OP_define_field instructions targeting the newly pushed object at
 * relative stack depth 1, including fields initialized by template literals,
 * array/object literals, calls, short-circuit logic, and ternary expressions. */
#ifndef QJS_LITERAL_FIELD_SCAN_H
#define QJS_LITERAL_FIELD_SCAN_H

typedef struct {
    uint8_t size;
    uint8_t n_pop;
    uint8_t n_push;
} QJSLitOpInfo;

static const QJSLitOpInfo qjs_lit_op_info[OP_COUNT] = {
#define DEF(id, size, n_pop, n_push, fmt) {size, n_pop, n_push},
#define def(id, size, n_pop, n_push, fmt)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

static inline unsigned qjs_scan_literal_fields(const uint8_t *pc, const uint8_t *end)
{
    int depth = 0;
    unsigned fields = 0, steps = 0;
    while (fields < 16 && steps < 96 && pc < end) {
        unsigned op = *pc;
        if (op >= OP_COUNT)
            break;
        unsigned sz = qjs_lit_op_info[op].size;
        if (!sz || (size_t)(end - pc) < sz)
            break;
        steps++;
        if (op == OP_define_field && depth == 1) {
            fields++;
            depth = 0;
            pc += 5;
            continue;
        }
        switch (op) {
        case OP_return:
        case OP_return_undef:
        case OP_return_async:
        case OP_throw:
        case OP_throw_error:
        case OP_ret:
        case OP_gosub:
        case OP_catch:
        case OP_nip_catch:
        case OP_tail_call:
        case OP_tail_call_method:
        case OP_yield:
        case OP_yield_star:
        case OP_async_yield_star:
        case OP_await:
        case OP_eval:
        case OP_apply_eval:
        case OP_copy_data_properties:
            return fields;
        case OP_set_proto:
            if (depth <= 1)
                return fields;
            break;
        case OP_goto8: {
            const uint8_t *tgt = pc + 1 + (int8_t)pc[1];
            if (tgt < pc + sz || tgt >= end)
                return fields;
            pc = tgt;
            continue;
        }
        case OP_goto16: {
            const uint8_t *tgt = pc + 1 + (int16_t)get_u16(pc + 1);
            if (tgt < pc + sz || tgt >= end)
                return fields;
            pc = tgt;
            continue;
        }
        case OP_goto: {
            const uint8_t *tgt = pc + 1 + (int32_t)get_u32(pc + 1);
            if (tgt < pc + sz || tgt >= end)
                return fields;
            pc = tgt;
            continue;
        }
        case OP_if_false8:
        case OP_if_true8: {
            int8_t diff = (int8_t)pc[1];
            if (diff <= 0 || depth < 1)
                return fields;
            depth--;
            pc += sz;
            continue;
        }
        case OP_if_false:
        case OP_if_true: {
            int32_t diff = (int32_t)get_u32(pc + 1);
            if (diff <= 0 || depth < 1)
                return fields;
            depth--;
            pc += sz;
            continue;
        }
        default:
            break;
        }
        int n_pop = qjs_lit_op_info[op].n_pop;
        int n_push = qjs_lit_op_info[op].n_push;
        if (op == OP_array_from || op == OP_call || op == OP_call_method ||
            op == OP_call_constructor) {
            n_pop += (int)get_u16(pc + 1);
        } else if (op >= OP_call0 && op <= OP_call3) {
            n_pop += (int)(op - OP_call0);
        }
        if (depth < n_pop)
            break;
        depth = depth - n_pop + n_push;
        pc += sz;
    }
    return fields;
}

#endif /* QJS_LITERAL_FIELD_SCAN_H */
