/*
 * backend_alpm.c - libalpm queries + pacman execution for Helwan Store.
 *
 * Design notes
 *  - One alpm handle, protected by alpm_mutex. The handle is recreated after
 *    every successful pacman run (pacman changes /var/lib/pacman behind our
 *    back, libalpm caches).
 *  - pacman is always run with LC_ALL=C so that progress parsing does not
 *    depend on the user's language (Arabic pacman output would not match).
 *  - Dry runs ("--print") need no root, so the UI can show exactly what will
 *    be installed/removed before the user authenticates.
 */
#define _GNU_SOURCE

#include "backend_alpm.h"
#include "logic.h"

#include <glib/gi18n.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

/* Overridable so tests/test_backend.c can run against fake binaries. */
#ifndef PACMAN_BIN
#define PACMAN_BIN        "/usr/bin/pacman"
#endif
#ifndef PKEXEC_BIN
#define PKEXEC_BIN        "/usr/bin/pkexec"
#endif
#ifndef DB_LOCK_FILE
#define DB_LOCK_FILE      "/var/lib/pacman/db.lck"
#endif
#ifndef PROTECTED_CONF
#define PROTECTED_CONF    "/etc/hel-store/protected.conf"
#endif
#define LOG_MAX_BYTES     (1024 * 1024)

static GMutex alpm_mutex;
static alpm_handle_t *handle = NULL;

static GMutex cb_mutex;
static BackendProgressCallback progress_callback = NULL;
static void *progress_user_data = NULL;
static BackendOutputCallback output_callback = NULL;
static void *output_user_data = NULL;

static GMutex log_mutex;
static char *log_path_cache = NULL;


/* =========================================================
 * Operations log
 * ========================================================= */

static const char *log_path_locked(void)
{
    if (log_path_cache)
        return log_path_cache;

    const char *state = g_getenv("XDG_STATE_HOME");
    char *base;

    if (state && *state)
        base = g_strdup(state);
    else
        base = g_build_filename(g_get_home_dir(), ".local", "state", NULL);

    char *dir = g_build_filename(base, "hel-store", NULL);

    g_mkdir_with_parents(dir, 0700);

    log_path_cache = g_build_filename(dir, "operations.log", NULL);

    struct stat st;

    if (stat(log_path_cache, &st) == 0 && st.st_size > LOG_MAX_BYTES) {
        char *old = g_strconcat(log_path_cache, ".1", NULL);

        rename(log_path_cache, old);
        g_free(old);
    }

    g_free(dir);
    g_free(base);

    return log_path_cache;
}

const char *backend_log_path(void)
{
    g_mutex_lock(&log_mutex);
    const char *p = log_path_locked();
    g_mutex_unlock(&log_mutex);

    return p;
}

static void log_line(const char *line)
{
    if (!line || !*line)
        return;

    g_mutex_lock(&log_mutex);

    FILE *f = fopen(log_path_locked(), "a");

    if (f) {
        char ts[32];
        time_t now = time(NULL);
        struct tm tmv;

        localtime_r(&now, &tmv);
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
        fprintf(f, "[%s] %s\n", ts, line);
        fclose(f);
    }

    g_mutex_unlock(&log_mutex);
}


/* =========================================================
 * Callbacks
 * ========================================================= */

void backend_set_progress_callback(BackendProgressCallback callback, void *user_data)
{
    g_mutex_lock(&cb_mutex);
    progress_callback = callback;
    progress_user_data = user_data;
    g_mutex_unlock(&cb_mutex);
}

void backend_set_output_callback(BackendOutputCallback callback, void *user_data)
{
    g_mutex_lock(&cb_mutex);
    output_callback = callback;
    output_user_data = user_data;
    g_mutex_unlock(&cb_mutex);
}

static void report_progress(const char *stage, const char *package_name, int percent)
{
    BackendProgressCallback cb;
    void *ud;

    g_mutex_lock(&cb_mutex);
    cb = progress_callback;
    ud = progress_user_data;
    g_mutex_unlock(&cb_mutex);

    if (!cb)
        return;

    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;

    cb(stage ? stage : "", package_name, percent, ud);
}

static void report_output(const char *output)
{
    BackendOutputCallback cb;
    void *ud;

    if (!output || !*output)
        return;

    log_line(output);

    g_mutex_lock(&cb_mutex);
    cb = output_callback;
    ud = output_user_data;
    g_mutex_unlock(&cb_mutex);

    if (cb)
        cb(output, ud);
}


/* =========================================================
 * ALPM initialization (alpm_mutex must be held)
 * ========================================================= */

static gboolean db_registered(const char *name)
{
    for (alpm_list_t *i = alpm_get_syncdbs(handle); i; i = i->next) {
        if (strcmp(alpm_db_get_name(i->data), name) == 0)
            return TRUE;
    }

    return FALSE;
}

static void register_repo(const char *name)
{
    if (!name || !*name || db_registered(name))
        return;

    alpm_register_syncdb(handle, name, ALPM_SIG_PACKAGE_OPTIONAL);
}

static int init_locked(void)
{
    alpm_errno_t err;

    handle = alpm_initialize("/", "/var/lib/pacman", &err);

    if (!handle) {
        fprintf(stderr, "ALPM Init Error: %s\n", alpm_strerror(err));
        return 0;
    }

    FILE *f = fopen("/etc/pacman.conf", "r");

    if (!f) {
        register_repo("core");
        register_repo("extra");
        register_repo("helwan");
        return 1;
    }

    char line[512];

    while (fgets(line, sizeof(line), f)) {
        char *s = g_strstrip(line);

        if (*s != '[')
            continue;

        char *end = strchr(s, ']');

        if (!end)
            continue;

        *end = '\0';

        if (strcasecmp(s + 1, "options") != 0)
            register_repo(s + 1);
    }

    fclose(f);

    return 1;
}

int backend_init(void)
{
    g_mutex_lock(&alpm_mutex);

    if (handle) {
        alpm_release(handle);
        handle = NULL;
    }

    int ok = init_locked();

    g_mutex_unlock(&alpm_mutex);

    return ok;
}

void backend_cleanup(void)
{
    g_mutex_lock(&alpm_mutex);

    if (handle) {
        alpm_release(handle);
        handle = NULL;
    }

    g_mutex_unlock(&alpm_mutex);
}


/* =========================================================
 * Small helpers
 * ========================================================= */

static char **make_env(void)
{
    char **env = g_get_environ();

    env = g_environ_setenv(env, "LC_ALL", "C", TRUE);
    env = g_environ_setenv(env, "LANGUAGE", "C", TRUE);

    return env;
}

/* Cleans one raw output line: strips ANSI escapes, whitespace. NULL if empty. */
static char *clean_line(const char *raw, gsize length)
{
    char *text = g_strndup(raw, length);
    char *src = text;
    char *dst = text;

    while (*src) {
        if ((unsigned char)*src == 0x1b) {
            src++;

            if (*src == '[') {
                src++;

                while (*src && !(*src >= '@' && *src <= '~'))
                    src++;

                if (*src)
                    src++;
            }

            continue;
        }

        *dst++ = *src++;
    }

    *dst = '\0';

    g_strstrip(text);

    if (!*text) {
        g_free(text);
        return NULL;
    }

    return text;
}

gboolean backend_is_db_locked(void)
{
    return access(DB_LOCK_FILE, F_OK) == 0;
}

gboolean backend_is_protected(const char *package_name)
{
    return logic_is_protected(package_name, PROTECTED_CONF);
}

static char *join_strings(alpm_list_t *list)
{
    GString *s = g_string_new(NULL);

    for (alpm_list_t *i = list; i; i = i->next) {
        if (s->len)
            g_string_append(s, ", ");

        g_string_append(s, (const char *)i->data);
    }

    return g_string_free(s, FALSE);
}

static char *join_deps(alpm_list_t *list)
{
    GString *s = g_string_new(NULL);

    for (alpm_list_t *i = list; i; i = i->next) {
        char *dep = alpm_dep_compute_string(i->data);

        if (!dep)
            continue;

        if (s->len)
            g_string_append(s, ", ");

        g_string_append(s, dep);
        free(dep);
    }

    return g_string_free(s, FALSE);
}

/* Empty strings become NULL so the UI can skip the row. */
static char *null_if_empty(char *s)
{
    if (s && !*s) {
        g_free(s);
        return NULL;
    }

    return s;
}

/* First sync package with this name (pacman precedence), or NULL. */
static alpm_pkg_t *find_sync_pkg(const char *name, const char **repo_out)
{
    for (alpm_list_t *i = alpm_get_syncdbs(handle); i; i = i->next) {
        alpm_pkg_t *pkg = alpm_db_get_pkg(i->data, name);

        if (pkg) {
            if (repo_out)
                *repo_out = alpm_db_get_name(i->data);

            return pkg;
        }
    }

    return NULL;
}


/* =========================================================
 * Package queries
 * ========================================================= */

void backend_free_package_info(PackageInfo *info)
{
    if (!info)
        return;

    g_free(info->name);
    g_free(info->version);
    g_free(info->installed_version);
    g_free(info->desc);
    g_free(info->repo);
    g_free(info);
}

void backend_free_package_list(GList *list)
{
    g_list_free_full(list, (GDestroyNotify)backend_free_package_info);
}

static PackageInfo *new_info(alpm_pkg_t *pkg, const char *repo,
                             alpm_pkg_t *local)
{
    PackageInfo *info = g_new0(PackageInfo, 1);

    info->name = g_strdup(alpm_pkg_get_name(pkg));
    info->version = g_strdup(alpm_pkg_get_version(pkg));
    info->desc = g_strdup(alpm_pkg_get_desc(pkg));
    info->repo = g_strdup(repo);
    info->installed = (local != NULL);

    if (local) {
        const char *lv = alpm_pkg_get_version(local);

        info->installed_version = g_strdup(lv);
        info->update = (pkg != local &&
                        alpm_pkg_vercmp(info->version, lv) > 0);
    }

    info->categories = logic_classify(info->name, info->desc);

    return info;
}

GList *backend_get_all_packages(void)
{
    GList *list = NULL;

    g_mutex_lock(&alpm_mutex);

    if (!handle) {
        g_mutex_unlock(&alpm_mutex);
        return NULL;
    }

    alpm_db_t *local_db = alpm_get_localdb(handle);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);

    for (alpm_list_t *i = alpm_get_syncdbs(handle); i; i = i->next) {
        alpm_db_t *db = i->data;
        const char *dbname = alpm_db_get_name(db);

        for (alpm_list_t *j = alpm_db_get_pkgcache(db); j; j = j->next) {
            alpm_pkg_t *pkg = j->data;
            const char *name = alpm_pkg_get_name(pkg);

            /* Same package in several repos: first one wins, like pacman. */
            if (g_hash_table_contains(seen, name))
                continue;

            PackageInfo *info =
                new_info(pkg, dbname, alpm_db_get_pkg(local_db, name));

            g_hash_table_add(seen, info->name);
            list = g_list_prepend(list, info);
        }
    }

    /* Installed packages that no enabled repository provides. */
    for (alpm_list_t *j = alpm_db_get_pkgcache(local_db); j; j = j->next) {
        alpm_pkg_t *pkg = j->data;

        if (g_hash_table_contains(seen, alpm_pkg_get_name(pkg)))
            continue;

        PackageInfo *info = new_info(pkg, "local", pkg);

        g_hash_table_add(seen, info->name);
        list = g_list_prepend(list, info);
    }

    g_hash_table_destroy(seen);
    g_mutex_unlock(&alpm_mutex);

    return g_list_reverse(list);
}

GList *backend_get_repo_names(void)
{
    GList *names = NULL;

    g_mutex_lock(&alpm_mutex);

    if (handle) {
        for (alpm_list_t *i = alpm_get_syncdbs(handle); i; i = i->next)
            names = g_list_prepend(names, g_strdup(alpm_db_get_name(i->data)));
    }

    g_mutex_unlock(&alpm_mutex);

    return g_list_reverse(names);
}

gboolean backend_package_has_update(const char *package_name)
{
    gboolean result = FALSE;

    if (!package_name)
        return FALSE;

    g_mutex_lock(&alpm_mutex);

    if (handle) {
        alpm_pkg_t *local = alpm_db_get_pkg(alpm_get_localdb(handle), package_name);

        if (local)
            result = alpm_sync_get_new_version(local, alpm_get_syncdbs(handle)) != NULL;
    }

    g_mutex_unlock(&alpm_mutex);

    return result;
}

int backend_get_update_count(void)
{
    int count = 0;

    g_mutex_lock(&alpm_mutex);

    if (handle) {
        alpm_list_t *syncdbs = alpm_get_syncdbs(handle);

        for (alpm_list_t *i = alpm_db_get_pkgcache(alpm_get_localdb(handle));
             i; i = i->next) {
            if (alpm_sync_get_new_version(i->data, syncdbs))
                count++;
        }
    }

    g_mutex_unlock(&alpm_mutex);

    return count;
}

gboolean backend_system_has_updates(void)
{
    return backend_get_update_count() > 0;
}

int backend_checkupdates_count(void)
{
    char *prog = g_find_program_in_path("checkupdates");

    if (!prog)
        return -1;

    char *argv[] = { prog, NULL };
    char **env = make_env();
    char *out = NULL;
    int status = 0;
    GError *error = NULL;

    gboolean ok = g_spawn_sync(
        NULL, argv, env,
        G_SPAWN_STDIN_FROM_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, &out, NULL, &status, &error);

    g_strfreev(env);
    g_free(prog);

    if (!ok) {
        g_clear_error(&error);
        return -1;
    }

    int result = -1;

    if (WIFEXITED(status)) {
        int code = WEXITSTATUS(status);

        if (code == 2) {
            result = 0;
        } else if (code == 0) {
            result = 0;

            for (const char *p = out; p && *p; ) {
                const char *nl = strchr(p, '\n');
                gsize len = nl ? (gsize)(nl - p) : strlen(p);

                if (len > 0)
                    result++;

                p = nl ? nl + 1 : p + len;
            }
        }
    }

    g_free(out);

    return result;
}


/* =========================================================
 * Package details
 * ========================================================= */

void backend_package_details_free(PackageDetails *d)
{
    if (!d)
        return;

    g_free(d->name);
    g_free(d->version);
    g_free(d->installed_version);
    g_free(d->repo);
    g_free(d->desc);
    g_free(d->url);
    g_free(d->licenses);
    g_free(d->groups);
    g_free(d->depends);
    g_free(d->optdepends);
    g_free(d->required_by);
    g_free(d->provides);
    g_free(d->packager);
    g_free(d->build_date);
    g_free(d->reason);
    g_free(d);
}

PackageDetails *backend_get_package_details(const char *name)
{
    if (!name)
        return NULL;

    g_mutex_lock(&alpm_mutex);

    if (!handle) {
        g_mutex_unlock(&alpm_mutex);
        return NULL;
    }

    const char *repo = NULL;
    alpm_pkg_t *local = alpm_db_get_pkg(alpm_get_localdb(handle), name);
    alpm_pkg_t *sync = find_sync_pkg(name, &repo);
    alpm_pkg_t *pkg = sync ? sync : local;

    if (!pkg) {
        g_mutex_unlock(&alpm_mutex);
        return NULL;
    }

    PackageDetails *d = g_new0(PackageDetails, 1);

    d->name = g_strdup(alpm_pkg_get_name(pkg));
    d->version = g_strdup(alpm_pkg_get_version(pkg));
    d->repo = g_strdup(sync ? repo : "local");
    d->desc = g_strdup(alpm_pkg_get_desc(pkg));
    d->url = g_strdup(alpm_pkg_get_url(pkg));
    d->packager = g_strdup(alpm_pkg_get_packager(pkg));
    d->installed = (local != NULL);
    d->download_size = sync ? (gint64)alpm_pkg_get_size(sync) : 0;
    d->installed_size = (gint64)alpm_pkg_get_isize(pkg);

    if (local) {
        d->installed_version = g_strdup(alpm_pkg_get_version(local));
        d->update = (sync && alpm_pkg_vercmp(d->version, d->installed_version) > 0);

        d->reason = g_strdup(
            alpm_pkg_get_reason(local) == ALPM_PKG_REASON_EXPLICIT
                ? "explicit" : "dependency");

        alpm_list_t *req = alpm_pkg_compute_requiredby(local);

        d->required_by = null_if_empty(join_strings(req));
        alpm_list_free_inner(req, free);
        alpm_list_free(req);
    }

    d->licenses = null_if_empty(join_strings(alpm_pkg_get_licenses(pkg)));
    d->groups = null_if_empty(join_strings(alpm_pkg_get_groups(pkg)));
    d->depends = null_if_empty(join_deps(alpm_pkg_get_depends(pkg)));
    d->optdepends = null_if_empty(join_deps(alpm_pkg_get_optdepends(pkg)));
    d->provides = null_if_empty(join_deps(alpm_pkg_get_provides(pkg)));

    alpm_time_t built = alpm_pkg_get_builddate(pkg);

    if (built > 0) {
        GDateTime *dt = g_date_time_new_from_unix_utc((gint64)built);

        if (dt) {
            d->build_date = g_date_time_format(dt, "%Y-%m-%d");
            g_date_time_unref(dt);
        }
    }

    g_mutex_unlock(&alpm_mutex);

    return d;
}


/* =========================================================
 * Preview (dry run, no root)
 * ========================================================= */

void backend_preview_free(PackagePreview *p)
{
    if (!p)
        return;

    for (GList *l = p->items; l; l = l->next) {
        PreviewItem *it = l->data;

        g_free(it->name);
        g_free(it->version);
        g_free(it->repo);
        g_free(it);
    }

    g_list_free(p->items);
    g_free(p->message);
    g_free(p);
}

/* Runs pacman, captures output. Returns TRUE when pacman exited with 0. */
static gboolean run_capture(const char *const *argv, char **out, char **err)
{
    char **env = make_env();
    int status = 0;
    GError *error = NULL;

    *out = NULL;
    *err = NULL;

    gboolean spawned = g_spawn_sync(
        NULL, (char **)argv, env, G_SPAWN_STDIN_FROM_DEV_NULL,
        NULL, NULL, out, err, &status, &error);

    g_strfreev(env);

    if (!spawned) {
        *err = g_strdup(error ? error->message : "Failed to start pacman.");
        g_clear_error(&error);
        return FALSE;
    }

    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static char *preview_error_text(const char *err, const char *fallback)
{
    char *text = err ? g_strdup(err) : g_strdup("");

    g_strstrip(text);

    if (!*text) {
        g_free(text);
        return g_strdup(fallback);
    }

    /* keep it short enough for a dialog */
    if (strlen(text) > 1500)
        strcpy(text + 1497, "...");

    return text;
}

static PackagePreview *preview_new_error(const char *fmt, const char *arg)
{
    PackagePreview *p = g_new0(PackagePreview, 1);

    p->ok = FALSE;
    p->message = g_strdup_printf(fmt, arg);

    return p;
}

static PackagePreview *build_preview(const char *package_name, gboolean removal)
{
    if (!package_name || !*package_name)
        return preview_new_error("%s", _("No package selected."));

    if (access(PACMAN_BIN, X_OK) != 0)
        return preview_new_error("%s", _("pacman was not found on this system."));

    if (removal && backend_is_protected(package_name)) {
        PackagePreview *p = preview_new_error(
            _("'%s' is a protected system package and cannot be removed from the Store."),
            package_name);

        p->blocked = TRUE;
        return p;
    }

    const char *argv_install[] = {
        PACMAN_BIN, "-S", "--needed", "--noconfirm", "--color=never",
        "-p", "--print-format", "%n", package_name, NULL
    };
    const char *argv_remove[] = {
        PACMAN_BIN, "-Rs", "--noconfirm", "--color=never",
        "-p", "--print-format", "%n", package_name, NULL
    };

    char *out = NULL, *err = NULL;
    gboolean ok = run_capture(removal ? argv_remove : argv_install, &out, &err);

    if (!ok) {
        PackagePreview *p = g_new0(PackagePreview, 1);

        p->message = preview_error_text(err, _("pacman could not prepare this operation."));
        g_free(out);
        g_free(err);

        return p;
    }

    PackagePreview *p = g_new0(PackagePreview, 1);
    char **lines = g_strsplit(out ? out : "", "\n", -1);

    g_mutex_lock(&alpm_mutex);

    for (int i = 0; lines[i]; i++) {
        char *name = g_strstrip(lines[i]);

        if (!*name || strchr(name, ' '))
            continue;

        PreviewItem *it = g_new0(PreviewItem, 1);
        it->name = g_strdup(name);

        if (handle) {
            if (removal) {
                alpm_pkg_t *lp = alpm_db_get_pkg(alpm_get_localdb(handle), name);

                if (lp) {
                    it->version = g_strdup(alpm_pkg_get_version(lp));
                    it->repo = g_strdup("local");
                    it->installed_size = (gint64)alpm_pkg_get_isize(lp);
                }
            } else {
                const char *repo = NULL;
                alpm_pkg_t *sp = find_sync_pkg(name, &repo);

                if (sp) {
                    it->version = g_strdup(alpm_pkg_get_version(sp));
                    it->repo = g_strdup(repo);
                    it->download_size = (gint64)alpm_pkg_get_size(sp);
                    it->installed_size = (gint64)alpm_pkg_get_isize(sp);
                }
            }
        }

        p->total_download += it->download_size;
        p->total_installed += it->installed_size;

        /* requested package first */
        if (strcmp(name, package_name) == 0)
            p->items = g_list_prepend(p->items, it);
        else
            p->items = g_list_append(p->items, it);
    }

    g_mutex_unlock(&alpm_mutex);

    g_strfreev(lines);
    g_free(out);
    g_free(err);

    if (!p->items) {
        p->message = g_strdup_printf(
            removal ? _("Nothing to remove: '%s' is not installed.")
                    : _("Nothing to do: '%s' is already installed."),
            package_name);
        return p;
    }

    if (removal) {
        for (GList *l = p->items; l; l = l->next) {
            PreviewItem *it = l->data;

            if (backend_is_protected(it->name)) {
                p->blocked = TRUE;
                p->message = g_strdup_printf(
                    _("This would also remove the protected system package '%s'."),
                    it->name);
                return p;
            }
        }
    }

    p->ok = TRUE;

    return p;
}

PackagePreview *backend_preview_install(const char *package_name)
{
    return build_preview(package_name, FALSE);
}

PackagePreview *backend_preview_remove(const char *package_name)
{
    return build_preview(package_name, TRUE);
}


/* =========================================================
 * Run pacman through pkexec (worker thread)
 * ========================================================= */

typedef struct {
    int fd;
    gboolean open;
    GString *buf;
} Stream;

typedef struct {
    const char *package_name;
    int percent;
    char *last_message;   /* last non-progress-bar line */
    char *last_error;     /* last line containing "error" */
} RunState;

static void emit_line(RunState *st, const char *line)
{
    gboolean is_bar = strchr(line, '[') && strchr(line, '%');
    int before = st->percent;

    st->percent = logic_progress_update(line, st->percent);

    if (!is_bar) {
        g_free(st->last_message);
        st->last_message = g_strdup(line);

        if (strstr(line, "error") || strstr(line, "failed")) {
            g_free(st->last_error);
            st->last_error = g_strdup(line);
        }

        report_output(line);
        report_progress(line, st->package_name, st->percent);

    } else if (st->percent != before) {
        /* progress bars update many times per second: forward only changes */
        report_progress(line, st->package_name, st->percent);
    }
}

static void flush_stream_lines(Stream *s, RunState *st, gboolean final)
{
    for (;;) {
        gsize sep = 0;
        gboolean found = FALSE;

        for (; sep < s->buf->len; sep++) {
            char c = s->buf->str[sep];

            if (c == '\n' || c == '\r') {
                found = TRUE;
                break;
            }
        }

        if (!found)
            break;

        char *line = clean_line(s->buf->str, sep);

        g_string_erase(s->buf, 0, (gssize)sep + 1);

        if (line) {
            emit_line(st, line);
            g_free(line);
        }
    }

    if (final && s->buf->len > 0) {
        char *line = clean_line(s->buf->str, s->buf->len);

        g_string_set_size(s->buf, 0);

        if (line) {
            emit_line(st, line);
            g_free(line);
        }
    }

    /* never let a runaway line eat memory */
    if (s->buf->len > 16384)
        g_string_erase(s->buf, 0, s->buf->len - 4096);
}

static void pump_stream(Stream *s, RunState *st)
{
    char chunk[4096];
    ssize_t n = read(s->fd, chunk, sizeof(chunk));

    if (n > 0) {
        g_string_append_len(s->buf, chunk, n);
        flush_stream_lines(s, st, FALSE);
        return;
    }

    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return;

    flush_stream_lines(s, st, TRUE);
    close(s->fd);
    s->fd = -1;
    s->open = FALSE;
}

static void fail(const char *package_name, const char *message)
{
    fprintf(stderr, "%s\n", message);
    report_output(message);
    report_progress(message, package_name, 0);
}

static int run_pacman(char *const argv[], const char *stage,
                      const char *package_name)
{
    if (backend_is_db_locked()) {
        fail(package_name,
             _("Another package manager is running, or an earlier operation was "
               "interrupted (/var/lib/pacman/db.lck exists). Close the other program; "
               "if none is running, remove the stale lock file and try again."));
        return 0;
    }

    char *header = g_strdup_printf("=== %s %s ===", stage, package_name ? package_name : "");

    log_line(header);
    g_free(header);

    RunState st = { package_name, 5, NULL, NULL };

    /* empty stage: keep the (translated) label the UI already shows */
    report_progress("", package_name, st.percent);

    char **env = make_env();
    GPid pid = 0;
    gint out_fd = -1, err_fd = -1;
    GError *error = NULL;

    gboolean spawned = g_spawn_async_with_pipes(
        NULL, (char **)argv, env,
        G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDIN_FROM_DEV_NULL,
        NULL, NULL, &pid, NULL, &out_fd, &err_fd, &error);

    g_strfreev(env);

    if (!spawned) {
        fail(package_name, error ? error->message : _("Failed to start pacman."));
        g_clear_error(&error);
        return 0;
    }

    fcntl(out_fd, F_SETFL, fcntl(out_fd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(err_fd, F_SETFL, fcntl(err_fd, F_GETFL, 0) | O_NONBLOCK);

    Stream streams[2] = {
        { out_fd, TRUE, g_string_new(NULL) },
        { err_fd, TRUE, g_string_new(NULL) }
    };

    while (streams[0].open || streams[1].open) {
        struct pollfd fds[2];
        int idx[2];
        int count = 0;

        for (int i = 0; i < 2; i++) {
            if (!streams[i].open)
                continue;

            fds[count].fd = streams[i].fd;
            fds[count].events = POLLIN;
            fds[count].revents = 0;
            idx[count] = i;
            count++;
        }

        int r = poll(fds, count, 500);

        if (r < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        for (int k = 0; k < count; k++) {
            if (fds[k].revents & (POLLIN | POLLHUP | POLLERR))
                pump_stream(&streams[idx[k]], &st);
        }
    }

    for (int i = 0; i < 2; i++) {
        if (streams[i].open && streams[i].fd >= 0)
            close(streams[i].fd);

        g_string_free(streams[i].buf, TRUE);
    }

    int status = 0;
    pid_t w;

    do {
        w = waitpid(pid, &status, 0);
    } while (w < 0 && errno == EINTR);

    g_spawn_close_pid(pid);

    int result = 0;

    if (w < 0) {
        fail(package_name, _("Failed to wait for pacman."));

    } else if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        result = 1;

    } else if (WIFEXITED(status) && WEXITSTATUS(status) == 126) {
        fail(package_name, _("Authentication was cancelled or not authorized."));

    } else if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
        fail(package_name, _("Authentication failed (polkit refused the request)."));

    } else {
        const char *msg = st.last_error ? st.last_error
                        : st.last_message ? st.last_message
                        : _("Pacman operation failed.");

        char *copy = g_strdup(msg);

        fail(package_name, copy);
        g_free(copy);
    }

    g_free(st.last_message);
    g_free(st.last_error);

    if (!result)
        return 0;

    /* pacman changed /var/lib/pacman: drop libalpm's cached view of it. */
    if (!backend_init()) {
        fail(package_name,
             _("Pacman completed successfully, but the package database "
               "could not be reloaded."));
        return 0;
    }

    report_progress(_("Operation completed successfully."), package_name, 100);
    report_output("Operation completed successfully.");

    return 1;
}

int backend_install_package(const char *package_name)
{
    if (!package_name || !*package_name)
        return 0;

    char *argv[] = {
        PKEXEC_BIN, PACMAN_BIN, "-S", "--needed", "--noconfirm",
        "--color=never", (char *)package_name, NULL
    };

    return run_pacman(argv, "Installing", package_name);
}

int backend_remove_package(const char *package_name)
{
    if (!package_name || !*package_name)
        return 0;

    /* Defence in depth: the UI already checked, check again right here. */
    if (backend_is_protected(package_name)) {
        fail(package_name, _("This is a protected system package and cannot be removed."));
        return 0;
    }

    char *argv[] = {
        PKEXEC_BIN, PACMAN_BIN, "-Rs", "--noconfirm",
        "--color=never", (char *)package_name, NULL
    };

    return run_pacman(argv, "Removing", package_name);
}

int backend_upgrade_system(void)
{
    char *argv[] = {
        PKEXEC_BIN, PACMAN_BIN, "-Syu", "--noconfirm", "--color=never", NULL
    };

    return run_pacman(argv, "Upgrading system", NULL);
}

int backend_refresh_databases(void)
{
    char *argv[] = {
        PKEXEC_BIN, PACMAN_BIN, "-Sy", "--noconfirm", "--color=never", NULL
    };

    return run_pacman(argv, "Refreshing package databases", NULL);
}
