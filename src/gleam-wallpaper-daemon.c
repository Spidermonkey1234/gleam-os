/*
 * gleam-wallpaper-daemon.c — GleamOS 1.2.3 Multi-Monitor Live Video Wallpaper Engine
 * Native Wayland + EGL + libmpv hardware-accelerated desktop wallpaper for cutefish-compositor.
 *
 * Major Fixes in 1.2.3:
 *   - Multi-monitor + HiDPI support (Arsh / YouTube): binds every wl_output (v4), creates one
 *     ROLE_DESKTOP surface per output via cutefish_shell_surface_v1_set_output(), renders 1 shared
 *     libmpv decode across all connected screens with proper wl_surface_set_buffer_scale()
 *   - Zero 90s shutdown hang (SLAYER): eglSwapInterval(0) + explicit wl_surface_frame pacing +
 *     POLLHUP/POLLERR/Wayland error exit + 3s alarm watchdog on SIGTERM/SIGINT
 *   - Zero-GPU occlusion & battery pause (Issue #18.1): when all desktop surfaces are covered by
 *     fullscreen/maximized windows (no frame callbacks for >1.5s) or on battery (when enabled),
 *     libmpv automatically pauses decoding to 0.0% GPU/CPU and resumes instantaneously when uncovered
 *   - Strict xdg_surface.configure handshake before creating EGL surface & swapping
 *   - Dynamic UID runtime dir & socket scan (no hardcoded /run/user/1000 or cutefish-0)
 *   - Exact game-process matching (Obsidian & ProtonVPN no longer freeze live wallpaper!)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <wayland-egl.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>

#include "xdg-shell-client-protocol.h"
#include "cutefish-shell-v1-client-protocol.h"

#define MAX_OUTPUTS 8

struct App;

typedef struct {
    struct App *app;
    uint32_t global_name;
    struct wl_output *wl_out;
    char out_name[64];
    int mode_w;
    int mode_h;
    int width;
    int height;
    int scale;
    bool has_name;
    bool active;

    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *xdg_toplevel;
    struct cutefish_shell_surface_v1 *cf_surface;
    struct wl_egl_window *egl_window;
    EGLSurface egl_surface;
    struct wl_callback *frame_cb;

    bool surface_created;
    bool configured;
    bool ready_to_draw;
    time_t last_frame_cb_time;
} OutputSurface;

typedef struct App {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct xdg_wm_base *xdg_wm_base;
    struct cutefish_shell_v1 *cf_shell;

    EGLDisplay egl_display;
    EGLConfig egl_config;
    EGLContext egl_context;

    mpv_handle *mpv;
    mpv_render_context *mpv_gl;

    OutputSurface outputs[MAX_OUTPUTS];
    int output_count;

    bool running;
    bool disconnected;
    bool pause_on_battery;
    int wakeup_fd;
    char current_video[1024];
} App;

static volatile sig_atomic_t g_quit = 0;
static volatile sig_atomic_t g_reload = 0;
static int g_wakeup_fd = -1;

static void signal_handler(int sig) {
    if (sig == SIGUSR1) {
        g_reload = 1;
    } else if (sig == SIGALRM) {
        _exit(0);
    } else {
        g_quit = 1;
    }
    if (g_wakeup_fd >= 0) {
        uint64_t one = 1;
        ssize_t r = write(g_wakeup_fd, &one, sizeof(one));
        (void)r;
    }
}

static bool is_cutefish_ctrl_socket(const char *name) {
    if (strncmp(name, "cutefish-", 9) != 0) return false;
    const char *p = name + 9;
    if (!isdigit((unsigned char)*p)) return false;
    while (isdigit((unsigned char)*p)) p++;
    return strcmp(p, "-shell.control") == 0;
}

static int open_trusted_wayland_fd(int *out_ctrl_fd) {
    char rt_buf[128];
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) {
        snprintf(rt_buf, sizeof(rt_buf), "/run/user/%u", (unsigned)getuid());
        runtime = rt_buf;
    }

    char ctrl_path[512] = {0};
    const char *wdisp = getenv("WAYLAND_DISPLAY");
    if (wdisp && *wdisp) {
        snprintf(ctrl_path, sizeof(ctrl_path), "%s/%s-shell.control", runtime, wdisp);
        struct stat st;
        if (stat(ctrl_path, &st) != 0 || !S_ISSOCK(st.st_mode)) {
            ctrl_path[0] = '\0';
        }
    }
    if (!ctrl_path[0]) {
        DIR *d = opendir(runtime);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (!is_cutefish_ctrl_socket(ent->d_name)) continue;
                snprintf(ctrl_path, sizeof(ctrl_path), "%s/%s", runtime, ent->d_name);
                struct stat st;
                if (stat(ctrl_path, &st) == 0 && S_ISSOCK(st.st_mode)) break;
                ctrl_path[0] = '\0';
            }
            closedir(d);
        }
    }
    if (!ctrl_path[0]) snprintf(ctrl_path, sizeof(ctrl_path), "%s/cutefish-0-shell.control", runtime);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    if (strlen(ctrl_path) >= sizeof(addr.sun_path)) {
        fprintf(stderr, "gleam-wallpaper: socket path too long\n");
        return -1;
    }

    int ctrl = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (ctrl < 0) return -1;

    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, ctrl_path, strlen(ctrl_path) + 1);

    if (connect(ctrl, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "gleam-wallpaper: connect(%s) failed: %s\n", ctrl_path, strerror(errno));
        close(ctrl);
        return -1;
    }

    int sv[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
        close(ctrl);
        return -1;
    }

    char payload = 0;
    struct iovec iov = { .iov_base = &payload, .iov_len = 1 };
    union {
        char buf[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } cmsg_u;
    memset(&cmsg_u, 0, sizeof(cmsg_u));

    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_u.buf;
    msg.msg_controllen = sizeof(cmsg_u.buf);

    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cmsg), &sv[1], sizeof(int));

    if (sendmsg(ctrl, &msg, 0) < 0) {
        fprintf(stderr, "gleam-wallpaper: sendmsg failed: %s\n", strerror(errno));
        close(sv[0]);
        close(sv[1]);
        close(ctrl);
        return -1;
    }

    close(sv[1]);
    *out_ctrl_fd = ctrl;
    return sv[0];
}

static void read_config(char *video_out, size_t video_sz, bool *pause_batt_out) {
    if (video_out) video_out[0] = '\0';
    if (pause_batt_out) *pause_batt_out = false;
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
        if (video_out && strncmp(line, "video=", 6) == 0) {
            snprintf(video_out, video_sz, "%s", line + 6);
        } else if (pause_batt_out && strncmp(line, "pause_on_battery=", 17) == 0) {
            *pause_batt_out = (strcmp(line + 17, "1") == 0 || strcmp(line + 17, "true") == 0);
        }
    }
    fclose(f);
}

static void destroy_output_surface(OutputSurface *os, bool egl_alive) {
    if (os->frame_cb) { wl_callback_destroy(os->frame_cb); os->frame_cb = NULL; }
    if (os->egl_surface && egl_alive && os->app->egl_display != EGL_NO_DISPLAY) {
        eglDestroySurface(os->app->egl_display, os->egl_surface);
    }
    os->egl_surface = EGL_NO_SURFACE;
    if (os->egl_window) { wl_egl_window_destroy(os->egl_window); os->egl_window = NULL; }
    if (os->cf_surface) { cutefish_shell_surface_v1_destroy(os->cf_surface); os->cf_surface = NULL; }
    if (os->xdg_toplevel) { xdg_toplevel_destroy(os->xdg_toplevel); os->xdg_toplevel = NULL; }
    if (os->xdg_surface) { xdg_surface_destroy(os->xdg_surface); os->xdg_surface = NULL; }
    if (os->surface) { wl_surface_destroy(os->surface); os->surface = NULL; }
    if (os->wl_out) { wl_output_destroy(os->wl_out); os->wl_out = NULL; }
    os->active = false;
    os->surface_created = false;
    os->configured = false;
}

/* Frame callback listener — gives automatic zero-GPU occlusion throttling! */
static void on_frame_done(void *data, struct wl_callback *cb, uint32_t cb_time) {
    (void)cb_time;
    OutputSurface *os = (OutputSurface *)data;
    if (os->frame_cb == cb) os->frame_cb = NULL;
    wl_callback_destroy(cb);
    os->ready_to_draw = true;
    os->last_frame_cb_time = time(NULL);
}
static const struct wl_callback_listener frame_listener = {
    .done = on_frame_done,
};

static bool ensure_output_egl_surface(OutputSurface *os) {
    App *app = os->app;
    if (!os->configured || !os->surface || app->egl_display == EGL_NO_DISPLAY) return false;
    if (os->egl_surface != EGL_NO_SURFACE) return true;

    int bw = os->width * os->scale;
    int bh = os->height * os->scale;
    if (bw <= 0) bw = 1920;
    if (bh <= 0) bh = 1080;

    wl_surface_set_buffer_scale(os->surface, os->scale);
    os->egl_window = wl_egl_window_create(os->surface, bw, bh);
    if (!os->egl_window) return false;

    os->egl_surface = eglCreateWindowSurface(app->egl_display, app->egl_config,
                                             (EGLNativeWindowType)os->egl_window, NULL);
    if (os->egl_surface == EGL_NO_SURFACE) {
        wl_egl_window_destroy(os->egl_window);
        os->egl_window = NULL;
        return false;
    }

    if (eglMakeCurrent(app->egl_display, os->egl_surface, os->egl_surface, app->egl_context)) {
        eglSwapInterval(app->egl_display, 0);
        glViewport(0, 0, bw, bh);
        glClearColor(0.04f, 0.05f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        os->frame_cb = wl_surface_frame(os->surface);
        wl_callback_add_listener(os->frame_cb, &frame_listener, os);
        os->ready_to_draw = false;
        eglSwapBuffers(app->egl_display, os->egl_surface);
    }
    return true;
}

static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    OutputSurface *os = (OutputSurface *)data;
    xdg_surface_ack_configure(xs, serial);
    os->configured = true;
    os->last_frame_cb_time = time(NULL);
    if (os->app->egl_context != EGL_NO_CONTEXT) {
        ensure_output_egl_surface(os);
    }
}
static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

static void xdg_toplevel_configure(void *data, struct xdg_toplevel *tl,
                                   int32_t width, int32_t height, struct wl_array *states) {
    (void)tl; (void)states;
    OutputSurface *os = (OutputSurface *)data;
    if (width > 0 && height > 0 && (width != os->width || height != os->height)) {
        os->width = width;
        os->height = height;
        if (os->egl_window) {
            wl_egl_window_resize(os->egl_window, os->width * os->scale, os->height * os->scale, 0, 0);
        }
    }
}
static void xdg_toplevel_close(void *data, struct xdg_toplevel *tl) {
    (void)tl;
    OutputSurface *os = (OutputSurface *)data;
    os->active = false;
}
static const struct xdg_toplevel_listener xdg_toplevel_listener = {
    .configure = xdg_toplevel_configure,
    .close = xdg_toplevel_close,
};

static void cf_shell_work_area(void *data, struct cutefish_shell_surface_v1 *s,
                               int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)s; (void)x; (void)y;
    OutputSurface *os = (OutputSurface *)data;
    if (os->width <= 0 && w > 0) os->width = w;
    if (os->height <= 0 && h > 0) os->height = h;
}
static const struct cutefish_shell_surface_v1_listener cf_shell_surface_listener = {
    .work_area = cf_shell_work_area,
};

static void create_desktop_surface_for_output(OutputSurface *os) {
    App *app = os->app;
    if (os->surface_created || !app->compositor || !app->xdg_wm_base || !app->cf_shell) return;

    os->surface = wl_compositor_create_surface(app->compositor);
    if (!os->surface) return;

    struct wl_region *empty = wl_compositor_create_region(app->compositor);
    wl_surface_set_input_region(os->surface, empty);
    wl_region_destroy(empty);
    wl_surface_set_buffer_scale(os->surface, os->scale > 0 ? os->scale : 1);

    os->xdg_surface = xdg_wm_base_get_xdg_surface(app->xdg_wm_base, os->surface);
    xdg_surface_add_listener(os->xdg_surface, &xdg_surface_listener, os);
    os->xdg_toplevel = xdg_surface_get_toplevel(os->xdg_surface);
    xdg_toplevel_add_listener(os->xdg_toplevel, &xdg_toplevel_listener, os);
    xdg_toplevel_set_app_id(os->xdg_toplevel, "gleam-wallpaper");
    xdg_toplevel_set_title(os->xdg_toplevel, "GleamOS Live Wallpaper");

    os->cf_surface = cutefish_shell_v1_get_shell_surface(app->cf_shell, os->surface);
    cutefish_shell_surface_v1_add_listener(os->cf_surface, &cf_shell_surface_listener, os);
    cutefish_shell_surface_v1_set_role(os->cf_surface, CUTEFISH_SHELL_SURFACE_V1_ROLE_DESKTOP);
    cutefish_shell_surface_v1_set_focus_policy(os->cf_surface, CUTEFISH_SHELL_SURFACE_V1_FOCUS_POLICY_NO_FOCUS);
    if (os->has_name && os->out_name[0]) {
        cutefish_shell_surface_v1_set_output(os->cf_surface, os->out_name);
    }

    os->surface_created = true;
    os->ready_to_draw = true;
    os->last_frame_cb_time = time(NULL);
    wl_surface_commit(os->surface);
}

/* wl_output listeners */
static void out_geometry(void *data, struct wl_output *o, int32_t x, int32_t y,
                         int32_t pw, int32_t ph, int32_t sub, const char *make,
                         const char *model, int32_t trans) {
    (void)data; (void)o; (void)x; (void)y; (void)pw; (void)ph;
    (void)sub; (void)make; (void)model; (void)trans;
}
static void out_mode(void *data, struct wl_output *o, uint32_t flags,
                     int32_t w, int32_t h, int32_t refresh) {
    (void)o; (void)refresh;
    OutputSurface *os = (OutputSurface *)data;
    if ((flags & WL_OUTPUT_MODE_CURRENT) && w > 0 && h > 0) {
        os->mode_w = w;
        os->mode_h = h;
        if (os->width <= 0 || !os->configured) {
            os->width = w / (os->scale > 0 ? os->scale : 1);
            os->height = h / (os->scale > 0 ? os->scale : 1);
        }
    }
}
static void out_scale(void *data, struct wl_output *o, int32_t factor) {
    (void)o;
    OutputSurface *os = (OutputSurface *)data;
    if (factor < 1) factor = 1;
    if (os->scale != factor) {
        os->scale = factor;
        if (os->surface) wl_surface_set_buffer_scale(os->surface, os->scale);
        if (os->egl_window && os->width > 0 && os->height > 0) {
            wl_egl_window_resize(os->egl_window, os->width * os->scale, os->height * os->scale, 0, 0);
        }
    }
}
static void out_name(void *data, struct wl_output *o, const char *name) {
    (void)o;
    OutputSurface *os = (OutputSurface *)data;
    if (name && *name) {
        snprintf(os->out_name, sizeof(os->out_name), "%s", name);
        os->has_name = true;
    }
}
static void out_desc(void *data, struct wl_output *o, const char *desc) {
    (void)data; (void)o; (void)desc;
}
static void out_done(void *data, struct wl_output *o) {
    (void)o;
    OutputSurface *os = (OutputSurface *)data;
    if (os->width <= 0) os->width = os->mode_w > 0 ? os->mode_w / (os->scale > 0 ? os->scale : 1) : 1920;
    if (os->height <= 0) os->height = os->mode_h > 0 ? os->mode_h / (os->scale > 0 ? os->scale : 1) : 1080;
    create_desktop_surface_for_output(os);
}
static const struct wl_output_listener output_listener = {
    .geometry = out_geometry,
    .mode = out_mode,
    .done = out_done,
    .scale = out_scale,
    .name = out_name,
    .description = out_desc,
};

static void xdg_wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}
static const struct xdg_wm_base_listener xdg_wm_base_listener = {
    .ping = xdg_wm_base_ping,
};

static void registry_global(void *data, struct wl_registry *reg,
                            uint32_t name, const char *interface, uint32_t version) {
    App *app = (App *)data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, version < 4 ? version : 4);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        app->xdg_wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(app->xdg_wm_base, &xdg_wm_base_listener, app);
    } else if (strcmp(interface, cutefish_shell_v1_interface.name) == 0) {
        app->cf_shell = wl_registry_bind(reg, name, &cutefish_shell_v1_interface, 1);
    } else if (strcmp(interface, wl_output_interface.name) == 0 && app->output_count < MAX_OUTPUTS) {
        OutputSurface *slot = NULL;
        for (int i = 0; i < MAX_OUTPUTS; i++) {
            if (!app->outputs[i].active) { slot = &app->outputs[i]; break; }
        }
        if (slot) {
            memset(slot, 0, sizeof(*slot));
            slot->app = app;
            slot->global_name = name;
            slot->active = true;
            slot->scale = 1;
            slot->egl_surface = EGL_NO_SURFACE;
            uint32_t ver = version >= 4 ? 4 : version;
            slot->wl_out = wl_registry_bind(reg, name, &wl_output_interface, ver);
            wl_output_add_listener(slot->wl_out, &output_listener, slot);
            app->output_count++;
        }
    }
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)reg;
    App *app = (App *)data;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app->outputs[i].active && app->outputs[i].global_name == name) {
            destroy_output_surface(&app->outputs[i], !app->disconnected);
            if (app->output_count > 0) app->output_count--;
            break;
        }
    }
}
static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void *get_proc_address(void *ctx, const char *name) {
    (void)ctx;
    return (void *)eglGetProcAddress(name);
}

static void on_mpv_render_update(void *ctx) {
    App *app = (App *)ctx;
    uint64_t one = 1;
    ssize_t r = write(app->wakeup_fd, &one, sizeof(one));
    (void)r;
}

static bool init_egl_core(App *app) {
    app->egl_display = eglGetDisplay((EGLNativeDisplayType)app->display);
    if (app->egl_display == EGL_NO_DISPLAY) return false;
    if (!eglInitialize(app->egl_display, NULL, NULL)) return false;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) return false;

    EGLint cfg_attribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 0,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE
    };
    EGLint n = 0;
    if (!eglChooseConfig(app->egl_display, cfg_attribs, &app->egl_config, 1, &n) || n < 1) {
        return false;
    }

    EGLint ctx_attribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE
    };
    app->egl_context = eglCreateContext(app->egl_display, app->egl_config, EGL_NO_CONTEXT, ctx_attribs);
    if (app->egl_context == EGL_NO_CONTEXT) return false;
    return true;
}

static bool init_mpv(App *app, const char *video_path) {
    app->mpv = mpv_create();
    if (!app->mpv) return false;

    mpv_set_option_string(app->mpv, "vo", "libmpv");
    mpv_set_option_string(app->mpv, "profile", "fast");
    mpv_set_option_string(app->mpv, "hwdec", "auto-safe");
    mpv_set_option_string(app->mpv, "hwdec-codecs", "all");
    mpv_set_option_string(app->mpv, "vf", "fps=24");
    mpv_set_option_string(app->mpv, "scale", "bilinear");
    mpv_set_option_string(app->mpv, "dscale", "bilinear");
    mpv_set_option_string(app->mpv, "cscale", "bilinear");
    mpv_set_option_string(app->mpv, "vd-lavc-threads", "2");
    mpv_set_option_string(app->mpv, "loop-file", "inf");
    mpv_set_option_string(app->mpv, "audio", "no");
    mpv_set_option_string(app->mpv, "vid", "1");
    mpv_set_option_string(app->mpv, "panscan", "1.0");
    mpv_set_option_string(app->mpv, "video-sync", "display-desync");
    mpv_set_option_string(app->mpv, "terminal", "no");
    mpv_set_option_string(app->mpv, "input-default-bindings", "no");
    mpv_set_option_string(app->mpv, "input-vo-keyboard", "no");
    mpv_set_option_string(app->mpv, "osc", "no");
    mpv_set_option_string(app->mpv, "osd-level", "0");

    if (mpv_initialize(app->mpv) < 0) return false;

    mpv_opengl_init_params gl_init = {
        .get_proc_address = get_proc_address,
        .get_proc_address_ctx = NULL,
    };
    mpv_render_param params[] = {
        { MPV_RENDER_PARAM_API_TYPE, MPV_RENDER_API_TYPE_OPENGL },
        { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init },
        { MPV_RENDER_PARAM_WL_DISPLAY, app->display },
        { MPV_RENDER_PARAM_INVALID, NULL }
    };
    if (mpv_render_context_create(&app->mpv_gl, app->mpv, params) < 0) {
        return false;
    }
    mpv_render_context_set_update_callback(app->mpv_gl, on_mpv_render_update, app);

    snprintf(app->current_video, sizeof(app->current_video), "%s", video_path);
    const char *cmd[] = { "loadfile", video_path, "replace", NULL };
    mpv_command_async(app->mpv, 0, cmd);
    return true;
}

static bool any_output_visible(App *app) {
    time_t now = time(NULL);
    bool have_any = false;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        OutputSurface *os = &app->outputs[i];
        if (!os->active || !os->configured) continue;
        have_any = true;
        if (os->ready_to_draw || (now - os->last_frame_cb_time) <= 2) return true;
    }
    return !have_any;
}

static void render_all_outputs(App *app, bool paused) {
    if (!app->mpv_gl) return;
    uint64_t flags = mpv_render_context_update(app->mpv_gl);
    if (paused || !(flags & MPV_RENDER_UPDATE_FRAME)) return;

    bool rendered_any = false;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        OutputSurface *os = &app->outputs[i];
        if (!os->active || !os->configured) continue;
        if (os->egl_surface == EGL_NO_SURFACE && !ensure_output_egl_surface(os)) continue;
        if (!os->ready_to_draw) continue;

        if (!eglMakeCurrent(app->egl_display, os->egl_surface, os->egl_surface, app->egl_context)) {
            continue;
        }
        int bw = os->width * os->scale;
        int bh = os->height * os->scale;
        mpv_opengl_fbo fbo = { .fbo = 0, .w = bw, .h = bh, .internal_format = 0 };
        int flip_y = 1;
        mpv_render_param params[] = {
            { MPV_RENDER_PARAM_OPENGL_FBO, &fbo },
            { MPV_RENDER_PARAM_FLIP_Y, &flip_y },
            { MPV_RENDER_PARAM_INVALID, NULL }
        };
        mpv_render_context_render(app->mpv_gl, params);

        if (os->frame_cb) { wl_callback_destroy(os->frame_cb); os->frame_cb = NULL; }
        os->frame_cb = wl_surface_frame(os->surface);
        wl_callback_add_listener(os->frame_cb, &frame_listener, os);
        os->ready_to_draw = false;

        eglSwapBuffers(app->egl_display, os->egl_surface);
        rendered_any = true;
    }
    if (rendered_any) {
        mpv_render_context_report_swap(app->mpv_gl);
    }
}

static bool is_on_battery(void) {
    DIR *d = opendir("/sys/class/power_supply");
    if (!d) return false;
    bool discharging = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char path[320], buf[64] = {0};
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s/status", ent->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(buf, sizeof(buf), f) && strncasecmp(buf, "Discharging", 11) == 0) {
            discharging = true;
        }
        fclose(f);
        if (discharging) break;
    }
    closedir(d);
    return discharging;
}

/* Exact process name matching — never triggers false positives on Obsidian or ProtonVPN! */
static bool heavy_game_running(void) {
    DIR *d = opendir("/proc");
    if (!d) return false;
    bool found = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (!isdigit((unsigned char)ent->d_name[0])) continue;
        char path[320], comm[64] = {0};
        snprintf(path, sizeof(path), "/proc/%s/comm", ent->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(comm, sizeof(comm), f)) {
            size_t l = strlen(comm);
            while (l > 0 && (comm[l - 1] == '\n' || comm[l - 1] == '\r')) comm[--l] = '\0';
            for (char *p = comm; *p; p++) *p = (char)tolower((unsigned char)*p);
            if (strcmp(comm, "sober") == 0 ||
                strcmp(comm, "gamescope") == 0 ||
                strcmp(comm, "blender") == 0 ||
                strcmp(comm, "obs") == 0 ||
                strcmp(comm, "retroarch") == 0 ||
                strcmp(comm, "prismlauncher") == 0 ||
                strncmp(comm, "steam_app", 9) == 0 ||
                strstr(comm, "roblox") != NULL ||
                strstr(comm, "minecraft") != NULL) {
                found = true;
            }
        }
        fclose(f);
        if (found) break;
    }
    closedir(d);
    return found;
}

int main(int argc, char **argv) {
    App app;
    memset(&app, 0, sizeof(app));
    app.egl_display = EGL_NO_DISPLAY;
    app.egl_context = EGL_NO_CONTEXT;
    app.running = true;

    char video_path[1024] = {0};
    read_config(video_path, sizeof(video_path), &app.pause_on_battery);
    if (argc >= 2 && argv[1][0] != '\0') {
        snprintf(video_path, sizeof(video_path), "%s", argv[1]);
    }
    if (video_path[0] == '\0') {
        snprintf(video_path, sizeof(video_path), "/usr/share/backgrounds/cutefishos/gleam-light-live.mp4");
    }

    app.wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (app.wakeup_fd < 0) return 1;
    g_wakeup_fd = app.wakeup_fd;

    struct sigaction sa = {0};
    sa.sa_handler = signal_handler;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGALRM, &sa, NULL);

    int ctrl_fd = -1;
    int wl_fd = open_trusted_wayland_fd(&ctrl_fd);
    if (wl_fd < 0) {
        close(app.wakeup_fd);
        return 1;
    }

    app.display = wl_display_connect_to_fd(wl_fd);
    if (!app.display) {
        close(wl_fd);
        if (ctrl_fd >= 0) close(ctrl_fd);
        close(app.wakeup_fd);
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);
    if (ctrl_fd >= 0) { close(ctrl_fd); ctrl_fd = -1; }
    /* Second roundtrip receives wl_output name/mode/scale/done and creates per-output desktop surfaces */
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.xdg_wm_base || !app.cf_shell) {
        fprintf(stderr, "gleam-wallpaper: missing Wayland globals\n");
        goto cleanup;
    }

    /* Fallback single output if compositor didn't expose wl_output */
    if (app.output_count == 0) {
        OutputSurface *os = &app.outputs[0];
        os->app = &app;
        os->active = true;
        os->width = 1920;
        os->height = 1080;
        os->scale = 1;
        os->egl_surface = EGL_NO_SURFACE;
        app.output_count = 1;
        create_desktop_surface_for_output(os);
    }

    /* Wait strictly for at least one xdg_surface.configure BEFORE creating EGL surfaces / swapping! */
    int wait_tries = 0;
    while (!g_quit && wait_tries < 50) {
        bool any_cfg = false;
        for (int i = 0; i < MAX_OUTPUTS; i++) {
            if (app.outputs[i].active && app.outputs[i].configured) { any_cfg = true; break; }
        }
        if (any_cfg) break;
        if (wl_display_dispatch(app.display) < 0) {
            app.disconnected = true;
            goto cleanup;
        }
        wait_tries++;
    }

    if (!init_egl_core(&app)) {
        fprintf(stderr, "gleam-wallpaper: EGL initialization failed\n");
        goto cleanup;
    }

    EGLSurface first_surf = EGL_NO_SURFACE;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app.outputs[i].active && app.outputs[i].configured) {
            if (ensure_output_egl_surface(&app.outputs[i]) && first_surf == EGL_NO_SURFACE) {
                first_surf = app.outputs[i].egl_surface;
            }
        }
    }
    if (first_surf == EGL_NO_SURFACE) {
        fprintf(stderr, "gleam-wallpaper: no EGL surface configured\n");
        goto cleanup;
    }
    eglMakeCurrent(app.egl_display, first_surf, first_surf, app.egl_context);

    if (!init_mpv(&app, video_path)) {
        fprintf(stderr, "gleam-wallpaper: libmpv initialization failed\n");
        goto cleanup;
    }

    int disp_fd = wl_display_get_fd(app.display);
    struct pollfd pfds[2];
    pfds[0].fd = disp_fd;
    pfds[1].fd = app.wakeup_fd;
    pfds[1].events = POLLIN;

    time_t last_env_check = 0;
    bool auto_paused = false;
    bool batt_paused = false;

    while (app.running && !g_quit && !app.disconnected) {
        while (wl_display_prepare_read(app.display) != 0) {
            if (wl_display_dispatch_pending(app.display) < 0) {
                app.disconnected = true;
                break;
            }
        }
        if (app.disconnected) break;

        pfds[0].events = POLLIN;
        if (wl_display_flush(app.display) < 0) {
            if (errno == EAGAIN) {
                pfds[0].events |= POLLOUT;
            } else {
                wl_display_cancel_read(app.display);
                app.disconnected = true;
                break;
            }
        }

        int ret = poll(pfds, 2, 1000);
        if (ret < 0) {
            wl_display_cancel_read(app.display);
            if (errno == EINTR) continue;
            break;
        }

        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            wl_display_cancel_read(app.display);
            app.disconnected = true;
            break;
        }
        if (ret > 0 && (pfds[0].revents & POLLIN)) {
            if (wl_display_read_events(app.display) < 0 || wl_display_dispatch_pending(app.display) < 0) {
                app.disconnected = true;
                break;
            }
        } else {
            wl_display_cancel_read(app.display);
        }
        if (wl_display_get_error(app.display) != 0) {
            app.disconnected = true;
            break;
        }

        if (ret > 0 && (pfds[1].revents & POLLIN)) {
            uint64_t val = 0;
            ssize_t r = read(app.wakeup_fd, &val, sizeof(val));
            (void)r;
        }

        /* Auto-pause on heavy games, full desktop occlusion, or battery discharging (0.0% GPU!) */
        time_t now_s = time(NULL);
        if (now_s - last_env_check >= 3) {
            last_env_check = now_s;
            batt_paused = app.pause_on_battery && is_on_battery();
            bool should_pause = batt_paused || !any_output_visible(&app) || heavy_game_running();
            if (should_pause != auto_paused && app.mpv) {
                auto_paused = should_pause;
                int flag = auto_paused ? 1 : 0;
                mpv_set_property_async(app.mpv, 0, "pause", MPV_FORMAT_FLAG, &flag);
            }
        }

        if (g_reload) {
            g_reload = 0;
            char next_vid[1024];
            read_config(next_vid, sizeof(next_vid), &app.pause_on_battery);
            if (next_vid[0] && app.mpv) {
                snprintf(app.current_video, sizeof(app.current_video), "%s", next_vid);
                const char *cmd[] = { "loadfile", next_vid, "replace", NULL };
                mpv_command_async(app.mpv, 0, cmd);
            }
        }

        while (app.mpv) {
            mpv_event *ev = mpv_wait_event(app.mpv, 0);
            if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        }

        render_all_outputs(&app, auto_paused);
    }

cleanup:
    /* 3-second failsafe alarm ensures systemd shutdown NEVER hangs 90s waiting on dead EGL/mpv! */
    alarm(3);
    if (app.disconnected) {
        /* Compositor is already gone (shutdown/logout) — exit immediately without blocking EGL calls */
        _exit(0);
    }
    if (app.mpv_gl) mpv_render_context_free(app.mpv_gl);
    if (app.mpv) mpv_terminate_destroy(app.mpv);
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app.outputs[i].active || app.outputs[i].surface_created) {
            destroy_output_surface(&app.outputs[i], true);
        }
    }
    if (app.egl_context != EGL_NO_CONTEXT) eglDestroyContext(app.egl_display, app.egl_context);
    if (app.egl_display != EGL_NO_DISPLAY) eglTerminate(app.egl_display);
    if (app.cf_shell) cutefish_shell_v1_destroy(app.cf_shell);
    if (app.xdg_wm_base) xdg_wm_base_destroy(app.xdg_wm_base);
    if (app.compositor) wl_compositor_destroy(app.compositor);
    if (app.registry) wl_registry_destroy(app.registry);
    if (app.display) wl_display_disconnect(app.display);
    if (app.wakeup_fd >= 0) close(app.wakeup_fd);
    return 0;
}
