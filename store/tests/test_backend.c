/*
 * Backend tests against fake pacman/pkexec scripts (tests/fake/) and a stub
 * libalpm (tests/alpm_stub.c). Run: make test-backend
 */
#include "backend_alpm.h"

#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static int failures = 0, checks = 0;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

static GArray *percents;
static GString *out_text;
static int out_lines;
static char last_stage[512];

static void on_progress(const char *stage, const char *pkg, int percent, void *ud)
{
    (void)pkg; (void)ud;
    g_array_append_val(percents, percent);
    if (stage && *stage)
        g_strlcpy(last_stage, stage, sizeof(last_stage));
}

static void on_output(const char *line, void *ud)
{
    (void)ud;
    g_string_append(out_text, line);
    g_string_append_c(out_text, '\n');
    out_lines++;
}

static void reset(void)
{
    g_array_set_size(percents, 0);
    g_string_truncate(out_text, 0);
    out_lines = 0;
    last_stage[0] = '\0';
}

static gboolean monotonic_from(int start)
{
    int prev = start;

    for (guint i = 0; i < percents->len; i++) {
        int v = g_array_index(percents, int, i);

        if (v < prev && v != 0)   /* a failure reports 0, that is fine */
            return FALSE;

        prev = v;
    }

    return TRUE;
}

int main(void)
{
    char *state = g_dir_make_tmp("hel-store-test-XXXXXX", NULL);

    g_setenv("XDG_STATE_HOME", state, TRUE);
    g_unlink(DB_LOCK_FILE);

    percents = g_array_new(FALSE, FALSE, sizeof(int));
    out_text = g_string_new(NULL);

    CHECK(backend_init() == 1);
    backend_set_progress_callback(on_progress, NULL);
    backend_set_output_callback(on_output, NULL);

    /* ---- successful install ---- */
    reset();
    CHECK(backend_install_package("vlc") == 1);
    CHECK(percents->len > 5);
    CHECK(monotonic_from(0));
    CHECK(g_array_index(percents, int, percents->len - 1) == 100);
    /* the real percentage must have passed the install phase (>= 90) before 100 */
    {
        gboolean saw90 = FALSE;
        for (guint i = 0; i < percents->len; i++)
            if (g_array_index(percents, int, i) >= 90 &&
                g_array_index(percents, int, i) < 100)
                saw90 = TRUE;
        CHECK(saw90);
    }
    CHECK(strstr(out_text->str, "resolving dependencies"));
    CHECK(strstr(out_text->str, "Operation completed successfully."));
    /* progress bars are throttled: 8 bar updates must not become 8 output lines */
    CHECK(out_lines < 25);
    /* pacman must always run with LC_ALL=C */
    CHECK(strstr(out_text->str, "LC=C"));

    /* ---- pacman failure: the real error reaches the UI ---- */
    reset();
    CHECK(backend_install_package("fail") == 0);
    CHECK(strstr(out_text->str, "error: failed to commit transaction"));
    CHECK(strstr(last_stage, "error: failed to commit transaction"));

    /* ---- polkit dialog dismissed ---- */
    reset();
    CHECK(backend_install_package("auth") == 0);
    CHECK(strstr(out_text->str, "Authentication"));

    /* ---- db.lck ---- */
    FILE *lock = fopen(DB_LOCK_FILE, "w");
    CHECK(lock != NULL);
    if (lock) fclose(lock);
    CHECK(backend_is_db_locked());
    reset();
    CHECK(backend_install_package("vlc") == 0);
    CHECK(strstr(out_text->str, "db.lck"));
    g_unlink(DB_LOCK_FILE);
    CHECK(!backend_is_db_locked());

    /* ---- protected removal is refused before pkexec is even started ---- */
    reset();
    CHECK(backend_remove_package("linux") == 0);
    CHECK(strstr(out_text->str, "protected"));
    CHECK(backend_remove_package(NULL) == 0);
    CHECK(backend_install_package("") == 0);

    /* ---- previews ---- */
    PackagePreview *pv = backend_preview_install("vlc");
    CHECK(pv->ok);
    CHECK(g_list_length(pv->items) == 2);
    CHECK(pv->items && strcmp(((PreviewItem *)pv->items->data)->name, "vlc") == 0);
    backend_preview_free(pv);

    pv = backend_preview_install("installed");
    CHECK(!pv->ok && !pv->blocked && pv->message && strstr(pv->message, "already installed"));
    backend_preview_free(pv);

    pv = backend_preview_install("fail");
    CHECK(!pv->ok && pv->message && strstr(pv->message, "target not found"));
    backend_preview_free(pv);

    pv = backend_preview_remove("vlc");
    CHECK(pv->ok && g_list_length(pv->items) == 2);
    backend_preview_free(pv);

    pv = backend_preview_remove("linux");           /* directly protected */
    CHECK(!pv->ok && pv->blocked);
    backend_preview_free(pv);

    pv = backend_preview_remove("libfoo");          /* drags "linux" along */
    CHECK(!pv->ok && pv->blocked && pv->message && strstr(pv->message, "linux"));
    backend_preview_free(pv);

    pv = backend_preview_install(NULL);
    CHECK(!pv->ok);
    backend_preview_free(pv);

    /* ---- log file written ---- */
    CHECK(g_file_test(backend_log_path(), G_FILE_TEST_EXISTS));
    char *log = NULL;
    CHECK(g_file_get_contents(backend_log_path(), &log, NULL, NULL));
    CHECK(log && strstr(log, "=== Installing vlc ==="));
    g_free(log);

    backend_cleanup();
    g_free(state);
    printf("%d checks, %d failures\n", checks, failures);

    return failures ? 1 : 0;
}
