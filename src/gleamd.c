/*
 * gleamd.c — GleamOS 1.2.3 Rock-Solid Pure-C Global Hotkey Daemon
 * Ultra-lightweight (~1.5 MB RSS, 0.0% idle CPU).
 *
 * Security & Reliability Fixes in 1.2.3:
 *   - Singleton lock & bounded log stored in private $XDG_RUNTIME_DIR (0600, O_NOFOLLOW)
 *   - Refuses to trigger global shortcuts while the graphical session is locked or on another VT
 *   - NEVER forces GDK_BACKEND=wayland or QT_QPA_PLATFORM=wayland into spawned apps, AND
 *     auto-discovers live XWayland DISPLAY so Wine, Steam & X11 apps launch cleanly from Spotlight/Terminal
 *   - Supports F1-F24 + common keys in parse_key_name(), trims trailing whitespace, returns -1 on unknown
 *     keys (never hijacks spacebar!), and requires EXACT modifier equality so app hotkeys aren't stolen
 *   - Removes Win+V conflict so Cutefish's native Super+V Clipboard History (with image thumbnails!) works cleanly
 *   - Adds Win+L -> native screen lock (org.freedesktop.ScreenSaver.Lock / loginctl lock-session)
 *   - Filters out BTN_* mouse/touchpad bits from bare-Win tap check and tracks per-event modifiers cleanly
 *   - Preserves errno in SIGCHLD handler and handles SIGTERM/SIGINT cleanly
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_KBDS 48
#define NBITS(x) ((((x) - 1) / (8 * sizeof(unsigned long))) + 1)
#define TEST_BIT(bit, arr) (((arr)[(bit) / (8 * sizeof(unsigned long))] >> ((bit) % (8 * sizeof(unsigned long)))) & 1UL)
#define TEST_BYTE_BIT(bit, arr) (((arr)[(bit) / 8] >> ((bit) % 8)) & 1U)

static volatile sig_atomic_t g_reload = 0;
static volatile sig_atomic_t g_quit = 0;

static void on_sighup(int sig) {
    (void)sig;
    g_reload = 1;
}

static void on_sigterm(int sig) {
    (void)sig;
    g_quit = 1;
}

static void on_sigchld(int sig) {
    (void)sig;
    int saved = errno;
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
    errno = saved;
}

static double mono_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void get_runtime_dir(char *out, size_t sz) {
    const char *cur = getenv("XDG_RUNTIME_DIR");
    if (cur && cur[0] == '/') {
        snprintf(out, sz, "%s", cur);
    } else {
        snprintf(out, sz, "/run/user/%u", (unsigned)getuid());
    }
}

static void log_msg(const char *msg) {
    char rt[128], path[192];
    get_runtime_dir(rt, sizeof(rt));
    snprintf(path, sizeof(path), "%s/gleamd.log", rt);
    struct stat st;
    int flags = O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC;
    if (lstat(path, &st) == 0 && st.st_size > 65536) flags |= O_TRUNC;
    else flags |= O_APPEND;
    int fd = open(path, flags, 0600);
    if (fd < 0) return;
    char buf[320];
    int n = snprintf(buf, sizeof(buf), "[%ld] %s\n", (long)time(NULL), msg);
    if (n > 0) {
        ssize_t r = write(fd, buf, (size_t)n);
        (void)r;
    }
    close(fd);
}

/* Check systemd-logind session state files in /run/systemd/sessions/ so raw /dev/input
 * shortcuts NEVER execute when the screen is locked or the user switched to another TTY. */
static bool is_session_active_and_unlocked(void) {
    uid_t my_uid = getuid();
    DIR *d = opendir("/run/systemd/sessions");
    if (!d) return true; /* Fallback if not running under systemd-logind */

    bool found_any_for_user = false;
    bool active_unlocked = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.' || strchr(ent->d_name, '.') != NULL) continue;
        char path[320];
        snprintf(path, sizeof(path), "/run/systemd/sessions/%s", ent->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;

        uid_t s_uid = (uid_t)-1;
        bool is_active = false;
        bool is_graphical = false;
        bool is_locked = false;
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (strncmp(line, "UID=", 4) == 0) {
                s_uid = (uid_t)strtoul(line + 4, NULL, 10);
            } else if (strcmp(line, "STATE=active") == 0) {
                is_active = true;
            } else if (strcmp(line, "TYPE=wayland") == 0 || strcmp(line, "TYPE=x11") == 0) {
                is_graphical = true;
            } else if (strcmp(line, "LOCKED=yes") == 0 || strcmp(line, "LOCKED=1") == 0) {
                is_locked = true;
            }
        }
        fclose(f);

        if (s_uid == my_uid && is_graphical) {
            found_any_for_user = true;
            if (is_active && !is_locked) {
                active_unlocked = true;
                break;
            }
        }
    }
    closedir(d);

    /* If we found graphical session metadata for this user, require active & unlocked. */
    if (found_any_for_user) return active_unlocked;
    return true;
}

/* Match ONLY genuine Wayland display sockets: cutefish-<digits> or wayland-<digits>. */
static bool is_wayland_display_name(const char *name, bool *is_cutefish) {
    const char *p = NULL;
    if (strncmp(name, "cutefish-", 9) == 0) {
        p = name + 9;
        if (is_cutefish) *is_cutefish = true;
    } else if (strncmp(name, "wayland-", 8) == 0) {
        p = name + 8;
        if (is_cutefish) *is_cutefish = false;
    } else {
        return false;
    }
    if (!*p) return false;
    while (*p) {
        if (!isdigit((unsigned char)*p)) return false;
        p++;
    }
    return true;
}

/* Ensure forked GUI apps inherit valid Wayland, XWayland DISPLAY, and DBus environment
 * WITHOUT forcing GDK_BACKEND=wayland or QT_QPA_PLATFORM=wayland onto Wine/Steam/X11 apps. */
static void ensure_session_env(void) {
    char rtdir[128];
    get_runtime_dir(rtdir, sizeof(rtdir));
    setenv("XDG_RUNTIME_DIR", rtdir, 1);

    /* Validate current WAYLAND_DISPLAY strictly against live socket */
    const char *wd = getenv("WAYLAND_DISPLAY");
    bool wd_valid = false;
    if (wd && wd[0] && is_wayland_display_name(wd, NULL)) {
        char sp[256];
        snprintf(sp, sizeof(sp), "%s/%s", rtdir, wd);
        struct stat st;
        if (stat(sp, &st) == 0 && S_ISSOCK(st.st_mode)) wd_valid = true;
    }
    if (!wd_valid) {
        DIR *d = opendir(rtdir);
        char found[260] = {0};
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                bool is_cf = false;
                if (!is_wayland_display_name(ent->d_name, &is_cf)) continue;
                char sp[384];
                snprintf(sp, sizeof(sp), "%s/%s", rtdir, ent->d_name);
                struct stat st;
                if (stat(sp, &st) == 0 && S_ISSOCK(st.st_mode)) {
                    snprintf(found, sizeof(found), "%s", ent->d_name);
                    if (is_cf) break;
                }
            }
            closedir(d);
        }
        if (found[0]) setenv("WAYLAND_DISPLAY", found, 1);
        else unsetenv("WAYLAND_DISPLAY");
    }

    /* Auto-discover live XWayland DISPLAY so Wine, Steam & X11 apps work when launched from Spotlight/Terminal */
    const char *disp = getenv("DISPLAY");
    bool disp_valid = false;
    if (disp && disp[0] == ':' && isdigit((unsigned char)disp[1])) {
        char xp[128];
        snprintf(xp, sizeof(xp), "/tmp/.X11-unix/X%d", atoi(disp + 1));
        struct stat st;
        if (stat(xp, &st) == 0 && S_ISSOCK(st.st_mode)) disp_valid = true;
    }
    if (!disp_valid) {
        DIR *xd = opendir("/tmp/.X11-unix");
        if (xd) {
            uid_t uid = getuid();
            int best_num = -1;
            int any_num = -1;
            struct dirent *ent;
            while ((ent = readdir(xd)) != NULL) {
                if (ent->d_name[0] != 'X' || !isdigit((unsigned char)ent->d_name[1])) continue;
                char xp[320];
                snprintf(xp, sizeof(xp), "/tmp/.X11-unix/%s", ent->d_name);
                struct stat st;
                if (stat(xp, &st) != 0 || !S_ISSOCK(st.st_mode)) continue;
                int num = atoi(ent->d_name + 1);
                if (st.st_uid == uid && (best_num < 0 || num < best_num)) best_num = num;
                if (any_num < 0 || num < any_num) any_num = num;
            }
            closedir(xd);
            int pick = (best_num >= 0) ? best_num : any_num;
            if (pick >= 0) {
                char dbuf[32];
                snprintf(dbuf, sizeof(dbuf), ":%d", pick);
                setenv("DISPLAY", dbuf, 1);
            }
        }
    }

    const char *dbus = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!dbus || !dbus[0]) {
        char dbuf[256];
        snprintf(dbuf, sizeof(dbuf), "unix:path=%s/bus", rtdir);
        setenv("DBUS_SESSION_BUS_ADDRESS", dbuf, 1);
    }

    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_CURRENT_DESKTOP", "Cutefish", 1);
    unsetenv("GDK_BACKEND");
    unsetenv("QT_QPA_PLATFORM");
    if (!getenv("PATH") || !getenv("PATH")[0]) {
        setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
    }
}

static void spawn_cmd(const char *const argv[]) {
    if (!is_session_active_and_unlocked()) {
        log_msg("suppressed hotkey: session inactive or locked");
        return;
    }

    char msg[192];
    snprintf(msg, sizeof(msg), "spawn: %s", argv[0]);
    log_msg(msg);

    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        ensure_session_env();
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            dup2(dn, STDOUT_FILENO);
            dup2(dn, STDERR_FILENO);
            if (dn > 2) close(dn);
        }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
}

static void spawn_lock_screen(void) {
    if (!is_session_active_and_unlocked()) return;
    log_msg("spawn: lock-screen (Win+L)");
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        ensure_session_env();
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            dup2(dn, STDOUT_FILENO);
            dup2(dn, STDERR_FILENO);
            if (dn > 2) close(dn);
        }
        /* Try Cutefish's native ScreenSaver D-Bus Lock first, then loginctl fallback */
        int rc = system("gdbus call --session --dest org.freedesktop.ScreenSaver "
                        "--object-path /org/freedesktop/ScreenSaver "
                        "--method org.freedesktop.ScreenSaver.Lock >/dev/null 2>&1 "
                        "|| loginctl lock-session >/dev/null 2>&1");
        (void)rc;
        _exit(0);
    }
}

typedef struct {
    bool need_alt;
    bool need_ctrl;
    bool need_shift;
    bool need_meta;
    int trigger_code;
} HotkeyCfg;

static int parse_key_name(const char *s) {
    if (!s || !*s) return -1;
    if (strcasecmp(s, "space") == 0) return KEY_SPACE;
    if (strcasecmp(s, "tab") == 0) return KEY_TAB;
    if (strcasecmp(s, "esc") == 0 || strcasecmp(s, "escape") == 0) return KEY_ESC;
    if (strcasecmp(s, "enter") == 0 || strcasecmp(s, "return") == 0) return KEY_ENTER;
    if (strcasecmp(s, "slash") == 0) return KEY_SLASH;
    if (strcasecmp(s, "backspace") == 0) return KEY_BACKSPACE;
    if (strcasecmp(s, "insert") == 0) return KEY_INSERT;
    if (strcasecmp(s, "delete") == 0 || strcasecmp(s, "del") == 0) return KEY_DELETE;
    if (strcasecmp(s, "home") == 0) return KEY_HOME;
    if (strcasecmp(s, "end") == 0) return KEY_END;
    if (strcasecmp(s, "pageup") == 0) return KEY_PAGEUP;
    if (strcasecmp(s, "pagedown") == 0) return KEY_PAGEDOWN;
    if (strcasecmp(s, "up") == 0) return KEY_UP;
    if (strcasecmp(s, "down") == 0) return KEY_DOWN;
    if (strcasecmp(s, "left") == 0) return KEY_LEFT;
    if (strcasecmp(s, "right") == 0) return KEY_RIGHT;
    if (strcasecmp(s, "grave") == 0 || strcasecmp(s, "tilde") == 0) return KEY_GRAVE;

    /* Function keys F1-F24 */
    if ((s[0] == 'F' || s[0] == 'f') && isdigit((unsigned char)s[1])) {
        char *endp = NULL;
        long fn = strtol(s + 1, &endp, 10);
        if (endp && *endp == '\0') {
            static const int fkeys[24] = {
                KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
                KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
                KEY_F13, KEY_F14, KEY_F15, KEY_F16, KEY_F17, KEY_F18,
                KEY_F19, KEY_F20, KEY_F21, KEY_F22, KEY_F23, KEY_F24
            };
            if (fn >= 1 && fn <= 24) return fkeys[fn - 1];
        }
    }

    if (strlen(s) == 1) {
        char c = (char)toupper((unsigned char)s[0]);
        static const struct { char ch; int code; } map[] = {
            {'A',KEY_A},{'B',KEY_B},{'C',KEY_C},{'D',KEY_D},{'E',KEY_E},{'F',KEY_F},
            {'G',KEY_G},{'H',KEY_H},{'I',KEY_I},{'J',KEY_J},{'K',KEY_K},{'L',KEY_L},
            {'M',KEY_M},{'N',KEY_N},{'O',KEY_O},{'P',KEY_P},{'Q',KEY_Q},{'R',KEY_R},
            {'S',KEY_S},{'T',KEY_T},{'U',KEY_U},{'V',KEY_V},{'W',KEY_W},{'X',KEY_X},
            {'Y',KEY_Y},{'Z',KEY_Z},{'0',KEY_0},{'1',KEY_1},{'2',KEY_2},{'3',KEY_3},
            {'4',KEY_4},{'5',KEY_5},{'6',KEY_6},{'7',KEY_7},{'8',KEY_8},{'9',KEY_9}
        };
        for (size_t i = 0; i < sizeof(map)/sizeof(map[0]); i++) {
            if (map[i].ch == c) return map[i].code;
        }
    }
    return -1;
}

static HotkeyCfg load_hotkey_cfg(void) {
    HotkeyCfg def = { .need_alt = true, .need_ctrl = false, .need_shift = false, .need_meta = false, .trigger_code = KEY_SPACE };
    HotkeyCfg cfg = def;
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char path[512];
    if (xdg && xdg[0]) snprintf(path, sizeof(path), "%s/cutefish-flow/spotlight-hotkey.conf", xdg);
    else if (home && home[0]) snprintf(path, sizeof(path), "%s/.config/cutefish-flow/spotlight-hotkey.conf", home);
    else return def;

    FILE *f = fopen(path, "r");
    if (!f) return def;
    char buf[128] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        size_t l = strlen(buf);
        while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r' || isspace((unsigned char)buf[l - 1]))) buf[--l] = '\0';
        if (buf[0]) {
            cfg.need_alt = cfg.need_ctrl = cfg.need_shift = cfg.need_meta = false;
            cfg.trigger_code = -1;
            bool bad_token = false;
            char *saveptr = NULL;
            for (char *tok = strtok_r(buf, "+", &saveptr); tok; tok = strtok_r(NULL, "+", &saveptr)) {
                while (*tok && isspace((unsigned char)*tok)) tok++;
                size_t tl = strlen(tok);
                while (tl > 0 && isspace((unsigned char)tok[tl - 1])) tok[--tl] = '\0';
                if (!*tok) continue;
                if (strcasecmp(tok, "alt") == 0) cfg.need_alt = true;
                else if (strcasecmp(tok, "ctrl") == 0 || strcasecmp(tok, "control") == 0) cfg.need_ctrl = true;
                else if (strcasecmp(tok, "shift") == 0) cfg.need_shift = true;
                else if (strcasecmp(tok, "super") == 0 || strcasecmp(tok, "meta") == 0 || strcasecmp(tok, "win") == 0) cfg.need_meta = true;
                else {
                    int parsed = parse_key_name(tok);
                    if (parsed < 0 || cfg.trigger_code >= 0) bad_token = true;
                    else cfg.trigger_code = parsed;
                }
            }
            /* Reject invalid combos or unmodified regular typing keys (allow unmodified F1-F24 only) */
            bool is_fkey = (cfg.trigger_code >= KEY_F1 && cfg.trigger_code <= KEY_F10) ||
                           cfg.trigger_code == KEY_F11 || cfg.trigger_code == KEY_F12 ||
                           (cfg.trigger_code >= KEY_F13 && cfg.trigger_code <= KEY_F24);
            bool has_mod = cfg.need_alt || cfg.need_ctrl || cfg.need_shift || cfg.need_meta;
            if (bad_token || cfg.trigger_code < 0 || (!has_mod && !is_fkey)) {
                log_msg("invalid hotkey config; falling back to Alt+Space");
                cfg = def;
            }
        }
    }
    fclose(f);
    return cfg;
}

static int open_keyboards(struct pollfd *pfds, int max_n) {
    DIR *d = opendir("/dev/input");
    if (!d) return 0;
    int count = 0;
    int denied = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < max_n) {
        if (strncmp(ent->d_name, "event", 5) != 0) continue;
        char path[280];
        snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            if (errno == EACCES || errno == EPERM) denied++;
            continue;
        }

        unsigned long ev_bits[NBITS(EV_MAX)] = {0};
        unsigned long key_bits[NBITS(KEY_MAX)] = {0};
        bool is_kbd = false;
        if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) >= 0 &&
            TEST_BIT(EV_KEY, ev_bits) &&
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) >= 0) {
            bool has_alpha = TEST_BIT(KEY_A, key_bits) && TEST_BIT(KEY_E, key_bits);
            bool has_meta = TEST_BIT(KEY_LEFTMETA, key_bits) || TEST_BIT(KEY_RIGHTMETA, key_bits);
            bool has_space_enter = TEST_BIT(KEY_SPACE, key_bits) && TEST_BIT(KEY_ENTER, key_bits);
            if (has_alpha || has_meta || has_space_enter) {
                is_kbd = true;
            }
        }
        if (is_kbd) {
            pfds[count].fd = fd;
            pfds[count].events = POLLIN;
            pfds[count].revents = 0;
            count++;
        } else {
            close(fd);
        }
    }
    closedir(d);

    static int last_logged_count = -1;
    if (count != last_logged_count) {
        char msg[128];
        snprintf(msg, sizeof(msg), "opened %d keyboard device(s) (%d denied)", count, denied);
        log_msg(msg);
        last_logged_count = count;
    }
    return count;
}

static time_t input_dir_mtime(void) {
    struct stat st;
    if (stat("/dev/input", &st) == 0) return st.st_mtime;
    return 0;
}

static bool is_meta(int c) { return c == KEY_LEFTMETA || c == KEY_RIGHTMETA; }
static bool is_ctrl(int c) { return c == KEY_LEFTCTRL || c == KEY_RIGHTCTRL; }
static bool is_shift(int c) { return c == KEY_LEFTSHIFT || c == KEY_RIGHTSHIFT; }
static bool is_alt(int c) { return c == KEY_LEFTALT || c == KEY_RIGHTALT; }
static bool is_keyboard_key(int c) {
    /* Exclude BTN_MISC..BTN_GEAR_UP (0x100..0x15f) & BTN_TRIGGER_HAPPY+ mouse/touchpad bits */
    return (c > 0 && c < BTN_MISC) || (c >= KEY_OK && c < BTN_TRIGGER_HAPPY);
}

typedef struct {
    bool meta_l, meta_r;
    bool ctrl_l, ctrl_r;
    bool shift_l, shift_r;
    bool alt_l, alt_r;
} ModState;

static void sync_modifiers_from_kernel(struct pollfd *pfds, int n, ModState *m, bool *any_other_kbd_down) {
    memset(m, 0, sizeof(*m));
    if (any_other_kbd_down) *any_other_kbd_down = false;

    uint8_t kstate[(KEY_MAX / 8) + 1];
    for (int i = 0; i < n; i++) {
        memset(kstate, 0, sizeof(kstate));
        if (ioctl(pfds[i].fd, EVIOCGKEY(sizeof(kstate)), kstate) < 0) continue;

        if (TEST_BYTE_BIT(KEY_LEFTMETA, kstate)) m->meta_l = true;
        if (TEST_BYTE_BIT(KEY_RIGHTMETA, kstate)) m->meta_r = true;
        if (TEST_BYTE_BIT(KEY_LEFTCTRL, kstate)) m->ctrl_l = true;
        if (TEST_BYTE_BIT(KEY_RIGHTCTRL, kstate)) m->ctrl_r = true;
        if (TEST_BYTE_BIT(KEY_LEFTSHIFT, kstate)) m->shift_l = true;
        if (TEST_BYTE_BIT(KEY_RIGHTSHIFT, kstate)) m->shift_r = true;
        if (TEST_BYTE_BIT(KEY_LEFTALT, kstate)) m->alt_l = true;
        if (TEST_BYTE_BIT(KEY_RIGHTALT, kstate)) m->alt_r = true;

        if (any_other_kbd_down && !*any_other_kbd_down) {
            for (int b = 0; b < (int)sizeof(kstate); b++) {
                uint8_t byte = kstate[b];
                if (!byte) continue;
                for (int bit = 0; bit < 8; bit++) {
                    if (byte & (1U << bit)) {
                        int code = b * 8 + bit;
                        if (is_keyboard_key(code) && !is_meta(code)) {
                            *any_other_kbd_down = true;
                            break;
                        }
                    }
                }
                if (*any_other_kbd_down) break;
            }
        }
    }
}

static void update_mod_event(ModState *m, int code, int val) {
    bool down = (val != 0);
    if (code == KEY_LEFTMETA) m->meta_l = down;
    else if (code == KEY_RIGHTMETA) m->meta_r = down;
    else if (code == KEY_LEFTCTRL) m->ctrl_l = down;
    else if (code == KEY_RIGHTCTRL) m->ctrl_r = down;
    else if (code == KEY_LEFTSHIFT) m->shift_l = down;
    else if (code == KEY_RIGHTSHIFT) m->shift_r = down;
    else if (code == KEY_LEFTALT) m->alt_l = down;
    else if (code == KEY_RIGHTALT) m->alt_r = down;
}

int main(void) {
    /* Private per-user singleton lock in $XDG_RUNTIME_DIR (never world-writable /tmp!) */
    char rtdir[128], lock_path[192];
    get_runtime_dir(rtdir, sizeof(rtdir));
    snprintf(lock_path, sizeof(lock_path), "%s/gleamd.lock", rtdir);
    int lfd = open(lock_path, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lfd < 0) {
        fprintf(stderr, "gleamd: failed to open lock %s: %s\n", lock_path, strerror(errno));
        return 1;
    }
    if (flock(lfd, LOCK_EX | LOCK_NB) != 0) {
        close(lfd);
        return 0;
    }

    struct sigaction sa_hup = {0}, sa_term = {0}, sa_chld = {0};
    sa_hup.sa_handler = on_sighup;
    sigaction(SIGHUP, &sa_hup, NULL);
    sa_term.sa_handler = on_sigterm;
    sigaction(SIGINT, &sa_term, NULL);
    sigaction(SIGTERM, &sa_term, NULL);
    sa_chld.sa_handler = on_sigchld;
    sa_chld.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa_chld, NULL);

    log_msg("gleamd 1.2.3 started");

    HotkeyCfg cfg = load_hotkey_cfg();
    double last_fire = 0.0;
    bool meta_tap_clean = false;
    double meta_down_time = 0.0;
    ModState mods;
    memset(&mods, 0, sizeof(mods));

    while (!g_quit) {
        struct pollfd pfds[MAX_KBDS];
        time_t dir_mt = input_dir_mtime();
        int n = open_keyboards(pfds, MAX_KBDS);
        if (n == 0) {
            sleep(2);
            continue;
        }

        sync_modifiers_from_kernel(pfds, n, &mods, NULL);
        bool need_reopen = false;
        time_t last_hotplug_check = time(NULL);

        while (!need_reopen && !g_quit) {
            if (g_reload) {
                g_reload = 0;
                cfg = load_hotkey_cfg();
                log_msg("SIGHUP received: reloading config & keyboards");
                need_reopen = true;
                break;
            }

            int r = poll(pfds, (nfds_t)n, 4000);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }

            time_t wall = time(NULL);
            if (r == 0 || (wall - last_hotplug_check) >= 5) {
                last_hotplug_check = wall;
                time_t cur_mt = input_dir_mtime();
                if (cur_mt != dir_mt && cur_mt != 0) {
                    need_reopen = true;
                    break;
                }
                if (r == 0) continue;
            }

            for (int i = 0; i < n && !need_reopen; i++) {
                if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    need_reopen = true;
                    break;
                }
                if (!(pfds[i].revents & POLLIN)) continue;

                struct input_event evs[32];
                ssize_t rd = read(pfds[i].fd, evs, sizeof(evs));
                if (rd < 0) {
                    if (errno != EAGAIN && errno != EINTR) need_reopen = true;
                    continue;
                }
                int cnt = (int)(rd / (ssize_t)sizeof(struct input_event));
                for (int k = 0; k < cnt; k++) {
                    if (evs[k].type == EV_SYN && evs[k].code == SYN_DROPPED) {
                        meta_tap_clean = false;
                        sync_modifiers_from_kernel(pfds, n, &mods, NULL);
                        continue;
                    }
                    if (evs[k].type != EV_KEY) continue;
                    int code = evs[k].code;
                    int val = evs[k].value;
                    if (code < 0 || code > KEY_MAX) continue;
                    if (!is_keyboard_key(code)) continue;
                    double now = mono_now();

                    if (val == 1 || val == 0) {
                        update_mod_event(&mods, code, val);
                    }

                    bool has_meta  = mods.meta_l || mods.meta_r;
                    bool has_ctrl  = mods.ctrl_l || mods.ctrl_r;
                    bool has_shift = mods.shift_l || mods.shift_r;
                    bool has_alt   = mods.alt_l || mods.alt_r;

                    if (val == 1) { /* key down */
                        if (is_meta(code)) {
                            bool other_kbd_down = false;
                            ModState kmods;
                            sync_modifiers_from_kernel(pfds, n, &kmods, &other_kbd_down);
                            if (!other_kbd_down && !has_ctrl && !has_shift && !has_alt) {
                                meta_tap_clean = true;
                                meta_down_time = now;
                            } else {
                                meta_tap_clean = false;
                            }
                        } else {
                            meta_tap_clean = false;
                        }

                        if (now - last_fire > 0.22 && !is_meta(code) && !is_ctrl(code) && !is_shift(code) && !is_alt(code)) {
                            /* 1. Custom Spotlight Hotkey (default Alt+Space, EXACT modifier match!) */
                            if (code == cfg.trigger_code &&
                                has_alt == cfg.need_alt &&
                                has_ctrl == cfg.need_ctrl &&
                                has_shift == cfg.need_shift &&
                                has_meta == cfg.need_meta) {
                                last_fire = now;
                                const char *cmd[] = { "/usr/bin/cf-spotlight", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 2. Ctrl+Shift+Esc -> System Monitor */
                            else if (code == KEY_ESC && has_ctrl && has_shift && !has_alt && !has_meta) {
                                last_fire = now;
                                const char *cmd[] = { "cutefish-system-monitor", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 3. Win+Shift+S -> Smart Screenshot */
                            else if (code == KEY_S && has_meta && has_shift && !has_ctrl && !has_alt) {
                                last_fire = now;
                                const char *cmd[] = { "/usr/bin/gleam-shot", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 4. Win+L -> Native Lock Screen (Issue #20 & Discord Zyh) */
                            else if (code == KEY_L && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                spawn_lock_screen();
                            }
                            /* Note: Win+V is intentionally left to Cutefish's native Super+V Clipboard History! */
                            /* 5. Win+E -> Files */
                            else if (code == KEY_E && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                const char *cmd[] = { "cutefish-filemanager", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 6. Win+I -> Settings */
                            else if (code == KEY_I && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                const char *cmd[] = { "cutefish-settings", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 7. Win+R -> Spotlight Run */
                            else if (code == KEY_R && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                const char *cmd[] = { "/usr/bin/cf-spotlight", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 8. Win+X -> Terminal */
                            else if (code == KEY_X && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                const char *cmd[] = { "cutefish-terminal", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 9. Win+G -> Auto Game Boost Toggle */
                            else if (code == KEY_G && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                const char *cmd[] = { "/usr/bin/gleam-boost", "toggle", NULL };
                                spawn_cmd(cmd);
                            }
                            /* 10. Win+B -> Gleam Performance & Privacy Flex Card */
                            else if (code == KEY_B && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                const char *cmd[] = { "/usr/bin/gleam-bench", NULL };
                                spawn_cmd(cmd);
                            }
                        }
                    } else if (val == 0) { /* key up */
                        if (is_meta(code) && meta_tap_clean && (now - meta_down_time) < 0.55) {
                            if (now - last_fire > 0.22) {
                                last_fire = now;
                                const char *cmd[] = { "/usr/bin/cf-spotlight", NULL };
                                spawn_cmd(cmd);
                            }
                        }
                        if (is_meta(code)) meta_tap_clean = false;
                    }
                }
            }
        }

        for (int i = 0; i < n; i++) close(pfds[i].fd);
        meta_tap_clean = false;
        if (need_reopen && !g_quit) usleep(300000);
    }

    close(lfd);
    unlink(lock_path);
    return 0;
}
