/*
 * gleam-glass-ui.c
 * Advanced Liquid Glass & Appearance Settings for GleamOS 1.1.2 (Wayland + GTK3 + Cairo).
 * - Solid crisp #FFFFFF Light / #1B1E26 Dark UI synced to Cutefish Appearance
 * - Live interactive Cairo glass preview rendered over the user's real current wallpaper
 * - 4 one-click presets: Liquid Glass, Frosted Minimal, Crisp Lite, Max-FPS Gaming
 * - Direct live DBus controls for org.cutefish.Services.Appearance & org.cutefish.Dock:
 *   Liquid Glass Refraction/Blur, Continuous Squircle Corners (uContinuousCorners),
 *   Colored Traffic-Light Window Controls, Dark Glass Mode, Accent Tint, Legacy GPU override,
 *   and Glass Dock Style / Icon Size / Magnification / Edge Margin.
 */

#define _GNU_SOURCE
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cairo.h>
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
    bool glass_on;        /* !reduceTransparency */
    bool continuous;      /* continuousCorners */
    bool colored_ctrl;    /* coloredWindowControls */
    bool manual_override; /* ~/.config/gleam/manual-glass */
    bool floating_dock;   /* Dock Style == 0 */
    int accent_idx;
    int dock_size;
    int dock_mag;
    int dock_margin;
    bool updating;
} GlassUI;

static bool dbus_get_bool(const char *prop, bool fallback) {
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "gdbus call --session --dest org.cutefish.Services "
             "--object-path /org/cutefish/Services/Appearance "
             "--method org.freedesktop.DBus.Properties.Get "
             "org.cutefish.Services.Appearance %s 2>/dev/null", prop);
    FILE *p = popen(cmd, "r");
    if (!p) return fallback;
    char buf[128] = {0};
    bool res = fallback;
    if (fgets(buf, sizeof(buf), p)) {
        if (strstr(buf, "true")) res = true;
        else if (strstr(buf, "false")) res = false;
    }
    pclose(p);
    return res;
}

static void dbus_call_app_bool(const char *method, bool val) {
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "gdbus call --session --dest org.cutefish.Services "
             "--object-path /org/cutefish/Services/Appearance "
             "--method org.cutefish.Services.Appearance.%s %s >/dev/null 2>&1 &",
             method, val ? "true" : "false");
    int r = system(cmd); (void)r;
}

static void dbus_set_accent(int idx) {
    if (idx < 0 || idx >= NUM_ACCENTS) idx = 0;
    /* Try int32 first, fallback to hex string depending on Cutefish Services build */
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "(gdbus call --session --dest org.cutefish.Services "
             "--object-path /org/cutefish/Services/Appearance "
             "--method org.cutefish.Services.Appearance.setAccentColor %d "
             "|| gdbus call --session --dest org.cutefish.Services "
             "--object-path /org/cutefish/Services/Appearance "
             "--method org.cutefish.Services.Appearance.setAccentColor '%s') >/dev/null 2>&1 &",
             idx, g_accents[idx].hex);
    int r = system(cmd); (void)r;
}

static void persist_shell_conf_int(const char *key, int val) {
    const char *home = getenv("HOME");
    if (!home) return;
    char cmd[768];
    snprintf(cmd, sizeof(cmd),
             "mkdir -p '%s/.config/cutefish'; f='%s/.config/cutefish/shell.conf'; "
             "[ -f \"$f\" ] || printf '[Dock]\\n' > \"$f\"; "
             "if grep -q '^%s=' \"$f\"; then sed -i 's/^%s=.*/%s=%d/' \"$f\"; "
             "else printf '%s=%d\\n' >> \"$f\"; fi",
             home, home, key, key, key, val, key, val);
    int r = system(cmd); (void)r;
}

static void apply_dock_settings(GlassUI *ui) {
    int style = ui->floating_dock ? 0 : 1;
    persist_shell_conf_int("Style", style);
    persist_shell_conf_int("IconSize", ui->dock_size);
    persist_shell_conf_int("MagnifiedIconSize", ui->dock_mag);
    persist_shell_conf_int("EdgeMargins", ui->dock_margin);

    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "(gdbus call --session --dest org.cutefish.Dock --object-path /Dock --method org.cutefish.Dock.setStyle %d; "
             "gdbus call --session --dest org.cutefish.Dock --object-path /Dock --method org.cutefish.Dock.setIconSize %d; "
             "gdbus call --session --dest org.cutefish.Dock --object-path /Dock --method org.cutefish.Dock.setMagnifiedIconSize %d; "
             "gdbus call --session --dest org.cutefish.Dock --object-path /Dock --method org.cutefish.Dock.setEdgeMargins %d) >/dev/null 2>&1 &",
             style, ui->dock_size, ui->dock_mag, ui->dock_margin);
    int r = system(cmd); (void)r;
}

static void set_manual_override(bool on) {
    const char *home = getenv("HOME");
    if (!home) return;
    char dir[512], flag[560];
    snprintf(dir, sizeof(dir), "%s/.config/gleam", home);
    g_mkdir_with_parents(dir, 0755);
    snprintf(flag, sizeof(flag), "%s/manual-glass", dir);
    if (on) {
        FILE *f = fopen(flag, "w");
        if (f) { fputs("1\n", f); fclose(f); }
    } else {
        unlink(flag);
    }
}

static void load_initial_state(GlassUI *ui) {
    ui->is_dark = dbus_get_bool("isDarkMode", false);
    ui->glass_on = !dbus_get_bool("reduceTransparency", false);
    ui->continuous = dbus_get_bool("continuousCorners", true);
    ui->colored_ctrl = dbus_get_bool("coloredWindowControls", true);
    ui->accent_idx = 0;
    ui->floating_dock = true;
    ui->dock_size = 58;
    ui->dock_mag = 78;
    ui->dock_margin = 10;

    const char *home = getenv("HOME");
    if (home) {
        char p[560];
        snprintf(p, sizeof(p), "%s/.config/gleam/manual-glass", home);
        ui->manual_override = (access(p, F_OK) == 0);

        snprintf(p, sizeof(p), "%s/.config/cutefish/shell.conf", home);
        FILE *f = fopen(p, "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "Style=", 6) == 0) ui->floating_dock = (atoi(line + 6) == 0);
                else if (strncmp(line, "IconSize=", 9) == 0) ui->dock_size = atoi(line + 9);
                else if (strncmp(line, "MagnifiedIconSize=", 18) == 0) ui->dock_mag = atoi(line + 18);
                else if (strncmp(line, "EdgeMargins=", 12) == 0) ui->dock_margin = atoi(line + 12);
            }
            fclose(f);
        }
    }

    /* Load active wallpaper for live glass preview (fallback to Aurora Fjord) */
    const char *wp = "/usr/share/backgrounds/cutefishos/gleam-aurora.jpg";
    char wp_buf[512] = {0};
    FILE *p = popen("gdbus call --session --dest org.cutefish.Services "
                    "--object-path /org/cutefish/Services/Appearance "
                    "--method org.freedesktop.DBus.Properties.Get "
                    "org.cutefish.Services.Appearance wallpaper 2>/dev/null", "r");
    if (p) {
        if (fgets(wp_buf, sizeof(wp_buf), p)) {
            char *q1 = strchr(wp_buf, '\'');
            char *q2 = q1 ? strchr(q1 + 1, '\'') : NULL;
            if (q1 && q2 && q2 > q1 + 1) {
                *q2 = '\0';
                if (access(q1 + 1, R_OK) == 0) wp = q1 + 1;
            }
        }
        pclose(p);
    }
    if (access(wp, R_OK) != 0) wp = "/usr/share/backgrounds/cutefishos/gleam-dark.png";
    ui->wp_pixbuf = gdk_pixbuf_new_from_file_at_scale(wp, 620, 220, FALSE, NULL);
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

    /* Wallpaper backdrop */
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

    /* Simulated top bar */
    cairo_set_source_rgba(cr, ui->is_dark ? 0.06 : 0.96, ui->is_dark ? 0.09 : 0.97, ui->is_dark ? 0.14 : 0.99,
                          ui->glass_on ? 0.48 : 0.94);
    cairo_rectangle(cr, 0, 0, aw, 18);
    cairo_fill(cr);

    /* Simulated Liquid Glass Control Center Card */
    double rad = ui->continuous ? 16.0 : 8.0;
    double cx = aw - 196.0, cy = 26.0, cw = 180.0, ch = 92.0;
    cairo_rrect(cr, cx, cy, cw, ch, rad);
    if (ui->is_dark) {
        cairo_set_source_rgba(cr, 0.10, 0.13, 0.19, ui->glass_on ? 0.56 : 0.96);
    } else {
        cairo_set_source_rgba(cr, 0.97, 0.98, 1.00, ui->glass_on ? 0.64 : 0.97);
    }
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, ui->glass_on ? 0.34 : 0.16);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    /* Active accent tile inside preview */
    cairo_rrect(cr, cx + 10, cy + 10, 76, 30, rad * 0.55);
    cairo_set_source_rgba(cr, ac->r, ac->g, ac->b, ui->glass_on ? 0.86 : 1.0);
    cairo_fill(cr);

    cairo_rrect(cr, cx + 94, cy + 10, 76, 30, rad * 0.55);
    cairo_set_source_rgba(cr, ui->is_dark ? 1.0 : 0.1, ui->is_dark ? 1.0 : 0.15, ui->is_dark ? 1.0 : 0.25, 0.14);
    cairo_fill(cr);

    /* Slider inside preview */
    cairo_rrect(cr, cx + 10, cy + 54, 160, 10, 5.0);
    cairo_set_source_rgba(cr, ui->is_dark ? 1.0 : 0.0, ui->is_dark ? 1.0 : 0.0, ui->is_dark ? 1.0 : 0.0, 0.18);
    cairo_fill(cr);
    cairo_rrect(cr, cx + 10, cy + 54, 120, 10, 5.0);
    cairo_set_source_rgba(cr, ac->r, ac->g, ac->b, 0.95);
    cairo_fill(cr);

    /* Simulated App Window on left showing window controls & corner curvature */
    double wx = 18.0, wy = 28.0, ww = 210.0, wh = 88.0;
    cairo_rrect(cr, wx, wy, ww, wh, rad);
    if (ui->is_dark) cairo_set_source_rgba(cr, 0.11, 0.13, 0.18, ui->glass_on ? 0.72 : 0.98);
    else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, ui->glass_on ? 0.78 : 0.99);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.28);
    cairo_stroke(cr);

    /* Traffic-light or monochrome window controls */
    double dots[3][3] = {
        { 0.96, 0.34, 0.34 },
        { 0.96, 0.74, 0.24 },
        { 0.24, 0.80, 0.44 }
    };
    for (int i = 0; i < 3; i++) {
        cairo_arc(cr, wx + 16 + i * 14, wy + 14, 4.5, 0, 2 * M_PI);
        if (ui->colored_ctrl) cairo_set_source_rgb(cr, dots[i][0], dots[i][1], dots[i][2]);
        else cairo_set_source_rgba(cr, ui->is_dark ? 0.75 : 0.45, ui->is_dark ? 0.78 : 0.48, ui->is_dark ? 0.85 : 0.55, 0.75);
        cairo_fill(cr);
    }

    /* Simulated Glass Dock at bottom */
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

static gboolean on_sw_glass(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->glass_on = state;
    dbus_call_app_bool("setReduceTransparency", !state);
    if (state) { ui->manual_override = true; set_manual_override(true); sync_widgets(ui); }
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), state ? "Liquid Glass Refraction & Blur enabled." : "Lite Mode enabled (0% GPU blur overhead).");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_corners(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->continuous = state;
    dbus_call_app_bool("setContinuousCorners", state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), state ? "Continuous Apple-style squircle corners enabled." : "Standard circular window corners enabled.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_controls(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->colored_ctrl = state;
    dbus_call_app_bool("setColoredWindowControls", state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), state ? "Colored traffic-light window controls enabled." : "Minimal monochrome window controls enabled.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_dark(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->is_dark = state;
    dbus_call_app_bool("setDarkMode", state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), state ? "Switched to Obsidian Dark Glass." : "Switched to Frosted Pearl Light Glass.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static gboolean on_sw_override(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->manual_override = state;
    set_manual_override(state);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), state ? "Manual glass preference locked across reboots." : "Automatic GPU tier detection active on boot.");
    return FALSE;
}

static gboolean on_sw_floating(GtkSwitch *s, gboolean state, gpointer d) {
    (void)s; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return FALSE;
    ui->floating_dock = state;
    apply_dock_settings(ui);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), state ? "Floating Glass Pill Dock active." : "Full-Width Edge Panel Dock active.");
    gtk_widget_queue_draw(ui->preview_area);
    return FALSE;
}

static void on_dock_slider(GtkRange *r, gpointer d) {
    (void)r; GlassUI *ui = (GlassUI *)d;
    if (ui->updating) return;
    ui->dock_size = (int)gtk_range_get_value(GTK_RANGE(ui->sc_icon));
    ui->dock_mag = (int)gtk_range_get_value(GTK_RANGE(ui->sc_mag));
    ui->dock_margin = (int)gtk_range_get_value(GTK_RANGE(ui->sc_margin));
    apply_dock_settings(ui);
    gtk_widget_queue_draw(ui->preview_area);
}

static void on_accent_clicked(GtkButton *b, gpointer d) {
    GlassUI *ui = (GlassUI *)d;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "accent-idx"));
    ui->accent_idx = idx;
    dbus_set_accent(idx);
    char msg[128];
    snprintf(msg, sizeof(msg), "Applied %s glass accent tint.", g_accents[idx].name);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
    gtk_widget_queue_draw(ui->preview_area);
}

static void on_preset_clicked(GtkButton *b, gpointer d) {
    GlassUI *ui = (GlassUI *)d;
    int pid = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "preset-id"));
    if (pid == 0) { /* Full Liquid Glass */
        ui->glass_on = true; ui->continuous = true; ui->colored_ctrl = true;
        ui->floating_dock = true; ui->manual_override = true; ui->dock_size = 58; ui->dock_mag = 78; ui->dock_margin = 10;
        set_manual_override(true);
        dbus_call_app_bool("setReduceTransparency", false);
        dbus_call_app_bool("setContinuousCorners", true);
        dbus_call_app_bool("setColoredWindowControls", true);
        apply_dock_settings(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Full Liquid Glass.");
    } else if (pid == 1) { /* Frosted Minimal */
        ui->glass_on = true; ui->continuous = true; ui->colored_ctrl = false;
        ui->floating_dock = true; ui->manual_override = true; ui->dock_size = 54; ui->dock_mag = 70; ui->dock_margin = 12;
        set_manual_override(true);
        dbus_call_app_bool("setReduceTransparency", false);
        dbus_call_app_bool("setContinuousCorners", true);
        dbus_call_app_bool("setColoredWindowControls", false);
        apply_dock_settings(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Frosted Minimal.");
    } else if (pid == 2) { /* Crisp Lite */
        ui->glass_on = false; ui->continuous = true; ui->colored_ctrl = true;
        ui->floating_dock = true; ui->dock_size = 54; ui->dock_mag = 64; ui->dock_margin = 8;
        dbus_call_app_bool("setReduceTransparency", true);
        dbus_call_app_bool("setContinuousCorners", true);
        int r = system("pkill -f '[/]usr/libexec/cutefish-compat/gleam-wallpaper-daemon' 2>/dev/null &"); (void)r;
        apply_dock_settings(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Crisp Lite Mode (0% blur GPU overhead).");
    } else { /* Max-FPS Gaming */
        ui->glass_on = false; ui->continuous = false; ui->colored_ctrl = false;
        ui->floating_dock = false; ui->dock_size = 46; ui->dock_mag = 46; ui->dock_margin = 4;
        dbus_call_app_bool("setReduceTransparency", true);
        dbus_call_app_bool("setContinuousCorners", false);
        dbus_call_app_bool("setColoredWindowControls", false);
        int r = system("pkill -f '[/]usr/libexec/cutefish-compat/gleam-wallpaper-daemon' 2>/dev/null &"); (void)r;
        apply_dock_settings(ui);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Preset applied: Max-FPS Gaming.");
    }
    sync_widgets(ui);
}

static void on_open_wallpapers(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    int r = system("/usr/bin/gleam-wallpaper >/dev/null 2>&1 &");
    (void)r;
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
    gtk_widget_set_size_request(t, 165, -1);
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
    setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    GlassUI ui;
    memset(&ui, 0, sizeof(ui));
    load_initial_state(&ui);

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = ui.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 21px; font-weight: 700; color: #FFFFFF; }\n"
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
        ".title-lg { font-size: 21px; font-weight: 700; color: #111520; }\n"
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

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Liquid Glass Settings");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 610, 740);
    gtk_window_set_position(GTK_WINDOW(ui.window), GTK_WIN_POS_CENTER);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(ui.window), scroll);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(root), 20);
    gtk_container_add(GTK_CONTAINER(scroll), root);

    /* Header */
    GtkWidget *title = gtk_label_new("Advanced Liquid Glass Settings");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    GtkWidget *sub = gtk_label_new("Tune compositor refraction, squircle corners, accent tint, and floating glass dock live");
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
    gtk_box_pack_start(GTK_BOX(root), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), sub, FALSE, FALSE, 0);

    /* Live Interactive Glass Preview */
    ui.preview_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(ui.preview_area, -1, 152);
    g_signal_connect(ui.preview_area, "draw", G_CALLBACK(on_preview_draw), &ui);
    gtk_box_pack_start(GTK_BOX(root), ui.preview_area, FALSE, FALSE, 0);

    /* 1-Click Presets */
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

    /* Compositor & Glass Controls Card */
    GtkWidget *gcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(gcard), "card-box");
    GtkWidget *ghdr = gtk_label_new("Compositor & Surface Glass");
    gtk_style_context_add_class(gtk_widget_get_style_context(ghdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(ghdr), 0.0);
    gtk_box_pack_start(GTK_BOX(gcard), ghdr, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Liquid Glass Refraction & Blur", "Real-time frosted translucency across Dock, Control Center & panels", &ui.sw_glass, G_CALLBACK(on_sw_glass), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Continuous Squircle Corners", "Smooth Apple-style continuous superellipse curvature on windows & cards", &ui.sw_corners, G_CALLBACK(on_sw_corners), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Colored Window Controls", "Vibrant traffic-light close / minimize / maximize buttons", &ui.sw_controls, G_CALLBACK(on_sw_controls), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Obsidian Dark Glass", "Switch between Frosted Pearl Light Mode and Smoked Obsidian Dark Mode", &ui.sw_dark, G_CALLBACK(on_sw_dark), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gcard), make_switch_row("Lock Manual Glass on Legacy GPUs", "Prevent boot tuner from auto-enabling Lite Mode on pre-2013 graphics", &ui.sw_override, G_CALLBACK(on_sw_override), &ui), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), gcard, FALSE, FALSE, 0);

    /* Accent Glass Tint Card */
    GtkWidget *acard = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(acard), "card-box");
    GtkWidget *albl = gtk_label_new("Accent Glass Tint");
    gtk_style_context_add_class(gtk_widget_get_style_context(albl), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(albl), 0.0);
    gtk_box_pack_start(GTK_BOX(acard), albl, TRUE, TRUE, 0);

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
        gtk_box_pack_end(GTK_BOX(acard), sb, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), acard, FALSE, FALSE, 0);

    /* Glass Dock Tuning Card */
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

    /* Footer */
    GtkWidget *ftr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(ftr), "footer-bar");
    ui.status_lbl = gtk_label_new("Changes apply live to Cutefish Wayland compositor.");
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
    if (ui.wp_pixbuf) g_object_unref(ui.wp_pixbuf);
    return 0;
}
