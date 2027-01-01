/*  Pawn compiler - Compiler Cache Subsystem (Tier 1 Stream + Tier 2 .pcache)
 *
 *  Implements:
 *   - Tier 1: Pass-1 -> Pass-2 In-Memory Preprocessed Stream Cache
 *   - Tier 2: Deterministic .pcache Disk Cache with XXHash64 checksums,
 *             mtime+size fast-path + content-hash fallback, and atomic writes.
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
#  define cache_mkdir(d) _mkdir(d)
#  define cache_getpid() _getpid()
#else
#  if defined(HAVE_UNISTD_H)
#    include <unistd.h>
#  endif
#  include <errno.h>
#  define cache_mkdir(d) mkdir(d, 0755)
#  define cache_getpid() ((int)getpid())
#endif

#include "sc_cache.h"

/* -------------------------------------------------------------------------
 * Compact XXHash64 Implementation
 * ------------------------------------------------------------------------- */

#define XXH_PRIME64_1 0x9E3779B185EBCA87ULL
#define XXH_PRIME64_2 0xC2B2AE3D27D4EB4FULL
#define XXH_PRIME64_3 0x165667B19E3779F9ULL
#define XXH_PRIME64_4 0x85EBCA77C2B2AE63ULL
#define XXH_PRIME64_5 0x27D4EB2F165667C5ULL

static uint64_t xxh_rotl64(uint64_t x, int r)
{
    return (x << r) | (x >> (64 - r));
}

static uint64_t xxh_read64(const uint8_t *p)
{
    uint64_t v = 0;
    memcpy(&v, p, 8);
    return v;
}

static uint32_t xxh_read32(const uint8_t *p)
{
    uint32_t v = 0;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t xxh_round(uint64_t acc, uint64_t input)
{
    acc += input * XXH_PRIME64_2;
    acc = xxh_rotl64(acc, 31);
    acc *= XXH_PRIME64_1;
    return acc;
}

static uint64_t xxh_merge_round(uint64_t acc, uint64_t val)
{
    val = xxh_round(0, val);
    acc ^= val;
    acc = acc * XXH_PRIME64_1 + XXH_PRIME64_4;
    return acc;
}

uint64_t cache_hash_bytes(const void *data, size_t len, uint64_t seed)
{
    const uint8_t *p = (const uint8_t *)data;
    const uint8_t *end = p + len;
    uint64_t h64;

    if (len >= 32) {
        const uint8_t *limit = end - 32;
        uint64_t v1 = seed + XXH_PRIME64_1 + XXH_PRIME64_2;
        uint64_t v2 = seed + XXH_PRIME64_2;
        uint64_t v3 = seed + 0;
        uint64_t v4 = seed - XXH_PRIME64_1;
        do {
            v1 = xxh_round(v1, xxh_read64(p)); p += 8;
            v2 = xxh_round(v2, xxh_read64(p)); p += 8;
            v3 = xxh_round(v3, xxh_read64(p)); p += 8;
            v4 = xxh_round(v4, xxh_read64(p)); p += 8;
        } while (p <= limit);

        h64 = xxh_rotl64(v1, 1) + xxh_rotl64(v2, 7) + xxh_rotl64(v3, 12) + xxh_rotl64(v4, 18);
        h64 = xxh_merge_round(h64, v1);
        h64 = xxh_merge_round(h64, v2);
        h64 = xxh_merge_round(h64, v3);
        h64 = xxh_merge_round(h64, v4);
    } else {
        h64 = seed + XXH_PRIME64_5;
    }

    h64 += (uint64_t)len;

    while (p + 8 <= end) {
        uint64_t k1 = xxh_round(0, xxh_read64(p));
        h64 ^= k1;
        h64 = xxh_rotl64(h64, 27) * XXH_PRIME64_1 + XXH_PRIME64_4;
        p += 8;
    }

    if (p + 4 <= end) {
        h64 ^= (uint64_t)xxh_read32(p) * XXH_PRIME64_1;
        h64 = xxh_rotl64(h64, 23) * XXH_PRIME64_2 + XXH_PRIME64_3;
        p += 4;
    }

    while (p < end) {
        h64 ^= (*p) * XXH_PRIME64_5;
        h64 = xxh_rotl64(h64, 11) * XXH_PRIME64_1;
        p++;
    }

    h64 ^= h64 >> 33;
    h64 *= XXH_PRIME64_2;
    h64 ^= h64 >> 29;
    h64 *= XXH_PRIME64_3;
    h64 ^= h64 >> 32;
    return h64;
}

/* -------------------------------------------------------------------------
 * Global Cache Configuration & State
 * ------------------------------------------------------------------------- */

static cache_mode_t g_cache_mode  = CACHE_AUTO;
static char         g_cache_dir[512] = ".pawn-cache";
static int          g_cache_stats = 0;
static char         g_cache_status[32] = "MISS";

typedef struct s_cache_dep {
    char     *path;
    uint64_t  file_size;
    int64_t   mtime_sec;
    uint64_t  content_hash;
} cache_dep_t;

static cache_dep_t *g_deps = NULL;
static int          g_dep_count = 0;
static int          g_dep_cap = 0;

void cache_init(void)
{
    cache_reset_deps();
    if (g_cache_mode == CACHE_OFF)
        strcpy(g_cache_status, "OFF");
    else if (g_cache_mode == CACHE_MEM)
        strcpy(g_cache_status, "MEM");
    else
        strcpy(g_cache_status, "MISS");
}

void cache_shutdown(void)
{
    cache_reset_deps();
}

void cache_configure(cache_mode_t mode, const char *dir, int show_stats)
{
    g_cache_mode = mode;
    if (dir != NULL && dir[0] != '\0') {
        strncpy(g_cache_dir, dir, sizeof(g_cache_dir) - 1);
        g_cache_dir[sizeof(g_cache_dir) - 1] = '\0';
    }
    g_cache_stats = show_stats;
    if (g_cache_mode == CACHE_OFF)
        strcpy(g_cache_status, "OFF");
    else if (g_cache_mode == CACHE_MEM)
        strcpy(g_cache_status, "MEM");
    else
        strcpy(g_cache_status, "MISS");
}

cache_mode_t cache_get_mode(void)
{
    return g_cache_mode;
}

const char *cache_get_status_str(void)
{
    return g_cache_status;
}

const char *cache_get_dir(void)
{
    return g_cache_dir;
}

int cache_get_stats_enabled(void)
{
    return g_cache_stats;
}

int cache_get_dep_count(void)
{
    return g_dep_count;
}

int cache_get_dep_info(int idx, const char **path, uint64_t *sz, int64_t *mt, uint64_t *hash)
{
    if (idx < 0 || idx >= g_dep_count)
        return 0;
    if (path) *path = g_deps[idx].path;
    if (sz)   *sz   = g_deps[idx].file_size;
    if (mt)   *mt   = g_deps[idx].mtime_sec;
    if (hash) *hash = g_deps[idx].content_hash;
    return 1;
}

void cache_set_status_str(const char *s)
{
    if (s != NULL) {
        strncpy(g_cache_status, s, sizeof(g_cache_status) - 1);
        g_cache_status[sizeof(g_cache_status) - 1] = '\0';
    }
}

/* -------------------------------------------------------------------------
 * Tier 1: Pass-1 -> Pass-2 In-Memory Stream Cache
 * ------------------------------------------------------------------------- */

void cache_stream_init(pass_stream_t *ps)
{
    if (ps == NULL)
        return;
    memset(ps, 0, sizeof(*ps));
}

void cache_stream_reset_for_record(pass_stream_t *ps)
{
    if (ps == NULL)
        return;
    if (ps->text_buf != NULL) {
        memfile_destroy(ps->text_buf);
        ps->text_buf = NULL;
    }
    ps->text_buf = memfile_creat("pass_stream", 65536);
    ps->line_count = 0;
    ps->read_cursor = 0;
    ps->recording = (ps->text_buf != NULL) ? 1 : 0;
    ps->replaying = 0;
}

void cache_stream_append(pass_stream_t *ps, const unsigned char *line,
                         int16_t file_id, int16_t fcurrent,
                         int32_t orig_line, uint8_t flags, uint8_t iflevel)
{
    size_t len = 0;
    long cur_off;
    stream_line_meta_t *meta;

    if (ps == NULL || !ps->recording || ps->text_buf == NULL)
        return;

    if (ps->line_count >= ps->line_cap) {
        size_t new_cap = (ps->line_cap == 0) ? 1024 : ps->line_cap * 2;
        stream_line_meta_t *new_arr = (stream_line_meta_t *)realloc(
            ps->lines, new_cap * sizeof(stream_line_meta_t));
        if (new_arr == NULL) {
            ps->recording = 0;
            return;
        }
        ps->lines = new_arr;
        ps->line_cap = new_cap;
    }

    cur_off = memfile_tell(ps->text_buf);
    if (line != NULL && !(flags & (SLF_EMPTY | SLF_TERM))) {
        len = strlen((const char *)line);
        if (len > 65534)
            len = 65534;
        if (len > 0)
            memfile_write(ps->text_buf, (void *)line, len);
    }

    meta = &ps->lines[ps->line_count++];
    meta->offset    = (uint32_t)cur_off;
    meta->length    = (uint16_t)len;
    meta->file_id   = file_id;
    meta->fcurrent  = fcurrent;
    meta->orig_line = orig_line;
    meta->flags     = flags;
    meta->iflevel   = iflevel;
}

void cache_stream_begin_replay(pass_stream_t *ps)
{
    if (ps == NULL || ps->text_buf == NULL || ps->line_count == 0)
        return;
    ps->recording = 0;
    ps->replaying = 1;
    ps->read_cursor = 0;
    memfile_seek(ps->text_buf, 0);
}

int cache_stream_next(pass_stream_t *ps, unsigned char *out_pline,
                      size_t max_len, int16_t *out_file_id,
                      int16_t *out_fcurrent, int32_t *out_line,
                      uint8_t *out_flags, uint8_t *out_iflevel)
{
    const stream_line_meta_t *meta;
    size_t to_read;

    if (ps == NULL || !ps->replaying || ps->read_cursor >= ps->line_count)
        return 0;

    meta = &ps->lines[ps->read_cursor++];
    if (out_file_id)  *out_file_id  = meta->file_id;
    if (out_fcurrent) *out_fcurrent = meta->fcurrent;
    if (out_line)     *out_line     = meta->orig_line;
    if (out_flags)    *out_flags    = meta->flags;
    if (out_iflevel)  *out_iflevel  = meta->iflevel;

    if (out_pline != NULL && max_len > 0) {
        if (meta->length > 0 && !(meta->flags & (SLF_EMPTY | SLF_TERM))) {
            to_read = (meta->length < max_len - 1) ? meta->length : (max_len - 1);
            memfile_seek(ps->text_buf, (long)meta->offset);
            memfile_read(ps->text_buf, out_pline, to_read);
            out_pline[to_read] = '\0';
        } else {
            out_pline[0] = '\0';
        }
    }
    return 1;
}

void cache_stream_free(pass_stream_t *ps)
{
    if (ps == NULL)
        return;
    if (ps->text_buf != NULL) {
        memfile_destroy(ps->text_buf);
        ps->text_buf = NULL;
    }
    free(ps->lines);
    ps->lines = NULL;
    ps->line_count = 0;
    ps->line_cap = 0;
    ps->read_cursor = 0;
    ps->recording = 0;
    ps->replaying = 0;
}

/* -------------------------------------------------------------------------
 * Tier 2: Dependency Tracking & .pcache Disk Cache
 * ------------------------------------------------------------------------- */

void cache_reset_deps(void)
{
    int i;
    for (i = 0; i < g_dep_count; i++)
        free(g_deps[i].path);
    free(g_deps);
    g_deps = NULL;
    g_dep_count = 0;
    g_dep_cap = 0;
}

static int hash_file_contents(const char *path, uint64_t *out_size,
                              int64_t *out_mtime, uint64_t *out_hash)
{
    struct stat st;
    FILE *fp;
    uint8_t *buf;
    size_t nread;

    if (stat(path, &st) != 0)
        return 0;
    if (out_size)  *out_size  = (uint64_t)st.st_size;
    if (out_mtime) *out_mtime = (int64_t)st.st_mtime;

    if (out_hash != NULL) {
        fp = fopen(path, "rb");
        if (fp == NULL)
            return 0;
        if (st.st_size > 0 && st.st_size < 128 * 1024 * 1024) {
            buf = (uint8_t *)malloc((size_t)st.st_size);
            if (buf == NULL) {
                fclose(fp);
                return 0;
            }
            nread = fread(buf, 1, (size_t)st.st_size, fp);
            *out_hash = cache_hash_bytes(buf, nread, 0x5041574EULL);
            free(buf);
        } else {
            *out_hash = cache_hash_bytes("", 0, 0x5041574EULL);
        }
        fclose(fp);
    }
    return 1;
}

void cache_record_dep(const char *path)
{
    int i;
    uint64_t sz = 0, ch = 0;
    int64_t mt = 0;
    size_t plen;

    if (path == NULL || path[0] == '\0')
        return;
    if (g_cache_mode < CACHE_AUTO)
        return;

    for (i = 0; i < g_dep_count; i++) {
        if (strcmp(g_deps[i].path, path) == 0)
            return;
    }

    if (!hash_file_contents(path, &sz, &mt, &ch))
        return;

    if (g_dep_count >= g_dep_cap) {
        int new_cap = (g_dep_cap == 0) ? 16 : g_dep_cap * 2;
        cache_dep_t *new_arr = (cache_dep_t *)realloc(g_deps, (size_t)new_cap * sizeof(cache_dep_t));
        if (new_arr == NULL)
            return;
        g_deps = new_arr;
        g_dep_cap = new_cap;
    }

    plen = strlen(path);
    g_deps[g_dep_count].path = (char *)malloc(plen + 1);
    if (g_deps[g_dep_count].path == NULL)
        return;
    memcpy(g_deps[g_dep_count].path, path, plen + 1);
    g_deps[g_dep_count].file_size    = sz;
    g_deps[g_dep_count].mtime_sec    = mt;
    g_deps[g_dep_count].content_hash = ch;
    g_dep_count++;
}

uint64_t cache_compute_flags_hash(int ver_int, int cell_size, int sc_debug,
                                  int pc_optimize, int sc_packstr,
                                  int sc_needsemicolon, int sc_dataalign,
                                  int pc_compat, int sc_ctrlchar,
                                  const char *extra_flags)
{
    uint32_t vals[9];
    uint64_t h;
    vals[0] = (uint32_t)ver_int;
    vals[1] = (uint32_t)cell_size;
    vals[2] = (uint32_t)sc_debug;
    vals[3] = (uint32_t)pc_optimize;
    vals[4] = (uint32_t)sc_packstr;
    vals[5] = (uint32_t)sc_needsemicolon;
    vals[6] = (uint32_t)sc_dataalign;
    vals[7] = (uint32_t)pc_compat;
    vals[8] = (uint32_t)sc_ctrlchar;
    h = cache_hash_bytes(vals, sizeof(vals), 0x31484350ULL);
    /* Ownership/destruction semantics change generated code even with identical
     * CLI flags; bump the cache domain so pre-ownership AMX is never restored. */
    h = cache_hash_bytes("PAWNO_OWNERSHIP_V2", sizeof("PAWNO_OWNERSHIP_V2") - 1, h);
    if (extra_flags != NULL && extra_flags[0] != '\0')
        h = cache_hash_bytes(extra_flags, strlen(extra_flags), h);
    return h;
}

#define PCACHE_MAGIC   0x31484350U /* 'P','C','H','1' */
#define PCACHE_FMT_VER 2U

typedef struct s_pcache_header {
    uint32_t magic;
    uint16_t format_version;
    uint16_t cell_size;
    uint64_t flags_hash;
    uint32_t dep_count;
    uint64_t amx_size;
    uint64_t payload_checksum;
} pcache_header_t;

static void build_cache_path(const char *src_path, uint64_t flags_hash,
                             char *out_path, size_t out_cap)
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

    snprintf(out_path, out_cap, "%s/%s_%016llx.pcache",
             g_cache_dir, clean_base, (unsigned long long)path_hash);
}

int cache_try_restore(const char *src_path, const char *amx_path, uint64_t flags_hash)
{
    char cache_path[640];
    FILE *fp = NULL;
    FILE *out = NULL;
    pcache_header_t hdr;
    struct stat st;
    uint8_t *payload = NULL;
    size_t payload_size;
    size_t pos = 0;
    uint32_t i;

    if (g_cache_mode < CACHE_AUTO || src_path == NULL || amx_path == NULL)
        return 0;

    build_cache_path(src_path, flags_hash, cache_path, sizeof(cache_path));
    if (stat(cache_path, &st) != 0 || (size_t)st.st_size < sizeof(pcache_header_t))
        return 0;

    fp = fopen(cache_path, "rb");
    if (fp == NULL)
        return 0;

    if (fread(&hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) {
        fclose(fp);
        return 0;
    }

    if (hdr.magic != PCACHE_MAGIC ||
        hdr.format_version != PCACHE_FMT_VER ||
        hdr.cell_size != 4 /* validated against flags_hash too */ ||
        hdr.flags_hash != flags_hash ||
        hdr.dep_count == 0 || hdr.dep_count > 4096 ||
        hdr.amx_size == 0 || hdr.amx_size > 64 * 1024 * 1024) {
        fclose(fp);
        return 0;
    }

    payload_size = (size_t)st.st_size - sizeof(pcache_header_t);
    if (payload_size < (size_t)hdr.amx_size) {
        fclose(fp);
        return 0;
    }

    payload = (uint8_t *)malloc(payload_size);
    if (payload == NULL) {
        fclose(fp);
        return 0;
    }
    if (fread(payload, 1, payload_size, fp) != payload_size) {
        free(payload);
        fclose(fp);
        return 0;
    }
    fclose(fp);

    if (cache_hash_bytes(payload, payload_size, 0xCAFEBABEULL) != hdr.payload_checksum) {
        free(payload);
        return 0;
    }

    /* Validate all dependencies */
    for (i = 0; i < hdr.dep_count; i++) {
        uint16_t plen;
        uint64_t fsz, fhash;
        int64_t fmt;
        char dep_path[512];
        uint64_t cur_sz = 0, cur_hash = 0;
        int64_t cur_mt = 0;

        if (pos + 2 + 8 + 8 + 8 > payload_size) {
            free(payload);
            return 0;
        }
        memcpy(&plen, payload + pos, 2); pos += 2;
        if (plen == 0 || plen >= sizeof(dep_path) || pos + plen + 24 > payload_size) {
            free(payload);
            return 0;
        }
        memcpy(dep_path, payload + pos, plen);
        dep_path[plen] = '\0';
        pos += plen;

        memcpy(&fsz,   payload + pos, 8); pos += 8;
        memcpy(&fmt,   payload + pos, 8); pos += 8;
        memcpy(&fhash, payload + pos, 8); pos += 8;

        /* Fast-path stat check: size + mtime */
        if (!hash_file_contents(dep_path, &cur_sz, &cur_mt, NULL)) {
            free(payload);
            return 0;
        }
        if (cur_sz != fsz) {
            free(payload);
            return 0;
        }
        if (cur_mt != fmt) {
            /* mtime changed (e.g. git checkout): check content hash */
            if (!hash_file_contents(dep_path, &cur_sz, &cur_mt, &cur_hash) || cur_hash != fhash) {
                free(payload);
                return 0;
            }
        }
    }

    if (pos + (size_t)hdr.amx_size != payload_size) {
        free(payload);
        return 0;
    }

    /* Cache HIT: write cached AMX binary atomically to amx_path */
    out = fopen(amx_path, "wb");
    if (out == NULL) {
        free(payload);
        return 0;
    }
    if (fwrite(payload + pos, 1, (size_t)hdr.amx_size, out) != (size_t)hdr.amx_size) {
        fclose(out);
        free(payload);
        return 0;
    }
    fclose(out);
    free(payload);

    strcpy(g_cache_status, "HIT");
    if (g_cache_stats)
        fprintf(stderr, "[cache] HIT: restored %s (%llu bytes, %u deps)\n",
                amx_path, (unsigned long long)hdr.amx_size, hdr.dep_count);
    return 1;
}

int cache_save(const char *src_path, const char *amx_path, uint64_t flags_hash)
{
    char cache_path[640];
    char tmp_path[680];
    FILE *amx_fp = NULL;
    FILE *out_fp = NULL;
    struct stat amx_st;
    uint8_t *amx_buf = NULL;
    uint8_t *payload = NULL;
    size_t deps_bytes = 0;
    size_t payload_size;
    size_t pos = 0;
    int i;
    pcache_header_t hdr;

    if (g_cache_mode < CACHE_AUTO || src_path == NULL || amx_path == NULL || g_dep_count == 0)
        return 0;

    if (stat(amx_path, &amx_st) != 0 || amx_st.st_size <= 0 || amx_st.st_size > 64 * 1024 * 1024)
        return 0;

    amx_fp = fopen(amx_path, "rb");
    if (amx_fp == NULL)
        return 0;
    amx_buf = (uint8_t *)malloc((size_t)amx_st.st_size);
    if (amx_buf == NULL) {
        fclose(amx_fp);
        return 0;
    }
    if (fread(amx_buf, 1, (size_t)amx_st.st_size, amx_fp) != (size_t)amx_st.st_size) {
        free(amx_buf);
        fclose(amx_fp);
        return 0;
    }
    fclose(amx_fp);

    for (i = 0; i < g_dep_count; i++) {
        size_t plen = strlen(g_deps[i].path);
        deps_bytes += 2 + plen + 8 + 8 + 8;
    }

    payload_size = deps_bytes + (size_t)amx_st.st_size;
    payload = (uint8_t *)malloc(payload_size);
    if (payload == NULL) {
        free(amx_buf);
        return 0;
    }

    for (i = 0; i < g_dep_count; i++) {
        uint16_t plen = (uint16_t)strlen(g_deps[i].path);
        memcpy(payload + pos, &plen, 2); pos += 2;
        memcpy(payload + pos, g_deps[i].path, plen); pos += plen;
        memcpy(payload + pos, &g_deps[i].file_size, 8); pos += 8;
        memcpy(payload + pos, &g_deps[i].mtime_sec, 8); pos += 8;
        memcpy(payload + pos, &g_deps[i].content_hash, 8); pos += 8;
    }
    memcpy(payload + pos, amx_buf, (size_t)amx_st.st_size);
    free(amx_buf);

    memset(&hdr, 0, sizeof(hdr));
    hdr.magic            = PCACHE_MAGIC;
    hdr.format_version   = PCACHE_FMT_VER;
    hdr.cell_size        = 4;
    hdr.flags_hash       = flags_hash;
    hdr.dep_count        = (uint32_t)g_dep_count;
    hdr.amx_size         = (uint64_t)amx_st.st_size;
    hdr.payload_checksum = cache_hash_bytes(payload, payload_size, 0xCAFEBABEULL);

    cache_mkdir(g_cache_dir);
    build_cache_path(src_path, flags_hash, cache_path, sizeof(cache_path));
    snprintf(tmp_path, sizeof(tmp_path), "%s.%d.tmp", cache_path, cache_getpid());

    out_fp = fopen(tmp_path, "wb");
    if (out_fp == NULL) {
        free(payload);
        return 0;
    }
    if (fwrite(&hdr, 1, sizeof(hdr), out_fp) != sizeof(hdr) ||
        fwrite(payload, 1, payload_size, out_fp) != payload_size) {
        fclose(out_fp);
        remove(tmp_path);
        free(payload);
        return 0;
    }
    fflush(out_fp);
    fclose(out_fp);
    free(payload);

#if defined(_WIN32) || defined(__WIN32__)
    if (!MoveFileExA(tmp_path, cache_path, MOVEFILE_REPLACE_EXISTING)) {
        remove(tmp_path);
        return 0;
    }
#else
    if (rename(tmp_path, cache_path) != 0) {
        remove(tmp_path);
        return 0;
    }
#endif

    strcpy(g_cache_status, "MISS (saved)");
    if (g_cache_stats)
        fprintf(stderr, "[cache] MISS: saved %s (%llu bytes, %d deps)\n",
                cache_path, (unsigned long long)amx_st.st_size, g_dep_count);
    return 1;
}
