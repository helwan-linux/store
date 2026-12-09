//core.h
#ifndef CORE_H
#define CORE_H

#include <gtk/gtk.h>
#include <alpm.h>

typedef struct {
    char *name;
    char *version;            /* version in the sync repository (or local) */
    char *installed_version;  /* NULL when not installed                   */
    char *desc;
    char *repo;               /* "local" for packages not in any repo      */
    gboolean installed;
    gboolean update;          /* installed and a newer version exists      */
    guint categories;         /* CAT_* bit mask (see logic.h)              */
} PackageInfo;

#endif
