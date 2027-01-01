#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#if defined(_WIN32) || defined(__WIN32__)
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <unistd.h>
  #include <time.h>
  #include <pthread.h>
#endif

#include "amxasync.h"
#include "amxrt.h"

#define AMX_TASK_PENDING   0
#define AMX_TASK_RESOLVED  1
#define AMX_TASK_REJECTED  2

#define AMX_MAX_TASKS      2048
#define AMX_MAX_COROS      512
#define AMX_MAX_WAITERS    64
#define AMX_MAX_SPAWN_ARGS 64
#define AMX_MAX_IO_JOBS    128

typedef struct s_async_io_job {
  int used;
  int is_write;
  int task_id;
  char *path;
  char *content;
  size_t content_len;
  char *result_buf;
  size_t result_len;
  int write_ok;
#if defined(_WIN32) || defined(__WIN32__)
  volatile LONG done;
  HANDLE thread;
#else
  int done;
  pthread_t thread;
  int has_thread;
#endif
} AsyncIOJob;

static void io_mark_done(AsyncIOJob *job)
{
#if defined(_WIN32) || defined(__WIN32__)
  InterlockedExchange(&job->done, 1);
#else
  __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
#endif
}

static int io_is_done(const AsyncIOJob *job)
{
#if defined(_WIN32) || defined(__WIN32__)
  return InterlockedCompareExchange((volatile LONG *)&job->done, 0, 0) != 0;
#else
  return __atomic_load_n(&job->done, __ATOMIC_ACQUIRE) != 0;
#endif
}

static void io_join_thread(AsyncIOJob *job)
{
#if defined(_WIN32) || defined(__WIN32__)
  if (job->thread != NULL) {
    WaitForSingleObject(job->thread, INFINITE);
    CloseHandle(job->thread);
    job->thread = NULL;
  }
#else
  if (job->has_thread) {
    pthread_join(job->thread, NULL);
    job->has_thread = 0;
  }
#endif
}

static AsyncIOJob g_io_jobs[AMX_MAX_IO_JOBS];

typedef struct s_vm_task {
  int used;
  int id;
  int state;
  cell result;
  cell err_str;
  int is_delay;
  uint64_t wake_ms;
  int waiters[AMX_MAX_WAITERS];
  int waiter_count;
  uint64_t done_seq;
} VMTask;

typedef struct s_vm_coro {
  int active;
  int task_id; /* 0 = root entry (main / public), >0 = spawned async task */
  cell cip;
  cell frm;
  cell stk;
  cell pri;
  cell alt;
  cell reset_stk;
  cell reset_hea;
  cell resume_val;
  unsigned char *saved_stack;
  size_t saved_stack_bytes;
} VMCoro;

static VMTask g_tasks[AMX_MAX_TASKS];
static int g_next_task_id = 1;
static uint64_t g_done_seq = 0;

static VMCoro g_coros[AMX_MAX_COROS];

static int g_ready_q[AMX_MAX_COROS];
static int g_ready_head = 0;
static int g_ready_tail = 0;
static int g_ready_count = 0;

static int g_waiting_task_id = 0;

static uint64_t async_now_ms(void)
{
#if defined(_WIN32) || defined(__WIN32__)
  return (uint64_t)GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
#endif
}

static void async_sleep_ms(unsigned int ms)
{
#if defined(_WIN32) || defined(__WIN32__)
  Sleep(ms);
#else
  usleep(ms * 1000U);
#endif
}

static unsigned char *amx_data_ptr(AMX *amx)
{
  AMX_HEADER *hdr = (AMX_HEADER *)amx->base;
  return (amx->data != NULL) ? amx->data : (amx->base + (int)hdr->dat);
}

static VMTask *find_task(int tid)
{
  int i;
  if (tid <= 0)
    return NULL;
  for (i = 0; i < AMX_MAX_TASKS; i++) {
    if (g_tasks[i].used && g_tasks[i].id == tid)
      return &g_tasks[i];
  }
  return NULL;
}

static VMTask *alloc_task(void)
{
  int i;
  int oldest_idx = -1;
  uint64_t oldest_seq = UINT64_MAX;
  for (i = 0; i < AMX_MAX_TASKS; i++) {
    if (!g_tasks[i].used) {
      memset(&g_tasks[i], 0, sizeof(VMTask));
      g_tasks[i].used = 1;
      g_tasks[i].id = g_next_task_id++;
      if (g_next_task_id <= 0)
        g_next_task_id = 1;
      g_tasks[i].state = AMX_TASK_PENDING;
      return &g_tasks[i];
    }
    if (g_tasks[i].state != AMX_TASK_PENDING && g_tasks[i].waiter_count == 0 &&
        g_tasks[i].done_seq < oldest_seq) {
      oldest_seq = g_tasks[i].done_seq;
      oldest_idx = i;
    }
  }
  /* Recycle the oldest completed task slot when the table is full */
  if (oldest_idx >= 0) {
    memset(&g_tasks[oldest_idx], 0, sizeof(VMTask));
    g_tasks[oldest_idx].used = 1;
    g_tasks[oldest_idx].id = g_next_task_id++;
    if (g_next_task_id <= 0)
      g_next_task_id = 1;
    g_tasks[oldest_idx].state = AMX_TASK_PENDING;
    return &g_tasks[oldest_idx];
  }
  return NULL;
}

static void ready_push(int coro_idx)
{
  if (g_ready_count >= AMX_MAX_COROS)
    return;
  g_ready_q[g_ready_tail] = coro_idx;
  g_ready_tail = (g_ready_tail + 1) % AMX_MAX_COROS;
  g_ready_count++;
}

static int ready_pop(void)
{
  int idx;
  if (g_ready_count <= 0)
    return -1;
  idx = g_ready_q[g_ready_head];
  g_ready_head = (g_ready_head + 1) % AMX_MAX_COROS;
  g_ready_count--;
  return idx;
}

static int alloc_coro(void)
{
  int i;
  for (i = 0; i < AMX_MAX_COROS; i++) {
    if (!g_coros[i].active) {
      memset(&g_coros[i], 0, sizeof(VMCoro));
      g_coros[i].active = 1;
      return i;
    }
  }
  return -1;
}

static void free_coro(int idx)
{
  if (idx < 0 || idx >= AMX_MAX_COROS)
    return;
  if (g_coros[idx].saved_stack != NULL) {
    free(g_coros[idx].saved_stack);
    g_coros[idx].saved_stack = NULL;
  }
  g_coros[idx].saved_stack_bytes = 0;
  g_coros[idx].active = 0;
}

static void snapshot_coro(AMX *amx, int coro_idx, int task_id)
{
  VMCoro *c = &g_coros[coro_idx];
  unsigned char *data = amx_data_ptr(amx);
  size_t sz = (size_t)(amx->stp - amx->stk);

  if (c->saved_stack != NULL) {
    free(c->saved_stack);
    c->saved_stack = NULL;
  }
  c->task_id = task_id;
  c->cip = amx->cip;
  c->frm = amx->frm;
  c->stk = amx->stk;
  c->pri = amx->pri;
  c->alt = amx->alt;
  c->reset_stk = amx->reset_stk;
  c->reset_hea = amx->reset_hea;
  c->saved_stack_bytes = sz;
  if (sz > 0) {
    c->saved_stack = (unsigned char *)malloc(sz);
    if (c->saved_stack != NULL)
      memcpy(c->saved_stack, data + amx->stk, sz);
  }
}

static void attach_waiter(int tid, int coro_idx)
{
  VMTask *t = find_task(tid);
  if (t == NULL) {
    g_coros[coro_idx].resume_val = 0;
    ready_push(coro_idx);
    return;
  }
  if (t->state == AMX_TASK_RESOLVED) {
    g_coros[coro_idx].resume_val = t->result;
    ready_push(coro_idx);
    return;
  }
  if (t->state == AMX_TASK_REJECTED) {
    g_coros[coro_idx].resume_val = 0;
    ready_push(coro_idx);
    return;
  }
  if (t->waiter_count < AMX_MAX_WAITERS)
    t->waiters[t->waiter_count++] = coro_idx;
}

static int resolve_task(int tid, cell val)
{
  VMTask *t = find_task(tid);
  int i;
  if (t == NULL || t->state != AMX_TASK_PENDING)
    return 0;
  t->state = AMX_TASK_RESOLVED;
  t->result = val;
  t->is_delay = 0;
  t->done_seq = ++g_done_seq;
  for (i = 0; i < t->waiter_count; i++) {
    int cidx = t->waiters[i];
    if (cidx >= 0 && cidx < AMX_MAX_COROS && g_coros[cidx].active) {
      g_coros[cidx].resume_val = val;
      ready_push(cidx);
    }
  }
  t->waiter_count = 0;
  return 1;
}

static int reject_task(int tid, cell err_str)
{
  VMTask *t = find_task(tid);
  int i;
  if (t == NULL || t->state != AMX_TASK_PENDING)
    return 0;
  t->state = AMX_TASK_REJECTED;
  t->err_str = err_str;
  t->is_delay = 0;
  t->done_seq = ++g_done_seq;
  for (i = 0; i < t->waiter_count; i++) {
    int cidx = t->waiters[i];
    if (cidx >= 0 && cidx < AMX_MAX_COROS && g_coros[cidx].active) {
      g_coros[cidx].resume_val = 0;
      ready_push(cidx);
    }
  }
  t->waiter_count = 0;
  return 1;
}

/* -------------------------------------------------------------------------
 * Native: __vm_async_spawn(func_addr, arg1, arg2, ...)
 * Spawns an async function on a fresh coroutine stack; returns Task handle.
 * ------------------------------------------------------------------------- */
static cell AMX_NATIVE_CALL n_vm_async_spawn(AMX *amx, const cell *params)
{
  int total_args = (int)(params[0] / sizeof(cell));
  int nargs, k, err;
  cell func_addr;
  cell args[AMX_MAX_SPAWN_ARGS];
  VMTask *task;
  unsigned char *data;

  /* Saved caller state */
  cell saved_cip, saved_frm, saved_stk, saved_alt, saved_hea;
  cell saved_reset_stk, saved_reset_hea;
  int saved_paramcount;
  unsigned char *caller_stack = NULL;
  size_t caller_stack_bytes = 0;
  cell ret = 0;

  if (total_args < 1)
    return 0;

  func_addr = params[1];
  nargs = total_args - 1;
  if (nargs > AMX_MAX_SPAWN_ARGS)
    nargs = AMX_MAX_SPAWN_ARGS;
  for (k = 0; k < nargs; k++)
    args[k] = params[2 + k];

  task = alloc_task();
  if (task == NULL)
    return 0;

  data = amx_data_ptr(amx);

  /* Save caller AMX state & stack */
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
    if (caller_stack == NULL) {
      task->used = 0;
      return 0;
    }
    memcpy(caller_stack, data + saved_stk, caller_stack_bytes);
  }

  /* Run async function on fresh coroutine stack */
  amx->stk = amx->stp;
  amx->reset_stk = amx->stp;
  amx->reset_hea = amx->hea;
  amx->paramcount = 0;
  amx->error = AMX_ERR_NONE;

  for (k = nargs - 1; k >= 0; k--)
    amx_Push(amx, args[k]);

  amx->cip = func_addr;
  g_waiting_task_id = 0;

  err = amx_Exec(amx, &ret, AMX_EXEC_ADDR);

  if (err == AMX_ERR_SLEEP) {
    int cidx = alloc_coro();
    if (cidx >= 0) {
      snapshot_coro(amx, cidx, task->id);
      attach_waiter(g_waiting_task_id, cidx);
    }
  } else if (err == AMX_ERR_NONE) {
    resolve_task(task->id, ret);
  } else {
    reject_task(task->id, 0);
  }

  /* Restore caller stack & registers (preserve high-water heap) */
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
  amx->error = (err != AMX_ERR_NONE && err != AMX_ERR_SLEEP) ? err : AMX_ERR_NONE;

  return (cell)task->id;
}

static cell AMX_NATIVE_CALL n_vm_task_new(AMX *amx, const cell *params)
{
  VMTask *t = alloc_task();
  (void)amx;
  (void)params;
  return (t != NULL) ? (cell)t->id : 0;
}

static cell AMX_NATIVE_CALL n_vm_task_resolved(AMX *amx, const cell *params)
{
  VMTask *t = alloc_task();
  (void)amx;
  if (t == NULL)
    return 0;
  t->state = AMX_TASK_RESOLVED;
  t->result = (params[0] >= (cell)sizeof(cell)) ? params[1] : 0;
  t->done_seq = ++g_done_seq;
  return (cell)t->id;
}

static cell AMX_NATIVE_CALL n_vm_task_resolve(AMX *amx, const cell *params)
{
  (void)amx;
  if (params[0] < 2 * (cell)sizeof(cell))
    return 0;
  return (cell)resolve_task((int)params[1], params[2]);
}

static cell AMX_NATIVE_CALL n_vm_task_reject(AMX *amx, const cell *params)
{
  (void)amx;
  if (params[0] < 2 * (cell)sizeof(cell))
    return 0;
  return (cell)reject_task((int)params[1], params[2]);
}

static cell AMX_NATIVE_CALL n_vm_task_await(AMX *amx, const cell *params)
{
  VMTask *t;
  if (params[0] < (cell)sizeof(cell))
    return 0;
  t = find_task((int)params[1]);
  if (t == NULL)
    return 0;
  if (t->state == AMX_TASK_RESOLVED)
    return t->result;
  if (t->state == AMX_TASK_REJECTED)
    return 0;
  /* Pending: suspend current coroutine and yield to VM scheduler */
  g_waiting_task_id = t->id;
  amx_RaiseError(amx, AMX_ERR_SLEEP);
  return 0;
}

static cell AMX_NATIVE_CALL n_vm_task_delay(AMX *amx, const cell *params)
{
  VMTask *t = alloc_task();
  int ms = (params[0] >= (cell)sizeof(cell)) ? (int)params[1] : 0;
  (void)amx;
  if (t == NULL)
    return 0;
  if (ms < 0)
    ms = 0;
  t->is_delay = 1;
  t->wake_ms = async_now_ms() + (uint64_t)ms;
  return (cell)t->id;
}

static cell AMX_NATIVE_CALL n_vm_task_is_done(AMX *amx, const cell *params)
{
  VMTask *t;
  (void)amx;
  if (params[0] < (cell)sizeof(cell))
    return 0;
  t = find_task((int)params[1]);
  return (t != NULL && t->state != AMX_TASK_PENDING) ? 1 : 0;
}

static cell AMX_NATIVE_CALL n_vm_task_is_ok(AMX *amx, const cell *params)
{
  VMTask *t;
  (void)amx;
  if (params[0] < (cell)sizeof(cell))
    return 0;
  t = find_task((int)params[1]);
  return (t != NULL && t->state == AMX_TASK_RESOLVED) ? 1 : 0;
}

static cell AMX_NATIVE_CALL n_vm_task_error(AMX *amx, const cell *params)
{
  VMTask *t;
  (void)amx;
  if (params[0] < (cell)sizeof(cell))
    return 0;
  t = find_task((int)params[1]);
  return (t != NULL) ? t->err_str : 0;
}

/* -------------------------------------------------------------------------
 * Real Non-Blocking Background Thread File I/O (readFileAsync / writeFileAsync)
 * ------------------------------------------------------------------------- */
static char *async_read_cstr(AMX *amx, cell amx_addr, size_t *out_len)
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

static void run_io_job_body(AsyncIOJob *job)
{
  if (job->path == NULL || job->path[0] == '\0') {
    job->write_ok = 0;
    io_mark_done(job);
    return;
  }
  if (!job->is_write) {
    FILE *fp = fopen(job->path, "rb");
    if (fp != NULL) {
      size_t max_bytes = amx_RtMaxStringLen();
      size_t cap = 4096;
      size_t total = 0;
      char *buf = (char *)malloc(cap + 1);
      if (buf != NULL) {
        for (;;) {
          size_t space, nr;
          if (total >= max_bytes)
            break;
          if (total + 4096 > cap) {
            size_t ncap = cap * 2;
            if (ncap > max_bytes) ncap = max_bytes;
            if (ncap > cap) {
              char *nb = (char *)realloc(buf, ncap + 1);
              if (nb == NULL)
                break;
              buf = nb;
              cap = ncap;
            }
          }
          space = cap - total;
          if (space == 0)
            break;
          nr = fread(buf + total, 1, space, fp);
          if (nr == 0)
            break;
          total += nr;
        }
        buf[total] = '\0';
        job->result_buf = buf;
        job->result_len = total;
      }
      fclose(fp);
    }
  } else {
    FILE *fp = fopen(job->path, "wb");
    if (fp != NULL) {
      if (job->content != NULL && job->content_len > 0)
        fwrite(job->content, 1, job->content_len, fp);
      fclose(fp);
      job->write_ok = 1;
    } else {
      job->write_ok = 0;
    }
  }
  io_mark_done(job);
}

#if defined(_WIN32) || defined(__WIN32__)
static DWORD WINAPI io_worker_thread(LPVOID param)
{
  run_io_job_body((AsyncIOJob *)param);
  return 0;
}
#else
static void *io_worker_thread(void *param)
{
  run_io_job_body((AsyncIOJob *)param);
  return NULL;
}
#endif

static AsyncIOJob *alloc_io_job(void)
{
  int i;
  for (i = 0; i < AMX_MAX_IO_JOBS; i++) {
    if (!g_io_jobs[i].used) {
      memset(&g_io_jobs[i], 0, sizeof(AsyncIOJob));
      g_io_jobs[i].used = 1;
      return &g_io_jobs[i];
    }
  }
  return NULL;
}

static void start_io_thread(AsyncIOJob *job)
{
#if defined(_WIN32) || defined(__WIN32__)
  HANDLE h = CreateThread(NULL, 0, io_worker_thread, job, 0, NULL);
  if (h != NULL) job->thread = h;
  else run_io_job_body(job);
#else
  pthread_t tid;
  if (pthread_create(&tid, NULL, io_worker_thread, job) == 0) {
    job->thread = tid;
    job->has_thread = 1;
  } else {
    run_io_job_body(job);
  }
#endif
}

static cell AMX_NATIVE_CALL n_vm_file_read_async(AMX *amx, const cell *params)
{
  VMTask *t;
  AsyncIOJob *job;
  if (params[0] < (cell)sizeof(cell)) return 0;
  t = alloc_task();
  if (t == NULL) return 0;
  job = alloc_io_job();
  if (job == NULL) {
    t->used = 0;
    return 0;
  }
  job->is_write = 0;
  job->task_id = t->id;
  job->path = async_read_cstr(amx, params[1], NULL);
  start_io_thread(job);
  return (cell)t->id;
}

/* __vm_file_write_async(content_cstr, path_cstr) */
static cell AMX_NATIVE_CALL n_vm_file_write_async(AMX *amx, const cell *params)
{
  VMTask *t;
  AsyncIOJob *job;
  if (params[0] < 2 * (cell)sizeof(cell)) return 0;
  t = alloc_task();
  if (t == NULL) return 0;
  job = alloc_io_job();
  if (job == NULL) {
    t->used = 0;
    return 0;
  }
  job->is_write = 1;
  job->task_id = t->id;
  job->content = async_read_cstr(amx, params[1], &job->content_len);
  job->path = async_read_cstr(amx, params[2], NULL);
  start_io_thread(job);
  return (cell)t->id;
}

static int has_pending_io(void)
{
  int i;
  for (i = 0; i < AMX_MAX_IO_JOBS; i++) {
    if (g_io_jobs[i].used)
      return 1;
  }
  return 0;
}

static void tick_async_io(void)
{
  int i;
  for (i = 0; i < AMX_MAX_IO_JOBS; i++) {
    if (g_io_jobs[i].used && io_is_done(&g_io_jobs[i])) {
      AsyncIOJob *job = &g_io_jobs[i];
      io_join_thread(job);
      if (!job->is_write) {
        cell s = amx_RtCreateString(job->result_buf, job->result_len);
        resolve_task(job->task_id, s);
      } else {
        resolve_task(job->task_id, job->write_ok ? 1 : 0);
      }
      free(job->path);
      free(job->content);
      free(job->result_buf);
      memset(job, 0, sizeof(AsyncIOJob));
    }
  }
}

static const AMX_NATIVE_INFO async_natives[] = {
  { "__vm_async_spawn",      n_vm_async_spawn      },
  { "__vm_task_new",         n_vm_task_new         },
  { "__vm_task_resolved",    n_vm_task_resolved    },
  { "__vm_task_resolve",     n_vm_task_resolve     },
  { "__vm_task_reject",      n_vm_task_reject      },
  { "__vm_task_await",       n_vm_task_await       },
  { "__vm_task_delay",       n_vm_task_delay       },
  { "__vm_task_is_done",     n_vm_task_is_done     },
  { "__vm_task_is_ok",       n_vm_task_is_ok       },
  { "__vm_task_error",       n_vm_task_error       },
  { "__vm_file_read_async",  n_vm_file_read_async  },
  { "__vm_file_write_async", n_vm_file_write_async },
  { NULL, NULL }
};

int AMXEXPORT amx_AsyncInit(AMX *amx)
{
  amx_AsyncCleanup(amx);
  g_next_task_id = 1;
  g_done_seq = 0;
  return amx_Register(amx, async_natives, -1);
}

int AMXEXPORT amx_AsyncCleanup(AMX *amx)
{
  int i;
  (void)amx;
  for (i = 0; i < AMX_MAX_IO_JOBS; i++) {
    if (g_io_jobs[i].used) {
      io_join_thread(&g_io_jobs[i]);
      free(g_io_jobs[i].path);
      free(g_io_jobs[i].content);
      free(g_io_jobs[i].result_buf);
      memset(&g_io_jobs[i], 0, sizeof(AsyncIOJob));
    }
  }
  for (i = 0; i < AMX_MAX_COROS; i++)
    free_coro(i);
  memset(g_tasks, 0, sizeof(g_tasks));
  g_ready_head = 0;
  g_ready_tail = 0;
  g_ready_count = 0;
  g_waiting_task_id = 0;
  return AMX_ERR_NONE;
}

static int has_pending_delays(void)
{
  int i;
  for (i = 0; i < AMX_MAX_TASKS; i++) {
    if (g_tasks[i].used && g_tasks[i].state == AMX_TASK_PENDING && g_tasks[i].is_delay)
      return 1;
  }
  return 0;
}

int amx_AsyncHasPending(void)
{
  return (g_ready_count > 0 || has_pending_delays() || has_pending_io());
}

static void tick_delays(void)
{
  uint64_t now = async_now_ms();
  int i;
  for (i = 0; i < AMX_MAX_TASKS; i++) {
    if (g_tasks[i].used && g_tasks[i].state == AMX_TASK_PENDING && g_tasks[i].is_delay) {
      if (now >= g_tasks[i].wake_ms)
        resolve_task(g_tasks[i].id, 0);
    }
  }
}

int amx_AsyncRun(AMX *amx, cell *root_ret, int initial_err, volatile int *stop_flag, void (*tick_cb)(AMX *), int (*has_ext_pending)(void))
{
  unsigned char *data = amx_data_ptr(amx);

  if (initial_err == AMX_ERR_SLEEP) {
    int cidx = alloc_coro();
    if (cidx < 0)
      return AMX_ERR_MEMORY;
    snapshot_coro(amx, cidx, 0);
    attach_waiter(g_waiting_task_id, cidx);
  } else if (initial_err != AMX_ERR_NONE) {
    return initial_err;
  }

  while ((stop_flag == NULL || !(*stop_flag))) {
    int did_work = 0;

    tick_delays();
    tick_async_io();
    if (tick_cb != NULL)
      tick_cb(amx);

    while (g_ready_count > 0 && (stop_flag == NULL || !(*stop_flag))) {
      int cidx = ready_pop();
      VMCoro *c;
      cell ret = 0;
      int err;

      if (cidx < 0 || !g_coros[cidx].active)
        continue;
      did_work = 1;
      c = &g_coros[cidx];

      if (c->saved_stack != NULL && c->saved_stack_bytes > 0)
        memcpy(data + c->stk, c->saved_stack, c->saved_stack_bytes);

      amx->cip = c->cip;
      amx->frm = c->frm;
      amx->stk = c->stk;
      amx->pri = c->resume_val;
      amx->alt = c->alt;
      amx->reset_stk = c->reset_stk;
      amx->reset_hea = amx->hea;
      amx->error = AMX_ERR_NONE;
      g_waiting_task_id = 0;

      err = amx_Exec(amx, &ret, AMX_EXEC_CONT);
      if (err == AMX_ERR_SLEEP) {
        snapshot_coro(amx, cidx, c->task_id);
        attach_waiter(g_waiting_task_id, cidx);
      } else if (err == AMX_ERR_NONE) {
        int tid = c->task_id;
        free_coro(cidx);
        if (tid == 0) {
          if (root_ret != NULL)
            *root_ret = ret;
        } else {
          resolve_task(tid, ret);
        }
      } else {
        free_coro(cidx);
        return err;
      }

      tick_delays();
      tick_async_io();
    }

    if (has_pending_delays() || has_pending_io() || (has_ext_pending != NULL && has_ext_pending())) {
      if (!did_work)
        async_sleep_ms(1);
    } else if (g_ready_count == 0) {
      break;
    }
  }

  return AMX_ERR_NONE;
}
