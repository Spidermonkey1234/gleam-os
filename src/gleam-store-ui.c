/*
 * gleam-store-ui.c — GleamOS 1.2.3 Native Wayland/XWayland GTK3 App Store
 * Fixes in 1.2.3:
 *   - 100% ASYNC Flathub search & Flatpak installed-app refresh via GSubprocess + GCancellable
 *     (ZERO UI freeze or OS crash when searching — fixes Discord teiaoginshry/SilentStranger/Zyh & Issue #17.6!)
 *   - Sanitizes all external Flathub strings with g_utf8_make_valid() (no Pango crash on truncated UTF-8)
 *   - Exact GHashTable lookup (no SteamLink->Steam false positive!) + deduplicates search results vs CATALOG[]
 *   - Recognizes APT-installed equivalents (VLC, LibreOffice, Firefox, Steam, GIMP, VS Code, etc.)
 *   - Async Install/Open/Remove via GSubprocess argv (zero shell injection/truncation) + auto-refresh on exit
 *   - In-process GDBus dark mode detection (no blocking popen)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gio/gio.h>
#include <gtk/gtk.h>

typedef enum {
    KIND_FLATPAK = 0,
    KIND_WEBAPP  = 1,
    KIND_APT     = 2,
    KIND_COMPAT  = 3
} AppKind;

typedef struct {
    const char *id;
    const char *name;
    const char *tagline;
    const char *category;
    const char *badge;
    const char *icon_name;
    const char *launch_arg;
    const char *apt_bin;   /* optional native binary name if installed via APT */
    AppKind kind;
    bool featured;
} StoreApp;

static const StoreApp CATALOG[] = {
    /* Gaming & Roblox */
    { "org.vinegarhq.Sober", "Sober (Roblox)", "Play Roblox natively on GleamOS with high FPS", "gaming", "GAMING", "applications-games", NULL, NULL, KIND_FLATPAK, true },
    { "com.valvesoftware.Steam", "Steam", "PC gaming store & Proton Windows games", "gaming", "GAMING", "applications-games", NULL, "steam", KIND_FLATPAK, true },
    { "com.usebottles.bottles", "Bottles", "Run Windows .EXE apps & games with Wine/Proton", "gaming", "WINDOWS", "applications-system", NULL, NULL, KIND_FLATPAK, true },
    { "com.heroicgameslauncher.hgl", "Heroic Games", "Epic Games, GOG & Amazon Games launcher", "gaming", "GAMING", "applications-games", NULL, NULL, KIND_FLATPAK, true },
    { "org.prismlauncher.PrismLauncher", "Prism Launcher", "Fast Minecraft launcher with modpacks", "gaming", "GAMING", "applications-games", NULL, NULL, KIND_FLATPAK, false },
    { "net.lutris.Lutris", "Lutris", "Open gaming platform for all PC games", "gaming", "GAMING", "applications-games", NULL, "lutris", KIND_FLATPAK, false },
    { "net.davidotek.pupgui2", "ProtonUp-Qt", "Install GE-Proton for Steam & Heroic", "gaming", "GAMING", "system-software-install", NULL, NULL, KIND_FLATPAK, false },
    { "org.libretro.RetroArch", "RetroArch", "All-in-one retro console emulator", "gaming", "GAMING", "applications-games", NULL, "retroarch", KIND_FLATPAK, false },

    /* Essentials & Media */
    { "com.discordapp.Discord", "Discord", "Native Linux Discord (3x faster than .EXE!)", "apps", "FLATHUB", "internet-chat", NULL, "discord", KIND_FLATPAK, true },
    { "dev.vencord.Vesktop", "Vesktop", "Lightweight Discord client with screen-share audio", "apps", "FLATHUB", "internet-chat", NULL, NULL, KIND_FLATPAK, false },
    { "com.spotify.Client", "Spotify", "Music & podcasts streaming player", "apps", "FLATHUB", "audio-x-generic", NULL, NULL, KIND_FLATPAK, true },
    { "org.videolan.VLC", "VLC Media Player", "Play any video, audio, or stream format", "apps", "FLATHUB", "multimedia-video-player", NULL, "vlc", KIND_FLATPAK, true },
    { "org.onlyoffice.desktopeditors", "ONLYOFFICE", "MS Word, Excel & PowerPoint compatible office suite", "apps", "OFFICE", "x-office-document", NULL, NULL, KIND_FLATPAK, true },
    { "org.libreoffice.LibreOffice", "LibreOffice", "Full open-source Office suite", "apps", "OFFICE", "x-office-document", NULL, "libreoffice", KIND_FLATPAK, false },
    { "com.brave.Browser", "Brave Browser", "Fast, private browser with built-in adblock", "apps", "FLATHUB", "web-browser", NULL, "brave-browser", KIND_FLATPAK, false },
    { "org.mozilla.firefox", "Firefox", "Fast, open-source web browser", "apps", "FLATHUB", "web-browser", NULL, "firefox-esr", KIND_FLATPAK, false },
    { "org.telegram.desktop", "Telegram", "Fast, cloud-synced messaging app", "apps", "FLATHUB", "internet-chat", NULL, NULL, KIND_FLATPAK, false },
    { "md.obsidian.Obsidian", "Obsidian", "Private Markdown knowledge base & notes", "apps", "FLATHUB", "accessories-text-editor", NULL, NULL, KIND_FLATPAK, false },
    { "com.bitwarden.desktop", "Bitwarden", "Open-source password manager", "apps", "FLATHUB", "dialog-password", NULL, NULL, KIND_FLATPAK, false },

    /* Creative & Dev */
    { "com.visualstudio.code", "VS Code", "Visual Studio Code editor by Microsoft", "dev", "FLATHUB", "applications-development", NULL, "code", KIND_FLATPAK, true },
    { "com.obsproject.Studio", "OBS Studio", "Screen recording & live streaming studio", "dev", "FLATHUB", "camera-video", NULL, "obs", KIND_FLATPAK, false },
    { "org.blender.Blender", "Blender", "3D modeling, animation & rendering suite", "dev", "FLATHUB", "applications-graphics", NULL, "blender", KIND_FLATPAK, false },
    { "org.gimp.GIMP", "GIMP", "Pro photo editing & image manipulation", "dev", "FLATHUB", "applications-graphics", NULL, "gimp", KIND_FLATPAK, false },
    { "org.kde.kdenlive", "Kdenlive", "Non-linear video editor for creators", "dev", "FLATHUB", "applications-multimedia", NULL, "kdenlive", KIND_FLATPAK, false },
    { "org.audacityteam.Audacity", "Audacity", "Multi-track audio editor & recorder", "dev", "FLATHUB", "audio-x-generic", NULL, "audacity", KIND_FLATPAK, false },
    { "org.inkscape.Inkscape", "Inkscape", "Vector graphics & SVG design studio", "dev", "FLATHUB", "applications-graphics", NULL, "inkscape", KIND_FLATPAK, false },

    /* AI & Instant Web Apps */
    { "chatgpt", "ChatGPT", "Official OpenAI ChatGPT desktop app", "ai", "WEB APP", "applications-internet", "https://chatgpt.com", NULL, KIND_WEBAPP, true },
    { "claude", "Claude", "Anthropic Claude AI assistant app", "ai", "WEB APP", "applications-internet", "https://claude.ai", NULL, KIND_WEBAPP, true },
    { "whatsapp", "WhatsApp", "WhatsApp standalone desktop app (ultra-light)", "ai", "WEB APP", "mail-message-new", "https://web.whatsapp.com", NULL, KIND_WEBAPP, false },
    { "youtube", "YouTube", "Standalone YouTube desktop app", "ai", "WEB APP", "video-x-generic", "https://www.youtube.com", NULL, KIND_WEBAPP, false },
    { "netflix", "Netflix", "Netflix streaming desktop app", "ai", "WEB APP", "video-x-generic", "https://www.netflix.com", NULL, KIND_WEBAPP, false },

    /* System & Compatibility Layers */
    { "layer-windows", "Windows .EXE / .MSI Layer", "Setup 32-bit + 64-bit Wine & DXVK hardware acceleration", "compat", "SYSTEM", "applications-system", "windows", NULL, KIND_COMPAT, false },
    { "layer-android-gapps", "Android + Google Play Store", "Install Waydroid with Google Play Store & ARM support", "compat", "ANDROID", "phone", "android-gapps", NULL, KIND_COMPAT, false },
    { "layer-android", "Android Lightweight (Vanilla)", "Install Waydroid Android runtime without Google bloat", "compat", "ANDROID", "phone", "android", NULL, KIND_COMPAT, false },
    { "layer-macos", "macOS App Layer (Preview)", "Install Darling open-source macOS/Darwin runtime", "compat", "MACOS", "computer", "macos", NULL, KIND_COMPAT, false },
    { "layer-gpu", "NVIDIA / GPU Driver Manager", "Auto-detect & install optimal NVIDIA / AMD / Intel drivers", "compat", "DRIVERS", "video-display", "gpu", NULL, KIND_COMPAT, false },
    { "layer-vm", "VirtualBox & VM Guest Tools", "Install kernel headers & VirtualBox/QEMU guest additions", "compat", "VM TOOLS", "computer", "vm-tools", NULL, KIND_COMPAT, false },
    { "layer-doctor", "Self-Healing System Doctor", "Auto-fix Chromebook audio, external NTFS drives & Wi-Fi", "compat", "DOCTOR", "utilities-system-monitor", "doctor", NULL, KIND_COMPAT, false },
    { "layer-boot", "Dual-Boot & Windows Sandbox", "Manage Windows reboot-once & .EXE folder sandbox", "compat", "SYSTEM", "drive-harddisk", "boot", NULL, KIND_COMPAT, false },
    { "layer-osk", "On-Screen Touch Keyboard", "Toggle native Wayland touch & accessibility keyboard", "compat", "TOUCH", "input-keyboard", "osk", NULL, KIND_COMPAT, false },
};
static const int CATALOG_N = (int)(sizeof(CATALOG) / sizeof(CATALOG[0]));

#define NAV_COUNT 7

typedef struct {
    GtkWidget *window;
    GtkWidget *search_entry;
    GtkWidget *grid_box;
    GtkWidget *section_title;
    GtkWidget *status_label;
    GtkWidget *nav_btns[NAV_COUNT];
    const char *active_tab;
    bool is_dark;
    GHashTable *installed_flatpaks;
    GHashTable *shown_ids;
    GCancellable *search_cancel;
    GCancellable *list_cancel;
    guint search_gen;
    bool closing;
} StoreState;

typedef struct {
    StoreState *st;
    guint gen;
    char *query;
} SearchCtx;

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

static bool is_flatpak_installed(StoreState *st, const char *id) {
    return st->installed_flatpaks && id && g_hash_table_contains(st->installed_flatpaks, id);
}

static bool is_app_installed(StoreState *st, const StoreApp *app, bool *via_apt) {
    if (via_apt) *via_apt = false;
    if (app->kind == KIND_WEBAPP) {
        const char *home = getenv("HOME");
        if (!home) return false;
        char path[512];
        snprintf(path, sizeof(path), "%s/.local/share/applications/gleam-webapp-%s.desktop", home, app->id);
        return access(path, F_OK) == 0;
    }
    if (app->kind == KIND_FLATPAK) {
        if (is_flatpak_installed(st, app->id)) return true;
        if (app->apt_bin) {
            char *p = g_find_program_in_path(app->apt_bin);
            if (p) {
                g_free(p);
                if (via_apt) *via_apt = true;
                return true;
            }
        }
    }
    return false;
}

static bool ci_contains(const char *hay, const char *needle) {
    if (!needle || !*needle) return true;
    if (!hay) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

static void refresh_installed_async(StoreState *st, bool rebuild_after);
static void rebuild_grid(StoreState *st, const char *query);

static void on_action_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    StoreState *st = (StoreState *)user_data;
    GSubprocess *proc = G_SUBPROCESS(src);
    g_subprocess_wait_finish(proc, res, NULL);
    g_object_unref(proc);
    if (!st->closing) {
        refresh_installed_async(st, true);
    }
}

static void on_action_clicked(GtkButton *btn, gpointer user_data) {
    StoreState *st = (StoreState *)user_data;
    const char *action = (const char *)g_object_get_data(G_OBJECT(btn), "action");
    const char *kind   = (const char *)g_object_get_data(G_OBJECT(btn), "kind");
    const char *id     = (const char *)g_object_get_data(G_OBJECT(btn), "app-id");
    const char *name   = (const char *)g_object_get_data(G_OBJECT(btn), "app-name");
    const char *url    = (const char *)g_object_get_data(G_OBJECT(btn), "app-url");
    const char *aptbin = (const char *)g_object_get_data(G_OBJECT(btn), "apt-bin");
    if (!action || !kind || !id) return;

    /* If app is installed via native APT and user clicked Open, launch the native binary directly */
    if (strcmp(action, "open") == 0 && aptbin && aptbin[0] && !is_flatpak_installed(st, id)) {
        char *argv[] = { (char *)aptbin, NULL };
        g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, NULL, NULL);
        char msg[256];
        snprintf(msg, sizeof(msg), "Launching %s...", name ? name : aptbin);
        gtk_label_set_text(GTK_LABEL(st->status_label), msg);
        return;
    }

    gtk_widget_set_sensitive(GTK_WIDGET(btn), FALSE);

    const char *argv[8];
    int argc = 0;
    argv[argc++] = "/usr/bin/gleam-store";
    argv[argc++] = action;
    argv[argc++] = kind;
    argv[argc++] = id;
    if (strcmp(action, "open") == 0) {
        argv[argc++] = url ? url : "";
        gtk_label_set_text(GTK_LABEL(st->status_label), "Launching app...");
    } else if (strcmp(action, "uninstall") == 0) {
        argv[argc++] = name ? name : id;
        char msg[256];
        snprintf(msg, sizeof(msg), "Removing %s...", name ? name : id);
        gtk_label_set_text(GTK_LABEL(st->status_label), msg);
    } else {
        argv[argc++] = name ? name : id;
        argv[argc++] = url ? url : "";
        char msg[256];
        snprintf(msg, sizeof(msg), "Installing / setting up %s... (check progress window)", name ? name : id);
        gtk_label_set_text(GTK_LABEL(st->status_label), msg);
    }
    argv[argc] = NULL;

    GError *err = NULL;
    GSubprocess *proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &err);
    if (proc) {
        g_subprocess_wait_async(proc, NULL, on_action_done, st);
    } else {
        gtk_widget_set_sensitive(GTK_WIDGET(btn), TRUE);
        if (err) g_error_free(err);
    }
}

static GtkWidget *make_app_card(StoreState *st, const char *id, const char *name,
                                const char *tagline, const char *badge,
                                const char *icon_name, const char *kind_str,
                                const char *url, const char *apt_bin,
                                bool installed, bool via_apt) {
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "app-card");

    GtkWidget *ico = gtk_image_new_from_icon_name(icon_name ? icon_name : "application-x-executable", GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(ico), 40);
    gtk_box_pack_start(GTK_BOX(card), ico, FALSE, FALSE, 2);

    GtkWidget *info = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    char *safe_name = g_utf8_make_valid(name ? name : id, -1);
    char *safe_tag  = g_utf8_make_valid(tagline ? tagline : "", -1);

    GtkWidget *nlbl = gtk_label_new(safe_name);
    gtk_style_context_add_class(gtk_widget_get_style_context(nlbl), "card-title");
    gtk_label_set_xalign(GTK_LABEL(nlbl), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(nlbl), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(top), nlbl, FALSE, FALSE, 0);

    GtkWidget *blbl = gtk_label_new(via_apt ? "SYSTEM" : badge);
    gtk_style_context_add_class(gtk_widget_get_style_context(blbl), "card-badge");
    gtk_box_pack_start(GTK_BOX(top), blbl, FALSE, FALSE, 0);

    GtkWidget *tlbl = gtk_label_new(safe_tag);
    gtk_style_context_add_class(gtk_widget_get_style_context(tlbl), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(tlbl), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(tlbl), PANGO_ELLIPSIZE_END);

    g_free(safe_name);
    g_free(safe_tag);

    gtk_box_pack_start(GTK_BOX(info), top, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(info), tlbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), info, TRUE, TRUE, 0);

    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_valign(btns, GTK_ALIGN_CENTER);

    if (strcmp(kind_str, "compat") == 0) {
        GtkWidget *run_btn = gtk_button_new_with_label("Setup / Open");
        gtk_style_context_add_class(gtk_widget_get_style_context(run_btn), "pill-btn");
        g_object_set_data_full(G_OBJECT(run_btn), "action", g_strdup("install"), g_free);
        g_object_set_data_full(G_OBJECT(run_btn), "kind", g_strdup(kind_str), g_free);
        g_object_set_data_full(G_OBJECT(run_btn), "app-id", g_strdup(id), g_free);
        g_object_set_data_full(G_OBJECT(run_btn), "app-name", g_strdup(name), g_free);
        g_object_set_data_full(G_OBJECT(run_btn), "app-url", g_strdup(url ? url : ""), g_free);
        g_signal_connect(run_btn, "clicked", G_CALLBACK(on_action_clicked), st);
        gtk_box_pack_start(GTK_BOX(btns), run_btn, FALSE, FALSE, 0);
    } else if (installed) {
        GtkWidget *open_btn = gtk_button_new_with_label("Open");
        gtk_style_context_add_class(gtk_widget_get_style_context(open_btn), "pill-btn-open");
        g_object_set_data_full(G_OBJECT(open_btn), "action", g_strdup("open"), g_free);
        g_object_set_data_full(G_OBJECT(open_btn), "kind", g_strdup(kind_str), g_free);
        g_object_set_data_full(G_OBJECT(open_btn), "app-id", g_strdup(id), g_free);
        g_object_set_data_full(G_OBJECT(open_btn), "app-name", g_strdup(name), g_free);
        g_object_set_data_full(G_OBJECT(open_btn), "app-url", g_strdup(url ? url : ""), g_free);
        if (apt_bin) g_object_set_data_full(G_OBJECT(open_btn), "apt-bin", g_strdup(apt_bin), g_free);
        g_signal_connect(open_btn, "clicked", G_CALLBACK(on_action_clicked), st);
        gtk_box_pack_start(GTK_BOX(btns), open_btn, FALSE, FALSE, 0);

        if (!via_apt) {
            GtkWidget *rm_btn = gtk_button_new_with_label("Remove");
            gtk_style_context_add_class(gtk_widget_get_style_context(rm_btn), "ghost-btn-sm");
            g_object_set_data_full(G_OBJECT(rm_btn), "action", g_strdup("uninstall"), g_free);
            g_object_set_data_full(G_OBJECT(rm_btn), "kind", g_strdup(kind_str), g_free);
            g_object_set_data_full(G_OBJECT(rm_btn), "app-id", g_strdup(id), g_free);
            g_object_set_data_full(G_OBJECT(rm_btn), "app-name", g_strdup(name), g_free);
            g_object_set_data_full(G_OBJECT(rm_btn), "app-url", g_strdup(url ? url : ""), g_free);
            g_signal_connect(rm_btn, "clicked", G_CALLBACK(on_action_clicked), st);
            gtk_box_pack_start(GTK_BOX(btns), rm_btn, FALSE, FALSE, 0);
        }
    } else {
        GtkWidget *inst_btn = gtk_button_new_with_label("Install");
        gtk_style_context_add_class(gtk_widget_get_style_context(inst_btn), "pill-btn");
        g_object_set_data_full(G_OBJECT(inst_btn), "action", g_strdup("install"), g_free);
        g_object_set_data_full(G_OBJECT(inst_btn), "kind", g_strdup(kind_str), g_free);
        g_object_set_data_full(G_OBJECT(inst_btn), "app-id", g_strdup(id), g_free);
        g_object_set_data_full(G_OBJECT(inst_btn), "app-name", g_strdup(name), g_free);
        g_object_set_data_full(G_OBJECT(inst_btn), "app-url", g_strdup(url ? url : ""), g_free);
        g_signal_connect(inst_btn, "clicked", G_CALLBACK(on_action_clicked), st);
        gtk_box_pack_start(GTK_BOX(btns), inst_btn, FALSE, FALSE, 0);
    }

    gtk_box_pack_end(GTK_BOX(card), btns, FALSE, FALSE, 0);
    return card;
}

static void on_flathub_search_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    SearchCtx *ctx = (SearchCtx *)user_data;
    StoreState *st = ctx->st;
    GSubprocess *proc = G_SUBPROCESS(src);
    char *stdout_buf = NULL;
    GError *err = NULL;

    gboolean ok = g_subprocess_communicate_utf8_finish(proc, res, &stdout_buf, NULL, &err);
    g_object_unref(proc);

    if (st->closing || ctx->gen != st->search_gen) {
        if (err) g_error_free(err);
        g_free(stdout_buf);
        g_free(ctx->query);
        g_free(ctx);
        return;
    }

    int added = 0;
    if (ok && stdout_buf && *stdout_buf) {
        char **lines = g_strsplit(stdout_buf, "\n", -1);
        for (int i = 0; lines[i] != NULL && added < 18; i++) {
            char *line = lines[i];
            g_strstrip(line);
            if (!*line || strstr(line, "No matches")) continue;

            char *t1 = strchr(line, '\t');
            if (!t1) continue;
            *t1 = '\0';
            char *desc = t1 + 1;
            char *t2 = strchr(desc, '\t');
            if (!t2) continue;
            *t2 = '\0';
            char *appid = t2 + 1;
            if (!*appid) continue;

            /* Deduplicate against curated cards already displayed */
            if (g_hash_table_contains(st->shown_ids, appid)) continue;
            g_hash_table_add(st->shown_ids, g_strdup(appid));

            bool inst = is_flatpak_installed(st, appid);
            GtkWidget *card = make_app_card(st, appid, line, desc, "FLATHUB",
                                            "system-software-install", "flatpak", NULL, NULL, inst, false);
            gtk_box_pack_start(GTK_BOX(st->grid_box), card, FALSE, FALSE, 0);
            added++;
        }
        g_strfreev(lines);
        gtk_widget_show_all(st->grid_box);
    }

    if (g_hash_table_size(st->shown_ids) == 0) {
        GtkWidget *empty = gtk_label_new("No matching apps found on Flathub.");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "muted-text");
        gtk_label_set_xalign(GTK_LABEL(empty), 0.0);
        gtk_box_pack_start(GTK_BOX(st->grid_box), empty, FALSE, FALSE, 12);
        gtk_widget_show_all(st->grid_box);
    }

    if (err && !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        gtk_label_set_text(GTK_LABEL(st->status_label), "Flathub search offline — showing local curated catalog.");
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "Search complete — %u result(s) for \"%s\"",
                 g_hash_table_size(st->shown_ids), ctx->query);
        gtk_label_set_text(GTK_LABEL(st->status_label), msg);
    }
    if (err) g_error_free(err);
    g_free(stdout_buf);
    g_free(ctx->query);
    g_free(ctx);
}

static void start_async_flathub_search(StoreState *st, const char *query) {
    if (st->search_cancel) {
        g_cancellable_cancel(st->search_cancel);
        g_object_unref(st->search_cancel);
    }
    st->search_cancel = g_cancellable_new();
    st->search_gen++;

    const char *argv[] = {
        "flatpak", "search", "--columns=name,description,application", query, NULL
    };
    GError *err = NULL;
    GSubprocess *proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &err);
    if (!proc) {
        if (err) g_error_free(err);
        return;
    }

    gtk_label_set_text(GTK_LABEL(st->status_label), "Searching Flathub in background...");
    SearchCtx *ctx = g_new0(SearchCtx, 1);
    ctx->st = st;
    ctx->gen = st->search_gen;
    ctx->query = g_strdup(query);
    g_subprocess_communicate_utf8_async(proc, NULL, st->search_cancel, on_flathub_search_done, ctx);
}

static void rebuild_grid(StoreState *st, const char *query) {
    if (st->search_cancel) {
        g_cancellable_cancel(st->search_cancel);
        g_object_unref(st->search_cancel);
        st->search_cancel = NULL;
    }
    st->search_gen++;

    GList *children = gtk_container_get_children(GTK_CONTAINER(st->grid_box));
    for (GList *l = children; l != NULL; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);

    g_hash_table_remove_all(st->shown_ids);

    bool searching = (query && strlen(query) >= 2);
    int shown = 0;

    if (searching) {
        char hdr[160];
        snprintf(hdr, sizeof(hdr), "Search Results for \"%s\"", query);
        gtk_label_set_text(GTK_LABEL(st->section_title), hdr);
    } else if (strcmp(st->active_tab, "discover") == 0) {
        gtk_label_set_text(GTK_LABEL(st->section_title), "Discover — Top Picks for GleamOS");
    } else if (strcmp(st->active_tab, "apps") == 0) {
        gtk_label_set_text(GTK_LABEL(st->section_title), "Essential Apps, Office & Media");
    } else if (strcmp(st->active_tab, "gaming") == 0) {
        gtk_label_set_text(GTK_LABEL(st->section_title), "PC Gaming, Roblox & Windows Apps");
    } else if (strcmp(st->active_tab, "dev") == 0) {
        gtk_label_set_text(GTK_LABEL(st->section_title), "Creative & Developer Tools");
    } else if (strcmp(st->active_tab, "ai") == 0) {
        gtk_label_set_text(GTK_LABEL(st->section_title), "AI & Instant Web Apps");
    } else if (strcmp(st->active_tab, "compat") == 0) {
        gtk_label_set_text(GTK_LABEL(st->section_title), "System, Drivers & Compatibility Layers");
    } else if (strcmp(st->active_tab, "installed") == 0) {
        gtk_label_set_text(GTK_LABEL(st->section_title), "Installed Apps");
    }

    for (int i = 0; i < CATALOG_N; i++) {
        const StoreApp *a = &CATALOG[i];
        bool via_apt = false;
        bool inst = is_app_installed(st, a, &via_apt);

        if (searching) {
            if (!ci_contains(a->name, query) && !ci_contains(a->tagline, query) && !ci_contains(a->id, query))
                continue;
        } else if (strcmp(st->active_tab, "discover") == 0) {
            if (!a->featured) continue;
        } else if (strcmp(st->active_tab, "installed") == 0) {
            if (!inst) continue;
        } else {
            if (strcmp(a->category, st->active_tab) != 0) continue;
        }

        const char *kstr = (a->kind == KIND_WEBAPP) ? "webapp"
                         : (a->kind == KIND_APT ? "apt"
                         : (a->kind == KIND_COMPAT ? "compat" : "flatpak"));
        GtkWidget *card = make_app_card(st, a->id, a->name, a->tagline, a->badge,
                                        a->icon_name, kstr, a->launch_arg, a->apt_bin, inst, via_apt);
        gtk_box_pack_start(GTK_BOX(st->grid_box), card, FALSE, FALSE, 0);
        g_hash_table_add(st->shown_ids, g_strdup(a->id));
        shown++;
    }

    if (searching) {
        start_async_flathub_search(st, query);
    } else if (shown == 0) {
        GtkWidget *empty = gtk_label_new(strcmp(st->active_tab, "installed") == 0
            ? "No Store apps installed yet — pick any app from Discover to install in one click!"
            : "Type 2+ letters above and press Enter to search all 2,800+ Flathub apps.");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "muted-text");
        gtk_label_set_xalign(GTK_LABEL(empty), 0.0);
        gtk_box_pack_start(GTK_BOX(st->grid_box), empty, FALSE, FALSE, 12);
    }

    gtk_widget_show_all(st->grid_box);
}

typedef struct {
    StoreState *st;
    bool rebuild;
} ListCtx;

static void on_flatpak_list_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    ListCtx *ctx = (ListCtx *)user_data;
    StoreState *st = ctx->st;
    GSubprocess *proc = G_SUBPROCESS(src);
    char *out = NULL;
    GError *err = NULL;

    gboolean ok = g_subprocess_communicate_utf8_finish(proc, res, &out, NULL, &err);
    g_object_unref(proc);

    if (!st->closing && ok && out) {
        g_hash_table_remove_all(st->installed_flatpaks);
        char **lines = g_strsplit(out, "\n", -1);
        for (int i = 0; lines[i] != NULL; i++) {
            g_strstrip(lines[i]);
            if (*lines[i]) g_hash_table_add(st->installed_flatpaks, g_strdup(lines[i]));
        }
        g_strfreev(lines);
        if (ctx->rebuild) {
            rebuild_grid(st, gtk_entry_get_text(GTK_ENTRY(st->search_entry)));
        }
    }
    if (err) g_error_free(err);
    g_free(out);
    g_free(ctx);
}

static void refresh_installed_async(StoreState *st, bool rebuild_after) {
    if (st->list_cancel) {
        g_cancellable_cancel(st->list_cancel);
        g_object_unref(st->list_cancel);
    }
    st->list_cancel = g_cancellable_new();
    const char *argv[] = { "flatpak", "list", "--app", "--columns=application", NULL };
    GSubprocess *proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
    if (!proc) return;
    ListCtx *ctx = g_new0(ListCtx, 1);
    ctx->st = st;
    ctx->rebuild = rebuild_after;
    g_subprocess_communicate_utf8_async(proc, NULL, st->list_cancel, on_flatpak_list_done, ctx);
}

static void on_nav_clicked(GtkButton *btn, gpointer user_data) {
    StoreState *st = (StoreState *)user_data;
    const char *tab = (const char *)g_object_get_data(G_OBJECT(btn), "tab-id");
    if (!tab) return;
    st->active_tab = tab;
    gtk_entry_set_text(GTK_ENTRY(st->search_entry), "");

    for (int i = 0; i < NAV_COUNT; i++) {
        GtkStyleContext *ctx = gtk_widget_get_style_context(st->nav_btns[i]);
        if (st->nav_btns[i] == GTK_WIDGET(btn))
            gtk_style_context_add_class(ctx, "nav-active");
        else
            gtk_style_context_remove_class(ctx, "nav-active");
    }
    rebuild_grid(st, "");
    refresh_installed_async(st, false);
}

static void on_search_activate(GtkEntry *entry, gpointer user_data) {
    StoreState *st = (StoreState *)user_data;
    rebuild_grid(st, gtk_entry_get_text(entry));
}

static void on_refresh_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    StoreState *st = (StoreState *)user_data;
    gtk_label_set_text(GTK_LABEL(st->status_label), "Refreshing installed apps...");
    refresh_installed_async(st, true);
}

static void on_destroy(GtkWidget *w, gpointer d) {
    (void)w;
    StoreState *st = (StoreState *)d;
    st->closing = true;
    if (st->search_cancel) g_cancellable_cancel(st->search_cancel);
    if (st->list_cancel) g_cancellable_cancel(st->list_cancel);
    gtk_main_quit();
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);

    StoreState st;
    memset(&st, 0, sizeof(st));
    st.is_dark = detect_dark_mode();
    st.active_tab = "discover";
    st.installed_flatpaks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    st.shown_ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = st.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border-bottom: 1px solid #2A2F3D; box-shadow: none; padding: 6px 14px; }\n"
        ".sidebar { background: #151820; border-right: 1px solid #262B38; padding: 14px 10px; }\n"
        ".store-brand { font-size: 17px; font-weight: 700; color: #FFFFFF; padding: 4px 10px 12px 10px; }\n"
        ".nav-btn { background: transparent; color: #BAC4D6; border: none; border-radius: 10px; padding: 9px 12px; font-size: 13px; font-weight: 500; }\n"
        ".nav-btn:hover { background: #232836; color: #FFFFFF; }\n"
        ".nav-active { background: #2B8ADA; color: #FFFFFF; font-weight: 600; }\n"
        ".section-title { font-size: 19px; font-weight: 700; color: #FFFFFF; }\n"
        ".muted-text { font-size: 12px; color: #9AA3B5; }\n"
        ".search-box { background: #252A36; color: #FFFFFF; border: 1px solid #353C4D; border-radius: 99px; padding: 6px 14px; min-width: 300px; }\n"
        ".app-card { background: #232834; border: 1px solid #303747; border-radius: 14px; padding: 12px 14px; }\n"
        ".app-card:hover { background: #292F3E; border-color: #4698E8; }\n"
        ".card-title { font-size: 14px; font-weight: 700; color: #FFFFFF; }\n"
        ".card-badge { font-size: 9.5px; font-weight: 700; padding: 2px 7px; border-radius: 99px; background: #1D3B5E; color: #8AC8FF; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 6px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".pill-btn-open { background: #248F59; color: #FFFFFF; border: none; border-radius: 99px; padding: 6px 16px; font-size: 12.5px; font-weight: 600; }\n"
        ".ghost-btn-sm { background: transparent; color: #A6B0C4; border: 1px solid #3A4254; border-radius: 99px; padding: 5px 12px; font-size: 11.5px; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border-bottom: 1px solid #EAEEF4; box-shadow: none; padding: 6px 14px; }\n"
        ".sidebar { background: #F6F8FB; border-right: 1px solid #E6EAF0; padding: 14px 10px; }\n"
        ".store-brand { font-size: 17px; font-weight: 700; color: #111520; padding: 4px 10px 12px 10px; }\n"
        ".nav-btn { background: transparent; color: #3C4659; border: none; border-radius: 10px; padding: 9px 12px; font-size: 13px; font-weight: 500; }\n"
        ".nav-btn:hover { background: #E9EEF6; color: #111520; }\n"
        ".nav-active { background: #2B8ADA; color: #FFFFFF; font-weight: 600; }\n"
        ".section-title { font-size: 19px; font-weight: 700; color: #111520; }\n"
        ".muted-text { font-size: 12px; color: #667085; }\n"
        ".search-box { background: #F2F5FA; color: #161A24; border: 1px solid #DCE2EC; border-radius: 99px; padding: 6px 14px; min-width: 300px; }\n"
        ".app-card { background: #F8FAFD; border: 1px solid #E5E9F0; border-radius: 14px; padding: 12px 14px; }\n"
        ".app-card:hover { background: #F0F5FC; border-color: #2B8ADA; }\n"
        ".card-title { font-size: 14px; font-weight: 700; color: #121622; }\n"
        ".card-badge { font-size: 9.5px; font-weight: 700; padding: 2px 7px; border-radius: 99px; background: #DCEEFF; color: #1565B5; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 6px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".pill-btn-open { background: #1F9D55; color: #FFFFFF; border: none; border-radius: 99px; padding: 6px 16px; font-size: 12.5px; font-weight: 600; }\n"
        ".ghost-btn-sm { background: #FFFFFF; color: #5C667A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 5px 12px; font-size: 11.5px; }\n";

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    st.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(st.window), "Gleam Store");
    gtk_window_set_default_size(GTK_WINDOW(st.window), 920, 640);
    g_signal_connect(st.window, "destroy", G_CALLBACK(on_destroy), &st);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(hbar), "");

    st.search_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(st.search_entry), "Search 2,800+ Flathub apps (press Enter)...");
    gtk_style_context_add_class(gtk_widget_get_style_context(st.search_entry), "search-box");
    g_signal_connect(st.search_entry, "activate", G_CALLBACK(on_search_activate), &st);
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(hbar), st.search_entry);

    GtkWidget *ref_btn = gtk_button_new_with_label("Refresh");
    gtk_style_context_add_class(gtk_widget_get_style_context(ref_btn), "ghost-btn-sm");
    g_signal_connect(ref_btn, "clicked", G_CALLBACK(on_refresh_clicked), &st);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hbar), ref_btn);

    gtk_window_set_titlebar(GTK_WINDOW(st.window), hbar);

    GtkWidget *main_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_container_add(GTK_CONTAINER(st.window), main_box);

    GtkWidget *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_size_request(side, 195, -1);
    gtk_style_context_add_class(gtk_widget_get_style_context(side), "sidebar");

    GtkWidget *brand = gtk_label_new("Gleam Store");
    gtk_style_context_add_class(gtk_widget_get_style_context(brand), "store-brand");
    gtk_label_set_xalign(GTK_LABEL(brand), 0.0);
    gtk_box_pack_start(GTK_BOX(side), brand, FALSE, FALSE, 0);

    const char *nav_labels[NAV_COUNT] = {
        "Discover", "Apps & Media", "Gaming & Roblox", "Creative & Dev",
        "AI & Web Apps", "System & Layers", "Installed"
    };
    const char *nav_ids[NAV_COUNT] = {
        "discover", "apps", "gaming", "dev", "ai", "compat", "installed"
    };
    for (int i = 0; i < NAV_COUNT; i++) {
        GtkWidget *b = gtk_button_new_with_label(nav_labels[i]);
        gtk_widget_set_halign(gtk_bin_get_child(GTK_BIN(b)), GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "nav-btn");
        if (i == 0) gtk_style_context_add_class(gtk_widget_get_style_context(b), "nav-active");
        g_object_set_data(G_OBJECT(b), "tab-id", (gpointer)nav_ids[i]);
        g_signal_connect(b, "clicked", G_CALLBACK(on_nav_clicked), &st);
        gtk_box_pack_start(GTK_BOX(side), b, FALSE, FALSE, 0);
        st.nav_btns[i] = b;
    }
    gtk_box_pack_start(GTK_BOX(main_box), side, FALSE, FALSE, 0);

    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(content), 18);

    st.section_title = gtk_label_new("Discover — Top Picks for GleamOS");
    gtk_style_context_add_class(gtk_widget_get_style_context(st.section_title), "section-title");
    gtk_label_set_xalign(GTK_LABEL(st.section_title), 0.0);
    gtk_box_pack_start(GTK_BOX(content), st.section_title, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    st.grid_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 9);
    gtk_container_add(GTK_CONTAINER(scroll), st.grid_box);
    gtk_box_pack_start(GTK_BOX(content), scroll, TRUE, TRUE, 0);

    st.status_label = gtk_label_new("Native Gleam Store  •  Async Flathub Search, Web Apps & Compat Layers");
    gtk_style_context_add_class(gtk_widget_get_style_context(st.status_label), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(st.status_label), 0.0);
    gtk_box_pack_start(GTK_BOX(content), st.status_label, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(main_box), content, TRUE, TRUE, 0);

    rebuild_grid(&st, "");
    refresh_installed_async(&st, true);
    gtk_widget_show_all(st.window);
    gtk_main();

    if (st.search_cancel) g_object_unref(st.search_cancel);
    if (st.list_cancel) g_object_unref(st.list_cancel);
    g_hash_table_destroy(st.installed_flatpaks);
    g_hash_table_destroy(st.shown_ids);
    return 0;
}
