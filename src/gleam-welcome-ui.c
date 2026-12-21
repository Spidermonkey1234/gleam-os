/*
 * gleam-welcome-ui.c
 * First-Boot 60-Second Onboarding & Quick Setup for GleamOS 1.1.
 * - Solid #FFFFFF Light Mode / #1B1E26 Dark Mode
 * - Theme switcher (Light / Dark) + signature 4K wallpapers (including Aurora Fjord!)
 * - 1-click optional Starter App Packs (Everyday, Gaming, Creator, Dev)
 * - Quick launch buttons for Gleam Store, Web Apps, Updater, System Flex Card
 * - Automatically marks ~/.config/gleam/welcome-done unless user keeps "Show on startup"
 */

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gtk/gtk.h>

typedef struct {
    GtkWidget *window;
    GtkWidget *startup_chk;
    GtkWidget *status_lbl;
    bool is_dark;
} WelcomeUI;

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

static void spawn_bg(const char *cmd) {
    char full[1024];
    snprintf(full, sizeof(full), "%s >/dev/null 2>&1 &", cmd);
    int r = system(full);
    (void)r;
}

static void on_theme_light(GtkButton *b, gpointer d) {
    (void)b;
    WelcomeUI *ui = (WelcomeUI *)d;
    spawn_bg("gdbus call --session --dest org.cutefish.Services "
             "--object-path /org/cutefish/Services/Appearance "
             "--method org.cutefish.Services.Appearance.setDarkMode false");
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Switched to Crisp Light Mode.");
}

static void on_theme_dark(GtkButton *b, gpointer d) {
    (void)b;
    WelcomeUI *ui = (WelcomeUI *)d;
    spawn_bg("gdbus call --session --dest org.cutefish.Services "
             "--object-path /org/cutefish/Services/Appearance "
             "--method org.cutefish.Services.Appearance.setDarkMode true");
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Switched to Obsidian Dark Mode.");
}

static void on_wp_btn(GtkButton *b, gpointer d) {
    WelcomeUI *ui = (WelcomeUI *)d;
    const char *wp = (const char *)g_object_get_data(G_OBJECT(b), "wp-path");
    const char *label = (const char *)g_object_get_data(G_OBJECT(b), "wp-name");
    if (!wp) return;
    char cmd[768];
    snprintf(cmd, sizeof(cmd), "/usr/bin/gleam-wallpaper set-static '%s'", wp);
    spawn_bg(cmd);
    char msg[160];
    snprintf(msg, sizeof(msg), "Applied 4K wallpaper: %s", label ? label : wp);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
}

static void on_pack_clicked(GtkButton *b, gpointer d) {
    WelcomeUI *ui = (WelcomeUI *)d;
    const char *pack = (const char *)g_object_get_data(G_OBJECT(b), "pack-id");
    if (!pack) return;
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "/usr/bin/gleam-welcome install-pack %s", pack);
    spawn_bg(cmd);
    char msg[160];
    snprintf(msg, sizeof(msg), "Opening installer for the %s Pack...", pack);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
}

static void on_tool_clicked(GtkButton *b, gpointer d) {
    (void)d;
    const char *cmd = (const char *)g_object_get_data(G_OBJECT(b), "tool-cmd");
    if (cmd) spawn_bg(cmd);
}

static void save_done_flag(WelcomeUI *ui) {
    const char *home = getenv("HOME");
    if (!home) return;
    char dir[512], flag[560];
    snprintf(dir, sizeof(dir), "%s/.config/gleam", home);
    g_mkdir_with_parents(dir, 0755);
    snprintf(flag, sizeof(flag), "%s/welcome-done", dir);
    bool keep = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui->startup_chk));
    if (keep) {
        unlink(flag);
    } else {
        FILE *f = fopen(flag, "w");
        if (f) { fputs("1\n", f); fclose(f); }
    }
}

static void on_finish(GtkButton *b, gpointer d) {
    (void)b;
    WelcomeUI *ui = (WelcomeUI *)d;
    save_done_flag(ui);
    gtk_widget_destroy(ui->window);
}

static gboolean on_delete(GtkWidget *w, GdkEvent *e, gpointer d) {
    (void)w; (void)e;
    save_done_flag((WelcomeUI *)d);
    return FALSE;
}

static GtkWidget *make_pack_card(WelcomeUI *ui, const char *id, const char *title, const char *desc) {
    GtkWidget *btn = gtk_button_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(btn), "pack-card");
    g_object_set_data(G_OBJECT(btn), "pack-id", (gpointer)id);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_pack_clicked), ui);

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *t = gtk_label_new(title);
    gtk_style_context_add_class(gtk_widget_get_style_context(t), "card-title");
    gtk_label_set_xalign(GTK_LABEL(t), 0.0);
    GtkWidget *s = gtk_label_new(desc);
    gtk_style_context_add_class(gtk_widget_get_style_context(s), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(s), 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(s), TRUE);
    gtk_box_pack_start(GTK_BOX(vb), t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), s, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(btn), vb);
    return btn;
}

int main(int argc, char **argv) {
    setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    WelcomeUI ui;
    memset(&ui, 0, sizeof(ui));
    ui.is_dark = detect_dark_mode();

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = ui.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-xl { font-size: 23px; font-weight: 700; color: #FFFFFF; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #E8EEF8; }\n"
        ".muted-text { font-size: 12px; color: #9AA3B5; }\n"
        ".card-title { font-size: 13px; font-weight: 600; color: #FFFFFF; }\n"
        ".section-box { background: #242936; border: 1px solid #323846; border-radius: 14px; padding: 14px; }\n"
        ".pack-card { background: #242936; border: 1px solid #323846; border-radius: 12px; padding: 12px; }\n"
        ".pack-card:hover { background: #2C3344; border-color: #4CA6FF; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 9px 22px; font-size: 13px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".ghost-btn { background: #2B3140; color: #EDF2FA; border: 1px solid #3A4254; border-radius: 99px; padding: 6px 14px; font-size: 12px; }\n"
        ".ghost-btn:hover { background: #353D4F; border-color: #4CA6FF; }\n"
        ".footer-bar { border-top: 1px solid #2C3140; padding-top: 10px; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; }\n"
        ".title-xl { font-size: 23px; font-weight: 700; color: #111520; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #182030; }\n"
        ".muted-text { font-size: 12px; color: #667085; }\n"
        ".card-title { font-size: 13px; font-weight: 600; color: #141824; }\n"
        ".section-box { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 14px; padding: 14px; }\n"
        ".pack-card { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 12px; padding: 12px; }\n"
        ".pack-card:hover { background: #EEF4FC; border-color: #2B8ADA; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 9px 22px; font-size: 13px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".ghost-btn { background: #F2F4F8; color: #242B3A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 6px 14px; font-size: 12px; }\n"
        ".ghost-btn:hover { background: #E6ECF6; border-color: #2B8ADA; }\n"
        ".footer-bar { border-top: 1px solid #EAEEF4; padding-top: 10px; }\n";

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Welcome to GleamOS");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 650, 600);
    gtk_window_set_position(GTK_WINDOW(ui.window), GTK_WIN_POS_CENTER);
    g_signal_connect(ui.window, "delete-event", G_CALLBACK(on_delete), &ui);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(root), 22);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    /* Hero */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale("/usr/share/plymouth/themes/cutefish-logo/logo.png", 58, 58, TRUE, NULL);
    if (pb) {
        gtk_box_pack_start(GTK_BOX(hdr), gtk_image_new_from_pixbuf(pb), FALSE, FALSE, 0);
        g_object_unref(pb);
    }
    GtkWidget *htxt = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *title = gtk_label_new("Welcome to GleamOS 1.1");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "title-xl");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    GtkWidget *sub = gtk_label_new("One desktop. Every app. Zero bloat. Press Win for Spotlight, Win+V for Clipboard, Win+B for Flex Card.");
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "muted-text");
    gtk_label_set_line_wrap(GTK_LABEL(sub), TRUE);
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
    gtk_box_pack_start(GTK_BOX(htxt), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(htxt), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr), htxt, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), hdr, FALSE, FALSE, 0);

    /* 1. Appearance & Wallpapers */
    GtkWidget *look = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(look), "section-box");
    GtkWidget *lhdr = gtk_label_new("1. Pick Your Style & 4K Wallpaper");
    gtk_style_context_add_class(gtk_widget_get_style_context(lhdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(lhdr), 0.0);
    gtk_box_pack_start(GTK_BOX(look), lhdr, FALSE, FALSE, 0);

    GtkWidget *lrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *b_light = gtk_button_new_with_label("Light Mode");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_light), "ghost-btn");
    g_signal_connect(b_light, "clicked", G_CALLBACK(on_theme_light), &ui);
    GtkWidget *b_dark = gtk_button_new_with_label("Dark Mode");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_dark), "ghost-btn");
    g_signal_connect(b_dark, "clicked", G_CALLBACK(on_theme_dark), &ui);

    GtkWidget *b_aur = gtk_button_new_with_label("Aurora Fjord");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_aur), "ghost-btn");
    g_object_set_data(G_OBJECT(b_aur), "wp-path", (gpointer)"/usr/share/backgrounds/cutefishos/gleam-aurora.jpg");
    g_object_set_data(G_OBJECT(b_aur), "wp-name", (gpointer)"Aurora Fjord");
    g_signal_connect(b_aur, "clicked", G_CALLBACK(on_wp_btn), &ui);

    GtkWidget *b_alp = gtk_button_new_with_label("Alpine Lake");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_alp), "ghost-btn");
    g_object_set_data(G_OBJECT(b_alp), "wp-path", (gpointer)"/usr/share/backgrounds/cutefishos/gleam-alpine-lake.jpg");
    g_object_set_data(G_OBJECT(b_alp), "wp-name", (gpointer)"Dolomite Alpine Lake");
    g_signal_connect(b_alp, "clicked", G_CALLBACK(on_wp_btn), &ui);

    GtkWidget *b_allwp = gtk_button_new_with_label("All 12 Wallpapers...");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_allwp), "ghost-btn");
    g_object_set_data(G_OBJECT(b_allwp), "tool-cmd", (gpointer)"/usr/bin/gleam-wallpaper");
    g_signal_connect(b_allwp, "clicked", G_CALLBACK(on_tool_clicked), &ui);

    gtk_box_pack_start(GTK_BOX(lrow), b_light, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(lrow), b_dark, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(lrow), b_aur, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(lrow), b_alp, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(lrow), b_allwp, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(look), lrow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), look, FALSE, FALSE, 0);

    /* 2. Starter App Packs */
    GtkWidget *phdr = gtk_label_new("2. Optional One-Click Starter Packs (Zero Bloat By Default)");
    gtk_style_context_add_class(gtk_widget_get_style_context(phdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(phdr), 0.0);
    gtk_box_pack_start(GTK_BOX(root), phdr, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);

    gtk_grid_attach(GTK_GRID(grid), make_pack_card(&ui, "everyday", "Everyday Essentials", "VLC Media Player, LibreOffice Suite & Firefox"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), make_pack_card(&ui, "gaming",   "PC Gaming Stack",     "Steam, Heroic (Epic/GOG), DXVK, GameMode & MangoHud"), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), make_pack_card(&ui, "creator",  "Creator Studio",      "GIMP, Kdenlive Video Editor, Audacity & OBS Studio"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), make_pack_card(&ui, "dev",      "Developer Pack",      "Git, VSCodium, Python 3, Node.js, Build Tools & Distrobox"), 1, 1, 1, 1);
    gtk_box_pack_start(GTK_BOX(root), grid, FALSE, FALSE, 0);

    /* 3. Built-in Tools */
    GtkWidget *thdr = gtk_label_new("3. Explore Built-In GleamOS Tools");
    gtk_style_context_add_class(gtk_widget_get_style_context(thdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(thdr), 0.0);
    gtk_box_pack_start(GTK_BOX(root), thdr, FALSE, FALSE, 0);

    GtkWidget *trow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    const char *tools[4][2] = {
        { "Gleam Store",      "/usr/bin/gleam-store" },
        { "Web Apps",         "/usr/bin/gleam-webapps" },
        { "System Updates",   "/usr/bin/gleam-update" },
        { "RAM Flex Card",    "/usr/bin/gleam-bench" }
    };
    for (int i = 0; i < 4; i++) {
        GtkWidget *tb = gtk_button_new_with_label(tools[i][0]);
        gtk_style_context_add_class(gtk_widget_get_style_context(tb), "ghost-btn");
        g_object_set_data(G_OBJECT(tb), "tool-cmd", (gpointer)tools[i][1]);
        g_signal_connect(tb, "clicked", G_CALLBACK(on_tool_clicked), &ui);
        gtk_box_pack_start(GTK_BOX(trow), tb, TRUE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), trow, FALSE, FALSE, 0);

    ui.status_lbl = gtk_label_new("Tip: Double-click any .exe, .apk, .deb, .rpm, or .AppImage to run it directly.");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.status_lbl), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(ui.status_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(root), ui.status_lbl, FALSE, FALSE, 0);

    /* Footer */
    GtkWidget *ftr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(ftr), "footer-bar");
    ui.startup_chk = gtk_check_button_new_with_label("Show Welcome on next login");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.startup_chk), FALSE);
    gtk_box_pack_start(GTK_BOX(ftr), ui.startup_chk, FALSE, FALSE, 0);

    GtkWidget *done_btn = gtk_button_new_with_label("Start Using GleamOS");
    gtk_style_context_add_class(gtk_widget_get_style_context(done_btn), "pill-btn");
    g_signal_connect(done_btn, "clicked", G_CALLBACK(on_finish), &ui);
    gtk_box_pack_end(GTK_BOX(ftr), done_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ftr, FALSE, FALSE, 0);

    gtk_widget_show_all(ui.window);
    gtk_main();
    return 0;
}
