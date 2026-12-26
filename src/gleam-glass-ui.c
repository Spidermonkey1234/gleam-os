/*
 * gleam-glass-ui.c — GleamOS 1.2.3 Advanced Liquid Glass & Appearance Settings
 * Fixes in 1.2.3:
 *   - Eliminates Issue #18 magnification slider freeze: debounces dock sliders (120ms) and uses
 *     in-process async GDBus + atomic GKeyFile (ZERO synchronous system()/sed per tick!)
 *   - Removes nonexistent org.cutefish.Dock.setEdgeMargins D-Bus call
 *   - Reads real accentColor & all Appearance properties via GDBus Properties.GetAll (no hardcoded 0)
 *   - Live-reloads window CSS when toggling Light/Dark Mode
 *   - Restores saved live wallpaper when re-enabling Glass / Full Liquid Glass preset (Issue #17.7)
 *   - Removes forced GDK_BACKEND=wayland & fits cleanly inside 768p laptop screens
 */

#define _GNU_SOURCE
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cairo.h>
#include <gio/gio.h>
#include <gtk/gtk.h>

typedef struct {
    const char *name;
    const char *hex;
    double r, g, b;
    int idx;
} AccentDef;

static const AccentDef g_accents[] = {
    { "Sapphire", "#2B8ADA", 0.17, 0.54, 0.85, 0 },
    { "Emerald",  "#10B981", 0.06, 0.73, 0.51, 1 },
    { "Violet",   "#8B5CF6", 0.55, 0.36, 0.96, 2 },
    { "Coral",    "#F43F5E", 0.96, 0.25, 0.37, 3 },
    { "Amber",    "#F59E0B", 0.96, 0.62, 0.04, 4 },
    { "Glacier",  "#06B6D4", 0.02, 0.71, 0.83, 5 },
    { "Graphite", "#64748B", 0.39, 0.45, 0.55, 6 },
};
#define NUM_ACCENTS ((int)(sizeof(g_accents) / sizeof(g_accents[0])))

typedef struct {
    GDBusConnection *bus;
    GtkCssProvider *css;
    GtkWidget *window;
    GtkWidget *preview_area;
    GtkWidget *sw_glass;
    GtkWidget *sw_corners;
    GtkWidget *sw_controls;
    GtkWidget *sw_dark;
    GtkWidget *sw_override;
    GtkWidget *sw_floating;
    GtkWidget *sc_icon;
    GtkWidget *sc_mag;
    GtkWidget *sc_margin;
    GtkWidget *status_lbl;
    GdkPixbuf *wp_pixbuf;

    bool is_dark;
    bool glass_on;
    bool continuous;
    bool colored_ctrl;
    bool manual_override;
    bool floating_dock;
    int accent_idx;
    int dock_size;
    int dock_mag;
    int dock_margin;
    bool updating;
    guint dock_timer_id;
} GlassUI;

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void spawn_argv_bg(const char *const argv[]) {
    g_spawn_async(NULL, (char **)argv, NULL,
                  G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

static void dbus_call_app_bool(GlassUI *ui, const char *method, bool val) {
    if (!ui->bus) return;
    g_dbus_connection_call(
        ui->bus,
        "org.cutefish.Services",
        "/org/cutefish/Services/Appearance",
        "org.cutefish.Services.Appearance",
        method,
        g_variant_new("(b)", val ? TRUE : FALSE),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
}

static void dbus_set_accent(GlassUI *ui, int idx) {
    if (!ui->bus) return;
    idx = clamp_int(idx, 0, NUM_ACCENTS - 1);
    g_dbus_connection_call(
        ui->bus,
        "org.cutefish.Services",
        "/org/cutefish/Services/Appearance",
        "org.cutefish.Services.Appearance",
        "setAccentColor",
        g_variant_new("(i)", idx),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
}

static void persist_shell_conf_dock(GlassUI *ui) {
    const char *cfg = g_get_user_config_dir();
    char *dir = g_build_filename(cfg, "cutefish", NULL);
    g_mkdir_with_parents(dir, 0755);
    char *path = g_build_filename(dir, "shell.conf", NULL);

    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(kf, "Dock", "Style", ui->floating_dock ? 0 : 1);
    g_key_file_set_integer(kf, "Dock", "IconSize", ui->dock_size);
    g_key_file_set_integer(kf, "Dock", "MagnifiedIconSize", ui->dock_mag);
    g_key_file_set_integer(kf, "Dock", "EdgeMargins", ui->dock_margin);
    g_key_file_save_to_file(kf, path, NULL);
    g_key_file_free(kf);
    g_free(path);
    g_free(dir);
}

static void apply_dock_settings_now(GlassUI *ui) {
    persist_shell_conf_dock(ui);
    if (!ui->bus) return;
    int style = ui->floating_dock ? 0 : 1;
    g_dbus_connection_call(ui->bus, "org.cutefish.Dock", "/Dock", "org.cutefish.Dock",
                           "setStyle", g_variant_new("(i)", style),
                           NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
    g_dbus_connection_call(ui->bus, "org.cutefish.Dock", "/Dock", "org.cutefish.Dock",
                           "setIconSize", g_variant_new("(i)", ui->dock_size),
                           NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
    g_dbus_connection_call(ui->bus, "org.cutefish.Dock", "/Dock", "org.cutefish.Dock",
                           "setMagnifiedIconSize", g_variant_new("(i)", ui->dock_mag),
                           NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
}

static gboolean on_dock_apply_timer(gpointer d) {
    GlassUI *ui = (GlassUI *)d;
    ui->dock_timer_id = 0;
    apply_dock_settings_now(ui);
    return G_SOURCE_REMOVE;
}

static void schedule_dock_apply(GlassUI *ui) {
    if (ui->dock_timer_id) g_source_remove(ui->dock_timer_id);
    ui->dock_timer_id = g_timeout_add(120, on_dock_apply_timer, ui);
}

static void set_manual_override(bool on) {
    const char *cfg = g_get_user_config_dir();
    char *dir = g_build_filename(cfg, "gleam", NULL);
    g_mkdir_with_parents(dir, 0755);
    char *flag = g_build_filename(dir, "manual-glass", NULL);
    if (on) g_file_set_contents(flag, "1\n", -1, NULL);
    else unlink(flag);
    g_free(flag);
    g_free(dir);
}

static void reload_theme_css(GlassUI *ui) {
    const char *theme_css = ui->is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 20px; font-weight: 700; color: #FFFFFF; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #E8EEF8; }\n"
        ".row-title { font-size: 13px; font-weight: 600; color: #F2F6FC; }\n"
        ".muted-text { font-size: 11.5px; color: #9AA3B5; }\n"
        ".card-box { background: #242936; border: 1px solid #323846; border-radius: 14px; padding: 14px; }\n"
        ".preset-btn { background: #2A303E; color: #F0F5FF; border: 1px solid #394154; border-radius: 10px; padding: 8px 10px; font-size: 12px; font-weight: 600; }\n"
        ".preset-btn:hover { background: #343C4E; border-color: #4CA6FF; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 7px 16px; font-size: 12px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".swatch-btn { border-radius: 999px; min-width: 28px; min-height: 28px; padding: 0; border: 2px solid rgba(255,255,255,0.28); }\n"
        ".swatch-btn:hover { border-color: #FFFFFF; }\n"
        ".footer-bar { border-top: 1px solid #2C3140; padding-top: 8px; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 20px; font-weight: 700; color: #111520; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #182030; }\n"
        ".row-title { font-size: 13px; font-weight: 600; color: #141824; }\n"
        ".muted-text { font-size: 11.5px; color: #667085; }\n"
        ".card-box { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 14px; padding: 14px; }\n"
        ".preset-btn { background: #F2F5FA; color: #1C2434; border: 1px solid #DCE2EC; border-radius: 10px; padding: 8px 10px; font-size: 12px; font-weight: 600; }\n"
        ".preset-btn:hover { background: #E6F0FC; border-color: #2B8ADA; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 7px 16px; font-size: 12px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".swatch-btn { border-radius: 999px; min-width: 28px; min-height: 28px; padding: 0; border: 2px solid rgba(0,0,0,0.12); }\n"
        ".swatch-btn:hover { border-color: #111520; }\n"
        ".footer-bar { border-top: 1px solid #EAEEF4; padding-top: 8px; }\n";

    gtk_css_provider_load_from_data(ui->css, theme_css, -1, NULL);
}

static void load_initial_state(GlassUI *ui) {
    ui->is_dark = false;
    ui->glass_on = true;
    ui->continuous = true;
    ui->colored_ctrl = true;
    ui->accent_idx = 0;
    ui->floating_dock = true;
    ui->dock_size = 58;
    ui->dock_mag = 78;
    ui->dock_margin = 10;

    char *wp_path = NULL;
    if (ui->bus) {
        GVariant *res = g_dbus_connection_call_sync(
            ui->bus,
            "org.cutefish.Services",
            "/org/cutefish/Services/Appearance",
            "org.freedesktop.DBus.Properties",
            "GetAll",
            g_variant_new("(s)", "org.cutefish.Services.Appearance"),
            G_VARIANT_TYPE("(a{sv})"),
            G_DBUS_CALL_FLAGS_NONE, 500, NULL, NULL);
        if (res) {
            GVariant *d = g_variant_get_child_value(res, 0);
            GVariant *v = NULL;
            if ((v = g_variant_lookup_value(d, "isDarkMode", G_VARIANT_TYPE_BOOLEAN))) {
                ui->is_dark = g_variant_get_boolean(v); g_variant_unref(v);
            }
            if ((v = g_variant_lookup_value(d, "reduceTransparency", G_VARIANT_TYPE_BOOLEAN))) {
                ui->glass_on = !g_variant_get_boolean(v); g_variant_unref(v);
            }
            if ((v = g_variant_lookup_value(d, "continuousCorners", G_VARIANT_TYPE_BOOLEAN))) {
                ui->continuous = g_variant_get_boolean(v); g_variant_unref(v);
            }
            if ((v = g_variant_lookup_value(d, "coloredWindowControls", G_VARIANT_TYPE_BOOLEAN))) {
                ui->colored_ctrl = g_variant_get_boolean(v); g_variant_unref(v);
            }
            if ((v = g_variant_lookup_value(d, "accentColor", G_VARIANT_TYPE_INT32))) {
                ui->accent_idx = clamp_int(g_variant_get_int32(v), 0, NUM_ACCENTS - 1); g_variant_unref(v);
            }
            if ((v = g_variant_lookup_value(d, "wallpaper", G_VARIANT_TYPE_STRING))) {
                const char *ws = g_variant_get_string(v, NULL);
                if (ws && access(ws, R_OK) == 0) wp_path = g_strdup(ws);
                g_variant_unref(v);
            }
            g_variant_unref(d);
            g_variant_unref(res);
        }
    }

    const char *cfg = g_get_user_config_dir();
    char *flag = g_build_filename(cfg, "gleam", "manual-glass", NULL);
    ui->manual_override = (access(flag, F_OK) == 0);
    g_free(flag);

    char *sconf = g_build_filename(cfg, "cutefish", "shell.conf", NULL);
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, sconf, G_KEY_FILE_NONE, NULL)) {
        GError *err = NULL;
        int val = g_key_file_get_integer(kf, "Dock", "Style", &err);
        if (!err) ui->floating_dock = (val == 0); else { g_error_free(err); err = NULL; }
        val = g_key_file_get_integer(kf, "Dock", "IconSize", &err);
        if (!err) ui->dock_size = clamp_int(val, 42, 72); else { g_error_free(err); err = NULL; }
        val = g_key_file_get_integer(kf, "Dock", "MagnifiedIconSize", &err);
        if (!err) ui->dock_mag = clamp_int(val, 46, 96); else { g_error_free(err); err = NULL; }
        val = g_key_file_get_integer(kf, "Dock", "EdgeMargins", &err);
        if (!err) ui->dock_margin = clamp_int(val, 4, 22); else { g_error_free(err); err = NULL; }
    }
    g_key_file_free(kf);
    g_free(sconf);

    const char *wp = wp_path ? wp_path : "/usr/share/backgrounds/cutefishos/gleam-aurora.jpg";
    if (access(wp, R_OK) != 0) wp = "/usr/share/backgrounds/cutefishos/gleam-dark.png";
    ui->wp_pixbuf = gdk_pixbuf_new_from_file_at_scale(wp, 620, 220, FALSE, NULL);
    g_free(wp_path);
}

static void cairo_rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r < 0) r = 0;
    if (r > h / 2.0) r = h / 2.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
    cairo_close_path(cr);
}

static gboolean on_preview_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    GlassUI *ui = (GlassUI *)d;
    int aw = gtk_widget_get_allocated_width(w);
    int ah = gtk_widget_get_allocated_height(w);
    const AccentDef *ac = &g_accents[ui->accent_idx];

    cairo_save(cr);
    cairo_rrect(cr, 0.5, 0.5, aw - 1.0, ah - 1.0, 14.0);
    cairo_clip(cr);

    if (ui->wp_pixbuf) {
        int pw = gdk_pixbuf_get_width(ui->wp_pixbuf);
        int ph = gdk_pixbuf_get_height(ui->wp_pixbuf);
        cairo_save(cr);
        cairo_scale(cr, (double)aw / pw, (double)ah / ph);
        gdk_cairo_set_source_pixbuf(cr, ui->wp_pixbuf, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        cairo_set_source_rgb(cr, 0.06, 0.14, 0.22);
        cairo_paint(cr);
    }

    cairo_set_source_rgba(cr, ui->is_dark ? 0.06 : 0.96, ui->is_dark ? 0.09 : 0.97, ui->is_dark ? 0.14 : 0.99,
                          ui->glass_on ? 0.48 : 0.94);
    cairo_rectangle(cr, 0, 0, aw, 18);
    cairo_fill(cr);

    double rad = ui->continuous ? 16.0 : 8.0;
    double cx = aw - 196.0, cy = 26.0, cw = 180.0, ch = 92.0;
    cairo_rrect(cr, cx, cy, cw, ch, rad);
    if (ui->is_dark) cairo_set_source_rgba(cr, 0.10, 0.13, 0.19, ui->glass_on ? 0.56 : 0.96);
    else cairo_set_source_rgba(cr, 0.97, 0.98, 1.00, ui->glass_on ? 0.64 : 0.97);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, ui->glass_on ? 0.34 : 0.16);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_rrect(cr, cx + 10, cy + 10, 76, 30, rad * 0.55);
    cairo_set_source_rgba(cr, ac->r, ac->g, ac->b, ui->glass_on ? 0.86 : 1.0);
    cairo_fill(cr);

    cairo_rrect(cr, cx + 94, cy + 10, 76, 30, rad * 0.55);
    cairo_set_source_rgba(cr, ui->is_dark ? 1.0 : 0.1, ui->is_dark ? 1.0 : 0.15, ui->is_dark ? 1.0 : 0.25, 0.14);
    cairo_fill(cr);

    cairo_rrect(cr, cx + 10, cy + 54, 160, 10, 5.0);
    cairo_set_source_rgba(cr, ui->is_dark ? 1.0 : 0.0, ui->is_dark ? 1.0 : 0.0, ui->is_dark ? 1.0 : 0.0, 0.18);
    cairo_fill(cr);
    cairo_rrect(cr, cx + 10, cy + 54, 120, 10, 5.0);
    cairo_set_source_rgba(cr, ac->r, ac->g, ac->b, 0.95);
    cairo_fill(cr);

    double wx = 18.0, wy = 28.0, ww = 210.0, wh = 88.0;
    cairo_rrect(cr, wx, wy, ww, wh, rad);
    if (ui->is_dark) cairo_set_source_rgba(cr, 0.11, 0.13, 0.18, ui->glass_on ? 0.72 : 0.98);
    else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, ui->glass_on ? 0.78 : 0.99);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.28);
    cairo_stroke(cr);

    double dots[3][3] = { { 0.96, 0.34, 0.34 }, { 0.96, 0.74, 0.24 }, { 0.24, 0.80, 0.44 } };
    for (int i = 0; i < 3; i++) {
        cairo_arc(cr, wx + 16 + i * 14, wy + 14, 4.5, 0, 2 * M_PI);
        if (ui->colored_ctrl) cairo_set_source_rgb(cr, dots[i][0], dots[i][1], dots[i][2]);
        else cairo_set_source_rgba(cr, ui->is_dark ? 0.75 : 0.45, ui->is_dark ? 0.78 : 0.48, ui->is_dark ? 0.85 : 0.55, 0.75);
        cairo_fill(cr);
    }

    double dw = ui->floating_dock ? 220.0 : (double)aw;
    double dx = ui->floating_dock ? (aw - dw) / 2.0 : 0.0;
    double dm = ui->floating_dock ? (double)(ui->dock_margin / 2) : 0.0;
    double dh = 26.0;
    cairo_rrect(cr, dx, ah - dh - dm, dw, dh, ui->floating_dock ? (rad * 0.75) : 0.0);
    if (ui->is_dark) cairo_set_source_rgba(cr, 0.10, 0.14, 0.20, ui->glass_on ? 0.56 : 0.95);
    else cairo_set_source_rgba(cr, 0.97, 0.98, 1.0, ui->glass_on ? 0.68 : 0.96);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.28);
    cairo_stroke(cr);

    for (int i = 0; i < 6; i++) {
        double ix = (aw / 2.0) - 72.0 + i * 26.0;
        cairo_rrect(cr, ix, ah - dh - dm + 5.0, 16.0, 16.0, 4.5);
        if (i == 2) cairo_set_source_rgb(cr, ac->r, ac->g, ac->b);
        else cairo_set_source_rgba(cr, 0.35 + i * 0.10, 0.55, 0.88 - i * 0.07, 0.92);
        cairo_fill(cr);
    }

    cairo_restore(cr);
    return FALSE;
}

static void sync_widgets(GlassUI *ui) {
    ui->updating = true;
    gtk_switch_set_active(GTK_SWITCH(ui->sw_glass), ui->glass_on);
    gtk_switch_set_active(GTK_SWITCH(ui->sw_corners), ui->continuous);
    gtk_switch_set_active(GTK_SWITCH(ui->sw_controls), ui->colored_ctrl);
    gtk_switch_set_active(GTK_SWITCH(ui->sw_dark), ui->is_dark);
    gtk_switch_set_active(GTK_SWITCH(ui->sw_override), ui->manual_override);
    gtk_switch_set_active(GTK_SWITCH(ui->sw_floating), ui->floating_dock);
    gtk_range_set_value(GTK_RANGE(ui->sc_icon), ui->dock_size);
    gtk_range_set_value(GTK_RANGE(ui->sc_mag), ui->dock_mag);
    gtk_range_set_value(GTK_RANGE(ui->sc_margin), ui->dock_margin);
    ui->updating = false;
    gtk_widget_queue_draw(ui->preview_area);
}

static void restore_or_stop_live_wallpaper(bool glass_on) {
    if (glass_on) {
        const char *argv[] = { "/usr/bin/gleam-wallpaper", "apply", NULL };
        spawn_argv_bg(argv);
    } else {
        const char *argv[] = { "/usr/bin/gleam-wallpaper", "stop-daemon", NULL };
        spawn_argv_bg(argv);
    }
}

static gboolean on_sw_glass(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->glass_on = state;
    dbus_call_app_bool(ui, "setReduceTransparency", !state);
    ui->manual_override = true;
    set_manual_override(true);
    ui->updating = true;
    gtk_switch_set_active(GTK_SWITCH(ui->sw_override), TRUE);
    ui->updating = false;
    restore_or_stop_live_wallpaper(state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl),
        state ? "Liquid Glass Refraction & Blur enabled." : "Lite Mode enabled (0% GPU blur overhead).");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_corners(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->continuous = state;
    dbus_call_app_bool(ui, "setContinuousCorners", state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl),
        state ? "Continuous squircle corners enabled." : "Standard circular window corners enabled.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_controls(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->colored_ctrl = state;
    dbus_call_app_bool(ui, "setColoredWindowControls", state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl),
        state ? "Colored traffic-light window controls enabled." : "Minimal monochrome window controls enabled.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_dark(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->is_dark = state;
    dbus_call_app_bool(ui, "setDarkMode", state);
    reload_theme_css(ui);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl),
        state ? "Switched to Obsidian Dark Glass." : "Switched to Frosted Pearl Light Glass.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_override(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->manual_override = state;
    set_manual_override(state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl),
        state ? "Manual glass preference locked across reboots." : "Automatic GPU tier detection active on boot.");
    return FALSE;
}

static gboolean on_sw_floating(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->floating_dock = state;
    apply_dock_settings_now(ui);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl),
        state ? "Floating Glass Pill Dock active." : "Full-Width Edge Panel Dock active.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static void on_dock_slider(GtkRange *r, gpointer d) {
    (void)r; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return;
    ui->dock_size = (int)gtk_range_get_value(GTK_RANGE(ui->sc_icon));
    ui->dock_mag = (int)gtk_range_get_value(GTK_RANGE(ui->sc_mag));
    ui->dock_margin = (int)gtk_range_get_value(GTK_RANGE(ui->sc_margin));
    schedule_dock_apply(ui);
    gtk_widget_queue_draw(ui->preview_area);
}

static void on_accent_clicked(GtkButton *b, gpointer d) {
    GlassUI *ui = (GlassUI *)d;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "accent-idx"));
    ui->accent_idx = idx;
    dbus_set_accent(ui, idx);
    char msg[128];
    snprintf(msg, sizeof(msg), "Applied %s glass accent tint.", g_accents[idx].name);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
    gtk_widget_queue_draw(ui->preview_area);
}

static void on_preset_clicked(GtkButton *b, gpointer d) {
    GlassUI *ui = (GlassUI *)d;
    int pid = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "preset-id"));
    ui->manual_override = true;
    set_manual_override(true);

    if (pid == 0) {
        ui->glass_on = true; ui->continuous = true; ui->colored_ctrl = true;
        ui->floating_dock = true; ui->dock_size = 58; ui->dock_mag = 78; ui->dock_margin = 10;
        dbus_call_app_bool(ui, "setReduceTransparency", false);
        dbus_call_app_bool(ui, "setContinuousCorners", true);
        dbus_call_app_bool(ui, "setColoredWindowControls", true);
        restore_or_stop_live_wallpaper(true);
        apply_dock_settings_now(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Full Liquid Glass.");
    } else if (pid == 1) {
        ui->glass_on = true; ui->continuous = true; ui->colored_ctrl = false;
        ui->floating_dock = true; ui->dock_size = 54; ui->dock_mag = 70; ui->dock_margin = 12;
        dbus_call_app_bool(ui, "setReduceTransparency", false);
        dbus_call_app_bool(ui, "setContinuousCorners", true);
        dbus_call_app_bool(ui, "setColoredWindowControls", false);
        restore_or_stop_live_wallpaper(true);
        apply_dock_settings_now(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Frosted Minimal.");
    } else if (pid == 2) {
        ui->glass_on = false; ui->continuous = true; ui->colored_ctrl = true;
        ui->floating_dock = true; ui->dock_size = 54; ui->dock_mag = 64; ui->dock_margin = 8;
        dbus_call_app_bool(ui, "setReduceTransparency", true);
        dbus_call_app_bool(ui, "setContinuousCorners", true);
        restore_or_stop_live_wallpaper(false);
        apply_dock_settings_now(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Crisp Lite Mode (0% blur GPU overhead).");
    } else {
        ui->glass_on = false; ui->continuous = false; ui->colored_ctrl = false;
        ui->floating_dock = false; ui->dock_size = 46; ui->dock_mag = 46; ui->dock_margin = 4;
        dbus_call_app_bool(ui, "setReduceTransparency", true);
        dbus_call_app_bool(ui, "setContinuousCorners", false);
        dbus_call_app_bool(ui, "setColoredWindowControls", false);
        restore_or_stop_live_wallpaper(false);
        apply_dock_settings_now(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Max-FPS Gaming.");
    }
    sync_widgets(ui);
}

static void on_open_wallpapers(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    const char *argv[] = { "/usr/bin/gleam-wallpaper", NULL };
    spawn_argv_bg(argv);
}

static GtkWidget *make_switch_row(const char *title, const char *desc, GtkWidget **out_sw,
                                  GCallback cb, GlassUI *ui) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    GtkWidget *t = gtk_label_new(title);
    gtk_style_context_add_class(gtk_widget_get_style_context(t), "row-title");
    gtk_label_set_xalign(GTK_LABEL(t), 0.0);
    GtkWidget *s = gtk_label_new(desc);
    gtk_style_context_add_class(gtk_widget_get_style_context(s), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(s), 0.0);
    gtk_box_pack_start(GTK_BOX(vb), t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), s, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), vb, TRUE, TRUE, 0);

    GtkWidget *sw = gtk_switch_new();
    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    g_signal_connect(sw, "state-set", cb, ui);
    gtk_box_pack_end(GTK_BOX(row), sw, FALSE, FALSE, 0);
    *out_sw = sw;
    return row;
}

static GtkWidget *make_slider_row(const char *title, double lo, double hi, GtkWidget **out_sc, GlassUI *ui) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *t = gtk_label_new(title);
    gtk_style_context_add_class(gtk_widget_get_style_context(t), "row-title");
    gtk_widget_set_size_request(t, 175, -1);
    gtk_label_set_xalign(GTK_LABEL(t), 0.0);
    gtk_box_pack_start(GTK_BOX(row), t, FALSE, FALSE, 0);

    GtkWidget *sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, 2.0);
    gtk_scale_set_value_pos(GTK_SCALE(sc), GTK_POS_RIGHT);
    gtk_scale_set_digits(GTK_SCALE(sc), 0);
    g_signal_connect(sc, "value-changed", G_CALLBACK(on_dock_slider), ui);
    gtk_box_pack_start(GTK_BOX(row), sc, TRUE, TRUE, 0);
    *out_sc = sc;
    return row;
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);

    GlassUI ui;
    memset(&ui, 0, sizeof(ui));
    ui.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    load_initial_state(&ui);

    ui.css = gtk_css_provider_new();
    reload_theme_css(&ui);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(ui.css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Liquid Glass Settings");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 610, 650);
    gtk_window_set_position(GTK_WINDOW(ui.window), GTK_WIN_POS_CENTER);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(ui.window), scroll);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(root), 18);
    gtk_container_add(GTK_CONTAINER(scroll), root);

    GtkWidget *title = gtk_label_new("Advanced Liquid Glass Settings");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    GtkWidget *sub = gtk_label_new("Tune compositor refraction, squircle corners, accent tint, and floating glass dock live");
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
    gtk_box_pack_start(GTK_BOX(root), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), sub, FALSE, FALSE, 0);

    ui.preview_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(ui.preview_area, -1, 146);
    g_signal_connect(ui.preview_area, "draw", G_CALLBACK(on_preview_draw), &ui);
    gtk_box_pack_start(GTK_BOX(root), ui.preview_area, FALSE, FALSE, 0);

    GtkWidget *prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    const char *pnames[4] = { "Full Liquid Glass", "Frosted Minimal", "Crisp Lite", "Max-FPS Gaming" };
    for (int i = 0; i < 4; i++) {
        GtkWidget *pb = gtk_button_new_with_label(pnames[i]);
        gtk_style_context_add_class(gtk_widget_get_style_context(pb), "preset-btn");
        g_object_set_data(G_OBJECT(pb), "preset-id", GINT_TO_POINTER(i));
        g_signal_connect(pb, "clicked", G_CALLBACK(on_preset_clicked), &ui);
        gtk_box_pack_start(GTK_BOX(prow), pb, TRUE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), prow, FALSE, FALSE, 0);

    GtkWidget *gcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(gcard), "card-box");
    GtkWidget *ghdr = gtk_label_new("Compositor & Surface Glass");
    gtk_style_context_add_class(gtk_widget_get_style_context(ghdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(ghdr), 0.0);
    gtk_box_pack_start(GTK_BOX(gcard), ghdr, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Liquid Glass Refraction & Blur", "Real-time frosted translucency across Dock, Control Center & panels", &ui.sw_glass, G_CALLBACK(on_sw_glass), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Continuous Squircle Corners", "Smooth continuous superellipse curvature on windows & cards", &ui.sw_corners, G_CALLBACK(on_sw_corners), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Colored Window Controls", "Vibrant traffic-light close / minimize / maximize buttons", &ui.sw_controls, G_CALLBACK(on_sw_controls), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Obsidian Dark Glass", "Switch between Frosted Pearl Light Mode and Smoked Obsidian Dark Mode", &ui.sw_dark, G_CALLBACK(on_sw_dark), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Lock Manual Glass on Legacy GPUs", "Prevent boot tuner from auto-enabling Lite Mode on older graphics", &ui.sw_override, G_CALLBACK(on_sw_override), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), gcard, FALSE, FALSE, 0);

    GtkWidget *acard = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(acard), "card-box");
    GtkWidget *albl = gtk_label_new("Accent Glass Tint");
    gtk_style_context_add_class(gtk_widget_get_style_context(albl), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(albl), 0.0);
    gtk_box_pack_start(GTK_BOX(acard), albl, TRUE, TRUE, 0);

    GtkWidget *sbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    for (int i = 0; i < NUM_ACCENTS; i++) {
        GtkWidget *sb = gtk_button_new();
        gtk_widget_set_tooltip_text(sb, g_accents[i].name);
        gtk_style_context_add_class(gtk_widget_get_style_context(sb), "swatch-btn");
        GtkCssProvider *sp = gtk_css_provider_new();
        char sc[128];
        snprintf(sc, sizeof(sc), "button { background: %s; }", g_accents[i].hex);
        gtk_css_provider_load_from_data(sp, sc, -1, NULL);
        gtk_style_context_add_provider(gtk_widget_get_style_context(sb), GTK_STYLE_PROVIDER(sp), GTK_STYLE_PROVIDER_PRIORITY_USER);
        g_object_unref(sp);
        g_object_set_data(G_OBJECT(sb), "accent-idx", GINT_TO_POINTER(i));
        g_signal_connect(sb, "clicked", G_CALLBACK(on_accent_clicked), &ui);
        gtk_box_pack_start(GTK_BOX(sbox), sb, FALSE, FALSE, 0);
    }
    gtk_box_pack_end(GTK_BOX(acard), sbox, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), acard, FALSE, FALSE, 0);

    GtkWidget *dcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(dcard), "card-box");
    GtkWidget *dhdr = gtk_label_new("Glass Dock Geometry");
    gtk_style_context_add_class(gtk_widget_get_style_context(dhdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(dhdr), 0.0);
    gtk_box_pack_start(GTK_BOX(dcard), dhdr, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(dcard), make_switch_row("Floating Glass Pill Dock", "Detached rounded glass dock (OFF = full-width edge panel)", &ui.sw_floating, G_CALLBACK(on_sw_floating), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(dcard), make_slider_row("Dock Icon Size (px)", 42, 72, &ui.sc_icon, &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(dcard), make_slider_row("Hover Magnification (px)", 46, 96, &ui.sc_mag, &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(dcard), make_slider_row("Floating Edge Margin (px)", 4, 22, &ui.sc_margin, &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), dcard, FALSE, FALSE, 0);

    GtkWidget *ftr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(ftr), "footer-bar");
    ui.status_lbl = gtk_label_new("Changes apply live to GleamOS desktop.");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.status_lbl), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(ui.status_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(ftr), ui.status_lbl, TRUE, TRUE, 0);

    GtkWidget *wp_btn = gtk_button_new_with_label("Wallpaper Studio...");
    gtk_style_context_add_class(gtk_widget_get_style_context(wp_btn), "pill-btn");
    g_signal_connect(wp_btn, "clicked", G_CALLBACK(on_open_wallpapers), &ui);
    gtk_box_pack_end(GTK_BOX(ftr), wp_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ftr, FALSE, FALSE, 0);

    sync_widgets(&ui);
    gtk_widget_show_all(ui.window);
    gtk_main();

    if (ui.dock_timer_id) {
        g_source_remove(ui.dock_timer_id);
        apply_dock_settings_now(&ui);
    }
    if (ui.wp_pixbuf) g_object_unref(ui.wp_pixbuf);
    if (ui.css) g_object_unref(ui.css);
    if (ui.bus) g_object_unref(ui.bus);
    return 0;
}
