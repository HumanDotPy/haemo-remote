// Haemo Remote — macOS Capture, Secure-Desktop Guard & Background Accessibility (AXUIElement) Adapter
// Security invariants preserved identically to Windows:
// 1. Fails closed when screen is locked (`CGSSessionScreenIsLocked`) or TCC Screen Recording denied.
// 2. Skips windows with `kCGWindowSharingNone` (protected/DRM/privacy windows).
// 3. Redacts `AXSecureTextField` values in accessibility trees (`"***REDACTED***"`).
// 4. Performs background `AXUIElementPerformAction` / `AXUIElementSetAttributeValue` without moving the human cursor.

#include "../haemo_platform.h"

#ifdef __APPLE__

#include <ApplicationServices/ApplicationServices.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int32_t haemo_desktop_status(void) {
    CFDictionaryRef sess = CGSessionCopyCurrentDictionary();
    if (!sess) return HAEMO_DESKTOP_LOCKED_OR_SECURE;
    CFBooleanRef locked = (CFBooleanRef)CFDictionaryGetValue(sess, CFSTR("CGSSessionScreenIsLocked"));
    int is_locked = (locked && CFBooleanGetValue(locked)) ? 1 : 0;
    CFBooleanRef on_console = (CFBooleanRef)CFDictionaryGetValue(sess, CFSTR("kCGSSessionOnConsoleKey"));
    int off_console = (on_console && !CFBooleanGetValue(on_console)) ? 1 : 0;
    CFRelease(sess);
    if (is_locked || off_console) return HAEMO_DESKTOP_LOCKED_OR_SECURE;
    if (!CGPreflightScreenCaptureAccess()) return HAEMO_DESKTOP_NO_PERMISSION;
    return HAEMO_DESKTOP_OK;
}

int32_t haemo_enum_monitors_raw(int64_t *out_rows, size_t cap_i64) {
    if (!out_rows || cap_i64 < 6) return 0;
    CGDirectDisplayID displays[16];
    uint32_t count = 0;
    if (CGGetActiveDisplayList(16, displays, &count) != kCGErrorSuccess) return 0;
    uint32_t max_rows = (uint32_t)(cap_i64 / 6);
    if (count > max_rows) count = max_rows;
    for (uint32_t i = 0; i < count; i++) {
        CGRect b = CGDisplayBounds(displays[i]);
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displays[i]);
        int64_t dpi = 96;
        if (mode) {
            size_t pw = CGDisplayModeGetPixelWidth(mode);
            if (b.size.width > 0 && pw > (size_t)b.size.width) dpi = 192; // Retina 2x
            CGDisplayModeRelease(mode);
        }
        out_rows[i * 6 + 0] = (int64_t)i;
        out_rows[i * 6 + 1] = (int64_t)b.origin.x;
        out_rows[i * 6 + 2] = (int64_t)b.origin.y;
        out_rows[i * 6 + 3] = (int64_t)b.size.width;
        out_rows[i * 6 + 4] = (int64_t)b.size.height;
        out_rows[i * 6 + 5] = dpi;
    }
    return (int32_t)count;
}

int32_t haemo_enum_windows_raw(uint8_t *out, size_t cap) {
    if (!out || cap == 0 || haemo_desktop_status() != HAEMO_DESKTOP_OK) return 0;
    CFArrayRef list = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list) return 0;
    CFIndex n = CFArrayGetCount(list);
    size_t pos = 0;
    for (CFIndex i = 0; i < n; i++) {
        CFDictionaryRef w = (CFDictionaryRef)CFArrayGetValueAtIndex(list, i);
        int layer = 0, sharing = 0;
        uint64_t wid = 0;
        CFNumberRef n_layer = (CFNumberRef)CFDictionaryGetValue(w, kCGWindowLayer);
        CFNumberRef n_share = (CFNumberRef)CFDictionaryGetValue(w, kCGWindowSharingState);
        CFNumberRef n_wid   = (CFNumberRef)CFDictionaryGetValue(w, kCGWindowNumber);
        if (n_layer) CFNumberGetValue(n_layer, kCFNumberIntType, &layer);
        if (n_share) CFNumberGetValue(n_share, kCFNumberIntType, &sharing);
        if (n_wid)   CFNumberGetValue(n_wid, kCFNumberSInt64Type, &wid);
        if (layer != 0 || sharing == kCGWindowSharingNone || wid == 0) continue;

        CFStringRef title = (CFStringRef)CFDictionaryGetValue(w, kCGWindowName);
        CFStringRef owner = (CFStringRef)CFDictionaryGetValue(w, kCGWindowOwnerName);
        char tbuf[192] = {0}, obuf[96] = {0};
        if (title) CFStringGetCString(title, tbuf, sizeof(tbuf) - 1, kCFStringEncodingUTF8);
        if (owner) CFStringGetCString(owner, obuf, sizeof(obuf) - 1, kCFStringEncodingUTF8);
        const char *label = tbuf[0] ? tbuf : obuf;
        if (!label[0]) continue;

        char line[320];
        int ln = snprintf(line, sizeof(line), "%llu|%s\n", (unsigned long long)wid, label);
        if (ln <= 0 || pos + (size_t)ln >= cap) break;
        memcpy(out + pos, line, (size_t)ln);
        pos += (size_t)ln;
    }
    CFRelease(list);
    return (int32_t)pos;
}

typedef struct HaemoMacCap {
    CGDirectDisplayID disp;
    int32_t w;
    int32_t h;
} HaemoMacCap;

uint64_t haemo_dxgi_open(int32_t mon_index) {
    if (haemo_desktop_status() != HAEMO_DESKTOP_OK) return 0;
    CGDirectDisplayID displays[16];
    uint32_t count = 0;
    if (CGGetActiveDisplayList(16, displays, &count) != kCGErrorSuccess || count == 0) return 0;
    uint32_t idx = (mon_index >= 0 && (uint32_t)mon_index < count) ? (uint32_t)mon_index : 0;
    HaemoMacCap *c = (HaemoMacCap *)calloc(1, sizeof(HaemoMacCap));
    if (!c) return 0;
    c->disp = displays[idx];
    c->w = (int32_t)CGDisplayPixelsWide(c->disp);
    c->h = (int32_t)CGDisplayPixelsHigh(c->disp);
    return (uint64_t)(uintptr_t)c;
}

int32_t haemo_dxgi_width(uint64_t cap_h)  { HaemoMacCap *c = (HaemoMacCap *)(uintptr_t)cap_h; return c ? c->w : 0; }
int32_t haemo_dxgi_height(uint64_t cap_h) { HaemoMacCap *c = (HaemoMacCap *)(uintptr_t)cap_h; return c ? c->h : 0; }

int32_t haemo_dxgi_acquire(uint64_t cap_h, uint32_t timeout_ms, uint8_t *bgra, size_t bgra_cap,
                           int32_t *dirty, size_t dirty_cap, int32_t *meta4, size_t meta_cap) {
    (void)timeout_ms;
    HaemoMacCap *c = (HaemoMacCap *)(uintptr_t)cap_h;
    if (!c || !bgra || haemo_desktop_status() != HAEMO_DESKTOP_OK) return -1;
    CGImageRef img = CGDisplayCreateImage(c->disp);
    if (!img) return -2;
    int32_t w = (int32_t)CGImageGetWidth(img);
    int32_t h = (int32_t)CGImageGetHeight(img);
    size_t need = (size_t)w * (size_t)h * 4;
    if (need > bgra_cap) { CGImageRelease(img); return -3; }

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(
        bgra, (size_t)w, (size_t)h, 8, (size_t)w * 4, cs,
        kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGColorSpaceRelease(cs);
    if (!ctx) { CGImageRelease(img); return -4; }
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
    CGContextRelease(ctx);
    CGImageRelease(img);

    if (dirty && dirty_cap >= 4) { dirty[0] = 0; dirty[1] = 0; dirty[2] = w; dirty[3] = h; }
    if (meta4 && meta_cap >= 4)  { meta4[0] = w; meta4[1] = h; meta4[2] = 1; meta4[3] = 0; }
    return (int32_t)need;
}

void haemo_dxgi_close(uint64_t cap_h) { free((void *)(uintptr_t)cap_h); }

// ---------- Resident Background Accessibility (`AXUIElement`) ----------

static pid_t pid_for_cg_window(uint64_t wid) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)wid);
    if (!list) return 0;
    pid_t pid = 0;
    if (CFArrayGetCount(list) > 0) {
        CFDictionaryRef w = (CFDictionaryRef)CFArrayGetValueAtIndex(list, 0);
        CFNumberRef np = (CFNumberRef)CFDictionaryGetValue(w, kCGWindowOwnerPID);
        if (np) CFNumberGetValue(np, kCFNumberIntType, &pid);
    }
    CFRelease(list);
    return pid;
}

static void cfstr_to_utf8(CFTypeRef ref, char *buf, size_t cap) {
    buf[0] = '\0';
    if (!ref || CFGetTypeID(ref) != CFStringGetTypeID()) return;
    CFStringGetCString((CFStringRef)ref, buf, (CFIndex)(cap - 1), kCFStringEncodingUTF8);
}

uint64_t haemo_uia_open(void) {
    return AXIsProcessTrusted() ? 1ULL : 0ULL;
}

void haemo_uia_close(uint64_t uia_h) { (void)uia_h; }

int32_t haemo_uia_read_tree_v2(uint64_t uia_h, uint64_t win_id, int32_t max_elements, int32_t max_depth,
                               uint8_t *out_json, size_t cap, int32_t *meta2, size_t meta_cap) {
    (void)max_depth;
    if (!uia_h || !out_json || cap < 32 || !AXIsProcessTrusted() || haemo_desktop_status() != HAEMO_DESKTOP_OK) return -1;
    pid_t pid = pid_for_cg_window(win_id);
    if (pid <= 0) return -2;

    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return -3;
    CFTypeRef win_val = NULL;
    if (AXUIElementCopyAttributeValue(app, kAXFocusedWindowAttribute, &win_val) != kAXErrorSuccess || !win_val) {
        CFRelease(app);
        return -4;
    }

    // BFS traversal bounded by max_elements, with mandatory AXSecureTextField password redaction
    if (max_elements <= 0 || max_elements > 256) max_elements = 128;
    AXUIElementRef queue[256];
    int qh = 0, qt = 0, count = 0;
    queue[qt++] = (AXUIElementRef)win_val;

    size_t pos = 0;
    pos += (size_t)snprintf((char *)out_json + pos, cap - pos, "[");
    while (qh < qt && count < max_elements) {
        AXUIElementRef el = queue[qh++];
        CFTypeRef role_v = NULL, title_v = NULL, val_v = NULL, children_v = NULL;
        char role[64], title[128], val[128];
        AXUIElementCopyAttributeValue(el, kAXRoleAttribute, &role_v);
        AXUIElementCopyAttributeValue(el, kAXTitleAttribute, &title_v);
        AXUIElementCopyAttributeValue(el, kAXValueAttribute, &val_v);
        cfstr_to_utf8(role_v, role, sizeof(role));
        cfstr_to_utf8(title_v, title, sizeof(title));
        int is_pwd = (strcmp(role, "AXSecureTextField") == 0) ? 1 : 0;
        if (is_pwd) strcpy(val, "***REDACTED***");
        else cfstr_to_utf8(val_v, val, sizeof(val));

        char item[512];
        int n = snprintf(item, sizeof(item),
                         "%s{\"id\":\"ax_%d\",\"role\":\"%s\",\"name\":\"%s\",\"value\":\"%s\",\"is_password\":%s}",
                         count > 0 ? "," : "", count, role, title, val, is_pwd ? "true" : "false");
        if (n > 0 && pos + (size_t)n + 2 < cap) {
            memcpy(out_json + pos, item, (size_t)n);
            pos += (size_t)n;
            count++;
        }
        if (AXUIElementCopyAttributeValue(el, kAXChildrenAttribute, &children_v) == kAXErrorSuccess &&
            children_v && CFGetTypeID(children_v) == CFArrayGetTypeID()) {
            CFIndex cn = CFArrayGetCount((CFArrayRef)children_v);
            for (CFIndex ci = 0; ci < cn && qt < 256; ci++) {
                AXUIElementRef ch = (AXUIElementRef)CFArrayGetValueAtIndex((CFArrayRef)children_v, ci);
                CFRetain(ch);
                queue[qt++] = ch;
            }
        }
        if (role_v) CFRelease(role_v);
        if (title_v) CFRelease(title_v);
        if (val_v) CFRelease(val_v);
        if (children_v) CFRelease(children_v);
        CFRelease(el);
    }
    while (qh < qt) CFRelease(queue[qh++]);
    CFRelease(app);
    pos += (size_t)snprintf((char *)out_json + pos, cap - pos, "]");
    if (meta2 && meta_cap >= 2) { meta2[0] = count; meta2[1] = 0; }
    return (int32_t)pos;
}

int32_t haemo_uia_read_tree(uint64_t win_id, uint8_t *out_json, size_t cap) {
    int32_t meta2[2] = {0, 0};
    return haemo_uia_read_tree_v2(haemo_uia_open(), win_id, 128, 6, out_json, cap, meta2, 2);
}

int32_t haemo_uia_act_v2(uint64_t uia_h, uint64_t win_id, const uint8_t *elem_id, size_t elem_len,
                         int32_t action_kind, const uint8_t *arg_utf8, size_t arg_len) {
    if (!uia_h || !elem_id || elem_len < 4 || !AXIsProcessTrusted() || haemo_desktop_status() != HAEMO_DESKTOP_OK) return -1;
    if (strncmp((const char *)elem_id, "ax_", 3) != 0) return -2;
    int target_idx = atoi((const char *)elem_id + 3);
    pid_t pid = pid_for_cg_window(win_id);
    if (pid <= 0) return -3;
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return -4;
    CFTypeRef win_val = NULL;
    if (AXUIElementCopyAttributeValue(app, kAXFocusedWindowAttribute, &win_val) != kAXErrorSuccess || !win_val) {
        CFRelease(app);
        return -5;
    }
    AXUIElementRef queue[256];
    int qh = 0, qt = 0, idx = 0, rc = -6;
    queue[qt++] = (AXUIElementRef)win_val;
    while (qh < qt) {
        AXUIElementRef el = queue[qh++];
        if (idx == target_idx) {
            if (action_kind == HAEMO_ACT_INVOKE || action_kind == HAEMO_ACT_TOGGLE) {
                rc = (AXUIElementPerformAction(el, kAXPressAction) == kAXErrorSuccess) ? 0 : -7;
            } else if (action_kind == HAEMO_ACT_SET_VALUE && arg_utf8) {
                CFStringRef s = CFStringCreateWithBytes(NULL, arg_utf8, (CFIndex)arg_len, kCFStringEncodingUTF8, false);
                if (s) {
                    rc = (AXUIElementSetAttributeValue(el, kAXValueAttribute, s) == kAXErrorSuccess) ? 0 : -8;
                    CFRelease(s);
                }
            }
            CFRelease(el);
            break;
        }
        idx++;
        CFTypeRef children_v = NULL;
        if (AXUIElementCopyAttributeValue(el, kAXChildrenAttribute, &children_v) == kAXErrorSuccess &&
            children_v && CFGetTypeID(children_v) == CFArrayGetTypeID()) {
            CFIndex cn = CFArrayGetCount((CFArrayRef)children_v);
            for (CFIndex ci = 0; ci < cn && qt < 256; ci++) {
                AXUIElementRef ch = (AXUIElementRef)CFArrayGetValueAtIndex((CFArrayRef)children_v, ci);
                CFRetain(ch);
                queue[qt++] = ch;
            }
            CFRelease(children_v);
        }
        CFRelease(el);
    }
    while (qh < qt) CFRelease(queue[qh++]);
    CFRelease(app);
    return rc;
}

int32_t haemo_uia_act_background(uint64_t win_id, const uint8_t *elem_id, size_t elem_len, int32_t action_kind) {
    return haemo_uia_act_v2(haemo_uia_open(), win_id, elem_id, elem_len, action_kind, NULL, 0);
}

#endif // __APPLE__
