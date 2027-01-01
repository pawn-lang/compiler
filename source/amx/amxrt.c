#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "amxrt.h"

/* -------------------------------------------------------------------------
 * VMHeap: Real C malloc/free block allocator with virtual AMX addresses
 *   Address encoding: AMX_VMHEAP_TAG (0x80000000) | (block_id << 18) | byte_off
 *   - block_id: 1 .. 8191 (recycled via O(1) free-list on free)
 *   - byte_off: 0 .. 262140 (up to 65,536 cells = 256 KB per block)
 * ------------------------------------------------------------------------- */
#define VMHEAP_MAX_BLOCKS  8192
#define VMHEAP_OFF_MASK    0x3FFFFU
#define VMHEAP_ID_SHIFT    18
#define VMHEAP_ID_MASK     0x1FFFU
#define VMHEAP_MAX_CELLS   ((VMHEAP_OFF_MASK + 1) / sizeof(cell))

typedef struct s_vm_block {
  cell *cells;
  size_t num_cells;
  int used;
  int next_free;
} VMBlock;

static VMBlock g_blocks[VMHEAP_MAX_BLOCKS];
static int g_free_head = 0;
static int g_high_block = 0;
static cell g_empty_str_addr = 0;

/* OOP 'this' stack */
#define OOP_THIS_MAX 128
static cell g_oop_this[OOP_THIS_MAX];
static int g_oop_tp = 0;

/* OOP O(1) Virtual Method Table: g_vtable[class_id][slot] = P-Code cip */
#define VTABLE_MAX_CLASSES 256
#define VTABLE_MAX_SLOTS   64
static cell g_vtable[VTABLE_MAX_CLASSES][VTABLE_MAX_SLOTS];
static unsigned char g_vtable_valid[VTABLE_MAX_CLASSES][VTABLE_MAX_SLOTS];

static cell *vmheap_translate(cell vm_addr)
{
  unsigned int bid = ((unsigned int)vm_addr >> VMHEAP_ID_SHIFT) & VMHEAP_ID_MASK;
  unsigned int boff = (unsigned int)vm_addr & VMHEAP_OFF_MASK;
  size_t cidx = (size_t)(boff / sizeof(cell));
  if (bid == 0 || bid >= VMHEAP_MAX_BLOCKS || !g_blocks[bid].used)
    return NULL;
  if (cidx >= g_blocks[bid].num_cells)
    return NULL;
  return &g_blocks[bid].cells[cidx];
}

static cell vmheap_alloc_cells(size_t ncells)
{
  int bid = 0;
  cell *mem;
  if (ncells == 0)
    ncells = 1;
  if (ncells > (VMHEAP_OFF_MASK + 1) / sizeof(cell))
    return 0;

  if (g_free_head > 0) {
    bid = g_free_head;
    g_free_head = g_blocks[bid].next_free;
  } else {
    if (g_high_block + 1 >= VMHEAP_MAX_BLOCKS)
      return 0;
    bid = ++g_high_block;
  }

  mem = (cell *)calloc(ncells, sizeof(cell));
  if (mem == NULL)
    return 0;

  g_blocks[bid].cells = mem;
  g_blocks[bid].num_cells = ncells;
  g_blocks[bid].used = 1;
  g_blocks[bid].next_free = 0;
  return (cell)(AMX_VMHEAP_TAG | ((unsigned int)bid << VMHEAP_ID_SHIFT));
}

static void vmheap_free_addr(cell vm_addr)
{
  unsigned int bid;
  if ((vm_addr & AMX_VMHEAP_TAG) == 0)
    return;
  bid = ((unsigned int)vm_addr >> VMHEAP_ID_SHIFT) & VMHEAP_ID_MASK;
  if (bid == 0 || bid >= VMHEAP_MAX_BLOCKS || !g_blocks[bid].used)
    return;
  free(g_blocks[bid].cells);
  g_blocks[bid].cells = NULL;
  g_blocks[bid].num_cells = 0;
  g_blocks[bid].used = 0;
  g_blocks[bid].next_free = g_free_head;
  g_free_head = (int)bid;
}

/* Helper to read a cell from either AMX data[] or VMHeap */
static cell rt_read_cell(AMX *amx, cell addr)
{
  cell *p = NULL;
  if (amx_GetAddr(amx, addr, &p) == AMX_ERR_NONE && p != NULL)
    return *p;
  return 0;
}

static void rt_write_cell(AMX *amx, cell addr, cell val)
{
  cell *p = NULL;
  if (amx_GetAddr(amx, addr, &p) == AMX_ERR_NONE && p != NULL)
    *p = val;
}

/* Public helpers for amxasync.c (readFileAsync) */
size_t amx_RtMaxStringLen(void)
{
  return (VMHEAP_MAX_CELLS > 1) ? (VMHEAP_MAX_CELLS - 1) : 0;
}

cell amx_RtCreateString(const char *s, size_t len)
{
  size_t cap, i;
  cell ndata, hdr;
  cell *dp, *hp;

  if (len == 0 || s == NULL)
    return 0;
  if (len > amx_RtMaxStringLen())
    len = amx_RtMaxStringLen();
  cap = (len < 8) ? 8 : len;
  ndata = vmheap_alloc_cells(cap + 1);
  if (ndata == 0)
    return 0;
  hdr = vmheap_alloc_cells(3);
  dp = vmheap_translate(ndata);
  hp = vmheap_translate(hdr);
  if (dp == NULL || hp == NULL) {
    if (ndata != 0) vmheap_free_addr(ndata);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  for (i = 0; i < len; i++)
    dp[i] = (unsigned char)s[i];
  dp[len] = 0;
  hp[0] = ndata;
  hp[1] = (cell)len;
  hp[2] = (cell)cap;
  return hdr;
}

/* -------------------------------------------------------------------------
 * Core Heap & Memory Natives
 * ------------------------------------------------------------------------- */
static cell AMX_NATIVE_CALL n_rt_heap_alloc(AMX *amx, const cell *params)
{
  cell n = (params[0] >= (cell)sizeof(cell)) ? params[1] : 1;
  (void)amx;
  if (n <= 0) n = 1;
  return vmheap_alloc_cells((size_t)n);
}

static cell AMX_NATIVE_CALL n_rt_heap_free(AMX *amx, const cell *params)
{
  (void)amx;
  if (params[0] >= (cell)sizeof(cell))
    vmheap_free_addr(params[1]);
  return 0;
}

static cell AMX_NATIVE_CALL n_rt_mem_get(AMX *amx, const cell *params)
{
  if (params[0] < (cell)sizeof(cell)) return 0;
  return rt_read_cell(amx, params[1]);
}

static cell AMX_NATIVE_CALL n_rt_mem_set(AMX *amx, const cell *params)
{
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  rt_write_cell(amx, params[1], params[2]);
  return 0;
}

static cell AMX_NATIVE_CALL n_rt_bounds_err(AMX *amx, const cell *params)
{
  (void)params;
  amx_RaiseError(amx, AMX_ERR_BOUNDS);
  return 0;
}

static cell AMX_NATIVE_CALL n_str_empty_ptr(AMX *amx, const cell *params)
{
  (void)amx; (void)params;
  if (g_empty_str_addr == 0)
    g_empty_str_addr = vmheap_alloc_cells(1);
  return g_empty_str_addr;
}

/* -------------------------------------------------------------------------
 * Dynamic String Natives (C memcpy / memcmp / malloc / free)
 * ------------------------------------------------------------------------- */
static cell AMX_NATIVE_CALL n_str_free(AMX *amx, const cell *params)
{
  cell s;
  cell *hp;
  (void)amx;
  if (params[0] < (cell)sizeof(cell)) return 0;
  s = params[1];
  if (s == 0) return 0;
  hp = vmheap_translate(s);
  if (hp != NULL) {
    if (hp[0] != 0)
      vmheap_free_addr(hp[0]);
    vmheap_free_addr(s);
  }
  return 0;
}

static cell AMX_NATIVE_CALL n_str_clone(AMX *amx, const cell *params)
{
  cell s, odata, ndata, hdr;
  cell *ohp = NULL, *odp = NULL, *ndp, *nhp;
  size_t slen, scap;
  if (params[0] < (cell)sizeof(cell) || params[1] == 0) return 0;
  s = params[1];
  if (amx_GetAddr(amx, s, &ohp) != AMX_ERR_NONE || ohp == NULL) return 0;
  odata = ohp[0];
  slen = (ohp[1] > 0) ? (size_t)ohp[1] : 0;
  if (slen == 0) return 0;
  scap = (slen < 8) ? 8 : slen;
  ndata = vmheap_alloc_cells(scap + 1);
  hdr = vmheap_alloc_cells(3);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    if (ndata != 0) vmheap_free_addr(ndata);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  if (amx_GetAddr(amx, odata, &odp) == AMX_ERR_NONE && odp != NULL)
    memcpy(ndp, odp, slen * sizeof(cell));
  ndp[slen] = 0;
  nhp[0] = ndata;
  nhp[1] = (cell)slen;
  nhp[2] = (cell)scap;
  return hdr;
}

static cell AMX_NATIVE_CALL n_str_from_cstr(AMX *amx, const cell *params)
{
  cell cstr, ndata, hdr;
  cell *cp = NULL, *ndp, *nhp;
  size_t slen = 0, scap;
  if (params[0] < (cell)sizeof(cell)) return 0;
  cstr = params[1];
  if (amx_GetAddr(amx, cstr, &cp) != AMX_ERR_NONE || cp == NULL) return 0;
  while (cp[slen] != 0) slen++;
  if (slen == 0) return 0;
  scap = (slen < 8) ? 8 : slen;
  ndata = vmheap_alloc_cells(scap + 1);
  hdr = vmheap_alloc_cells(3);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    if (ndata != 0) vmheap_free_addr(ndata);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  memcpy(ndp, cp, slen * sizeof(cell));
  ndp[slen] = 0;
  nhp[0] = ndata;
  nhp[1] = (cell)slen;
  nhp[2] = (cell)scap;
  return hdr;
}

static cell AMX_NATIVE_CALL n_str_cstr(AMX *amx, const cell *params)
{
  cell s;
  cell *hp = NULL;
  if (params[0] < (cell)sizeof(cell) || params[1] == 0)
    return n_str_empty_ptr(amx, params);
  s = params[1];
  if (amx_GetAddr(amx, s, &hp) != AMX_ERR_NONE || hp == NULL || hp[0] == 0)
    return n_str_empty_ptr(amx, params);
  return hp[0];
}

/* __str_sub(high, low, s) */
static cell AMX_NATIVE_CALL n_str_sub(AMX *amx, const cell *params)
{
  cell high, low, s, ndata, hdr;
  cell *hp = NULL, *odp = NULL, *ndp, *nhp;
  cell slen = 0, nlen;
  if (params[0] < 3 * (cell)sizeof(cell)) return 0;
  high = params[1];
  low = params[2];
  s = params[3];
  if (s != 0 && amx_GetAddr(amx, s, &hp) == AMX_ERR_NONE && hp != NULL)
    slen = hp[1];
  if (low < 0 || high < low || high > slen) {
    amx_RaiseError(amx, AMX_ERR_BOUNDS);
    return 0;
  }
  nlen = high - low;
  if (nlen == 0) return 0;
  ndata = vmheap_alloc_cells((size_t)nlen + 1);
  hdr = vmheap_alloc_cells(3);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    if (ndata != 0) vmheap_free_addr(ndata);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  if (hp != NULL && amx_GetAddr(amx, hp[0], &odp) == AMX_ERR_NONE && odp != NULL)
    memcpy(ndp, odp + low, (size_t)nlen * sizeof(cell));
  ndp[nlen] = 0;
  nhp[0] = ndata;
  nhp[1] = nlen;
  nhp[2] = nlen;
  return hdr;
}

/* __str_sub_end(low, s) */
static cell AMX_NATIVE_CALL n_str_sub_end(AMX *amx, const cell *params)
{
  cell low, s, slen = 0;
  cell *hp = NULL;
  cell sub_params[4];
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  low = params[1];
  s = params[2];
  if (s != 0 && amx_GetAddr(amx, s, &hp) == AMX_ERR_NONE && hp != NULL)
    slen = hp[1];
  sub_params[0] = 3 * (cell)sizeof(cell);
  sub_params[1] = slen;
  sub_params[2] = low;
  sub_params[3] = s;
  return n_str_sub(amx, sub_params);
}

/* __str_concat(b, a) */
static cell AMX_NATIVE_CALL n_str_concat(AMX *amx, const cell *params)
{
  cell b, a, ndata, hdr;
  cell *ahp = NULL, *bhp = NULL, *adp = NULL, *bdp = NULL, *ndp, *nhp;
  size_t alen = 0, blen = 0, nlen, ncap;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  b = params[1];
  a = params[2];
  if (a != 0 && amx_GetAddr(amx, a, &ahp) == AMX_ERR_NONE && ahp != NULL) {
    alen = (ahp[1] > 0) ? (size_t)ahp[1] : 0;
    if (alen > 0) amx_GetAddr(amx, ahp[0], &adp);
  }
  if (b != 0 && amx_GetAddr(amx, b, &bhp) == AMX_ERR_NONE && bhp != NULL) {
    blen = (bhp[1] > 0) ? (size_t)bhp[1] : 0;
    if (blen > 0) amx_GetAddr(amx, bhp[0], &bdp);
  }
  nlen = alen + blen;
  if (nlen == 0) return 0;
  ncap = (nlen < 8) ? 8 : nlen;
  ndata = vmheap_alloc_cells(ncap + 1);
  hdr = vmheap_alloc_cells(3);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    if (ndata != 0) vmheap_free_addr(ndata);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  if (alen > 0 && adp != NULL) memcpy(ndp, adp, alen * sizeof(cell));
  if (blen > 0 && bdp != NULL) memcpy(ndp + alen, bdp, blen * sizeof(cell));
  ndp[nlen] = 0;
  nhp[0] = ndata;
  nhp[1] = (cell)nlen;
  nhp[2] = (cell)ncap;
  return hdr;
}

/* __str_append_cstr(cstr, a) */
static cell AMX_NATIVE_CALL n_str_append_cstr(AMX *amx, const cell *params)
{
  cell cstr, a, ndata, hdr;
  cell *ahp = NULL, *adp = NULL, *cp = NULL, *ndp, *nhp;
  size_t alen = 0, blen = 0, nlen, ncap;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  cstr = params[1];
  a = params[2];
  if (a != 0 && amx_GetAddr(amx, a, &ahp) == AMX_ERR_NONE && ahp != NULL) {
    alen = (ahp[1] > 0) ? (size_t)ahp[1] : 0;
    if (alen > 0) amx_GetAddr(amx, ahp[0], &adp);
  }
  if (amx_GetAddr(amx, cstr, &cp) == AMX_ERR_NONE && cp != NULL) {
    while (cp[blen] != 0) blen++;
  }
  nlen = alen + blen;
  if (nlen == 0) return 0;
  ncap = (nlen < 8) ? 8 : nlen;
  ndata = vmheap_alloc_cells(ncap + 1);
  hdr = vmheap_alloc_cells(3);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    if (ndata != 0) vmheap_free_addr(ndata);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  if (alen > 0 && adp != NULL) memcpy(ndp, adp, alen * sizeof(cell));
  if (blen > 0 && cp != NULL) memcpy(ndp + alen, cp, blen * sizeof(cell));
  ndp[nlen] = 0;
  nhp[0] = ndata;
  nhp[1] = (cell)nlen;
  nhp[2] = (cell)ncap;
  return hdr;
}

/* __str_cstr_concat(b, cstr) */
static cell AMX_NATIVE_CALL n_str_cstr_concat(AMX *amx, const cell *params)
{
  cell b, cstr, ndata, hdr;
  cell *bhp = NULL, *bdp = NULL, *cp = NULL, *ndp, *nhp;
  size_t alen = 0, blen = 0, nlen, ncap;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  b = params[1];
  cstr = params[2];
  if (amx_GetAddr(amx, cstr, &cp) == AMX_ERR_NONE && cp != NULL) {
    while (cp[alen] != 0) alen++;
  }
  if (b != 0 && amx_GetAddr(amx, b, &bhp) == AMX_ERR_NONE && bhp != NULL) {
    blen = (bhp[1] > 0) ? (size_t)bhp[1] : 0;
    if (blen > 0) amx_GetAddr(amx, bhp[0], &bdp);
  }
  nlen = alen + blen;
  if (nlen == 0) return 0;
  ncap = (nlen < 8) ? 8 : nlen;
  ndata = vmheap_alloc_cells(ncap + 1);
  hdr = vmheap_alloc_cells(3);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    if (ndata != 0) vmheap_free_addr(ndata);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  if (alen > 0 && cp != NULL) memcpy(ndp, cp, alen * sizeof(cell));
  if (blen > 0 && bdp != NULL) memcpy(ndp + alen, bdp, blen * sizeof(cell));
  ndp[nlen] = 0;
  nhp[0] = ndata;
  nhp[1] = (cell)nlen;
  nhp[2] = (cell)ncap;
  return hdr;
}

/* __str_eq(b, a) */
static cell AMX_NATIVE_CALL n_str_eq(AMX *amx, const cell *params)
{
  cell b, a;
  cell *ahp = NULL, *bhp = NULL, *adp = NULL, *bdp = NULL;
  size_t alen = 0, blen = 0;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  b = params[1];
  a = params[2];
  if (a == b) return 1;
  if (a != 0 && amx_GetAddr(amx, a, &ahp) == AMX_ERR_NONE && ahp != NULL)
    alen = (ahp[1] > 0) ? (size_t)ahp[1] : 0;
  if (b != 0 && amx_GetAddr(amx, b, &bhp) == AMX_ERR_NONE && bhp != NULL)
    blen = (bhp[1] > 0) ? (size_t)bhp[1] : 0;
  if (alen != blen) return 0;
  if (alen == 0) return 1;
  if (amx_GetAddr(amx, ahp[0], &adp) != AMX_ERR_NONE || adp == NULL) return 0;
  if (amx_GetAddr(amx, bhp[0], &bdp) != AMX_ERR_NONE || bdp == NULL) return 0;
  return (memcmp(adp, bdp, alen * sizeof(cell)) == 0) ? 1 : 0;
}

/* __str_eq_cstr(cstr, a) */
static cell AMX_NATIVE_CALL n_str_eq_cstr(AMX *amx, const cell *params)
{
  cell cstr, a;
  cell *ahp = NULL, *adp = NULL, *cp = NULL;
  size_t alen = 0, blen = 0;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  cstr = params[1];
  a = params[2];
  if (a != 0 && amx_GetAddr(amx, a, &ahp) == AMX_ERR_NONE && ahp != NULL)
    alen = (ahp[1] > 0) ? (size_t)ahp[1] : 0;
  if (amx_GetAddr(amx, cstr, &cp) == AMX_ERR_NONE && cp != NULL) {
    while (cp[blen] != 0) blen++;
  }
  if (alen != blen) return 0;
  if (alen == 0) return 1;
  if (amx_GetAddr(amx, ahp[0], &adp) != AMX_ERR_NONE || adp == NULL) return 0;
  return (memcmp(adp, cp, alen * sizeof(cell)) == 0) ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * Dynamic Slice Natives (Refcounted Backing Buffer + C memcpy/memmove)
 *   Header (4 cells): [0]=data_addr, [1]=len, [2]=cap, [3]=base_addr
 *   Backing block (cap + 1 cells): [0]=refcount, [1..cap]=elements
 * ------------------------------------------------------------------------- */
static cell slice_buf_alloc(size_t cap)
{
  cell base;
  cell *bp;
  if (cap == 0)
    return 0;
  base = vmheap_alloc_cells(cap + 1);
  bp = vmheap_translate(base);
  if (bp == NULL)
    return 0;
  bp[0] = 1;
  return base;
}

static void slice_buf_retain(cell base_addr)
{
  cell *bp;
  if (base_addr == 0)
    return;
  bp = vmheap_translate(base_addr);
  if (bp != NULL && bp[0] > 0)
    bp[0]++;
}

static void slice_buf_release(cell base_addr)
{
  cell *bp;
  if (base_addr == 0)
    return;
  bp = vmheap_translate(base_addr);
  if (bp == NULL)
    return;
  bp[0]--;
  if (bp[0] <= 0) {
    bp[0] = 0;
    vmheap_free_addr(base_addr);
  }
}

static cell slice_make_impl(cell len, cell cap)
{
  cell base_addr = 0, hdr;
  cell *hp;
  if (len < 0) len = 0;
  if (cap < len) cap = len;
  hdr = vmheap_alloc_cells(4);
  hp = vmheap_translate(hdr);
  if (hp == NULL) return 0;
  if (cap > 0) {
    base_addr = slice_buf_alloc((size_t)cap);
    if (base_addr == 0) {
      vmheap_free_addr(hdr);
      return 0;
    }
  }
  hp[0] = (base_addr != 0) ? (base_addr + (cell)sizeof(cell)) : 0;
  hp[1] = len;
  hp[2] = cap;
  hp[3] = base_addr;
  return hdr;
}

static cell AMX_NATIVE_CALL n_slice_make(AMX *amx, const cell *params)
{
  (void)amx;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  return slice_make_impl(params[1], params[2]);
}

static cell AMX_NATIVE_CALL n_slice_make1(AMX *amx, const cell *params)
{
  (void)amx;
  if (params[0] < (cell)sizeof(cell)) return 0;
  return slice_make_impl(params[1], params[1]);
}

static cell AMX_NATIVE_CALL n_slice_make2(AMX *amx, const cell *params)
{
  (void)amx;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  return slice_make_impl(params[2], params[1]);
}

static cell AMX_NATIVE_CALL n_slice_len(AMX *amx, const cell *params)
{
  cell *hp = NULL;
  if (params[0] < (cell)sizeof(cell) || params[1] == 0) return 0;
  if (amx_GetAddr(amx, params[1], &hp) == AMX_ERR_NONE && hp != NULL)
    return hp[1];
  return 0;
}

static cell AMX_NATIVE_CALL n_slice_cap(AMX *amx, const cell *params)
{
  cell *hp = NULL;
  if (params[0] < (cell)sizeof(cell) || params[1] == 0) return 0;
  if (amx_GetAddr(amx, params[1], &hp) == AMX_ERR_NONE && hp != NULL)
    return hp[2];
  return 0;
}

/* __slice_idx(idx, s) */
static cell AMX_NATIVE_CALL n_slice_idx(AMX *amx, const cell *params)
{
  cell idx, s;
  cell *hp = NULL;
  if (params[0] < 2 * (cell)sizeof(cell) || params[2] == 0) {
    amx_RaiseError(amx, AMX_ERR_BOUNDS);
    return 0;
  }
  idx = params[1];
  s = params[2];
  if (amx_GetAddr(amx, s, &hp) != AMX_ERR_NONE || hp == NULL) {
    amx_RaiseError(amx, AMX_ERR_BOUNDS);
    return 0;
  }
  if (idx < 0 || idx >= hp[1]) {
    amx_RaiseError(amx, AMX_ERR_BOUNDS);
    return 0;
  }
  return hp[0] + idx * (cell)sizeof(cell);
}

/* __slice_sub(high, low, s) */
static cell AMX_NATIVE_CALL n_slice_sub(AMX *amx, const cell *params)
{
  cell high, low, s, hdr;
  cell *hp = NULL, *nhp;
  cell odata = 0, ocap = 0, obase = 0;
  if (params[0] < 3 * (cell)sizeof(cell)) return 0;
  high = params[1];
  low = params[2];
  s = params[3];
  if (s != 0 && amx_GetAddr(amx, s, &hp) == AMX_ERR_NONE && hp != NULL) {
    odata = hp[0];
    ocap = hp[2];
    obase = hp[3];
  }
  if (low < 0 || high < low || high > ocap) {
    amx_RaiseError(amx, AMX_ERR_BOUNDS);
    return 0;
  }
  hdr = vmheap_alloc_cells(4);
  nhp = vmheap_translate(hdr);
  if (nhp == NULL) return 0;
  slice_buf_retain(obase);
  nhp[0] = (odata != 0) ? (odata + low * (cell)sizeof(cell)) : 0;
  nhp[1] = high - low;
  nhp[2] = ocap - low;
  nhp[3] = obase;
  return hdr;
}

/* __slice_sub_end(low, s) */
static cell AMX_NATIVE_CALL n_slice_sub_end(AMX *amx, const cell *params)
{
  cell low, s, olen = 0;
  cell *hp = NULL;
  cell sub_params[4];
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  low = params[1];
  s = params[2];
  if (s != 0 && amx_GetAddr(amx, s, &hp) == AMX_ERR_NONE && hp != NULL)
    olen = hp[1];
  sub_params[0] = 3 * (cell)sizeof(cell);
  sub_params[1] = olen;
  sub_params[2] = low;
  sub_params[3] = s;
  return n_slice_sub(amx, sub_params);
}

/* __slice_append_rev(count, elem_n..elem_1, s) */
static cell AMX_NATIVE_CALL n_slice_append_rev(AMX *amx, const cell *params)
{
  int count, i;
  cell s, odata = 0, olen = 0, ocap = 0, obase = 0, ndata, nlen, ncap, nbase, hdr;
  cell *hp = NULL, *odp = NULL, *ndp = NULL, *nhp;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  count = (int)params[1];
  if (count < 0) count = 0;
  s = params[count + 2];
  if (s != 0 && amx_GetAddr(amx, s, &hp) == AMX_ERR_NONE && hp != NULL) {
    odata = hp[0];
    olen = hp[1];
    ocap = hp[2];
    obase = hp[3];
  }
  nlen = olen + count;
  ndata = odata;
  ncap = ocap;
  nbase = obase;
  if (nlen > ocap) {
    ncap = (ocap < 4) ? 4 : (ocap * 2);
    while (ncap < nlen) ncap *= 2;
    nbase = slice_buf_alloc((size_t)ncap);
    if (nbase == 0)
      return s;
    ndata = nbase + (cell)sizeof(cell);
    ndp = vmheap_translate(ndata);
    if (ndp != NULL && olen > 0 && odata != 0 &&
        amx_GetAddr(amx, odata, &odp) == AMX_ERR_NONE && odp != NULL) {
      memcpy(ndp, odp, (size_t)olen * sizeof(cell));
    }
    slice_buf_release(obase);
  } else if (ndata != 0) {
    amx_GetAddr(amx, ndata, &ndp);
  }
  if (ndp != NULL) {
    for (i = 0; i < count; i++)
      ndp[olen + i] = params[1 + count - i];
  }
  if (s != 0 && hp != NULL) {
    hp[0] = ndata;
    hp[1] = nlen;
    hp[2] = ncap;
    hp[3] = nbase;
    return s;
  }
  hdr = vmheap_alloc_cells(4);
  nhp = vmheap_translate(hdr);
  if (nhp == NULL) {
    slice_buf_release(nbase);
    return 0;
  }
  nhp[0] = ndata;
  nhp[1] = nlen;
  nhp[2] = ncap;
  nhp[3] = nbase;
  return hdr;
}

/* __slice_lit_rev(count, elem_n..elem_1) */
static cell AMX_NATIVE_CALL n_slice_lit_rev(AMX *amx, const cell *params)
{
  int count, i;
  cell nbase, ndata, hdr;
  cell *ndp, *nhp;
  (void)amx;
  if (params[0] < (cell)sizeof(cell)) return 0;
  count = (int)params[1];
  if (count <= 0) return 0;
  nbase = slice_buf_alloc((size_t)count);
  if (nbase == 0) return 0;
  ndata = nbase + (cell)sizeof(cell);
  hdr = vmheap_alloc_cells(4);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    slice_buf_release(nbase);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  for (i = 0; i < count; i++)
    ndp[i] = params[1 + count - i];
  nhp[0] = ndata;
  nhp[1] = (cell)count;
  nhp[2] = (cell)count;
  nhp[3] = nbase;
  return hdr;
}

/* __slice_copy(src, dst) */
static cell AMX_NATIVE_CALL n_slice_copy(AMX *amx, const cell *params)
{
  cell src, dst;
  cell *shp = NULL, *dhp = NULL, *sdp = NULL, *ddp = NULL;
  cell n;
  if (params[0] < 2 * (cell)sizeof(cell) || params[1] == 0 || params[2] == 0) return 0;
  src = params[1];
  dst = params[2];
  if (amx_GetAddr(amx, src, &shp) != AMX_ERR_NONE || shp == NULL) return 0;
  if (amx_GetAddr(amx, dst, &dhp) != AMX_ERR_NONE || dhp == NULL) return 0;
  n = (shp[1] < dhp[1]) ? shp[1] : dhp[1];
  if (n <= 0) return 0;
  if (amx_GetAddr(amx, shp[0], &sdp) != AMX_ERR_NONE || sdp == NULL) return 0;
  if (amx_GetAddr(amx, dhp[0], &ddp) != AMX_ERR_NONE || ddp == NULL) return 0;
  memmove(ddp, sdp, (size_t)n * sizeof(cell));
  return n;
}

static cell AMX_NATIVE_CALL n_slice_free(AMX *amx, const cell *params)
{
  cell s;
  cell *hp = NULL;
  if (params[0] < (cell)sizeof(cell) || params[1] == 0) return 0;
  s = params[1];
  if (amx_GetAddr(amx, s, &hp) == AMX_ERR_NONE && hp != NULL)
    slice_buf_release(hp[3]);
  vmheap_free_addr(s);
  return 0;
}

static cell AMX_NATIVE_CALL n_slice_clone(AMX *amx, const cell *params)
{
  cell s, nbase, ndata, hdr;
  cell *hp = NULL, *odp = NULL, *ndp, *nhp;
  size_t slen, ncap;
  if (params[0] < (cell)sizeof(cell) || params[1] == 0) return 0;
  s = params[1];
  if (amx_GetAddr(amx, s, &hp) != AMX_ERR_NONE || hp == NULL) return 0;
  slen = (hp[1] > 0) ? (size_t)hp[1] : 0;
  ncap = (slen < 8) ? 8 : slen;
  nbase = slice_buf_alloc(ncap);
  if (nbase == 0) return 0;
  ndata = nbase + (cell)sizeof(cell);
  hdr = vmheap_alloc_cells(4);
  ndp = vmheap_translate(ndata);
  nhp = vmheap_translate(hdr);
  if (ndp == NULL || nhp == NULL) {
    slice_buf_release(nbase);
    if (hdr != 0) vmheap_free_addr(hdr);
    return 0;
  }
  if (slen > 0 && hp[0] != 0 && amx_GetAddr(amx, hp[0], &odp) == AMX_ERR_NONE && odp != NULL)
    memcpy(ndp, odp, slen * sizeof(cell));
  nhp[0] = ndata;
  nhp[1] = (cell)slen;
  nhp[2] = (cell)ncap;
  nhp[3] = nbase;
  return hdr;
}

/* __slice_reserve(mincap, s) */
static cell AMX_NATIVE_CALL n_slice_reserve(AMX *amx, const cell *params)
{
  cell mincap, s, nbase, ndata, odata, obase, hdr;
  cell *hp = NULL, *odp = NULL, *ndp, *nhp;
  cell cur_len, cur_cap;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  mincap = params[1];
  s = params[2];
  if (mincap <= 0) return s;
  if (s == 0) {
    nbase = slice_buf_alloc((size_t)mincap);
    if (nbase == 0) return 0;
    hdr = vmheap_alloc_cells(4);
    nhp = vmheap_translate(hdr);
    if (nhp == NULL) {
      slice_buf_release(nbase);
      return 0;
    }
    nhp[0] = nbase + (cell)sizeof(cell);
    nhp[1] = 0;
    nhp[2] = mincap;
    nhp[3] = nbase;
    return hdr;
  }
  if (amx_GetAddr(amx, s, &hp) != AMX_ERR_NONE || hp == NULL) return s;
  cur_len = hp[1];
  cur_cap = hp[2];
  if (cur_cap >= mincap) return s;
  odata = hp[0];
  obase = hp[3];
  nbase = slice_buf_alloc((size_t)mincap);
  if (nbase == 0) return s;
  ndata = nbase + (cell)sizeof(cell);
  ndp = vmheap_translate(ndata);
  if (ndp == NULL) {
    slice_buf_release(nbase);
    return s;
  }
  if (cur_len > 0 && odata != 0 && amx_GetAddr(amx, odata, &odp) == AMX_ERR_NONE && odp != NULL)
    memcpy(ndp, odp, (size_t)cur_len * sizeof(cell));
  slice_buf_release(obase);
  hp[0] = ndata;
  hp[2] = mincap;
  hp[3] = nbase;
  return s;
}

/* __slice_shrink(s) */
static cell AMX_NATIVE_CALL n_slice_shrink(AMX *amx, const cell *params)
{
  cell s, nbase, ndata, odata, obase;
  cell *hp = NULL, *odp = NULL, *ndp;
  cell cur_len, cur_cap;
  if (params[0] < (cell)sizeof(cell) || params[1] == 0) return 0;
  s = params[1];
  if (amx_GetAddr(amx, s, &hp) != AMX_ERR_NONE || hp == NULL) return s;
  cur_len = hp[1];
  cur_cap = hp[2];
  if (cur_cap <= cur_len) return s;
  odata = hp[0];
  obase = hp[3];
  if (cur_len <= 0) {
    slice_buf_release(obase);
    hp[0] = 0;
    hp[2] = 0;
    hp[3] = 0;
    return s;
  }
  nbase = slice_buf_alloc((size_t)cur_len);
  if (nbase == 0) return s;
  ndata = nbase + (cell)sizeof(cell);
  ndp = vmheap_translate(ndata);
  if (ndp == NULL) {
    slice_buf_release(nbase);
    return s;
  }
  if (odata != 0 && amx_GetAddr(amx, odata, &odp) == AMX_ERR_NONE && odp != NULL)
    memcpy(ndp, odp, (size_t)cur_len * sizeof(cell));
  slice_buf_release(obase);
  hp[0] = ndata;
  hp[2] = cur_len;
  hp[3] = nbase;
  return s;
}

/* -------------------------------------------------------------------------
 * OOP Allocator & O(1) Virtual Method Table (VTable) Natives
 * ------------------------------------------------------------------------- */
/* __oop_alloc(cells, class_id) */
static cell AMX_NATIVE_CALL n_oop_alloc(AMX *amx, const cell *params)
{
  cell ncells, class_id, obj;
  cell *p;
  (void)amx;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  ncells = params[1];
  class_id = params[2];
  if (ncells < 1) ncells = 1;
  obj = vmheap_alloc_cells((size_t)ncells);
  p = vmheap_translate(obj);
  if (p != NULL) p[0] = class_id;
  return obj;
}

/* __oop_set(val, offset, obj) */
static cell AMX_NATIVE_CALL n_oop_set(AMX *amx, const cell *params)
{
  cell val, offset, obj;
  if (params[0] < 3 * (cell)sizeof(cell)) return 0;
  val = params[1];
  offset = params[2];
  obj = params[3];
  rt_write_cell(amx, obj + offset * (cell)sizeof(cell), val);
  return obj;
}

/* __oop_clone(cells, src) */
static cell AMX_NATIVE_CALL n_oop_clone(AMX *amx, const cell *params)
{
  cell ncells, src, dst;
  cell *sp = NULL, *dp;
  if (params[0] < 2 * (cell)sizeof(cell) || params[2] == 0) return 0;
  ncells = params[1];
  src = params[2];
  if (ncells < 1) ncells = 1;
  dst = vmheap_alloc_cells((size_t)ncells);
  dp = vmheap_translate(dst);
  if (dp != NULL && amx_GetAddr(amx, src, &sp) == AMX_ERR_NONE && sp != NULL)
    memcpy(dp, sp, (size_t)ncells * sizeof(cell));
  return dst;
}

static cell AMX_NATIVE_CALL n_oop_push_this(AMX *amx, const cell *params)
{
  if (params[0] >= (cell)sizeof(cell)) {
    if (g_oop_tp >= OOP_THIS_MAX) {
      amx_RaiseError(amx, AMX_ERR_STACKERR);
      return params[1];
    }
    g_oop_this[g_oop_tp++] = params[1];
    return params[1];
  }
  return 0;
}

static cell AMX_NATIVE_CALL n_oop_pop_this(AMX *amx, const cell *params)
{
  (void)amx; (void)params;
  if (g_oop_tp > 0)
    return g_oop_this[--g_oop_tp];
  return 0;
}

/* __vm_vtable_set(class_id, slot, func_addr) */
static cell AMX_NATIVE_CALL n_vm_vtable_set(AMX *amx, const cell *params)
{
  int cid, slot;
  (void)amx;
  if (params[0] < 3 * (cell)sizeof(cell)) return 0;
  cid = (int)params[1];
  slot = (int)params[2];
  if (cid >= 0 && cid < VTABLE_MAX_CLASSES && slot >= 0 && slot < VTABLE_MAX_SLOTS) {
    g_vtable[cid][slot] = params[3];
    g_vtable_valid[cid][slot] = 1;
  }
  return 0;
}

/* __vm_vtable_call(slot, this_obj, arg1, arg2, ...) -> O(1) dynamic dispatch! */
static cell AMX_NATIVE_CALL n_vm_vtable_call(AMX *amx, const cell *params)
{
  int total_args = (int)(params[0] / sizeof(cell));
  int slot, cid, nargs, k, err;
  cell this_obj, func_addr, ret = 0;
  cell args[64];
  AMX_HEADER *hdr;
  unsigned char *data;

  cell saved_cip, saved_frm, saved_stk, saved_alt, saved_hea;
  cell saved_reset_stk, saved_reset_hea;
  int saved_paramcount;
  unsigned char *caller_stack = NULL;
  size_t caller_stack_bytes = 0;

  if (total_args < 2) return 0;
  slot = (int)params[1];
  this_obj = params[2];
  cid = (int)rt_read_cell(amx, this_obj);

  if (cid < 0 || cid >= VTABLE_MAX_CLASSES || slot < 0 || slot >= VTABLE_MAX_SLOTS ||
      !g_vtable_valid[cid][slot]) {
    amx_RaiseError(amx, AMX_ERR_NOTFOUND);
    return 0;
  }
  func_addr = g_vtable[cid][slot];

  nargs = total_args - 1; /* includes this_obj as arg 0 */
  if (nargs > 64) nargs = 64;
  for (k = 0; k < nargs; k++)
    args[k] = params[2 + k];

  hdr = (AMX_HEADER *)amx->base;
  data = (amx->data != NULL) ? amx->data : (amx->base + (int)hdr->dat);

  saved_cip = amx->cip;
  saved_frm = amx->frm;
  saved_stk = amx->stk;
  saved_alt = amx->alt;
  saved_hea = amx->hea;
  saved_reset_stk = amx->reset_stk;
  saved_reset_hea = amx->reset_hea;
  saved_paramcount = amx->paramcount;

  caller_stack_bytes = (size_t)(amx->stp - saved_stk);
  if (caller_stack_bytes > 0) {
    caller_stack = (unsigned char *)malloc(caller_stack_bytes);
    if (caller_stack == NULL) return 0;
    memcpy(caller_stack, data + saved_stk, caller_stack_bytes);
  }

  amx->stk = amx->stp;
  amx->reset_stk = amx->stp;
  amx->reset_hea = amx->hea;
  amx->paramcount = 0;
  amx->error = AMX_ERR_NONE;

  for (k = nargs - 1; k >= 0; k--)
    amx_Push(amx, args[k]);

  amx->cip = func_addr;
  err = amx_Exec(amx, &ret, AMX_EXEC_ADDR);

  if (caller_stack != NULL) {
    memcpy(data + saved_stk, caller_stack, caller_stack_bytes);
    free(caller_stack);
  }
  amx->cip = saved_cip;
  amx->frm = saved_frm;
  amx->stk = saved_stk;
  amx->alt = saved_alt;
  if (amx->hea < saved_hea)
    amx->hea = saved_hea;
  amx->reset_stk = saved_reset_stk;
  amx->reset_hea = saved_reset_hea;
  amx->paramcount = saved_paramcount;
  amx->error = (err != AMX_ERR_NONE) ? err : AMX_ERR_NONE;

  return ret;
}

static const AMX_NATIVE_INFO rt_natives[] = {
  { "__rt_heap_alloc",    n_rt_heap_alloc    },
  { "__rt_heap_free",     n_rt_heap_free     },
  { "__rt_mem_get",       n_rt_mem_get       },
  { "__rt_mem_set",       n_rt_mem_set       },
  { "__rt_bounds_err",    n_rt_bounds_err    },
  { "__str_empty_ptr",    n_str_empty_ptr    },
  { "__str_free",         n_str_free         },
  { "__str_clone",        n_str_clone        },
  { "__str_from_cstr",    n_str_from_cstr    },
  { "__str_cstr",         n_str_cstr         },
  { "__str_sub",          n_str_sub          },
  { "__str_sub_end",      n_str_sub_end      },
  { "__str_concat",       n_str_concat       },
  { "__str_append_cstr",  n_str_append_cstr  },
  { "__str_cstr_concat",  n_str_cstr_concat  },
  { "__str_eq",           n_str_eq           },
  { "__str_eq_cstr",      n_str_eq_cstr      },
  { "__slice_make",       n_slice_make       },
  { "__slice_make1",      n_slice_make1      },
  { "__slice_make2",      n_slice_make2      },
  { "__slice_len",        n_slice_len        },
  { "__slice_cap",        n_slice_cap        },
  { "__slice_idx",        n_slice_idx        },
  { "__slice_sub",        n_slice_sub        },
  { "__slice_sub_end",    n_slice_sub_end    },
  { "__slice_append_rev", n_slice_append_rev },
  { "__slice_lit_rev",    n_slice_lit_rev    },
  { "__slice_copy",       n_slice_copy       },
  { "__slice_clone",      n_slice_clone      },
  { "__slice_free",       n_slice_free       },
  { "__slice_reserve",    n_slice_reserve    },
  { "__slice_shrink",     n_slice_shrink     },
  { "__oop_alloc",        n_oop_alloc        },
  { "__oop_set",          n_oop_set          },
  { "__oop_clone",        n_oop_clone        },
  { "__oop_push_this",    n_oop_push_this    },
  { "__oop_pop_this",     n_oop_pop_this     },
  { "__vm_vtable_set",    n_vm_vtable_set    },
  { "__vm_vtable_call",   n_vm_vtable_call   },
  { NULL, NULL }
};

int AMXEXPORT amx_RtInit(AMX *amx)
{
  amx_RtCleanup(amx);
  amx_SetVmHeapTranslator(vmheap_translate);
  return amx_Register(amx, rt_natives, -1);
}

int AMXEXPORT amx_RtCleanup(AMX *amx)
{
  int i;
  (void)amx;
  for (i = 1; i <= g_high_block; i++) {
    if (g_blocks[i].used && g_blocks[i].cells != NULL) {
      free(g_blocks[i].cells);
      g_blocks[i].cells = NULL;
    }
    g_blocks[i].used = 0;
    g_blocks[i].num_cells = 0;
    g_blocks[i].next_free = 0;
  }
  g_free_head = 0;
  g_high_block = 0;
  g_empty_str_addr = 0;
  g_oop_tp = 0;
  memset(g_vtable, 0, sizeof(g_vtable));
  memset(g_vtable_valid, 0, sizeof(g_vtable_valid));
  amx_SetVmHeapTranslator(NULL);
  return AMX_ERR_NONE;
}
