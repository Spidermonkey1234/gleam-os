/*
 * gleam-clip-ui.c
 * Native Wayland Clipboard History Manager for GleamOS 1.1 (Win+V).
 * - Solid #FFFFFF Light Mode / #1B1E26 Dark Mode synced to Cutefish Appearance
 * - Instant search filter, Esc to close, Enter to copy top item, click to copy
 * - Zero shell injection (writes directly to wl-copy stdin via pipe)
 * - Reads ~/.cache/gleam/clipboard.tsv populated by gleam-clip-watch.sh (0% idle CPU)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <gtk/gtk.h>
#include <gdk/gdkkeysyms.h>

#define MAX_CLIPS 40

typedef struct {
    long ts;
    char *raw;      /* unescaped full text */
    char *preview;  /* single-line compact preview */
} ClipItem;

typedef struct {
    GtkWidget *window;
    GtkWidget *search_entry;
    GtkWidget *list_box;
    GtkWidget *count_lbl;
    ClipItem items[MAX_CLIPS];
    int count;
    bool is_dark;
} ClipUI;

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

static char *unescape_tsv(const char *s) {
    size_t n = strlen(s);
    char *out = malloc(n + 1);
    if (!out) return strdup("");
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' && i + 1 < n) {
            i++;
            if (s[i] == 'n') out[j++] = '\n';
            else if (s[i] == 'r') out[j++] = '\r';
            else if (s[i] == 't') out[j++] = '\t';
            else if (s[i] == '\\') out[j++] = '\\';
            else out[j++] = s[i];
        } else {
            out[j++] = s[i];
        }
    }
    out[j] = '\0';
    return out;
}

static char *make_preview(const char *raw) {
    size_t cap = 160;
    char *out = malloc(cap + 8);
    if (!out) return strdup("");
    size_t j = 0;
    bool prev_space = true;
    for (size_t i = 0; raw[i] && j < cap; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
            if (!prev_space) {
                out[j++] = ' ';
                prev_space = true;
            }
        } else if (c >= 32) {
            out[j++] = (char)c;
            prev_space = false;
        }
    }
    while (j > 0 && out[j - 1] == ' ') j--;
    if (strlen(raw) > cap) {
        out[j++] = '.';
        out[j++] = '.';
        out[j++] = '.';
    }
    out[j] = '\0';
    return out;
}

static void format_age(long ts, char *buf, size_t sz) {
    long now = (long)time(NULL);
    long diff = now - ts;
    if (diff < 0) diff = 0;
    if (diff < 60) snprintf(buf, sz, "Just now");
    else if (diff < 3600) snprintf(buf, sz, "%ldm ago", diff / 60);
    else if (diff < 86400) snprintf(buf, sz, "%ldh ago", diff / 3600);
    else snprintf(buf, sz, "%ldd ago", diff / 86400);
}

static void free_clips(ClipUI *ui) {
    for (int i = 0; i < ui->count; i++) {
        free(ui->items[i].raw);
        free(ui->items[i].preview);
    }
    ui->count = 0;
}

static void load_clips(ClipUI *ui) {
    free_clips(ui);
    const char *home = getenv("HOME");
    if (!home) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/.cache/gleam/clipboard.tsv", home);
    FILE *f = fopen(path, "r");
    if (!f) return;

    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    /* Read all lines, newest first is stored at top by watcher */
    while ((len = getline(&line, &cap, f)) != -1 && ui->count < MAX_CLIPS) {
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        char *tab = strchr(line, '\t');
        if (!tab || tab[1] == '\0') continue;
        *tab = '\0';
        long ts = strtol(line, NULL, 10);
        char *raw = unescape_tsv(tab + 1);
        if (!raw[0]) {
            free(raw);
            continue;
        }
        ui->items[ui->count].ts = ts;
        ui->items[ui->count].raw = raw;
        ui->items[ui->count].preview = make_preview(raw);
        ui->count++;
    }
    free(line);
    fclose(f);
}

static void copy_text_and_close(ClipUI *ui, const char *text) {
    if (!text) return;
    FILE *p = popen("wl-copy 2>/dev/null", "w");
    if (p) {
        fwrite(text, 1, strlen(text), p);
        pclose(p);
    }
    int r = system("notify-send --app-name='GleamOS' -t 1500 'Copied to Clipboard' 'Press Ctrl+V to paste.' >/dev/null 2>&1 &");
    (void)r;
    gtk_widget_destroy(ui->window);
}

static bool str_icontains(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0;
        while (k < nl && p[k] && tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) k++;
        if (k == nl) return true;
    }
    return false;
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer user_data) {
    (void)box;
    ClipUI *ui = (ClipUI *)user_data;
    if (!row) return;
    gpointer p = g_object_get_data(G_OBJECT(row), "clip-idx");
    if (!p) return;
    int idx = GPOINTER_TO_INT(p) - 1;
    if (idx >= 0 && idx < ui->count) {
        copy_text_and_close(ui, ui->items[idx].raw);
    }
}

static void rebuild_list(ClipUI *ui, const char *filter) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(ui->list_box));
    for (GList *l = children; l != NULL; l = l->next) {
        gtk_widget_destroy(GTK_WIDGET(l->data));
    }
    g_list_free(children);

    int shown = 0;
    for (int i = 0; i < ui->count; i++) {
        if (!str_icontains(ui->items[i].raw, filter)) continue;
        GtkWidget *row = gtk_list_box_row_new();
        gtk_style_context_add_class(gtk_widget_get_style_context(row), "clip-row");
        g_object_set_data(G_OBJECT(row), "clip-idx", GINT_TO_POINTER(i + 1));

        GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_container_set_border_width(GTK_CONTAINER(hbox), 8);

        GtkWidget *lbl = gtk_label_new(ui->items[i].preview);
        gtk_style_context_add_class(gtk_widget_get_style_context(lbl), "clip-text");
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(lbl), 48);
        gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);

        char age[32];
        format_age(ui->items[i].ts, age, sizeof(age));
        GtkWidget *age_lbl = gtk_label_new(age);
        gtk_style_context_add_class(gtk_widget_get_style_context(age_lbl), "clip-age");
        gtk_box_pack_end(GTK_BOX(hbox), age_lbl, FALSE, FALSE, 0);

        gtk_container_add(GTK_CONTAINER(row), hbox);
        gtk_list_box_insert(GTK_LIST_BOX(ui->list_box), row, -1);
        shown++;
    }

    if (shown == 0) {
        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        GtkWidget *empty = gtk_label_new(
            ui->count == 0
                ? "Clipboard history is empty.\nCopy any text with Ctrl+C and press Win+V anytime."
                : "No clips match your search."
        );
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "muted-text");
        gtk_widget_set_margin_top(empty, 36);
        gtk_widget_set_margin_bottom(empty, 36);
        gtk_label_set_justify(GTK_LABEL(empty), GTK_JUSTIFY_CENTER);
        gtk_container_add(GTK_CONTAINER(row), empty);
        gtk_list_box_insert(GTK_LIST_BOX(ui->list_box), row, -1);
    } else {
        GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(ui->list_box), 0);
        if (first) gtk_list_box_select_row(GTK_LIST_BOX(ui->list_box), first);
    }

    char ctxt[96];
    snprintf(ctxt, sizeof(ctxt), "%d saved %s  •  Click or press Enter to copy",
             ui->count, ui->count == 1 ? "clip" : "clips");
    gtk_label_set_text(GTK_LABEL(ui->count_lbl), ctxt);
    gtk_widget_show_all(ui->list_box);
}

static void on_search_changed(GtkEditable *ed, gpointer user_data) {
    ClipUI *ui = (ClipUI *)user_data;
    rebuild_list(ui, gtk_entry_get_text(GTK_ENTRY(ed)));
}

static void on_search_activate(GtkEntry *entry, gpointer user_data) {
    (void)entry;
    ClipUI *ui = (ClipUI *)user_data;
    GtkListBoxRow *sel = gtk_list_box_get_selected_row(GTK_LIST_BOX(ui->list_box));
    if (!sel) sel = gtk_list_box_get_row_at_index(GTK_LIST_BOX(ui->list_box), 0);
    if (sel) on_row_activated(GTK_LIST_BOX(ui->list_box), sel, ui);
}

static void on_clear_clicked(GtkButton *btn, gpointer user_data) {
    (void)btn;
    ClipUI *ui = (ClipUI *)user_data;
    const char *home = getenv("HOME");
    if (home) {
        char path[512];
        snprintf(path, sizeof(path), "%s/.cache/gleam/clipboard.tsv", home);
        unlink(path);
    }
    free_clips(ui);
    rebuild_list(ui, "");
}

static gboolean on_key_press(GtkWidget *w, GdkEventKey *ev, gpointer user_data) {
    ClipUI *ui = (ClipUI *)user_data;
    if (ev->keyval == GDK_KEY_Escape) {
        gtk_widget_destroy(w);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Down || ev->keyval == GDK_KEY_Up) {
        GtkListBoxRow *sel = gtk_list_box_get_selected_row(GTK_LIST_BOX(ui->list_box));
        int idx = sel ? gtk_list_box_row_get_index(sel) : 0;
        idx += (ev->keyval == GDK_KEY_Down) ? 1 : -1;
        if (idx < 0) idx = 0;
        GtkListBoxRow *next = gtk_list_box_get_row_at_index(GTK_LIST_BOX(ui->list_box), idx);
        if (next && gtk_list_box_row_get_selectable(next)) {
            gtk_list_box_select_row(GTK_LIST_BOX(ui->list_box), next);
        }
        return TRUE;
    }
    return FALSE;
}

int main(int argc, char **argv) {
    setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    ClipUI ui;
    memset(&ui, 0, sizeof(ui));
    ui.is_dark = detect_dark_mode();
    load_clips(&ui);

    GtkCssProvider *css = gtk_css_provider_new();
    const char *theme_css = ui.is_dark ?
        "window { background-color: #1B1E26; color: #F4F7FC; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #1B1E26; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 18px; font-weight: 700; color: #FFFFFF; }\n"
        ".muted-text { font-size: 12px; color: #9AA3B5; }\n"
        "entry { background: #252A36; color: #FFFFFF; border: 1px solid #353C4D; border-radius: 10px; padding: 8px 12px; font-size: 13px; }\n"
        "entry:focus { border-color: #4CA6FF; }\n"
        "list { background: transparent; }\n"
        ".clip-row { background: #242936; border: 1px solid #303645; border-radius: 10px; margin: 3px 0; }\n"
        ".clip-row:hover { background: #2C3343; border-color: #4CA6FF; }\n"
        ".clip-row:selected { background: #233852; border-color: #4CA6FF; }\n"
        ".clip-text { font-size: 13px; color: #F2F6FC; }\n"
        ".clip-age { font-size: 11px; color: #8B95A8; }\n"
        ".ghost-btn { background: #2A2F3C; color: #E8EEF8; border: 1px solid #3A4152; border-radius: 99px; padding: 6px 14px; font-size: 12px; }\n"
        ".ghost-btn:hover { background: #353C4D; }\n"
        ".footer-bar { border-top: 1px solid #2C3140; padding-top: 8px; }\n"
        :
        "window { background-color: #FFFFFF; color: #161A24; font-family: Inter, sans-serif; }\n"
        "headerbar { background: #FFFFFF; border: none; box-shadow: none; }\n"
        ".title-lg { font-size: 18px; font-weight: 700; color: #111520; }\n"
        ".muted-text { font-size: 12px; color: #667085; }\n"
        "entry { background: #F5F7FA; color: #111520; border: 1px solid #DCE1EA; border-radius: 10px; padding: 8px 12px; font-size: 13px; }\n"
        "entry:focus { border-color: #2B8ADA; background: #FFFFFF; }\n"
        "list { background: transparent; }\n"
        ".clip-row { background: #F7F9FC; border: 1px solid #E5E9F0; border-radius: 10px; margin: 3px 0; }\n"
        ".clip-row:hover { background: #EEF4FC; border-color: #2B8ADA; }\n"
        ".clip-row:selected { background: #E3F0FC; border-color: #2B8ADA; }\n"
        ".clip-text { font-size: 13px; color: #141824; }\n"
        ".clip-age { font-size: 11px; color: #7B8598; }\n"
        ".ghost-btn { background: #F2F4F8; color: #242B3A; border: 1px solid #DCE1EA; border-radius: 99px; padding: 6px 14px; font-size: 12px; }\n"
        ".ghost-btn:hover { background: #E5E9F2; }\n"
        ".footer-bar { border-top: 1px solid #EAEEF4; padding-top: 8px; }\n";

    gtk_css_provider_load_from_data(css, theme_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Clipboard History");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 460, 480);
    gtk_window_set_position(GTK_WINDOW(ui.window), GTK_WIN_POS_CENTER);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(ui.window, "key-press-event", G_CALLBACK(on_key_press), &ui);

    GtkWidget *hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), hbar);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(root), 18);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    GtkWidget *title = gtk_label_new("Clipboard History");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "title-lg");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    gtk_box_pack_start(GTK_BOX(root), title, FALSE, FALSE, 0);

    ui.search_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui.search_entry), "Search copied text...");
    g_signal_connect(ui.search_entry, "changed", G_CALLBACK(on_search_changed), &ui);
    g_signal_connect(ui.search_entry, "activate", G_CALLBACK(on_search_activate), &ui);
    gtk_box_pack_start(GTK_BOX(root), ui.search_entry, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    ui.list_box = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(ui.list_box), TRUE);
    g_signal_connect(ui.list_box, "row-activated", G_CALLBACK(on_row_activated), &ui);
    gtk_container_add(GTK_CONTAINER(scroll), ui.list_box);
    gtk_box_pack_start(GTK_BOX(root), scroll, TRUE, TRUE, 0);

    GtkWidget *ftr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(ftr), "footer-bar");
    ui.count_lbl = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.count_lbl), "muted-text");
    gtk_label_set_xalign(GTK_LABEL(ui.count_lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(ftr), ui.count_lbl, TRUE, TRUE, 0);

    GtkWidget *clr = gtk_button_new_with_label("Clear All");
    gtk_style_context_add_class(gtk_widget_get_style_context(clr), "ghost-btn");
    g_signal_connect(clr, "clicked", G_CALLBACK(on_clear_clicked), &ui);
    gtk_box_pack_end(GTK_BOX(ftr), clr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ftr, FALSE, FALSE, 0);

    rebuild_list(&ui, "");
    gtk_widget_show_all(ui.window);
    gtk_widget_grab_focus(ui.search_entry);
    gtk_main();
    free_clips(&ui);
    return 0;
}
