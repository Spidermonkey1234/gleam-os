/*
 * gleam-boot-ui.c — GleamOS 1.2.3 Boot Order Manager & Windows App Sandbox
 * Pure-C GTK3 utility (0 MB idle RAM):
 *   - Choose default boot OS (GleamOS vs Windows) & GRUB menu timeout
 *   - 1-Click "Reboot into Windows Once" via async GSubprocess + real error feedback
 *   - Toggle Windows (.exe) App Folder Sandbox (fail-closed direct config read)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gio/gio.h>
#include <gtk/gtk.h>

#define MAX_ENTRIES 24

typedef struct {
    GtkWidget *window;
    GtkWidget *os_combo;
    GtkWidget *timeout_combo;
    GtkWidget *status_lbl;
    GtkWidget *win_btn;
    GtkWidget *save_btn;
    GtkWidget *sandbox_switch;
    GtkWidget *sandbox_status;
    char entries[MAX_ENTRIES][256];
    int entry_count;
    bool has_windows;
    bool busy;
} BootUI;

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

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle) return false;
    return strcasestr(hay, needle) != NULL;
}

static bool check_uefi_windows(void) {
    const char *candidates[] = { "/usr/sbin/efibootmgr", "/sbin/efibootmgr", "/usr/bin/efibootmgr", NULL };
    const char *bin = NULL;
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], X_OK) == 0) {
            bin = candidates[i];
            break;
        }
    }
    if (!bin) return false;

    const gchar *argv[] = { bin, NULL };
    gchar *out = NULL;
    gint status = 0;
    bool found = false;
    if (g_spawn_sync(NULL, (gchar **)argv, NULL,
                     G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                     &out, NULL, &status, NULL)) {
        if (out && str_contains_ci(out, "Windows Boot Manager")) {
            found = true;
        }
        g_free(out);
    }
    return found;
}

static void load_boot_entries(BootUI *ui) {
    ui->entry_count = 0;
    ui->has_windows = false;

    FILE *f = fopen("/boot/grub/grub.cfg", "r");
    if (f) {
        char line[1024];
        while (fgets(line, sizeof(line), f) && ui->entry_count < MAX_ENTRIES) {
            /* Top-level menuentry only (indented entries live inside submenus) */
            if (strncmp(line, "menuentry ", 10) != 0) continue;
            char *p = line + 10;
            while (*p == ' ' || *p == '\t') p++;
            if (*p != '\'' && *p != '"') continue;
            char q = *p++;
            char *end = strchr(p, q);
            if (!end || end == p) continue;

            size_t len = (size_t)(end - p);
            if (len >= sizeof(ui->entries[0])) len = sizeof(ui->entries[0]) - 1;
            memcpy(ui->entries[ui->entry_count], p, len);
            ui->entries[ui->entry_count][len] = '\0';

            if (str_contains_ci(ui->entries[ui->entry_count], "windows")) {
                ui->has_windows = true;
            }
            ui->entry_count++;
        }
        fclose(f);
    }

    if (!ui->has_windows && check_uefi_windows()) {
        ui->has_windows = true;
    }

    if (ui->entry_count == 0) {
        snprintf(ui->entries[0], sizeof(ui->entries[0]), "GleamOS");
        ui->entry_count = 1;
    }
}

static void load_current_grub_cfg(char *def_out, size_t def_sz, int *timeout_out) {
    snprintf(def_out, def_sz, "0");
    *timeout_out = 3;

    const char *paths[] = { "/etc/default/grub", "/etc/default/grub.d/98-gleam-boot.cfg", NULL };
    for (int i = 0; paths[i]; i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "GRUB_DEFAULT=", 13) == 0) {
                char *v = p + 13;
                while (*v == '"' || *v == '\'') v++;
                size_t l = strlen(v);
                while (l > 0 && (v[l - 1] == '\n' || v[l - 1] == '\r' ||
                                 v[l - 1] == '"'  || v[l - 1] == '\'' || v[l - 1] == ' ')) {
                    v[--l] = '\0';
                }
                if (*v) snprintf(def_out, def_sz, "%s", v);
            } else if (strncmp(p, "GRUB_TIMEOUT=", 13) == 0) {
                char *v = p + 13;
                while (*v == '"' || *v == '\'' || *v == ' ') v++;
                char *endp = NULL;
                long tv = strtol(v, &endp, 10);
                if (endp && endp != v && tv >= 0 && tv <= 30) {
                    *timeout_out = (int)tv;
                }
            }
        }
        fclose(f);
    }
}

/* Fail-closed direct read of ~/.config/gleam/wine-sandbox.conf */
static bool get_sandbox_enabled(void) {
    const char *cfg = g_get_user_config_dir();
    if (!cfg || !*cfg) return true;
    char path[512];
    snprintf(path, sizeof(path), "%s/gleam/wine-sandbox.conf", cfg);
    FILE *f = fopen(path, "r");
    if (!f) return true; /* default protected */
    char line[256];
    bool enabled = true;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\0') continue;
        if (strncmp(p, "SANDBOX=", 8) == 0) {
            p += 8;
        } else if (strncmp(p, "WINE_SANDBOX=", 13) == 0) {
            p += 13;
        }
        while (*p == ' ' || *p == '\t' || *p == '"' || *p == '\'') p++;
        size_t l = strlen(p);
        while (l > 0 && (p[l - 1] == '\n' || p[l - 1] == '\r' ||
                         p[l - 1] == '"'  || p[l - 1] == '\'' || p[l - 1] == ' ')) {
            p[--l] = '\0';
        }
        if (strcasecmp(p, "0") == 0 || strcasecmp(p, "false") == 0 ||
            strcasecmp(p, "off") == 0 || strcasecmp(p, "disabled") == 0) {
            enabled = false;
        } else if (strcasecmp(p, "1") == 0 || strcasecmp(p, "true") == 0 ||
                   strcasecmp(p, "on") == 0 || strcasecmp(p, "enabled") == 0) {
            enabled = true;
        }
    }
    fclose(f);
    return enabled;
}

static void set_busy(BootUI *ui, bool busy) {
    ui->busy = busy;
    gtk_widget_set_sensitive(ui->save_btn, !busy);
    gtk_widget_set_sensitive(ui->win_btn, !busy && ui->has_windows);
    gtk_widget_set_sensitive(ui->os_combo, !busy);
    gtk_widget_set_sensitive(ui->timeout_combo, !busy);
}

static char *extract_last_line(const char *s) {
    if (!s || !*s) return NULL;
    const char *end = s + strlen(s);
    while (end > s && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ')) end--;
    if (end == s) return NULL;
    const char *start = end;
    while (start > s && start[-1] != '\n') start--;
    return g_strndup(start, (gsize)(end - start));
}

static void on_save_boot_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    GSubprocess *proc = G_SUBPROCESS(src);
    BootUI *ui = (BootUI *)user_data;
    GError *err = NULL;
    char *output = NULL;

    g_subprocess_communicate_utf8_finish(proc, res, &output, NULL, &err);
    set_busy(ui, false);

    if (err) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Failed to run boot helper: %.180s", err->message);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
        g_error_free(err);
    } else if (g_subprocess_get_successful(proc)) {
        gtk_label_set_text(GTK_LABEL(ui->status_lbl),
                           "Boot order saved! Takes effect on next restart.");
    } else {
        int code = g_subprocess_get_if_exited(proc) ? g_subprocess_get_exit_status(proc) : -1;
        if (code == 126 || code == 127) {
            gtk_label_set_text(GTK_LABEL(ui->status_lbl),
                               "Authentication cancelled or permission denied.");
        } else {
            char *detail = extract_last_line(output);
            if (detail && *detail) {
                char msg[300];
                snprintf(msg, sizeof(msg), "Boot update failed: %.220s", detail);
                gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
            } else {
                gtk_label_set_text(GTK_LABEL(ui->status_lbl),
                                   "Boot update failed. Check /boot/grub permissions.");
            }
            g_free(detail);
        }
    }
    g_free(output);
    g_object_unref(proc);
}

static void on_save_boot(GtkButton *btn, gpointer user_data) {
    (void)btn;
    BootUI *ui = (BootUI *)user_data;
    if (ui->busy) return;

    int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(ui->os_combo));
    if (idx < 0 || idx >= ui->entry_count) idx = 0;

    const char *t_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(ui->timeout_combo));
    int timeout = t_id ? atoi(t_id) : 3;
    if (timeout < 0) timeout = 0;
    if (timeout > 30) timeout = 30;

    char to_arg[16];
    snprintf(to_arg, sizeof(to_arg), "%d", timeout);

    GError *err = NULL;
    GSubprocess *proc = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE,
        &err,
        "/usr/bin/pkexec",
        "/usr/libexec/cutefish-compat/gleam-boot-apply.sh",
        ui->entries[idx],
        to_arg,
        NULL);

    if (!proc) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Could not start pkexec: %.180s", err ? err->message : "unknown error");
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
        if (err) g_error_free(err);
        return;
    }

    set_busy(ui, true);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Updating GRUB boot order...");
    g_subprocess_communicate_utf8_async(proc, NULL, NULL, on_save_boot_done, ui);
}

static void on_reboot_win_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    GSubprocess *proc = G_SUBPROCESS(src);
    BootUI *ui = (BootUI *)user_data;
    GError *err = NULL;
    char *output = NULL;

    g_subprocess_communicate_utf8_finish(proc, res, &output, NULL, &err);
    set_busy(ui, false);

    if (err) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Reboot helper error: %.180s", err->message);
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
        g_error_free(err);
    } else if (g_subprocess_get_successful(proc)) {
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Rebooting into Windows now...");
    } else {
        int code = g_subprocess_get_if_exited(proc) ? g_subprocess_get_exit_status(proc) : -1;
        if (code == 126 || code == 127) {
            gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Authentication cancelled.");
        } else {
            char *detail = extract_last_line(output);
            if (detail && *detail) {
                char msg[300];
                snprintf(msg, sizeof(msg), "Reboot to Windows failed: %.220s", detail);
                gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
            } else {
                gtk_label_set_text(GTK_LABEL(ui->status_lbl),
                                   "Could not schedule one-time Windows boot.");
            }
            g_free(detail);
        }
    }
    g_free(output);
    g_object_unref(proc);
}

static void on_reboot_windows(GtkButton *btn, gpointer user_data) {
    (void)btn;
    BootUI *ui = (BootUI *)user_data;
    if (ui->busy) return;

    GtkWidget *dlg = gtk_message_dialog_new(
        GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_YES_NO,
        "Reboot into Windows now?"
    );
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dlg),
        "Your PC will boot into Windows once (great for kernel anti-cheat games) and automatically return to GleamOS on the next restart."
    );
    int resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (resp != GTK_RESPONSE_YES) return;

    GError *err = NULL;
    GSubprocess *proc = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE,
        &err,
        "/usr/bin/pkexec",
        "/usr/bin/cf-boot-win",
        NULL);
    if (!proc) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Could not launch pkexec: %.180s", err ? err->message : "unknown");
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
        if (err) g_error_free(err);
        return;
    }

    set_busy(ui, true);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Scheduling one-time Windows reboot...");
    g_subprocess_communicate_utf8_async(proc, NULL, NULL, on_reboot_win_done, ui);
}

static gboolean on_sandbox_toggled(GtkSwitch *sw, gboolean state, gpointer user_data) {
    BootUI *ui = (BootUI *)user_data;
    const char *action = state ? "enable" : "disable";
    GError *err = NULL;
    GSubprocess *proc = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
        &err,
        "/usr/bin/gleam-wine-sandbox",
        action,
        NULL);
    bool ok = false;
    if (proc) {
        ok = g_subprocess_wait_check(proc, NULL, &err);
        g_object_unref(proc);
    }
    if (!ok) {
        gtk_label_set_text(GTK_LABEL(ui->sandbox_status),
                           "Failed to update sandbox setting. Check permissions in ~/.config/cutefish-compat.");
        if (err) g_error_free(err);
        gtk_switch_set_state(sw, !state);
        return TRUE;
    }
    gtk_switch_set_state(sw, state);
    gtk_label_set_text(GTK_LABEL(ui->sandbox_status),
        state ? "Protected: Windows apps can only see Desktop, Documents, Downloads, Pictures, Music & Videos."
              : "Unrestricted: Windows apps have full Z:\\ Linux filesystem access.");
    return TRUE;
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);

    BootUI ui;
    memset(&ui, 0, sizeof(ui));
    bool dark = detect_dark_mode();
    load_boot_entries(&ui);

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme = dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 20px; font-weight: 700; color: #FFFFFF; }\n"
        ".sec-title { font-size: 14px; font-weight: 700; color: #FFFFFF; }\n"
        ".muted { font-size: 12px; color: #9AA3B5; }\n"
        ".card { background: #242936; border: 1px solid #323846; border-radius: 14px; padding: 16px; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".win-btn { background: #2A2F3C; color: #7CC4FF; border: 1px solid #3A4B63; border-radius: 99px; padding: 8px 16px; font-size: 12.5px; font-weight: 600; }\n"
        ".win-btn:hover { background: #323A4C; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 20px; font-weight: 700; color: #111520; }\n"
        ".sec-title { font-size: 14px; font-weight: 700; color: #111520; }\n"
        ".muted { font-size: 12px; color: #667085; }\n"
        ".card { background: #F6F8FB; border: 1px solid #E5E9F0; border-radius: 14px; padding: 16px; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".win-btn { background: #EAF3FC; color: #1665B0; border: 1px solid #C5DEF7; border-radius: 99px; padding: 8px 16px; font-size: 12.5px; font-weight: 600; }\n"
        ".win-btn:hover { background: #DCEBFB; }\n";

    gtk_css_provider_load_from_data(css, theme, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Gleam Boot & Sandbox");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 540, 440);
    gtk_window_set_resizable(GTK_WINDOW(ui.window), FALSE);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(root), 22);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    GtkWidget *title = gtk_label_new("Boot Order & Windows Sandbox");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    gtk_box_pack_start(GTK_BOX(root), title, FALSE, FALSE, 0);

    /* Card 1: Dual-Boot & Start-Up Order */
    GtkWidget *bcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(bcard), "card");

    GtkWidget *btitle = gtk_label_new("Dual-Boot Start-Up Order");
    gtk_style_context_add_class(gtk_widget_get_style_context(btitle), "sec-title");
    gtk_label_set_xalign(GTK_LABEL(btitle), 0.0);
    gtk_box_pack_start(GTK_BOX(bcard), btitle, FALSE, FALSE, 0);

    GtkWidget *row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *os_lbl = gtk_label_new("Default OS:");
    gtk_box_pack_start(GTK_BOX(row1), os_lbl, FALSE, FALSE, 0);
    ui.os_combo = gtk_combo_box_text_new();

    char cur_def[256];
    int cur_to = 3;
    load_current_grub_cfg(cur_def, sizeof(cur_def), &cur_to);

    int active_idx = 0;
    bool is_num = cur_def[0] != '\0';
    for (const char *p = cur_def; *p; p++) {
        if (!isdigit((unsigned char)*p)) { is_num = false; break; }
    }
    if (is_num) {
        int n = atoi(cur_def);
        if (n >= 0 && n < ui.entry_count) active_idx = n;
    }
    for (int i = 0; i < ui.entry_count; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.os_combo), ui.entries[i]);
        if (!is_num && strcmp(cur_def, ui.entries[i]) == 0) active_idx = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.os_combo), active_idx);
    gtk_box_pack_start(GTK_BOX(row1), ui.os_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bcard), row1, FALSE, FALSE, 0);

    GtkWidget *row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *to_lbl = gtk_label_new("Boot Menu Timeout:");
    gtk_box_pack_start(GTK_BOX(row2), to_lbl, FALSE, FALSE, 0);
    ui.timeout_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ui.timeout_combo), "0", "0 seconds (Instant)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ui.timeout_combo), "3", "3 seconds (Recommended)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ui.timeout_combo), "5", "5 seconds");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ui.timeout_combo), "10", "10 seconds");
    char to_str[16];
    snprintf(to_str, sizeof(to_str), "%d", cur_to);
    if (cur_to != 0 && cur_to != 3 && cur_to != 5 && cur_to != 10) {
        char custom_lbl[48];
        snprintf(custom_lbl, sizeof(custom_lbl), "%d seconds (Custom)", cur_to);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ui.timeout_combo), to_str, custom_lbl);
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(ui.timeout_combo), to_str);
    gtk_box_pack_start(GTK_BOX(row2), ui.timeout_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bcard), row2, FALSE, FALSE, 0);

    GtkWidget *bacts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    ui.win_btn = gtk_button_new_with_label("Reboot into Windows Once");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.win_btn), "win-btn");
    gtk_widget_set_sensitive(ui.win_btn, ui.has_windows);
    g_signal_connect(ui.win_btn, "clicked", G_CALLBACK(on_reboot_windows), &ui);
    gtk_box_pack_start(GTK_BOX(bacts), ui.win_btn, FALSE, FALSE, 0);

    ui.save_btn = gtk_button_new_with_label("Save Boot Order");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.save_btn), "pill-btn");
    g_signal_connect(ui.save_btn, "clicked", G_CALLBACK(on_save_boot), &ui);
    gtk_box_pack_end(GTK_BOX(bacts), ui.save_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bcard), bacts, FALSE, FALSE, 0);

    ui.status_lbl = gtk_label_new(ui.has_windows
        ? "Dual-boot detected! Use 'Reboot into Windows Once' for kernel anti-cheat games."
        : "Single-OS GleamOS installation detected (no Windows partition found).");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.status_lbl), "muted");
    gtk_label_set_line_wrap(GTK_LABEL(ui.status_lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(ui.status_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(bcard), ui.status_lbl, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), bcard, FALSE, FALSE, 0);

    /* Card 2: Windows App Folder Sandbox */
    GtkWidget *scard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(scard), "card");

    GtkWidget *srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *stitle = gtk_label_new("Windows App Folder Sandbox");
    gtk_style_context_add_class(gtk_widget_get_style_context(stitle), "sec-title");
    gtk_label_set_xalign(GTK_LABEL(stitle), 0.0);
    gtk_box_pack_start(GTK_BOX(srow), stitle, TRUE, TRUE, 0);

    bool sb_on = get_sandbox_enabled();
    ui.sandbox_switch = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(ui.sandbox_switch), sb_on);
    g_signal_connect(ui.sandbox_switch, "state-set", G_CALLBACK(on_sandbox_toggled), &ui);
    gtk_box_pack_end(GTK_BOX(srow), ui.sandbox_switch, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(scard), srow, FALSE, FALSE, 0);

    ui.sandbox_status = gtk_label_new(sb_on
        ? "Protected: Windows apps can only see Desktop, Documents, Downloads, Pictures, Music & Videos."
        : "Unrestricted: Windows apps have full Z:\\ Linux filesystem access.");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.sandbox_status), "muted");
    gtk_label_set_line_wrap(GTK_LABEL(ui.sandbox_status), TRUE);
    gtk_label_set_xalign(GTK_LABEL(ui.sandbox_status), 0.0);
    gtk_box_pack_start(GTK_BOX(scard), ui.sandbox_status, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), scard, FALSE, FALSE, 0);

    gtk_widget_show_all(ui.window);
    gtk_main();
    return 0;
}
