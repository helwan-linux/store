#include "ui.h"
#include "backend_alpm.h"
#include "async_loader.h"

#include <glib/gi18n.h>
#include <gtk/gtk.h>
#include <libayatana-appindicator/app-indicator.h>

static AppIndicator *tray_indicator = NULL;
static guint update_check_timer = 0;
static int last_update_count = -1;
static gboolean check_running = FALSE;


/* =========================================================
 * Helpers
 * ========================================================= */

static char *updates_text(int n)
{
    return g_strdup_printf(
        ngettext("%d system update is available.",
                 "%d system updates are available.", n), n);
}

static void show_update_notification(int update_count)
{
    if (!g_find_program_in_path("notify-send"))
        return;

    char *message = updates_text(update_count);
    char *argv[] = {
        "notify-send", "--app-name=Helwan Store", "--icon=hel-store",
        _("Helwan Store"), message, NULL
    };
    GError *error = NULL;

    if (!g_spawn_async(NULL, argv, NULL,
                       G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                       G_SPAWN_STDERR_TO_DEV_NULL,
                       NULL, NULL, NULL, &error)) {
        g_warning("Could not send update notification: %s", error->message);
        g_error_free(error);
    }

    g_free(message);
}

gboolean tray_host_available(void)
{
    if (!tray_indicator)
        return FALSE;

    GError *error = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);

    if (!bus) {
        g_clear_error(&error);
        return FALSE;
    }

    static const char *const watchers[] = {
        "org.kde.StatusNotifierWatcher",
        "org.freedesktop.StatusNotifierWatcher",
        NULL
    };
    gboolean found = FALSE;

    for (int i = 0; watchers[i] && !found; i++) {
        GVariant *reply = g_dbus_connection_call_sync(
            bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
            "org.freedesktop.DBus", "NameHasOwner",
            g_variant_new("(s)", watchers[i]), G_VARIANT_TYPE("(b)"),
            G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &error);

        if (reply) {
            g_variant_get(reply, "(b)", &found);
            g_variant_unref(reply);
        } else {
            g_clear_error(&error);
        }
    }

    g_object_unref(bus);

    return found;
}


/* =========================================================
 * Menu
 * ========================================================= */

static void on_open_store(GtkMenuItem *item, gpointer user_data)
{
    (void)item;
    (void)user_data;
    ui_window_present();
}

static gboolean update_check_callback(gpointer user_data);

static void on_check_updates(GtkMenuItem *item, gpointer user_data)
{
    (void)item;
    (void)user_data;
    update_check_callback(NULL);
    ui_window_present();
}

static void on_exit_store(GtkMenuItem *item, gpointer user_data)
{
    (void)item;
    (void)user_data;
    tray_cleanup();
    gtk_main_quit();
}

static GtkWidget *create_tray_menu(void)
{
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *open_item = gtk_menu_item_new_with_label(_("Open Helwan Store"));
    GtkWidget *check_item = gtk_menu_item_new_with_label(_("Check for Updates"));
    GtkWidget *exit_item = gtk_menu_item_new_with_label(_("Exit"));

    g_signal_connect(open_item, "activate", G_CALLBACK(on_open_store), NULL);
    g_signal_connect(check_item, "activate", G_CALLBACK(on_check_updates), NULL);
    g_signal_connect(exit_item, "activate", G_CALLBACK(on_exit_store), NULL);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_item);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), check_item);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), exit_item);
    gtk_widget_show_all(menu);

    return menu;
}


/* =========================================================
 * Icon state
 * ========================================================= */

static void set_tray_status(int update_count)
{
    if (!tray_indicator)
        return;

    if (update_count <= 0) {
        app_indicator_set_icon_full(tray_indicator, "hel-store", "Helwan Software Store");
        app_indicator_set_title(tray_indicator, _("Helwan Store"));
        return;
    }

    GtkIconTheme *theme = gtk_icon_theme_get_default();
    const char *icon = "hel-store";

    if (gtk_icon_theme_has_icon(theme, "software-update-available"))
        icon = "software-update-available";
    else if (gtk_icon_theme_has_icon(theme, "system-software-update"))
        icon = "system-software-update";

    app_indicator_set_icon_full(tray_indicator, icon, "System updates available");

    char *text = updates_text(update_count);
    char *title = g_strdup_printf("%s - %s", _("Helwan Store"), text);

    app_indicator_set_title(tray_indicator, title);

    g_free(title);
    g_free(text);
}


/* =========================================================
 * Update check (worker thread, never blocks the UI)
 * ========================================================= */

typedef struct {
    int count;
} CheckJob;

static void check_worker(void *data)
{
    CheckJob *job = data;

    /*
     * checkupdates (pacman-contrib) syncs a private copy of the databases, so
     * the count is current without root. If it is not installed, fall back to
     * what the local (possibly stale) databases say.
     */
    int n = backend_checkupdates_count();

    if (n < 0)
        n = backend_get_update_count();

    job->count = n;
}

static void check_finished(void *data)
{
    CheckJob *job = data;
    int n = job->count;

    g_free(job);
    check_running = FALSE;

    if (!tray_indicator)
        return;

    set_tray_status(n);

    /* Notify only when the number changes. */
    if (n > 0 && n != last_update_count)
        show_update_notification(n);

    last_update_count = n;
    ui_window_update_update_status(n);
}

static gboolean update_check_callback(gpointer user_data)
{
    (void)user_data;

    if (!tray_indicator || check_running)
        return G_SOURCE_CONTINUE;

    check_running = TRUE;
    async_run(check_worker, check_finished, g_new0(CheckJob, 1));

    return G_SOURCE_CONTINUE;
}

void tray_check_updates_now(void)
{
    update_check_callback(NULL);
}


/* =========================================================
 * Init / cleanup
 * ========================================================= */

void tray_init(void)
{
    if (tray_indicator)
        return;

    tray_indicator = app_indicator_new(
        "helwan-store", "hel-store",
        APP_INDICATOR_CATEGORY_APPLICATION_STATUS);

    if (!tray_indicator) {
        g_warning("Failed to create Helwan Store AppIndicator.");
        return;
    }

    app_indicator_set_status(tray_indicator, APP_INDICATOR_STATUS_ACTIVE);
    app_indicator_set_menu(tray_indicator, GTK_MENU(create_tray_menu()));

    last_update_count = -1;
    tray_check_updates_now();

    /* every 30 minutes */
    update_check_timer = g_timeout_add_seconds(1800, update_check_callback, NULL);
}

void tray_cleanup(void)
{
    if (update_check_timer != 0) {
        g_source_remove(update_check_timer);
        update_check_timer = 0;
    }

    if (tray_indicator) {
        app_indicator_set_status(tray_indicator, APP_INDICATOR_STATUS_PASSIVE);
        g_object_unref(tray_indicator);
        tray_indicator = NULL;
    }

    last_update_count = -1;
}
