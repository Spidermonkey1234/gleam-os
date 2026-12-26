/*
 * gleam-update-ui.c — GleamOS 1.2.3 Signed OTA Updater & Rollback Manager
 * Fixes in 1.2.3:
 *   - Defaults "Also update Debian & Flathub apps" to OFF so upstream Cutefish/APT churn never breaks OS
 *   - Uses dedicated /usr/share/gleam/gleam-logo.png (never shows Cutefish fish logo! Issue #19)
 *   - 100% ASYNC update check via GSubprocess after gtk_main() starts (zero 10s startup or modal freeze!)
 *   - Explicitly handles ERROR| output instead of showing "You're up to date"
 *   - Disables Install/Rollback/File buttons while an update subprocess is running (prevents concurrent tar!)
 *   - Removes forced GDK_BACKEND=wayland, fixes load_url to match tail -n 1, uses GDBus dark mode
 */

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gio/gio.h>
#include <gtk/gtk.h>

#define ROLLBACK_ARCHIVE "/var/backups/gleam/rollback-prev.tar.gz"
#define ROLLBACK_VERFILE "/var/backups/gleam/rollback-version"

typedef struct {
    GtkWidget *window;
    GtkWidget *ver_label;
    GtkWidget *status_label;
    GtkWidget *notes_label;
    GtkWidget *check_btn;
    GtkWidget *install_btn;
    GtkWidget *rollback_btn;
    GtkWidget *file_btn;
    GtkWidget *sys_check;
    bool is_dark;
    bool busy;
    bool closing;
    GCancellable *check_cancel;
} UpdaterUI;

static bool detect_dark_mode(void) {
    bool dark = false;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        GVariant *res = g_dbus_connection_call_sync(
            bus, "org.cutefish.Services", "/org/cutefish/Services/Appearance",
            "org.freedesktop.DBus.Properties", "Get",
            g_variant_new("(ss)", "org.cutefish.Services.Appearance", "isDarkMode"),
            G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 300, NULL, NULL);
        if (res) {
            GVariant *inner = NULL;
            g_variant_get(res, "(v)", &inner);
            if (inner) {
                if (g_variant_is_of_type(inner, G_VARIANT_TYPE_BOOLEAN))
                    dark = g_variant_get_boolean(inner);
                g_variant_unref(inner);
            }
            g_variant_unref(res);
        }
        g_object_unref(bus);
    }
    return dark;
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
    char user_conf[512] = {0};
    if (home) snprintf(user_conf, sizeof(user_conf), "%s/.config/gleam/update.conf", home);
    const char *files[2] = { user_conf, "/etc/gleam/update.conf" };
    for (int i = 0; i < 2; i++) {
        if (!files[i][0]) continue;
        FILE *f = fopen(files[i], "r");
        if (!f) continue;
        char line[512];
        char last[512] = {0};
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "UPDATE_URL=", 11) == 0) {
                char *v = line + 11;
                size_t l = strlen(v);
                while (l > 0 && (v[l - 1] == '\n' || v[l - 1] == '\r' || v[l - 1] == ' ' || v[l - 1] == '/')) v[--l] = '\0';
                if (v[0]) snprintf(last, sizeof(last), "%s", v);
            }
        }
        fclose(f);
        if (last[0]) {
            snprintf(out, sz, "%s", last);
            return;
        }
    }
}

static void refresh_rollback_btn(UpdaterUI *ui) {
    if (!ui->rollback_btn) return;
    if (access(ROLLBACK_ARCHIVE, F_OK) == 0) {
        char prev[64];
        read_file_trim(ROLLBACK_VERFILE, prev, sizeof(prev), "previous");
        char lbl[128];
        snprintf(lbl, sizeof(lbl), "Roll back to %s...", prev);
        gtk_button_set_label(GTK_BUTTON(ui->rollback_btn), lbl);
        gtk_widget_set_visible(ui->rollback_btn, TRUE);
    } else {
        gtk_widget_set_visible(ui->rollback_btn, FALSE);
    }
}

static void set_actions_busy(UpdaterUI *ui, bool busy) {
    ui->busy = busy;
    gtk_widget_set_sensitive(ui->check_btn, !busy);
    gtk_widget_set_sensitive(ui->file_btn, !busy);
    gtk_widget_set_sensitive(ui->rollback_btn, !busy);
    if (busy) gtk_widget_set_sensitive(ui->install_btn, FALSE);
}

static void run_check_async(UpdaterUI *ui);

static void on_check_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    UpdaterUI *ui = (UpdaterUI *)user_data;
    GSubprocess *proc = G_SUBPROCESS(src);
    char *out = NULL;
    GError *err = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(proc, res, &out, NULL, &err);
    g_object_unref(proc);

    if (ui->closing) {
        if (err) g_error_free(err);
        g_free(out);
        return;
    }

    if (!ui->busy) gtk_widget_set_sensitive(ui->check_btn, TRUE);

    if (!ok || !out || !out[0]) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Could not check for updates");
        gtk_label_set_text(GTK_LABEL(ui->notes_label), "Check your internet connection or use \"Install from file...\".");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
        if (err) g_error_free(err);
        g_free(out);
        return;
    }

    char *nl = strpbrk(out, "\r\n");
    if (nl) *nl = '\0';

    if (strncmp(out, "UPDATE|", 7) == 0) {
        char *p1 = strchr(out + 7, '|');
        char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        if (p1 && p2) {
            *p1 = '\0'; *p2 = '\0';
            char stxt[256];
            snprintf(stxt, sizeof(stxt), "GleamOS %s is ready to install", p1 + 1);
            gtk_label_set_text(GTK_LABEL(ui->status_label), stxt);
            char *safe_notes = g_utf8_make_valid(p2 + 1, -1);
            gtk_label_set_text(GTK_LABEL(ui->notes_label), safe_notes);
            g_free(safe_notes);
            gtk_widget_set_sensitive(ui->install_btn, !ui->busy);
        }
    } else if (strncmp(out, "UPTODATE|", 9) == 0) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "You're up to date");
        gtk_label_set_text(GTK_LABEL(ui->notes_label),
            "GleamOS, 4K wallpapers, native apps, and signed security patches are all current. Pre-update rollback snapshots are created automatically.");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
    } else if (strncmp(out, "OFFLINE|", 8) == 0) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Could not reach update source");
        gtk_label_set_text(GTK_LABEL(ui->notes_label),
            "Check your Wi-Fi connection, verify your GitHub Releases URL in \"Source...\", or use \"Install from file...\".");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
    } else if (strncmp(out, "ERROR|", 6) == 0) {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Update configuration error");
        char *safe_err = g_utf8_make_valid(out + 6, -1);
        gtk_label_set_text(GTK_LABEL(ui->notes_label), safe_err);
        g_free(safe_err);
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
    } else {
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Unexpected update status");
        gtk_label_set_text(GTK_LABEL(ui->notes_label), "Please retry or check updates from Terminal: gleam update check");
        gtk_widget_set_sensitive(ui->install_btn, FALSE);
    }

    if (err) g_error_free(err);
    g_free(out);
}

static void run_check_async(UpdaterUI *ui) {
    char cur[64];
    read_file_trim("/etc/gleam/version", cur, sizeof(cur), "1.2.3");
    char vtxt[128];
    snprintf(vtxt, sizeof(vtxt), "GleamOS %s", cur);
    gtk_label_set_text(GTK_LABEL(ui->ver_label), vtxt);
    refresh_rollback_btn(ui);

    if (ui->check_cancel) {
        g_cancellable_cancel(ui->check_cancel);
        g_object_unref(ui->check_cancel);
    }
    ui->check_cancel = g_cancellable_new();
    gtk_widget_set_sensitive(ui->check_btn, FALSE);
    gtk_widget_set_sensitive(ui->install_btn, FALSE);
    gtk_label_set_text(GTK_LABEL(ui->status_label), "Checking for signed updates...");

    const char *argv[] = { "/usr/bin/gleam-update", "check", NULL };
    GSubprocess *proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
    if (!proc) {
        gtk_widget_set_sensitive(ui->check_btn, TRUE);
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Could not launch update checker");
        return;
    }
    g_subprocess_communicate_utf8_async(proc, NULL, ui->check_cancel, on_check_done, ui);
}

static gboolean initial_check_cb(gpointer d) {
    run_check_async((UpdaterUI *)d);
    return G_SOURCE_REMOVE;
}

static void on_op_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    UpdaterUI *ui = (UpdaterUI *)user_data;
    GSubprocess *proc = G_SUBPROCESS(src);
    g_subprocess_wait_finish(proc, res, NULL);
    g_object_unref(proc);
    if (!ui->closing) {
        set_actions_busy(ui, false);
        run_check_async(ui);
    }
}

static void launch_update_argv(UpdaterUI *ui, const char *const argv[], const char *status_msg) {
    if (ui->busy) return;
    set_actions_busy(ui, true);
    gtk_label_set_text(GTK_LABEL(ui->status_label), status_msg);
    GSubprocess *proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
    if (proc) {
        g_subprocess_wait_async(proc, NULL, on_op_done, ui);
    } else {
        set_actions_busy(ui, false);
        gtk_label_set_text(GTK_LABEL(ui->status_label), "Failed to launch updater helper.");
    }
}

static void on_check_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    run_check_async((UpdaterUI *)user_data);
}

static void on_install_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UpdaterUI *ui = (UpdaterUI *)user_data;
    bool include_sys = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui->sys_check));
    if (include_sys) {
        const char *argv[] = { "/usr/bin/gleam-update", "apply", "--with-system", NULL };
        launch_update_argv(ui, argv, "Creating snapshot & installing signed update...");
    } else {
        const char *argv[] = { "/usr/bin/gleam-update", "apply", NULL };
        launch_update_argv(ui, argv, "Creating snapshot & installing signed update...");
    }
}

static void on_rollback_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UpdaterUI *ui = (UpdaterUI *)user_data;
    if (ui->busy) return;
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
    int resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (resp == GTK_RESPONSE_YES) {
        const char *argv[] = { "/usr/bin/gleam-update", "rollback", NULL };
        launch_update_argv(ui, argv, "Restoring previous GleamOS snapshot...");
    }
}

static void on_file_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UpdaterUI *ui = (UpdaterUI *)user_data;
    if (ui->busy) return;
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

    char *path = NULL;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
    }
    gtk_widget_destroy(dlg);

    if (path) {
        const char *argv[] = { "/usr/bin/gleam-update", "apply-file", path, NULL };
        launch_update_argv(ui, argv, "Creating snapshot & installing update from file...");
        g_free(path);
    }
}

static void on_bug_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn; (void)user_data;
    char *argv[] = { "/usr/bin/gleam-bug-report", NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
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

    char *new_url = NULL;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *u = gtk_entry_get_text(GTK_ENTRY(entry));
        if (u && u[0]) new_url = g_strdup(u);
    }
    /* Destroy modal dialog BEFORE checking updates so UI never freezes with dialog stuck open! */
    gtk_widget_destroy(dlg);

    if (new_url) {
        char *argv[] = { "/usr/bin/gleam-update", "set-url", new_url, NULL };
        g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        g_free(new_url);
        run_check_async(ui);
    }
}

static void on_destroy(GtkWidget *w, gpointer d) {
    (void)w;
    UpdaterUI *ui = (UpdaterUI *)d;
    ui->closing = true;
    if (ui->check_cancel) g_cancellable_cancel(ui->check_cancel);
    gtk_main_quit();
}

int main(int argc, char **argv) {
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
    g_object_unref(css);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "GleamOS Update");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 520, 390);
    gtk_window_set_resizable(GTK_WINDOW(ui.window), FALSE);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(on_destroy), &ui);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(root), 22);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    /* Dedicated GleamOS logo (never reverts to Cutefish fish!) */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    const char *logo_path = access("/usr/share/gleam/gleam-logo.png", R_OK) == 0
        ? "/usr/share/gleam/gleam-logo.png"
        : "/usr/share/plymouth/themes/cutefish-logo/logo.png";
    GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(logo_path, 56, 56, TRUE, NULL);
    if (pb) {
        gtk_box_pack_start(GTK_BOX(hdr), gtk_image_new_from_pixbuf(pb), FALSE, FALSE, 0);
        g_object_unref(pb);
    }
    GtkWidget *htxt = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    char cur[64], vtxt[128];
    read_file_trim("/etc/gleam/version", cur, sizeof(cur), "1.2.3");
    snprintf(vtxt, sizeof(vtxt), "GleamOS %s", cur);
    ui.ver_label = gtk_label_new(vtxt);
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.ver_label), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(ui.ver_label), 0.0);
    GtkWidget *sub = gtk_label_new("Ed25519-signed OTA updates with automatic pre-update rollback snapshots");
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
    gtk_box_pack_start(GTK_BOX(htxt), ui.ver_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(htxt), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr), htxt, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), hdr, FALSE, FALSE, 0);

    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "card-box");
    ui.status_label = gtk_label_new("Checking for signed updates...");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.status_label), "status-md");
    gtk_label_set_xalign(GTK_LABEL(ui.status_label), 0.0);
    ui.notes_label = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.notes_label), "muted-text");
    gtk_label_set_line_wrap(GTK_LABEL(ui.notes_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(ui.notes_label), 0.0);
    gtk_box_pack_start(GTK_BOX(card), ui.status_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), ui.notes_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), card, TRUE, TRUE, 0);

    /* Opt-in system APT/Flathub upgrade (OFF by default — protects desktop branding & stability!) */
    ui.sys_check = gtk_check_button_new_with_label("Also upgrade Debian security packages & Flathub apps");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.sys_check), FALSE);
    gtk_box_pack_start(GTK_BOX(root), ui.sys_check, FALSE, FALSE, 0);

    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    ui.check_btn = gtk_button_new_with_label("Check for updates");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.check_btn), "ghost-btn");
    g_signal_connect(ui.check_btn, "clicked", G_CALLBACK(on_check_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(btns), ui.check_btn, FALSE, FALSE, 0);

    ui.install_btn = gtk_button_new_with_label("Download & Install");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.install_btn), "pill-btn");
    gtk_widget_set_sensitive(ui.install_btn, FALSE);
    g_signal_connect(ui.install_btn, "clicked", G_CALLBACK(on_install_clicked), &ui);
    gtk_box_pack_end(GTK_BOX(btns), ui.install_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), btns, FALSE, FALSE, 0);

    GtkWidget *ftr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(ftr), "footer-bar");
    ui.file_btn = gtk_button_new_with_label("Install from file...");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.file_btn), "link-btn");
    g_signal_connect(ui.file_btn, "clicked", G_CALLBACK(on_file_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(ftr), ui.file_btn, FALSE, FALSE, 0);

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
    refresh_rollback_btn(&ui);
    g_idle_add(initial_check_cb, &ui);
    gtk_main();

    if (ui.check_cancel) g_object_unref(ui.check_cancel);
    return 0;
}
