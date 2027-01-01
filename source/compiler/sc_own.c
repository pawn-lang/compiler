/*  PAWNO Ownership, Borrowing & Deterministic Destruction
 *
 *  Compile-time ownership analysis for opt-in modern PAWNO code.
 *  Legacy Pawn variables/functions have own_mode == owNONE and are never
 *  affected by these checks or by generated cleanup code.
 *
 *  Design notes:
 *   - Resources are cell handles into the injected static __rt_heap.
 *   - The compiler does not emit runtime borrow flags or reference counts for
 *     ownership checking: all moves/borrows/lifetimes are validated here.
 *   - Analysis is conservative at control-flow joins: if a resource may have
 *     been moved or borrowed on any path, it is marked "maybe unavailable" and
 *     subsequent use is rejected with a diagnostic instead of assuming safety.
 *
 *  Copyright (c) 2026
 *  This software is provided "as-is", without any express or implied warranty.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc.h"

extern int nestlevel;

#define OWN_ST_LIVE      0
#define OWN_ST_MOVED     1
#define OWN_ST_DESTROYED 2
#define OWN_ST_MAYBE     3

typedef struct s_own_entry {
  symbol *sym;
  char   state;
  char   initialized;
  char   own_mode;
  char   own_mut;
  char   own_const;
  int    scope;           /* nestlevel at declaration (0 = function args) */
  int    decl_line;
  int    decl_file;
  int    move_line;
  int    move_file;
  int    borrow_line;     /* most recent conflicting/active borrow location */
  int    shared_count;
  int    mut_count;
  symbol *borrow_owner;   /* resolved root owner for borrowed references */
  int    borrow_depth;    /* scope of resolved root owner */
} own_entry_t;

typedef struct s_own_snapshot {
  own_entry_t *items;
  int count;
} own_snapshot_t;

static own_entry_t *g_entries = NULL;
static int g_count = 0;
static int g_cap = 0;
static int g_active = FALSE;
static int g_loop_depth = 0;

static own_entry_t *own_find(symbol *sym)
{
  int i;
  if (sym == NULL)
    return NULL;
  for (i = g_count - 1; i >= 0; i--) {
    if (g_entries[i].sym == sym)
      return &g_entries[i];
  }
  return NULL;
}

static own_entry_t *own_add(symbol *sym)
{
  own_entry_t *e;
  if (g_count >= g_cap) {
    int ncap = (g_cap == 0) ? 64 : g_cap * 2;
    own_entry_t *n = (own_entry_t *)realloc(g_entries, (size_t)ncap * sizeof(own_entry_t));
    if (n == NULL)
      return NULL;
    g_entries = n;
    g_cap = ncap;
  }
  e = &g_entries[g_count++];
  memset(e, 0, sizeof(*e));
  e->sym = sym;
  e->state = OWN_ST_LIVE;
  if (sym != NULL) {
    e->own_mode = sym->own_mode;
    e->own_mut = sym->own_mut;
    e->own_const = sym->own_const;
    e->scope = (sym->vclass == sLOCAL) ? sym->compound : -1;
    e->decl_line = sym->own_decl_line;
    e->decl_file = sym->own_decl_file;
  }
  return e;
}

static void own_drop_index(int idx)
{
  if (idx < 0 || idx >= g_count)
    return;
  if (idx != g_count - 1)
    memmove(&g_entries[idx], &g_entries[idx + 1],
            (size_t)(g_count - idx - 1) * sizeof(own_entry_t));
  g_count--;
}

static int own_file_id(void)
{
  return diag_find_file(inpfname);
}

SC_FUNC void own_note_at(const char *message, int line, int is_help)
{
  source_span_t span;
  memset(&span, 0, sizeof(span));
  span.file_id = own_file_id();
  span.line = line;
  diag_add_pending_note(is_help ? "help" : "note", message, &span, NULL);
}

SC_FUNC void own_note_decl(const symbol *sym)
{
  char buf[256];
  if (sym == NULL)
    return;
  snprintf(buf, sizeof(buf), "ownership of \"%s\" declared here", sym->name);
  own_note_at(buf, sym->own_decl_line > 0 ? sym->own_decl_line : fline, FALSE);
}

/* -------------------------------------------------------------------------
 * Phase 1: Grammar
 *   <owned>
 *   <borrowed>
 *   <borrowed, const>
 *   <borrowed, mut>
 * ------------------------------------------------------------------------- */

SC_FUNC int own_parse_qualifier(int *mode, int *is_mut, int *is_const)
{
  cell val;
  char *st;
  int tok;

  *mode = owNONE;
  *is_mut = FALSE;
  *is_const = FALSE;
  if (!matchtoken('<'))
    return FALSE;

  sc_need_slice_rt = TRUE;    /* ensure runtime is injected via reparse */
  tok = lex(&val, &st);
  if (tok != tSYMBOL) {
    error(10);
    while (!matchtoken('>') && freading && !matchtoken(';'))
      lex(&val, &st);
    return TRUE;
  }
  if (strcmp(st, "owned") == 0) {
    *mode = owOWNED;
  } else if (strcmp(st, "borrowed") == 0) {
    *mode = owBORROWED;
  } else {
    error(10);
    while (!matchtoken('>') && freading && !matchtoken(';'))
      lex(&val, &st);
    return TRUE;
  }
  if (*mode == owBORROWED) {
    while (matchtoken(',')) {
      tok = lex(&val, &st);
      if (tok == tCONST) {
        *is_const = TRUE;
      } else if (tok == tSYMBOL && strcmp(st, "mut") == 0) {
        *is_mut = TRUE;
      } else {
        error(10);
        break;
      }
    }
    if (*is_mut && *is_const)
      error(10);         /* mutually exclusive qualifiers */
  }
  needtoken('>');
  return TRUE;
}

SC_FUNC int own_is_managed(const symbol *sym)
{
  return sym != NULL && sym->own_mode != owNONE;
}

/* -------------------------------------------------------------------------
 * State lifecycle
 * ------------------------------------------------------------------------- */

SC_FUNC void own_init(void)
{
  g_count = 0;
  g_loop_depth = 0;
  g_active = (sc_status == statWRITE);
}

SC_FUNC void own_func_begin(symbol *func)
{
  own_init();
  g_active = (sc_status == statWRITE) && (func != NULL) && ((func->usage & uNATIVE) == 0);
  /* register function parameters that carry ownership annotations */
  if (g_active && func != NULL && func->dim.arglist != NULL) {
    arginfo *arg = func->dim.arglist;
    int i;
    for (i = 0; arg[i].ident != 0 && arg[i].ident != iVARARGS; i++) {
      if (arg[i].own_mode != owNONE) {
        symbol *psym = findloc(arg[i].name);
        if (psym != NULL) {
          own_register(psym, arg[i].own_mode, arg[i].own_mut, arg[i].own_const);
          {
            own_entry_t *ae = own_find(psym);
            if (ae != NULL)
              ae->initialized = TRUE;
          }
        }
      }
    }
  }
}

SC_FUNC void own_func_end(void)
{
  g_active = FALSE;
  g_count = 0;
  g_loop_depth = 0;
}

SC_FUNC void own_register(symbol *sym, int mode, int is_mut, int is_const)
{
  own_entry_t *e;
  if (sym == NULL)
    return;
  sym->own_mode = (char)mode;
  sym->own_mut = (char)is_mut;
  sym->own_const = (char)is_const;
  sym->own_decl_line = fline;
  sym->own_decl_file = own_file_id();
  if (mode == owBORROWED)
    sc_need_slice_rt = TRUE;
  if (mode == owOWNED && sc_status == statFIRST) {
    if (sym->strict_type == stJSON) {
      symbol *fs = own_find_runtime("__json_destroy");
      if (fs != NULL) markusage(fs, uREAD);
    } else if ((sym->flags & flagSTRING) != 0) {
      symbol *fs = own_find_runtime("__str_free");
      if (fs != NULL) markusage(fs, uREAD);
    } else if ((sym->flags & flagSLICE) != 0) {
      symbol *fs = own_find_runtime("__slice_free");
      if (fs != NULL) markusage(fs, uREAD);
    } else {
      symbol *fs = own_find_runtime("__rt_heap_free");
      if (fs != NULL) markusage(fs, uREAD);
      if (sym->strict_type == stCLASS) {
        class_info_t *cls = oop_find_class_by_id(sym->class_id);
        if (cls != NULL && oop_has_any_dtor(cls)) {
          symbol *pt = own_find_runtime("__oop_push_this");
          symbol *pp = own_find_runtime("__oop_pop_this");
          symbol *bd = oop_find_dtor(cls);
          int ci, ncls = oop_get_class_count();
          if (pt != NULL) markusage(pt, uREAD);
          if (pp != NULL) markusage(pp, uREAD);
          if (bd != NULL) markusage(bd, uREAD);
          for (ci = 0; ci < ncls; ci++) {
            class_info_t *sub = oop_get_class_at(ci);
            if (sub != NULL && oop_is_subclass(sub->id, cls->id)) {
              symbol *sd = oop_find_dtor(sub);
              if (sd != NULL)
                markusage(sd, uREAD);
            }
          }
        }
      }
    }
  }
  if (!g_active)
    return;
  e = own_find(sym);
  if (e == NULL)
    e = own_add(sym);
  if (e == NULL)
    return;
  e->state = OWN_ST_LIVE;
  e->initialized = FALSE;      /* set by own_check_store / own_func_begin */
  e->own_mode = (char)mode;
  e->own_mut = (char)is_mut;
  e->own_const = (char)is_const;
  e->scope = (sym->vclass == sLOCAL) ? sym->compound : -1;
  e->decl_line = fline;
  e->decl_file = sym->own_decl_file;
  if (mode == owBORROWED && is_mut)
    sym->own_mode = owBORROWED;
}

SC_FUNC void own_unregister(symbol *sym)
{
  own_entry_t *e = own_find(sym);
  if (e != NULL)
    own_drop_index((int)(e - g_entries));
}

/* -------------------------------------------------------------------------
 * Checks
 * ------------------------------------------------------------------------- */

static int own_require_readable(symbol *sym)
{
  own_entry_t *e;
  if (!g_active || sym == NULL)
    return TRUE;
  e = own_find(sym);
  if (e == NULL)
    return TRUE;
  if (!e->initialized && (sym->own_mode == owBORROWED || sym->own_mode == owOWNED)) {
    own_note_decl(sym);
    error(325, sym->name);
    return FALSE;
  }
  if (e->state == OWN_ST_MOVED || e->state == OWN_ST_DESTROYED) {
    char buf[256];
    snprintf(buf, sizeof(buf), "%s \"%s\" on line %d",
             e->state == OWN_ST_DESTROYED ? "destroyed" : "moved",
             sym->name, e->move_line);
    own_note_decl(sym);
    own_note_at(buf, e->move_line, FALSE);
    own_note_at("use move() to transfer ownership explicitly", fline, TRUE);
    error(300, sym->name, e->move_line);
    return FALSE;
  }
  if (e->state == OWN_ST_MAYBE) {
    own_note_decl(sym);
    error(312, sym->name);
    return FALSE;
  }
  if (e->mut_count > 0) {
    own_note_decl(sym);
    own_note_at("active mutable borrow", e->borrow_line, FALSE);
    error(321, sym->name, e->borrow_line);
    return FALSE;
  }
  return TRUE;
}

SC_FUNC int own_check_read(symbol *sym)
{
  return own_require_readable(sym);
}

SC_FUNC int own_check_mutate(symbol *sym)
{
  own_entry_t *e;
  if (!g_active || sym == NULL)
    return TRUE;
  if (!own_require_readable(sym))
    return FALSE;
  if (sym->own_mode == owBORROWED && (!sym->own_mut || sym->own_const)) {
    own_note_decl(sym);
    error(318, sym->name);
    return FALSE;
  }
  e = own_find(sym);
  if (e != NULL && sym->own_mode == owOWNED && (e->shared_count > 0 || e->mut_count > 0)) {
    own_note_decl(sym);
    own_note_at("active borrow prevents mutating the owner", e->borrow_line, FALSE);
    error(321, sym->name, e->borrow_line);
    return FALSE;
  }
  return TRUE;
}

SC_FUNC int own_check_move(symbol *sym)
{
  own_entry_t *e;
  if (!g_active || sym == NULL)
    return TRUE;
  if (!own_require_readable(sym))
    return FALSE;
  if (sym->own_mode == owNONE && (sym->strict_type >= stINT || sym->own_const)) {
    own_note_decl(sym);
    error(322, sym->name);
    return FALSE;
  }
  if (sym->own_mode == owBORROWED) {
    own_note_decl(sym);
    error(322, sym->name);
    return FALSE;
  }
  e = own_find(sym);
  if (e != NULL) {
    if (e->shared_count > 0 || e->mut_count > 0) {
      own_note_decl(sym);
      own_note_at("active borrow prevents moving the owner", e->borrow_line, FALSE);
      error(301, sym->name, e->borrow_line);
      return FALSE;
    }
    if (e->state == OWN_ST_MOVED) {
      error(302, sym->name);
      return FALSE;
    }
  }
  if (g_loop_depth > 0 && sym->vclass == sLOCAL && sym->compound < nestlevel) {
    own_note_decl(sym);
    error(315, sym->name);
    return FALSE;
  }
  return TRUE;
}

SC_FUNC int own_check_clone(symbol *sym)
{
  if (!g_active || sym == NULL)
    return TRUE;
  if (!own_require_readable(sym))
    return FALSE;
  if (sym->strict_type == stCLASS) {
    class_info_t *cls = oop_find_class_by_id(sym->class_id);
    if (cls == NULL || cls->is_interface) {
      error(314);
      return FALSE;
    }
    return TRUE;
  }
  if (sym->strict_type != stJSON && !(sym->flags & flagSTRING) && !(sym->flags & flagSLICE)) {
    error(314);
    return FALSE;
  }
  return TRUE;
}

SC_FUNC int own_check_delete(symbol *sym)
{
  own_entry_t *e;
  if (!g_active || sym == NULL)
    return TRUE;
  if (sym->own_mode == owBORROWED) {
    own_note_decl(sym);
    error(323, sym->name);
    return FALSE;
  }
  if (!own_require_readable(sym))
    return FALSE;
  e = own_find(sym);
  if (e != NULL && (e->shared_count > 0 || e->mut_count > 0)) {
    own_note_decl(sym);
    own_note_at("active borrow prevents destroying the owner", e->borrow_line, FALSE);
    error(307, sym->name, e->borrow_line);
    return FALSE;
  }
  return TRUE;
}

SC_FUNC void own_mark_moved(symbol *sym)
{
  own_entry_t *e = own_find(sym);
  if (e == NULL) {
    if (!g_active && sym != NULL)
      return;
    e = own_add(sym);
  }
  if (e == NULL)
    return;
  e->state = OWN_ST_MOVED;
  e->initialized = TRUE;
  e->move_line = fline;
  e->move_file = own_file_id();
}

SC_FUNC void own_mark_destroyed(symbol *sym)
{
  own_entry_t *e = own_find(sym);
  if (e == NULL)
    e = own_add(sym);
  if (e == NULL)
    return;
  e->state = OWN_ST_DESTROYED;
  e->initialized = TRUE;
  e->move_line = fline;
  e->move_file = own_file_id();
}

/* Resolve the root owner of a symbol (following chains of borrowed refs). */
static symbol *own_root_owner(symbol *sym)
{
  own_entry_t *e;
  int depth = 0;
  if (sym == NULL)
    return NULL;
  while (sym->own_mode == owBORROWED && depth++ < 32) {
    e = own_find(sym);
    if (e == NULL || e->borrow_owner == NULL)
      return NULL;
    sym = e->borrow_owner;
  }
  return sym;
}

static int own_check_lifetime(symbol *root, int target_scope)
{
  own_entry_t *e = own_find(root);
  int owner_scope = (e != NULL && e->scope >= 0) ? e->scope
                    : (root->vclass == sLOCAL ? root->compound : -1);
  /* Static/global owners outlive every local scope. */
  if (owner_scope < 0)
    return TRUE;
  if (root->vclass != sLOCAL || root->own_mode == owNONE)
    return TRUE;
  /* A borrow may only live in a scope at least as deep as its owner's scope. */
  if (target_scope < owner_scope) {
    own_note_decl(root);
    error(306, root->name);
    return FALSE;
  }
  return TRUE;
}

static int own_begin_borrow(symbol *sym, symbol *borrow_var, int is_mut, int depth)
{
  own_entry_t *e, *root_e, *be;
  symbol *root;
  if (!g_active || sym == NULL || borrow_var == NULL)
    return TRUE;
  if (!own_require_readable(sym))
    return FALSE;
  root = own_root_owner(sym);
  if (root == NULL) {
    error(308);
    return FALSE;
  }
  e = own_find(sym);
  root_e = own_find(root);
  if (!own_check_lifetime(root, depth))
    return FALSE;
  if (is_mut) {
    if (g_loop_depth > 0 && root->vclass == sLOCAL && root->compound < nestlevel) {
      own_note_decl(root);
      error(315, root->name);
      return FALSE;
    }
    if (root_e != NULL) {
      if (root_e->mut_count > 0) {
        own_note_decl(root);
        own_note_at("first mutable borrow", root_e->borrow_line, FALSE);
        error(303, root->name, root_e->borrow_line);
        return FALSE;
      }
      if (root_e->shared_count > 0) {
        own_note_decl(root);
        own_note_at("active shared borrow", root_e->borrow_line, FALSE);
        error(304, root->name, root_e->borrow_line);
        return FALSE;
      }
    }
    if ((e != NULL && e->own_const) || (root_e != NULL && root_e->own_const)
        || root->own_const || (sym != NULL && sym->own_const)) {
      error(318, root->name);
      return FALSE;
    }
    if (root_e == NULL) {
      root_e = own_add(root);
      if (root_e != NULL)
        root_e->initialized = TRUE;
    }
    root_e->mut_count = 1;
    root_e->borrow_line = fline;
  } else {
    if (root_e != NULL && root_e->mut_count > 0) {
      own_note_decl(root);
      own_note_at("active mutable borrow", root_e->borrow_line, FALSE);
      error(305, root->name, root_e->borrow_line);
      return FALSE;
    }
    if (root_e == NULL) {
      root_e = own_add(root);
      if (root_e != NULL)
        root_e->initialized = TRUE;
    }
    root_e->shared_count++;
    if (root_e->borrow_line == 0)
      root_e->borrow_line = fline;
  }
  be = own_find(borrow_var);
  if (be == NULL)
    be = own_add(borrow_var);
  be->state = OWN_ST_LIVE;
  be->initialized = TRUE;
  be->borrow_owner = root;
  be->borrow_depth = (root_e != NULL && root_e->scope >= 0) ? root_e->scope : -1;
  be->borrow_line = fline;
  be->own_mut = (char)is_mut;
  be->own_mode = owBORROWED;
  return TRUE;
}

SC_FUNC int own_begin_shared_borrow(symbol *sym, symbol *borrow_var, int depth)
{
  return own_begin_borrow(sym, borrow_var, FALSE, depth);
}

SC_FUNC int own_begin_mut_borrow(symbol *sym, symbol *borrow_var, int depth)
{
  return own_begin_borrow(sym, borrow_var, TRUE, depth);
}

SC_FUNC void own_end_borrow(symbol *borrow_var)
{
  own_entry_t *be, *re;
  if (!g_active || borrow_var == NULL)
    return;
  be = own_find(borrow_var);
  if (be == NULL)
    return;
  if (be->borrow_owner != NULL) {
    re = own_find(be->borrow_owner);
    if (re != NULL) {
      if (be->own_mut && re->mut_count > 0)
        re->mut_count--;
      else if (!be->own_mut && re->shared_count > 0)
        re->shared_count--;
      if (re->mut_count == 0 && re->shared_count == 0)
        re->borrow_line = 0;
    }
  }
  be->borrow_owner = NULL;
  be->state = OWN_ST_MOVED;   /* expired borrow cannot be reused */
}

/* -------------------------------------------------------------------------
 * Assignment / initialization checking
 * ------------------------------------------------------------------------- */

SC_FUNC void own_check_store(symbol *dest, int expr_kind, symbol *expr_sym)
{
  own_entry_t *de;
  int fresh;

  if (!g_active || dest == NULL)
    return;
  /* Expression without provenance is a freshly created owned resource when it
   * has a managed strict type (JSON literal, json_parse(), new Class(), ...). */
  fresh = (expr_kind == oexNONE && expr_sym == NULL &&
           (sc_last_expr_strict_type == stJSON ||
            sc_last_expr_strict_type == stSTRING ||
            sc_last_expr_strict_type == stCLASS ||
            sc_last_expr_is_string ||
            sc_last_expr_is_slice));
  de = own_find(dest);
  if (de == NULL)
    de = own_add(dest);

  if (dest->own_mode == owOWNED) {
    if (de->initialized && de->state == OWN_ST_LIVE) {
      own_note_decl(dest);
      error(309, dest->name);
      return;
    }
    if (expr_kind == oexBORROW_SH || expr_kind == oexBORROW_MUT ||
        (expr_sym != NULL && expr_sym->own_mode == owBORROWED)) {
      own_note_decl(dest);
      error(310, dest->name);
      return;
    }
    if (expr_kind == oexMOVE) {
      if (!own_check_move(expr_sym))
        return;
      own_mark_moved(expr_sym);
    } else if (expr_kind == oexVAR && expr_sym != NULL && expr_sym->own_mode == owOWNED) {
      own_note_decl(dest);
      own_note_at("use move() to transfer ownership without copying", fline, TRUE);
      error(317, dest->name);
      return;
    } else if (!fresh && expr_kind != oexFRESH && expr_kind != oexCLONE) {
      own_note_decl(dest);
      error(317, dest->name);
      return;
    }
    de->state = OWN_ST_LIVE;
    de->initialized = TRUE;
    de->move_line = 0;
    de->own_mode = owOWNED;
    de->own_mut = 0;
    de->own_const = 0;
    de->scope = (dest->vclass == sLOCAL) ? dest->compound : -1;
    if (de->decl_line == 0)
      de->decl_line = dest->own_decl_line;
    return;
  }

  if (dest->own_mode == owBORROWED) {
    own_end_borrow(dest);
    if (expr_kind == oexBORROW_MUT) {
      if (!dest->own_mut || dest->own_const) {
        error(318, dest->name);
        return;
      }
      own_begin_mut_borrow(expr_sym, dest, dest->vclass == sLOCAL ? dest->compound : -1);
      return;
    }
    if (dest->own_mut && !dest->own_const) {
      error(318, dest->name);
      return;
    }
    if (expr_kind == oexBORROW_SH || expr_kind == oexVAR ||
        ((expr_kind == oexNONE || expr_kind == oexFRESH || expr_kind == oexCLONE || expr_kind == oexMOVE)
         && expr_sym != NULL && (expr_sym->own_mode != owNONE || expr_kind == oexMOVE))) {
      if (expr_kind != oexBORROW_SH && expr_kind != oexVAR) {
        error(311);
        return;
      }
      own_begin_shared_borrow(expr_sym, dest, dest->vclass == sLOCAL ? dest->compound : -1);
      return;
    }
    if (fresh || expr_kind == oexFRESH || expr_kind == oexCLONE) {
      error(311);
      return;
    }
    return;
  }

  /* Legacy destination: reject untracked aliasing/transfer of managed handles. */
  if (expr_kind == oexMOVE || expr_kind == oexBORROW_MUT ||
      (expr_sym != NULL && expr_sym->own_mode != owNONE &&
       (expr_kind == oexVAR || expr_kind == oexBORROW_SH))) {
    own_note_decl(expr_sym);
    error(324, dest->name);
  }
}

SC_FUNC void own_check_call_arg(const arginfo *formal, int expr_kind, symbol *expr_sym, int expr_stype, int expr_is_str)
{
  int fresh;
  if (!g_active || formal == NULL)
    return;
  fresh = (expr_kind == oexFRESH || expr_kind == oexCLONE ||
           (expr_kind == oexNONE && expr_sym == NULL &&
            (expr_stype == stJSON || expr_stype == stSTRING || expr_stype == stCLASS || expr_is_str)));
  if (formal->own_mode == owOWNED) {
    if (expr_kind == oexBORROW_SH || expr_kind == oexBORROW_MUT ||
        (expr_sym != NULL && expr_sym->own_mode == owBORROWED)) {
      error(310, formal->name);
      return;
    }
    if (expr_kind == oexMOVE) {
      if (own_check_move(expr_sym))
        own_mark_moved(expr_sym);
      return;
    }
    if (expr_kind == oexVAR && expr_sym != NULL && expr_sym->own_mode == owOWNED) {
      error(317, formal->name);
      return;
    }
    if (!fresh)
      error(317, formal->name);
    return;
  }
  if (formal->own_mode == owBORROWED) {
    if (formal->own_mut && !formal->own_const) {
      if (expr_kind != oexBORROW_MUT) {
        error(318, formal->name);
        return;
      }
      if (expr_sym != NULL) {
        own_entry_t *re;
        if (!own_require_readable(expr_sym))
          return;
        if (expr_sym->own_const || (expr_sym->own_mode == owBORROWED && !expr_sym->own_mut)) {
          error(318, expr_sym->name);
          return;
        }
        re = own_find(own_root_owner(expr_sym));
        if (re != NULL && re->shared_count > 0)
          error(304, expr_sym->name, re->borrow_line);
        else if (re != NULL && re->mut_count > 0)
          error(303, expr_sym->name, re->borrow_line);
      }
      return;
    }
    if (expr_kind == oexBORROW_MUT) {
      error(318, formal->name);
      return;
    }
    if (expr_sym != NULL)
      own_require_readable(expr_sym);
    return;
  }
}

/* -------------------------------------------------------------------------
 * Deterministic destruction
 * ------------------------------------------------------------------------- */

SC_FUNC symbol *own_find_runtime(const char *name)
{
  symbol *s = findglb((char *)name, sGLOBAL);
  if (s != NULL && s->ident == iFUNCTN)
    return s;
  return NULL;
}

static void own_emit_rt_call(const char *name, int nargs)
{
  symbol *s = own_find_runtime(name);
  pushval((cell)nargs * sizeof(cell));
  if (s != NULL) {
    ffcall(s, NULL, nargs);
    if (sc_status != statSKIP)
      markusage(s, uREAD);
  }
}

static void own_call_slice_rt(const char *name, int nargs)
{
  own_emit_rt_call(name, nargs);
}

SC_FUNC void own_emit_destroy(symbol *sym)
{
  value v;
  class_info_t *cls;
  if (sym == NULL || !g_active)
    return;
  memset(&v, 0, sizeof(v));
  v.sym = sym;
  v.ident = iVARIABLE;
  rvalue(&v);                /* handle in PRI */
  if (sym->strict_type == stJSON) {
    sc_need_slice_rt = TRUE;
    sc_need_json_rt = TRUE;
    pushreg(sPRI);
    own_emit_rt_call("__json_destroy", 1);
  } else if ((sym->flags & flagSTRING) != 0) {
    sc_need_slice_rt = TRUE;
    pushreg(sPRI);
    own_emit_rt_call("__str_free", 1);
  } else if ((sym->flags & flagSLICE) != 0) {
    sc_need_slice_rt = TRUE;
    pushreg(sPRI);
    own_emit_rt_call("__slice_free", 1);
  } else if (sym->strict_type == stCLASS &&
             (cls = oop_find_class_by_id(sym->class_id)) != NULL &&
             oop_has_any_dtor(cls)) {
    class_info_t *ecls = (pc_optimize > sOPTIMIZE_NONE && sym->exact_class_id > 0)
                         ? oop_find_class_by_id(sym->exact_class_id) : NULL;
    if (ecls != NULL && !ecls->is_interface && !oop_has_any_dtor(ecls)) {
      /* Concrete subclass has no destructor: skip __oop_push_this/dtor/__oop_pop_this */
      sc_need_slice_rt = TRUE;
      pushreg(sPRI);
      own_emit_rt_call("__rt_heap_free", 1);
      if (sc_status == statWRITE)
        opt_stats.own_elided++;
    } else if (ecls != NULL && !ecls->is_interface && ecls->has_destructor) {
      /* Devirtualize destructor call directly to concrete class */
      symbol *dsym = findglb(ecls->dtor_mangled, sGLOBAL);
      sc_need_slice_rt = TRUE;
      pushreg(sPRI);
      own_call_slice_rt("__oop_push_this", 1);
      if (dsym != NULL && dsym->ident == iFUNCTN) {
        pushreg(sPRI);
        pushval(sizeof(cell));
        ffcall(dsym, NULL, 1);
        if (sc_status != statSKIP)
          markusage(dsym, uREAD);
        if (sc_status == statWRITE)
          opt_stats.own_elided++;
      } else {
        oop_emit_dtor_call(cls);
      }
      own_call_slice_rt("__oop_pop_this", 0);
      pushreg(sPRI);
      own_emit_rt_call("__rt_heap_free", 1);
    } else {
      /* Save obj in __oop_push_this, call dtor(obj) (virtual if overridden), restore obj, free heap block */
      sc_need_slice_rt = TRUE;
      pushreg(sPRI);
      own_call_slice_rt("__oop_push_this", 1); /* returns obj in PRI */
      oop_emit_dtor_call(cls);
      own_call_slice_rt("__oop_pop_this", 0);  /* restores obj in PRI */
      pushreg(sPRI);
      own_emit_rt_call("__rt_heap_free", 1);
    }
  } else {
    sc_need_slice_rt = TRUE;
    pushreg(sPRI);
    own_emit_rt_call("__rt_heap_free", 1);
  }
}

SC_FUNC void own_emit_clone_ex(int strict_type, int class_id, int is_slice, int is_string)
{
  if (strict_type == stJSON) {
    sc_need_slice_rt = TRUE;
    sc_need_json_rt = TRUE;
    own_call_slice_rt("__json_clone", 1);
  } else if (is_slice) {
    sc_need_slice_rt = TRUE;
    own_call_slice_rt("__slice_clone", 1);
  } else if (strict_type == stCLASS) {
    class_info_t *cls = oop_find_class_by_id(class_id);
    int cells = (cls != NULL) ? (1 + cls->num_fields) : 1;
    sc_need_slice_rt = TRUE;
    ldconst((cell)cells, sPRI);
    pushreg(sPRI);
    own_call_slice_rt("__oop_clone", 2);
  } else {
    (void)is_string;
    sc_need_slice_rt = TRUE;
    own_call_slice_rt("__str_clone", 1);
  }
}

SC_FUNC void own_emit_clone(int strict_type, int class_id)
{
  own_emit_clone_ex(strict_type, class_id, FALSE, strict_type == stSTRING);
}

SC_FUNC void own_scope_cleanup(int level)
{
  int i, saved = FALSE;
  if (!g_active)
    return;
  /* 1. First end all borrows leaving this scope so same-scope owners are released cleanly. */
  for (i = g_count - 1; i >= 0; i--) {
    own_entry_t *e = &g_entries[i];
    int match = (level < 0) ? (e->scope >= 0) : (e->scope == level);
    if (match && e->own_mode == owBORROWED)
      own_end_borrow(e->sym);
  }
  /* 2. Check for any remaining borrows (from outer scopes) of owned locals leaving scope. */
  for (i = g_count - 1; i >= 0; i--) {
    own_entry_t *e = &g_entries[i];
    int match = (level < 0) ? (e->scope >= 0) : (e->scope == level);
    if (!match)
      continue;
    if (e->own_mode == owOWNED && e->state == OWN_ST_LIVE &&
        (e->shared_count > 0 || e->mut_count > 0)) {
      own_note_decl(e->sym);
      error(307, e->sym->name, e->borrow_line);
    }
  }
  /* 3. Deterministically destroy live owned locals in reverse declaration order. */
  {
    int need_save_pri = (level < 0 || pc_optimize == sOPTIMIZE_NONE);
    int destroyed_any = FALSE;
    for (i = g_count - 1; i >= 0; i--) {
      own_entry_t *e = &g_entries[i];
      int match = (level < 0) ? (e->scope >= 0) : (e->scope == level);
      if (!match)
        continue;
      if (e->own_mode == owOWNED && e->state == OWN_ST_LIVE) {
        if (need_save_pri && !saved) {
          pushreg(sPRI);
          saved = TRUE;
        }
        own_emit_destroy(e->sym);
        e->state = OWN_ST_DESTROYED;
        e->move_line = fline;
        destroyed_any = TRUE;
      }
    }
    if (destroyed_any && !need_save_pri && sc_status == statWRITE)
      opt_stats.own_elided++;
    if (saved)
      popreg(sPRI);
  }
  /* 4. Remove entries belonging to this scope. */
  for (i = g_count - 1; i >= 0; i--) {
    own_entry_t *e = &g_entries[i];
    int match = (level < 0) ? (e->scope >= 0) : (e->scope == level);
    if (match)
      own_drop_index(i);
  }
}

SC_FUNC void own_scope_cleanup_jump(int min_level, int save_pri)
{
  int i, saved = FALSE;
  if (!g_active)
    return;
  /* Emit deterministic destruction for all live owned locals in scopes
   * >= min_level without mutating/dropping tracking entries so outer
   * fallthrough paths after conditional break/continue/return/goto stay accurate. */
  for (i = g_count - 1; i >= 0; i--) {
    own_entry_t *e = &g_entries[i];
    if (e->scope < min_level)
      continue;
    if (e->own_mode == owOWNED && e->state == OWN_ST_LIVE) {
      if (save_pri && !saved) {
        pushreg(sPRI);
        saved = TRUE;
      }
      own_emit_destroy(e->sym);
    }
  }
  if (saved)
    popreg(sPRI);
}

SC_FUNC void own_scope_pop(int level)
{
  int i;
  if (!g_active)
    return;
  for (i = g_count - 1; i >= 0; i--) {
    own_entry_t *e = &g_entries[i];
    int match = (level < 0) ? (e->scope >= 0) : (e->scope == level);
    if (match && e->own_mode == owBORROWED)
      own_end_borrow(e->sym);
  }
  for (i = g_count - 1; i >= 0; i--) {
    own_entry_t *e = &g_entries[i];
    int match = (level < 0) ? (e->scope >= 0) : (e->scope == level);
    if (match)
      own_drop_index(i);
  }
}

SC_FUNC int own_scope_has_borrow_of(symbol *owner)
{
  int i;
  for (i = 0; i < g_count; i++) {
    if (g_entries[i].own_mode == owBORROWED &&
        g_entries[i].borrow_owner == owner &&
        g_entries[i].state == OWN_ST_LIVE)
      return TRUE;
  }
  return FALSE;
}

/* -------------------------------------------------------------------------
 * Conservative control-flow merging
 * ------------------------------------------------------------------------- */

SC_FUNC void *own_checkpoint(void)
{
  own_snapshot_t *snap;
  if (!g_active)
    return NULL;
  snap = (own_snapshot_t *)malloc(sizeof(own_snapshot_t));
  if (snap == NULL)
    return NULL;
  snap->count = g_count;
  snap->items = (own_entry_t *)malloc((size_t)(g_count > 0 ? g_count : 1) * sizeof(own_entry_t));
  if (snap->items == NULL) {
    free(snap);
    return NULL;
  }
  if (g_count > 0)
    memcpy(snap->items, g_entries, (size_t)g_count * sizeof(own_entry_t));
  return snap;
}

SC_FUNC void own_merge(void *cp)
{
  own_snapshot_t *snap = (own_snapshot_t *)cp;
  int i;
  if (!g_active || snap == NULL)
    return;
  for (i = 0; i < snap->count; i++) {
    own_entry_t *before = &snap->items[i];
    own_entry_t *cur = own_find(before->sym);
    if (cur == NULL)
      continue;
    if (cur->state != before->state ||
        cur->borrow_owner != before->borrow_owner ||
        cur->own_mut != before->own_mut) {
      cur->state = OWN_ST_MAYBE;
      if (before->move_line > 0 && cur->move_line == 0)
        cur->move_line = before->move_line;
    }
    if (before->shared_count > cur->shared_count)
      cur->shared_count = before->shared_count;
    if (before->mut_count > cur->mut_count)
      cur->mut_count = before->mut_count;
    if (cur->borrow_owner == NULL && before->borrow_owner != NULL)
      cur->borrow_owner = before->borrow_owner;
    if (cur->borrow_line == 0)
      cur->borrow_line = before->borrow_line;
  }
  free(snap->items);
  free(snap);
}

SC_FUNC void own_enter_loop(void)
{
  g_loop_depth++;
}

SC_FUNC void own_leave_loop(void *cp)
{
  own_merge(cp);
  if (g_loop_depth > 0)
    g_loop_depth--;
}
