#ifndef PATHS_H
#define PATHS_H

#include <glib.h>

/*
 * Locate a data file (icon, css ...).
 * Order: $HEL_STORE_DATA_DIR, <directory of the executable>/data (source
 * tree build), /usr/share/helwan/hel-store. The current working directory is
 * never consulted. Free the result with g_free().
 */
char *hel_data_path(const char *filename);

#endif
