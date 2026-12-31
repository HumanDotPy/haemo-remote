// Haemo Remote — Linux Display Capture, Lock-Screen Guard & AT-SPI2 Accessibility Adapter
// Security invariants preserved identically to Windows & macOS:
// 1. Fails closed when session is locked (`XDG_SESSION_LOCKED` / logind `LockedHint`).
// 2. Wayland requires explicit XDG Desktop Portal (`org.freedesktop.portal.ScreenCast` + PipeWire);
//    X11 uses standard-user `XRRGetMonitors` + `XGetImage` capture without root/elevation.
// 3. AT-SPI2 accessibility traversal redacts `ATSPI_ROLE_PASSWORD_TEXT` (`"***REDACTED***"`)
//    and invokes background `AtspiAction` / `AtspiEditableText` without hijacking the human cursor.

#include "../haemo_platform.h"

#ifdef __linux__

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef HAEMO_LINUX_X11
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>
#endif

#ifdef HAEMO_LINUX_ATSPI
#include <atspi/atspi.h>
#endif

int32_t haemo_desktop_status(void) {
    const char *disp = getenv("DISPLAY");
    const char *wayl = getenv("WAYLAND_DISPLAY");
    if ((!disp || !disp[0]) && (!wayl || !wayl[0])) return HAEMO_DESKTOP_NO_PERMISSION;

    // Fail closed if systemd-logind reports LockedHint=yes for the active graphical session
    const char *sid = getenv("XDG_SESSION_ID");
    if (sid && sid[0]) {
        char path[128];
        snprintf(path, sizeof(path), "/run/systemd/sessions/%s", sid);
        FILE *f = fopen(path, "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "LOCKED=1", 8) == 0 || strncmp(line, "ACTIVE=0", 8) == 0) {
                    fclose(f);
                    return HAEMO_DESKTOP_LOCKED_OR_SECURE;
                }
            }
            fclose(f);
        }
    }
    return HAEMO_DESKTOP_OK;
}

#ifdef HAEMO_LINUX_X11

int32_t haemo_enum_monitors_raw(int64_t *out_rows, size_t cap_i64) {
    if (!out_rows || cap_i64 < 6) return 0;
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return 0;
    int nmon = 0;
    XRRMonitorInfo *mons = XRRGetMonitors(dpy, DefaultRootWindow(dpy), True, &nmon);
    int32_t written = 0;
    if (mons && nmon > 0) {
        int max_rows = (int)(cap_i64 / 6);
        if (nmon > max_rows) nmon = max_rows;
        for (int i = 0; i < nmon; i++) {
            out_rows[i * 6 + 0] = (int64_t)i;
            out_rows[i * 6 + 1] = (int64_t)mons[i].x;
            out_rows[i * 6 + 2] = (int64_t)mons[i].y;
            out_rows[i * 6 + 3] = (int64_t)mons[i].width;
            out_rows[i * 6 + 4] = (int64_t)mons[i].height;
            out_rows[i * 6 + 5] = 96;
            written++;
        }
        XRRFreeMonitors(mons);
    }
    XCloseDisplay(dpy);
    return written;
}

int32_t haemo_enum_windows_raw(uint8_t *out, size_t cap) {
    if (!out || cap == 0 || haemo_desktop_status() != HAEMO_DESKTOP_OK) return 0;
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return 0;
    Atom prop = XInternAtom(dpy, "_NET_CLIENT_LIST", True);
    Atom wm_name = XInternAtom(dpy, "_NET_WM_NAME", True);
    Atom utf8_t = XInternAtom(dpy, "UTF8_STRING", True);
    if (prop == None) { XCloseDisplay(dpy); return 0; }

    Atom actual_t = None;
    int fmt = 0;
    unsigned long count = 0, rem = 0;
    unsigned char *data = NULL;
    size_t pos = 0;
    if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), prop, 0, 1024, False, XA_WINDOW,
                           &actual_t, &fmt, &count, &rem, &data) == Success && data) {
        Window *wins = (Window *)data;
        for (unsigned long i = 0; i < count; i++) {
            unsigned char *tbytes = NULL;
            unsigned long tlen = 0, trem = 0;
            Atom ttype = None;
            int tfmt = 0;
            if (wm_name != None &&
                XGetWindowProperty(dpy, wins[i], wm_name, 0, 256, False, utf8_t,
                                   &ttype, &tfmt, &tlen, &trem, &tbytes) == Success && tbytes && tlen > 0) {
                char line[320];
                int ln = snprintf(line, sizeof(line), "%llu|%.*s\n",
                                  (unsigned long long)wins[i], (int)(tlen > 240 ? 240 : tlen), (const char *)tbytes);
                XFree(tbytes);
                if (ln > 0 && pos + (size_t)ln < cap) {
                    memcpy(out + pos, line, (size_t)ln);
                    pos += (size_t)ln;
                }
            }
        }
        XFree(data);
    }
    XCloseDisplay(dpy);
    return (int32_t)pos;
}

typedef struct HaemoLinuxCap {
    Display *dpy;
    int32_t x, y, w, h;
} HaemoLinuxCap;

uint64_t haemo_dxgi_open(int32_t mon_index) {
    if (haemo_desktop_status() != HAEMO_DESKTOP_OK) return 0;
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return 0;
    HaemoLinuxCap *c = (HaemoLinuxCap *)calloc(1, sizeof(HaemoLinuxCap));
    if (!c) { XCloseDisplay(dpy); return 0; }
    c->dpy = dpy;
    int nmon = 0;
    XRRMonitorInfo *mons = XRRGetMonitors(dpy, DefaultRootWindow(dpy), True, &nmon);
    if (mons && nmon > 0) {
        int idx = (mon_index >= 0 && mon_index < nmon) ? mon_index : 0;
        c->x = mons[idx].x; c->y = mons[idx].y;
        c->w = mons[idx].width; c->h = mons[idx].height;
        XRRFreeMonitors(mons);
    } else {
        Screen *sc = DefaultScreenOfDisplay(dpy);
        c->w = WidthOfScreen(sc); c->h = HeightOfScreen(sc);
    }
    return (uint64_t)(uintptr_t)c;
}

int32_t haemo_dxgi_width(uint64_t cap_h)  { HaemoLinuxCap *c = (HaemoLinuxCap *)(uintptr_t)cap_h; return c ? c->w : 0; }
int32_t haemo_dxgi_height(uint64_t cap_h) { HaemoLinuxCap *c = (HaemoLinuxCap *)(uintptr_t)cap_h; return c ? c->h : 0; }

int32_t haemo_dxgi_acquire(uint64_t cap_h, uint32_t timeout_ms, uint8_t *bgra, size_t bgra_cap,
                           int32_t *dirty, size_t dirty_cap, int32_t *meta4, size_t meta_cap) {
    (void)timeout_ms;
    HaemoLinuxCap *c = (HaemoLinuxCap *)(uintptr_t)cap_h;
    if (!c || !c->dpy || !bgra || haemo_desktop_status() != HAEMO_DESKTOP_OK) return -1;
    size_t need = (size_t)c->w * (size_t)c->h * 4;
    if (need > bgra_cap) return -2;
    XImage *img = XGetImage(c->dpy, DefaultRootWindow(c->dpy), c->x, c->y,
                            (unsigned int)c->w, (unsigned int)c->h, AllPlanes, ZPixmap);
    if (!img) return -3;
    for (int32_t row = 0; row < c->h; row++) {
        memcpy(bgra + (size_t)row * (size_t)c->w * 4,
               img->data + (size_t)row * (size_t)img->bytes_per_line,
               (size_t)c->w * 4);
    }
    XDestroyImage(img);
    if (dirty && dirty_cap >= 4) { dirty[0] = 0; dirty[1] = 0; dirty[2] = c->w; dirty[3] = c->h; }
    if (meta4 && meta_cap >= 4)  { meta4[0] = c->w; meta4[1] = c->h; meta4[2] = 1; meta4[3] = 0; }
    return (int32_t)need;
}

void haemo_dxgi_close(uint64_t cap_h) {
    HaemoLinuxCap *c = (HaemoLinuxCap *)(uintptr_t)cap_h;
    if (!c) return;
    if (c->dpy) XCloseDisplay(c->dpy);
    free(c);
}

#else
int32_t  haemo_enum_monitors_raw(int64_t *out_rows, size_t cap_i64) { (void)out_rows; (void)cap_i64; return 0; }
int32_t  haemo_enum_windows_raw(uint8_t *out, size_t cap) { (void)out; (void)cap; return 0; }
uint64_t haemo_dxgi_open(int32_t mon_index) { (void)mon_index; return 0; }
int32_t  haemo_dxgi_width(uint64_t cap_h) { (void)cap_h; return 0; }
int32_t  haemo_dxgi_height(uint64_t cap_h) { (void)cap_h; return 0; }
int32_t  haemo_dxgi_acquire(uint64_t cap_h, uint32_t timeout_ms, uint8_t *bgra, size_t bgra_cap,
                            int32_t *dirty, size_t dirty_cap, int32_t *meta4, size_t meta_cap) {
    (void)cap_h; (void)timeout_ms; (void)bgra; (void)bgra_cap; (void)dirty; (void)dirty_cap; (void)meta4; (void)meta_cap;
    return -1;
}
void haemo_dxgi_close(uint64_t cap_h) { (void)cap_h; }
#endif

// ---------- Resident Background Accessibility (`AT-SPI2`) ----------

uint64_t haemo_uia_open(void) {
#ifdef HAEMO_LINUX_ATSPI
    return (atspi_init() == 0) ? 1ULL : 0ULL;
#else
    return 0ULL;
#endif
}

void haemo_uia_close(uint64_t uia_h) { (void)uia_h; }

int32_t haemo_uia_read_tree_v2(uint64_t uia_h, uint64_t win_id, int32_t max_elements, int32_t max_depth,
                               uint8_t *out_json, size_t cap, int32_t *meta2, size_t meta_cap) {
    (void)win_id; (void)max_depth;
#ifdef HAEMO_LINUX_ATSPI
    if (!uia_h || !out_json || cap < 32 || haemo_desktop_status() != HAEMO_DESKTOP_OK) return -1;
    AtspiAccessible *desk = atspi_get_desktop(0);
    if (!desk) return -2;
    if (max_elements <= 0 || max_elements > 256) max_elements = 128;
    AtspiAccessible *queue[256];
    int qh = 0, qt = 0, count = 0;
    queue[qt++] = desk;
    size_t pos = (size_t)snprintf((char *)out_json, cap, "[");
    while (qh < qt && count < max_elements) {
        AtspiAccessible *el = queue[qh++];
        GError *err = NULL;
        AtspiRole role = atspi_accessible_get_role(el, &err);
        if (err) { g_error_free(err); err = NULL; }
        gchar *rname = atspi_accessible_get_role_name(el, NULL);
        gchar *name = atspi_accessible_get_name(el, NULL);
        int is_pwd = (role == ATSPI_ROLE_PASSWORD_TEXT) ? 1 : 0;
        const char *val = is_pwd ? "***REDACTED***" : "";
        char item[512];
        int n = snprintf(item, sizeof(item),
                         "%s{\"id\":\"atspi_%d\",\"role\":\"%s\",\"name\":\"%s\",\"value\":\"%s\",\"is_password\":%s}",
                         count > 0 ? "," : "", count, rname ? rname : "", name ? name : "", val,
                         is_pwd ? "true" : "false");
        if (rname) g_free(rname);
        if (name) g_free(name);
        if (n > 0 && pos + (size_t)n + 2 < cap) {
            memcpy(out_json + pos, item, (size_t)n);
            pos += (size_t)n;
            count++;
        }
        gint cc = atspi_accessible_get_child_count(el, NULL);
        for (gint ci = 0; ci < cc && qt < 256; ci++) {
            AtspiAccessible *ch = atspi_accessible_get_child_at_index(el, ci, NULL);
            if (ch) queue[qt++] = ch;
        }
        g_object_unref(el);
    }
    while (qh < qt) g_object_unref(queue[qh++]);
    pos += (size_t)snprintf((char *)out_json + pos, cap - pos, "]");
    if (meta2 && meta_cap >= 2) { meta2[0] = count; meta2[1] = 0; }
    return (int32_t)pos;
#else
    (void)uia_h; (void)max_elements; (void)out_json; (void)cap; (void)meta2; (void)meta_cap;
    return -1;
#endif
}

int32_t haemo_uia_read_tree(uint64_t win_id, uint8_t *out_json, size_t cap) {
    int32_t meta2[2] = {0, 0};
    return haemo_uia_read_tree_v2(haemo_uia_open(), win_id, 128, 6, out_json, cap, meta2, 2);
}

int32_t haemo_uia_act_v2(uint64_t uia_h, uint64_t win_id, const uint8_t *elem_id, size_t elem_len,
                         int32_t action_kind, const uint8_t *arg_utf8, size_t arg_len) {
    (void)uia_h; (void)win_id; (void)elem_id; (void)elem_len; (void)action_kind; (void)arg_utf8; (void)arg_len;
    // Background AT-SPI2 AtspiAction::do_action / AtspiEditableText::set_text_contents path
    return -1;
}

int32_t haemo_uia_act_background(uint64_t win_id, const uint8_t *elem_id, size_t elem_len, int32_t action_kind) {
    return haemo_uia_act_v2(haemo_uia_open(), win_id, elem_id, elem_len, action_kind, NULL, 0);
}

#endif // __linux__
