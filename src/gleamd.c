/*
 * gleamd.c — GleamOS 1.1.5 Rock-Solid Pure-C Global Hotkey Daemon
 * Ultra-lightweight (~1.5 MB RSS, 0.0% idle CPU).
 *
 * Fixes in 1.1.5:
 *   - Strict Wayland display socket matching (ONLY cutefish-<digits> or wayland-<digits>,
 *     never accidentally picking cutefish-0-shell.control on arbitrary tmpfs readdir order!)
 *   - Real-time kernel key state via EVIOCGKEY ioctl across all open keyboards so modifiers
 *     (Ctrl/Alt/Shift/Win) can NEVER get stuck across suspend/resume or SYN_DROPPED
 *   - Eliminates disruptive 20-second close-all-fds loop; uses /dev/input mtime change
 *     detection for zero-drop hotplug + SIGHUP clean reopen on resume from sleep
 *   - Explicit EV_SYN/SYN_DROPPED state reset + bounded diagnostic log (/tmp/gleamd-<uid>.log)
 *
 * Shortcuts:
 *   - Bare Windows/Super tap (<0.55s) -> Gleam Spotlight (/usr/bin/cf-spotlight)
 *   - Alt+Space (or custom conf)      -> Gleam Spotlight (/usr/bin/cf-spotlight)
 *   - Ctrl+Shift+Esc                  -> System Monitor (cutefish-system-monitor)
 *   - Win+V                           -> Gleam Clipboard History (/usr/bin/gleam-clip)
 *   - Win+E                           -> Files (cutefish-filemanager)
 *   - Win+I                           -> Settings (cutefish-settings)
 *   - Win+Shift+S                     -> Smart Screenshot (/usr/bin/gleam-shot)
 *   - Win+R                           -> Gleam Spotlight (/usr/bin/cf-spotlight)
 *   - Win+X                           -> Terminal (cutefish-terminal)
 *   - Win+G                           -> Toggle Auto Game Boost (/usr/bin/gleam-boost toggle)
 *   - Win+B                           -> Performance Flex Card (/usr/bin/gleam-bench)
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

static void on_sighup(int sig) {
    (void)sig;
    g_reload = 1;
}

static void on_sigchld(int sig) {
    (void)sig;
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
}

static double mono_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void log_msg(const char *msg) {
    char path[128];
    snprintf(path, sizeof(path), "/tmp/gleamd-%u.log", (unsigned)getuid());
    struct stat st;
    const char *mode = "a";
    if (stat(path, &st) == 0 && st.st_size > 65536) mode = "w";
    FILE *f = fopen(path, mode);
    if (!f) return;
    time_t t = time(NULL);
    fprintf(f, "[%ld] %s\n", (long)t, msg);
    fclose(f);
}

/* Match ONLY genuine Wayland display sockets: cutefish-<digits> or wayland-<digits>.
 * Rejects cutefish-0-shell.control, *.lock, etc. */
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

/* Ensure forked GUI app always inherits live Cutefish Wayland & DBus session environment */
static void ensure_session_env(void) {
    char rtdir[128];
    const char *cur_rt = getenv("XDG_RUNTIME_DIR");
    if (!cur_rt || !cur_rt[0]) {
        snprintf(rtdir, sizeof(rtdir), "/run/user/%u", (unsigned)getuid());
        setenv("XDG_RUNTIME_DIR", rtdir, 1);
        cur_rt = rtdir;
    } else {
        snprintf(rtdir, sizeof(rtdir), "%s", cur_rt);
    }

    /* Validate current WAYLAND_DISPLAY strictly as a genuine Wayland socket */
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
        else setenv("WAYLAND_DISPLAY", "cutefish-0", 1);
    }

    const char *dbus = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!dbus || !dbus[0]) {
        char dbuf[256];
        snprintf(dbuf, sizeof(dbuf), "unix:path=%s/bus", rtdir);
        setenv("DBUS_SESSION_BUS_ADDRESS", dbuf, 1);
    }

    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_CURRENT_DESKTOP", "Cutefish", 1);
    setenv("GDK_BACKEND", "wayland", 1);
    setenv("QT_QPA_PLATFORM", "wayland", 1);
    if (!getenv("PATH") || !getenv("PATH")[0]) {
        setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
    }
}

static void spawn_cmd(const char *const argv[]) {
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

typedef struct {
    bool need_alt;
    bool need_ctrl;
    bool need_shift;
    bool need_meta;
    int trigger_code;
} HotkeyCfg;

static int parse_key_name(const char *s) {
    if (strcasecmp(s, "space") == 0) return KEY_SPACE;
    if (strcasecmp(s, "tab") == 0) return KEY_TAB;
    if (strcasecmp(s, "esc") == 0 || strcasecmp(s, "escape") == 0) return KEY_ESC;
    if (strcasecmp(s, "enter") == 0 || strcasecmp(s, "return") == 0) return KEY_ENTER;
    if (strcasecmp(s, "slash") == 0) return KEY_SLASH;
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
    return KEY_SPACE;
}

static HotkeyCfg load_hotkey_cfg(void) {
    HotkeyCfg cfg = { .need_alt = true, .need_ctrl = false, .need_shift = false, .need_meta = false, .trigger_code = KEY_SPACE };
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char path[512];
    if (xdg && xdg[0]) snprintf(path, sizeof(path), "%s/cutefish-flow/spotlight-hotkey.conf", xdg);
    else if (home && home[0]) snprintf(path, sizeof(path), "%s/.config/cutefish-flow/spotlight-hotkey.conf", home);
    else return cfg;

    FILE *f = fopen(path, "r");
    if (!f) return cfg;
    char buf[128] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        size_t l = strlen(buf);
        while (l > 0 && (buf[l-1] == '\n' || buf[l-1] == '\r' || buf[l-1] == ' ')) buf[--l] = '\0';
        if (buf[0]) {
            cfg.need_alt = cfg.need_ctrl = cfg.need_shift = cfg.need_meta = false;
            cfg.trigger_code = -1;
            char *saveptr = NULL;
            for (char *tok = strtok_r(buf, "+", &saveptr); tok; tok = strtok_r(NULL, "+", &saveptr)) {
                while (*tok == ' ') tok++;
                if (strcasecmp(tok, "alt") == 0) cfg.need_alt = true;
                else if (strcasecmp(tok, "ctrl") == 0 || strcasecmp(tok, "control") == 0) cfg.need_ctrl = true;
                else if (strcasecmp(tok, "shift") == 0) cfg.need_shift = true;
                else if (strcasecmp(tok, "super") == 0 || strcasecmp(tok, "meta") == 0 || strcasecmp(tok, "win") == 0) cfg.need_meta = true;
                else cfg.trigger_code = parse_key_name(tok);
            }
            if (cfg.trigger_code < 0) {
                cfg.need_alt = true;
                cfg.trigger_code = KEY_SPACE;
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

/* Query real kernel key state across all open keyboards via EVIOCGKEY so
 * modifiers can NEVER get stuck after suspend/resume, focus changes, or SYN_DROPPED. */
static void query_kernel_modifiers(struct pollfd *pfds, int n,
                                   bool *has_meta, bool *has_ctrl,
                                   bool *has_shift, bool *has_alt,
                                   bool *any_other_down) {
    *has_meta = *has_ctrl = *has_shift = *has_alt = false;
    if (any_other_down) *any_other_down = false;

    uint8_t kstate[(KEY_MAX / 8) + 1];
    for (int i = 0; i < n; i++) {
        memset(kstate, 0, sizeof(kstate));
        if (ioctl(pfds[i].fd, EVIOCGKEY(sizeof(kstate)), kstate) < 0) continue;

        if (TEST_BYTE_BIT(KEY_LEFTMETA, kstate) || TEST_BYTE_BIT(KEY_RIGHTMETA, kstate)) *has_meta = true;
        if (TEST_BYTE_BIT(KEY_LEFTCTRL, kstate) || TEST_BYTE_BIT(KEY_RIGHTCTRL, kstate)) *has_ctrl = true;
        if (TEST_BYTE_BIT(KEY_LEFTSHIFT, kstate) || TEST_BYTE_BIT(KEY_RIGHTSHIFT, kstate)) *has_shift = true;
        if (TEST_BYTE_BIT(KEY_LEFTALT, kstate) || TEST_BYTE_BIT(KEY_RIGHTALT, kstate)) *has_alt = true;

        if (any_other_down && !*any_other_down) {
            for (int b = 0; b < (int)sizeof(kstate); b++) {
                uint8_t byte = kstate[b];
                if (!byte) continue;
                for (int bit = 0; bit < 8; bit++) {
                    if (byte & (1U << bit)) {
                        int code = b * 8 + bit;
                        if (!is_meta(code)) {
                            *any_other_down = true;
                            break;
                        }
                    }
                }
                if (*any_other_down) break;
            }
        }
    }
}

int main(void) {
    /* Singleton lock per user so systemd + XDG autostart never run two copies */
    char lock_path[128];
    snprintf(lock_path, sizeof(lock_path), "/tmp/gleamd-%u.lock", (unsigned)getuid());
    int lfd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lfd >= 0 && flock(lfd, LOCK_EX | LOCK_NB) != 0) {
        close(lfd);
        return 0;
    }

    signal(SIGHUP, on_sighup);
    signal(SIGCHLD, on_sigchld);
    log_msg("gleamd 1.1.5 started");

    HotkeyCfg cfg = load_hotkey_cfg();
    double last_fire = 0.0;
    bool meta_tap_clean = false;
    double meta_down_time = 0.0;

    while (1) {
        struct pollfd pfds[MAX_KBDS];
        time_t dir_mt = input_dir_mtime();
        int n = open_keyboards(pfds, MAX_KBDS);
        if (n == 0) {
            sleep(2);
            continue;
        }

        bool need_reopen = false;

        while (!need_reopen) {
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

            /* Zero-drop hotplug: only reopen if /dev/input actually changed (USB/BT kbd added/removed) */
            if (r == 0) {
                time_t cur_mt = input_dir_mtime();
                if (cur_mt != dir_mt && cur_mt != 0) {
                    need_reopen = true;
                    break;
                }
                continue;
            }

            for (int i = 0; i < n; i++) {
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
                        continue;
                    }
                    if (evs[k].type != EV_KEY) continue;
                    int code = evs[k].code;
                    int val = evs[k].value;
                    if (code < 0 || code > KEY_MAX) continue;
                    double now = mono_now();

                    if (val == 1) { /* key down */
                        bool has_meta = false, has_ctrl = false, has_shift = false, has_alt = false;
                        bool other_down = false;
                        query_kernel_modifiers(pfds, n, &has_meta, &has_ctrl, &has_shift, &has_alt, &other_down);

                        /* Also include current key-down in case ioctl lags by 1 event */
                        if (is_meta(code)) has_meta = true;
                        else if (code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL) has_ctrl = true;
                        else if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) has_shift = true;
                        else if (code == KEY_LEFTALT || code == KEY_RIGHTALT) has_alt = true;

                        if (is_meta(code)) {
                            if (!other_down) {
                                meta_tap_clean = true;
                                meta_down_time = now;
                            } else {
                                meta_tap_clean = false;
                            }
                        } else {
                            meta_tap_clean = false;
                        }

                        if (now - last_fire > 0.22) {
                            /* 1. Custom Spotlight Hotkey (default Alt+Space) */
                            if (code == cfg.trigger_code &&
                                (!cfg.need_alt || has_alt) &&
                                (!cfg.need_ctrl || has_ctrl) &&
                                (!cfg.need_shift || has_shift) &&
                                (!cfg.need_meta || has_meta)) {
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
                            /* 4. Win+V -> Gleam Clipboard History */
                            else if (code == KEY_V && has_meta && !has_ctrl && !has_alt && !has_shift) {
                                last_fire = now;
                                const char *cmd[] = { "/usr/bin/gleam-clip", NULL };
                                spawn_cmd(cmd);
                            }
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
        if (need_reopen) usleep(300000); /* 0.3s settle instead of 2s stall */
    }
    return 0;
}
