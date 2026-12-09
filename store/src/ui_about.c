#include "ui.h"
#include "icon_manager.h"

#include <glib/gi18n.h>

#ifndef HEL_STORE_VERSION
#define HEL_STORE_VERSION "1.1.0"
#endif

void ui_about_dialog_show(GtkWindow *parent)
{
    GtkWidget *dialog = gtk_about_dialog_new();

    gtk_window_set_transient_for(GTK_WINDOW(dialog), parent);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);

    gtk_about_dialog_set_program_name(GTK_ABOUT_DIALOG(dialog), _("Helwan Software Store"));
    gtk_about_dialog_set_version(GTK_ABOUT_DIALOG(dialog), HEL_STORE_VERSION);
    gtk_about_dialog_set_comments(GTK_ABOUT_DIALOG(dialog),
                                  _("Package center for Helwan Linux"));
    gtk_about_dialog_set_copyright(GTK_ABOUT_DIALOG(dialog),
                                   "Copyright © 2026 Saeed Badreldin");
    gtk_about_dialog_set_license_type(GTK_ABOUT_DIALOG(dialog), GTK_LICENSE_GPL_3_0);
    gtk_about_dialog_set_website(GTK_ABOUT_DIALOG(dialog),
                                "https://github.com/helwan-linux/store");

    GdkPixbuf *logo = icon_manager_load_about_logo("data/about-logo.png");

    if (logo) {
        gtk_about_dialog_set_logo(GTK_ABOUT_DIALOG(dialog), logo);
        g_object_unref(logo);
    }

    g_signal_connect(dialog, "response", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_widget_show_all(dialog);
}
