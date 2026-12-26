/*
 * gleam-wallpaper-daemon.c
 * Native Wayland + EGL + libmpv hardware-accelerated video wallpaper engine
 * for GleamOS 1.0 (cutefish-compositor).
 *
 * Connects to $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY-shell.control via SCM_RIGHTS
 * to bind cutefish_shell_v1 and map a ROLE_DESKTOP, NO_FOCUS surface directly
 * behind all application windows, dock, menu bar, and Spotlight liquid glass.
 *
 * Live reload: send SIGUSR1 after updating ~/.config/gleam/wallpaper.conf
 * (or pass a video path directly on argv[1]).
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

typedef struct {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct xdg_wm_base *xdg_wm_base;
    struct cutefish_shell_v1 *cf_shell;

    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *xdg_toplevel;
    struct cutefish_shell_surface_v1 *cf_surface;
    struct wl_egl_window *egl_window;

    EGLDisplay egl_display;
    EGLConfig egl_config;
    EGLContext egl_context;
    EGLSurface egl_surface;

    mpv_handle *mpv;
    mpv_render_context *mpv_gl;

    int width;
    int height;
    int scale;
    bool configured;
    bool running;
    int wakeup_fd;
    char current_video[1024];
} App;

static volatile sig_atomic_t g_quit = 0;
static volatile sig_atomic_t g_reload = 0;
static int g_wakeup_fd = -1;

static void signal_handler(int sig) {
    if (sig == SIGUSR1) {
        g_reload = 1;
    } else {
        g_quit = 1;
    }
    if (g_wakeup_fd >= 0) {
        uint64_t one = 1;
        ssize_t r = write(g_wakeup_fd, &one, sizeof(one));
        (void)r;
    }
}

/* Open a trusted Wayland connection via cutefish-compositor's shell control socket */
static int open_trusted_wayland_fd(void) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    const char *wdisp = getenv("WAYLAND_DISPLAY");
    if (!runtime || !*runtime) runtime = "/run/user/1000";
    if (!wdisp || !*wdisp) wdisp = "cutefish-0";

    char ctrl_path[256];
    snprintf(ctrl_path, sizeof(ctrl_path), "%s/%s-shell.control", runtime, wdisp);

    int ctrl = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (ctrl < 0) return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, ctrl_path, sizeof(addr.sun_path) - 1);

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
    /* Keep ctrl open for a brief moment so compositor reads it, then close */
    usleep(30000);
    close(ctrl);
    return sv[0];
}

static void read_video_from_config(char *out, size_t out_sz) {
    out[0] = '\0';
    const char *home = getenv("HOME");
    if (!home) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/gleam/wallpaper.conf", home);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "video=", 6) == 0) {
            char *v = line + 6;
            size_t len = strlen(v);
            while (len > 0 && (v[len - 1] == '\n' || v[len - 1] == '\r')) v[--len] = '\0';
            snprintf(out, out_sz, "%s", v);
            break;
        }
    }
    fclose(f);
}

/* Wayland listeners */
static void xdg_wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}
static const struct xdg_wm_base_listener xdg_wm_base_listener = {
    .ping = xdg_wm_base_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    App *app = (App *)data;
    xdg_surface_ack_configure(xs, serial);
    app->configured = true;
}
static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

static void xdg_toplevel_configure(void *data, struct xdg_toplevel *tl,
                                   int32_t width, int32_t height, struct wl_array *states) {
    (void)tl; (void)states;
    App *app = (App *)data;
    if (width > 0 && height > 0) {
        if (width != app->width || height != app->height) {
            app->width = width;
            app->height = height;
            if (app->egl_window) {
                wl_egl_window_resize(app->egl_window, app->width * app->scale, app->height * app->scale, 0, 0);
            }
        }
    }
}
static void xdg_toplevel_close(void *data, struct xdg_toplevel *tl) {
    (void)tl;
    App *app = (App *)data;
    app->running = false;
}
static const struct xdg_toplevel_listener xdg_toplevel_listener = {
    .configure = xdg_toplevel_configure,
    .close = xdg_toplevel_close,
};

static void cf_shell_work_area(void *data, struct cutefish_shell_surface_v1 *s,
                               int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)data; (void)s; (void)x; (void)y; (void)w; (void)h;
}
static const struct cutefish_shell_surface_v1_listener cf_shell_surface_listener = {
    .work_area = cf_shell_work_area,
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
    }
}
static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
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

static bool init_egl(App *app) {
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

    app->egl_window = wl_egl_window_create(app->surface, app->width * app->scale, app->height * app->scale);
    if (!app->egl_window) return false;

    app->egl_surface = eglCreateWindowSurface(app->egl_display, app->egl_config,
                                              (EGLNativeWindowType)app->egl_window, NULL);
    if (app->egl_surface == EGL_NO_SURFACE) return false;

    if (!eglMakeCurrent(app->egl_display, app->egl_surface, app->egl_surface, app->egl_context)) {
        return false;
    }
    eglSwapInterval(app->egl_display, 1);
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
    mpv_set_option_string(app->mpv, "video-sync", "audio");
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

static void render_frame(App *app) {
    if (!app->mpv_gl || !app->configured) return;
    uint64_t flags = mpv_render_context_update(app->mpv_gl);
    if (!(flags & MPV_RENDER_UPDATE_FRAME)) return;

    int w = app->width * app->scale;
    int h = app->height * app->scale;
    mpv_opengl_fbo fbo = {
        .fbo = 0,
        .w = w,
        .h = h,
        .internal_format = 0,
    };
    int flip_y = 1;
    mpv_render_param params[] = {
        { MPV_RENDER_PARAM_OPENGL_FBO, &fbo },
        { MPV_RENDER_PARAM_FLIP_Y, &flip_y },
        { MPV_RENDER_PARAM_INVALID, NULL }
    };
    mpv_render_context_render(app->mpv_gl, params);
    eglSwapBuffers(app->egl_display, app->egl_surface);
    mpv_render_context_report_swap(app->mpv_gl);
}

static bool heavy_game_running(void) {
    DIR *d = opendir("/proc");
    if (!d) return false;
    bool found = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (!isdigit((unsigned char)ent->d_name[0])) continue;
        char path[64], comm[64] = {0};
        snprintf(path, sizeof(path), "/proc/%s/comm", ent->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(comm, sizeof(comm), f)) {
            for (char *p = comm; *p; p++) *p = (char)tolower((unsigned char)*p);
            if (strstr(comm, "sober") || strstr(comm, "roblox") ||
                strstr(comm, "wineserver") || strstr(comm, "gamescope") ||
                strstr(comm, "waydroid") || strstr(comm, "blender") ||
                strstr(comm, "obs") || strstr(comm, "minecraft") ||
                strstr(comm, "prismlauncher") || strstr(comm, "retroarch") ||
                strstr(comm, "steam_app") || strstr(comm, "proton")) {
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
    app.width = 1920;
    app.height = 1080;
    app.scale = 1;
    app.running = true;

    char video_path[1024] = {0};
    if (argc >= 2 && argv[1][0] != '\0') {
        snprintf(video_path, sizeof(video_path), "%s", argv[1]);
    } else {
        read_video_from_config(video_path, sizeof(video_path));
    }
    if (video_path[0] == '\0') {
        snprintf(video_path, sizeof(video_path), "/usr/share/backgrounds/cutefishos/gleam-light-live.mp4");
    }

    app.wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    g_wakeup_fd = app.wakeup_fd;

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGUSR1, signal_handler);

    int wl_fd = open_trusted_wayland_fd();
    if (wl_fd < 0) {
        fprintf(stderr, "gleam-wallpaper: could not connect to cutefish shell control socket\n");
        return 1;
    }

    app.display = wl_display_connect_to_fd(wl_fd);
    if (!app.display) {
        fprintf(stderr, "gleam-wallpaper: wl_display_connect_to_fd failed\n");
        close(wl_fd);
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.xdg_wm_base || !app.cf_shell) {
        fprintf(stderr, "gleam-wallpaper: missing Wayland globals (compositor=%p xdg=%p cf_shell=%p)\n",
                (void *)app.compositor, (void *)app.xdg_wm_base, (void *)app.cf_shell);
        return 1;
    }

    app.surface = wl_compositor_create_surface(app.compositor);
    /* Empty input region so pointer clicks pass right through or don't capture anything */
    struct wl_region *empty = wl_compositor_create_region(app.compositor);
    wl_surface_set_input_region(app.surface, empty);
    wl_region_destroy(empty);

    app.xdg_surface = xdg_wm_base_get_xdg_surface(app.xdg_wm_base, app.surface);
    xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, &app);
    app.xdg_toplevel = xdg_surface_get_toplevel(app.xdg_surface);
    xdg_toplevel_add_listener(app.xdg_toplevel, &xdg_toplevel_listener, &app);
    xdg_toplevel_set_app_id(app.xdg_toplevel, "gleam-wallpaper");
    xdg_toplevel_set_title(app.xdg_toplevel, "GleamOS Live Wallpaper");

    /* Attach trusted Cutefish desktop role BEFORE first commit */
    app.cf_surface = cutefish_shell_v1_get_shell_surface(app.cf_shell, app.surface);
    cutefish_shell_surface_v1_add_listener(app.cf_surface, &cf_shell_surface_listener, &app);
    cutefish_shell_surface_v1_set_role(app.cf_surface, CUTEFISH_SHELL_SURFACE_V1_ROLE_DESKTOP);
    cutefish_shell_surface_v1_set_focus_policy(app.cf_surface, CUTEFISH_SHELL_SURFACE_V1_FOCUS_POLICY_NO_FOCUS);

    wl_surface_commit(app.surface);
    wl_display_roundtrip(app.display);

    if (!init_egl(&app)) {
        fprintf(stderr, "gleam-wallpaper: EGL initialization failed\n");
        return 1;
    }

    if (!init_mpv(&app, video_path)) {
        fprintf(stderr, "gleam-wallpaper: libmpv initialization failed\n");
        return 1;
    }

    /* Draw initial black frame cleanly to map the desktop surface */
    glClearColor(0.04f, 0.05f, 0.08f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    eglSwapBuffers(app.egl_display, app.egl_surface);

    int disp_fd = wl_display_get_fd(app.display);
    struct pollfd pfds[2];
    pfds[0].fd = disp_fd;
    pfds[0].events = POLLIN;
    pfds[1].fd = app.wakeup_fd;
    pfds[1].events = POLLIN;

    time_t last_game_check = 0;
    bool auto_paused = false;

    while (app.running && !g_quit) {
        while (wl_display_prepare_read(app.display) != 0) {
            wl_display_dispatch_pending(app.display);
        }
        wl_display_flush(app.display);

        int ret = poll(pfds, 2, 1000);
        if (ret > 0 && (pfds[0].revents & POLLIN)) {
            wl_display_read_events(app.display);
            wl_display_dispatch_pending(app.display);
        } else {
            wl_display_cancel_read(app.display);
        }

        if (ret > 0 && (pfds[1].revents & POLLIN)) {
            uint64_t val = 0;
            ssize_t r = read(app.wakeup_fd, &val, sizeof(val));
            (void)r;
        }

        /* Auto-pause live wallpaper whenever a game or heavy 3D app is active (0.0% wallpaper GPU!) */
        time_t now_s = time(NULL);
        if (now_s - last_game_check >= 2) {
            last_game_check = now_s;
            bool should_pause = heavy_game_running();
            if (should_pause != auto_paused && app.mpv) {
                auto_paused = should_pause;
                int flag = auto_paused ? 1 : 0;
                mpv_set_property_async(app.mpv, 0, "pause", MPV_FORMAT_FLAG, &flag);
            }
        }

        if (g_reload) {
            g_reload = 0;
            char next_vid[1024];
            read_video_from_config(next_vid, sizeof(next_vid));
            if (next_vid[0] && strcmp(next_vid, app.current_video) != 0) {
                snprintf(app.current_video, sizeof(app.current_video), "%s", next_vid);
                const char *cmd[] = { "loadfile", next_vid, "replace", NULL };
                mpv_command_async(app.mpv, 0, cmd);
            }
        }

        /* Drain mpv event queue */
        while (app.mpv) {
            mpv_event *ev = mpv_wait_event(app.mpv, 0);
            if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        }

        if (!auto_paused) {
            render_frame(&app);
        }
    }

    if (app.mpv_gl) mpv_render_context_free(app.mpv_gl);
    if (app.mpv) mpv_terminate_destroy(app.mpv);
    if (app.egl_surface) eglDestroySurface(app.egl_display, app.egl_surface);
    if (app.egl_context) eglDestroyContext(app.egl_display, app.egl_context);
    if (app.egl_display) eglTerminate(app.egl_display);
    if (app.egl_window) wl_egl_window_destroy(app.egl_window);
    if (app.cf_surface) cutefish_shell_surface_v1_destroy(app.cf_surface);
    if (app.xdg_toplevel) xdg_toplevel_destroy(app.xdg_toplevel);
    if (app.xdg_surface) xdg_surface_destroy(app.xdg_surface);
    if (app.surface) wl_surface_destroy(app.surface);
    if (app.display) wl_display_disconnect(app.display);
    close(app.wakeup_fd);
    return 0;
}
