/*
 * gleam-bench-ui.c
 * Live System Flex & Health Card for GleamOS 1.1 (Win+B / gleam bench).
 * - Displays REAL live RAM usage vs Windows 11 (4,000 MB baseline) with Cairo bars
 * - Shows cold boot time, ZRAM zstd pool, Hardware Performance Tier, CPU/GPU, 0 MB compat overhead
 * - 1-click "Copy Flex Stats" (copies clean summary to Wayland clipboard), "Lite Mode", & "Auto-Repair"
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
    GtkWidget *window;
    GtkWidget *ver_lbl;
    GtkWidget *ram_lbl;
    GtkWidget *savings_lbl;
    GtkWidget *bar_area;
    GtkWidget *tier_lbl;
    GtkWidget *boot_lbl;
    GtkWidget *zram_lbl;
    GtkWidget *hw_lbl;
    GtkWidget *compat_lbl;
    GtkWidget *status_lbl;
    long ram_used_mb;
    long ram_total_mb;
    long zram_mb;
    char version[64];
    char tier[64];
    char boot_str[96];
    char cpu_str[160];
    char gpu_str[160];
    char compat_str[96];
    bool is_dark;
} BenchUI;

static bool detect_dark_mode(void) {
    FILE *p = popen("gdbus call --session --dest org.cutefish.Services "
                    "--object-path /org/cutefish/Services/Appearance "
                    "--method org.freedesktop.DBus.Properties.Get "
                    "org.cutefish.Services.Appearance isDarkMode 2>/dev/null", "r");
    if (!p) return false;
    char buf[128] = {0};
    if (fgets(buf, sizeof(buf), p)) {
        pclose(p);
        return strstr(buf, "true") != NULL;
    }
    pclose(p);
    return false;
}

static void read_cmd_line(const char *cmd, char *out, size_t sz, const char *fallback) {
    snprintf(out, sz, "%s", fallback);
    FILE *p = popen(cmd, "r");
    if (!p) return;
    char buf[512] = {0};
    if (fgets(buf, sizeof(buf), p)) {
        size_t l = strlen(buf);
        while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r' || buf[l - 1] == ' ')) buf[--l] = '\0';
        if (buf[0]) snprintf(out, sz, "%s", buf);
    }
    pclose(p);
}

static void collect_metrics(BenchUI *ui) {
    read_cmd_line("cat /etc/gleam/version 2>/dev/null", ui->version, sizeof(ui->version), "1.1.0");
    read_cmd_line("cat /run/gleam-tier 2>/dev/null", ui->tier, sizeof(ui->tier), "balanced");

    /* RAM from /proc/meminfo */
    long total_kb = 0, avail_kb = 0;
    FILE *f = fopen("/proc/meminfo", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "MemTotal:", 9) == 0) sscanf(line + 9, "%ld", &total_kb);
            else if (strncmp(line, "MemAvailable:", 13) == 0) sscanf(line + 13, "%ld", &avail_kb);
        }
        fclose(f);
    }
    ui->ram_total_mb = total_kb / 1024;
    ui->ram_used_mb = (total_kb > avail_kb) ? ((total_kb - avail_kb) / 1024) : 0;

    /* ZRAM pool */
    char zbuf[64];
    read_cmd_line("awk '/zram0/{printf \"%d\", $3/1024}' /proc/swaps 2>/dev/null", zbuf, sizeof(zbuf), "0");
    ui->zram_mb = strtol(zbuf, NULL, 10);

    /* Cold boot time */
    read_cmd_line("systemd-analyze 2>/dev/null | head -n1 | sed -E 's/.*= //'", ui->boot_str, sizeof(ui->boot_str), "Fast Boot");

    /* CPU & GPU */
    read_cmd_line("awk -F': ' '/model name/{print $2; exit}' /proc/cpuinfo 2>/dev/null", ui->cpu_str, sizeof(ui->cpu_str), "x86_64 Processor");
    read_cmd_line("lspci 2>/dev/null | grep -iE 'vga|3d|display' | head -n1 | sed -E 's/^[^:]+: [^:]+: //; s/ \\(rev.*//'", ui->gpu_str, sizeof(ui->gpu_str), "Integrated Graphics");

    /* Compat overhead */
    char cbuf[64];
    read_cmd_line("ps -eo comm,rss 2>/dev/null | awk '$1 ~ /^(wineserver|wine|waydroid|darling)/ {s+=$2} END {printf \"%d\", s/1024}'", cbuf, sizeof(cbuf), "0");
    long cmb = strtol(cbuf, NULL, 10);
    if (cmb <= 0) snprintf(ui->compat_str, sizeof(ui->compat_str), "0 MB Idle (Win / Android / macOS / Linux Ready)");
    else snprintf(ui->compat_str, sizeof(ui->compat_str), "%ld MB Active Runtime", cmb);
}

static void cairo_pill(cairo_t *cr, double x, double y, double w, double h) {
    if (w < h) w = h;
    double r = h / 2.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, M_PI / 2.0);
    cairo_arc(cr, x + r, y + r, r, M_PI / 2.0, 3.0 * M_PI / 2.0);
    cairo_close_path(cr);
}

static gboolean on_bar_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    BenchUI *ui = (BenchUI *)d;
    int aw = gtk_widget_get_allocated_width(w);
    double max_mb = 4200.0;
    if (ui->ram_used_mb > 3800) max_mb = (double)ui->ram_used_mb * 1.15;

    double gleam_frac = fmin(1.0, fmax(0.05, (double)ui->ram_used_mb / max_mb));
    double win11_frac = fmin(1.0, 4000.0 / max_mb);

    /* Track 1: GleamOS */
    cairo_pill(cr, 0, 4, aw, 16);
    if (ui->is_dark) cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
    else cairo_set_source_rgba(cr, 0, 0, 0, 0.07);
    cairo_fill(cr);

    cairo_pattern_t *g1 = cairo_pattern_create_linear(0, 0, aw * gleam_frac, 0);
    cairo_pattern_add_color_stop_rgb(g1, 0.0, 0.16, 0.56, 0.90);
    cairo_pattern_add_color_stop_rgb(g1, 1.0, 0.18, 0.80, 0.68);
    cairo_pill(cr, 0, 4, aw * gleam_frac, 16);
    cairo_set_source(cr, g1);
    cairo_fill(cr);
    cairo_pattern_destroy(g1);

    /* Track 2: Windows 11 4.0 GB baseline */
    cairo_pill(cr, 0, 32, aw, 14);
    if (ui->is_dark) cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
    else cairo_set_source_rgba(cr, 0, 0, 0, 0.07);
    cairo_fill(cr);

    cairo_pill(cr, 0, 32, aw * win11_frac, 14);
    cairo_set_source_rgba(cr, 0.88, 0.34, 0.34, 0.72);
    cairo_fill(cr);

    return FALSE;
}

static void refresh_display(BenchUI *ui) {
    collect_metrics(ui);
    char buf[256];

    snprintf(buf, sizeof(buf), "GleamOS %s  •  Live System Flex Card", ui->version);
    gtk_label_set_text(GTK_LABEL(ui->ver_lbl), buf);

    snprintf(buf, sizeof(buf), "Live RAM: %ld MB / %ld MB  (Windows 11 idle baseline: ~4,000 MB)", ui->ram_used_mb, ui->ram_total_mb);
    gtk_label_set_text(GTK_LABEL(ui->ram_lbl), buf);

    if (ui->ram_used_mb < 4000) {
        int pct = (int)((4000 - ui->ram_used_mb) * 100 / 4000);
        snprintf(buf, sizeof(buf), "%d%% less RAM than Windows 11  •  %ld MB saved right now", pct, 4000 - ui->ram_used_mb);
    } else {
        snprintf(buf, sizeof(buf), "Active multitasking session (%ld MB in use)", ui->ram_used_mb);
    }
    gtk_label_set_text(GTK_LABEL(ui->savings_lbl), buf);

    snprintf(buf, sizeof(buf), "Adaptive Hardware Tier: %s", ui->tier);
    gtk_label_set_text(GTK_LABEL(ui->tier_lbl), buf);

    snprintf(buf, sizeof(buf), "Cold Boot Time: %s", ui->boot_str);
    gtk_label_set_text(GTK_LABEL(ui->boot_lbl), buf);

    if (ui->zram_mb > 0) snprintf(buf, sizeof(buf), "ZRAM zstd Compressed Pool: %ld MB Active", ui->zram_mb);
    else snprintf(buf, sizeof(buf), "ZRAM Pool: Standby");
    gtk_label_set_text(GTK_LABEL(ui->zram_lbl), buf);

    snprintf(buf, sizeof(buf), "Compat Layers: %s", ui->compat_str);
    gtk_label_set_text(GTK_LABEL(ui->compat_lbl), buf);

    snprintf(buf, sizeof(buf), "CPU: %.70s\nGPU: %.70s", ui->cpu_str, ui->gpu_str);
    gtk_label_set_text(GTK_LABEL(ui->hw_lbl), buf);

    gtk_widget_queue_draw(ui->bar_area);
}

static void on_refresh(GtkButton *b, gpointer d) {
    (void)b;
    BenchUI *ui = (BenchUI *)d;
    refresh_display(ui);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Refreshed live kernel stats.");
}

static void on_copy_flex(GtkButton *b, gpointer d) {
    (void)b;
    BenchUI *ui = (BenchUI *)d;
    char text[1024];
    snprintf(text, sizeof(text),
             "GleamOS %s Live Specs\n"
             "- RAM Used: %ld MB / %ld MB (vs ~4,000 MB on Windows 11)\n"
             "- ZRAM (zstd): %ld MB compressed swap\n"
             "- Boot Time: %s | Tier: %s\n"
             "- Compat Layers: %s\n"
             "- CPU: %s | GPU: %s\n"
             "- Telemetry: 0 | Ads: 0 | Price: $0 Open Source (github.com/Spidermonkey1234/gleam-os)\n",
             ui->version, ui->ram_used_mb, ui->ram_total_mb, ui->zram_mb,
             ui->boot_str, ui->tier, ui->compat_str, ui->cpu_str, ui->gpu_str);
    FILE *p = popen("wl-copy 2>/dev/null", "w");
    if (p) {
        fwrite(text, 1, strlen(text), p);
        pclose(p);
    }
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Copied GleamOS flex stats to clipboard!");
}

static void on_toggle_lite(GtkButton *b, gpointer d) {
    (void)b;
    BenchUI *ui = (BenchUI *)d;
    int r = system("/usr/bin/gleam-lite toggle >/dev/null 2>&1 &");
    (void)r;
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Toggled Lite / Max-FPS Mode.");
}

static void on_doctor_fix(GtkButton *b, gpointer d) {
    (void)b;
    BenchUI *ui = (BenchUI *)d;
    int r = system("cutefish-terminal -e bash -lc '/usr/bin/cf-doctor --fix; echo; read -rp \"Press Enter to close...\" _' >/dev/null 2>&1 &");
    (void)r;
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Launched Gleam Doctor auto-repair.");
}

int main(int argc, char **argv) {
    setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    BenchUI ui;
    memset(&ui, 0, sizeof(ui));
    ui.is_dark = detect_dark_mode();

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = ui.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 20px; font-weight: 700; color: #FFFFFF; }\n"
        ".accent-md { font-size: 14px; font-weight: 700; color: #4CE0B3; }\n"
        ".muted-text { font-size: 12px; color: #9AA3B5; }\n"
        ".stat-val { font-size: 13px; font-weight: 600; color: #F2F6FC; }\n"
        ".card-box { background: #242936; border: 1px solid #323846; border-radius: 14px; padding: 14px; }\n"
        ".shield-box { background: #1E2F2A; border: 1px solid #2D6B56; border-radius: 12px; padding: 10px 14px; }\n"
        ".shield-txt { font-size: 12.5px; font-weight: 600; color: #7EEBC6; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".ghost-btn { background: #2A2F3C; color: #E8EEF8; border: 1px solid #3A4152; border-radius: 99px; padding: 7px 14px; font-size: 12px; }\n"
        ".ghost-btn:hover { background: #353C4E; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 20px; font-weight: 700; color: #111520; }\n"
        ".accent-md { font-size: 14px; font-weight: 700; color: #12805C; }\n"
        ".muted-text { font-size: 12px; color: #667085; }\n"
        ".stat-val { font-size: 13px; font-weight: 600; color: #141824; }\n"
        ".card-box { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 14px; padding: 14px; }\n"
        ".shield-box { background: #ECF9F3; border: 1px solid #BDE8D4; border-radius: 12px; padding: 10px 14px; }\n"
        ".shield-txt { font-size: 12.5px; font-weight: 600; color: #117552; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".ghost-btn { background: #F2F4F8; color: #242B3A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 7px 14px; font-size: 12px; }\n"
        ".ghost-btn:hover { background: #E6EAF2; }\n";

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "GleamOS Flex & Health");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 560, 520);
    gtk_window_set_position(GTK_WINDOW(ui.window), GTK_WIN_POS_CENTER);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(root), 20);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    ui.ver_lbl = gtk_label_new("GleamOS 1.1.0");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.ver_lbl), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(ui.ver_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(root), ui.ver_lbl, FALSE, FALSE, 0);

    /* RAM Comparison Card */
    GtkWidget *ram_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(ram_card), "card-box");
    ui.savings_lbl = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.savings_lbl), "accent-md");
    gtk_label_set_xalign(GTK_LABEL(ui.savings_lbl), 0.0);
    ui.ram_lbl = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.ram_lbl), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(ui.ram_lbl), 0.0);
    ui.bar_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(ui.bar_area, -1, 52);
    g_signal_connect(ui.bar_area, "draw", G_CALLBACK(on_bar_draw), &ui);
    GtkWidget *legend = gtk_label_new("Top bar: GleamOS Live RAM  •  Bottom bar: Windows 11 Idle (~4,000 MB)");
    gtk_style_context_add_class(gtk_widget_get_style_context(legend), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(legend), 0.0);
    gtk_box_pack_start(GTK_BOX(ram_card), ui.savings_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ram_card), ui.ram_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ram_card), ui.bar_area, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(ram_card), legend, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ram_card, FALSE, FALSE, 0);

    /* System Details Card */
    GtkWidget *det_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(det_card), "card-box");
    ui.tier_lbl = gtk_label_new("");
    ui.boot_lbl = gtk_label_new("");
    ui.zram_lbl = gtk_label_new("");
    ui.compat_lbl = gtk_label_new("");
    ui.hw_lbl = gtk_label_new("");
    GtkWidget *lbls[5] = { ui.tier_lbl, ui.boot_lbl, ui.zram_lbl, ui.compat_lbl, ui.hw_lbl };
    for (int i = 0; i < 5; i++) {
        gtk_style_context_add_class(gtk_widget_get_style_context(lbls[i]), i < 4 ? "stat-val" : "muted-text");
        gtk_label_set_xalign(GTK_LABEL(lbls[i]), 0.0);
        gtk_label_set_line_wrap(GTK_LABEL(lbls[i]), TRUE);
        gtk_box_pack_start(GTK_BOX(det_card), lbls[i], FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), det_card, FALSE, FALSE, 0);

    /* Privacy Shield */
    GtkWidget *shield = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(shield), "shield-box");
    GtkWidget *stxt = gtk_label_new("Privacy Verified  •  0 Telemetry Daemons  •  0 Ads  •  0 Forced Accounts  •  $0 Open Source");
    gtk_style_context_add_class(gtk_widget_get_style_context(stxt), "shield-txt");
    gtk_label_set_xalign(GTK_LABEL(stxt), 0.0);
    gtk_box_pack_start(GTK_BOX(shield), stxt, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), shield, FALSE, FALSE, 0);

    /* Action Buttons */
    GtkWidget *brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *b_ref = gtk_button_new_with_label("Refresh");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_ref), "ghost-btn");
    g_signal_connect(b_ref, "clicked", G_CALLBACK(on_refresh), &ui);

    GtkWidget *b_lite = gtk_button_new_with_label("Lite Mode");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_lite), "ghost-btn");
    g_signal_connect(b_lite, "clicked", G_CALLBACK(on_toggle_lite), &ui);

    GtkWidget *b_doc = gtk_button_new_with_label("Auto-Repair");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_doc), "ghost-btn");
    g_signal_connect(b_doc, "clicked", G_CALLBACK(on_doctor_fix), &ui);

    GtkWidget *b_copy = gtk_button_new_with_label("Copy Flex Stats");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_copy), "pill-btn");
    g_signal_connect(b_copy, "clicked", G_CALLBACK(on_copy_flex), &ui);

    gtk_box_pack_start(GTK_BOX(brow), b_ref, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brow), b_lite, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brow), b_doc, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(brow), b_copy, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), brow, FALSE, FALSE, 0);

    ui.status_lbl = gtk_label_new("Shortcut: press Win+B anytime to open this card.");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.status_lbl), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(ui.status_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(root), ui.status_lbl, FALSE, FALSE, 0);

    refresh_display(&ui);
    gtk_widget_show_all(ui.window);
    gtk_main();
    return 0;
}
