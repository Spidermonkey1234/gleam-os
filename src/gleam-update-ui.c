/*
 * gleam-update-ui.c
 * Clean Windows Update / macOS Software Update style OTA Updater for GleamOS 1.1.
 * - Solid crisp white (#FFFFFF) in Light Mode / deep slate (#1B1E26) in Dark Mode
 * - Auto-checks on open, shows clean status + changelog + one big blue "Download & Install" button
 * - NEW in 1.1: 1-Click Rollback Snapshot button whenever a previous update snapshot exists!
 * - Zero URL clutter on main screen (tucked cleanly under subtle "Source..." & "Install from file..." buttons)
 */

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gtk/gtk.h>

#define ROLLBACK_ARCHIVE "/var/backups/gleam/rollback-prev.tar.gz"
#define ROLLBACK_VERFILE "/var/backups/gleam/rollback-version"

typedef struct {
    GtkWidget *window;
    GtkWidget *ver_label;
    GtkWidget *status_label;
    GtkWidget *notes_label;
    GtkWidget *install_btn;
    GtkWidget *rollback_btn;
    GtkWidget *sys_check;
    bool is_dark;
} UpdaterUI;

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

static void read_file_trim(const char *path, char *out, size_t sz, const char *fallback) {
    snprintf(out, sz, "%s", fallback);
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (fgets(out, (int)sz, f)) {
        size_t l = strlen(out);
        while (l > 0 && (out[l - 1] == '\n' || out[l - 1] == '\r' || out[l - 1] == ' ')) out[--l] = '\0';
    }
    fclose(f);
}

static void load_url(char *out, size_t sz) {
    out[0] = '\0';
    const char *home = getenv("HOME");
    const char *paths[2] = { NULL, "/etc/gleam/update.conf" };
    char user_p[512];
    if (home) {
        snprintf(user_p, sizeof(user_p), "%s/.config/gleam/update.conf", home);
        paths[0] = user_p;
    }
    for (int i = 0; i < 2; i++) {
        if (!paths[i]) continue;
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "UPDATE_URL=", 11) == 0) {
                char *v = line + 11;
                size_t l = strlen(v);
                while (l > 0 && (v[l - 1] == '\n' || v[l - 1] == '\r' || v[l - 1] == ' ')) v[--l] = '\0';
                snprintf(out, sz, "%s", v);
                fclose(f);
                return;
            }
        }
        fclose(f);
    }
    snprintf(out, sz, "https://github.com/Spidermonkey1234/gleam-os/releases/latest/download");
}

static void refresh_rollback_btn(UpdaterUI *ui) {
    if (!ui->rollback_btn) return;
    if (access(ROLLBACK_ARCHIVE, R_OK) == 0) {
        char prev[64];
        read_file_trim(ROLLBACK_VERFILE, prev, sizeof(prev), "previous");
        char lbl[96];
        snprintf(lbl, sizeof(lbl), "Roll back to v%s", prev);
        gtk_button_set_label(GTK_BUTTON(ui->rollback_btn), lbl);
        gtk_widget_set_visible(ui->rollback_btn, TRUE);
    } else {
        gtk_widget_set_visible(ui->rollback_btn, FALSE);
    }
}

static void run_check(UpdaterUI *ui) {
    char cur[64];
    read_file_trim("/etc/gleam/version", cur, sizeof(cur), "1.1.0");
    char vtxt[128];
    snprintf(vtxt, sizeof(vtxt), "GleamOS %s", cur);
    gtk_label_set_text(GTK_LABEL(ui->ver_label), vtxt);
    refresh_rollback_btn(ui);

    FILE *p = popen("/usr/bin/gleam-update check 2>/dev/null", "r");
    if (!p) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Could not check for updates");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
        return;
    }
    char line[1024] = {0};
    if (!fgets(line, sizeof(line), p)) {
        pclose(p);
        gtk_label_set_text(GTK_LABEL(ui->status_label), "No online update source configured yet");
        gtk_label_set_text(GTK_LABEL(ui->notes_label), "Click \"Source...\" to set your GitHub Releases URL, or \"Install from file...\" to apply a .gleamupdate file.");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
        return;
    }
    pclose(p);

    size_t l = strlen(line);
    while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';

    if (strncmp(line, "UPDATE|", 7) == 0) {
        char *p1 = strchr(line + 7, '|');
        char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        if (p1 && p2) {
            *p1 = '\0'; *p2 = '\0';
            char stxt[256];
            snprintf(stxt, sizeof(stxt), "GleamOS %s is ready to install", p1 + 1);
            gtk_label_set_text(GTK_LABEL(ui->status_label), stxt);
            gtk_label_set_text(GTK_LABEL(ui->notes_label), p2 + 1);
            gtk_widget_set_sensitive(ui->install_btn, TRUE);
            return;
        }
    } else if (strncmp(line, "UPTODATE|", 9) == 0) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "You're up to date");
        gtk_label_set_text(GTK_LABEL(ui->notes_label), "GleamOS, 4K wallpapers, native apps, and compatibility fixes are all current. Automatic rollback snapshots are created before every update.");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
        return;
    } else if (strncmp(line, "OFFLINE|", 8) == 0) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Could not reach update source");
        gtk_label_set_text(GTK_LABEL(ui->notes_label), "Check your Wi-Fi connection, configure your GitHub Releases URL in \"Source...\", or use \"Install from file...\".");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
        return;
    }
    gtk_label_set_text(GTK_LABEL(ui->status_label), "You're up to date");
    gtk_widget_set_sensitive(ui->install_btn, FALSE);
}

static void on_check_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    run_check((UpdaterUI *)user_data);
}

static void on_install_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UpdaterUI *ui = (UpdaterUI *)user_data;
    bool include_sys = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui->sys_check));
    gtk_label_set_text(GTK_LABEL(ui->status_label), "Creating safety snapshot & installing update...");
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "/usr/bin/gleam-update apply %s >/dev/null 2>&1 &",
             include_sys ? "--with-system" : "");
    int r = system(cmd);
    (void)r;
}

static void on_rollback_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UpdaterUI *ui = (UpdaterUI *)user_data;
    GtkWidget *dlg = gtk_message_dialog_new(
        GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_YES_NO,
        "Restore previous GleamOS update snapshot?"
    );
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dlg),
        "Your personal files, browser data, and installed apps stay untouched. Only GleamOS system files are restored."
    );
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_YES) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Restoring previous GleamOS snapshot...");
        int r = system("/usr/bin/gleam-update rollback >/dev/null 2>&1 &");
        (void)r;
    }
    gtk_widget_destroy(dlg);
}

static void on_file_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UpdaterUI *ui = (UpdaterUI *)user_data;
    GtkWidget *dlg = gtk_file_chooser_dialog_new(
        "Install GleamOS Update File",
        GTK_WINDOW(ui->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Install Update", GTK_RESPONSE_ACCEPT,
        NULL
    );
    GtkFileFilter *flt = gtk_file_filter_new();
    gtk_file_filter_set_name(flt, "GleamOS Updates (*.gleamupdate, *.tar.gz)");
    gtk_file_filter_add_pattern(flt, "*.gleamupdate");
    gtk_file_filter_add_pattern(flt, "*.tar.gz");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), flt);

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (path) {
            char *q = g_shell_quote(path);
            char cmd[2048];
            snprintf(cmd, sizeof(cmd), "/usr/bin/gleam-update apply-file %s >/dev/null 2>&1 &", q);
            int r = system(cmd); (void)r;
            g_free(q);
            g_free(path);
            gtk_label_set_text(GTK_LABEL(ui->status_label), "Creating snapshot & installing update from file...");
        }
    }
    gtk_widget_destroy(dlg);
}

static void on_bug_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn; (void)user_data;
    int r = system("/usr/bin/gleam-bug-report >/dev/null 2>&1 &");
    (void)r;
}

static void on_source_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UpdaterUI *ui = (UpdaterUI *)user_data;
    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        "Update Source",
        GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Save", GTK_RESPONSE_ACCEPT,
        NULL
    );
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(area), 16);
    gtk_box_set_spacing(GTK_BOX(area), 8);

    GtkWidget *lbl = gtk_label_new("GitHub Releases direct download URL:");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
    GtkWidget *entry = gtk_entry_new();
    gtk_widget_set_size_request(entry, 420, -1);
    char cur_url[512];
    load_url(cur_url, sizeof(cur_url));
    gtk_entry_set_text(GTK_ENTRY(entry), cur_url);

    gtk_box_pack_start(GTK_BOX(area), lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 0);
    gtk_widget_show_all(dlg);

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *u = gtk_entry_get_text(GTK_ENTRY(entry));
        if (u && u[0]) {
            char *q = g_shell_quote(u);
            char cmd[1024];
            snprintf(cmd, sizeof(cmd), "/usr/bin/gleam-update set-url %s >/dev/null 2>&1", q);
            int r = system(cmd); (void)r;
            g_free(q);
            run_check(ui);
        }
    }
    gtk_widget_destroy(dlg);
}

int main(int argc, char **argv) {
    setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    UpdaterUI ui;
    memset(&ui, 0, sizeof(ui));
    ui.is_dark = detect_dark_mode();

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = ui.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 21px; font-weight: 700; color: #FFFFFF; }\n"
        ".status-md { font-size: 15px; font-weight: 700; color: #62B5FF; }\n"
        ".muted-text { font-size: 12px; color: #9AA3B5; }\n"
        ".card-box { background: #242936; border: 1px solid #323846; border-radius: 14px; padding: 16px; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 9px 22px; font-size: 13px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".pill-btn:disabled { background: #313746; color: #7C869B; }\n"
        ".ghost-btn { background: #2A2F3C; color: #E8EEF8; border: 1px solid #3A4152; border-radius: 99px; padding: 8px 16px; font-size: 12.5px; }\n"
        ".link-btn { background: transparent; color: #8A96AD; border: none; font-size: 11.5px; padding: 4px 8px; }\n"
        ".link-btn:hover { color: #FFFFFF; }\n"
        ".warn-link { background: transparent; color: #F0A858; border: none; font-size: 11.5px; font-weight: 600; padding: 4px 8px; }\n"
        ".warn-link:hover { color: #FFC57A; }\n"
        ".footer-bar { border-top: 1px solid #2C3140; padding-top: 8px; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 21px; font-weight: 700; color: #111520; }\n"
        ".status-md { font-size: 15px; font-weight: 700; color: #1E79C9; }\n"
        ".muted-text { font-size: 12px; color: #667085; }\n"
        ".card-box { background: #F6F8FB; border: 1px solid #E5E9F0; border-radius: 14px; padding: 16px; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 9px 22px; font-size: 13px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".pill-btn:disabled { background: #DCE2EC; color: #8A94A6; }\n"
        ".ghost-btn { background: #F2F4F8; color: #242B3A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 8px 16px; font-size: 12.5px; }\n"
        ".link-btn { background: transparent; color: #667085; border: none; font-size: 11.5px; padding: 4px 8px; }\n"
        ".link-btn:hover { color: #111520; }\n"
        ".warn-link { background: transparent; color: #B85D00; border: none; font-size: 11.5px; font-weight: 600; padding: 4px 8px; }\n"
        ".warn-link:hover { color: #8A4500; }\n"
        ".footer-bar { border-top: 1px solid #EAEEF4; padding-top: 8px; }\n";

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "GleamOS Update");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 510, 380);
    gtk_window_set_resizable(GTK_WINDOW(ui.window), FALSE);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(root), 22);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    /* Header */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale("/usr/share/plymouth/themes/cutefish-logo/logo.png", 56, 56, TRUE, NULL);
    if (pb) {
        gtk_box_pack_start(GTK_BOX(hdr), gtk_image_new_from_pixbuf(pb), FALSE, FALSE, 0);
        g_object_unref(pb);
    }
    GtkWidget *htxt = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    ui.ver_label = gtk_label_new("GleamOS 1.1.0");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.ver_label), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(ui.ver_label), 0.0);
    GtkWidget *sub = gtk_label_new("One-click OTA updates with automatic pre-update rollback snapshots");
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
    gtk_box_pack_start(GTK_BOX(htxt), ui.ver_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(htxt), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr), htxt, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), hdr, FALSE, FALSE, 0);

    /* Clean Status Card */
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "card-box");
    ui.status_label = gtk_label_new("Checking for updates...");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.status_label), "status-md");
    gtk_label_set_xalign(GTK_LABEL(ui.status_label), 0.0);
    ui.notes_label = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.notes_label), "muted-text");
    gtk_label_set_line_wrap(GTK_LABEL(ui.notes_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(ui.notes_label), 0.0);
    gtk_box_pack_start(GTK_BOX(card), ui.status_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), ui.notes_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), card, TRUE, TRUE, 0);

    /* Optional system & Store apps checkbox */
    ui.sys_check = gtk_check_button_new_with_label("Also update Debian & Flathub Store apps");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.sys_check), TRUE);
    gtk_box_pack_start(GTK_BOX(root), ui.sys_check, FALSE, FALSE, 0);

    /* Primary Actions */
    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *chk = gtk_button_new_with_label("Check for updates");
    gtk_style_context_add_class(gtk_widget_get_style_context(chk), "ghost-btn");
    g_signal_connect(chk, "clicked", G_CALLBACK(on_check_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(btns), chk, FALSE, FALSE, 0);

    ui.install_btn = gtk_button_new_with_label("Download & Install");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.install_btn), "pill-btn");
    gtk_widget_set_sensitive(ui.install_btn, FALSE);
    g_signal_connect(ui.install_btn, "clicked", G_CALLBACK(on_install_clicked), &ui);
    gtk_box_pack_end(GTK_BOX(btns), ui.install_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), btns, FALSE, FALSE, 0);

    /* Subtle Footer (Offline file install + 1-Click Rollback + Source URL) */
    GtkWidget *ftr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(ftr), "footer-bar");
    GtkWidget *file_btn = gtk_button_new_with_label("Install from file...");
    gtk_style_context_add_class(gtk_widget_get_style_context(file_btn), "link-btn");
    g_signal_connect(file_btn, "clicked", G_CALLBACK(on_file_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(ftr), file_btn, FALSE, FALSE, 0);

    ui.rollback_btn = gtk_button_new_with_label("Roll back...");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.rollback_btn), "warn-link");
    g_signal_connect(ui.rollback_btn, "clicked", G_CALLBACK(on_rollback_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(ftr), ui.rollback_btn, FALSE, FALSE, 0);

    GtkWidget *bug_btn = gtk_button_new_with_label("Report a Bug...");
    gtk_style_context_add_class(gtk_widget_get_style_context(bug_btn), "link-btn");
    g_signal_connect(bug_btn, "clicked", G_CALLBACK(on_bug_clicked), &ui);
    gtk_box_pack_end(GTK_BOX(ftr), bug_btn, FALSE, FALSE, 0);

    GtkWidget *src_btn = gtk_button_new_with_label("Source...");
    gtk_style_context_add_class(gtk_widget_get_style_context(src_btn), "link-btn");
    g_signal_connect(src_btn, "clicked", G_CALLBACK(on_source_clicked), &ui);
    gtk_box_pack_end(GTK_BOX(ftr), src_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ftr, FALSE, FALSE, 0);

    gtk_widget_show_all(ui.window);
    run_check(&ui);
    gtk_main();
    return 0;
}
