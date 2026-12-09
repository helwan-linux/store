#ifndef BACKEND_ALPM_H
#define BACKEND_ALPM_H

#include "core.h"

/*
 * Threading rules
 * ---------------
 * Every function below that touches libalpm takes an internal mutex, so they
 * may be called from the GTK thread and from worker threads at the same time.
 * The callbacks are invoked from the worker thread that runs pacman; the UI
 * must forward them to the main loop (g_idle_add) before touching widgets.
 */

/* stage: current pacman line/stage, percent: 0..100 */
typedef void (*BackendProgressCallback)(
    const char *stage,
    const char *package_name,
    int percent,
    void *user_data
);

/* One cleaned line of real pacman output (stdout/stderr). */
typedef void (*BackendOutputCallback)(
    const char *output,
    void *user_data
);

int  backend_init(void);
void backend_cleanup(void);

/* ---------- queries ---------- */

/*
 * All packages of all enabled repositories (one entry per package name,
 * the first repository in pacman.conf order wins) plus installed packages
 * that no repository provides (repo = "local").
 * Free with backend_free_package_list().
 */
GList *backend_get_all_packages(void);
void   backend_free_package_info(PackageInfo *info);
void   backend_free_package_list(GList *list);

/* Names (char *) of the enabled sync repositories. Free with g_list_free_full(l, g_free). */
GList *backend_get_repo_names(void);

gboolean backend_package_has_update(const char *package_name);
int      backend_get_update_count(void);
gboolean backend_system_has_updates(void);

/*
 * Accurate update count without root: uses checkupdates (pacman-contrib),
 * which syncs a private copy of the databases.
 * Returns -1 when checkupdates is missing or failed. Slow (network): call
 * from a worker thread only.
 */
int backend_checkupdates_count(void);

/* ---------- details ---------- */

typedef struct {
    char *name, *version, *installed_version, *repo, *desc, *url;
    char *licenses, *groups, *depends, *optdepends, *required_by, *provides;
    char *packager, *build_date, *reason;
    gint64 download_size, installed_size;
    gboolean installed, update;
} PackageDetails;

PackageDetails *backend_get_package_details(const char *name);
void            backend_package_details_free(PackageDetails *d);

/* ---------- preview (no root needed) ---------- */

typedef struct {
    char   *name, *version, *repo;
    gint64  download_size;   /* bytes, 0 for removals */
    gint64  installed_size;  /* bytes                 */
} PreviewItem;

typedef struct {
    GList   *items;            /* PreviewItem*, the requested package first */
    gint64   total_download;   /* bytes to download                          */
    gint64   total_installed;  /* install: bytes added, remove: bytes freed  */
    gboolean ok;               /* FALSE: do not run the operation            */
    gboolean blocked;          /* TRUE: refused by the protection list       */
    char    *message;          /* reason when !ok                            */
} PackagePreview;

/* Dry run of "pacman -S --needed" / "pacman -Rs". Never needs root. */
PackagePreview *backend_preview_install(const char *package_name);
PackagePreview *backend_preview_remove(const char *package_name);
void            backend_preview_free(PackagePreview *preview);

gboolean backend_is_protected(const char *package_name);

/* ---------- operations (blocking: run in a worker thread) ---------- */

int backend_install_package(const char *package_name);
int backend_remove_package(const char *package_name);
int backend_upgrade_system(void);
int backend_refresh_databases(void);

/* TRUE when /var/lib/pacman/db.lck exists. */
gboolean backend_is_db_locked(void);

/* Full path of the operations log (never NULL, file may not exist). */
const char *backend_log_path(void);

void backend_set_progress_callback(BackendProgressCallback callback, void *user_data);
void backend_set_output_callback(BackendOutputCallback callback, void *user_data);

#endif
