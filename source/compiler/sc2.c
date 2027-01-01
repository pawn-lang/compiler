/*  Pawn compiler - File input, preprocessing and lexical analysis functions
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
 *  Version: $Id: sc2.c 3655 2006-10-23 20:17:52Z thiadmer $
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <sys/stat.h>
#include "lstring.h"
#include "sc.h"
#include "sc_pch.h"
#if defined LINUX || defined __FreeBSD__ || defined __OpenBSD__
  #include <sclinux.h>
#endif

#if defined FORTIFY
  #include <alloc/fortify.h>
#endif

#if defined __WIN32__ || defined _WIN32 || defined _Windows
  #if !defined S_ISDIR
    #define S_ISDIR(m) (((m) & _S_IFDIR) == _S_IFDIR)
  #endif
#endif

/* flags for litchar() */
#define RAWMODE         1
#define UTF8MODE        2
#define STRINGIZE       4
static cell litchar(const unsigned char **lptr,int flags);
static symbol *find_symbol(const symbol *root,const char *name,int fnumber,int automaton,int *cmptag);

static void substallpatterns(unsigned char *line,int buffersize);
static int match(char *st,int end);
static int alpha(char c);

#define SKIPMODE      1 /* bit field in "#if" stack */
#define PARSEMODE     2 /* bit field in "#if" stack */
#define HANDLED_ELSE  4 /* bit field in "#if" stack */
#define SKIPPING      (skiplevel>0 && (ifstack[skiplevel-1] & SKIPMODE)==SKIPMODE)

static short icomment;  /* currently in multiline comment? */
static char ifstack[sCOMP_STACK]; /* "#if" stack */
static short iflevel;   /* nesting level if #if/#else/#endif */
static short skiplevel; /* level at which we started skipping (including nested #if .. #endif) */
static unsigned char term_expr[] = "";
static int listline=-1; /* "current line" for the list file */


/*  pushstk & popstk
 *
 *  Uses a LIFO stack to store information. The stack is used by doinclude(),
 *  doswitch() (to hold the state of "swactive") and some other routines.
 *
 *  Porting note: I made the bold assumption that an integer will not be
 *  larger than a pointer (it may be smaller). That is, the stack element
 *  is typedef'ed as a pointer type, but I also store integers on it. See
 *  SC.H for "stkitem"
 *
 *  Global references: stack,stkidx,stktop (private to pushstk(), popstk()
 *                     and clearstk())
 */
static stkitem *stack=NULL;
static int stkidx=0,stktop=0;

SC_FUNC void pushstk(stkitem val)
{
  assert(stkidx<=stktop);
  if (stkidx==stktop) {
    stkitem *newstack;
    int newsize= (stktop==0) ? 16 : 2*stktop;
    /* try to resize the stack */
    assert(newsize>stktop);
    newstack=(stkitem*)realloc(stack,newsize*sizeof(stkitem));
    if (newstack==NULL)
      error(102,"parser stack");  /* stack overflow (recursive include?) */
    stack=newstack;
    stktop=newsize;
  } /* if */
  assert(stkidx<stktop);
  stack[stkidx]=val;
  stkidx+=1;
}

SC_FUNC stkitem popstk(void)
{
  if (stkidx==0) {
    stkitem s;
    s.i=-1;             /* stack is empty */
    return s;
  } /* if */
  stkidx--;
  assert(stack!=NULL);
  return stack[stkidx];
}

SC_FUNC void clearstk(void)
{
  assert(stack!=NULL || stktop==0);
  if (stack!=NULL) {
    free(stack);
    stack=NULL;
    stktop=0;
  } /* if */
  assert(stktop==0);
}

SC_FUNC int plungequalifiedfile(char *name)
{
static char extensions[][6] = { "", ".inc", ".p", ".pawn" };
  int found;
  struct stat st;
  FILE *fp;
  char *path;
  char *real_path;
  char *ext;
  int ext_idx;

  fp=NULL;
  ext_idx=0;
  path=(char *)malloc(strlen(name)+sizeof(extensions[0]));
  if (path==NULL)
    error(103);                 /* insufficient memory */
  strcpy(path,name);
  real_path=(char *)malloc(strlen(name)+sizeof(extensions[0]));
  if (real_path==NULL) {
    free(path);
    error(103);                 /* insufficient memory */
  } /* if */
  do {
    found=TRUE;
    ext=strchr(path,'\0');      /* save position */
    strcpy(ext,extensions[ext_idx]);
    strcpy(real_path,path);
    #if DIRSEP_CHAR!='\\'
      if (pc_compat) {
        char *ptr;
        /* convert backslashes to native directory separators for maximum
         * compatibility with the Windows compiler
         */
        for (ptr=real_path; *ptr!='\0'; ptr++)
          if (*ptr=='\\')
            *ptr=DIRSEP_CHAR;
      }
    #endif
    stat(real_path, &st);
    if (!S_ISDIR(st.st_mode))   /* ignore directories with the same name */
      fp=(FILE*)pc_opensrc(real_path);
    if (fp==NULL) {
      *ext='\0';                /* on failure, restore filename */
      found=FALSE;
    } /* if */
    ext_idx++;
  } while (!found && ext_idx<(sizeof extensions / sizeof extensions[0]));
  if (!found) {
    *ext='\0';                  /* restore filename */
    free(path);
    free(real_path);
    return FALSE;
  } /* if */
  PUSHSTK_P(inpf);
  PUSHSTK_P(inpfname);          /* pointer to current file name */
  PUSHSTK_P(curlibrary);
  PUSHSTK_I(iflevel);
  assert(!SKIPPING);
  assert(skiplevel==iflevel);   /* these two are always the same when "parsing" */
  PUSHSTK_I(sc_is_utf8);
  PUSHSTK_I(icomment);
  PUSHSTK_I(fcurrent);
  PUSHSTK_I(fline);
  inpfname=path;            /* set name of include file */
  if (inpfname==NULL)
    error(103);             /* insufficient memory */
  inpf=fp;                  /* set input file pointer to include file */
  fnumber++;
  fline=0;                  /* set current line number to 0 */
  fcurrent=fnumber;
  icomment=0;               /* not in a comment */
  insert_dbgfile(inpfname);
  setfiledirect(inpfname);
  setfileconst(inpfname);
  listline=-1;              /* force a #line directive when changing the file */
  sc_is_utf8=(short)scan_utf8(inpf,real_path);
  cache_record_dep(real_path);
  free(real_path);
  return TRUE;
}

static const char slice_runtime_src_vm[] =
  /* VM-Native Dynamic Heap, String, Slice, and OOP/VTable Runtime (amxrt) */
  "native __rt_heap_alloc(cells);\n"
  "native __rt_heap_free(ptr);\n"
  "native __rt_mem_get(addr);\n"
  "native __rt_mem_set(addr, val);\n"
  "native __rt_bounds_err();\n"
  "native __str_empty_ptr();\n"
  "native __str_free(s);\n"
  "native __str_clone(s);\n"
  "native __str_from_cstr(cstr);\n"
  "native __str_cstr(s);\n"
  "native __str_sub(high, low, s);\n"
  "native __str_sub_end(low, s);\n"
  "native __str_concat(b, a);\n"
  "native __str_append_cstr(cstr, a);\n"
  "native __str_cstr_concat(b, cstr);\n"
  "native __str_eq(b, a);\n"
  "native __str_eq_cstr(cstr, a);\n"
  "native __slice_make(len, cap);\n"
  "native __slice_make1(len);\n"
  "native __slice_make2(cap, len);\n"
  "native __slice_len(s);\n"
  "native __slice_cap(s);\n"
  "native __slice_idx(idx, s);\n"
  "native __slice_sub(high, low, s);\n"
  "native __slice_sub_end(low, s);\n"
  "native __slice_append_rev(count, {Float,_}:...);\n"
  "native __slice_lit_rev(count, {Float,_}:...);\n"
  "native __slice_copy(src, dst);\n"
  "native __slice_clone(s);\n"
  "native __slice_free(s);\n"
  "native __slice_reserve(mincap, s);\n"
  "native __slice_shrink(s);\n"
  "native __oop_alloc(cells, class_id);\n"
  "native __oop_set(val, offset, obj);\n"
  "native __oop_clone(cells, src);\n"
  "native __oop_push_this(obj);\n"
  "native __oop_pop_this();\n"
  "native __vm_vtable_set(class_id, slot, func_addr);\n"
  "native __vm_vtable_call(slot, {Float,_}:...);\n";
static const char slice_runtime_src_compat[] =
  "static stock __rt_heap[65536];\n"
  "static stock __rt_heap_init = 0;\n"
  "static stock __rt_empty_str[1] = { 0 };\n"
  "stock __rt_heap_base() {\n"
  "  __emit {\n"
  "    const.pri __rt_heap\n"
  "    retn\n"
  "  }\n"
  "  return 0;\n"
  "}\n"
  "stock __str_empty_ptr() {\n"
  "  __emit {\n"
  "    const.pri __rt_empty_str\n"
  "    retn\n"
  "  }\n"
  "  return 0;\n"
  "}\n"
  "stock __rt_mem_get(addr) {\n"
  "  __emit {\n"
  "    load.s.pri addr\n"
  "    load.i\n"
  "    retn\n"
  "  }\n"
  "  return 0;\n"
  "}\n"
  "stock __rt_mem_set(addr, val) {\n"
  "  __emit {\n"
  "    load.s.pri val\n"
  "    load.s.alt addr\n"
  "    stor.i\n"
  "  }\n"
  "}\n"
  "stock __rt_bounds_err() {\n"
  "  __emit {\n"
  "    const.pri 1\n"
  "    bounds 0\n"
  "  }\n"
  "}\n"
  "stock __rt_heap_alloc(cells) {\n"
  "  if (cells <= 0) cells = 1;\n"
  "  if (__rt_heap_init == 0) {\n"
  "    __rt_heap[0] = -(sizeof(__rt_heap));\n"
  "    __rt_heap_init = 1;\n"
  "  }\n"
  "  new need = cells + 1;\n"
  "  new idx = 0;\n"
  "  new _total = sizeof(__rt_heap);\n"
  "  while (idx < _total) {\n"
  "    new blk = __rt_heap[idx];\n"
  "    if (blk < 0) {\n"
  "      new avail = -blk;\n"
  "      while (idx + avail < _total && __rt_heap[idx + avail] < 0) {\n"
  "        avail += -__rt_heap[idx + avail];\n"
  "        __rt_heap[idx] = -avail;\n"
  "      }\n"
  "      if (avail >= need) {\n"
  "        if (avail - need >= 2) {\n"
  "          __rt_heap[idx] = need;\n"
  "          __rt_heap[idx + need] = -(avail - need);\n"
  "        } else {\n"
  "          __rt_heap[idx] = avail;\n"
  "        }\n"
  "        for (new i = 1; i <= cells; i++) {\n"
  "          __rt_heap[idx + i] = 0;\n"
  "        }\n"
  "        return __rt_heap_base() + (idx + 1) * (cellbits / 8);\n"
  "      }\n"
  "      idx += avail;\n"
  "    } else {\n"
  "      if (blk == 0) break;\n"
  "      idx += blk;\n"
  "    }\n"
  "  }\n"
  "  __rt_bounds_err();\n"
  "  return 0;\n"
  "}\n"
  "stock __rt_heap_free(ptr) {\n"
  "  if (ptr == 0) return;\n"
  "  new cb = cellbits / 8;\n"
  "  new off = ptr - __rt_heap_base();\n"
  "  if (off <= 0 || (off % cb) != 0) return;\n"
  "  new idx = off / cb - 1;\n"
  "  if (idx < 0 || idx + 1 >= sizeof(__rt_heap)) return;\n"
  "  if (__rt_heap[idx] > 0) __rt_heap[idx] = -__rt_heap[idx];\n"
  "}\n"
  "stock __str_free(s) {\n"
  "  if (s == 0) return;\n"
  "  new __sd = __rt_mem_get(s);\n"
  "  if (__sd != 0) __rt_heap_free(__sd);\n"
  "  __rt_heap_free(s);\n"
  "}\n"
  "stock __str_clone(s) {\n"
  "  if (s == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new slen = __rt_mem_get(s + cb);\n"
  "  new odata = __rt_mem_get(s);\n"
  "  new ndata = __rt_heap_alloc(slen + 1);\n"
  "  for (new i = 0; i < slen; i++) __rt_mem_set(ndata + i * cb, __rt_mem_get(odata + i * cb));\n"
  "  __rt_mem_set(ndata + slen * cb, 0);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, slen);\n"
  "  __rt_mem_set(hdr + cb * 2, slen);\n"
  "  return hdr;\n"
  "}\n"
  "stock __oop_alloc(cells, class_id) {\n"
  "  new p = __rt_heap_alloc(cells);\n"
  "  __rt_mem_set(p, class_id);\n"
  "  return p;\n"
  "}\n"
  "stock __oop_set(val, offset, obj) {\n"
  "  __rt_mem_set(obj + offset * (cellbits / 8), val);\n"
  "  return obj;\n"
  "}\n"
  "stock __oop_clone(cells, src) {\n"
  "  if (src == 0 || cells <= 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new dst = __rt_heap_alloc(cells);\n"
  "  for (new i = 0; i < cells; i++) {\n"
  "    __rt_mem_set(dst + i * cb, __rt_mem_get(src + i * cb));\n"
  "  }\n"
  "  return dst;\n"
  "}\n"
  "static stock __oop_ts[64];\n"
  "static stock __oop_tp = 0;\n"
  "stock __oop_push_this(obj) {\n"
  "  if (__oop_tp >= sizeof(__oop_ts)) {\n"
  "    __rt_bounds_err();\n"
  "    return obj;\n"
  "  }\n"
  "  __oop_ts[__oop_tp++] = obj;\n"
  "  return obj;\n"
  "}\n"
  "stock __oop_pop_this() {\n"
  "  if (__oop_tp <= 0) return 0;\n"
  "  return __oop_ts[--__oop_tp];\n"
  "}\n"
  "stock __slice_buf_alloc(cap) {\n"
  "  new base = __rt_heap_alloc(cap + 1);\n"
  "  __rt_mem_set(base, 1);\n"
  "  return base;\n"
  "}\n"
  "stock __slice_buf_release(base) {\n"
  "  if (base == 0) return;\n"
  "  new rc = __rt_mem_get(base) - 1;\n"
  "  if (rc <= 0) {\n"
  "    __rt_mem_set(base, 0);\n"
  "    __rt_heap_free(base);\n"
  "  } else {\n"
  "    __rt_mem_set(base, rc);\n"
  "  }\n"
  "}\n"
  "stock __slice_free(s) {\n"
  "  if (s == 0) return;\n"
  "  new cb = cellbits / 8;\n"
  "  new base = __rt_mem_get(s + cb * 3);\n"
  "  if (base != 0) __slice_buf_release(base);\n"
  "  __rt_heap_free(s);\n"
  "}\n"
  "stock __slice_make(len, cap) {\n"
  "  if (len < 0 || cap < len) {\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  new cb = cellbits / 8;\n"
  "  new hdr = __rt_heap_alloc(4);\n"
  "  if (cap == 0) {\n"
  "    __rt_mem_set(hdr, 0);\n"
  "    __rt_mem_set(hdr + cb, 0);\n"
  "    __rt_mem_set(hdr + cb * 2, 0);\n"
  "    __rt_mem_set(hdr + cb * 3, 0);\n"
  "    return hdr;\n"
  "  }\n"
  "  new base = __slice_buf_alloc(cap);\n"
  "  __rt_mem_set(hdr, base + cb);\n"
  "  __rt_mem_set(hdr + cb, len);\n"
  "  __rt_mem_set(hdr + cb * 2, cap);\n"
  "  __rt_mem_set(hdr + cb * 3, base);\n"
  "  return hdr;\n"
  "}\n"
  "stock __slice_make1(len) {\n"
  "  return __slice_make(len, len);\n"
  "}\n"
  "stock __slice_make2(cap, len) {\n"
  "  return __slice_make(len, cap);\n"
  "}\n"
  "stock __slice_len(s) {\n"
  "  if (s == 0) return 0;\n"
  "  return __rt_mem_get(s + (cellbits / 8));\n"
  "}\n"
  "stock __slice_cap(s) {\n"
  "  if (s == 0) return 0;\n"
  "  return __rt_mem_get(s + (cellbits / 8) * 2);\n"
  "}\n"
  "stock __slice_idx(idx, s) {\n"
  "  if (s == 0 || idx < 0) {\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  new cb = cellbits / 8;\n"
  "  new slen = __rt_mem_get(s + cb);\n"
  "  if (idx >= slen) {\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  return __rt_mem_get(s) + idx * cb;\n"
  "}\n"
  "stock __slice_sub(high, low, s) {\n"
  "  if (s == 0) {\n"
  "    if (low == 0 && high == 0) return 0;\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  new cb = cellbits / 8;\n"
  "  new odata = __rt_mem_get(s);\n"
  "  new ocap = __rt_mem_get(s + cb * 2);\n"
  "  new obase = __rt_mem_get(s + cb * 3);\n"
  "  if (low < 0 || high < low || high > ocap) {\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  if (obase != 0) __rt_mem_set(obase, __rt_mem_get(obase) + 1);\n"
  "  new hdr = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(hdr, odata + low * cb);\n"
  "  __rt_mem_set(hdr + cb, high - low);\n"
  "  __rt_mem_set(hdr + cb * 2, ocap - low);\n"
  "  __rt_mem_set(hdr + cb * 3, obase);\n"
  "  return hdr;\n"
  "}\n"
  "stock __slice_sub_end(low, s) {\n"
  "  if (s == 0) {\n"
  "    if (low == 0) return 0;\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  new cb = cellbits / 8;\n"
  "  new odata = __rt_mem_get(s);\n"
  "  new olen = __rt_mem_get(s + cb);\n"
  "  new ocap = __rt_mem_get(s + cb * 2);\n"
  "  new obase = __rt_mem_get(s + cb * 3);\n"
  "  if (low < 0 || low > olen) {\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  if (obase != 0) __rt_mem_set(obase, __rt_mem_get(obase) + 1);\n"
  "  new hdr = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(hdr, odata + low * cb);\n"
  "  __rt_mem_set(hdr + cb, olen - low);\n"
  "  __rt_mem_set(hdr + cb * 2, ocap - low);\n"
  "  __rt_mem_set(hdr + cb * 3, obase);\n"
  "  return hdr;\n"
  "}\n"
  "stock __slice_append_rev(count, ...) {\n"
  "  new cb = cellbits / 8;\n"
  "  new argbase = 0;\n"
  "  __emit {\n"
  "    addr.pri count\n"
  "    stor.s.pri argbase\n"
  "  }\n"
  "  new s = __rt_mem_get(argbase + (count + 1) * cb);\n"
  "  new odata = 0;\n"
  "  new olen = 0;\n"
  "  new ocap = 0;\n"
  "  new obase = 0;\n"
  "  if (s != 0) {\n"
  "    odata = __rt_mem_get(s);\n"
  "    olen = __rt_mem_get(s + cb);\n"
  "    ocap = __rt_mem_get(s + cb * 2);\n"
  "    obase = __rt_mem_get(s + cb * 3);\n"
  "  }\n"
  "  new nlen = olen + count;\n"
  "  new ndata = odata;\n"
  "  new ncap = ocap;\n"
  "  new nbase = obase;\n"
  "  if (nlen > ocap) {\n"
  "    ncap = (ocap < 4) ? 4 : (ocap * 2);\n"
  "    while (ncap < nlen) ncap *= 2;\n"
  "    nbase = __slice_buf_alloc(ncap);\n"
  "    ndata = nbase + cb;\n"
  "    for (new i = 0; i < olen; i++) {\n"
  "      __rt_mem_set(ndata + i * cb, __rt_mem_get(odata + i * cb));\n"
  "    }\n"
  "    if (obase != 0) __slice_buf_release(obase);\n"
  "  }\n"
  "  for (new i = 0; i < count; i++) {\n"
  "    __rt_mem_set(ndata + (olen + i) * cb, __rt_mem_get(argbase + (count - i) * cb));\n"
  "  }\n"
  "  new hdr = s;\n"
  "  if (hdr == 0) hdr = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, nlen);\n"
  "  __rt_mem_set(hdr + cb * 2, ncap);\n"
  "  __rt_mem_set(hdr + cb * 3, nbase);\n"
  "  return hdr;\n"
  "}\n"
  "stock __slice_lit_rev(count, ...) {\n"
  "  if (count <= 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new argbase = 0;\n"
  "  __emit {\n"
  "    addr.pri count\n"
  "    stor.s.pri argbase\n"
  "  }\n"
  "  new nbase = __slice_buf_alloc(count);\n"
  "  new ndata = nbase + cb;\n"
  "  for (new i = 0; i < count; i++) {\n"
  "    __rt_mem_set(ndata + i * cb, __rt_mem_get(argbase + (count - i) * cb));\n"
  "  }\n"
  "  new hdr = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, count);\n"
  "  __rt_mem_set(hdr + cb * 2, count);\n"
  "  __rt_mem_set(hdr + cb * 3, nbase);\n"
  "  return hdr;\n"
  "}\n"
  "stock __slice_copy(src, dst) {\n"
  "  if (src == 0 || dst == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new slen = __rt_mem_get(src + cb);\n"
  "  new dlen = __rt_mem_get(dst + cb);\n"
  "  new n = (slen < dlen) ? slen : dlen;\n"
  "  if (n <= 0) return 0;\n"
  "  new sdata = __rt_mem_get(src);\n"
  "  new ddata = __rt_mem_get(dst);\n"
  "  if (ddata <= sdata) {\n"
  "    for (new i = 0; i < n; i++) {\n"
  "      __rt_mem_set(ddata + i * cb, __rt_mem_get(sdata + i * cb));\n"
  "    }\n"
  "  } else {\n"
  "    for (new i = n - 1; i >= 0; i--) {\n"
  "      __rt_mem_set(ddata + i * cb, __rt_mem_get(sdata + i * cb));\n"
  "    }\n"
  "  }\n"
  "  return n;\n"
  "}\n"
  "stock __slice_clone(s) {\n"
  "  if (s == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new slen = __rt_mem_get(s + cb);\n"
  "  new ncap = (slen < 8) ? 8 : slen;\n"
  "  new nbase = __slice_buf_alloc(ncap);\n"
  "  new ndata = nbase + cb;\n"
  "  new sdata = __rt_mem_get(s);\n"
  "  for (new i = 0; i < slen; i++) {\n"
  "    __rt_mem_set(ndata + i * cb, __rt_mem_get(sdata + i * cb));\n"
  "  }\n"
  "  new hdr = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, slen);\n"
  "  __rt_mem_set(hdr + cb * 2, ncap);\n"
  "  __rt_mem_set(hdr + cb * 3, nbase);\n"
  "  return hdr;\n"
  "}\n"
  "stock __slice_reserve(mincap, s) {\n"
  "  if (mincap <= 0) return s;\n"
  "  new cb = cellbits / 8;\n"
  "  if (s == 0) {\n"
  "    new nbase = __slice_buf_alloc(mincap);\n"
  "    new hdr = __rt_heap_alloc(4);\n"
  "    __rt_mem_set(hdr, nbase + cb);\n"
  "    __rt_mem_set(hdr + cb, 0);\n"
  "    __rt_mem_set(hdr + cb * 2, mincap);\n"
  "    __rt_mem_set(hdr + cb * 3, nbase);\n"
  "    return hdr;\n"
  "  }\n"
  "  new cur_cap = __rt_mem_get(s + cb * 2);\n"
  "  if (cur_cap >= mincap) return s;\n"
  "  new cur_len = __rt_mem_get(s + cb);\n"
  "  new odata = __rt_mem_get(s);\n"
  "  new obase = __rt_mem_get(s + cb * 3);\n"
  "  new nbase = __slice_buf_alloc(mincap);\n"
  "  new ndata = nbase + cb;\n"
  "  for (new i = 0; i < cur_len; i++) {\n"
  "    __rt_mem_set(ndata + i * cb, __rt_mem_get(odata + i * cb));\n"
  "  }\n"
  "  if (obase != 0) __slice_buf_release(obase);\n"
  "  __rt_mem_set(s, ndata);\n"
  "  __rt_mem_set(s + cb * 2, mincap);\n"
  "  __rt_mem_set(s + cb * 3, nbase);\n"
  "  return s;\n"
  "}\n"
  "stock __slice_shrink(s) {\n"
  "  if (s == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new cur_len = __rt_mem_get(s + cb);\n"
  "  new cur_cap = __rt_mem_get(s + cb * 2);\n"
  "  if (cur_cap <= cur_len) return s;\n"
  "  new odata = __rt_mem_get(s);\n"
  "  new obase = __rt_mem_get(s + cb * 3);\n"
  "  if (cur_len == 0) {\n"
  "    if (obase != 0) __slice_buf_release(obase);\n"
  "    __rt_mem_set(s, 0);\n"
  "    __rt_mem_set(s + cb * 2, 0);\n"
  "    __rt_mem_set(s + cb * 3, 0);\n"
  "    return s;\n"
  "  }\n"
  "  new nbase = __slice_buf_alloc(cur_len);\n"
  "  new ndata = nbase + cb;\n"
  "  for (new i = 0; i < cur_len; i++) {\n"
  "    __rt_mem_set(ndata + i * cb, __rt_mem_get(odata + i * cb));\n"
  "  }\n"
  "  if (obase != 0) __slice_buf_release(obase);\n"
  "  __rt_mem_set(s, ndata);\n"
  "  __rt_mem_set(s + cb * 2, cur_len);\n"
  "  __rt_mem_set(s + cb * 3, nbase);\n"
  "  return s;\n"
  "}\n"
  "stock __str_from_cstr(cstr) {\n"
  "  if (cstr == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new slen = 0;\n"
  "  while (__rt_mem_get(cstr + slen * cb) != 0) slen++;\n"
  "  if (slen == 0) return 0;\n"
  "  new scap = (slen < 8) ? 8 : slen;\n"
  "  new ndata = __rt_heap_alloc(scap + 1);\n"
  "  for (new i = 0; i < slen; i++) {\n"
  "    __rt_mem_set(ndata + i * cb, __rt_mem_get(cstr + i * cb));\n"
  "  }\n"
  "  __rt_mem_set(ndata + slen * cb, 0);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, slen);\n"
  "  __rt_mem_set(hdr + cb * 2, scap);\n"
  "  return hdr;\n"
  "}\n"
  "stock __str_cstr(s) {\n"
  "  if (s == 0) return __str_empty_ptr();\n"
  "  return __rt_mem_get(s);\n"
  "}\n"
  "stock __str_sub(high, low, s) {\n"
  "  new cb = cellbits / 8;\n"
  "  new slen = (s == 0) ? 0 : __rt_mem_get(s + cb);\n"
  "  if (low < 0 || high < low || high > slen) {\n"
  "    __rt_bounds_err();\n"
  "    return 0;\n"
  "  }\n"
  "  new nlen = high - low;\n"
  "  if (nlen == 0) return 0;\n"
  "  new odata = __rt_mem_get(s);\n"
  "  new ndata = __rt_heap_alloc(nlen + 1);\n"
  "  for (new i = 0; i < nlen; i++) {\n"
  "    __rt_mem_set(ndata + i * cb, __rt_mem_get(odata + (low + i) * cb));\n"
  "  }\n"
  "  __rt_mem_set(ndata + nlen * cb, 0);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, nlen);\n"
  "  __rt_mem_set(hdr + cb * 2, nlen);\n"
  "  return hdr;\n"
  "}\n"
  "stock __str_sub_end(low, s) {\n"
  "  new slen = (s == 0) ? 0 : __rt_mem_get(s + (cellbits / 8));\n"
  "  return __str_sub(slen, low, s);\n"
  "}\n"
  "stock __str_concat(b, a) {\n"
  "  new cb = cellbits / 8;\n"
  "  new alen = (a == 0) ? 0 : __rt_mem_get(a + cb);\n"
  "  new blen = (b == 0) ? 0 : __rt_mem_get(b + cb);\n"
  "  new nlen = alen + blen;\n"
  "  if (nlen == 0) return 0;\n"
  "  new ncap = (nlen < 8) ? 8 : nlen;\n"
  "  new ndata = __rt_heap_alloc(ncap + 1);\n"
  "  new adata = (a == 0) ? 0 : __rt_mem_get(a);\n"
  "  new bdata = (b == 0) ? 0 : __rt_mem_get(b);\n"
  "  for (new i = 0; i < alen; i++) __rt_mem_set(ndata + i * cb, __rt_mem_get(adata + i * cb));\n"
  "  for (new i = 0; i < blen; i++) __rt_mem_set(ndata + (alen + i) * cb, __rt_mem_get(bdata + i * cb));\n"
  "  __rt_mem_set(ndata + nlen * cb, 0);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, nlen);\n"
  "  __rt_mem_set(hdr + cb * 2, ncap);\n"
  "  return hdr;\n"
  "}\n"
  "stock __str_append_cstr(cstr, a) {\n"
  "  new cb = cellbits / 8;\n"
  "  new alen = (a == 0) ? 0 : __rt_mem_get(a + cb);\n"
  "  new blen = 0;\n"
  "  if (cstr != 0) while (__rt_mem_get(cstr + blen * cb) != 0) blen++;\n"
  "  new nlen = alen + blen;\n"
  "  if (nlen == 0) return 0;\n"
  "  new ncap = (nlen < 8) ? 8 : nlen;\n"
  "  new ndata = __rt_heap_alloc(ncap + 1);\n"
  "  new adata = (a == 0) ? 0 : __rt_mem_get(a);\n"
  "  for (new i = 0; i < alen; i++) __rt_mem_set(ndata + i * cb, __rt_mem_get(adata + i * cb));\n"
  "  for (new i = 0; i < blen; i++) __rt_mem_set(ndata + (alen + i) * cb, __rt_mem_get(cstr + i * cb));\n"
  "  __rt_mem_set(ndata + nlen * cb, 0);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, nlen);\n"
  "  __rt_mem_set(hdr + cb * 2, ncap);\n"
  "  return hdr;\n"
  "}\n"
  "stock __str_cstr_concat(b, cstr) {\n"
  "  new cb = cellbits / 8;\n"
  "  new alen = 0;\n"
  "  if (cstr != 0) while (__rt_mem_get(cstr + alen * cb) != 0) alen++;\n"
  "  new blen = (b == 0) ? 0 : __rt_mem_get(b + cb);\n"
  "  new nlen = alen + blen;\n"
  "  if (nlen == 0) return 0;\n"
  "  new ncap = (nlen < 8) ? 8 : nlen;\n"
  "  new ndata = __rt_heap_alloc(ncap + 1);\n"
  "  new bdata = (b == 0) ? 0 : __rt_mem_get(b);\n"
  "  for (new i = 0; i < alen; i++) __rt_mem_set(ndata + i * cb, __rt_mem_get(cstr + i * cb));\n"
  "  for (new i = 0; i < blen; i++) __rt_mem_set(ndata + (alen + i) * cb, __rt_mem_get(bdata + i * cb));\n"
  "  __rt_mem_set(ndata + nlen * cb, 0);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, nlen);\n"
  "  __rt_mem_set(hdr + cb * 2, ncap);\n"
  "  return hdr;\n"
  "}\n"
  "stock __str_eq(b, a) {\n"
  "  if (a == b) return 1;\n"
  "  new cb = cellbits / 8;\n"
  "  new alen = (a == 0) ? 0 : __rt_mem_get(a + cb);\n"
  "  new blen = (b == 0) ? 0 : __rt_mem_get(b + cb);\n"
  "  if (alen != blen) return 0;\n"
  "  if (alen == 0) return 1;\n"
  "  new adata = __rt_mem_get(a);\n"
  "  new bdata = __rt_mem_get(b);\n"
  "  for (new i = 0; i < alen; i++) {\n"
  "    if (__rt_mem_get(adata + i * cb) != __rt_mem_get(bdata + i * cb)) return 0;\n"
  "  }\n"
  "  return 1;\n"
  "}\n"
  "stock __str_eq_cstr(cstr, a) {\n"
  "  new cb = cellbits / 8;\n"
  "  new alen = (a == 0) ? 0 : __rt_mem_get(a + cb);\n"
  "  new blen = 0;\n"
  "  if (cstr != 0) while (__rt_mem_get(cstr + blen * cb) != 0) blen++;\n"
  "  if (alen != blen) return 0;\n"
  "  if (alen == 0) return 1;\n"
  "  new adata = __rt_mem_get(a);\n"
  "  for (new i = 0; i < alen; i++) {\n"
  "    if (__rt_mem_get(adata + i * cb) != __rt_mem_get(cstr + i * cb)) return 0;\n"
  "  }\n"
  "  return 1;\n"
  "}\n";

static const char *json_runtime_chunks_vm[] = {
  /* VM-Native C JSON & .env Engine (amxjson) */
  "native __json_null();\n"
  "native __json_bool(v);\n"
  "native __json_int(v);\n"
  "native __json_float(v);\n"
  "native __json_str(s);\n"
  "native __json_cstr(cstr);\n"
  "native __json_arr_new();\n"
  "native __json_obj_new();\n"
  "native __json_arr_push(val, arr);\n"
  "native __json_arr_set(val, idx, arr);\n"
  "native __json_arr_get(idx, arr);\n"
  "native __json_obj_set(val, key_str, obj);\n"
  "native __json_obj_set_cstr(val, key_cstr, obj);\n"
  "native __json_obj_get(key_str, obj);\n"
  "native __json_obj_get_cstr(key_cstr, obj);\n"
  "native __json_len(node);\n"
  "native __json_type(node);\n"
  "native __json_to_int(node);\n"
  "native __json_to_float(node);\n"
  "native __json_to_bool(node);\n"
  "native __vm_json_to_str_len(node);\n"
  "native __vm_json_to_str_copy(dst, node);\n"
  "native __vm_json_stringify_len(node);\n"
  "native __vm_json_stringify_copy(dst, node);\n"
  "native __json_parse_cstr(cstr);\n"
  "native __json_parse(s);\n"
  "native __file_parse_auto(s);\n"
  "native __json_destroy(node);\n"
  "native __json_clone(node);\n"
  "stock __json_to_str(node) {\n"
  "  new nlen = __vm_json_to_str_len(node);\n"
  "  if (nlen <= 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new cap_ = (nlen < 8) ? 8 : nlen;\n"
  "  new ndata = __rt_heap_alloc(cap_ + 1);\n"
  "  __vm_json_to_str_copy(ndata, node);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, nlen);\n"
  "  __rt_mem_set(hdr + cb * 2, cap_);\n"
  "  return hdr;\n"
  "}\n"
  "stock __json_stringify(node) {\n"
  "  new nlen = __vm_json_stringify_len(node);\n"
  "  if (nlen <= 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new cap_ = (nlen < 8) ? 8 : nlen;\n"
  "  new ndata = __rt_heap_alloc(cap_ + 1);\n"
  "  __vm_json_stringify_copy(ndata, node);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata);\n"
  "  __rt_mem_set(hdr + cb, nlen);\n"
  "  __rt_mem_set(hdr + cb * 2, cap_);\n"
  "  return hdr;\n"
  "}\n",
  NULL
};
static const char *json_runtime_chunks_compat[] = {
  /* Chunk 1: Constructors, type/len, array/object get & set */
  "static stock __json_null_sentinel[3] = { 0, 0, 0 };\n"
  "stock __json_null_const() {\n"
  "  __emit {\n"
  "    const.pri __json_null_sentinel\n"
  "    retn\n"
  "  }\n"
  "  return 0;\n"
  "}\n"
  "stock __json_null() {\n"
  "  new cb = cellbits / 8;\n"
  "  new n = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(n, 0); __rt_mem_set(n + cb, 0); __rt_mem_set(n + cb * 2, 0);\n"
  "  return n;\n"
  "}\n"
  "stock __json_bool(v) {\n"
  "  new cb = cellbits / 8;\n"
  "  new n = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(n, 1); __rt_mem_set(n + cb, v ? 1 : 0); __rt_mem_set(n + cb * 2, 0);\n"
  "  return n;\n"
  "}\n"
  "stock __json_int(v) {\n"
  "  new cb = cellbits / 8;\n"
  "  new n = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(n, 2); __rt_mem_set(n + cb, v); __rt_mem_set(n + cb * 2, 0);\n"
  "  return n;\n"
  "}\n"
  "stock __json_float(v) {\n"
  "  new cb = cellbits / 8;\n"
  "  new n = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(n, 3); __rt_mem_set(n + cb, v); __rt_mem_set(n + cb * 2, 0);\n"
  "  return n;\n"
  "}\n"
  "stock __json_str(s) {\n"
  "  new cb = cellbits / 8;\n"
  "  new n = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(n, 4); __rt_mem_set(n + cb, s); __rt_mem_set(n + cb * 2, 0);\n"
  "  return n;\n"
  "}\n"
  "stock __json_cstr(cstr) {\n"
  "  return __json_str(__str_from_cstr(cstr));\n"
  "}\n"
  "stock __json_arr_new() {\n"
  "  new cb = cellbits / 8;\n"
  "  new n = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(n, 5); __rt_mem_set(n + cb, 0); __rt_mem_set(n + cb * 2, 0); __rt_mem_set(n + cb * 3, 0);\n"
  "  return n;\n"
  "}\n"
  "stock __json_obj_new() {\n"
  "  new cb = cellbits / 8;\n"
  "  new n = __rt_heap_alloc(5);\n"
  "  __rt_mem_set(n, 6); __rt_mem_set(n + cb, 0); __rt_mem_set(n + cb * 2, 0);\n"
  "  __rt_mem_set(n + cb * 3, 0); __rt_mem_set(n + cb * 4, 0);\n"
  "  return n;\n"
  "}\n"
  "stock __json_arr_push(val, arr) {\n"
  "  if (arr == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(arr) != 5) return arr;\n"
  "  new __jd = __rt_mem_get(arr + cb);\n"
  "  new len_ = __rt_mem_get(arr + cb * 2);\n"
  "  new cap_ = __rt_mem_get(arr + cb * 3);\n"
  "  if (len_ >= cap_) {\n"
  "    new ncap = (cap_ < 4) ? 4 : (cap_ * 2);\n"
  "    new ndata = __rt_heap_alloc(ncap);\n"
  "    for (new i = 0; i < len_; i++) __rt_mem_set(ndata + i * cb, __rt_mem_get(__jd + i * cb));\n"
  "    if (__jd != 0) __rt_heap_free(__jd);\n"
  "    __jd = ndata; cap_ = ncap;\n"
  "    __rt_mem_set(arr + cb, __jd); __rt_mem_set(arr + cb * 3, cap_);\n"
  "  }\n"
  "  __rt_mem_set(__jd + len_ * cb, val);\n"
  "  __rt_mem_set(arr + cb * 2, len_ + 1);\n"
  "  return arr;\n"
  "}\n"
  "stock __json_arr_set(val, idx, arr) {\n"
  "  if (arr == 0) return val;\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(arr) != 5) return val;\n"
  "  new len_ = __rt_mem_get(arr + cb * 2);\n"
  "  if (idx == len_) { __json_arr_push(val, arr); return val; }\n"
  "  if (idx < 0 || idx > len_) { __rt_bounds_err(); return val; }\n"
  "  new __jd = __rt_mem_get(arr + cb);\n"
  "  new oldv = __rt_mem_get(__jd + idx * cb);\n"
  "  if (oldv != 0 && oldv != val) __json_destroy(oldv);\n"
  "  __rt_mem_set(__jd + idx * cb, val);\n"
  "  return val;\n"
  "}\n"
  "stock __json_arr_get(idx, arr) {\n"
  "  if (arr == 0) return __json_null_const();\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(arr) != 5) return __json_null_const();\n"
  "  new len_ = __rt_mem_get(arr + cb * 2);\n"
  "  if (idx < 0 || idx >= len_) return __json_null_const();\n"
  "  new __jd = __rt_mem_get(arr + cb);\n"
  "  return __rt_mem_get(__jd + idx * cb);\n"
  "}\n"
  "stock __json_obj_set(val, key_str, obj) {\n"
  "  if (obj == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(obj) != 6) return obj;\n"
  "  new keys = __rt_mem_get(obj + cb);\n"
  "  new vals = __rt_mem_get(obj + cb * 2);\n"
  "  new len_ = __rt_mem_get(obj + cb * 3);\n"
  "  new cap_ = __rt_mem_get(obj + cb * 4);\n"
  "  for (new i = 0; i < len_; i++) {\n"
  "    if (__str_eq(key_str, __rt_mem_get(keys + i * cb))) {\n"
  "      new oldv = __rt_mem_get(vals + i * cb);\n"
  "      if (oldv != 0 && oldv != val) __json_destroy(oldv);\n"
  "      __rt_mem_set(vals + i * cb, val);\n"
  "      return obj;\n"
  "    }\n"
  "  }\n"
  "  if (len_ >= cap_) {\n"
  "    new ncap = (cap_ < 4) ? 4 : (cap_ * 2);\n"
  "    new nkeys = __rt_heap_alloc(ncap);\n"
  "    new nvals = __rt_heap_alloc(ncap);\n"
  "    for (new i = 0; i < len_; i++) {\n"
  "      __rt_mem_set(nkeys + i * cb, __rt_mem_get(keys + i * cb));\n"
  "      __rt_mem_set(nvals + i * cb, __rt_mem_get(vals + i * cb));\n"
  "    }\n"
  "    if (keys != 0) __rt_heap_free(keys);\n"
  "    if (vals != 0) __rt_heap_free(vals);\n"
  "    keys = nkeys; vals = nvals; cap_ = ncap;\n"
  "    __rt_mem_set(obj + cb, keys); __rt_mem_set(obj + cb * 2, vals); __rt_mem_set(obj + cb * 4, cap_);\n"
  "  }\n"
  "  __rt_mem_set(keys + len_ * cb, key_str);\n"
  "  __rt_mem_set(vals + len_ * cb, val);\n"
  "  __rt_mem_set(obj + cb * 3, len_ + 1);\n"
  "  return obj;\n"
  "}\n"
  "stock __json_obj_set_cstr(val, key_cstr, obj) {\n"
  "  if (obj == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(obj) != 6) return obj;\n"
  "  new keys = __rt_mem_get(obj + cb);\n"
  "  new vals = __rt_mem_get(obj + cb * 2);\n"
  "  new len_ = __rt_mem_get(obj + cb * 3);\n"
  "  for (new i = 0; i < len_; i++) {\n"
  "    if (__str_eq_cstr(key_cstr, __rt_mem_get(keys + i * cb))) {\n"
  "      new oldv = __rt_mem_get(vals + i * cb);\n"
  "      if (oldv != 0 && oldv != val) __json_destroy(oldv);\n"
  "      __rt_mem_set(vals + i * cb, val);\n"
  "      return obj;\n"
  "    }\n"
  "  }\n"
  "  return __json_obj_set(val, __str_from_cstr(key_cstr), obj);\n"
  "}\n"
  "stock __json_obj_get(key_str, obj) {\n"
  "  if (obj == 0) return __json_null_const();\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(obj) != 6) return __json_null_const();\n"
  "  new keys = __rt_mem_get(obj + cb);\n"
  "  new vals = __rt_mem_get(obj + cb * 2);\n"
  "  new len_ = __rt_mem_get(obj + cb * 3);\n"
  "  for (new i = 0; i < len_; i++) {\n"
  "    if (__str_eq(key_str, __rt_mem_get(keys + i * cb))) return __rt_mem_get(vals + i * cb);\n"
  "  }\n"
  "  return __json_null_const();\n"
  "}\n"
  "stock __json_obj_get_cstr(key_cstr, obj) {\n"
  "  if (obj == 0) return __json_null_const();\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(obj) != 6) return __json_null_const();\n"
  "  new keys = __rt_mem_get(obj + cb);\n"
  "  new vals = __rt_mem_get(obj + cb * 2);\n"
  "  new len_ = __rt_mem_get(obj + cb * 3);\n"
  "  for (new i = 0; i < len_; i++) {\n"
  "    if (__str_eq_cstr(key_cstr, __rt_mem_get(keys + i * cb))) return __rt_mem_get(vals + i * cb);\n"
  "  }\n"
  "  return __json_null_const();\n"
  "}\n"
  "stock __json_len(node) {\n"
  "  if (node == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 5) return __rt_mem_get(node + cb * 2);\n"
  "  if (t == 6) return __rt_mem_get(node + cb * 3);\n"
  "  if (t == 4) { new s = __rt_mem_get(node + cb); return (s == 0) ? 0 : __rt_mem_get(s + cb); }\n"
  "  return 0;\n"
  "}\n"
  "stock __json_type(node) {\n"
  "  if (node == 0) return 0;\n"
  "  return __rt_mem_get(node);\n"
  "}\n"
  "stock __json_to_int(node) {\n"
  "  if (node == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 2 || t == 1) return __rt_mem_get(node + cb);\n"
  "  return 0;\n"
  "}\n"
  "stock __json_to_float(node) {\n"
  "  if (node == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 3) return __rt_mem_get(node + cb);\n"
  "  return 0;\n"
  "}\n"
  "stock __json_to_bool(node) {\n"
  "  if (node == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 0) return 0;\n"
  "  if (t == 1 || t == 2) return (__rt_mem_get(node + cb) != 0) ? 1 : 0;\n"
  "  return 1;\n"
  "}\n"
  "stock __json_to_str(node) {\n"
  "  if (node == 0) return __str_from_cstr(\"\");\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 0) return __str_from_cstr(\"\");\n"
  "  if (t == 4) return __rt_mem_get(node + cb);\n"
  "  return __json_stringify(node);\n"
  "}\n",

  /* Chunk 2: Stringifier (int, float, escaped string, array, object) */
  "stock __json_str_from_buf(buf, blen) {\n"
  "  if (blen <= 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new cap_ = (blen < 8) ? 8 : blen;\n"
  "  new ndata = __rt_heap_alloc(cap_ + 1);\n"
  "  for (new i = 0; i < blen; i++) __rt_mem_set(ndata + i * cb, __rt_mem_get(buf + i * cb));\n"
  "  __rt_mem_set(ndata + blen * cb, 0);\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, ndata); __rt_mem_set(hdr + cb, blen); __rt_mem_set(hdr + cb * 2, cap_);\n"
  "  return hdr;\n"
  "}\n"
  "stock __json_int_to_str(n) {\n"
  "  new cb = cellbits / 8;\n"
  "  if (n == 0) {\n"
  "    new b0 = __rt_heap_alloc(1); __rt_mem_set(b0, '0');\n"
  "    return __json_str_from_buf(b0, 1);\n"
  "  }\n"
  "  if (n == -2147483648) return __str_from_cstr(\"-2147483648\");\n"
  "  new neg = 0;\n"
  "  if (n < 0) { neg = 1; n = -n; }\n"
  "  new tmp = __rt_heap_alloc(16);\n"
  "  new cnt = 0;\n"
  "  while (n > 0) { __rt_mem_set(tmp + cnt * cb, '0' + (n % 10)); n = n / 10; cnt++; }\n"
  "  new out = __rt_heap_alloc(cnt + neg);\n"
  "  new pos = 0;\n"
  "  if (neg) { __rt_mem_set(out, '-'); pos = 1; }\n"
  "  for (new i = cnt - 1; i >= 0; i--) { __rt_mem_set(out + pos * cb, __rt_mem_get(tmp + i * cb)); pos++; }\n"
  "  return __json_str_from_buf(out, pos);\n"
  "}\n"
  "stock __json_float_to_str(bits) {\n"
  "  new cb = cellbits / 8;\n"
  "  new sign = (bits >>> 31) & 1;\n"
  "  new exp_raw = (bits >>> 23) & 255;\n"
  "  new frac = bits & 8388607;\n"
  "  if (exp_raw == 0 && frac == 0) return __str_from_cstr(sign ? \"-0.0\" : \"0.0\");\n"
  "  if (exp_raw == 255) return __str_from_cstr(\"null\");\n"
  "  new exp = exp_raw - 127;\n"
  "  new mant = frac | 8388608;\n"
  "  new ipart = 0;\n"
  "  new fbits = 0;\n"
  "  if (exp >= 23) {\n"
  "    if (exp > 30) return __str_from_cstr(\"0.0\");\n"
  "    ipart = mant << (exp - 23);\n"
  "  } else if (exp >= 0) {\n"
  "    new shift = 23 - exp;\n"
  "    ipart = mant >>> shift;\n"
  "    fbits = (mant & ((1 << shift) - 1)) << (24 - shift);\n"
  "  } else {\n"
  "    new rshift = -exp;\n"
  "    if (rshift < 24) fbits = mant >>> (rshift - 1);\n"
  "  }\n"
  "  new res = sign ? __str_from_cstr(\"-\") : 0;\n"
  "  res = __str_concat(__json_int_to_str(ipart), res);\n"
  "  res = __str_append_cstr(\".\", res);\n"
  "  new fbuf = __rt_heap_alloc(8);\n"
  "  new flen = 0;\n"
  "  new rem = fbits;\n"
  "  for (new d = 0; d < 6; d++) {\n"
  "    rem = rem * 10;\n"
  "    new dig = (rem >>> 24) & 15;\n"
  "    rem = rem & 16777215;\n"
  "    __rt_mem_set(fbuf + flen * cb, '0' + dig);\n"
  "    flen++;\n"
  "  }\n"
  "  while (flen > 1 && __rt_mem_get(fbuf + (flen - 1) * cb) == '0') flen--;\n"
  "  return __str_concat(__json_str_from_buf(fbuf, flen), res);\n"
  "}\n"
  "stock __json_escape_str(s) {\n"
  "  new cb = cellbits / 8;\n"
  "  new slen = (s == 0) ? 0 : __rt_mem_get(s + cb);\n"
  "  new sdata = (s == 0) ? 0 : __rt_mem_get(s);\n"
  "  new buf = __rt_heap_alloc(slen * 2 + 2);\n"
  "  new pos = 0;\n"
  "  __rt_mem_set(buf + pos * cb, '\"'); pos++;\n"
  "  for (new i = 0; i < slen; i++) {\n"
  "    new c = __rt_mem_get(sdata + i * cb);\n"
  "    if (c == '\"' || c == '\\\\') {\n"
  "      __rt_mem_set(buf + pos * cb, '\\\\'); pos++;\n"
  "      __rt_mem_set(buf + pos * cb, c); pos++;\n"
  "    } else if (c == '\\n') {\n"
  "      __rt_mem_set(buf + pos * cb, '\\\\'); pos++;\n"
  "      __rt_mem_set(buf + pos * cb, 'n'); pos++;\n"
  "    } else if (c == '\\r') {\n"
  "      __rt_mem_set(buf + pos * cb, '\\\\'); pos++;\n"
  "      __rt_mem_set(buf + pos * cb, 'r'); pos++;\n"
  "    } else if (c == '\\t') {\n"
  "      __rt_mem_set(buf + pos * cb, '\\\\'); pos++;\n"
  "      __rt_mem_set(buf + pos * cb, 't'); pos++;\n"
  "    } else {\n"
  "      __rt_mem_set(buf + pos * cb, c); pos++;\n"
  "    }\n"
  "  }\n"
  "  __rt_mem_set(buf + pos * cb, '\"'); pos++;\n"
  "  return __json_str_from_buf(buf, pos);\n"
  "}\n"
  "stock __json_stringify(node) {\n"
  "  if (node == 0) return __str_from_cstr(\"null\");\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 0) return __str_from_cstr(\"null\");\n"
  "  if (t == 1) return __str_from_cstr(__rt_mem_get(node + cb) ? \"true\" : \"false\");\n"
  "  if (t == 2) return __json_int_to_str(__rt_mem_get(node + cb));\n"
  "  if (t == 3) return __json_float_to_str(__rt_mem_get(node + cb));\n"
  "  if (t == 4) return __json_escape_str(__rt_mem_get(node + cb));\n"
  "  if (t == 5) {\n"
  "    new __jd = __rt_mem_get(node + cb);\n"
  "    new len_ = __rt_mem_get(node + cb * 2);\n"
  "    new res = __str_from_cstr(\"[\");\n"
  "    for (new i = 0; i < len_; i++) {\n"
  "      if (i > 0) res = __str_append_cstr(\",\", res);\n"
  "      res = __str_concat(__json_stringify(__rt_mem_get(__jd + i * cb)), res);\n"
  "    }\n"
  "    return __str_append_cstr(\"]\", res);\n"
  "  }\n"
  "  if (t == 6) {\n"
  "    new keys = __rt_mem_get(node + cb);\n"
  "    new vals = __rt_mem_get(node + cb * 2);\n"
  "    new len_ = __rt_mem_get(node + cb * 3);\n"
  "    new res = __str_from_cstr(\"{\");\n"
  "    for (new i = 0; i < len_; i++) {\n"
  "      if (i > 0) res = __str_append_cstr(\",\", res);\n"
  "      res = __str_concat(__json_escape_str(__rt_mem_get(keys + i * cb)), res);\n"
  "      res = __str_append_cstr(\":\", res);\n"
  "      res = __str_concat(__json_stringify(__rt_mem_get(vals + i * cb)), res);\n"
  "    }\n"
  "    return __str_append_cstr(\"}\", res);\n"
  "  }\n"
  "  return __str_from_cstr(\"null\");\n"
  "}\n",

  /* Chunk 3: JSON Parser (json_parse) */
  "stock __json_p_peek(st) {\n"
  "  new cb = cellbits / 8;\n"
  "  new cs = __rt_mem_get(st);\n"
  "  new pos = __rt_mem_get(st + cb);\n"
  "  return __rt_mem_get(cs + pos * cb);\n"
  "}\n"
  "stock __json_p_next(st) {\n"
  "  new cb = cellbits / 8;\n"
  "  new cs = __rt_mem_get(st);\n"
  "  new pos = __rt_mem_get(st + cb);\n"
  "  new c = __rt_mem_get(cs + pos * cb);\n"
  "  if (c != 0) __rt_mem_set(st + cb, pos + 1);\n"
  "  return c;\n"
  "}\n"
  "stock __json_p_ws(st) {\n"
  "  new c = __json_p_peek(st);\n"
  "  while (c == ' ' || c == '\\t' || c == '\\r' || c == '\\n') {\n"
  "    __json_p_next(st);\n"
  "    c = __json_p_peek(st);\n"
  "  }\n"
  "}\n"
  "stock __json_p_str(st) {\n"
  "  new cb = cellbits / 8;\n"
  "  __json_p_next(st);\n"
  "  new cap_ = 32;\n"
  "  new buf = __rt_heap_alloc(cap_);\n"
  "  new len_ = 0;\n"
  "  for (;;) {\n"
  "    new c = __json_p_next(st);\n"
  "    if (c == 0 || c == '\"') break;\n"
  "    if (c == '\\\\') {\n"
  "      new e = __json_p_next(st);\n"
  "      if (e == 'n') c = '\\n';\n"
  "      else if (e == 'r') c = '\\r';\n"
  "      else if (e == 't') c = '\\t';\n"
  "      else c = e;\n"
  "    }\n"
  "    if (len_ >= cap_) {\n"
  "      new ncap = cap_ * 2;\n"
  "      new nb = __rt_heap_alloc(ncap);\n"
  "      for (new i = 0; i < len_; i++) __rt_mem_set(nb + i * cb, __rt_mem_get(buf + i * cb));\n"
  "      buf = nb; cap_ = ncap;\n"
  "    }\n"
  "    __rt_mem_set(buf + len_ * cb, c); len_++;\n"
  "  }\n"
  "  return __json_str_from_buf(buf, len_);\n"
  "}\n"
  "stock __json_make_float(neg, ipart, fnum, fden) {\n"
  "  if (ipart == 0 && fnum == 0) return neg ? -2147483648 : 0;\n"
  "  new bits = 0;\n"
  "  new exp = 127;\n"
  "  if (ipart > 0) {\n"
  "    new msb = 0;\n"
  "    new t = ipart;\n"
  "    while (t > 1) { t = t >>> 1; msb++; }\n"
  "    exp = 127 + msb;\n"
  "    new shift = 23 - msb;\n"
  "    new mant = (shift >= 0) ? (ipart << shift) : (ipart >>> (-shift));\n"
  "    new rem = fnum;\n"
  "    for (new b = shift - 1; b >= 0; b--) {\n"
  "      rem = rem * 2;\n"
  "      if (rem >= fden) { rem -= fden; mant = mant | (1 << b); }\n"
  "    }\n"
  "    bits = (neg << 31) | ((exp & 255) << 23) | (mant & 8388607);\n"
  "  } else {\n"
  "    new rem = fnum;\n"
  "    new e = 0;\n"
  "    while (rem < fden && e < 126) { rem = rem * 2; e++; }\n"
  "    rem -= fden;\n"
  "    exp = 127 - e;\n"
  "    new mant = 0;\n"
  "    for (new b = 22; b >= 0; b--) {\n"
  "      rem = rem * 2;\n"
  "      if (rem >= fden) { rem -= fden; mant = mant | (1 << b); }\n"
  "    }\n"
  "    bits = (neg << 31) | ((exp & 255) << 23) | (mant & 8388607);\n"
  "  }\n"
  "  return bits;\n"
  "}\n"
  "stock __json_p_num(st) {\n"
  "  new neg = 0;\n"
  "  if (__json_p_peek(st) == '-') { neg = 1; __json_p_next(st); }\n"
  "  new ipart = 0;\n"
  "  new c = __json_p_peek(st);\n"
  "  while (c >= '0' && c <= '9') {\n"
  "    ipart = ipart * 10 + (c - '0');\n"
  "    __json_p_next(st);\n"
  "    c = __json_p_peek(st);\n"
  "  }\n"
  "  if (c == '.') {\n"
  "    __json_p_next(st);\n"
  "    new fnum = 0, fden = 1;\n"
  "    c = __json_p_peek(st);\n"
  "    while (c >= '0' && c <= '9') {\n"
  "      if (fden < 1000000) { fnum = fnum * 10 + (c - '0'); fden = fden * 10; }\n"
  "      __json_p_next(st);\n"
  "      c = __json_p_peek(st);\n"
  "    }\n"
  "    return __json_float(__json_make_float(neg, ipart, fnum, fden));\n"
  "  }\n"
  "  return __json_int(neg ? -ipart : ipart);\n"
  "}\n"
  "stock __json_p_val(st) {\n"
  "  __json_p_ws(st);\n"
  "  new c = __json_p_peek(st);\n"
  "  if (c == '\"') return __json_str(__json_p_str(st));\n"
  "  if (c == '{') {\n"
  "    __json_p_next(st);\n"
  "    new obj = __json_obj_new();\n"
  "    __json_p_ws(st);\n"
  "    if (__json_p_peek(st) == '}') { __json_p_next(st); return obj; }\n"
  "    for (;;) {\n"
  "      __json_p_ws(st);\n"
  "      if (__json_p_peek(st) != '\"') break;\n"
  "      new k = __json_p_str(st);\n"
  "      __json_p_ws(st);\n"
  "      if (__json_p_peek(st) == ':') __json_p_next(st);\n"
  "      new v = __json_p_val(st);\n"
  "      __json_obj_set(v, k, obj);\n"
  "      __json_p_ws(st);\n"
  "      if (__json_p_peek(st) == ',') { __json_p_next(st); continue; }\n"
  "      if (__json_p_peek(st) == '}') { __json_p_next(st); break; }\n"
  "      break;\n"
  "    }\n"
  "    return obj;\n"
  "  }\n"
  "  if (c == '[') {\n"
  "    __json_p_next(st);\n"
  "    new arr = __json_arr_new();\n"
  "    __json_p_ws(st);\n"
  "    if (__json_p_peek(st) == ']') { __json_p_next(st); return arr; }\n"
  "    for (;;) {\n"
  "      new v = __json_p_val(st);\n"
  "      __json_arr_push(v, arr);\n"
  "      __json_p_ws(st);\n"
  "      if (__json_p_peek(st) == ',') { __json_p_next(st); continue; }\n"
  "      if (__json_p_peek(st) == ']') { __json_p_next(st); break; }\n"
  "      break;\n"
  "    }\n"
  "    return arr;\n"
  "  }\n"
  "  if (c == 't') { __json_p_next(st); __json_p_next(st); __json_p_next(st); __json_p_next(st); return __json_bool(1); }\n"
  "  if (c == 'f') { __json_p_next(st); __json_p_next(st); __json_p_next(st); __json_p_next(st); __json_p_next(st); return __json_bool(0); }\n"
  "  if (c == 'n') { __json_p_next(st); __json_p_next(st); __json_p_next(st); __json_p_next(st); return __json_null(); }\n"
  "  if (c == '-' || (c >= '0' && c <= '9')) return __json_p_num(st);\n"
  "  return __json_null();\n"
  "}\n"
  "stock __json_parse_cstr(cstr) {\n"
  "  if (cstr == 0) return __json_null();\n"
  "  new cb = cellbits / 8;\n"
  "  new st = __rt_heap_alloc(2);\n"
  "  __rt_mem_set(st, cstr);\n"
  "  __rt_mem_set(st + cb, 0);\n"
  "  return __json_p_val(st);\n"
  "}\n"
  "stock __json_parse(s) {\n"
  "  if (s == 0) return __json_null();\n"
  "  return __json_parse_cstr(__str_cstr(s));\n"
  "}\n"
  "stock __env_make_val(buf, vlen, quoted) {\n"
  "  if (quoted != 0 || vlen == 0) return __json_str(__json_str_from_buf(buf, vlen));\n"
  "  new cb = cellbits / 8;\n"
  "  if (vlen == 4 && __rt_mem_get(buf) == 't' && __rt_mem_get(buf + cb) == 'r' && __rt_mem_get(buf + cb * 2) == 'u' && __rt_mem_get(buf + cb * 3) == 'e') return __json_bool(1);\n"
  "  if (vlen == 5 && __rt_mem_get(buf) == 'f' && __rt_mem_get(buf + cb) == 'a' && __rt_mem_get(buf + cb * 2) == 'l' && __rt_mem_get(buf + cb * 3) == 's' && __rt_mem_get(buf + cb * 4) == 'e') return __json_bool(0);\n"
  "  if (vlen == 4 && __rt_mem_get(buf) == 'n' && __rt_mem_get(buf + cb) == 'u' && __rt_mem_get(buf + cb * 2) == 'l' && __rt_mem_get(buf + cb * 3) == 'l') return __json_null();\n"
  "  new i = 0, neg = 0, has_dot = 0, has_dig = 0, has_fdig = 0, ok = 1;\n"
  "  new ipart = 0, fnum = 0, fden = 1;\n"
  "  if (__rt_mem_get(buf) == '-') { neg = 1; i = 1; }\n"
  "  for (; i < vlen; i++) {\n"
  "    new ch = __rt_mem_get(buf + i * cb);\n"
  "    if (ch >= '0' && ch <= '9') {\n"
  "      if (!has_dot) { has_dig = 1; ipart = ipart * 10 + (ch - '0'); }\n"
  "      else { has_fdig = 1; if (fden < 1000000) { fnum = fnum * 10 + (ch - '0'); fden = fden * 10; } }\n"
  "    } else if (ch == '.' && !has_dot && has_dig) {\n"
  "      has_dot = 1;\n"
  "    } else {\n"
  "      ok = 0; break;\n"
  "    }\n"
  "  }\n"
  "  if (ok && has_dig && (!has_dot || has_fdig)) {\n"
  "    if (has_dot) return __json_float(__json_make_float(neg, ipart, fnum, fden));\n"
  "    return __json_int(neg ? -ipart : ipart);\n"
  "  }\n"
  "  return __json_str(__json_str_from_buf(buf, vlen));\n"
  "}\n"
  "stock __env_parse_cstr(cs) {\n"
  "  new cb = cellbits / 8;\n"
  "  new obj = __json_obj_new();\n"
  "  if (cs == 0) return obj;\n"
  "  new buf = __rt_heap_alloc(512);\n"
  "  new p = 0;\n"
  "  for (;;) {\n"
  "    new c = __rt_mem_get(cs + p * cb);\n"
  "    while (c == ' ' || c == '\\t' || c == '\\r' || c == '\\n') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "    if (c == 0) break;\n"
  "    if (c == '#') {\n"
  "      while (c != 0 && c != '\\n') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "      continue;\n"
  "    }\n"
  "    if (c == 'e' && __rt_mem_get(cs + (p + 1) * cb) == 'x' && __rt_mem_get(cs + (p + 2) * cb) == 'p' && __rt_mem_get(cs + (p + 3) * cb) == 'o' && __rt_mem_get(cs + (p + 4) * cb) == 'r' && __rt_mem_get(cs + (p + 5) * cb) == 't' && (__rt_mem_get(cs + (p + 6) * cb) == ' ' || __rt_mem_get(cs + (p + 6) * cb) == '\\t')) {\n"
  "      p += 7;\n"
  "      c = __rt_mem_get(cs + p * cb);\n"
  "      while (c == ' ' || c == '\\t') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "    }\n"
  "    new klen = 0;\n"
  "    while (c != 0 && c != '=' && c != '\\n' && c != '\\r') {\n"
  "      if (klen < 511) { __rt_mem_set(buf + klen * cb, c); klen++; }\n"
  "      p++; c = __rt_mem_get(cs + p * cb);\n"
  "    }\n"
  "    while (klen > 0 && (__rt_mem_get(buf + (klen - 1) * cb) == ' ' || __rt_mem_get(buf + (klen - 1) * cb) == '\\t')) klen--;\n"
  "    if (c != '=' || klen == 0) {\n"
  "      while (c != 0 && c != '\\n') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "      continue;\n"
  "    }\n"
  "    new kstr = __json_str_from_buf(buf, klen);\n"
  "    p++; c = __rt_mem_get(cs + p * cb);\n"
  "    while (c == ' ' || c == '\\t') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "    new vlen = 0, quoted = 0;\n"
  "    if (c == '\"' || c == '\\'') {\n"
  "      new q = c; quoted = 1; p++; c = __rt_mem_get(cs + p * cb);\n"
  "      while (c != 0 && c != q) {\n"
  "        if (q == '\"' && c == '\\\\') {\n"
  "          p++; c = __rt_mem_get(cs + p * cb);\n"
  "          if (c == 'n') c = '\\n'; else if (c == 'r') c = '\\r'; else if (c == 't') c = '\\t';\n"
  "        }\n"
  "        if (vlen < 511) { __rt_mem_set(buf + vlen * cb, c); vlen++; }\n"
  "        p++; c = __rt_mem_get(cs + p * cb);\n"
  "      }\n"
  "      if (c == q) { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "      while (c != 0 && c != '\\n') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "    } else {\n"
  "      while (c != 0 && c != '\\n' && c != '\\r') {\n"
  "        if (c == '#' && vlen > 0 && (__rt_mem_get(buf + (vlen - 1) * cb) == ' ' || __rt_mem_get(buf + (vlen - 1) * cb) == '\\t')) {\n"
  "          while (c != 0 && c != '\\n') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "          break;\n"
  "        }\n"
  "        if (vlen < 511) { __rt_mem_set(buf + vlen * cb, c); vlen++; }\n"
  "        p++; c = __rt_mem_get(cs + p * cb);\n"
  "      }\n"
  "      while (vlen > 0 && (__rt_mem_get(buf + (vlen - 1) * cb) == ' ' || __rt_mem_get(buf + (vlen - 1) * cb) == '\\t')) vlen--;\n"
  "    }\n"
  "    __json_obj_set(__env_make_val(buf, vlen, quoted), kstr, obj);\n"
  "  }\n"
  "  return obj;\n"
  "}\n"
  "stock __file_parse_auto(s) {\n"
  "  if (s == 0) return __json_obj_new();\n"
  "  new cs = __str_cstr(s);\n"
  "  new cb = cellbits / 8;\n"
  "  new p = 0;\n"
  "  new c = __rt_mem_get(cs);\n"
  "  while (c == ' ' || c == '\\t' || c == '\\r' || c == '\\n') { p++; c = __rt_mem_get(cs + p * cb); }\n"
  "  if (c == 0) return __json_obj_new();\n"
  "  if (c == '{' || c == '[') return __json_parse_cstr(cs);\n"
  "  new q = p, has_eq = 0, first_c = c;\n"
  "  for (;;) {\n"
  "    new ch = __rt_mem_get(cs + q * cb);\n"
  "    while (ch == ' ' || ch == '\\t' || ch == '\\r' || ch == '\\n') { q++; ch = __rt_mem_get(cs + q * cb); }\n"
  "    if (ch == 0) break;\n"
  "    if (ch == '#') { while (ch != 0 && ch != '\\n') { q++; ch = __rt_mem_get(cs + q * cb); } continue; }\n"
  "    while (ch != 0 && ch != '\\n' && ch != '\\r') {\n"
  "      if (ch == '=') { has_eq = 1; break; }\n"
  "      q++; ch = __rt_mem_get(cs + q * cb);\n"
  "    }\n"
  "    if (has_eq) break;\n"
  "  }\n"
  "  if (has_eq) return __env_parse_cstr(cs);\n"
  "  if (first_c == '#') return __json_obj_new();\n"
  "  return __json_parse_cstr(cs);\n"
  "}\n",

  /* Chunk 4: deterministic destroy and deep clone */
  "stock __json_destroy(node) {\n"
  "  if (node == 0) return;\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 4) {\n"
  "    __str_free(__rt_mem_get(node + cb));\n"
  "  } else if (t == 5) {\n"
  "    new __jd = __rt_mem_get(node + cb);\n"
  "    new len_ = __rt_mem_get(node + cb * 2);\n"
  "    for (new i = 0; i < len_; i++) __json_destroy(__rt_mem_get(__jd + i * cb));\n"
  "    if (__jd != 0) __rt_heap_free(__jd);\n"
  "  } else if (t == 6) {\n"
  "    new keys = __rt_mem_get(node + cb);\n"
  "    new vals = __rt_mem_get(node + cb * 2);\n"
  "    new len_ = __rt_mem_get(node + cb * 3);\n"
  "    for (new i = 0; i < len_; i++) {\n"
  "      __str_free(__rt_mem_get(keys + i * cb));\n"
  "      __json_destroy(__rt_mem_get(vals + i * cb));\n"
  "    }\n"
  "    if (keys != 0) __rt_heap_free(keys);\n"
  "    if (vals != 0) __rt_heap_free(vals);\n"
  "  }\n"
  "  __rt_heap_free(node);\n"
  "}\n"
  "stock __json_clone(node) {\n"
  "  if (node == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_mem_get(node);\n"
  "  if (t == 4) return __json_str(__str_clone(__rt_mem_get(node + cb)));\n"
  "  if (t == 5) {\n"
  "    new a = __json_arr_new();\n"
  "    new __jd = __rt_mem_get(node + cb);\n"
  "    new len_ = __rt_mem_get(node + cb * 2);\n"
  "    for (new i = 0; i < len_; i++) __json_arr_push(__json_clone(__rt_mem_get(__jd + i * cb)), a);\n"
  "    return a;\n"
  "  }\n"
  "  if (t == 6) {\n"
  "    new o = __json_obj_new();\n"
  "    new keys = __rt_mem_get(node + cb);\n"
  "    new vals = __rt_mem_get(node + cb * 2);\n"
  "    new len_ = __rt_mem_get(node + cb * 3);\n"
  "    for (new i = 0; i < len_; i++) {\n"
  "      __json_obj_set(__json_clone(__rt_mem_get(vals + i * cb)), __str_clone(__rt_mem_get(keys + i * cb)), o);\n"
  "    }\n"
  "    return o;\n"
  "  }\n"
  "  new n = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(n, t);\n"
  "  __rt_mem_set(n + cb, __rt_mem_get(node + cb));\n"
  "  __rt_mem_set(n + cb * 2, 0);\n"
  "  return n;\n"
  "}\n",
  NULL
};

static const char file_runtime_src[] =
  "native __rt_fopen(const name[], mode = 0) = fopen;\n"
  "native __rt_fclose(handle) = fclose;\n"
  "native __rt_fwrite(handle, const string[]) = fwrite;\n"
  "native __rt_fread(handle, string[], size = sizeof string, bool:pack = false) = fread;\n"
  "stock __file_read(const path[]) {\n"
  "  new f = __rt_fopen(path, 0);\n"
  "  if (f == 0) return __str_from_cstr(\"\");\n"
  "  new cb = cellbits / 8;\n"
  "  new cap_ = 256;\n"
  "  new len_ = 0;\n"
  "  new adata = __rt_heap_alloc(cap_ + 1);\n"
  "  __rt_mem_set(adata, 0);\n"
  "  new buf[256];\n"
  "  while (__rt_fread(f, buf, sizeof(buf), false) > 0) {\n"
  "    new blen = 0;\n"
  "    while (buf[blen] != 0) blen++;\n"
  "    if (blen == 0) continue;\n"
  "    if (len_ + blen > cap_) {\n"
  "      new ncap = cap_ * 2;\n"
  "      while (ncap < len_ + blen) ncap *= 2;\n"
  "      new ndata = __rt_heap_alloc(ncap + 1);\n"
  "      for (new i = 0; i < len_; i++) __rt_mem_set(ndata + i * cb, __rt_mem_get(adata + i * cb));\n"
  "      __rt_heap_free(adata);\n"
  "      adata = ndata;\n"
  "      cap_ = ncap;\n"
  "    }\n"
  "    for (new j = 0; j < blen; j++) __rt_mem_set(adata + (len_ + j) * cb, buf[j]);\n"
  "    len_ += blen;\n"
  "    __rt_mem_set(adata + len_ * cb, 0);\n"
  "  }\n"
  "  __rt_fclose(f);\n"
  "  if (len_ == 0) {\n"
  "    __rt_heap_free(adata);\n"
  "    return 0;\n"
  "  }\n"
  "  new hdr = __rt_heap_alloc(3);\n"
  "  __rt_mem_set(hdr, adata);\n"
  "  __rt_mem_set(hdr + cb, len_);\n"
  "  __rt_mem_set(hdr + cb * 2, cap_);\n"
  "  return hdr;\n"
  "}\n"
  "stock __file_write(const content[], const path[]) {\n"
  "  new f = __rt_fopen(path, 1);\n"
  "  if (f == 0) return 0;\n"
  "  __rt_fwrite(f, content);\n"
  "  __rt_fclose(f);\n"
  "  return 1;\n"
  "}\n";

static const char *slice_rt_pos = NULL;
static int json_rt_chunk_idx = -1;
static const char async_runtime_src_vm[] =
  "native __vm_async_spawn(addr, {Float,_}:...);\n"
  "native __vm_task_new();\n"
  "native __vm_task_resolved(val);\n"
  "native __vm_task_resolve(t, val);\n"
  "native __vm_task_reject(t, err_str);\n"
  "native __vm_task_await(t);\n"
  "native __vm_task_delay(ms);\n"
  "native __vm_task_is_done(t);\n"
  "native __vm_task_is_ok(t);\n"
  "native __vm_task_error(t);\n"
  "native __vm_file_read_async(const path[]);\n"
  "native __vm_file_write_async(const content[], const path[]);\n";

static const char async_runtime_src_compat[] =
  "stock __vm_task_new() {\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(t, 0); __rt_mem_set(t + cb, 0); __rt_mem_set(t + cb * 2, 0); __rt_mem_set(t + cb * 3, 0);\n"
  "  return t;\n"
  "}\n"
  "stock __vm_task_resolved(val) {\n"
  "  new cb = cellbits / 8;\n"
  "  new t = __rt_heap_alloc(4);\n"
  "  __rt_mem_set(t, 1); __rt_mem_set(t + cb, val); __rt_mem_set(t + cb * 2, 0); __rt_mem_set(t + cb * 3, 0);\n"
  "  return t;\n"
  "}\n"
  "stock __vm_task_resolve(t, val) {\n"
  "  if (t == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(t) != 0) return 0;\n"
  "  __rt_mem_set(t, 1); __rt_mem_set(t + cb, val);\n"
  "  return 1;\n"
  "}\n"
  "stock __vm_task_reject(t, err_str) {\n"
  "  if (t == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(t) != 0) return 0;\n"
  "  __rt_mem_set(t, 2); __rt_mem_set(t + cb * 2, err_str);\n"
  "  return 1;\n"
  "}\n"
  "stock __vm_task_await(t) {\n"
  "  if (t == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  if (__rt_mem_get(t) == 1) return __rt_mem_get(t + cb);\n"
  "  return 0;\n"
  "}\n"
  "stock __vm_task_delay(ms) {\n"
  "  #pragma unused ms\n"
  "  return __vm_task_resolved(0);\n"
  "}\n"
  "stock __vm_task_is_done(t) {\n"
  "  if (t == 0) return 0;\n"
  "  return (__rt_mem_get(t) != 0) ? 1 : 0;\n"
  "}\n"
  "stock __vm_task_is_ok(t) {\n"
  "  if (t == 0) return 0;\n"
  "  return (__rt_mem_get(t) == 1) ? 1 : 0;\n"
  "}\n"
  "stock __vm_task_error(t) {\n"
  "  if (t == 0) return 0;\n"
  "  new cb = cellbits / 8;\n"
  "  return __rt_mem_get(t + cb * 2);\n"
  "}\n"
  "stock __vm_file_read_async(const path[]) {\n"
  "  return __vm_task_resolved(__file_read(path));\n"
  "}\n"
  "stock __vm_file_write_async(const content[], const path[]) {\n"
  "  return __vm_task_resolved(__file_write(content, path));\n"
  "}\n";
static int file_rt_pending = FALSE;
static int async_rt_pending = FALSE;
static int slice_rt_sentinel = 0;

SC_FUNC int is_slice_runtime_file(void *f)
{
  return f == (void *)&slice_rt_sentinel;
}

static int slice_rt_eof(void)
{
  const char **jchunks = pc_vm_native ? json_runtime_chunks_vm : json_runtime_chunks_compat;
  if (slice_rt_pos != NULL && *slice_rt_pos != '\0')
    return FALSE;
  if (sc_need_json_rt && json_rt_chunk_idx >= 0 && jchunks[json_rt_chunk_idx] != NULL)
    return FALSE;
  if (file_rt_pending)
    return FALSE;
  if (async_rt_pending)
    return FALSE;
  return TRUE;
}

SC_FUNC char *read_slice_runtime_line(unsigned char *line, int num)
{
  const char **jchunks = pc_vm_native ? json_runtime_chunks_vm : json_runtime_chunks_compat;
  int i = 0;
  while (slice_rt_pos == NULL || *slice_rt_pos == '\0') {
    if (sc_need_json_rt && json_rt_chunk_idx >= 0 && jchunks[json_rt_chunk_idx] != NULL) {
      slice_rt_pos = jchunks[json_rt_chunk_idx++];
    } else if (file_rt_pending) {
      file_rt_pending = FALSE;
      slice_rt_pos = file_runtime_src;
    } else if (async_rt_pending) {
      async_rt_pending = FALSE;
      slice_rt_pos = pc_vm_native ? async_runtime_src_vm : async_runtime_src_compat;
    } else {
      return NULL;
    }
  }
  while (i < num - 1 && *slice_rt_pos != '\0') {
    char c = *slice_rt_pos++;
    line[i++] = (unsigned char)c;
    if (c == '\n')
      break;
  }
  line[i] = '\0';
  return (char *)line;
}

SC_FUNC int plunge_slice_runtime(void)
{
  char *name = (char *)malloc(20);
  if (name == NULL)
    error(103);
  strcpy(name, "<slice_runtime>");
  PUSHSTK_P(inpf);
  PUSHSTK_P(inpfname);
  PUSHSTK_P(curlibrary);
  PUSHSTK_I(iflevel);
  assert(!SKIPPING);
  assert(skiplevel==iflevel);
  PUSHSTK_I(sc_is_utf8);
  PUSHSTK_I(icomment);
  PUSHSTK_I(fcurrent);
  PUSHSTK_I(fline);
  inpfname = name;
  inpf = (FILE *)&slice_rt_sentinel;
  slice_rt_pos = pc_vm_native ? slice_runtime_src_vm : slice_runtime_src_compat;
  json_rt_chunk_idx = sc_need_json_rt ? 0 : -1;
  file_rt_pending = sc_need_file_rt ? TRUE : FALSE;
  async_rt_pending = sc_need_async_rt ? TRUE : FALSE;
  fline = 0;
  fcurrent = -2;
  icomment = 0;
  insert_dbgfile(inpfname);
  setfiledirect(inpfname);
  setfileconst(inpfname);
  listline = -1;
  sc_is_utf8 = FALSE;
  return TRUE;
}
SC_FUNC int plungefile(char *name,int try_currentpath,int try_includepaths)
{
  char dirsep=
    #if DIRSEP_CHAR!='\\'
      /* use Windows directory separators in compatibility mode and
       * native separators otherwise */
      pc_compat ? '\\' : DIRSEP_CHAR;
    #else
      DIRSEP_CHAR;
    #endif
  int result=FALSE;

  if (try_currentpath) {
    result=plungequalifiedfile(name);
    if (!result) {
      /* failed to open the file in the active directory, try to open the file
       * in the same directory as the current file --but first check whether
       * there is a (relative) path for the current file
       */
      char *ptr;
      if ((ptr=strrchr(inpfname,dirsep))!=0) {
        int len=(int)(ptr-inpfname)+1;
        if (len+strlen(name)<_MAX_PATH) {
          char path[_MAX_PATH];
          strlcpy(path,inpfname,len+1);
          strlcat(path,name,sizeof path);
          result=plungequalifiedfile(path);
        } /* if */
      } /* if */
    } /* if */
  } /* if */

  if (try_includepaths && name[0]!=dirsep) {
    int i;
    char *ptr;
    for (i=0; !result && (ptr=get_path(i))!=NULL; i++) {
      char path[_MAX_PATH];
      strlcpy(path,ptr,sizeof path);
      strlcat(path,name,sizeof path);
      result=plungequalifiedfile(path);
    } /* while */
  } /* if */
  return result;
}

static void check_empty(const unsigned char *lptr)
{
  /* verifies that the string contains only whitespace */
  while (*lptr<=' ' && *lptr!='\0')
    lptr++;
  if (*lptr!='\0')
    error(38);          /* extra characters on line */
}

/*  doinclude
 *
 *  Gets the name of an include file, pushes the old file on the stack and
 *  sets some options. This routine doesn't use lex(), since lex() doesn't
 *  recognize file names (and directories).
 *
 *  Global references: inpf     (altered)
 *                     inpfname (altered)
 *                     fline    (altered)
 *                     lptr     (altered)
 */
static void doinclude(int silent)
{
  char name[_MAX_PATH];
  char symname[sNAMEMAX];
  char *ptr;
  char c;
  int i, result;
  int included=FALSE;

  while (*lptr<=' ' && *lptr!='\0')         /* skip leading whitespace */
    lptr++;
  if (*lptr=='<' || *lptr=='\"'){
    c=(char)((*lptr=='\"') ? '\"' : '>');   /* termination character */
    lptr++;
    while (*lptr<=' ' && *lptr!='\0')       /* skip whitespace after quote */
      lptr++;
  } else {
    c='\0';
  } /* if */

  i=0;
  while (*lptr!=c && *lptr!='\0' && i<sizeof name - 1)  /* find the end of the string */
    name[i++]=*lptr++;
  while (i>0 && name[i-1]<=' ')
    i--;                        /* strip trailing whitespace */
  assert(i>=0 && i<sizeof name);
  name[i]='\0';                 /* zero-terminate the string */

  if (*lptr!=c) {               /* verify correct string termination */
    error(37);                  /* invalid string */
    return;
  } /* if */
  if (c!='\0')
    check_empty(lptr+1);        /* verify that the rest of the line is whitespace */

  if (pc_compat) {
    /* create a symbol from the name of the include file; this allows the system
     * to test for multiple inclusions
     */
    char dirsep=
      #if DIRSEP_CHAR!='\\'
        '\\';
      #else
        DIRSEP_CHAR;
      #endif
    strcpy(symname,"_inc_");
    if ((ptr=strrchr(name,dirsep))!=NULL)
      strlcat(symname,ptr+1,sizeof symname);
    else
      strlcat(symname,name,sizeof symname);
    included=find_symbol(&glbtab,symname,fcurrent,-1,NULL)!=NULL;
  } /* if */

  if (!included) {
    /* constant is not present, so this file has not been included yet */

    /* Include files between "..." or without quotes are read from the current
     * directory, or from a list of "include directories". Include files
     * between <...> are only read from the list of include directories.
     */
    result=plungefile(name,(c!='>'),TRUE);
    if (result && pc_compat)
      add_constant(symname,1,sGLOBAL,0);
    else if (!result && !silent)
      error(100,name);          /* cannot read from ... (fatal error) */
  } /* if */
}

/*  readline
 *
 *  Reads in a new line from the input file pointed to by "inpf". readline()
 *  concatenates lines that end with a \ with the next line. If no more data
 *  can be read from the file, readline() attempts to pop off the previous file
 *  from the stack. If that fails too, it sets "freading" to 0.
 *
 *  Global references: inpf,fline,inpfname,freading,icomment (altered)
 */
static void readline(unsigned char *line)
{
  int i,num,cont;
  unsigned char *ptr;

  if (lptr==term_expr)
    return;
  num=sLINEMAX;
  cont=FALSE;
  do {
    if (inpf==NULL || (is_slice_runtime_file(inpf) ? slice_rt_eof() : pc_eofsrc(inpf))) {
      if (cont)
        error(49);        /* invalid line continuation */
      if (inpf!=NULL && inpf!=inpf_org && !is_slice_runtime_file(inpf))
        pc_closesrc(inpf);
      i=POPSTK_I();
      if (i==-1) {        /* All's done; popstk() returns "stack is empty" */
        freading=FALSE;
        *line='\0';
        /* when there is nothing more to read, the #if/#else stack should
         * be empty and we should not be in a comment
         */
        assert(iflevel>=0);
        if (iflevel>0)
          error(1,"#endif","-end of file-");
        else if (icomment!=0)
          error(1,"*/","-end of file-");
        return;
      } /* if */
      fline=i;
      fcurrent=(short)POPSTK_I();
      icomment=(short)POPSTK_I();
      sc_is_utf8=(short)POPSTK_I();
      iflevel=(short)POPSTK_I();
      skiplevel=iflevel;        /* this condition held before including the file */
      assert(!SKIPPING);        /* idem ditto */
      curlibrary=(constvalue *)POPSTK_P();
      free(inpfname);           /* return memory allocated for the include file name */
      inpfname=(char *)POPSTK_P();
      inpf=(FILE *)POPSTK_P();
      insert_dbgfile(inpfname);
      setfiledirect(inpfname);
      listline=-1;              /* force a #line directive when changing the file */
    } /* if */

    if ((is_slice_runtime_file(inpf) ? read_slice_runtime_line(line,num) : pc_readsrc(inpf,line,num))==NULL) {
      *line='\0';     /* delete line */
      cont=FALSE;
    } else {
      /* check whether to erase leading spaces */
      if (cont) {
        unsigned char *ptr=line;
        while (*ptr<=' ' && *ptr!='\0')
          ptr++;
        if (ptr!=line)
          memmove(line,ptr,strlen((char*)ptr)+1);
      } /* if */
      cont=FALSE;
      /* check whether a full line was read */
      if (strchr((char*)line,'\n')==NULL && !(is_slice_runtime_file(inpf) ? slice_rt_eof() : pc_eofsrc(inpf)))
        error(75);      /* line too long */
      /* check if the next line must be concatenated to this line */
      if ((ptr=(unsigned char*)strchr((char*)line,'\n'))==NULL)
        ptr=(unsigned char*)strchr((char*)line,'\r');
      if (ptr!=NULL && ptr>line) {
        assert(*(ptr+1)=='\0'); /* '\n' or '\r' should be last in the string */
        while (ptr>line && *ptr<=' ')
          ptr--;        /* skip trailing whitespace */
        if (*ptr=='\\') {
          cont=TRUE;
          /* set '\a' at the position of '\\' to make it possible to check
           * for a line continuation in a single line comment (error 49)
           */
          *ptr++='\a';
          *ptr='\0';    /* erase '\n' (and any trailing whitespace) */
        } /* if */
      } /* if */
      num-=strlen((char*)line);
      line+=strlen((char*)line);
    } /* if */
    fline+=1;
    setlineconst(fline);
  } while (num>=0 && cont);
}

/*  stripcom
 *
 *  Replaces all comments from the line by space characters. It updates
 *  a global variable ("icomment") for multiline comments.
 *
 *  This routine also supports the C++ extension for single line comments.
 *  These comments are started with "//" and end at the end of the line.
 *
 *  The function also detects (and manages) "documentation comments". The
 *  global variable "icomment" is set to 2 for documentation comments.
 *
 *  Global references: icomment  (private to "stripcom")
 */
static void stripcomment(unsigned char *line)
{
  char c;
  char* continuation;
  #if !defined SC_LIGHT
    #define COMMENT_LIMIT 100
    #define COMMENT_MARGIN 40   /* length of the longest word */
    char comment[COMMENT_LIMIT+COMMENT_MARGIN];
    int commentidx=0;
    int skipstar=TRUE;
    static int prev_singleline=FALSE;
    int singleline=prev_singleline;

    prev_singleline=FALSE;  /* preset */
  #endif

  while (*line) {
    if (icomment!=0) {
      if (*line=='*' && *(line+1)=='/') {
        #if !defined SC_LIGHT
          if (icomment==2) {
            assert(commentidx<COMMENT_LIMIT+COMMENT_MARGIN);
            comment[commentidx]='\0';
            if (!strempty(comment))
              insert_docstring(comment);
          } /* if */
        #endif
        icomment=0;     /* comment has ended */
        *line=' ';      /* replace '*' and '/' characters by spaces */
        *(line+1)=' ';
        line+=2;
      } else {
        if (*line=='/' && *(line+1)=='*')
          error(216);   /* nested comment */
        #if !defined SC_LIGHT
          /* collect the comment characters in a string */
          if (icomment==2) {
            if (skipstar && ((*line!='\0' && *line<=' ') || *line=='*')) {
              /* ignore leading whitespace and '*' characters */
            } else if (commentidx<COMMENT_LIMIT+COMMENT_MARGIN-1) {
              comment[commentidx++]=(char)((*line!='\n') ? *line : ' ');
              if (commentidx>COMMENT_LIMIT && *line!='\0' && *line<=' ') {
                comment[commentidx]='\0';
                insert_docstring(comment);
                commentidx=0;
              } /* if */
              skipstar=FALSE;
            } /* if */
          } /* if */
        #endif
        *line=' ';      /* replace comments by spaces */
        line+=1;
      } /* if */
    } else {
      if (*line=='/' && *(line+1)=='*'){
        icomment=1;     /* start comment */
        #if !defined SC_LIGHT
          /* there must be two "*" behind the slash and then white space */
          if (*(line+2)=='*' && *(line+3)<=' ') {
            /* if we are not in a function, we must attach the previous block
             * to the global documentation
             */
            if (curfunc==NULL && get_docstring(0)!=NULL)
              sc_attachdocumentation(NULL);
            icomment=2; /* documentation comment */
          } /* if */
          commentidx=0;
          skipstar=TRUE;
        #endif
        *line=' ';      /* replace '/' and '*' characters by spaces */
        *(line+1)=' ';
        line+=2;
        if (icomment==2)
          *line++=' ';
      } else if (*line=='/' && *(line+1)=='/'){  /* comment to end of line */
        continuation=(char*)line;
        while ((continuation=strchr(continuation,'\a'))!=NULL){
          /* don't give the error if the next line is also commented out.
             it is quite annoying to get an error for commenting out a define using:

             //
             // #define LONG_MACRO\
             //             did span \
             //             multiple lines
             //
          */
          while (*continuation<=' ' && *continuation!='\0')
            continuation++;             /* skip whitespace */
          if (*continuation!='/' || *(continuation+1)!='/') {
            error(49);    /* invalid line continuation */
            break;
          }
        }
        #if !defined SC_LIGHT
          if (*(line+2)=='/' && *(line+3)<=' ') {
            /* documentation comment */
            char *str=(char*)line+3;
            char *end;
            while (*str<=' ' && *str!='\0')
              str++;    /* skip leading whitespace */
            if ((end=strrchr(str,'\n'))!=NULL)
              *end='\0';/* erase trailing '\n' */
            /* if there is a disjunct block, we may need to attach the previous
             * block to the global documentation
             */
            if (!singleline && curfunc==NULL && get_docstring(0)!=NULL)
              sc_attachdocumentation(NULL);
            insert_docstring(str);
            prev_singleline=TRUE;
          } /* if */
        #endif
        *line++='\n';   /* put "newline" at first slash */
        *line='\0';     /* put "zero-terminator" at second slash */
      } else {
        if (*line=='\"' || *line=='\''){        /* leave literals unaltered */
          c=*line;      /* ending quote, single or double */
          line+=1;
          while ((*line!=c || *(line-1)==sc_ctrlchar) && *line!='\0')
            line+=1;
          line+=1;      /* skip final quote */
        } else {
          line+=1;
        } /* if */
      } /* if */
    } /* if */
  } /* while */
  #if !defined SC_LIGHT
    if (icomment==2) {
      assert(commentidx<COMMENT_LIMIT+COMMENT_MARGIN);
      comment[commentidx]='\0';
      if (!strempty(comment))
        insert_docstring(comment);
    } /* if */
  #endif
}

/*  btoi
 *
 *  Attempts to interpret a numeric symbol as a boolean value. On success
 *  it returns the number of characters processed (so the line pointer can be
 *  adjusted) and the value is stored in "val". Otherwise it returns 0 and
 *  "val" is garbage.
 *
 *  A boolean value must start with "0b"
 */
static int btoi(cell *val,const unsigned char *curptr)
{
  const unsigned char *ptr;

  *val=0;
  ptr=curptr;
  if (*ptr=='0' && *(ptr+1)=='b') {
    ptr+=2;
    while (*ptr=='0' || *ptr=='1' || *ptr=='_') {
      if (*ptr!='_')
        *val=(*val<<1) | (*ptr-'0');
      ptr++;
    } /* while */
  } else {
    return 0;
  } /* if */
  if (alphanum(*ptr))   /* number must be delimited by non-alphanumeric char */
    return 0;
  else
    return (int)(ptr-curptr);
}

/*  dtoi
 *
 *  Attempts to interpret a numeric symbol as a decimal value. On success
 *  it returns the number of characters processed and the value is stored in
 *  "val". Otherwise it returns 0 and "val" is garbage.
 */
static int dtoi(cell *val,const unsigned char *curptr)
{
  const unsigned char *ptr;

  *val=0;
  ptr=curptr;
  if (!isdigit(*ptr))   /* should start with digit */
    return 0;
  while (isdigit(*ptr) || *ptr=='_') {
    if (*ptr!='_')
      *val=(*val*10)+(*ptr-'0');
    ptr++;
  } /* while */
  if (alphanum(*ptr))   /* number must be delimited by non-alphanumerical */
    return 0;
  if (*ptr=='.' && isdigit(*(ptr+1)))
    return 0;           /* but a fractional part must not be present */
  return (int)(ptr-curptr);
}

/*  htoi
 *
 *  Attempts to interpret a numeric symbol as a hexadecimal value. On
 *  success it returns the number of characters processed and the value is
 *  stored in "val". Otherwise it return 0 and "val" is garbage.
 */
static int htoi(cell *val,const unsigned char *curptr)
{
  const unsigned char *ptr;

  *val=0;
  ptr=curptr;
  if (!isdigit(*ptr))   /* should start with digit */
    return 0;
  if (*ptr=='0' && *(ptr+1)=='x') {     /* C style hexadecimal notation */
    ptr+=2;
    while (ishex(*ptr) || *ptr=='_') {
      if (*ptr!='_') {
        assert(ishex(*ptr));
        *val= *val<<4;
        if (isdigit(*ptr))
          *val+= (*ptr-'0');
        else
          *val+= (tolower(*ptr)-'a'+10);
      } /* if */
      ptr++;
    } /* while */
  } else {
    return 0;
  } /* if */
  if (alphanum(*ptr))
    return 0;
  else
    return (int)(ptr-curptr);
}

#if defined __GNUC__
static double pow10(double value)
{
  double res=1.0;
  while (value>=4) {
    res*=10000.0;
    value-=5;
  } /* while */
  while (value>=2) {
    res*=100.0;
    value-=2;
  } /* while */
  while (value>=1) {
    res*=10.0;
    value-=1;
  } /* while */
  return res;
}
#endif

/*  ftoi
 *
 *  Attempts to interpret a numeric symbol as a rational number, either as
 *  IEEE 754 single/double precision floating point or as a fixed point integer.
 *  On success it returns the number of characters processed and the value is
 *  stored in "val". Otherwise it returns 0 and "val" is unchanged.
 *
 *  Pawn has stricter definition for rational numbers than most:
 *  o  the value must start with a digit; ".5" is not a valid number, you
 *     should write "0.5"
 *  o  a period must appear in the value, even if an exponent is given; "2e3"
 *     is not a valid number, you should write "2.0e3"
 *  o  at least one digit must follow the period; "6." is not a valid number,
 *     you should write "6.0"
 */
static int ftoi(cell *val,const unsigned char *curptr)
{
  const unsigned char *ptr;
  double fnum,ffrac,fmult;
  unsigned long dnum,dbase;
  int i, ignore;

  assert(rational_digits>=0 && rational_digits<9);
  for (i=0,dbase=1; i<rational_digits; i++)
    dbase*=10;
  fnum=0.0;
  dnum=0L;
  ptr=curptr;
  if (!isdigit(*ptr))   /* should start with digit */
    return 0;
  while (isdigit(*ptr) || *ptr=='_') {
    if (*ptr!='_') {
      fnum=(fnum*10.0)+(*ptr-'0');
      dnum=(dnum*10L)+(*ptr-'0')*dbase;
    } /* if */
    ptr++;
  } /* while */
  if (*ptr!='.')
    return 0;           /* there must be a period */
  ptr++;
  if (!isdigit(*ptr))   /* there must be at least one digit after the dot */
    return 0;
  ffrac=0.0;
  fmult=1.0;
  ignore=FALSE;
  while (isdigit(*ptr) || *ptr=='_') {
    if (*ptr!='_') {
      ffrac=(ffrac*10.0)+(*ptr-'0');
      fmult=fmult/10.0;
      dbase /= 10L;
      dnum += (*ptr-'0')*dbase;
      if (dbase==0L && sc_rationaltag && rational_digits>0 && !ignore) {
        error(222);     /* number of digits exceeds rational number precision */
        ignore=TRUE;
      } /* if */
    } /* if */
    ptr++;
  } /* while */
  fnum += ffrac*fmult;  /* form the number so far */
  if (*ptr=='e') {      /* optional fractional part */
    int exp,sign;
    ptr++;
    if (*ptr=='-') {
      sign=-1;
      ptr++;
    } else {
      sign=1;
    } /* if */
    if (!isdigit(*ptr)) /* 'e' should be followed by a digit */
      return 0;
    exp=0;
    while (isdigit(*ptr)) {
      exp=(exp*10)+(*ptr-'0');
      ptr++;
    } /* while */
    #if defined __GNUC__
      fmult=pow10(exp*sign);
    #else
      fmult=pow(10,exp*sign);
    #endif
    fnum *= fmult;
    dnum *= (unsigned long)(fmult+0.5);
  } /* if */

  /* decide how to store the number */
  if (sc_rationaltag==0) {
    error(70);          /* rational number support was not enabled */
    *val=0;
  } else if (rational_digits==0) {
    /* floating point */
    #if PAWN_CELL_SIZE==32
      float value=(float)fnum;
      *val=*((cell *)&value);
      #if !defined NDEBUG
        /* I assume that the C/C++ compiler stores "float" values in IEEE 754
         * format (as mandated in the ANSI standard). Test this assumption
         * anyway.
         * Note: problems have been reported with GCC 3.2.x, version 3.3.x works.
         */
        { float test1 = 0.0, test2 = 50.0, test3 = -50.0;
          uint32_t bit = 1;
          /* test 0.0 == all bits 0 */
          assert(*(uint32_t*)&test1==0x00000000L);
          /* test sign & magnitude format */
          assert(((*(uint32_t*)&test2) ^ (*(uint32_t*)&test3)) == (bit << (PAWN_CELL_SIZE-1)));
          /* test a known value */
          assert(*(uint32_t*)&test2==0x42480000L);
        }
      #endif
    #elif PAWN_CELL_SIZE==64
      *val=*((cell *)&fnum);
      #if !defined NDEBUG
        /* I assume that the C/C++ compiler stores "double" values in IEEE 754
         * format (as mandated in the ANSI standard).
         */
        { float test1 = 0.0, test2 = 50.0, test3 = -50.0;
          uint64_t bit = 1;
          /* test 0.0 == all bits 0 */
          assert(*(uint64_t*)&test1==0x00000000L);
          /* test sign & magnitude format */
          assert(((*(uint64_t*)&test2) ^ (*(uint64_t*)&test3)) == (bit << (PAWN_CELL_SIZE-1)));
        }
      #endif
    #else
      #error Unsupported cell size
    #endif
  } else {
    /* fixed point */
    *val=(cell)dnum;
  } /* if */

  return (int)(ptr-curptr);
}

/*  number
 *
 *  Reads in a number (binary, decimal or hexadecimal). It returns the number
 *  of characters processed or 0 if the symbol couldn't be interpreted as a
 *  number (in this case the argument "val" remains unchanged). This routine
 *  relies on the 'early dropout' implementation of the logical or (||)
 *  operator.
 *
 *  Note: the routine doesn't check for a sign (+ or -). The - is checked
 *        for at "hier2()" (in fact, it is viewed as an operator, not as a
 *        sign) and the + is invalid (as in K&R C, and unlike ANSI C).
 */
static int number(cell *val,const unsigned char *curptr)
{
  int i;
  cell value;

  if ((i=btoi(&value,curptr))!=0      /* binary? */
      || (i=htoi(&value,curptr))!=0   /* hexadecimal? */
      || (i=dtoi(&value,curptr))!=0)  /* decimal? */
  {
    *val=value;
    return i;
  } else {
    return 0;                      /* else not a number */
  } /* if */
}

static void chrcat(char *str,char chr)
{
  str=strchr(str,'\0');
  *str++=chr;
  *str='\0';
}

static int preproc_expr(cell *val,int *tag)
{
  int result;
  int index;
  cell code_index;
  char *term;

  /* Disable staging; it should be disabled already because
   * expressions may not be cut off half-way between conditional
   * compilations. Reset the staging index, but keep the code
   * index.
   */
  if (stgget(&index,&code_index)) {
    error(57);                          /* unfinished expression */
    stgdel(0,code_index);
    stgset(FALSE);
  } /* if */
  assert((lptr-pline)<(int)strlen((char*)pline));   /* lptr must point inside the string */
  #if !defined NO_DEFINE
    /* preprocess the string */
    substallpatterns(pline,sLINEMAX);
    assert((lptr-pline)<(int)strlen((char*)pline)); /* lptr must STILL point inside the string */
  #endif
  /* append a special symbol to the string, so the expression
   * analyzer won't try to read a next line when it encounters
   * an end-of-line
   */
  assert(strlen((char*)pline)<sLINEMAX);
  term=strchr((char*)pline,'\0');
  assert(term!=NULL);
  chrcat((char*)pline,PREPROC_TERM);    /* the "DEL" code (see SC.H) */
  result=constexpr(val,tag,NULL);       /* get value (or 0 on error) */
  *term='\0';                           /* erase the token (if still present) */
  lexclr(FALSE);                        /* clear any "pushed" tokens */
  return result;
}

/* getstring
 * Returns returns a pointer behind the closing quote or to the other
 * character that caused the input to be ended.
 */
static const unsigned char *getstring(unsigned char *dest,int max,const unsigned char *line)
{
  assert(dest!=NULL && line!=NULL);
  *dest='\0';
  while (*line<=' ' && *line!='\0')
    line++;             /* skip whitespace */
  if (*line=='"') {
    int len=0;
    line++;             /* skip " */
    while (*line!='"' && *line!='\0') {
      if (len<max-1)
        dest[len++]=*line;
      line++;
    } /* if */
    dest[len]='\0';
    if (*line=='"')
      line++;           /* skip closing " */
    else
      error(37);        /* invalid string */
  } else {
    error(37);          /* invalid string */
  } /* if */
  return line;
}

/*  strdupwithouta
 *
 *  Duplicate a string, stripping out `\a`s.
 */
static char* strdupwithouta(const char* sourcestring)
{
  char* result=strdup(sourcestring);
  char* a=result;
  if (result==NULL) {
    return NULL;
  }
  while ((a=strchr(a,'\a'))!=NULL) {
    *a=' ';
  }
  return result;
}

enum {
  CMD_NONE,
  CMD_TERM,
  CMD_EMPTYLINE,
  CMD_CONDFALSE,
  CMD_INCLUDE,
  CMD_DEFINE,
  CMD_IF,
  CMD_DIRECTIVE,
};

/*  command
 *
 *  Recognizes the compiler directives. The function returns:
 *     CMD_NONE         the line must be processed
 *     CMD_TERM         a pending expression must be completed before processing further lines
 *     Other value: the line must be skipped, because:
 *     CMD_CONDFALSE    false "#if.." code
 *     CMD_EMPTYLINE    line is empty
 *     CMD_INCLUDE      the line contains a #include directive
 *     CMD_DEFINE       the line contains a #subst directive
 *     CMD_IF           the line contains a #if/#else/#endif directive
 *     CMD_DIRECTIVE    the line contains some other compiler directive
 *
 *  Global variables: iflevel, ifstack (altered)
 *                    lptr      (altered)
 */
void parsesingleoption(char *argv);

static int command(void)
{
  int tok,ret;
  cell val;
  char *str;
  int index;
  cell code_index;

  while (*lptr<=' ' && *lptr!='\0')
    lptr+=1;
  if (*lptr=='\0')
    return CMD_EMPTYLINE;       /* empty line */
  if (*lptr!='#')
    return SKIPPING ? CMD_CONDFALSE : CMD_NONE; /* it is not a compiler directive */
  /* compiler directive found */
  indent_nowarn=TRUE;           /* allow loose indentation" */
  lexclr(FALSE);                /* clear any "pushed" tokens */
  /* on a pending expression, force to return a silent ';' token and force to
   * re-read the line
   */
  if (!sc_needsemicolon && stgget(&index,&code_index)) {
    lptr=term_expr;
    return CMD_TERM;
  } /* if */
  tok=lex(&val,&str);
  ret=SKIPPING ? CMD_CONDFALSE : CMD_DIRECTIVE;  /* preset 'ret' to CMD_DIRECTIVE (most common case) */
  switch (tok) {
  case tpIF:                    /* conditional compilation */
    ret=CMD_IF;
    assert(iflevel>=0);
    if (iflevel>=sCOMP_STACK)
      error(102,"Conditional compilation stack"); /* table overflow */
    iflevel++;
    if (SKIPPING)
      break;                    /* break out of switch */
    skiplevel=iflevel;
    preproc_expr(&val,NULL);    /* get value (or 0 on error) */
    ifstack[iflevel-1]=(char)(val ? PARSEMODE : SKIPMODE);
    check_empty(lptr);
    break;
  case tpELSE:
  case tpELSEIF:
    ret=CMD_IF;
    assert(iflevel>=0);
    if (iflevel==0) {
      error(26);                /* no matching #if */
      errorset(sRESET,0);
    } else {
      /* check for earlier #else */
      if ((ifstack[iflevel-1] & HANDLED_ELSE)==HANDLED_ELSE) {
        if (tok==tpELSEIF)
          error(61);            /* #elseif directive may not follow an #else */
        else
          error(60);            /* multiple #else directives between #if ... #endif */
        errorset(sRESET,0);
      } else {
        assert(iflevel>0);
        /* if there has been a "parse mode" on this level, set "skip mode",
         * otherwise, clear "skip mode"
         */
        if ((ifstack[iflevel-1] & PARSEMODE)==PARSEMODE) {
          /* there has been a parse mode already on this level, so skip the rest */
          ifstack[iflevel-1] |= (char)SKIPMODE;
          /* if we were already skipping this section, allow expressions with
           * undefined symbols; otherwise check the expression to catch errors
           */
          if (tok==tpELSEIF) {
            if (skiplevel==iflevel)
              preproc_expr(&val,NULL);  /* get, but ignore the expression */
            else
              lptr=(const unsigned char *)strchr((const char *)lptr,'\0');
          } /* if */
        } else {
          /* previous conditions were all FALSE */
          if (tok==tpELSEIF) {
            /* if we were already skipping this section, allow expressions with
             * undefined symbols; otherwise check the expression to catch errors
             */
            if (skiplevel==iflevel) {
              preproc_expr(&val,NULL);  /* get value (or 0 on error) */
            } else {
              lptr=(const unsigned char *)strchr((const char *)lptr,'\0');
              val=0;
            } /* if */
            ifstack[iflevel-1]=(char)(val ? PARSEMODE : SKIPMODE);
          } else {
            /* a simple #else, clear skip mode */
            ifstack[iflevel-1] &= (char)~SKIPMODE;
          } /* if */
        } /* if */
      } /* if */
    } /* if */
    check_empty(lptr);
    break;
  case tpENDIF:
    ret=CMD_IF;
    if (iflevel==0){
      error(26);        /* no matching "#if" */
      errorset(sRESET,0);
    } else {
      iflevel--;
      if (iflevel<skiplevel)
        skiplevel=iflevel;
    } /* if */
    check_empty(lptr);
    break;
  case tpINCLUDE:                /* #include directive */
  case tpTRYINCLUDE:
    ret=CMD_INCLUDE;
    if (!SKIPPING)
      doinclude(tok==tpTRYINCLUDE);
    break;
  case tpFILE:
    if (!SKIPPING) {
      char pathname[_MAX_PATH];
      lptr=getstring((unsigned char*)pathname,sizeof pathname,lptr);
      if (!strempty(pathname)) {
        free(inpfname);
        inpfname=duplicatestring(pathname);
        if (inpfname==NULL)
          error(103);           /* insufficient memory */
        insert_dbgfile(inpfname);
      } /* if */
    } /* if */
    check_empty(lptr);
    break;
  case tpLINE:
    if (!SKIPPING) {
      if (lex(&val,&str)!=tNUMBER)
        error(8);               /* invalid/non-constant expression */
      fline=(int)val;
    } /* if */
    check_empty(lptr);
    break;
  case tpASSERT:
    if (!SKIPPING && (sc_debug & sCHKBOUNDS)!=0) {
      for (str=(char*)lptr; *str<=' ' && *str!='\0'; str++)
        /* nothing */;          /* save start of expression */
      preproc_expr(&val,NULL);  /* get constant expression (or 0 on error) */
      if (!val)
        error(110,str);         /* assertion failed */
      check_empty(lptr);
    } /* if */
    break;
  case tpPRAGMA:
    if (!SKIPPING) {
      if (lex(&val,&str)==tSYMBOL) {
        if (strcmp(str,"amxlimit")==0) {
          preproc_expr(&pc_amxlimit,NULL);
        } else if (strcmp(str,"amxram")==0) {
          preproc_expr(&pc_amxram,NULL);
        } else if (strcmp(str,"codepage")==0) {
          char name[sNAMEMAX+1];
          while (*lptr<=' ' && *lptr!='\0')
            lptr++;
          if (*lptr=='"') {
            lptr=getstring((unsigned char*)name,sizeof name,lptr);
          } else {
            int i;
            for (i=0; i<pc_namemax && alphanum(*lptr); i++,lptr++)
              name[i]=*lptr;
            name[i]='\0';
            while (alphanum(*lptr))
              lptr++;
          } /* if */
          if (!cp_set(name))
            error(108);         /* codepage mapping file not found */
        } else if (strcmp(str,"compress")==0) {
          cell val;
          preproc_expr(&val,NULL);
          sc_compress=(int)val; /* switch code packing on/off */
        } else if (strcmp(str,"ctrlchar")==0) {
          while (*lptr<=' ' && *lptr!='\0')
            lptr++;
          if (*lptr=='\0') {
            sc_ctrlchar=sc_ctrlchar_org;
          } else {
            if (lex(&val,&str)!=tNUMBER)
              error(27);          /* invalid character constant */
            sc_ctrlchar=(char)val;
          } /* if */
        } else if (strcmp(str,"deprecated")==0) {
          /* remove leading whitespace */
          while (*lptr<=' ' && *lptr!='\0')
            lptr++;
          pc_deprecate=strdupwithouta((const char *)lptr);
          if (pc_deprecate!=NULL) {
            char *ptr=pc_deprecate+strlen(pc_deprecate)-1;
            /* remove trailing whitespace */
            while (ptr>=pc_deprecate && *ptr<= ' ')
              *ptr--='\0';
          } else {
            error(103); /* insufficient memory */
          } /* if */
          lptr=(unsigned char*)strchr((char*)lptr,'\0'); /* skip to end (ignore "extra characters on line") */
        } else if (strcmp(str,"dynamic")==0) {
          preproc_expr(&pc_stksize,NULL);
        } else if (strcmp(str,"library")==0) {
          char name[sNAMEMAX+1];
          while (*lptr<=' ' && *lptr!='\0')
            lptr++;
          if (*lptr=='"') {
            lptr=getstring((unsigned char*)name,sizeof name,lptr);
          } else {
            int i;
            for (i=0; i<sizeof name && (alphanum(*lptr) || *lptr=='-'); i++,lptr++)
              name[i]=*lptr;
            name[i]='\0';
          } /* if */
          if (strempty(name)) {
            curlibrary=NULL;
          } else if (strcmp(name,"-")==0) {
            pc_addlibtable=FALSE;
          } else {
            /* add the name if it does not yet exist in the table */
            if (find_constval(&libname_tab,name,0)==NULL)
              curlibrary=append_constval(&libname_tab,name,0,0);
          } /* if */
        } else if (strcmp(str,"pack")==0) {
          cell val;
          preproc_expr(&val,NULL);      /* default = packed/unpacked */
          sc_packstr=(int)val;
        } else if (strcmp(str,"rational")==0) {
          char name[sNAMEMAX+1];
          cell digits=0;
          int i;
          /* first gather all information, start with the tag name */
          while (*lptr<=' ' && *lptr!='\0')
            lptr++;
          for (i=0; i<sizeof name && alphanum(*lptr); i++,lptr++)
            name[i]=*lptr;
          name[i]='\0';
          /* then the precision (for fixed point arithmetic) */
          while (*lptr<=' ' && *lptr!='\0')
            lptr++;
          if (*lptr=='(') {
            preproc_expr(&digits,NULL);
            if (digits<=0 || digits>9) {
              error(68);        /* invalid rational number precision */
              digits=0;
            } /* if */
            if (*lptr==')')
              lptr++;
          } /* if */
          /* add the tag (make it public) and check the values */
          i=pc_addtag(name);
          exporttag(i);
          if (sc_rationaltag==0 || (sc_rationaltag==i && rational_digits==(int)digits)) {
            sc_rationaltag=i;
            rational_digits=(int)digits;
          } else {
            error(69);          /* rational number format already set, can only be set once */
          } /* if */
        } else if (strcmp(str,"semicolon")==0) {
          cell val;
          preproc_expr(&val,NULL);
          sc_needsemicolon=(int)val;
        } else if (strcmp(str,"tabsize")==0) {
          cell val;
          preproc_expr(&val,NULL);
          if (val>0)
            sc_tabsize=(int)val;
        } else if (strcmp(str,"align")==0) {
          sc_alignnext=TRUE;
        } else if (strcmp(str,"unused")==0 || strcmp(str,"unread")==0 || strcmp(str,"unwritten")==0) {
          char name[sNAMEMAX+1];
          int i,comma;
          /* mark as read if the pragma wasn't `unwritten` */
          int read = str[2] == 'w' ? 0 : uREAD;
          /* mark as written if the pragma wasn't `unread` */
          int write = str[2] == 'r' ? 0 : uWRITTEN;
          symbol *sym;
          do {
            /* get the name */
            while (*lptr<=' ' && *lptr!='\0')
              lptr++;
            for (i=0; i<pc_namemax && alphanum(*lptr); i++,lptr++)
              name[i]=*lptr;
            name[i]='\0';
            while (alphanum(*lptr))
              lptr++;
            /* get the symbol */
            sym=findloc(name);
            if (sym==NULL)
              sym=findglb(name,sSTATEVAR);
            if (sym!=NULL) {
              /* mark as read if the pragma wasn't `unwritten` */
              sym->usage |= read;
              if (sym->ident==iVARIABLE || sym->ident==iREFERENCE
                  || sym->ident==iARRAY || sym->ident==iREFARRAY)
                sym->usage |= write;
            } else {
              error(17,name);     /* undefined symbol */
            } /* if */
            /* see if a comma follows the name */
            while (*lptr<=' ' && *lptr!='\0')
              lptr++;
            comma= (*lptr==',');
            if (comma)
              lptr++;
          } while (comma);
        } else if (strcmp(str,"nodestruct")==0) {
          char name[sNAMEMAX+1];
          int i,comma;
          symbol *sym;
          do {
            /* get the name */
            while (*lptr<=' ' && *lptr!='\0')
              lptr++;
            for (i=0; i<pc_namemax && alphanum(*lptr); i++,lptr++)
              name[i]=*lptr;
            name[i]='\0';
            while (alphanum(*lptr))
              lptr++;
            /* get the symbol */
            sym=findloc(name);
            if (sym==NULL)
              sym=findglb(name,sSTATEVAR);
            if (sym!=NULL) {
              sym->usage |= uNODESTRUCT;
            } else {
              error(17,name);     /* undefined symbol */
            } /* if */
            /* see if a comma follows the name */
            while (*lptr<=' ' && *lptr!='\0')
              lptr++;
            comma= (*lptr==',');
            if (comma)
              lptr++;
          } while (comma);
        } else if (strcmp(str,"naked")==0) {
          pc_naked=TRUE;
        } else if (strcmp(str,"warning")==0) {
          int ok=lex(&val,&str)==tSYMBOL;
          if (ok) {
            if (strcmp(str,"enable")==0) {
              cell val;
              do {
                preproc_expr(&val,NULL);
                pc_enablewarning(val,1);
              } while (*lptr!='\0');
            } else if (strcmp(str,"disable")==0) {
              cell val;
              do {
                preproc_expr(&val,NULL);
                pc_enablewarning(val,0);
              } while (*lptr!='\0');
            } else if (strcmp(str,"push")==0) {
              pc_pushwarnings();
            } else if (strcmp(str,"pop")==0) {
              pc_popwarnings();
            } else {
              ok=FALSE;
            }
          }
          if (!ok) {
            error(207);         /* unknown #pragma */
          }
        } else if (strcmp(str,"compat")==0) {
          cell val;
          symbol *sym;
          preproc_expr(&val,NULL);
          pc_compat=(int)val;   /* switch compatibility mode on/off */
          sym=findconst("__compat",NULL);
          assert(sym!=NULL);
          sym->addr=pc_compat;
        } else if (strcmp(str,"option")==0) {
          char name[sNAMEMAX+1];
          int i;
          /* first gather all information, start with the tag name */
          while (*lptr<=' ' && *lptr!='\0')
            lptr++;
          for (i=0; i<sNAMEMAX && *lptr>' '; i++,lptr++)
            name[i]=*lptr;
          name[i]='\0';
          parsesingleoption(name);
        } else if (strcmp(str,"cache_point")==0) {
          if (sc_status==statFIRST) {
            if (!pch_is_loaded() && !pch_has_checkpoint() &&
                inpf==inpf_org && !sc_listing && !sc_asmfile &&
                get_sourcefile(1)==NULL && cache_get_mode()>=CACHE_AUTO) {
              fpos_t cp_pos;
              fgetpos((FILE*)inpf_org, &cp_pos);
              pch_mark_checkpoint(inpfname, fline, &cp_pos, sizeof(fpos_t));
              pch_capture_pass1_state();
            }
          } else if (sc_status==statWRITE) {
            if (pch_has_checkpoint() && pch_get_pass2_stream()->recording)
              pch_get_pass2_stream()->recording=0;
          }
        } else {
          error(207);           /* unknown #pragma */
        } /* if */
      } else {
        error(207);             /* unknown #pragma */
      } /* if */
      check_empty(lptr);
    } /* if */
    break;
  case tpENDINPUT:
  case tpENDSCRPT:
    if (!SKIPPING) {
      check_empty(lptr);
      assert(inpf!=NULL);
      if (inpf!=inpf_org && !is_slice_runtime_file(inpf))
        pc_closesrc(inpf);
      inpf=NULL;
    } /* if */
    break;
#if !defined NOEMIT
  case tpEMIT: {
    if (!SKIPPING) {
      /* write opcode to output file */
      char name[MAX_INSTR_LEN];
      int i;
      insert_dbgline(fline);
      while (*lptr<=' ' && *lptr!='\0')
        lptr++;
      for (i=0; i<sizeof(name)-1 && (isalpha(*lptr) || *lptr=='.'); i++,lptr++)
        name[i]=(char)tolower(*lptr);
      name[i]='\0';
      stgwrite("\t");
      stgwrite(name);
      stgwrite(" ");
      code_idx+=opcodes(1);
      /* write parameter (if any) */
      while (*lptr<=' ' && *lptr!='\0')
        lptr++;
      if (*lptr!='\0') {
        symbol *sym;
        tok=lex(&val,&str);
        switch (tok) {
        case tNUMBER:
        case tRATIONAL:
          outval(val,FALSE);
          code_idx+=opargs(1);
          break;
        case tSYMBOL:
          sym=findloc(str);
          if (sym==NULL)
            sym=findglb(str,sSTATEVAR);
          if (sym==NULL || (sym->ident!=iFUNCTN && sym->ident!=iREFFUNC && (sym->usage & uDEFINE)==0)) {
            error(17,str);        /* undefined symbol */
          } else {
            if (sym->ident==iFUNCTN || sym->ident==iREFFUNC) {
              if ((sym->usage & uNATIVE)!=0) {
                /* reserve a SYSREQ id if called for the first time  */
                if (sc_status==statWRITE && (sym->usage & uREAD)==0 && sym->addr>=0)
                  sym->addr=ntv_funcid++;
                outval(sym->addr,FALSE);
              } else {
                /* normal function, write its name instead of the address
                 * so that the address will be resolved at assemble time
                 */
                stgwrite(".");
                stgwrite(sym->name);
              } /* if */
              /* mark function as "used" */
              /* do NOT mark it as written as that has a different meaning for
               * functions (marks them as "should return a value") */
              if (sc_status!=statSKIP)
                markusage(sym,uREAD);
            } else {
              outval(sym->addr,FALSE);
              /* mark symbol as "used", unknown whether for read or write */
              markusage(sym,uREAD | uWRITTEN);
            } /* if */
            code_idx+=opargs(1);
          } /* if */
          break;
        default: {
          extern char *sc_tokens[];/* forward declaration */
          char s2[33]="-";
          if ((char)tok=='-') {
            int current_token=lex(&val,&str);
            if (current_token==tNUMBER) {
              outval(-val,FALSE);
              code_idx+=opargs(1);
              break;
            } else if (current_token==tRATIONAL) {
              /* change the first bit to make float negative value */
              outval(val|(cell)((ucell)1 << (PAWN_CELL_SIZE-1)),FALSE);
              code_idx+=opargs(1);
              break;
            } else {
              strcpy(s2+1, str);
              error(1,sc_tokens[tSYMBOL-tFIRST],s2);
              break;
            } /* if */
          } /* if */
          if (tok<256)
            sprintf(s2,"%c",(char)tok);
          else
            strcpy(s2,sc_tokens[tok-tFIRST]);
          error(1,sc_tokens[tSYMBOL-tFIRST],s2);
          break;
        } /* case */
        } /* switch */
      } /* if */
      stgwrite("\n");
      check_empty(lptr);
    } /* if */
    break;
  } /* case */
#endif
#if !defined NO_DEFINE
  case tpDEFINE: {
    ret=CMD_DEFINE;
    if (!SKIPPING) {
      char *pattern,*substitution;
      const unsigned char *start,*end;
      int count,prefixlen;
      stringpair *def;
      /* find the pattern to match */
      while (*lptr<=' ' && *lptr!='\0')
        lptr++;
      start=lptr;       /* save starting point of the match pattern */
      count=0;
      while (*lptr>' ' && *lptr!='\0') {
        litchar(&lptr,0); /* litchar() advances "lptr" and handles escape characters */
        count++;
      } /* while */
      end=lptr;
      /* check pattern to match */
      if (!alpha(*start)) {
        error(74);      /* pattern must start with an alphabetic character */
        break;
      } /* if */
      /* store matched pattern */
      pattern=(char*)malloc(count+1);
      if (pattern==NULL)
        error(103);     /* insufficient memory */
      lptr=start;
      count=0;
      while (lptr!=end) {
        assert(lptr<end);
        assert(*lptr!='\0');
        pattern[count++]=(char)litchar(&lptr,0);
      } /* while */
      pattern[count]='\0';
      /* special case, erase trailing variable, because it could match anything */
      if (count>=2 && isdigit(pattern[count-1]) && pattern[count-2]=='%')
        pattern[count-2]='\0';
      /* find substitution string */
      while (*lptr<=' ' && *lptr!='\0')
        lptr++;
      start=lptr;       /* save starting point of the match pattern */
      count=0;
      end=NULL;
      while (*lptr!='\0') {
        /* keep position of the start of trailing whitespace */
        if (*lptr<=' ') {
          if (end==NULL)
            end=lptr;
        } else {
          end=NULL;
        } /* if */
        count++;
        lptr++;
      } /* while */
      if (end==NULL)
        end=lptr;
      /* store matched substitution */
      substitution=(char*)malloc(count+1);  /* +1 for '\0' */
      if (substitution==NULL)
        error(103);     /* insufficient memory */
      lptr=start;
      count=0;
      while (lptr!=end) {
        assert(lptr<end);
        assert(*lptr!='\0');
        substitution[count++]=*lptr++;
      } /* while */
      substitution[count]='\0';
      /* check whether the definition already exists */
      for (prefixlen=0,start=(unsigned char*)pattern; alphanum(*start); prefixlen++,start++)
        /* nothing */;
      assert(prefixlen>0);
      if ((def=find_subst(pattern,prefixlen))!=NULL) {
        if (strcmp(def->first,pattern)!=0 || strcmp(def->second,substitution)!=0)
          error(201,pattern);   /* redefinition of macro (non-identical) */
        delete_subst(pattern,prefixlen);
      } /* if */
      /* add the pattern/substitution pair to the list */
      assert(!strempty(pattern));
      insert_subst(pattern,substitution,prefixlen);
      free(pattern);
      free(substitution);
    } /* if */
    break;
  } /* case */
  case tpUNDEF:
    if (!SKIPPING) {
      if (lex(&val,&str)==tSYMBOL) {
        ret=delete_subst(str,strlen(str));
        if (!ret) {
          /* also undefine normal constants */
          symbol *sym=findconst(str,NULL);
          if (sym!=NULL && (sym->usage & (uENUMROOT | uENUMFIELD))==0) {
            delete_symbol(&glbtab,sym);
            ret=TRUE;
          } /* if */
        } /* if */
        if (!ret)
          error(17,str);        /* undefined symbol */
      } else {
        error(20,str);          /* invalid symbol name */
      } /* if */
      check_empty(lptr);
    } /* if */
    break;
#endif
  case tpERROR:
  case tpWARNING:
    while (*lptr<=' ' && *lptr!='\0')
      lptr++;
    if (!SKIPPING) {
      char *usermsg=strdupwithouta((const char *)lptr);
      if (usermsg!=NULL) {
        char *ptr=usermsg+strlen(usermsg)-1;
        /* remove trailing whitespace and newlines */
        while (ptr >= usermsg && *ptr<=' ')
          *ptr--='\0';
        if (tok==tpERROR)
          error(111,usermsg); /* user error */
        else
          error(237,usermsg); /* user warning */
        free(usermsg);
      } else {
        error(103); /* insufficient memory */
      } /* if */
    } /* if */
    break;
  default:
    if (!SKIPPING) {
      error(31);    /* unknown compiler directive */
      ret=CMD_NONE; /* process as normal line */
    }
    litidx=0;       /* this directive was added to the literal queue - reset it */
  } /* switch */
  return ret;
}

#if !defined NO_DEFINE
static int is_startstring(const unsigned char *string)
{
  if (*string=='\"' || *string=='\'')
    return TRUE;                        /* "..." */

  if (*string=='!') {
    string++;
    if (*string=='\"' || *string=='\'')
      return TRUE;                      /* !"..." */
    if (*string==sc_ctrlchar) {
      string++;
      if (*string=='\"' || *string=='\'')
        return TRUE;                    /* !\"..." */
    } /* if */
  } else if (*string==sc_ctrlchar) {
    string++;
    if (*string=='\"' || *string=='\'')
      return TRUE;                      /* \"..." */
    if (*string=='!') {
      string++;
      if (*string=='\"' || *string=='\'')
        return TRUE;                    /* \!"..." */
    } /* if */
  } /* if */

  return FALSE;
}

static const unsigned char *skipstring(const unsigned char *string)
{
  char endquote;
  int flags=0;

  while (*string=='!' || *string==sc_ctrlchar) {
    if (*string==sc_ctrlchar)
      flags=RAWMODE;
    string++;
  } /* while */

  endquote=*string;
  assert(endquote=='"' || endquote=='\'');
  string++;             /* skip open quote */
  while (*string!=endquote && *string!='\0')
    litchar(&string,flags);
  return string;
}

static const unsigned char *skippgroup(const unsigned char *string)
{
  int nest=0;
  char open=*string;
  char close;

  switch (open) {
  case '(':
    close=')';
    break;
  case '{':
    close='}';
    break;
  case '[':
    close=']';
    break;
  case '<':
    close='>';
    break;
  default:
    assert(0);
    close='\0';         /* only to avoid a compiler warning */
  }/* switch */

  string++;
  while (*string!=close || nest>0) {
    if (*string==open)
      nest++;
    else if (*string==close)
      nest--;
    else if (is_startstring(string))
      string=skipstring(string);
    if (*string=='\0')
      break;
    string++;
  } /* while */
  return string;
}

static char *strdel(char *str,size_t len)
{
  size_t length=strlen(str);
  if (len>length)
    len=length;
  memmove(str, str+len, length-len+1);  /* include EOS byte */
  return str;
}

static char *strins(char *dest,char *src,size_t srclen)
{
  size_t destlen=strlen(dest);
  assert(srclen<=strlen(src));
  memmove(dest+srclen, dest, destlen+1);/* include EOS byte */
  memcpy(dest, src, srclen);
  return dest;
}

static int substpattern(unsigned char *line,size_t buffersize,char *pattern,char *substitution)
{
  int prefixlen;
  const unsigned char *p,*s,*e;
  unsigned char *args[10];
  int match,arg,len,instring;

  memset(args,0,sizeof args);

  /* check the length of the prefix */
  for (prefixlen=0,s=(unsigned char*)pattern; alphanum(*s); prefixlen++,s++)
    /* nothing */;
  assert(prefixlen>0);
  assert(strncmp((char*)line,pattern,prefixlen)==0);

  /* pattern prefix matches; match the rest of the pattern, gather
   * the parameters
   */
  s=line+prefixlen;
  p=(unsigned char*)pattern+prefixlen;
  match=TRUE;         /* so far, pattern matches */
  while (match && *s!='\0' && *p!='\0') {
    if (*p=='%') {
      p++;            /* skip '%' */
      if (isdigit(*p)) {
        arg=*p-'0';
        assert(arg>=0 && arg<=9);
        p++;          /* skip parameter id */
        assert(*p!='\0');
        /* match the source string up to the character after the digit
         * (skipping strings in the process
         */
        e=s;
        while (*e!=*p && *e!='\0' && *e!='\n') {
          if (is_startstring(e))              /* skip strings */
            e=skipstring(e);
          else if (strchr("({[",*e)!=NULL)    /* skip parenthized groups */
            e=skippgroup(e);
          if (*e!='\0')
            e++;      /* skip non-alphapetic character (or closing quote of
                       * a string, or the closing paranthese of a group) */
        } /* while */
        /* store the parameter (overrule any earlier) */
        free(args[arg]);
        len=(int)(e-s);
        args[arg]=(unsigned char*)malloc(len+1);
        if (args[arg]==NULL)
          error(103); /* insufficient memory */
        strlcpy((char*)args[arg],(char*)s,len+1);
        /* character behind the pattern was matched too */
        if (*e==*p) {
          s=e+1;
        } else if (*e=='\n' && *p==';' && *(p+1)=='\0' && !sc_needsemicolon) {
          s=e;    /* allow a trailing ; in the pattern match to end of line */
        } else {
          assert(*e=='\0' || *e=='\n');
          match=FALSE;
          s=e;
        } /* if */
        p++;
      } else {
        match=FALSE;
      } /* if */
    } else if (*p==';' && *(p+1)=='\0' && !sc_needsemicolon) {
      /* source may be ';' or end of the line */
      while (*s<=' ' && *s!='\0')
        s++;          /* skip white space */
      if (*s!=';' && *s!='\0')
        match=FALSE;
      p++;            /* skip the semicolon in the pattern */
    } else {
      cell ch;
      /* skip whitespace between two non-alphanumeric characters, except
       * for two identical symbols
       */
      assert((char*)p>pattern);
      if (!alphanum(*p) && *(p-1)!=*p)
        while (*s<=' ' && *s!='\0')
          s++;                  /* skip white space */
      ch=litchar(&p,0);         /* this increments "p" */
      if (*s!=ch)
        match=FALSE;
      else
        s++;                    /* this character matches */
    } /* if */
  } /* while */

  if (match && *p=='\0') {
    /* if the last character to match is an alphanumeric character, the
     * current character in the source may not be alphanumeric
     */
    assert(p>(unsigned char*)pattern);
    if (alphanum(*(p-1)) && alphanum(*s))
      match=FALSE;
  } /* if */

  if (match) {
    /* calculate the length of the substituted string */
    instring=0;
    for (e=(unsigned char*)substitution,len=0; *e!='\0'; e++) {
      if (*e=='%' && isdigit(*(e+1)) && !instring) {
        arg=*(e+1)-'0';
        assert(arg>=0 && arg<=9);
        if (args[arg]!=NULL)
          len+=strlen((char*)args[arg]);
        else
          len+=2;     /* copy '%' plus digit */
        e++;          /* skip %, digit is skipped later */
      } else {
        if (*e=='"')
          instring=!instring;
        len++;
      } /* if */
    } /* for */
    /* check length of the string after substitution */
    if (strlen((char*)line) + len - (int)(s-line) > buffersize) {
      error(75);      /* line too long */
    } else {
      /* substitute pattern */
      instring=0;
      strdel((char*)line,(int)(s-line));
      for (e=(unsigned char*)substitution,s=line; *e!='\0'; e++) {
        if (*e=='%' && isdigit(*(e+1)) && !instring) {
          arg=*(e+1)-'0';
          assert(arg>=0 && arg<=9);
          if (args[arg]!=NULL) {
            strins((char*)s,(char*)args[arg],strlen((char*)args[arg]));
            s+=strlen((char*)args[arg]);
          } else {
            error(236); /* parameter does not exist, incorrect #define pattern */
            strins((char*)s,(char*)e,2);
            s+=2;
          } /* if */
          e++;          /* skip %, digit is skipped later */
        } else {
          if (*e=='"')
            instring=!instring;
          strins((char*)s,(char*)e,1);
          s++;
        } /* if */
      } /* for */
    } /* if */
  } /* if */

  for (arg=0; arg<10; arg++)
    free(args[arg]);

  return match;
}

static void substallpatterns(unsigned char *line,int buffersize)
{
  unsigned char *start, *end;
  int prefixlen;
  stringpair *subst;

  start=line;
  while (*start!='\0') {
    /* find the start of a prefix (skip all non-alphabetic characters),
     * also skip strings
     */
    while (!alpha(*start) && *start!='\0') {
      /* skip strings */
      if (is_startstring(start)) {
        start=(unsigned char *)skipstring(start);
        if (*start=='\0')
          break;        /* abort loop on error */
      } /* if */
      start++;          /* skip non-alphapetic character (or closing quote of a string) */
    } /* while */
    if (*start=='\0')
      break;            /* abort loop on error */
    /* if matching the operator "defined", skip it plus the symbol behind it */
    if (strncmp((char*)start,"defined",7)==0 && *(start+7)<=' ') {
      start+=7;         /* skip "defined" */
      /* skip white space & parantheses */
      while ((*start<=' ' && *start!='\0') || *start=='(')
        start++;
      /* skip the symbol behind it */
      while (alphanum(*start))
        start++;
      /* drop back into the main loop */
      continue;
    } /* if */
    /* get the prefix (length), look for a matching definition */
    prefixlen=0;
    end=start;
    while (alphanum(*end)) {
      prefixlen++;
      end++;
    } /* while */
    assert(prefixlen>0);
    subst=find_subst((char*)start,prefixlen);
    if (subst!=NULL) {
      /* properly match the pattern and substitute */
      if (!substpattern(start,buffersize-(int)(start-line),subst->first,subst->second)) {
        start=end;      /* match failed, skip this prefix */
      } else {
        if (!pline_was_expanded) {
          size_t mlen = 0;
          pline_was_expanded = TRUE;
          while (subst->first[mlen] != '\0' && subst->first[mlen] != '(' && mlen < sizeof(cur_span.macro_name) - 1) {
            cur_span.macro_name[mlen] = subst->first[mlen];
            mlen++;
          }
          cur_span.macro_name[mlen] = '\0';
        }
      }
      /* match succeeded: do not update "start", because the substitution text
       * may be matched by other macros
       */
    } else {
      start=end;        /* no macro with this prefix, skip this prefix */
    } /* if */
  } /* while */
}

#endif

/*  preprocess
 *
 *  Reads a line by readline() into "pline" and performs basic preprocessing:
 *  deleting comments, skipping lines with false "#if.." code and recognizing
 *  other compiler directives. There is an indirect recursion: lex() calls
 *  preprocess() if a new line must be read, preprocess() calls command(),
 *  which at his turn calls lex() to identify the token.
 *
 *  Global references: lptr     (altered)
 *                     pline    (altered)
 *                     freading (referred to only)
 */
SC_FUNC void preprocess(void)
{
  int iscommand;
  pass_stream_t *active_replay = sc_pass_stream.replaying ? &sc_pass_stream
                               : (pch_get_pass2_stream()->replaying ? pch_get_pass2_stream() : NULL);

  if (active_replay != NULL) {
    static int16_t last_replay_fid = -1;
    if (active_replay->read_cursor == 0)
      last_replay_fid = -1;
    do {
      int16_t fid = -1, fcur = 0;
      int32_t oline = 0;
      uint8_t lflags = 0, liflevel = 0;
      if (!cache_stream_next(active_replay, pline, sLINEMAX + 1, &fid, &fcur, &oline, &lflags, &liflevel)) {
        if (active_replay == pch_get_pass2_stream()) {
          pch_resume_after_pass2_replay(inpf_org, inpfname, get_sourcefile(0), &fline);
          iflevel = 0;
          skiplevel = 0;
          break; /* fall through to normal readline() for post-checkpoint lines */
        }
        freading = FALSE;
        pline[0] = '\0';
        lptr = pline;
        return;
      }
      if (fid >= 0 && fid != last_replay_fid) {
        const char *fn = diag_get_filename(fid);
        if (fn != NULL) {
          free(inpfname);
          inpfname = (char *)malloc(_MAX_PATH);
          if (inpfname != NULL) {
            strlcpy(inpfname, fn, _MAX_PATH);
            insert_dbgfile(inpfname);
            setfiledirect(inpfname);
            setfileconst(inpfname);
          }
        }
        last_replay_fid = fid;
      }
      fcurrent = fcur;
      fline = (int)oline;
      pline_was_expanded = (lflags & SLF_MACRO_EXPANDED) ? TRUE : FALSE;
      if (lflags & SLF_INDENT_NOWARN)
        indent_nowarn = TRUE;
      if (lflags & SLF_TERM) {
        lptr = term_expr;
        return;
      }
      if (lflags & SLF_EMPTY) {
        errorset(sRESET, 0);
        continue;
      }
      if (lflags & SLF_DIRECTIVE) {
        errorset(sRESET, 0);
        iflevel = (int)liflevel;
        skiplevel = (int)liflevel;
        lptr = pline;
        command();
        continue;
      }
      lptr = pline;
      return;
    } while (1);
  }

  if (!freading)
    return;
  do {
    uint8_t ifl_before = (uint8_t)(iflevel >= 0 && iflevel < 255 ? iflevel : 0);
    readline(pline);
    memcpy(raw_pline,pline,sLINEMAX+1);
    pline_was_expanded=FALSE;
    cur_span.macro_name[0]='\0';
    stripcomment(pline);  /* ??? no need for this when reading back from list file (in the second pass) */
    lptr=pline;           /* set "line pointer" to start of the parsing buffer */
    iscommand=command();
    if (iscommand!=CMD_NONE)
      errorset(sRESET,0); /* reset error flag ("panic mode") on empty line or directive */
    #if !defined NO_DEFINE
      if (iscommand==CMD_NONE) {
        assert(lptr!=term_expr);
        substallpatterns(pline,sLINEMAX);
        lptr=pline;       /* reset "line pointer" to start of the parsing buffer */
      } /* if */
    #endif
    {
      pass_stream_t *active_rec = sc_pass_stream.recording ? &sc_pass_stream
                                : (pch_get_pass2_stream()->recording ? pch_get_pass2_stream() : NULL);
      if (active_rec != NULL && freading) {
        int16_t fid = (int16_t)diag_register_file(inpfname);
        uint8_t ifl = ifl_before;
        if (iscommand==CMD_NONE) {
          uint8_t fl = pline_was_expanded ? SLF_MACRO_EXPANDED : 0;
          cache_stream_append(active_rec, pline, fid, fcurrent, fline, fl, ifl);
        } else if (iscommand==CMD_TERM && lptr==term_expr) {
          cache_stream_append(active_rec, NULL, fid, fcurrent, fline, SLF_TERM, ifl);
        } else if (iscommand==CMD_EMPTYLINE) {
          cache_stream_append(active_rec, NULL, fid, fcurrent, fline, SLF_EMPTY, ifl);
        } else if (iscommand==CMD_DIRECTIVE) {
          const unsigned char *p = pline;
          while (*p==' ' || *p=='\t') p++;
          if (*p=='#') p++;
          while (*p==' ' || *p=='\t') p++;
          if (strncmp((const char*)p,"define",6)!=0 &&
              strncmp((const char*)p,"undef",5)!=0 &&
              strncmp((const char*)p,"endinput",8)!=0 &&
              strncmp((const char*)p,"endscript",9)!=0 &&
              strncmp((const char*)p,"section",7)!=0) {
            cache_stream_append(active_rec, pline, fid, fcurrent, fline, SLF_DIRECTIVE | SLF_INDENT_NOWARN, ifl);
          } else {
            cache_stream_append(active_rec, NULL, fid, fcurrent, fline, SLF_EMPTY | SLF_INDENT_NOWARN, ifl);
          }
        } else if ((iscommand==CMD_IF || iscommand==CMD_CONDFALSE) &&
                   strstr((const char*)pline,"__addressof")!=NULL) {
          cache_stream_append(active_rec, pline, fid, fcurrent, fline, SLF_DIRECTIVE | SLF_INDENT_NOWARN, ifl);
        } else if (iscommand!=CMD_NONE) {
          cache_stream_append(active_rec, NULL, fid, fcurrent, fline, SLF_EMPTY | SLF_INDENT_NOWARN, ifl);
        }
      }
    }
    if (sc_status==statSECOND && freading
        && (iscommand==CMD_NONE || iscommand==CMD_EMPTYLINE || iscommand==CMD_DIRECTIVE))
    {
      listline++;
      if (fline!=listline) {
        listline=fline;
        setlinedirect(fline);
      } /* if */
      if (iscommand==CMD_EMPTYLINE)
        pc_writeasm(outf,"\n");
      else
        pc_writeasm(outf,(char*)pline);
    } /* if */
  } while (iscommand!=CMD_NONE && iscommand!=CMD_TERM && freading); /* enddo */
}

static const unsigned char *unpackedstring(const unsigned char *lptr,int *flags)
{
  const unsigned char *stringize;
  int instring=1;
  if (*flags & STRINGIZE)                 /* ignore leading spaces after the # */
    while (*lptr==' ' || *lptr=='\t')     /* this is as defines with parameters may add them */
      lptr++;                             /* when you use a space after , in a match pattern */
  while (*lptr!='\0') {
    if (*lptr=='\a') {
      lptr++;
      continue;
    } /* if */
    if (!instring) {
      if (*lptr=='\"') {
        instring=1;
      } else if (*lptr=='#') {
        while (*++lptr==' ' || *lptr=='\t');
        lptr--;
        instring=1;
        *flags |= STRINGIZE;
      } else if (*lptr==')' || *lptr==',' || *lptr=='}' || *lptr==';' ||
                 *lptr==':' || *lptr=='\r' || *lptr=='\n' ||
                 *lptr=='+' || *lptr=='=' || *lptr=='!' || *lptr=='[' || *lptr==']') {
        break;
      } else if (*lptr!=' ' && *lptr!='\t') {
        error(1,"-string end-","-identifier-");
        break;
      }
      lptr++;
      continue;
    }
    if (*flags & STRINGIZE) {
      stringize=lptr; /* check we're still in a valid stringize string */
      while (*stringize==' ' || *stringize=='\t')
        stringize++; /* find next non space */
      if (*stringize=='#') { /* new stringize string */
        lptr=stringize+1;
        while (*lptr==' ' || *lptr=='\t')
          lptr++;
        continue;
      } else if (*stringize=='\"') { /* new string */
        lptr=stringize+1;
        *flags &= ~STRINGIZE;
        continue;
      } else if (*stringize==',' || *stringize==')' || *stringize=='}' ||
                 *stringize==';') { /* end */
        lptr=stringize;
        break;
      } else if (*stringize=='\0') {
        lptr=stringize;
        *flags &= ~STRINGIZE; /* shouldn't happen - trigger an error */
        break;
      }
    } else {
      if (*lptr=='\"') {
        stringize=lptr++;
        instring=0;
        continue;
      } /* if (*flags & STRINGIZE) */
    }
    litadd(litchar(&lptr,*flags | UTF8MODE));  /* litchar() alters "lptr" */
  } /* while */
  litadd(0);

  if (*lptr==',' || *lptr==')' || *lptr=='}' || *lptr==';' ||
      *lptr==':' || *lptr=='\n' || *lptr=='\r' ||
      *lptr=='+' || *lptr=='=' || *lptr=='!' || *lptr=='[' || *lptr==']')
    lptr=stringize;           /* backtrack to end of last string for closing " */
  return lptr;
}

static const unsigned char *packedstring(const unsigned char *lptr,int *flags)
{
  int i;
  ucell val,c;
  const unsigned char *stringize;
  int instring=1;
  if (*flags & STRINGIZE)
    while (*lptr==' ' || *lptr=='\t')
      lptr++;

  i=sizeof(ucell)-(sCHARBITS/8); /* start at most significant byte */
  val=0;
  while (*lptr!='\0') {
    if (*lptr=='\a') {          /* ignore '\a' (which was inserted at a line concatenation) */
      lptr++;
      continue;
    } /* if */
    if (!instring) {
      if (*lptr=='\"') {
        instring=1;
      } else if (*lptr=='#') {
        while (*++lptr==' ' || *lptr=='\t');
        lptr--;
        instring=1;
        *flags |= STRINGIZE;
      } else if (*lptr==')' || *lptr==',' || *lptr=='}' || *lptr==';' ||
                 *lptr==':' || *lptr=='\r' || *lptr=='\n' ||
                 *lptr=='+' || *lptr=='=' || *lptr=='!' || *lptr=='[' || *lptr==']') {
        break;
      } else if (*lptr!=' ' && *lptr!='\t') {
        error(1,"-string end-","-identifier-");
        break;
      }
      lptr++;
      continue;
    }
    if (*flags & STRINGIZE) {
      stringize=lptr; /* check we're still in a valid stringize string */
      while (*stringize==' ' || *stringize=='\t')
        stringize++; /* find next non space */
      if (*stringize=='#') { /* new stringize string */
        lptr=stringize+1;
        while (*lptr==' ' || *lptr=='\t')
          lptr++;
        continue;
      } else if (*stringize=='\"') { /* new string */
        lptr=stringize+1;
        *flags &= ~STRINGIZE;
        continue;
      } else if (*stringize==',' || *stringize==')' || *stringize=='}' ||
                 *stringize==';') { /* end */
        lptr=stringize;
        break;
      } else if (*stringize=='\0') {
        lptr=stringize;
        *flags &= ~STRINGIZE; /* shouldn't happen - trigger an error */
        break;
      }
    } else {
      if (*lptr=='\"') {
        stringize=lptr++;
        instring=0;
        continue;
      } /* if (*flags & STRINGIZE) */
    }
    c=litchar(&lptr,*flags);     /* litchar() alters "lptr" */
    if (c>=(ucell)(1 << sCHARBITS))
      error(43);                /* character constant exceeds range */
    val |= (c << 8*i);
    if (i==0) {
      litadd(val);
      val=0;
    } /* if */
    i=(i+sizeof(ucell)-(sCHARBITS/8)) % sizeof(ucell);
  } /* while */
  /* save last code; make sure there is at least one terminating zero character */
  if (i!=(int)(sizeof(ucell)-(sCHARBITS/8)))
    litadd(val);        /* at least one zero character in "val" */
  else
    litadd(0);          /* add full cell of zeros */

  if (*lptr==',' || *lptr==')' || *lptr=='}' || *lptr==';' ||
      *lptr==':' || *lptr=='\n' || *lptr=='\r')
    lptr=stringize;     /* backtrack to end of last string for closing " */
  return lptr;
}

/*  lex(lexvalue,lexsym)        Lexical Analysis
 *
 *  lex() first deletes leading white space, then checks for multi-character
 *  operators, keywords (including most compiler directives), numbers,
 *  labels, symbols and literals (literal characters are converted to a number
 *  and are returned as such). If every check fails, the line must contain
 *  a single-character operator. So, lex() returns this character. In the other
 *  case (something did match), lex() returns the number of the token. All
 *  these tokens have been assigned numbers above 255.
 *
 *  Some tokens have "attributes":
 *     tNUMBER        the value of the number is return in "lexvalue".
 *     tRATIONAL      the value is in IEEE 754 encoding or in fixed point
 *                    encoding in "lexvalue".
 *     tSYMBOL        the first sNAMEMAX characters of the symbol are
 *                    stored in a buffer, a pointer to this buffer is
 *                    returned in "lexsym".
 *     tLABEL         the first sNAMEMAX characters of the label are
 *                    stored in a buffer, a pointer to this buffer is
 *                    returned in "lexsym".
 *     tSTRING        the string is stored in the literal pool, the index
 *                    in the literal pool to this string is stored in
 *                    "lexvalue".
 *
 *  lex() stores all information (the token found and possibly its attribute)
 *  in global variables. This allows a token to be examined twice. If "_pushed"
 *  is true, this information is returned.
 *
 *  Global references: lptr          (altered)
 *                     fline         (referred to only)
 *                     litidx        (referred to only)
 *                     _lextok, _lexval, _lexstr
 *                     _pushed
 */

static int _pushed;
static int _lextok;
static cell _lexval;
static char _lexstr[sLINEMAX+1];
static int _lexnewline;

SC_FUNC void lexinit(void)
{
  stkidx=0;             /* index for pushstk() and popstk() */
  iflevel=0;            /* preprocessor: nesting of "#if" is currently 0 */
  skiplevel=0;          /* preprocessor: not currently skipping */
  icomment=0;           /* currently not in a multiline comment */
  _pushed=FALSE;        /* no token pushed back into lex */
  _lexnewline=FALSE;
}

char *sc_tokens[] = {
         "*=", "/=", "%=", "+=", "-=", "<<=", ">>>=", ">>=", "&=", "^=", "|=",
         "||", "&&", "==", "!=", "<=", ">=", "<<", ">>>", ">>", "++", "--",
         "...", "..", "::",
         "__addressof", "assert", "*begin", "break", "case", "char", "const", "continue",
         "default", "defined", "do", "else", "__emit", "*end", "enum", "exit", "for",
         "forward", "goto", "if", "__inline", "namespace", "native", "new", "operator", "public", "return", "sizeof",
         "sleep", "state", "static", "stock", "switch", "tagof", "*then", "using", "while",
         "#assert", "#define", "#else", "#elseif", "#emit", "#endif", "#endinput",
         "#endscript", "#error", "#file", "#if", "#include", "#line", "#pragma",
         "#tryinclude", "#undef", "#warning",
         ";", ";", "-integer value-", "-rational value-", "-identifier-",
         "-label-", "-string-",
         "-any value-", "-numeric value-", "-data offset-", "-local variable-",
         "-reference-", "-function-", "-native function-", "-nonnegative integer-"
       };

static void update_cur_span(const unsigned char *tok_start,const unsigned char *tok_end)
{
  cur_span.file_id=diag_register_file(inpfname);
  cur_span.line=fline;
  if (!pline_was_expanded && tok_start>=pline && tok_end>=tok_start) {
    cur_span.col_start=(int)(tok_start-pline)+1;
    cur_span.col_end=(int)(tok_end-pline)+1;
  } else {
    cur_span.col_start=0;
    cur_span.col_end=0;
  }
  cur_span.is_macro=pline_was_expanded;
  cur_span.macro_file_id=-1;
  cur_span.macro_line=0;
  if (!pline_was_expanded)
    cur_span.macro_name[0]='\0';
}

SC_FUNC int lex(cell *lexvalue,char **lexsym)
{
  int i,toolong,newline,stringflags;
  char **tokptr;
  const unsigned char *starttoken;

  if (_pushed) {
    _pushed=FALSE;      /* reset "_pushed" flag */
    *lexvalue=_lexval;
    *lexsym=_lexstr;
    return _lextok;
  } /* if */

  _lextok=0;            /* preset all values */
  _lexval=0;
  _lexstr[0]='\0';
  *lexvalue=_lexval;
  *lexsym=_lexstr;
  _lexnewline=FALSE;
  if (!freading)
    return 0;

  newline= (lptr==pline);       /* does lptr point to start of line buffer */
  while (*lptr<=' ') {          /* delete leading white space */
    if (*lptr=='\0') {
      preprocess();             /* preprocess resets "lptr" */
      if (!freading)
        return 0;
      if (lptr==term_expr)      /* special sequence to terminate a pending expression */
        return (_lextok=tENDEXPR);
      _lexnewline=TRUE;         /* set this after preprocess(), because
                                 * preprocess() calls lex() recursively */
      newline=TRUE;
    } else {
      lptr+=1;
    } /* if */
  } /* while */
  if (newline) {
    stmtindent=0;
    for (i=0; i<(int)(lptr-pline); i++)
      if (pline[i]=='\t' && sc_tabsize>0)
        stmtindent += (int)(sc_tabsize - (stmtindent+sc_tabsize) % sc_tabsize);
      else
        stmtindent++;
  } /* if */

  starttoken=lptr;      /* save start pointer for span & documentation string */
  i=tFIRST;
  tokptr=sc_tokens;
  while (i<=tMIDDLE) {  /* match multi-character operators */
    if (*lptr==**tokptr && match(*tokptr,FALSE)) {
      _lextok=i;
      update_cur_span(starttoken,lptr);
      if (pc_docexpr)   /* optionally concatenate to documentation string */
        insert_autolist(*tokptr);
      return _lextok;
    } /* if */
    i+=1;
    tokptr+=1;
  } /* while */
  while (i<=tLAST) {    /* match reserved words and compiler directives */
    if (*lptr==**tokptr && match(*tokptr,TRUE)) {
      _lextok=i;
      update_cur_span(starttoken,lptr);
      errorset(sRESET,0); /* reset error flag (clear the "panic mode")*/
      if (pc_docexpr)   /* optionally concatenate to documentation string */
        insert_autolist(*tokptr);
      return _lextok;
    } /* if */
    i+=1;
    tokptr+=1;
  } /* while */

  starttoken=lptr;      /* save start pointer (for concatenating to documentation string) */
  if ((i=number(&_lexval,lptr))!=0) {   /* number */
    _lextok=tNUMBER;
    *lexvalue=_lexval;
    lptr+=i;
  } else if ((i=ftoi(&_lexval,lptr))!=0) {
    _lextok=tRATIONAL;
    *lexvalue=_lexval;
    lptr+=i;
  } else if (alpha(*lptr)) {            /* symbol or label */
    /*  Note: only sNAMEMAX characters are significant. The compiler
     *        generates a warning if a symbol exceeds this length.
     */
    _lextok=tSYMBOL;
    i=0;
    toolong=0;
    while (alphanum(*lptr)){
      _lexstr[i]=*lptr;
      lptr+=1;
      if (i<pc_namemax)
        i+=1;
      else
        toolong=1;
    } /* while */
    _lexstr[i]='\0';
    if (toolong)
      error(200,_lexstr,pc_namemax);  /* symbol too long, truncated to pc_namemax chars */
    if (_lexstr[0]==PUBLIC_CHAR && _lexstr[1]=='\0') {
      _lextok=PUBLIC_CHAR;  /* '@' all alone is not a symbol, it is an operator */
    } else if (_lexstr[0]=='_' && _lexstr[1]=='\0') {
      _lextok='_';      /* '_' by itself is not a symbol, it is a placeholder */
    } /* if */
    if (*lptr==':' && *(lptr+1)!=':' && _lextok!=PUBLIC_CHAR) {
      if (sc_allowtags) {
        _lextok=tLABEL; /* it wasn't a normal symbol, it was a label/tagname */
        lptr+=1;        /* skip colon */
      } else if (find_constval(&tagname_tab,_lexstr,0)!=NULL) {
        /* this looks like a tag override (because a tag with this name
         * exists), but tags are not allowed right now, so it is probably an
         * error
         */
        error(220);
      } /* if */
    } /* if */
    } else if (*lptr=='\"' || *lptr=='#' || (*lptr==sc_ctrlchar && (*(lptr+1)=='\"' || *(lptr+1)=='#')))
  {                                     /* unpacked string literal */
    _lextok=tSTRING;
    stringflags=(*lptr==sc_ctrlchar) ? RAWMODE : 0;
    stringflags|=(*lptr=='#' || (*lptr==sc_ctrlchar && *(lptr+1)=='#')) ? STRINGIZE : 0;
    *lexvalue=_lexval=litidx;
    lptr+=1;            /* skip double quote */
    if ((stringflags & RAWMODE)!=0)
      lptr+=1;          /* skip "escape" character too */
    lptr=sc_packstr ? packedstring(lptr,&stringflags) : unpackedstring(lptr,&stringflags);
    if (*lptr=='\"')
      lptr+=1;          /* skip final quote */
    else if (!(stringflags & STRINGIZE))
      error(37);        /* invalid (non-terminated) string */
  } else if ((*lptr=='!' && (*(lptr+1)=='\"' || *(lptr+1)=='#'))
             || (*lptr=='!' && *(lptr+1)==sc_ctrlchar && (*(lptr+2)=='\"'  || *(lptr+2)=='#'))
             || (*lptr==sc_ctrlchar && *(lptr+1)=='!' && (*(lptr+2)=='\"'  || *(lptr+2)=='#')))
  {                                     /* packed string literal */
    _lextok=tSTRING;
    stringflags=0;
    if (*lptr==sc_ctrlchar || *(lptr+1)==sc_ctrlchar) {
      stringflags=RAWMODE;
      if (*(lptr+2)=='#')
        stringflags |= STRINGIZE;
    } else if (*(lptr+1)=='#') {
      stringflags = STRINGIZE;
    }
    *lexvalue=_lexval=litidx;
    lptr+=2;            /* skip exclamation point and double quote */
    if ((stringflags & RAWMODE)!=0)
      lptr+=1;          /* skip "escape" character too */
    lptr=sc_packstr ? unpackedstring(lptr,&stringflags) : packedstring(lptr,&stringflags);
    if (*lptr=='\"')
      lptr+=1;          /* skip final quote */
    else if (!(stringflags & STRINGIZE))
      error(37);        /* invalid (non-terminated) string */
  } else if (*lptr=='\'') {             /* character literal */
    lptr+=1;            /* skip quote */
    _lextok=tNUMBER;
    *lexvalue=_lexval=litchar(&lptr,UTF8MODE);
    if (*lptr=='\'')
      lptr+=1;          /* skip final quote */
    else
      error(27);        /* invalid character constant (must be one character) */
  } else if (*lptr==';') {      /* semicolumn resets "error" flag */
    _lextok=';';
    lptr+=1;
    errorset(sRESET,0); /* reset error flag (clear the "panic mode")*/
  } else {
    _lextok=*lptr;      /* if every match fails, return the character */
    lptr+=1;            /* increase the "lptr" pointer */
  } /* if */

  update_cur_span(starttoken,lptr);
  if (pc_docexpr) {     /* optionally concatenate to documentation string */
    char *docstr=(char*)malloc(((int)(lptr-starttoken)+1)*sizeof(char));
    if (docstr!=NULL) {
      strlcpy(docstr,(char*)starttoken,(int)(lptr-starttoken)+1);
      insert_autolist(docstr);
      free(docstr);
    } /* if */
  } /* if */
  return _lextok;
}

/*  lexpush
 *
 *  Pushes a token back, so the next call to lex() will return the token
 *  last examined, instead of a new token.
 *
 *  Only one token can be pushed back.
 *
 *  In fact, lex() already stores the information it finds into global
 *  variables, so all that is to be done is set a flag that informs lex()
 *  to read and return the information from these variables, rather than
 *  to read in a new token from the input file.
 */
SC_FUNC void lexpush(void)
{
  assert(_pushed==FALSE);
  _pushed=TRUE;
}

/*  lexclr
 *
 *  Sets the variable "_pushed" to 0 to make sure lex() will read in a new
 *  symbol (a not continue with some old one). This is required upon return
 *  from Assembler mode, and in a few cases after detecting an syntax error.
 */
SC_FUNC void lexclr(int clreol)
{
  _pushed=FALSE;
  if (clreol) {
    lptr=(unsigned char*)strchr((char*)pline,'\0');
    assert(lptr!=NULL);
  } /* if */
}

/*  matchtoken
 *
 *  This routine is useful if only a simple check is needed. If the token
 *  differs from the one expected, it is pushed back.
 *  This function returns 1 for "token found" and 2 for "implied statement
 *  termination token" found --the statement termination is an end of line in
 *  an expression where there is no pending operation. Such an implied token
 *  (i.e. not present in the source code) should not be pushed back, which is
 *  why it is sometimes important to distinguish the two.
 */
SC_FUNC int matchtoken(int token)
{
  cell val;
  char *str;
  int tok;

  tok=lex(&val,&str);
  if (tok==token || (token==tTERM && (tok==';' || tok==tENDEXPR))) {
    return 1;
  } else if (!sc_needsemicolon && token==tTERM && (_lexnewline || !freading)) {
    /* Push "tok" back, because it is the token following the implicit statement
     * termination (newline) token.
     */
    lexpush();
    return 2;
  } else {
    lexpush();
    return 0;
  } /* if */
}

/*  tokeninfo
 *
 *  Returns additional information of a token after using "matchtoken()"
 *  or needtoken(). It does no harm using this routine after a call to
 *  "lex()", but lex() already returns the same information.
 *
 *  The token itself is the return value. Normally, this one is already known.
 */
SC_FUNC int tokeninfo(cell *val,char **str)
{
  /* if the token was pushed back, tokeninfo() returns the token and
   * parameters of the *next* token, not of the *current* token.
   */
  assert(!_pushed);
  *val=_lexval;
  *str=_lexstr;
  return _lextok;
}

/*  needtoken
 *
 *  This routine checks for a required token and gives an error message if
 *  it isn't there (and returns 0/FALSE in that case). Like function matchtoken(),
 *  this function returns 1 for "token found" and 2 for "statement termination
 *  token" found; see function matchtoken() for details.
 *
 *  Global references: _lextok;
 */
SC_FUNC int needtoken(int token)
{
  char s1[20],s2[20];
  int t;

  if ((t=matchtoken(token))!=0) {
    return t;
  } else {
    /* token already pushed back */
    assert(_pushed);
    if (token<256)
      sprintf(s1,"%c",(char)token);        /* single character token */
    else
      strcpy(s1,sc_tokens[token-tFIRST]);  /* multi-character symbol */
    if (!freading)
      strcpy(s2,"-end of file-");
    else if (_lextok<256)
      sprintf(s2,"%c",(char)_lextok);
    else
      strcpy(s2,sc_tokens[_lextok-tFIRST]);
    error(1,s1,s2);     /* expected ..., but found ... */
    return FALSE;
  } /* if */
}

/*  match
 *
 *  Compares a series of characters from the input file with the characters
 *  in "st" (that contains a token). If the token on the input file matches
 *  "st", the input file pointer "lptr" is adjusted to point to the next
 *  token, otherwise "lptr" remains unaltered.
 *
 *  If the parameter "end: is true, match() requires that the first character
 *  behind the recognized token is non-alphanumeric.
 *
 *  Global references: lptr   (altered)
 */
static int match(char *st,int end)
{
  int k;
  const unsigned char *ptr;

  k=0;
  ptr=lptr;
  while (st[k]) {
    if ((unsigned char)st[k]!=*ptr)
      return 0;
    k+=1;
    ptr+=1;
  } /* while */
  if (end) {            /* symbol must terminate with non-alphanumeric char */
    if (alphanum(*ptr))
      return 0;
  } /* if */
  lptr=ptr;     /* match found, skip symbol */
  return 1;
}

static void chk_grow_litq(void)
{
  if (litidx>=litmax) {
    cell *p;

    litmax+=sDEF_LITMAX;
    p=(cell *)realloc(litq,litmax*sizeof(cell));
    if (p==NULL)
      error(102,"literal table");   /* literal table overflow (fatal error) */
    litq=p;
  } /* if */
}

/*  litadd
 *
 *  Adds a value at the end of the literal queue. The literal queue is used
 *  for literal strings used in functions and for initializing array variables.
 *
 *  Global references: litidx  (altered)
 *                     litq    (altered)
 */
SC_FUNC void litadd(cell value)
{
  chk_grow_litq();
  assert(litidx<litmax);
  litq[litidx++]=value;
}

/*  litinsert
 *
 *  Inserts a value into the literal queue. This is sometimes necessary for
 *  initializing multi-dimensional arrays.
 *
 *  Global references: litidx  (altered)
 *                     litq    (altered)
 */
SC_FUNC void litinsert(cell value,int pos)
{
  chk_grow_litq();
  assert(litidx<litmax);
  assert(pos>=0 && pos<=litidx);
  memmove(litq+(pos+1),litq+pos,(litidx-pos)*sizeof(cell));
  litidx++;
  litq[pos]=value;
}

/*  litchar
 *
 *  Return current literal character and increase the pointer to point
 *  just behind this literal character.
 *
 *  Note: standard "escape sequences" are suported, but the backslash may be
 *        replaced by another character; the syntax '\ddd' is supported,
 *        but ddd must be decimal!
 */
static cell litchar(const unsigned char **lptr,int flags)
{
  cell c=0;
  const unsigned char *cptr;

  cptr=*lptr;
  if ((flags & RAWMODE)!=0 || *cptr!=sc_ctrlchar) {  /* no escape character */
    #if !defined NO_UTF8
      if (sc_is_utf8 && (flags & UTF8MODE)!=0) {
        c=get_utf8_char(cptr,&cptr);
        assert(c>=0);   /* file was already scanned for conformance to UTF-8 */
      } else {
    #endif
      #if !defined NO_CODEPAGE
        c=cp_translate(cptr,&cptr);
      #else
        c=*cptr;
        cptr+=1;
      #endif
    #if !defined NO_UTF8
      } /* if */
    #endif
  } else {
    cptr+=1;
    if (*cptr==sc_ctrlchar) {
      c=*cptr;          /* \\ == \ (the escape character itself) */
      cptr+=1;
    } else {
      switch (*cptr) {
      case 'a':         /* \a == audible alarm */
        c=7;
        cptr+=1;
        break;
      case 'b':         /* \b == backspace */
        c=8;
        cptr+=1;
        break;
      case 'e':         /* \e == escape */
        c=27;
        cptr+=1;
        break;
      case 'f':         /* \f == form feed */
        c=12;
        cptr+=1;
        break;
      case 'n':         /* \n == NewLine character */
        c=10;
        cptr+=1;
        break;
      case 'r':         /* \r == carriage return */
        c=13;
        cptr+=1;
        break;
      case 't':         /* \t == horizontal TAB */
        c=9;
        cptr+=1;
        break;
      case 'v':         /* \v == vertical TAB */
        c=11;
        cptr+=1;
        break;
      case 'x':
        cptr+=1;
        c=0;
        while (ishex(*cptr)) {
          if (isdigit(*cptr))
            c=(c<<4)+(*cptr-'0');
          else
            c=(c<<4)+(tolower(*cptr)-'a'+10);
          cptr++;
        } /* while */
        if (*cptr==';')
          cptr++;       /* swallow a trailing ';' */
        break;
      case '\'':        /* \' == ' (single quote) */
      case '"':         /* \" == " (single quote) */
      case '%':         /* \% == % (percent) */
        c=*cptr;
        cptr+=1;
        break;
      case '#':
      case ',':
      case ';':
      case ')':
      case '}':
        if (flags & STRINGIZE) {
          c=*cptr;
          cptr+=1;
        } else {
          error(27);    /* invalid character constant - only valid in stringize */
        }
        break;
      default:
        if (isdigit(*cptr)) {   /* \ddd */
          c=0;
          while (*cptr>='0' && *cptr<='9')  /* decimal! */
            c=c*10 + *cptr++ - '0';
          if (*cptr==';')
            cptr++;     /* swallow a trailing ';' */
        } else {
          error(27);    /* invalid character constant */
        } /* if */
      } /* switch */
    } /* if */
  } /* if */
  *lptr=cptr;
  assert(c>=0);
  return c;
}

/*  alpha
 *
 *  Test if character "c" is alphabetic ("a".."z"), an underscore ("_")
 *  or an "at" sign ("@"). The "@" is an extension to standard C.
 */
static int alpha(char c)
{
  return (isalpha(c) || c=='_' || c==PUBLIC_CHAR);
}

/*  alphanum
 *
 *  Test if character "c" is alphanumeric ("a".."z", "0".."9", "_" or "@")
 */
SC_FUNC int alphanum(char c)
{
  return (alpha(c) || isdigit(c));
}

/*  ishex
 *
 *  Test if character "c" is a hexadecimal digit ("0".."9" or "a".."f").
 */
SC_FUNC int ishex(char c)
{
  return (c>='0' && c<='9') || (c>='a' && c<='f') || (c>='A' && c<='F');
}

static uint32_t murmurhash2_aligned(const void *key,int len,uint32_t seed)
{
  /* Based on public domain code by Austin Appleby.
   * https://github.com/aappleby/smhasher/blob/master/src/MurmurHash2.cpp
   */
  #define MIX(h,k,m) { k *= m; k ^= k >> r; k *= m; h *= m; h ^= k; }

  const uint32_t m=0x5bd1e995;
  const int r=24;
  const unsigned char *data=(const unsigned char *)key;
  uint32_t h=seed ^ len;
  int align=(int)(size_t)data & 3;
  int sl,sr;

  if (align && (len>=4)) {
    // Pre-load the temp registers
    uint32_t t=0,d=0;

    switch (align) {
      case 1: t |= data[2] << 16;
      case 2: t |= data[1] << 8;
      case 3: t |= data[0];
    } /* switch */

    t <<= (8*align);

    data += 4-align;
    len -= 4-align;

    sl=8*(4-align);
    sr=8*align;

    // Mix
    while (len>=4) {
      uint32_t k;

      d=*(uint32_t *)data;
      t=(t >> sr) | (d << sl);

      k=t;

      MIX(h,k,m);

      t=d;

      data += 4;
      len -= 4;
    } /* while */

    // Handle leftover data in temp registers
    d=0;
    if (len>=align) {
      uint32_t k;

      switch (align) {
      case 3: d |= data[2] << 16;
      case 2: d |= data[1] << 8;
      case 1: d |= data[0];
      } /* switch */

      k=(t >> sr) | (d << sl);
      MIX(h,k,m);

      data += align;
      len -= align;

      //----------
      // Handle tail bytes
      switch (len) {
      case 3: h ^= data[2] << 16;
      case 2: h ^= data[1] << 8;
      case 1: h ^= data[0];
          h *= m;
      } /* switch */
    } else {
      switch (len) {
      case 3: d |= data[2] << 16;
      case 2: d |= data[1] << 8;
      case 1: d |= data[0];
      case 0: h ^= (t >> sr) | (d << sl);
          h *= m;
      } /* switch */
    } /* if */

    h ^= h >> 13;
    h *= m;
    h ^= h >> 15;

    return h;
  } else {
    while (len>=4) {
      uint32_t k=*(uint32_t *)data;

      MIX(h,k,m);

      data += 4;
      len -= 4;
    } /* while */

    //----------
    // Handle tail bytes
    switch (len) {
    case 3: h ^= data[2] << 16;
    case 2: h ^= data[1] << 8;
    case 1: h ^= data[0];
        h *= m;
    } /* switch */

    h ^= h >> 13;
    h *= m;
    h ^= h >> 15;

    return h;
  } /* if */

  #undef MIX
}

#define namehash(name) \
        (HASHTABLE_U64)murmurhash2_aligned(name,strlen(name),0)

static void symbol_cache_add(symbol *sym)
{
  const HASHTABLE_U64 key=namehash(sym->name);
  symbol **pcache_sym=(symbol **)hashtable_find(&symbol_cache_ht,key);
  symbol *cache_sym;

  if (pcache_sym==NULL) {
    if (hashtable_insert(&symbol_cache_ht,key,&sym)==0)
      error(103);       /* insufficient memory */
    return;
  } /* if */
  cache_sym=*pcache_sym;
  while (cache_sym->htnext!=NULL)
    cache_sym=cache_sym->htnext;
  cache_sym->htnext=sym;
}

SC_FUNC void sc_symbol_cache_add(symbol *sym)
{
  symbol_cache_add(sym);
}

static void symbol_cache_remove(symbol *sym)
{
  const HASHTABLE_U64 key=namehash(sym->name);
  symbol **pcache_sym;
  symbol *cache_sym=NULL;
  symbol *parent_cache_sym=NULL;

  pcache_sym=(symbol **)hashtable_find(&symbol_cache_ht,key);
  if (pcache_sym!=NULL)
    cache_sym=*pcache_sym;
  for ( ;; ) {
    if (cache_sym==NULL)
      return;
    if (cache_sym==sym)
      break;
    parent_cache_sym=cache_sym;
    cache_sym=cache_sym->htnext;
  } /* for */

  if (parent_cache_sym==NULL) {
    if (cache_sym->htnext==NULL)
      hashtable_remove(&symbol_cache_ht,key);
    else
      *pcache_sym=cache_sym->htnext;
  } else {
    parent_cache_sym->htnext=cache_sym->htnext;
  } /* if */
}

/* The local variable table must be searched backwards, so that the deepest
 * nesting of local variables is searched first. The simplest way to do
 * this is to insert all new items at the head of the list.
 * In the global list, the symbols are kept in sorted order, so that the
 * public functions are written in sorted order.
 */
static symbol *add_symbol(symbol *root,symbol *entry,int sort)
{
  symbol *newsym;

  if (sort)
    while (root->next!=NULL && strcmp(entry->name,root->next->name)>0)
      root=root->next;

  if ((newsym=(symbol *)malloc(sizeof(symbol)))==NULL) {
    error(103);
    return NULL;
  } /* if */
  memcpy(newsym,entry,sizeof(symbol));
  newsym->next=root->next;
  root->next=newsym;
  newsym->htnext=NULL;
  if (newsym->vclass==sGLOBAL)
    symbol_cache_add(newsym);
  return newsym;
}

static void free_symbol(symbol *sym)
{
  arginfo *arg;

  /* free all sub-symbol allocated memory blocks, depending on the
   * kind of the symbol
   */
  assert(sym!=NULL);
  if (sym->is_inline_func && sym->mangled_sym != NULL) {
    /* sym is local alias for an inline function; dim.arglist and capture_list belong to mangled_sym */
    assert(sym->refer!=NULL);
    free(sym->refer);
    free(sym->documentation);
    free(sym);
    return;
  }
  if (sym->ident==iFUNCTN) {
    /* run through the argument list; "default array" arguments
     * must be freed explicitly; the tag list must also be freed */
    assert(sym->dim.arglist!=NULL);
    for (arg=sym->dim.arglist; arg->ident!=0; arg++) {
      if (arg->ident==iREFARRAY && arg->hasdefault)
        free(arg->defvalue.array.data);
      else if (arg->ident==iVARIABLE
               && ((arg->hasdefault & uSIZEOF)!=0 || (arg->hasdefault & uTAGOF)!=0))
        free(arg->defvalue.size.symname);
      assert(arg->tags!=NULL);
      free(arg->tags);
    } /* for */
    free(sym->dim.arglist);
    if (sym->states!=NULL) {
      delete_consttable(sym->states);
      free(sym->states);
    } /* if */
  } else if (sym->ident==iVARIABLE || sym->ident==iARRAY) {
    if (sym->states!=NULL) {
      delete_consttable(sym->states);
      free(sym->states);
    } /* if */
  } else if (sym->ident==iCONSTEXPR && (sym->usage & uENUMROOT)==uENUMROOT) {
    /* free the constant list of an enum root */
    assert(sym->dim.enumlist!=NULL);
    delete_consttable(sym->dim.enumlist);
    free(sym->dim.enumlist);
  } /* if */
  assert(sym->refer!=NULL);
  free(sym->refer);
  free(sym->documentation);
  if (sym->capture_list!=NULL) {
    capture_item_t *item = sym->capture_list;
    while (item!=NULL) {
      capture_item_t *next = item->next;
      free(item);
      item = next;
    }
    sym->capture_list=NULL;
  }
  if (sym->vclass==sGLOBAL)
    symbol_cache_remove(sym);
  free(sym);
}

SC_FUNC void delete_symbol(symbol *root,symbol *sym)
{
  /* find the symbol and its predecessor
   * (this function assumes that you will never delete a symbol that is not
   * in the table pointed at by "root")
   */
  assert(root!=sym);
  while (root->next!=sym) {
    root=root->next;
    assert(root!=NULL);
  } /* while */

  /* unlink it, then free it */
  root->next=sym->next;
  free_symbol(sym);
}

SC_FUNC void delete_symbols(symbol *root,int level,int delete_labels,int delete_functions)
{
  symbol *sym,*parent_sym;
  constvalue *stateptr;
  int mustdelete;

  /* erase only the symbols with a deeper nesting level than the
   * specified nesting level */
  while (root->next!=NULL) {
    sym=root->next;
    if (sym->compound<level)
      break;
    switch (sym->ident) {
    case iLABEL:
      mustdelete=delete_labels;
      break;
    case iVARIABLE:
    case iARRAY:
      /* do not delete global variables if functions are preserved */
      mustdelete=delete_functions;
      break;
    case iREFERENCE:
      /* always delete references (only exist as function parameters) */
      mustdelete=TRUE;
      break;
    case iREFARRAY:
      /* a global iREFARRAY symbol is the return value of a function: delete
       * this only if "globals" must be deleted; other iREFARRAY instances
       * (locals) are also deleted
       */
      mustdelete=delete_functions;
      for (parent_sym=sym->parent; parent_sym!=NULL && parent_sym->ident!=iFUNCTN; parent_sym=parent_sym->parent)
        assert(parent_sym->ident==iREFARRAY);
      assert(parent_sym==NULL || (parent_sym->ident==iFUNCTN && parent_sym->parent==NULL));
      if (parent_sym==NULL || parent_sym->ident!=iFUNCTN)
        mustdelete=TRUE;
      break;
    case iCONSTEXPR:
      /* delete constants, except predefined constants */
      mustdelete=delete_functions || (sym->usage & uPREDEF)==0;
      break;
    case iFUNCTN:
      /* optionally preserve globals (variables & functions), but
       * NOT native functions
       */
      mustdelete=delete_functions || (sym->usage & uNATIVE)!=0;
      assert(sym->parent==NULL);
      break;
    case iARRAYCELL:
    case iARRAYCHAR:
    case iEXPRESSION:
    case iVARARGS:
    default:
      assert(0);
      break;
    } /* switch */
    if (mustdelete && (sym->flags & flagPREDEF)==0) {
      root->next=sym->next;
      free_symbol(sym);
    } else {
      /* if the function was prototyped, but not implemented in this source,
       * mark it as such, so that its use can be flagged
       */
      if (sym->ident==iFUNCTN && (sym->usage & uDEFINE)==0)
        sym->usage |= uMISSING;
      if ((sym->ident==iFUNCTN || sym->ident==iVARIABLE || sym->ident==iARRAY)
          && (sym->flags & flagPREDEF)==0)
        sym->usage &= ~uDEFINE; /* clear "defined" flag */
      /* set all states as "undefined" too */
      if (sym->states!=NULL)
        for (stateptr=sym->states->first; stateptr!=NULL; stateptr=stateptr->next)
          stateptr->value=0;
      /* for user defined operators, also remove the "prototyped" flag, as
       * user-defined operators *must* be declared before use
       */
      if (sym->ident==iFUNCTN && !alpha(*sym->name))
        sym->usage &= ~uPROTOTYPED;
      root=sym;                 /* skip the symbol */
    } /* if */
  } /* while */
}

SC_FUNC void rename_symbol(symbol *sym,const char *newname)
{
  const int isglobal=(sym->vclass==sGLOBAL);

  if (isglobal)
    symbol_cache_remove(sym);
  strcpy(sym->name,newname);
  if (isglobal)
    symbol_cache_add(sym);
}

static symbol *find_symbol(const symbol *root,const char *name,int fnumber,int automaton,int *cmptag)
{
  symbol *firstmatch=NULL;
  symbol *sym=root->next;
  int count=0;
  const int is_global=(root==&glbtab);

  if (is_global) {
    symbol **pcache_sym=(symbol **)hashtable_find(&symbol_cache_ht,namehash(name));
    sym=(pcache_sym!=NULL) ? *pcache_sym : NULL;
  } /* if */

  while (sym!=NULL) {
    if ( (is_global || strcmp(name,sym->name)==0)           /* check name */
        && (sym->parent==NULL || sym->ident==iCONSTEXPR)    /* sub-types (hierarchical types) are skipped, except for enum fields */
        && (sym->fnumber<0 || sym->fnumber==fnumber))       /* check file number for scope */
    {
      assert(sym->states==NULL || sym->states->first!=NULL); /* first element of the state list is the "root" */
      if (sym->ident==iFUNCTN
          || (automaton<0 && sym->states==NULL)
          || (automaton>=0 && sym->states!=NULL && state_getfsa(sym->states->first->index)==automaton))
      {
        if (cmptag==NULL && sym->fnumber==fnumber)
          return sym;     /* return first match */
        /* return closest match or first match; count number of matches */
        if (firstmatch==NULL)
          firstmatch=sym;
        if (cmptag!=NULL && *cmptag==0)
          count++;
        if (cmptag!=NULL && *cmptag==sym->tag) {
          firstmatch=sym; /* good match found */
          if (sym->fnumber==fnumber)
            break;
        } /* if */
      } /* if */
    } /* if */
    sym=(is_global) ? sym->htnext : sym->next;
  } /* while */
  if (cmptag!=NULL && firstmatch!=NULL) {
    if (*cmptag==0)
      *cmptag=count;
    else
      *cmptag=1;          /* set number of matches to 1 */
  } /* if */
  return firstmatch;
}

static symbol *find_symbol_child(const symbol *root,const symbol *sym)
{
  if (sym->child && sym->child->parent==sym)
    return sym->child;
  return NULL;
}

/* Adds "bywhom" to the list of referrers of "entry". Typically,
 * bywhom will be the function that uses a variable or that calls
 * the function.
 */
SC_FUNC int refer_symbol(symbol *entry,symbol *bywhom)
{
  int count;

  assert(bywhom!=NULL);         /* it makes no sense to add a "void" referrer */
  assert(entry!=NULL);
  assert(entry->refer!=NULL);

  /* see if it is already there */
  for (count=0; count<entry->numrefers && entry->refer[count]!=bywhom; count++)
    /* nothing */;
  if (count<entry->numrefers) {
    assert(entry->refer[count]==bywhom);
    return TRUE;
  } /* if */

  /* see if there is an empty spot in the referrer list */
  for (count=0; count<entry->numrefers && entry->refer[count]!=NULL; count++)
    /* nothing */;
  assert(count <= entry->numrefers);
  if (count==entry->numrefers) {
    symbol **refer;
    int newsize=2*entry->numrefers;
    assert(newsize>0);
    /* grow the referrer list */
    refer=(symbol**)realloc(entry->refer,newsize*sizeof(symbol*));
    if (refer==NULL)
      return FALSE;             /* insufficient memory */
    /* initialize the new entries */
    entry->refer=refer;
    for (count=entry->numrefers; count<newsize; count++)
      entry->refer[count]=NULL;
    count=entry->numrefers;     /* first empty spot */
    entry->numrefers=newsize;
  } /* if */

  /* add the referrer */
  assert(entry->refer[count]==NULL);
  entry->refer[count]=bywhom;
  return TRUE;
}

SC_FUNC void markusage(symbol *sym,int usage)
{
  assert(sym!=NULL);
  sym->usage |= (char)usage;
  if ((usage & uWRITTEN)!=0)
    sym->lnumber=fline;
  /* check if (global) reference must be added to the symbol */
  if ((usage & (uREAD | uWRITTEN))!=0) {
    /* only do this for global symbols */
    if (sym->vclass==sGLOBAL) {
      if (curfunc!=NULL)
        refer_symbol(sym,curfunc);
      else
        sym->usage |= uGLOBALREF;
    } /* if */
  } /* if */
}


/*  ns_mangle
 *
 *  Prefixes "name" with the current namespace (if any) into "dest".
 */
SC_FUNC void ns_mangle(char *dest, size_t destsz, const char *name)
{
  char buf[sNAMEMAX * 2 + 4];
  if (sc_namespace[0] == '\0' || strchr(name, ':') != NULL) {
    strlcpy(dest, name, (int)destsz);
    return;
  }
  snprintf(buf, sizeof buf, "%s::%s", sc_namespace, name);
  if ((int)strlen(buf) > pc_namemax) {
    buf[pc_namemax] = '\0';
    error(200, buf, pc_namemax);
  }
  strlcpy(dest, buf, (int)destsz);
}

/*  lex_qualified_symbol
 *
 *  Consumes any trailing "::ident" segments after "first" and stores the
 *  qualified name in "dest". Returns TRUE if "::" was encountered.
 */
SC_FUNC int lex_qualified_symbol(char *dest, size_t destsz, const char *first)
{
  int qualified = FALSE;
  cell val;
  char *str;
  char buf[sNAMEMAX * 2 + 4];

  strlcpy(buf, first, sizeof buf);
  for (;;) {
    if (!_pushed) {
      const unsigned char *p = lptr;
      while (*p > '\0' && *p <= ' ')
        p++;
      if (p[0] != ':' || p[1] != ':')
        break;
    }
    if (!matchtoken(tDBLCOLON))
      break;
    qualified = TRUE;
    if (lex(&val, &str) != tSYMBOL) {
      error(20, str);
      break;
    }
    if (strlen(buf) + 2 + strlen(str) < sizeof buf) {
      strcat(buf, "::");
      strcat(buf, str);
    }
  }
  if ((int)strlen(buf) > pc_namemax) {
    buf[pc_namemax] = '\0';
    error(200, buf, pc_namemax);
  }
  strlcpy(dest, buf, (int)destsz);
  return qualified;
}

static symbol *findglb_exact(const char *name,int filter)
{
  /* find a symbol with a matching automaton first */
  symbol *sym=NULL;

  if (filter>sGLOBAL && sc_curstates>0) {
    /* find a symbol whose state list matches the current fsa */
    sym=find_symbol(&glbtab,name,fcurrent,state_getfsa(sc_curstates),NULL);
    if (sym!=NULL && sym->ident!=iFUNCTN) {
      /* if sym!=NULL, we found a variable in the automaton; now we should
       * also verify whether there is an intersection between the symbol's
       * state list and the current state list
       */
      assert(sym->states!=NULL && sym->states->first!=NULL);
      if (!state_conflict_id(sc_curstates,sym->states->first->index))
        sym=NULL;
    } /* if */
  } /* if */

  /* if no symbol with a matching automaton exists, find a variable/function
   * that has no state(s) attached to it
   */
  if (sym==NULL)
    sym=find_symbol(&glbtab,name,fcurrent,-1,NULL);
  return sym;
}

/*  findglb
 *
 *  Returns a pointer to the global symbol (if found) or NULL (if not found)
 */
SC_FUNC symbol *findglb(const char *name,int filter)
{
  symbol *sym=NULL;
  char buf[sNAMEMAX*2+4];

  if (strchr(name,':')!=NULL) {
    if (name[0]==':' && name[1]==':')
      return findglb_exact(name+2,filter);
    if (sc_namespace[0]!='\0') {
      snprintf(buf,sizeof buf,"%s::%s",sc_namespace,name);
      if (strlen(buf)<=sNAMEMAX) {
        sym=findglb_exact(buf,filter);
        if (sym!=NULL)
          return sym;
      }
    }
    return findglb_exact(name,filter);
  }

  if (sc_namespace[0]!='\0') {
    char prefix[sNAMEMAX+1];
    strcpy(prefix,sc_namespace);
    while (prefix[0]!='\0') {
      char *sep=NULL;
      char *p;
      snprintf(buf,sizeof buf,"%s::%s",prefix,name);
      if (strlen(buf)<=sNAMEMAX) {
        sym=findglb_exact(buf,filter);
        if (sym!=NULL)
          return sym;
      }
      for (p=prefix; p[0]!='\0' && p[1]!='\0'; p++) {
        if (p[0]==':' && p[1]==':')
          sep=p;
      }
      if (sep!=NULL)
        *sep='\0';
      else
        prefix[0]='\0';
    }
  }

  sym=findglb_exact(name,filter);
  if (sym!=NULL)
    return sym;

  for (int i=0; i<sc_using_ns_count; i++) {
    snprintf(buf,sizeof buf,"%s::%s",sc_using_ns[i],name);
    if (strlen(buf)<=sNAMEMAX) {
      sym=findglb_exact(buf,filter);
      if (sym!=NULL)
        return sym;
    }
  }
  return NULL;
}

SC_FUNC symbol *capture_parent_var(symbol *func, symbol *sym)
{
  capture_item_t *item;
  symbol *alias;
  int arg_offset;
  arginfo *arg;
  int argcount;

  assert(func != NULL);
  assert(sym != NULL);

  /* Check if already in loctab */
  alias = find_symbol(&loctab, sym->name, -1, -1, NULL);
  if (alias != NULL)
    return alias;

  /* Count existing arguments to determine stack offset for new parameter */
  /* Parameters in Pawn: [FRM + 12] = arg 0, [FRM + 16] = arg 1, ... */
  argcount = 0;
  if (func->dim.arglist != NULL) {
    for (arg = func->dim.arglist; arg->ident != 0; arg++)
      argcount++;
  }
  for (item = func->capture_list; item != NULL; item = item->next)
    argcount++;

  arg_offset = (argcount + 3) * (int)sizeof(cell);

  /* Add to capture_list if not already present */
  for (item = func->capture_list; item != NULL; item = item->next) {
    if (item->parent_sym == sym)
      break;
  }
  if (item == NULL) {
    item = (capture_item_t *)malloc(sizeof(capture_item_t));
    if (item == NULL) {
      error(103);
      return sym;
    }
    item->parent_sym = sym;
    item->next = NULL;
    if (func->capture_list == NULL) {
      func->capture_list = item;
    } else {
      capture_item_t *last = func->capture_list;
      while (last->next != NULL)
        last = last->next;
      last->next = item;
    }
  }

  /* Insert alias into loctab */
  alias = addsym(sym->name, arg_offset,
                 (sym->ident == iARRAY || sym->ident == iREFARRAY) ? iREFARRAY : iREFERENCE,
                 sLOCAL, sym->tag, uSTOCK | uREAD | uWRITTEN | uDEFINE);
  if (alias != NULL) {
    alias->dim = sym->dim;
  }
  return alias;
}

/*  findloc
 *
 *  Returns a pointer to the local symbol (if found) or NULL (if not found).
 *  See add_symbol() how the deepest nesting level is searched first.
 */
SC_FUNC symbol *findloc(const char *name)
{
  symbol *sym = find_symbol(&loctab,name,-1,-1,NULL);
  if (sym==NULL && parent_loctab!=NULL) {
    symbol *ploc = parent_loctab;
    while (ploc != NULL && sym == NULL) {
      sym = find_symbol(ploc,name,-1,-1,NULL);
      if (sym != NULL)
        break;
      ploc = ploc->parent;
    }
    if (sym!=NULL && sym->vclass==sLOCAL && nested_curfunc!=NULL) {
      /* Variable captured from parent function! */
      if (sym->ident != iFUNCTN) {
        sym = capture_parent_var(nested_curfunc, sym);
      }
    }
  }
  return sym;
}

SC_FUNC symbol *findconst(const char *name,int *cmptag)
{
  symbol *sym;
  char buf[sNAMEMAX*2+4];

  sym=find_symbol(&loctab,name,-1,-1,cmptag);  /* try local symbols first */
  if (sym!=NULL && sym->ident==iCONSTEXPR) {
    assert(sym->parent==NULL || (sym->usage & uENUMFIELD)!=0);
    return sym;
  }

  if (strchr(name,':')!=NULL) {
    const char *lookup=name;
    if (name[0]==':' && name[1]==':') {
      lookup=name+2;
      sym=find_symbol(&glbtab,lookup,fcurrent,-1,cmptag);
    } else {
      sym=NULL;
      if (sc_namespace[0]!='\0') {
        snprintf(buf,sizeof buf,"%s::%s",sc_namespace,name);
        if (strlen(buf)<=sNAMEMAX)
          sym=find_symbol(&glbtab,buf,fcurrent,-1,cmptag);
      }
      if (sym==NULL || sym->ident!=iCONSTEXPR)
        sym=find_symbol(&glbtab,name,fcurrent,-1,cmptag);
    }
    if (sym==NULL || sym->ident!=iCONSTEXPR)
      return NULL;
    assert(sym->parent==NULL || (sym->usage & uENUMFIELD)!=0);
    return sym;
  }

  if (sc_namespace[0]!='\0') {
    char prefix[sNAMEMAX+1];
    strcpy(prefix,sc_namespace);
    while (prefix[0]!='\0') {
      char *sep=NULL;
      char *p;
      snprintf(buf,sizeof buf,"%s::%s",prefix,name);
      if (strlen(buf)<=sNAMEMAX) {
        sym=find_symbol(&glbtab,buf,fcurrent,-1,cmptag);
        if (sym!=NULL && sym->ident==iCONSTEXPR) {
          assert(sym->parent==NULL || (sym->usage & uENUMFIELD)!=0);
          return sym;
        }
      }
      for (p=prefix; p[0]!='\0' && p[1]!='\0'; p++) {
        if (p[0]==':' && p[1]==':')
          sep=p;
      }
      if (sep!=NULL)
        *sep='\0';
      else
        prefix[0]='\0';
    }
  }

  sym=find_symbol(&glbtab,name,fcurrent,-1,cmptag);
  if (sym!=NULL && sym->ident==iCONSTEXPR) {
    assert(sym->parent==NULL || (sym->usage & uENUMFIELD)!=0);
    return sym;
  }

  for (int i=0; i<sc_using_ns_count; i++) {
    snprintf(buf,sizeof buf,"%s::%s",sc_using_ns[i],name);
    if (strlen(buf)<=sNAMEMAX) {
      sym=find_symbol(&glbtab,buf,fcurrent,-1,cmptag);
      if (sym!=NULL && sym->ident==iCONSTEXPR) {
        assert(sym->parent==NULL || (sym->usage & uENUMFIELD)!=0);
        return sym;
      }
    }
  }
  return NULL;
}

SC_FUNC symbol *finddepend(const symbol *parent)
{
  symbol *sym;

  sym=find_symbol_child(&loctab,parent);    /* try local symbols first */
  if (sym==NULL)                            /* not found */
    sym=find_symbol_child(&glbtab,parent);
  return sym;
}

/*  addsym
 *
 *  Adds a symbol to the symbol table (either global or local variables,
 *  or global and local constants).
 */
SC_FUNC symbol *addsym(const char *name,cell addr,int ident,int vclass,int tag,int usage)
{
  symbol entry, **refer;

  /* labels may only be defined once */
  assert(ident!=iLABEL || findloc(name)==NULL);

  /* create an empty referrer list */
  if ((refer=(symbol**)malloc(sizeof(symbol*)))==NULL) {
    error(103);         /* insufficient memory */
    return NULL;
  } /* if */
  *refer=NULL;

  /* first fill in the entry */
  memset(&entry,0,sizeof entry);
  strcpy(entry.name,name);
  entry.addr=addr;
  entry.codeaddr=code_idx;
  entry.vclass=(char)vclass;
  entry.ident=(char)ident;
  entry.tag=tag;
  entry.usage=(char)usage;
  entry.fnumber=-1;     /* assume global visibility (ignored for local symbols) */
  entry.lnumber=fline;
  entry.numrefers=1;
  entry.refer=refer;

  /* then insert it in the list */
  if (vclass==sGLOBAL)
    return add_symbol(&glbtab,&entry,TRUE);
  else
    return add_symbol(&loctab,&entry,FALSE);
}

SC_FUNC symbol *addvariable(const char *name,cell addr,int ident,int vclass,int tag,
                            int dim[],int numdim,int idxtag[],int compound)
{
  symbol *sym;

  /* global variables may only be defined once
   * One complication is that functions returning arrays declare an array
   * with the same name as the function, so the assertion must allow for
   * this special case. Another complication is that variables may be
   * "redeclared" if they are local to an automaton (and findglb() will find
   * the symbol without states if no symbol with states exists).
   */
  assert(vclass!=sGLOBAL || (sym=findglb(name,sGLOBAL))==NULL || (sym->usage & uDEFINE)==0
         || sym->ident==iFUNCTN && sym==curfunc
         || sym->states==NULL && sc_curstates>0);

  if (ident==iARRAY || ident==iREFARRAY) {
    symbol *parent=NULL,*top;
    int level;
    sym=NULL;                   /* to avoid a compiler warning */
    for (level=0; level<numdim; level++) {
      top=addsym(name,addr,ident,vclass,tag,uDEFINE);
      top->dim.array.length=dim[level];
      top->dim.array.level=(short)(numdim-level-1);
      top->x.tags.index=idxtag[level];
      top->parent=parent;
      if (parent)
        parent->child=top;
      if (vclass==sLOCAL || vclass==sSTATIC) {
        top->compound=compound;  /* for multiple declaration/shadowing check */
      } /* if */
      parent=top;
      if (level==0)
        sym=top;
    } /* for */
  } else {
    sym=addsym(name,addr,ident,vclass,tag,uDEFINE);
    if (vclass==sLOCAL || vclass==sSTATIC) {
      sym->compound=compound;    /* for multiple declaration/shadowing check */
    } /* if */
  } /* if */
  return sym;
}

/*  getlabel
 *
 *  Returns te next internal label number. The global variable sc_labnum is
 *  initialized to zero.
 */
SC_FUNC int getlabel(void)
{
  return sc_labnum++;
}

/*  itoh
 *
 *  Converts a number to a hexadecimal string and returns a pointer to that
 *  string. This function is NOT re-entrant.
 */
SC_FUNC char *itoh(ucell val)
{
  static const char hex[16]=
    {'0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'};
#if PAWN_CELL_SIZE==16
  static char itohstr[5]=
    {'\0','\0','\0','\0','\0'};
  char *ptr=&itohstr[3];
#elif PAWN_CELL_SIZE==32
  static char itohstr[9]=
    {'\0','\0','\0','\0','\0','\0','\0','\0','\0'};
  char *ptr=&itohstr[7];
#elif PAWN_CELL_SIZE==64
  static char itohstr[17]=
    {'\0','\0','\0','\0','\0','\0','\0','\0','\0','\0','\0','\0','\0','\0','\0','\0','\0'};
  char *ptr=&itohstr[15];
#else
  #error Unsupported cell size
#endif

  do {
    *ptr-- = hex[val&(ucell)0x0f];
  } while ((val>>=4)!=0);
  return ptr+1;
}
