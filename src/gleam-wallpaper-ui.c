/*
 * gleam-wallpaper-ui.c — GleamOS 1.2.3 Flagship 4K Static & Live Video Wallpaper Studio
 * Fixes in 1.2.3:
 *   - Fixes ABI UB on GtkSwitch::state-set (gboolean return FALSE instead of void!)
 *   - Adds "Pause on Battery" toggle (Issue #18.1 — paired with automatic fullscreen/occlusion pause!)
 *   - Replaces blocking system("cp -f") with async g_file_copy_async() + realpath same-file check + strict video filter
 *   - Stopping/switching away cleanly when user deletes the currently active custom video
 *   - Frees all ThumbData + GdkPixbuf allocations on widget destroy (fixes ~10 MB leak)
 *   - Removes forced GDK_BACKEND=wayland, queries Cutefish Appearance via GDBus, uses g_spawn_async
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cairo.h>
#include <gio/gio.h>
#include <gtk/gtk.h>

#define WP_DIR "/usr/share/backgrounds/cutefishos"
#define THUMB_DIR "/usr/share/gleam/thumbs"
#define WP_LIGHT_STATIC WP_DIR "/gleam-light.png"
#define WP_DARK_STATIC  WP_DIR "/gleam-dark.png"
#define WP_LIGHT_VIDEO  WP_DIR "/gleam-light-live.mp4"
#define WP_DARK_VIDEO   WP_DIR "/gleam-dark-live.mp4"
#define MAX_PRESETS 64

typedef struct {
    char id[96];
    char title[96];
    char badge[24];
    char media_path[512];
    char thumb_path[512];
    bool is_live;
} WpPreset;

typedef struct {
    GtkWidget *window;
    GtkWidget *status_label;
    GtkWidget *auto_switch;
    GtkWidget *batt_switch;
    GtkWidget *custom_box;
    WpPreset presets[MAX_PRESETS];
    GtkWidget *cards[MAX_PRESETS];
    int num_presets;
    bool is_dark;
    bool auto_sync;
    bool pause_on_battery;
    bool closing;
    char mode[32];
    char preset[64];
    char video[1024];
    char static_path[1024];
} UIState;

typedef struct {
    GdkPixbuf *pixbuf;
    bool is_live;
} ThumbData;

static void free_thumb_data(gpointer ptr, GClosure *closure) {
    (void)closure;
    ThumbData *td = (ThumbData *)ptr;
    if (!td) return;
    if (td->pixbuf) g_object_unref(td->pixbuf);
    g_free(td);
}

static void detect_cutefish_state(bool *is_dark_out, char *wp_out, size_t wp_sz) {
    *is_dark_out = false;
    if (wp_out) wp_out[0] = '\0';
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return;
    GVariant *res = g_dbus_connection_call_sync(
        bus, "org.cutefish.Services", "/org/cutefish/Services/Appearance",
        "org.freedesktop.DBus.Properties", "GetAll",
        g_variant_new("(s)", "org.cutefish.Services.Appearance"),
        G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 300, NULL, NULL);
    if (res) {
        GVariant *d = g_variant_get_child_value(res, 0);
        GVariant *v = g_variant_lookup_value(d, "isDarkMode", G_VARIANT_TYPE_BOOLEAN);
        if (v) { *is_dark_out = g_variant_get_boolean(v); g_variant_unref(v); }
        if (wp_out) {
            v = g_variant_lookup_value(d, "wallpaper", G_VARIANT_TYPE_STRING);
            if (v) {
                const char *s = g_variant_get_string(v, NULL);
                if (s && *s) snprintf(wp_out, wp_sz, "%s", s);
                g_variant_unref(v);
            }
        }
        g_variant_unref(d);
        g_variant_unref(res);
    }
    g_object_unref(bus);
}

static void pretty_name_from_file(const char *fname, char *out, size_t sz) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s", fname);
    char *dot = strrchr(tmp, '.');
    if (dot) *dot = '\0';
    const char *s = tmp;
    if (strncmp(s, "gleam-", 6) == 0) s += 6;
    if (strcmp(s, "light") == 0) { snprintf(out, sz, "Gleam Light"); return; }
    if (strcmp(s, "dark") == 0) { snprintf(out, sz, "Gleam Dark"); return; }
    if (strcmp(s, "aurora") == 0) { snprintf(out, sz, "Aurora Fjord"); return; }
    if (strcmp(s, "aurora-village") == 0) { snprintf(out, sz, "Aurora Lofoten"); return; }
    if (strcmp(s, "patagonia-mirror") == 0) { snprintf(out, sz, "Patagonia Mirror"); return; }
    if (strcmp(s, "alpine-valley") == 0) { snprintf(out, sz, "Alpine Valley"); return; }
    if (strcmp(s, "alpine-lake") == 0) { snprintf(out, sz, "Dolomite Lake"); return; }
    if (strcmp(s, "autumn-crags") == 0) { snprintf(out, sz, "Autumn Dolomites"); return; }
    if (strcmp(s, "coastal-cove") == 0) { snprintf(out, sz, "Misty Coastal Cove"); return; }
    if (strcmp(s, "desert-dunes") == 0) { snprintf(out, sz, "Mojave Dunes"); return; }
    if (strcmp(s, "peach-silk") == 0) { snprintf(out, sz, "Peach Copper Silk"); return; }
    if (strcmp(s, "sunlit-forest") == 0) { snprintf(out, sz, "Sunlit Pine Forest"); return; }
    if (strcmp(s, "meadow-sunrise") == 0) { snprintf(out, sz, "Alpine Meadow Dawn"); return; }
    if (strcmp(s, "fuji-dawn") == 0) { snprintf(out, sz, "Mount Fuji Dawn"); return; }
    if (strcmp(s, "sapphire-glass") == 0) { snprintf(out, sz, "Sapphire Glass"); return; }
    if (strcmp(s, "arctic-glass") == 0) { snprintf(out, sz, "Arctic Glass"); return; }
    if (strcmp(s, "obsidian-waves") == 0) { snprintf(out, sz, "Obsidian Waves"); return; }
    if (strcmp(s, "pastel-silk") == 0) { snprintf(out, sz, "Pearl Pastel Silk"); return; }
    if (strcmp(s, "aurora-mesh") == 0) { snprintf(out, sz, "Aurora Glass Mesh"); return; }

    size_t j = 0;
    bool cap = true;
    for (size_t i = 0; s[i] && j + 1 < sz; i++) {
        if (s[i] == '-' || s[i] == '_') {
            out[j++] = ' ';
            cap = true;
        } else {
            out[j++] = cap ? (char)toupper((unsigned char)s[i]) : s[i];
            cap = false;
        }
    }
    out[j] = '\0';
}

static bool has_image_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 ||
           strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".webp") == 0;
}

static bool has_video_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".mp4") == 0 || strcasecmp(dot, ".webm") == 0 ||
           strcasecmp(dot, ".mkv") == 0 || strcasecmp(dot, ".mov") == 0 ||
           strcasecmp(dot, ".m4v") == 0 || strcasecmp(dot, ".avi") == 0;
}

static bool preset_exists(UIState *st, const char *media_path) {
    for (int i = 0; i < st->num_presets; i++) {
        if (strcmp(st->presets[i].media_path, media_path) == 0) return true;
    }
    return false;
}

static void add_preset(UIState *st, const char *id, const char *title, const char *badge,
                       const char *media, const char *thumb, bool is_live) {
    if (st->num_presets >= MAX_PRESETS) return;
    if (access(media, R_OK) != 0) return;
    if (preset_exists(st, media)) return;
    WpPreset *p = &st->presets[st->num_presets++];
    snprintf(p->id, sizeof(p->id), "%s", id);
    snprintf(p->title, sizeof(p->title), "%s", title);
    snprintf(p->badge, sizeof(p->badge), "%s", badge);
    snprintf(p->media_path, sizeof(p->media_path), "%s", media);
    snprintf(p->thumb_path, sizeof(p->thumb_path), "%s", thumb);
    p->is_live = is_live;
}

static int cmp_strptr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void discover_presets(UIState *st) {
    st->num_presets = 0;
    add_preset(st, "video-light",      "Gleam Light",       "4K LIVE",   WP_LIGHT_VIDEO,                       "/usr/share/gleam/gleam-light-thumb.png",        true);
    add_preset(st, "video-dark",       "Gleam Dark",        "4K LIVE",   WP_DARK_VIDEO,                        "/usr/share/gleam/gleam-dark-thumb.png",         true);
    add_preset(st, "static-aurora",    "Aurora Fjord",      "4K STATIC", WP_DIR "/gleam-aurora.jpg",           THUMB_DIR "/gleam-aurora.jpg",                   false);
    add_preset(st, "static-patagonia", "Patagonia Mirror",  "4K STATIC", WP_DIR "/gleam-patagonia-mirror.jpg", THUMB_DIR "/gleam-patagonia-mirror.jpg",         false);
    add_preset(st, "static-aurvil",    "Aurora Lofoten",    "4K STATIC", WP_DIR "/gleam-aurora-village.jpg",   THUMB_DIR "/gleam-aurora-village.jpg",           false);
    add_preset(st, "static-alpval",    "Alpine Valley",     "4K STATIC", WP_DIR "/gleam-alpine-valley.jpg",    THUMB_DIR "/gleam-alpine-valley.jpg",            false);
    add_preset(st, "static-light",     "Gleam Light",       "4K STATIC", WP_LIGHT_STATIC,                      "/usr/share/gleam/gleam-light-thumb.png",        false);
    add_preset(st, "static-dark",      "Gleam Dark",        "4K STATIC", WP_DARK_STATIC,                       "/usr/share/gleam/gleam-dark-thumb.png",         false);
    add_preset(st, "static-dunes",     "Mojave Dunes",      "4K STATIC", WP_DIR "/gleam-desert-dunes.jpg",     THUMB_DIR "/gleam-desert-dunes.jpg",             false);
    add_preset(st, "static-autumn",    "Autumn Dolomites",  "4K STATIC", WP_DIR "/gleam-autumn-crags.jpg",     THUMB_DIR "/gleam-autumn-crags.jpg",             false);
    add_preset(st, "static-cove",      "Misty Coastal Cove","4K STATIC", WP_DIR "/gleam-coastal-cove.jpg",     THUMB_DIR "/gleam-coastal-cove.jpg",             false);
    add_preset(st, "static-peach",     "Peach Copper Silk", "4K STATIC", WP_DIR "/gleam-peach-silk.jpg",       THUMB_DIR "/gleam-peach-silk.jpg",               false);

    DIR *d = opendir(WP_DIR);
    if (!d) return;
    char *names[128];
    int ncount = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && ncount < 128) {
        if (ent->d_name[0] == '.') continue;
        if (strncmp(ent->d_name, "00-gleam-live-video", 19) == 0) continue;
        if (!has_image_ext(ent->d_name)) continue;
        names[ncount++] = strdup(ent->d_name);
    }
    closedir(d);
    qsort(names, (size_t)ncount, sizeof(char *), cmp_strptr);

    for (int i = 0; i < ncount; i++) {
        char full[512], thumb[512], title[96], id[96], stem[96];
        snprintf(full, sizeof(full), "%s/%s", WP_DIR, names[i]);
        snprintf(stem, sizeof(stem), "%s", names[i]);
        char *dot = strrchr(stem, '.');
        if (dot) *dot = '\0';
        snprintf(thumb, sizeof(thumb), "%s/%s.jpg", THUMB_DIR, stem);
        pretty_name_from_file(names[i], title, sizeof(title));
        snprintf(id, sizeof(id), "static-%.80s", stem);
        add_preset(st, id, title, "4K STATIC", full, thumb, false);
        free(names[i]);
    }
}

static void load_config(UIState *st, const char *live_wp) {
    strcpy(st->mode, "static");
    strcpy(st->preset, st->is_dark ? "dark" : "light");
    st->auto_sync = true;
    st->pause_on_battery = false;
    st->video[0] = '\0';
    snprintf(st->static_path, sizeof(st->static_path), "%s",
             (live_wp && live_wp[0]) ? live_wp : (st->is_dark ? WP_DARK_STATIC : WP_LIGHT_STATIC));

    const char *home = getenv("HOME");
    if (!home) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/gleam/wallpaper.conf", home);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (strncmp(line, "mode=", 5) == 0) snprintf(st->mode, sizeof(st->mode), "%.31s", line + 5);
        else if (strncmp(line, "preset=", 7) == 0) snprintf(st->preset, sizeof(st->preset), "%.63s", line + 7);
        else if (strncmp(line, "auto_sync=", 10) == 0) st->auto_sync = (strcmp(line + 10, "1") == 0 || strcmp(line + 10, "true") == 0);
        else if (strncmp(line, "pause_on_battery=", 17) == 0) st->pause_on_battery = (strcmp(line + 17, "1") == 0 || strcmp(line + 17, "true") == 0);
        else if (strncmp(line, "video=", 6) == 0) snprintf(st->video, sizeof(st->video), "%.1023s", line + 6);
        else if (strncmp(line, "static=", 7) == 0 && !(live_wp && live_wp[0])) snprintf(st->static_path, sizeof(st->static_path), "%.1023s", line + 7);
    }
    fclose(f);
}

static void refresh_card_selection(UIState *st) {
    for (int i = 0; i < st->num_presets; i++) {
        if (!st->cards[i]) continue;
        bool active = false;
        if (strcmp(st->mode, "video") == 0 && st->presets[i].is_live) {
            active = (strcmp(st->video, st->presets[i].media_path) == 0);
        } else if (strcmp(st->mode, "static") == 0 && !st->presets[i].is_live) {
            active = (strcmp(st->static_path, st->presets[i].media_path) == 0);
        }
        GtkStyleContext *ctx = gtk_widget_get_style_context(st->cards[i]);
        if (active) gtk_style_context_add_class(ctx, "preset-active");
        else gtk_style_context_remove_class(ctx, "preset-active");
    }
}

static void update_status(UIState *st) {
    char msg[256];
    if (strcmp(st->mode, "video") == 0) {
        const char *base = strrchr(st->video, '/');
        base = base ? base + 1 : st->video;
        snprintf(msg, sizeof(msg), "Live Video: %.60s  •  Multi-Monitor • Auto-Pauses When Covered", base[0] ? base : "gleam-live");
    } else {
        const char *base = strrchr(st->static_path, '/');
        base = base ? base + 1 : st->static_path;
        snprintf(msg, sizeof(msg), "Static 4K: %.60s  •  0 MB Background", base[0] ? base : "gleam-light");
    }
    gtk_label_set_text(GTK_LABEL(st->status_label), msg);
    refresh_card_selection(st);
}

static void run_helper(const char *arg1, const char *arg2) {
    if (arg2 && arg2[0]) {
        char *argv[] = { "/usr/bin/gleam-wallpaper", (char *)arg1, (char *)arg2, NULL };
        g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
    } else {
        char *argv[] = { "/usr/bin/gleam-wallpaper", (char *)arg1, NULL };
        g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
    }
}

static void on_preset_clicked(GtkButton *btn, gpointer user_data) {
    UIState *st = (UIState *)user_data;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "preset-idx"));
    if (idx < 0 || idx >= st->num_presets) return;

    if (st->presets[idx].is_live) {
        strcpy(st->mode, "video");
        snprintf(st->video, sizeof(st->video), "%s", st->presets[idx].media_path);
        run_helper("set-video", st->presets[idx].media_path);
    } else {
        strcpy(st->mode, "static");
        snprintf(st->static_path, sizeof(st->static_path), "%s", st->presets[idx].media_path);
        run_helper("set-static", st->presets[idx].media_path);
    }
    update_status(st);
}

static void rebuild_custom_list(UIState *st);
static void on_stop_video(GtkButton *btn, gpointer user_data);

static void on_custom_apply(GtkButton *btn, gpointer user_data) {
    UIState *st = (UIState *)user_data;
    const char *path = (const char *)g_object_get_data(G_OBJECT(btn), "video-path");
    if (!path) return;
    strcpy(st->mode, "video");
    strcpy(st->preset, "custom");
    snprintf(st->video, sizeof(st->video), "%s", path);
    run_helper("set-video", path);
    update_status(st);
}

static void on_custom_delete(GtkButton *btn, gpointer user_data) {
    UIState *st = (UIState *)user_data;
    const char *path = (const char *)g_object_get_data(G_OBJECT(btn), "video-path");
    if (!path) return;
    bool was_active = (strcmp(st->mode, "video") == 0 && strcmp(st->video, path) == 0);
    unlink(path);
    if (was_active) on_stop_video(NULL, st);
    rebuild_custom_list(st);
}

static void rebuild_custom_list(UIState *st) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(st->custom_box));
    for (GList *l = children; l != NULL; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);

    const char *home = getenv("HOME");
    if (!home) return;
    char dir_path[512];
    snprintf(dir_path, sizeof(dir_path), "%s/.local/share/gleam/wallpapers", home);
    DIR *d = opendir(dir_path);
    int count = 0;
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.' || !has_video_ext(ent->d_name)) continue;
            count++;
            char full[1024];
            snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);

            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
            gtk_style_context_add_class(gtk_widget_get_style_context(row), "custom-row");

            GtkWidget *lbl = gtk_label_new(ent->d_name);
            gtk_style_context_add_class(gtk_widget_get_style_context(lbl), "custom-name");
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
            gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_MIDDLE);
            gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 0);

            GtkWidget *use_btn = gtk_button_new_with_label("Use Video");
            gtk_style_context_add_class(gtk_widget_get_style_context(use_btn), "pill-btn-sm");
            g_object_set_data_full(G_OBJECT(use_btn), "video-path", g_strdup(full), g_free);
            g_signal_connect(use_btn, "clicked", G_CALLBACK(on_custom_apply), st);
            gtk_box_pack_end(GTK_BOX(row), use_btn, FALSE, FALSE, 0);

            GtkWidget *del_btn = gtk_button_new_with_label("Remove");
            gtk_style_context_add_class(gtk_widget_get_style_context(del_btn), "ghost-btn-sm");
            g_object_set_data_full(G_OBJECT(del_btn), "video-path", g_strdup(full), g_free);
            g_signal_connect(del_btn, "clicked", G_CALLBACK(on_custom_delete), st);
            gtk_box_pack_end(GTK_BOX(row), del_btn, FALSE, FALSE, 0);

            gtk_box_pack_start(GTK_BOX(st->custom_box), row, FALSE, FALSE, 0);
        }
        closedir(d);
    }

    if (count == 0) {
        GtkWidget *empty = gtk_label_new("No custom videos uploaded yet — click \"Upload Custom Video...\" above to loop any .mp4, .webm, .mkv, or .mov.");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "muted-text");
        gtk_label_set_line_wrap(GTK_LABEL(empty), TRUE);
        gtk_label_set_xalign(GTK_LABEL(empty), 0.0);
        gtk_box_pack_start(GTK_BOX(st->custom_box), empty, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(st->custom_box);
}

typedef struct {
    UIState *st;
    char *dest;
} CopyCtx;

static void on_video_copy_done(GObject *src_obj, GAsyncResult *res, gpointer user_data) {
    CopyCtx *ctx = (CopyCtx *)user_data;
    UIState *st = ctx->st;
    GError *err = NULL;
    gboolean ok = g_file_copy_finish(G_FILE(src_obj), res, &err);
    if (!st->closing) {
        if (ok) {
            strcpy(st->mode, "video");
            strcpy(st->preset, "custom");
            snprintf(st->video, sizeof(st->video), "%s", ctx->dest);
            run_helper("set-video", ctx->dest);
            rebuild_custom_list(st);
            update_status(st);
        } else {
            gtk_label_set_text(GTK_LABEL(st->status_label), "Failed to copy custom video file.");
        }
    }
    if (err) g_error_free(err);
    g_free(ctx->dest);
    g_free(ctx);
}

static void on_upload_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UIState *st = (UIState *)user_data;
    GtkWidget *dlg = gtk_file_chooser_dialog_new(
        "Upload Custom Video Wallpaper",
        GTK_WINDOW(st->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Upload & Apply", GTK_RESPONSE_ACCEPT,
        NULL
    );

    GtkFileFilter *flt = gtk_file_filter_new();
    gtk_file_filter_set_name(flt, "Video Wallpapers (*.mp4, *.webm, *.mkv, *.mov, *.m4v, *.avi)");
    gtk_file_filter_add_pattern(flt, "*.mp4");
    gtk_file_filter_add_pattern(flt, "*.MP4");
    gtk_file_filter_add_pattern(flt, "*.webm");
    gtk_file_filter_add_pattern(flt, "*.WEBM");
    gtk_file_filter_add_pattern(flt, "*.mkv");
    gtk_file_filter_add_pattern(flt, "*.MKV");
    gtk_file_filter_add_pattern(flt, "*.mov");
    gtk_file_filter_add_pattern(flt, "*.MOV");
    gtk_file_filter_add_pattern(flt, "*.m4v");
    gtk_file_filter_add_pattern(flt, "*.avi");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), flt);

    char *src = NULL;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        src = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
    }
    gtk_widget_destroy(dlg);
    if (!src) return;

    char *base = g_path_get_basename(src);
    if (!has_video_ext(base)) {
        gtk_label_set_text(GTK_LABEL(st->status_label), "Please pick a supported video file (.mp4, .webm, .mkv, .mov, .m4v, .avi).");
        g_free(base);
        g_free(src);
        return;
    }

    const char *home = getenv("HOME");
    char *dir_path = g_build_filename(home ? home : "/tmp", ".local", "share", "gleam", "wallpapers", NULL);
    g_mkdir_with_parents(dir_path, 0755);
    char *dest = g_build_filename(dir_path, base, NULL);
    g_free(dir_path);
    g_free(base);

    char real_src[PATH_MAX], real_dst[PATH_MAX];
    bool same = (realpath(src, real_src) && realpath(dest, real_dst) && strcmp(real_src, real_dst) == 0);
    if (same) {
        strcpy(st->mode, "video");
        strcpy(st->preset, "custom");
        snprintf(st->video, sizeof(st->video), "%s", dest);
        run_helper("set-video", dest);
        rebuild_custom_list(st);
        update_status(st);
        g_free(dest);
        g_free(src);
        return;
    }

    gtk_label_set_text(GTK_LABEL(st->status_label), "Importing custom video in background...");
    GFile *fsrc = g_file_new_for_path(src);
    GFile *fdst = g_file_new_for_path(dest);
    CopyCtx *ctx = g_new0(CopyCtx, 1);
    ctx->st = st;
    ctx->dest = dest;
    g_file_copy_async(fsrc, fdst, G_FILE_COPY_OVERWRITE, G_PRIORITY_DEFAULT, NULL, NULL, NULL, on_video_copy_done, ctx);
    g_object_unref(fsrc);
    g_object_unref(fdst);
    g_free(src);
}

static gboolean on_auto_toggled(GtkSwitch *sw, gboolean state, gpointer user_data) {
    (void)sw;
    UIState *st = (UIState *)user_data;
    st->auto_sync = state;
    run_helper("set-auto", state ? "1" : "0");
    return FALSE;
}

static gboolean on_battery_toggled(GtkSwitch *sw, gboolean state, gpointer user_data) {
    (void)sw;
    UIState *st = (UIState *)user_data;
    st->pause_on_battery = state;
    run_helper("set-battery", state ? "1" : "0");
    return FALSE;
}

static void on_stop_video(GtkButton *btn, gpointer user_data) {
    (void)btn;
    UIState *st = (UIState *)user_data;
    strcpy(st->mode, "static");
    const char *wp = st->is_dark ? WP_DARK_STATIC : WP_LIGHT_STATIC;
    snprintf(st->static_path, sizeof(st->static_path), "%s", wp);
    run_helper("set-static", wp);
    update_status(st);
}

static void cairo_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
    cairo_close_path(cr);
}

static gboolean on_thumb_draw(GtkWidget *w, cairo_t *cr, gpointer user_data) {
    ThumbData *td = (ThumbData *)user_data;
    int alloc_w = gtk_widget_get_allocated_width(w);
    int alloc_h = gtk_widget_get_allocated_height(w);
    double r = 9.0;

    cairo_save(cr);
    cairo_rounded_rect(cr, 0.5, 0.5, alloc_w - 1.0, alloc_h - 1.0, r);
    cairo_clip(cr);

    if (td->pixbuf) {
        int pw = gdk_pixbuf_get_width(td->pixbuf);
        int ph = gdk_pixbuf_get_height(td->pixbuf);
        cairo_save(cr);
        cairo_scale(cr, (double)alloc_w / pw, (double)alloc_h / ph);
        gdk_cairo_set_source_pixbuf(cr, td->pixbuf, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    }

    if (td->is_live) {
        double bx = alloc_w - 20.0;
        double by = alloc_h - 20.0;
        cairo_arc(cr, bx, by, 13.0, 0, 2.0 * M_PI);
        cairo_set_source_rgba(cr, 0.10, 0.14, 0.22, 0.74);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.45);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        cairo_move_to(cr, bx - 3.5, by - 5.0);
        cairo_line_to(cr, bx - 3.5, by + 5.0);
        cairo_line_to(cr, bx + 5.5, by);
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.96);
        cairo_fill(cr);
    }
    cairo_restore(cr);

    cairo_rounded_rect(cr, 0.5, 0.5, alloc_w - 1.0, alloc_h - 1.0, r);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.20);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    return FALSE;
}

static GtkWidget *make_preset_card(UIState *st, int idx) {
    const WpPreset *p = &st->presets[idx];
    GtkWidget *btn = gtk_button_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(btn), "preset-card");
    g_object_set_data(G_OBJECT(btn), "preset-idx", GINT_TO_POINTER(idx));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_preset_clicked), st);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_add(GTK_CONTAINER(btn), vbox);

    ThumbData *td = g_new0(ThumbData, 1);
    td->is_live = p->is_live;
    GError *err = NULL;
    const char *src = (access(p->thumb_path, R_OK) == 0) ? p->thumb_path
                    : (access(p->media_path, R_OK) == 0 && !p->is_live) ? p->media_path
                    : WP_DARK_STATIC;
    td->pixbuf = gdk_pixbuf_new_from_file_at_scale(src, 384, 216, FALSE, &err);
    if (err) g_error_free(err);

    GtkWidget *da = gtk_drawing_area_new();
    gtk_widget_set_size_request(da, 200, 112);
    g_signal_connect_data(da, "draw", G_CALLBACK(on_thumb_draw), td, free_thumb_data, 0);
    gtk_box_pack_start(GTK_BOX(vbox), da, FALSE, FALSE, 0);

    GtkWidget *meta = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *t_lbl = gtk_label_new(p->title);
    gtk_style_context_add_class(gtk_widget_get_style_context(t_lbl), "card-title");
    gtk_label_set_xalign(GTK_LABEL(t_lbl), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(t_lbl), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(meta), t_lbl, TRUE, TRUE, 2);

    GtkWidget *b_lbl = gtk_label_new(p->badge);
    gtk_style_context_add_class(gtk_widget_get_style_context(b_lbl),
                                p->is_live ? "badge-live" : "badge-static");
    gtk_box_pack_end(GTK_BOX(meta), b_lbl, FALSE, FALSE, 2);

    gtk_box_pack_start(GTK_BOX(vbox), meta, FALSE, FALSE, 0);
    st->cards[idx] = btn;
    return btn;
}

static void on_destroy(GtkWidget *w, gpointer d) {
    (void)w;
    ((UIState *)d)->closing = true;
    gtk_main_quit();
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);

    UIState st;
    memset(&st, 0, sizeof(st));
    char live_wp[1024] = {0};
    detect_cutefish_state(&st.is_dark, live_wp, sizeof(live_wp));
    load_config(&st, live_wp);
    discover_presets(&st);

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = st.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; padding: 6px 12px 0 12px; }\n"
        ".title-lg { font-size: 21px; font-weight: 700; color: #FFFFFF; letter-spacing: -0.3px; }\n"
        ".muted-text { font-size: 12px; color: #9AA3B5; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #F0F4FC; }\n"
        ".preset-card { background: #252934; border: 1.5px solid #323846; border-radius: 13px; padding: 7px; }\n"
        ".preset-card:hover { background: #2C313E; border-color: #4CA6FF; }\n"
        ".preset-active { background: #223044; border: 2px solid #4CA6FF; }\n"
        ".card-title { font-size: 12px; font-weight: 600; color: #FFFFFF; }\n"
        ".badge-live { font-size: 9px; font-weight: 700; padding: 2px 7px; border-radius: 99px; background: #1E3E66; color: #8AC8FF; }\n"
        ".badge-static { font-size: 9px; font-weight: 600; padding: 2px 7px; border-radius: 99px; background: #313746; color: #C5CDDC; }\n"
        ".upload-banner { background: #232732; border: 1.5px dashed #3F6EA0; border-radius: 14px; padding: 11px 14px; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #3D9CF0; }\n"
        ".pill-btn-sm { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 4px 12px; font-size: 11.5px; font-weight: 600; }\n"
        ".ghost-btn { background: #2A2F3C; color: #E8EEF8; border: 1px solid #3A4152; border-radius: 99px; padding: 6px 14px; font-size: 12px; }\n"
        ".ghost-btn-sm { background: transparent; color: #9AA3B5; border: 1px solid #3A4152; border-radius: 99px; padding: 4px 10px; font-size: 11px; }\n"
        ".custom-row { background: #252934; border: 1px solid #323846; border-radius: 10px; padding: 7px 11px; }\n"
        ".custom-name { font-size: 12.5px; font-weight: 500; color: #F0F5FF; }\n"
        ".footer-bar { border-top: 1px solid #2D3240; padding-top: 10px; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; padding: 6px 12px 0 12px; }\n"
        ".title-lg { font-size: 21px; font-weight: 700; color: #111520; letter-spacing: -0.3px; }\n"
        ".muted-text { font-size: 12px; color: #667085; }\n"
        ".section-hdr { font-size: 13px; font-weight: 700; color: #182030; }\n"
        ".preset-card { background: #F6F8FB; border: 1.5px solid #E4E8F0; border-radius: 13px; padding: 7px; }\n"
        ".preset-card:hover { background: #EEF3FA; border-color: #2B8ADA; }\n"
        ".preset-active { background: #EAF3FC; border: 2px solid #2B8ADA; }\n"
        ".card-title { font-size: 12px; font-weight: 600; color: #141824; }\n"
        ".badge-live { font-size: 9px; font-weight: 700; padding: 2px 7px; border-radius: 99px; background: #DCEEFF; color: #1565B5; }\n"
        ".badge-static { font-size: 9px; font-weight: 600; padding: 2px 7px; border-radius: 99px; background: #E9EDF4; color: #4A5568; }\n"
        ".upload-banner { background: #F7FAFE; border: 1.5px dashed #90C2F0; border-radius: 14px; padding: 11px 14px; }\n"
        ".pill-btn { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 8px 18px; font-size: 12.5px; font-weight: 600; }\n"
        ".pill-btn:hover { background: #1E79C9; }\n"
        ".pill-btn-sm { background: #2B8ADA; color: #FFFFFF; border: none; border-radius: 99px; padding: 4px 12px; font-size: 11.5px; font-weight: 600; }\n"
        ".ghost-btn { background: #F2F4F8; color: #242B3A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 6px 14px; font-size: 12px; }\n"
        ".ghost-btn-sm { background: #FFFFFF; color: #5C667A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 4px 10px; font-size: 11px; }\n"
        ".custom-row { background: #F6F8FB; border: 1px solid #E4E8F0; border-radius: 10px; padding: 7px 11px; }\n"
        ".custom-name { font-size: 12.5px; font-weight: 500; color: #141824; }\n"
        ".footer-bar { border-top: 1px solid #EAEEF4; padding-top: 10px; }\n";

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    st.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(st.window), "Gleam Wallpaper Studio");
    gtk_window_set_default_size(GTK_WINDOW(st.window), 760, 680);
    gtk_window_set_position(GTK_WINDOW(st.window), GTK_WIN_POS_CENTER);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(hbar), "");
    gtk_window_set_titlebar(GTK_WINDOW(st.window), hbar);
    g_signal_connect(st.window, "destroy", G_CALLBACK(on_destroy), &st);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(root), 18);
    gtk_container_add(GTK_CONTAINER(st.window), root);

    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *hdr_left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *title = gtk_label_new("Gleam Wallpaper Studio");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    char sub_txt[128];
    snprintf(sub_txt, sizeof(sub_txt), "%d Curated 4K Static & Multi-Monitor Live Video Wallpapers", st.num_presets);
    GtkWidget *sub = gtk_label_new(sub_txt);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0);
    gtk_box_pack_start(GTK_BOX(hdr_left), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr_left), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr), hdr_left, TRUE, TRUE, 0);

    GtkWidget *toggles = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    GtkWidget *batt_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *batt_lbl = gtk_label_new("Pause on Battery");
    gtk_style_context_add_class(gtk_widget_get_style_context(batt_lbl), "muted-text");
    st.batt_switch = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(st.batt_switch), st.pause_on_battery);
    g_signal_connect(st.batt_switch, "state-set", G_CALLBACK(on_battery_toggled), &st);
    gtk_box_pack_start(GTK_BOX(batt_box), batt_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(batt_box), st.batt_switch, FALSE, FALSE, 0);

    GtkWidget *sync_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *sync_lbl = gtk_label_new("Auto Light/Dark");
    gtk_style_context_add_class(gtk_widget_get_style_context(sync_lbl), "muted-text");
    st.auto_switch = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(st.auto_switch), st.auto_sync);
    g_signal_connect(st.auto_switch, "state-set", G_CALLBACK(on_auto_toggled), &st);
    gtk_box_pack_start(GTK_BOX(sync_box), sync_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sync_box), st.auto_switch, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(toggles), batt_box, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toggles), sync_box, FALSE, FALSE, 0);
    gtk_widget_set_valign(toggles, GTK_ALIGN_CENTER);
    gtk_box_pack_end(GTK_BOX(hdr), toggles, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), hdr, FALSE, FALSE, 0);

    GtkWidget *g_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(g_scroll, -1, 350);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);

    for (int i = 0; i < st.num_presets; i++) {
        gtk_grid_attach(GTK_GRID(grid), make_preset_card(&st, i), i % 3, i / 3, 1, 1);
    }
    gtk_container_add(GTK_CONTAINER(g_scroll), grid);
    gtk_box_pack_start(GTK_BOX(root), g_scroll, TRUE, TRUE, 0);

    GtkWidget *up_banner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(up_banner), "upload-banner");
    GtkWidget *up_text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *cust_lbl = gtk_label_new("Custom Video Wallpaper");
    gtk_style_context_add_class(gtk_widget_get_style_context(cust_lbl), "section-hdr");
    gtk_label_set_xalign(GTK_LABEL(cust_lbl), 0.0);
    GtkWidget *cust_sub = gtk_label_new("Upload any .mp4, .webm, .mkv, or .mov to loop across all monitors");
    gtk_style_context_add_class(gtk_widget_get_style_context(cust_sub), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(cust_sub), 0.0);
    gtk_box_pack_start(GTK_BOX(up_text), cust_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(up_text), cust_sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(up_banner), up_text, TRUE, TRUE, 0);

    GtkWidget *up_btn = gtk_button_new_with_label("Upload Custom Video...");
    gtk_style_context_add_class(gtk_widget_get_style_context(up_btn), "pill-btn");
    gtk_widget_set_valign(up_btn, GTK_ALIGN_CENTER);
    g_signal_connect(up_btn, "clicked", G_CALLBACK(on_upload_clicked), &st);
    gtk_box_pack_end(GTK_BOX(up_banner), up_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), up_banner, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, 70);
    st.custom_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_add(GTK_CONTAINER(scroll), st.custom_box);
    gtk_box_pack_start(GTK_BOX(root), scroll, FALSE, FALSE, 0);
    rebuild_custom_list(&st);

    GtkWidget *ftr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(ftr), "footer-bar");
    st.status_label = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(st.status_label), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(st.status_label), 0.0);
    gtk_box_pack_start(GTK_BOX(ftr), st.status_label, TRUE, TRUE, 0);

    GtkWidget *off_btn = gtk_button_new_with_label("Stop Live Video");
    gtk_style_context_add_class(gtk_widget_get_style_context(off_btn), "ghost-btn");
    g_signal_connect(off_btn, "clicked", G_CALLBACK(on_stop_video), &st);
    gtk_box_pack_end(GTK_BOX(ftr), off_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ftr, FALSE, FALSE, 0);

    update_status(&st);
    gtk_widget_show_all(st.window);
    gtk_main();
    return 0;
}
