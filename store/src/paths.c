#include "paths.h"

#include <glib/gstdio.h>

char *hel_data_path(const char *filename)
{
    const char *env = g_getenv("HEL_STORE_DATA_DIR");

    if (env && *env) {
        char *p = g_build_filename(env, filename, NULL);

        if (g_file_test(p, G_FILE_TEST_EXISTS))
            return p;

        g_free(p);
    }

    char *exe = g_file_read_link("/proc/self/exe", NULL);

    if (exe) {
        char *dir = g_path_get_dirname(exe);
        char *p = g_build_filename(dir, "data", filename, NULL);

        g_free(dir);
        g_free(exe);

        if (g_file_test(p, G_FILE_TEST_EXISTS))
            return p;

        g_free(p);
    }

    return g_build_filename("/usr/share/helwan/hel-store", filename, NULL);
}
