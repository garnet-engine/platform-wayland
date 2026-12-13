#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-egl.h>
#include <xkbcommon/xkbcommon.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "xdg-shell-client-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

enum {
  GWL_EV_KEY = 1,
  GWL_EV_TEXT = 2,
  GWL_EV_MOUSE_MOVE = 3,
  GWL_EV_MOUSE_BUTTON = 4,
  GWL_EV_MOUSE_SCROLL = 5,
  GWL_EV_CURSOR_ENTER = 6,
  GWL_EV_FOCUS = 7,
  GWL_EV_RESIZE = 8,
  GWL_EV_DROP_URIS = 9,
  GWL_EV_CLOSE = 10
};

typedef struct gwl_event {
  int32_t kind;
  int32_t code;
  int32_t state;
  int32_t modifiers;
  float x, y, dx, dy;
  int32_t width, height, fb_width, fb_height;
  char text[128];
} gwl_event;

#define GWL_QUEUE_CAP 256

typedef struct gwl_window {
  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  struct wl_shm *shm;
  struct xdg_wm_base *wm_base;
  struct wl_seat *seat;
  struct wl_keyboard *keyboard;
  struct wl_pointer *pointer;
  struct wl_data_device_manager *data_mgr;
  struct wl_data_device *data_device;
  struct wl_data_offer *sel_offer;
  struct wl_data_offer *dnd_offer;
  struct wl_data_source *clip_source;
  char *clip_text;
  int sel_has_text;
  int dnd_has_uris;
  uint32_t last_serial;

  struct wl_surface *surface;
  struct xdg_surface *xdg_surface;
  struct xdg_toplevel *xdg_toplevel;
  struct wl_surface *cursor_surface;
  struct wl_cursor_theme *cursor_theme;
  uint32_t pointer_enter_serial;
  int cursor_shape;

  struct xkb_context *xkb_ctx;
  struct xkb_keymap *xkb_keymap;
  struct xkb_state *xkb_state;

  struct wl_egl_window *egl_window;
  EGLDisplay egl_display;
  EGLContext egl_context;
  EGLSurface egl_surface;
  int has_gl;

  int wake_fd;
  int width, height;
  int scale;
  int configured;
  int close_requested;
  int focused;
  int maximized;
  int modifiers;
  float mouse_x, mouse_y;
  float dnd_x, dnd_y;

  gwl_event queue[GWL_QUEUE_CAP];
  int q_head, q_tail;
  char *pending_drop_uris;
} gwl_window;

static char gwl_err[512] = "";

static void set_err(const char *msg) {
  snprintf(gwl_err, sizeof(gwl_err), "%s", msg ? msg : "Wayland error");
}

static void push_ev(gwl_window *w, const gwl_event *ev) {
  int next = (w->q_tail + 1) % GWL_QUEUE_CAP;
  if (next == w->q_head) return;
  w->queue[w->q_tail] = *ev;
  w->q_tail = next;
}

static int current_mods(gwl_window *w) {
  if (!w->xkb_state) return w->modifiers;
  int m = 0;
  if (xkb_state_mod_name_is_active(w->xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) m |= 1;
  if (xkb_state_mod_name_is_active(w->xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) m |= 2;
  if (xkb_state_mod_name_is_active(w->xkb_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) m |= 4;
  if (xkb_state_mod_name_is_active(w->xkb_state, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0) m |= 8;
  if (xkb_state_mod_name_is_active(w->xkb_state, XKB_MOD_NAME_CAPS, XKB_STATE_MODS_EFFECTIVE) > 0) m |= 16;
  if (xkb_state_mod_name_is_active(w->xkb_state, XKB_MOD_NAME_NUM, XKB_STATE_MODS_EFFECTIVE) > 0) m |= 32;
  w->modifiers = m;
  return m;
}

static void apply_cursor(gwl_window *w) {
  if (!w->pointer || !w->pointer_enter_serial) return;
  if (w->cursor_shape == 8) {
    wl_pointer_set_cursor(w->pointer, w->pointer_enter_serial, NULL, 0, 0);
    return;
  }
  if (!w->cursor_theme || !w->cursor_surface) return;
  const char *name = "left_ptr";
  switch (w->cursor_shape) {
  case 1: name = "hand2"; break;
  case 2: name = "xterm"; break;
  case 3: name = "crosshair"; break;
  case 4: name = "sb_h_double_arrow"; break;
  case 5: name = "sb_v_double_arrow"; break;
  case 6: name = "fleur"; break;
  case 7: name = "crossed_circle"; break;
  default: name = "left_ptr"; break;
  }
  struct wl_cursor *cur = wl_cursor_theme_get_cursor(w->cursor_theme, name);
  if (!cur && strcmp(name, "left_ptr") != 0) cur = wl_cursor_theme_get_cursor(w->cursor_theme, "left_ptr");
  if (!cur || cur->image_count == 0) return;
  struct wl_cursor_image *img = cur->images[0];
  struct wl_buffer *buf = wl_cursor_image_get_buffer(img);
  if (!buf) return;
  wl_surface_attach(w->cursor_surface, buf, 0, 0);
  wl_surface_damage(w->cursor_surface, 0, 0, (int32_t)img->width, (int32_t)img->height);
  wl_surface_commit(w->cursor_surface);
  wl_pointer_set_cursor(w->pointer, w->pointer_enter_serial, w->cursor_surface,
                        (int32_t)img->hotspot_x, (int32_t)img->hotspot_y);
}

/* xdg_wm_base */
static void wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
  (void)data;
  xdg_wm_base_pong(base, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

/* xdg_surface */
static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
  gwl_window *w = (gwl_window *)data;
  xdg_surface_ack_configure(xs, serial);
  w->configured = 1;
}
static const struct xdg_surface_listener xdg_surface_listener = { xdg_surface_configure };

/* xdg_toplevel */
static void toplevel_configure(void *data, struct xdg_toplevel *tl, int32_t width, int32_t height, struct wl_array *states) {
  (void)tl;
  gwl_window *w = (gwl_window *)data;
  int is_max = 0;
  if (states) {
    uint32_t *st;
    wl_array_for_each(st, states) {
      if (*st == XDG_TOPLEVEL_STATE_MAXIMIZED) is_max = 1;
    }
  }
  w->maximized = is_max;
  if (width > 0 && height > 0 && (width != w->width || height != w->height)) {
    w->width = width;
    w->height = height;
    int fb_w = w->width * w->scale;
    int fb_h = w->height * w->scale;
    if (w->egl_window) wl_egl_window_resize(w->egl_window, fb_w, fb_h, 0, 0);
    gwl_event ev = {0};
    ev.kind = GWL_EV_RESIZE;
    ev.width = w->width;
    ev.height = w->height;
    ev.fb_width = fb_w;
    ev.fb_height = fb_h;
    push_ev(w, &ev);
  }
}
static void toplevel_close(void *data, struct xdg_toplevel *tl) {
  (void)tl;
  gwl_window *w = (gwl_window *)data;
  w->close_requested = 1;
  gwl_event ev = {0};
  ev.kind = GWL_EV_CLOSE;
  push_ev(w, &ev);
}
static void toplevel_configure_bounds(void *data, struct xdg_toplevel *tl, int32_t width, int32_t height) {
  (void)data; (void)tl; (void)width; (void)height;
}
static void toplevel_wm_capabilities(void *data, struct xdg_toplevel *tl, struct wl_array *caps) {
  (void)data; (void)tl; (void)caps;
}
static const struct xdg_toplevel_listener toplevel_listener = {
  toplevel_configure, toplevel_close, toplevel_configure_bounds, toplevel_wm_capabilities
};

/* wl_keyboard */
static void kb_keymap(void *data, struct wl_keyboard *kb, uint32_t format, int32_t fd, uint32_t size) {
  (void)kb;
  gwl_window *w = (gwl_window *)data;
  if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { close(fd); return; }
  char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED) return;
  if (!w->xkb_ctx) w->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (w->xkb_state) { xkb_state_unref(w->xkb_state); w->xkb_state = NULL; }
  if (w->xkb_keymap) { xkb_keymap_unref(w->xkb_keymap); w->xkb_keymap = NULL; }
  w->xkb_keymap = xkb_keymap_new_from_string(w->xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
  munmap(map, size);
  if (w->xkb_keymap) w->xkb_state = xkb_state_new(w->xkb_keymap);
}
static void kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
  (void)kb; (void)surface; (void)keys;
  gwl_window *w = (gwl_window *)data;
  w->last_serial = serial;
  w->focused = 1;
  gwl_event ev = {0};
  ev.kind = GWL_EV_FOCUS;
  ev.state = 1;
  push_ev(w, &ev);
}
static void kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *surface) {
  (void)kb; (void)serial; (void)surface;
  gwl_window *w = (gwl_window *)data;
  w->focused = 0;
  gwl_event ev = {0};
  ev.kind = GWL_EV_FOCUS;
  ev.state = 0;
  push_ev(w, &ev);
}
static void kb_key(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
  (void)kb; (void)time;
  gwl_window *w = (gwl_window *)data;
  w->last_serial = serial;
  int mods = current_mods(w);
  gwl_event ev = {0};
  ev.kind = GWL_EV_KEY;
  ev.code = (int32_t)key;
  ev.state = state == WL_KEYBOARD_KEY_STATE_PRESSED ? 1 : 0;
  ev.modifiers = mods;
  push_ev(w, &ev);
  if (state == WL_KEYBOARD_KEY_STATE_PRESSED && w->xkb_state && !(mods & (2 | 8))) {
    char buf[128] = {0};
    int len = xkb_state_key_get_utf8(w->xkb_state, key + 8, buf, sizeof(buf));
    if (len > 0 && (unsigned char)buf[0] >= 32 && buf[0] != 127) {
      gwl_event tev = {0};
      tev.kind = GWL_EV_TEXT;
      memcpy(tev.text, buf, (size_t)len < sizeof(tev.text) - 1 ? (size_t)len : sizeof(tev.text) - 1);
      push_ev(w, &tev);
    }
  }
}
static void kb_modifiers(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t dep, uint32_t lat, uint32_t loc, uint32_t grp) {
  (void)kb; (void)serial;
  gwl_window *w = (gwl_window *)data;
  if (w->xkb_state) {
    xkb_state_update_mask(w->xkb_state, dep, lat, loc, 0, 0, grp);
    current_mods(w);
  }
}
static void kb_repeat_info(void *data, struct wl_keyboard *kb, int32_t rate, int32_t delay) {
  (void)data; (void)kb; (void)rate; (void)delay;
}
static const struct wl_keyboard_listener kb_listener = {
  kb_keymap, kb_enter, kb_leave, kb_key, kb_modifiers, kb_repeat_info
};

/* wl_pointer */
static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t sx, wl_fixed_t sy) {
  (void)p; (void)s;
  gwl_window *w = (gwl_window *)data;
  w->pointer_enter_serial = serial;
  w->last_serial = serial;
  w->mouse_x = (float)wl_fixed_to_double(sx);
  w->mouse_y = (float)wl_fixed_to_double(sy);
  apply_cursor(w);
  gwl_event ev = {0};
  ev.kind = GWL_EV_CURSOR_ENTER;
  ev.state = 1;
  push_ev(w, &ev);
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
  (void)p; (void)serial; (void)s;
  gwl_window *w = (gwl_window *)data;
  gwl_event ev = {0};
  ev.kind = GWL_EV_CURSOR_ENTER;
  ev.state = 0;
  push_ev(w, &ev);
}
static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
  (void)p; (void)time;
  gwl_window *w = (gwl_window *)data;
  float nx = (float)wl_fixed_to_double(sx);
  float ny = (float)wl_fixed_to_double(sy);
  gwl_event ev = {0};
  ev.kind = GWL_EV_MOUSE_MOVE;
  ev.x = nx; ev.y = ny;
  ev.dx = nx - w->mouse_x;
  ev.dy = ny - w->mouse_y;
  w->mouse_x = nx; w->mouse_y = ny;
  push_ev(w, &ev);
}
static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
  (void)p; (void)time;
  gwl_window *w = (gwl_window *)data;
  w->last_serial = serial;
  gwl_event ev = {0};
  ev.kind = GWL_EV_MOUSE_BUTTON;
  ev.code = (int32_t)button;
  ev.state = state == WL_POINTER_BUTTON_STATE_PRESSED ? 1 : 0;
  ev.modifiers = current_mods(w);
  ev.x = w->mouse_x; ev.y = w->mouse_y;
  push_ev(w, &ev);
}
static void ptr_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {
  (void)p; (void)time;
  gwl_window *w = (gwl_window *)data;
  float v = (float)(wl_fixed_to_double(value) / 10.0);
  gwl_event ev = {0};
  ev.kind = GWL_EV_MOUSE_SCROLL;
  ev.x = w->mouse_x; ev.y = w->mouse_y;
  if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) ev.dx = -v; else ev.dy = -v;
  push_ev(w, &ev);
}
static void ptr_frame(void *data, struct wl_pointer *p) { (void)data; (void)p; }
static void ptr_axis_source(void *data, struct wl_pointer *p, uint32_t src) { (void)data; (void)p; (void)src; }
static void ptr_axis_stop(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis) { (void)data; (void)p; (void)time; (void)axis; }
static void ptr_axis_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t disc) { (void)data; (void)p; (void)axis; (void)disc; }
static const struct wl_pointer_listener ptr_listener = {
  ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete
};

/* wl_data_offer / wl_data_device (clipboard & file drops) */
static void offer_mime(void *data, struct wl_data_offer *offer, const char *mime) {
  gwl_window *w = (gwl_window *)data;
  if (offer == w->sel_offer && (strcmp(mime, "text/plain;charset=utf-8") == 0 || strcmp(mime, "UTF8_STRING") == 0)) {
    w->sel_has_text = 1;
  }
  if (offer == w->dnd_offer && strcmp(mime, "text/uri-list") == 0) {
    w->dnd_has_uris = 1;
  }
}
static void offer_actions(void *data, struct wl_data_offer *o, uint32_t a) { (void)data; (void)o; (void)a; }
static void offer_action(void *data, struct wl_data_offer *o, uint32_t a) { (void)data; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_listener = { offer_mime, offer_actions, offer_action };

static char *read_offer_pipe(gwl_window *w, struct wl_data_offer *offer, const char *mime) {
  int fds[2];
  if (pipe(fds) != 0) return NULL;
  wl_data_offer_receive(offer, mime, fds[1]);
  close(fds[1]);
  wl_display_flush(w->display);
  size_t cap = 4096, len = 0;
  char *buf = malloc(cap);
  if (!buf) { close(fds[0]); return NULL; }
  struct pollfd pfd = { fds[0], POLLIN, 0 };
  while (poll(&pfd, 1, 500) > 0) {
    if (len + 1024 >= cap) {
      cap *= 2;
      char *nb = realloc(buf, cap);
      if (!nb) { free(buf); close(fds[0]); return NULL; }
      buf = nb;
    }
    ssize_t n = read(fds[0], buf + len, cap - len - 1);
    if (n <= 0) break;
    len += (size_t)n;
  }
  close(fds[0]);
  buf[len] = '\0';
  return buf;
}

static void dd_offer(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
  (void)dd;
  gwl_window *w = (gwl_window *)data;
  wl_data_offer_add_listener(offer, &offer_listener, w);
}
static void dd_enter(void *data, struct wl_data_device *dd, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer) {
  (void)dd; (void)s;
  gwl_window *w = (gwl_window *)data;
  w->dnd_offer = offer;
  w->dnd_has_uris = 1;
  w->dnd_x = (float)wl_fixed_to_double(x);
  w->dnd_y = (float)wl_fixed_to_double(y);
  if (offer) wl_data_offer_accept(offer, serial, "text/uri-list");
}
static void dd_leave(void *data, struct wl_data_device *dd) {
  (void)dd;
  gwl_window *w = (gwl_window *)data;
  w->dnd_offer = NULL;
  w->dnd_has_uris = 0;
}
static void dd_motion(void *data, struct wl_data_device *dd, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
  (void)dd; (void)time;
  gwl_window *w = (gwl_window *)data;
  w->dnd_x = (float)wl_fixed_to_double(x);
  w->dnd_y = (float)wl_fixed_to_double(y);
}
static void dd_drop(void *data, struct wl_data_device *dd) {
  (void)dd;
  gwl_window *w = (gwl_window *)data;
  if (!w->dnd_offer || !w->dnd_has_uris) return;
  char *uris = read_offer_pipe(w, w->dnd_offer, "text/uri-list");
  if (uris) {
    free(w->pending_drop_uris);
    w->pending_drop_uris = uris;
    gwl_event ev = {0};
    ev.kind = GWL_EV_DROP_URIS;
    ev.x = w->dnd_x; ev.y = w->dnd_y;
    push_ev(w, &ev);
  }
}
static void dd_selection(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
  (void)dd;
  gwl_window *w = (gwl_window *)data;
  if (w->sel_offer && w->sel_offer != offer) wl_data_offer_destroy(w->sel_offer);
  w->sel_offer = offer;
  w->sel_has_text = offer ? 1 : 0;
}
static const struct wl_data_device_listener dd_listener = {
  dd_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection
};

static void ds_target(void *data, struct wl_data_source *s, const char *mime) { (void)data; (void)s; (void)mime; }
static void ds_send(void *data, struct wl_data_source *s, const char *mime, int32_t fd) {
  (void)s; (void)mime;
  gwl_window *w = (gwl_window *)data;
  if (w->clip_text) {
    ssize_t ignored = write(fd, w->clip_text, strlen(w->clip_text));
    (void)ignored;
  }
  close(fd);
}
static void ds_cancelled(void *data, struct wl_data_source *s) {
  gwl_window *w = (gwl_window *)data;
  if (w->clip_source == s) w->clip_source = NULL;
  wl_data_source_destroy(s);
}
static const struct wl_data_source_listener ds_listener = { ds_target, ds_send, ds_cancelled, NULL, NULL, NULL };

/* wl_seat */
static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
  gwl_window *w = (gwl_window *)data;
  if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !w->keyboard) {
    w->keyboard = wl_seat_get_keyboard(seat);
    wl_keyboard_add_listener(w->keyboard, &kb_listener, w);
  }
  if ((caps & WL_SEAT_CAPABILITY_POINTER) && !w->pointer) {
    w->pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(w->pointer, &ptr_listener, w);
  }
}
static void seat_name(void *data, struct wl_seat *seat, const char *name) { (void)data; (void)seat; (void)name; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* wl_registry */
static void reg_global(void *data, struct wl_registry *reg, uint32_t id, const char *iface, uint32_t ver) {
  gwl_window *w = (gwl_window *)data;
  if (strcmp(iface, wl_compositor_interface.name) == 0) {
    w->compositor = wl_registry_bind(reg, id, &wl_compositor_interface, ver < 4 ? ver : 4);
  } else if (strcmp(iface, wl_shm_interface.name) == 0) {
    w->shm = wl_registry_bind(reg, id, &wl_shm_interface, 1);
  } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
    w->wm_base = wl_registry_bind(reg, id, &xdg_wm_base_interface, 1);
    xdg_wm_base_add_listener(w->wm_base, &wm_base_listener, w);
  } else if (strcmp(iface, wl_seat_interface.name) == 0) {
    w->seat = wl_registry_bind(reg, id, &wl_seat_interface, ver < 5 ? ver : 5);
    wl_seat_add_listener(w->seat, &seat_listener, w);
  } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0) {
    w->data_mgr = wl_registry_bind(reg, id, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
  }
}
static void reg_remove(void *data, struct wl_registry *reg, uint32_t id) { (void)data; (void)reg; (void)id; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static int init_egl(gwl_window *w, int vsync) {
  w->egl_display = eglGetDisplay((EGLNativeDisplayType)w->display);
  if (w->egl_display == EGL_NO_DISPLAY) { set_err("eglGetDisplay failed"); return 0; }
  if (!eglInitialize(w->egl_display, NULL, NULL)) { set_err("eglInitialize failed"); return 0; }
  if (!eglBindAPI(EGL_OPENGL_API)) { set_err("eglBindAPI(OPENGL) failed"); return 0; }
  const EGLint cfg_attrs[] = {
    EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
    EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
    EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
    EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
    EGL_NONE
  };
  EGLConfig cfg = NULL;
  EGLint n = 0;
  if (!eglChooseConfig(w->egl_display, cfg_attrs, &cfg, 1, &n) || n == 0) {
    set_err("eglChooseConfig failed");
    return 0;
  }
  const EGLint ctx_attrs[] = {
    EGL_CONTEXT_MAJOR_VERSION, 3,
    EGL_CONTEXT_MINOR_VERSION, 3,
    EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
    EGL_NONE
  };
  w->egl_context = eglCreateContext(w->egl_display, cfg, EGL_NO_CONTEXT, ctx_attrs);
  if (w->egl_context == EGL_NO_CONTEXT) { set_err("eglCreateContext failed"); return 0; }
  w->egl_window = wl_egl_window_create(w->surface, w->width * w->scale, w->height * w->scale);
  if (!w->egl_window) { set_err("wl_egl_window_create failed"); return 0; }
  w->egl_surface = eglCreateWindowSurface(w->egl_display, cfg, (EGLNativeWindowType)w->egl_window, NULL);
  if (w->egl_surface == EGL_NO_SURFACE) { set_err("eglCreateWindowSurface failed"); return 0; }
  eglMakeCurrent(w->egl_display, w->egl_surface, w->egl_surface, w->egl_context);
  eglSwapInterval(w->egl_display, vsync ? 1 : 0);
  w->has_gl = 1;
  return 1;
}

const char *gwl_error(void) { return gwl_err; }

gwl_window *gwl_window_open(int width, int height, const char *title, int want_gl, int vsync) {
  gwl_window *w = calloc(1, sizeof(gwl_window));
  if (!w) { set_err("Out of memory"); return NULL; }
  w->width = width > 0 ? width : 800;
  w->height = height > 0 ? height : 600;
  w->scale = 1;
  w->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  w->display = wl_display_connect(NULL);
  if (!w->display) {
    set_err("Could not connect to Wayland display (is WAYLAND_DISPLAY set?)");
    if (w->wake_fd >= 0) close(w->wake_fd);
    free(w);
    return NULL;
  }
  w->registry = wl_display_get_registry(w->display);
  wl_registry_add_listener(w->registry, &reg_listener, w);
  wl_display_roundtrip(w->display);
  if (!w->compositor || !w->wm_base) {
    set_err("Wayland compositor missing wl_compositor or xdg_wm_base");
    wl_display_disconnect(w->display);
    if (w->wake_fd >= 0) close(w->wake_fd);
    free(w);
    return NULL;
  }
  if (w->data_mgr && w->seat) {
    w->data_device = wl_data_device_manager_get_data_device(w->data_mgr, w->seat);
    wl_data_device_add_listener(w->data_device, &dd_listener, w);
  }
  w->surface = wl_compositor_create_surface(w->compositor);
  w->xdg_surface = xdg_wm_base_get_xdg_surface(w->wm_base, w->surface);
  xdg_surface_add_listener(w->xdg_surface, &xdg_surface_listener, w);
  w->xdg_toplevel = xdg_surface_get_toplevel(w->xdg_surface);
  xdg_toplevel_add_listener(w->xdg_toplevel, &toplevel_listener, w);
  xdg_toplevel_set_title(w->xdg_toplevel, title ? title : "Garnet");
  if (w->shm) {
    w->cursor_theme = wl_cursor_theme_load(NULL, 24, w->shm);
    w->cursor_surface = wl_compositor_create_surface(w->compositor);
  }
  wl_surface_commit(w->surface);
  wl_display_roundtrip(w->display);
  if (want_gl && !init_egl(w, vsync)) {
    wl_display_disconnect(w->display);
    if (w->wake_fd >= 0) close(w->wake_fd);
    free(w);
    return NULL;
  }
  return w;
}

void gwl_window_close(gwl_window *w) {
  if (!w) return;
  if (w->has_gl) {
    eglMakeCurrent(w->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (w->egl_surface) eglDestroySurface(w->egl_display, w->egl_surface);
    if (w->egl_context) eglDestroyContext(w->egl_display, w->egl_context);
    if (w->egl_window) wl_egl_window_destroy(w->egl_window);
    if (w->egl_display) eglTerminate(w->egl_display);
  }
  if (w->clip_source) wl_data_source_destroy(w->clip_source);
  if (w->sel_offer) wl_data_offer_destroy(w->sel_offer);
  if (w->data_device) wl_data_device_destroy(w->data_device);
  if (w->cursor_surface) wl_surface_destroy(w->cursor_surface);
  if (w->cursor_theme) wl_cursor_theme_destroy(w->cursor_theme);
  if (w->xdg_toplevel) xdg_toplevel_destroy(w->xdg_toplevel);
  if (w->xdg_surface) xdg_surface_destroy(w->xdg_surface);
  if (w->surface) wl_surface_destroy(w->surface);
  if (w->keyboard) wl_keyboard_destroy(w->keyboard);
  if (w->pointer) wl_pointer_destroy(w->pointer);
  if (w->seat) wl_seat_destroy(w->seat);
  if (w->data_mgr) wl_data_device_manager_destroy(w->data_mgr);
  if (w->wm_base) xdg_wm_base_destroy(w->wm_base);
  if (w->shm) wl_shm_destroy(w->shm);
  if (w->compositor) wl_compositor_destroy(w->compositor);
  if (w->registry) wl_registry_destroy(w->registry);
  if (w->xkb_state) xkb_state_unref(w->xkb_state);
  if (w->xkb_keymap) xkb_keymap_unref(w->xkb_keymap);
  if (w->xkb_ctx) xkb_context_unref(w->xkb_ctx);
  if (w->display) wl_display_disconnect(w->display);
  if (w->wake_fd >= 0) close(w->wake_fd);
  free(w->clip_text);
  free(w->pending_drop_uris);
  free(w);
}

int gwl_window_poll(gwl_window *w) {
  if (!w || !w->display) return 0;
  wl_display_dispatch_pending(w->display);
  wl_display_flush(w->display);
  struct pollfd pfd = { wl_display_get_fd(w->display), POLLIN, 0 };
  if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
    wl_display_dispatch(w->display);
  }
  return w->close_requested ? 0 : 1;
}

void gwl_window_wait(gwl_window *w, int timeout_ms) {
  if (!w || !w->display) return;
  while (wl_display_prepare_read(w->display) != 0) {
    wl_display_dispatch_pending(w->display);
    if (w->q_head != w->q_tail) return;
  }
  wl_display_flush(w->display);
  struct pollfd pfds[2] = {
    { wl_display_get_fd(w->display), POLLIN, 0 },
    { w->wake_fd, POLLIN, 0 }
  };
  int ret = poll(pfds, 2, timeout_ms);
  if (ret > 0 && (pfds[0].revents & POLLIN)) {
    wl_display_read_events(w->display);
    wl_display_dispatch_pending(w->display);
  } else {
    wl_display_cancel_read(w->display);
  }
  if (ret > 0 && (pfds[1].revents & POLLIN)) {
    uint64_t val = 0;
    ssize_t ignored = read(w->wake_fd, &val, sizeof(val));
    (void)ignored;
  }
}

void gwl_window_wake(gwl_window *w) {
  if (!w || w->wake_fd < 0) return;
  uint64_t one = 1;
  ssize_t ignored = write(w->wake_fd, &one, sizeof(one));
  (void)ignored;
}

int gwl_window_next_event(gwl_window *w, gwl_event *out) {
  if (!w || w->q_head == w->q_tail) return 0;
  *out = w->queue[w->q_head];
  w->q_head = (w->q_head + 1) % GWL_QUEUE_CAP;
  return 1;
}

char *gwl_window_take_drop_uris(gwl_window *w) {
  if (!w || !w->pending_drop_uris) return NULL;
  char *out = w->pending_drop_uris;
  w->pending_drop_uris = NULL;
  return out;
}

void gwl_window_size(gwl_window *w, int *lw, int *lh, int *fb_w, int *fb_h) {
  if (lw) *lw = w->width;
  if (lh) *lh = w->height;
  if (fb_w) *fb_w = w->width * w->scale;
  if (fb_h) *fb_h = w->height * w->scale;
}

void gwl_window_set_title(gwl_window *w, const char *title) {
  if (w && w->xdg_toplevel) xdg_toplevel_set_title(w->xdg_toplevel, title ? title : "");
}

void gwl_window_set_close_requested(gwl_window *w, int value) {
  if (w) w->close_requested = value != 0;
}

int gwl_window_focused(gwl_window *w) { return w ? w->focused : 0; }
int gwl_window_modifiers(gwl_window *w) { return w ? current_mods(w) : 0; }

void gwl_window_set_cursor(gwl_window *w, int shape) {
  if (!w) return;
  w->cursor_shape = shape;
  apply_cursor(w);
}

void gwl_window_set_fullscreen(gwl_window *w, int enabled) {
  if (!w || !w->xdg_toplevel) return;
  if (enabled) xdg_toplevel_set_fullscreen(w->xdg_toplevel, NULL);
  else xdg_toplevel_unset_fullscreen(w->xdg_toplevel);
}

void gwl_window_toggle_maximize(gwl_window *w) {
  if (!w || !w->xdg_toplevel) return;
  if (w->maximized) xdg_toplevel_unset_maximized(w->xdg_toplevel);
  else xdg_toplevel_set_maximized(w->xdg_toplevel);
  wl_display_flush(w->display);
}

void gwl_window_minimize(gwl_window *w) {
  if (!w || !w->xdg_toplevel) return;
  xdg_toplevel_set_minimized(w->xdg_toplevel);
  wl_display_flush(w->display);
}

void gwl_window_begin_drag(gwl_window *w) {
  if (!w || !w->xdg_toplevel || !w->seat) return;
  xdg_toplevel_move(w->xdg_toplevel, w->seat, w->last_serial);
  wl_display_flush(w->display);
}

char *gwl_window_clipboard_get(gwl_window *w) {
  if (!w || !w->sel_offer || !w->sel_has_text) return NULL;
  return read_offer_pipe(w, w->sel_offer, "text/plain;charset=utf-8");
}

void gwl_window_clipboard_set(gwl_window *w, const char *text) {
  if (!w || !w->data_mgr || !w->data_device) return;
  free(w->clip_text);
  w->clip_text = text ? strdup(text) : NULL;
  if (w->clip_source) wl_data_source_destroy(w->clip_source);
  w->clip_source = wl_data_device_manager_create_data_source(w->data_mgr);
  wl_data_source_offer(w->clip_source, "text/plain;charset=utf-8");
  wl_data_source_offer(w->clip_source, "UTF8_STRING");
  wl_data_source_add_listener(w->clip_source, &ds_listener, w);
  wl_data_device_set_selection(w->data_device, w->clip_source, w->last_serial);
}

void gwl_free(void *ptr) { free(ptr); }
void *gwl_window_display(gwl_window *w) { return w ? w->display : NULL; }
void *gwl_window_surface(gwl_window *w) { return w ? w->surface : NULL; }

int gwl_gl_make_current(gwl_window *w) {
  if (!w || !w->has_gl) return 0;
  return eglMakeCurrent(w->egl_display, w->egl_surface, w->egl_surface, w->egl_context) ? 1 : 0;
}
void gwl_gl_detach(gwl_window *w) {
  if (w && w->has_gl) eglMakeCurrent(w->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}
int gwl_gl_swap(gwl_window *w) {
  if (!w || !w->has_gl) return 0;
  return eglSwapBuffers(w->egl_display, w->egl_surface) ? 1 : 0;
}
void gwl_gl_swap_interval(gwl_window *w, int interval) {
  if (w && w->has_gl) eglSwapInterval(w->egl_display, interval);
}
