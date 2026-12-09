/*
 * ui_window.c - main window of Helwan Software Store (GTK3).
 *
 * Design notes
 *  - The package list is loaded in a worker thread and shown through a
 *    one-column GtkListStore that holds PackageInfo pointers. Cells are
 *    rendered with cell-data functions, so filtering/sorting 15k+ rows never
 *    allocates strings.
 *  - Install/remove show a dry-run preview (what will be added/removed and
 *    how big) before anything privileged runs.
 *  - Backend callbacks arrive from a worker thread and are forwarded with
 *    g_idle_add before touching any widget.
 */
#define _GNU_SOURCE

#include "ui.h"
#include "async_loader.h"
#include "backend_alpm.h"
#include "icon_manager.h"
#include "logic.h"
#include "paths.h"

#include <glib/gi18n.h>
#include <gtk/gtk.h>
#include <string.h>
#include <strings.h>

enum { RESP_UPGRADE_FIRST = 1001 };

typedef enum {
    COLUMN_NAME,
    COLUMN_VERSION,
    COLUMN_DESC,
    COLUMN_REPO,
    COLUMN_STATUS
} Column;

typedef enum {
    OP_INSTALL,
    OP_REMOVE,
    OP_REFRESH,
    OP_UPGRADE
} OperationType;

typedef struct {
    OperationType type;
    char *package_name;
    int result;
} OperationData;

typedef struct {
    char *stage;
    int percent;
} ProgressUpdate;

/* Same order as the CAT_* bits in logic.h. Marked for translation. */
static const char *const category_names[LOGIC_CATEGORY_COUNT] = {
    N_("Multimedia"), N_("Games"), N_("Development"), N_("System Tools"),
    N_("Internet"), N_("Office"), N_("Graphics")
};


/* =========================================================
 * State
 * ========================================================= */

static GtkWidget *main_window = NULL;
static GtkWidget *tree_view = NULL;
static GtkWidget *search_entry = NULL;
static GtkWidget *cat_combo = NULL;
static GtkWidget *repo_combo = NULL;
static GtkWidget *updates_btn = NULL;
static GtkWidget *refresh_btn = NULL;
static GtkWidget *upgrade_btn = NULL;
static GtkWidget *install_btn = NULL;
static GtkWidget *remove_btn = NULL;
static GtkWidget *details_btn = NULL;
static GtkWidget *update_status_label = NULL;
static GtkWidget *count_label = NULL;
static GtkWidget *progress_label = NULL;
static GtkWidget *progress_bar = NULL;
static GtkWidget *output_expander = NULL;
static GtkWidget *output_view = NULL;

static GtkTextBuffer *output_buffer = NULL;
static GtkTextMark *output_end_mark = NULL;
static GtkTreeModelFilter *filter_model = NULL;

static GList *package_list = NULL;
static GHashTable *package_index = NULL;   /* name -> PackageInfo* */
static guint total_packages = 0;

/* filters (cached so the visible-func never touches widgets) */
static char **search_terms = NULL;
static guint filter_category = 0;
static char *filter_repo = NULL;
static gboolean show_updates_only = FALSE;

static gboolean operation_running = FALSE;
static gboolean loading = FALSE;
static GString *op_output = NULL;

static int online_updates = -1;   /* from the tray check, -1 = unknown */
static int local_updates = -1;    /* from the loaded package list       */

static void start_reload(void);
static void on_upgrade_clicked(GtkWidget *w, gpointer data);


/* =========================================================
 * Small helpers
 * ========================================================= */

static void show_message(GtkMessageType type, const char *primary,
                         const char *secondary)
{
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(main_window), GTK_DIALOG_MODAL, type,
        GTK_BUTTONS_CLOSE, "%s", primary);

    if (secondary && *secondary)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
                                                 "%s", secondary);

    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

/* Last n lines of text. Free with g_free(). */
static char *tail_lines(const char *text, int n)
{
    if (!text || !*text)
        return g_strdup("");

    const char *end = text + strlen(text);

    while (end > text && end[-1] == '\n')
        end--;

    const char *p = end;
    int lines = 0;

    while (p > text) {
        if (p[-1] == '\n' && ++lines >= n)
            break;
        p--;
    }

    return g_strndup(p, (gsize)(end - p));
}

static int pending_updates(void)
{
    int n = online_updates > local_updates ? online_updates : local_updates;

    return n > 0 ? n : 0;
}

static PackageInfo *lookup_package(const char *name)
{
    return (name && package_index) ? g_hash_table_lookup(package_index, name) : NULL;
}

/* Name of the selected row, or NULL. Free with g_free(). */
static char *selected_name(void)
{
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree_view));
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    PackageInfo *info = NULL;

    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return NULL;

    gtk_tree_model_get(model, &iter, 0, &info, -1);

    return info ? g_strdup(info->name) : NULL;
}


/* =========================================================
 * Styling
 * ========================================================= */

static void apply_custom_stylesheet(void)
{
    char *path = hel_data_path("style.css");
    GtkCssProvider *provider = gtk_css_provider_new();
    GError *error = NULL;

    if (!gtk_css_provider_load_from_path(provider, path, &error)) {
        g_warning("Could not load CSS file %s: %s", path,
                  error ? error->message : "unknown error");
        g_clear_error(&error);
    } else {
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }

    g_object_unref(provider);
    g_free(path);
}


/* =========================================================
 * Status labels
 * ========================================================= */

static void update_count_label(void)
{
    if (!count_label)
        return;

    if (loading) {
        gtk_label_set_text(GTK_LABEL(count_label), _("Loading packages..."));
        return;
    }

    guint shown = filter_model
        ? (guint)gtk_tree_model_iter_n_children(GTK_TREE_MODEL(filter_model), NULL)
        : 0;
    char *text = g_strdup_printf(_("Showing %u of %u packages"), shown, total_packages);

    gtk_label_set_text(GTK_LABEL(count_label), text);
    g_free(text);
}

static void refresh_update_label(void)
{
    if (!update_status_label)
        return;

    if (online_updates < 0 && local_updates < 0) {
        gtk_label_set_text(GTK_LABEL(update_status_label),
                           _("Checking for system updates..."));
        return;
    }

    int n = pending_updates();

    if (n <= 0) {
        gtk_label_set_text(GTK_LABEL(update_status_label), _("System is up to date."));
        return;
    }

    char *text = g_strdup_printf(
        ngettext("%d system update is available.",
                 "%d system updates are available.", n), n);

    if (online_updates > local_updates) {
        char *full = g_strdup_printf("%s %s", text,
                                     _("Press Refresh to update the package list."));

        g_free(text);
        text = full;
    }

    gtk_label_set_text(GTK_LABEL(update_status_label), text);
    g_free(text);
}

void ui_window_update_update_status(int update_count)
{
    online_updates = update_count;
    refresh_update_label();
}

void ui_window_present(void)
{
    if (!main_window)
        return;

    gtk_widget_show(main_window);
    gtk_window_present(GTK_WINDOW(main_window));
}


/* =========================================================
 * Filtering and sorting
 * ========================================================= */

static gboolean package_visible(GtkTreeModel *model, GtkTreeIter *iter,
                                gpointer user_data)
{
    PackageInfo *info = NULL;

    (void)user_data;
    gtk_tree_model_get(model, iter, 0, &info, -1);

    if (!info)
        return FALSE;

    if (show_updates_only && !info->update)
        return FALSE;

    if (filter_category && !(info->categories & filter_category))
        return FALSE;

    if (filter_repo && strcmp(info->repo, filter_repo) != 0)
        return FALSE;

    if (search_terms) {
        for (int i = 0; search_terms[i]; i++) {
            if (!strcasestr(info->name, search_terms[i]) &&
                !(info->desc && strcasestr(info->desc, search_terms[i])))
                return FALSE;
        }
    }

    return TRUE;
}

static void refilter(void)
{
    if (filter_model)
        gtk_tree_model_filter_refilter(filter_model);

    update_count_label();
}

static void set_search_terms(const char *text)
{
    g_strfreev(search_terms);
    search_terms = NULL;

    if (!text)
        return;

    char **parts = g_strsplit_set(text, " \t", -1);
    GPtrArray *terms = g_ptr_array_new();

    for (int i = 0; parts[i]; i++) {
        if (*parts[i])
            g_ptr_array_add(terms, g_strdup(parts[i]));
    }

    g_strfreev(parts);

    if (terms->len > 0) {
        g_ptr_array_add(terms, NULL);
        search_terms = (char **)g_ptr_array_free(terms, FALSE);
    } else {
        g_ptr_array_free(terms, TRUE);
    }
}

static int status_rank(const PackageInfo *p)
{
    return p->update ? 0 : (p->installed ? 1 : 2);
}

static gint sort_func(GtkTreeModel *model, GtkTreeIter *a, GtkTreeIter *b,
                      gpointer user_data)
{
    PackageInfo *x = NULL, *y = NULL;
    int r = 0;

    gtk_tree_model_get(model, a, 0, &x, -1);
    gtk_tree_model_get(model, b, 0, &y, -1);

    if (!x || !y)
        return (x ? 1 : 0) - (y ? 1 : 0);

    switch (GPOINTER_TO_INT(user_data)) {
    case COLUMN_VERSION:
        r = strcmp(x->version, y->version);
        break;
    case COLUMN_DESC:
        r = g_utf8_collate(x->desc ? x->desc : "", y->desc ? y->desc : "");
        break;
    case COLUMN_REPO:
        r = strcmp(x->repo, y->repo);
        break;
    case COLUMN_STATUS:
        r = status_rank(x) - status_rank(y);
        break;
    default:
        break;
    }

    if (r == 0)
        r = strcmp(x->name, y->name);

    return r;
}


/* =========================================================
 * Cell rendering
 * ========================================================= */

static void cell_data_func(GtkTreeViewColumn *col, GtkCellRenderer *cell,
                           GtkTreeModel *model, GtkTreeIter *iter,
                           gpointer user_data)
{
    PackageInfo *info = NULL;

    (void)col;
    gtk_tree_model_get(model, iter, 0, &info, -1);

    if (!info)
        return;

    switch (GPOINTER_TO_INT(user_data)) {
    case COLUMN_NAME:
        g_object_set(cell, "text", info->name, NULL);
        break;

    case COLUMN_VERSION:
        if (info->update && info->installed_version) {
            char *v = g_strdup_printf("%s → %s", info->installed_version, info->version);

            g_object_set(cell, "text", v, NULL);
            g_free(v);
        } else {
            g_object_set(cell, "text",
                         info->installed_version ? info->installed_version : info->version,
                         NULL);
        }
        break;

    case COLUMN_DESC:
        g_object_set(cell, "text", info->desc ? info->desc : _("No description"), NULL);
        break;

    case COLUMN_REPO:
        g_object_set(cell, "text", info->repo, NULL);
        break;

    case COLUMN_STATUS: {
        const char *text, *color;

        if (info->update) {
            text = _("Update Available");
            color = "#ffc857";
        } else if (info->installed) {
            text = _("Installed");
            color = "#5fd38d";
        } else {
            text = _("Not Installed");
            color = "#9fb3c8";
        }

        /* keep the theme's contrast on the selected row */
        GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree_view));
        gboolean selected = gtk_tree_selection_iter_is_selected(sel, iter);

        g_object_set(cell, "text", text, "foreground", color,
                     "foreground-set", !selected, NULL);
        break;
    }

    default:
        break;
    }
}

static GtkTreeViewColumn *add_column(const char *title, Column which, int width,
                                     gboolean expand)
{
    GtkCellRenderer *renderer = gtk_cell_renderer_text_new();

    g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, NULL);

    GtkTreeViewColumn *col = gtk_tree_view_column_new();

    gtk_tree_view_column_set_title(col, title);
    gtk_tree_view_column_pack_start(col, renderer, TRUE);
    gtk_tree_view_column_set_cell_data_func(col, renderer, cell_data_func,
                                            GINT_TO_POINTER(which), NULL);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, width);
    gtk_tree_view_column_set_resizable(col, TRUE);
    gtk_tree_view_column_set_expand(col, expand);
    gtk_tree_view_column_set_sort_column_id(col, (int)which);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree_view), col);

    return col;
}


/* =========================================================
 * Buttons state / busy state
 * ========================================================= */

static void update_action_buttons(void)
{
    gboolean idle = !operation_running && !loading;
    char *name = selected_name();
    PackageInfo *info = lookup_package(name);

    gtk_widget_set_sensitive(details_btn, idle && info != NULL);
    gtk_widget_set_sensitive(install_btn, idle && info && !info->installed);
    gtk_widget_set_sensitive(remove_btn, idle && info && info->installed);

    g_free(name);
}

static void set_controls_sensitive(gboolean sensitive)
{
    gtk_widget_set_sensitive(search_entry, sensitive);
    gtk_widget_set_sensitive(cat_combo, sensitive);
    gtk_widget_set_sensitive(repo_combo, sensitive);
    gtk_widget_set_sensitive(updates_btn, sensitive);
    gtk_widget_set_sensitive(refresh_btn, sensitive);
    gtk_widget_set_sensitive(upgrade_btn, sensitive);
}

static void update_status_widgets(const char *message, int percent)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;

    char *text = g_strdup_printf("%d%%", percent);

    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_bar), percent / 100.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_bar), text);
    g_free(text);

    if (message && *message)
        gtk_label_set_text(GTK_LABEL(progress_label), message);
}

static void set_operation_state(gboolean running, const char *message)
{
    operation_running = running;

    set_controls_sensitive(!running && !loading);

    if (running) {
        gtk_label_set_text(GTK_LABEL(progress_label), message ? message : _("Working..."));
        update_status_widgets(NULL, 0);
        gtk_expander_set_expanded(GTK_EXPANDER(output_expander), FALSE);
        gtk_widget_show(progress_label);
        gtk_widget_show(progress_bar);
        gtk_widget_show(output_expander);
    } else {
        gtk_widget_hide(progress_label);
        gtk_widget_hide(progress_bar);
        gtk_widget_hide(output_expander);
    }

    update_action_buttons();
}


/* =========================================================
 * Backend callbacks (worker thread -> main thread)
 * ========================================================= */

static gboolean apply_progress_update(gpointer data)
{
    ProgressUpdate *u = data;

    if (operation_running)
        update_status_widgets(u->stage, u->percent);

    g_free(u->stage);
    g_free(u);

    return G_SOURCE_REMOVE;
}

static void backend_progress_callback(const char *stage, const char *package_name,
                                      int percent, void *user_data)
{
    ProgressUpdate *u = g_new0(ProgressUpdate, 1);

    (void)package_name;
    (void)user_data;

    u->stage = g_strdup(stage ? stage : "");
    u->percent = percent;
    g_idle_add(apply_progress_update, u);
}

static gboolean apply_output_update(gpointer data)
{
    char *line = data;

    if (op_output) {
        g_string_append(op_output, line);
        g_string_append_c(op_output, '\n');
    }

    if (operation_running && output_buffer) {
        GtkTextIter end;

        gtk_text_buffer_get_end_iter(output_buffer, &end);
        gtk_text_buffer_insert(output_buffer, &end, line, -1);
        gtk_text_buffer_insert(output_buffer, &end, "\n", -1);

        if (output_end_mark)
            gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(output_view),
                                               output_end_mark);
    }

    g_free(line);

    return G_SOURCE_REMOVE;
}

static void backend_output_callback(const char *output, void *user_data)
{
    (void)user_data;

    if (output && *output)
        g_idle_add(apply_output_update, g_strdup(output));
}


/* =========================================================
 * Package list loading (worker thread)
 * ========================================================= */

typedef struct {
    GList *list;
} LoadJob;

static void load_worker(void *data)
{
    LoadJob *job = data;

    job->list = backend_get_all_packages();
}

static void load_finished(void *data)
{
    LoadJob *job = data;
    GList *old = package_list;

    package_list = job->list;
    g_free(job);

    if (package_index)
        g_hash_table_destroy(package_index);

    package_index = g_hash_table_new(g_str_hash, g_str_equal);

    GtkListStore *store = gtk_list_store_new(1, G_TYPE_POINTER);
    int updates = 0;

    total_packages = 0;

    for (GList *l = package_list; l; l = l->next) {
        PackageInfo *info = l->data;

        gtk_list_store_insert_with_values(store, NULL, -1, 0, info, -1);
        g_hash_table_insert(package_index, info->name, info);
        total_packages++;

        if (info->update)
            updates++;
    }

    GtkTreeModel *filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(store), NULL);

    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(filter),
                                           package_visible, NULL, NULL);

    GtkTreeModel *sort = gtk_tree_model_sort_new_with_model(filter);

    for (int c = COLUMN_NAME; c <= COLUMN_STATUS; c++)
        gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(sort), c, sort_func,
                                        GINT_TO_POINTER(c), NULL);

    gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(sort), COLUMN_NAME,
                                         GTK_SORT_ASCENDING);

    filter_model = GTK_TREE_MODEL_FILTER(filter);

    /* the view now owns sort -> filter -> store; the old chain dies here */
    gtk_tree_view_set_model(GTK_TREE_VIEW(tree_view), sort);

    g_object_unref(sort);
    g_object_unref(filter);
    g_object_unref(store);

    backend_free_package_list(old);

    loading = FALSE;
    local_updates = updates;

    set_controls_sensitive(!operation_running);
    refresh_update_label();
    update_count_label();
    update_action_buttons();

    if (total_packages == 0)
        gtk_label_set_text(GTK_LABEL(count_label),
                           _("No packages found. Check /etc/pacman.conf and press Refresh."));
}

static void start_reload(void)
{
    if (loading)
        return;

    loading = TRUE;

    set_controls_sensitive(FALSE);
    update_count_label();
    update_action_buttons();

    async_run(load_worker, load_finished, g_new0(LoadJob, 1));
}


/* =========================================================
 * Package details dialog
 * ========================================================= */

static void add_row(GtkWidget *grid, int *row, const char *label,
                    const char *value, gboolean link)
{
    if (!value || !*value)
        return;

    GtkWidget *key = gtk_label_new(label);
    GtkWidget *val = gtk_label_new(NULL);

    gtk_widget_set_halign(key, GTK_ALIGN_END);
    gtk_widget_set_valign(key, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(key), "detail-key");

    if (link && (g_str_has_prefix(value, "http://") || g_str_has_prefix(value, "https://"))) {
        char *esc = g_markup_escape_text(value, -1);
        char *markup = g_strdup_printf("<a href=\"%s\">%s</a>", esc, esc);

        gtk_label_set_markup(GTK_LABEL(val), markup);
        g_free(markup);
        g_free(esc);
    } else {
        gtk_label_set_text(GTK_LABEL(val), value);
    }

    gtk_label_set_xalign(GTK_LABEL(val), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(val), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(val), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(val), 70);
    gtk_label_set_selectable(GTK_LABEL(val), TRUE);
    gtk_widget_set_hexpand(val, TRUE);
    gtk_widget_set_valign(val, GTK_ALIGN_START);

    gtk_grid_attach(GTK_GRID(grid), key, 0, *row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), val, 1, *row, 1, 1);
    (*row)++;
}

static void show_package_details(const char *name)
{
    PackageDetails *d = backend_get_package_details(name);

    if (!d) {
        show_message(GTK_MESSAGE_ERROR, _("Package details are not available."), name);
        return;
    }

    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        _("Package Details"), GTK_WINDOW(main_window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("Close"), GTK_RESPONSE_CLOSE, NULL);

    gtk_window_set_default_size(GTK_WINDOW(dialog), 640, 520);

    GtkWidget *scrolled = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *grid = gtk_grid_new();
    int row = 0;

    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scrolled, TRUE);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_widget_set_margin_start(grid, 18);
    gtk_widget_set_margin_end(grid, 18);
    gtk_widget_set_margin_top(grid, 14);
    gtk_widget_set_margin_bottom(grid, 14);

    char *version;
    const char *status;

    if (d->installed && d->update) {
        version = g_strdup_printf("%s → %s", d->installed_version, d->version);
        status = _("Update Available");
    } else if (d->installed) {
        version = g_strdup(d->installed_version ? d->installed_version : d->version);
        status = _("Installed");
    } else {
        version = g_strdup(d->version);
        status = _("Not Installed");
    }

    char *dl = d->download_size > 0 ? logic_format_size(d->download_size) : NULL;
    char *inst = d->installed_size > 0 ? logic_format_size(d->installed_size) : NULL;
    const char *reason = NULL;

    if (d->reason)
        reason = strcmp(d->reason, "explicit") == 0
            ? _("Explicitly installed") : _("Installed as a dependency");

    add_row(grid, &row, _("Package:"), d->name, FALSE);
    add_row(grid, &row, _("Version:"), version, FALSE);
    add_row(grid, &row, _("Repository:"), d->repo, FALSE);
    add_row(grid, &row, _("Status:"), status, FALSE);
    add_row(grid, &row, _("Description:"), d->desc, FALSE);
    add_row(grid, &row, _("URL:"), d->url, TRUE);
    add_row(grid, &row, _("Licenses:"), d->licenses, FALSE);
    add_row(grid, &row, _("Groups:"), d->groups, FALSE);
    add_row(grid, &row, _("Download size:"), dl, FALSE);
    add_row(grid, &row, _("Installed size:"), inst, FALSE);
    add_row(grid, &row, _("Install reason:"), reason, FALSE);
    add_row(grid, &row, _("Depends on:"), d->depends, FALSE);
    add_row(grid, &row, _("Optional dependencies:"), d->optdepends, FALSE);
    add_row(grid, &row, _("Required by:"), d->required_by, FALSE);
    add_row(grid, &row, _("Provides:"), d->provides, FALSE);
    add_row(grid, &row, _("Packager:"), d->packager, FALSE);
    add_row(grid, &row, _("Build date:"), d->build_date, FALSE);

    gtk_container_add(GTK_CONTAINER(scrolled), grid);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),
                       scrolled, TRUE, TRUE, 0);
    gtk_widget_show_all(dialog);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);

    g_free(version);
    g_free(dl);
    g_free(inst);
    backend_package_details_free(d);
}


/* =========================================================
 * Confirmation dialog with dry-run preview
 * ========================================================= */

static int confirm_preview(const char *title, PackagePreview *pv,
                           gboolean removal, const char *confirm_label,
                           gboolean offer_upgrade)
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        title, GTK_WINDOW(main_window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("Cancel"), GTK_RESPONSE_CANCEL, NULL);

    if (offer_upgrade)
        gtk_dialog_add_button(GTK_DIALOG(dialog), _("Upgrade System First"),
                              RESP_UPGRADE_FIRST);

    GtkWidget *ok = gtk_dialog_add_button(GTK_DIALOG(dialog), confirm_label,
                                          GTK_RESPONSE_ACCEPT);

    gtk_style_context_add_class(gtk_widget_get_style_context(ok),
                                removal ? "destructive-action" : "suggested-action");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog),
                                    removal ? GTK_RESPONSE_CANCEL : GTK_RESPONSE_ACCEPT);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 600, 440);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);

    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 10);

    guint count = g_list_length(pv->items);
    char *heading = g_strdup_printf(
        removal
            ? ngettext("%u package will be removed:", "%u packages will be removed:", count)
            : ngettext("%u package will be installed:", "%u packages will be installed:", count),
        count);
    GtkWidget *heading_label = gtk_label_new(heading);

    gtk_label_set_xalign(GTK_LABEL(heading_label), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(heading_label), "dialog-heading");
    gtk_box_pack_start(GTK_BOX(box), heading_label, FALSE, FALSE, 0);
    g_free(heading);

    GtkListStore *list = gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING,
                                            G_TYPE_STRING, G_TYPE_STRING);

    for (GList *l = pv->items; l; l = l->next) {
        PreviewItem *it = l->data;
        gint64 size = removal ? it->installed_size : it->download_size;
        char *size_text = size > 0 ? logic_format_size(size) : g_strdup("");

        gtk_list_store_insert_with_values(list, NULL, -1,
            0, it->name, 1, it->version ? it->version : "",
            2, it->repo ? it->repo : "", 3, size_text, -1);
        g_free(size_text);
    }

    GtkWidget *view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(list));
    const char *titles[4] = { _("Package"), _("Version"), _("Repository"),
                              removal ? _("Installed size") : _("Download size") };

    for (int i = 0; i < 4; i++) {
        GtkCellRenderer *r = gtk_cell_renderer_text_new();
        GtkTreeViewColumn *c =
            gtk_tree_view_column_new_with_attributes(titles[i], r, "text", i, NULL);

        gtk_tree_view_column_set_resizable(c, TRUE);
        gtk_tree_view_column_set_expand(c, i == 0);
        gtk_tree_view_append_column(GTK_TREE_VIEW(view), c);
    }

    g_object_unref(list);

    GtkWidget *scrolled = gtk_scrolled_window_new(NULL, NULL);

    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scrolled), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(scrolled), view);
    gtk_box_pack_start(GTK_BOX(box), scrolled, TRUE, TRUE, 0);

    char *size_a = logic_format_size(removal ? pv->total_installed : pv->total_download);
    char *summary;

    if (removal) {
        summary = g_strdup_printf(_("Disk space freed: %s"), size_a);
    } else {
        char *size_b = logic_format_size(pv->total_installed);

        summary = g_strdup_printf(_("Download size: %s   •   Disk space used: %s"),
                                  size_a, size_b);
        g_free(size_b);
    }

    GtkWidget *summary_label = gtk_label_new(summary);

    gtk_label_set_xalign(GTK_LABEL(summary_label), 0.0f);
    gtk_box_pack_start(GTK_BOX(box), summary_label, FALSE, FALSE, 0);
    g_free(summary);
    g_free(size_a);

    if (removal && count > 1) {
        GtkWidget *note = gtk_label_new(
            _("Dependencies that nothing else needs are removed together with the package."));

        gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
        gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
        gtk_box_pack_start(GTK_BOX(box), note, FALSE, FALSE, 0);
    }

    if (offer_upgrade) {
        int n = pending_updates();
        char *w = g_strdup_printf(
            ngettext("Warning: %d system update is pending. Installing new software on an out-of-date system can break it (partial upgrade). Upgrading first is safer.",
                     "Warning: %d system updates are pending. Installing new software on an out-of-date system can break it (partial upgrade). Upgrading first is safer.", n),
            n);
        GtkWidget *warn = gtk_label_new(w);

        gtk_label_set_xalign(GTK_LABEL(warn), 0.0f);
        gtk_label_set_line_wrap(GTK_LABEL(warn), TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(warn), "warning-label");
        gtk_box_pack_start(GTK_BOX(box), warn, FALSE, FALSE, 0);
        g_free(w);
    }

    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),
                       box, TRUE, TRUE, 0);
    gtk_widget_show_all(dialog);

    int response = gtk_dialog_run(GTK_DIALOG(dialog));

    gtk_widget_destroy(dialog);

    return response;
}


/* =========================================================
 * Operations
 * ========================================================= */

static void operation_worker(void *data)
{
    OperationData *op = data;

    switch (op->type) {
    case OP_INSTALL: op->result = backend_install_package(op->package_name); break;
    case OP_REMOVE:  op->result = backend_remove_package(op->package_name); break;
    case OP_REFRESH: op->result = backend_refresh_databases(); break;
    case OP_UPGRADE: op->result = backend_upgrade_system(); break;
    }
}

static void operation_finished(void *data)
{
    OperationData *op = data;
    gboolean success = (op->result != 0);

    backend_set_progress_callback(NULL, NULL);
    backend_set_output_callback(NULL, NULL);
    set_operation_state(FALSE, NULL);

    const char *pkg = op->package_name ? op->package_name : "";
    char *primary = NULL;

    if (success) {
        switch (op->type) {
        case OP_INSTALL:
            primary = g_strdup_printf(_("Package '%s' was installed successfully."), pkg);
            break;
        case OP_REMOVE:
            primary = g_strdup_printf(_("Package '%s' was removed successfully."), pkg);
            break;
        case OP_REFRESH:
            primary = g_strdup(_("Package databases were refreshed successfully."));
            break;
        case OP_UPGRADE:
            primary = g_strdup(_("System upgrade completed successfully."));
            break;
        }

        show_message(GTK_MESSAGE_INFO, primary, NULL);

    } else {
        switch (op->type) {
        case OP_INSTALL:
            primary = g_strdup_printf(_("Failed to install package '%s'."), pkg);
            break;
        case OP_REMOVE:
            primary = g_strdup_printf(_("Failed to remove package '%s'."), pkg);
            break;
        case OP_REFRESH:
            primary = g_strdup(_("Failed to refresh package databases."));
            break;
        case OP_UPGRADE:
            primary = g_strdup(_("System upgrade failed."));
            break;
        }

        char *tail = tail_lines(op_output ? op_output->str : "", 12);
        char *secondary = g_strdup_printf(_("Pacman message:\n%s\n\nFull log: %s"),
                                          *tail ? tail : _("(no output)"),
                                          backend_log_path());

        show_message(GTK_MESSAGE_ERROR, primary, secondary);

        g_free(secondary);
        g_free(tail);
    }

    g_free(primary);
    g_free(op->package_name);
    g_free(op);

    /* State may have changed even on failure. */
    start_reload();
    tray_check_updates_now();
}

static void start_operation(OperationType type, const char *package_name)
{
    if (operation_running)
        return;

    OperationData *op = g_new0(OperationData, 1);
    const char *message = NULL;

    op->type = type;
    op->package_name = g_strdup(package_name);

    switch (type) {
    case OP_INSTALL: message = _("Installing..."); break;
    case OP_REMOVE:  message = _("Removing..."); break;
    case OP_REFRESH: message = _("Refreshing package databases..."); break;
    case OP_UPGRADE: message = _("Upgrading system..."); break;
    }

    g_string_truncate(op_output, 0);
    gtk_text_buffer_set_text(output_buffer, "", -1);

    backend_set_progress_callback(backend_progress_callback, NULL);
    backend_set_output_callback(backend_output_callback, NULL);

    set_operation_state(TRUE, message);
    async_run(operation_worker, operation_finished, op);
}


/* =========================================================
 * Button handlers
 * ========================================================= */

static void on_install_clicked(GtkWidget *w, gpointer data)
{
    char *name = selected_name();
    PackageInfo *info = lookup_package(name);

    (void)w;
    (void)data;

    if (!info || info->installed || operation_running) {
        g_free(name);
        return;
    }

    PackagePreview *pv = backend_preview_install(name);

    if (!pv->ok) {
        char *title = g_strdup_printf(_("Cannot install '%s'"), name);

        show_message(GTK_MESSAGE_WARNING, title, pv->message);
        g_free(title);
    } else {
        char *title = g_strdup_printf(_("Install '%s'?"), name);
        int r = confirm_preview(title, pv, FALSE, _("Install"), pending_updates() > 0);

        g_free(title);

        if (r == GTK_RESPONSE_ACCEPT)
            start_operation(OP_INSTALL, name);
        else if (r == RESP_UPGRADE_FIRST)
            on_upgrade_clicked(NULL, NULL);
    }

    backend_preview_free(pv);
    g_free(name);
}

static void on_remove_clicked(GtkWidget *w, gpointer data)
{
    char *name = selected_name();
    PackageInfo *info = lookup_package(name);

    (void)w;
    (void)data;

    if (!info || !info->installed || operation_running) {
        g_free(name);
        return;
    }

    PackagePreview *pv = backend_preview_remove(name);

    if (!pv->ok) {
        char *title = g_strdup_printf(
            pv->blocked ? _("'%s' cannot be removed") : _("Cannot remove '%s'"), name);

        show_message(pv->blocked ? GTK_MESSAGE_ERROR : GTK_MESSAGE_WARNING,
                     title, pv->message);
        g_free(title);
    } else {
        char *title = g_strdup_printf(_("Remove '%s'?"), name);
        int r = confirm_preview(title, pv, TRUE, _("Remove"), FALSE);

        g_free(title);

        if (r == GTK_RESPONSE_ACCEPT)
            start_operation(OP_REMOVE, name);
    }

    backend_preview_free(pv);
    g_free(name);
}

static void on_details_clicked(GtkWidget *w, gpointer data)
{
    char *name = selected_name();

    (void)w;
    (void)data;

    if (name && !operation_running)
        show_package_details(name);

    g_free(name);
}

static void on_row_activated(GtkTreeView *view, GtkTreePath *path,
                             GtkTreeViewColumn *col, gpointer data)
{
    (void)view;
    (void)path;
    (void)col;
    on_details_clicked(NULL, data);
}

static void on_refresh_clicked(GtkWidget *w, gpointer data)
{
    (void)w;
    (void)data;

    if (!operation_running && !loading)
        start_operation(OP_REFRESH, NULL);
}

static void on_upgrade_clicked(GtkWidget *w, gpointer data)
{
    (void)w;
    (void)data;

    if (operation_running || loading)
        return;

    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(main_window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_NONE, "%s", _("Upgrade the whole system now?"));

    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dialog), "%s",
        _("This runs a full system upgrade (pacman -Syu) and may download many "
          "packages. Keep your computer plugged in and do not turn it off "
          "until it finishes."));
    gtk_dialog_add_button(GTK_DIALOG(dialog), _("Cancel"), GTK_RESPONSE_CANCEL);

    GtkWidget *ok = gtk_dialog_add_button(GTK_DIALOG(dialog), _("Upgrade System"),
                                          GTK_RESPONSE_ACCEPT);

    gtk_style_context_add_class(gtk_widget_get_style_context(ok), "suggested-action");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);

    int r = gtk_dialog_run(GTK_DIALOG(dialog));

    gtk_widget_destroy(dialog);

    if (r == GTK_RESPONSE_ACCEPT)
        start_operation(OP_UPGRADE, NULL);
}

static void on_log_clicked(GtkWidget *w, gpointer data)
{
    const char *path = backend_log_path();
    GError *error = NULL;

    (void)w;
    (void)data;

    if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
        show_message(GTK_MESSAGE_INFO, _("No operations have been logged yet."), path);
        return;
    }

    char *uri = g_filename_to_uri(path, NULL, NULL);

    if (!uri || !g_app_info_launch_default_for_uri(uri, NULL, &error)) {
        show_message(GTK_MESSAGE_INFO, _("Operations log:"),
                     error ? error->message : path);
        g_clear_error(&error);
    }

    g_free(uri);
}

static void on_about_clicked(GtkWidget *w, gpointer data)
{
    (void)w;
    (void)data;
    ui_about_dialog_show(GTK_WINDOW(main_window));
}

static void on_search_changed(GtkSearchEntry *entry, gpointer data)
{
    (void)data;
    set_search_terms(gtk_entry_get_text(GTK_ENTRY(entry)));
    refilter();
}

static void on_category_changed(GtkComboBox *combo, gpointer data)
{
    int idx = gtk_combo_box_get_active(combo);

    (void)data;
    filter_category = idx <= 0 ? 0 : logic_category_bit(idx - 1);
    refilter();
}

static void on_repo_changed(GtkComboBox *combo, gpointer data)
{
    int idx = gtk_combo_box_get_active(combo);

    (void)data;
    g_free(filter_repo);
    filter_repo = NULL;

    if (idx > 0)
        filter_repo = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo));

    refilter();
}

static void on_updates_toggled(GtkToggleButton *button, gpointer data)
{
    (void)data;
    show_updates_only = gtk_toggle_button_get_active(button);
    refilter();
}

static void on_selection_changed(GtkTreeSelection *sel, gpointer data)
{
    (void)sel;
    (void)data;
    update_action_buttons();
}

static gboolean on_key_press(GtkWidget *w, GdkEventKey *event, gpointer data)
{
    (void)w;
    (void)data;

    if ((event->state & GDK_CONTROL_MASK) && event->keyval == GDK_KEY_f) {
        gtk_widget_grab_focus(search_entry);
        return TRUE;
    }

    return FALSE;
}

static gboolean on_window_delete(GtkWidget *widget, GdkEvent *event, gpointer data)
{
    (void)event;
    (void)data;

    /* Closing hides to the tray, but only when a tray really exists. */
    if (tray_host_available()) {
        gtk_widget_hide(widget);
        return TRUE;
    }

    if (operation_running) {
        show_message(GTK_MESSAGE_WARNING,
                     _("An operation is still running."),
                     _("Closing now could leave the package database in an inconsistent state. Please wait until it finishes."));
        return TRUE;
    }

    gtk_main_quit();
    return FALSE;
}


/* =========================================================
 * Window construction
 * ========================================================= */

static GtkWidget *make_button(const char *label, const char *name,
                              GCallback cb)
{
    GtkWidget *b = gtk_button_new_with_label(label);

    if (name)
        gtk_widget_set_name(b, name);

    g_signal_connect(b, "clicked", cb, NULL);

    return b;
}

static void set_side_margins(GtkWidget *w, int px)
{
    gtk_widget_set_margin_start(w, px);
    gtk_widget_set_margin_end(w, px);
}

void ui_window_show(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    op_output = g_string_new(NULL);

    apply_custom_stylesheet();

    main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(main_window), _("Helwan Software Store"));
    gtk_window_set_default_size(GTK_WINDOW(main_window), 1040, 700);
    gtk_window_set_position(GTK_WINDOW(main_window), GTK_WIN_POS_CENTER);
    icon_manager_init(GTK_WINDOW(main_window), "data/hel-store.png");

    g_signal_connect(main_window, "delete-event", G_CALLBACK(on_window_delete), NULL);
    g_signal_connect(main_window, "key-press-event", G_CALLBACK(on_key_press), NULL);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    gtk_container_add(GTK_CONTAINER(main_window), vbox);

    /* ---- title ---- */
    GtkWidget *title = gtk_label_new(NULL);
    char *title_markup = g_strdup_printf("<b>%s</b>", _("Helwan Software Store"));

    gtk_label_set_markup(GTK_LABEL(title), title_markup);
    g_free(title_markup);
    gtk_widget_set_name(title, "main-title");
    gtk_widget_set_margin_top(title, 10);
    gtk_widget_set_margin_bottom(title, 4);
    gtk_box_pack_start(GTK_BOX(vbox), title, FALSE, FALSE, 0);

    /* ---- controls ---- */
    GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    set_side_margins(controls, 15);
    gtk_widget_set_margin_top(controls, 6);
    gtk_widget_set_margin_bottom(controls, 6);
    gtk_box_pack_start(GTK_BOX(vbox), controls, FALSE, FALSE, 0);

    search_entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(search_entry),
                                   _("Search packages... (Ctrl+F)"));
    g_signal_connect(search_entry, "search-changed", G_CALLBACK(on_search_changed), NULL);
    gtk_box_pack_start(GTK_BOX(controls), search_entry, TRUE, TRUE, 0);

    cat_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cat_combo), _("All Categories"));

    for (int i = 0; i < LOGIC_CATEGORY_COUNT; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cat_combo),
                                       gettext(category_names[i]));

    gtk_combo_box_set_active(GTK_COMBO_BOX(cat_combo), 0);
    g_signal_connect(cat_combo, "changed", G_CALLBACK(on_category_changed), NULL);
    gtk_box_pack_start(GTK_BOX(controls), cat_combo, FALSE, FALSE, 0);

    repo_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(repo_combo), _("All Repositories"));

    GList *repos = backend_get_repo_names();

    for (GList *l = repos; l; l = l->next)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(repo_combo), l->data);

    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(repo_combo), "local");
    g_list_free_full(repos, g_free);

    gtk_combo_box_set_active(GTK_COMBO_BOX(repo_combo), 0);
    g_signal_connect(repo_combo, "changed", G_CALLBACK(on_repo_changed), NULL);
    gtk_box_pack_start(GTK_BOX(controls), repo_combo, FALSE, FALSE, 0);

    updates_btn = gtk_toggle_button_new_with_label(_("Updates only"));
    g_signal_connect(updates_btn, "toggled", G_CALLBACK(on_updates_toggled), NULL);
    gtk_box_pack_start(GTK_BOX(controls), updates_btn, FALSE, FALSE, 0);

    refresh_btn = make_button(_("Refresh"), NULL, G_CALLBACK(on_refresh_clicked));
    gtk_box_pack_start(GTK_BOX(controls), refresh_btn, FALSE, FALSE, 0);

    upgrade_btn = make_button(_("Upgrade System"), NULL, G_CALLBACK(on_upgrade_clicked));
    gtk_box_pack_start(GTK_BOX(controls), upgrade_btn, FALSE, FALSE, 0);

    /* ---- package list ---- */
    tree_view = gtk_tree_view_new();
    /* extra ref: the window may be destroyed before we clean up after gtk_main() */
    g_object_ref_sink(tree_view);
    gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(tree_view), TRUE);
    gtk_tree_view_set_enable_search(GTK_TREE_VIEW(tree_view), FALSE);
    gtk_tree_view_set_headers_clickable(GTK_TREE_VIEW(tree_view), TRUE);

    add_column(_("Package Name"), COLUMN_NAME, 230, FALSE);
    add_column(_("Version"), COLUMN_VERSION, 170, FALSE);
    add_column(_("Description"), COLUMN_DESC, 420, TRUE);
    add_column(_("Repository"), COLUMN_REPO, 100, FALSE);
    add_column(_("Status"), COLUMN_STATUS, 150, FALSE);

    g_signal_connect(tree_view, "row-activated", G_CALLBACK(on_row_activated), NULL);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree_view)),
                     "changed", G_CALLBACK(on_selection_changed), NULL);

    GtkWidget *scrolled = gtk_scrolled_window_new(NULL, NULL);

    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    set_side_margins(scrolled, 15);
    gtk_container_add(GTK_CONTAINER(scrolled), tree_view);
    gtk_box_pack_start(GTK_BOX(vbox), scrolled, TRUE, TRUE, 0);

    /* ---- status row ---- */
    GtkWidget *status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    set_side_margins(status_row, 15);
    gtk_widget_set_margin_top(status_row, 6);
    gtk_box_pack_start(GTK_BOX(vbox), status_row, FALSE, FALSE, 0);

    update_status_label = gtk_label_new(_("Checking for system updates..."));
    gtk_label_set_xalign(GTK_LABEL(update_status_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(update_status_label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_name(update_status_label, "status-line");
    gtk_box_pack_start(GTK_BOX(status_row), update_status_label, TRUE, TRUE, 0);

    count_label = gtk_label_new("");
    gtk_widget_set_name(count_label, "count-label");
    gtk_box_pack_end(GTK_BOX(status_row), count_label, FALSE, FALSE, 0);

    /* ---- progress area (hidden while idle) ---- */
    progress_label = gtk_label_new(_("Working..."));
    gtk_label_set_xalign(GTK_LABEL(progress_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(progress_label), PANGO_ELLIPSIZE_END);
    set_side_margins(progress_label, 15);
    gtk_widget_set_margin_top(progress_label, 6);
    gtk_widget_set_no_show_all(progress_label, TRUE);
    gtk_box_pack_start(GTK_BOX(vbox), progress_label, FALSE, FALSE, 0);

    progress_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress_bar), TRUE);
    set_side_margins(progress_bar, 15);
    gtk_widget_set_no_show_all(progress_bar, TRUE);
    gtk_box_pack_start(GTK_BOX(vbox), progress_bar, FALSE, FALSE, 0);

    output_expander = gtk_expander_new(_("Show details"));
    set_side_margins(output_expander, 15);
    gtk_widget_set_no_show_all(output_expander, TRUE);

    output_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(output_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(output_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(output_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(output_view), GTK_WRAP_WORD_CHAR);
    output_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(output_view));

    GtkTextIter end_iter;

    gtk_text_buffer_get_end_iter(output_buffer, &end_iter);
    output_end_mark = gtk_text_buffer_create_mark(output_buffer, "end", &end_iter, FALSE);

    GtkWidget *output_scroll = gtk_scrolled_window_new(NULL, NULL);

    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(output_scroll), 150);
    gtk_container_add(GTK_CONTAINER(output_scroll), output_view);
    gtk_container_add(GTK_CONTAINER(output_expander), output_scroll);
    gtk_box_pack_start(GTK_BOX(vbox), output_expander, FALSE, FALSE, 0);

    /* ---- action buttons ---- */
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    set_side_margins(actions, 15);
    gtk_widget_set_margin_top(actions, 8);
    gtk_widget_set_margin_bottom(actions, 12);
    gtk_box_pack_start(GTK_BOX(vbox), actions, FALSE, FALSE, 0);

    install_btn = make_button(_("Install"), "install_btn", G_CALLBACK(on_install_clicked));
    remove_btn = make_button(_("Remove"), "remove_btn", G_CALLBACK(on_remove_clicked));
    details_btn = make_button(_("Package Details"), NULL, G_CALLBACK(on_details_clicked));
    gtk_box_pack_start(GTK_BOX(actions), install_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(actions), remove_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(actions), details_btn, FALSE, FALSE, 0);

    GtkWidget *about_btn = make_button(_("About"), NULL, G_CALLBACK(on_about_clicked));
    GtkWidget *log_btn = make_button(_("Log"), NULL, G_CALLBACK(on_log_clicked));

    gtk_box_pack_end(GTK_BOX(actions), about_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(actions), log_btn, FALSE, FALSE, 0);

    gtk_widget_show_all(main_window);

    update_action_buttons();
    start_reload();
    tray_init();

    gtk_main();

    tray_cleanup();
    backend_set_progress_callback(NULL, NULL);
    backend_set_output_callback(NULL, NULL);

    g_strfreev(search_terms);
    g_free(filter_repo);

    if (package_index)
        g_hash_table_destroy(package_index);

    /* the view still references rows that point into package_list */
    gtk_tree_view_set_model(GTK_TREE_VIEW(tree_view), NULL);
    g_object_unref(tree_view);
    tree_view = NULL;
    backend_free_package_list(package_list);
    package_list = NULL;

    if (op_output)
        g_string_free(op_output, TRUE);

    op_output = NULL;
}
