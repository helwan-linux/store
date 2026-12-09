/*
 * Minimal libalpm replacement so the backend can be tested without pacman.
 * Deliberately does not include <alpm.h>: only the symbol names matter for
 * linking, so this file never conflicts with the real header's prototypes.
 */
#include <stddef.h>

static int dummy;

void *alpm_initialize(const char *r, const char *d, int *e) { (void)r; (void)d; (void)e; return &dummy; }
int alpm_release(void *h) { (void)h; return 0; }
const char *alpm_strerror(int e) { (void)e; return "stub"; }
void *alpm_get_syncdbs(void *h) { (void)h; return NULL; }
void *alpm_get_localdb(void *h) { (void)h; return &dummy; }
void *alpm_register_syncdb(void *h, const char *n, int l) { (void)h; (void)n; (void)l; return NULL; }
const char *alpm_db_get_name(const void *d) { (void)d; return "stub"; }
void *alpm_db_get_pkg(void *d, const char *n) { (void)d; (void)n; return NULL; }
void *alpm_db_get_pkgcache(void *d) { (void)d; return NULL; }
const char *alpm_pkg_get_name(void *p) { (void)p; return ""; }
const char *alpm_pkg_get_version(void *p) { (void)p; return ""; }
const char *alpm_pkg_get_desc(void *p) { (void)p; return NULL; }
const char *alpm_pkg_get_url(void *p) { (void)p; return NULL; }
const char *alpm_pkg_get_packager(void *p) { (void)p; return NULL; }
long alpm_pkg_get_size(void *p) { (void)p; return 0; }
long alpm_pkg_get_isize(void *p) { (void)p; return 0; }
long alpm_pkg_get_builddate(void *p) { (void)p; return 0; }
int alpm_pkg_get_reason(void *p) { (void)p; return 0; }
void *alpm_pkg_get_licenses(void *p) { (void)p; return NULL; }
void *alpm_pkg_get_groups(void *p) { (void)p; return NULL; }
void *alpm_pkg_get_depends(void *p) { (void)p; return NULL; }
void *alpm_pkg_get_optdepends(void *p) { (void)p; return NULL; }
void *alpm_pkg_get_provides(void *p) { (void)p; return NULL; }
void *alpm_pkg_compute_requiredby(void *p) { (void)p; return NULL; }
char *alpm_dep_compute_string(const void *d) { (void)d; return NULL; }
int alpm_pkg_vercmp(const char *a, const char *b) { (void)a; (void)b; return 0; }
void *alpm_sync_get_new_version(void *p, void *dbs) { (void)p; (void)dbs; return NULL; }
void alpm_list_free(void *l) { (void)l; }
void alpm_list_free_inner(void *l, void (*fn)(void *)) { (void)l; (void)fn; }
