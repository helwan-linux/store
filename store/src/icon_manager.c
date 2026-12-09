//icon_manager.c
#include "icon_manager.h"
#include "paths.h"

/* "data/<file>" style names are resolved through hel_data_path(). */
static char *resolve(const char *path)
{
    if (path && g_str_has_prefix(path, "data/"))
        return hel_data_path(path + 5);

    return g_strdup(path);
}

void icon_manager_init(GtkWindow *window, const char *app_icon_path)
{
    GError *error = NULL;
    char *path = resolve(app_icon_path);

    if (!gtk_window_set_icon_from_file(window, path, &error)) {
        g_warning("Failed to load application icon (%s): %s", path,
                  error ? error->message : "Unknown error");
        g_clear_error(&error);
    }

    g_free(path);
}

GdkPixbuf *icon_manager_load_about_logo(const char *logo_path)
{
    GError *error = NULL;
    char *path = resolve(logo_path);

    GdkPixbuf *pixbuf =
        gdk_pixbuf_new_from_file_at_scale(path, 128, 128, TRUE, &error);

    if (!pixbuf) {
        g_warning("Failed to load about logo (%s): %s", path,
                  error ? error->message : "Unknown error");
        g_clear_error(&error);
    }

    g_free(path);
    return pixbuf;
}
