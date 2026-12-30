#include <glib.h>

#include "apps.h"
#include "sampler.h"

static void test_stat(void)
{
    TmProc proc = { 0 };

    /* A name with a space and brackets must not shift the fields after it. */
    g_assert_true(tm_parse_stat("42 (tmux: s) (1)) S 7 42 42 0 -1 4194560 10 0 0 0 120 30 0 0 20 -5 3 0 9876 1 2", &proc));
    g_assert_cmpstr(proc.name, ==, "tmux: s) (1)");
    g_assert_cmpint(proc.pid, ==, 42);
    g_assert_cmpint(proc.ppid, ==, 7);
    g_assert_cmpuint(proc.ticks, ==, 150);
    g_assert_cmpint(proc.nice, ==, -5);
    g_assert_cmpint(proc.threads, ==, 3);
    g_assert_cmpuint(proc.start, ==, 9876);
    g_assert_false(proc.kernel);
    g_assert_true(tm_parse_stat("2 (kthreadd) S 0 0 0 0 -1 2129984 0 0 0 0 0 1 0 0 20 0 1 0 5 0 0", &proc));
    g_assert_true(proc.kernel);
    g_assert_false(tm_parse_stat("", &proc));
    g_assert_false(tm_parse_stat("42 (broken", &proc));
    g_free(proc.name);
}

static void test_app_id(void)
{
    static const struct
    {
        const char *cgroup;
        const char *id;
    } cases[] =
    {
        { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-org.gnome.Nautilus-1234.scope", "org.gnome.Nautilus" },
        { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-flatpak-com.visualstudio.code-991.scope", "com.visualstudio.code" },
        { "/user.slice/user-1000.slice/user@1000.service/app.slice/app-org.kde.dolphin@6f1c.service", "org.kde.dolphin" },
        { "/a/app.slice/app-gnome-google\\x2dchrome-77.scope", "google-chrome" },
        { "/a/app.slice/dbus-:1.2-org.gnome.TextEditor@0.service", "org.gnome.TextEditor" },
        { "/a/app.slice/app-dbus\\x2d:1.2\\x2dorg.gnome.Calendar.slice/dbus-:1.2-org.gnome.Calendar@0.service", "org.gnome.Calendar" },
        { "/system.slice/NetworkManager.service", NULL },
        { "", NULL },
    };

    for (gsize i = 0; i < G_N_ELEMENTS(cases); i++)
    {
        g_autofree char *id = tm_app_id_from_cgroup(cases[i].cgroup);

        g_assert_cmpstr(id, ==, cases[i].id);
    }
}

static void test_reading(void)
{
    TmSampler *sampler = tm_sampler_new();
    TmSnapshot *first = tm_sampler_read(sampler);
    TmSnapshot *second;

    g_usleep(200000);
    second = tm_sampler_read(sampler);
    g_assert_cmpuint(first->procs->len, >, 0);
    g_assert_cmpfloat(first->cpu, ==, 0);
    g_assert_cmpfloat(second->cpu, >=, 0);
    g_assert_cmpfloat(second->cpu, <=, 100);
    g_assert_cmpuint(second->mem_total, >, second->mem_used);
    tm_snapshot_free(first);
    tm_snapshot_free(second);
    tm_sampler_free(sampler);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/sampler/stat", test_stat);
    g_test_add_func("/sampler/reading", test_reading);
    g_test_add_func("/apps/id", test_app_id);
    return g_test_run();
}
