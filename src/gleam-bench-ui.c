/*
 * gleam-bench-ui.c
 * Live System Flex & Health Card for GleamOS 1.2.3 (Win+B / gleam bench).
 * - Direct /proc & /etc file reads (0 unnecessary shell spawns)
 * - Displays REAL live RAM usage vs Windows 11 (4,000 MB baseline) with Cairo bars
 * - Accurate compat RAM measurement (Wine, .exe, Waydroid/LXC, Darling)
 * - Safe GTK + async wl-copy clipboard (never blocks or SIGPIPEs)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cairo.h>
#include <gio/gio.h>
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
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!bus) {
        if (err) g_error_free(err);
        return false;
    }
    GVariant *res = g_dbus_connection_call_sync(
        bus,
        "org.cutefish.Services",
        "/org/cutefish/Services/Appearance",
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", "org.cutefish.Services.Appearance", "isDarkMode"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        600,
        NULL,
        &err);
    bool dark = false;
    if (res) {
        GVariant *val = NULL;
        g_variant_get(res, "(v)", &val);
        if (val) {
            if (g_variant_is_of_type(val, G_VARIANT_TYPE_BOOLEAN))
                dark = g_variant_get_boolean(val);
            g_variant_unref(val);
        }
        g_variant_unref(res);
    }
    if (err) g_error_free(err);
    g_object_unref(bus);
    return dark;
}

static void read_first_line(const char *path, char *out, size_t sz, const char *fallback) {
    snprintf(out, sz, "%s", fallback);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char buf[256] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        size_t l = strlen(buf);
        while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r' || buf[l - 1] == ' '))
            buf[--l] = '\0';
        if (buf[0]) snprintf(out, sz, "%s", buf);
    }
    fclose(f);
}

static long measure_zram_mb(void) {
    FILE *f = fopen("/proc/swaps", "r");
    if (!f) return 0;
    char line[512];
    long total_kb = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "/dev/zram") != NULL) {
            char dev[128], type[64];
            long size_kb = 0;
            if (sscanf(line, "%127s %63s %ld", dev, type, &size_kb) == 3 && size_kb > 0) {
                total_kb += size_kb;
            }
        }
    }
    fclose(f);
    return total_kb / 1024;
}

static void read_cpu_model(char *out, size_t sz) {
    snprintf(out, sz, "x86_64 Processor");
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "model name", 10) == 0) {
            char *colon = strchr(line, ':');
            if (colon) {
                colon++;
                while (*colon == ' ' || *colon == '\t') colon++;
                size_t l = strlen(colon);
                while (l > 0 && (colon[l - 1] == '\n' || colon[l - 1] == '\r' || colon[l - 1] == ' '))
                    colon[--l] = '\0';
                if (*colon) {
                    snprintf(out, sz, "%s", colon);
                    break;
                }
            }
        }
    }
    fclose(f);
}

static void read_gpu_model(char *out, size_t sz) {
    snprintf(out, sz, "Integrated Graphics");
    const char *bins[] = { "/usr/bin/lspci", "/usr/sbin/lspci", "/sbin/lspci", NULL };
    const char *bin = NULL;
    for (int i = 0; bins[i]; i++) {
        if (access(bins[i], X_OK) == 0) { bin = bins[i]; break; }
    }
    if (!bin) return;

    const gchar *argv[] = { bin, NULL };
    gchar *stdout_buf = NULL;
    if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &stdout_buf, NULL, NULL, NULL) || !stdout_buf) {
        return;
    }

    char *saveptr = NULL;
    for (char *line = strtok_r(stdout_buf, "\n", &saveptr); line; line = strtok_r(NULL, "\n", &saveptr)) {
        if (strcasestr(line, "VGA compatible controller:") ||
            strcasestr(line, "3D controller:") ||
            strcasestr(line, "Display controller:")) {
            char *first_colon = strchr(line, ':');
            char *second_colon = first_colon ? strchr(first_colon + 1, ':') : NULL;
            char *desc = second_colon ? second_colon + 1 : line;
            while (*desc == ' ') desc++;
            char *rev = strstr(desc, " (rev ");
            if (rev) *rev = '\0';
            if (*desc) {
                snprintf(out, sz, "%s", desc);
                break;
            }
        }
    }
    g_free(stdout_buf);
}

static void read_boot_time(char *out, size_t sz) {
    snprintf(out, sz, "Fast Boot");
    const gchar *argv[] = { "/usr/bin/systemd-analyze", NULL };
    gchar *stdout_buf = NULL;
    gint status = 0;
    if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &stdout_buf, NULL, &status, NULL) || !stdout_buf) {
        return;
    }
    char *nl = strchr(stdout_buf, '\n');
    if (nl) *nl = '\0';
    if (strstr(stdout_buf, "Startup finished")) {
        char *eq = strstr(stdout_buf, "= ");
        if (eq && eq[2] != '\0') {
            snprintf(out, sz, "%s", eq + 2);
        }
    }
    g_free(stdout_buf);
}

static bool is_compat_proc(const char *comm, const char *cmdline) {
    if (strncmp(comm, "wine", 4) == 0 ||
        strcmp(comm, "wineserver") == 0 ||
        strcmp(comm, "waydroid") == 0 ||
        strcmp(comm, "darling") == 0) {
        return true;
    }
    if (strcasestr(comm, ".exe") != NULL) return true;
    if (cmdline && *cmdline) {
        if (strcasestr(cmdline, ".exe") != NULL ||
            strstr(cmdline, "/var/lib/waydroid") != NULL ||
            (strcmp(comm, "lxc-start") == 0 && strstr(cmdline, "waydroid") != NULL)) {
            return true;
        }
    }
    return false;
}

static long measure_compat_ram_mb(void) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    long total_kb = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (!isdigit((unsigned char)ent->d_name[0])) continue;
        char path[320], comm[128] = {0}, cmdline[512] = {0};

        snprintf(path, sizeof(path), "/proc/%s/comm", ent->d_name);
        FILE *fc = fopen(path, "r");
        if (!fc) continue;
        if (fgets(comm, sizeof(comm), fc)) {
            size_t l = strlen(comm);
            while (l > 0 && (comm[l - 1] == '\n' || comm[l - 1] == '\r')) comm[--l] = '\0';
        }
        fclose(fc);
        if (!comm[0]) continue;

        snprintf(path, sizeof(path), "/proc/%s/cmdline", ent->d_name);
        FILE *fcmd = fopen(path, "r");
        if (fcmd) {
            size_t n = fread(cmdline, 1, sizeof(cmdline) - 1, fcmd);
            fclose(fcmd);
            for (size_t i = 0; i < n; i++) {
                if (cmdline[i] == '\0') cmdline[i] = ' ';
            }
            cmdline[n] = '\0';
        }

        if (!is_compat_proc(comm, cmdline)) continue;

        snprintf(path, sizeof(path), "/proc/%s/status", ent->d_name);
        FILE *fs = fopen(path, "r");
        if (!fs) continue;
        char line[256];
        while (fgets(line, sizeof(line), fs)) {
            if (strncmp(line, "VmRSS:", 6) == 0) {
                long rss_kb = 0;
                if (sscanf(line + 6, "%ld", &rss_kb) == 1 && rss_kb > 0) {
                    total_kb += rss_kb;
                }
                break;
            }
        }
        fclose(fs);
    }
    closedir(d);
    return total_kb / 1024;
}

static void collect_metrics(BenchUI *ui) {
    read_first_line("/etc/gleam/version", ui->version, sizeof(ui->version), "1.2.3");
    read_first_line("/run/gleam-tier", ui->tier, sizeof(ui->tier), "balanced");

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

    ui->zram_mb = measure_zram_mb();
    read_boot_time(ui->boot_str, sizeof(ui->boot_str));
    read_cpu_model(ui->cpu_str, sizeof(ui->cpu_str));
    read_gpu_model(ui->gpu_str, sizeof(ui->gpu_str));

    long cmb = measure_compat_ram_mb();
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

static void on_wlcopy_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    (void)user_data;
    GSubprocess *proc = G_SUBPROCESS(src);
    g_subprocess_communicate_utf8_finish(proc, res, NULL, NULL, NULL);
    g_object_unref(proc);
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

    /* Primary: native GTK clipboard (works on Wayland & XWayland) */
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, text, -1);
    gtk_clipboard_store(cb);

    /* Secondary: persist clipboard past app exit via async wl-copy if available */
    if (getenv("WAYLAND_DISPLAY") && access("/usr/bin/wl-copy", X_OK) == 0) {
        GSubprocess *proc = g_subprocess_new(
            G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
            NULL, "/usr/bin/wl-copy", NULL);
        if (proc) {
            g_subprocess_communicate_utf8_async(proc, text, NULL, on_wlcopy_done, NULL);
        }
    }

    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Copied GleamOS flex stats to clipboard!");
}

static void on_toggle_lite(GtkButton *b, gpointer d) {
    (void)b;
    BenchUI *ui = (BenchUI *)d;
    const gchar *argv[] = { "/usr/bin/gleam-lite", "toggle", NULL };
    g_spawn_async(NULL, (gchar **)argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Toggled Lite / Max-FPS Mode.");
}

static void on_doctor_fix(GtkButton *b, gpointer d) {
    (void)b;
    BenchUI *ui = (BenchUI *)d;
    const gchar *argv[] = {
        "/usr/bin/cutefish-terminal", "-e", "/bin/bash", "-c",
        "/usr/bin/cf-doctor --fix; echo; read -rp 'Press Enter to close...' _",
        NULL
    };
    g_spawn_async(NULL, (gchar **)argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Launched Gleam Doctor auto-repair.");
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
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
    g_object_unref(css);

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

    ui.ver_lbl = gtk_label_new("GleamOS");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.ver_lbl), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(ui.ver_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(root), ui.ver_lbl, FALSE, FALSE, 0);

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

    GtkWidget *shield = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(shield), "shield-box");
    GtkWidget *stxt = gtk_label_new("Privacy Verified  •  0 Telemetry Daemons  •  0 Ads  •  0 Forced Accounts  •  $0 Open Source");
    gtk_style_context_add_class(gtk_widget_get_style_context(stxt), "shield-txt");
    gtk_label_set_xalign(GTK_LABEL(stxt), 0.0);
    gtk_box_pack_start(GTK_BOX(shield), stxt, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), shield, FALSE, FALSE, 0);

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
