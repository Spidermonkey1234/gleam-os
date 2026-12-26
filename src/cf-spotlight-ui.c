/*
 * cf-spotlight-ui.c — GleamOS 1.2.3 Native Liquid-Glass Spotlight Search
 * Fixes in 1.2.3:
 *   - Pure-C recursive-descent math calculator (0 subprocesses, 0 injection, instant results!)
 *   - Working clipboard copy via GTK clipboard + direct wl-copy stdin pipe (zero shell!)
 *   - Removes forced GDK_BACKEND=wayland so XWayland fallback works cleanly
 *   - Queries org.cutefish.Services.Appearance over in-process GDBus (real Cutefish dark mode & reduceTransparency!)
 *   - Never calls wl_surface_commit() mid-draw; adds opaque/frosted CSS fallback if blur unavailable or Lite Mode ON
 *   - Passes GdkAppLaunchContext so launched apps receive Wayland activation focus tokens
 *   - Guards focus-out against right-click context menu popups and respects IME filter
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <gdk/gdkkeysyms.h>
#include <gdk/gdkwayland.h>
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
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
static gboolean g_hints_applied = FALSE;
static gboolean g_is_dark = FALSE;
static gboolean g_reduce_trans = FALSE;
static guint g_focus_out_id = 0;

/* Query real Cutefish Appearance properties via in-process GDBus (fast, zero subprocesses) */
static void detect_appearance(void) {
    g_is_dark = FALSE;
    g_reduce_trans = FALSE;

    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        GVariant *res = g_dbus_connection_call_sync(
            bus,
            "org.cutefish.Services",
            "/org/cutefish/Services/Appearance",
            "org.freedesktop.DBus.Properties",
            "GetAll",
            g_variant_new("(s)", "org.cutefish.Services.Appearance"),
            G_VARIANT_TYPE("(a{sv})"),
            G_DBUS_CALL_FLAGS_NONE,
            300,
            NULL, NULL);
        if (res) {
            GVariant *dict = g_variant_get_child_value(res, 0);
            GVariant *v = g_variant_lookup_value(dict, "isDarkMode", G_VARIANT_TYPE_BOOLEAN);
            if (v) { g_is_dark = g_variant_get_boolean(v); g_variant_unref(v); }
            v = g_variant_lookup_value(dict, "reduceTransparency", G_VARIANT_TYPE_BOOLEAN);
            if (v) { g_reduce_trans = g_variant_get_boolean(v); g_variant_unref(v); }
            g_variant_unref(dict);
            g_variant_unref(res);
            g_object_unref(bus);
            return;
        }
        g_object_unref(bus);
    }

    /* Fallback: parse real ~/.config/cutefish/services.conf */
    const char *cfg = g_get_user_config_dir();
    char *cf_path = g_build_filename(cfg, "cutefish", "services.conf", NULL);
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, cf_path, G_KEY_FILE_NONE, NULL)) {
        char *look = g_key_file_get_string(kf, "Appearance", "Look", NULL);
        if (look) {
            if (g_ascii_strcasecmp(look, "dark") == 0) g_is_dark = TRUE;
            g_free(look);
        }
        GError *err = NULL;
        gboolean rt = g_key_file_get_boolean(kf, "Appearance", "ReduceTransparency", &err);
        if (!err) g_reduce_trans = rt;
        else g_error_free(err);
    }
    g_key_file_free(kf);
    g_free(cf_path);
}

static char *get_recent_path(void) {
    const char *data = g_get_user_data_dir();
    char *dir = g_build_filename(data, "gleam", NULL);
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
        uint32_t v = version > 1 ? 1 : version;
        g_blur = wl_registry_bind(reg, name, &cutefish_surface_blur_v1_interface, v);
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
    if (!display || !GDK_IS_WAYLAND_DISPLAY(display)) return;
    struct wl_display *wl_disp = gdk_wayland_display_get_wl_display(display);
    if (!wl_disp) return;
    struct wl_registry *reg = wl_display_get_registry(wl_disp);
    wl_registry_add_listener(reg, &g_reg_listener, NULL);
    wl_display_roundtrip(wl_disp);
    wl_registry_destroy(reg);
}

/* Queue Wayland hints/blur state WITHOUT calling wl_surface_commit() mid-GTK draw! */
static void apply_liquid_glass(GtkWidget *widget, int w, int h) {
    if (w <= 0 || h <= 0) return;
    GdkWindow *gdk_win = gtk_widget_get_window(widget);
    if (!gdk_win || !GDK_IS_WAYLAND_WINDOW(gdk_win)) return;
    struct wl_surface *surface = gdk_wayland_window_get_wl_surface(gdk_win);
    if (!surface) return;

    if (g_hints && !g_hints_applied) {
        cutefish_window_hints_v1_set_skip_taskbar(g_hints, surface, 1);
        cutefish_window_hints_v1_set_level(g_hints, surface, CUTEFISH_WINDOW_HINTS_V1_LEVEL_ABOVE_DOCK);
        cutefish_window_hints_v1_set_resize_anchor(g_hints, surface, CUTEFISH_WINDOW_HINTS_V1_RESIZE_ANCHOR_CENTER);
        g_hints_applied = TRUE;
    }

    if (w == g_last_w && h == g_last_h) return;
    g_last_w = w;
    g_last_h = h;

    if (g_blur && !g_reduce_trans) {
        cutefish_surface_blur_v1_set(g_blur, surface, 0, 0, w, h, SPOTLIGHT_RADIUS);
        cutefish_surface_blur_v1_set_glass(g_blur, surface);
        if (g_is_dark) {
            cutefish_surface_blur_v1_set_glass_tint(
                g_blur, surface,
                wl_fixed_from_double(0.08),
                wl_fixed_from_double(0.09),
                wl_fixed_from_double(0.13),
                wl_fixed_from_double(0.76));
        } else {
            cutefish_surface_blur_v1_set_glass_tint(
                g_blur, surface,
                wl_fixed_from_double(0.96),
                wl_fixed_from_double(0.97),
                wl_fixed_from_double(1.00),
                wl_fixed_from_double(0.74));
        }
    }
}

static gboolean on_draw_transparent(GtkWidget *widget, cairo_t *cr, gpointer data) {
    (void)widget;
    (void)data;
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    cairo_paint(cr);
    cairo_restore(cr);
    return FALSE;
}

static void on_size_allocate(GtkWidget *widget, GtkAllocation *alloc, gpointer data) {
    (void)data;
    apply_liquid_glass(widget, alloc->width, alloc->height);
}

static void on_realize(GtkWidget *widget, gpointer data) {
    (void)data;
    apply_liquid_glass(widget, SPOTLIGHT_WIDTH, 68);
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

/* Pure-C safe recursive-descent math parser (zero subprocesses, zero shell injection!) */
typedef struct {
    const char *p;
    bool err;
    int depth;
} MathParser;

static void mp_skip(MathParser *mp) {
    while (*mp->p && isspace((unsigned char)*mp->p)) mp->p++;
}

static double mp_expr(MathParser *mp);

static double mp_atom(MathParser *mp) {
    mp_skip(mp);
    if (mp->err || ++mp->depth > 64) { mp->err = true; return 0.0; }
    double val = 0.0;
    if (*mp->p == '+') {
        mp->p++;
        val = mp_atom(mp);
    } else if (*mp->p == '-') {
        mp->p++;
        val = -mp_atom(mp);
    } else if (*mp->p == '(') {
        mp->p++;
        val = mp_expr(mp);
        mp_skip(mp);
        if (*mp->p == ')') mp->p++;
        else mp->err = true;
    } else if (isdigit((unsigned char)*mp->p) || *mp->p == '.') {
        char *end = NULL;
        errno = 0;
        val = strtod(mp->p, &end);
        if (end == mp->p || errno == ERANGE || !isfinite(val)) {
            mp->err = true;
        } else {
            mp->p = end;
        }
    } else {
        mp->err = true;
    }
    mp->depth--;
    return val;
}

static double mp_power(MathParser *mp) {
    double base = mp_atom(mp);
    mp_skip(mp);
    if (!mp->err && *mp->p == '^') {
        mp->p++;
        double exp = mp_power(mp);
        base = pow(base, exp);
        if (!isfinite(base)) mp->err = true;
    }
    return base;
}

static double mp_term(MathParser *mp) {
    double val = mp_power(mp);
    while (!mp->err) {
        mp_skip(mp);
        char op = *mp->p;
        if (op == '*' || op == '/' || op == '%') {
            mp->p++;
            double rhs = mp_power(mp);
            if (op == '*') val *= rhs;
            else if (op == '/') {
                if (rhs == 0.0) { mp->err = true; return 0.0; }
                val /= rhs;
            } else {
                if (rhs == 0.0) { mp->err = true; return 0.0; }
                val = fmod(val, rhs);
            }
            if (!isfinite(val)) mp->err = true;
        } else {
            break;
        }
    }
    return val;
}

static double mp_expr(MathParser *mp) {
    double val = mp_term(mp);
    while (!mp->err) {
        mp_skip(mp);
        char op = *mp->p;
        if (op == '+' || op == '-') {
            mp->p++;
            double rhs = mp_term(mp);
            val = (op == '+') ? (val + rhs) : (val - rhs);
            if (!isfinite(val)) mp->err = true;
        } else {
            break;
        }
    }
    return val;
}

static gboolean looks_like_math(const char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    gboolean forced = (*s == '=');
    if (forced) {
        s++;
        while (*s && isspace((unsigned char)*s)) s++;
    }
    gboolean has_digit = FALSE, has_op = FALSE;
    for (const char *p = s; *p; p++) {
        if (isdigit((unsigned char)*p)) has_digit = TRUE;
        else if (strchr("+-*/%^()", *p)) has_op = TRUE;
        else if (!isspace((unsigned char)*p) && *p != '.') return FALSE;
    }
    return has_digit && (has_op || forced);
}

static char *eval_math(const char *expr) {
    while (*expr && (isspace((unsigned char)*expr) || *expr == '=')) expr++;
    if (!*expr) return NULL;
    MathParser mp = { .p = expr, .err = false, .depth = 0 };
    double val = mp_expr(&mp);
    mp_skip(&mp);
    if (mp.err || *mp.p != '\0' || !isfinite(val)) return NULL;

    char buf[64];
    if (fabs(val - round(val)) < 1e-9 && fabs(val) < 1e15) {
        snprintf(buf, sizeof(buf), "%.0f", round(val));
    } else {
        snprintf(buf, sizeof(buf), "%.6f", val);
        char *dot = strchr(buf, '.');
        if (dot) {
            size_t len = strlen(buf);
            while (len > 0 && buf[len - 1] == '0') buf[--len] = '\0';
            if (len > 0 && buf[len - 1] == '.') buf[--len] = '\0';
        }
    }
    return g_strdup(buf);
}

static void copy_text_detached(const char *text) {
    if (!text || !*text) return;
    /* Set GTK clipboard first */
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (cb) gtk_clipboard_set_text(cb, text, -1);

    /* Also hand off to wl-copy via direct pipe (zero shell) so clipboard survives Spotlight exit */
    char *argv[] = { "wl-copy", NULL };
    int stdin_fd = -1;
    if (g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                 NULL, NULL, NULL, &stdin_fd, NULL, NULL, NULL) && stdin_fd >= 0) {
        ssize_t r = write(stdin_fd, text, strlen(text));
        (void)r;
        close(stdin_fd);
    }
}

static void activate_item(ResultItem *it) {
    if (!it) return;
    if (it->calc_result) {
        copy_text_detached(it->calc_result);
    } else if (it->app_info) {
        record_recent_app(it->id);
        GdkDisplay *disp = gdk_display_get_default();
        GdkAppLaunchContext *ctx = disp ? gdk_display_get_app_launch_context(disp) : NULL;
        g_app_info_launch(it->app_info, NULL, ctx ? G_APP_LAUNCH_CONTEXT(ctx) : NULL, NULL);
        if (ctx) g_object_unref(ctx);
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

    static const char *rec_keys[] = {
        "chromium", "gleam-store", "filemanager", "terminal",
        "settings", "gleam-wallpaper", "system-monitor", "steam", NULL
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

    char *raw = g_strdup(query ? query : "");
    g_strstrip(raw);
    char *q = g_utf8_strdown(raw, -1);

    if (!*q) {
        populate_recent_and_recommended();
    } else {
        if (looks_like_math(raw)) {
            char *res = eval_math(raw);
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

    g_free(raw);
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

static void on_entry_activate(GtkEntry *entry, gpointer data) {
    (void)entry; (void)data;
    GtkListBoxRow *sel = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_listbox));
    if (sel) {
        int idx = gtk_list_box_row_get_index(sel);
        if (idx >= 0 && g_current && idx < (int)g_current->len) {
            activate_item(g_ptr_array_index(g_current, idx));
        }
    }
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
    return FALSE;
}

static gboolean check_focus_quit(gpointer data) {
    (void)data;
    g_focus_out_id = 0;
    if (g_window && !gtk_window_is_active(GTK_WINDOW(g_window)) && !gtk_grab_get_current()) {
        gtk_main_quit();
    }
    return G_SOURCE_REMOVE;
}

static gboolean on_focus_out(GtkWidget *w, GdkEventFocus *ev, gpointer data) {
    (void)w; (void)ev; (void)data;
    if (g_focus_out_id == 0) {
        g_focus_out_id = g_timeout_add(80, check_focus_quit, NULL);
    }
    return FALSE;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    /* Allow GTK3 to negotiate Wayland or XWayland cleanly */
    gtk_init(&argc, &argv);

    GdkDisplay *display = gdk_display_get_default();
    detect_appearance();
    bind_cutefish_protocols(display);
    load_all_apps();

    gboolean use_solid_bg = (g_blur == NULL || g_reduce_trans);
    const char *box_bg = use_solid_bg
        ? (g_is_dark ? "background-color: rgba(24, 28, 38, 0.96); border: 1px solid rgba(255,255,255,0.14);"
                     : "background-color: rgba(250, 251, 255, 0.97); border: 1px solid rgba(0,0,0,0.12);")
        : "background-color: transparent;";

    char *css_text = g_strdup_printf(
        "window, window.background { background-color: transparent; }\n"
        ".spotlight-box { padding: 14px 16px 12px 16px; border-radius: 24px; %s }\n"
        "entry.spotlight-entry {\n"
        "  background: transparent; border: none; box-shadow: none;\n"
        "  font-family: 'Inter', sans-serif; font-size: 21px; font-weight: 500;\n"
        "  color: %s; caret-color: %s; min-height: 42px;\n"
        "}\n"
        "entry.spotlight-entry placeholder { color: %s; }\n"
        ".spotlight-sep { background-color: %s; min-height: 1px; margin: 6px 4px 8px 4px; }\n"
        "list.spotlight-list { background: transparent; }\n"
        "list.spotlight-list row { border-radius: 12px; background: transparent; }\n"
        "list.spotlight-list row:hover { background-color: %s; }\n"
        "list.spotlight-list row:selected { background-color: %s; }\n"
        "list.spotlight-list row:selected label { color: #FFFFFF; }\n"
        ".result-title { font-family: 'Inter', sans-serif; font-size: 14.5px; font-weight: 600; color: %s; }\n"
        ".result-sub { font-family: 'Inter', sans-serif; font-size: 11.5px; color: %s; }\n"
        ".result-badge {\n"
        "  font-family: 'Inter', sans-serif; font-size: 10.5px; font-weight: 600;\n"
        "  color: %s; background-color: %s; border-radius: 8px; padding: 2px 8px;\n"
        "}\n"
        "list.spotlight-list row:selected .result-badge {\n"
        "  color: #FFFFFF; background-color: rgba(255, 255, 255, 0.24);\n"
        "}\n",
        box_bg,
        g_is_dark ? "#F5F7FA" : "#0A0A0C",
        g_is_dark ? "#0A84FF" : "#007AFF",
        g_is_dark ? "#8E95A5" : "#525258",
        g_is_dark ? "rgba(255, 255, 255, 0.12)" : "rgba(0, 0, 0, 0.10)",
        g_is_dark ? "rgba(255, 255, 255, 0.08)" : "rgba(0, 0, 0, 0.06)",
        g_is_dark ? "#0A84FF" : "#007AFF",
        g_is_dark ? "#F5F7FA" : "#0A0A0C",
        g_is_dark ? "#A1A8B8" : "#48484E",
        g_is_dark ? "#D1D5DB" : "#525258",
        g_is_dark ? "rgba(255, 255, 255, 0.12)" : "rgba(0, 0, 0, 0.07)");

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, css_text, -1, NULL);
    g_free(css_text);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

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
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_entry), "Gleam Search & Calculator...");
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

    g_signal_connect(g_window, "realize", G_CALLBACK(on_realize), NULL);
    g_signal_connect(g_window, "draw", G_CALLBACK(on_draw_transparent), NULL);
    g_signal_connect(g_window, "size-allocate", G_CALLBACK(on_size_allocate), NULL);
    g_signal_connect(g_window, "key-press-event", G_CALLBACK(on_key_press), NULL);
    g_signal_connect(g_window, "focus-out-event", G_CALLBACK(on_focus_out), NULL);
    g_signal_connect(g_window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(g_entry, "changed", G_CALLBACK(on_entry_changed), NULL);
    g_signal_connect(g_entry, "activate", G_CALLBACK(on_entry_activate), NULL);
    g_signal_connect(g_listbox, "row-activated", G_CALLBACK(on_row_activated), NULL);

    rebuild_results("");
    gtk_widget_show_all(g_window);
    gtk_window_present(GTK_WINDOW(g_window));
    gtk_widget_grab_focus(g_entry);

    gtk_main();

    if (g_focus_out_id) g_source_remove(g_focus_out_id);
    if (g_current) g_ptr_array_free(g_current, TRUE);
    if (g_all_apps) g_ptr_array_free(g_all_apps, TRUE);
    if (g_blur) cutefish_surface_blur_v1_destroy(g_blur);
    if (g_hints) cutefish_window_hints_v1_destroy(g_hints);
    return 0;
}
