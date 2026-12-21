#define _GNU_SOURCE
#include <ctype.h>
#include <gdk/gdkkeysyms.h>
#include <gdk/gdkwayland.h>
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#include "cutefish-surface-blur-v1-client-protocol.h"
#include "cutefish-window-hints-v1-client-protocol.h"

#define SPOTLIGHT_WIDTH 600
#define SPOTLIGHT_RADIUS 24
#define MAX_RESULTS 7

typedef struct {
    char *id;
    char *name;
    char *subtitle;
    char *badge;
    char *search_blob;
    GAppInfo *app_info;
    char *calc_result;
    GIcon *icon;
} ResultItem;

static struct cutefish_surface_blur_v1 *g_blur = NULL;
static struct cutefish_window_hints_v1 *g_hints = NULL;
static GtkWidget *g_window = NULL;
static GtkWidget *g_entry = NULL;
static GtkWidget *g_sep = NULL;
static GtkWidget *g_listbox = NULL;
static GPtrArray *g_all_apps = NULL;
static GPtrArray *g_current = NULL;
static int g_last_w = 0;
static int g_last_h = 0;
static gboolean g_is_dark = FALSE;

static gboolean detect_dark_mode(void) {
    /* 1. Check Cutefish theme config (~/.config/cutefishos/theme.conf) */
    const char *cfg = g_get_user_config_dir();
    char *cf_theme = g_build_filename(cfg, "cutefishos", "theme.conf", NULL);
    char *content = NULL;
    if (g_file_get_contents(cf_theme, &content, NULL, NULL) && content) {
        gboolean dark = (strstr(content, "darkMode=true") != NULL || strstr(content, "DarkMode=true") != NULL);
        g_free(content);
        g_free(cf_theme);
        return dark;
    }
    g_free(cf_theme);

    /* 2. Check freedesktop/GTK color-scheme via gsettings */
    char *out = NULL;
    if (g_spawn_command_line_sync("gsettings get org.gnome.desktop.interface color-scheme", &out, NULL, NULL, NULL) && out) {
        gboolean dark = (strstr(out, "prefer-dark") != NULL);
        g_free(out);
        if (dark) return TRUE;
    }

    /* 3. Fallback: GTK3 settings.ini */
    gboolean prefer_dark = FALSE;
    GtkSettings *st = gtk_settings_get_default();
    if (st) g_object_get(st, "gtk-application-prefer-dark-theme", &prefer_dark, NULL);
    return prefer_dark;
}

static char *get_recent_path(void) {
    const char *data = g_get_user_data_dir();
    char *dir = g_build_filename(data, "cutefish-flow", NULL);
    g_mkdir_with_parents(dir, 0755);
    char *path = g_build_filename(dir, "spotlight-recent.txt", NULL);
    g_free(dir);
    return path;
}

static void record_recent_app(const char *app_id) {
    if (!app_id || !*app_id) return;
    char *path = get_recent_path();
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(lines, g_strdup(app_id));

    char *content = NULL;
    if (g_file_get_contents(path, &content, NULL, NULL) && content) {
        char **split = g_strsplit(content, "\n", -1);
        for (int i = 0; split[i] != NULL && lines->len < 12; i++) {
            g_strstrip(split[i]);
            if (*split[i] && strcmp(split[i], app_id) != 0) {
                g_ptr_array_add(lines, g_strdup(split[i]));
            }
        }
        g_strfreev(split);
        g_free(content);
    }

    GString *out = g_string_new("");
    for (guint i = 0; i < lines->len; i++) {
        g_string_append_printf(out, "%s\n", (char *)g_ptr_array_index(lines, i));
    }
    g_file_set_contents(path, out->str, -1, NULL);
    g_string_free(out, TRUE);
    g_ptr_array_free(lines, TRUE);
    g_free(path);
}

static GPtrArray *load_recent_ids(void) {
    GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
    char *path = get_recent_path();
    char *content = NULL;
    if (g_file_get_contents(path, &content, NULL, NULL) && content) {
        char **split = g_strsplit(content, "\n", -1);
        for (int i = 0; split[i] != NULL; i++) {
            g_strstrip(split[i]);
            if (*split[i]) g_ptr_array_add(ids, g_strdup(split[i]));
        }
        g_strfreev(split);
        g_free(content);
    }
    g_free(path);
    return ids;
}

static void registry_global(void *data, struct wl_registry *reg, uint32_t name,
                            const char *interface, uint32_t version) {
    (void)data;
    if (strcmp(interface, cutefish_surface_blur_v1_interface.name) == 0) {
        g_blur = wl_registry_bind(reg, name, &cutefish_surface_blur_v1_interface, 1);
    } else if (strcmp(interface, cutefish_window_hints_v1_interface.name) == 0) {
        uint32_t v = version > 1 ? 1 : version;
        g_hints = wl_registry_bind(reg, name, &cutefish_window_hints_v1_interface, v);
    }
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener g_reg_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void bind_cutefish_protocols(GdkDisplay *display) {
    if (!GDK_IS_WAYLAND_DISPLAY(display)) return;
    struct wl_display *wl_disp = gdk_wayland_display_get_wl_display(display);
    if (!wl_disp) return;
    struct wl_registry *reg = wl_display_get_registry(wl_disp);
    wl_registry_add_listener(reg, &g_reg_listener, NULL);
    wl_display_roundtrip(wl_disp);
    wl_registry_destroy(reg);
}

static void apply_liquid_glass(GtkWidget *widget, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (w == g_last_w && h == g_last_h) return;
    GdkWindow *gdk_win = gtk_widget_get_window(widget);
    if (!gdk_win || !GDK_IS_WAYLAND_WINDOW(gdk_win)) return;
    struct wl_surface *surface = gdk_wayland_window_get_wl_surface(gdk_win);
    if (!surface) return;

    g_last_w = w;
    g_last_h = h;

    if (g_hints) {
        cutefish_window_hints_v1_set_skip_taskbar(g_hints, surface, 1);
        cutefish_window_hints_v1_set_level(g_hints, surface, CUTEFISH_WINDOW_HINTS_V1_LEVEL_ABOVE_DOCK);
        cutefish_window_hints_v1_set_resize_anchor(g_hints, surface, CUTEFISH_WINDOW_HINTS_V1_RESIZE_ANCHOR_CENTER);
    }
    if (g_blur) {
        cutefish_surface_blur_v1_set(g_blur, surface, 0, 0, w, h, SPOTLIGHT_RADIUS);
        cutefish_surface_blur_v1_set_glass(g_blur, surface);
        if (g_is_dark) {
            /* Smoked Obsidian liquid-glass tint for Dark Mode */
            cutefish_surface_blur_v1_set_glass_tint(
                g_blur, surface,
                wl_fixed_from_double(0.08),
                wl_fixed_from_double(0.09),
                wl_fixed_from_double(0.13),
                wl_fixed_from_double(0.76));
        } else {
            /* Frosted Pearl liquid-glass tint for Light Mode */
            cutefish_surface_blur_v1_set_glass_tint(
                g_blur, surface,
                wl_fixed_from_double(0.96),
                wl_fixed_from_double(0.97),
                wl_fixed_from_double(1.00),
                wl_fixed_from_double(0.74));
        }
    }
    wl_surface_commit(surface);
}

static gboolean on_draw_transparent(GtkWidget *widget, cairo_t *cr, gpointer data) {
    (void)data;
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    cairo_paint(cr);
    cairo_restore(cr);

    GtkAllocation alloc;
    gtk_widget_get_allocation(widget, &alloc);
    apply_liquid_glass(widget, alloc.width, alloc.height);
    return FALSE;
}

static void on_size_allocate(GtkWidget *widget, GtkAllocation *alloc, gpointer data) {
    (void)data;
    apply_liquid_glass(widget, alloc->width, alloc->height);
}

static void free_item(gpointer ptr) {
    ResultItem *it = (ResultItem *)ptr;
    g_free(it->id);
    g_free(it->name);
    g_free(it->subtitle);
    g_free(it->badge);
    g_free(it->search_blob);
    g_free(it->calc_result);
    if (it->app_info) g_object_unref(it->app_info);
    if (it->icon) g_object_unref(it->icon);
    g_free(it);
}

static void load_all_apps(void) {
    g_all_apps = g_ptr_array_new_with_free_func(free_item);
    GList *apps = g_app_info_get_all();
    for (GList *l = apps; l != NULL; l = l->next) {
        GAppInfo *info = G_APP_INFO(l->data);
        if (!g_app_info_should_show(info)) continue;
        const char *name = g_app_info_get_display_name(info);
        if (!name || !*name) continue;
        const char *id = g_app_info_get_id(info);
        const char *desc = g_app_info_get_description(info);
        const char *exec = g_app_info_get_executable(info);

        ResultItem *it = g_new0(ResultItem, 1);
        it->id = g_strdup(id ? id : name);
        it->name = g_strdup(name);
        it->subtitle = desc ? g_strdup(desc) : g_strdup("");
        char *raw = g_strdup_printf("%s %s %s %s", name, desc ? desc : "", exec ? exec : "", id ? id : "");
        it->search_blob = g_utf8_strdown(raw, -1);
        g_free(raw);
        it->app_info = g_object_ref(info);
        GIcon *ic = g_app_info_get_icon(info);
        if (ic) it->icon = g_object_ref(ic);
        g_ptr_array_add(g_all_apps, it);
    }
    g_list_free_full(apps, g_object_unref);
}

static gboolean looks_like_math(const char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '=') return TRUE;
    gboolean has_digit = FALSE, has_op = FALSE;
    for (const char *p = s; *p; p++) {
        if (isdigit((unsigned char)*p)) has_digit = TRUE;
        else if (strchr("+-*/^()", *p)) has_op = TRUE;
        else if (!isspace((unsigned char)*p) && *p != '.') return FALSE;
    }
    return has_digit && has_op;
}

static char *eval_math(const char *expr) {
    while (*expr && (isspace((unsigned char)*expr) || *expr == '=')) expr++;
    if (!*expr) return NULL;
    char *cmd = g_strdup_printf("echo 'scale=4; %s' | bc -l 2>/dev/null", expr);
    char *out = NULL;
    if (g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL) && out) {
        g_strstrip(out);
        if (strchr(out, '.')) {
            size_t len = strlen(out);
            while (len > 0 && out[len - 1] == '0') out[--len] = '\0';
            if (len > 0 && out[len - 1] == '.') out[--len] = '\0';
        }
        if (!*out) { g_free(out); out = NULL; }
    }
    g_free(cmd);
    return out;
}

static void activate_item(ResultItem *it) {
    if (!it) return;
    if (it->calc_result) {
        char *cmd = g_strdup_printf("printf '%%s' '%s' | wl-copy 2>/dev/null || true", it->calc_result);
        g_spawn_command_line_async(cmd, NULL);
        g_free(cmd);
    } else if (it->app_info) {
        record_recent_app(it->id);
        g_app_info_launch(it->app_info, NULL, NULL, NULL);
    }
    gtk_main_quit();
}

static void add_row(ResultItem *it) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_margin_start(hbox, 12);
    gtk_widget_set_margin_end(hbox, 14);
    gtk_widget_set_margin_top(hbox, 9);
    gtk_widget_set_margin_bottom(hbox, 9);

    GtkWidget *img = it->icon
        ? gtk_image_new_from_gicon(it->icon, GTK_ICON_SIZE_DND)
        : gtk_image_new_from_icon_name("application-x-executable", GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 32);
    gtk_box_pack_start(GTK_BOX(hbox), img, FALSE, FALSE, 0);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *lbl = gtk_label_new(it->name);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl), "result-title");
    gtk_box_pack_start(GTK_BOX(vbox), lbl, FALSE, FALSE, 0);

    if (it->subtitle && *it->subtitle) {
        GtkWidget *sub = gtk_label_new(it->subtitle);
        gtk_label_set_xalign(GTK_LABEL(sub), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(sub), PANGO_ELLIPSIZE_END);
        gtk_style_context_add_class(gtk_widget_get_style_context(sub), "result-sub");
        gtk_box_pack_start(GTK_BOX(vbox), sub, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(hbox), vbox, TRUE, TRUE, 0);

    if (it->badge && *it->badge) {
        GtkWidget *bdg = gtk_label_new(it->badge);
        gtk_style_context_add_class(gtk_widget_get_style_context(bdg), "result-badge");
        gtk_box_pack_end(GTK_BOX(hbox), bdg, FALSE, FALSE, 0);
    }

    gtk_container_add(GTK_CONTAINER(row), hbox);
    gtk_container_add(GTK_CONTAINER(g_listbox), row);
}

static gboolean already_added(const char *id) {
    for (guint i = 0; i < g_current->len; i++) {
        ResultItem *it = g_ptr_array_index(g_current, i);
        if (it->id && id && strcmp(it->id, id) == 0) return TRUE;
    }
    return FALSE;
}

static void push_app_copy(ResultItem *src, const char *badge) {
    if (already_added(src->id)) return;
    ResultItem *cp = g_new0(ResultItem, 1);
    cp->id = g_strdup(src->id);
    cp->name = g_strdup(src->name);
    cp->subtitle = g_strdup(src->subtitle);
    cp->badge = badge ? g_strdup(badge) : NULL;
    cp->app_info = g_object_ref(src->app_info);
    if (src->icon) cp->icon = g_object_ref(src->icon);
    g_ptr_array_add(g_current, cp);
    add_row(cp);
}

static void populate_recent_and_recommended(void) {
    /* 1. Most recently launched apps */
    GPtrArray *recent_ids = load_recent_ids();
    for (guint r = 0; r < recent_ids->len && g_current->len < 4; r++) {
        const char *rid = g_ptr_array_index(recent_ids, r);
        for (guint i = 0; i < g_all_apps->len; i++) {
            ResultItem *src = g_ptr_array_index(g_all_apps, i);
            if (strcmp(src->id, rid) == 0) {
                push_app_copy(src, "Recent");
                break;
            }
        }
    }
    g_ptr_array_free(recent_ids, TRUE);

    /* 2. Smart recommended everyday apps */
    static const char *rec_keys[] = {
        "chromium", "filemanager", "terminal", "settings",
        "calculator", "system-monitor", "text-editor", "steam", "heroic", NULL
    };
    for (int k = 0; rec_keys[k] != NULL && g_current->len < MAX_RESULTS; k++) {
        for (guint i = 0; i < g_all_apps->len && g_current->len < MAX_RESULTS; i++) {
            ResultItem *src = g_ptr_array_index(g_all_apps, i);
            if (strstr(src->search_blob, rec_keys[k]) != NULL) {
                push_app_copy(src, "Recommended");
                break;
            }
        }
    }

    /* 3. Fill any remaining slots with installed apps */
    for (guint i = 0; i < g_all_apps->len && g_current->len < MAX_RESULTS; i++) {
        push_app_copy(g_ptr_array_index(g_all_apps, i), "App");
    }
}

static void rebuild_results(const char *query) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(g_listbox));
    for (GList *l = children; l != NULL; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);

    if (g_current) g_ptr_array_free(g_current, TRUE);
    g_current = g_ptr_array_new_with_free_func(free_item);

    char *q = g_utf8_strdown(query ? query : "", -1);
    g_strstrip(q);

    if (!*q) {
        populate_recent_and_recommended();
    } else {
        if (looks_like_math(q)) {
            char *res = eval_math(q);
            if (res) {
                ResultItem *it = g_new0(ResultItem, 1);
                it->name = g_strdup_printf("= %s", res);
                it->subtitle = g_strdup("Press Enter to copy result");
                it->badge = g_strdup("Calc");
                it->calc_result = res;
                it->icon = g_themed_icon_new("accessories-calculator");
                g_ptr_array_add(g_current, it);
                add_row(it);
            }
        }
        for (int pass = 0; pass < 2 && g_current->len < MAX_RESULTS; pass++) {
            for (guint i = 0; i < g_all_apps->len && g_current->len < MAX_RESULTS; i++) {
                ResultItem *src = g_ptr_array_index(g_all_apps, i);
                char *low_name = g_utf8_strdown(src->name, -1);
                gboolean is_prefix = g_str_has_prefix(low_name, q);
                g_free(low_name);
                gboolean match = (pass == 0) ? is_prefix : (!is_prefix && strstr(src->search_blob, q) != NULL);
                if (match) push_app_copy(src, NULL);
            }
        }
    }

    g_free(q);
    gboolean has_rows = g_current->len > 0;
    gtk_widget_set_visible(g_sep, has_rows);
    gtk_widget_set_visible(g_listbox, has_rows);
    if (has_rows) {
        gtk_widget_show_all(g_listbox);
        GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_listbox), 0);
        if (first) gtk_list_box_select_row(GTK_LIST_BOX(g_listbox), first);
    }
    gtk_window_resize(GTK_WINDOW(g_window), SPOTLIGHT_WIDTH, 1);
}

static void on_entry_changed(GtkEditable *ed, gpointer data) {
    (void)data;
    rebuild_results(gtk_entry_get_text(GTK_ENTRY(ed)));
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer data) {
    (void)box; (void)data;
    if (!row) return;
    int idx = gtk_list_box_row_get_index(row);
    if (idx >= 0 && g_current && idx < (int)g_current->len) {
        activate_item(g_ptr_array_index(g_current, idx));
    }
}

static gboolean on_key_press(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    (void)w; (void)data;
    if (ev->keyval == GDK_KEY_Escape) {
        gtk_main_quit();
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Down || ev->keyval == GDK_KEY_Up) {
        if (!g_current || g_current->len == 0) return TRUE;
        GtkListBoxRow *sel = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_listbox));
        int idx = sel ? gtk_list_box_row_get_index(sel) : 0;
        idx += (ev->keyval == GDK_KEY_Down) ? 1 : -1;
        if (idx < 0) idx = (int)g_current->len - 1;
        if (idx >= (int)g_current->len) idx = 0;
        GtkListBoxRow *nxt = gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_listbox), idx);
        if (nxt) gtk_list_box_select_row(GTK_LIST_BOX(g_listbox), nxt);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) {
        GtkListBoxRow *sel = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_listbox));
        if (sel) on_row_activated(GTK_LIST_BOX(g_listbox), sel, NULL);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_focus_out(GtkWidget *w, GdkEventFocus *ev, gpointer data) {
    (void)w; (void)ev; (void)data;
    gtk_main_quit();
    return FALSE;
}

int main(int argc, char **argv) {
    setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    GdkDisplay *display = gdk_display_get_default();
    g_is_dark = detect_dark_mode();
    bind_cutefish_protocols(display);
    load_all_apps();

    const char *css_light =
        "window, window.background { background-color: transparent; }\n"
        ".spotlight-box { padding: 14px 16px 12px 16px; border-radius: 24px; }\n"
        "entry.spotlight-entry {\n"
        "  background: transparent; border: none; box-shadow: none;\n"
        "  font-family: 'Inter', sans-serif; font-size: 21px; font-weight: 500;\n"
        "  color: #0A0A0C; caret-color: #007AFF; min-height: 42px;\n"
        "}\n"
        "entry.spotlight-entry placeholder { color: #525258; }\n"
        ".spotlight-sep { background-color: rgba(0, 0, 0, 0.10); min-height: 1px; margin: 6px 4px 8px 4px; }\n"
        "list.spotlight-list { background: transparent; }\n"
        "list.spotlight-list row { border-radius: 12px; background: transparent; }\n"
        "list.spotlight-list row:hover { background-color: rgba(0, 0, 0, 0.06); }\n"
        "list.spotlight-list row:selected { background-color: #007AFF; }\n"
        "list.spotlight-list row:selected label { color: #FFFFFF; }\n"
        ".result-title { font-family: 'Inter', sans-serif; font-size: 14.5px; font-weight: 600; color: #0A0A0C; }\n"
        ".result-sub { font-family: 'Inter', sans-serif; font-size: 11.5px; color: #48484E; }\n"
        ".result-badge {\n"
        "  font-family: 'Inter', sans-serif; font-size: 10.5px; font-weight: 600;\n"
        "  color: #525258; background-color: rgba(0, 0, 0, 0.07);\n"
        "  border-radius: 8px; padding: 2px 8px;\n"
        "}\n"
        "list.spotlight-list row:selected .result-badge {\n"
        "  color: #FFFFFF; background-color: rgba(255, 255, 255, 0.22);\n"
        "}\n";

    const char *css_dark =
        "window, window.background { background-color: transparent; }\n"
        ".spotlight-box { padding: 14px 16px 12px 16px; border-radius: 24px; }\n"
        "entry.spotlight-entry {\n"
        "  background: transparent; border: none; box-shadow: none;\n"
        "  font-family: 'Inter', sans-serif; font-size: 21px; font-weight: 500;\n"
        "  color: #F5F7FA; caret-color: #0A84FF; min-height: 42px;\n"
        "}\n"
        "entry.spotlight-entry placeholder { color: #8E95A5; }\n"
        ".spotlight-sep { background-color: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 6px 4px 8px 4px; }\n"
        "list.spotlight-list { background: transparent; }\n"
        "list.spotlight-list row { border-radius: 12px; background: transparent; }\n"
        "list.spotlight-list row:hover { background-color: rgba(255, 255, 255, 0.08); }\n"
        "list.spotlight-list row:selected { background-color: #0A84FF; }\n"
        "list.spotlight-list row:selected label { color: #FFFFFF; }\n"
        ".result-title { font-family: 'Inter', sans-serif; font-size: 14.5px; font-weight: 600; color: #F5F7FA; }\n"
        ".result-sub { font-family: 'Inter', sans-serif; font-size: 11.5px; color: #A1A8B8; }\n"
        ".result-badge {\n"
        "  font-family: 'Inter', sans-serif; font-size: 10.5px; font-weight: 600;\n"
        "  color: #D1D5DB; background-color: rgba(255, 255, 255, 0.12);\n"
        "  border-radius: 8px; padding: 2px 8px;\n"
        "}\n"
        "list.spotlight-list row:selected .result-badge {\n"
        "  color: #FFFFFF; background-color: rgba(255, 255, 255, 0.24);\n"
        "}\n";

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, g_is_dark ? css_dark : css_light, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    g_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g_window), "Spotlight");
    gtk_window_set_decorated(GTK_WINDOW(g_window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(g_window), FALSE);
    gtk_window_set_position(GTK_WINDOW(g_window), GTK_WIN_POS_CENTER);
    gtk_window_set_default_size(GTK_WINDOW(g_window), SPOTLIGHT_WIDTH, 68);
    gtk_widget_set_size_request(g_window, SPOTLIGHT_WIDTH, -1);
    gtk_widget_set_app_paintable(g_window, TRUE);

    GdkScreen *screen = gtk_widget_get_screen(g_window);
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual) gtk_widget_set_visual(g_window, visual);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(vbox), "spotlight-box");
    gtk_container_add(GTK_CONTAINER(g_window), vbox);

    GtkWidget *search_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_start(search_row, 6);
    gtk_widget_set_margin_end(search_row, 6);
    GtkWidget *search_icon = gtk_image_new_from_icon_name("system-search-symbolic", GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(search_icon), 22);
    gtk_box_pack_start(GTK_BOX(search_row), search_icon, FALSE, FALSE, 0);

    g_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_entry), "Gleam Search...");
    gtk_entry_set_has_frame(GTK_ENTRY(g_entry), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_entry), "spotlight-entry");
    gtk_box_pack_start(GTK_BOX(search_row), g_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), search_row, FALSE, FALSE, 0);

    g_sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_sep), "spotlight-sep");
    gtk_box_pack_start(GTK_BOX(vbox), g_sep, FALSE, FALSE, 0);

    g_listbox = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_listbox), GTK_SELECTION_SINGLE);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_listbox), "spotlight-list");
    gtk_box_pack_start(GTK_BOX(vbox), g_listbox, FALSE, FALSE, 0);

    g_signal_connect(g_window, "draw", G_CALLBACK(on_draw_transparent), NULL);
    g_signal_connect(g_window, "size-allocate", G_CALLBACK(on_size_allocate), NULL);
    g_signal_connect(g_window, "key-press-event", G_CALLBACK(on_key_press), NULL);
    g_signal_connect(g_window, "focus-out-event", G_CALLBACK(on_focus_out), NULL);
    g_signal_connect(g_window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(g_entry, "changed", G_CALLBACK(on_entry_changed), NULL);
    g_signal_connect(g_listbox, "row-activated", G_CALLBACK(on_row_activated), NULL);

    rebuild_results("");
    gtk_widget_show_all(g_window);
    gtk_window_present(GTK_WINDOW(g_window));
    gtk_widget_grab_focus(g_entry);

    gtk_main();
    return 0;
}
