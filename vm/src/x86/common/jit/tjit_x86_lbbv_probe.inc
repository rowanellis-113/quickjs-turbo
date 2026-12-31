/* QuickJS-Turbo x86-64 LBBV Candidate Quick Probe */
static __maybe_unused int tc_has_lbbv_candidate_quick(JSFunctionBytecode *b)
{
    if (!b || !js_property_ic_is_ptr(b->property_ic) || b->byte_code_len > 360)
        return 0;
    const JSPropertyIC *pic = b->property_ic;
    const uint8_t *bc = b->byte_code_buf;
    uint32_t bc_len = (uint32_t)b->byte_code_len;
    for (uint32_t p = 0; p + 6u <= bc_len;) {
        int op = bc[p], sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            break;
        int rb = 0;
        uint32_t ridx = 0, rsz = 0;
        int sid = -1;
        uint32_t g0 = 0;
        if (op == OP_push_this && p + 6u <= bc_len &&
            (bc[p + 1] == OP_get_field || bc[p + 1] == OP_get_field2)) {
            sid = 12;
            g0 = p + 1u;
        } else if (tc_decode_get_slot(bc, p, &rb, &ridx, &rsz) && p + rsz + 5u <= bc_len &&
                   (bc[p + rsz] == OP_get_field || bc[p + rsz] == OP_get_field2)) {
            int is_a = (rb == X_R15);
            if (is_a ? (ridx < 4u) : (ridx < 8u)) {
                sid = (int)(is_a ? (8u + ridx) : ridx);
                g0 = p + rsz;
            }
        }
        if (sid >= 0) {
            const JSPropertyICSite *s = ((g0 >> 2) < pic->map_count) ? pic->map[g0 >> 2] : NULL;
            if (tjit_ic_is_site_ptr(s) && !s->megamorphic && s->count >= 2u && s->count <= 3u &&
                s->primary.shape && (s->primary.shape->is_hashed & 1)) {
                /* Look ahead within 84 bytes for a 2nd property access on same `sid` before calls/branches */
                uint32_t lim = (g0 + 84u < bc_len) ? (g0 + 84u) : bc_len;
                for (uint32_t q = g0 + 5u; q < lim;) {
                    int qop = bc[q], qsz = tc_opcode_size(qop);
                    if (qsz <= 0 || q + (uint32_t)qsz > lim)
                        break;
                    if (tc_branch_target(bc, q, qop) >= 0 || qop == OP_return ||
                        qop == OP_return_undef || qop == OP_call || qop == OP_call_method ||
                        (qop >= OP_call0 && qop <= OP_call3) || qop == OP_call_constructor ||
                        qop == OP_put_field || qop == OP_put_array_el || qop == OP_object ||
                        qop == OP_fclosure || qop == OP_fclosure8 || qop == OP_define_field)
                        break;
                    if (qop == OP_get_field || qop == OP_get_field2) {
                        const JSPropertyICSite *os =
                            ((q >> 2) < pic->map_count) ? pic->map[q >> 2] : NULL;
                        if (!tjit_ic_is_site_ptr(os) || os->megamorphic || os->count == 0)
                            break;
                    }
                    int qrb = 0;
                    uint32_t qidx = 0, qrsz = 0;
                    if (sid == 12 && qop == OP_push_this && q + 6u <= lim &&
                        (bc[q + 1] == OP_get_field || bc[q + 1] == OP_get_field2))
                        return 1;
                    if (sid < 12 && tc_decode_get_slot(bc, q, &qrb, &qidx, &qrsz) &&
                        ((qrb == X_R15) ? (int)(8u + qidx) : (int)qidx) == sid &&
                        q + qrsz + 5u <= lim &&
                        (bc[q + qrsz] == OP_get_field || bc[q + qrsz] == OP_get_field2))
                        return 1;
                    q += (uint32_t)qsz;
                }
            }
        }
        p += (uint32_t)sz;
    }
    return 0;
}
