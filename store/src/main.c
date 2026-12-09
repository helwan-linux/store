//main.c
#include "backend_alpm.h"
#include "paths.h"
#include "ui.h"

#include <glib/gi18n.h>
#include <gtk/gtk.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>

#ifndef HEL_STORE_VERSION
#define HEL_STORE_VERSION "1.1.0"
#endif

#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

static void on_activate(GApplication *app, gpointer user_data)
{
    (void)app;
    (void)user_data;

    /* A second "hel-store" was started: show the running window instead. */
    ui_window_present();
}

int main(int argc, char *argv[])
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-v") == 0) {
            printf("hel-store %s\n", HEL_STORE_VERSION);
            return 0;
        }

        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: hel-store [--version] [--help]\n"
                   "Helwan Software Store - graphical frontend for pacman.\n"
                   "Log: ~/.local/state/hel-store/operations.log\n");
            return 0;
        }
    }

    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);

    gtk_init(&argc, &argv);

    /* Single instance: a second launch just raises the first window. */
    GError *app_error = NULL;
    GApplication *app = g_application_new(
        "org.helwanlinux.Store",
#if GLIB_CHECK_VERSION(2, 74, 0)
        G_APPLICATION_DEFAULT_FLAGS
#else
        G_APPLICATION_FLAGS_NONE
#endif
    );

    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);

    if (!g_application_register(app, NULL, &app_error)) {
        g_warning("Single-instance check unavailable: %s",
                  app_error ? app_error->message : "unknown error");
        g_clear_error(&app_error);

    } else if (g_application_get_is_remote(app)) {
        g_application_activate(app);
        g_object_unref(app);
        return 0;
    }

    if (!backend_init()) {
        fprintf(stderr, "Failed to initialize alpm backend.\n");
        return 1;
    }

    char *icon = hel_data_path("hel-store.png");
    GError *error = NULL;

    if (!gtk_window_set_default_icon_from_file(icon, &error)) {
        fprintf(stderr, "Warning: Failed to load default app icon: %s\n",
                error ? error->message : "Unknown error");
        g_clear_error(&error);
    }

    g_free(icon);

    ui_window_show(argc, argv);

    backend_cleanup();
    g_object_unref(app);

    return 0;
}
