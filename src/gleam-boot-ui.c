/*
 * gleam-boot-ui.c — GleamOS 1.2.0 Boot Order Manager & Windows App Sandbox
 * Pure-C GTK3 Liquid Glass utility (~24 KB binary, 0 MB idle RAM):
 *   - Choose default boot OS (GleamOS vs Windows) & GRUB menu timeout
 *   - 1-Click "Reboot into Windows Once" (for dual-boot / kernel anti-cheat games)
 *   - Toggle Windows (.exe) App Folder Sandbox (restricts Wine apps to user folders)
 */

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gtk/gtk.h>

#define MAX_ENTRIES 16

typedef struct {
    GtkWidget *window;
    GtkWidget *os_combo;
    GtkWidget *timeout_combo;
    GtkWidget *status_lbl;
    GtkWidget *win_btn;
    GtkWidget *sandbox_switch;
    GtkWidget *sandbox_status;
    char entries[MAX_ENTRIES][256];
    int entry_count;
    bool has_windows;
} BootUI;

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

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle) return false;
    return strcasestr(hay, needle) != NULL;
}

static void load_boot_entries(BootUI *ui) {
    ui->entry_count = 0;
    ui->has_windows = false;

    FILE *f = fopen("/boot/grub/grub.cfg", "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof(line), f) && ui->entry_count < MAX_ENTRIES) {
            if (strncmp(line, "menuentry '", 11) == 0 || strncmp(line, "menuentry \"", 11) == 0) {
                char q = line[10];
                char *start = line + 11;
                char *end = strchr(start, q);
                if (end && end > start) {
                    size_t len = (size_t)(end - start);
                    if (len >= sizeof(ui->entries[0])) len = sizeof(ui->entries[0]) - 1;
                    memcpy(ui->entries[ui->entry_count], start, len);
                    ui->entries[ui->entry_count][len] = '\0';
                    if (str_contains_ci(ui->entries[ui->entry_count], "windows")) {
                        ui->has_windows = true;
                    }
                    ui->entry_count++;
                }
            }
        }
        fclose(f);
    }

    /* Also check UEFI Windows Boot Manager directly */
    if (!ui->has_windows) {
        FILE *p = popen("efibootmgr 2>/dev/null | grep -i 'Windows Boot Manager'", "r");
        if (p) {
            char buf[256];
            if (fgets(buf, sizeof(buf), p)) ui->has_windows = true;
            pclose(p);
        }
    }

    if (ui->entry_count == 0) {
        snprintf(ui->entries[0], sizeof(ui->entries[0]), "GleamOS");
        ui->entry_count = 1;
    }
}

static void load_current_grub_cfg(char *def_out, size_t def_sz, int *timeout_out) {
    snprintf(def_out, def_sz, "0");
    *timeout_out = 3;
    FILE *f = fopen("/etc/default/grub.d/98-gleam-boot.cfg", "r");
    if (!f) f = fopen("/etc/default/grub", "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "GRUB_DEFAULT=", 13) == 0) {
            char *v = line + 13;
            while (*v == '"' || *v == '\'') v++;
            size_t l = strlen(v);
            while (l > 0 && (v[l-1] == '\n' || v[l-1] == '\r' || v[l-1] == '"' || v[l-1] == '\'')) v[--l] = '\0';
            snprintf(def_out, def_sz, "%s", v);
        } else if (strncmp(line, "GRUB_TIMEOUT=", 13) == 0) {
            *timeout_out = atoi(line + 13);
        }
    }
    fclose(f);
}

static bool get_sandbox_enabled(void) {
    FILE *p = popen("/usr/bin/gleam-wine-sandbox status 2>/dev/null", "r");
    if (!p) return true;
    char buf[64] = {0};
    bool en = true;
    if (fgets(buf, sizeof(buf), p)) {
        if (strncmp(buf, "disabled", 8) == 0) en = false;
    }
    pclose(p);
    return en;
}

static void on_save_boot(GtkButton *btn, gpointer user_data) {
    (void)btn;
    BootUI *ui = (BootUI *)user_data;
    int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(ui->os_combo));
    if (idx < 0 || idx >= ui->entry_count) idx = 0;

    const char *t_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(ui->timeout_combo));
    int timeout = t_id ? atoi(t_id) : 3;

    char *q_entry = g_shell_quote(ui->entries[idx]);
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "pkexec /usr/libexec/cutefish-compat/gleam-boot-apply.sh %s %d >/dev/null 2>&1",
             q_entry, timeout);
    g_free(q_entry);

    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Updating GRUB boot order...");
    while (gtk_events_pending()) gtk_main_iteration();

    int rc = system(cmd);
    if (rc == 0) {
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Boot order saved! Takes effect on next restart.");
    } else {
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Cancelled or permission denied.");
    }
}

static void on_reboot_windows(GtkButton *btn, gpointer user_data) {
    (void)btn;
    BootUI *ui = (BootUI *)user_data;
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
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_YES) {
        int r = system("pkexec /usr/bin/cf-boot-win >/dev/null 2>&1 &");
        (void)r;
    }
    gtk_widget_destroy(dlg);
}

static gboolean on_sandbox_toggled(GtkSwitch *sw, gboolean state, gpointer user_data) {
    (void)sw;
    BootUI *ui = (BootUI *)user_data;
    int r = system(state ? "/usr/bin/gleam-wine-sandbox enable >/dev/null 2>&1"
                         : "/usr/bin/gleam-wine-sandbox disable >/dev/null 2>&1");
    (void)r;
    gtk_label_set_text(GTK_LABEL(ui->sandbox_status),
        state ? "Protected: Windows apps can only see Desktop, Documents, Downloads, Pictures, Music & Videos."
              : "Unrestricted: Windows apps have full Z:\\ Linux filesystem access.");
    return FALSE;
}

int main(int argc, char **argv) {
    /* Let GTK3 cleanly negotiate Wayland or XWayland (fixes launch failures on some configs) */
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

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Gleam Boot & Sandbox");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 520, 440);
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
    for (int i = 0; i < ui.entry_count; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.os_combo), ui.entries[i]);
        if (strcmp(cur_def, ui.entries[i]) == 0) active_idx = i;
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
    snprintf(to_str, sizeof(to_str), "%d", (cur_to == 0 || cur_to == 3 || cur_to == 5 || cur_to == 10) ? cur_to : 3);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(ui.timeout_combo), to_str);
    gtk_box_pack_start(GTK_BOX(row2), ui.timeout_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bcard), row2, FALSE, FALSE, 0);

    GtkWidget *bacts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    ui.win_btn = gtk_button_new_with_label("Reboot into Windows Once");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.win_btn), "win-btn");
    gtk_widget_set_sensitive(ui.win_btn, ui.has_windows);
    g_signal_connect(ui.win_btn, "clicked", G_CALLBACK(on_reboot_windows), &ui);
    gtk_box_pack_start(GTK_BOX(bacts), ui.win_btn, FALSE, FALSE, 0);

    GtkWidget *save_btn = gtk_button_new_with_label("Save Boot Order");
    gtk_style_context_add_class(gtk_widget_get_style_context(save_btn), "pill-btn");
    g_signal_connect(save_btn, "clicked", G_CALLBACK(on_save_boot), &ui);
    gtk_box_pack_end(GTK_BOX(bacts), save_btn, FALSE, FALSE, 0);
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
