/*  PAWNO Ownership, Borrowing & Deterministic Destruction
 *
 *  Opt-in compile-time ownership analysis for modern PAWNO.
 *  Legacy untyped Pawn code is completely unaffected.
 *
 *  Copyright (c) 2026
 *  This software is provided "as-is", without any express or implied warranty.
 */

#ifndef SC_OWN_H
#define SC_OWN_H

#include "sc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Parse "<owned>", "<borrowed>", "<borrowed, const>", "<borrowed, mut>"
 * immediately following a symbol name or return type.
 * Returns TRUE if an ownership qualifier was consumed, FALSE otherwise.
 * On malformed qualifier, reports a diagnostic and returns TRUE.
 */
SC_FUNC int own_parse_qualifier(int *mode, int *is_mut, int *is_const);

/* Return TRUE if a symbol/expression participates in ownership checking. */
SC_FUNC int own_is_managed(const symbol *sym);

/* Ownership state lifecycle (called only in statWRITE passes) */
SC_FUNC void own_init(void);
SC_FUNC void own_func_begin(symbol *func);
SC_FUNC void own_func_end(void);
SC_FUNC void own_register(symbol *sym, int mode, int is_mut, int is_const);
SC_FUNC void own_unregister(symbol *sym);

/* Read / move / borrow / mutate / call checks */
SC_FUNC int  own_check_read(symbol *sym);
SC_FUNC int  own_check_mutate(symbol *sym);
SC_FUNC int  own_check_move(symbol *sym);
SC_FUNC int  own_check_clone(symbol *sym);
SC_FUNC int  own_check_delete(symbol *sym);
SC_FUNC void own_check_call_arg(const arginfo *formal, int expr_kind, symbol *expr_sym, int expr_stype, int expr_is_str);
SC_FUNC int  own_begin_shared_borrow(symbol *sym, symbol *borrow_var, int depth);
SC_FUNC int  own_begin_mut_borrow(symbol *sym, symbol *borrow_var, int depth);
SC_FUNC void own_end_borrow(symbol *borrow_var);
SC_FUNC void own_mark_moved(symbol *sym);
SC_FUNC void own_mark_destroyed(symbol *sym);

/* Assignment / initialization checks (invoked from store()) */
SC_FUNC void own_check_store(symbol *dest, int expr_kind, symbol *expr_sym);

/* Scope cleanup & deterministic destruction */
SC_FUNC void own_scope_cleanup(int level);
SC_FUNC void own_scope_cleanup_jump(int min_level, int save_pri);
SC_FUNC void own_scope_pop(int level);
SC_FUNC int  own_scope_has_borrow_of(symbol *owner);

/* Conservative control-flow merges */
SC_FUNC void *own_checkpoint(void);
SC_FUNC void  own_merge(void *cp);
SC_FUNC void  own_enter_loop(void);
SC_FUNC void  own_leave_loop(void *cp);

/* Diagnostics with declaration/conflict notes */
SC_FUNC void own_note_decl(const symbol *sym);
SC_FUNC void own_note_at(const char *message, int line, int is_help);

/* Runtime helpers needed by ownership cleanup / clone */
SC_FUNC symbol *own_find_runtime(const char *name);
SC_FUNC void    own_emit_destroy(symbol *sym);
SC_FUNC void    own_emit_clone(int strict_type, int class_id);
SC_FUNC void    own_emit_clone_ex(int strict_type, int class_id, int is_slice, int is_string);

#ifdef __cplusplus
}
#endif

#endif /* SC_OWN_H */
