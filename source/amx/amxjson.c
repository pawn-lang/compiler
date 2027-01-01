#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>

#include "amxjson.h"

#define JTYPE_NULL   0
#define JTYPE_BOOL   1
#define JTYPE_INT    2
#define JTYPE_FLOAT  3
#define JTYPE_STRING 4
#define JTYPE_ARRAY  5
#define JTYPE_OBJECT 6

#define JHANDLE_TAG     0x40000000
#define JSON_MAX_DEPTH  128
static cell jhandle_make(int id) { return (id > 0) ? (cell)(id | JHANDLE_TAG) : 0; }
#define JHANDLE_MAKE(id) jhandle_make(id)
#define JHANDLE_ID(h)    ((int)((h) & ~JHANDLE_TAG))

typedef struct s_jnode {
  int used;
  int type;
  int next_free;      /* O(1) free-list chain when used == 0 */
  int visiting;       /* cycle guard for stringify / clone / free */
  cell ival;          /* bool (0/1), int, or float bits */
  char *sval;         /* for JTYPE_STRING */
  size_t slen;
  int *items;         /* for JTYPE_ARRAY (child handle IDs) */
  char **keys;        /* for JTYPE_OBJECT */
  int *vals;          /* for JTYPE_OBJECT (child handle IDs) */
  size_t len;
  size_t cap;
} JNode;

static JNode *g_nodes = NULL;
static size_t g_node_cap = 0;
static size_t g_node_count = 0; /* 1-based handles: index 1..g_node_count */
static int g_free_node_head = 0;
static int g_null_sentinel_id = 0;

typedef struct s_jstatic_map {
  cell amx_addr;
  int node_id;
} JStaticMap;
static JStaticMap *g_static_map = NULL;
static size_t g_static_count = 0;
static size_t g_static_cap = 0;

/* Last formatted string cache for 2-step len+copy */
static char *g_str_cache = NULL;
static size_t g_str_cache_len = 0;
static int g_str_cache_node = -1;
static int g_str_cache_mode = -1; /* 0 = to_str, 1 = stringify */

static void cache_clear(void)
{
  if (g_str_cache != NULL) {
    free(g_str_cache);
    g_str_cache = NULL;
  }
  g_str_cache_len = 0;
  g_str_cache_node = -1;
  g_str_cache_mode = -1;
}

static int jnode_alloc(int type)
{
  if (g_free_node_head > 0 && (size_t)g_free_node_head <= g_node_count) {
    int id = g_free_node_head;
    g_free_node_head = g_nodes[id].next_free;
    memset(&g_nodes[id], 0, sizeof(JNode));
    g_nodes[id].used = 1;
    g_nodes[id].type = type;
    return id;
  }
  if (g_node_count + 1 >= g_node_cap) {
    size_t ncap = (g_node_cap < 256) ? 256 : (g_node_cap * 2);
    JNode *nn = (JNode *)realloc(g_nodes, ncap * sizeof(JNode));
    if (nn == NULL)
      return 0;
    g_nodes = nn;
    g_node_cap = ncap;
  }
  g_node_count++;
  memset(&g_nodes[g_node_count], 0, sizeof(JNode));
  g_nodes[g_node_count].used = 1;
  g_nodes[g_node_count].type = type;
  return (int)g_node_count;
}

static int jnode_null_const_id(void)
{
  if (g_null_sentinel_id == 0)
    g_null_sentinel_id = jnode_alloc(JTYPE_NULL);
  return g_null_sentinel_id;
}

static JNode *jnode_get(int id)
{
  if (id <= 0 || (size_t)id > g_node_count)
    return NULL;
  if (!g_nodes[id].used)
    return NULL;
  return &g_nodes[id];
}

static void jnode_free_recursive_depth(int id, int depth)
{
  JNode *n;
  size_t i;
  if (id <= 0 || id == g_null_sentinel_id || depth > JSON_MAX_DEPTH)
    return;
  n = jnode_get(id);
  if (n == NULL || n->visiting)
    return;
  n->visiting = 1;
  cache_clear();
  if (n->type == JTYPE_STRING) {
    free(n->sval);
  } else if (n->type == JTYPE_ARRAY) {
    int *items = n->items;
    size_t len = n->len;
    n->items = NULL;
    n->len = 0;
    for (i = 0; i < len; i++)
      jnode_free_recursive_depth(items[i], depth + 1);
    free(items);
  } else if (n->type == JTYPE_OBJECT) {
    char **keys = n->keys;
    int *vals = n->vals;
    size_t len = n->len;
    n->keys = NULL;
    n->vals = NULL;
    n->len = 0;
    for (i = 0; i < len; i++) {
      free(keys[i]);
      jnode_free_recursive_depth(vals[i], depth + 1);
    }
    free(keys);
    free(vals);
  }
  n = &g_nodes[id];
  memset(n, 0, sizeof(JNode));
  n->next_free = g_free_node_head;
  g_free_node_head = id;
}

static void jnode_free_recursive(int id)
{
  jnode_free_recursive_depth(id, 0);
}

static int jnode_make_str_c(const char *s, size_t len)
{
  int id = jnode_alloc(JTYPE_STRING);
  JNode *n = jnode_get(id);
  if (n == NULL)
    return 0;
  n->sval = (char *)malloc(len + 1);
  if (n->sval == NULL)
    return id;
  if (len > 0 && s != NULL)
    memcpy(n->sval, s, len);
  n->sval[len] = '\0';
  n->slen = len;
  return id;
}

static int jnode_arr_push_id(int arr_id, int val_id)
{
  JNode *n = jnode_get(arr_id);
  if (n == NULL || n->type != JTYPE_ARRAY)
    return arr_id;
  if (n->len >= n->cap) {
    size_t ncap = (n->cap < 4) ? 4 : (n->cap * 2);
    int *ni = (int *)realloc(n->items, ncap * sizeof(int));
    if (ni == NULL)
      return arr_id;
    n->items = ni;
    n->cap = ncap;
  }
  n->items[n->len++] = val_id;
  cache_clear();
  return arr_id;
}

static int jnode_obj_set_c(int obj_id, const char *key, int val_id)
{
  JNode *n = jnode_get(obj_id);
  size_t i;
  if (n == NULL || n->type != JTYPE_OBJECT || key == NULL)
    return obj_id;
  cache_clear();
  for (i = 0; i < n->len; i++) {
    if (strcmp(n->keys[i], key) == 0) {
      int old_id = n->vals[i];
      n->vals[i] = val_id;
      if (old_id != val_id && old_id != 0)
        jnode_free_recursive(old_id);
      return obj_id;
    }
  }
  if (n->len >= n->cap) {
    size_t ncap = (n->cap < 4) ? 4 : (n->cap * 2);
    char **nk = (char **)realloc(n->keys, ncap * sizeof(char *));
    int *nv;
    if (nk == NULL)
      return obj_id;
    n->keys = nk;
    nv = (int *)realloc(n->vals, ncap * sizeof(int));
    if (nv == NULL)
      return obj_id;
    n->vals = nv;
    n->cap = ncap;
  }
  {
    size_t klen = strlen(key);
    char *kc = (char *)malloc(klen + 1);
    if (kc == NULL)
      return obj_id;
    memcpy(kc, key, klen + 1);
    n->keys[n->len] = kc;
    n->vals[n->len] = val_id;
    n->len++;
  }
  return obj_id;
}

static int jnode_obj_get_c(int obj_id, const char *key)
{
  JNode *n = jnode_get(obj_id);
  size_t i;
  if (n == NULL || n->type != JTYPE_OBJECT || key == NULL)
    return jnode_null_const_id();
  for (i = 0; i < n->len; i++) {
    if (strcmp(n->keys[i], key) == 0)
      return n->vals[i];
  }
  return jnode_null_const_id();
}

static int jnode_clone_recursive_depth(int id, int depth)
{
  JNode *n = jnode_get(id);
  int dst;
  size_t i;
  if (n == NULL || depth > JSON_MAX_DEPTH || n->visiting)
    return jnode_alloc(JTYPE_NULL);
  switch (n->type) {
  case JTYPE_NULL:
    return jnode_alloc(JTYPE_NULL);
  case JTYPE_BOOL:
  case JTYPE_INT:
  case JTYPE_FLOAT:
    dst = jnode_alloc(n->type);
    if (jnode_get(dst) != NULL)
      jnode_get(dst)->ival = jnode_get(id)->ival;
    return dst;
  case JTYPE_STRING:
    return jnode_make_str_c(n->sval, n->slen);
  case JTYPE_ARRAY:
    n->visiting = 1;
    dst = jnode_alloc(JTYPE_ARRAY);
    n = jnode_get(id);
    for (i = 0; n != NULL && i < n->len; i++) {
      int child = jnode_clone_recursive_depth(n->items[i], depth + 1);
      n = jnode_get(id); /* re-fetch after possible realloc */
      jnode_arr_push_id(dst, child);
    }
    if (n != NULL) n->visiting = 0;
    return dst;
  case JTYPE_OBJECT:
    n->visiting = 1;
    dst = jnode_alloc(JTYPE_OBJECT);
    n = jnode_get(id);
    for (i = 0; n != NULL && i < n->len; i++) {
      char *kcopy = NULL;
      int child;
      size_t klen = strlen(n->keys[i]);
      kcopy = (char *)malloc(klen + 1);
      if (kcopy != NULL) memcpy(kcopy, n->keys[i], klen + 1);
      child = jnode_clone_recursive_depth(n->vals[i], depth + 1);
      n = jnode_get(id); /* re-fetch after possible realloc */
      if (kcopy != NULL) {
        jnode_obj_set_c(dst, kcopy, child);
        free(kcopy);
      }
    }
    if (n != NULL) n->visiting = 0;
    return dst;
  default:
    return jnode_alloc(JTYPE_NULL);
  }
}

static int jnode_clone_recursive(int id)
{
  return jnode_clone_recursive_depth(id, 0);
}

/* -------------------------------------------------------------------------
 * Helpers to read Pawn C-strings and Pawn dynamic string handles
 * ------------------------------------------------------------------------- */
static char *read_pawn_cstr(AMX *amx, cell amx_addr, size_t *out_len)
{
  cell *ptr = NULL;
  int len = 0;
  char *buf;
  if (amx_GetAddr(amx, amx_addr, &ptr) != AMX_ERR_NONE || ptr == NULL) {
    buf = (char *)malloc(1);
    if (buf) buf[0] = '\0';
    if (out_len) *out_len = 0;
    return buf;
  }
  amx_StrLen(ptr, &len);
  buf = (char *)malloc((size_t)len + 1);
  if (buf == NULL) {
    if (out_len) *out_len = 0;
    return NULL;
  }
  amx_GetString(buf, ptr, 0, (size_t)len + 1);
  if (out_len) *out_len = (size_t)len;
  return buf;
}

static char *read_pawn_dynstr(AMX *amx, cell handle, size_t *out_len)
{
  cell *hdr = NULL;
  cell *cells = NULL;
  cell data_addr;
  size_t slen, i;
  char *buf;

  if (handle == 0 || amx_GetAddr(amx, handle, &hdr) != AMX_ERR_NONE || hdr == NULL) {
    buf = (char *)malloc(1);
    if (buf) buf[0] = '\0';
    if (out_len) *out_len = 0;
    return buf;
  }
  data_addr = hdr[0];
  slen = (hdr[1] > 0) ? (size_t)hdr[1] : 0;
  buf = (char *)malloc(slen + 1);
  if (buf == NULL) {
    if (out_len) *out_len = 0;
    return NULL;
  }
  if (slen > 0 && amx_GetAddr(amx, data_addr, &cells) == AMX_ERR_NONE && cells != NULL) {
    for (i = 0; i < slen; i++)
      buf[i] = (char)(cells[i] & 0xFF);
  } else {
    slen = 0;
  }
  buf[slen] = '\0';
  if (out_len) *out_len = slen;
  return buf;
}

/* -------------------------------------------------------------------------
 * Dynamic String Builder for JSON Stringify
 * ------------------------------------------------------------------------- */
typedef struct s_sbuf {
  char *data;
  size_t len;
  size_t cap;
} SBuf;

static void sbuf_ensure(SBuf *b, size_t extra)
{
  if (b->len + extra + 1 > b->cap) {
    size_t ncap = (b->cap < 64) ? 64 : (b->cap * 2);
    char *nd;
    while (ncap < b->len + extra + 1)
      ncap *= 2;
    nd = (char *)realloc(b->data, ncap);
    if (nd == NULL)
      return;
    b->data = nd;
    b->cap = ncap;
  }
}

static void sbuf_putc(SBuf *b, char c)
{
  sbuf_ensure(b, 1);
  if (b->data != NULL) {
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
  }
}

static void sbuf_puts(SBuf *b, const char *s, size_t n)
{
  sbuf_ensure(b, n);
  if (b->data != NULL) {
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
  }
}

static void sbuf_escape_str(SBuf *b, const char *s, size_t n)
{
  size_t i;
  sbuf_putc(b, '"');
  for (i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"')       sbuf_puts(b, "\\\"", 2);
    else if (c == '\\') sbuf_puts(b, "\\\\", 2);
    else if (c == '\n') sbuf_puts(b, "\\n", 2);
    else if (c == '\r') sbuf_puts(b, "\\r", 2);
    else if (c == '\t') sbuf_puts(b, "\\t", 2);
    else if (c == '\b') sbuf_puts(b, "\\b", 2);
    else if (c == '\f') sbuf_puts(b, "\\f", 2);
    else if (c < 0x20) {
      char esc[8];
      int l = snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
      if (l > 0) sbuf_puts(b, esc, (size_t)l);
    } else sbuf_putc(b, (char)c);
  }
  sbuf_putc(b, '"');
}

static void stringify_node_depth(SBuf *b, int id, int depth)
{
  JNode *n = jnode_get(id);
  size_t i;
  if (n == NULL || depth > JSON_MAX_DEPTH || n->visiting) {
    sbuf_puts(b, "null", 4);
    return;
  }
  switch (n->type) {
  case JTYPE_NULL:
    sbuf_puts(b, "null", 4);
    break;
  case JTYPE_BOOL:
    if (n->ival) sbuf_puts(b, "true", 4);
    else         sbuf_puts(b, "false", 5);
    break;
  case JTYPE_INT: {
    char num[32];
    int l = snprintf(num, sizeof(num), "%d", (int)n->ival);
    if (l > 0) sbuf_puts(b, num, (size_t)l);
    break;
  }
  case JTYPE_FLOAT: {
    char num[64];
    float fv = amx_ctof(n->ival);
    int l = snprintf(num, sizeof(num), "%.6g", (double)fv);
    if (l > 0) sbuf_puts(b, num, (size_t)l);
    break;
  }
  case JTYPE_STRING:
    sbuf_escape_str(b, n->sval ? n->sval : "", n->slen);
    break;
  case JTYPE_ARRAY:
    n->visiting = 1;
    sbuf_putc(b, '[');
    for (i = 0; i < n->len; i++) {
      if (i > 0) sbuf_putc(b, ',');
      stringify_node_depth(b, n->items[i], depth + 1);
    }
    sbuf_putc(b, ']');
    n->visiting = 0;
    break;
  case JTYPE_OBJECT:
    n->visiting = 1;
    sbuf_putc(b, '{');
    for (i = 0; i < n->len; i++) {
      if (i > 0) sbuf_putc(b, ',');
      sbuf_escape_str(b, n->keys[i], strlen(n->keys[i]));
      sbuf_putc(b, ':');
      stringify_node_depth(b, n->vals[i], depth + 1);
    }
    sbuf_putc(b, '}');
    n->visiting = 0;
    break;
  default:
    sbuf_puts(b, "null", 4);
    break;
  }
}

static void stringify_node(SBuf *b, int id)
{
  stringify_node_depth(b, id, 0);
}

static void prepare_str_cache(int id, int mode)
{
  JNode *n = jnode_get(id);
  SBuf b;
  cache_clear();
  g_str_cache_node = id;
  g_str_cache_mode = mode;

  if (mode == 0) {
    /* __json_to_str */
    if (n == NULL || n->type == JTYPE_NULL) {
      g_str_cache = (char *)malloc(1);
      if (g_str_cache) g_str_cache[0] = '\0';
      g_str_cache_len = 0;
      return;
    }
    if (n->type == JTYPE_STRING) {
      g_str_cache = (char *)malloc(n->slen + 1);
      if (g_str_cache != NULL) {
        if (n->slen > 0 && n->sval != NULL)
          memcpy(g_str_cache, n->sval, n->slen);
        g_str_cache[n->slen] = '\0';
        g_str_cache_len = n->slen;
      }
      return;
    }
  }

  memset(&b, 0, sizeof(b));
  stringify_node(&b, id);
  g_str_cache = b.data;
  g_str_cache_len = b.len;
}

/* -------------------------------------------------------------------------
 * Recursive-Descent JSON Parser
 * ------------------------------------------------------------------------- */
typedef struct s_jparser {
  const char *src;
  size_t pos;
  size_t len;
  int depth;
} JParser;

static void jp_ws(JParser *p)
{
  while (p->pos < p->len) {
    char c = p->src[p->pos];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
      p->pos++;
    else
      break;
  }
}

static char *jp_parse_raw_string(JParser *p, size_t *out_len)
{
  SBuf b;
  memset(&b, 0, sizeof(b));
  if (p->pos < p->len && p->src[p->pos] == '"')
    p->pos++;
  while (p->pos < p->len) {
    char c = p->src[p->pos++];
    if (c == '"')
      break;
    if (c == '\\' && p->pos < p->len) {
      char e = p->src[p->pos++];
      if (e == 'n') sbuf_putc(&b, '\n');
      else if (e == 'r') sbuf_putc(&b, '\r');
      else if (e == 't') sbuf_putc(&b, '\t');
      else if (e == 'b') sbuf_putc(&b, '\b');
      else if (e == 'f') sbuf_putc(&b, '\f');
      else sbuf_putc(&b, e);
    } else {
      sbuf_putc(&b, c);
    }
  }
  if (b.data == NULL) {
    b.data = (char *)malloc(1);
    if (b.data) b.data[0] = '\0';
  }
  if (out_len) *out_len = b.len;
  return b.data;
}

static int jp_parse_value(JParser *p);

static int jp_parse_number(JParser *p)
{
  size_t start = p->pos;
  int is_float = 0;
  char tmp[64];
  size_t nlen;

  if (p->pos < p->len && p->src[p->pos] == '-')
    p->pos++;
  while (p->pos < p->len && isdigit((unsigned char)p->src[p->pos]))
    p->pos++;
  if (p->pos < p->len && p->src[p->pos] == '.') {
    is_float = 1;
    p->pos++;
    while (p->pos < p->len && isdigit((unsigned char)p->src[p->pos]))
      p->pos++;
  }
  if (p->pos < p->len && (p->src[p->pos] == 'e' || p->src[p->pos] == 'E')) {
    is_float = 1;
    p->pos++;
    if (p->pos < p->len && (p->src[p->pos] == '+' || p->src[p->pos] == '-'))
      p->pos++;
    while (p->pos < p->len && isdigit((unsigned char)p->src[p->pos]))
      p->pos++;
  }
  nlen = p->pos - start;
  if (nlen >= sizeof(tmp)) nlen = sizeof(tmp) - 1;
  memcpy(tmp, p->src + start, nlen);
  tmp[nlen] = '\0';

  if (is_float) {
    float fv = (float)strtod(tmp, NULL);
    int id = jnode_alloc(JTYPE_FLOAT);
    if (jnode_get(id) != NULL)
      jnode_get(id)->ival = amx_ftoc(fv);
    return id;
  } else {
    int iv = (int)strtol(tmp, NULL, 10);
    int id = jnode_alloc(JTYPE_INT);
    if (jnode_get(id) != NULL)
      jnode_get(id)->ival = (cell)iv;
    return id;
  }
}

static int jp_parse_value(JParser *p)
{
  char c;
  jp_ws(p);
  if (p->pos >= p->len || p->depth >= JSON_MAX_DEPTH)
    return jnode_alloc(JTYPE_NULL);
  c = p->src[p->pos];
  if (c == '"') {
    size_t slen = 0;
    char *s = jp_parse_raw_string(p, &slen);
    int id = jnode_make_str_c(s, slen);
    free(s);
    return id;
  }
  if (c == '{') {
    int obj = jnode_alloc(JTYPE_OBJECT);
    p->pos++;
    p->depth++;
    jp_ws(p);
    if (p->pos < p->len && p->src[p->pos] == '}') {
      p->pos++;
      p->depth--;
      return obj;
    }
    while (p->pos < p->len) {
      size_t klen = 0;
      char *key;
      int val;
      jp_ws(p);
      if (p->pos >= p->len || p->src[p->pos] != '"')
        break;
      key = jp_parse_raw_string(p, &klen);
      jp_ws(p);
      if (p->pos < p->len && p->src[p->pos] == ':')
        p->pos++;
      val = jp_parse_value(p);
      jnode_obj_set_c(obj, key, val);
      free(key);
      jp_ws(p);
      if (p->pos < p->len && p->src[p->pos] == ',') {
        p->pos++;
        continue;
      }
      if (p->pos < p->len && p->src[p->pos] == '}') {
        p->pos++;
        break;
      }
      break;
    }
    p->depth--;
    return obj;
  }
  if (c == '[') {
    int arr = jnode_alloc(JTYPE_ARRAY);
    p->pos++;
    p->depth++;
    jp_ws(p);
    if (p->pos < p->len && p->src[p->pos] == ']') {
      p->pos++;
      p->depth--;
      return arr;
    }
    while (p->pos < p->len) {
      int val = jp_parse_value(p);
      jnode_arr_push_id(arr, val);
      jp_ws(p);
      if (p->pos < p->len && p->src[p->pos] == ',') {
        p->pos++;
        continue;
      }
      if (p->pos < p->len && p->src[p->pos] == ']') {
        p->pos++;
        break;
      }
      break;
    }
    p->depth--;
    return arr;
  }
  if (c == 't' && p->pos + 4 <= p->len && memcmp(p->src + p->pos, "true", 4) == 0) {
    int id = jnode_alloc(JTYPE_BOOL);
    p->pos += 4;
    if (jnode_get(id) != NULL) jnode_get(id)->ival = 1;
    return id;
  }
  if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->src + p->pos, "false", 5) == 0) {
    int id = jnode_alloc(JTYPE_BOOL);
    p->pos += 5;
    if (jnode_get(id) != NULL) jnode_get(id)->ival = 0;
    return id;
  }
  if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->src + p->pos, "null", 4) == 0) {
    p->pos += 4;
    return jnode_alloc(JTYPE_NULL);
  }
  if (c == '-' || isdigit((unsigned char)c))
    return jp_parse_number(p);
  return jnode_alloc(JTYPE_NULL);
}

static int parse_json_str(const char *s, size_t len)
{
  JParser p;
  p.src = s ? s : "";
  p.pos = 0;
  p.len = len;
  p.depth = 0;
  return jp_parse_value(&p);
}

/* -------------------------------------------------------------------------
 * .env Parser (KEY=VALUE -> JSON Object)
 * ------------------------------------------------------------------------- */
static int env_make_val(const char *val, size_t vlen, int quoted)
{
  if (!quoted) {
    if (vlen == 4 && memcmp(val, "true", 4) == 0) {
      int id = jnode_alloc(JTYPE_BOOL);
      if (jnode_get(id)) jnode_get(id)->ival = 1;
      return id;
    }
    if (vlen == 5 && memcmp(val, "false", 5) == 0) {
      int id = jnode_alloc(JTYPE_BOOL);
      if (jnode_get(id)) jnode_get(id)->ival = 0;
      return id;
    }
    if (vlen == 4 && memcmp(val, "null", 4) == 0) {
      return jnode_alloc(JTYPE_NULL);
    }
    if (vlen > 0) {
      size_t i = 0;
      int has_dot = 0, valid_num = 1;
      if (val[0] == '-') i = 1;
      if (i >= vlen) valid_num = 0;
      for (; i < vlen && valid_num; i++) {
        if (val[i] == '.' && !has_dot) has_dot = 1;
        else if (!isdigit((unsigned char)val[i])) valid_num = 0;
      }
      if (valid_num) {
        JParser p;
        p.src = val;
        p.pos = 0;
        p.len = vlen;
        p.depth = 0;
        return jp_parse_number(&p);
      }
    }
  }
  return jnode_make_str_c(val, vlen);
}

static int parse_env_str(const char *s, size_t len)
{
  int obj = jnode_alloc(JTYPE_OBJECT);
  size_t pos = 0;

  while (pos < len) {
    size_t lstart, lend, eq, kstart, kend, vstart, vend;
    int quoted = 0;
    char qch = 0;
    char *key;

    while (pos < len && (s[pos] == '\r' || s[pos] == '\n'))
      pos++;
    if (pos >= len)
      break;
    lstart = pos;
    while (pos < len && s[pos] != '\r' && s[pos] != '\n')
      pos++;
    lend = pos;

    while (lstart < lend && (s[lstart] == ' ' || s[lstart] == '\t'))
      lstart++;
    if (lstart >= lend || s[lstart] == '#')
      continue;

    /* Optional "export " prefix */
    if (lend - lstart > 7 && memcmp(s + lstart, "export", 6) == 0 &&
        (s[lstart + 6] == ' ' || s[lstart + 6] == '\t')) {
      lstart += 6;
      while (lstart < lend && (s[lstart] == ' ' || s[lstart] == '\t'))
        lstart++;
    }

    eq = lstart;
    while (eq < lend && s[eq] != '=')
      eq++;
    if (eq >= lend)
      continue;

    kstart = lstart;
    kend = eq;
    while (kend > kstart && (s[kend - 1] == ' ' || s[kend - 1] == '\t'))
      kend--;
    if (kend <= kstart)
      continue;

    vstart = eq + 1;
    while (vstart < lend && (s[vstart] == ' ' || s[vstart] == '\t'))
      vstart++;
    vend = lend;

    if (vstart < vend && (s[vstart] == '"' || s[vstart] == '\'')) {
      qch = s[vstart++];
      quoted = 1;
      vend = vstart;
      while (vend < lend && s[vend] != qch)
        vend++;
    } else {
      /* Strip inline # comment */
      size_t p;
      for (p = vstart; p < vend; p++) {
        if (s[p] == '#' && (p == vstart || s[p - 1] == ' ' || s[p - 1] == '\t')) {
          vend = p;
          break;
        }
      }
      while (vend > vstart && (s[vend - 1] == ' ' || s[vend - 1] == '\t'))
        vend--;
    }

    key = (char *)malloc(kend - kstart + 1);
    if (key != NULL) {
      int vnode;
      memcpy(key, s + kstart, kend - kstart);
      key[kend - kstart] = '\0';
      vnode = env_make_val(s + vstart, vend - vstart, quoted);
      jnode_obj_set_c(obj, key, vnode);
      free(key);
    }
  }
  return obj;
}

static char *read_pawn_dynstr(AMX *amx, cell handle, size_t *out_len);

static int import_static_json(AMX *amx, cell amx_addr)
{
  size_t i;
  cell *hdr = NULL;
  int t, id;

  if (amx_addr < 0)
    return 0;
  for (i = 0; i < g_static_count; i++) {
    if (g_static_map[i].amx_addr == amx_addr)
      return g_static_map[i].node_id;
  }
  if (amx_GetAddr(amx, amx_addr, &hdr) != AMX_ERR_NONE || hdr == NULL)
    return 0;

  t = (int)hdr[0];
  if (t == JTYPE_NULL) {
    id = jnode_alloc(JTYPE_NULL);
  } else if (t == JTYPE_BOOL || t == JTYPE_INT || t == JTYPE_FLOAT) {
    id = jnode_alloc(t);
    if (jnode_get(id) != NULL)
      jnode_get(id)->ival = hdr[1];
  } else if (t == JTYPE_STRING) {
    size_t slen = 0;
    char *s = read_pawn_dynstr(amx, hdr[1], &slen);
    id = jnode_make_str_c(s, slen);
    free(s);
  } else if (t == JTYPE_ARRAY) {
    cell elems_addr = hdr[1];
    int count = (int)hdr[2];
    cell *elems = NULL;
    int k;
    id = jnode_alloc(JTYPE_ARRAY);
    if (count > 0 && elems_addr != 0 && amx_GetAddr(amx, elems_addr, &elems) == AMX_ERR_NONE && elems != NULL) {
      for (k = 0; k < count; k++) {
        int child = import_static_json(amx, elems[k]);
        jnode_arr_push_id(id, child);
      }
    }
  } else if (t == JTYPE_OBJECT) {
    cell keys_addr = hdr[1];
    cell vals_addr = hdr[2];
    int count = (int)hdr[3];
    cell *keys = NULL, *vals = NULL;
    int k;
    id = jnode_alloc(JTYPE_OBJECT);
    if (count > 0 && keys_addr != 0 && vals_addr != 0 &&
        amx_GetAddr(amx, keys_addr, &keys) == AMX_ERR_NONE && keys != NULL &&
        amx_GetAddr(amx, vals_addr, &vals) == AMX_ERR_NONE && vals != NULL) {
      for (k = 0; k < count; k++) {
        char *kstr = read_pawn_dynstr(amx, keys[k], NULL);
        int child = import_static_json(amx, vals[k]);
        if (kstr != NULL) {
          jnode_obj_set_c(id, kstr, child);
          free(kstr);
        }
      }
    }
  } else {
    id = jnode_alloc(JTYPE_NULL);
  }

  if (g_static_count >= g_static_cap) {
    size_t ncap = (g_static_cap < 32) ? 32 : (g_static_cap * 2);
    JStaticMap *nm = (JStaticMap *)realloc(g_static_map, ncap * sizeof(JStaticMap));
    if (nm != NULL) {
      g_static_map = nm;
      g_static_cap = ncap;
    }
  }
  if (g_static_count < g_static_cap) {
    g_static_map[g_static_count].amx_addr = amx_addr;
    g_static_map[g_static_count].node_id = id;
    g_static_count++;
  }
  return id;
}

static int jnode_resolve(AMX *amx, cell handle)
{
  if (handle == 0)
    return 0;
  if ((handle & JHANDLE_TAG) != 0)
    return JHANDLE_ID(handle);
  return import_static_json(amx, handle);
}

/* -------------------------------------------------------------------------
 * AMX Natives
 * ------------------------------------------------------------------------- */
static cell AMX_NATIVE_CALL n_json_null(AMX *amx, const cell *params)
{
  (void)amx; (void)params;
  return JHANDLE_MAKE(jnode_alloc(JTYPE_NULL));
}

static cell AMX_NATIVE_CALL n_json_bool(AMX *amx, const cell *params)
{
  int id = jnode_alloc(JTYPE_BOOL);
  (void)amx;
  if (jnode_get(id) != NULL)
    jnode_get(id)->ival = (params[0] >= (cell)sizeof(cell) && params[1] != 0) ? 1 : 0;
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_json_int(AMX *amx, const cell *params)
{
  int id = jnode_alloc(JTYPE_INT);
  (void)amx;
  if (jnode_get(id) != NULL)
    jnode_get(id)->ival = (params[0] >= (cell)sizeof(cell)) ? params[1] : 0;
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_json_float(AMX *amx, const cell *params)
{
  int id = jnode_alloc(JTYPE_FLOAT);
  (void)amx;
  if (jnode_get(id) != NULL)
    jnode_get(id)->ival = (params[0] >= (cell)sizeof(cell)) ? params[1] : 0;
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_json_str(AMX *amx, const cell *params)
{
  size_t slen = 0;
  char *s = read_pawn_dynstr(amx, (params[0] >= (cell)sizeof(cell)) ? params[1] : 0, &slen);
  int id = jnode_make_str_c(s, slen);
  free(s);
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_json_cstr(AMX *amx, const cell *params)
{
  size_t slen = 0;
  char *s = read_pawn_cstr(amx, (params[0] >= (cell)sizeof(cell)) ? params[1] : 0, &slen);
  int id = jnode_make_str_c(s, slen);
  free(s);
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_json_arr_new(AMX *amx, const cell *params)
{
  (void)amx; (void)params;
  return JHANDLE_MAKE(jnode_alloc(JTYPE_ARRAY));
}

static cell AMX_NATIVE_CALL n_json_obj_new(AMX *amx, const cell *params)
{
  (void)amx; (void)params;
  return JHANDLE_MAKE(jnode_alloc(JTYPE_OBJECT));
}

/* __json_arr_push(val, arr) */
static cell AMX_NATIVE_CALL n_json_arr_push(AMX *amx, const cell *params)
{
  int arr_id, val_id;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  arr_id = jnode_resolve(amx, params[2]);
  val_id = jnode_resolve(amx, params[1]);
  return JHANDLE_MAKE(jnode_arr_push_id(arr_id, val_id));
}

/* __json_arr_set(val, idx, arr) */
static cell AMX_NATIVE_CALL n_json_arr_set(AMX *amx, const cell *params)
{
  JNode *n;
  int arr_id, val_id, idx;
  if (params[0] < 3 * (cell)sizeof(cell)) return 0;
  arr_id = jnode_resolve(amx, params[3]);
  val_id = jnode_resolve(amx, params[1]);
  n = jnode_get(arr_id);
  idx = (int)params[2];
  if (n != NULL && n->type == JTYPE_ARRAY && idx >= 0 && (size_t)idx < n->len) {
    int old_id = n->items[idx];
    n->items[idx] = val_id;
    cache_clear();
    if (old_id != val_id && old_id != 0)
      jnode_free_recursive(old_id);
  }
  return params[3];
}

/* __json_arr_get(idx, arr) */
static cell AMX_NATIVE_CALL n_json_arr_get(AMX *amx, const cell *params)
{
  JNode *n;
  int arr_id, idx;
  if (params[0] < 2 * (cell)sizeof(cell)) return JHANDLE_MAKE(jnode_null_const_id());
  arr_id = jnode_resolve(amx, params[2]);
  n = jnode_get(arr_id);
  idx = (int)params[1];
  if (n != NULL && n->type == JTYPE_ARRAY && idx >= 0 && (size_t)idx < n->len)
    return JHANDLE_MAKE(n->items[idx]);
  return JHANDLE_MAKE(jnode_null_const_id());
}

/* __json_obj_set(val, key_str, obj) */
static cell AMX_NATIVE_CALL n_json_obj_set(AMX *amx, const cell *params)
{
  char *key;
  int obj_id, val_id;
  if (params[0] < 3 * (cell)sizeof(cell)) return 0;
  obj_id = jnode_resolve(amx, params[3]);
  val_id = jnode_resolve(amx, params[1]);
  key = read_pawn_dynstr(amx, params[2], NULL);
  jnode_obj_set_c(obj_id, key, val_id);
  free(key);
  return params[3];
}

/* __json_obj_set_cstr(val, key_cstr, obj) */
static cell AMX_NATIVE_CALL n_json_obj_set_cstr(AMX *amx, const cell *params)
{
  char *key;
  int obj_id, val_id;
  if (params[0] < 3 * (cell)sizeof(cell)) return 0;
  obj_id = jnode_resolve(amx, params[3]);
  val_id = jnode_resolve(amx, params[1]);
  key = read_pawn_cstr(amx, params[2], NULL);
  jnode_obj_set_c(obj_id, key, val_id);
  free(key);
  return params[3];
}

/* __json_obj_get(key_str, obj) */
static cell AMX_NATIVE_CALL n_json_obj_get(AMX *amx, const cell *params)
{
  char *key;
  int obj_id, res;
  if (params[0] < 2 * (cell)sizeof(cell)) return JHANDLE_MAKE(jnode_null_const_id());
  obj_id = jnode_resolve(amx, params[2]);
  key = read_pawn_dynstr(amx, params[1], NULL);
  res = jnode_obj_get_c(obj_id, key);
  free(key);
  return JHANDLE_MAKE(res);
}

/* __json_obj_get_cstr(key_cstr, obj) */
static cell AMX_NATIVE_CALL n_json_obj_get_cstr(AMX *amx, const cell *params)
{
  char *key;
  int obj_id, res;
  if (params[0] < 2 * (cell)sizeof(cell)) return JHANDLE_MAKE(jnode_null_const_id());
  obj_id = jnode_resolve(amx, params[2]);
  key = read_pawn_cstr(amx, params[1], NULL);
  res = jnode_obj_get_c(obj_id, key);
  free(key);
  return JHANDLE_MAKE(res);
}

static cell AMX_NATIVE_CALL n_json_len(AMX *amx, const cell *params)
{
  JNode *n;
  if (params[0] < (cell)sizeof(cell)) return 0;
  n = jnode_get(jnode_resolve(amx, params[1]));
  if (n == NULL) return 0;
  if (n->type == JTYPE_ARRAY || n->type == JTYPE_OBJECT) return (cell)n->len;
  if (n->type == JTYPE_STRING) return (cell)n->slen;
  return 0;
}

static cell AMX_NATIVE_CALL n_json_type(AMX *amx, const cell *params)
{
  JNode *n;
  if (params[0] < (cell)sizeof(cell)) return 0;
  n = jnode_get(jnode_resolve(amx, params[1]));
  return (n != NULL) ? (cell)n->type : 0;
}

static cell AMX_NATIVE_CALL n_json_to_int(AMX *amx, const cell *params)
{
  JNode *n;
  if (params[0] < (cell)sizeof(cell)) return 0;
  n = jnode_get(jnode_resolve(amx, params[1]));
  if (n != NULL && (n->type == JTYPE_INT || n->type == JTYPE_BOOL))
    return n->ival;
  return 0;
}

static cell AMX_NATIVE_CALL n_json_to_float(AMX *amx, const cell *params)
{
  JNode *n;
  if (params[0] < (cell)sizeof(cell)) return 0;
  n = jnode_get(jnode_resolve(amx, params[1]));
  if (n != NULL && n->type == JTYPE_FLOAT)
    return n->ival;
  return 0;
}

static cell AMX_NATIVE_CALL n_json_to_bool(AMX *amx, const cell *params)
{
  JNode *n;
  if (params[0] < (cell)sizeof(cell)) return 0;
  n = jnode_get(jnode_resolve(amx, params[1]));
  if (n == NULL || n->type == JTYPE_NULL) return 0;
  if (n->type == JTYPE_BOOL || n->type == JTYPE_INT) return (n->ival != 0) ? 1 : 0;
  return 1;
}

static cell AMX_NATIVE_CALL n_vm_json_to_str_len(AMX *amx, const cell *params)
{
  int id = (params[0] >= (cell)sizeof(cell)) ? jnode_resolve(amx, params[1]) : 0;
  prepare_str_cache(id, 0);
  return (cell)g_str_cache_len;
}

static cell AMX_NATIVE_CALL n_vm_json_to_str_copy(AMX *amx, const cell *params)
{
  cell *dst = NULL;
  int id;
  size_t i;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  id = jnode_resolve(amx, params[2]);
  if (g_str_cache_node != id || g_str_cache_mode != 0)
    prepare_str_cache(id, 0);
  if (amx_GetAddr(amx, params[1], &dst) != AMX_ERR_NONE || dst == NULL)
    return 0;
  for (i = 0; i < g_str_cache_len; i++)
    dst[i] = (unsigned char)g_str_cache[i];
  dst[g_str_cache_len] = 0;
  return (cell)g_str_cache_len;
}

static cell AMX_NATIVE_CALL n_vm_json_stringify_len(AMX *amx, const cell *params)
{
  int id = (params[0] >= (cell)sizeof(cell)) ? jnode_resolve(amx, params[1]) : 0;
  prepare_str_cache(id, 1);
  return (cell)g_str_cache_len;
}

static cell AMX_NATIVE_CALL n_vm_json_stringify_copy(AMX *amx, const cell *params)
{
  cell *dst = NULL;
  int id;
  size_t i;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  id = jnode_resolve(amx, params[2]);
  if (g_str_cache_node != id || g_str_cache_mode != 1)
    prepare_str_cache(id, 1);
  if (amx_GetAddr(amx, params[1], &dst) != AMX_ERR_NONE || dst == NULL)
    return 0;
  for (i = 0; i < g_str_cache_len; i++)
    dst[i] = (unsigned char)g_str_cache[i];
  dst[g_str_cache_len] = 0;
  return (cell)g_str_cache_len;
}

static cell AMX_NATIVE_CALL n_json_parse_cstr(AMX *amx, const cell *params)
{
  size_t len = 0;
  char *s = read_pawn_cstr(amx, (params[0] >= (cell)sizeof(cell)) ? params[1] : 0, &len);
  int id = parse_json_str(s, len);
  free(s);
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_json_parse(AMX *amx, const cell *params)
{
  size_t len = 0;
  char *s = read_pawn_dynstr(amx, (params[0] >= (cell)sizeof(cell)) ? params[1] : 0, &len);
  int id = parse_json_str(s, len);
  free(s);
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_file_parse_auto(AMX *amx, const cell *params)
{
  size_t len = 0, i = 0;
  char *s = read_pawn_dynstr(amx, (params[0] >= (cell)sizeof(cell)) ? params[1] : 0, &len);
  int id;
  while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
    i++;
  if (i < len && (s[i] == '{' || s[i] == '['))
    id = parse_json_str(s, len);
  else
    id = parse_env_str(s, len);
  free(s);
  return JHANDLE_MAKE(id);
}

static cell AMX_NATIVE_CALL n_json_destroy(AMX *amx, const cell *params)
{
  if (params[0] >= (cell)sizeof(cell) && (params[1] & JHANDLE_TAG) != 0)
    jnode_free_recursive(JHANDLE_ID(params[1]));
  (void)amx;
  return 0;
}

static cell AMX_NATIVE_CALL n_json_clone(AMX *amx, const cell *params)
{
  if (params[0] < (cell)sizeof(cell))
    return JHANDLE_MAKE(jnode_alloc(JTYPE_NULL));
  return JHANDLE_MAKE(jnode_clone_recursive(jnode_resolve(amx, params[1])));
}

static const AMX_NATIVE_INFO json_natives[] = {
  { "__json_null",              n_json_null              },
  { "__json_bool",              n_json_bool              },
  { "__json_int",               n_json_int               },
  { "__json_float",             n_json_float             },
  { "__json_str",               n_json_str               },
  { "__json_cstr",              n_json_cstr              },
  { "__json_arr_new",           n_json_arr_new           },
  { "__json_obj_new",           n_json_obj_new           },
  { "__json_arr_push",          n_json_arr_push          },
  { "__json_arr_set",           n_json_arr_set           },
  { "__json_arr_get",           n_json_arr_get           },
  { "__json_obj_set",           n_json_obj_set           },
  { "__json_obj_set_cstr",      n_json_obj_set_cstr      },
  { "__json_obj_get",           n_json_obj_get           },
  { "__json_obj_get_cstr",      n_json_obj_get_cstr      },
  { "__json_len",               n_json_len               },
  { "__json_type",              n_json_type              },
  { "__json_to_int",            n_json_to_int            },
  { "__json_to_float",          n_json_to_float          },
  { "__json_to_bool",           n_json_to_bool           },
  { "__vm_json_to_str_len",     n_vm_json_to_str_len     },
  { "__vm_json_to_str_copy",    n_vm_json_to_str_copy    },
  { "__vm_json_stringify_len",  n_vm_json_stringify_len  },
  { "__vm_json_stringify_copy", n_vm_json_stringify_copy },
  { "__json_parse_cstr",        n_json_parse_cstr        },
  { "__json_parse",             n_json_parse             },
  { "__file_parse_auto",        n_file_parse_auto        },
  { "__json_destroy",           n_json_destroy           },
  { "__json_clone",             n_json_clone             },
  { NULL, NULL }
};

int AMXEXPORT amx_JsonInit(AMX *amx)
{
  amx_JsonCleanup(amx);
  return amx_Register(amx, json_natives, -1);
}

int AMXEXPORT amx_JsonCleanup(AMX *amx)
{
  size_t i;
  (void)amx;
  cache_clear();
  if (g_nodes != NULL) {
    for (i = 1; i <= g_node_count; i++) {
      if (g_nodes[i].used) {
        if (g_nodes[i].type == JTYPE_STRING) {
          free(g_nodes[i].sval);
        } else if (g_nodes[i].type == JTYPE_ARRAY) {
          free(g_nodes[i].items);
        } else if (g_nodes[i].type == JTYPE_OBJECT) {
          size_t k;
          for (k = 0; k < g_nodes[i].len; k++)
            free(g_nodes[i].keys[k]);
          free(g_nodes[i].keys);
          free(g_nodes[i].vals);
        }
      }
    }
    free(g_nodes);
    g_nodes = NULL;
  }
  g_node_cap = 0;
  g_node_count = 0;
  g_free_node_head = 0;
  g_null_sentinel_id = 0;
  free(g_static_map);
  g_static_map = NULL;
  g_static_count = 0;
  g_static_cap = 0;
  return AMX_ERR_NONE;
}
