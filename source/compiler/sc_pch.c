/*  Pawn compiler - Precompiled Header State Snapshot (#pragma cache_point)
 *
 *  Serializes Pass-1 compiler state (glbtab, subst, alias, tagname_tab,
 *  libname_tab, automatons/states, dbgstrings, litq, scalars) and Pass-2
 *  preprocessed stream up to #pragma cache_point into .pawn-cache/*.pch.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32) || defined(__WIN32__)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
#  include <process.h>
#  define pch_mkdir(d) _mkdir(d)
#  define pch_getpid() _getpid()
#else
#  if defined(HAVE_UNISTD_H)
#    include <unistd.h>
#  endif
#  define pch_mkdir(d) mkdir(d, 0755)
#  define pch_getpid() ((int)getpid())
#endif

#include "sc.h"
#include "sc_pch.h"

/* Accessors from sclist.c & sc2.c */
extern stringpair *sclist_get_subst_head(void);
extern stringpair *sclist_get_alias_head(void);
extern stringlist *sclist_get_dbgstrings(void);
extern void        sclist_insert_dbgstring_raw(const char *str);
extern void        sc_symbol_cache_add(symbol *sym);
extern void        sc_get_warnstack_disable(unsigned char *out_buf, size_t len);
extern void        sc_set_warnstack_disable(const unsigned char *in_buf, size_t len);
extern void       *sc_statelist_get_head(void);
extern void        sc_statelist_get_node(const void *node, const void **next_out,
                                         int *fsa_out, int *listid_out,
                                         const int **states_out, int *numstates_out);
extern void        sc_statelist_append_raw(int fsa, int listid, const int *states, int numstates);
extern void        oop_pch_reset(void);
extern int         oop_pch_get_class_count(void);
extern const class_info_t *oop_pch_get_class(int idx);
extern int         oop_pch_append_class(const class_info_t *cls);
extern int         oop_pch_get_vslot_count(void);
extern const char *oop_pch_get_vslot(int idx);
extern void        oop_pch_append_vslot(const char *name);

/* -------------------------------------------------------------------------
 * Dynamic Growable Byte Buffer for Serialization
 * ------------------------------------------------------------------------- */

typedef struct s_pch_buf {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    size_t   pos;
} pch_buf_t;

static int buf_ensure(pch_buf_t *b, size_t add)
{
    if (b->len + add <= b->cap)
        return 1;
    size_t new_cap = (b->cap == 0) ? 65536 : b->cap * 2;
    while (new_cap < b->len + add)
        new_cap *= 2;
    uint8_t *p = (uint8_t *)realloc(b->data, new_cap);
    if (p == NULL)
        return 0;
    b->data = p;
    b->cap = new_cap;
    return 1;
}

static int buf_write(pch_buf_t *b, const void *src, size_t sz)
{
    if (sz == 0)
        return 1;
    if (!buf_ensure(b, sz))
        return 0;
    memcpy(b->data + b->len, src, sz);
    b->len += sz;
    return 1;
}

static int buf_write_u8(pch_buf_t *b, uint8_t v)   { return buf_write(b, &v, 1); }
static int buf_write_i16(pch_buf_t *b, int16_t v)  { return buf_write(b, &v, 2); }
static int buf_write_u16(pch_buf_t *b, uint16_t v) { return buf_write(b, &v, 2); }
static int buf_write_i32(pch_buf_t *b, int32_t v)  { return buf_write(b, &v, 4); }
static int buf_write_u32(pch_buf_t *b, uint32_t v) { return buf_write(b, &v, 4); }
static int buf_write_i64(pch_buf_t *b, int64_t v)  { return buf_write(b, &v, 8); }
static int buf_write_cell(pch_buf_t *b, cell v)    { return buf_write(b, &v, sizeof(cell)); }

static int buf_write_str(pch_buf_t *b, const char *s)
{
    if (s == NULL)
        return buf_write_i32(b, -1);
    int32_t slen = (int32_t)strlen(s);
    if (!buf_write_i32(b, slen))
        return 0;
    return buf_write(b, s, (size_t)slen);
}

static int buf_read(pch_buf_t *b, void *dst, size_t sz)
{
    if (sz == 0)
        return 1;
    if (b->pos + sz > b->len)
        return 0;
    memcpy(dst, b->data + b->pos, sz);
    b->pos += sz;
    return 1;
}

static int buf_read_u8(pch_buf_t *b, uint8_t *v)   { return buf_read(b, v, 1); }
static int buf_read_i16(pch_buf_t *b, int16_t *v)  { return buf_read(b, v, 2); }
static int buf_read_u16(pch_buf_t *b, uint16_t *v) { return buf_read(b, v, 2); }
static int buf_read_i32(pch_buf_t *b, int32_t *v)  { return buf_read(b, v, 4); }
static int buf_read_u32(pch_buf_t *b, uint32_t *v) { return buf_read(b, v, 4); }
static int buf_read_i64(pch_buf_t *b, int64_t *v)  { return buf_read(b, v, 8); }
static int buf_read_cell(pch_buf_t *b, cell *v)    { return buf_read(b, v, sizeof(cell)); }

static int buf_read_str_alloc(pch_buf_t *b, char **out)
{
    int32_t slen = 0;
    if (!buf_read_i32(b, &slen))
        return 0;
    if (slen < 0) {
        *out = NULL;
        return 1;
    }
    if ((size_t)slen > 1024 * 1024 || b->pos + (size_t)slen > b->len)
        return 0;
    char *s = (char *)malloc((size_t)slen + 1);
    if (s == NULL)
        return 0;
    if (slen > 0)
        memcpy(s, b->data + b->pos, (size_t)slen);
    s[slen] = '\0';
    b->pos += (size_t)slen;
    *out = s;
    return 1;
}

/* -------------------------------------------------------------------------
 * Global PCH State
 * ------------------------------------------------------------------------- */

#define PCH_MAGIC   0x32484350U /* 'P','C','H','2' */
#define PCH_FMT_VER 8U

typedef struct s_pch_header {
    uint32_t magic;
    uint16_t format_version;
    uint16_t cell_size;
    uint64_t flags_hash;
    uint64_t payload_checksum;
} pch_header_t;

typedef struct s_pch_dep {
    char     *path;
    uint64_t  file_size;
    int64_t   mtime_sec;
    uint64_t  content_hash;
} pch_dep_t;

static int           g_pch_loaded = 0;
static int           g_pch_has_cp = 0;
static int           g_pch_cp_line = 0;
static uint8_t       g_pch_fpos[32];
static size_t        g_pch_fpos_size = 0;
static uint64_t      g_pch_main_prefix_hash = 0;

static pch_buf_t     g_pch_pass1_buf = { NULL, 0, 0, 0 };
static pass_stream_t g_pch_pass2_stream;

static pch_dep_t    *g_pch_deps = NULL;
static int           g_pch_dep_count = 0;

static size_t        g_pch_subst_offset = 0;
static size_t        g_pch_oop_offset = 0;
static short         g_pch_saved_fnumber = 0;
static int           g_pch_pre_dep_count = 0;
static uint8_t       g_pch_warn_disable[32];
static int           g_pch_has_warn = 0;

typedef struct s_pch_func_save {
    symbol *sym;
    short   orig_usage;
} pch_func_save_t;

static pch_func_save_t *g_pch_funcs = NULL;
static int              g_pch_func_count = 0;

extern int cache_get_dep_count(void);

void pch_init(void)
{
    pch_shutdown();
    cache_stream_init(&g_pch_pass2_stream);
}

void pch_shutdown(void)
{
    int i;
    g_pch_loaded = 0;
    g_pch_has_cp = 0;
    g_pch_cp_line = 0;
    g_pch_fpos_size = 0;
    g_pch_main_prefix_hash = 0;
    g_pch_subst_offset = 0;
    g_pch_oop_offset = 0;
    free(g_pch_pass1_buf.data);
    memset(&g_pch_pass1_buf, 0, sizeof(g_pch_pass1_buf));
    cache_stream_free(&g_pch_pass2_stream);
    for (i = 0; i < g_pch_dep_count; i++)
        free(g_pch_deps[i].path);
    free(g_pch_deps);
    g_pch_deps = NULL;
    g_pch_dep_count = 0;
    free(g_pch_funcs);
    g_pch_funcs = NULL;
    g_pch_func_count = 0;
}

int pch_is_loaded(void)      { return g_pch_loaded; }
int pch_has_checkpoint(void) { return g_pch_has_cp; }
pass_stream_t *pch_get_pass2_stream(void) { return &g_pch_pass2_stream; }

static uint64_t hash_main_prefix_lines(const char *path, int max_lines)
{
    FILE *fp = fopen(path, "rt");
    char linebuf[4096];
    uint64_t h = 0x50434832ULL;
    int ln = 0;
    if (fp == NULL)
        return 0;
    while (ln < max_lines && fgets(linebuf, sizeof(linebuf), fp) != NULL) {
        h = cache_hash_bytes(linebuf, strlen(linebuf), h);
        ln++;
    }
    fclose(fp);
    return h;
}

void pch_mark_checkpoint(const char *main_src, int line, const void *fpos_ptr, size_t fpos_size)
{
    if (g_pch_has_cp)
        return;
    g_pch_has_cp = 1;
    g_pch_cp_line = line;
    g_pch_pre_dep_count = cache_get_dep_count();
    if (fpos_ptr != NULL && fpos_size <= sizeof(g_pch_fpos)) {
        memcpy(g_pch_fpos, fpos_ptr, fpos_size);
        g_pch_fpos_size = fpos_size;
    }
    g_pch_main_prefix_hash = hash_main_prefix_lines(main_src, line);
}

/* -------------------------------------------------------------------------
 * Helper: Serialize / Deserialize constvalue_root & stringpair
 * ------------------------------------------------------------------------- */

static int write_constlist(pch_buf_t *b, const constvalue_root *root)
{
    const constvalue *c;
    uint32_t count = 0;
    if (root == NULL)
        return buf_write_u8(b, 0);
    buf_write_u8(b, 1);
    for (c = root->first; c != NULL; c = c->next)
        count++;
    buf_write_u32(b, count);
    for (c = root->first; c != NULL; c = c->next) {
        buf_write_str(b, c->name);
        buf_write_cell(b, c->value);
        buf_write_i32(b, (int32_t)c->index);
    }
    return 1;
}

static int read_constlist(pch_buf_t *b, constvalue_root *root, int *out_present)
{
    uint8_t present = 0;
    uint32_t count = 0, i;
    if (!buf_read_u8(b, &present))
        return 0;
    if (out_present)
        *out_present = present;
    if (!present)
        return 1;
    if (!buf_read_u32(b, &count) || count > 100000)
        return 0;
    for (i = 0; i < count; i++) {
        char *nm = NULL;
        cell val = 0;
        int32_t idx = 0;
        if (!buf_read_str_alloc(b, &nm) || !buf_read_cell(b, &val) || !buf_read_i32(b, &idx)) {
            free(nm);
            return 0;
        }
        append_constval(root, nm ? nm : "", val, (short)idx);
        free(nm);
    }
    return 1;
}

static int find_const_index(const constvalue_root *root, const constvalue *target)
{
    const constvalue *c;
    int idx = 0;
    if (root == NULL || target == NULL)
        return -1;
    for (c = root->first; c != NULL; c = c->next, idx++) {
        if (c == target)
            return idx;
    }
    return -1;
}

static constvalue *get_const_by_index(const constvalue_root *root, int idx)
{
    constvalue *c;
    int i = 0;
    if (root == NULL || idx < 0)
        return NULL;
    for (c = root->first; c != NULL; c = c->next, i++) {
        if (i == idx)
            return c;
    }
    return NULL;
}

/* -------------------------------------------------------------------------
 * Pass 1 State Capture & Restore
 * ------------------------------------------------------------------------- */

static int find_sym_index(symbol **arr, int count, const symbol *target)
{
    int i;
    if (target == NULL)
        return -1;
    for (i = 0; i < count; i++) {
        if (arr[i] == target)
            return i;
    }
    return -1;
}

void pch_capture_pass1_state(void)
{
    pch_buf_t *b = &g_pch_pass1_buf;
    symbol *sym;
    symbol **sym_arr = NULL;
    int sym_count = 0, sym_cap = 0;
    int i;

    free(b->data);
    memset(b, 0, sizeof(*b));

    /* 1. Build flat index of glbtab symbols */
    for (sym = glbtab.next; sym != NULL; sym = sym->next) {
        if (sym_count >= sym_cap) {
            sym_cap = (sym_cap == 0) ? 1024 : sym_cap * 2;
            sym_arr = (symbol **)realloc(sym_arr, (size_t)sym_cap * sizeof(symbol *));
            if (sym_arr == NULL)
                return;
        }
        sym_arr[sym_count++] = sym;
    }

    /* 2. Serialize tables */
    write_constlist(b, &tagname_tab);
    write_constlist(b, &libname_tab);
    write_constlist(b, &sc_automaton_tab);
    write_constlist(b, &sc_state_tab);
    buf_write_i32(b, find_const_index(&libname_tab, curlibrary));

    /* 3. Serialize substpair & alias_tab */
    {
        stringpair *sp;
        uint32_t cnt = 0;
        for (sp = sclist_get_subst_head(); sp != NULL; sp = sp->next) cnt++;
        buf_write_u32(b, cnt);
        for (sp = sclist_get_subst_head(); sp != NULL; sp = sp->next) {
            buf_write_str(b, sp->first);
            buf_write_str(b, sp->second);
            buf_write_i32(b, (int32_t)sp->matchlength);
        }

        cnt = 0;
        for (sp = sclist_get_alias_head(); sp != NULL; sp = sp->next) cnt++;
        buf_write_u32(b, cnt);
        for (sp = sclist_get_alias_head(); sp != NULL; sp = sp->next) {
            buf_write_str(b, sp->first);
            buf_write_str(b, sp->second);
        }
    }

    /* 4. Serialize dbgstrings */
    {
        stringlist *sl = sclist_get_dbgstrings();
        int cnt = (sl != NULL) ? sl->length : 0;
        buf_write_i32(b, cnt);
        for (i = 0; i < cnt; i++)
            buf_write_str(b, sl->strings[i]);
    }

    /* 5. Serialize litq */
    buf_write_i32(b, (int32_t)litidx);
    if (litidx > 0)
        buf_write(b, litq, (size_t)litidx * sizeof(cell));

    /* 6. Serialize glbtab symbols */
    buf_write_i32(b, (int32_t)sym_count);
    for (i = 0; i < sym_count; i++) {
        sym = sym_arr[i];
        buf_write_str(b, sym->name);
        buf_write_cell(b, sym->addr);
        buf_write_cell(b, sym->codeaddr);
        buf_write_u8(b, (uint8_t)sym->vclass);
        buf_write_u8(b, (uint8_t)sym->ident);
        buf_write_i16(b, (int16_t)sym->usage);
        buf_write_u8(b, (uint8_t)sym->flags);
        buf_write_i32(b, (int32_t)sym->compound);
        buf_write_i32(b, (int32_t)sym->tag);
        buf_write_i32(b, (int32_t)sym->fnumber);
        buf_write_i32(b, (int32_t)sym->lnumber);
        buf_write_i16(b, (int16_t)sym->is_inline_func);
        buf_write_u8(b, (uint8_t)sym->strict_type);
        buf_write_i32(b, (int32_t)sym->class_id);
        buf_write_i32(b, (int32_t)sym->exact_class_id);
        buf_write_u8(b, (uint8_t)sym->own_mode);
        buf_write_u8(b, (uint8_t)sym->own_mut);
        buf_write_u8(b, (uint8_t)sym->own_const);
        buf_write_u8(b, (uint8_t)sym->own_ret);
        buf_write_i32(b, (int32_t)sym->own_decl_line);
        buf_write_i32(b, (int32_t)sym->own_decl_file);
        buf_write_u8(b, (uint8_t)sym->has_constval);
        buf_write_cell(b, sym->constval_init);
        buf_write_str(b, sym->documentation);

        buf_write_i32(b, find_sym_index(sym_arr, sym_count, sym->parent));
        buf_write_i32(b, find_sym_index(sym_arr, sym_count, sym->child));
        buf_write_i32(b, find_sym_index(sym_arr, sym_count, sym->mangled_sym));

        /* union x */
        if (sym->ident == iFUNCTN && (sym->usage & uNATIVE) != 0) {
            buf_write_u8(b, 1);
            buf_write_i32(b, find_const_index(&libname_tab, sym->x.lib));
        } else {
            buf_write_u8(b, 0);
            buf_write_i64(b, (int64_t)sym->x.stacksize);
            buf_write_i32(b, (int32_t)sym->x.tags.index);
            buf_write_i32(b, (int32_t)sym->x.tags.field);
        }

        /* union dim */
        if (sym->ident == iFUNCTN) {
            int arg_cnt = 0;
            if (sym->dim.arglist != NULL) {
                while (sym->dim.arglist[arg_cnt].ident != 0)
                    arg_cnt++;
            }
            buf_write_u8(b, (sym->dim.arglist != NULL) ? 1 : 0);
            buf_write_i32(b, arg_cnt);
            for (int a = 0; a < arg_cnt; a++) {
                arginfo *arg = &sym->dim.arglist[a];
                buf_write_str(b, arg->name);
                buf_write_u8(b, (uint8_t)arg->ident);
                buf_write_u8(b, (uint8_t)arg->usage);
                buf_write_i32(b, arg->numtags);
                if (arg->numtags > 0 && arg->tags != NULL)
                    buf_write(b, arg->tags, (size_t)arg->numtags * sizeof(int));
                buf_write_i32(b, arg->numdim);
                buf_write(b, arg->dim, sizeof(arg->dim));
                buf_write(b, arg->idxtag, sizeof(arg->idxtag));
                buf_write_u8(b, arg->hasdefault);
                buf_write_i32(b, arg->defvalue_tag);
                buf_write_u8(b, (uint8_t)arg->is_slice);
                buf_write_u8(b, (uint8_t)arg->is_string);
                buf_write_u8(b, (uint8_t)arg->strict_type);
                buf_write_i32(b, (int32_t)arg->class_id);
                buf_write_i32(b, (int32_t)arg->exact_class_id);
                buf_write_u8(b, (uint8_t)arg->own_mode);
                buf_write_u8(b, (uint8_t)arg->own_mut);
                buf_write_u8(b, (uint8_t)arg->own_const);
                if (arg->hasdefault) {
                    if (arg->ident == iARRAY || arg->ident == iREFARRAY) {
                        buf_write_i32(b, arg->defvalue.array.size);
                        buf_write_i32(b, arg->defvalue.array.arraysize);
                        buf_write_cell(b, arg->defvalue.array.addr);
                        if (arg->defvalue.array.size > 0 && arg->defvalue.array.data != NULL) {
                            buf_write_u8(b, 1);
                            buf_write(b, arg->defvalue.array.data, (size_t)arg->defvalue.array.size * sizeof(cell));
                        } else {
                            buf_write_u8(b, 0);
                        }
                    } else if ((arg->hasdefault & 0xC0) != 0) {
                        buf_write_str(b, arg->defvalue.size.symname);
                        buf_write_i16(b, arg->defvalue.size.level);
                    } else {
                        buf_write_cell(b, arg->defvalue.val);
                    }
                }
            }
        } else if (sym->ident == iCONSTEXPR && (sym->usage & uENUMROOT) != 0) {
            buf_write_u8(b, 2);
            write_constlist(b, sym->dim.enumlist);
        } else {
            buf_write_u8(b, 3);
            buf_write_cell(b, sym->dim.array.length);
            buf_write_i16(b, sym->dim.array.level);
        }

        /* states */
        write_constlist(b, sym->states);

        /* refer */
        buf_write_i32(b, (int32_t)sym->numrefers);
        for (int r = 0; r < sym->numrefers; r++)
            buf_write_i32(b, find_sym_index(sym_arr, sym_count, sym->refer[r]));
    }

    /* 7. Scalars */
    buf_write_cell(b, glb_declared);
    buf_write_i32(b, ntv_funcid);
    buf_write_i32(b, sc_labnum);
    buf_write_i16(b, fnumber);
    buf_write_u8(b, (uint8_t)sc_ctrlchar);
    buf_write_i32(b, sc_packstr);
    buf_write_i32(b, sc_needsemicolon);
    buf_write_i32(b, sc_dataalign);
    buf_write_cell(b, pc_stksize);
    buf_write_cell(b, pc_amxlimit);
    buf_write_cell(b, pc_amxram);
    buf_write_i32(b, sc_tabsize);
    buf_write_i32(b, sc_rationaltag);
    buf_write_i32(b, rational_digits);
    buf_write_i32(b, pc_optimize);
    buf_write_i32(b, pc_memflags);
    buf_write_i32(b, pc_compat);
    buf_write_i32(b, pc_vm_native);
    buf_write_i32(b, pc_opt_size);
    buf_write_i32(b, pc_namemax);
    buf_write_i32(b, pc_addlibtable);
    buf_write_i32(b, sc_need_slice_rt);
    buf_write_i32(b, sc_need_json_rt);
    buf_write_i32(b, sc_need_file_rt);
    buf_write_i32(b, sc_need_async_rt);
    buf_write_i32(b, sc_slice_rt_injected);
    buf_write_str(b, sc_namespace);
    buf_write_i32(b, sc_namespace_depth);
    buf_write(b, sc_namespace_lens, sizeof(sc_namespace_lens));
    buf_write_i32(b, sc_using_ns_count);
    buf_write(b, sc_using_ns, sizeof(sc_using_ns));
    {
        uint8_t wbuf[32];
        memset(wbuf, 0, sizeof(wbuf));
        sc_get_warnstack_disable(wbuf, sizeof(wbuf));
        buf_write(b, wbuf, sizeof(wbuf));
    }

    /* statelist_tab */
    {
        const void *node;
        uint32_t sl_cnt = 0;
        for (node = sc_statelist_get_head(); node != NULL; ) {
            const void *nxt = NULL;
            sc_statelist_get_node(node, &nxt, NULL, NULL, NULL, NULL);
            sl_cnt++;
            node = nxt;
        }
        buf_write_u32(b, sl_cnt);
        for (node = sc_statelist_get_head(); node != NULL; ) {
            const void *nxt = NULL;
            int fsa = 0, lid = 0, nst = 0;
            const int *sts = NULL;
            sc_statelist_get_node(node, &nxt, &fsa, &lid, &sts, &nst);
            buf_write_i32(b, fsa);
            buf_write_i32(b, lid);
            buf_write_i32(b, nst);
            if (nst > 0 && sts != NULL)
                buf_write(b, sts, (size_t)nst * sizeof(int));
            node = nxt;
        }
    }

    /* 8. OOP classes, interfaces & vtable slots */
    {
        int ncls = oop_pch_get_class_count();
        int nvslots = oop_pch_get_vslot_count();
        int ci, j;
        buf_write_i32(b, (int32_t)ncls);
        for (ci = 0; ci < ncls; ci++) {
            const class_info_t *cls = oop_pch_get_class(ci);
            buf_write_i32(b, (int32_t)cls->id);
            buf_write_str(b, cls->name);
            buf_write_i32(b, (int32_t)cls->parent_id);
            buf_write_i32(b, (int32_t)cls->is_interface);
            buf_write_i32(b, (int32_t)cls->num_ifaces);
            for (j = 0; j < cls->num_ifaces && j < sMAX_CLASS_IFACES; j++)
                buf_write_i32(b, (int32_t)cls->iface_ids[j]);
            buf_write_i32(b, (int32_t)cls->num_fields);
            for (j = 0; j < cls->num_fields && j < sMAX_CLASS_FIELDS; j++) {
                const class_field_t *f = &cls->fields[j];
                buf_write_str(b, f->name);
                buf_write_i32(b, (int32_t)f->offset);
                buf_write_i32(b, (int32_t)f->tag);
                buf_write_u8(b, (uint8_t)f->strict_type);
                buf_write_u8(b, (uint8_t)f->is_string);
                buf_write_u8(b, (uint8_t)f->is_private);
                buf_write_i32(b, (int32_t)f->owner_class_id);
                buf_write_i32(b, (int32_t)f->field_class_id);
                buf_write_i32(b, (int32_t)f->has_default);
                buf_write_cell(b, f->def_val);
                buf_write_str(b, f->def_str);
            }
            buf_write_i32(b, (int32_t)cls->num_methods);
            for (j = 0; j < cls->num_methods && j < sMAX_CLASS_METHODS; j++) {
                const class_method_t *m = &cls->methods[j];
                buf_write_str(b, m->name);
                buf_write_str(b, m->mangled);
                buf_write_i32(b, (int32_t)m->owner_class_id);
                buf_write_u8(b, (uint8_t)m->is_private);
                buf_write_u8(b, (uint8_t)m->is_virtual);
                buf_write_u8(b, (uint8_t)m->is_override);
            }
            buf_write_i32(b, (int32_t)cls->has_constructor);
            buf_write_str(b, cls->ctor_mangled);
            buf_write_i32(b, (int32_t)cls->has_destructor);
            buf_write_i32(b, (int32_t)cls->dtor_is_virtual);
            buf_write_str(b, cls->dtor_mangled);
        }
        buf_write_i32(b, (int32_t)nvslots);
        for (ci = 0; ci < nvslots; ci++)
            buf_write_str(b, oop_pch_get_vslot(ci));
    }

    free(sym_arr);
}

static int read_oop_tables(pch_buf_t *b)
{
    int32_t ncls = 0, nvslots = 0, ci, j;
    oop_pch_reset();
    if (!buf_read_i32(b, &ncls) || ncls < 0 || ncls > sMAX_CLASSES)
        return 0;
    for (ci = 0; ci < ncls; ci++) {
        class_info_t cls;
        char *s = NULL;
        int32_t v = 0;
        memset(&cls, 0, sizeof(cls));
        if (!buf_read_i32(b, &v)) return 0;
        cls.id = v;
        if (!buf_read_str_alloc(b, &s)) return 0;
        if (s) { strncpy(cls.name, s, sNAMEMAX); cls.name[sNAMEMAX] = '\0'; free(s); s = NULL; }
        if (!buf_read_i32(b, &cls.parent_id) ||
            !buf_read_i32(b, &cls.is_interface) ||
            !buf_read_i32(b, &cls.num_ifaces) ||
            cls.num_ifaces < 0 || cls.num_ifaces > sMAX_CLASS_IFACES)
            return 0;
        for (j = 0; j < cls.num_ifaces; j++) {
            if (!buf_read_i32(b, &cls.iface_ids[j])) return 0;
        }
        if (!buf_read_i32(b, &cls.num_fields) || cls.num_fields < 0 || cls.num_fields > sMAX_CLASS_FIELDS)
            return 0;
        for (j = 0; j < cls.num_fields; j++) {
            class_field_t *f = &cls.fields[j];
            uint8_t fst = 0, fis = 0, fip = 0;
            if (!buf_read_str_alloc(b, &s)) return 0;
            if (s) { strncpy(f->name, s, sNAMEMAX); f->name[sNAMEMAX] = '\0'; free(s); s = NULL; }
            if (!buf_read_i32(b, &f->offset) ||
                !buf_read_i32(b, &f->tag) ||
                !buf_read_u8(b, &fst) ||
                !buf_read_u8(b, &fis) ||
                !buf_read_u8(b, &fip) ||
                !buf_read_i32(b, &f->owner_class_id) ||
                !buf_read_i32(b, &f->field_class_id) ||
                !buf_read_i32(b, &f->has_default) ||
                !buf_read_cell(b, &f->def_val) ||
                !buf_read_str_alloc(b, &f->def_str)) {
                for (int k = 0; k <= j; k++) free(cls.fields[k].def_str);
                return 0;
            }
            f->strict_type = (char)fst;
            f->is_string = (char)fis;
            f->is_private = (char)fip;
        }
        if (!buf_read_i32(b, &cls.num_methods) || cls.num_methods < 0 || cls.num_methods > sMAX_CLASS_METHODS) {
            for (int k = 0; k < cls.num_fields; k++) free(cls.fields[k].def_str);
            return 0;
        }
        for (j = 0; j < cls.num_methods; j++) {
            class_method_t *m = &cls.methods[j];
            uint8_t mp = 0, mv = 0, mo = 0;
            if (!buf_read_str_alloc(b, &s)) {
                for (int k = 0; k < cls.num_fields; k++) free(cls.fields[k].def_str);
                return 0;
            }
            if (s) { strncpy(m->name, s, sNAMEMAX); m->name[sNAMEMAX] = '\0'; free(s); s = NULL; }
            if (!buf_read_str_alloc(b, &s)) {
                for (int k = 0; k < cls.num_fields; k++) free(cls.fields[k].def_str);
                return 0;
            }
            if (s) { strncpy(m->mangled, s, sNAMEMAX); m->mangled[sNAMEMAX] = '\0'; free(s); s = NULL; }
            if (!buf_read_i32(b, &m->owner_class_id) ||
                !buf_read_u8(b, &mp) ||
                !buf_read_u8(b, &mv) ||
                !buf_read_u8(b, &mo)) {
                for (int k = 0; k < cls.num_fields; k++) free(cls.fields[k].def_str);
                return 0;
            }
            m->is_private = (char)mp;
            m->is_virtual = (char)mv;
            m->is_override = (char)mo;
        }
        if (!buf_read_i32(b, &cls.has_constructor) ||
            !buf_read_str_alloc(b, &s)) {
            for (int k = 0; k < cls.num_fields; k++) free(cls.fields[k].def_str);
            return 0;
        }
        if (s) { strncpy(cls.ctor_mangled, s, sNAMEMAX); cls.ctor_mangled[sNAMEMAX] = '\0'; free(s); s = NULL; }
        if (!buf_read_i32(b, &cls.has_destructor) ||
            !buf_read_i32(b, &cls.dtor_is_virtual) ||
            !buf_read_str_alloc(b, &s)) {
            for (int k = 0; k < cls.num_fields; k++) free(cls.fields[k].def_str);
            return 0;
        }
        if (s) { strncpy(cls.dtor_mangled, s, sNAMEMAX); cls.dtor_mangled[sNAMEMAX] = '\0'; free(s); s = NULL; }
        oop_pch_append_class(&cls);
        for (int k = 0; k < cls.num_fields; k++)
            free(cls.fields[k].def_str);
    }
    if (!buf_read_i32(b, &nvslots) || nvslots < 0 || nvslots > 64)
        return 0;
    for (ci = 0; ci < nvslots; ci++) {
        char *vs = NULL;
        if (!buf_read_str_alloc(b, &vs))
            return 0;
        if (vs != NULL) {
            oop_pch_append_vslot(vs);
            free(vs);
        }
    }
    return 1;
}

int pch_restore_pass1_state(void *inpf_org_handle, char *inpfname_buf, int *out_fline)
{
    pch_buf_t *b = &g_pch_pass1_buf;
    int present = 0;
    int32_t curlib_idx = -1;
    uint32_t cnt = 0, i;
    int32_t dbg_cnt = 0, lit_cnt = 0, sym_count = 0;
    symbol **sym_arr = NULL;
    int32_t *parent_idx = NULL, *child_idx = NULL, *mangled_idx = NULL;
    int32_t **refer_idx = NULL;
    int32_t *refer_cnt = NULL;

    if (!g_pch_loaded || b->data == NULL || b->len == 0)
        return 0;

    b->pos = 0;

    if (!read_constlist(b, &tagname_tab, &present)) return 0;
    if (!read_constlist(b, &libname_tab, &present)) return 0;
    if (!read_constlist(b, &sc_automaton_tab, &present)) return 0;
    if (!read_constlist(b, &sc_state_tab, &present)) return 0;
    if (!buf_read_i32(b, &curlib_idx)) return 0;
    curlibrary = get_const_by_index(&libname_tab, curlib_idx);

    /* substpair */
    g_pch_subst_offset = b->pos;
    if (!buf_read_u32(b, &cnt) || cnt > 200000) return 0;
    for (i = 0; i < cnt; i++) {
        char *f = NULL, *s = NULL;
        int32_t ml = 0;
        if (!buf_read_str_alloc(b, &f) || !buf_read_str_alloc(b, &s) || !buf_read_i32(b, &ml)) {
            free(f); free(s); return 0;
        }
        insert_subst(f ? f : "", s ? s : "", (int)ml);
        free(f); free(s);
    }

    /* alias_tab */
    if (!buf_read_u32(b, &cnt) || cnt > 200000) return 0;
    for (i = 0; i < cnt; i++) {
        char *f = NULL, *s = NULL;
        if (!buf_read_str_alloc(b, &f) || !buf_read_str_alloc(b, &s)) {
            free(f); free(s); return 0;
        }
        insert_alias(f ? f : "", s ? s : "");
        free(f); free(s);
    }

    /* dbgstrings */
    if (!buf_read_i32(b, &dbg_cnt) || dbg_cnt < 0 || dbg_cnt > 200000) return 0;
    for (int d = 0; d < dbg_cnt; d++) {
        char *ds = NULL;
        if (!buf_read_str_alloc(b, &ds)) { free(ds); return 0; }
        sclist_insert_dbgstring_raw(ds ? ds : "");
        free(ds);
    }

    /* litq */
    if (!buf_read_i32(b, &lit_cnt) || lit_cnt < 0) return 0;
    while (lit_cnt > litmax) {
        litmax *= 2;
        litq = (cell *)realloc(litq, (size_t)litmax * sizeof(cell));
        if (litq == NULL) return 0;
    }
    litidx = lit_cnt;
    if (lit_cnt > 0 && !buf_read(b, litq, (size_t)lit_cnt * sizeof(cell)))
        return 0;

    /* glbtab symbols */
    if (!buf_read_i32(b, &sym_count) || sym_count < 0 || sym_count > 500000)
        return 0;

    if (sym_count > 0) {
        sym_arr     = (symbol **)calloc((size_t)sym_count, sizeof(symbol *));
        parent_idx  = (int32_t *)malloc((size_t)sym_count * sizeof(int32_t));
        child_idx   = (int32_t *)malloc((size_t)sym_count * sizeof(int32_t));
        mangled_idx = (int32_t *)malloc((size_t)sym_count * sizeof(int32_t));
        refer_idx   = (int32_t **)calloc((size_t)sym_count, sizeof(int32_t *));
        refer_cnt   = (int32_t *)calloc((size_t)sym_count, sizeof(int32_t));
        if (!sym_arr || !parent_idx || !child_idx || !mangled_idx || !refer_idx || !refer_cnt)
            return 0;
    }

    symbol *tail = &glbtab;
    while (tail->next != NULL)
        tail = tail->next;

    for (int s = 0; s < sym_count; s++) {
        symbol *sym = (symbol *)calloc(1, sizeof(symbol));
        char *nm = NULL, *doc = NULL;
        uint8_t vc = 0, id = 0, fl = 0, st = 0, xkind = 0, dkind = 0;
        uint8_t om = 0, omu = 0, omc = 0, omr = 0, hcv = 0;
        int16_t usg = 0, inl = 0;
        int32_t cmp = 0, tg = 0, fn = 0, ln = 0;
        int32_t cid = 0, ecid = 0, odln = 0, odfi = 0;
        cell cvi = 0;

        if (!sym) return 0;
        sym_arr[s] = sym;

        if (!buf_read_str_alloc(b, &nm)) return 0;
        if (nm) { strncpy(sym->name, nm, sNAMEMAX); sym->name[sNAMEMAX] = '\0'; free(nm); }

        if (!buf_read_cell(b, &sym->addr) ||
            !buf_read_cell(b, &sym->codeaddr) ||
            !buf_read_u8(b, &vc) ||
            !buf_read_u8(b, &id) ||
            !buf_read_i16(b, &usg) ||
            !buf_read_u8(b, &fl) ||
            !buf_read_i32(b, &cmp) ||
            !buf_read_i32(b, &tg) ||
            !buf_read_i32(b, &fn) ||
            !buf_read_i32(b, &ln) ||
            !buf_read_i16(b, &inl) ||
            !buf_read_u8(b, &st) ||
            !buf_read_i32(b, &cid) ||
            !buf_read_i32(b, &ecid) ||
            !buf_read_u8(b, &om) ||
            !buf_read_u8(b, &omu) ||
            !buf_read_u8(b, &omc) ||
            !buf_read_u8(b, &omr) ||
            !buf_read_i32(b, &odln) ||
            !buf_read_i32(b, &odfi) ||
            !buf_read_u8(b, &hcv) ||
            !buf_read_cell(b, &cvi) ||
            !buf_read_str_alloc(b, &doc))
            return 0;

        sym->vclass = (char)vc;
        sym->ident  = (char)id;
        sym->usage  = (short)usg;
        sym->flags  = (char)fl;
        sym->compound = cmp;
        sym->tag      = tg;
        sym->fnumber  = fn;
        sym->lnumber  = ln;
        sym->is_inline_func = inl;
        sym->strict_type    = (char)st;
        sym->class_id       = cid;
        sym->exact_class_id = ecid;
        sym->own_mode       = (char)om;
        sym->own_mut        = (char)omu;
        sym->own_const      = (char)omc;
        sym->own_ret        = (char)omr;
        sym->own_decl_line  = odln;
        sym->own_decl_file  = odfi;
        sym->has_constval   = (char)hcv;
        sym->constval_init  = cvi;
        sym->documentation  = doc;

        if (!buf_read_i32(b, &parent_idx[s]) ||
            !buf_read_i32(b, &child_idx[s]) ||
            !buf_read_i32(b, &mangled_idx[s]))
            return 0;

        if (!buf_read_u8(b, &xkind)) return 0;
        if (xkind == 1) {
            int32_t lidx = -1;
            if (!buf_read_i32(b, &lidx)) return 0;
            sym->x.lib = get_const_by_index(&libname_tab, lidx);
        } else {
            int64_t stk = 0;
            int32_t ti = 0, tf = 0;
            if (!buf_read_i64(b, &stk) || !buf_read_i32(b, &ti) || !buf_read_i32(b, &tf))
                return 0;
            if (sym->ident == iFUNCTN) {
                sym->x.stacksize = (long)stk;
            } else {
                sym->x.tags.index = ti;
                sym->x.tags.field = tf;
            }
        }

        if (!buf_read_u8(b, &dkind)) return 0;
        if (dkind == 0 || dkind == 1) {
            int32_t acnt = 0;
            if (!buf_read_i32(b, &acnt) || acnt < 0 || acnt > 256) return 0;
            if (dkind == 1) {
                sym->dim.arglist = (arginfo *)calloc((size_t)acnt + 1, sizeof(arginfo));
                if (!sym->dim.arglist) return 0;
                for (int a = 0; a < acnt; a++) {
                    arginfo *arg = &sym->dim.arglist[a];
                    char *anm = NULL;
                    uint8_t aid = 0, aus = 0, hasd = 0, issl = 0, isst = 0, ast = 0;
                    uint8_t aom = 0, aomu = 0, aomc = 0;
                    int32_t nt = 0, nd = 0, dvt = 0, acid = 0, aecid = 0;
                    if (!buf_read_str_alloc(b, &anm)) return 0;
                    if (anm) { strncpy(arg->name, anm, sNAMEMAX); arg->name[sNAMEMAX] = '\0'; free(anm); }
                    if (!buf_read_u8(b, &aid) || !buf_read_u8(b, &aus) || !buf_read_i32(b, &nt))
                        return 0;
                    arg->ident = (char)aid;
                    arg->usage = (char)aus;
                    arg->numtags = nt;
                    if (nt > 0) {
                        arg->tags = (int *)malloc((size_t)nt * sizeof(int));
                        if (!arg->tags || !buf_read(b, arg->tags, (size_t)nt * sizeof(int))) return 0;
                    }
                    if (!buf_read_i32(b, &nd) ||
                        !buf_read(b, arg->dim, sizeof(arg->dim)) ||
                        !buf_read(b, arg->idxtag, sizeof(arg->idxtag)) ||
                        !buf_read_u8(b, &hasd) ||
                        !buf_read_i32(b, &dvt) ||
                        !buf_read_u8(b, &issl) ||
                        !buf_read_u8(b, &isst) ||
                        !buf_read_u8(b, &ast) ||
                        !buf_read_i32(b, &acid) ||
                        !buf_read_i32(b, &aecid) ||
                        !buf_read_u8(b, &aom) ||
                        !buf_read_u8(b, &aomu) ||
                        !buf_read_u8(b, &aomc))
                        return 0;
                    arg->numdim = nd;
                    arg->hasdefault = hasd;
                    arg->defvalue_tag = dvt;
                    arg->is_slice = (char)issl;
                    arg->is_string = (char)isst;
                    arg->strict_type = (char)ast;
                    arg->class_id = acid;
                    arg->exact_class_id = aecid;
                    arg->own_mode = (char)aom;
                    arg->own_mut = (char)aomu;
                    arg->own_const = (char)aomc;
                    if (hasd) {
                        if (arg->ident == iARRAY || arg->ident == iREFARRAY) {
                            uint8_t has_data = 0;
                            if (!buf_read_i32(b, &arg->defvalue.array.size) ||
                                !buf_read_i32(b, &arg->defvalue.array.arraysize) ||
                                !buf_read_cell(b, &arg->defvalue.array.addr) ||
                                !buf_read_u8(b, &has_data))
                                return 0;
                            if (has_data && arg->defvalue.array.size > 0) {
                                arg->defvalue.array.data = (cell *)malloc((size_t)arg->defvalue.array.size * sizeof(cell));
                                if (!arg->defvalue.array.data ||
                                    !buf_read(b, arg->defvalue.array.data, (size_t)arg->defvalue.array.size * sizeof(cell)))
                                    return 0;
                            }
                        } else if ((hasd & 0xC0) != 0) {
                            if (!buf_read_str_alloc(b, &arg->defvalue.size.symname) ||
                                !buf_read_i16(b, &arg->defvalue.size.level))
                                return 0;
                        } else {
                            if (!buf_read_cell(b, &arg->defvalue.val))
                                return 0;
                        }
                    }
                }
            }
        } else if (dkind == 2) {
            constvalue_root *eroot = (constvalue_root *)calloc(1, sizeof(constvalue_root));
            int epres = 0;
            if (!eroot || !read_constlist(b, eroot, &epres)) return 0;
            if (epres) sym->dim.enumlist = eroot;
            else free(eroot);
        } else {
            int16_t lvl = 0;
            if (!buf_read_cell(b, &sym->dim.array.length) || !buf_read_i16(b, &lvl))
                return 0;
            sym->dim.array.level = lvl;
        }

        /* states */
        {
            constvalue_root *sroot = (constvalue_root *)calloc(1, sizeof(constvalue_root));
            int spres = 0;
            if (!sroot || !read_constlist(b, sroot, &spres)) return 0;
            if (spres) sym->states = sroot;
            else free(sroot);
        }

        /* refer */
        {
            int32_t rcnt = 0;
            if (!buf_read_i32(b, &rcnt) || rcnt < 0 || rcnt > 100000) return 0;
            refer_cnt[s] = rcnt;
            sym->numrefers = rcnt;
            if (rcnt > 0) {
                refer_idx[s] = (int32_t *)malloc((size_t)rcnt * sizeof(int32_t));
                sym->refer = (symbol **)calloc((size_t)rcnt, sizeof(symbol *));
                if (!refer_idx[s] || !sym->refer) return 0;
                for (int r = 0; r < rcnt; r++) {
                    if (!buf_read_i32(b, &refer_idx[s][r])) return 0;
                }
            } else {
                sym->numrefers = 1;
                sym->refer = (symbol **)calloc(1, sizeof(symbol *));
                if (!sym->refer) return 0;
            }
        }

        tail->next = sym;
        tail = sym;
        sc_symbol_cache_add(sym);
    }

    /* Resolve symbol pointer indices & save pre-checkpoint iFUNCTN usage for reparse */
    free(g_pch_funcs);
    g_pch_funcs = (sym_count > 0) ? (pch_func_save_t *)malloc((size_t)sym_count * sizeof(pch_func_save_t)) : NULL;
    g_pch_func_count = 0;
    for (int s = 0; s < sym_count; s++) {
        symbol *sym = sym_arr[s];
        if (sym->ident == iFUNCTN && (sym->usage & uNATIVE) == 0 && g_pch_funcs != NULL) {
            g_pch_funcs[g_pch_func_count].sym = sym;
            g_pch_funcs[g_pch_func_count].orig_usage = sym->usage;
            g_pch_func_count++;
        }
        if (parent_idx[s] >= 0 && parent_idx[s] < sym_count)
            sym->parent = sym_arr[parent_idx[s]];
        if (child_idx[s] >= 0 && child_idx[s] < sym_count)
            sym->child = sym_arr[child_idx[s]];
        if (mangled_idx[s] >= 0 && mangled_idx[s] < sym_count)
            sym->mangled_sym = sym_arr[mangled_idx[s]];
        for (int r = 0; r < refer_cnt[s]; r++) {
            int ri = refer_idx[s][r];
            if (ri >= 0 && ri < sym_count)
                sym->refer[r] = sym_arr[ri];
        }
        free(refer_idx[s]);
    }
    free(sym_arr);
    free(parent_idx);
    free(child_idx);
    free(mangled_idx);
    free(refer_idx);
    free(refer_cnt);

    /* Scalars */
    {
        int16_t fn_val = 0;
        uint8_t cc = 0;
        char *ns_str = NULL;
        if (!buf_read_cell(b, &glb_declared) ||
            !buf_read_i32(b, &ntv_funcid) ||
            !buf_read_i32(b, &sc_labnum) ||
            !buf_read_i16(b, &fn_val) ||
            !buf_read_u8(b, &cc) ||
            !buf_read_i32(b, &sc_packstr) ||
            !buf_read_i32(b, &sc_needsemicolon) ||
            !buf_read_i32(b, &sc_dataalign) ||
            !buf_read_cell(b, &pc_stksize) ||
            !buf_read_cell(b, &pc_amxlimit) ||
            !buf_read_cell(b, &pc_amxram) ||
            !buf_read_i32(b, &sc_tabsize) ||
            !buf_read_i32(b, &sc_rationaltag) ||
            !buf_read_i32(b, &rational_digits) ||
            !buf_read_i32(b, &pc_optimize) ||
            !buf_read_i32(b, &pc_memflags) ||
            !buf_read_i32(b, &pc_compat) ||
            !buf_read_i32(b, &pc_vm_native) ||
            !buf_read_i32(b, &pc_opt_size) ||
            !buf_read_i32(b, &pc_namemax) ||
            !buf_read_i32(b, &pc_addlibtable) ||
            !buf_read_i32(b, &sc_need_slice_rt) ||
            !buf_read_i32(b, &sc_need_json_rt) ||
            !buf_read_i32(b, &sc_need_file_rt) ||
            !buf_read_i32(b, &sc_need_async_rt) ||
            !buf_read_i32(b, &sc_slice_rt_injected) ||
            !buf_read_str_alloc(b, &ns_str) ||
            !buf_read_i32(b, &sc_namespace_depth) ||
            !buf_read(b, sc_namespace_lens, sizeof(sc_namespace_lens)) ||
            !buf_read_i32(b, &sc_using_ns_count) ||
            !buf_read(b, sc_using_ns, sizeof(sc_using_ns))) {
            free(ns_str);
            return 0;
        }
        fnumber = fn_val;
        g_pch_saved_fnumber = fn_val;
        sc_ctrlchar = (char)cc;
        if (ns_str) {
            strncpy(sc_namespace, ns_str, sNAMEMAX);
            sc_namespace[sNAMEMAX] = '\0';
            free(ns_str);
        }
        if (buf_read(b, g_pch_warn_disable, sizeof(g_pch_warn_disable))) {
            g_pch_has_warn = 1;
            sc_set_warnstack_disable(g_pch_warn_disable, sizeof(g_pch_warn_disable));
        }
        {
            uint32_t sl_cnt = 0, si;
            if (buf_read_u32(b, &sl_cnt) && sl_cnt <= 200000) {
                for (si = 0; si < sl_cnt; si++) {
                    int32_t fsa = 0, lid = 0, nst = 0;
                    int *sts = NULL;
                    if (!buf_read_i32(b, &fsa) || !buf_read_i32(b, &lid) || !buf_read_i32(b, &nst) || nst < 0 || nst > 65536)
                        return 0;
                    if (nst > 0) {
                        sts = (int *)malloc((size_t)nst * sizeof(int));
                        if (!sts || !buf_read(b, sts, (size_t)nst * sizeof(int))) {
                            free(sts);
                            return 0;
                        }
                    }
                    sc_statelist_append_raw(fsa, lid, sts, nst);
                    free(sts);
                }
            }
        }
        g_pch_oop_offset = b->pos;
        if (!read_oop_tables(b))
            return 0;
    }

    /* Seek inpf_org to right after checkpoint line (immune to Windows text-mode fgetpos quirks) */
    rewind((FILE *)inpf_org_handle);
    {
        char skipbuf[4096];
        int ln;
        for (ln = 0; ln < g_pch_cp_line; ln++) {
            if (fgets(skipbuf, sizeof(skipbuf), (FILE *)inpf_org_handle) == NULL)
                break;
        }
    }
    if (out_fline)
        *out_fline = g_pch_cp_line;
    (void)inpfname_buf;
    return 1;
}

int pch_restore_for_reparse(void *inpf_org_handle, int *out_fline)
{
    int i;
    pch_buf_t *b = &g_pch_pass1_buf;
    int present = 0;
    int32_t curlib_idx = -1;
    uint32_t cnt = 0;
    int32_t dbg_cnt = 0, lit_cnt = 0, sym_count = 0;

    if (!g_pch_loaded || b->data == NULL || b->len == 0)
        return 0;

    /* 1. Restore orig_usage on all pre-checkpoint functions preserved by delete_symbols(..., FALSE) */
    for (i = 0; i < g_pch_func_count; i++) {
        if (g_pch_funcs[i].sym != NULL)
            g_pch_funcs[i].sym->usage = g_pch_funcs[i].orig_usage;
    }

    /* 2. Re-restore consttables, substpair, alias_tab, dbgstrings, litq, and iCONSTEXPR symbols */
    b->pos = 0;
    if (!read_constlist(b, &tagname_tab, &present)) return 0;
    if (!read_constlist(b, &libname_tab, &present)) return 0;
    if (!read_constlist(b, &sc_automaton_tab, &present)) return 0;
    if (!read_constlist(b, &sc_state_tab, &present)) return 0;
    if (!buf_read_i32(b, &curlib_idx)) return 0;
    curlibrary = get_const_by_index(&libname_tab, curlib_idx);

    pch_restore_pass2_subst();

    if (!buf_read_i32(b, &dbg_cnt) || dbg_cnt < 0 || dbg_cnt > 200000) return 0;
    for (int d = 0; d < dbg_cnt; d++) {
        char *ds = NULL;
        if (!buf_read_str_alloc(b, &ds)) { free(ds); return 0; }
        sclist_insert_dbgstring_raw(ds ? ds : "");
        free(ds);
    }
    if (!buf_read_i32(b, &lit_cnt) || lit_cnt < 0) return 0;
    while (lit_cnt > litmax) {
        litmax *= 2;
        litq = (cell *)realloc(litq, (size_t)litmax * sizeof(cell));
        if (!litq) return 0;
    }
    litidx = lit_cnt;
    if (lit_cnt > 0 && !buf_read(b, litq, (size_t)lit_cnt * sizeof(cell))) return 0;

    if (!buf_read_i32(b, &sym_count) || sym_count < 0 || sym_count > 500000) return 0;
    symbol *tail = &glbtab;
    while (tail->next != NULL)
        tail = tail->next;

    for (int s = 0; s < sym_count; s++) {
        char *nm = NULL, *doc = NULL;
        cell addr = 0, codeaddr = 0;
        uint8_t vc = 0, id = 0, fl = 0, st = 0, xkind = 0, dkind = 0;
        uint8_t om = 0, omu = 0, omc = 0, omr = 0, hcv = 0;
        int16_t usg = 0, inl = 0;
        int32_t cmp = 0, tg = 0, fn = 0, ln = 0;
        int32_t cid = 0, ecid = 0, odln = 0, odfi = 0;
        cell cvi = 0;
        int32_t pidx = -1, cidx = -1, midx = -1;

        if (!buf_read_str_alloc(b, &nm) ||
            !buf_read_cell(b, &addr) || !buf_read_cell(b, &codeaddr) ||
            !buf_read_u8(b, &vc) || !buf_read_u8(b, &id) ||
            !buf_read_i16(b, &usg) || !buf_read_u8(b, &fl) ||
            !buf_read_i32(b, &cmp) || !buf_read_i32(b, &tg) ||
            !buf_read_i32(b, &fn) || !buf_read_i32(b, &ln) ||
            !buf_read_i16(b, &inl) || !buf_read_u8(b, &st) ||
            !buf_read_i32(b, &cid) || !buf_read_i32(b, &ecid) ||
            !buf_read_u8(b, &om) || !buf_read_u8(b, &omu) ||
            !buf_read_u8(b, &omc) || !buf_read_u8(b, &omr) ||
            !buf_read_i32(b, &odln) || !buf_read_i32(b, &odfi) ||
            !buf_read_u8(b, &hcv) || !buf_read_cell(b, &cvi) ||
            !buf_read_str_alloc(b, &doc) ||
            !buf_read_i32(b, &pidx) || !buf_read_i32(b, &cidx) || !buf_read_i32(b, &midx) ||
            !buf_read_u8(b, &xkind)) {
            free(nm); free(doc); return 0;
        }
        int64_t stk = 0; int32_t ti = 0, tf = 0, lidx = -1;
        if (xkind == 1) { if (!buf_read_i32(b, &lidx)) { free(nm); free(doc); return 0; } }
        else { if (!buf_read_i64(b, &stk) || !buf_read_i32(b, &ti) || !buf_read_i32(b, &tf)) { free(nm); free(doc); return 0; } }

        if (!buf_read_u8(b, &dkind)) { free(nm); free(doc); return 0; }
        constvalue_root *eroot = NULL;
        cell arr_len = 0; int16_t arr_lvl = 0;
        arginfo *parsed_arglist = NULL;
        if (dkind == 0 || dkind == 1) {
            int32_t acnt = 0;
            int need_keep_args = (id == iFUNCTN && (usg & uNATIVE) != 0 && dkind == 1);
            if (!buf_read_i32(b, &acnt) || acnt < 0 || acnt > 256) { free(nm); free(doc); return 0; }
            if (dkind == 1) {
                if (need_keep_args)
                    parsed_arglist = (arginfo *)calloc((size_t)acnt + 1, sizeof(arginfo));
                for (int a = 0; a < acnt; a++) {
                    arginfo tmp_arg;
                    arginfo *arg = parsed_arglist ? &parsed_arglist[a] : &tmp_arg;
                    char *anm = NULL; uint8_t aid = 0, aus = 0, hasd = 0, issl = 0, isst = 0, ast = 0;
                    uint8_t aom = 0, aomu = 0, aomc = 0;
                    int32_t nt = 0, nd = 0, dvt = 0, acid = 0, aecid = 0;
                    memset(&tmp_arg, 0, sizeof(tmp_arg));
                    if (!buf_read_str_alloc(b, &anm) || !buf_read_u8(b, &aid) || !buf_read_u8(b, &aus) || !buf_read_i32(b, &nt)) { free(anm); free(nm); free(doc); return 0; }
                    if (parsed_arglist && anm) { strncpy(arg->name, anm, sNAMEMAX); arg->name[sNAMEMAX] = '\0'; }
                    free(anm);
                    arg->ident = (char)aid; arg->usage = (char)aus; arg->numtags = nt;
                    if (nt > 0) {
                        int *tt = (int*)malloc((size_t)nt*sizeof(int));
                        if (!tt || !buf_read(b, tt, (size_t)nt*sizeof(int))) { free(tt); free(nm); free(doc); return 0; }
                        if (parsed_arglist) arg->tags = tt; else free(tt);
                    }
                    if (!buf_read_i32(b, &nd) || !buf_read(b, arg->dim, sizeof(arg->dim)) || !buf_read(b, arg->idxtag, sizeof(arg->idxtag)) ||
                        !buf_read_u8(b, &hasd) || !buf_read_i32(b, &dvt) || !buf_read_u8(b, &issl) || !buf_read_u8(b, &isst) || !buf_read_u8(b, &ast) ||
                        !buf_read_i32(b, &acid) || !buf_read_i32(b, &aecid) || !buf_read_u8(b, &aom) || !buf_read_u8(b, &aomu) || !buf_read_u8(b, &aomc)) { free(nm); free(doc); return 0; }
                    arg->numdim = nd; arg->hasdefault = hasd; arg->defvalue_tag = dvt;
                    arg->is_slice = (char)issl; arg->is_string = (char)isst; arg->strict_type = (char)ast;
                    arg->class_id = acid; arg->exact_class_id = aecid;
                    arg->own_mode = (char)aom; arg->own_mut = (char)aomu; arg->own_const = (char)aomc;
                    if (hasd) {
                        if (aid == iARRAY || aid == iREFARRAY) {
                            int32_t sz = 0, asz = 0; cell adr = 0; uint8_t hd = 0;
                            if (!buf_read_i32(b, &sz) || !buf_read_i32(b, &asz) || !buf_read_cell(b, &adr) || !buf_read_u8(b, &hd)) { free(nm); free(doc); return 0; }
                            arg->defvalue.array.size = sz; arg->defvalue.array.arraysize = asz; arg->defvalue.array.addr = adr;
                            if (hd && sz > 0) {
                                cell *dd = (cell*)malloc((size_t)sz*sizeof(cell));
                                if (!dd || !buf_read(b, dd, (size_t)sz*sizeof(cell))) { free(dd); free(nm); free(doc); return 0; }
                                if (parsed_arglist) arg->defvalue.array.data = dd; else free(dd);
                            }
                        } else if ((hasd & 0xC0) != 0) {
                            char *sn = NULL; int16_t sl = 0;
                            if (!buf_read_str_alloc(b, &sn) || !buf_read_i16(b, &sl)) { free(sn); free(nm); free(doc); return 0; }
                            if (parsed_arglist) { arg->defvalue.size.symname = sn; arg->defvalue.size.level = sl; } else free(sn);
                        } else {
                            cell dv = 0;
                            if (!buf_read_cell(b, &dv)) { free(nm); free(doc); return 0; }
                            arg->defvalue.val = dv;
                        }
                    }
                }
            }
        } else if (dkind == 2) {
            eroot = (constvalue_root *)calloc(1, sizeof(constvalue_root));
            int epres = 0;
            if (!eroot || !read_constlist(b, eroot, &epres)) { free(nm); free(doc); return 0; }
            if (!epres) { free(eroot); eroot = NULL; }
        } else {
            if (!buf_read_cell(b, &arr_len) || !buf_read_i16(b, &arr_lvl)) { free(nm); free(doc); return 0; }
        }

        constvalue_root *sroot = (constvalue_root *)calloc(1, sizeof(constvalue_root));
        int spres = 0;
        if (!sroot || !read_constlist(b, sroot, &spres)) { free(nm); free(doc); return 0; }
        if (!spres) { free(sroot); sroot = NULL; }

        int32_t rcnt = 0;
        if (!buf_read_i32(b, &rcnt) || rcnt < 0 || rcnt > 100000) { free(nm); free(doc); return 0; }
        for (int r = 0; r < rcnt; r++) {
            int32_t ri = 0;
            if (!buf_read_i32(b, &ri)) { free(nm); free(doc); return 0; }
        }

        /* Only re-insert symbols that delete_symbols(..., FALSE) actually deleted (non-uPREDEF constants, labels, non-predef natives) */
        if (((id == iCONSTEXPR && (usg & uPREDEF) == 0) || id == iLABEL || (id == iFUNCTN && (usg & uNATIVE) != 0)) && (fl & flagPREDEF) == 0) {
            symbol *sym = (symbol *)calloc(1, sizeof(symbol));
            if (!sym) { free(nm); free(doc); return 0; }
            if (nm) { strncpy(sym->name, nm, sNAMEMAX); sym->name[sNAMEMAX] = '\0'; }
            sym->addr = addr; sym->codeaddr = codeaddr;
            sym->vclass = (char)vc; sym->ident = (char)id;
            sym->usage = (short)usg; sym->flags = (char)fl;
            sym->compound = cmp; sym->tag = tg;
            sym->fnumber = fn; sym->lnumber = ln;
            sym->is_inline_func = inl; sym->strict_type = (char)st;
            sym->class_id = cid; sym->exact_class_id = ecid;
            sym->own_mode = (char)om; sym->own_mut = (char)omu;
            sym->own_const = (char)omc; sym->own_ret = (char)omr;
            sym->own_decl_line = odln; sym->own_decl_file = odfi;
            sym->has_constval = (char)hcv; sym->constval_init = cvi;
            sym->documentation = doc; doc = NULL;
            if (xkind == 1) sym->x.lib = get_const_by_index(&libname_tab, lidx);
            else { sym->x.tags.index = ti; sym->x.tags.field = tf; }
            if (dkind == 1) sym->dim.arglist = parsed_arglist;
            else if (dkind == 2) sym->dim.enumlist = eroot;
            else { sym->dim.array.length = arr_len; sym->dim.array.level = arr_lvl; }
            sym->states = sroot; sroot = NULL;
            sym->numrefers = 1;
            sym->refer = (symbol **)calloc(1, sizeof(symbol *));
            if (!sym->refer) { free(nm); return 0; }
            tail->next = sym;
            tail = sym;
            sc_symbol_cache_add(sym);
        } else {
            free(doc);
            if (eroot) { delete_consttable(eroot); free(eroot); }
            if (sroot) { delete_consttable(sroot); free(sroot); }
        }
        free(nm);
    }

    if (g_pch_has_warn)
        sc_set_warnstack_disable(g_pch_warn_disable, sizeof(g_pch_warn_disable));

    if (g_pch_oop_offset > 0 && g_pch_oop_offset <= b->len) {
        b->pos = g_pch_oop_offset;
        if (!read_oop_tables(b))
            return 0;
    }

    pch_seek_pass1_checkpoint(inpf_org_handle, out_fline);
    return 1;
}

void pch_seek_pass1_checkpoint(void *inpf_org_handle, int *out_fline)
{
    rewind((FILE *)inpf_org_handle);
    {
        char skipbuf[4096];
        int ln;
        for (ln = 0; ln < g_pch_cp_line; ln++) {
            if (fgets(skipbuf, sizeof(skipbuf), (FILE *)inpf_org_handle) == NULL)
                break;
        }
    }
    if (out_fline)
        *out_fline = g_pch_cp_line;
    fnumber = g_pch_saved_fnumber;
}

void pch_restore_pass2_subst(void)
{
    pch_buf_t *b = &g_pch_pass1_buf;
    uint32_t cnt = 0, i;
    if (!g_pch_loaded || b->data == NULL || g_pch_subst_offset == 0)
        return;
    if (g_pch_has_warn)
        sc_set_warnstack_disable(g_pch_warn_disable, sizeof(g_pch_warn_disable));
    b->pos = g_pch_subst_offset;
    if (!buf_read_u32(b, &cnt) || cnt > 200000) return;
    for (i = 0; i < cnt; i++) {
        char *f = NULL, *s = NULL;
        int32_t ml = 0;
        if (!buf_read_str_alloc(b, &f) || !buf_read_str_alloc(b, &s) || !buf_read_i32(b, &ml)) {
            free(f); free(s); return;
        }
        insert_subst(f ? f : "", s ? s : "", (int)ml);
        free(f); free(s);
    }
    if (!buf_read_u32(b, &cnt) || cnt > 200000) return;
    for (i = 0; i < cnt; i++) {
        char *f = NULL, *s = NULL;
        if (!buf_read_str_alloc(b, &f) || !buf_read_str_alloc(b, &s)) {
            free(f); free(s); return;
        }
        insert_alias(f ? f : "", s ? s : "");
        free(f); free(s);
    }
}

void pch_begin_pass2_replay(void)
{
    if (g_pch_loaded && g_pch_pass2_stream.line_count > 0)
        cache_stream_begin_replay(&g_pch_pass2_stream);
    else if (g_pch_loaded)
        pch_restore_pass2_subst();
}

int pch_resume_after_pass2_replay(void *inpf_org_handle, char *inpfname_buf, const char *main_src, int *out_fline)
{
    g_pch_pass2_stream.replaying = 0;
    pch_restore_pass2_subst();
    inpf = (FILE *)inpf_org_handle;
    rewind((FILE *)inpf_org_handle);
    {
        char skipbuf[4096];
        int ln;
        for (ln = 0; ln < g_pch_cp_line; ln++) {
            if (fgets(skipbuf, sizeof(skipbuf), (FILE *)inpf_org_handle) == NULL)
                break;
        }
    }
    freading = TRUE;
    fcurrent = 0;
    fnumber = g_pch_saved_fnumber;
    if (out_fline)
        *out_fline = g_pch_cp_line;
    if (inpfname_buf != NULL && main_src != NULL) {
        strncpy(inpfname_buf, main_src, _MAX_PATH - 1);
        inpfname_buf[_MAX_PATH - 1] = '\0';
        insert_dbgfile(inpfname_buf);
        setfiledirect(inpfname_buf);
        setfileconst(inpfname_buf);
    }
    return 1;
}

/* -------------------------------------------------------------------------
 * Disk .pch Load & Save
 * ------------------------------------------------------------------------- */

extern const char *cache_get_dir(void);
extern int         cache_get_stats_enabled(void);
extern int         cache_get_dep_count(void);
extern int         cache_get_dep_info(int idx, const char **path, uint64_t *sz, int64_t *mt, uint64_t *hash);
extern void        cache_set_status_str(const char *s);

static void build_pch_path(const char *src_path, uint64_t flags_hash, char *out_path, size_t out_cap)
{
    uint64_t path_hash = cache_hash_bytes(src_path, strlen(src_path), flags_hash);
    const char *base = src_path;
    const char *p;
    char clean_base[128];
    size_t i = 0;

    for (p = src_path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }
    while (base[i] != '\0' && base[i] != '.' && i < sizeof(clean_base) - 1) {
        char c = base[i];
        clean_base[i] = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                         (c >= '0' && c <= '9') || c == '_' || c == '-') ? c : '_';
        i++;
    }
    clean_base[i] = '\0';
    if (clean_base[0] == '\0')
        strcpy(clean_base, "unit");

    snprintf(out_path, out_cap, "%s/%s_%016llx.pch",
             cache_get_dir(), clean_base, (unsigned long long)path_hash);
}

int pch_try_load(const char *main_src, uint64_t flags_hash)
{
    char pch_path[640];
    struct stat st;
    FILE *fp = NULL;
    pch_header_t hdr;
    pch_buf_t pb = { NULL, 0, 0, 0 };
    uint32_t dep_cnt = 0;
    uint32_t i;
    uint32_t p1_len = 0, p2_lines = 0, p2_bytes = 0;

    if (cache_get_mode() < CACHE_AUTO || main_src == NULL)
        return 0;

    build_pch_path(main_src, flags_hash, pch_path, sizeof(pch_path));
    if (stat(pch_path, &st) != 0 || (size_t)st.st_size < sizeof(pch_header_t))
        return 0;

    fp = fopen(pch_path, "rb");
    if (!fp) return 0;

    if (fread(&hdr, 1, sizeof(hdr), fp) != sizeof(hdr) ||
        hdr.magic != PCH_MAGIC ||
        hdr.format_version != PCH_FMT_VER ||
        hdr.cell_size != sizeof(cell) ||
        hdr.flags_hash != flags_hash) {
        fclose(fp);
        return 0;
    }

    pb.len = (size_t)st.st_size - sizeof(pch_header_t);
    pb.data = (uint8_t *)malloc(pb.len);
    if (!pb.data || fread(pb.data, 1, pb.len, fp) != pb.len) {
        free(pb.data);
        fclose(fp);
        return 0;
    }
    fclose(fp);

    if (cache_hash_bytes(pb.data, pb.len, 0xCAFEBABEULL) != hdr.payload_checksum) {
        free(pb.data);
        return 0;
    }

    /* Validate checkpoint info & main prefix */
    {
        uint32_t fpsz = 0;
        if (!buf_read_i32(&pb, &g_pch_cp_line) ||
            !buf_read_u32(&pb, &fpsz) ||
            fpsz == 0 || fpsz > sizeof(g_pch_fpos) ||
            !buf_read(&pb, g_pch_fpos, fpsz) ||
            !buf_read(&pb, &g_pch_main_prefix_hash, 8)) {
            free(pb.data);
            return 0;
        }
        g_pch_fpos_size = fpsz;
        if (hash_main_prefix_lines(main_src, g_pch_cp_line) != g_pch_main_prefix_hash) {
            free(pb.data);
            return 0;
        }
    }

    /* Validate all pre-checkpoint .inc dependencies */
    if (!buf_read_u32(&pb, &dep_cnt) || dep_cnt > 4096) {
        free(pb.data);
        return 0;
    }
    for (i = 0; i < dep_cnt; i++) {
        char *dp = NULL;
        uint64_t dsz = 0, dhash = 0;
        int64_t dmt = 0;
        struct stat dst;
        if (!buf_read_str_alloc(&pb, &dp) ||
            !buf_read(&pb, &dsz, 8) ||
            !buf_read(&pb, &dmt, 8) ||
            !buf_read(&pb, &dhash, 8)) {
            free(dp); free(pb.data); return 0;
        }
        /* main_src prefix is validated separately via g_pch_main_prefix_hash */
        if (strcmp(dp, main_src) == 0) {
            free(dp);
            continue;
        }
        if (stat(dp, &dst) != 0 || (uint64_t)dst.st_size != dsz) {
            free(dp); free(pb.data); return 0;
        }
        if ((int64_t)dst.st_mtime != dmt) {
            FILE *dfp = fopen(dp, "rb");
            uint8_t *dbuf = dfp ? (uint8_t *)malloc((size_t)dst.st_size) : NULL;
            uint64_t ch = 0;
            if (!dfp || (dst.st_size > 0 && !dbuf)) {
                if (dfp) fclose(dfp);
                free(dbuf); free(dp); free(pb.data); return 0;
            }
            if (dst.st_size > 0) {
                size_t nr = fread(dbuf, 1, (size_t)dst.st_size, dfp);
                ch = cache_hash_bytes(dbuf, nr, 0x5041574EULL);
            } else {
                ch = cache_hash_bytes("", 0, 0x5041574EULL);
            }
            fclose(dfp);
            free(dbuf);
            if (ch != dhash) {
                free(dp); free(pb.data); return 0;
            }
        }
        free(dp);
    }

    /* Read Pass-1 serialized blob */
    if (!buf_read_u32(&pb, &p1_len) || p1_len == 0 || pb.pos + p1_len > pb.len) {
        free(pb.data);
        return 0;
    }
    g_pch_pass1_buf.data = (uint8_t *)malloc(p1_len);
    if (!g_pch_pass1_buf.data) {
        free(pb.data);
        return 0;
    }
    memcpy(g_pch_pass1_buf.data, pb.data + pb.pos, p1_len);
    g_pch_pass1_buf.len = p1_len;
    g_pch_pass1_buf.cap = p1_len;
    pb.pos += p1_len;

    /* Read Pass-2 stream */
    if (!buf_read_u32(&pb, &p2_lines) || !buf_read_u32(&pb, &p2_bytes) ||
        p2_lines > 2000000 || pb.pos + p2_lines * sizeof(stream_line_meta_t) + p2_bytes > pb.len) {
        free(pb.data);
        return 0;
    }
    cache_stream_reset_for_record(&g_pch_pass2_stream);
    g_pch_pass2_stream.recording = 0;
    if (p2_lines > 0) {
        g_pch_pass2_stream.lines = (stream_line_meta_t *)malloc(p2_lines * sizeof(stream_line_meta_t));
        if (!g_pch_pass2_stream.lines) { free(pb.data); return 0; }
        memcpy(g_pch_pass2_stream.lines, pb.data + pb.pos, p2_lines * sizeof(stream_line_meta_t));
        g_pch_pass2_stream.line_count = p2_lines;
        g_pch_pass2_stream.line_cap = p2_lines;
        pb.pos += p2_lines * sizeof(stream_line_meta_t);
        if (p2_bytes > 0) {
            memfile_write(g_pch_pass2_stream.text_buf, pb.data + pb.pos, p2_bytes);
            pb.pos += p2_bytes;
        }
    }

    free(pb.data);
    g_pch_loaded = 1;
    cache_set_status_str("PCH HIT");
    if (cache_get_stats_enabled())
        fprintf(stderr, "[cache] PCH HIT: restored header state (%u deps, %u stream lines)\n",
                dep_cnt, p2_lines);
    return 1;
}

int pch_save_to_disk(const char *main_src, uint64_t flags_hash)
{
    char pch_path[640], tmp_path[680];
    pch_buf_t pb = { NULL, 0, 0, 0 };
    pch_header_t hdr;
    int dep_cnt, i;
    long p2_bytes;
    FILE *fp;

    if (cache_get_mode() < CACHE_AUTO || !g_pch_has_cp || g_pch_pass1_buf.len == 0)
        return 0;

    buf_write_i32(&pb, g_pch_cp_line);
    buf_write_u32(&pb, (uint32_t)g_pch_fpos_size);
    buf_write(&pb, g_pch_fpos, g_pch_fpos_size);
    buf_write(&pb, &g_pch_main_prefix_hash, 8);

    dep_cnt = (g_pch_pre_dep_count > 0 && g_pch_pre_dep_count <= cache_get_dep_count())
            ? g_pch_pre_dep_count : cache_get_dep_count();
    buf_write_u32(&pb, (uint32_t)dep_cnt);
    for (i = 0; i < dep_cnt; i++) {
        const char *dp = NULL;
        uint64_t dsz = 0, dhash = 0;
        int64_t dmt = 0;
        cache_get_dep_info(i, &dp, &dsz, &dmt, &dhash);
        buf_write_str(&pb, dp ? dp : "");
        buf_write(&pb, &dsz, 8);
        buf_write(&pb, &dmt, 8);
        buf_write(&pb, &dhash, 8);
    }

    buf_write_u32(&pb, (uint32_t)g_pch_pass1_buf.len);
    buf_write(&pb, g_pch_pass1_buf.data, g_pch_pass1_buf.len);

    p2_bytes = (g_pch_pass2_stream.text_buf != NULL) ? memfile_tell(g_pch_pass2_stream.text_buf) : 0;
    buf_write_u32(&pb, (uint32_t)g_pch_pass2_stream.line_count);
    buf_write_u32(&pb, (uint32_t)p2_bytes);
    if (g_pch_pass2_stream.line_count > 0)
        buf_write(&pb, g_pch_pass2_stream.lines, g_pch_pass2_stream.line_count * sizeof(stream_line_meta_t));
    if (p2_bytes > 0)
        buf_write(&pb, g_pch_pass2_stream.text_buf->base, (size_t)p2_bytes);

    memset(&hdr, 0, sizeof(hdr));
    hdr.magic            = PCH_MAGIC;
    hdr.format_version   = PCH_FMT_VER;
    hdr.cell_size        = sizeof(cell);
    hdr.flags_hash       = flags_hash;
    hdr.payload_checksum = cache_hash_bytes(pb.data, pb.len, 0xCAFEBABEULL);

    pch_mkdir(cache_get_dir());
    build_pch_path(main_src, flags_hash, pch_path, sizeof(pch_path));
    snprintf(tmp_path, sizeof(tmp_path), "%s.%d.tmp", pch_path, pch_getpid());

    fp = fopen(tmp_path, "wb");
    if (!fp) { free(pb.data); return 0; }
    if (fwrite(&hdr, 1, sizeof(hdr), fp) != sizeof(hdr) ||
        fwrite(pb.data, 1, pb.len, fp) != pb.len) {
        fclose(fp); remove(tmp_path); free(pb.data); return 0;
    }
    fflush(fp);
    fclose(fp);
    free(pb.data);

#if defined(_WIN32) || defined(__WIN32__)
    if (!MoveFileExA(tmp_path, pch_path, MOVEFILE_REPLACE_EXISTING)) {
        remove(tmp_path);
        return 0;
    }
#else
    if (rename(tmp_path, pch_path) != 0) {
        remove(tmp_path);
        return 0;
    }
#endif

    if (cache_get_stats_enabled())
        fprintf(stderr, "[cache] PCH SAVED: %s (%d deps, %zu stream lines)\n",
                pch_path, dep_cnt, g_pch_pass2_stream.line_count);
    return 1;
}
