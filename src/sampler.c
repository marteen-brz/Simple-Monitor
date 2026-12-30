#include "sampler.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PF_KTHREAD 0x00200000u
#define SECTOR 512

typedef struct
{
    guint64 start;
    guint64 ticks;
    guint64 io_bytes;
    gboolean io_known;
} Previous;

struct TmSampler
{
    GHashTable *previous;   /* pid -> Previous */
    gint64 time;            /* microseconds of the last reading, 0 before the first */
    guint64 cpu_total;
    guint64 cpu_idle;
    guint64 cpu_kernel;
    guint64 disk_bytes;
    guint64 net_bytes;
    char *temp_path;
    char *gpu_path;
};

/* Reads a small file into buf. /proc files have no size, so read until the end. */
static gssize read_file(const char *path, char *buf, gsize size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    gsize used = 0;

    if (fd < 0)
    {
        return -1;
    }
    while (used < size - 1)
    {
        gssize got = read(fd, buf + used, size - 1 - used);

        if (got < 0)
        {
            close(fd);
            return -1;
        }
        if (got == 0)
        {
            break;
        }
        used += (gsize) got;
    }
    close(fd);
    buf[used] = '\0';
    return (gssize) used;
}

static gboolean read_number(const char *path, double *value)
{
    char buf[64];

    if (read_file(path, buf, sizeof buf) <= 0)
    {
        return FALSE;
    }
    *value = g_ascii_strtod(buf, NULL);
    return TRUE;
}

/* Finds "key: 123" and returns the number. */
static guint64 field(const char *text, const char *key)
{
    const char *at = strstr(text, key);

    return at ? g_ascii_strtoull(at + strlen(key), NULL, 10) : 0;
}

void tm_proc_free(TmProc *proc)
{
    if (proc)
    {
        g_free(proc->name);
        g_free(proc->cgroup);
        g_free(proc);
    }
}

gboolean tm_parse_stat(const char *text, TmProc *proc)
{
    /* The name sits in brackets and may hold spaces and brackets itself, so look for the last one. */
    const char *open_at = strchr(text, '(');
    const char *close_at = strrchr(text, ')');
    unsigned int flags;
    unsigned long long utime, stime, start;
    long nice, threads;
    int ppid;
    char state;

    if (!open_at || !close_at || close_at < open_at)
    {
        return FALSE;
    }
    if (sscanf(close_at + 1,
               " %c %d %*d %*d %*d %*d %u %*u %*u %*u %*u %llu %llu %*d %*d %*d %ld %ld %*d %llu",
               &state, &ppid, &flags, &utime, &stime, &nice, &threads, &start) != 8)
    {
        return FALSE;
    }
    proc->pid = atoi(text);
    proc->ppid = ppid;
    proc->state = state;
    proc->nice = (int) nice;
    proc->threads = (int) threads;
    proc->start = start;
    proc->ticks = utime + stime;
    proc->kernel = (flags & PF_KTHREAD) != 0;
    g_free(proc->name);
    proc->name = g_strndup(open_at + 1, (gsize) (close_at - open_at - 1));
    return TRUE;
}

/* The kernel cuts names at 15 characters. The command line has the rest. */
static void complete_name(TmProc *proc, const char *dir)
{
    char path[64], buf[4096];
    g_autofree char *base = NULL;

    if (strlen(proc->name) < 15)
    {
        return;
    }
    g_snprintf(path, sizeof path, "%s/cmdline", dir);
    if (read_file(path, buf, sizeof buf) <= 0)
    {
        return;
    }
    base = g_path_get_basename(buf);
    if (g_str_has_prefix(base, proc->name))
    {
        g_free(proc->name);
        proc->name = g_strndup(base, strcspn(base, " "));
    }
}

static TmProc *read_proc(const char *pid)
{
    char dir[32], path[64], buf[4096];
    struct stat info;
    TmProc *proc;
    unsigned long long resident, shared;
    char *line;

    g_snprintf(dir, sizeof dir, "/proc/%.10s", pid);
    g_snprintf(path, sizeof path, "%s/stat", dir);
    if (read_file(path, buf, sizeof buf) <= 0)
    {
        return NULL;
    }
    proc = g_new0(TmProc, 1);
    if (!tm_parse_stat(buf, proc) || stat(dir, &info) != 0)
    {
        tm_proc_free(proc);     /* it ended while we were reading it */
        return NULL;
    }
    proc->uid = info.st_uid;
    proc->cgroup = g_strdup("");
    if (proc->kernel)
    {
        return proc;
    }
    complete_name(proc, dir);

    g_snprintf(path, sizeof path, "%s/statm", dir);
    if (read_file(path, buf, sizeof buf) > 0 && sscanf(buf, "%*u %llu %llu", &resident, &shared) == 2)
    {
        proc->mem = (resident > shared ? resident - shared : 0) * (guint64) sysconf(_SC_PAGESIZE);
    }

    g_snprintf(path, sizeof path, "%s/io", dir);
    if (read_file(path, buf, sizeof buf) > 0)
    {
        proc->io_known = TRUE;
        proc->io_bytes = field(buf, "\nread_bytes:") + field(buf, "\nwrite_bytes:");
    }

    g_snprintf(path, sizeof path, "%s/cgroup", dir);
    if (read_file(path, buf, sizeof buf) > 0 && (line = strstr(buf, "0::")) != NULL)
    {
        line[strcspn(line, "\n")] = '\0';
        g_free(proc->cgroup);
        proc->cgroup = g_strdup(line + 3);
    }
    return proc;
}

static void read_cpu(TmSampler *self, TmSnapshot *now)
{
    char buf[1024];
    unsigned long long v[8] = { 0 };
    guint64 total = 0, idle, kernel;

    if (read_file("/proc/stat", buf, sizeof buf) <= 0)
    {
        return;
    }
    sscanf(buf, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
           &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    for (int i = 0; i < 8; i++)
    {
        total += v[i];
    }
    idle = v[3] + v[4];
    kernel = v[2] + v[5] + v[6];
    if (self->time && total > self->cpu_total)
    {
        double span = (double) (total - self->cpu_total);
        double rest = idle > self->cpu_idle ? (double) (idle - self->cpu_idle) : 0;

        now->cpu = CLAMP(100.0 * (1.0 - rest / span), 0, 100);
        now->kernel_cpu = 100.0 * (double) (kernel - self->cpu_kernel) / span;
    }
    self->cpu_total = total;
    self->cpu_idle = idle;
    self->cpu_kernel = kernel;
}

static void read_memory(TmSnapshot *now)
{
    char buf[4096];
    guint64 available;

    if (read_file("/proc/meminfo", buf, sizeof buf) <= 0)
    {
        return;
    }
    now->mem_total = field(buf, "MemTotal:") * 1024;
    available = field(buf, "MemAvailable:") * 1024;
    now->mem_used = now->mem_total > available ? now->mem_total - available : 0;
}

/* Counts real disks only: partitions, zram and mapped volumes would count the same bytes twice. */
static guint64 disk_total(void)
{
    g_autoptr(GDir) dir = g_dir_open("/sys/block", 0, NULL);
    const char *name;
    guint64 sum = 0;

    while (dir && (name = g_dir_read_name(dir)))
    {
        char path[300], buf[512];
        unsigned long long rd, wr;

        g_snprintf(path, sizeof path, "/sys/block/%s/device", name);
        if (access(path, F_OK) != 0)
        {
            continue;
        }
        g_snprintf(path, sizeof path, "/sys/block/%s/stat", name);
        if (read_file(path, buf, sizeof buf) > 0
            && sscanf(buf, "%*u %*u %llu %*u %*u %*u %llu", &rd, &wr) == 2)
        {
            sum += (rd + wr) * SECTOR;
        }
    }
    return sum;
}

/* Counts hardware network cards, so that VPN and container traffic is not counted twice. */
static guint64 net_total(char **busiest)
{
    g_autoptr(GDir) dir = g_dir_open("/sys/class/net", 0, NULL);
    const char *name;
    guint64 sum = 0, most = 0;

    while (dir && (name = g_dir_read_name(dir)))
    {
        char path[300];
        double rx = 0, tx = 0;
        guint64 bytes;

        g_snprintf(path, sizeof path, "/sys/class/net/%s/device", name);
        if (access(path, F_OK) != 0)
        {
            continue;
        }
        g_snprintf(path, sizeof path, "/sys/class/net/%s/statistics/rx_bytes", name);
        read_number(path, &rx);
        g_snprintf(path, sizeof path, "/sys/class/net/%s/statistics/tx_bytes", name);
        read_number(path, &tx);
        bytes = (guint64) (rx + tx);
        sum += bytes;
        if (bytes > most)
        {
            most = bytes;
            g_free(*busiest);
            *busiest = g_strdup(name);
        }
    }
    return sum;
}

/* Picks the sensor for the CPU package once, at the start. */
static char *find_cpu_sensor(void)
{
    static const char *const drivers[] = { "coretemp", "k10temp", "zenpower", "cpu_thermal", "acpitz" };

    for (gsize d = 0; d < G_N_ELEMENTS(drivers); d++)
    {
        for (int i = 0; i < 32; i++)
        {
            char path[128], name[64];

            g_snprintf(path, sizeof path, "/sys/class/hwmon/hwmon%d/name", i);
            if (read_file(path, name, sizeof name) > 0 && g_str_equal(g_strchomp(name), drivers[d]))
            {
                g_snprintf(path, sizeof path, "/sys/class/hwmon/hwmon%d/temp1_input", i);
                if (access(path, R_OK) == 0)
                {
                    return g_strdup(path);
                }
            }
        }
    }
    return access("/sys/class/thermal/thermal_zone0/temp", R_OK) == 0
               ? g_strdup("/sys/class/thermal/thermal_zone0/temp") : NULL;
}

/* AMD cards report their load here. Intel and NVIDIA need other ways, added later. */
static char *find_gpu(void)
{
    for (int i = 0; i < 8; i++)
    {
        char path[96];

        g_snprintf(path, sizeof path, "/sys/class/drm/card%d/device/gpu_busy_percent", i);
        if (access(path, R_OK) == 0)
        {
            return g_strdup(path);
        }
    }
    return NULL;
}

TmSampler *tm_sampler_new(void)
{
    TmSampler *self = g_new0(TmSampler, 1);

    self->previous = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    self->temp_path = find_cpu_sensor();
    self->gpu_path = find_gpu();
    return self;
}

void tm_sampler_free(TmSampler *self)
{
    if (self)
    {
        g_hash_table_unref(self->previous);
        g_free(self->temp_path);
        g_free(self->gpu_path);
        g_free(self);
    }
}

TmSnapshot *tm_sampler_read(TmSampler *self)
{
    TmSnapshot *now = g_new0(TmSnapshot, 1);
    GHashTable *seen = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    gint64 time = g_get_monotonic_time();
    double seconds = self->time ? (double) (time - self->time) / G_USEC_PER_SEC : 0;
    double capacity = seconds * (double) sysconf(_SC_CLK_TCK) * (double) sysconf(_SC_NPROCESSORS_ONLN);
    guint64 disk, net;
    DIR *dir;

    now->procs = g_ptr_array_new_with_free_func((GDestroyNotify) tm_proc_free);
    now->gpu = -1;
    now->temp = -1;
    read_cpu(self, now);
    read_memory(now);

    disk = disk_total();
    net = net_total(&now->net_name);
    if (seconds > 0)
    {
        now->disk = disk > self->disk_bytes ? (double) (disk - self->disk_bytes) / seconds : 0;
        now->net = net > self->net_bytes ? 8.0 * (double) (net - self->net_bytes) / seconds : 0;
    }
    self->disk_bytes = disk;
    self->net_bytes = net;
    if (self->temp_path && read_number(self->temp_path, &now->temp))
    {
        now->temp /= 1000;
    }
    if (self->gpu_path)
    {
        read_number(self->gpu_path, &now->gpu);
    }

    dir = opendir("/proc");
    for (struct dirent *entry; dir && (entry = readdir(dir));)
    {
        TmProc *proc;
        Previous *old, *keep;

        if (!g_ascii_isdigit(entry->d_name[0]) || !(proc = read_proc(entry->d_name)))
        {
            continue;
        }
        old = g_hash_table_lookup(self->previous, GINT_TO_POINTER(proc->pid));
        if (old && old->start == proc->start && seconds > 0)
        {
            proc->cpu = proc->ticks > old->ticks ? 100.0 * (double) (proc->ticks - old->ticks) / capacity : 0;
            proc->cpu = MIN(proc->cpu, 100);
            if (proc->io_known && old->io_known && proc->io_bytes > old->io_bytes)
            {
                proc->disk = (double) (proc->io_bytes - old->io_bytes) / seconds;
            }
        }
        keep = g_new(Previous, 1);
        *keep = (Previous) { proc->start, proc->ticks, proc->io_bytes, proc->io_known };
        g_hash_table_insert(seen, GINT_TO_POINTER(proc->pid), keep);
        g_ptr_array_add(now->procs, proc);
    }
    if (dir)
    {
        closedir(dir);
    }
    g_hash_table_unref(self->previous);
    self->previous = seen;
    self->time = time;
    return now;
}

void tm_snapshot_free(TmSnapshot *snapshot)
{
    if (snapshot)
    {
        g_ptr_array_unref(snapshot->procs);
        g_free(snapshot->net_name);
        g_free(snapshot);
    }
}
