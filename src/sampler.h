/* Reads the system through /proc and /sys. Knows nothing about the interface. */
#pragma once

#include <glib.h>
#include <sys/types.h>

typedef struct
{
    pid_t pid;
    pid_t ppid;
    uid_t uid;
    char *name;
    char *cgroup;       /* cgroup v2 path, or "" */
    char state;
    int nice;
    int threads;
    gboolean kernel;    /* a kernel thread, not a program */
    guint64 start;      /* start time, tells a reused PID apart */
    guint64 ticks;
    double cpu;         /* percent of the whole machine */
    guint64 mem;        /* bytes this process does not share */
    gboolean io_known;  /* other users' disk use needs more rights */
    guint64 io_bytes;
    double disk;        /* bytes per second */
} TmProc;

typedef struct
{
    GPtrArray *procs;   /* TmProc */
    double cpu;
    double kernel_cpu;
    guint64 mem_used;
    guint64 mem_total;
    double disk;        /* bytes per second */
    double net;         /* bits per second */
    double gpu;         /* percent, or -1 when the driver does not say */
    double temp;        /* degrees Celsius, or -1 */
    char *net_name;
} TmSnapshot;

typedef struct TmSampler TmSampler;

TmSampler *tm_sampler_new(void);
void tm_sampler_free(TmSampler *sampler);

/* Takes one reading. Rates compare it with the reading before. Call from one thread at a time. */
TmSnapshot *tm_sampler_read(TmSampler *sampler);
void tm_snapshot_free(TmSnapshot *snapshot);

/* Parses the text of /proc/[pid]/stat. Split out so that it can be tested. */
gboolean tm_parse_stat(const char *text, TmProc *proc);
void tm_proc_free(TmProc *proc);
