#ifndef UI_H
#define UI_H

#include <gtk/gtk.h>

void ui_window_show(int argc, char *argv[]);
void ui_window_present(void);

/* count = updates found by the (online) check run by the tray. */
void ui_window_update_update_status(int update_count);

void ui_about_dialog_show(GtkWindow *parent);

void tray_init(void);
void tray_cleanup(void);
void tray_check_updates_now(void);

/* TRUE when a StatusNotifier host exists, i.e. hiding to the tray is safe. */
gboolean tray_host_available(void);

#endif
