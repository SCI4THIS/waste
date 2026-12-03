    FAST_H(0x00, FAST_C(0x00)) {
        uint32_t cur_pc = FAST_CUR_PC();
        FAST_FLUSH_SEG(cur_pc);
        FAST_GOTO_FAIL(exec_fast_trap_unreachable(VM(err), VM(f)->func_idx, cur_pc));
    } FAST_H_END
    FAST_H(0x01, FAST_C(0x01)) {
        FAST_NEXT_N(pc_ptr->u0);
    } FAST_H_END
    FAST_H(reinterp, FAST_C(0xbc) FAST_C(0xbd) FAST_C(0xbe) FAST_C(0xbf)) {
        FAST_NEXT();
    } FAST_H_END

    FAST_H(0x04, FAST_C(0x04)) {
        uint32_t cur_pc = FAST_CUR_PC();
        FAST_FLUSH_SEG(cur_pc);
        int32_t cond = (int32_t)(uint32_t)*(--sp);
        uint32_t next_pc = cond ? (uint32_t)pc_ptr->u1 : pc_ptr->u0;
        VM(seg_start) = next_pc;
        FAST_JUMP(next_pc);
    } FAST_H_END
    FAST_H(0x05, FAST_C(0x05)) {
        FAST_FLUSH_SEG(FAST_CUR_PC());
        uint32_t next_pc = pc_ptr->u0;
        VM(seg_start) = next_pc;
        FAST_JUMP(next_pc);
    } FAST_H_END
    FAST_H(0x0c, FAST_C(0x0c)) {
        FAST_TAKE_STATIC_BRANCH(pc_ptr, FAST_CUR_PC());
    } FAST_H_END
    FAST_H(0x0d, FAST_C(0x0d)) {
        int32_t cond = (int32_t)(uint32_t)*(--sp);
        if (!cond) FAST_NEXT();
        FAST_TAKE_STATIC_BRANCH(pc_ptr, FAST_CUR_PC());
    } FAST_H_END
    FAST_H(0x0e, FAST_C(0x0e)) {
        uint32_t cur_pc = FAST_CUR_PC();
        FAST_FLUSH_SEG(cur_pc);
        uint32_t sel = (uint32_t)*(--sp);
        if (sel > pc_ptr->u0) sel = pc_ptr->u0;
        const exec_fast_branch_target *tbl =
            (const exec_fast_branch_target *)(uintptr_t)pc_ptr->u1;
        exec_fast_branch_target tgt = tbl[sel];
        if (tgt.arity_and_flags & EXEC_FAST_BR_RETURN) {
            FAST_GOTO_RETURN();
        }
        sp = exec_fast_carry(VM(frame_stack), sp, tgt.stack_height,
                             (uint16_t)(tgt.arity_and_flags & EXEC_FAST_BR_ARITY_MASK));
        uint32_t next_pc = tgt.target_pc;
        VM(seg_start) = next_pc;
        if (tgt.arity_and_flags & EXEC_FAST_BR_BACKWARD) {
            FAST_SAFEPOINT(next_pc);
        }
        FAST_JUMP(next_pc);
    } FAST_H_END
    FAST_H(0x0f, FAST_C(0x0f)) {
        uint32_t cur_pc = FAST_CUR_PC();
        if (cur_pc >= VM(func)->fast_code_size && VM(func)->fast_code_size > 0)
            cur_pc = VM(func)->fast_code_size - 1u;
        FAST_FLUSH_SEG(cur_pc);
        FAST_GOTO_RETURN();
    } FAST_H_END

    FAST_H(0xe4, FAST_C(0xe4)) { /* i32.eqz + br_if (+2) */
        if ((uint32_t)*(--sp) != 0u) FAST_NEXT_N(2);
        FAST_TAKE_STATIC_BRANCH(pc_ptr, FAST_CUR_PC() + 1u);
    } FAST_H_END
    FAST_H(0xe9, FAST_C(0xe9)) { /* i32.eq + br_if (+2) */
        uint32_t b = (uint32_t)sp[-1];
        uint32_t a = (uint32_t)sp[-2];
        sp -= 2;
        if (a != b) FAST_NEXT_N(2);
        FAST_TAKE_STATIC_BRANCH(pc_ptr, FAST_CUR_PC() + 1u);
    } FAST_H_END
    FAST_H(0xea, FAST_C(0xea)) { /* i32.ne + br_if (+2) */
        uint32_t b = (uint32_t)sp[-1];
        uint32_t a = (uint32_t)sp[-2];
        sp -= 2;
        if (a == b) FAST_NEXT_N(2);
        FAST_TAKE_STATIC_BRANCH(pc_ptr, FAST_CUR_PC() + 1u);
    } FAST_H_END

    FAST_H(0x10, FAST_C(0x10) FAST_C(0x12)) { /* call / return_call */
        const exec_fast_op *op = pc_ptr;
        uint32_t cur_pc = FAST_CUR_PC();
        int is_tail = (op->opcode == 0x12u);
        uint32_t pcount = op->aux16;
        uint32_t target_idx = op->u0;
        uint8_t cflags = op->subop;
        FAST_FLUSH_SEG(cur_pc);

        if (__builtin_expect(!cflags && !is_tail, 1)) {
            uint32_t cdef = target_idx - VM(eng)->import_func_count;
            exec_func *callee = &VM(eng)->funcs[cdef];
            if (__builtin_expect(callee->encoded_body != NULL, 0)) {
                exec_status st = exec_materialize_function(VM(eng), cdef, VM(err));
                if (st != EXEC_OK) FAST_GOTO_FAIL(st);
            }
            uint32_t next_depth = VM(base_depth) + (uint32_t)VM(cur_idx) + 1u;
            if (__builtin_expect(next_depth >= EXEC_MAX_CALL_DEPTH, 0)) {
                FAST_GOTO_FAIL(exec_fast_depth_exhausted(
                    VM(eng), VM(base_depth), VM(cur_idx), target_idx, VM(err)));
            }
            if (__builtin_expect(callee->fast_eligible &&
                    !VM(ev)->yield_frames[next_depth].valid, 1)) {
                uint32_t child_locals_base = (uint32_t)(sp - VM(ev)->fast_slots);
                uint32_t child_total_locals = pcount + callee->local_count;
                uint32_t need_slots = child_locals_base + child_total_locals + callee->max_stack + 4u;
                if (__builtin_expect(VM(ev)->fast_frame_capacity <= next_depth ||
                                     VM(ev)->fast_slot_capacity < need_slots, 0)) {
                    uint32_t cur_sp_rel = (uint32_t)(sp - VM(frame_stack));
                    exec_status st = exec_fast_grow_call_buffers(
                        VM(ev), next_depth, need_slots, VM(err));
                    if (st != EXEC_OK) FAST_GOTO_FAIL(st);
                    VM(f) = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)];
                    locals = VM(ev)->fast_slots + VM(f)->locals_base;
                    VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base;
                    sp = VM(frame_stack) + cur_sp_rel;
                }
                VM(f)->pc = cur_pc;
                VM(f)->caller_post_sp_rel = (uint32_t)((sp - VM(frame_stack)) - pcount);

                uint64_t *clocs = VM(ev)->fast_slots + child_locals_base;
                const uint64_t *cargs = sp - pcount;
                for (uint32_t i = 0; i < pcount; i++) clocs[i] = cargs[i];
                exec_fast_zero_locals(clocs + pcount, callee->local_count);

                VM(cur_idx)++;
                VM(f) = &VM(ev)->fast_frames[next_depth];
                VM(f)->func_idx = target_idx;
                VM(f)->defined_index = cdef;
                VM(f)->pc = 0;
                VM(f)->seg_start = 0;
                VM(f)->locals_base = child_locals_base;
                VM(f)->stack_base = child_locals_base + child_total_locals;
                VM(f)->caller_post_sp_rel = 0;
                VM(f)->local_total = (uint16_t)child_total_locals;
                VM(f)->control_top = 0;
                VM(f)->frame_generation = ++VM(ev)->frame_generations[next_depth];

                VM(func) = callee;
                code = VM(func)->fast_code;
                locals = clocs;
                VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base;
                sp = VM(frame_stack);
                VM(seg_start) = 0;
                FAST_JUMP(callee->fast_entry_pc);
            }
        }

        if ((cflags & EXEC_FAST_CALL_SETJMP) && !is_tail) {
            VM(f)->pc = cur_pc;
            exec_status st = exec_fast_handle_sigsetjmp(
                VM(eng), VM(base_depth), VM(cur_idx), cur_pc, (int)pcount, sp, VM(f), VM(err));
            if (st != EXEC_OK) FAST_GOTO_FAIL(st);
            sp -= pcount;
            *sp++ = 0u;
            FAST_NEXT();
        }

        if (is_tail && !cflags) {
            uint32_t cdef = target_idx - VM(eng)->import_func_count;
            exec_func *callee = &VM(eng)->funcs[cdef];
            if (callee->encoded_body) {
                exec_status st = exec_materialize_function(VM(eng), cdef, VM(err));
                if (st != EXEC_OK) FAST_GOTO_FAIL(st);
            }
            if (callee->fast_eligible) {
                VM(tail_callee) = callee;
                VM(tail_cdef) = cdef;
                VM(tail_target_idx) = target_idx;
                VM(tail_pcount) = pcount;
                VM(tail_args_ptr) = sp - pcount;
                FAST_GOTO_TAIL_ENTER();
            }
        }

        {
            const exec_func_type *ctype = &VM(eng)->types[(uint32_t)op->u1];
            const exec_function_import *linked_imp = (cflags & EXEC_FAST_CALL_LINKED) ?
                &VM(eng)->function_imports[target_idx] : NULL;
            waste_exec_engine *teng = linked_imp ?
                exec_clone_resolve_fast(VM(eng), linked_imp->linked_engine) : VM(eng);
            uint32_t actual_target = linked_imp ? linked_imp->linked_func_idx : target_idx;
            uint32_t sp_rel_before = (uint32_t)(sp - VM(frame_stack));
            int call_rcount = 0;
            uint64_t *raw_res = (uint64_t *)(void *)VM(ev)->tail_args_buffer;
            exec_status st = exec_fast_call_external(
                VM(eng), teng, linked_imp, actual_target, ctype, pcount,
                VM(base_depth), VM(cur_idx), cur_pc,
                sp - pcount, raw_res, &call_rcount, VM(err));
            VM(f) = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)];
            VM(func) = &VM(eng)->funcs[VM(f)->defined_index];
            code = VM(func)->fast_code;
            locals = VM(ev)->fast_slots + VM(f)->locals_base;
            VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base;
            sp = VM(frame_stack) + sp_rel_before;
            VM(control) = VM(eng)->execution_control;

            if (st == EXEC_YIELD) FAST_GOTO_YIELD();
            if (st == EXEC_ERROR_LONGJMP) FAST_GOTO_LONGJMP();
            if (st != EXEC_OK) FAST_GOTO_FAIL(st);

            sp -= pcount;
            for (int i = 0; i < call_rcount; i++) *sp++ = raw_res[i];
            if (is_tail) FAST_GOTO_RETURN();
            pc_ptr++;
            if (cflags & EXEC_FAST_CALL_IMPORT) { FAST_SAFEPOINT(FAST_CUR_PC()); }
            FAST_JUMP(FAST_CUR_PC());
        }
    } FAST_H_END

    FAST_H(0x11, FAST_C(0x11) FAST_C(0x13)) { /* call_indirect / return_call_indirect */
        const exec_fast_op *op = pc_ptr;
        uint32_t cur_pc = FAST_CUR_PC();
        int is_tail = (op->opcode == 0x13u);
        FAST_FLUSH_SEG(cur_pc);
        exec_table *table = VM(eng)->tables[op->subop];
        uint64_t elem_raw = sp[-1];
        uint64_t element = table->is_64 ? elem_raw : (uint64_t)(uint32_t)elem_raw;
        if (__builtin_expect(element >= table->size, 0)) {
            FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "undefined element"));
        }
        exec_table_element slot = table->elements[(size_t)element];
        if (__builtin_expect(!slot.owner, 0)) {
            if (VM(err)) {
                VM(err)->status = EXEC_ERROR_TRAP;
                snprintf(VM(err)->message, sizeof(VM(err)->message),
                         "uninitialized table element %llu in function %u at instruction %u",
                         (unsigned long long)element, VM(f)->func_idx, cur_pc);
            }
            FAST_GOTO_FAIL(EXEC_ERROR_TRAP);
        }
        waste_exec_engine *teng = exec_clone_resolve_fast(VM(eng), slot.owner);
        uint32_t target = slot.func_idx;
        if (__builtin_expect(target >= teng->import_func_count + teng->func_count, 0)) {
            FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "call_indirect target out of range"));
        }
        uint32_t actual_type_index = target < teng->import_func_count ?
            teng->function_imports[target].type_index :
            teng->funcs[target - teng->import_func_count].type_index;
        if (__builtin_expect(!(teng == VM(eng) && actual_type_index == op->u0) &&
            !func_type_is_subtype(teng, actual_type_index, VM(eng), op->u0), 0)) {
            if (VM(err)) {
                VM(err)->status = EXEC_ERROR_TRAP;
                snprintf(VM(err)->message, sizeof(VM(err)->message),
                         "indirect call type mismatch: function %u pc %u, "
                         "table element %u targets function %u type %u, expected type %u",
                         VM(f)->func_idx, cur_pc, (unsigned)element, target,
                         actual_type_index, op->u0);
            }
            FAST_GOTO_FAIL(EXEC_ERROR_TRAP);
        }
        uint32_t pcount = op->aux16;

        if (__builtin_expect(teng == VM(eng) && target >= VM(eng)->import_func_count && !is_tail, 1)) {
            uint32_t cdef = target - VM(eng)->import_func_count;
            exec_func *callee = &VM(eng)->funcs[cdef];
            if (__builtin_expect(callee->encoded_body != NULL, 0)) {
                exec_status st = exec_materialize_function(VM(eng), cdef, VM(err));
                if (st != EXEC_OK) FAST_GOTO_FAIL(st);
            }
            uint32_t next_depth = VM(base_depth) + (uint32_t)VM(cur_idx) + 1u;
            if (__builtin_expect(next_depth >= EXEC_MAX_CALL_DEPTH, 0)) {
                FAST_GOTO_FAIL(exec_fast_depth_exhausted(
                    VM(eng), VM(base_depth), VM(cur_idx), target, VM(err)));
            }
            if (__builtin_expect(callee->fast_eligible &&
                    !VM(ev)->yield_frames[next_depth].valid, 1)) {
                /* Leave [arg0..argN-1, table_operand] intact under child locals for yield sync */
                uint32_t child_locals_base = (uint32_t)(sp - VM(ev)->fast_slots);
                uint32_t child_total_locals = pcount + callee->local_count;
                uint32_t need_slots = child_locals_base + child_total_locals + callee->max_stack + 4u;
                if (__builtin_expect(VM(ev)->fast_frame_capacity <= next_depth ||
                                     VM(ev)->fast_slot_capacity < need_slots, 0)) {
                    uint32_t cur_sp_rel = (uint32_t)(sp - VM(frame_stack));
                    exec_status st = exec_fast_grow_call_buffers(
                        VM(ev), next_depth, need_slots, VM(err));
                    if (st != EXEC_OK) FAST_GOTO_FAIL(st);
                    VM(f) = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)];
                    locals = VM(ev)->fast_slots + VM(f)->locals_base;
                    VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base;
                    sp = VM(frame_stack) + cur_sp_rel;
                }
                VM(f)->pc = cur_pc;
                VM(f)->caller_post_sp_rel = (uint32_t)((sp - VM(frame_stack)) - 1u - pcount);

                uint64_t *clocs = VM(ev)->fast_slots + child_locals_base;
                const uint64_t *cargs = sp - 1u - pcount;
                for (uint32_t i = 0; i < pcount; i++) clocs[i] = cargs[i];
                exec_fast_zero_locals(clocs + pcount, callee->local_count);

                VM(cur_idx)++;
                VM(f) = &VM(ev)->fast_frames[next_depth];
                VM(f)->func_idx = target;
                VM(f)->defined_index = cdef;
                VM(f)->pc = 0;
                VM(f)->seg_start = 0;
                VM(f)->locals_base = child_locals_base;
                VM(f)->stack_base = child_locals_base + child_total_locals;
                VM(f)->caller_post_sp_rel = 0;
                VM(f)->local_total = (uint16_t)child_total_locals;
                VM(f)->control_top = 0;
                VM(f)->frame_generation = ++VM(ev)->frame_generations[next_depth];

                VM(func) = callee;
                code = VM(func)->fast_code;
                locals = clocs;
                VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base;
                sp = VM(frame_stack);
                VM(seg_start) = 0;
                FAST_JUMP(callee->fast_entry_pc);
            }
        }

        if (is_tail && teng == VM(eng) && target >= VM(eng)->import_func_count) {
            uint32_t cdef = target - VM(eng)->import_func_count;
            exec_func *callee = &VM(eng)->funcs[cdef];
            if (callee->encoded_body) {
                exec_status st = exec_materialize_function(VM(eng), cdef, VM(err));
                if (st != EXEC_OK) FAST_GOTO_FAIL(st);
            }
            if (callee->fast_eligible) {
                VM(tail_callee) = callee;
                VM(tail_cdef) = cdef;
                VM(tail_target_idx) = target;
                VM(tail_pcount) = pcount;
                VM(tail_args_ptr) = sp - 1u - pcount;
                FAST_GOTO_TAIL_ENTER();
            }
        }

        {
            const exec_func_type *expected = &VM(eng)->types[op->u0];
            uint32_t sp_rel_before = (uint32_t)(sp - VM(frame_stack));
            int call_rcount = 0;
            uint64_t *raw_res = (uint64_t *)(void *)VM(ev)->tail_args_buffer;
            exec_status st = exec_fast_call_external(
                VM(eng), teng, NULL, target, expected, pcount,
                VM(base_depth), VM(cur_idx), cur_pc,
                sp - 1u - pcount, raw_res, &call_rcount, VM(err));
            VM(f) = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)];
            VM(func) = &VM(eng)->funcs[VM(f)->defined_index];
            code = VM(func)->fast_code;
            locals = VM(ev)->fast_slots + VM(f)->locals_base;
            VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base;
            sp = VM(frame_stack) + sp_rel_before;
            VM(control) = VM(eng)->execution_control;

            if (st == EXEC_YIELD) FAST_GOTO_YIELD();
            if (st == EXEC_ERROR_LONGJMP) FAST_GOTO_LONGJMP();
            if (st != EXEC_OK) FAST_GOTO_FAIL(st);

            sp -= 1u + pcount;
            for (int i = 0; i < call_rcount; i++) *sp++ = raw_res[i];
            if (is_tail) FAST_GOTO_RETURN();
            pc_ptr++;
            if (target < teng->import_func_count) { FAST_SAFEPOINT(FAST_CUR_PC()); }
            FAST_JUMP(FAST_CUR_PC());
        }
    } FAST_H_END

    FAST_H(0x1a, FAST_C(0x1a)) {
        sp--;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x1b, FAST_C(0x1b)) {
        int32_t cond = (int32_t)(uint32_t)sp[-1];
        if (!cond) sp[-3] = sp[-2];
        sp -= 2;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x20, FAST_C(0x20)) {
        *sp++ = locals[pc_ptr->u0];
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x21, FAST_C(0x21)) {
        locals[pc_ptr->u0] = *(--sp);
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x22, FAST_C(0x22)) {
        locals[pc_ptr->u0] = sp[-1];
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x23, FAST_C(0x23)) {
        *sp++ = exec_value_to_fast(&VM(eng)->globals[pc_ptr->u0]->value);
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x24, FAST_C(0x24)) {
        uint64_t raw = *(--sp);
        if (__builtin_expect((VM(eng)->abi_global_kinds[pc_ptr->u0] & EXEC_ABI_GLOBAL_STACK) != 0, 0) &&
            VM(control)) {
            uint32_t sp_val = (uint32_t)raw;
            if (__builtin_expect(
                    !VM(control)->fast_stack_bounds_valid ||
                    sp_val < VM(control)->fast_stack_low ||
                    sp_val > VM(control)->fast_stack_high || (sp_val & 15u), 0)) {
                exec_status gst = exec_fast_check_stack_global(VM(eng), pc_ptr->u0, raw, VM(err));
                if (__builtin_expect(gst != EXEC_OK, 0)) {
                    FAST_FLUSH_SEG(FAST_CUR_PC());
                    FAST_GOTO_FAIL(gst);
                }
            }
        }
        exec_global *global = VM(eng)->globals[pc_ptr->u0];
        wasm_valtype gtype = global->value.type;
        if (gtype == WASM_VALTYPE_I32) global->value.i32 = (int32_t)(uint32_t)raw;
        else if (gtype == WASM_VALTYPE_I64) global->value.i64 = (int64_t)raw;
        else if (gtype == WASM_VALTYPE_F32) {
            uint32_t w = (uint32_t)raw;
            EXEC_MEMCPY(&global->value.f32, &w, 4);
        } else {
            EXEC_MEMCPY(&global->value.f64, &raw, 8);
        }
        FAST_NEXT();
    } FAST_H_END

    /* Superinstructions */
    FAST_H(0xe0, FAST_C(0xe0)) { /* local.get + i32.load */
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        uint64_t val = 0;
        exec_status st = exec_fast_load_val(
            m, pc_ptr->aux16 == 0u && mem0 != NULL, VM(tlb),
            locals[pc_ptr->u0], pc_ptr->u1, 4u, 0u, &val, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC() + 1u);
            FAST_GOTO_FAIL(st);
        }
        *sp++ = val;
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xe1, FAST_C(0xe1)) { /* local.get + i64.load */
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        uint64_t val = 0;
        exec_status st = exec_fast_load_val(
            m, pc_ptr->aux16 == 0u && mem0 != NULL, VM(tlb),
            locals[pc_ptr->u0], pc_ptr->u1, 8u, 2u, &val, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC() + 1u);
            FAST_GOTO_FAIL(st);
        }
        *sp++ = val;
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xe2, FAST_C(0xe2)) { /* local.get + i32.const + i32.add */
        *sp++ = (uint64_t)(uint32_t)((uint32_t)locals[pc_ptr->u0] + (uint32_t)pc_ptr->u1);
        FAST_NEXT_N(3);
    } FAST_H_END
    FAST_H(0xe3, FAST_C(0xe3)) { /* local.get + i32.const + i32.sub */
        *sp++ = (uint64_t)(uint32_t)((uint32_t)locals[pc_ptr->u0] - (uint32_t)pc_ptr->u1);
        FAST_NEXT_N(3);
    } FAST_H_END
    FAST_H(0xe5, FAST_C(0xe5)) { /* i32.const + i32.add */
        sp[-1] = (uint64_t)(uint32_t)((uint32_t)sp[-1] + pc_ptr->u0);
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xe6, FAST_C(0xe6)) { /* local.get + local.get */
        uint64_t a = locals[pc_ptr->u0];
        uint64_t b = locals[(uint32_t)pc_ptr->u1];
        sp[0] = a;
        sp[1] = b;
        sp += 2;
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xe7, FAST_C(0xe7)) { /* local.get + local.set */
        locals[(uint32_t)pc_ptr->u1] = locals[pc_ptr->u0];
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xe8, FAST_C(0xe8)) { /* i32.const + local.set */
        locals[(uint32_t)pc_ptr->u1] = (uint64_t)pc_ptr->u0;
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xd8, FAST_C(0xd8)) { /* i32.const + i32.add + local.set */
        uint64_t v = (uint64_t)(uint32_t)((uint32_t)*(--sp) + pc_ptr->u0);
        locals[(uint32_t)pc_ptr->u1] = v;
        FAST_NEXT_N(3);
    } FAST_H_END
    FAST_H(0xd9, FAST_C(0xd9)) { /* local.set + local.get */
        locals[pc_ptr->u0] = sp[-1];
        sp[-1] = locals[(uint32_t)pc_ptr->u1];
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xeb, FAST_C(0xeb)) { /* local.get + i32.load + local.tee */
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        uint64_t val = 0;
        exec_status st = exec_fast_load_val(
            m, pc_ptr->aux16 == 0u && mem0 != NULL, VM(tlb),
            locals[pc_ptr->u0], (uint64_t)(uint32_t)pc_ptr->u1, 4u, 0u, &val, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC() + 1u);
            FAST_GOTO_FAIL(st);
        }
        locals[(uint32_t)(pc_ptr->u1 >> 32)] = val;
        *sp++ = val;
        FAST_NEXT_N(3);
    } FAST_H_END
    FAST_H(0xec, FAST_C(0xec)) { /* local.get + i32.load + local.set */
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        uint64_t val = 0;
        exec_status st = exec_fast_load_val(
            m, pc_ptr->aux16 == 0u && mem0 != NULL, VM(tlb),
            locals[pc_ptr->u0], (uint64_t)(uint32_t)pc_ptr->u1, 4u, 0u, &val, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC() + 1u);
            FAST_GOTO_FAIL(st);
        }
        locals[(uint32_t)(pc_ptr->u1 >> 32)] = val;
        FAST_NEXT_N(3);
    } FAST_H_END
    FAST_H(0xed, FAST_C(0xed)) { /* local.get + i32.load8_u */
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        uint64_t val = 0;
        exec_status st = exec_fast_load_val(
            m, pc_ptr->aux16 == 0u && mem0 != NULL, VM(tlb),
            locals[pc_ptr->u0], pc_ptr->u1, 1u, 0u, &val, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC() + 1u);
            FAST_GOTO_FAIL(st);
        }
        *sp++ = val;
        FAST_NEXT_N(2);
    } FAST_H_END
    FAST_H(0xee, FAST_C(0xee)) { /* local.get + local.get + i32.store */
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        uint64_t val = (uint64_t)(uint32_t)locals[(uint32_t)(pc_ptr->u1 >> 32)];
        exec_status st = exec_fast_store_val(
            m, pc_ptr->aux16 == 0u && mem0 != NULL, VM(tlb),
            locals[pc_ptr->u0], (uint64_t)(uint32_t)pc_ptr->u1, val, 4u, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC() + 2u);
            FAST_GOTO_FAIL(st);
        }
        FAST_NEXT_N(3);
    } FAST_H_END
    FAST_H(0xef, FAST_C(0xef)) { /* local.get + i32.const + i32.store */
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        uint64_t val = (uint64_t)(uint32_t)(pc_ptr->u1 >> 32);
        exec_status st = exec_fast_store_val(
            m, pc_ptr->aux16 == 0u && mem0 != NULL, VM(tlb),
            locals[pc_ptr->u0], (uint64_t)(uint32_t)pc_ptr->u1, val, 4u, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC() + 2u);
            FAST_GOTO_FAIL(st);
        }
        FAST_NEXT_N(3);
    } FAST_H_END

    /* Hot memory loads & stores */
    FAST_H(0x28, FAST_C(0x28)) {
        exec_status st = exec_fast_scalar_load(VM(eng), mem0, VM(tlb), pc_ptr, sp, 4u, 0u, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x29, FAST_C(0x29)) {
        exec_status st = exec_fast_scalar_load(VM(eng), mem0, VM(tlb), pc_ptr, sp, 8u, 2u, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x2d, FAST_C(0x2d)) {
        exec_status st = exec_fast_scalar_load(VM(eng), mem0, VM(tlb), pc_ptr, sp, 1u, 0u, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x2f, FAST_C(0x2f)) {
        exec_status st = exec_fast_scalar_load(VM(eng), mem0, VM(tlb), pc_ptr, sp, 2u, 0u, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        FAST_NEXT();
    } FAST_H_END
    FAST_H(load_misc,
        FAST_C(0x2a) FAST_C(0x2b) FAST_C(0x2c) FAST_C(0x2e)
        FAST_C(0x30) FAST_C(0x31) FAST_C(0x32)
        FAST_C(0x33) FAST_C(0x34) FAST_C(0x35)) {
        uint8_t opc = pc_ptr->opcode;
        uint32_t w = (opc == 0x2b) ? 8u : (opc == 0x2a || opc >= 0x34) ? 4u :
                     (opc == 0x2c || opc == 0x30 || opc == 0x31) ? 1u : 2u;
        uint32_t kf = (opc >= 0x30 || opc == 0x2b) ? 2u : 0u;
        if (opc == 0x2c || opc == 0x2e || opc == 0x30 || opc == 0x32 || opc == 0x34) kf |= 1u;
        exec_status st = exec_fast_scalar_load(VM(eng), mem0, VM(tlb), pc_ptr, sp, w, kf, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        FAST_NEXT();
    } FAST_H_END

    FAST_H(0x36, FAST_C(0x36)) {
        exec_status st = exec_fast_scalar_store(VM(eng), mem0, VM(tlb), pc_ptr, sp, 4u, 0, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        sp -= 2;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x37, FAST_C(0x37)) {
        exec_status st = exec_fast_scalar_store(VM(eng), mem0, VM(tlb), pc_ptr, sp, 8u, 1, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        sp -= 2;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x3a, FAST_C(0x3a)) {
        exec_status st = exec_fast_scalar_store(VM(eng), mem0, VM(tlb), pc_ptr, sp, 1u, 0, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        sp -= 2;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x3b, FAST_C(0x3b)) {
        exec_status st = exec_fast_scalar_store(VM(eng), mem0, VM(tlb), pc_ptr, sp, 2u, 0, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        sp -= 2;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(store_misc,
        FAST_C(0x38) FAST_C(0x39)
        FAST_C(0x3c) FAST_C(0x3d) FAST_C(0x3e)) {
        uint8_t opc = pc_ptr->opcode;
        uint32_t w = (opc == 0x39) ? 8u : (opc == 0x38 || opc == 0x3e) ? 4u :
                     (opc == 0x3c) ? 1u : 2u;
        int is64 = (opc != 0x38);
        exec_status st = exec_fast_scalar_store(VM(eng), mem0, VM(tlb), pc_ptr, sp, w, is64, VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        sp -= 2;
        FAST_NEXT();
    } FAST_H_END

    FAST_H(0x3f, FAST_C(0x3f)) {
        exec_memory *m = pc_ptr->aux16 == 0u ? mem0 : VM(eng)->memories[pc_ptr->aux16];
        *sp++ = m->is_64 ? m->linear_pages : (uint64_t)(uint32_t)m->linear_pages;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x40, FAST_C(0x40)) {
        exec_status st = exec_fast_memory_grow(VM(eng), pc_ptr->aux16, &sp[-1], VM(err));
        if (__builtin_expect(st != EXEC_OK, 0)) { FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(st); }
        FAST_NEXT();
    } FAST_H_END

    FAST_H(0x41, FAST_C(0x41) FAST_C(0x43)) {
        *sp++ = (uint64_t)pc_ptr->u0;
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0x42, FAST_C(0x42) FAST_C(0x44)) {
        *sp++ = pc_ptr->u1;
        FAST_NEXT();
    } FAST_H_END

    /* Dedicated i32 compare + ALU handlers */
    FAST_H(0x45, FAST_C(0x45)) { sp[-1] = ((uint32_t)sp[-1] == 0u) ? 1u : 0u; FAST_NEXT(); } FAST_H_END
    FAST_H(0x46, FAST_C(0x46)) { sp[-2] = (uint32_t)sp[-2] == (uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x47, FAST_C(0x47)) { sp[-2] = (uint32_t)sp[-2] != (uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x48, FAST_C(0x48)) { sp[-2] = (int32_t)(uint32_t)sp[-2] < (int32_t)(uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x49, FAST_C(0x49)) { sp[-2] = (uint32_t)sp[-2] < (uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x4a, FAST_C(0x4a)) { sp[-2] = (int32_t)(uint32_t)sp[-2] > (int32_t)(uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x4b, FAST_C(0x4b)) { sp[-2] = (uint32_t)sp[-2] > (uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x4c, FAST_C(0x4c)) { sp[-2] = (int32_t)(uint32_t)sp[-2] <= (int32_t)(uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x4d, FAST_C(0x4d)) { sp[-2] = (uint32_t)sp[-2] <= (uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x4e, FAST_C(0x4e)) { sp[-2] = (int32_t)(uint32_t)sp[-2] >= (int32_t)(uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x4f, FAST_C(0x4f)) { sp[-2] = (uint32_t)sp[-2] >= (uint32_t)sp[-1]; sp--; FAST_NEXT(); } FAST_H_END

    FAST_H(0x6a, FAST_C(0x6a)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] + (uint32_t)sp[-1]); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x6b, FAST_C(0x6b)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] - (uint32_t)sp[-1]); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x6c, FAST_C(0x6c)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] * (uint32_t)sp[-1]); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x71, FAST_C(0x71)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] & (uint32_t)sp[-1]); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x72, FAST_C(0x72)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] | (uint32_t)sp[-1]); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x73, FAST_C(0x73)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] ^ (uint32_t)sp[-1]); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x74, FAST_C(0x74)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] << ((uint32_t)sp[-1] & 31u)); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x75, FAST_C(0x75)) { sp[-2] = (uint64_t)(uint32_t)((int32_t)(uint32_t)sp[-2] >> ((uint32_t)sp[-1] & 31u)); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x76, FAST_C(0x76)) { sp[-2] = (uint64_t)((uint32_t)sp[-2] >> ((uint32_t)sp[-1] & 31u)); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(i32_rot, FAST_C(0x77) FAST_C(0x78)) {
        uint32_t a = (uint32_t)sp[-2], s = (uint32_t)sp[-1] & 31u;
        uint32_t r = !s ? a : (pc_ptr->opcode == 0x77u ? ((a << s) | (a >> (32u - s))) : ((a >> s) | (a << (32u - s))));
        sp[-2] = (uint64_t)r; sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(i32_divrem, FAST_C(0x6d) FAST_C(0x6e) FAST_C(0x6f) FAST_C(0x70)) {
        uint32_t a = (uint32_t)sp[-2], b = (uint32_t)sp[-1];
        if (__builtin_expect(!b, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "integer divide by zero"));
        }
        uint32_t res;
        if (pc_ptr->opcode == 0x6du) {
            if (__builtin_expect(a == 0x80000000u && b == UINT32_MAX, 0)) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "integer overflow"));
            }
            res = (uint32_t)((int32_t)a / (int32_t)b);
        } else if (pc_ptr->opcode == 0x6eu) res = a / b;
        else if (pc_ptr->opcode == 0x6fu) res = (a == 0x80000000u && b == UINT32_MAX) ? 0u : (uint32_t)((int32_t)a % (int32_t)b);
        else res = a % b;
        sp[-2] = (uint64_t)res; sp--; FAST_NEXT();
    } FAST_H_END

    FAST_H(i32_bits, FAST_C(0x67) FAST_C(0x68) FAST_C(0x69) FAST_C(0xc0) FAST_C(0xc1)) {
        uint32_t b = (uint32_t)sp[-1], res = 0;
        switch (pc_ptr->opcode) {
        case 0x67: res = b ? (uint32_t)__builtin_clz(b) : 32u; break;
        case 0x68: res = b ? (uint32_t)__builtin_ctz(b) : 32u; break;
        case 0x69: res = (uint32_t)__builtin_popcount(b); break;
        case 0xc0: res = (uint32_t)(int32_t)(int8_t)(uint8_t)b; break;
        case 0xc1: res = (uint32_t)(int32_t)(int16_t)(uint16_t)b; break;
        }
        sp[-1] = (uint64_t)res; FAST_NEXT();
    } FAST_H_END

    FAST_H(0x50, FAST_C(0x50)) { sp[-1] = (sp[-1] == 0u) ? 1u : 0u; FAST_NEXT(); } FAST_H_END
    FAST_H(i64_cmp,
        FAST_C(0x51) FAST_C(0x52) FAST_C(0x53) FAST_C(0x54) FAST_C(0x55)
        FAST_C(0x56) FAST_C(0x57) FAST_C(0x58) FAST_C(0x59) FAST_C(0x5a)) {
        uint64_t a = sp[-2], b = sp[-1];
        uint32_t res = 0;
        switch (pc_ptr->opcode) {
        case 0x51: res = a == b; break;
        case 0x52: res = a != b; break;
        case 0x53: res = (int64_t)a < (int64_t)b; break;
        case 0x54: res = a < b; break;
        case 0x55: res = (int64_t)a > (int64_t)b; break;
        case 0x56: res = a > b; break;
        case 0x57: res = (int64_t)a <= (int64_t)b; break;
        case 0x58: res = a <= b; break;
        case 0x59: res = (int64_t)a >= (int64_t)b; break;
        case 0x5a: res = a >= b; break;
        }
        sp[-2] = (uint64_t)res; sp--; FAST_NEXT();
    } FAST_H_END

    FAST_H(0x7c, FAST_C(0x7c)) { sp[-2] = sp[-2] + sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x7d, FAST_C(0x7d)) { sp[-2] = sp[-2] - sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x7e, FAST_C(0x7e)) { sp[-2] = sp[-2] * sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x83, FAST_C(0x83)) { sp[-2] = sp[-2] & sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x84, FAST_C(0x84)) { sp[-2] = sp[-2] | sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x85, FAST_C(0x85)) { sp[-2] = sp[-2] ^ sp[-1]; sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x86, FAST_C(0x86)) { sp[-2] = sp[-2] << (sp[-1] & 63u); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x87, FAST_C(0x87)) { sp[-2] = (uint64_t)((int64_t)sp[-2] >> (sp[-1] & 63u)); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(0x88, FAST_C(0x88)) { sp[-2] = sp[-2] >> (sp[-1] & 63u); sp--; FAST_NEXT(); } FAST_H_END
    FAST_H(i64_rot, FAST_C(0x89) FAST_C(0x8a)) {
        uint64_t a = sp[-2]; uint32_t c = (uint32_t)(sp[-1] & 63u);
        sp[-2] = !c ? a : (pc_ptr->opcode == 0x89u ? ((a << c) | (a >> (64u - c))) : ((a >> c) | (a << (64u - c))));
        sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(i64_divrem, FAST_C(0x7f) FAST_C(0x80) FAST_C(0x81) FAST_C(0x82)) {
        uint64_t a = sp[-2], b = sp[-1];
        if (__builtin_expect(!b, 0)) {
            FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "integer divide by zero"));
        }
        uint64_t res;
        if (pc_ptr->opcode == 0x7fu) {
            if (__builtin_expect(a == (uint64_t)INT64_MIN && b == UINT64_MAX, 0)) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "integer overflow"));
            }
            res = (uint64_t)((int64_t)a / (int64_t)b);
        } else if (pc_ptr->opcode == 0x80u) res = a / b;
        else if (pc_ptr->opcode == 0x81u) res = (a == (uint64_t)INT64_MIN && b == UINT64_MAX) ? 0u : (uint64_t)((int64_t)a % (int64_t)b);
        else res = a % b;
        sp[-2] = res; sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(i64_bits, FAST_C(0x79) FAST_C(0x7a) FAST_C(0x7b) FAST_C(0xc2) FAST_C(0xc3) FAST_C(0xc4)) {
        uint64_t b = sp[-1];
        switch (pc_ptr->opcode) {
        case 0x79: sp[-1] = b ? (uint64_t)__builtin_clzll(b) : 64u; break;
        case 0x7a: sp[-1] = b ? (uint64_t)__builtin_ctzll(b) : 64u; break;
        case 0x7b: sp[-1] = (uint64_t)__builtin_popcountll(b); break;
        case 0xc2: sp[-1] = (uint64_t)(int64_t)(int8_t)(uint8_t)b; break;
        case 0xc3: sp[-1] = (uint64_t)(int64_t)(int16_t)(uint16_t)b; break;
        case 0xc4: sp[-1] = (uint64_t)(int64_t)(int32_t)(uint32_t)b; break;
        }
        FAST_NEXT();
    } FAST_H_END

    FAST_H(f32_cmp,
        FAST_C(0x5b) FAST_C(0x5c) FAST_C(0x5d)
        FAST_C(0x5e) FAST_C(0x5f) FAST_C(0x60)) {
        uint32_t ai = (uint32_t)sp[-2], bi = (uint32_t)sp[-1];
        float a, b; EXEC_MEMCPY(&a, &ai, 4); EXEC_MEMCPY(&b, &bi, 4);
        uint32_t res = 0;
        switch (pc_ptr->opcode) {
        case 0x5b: res = a == b; break;
        case 0x5c: res = a != b; break;
        case 0x5d: res = a < b; break;
        case 0x5e: res = a > b; break;
        case 0x5f: res = a <= b; break;
        case 0x60: res = a >= b; break;
        }
        sp[-2] = (uint64_t)res; sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(f64_cmp,
        FAST_C(0x61) FAST_C(0x62) FAST_C(0x63)
        FAST_C(0x64) FAST_C(0x65) FAST_C(0x66)) {
        double a, b; EXEC_MEMCPY(&a, &sp[-2], 8); EXEC_MEMCPY(&b, &sp[-1], 8);
        uint32_t res = 0;
        switch (pc_ptr->opcode) {
        case 0x61: res = a == b; break;
        case 0x62: res = a != b; break;
        case 0x63: res = a < b; break;
        case 0x64: res = a > b; break;
        case 0x65: res = a <= b; break;
        case 0x66: res = a >= b; break;
        }
        sp[-2] = (uint64_t)res; sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(f32_un,
        FAST_C(0x8b) FAST_C(0x8c) FAST_C(0x8d) FAST_C(0x8e)
        FAST_C(0x8f) FAST_C(0x90) FAST_C(0x91)) {
        uint32_t bi = (uint32_t)sp[-1], ri = 0;
        float b, r = 0.0f; EXEC_MEMCPY(&b, &bi, 4);
        switch (pc_ptr->opcode) {
        case 0x8b: r = fabsf(b); break;
        case 0x8c: r = -b; break;
        case 0x8d: r = ceilf(b); break;
        case 0x8e: r = floorf(b); break;
        case 0x8f: r = truncf(b); break;
        case 0x90: r = nearbyintf(b); break;
        case 0x91: r = sqrtf(b); break;
        }
        EXEC_MEMCPY(&ri, &r, 4); sp[-1] = (uint64_t)ri; FAST_NEXT();
    } FAST_H_END
    FAST_H(f32_bin, FAST_C(0x92) FAST_C(0x93) FAST_C(0x94) FAST_C(0x95)) {
        uint32_t ai = (uint32_t)sp[-2], bi = (uint32_t)sp[-1], ri = 0;
        float a, b, r = 0.0f; EXEC_MEMCPY(&a, &ai, 4); EXEC_MEMCPY(&b, &bi, 4);
        switch (pc_ptr->opcode) {
        case 0x92: r = a + b; break;
        case 0x93: r = a - b; break;
        case 0x94: r = a * b; break;
        case 0x95: r = a / b; break;
        }
        EXEC_MEMCPY(&ri, &r, 4); sp[-2] = (uint64_t)ri; sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(0x96, FAST_C(0x96) FAST_C(0x97)) {
        sp[-2] = exec_fast_f32_minmax(sp[-2], sp[-1], pc_ptr->opcode == 0x97u);
        sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(0x98, FAST_C(0x98)) {
        sp[-2] = (uint64_t)(((uint32_t)sp[-2] & 0x7fffffffu) | ((uint32_t)sp[-1] & 0x80000000u));
        sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(f64_un,
        FAST_C(0x99) FAST_C(0x9a) FAST_C(0x9b) FAST_C(0x9c)
        FAST_C(0x9d) FAST_C(0x9e) FAST_C(0x9f)) {
        double b, r = 0.0; EXEC_MEMCPY(&b, &sp[-1], 8);
        switch (pc_ptr->opcode) {
        case 0x99: r = fabs(b); break;
        case 0x9a: r = -b; break;
        case 0x9b: r = ceil(b); break;
        case 0x9c: r = floor(b); break;
        case 0x9d: r = trunc(b); break;
        case 0x9e: r = nearbyint(b); break;
        case 0x9f: r = sqrt(b); break;
        }
        EXEC_MEMCPY(&sp[-1], &r, 8); FAST_NEXT();
    } FAST_H_END
    FAST_H(f64_bin, FAST_C(0xa0) FAST_C(0xa1) FAST_C(0xa2) FAST_C(0xa3)) {
        double a, b, r = 0.0; EXEC_MEMCPY(&a, &sp[-2], 8); EXEC_MEMCPY(&b, &sp[-1], 8);
        switch (pc_ptr->opcode) {
        case 0xa0: r = a + b; break;
        case 0xa1: r = a - b; break;
        case 0xa2: r = a * b; break;
        case 0xa3: r = a / b; break;
        }
        EXEC_MEMCPY(&sp[-2], &r, 8); sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(0xa4, FAST_C(0xa4) FAST_C(0xa5)) {
        sp[-2] = exec_fast_f64_minmax(sp[-2], sp[-1], pc_ptr->opcode == 0xa5u);
        sp--; FAST_NEXT();
    } FAST_H_END
    FAST_H(0xa6, FAST_C(0xa6)) {
        sp[-2] = (sp[-2] & UINT64_C(0x7fffffffffffffff)) |
                 (sp[-1] & UINT64_C(0x8000000000000000));
        sp--; FAST_NEXT();
    } FAST_H_END

    FAST_H(0xa7, FAST_C(0xa7)) { sp[-1] = (uint64_t)(uint32_t)sp[-1]; FAST_NEXT(); } FAST_H_END
    FAST_H(0xac, FAST_C(0xac)) { sp[-1] = (uint64_t)(int64_t)(int32_t)(uint32_t)sp[-1]; FAST_NEXT(); } FAST_H_END
    FAST_H(0xad, FAST_C(0xad)) { sp[-1] = (uint64_t)(uint32_t)sp[-1]; FAST_NEXT(); } FAST_H_END
    FAST_H(f32_trunc, FAST_C(0xa8) FAST_C(0xa9) FAST_C(0xae) FAST_C(0xaf)) {
        uint32_t fi = (uint32_t)sp[-1]; float fval; EXEC_MEMCPY(&fval, &fi, 4);
        if (pc_ptr->opcode == 0xa8u) {
            if (fval != fval || fval <= -2147483904.0f || fval >= 2147483648.0f) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)(uint32_t)(int32_t)fval;
        } else if (pc_ptr->opcode == 0xa9u) {
            if (fval != fval || fval <= -1.0f || fval >= 4294967296.0f) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)(uint32_t)fval;
        } else if (pc_ptr->opcode == 0xaeu) {
            if (fval != fval || fval < -9223372036854775808.0f || fval >= 9223372036854775808.0f) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)(int64_t)fval;
        } else {
            if (fval != fval || fval <= -1.0f || fval >= 18446744073709551616.0f) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)fval;
        }
        FAST_NEXT();
    } FAST_H_END
    FAST_H(f64_trunc, FAST_C(0xaa) FAST_C(0xab) FAST_C(0xb0) FAST_C(0xb1)) {
        double dval; EXEC_MEMCPY(&dval, &sp[-1], 8);
        if (pc_ptr->opcode == 0xaau) {
            if (dval != dval || dval <= -2147483649.0 || dval >= 2147483648.0) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)(uint32_t)(int32_t)dval;
        } else if (pc_ptr->opcode == 0xabu) {
            if (dval != dval || dval <= -1.0 || dval >= 4294967296.0) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)(uint32_t)dval;
        } else if (pc_ptr->opcode == 0xb0u) {
            if (dval != dval || dval < -9223372036854775808.0 || dval >= 9223372036854775808.0) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)(int64_t)dval;
        } else {
            if (dval != dval || dval <= -1.0 || dval >= 18446744073709551616.0) {
                FAST_FLUSH_SEG(FAST_CUR_PC()); FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "invalid conversion to integer"));
            }
            sp[-1] = (uint64_t)dval;
        }
        FAST_NEXT();
    } FAST_H_END
    FAST_H(f32_conv, FAST_C(0xb2) FAST_C(0xb3) FAST_C(0xb4) FAST_C(0xb5)) {
        float r = pc_ptr->opcode == 0xb2u ? (float)(int32_t)(uint32_t)sp[-1] :
                  pc_ptr->opcode == 0xb3u ? (float)(uint32_t)sp[-1] :
                  pc_ptr->opcode == 0xb4u ? (float)(int64_t)sp[-1] : (float)sp[-1];
        uint32_t ri = 0; EXEC_MEMCPY(&ri, &r, 4); sp[-1] = (uint64_t)ri; FAST_NEXT();
    } FAST_H_END
    FAST_H(0xb6, FAST_C(0xb6)) {
        double dval; EXEC_MEMCPY(&dval, &sp[-1], 8);
        float r = (float)dval; uint32_t ri = 0; EXEC_MEMCPY(&ri, &r, 4);
        sp[-1] = (uint64_t)ri; FAST_NEXT();
    } FAST_H_END
    FAST_H(f64_conv, FAST_C(0xb7) FAST_C(0xb8) FAST_C(0xb9) FAST_C(0xba)) {
        double r = pc_ptr->opcode == 0xb7u ? (double)(int32_t)(uint32_t)sp[-1] :
                   pc_ptr->opcode == 0xb8u ? (double)(uint32_t)sp[-1] :
                   pc_ptr->opcode == 0xb9u ? (double)(int64_t)sp[-1] : (double)sp[-1];
        EXEC_MEMCPY(&sp[-1], &r, 8); FAST_NEXT();
    } FAST_H_END
    FAST_H(0xbb, FAST_C(0xbb)) {
        uint32_t fi = (uint32_t)sp[-1]; float fval; EXEC_MEMCPY(&fval, &fi, 4);
        double r = (double)fval; EXEC_MEMCPY(&sp[-1], &r, 8); FAST_NEXT();
    } FAST_H_END

    FAST_H(0xf0, FAST_C(0xf0)) {
        FAST_FLUSH_SEG(FAST_CUR_PC());
        FAST_GOTO_FAIL(exec_fast_trap_msg(VM(err), "branch into fused instruction"));
    } FAST_H_END
    FAST_H(0xfc, FAST_C(0xfc)) {
        if (pc_ptr->subop > 7u) FAST_FLUSH_SEG(FAST_CUR_PC());
        uint64_t *tmp_sp = sp;
        exec_status st = exec_fast_fc_op(VM(eng), pc_ptr, &tmp_sp, VM(err));
        sp = tmp_sp;
        if (__builtin_expect(st != EXEC_OK, 0)) {
            if (pc_ptr->subop <= 7u) FAST_FLUSH_SEG(FAST_CUR_PC());
            FAST_GOTO_FAIL(st);
        }
        FAST_NEXT();
    } FAST_H_END
    FAST_H(0xfe, FAST_C(0xfe)) {
        int handled = 0;
        uint64_t *tmp_sp = sp;
        exec_status st = exec_fast_inline_atomic(VM(eng), mem0, pc_ptr, &tmp_sp, VM(err), &handled);
        sp = tmp_sp;
        if (handled) {
            if (__builtin_expect(st != EXEC_OK, 0)) {
                FAST_FLUSH_SEG(FAST_CUR_PC());
                FAST_GOTO_FAIL(st);
            }
            FAST_NEXT();
        }
        FAST_FLUSH_SEG(FAST_CUR_PC());
        tmp_sp = sp;
        st = exec_fast_atomic_slow(VM(eng), pc_ptr, &tmp_sp, VM(err));
        sp = tmp_sp;
        if (st == EXEC_YIELD) FAST_GOTO_YIELD();
        if (st != EXEC_OK) FAST_GOTO_FAIL(st);
        FAST_NEXT();
    } FAST_H_END

    FAST_H_UNSUPPORTED {
        FAST_FLUSH_SEG(FAST_CUR_PC());
        FAST_GOTO_FAIL(exec_fail(VM(err), EXEC_ERROR_UNSUPPORTED, "unsupported fast opcode"));
    } FAST_H_END
