/*
 * logic.h - pure helpers (no GTK, no libalpm).
 *
 * Everything in here can be unit-tested with plain glib:
 *   make test
 */
#ifndef LOGIC_H
#define LOGIC_H

#include <glib.h>

/* Category bits. Keep in sync with logic_category_label(). */
enum {
    CAT_MULTIMEDIA  = 1 << 0,
    CAT_GAMES       = 1 << 1,
    CAT_DEVELOPMENT = 1 << 2,
    CAT_SYSTEM      = 1 << 3,
    CAT_INTERNET    = 1 << 4,
    CAT_OFFICE      = 1 << 5,
    CAT_GRAPHICS    = 1 << 6
};

#define LOGIC_CATEGORY_COUNT 7

/* Untranslated English label for category index 0..LOGIC_CATEGORY_COUNT-1. */
const char *logic_category_label(int index);

/* Category bit for index 0..LOGIC_CATEGORY_COUNT-1. */
guint logic_category_bit(int index);

/*
 * Classify a package by whole-word matching on its name and description.
 * Libraries, language bindings, fonts and similar support packages return 0
 * (they are still visible under "All Categories").
 */
guint logic_classify(const char *name, const char *desc);

/*
 * Feed one cleaned pacman output line, get the new overall percentage.
 * Never goes backwards and never reaches 100 (the caller sets 100 when the
 * process exits successfully).
 */
int logic_progress_update(const char *line, int current_percent);

/*
 * TRUE when the package must not be removed from a GUI (kernel, libc,
 * pacman, init, bootloader, the store itself ...).
 * extra_file may be NULL; otherwise it lists additional names, one per line.
 */
gboolean logic_is_protected(const char *name, const char *extra_file);

/* "1.5 MiB". Free with g_free(). */
char *logic_format_size(gint64 bytes);

#endif
