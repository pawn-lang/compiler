/*  Pawn compiler
 *
 *  Function and variable definition and declaration, statement parser.
 *
 *  Copyright (c) ITB CompuPhase, 1997-2006
 *
 *  This software is provided "as-is", without any express or implied warranty.
 *  In no event will the authors be held liable for any damages arising from
 *  the use of this software.
 *
 *  Permission is granted to anyone to use this software for any purpose,
 *  including commercial applications, and to alter it and redistribute it
 *  freely, subject to the following restrictions:
 *
 *  1.  The origin of this software must not be misrepresented; you must not
 *      claim that you wrote the original software. If you use this software in
 *      a product, an acknowledgment in the product documentation would be
 *      appreciated but is not required.
 *  2.  Altered source versions must be plainly marked as such, and must not be
 *      misrepresented as being the original software.
 *  3.  This notice may not be removed or altered from any source distribution.
 *
 *  Version: $Id: sc1.c 3664 2006-11-08 12:09:25Z thiadmer $
 */

#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined	__WIN32__ || defined _WIN32 || defined __MSDOS__
  #include <conio.h>
  #include <io.h>
#endif

#if defined LINUX || defined __FreeBSD__ || defined __OpenBSD__
  #include <sclinux.h>
  #include <binreloc.h> /* from BinReloc, see www.autopackage.org */
#endif

#if defined LINUX || defined __APPLE__
  #include <unistd.h>
#endif

#if defined FORTIFY
  #include <alloc/fortify.h>
#endif

#if defined __BORLANDC__ || defined __WATCOMC__
  #include <dos.h>
  static unsigned total_drives; /* dummy variable */
  #define dos_setdrive(i)       _dos_setdrive(i,&total_drives)
#elif defined _MSC_VER && defined _WIN32
  #include <direct.h>           /* for _chdrive() */
  #define dos_setdrive(i)       _chdrive(i)
  #define stricmp  _stricmp
  #define chdir    _chdir
  #define access   _access
  #define snprintf _snprintf
#endif
#if defined __BORLANDC__
  #include <dir.h>              /* for chdir() */
#elif defined __WATCOMC__
  #include <direct.h>           /* for chdir() */
#endif
#if defined __WIN32__ || defined _WIN32 || defined _Windows
  #include <windows.h>
#endif

#include "lstring.h"
#include "sc.h"
#include "sc_pch.h"
#include "version.h"

static void resetglobals(void);
static void initglobals(void);
static char *get_extension(char *filename);
static void setopt(int argc,char **argv,char *oname,char *ename,char *pname,
                   char *rname,char *codepage);
static void setconfig(char *root);
static void setcaption(void);
static void about(void);
static void setconstants(void);
static void setstringconstants(void);
static int sc_pending_slice = FALSE;
static int sc_pending_string = FALSE;
static int sc_pending_strict_type = stNONE;
static int sc_pending_class_id = 0;
static int sc_init_strict_type = stNONE;
static int sc_inject_this_class_id = 0;

static class_info_t sc_classes[sMAX_CLASSES];
static int sc_num_classes = 0;

SC_FUNC class_info_t *oop_find_class(const char *name)
{
  int i;
  if (name == NULL)
    return NULL;
  for (i = 0; i < sc_num_classes; i++) {
    if (strcmp(sc_classes[i].name, name) == 0)
      return &sc_classes[i];
  }
  return NULL;
}

SC_FUNC class_info_t *oop_find_class_by_id(int id)
{
  if (id <= 0 || id > sc_num_classes)
    return NULL;
  return &sc_classes[id - 1];
}

SC_FUNC int oop_get_class_count(void)
{
  return sc_num_classes;
}

SC_FUNC class_info_t *oop_get_class_at(int idx)
{
  if (idx < 0 || idx >= sc_num_classes)
    return NULL;
  return &sc_classes[idx];
}

SC_FUNC symbol *oop_find_dtor(class_info_t *cls)
{
  while (cls != NULL) {
    if (cls->has_destructor) {
      symbol *s = findglb(cls->dtor_mangled, sGLOBAL);
      if (s != NULL && s->ident == iFUNCTN)
        return s;
    }
    cls = oop_find_class_by_id(cls->parent_id);
  }
  return NULL;
}

SC_FUNC int oop_has_any_dtor(class_info_t *cls)
{
  int i;
  if (cls == NULL)
    return FALSE;
  if (oop_find_dtor(cls) != NULL)
    return TRUE;
  for (i = 0; i < sc_num_classes; i++) {
    class_info_t *sub = &sc_classes[i];
    if (sub->id != cls->id && oop_is_subclass(sub->id, cls->id) && sub->has_destructor)
      return TRUE;
  }
  return FALSE;
}

/* Emit a destructor call for an object handle currently in PRI.
 * Dispatches dynamically when subclasses define their own destructors.
 */
SC_FUNC void oop_emit_dtor_call(class_info_t *cls)
{
  symbol *base_dtor;
  int sub_ids[sMAX_CLASSES];
  symbol *sub_dtors[sMAX_CLASSES];
  int sub_cnt = 0;
  int i;

  if (cls == NULL)
    return;
  base_dtor = oop_find_dtor(cls);
  for (i = 0; i < sc_num_classes; i++) {
    class_info_t *sub = &sc_classes[i];
    if (sub->id != cls->id && oop_is_subclass(sub->id, cls->id)) {
      symbol *sd = oop_find_dtor(sub);
      if (sd != NULL && sd != base_dtor) {
        sub_ids[sub_cnt] = sub->id;
        sub_dtors[sub_cnt] = sd;
        sub_cnt++;
      }
    }
  }
  if (sub_cnt == 0) {
    if (base_dtor != NULL) {
      pushreg(sPRI);
      pushval(sizeof(cell));
      ffcall(base_dtor, NULL, 1);
      if (sc_status != statSKIP)
        markusage(base_dtor, uREAD);
    }
    return;
  }
  /* Dynamic dispatch based on runtime class_id stored at [this + 0] */
  pushreg(sPRI);          /* arg0: this */
  dereference();          /* PRI = *(cell*)this = runtime class_id */
  pushreg(sPRI);
  popreg(sALT);           /* ALT = runtime class_id */
  pushval(sizeof(cell));  /* arg count = 1 cell */
  {
    int lbl_done = getlabel();
    for (i = 0; i < sub_cnt; i++) {
      int lbl_next = getlabel();
      ldconst((cell)sub_ids[i], sPRI);
      ob_eq();
      jmp_eq0(lbl_next);
      ffcall(sub_dtors[i], NULL, 1);
      if (sc_status != statSKIP)
        markusage(sub_dtors[i], uREAD);
      jumplabel(lbl_done);
      setlabel(lbl_next);
    }
    if (base_dtor != NULL) {
      ffcall(base_dtor, NULL, 1);
      if (sc_status != statSKIP)
        markusage(base_dtor, uREAD);
    } else {
      modstk(2 * sizeof(cell)); /* pop unused argcount + this */
    }
    setlabel(lbl_done);
  }
}

SC_FUNC class_field_t *oop_find_field(class_info_t *cls, const char *name)
{
  int i;
  if (cls == NULL || name == NULL)
    return NULL;
  for (i = cls->num_fields - 1; i >= 0; i--) {
    if (strcmp(cls->fields[i].name, name) == 0)
      return &cls->fields[i];
  }
  return NULL;
}

SC_FUNC class_method_t *oop_find_method(class_info_t *cls, const char *name)
{
  while (cls != NULL) {
    int i;
    for (i = 0; i < cls->num_methods; i++) {
      if (strcmp(cls->methods[i].name, name) == 0)
        return &cls->methods[i];
    }
    cls = oop_find_class_by_id(cls->parent_id);
  }
  return NULL;
}

SC_FUNC int oop_is_subclass(int child_id, int parent_id)
{
  class_info_t *c;
  if (child_id == parent_id)
    return TRUE;
  c = oop_find_class_by_id(child_id);
  while (c != NULL) {
    int i;
    if (c->parent_id == parent_id)
      return TRUE;
    for (i = 0; i < c->num_ifaces; i++) {
      if (c->iface_ids[i] == parent_id || oop_is_subclass(c->iface_ids[i], parent_id))
        return TRUE;
    }
    c = oop_find_class_by_id(c->parent_id);
  }
  return FALSE;
}

static void oop_verify_interface_contract(class_info_t *cls, class_info_t *iface)
{
  int i;
  if (cls == NULL || iface == NULL)
    return;
  if (iface->parent_id > 0)
    oop_verify_interface_contract(cls, oop_find_class_by_id(iface->parent_id));
  for (i = 0; i < iface->num_methods; i++) {
    class_method_t *impl = oop_find_method(cls, iface->methods[i].name);
    if (impl == NULL) {
      error(4, iface->methods[i].name); /* function "<name>" is not implemented */
    }
  }
}

static char sc_vslot_names[64][sNAMEMAX+1];
static int  sc_num_vslots = 0;

SC_FUNC int oop_get_vtable_slot(const char *method_name)
{
  int i;
  if (method_name == NULL || method_name[0] == '\0')
    return -1;
  for (i = 0; i < sc_num_vslots; i++) {
    if (strcmp(sc_vslot_names[i], method_name) == 0)
      return i;
  }
  if (sc_num_vslots >= 64)
    return -1;
  strcpy(sc_vslot_names[sc_num_vslots], method_name);
  return sc_num_vslots++;
}

static void oop_emit_vtable_init(void)
{
  int ci, si;
  symbol *vtset;
  if (!pc_vm_native || sc_num_vslots <= 0 || sc_num_classes <= 0)
    return;
  sc_need_slice_rt = TRUE;
  vtset = findglb("__vm_vtable_set", sGLOBAL);
  for (ci = 0; ci < sc_num_classes; ci++) {
    class_info_t *cls = &sc_classes[ci];
    if (cls->is_interface)
      continue;
    for (si = 0; si < sc_num_vslots; si++) {
      class_method_t *m = oop_find_method(cls, sc_vslot_names[si]);
      if (m != NULL) {
        symbol *msym = findglb(m->mangled, sGLOBAL);
        if (msym != NULL && msym->ident == iFUNCTN) {
          if (sc_status != statSKIP)
            markusage(msym, uREAD);
          stgwrite("\tpush.c .");
          stgwrite(msym->name);
          stgwrite("\n");
          code_idx += opcodes(1) + opargs(1);
          pushval((cell)si);
          pushval((cell)cls->id);
          pushval(3 * sizeof(cell));
          if (vtset != NULL && vtset->ident == iFUNCTN) {
            ffcall(vtset, NULL, 3);
            if (sc_status != statSKIP)
              markusage(vtset, uREAD);
          }
        }
      }
    }
  }
}

static void oop_reset_classes(void)
{
  int i, j;
  for (i = 0; i < sc_num_classes; i++) {
    for (j = 0; j < sc_classes[i].num_fields; j++) {
      if (sc_classes[i].fields[j].def_str != NULL) {
        free(sc_classes[i].fields[j].def_str);
        sc_classes[i].fields[j].def_str = NULL;
      }
    }
  }
  sc_num_classes = 0;
  sc_cur_class_id = 0;
  sc_inject_this_class_id = 0;
  sc_num_vslots = 0;
}

SC_FUNC void oop_pch_reset(void)
{
  oop_reset_classes();
}

SC_FUNC int oop_pch_get_class_count(void)
{
  return sc_num_classes;
}

SC_FUNC const class_info_t *oop_pch_get_class(int idx)
{
  if (idx < 0 || idx >= sc_num_classes)
    return NULL;
  return &sc_classes[idx];
}

SC_FUNC int oop_pch_append_class(const class_info_t *cls)
{
  class_info_t *dst;
  int j;
  if (cls == NULL || sc_num_classes >= sMAX_CLASSES)
    return FALSE;
  dst = &sc_classes[sc_num_classes++];
  memcpy(dst, cls, sizeof(class_info_t));
  for (j = 0; j < dst->num_fields && j < sMAX_CLASS_FIELDS; j++) {
    if (cls->fields[j].def_str != NULL) {
      size_t slen = strlen(cls->fields[j].def_str);
      dst->fields[j].def_str = (char *)malloc(slen + 1);
      if (dst->fields[j].def_str != NULL)
        memcpy(dst->fields[j].def_str, cls->fields[j].def_str, slen + 1);
    }
  }
  return TRUE;
}

SC_FUNC int oop_pch_get_vslot_count(void)
{
  return sc_num_vslots;
}

SC_FUNC const char *oop_pch_get_vslot(int idx)
{
  if (idx < 0 || idx >= sc_num_vslots)
    return NULL;
  return sc_vslot_names[idx];
}

SC_FUNC void oop_pch_append_vslot(const char *name)
{
  if (name == NULL || sc_num_vslots >= 64)
    return;
  strncpy(sc_vslot_names[sc_num_vslots], name, sNAMEMAX);
  sc_vslot_names[sc_num_vslots][sNAMEMAX] = '\0';
  sc_num_vslots++;
}

static int sc_pending_async = FALSE;

SC_FUNC int strict_type_from_name(const char *name)
{
  if (name == NULL)
    return stNONE;
  if (strcmp(name, "any") == 0)    return stANY;
  if (strcmp(name, "int") == 0)    return stINT;
  if (strcmp(name, "float") == 0)  return stFLOAT;
  if (strcmp(name, "bool") == 0)   return stBOOL;
  if (strcmp(name, "string") == 0) return stSTRING;
  if (strcmp(name, "json") == 0)   return stJSON;
  if (strcmp(name, "Task") == 0)   return stTASK;
  return stNONE;
}

SC_FUNC const char *strict_type_name(int stype)
{
  switch (stype) {
  case stANY:    return "any";
  case stINT:    return "int";
  case stFLOAT:  return "float";
  case stBOOL:   return "bool";
  case stSTRING: return "string";
  case stJSON:   return "json";
  case stCLASS:  return "object";
  case stTASK:   return "Task";
  default:       return "any";
  }
}

static void apply_strict_type(int stype, int *tag, int *is_string)
{
  switch (stype) {
  case stFLOAT:
    *tag = pc_addtag("Float");
    break;
  case stBOOL:
    *tag = pc_addtag("bool");
    break;
  case stSTRING:
    *tag = 0;
    *is_string = TRUE;
    sc_need_slice_rt = TRUE;
    break;
  case stJSON:
    *tag = 0;
    sc_need_slice_rt = TRUE;
    sc_need_json_rt = TRUE;
    break;
  case stTASK:
    *tag = 0;
    sc_need_slice_rt = TRUE;
    sc_need_async_rt = TRUE;
    break;
  case stINT:
  case stANY:
  default:
    *tag = 0;
    break;
  }
}

static void emit_json_unbox(int target_stype)
{
  const char *fn = NULL;
  switch (target_stype) {
  case stINT:    fn = "__json_to_int"; break;
  case stFLOAT:  fn = "__json_to_float"; break;
  case stBOOL:   fn = "__json_to_bool"; break;
  case stSTRING: fn = "__json_to_str"; break;
  default: return;
  }
  {
    symbol *rtsym = findglb((char *)fn, sGLOBAL);
    sc_need_slice_rt = TRUE;
    sc_need_json_rt = TRUE;
    pushreg(sPRI);
    pushval(sizeof(cell));
    if (rtsym != NULL && rtsym->ident == iFUNCTN) {
      ffcall(rtsym, NULL, 1);
      if (sc_status != statSKIP)
        markusage(rtsym, uREAD);
    }
  }
}

static constvalue *find_tag_byval(int tag);

SC_FUNC int infer_expr_strict_type(int expr_stype, int expr_tag, int expr_ident, int expr_is_string)
{
  constvalue *tagsym;
  if (expr_stype == stANY)
    return stANY;
  if (expr_is_string || expr_ident == iARRAY || expr_ident == iREFARRAY)
    return stSTRING;
  if (expr_stype != stNONE)
    return expr_stype;
  if (expr_tag != 0) {
    tagsym = find_tag_byval(expr_tag);
    if (tagsym != NULL) {
      if (strcmp(tagsym->name, "Float") == 0)
        return stFLOAT;
      if (strcmp(tagsym->name, "bool") == 0)
        return stBOOL;
    }
    return stNONE;
  }
  return stINT;
}

SC_FUNC int check_strict_type_ex(int formal_stype, int formal_cls, int actual_stype, int actual_cls, int actual_tag, int actual_ident, int actual_is_string)
{
  int inferred;
  if (formal_stype == stNONE || formal_stype == stANY)
    return TRUE;
  inferred = infer_expr_strict_type(actual_stype, actual_tag, actual_ident, actual_is_string);
  if (inferred == stANY)
    return TRUE;
  if (formal_stype == stCLASS) {
    if (inferred == stCLASS && oop_is_subclass(actual_cls, formal_cls))
      return TRUE;
    /* allow null (stJSON with is_json_elem or 0) */
    if (inferred == stJSON && actual_ident == iEXPRESSION)
      return TRUE;
    {
      class_info_t *fc = oop_find_class_by_id(formal_cls);
      class_info_t *ac = (inferred == stCLASS) ? oop_find_class_by_id(actual_cls) : NULL;
      error(94, fc ? fc->name : "object", ac ? ac->name : strict_type_name(inferred));
    }
    return FALSE;
  }
  if (inferred == formal_stype)
    return TRUE;
  if (inferred == stCLASS) {
    class_info_t *ac = oop_find_class_by_id(actual_cls);
    error(94, strict_type_name(formal_stype), ac ? ac->name : "object");
  } else if (inferred == stNONE && actual_tag != 0) {
    constvalue *tagsym = find_tag_byval(actual_tag);
    error(94, strict_type_name(formal_stype), (tagsym != NULL) ? tagsym->name : "unknown");
  } else {
    error(94, strict_type_name(formal_stype), strict_type_name(inferred));
  }
  return FALSE;
}

SC_FUNC int check_strict_type(int formal_stype, int actual_stype, int actual_tag, int actual_ident, int actual_is_string)
{
  return check_strict_type_ex(formal_stype, 0, actual_stype, 0, actual_tag, actual_ident, actual_is_string);
}

static int strict_or_class_from_name(const char *name, int *out_class_id)
{
  int st = strict_type_from_name(name);
  *out_class_id = 0;
  if (st != stNONE)
    return st;
  {
    class_info_t *cls = oop_find_class(name);
    if (cls != NULL) {
      *out_class_id = cls->id;
      return stCLASS;
    }
  }
  return stNONE;
}

/* Helper to check for "name: strict_type" when lex() just returned tLABEL.
 * If the next token is a built-in strict type or class name, fills out_name/out_tag/out_is_string/out_stype/out_class_id
 * and returns TRUE. Otherwise pushes back the lookahead token and returns FALSE.
 */
static int try_parse_label_strict_type(const char *labelname, char *out_name, int *out_tag, int *out_is_string, int *out_stype, int *out_class_id)
{
  cell val2;
  char *str2;
  int tok2 = lex(&val2, &str2);
  if (tok2 == tSYMBOL) {
    int cid = 0;
    int st = strict_or_class_from_name(str2, &cid);
    if (st != stNONE) {
      assert(strlen(labelname) <= sNAMEMAX);
      strcpy(out_name, labelname);
      *out_stype = st;
      *out_class_id = cid;
      if (st == stCLASS) {
        *out_tag = 0;
        sc_need_slice_rt = TRUE;
      } else {
        apply_strict_type(st, out_tag, out_is_string);
      }
      return TRUE;
    }
  }
  lexpush();
  return FALSE;
}

/* Helper to check for optional " : strict_type" (with space before colon) after symbol name. */
static void try_parse_colon_strict_type(int *tag, int *is_string, int *stype, int *out_class_id)
{
  if (*tag == 0 && !(*is_string) && *stype == stNONE && matchtoken(':')) {
    cell val2;
    char *str2;
    int tok2 = lex(&val2, &str2);
    if (tok2 == tSYMBOL) {
      int cid = 0;
      int st = strict_or_class_from_name(str2, &cid);
      if (st != stNONE) {
        *stype = st;
        *out_class_id = cid;
        if (st == stCLASS) {
          *tag = 0;
          sc_need_slice_rt = TRUE;
        } else {
          apply_strict_type(st, tag, is_string);
        }
        return;
      }
    }
    error(10);
  }
}

static void parse(void);
static void dumplits(void);
static void dumpzero(int count);
static void declfuncvar(int fpublic,int fstatic,int fstock,int fconst);
static void decl_class(int is_interface);
static int sc_parsing_iface_method = FALSE;
static void declglb(char *firstname,int firsttag,int fpublic,int fstatic,
                    int stock,int fconst);
static int declloc(int fstatic);
static void decl_const(int table);
static void decl_enum(int table,int fstatic);
static cell needsub(int *tag,constvalue_root **enumroot);
static void initials(int ident,int tag,cell *size,int dim[],int numdim,
                     constvalue_root *enumroot);
static cell initarray(int ident,int tag,int dim[],int numdim,int cur,
                      int startlit,int counteddim[],constvalue_root *lastdim,
                      constvalue_root *enumroot,int *errorfound);
static cell initvector(int ident,int tag,cell size,int startlit,int fillzero,
                       constvalue_root *enumroot,int *errorfound);
static cell init(int ident,int *tag,int *errorfound);
static int getstates(const char *funcname);
static void attachstatelist(symbol *sym, int state_id);
static void funcstub(int fnative);
static int newfunc(char *firstname,int firsttag,int fpublic,int fstatic,int stock);
static int declargs(symbol *sym,int chkshadow);
static void doarg(char *name,int ident,int offset,int tags[],int numtags,
                  int fpublic,int fconst,int written,int chkshadow,arginfo *arg);
static void make_report(symbol *root,FILE *log,char *sourcefile);
static void reduce_referrers(symbol *root,int record_stats);
static long max_stacksize(symbol *root,int *recursion);
static int testsymbols(symbol *root,int level,int testlabs,int testconst);
static void destructsymbols(symbol *root,int level);
static constvalue *find_constval_byval(constvalue_root *table,cell val);
static symbol *fetchlab(char *name);
static void parse_inline_func(void);
static void statement(int *lastindent,int allow_decl);
static void compound(int stmt_sameline,int starttok);
static int test(int label,int parens,int invert);
static int test_ex(int label,int parens,int invert,int skip_const_jump);
static int doexpr(int comma,int chkeffect,int allowarray,int mark_endexpr,
                  int *tag,symbol **symptr,int chkfuncresult);
static void doassert(void);
static void doexit(void);
static int doif(void);
static int dowhile(void);
static int dodo(void);
static int dofor(void);
static void doswitch(void);
static void dogoto(void);
static void dolabel(void);
static void doreturn(void);
static void dobreak(void);
static void docont(void);
static void dosleep(void);
static void dostate(void);
static void addwhile(int *ptr);
static void delwhile(void);
static int *readwhile(void);

typedef void (SC_FASTCALL *OPCODE_PROC)(char *name);
typedef struct {
  char *name;
  OPCODE_PROC func;
} EMIT_OPCODE;

enum {
  TEST_PLAIN,           /* no parentheses */
  TEST_THEN,            /* '(' <expr> ')' or <expr> 'then' */
  TEST_DO,              /* '(' <expr> ')' or <expr> 'do' */
  TEST_OPT,             /* '(' <expr> ')' or <expr> */
};
static int lastst     = 0;      /* last executed statement type */
int nestlevel  = 0;             /* number of active (open) compound statements */
static int endlessloop= 0;      /* nesting level of endless loop */
static int rettype    = 0;      /* the type that a "return" expression should have */
static int skipinput  = 0;      /* number of lines to skip from the first input file */
static int optproccall = TRUE;  /* support "procedure call" */
static int verbosity  = 1;      /* verbosity level, 0=quiet, 1=normal, 2=verbose */
static int sc_reparse = 0;      /* needs 3th parse because of changed prototypes? */
static int sc_parsenum = 0;     /* number of the extra parses */
static int wq[wqTABSZ];         /* "while queue", internal stack for nested loops */
static int *wqptr;              /* pointer to next entry */
#if !defined SC_LIGHT
  static char sc_rootpath[_MAX_PATH];
  static char *sc_documentation=NULL;/* main documentation */
#endif
#if defined	__WIN32__ || defined _WIN32 || defined _Windows
  static HWND hwndFinish = 0;
#endif

#if !defined NO_MAIN

#if defined __TURBOC__ && !defined __32BIT__
  extern unsigned int _stklen = 0x2000;
#endif

int main(int argc, char *argv[])
{
  return pc_compile(argc,argv);
}

/* pc_printf()
 * Called for general purpose "console" output. This function prints general
 * purpose messages; errors go through pc_error(). The function is modelled
 * after printf().
 */
int pc_printf(const char *message,...)
{
  int ret;
  va_list argptr;

  va_start(argptr,message);
  ret=vprintf(message,argptr);
  va_end(argptr);

  return ret;
}

/* pc_error()
 * Called for producing error output.
 *    number      the error number (as documented in the manual)
 *    message     a string describing the error with embedded %d and %s tokens
 *    filename    the name of the file currently being parsed
 *    firstline   the line number at which the expression started on which
 *                the error was found, or -1 if there is no "starting line"
 *    lastline    the line number at which the error was detected
 *    argptr      a pointer to the first of a series of arguments (for macro
 *                "va_arg")
 * Return:
 *    If the function returns 0, the parser attempts to continue compilation.
 *    On a non-zero return value, the parser aborts.
 */
int pc_error(int number,char *message,char *filename,int firstline,int lastline,va_list argptr)
{
static char *prefix[4]={ "error", "fatal error", "warning", "error" };

  if (number!=0) {
    char *pre;
    int idx=number/100;

    pre=(idx>=0 && idx<4) ? prefix[idx] : prefix[0];
    if (number>=200 && number<300 && pc_geterrorwarnings()){
      pre=prefix[0];
    }
    if (firstline>=0)
      fprintf(stderr,"%s(%d -- %d) : %s %03d: ",filename,firstline,lastline,pre,number);
    else
      fprintf(stderr,"%s(%d) : %s %03d: ",filename,lastline,pre,number);
  } /* if */
  vfprintf(stderr,message,argptr);
  fflush(stderr);
  return 0;
}

/* pc_opensrc()
 * Opens a source file (or include file) for reading. The "file" does not have
 * to be a physical file, one might compile from memory.
 *    filename    the name of the "file" to read from
 * Return:
 *    The function must return a pointer, which is used as a "magic cookie" to
 *    all I/O functions. When failing to open the file for reading, the
 *    function must return NULL.
 * Note:
 *    Several "source files" may be open at the same time. Specifically, one
 *    file can be open for reading and another for writing.
 */
void *pc_opensrc(char *filename)
{
  return fopen(filename,"r");
}

/* pc_createsrc()
 * Creates/overwrites a source file for writing. The "file" does not have
 * to be a physical file, one might compile from memory.
 *    filename    the name of the "file" to create
 * Return:
 *    The function must return a pointer, which is used as a "magic cookie" to
 *    all I/O functions. When failing to open the file for reading, the
 *    function must return NULL.
 * Note:
 *    Several "source files" may be open at the same time. Specifically, one
 *    file can be open for reading and another for writing.
 */
void *pc_createsrc(char *filename)
{
  return fopen(filename,"w");
}

/* pc_createtmpsrc()
 * Creates a temporary source file with a unique name for writing.
 * Return:
 *    The function must return a pointer, which is used as a "magic cookie" to
 *    all I/O functions. When failing to open the file for reading, the
 *    function must return NULL.
 */
void *pc_createtmpsrc(char **filename)
{
  char *tname=NULL;
  FILE *ftmp=NULL;

  #if defined	__WIN32__ || defined _WIN32
    tname=_tempnam(NULL,"pawn");
    ftmp=fopen(tname,"wt");
  #elif defined __MSDOS__ || defined _Windows
    tname=tempnam(NULL,"pawn");
    ftmp=fopen(tname,"wt");
  #else
    static const char template[]="/tmp/pawnXXXXXX";
    if ((tname=malloc(sizeof(template)))!=NULL) {
      int fdtmp;
      strncpy(tname,template,sizeof(template));
      if ((fdtmp=mkstemp(tname)) >= 0) {
        ftmp=fdopen(fdtmp,"wt");
      } else {
        free(tname);
        tname=NULL;
      } /* if */
    } /* if */
  #endif
  if (filename!=NULL)
    *filename=tname;
  return ftmp;
}

/* pc_closesrc()
 * Closes a source file (or include file). The "handle" parameter has the
 * value that pc_opensrc() returned in an earlier call.
 */
void pc_closesrc(void *handle)
{
  assert(handle!=NULL);
  fclose((FILE*)handle);
}

/* pc_resetsrc()
 * "position" may only hold a pointer that was previously obtained from
 * pc_getpossrc()
 */
void pc_resetsrc(void *handle,void *position)
{
  assert(handle!=NULL);
  fsetpos((FILE*)handle,(fpos_t *)position);
}

/* pc_readsrc()
 * Reads a single line from the source file (or up to a maximum number of
 * characters if the line in the input file is too long).
 */
char *pc_readsrc(void *handle,unsigned char *target,int maxchars)
{
  return fgets((char*)target,maxchars,(FILE*)handle);
}

/* pc_writesrc()
 * Writes to to the source file. There is no automatic line ending; to end a
 * line, write a "\n".
 */
int pc_writesrc(void *handle,unsigned char *source)
{
  return fputs((char*)source,(FILE*)handle) >= 0;
}

void *pc_getpossrc(void *handle)
{
  static fpos_t lastpos;  /* may need to have a LIFO stack of such positions */

  fgetpos((FILE*)handle,&lastpos);
  return &lastpos;
}

int pc_eofsrc(void *handle)
{
  return feof((FILE*)handle);
}

/* should return a pointer, which is used as a "magic cookie" to all I/O
 * functions; return NULL for failure
 */
void *pc_openasm(char *filename)
{
  #if defined __MSDOS__ || defined SC_LIGHT
    return fopen(filename,"w+");
  #else
    return mfcreate(filename);
  #endif
}

void pc_closeasm(void *handle, int deletefile)
{
  #if defined __MSDOS__ || defined SC_LIGHT
    if (handle!=NULL)
      fclose((FILE*)handle);
    if (deletefile)
      remove(outfname);
  #else
    if (handle!=NULL) {
      if (!deletefile)
        mfdump((MEMFILE*)handle);
      mfclose((MEMFILE*)handle);
    } /* if */
  #endif
}

void pc_resetasm(void *handle)
{
  assert(handle!=NULL);
  #if defined __MSDOS__ || defined SC_LIGHT
    fflush((FILE*)handle);
    fseek((FILE*)handle,0,SEEK_SET);
  #else
    mfseek((MEMFILE*)handle,0,SEEK_SET);
  #endif
}

int pc_writeasm(void *handle,char *string)
{
  #if defined __MSDOS__ || defined SC_LIGHT
    return fputs(string,(FILE*)handle) >= 0;
  #else
    return mfputs((MEMFILE*)handle,string);
  #endif
}

char *pc_readasm(void *handle, char *string, int maxchars)
{
  #if defined __MSDOS__ || defined SC_LIGHT
    return fgets(string,maxchars,(FILE*)handle);
  #else
    return mfgets((MEMFILE*)handle,string,maxchars);
  #endif
}

/* Should return a pointer, which is used as a "magic cookie" to all I/O
 * functions; return NULL for failure.
 */
void *pc_openbin(char *filename)
{
  FILE *fbin;

  fbin=fopen(filename,"wb");
  setvbuf(fbin,NULL,_IOFBF,1UL<<20);
  return fbin;
}

void pc_closebin(void *handle,int deletefile)
{
  fclose((FILE*)handle);
  if (deletefile)
    remove(binfname);
}

/* pc_resetbin()
 * Can seek to any location in the file.
 * The offset is always from the start of the file.
 */
void pc_resetbin(void *handle,long offset)
{
  fflush((FILE*)handle);
  fseek((FILE*)handle,offset,SEEK_SET);
}

int pc_writebin(void *handle,void *buffer,int size)
{
  return (int)fwrite(buffer,1,size,(FILE*)handle) == size;
}

long pc_lengthbin(void *handle)
{
  return ftell((FILE*)handle);
}

#endif  /* !defined NO_MAIN */


static const char *format_mem_size(unsigned long long bytes, char *buf, size_t bufsz)
{
  const double KB = 1024.0;
  const double MB = 1024.0 * 1024.0;
  const double GB = 1024.0 * 1024.0 * 1024.0;
  if ((double)bytes >= GB)
    snprintf(buf, bufsz, "%.2f GB", (double)bytes / GB);
  else if ((double)bytes >= MB)
    snprintf(buf, bufsz, "%.2f MB", (double)bytes / MB);
  else if ((double)bytes >= KB)
    snprintf(buf, bufsz, "%.2f KB", (double)bytes / KB);
  else
    snprintf(buf, bufsz, "%llu bytes", bytes);
  return buf;
}

/*  "main" of the compiler
 */
#if defined __cplusplus
  extern "C"
#endif
int pc_compile(int argc, char *argv[])
{
  int entry,i,jmpcode;
  int retcode;
  char incfname[_MAX_PATH];
  char reportname[_MAX_PATH];
  char codepage[MAXCODEPAGE+1];
  FILE *binf;
  void *inpfmark;
  int lcl_packstr,lcl_needsemicolon,lcl_tabsize;
  #if !defined SC_LIGHT
    int hdrsize=0;
  #endif
  char *ptr;
  char *tname=NULL;
  double t_compile_start=diag_now_sec();
  uint64_t cache_flags_hash=0;
  int cache_restored=0;

  /* set global variables to their initial value */
  binf=NULL;
  memset(&opt_stats, 0, sizeof(opt_stats));
  pc_size_report=FALSE;
  pc_size_report_top=15;
  pc_opt_size=FALSE;
  pc_namemax=sNAMEMAX;
  sc_loop_depth=0;
  diag_init();
  cache_init();
  pch_init();
  cache_stream_init(&sc_pass_stream);
  initglobals();
  errorset(sRESET,0);
  errorset(sEXPRRELEASE,0);
  lexinit();

  /* make sure that we clean up on a fatal error; do this before the first
   * call to error(). */
  if ((jmpcode=setjmp(errbuf))!=0)
    goto cleanup;

  /* allocate memory for fixed tables */
  inpfname=(char*)malloc(_MAX_PATH);
  if (inpfname==NULL)
    error(103);         /* insufficient memory */
  litq=(cell*)malloc(litmax*sizeof(cell));
  if (litq==NULL)
    error(103);         /* insufficient memory */

  /* inptfname may be used in error(), fill it with zeros */
  memset(inpfname,0,_MAX_PATH);

  setopt(argc,argv,outfname,errfname,incfname,reportname,codepage);
  strcpy(binfname,outfname);
  ptr=get_extension(binfname);
  if (ptr!=NULL && stricmp(ptr,".asm")==0)
    set_extension(binfname,".amx",TRUE);
  else
    set_extension(binfname,".amx",FALSE);
  /* set output names that depend on the input name */
  if (sc_listing)
    set_extension(outfname,".lst",TRUE);
  else
    set_extension(outfname,".asm",TRUE);
  if (!strempty(errfname))
    remove(errfname);   /* delete file on startup */
  else if (verbosity>0)
    setcaption();
  setconfig(argv[0]);   /* the path to the include and codepage files */
  sc_ctrlchar_org=sc_ctrlchar;
  lcl_packstr=sc_packstr;
  lcl_needsemicolon=sc_needsemicolon;
  lcl_tabsize=sc_tabsize;
  diag_configure(sc_diag_mode,sc_color_mode,lcl_tabsize);
  #if !defined NO_CODEPAGE
    if (!cp_set(codepage))      /* set codepage */
      error(108);               /* codepage mapping file not found */
  #endif
  /* optionally create a temporary input file that is a collection of all
   * input files
   */
  assert(get_sourcefile(0)!=NULL);  /* there must be at least one source file */
  if (get_sourcefile(1)!=NULL) {
    /* there are at least two or more source files */
    char *sname;
    FILE *ftmp,*fsrc;
    int fidx;
    ftmp=pc_createtmpsrc(&tname);
    for (fidx=0; (sname=get_sourcefile(fidx))!=NULL; fidx++) {
      unsigned char tstring[128];
      fsrc=(FILE*)pc_opensrc(sname);
      if (fsrc==NULL) {
        strcpy(inpfname,sname); /* avoid invalid filename */
        error(100,sname);
      } /* if */
      pc_writesrc(ftmp,(unsigned char*)"#file \"");
      pc_writesrc(ftmp,(unsigned char*)sname);
      pc_writesrc(ftmp,(unsigned char*)"\"\n");
      while (pc_readsrc(fsrc,tstring,sizeof tstring)!=NULL) {
        pc_writesrc(ftmp,tstring);
      } /* while */
      pc_writesrc(ftmp,(unsigned char*)"\n");
      pc_closesrc(fsrc);
    } /* for */
    pc_closesrc(ftmp);
    strcpy(inpfname,tname);
  } else {
    strcpy(inpfname,get_sourcefile(0));
  } /* if */
  cache_flags_hash=cache_compute_flags_hash(VERSION_INT,(int)sizeof(cell),sc_debug,
                                            pc_optimize,sc_packstr,sc_needsemicolon,
                                            sc_dataalign,(pc_compat | (pc_vm_native ? 2 : 0) | (pc_opt_size ? 4 : 0) | ((pc_namemax & 0xFF) << 8)),sc_ctrlchar_org,NULL);
  if (!pc_size_report && !sc_asmfile && !sc_listing && strempty(errfname) && get_sourcefile(1)==NULL &&
      cache_get_mode()>=CACHE_AUTO) {
    if (cache_try_restore(inpfname,binfname,cache_flags_hash)) {
      cache_restored=1;
      goto cleanup;
    }
    pch_try_load(inpfname,cache_flags_hash);
  }
  cache_record_dep(inpfname);
  inpf_org=(FILE*)pc_opensrc(inpfname);
  if (inpf_org==NULL)
    error(100,inpfname);
  freading=TRUE;
  outf=(FILE*)pc_openasm(outfname); /* first write to assembler file (may be temporary) */
  if (outf==NULL)
    error(101,outfname);
  /* immediately open the binary file, for other programs to check */
  if (sc_asmfile || sc_listing) {
    binf=NULL;
  } else {
    binf=(FILE*)pc_openbin(binfname);
    if (binf==NULL)
      error(101,binfname);
  } /* if */
  setconstants();               /* set predefined constants and tagnames */
  for (i=0; i<skipinput; i++)   /* skip lines in the input file */
    if (pc_readsrc(inpf_org,pline,sLINEMAX)!=NULL)
      fline++;                  /* keep line number up to date */
  skipinput=fline;
  sc_status=statFIRST;
  /* do the first pass through the file (or possibly two or more "first passes") */
  sc_parsenum=0;
  sc_need_slice_rt=FALSE;
  sc_need_json_rt=FALSE;
  sc_need_file_rt=FALSE;
  oop_reset_classes();
  inpfmark=pc_getpossrc(inpf_org);
  do {
    if (cache_get_mode()==CACHE_MEM && !sc_listing)
      cache_stream_reset_for_record(&sc_pass_stream);
    /* reset "defined" flag of all functions and global variables */
    reduce_referrers(&glbtab,FALSE);
    delete_symbols(&glbtab,0,TRUE,FALSE);
    delete_heaplisttable();
    #if !defined NO_DEFINE
      delete_substtable();
    #endif
    resetglobals();
    sc_ctrlchar=sc_ctrlchar_org;
    sc_packstr=lcl_packstr;
    sc_needsemicolon=lcl_needsemicolon;
    sc_tabsize=lcl_tabsize;
    errorset(sRESET,0);
    /* reset the source file */
    inpf=inpf_org;
    freading=TRUE;
    if (pch_is_loaded()) {
      if (sc_parsenum==0) {
        delete_symbols(&glbtab,0,TRUE,TRUE);
        hashtable_term(&symbol_cache_ht);
        hashtable_init(&symbol_cache_ht,sizeof(symbol *),(16384/3*2),NULL);
        delete_consttable(&tagname_tab);
        delete_consttable(&libname_tab);
        delete_consttable(&sc_automaton_tab);
        delete_consttable(&sc_state_tab);
        state_deletetable();
        delete_dbgstringtable();
        delete_aliastable();
        pch_restore_pass1_state(inpf_org,inpfname,&fline);
      } else {
        delete_consttable(&tagname_tab);
        delete_consttable(&libname_tab);
        delete_consttable(&sc_automaton_tab);
        delete_consttable(&sc_state_tab);
        delete_dbgstringtable();
        delete_aliastable();
        pch_restore_for_reparse(inpf_org,&fline);
      }
      fcurrent=0;
      sc_reparse=FALSE;
      sc_status=statFIRST;
      line_sym=findconst("__line",NULL);
      setstringconstants();
      setfileconst(inpfname);
    } else {
      pc_resetsrc(inpf,inpfmark); /* reset file position */
      fline=skipinput;            /* reset line number */
      sc_reparse=FALSE;           /* assume no extra passes */
      sc_status=statFIRST;        /* resetglobals() resets it to IDLE */
      setstringconstants();
      setfileconst(inpfname);
      if (!strempty(incfname)) {
        if (strcmp(incfname,sDEF_PREFIX)==0) {
          plungefile(incfname,FALSE,TRUE);    /* parse "default.inc" */
        } else {
          if (!plungequalifiedfile(incfname)) /* parse "prefix" include file */
            error(100,incfname);          /* cannot read from ... (fatal error) */
        } /* if */
      } /* if */
    }
    sc_slice_rt_injected=sc_need_slice_rt;
    if (sc_need_slice_rt)
      plunge_slice_runtime();
    preprocess();                       /* fetch first line */
    sc_namespace[0]='\0';
    sc_namespace_depth=0;
    sc_using_ns_count=0;
    parse();                            /* process all input */
    if (sc_need_slice_rt && !sc_slice_rt_injected)
      sc_reparse=TRUE;
    sc_parsenum++;
  } while (sc_reparse);

  /* second (or third) pass */
  if (sc_listing)
    sc_status=statSECOND;
  else
    sc_status=statWRITE;                  /* set, to enable warnings */
  state_conflict(&glbtab);

  /* write a report, if requested */
  #if !defined SC_LIGHT
    if (sc_makereport) {
      FILE *frep=stdout;
      if (!strempty(reportname))
        frep=fopen(reportname,"wb");    /* avoid translation of \n to \r\n in DOS/Windows */
      if (frep!=NULL) {
        make_report(&glbtab,frep,get_sourcefile(0));
        if (!strempty(reportname))
          fclose(frep);
      } /* if */
      if (sc_documentation!=NULL) {
        free(sc_documentation);
        sc_documentation=NULL;
      } /* if */
    } /* if */
  #endif

  sc_ctrlchar=sc_ctrlchar_org;
  sc_packstr=lcl_packstr;
  sc_needsemicolon=lcl_needsemicolon;
  sc_tabsize=lcl_tabsize;

  /*if (sc_listing)
    goto cleanup;*/
  /* write starting options (from the command line or the configuration file) */
  if (sc_listing) {
    char string[150];
    sprintf(string,"#pragma ctrlchar 0x%02x\n"
                   "#pragma pack %s\n"
                   "#pragma semicolon %s\n"
                   "#pragma tabsize %d\n",
            sc_ctrlchar,
            sc_packstr ? "true" : "false",
            sc_needsemicolon ? "true" : "false",
            sc_tabsize);
    pc_writeasm(outf,string);
  } /* if */
  setfiledirect(inpfname);

  /* ??? for re-parsing the listing file instead of the original source
   * file (and doing preprocessing twice):
   * - close input file, close listing file
   * - re-open listing file for reading (inpf)
   * - open assembler file (outf)
   */

  /* reset "defined" flag of all functions and global variables */
  reduce_referrers(&glbtab,TRUE);
  delete_symbols(&glbtab,0,TRUE,FALSE);
  #if !defined NO_DEFINE
    delete_substtable();
  #endif
  resetglobals();
  errorset(sRESET,0);
  /* reset the source file */
  inpf=inpf_org;
  freading=TRUE;
  pc_resetsrc(inpf,inpfmark);   /* reset file position */
  fline=skipinput;              /* reset line number */
  lexinit();                    /* clear internal flags of lex() */
  if (sc_listing)
    sc_status=statSECOND;
  else
    sc_status=statWRITE;          /* allow to write --this variable was reset by resetglobals() */
  writeleader(&glbtab);
  setstringconstants();
  setfileconst(inpfname);
  insert_dbgfile(inpfname);
  if (cache_get_mode()==CACHE_MEM && !sc_listing)
    cache_stream_begin_replay(&sc_pass_stream);
  else if (pch_is_loaded()) {
    pch_begin_pass2_replay();
  } else if (pch_has_checkpoint())
    cache_stream_reset_for_record(pch_get_pass2_stream());
  if (!sc_pass_stream.replaying && !pch_get_pass2_stream()->replaying) {
    if (!strempty(incfname)) {
      if (strcmp(incfname,sDEF_PREFIX)==0)
        plungefile(incfname,FALSE,TRUE);  /* parse "default.inc" (again) */
      else
        plungequalifiedfile(incfname);    /* parse implicit include file (again) */
    } /* if */
    sc_slice_rt_injected=sc_need_slice_rt;
    if (sc_need_slice_rt)
      plunge_slice_runtime();
  }
  preprocess();                         /* fetch first line */
  sc_namespace[0]='\0';
  sc_namespace_depth=0;
  sc_using_ns_count=0;
  parse();                              /* process all input */
  if (sc_listing)
    goto cleanup;
  /* inpf is already closed when readline() attempts to pop of a file */
  writetrailer();                       /* write remaining stuff */

  entry=testsymbols(&glbtab,0,TRUE,FALSE);  /* test for unused or undefined
                                             * functions and variables */
  if (!entry)
    error(13);                  /* no entry point (no public functions) */

cleanup:
  if (inpf!=NULL) {             /* main source file is not closed, do it now */
    if (!is_slice_runtime_file(inpf))
      pc_closesrc(inpf);
    inpf=NULL;
  }
  /* write the binary file (the file is already open) */
  if (!cache_restored && !(sc_asmfile || sc_listing) && errnum==0 && jmpcode==0) {
    assert(binf!=NULL);
    pc_resetasm(outf);          /* flush and loop back, for reading */
    #if !defined SC_LIGHT
      hdrsize=
    #endif
    assemble(binf,outf);        /* assembler file is now input */
  } /* if */
  if (outf!=NULL) {
    pc_closeasm(outf,!(sc_asmfile || sc_listing));
    outf=NULL;
  } /* if */
  if (binf!=NULL) {
    pc_closebin(binf,errnum!=0);
    binf=NULL;
  } /* if */
  if (!cache_restored && !(sc_asmfile || sc_listing) && errnum==0 && jmpcode==0 && get_sourcefile(1)==NULL) {
    if (warnnum==0)
      cache_save(inpfname,binfname,cache_flags_hash);
    if (pch_has_checkpoint() && !pch_is_loaded())
      pch_save_to_disk(inpfname,cache_flags_hash);
  }

  #if !defined SC_LIGHT
    if (!cache_restored && errnum==0 && strempty(errfname)) {
      int recursion;
      long stacksize=max_stacksize(&glbtab,&recursion);
      int flag_exceed=0;
      if (pc_amxlimit>0) {
        long totalsize=hdrsize+code_idx;
        if (pc_amxram==0)
          totalsize+=(glb_declared+pc_stksize)*sizeof(cell);
        if (totalsize>=pc_amxlimit)
          flag_exceed=1;
      } /* if */
      if (pc_amxram>0 && (glb_declared+pc_stksize)*sizeof(cell)>=(unsigned long)pc_amxram)
        flag_exceed=1;
      if ((sc_debug & sSYMBOLIC)!=0 || verbosity>=2 || stacksize+32>=(long)pc_stksize || flag_exceed) {
        char sbuf[64];
        unsigned long long hdr_b=(unsigned long long)hdrsize;
        unsigned long long code_b=(unsigned long long)code_idx;
        unsigned long long data_b=(unsigned long long)glb_declared*(unsigned long long)sizeof(cell);
        unsigned long long stk_b=(unsigned long long)pc_stksize*(unsigned long long)sizeof(cell);
        unsigned long long est_b=(unsigned long long)stacksize*(unsigned long long)sizeof(cell);
        pc_printf("Header size:       %14s\n", format_mem_size(hdr_b, sbuf, sizeof(sbuf)));
        pc_printf("Code size:         %14s\n", format_mem_size(code_b, sbuf, sizeof(sbuf)));
        pc_printf("Data size:         %14s\n", format_mem_size(data_b, sbuf, sizeof(sbuf)));
        pc_printf("Stack/heap size:   %14s; ", format_mem_size(stk_b, sbuf, sizeof(sbuf)));
        pc_printf("estimated max. usage");
        if (recursion)
          pc_printf(": unknown, due to recursion\n");
        else if ((pc_memflags & suSLEEP_INSTR)!=0)
          pc_printf(": unknown, due to the \"sleep\" instruction\n");
        else
          pc_printf("=%ld cells (%s)\n", stacksize, format_mem_size(est_b, sbuf, sizeof(sbuf)));
        pc_printf("Total requirements:%14s\n", format_mem_size(hdr_b+code_b+data_b+stk_b, sbuf, sizeof(sbuf)));
      } /* if */
      if (pc_size_report) {
        typedef struct {
          const char *name;
          unsigned long size;
          short usage;
        } func_size_entry;
        int fcount=0, fcap=64, fi, fj;
        func_size_entry *flist=(func_size_entry *)malloc((size_t)fcap * sizeof(func_size_entry));
        symbol *fsym;
        unsigned long opt_saved=opt_stats.peephole_bytes_saved + opt_stats.cfg_bytes_saved;
        unsigned long code_before=opt_stats.code_bytes + opt_saved;
        double save_pct=(code_before>0) ? (100.0 * (double)opt_saved / (double)code_before) : 0.0;
        char b1[64], b2[64];
        pc_printf("\n=== AMX Size & Optimization Report ===\n");
        pc_printf("Total AMX file size:   %14s (%lu bytes)%s\n",
                  format_mem_size(opt_stats.total_amx_bytes, b1, sizeof(b1)),
                  opt_stats.total_amx_bytes,
                  sc_compress ? " [compressed]" : " [uncompressed]");
        pc_printf("  Header & tables:     %14s (%lu bytes)\n",
                  format_mem_size(opt_stats.header_bytes, b1, sizeof(b1)),
                  opt_stats.header_bytes);
        pc_printf("  Code section:        %14s (%lu bytes)\n",
                  format_mem_size(opt_stats.code_bytes, b1, sizeof(b1)),
                  opt_stats.code_bytes);
        pc_printf("  Data section:        %14s (%lu bytes)\n",
                  format_mem_size(opt_stats.data_bytes, b1, sizeof(b1)),
                  opt_stats.data_bytes);
        pc_printf("  Debug info:          %14s (%lu bytes)\n",
                  format_mem_size(opt_stats.debug_bytes, b1, sizeof(b1)),
                  opt_stats.debug_bytes);
        pc_printf("Generated instructions:%14lu\n", opt_stats.instr_count);
        pc_printf("Code before opt:       %14s (%lu bytes)\n",
                  format_mem_size(code_before, b1, sizeof(b1)), code_before);
        pc_printf("Code after opt:        %14s (%lu bytes)\n",
                  format_mem_size(opt_stats.code_bytes, b2, sizeof(b2)), opt_stats.code_bytes);
        pc_printf("Optimization savings:  %14s (%lu bytes, %.2f%%)\n",
                  format_mem_size(opt_saved, b1, sizeof(b1)), opt_saved, save_pct);
        pc_printf("  Peephole matches:    %14lu (%lu bytes saved)\n",
                  opt_stats.peephole_hits, opt_stats.peephole_bytes_saved);
        if (opt_stats.cfg_bytes_saved>0)
          pc_printf("  CFG opt savings:     %14lu bytes\n", opt_stats.cfg_bytes_saved);
        pc_printf("  Dead funcs skipped:  %14lu", opt_stats.dce_funcs_removed);
        if (opt_stats.dce_cycles_removed>0)
          pc_printf(" (%lu in unreachable cycles)", opt_stats.dce_cycles_removed);
        pc_printf("\n");
        if (opt_stats.cfold_hits>0)
          pc_printf("  Const fold/prop:     %14lu\n", opt_stats.cfold_hits);
        if (opt_stats.devirt_hits>0)
          pc_printf("  OOP devirtualized:   %14lu\n", opt_stats.devirt_hits);
        if (opt_stats.own_elided>0)
          pc_printf("  Ownership elided:    %14lu\n", opt_stats.own_elided);
        if (flist!=NULL) {
          for (fsym=glbtab.next; fsym!=NULL; fsym=fsym->next) {
            if (fsym->ident==iFUNCTN && (fsym->usage & uDEFINE)!=0 &&
                (fsym->usage & uNATIVE)==0 &&
                (fsym->usage & (uREAD | uPUBLIC))!=0 &&
                fsym->codeaddr > fsym->addr) {
              if (fcount>=fcap) {
                int ncap=fcap*2;
                func_size_entry *nlist=(func_size_entry *)realloc(flist, (size_t)ncap * sizeof(func_size_entry));
                if (nlist==NULL) break;
                flist=nlist;
                fcap=ncap;
              }
              flist[fcount].name=fsym->name;
              flist[fcount].size=(unsigned long)(fsym->codeaddr - fsym->addr);
              flist[fcount].usage=fsym->usage;
              fcount++;
            }
          }
          for (fi=1; fi<fcount; fi++) {
            func_size_entry key=flist[fi];
            fj=fi-1;
            while (fj>=0 && flist[fj].size < key.size) {
              flist[fj+1]=flist[fj];
              fj--;
            }
            flist[fj+1]=key;
          }
          {
            int limit=(pc_size_report_top>0 && pc_size_report_top<fcount) ? pc_size_report_top : fcount;
            pc_printf("Function code sizes (%d emitted, showing top %d):\n", fcount, limit);
            for (fi=0; fi<limit; fi++) {
              double fpct=(opt_stats.code_bytes>0)
                          ? (100.0 * (double)flist[fi].size / (double)opt_stats.code_bytes) : 0.0;
              const char *kind=((flist[fi].usage & uPUBLIC)!=0) ? "public" :
                               (((flist[fi].usage & uSTOCK)!=0) ? "stock" : "local");
              pc_printf("  %-32s %8lu bytes (%5.1f%%) [%s]\n",
                        flist[fi].name, flist[fi].size, fpct, kind);
            }
          }
          free(flist);
        }
        pc_printf("======================================\n");
      } /* if (pc_size_report) */
      if (flag_exceed)
        error(106,pc_amxlimit+pc_amxram); /* this causes a jump back to label "cleanup" */
    } /* if */
  #endif

  if (get_sourcefile(1)!=NULL && tname!=NULL) {
    remove(tname);         /* the "input file" was in fact a temporary file */
    free(tname);
  } /* if */
  free(inpfname);
  free(litq);
  stgbuffer_cleanup();
  clearstk();
  assert(jmpcode!=0 || loctab.next==NULL);/* on normal flow, local symbols
                                           * should already have been deleted */
  delete_symbols(&loctab,0,TRUE,TRUE);    /* delete local variables if not yet
                                           * done (i.e. on a fatal error) */
  delete_symbols(&glbtab,0,TRUE,TRUE);
  line_sym=NULL;
  hashtable_term(&symbol_cache_ht);
  delete_consttable(&tagname_tab);
  delete_consttable(&libname_tab);
  delete_consttable(&sc_automaton_tab);
  delete_consttable(&sc_state_tab);
  state_deletetable();
  delete_aliastable();
  delete_pathtable();
  delete_sourcefiletable();
  delete_dbgstringtable();
  #if !defined NO_DEFINE
    delete_substtable();
  #endif
  #if !defined SC_LIGHT
    delete_docstringtable();
    free(sc_documentation);
  #endif
  delete_autolisttable();
  delete_heaplisttable();
  if (diag_is_modern_active(!strempty(errfname))) {
    diag_print_summary(errnum,warnnum,diag_now_sec()-t_compile_start,cache_get_status_str());
    retcode=(errnum!=0) ? 1 : (warnnum!=0 ? 0 : jmpcode);
  } else if (diag_is_json_active(!strempty(errfname))) {
    retcode=(errnum!=0) ? 1 : (warnnum!=0 ? 0 : jmpcode);
  } else if (errnum!=0) {
    if (strempty(errfname))
      pc_printf("\n%d Error%s.\n",errnum,(errnum>1) ? "s" : "");
    retcode=1;
  } else if (warnnum!=0){
    if (strempty(errfname))
      pc_printf("\n%d Warning%s.\n",warnnum,(warnnum>1) ? "s" : "");
    retcode=0;          /* use "0", so that MAKE and similar tools continue */
  } else {
    retcode=jmpcode;
    if (retcode==0 && verbosity>=2)
      pc_printf("\nDone.\n");
  } /* if */
  cache_stream_free(&sc_pass_stream);
  pch_shutdown();
  cache_shutdown();
  diag_shutdown();
  #if defined	__WIN32__ || defined _WIN32 || defined _Windows
    if (IsWindow(hwndFinish))
      PostMessage(hwndFinish,RegisterWindowMessage("PawnNotify"),retcode,0L);
  #endif
  #if defined FORTIFY
    Fortify_ListAllMemory();
  #endif
  return retcode;
}

#if defined __cplusplus
  extern "C"
#endif
int pc_addconstant(char *name,cell value,int tag)
{
  errorset(sFORCESET,0);        /* make sure error engine is silenced */
  sc_status=statIDLE;
  add_constant(name,value,sGLOBAL,tag);
  return 1;
}

#if defined __cplusplus
  extern "C"
#endif
int pc_addtag(char *name)
{
  cell val;
  constvalue *ptr;
  int last,tag;

  if (name==NULL) {
    /* no tagname was given, check for one */
    if (lex(&val,&name)!=tLABEL) {
      lexpush();
      return 0;         /* untagged */
    } /* if */
  } /* if */

  assert(strchr(name,':')==NULL); /* colon should already have been stripped */
  last=0;
  ptr=tagname_tab.first;
  while (ptr!=NULL) {
    tag=(int)(ptr->value & TAGMASK);
    if (strcmp(name,ptr->name)==0)
      return tag;       /* tagname is known, return its sequence number */
    tag &= (int)~FIXEDTAG;
    if (tag>last)
      last=tag;
    ptr=ptr->next;
  } /* while */

  /* tagname currently unknown, add it */
  tag=last+1;           /* guaranteed not to exist already */
  if (isupper(*name))
    tag |= (int)FIXEDTAG;
  append_constval(&tagname_tab,name,(cell)tag,0);
  return tag;
}

static int inline_counter = 0;
static symbol *sw_streq_sym = NULL;
static int sw_streq_label = 0;

static void resetglobals(void)
{
  /* reset the subset of global variables that is modified by the first pass */
  curfunc=NULL;         /* pointer to current function */
  lastst=0;             /* last executed statement type */
  nestlevel=0;          /* number of active (open) compound statements */
  rettype=0;            /* the type that a "return" expression should have */
  litidx=0;             /* index to literal table */
  stgidx=0;             /* index to the staging buffer */
  inline_counter=0;
  sw_streq_sym=NULL;
  sw_streq_label=0;
  parent_loctab=NULL;
  nested_curfunc=NULL;
  sc_labnum=0;          /* top value of (internal) labels */
  staging=0;            /* true if staging output */
  declared=0;           /* number of local cells declared */
  glb_declared=0;       /* number of global cells declared */
  code_idx=0;           /* number of bytes with generated code */
  ntv_funcid=0;         /* incremental number of native function */
  curseg=0;             /* 1 if currently parsing CODE, 2 if parsing DATA */
  freading=FALSE;       /* no input file ready yet */
  fline=0;              /* the line number in the current file */
  fnumber=0;            /* the file number in the file table (debugging) */
  fcurrent=0;           /* current file being processed (debugging) */
  sc_intest=FALSE;      /* true if inside a test */
  pc_sideeffect=0;      /* true if an expression causes a side-effect */
  stmtindent=0;         /* current indent of the statement */
  indent_nowarn=FALSE;  /* do not skip warning "217 loose indentation" */
  sc_allowtags=TRUE;    /* allow/detect tagnames */
  sc_status=statIDLE;
  sc_allowproccall=FALSE;
  pc_addlibtable=TRUE;  /* by default, add a "library table" to the output file */
  sc_alignnext=FALSE;
  pc_docexpr=FALSE;
  pc_deprecate=NULL;
  sc_curstates=0;
  pc_memflags=0;
  pc_naked=FALSE;
  emit_flags=0;
  emit_stgbuf_idx=-1;
}

static void initglobals(void)
{
  resetglobals();

  sc_asmfile=FALSE;      /* do not create .ASM file */
  sc_listing=FALSE;      /* do not create .LST file */
  skipinput=0;           /* number of lines to skip from the first input file */
  sc_ctrlchar=CTRL_CHAR; /* the escape character */
  litmax=sDEF_LITMAX;    /* current size of the literal table */
  errnum=0;              /* number of errors */
  warnnum=0;             /* number of warnings */
  optproccall=TRUE;      /* support "procedure call" */
  verbosity=1;           /* verbosity level, no copyright banner */
  sc_debug=sCHKBOUNDS;   /* by default: bounds checking+assertions */
  pc_optimize=sOPTIMIZE_NOMACRO;
  sc_packstr=FALSE;      /* strings are unpacked by default */
  #if AMX_COMPACTMARGIN > 2
    sc_compress=TRUE;    /* compress output bytecodes */
  #else
    sc_compress=FALSE;
  #endif
  sc_needsemicolon=FALSE;   /* semicolon required to terminate expressions? */
  sc_dataalign=sizeof(cell);
  pc_stksize=sDEF_AMXSTACK; /* default stack size */
  pc_amxlimit=0;         /* no limit on size of the abstract machine */
  pc_amxram=0;           /* no limit on data size of the abstract machine */
  sc_tabsize=8;          /* assume a TAB is 8 spaces */
  sc_rationaltag=0;      /* assume no support for rational numbers */
  rational_digits=0;     /* number of fractional digits */

  outfname[0]='\0';      /* output file name */
  errfname[0]='\0';      /* error file name */
  inpf=NULL;             /* file read from */
  inpfname=NULL;         /* pointer to name of the file currently read from */
  outf=NULL;             /* file written to */
  litq=NULL;             /* the literal queue */
  glbtab.next=NULL;      /* clear global variables/constants table */
  loctab.next=NULL;      /*   "   local      "    /    "       "   */
  hashtable_init(&symbol_cache_ht, sizeof(symbol *),(16384/3*2),NULL); /* 16384 slots */
  tagname_tab.first=tagname_tab.last=NULL; /* tagname table */
  libname_tab.first=libname_tab.last=NULL; /* library table (#pragma library "..." syntax) */

  pline[0]='\0';         /* the line read from the input file */
  lptr=NULL;             /* points to the current position in "pline" */
  curlibrary=NULL;       /* current library */
  inpf_org=NULL;         /* main source file */

  wqptr=wq;              /* initialize while queue pointer */

#if !defined SC_LIGHT
  sc_documentation=NULL;
  sc_makereport=FALSE;   /* do not generate a cross-reference report */
#endif
}

static char *get_extension(char *filename)
{
  char *ptr;

  assert(filename!=NULL);
  ptr=strrchr(filename,'.');
  if (ptr!=NULL) {
    /* ignore extension on a directory or at the start of the filename */
    if (strchr(ptr,DIRSEP_CHAR)!=NULL || ptr==filename || *(ptr-1)==DIRSEP_CHAR)
      ptr=NULL;
  } /* if */
  return ptr;
}

/* set_extension
 * Set the default extension, or force an extension. To erase the
 * extension of a filename, set "extension" to an empty string.
 */
SC_FUNC void set_extension(char *filename,char *extension,int force)
{
  char *ptr;

  assert(extension!=NULL && (*extension=='\0' || *extension=='.'));
  assert(filename!=NULL);
  ptr=get_extension(filename);
  if (force && ptr!=NULL)
    *ptr='\0';          /* set zero terminator at the position of the period */
  if (force || ptr==NULL)
    strcat(filename,extension);
}

static const char *option_value(const char *optptr)
{
  return (*(optptr+1)=='=' || *(optptr+1)==':') ? optptr+2 : optptr+1;
}

static int toggle_option(const char *optptr, int option)
{
  switch (*option_value(optptr)) {
  case '\0':
    option=TRUE;
    break;
  case '-':
    option=FALSE;
    break;
  case '+':
    option=TRUE;
    break;
  default:
    about();
  } /* switch */
  return option;
}

/* Parsing command line options is indirectly recursive: parseoptions()
 * calls parserespf() to handle options in a a response file and
 * parserespf() calls parseoptions() at its turn after having created
 * an "option list" from the contents of the file.
 */
static void parserespf(char *filename,char *oname,char *ename,char *pname,
                       char *rname, char *codepage);

static void parseoptions(int argc,char **argv,char *oname,char *ename,char *pname,
                         char *rname, char *codepage)
{
  char str[_MAX_PATH],*name;
  const char *ptr;
  int arg,i,isoption;

  for (arg=1; arg<argc; arg++) {
    #if DIRSEP_CHAR=='/'
      isoption= argv[arg][0]=='-';
    #else
      isoption= argv[arg][0]=='/' || argv[arg][0]=='-';
    #endif
    if (argv[arg][0]=='-' && argv[arg][1]=='-') {
      const char *opt=&argv[arg][2];
      if (strncmp(opt,"cache=",6)==0) {
        const char *m=opt+6;
        if (strcmp(m,"off")==0)
          cache_configure(CACHE_OFF,NULL,0);
        else if (strcmp(m,"mem")==0)
          cache_configure(CACHE_MEM,NULL,0);
        else if (strcmp(m,"auto")==0)
          cache_configure(CACHE_AUTO,NULL,0);
        else if (strcmp(m,"disk")==0)
          cache_configure(CACHE_DISK,NULL,0);
        else
          about();
      } else if (strncmp(opt,"cache-dir=",10)==0) {
        cache_configure(cache_get_mode(),opt+10,0);
      } else if (strcmp(opt,"cache-stats")==0) {
        cache_configure(cache_get_mode(),NULL,1);
      } else if (strncmp(opt,"diag=",5)==0) {
        const char *d=opt+5;
        if (strcmp(d,"auto")==0)
          sc_diag_mode=DIAG_MODE_AUTO;
        else if (strcmp(d,"modern")==0)
          sc_diag_mode=DIAG_MODE_MODERN;
        else if (strcmp(d,"legacy")==0)
          sc_diag_mode=DIAG_MODE_LEGACY;
        else if (strcmp(d,"json")==0)
          sc_diag_mode=DIAG_MODE_JSON;
        else
          about();
      } else if (strncmp(opt,"color=",6)==0) {
        const char *c=opt+6;
        if (strcmp(c,"auto")==0)
          sc_color_mode=COLOR_AUTO;
        else if (strcmp(c,"always")==0)
          sc_color_mode=COLOR_ALWAYS;
        else if (strcmp(c,"never")==0)
          sc_color_mode=COLOR_NEVER;
        else
          about();
      } else if (strcmp(opt,"size-report")==0) {
        pc_size_report=TRUE;
        pc_size_report_top=15;
      } else if (strncmp(opt,"size-report=",12)==0) {
        const char *v=opt+12;
        pc_size_report=TRUE;
        if (strcmp(v,"all")==0)
          pc_size_report_top=0;
        else {
          int n=atoi(v);
          pc_size_report_top=(n>=0) ? n : 15;
        }
      } else if (strncmp(opt,"target=",7)==0) {
        const char *tgt=opt+7;
        if (strcmp(tgt,"samp")==0) {
          pc_namemax=31;
          pc_vm_native=FALSE;
        } else if (strcmp(tgt,"omp")==0 || strcmp(tgt,"openmp")==0) {
          pc_namemax=sNAMEMAX;
          pc_vm_native=FALSE;
        } else if (strcmp(tgt,"vm")==0) {
          pc_namemax=sNAMEMAX;
          pc_vm_native=TRUE;
        } else {
          about();
        }
      } else {
        about();
      }
      continue;
    }
    if (isoption) {
      ptr=&argv[arg][1];
      switch (*ptr) {
      case 'A':
        i=atoi(option_value(ptr));
        if ((i % sizeof(cell))==0)
          sc_dataalign=i;
        else
          about();
        break;
      case 'a':
        if (*(ptr+1)!='\0')
          about();
        sc_asmfile=TRUE;        /* skip last pass of making binary file */
        if (verbosity>1)
          verbosity=1;
        break;
      case 'C':
        #if AMX_COMPACTMARGIN > 2
          sc_compress=toggle_option(ptr,sc_compress);
        #else
          about();
        #endif
        break;
      case 'c':
        strlcpy(codepage,option_value(ptr),MAXCODEPAGE);  /* set name of codepage */
        break;
      case 'D':                 /* set active directory */
        ptr=option_value(ptr);
#if defined dos_setdrive
        if (ptr[1]==':')
          dos_setdrive(toupper(*ptr)-'A'+1);    /* set active drive */
#endif
        if (chdir(ptr)==-1)
          ; /* silently ignore chdir() errors */
        break;
      case 'd': {
        int debug;
        switch (*option_value(ptr)) {
        case '0':
          sc_debug=0;
          break;
        case '1':
          sc_debug=sCHKBOUNDS;  /* assertions and bounds checking */
          break;
        case '2':
          sc_debug=sCHKBOUNDS | sSYMBOLIC;  /* also symbolic info */
          break;
        case '3':
          sc_debug=sCHKBOUNDS | sSYMBOLIC;
          pc_optimize=sOPTIMIZE_NONE;
          /* also avoid peephole optimization */
          break;
        default:
          about();
        } /* switch */
        debug=0;
        if ((sc_debug & (sCHKBOUNDS | sSYMBOLIC))==(sCHKBOUNDS | sSYMBOLIC))
          debug=2;
        else if ((sc_debug & sCHKBOUNDS)==sCHKBOUNDS)
          debug=1;
        add_builtin_constant("debug",debug,sGLOBAL,0);
        break;
      } /* case */
      case 'e':
        if (ename)
          strlcpy(ename,option_value(ptr),_MAX_PATH); /* set name of error file */
        break;
#if defined	__WIN32__ || defined _WIN32 || defined _Windows
      case 'H':
        hwndFinish=(HWND)atoi(option_value(ptr));
        if (!IsWindow(hwndFinish))
          hwndFinish=(HWND)0;
        break;
#endif
      case 'i':
        strlcpy(str,option_value(ptr),sizeof str);  /* set name of include directory */
        i=strlen(str);
        if (i>0) {
          if (str[i-1]!=DIRSEP_CHAR) {
            str[i]=DIRSEP_CHAR;
            str[i+1]='\0';
          } /* if */
          insert_path(str);
        } /* if */
        break;
      case 'l':
        if (*(ptr+1)!='\0')
          about();
        sc_listing=TRUE;        /* skip second pass & code generation */
        break;
      case 'N':
        i=atoi(option_value(ptr));
        if (i>=sEXPMAX && i<=sNAMEMAX)
          pc_namemax=i;
        else
          about();
        break;
      case 'o':
        if (oname)
          strlcpy(oname,option_value(ptr),_MAX_PATH); /* set name of (binary) output file */
        break;
      case 'O': {
        const char *ov=option_value(ptr);
        if (*ov=='s' || *ov=='S') {
          pc_opt_size=TRUE;
          pc_optimize=sOPTIMIZE_DEFAULT;
          sc_debug &= ~sSYMBOLIC;
          #if AMX_COMPACTMARGIN > 2
            sc_compress=TRUE;
          #endif
        } else {
          pc_opt_size=FALSE;
          pc_optimize=*ov - '0';
          if (pc_optimize<sOPTIMIZE_NONE || pc_optimize>=sOPTIMIZE_NUMBER)
            about();
        }
        break;
      }
      case 'p':
        if (pname)
          strlcpy(pname,option_value(ptr),_MAX_PATH); /* set name of implicit include file */
        break;
      case 'R':
        pc_recursion=toggle_option(ptr,pc_recursion);
        break;
#if !defined SC_LIGHT
      case 'r':
        if (!rname)
          break;
        strlcpy(rname,option_value(ptr),_MAX_PATH); /* set name of report file */
        sc_makereport=TRUE;
        if (!strempty(rname)) {
          set_extension(rname,".xml",FALSE);
        } else if ((name=get_sourcefile(0))!=NULL) {
          assert(strempty(rname));
          assert(strlen(name)<_MAX_PATH);
          if ((ptr=strrchr(name,DIRSEP_CHAR))!=NULL)
            ptr++;          /* strip path */
          else
            ptr=name;
          assert(strlen(ptr)<_MAX_PATH);
          strcpy(rname,ptr);
          set_extension(rname,".xml",TRUE);
        } /* if */
        break;
#endif
      case 'S':
        i=atoi(option_value(ptr));
        if (i>32)
          pc_stksize=(cell)i;   /* stack size has minimum size */
        else
          about();
        break;
      case 's':
        skipinput=atoi(option_value(ptr));
        break;
      case 't':
        i=atoi(option_value(ptr));
        if (i>0)
          sc_tabsize=i;
        else
          about();
        break;
      case 'v':
        verbosity= isdigit(*option_value(ptr)) ? atoi(option_value(ptr)) : 2;
        if (sc_asmfile && verbosity>1)
          verbosity=1;
        break;
      case 'E':
        switch (*option_value(ptr)) {
        case '+':
          pc_seterrorwarnings(1);
          break;
        case '-':
          pc_seterrorwarnings(0);
          break;
        default:
          pc_seterrorwarnings(2);
          break;
        }
        break;
      case 'w':
        if (*(ptr+1)=='\0' && arg+1<argc && isdigit((unsigned char)argv[arg+1][0])) {
          ptr=argv[++arg];
          i=(int)strtol(ptr,(char **)&ptr,10);
        } else {
          i=(int)strtol(option_value(ptr),(char **)&ptr,10);
        }
        if (*ptr=='-')
          pc_enablewarning(i,0);
        else if (*ptr=='+')
          pc_enablewarning(i,1);
        else if (*ptr=='\0')
          pc_enablewarning(i,2);
        break;
      case 'X':
        if (*(ptr+1)=='D') {
          i=atoi(option_value(ptr+1));
          if (i>64)
            pc_amxram=(cell)i;  /* abstract machine data/stack has minimum size */
          else
            about();
        } else {
          i=atoi(option_value(ptr));
          if (i>64)
            pc_amxlimit=(cell)i;/* abstract machine has minimum size */
          else
            about();
        } /* if */
        break;
      case 'V':
        pc_vm_native=toggle_option(ptr,pc_vm_native);
        break;
      case 'Z': {
        symbol *sym;
        pc_compat=toggle_option(ptr,pc_compat);
        sym=findconst("__compat",NULL);
        if (sym!=NULL) {
          assert(sym!=NULL);
          sym->addr=pc_compat;
        } /* if */
        break;
      } /* case */
      case '\\':                /* use \ instead for escape characters */
        sc_ctrlchar='\\';
        break;
      case '^':                 /* use ^ instead for escape characters */
        sc_ctrlchar='^';
        break;
      case ';':
        sc_needsemicolon=toggle_option(ptr,sc_needsemicolon);
        break;
      case '(':
        optproccall=!toggle_option(ptr,!optproccall);
        break;
      default:                  /* wrong option */
        about();
      } /* switch */
    } else if (argv[arg][0]=='@') {
      #if !defined SC_LIGHT
        parserespf(&argv[arg][1],oname,ename,pname,rname,codepage);
      #endif
    } else if ((ptr=strchr(argv[arg],'='))!=NULL) {
      i=(int)(ptr-argv[arg]);
      if (i>pc_namemax) {
        i=pc_namemax;
        error(200,argv[arg],pc_namemax);  /* symbol too long, truncated to pc_namemax chars */
      } /* if */
      strlcpy(str,argv[arg],i+1);       /* str holds symbol name */
      i=atoi(ptr+1);
      add_builtin_constant(str,i,sGLOBAL,0);
    } else if (oname) {
      strlcpy(str,argv[arg],sizeof(str)-2); /* -2 because default extension is ".p" */
      set_extension(str,".p",FALSE);
      insert_sourcefile(str);
      /* The output name is the first input name with a different extension,
       * but it is stored in a different directory
       */
      if (strempty(oname)) {
        if ((ptr=strrchr(str,DIRSEP_CHAR))!=NULL)
          ptr++;          /* strip path */
        else
          ptr=str;
        assert(strlen(ptr)<_MAX_PATH);
        strcpy(oname,ptr);
      } /* if */
      set_extension(oname,".asm",TRUE);
#if !defined SC_LIGHT
      if (sc_makereport && strempty(rname)) {
        if ((ptr=strrchr(str,DIRSEP_CHAR))!=NULL)
          ptr++;          /* strip path */
        else
          ptr=str;
        assert(strlen(ptr)<_MAX_PATH);
        strcpy(rname,ptr);
        set_extension(rname,".xml",TRUE);
      } /* if */
#endif
    } /* if */
  } /* for */
}

void parsesingleoption(char *argv)
{
  /* argv[0] is the program, which we don't need here */
  char *args[2] = { 0, argv };
  char codepage[MAXCODEPAGE+1] = { 0 };
  codepage[0] = '\0';
  parseoptions(2, args, NULL, NULL, NULL, NULL, codepage);
  /* need explicit support for codepages */
  if (codepage[0] && !cp_set(codepage))
    error(108);         /* codepage mapping file not found */
}

#if !defined SC_LIGHT
static void parserespf(char *filename,char *oname,char *ename,char *pname,
                       char *rname,char *codepage)
{
#define MAX_OPTIONS     100
  FILE *fp;
  char *string, *ptr, **argv;
  int argc;
  long size;

  if ((fp=fopen(filename,"rb"))==NULL)
    error(100,filename);        /* error reading input file */
  /* load the complete file into memory */
  fseek(fp,0L,SEEK_END);
  size=ftell(fp);
  fseek(fp,0L,SEEK_SET);
  assert(size<INT_MAX);
  if ((string=(char *)malloc((int)size+1))==NULL)
    error(103);                 /* insufficient memory */
  /* fill with zeros; in MS-DOS, fread() may collapse CR/LF pairs to
   * a single '\n', so the string size may be smaller than the file
   * size. */
  memset(string,0,(int)size+1);
  if (fread(string,1,(int)size,fp)<(size_t)size)
    error(100,filename);        /* error reading input file */
  fclose(fp);
  /* allocate table for option pointers */
  if ((argv=(char **)malloc(MAX_OPTIONS*sizeof(char*)))==NULL)
    error(103);                 /* insufficient memory */
  /* fill the options table */
  ptr=strtok(string," \t\r\n");
  for (argc=1; argc<MAX_OPTIONS && ptr!=NULL; argc++) {
    /* note: the routine skips argv[0], for compatibility with main() */
    argv[argc]=ptr;
    ptr=strtok(NULL," \t\r\n");
  } /* for */
  if (ptr!=NULL)
    error(102,"option table");   /* table overflow */
  /* parse the option table */
  parseoptions(argc,argv,oname,ename,pname,rname,codepage);
  /* free allocated memory */
  free(argv);
  free(string);
}
#endif

static void setopt(int argc,char **argv,char *oname,char *ename,char *pname,
                   char *rname,char *codepage)
{
  delete_sourcefiletable(); /* make sure it is empty */
  *oname='\0';
  *ename='\0';
  *pname='\0';
  *rname='\0';
  *codepage='\0';
  strcpy(pname,sDEF_PREFIX);

  #if 0 /* needed to test with BoundsChecker for DOS (it does not pass
         * through arguments) */
    insert_sourcefile("test.p");
    strcpy(oname,"test.asm");
  #endif

  #if !defined SC_LIGHT
    /* first parse a "config" file with default options */
    if (argv[0]!=NULL) {
      char cfgfile[_MAX_PATH];
      char *ext;
      strcpy(cfgfile,argv[0]);
      if ((ext=strrchr(cfgfile,DIRSEP_CHAR))!=NULL) {
        *(ext+1)='\0';          /* strip the program filename */
        strcat(cfgfile,"pawn.cfg");
      } else {
        strcpy(cfgfile,"pawn.cfg");
      } /* if */
      if (access(cfgfile,4)==0)
        parserespf(cfgfile,oname,ename,pname,rname,codepage);
    } /* if */
  #endif
  parseoptions(argc,argv,oname,ename,pname,rname,codepage);
  if (get_sourcefile(0)==NULL)
    about();
}

#if defined __BORLANDC__ || defined __WATCOMC__
  #pragma argsused
#endif
static void setconfig(char *root)
{
  #if defined macintosh
    insert_path(":include:");
  #else
    char path[_MAX_PATH];
    char *ptr,*base;
    int len;

    /* add the default "include" directory */
    #if defined __WIN32__ || defined _WIN32
      GetModuleFileName(NULL,path,_MAX_PATH);
    #elif defined LINUX || defined __FreeBSD__ || defined __OpenBSD__
      /* see www.autopackage.org for the BinReloc module */
      br_init_lib(NULL);
      ptr=br_find_exe("/opt/Pawn/bin/pawncc");
      strlcpy(path,ptr,sizeof path);
      free(ptr);
    #else
      if (root!=NULL)
        strlcpy(path,root,sizeof path); /* path + filename (hopefully) */
    #endif
    #if defined __MSDOS__
      /* strip the options (appended to the path + filename) */
      if ((ptr=strpbrk(path," \t/"))!=NULL)
        *ptr='\0';
    #endif
    /* terminate just behind last \ or : */
    if ((ptr=strrchr(path,DIRSEP_CHAR))!=NULL || (ptr=strchr(path,':'))!=NULL) {
      /* If there is no "\" or ":", the string probably does not contain the
       * path; so we just don't add it to the list in that case
       */
      *(ptr+1)='\0';
      base=ptr;
      strcat(path,"include");
      len=strlen(path);
      path[len]=DIRSEP_CHAR;
      path[len+1]='\0';
      /* see if it exists */
      if (access(path,0)!=0 && *base==DIRSEP_CHAR) {
        /* There is no "include" directory below the directory where the compiler
         * is found. This typically means that the compiler is in a "bin" sub-directory
         * and the "include" is below the *parent*. So find the parent...
         */
        *base='\0';
        if ((ptr=strrchr(path,DIRSEP_CHAR))!=NULL) {
          *(ptr+1)='\0';
          strcat(path,"include");
          len=strlen(path);
          path[len]=DIRSEP_CHAR;
          path[len+1]='\0';
        } else {
          *base=DIRSEP_CHAR;
        } /* if */
      } /* if */
      insert_path(path);
      /* same for the codepage root */
      #if !defined NO_CODEPAGE
        if (ptr!=NULL)
          *ptr='\0';
        if (!cp_path(path,"codepage"))
          error(109,path);        /* codepage path */
      #endif
      /* also copy the root path (for the XML documentation) */
      #if !defined SC_LIGHT
        if (ptr!=NULL)
          *ptr='\0';
        strcpy(sc_rootpath,path);
      #endif
    } /* if */
  #endif /* macintosh */
}

static void setcaption(void)
{
  pc_printf("Pawn compiler " VERSION_STR "\t \t \tCopyright (c) 1997-2006, ITB CompuPhase\n\n");
}

static void about(void)
{
  if (strempty(errfname)) {
    setcaption();
    pc_printf("Usage:   pawncc <filename> [filename...] [options]\n\n");
    pc_printf("Options:\n");
    pc_printf("         -A<num>  alignment in bytes of the data segment and the stack\n");
    pc_printf("         -a       output assembler code\n");
#if AMX_COMPACTMARGIN > 2
    pc_printf("         -C[+/-]  compact encoding for output file (default=%c)\n", sc_compress ? '+' : '-');
#endif
    pc_printf("         -c<name> codepage name or number; e.g. 1252 for Windows Latin-1\n");
    pc_printf("         -Dpath   active directory path\n");
    pc_printf("         -d<num>  debugging level (default=-d%d)\n",sc_debug);
    pc_printf("             0    no symbolic information, no run-time checks\n");
    pc_printf("             1    run-time checks, no symbolic information\n");
    pc_printf("             2    full debug information and dynamic checking\n");
    pc_printf("             3    same as -d2, but implies -O0\n");
    pc_printf("         -e<name> set name of error file (quiet compile)\n");
#if defined	__WIN32__ || defined _WIN32 || defined _Windows
    pc_printf("         -H<hwnd> window handle to send a notification message on finish\n");
#endif
    pc_printf("         -i<name> path for include files\n");
    pc_printf("         -l       create list file (preprocess only)\n");
    pc_printf("         -N<num>  maximum symbol/AMX nametable length (%d..%d, default=%d; use -N31 for SA-MP 0.3.7)\n", sEXPMAX, sNAMEMAX, pc_namemax);
    pc_printf("         -o<name> set base name of (P-code) output file\n");
    pc_printf("         -O<num>  optimization level (default=-O%d)\n",pc_optimize);
    pc_printf("             0    no optimization\n");
    pc_printf("             1    JIT-compatible optimizations only\n");
    pc_printf("             2    full optimizations\n");
    pc_printf("             s    optimize for smallest AMX size (compact encoding, no debug symbols)\n");
    pc_printf("         -p<name> set name of \"prefix\" file\n");
    pc_printf("         -R[+/-]  add detailed recursion report with call chains (default=%c)\n",pc_recursion ? '+' : '-');
#if !defined SC_LIGHT
    pc_printf("         -r[name] write cross reference report to console or to specified file\n");
#endif
    pc_printf("         -S<num>  stack/heap size in cells (default=%d)\n",(int)pc_stksize);
    pc_printf("         -s<num>  skip lines from the input file\n");
    pc_printf("         -t<num>  TAB indent size (in character positions, default=%d)\n",sc_tabsize);
    pc_printf("         -v<num>  verbosity level; 0=quiet, 1=normal, 2=verbose (default=%d)\n",verbosity);
    pc_printf("         -w<num>  disable a specific warning by its number\n");
    pc_printf("         -X<num>  abstract machine size limit in bytes\n");
    pc_printf("         -XD<num> abstract machine data/stack size limit in bytes\n");
    pc_printf("         --size-report[=N|all] print AMX size and optimization statistics\n");
    pc_printf("         --target=<samp|omp|vm> preset target (samp=-N31 -V-, omp=-N63 -V-, vm=-N63 -V+)\n");
    pc_printf("         -V[+/-]  use VM-native C runtime for amxrun/pawnruns (default=%c)\n", pc_vm_native ? '+' : '-');
    pc_printf("         -Z[+/-]  run in compatibility mode (default=%c)\n",pc_compat ? '+' : '-');
    pc_printf("         -E[+/-]  turn warnings in to errors\n");
    pc_printf("         -\\       use '\\' for escape characters\n");
    pc_printf("         -^       use '^' for escape characters\n");
    pc_printf("         -;[+/-]  require a semicolon to end each statement (default=%c)\n", sc_needsemicolon ? '+' : '-');
    pc_printf("         -([+/-]  require parantheses for function invocation (default=%c)\n", optproccall ? '-' : '+');
    pc_printf("         sym=val  define constant \"sym\" with value \"val\"\n");
    pc_printf("         sym=     define constant \"sym\" with value 0\n");
#if defined	__WIN32__ || defined _WIN32 || defined _Windows || defined __MSDOS__
    pc_printf("\nOptions may start with a dash or a slash; the options \"-d0\" and \"/d0\" are\n");
    pc_printf("equivalent.\n");
#endif
    pc_printf("\nOptions with a value may optionally separate the value from the option letter\n");
    pc_printf("with a colon (\":\") or an equal sign (\"=\"). That is, the options \"-d0\", \"-d=0\"\n");
    pc_printf("and \"-d:0\" are all equivalent.\n");
  } /* if */
  longjmp(errbuf,3);        /* user abort */
}

static void setconstants(void)
{
  int debug;

  assert(sc_status==statIDLE);
  append_constval(&tagname_tab,"_",0,0);/* "untagged" */
  append_constval(&tagname_tab,"bool",1,0);

  add_builtin_constant("true",1,sGLOBAL,1);     /* boolean flags */
  add_builtin_constant("false",0,sGLOBAL,1);
  add_builtin_constant("EOS",0,sGLOBAL,0);      /* End Of String, or '\0' */
  #if PAWN_CELL_SIZE==16
  add_builtin_constant("cellbits",16,sGLOBAL,0);
    #if defined _I16_MAX
      add_builtin_constant("cellmax",_I16_MAX,sGLOBAL,0);
      add_builtin_constant("cellmin",_I16_MIN,sGLOBAL,0);
    #else
      add_builtin_constant("cellmax",SHRT_MAX,sGLOBAL,0);
      add_builtin_constant("cellmin",SHRT_MIN,sGLOBAL,0);
    #endif
  #elif PAWN_CELL_SIZE==32
    add_builtin_constant("cellbits",32,sGLOBAL,0);
    #if defined _I32_MAX
      add_builtin_constant("cellmax",_I32_MAX,sGLOBAL,0);
      add_builtin_constant("cellmin",_I32_MIN,sGLOBAL,0);
    #else
      add_builtin_constant("cellmax",INT_MAX,sGLOBAL,0);
      add_builtin_constant("cellmin",INT_MIN,sGLOBAL,0);
    #endif
  #elif PAWN_CELL_SIZE==64
    #if !defined _I64_MIN
      #define _I64_MIN  (-9223372036854775807ULL - 1)
      #define _I64_MAX    9223372036854775807ULL
    #endif
    add_builtin_constant("cellbits",64,sGLOBAL,0);
    add_builtin_constant("cellmax",_I64_MAX,sGLOBAL,0);
    add_builtin_constant("cellmin",_I64_MIN,sGLOBAL,0);
  #else
    #error Unsupported cell size
  #endif
  add_builtin_constant("charbits",sCHARBITS,sGLOBAL,0);
  add_builtin_constant("charmin",0,sGLOBAL,0);
  add_builtin_constant("charmax",~((ucell)-1 << sCHARBITS) - 1,sGLOBAL,0);
  add_builtin_constant("ucharmax",(1 << (sizeof(cell)-1)*8)-1,sGLOBAL,0);

  add_builtin_constant("__Pawn",VERSION_INT,sGLOBAL,0);
  add_builtin_constant("__PawnBuild",VERSION_BUILD,sGLOBAL,0);
  line_sym=add_builtin_constant("__line",0,sGLOBAL,0);
  add_builtin_constant("__compat",pc_compat,sGLOBAL,0);

  debug=0;
  if ((sc_debug & (sCHKBOUNDS | sSYMBOLIC))==(sCHKBOUNDS | sSYMBOLIC))
    debug=2;
  else if ((sc_debug & sCHKBOUNDS)==sCHKBOUNDS)
    debug=1;
  add_builtin_constant("debug",debug,sGLOBAL,0);

  append_constval(&sc_automaton_tab,"",0,0);    /* anonymous automaton */
}

static void setstringconstants()
{
  time_t now;
  char timebuf[sizeof("11:22:33")];
  char datebuf[sizeof("10 Jan 2017")];

  assert(sc_status!=statIDLE);
  add_builtin_string_constant("__file","",sGLOBAL);

  now = time(NULL);
  strftime(timebuf,sizeof(timebuf),"%H:%M:%S",localtime(&now));
  add_builtin_string_constant("__time",timebuf,sGLOBAL);
  strftime(datebuf,sizeof(datebuf),"%d %b %Y",localtime(&now));
  add_builtin_string_constant("__date",datebuf,sGLOBAL);
}

static int getclassspec(int initialtok,int *fpublic,int *fstatic,int *fstock,int *fconst)
{
  int tok,err;
  cell val;
  char *str;

  assert(fconst!=NULL);
  assert(fstock!=NULL);
  assert(fstatic!=NULL);
  assert(fpublic!=NULL);
  *fconst=FALSE;
  *fstock=FALSE;
  *fstatic=FALSE;
  *fpublic=FALSE;
  switch (initialtok) {
  case tCONST:
    *fconst=TRUE;
    break;
  case tSTOCK:
    *fstock=TRUE;
    break;
  case tSTATIC:
    *fstatic=TRUE;
    break;
  case tPUBLIC:
    *fpublic=TRUE;
    break;
  } /* switch */

  err=0;
  do {
    tok=lex(&val,&str);  /* read in (new) token */
    switch (tok) {
    case tCONST:
      if (*fconst)
        err=42;          /* invalid combination of class specifiers */
      *fconst=TRUE;
      break;
    case tSTOCK:
      if (*fstock)
        err=42;          /* invalid combination of class specifiers */
      *fstock=TRUE;
      break;
    case tSTATIC:
      if (*fstatic)
        err=42;          /* invalid combination of class specifiers */
      *fstatic=TRUE;
      break;
    case tPUBLIC:
      if (*fpublic)
        err=42;          /* invalid combination of class specifiers */
      *fpublic=TRUE;
      break;
    default:
      lexpush();
      tok=0;             /* force break out of loop */
    } /* switch */
  } while (tok && err==0);

  /* extra checks */
  if (*fstatic && *fpublic) {
    err=42;              /* invalid combination of class specifiers */
    *fstatic=*fpublic=FALSE;
  } /* if */

  if (err)
    error(err);
  return err==0;
}

/*  parse       - process all input text
 *
 *  At this level, only static declarations and function definitions are legal.
 */
static void parse(void)
{
  int tok,fconst,fstock,fstatic,fpublic;
  cell val;
  char *str;

  while (freading){
    /* first try whether a declaration possibly is native or public */
    tok=lex(&val,&str);  /* read in (new) token */
    switch (tok) {
    case 0:
      /* ignore zero's */
      break;
    case t__INLINE:
      error(10);              /* illegal function or declaration */
      lexclr(TRUE);           /* drop the rest of the line */
      litidx=0;               /* drop the literal queue too */
      break;
    case t__EMIT:
      emit_flags |= efGLOBAL;
      lex(&val,&str);
      emit_parse_line();
      needtoken(';');
      emit_flags &= ~efGLOBAL;
      break;
    case tNEW:
      if (getclassspec(tok,&fpublic,&fstatic,&fstock,&fconst))
        declglb(NULL,0,fpublic,fstatic,fstock,fconst);
      break;
    case tSTATIC:
      if (matchtoken(tENUM)) {
        decl_enum(sGLOBAL,TRUE);
      } else {
        /* This can be a static function or a static global variable; we know
         * which of the two as soon as we have parsed up to the point where an
         * opening paranthesis of a function would be expected. To back out after
         * deciding it was a declaration of a static variable after all, we have
         * to store the symbol name and tag.
         */
        if (getclassspec(tok,&fpublic,&fstatic,&fstock,&fconst)) {
          assert(!fpublic);
          declfuncvar(fpublic,fstatic,fstock,fconst);
        } /* if */
      } /* if */
      break;
    case tCONST:
      decl_const(sGLOBAL);
      break;
    case tENUM:
      decl_enum(sGLOBAL,matchtoken(tSTATIC));
      break;
    case tPUBLIC:
      /* This can be a public function or a public variable; see the comment
       * above (for static functions/variables) for details.
       */
      if (sc_namespace[0]!='\0') {
        error(42);              /* invalid combination of class specifiers */
        lexclr(TRUE);
        litidx=0;
        break;
      } /* if */
      if (getclassspec(tok,&fpublic,&fstatic,&fstock,&fconst)) {
        assert(!fstatic);
        declfuncvar(fpublic,fstatic,fstock,fconst);
      } /* if */
      break;
    case tSTOCK:
      /* This can be a stock function or a stock *global*) variable; see the
       * comment above (for static functions/variables) for details.
       */
      if (getclassspec(tok,&fpublic,&fstatic,&fstock,&fconst)) {
        assert(fstock);
        declfuncvar(fpublic,fstatic,fstock,fconst);
      } /* if */
      break;
    case tSYMBOL:
      if (strcmp(str,"class")==0) {
        if (!matchtoken('(')) {
          decl_class(FALSE);
          break;
        }
        lexpush();
      } else if (strcmp(str,"interface")==0) {
        if (!matchtoken('(')) {
          decl_class(TRUE);
          break;
        }
        lexpush();
      } else if (strcmp(str,"async")==0) {
        if (!matchtoken('(')) {
          sc_pending_async=TRUE;
          break;
        }
        lexpush();
      }
      /* fallthrough */
    case tLABEL:
    case tOPERATOR:
    case '[':
      lexpush();
      if (!newfunc(NULL,-1,FALSE,FALSE,FALSE)) {
        error(10);              /* illegal function or declaration */
        lexclr(TRUE);           /* drop the rest of the line */
        litidx=0;               /* drop the literal queue too */
      } /* if */
      break;
    case tNATIVE:
      if (sc_namespace[0]!='\0') {
        error(42);              /* invalid combination of class specifiers */
        lexclr(TRUE);
        litidx=0;
        break;
      } /* if */
      funcstub(TRUE);           /* create a dummy function */
      break;
    case tFORWARD:
      funcstub(FALSE);
      break;
    case tNAMESPACE:
      if (sc_namespace_depth>=sMAX_NS_DEPTH) {
        error(103);             /* nesting too deep */
        lexclr(TRUE);
        break;
      } /* if */
      sc_namespace_lens[sc_namespace_depth++]=(int)strlen(sc_namespace);
      do {
        if (lex(&val,&str)!=tSYMBOL) {
          error(20,str);
          break;
        } /* if */
        if (sc_namespace[0]!='\0') {
          if ((int)(strlen(sc_namespace)+2+strlen(str))>pc_namemax) {
            error(200,sc_namespace,pc_namemax);
          } else {
            strcat(sc_namespace,"::");
            strcat(sc_namespace,str);
          } /* if */
        } else {
          strlcpy(sc_namespace,str,sizeof sc_namespace);
        } /* if */
      } while (matchtoken(tDBLCOLON));
      needtoken('{');
      break;
    case tUSING:
      if (needtoken(tNAMESPACE)) {
        char nsname[sNAMEMAX+1];
        if (lex(&val,&str)==tSYMBOL) {
          lex_qualified_symbol(nsname,sizeof nsname,str);
          if (sc_using_ns_count<sMAX_USING_NS) {
            int ui,dup=FALSE;
            for (ui=0; ui<sc_using_ns_count; ui++) {
              if (strcmp(sc_using_ns[ui],nsname)==0) {
                dup=TRUE;
                break;
              } /* if */
            } /* for */
            if (!dup)
              strlcpy(sc_using_ns[sc_using_ns_count++],nsname,sizeof sc_using_ns[0]);
          } /* if */
        } else {
          error(20,str);
        } /* if */
      } /* if */
      needtoken(tTERM);
      break;
    case '}':
      if (sc_namespace_depth>0) {
        sc_namespace_depth--;
        sc_namespace[sc_namespace_lens[sc_namespace_depth]]='\0';
      } else {
        error(54);              /* unmatched closing brace */
      } /* if */
      break;
    case '{':
      error(55);                /* start of function body without function header */
      break;
    default:
      if (freading) {
        error(10);              /* illegal function or declaration */
        lexclr(TRUE);           /* drop the rest of the line */
        litidx=0;               /* drop any literal arrays (strings) */
      } /* if */
    } /* switch */
  } /* while */
}

/*  dumplits
 *
 *  Dump the literal pool (strings etc.)
 *
 *  Global references: litidx (referred to only)
 */
static void dumplits(void)
{
  int i,j;
  static const int row_len=16;

  if (sc_status==statSKIP)
    return;

  i=0;
  while (i<litidx) {
    /* should be in the data segment */
    assert(curseg==2);
    j=i+1;
    while (j<litidx && litq[j]==litq[i])
      j++;
    if (j-i>=row_len-1) {
      int count=j-i;
      defcompactstorage();
      outval(litq[i],FALSE);
      stgwrite(" ");
      outval(count,TRUE);
      i+=count;
    } else {
      defstorage();
      j=row_len;       /* 16 values per line */
      while (j && i<litidx){
        outval(litq[i],FALSE);
        stgwrite(" ");
        i++;
        j--;
        if (j==0 || i>=litidx)
          stgwrite("\n");         /* force a newline after 10 dumps */
        /* Note: stgwrite() buffers a line until it is complete. It recognizes
         * the end of line as a sequence of "\n\0", so something like "\n\t"
         * so should not be passed to stgwrite().
         */
      } /* while */
    } /* if */
  } /* while */
}

/*  dumpzero
 *
 *  Dump zero's for default initial values
 */
static void dumpzero(int count)
{
  if (sc_status==statSKIP || count<=0)
    return;
  assert(curseg==2);
  defcompactstorage();
  outval(0, FALSE);
  stgwrite(" ");
  outval(count, TRUE);
}

static void aligndata(int numbytes)
{
  assert(numbytes % sizeof(cell) == 0);   /* alignment must be a multiple of
                                           * the cell size */
  assert(numbytes!=0);

  if ((((glb_declared+litidx)*sizeof(cell)) % numbytes)!=0) {
    while ((((glb_declared+litidx)*sizeof(cell)) % numbytes)!=0)
      litadd(0);
  } /* if */

}

#if !defined SC_LIGHT
/* sc_attachdocumentation()
 * appends documentation comments to the passed-in symbol, or to a global
 * string if "sym" is NULL.
 */
void sc_attachdocumentation(symbol *sym)
{
  int line;
  size_t length;
  char *str,*doc;

  if (!sc_makereport || sc_status!=statFIRST || sc_parsenum>0) {
    /* just clear the entire table */
    delete_docstringtable();
    return;
  } /* if */
  /* in the case of state functions, multiple documentation sections may
   * appear; we should concatenate these
   * (with forward declarations, this is also already the case, so the assertion
   * below is invalid)
   */
  // assert(sym==NULL || sym->documentation==NULL || sym->states!=NULL);

  /* first check the size */
  length=0;
  for (line=0; (str=get_docstring(line))!=NULL && *str!=sDOCSEP; line++) {
    if (length>0)
      length++;   /* count 1 extra for a separating space */
    length+=strlen(str);
  } /* for */
  if (sym==NULL && sc_documentation!=NULL) {
    length += strlen(sc_documentation) + 1 + 4; /* plus 4 for "<p/>" */
    assert(length>strlen(sc_documentation));
  } /* if */

  if (length>0) {
    /* allocate memory for the documentation */
    if (sym!=NULL && sym->documentation!=NULL)
      length+=strlen(sym->documentation) + 1 + 4;/* plus 4 for "<p/>" */
    doc=(char*)malloc((length+1)*sizeof(char));
    if (doc!=NULL) {
      /* initialize string or concatenate */
      if (sym==NULL && sc_documentation!=NULL) {
        strcpy(doc,sc_documentation);
        strcat(doc,"<p/>");
      } else if (sym!=NULL && sym->documentation!=NULL) {
        strcpy(doc,sym->documentation);
        strcat(doc,"<p/>");
        free(sym->documentation);
        sym->documentation=NULL;
      } else {
        doc[0]='\0';
      } /* if */
      /* collect all documentation */
      while ((str=get_docstring(0))!=NULL && *str!=sDOCSEP) {
        if (doc[0]!='\0')
          strcat(doc," ");
        strcat(doc,str);
        delete_docstring(0);
      } /* while */
      if (str!=NULL) {
        /* also delete the separator */
        assert(*str==sDOCSEP);
        delete_docstring(0);
      } /* if */
      if (sym!=NULL) {
        assert(sym->documentation==NULL);
        sym->documentation=doc;
      } else {
        free(sc_documentation);
        sc_documentation=doc;
      } /* if */
    } /* if */
  } else {
    /* delete an empty separator, if present */
    if ((str=get_docstring(0))!=NULL && *str==sDOCSEP)
      delete_docstring(0);
  } /* if */
}

static void insert_docstring_separator(void)
{
  char sep[2]={sDOCSEP,'\0'};
  insert_docstring(sep);
}
#else
  #define sc_attachdocumentation(s)      (void)(s)
  #define insert_docstring_separator()
#endif

static void decl_class(int is_interface)
{
  char cname[sNAMEMAX+1];
  class_info_t *cls;
  cell val;
  char *str;
  int tok, is_pass2;

  if (!needtoken(tSYMBOL)) {
    lexclr(TRUE);
    return;
  }
  tokeninfo(&val, &str);
  assert(strlen(str) <= sNAMEMAX);
  strcpy(cname, str);

  cls = oop_find_class(cname);
  if (cls != NULL) {
    is_pass2 = TRUE;
  } else {
    is_pass2 = FALSE;
    if (sc_num_classes >= sMAX_CLASSES) {
      error(102, "class table");
      lexclr(TRUE);
      return;
    }
    cls = &sc_classes[sc_num_classes++];
    memset(cls, 0, sizeof(*cls));
    cls->id = sc_num_classes;
    cls->is_interface = is_interface;
    strcpy(cls->name, cname);
  }
  sc_need_slice_rt = TRUE;

  /* optional "extends ParentClass" (or ParentInterface for interfaces) */
  tok = lex(&val, &str);
  if (tok == tSYMBOL && strcmp(str, "extends") == 0) {
    if (needtoken(tSYMBOL)) {
      class_info_t *parent;
      tokeninfo(&val, &str);
      parent = oop_find_class(str);
      if (parent == NULL) {
        error(17, str);
      } else if (is_interface && !parent->is_interface) {
        error(10);
      } else if (!is_interface && parent->is_interface) {
        error(10);
      } else if (!is_pass2) {
        int fi;
        cls->parent_id = parent->id;
        for (fi = 0; fi < parent->num_fields && cls->num_fields < sMAX_CLASS_FIELDS; fi++) {
          cls->fields[cls->num_fields] = parent->fields[fi];
          if (parent->fields[fi].def_str != NULL)
            cls->fields[cls->num_fields].def_str = duplicatestring(parent->fields[fi].def_str);
          cls->num_fields++;
        }
      }
    }
  } else {
    lexpush();
  }

  /* optional "implements Interface1, Interface2, ..." (classes only) */
  tok = lex(&val, &str);
  if (!is_interface && tok == tSYMBOL && strcmp(str, "implements") == 0) {
    do {
      if (needtoken(tSYMBOL)) {
        class_info_t *iface;
        tokeninfo(&val, &str);
        iface = oop_find_class(str);
        if (iface == NULL) {
          error(17, str);
        } else if (!iface->is_interface) {
          error(10);
        } else if (!is_pass2) {
          if (cls->num_ifaces >= sMAX_CLASS_IFACES)
            error(102, "class interfaces");
          else
            cls->iface_ids[cls->num_ifaces++] = iface->id;
        }
      }
    } while (matchtoken(','));
  } else {
    lexpush();
  }

  needtoken('{');
  sc_cur_class_id = cls->id;

  while (freading && !matchtoken('}')) {
    int is_private = FALSE;
    int is_virtual = FALSE;
    int is_override = FALSE;
    int is_async = FALSE;
    char mname[sNAMEMAX+1];
    int ftag = 0, fis_str = FALSE, fstype = stNONE, fcid = 0;
    int got_field_type = FALSE;

    for (;;) {
      if (matchtoken(tPUBLIC)) {
        is_private = FALSE;
        continue;
      }
      tok = lex(&val, &str);
      if (tok == tSYMBOL && strcmp(str, "private") == 0) {
        is_private = TRUE;
        continue;
      }
      if (tok == tSYMBOL && strcmp(str, "virtual") == 0) {
        is_virtual = TRUE;
        continue;
      }
      if (tok == tSYMBOL && strcmp(str, "override") == 0) {
        is_override = TRUE;
        continue;
      }
      if (tok == tSYMBOL && strcmp(str, "async") == 0) {
        is_async = TRUE;
        continue;
      }
      lexpush();
      break;
    }

    tok = lex(&val, &str);
    if (tok == 0)
      break;
    if (tok == ';')
      continue;

    if (tok == tSYMBOL && (strcmp(str, "constructor") == 0 || strcmp(str, "destructor") == 0)) {
      int is_ctor = (strcmp(str, "constructor") == 0);
      char mangled[sNAMEMAX+1];
      snprintf(mangled, sizeof(mangled), "__c%d$%s", cls->id, is_ctor ? "new" : "del");
      if (!is_pass2) {
        if (is_ctor) {
          cls->has_constructor = TRUE;
          strcpy(cls->ctor_mangled, mangled);
        } else {
          class_info_t *pcls = oop_find_class_by_id(cls->parent_id);
          cls->has_destructor = TRUE;
          cls->dtor_is_virtual = is_virtual || is_override || (pcls != NULL && pcls->dtor_is_virtual);
          if (is_override && pcls != NULL)
            pcls->dtor_is_virtual = TRUE;
          strcpy(cls->dtor_mangled, mangled);
        }
      }
      sc_inject_this_class_id = cls->id;
      newfunc(mangled, 0, FALSE, FALSE, TRUE);
      sc_inject_this_class_id = 0;
      continue;
    }

    if (tok == tLABEL) {
      char lbl[sNAMEMAX+1];
      assert(strlen(str) <= sNAMEMAX);
      strcpy(lbl, str);
      if (try_parse_label_strict_type(lbl, mname, &ftag, &fis_str, &fstype, &fcid)) {
        got_field_type = TRUE;
      } else {
        ftag = pc_addtag(lbl);
        if (!needtoken(tSYMBOL)) { lexclr(TRUE); continue; }
        tokeninfo(&val, &str);
        strcpy(mname, str);
      }
    } else if (tok == tSYMBOL) {
      assert(strlen(str) <= sNAMEMAX);
      strcpy(mname, str);
      {
        int om=owNONE,omu=FALSE,omc=FALSE;
        if (own_parse_qualifier(&om,&omu,&omc))
          error(316,mname);
      }
    } else {
      error(10);
      lexclr(TRUE);
      continue;
    }

    /* Method if followed by '(' */
    if (!got_field_type && matchtoken('(')) {
      char mangled[sNAMEMAX+1];
      lexpush();
      snprintf(mangled, sizeof(mangled), "__c%d$%s", cls->id, mname);
      if (strlen(mangled) > sNAMEMAX)
        mangled[sNAMEMAX] = '\0';
      if (!is_pass2) {
        class_info_t *pcls = oop_find_class_by_id(cls->parent_id);
        class_method_t *pm = (pcls != NULL) ? oop_find_method(pcls, mname) : NULL;
        int implements_iface_method = FALSE;
        if (!is_interface) {
          int ii;
          for (ii = 0; ii < cls->num_ifaces; ii++) {
            if (oop_find_method(oop_find_class_by_id(cls->iface_ids[ii]), mname) != NULL) {
              implements_iface_method = TRUE;
              break;
            }
          }
        }
        if (is_override && pm == NULL && !implements_iface_method)
          error(17, mname);
        if (cls->num_methods >= sMAX_CLASS_METHODS) {
          error(102, "class methods");
        } else {
          class_method_t *m = &cls->methods[cls->num_methods++];
          strcpy(m->name, mname);
          strcpy(m->mangled, mangled);
          m->owner_class_id = cls->id;
          m->is_private = (char)(is_interface ? FALSE : is_private);
          m->is_virtual = (char)(is_interface || is_virtual || is_override || implements_iface_method || (pm != NULL && pm->is_virtual));
          m->is_override = (char)(is_override || pm != NULL || implements_iface_method);
          if (m->is_virtual && pm != NULL) {
            /* Mark ancestor declarations virtual so base references dispatch dynamically */
            class_info_t *anc = pcls;
            while (anc != NULL) {
              int mi;
              for (mi = 0; mi < anc->num_methods; mi++) {
                if (strcmp(anc->methods[mi].name, mname) == 0)
                  anc->methods[mi].is_virtual = TRUE;
              }
              anc = oop_find_class_by_id(anc->parent_id);
            }
          }
        }
      }
      sc_pending_async = is_async;
      sc_inject_this_class_id = cls->id;
      sc_parsing_iface_method = is_interface;
      newfunc(mangled, ftag, FALSE, FALSE, TRUE);
      sc_pending_async = FALSE;
      sc_parsing_iface_method = FALSE;
      sc_inject_this_class_id = 0;
      continue;
    }

    /* Otherwise it's a Field: name [: type] [= default]; */
    if (!got_field_type)
      try_parse_colon_strict_type(&ftag, &fis_str, &fstype, &fcid);
    if (fstype == stNONE && ftag == 0 && !fis_str)
      fstype = stANY;

    {
      int has_def = 0;
      cell def_val = 0;
      char *def_str = NULL;
      if (matchtoken('=')) {
        cell dv;
        char *ds;
        int dtok = lex(&dv, &ds);
        if (dtok == tSTRING) {
          int slen = litidx - (int)dv - 1;
          char *buf = (char *)malloc((size_t)(slen > 0 ? slen : 0) + 1);
          int k;
          if (buf != NULL) {
            for (k = 0; k < slen; k++)
              buf[k] = (char)litq[(int)dv + k];
            buf[slen > 0 ? slen : 0] = '\0';
          }
          litidx = (int)dv;
          has_def = 2;
          def_str = buf;
          if (fstype >= stINT && fstype != stSTRING)
            error(94, strict_type_name(fstype), "string");
        } else if (dtok == tSYMBOL && strcmp(ds, "null") == 0) {
          has_def = 1;
          def_val = 0;
        } else {
          int dtag = 0;
          lexpush();
          constexpr(&def_val, &dtag, NULL);
          has_def = 1;
          if (fstype >= stINT)
            check_strict_type_ex(fstype, fcid, stNONE, 0, dtag, iCONSTEXPR, FALSE);
        }
      }
      {
        int om=owNONE,omu=FALSE,omc=FALSE;
        if (own_parse_qualifier(&om,&omu,&omc))
          error(316,mname);
      }
      needtoken(tTERM);
      if (!is_pass2) {
        if (cls->num_fields >= sMAX_CLASS_FIELDS) {
          error(102, "class fields");
          free(def_str);
        } else {
          class_field_t *f = &cls->fields[cls->num_fields];
          memset(f, 0, sizeof(*f));
          strcpy(f->name, mname);
          f->offset = cls->num_fields + 1;
          f->tag = ftag;
          f->strict_type = (char)fstype;
          f->is_string = (char)fis_str;
          f->is_private = (char)is_private;
          f->owner_class_id = cls->id;
          f->field_class_id = fcid;
          f->has_default = has_def;
          f->def_val = def_val;
          f->def_str = def_str;
          cls->num_fields++;
        }
      } else {
        free(def_str);
      }
    }
  }

  if (!is_interface && sc_status == statWRITE) {
    int ii;
    for (ii = 0; ii < cls->num_ifaces; ii++) {
      oop_verify_interface_contract(cls, oop_find_class_by_id(cls->iface_ids[ii]));
    }
  }

  sc_cur_class_id = 0;
}

static void declfuncvar(int fpublic,int fstatic,int fstock,int fconst)
{
  char name[sNAMEMAX+11];
  int tok,tag,stype=stNONE,cid=0,is_str=FALSE;
  char *str;
  cell val;
  int invalidfunc;
  int got_strict_var=FALSE;

  sc_pending_slice=FALSE;
  sc_pending_string=FALSE;
  sc_pending_strict_type=stNONE;
  sc_pending_class_id=0;
  sc_pending_own_mode=owNONE;
  sc_pending_own_mut=FALSE;
  sc_pending_own_const=FALSE;
  tag=0;
  tok=lex(&val,&str);
  if (tok==tLABEL) {
    char lbl[sNAMEMAX+1];
    assert(strlen(str)<=sNAMEMAX);
    strcpy(lbl,str);
    if (try_parse_label_strict_type(lbl,name,&tag,&is_str,&stype,&cid)) {
      int om=owNONE,omu=FALSE,omc=FALSE;
      if (own_parse_qualifier(&om,&omu,&omc)) {
        sc_pending_own_mode=om;
        sc_pending_own_mut=omu;
        sc_pending_own_const=omc;
      }
      sc_pending_string=is_str;
      sc_pending_strict_type=stype;
      sc_pending_class_id=cid;
      got_strict_var=TRUE;
    } else {
      tag=pc_addtag(lbl);
    }
  } else {
    lexpush();
  }
  if (!got_strict_var) {
    if (matchtoken('[')) {
      needtoken(']');
      sc_pending_slice=TRUE;
      sc_need_slice_rt=TRUE;
      if (tag==0)
        tag=pc_addtag(NULL);
    } /* if */
    tok=lex(&val,&str);
    if (tok==tSYMBOL && !sc_pending_slice && strcmp(str,"string")==0) {
      if (matchtoken(tSYMBOL)) {
        lexpush();
        sc_pending_string=TRUE;
        sc_pending_strict_type=stSTRING;
        sc_need_slice_rt=TRUE;
        tok=lex(&val,&str);
      } else {
        strcpy(name,"string");
        str=name;
      } /* if */
    } /* if */
    /* if we arrived here, this may not be a declaration of a native function
     * or variable
     */
    if (tok==tNATIVE) {
      error(42);          /* invalid combination of class specifiers */
      return;
    } /* if */

    if (tok!=tSYMBOL && tok!=tOPERATOR) {
      lexpush();
      needtoken(tSYMBOL);
      lexclr(TRUE);       /* drop the rest of the line */
      litidx=0;           /* drop the literal queue too */
      return;
    } /* if */
    if (tok==tOPERATOR) {
      lexpush();          /* push "operator" keyword back (for later analysis) */
      if (!newfunc(NULL,tag,fpublic,fstatic,fstock)) {
        error(10);        /* illegal function or declaration */
        lexclr(TRUE);     /* drop the rest of the line */
        litidx=0;         /* drop the literal queue too */
      } /* if */
      return;
    }
    /* so tok is tSYMBOL */
    assert(strlen(str)<=sNAMEMAX);
    strcpy(name,str);
    if (!sc_pending_slice) {
      int om=owNONE,omu=FALSE,omc=FALSE;
      try_parse_colon_strict_type(&tag,&is_str,&stype,&cid);
      if (stype!=stNONE && own_parse_qualifier(&om,&omu,&omc)) {
        sc_pending_own_mode=om;
        sc_pending_own_mut=omu;
        sc_pending_own_const=omc;
      }
      if (stype!=stNONE) {
        sc_pending_string=is_str;
        sc_pending_strict_type=stype;
        sc_pending_class_id=cid;
        got_strict_var=TRUE;
      }
    } else {
      int om=owNONE,omu=FALSE,omc=FALSE;
      if (own_parse_qualifier(&om,&omu,&omc)) {
        sc_pending_own_mode=om;
        sc_pending_own_mut=omu;
        sc_pending_own_const=omc;
      }
    }
  }
  /* only variables can be "const" or both "public" and "stock" */
  invalidfunc= got_strict_var || fconst || (fpublic && fstock);
  if (invalidfunc || !newfunc(name,tag,fpublic,fstatic,fstock)) {
    /* if not a function, try a global variable */
    declglb(name,tag,fpublic,fstatic,fstock,fconst);
  } /* if */
}

/* Helper to emit a dynamic string (data + 3-cell header) into litq for global JSON */
static cell declglb_lit_str(const char *s)
{
  int slen = (int)strlen(s);
  int data_idx, hdr_idx, i;
  cell data_addr;
  if (slen <= 0)
    return 0;
  data_idx = litidx;
  for (i = 0; i < slen; i++)
    litadd((cell)(unsigned char)s[i]);
  litadd(0);
  data_addr = (glb_declared + data_idx) * (cell)sizeof(cell);
  hdr_idx = litidx;
  litadd(data_addr);
  litadd(slen);
  litadd(slen);
  return (glb_declared + hdr_idx) * (cell)sizeof(cell);
}

/* Recursively parse a compile-time JSON literal into litq (DATA segment) */
static cell declglb_json_val(void)
{
  cell val;
  char *str;
  int tok = lex(&val, &str);

  if (tok == '{') {
    cell *kaddrs = NULL, *vaddrs = NULL;
    int count = 0, cap = 0;
    int keys_idx, vals_idx, node_idx, i;
    cell keys_addr = 0, vals_addr = 0;
    if (!matchtoken('}')) {
      do {
        cell kval, kaddr = 0, vaddr;
        char *kstr;
        int ktok;
        if (matchtoken('}')) {
          lexpush();
          break;
        }
        ktok = lex(&kval, &kstr);
        if (ktok == tSTRING) {
          int start_lit = (int)kval;
          int slen = litidx - start_lit - 1;
          if (slen <= 0) {
            litidx = start_lit;
            kaddr = 0;
          } else {
            cell daddr = (glb_declared + start_lit) * (cell)sizeof(cell);
            int hidx = litidx;
            litadd(daddr);
            litadd(slen);
            litadd(slen);
            kaddr = (glb_declared + hidx) * (cell)sizeof(cell);
          }
          needtoken(':');
        } else if (ktok == tLABEL) {
          kaddr = declglb_lit_str(kstr);
        } else if (ktok == tSYMBOL) {
          kaddr = declglb_lit_str(kstr);
          needtoken(':');
        } else {
          error(29);
        }
        vaddr = declglb_json_val();
        if (count >= cap) {
          int ncap = (cap == 0) ? 8 : cap * 2;
          kaddrs = (cell *)realloc(kaddrs, (size_t)ncap * sizeof(cell));
          vaddrs = (cell *)realloc(vaddrs, (size_t)ncap * sizeof(cell));
          if (kaddrs == NULL || vaddrs == NULL)
            error(103);
          cap = ncap;
        }
        kaddrs[count] = kaddr;
        vaddrs[count] = vaddr;
        count++;
      } while (matchtoken(','));
      needtoken('}');
    }
    if (count > 0) {
      keys_idx = litidx;
      for (i = 0; i < count; i++) litadd(kaddrs[i]);
      keys_addr = (glb_declared + keys_idx) * (cell)sizeof(cell);
      vals_idx = litidx;
      for (i = 0; i < count; i++) litadd(vaddrs[i]);
      vals_addr = (glb_declared + vals_idx) * (cell)sizeof(cell);
    }
    free(kaddrs);
    free(vaddrs);
    node_idx = litidx;
    litadd(6);          /* JTYPE_OBJECT */
    litadd(keys_addr);
    litadd(vals_addr);
    litadd(count);
    litadd(count);
    return (glb_declared + node_idx) * (cell)sizeof(cell);
  }

  if (tok == '[') {
    cell *eaddrs = NULL;
    int count = 0, cap = 0;
    int elems_idx, node_idx, i;
    cell elems_addr = 0;
    if (!matchtoken(']')) {
      do {
        cell eaddr;
        if (matchtoken(']')) {
          lexpush();
          break;
        }
        eaddr = declglb_json_val();
        if (count >= cap) {
          int ncap = (cap == 0) ? 8 : cap * 2;
          eaddrs = (cell *)realloc(eaddrs, (size_t)ncap * sizeof(cell));
          if (eaddrs == NULL)
            error(103);
          cap = ncap;
        }
        eaddrs[count++] = eaddr;
      } while (matchtoken(','));
      needtoken(']');
    }
    if (count > 0) {
      elems_idx = litidx;
      for (i = 0; i < count; i++) litadd(eaddrs[i]);
      elems_addr = (glb_declared + elems_idx) * (cell)sizeof(cell);
    }
    free(eaddrs);
    node_idx = litidx;
    litadd(5);          /* JTYPE_ARRAY */
    litadd(elems_addr);
    litadd(count);
    litadd(count);
    return (glb_declared + node_idx) * (cell)sizeof(cell);
  }

  if (tok == tSTRING) {
    int start_lit = (int)val;
    int slen = litidx - start_lit - 1;
    cell shdr = 0;
    int node_idx;
    if (slen <= 0) {
      litidx = start_lit;
    } else {
      cell daddr = (glb_declared + start_lit) * (cell)sizeof(cell);
      int hidx = litidx;
      litadd(daddr);
      litadd(slen);
      litadd(slen);
      shdr = (glb_declared + hidx) * (cell)sizeof(cell);
    }
    node_idx = litidx;
    litadd(4);          /* JTYPE_STRING */
    litadd(shdr);
    litadd(0);
    return (glb_declared + node_idx) * (cell)sizeof(cell);
  }

  if (tok == tSYMBOL && strcmp(str, "null") == 0) {
    int node_idx = litidx;
    litadd(0);          /* JTYPE_NULL */
    litadd(0);
    litadd(0);
    return (glb_declared + node_idx) * (cell)sizeof(cell);
  }

  /* Number, negative number, float, bool, or constant expression */
  {
    cell cval = 0;
    int ctag = 0;
    int inf, node_idx;
    lexpush();
    constexpr(&cval, &ctag, NULL);
    inf = infer_expr_strict_type(stNONE, ctag, iCONSTEXPR, FALSE);
    node_idx = litidx;
    if (inf == stFLOAT) {
      litadd(3);        /* JTYPE_FLOAT */
      litadd(cval);
      litadd(0);
    } else if (inf == stBOOL) {
      litadd(1);        /* JTYPE_BOOL */
      litadd(cval ? 1 : 0);
      litadd(0);
    } else {
      litadd(2);        /* JTYPE_INT */
      litadd(cval);
      litadd(0);
    }
    return (glb_declared + node_idx) * (cell)sizeof(cell);
  }
}

/*  declglb     - declare global symbols
 *
 *  Declare a static (global) variable. Global variables are stored in
 *  the DATA segment.
 *
 *  global references: glb_declared     (altered)
 */
static void declglb(char *firstname,int firsttag,int fpublic,int fstatic,int fstock,int fconst)
{
  int ident,tag,ispublic,is_slice,is_string,stype,cid;
  int idxtag[sDIMEN_MAX];
  char name[sNAMEMAX+1];
  cell val,size,cidx;
  ucell address;
  int glb_incr;
  char *str;
  int dim[sDIMEN_MAX];
  int numdim;
  short filenum;
  symbol *sym;
  constvalue_root *enumroot=NULL;
  #if !defined NDEBUG
    cell glbdecl=0;
  #endif

  assert(!fpublic || !fstatic);         /* may not both be set */
  insert_docstring_separator();         /* see comment in newfunc() */
  filenum=fcurrent;                     /* save file number at the start of the declaration */
  do {
    int own_mode=owNONE,own_mut=FALSE,own_const=FALSE;
    size=1;                             /* single size (no array) */
    numdim=0;                           /* no dimensions */
    ident=iVARIABLE;
    stype=stNONE;
    cid=0;
    if (firstname!=NULL) {
      assert(strlen(firstname)<=sNAMEMAX);
      strcpy(name,firstname);           /* save symbol name */
      tag=firsttag;
      is_slice=sc_pending_slice;
      sc_pending_slice=FALSE;
      is_string=sc_pending_string;
      sc_pending_string=FALSE;
      stype=sc_pending_strict_type;
      sc_pending_strict_type=stNONE;
      cid=sc_pending_class_id;
      sc_pending_class_id=0;
      own_mode=sc_pending_own_mode;
      own_mut=sc_pending_own_mut;
      own_const=sc_pending_own_const;
      sc_pending_own_mode=owNONE;
      sc_pending_own_mut=FALSE;
      sc_pending_own_const=FALSE;
      firstname=NULL;
    } else {
      int got_strict=FALSE;
      int tok;
      is_slice=FALSE;
      is_string=FALSE;
      tag=0;
      tok=lex(&val,&str);
      if (tok==tLABEL) {
        char lbl[sNAMEMAX+1];
        assert(strlen(str)<=sNAMEMAX);
        strcpy(lbl,str);
        if (try_parse_label_strict_type(lbl,name,&tag,&is_string,&stype,&cid)) {
          got_strict=TRUE;
          own_parse_qualifier(&own_mode,&own_mut,&own_const);
        } else {
          tag=pc_addtag(lbl);
        }
      } else {
        lexpush();
      }
      if (!got_strict) {
        if (matchtoken('[')) {
          needtoken(']');
          is_slice=TRUE;
          sc_need_slice_rt=TRUE;
          if (tag==0)
            tag=pc_addtag(NULL);
        } /* if */
        if (lex(&val,&str)!=tSYMBOL)      /* read in (new) token */
          error_suggest(20,str,NULL,estSYMBOL,esfFUNCTION);   /* invalid symbol name */
        if (!is_slice && strcmp(str,"string")==0) {
          if (matchtoken(tSYMBOL)) {
            lexpush();
            is_string=TRUE;
            stype=stSTRING;
            sc_need_slice_rt=TRUE;
            lex(&val,&str);
          } else {
            strcpy(name,"string");
            str=name;
          } /* if */
        } /* if */
        assert(strlen(str)<=sNAMEMAX);
        strcpy(name,str);                 /* save symbol name */
        if (!is_slice) {
          try_parse_colon_strict_type(&tag,&is_string,&stype,&cid);
          if (stype!=stNONE)
            own_parse_qualifier(&own_mode,&own_mut,&own_const);
        } else {
          own_parse_qualifier(&own_mode,&own_mut,&own_const);
        }
      }
    } /* if */
    if (sc_namespace[0]!='\0')
      ns_mangle(name,sizeof name,name);
    ispublic=fpublic;
    if (name[0]==PUBLIC_CHAR) {
      ispublic=TRUE;                    /* implicitly public variable */
      assert(!fstatic);
    } /* if */
    while (matchtoken('[')) {
      ident=iARRAY;
      if (numdim == sDIMEN_MAX) {
        error(53);                      /* exceeding maximum number of dimensions */
        return;
      } /* if */
      size=needsub(&idxtag[numdim],&enumroot);  /* get size; size==0 for "var[]" */
      #if INT_MAX < LONG_MAX
        if (size > INT_MAX)
          error(105);                   /* overflow, exceeding capacity */
      #endif
      if (ispublic)
        error(56,name);                 /* arrays cannot be public */
      dim[numdim++]=(int)size;
    } /* while */
    if (own_mode != owNONE && (own_mode == owBORROWED || ident != iVARIABLE)) {
      error(313,name);
      own_mode=owNONE;
    }
    assert(sc_curstates==0);
    sc_curstates=getstates(name);
    if (sc_curstates<0) {
      error(85,name);           /* empty state list on declaration */
      sc_curstates=0;
    } else if (sc_curstates>0 && ispublic) {
      error(88,name);           /* public variables may not have states */
      sc_curstates=0;
    } /* if */
    sym=findconst(name,NULL);
    if (sym==NULL) {
      sym=findglb(name,sSTATEVAR);
      /* if a global variable without states is found and this declaration has
       * states, the declaration is okay
       */
      if (sym!=NULL && sym->states==NULL && sc_curstates>0)
        sym=NULL;               /* set to NULL, we found the global variable */
      if (sc_curstates>0 && findglb(name,sGLOBAL)!=NULL)
        error(233,name);        /* state variable shadows a global variable */
    } /* if */
    /* we have either:
     * a) not found a matching variable (or rejected it, because it was a shadow)
     * b) found a global variable and we were looking for that global variable
     * c) found a state variable in the automaton that we were looking for
     */
    assert(sym==NULL
           || sym->states==NULL && sc_curstates==0
           || sym->states!=NULL && sym->states->first!=NULL && sym->states->first->index==sc_curstates);
    /* a state variable may only have a single id in its list (so either this
     * variable has no states, or it has a single list)
     */
    assert(sym==NULL || sym->states==NULL || sym->states->first->next==NULL);
    /* it is okay for the (global) variable to exist, as long as it belongs to
     * a different automaton
     */
    if (sym!=NULL && (sym->usage & uDEFINE)!=0)
      error(21,name);                   /* symbol already defined */
    /* if this variable is never used (which can be detected only in the
     * second stage), shut off code generation
     */
    cidx=0;             /* only to avoid a compiler warning */
    if (sc_status==statWRITE && sym!=NULL && (sym->usage & (uREAD | uWRITTEN | uPUBLIC))==0) {
      sc_status=statSKIP;
      cidx=code_idx;
      #if !defined NDEBUG
        glbdecl=glb_declared;
      #endif
    } /* if */
    begdseg();          /* real (initialized) data in data segment */
    assert(litidx==0);  /* literal queue should be empty */
    if (sc_alignnext) {
      litidx=0;
      aligndata(sc_dataalign);
      dumplits();       /* dump the literal queue */
      sc_alignnext=FALSE;
      litidx=0;         /* global initial data is dumped, so restart at zero */
    } /* if */
    assert(litidx==0);  /* literal queue should be empty (again) */
    {
      int handled_glb_str=FALSE;
      cell glb_str_var_offset=0;
      if (ident==iVARIABLE && tag==0 && !is_slice && !is_string && stype==stNONE)
        stype=stANY;
      if (is_string && stype==stNONE)
        stype=stSTRING;
      if (ident==iVARIABLE && (is_string || stype==stJSON || (stype==stANY && tag==0 && !is_slice)) && matchtoken('=')) {
        cell peekval;
        char *peekstr;
        int peektok=lex(&peekval,&peekstr);
        if ((stype==stJSON || stype==stANY) && (peektok=='{' || peektok=='[' || (stype==stJSON && peektok==tSYMBOL && strcmp(peekstr,"null")==0))) {
          cell root_addr;
          lexpush();
          sc_need_slice_rt=TRUE;
          sc_need_json_rt=TRUE;
          root_addr=declglb_json_val();
          glb_str_var_offset=litidx;
          litadd(root_addr);
          size=litidx;
          handled_glb_str=TRUE;
        } else if ((is_string || stype==stANY) && peektok==tSTRING) {
          int slen=litidx-1;
          sc_need_slice_rt=TRUE;
          if (slen<=0) {
            litidx=0;
            litadd(0);
            size=1;
          } else {
            cell data_addr=glb_declared*(cell)sizeof(cell);
            cell hdr_addr=(glb_declared+litidx)*(cell)sizeof(cell);
            litadd(data_addr);
            litadd(slen);
            litadd(slen);
            glb_str_var_offset=litidx;
            litadd(hdr_addr);
            size=litidx;
          } /* if */
          handled_glb_str=TRUE;
        } else if (stype==stJSON && peektok==tSTRING) {
          error(94,"json","string");
          litidx=0;
          litadd(0);
          size=1;
          handled_glb_str=TRUE;
        } else {
          int ctag=0;
          lexpush();
          init(ident,&ctag,NULL);
          if (stype>=stINT)
            check_strict_type(stype,stNONE,ctag,iCONSTEXPR,FALSE);
          else if (stype!=stANY)
            check_tagmismatch(tag,ctag,TRUE,-1);
          handled_glb_str=TRUE;
        } /* if */
      } /* if */
      if (!handled_glb_str) {
        sc_init_strict_type=(ident==iVARIABLE) ? stype : stNONE;
        initials(ident,tag,&size,dim,numdim,enumroot);/* stores values in the literal queue */
        sc_init_strict_type=stNONE;
      }
    assert(size>=litidx);
    if (numdim==1)
      dim[0]=(int)size;
    /* before dumping the initial values (or zeros) check whether this variable
     * overlaps another
     */
    if (sc_curstates>0) {
      unsigned char *map;

      if (litidx!=0)
        error(89,name); /* state variables may not be initialized */
      /* find an appropriate address for the state variable */
      /* assume that it cannot be found */
      address=sizeof(cell)*glb_declared;
      glb_incr=(int)size;
      /* use a memory map in which every cell occupies one bit */
      if (glb_declared>0 && (map=(unsigned char*)malloc((glb_declared+7)/8))!=NULL) {
        int fsa=state_getfsa(sc_curstates);
        symbol *sweep;
        cell sweepsize,addr;
        memset(map,0,(glb_declared+7)/8);
        assert(fsa>=0);
        /* fill in all variables belonging to this automaton */
        for (sweep=glbtab.next; sweep!=NULL; sweep=sweep->next) {
          if (sweep->parent!=NULL || sweep->states==NULL || sweep==sym)
            continue;   /* hierarchical type, or no states, or same as this variable */
          if (sweep->ident!=iVARIABLE && sweep->ident!=iARRAY)
            continue;   /* a function or a constant */
          if ((sweep->usage & uDEFINE)==0)
            continue;   /* undefined variable, ignore */
          if (fsa!=state_getfsa(sweep->states->first->index))
            continue;   /* wrong automaton */
          /* when arrived here, this is a global variable, with states and
           * belonging to the same automaton as the variable we are declaring
           */
          sweepsize=(sweep->ident==iVARIABLE) ? 1 : array_totalsize(sweep);
          assert(sweep->addr % sizeof(cell) == 0);
          addr=sweep->addr/sizeof(cell);
          /* mark this address range */
          while (sweepsize-->0) {
            map[addr/8] |= (unsigned char)(1 << (addr % 8));
            addr++;
          } /* while */
        } /* for */
        /* go over it again, clearing any ranges that have conflicts */
        for (sweep=glbtab.next; sweep!=NULL; sweep=sweep->next) {
          if (sweep->parent!=NULL || sweep->states==NULL || sweep==sym)
            continue;   /* hierarchical type, or no states, or same as this variable */
          if (sweep->ident!=iVARIABLE && sweep->ident!=iARRAY)
            continue;   /* a function or a constant */
          if ((sweep->usage & uDEFINE)==0)
            continue;   /* undefined variable, ignore */
          if (fsa!=state_getfsa(sweep->states->first->index))
            continue;   /* wrong automaton */
          /* when arrived here, this is a global variable, with states and
           * belonging to the same automaton as the variable we are declaring
           */
          /* if the lists of states of the existing variable and the new
           * variable have a non-empty intersection, this is not a suitable
           * overlap point -> wipe the address range
           */
          if (state_conflict_id(sc_curstates,sweep->states->first->index)) {
            sweepsize=(sweep->ident==iVARIABLE) ? 1 : array_totalsize(sweep);
            assert(sweep->addr % sizeof(cell) == 0);
            addr=sweep->addr/sizeof(cell);
            /* mark this address range */
            while (sweepsize-->0) {
              map[addr/8] &= (unsigned char)(~(1 << (addr % 8)));
              addr++;
            } /* while */
          } /* if */
        } /* for */
        /* now walk through the map and find a starting point that is big enough */
        sweepsize=0;
        for (addr=0; addr<glb_declared; addr++) {
          if ((map[addr/8] & (1 << (addr % 8)))==0)
            continue;
          for (sweepsize=addr+1; sweepsize<glb_declared; sweepsize++) {
            if ((map[sweepsize/8] & (1 << (sweepsize % 8)))==0)
              break;    /* zero bit found, skip this range */
            if (sweepsize-addr>=size)
              break;    /* fitting range found, no need to search further */
          } /* for */
          if (sweepsize-addr>=size)
            break;      /* fitting range found, no need to search further */
          addr=sweepsize;
        } /* for */
        free(map);
        if (sweepsize-addr>=size) {
          address=sizeof(cell)*addr;    /* fitting range found, set it */
          glb_incr=0;
        } /* if */
      } /* if */
    } else {
      address=sizeof(cell)*(glb_declared+glb_str_var_offset);
      glb_incr=(int)size;
    } /* if */
    if (address==sizeof(cell)*(glb_declared+glb_str_var_offset)) {
      dumplits();       /* dump the literal queue */
      dumpzero((int)size-litidx);
    } /* if */
    } /* block */
    litidx=0;
    if (sym==NULL) {    /* define only if not yet defined */
      sym=addvariable(name,address,ident,sGLOBAL,tag,dim,numdim,idxtag,0);
      if (sc_curstates>0)
        attachstatelist(sym,sc_curstates);
    } else {            /* if declared but not yet defined, adjust the variable's address */
      assert(sym->states==NULL && sc_curstates==0
             || sym->states->first!=NULL && sym->states->first->index==sc_curstates && sym->states->first->next==NULL);
      sym->addr=address;
      sym->codeaddr=code_idx;
      sym->usage|=uDEFINE;
    } /* if */
    assert(sym!=NULL);
    if (is_slice)
      sym->flags|=flagSLICE;
    if (is_string)
      sym->flags|=flagSTRING;
    sym->strict_type=(char)((ident==iVARIABLE) ? stype : stNONE);
    sym->class_id=(ident==iVARIABLE && stype==stCLASS) ? cid : 0;
    if (own_mode == owOWNED && ident == iVARIABLE) {
      sym->own_mode=owOWNED;
      sym->own_mut=0;
      sym->own_const=0;
      sym->own_decl_line=fline;
      sym->own_decl_file=diag_find_file(inpfname);
    }
    sc_curstates=0;
    if (ispublic)
      sym->usage|=uPUBLIC;
    if (fconst)
      sym->usage|=uCONST;
    if (fstock)
      sym->usage|=uSTOCK;
    if (fstatic)
      sym->fnumber=filenum;
    sc_attachdocumentation(sym);/* attach any documenation to the variable */
    if (sc_status==statSKIP) {
      sc_status=statWRITE;
      code_idx=cidx;
      assert(glb_declared==glbdecl);
    } else {
      glb_declared+=glb_incr;   /* add total number of cells (if added to the end) */
    } /* if */
  } while (matchtoken(',')); /* enddo */   /* more? */
  needtoken(tTERM);    /* if not comma, must be semicolumn */
}

/*  declloc     - declare local symbols
 *
 *  Declare local (automatic) variables. Since these variables are relative
 *  to the STACK, there is no switch to the DATA segment. These variables
 *  cannot be initialized either.
 *
 *  global references: declared   (altered)
 *                     funcstatus (referred to only)
 */
static int declloc(int fstatic)
{
  int ident,tag,is_slice,is_string,stype,cid,was_explicit_any;
  int own_mode=owNONE,own_mut=FALSE,own_const=FALSE;
  int idxtag[sDIMEN_MAX];
  char name[sNAMEMAX+1];
  symbol *sym;
  constvalue_root *enumroot=NULL;
  cell val,size;
  char *str;
  value lval = {0};
  int cur_lit=0;
  int dim[sDIMEN_MAX];
  int numdim;
  int fconst;
  int staging_start;

  fconst=matchtoken(tCONST);
  do {
    int got_strict=FALSE;
    int tok;
    ident=iVARIABLE;
    size=1;
    numdim=0;                           /* no dimensions */
    is_slice=FALSE;
    is_string=FALSE;
    stype=stNONE;
    cid=0;
    was_explicit_any=FALSE;
    own_mode=owNONE; own_mut=FALSE; own_const=FALSE;
    tag=0;
    tok=lex(&val,&str);
    if (tok==tLABEL) {
      char lbl[sNAMEMAX+1];
      assert(strlen(str)<=sNAMEMAX);
      strcpy(lbl,str);
      if (try_parse_label_strict_type(lbl,name,&tag,&is_string,&stype,&cid)) {
        int om=owNONE,omu=FALSE,omc=FALSE;
        got_strict=TRUE;
        own_parse_qualifier(&om,&omu,&omc);
        own_mode=om; own_mut=omu; own_const=omc;
        if (stype==stANY)
          was_explicit_any=TRUE;
      } else {
        tag=pc_addtag(lbl);
      }
    } else {
      lexpush();
    }
    if (!got_strict) {
      if (matchtoken('[')) {
        needtoken(']');
        is_slice=TRUE;
        sc_need_slice_rt=TRUE;
        if (tag==0)
          tag=pc_addtag(NULL);
      } /* if */
      if (!needtoken(tSYMBOL)) {
        lexclr(TRUE);                     /* drop the rest of the line... */
        return 0;                         /* ...and quit */
      } /* if */
      tokeninfo(&val,&str);
      if (!is_slice && strcmp(str,"string")==0) {
        if (matchtoken(tSYMBOL)) {
          lexpush();
          is_string=TRUE;
          stype=stSTRING;
          sc_need_slice_rt=TRUE;
          needtoken(tSYMBOL);
          tokeninfo(&val,&str);
        } else {
          strcpy(name,"string");
          str=name;
        } /* if */
      } /* if */
      assert(strlen(str)<=sNAMEMAX);
      strcpy(name,str);                   /* save symbol name */
      if (!is_slice) {
        int om=owNONE,omu=FALSE,omc=FALSE;
        try_parse_colon_strict_type(&tag,&is_string,&stype,&cid);
        if (stype!=stNONE)
          own_parse_qualifier(&om,&omu,&omc);
        own_mode=om; own_mut=omu; own_const=omc;
        if (stype==stANY)
          was_explicit_any=TRUE;
      } else {
        int om=owNONE,omu=FALSE,omc=FALSE;
        own_parse_qualifier(&om,&omu,&omc);
        own_mode=om; own_mut=omu; own_const=omc;
      }
    }
    if (name[0]==PUBLIC_CHAR)
      error(56,name);                   /* local variables cannot be public */
    /* Note: block locals may be named identical to locals at higher
     * compound blocks (as with standard C); so we must check (and add)
     * the "nesting level" of local variables to verify the
     * multi-definition of symbols.
     */
    if ((sym=findloc(name))!=NULL && sym->compound==nestlevel)
      error(21,name);                   /* symbol already defined */
    /* Although valid, a local variable whose name is equal to that
     * of a global variable or to that of a local variable at a lower
     * level might indicate a bug.
     */
    if (((sym=findloc(name))!=NULL && sym->compound!=nestlevel) || findglb(name,sGLOBAL)!=NULL)
      error(219,name);                  /* variable shadows another symbol */
    while (matchtoken('[')){
      ident=iARRAY;
      if (numdim == sDIMEN_MAX) {
        error(53);                      /* exceeding maximum number of dimensions */
        return ident;
      } /* if */
      size=needsub(&idxtag[numdim],&enumroot); /* get size; size==0 for "var[]" */
      #if INT_MAX < LONG_MAX
        if (size > INT_MAX)
          error(105);                   /* overflow, exceeding capacity */
      #endif
      dim[numdim++]=(int)size;
    } /* while */
    if (getstates(name))
      error(88,name);           /* local variables may not have states */
    if (ident==iVARIABLE && tag==0 && !is_slice && !is_string && stype==stNONE)
      stype=stANY;
    if (is_string && stype==stNONE)
      stype=stSTRING;
    if (ident==iARRAY || fstatic) {
      if (sc_alignnext) {
        aligndata(sc_dataalign);
        sc_alignnext=FALSE;
      } /* if */
      cur_lit=litidx;           /* save current index in the literal table */
      sc_init_strict_type=(ident==iVARIABLE) ? stype : stNONE;
      initials(ident,tag,&size,dim,numdim,enumroot);
      sc_init_strict_type=stNONE;
      if (size==0)
        return ident;           /* error message already given */
      if (numdim==1)
        dim[0]=(int)size;
    } /* if */
    /* reserve memory (on the stack) for the variable */
    if (fstatic) {
      /* write zeros for uninitialized fields */
      while (litidx<cur_lit+size)
        litadd(0);
      sym=addvariable(name,(cur_lit+glb_declared)*sizeof(cell),ident,sSTATIC,
                      tag,dim,numdim,idxtag,nestlevel);
    } else {
      declared+=(int)size;      /* variables are put on stack, adjust "declared" */
      sym=addvariable(name,-declared*sizeof(cell),ident,sLOCAL,
                      tag,dim,numdim,idxtag,nestlevel);
      if (ident==iVARIABLE) {
        assert(!staging);
        stgset(TRUE);           /* start stage-buffering */
        assert(stgidx==0);
        staging_start=stgidx;
      } /* if */
      markexpr(sLDECL,name,-declared*sizeof(cell)); /* mark for better optimization */
      modstk(-(int)size*sizeof(cell));
      assert(curfunc!=NULL);
      assert((curfunc->usage & uNATIVE)==0);
      if (curfunc->x.stacksize<declared+1)
        curfunc->x.stacksize=declared+1;  /* +1 for PROC opcode */
    } /* if */
    /* now that we have reserved memory for the variable, we can proceed
     * to initialize it */
    assert(sym!=NULL);          /* we declared it, it must be there */
    if (is_slice)
      sym->flags|=flagSLICE;
    if (is_string)
      sym->flags|=flagSTRING;
    sym->strict_type=(char)((ident==iVARIABLE) ? stype : stNONE);
    sym->class_id=(ident==iVARIABLE && stype==stCLASS) ? cid : 0;
    if (own_mode != owNONE) {
      if (ident != iVARIABLE || (fstatic && own_mode == owBORROWED)) {
        error(313,name);
      } else if (fstatic) {
        sym->own_mode=owOWNED;
        sym->own_mut=0;
        sym->own_const=0;
        sym->own_decl_line=fline;
        sym->own_decl_file=diag_find_file(inpfname);
      } else {
        own_register(sym, own_mode, own_mut, own_const);
      }
    }
    if (fconst)
      sym->usage|=uCONST;
    if (!fstatic) {             /* static variables already initialized */
      if (ident==iVARIABLE) {
        /* simple variable, also supports initialization */
        int ctag = tag;         /* set to "tag" by default */
        int explicit_init=FALSE;/* is the variable explicitly initialized? */
        if (matchtoken('=')) {
          int allow_arr = (is_string || stype!=stNONE);
          sym->usage &= ~uDEFINE;   /* temporarily mark the variable as undefined to prevent
                                     * possible self-assignment through its initialization expression */
          doexpr(FALSE,FALSE,allow_arr,FALSE,&ctag,NULL,TRUE);
          /* Auto-infer class type for untyped "new p = new Player(...);" */
          if (stype==stANY && !was_explicit_any && sc_last_expr_strict_type==stCLASS && sc_last_expr_class_id>0) {
            stype=stCLASS;
            cid=sc_last_expr_class_id;
            sym->strict_type=stCLASS;
            sym->class_id=cid;
          } else if (sc_last_expr_is_file_read && stype==stJSON) {
            symbol *rtsym=findglb("__file_parse_auto",sGLOBAL);
            sc_need_slice_rt=TRUE;
            sc_need_json_rt=TRUE;
            pushreg(sPRI);
            pushval(sizeof(cell));
            if (rtsym!=NULL && rtsym->ident==iFUNCTN) {
              ffcall(rtsym,NULL,1);
              if (sc_status!=statSKIP)
                markusage(rtsym,uREAD);
            }
            sc_last_expr_strict_type=stJSON;
            sc_last_expr_is_string=FALSE;
            sc_last_expr_own_expr=oexFRESH;
            sc_last_expr_own_sym=NULL;
          } else if (sc_last_expr_is_json_elem && stype>=stINT && stype<=stSTRING) {
            emit_json_unbox(stype);
          } else if (stype>=stINT) {
            check_strict_type_ex(stype,cid,sc_last_expr_strict_type,sc_last_expr_class_id,ctag,sc_last_expr_ident,sc_last_expr_is_string);
          }
          if ((is_string || stype==stANY) && !sc_last_expr_is_string
              && (sc_last_expr_ident==iARRAY || sc_last_expr_ident==iREFARRAY)) {
            symbol *rtsym=findglb("__str_from_cstr",sGLOBAL);
            sc_need_slice_rt=TRUE;
            pushreg(sPRI);
            pushval(sizeof(cell));
            if (rtsym!=NULL && rtsym->ident==iFUNCTN) {
              ffcall(rtsym,NULL,1);
              if (sc_status!=statSKIP)
                markusage(rtsym,uREAD);
            } /* if */
            sc_last_expr_is_string=TRUE;
            sc_last_expr_own_expr=oexFRESH;
            sc_last_expr_own_sym=NULL;
          } /* if */
          sym->usage |= uDEFINE;
          explicit_init=TRUE;
          if (fconst && !is_slice && !is_string &&
              stype!=stJSON && stype!=stCLASS && stype!=stTASK &&
              sc_last_expr_ident==iCONSTEXPR &&
              (tag==0 || tag==pc_addtag("bool"))) {
            sym->has_constval=TRUE;
            sym->constval_init=sc_last_expr_constval;
          }
          if (!fstatic && stype==stCLASS && sc_last_expr_exact_class_id>0) {
            sym->exact_class_id=sc_last_expr_exact_class_id;
          }
          if (own_mode != owNONE || sc_last_expr_own_expr != oexNONE ||
              (sc_last_expr_own_sym != NULL && sc_last_expr_own_sym->own_mode != owNONE)) {
            own_check_store(sym, sc_last_expr_own_expr, sc_last_expr_own_sym);
          }
        } else {
          ldconst(0,sPRI);      /* uninitialized variable, set to zero */
        } /* if */
        /* now try to save the value (still in PRI) in the variable */
        lval.sym=sym;
        lval.ident=iVARIABLE;
        lval.constval=0;
        lval.tag=tag;
        if (stype==stNONE)
          check_userop(NULL,ctag,lval.tag,2,NULL,&ctag);
        store(&lval);
        markexpr(sEXPR,NULL,0); /* full expression ends after the store */
        assert(staging);        /* end staging phase (optimize expression) */
        stgout(staging_start);
        stgset(FALSE);
        if (stype==stNONE)
          check_tagmismatch(tag,ctag,TRUE,-1);
        /* if the variable was not explicitly initialized, reset the
         * "uWRITTEN" flag that store() set */
        if (!explicit_init)
          sym->usage &= ~uWRITTEN;
      } else {
        /* an array */
        assert(cur_lit>=0 && cur_lit<=litidx && litidx<=litmax);
        assert(size>0 && size>=sym->dim.array.length);
        assert(numdim>1 || size==sym->dim.array.length);
        /* final literal values that are zero make no sense to put in the literal
         * pool, because values get zero-initialized anyway; we check for this,
         * because users often explicitly initialize strings to ""
         */
        while (litidx>cur_lit && litq[litidx-1]==0)
          litidx--;
        /* if the array is not completely filled, set all values to zero first */
        if (litidx-cur_lit<size && (ucell)size<CELL_MAX)
          fillarray(sym,size*sizeof(cell),0);
        if (cur_lit<litidx) {
          /* check whether the complete array is set to a single value; if
           * it is, more compact code can be generated */
          cell first=litq[cur_lit];
          int i;
          for (i=cur_lit; i<litidx && litq[i]==first; i++)
            /* nothing */;
          if (i==litidx) {
            /* all values are the same */
            fillarray(sym,(litidx-cur_lit)*sizeof(cell),first);
            litidx=cur_lit;     /* reset literal table */
          } else {
            /* copy the literals to the array */
            ldconst((cur_lit+glb_declared)*sizeof(cell),sPRI);
            copyarray(sym,(litidx-cur_lit)*sizeof(cell));
          } /* if */
        } /* if */
      } /* if */
    } /* if */
  } while (matchtoken(',')); /* enddo */   /* more? */
  needtoken(tTERM);    /* if not comma, must be semicolumn */
  return ident;
}

/* this function returns the maximum value for a cell in case of an error
 * (invalid dimension).
 */
static cell calc_arraysize(int dim[],int numdim,int cur)
{
  cell subsize;
  ucell newsize;

  /* the return value is in cells, not bytes */
  assert(cur>=0 && cur<=numdim);
  if (cur==numdim)
    return 0;
  subsize=calc_arraysize(dim,numdim,cur+1);
  newsize=dim[cur]+dim[cur]*subsize;
  if (newsize==0)
    return 0;
  if ((ucell)subsize>=CELL_MAX || newsize>=CELL_MAX || newsize<(ucell)subsize
      || newsize*sizeof(cell)>=CELL_MAX)
    return CELL_MAX;
  return newsize;
}

static void adjust_indirectiontables(int dim[],int numdim,int startlit,
                                     constvalue_root *lastdim,int *skipdim)
{
static int base;
  int cur;
  int i,d;
  cell accum;
  cell size;

  assert(startlit==-1 || startlit>=0 && startlit<=litidx);
  base=startlit;
  size=1;
  for (cur=0; cur<numdim-1; cur++) {
    /* 2 or more dimensions left, fill in an indirection vector */
    if (dim[cur+1]>0) {
      for (i=0; i<size; i++)
        for (d=0; d<dim[cur]; d++)
          litq[base++]=(size*dim[cur]+(dim[cur+1]-1)*(dim[cur]*i+d)) * sizeof(cell);
    } else {
      /* final dimension is variable length */
      constvalue *ld;
      assert(dim[cur+1]==0);
      assert(lastdim!=NULL);
      assert(skipdim!=NULL);
      accum=0;
      for (i=0; i<size; i++) {
        /* skip the final dimension sizes for all earlier major dimensions */
        for (d=0,ld=lastdim->first; d<*skipdim; d++,ld=ld->next) {
          assert(ld!=NULL);
        } /* for */
        for (d=0; d<dim[cur]; d++) {
          assert(ld!=NULL);
          assert(strtol(ld->name,NULL,16)==d);
          litq[base++]=(size*dim[cur]+accum) * sizeof(cell);
          accum+=ld->value-1;
          *skipdim+=1;
          ld=ld->next;
        } /* for */
      } /* for */
    } /* if */
    size*=dim[cur];
  } /* for */
}

/*  initials
 *
 *  Initialize global objects and local arrays.
 *    size==array cells (count), if 0 on input, the routine counts the number of elements
 *    tag==required tagname id (not the returned tag)
 *
 *  Global references: litidx (altered)
 */
static void initials(int ident,int tag,cell *size,int dim[],int numdim,
                     constvalue_root *enumroot)
{
  int ctag;
  cell tablesize;
  int curlit=litidx;
  int err=0;
  int i;

  if (!matchtoken('=')) {
    assert(ident!=iARRAY || numdim>0);
    if (ident==iARRAY) {
      assert(numdim>0 && numdim<=sDIMEN_MAX);
      for (i=0; i<numdim; i++) {
        if (dim[i]==0) {
          /* declared like "myvar[];" which is senseless (note: this *does* make
           * sense in the case of a iREFARRAY, which is a function parameter)
           */
          error(9); /* array has zero length -> invalid size */
          return;
        } /* if */
      } /* for */
      *size=calc_arraysize(dim,numdim,0);
      if (*size==(cell)CELL_MAX) {
        error(9);       /* array is too big -> invalid size */
        return;
      } /* if */
      /* first reserve space for the indirection vectors of the array, then
       * adjust it to contain the proper values
       * (do not use dumpzero(), as it bypasses the literal queue)
       */
      for (tablesize=calc_arraysize(dim,numdim-1,0); tablesize>0; tablesize--)
        litadd(0);
      if (dim[numdim-1]!=0)     /* error 9 has already been given */
        adjust_indirectiontables(dim,numdim,curlit,NULL,NULL);
    } /* if */
    return;
  } /* if */

  if (ident==iVARIABLE) {
    int was_str=FALSE;
    assert(*size==1);
    if (matchtoken(tSTRING)) {
      was_str=TRUE;
      if (sc_init_strict_type>=stINT && sc_init_strict_type!=stSTRING) {
        error(94,strict_type_name(sc_init_strict_type),"string");
      } else {
        error(6);         /* must be assigned to an array */
      }
      litidx=1;
      ctag=0;
    } else {
      init(ident,&ctag,NULL);
    }
    if (!was_str) {
      if (sc_init_strict_type>=stINT)
        check_strict_type(sc_init_strict_type,stNONE,ctag,iCONSTEXPR,FALSE);
      else if (sc_init_strict_type!=stANY)
        check_tagmismatch(tag,ctag,TRUE,-1);
    }
  } else {
    assert(numdim>0);
    if (numdim==1) {
      *size=initvector(ident,tag,dim[0],litidx,FALSE,enumroot,NULL);
    } else {
      int errorfound=FALSE;
      int counteddim[sDIMEN_MAX];
      int idx;
      constvalue_root lastdim = { NULL, NULL};     /* sizes of the final dimension */
      int skipdim=0;

      /* check if size specified for all dimensions */
      for (idx=0; idx<numdim; idx++)
        if (dim[idx]==0)
          break;
      /* already reserve space for the indirection tables (for an array with
       * known dimensions)
       * (do not use dumpzero(), as it bypasses the literal queue)
       */
      if(idx==numdim)
        *size=calc_arraysize(dim,numdim,0);
      else
        *size=0; /* size of one or more dimensions is unknown */
      for (tablesize=calc_arraysize(dim,numdim-1,0); tablesize>0; tablesize--)
        litadd(0);
      /* now initialize the sub-arrays */
      memset(counteddim,0,sizeof counteddim);
      initarray(ident,tag,dim,numdim,0,curlit,counteddim,&lastdim,enumroot,&errorfound);
      /* check the specified array dimensions with the initialler counts */
      for (idx=0; idx<numdim-1; idx++) {
        if (dim[idx]==0) {
          dim[idx]=counteddim[idx];
        } else if (counteddim[idx]<dim[idx]) {
          error(52);            /* array is not fully initialized */
          err++;
        } else if (counteddim[idx]>dim[idx]) {
          error(18);            /* initialization data exceeds declared size */
          err++;
        } /* if */
      } /* for */
      if (numdim>1 && dim[numdim-1]==0) {
        /* also look whether, by any chance, all "counted" final dimensions are
         * the same value; if so, we can store this
         */
        constvalue *ld=lastdim.first;
        int d,match;
        for (d=0; d<dim[numdim-2]; d++) {
          assert(ld!=NULL);
          assert(strtol(ld->name,NULL,16)==d);
          if (d==0)
            match=ld->value;
          else if (match!=ld->value)
            break;
          ld=ld->next;
        } /* for */
        if (d==dim[numdim-2])
          dim[numdim-1]=match;
      } /* if */
      /* after all arrays have been initalized, we know the (major) dimensions
       * of the array and we can properly adjust the indirection vectors
       */
      if (err==0)
        adjust_indirectiontables(dim,numdim,curlit,&lastdim,&skipdim);
      delete_consttable(&lastdim);  /* clear list of minor dimension sizes */
    } /* if */
  } /* if */

  if (*size==0)
    *size=litidx-curlit;        /* number of elements defined */
}

static cell initarray(int ident,int tag,int dim[],int numdim,int cur,
                      int startlit,int counteddim[],constvalue_root *lastdim,
                      constvalue_root *enumroot,int *errorfound)
{
  cell dsize,totalsize;
  int idx,idx_ellips,vidx,do_insert;
  int abortparse;
  int curlit;
  int prev1_idx=-1,prev2_idx=-1;

  assert(cur>=0 && cur<numdim);
  assert(startlit>=0);
  assert(cur+2<=numdim);        /* there must be 2 dimensions or more to do */
  assert(errorfound!=NULL && *errorfound==FALSE);
  totalsize=0;
  needtoken('{');
  for (do_insert=0,idx=0; idx<=cur; idx++) {
    if (dim[idx]==0) {
      do_insert=TRUE;
      break;
    } /* if */
  } /* for */
  for (idx=0,abortparse=FALSE; !abortparse; idx++) {
    /* In case the major dimension is zero, we need to store the offset
     * to the newly detected sub-array into the indirection table; i.e.
     * this table needs to be expanded and updated.
     * In the current design, the indirection vectors for a multi-dimensional
     * array are adjusted after parsing all initiallers. Hence, it is only
     * necessary at this point to reserve space for an extra cell in the
     * indirection vector.
     */
    if (do_insert) {
      litinsert(0,startlit);
    } else if (idx>=dim[cur]) {
      error(18);                /* initialization data exceeds array size */
      break;
    } /* if */
    if (cur+2<numdim) {
      dsize=initarray(ident,tag,dim,numdim,cur+1,startlit,counteddim,
                      lastdim,enumroot,errorfound);
    } else {
      curlit=litidx;
      if (matchtoken(tELLIPS)!=0) {
        /* found an ellipsis; fill up the rest of the array with a series
         * of one-dimensional arrays ("2d ellipsis")
         */
        if (prev1_idx!=-1) {
          for (idx_ellips=1; idx < dim[cur]; idx++, idx_ellips++) {
            for (vidx=0; vidx < dsize; vidx++) {
              if (prev2_idx!=-1)
                litadd(litq[prev1_idx+vidx]+idx_ellips*(litq[prev1_idx+vidx]-litq[prev2_idx+vidx]));
              else
                litadd(litq[prev1_idx+vidx]);
            } /* for */
            append_constval(lastdim,itoh(idx),dsize,0);
          } /* for */
          idx--;
        } else
          error(41);            /* invalid ellipsis, array size unknown */
      } else {
        prev2_idx=prev1_idx;
        prev1_idx=litidx;
        dsize=initvector(ident,tag,dim[cur+1],curlit,TRUE,enumroot,errorfound);
        /* The final dimension may be variable length. We need to save the
         * lengths of the final dimensions in order to set the indirection
         * vectors for the next-to-last dimension.
         */
        append_constval(lastdim,itoh(idx),dsize,0);
      } /* if */
    } /* if */
    totalsize+=dsize;
    if (*errorfound || !matchtoken(','))
      abortparse=TRUE;
  } /* for */
  needtoken('}');
  assert(counteddim!=NULL);
  if (counteddim[cur]>0) {
    if (idx<counteddim[cur])
      error(52);                /* array is not fully initialized */
    else if (idx>counteddim[cur])
      error(18);                /* initialization data exceeds declared size */
  } /* if */
  counteddim[cur]=idx;

  return totalsize+dim[cur];    /* size of sub-arrays + indirection vector */
}

/*  initvector
 *  Initialize a single dimensional array
 */
static cell initvector(int ident,int tag,cell size,int startlit,int fillzero,
                       constvalue_root *enumroot,int *errorfound)
{
  cell prev1=0,prev2=0;
  int ellips=FALSE;
  int rtag,ctag;

  assert(ident==iARRAY || ident==iREFARRAY);
  if (matchtoken('{')) {
    constvalue *enumfield=(enumroot!=NULL) ? enumroot->first : NULL;
    do {
      int fieldlit=litidx;
      int matchbrace,i;
      if (matchtoken('}')) {    /* to allow for trailing ',' after the initialization */
        lexpush();
        break;
      } /* if */
      if ((ellips=matchtoken(tELLIPS))!=0)
        break;
      /* for enumeration fields, allow another level of braces ("{...}") */
      matchbrace=0;             /* preset */
      ellips=0;
      if (enumfield!=NULL)
        matchbrace=matchtoken('{');
      for ( ;; ) {
        prev2=prev1;
        prev1=init(ident,&ctag,errorfound);
        if (!matchbrace)
          break;
        if ((ellips=matchtoken(tELLIPS))!=0)
          break;
        if (!matchtoken(',')) {
          needtoken('}');
          break;
        } /* for */
      } /* for */
      /* if this array is based on an enumeration, fill the "field" up with
       * zeros, and toggle the tag
       */
      if (enumroot!=NULL && enumfield==NULL)
        error(227);             /* more initiallers than enum fields */
      rtag=tag;                 /* preset, may be overridden by enum field tag */
      if (enumfield!=NULL) {
        cell step;
        int cmptag=enumfield->index;
        symbol *symfield=findconst(enumfield->name,&cmptag);
        if (cmptag>1)
          error(91,enumfield->name); /* ambiguous constant, needs tag override */
        assert(symfield!=NULL);
        assert(fieldlit<litidx);
        if (litidx-fieldlit>symfield->dim.array.length)
          error(228);           /* length of initialler exceeds size of the enum field */
        if (ellips) {
          step=prev1-prev2;
        } else {
          step=0;
          prev1=0;
        } /* if */
        for (i=litidx-fieldlit; i<symfield->dim.array.length; i++) {
          prev1+=step;
          litadd(prev1);
        } /* for */
        rtag=symfield->x.tags.index;  /* set the expected tag to the index tag */
        enumfield=enumfield->next;
      } /* if */
      check_tagmismatch(rtag,ctag,TRUE,-1);
    } while (matchtoken(',')); /* do */
    needtoken('}');
  } else {
    init(ident,&ctag,errorfound);
    check_tagmismatch(tag,ctag,TRUE,-1);
  } /* if */
  /* fill up the literal queue with a series */
  if (ellips) {
    cell step=((litidx-startlit)==1) ? (cell)0 : prev1-prev2;
    if (size==0 || (litidx-startlit)==0)
      error(41);                /* invalid ellipsis, array size unknown */
    else if ((litidx-startlit)==(int)size)
      error(18);                /* initialisation data exceeds declared size */
    while ((litidx-startlit)<(int)size) {
      prev1+=step;
      litadd(prev1);
    } /* while */
  } /* if */
  if (fillzero && size>0) {
    while ((litidx-startlit)<(int)size)
      litadd(0);
  } /* if */
  if (size==0) {
    size=litidx-startlit;         /* number of elements defined */
  } else if (litidx-startlit>(int)size) { /* e.g. "myvar[3]={1,2,3,4};" */
    error(18);                  /* initialisation data exceeds declared size */
    litidx=(int)size+startlit;    /* avoid overflow in memory moves */
  } /* if */
  return size;
}

/*  init
 *
 *  Evaluate one initializer.
 */
static cell init(int ident,int *tag,int *errorfound)
{
  cell i = 0;

  if (matchtoken(tSTRING)){
    /* lex() automatically stores strings in the literal table (and
     * increases "litidx")
     */
    if (ident==iVARIABLE) {
      error(6);         /* must be assigned to an array */
      litidx=1;         /* reset literal queue */
    } /* if */
    *tag=0;
  } else {
    int startlit = litidx;
    if (constexpr(&i,tag,NULL)){
      litidx = startlit;
      litadd(i);          /* store expression result in literal table */
    } else {
      litidx = startlit;
      if (errorfound!=NULL)
        *errorfound=TRUE;
    } /* if */
  } /* if */
  return i;
}

/*  needsub
 *
 *  Get required array size
 */
static cell needsub(int *tag,constvalue_root **enumroot)
{
  cell val;
  symbol *sym;

  assert(tag!=NULL);
  *tag=0;
  if (enumroot!=NULL)
    *enumroot=NULL;         /* preset */
  if (matchtoken(']'))      /* we have already seen "[" */
    return 0;               /* zero size (like "char msg[]") */

  constexpr(&val,tag,&sym); /* get value (must be constant expression) */
  if (val<0) {
    error(9);               /* negative array size is invalid; assumed zero */
    val=0;
  } /* if */
  needtoken(']');

  if (enumroot!=NULL) {
    /* get the field list for an enumeration */
    assert(*enumroot==NULL);/* should have been preset */
    assert(sym==NULL || sym->ident==iCONSTEXPR);
    if (sym!=NULL && (sym->usage & uENUMROOT)==uENUMROOT) {
      assert(sym->dim.enumlist!=NULL);
      *enumroot=sym->dim.enumlist;
    } /* if */
  } /* if */

  return val;               /* return array size */
}

/*  decl_const  - declare a single constant
 *
 */
static void decl_const(int vclass)
{
  char constname[sNAMEMAX+1];
  cell val;
  char *str;
  int tag,exprtag;
  int symbolline;
  symbol *sym;

  insert_docstring_separator();         /* see comment in newfunc() */
  do {
    tag=pc_addtag(NULL);
    if (lex(&val,&str)!=tSYMBOL)        /* read in (new) token */
      error(20,str);                    /* invalid symbol name */
    symbolline=fline;                   /* save line where symbol was found */
    strcpy(constname,str);              /* save symbol name */
    if (vclass==sGLOBAL && sc_namespace[0]!='\0')
      ns_mangle(constname,sizeof constname,constname);
    needtoken('=');
    constexpr(&val,&exprtag,NULL);      /* get value */
    /* add_constant() checks for duplicate definitions */
    check_tagmismatch(tag,exprtag,FALSE,symbolline);
    sym=add_constant(constname,val,vclass,tag);
    if (sym!=NULL)
      sc_attachdocumentation(sym);/* attach any documenation to the constant */
  } while (matchtoken(',')); /* enddo */   /* more? */
  needtoken(tTERM);
}

/*  decl_enum   - declare enumerated constants
 *
 */
static void decl_enum(int vclass,int fstatic)
{
  char enumname[sNAMEMAX+1],constname[sNAMEMAX+1];
  cell val,value,size;
  char *str;
  int tag,explicittag;
  cell increment,multiplier;
  constvalue_root *enumroot=NULL;
  symbol *enumsym=NULL;
  short filenum;

  filenum=fcurrent;

  /* get an explicit tag, if any (we need to remember whether an explicit
   * tag was passed, even if that explicit tag was "_:", so we cannot call
   * pc_addtag() here
   */
  if (lex(&val,&str)==tLABEL) {
    tag=pc_addtag(str);
    explicittag=TRUE;
  } else {
    lexpush();
    tag=0;
    explicittag=FALSE;
  } /* if */

  /* get optional enum name (also serves as a tag if no explicit tag was set) */
  if (lex(&val,&str)==tSYMBOL) {        /* read in (new) token */
    strcpy(enumname,str);               /* save enum name (last constant) */
    if (!explicittag)
      tag=pc_addtag(enumname);
  } else {
    lexpush();                          /* analyze again */
    enumname[0]='\0';
  } /* if */

  /* get increment and multiplier */
  increment=1;
  multiplier=1;
  if (matchtoken('(')) {
    if (matchtoken(taADD)) {
      constexpr(&increment,NULL,NULL);
    } else if (matchtoken(taMULT)) {
      constexpr(&multiplier,NULL,NULL);
    } else if (matchtoken(taSHL)) {
      constexpr(&val,NULL,NULL);
      while (val-->0)
        multiplier*=2;
    } /* if */
    needtoken(')');
  } /* if */

  if (!strempty(enumname)) {
    if (vclass==sGLOBAL && sc_namespace[0]!='\0')
      ns_mangle(enumname,sizeof enumname,enumname);
    /* already create the root symbol, so the fields can have it as their "parent" */
    enumsym=add_constant(enumname,0,vclass,tag);
    if (enumsym!=NULL) {
      enumsym->usage |= uENUMROOT;
      if (fstatic)
        enumsym->fnumber=filenum;
    }
    /* start a new list for the element names */
    if ((enumroot=(constvalue_root*)malloc(sizeof(constvalue_root)))==NULL)
      error(103);                       /* insufficient memory (fatal error) */
    memset(enumroot,0,sizeof(constvalue_root));
  } /* if */

  needtoken('{');
  /* go through all constants */
  value=0;                              /* default starting value */
  do {
    int idxtag,fieldtag;
    symbol *sym;
    if (matchtoken('}')) {              /* quick exit if '}' follows ',' */
      lexpush();
      break;
    } /* if */
    idxtag=(enumname[0]=='\0') ? tag : pc_addtag(NULL); /* optional explicit item tag */
    if (needtoken(tSYMBOL)) {           /* read in (new) token */
      tokeninfo(&val,&str);             /* get the information */
      strcpy(constname,str);            /* save symbol name */
      if (vclass==sGLOBAL && sc_namespace[0]!='\0')
        ns_mangle(constname,sizeof constname,constname);
    } else {
      constname[0]='\0';
    } /* if */
    size=increment;                     /* default increment of 'val' */
    fieldtag=0;                         /* default field tag */
    if (matchtoken('[')) {
      constexpr(&size,&fieldtag,NULL);  /* get size */
      needtoken(']');
    } /* if */
    if (matchtoken('='))
      constexpr(&value,NULL,NULL);      /* get value */
    /* add_constant() checks whether a variable (global or local) or
     * a constant with the same name already exists
     */
    sym=add_constant(constname,value,vclass,tag);
    if (sym==NULL)
      continue;                         /* error message already given */
    /* set the item tag and the item size, for use in indexing arrays */
    sym->x.tags.index=idxtag;
    sym->x.tags.field=fieldtag;
    sym->dim.array.length=size;
    sym->dim.array.level=0;
    sym->parent=enumsym;
    if (enumsym)
      enumsym->child=sym;

    if (fstatic)
      sym->fnumber=filenum;

    /* add the constant to a separate list as well */
    if (enumroot!=NULL) {
      sym->usage |= uENUMFIELD;
      append_constval(enumroot,constname,value,tag);
    } /* if */
    if (multiplier==1)
      value+=size;
    else
      value*=size*multiplier;
  } while (matchtoken(','));
  needtoken('}');       /* terminates the constant list */
  matchtoken(';');      /* eat an optional ; */

  /* set the enum name to the "next" value (typically the last value plus one) */
  if (enumsym!=NULL) {
    assert((enumsym->usage & uENUMROOT)!=0);
    enumsym->addr=value;
    /* assign the constant list */
    assert(enumroot!=NULL);
    enumsym->dim.enumlist=enumroot;
    sc_attachdocumentation(enumsym);  /* attach any documenation to the enumeration */
  } /* if */
}

static int getstates(const char *funcname)
{
  char fsaname[sNAMEMAX+1],statename[sNAMEMAX+1];
  cell val;
  char *str;
  constvalue *automaton;
  constvalue *state;
  int fsa,islabel;
  int *list;
  int count,listsize,state_id;

  if (!matchtoken('<'))
    return 0;
  if (matchtoken('>'))
    return -1;          /* special construct: all other states (fall-back) */

  count=0;
  listsize=0;
  list=NULL;
  fsa=-1;

  do {
    if (!(islabel=matchtoken(tLABEL)) && !needtoken(tSYMBOL))
      break;
    tokeninfo(&val,&str);
    assert(strlen(str)<sizeof fsaname);
    strcpy(fsaname,str);  /* assume this is the name of the automaton */
    if (islabel || matchtoken(':')) {
      /* token is an automaton name, add the name and get a new token */
      if (!needtoken(tSYMBOL))
        break;
      tokeninfo(&val,&str);
      assert(strlen(str)<sizeof statename);
      strcpy(statename,str);
    } else {
      /* the token was the state name (part of an anynymous automaton) */
      assert(strlen(fsaname)<sizeof statename);
      strcpy(statename,fsaname);
      fsaname[0]='\0';
    } /* if */
    if (fsa<0 || fsaname[0]!='\0') {
      automaton=automaton_add(fsaname);
      assert(automaton!=NULL);
      if (fsa>=0 && automaton->index!=fsa)
        error(83,funcname); /* multiple automatons for a single function/variable */
      fsa=automaton->index;
    } /* if */
    state=state_add(statename,fsa);
    /* add this state to the state combination list (it will be attached to the
     * automaton later) */
    state_buildlist(&list,&listsize,&count,(int)state->value);
  } while (matchtoken(','));
  needtoken('>');

  if (count>0) {
    assert(automaton!=NULL);
    assert(fsa>=0);
    state_id=state_addlist(list,count,fsa);
    assert(state_id>0);
  } else {
    /* error is already given */
    state_id=0;
  } /* if */
  free(list);

  return state_id;
}

static void attachstatelist(symbol *sym, int state_id)
{
  assert(sym!=NULL);
  if ((sym->usage & uDEFINE)!=0 && (sym->states==NULL || state_id==0))
    error(21,sym->name); /* function already defined, either without states or the current definition has no states */

  if (state_id!=0) {
    /* add the state list id */
    constvalue *stateptr;
    if (sym->states==NULL) {
      if ((sym->states=(constvalue_root*)malloc(sizeof(constvalue_root)))==NULL)
        error(103);             /* insufficient memory (fatal error) */
      memset(sym->states,0,sizeof(constvalue_root));
    } /* if */
    /* see whether the id already exists (add new state only if it does not
     * yet exist
     */
    assert(sym->states!=NULL);
    for (stateptr=sym->states->first; stateptr!=NULL && stateptr->index!=state_id; stateptr=stateptr->next)
      /* nothing */;
    assert(state_id<=SHRT_MAX);
    if (stateptr==NULL)
      append_constval(sym->states,"",code_idx,(short)state_id);
    else if (stateptr->value==0)
      stateptr->value=code_idx;
    else
      error(84,sym->name);
    /* also check for another conflicting situation: a fallback function
     * without any states
     */
    if (state_id==-1 && sc_status!=statFIRST) {
      /* in the second round, all states should have been accumulated */
      assert(sym->states!=NULL);
      for (stateptr=sym->states->first; stateptr!=NULL && stateptr->index==-1; stateptr=stateptr->next)
        /* nothing */;
      if (stateptr==NULL)
        error(85,sym->name);      /* no states are defined for this function */
    } /* if */
  } /* if */
}

/*
 *  Finds a function in the global symbol table or creates a new entry.
 *  It does some basic processing and error checking.
 */
SC_FUNC symbol *fetchfunc(char *name,int tag)
{
  symbol *sym;

  if ((sym=findglb(name,sGLOBAL))!=0) {   /* already in symbol table? */
    if (sym->ident!=iFUNCTN) {
      error(21,name);                     /* yes, but not as a function */
      return NULL;                        /* make sure the old symbol is not damaged */
    } else if ((sym->usage & uNATIVE)!=0) {
      error(21,name);                     /* yes, and it is a native */
    } /* if */
    assert(sym->vclass==sGLOBAL);
    if ((sym->usage & uPROTOTYPED)!=0 && sym->tag!=tag && !(tag==0 && sym->strict_type!=stNONE))
      error(25);                          /* mismatch from earlier prototype */
    if ((sym->usage & uDEFINE)==0) {
      /* as long as the function stays undefined, update the address and the tag */
      if (sym->states==NULL)
        sym->addr=code_idx;
      sym->tag=tag;
    } /* if */
  } else {
    /* don't set the "uDEFINE" flag; it may be a prototype */
    sym=addsym(name,code_idx,iFUNCTN,sGLOBAL,tag,0);
    assert(sym!=NULL);          /* fatal error 103 must be given on error */
    /* assume no arguments */
    sym->dim.arglist=(arginfo*)calloc(1,sizeof(arginfo));
    /* set library ID to NULL (only for native functions) */
    sym->x.lib=NULL;
    /* set the required stack size to zero (only for non-native functions) */
    sym->x.stacksize=1;         /* 1 for PROC opcode */
  } /* if */
  if (pc_deprecate!=NULL) {
    assert(sym!=NULL);
    sym->flags|=flagDEPRECATED;
    if (sc_status==statWRITE) {
      if (sym->documentation!=NULL) {
        free(sym->documentation);
        sym->documentation=NULL;
      } /* if */
      sym->documentation=pc_deprecate;
    } else {
      free(pc_deprecate);
    } /* if */
    pc_deprecate=NULL;
  } /* if */

  return sym;
}

/* This routine adds symbolic information for each argument.
 */
static void define_args(void)
{
  symbol *sym;

  /* At this point, no local variables have been declared. All
   * local symbols are function arguments.
   */
  sym=loctab.next;
  while (sym!=NULL) {
    assert(sym->ident!=iLABEL);
    assert(sym->vclass==sLOCAL);
    markexpr(sLDECL,sym->name,sym->addr); /* mark for better optimization */
    sym=sym->next;
  } /* while */
}

static int operatorname(char *name)
{
  int opertok;
  char *str;
  cell val;

  assert(name!=NULL);

  /* check the operator */
  opertok=lex(&val,&str);
  switch (opertok) {
  case '+':
  case '-':
  case '*':
  case '/':
  case '%':
  case '>':
  case '<':
  case '!':
  case '~':
  case '=':
    name[0]=(char)opertok;
    name[1]='\0';
    break;
  case tINC:
    strcpy(name,"++");
    break;
  case tDEC:
    strcpy(name,"--");
    break;
  case tlEQ:
    strcpy(name,"==");
    break;
  case tlNE:
    strcpy(name,"!=");
    break;
  case tlLE:
    strcpy(name,"<=");
    break;
  case tlGE:
    strcpy(name,">=");
    break;
  default:
    name[0]='\0';
    error(7);           /* operator cannot be redefined (or bad operator name) */
    return 0;
  } /* switch */

  return opertok;
}

static int operatoradjust(int opertok,symbol *sym,char *opername,int resulttag)
{
  int tags[2]={0,0};
  int count=0;
  arginfo *arg;
  char tmpname[sNAMEMAX+1];
  symbol *oldsym;

  if (opertok==0)
    return TRUE;

  assert(sym!=NULL && sym->ident==iFUNCTN && sym->dim.arglist!=NULL);
  /* count arguments and save (first two) tags */
  while (arg=&sym->dim.arglist[count], arg->ident!=0) {
    if (count<2) {
      if (arg->numtags>1)
        error(65,count+1);  /* function argument may only have a single tag */
      else if (arg->numtags==1)
        tags[count]=arg->tags[0];
    } /* if */
    if (opertok=='~' && count==0) {
      if (arg->ident!=iREFARRAY)
        error(73,arg->name);/* must be an array argument */
    } else {
      if (arg->ident!=iVARIABLE)
        error(66,arg->name);/* must be non-reference argument */
    } /* if */
    if (arg->hasdefault)
      error(59,arg->name);  /* arguments of an operator may not have a default value */
    count++;
  } /* while */

  /* for '!', '++' and '--', count must be 1
   * for '-', count may be 1 or 2
   * for '=', count must be 1, and the resulttag is also important
   * for all other (binary) operators and the special '~' operator, count must be 2
   */
  switch (opertok) {
  case '!':
  case '=':
  case tINC:
  case tDEC:
    if (count!=1)
      error(62);      /* number or placement of the operands does not fit the operator */
    break;
  case '-':
    if (count!=1 && count!=2)
      error(62);      /* number or placement of the operands does not fit the operator */
    break;
  default:
    if (count!=2)
      error(62);      /* number or placement of the operands does not fit the operator */
  } /* switch */

  if (tags[0]==0 && ((opertok!='=' && tags[1]==0) || (opertok=='=' && resulttag==0)))
    error(64);        /* cannot change predefined operators */

  /* change the operator name */
  assert(!strempty(opername));
  operator_symname(tmpname,opername,tags[0],tags[1],count,resulttag);
  if ((oldsym=findglb(tmpname,sGLOBAL))!=NULL) {
    int i;
    if ((oldsym->usage & uDEFINE)!=0) {
      char errname[2*sNAMEMAX+16];
      funcdisplayname(errname,tmpname);
      error(21,errname);        /* symbol already defined */
    } /* if */
    sym->usage|=oldsym->usage;  /* copy flags from the previous definition */
    for (i=0; i<oldsym->numrefers; i++)
      if (oldsym->refer[i]!=NULL)
        refer_symbol(sym,oldsym->refer[i]);
    delete_symbol(&glbtab,oldsym);
  } /* if */
  rename_symbol(sym,tmpname);

  /* operators should return a value, except the '~' operator */
  if (opertok!='~')
    sym->usage |= uRETVALUE;

  return TRUE;
}

static int check_operatortag(int opertok,int resulttag,char *opername)
{
  assert(opername!=NULL && !strempty(opername));
  switch (opertok) {
  case '!':
  case '<':
  case '>':
  case tlEQ:
  case tlNE:
  case tlLE:
  case tlGE:
    if (resulttag!=pc_addtag("bool")) {
      error(63,opername,"bool:"); /* operator X requires a "bool:" result tag */
      return FALSE;
    } /* if */
    break;
  case '~':
    if (resulttag!=0) {
      error(63,opername,"_:");    /* operator "~" requires a "_:" result tag */
      return FALSE;
    } /* if */
    break;
  } /* switch */
  return TRUE;
}

static char *tag2str(char *dest,int tag)
{
  tag &= TAGMASK;
  assert(tag>=0);
  sprintf(dest,"0%x",tag);
  return isdigit(dest[1]) ? &dest[1] : dest;
}

SC_FUNC char *operator_symname(char *symname,char *opername,int tag1,int tag2,int numtags,int resulttag)
{
  char tagstr1[10], tagstr2[10];
  int opertok;

  assert(numtags>=1 && numtags<=2);
  opertok= (opername[1]=='\0') ? opername[0] : 0;
  if (opertok=='=')
    sprintf(symname,"%s%s%s",tag2str(tagstr1,resulttag),opername,tag2str(tagstr2,tag1));
  else if (numtags==1 || opertok=='~')
    sprintf(symname,"%s%s",opername,tag2str(tagstr1,tag1));
  else
    sprintf(symname,"%s%s%s",tag2str(tagstr1,tag1),opername,tag2str(tagstr2,tag2));
  return symname;
}

static int parse_funcname(char *fname,int *tag1,int *tag2,char *opname)
{
  char *ptr,*name;
  int unary;

  /* tags are only positive, so if the function name starts with a '-',
   * the operator is an unary '-' or '--' operator.
   */
  if (*fname=='-') {
    *tag1=0;
    unary=TRUE;
    ptr=fname;
  } else {
    *tag1=(int)strtol(fname,&ptr,16);
    unary= ptr==fname;  /* unary operator if it doesn't start with a tag name */
  } /* if */
  assert(!unary || *tag1==0);
  assert(*ptr!='\0');
  for (name=opname; !isdigit(*ptr); )
    *name++ = *ptr++;
  *name='\0';
  *tag2=(int)strtol(ptr,NULL,16);
  return unary;
}

static constvalue *find_tag_byval(int tag)
{
  constvalue *tagsym;
  tagsym=find_constval_byval(&tagname_tab,tag & ~PUBLICTAG);
  if (tagsym==NULL)
    tagsym=find_constval_byval(&tagname_tab,tag | PUBLICTAG);
  return tagsym;
}

SC_FUNC void check_index_tagmismatch(char *symname,int expectedtag,int actualtag,int allowcoerce,int errline)
{
  assert(symname!=NULL);
  if (!matchtag(expectedtag,actualtag,allowcoerce)) {
    constvalue *tagsym;
    char expected_tagname[sNAMEMAX+3]="none (\"_\"),",actual_tagname[sNAMEMAX+2]="none (\"_\")"; /* two extra characters for quotes */
    if(expectedtag!=0) {
      tagsym=find_tag_byval(expectedtag);
      sprintf(expected_tagname,"\"%s\",",(tagsym!=NULL) ? tagsym->name : "-unknown-");
    } /* if */
    if(actualtag!=0) {
      tagsym=find_tag_byval(actualtag);
      sprintf(actual_tagname,"\"%s\"",(tagsym!=NULL) ? tagsym->name : "-unknown-");
    } /* if */
    if(errline>0)
      errorset(sSETPOS,errline);
    error(229,symname,expected_tagname,actual_tagname); /* index tag mismatch */
    if(errline>0)
      errorset(sSETPOS,-1);
  } /* if */
}

SC_FUNC void check_tagmismatch(int formaltag,int actualtag,int allowcoerce,int errline)
{
  if (!matchtag(formaltag,actualtag,allowcoerce)) {
    constvalue *tagsym;
    char formal_tagname[sNAMEMAX+3]="none (\"_\"),",actual_tagname[sNAMEMAX+2]="none (\"_\")"; /* two extra characters for quotes */
    if(formaltag!=0) {
      tagsym=find_tag_byval(formaltag);
      sprintf(formal_tagname,"\"%s\",",(tagsym!=NULL) ? tagsym->name : "-unknown-");
    } /* if */
    if(actualtag!=0) {
      tagsym=find_tag_byval(actualtag);
      sprintf(actual_tagname,"\"%s\"",(tagsym!=NULL) ? tagsym->name : "-unknown-");
    } /* if */
    if(errline>0)
      errorset(sSETPOS,errline);
    error(213,"tag",formal_tagname,actual_tagname); /* tag mismatch */
    if(errline>0)
      errorset(sSETPOS,-1);
  } /* if */
}

SC_FUNC void check_tagmismatch_multiple(int formaltags[],int numtags,int actualtag,int errline)
{
  if (!checktag(formaltags, numtags, actualtag)) {
    int i;
    constvalue *tagsym;
    char formal_tagnames[sLINEMAX+1]="",actual_tagname[sNAMEMAX+2]="none (\"_\")";
    int notag_allowed=FALSE,add_comma=FALSE;
    size_t size;
    for (i=0; i<numtags; i++) {
      if(formaltags[i]!=0) {
        if((i+1)==numtags && add_comma==TRUE && notag_allowed==FALSE)
          strlcat(formal_tagnames,", or ",sizeof(formal_tagnames));
        else if(add_comma)
          strlcat(formal_tagnames,", ",sizeof(formal_tagnames));
        add_comma=TRUE;
        tagsym=find_tag_byval(formaltags[i]);
        size=snprintf(formal_tagnames,
                      sizeof(formal_tagnames),
                      "%s\"%s\"",
                      formal_tagnames,
                      (tagsym!=NULL) ? tagsym->name : "-unknown-");
        if(size>=sizeof(formal_tagnames))
          break;
      } else {
        notag_allowed=TRUE;
      } /* if */
    } /* for */
    if(notag_allowed==TRUE) {
      if(add_comma==TRUE)
        strlcat(formal_tagnames,", or ",sizeof(formal_tagnames));
      strlcat(formal_tagnames,"none (\"_\")",sizeof(formal_tagnames));
    } /* if */
    strlcat(formal_tagnames,(numtags==1) ? "," : ";",sizeof(formal_tagnames));
    if(actualtag!=0) {
      tagsym=find_tag_byval(actualtag);
      sprintf(actual_tagname,"\"%s\"",(tagsym!=NULL) ? tagsym->name : "-unknown-");
    } /* if */
    if(errline>0)
      errorset(sSETPOS,errline);
    error(213,(numtags==1) ? "tag" : "tags",formal_tagnames,actual_tagname); /* tag mismatch */
    if(errline>0)
      errorset(sSETPOS,-1);
  } /* if */
}

SC_FUNC char *funcdisplayname(char *dest,char *funcname)
{
  int tags[2];
  char opname[10];
  constvalue *tagsym[2];
  int unary;

  if (isalpha(*funcname) || *funcname=='_' || *funcname==PUBLIC_CHAR || *funcname=='\0') {
    if (dest!=funcname)
      strcpy(dest,funcname);
    return dest;
  } /* if */

  unary=parse_funcname(funcname,&tags[0],&tags[1],opname);
  tagsym[1]=find_tag_byval(tags[1]);
  assert(tagsym[1]!=NULL);
  if (unary) {
    sprintf(dest,"operator%s(%s:)",opname,tagsym[1]->name);
  } else {
    tagsym[0]=find_tag_byval(tags[0]);
    assert(tagsym[0]!=NULL);
    /* special case: the assignment operator has the return value as the 2nd tag */
    if (opname[0]=='=' && opname[1]=='\0')
      sprintf(dest,"%s:operator%s(%s:)",tagsym[0]->name,opname,tagsym[1]->name);
    else
      sprintf(dest,"operator%s(%s:,%s:)",opname,tagsym[0]->name,tagsym[1]->name);
  } /* if */
  return dest;
}

static void check_reparse(symbol *sym)
{
  /* if the function was used before being declared, and it has a tag for the
   * result, add a third pass (as second "skimming" parse) because the function
   * result may have been used with user-defined operators, which have now
   * been incorrectly flagged (as the return tag was unknown at the time of
   * the call)
   */
  if ((sym->usage & (uPROTOTYPED | uREAD))==uREAD && sym->tag!=0) {
    int curstatus=sc_status;
    sc_status=statWRITE;  /* temporarily set status to WRITE, so the warning isn't blocked */
    error(208);
    sc_status=curstatus;
    sc_reparse=TRUE;      /* must add another pass to "initial scan" phase */
  } /* if */
}

static void funcstub(int fnative)
{
  int tok,tag,fpublic;
  char *str;
  cell val,size;
  char symbolname[sNAMEMAX+1];
  int idxtag[sDIMEN_MAX];
  int dim[sDIMEN_MAX];
  int numdim;
  symbol *sym,*sub;
  int opertok;

  opertok=0;
  lastst=0;
  litidx=0;                     /* clear the literal pool */
  assert(loctab.next==NULL);    /* local symbol table should be empty */

  tag=pc_addtag(NULL);			/* get the tag of the return value */
  numdim=0;
  while (matchtoken('[')) {
    /* the function returns an array, get this tag for the index and the array
     * dimensions
     */
    if (numdim == sDIMEN_MAX) {
      error(53);                /* exceeding maximum number of dimensions */
      return;
    } /* if */
    size=needsub(&idxtag[numdim],NULL); /* get size; size==0 for "var[]" */
    if (size==0)
      error(9);                 /* invalid array size */
    #if INT_MAX < LONG_MAX
      if (size > INT_MAX)
        error(105);             /* overflow, exceeding capacity */
    #endif
    dim[numdim++]=(int)size;
  } /* while */

  tok=lex(&val,&str);
  fpublic=(tok==tPUBLIC) || (tok==tSYMBOL && str[0]==PUBLIC_CHAR);
  if (fnative) {
    if (fpublic || tok==tSTOCK || tok==tSTATIC || (tok==tSYMBOL && *str==PUBLIC_CHAR))
      error(42);                /* invalid combination of class specifiers */
  } else {
    if (tok==tPUBLIC || tok==tSTOCK || tok==tSTATIC)
      tok=lex(&val,&str);
  } /* if */

  if (tok==tOPERATOR) {
    opertok=operatorname(symbolname);
    if (opertok==0)
      return;                   /* error message already given */
    check_operatortag(opertok,tag,symbolname);
  } else {
    if (tok!=tSYMBOL && freading) {
      error(10);                /* illegal function or declaration */
      return;
    } /* if */
    strcpy(symbolname,str);
  } /* if */
  if (!fnative && sc_namespace[0]!='\0')
    ns_mangle(symbolname,sizeof symbolname,symbolname);
  needtoken('(');               /* only functions may be native/forward */

  sym=fetchfunc(symbolname,tag);/* get a pointer to the function entry */
  if (sym==NULL)
    return;
  if (fnative) {
    sym->usage=(short)(uNATIVE | uRETVALUE | uDEFINE | (sym->usage & uPROTOTYPED));
    sym->x.lib=curlibrary;
  } else if (fpublic) {
    sym->usage|=uPUBLIC;
  } /* if */
  sym->usage|=uFORWARD;
  if (sc_pending_async) {
    sym->flags|=flagASYNC;
    sc_need_slice_rt=TRUE;
    sc_need_async_rt=TRUE;
    sc_pending_async=FALSE;
  }
  check_reparse(sym);

  declargs(sym,FALSE);
  /* "declargs()" found the ")" */
  if (matchtoken(':')) {
    cell rval;
    char *rstr;
    int rtok=lex(&rval,&rstr);
    if (rtok==tSYMBOL) {
      int rcid=0;
      int rst=strict_or_class_from_name(rstr,&rcid);
      if (rst!=stNONE) {
        int rtag=0,ris_str=FALSE;
        if (rst==stCLASS) {
          sc_need_slice_rt=TRUE;
        } else {
          apply_strict_type(rst,&rtag,&ris_str);
        }
        sym->strict_type=(char)rst;
        sym->class_id=rcid;
        sym->tag=rtag;
        tag=rtag;
        if (ris_str)
          sym->flags|=flagSTRING;
      } else {
        error(10);
      }
    } else {
      error(10);
    }
  } else if (tag==0 && numdim==0 && sym->strict_type==stNONE) {
    sym->strict_type=stANY;
  }
  sc_attachdocumentation(sym);  /* attach any documenation to the function */
  if (!operatoradjust(opertok,sym,symbolname,tag))
    sym->usage &= ~uDEFINE;

  if (getstates(symbolname)!=0) {
    if (fnative || opertok!=0)
      error(82);                /* native functions and operators may not have states */
    else
      error(231);               /* ignoring state specifications on forward declarations */
  } /* if */

  /* for a native operator, also need to specify an "exported" function name;
   * for a native function, this is optional
   */
  if (fnative) {
    if (opertok!=0) {
      needtoken('=');
      lexpush();        /* push back, for matchtoken() to retrieve again */
    } /* if */
    if (matchtoken('=')) {
      /* allow number or symbol */
      if (matchtoken(tSYMBOL)) {
        tokeninfo(&val,&str);
        insert_alias(sym->name,str);
      } else {
        constexpr(&val,NULL,NULL);
        sym->addr=val;
        /* At the moment, I have assumed that this syntax is only valid if
         * val < 0. To properly mix "normal" native functions and indexed
         * native functions, one should use negative indices anyway.
         * Special code for a negative index in sym->addr exists in SC4.C
         * (ffcall()) and in SC6.C (the loops for counting the number of native
         * variables and for writing them).
         */
      } /* if */
    } /* if */
  } /* if */
  needtoken(tTERM);

  /* attach the array to the function symbol */
  if (numdim>0) {
    assert(sym!=NULL);
    sub=addvariable(symbolname,0,iARRAY,sGLOBAL,tag,dim,numdim,idxtag,0);
    sub->parent=sym;
    if (sym)
      sym->child=sub;
  } /* if */

  litidx=0;                     /* clear the literal pool */
  delete_symbols(&loctab,0,TRUE,TRUE);/* clear local variables queue */
}

/*  newfunc    - begin a function
 *
 *  This routine is called from "parse" and tries to make a function
 *  out of the following text
 *
 *  Global references: funcstatus,lastst,litidx
 *                     rettype  (altered)
 *                     curfunc  (altered)
 *                     declared (altered)
 *                     glb_declared (altered)
 *                     sc_alignnext (altered)
 */
static int newfunc(char *firstname,int firsttag,int fpublic,int fstatic,int stock)
{
  symbol *sym,*lvar,*depend;
  int argcnt,tok,tag,funcline,i;
  int is_slice_ret=FALSE;
  int is_string_ret=FALSE;
  int opertok,opererror;
  char symbolname[sNAMEMAX+1];
  char *str;
  cell val,cidx,glbdecl;
  short filenum;
  int state_id;

  assert(litidx==0);    /* literal queue should be empty */
  litidx=0;             /* clear the literal pool (should already be empty) */
  opertok=0;
  lastst=0;             /* no statement yet */
  cidx=0;               /* just to avoid compiler warnings */
  glbdecl=0;
  assert(loctab.next==NULL);    /* local symbol table should be empty */
  filenum=fcurrent;     /* save file number at the start of the declaration */

  if (firstname!=NULL) {
    assert(strlen(firstname)<=sNAMEMAX);
    strcpy(symbolname,firstname);       /* save symbol name */
    tag=firsttag;
    is_slice_ret=sc_pending_slice;
    sc_pending_slice=FALSE;
    is_string_ret=sc_pending_string;
    sc_pending_string=FALSE;
    sc_pending_own_mode=owNONE;
    sc_pending_own_mut=FALSE;
    sc_pending_own_const=FALSE;
  } else {
    tag= (firsttag>=0) ? firsttag : pc_addtag(NULL);
    if (matchtoken('[')) {
      needtoken(']');
      is_slice_ret=TRUE;
      sc_need_slice_rt=TRUE;
      if (tag==0)
        tag=pc_addtag(NULL);
    } /* if */
    tok=lex(&val,&str);
    if (tok==tSYMBOL && !is_slice_ret && strcmp(str,"string")==0) {
      if (matchtoken(tSYMBOL)) {
        lexpush();
        is_string_ret=TRUE;
        sc_need_slice_rt=TRUE;
        tok=lex(&val,&str);
      } else {
        strcpy(symbolname,"string");
        str=symbolname;
      } /* if */
    } /* if */
    assert(!fpublic);
    if (tok==tNATIVE || (tok==tPUBLIC && stock))
      error(42);                /* invalid combination of class specifiers */
    if (tok==tOPERATOR) {
      opertok=operatorname(symbolname);
      if (opertok==0)
        return TRUE;            /* error message already given */
      check_operatortag(opertok,tag,symbolname);
    } else {
      if (tok!=tSYMBOL && freading) {
        error(20,str);          /* invalid symbol name */
        return FALSE;
      } /* if */
      assert(strlen(str)<=sNAMEMAX);
      strcpy(symbolname,str);
    } /* if */
  } /* if */
  /* check whether this is a function or a variable declaration */
  if (!matchtoken('('))
    return FALSE;
  if (sc_namespace[0]!='\0' && !fpublic)
    ns_mangle(symbolname,sizeof symbolname,symbolname);
  /* so it is a function, proceed */
  funcline=fline;               /* save line at which the function is defined */
  if (symbolname[0]==PUBLIC_CHAR) {
    fpublic=TRUE;               /* implicitly public function */
    if (stock)
      error(42);                /* invalid combination of class specifiers */
  } /* if */
  sym=fetchfunc(symbolname,tag);/* get a pointer to the function entry */
  if (sym==NULL || (sym->usage & uNATIVE)!=0) {
    sc_pending_async=FALSE;
    return TRUE;                /* it was recognized as a function declaration, but not as a valid one */
  }
  if (sc_pending_async) {
    sym->flags|=flagASYNC;
    sc_need_slice_rt=TRUE;
    sc_need_async_rt=TRUE;
    sc_pending_async=FALSE;
  }
  if (is_slice_ret)
    sym->flags|=flagSLICE;
  if (is_string_ret) {
    sym->flags|=flagSTRING;
    sym->strict_type=stSTRING;
  }
  if (fpublic)
    sym->usage|=uPUBLIC;
  if (fstatic)
    sym->fnumber=filenum;
  check_reparse(sym);
  /* we want public functions to be explicitly prototyped, as they are called
   * from the outside
   */
  if (fpublic && (sym->usage & uFORWARD)==0)
    error(235,symbolname);
  /* declare all arguments */
  argcnt=declargs(sym,TRUE);
  if (matchtoken(':')) {
    cell rval;
    char *rstr;
    int rtok=lex(&rval,&rstr);
    if (rtok==tSYMBOL) {
      int rcid=0;
      int rst=strict_or_class_from_name(rstr,&rcid);
      if (rst!=stNONE) {
        int rtag=0,ris_str=FALSE;
        if (rst==stCLASS) {
          sc_need_slice_rt=TRUE;
        } else {
          apply_strict_type(rst,&rtag,&ris_str);
        }
        if ((sym->usage & uFORWARD)!=0 && sym->strict_type!=stNONE && (sym->strict_type!=rst || sym->class_id!=rcid))
          error(25);
        sym->strict_type=(char)rst;
        sym->class_id=rcid;
        sym->tag=rtag;
        tag=rtag;
        if (ris_str) {
          sym->flags|=flagSTRING;
          is_string_ret=TRUE;
        }
        {
          int rom=owNONE,romu=FALSE,romc=FALSE;
          if (own_parse_qualifier(&rom,&romu,&romc)) {
            if (rom==owOWNED) {
              sym->own_ret=owOWNED;
              sc_need_slice_rt=TRUE;
            } else if (rom==owBORROWED) {
              error(320);
            }
          }
        }
        check_reparse(sym);
      } else {
        error(10);
      }
    } else {
      error(10);
    }
  } else if (tag==0 && !is_slice_ret && !is_string_ret && sym->strict_type==stNONE) {
    sym->strict_type=stANY;
  }
  opererror=!operatoradjust(opertok,sym,symbolname,tag);
  if (strcmp(symbolname,uMAINFUNC)==0 || strcmp(symbolname,uENTRYFUNC)==0) {
    if (argcnt>0)
      error(5);         /* "main()" and "entry()" functions may not have any arguments */
    sym->usage|=uREAD;  /* "main()" is the program's entry point: always used */
  } /* if */
  state_id=getstates(symbolname);
  if (state_id>0 && (opertok!=0 || strcmp(symbolname,uMAINFUNC)==0))
    error(82);          /* operators may not have states, main() may neither */
  attachstatelist(sym,state_id);
  if (sc_parsing_iface_method) {
    needtoken(tTERM);
    sym->usage|=uPROTOTYPED;
    delete_symbols(&loctab,0,TRUE,TRUE);
    return TRUE;
  }
  /* "declargs()" found the ")"; if a ";" appears after this, it was a
   * prototype */
  if (matchtoken(';')) {
    sym->usage|=uFORWARD;
    if (!sc_needsemicolon)
      error(218);       /* old style prototypes used with optional semicolumns */
    delete_symbols(&loctab,0,TRUE,TRUE);  /* prototype is done; forget everything */
    return TRUE;
  } /* if */
  /* so it is not a prototype, proceed */
  /* if this is a function that is not referred to (this can only be detected
   * in the second stage), shut code generation off */
  if (sc_status==statWRITE && (sym->usage & uREAD)==0 && !fpublic) {
    opt_stats.dce_funcs_removed++;
    sc_status=statSKIP;
    cidx=code_idx;
    glbdecl=glb_declared;
  } /* if */
  if ((sym->flags & flagDEPRECATED)!=0) {
    char *ptr= (sym->documentation!=NULL) ? sym->documentation : "";
    error(234,symbolname,ptr);  /* deprecated (probably a public function) */
  } /* if */
  if (pc_naked) {
    sym->flags|=flagNAKED;
    pc_naked=FALSE;
  } /* if */
  begcseg();
  sym->usage|=uDEFINE;  /* set the definition flag */
  if (stock)
    sym->usage|=uSTOCK;
  if (opertok!=0 && opererror)
    sym->usage &= ~uDEFINE;
  /* if the function has states, dump the label to the start of the function */
  if (state_id!=0) {
    constvalue *ptr=sym->states->first;
    while (ptr!=NULL) {
      assert(sc_status!=statWRITE || !strempty(ptr->name));
      if (ptr->index==state_id) {
        setlabel((int)strtol(ptr->name,NULL,16));
        break;
      } /* if */
      ptr=ptr->next;
    } /* while */
  } /* if */
  startfunc(sym->name,(sym->flags & flagNAKED)==0); /* creates stack frame */
  insert_dbgline(funcline);
  setline(FALSE);
  if (sc_alignnext) {
    alignframe(sc_dataalign);
    sc_alignnext=FALSE;
  } /* if */
  declared=0;           /* number of local cells */
  rettype=(sym->usage & uRETVALUE);      /* set "return type" variable */
  curfunc=sym;
  define_args();        /* add the symbolic info for the function arguments */
  if (strcmp(sym->name, uMAINFUNC) == 0 ||
      strcmp(sym->name, "OnGameModeInit") == 0 ||
      strcmp(sym->name, "OnFilterScriptInit") == 0) {
    oop_emit_vtable_init();
  }
  #if !defined SC_LIGHT
    if (matchtoken('{')) {
      lexpush();
    } else {
      /* Insert a separator so that comments following the statement will not
       * be attached to this function; they should be attached to the next
       * function. This is not a problem for functions having a compound block,
       * because the closing brace is an explicit "end token" for the function.
       * With single statement functions, the preprocessor may overread the
       * source code before the parser determines an "end of statement".
       */
      insert_docstring_separator();
    } /* if */
  #endif
  sc_curstates=state_id;/* set state id, for accessing global state variables */
  own_func_begin(sym);
  statement(NULL,FALSE);
  own_scope_cleanup(0);
  own_func_end();
  sc_curstates=0;
  if ((rettype & uRETVALUE)!=0)
    sym->usage|=uRETVALUE;
  if (declared!=0 && (curfunc->flags & flagNAKED)==0) {
    /* This happens only in a very special (and useless) case, where a function
     * has only a single statement in its body (no compound block) and that
     * statement declares a new variable
     */
    modstk((int)declared*sizeof(cell)); /* remove all local variables */
    declared=0;
  } /* if */
  if ((lastst!=tRETURN) && (lastst!=tGOTO) && (sym->flags & flagNAKED)==0) {
    destructsymbols(&loctab,0);
    ldconst(0,sPRI);
    if (!pc_vm_native && (sym->flags & flagASYNC)!=0) {
      symbol *rtsym=findglb("__vm_task_resolved",sGLOBAL);
      sc_need_slice_rt=TRUE;
      sc_need_async_rt=TRUE;
      pushreg(sPRI);
      pushval(sizeof(cell));
      if (rtsym!=NULL && rtsym->ident==iFUNCTN) {
        ffcall(rtsym,NULL,1);
        if (sc_status!=statSKIP)
          markusage(rtsym,uREAD);
      }
    }
    ffret(strcmp(sym->name,uENTRYFUNC)!=0);
    if ((sym->usage & uRETVALUE)!=0) {
      char symname[2*sNAMEMAX+16];  /* allow space for user defined operators */
      funcdisplayname(symname,sym->name);
      error(209,symname);       /* function should return a value */
    } /* if */
  } /* if */
  endfunc();
  sym->codeaddr=code_idx;
  sc_attachdocumentation(sym);  /* attach collected documenation to the function */
  if (litidx) {                 /* if there are literals defined */
    glb_declared+=litidx;
    begdseg();                  /* flip to DATA segment */
    dumplits();                 /* dump literal strings */
    litidx=0;
  } /* if */
  for (i=0; i<argcnt; i++) {
    if (sym->dim.arglist[i].ident==iREFARRAY) {
      lvar=findloc(sym->dim.arglist[i].name);
      assert(lvar!=NULL);
      if ((sym->dim.arglist[i].usage & uWRITTEN)==0) {
        /* check if the argument was written in this definition */
        depend=lvar;
        while (depend!=NULL) {
          if ((depend->usage & uWRITTEN)!=0) {
            sym->dim.arglist[i].usage|=depend->usage & uWRITTEN;
            break;
          }
          depend=finddepend(depend);
        } /* while */
      } /* if */
      /* mark argument as written if it was written in another definition */
      lvar->usage|=sym->dim.arglist[i].usage & uWRITTEN;
    } /* if */    
  } /* for */
  
  testsymbols(&loctab,0,TRUE,TRUE);     /* test for unused arguments and labels */
  delete_symbols(&loctab,0,TRUE,TRUE);  /* clear local variables queue */
  assert(loctab.next==NULL);
  curfunc=NULL;
  if (sc_status==statWRITE)
    deferred_flush(outf);
  if (sc_status==statSKIP) {
    deferred_flush(NULL);
    sc_status=statWRITE;
    code_idx=cidx;
    glb_declared=glbdecl;
    sym->codeaddr=sym->addr;
  } /* if */
  return TRUE;
}

static int argcompare(arginfo *a1,arginfo *a2)
{
  int result,level,i;

  result= strcmp(a1->name,a2->name)==0;     /* name */
  if (result)
    result= a1->ident==a2->ident;           /* type/class */
  if (result)
    result= a1->usage==a2->usage;           /* "const" flag */
  if (result)
    result= a1->numtags==a2->numtags;       /* tags (number and names) */
  if (result)
    result= a1->is_slice==a2->is_slice;     /* slice flag */
  if (result)
    result= a1->is_string==a2->is_string;   /* string flag */
  if (result)
    result= a1->strict_type==a2->strict_type; /* strict type */
  if (result)
    result= a1->class_id==a2->class_id;       /* class id */
  if (result)
    result= a1->own_mode==a2->own_mode && a1->own_mut==a2->own_mut && a1->own_const==a2->own_const;
  for (i=0; result && i<a1->numtags; i++)
    result= a1->tags[i]==a2->tags[i];
  if (result)
    result= a1->numdim==a2->numdim;         /* array dimensions & index tags */
  for (level=0; result && level<a1->numdim; level++)
    result= a1->dim[level]==a2->dim[level];
  for (level=0; result && level<a1->numdim; level++)
    result= a1->idxtag[level]==a2->idxtag[level];
  if (result)
    result= a1->hasdefault==a2->hasdefault; /* availability of default value */
  if (a1->hasdefault) {
    if (a1->ident==iREFARRAY) {
      if (result)
        result= a1->defvalue.array.size==a2->defvalue.array.size;
      if (result)
        result= a1->defvalue.array.arraysize==a2->defvalue.array.arraysize;
      /* ??? should also check contents of the default array (these troubles
       * go away in a 2-pass compiler that forbids double declarations, but
       * Pawn currently does not forbid them) */
    } else {
      if (result) {
        if ((a1->hasdefault & uSIZEOF)!=0 || (a1->hasdefault & uTAGOF)!=0)
          result= a1->hasdefault==a2->hasdefault
                  && strcmp(a1->defvalue.size.symname,a2->defvalue.size.symname)==0
                  && a1->defvalue.size.level==a2->defvalue.size.level;
        else
          result= a1->defvalue.val==a2->defvalue.val;
      } /* if */
    } /* if */
    if (result)
      result= a1->defvalue_tag==a2->defvalue_tag;
  } /* if */
  return result;
}

/*  declargs()
 *
 *  This routine adds an entry in the local symbol table for each argument
 *  found in the argument list. It returns the number of arguments.
 */
static int declargs(symbol *sym,int chkshadow)
{
  #define MAXTAGS 16
  char *ptr;
  int argcnt,oldargcnt,tok,tags[MAXTAGS],numtags;
  cell val;
  arginfo arg, *arglist;
  char name[sNAMEMAX+1];
  int ident,fpublic,fconst,is_slice,is_string,stype,cid;
  int own_mode=owNONE,own_mut=FALSE,own_const=FALSE;
  int idx;

  /* if the function is already defined earlier, get the number of arguments
   * of the existing definition
   */
  oldargcnt=0;
  if ((sym->usage & uPROTOTYPED)!=0)
    while (sym->dim.arglist[oldargcnt].ident!=0)
      oldargcnt++;
  argcnt=0;                             /* zero aruments up to now */
  ident=iVARIABLE;
  numtags=0;
  fconst=FALSE;
  is_slice=FALSE;
  is_string=FALSE;
  stype=stNONE;
  cid=0;
  fpublic= (sym->usage & uPUBLIC)!=0;
  /* Inject hidden 'this' first parameter for class methods/constructors */
  if (sc_inject_this_class_id > 0) {
    int this_cid = sc_inject_this_class_id;
    sc_inject_this_class_id = 0;
    tags[0] = 0;
    numtags = 1;
    sc_pending_slice = FALSE;
    sc_pending_string = FALSE;
    sc_pending_strict_type = stCLASS;
    sc_pending_class_id = this_cid;
    doarg("this", iVARIABLE, (argcnt+3)*sizeof(cell), tags, numtags, FALSE, FALSE, FALSE, FALSE, &arg);
    {
      symbol *tsym = findloc("this");
      if (tsym != NULL)
        tsym->usage |= uREAD;
    }
    if ((sym->usage & uPROTOTYPED) == 0) {
      arginfo *new_arglist = (arginfo *)realloc(sym->dim.arglist, (argcnt+2)*sizeof(arginfo));
      if (new_arglist == NULL)
        error(103);
      sym->dim.arglist = new_arglist;
      memset(&sym->dim.arglist[argcnt+1], 0, sizeof(arginfo));
      sym->dim.arglist[argcnt] = arg;
    } else {
      free(arg.tags);
    }
    argcnt++;
    numtags = 0;
  }
  /* the '(' parantheses has already been parsed */
  if (!matchtoken(')')){
    do {                                /* there are arguments; process them */
      /* any legal name increases argument count (and stack offset) */
      tok=lex(&val,&ptr);
      switch (tok) {
      case 0:
        /* nothing */
        break;
      case '&':
        if (ident!=iVARIABLE || numtags>0)
          error(1,"-identifier-","&");
        if (fconst)
          error(238, "const reference"); /* meaningless combination of class specifiers */
        ident=iREFERENCE;
        break;
      case tCONST:
        if (ident!=iVARIABLE || numtags>0)
          error(1,"-identifier-","const");
        fconst=TRUE;
        break;
      case tLABEL:
        if (numtags>0)
          error(1,"-identifier-","-tagname-");
        {
          char lbl[sNAMEMAX+1];
          int ttag=0;
          assert(strlen(ptr)<=sNAMEMAX);
          strcpy(lbl,ptr);
          if (try_parse_label_strict_type(lbl,name,&ttag,&is_string,&stype,&cid)) {
            own_parse_qualifier(&own_mode,&own_mut,&own_const);
            tags[0]=ttag;
            numtags=1;
            tok=tSYMBOL;
            goto finish_arg;
          } else {
            tags[0]=pc_addtag(lbl);
            numtags=1;
          }
        }
        break;
      case '{':
        if (numtags>0)
          error(1,"-identifier-","-tagname-");
        numtags=0;
        while (numtags<MAXTAGS) {
          if (!matchtoken('_') && !needtoken(tSYMBOL))
            break;
          tokeninfo(&val,&ptr);
          tags[numtags++]=pc_addtag(ptr);
          if (matchtoken('}'))
            break;
          needtoken(',');
        } /* for */
        needtoken(':');
        tok=tLABEL;     /* for outer loop: flag that we have seen a tagname */
        break;
      case '[':
        needtoken(']');
        is_slice=TRUE;
        sc_need_slice_rt=TRUE;
        break;
      case tSYMBOL:
        if (!is_slice && !is_string && strcmp(ptr,"string")==0) {
          if (matchtoken(tSYMBOL)) {
            lexpush();
            is_string=TRUE;
            stype=stSTRING;
            sc_need_slice_rt=TRUE;
            tok=tLABEL; /* continue loop to parse parameter name */
            break;
          } else {
            strcpy(name,"string");
            ptr=name;
          } /* if */
        } /* if */
        if (name!=ptr) strcpy(name,ptr);               /* save symbol name */
        if (!is_slice && numtags==0 && stype==stNONE) {
          int ttag=0;
          try_parse_colon_strict_type(&ttag,&is_string,&stype,&cid);
          if (stype!=stNONE) {
            own_parse_qualifier(&own_mode,&own_mut,&own_const);
            tags[0]=ttag;
            numtags=1;
          }
        } else if (is_slice) {
          own_parse_qualifier(&own_mode,&own_mut,&own_const);
        }
      finish_arg:
        if (argcnt>=sMAXARGS)
          error(45);                    /* too many function arguments */
        if (name[0]==PUBLIC_CHAR)
          error(56,name);               /* function arguments cannot be public */
        if (numtags==0)
          tags[numtags++]=0;            /* default tag */
        sc_pending_slice=is_slice;
        sc_pending_string=is_string;
        sc_pending_strict_type=stype;
        sc_pending_class_id=cid;
        sc_pending_own_mode=own_mode;
        sc_pending_own_mut=own_mut;
        sc_pending_own_const=own_const;
        /* Stack layout:
         *   base + 0*sizeof(cell)  == previous "base"
         *   base + 1*sizeof(cell)  == function return address
         *   base + 2*sizeof(cell)  == number of arguments
         *   base + 3*sizeof(cell)  == first argument of the function
         * So the offset of each argument is "(argcnt+3) * sizeof(cell)".
         */
        doarg(name,ident,(argcnt+3)*sizeof(cell),tags,numtags,fpublic,fconst,!!(sym->dim.arglist[argcnt].usage & uWRITTEN),chkshadow,&arg);
        if (fpublic && arg.hasdefault)
          error(59,name);       /* arguments of a public function may not have a default value */
        if ((sym->usage & uPROTOTYPED)==0) {
          /* redimension the argument list, add the entry */
          arginfo* new_arglist=(arginfo*)realloc(sym->dim.arglist,(argcnt+2)*sizeof(arginfo));
          if (new_arglist==NULL)
            error(103);                 /* insufficient memory */
          sym->dim.arglist=new_arglist;
          memset(&sym->dim.arglist[argcnt+1],0,sizeof(arginfo));  /* keep the list terminated */
          sym->dim.arglist[argcnt]=arg;
        } else {
          /* check the argument with the earlier definition */
          if (argcnt>oldargcnt || !argcompare(&sym->dim.arglist[argcnt],&arg))
            error(25);          /* function definition does not match prototype */
          /* may need to free default array argument and the tag list */
          if (arg.ident==iREFARRAY && arg.hasdefault)
            free(arg.defvalue.array.data);
          else if (arg.ident==iVARIABLE
                   && ((arg.hasdefault & uSIZEOF)!=0 || (arg.hasdefault & uTAGOF)!=0))
            free(arg.defvalue.size.symname);
          free(arg.tags);
        } /* if */
        argcnt++;
        ident=iVARIABLE;
        numtags=0;
        fconst=FALSE;
        is_slice=FALSE;
        is_string=FALSE;
        stype=stNONE;
        cid=0;
        own_mode=owNONE;
        own_mut=FALSE;
        own_const=FALSE;
        break;
      case tELLIPS:
        if (ident!=iVARIABLE)
          error(10);                    /* illegal function or declaration */
        if (fconst)
          error(238, "const variable arguments"); /* meaningless combination of class specifiers */
        if (numtags==0)
          tags[numtags++]=0;            /* default tag */
        if ((sym->usage & uPROTOTYPED)==0) {
          /* redimension the argument list, add the entry iVARARGS */
          arginfo* new_arglist=(arginfo*)realloc(sym->dim.arglist,(argcnt+2)*sizeof(arginfo));
          if (new_arglist==NULL)
            error(103);                 /* insufficient memory */
          sym->dim.arglist=new_arglist;
          memset(&sym->dim.arglist[argcnt+1],0,sizeof(arginfo));  /* keep the list terminated */
          sym->dim.arglist[argcnt].ident=iVARARGS;
          sym->dim.arglist[argcnt].hasdefault=FALSE;
          sym->dim.arglist[argcnt].defvalue.val=0;
          sym->dim.arglist[argcnt].defvalue_tag=0;
          sym->dim.arglist[argcnt].numtags=numtags;
          sym->dim.arglist[argcnt].tags=(int*)malloc(numtags*sizeof tags[0]);
          if (sym->dim.arglist[argcnt].tags==NULL)
            error(103);                 /* insufficient memory */
          memcpy(sym->dim.arglist[argcnt].tags,tags,numtags*sizeof tags[0]);
        } else {
          if (argcnt>oldargcnt || sym->dim.arglist[argcnt].ident!=iVARARGS)
            error(25);          /* function definition does not match prototype */
        } /* if */
        argcnt++;
        break;
      default:
        error(10);                      /* illegal function or declaration */
      } /* switch */
    } while (tok=='&' || tok==tLABEL || tok==tCONST || tok=='['
             || (tok!=tELLIPS && matchtoken(','))); /* more? */
    /* if the next token is not ",", it should be ")" */
    needtoken(')');
  } /* if */
  /* resolve any "sizeof" arguments (now that all arguments are known) */
  assert(sym->dim.arglist!=NULL);
  arglist=sym->dim.arglist;
  for (idx=0; idx<argcnt && arglist[idx].ident!=0; idx++) {
    if ((arglist[idx].hasdefault & uSIZEOF)!=0 || (arglist[idx].hasdefault & uTAGOF)!=0) {
      int altidx;
      /* Find the argument with the name mentioned after the "sizeof". Note
       * that we cannot use findloc here because we need the arginfo struct,
       * not the symbol.
       */
      ptr=arglist[idx].defvalue.size.symname;
      assert(ptr!=NULL);
      for (altidx=0; altidx<argcnt && strcmp(ptr,arglist[altidx].name)!=0; altidx++)
        /* nothing */;
      if (altidx>=argcnt) {
        error(17,ptr);                  /* undefined symbol */
      } else {
        assert(arglist[idx].defvalue.size.symname!=NULL);
        /* check the level against the number of dimensions */
        if (arglist[idx].defvalue.size.level>0
            && arglist[idx].defvalue.size.level>=arglist[altidx].numdim)
          error(28,arglist[idx].name);  /* invalid subscript */
        /* check the type of the argument whose size to take; for a iVARIABLE
         * or a iREFERENCE, this is always 1 (so the code is redundant)
         */
        assert(arglist[altidx].ident!=iVARARGS);
        if (arglist[altidx].ident!=iREFARRAY && (arglist[idx].hasdefault & uSIZEOF)!=0) {
          if ((arglist[idx].hasdefault & uTAGOF)!=0) {
            error(81,arglist[idx].name);  /* cannot take "tagof" an indexed array */
          } else {
            assert(arglist[altidx].ident==iVARIABLE || arglist[altidx].ident==iREFERENCE);
            error(223,ptr);             /* redundant sizeof */
          } /* if */
        } /* if */
      } /* if */
    } /* if */
  } /* for */

  sym->usage|=uPROTOTYPED;
  errorset(sRESET,0);           /* reset error flag (clear the "panic mode")*/
  return argcnt;
}

/*  doarg       - declare one argument type
 *
 *  this routine is called from "declargs()" and adds an entry in the local
 *  symbol table for one argument.
 *
 *  "fpublic" indicates whether the function for this argument list is public.
 *  The arguments themselves are never public.
 */
static void doarg(char *name,int ident,int offset,int tags[],int numtags,
                  int fpublic,int fconst,int written,int chkshadow,arginfo *arg)
{
  symbol *argsym;
  constvalue_root *enumroot=NULL;
  cell size;

  strcpy(arg->name,name);
  arg->hasdefault=FALSE;        /* preset (most common case) */
  arg->defvalue.val=0;          /* clear */
  arg->defvalue_tag=0;
  arg->numdim=0;
  arg->is_slice=(char)sc_pending_slice;
  sc_pending_slice=FALSE;
  arg->is_string=(char)sc_pending_string;
  sc_pending_string=FALSE;
  arg->strict_type=(char)sc_pending_strict_type;
  sc_pending_strict_type=stNONE;
  arg->class_id=sc_pending_class_id;
  sc_pending_class_id=0;
  arg->own_mode=(char)sc_pending_own_mode;
  arg->own_mut=(char)sc_pending_own_mut;
  arg->own_const=(char)sc_pending_own_const;
  sc_pending_own_mode=owNONE;
  sc_pending_own_mut=FALSE;
  sc_pending_own_const=FALSE;
  if (!arg->is_slice && !arg->is_string && matchtoken('[')) {
    if (ident==iREFERENCE)
      error(67,name);           /* illegal declaration ("&name[]" is unsupported) */
    do {
      if (arg->numdim == sDIMEN_MAX) {
        error(53);              /* exceeding maximum number of dimensions */
        return;
      } /* if */
      size=needsub(&arg->idxtag[arg->numdim],&enumroot);/* may be zero here, it is a pointer anyway */
      #if INT_MAX < LONG_MAX
        if (size > INT_MAX)
          error(105);           /* overflow, exceeding capacity */
      #endif
      arg->dim[arg->numdim]=(int)size;
      arg->numdim+=1;
    } while (matchtoken('['));
    ident=iREFARRAY;            /* "reference to array" (is a pointer) */
    if (matchtoken('=')) {
      lexpush();                /* initials() needs the "=" token again */
      assert(litidx==0);        /* at the start of a function, this is reset */
      assert(numtags>0);
      initials(ident,tags[0],&size,arg->dim,arg->numdim,enumroot);
      assert(size>=litidx);
      /* allocate memory to hold the initial values */
      arg->defvalue.array.data=(cell *)malloc(litidx*sizeof(cell));
      if (arg->defvalue.array.data!=NULL) {
        int i;
        memcpy(arg->defvalue.array.data,litq,litidx*sizeof(cell));
        arg->hasdefault=TRUE;   /* argument has default value */
        arg->defvalue.array.size=litidx;
        arg->defvalue.array.addr=-1;
        /* calulate size to reserve on the heap */
        arg->defvalue.array.arraysize=1;
        for (i=0; i<arg->numdim; i++)
          arg->defvalue.array.arraysize*=arg->dim[i];
        if (arg->defvalue.array.arraysize < arg->defvalue.array.size)
          arg->defvalue.array.arraysize = arg->defvalue.array.size;
      } /* if */
      litidx=0;                 /* reset */
    } /* if */
  } else {
    if (matchtoken('=')) {
      unsigned char size_tag_token;
      assert(ident==iVARIABLE || ident==iREFERENCE);
      arg->hasdefault=TRUE;     /* argument has a default value */
      size_tag_token=(unsigned char)(matchtoken(tSIZEOF) ? uSIZEOF : 0);
      if (size_tag_token==0)
        size_tag_token=(unsigned char)(matchtoken(tTAGOF) ? uTAGOF : 0);
      if (size_tag_token!=0) {
        int paranthese;
        if (ident==iREFERENCE)
          error(66,name);       /* argument may not be a reference */
        paranthese=0;
        while (matchtoken('('))
          paranthese++;
        if (needtoken(tSYMBOL)) {
          /* save the name of the argument whose size id to take */
          char *name;
          cell val;
          tokeninfo(&val,&name);
          if ((arg->defvalue.size.symname=duplicatestring(name)) == NULL)
            error(103);         /* insufficient memory */
          arg->defvalue.size.level=0;
          if (size_tag_token==uSIZEOF) {
            while (matchtoken('[')) {
              arg->defvalue.size.level+=(short)1;
              needtoken(']');
            } /* while */
          } /* if */
          if (ident==iVARIABLE) /* make sure we set this only if not a reference */
            arg->hasdefault |= size_tag_token;  /* uSIZEOF or uTAGOF */
        } /* if */
        while (paranthese--)
          needtoken(')');
      } else {
        constexpr(&arg->defvalue.val,&arg->defvalue_tag,NULL);
        assert(numtags>0);
        if (arg->strict_type>=stINT)
          check_strict_type(arg->strict_type,stNONE,arg->defvalue_tag,iCONSTEXPR,FALSE);
        else if (arg->strict_type!=stANY)
          check_tagmismatch(tags[0],arg->defvalue_tag,TRUE,-1);
      } /* if */
    } /* if */
  } /* if */
  if (ident==iVARIABLE && arg->strict_type==stNONE && numtags==1 && tags[0]==0 && !arg->is_slice && !arg->is_string)
    arg->strict_type=stANY;
  if (arg->is_string && arg->strict_type==stNONE)
    arg->strict_type=stSTRING;
  arg->ident=(char)ident;
  arg->usage=(char)(fconst ? uCONST : 0);
  arg->usage|=(char)(written ? uWRITTEN : 0);
  arg->numtags=numtags;
  arg->tags=(int*)malloc(numtags*sizeof tags[0]);
  if (arg->tags==NULL)
    error(103);                 /* insufficient memory */
  memcpy(arg->tags,tags,numtags*sizeof tags[0]);
  argsym=findloc(name);
  if (argsym!=NULL) {
    error(21,name);             /* symbol already defined */
  } else {
    if (chkshadow && (argsym=findglb(name,sSTATEVAR))!=NULL && argsym->ident!=iFUNCTN)
      error(219,name);          /* variable shadows another symbol */
    /* add details of type and address */
    assert(numtags>0);
    argsym=addvariable(name,offset,ident,sLOCAL,tags[0],
                       arg->dim,arg->numdim,arg->idxtag,0);
    if (arg->is_slice)
      argsym->flags|=flagSLICE;
    if (arg->is_string)
      argsym->flags|=flagSTRING;
    argsym->strict_type=arg->strict_type;
    argsym->class_id=arg->class_id;
    argsym->own_mode=arg->own_mode;
    argsym->own_mut=arg->own_mut;
    argsym->own_const=arg->own_const;
    if (fpublic) {
      argsym->usage|=uREAD;     /* arguments of public functions are always "used" */
      if(argsym->ident==iREFARRAY || argsym->ident==iREFERENCE)
        argsym->usage|=uWRITTEN;
    }

    if (fconst)
      argsym->usage|=uCONST;
  } /* if */
}

static int has_referrers(symbol *entry)
{
  int i;
  for (i=0; i<entry->numrefers; i++)
    if (entry->refer[i]!=NULL)
      return TRUE;
  return ((entry->usage & uGLOBALREF)!=0);
}

#if !defined SC_LIGHT
static int find_xmltag(char *source,char *xmltag,char *xmlparam,char *xmlvalue,
                       char **outer_start,int *outer_length,
                       char **inner_start,int *inner_length)
{
  char *ptr,*inner_end;
  int xmltag_len,xmlparam_len,xmlvalue_len;
  int match;

  assert(source!=NULL);
  assert(xmltag!=NULL);
  assert(outer_start!=NULL);
  assert(outer_length!=NULL);
  assert(inner_start!=NULL);
  assert(inner_length!=NULL);

  /* both NULL or both non-NULL */
  assert(xmlvalue!=NULL && xmlparam!=NULL || xmlvalue==NULL && xmlparam==NULL);

  xmltag_len=strlen(xmltag);
  xmlparam_len= (xmlparam!=NULL) ? strlen(xmlparam) : 0;
  xmlvalue_len= (xmlvalue!=NULL) ? strlen(xmlvalue) : 0;
  ptr=source;
  /* find an opening '<' */
  while ((ptr=strchr(ptr,'<'))!=NULL) {
    *outer_start=ptr;           /* be optimistic... */
    match=FALSE;                /* ...and pessimistic at the same time */
    ptr++;                      /* skip '<' */
    while (*ptr!='\0' && *ptr<=' ')
      ptr++;                    /* skip white space */
    if (strncmp(ptr,xmltag,xmltag_len)==0 && (*(ptr+xmltag_len)<=' ' || *(ptr+xmltag_len)=='>')) {
      /* xml tag found, optionally check the parameter */
      ptr+=xmltag_len;
      while (*ptr!='\0' && *ptr<=' ')
        ptr++;                  /* skip white space */
      if (xmlparam!=NULL) {
        if (strncmp(ptr,xmlparam,xmlparam_len)==0 && (*(ptr+xmlparam_len)<=' ' || *(ptr+xmlparam_len)=='=')) {
          ptr+=xmlparam_len;
          while (*ptr!='\0' && *ptr<=' ')
            ptr++;              /* skip white space */
          if (*ptr=='=') {
            ptr++;              /* skip '=' */
            while (*ptr!='\0' && *ptr<=' ')
              ptr++;            /* skip white space */
            if (*ptr=='"' || *ptr=='\'')
              ptr++;            /* skip " or ' */
            assert(xmlvalue!=NULL);
            if (strncmp(ptr,xmlvalue,xmlvalue_len)==0
                && (*(ptr+xmlvalue_len)<=' '
                    || *(ptr+xmlvalue_len)=='>'
                    || *(ptr+xmlvalue_len)=='"'
                    || *(ptr+xmlvalue_len)=='\''))
              match=TRUE;       /* found it */
          } /* if */
        } /* if */
      } else {
        match=TRUE;             /* don't check the parameter */
      } /* if */
    } /* if */
    if (match) {
      /* now find the end of the opening tag */
      while (*ptr!='\0' && *ptr!='>')
        ptr++;
      if (*ptr=='>')
        ptr++;
      while (*ptr!='\0' && *ptr<=' ')
        ptr++;                  /* skip white space */
      *inner_start=ptr;
      /* find the start of the closing tag (assume no nesting) */
      while ((ptr=strchr(ptr,'<'))!=NULL) {
        inner_end=ptr;
        ptr++;                  /* skip '<' */
        while (*ptr!='\0' && *ptr<=' ')
          ptr++;                /* skip white space */
        if (*ptr=='/') {
          ptr++;                /* skip / */
          while (*ptr!='\0' && *ptr<=' ')
            ptr++;              /* skip white space */
          if (strncmp(ptr,xmltag,xmltag_len)==0 && (*(ptr+xmltag_len)<=' ' || *(ptr+xmltag_len)=='>')) {
            /* find the end of the closing tag */
            while (*ptr!='\0' && *ptr!='>')
              ptr++;
            if (*ptr=='>')
              ptr++;
            /* set the lengths of the inner and outer segment */
            assert(*inner_start!=NULL);
            *inner_length=(int)(inner_end-*inner_start);
            assert(*outer_start!=NULL);
            *outer_length=(int)(ptr-*outer_start);
            break;              /* break out of the loop */
          } /* if */
        } /* if */
      } /* while */
      return TRUE;
    } /* if */
  } /* while */
  return FALSE; /* not found */
}

static char *xmlencode(char *dest,char *source)
{
  char temp[2*sNAMEMAX+20],*ptr;

  /* replace < by &lt; and such; normally, such a symbol occurs at most once in
   * a symbol name (e.g. "operator<")
   */
  ptr=temp;
  while (*source!='\0') {
    switch (*source) {
    case '<':
      strcpy(ptr,"&lt;");
      ptr+=4;
      break;
    case '>':
      strcpy(ptr,"&gt;");
      ptr+=4;
      break;
    case '&':
      strcpy(ptr,"&amp;");
      ptr+=5;
      break;
    default:
      *ptr++=*source;
    } /* switch */
    source++;
  } /* while */
  *ptr='\0';
  strcpy(dest,temp);
  return dest;
}

static void make_report(symbol *root,FILE *log,char *sourcefile)
{
  char symname[_MAX_PATH];
  int i,arg;
  symbol *sym,*ref;
  constvalue *tagsym;
  constvalue_root *enumroot;
  char *ptr;

  /* adapt the installation directory */
  strcpy(symname,sc_rootpath);
  #if DIRSEP_CHAR=='\\'
    while ((ptr=strchr(symname,':'))!=NULL)
      *ptr='|';
    while ((ptr=strchr(symname,DIRSEP_CHAR))!=NULL)
      *ptr='/';
  #endif

  /* the XML header */
  fprintf(log,"<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>\n");
  fprintf(log,"<?xml-stylesheet href=\"file:///%s/xml/pawndoc.xsl\" type=\"text/xsl\"?>\n",symname);
  fprintf(log,"<doc source=\"%s\">\n",sourcefile);
  ptr=strrchr(sourcefile,DIRSEP_CHAR);
  if (ptr!=NULL)
    ptr++;
  else
    ptr=sourcefile;
  fprintf(log,"\t<assembly>\n\t\t<name>%s</name>\n\t</assembly>\n",ptr);

  /* attach the global documentation, if any */
  if (sc_documentation!=NULL) {
    fprintf(log,"\n\t<!-- general -->\n");
    fprintf(log,"\t<general>\n\t\t");
    fputs(sc_documentation,log);
    fprintf(log,"\n\t</general>\n\n");
  } /* if */

  /* use multiple passes to print constants variables and functions in
   * separate sections
   */
  fprintf(log,"\t<members>\n");

  fprintf(log,"\n\t\t<!-- enumerations -->\n");
  for (sym=root->next; sym!=NULL; sym=sym->next) {
    if (sym->parent!=NULL)
      continue;                 /* hierarchical data type */
    assert(sym->ident==iCONSTEXPR || sym->ident==iVARIABLE
           || sym->ident==iARRAY || sym->ident==iFUNCTN);
    if (sym->ident!=iCONSTEXPR || (sym->usage & uENUMROOT)==0)
      continue;
    if ((sym->usage & uREAD)==0)
      continue;
    fprintf(log,"\t\t<member name=\"T:%s\" value=\"%"PRIdC"\">\n",funcdisplayname(symname,sym->name),sym->addr);
    if (sym->tag!=0) {
      tagsym=find_tag_byval(sym->tag);
      assert(tagsym!=NULL);
      fprintf(log,"\t\t\t<tagname value=\"%s\"/>\n",tagsym->name);
    } /* if */
    /* browse through all fields */
    if ((enumroot=sym->dim.enumlist)!=NULL) {
      constvalue *cur=enumroot->first;  /* skip root */
      while (cur!=NULL) {
        fprintf(log,"\t\t\t<member name=\"C:%s\" value=\"%"PRIdC"\">\n",funcdisplayname(symname,cur->name),cur->value);
        /* find the constant with this name and get the tag */
        ref=findglb(cur->name,sGLOBAL);
        if (ref!=NULL) {
          if (ref->x.tags.index!=0) {
            tagsym=find_tag_byval(ref->x.tags.index);
            assert(tagsym!=NULL);
            fprintf(log,"\t\t\t\t<tagname value=\"%s\"/>\n",tagsym->name);
          } /* if */
          if (ref->dim.array.length!=1)
            fprintf(log,"\t\t\t\t<size value=\"%ld\"/>\n",(long)ref->dim.array.length);
        } /* if */
        fprintf(log,"\t\t\t</member>\n");
        cur=cur->next;
      } /* while */
    } /* if */
    assert(sym->refer!=NULL);
    for (i=0; i<sym->numrefers; i++) {
      if ((ref=sym->refer[i])!=NULL)
        fprintf(log,"\t\t\t<referrer name=\"%s\"/>\n",xmlencode(symname,funcdisplayname(symname,ref->name)));
    } /* for */
    if (sym->documentation!=NULL)
      fprintf(log,"\t\t\t%s\n",sym->documentation);
    fprintf(log,"\t\t</member>\n");
  } /* for */

  fprintf(log,"\n\t\t<!-- constants -->\n");
  for (sym=root->next; sym!=NULL; sym=sym->next) {
    if (sym->parent!=NULL)
      continue;                 /* hierarchical data type */
    assert(sym->ident==iCONSTEXPR || sym->ident==iVARIABLE
           || sym->ident==iARRAY || sym->ident==iFUNCTN);
    if (sym->ident!=iCONSTEXPR)
      continue;
    if ((sym->usage & uREAD)==0 || (sym->usage & (uENUMFIELD | uENUMROOT))!=0)
      continue;
    fprintf(log,"\t\t<member name=\"C:%s\" value=\"%"PRIdC"\">\n",funcdisplayname(symname,sym->name),sym->addr);
    if (sym->tag!=0) {
      tagsym=find_tag_byval(sym->tag);
      assert(tagsym!=NULL);
      fprintf(log,"\t\t\t<tagname value=\"%s\"/>\n",tagsym->name);
    } /* if */
    assert(sym->refer!=NULL);
    for (i=0; i<sym->numrefers; i++) {
      if ((ref=sym->refer[i])!=NULL)
        fprintf(log,"\t\t\t<referrer name=\"%s\"/>\n",xmlencode(symname,funcdisplayname(symname,ref->name)));
    } /* for */
    if (sym->documentation!=NULL)
      fprintf(log,"\t\t\t%s\n",sym->documentation);
    fprintf(log,"\t\t</member>\n");
  } /* for */

  fprintf(log,"\n\t\t<!-- variables -->\n");
  for (sym=root->next; sym!=NULL; sym=sym->next) {
    if (sym->parent!=NULL)
      continue;                 /* hierarchical data type */
    if (sym->ident!=iVARIABLE && sym->ident!=iARRAY)
      continue;
    fprintf(log,"\t\t<member name=\"F:%s\">\n",funcdisplayname(symname,sym->name));
    if (sym->tag!=0) {
      tagsym=find_tag_byval(sym->tag);
      assert(tagsym!=NULL);
      fprintf(log,"\t\t\t<tagname value=\"%s\"/>\n",tagsym->name);
    } /* if */
    assert(sym->refer!=NULL);
    if ((sym->usage & uPUBLIC)!=0)
      fprintf(log,"\t\t\t<attribute name=\"public\"/>\n");
    for (i=0; i<sym->numrefers; i++) {
      if ((ref=sym->refer[i])!=NULL)
        fprintf(log,"\t\t\t<referrer name=\"%s\"/>\n",xmlencode(symname,funcdisplayname(symname,ref->name)));
    } /* for */
    if (sym->documentation!=NULL)
      fprintf(log,"\t\t\t%s\n",sym->documentation);
    fprintf(log,"\t\t</member>\n");
  } /* for */

  fprintf(log,"\n\t\t<!-- functions -->\n");
  for (sym=root->next; sym!=NULL; sym=sym->next) {
    if (sym->parent!=NULL)
      continue;                 /* hierarchical data type */
    if (sym->ident!=iFUNCTN)
      continue;
    if ((sym->usage & (uREAD | uNATIVE))==uNATIVE)
      continue;                 /* unused native function */
    funcdisplayname(symname,sym->name);
    xmlencode(symname,symname);
    fprintf(log,"\t\t<member name=\"M:%s\" syntax=\"%s(",symname,symname);
    /* print only the names of the parameters between the parentheses */
    assert(sym->dim.arglist!=NULL);
    for (arg=0; sym->dim.arglist[arg].ident!=0; arg++) {
      int dim;
      if (arg>0)
        fprintf(log,", ");
      switch (sym->dim.arglist[arg].ident) {
      case iVARIABLE:
        fprintf(log,"%s",sym->dim.arglist[arg].name);
        break;
      case iREFERENCE:
        fprintf(log,"&amp;%s",sym->dim.arglist[arg].name);
        break;
      case iREFARRAY:
        fprintf(log,"%s",sym->dim.arglist[arg].name);
        for (dim=0; dim<sym->dim.arglist[arg].numdim;dim++)
          fprintf(log,"[]");
        break;
      case iVARARGS:
        fprintf(log,"...");
        break;
      } /* switch */
    } /* for */
    /* ??? should also print an "array return" size */
    fprintf(log,")\">\n");
    if (sym->tag!=0) {
      tagsym=find_tag_byval(sym->tag);
      assert(tagsym!=NULL);
      fprintf(log,"\t\t\t<tagname value=\"%s\"/>\n",tagsym->name);
    } /* if */
    /* check whether this function is called from the outside */
    if ((sym->usage & uNATIVE)!=0)
      fprintf(log,"\t\t\t<attribute name=\"native\"/>\n");
    if ((sym->usage & uPUBLIC)!=0)
      fprintf(log,"\t\t\t<attribute name=\"public\"/>\n");
    if (strcmp(sym->name,uMAINFUNC)==0 || strcmp(sym->name,uENTRYFUNC)==0)
      fprintf(log,"\t\t\t<attribute name=\"entry\"/>\n");
    if ((sym->usage & uNATIVE)==0)
      fprintf(log,"\t\t\t<stacksize value=\"%ld\"/>\n",(long)sym->x.stacksize);
    if (sym->states!=NULL) {
      constvalue *stlist=sym->states->first;
      assert(stlist!=NULL);     /* there should be at least one state item */
      while (stlist!=NULL && stlist->index==-1)
        stlist=stlist->next;
      assert(stlist!=NULL);     /* state id should be found */
      i=state_getfsa(stlist->index);
      assert(i>=0);             /* automaton 0 exists */
      stlist=automaton_findid(i);
      assert(stlist!=NULL);     /* automaton should be found */
      fprintf(log,"\t\t\t<automaton name=\"%s\"/>\n", !strempty(stlist->name) ? stlist->name : "(anonymous)");
      //??? dump state decision table
    } /* if */
    assert(sym->refer!=NULL);
    for (i=0; i<sym->numrefers; i++)
      if ((ref=sym->refer[i])!=NULL)
        fprintf(log,"\t\t\t<referrer name=\"%s\"/>\n",xmlencode(symname,funcdisplayname(symname,ref->name)));
    /* print all symbols that are required for this function to compile */
    for (ref=root->next; ref!=NULL; ref=ref->next) {
      if (ref==sym)
        continue;
      for (i=0; i<ref->numrefers; i++)
        if (ref->refer[i]==sym)
          fprintf(log,"\t\t\t<dependency name=\"%s\"/>\n",xmlencode(symname,funcdisplayname(symname,ref->name)));
    } /* for */
    /* print parameter list, with tag & const information, plus descriptions */
    assert(sym->dim.arglist!=NULL);
    for (arg=0; sym->dim.arglist[arg].ident!=0; arg++) {
      int dim,paraminfo;
      char *outer_start,*inner_start;
      int outer_length,inner_length;
      if (sym->dim.arglist[arg].ident==iVARARGS)
        fprintf(log,"\t\t\t<param name=\"...\">\n");
      else
        fprintf(log,"\t\t\t<param name=\"%s\">\n",sym->dim.arglist[arg].name);
      /* print the tag name(s) for each parameter */
      assert(sym->dim.arglist[arg].numtags>0);
      assert(sym->dim.arglist[arg].tags!=NULL);
      paraminfo=(sym->dim.arglist[arg].numtags>1 || sym->dim.arglist[arg].tags[0]!=0)
                || sym->dim.arglist[arg].ident==iREFERENCE
                || sym->dim.arglist[arg].ident==iREFARRAY;
      if (paraminfo)
        fprintf(log,"\t\t\t\t<paraminfo>");
      if (sym->dim.arglist[arg].numtags>1 || sym->dim.arglist[arg].tags[0]!=0) {
        assert(paraminfo);
        if (sym->dim.arglist[arg].numtags>1)
          fprintf(log," {");
        for (i=0; i<sym->dim.arglist[arg].numtags; i++) {
          if (i>0)
            fprintf(log,",");
          tagsym=find_tag_byval(sym->dim.arglist[arg].tags[i]);
          assert(tagsym!=NULL);
          fprintf(log,"%s",tagsym->name);
        } /* for */
        if (sym->dim.arglist[arg].numtags>1)
          fprintf(log,"}");
      } /* if */
      switch (sym->dim.arglist[arg].ident) {
      case iREFERENCE:
        fprintf(log," &amp;");
        break;
      case iREFARRAY:
        fprintf(log," ");
        for (dim=0; dim<sym->dim.arglist[arg].numdim; dim++) {
          if (sym->dim.arglist[arg].dim[dim]==0) {
            fprintf(log,"[]");
          } else {
            //??? find index tag
            fprintf(log,"[%d]",sym->dim.arglist[arg].dim[dim]);
          } /* if */
        } /* for */
        break;
      } /* switch */
      if (paraminfo)
        fprintf(log," </paraminfo>\n");
      /* print the user description of the parameter (parse through
       * sym->documentation)
       */
      if (sym->documentation!=NULL
          && find_xmltag(sym->documentation, "param", "name", sym->dim.arglist[arg].name,
                         &outer_start, &outer_length, &inner_start, &inner_length))
      {
        char *tail;
        fprintf(log,"\t\t\t\t%.*s\n",inner_length,inner_start);
        /* delete from documentation string */
        tail=outer_start+outer_length;
        memmove(outer_start,tail,strlen(tail)+1);
      } /* if */
      fprintf(log,"\t\t\t</param>\n");
    } /* for */
    if (sym->documentation!=NULL)
      fprintf(log,"\t\t\t%s\n",sym->documentation);
    fprintf(log,"\t\t</member>\n");
  } /* for */

  fprintf(log,"\n\t</members>\n");
  fprintf(log,"</doc>\n");
}
#endif

/* Every symbol has a referrer list, that contains the functions that use
 * the symbol. Now, if function "apple" is accessed by functions "banana" and
 * "citron", but neither function "banana" nor "citron" are used by anyone
 * else, then, by inference, function "apple" is not used either.
 */
static void reduce_referrers(symbol *root,int record_stats)
{
  int i,restart;
  symbol *sym,*ref;

  do {
    restart=0;
    for (sym=root->next; sym!=NULL; sym=sym->next) {
      if (sym->parent!=NULL)
        continue;                 /* hierarchical data type */
      if (sym->ident==iFUNCTN
          && (sym->usage & uNATIVE)==0
          && (sym->usage & uPUBLIC)==0 && strcmp(sym->name,uMAINFUNC)!=0 && strcmp(sym->name,uENTRYFUNC)!=0
          && !has_referrers(sym))
      {
        sym->usage&=~(uREAD | uWRITTEN);  /* erase usage bits if there is no referrer */
        /* find all symbols that are referred by this symbol */
        for (ref=root->next; ref!=NULL; ref=ref->next) {
          if (ref->parent!=NULL)
            continue;             /* hierarchical data type */
          assert(ref->refer!=NULL);
          for (i=0; i<ref->numrefers && ref->refer[i]!=sym; i++)
            /* nothing */;
          if (i<ref->numrefers) {
            assert(ref->refer[i]==sym);
            ref->refer[i]=NULL;
            restart++;
          } /* if */
        } /* for */
      } else if ((sym->ident==iVARIABLE || sym->ident==iARRAY)
                 && (sym->usage & uPUBLIC)==0
                 && sym->parent==NULL
                 && !has_referrers(sym))
      {
        sym->usage&=~(uREAD | uWRITTEN);  /* erase usage bits if there is no referrer */
      } /* if */
    } /* for */
    /* after removing a symbol, check whether more can be removed */
  } while (restart>0);

  /* Second phase: conservative root-based call-graph reachability to eliminate
   * unreachable self-recursive and mutually recursive function cycles.
   */
  {
    int fcount=0, fcap=64, idx, changed;
    symbol **funcs=(symbol **)malloc((size_t)fcap * sizeof(symbol *));
    unsigned char *live=NULL;
    if (funcs!=NULL) {
      for (sym=root->next; sym!=NULL; sym=sym->next) {
        if (sym->parent==NULL && sym->ident==iFUNCTN) {
          if (fcount>=fcap) {
            int ncap=fcap*2;
            symbol **nf=(symbol **)realloc(funcs, (size_t)ncap * sizeof(symbol *));
            if (nf==NULL) { free(funcs); funcs=NULL; break; }
            funcs=nf;
            fcap=ncap;
          }
          funcs[fcount++]=sym;
        }
      }
    }
    if (funcs!=NULL && fcount>0) {
      live=(unsigned char *)calloc((size_t)fcount, 1);
      if (live!=NULL) {
        /* Seed conservative roots: public, native, entry points, global refs,
         * and any uREAD function with no recorded function referrers.
         */
        for (idx=0; idx<fcount; idx++) {
          sym=funcs[idx];
          if ((sym->usage & (uPUBLIC | uNATIVE | uGLOBALREF))!=0 ||
              strcmp(sym->name, uMAINFUNC)==0 ||
              strcmp(sym->name, uENTRYFUNC)==0 ||
              ((sym->usage & uREAD)!=0 && !has_referrers(sym))) {
            live[idx]=1;
          }
        }
        /* Propagate liveness from roots along caller -> callee edges */
        do {
          changed=0;
          for (idx=0; idx<fcount; idx++) {
            if (live[idx])
              continue;
            sym=funcs[idx];
            if ((sym->usage & uREAD)==0)
              continue;
            for (i=0; i<sym->numrefers; i++) {
              symbol *caller=sym->refer[i];
              int ci, found=0;
              if (caller==NULL)
                continue;
              for (ci=0; ci<fcount; ci++) {
                if (funcs[ci]==caller) {
                  found=1;
                  if (live[ci]) {
                    live[idx]=1;
                    changed=1;
                  }
                  break;
                }
              }
              /* Conservatively preserve if referrer is unknown/external */
              if (!found) {
                live[idx]=1;
                changed=1;
              }
              if (live[idx])
                break;
            }
          }
        } while (changed);

        /* Prune unreachable cycle functions */
        changed=0;
        for (idx=0; idx<fcount; idx++) {
          sym=funcs[idx];
          if (!live[idx] && (sym->usage & uREAD)!=0 &&
              (sym->usage & (uPUBLIC | uNATIVE | uGLOBALREF))==0 &&
              strcmp(sym->name, uMAINFUNC)!=0 && strcmp(sym->name, uENTRYFUNC)!=0) {
            sym->usage &= ~(uREAD | uWRITTEN);
            if (record_stats)
              opt_stats.dce_cycles_removed++;
            changed=1;
            for (ref=root->next; ref!=NULL; ref=ref->next) {
              if (ref->parent!=NULL || ref->refer==NULL)
                continue;
              for (i=0; i<ref->numrefers; i++) {
                if (ref->refer[i]==sym)
                  ref->refer[i]=NULL;
              }
            }
          }
        }
        /* Clear global variables/arrays referenced only by dead cycle functions */
        if (changed) {
          for (sym=root->next; sym!=NULL; sym=sym->next) {
            if ((sym->ident==iVARIABLE || sym->ident==iARRAY) &&
                (sym->usage & uPUBLIC)==0 &&
                (sym->usage & uGLOBALREF)==0 &&
                sym->parent==NULL &&
                !has_referrers(sym)) {
              sym->usage &= ~(uREAD | uWRITTEN);
            }
          }
        }
        free(live);
      }
      free(funcs);
    }
  }
}

#if !defined SC_LIGHT
static long max_stacksize_recurse(symbol **sourcesym,symbol *sym,symbol **rsourcesym,long basesize,int *pubfuncparams,int *recursion)
{
  long size,maxsize;
  int i,stkpos;

  assert(sourcesym!=NULL);
  assert(sym!=NULL);
  assert(sym->ident==iFUNCTN);
  assert((sym->usage & uNATIVE)==0);
  assert(recursion!=NULL);

  maxsize=sym->x.stacksize;
  for (i=0; i<sym->numrefers; i++) {
    if (sym->refer[i]!=NULL) {
      assert(sym->refer[i]->ident==iFUNCTN);
      assert((sym->refer[i]->usage & uNATIVE)==0); /* a native function cannot refer to a user-function */
      *(rsourcesym)=sym;
      *(rsourcesym+1)=NULL;
      for (stkpos=0; sourcesym[stkpos]!=NULL; stkpos++) {
        if (sym->refer[i]==sourcesym[stkpos]) {   /* recursion detection */
          *recursion=1;
          goto break_recursion;         /* recursion was detected, quit loop */
        } /* if */
      } /* for */
      /* add this symbol to the stack */
      sourcesym[stkpos]=sym;
      sourcesym[stkpos+1]=NULL;
      /* check size of callee */
      size=max_stacksize_recurse(sourcesym,sym->refer[i],rsourcesym+1,sym->x.stacksize,pubfuncparams,recursion);
      if (maxsize<size)
        maxsize=size;
      /* remove this symbol from the stack */
      sourcesym[stkpos]=NULL;
    } /* if */
  } /* for */
  break_recursion:

  if ((sym->usage & uPUBLIC)!=0) {
    /* Find out how many parameters a public function has, then see if this
     * is bigger than some maximum
     */
    arginfo *arg=sym->dim.arglist;
    int count=0;
    assert(arg!=0);
    while (arg->ident!=0) {
      count++;
      arg++;
    } /* while */
    assert(pubfuncparams!=0);
    if (count>*pubfuncparams)
      *pubfuncparams=count;
  } /* if */

  return maxsize+basesize;
}

static long max_stacksize(symbol *root,int *recursion)
{
  /* Loop over all non-native functions. For each function, loop
   * over all of its referrers, accumulating the stack requirements.
   * Detect (indirect) recursion with a "mark-and-sweep" algorithm.
   * I (mis-)use the "compound" field of the symbol structure for
   * the marker, as this field is unused for functions.
   *
   * Note that the stack is shared with the heap. A host application
   * may "eat" cells from the heap as well, through amx_Allot(). The
   * stack requirements are thus only an estimate.
   */
  long size,maxsize;
  int maxparams,numfunctions;
  symbol *sym;
  symbol **symstack,**rsymstack;

  assert(root!=NULL);
  assert(recursion!=NULL);
  /* count number of functions (for allocating the stack for recursion detection) */
  numfunctions=0;
  for (sym=root->next; sym!=NULL; sym=sym->next) {
    if (sym->ident==iFUNCTN) {
      assert(sym->compound==0);
      if ((sym->usage & uNATIVE)==0)
        numfunctions++;
    } /* if */
  } /* if */
  /* allocate function symbol stack */
  symstack=(symbol **)malloc((numfunctions+1)*sizeof(symbol*));
  rsymstack=(symbol **)malloc((numfunctions+1)*sizeof(symbol*));
  if (symstack==NULL || rsymstack==NULL)
    error(103);         /* insufficient memory (fatal error) */
  memset(symstack,0,(numfunctions+1)*sizeof(symbol*));
  memset(rsymstack,0,(numfunctions+1)*sizeof(symbol*));

  maxsize=0;
  maxparams=0;
  *recursion=0;         /* assume no recursion */
  for (sym=root->next; sym!=NULL; sym=sym->next) {
    int recursion_detected;
    /* drop out if this is not a user-implemented function */
    if (sym->ident!=iFUNCTN || (sym->usage & uNATIVE)!=0)
      continue;
    /* accumulate stack size for this symbol */
    symstack[0]=sym;
    assert(symstack[1]==NULL);
    recursion_detected=0;
    size=max_stacksize_recurse(symstack,sym,rsymstack,0L,&maxparams,&recursion_detected);
    if (recursion_detected && pc_recursion) {
      if (rsymstack[1]==NULL) {
        pc_printf("recursion detected: function %s directly calls itself\n", sym->name);
      } else {
        int i;
        pc_printf("recursion detected: function %s indirectly calls itself:\n", sym->name);
        pc_printf("%s ", sym->name);
        for (i=1; rsymstack[i]!=NULL; i++) {
          pc_printf("<- %s ", rsymstack[i]->name);
        }
        pc_printf("<- %s\n", sym->name);
      }
      *recursion=recursion_detected;
    }
    assert(size>=0);
    if (maxsize<size)
      maxsize=size;
  } /* for */

  free((void*)symstack);
  free((void*)rsymstack);
  maxsize++;                  /* +1 because a zero cell is always pushed on top
                               * of the stack to catch stack overwrites */
  return maxsize+(maxparams+1);/* +1 because # of parameters is always pushed on entry */
}
#endif

/*  testsymbols - test for unused local or global variables
 *
 *  "Public" functions are excluded from the check, since these
 *  may be exported to other object modules.
 *  Labels are excluded from the check if the argument 'testlabs'
 *  is 0. Thus, labels are not tested until the end of the function.
 *  Constants may also be excluded (convenient for global constants).
 *
 *  When the nesting level drops below "level", the check stops.
 *
 *  The function returns whether there is an "entry" point for the file.
 *  This flag will only be 1 when browsing the global symbol table.
 */
static int testsymbols(symbol *root,int level,int testlabs,int testconst)
{
  char symname[2*sNAMEMAX+16];
  int entry=FALSE;

  symbol *sym=root->next;
  while (sym!=NULL && sym->compound>=level) {
    switch (sym->ident) {
    case iLABEL:
      if (testlabs) {
        if ((sym->usage & uDEFINE)==0) {
          error_suggest(19,sym->name,NULL,estSYMBOL,esfLABEL);  /* not a label: ... */
        } else if ((sym->usage & uREAD)==0) {
          errorset(sSETPOS,sym->lnumber);
          error(203,sym->name);     /* symbol isn't used: ... */
          errorset(sSETPOS,-1);
        } /* if */
      } /* if */
      break;
    case iFUNCTN:
      if ((sym->usage & (uDEFINE | uREAD | uNATIVE | uSTOCK | uPUBLIC))==uDEFINE) {
        funcdisplayname(symname,sym->name);
        if (!strempty(symname))
          error(203,symname);       /* symbol isn't used ... (and not public/native/stock) */
      } /* if */
      if ((sym->usage & uPUBLIC)!=0 || strcmp(sym->name,uMAINFUNC)==0)
        entry=TRUE;                 /* there is an entry point */
      /* also mark the function to the debug information */
      if (((sym->usage & uREAD)!=0 || (sym->usage & uPUBLIC)!=0) && (sym->usage & uNATIVE)==0)
        insert_dbgsymbol(sym);
      break;
    case iCONSTEXPR:
      if (testconst && (sym->usage & uREAD)==0) {
        errorset(sSETPOS,sym->lnumber);
        error(203,sym->name);       /* symbol isn't used: ... */
        errorset(sSETPOS,-1);
      } /* if */
      break;
    default:
      /* a variable */
      if (sym->parent!=NULL)
        break;                      /* hierarchical data type */
      if ((sym->usage & (uWRITTEN | uREAD | uSTOCK | uPUBLIC))==0) {
        errorset(sSETPOS,sym->lnumber);
        error(203,sym->name,sym->lnumber);  /* symbol isn't used (and not stock) */
        errorset(sSETPOS,-1);
      } else if ((sym->usage & (uREAD | uSTOCK | uPUBLIC))==0 && sym->ident!=iREFERENCE) {
        errorset(sSETPOS,sym->lnumber);
        error(204,sym->name);       /* value assigned to symbol is never used */
        errorset(sSETPOS,-1);
      } else if ((sym->usage & (uWRITTEN | uPUBLIC | uCONST))==0 && sym->ident==iREFARRAY) {
        int warn = 1;
        symbol* depend = finddepend(sym);
        while (depend != NULL) {
          if ((depend->usage & (uWRITTEN | uPUBLIC | uCONST)) != 0) {
            warn = 0;
            break;
          }
          depend = finddepend(depend);
        } /* while */
        if (warn) {
          errorset(sSETPOS, sym->lnumber);
          error(214, sym->name);       /* make array argument "const" */
          errorset(sSETPOS, -1);
        } /* if */
      } /* if */
      /* also mark the variable (local or global) to the debug information */
      if ((sym->usage & (uWRITTEN | uREAD))!=0 && (sym->usage & uNATIVE)==0)
        insert_dbgsymbol(sym);
    } /* if */
    sym=sym->next;
  } /* while */

  return entry;
}

static cell calc_array_datasize(symbol *sym, cell *offset)
{
  cell length;

  assert(sym!=NULL);
  assert(sym->ident==iARRAY || sym->ident==iREFARRAY);
  length=sym->dim.array.length;
  if (sym->dim.array.level > 0) {
    cell sublength=calc_array_datasize(finddepend(sym),offset);
    if (offset!=NULL)
      *offset=length*(*offset+sizeof(cell));
    if (sublength>0)
      length*=sublength;
    else
      length=0;
  } else {
    if (offset!=NULL)
      *offset=0;
  } /* if */
  return length;
}

static void destructsymbols(symbol *root,int level)
{
  cell offset=0;
  int savepri=FALSE;
  symbol *sym=root->next;
  while (sym!=NULL && sym->compound>=level) {
    if ((sym->ident==iVARIABLE || sym->ident==iARRAY) && !(sym->vclass==sSTATIC && sym->fnumber==-1) && !(sym->usage&uNODESTRUCT)) {
      char symbolname[16];
      symbol *opsym;
      cell elements;
      /* check that the '~' operator is defined for this tag */
      operator_symname(symbolname,"~",sym->tag,0,1,0);
      if ((opsym=findglb(symbolname,sGLOBAL))!=NULL) {
        if ((opsym->usage & uMISSING)!=0 || (opsym->usage & uPROTOTYPED)==0) {
          char symname[2*sNAMEMAX+16];  /* allow space for user defined operators */
          funcdisplayname(symname,opsym->name);
          if ((opsym->usage & uMISSING)!=0)
            error(4,symname);           /* function not defined */
          if ((opsym->usage & uPROTOTYPED)==0)
            error(71,symname);          /* operator must be declared before use */
        } /* if */
        /* save PRI, in case of a return statment */
        if (!savepri) {
          pushreg(sPRI);        /* right-hand operand is in PRI */
          savepri=TRUE;
        } /* if */
        /* if the variable is an array, get the number of elements */
        if (sym->ident==iARRAY) {
          /* according to the PAWN Implementer Guide, the destructor
           * should be triggered for the data of the array only; hence
           * if the array is a part of a larger array, it must be ignored
           * as it's parent would(or has already) trigger(ed) the destructor
           */
          if (sym->parent!=NULL) {
            sym=sym->next;
            continue;
          } /* if */
          elements=calc_array_datasize(sym,&offset);
          /* "elements" can be zero when the variable is declared like
           *    new mytag: myvar[2][] = { {1, 2}, {3, 4} }
           * one should declare all dimensions!
           */
          if (elements==0)
            error(46,sym->name);        /* array size is unknown */
        } else {
          elements=1;
          offset=0;
        } /* if */
        pushval(elements);
        /* call the '~' operator */
        address(sym,sPRI);
        addconst(offset);       /* add offset to array data to the address */
        pushreg(sPRI);
        pushval(2*sizeof(cell));/* 2 parameters */
        assert(opsym->ident==iFUNCTN);
        ffcall(opsym,NULL,1);
        if (sc_status!=statSKIP)
          markusage(opsym,uREAD);   /* do not mark as "used" when this call itself is skipped */
        if ((opsym->usage & uNATIVE)!=0 && opsym->x.lib!=NULL)
          opsym->x.lib->value += 1; /* increment "usage count" of the library */
      } /* if */
    } /* if */
    sym=sym->next;
  } /* while */
  /* restore PRI, if it was saved */
  if (savepri)
    popreg(sPRI);
}

static constvalue *insert_constval(constvalue *prev,constvalue *next,
                                   const char *name,cell val,int index)
{
  constvalue *cur;

  if ((cur=(constvalue*)malloc(sizeof(constvalue)))==NULL)
    error(103);       /* insufficient memory (fatal error) */
  memset(cur,0,sizeof(constvalue));
  if (name!=NULL) {
    assert(strlen(name)<sNAMEMAX+1);
    strcpy(cur->name,name);
  } /* if */
  cur->value=val;
  cur->index=index;
  cur->next=next;
  if (prev!=NULL)
    prev->next=cur;
  return cur;
}

SC_FUNC constvalue *append_constval(constvalue_root *table,const char *name,
                                    cell val,int index)
{
  constvalue *newvalue;

  if (table->last!=NULL) {
    newvalue=insert_constval(table->last,NULL,name,val,index);
  } else {
    newvalue=insert_constval(NULL,NULL,name,val,index);
    table->first=newvalue;
  } /* if */
  table->last=newvalue;
  return newvalue;
}

SC_FUNC constvalue *find_constval(constvalue_root *table,char *name,int index)
{
  constvalue *ptr = table->first;

  while (ptr!=NULL) {
    if (strcmp(name,ptr->name)==0 && ptr->index==index)
      return ptr;
    ptr=ptr->next;
  } /* while */
  return NULL;
}

static constvalue *find_constval_byval(constvalue_root *table,cell val)
{
  constvalue *ptr = table->first;

  while (ptr!=NULL) {
    if (ptr->value==val)
      return ptr;
    ptr=ptr->next;
  } /* while */
  return NULL;
}

#if 0   /* never used */
static int delete_constval(constvalue_root *table,char *name)
{
  constvalue *prev=NULL;
  constvalue *cur=table->first;

  while (cur!=NULL) {
    if (strcmp(name,cur->name)==0) {
      if (prev!=NULL)
        prev->next=cur->next;
      else
        table->first=cur->next;
      if (table->last==cur)
        table->last=prev;
      free(cur);
      return TRUE;
    } /* if */
    prev=cur;
    cur=cur->next;
  } /* while */
  return FALSE;
}
#endif

SC_FUNC void delete_consttable(constvalue_root *table)
{
  constvalue *cur=table->first, *next;

  while (cur!=NULL) {
    next=cur->next;
    free(cur);
    cur=next;
  } /* while */
  memset(table,0,sizeof(constvalue_root));
}

/*  add_constant
 *
 *  Adds a symbol to the symbol table. Returns NULL on failure.
 */
SC_FUNC symbol *add_constant(char *name,cell val,int vclass,int tag)
{
  symbol *sym;

  /* Test whether a global or local symbol with the same name exists. Since
   * constants are stored in the symbols table, this also finds previously
   * defind constants. */
  sym=findglb(name,sSTATEVAR);
  if (sym==NULL)
    sym=findloc(name);
  if (sym!=NULL) {
    int redef=0;
    if (sym->ident!=iCONSTEXPR)
      redef=1;                  /* redefinition a function/variable to a constant is not allowed */
    if ((sym->usage & uENUMFIELD)!=0) {
      /* enum field, special case if it has a different tag and the new symbol is also an enum field */
      constvalue *tagid;
      symbol *tagsym;
      if (sym->tag==tag)
        redef=1;                /* enumeration field is redefined (same tag) */
      tagid=find_tag_byval(tag);
      if (tagid==NULL) {
        redef=1;                /* new constant does not have a tag */
      } else {
        tagsym=findconst(tagid->name,NULL);
        if (tagsym==NULL || (tagsym->usage & uENUMROOT)==0)
          redef=1;              /* new constant is not an enumeration field */
      } /* if */
      /* in this particular case (enumeration field that is part of a different
       * enum, and non-conflicting with plain constants) we want to be able to
       * redefine it
       */
      if (!redef)
        goto redef_enumfield;
    } else if (sym->tag!=tag) {
      redef=1;                  /* redefinition of a constant (non-enum) to a different tag is not allowed */
    } /* if */
    if (redef) {
      error(21,name);           /* symbol already defined */
      return NULL;
    } else if (sym->addr!=val) {
      error(201,name);          /* redefinition of constant (different value) */
      sym->addr=val;            /* set new value */
    } /* if */
    /* silently ignore redefinitions of constants with the same value & tag */
    return sym;
  } /* if */

  /* constant doesn't exist yet (or is allowed to be redefined) */
redef_enumfield:
  sym=addsym(name,val,iCONSTEXPR,vclass,tag,uDEFINE);
  assert(sym!=NULL);            /* fatal error 103 must be given on error */
  return sym;
}

/* add_builtin_constant
 *
 * Adds a predefined constant to the symbol table.
 */
SC_FUNC symbol *add_builtin_constant(char *name,cell val,int vclass,int tag)
{
  symbol *sym;

  sym=add_constant(name,val,vclass,tag);
  sym->flags|=flagPREDEF;
  return sym;
}

/*  add_builtin_string_constant
 *
 *  Adds a predefined string constant to the symbol table.
 */
SC_FUNC symbol *add_builtin_string_constant(char *name,const char *val,
                                            int vclass)
{
  symbol *sym;

  /* Test whether a global or local symbol with the same name exists. Since
   * constants are stored in the symbols table, this also finds previously
   * defind constants. */
  sym=findglb(name,sSTATEVAR);
  if (sym==NULL)
    sym=findloc(name);
  if (sym!=NULL) {
    if (sym->ident!=iARRAY) {
      error(21,name);           /* symbol already defined */
      return NULL;
    } /* if */
  } else {
    sym=addsym(name,0,iARRAY,vclass,0,uDEFINE | uSTOCK);
  } /* if */
  sym->addr=(litidx+glb_declared)*sizeof(cell);
  /* Store this constant only if it's used somewhere. This can be detected
   * in the second stage. */
  if (sc_status==statIDLE
      || (sc_status==statWRITE && (sym->usage & uREAD)!=0)) {
    assert(litidx==0);
    begdseg();
    while (*val!='\0')
      litadd(*val++);
    litadd(0);
    glb_declared+=litidx;
    dumplits();
    litidx=0;
  }
  sym->usage|=uDEFINE;
  sym->flags|=flagPREDEF;
  return sym;
}

static void parse_inline_func(void)
{
  symbol *mangled_sym, *loc_sym;
  symbol *saved_loctab;
  symbol *saved_parent_loctab;
  symbol *saved_nested_curfunc;
  symbol *saved_curfunc;
  symbol parent_head;
  cell save_declared;
  int save_lastst;
  int save_nestlevel;
  int save_rettype;
  int save_sc_curstates;
  int tok, tag, argcnt;
  cell val;
  char *str;
  char symbolname[sNAMEMAX + 1];
  char mangledname[sNAMEMAX + 1];

  int func_label;

  if (curfunc == NULL) {
    error(10); /* illegal function or declaration */
    return;
  }

  tag = pc_addtag(NULL);
  tok = lex(&val, &str);
  if (tok != tSYMBOL) {
    error(20, str); /* invalid symbol name */
    return;
  }
  if (strlen(str) > sNAMEMAX) {
    error(250, str, sNAMEMAX);
    return;
  }
  strcpy(symbolname, str);

  if (!matchtoken('(')) {
    error(10);
    return;
  }

  /* Check if symbol with same name already exists in current local scope */
  if (findloc(symbolname) != NULL) {
    error(21, symbolname); /* symbol already defined */
    return;
  }

  /* Generate mangled global name */
  inline_counter++;
  sprintf(mangledname, "__i$%04x", inline_counter);

  mangled_sym = fetchfunc(mangledname, tag);
  if (mangled_sym == NULL)
    return;

  func_label = getlabel();
  mangled_sym->addr = func_label;
  mangled_sym->usage |= uSTOCK;
  if (mangled_sym->capture_list != NULL) {
    capture_item_t *item = mangled_sym->capture_list;
    while (item != NULL) {
      capture_item_t *next = item->next;
      free(item);
      item = next;
    }
    mangled_sym->capture_list = NULL;
  }

  /* Save parent context */
  saved_loctab = loctab.next;
  loctab.next = NULL;
  saved_parent_loctab = parent_loctab;
  memset(&parent_head, 0, sizeof(symbol));
  parent_head.next = saved_loctab;
  parent_head.parent = saved_parent_loctab;
  parent_loctab = &parent_head;

  saved_nested_curfunc = nested_curfunc;
  nested_curfunc = mangled_sym;

  saved_curfunc = curfunc;
  curfunc = mangled_sym;

  save_declared = declared;
  save_lastst = lastst;
  save_nestlevel = nestlevel;
  save_rettype = rettype;
  save_sc_curstates = sc_curstates;

  declared = 0;
  lastst = 0;
  nestlevel = 0;
  rettype = (mangled_sym->usage & uRETVALUE);
  sc_curstates = 0;

  /* Parse explicit parameters */
  argcnt = declargs(mangled_sym, FALSE);

  /* Register local symbol in parent's loctab so it can be called recursively */
  symbol *inline_args = loctab.next;
  loctab.next = parent_head.next;
  loc_sym = addsym(symbolname, func_label, iFUNCTN, sLOCAL, tag, uSTOCK | uREAD | uDEFINE);
  parent_head.next = loctab.next;
  loctab.next = inline_args;
  if (loc_sym != NULL) {
    loc_sym->is_inline_func = TRUE;
    loc_sym->mangled_sym = mangled_sym;
    loc_sym->capture_list = mangled_sym->capture_list;
    loc_sym->dim.arglist = mangled_sym->dim.arglist;
    loc_sym->compound = save_nestlevel;
  }

  if (sc_status == statWRITE) {
    deferred_capture_start();
    begcseg();
    setlabel(func_label);
    mangled_sym->usage |= uDEFINE;
    startfunc(mangled_sym->name, TRUE);
    define_args();
  }

  /* Parse function body */
  statement(NULL, FALSE);

  if ((rettype & uRETVALUE) != 0)
    mangled_sym->usage |= uRETVALUE;

  if (sc_status == statWRITE) {
    if (declared != 0) {
      modstk((int)declared * sizeof(cell));
      declared = 0;
    }
    if (lastst != tRETURN && lastst != tGOTO) {
      destructsymbols(&loctab, 0);
      ldconst(0, sPRI);
      ffret(TRUE);
    }
    endfunc();
    mangled_sym->codeaddr = code_idx;
    deferred_capture_end();
  }

  /* Clean up local symbols of the inline function */
  delete_symbols(&loctab, 0, TRUE, TRUE);
  loctab.next = parent_head.next;

  /* Restore parent context */
  parent_loctab = saved_parent_loctab;
  nested_curfunc = saved_nested_curfunc;
  curfunc = saved_curfunc;
  declared = save_declared;
  lastst = save_lastst;
  nestlevel = save_nestlevel;
  rettype = save_rettype;
  sc_curstates = save_sc_curstates;

  if (loc_sym != NULL) {
    loc_sym->capture_list = mangled_sym->capture_list;
    if ((mangled_sym->usage & uRETVALUE) != 0)
      loc_sym->usage |= uRETVALUE;
  }
}

/*  statement           - The Statement Parser
 *
 *  This routine is called whenever the parser needs to know what statement
 *  it encounters (i.e. whenever program syntax requires a statement).
 */
static void statement(int *lastindent,int allow_decl)
{
  int tok,save;
  cell val;
  char *st;

  if (!freading) {
    error(36);                  /* empty statement */
    return;
  } /* if */
  errorset(sRESET,0);

  tok=lex(&val,&st);
  if ((emit_flags & efBLOCK)!=0) {
    emit_parse_line();
    if (matchtoken('}'))
      emit_flags &= ~efBLOCK;
    return;
  } /* if */
  if (tok!='{') {
    insert_dbgline(fline);
    setline(TRUE);
  } /* if */
  /* lex() has set stmtindent */
  if (lastindent!=NULL && tok!=tLABEL) {
    if (*lastindent>=0 && *lastindent!=stmtindent && !indent_nowarn && sc_tabsize>0)
      error(217);               /* loose indentation */
    *lastindent=stmtindent;
    indent_nowarn=FALSE;        /* if warning was blocked, re-enable it */
  } /* if */
  switch (tok) {
  case 0:
    /* nothing */
    break;
  case tNEW:
    if (allow_decl) {
      declloc(FALSE);
      lastst=tNEW;
    } else {
      error(3);                 /* declaration only valid in a block */
    } /* if */
    break;
  case tSTATIC:
    if (matchtoken(tENUM))
      decl_enum(sLOCAL,FALSE);
    else if (allow_decl) {
      declloc(TRUE);
      lastst=tNEW;
    } else {
      error(3);                 /* declaration only valid in a block */
    } /* if */
    break;
  case '{':
  case tBEGIN:
    save=fline;
    if (!matchtoken('}'))       /* {} is the empty statement */
      compound(save==fline,tok);
    /* lastst (for "last statement") does not change */
    break;
  case ';':
    error(36);                  /* empty statement */
    break;
  case tIF:
    lastst=doif();
    break;
  case tWHILE:
    lastst=dowhile();
    break;
  case tDO:
    lastst=dodo();
    break;
  case tFOR:
    lastst=dofor();
    break;
  case tSWITCH:
    doswitch();
    lastst=tSWITCH;
    break;
  case tCASE:
  case tDEFAULT:
    error(14);     /* not in switch */
    break;
  case tGOTO:
    dogoto();
    lastst=tGOTO;
    break;
  case tLABEL:
    dolabel();
    lastst=tLABEL;
    break;
  case tRETURN:
    doreturn();
    lastst=tRETURN;
    break;
  case tBREAK:
    dobreak();
    lastst=tBREAK;
    break;
  case tCONTINUE:
    docont();
    lastst=tCONTINUE;
    break;
  case tEXIT:
    doexit();
    lastst=tEXIT;
    break;
  case tASSERT:
    doassert();
    lastst=tASSERT;
    break;
  case tSLEEP:
    dosleep();
    lastst=tSLEEP;
    break;
  case tSTATE:
    dostate();
    lastst=tSTATE;
    break;
  case tCONST:
    decl_const(sLOCAL);
    break;
  case tENUM:
    matchtoken(tSTATIC);
    decl_enum(sLOCAL,FALSE);
    break;
  case t__INLINE:
    parse_inline_func();
    break;
  case t__EMIT: {
    extern char *sc_tokens[];
    const unsigned char *bck_lptr=lptr-strlen(sc_tokens[tok-tFIRST]);
    if (matchtoken('{')) {
      emit_flags |= efBLOCK;
      lastst=t__EMIT;
      break;
    } /* if */
    lptr=bck_lptr;
    lexclr(FALSE);
    tok=lex(&val,&st);
  } /* case */
  /* fallthrough */
  default:          /* non-empty expression */
    if (tok==tSYMBOL && strcmp(st,"delete")==0 && findloc("delete")==NULL && findglb("delete",sGLOBAL)==NULL) {
      int dtag=0;
      sc_need_slice_rt=TRUE;
      doexpr(TRUE,FALSE,FALSE,FALSE,&dtag,NULL,TRUE);
      needtoken(tTERM);
      if (sc_last_expr_own_sym!=NULL && sc_last_expr_own_sym->own_mode!=owNONE) {
        if (own_check_delete(sc_last_expr_own_sym))
          own_mark_destroyed(sc_last_expr_own_sym);
      }
      if (sc_last_expr_strict_type==stJSON) {
        symbol *fsym=findglb("__json_destroy",sGLOBAL);
        sc_need_json_rt=TRUE;
        pushreg(sPRI);
        pushval(sizeof(cell));
        if (fsym!=NULL && fsym->ident==iFUNCTN) {
          ffcall(fsym,NULL,1);
          if (sc_status!=statSKIP)
            markusage(fsym,uREAD);
        }
      } else if (sc_last_expr_is_string) {
        symbol *fsym=findglb("__str_free",sGLOBAL);
        pushreg(sPRI);
        pushval(sizeof(cell));
        if (fsym!=NULL && fsym->ident==iFUNCTN) {
          ffcall(fsym,NULL,1);
          if (sc_status!=statSKIP)
            markusage(fsym,uREAD);
        }
      } else if (sc_last_expr_is_slice) {
        symbol *fsym=findglb("__slice_free",sGLOBAL);
        pushreg(sPRI);
        pushval(sizeof(cell));
        if (fsym!=NULL && fsym->ident==iFUNCTN) {
          ffcall(fsym,NULL,1);
          if (sc_status!=statSKIP)
            markusage(fsym,uREAD);
        }
      } else {
        if (sc_last_expr_strict_type==stCLASS && sc_last_expr_class_id>0) {
          class_info_t *dcls=oop_find_class_by_id(sc_last_expr_class_id);
          if (dcls!=NULL && oop_has_any_dtor(dcls)) {
            pushreg(sPRI); /* save obj */
            oop_emit_dtor_call(dcls);
            popreg(sPRI);  /* restore obj */
          }
        }
        {
          symbol *fsym=findglb("__rt_heap_free",sGLOBAL);
          pushreg(sPRI);
          pushval(sizeof(cell));
          if (fsym!=NULL && fsym->ident==iFUNCTN) {
            ffcall(fsym,NULL,1);
            if (sc_status!=statSKIP)
              markusage(fsym,uREAD);
          }
        }
      }
      lastst=tEXPR;
      break;
    }
    sc_allowproccall=optproccall;
    lexpush();      /* analyze token later */
    doexpr(TRUE,TRUE,TRUE,TRUE,NULL,NULL,FALSE);
    needtoken(tTERM);
    lastst=tEXPR;
    sc_allowproccall=FALSE;
  } /* switch */
}

static void compound(int stmt_sameline,int starttok)
{
  int indent=-1;
  cell save_decl=declared;
  int count_stmt=0;
  int block_start=fline;  /* save line where the compound block started */
  int endtok;

  /* if there is more text on this line, we should adjust the statement indent */
  if (stmt_sameline) {
    int i;
    const unsigned char *p=lptr;
    /* go back to the opening brace */
    while (*p!=starttok) {
      assert(p>pline);
      p--;
    } /* while */
    assert(*p==starttok);  /* it should be found */
    /* go forward, skipping white-space */
    p++;
    while (*p<=' ' && *p!='\0')
      p++;
    assert(*p!='\0'); /* a token should be found */
    stmtindent=0;
    for (i=0; i<(int)(p-pline); i++)
      if (pline[i]=='\t' && sc_tabsize>0)
        stmtindent += (int)(sc_tabsize - (stmtindent+sc_tabsize) % sc_tabsize);
      else
        stmtindent++;
  } /* if */

  endtok=(starttok=='{') ? '}' : tEND;
  nestlevel+=1;                 /* increase compound statement level */
  while (matchtoken(endtok)==0){/* repeat until compound statement is closed */
    if (!freading){
      error(30,block_start);    /* compound block not closed at end of file */
      break;
    } else {
      int is_unreach=(count_stmt>0 && (lastst==tRETURN || lastst==tBREAK || lastst==tCONTINUE || lastst==tENDLESS));
      if (is_unreach)
        error(225);             /* unreachable code */
      if (is_unreach && pc_optimize>sOPTIMIZE_NONE && sc_status==statWRITE &&
          (curfunc==NULL || (curfunc->flags & flagHASGOTO)==0)) {
        cell saved_cidx=code_idx;
        cell saved_glb=glb_declared;
        int saved_lastst=lastst;
        sc_status=statSKIP;
        statement(&indent,TRUE);
        sc_status=statWRITE;
        if (code_idx>saved_cidx)
          opt_stats.cfg_bytes_saved+=(unsigned long)(code_idx - saved_cidx);
        code_idx=saved_cidx;
        glb_declared=saved_glb;
        lastst=saved_lastst;
      } else {
        statement(&indent,TRUE);  /* do a statement */
      }
      count_stmt++;
    } /* if */
  } /* while */
  if (lastst!=tRETURN && lastst!=tBREAK && lastst!=tCONTINUE && lastst!=tGOTO) {
    own_scope_cleanup(nestlevel);
    if (nestlevel >= 1 || (curfunc->flags & flagNAKED)==0)
      destructsymbols(&loctab,nestlevel);
  } else {
    own_scope_pop(nestlevel);
  }
  if (lastst!=tRETURN && lastst!=tGOTO && lastst!=tBREAK && lastst!=tCONTINUE)
    if (nestlevel >= 1 || (curfunc->flags & flagNAKED)==0)
      modstk((int)(declared-save_decl)*sizeof(cell)); /* delete local variable space */
  testsymbols(&loctab,nestlevel,FALSE,TRUE);        /* look for unused block locals */
  declared=save_decl;
  delete_symbols(&loctab,nestlevel,FALSE,TRUE);     /* erase local symbols, but
                                                     * retain block local labels
                                                     * (within the function) */
  nestlevel-=1;                 /* decrease compound statement level */
}

/*  doexpr
 *
 *  Global references: stgidx   (referred to only)
 */
static int doexpr(int comma,int chkeffect,int allowarray,int mark_endexpr,
                  int *tag,symbol **symptr,int chkfuncresult)
{
  int index,ident;
  int localstaging=FALSE;
  cell val;

  if (!staging) {
    stgset(TRUE);               /* start stage-buffering */
    localstaging=TRUE;
    assert(stgidx==0);
  } /* if */
  index=stgidx;
  errorset(sEXPRMARK,0);
  do {
    /* on second round through, mark the end of the previous expression */
    if (index!=stgidx)
      markexpr(sEXPR,NULL,0);
    pc_sideeffect=FALSE;
    ident=expression(&val,tag,symptr,chkfuncresult);
    if (!allowarray && (ident==iARRAY || ident==iREFARRAY))
      error(33,"-unknown-");    /* array must be indexed */
    if (chkeffect && !pc_sideeffect)
      error(215);               /* expression has no effect */
    sc_allowproccall=FALSE;     /* cannot use "procedure call" syntax anymore */
  } while (comma && matchtoken(',')); /* more? */
  if (mark_endexpr)
    markexpr(sEXPR,NULL,0);     /* optionally, mark the end of the expression */
  errorset(sEXPRRELEASE,0);
  if (localstaging) {
    stgout(index);
    stgset(FALSE);              /* stop staging */
  } /* if */
  return ident;
}

/*  constexpr
 */
SC_FUNC int constexpr(cell *val,int *tag,symbol **symptr)
{
  int ident,index;
  cell cidx;

  stgset(TRUE);         /* start stage-buffering */
  stgget(&index,&cidx); /* mark position in code generator */
  errorset(sEXPRMARK,0);
  ident=expression(val,tag,symptr,FALSE);
  stgdel(index,cidx);   /* scratch generated code */
  stgset(FALSE);        /* stop stage-buffering */
  if (ident!=iCONSTEXPR) {
    error(8);           /* must be constant expression */
    if (val!=NULL)
      *val=0;
    if (tag!=NULL)
      *tag=0;
    if (symptr!=NULL)
      *symptr=NULL;
  } /* if */
  errorset(sEXPRRELEASE,0);
  return (ident==iCONSTEXPR);
}

/*  test
 *
 *  In the case a "simple assignment" operator ("=") is used within a test,
 *  the warning "possibly unintended assignment" is displayed. This routine
 *  sets the global variable "sc_intest" to true, it is restored upon termination.
 *  In the case the assignment was intended, use parantheses around the
 *  expression to avoid the warning; primary() sets "sc_intest" to 0.
 *
 *  Global references: sc_intest (altered, but restored upon termination)
 */
static int test(int label,int parens,int invert)
{
  return test_ex(label,parens,invert,FALSE);
}

static int test_ex(int label,int parens,int invert,int skip_const_jump)
{
  int index,tok;
  cell cidx;
  int ident,tag;
  int endtok;
  cell constval;
  symbol *sym;
  int localstaging=FALSE;

  if (!staging) {
    stgset(TRUE);               /* start staging */
    localstaging=TRUE;
    #if !defined NDEBUG
      stgget(&index,&cidx);     /* should start at zero if started locally */
      assert(index==0);
    #endif
  } /* if */

  PUSHSTK_I(sc_intest);
  sc_intest=TRUE;
  endtok=0;
  if (parens!=TEST_PLAIN) {
    if (matchtoken('('))
      endtok=')';
    else if (parens==TEST_THEN)
      endtok=tTHEN;
    else if (parens==TEST_DO)
      endtok=tDO;
  } /* if */
  do {
    stgget(&index,&cidx);       /* mark position (of last expression) in
                                 * code generator */
    ident=expression(&constval,&tag,&sym,TRUE);
    tok=matchtoken(',');
    if (tok)
      markexpr(sEXPR,NULL,0);
  } while (tok); /* do */
  if (endtok!=0)
    needtoken(endtok);
  if (ident==iARRAY || ident==iREFARRAY) {
    char *ptr=(sym!=NULL) ? sym->name : "-unknown-";
    error(33,ptr);              /* array must be indexed */
  } /* if */
  if (ident==iCONSTEXPR) {      /* constant expression */
    int testtype=0;
    sc_intest=(short)POPSTK_I();/* restore stack */
    stgdel(index,cidx);
    if (constval) {             /* code always executed */
      error(206);               /* redundant test: always non-zero */
      testtype=tENDLESS;
    } else {
      error(205);               /* redundant code: never executed */
      if (!skip_const_jump)
        jumplabel(label);
      testtype=-1;
    } /* if */
    if (localstaging) {
      stgout(0);                /* write "jumplabel" code */
      stgset(FALSE);            /* stop staging */
    } /* if */
    return testtype;
  } /* if */
  if (tag!=0 && tag!=pc_addtag("bool"))
    if (check_userop(lneg,tag,0,1,NULL,&tag))
      invert= !invert;          /* user-defined ! operator inverted result */
  if (invert)
    jmp_ne0(label);             /* jump to label if true (different from 0) */
  else
    jmp_eq0(label);             /* jump to label if false (equal to 0) */
  markexpr(sEXPR,NULL,0);       /* end expression (give optimizer a chance) */
  sc_intest=(short)POPSTK_I();  /* double typecast to avoid warning with Microsoft C */
  if (localstaging) {
    stgout(0);                  /* output queue from the very beginning (see
                                 * assert() when localstaging is set to TRUE) */
    stgset(FALSE);              /* stop staging */
  } /* if */
  return 0;
}

static int doif(void)
{
  int flab1,flab2;
  int ifindent;
  int lastst_true;
  int ctest;
  int can_prune=(pc_optimize>sOPTIMIZE_NONE && sc_status==statWRITE &&
                 (curfunc==NULL || (curfunc->flags & flagHASGOTO)==0));

  void *own_cp;

  ifindent=stmtindent;          /* save the indent of the "if" instruction */
  flab1=getlabel();             /* get label number for false branch */
  ctest=test_ex(flab1,TEST_THEN,FALSE,can_prune);  /* get expression, branch to flab1 if false */
  if (can_prune && ctest==-1) {
    /* Constant FALSE condition: skip emitting the dead 'then' branch */
    cell saved_cidx=code_idx;
    cell saved_glb=glb_declared;
    opt_stats.cfold_hits++;
    own_cp=own_checkpoint();
    sc_status=statSKIP;
    statement(NULL,FALSE);
    sc_status=statWRITE;
    code_idx=saved_cidx;
    glb_declared=saved_glb;
    if (!matchtoken(tELSE)) {
      own_merge(own_cp);
    } else {
      void *own_cp_after_then;
      if (stmtindent<ifindent && sc_tabsize>0)
        error(217);
      own_merge(own_cp);
      own_cp_after_then=own_checkpoint();
      statement(NULL,FALSE);
      own_merge(own_cp_after_then);
    }
    return tIF;
  }
  if (can_prune && ctest==tENDLESS) {
    /* Constant TRUE condition: emit 'then' directly, skip emitting dead 'else' */
    opt_stats.cfold_hits++;
    own_cp=own_checkpoint();
    statement(NULL,FALSE);
    if (!matchtoken(tELSE)) {
      own_merge(own_cp);
    } else {
      cell saved_cidx=code_idx;
      cell saved_glb=glb_declared;
      void *own_cp_after_then;
      lastst_true=lastst;
      if (stmtindent<ifindent && sc_tabsize>0)
        error(217);
      own_merge(own_cp);
      own_cp_after_then=own_checkpoint();
      sc_status=statSKIP;
      statement(NULL,FALSE);
      sc_status=statWRITE;
      code_idx=saved_cidx;
      glb_declared=saved_glb;
      own_merge(own_cp_after_then);
      if (lastst==lastst_true)
        return lastst;
    }
    return tIF;
  }
  own_cp=own_checkpoint();
  statement(NULL,FALSE);        /* if true, do a statement */
  if (!matchtoken(tELSE)) {     /* if...else ? */
    own_merge(own_cp);
    setlabel(flab1);            /* no, simple if..., print false label */
  } else {
    void *own_cp_after_then;
    lastst_true=lastst;         /* save last statement of the "true" branch */
    /* to avoid the "dangling else" error, we want a warning if the "else"
     * has a lower indent than the matching "if" */
    if (stmtindent<ifindent && sc_tabsize>0)
      error(217);               /* loose indentation */
    flab2=getlabel();
    if ((lastst!=tRETURN) && (lastst!=tGOTO) && (lastst!=tBREAK) && (lastst!=tCONTINUE))
      jumplabel(flab2);         /* "true" branch jumps around "else" clause, unless the "true" branch statement already jumped */
    own_merge(own_cp);
    own_cp_after_then=own_checkpoint();
    setlabel(flab1);            /* print false label */
    statement(NULL,FALSE);      /* do "else" clause */
    own_merge(own_cp_after_then);
    setlabel(flab2);            /* print true label */
    /* if both the "true" branch and the "false" branch ended with the same
     * kind of statement, set the last statement id to that kind, rather than
     * to the generic tIF; this allows for better "unreachable code" checking
     */
    if (lastst==lastst_true)
      return lastst;
  } /* if */
  return tIF;
}

static int dowhile(void)
{
  int wq[wqSIZE];               /* allocate local queue */
  int save_endlessloop,retcode;

  save_endlessloop=endlessloop;
  addwhile(wq);                 /* add entry to queue for "break" */
  setlabel(wq[wqLOOP]);         /* loop label */
  /* The debugger uses the "break" opcode to be able to "break" out of
   * a loop. To make sure that each loop has a break opcode, even for the
   * tiniest loop, set it below the top of the loop
   */
  setline(TRUE);
  {
    int can_prune=(pc_optimize>sOPTIMIZE_NONE && sc_status==statWRITE &&
                   (curfunc==NULL || (curfunc->flags & flagHASGOTO)==0));
    int ctest=test_ex(wq[wqEXIT],TEST_DO,FALSE,can_prune);
    if (can_prune && ctest==-1) {
      cell saved_cidx=code_idx;
      cell saved_glb=glb_declared;
      void *own_cp=own_checkpoint();
      opt_stats.cfold_hits++;
      own_enter_loop();
      sc_status=statSKIP;
      statement(NULL,FALSE);
      sc_status=statWRITE;
      if (code_idx>saved_cidx)
        opt_stats.cfg_bytes_saved+=(unsigned long)(code_idx - saved_cidx);
      code_idx=saved_cidx;
      glb_declared=saved_glb;
      own_leave_loop(own_cp);
      endlessloop=0;
      setlabel(wq[wqEXIT]);
      delwhile();
      retcode=tWHILE;
      endlessloop=save_endlessloop;
      return retcode;
    }
    endlessloop=(ctest==tENDLESS);
  }
  {
    void *own_cp=own_checkpoint();
    own_enter_loop();
    sc_loop_depth++;
    statement(NULL,FALSE);        /* if so, do a statement */
    sc_loop_depth--;
    own_leave_loop(own_cp);
  }
  jumplabel(wq[wqLOOP]);        /* and loop to "while" start */
  setlabel(wq[wqEXIT]);         /* exit label */
  delwhile();                   /* delete queue entry */

  retcode=endlessloop ? tENDLESS : tWHILE;
  endlessloop=save_endlessloop;
  return retcode;
}

/*
 *  Note that "continue" will in this case not jump to the top of the loop, but
 *  to the end: just before the TRUE-or-FALSE testing code.
 */
static int dodo(void)
{
  int wq[wqSIZE],top;
  int save_endlessloop,retcode;

  save_endlessloop=endlessloop;
  addwhile(wq);           /* see "dowhile" for more info */
  top=getlabel();         /* make a label first */
  setlabel(top);          /* loop label */
  {
    void *own_cp=own_checkpoint();
    own_enter_loop();
    sc_loop_depth++;
    statement(NULL,FALSE);
    sc_loop_depth--;
    own_leave_loop(own_cp);
  }
  needtoken(tWHILE);
  setlabel(wq[wqLOOP]);   /* "continue" always jumps to WQLOOP. */
  setline(TRUE);
  endlessloop=test(wq[wqEXIT],TEST_OPT,FALSE);
  jumplabel(top);
  setlabel(wq[wqEXIT]);
  delwhile();
  needtoken(tTERM);

  retcode=endlessloop ? tENDLESS : tDO;
  endlessloop=save_endlessloop;
  return retcode;
}

static int dofor(void)
{
  int wq[wqSIZE],skiplab;
  cell save_decl;
  int save_nestlevel,save_endlessloop;
  int index,endtok;
  int *ptr;

  save_decl=declared;
  save_nestlevel=nestlevel;
  save_endlessloop=endlessloop;

  addwhile(wq);
  skiplab=getlabel();
  endtok= matchtoken('(') ? ')' : tDO;
  if (matchtoken(';')==0) {
    /* new variable declarations are allowed here */
    if (matchtoken(tNEW)) {
      /* The variable in expr1 of the for loop is at a
       * 'compound statement' level of it own.
       */
      nestlevel++;
      declloc(FALSE); /* declare local variable */
    } else {
      doexpr(TRUE,TRUE,TRUE,TRUE,NULL,NULL,FALSE);  /* expression 1 */
      needtoken(';');
    } /* if */
  } /* if */
  /* Adjust the "declared" field in the "while queue", in case that
   * local variables were declared in the first expression of the
   * "for" loop. These are deleted in separately, so a "break" or a "continue"
   * must ignore these fields.
   */
  ptr=readwhile();
  assert(ptr!=NULL);
  ptr[wqBRK]=(int)declared;
  ptr[wqCONT]=(int)declared;
  ptr[wqNEST]=nestlevel;
  jumplabel(skiplab);               /* skip expression 3 1st time */
  setlabel(wq[wqLOOP]);             /* "continue" goes to this label: expr3 */
  setline(TRUE);
  /* Expressions 2 and 3 are reversed in the generated code: expression 3
   * precedes expression 2. When parsing, the code is buffered and marks for
   * the start of each expression are insterted in the buffer.
   */
  assert(!staging);
  stgset(TRUE);                     /* start staging */
  assert(stgidx==0);
  index=stgidx;
  stgmark(sSTARTREORDER);
  stgmark((char)(sEXPRSTART+0));    /* mark start of 2nd expression in stage */
  setlabel(skiplab);                /* jump to this point after 1st expression */
  if (matchtoken(';')) {
    endlessloop=1;
  } else {
    endlessloop=test(wq[wqEXIT],TEST_PLAIN,FALSE);/* expression 2 (jump to wq[wqEXIT] if false) */
    needtoken(';');
  } /* if */
  stgmark((char)(sEXPRSTART+1));    /* mark start of 3th expression in stage */
  if (!matchtoken(endtok)) {
    doexpr(TRUE,TRUE,TRUE,TRUE,NULL,NULL,FALSE);    /* expression 3 */
    needtoken(endtok);
  } /* if */
  stgmark(sENDREORDER);             /* mark end of reversed evaluation */
  stgout(index);
  stgset(FALSE);                    /* stop staging */
  {
    void *own_cp=own_checkpoint();
    own_enter_loop();
    sc_loop_depth++;
    statement(NULL,FALSE);
    sc_loop_depth--;
    own_leave_loop(own_cp);
  }
  jumplabel(wq[wqLOOP]);
  setlabel(wq[wqEXIT]);
  delwhile();

  assert(nestlevel>=save_nestlevel);
  if (nestlevel>save_nestlevel) {
    /* Clean up the space and the symbol table for the local
     * variable in "expr1".
     */
    own_scope_cleanup(nestlevel);
    destructsymbols(&loctab,nestlevel);
    modstk((int)(declared-save_decl)*sizeof(cell));
    testsymbols(&loctab,nestlevel,FALSE,TRUE);  /* look for unused block locals */
    declared=save_decl;
    delete_symbols(&loctab,nestlevel,FALSE,TRUE);
    nestlevel=save_nestlevel;     /* reset 'compound statement' nesting level */
  } /* if */

  index=endlessloop ? tENDLESS : tFOR;
  endlessloop=save_endlessloop;
  return index;
}

/* The switch statement is incompatible with its C sibling:
 * 1. the cases are not drop through
 * 2. only one instruction may appear below each case, use a compound
 *    instruction to execute multiple instructions
 * 3. the "case" keyword accepts a comma separated list of values to
 *    match, it also accepts a range using the syntax "1 .. 4"
 *
 * SWITCH param
 *   PRI = expression result
 *   param = table offset (code segment)
 *
 */
typedef struct s_str_case {
  cell str_addr;
  int label;
  cell *cells;
  int len;
  struct s_str_case *next;
} str_case_t;

static void emit_sw_streq_func(void)
{
  int lbl_loop, lbl_not_eq, lbl_is_eq;

  if (sw_streq_label != 0)
    return;

  sw_streq_sym = fetchfunc("__sw$streq", 0);
  if (sw_streq_sym == NULL)
    return;
  sw_streq_label = getlabel();
  sw_streq_sym->addr = sw_streq_label;
  sw_streq_sym->usage |= uSTOCK | uDEFINE | uRETVALUE;

  lbl_loop = getlabel();
  lbl_not_eq = getlabel();
  lbl_is_eq = getlabel();

  deferred_capture_start();
  begcseg();
  setlabel(sw_streq_label);
  startfunc(sw_streq_sym->name, TRUE);

  setlabel(lbl_loop);
  stgwrite("\tlref.s.pri ");
  outval(3 * sizeof(cell), TRUE);
  code_idx += opcodes(1) + opargs(1);

  stgwrite("\tlref.s.alt ");
  outval(4 * sizeof(cell), TRUE);
  code_idx += opcodes(1) + opargs(1);

  ob_eq();
  jmp_eq0(lbl_not_eq);

  stgwrite("\tlref.s.pri ");
  outval(3 * sizeof(cell), TRUE);
  code_idx += opcodes(1) + opargs(1);
  jmp_eq0(lbl_is_eq);

  stgwrite("\tload.s.pri ");
  outval(3 * sizeof(cell), TRUE);
  code_idx += opcodes(1) + opargs(1);
  addconst(sizeof(cell));
  stgwrite("\tstor.s.pri ");
  outval(3 * sizeof(cell), TRUE);
  code_idx += opcodes(1) + opargs(1);

  stgwrite("\tload.s.pri ");
  outval(4 * sizeof(cell), TRUE);
  code_idx += opcodes(1) + opargs(1);
  addconst(sizeof(cell));
  stgwrite("\tstor.s.pri ");
  outval(4 * sizeof(cell), TRUE);
  code_idx += opcodes(1) + opargs(1);

  jumplabel(lbl_loop);

  setlabel(lbl_not_eq);
  ldconst(0, sPRI);
  ffret(TRUE);

  setlabel(lbl_is_eq);
  ldconst(1, sPRI);
  ffret(TRUE);

  endfunc();
  sw_streq_sym->codeaddr = code_idx;
  deferred_capture_end();
}

static void doswitch_string(void)
{
  int lbl_table, lbl_exit, lbl_case, lbl_default;
  int swdefault, casecount;
  int tok, endtok;
  cell val, sw_var_offset;
  char *str;
  str_case_t *cases_head = NULL, *cases_tail = NULL, *c, *next_c;

  pushreg(sPRI);
  declared += 1;
  sw_var_offset = -declared * (int)sizeof(cell);

  lbl_table = getlabel();
  lbl_case = 0;
  lbl_default = 0;
  jumplabel(lbl_table);

  if (matchtoken(tBEGIN)) {
    endtok = tEND;
  } else {
    endtok = '}';
    needtoken('{');
  }
  lbl_exit = getlabel();
  swdefault = FALSE;
  casecount = 0;

  do {
    tok = lex(&val, &str);
    switch (tok) {
    case tCASE:
      if (swdefault != FALSE)
        error(15); /* "default" case must be last in switch statement */
      lbl_case = getlabel();
      do {
        casecount++;
        tok = lex(&val, &str);
        if (tok != tSTRING) {
          error(1, "-string-", str);
          lexclr(FALSE);
          break;
        }
        {
          cell str_addr = (val + glb_declared) * (cell)sizeof(cell);
          int len = litidx - (int)val;
          int is_dup = FALSE;
          for (c = cases_head; c != NULL; c = c->next) {
            if (c->len == len && memcmp(c->cells, &litq[val], len * sizeof(cell)) == 0) {
              error(40, casecount); /* duplicate "case" label */
              is_dup = TRUE;
              break;
            }
          }
          if (!is_dup) {
            c = (str_case_t *)malloc(sizeof(str_case_t));
            if (c == NULL) {
              error(103);
              break;
            }
            c->str_addr = str_addr;
            c->label = lbl_case;
            c->len = len;
            c->cells = (cell *)malloc(len * sizeof(cell));
            if (c->cells != NULL)
              memcpy(c->cells, &litq[val], len * sizeof(cell));
            c->next = NULL;
            if (cases_head == NULL) {
              cases_head = cases_tail = c;
            } else {
              cases_tail->next = c;
              cases_tail = c;
            }
          }
        }
      } while (matchtoken(','));
      needtoken(':');
      setlabel(lbl_case);
      statement(NULL, FALSE);
      jumplabel(lbl_exit);
      break;
    case tDEFAULT:
      if (swdefault != FALSE)
        error(16); /* multiple defaults in switch */
      lbl_default = getlabel();
      setlabel(lbl_default);
      needtoken(':');
      swdefault = TRUE;
      statement(NULL, FALSE);
      jumplabel(lbl_exit);
      break;
    default:
      if (tok != endtok) {
        error(2);
        indent_nowarn = TRUE;
        tok = endtok;
      }
    }
  } while (tok != endtok);

  setlabel(lbl_table);
  if (sc_status == statWRITE) {
    emit_sw_streq_func();
    for (c = cases_head; c != NULL; c = c->next) {
      ldconst(c->str_addr, sPRI);
      pushreg(sPRI);
      stgwrite("\tpush.s ");
      outval(sw_var_offset, TRUE);
      code_idx += opcodes(1) + opargs(1);
      ldconst(2 * (cell)sizeof(cell), sPRI);
      pushreg(sPRI);
      ffcall(sw_streq_sym, itoh((ucell)sw_streq_label), 2);
      jmp_ne0(c->label);
    }
    if (swdefault != FALSE)
      jumplabel(lbl_default);
  }

  setlabel(lbl_exit);
  modstk((int)sizeof(cell));
  declared -= 1;

  for (c = cases_head; c != NULL; c = next_c) {
    next_c = c->next;
    free(c->cells);
    free(c);
  }
}

static void doswitch(void)
{
  int lbl_table,lbl_exit,lbl_case;
  int swdefault,casecount;
  int tok,endtok,ident;
  cell val;
  char *str;
  constvalue_root caselist = { NULL, NULL};   /* case list starts empty */
  constvalue *cse,*csp,*newval;
  char labelname[sNAMEMAX+1];

  endtok= matchtoken('(') ? ')' : tDO;
  ident=doexpr(TRUE,FALSE,TRUE,FALSE,NULL,NULL,TRUE);/* evaluate switch expression */
  needtoken(endtok);
  if (sc_last_expr_is_string) {
    symbol *rtsym=findglb("__str_cstr",sGLOBAL);
    pushreg(sPRI);
    pushval(sizeof(cell));
    if (rtsym!=NULL && rtsym->ident==iFUNCTN) {
      ffcall(rtsym,NULL,1);
      if (sc_status!=statSKIP)
        markusage(rtsym,uREAD);
    } /* if */
    doswitch_string();
    return;
  } /* if */
  if (ident==iARRAY || ident==iREFARRAY) {
    doswitch_string();
    return;
  } /* if */
  /* generate the code for the switch statement, the label is the address
   * of the case table (to be generated later).
   */
  lbl_table=getlabel();
  lbl_case=0;                   /* just to avoid a compiler warning */
  ffswitch(lbl_table);

  if (matchtoken(tBEGIN)) {
    endtok=tEND;
  } else {
    endtok='}';
    needtoken('{');
  } /* if */
  lbl_exit=getlabel();          /* get label number for jumping out of switch */
  swdefault=FALSE;
  casecount=0;
  do {
    tok=lex(&val,&str);         /* read in (new) token */
    switch (tok) {
    case tCASE:
      if (swdefault!=FALSE)
        error(15);        /* "default" case must be last in switch statement */
      lbl_case=getlabel();
      PUSHSTK_I(sc_allowtags);
      sc_allowtags=FALSE; /* do not allow tagnames here */
      do {
        casecount++;

        /* ??? enforce/document that, in a switch, a statement cannot start
         *     with a label. Then, you can search for:
         *     * the first semicolon (marks the end of a statement)
         *     * an opening brace (marks the start of a compound statement)
         *     and search for the right-most colon before that statement
         *     Now, by replacing the ':' by a special COLON token, you can
         *     parse all expressions until that special token.
         */

        constexpr(&val,NULL,NULL);
        /* Search the insertion point (the table is kept in sorted order, so
         * that advanced abstract machines can sift the case table with a
         * binary search). Check for duplicate case values at the same time.
         */
        for (csp=NULL, cse=caselist.first;
             cse!=NULL && cse->value<val;
             csp=cse, cse=cse->next)
          /* nothing */;
        if (cse!=NULL && cse->value==val)
          error(40,val);                /* duplicate "case" label */
        /* Since the label is stored as a string in the "constvalue", the
         * size of an identifier must be at least 8, as there are 8
         * hexadecimal digits in a 32-bit number.
         */
        #if sNAMEMAX < 8
          #error Length of identifier (sNAMEMAX) too small.
        #endif
        assert(csp==NULL || csp->next==cse);
        newval=insert_constval(csp,cse,itoh(lbl_case),val,0);
        if (csp==NULL)
          caselist.first=newval;
        if (matchtoken(tDBLDOT)) {
          cell end;
          constexpr(&end,NULL,NULL);
          if (end<=val)
            error(50);                  /* invalid range */
          while (++val<=end) {
            casecount++;
            /* find the new insertion point */
            for (csp=NULL, cse=caselist.first;
                 cse!=NULL && cse->value<val;
                 csp=cse, cse=cse->next)
              /* nothing */;
            if (cse!=NULL && cse->value==val)
              error(40,val);            /* duplicate "case" label */
            assert(csp==NULL || csp->next==cse);
            insert_constval(csp,cse,itoh(lbl_case),val,0);
          } /* if */
        } /* if */
      } while (matchtoken(','));
      needtoken(':');                   /* ':' ends the case */
      sc_allowtags=(short)POPSTK_I();   /* reset */
      setlabel(lbl_case);
      statement(NULL,FALSE);
      jumplabel(lbl_exit);
      break;
    case tDEFAULT:
      if (swdefault!=FALSE)
        error(16);         /* multiple defaults in switch */
      lbl_case=getlabel();
      setlabel(lbl_case);
      needtoken(':');
      swdefault=TRUE;
      statement(NULL,FALSE);
      /* Jump to lbl_exit, even thouh this is the last clause in the
       * switch, because the jump table is generated between the last
       * clause of the switch and the exit label.
       */
      jumplabel(lbl_exit);
      break;
    default:
      if (tok!=endtok) {
        error(2);
        indent_nowarn=TRUE; /* disable this check */
        tok=endtok;     /* break out of the loop after an error */
      } /* if */
    } /* switch */
  } while (tok!=endtok);

  #if !defined NDEBUG
    /* verify that the case table is sorted (unfortunatly, duplicates can
     * occur; there really shouldn't be duplicate cases, but the compiler
     * may not crash or drop into an assertion for a user error). */
    for (cse=caselist.first; cse!=NULL && cse->next!=NULL; cse=cse->next)
      assert(cse->value <= cse->next->value);
  #endif
  /* generate the table here, before lbl_exit (general jump target) */
  setlabel(lbl_table);
  assert(swdefault==FALSE || swdefault==TRUE);
  if (swdefault==FALSE) {
    /* store lbl_exit as the "none-matched" label in the switch table */
    strcpy(labelname,itoh(lbl_exit));
  } else {
    /* lbl_case holds the label of the "default" clause */
    strcpy(labelname,itoh(lbl_case));
  } /* if */
  ffcase(casecount,labelname,TRUE);
  /* generate the rest of the table */
  for (cse=caselist.first; cse!=NULL; cse=cse->next)
    ffcase(cse->value,cse->name,FALSE);

  setlabel(lbl_exit);
  delete_consttable(&caselist); /* clear list of case labels */
}

static void doassert(void)
{
  int flab1,index;
  cell cidx;

  if ((sc_debug & sCHKBOUNDS)!=0) {
    flab1=getlabel();           /* get label number for "OK" branch */
    test(flab1,TEST_PLAIN,TRUE);/* get expression and branch to flab1 if true */
    insert_dbgline(fline);      /* make sure we can find the correct line number */
    ffabort(xASSERTION);
    setlabel(flab1);
  } else {
    stgset(TRUE);               /* start staging */
    stgget(&index,&cidx);       /* mark position in code generator */
    do {
      expression(NULL,NULL,NULL,FALSE);
      stgdel(index,cidx);       /* just scrap the code */
    } while (matchtoken(','));
    stgset(FALSE);              /* stop staging */
  } /* if */
  needtoken(tTERM);
}

static void dogoto(void)
{
  char *st;
  cell val;
  symbol *sym;

  if (curfunc!=NULL)
    curfunc->flags |= flagHASGOTO;

  /* if we were inside an endless loop, assume that we jump out of it */
  endlessloop=0;

  if (lex(&val,&st)==tSYMBOL) {
    sym=fetchlab(st);
    if ((sym->usage & uDEFINE)!=0 && sym->compound < nestlevel)
      own_scope_cleanup_jump(sym->compound + 1, FALSE);
    jumplabel((int)sym->addr);
    sym->usage|=uREAD;  /* set "uREAD" bit */
    // ??? if the label is defined (check sym->usage & uDEFINE), check
    //     sym->compound (nesting level of the label) against nestlevel;
    //     if sym->compound < nestlevel, call the destructor operator
  } else {
    error_suggest(20,st,NULL,estSYMBOL,esfLABEL);   /* illegal symbol name */
  } /* if */
  needtoken(tTERM);
}

static void dolabel(void)
{
  char *st;
  cell val;
  symbol *sym;

  tokeninfo(&val,&st);  /* retrieve label name again */
  if (find_constval(&tagname_tab,st,0)!=NULL)
    error(221,st);      /* label name shadows tagname */
  sym=fetchlab(st);
  if ((sym->usage & uDEFINE)!=0)
    error(21,st);       /* symbol already defined */
  setlabel((int)sym->addr);
  /* since one can jump around variable declarations or out of compound
   * blocks, the stack must be manually adjusted
   */
  setstk(-declared*sizeof(cell));
  sym->usage|=uDEFINE;  /* label is now defined */
}

/*  fetchlab
 *
 *  Finds a label from the (local) symbol table or adds one to it.
 *  Labels are local in scope.
 *
 *  Note: The "_usage" bit is set to zero. The routines that call "fetchlab()"
 *        must set this bit accordingly.
 */
static symbol *fetchlab(char *name)
{
  symbol *sym;

  sym=findloc(name);            /* labels are local in scope */
  if (sym) {
    if (sym->ident!=iLABEL)
      error_suggest(19,sym->name,NULL,estSYMBOL,esfLABEL);  /* not a label: ... */
  } else {
    sym=addsym(name,getlabel(),iLABEL,sLOCAL,0,0);
    assert(sym!=NULL);          /* fatal error 103 must be given on error */
    sym->x.declared=(int)declared;
    sym->compound=nestlevel;
  } /* if */
  return sym;
}

static void SC_FASTCALL emit_invalid_token(int expected_token,int found_token)
{
  extern char *sc_tokens[];
  char s[2];

  assert(expected_token>=tFIRST);
  if (found_token<tFIRST) {
    sprintf(s,"%c",(char)found_token);
    error(1,sc_tokens[expected_token-tFIRST],s);
  } else {
    error(1,sc_tokens[expected_token-tFIRST],sc_tokens[found_token-tFIRST]);
  } /* if */
}

static regid SC_FASTCALL emit_findreg(char *opname)
{
  const char *regname=strrchr(opname,'.');
  assert(regname!=NULL);
  regname+=1;
  assert(strcmp(regname,"pri")==0 || strcmp(regname,"alt")==0);
  return (strcmp(regname,"pri")==0) ? sPRI : sALT;
}

/* emit_getlval
 *
 * Looks for an lvalue and generates code to get cell address in PRI
 * if the lvalue is an array element (iARRAYCELL or iARRAYCHAR).
 */
static int SC_FASTCALL emit_getlval(int *identptr,emit_outval *p,int *islocal,
                                    regid reg,int allow_char,int allow_const,
                                    int store_pri,int store_alt,int *ispushed)
{
  int tok,index,ident,close;
  cell cidx,val,length;
  char *str;
  symbol *sym;

  assert(identptr!=NULL);
  assert(p!=NULL);
  assert((!store_pri && !store_alt) || ((store_pri ^ store_alt) && (reg==sALT && ispushed!=NULL)));

  if (staging) {
    assert((emit_flags & efEXPR)!=0);
    stgget(&index,&cidx);
  } /* if */

  tok=lex(&val,&str);
  if (tok!=tSYMBOL) {
invalid_lvalue:
    error(22);          /* must be lvalue */
    return FALSE;
  } /* if */

  sym=findloc(str);
  if (sym==NULL)
    sym=findglb(str,sSTATEVAR);
  if (sym==NULL || (sym->ident!=iFUNCTN && sym->ident!=iREFFUNC && (sym->usage & uDEFINE)==0)) {
    error(17,str);      /* undefined symbol */
    return FALSE;
  } /* if */
  markusage(sym,uREAD | uWRITTEN);
  if (!allow_const && (sym->usage & uCONST)!=0)
    goto invalid_lvalue;

  p->type=eotNUMBER;
  switch (sym->ident)
  {
  case iVARIABLE:
  case iREFERENCE:
    *identptr=sym->ident;
    *islocal=((sym->vclass & sLOCAL)!=0);
    p->value.ucell=*(ucell *)&sym->addr;
    break;
  case iARRAY:
  case iREFARRAY:
    /* get the index */
    if (matchtoken('[')) {
      *identptr=iARRAYCELL;
      close=']';
    } else if (matchtoken('{')) {
      *identptr=iARRAYCHAR;
      close='}';
    } else {
      error(33,sym->name);      /* array must be indexed */
      return FALSE;
    } /* if */
    if (store_alt || store_pri) {
      pushreg(store_pri ? sPRI : sALT);
      *ispushed=TRUE;
    } /* if */
    errorset(sEXPRMARK,0);
    ident=expression(&val,NULL,NULL,TRUE);
    errorset(sEXPRRELEASE,0);
    needtoken(close);

    /* check if the index isn't out of bounds */
    length=sym->dim.array.length;
    if (close=='}')
      length *= (8*sizeof(cell))/sCHARBITS;
    if (ident==iCONSTEXPR) {    /* if the index is a constant value, check it at compile time */
      if (val<0 || (length!=0 && val>=length)) {
        error(32,sym->name);    /* array index out of bounds */
        return FALSE;
      } /* if */
    } else if (length!=0) {     /* otherwise generate code for a run-time boundary check */
      ffbounds(length-1);
    } /* if */

    /* calculate cell address */
    if (ident==iCONSTEXPR) {
      if (staging)
        stgdel(index,cidx);     /* erase generated code */
      if (store_alt || store_pri)
        *ispushed=FALSE;
      p->value.ucell= *(ucell *)&sym->addr;
      if (close==']')
        val *= (cell)sizeof(cell);
      else
        val *= (cell)(sCHARBITS/8);
      if (sym->ident==iARRAY) {
        p->value.ucell += (ucell)val;
        if (close==']') {
          /* If we are accessing an array cell and its address is known at
           * compile time, we can return it as 'iVARIABLE',
           * so the calling function could generate more optimal code.
           */
          *islocal=((sym->vclass & sLOCAL)!=0);
          *identptr=iVARIABLE;
          break;
        } /* if */
        if (reg==sPRI) {
          outinstr(((sym->vclass & sLOCAL)!=0) ? "addr.pri" : "const.pri",p,1);
        } else {
          if (store_alt)
            moveto1();
          outinstr(((sym->vclass & sLOCAL)!=0) ? "addr.alt" : "const.alt",p,1);
        } /* if */
      } else {  /* sym->ident==iREFARRAY */
        if (close==']' && val==0) {
          *identptr=iREFERENCE;
          break;
        } /* if */
        if (reg==sPRI) {
          outinstr("load.s.pri",p,1);
          if (val==1)
            outinstr("inc.pri",NULL,0);
          else
            addconst(val);
        } else {
          if (val==0 || val==1) {
            if (store_alt)
              outinstr("move.pri",NULL,0);
            outinstr("load.s.alt",p,1);
            if (val==1)
              outinstr("inc.alt",NULL,0);
          } else {
            if (store_pri)
              outinstr("move.alt",NULL,0);
            outinstr("load.s.pri",p,1);
            addconst(val);
            if (store_pri || store_alt)
              outinstr("xchg",NULL,0);
            else
              outinstr("move.alt",NULL,0);
          } /* if */
        } /* if */
      } /* if */
      if (close=='}') {
        p->value.ucell=(ucell)(sCHARBITS/8);
        outinstr((reg==sPRI) ? "align.pri" : "align.alt",p,1);
      } /* if */
    } else {    /* ident!=iCONSTEXPR */
      if (close=='}' && sym->ident==iARRAY && (sym->vclass & sLOCAL)==0) {
        char2addr();
        addconst(sym->addr);
        charalign();
        if (reg==sALT)
          outinstr("move.alt",NULL,0);
        break;
      } /* if */
      p->value.ucell= *(ucell *)&sym->addr;
      if (sym->ident==iARRAY)
        outinstr(((sym->vclass & sLOCAL)!=0) ? "addr.alt" : "const.alt",p,1);
      else      /* sym->ident==iREFARRAY */
        outinstr("load.s.alt",p,1);
      if (close==']') {
        outinstr("idxaddr",NULL,0);
      } else {
        char2addr();
        ob_add();
        charalign();
      } /* if */
      if (reg==sALT)
        outinstr("move.alt",NULL,0);
    } /* if */
    break;
  default:
    goto invalid_lvalue;
  } /* switch */

  if (!staging) {   /* issue an error if a pseudo-opcode is used outside of function body */
    error(10);      /* invalid function or declaration */
    return FALSE;
  } /* if */
  if ((sym->ident==iARRAY || sym->ident==iREFARRAY) && close=='}' && !allow_char) {
    /* issue an error if array character access isn't allowed
     * (currently it's only in 'push.u.adr')
     */
    error(35,1);    /* argument type mismatch (argument 1) */
    return FALSE;
  } /* if */
  return TRUE;
}

/* emit_getrval
 *
 * Looks for an rvalue and generates code to handle expressions.
 */
static int SC_FASTCALL emit_getrval(int *identptr,emit_outval *p,int *islocal)
{
  int index,result=TRUE;
  cell cidx;
  cell val;
  symbol *sym;

  assert(identptr!=NULL);
  assert(p!=NULL);
  assert(islocal!=NULL);

  if (staging) {
    assert((emit_flags & efEXPR)!=0);
    stgget(&index,&cidx);
  } else {
    error(10);          /* invalid function or declaration */
    result=FALSE;
  } /* if */

  errorset(sEXPRMARK,0);
  *identptr=expression(&val,NULL,&sym,TRUE);
  p->type=eotNUMBER;
  switch (*identptr) {
  case iVARIABLE:
  case iREFERENCE:
    *islocal=((sym->vclass & sLOCAL)!=0);
    /* fallthrough */
  case iCONSTEXPR:
    /* If the expression result is a constant value or a variable - erase the code
     * for this expression so the caller would be able to generate more optimal
     * code for it, without unnecessary register clobbering.
     */
    if (staging)
      stgdel(index,cidx);
    p->value.ucell=*(ucell *)((*identptr==iCONSTEXPR) ? &val : &sym->addr);
    break;
  case iARRAY:
  case iREFARRAY:
    error(33,(sym!=NULL) ? sym->name : "-unknown-");    /* array must be indexed */
    result=FALSE;
    break;
  } /* switch */
  errorset(sEXPRRELEASE,0);

  return result;
}

static int SC_FASTCALL emit_param_any_internal(emit_outval *p,int expected_tok,
                                               int allow_nonint,int allow_expr)
{
  char *str;
  cell val,cidx;
  symbol *sym;
  int tok,negate,ident,index;

  negate=FALSE;
  p->type=eotNUMBER;
fetchtok:
  tok=lex(&val,&str);
  switch (tok) {
  case tNUMBER:
    p->value.ucell=(ucell)(negate ? -val : val);
    break;
  case tRATIONAL:
    if (!allow_nonint)
      goto invalid_token;
    p->value.ucell=(negate ? ((ucell)val|((ucell)1 << (PAWN_CELL_SIZE-1))) : (ucell)val);
    break;
  case tSYMBOL:
    sym=findloc(str);
    if (sym==NULL)
      sym=findglb(str,sSTATEVAR);
    if (sym==NULL || (sym->ident!=iFUNCTN && sym->ident!=iREFFUNC && (sym->usage & uDEFINE)==0)) {
      error(17,str);    /* undefined symbol */
      return FALSE;
    } /* if */
    if (sym->ident==iLABEL) {
      sym->usage|=uREAD;
      if (negate) {
        tok=tLABEL;
        goto invalid_token_neg;
      } /* if */
      if (!allow_nonint) {
        tok=tLABEL;
        goto invalid_token;
      } /* if */
      p->type=eotLABEL;
      p->value.ucell=(ucell)sym->addr;
    } else if (sym->ident==iFUNCTN || sym->ident==iREFFUNC) {
      const int ntvref=sym->usage & uREAD;
      markusage(sym,uREAD);
      if (negate) {
        tok=teFUNCTN;
        goto invalid_token_neg;
      } /* if */
      if (!allow_nonint) {
        tok=(sym->usage & uNATIVE) ? teNATIVE : teFUNCTN;
        goto invalid_token;
      } /* if */
      if ((sym->usage & uNATIVE)!=0 && ntvref==0 && sym->addr>=0)
        sym->addr=ntv_funcid++;
      p->type=eotFUNCTION;
      p->value.string=str;
    } else {
      markusage(sym,uREAD | uWRITTEN);
      if (!allow_nonint && sym->ident!=iCONSTEXPR) {
        if (sym->vclass==sLOCAL)
          tok=(sym->ident==iREFERENCE || sym->ident==iREFARRAY) ? teREFERENCE : teLOCAL;
        else
          tok=teDATA;
        goto invalid_token;
      } /* if */
      p->value.ucell=(ucell)(negate ? -sym->addr : sym->addr);
    } /* if */
    break;
  case '(':
    if (!allow_expr)
      goto invalid_token;
    if ((emit_flags & efEXPR)==0)
      stgset(TRUE);
    stgget(&index,&cidx);
    errorset(sEXPRMARK,0);
    ident=expression(&val,NULL,NULL,FALSE);
    errorset(sEXPRRELEASE,0);
    stgdel(index,cidx);
    if ((emit_flags & efEXPR)==0)
      stgset(FALSE);
    needtoken(')');
    p->value.ucell=(ucell)(negate ? -val : val);
    if (ident!=iCONSTEXPR) {
      error(8);         /* must be constant expression */
      return FALSE;
    } /* if */
    break;
  case ':':
    if (negate)
      goto invalid_token_neg;
    tok=lex(&val,&str);
    if (tok!=tSYMBOL) {
      emit_invalid_token(tSYMBOL,tok);
      return FALSE;
    } /* if */
    sym=fetchlab(str);
    sym->usage|=uREAD;
    p->type=eotLABEL;
    p->value.ucell=(ucell)sym->addr;
    break;
  case '-':
    if (!negate) {
      negate=TRUE;
      goto fetchtok;
    } else {
      extern char *sc_tokens[];
      char ival[sNAMEMAX+2];
    invalid_token_neg:
      if (tok<tFIRST)
        sprintf(ival,"-%c",tok);
      else
        sprintf(ival,"-(%s)",sc_tokens[tok-tFIRST]);
      error(1,sc_tokens[expected_tok-tFIRST],ival);
      return FALSE;
    } /* if */
  default:
  invalid_token:
    emit_invalid_token(expected_tok,tok);
    return FALSE;
  } /* switch */
  return TRUE;
}

static void SC_FASTCALL emit_param_any(emit_outval *p)
{
  emit_param_any_internal(p,teANY,TRUE,TRUE);
}

static void SC_FASTCALL emit_param_integer(emit_outval *p)
{
  emit_param_any_internal(p,tNUMBER,FALSE,TRUE);
}

static void SC_FASTCALL emit_param_index(emit_outval *p,int isrange,
                                         const cell *valid_values,int numvalues)
{
  int i;
  cell val;

  assert(isrange ? (numvalues==2) : (numvalues>0));
  if (!emit_param_any_internal(p,tNUMBER,FALSE,FALSE))
    return;
  val=(cell)p->value.ucell;
  if (isrange) {
    if (valid_values[0]<=val && val<=valid_values[1])
      return;
  } else {
    for (i=0; i<numvalues; i++)
      if (val==valid_values[i])
        return;
  } /* if */
  error(50);    /* invalid range */
}

static void SC_FASTCALL emit_param_nonneg(emit_outval *p)
{
  if (!emit_param_any_internal(p,teNONNEG,FALSE,TRUE))
    return;
  if ((cell)p->value.ucell<(cell)0) {
    extern char *sc_tokens[];
#if PAWN_CELL_SIZE==16
    char ival[7];
#elif PAWN_CELL_SIZE==32
    char ival[12];
#elif PAWN_CELL_SIZE==64
    char ival[21];
#else
  #error Unsupported cell size
#endif
    sprintf(ival,"%"PRIdC,(cell)p->value.ucell);
    error(1,sc_tokens[teNONNEG-tFIRST],ival);
  } /* if */
}

static void SC_FASTCALL emit_param_shift(emit_outval *p)
{
  if (emit_param_any_internal(p,tNUMBER,FALSE,TRUE))
    if (p->value.ucell>=(sizeof(cell)*8))
      error(50);    /* invalid range */
}

static void SC_FASTCALL emit_param_data(emit_outval *p)
{
  cell val;
  char *str;
  symbol *sym;
  int tok;

  p->type=eotNUMBER;
  tok=lex(&val,&str);
  switch (tok) {
  case tSYMBOL:
    sym=findloc(str);
    if (sym!=NULL) {
      markusage(sym,uREAD | uWRITTEN);
      if (sym->ident==iLABEL) {
        tok=tLABEL;
        goto invalid_token;
      } /* if */
      if (sym->vclass!=sSTATIC) {
        if (sym->ident==iCONSTEXPR)
          tok=teNUMERIC;
        else
          tok=(sym->ident==iREFERENCE || sym->ident==iREFARRAY) ? teREFERENCE : teLOCAL;
        goto invalid_token;
      } /* if */
    } else {
      sym=findglb(str,sSTATIC);
      if (sym==NULL) {
        error(17,str);  /* undefined symbol */
        return;
      } /* if */
      markusage(sym,(sym->ident==iFUNCTN || sym->ident==iREFFUNC) ? uREAD : (uREAD | uWRITTEN));
      if (sym->ident==iFUNCTN || sym->ident==iREFFUNC) {
        tok=((sym->usage & uNATIVE)!=0) ? teNATIVE : teFUNCTN;
        goto invalid_token;
      } /* if */
      if (sym->ident==iCONSTEXPR) {
        tok=teNUMERIC;
        goto invalid_token;
      } /* if */
    } /* if */
    val=sym->addr;
    break;
  default:
  invalid_token:
    emit_invalid_token(teDATA,tok);
    return;
  } /* switch */
  if ((val % sizeof(cell))==0)
    p->value.ucell=(ucell)val;
  else
    error(11);  /* must be a multiple of cell size */
}

static void SC_FASTCALL emit_param_local(emit_outval *p,int allow_ref)
{
  cell val;
  char *str;
  symbol *sym;
  int tok,negate;

  negate=FALSE;
  p->type=eotNUMBER;
fetchtok:
  tok=lex(&val,&str);
  switch (tok) {
  case tNUMBER:
    break;
  case tSYMBOL:
    sym=findloc(str);
    if (sym!=NULL) {
      markusage(sym,uREAD | uWRITTEN);
      if (sym->ident==iLABEL) {
        tok=tLABEL;
        goto invalid_token;
      } /* if */
      if (sym->vclass==sSTATIC) {
        tok=teDATA;
        goto invalid_token;
      } /* if */
      if (allow_ref==FALSE && (sym->ident==iREFERENCE || sym->ident==iREFARRAY)) {
        tok=teREFERENCE;
        goto invalid_token;
      } /* if */
      if (negate && sym->ident!=iCONSTEXPR) {
        tok=(sym->ident==iREFERENCE || sym->ident==iREFARRAY) ? teREFERENCE : teLOCAL;
        goto invalid_token_neg;
      } /* if */
    } else {
      sym=findglb(str,sSTATEVAR);
      if (sym==NULL) {
        error(17,str);  /* undefined symbol */
        return;
      } /* if */
      markusage(sym,(sym->ident==iFUNCTN || sym->ident==iREFFUNC) ? uREAD : (uREAD | uWRITTEN));
      if (sym->ident!=iCONSTEXPR) {
        if (sym->ident==iFUNCTN || sym->ident==iREFFUNC)
          tok=((sym->usage & uNATIVE)!=0) ? teNATIVE : teFUNCTN;
        else
          tok=teDATA;
        goto invalid_token;
      } /* if */
    } /* if */
    val=sym->addr;
    break;
  case '-':
    if (!negate) {
      negate=TRUE;
      goto fetchtok;
    } else {
      extern char *sc_tokens[];
      char ival[sNAMEMAX+2];
    invalid_token_neg:
      if (tok<tFIRST)
        sprintf(ival,"-%c",tok);
      else
        sprintf(ival,"-(%s)",sc_tokens[tok-tFIRST]);
      error(1,sc_tokens[teLOCAL-tFIRST],ival);
      return;
    }
  default:
  invalid_token:
    if (negate)
      goto invalid_token_neg;
    emit_invalid_token(teLOCAL,tok);
    return;
  } /* switch */
  if ((val % sizeof(cell))!=0) {
    error(11);  /* must be a multiple of cell size */
    return;
  }
  p->value.ucell=(ucell)(negate ? -val : val);
}

static void SC_FASTCALL emit_param_label(emit_outval *p)
{
  cell val;
  char *str;
  symbol *sym;
  int tok;

  p->type=eotNUMBER;
  tok=lex(&val,&str);
  switch (tok)
  {
  case ':':
    tok=lex(&val,&str);
    if (tok!=tSYMBOL)
      goto invalid_token;
    /* fallthrough */
  case tSYMBOL:
    sym=findloc(str);
    if (sym==NULL)
      sym=findglb(str,sSTATEVAR);
    if (sym!=NULL) {
      markusage(sym,(sym->ident==iFUNCTN || sym->ident==iREFFUNC) ? uREAD : (uREAD | uWRITTEN));
      if (sym->ident!=iLABEL) {
        if (sym->ident==iFUNCTN || sym->ident==iREFFUNC) {
          tok=((sym->usage & uNATIVE)!=0) ? teNATIVE : teFUNCTN;
        } else if (sym->ident==iCONSTEXPR) {
          tok=teNUMERIC;
        } else {
          if (sym->vclass==sLOCAL)
            tok=(sym->ident==iREFERENCE || sym->ident==iREFARRAY) ? teREFERENCE : teLOCAL;
          else
            tok=teDATA;
        } /* if */
        goto invalid_token;
      } /* if */
    } else {
      sym=fetchlab(str);
    } /* if */
    sym->usage|=uREAD;
    p->value.ucell=(ucell)sym->addr;
    break;
  default:
  invalid_token:
    emit_invalid_token(tLABEL,tok);
  }
}

static void SC_FASTCALL emit_param_function(emit_outval *p,int isnative)
{
  cell val;
  char *str;
  symbol *sym;
  int tok,ntvref;

  p->type=eotNUMBER;
  tok=lex(&val,&str);
  switch (tok)
  {
  case tSYMBOL:
    sym=findloc(str);
    if (sym==NULL)
      sym=findglb(str,sSTATEVAR);
    if (sym==NULL) {
      error(17,str);    /* undefined symbol */
      return;
    } /* if */
    if (sym->ident==iFUNCTN || sym->ident==iREFFUNC) {
      ntvref=sym->usage & uREAD;
      markusage(sym,uREAD);
      if (!!(sym->usage & uNATIVE)==isnative)
        break;
      tok=(isnative!=FALSE) ? teFUNCTN : teNATIVE;
    } else {
      markusage(sym,uREAD | uWRITTEN);
      if (sym->ident==iLABEL) {
        tok=tLABEL;
      } else if (sym->ident==iCONSTEXPR) {
        tok=teNUMERIC;
      } else {
        if (sym->vclass==sLOCAL)
          tok=(sym->ident==iREFERENCE || sym->ident==iREFARRAY) ? teREFERENCE : teLOCAL;
        else
          tok=teDATA;
      } /* if */
    } /* if */
    /* fallthrough */
  default:
    emit_invalid_token((isnative!=FALSE) ? teNATIVE : teFUNCTN,tok);
    return;
  } /* switch */

  if (isnative!=FALSE) {
    if (ntvref==0 && sym->addr>=0)
      sym->addr=ntv_funcid++;
    p->value.ucell=(ucell)sym->addr;
  } else {
    p->type=eotFUNCTION;
    p->value.string=str;
  } /* if */
}

static void SC_FASTCALL emit_noop(char *name)
{
  (void)name;
}

static void SC_FASTCALL emit_parm0(char *name)
{
  outinstr(name,NULL,0);
}

static void SC_FASTCALL emit_parm1_any(char *name)
{
  emit_outval p[1];

  emit_param_any(&p[0]);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_parm1_integer(char *name)
{
  emit_outval p[1];

  emit_param_integer(&p[0]);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_parm1_nonneg(char *name)
{
  emit_outval p[1];

  emit_param_nonneg(&p[0]);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_parm1_shift(char *name)
{
  emit_outval p[1];

  emit_param_shift(&p[0]);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_parm1_data(char *name)
{
  emit_outval p[1];

  emit_param_data(&p[0]);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_parm1_local(char *name)
{
  emit_outval p[1];

  emit_param_local(&p[0],TRUE);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_parm1_local_noref(char *name)
{
  emit_outval p[1];

  emit_param_local(&p[0],FALSE);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_parm1_label(char *name)
{
  emit_outval p[1];

  emit_param_label(&p[0]);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_do_casetbl(char *name)
{
  emit_outval p[2];

  (void)name;
  emit_param_nonneg(&p[0]);
  emit_param_label(&p[1]);
  stgwrite("\tcasetbl\n");
  outinstr("case",p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_do_case(char *name)
{
  emit_outval p[2];

  emit_param_any(&p[0]);
  emit_param_label(&p[1]);
  outinstr("case",p,(sizeof p / sizeof p[0]));
  code_idx-=opcodes(1);
}

static void SC_FASTCALL emit_do_lodb_strb(char *name)
{
  static const cell valid_values[] = { 1,2,4 };
  emit_outval p[1];

  emit_param_index(&p[0],FALSE,valid_values,(sizeof valid_values / sizeof valid_values[0]));
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_do_align(char *name)
{
  static const cell valid_values[] = { 0,sizeof(cell)-1 };
  emit_outval p[1];

  emit_param_index(&p[0],TRUE,valid_values,(sizeof valid_values / sizeof valid_values[0]));
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_do_call(char *name)
{
  emit_outval p[1];

  emit_param_function(&p[0],FALSE);
  outinstr(name,p,(sizeof p / sizeof p[0]));
}

static void SC_FASTCALL emit_do_sysreq_c(char *name)
{
  emit_outval p[1];

  emit_param_function(&p[0],TRUE);

  /* if macro optimisations aren't enabled, output a 'sysreq.c' instruction,
   * otherwise generate the following sequence:
   *   const.pri <funcid>
   *   sysreq.pri
   */
  if (pc_optimize<=sOPTIMIZE_NOMACRO) {
    outinstr(name,p,1);
  } else {
    outinstr("const.pri",&p[0],1);
    outinstr("sysreq.pri",NULL,0);
  } /* if */
}

static void SC_FASTCALL emit_do_sysreq_n(char *name)
{
  emit_outval p[2];

  emit_param_function(&p[0],TRUE);
  emit_param_any(&p[1]);

  /* if macro optimisations are enabled, output a 'sysreq.n' instruction,
   * otherwise generate the following sequence:
   *   push <argsize>
   *   sysreq.c <funcid>
   *   stack <argsize> + <cellsize>
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,2);
  } else {
    outinstr("push.c",&p[1],1);
    outinstr("sysreq.c",&p[0],1);
    p[1].value.ucell+=sizeof(cell);
    outinstr("stack",&p[1],1);
  } /* if */
}

static void SC_FASTCALL emit_do_const(char *name)
{
  emit_outval p[2];

  emit_param_data(&p[0]);
  emit_param_any(&p[1]);

  /* if macro optimisations are enabled, output a 'const' instruction,
   * otherwise generate the following sequence:
   *   push.pri
   *   const.pri <val>
   *   stor.pri <addr>
   *   pop.pri
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,2);
  } else {
    outinstr("push.pri",NULL,0);
    outinstr("const.pri",&p[1],1);
    outinstr("stor.pri",&p[0],1);
    outinstr("pop.pri",NULL,0);
  } /* if */
}

static void SC_FASTCALL emit_do_const_s(char *name)
{
  emit_outval p[2];

  emit_param_local(&p[0],FALSE);
  emit_param_any(&p[1]);

  /* if macro optimisations are enabled, output a 'const.s' instruction,
   * otherwise generate the following sequence:
   *   push.pri
   *   const.pri <val>
   *   stor.s.pri <addr>
   *   pop.pri
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,2);
  } else {
    outinstr("push.pri",NULL,0);
    outinstr("const.pri",&p[1],1);
    outinstr("stor.s.pri",&p[0],1);
    outinstr("pop.pri",NULL,0);
  } /* if */
}

static void SC_FASTCALL emit_do_load_both(char *name)
{
  emit_outval p[2];

  emit_param_data(&p[0]);
  emit_param_data(&p[1]);

  /* if macro optimisations are enabled, output a 'load.both' instruction,
   * otherwise generate the following sequence:
   *   load.pri <val1>
   *   load.alt <val2>
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,2);
  } else {
    outinstr("load.pri",&p[0],1);
    outinstr("load.alt",&p[1],1);
  } /* if */
}

static void SC_FASTCALL emit_do_load_s_both(char *name)
{
  emit_outval p[2];

  emit_param_local(&p[0],TRUE);
  emit_param_local(&p[1],TRUE);

  /* if macro optimisations are enabled, output a 'load.s.both' instruction,
   * otherwise generate the following sequence:
   *   load.s.pri <val1>
   *   load.s.alt <val2>
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,2);
  } else {
    outinstr("load.s.pri",&p[0],1);
    outinstr("load.s.alt",&p[1],1);
  } /* if */
}

static void SC_FASTCALL emit_do_pushn_c(char *name)
{
  emit_outval p[5];
  int i,numargs;

  assert(name[0]=='p' && name[1]=='u' && name[2]=='s'
         && name[3]=='h' && '2'<=name[4] && name[4]<='5');
  numargs=name[4]-'0';
  for (i=0; i<numargs; i++)
    emit_param_any(&p[i]);

  /* if macro optimisations are enabled, output a 'push<N>.c' instruction,
   * otherwise generate a sequence of <N> 'push.c' instructions
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,numargs);
  } else {
    for (i=0; i<numargs; i++)
      outinstr("push.c",&p[i],1);
  } /* if */
}

static void SC_FASTCALL emit_do_pushn(char *name)
{
  emit_outval p[5];
  int i,numargs;

  assert(name[0]=='p' && name[1]=='u' && name[2]=='s'
         && name[3]=='h' && '2'<=name[4] && name[4]<='5');
  numargs=name[4]-'0';
  for (i=0; i<numargs; i++)
    emit_param_data(&p[i]);

  /* if macro optimisations are enabled, output a 'push<N>' instruction,
   * otherwise generate a sequence of <N> 'push' instructions
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,numargs);
  } else {
    for (i=0; i<numargs; i++)
      outinstr("push",&p[i],1);
  } /* if */
}

static void SC_FASTCALL emit_do_pushn_s_adr(char *name)
{
  emit_outval p[5];
  int i,numargs;

  assert(name[0]=='p' && name[1]=='u' && name[2]=='s'
         && name[3]=='h' && '2'<=name[4] && name[4]<='5' && name[5]=='.');
  numargs=name[4]-'0';
  for (i=0; i<numargs; i++)
    emit_param_local(&p[i],TRUE);

  /* if macro optimisations are enabled, output a 'push<N>.s/.adr' instruction,
   * otherwise generate a sequence of <N> 'push.s/.adr' instructions
   */
  if (pc_optimize>sOPTIMIZE_NOMACRO) {
    outinstr(name,p,numargs);
  } else {
    name=(name[6]=='s') ? "push.s" : "push.adr";
    for (i=0; i<numargs; i++)
      outinstr(name,&p[i],1);
  } /* if */
}

static void SC_FASTCALL emit_do_load_u_pri_alt(char *name)
{
  emit_outval p[1];
  regid reg;
  int ident,islocal;

  if (!emit_getrval(&ident,&p[0],&islocal))
    return;
  reg=emit_findreg(name);
  switch (ident) {
  case iCONSTEXPR:
    if (p[0].value.ucell==(ucell)0)
      outinstr((reg==sPRI) ? "zero.pri" : "zero.alt",NULL,0);
    else
      outinstr((reg==sPRI) ? "const.pri" : "const.alt",p,1);
    break;
  case iVARIABLE:
    if (islocal)
      outinstr((reg==sPRI) ? "load.s.pri" : "load.s.alt",p,1);
    else
      outinstr((reg==sPRI) ? "load.pri" : "load.alt",p,1);
    break;
  case iREFERENCE:
    outinstr((reg==sPRI) ? "lref.s.pri" : "lref.s.alt",p,1);
    break;
  default:
    if (reg==sALT)
      outinstr("move.alt",NULL,0);
    break;
  } /* switch */
}

static void SC_FASTCALL emit_do_stor_u_pri_alt(char *name)
{
  emit_outval p[1];
  regid reg;
  int ident,islocal,ispushed;

  reg=emit_findreg(name);
  if (!emit_getlval(&ident,&p[0],&islocal,sALT,TRUE,FALSE,(reg==sPRI),(reg==sALT),&ispushed))
    return;
  switch (ident) {
  case iVARIABLE:
    if (islocal)
      outinstr((reg==sPRI) ? "stor.s.pri" : "stor.s.alt",p,1);
    else
      outinstr((reg==sPRI) ? "stor.pri" : "stor.alt",p,1);
    break;
  case iREFERENCE:
    outinstr((reg==sPRI) ? "sref.s.pri" : "sref.s.alt",p,1);
    break;
  case iARRAYCELL:
  case iARRAYCHAR:
    if (ispushed)
      popreg(sPRI);
    if (ident==iARRAYCELL) {
      outinstr("stor.i",NULL,0);
    } else {
      p->value.ucell=sCHARBITS/8;
      outinstr("strb.i",p,1);
    } /* if */
    break;
  default:
    assert(0);
    break;
  } /* switch */
}

static void SC_FASTCALL emit_do_addr_u_pri_alt(char *name)
{
  emit_outval p[1];
  regid reg;
  int ident,islocal;

  reg=emit_findreg(name);
  if (!emit_getlval(&ident,&p[0],&islocal,reg,TRUE,TRUE,FALSE,FALSE,NULL))
    return;
  switch (ident) {
  case iVARIABLE:
    if (islocal)
      outinstr((reg==sPRI) ? "addr.pri" : "addr.alt",p,1);
    else if (p[0].value.ucell==(ucell)0)
      outinstr((reg==sPRI) ? "zero.pri" : "zero.alt",NULL,0);
    else
      outinstr((reg==sPRI) ? "const.pri" : "const.alt",p,1);
    break;
  case iREFERENCE:
    outinstr((reg==sPRI) ? "load.s.pri" : "load.s.alt",p,1);
    break;
  case iARRAYCELL:
  case iARRAYCHAR:
    break;
  default:
    assert(0);
    break;
  } /* switch */
}

static void SC_FASTCALL emit_do_push_u(char *name)
{
  emit_outval p[1];
  int ident,islocal;

  if (!emit_getrval(&ident,&p[0],&islocal))
    return;
  switch (ident) {
  case iCONSTEXPR:
    outinstr("push.c",&p[0],1);
    break;
  case iVARIABLE:
    outinstr(islocal ? "push.s" : "push",p,1);
    break;
  case iREFERENCE:
    outinstr("lref.s.pri",&p[0],1);
    /* fallthrough */
  default:
    outinstr("push.pri",NULL,0);
    break;
  } /* switch */
}

static void SC_FASTCALL emit_do_push_u_adr(char *name)
{
  emit_outval p[1];
  int ident,islocal;

  if (!emit_getlval(&ident,&p[0],&islocal,sPRI,FALSE,TRUE,FALSE,FALSE,NULL))
    return;
  switch (ident) {
  case iVARIABLE:
    outinstr(islocal ? "push.adr" : "push.c",p,1);
    break;
  case iREFERENCE:
    outinstr("push.s",p,1);
    break;
  case iARRAYCELL:
  case iARRAYCHAR:
    pushreg(sPRI);
    break;
  default:
    assert(0);
    break;
  } /* switch */
}

static void SC_FASTCALL emit_do_zero_u(char *name)
{
  emit_outval p[1];
  int ident,islocal;

  if (!emit_getlval(&ident,&p[0],&islocal,sALT,TRUE,FALSE,FALSE,FALSE,NULL))
    return;
  switch (ident) {
  case iVARIABLE:
    outinstr(islocal ? "zero.s" : "zero",p,1);
    break;
  case iREFERENCE:
    outinstr("zero.pri",NULL,0);
    outinstr("sref.s.pri",&p[0],1);
    break;
  case iARRAYCELL:
    outinstr("zero.pri",NULL,0);
    outinstr("stor.i",NULL,0);
    break;
  case iARRAYCHAR:
    outinstr("zero.pri",NULL,0);
    p[0].value.ucell=(ucell)(sCHARBITS/8);
    outinstr("strb.i",p,1);
    break;
  default:
    assert(0);
    break;
  } /* switch */
}

static void SC_FASTCALL emit_do_inc_dec_u(char *name)
{
  emit_outval p[1];
  int ident,islocal;

  assert(strcmp(name,"inc.u")==0 || strcmp(name,"dec.u")==0);

  if (!emit_getlval(&ident,&p[0],&islocal,sPRI,TRUE,FALSE,FALSE,FALSE,NULL))
    return;
  switch (ident) {
  case iVARIABLE:
    if (islocal)
      outinstr((name[0]=='i') ? "inc.s" : "dec.s",p,1);
    else
      outinstr((name[0]=='i') ? "inc" : "dec",p,1);
    break;
  case iREFERENCE:
    outinstr("load.s.pri",&p[0],1);
    /* fallthrough */
  case iARRAYCELL:
    outinstr((name[0]=='i') ? "inc.i" : "dec.i",NULL,0);
    break;
  case iARRAYCHAR:
    p[0].value.ucell=(ucell)(sCHARBITS/8);
    outinstr("move.alt",NULL,0);
    outinstr("lodb.i",p,1);
    outinstr((name[0]=='i') ? "inc.pri" : "dec.pri",NULL,0);
    outinstr("strb.i",p,1);
    break;
  default:
    assert(0);
    break;
  } /* switch */
}

static EMIT_OPCODE emit_opcodelist[] = {
  { NULL,         emit_noop },
  { "add",        emit_parm0 },
  { "add.c",      emit_parm1_any },
  { "addr.alt",   emit_parm1_local },
  { "addr.pri",   emit_parm1_local },
  { "addr.u.alt", emit_do_addr_u_pri_alt },
  { "addr.u.pri", emit_do_addr_u_pri_alt },
  { "align.alt",  emit_do_align },
  { "align.pri",  emit_do_align },
  { "and",        emit_parm0 },
  { "bounds",     emit_parm1_integer },
  { "break",      emit_parm0 },
  { "call",       emit_do_call },
  { "call.pri",   emit_parm0 },
  { "case",       emit_do_case },
  { "casetbl",    emit_do_casetbl },
  { "cmps",       emit_parm1_nonneg },
  { "const",      emit_do_const },
  { "const.alt",  emit_parm1_any },
  { "const.pri",  emit_parm1_any },
  { "const.s",    emit_do_const_s },
  { "dec",        emit_parm1_data },
  { "dec.alt",    emit_parm0 },
  { "dec.i",      emit_parm0 },
  { "dec.pri",    emit_parm0 },
  { "dec.s",      emit_parm1_local_noref },
  { "dec.u",      emit_do_inc_dec_u },
  { "eq",         emit_parm0 },
  { "eq.c.alt",   emit_parm1_any },
  { "eq.c.pri",   emit_parm1_any },
  { "fill",       emit_parm1_nonneg },
  { "geq",        emit_parm0 },
  { "grtr",       emit_parm0 },
  { "halt",       emit_parm1_nonneg },
  { "heap",       emit_parm1_integer },
  { "idxaddr",    emit_parm0 },
  { "idxaddr.b",  emit_parm1_shift },
  { "inc",        emit_parm1_data },
  { "inc.alt",    emit_parm0 },
  { "inc.i",      emit_parm0 },
  { "inc.pri",    emit_parm0 },
  { "inc.s",      emit_parm1_local_noref },
  { "inc.u",      emit_do_inc_dec_u },
  { "invert",     emit_parm0 },
  { "jeq",        emit_parm1_label },
  { "jgeq",       emit_parm1_label },
  { "jgrtr",      emit_parm1_label },
  { "jleq",       emit_parm1_label },
  { "jless",      emit_parm1_label },
  { "jneq",       emit_parm1_label },
  { "jnz",        emit_parm1_label },
  { "jrel",       emit_parm1_integer },
  { "jsgeq",      emit_parm1_label },
  { "jsgrtr",     emit_parm1_label },
  { "jsleq",      emit_parm1_label },
  { "jsless",     emit_parm1_label },
  { "jump",       emit_parm1_label },
  { "jump.pri",   emit_parm0 },
  { "jzer",       emit_parm1_label },
  { "lctrl",      emit_parm1_integer },
  { "leq",        emit_parm0 },
  { "less",       emit_parm0 },
  { "lidx",       emit_parm0 },
  { "lidx.b",     emit_parm1_shift },
  { "load.alt",   emit_parm1_data },
  { "load.both",  emit_do_load_both },
  { "load.i",     emit_parm0 },
  { "load.pri",   emit_parm1_data },
  { "load.s.alt", emit_parm1_local },
  { "load.s.both",emit_do_load_s_both },
  { "load.s.pri", emit_parm1_local },
  { "load.u.alt", emit_do_load_u_pri_alt },
  { "load.u.pri", emit_do_load_u_pri_alt },
  { "lodb.i",     emit_do_lodb_strb },
  { "lref.alt",   emit_parm1_data },
  { "lref.pri",   emit_parm1_data },
  { "lref.s.alt", emit_parm1_local },
  { "lref.s.pri", emit_parm1_local },
  { "move.alt",   emit_parm0 },
  { "move.pri",   emit_parm0 },
  { "movs",       emit_parm1_nonneg },
  { "neg",        emit_parm0 },
  { "neq",        emit_parm0 },
  { "nop",        emit_parm0 },
  { "not",        emit_parm0 },
  { "or",         emit_parm0 },
  { "pop.alt",    emit_parm0 },
  { "pop.pri",    emit_parm0 },
  { "proc",       emit_parm0 },
  { "push",       emit_parm1_data },
  { "push.adr",   emit_parm1_local },
  { "push.alt",   emit_parm0 },
  { "push.c",     emit_parm1_any },
  { "push.pri",   emit_parm0 },
  { "push.r",     emit_parm1_integer },
  { "push.s",     emit_parm1_local },
  { "push.u",     emit_do_push_u },
  { "push.u.adr", emit_do_push_u_adr },
  { "push2",      emit_do_pushn },
  { "push2.adr",  emit_do_pushn_s_adr },
  { "push2.c",    emit_do_pushn_c },
  { "push2.s",    emit_do_pushn_s_adr },
  { "push3",      emit_do_pushn },
  { "push3.adr",  emit_do_pushn_s_adr },
  { "push3.c",    emit_do_pushn_c },
  { "push3.s",    emit_do_pushn_s_adr },
  { "push4",      emit_do_pushn },
  { "push4.adr",  emit_do_pushn_s_adr },
  { "push4.c",    emit_do_pushn_c },
  { "push4.s",    emit_do_pushn_s_adr },
  { "push5",      emit_do_pushn },
  { "push5.adr",  emit_do_pushn_s_adr },
  { "push5.c",    emit_do_pushn_c },
  { "push5.s",    emit_do_pushn_s_adr },
  { "ret",        emit_parm0 },
  { "retn",       emit_parm0 },
  { "sctrl",      emit_parm1_integer },
  { "sdiv",       emit_parm0 },
  { "sdiv.alt",   emit_parm0 },
  { "sgeq",       emit_parm0 },
  { "sgrtr",      emit_parm0 },
  { "shl",        emit_parm0 },
  { "shl.c.alt",  emit_parm1_shift },
  { "shl.c.pri",  emit_parm1_shift },
  { "shr",        emit_parm0 },
  { "shr.c.alt",  emit_parm1_shift },
  { "shr.c.pri",  emit_parm1_shift },
  { "sign.alt",   emit_parm0 },
  { "sign.pri",   emit_parm0 },
  { "sleq",       emit_parm0 },
  { "sless",      emit_parm0 },
  { "smul",       emit_parm0 },
  { "smul.c",     emit_parm1_integer },
  { "sref.alt",   emit_parm1_data },
  { "sref.pri",   emit_parm1_data },
  { "sref.s.alt", emit_parm1_local },
  { "sref.s.pri", emit_parm1_local },
  { "sshr",       emit_parm0 },
  { "stack",      emit_parm1_integer },
  { "stor.alt",   emit_parm1_data },
  { "stor.i",     emit_parm0 },
  { "stor.pri",   emit_parm1_data },
  { "stor.s.alt", emit_parm1_local_noref },
  { "stor.s.pri", emit_parm1_local_noref },
  { "stor.u.alt", emit_do_stor_u_pri_alt },
  { "stor.u.pri", emit_do_stor_u_pri_alt },
  { "strb.i",     emit_do_lodb_strb },
  { "sub",        emit_parm0 },
  { "sub.alt",    emit_parm0 },
  { "swap.alt",   emit_parm0 },
  { "swap.pri",   emit_parm0 },
  { "switch",     emit_parm1_label },
  { "sysreq.c",   emit_do_sysreq_c },
  { "sysreq.n",   emit_do_sysreq_n },
  { "sysreq.pri", emit_parm0 },
  { "udiv",       emit_parm0 },
  { "udiv.alt",   emit_parm0 },
  { "umul",       emit_parm0 },
  { "xchg",       emit_parm0 },
  { "xor",        emit_parm0 },
  { "zero",       emit_parm1_data },
  { "zero.alt",   emit_parm0 },
  { "zero.pri",   emit_parm0 },
  { "zero.s",     emit_parm1_local_noref },
  { "zero.u",     emit_do_zero_u },
};

static int emit_findopcode(const char *instr)
{
  int low,high,mid,cmp;

  /* look up the instruction with a binary search */
  low=1;                /* entry 0 is reserved (for "not found") */
  high=(sizeof emit_opcodelist / sizeof emit_opcodelist[0])-1;
  while (low<high) {
    mid=(low+high)/2;
    cmp=strcmp(instr,emit_opcodelist[mid].name);
    if (cmp>0)
      low=mid+1;
    else
      high=mid;
  } /* while */

  assert(low==high);
  if (strcmp(instr,emit_opcodelist[low].name)==0)
    return low;         /* found */
  return 0;             /* not found, return special index */
}

SC_FUNC void emit_parse_line(void)
{
  extern char *sc_tokens[];
  cell val;
  char* st;
  int tok,len,i;
  symbol *sym;
  char name[MAX_INSTR_LEN];

  #if !defined NDEBUG
    /* verify that the opcode list is sorted (skip entry 1; it is reserved
     * for a non-existant opcode)
     */
    { /* local */
      static int sorted=FALSE;
      if (!sorted) {
        assert(emit_opcodelist[1].name!=NULL);
        for (i=2; i<(sizeof emit_opcodelist / sizeof emit_opcodelist[0]); i++) {
          assert(emit_opcodelist[i].name!=NULL);
          assert(stricmp(emit_opcodelist[i].name,emit_opcodelist[i-1].name)>0);
        } /* for */
        sorted=TRUE;
      } /* if */
    } /* local */
  #endif

  tok=tokeninfo(&val,&st);
  if (tok==tSYMBOL || (tok>tMIDDLE && tok<=tLAST)) {
    /* get the token length */
    if (tok>tMIDDLE && tok<=tLAST)
      len=strlen(sc_tokens[tok-tFIRST]);
    else
      len=strlen(st);

    /* move back to the start of the last fetched token
     * and copy the instruction name
     */
    lptr-=len;
    for (i=0; i<sizeof(name)-1 && (isalnum(*lptr) || *lptr=='.'); ++i,++lptr)
      name[i]=(char)tolower(*lptr);
    name[i]='\0';

    /* find the corresponding argument handler and call it */
    i=emit_findopcode(name);
    if (emit_opcodelist[i].name==NULL && name[0]!='\0')
      error(104,name); /* invalid assembler instruction */
    emit_opcodelist[i].func(name);
  } else if (tok==tLABEL) {
    if ((emit_flags & (efEXPR | efGLOBAL))!=0) {
      error(29);        /* invalid expression, assumed zero */
    } else if (find_constval(&tagname_tab,st,0)!=NULL) {
      error(221,st);    /* label name shadows tagname */
    } else {
      sym=fetchlab(st);
      if ((sym->usage & uDEFINE)!=0)
        error(21,st);   /* symbol already defined */
      setlabel((int)sym->addr);
      sym->usage|=uDEFINE;
    } /* if */
  } /* if */

  if ((emit_flags & (efEXPR | efGLOBAL))==0) {
    assert((emit_flags & efBLOCK)!=0);
    /* make sure the string only contains whitespaces
     * and an optional trailing '}'
     */
    while (*lptr<=' ' && *lptr!='\0')
      lptr++;
    if (*lptr!='\0' && *lptr!='}')
      error(38);  /* extra characters on line */
  } /* if */
}

/* isvariadic
 *
 * Checks if the function is variadic.
 */
static int isvariadic(symbol *sym)
{
  int i;
  for (i=0; curfunc->dim.arglist[i].ident!=0; i++) {
    /* check whether this is a variadic function */
    if (curfunc->dim.arglist[i].ident==iVARARGS) {
      return TRUE;
    } /* if */
  } /* for */
  return FALSE;
}

/*  doreturn
 *
 *  Global references: rettype  (altered)
 */
static void doreturn(void)
{
  int tag,ident;
  int level;
  symbol *sym,*sub;

  if (!matchtoken(tTERM)) {
    /* "return <value>" */
    if ((rettype & uRETNONE)!=0)
      error(78);                        /* mix "return;" and "return value;" */
    ident=doexpr(TRUE,FALSE,TRUE,FALSE,&tag,&sym,TRUE);
    needtoken(tTERM);
    /* Ownership check on returned value (before scope cleanup) */
    if (sc_last_expr_own_sym!=NULL && sc_last_expr_own_sym->own_mode==owBORROWED) {
      error(320);
    } else if (sc_last_expr_own_expr==oexMOVE && sc_last_expr_own_sym!=NULL) {
      if (own_check_move(sc_last_expr_own_sym))
        own_mark_moved(sc_last_expr_own_sym);
    } else if (curfunc!=NULL && curfunc->own_ret==owOWNED &&
               sc_last_expr_own_expr==oexVAR && sc_last_expr_own_sym!=NULL &&
               sc_last_expr_own_sym->own_mode==owOWNED) {
      error(317,curfunc->name);
    }
    /* see if this function already has a sub type (an array attached) */
    assert(curfunc!=NULL);
    sub=finddepend(curfunc);
    assert(sub==NULL || sub->ident==iREFARRAY);
    if ((rettype & uRETVALUE)!=0) {
      int retarray=(ident==iARRAY || ident==iREFARRAY);
      /* there was an earlier "return" statement in this function */
      if ((sub==NULL && retarray && sym!=NULL) || (sub!=NULL && !retarray))
        error(79);                      /* mixing "return array;" and "return value;" */
      if (retarray && (curfunc->usage & uPUBLIC)!=0)
        error(90,curfunc->name);        /* public function may not return array */
    } /* if */
    rettype|=uRETVALUE;                 /* function returns a value */
    /* check tagname with function tagname */
    if (sc_last_expr_is_file_read && curfunc->strict_type==stJSON) {
      symbol *rtsym=findglb("__file_parse_auto",sGLOBAL);
      sc_need_slice_rt=TRUE;
      sc_need_json_rt=TRUE;
      pushreg(sPRI);
      pushval(sizeof(cell));
      if (rtsym!=NULL && rtsym->ident==iFUNCTN) {
        ffcall(rtsym,NULL,1);
        if (sc_status!=statSKIP)
          markusage(rtsym,uREAD);
      }
      sc_last_expr_strict_type=stJSON;
      sc_last_expr_is_string=FALSE;
      sc_last_expr_own_expr=oexFRESH;
      sc_last_expr_own_sym=NULL;
    } else if (sc_last_expr_is_json_elem && curfunc->strict_type>=stINT && curfunc->strict_type<=stSTRING) {
      emit_json_unbox(curfunc->strict_type);
    } else if (curfunc->strict_type>=stINT) {
      check_strict_type_ex(curfunc->strict_type,curfunc->class_id,sc_last_expr_strict_type,sc_last_expr_class_id,tag,ident,sc_last_expr_is_string);
    } else if (curfunc->strict_type==stNONE) {
      check_tagmismatch(curfunc->tag,tag,TRUE,-1);
    }
    if ((((curfunc->flags & flagSTRING)!=0) || (curfunc->strict_type==stANY && sym==NULL))
        && !sc_last_expr_is_string && (ident==iARRAY || ident==iREFARRAY)) {
      symbol *rtsym=findglb("__str_from_cstr",sGLOBAL);
      sc_need_slice_rt=TRUE;
      pushreg(sPRI);
      pushval(sizeof(cell));
      if (rtsym!=NULL && rtsym->ident==iFUNCTN) {
        ffcall(rtsym,NULL,1);
        if (sc_status!=statSKIP)
          markusage(rtsym,uREAD);
      } /* if */
    } else if (ident==iARRAY || ident==iREFARRAY) {
      int dim[sDIMEN_MAX],numdim=0;
      cell arraysize;
      if (sym==NULL) {
        /* array literals cannot be returned directly */
        error(29); /* invalid expression, assumed zero */
      } else {
        if (sub!=NULL) {
          assert(sub->ident==iREFARRAY);
          /* this function has an array attached already; check that the current
           * "return" statement returns exactly the same array
           */
          level=sym->dim.array.level;
          if (sub->dim.array.level!=level) {
            error(48);                    /* array dimensions must match */
          } else {
            for (numdim=0; numdim<=level; numdim++) {
              dim[numdim]=(int)sub->dim.array.length;
              if (sym->dim.array.length!=dim[numdim])
                error(47);    /* array sizes must match */
              if (numdim<level) {
                sym=finddepend(sym);
                sub=finddepend(sub);
                assert(sym!=NULL && sub!=NULL);
                /* ^^^ both arrays have the same dimensions (this was checked
                 *     earlier) so the dependend should always be found
                 */
              } /* if */
            } /* for */
          } /* if */
        } else {
          int idxtag[sDIMEN_MAX];
          int argcount;
          /* this function does not yet have an array attached; clone the
           * returned symbol beneath the current function
           */
          sub=sym;
          assert(sub!=NULL);
          level=sub->dim.array.level;
          for (numdim=0; numdim<=level; numdim++) {
            dim[numdim]=(int)sub->dim.array.length;
            idxtag[numdim]=sub->x.tags.index;
            if (numdim<level) {
              sub=finddepend(sub);
              assert(sub!=NULL);
            } /* if */
            /* check that all dimensions are known */
            if (dim[numdim]<=0)
              error(46,sym->name);
          } /* for */
          /* the address of the array is stored in a hidden parameter; the address
           * of this parameter is 1 + the number of parameters (times the size of
           * a cell) + the size of the stack frame and the return address
           *   base + 0*sizeof(cell)         == previous "base"
           *   base + 1*sizeof(cell)         == function return address
           *   base + 2*sizeof(cell)         == number of arguments
           *   base + 3*sizeof(cell)         == first argument of the function
           *   ...
           *   base + ((n-1)+3)*sizeof(cell) == last argument of the function
           *   base + (n+3)*sizeof(cell)     == hidden parameter with array address
           */
          assert(curfunc!=NULL);
          assert(curfunc->dim.arglist!=NULL);
          for (argcount=0; curfunc->dim.arglist[argcount].ident!=0; argcount++)
            /* nothing */;
          sub=addvariable(curfunc->name,(argcount+3)*sizeof(cell),iREFARRAY,sGLOBAL,
                          curfunc->tag,dim,numdim,idxtag,0);
          sub->parent=curfunc;
          curfunc->child=sub;
        } /* if */
        /* get the hidden parameter, copy the array (the array is on the heap;
         * it stays on the heap for the moment, and it is removed -usually- at
         * the end of the expression/statement, see expression() in SC3.C)
         */
        if (isvariadic(sub)) {
          pushreg(sPRI);                  /* save source address stored in PRI */
          sub->addr=2*sizeof(cell);
          address(sub,sALT);              /* get the number of arguments */
          getfrm();
          addconst(3*sizeof(cell));
          ob_add();
          dereference();
          swap1();
          popreg(sALT);                   /* ALT = destination */
        } else {
          address(sub,sALT);              /* ALT = destination */
        } /* if */
        arraysize=calc_arraysize(dim,numdim,0);
        memcopy(arraysize*sizeof(cell));  /* source already in PRI */
        /* moveto1(); is not necessary, callfunction() does a popreg() */
      } /* if */
    } /* if */
  } else {
    /* this return statement contains no expression */
    ldconst(0,sPRI);
    if ((rettype & uRETVALUE)!=0 && (curfunc->flags & flagNAKED)==0) {
      char symname[2*sNAMEMAX+16];      /* allow space for user defined operators */
      assert(curfunc!=NULL);
      funcdisplayname(symname,curfunc->name);
      error(209,symname);               /* function should return a value */
    } /* if */
    rettype|=uRETNONE;                  /* function does not return anything */
  } /* if */
  own_scope_cleanup_jump(0, TRUE);      /* deterministically destroy live owned locals */
  destructsymbols(&loctab,0);           /* call destructor for *all* locals */
  modstk((int)declared*sizeof(cell));   /* end of function, remove *all*
                                         * local variables */
  if (!pc_vm_native && (curfunc->flags & flagASYNC)!=0) {
    symbol *rtsym=findglb("__vm_task_resolved",sGLOBAL);
    sc_need_slice_rt=TRUE;
    sc_need_async_rt=TRUE;
    pushreg(sPRI);
    pushval(sizeof(cell));
    if (rtsym!=NULL && rtsym->ident==iFUNCTN) {
      ffcall(rtsym,NULL,1);
      if (sc_status!=statSKIP)
        markusage(rtsym,uREAD);
    }
  }
  ffret(strcmp(curfunc->name,uENTRYFUNC)!=0);
}

static void dobreak(void)
{
  int *ptr;

  endlessloop=0;      /* if we were inside an endless loop, we just jumped out */
  ptr=readwhile();      /* readwhile() gives an error if not in loop */
  needtoken(tTERM);
  if (ptr==NULL)
    return;
  own_scope_cleanup_jump(ptr[wqNEST] + 1, FALSE);
  destructsymbols(&loctab,nestlevel);
  modstk(((int)declared-ptr[wqBRK])*sizeof(cell));
  jumplabel(ptr[wqEXIT]);
}

static void docont(void)
{
  int *ptr;

  ptr=readwhile();      /* readwhile() gives an error if not in loop */
  needtoken(tTERM);
  if (ptr==NULL)
    return;
  own_scope_cleanup_jump(ptr[wqNEST] + 1, FALSE);
  destructsymbols(&loctab,nestlevel);
  modstk(((int)declared-ptr[wqCONT])*sizeof(cell));
  jumplabel(ptr[wqLOOP]);
}

SC_FUNC void exporttag(int tag)
{
  /* find the tag by value in the table, then set the top bit to mark it
   * "public"
   */
  if (tag!=0 && (tag & PUBLICTAG)==0) {
    constvalue *ptr;
    for (ptr=tagname_tab.first; ptr!=NULL && tag!=(int)(ptr->value & TAGMASK); ptr=ptr->next)
      /* nothing */;
    if (ptr!=NULL)
      ptr->value |= PUBLICTAG;
  } /* if */
}

static void doexit(void)
{
  int tag=0;

  if (matchtoken(tTERM)==0){
    doexpr(TRUE,FALSE,FALSE,FALSE,&tag,NULL,TRUE);
    needtoken(tTERM);
  } else {
    ldconst(0,sPRI);
  } /* if */
  ldconst(tag,sALT);
  exporttag(tag);
  own_scope_cleanup_jump(0, TRUE);      /* deterministically destroy live owned locals */
  destructsymbols(&loctab,0);           /* call destructor for *all* locals */
  ffabort(xEXIT);
}

static void dosleep(void)
{
  int tag=0;

  if (matchtoken(tTERM)==0){
    doexpr(TRUE,FALSE,FALSE,FALSE,&tag,NULL,TRUE);
    needtoken(tTERM);
  } else {
    ldconst(0,sPRI);
  } /* if */
  ldconst(tag,sALT);
  exporttag(tag);
  ffabort(xSLEEP);

  /* for stack usage checking, mark the use of the sleep instruction */
  pc_memflags |= suSLEEP_INSTR;
}

static void dostate(void)
{
  constvalue *automaton;
  constvalue *state;
  constvalue *stlist;
  int flabel;
  symbol *sym;
  #if !defined SC_LIGHT
    int length,index,listid,listindex,stateindex;
    char *doc;
  #endif

  /* check for an optional condition */
  if (matchtoken('(')) {
    flabel=getlabel();          /* get label number for "false" branch */
    pc_docexpr=TRUE;            /* attach expression as a documentation string */
    test(flabel,TEST_PLAIN,FALSE);/* get expression, branch to flabel if false */
    pc_docexpr=FALSE;
    needtoken(')');
  } else {
    flabel=-1;
  } /* if */

  if (!sc_getstateid(&automaton,&state)) {
    delete_autolisttable();
    return;
  } /* if */
  needtoken(tTERM);

  /* store the new state id */
  assert(state!=NULL);
  ldconst(state->value,sPRI);
  assert(automaton!=NULL);
  assert(automaton->index==0 && automaton->name[0]=='\0' || automaton->index>0);
  storereg(automaton->value,sPRI);

  /* find the optional entry() function for the state */
  sym=findglb(uENTRYFUNC,sGLOBAL);
  if (sc_status==statWRITE && sym!=NULL && sym->ident==iFUNCTN && sym->states!=NULL) {
    for (stlist=sym->states->first; stlist!=NULL; stlist=stlist->next) {
      assert(!strempty(stlist->name));
      if (state_getfsa(stlist->index)==automaton->index && state_inlist(stlist->index,(int)state->value))
        break;      /* found! */
    } /* for */
    assert(stlist==NULL || state_inlist(stlist->index,state->value));
    if (stlist!=NULL) {
      /* the label to jump to is in stlist->name */
      ffcall(sym,stlist->name,0);
    } /* if */
  } /* if */

  if (flabel>=0)
    setlabel(flabel);           /* condition was false, jump around the state switch */

  #if !defined SC_LIGHT
    /* mark for documentation */
    if (sc_status==statFIRST) {
      char *str;
      /* get the last list id attached to the function, this contains the source states */
      assert(curfunc!=NULL);
      if (curfunc->states!=NULL) {
        stlist=curfunc->states->first;
        assert(stlist!=NULL);
        while (stlist->next!=NULL)
          stlist=stlist->next;
        listid=stlist->index;
      } else {
        listid=-1;
      } /* if */
      listindex=0;
      length=strlen(state->name)+70; /* +70 for the fixed part "<transition ... />\n" */
      /* see if there are any condition strings to attach */
      for (index=0; (str=get_autolist(index))!=NULL; index++)
        length+=strlen(str);
      if ((doc=(char*)malloc(length*sizeof(char)))!=NULL) {
        do {
          sprintf(doc,"<transition target=\"%s\"",state->name);
          if (listid>=0) {
            /* get the source state */
            stateindex=state_listitem(listid,listindex);
            state=state_findid(stateindex);
            assert(state!=NULL);
            sprintf(doc+strlen(doc)," source=\"%s\"",state->name);
          } /* if */
          if (get_autolist(0)!=NULL) {
            /* add the condition */
            strcat(doc," condition=\"");
            for (index=0; (str=get_autolist(index))!=NULL; index++) {
              /* remove the ')' token that may be appended before detecting that the expression has ended */
              if (*str!=')' || *(str+1)!='\0' || get_autolist(index+1)!=NULL)
                strcat(doc,str);
            } /* for */
            strcat(doc,"\"");
          } /* if */
          strcat(doc,"/>\n");
          insert_docstring(doc);
        } while (listid>=0 && ++listindex<state_count(listid));
        free(doc);
      } /* if */
    } /* if */
  #endif
  delete_autolisttable();
}


static void addwhile(int *ptr)
{
  int k;

  ptr[wqBRK]=(int)declared;     /* stack pointer (for "break") */
  ptr[wqCONT]=(int)declared;    /* for "continue", possibly adjusted later */
  ptr[wqLOOP]=getlabel();
  ptr[wqEXIT]=getlabel();
  ptr[wqNEST]=nestlevel;
  if (wqptr>=(wq+wqTABSZ-wqSIZE))
    error(102,"loop table");    /* loop table overflow (too many active loops)*/
  k=0;
  while (k<wqSIZE){     /* copy "ptr" to while queue table */
    *wqptr=*ptr;
    wqptr+=1;
    ptr+=1;
    k+=1;
  } /* while */
}

static void delwhile(void)
{
  if (wqptr>wq)
    wqptr-=wqSIZE;
}

static int *readwhile(void)
{
  if (wqptr<=wq){
    error(24);          /* out of context */
    return NULL;
  } else {
    return (wqptr-wqSIZE);
  } /* if */
}