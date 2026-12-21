/*
 * gleam-webapps-ui.c
 * Native Web Apps Studio for GleamOS 1.1.
 * Turns any website into a standalone desktop app on the Dock & Spotlight at 0 MB idle RAM.
 * - 8 one-click popular presets (ChatGPT, YouTube, Spotify, Netflix, Google Docs, Discord, WhatsApp, Xbox Cloud)
 * - Custom Name + URL creator with automatic favicon download
 * - Manage & uninstall existing Web Apps cleanly
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gtk/gtk.h>

typedef struct {
    const char *name;
    const char *slug;
    const char *url;
    const char *desc;
} WebPreset;

static const WebPreset g_presets[] = {
    { "ChatGPT",     "chatgpt",     "https://chatgpt.com",             "AI Assistant" },
    { "YouTube",     "youtube",     "https://www.youtube.com",         "Videos & Music" },
    { "Spotify",     "spotify",     "https://open.spotify.com",        "Music Streaming" },
    { "Discord",     "discord",     "https://discord.com/app",         "Chat & Voice" },
    { "Netflix",     "netflix",     "https://www.netflix.com",         "Movies & Shows" },
    { "Google Docs", "google-docs", "https://docs.google.com",         "Documents" },
    { "WhatsApp",    "whatsapp",    "https://web.whatsapp.com",        "Messaging" },
    { "Xbox Cloud",  "xbox-cloud",  "https://www.xbox.com/play",       "Cloud Gaming" },
};
#define NUM_PRESETS ((int)(sizeof(g_presets) / sizeof(g_presets[0])))

typedef struct {
    GtkWidget *window;
    GtkWidget *name_entry;
    GtkWidget *url_entry;
    GtkWidget *status_lbl;
    GtkWidget *installed_box;
    GtkWidget *preset_btns[NUM_PRESETS];
    bool is_dark;
} WebAppsUI;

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

static void make_slug(const char *name, char *out, size_t sz) {
    size_t j = 0;
    bool last_dash = true;
    for (size_t i = 0; name[i] && j + 1 < sz; i++) {
        unsigned char c = (unsigned char)name[i];
        if (isalnum(c)) {
            out[j++] = (char)tolower(c);
            last_dash = false;
        } else if (!last_dash) {
            out[j++] = '-';
            last_dash = true;
        }
    }
    while (j > 0 && out[j - 1] == '-') j--;
    if (j == 0) snprintf(out, sz, "webapp");
    else out[j] = '\0';
}

static bool is_preset_installed(const char *slug) {
    const char *home = getenv("HOME");
    if (!home) return false;
    char path[512];
    snprintf(path, sizeof(path), "%s/.local/share/applications/gleam-webapp-%s.desktop", home, slug);
    return access(path, F_OK) == 0;
}

static void install_webapp(WebAppsUI *ui, const char *name, const char *raw_url, const char *forced_slug) {
    if (!name || !name[0] || !raw_url || !raw_url[0]) {
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Please enter both an app name and a website URL.");
        return;
    }
    char url[1024];
    if (strncmp(raw_url, "http://", 7) == 0 || strncmp(raw_url, "https://", 8) == 0) {
        snprintf(url, sizeof(url), "%s", raw_url);
    } else {
        snprintf(url, sizeof(url), "https://%s", raw_url);
    }

    char slug[96];
    if (forced_slug && forced_slug[0]) snprintf(slug, sizeof(slug), "%s", forced_slug);
    else make_slug(name, slug, sizeof(slug));

    const char *home = getenv("HOME");
    if (!home) return;

    char app_dir[512], icon_dir[512];
    snprintf(app_dir, sizeof(app_dir), "%s/.local/share/applications", home);
    snprintf(icon_dir, sizeof(icon_dir), "%s/.local/share/icons/gleam-webapps", home);
    g_mkdir_with_parents(app_dir, 0755);
    g_mkdir_with_parents(icon_dir, 0755);

    /* Extract domain for favicon fetch (best-effort async-safe quick curl) */
    char domain[256] = {0};
    const char *host = strstr(url, "://");
    host = host ? host + 3 : url;
    size_t di = 0;
    while (host[di] && host[di] != '/' && host[di] != ':' && di + 1 < sizeof(domain)) {
        domain[di] = host[di];
        di++;
    }
    domain[di] = '\0';

    char icon_path[640];
    snprintf(icon_path, sizeof(icon_path), "%s/%s.png", icon_dir, slug);
    if (domain[0]) {
        char *qd = g_shell_quote(domain);
        char *qi = g_shell_quote(icon_path);
        char fetch_cmd[1536];
        snprintf(fetch_cmd, sizeof(fetch_cmd),
                 "curl -fsSL --connect-timeout 3 --max-time 5 "
                 "'https://www.google.com/s2/favicons?sz=128&domain='\"%s\" -o %s 2>/dev/null || rm -f %s",
                 domain, qi, qi);
        /* Avoid unescaped domain injection by sanitizing domain chars */
        bool safe_dom = true;
        for (size_t i = 0; domain[i]; i++) {
            unsigned char c = (unsigned char)domain[i];
            if (!(isalnum(c) || c == '.' || c == '-')) { safe_dom = false; break; }
        }
        if (safe_dom) {
            int r = system(fetch_cmd); (void)r;
        }
        g_free(qd);
        g_free(qi);
    }

    struct stat st;
    const char *icon_val = (stat(icon_path, &st) == 0 && st.st_size > 120) ? icon_path : "applications-internet";

    char desktop_path[640];
    snprintf(desktop_path, sizeof(desktop_path), "%s/gleam-webapp-%s.desktop", app_dir, slug);
    FILE *f = fopen(desktop_path, "w");
    if (!f) {
        gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Could not write launcher file.");
        return;
    }
    char *qurl = g_shell_quote(url);
    fprintf(f,
            "[Desktop Entry]\n"
            "Type=Application\n"
            "Name=%s\n"
            "Comment=%s (Gleam Web App)\n"
            "Exec=/usr/bin/gleam-webapp-launch %s %s\n"
            "Icon=%s\n"
            "Terminal=false\n"
            "Categories=Network;WebBrowser;\n"
            "StartupWMClass=gleam-webapp-%s\n"
            "StartupNotify=true\n",
            name, url, qurl, slug, icon_val, slug);
    fclose(f);
    g_free(qurl);
    chmod(desktop_path, 0755);

    char upd[768];
    snprintf(upd, sizeof(upd), "update-desktop-database '%s' >/dev/null 2>&1 &", app_dir);
    int r = system(upd); (void)r;

    char msg[256];
    snprintf(msg, sizeof(msg), "Added \"%s\" to Spotlight & Launcher (0 MB idle RAM).", name);
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), msg);
}

static void refresh_ui(WebAppsUI *ui);

static void on_preset_clicked(GtkButton *btn, gpointer user_data) {
    WebAppsUI *ui = (WebAppsUI *)user_data;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "preset-idx"));
    if (idx < 0 || idx >= NUM_PRESETS) return;
    if (is_preset_installed(g_presets[idx].slug)) {
        char cmd[1024];
        char *qu = g_shell_quote(g_presets[idx].url);
        snprintf(cmd, sizeof(cmd), "/usr/bin/gleam-webapp-launch %s %s >/dev/null 2>&1 &",
                 qu, g_presets[idx].slug);
        int r = system(cmd); (void)r;
        g_free(qu);
        return;
    }
    install_webapp(ui, g_presets[idx].name, g_presets[idx].url, g_presets[idx].slug);
    refresh_ui(ui);
}

static void on_custom_add(GtkButton *btn, gpointer user_data) {
    (void)btn;
    WebAppsUI *ui = (WebAppsUI *)user_data;
    const char *name = gtk_entry_get_text(GTK_ENTRY(ui->name_entry));
    const char *url = gtk_entry_get_text(GTK_ENTRY(ui->url_entry));
    install_webapp(ui, name, url, NULL);
    gtk_entry_set_text(GTK_ENTRY(ui->name_entry), "");
    gtk_entry_set_text(GTK_ENTRY(ui->url_entry), "");
    refresh_ui(ui);
}

static void on_launch_installed(GtkButton *btn, gpointer user_data) {
    (void)user_data;
    const char *path = (const char *)g_object_get_data(G_OBJECT(btn), "desktop-path");
    if (!path) return;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "Exec=", 5) == 0) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            char cmd[1200];
            snprintf(cmd, sizeof(cmd), "%s >/dev/null 2>&1 &", line + 5);
            int r = system(cmd); (void)r;
            break;
        }
    }
    fclose(f);
}

static void on_remove_installed(GtkButton *btn, gpointer user_data) {
    WebAppsUI *ui = (WebAppsUI *)user_data;
    const char *path = (const char *)g_object_get_data(G_OBJECT(btn), "desktop-path");
    if (!path) return;
    unlink(path);
    const char *home = getenv("HOME");
    if (home) {
        char upd[768];
        snprintf(upd, sizeof(upd), "update-desktop-database '%s/.local/share/applications' >/dev/null 2>&1 &", home);
        int r = system(upd); (void)r;
    }
    gtk_label_set_text(GTK_LABEL(ui->status_lbl), "Removed web app.");
    refresh_ui(ui);
}

static void refresh_ui(WebAppsUI *ui) {
    for (int i = 0; i < NUM_PRESETS; i++) {
        if (!ui->preset_btns[i]) continue;
        bool inst = is_preset_installed(g_presets[i].slug);
        GtkStyleContext *ctx = gtk_widget_get_style_context(ui->preset_btns[i]);
        GtkWidget *badge = (GtkWidget *)g_object_get_data(G_OBJECT(ui->preset_btns[i]), "badge-lbl");
        if (inst) {
            gtk_style_context_add_class(ctx, "preset-installed");
            if (badge) gtk_label_set_text(GTK_LABEL(badge), "Open");
        } else {
            gtk_style_context_remove_class(ctx, "preset-installed");
            if (badge) gtk_label_set_text(GTK_LABEL(badge), "+ Add");
        }
    }

    GList *children = gtk_container_get_children(GTK_CONTAINER(ui->installed_box));
    for (GList *l = children; l != NULL; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);

    const char *home = getenv("HOME");
    if (!home) return;
    char dir_path[512];
    snprintf(dir_path, sizeof(dir_path), "%s/.local/share/applications", home);
    DIR *d = opendir(dir_path);
    int count = 0;
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strncmp(ent->d_name, "gleam-webapp-", 13) != 0) continue;
            if (!strstr(ent->d_name, ".desktop")) continue;
            char full[1024];
            snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);

            char title[128] = "Web App";
            FILE *f = fopen(full, "r");
            if (f) {
                char line[512];
                while (fgets(line, sizeof(line), f)) {
                    if (strncmp(line, "Name=", 5) == 0) {
                        size_t l = strlen(line);
                        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
                        snprintf(title, sizeof(title), "%s", line + 5);
                        break;
                    }
                }
                fclose(f);
            }

            count++;
            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
            gtk_style_context_add_class(gtk_widget_get_style_context(row), "inst-row");

            GtkWidget *lbl = gtk_label_new(title);
            gtk_style_context_add_class(gtk_widget_get_style_context(lbl), "card-title");
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
            gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 0);

            GtkWidget *open_b = gtk_button_new_with_label("Launch");
            gtk_style_context_add_class(gtk_widget_get_style_context(open_b), "pill-btn-sm");
            g_object_set_data_full(G_OBJECT(open_b), "desktop-path", g_strdup(full), g_free);
            g_signal_connect(open_b, "clicked", G_CALLBACK(on_launch_installed), ui);
            gtk_box_pack_end(GTK_BOX(row), open_b, FALSE, FALSE, 0);

            GtkWidget *rem_b = gtk_button_new_with_label("Remove");
            gtk_style_context_add_class(gtk_widget_get_style_context(rem_b), "ghost-btn-sm");
            g_object_set_data_full(G_OBJECT(rem_b), "desktop-path", g_strdup(full), g_free);
            g_signal_connect(rem_b, "clicked", G_CALLBACK(on_remove_installed), ui);
            gtk_box_pack_end(GTK_BOX(row), rem_b, FALSE, FALSE, 0);

            gtk_box_pack_start(GTK_BOX(ui->installed_box), row, FALSE, FALSE, 0);
        }
        closedir(d);
    }

    if (count == 0) {
        GtkWidget *empty = gtk_label_new("No web apps added yet — click any preset above or add your own site.");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "muted-text");
        gtk_label_set_xalign(GTK_LABEL(empty), 0.0);
        gtk_box_pack_start(GTK_BOX(ui->installed_box), empty, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(ui->installed_box);
}

int main(int argc, char **argv) {
    setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    WebAppsUI ui;
    memset(&ui, 0, sizeof(ui));
    ui.is_dark = detect_dark_mode();

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = ui.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 21px; font-weight: 700; color: #FFFFFF; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #E8EEF8; }\n"
        ".muted-text { font-size: 12px; color: #9AA3B5; }\n"
        ".card-title { font-size: 13px; font-weight: 600; color: #FFFFFF; }\n"
        ".preset-card { background: #242936; border: 1px solid #323846; border-radius: 12px; padding: 10px 12px; }\n"
        ".preset-card:hover { background: #2B3242; border-color: #4CA6FF; }\n"
        ".preset-installed { background: #1E3028; border-color: #32A86C; }\n"
        ".badge-add { font-size: 11px; font-weight: 600; color: #62B5FF; }\n"
        ".custom-box { background: #242936; border: 1px solid #323846; border-radius: 14px; padding: 14px; }\n"
        "entry { background: #1B1E26; color: #FFFFFF; border: 1px solid #394052; border-radius: 9px; padding: 7px 10px; font-size: 13px; }\n"
        "entry:focus { border-color: #4CA6FF; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".pill-btn-sm { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 4px 12px; font-size: 11.5px; font-weight: 600; }\n"
        ".ghost-btn-sm { background: transparent; color: #9AA3B5; border: 1px solid #3A4152; border-radius: 99px; padding: 4px 10px; font-size: 11px; }\n"
        ".inst-row { background: #242936; border: 1px solid #323846; border-radius: 10px; padding: 7px 12px; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 21px; font-weight: 700; color: #111520; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #182030; }\n"
        ".muted-text { font-size: 12px; color: #667085; }\n"
        ".card-title { font-size: 13px; font-weight: 600; color: #141824; }\n"
        ".preset-card { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 12px; padding: 10px 12px; }\n"
        ".preset-card:hover { background: #EEF4FC; border-color: #2B8ADA; }\n"
        ".preset-installed { background: #EDF9F2; border-color: #2E9E63; }\n"
        ".badge-add { font-size: 11px; font-weight: 600; color: #1E79C9; }\n"
        ".custom-box { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 14px; padding: 14px; }\n"
        "entry { background: #FFFFFF; color: #111520; border: 1px solid #D8DEE8; border-radius: 9px; padding: 7px 10px; font-size: 13px; }\n"
        "entry:focus { border-color: #2B8ADA; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".pill-btn-sm { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 4px 12px; font-size: 11.5px; font-weight: 600; }\n"
        ".ghost-btn-sm { background: #FFFFFF; color: #5C667A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 4px 10px; font-size: 11px; }\n"
        ".inst-row { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 10px; padding: 7px 12px; }\n";

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Gleam Web Apps");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 600, 620);
    gtk_window_set_position(GTK_WINDOW(ui.window), GTK_WIN_POS_CENTER);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(root), 20);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    GtkWidget *title = gtk_label_new("Gleam Web Apps");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    GtkWidget *sub = gtk_label_new("Turn any site into a standalone Dock & Spotlight app — 0 MB idle RAM, no Electron bloat");
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
    gtk_box_pack_start(GTK_BOX(root), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), sub, FALSE, FALSE, 0);

    GtkWidget *p_hdr = gtk_label_new("One-Click Popular Apps");
    gtk_style_context_add_class(gtk_widget_get_style_context(p_hdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(p_hdr), 0.0);
    gtk_box_pack_start(GTK_BOX(root), p_hdr, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);

    for (int i = 0; i < NUM_PRESETS; i++) {
        GtkWidget *btn = gtk_button_new();
        gtk_style_context_add_class(gtk_widget_get_style_context(btn), "preset-card");
        g_object_set_data(G_OBJECT(btn), "preset-idx", GINT_TO_POINTER(i));
        g_signal_connect(btn, "clicked", G_CALLBACK(on_preset_clicked), &ui);

        GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        GtkWidget *nm = gtk_label_new(g_presets[i].name);
        gtk_style_context_add_class(gtk_widget_get_style_context(nm), "card-title");
        gtk_label_set_xalign(GTK_LABEL(nm), 0.0);
        GtkWidget *ds = gtk_label_new(g_presets[i].desc);
        gtk_style_context_add_class(gtk_widget_get_style_context(ds), "muted-text");
        gtk_label_set_xalign(GTK_LABEL(ds), 0.0);
        gtk_box_pack_start(GTK_BOX(vb), nm, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(vb), ds, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb), vb, TRUE, TRUE, 0);

        GtkWidget *bdg = gtk_label_new("+ Add");
        gtk_style_context_add_class(gtk_widget_get_style_context(bdg), "badge-add");
        g_object_set_data(G_OBJECT(btn), "badge-lbl", bdg);
        gtk_box_pack_end(GTK_BOX(hb), bdg, FALSE, FALSE, 0);

        gtk_container_add(GTK_CONTAINER(btn), hb);
        gtk_grid_attach(GTK_GRID(grid), btn, i % 2, i / 2, 1, 1);
        ui.preset_btns[i] = btn;
    }
    gtk_box_pack_start(GTK_BOX(root), grid, FALSE, FALSE, 0);

    /* Custom Web App Creator */
    GtkWidget *cbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(cbox), "custom-box");
    GtkWidget *chdr = gtk_label_new("Create Custom Web App");
    gtk_style_context_add_class(gtk_widget_get_style_context(chdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(chdr), 0.0);
    gtk_box_pack_start(GTK_BOX(cbox), chdr, FALSE, FALSE, 0);

    GtkWidget *crow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    ui.name_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui.name_entry), "App Name (e.g. Notion)");
    ui.url_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui.url_entry), "https://notion.so");
    GtkWidget *add_btn = gtk_button_new_with_label("Add App");
    gtk_style_context_add_class(gtk_widget_get_style_context(add_btn), "pill-btn");
    g_signal_connect(add_btn, "clicked", G_CALLBACK(on_custom_add), &ui);
    gtk_box_pack_start(GTK_BOX(crow), ui.name_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(crow), ui.url_entry, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(crow), add_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cbox), crow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), cbox, FALSE, FALSE, 0);

    GtkWidget *ihdr = gtk_label_new("Your Installed Web Apps");
    gtk_style_context_add_class(gtk_widget_get_style_context(ihdr), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(ihdr), 0.0);
    gtk_box_pack_start(GTK_BOX(root), ihdr, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    ui.installed_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_add(GTK_CONTAINER(scroll), ui.installed_box);
    gtk_box_pack_start(GTK_BOX(root), scroll, TRUE, TRUE, 0);

    ui.status_lbl = gtk_label_new("Ready — Web Apps appear immediately in Spotlight (Win key) & Launcher.");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.status_lbl), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(ui.status_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(root), ui.status_lbl, FALSE, FALSE, 0);

    refresh_ui(&ui);
    gtk_widget_show_all(ui.window);
    gtk_main();
    return 0;
}
