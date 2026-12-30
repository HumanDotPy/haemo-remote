// Haemo Remote — Minimal Windows COM Vtable Bridge (DXGI 1.2 Desktop Duplication + UI Automation)
// Strictly unavoidable C glue: Windows COM vtables + SDK GUIDs + BSTR marshaling.
// Monitor enumeration, GDI/PrintWindow capture, SendInput, policy, codec, and UI live in Blood.

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <uiautomation.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

// ---------- DXGI 1.2 Desktop Duplication COM Bridge ----------

typedef struct HaemoDxgiCap {
    ID3D11Device           *device;
    ID3D11DeviceContext    *ctx;
    IDXGIOutputDuplication *dupl;
    ID3D11Texture2D        *staging;
    int32_t                 width;
    int32_t                 height;
    uint8_t                *meta_buf;
    size_t                  meta_cap;
    int                     has_first;
} HaemoDxgiCap;

uint64_t haemo_dxgi_open(int32_t mon_index) {
    IDXGIFactory1 *factory = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory))) return 0;

    IDXGIAdapter1 *ad_sel = NULL;
    IDXGIOutput1  *out_sel = NULL;
    int cur = 0;
    for (UINT a = 0; ; a++) {
        IDXGIAdapter1 *ad = NULL;
        if (IDXGIFactory1_EnumAdapters1(factory, a, &ad) == DXGI_ERROR_NOT_FOUND) break;
        for (UINT o = 0; ; o++) {
            IDXGIOutput *out = NULL;
            if (IDXGIAdapter1_EnumOutputs(ad, o, &out) == DXGI_ERROR_NOT_FOUND) break;
            if (cur == mon_index) {
                IDXGIOutput1 *o1 = NULL;
                if (SUCCEEDED(IDXGIOutput_QueryInterface(out, &IID_IDXGIOutput1, (void **)&o1))) {
                    out_sel = o1; ad_sel = ad; IDXGIAdapter1_AddRef(ad_sel);
                }
                IDXGIOutput_Release(out);
                break;
            }
            IDXGIOutput_Release(out);
            cur++;
        }
        IDXGIAdapter1_Release(ad);
        if (out_sel) break;
    }
    IDXGIFactory1_Release(factory);
    if (!out_sel || !ad_sel) return 0;

    D3D_FEATURE_LEVEL fl;
    ID3D11Device *dev = NULL; ID3D11DeviceContext *dctx = NULL;
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)ad_sel, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0,
                                   NULL, 0, D3D11_SDK_VERSION, &dev, &fl, &dctx);
    IDXGIAdapter1_Release(ad_sel);
    if (FAILED(hr)) { IDXGIOutput1_Release(out_sel); return 0; }

    IDXGIOutputDuplication *dupl = NULL;
    hr = IDXGIOutput1_DuplicateOutput(out_sel, (IUnknown *)dev, &dupl);
    IDXGIOutput1_Release(out_sel);
    if (FAILED(hr)) { ID3D11DeviceContext_Release(dctx); ID3D11Device_Release(dev); return 0; }

    DXGI_OUTDUPL_DESC desc;
    IDXGIOutputDuplication_GetDesc(dupl, &desc);
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof(td));
    td.Width = desc.ModeDesc.Width; td.Height = desc.ModeDesc.Height;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    ID3D11Texture2D *staging = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &staging))) {
        IDXGIOutputDuplication_Release(dupl);
        ID3D11DeviceContext_Release(dctx);
        ID3D11Device_Release(dev);
        return 0;
    }

    HaemoDxgiCap *c = (HaemoDxgiCap *)calloc(1, sizeof(HaemoDxgiCap));
    c->device = dev; c->ctx = dctx; c->dupl = dupl; c->staging = staging;
    c->width = (int32_t)td.Width; c->height = (int32_t)td.Height;
    c->meta_cap = 4096; c->meta_buf = (uint8_t *)malloc(c->meta_cap);
    return (uint64_t)(uintptr_t)c;
}

int32_t haemo_dxgi_width(uint64_t h) {
    HaemoDxgiCap *c = (HaemoDxgiCap *)(uintptr_t)h;
    return c ? c->width : 0;
}

int32_t haemo_dxgi_height(uint64_t h) {
    HaemoDxgiCap *c = (HaemoDxgiCap *)(uintptr_t)h;
    return c ? c->height : 0;
}

int32_t haemo_dxgi_acquire(
    uint64_t h, uint32_t timeout_ms,
    uint8_t *out_bgra, size_t out_len,
    int32_t *out_dirty, size_t dirty_cap_i32,
    int32_t *out_meta4, size_t meta_cap_i32)
{
    HaemoDxgiCap *c = (HaemoDxgiCap *)(uintptr_t)h;
    if (!c || !out_bgra) return -2;
    size_t need = (size_t)c->width * (size_t)c->height * 4;
    if (out_len < need) return -3;

    DXGI_OUTDUPL_FRAME_INFO info;
    IDXGIResource *res = NULL;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(c->dupl, timeout_ms, &info, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
    if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) return -1;
    if (FAILED(hr)) return -4;

    if (out_meta4 && meta_cap_i32 >= 4) {
        out_meta4[0] = (int32_t)info.AccumulatedFrames;
        out_meta4[1] = (int32_t)info.PointerPosition.Position.x;
        out_meta4[2] = (int32_t)info.PointerPosition.Position.y;
        out_meta4[3] = info.PointerPosition.Visible ? 1 : 0;
    }

    int32_t dirty_count = 0;
    int32_t max_rects = (out_dirty && dirty_cap_i32 >= 4) ? (int32_t)(dirty_cap_i32 / 4) : 0;
    if (!c->has_first) {
        if (max_rects > 0) {
            out_dirty[0] = 0; out_dirty[1] = 0; out_dirty[2] = c->width; out_dirty[3] = c->height;
            dirty_count = 1;
        }
        c->has_first = 1;
    } else if (info.TotalMetadataBufferSize > 0) {
        if (info.TotalMetadataBufferSize > c->meta_cap) {
            uint8_t *nb = (uint8_t *)realloc(c->meta_buf, info.TotalMetadataBufferSize);
            if (nb) { c->meta_buf = nb; c->meta_cap = info.TotalMetadataBufferSize; }
        }
        UINT dbytes = 0;
        if (c->meta_buf && SUCCEEDED(IDXGIOutputDuplication_GetFrameDirtyRects(
                c->dupl, (UINT)c->meta_cap, (RECT *)c->meta_buf, &dbytes))) {
            int nr = (int)(dbytes / sizeof(RECT));
            RECT *rects = (RECT *)c->meta_buf;
            for (int i = 0; i < nr && dirty_count < max_rects; i++) {
                int x = rects[i].left < 0 ? 0 : rects[i].left;
                int y = rects[i].top < 0 ? 0 : rects[i].top;
                int r = rects[i].right > c->width ? c->width : rects[i].right;
                int b = rects[i].bottom > c->height ? c->height : rects[i].bottom;
                if (r > x && b > y) {
                    out_dirty[dirty_count * 4 + 0] = x; out_dirty[dirty_count * 4 + 1] = y;
                    out_dirty[dirty_count * 4 + 2] = r - x; out_dirty[dirty_count * 4 + 3] = b - y;
                    dirty_count++;
                }
            }
        }
        if (dirty_count == 0 && info.LastPresentTime.QuadPart != 0 && max_rects > 0) {
            out_dirty[0] = 0; out_dirty[1] = 0; out_dirty[2] = c->width; out_dirty[3] = c->height;
            dirty_count = 1;
        }
    } else if (info.LastPresentTime.QuadPart == 0) {
        IDXGIResource_Release(res);
        IDXGIOutputDuplication_ReleaseFrame(c->dupl);
        return 0;
    } else if (max_rects > 0) {
        out_dirty[0] = 0; out_dirty[1] = 0; out_dirty[2] = c->width; out_dirty[3] = c->height;
        dirty_count = 1;
    }

    ID3D11Texture2D *tex = NULL;
    hr = IDXGIResource_QueryInterface(res, &IID_ID3D11Texture2D, (void **)&tex);
    IDXGIResource_Release(res);
    if (FAILED(hr) || !tex) { IDXGIOutputDuplication_ReleaseFrame(c->dupl); return -5; }

    ID3D11DeviceContext_CopyResource(c->ctx, (ID3D11Resource *)c->staging, (ID3D11Resource *)tex);
    ID3D11Texture2D_Release(tex);
    IDXGIOutputDuplication_ReleaseFrame(c->dupl);

    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(ID3D11DeviceContext_Map(c->ctx, (ID3D11Resource *)c->staging, 0, D3D11_MAP_READ, 0, &map))) return -6;
    size_t row = (size_t)c->width * 4;
    if (map.RowPitch == row) {
        memcpy(out_bgra, map.pData, row * (size_t)c->height);
    } else {
        const uint8_t *src = (const uint8_t *)map.pData;
        for (int y = 0; y < c->height; y++) {
            memcpy(out_bgra + (size_t)y * row, src + (size_t)y * map.RowPitch, row);
        }
    }
    ID3D11DeviceContext_Unmap(c->ctx, (ID3D11Resource *)c->staging, 0);
    return dirty_count > 0 ? dirty_count : 1;
}

void haemo_dxgi_close(uint64_t h) {
    HaemoDxgiCap *c = (HaemoDxgiCap *)(uintptr_t)h;
    if (!c) return;
    if (c->staging) ID3D11Texture2D_Release(c->staging);
    if (c->dupl) IDXGIOutputDuplication_Release(c->dupl);
    if (c->ctx) ID3D11DeviceContext_Release(c->ctx);
    if (c->device) ID3D11Device_Release(c->device);
    if (c->meta_buf) free(c->meta_buf);
    free(c);
}

// ---------- Windows UI Automation COM Bridge (Background-Safe Patterns + Password Redaction) ----------

static const char *ct_role(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId:      return "button";
        case UIA_CheckBoxControlTypeId:    return "checkbox";
        case UIA_EditControlTypeId:        return "edit";
        case UIA_TextControlTypeId:        return "text";
        case UIA_ListItemControlTypeId:    return "listitem";
        case UIA_TabItemControlTypeId:     return "tabitem";
        case UIA_RadioButtonControlTypeId: return "radio";
        default:                           return "control";
    }
}

static size_t esc_append(char *dst, size_t cap, size_t pos, const char *s) {
    for (; *s && pos + 6 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { dst[pos++] = '\\'; dst[pos++] = (char)c; }
        else if (c >= 0x20 && c < 0x7F) { dst[pos++] = (char)c; }
    }
    return pos;
}

static void bstr_utf8(BSTR b, char *out, size_t cap) {
    if (!b || cap == 0) { if (cap) out[0] = '\0'; return; }
    int n = WideCharToMultiByte(CP_UTF8, 0, b, -1, out, (int)cap - 1, NULL, NULL);
    out[n > 0 ? (cap - 1) : 0] = '\0';
}

static void elem_handle(const char *aid, int idx, char out[65]) {
    size_t p = 0;
    if (aid && aid[0]) {
        for (size_t i = 0; aid[i] && p < 56; i++) {
            char c = aid[i];
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_') out[p++] = c;
        }
    }
    if (p == 0) snprintf(out, 65, "el_%d", idx);
    else out[p] = '\0';
}

typedef struct WalkCtx {
    IUIAutomationTreeWalker *walker;
    char *buf; size_t cap, pos;
    int count, max_nodes;
} WalkCtx;

static void walk_tree(WalkCtx *w, IUIAutomationElement *el, int depth) {
    if (!el || depth > 8 || w->count >= w->max_nodes || w->pos + 256 >= w->cap) return;
    CONTROLTYPEID ct = 0;
    BOOL is_pwd = FALSE, is_en = TRUE;
    IUIAutomationElement_get_CurrentControlType(el, &ct);
    IUIAutomationElement_get_CurrentIsPassword(el, &is_pwd);
    IUIAutomationElement_get_CurrentIsEnabled(el, &is_en);

    UIA_HWND nhwnd = NULL;
    if (!is_pwd && SUCCEEDED(IUIAutomationElement_get_CurrentNativeWindowHandle(el, &nhwnd)) && nhwnd) {
        if (ct == UIA_EditControlTypeId && (GetWindowLongPtrW((HWND)nhwnd, GWL_STYLE) & ES_PASSWORD)) {
            is_pwd = TRUE;
        }
    }

    BSTR bName = NULL, bAid = NULL;
    IUIAutomationElement_get_CurrentName(el, &bName);
    IUIAutomationElement_get_CurrentAutomationId(el, &bAid);
    char name_u[128], aid_u[128];
    bstr_utf8(bName, name_u, sizeof(name_u));
    bstr_utf8(bAid, aid_u, sizeof(aid_u));
    if (bName) SysFreeString(bName);
    if (bAid) SysFreeString(bAid);

    IUnknown *pat = NULL;
    int p_inv = 0, p_tog = 0, p_sel = 0, tstate = -1;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(el, UIA_InvokePatternId, &pat)) && pat) {
        p_inv = 1; IUnknown_Release(pat); pat = NULL;
    }
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(el, UIA_TogglePatternId, &pat)) && pat) {
        p_tog = 1;
        IUIAutomationTogglePattern *tp = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface(pat, &IID_IUIAutomationTogglePattern, (void **)&tp)) && tp) {
            enum ToggleState ts = ToggleState_Off;
            if (SUCCEEDED(IUIAutomationTogglePattern_get_CurrentToggleState(tp, &ts))) tstate = (int)ts;
            IUIAutomationTogglePattern_Release(tp);
        }
        IUnknown_Release(pat); pat = NULL;
    }
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(el, UIA_SelectionItemPatternId, &pat)) && pat) {
        p_sel = 1; IUnknown_Release(pat); pat = NULL;
    }

    if (depth > 0) {
        char eid[65];
        elem_handle(aid_u, w->count, eid);
        const char *disp = is_pwd ? "[REDACTED]" : name_u;
        int n = snprintf(w->buf + w->pos, w->cap - w->pos,
                         "%s{\"element\":\"%s\",\"role\":\"%s\",\"name\":\"",
                         w->count ? "," : "", eid, ct_role(ct));
        if (n > 0 && w->pos + (size_t)n < w->cap) w->pos += (size_t)n;
        w->pos = esc_append(w->buf, w->cap, w->pos, disp);
        n = snprintf(w->buf + w->pos, w->cap - w->pos,
                     "\",\"enabled\":%s,\"redacted\":%s,\"toggleState\":%d,\"patterns\":[%s%s%s%s%s]}",
                     is_en ? "true" : "false", is_pwd ? "true" : "false", tstate,
                     p_inv ? "\"invoke\"" : "",
                     (p_inv && (p_tog || p_sel)) ? "," : "",
                     p_tog ? "\"toggle\"" : "",
                     (p_tog && p_sel) ? "," : "",
                     p_sel ? "\"select\"" : "");
        if (n > 0 && w->pos + (size_t)n < w->cap) w->pos += (size_t)n;
        w->count++;
    }

    IUIAutomationElement *child = NULL;
    if (SUCCEEDED(IUIAutomationTreeWalker_GetFirstChildElement(w->walker, el, &child))) {
        while (child && w->count < w->max_nodes) {
            walk_tree(w, child, depth + 1);
            IUIAutomationElement *next = NULL;
            HRESULT hr = IUIAutomationTreeWalker_GetNextSiblingElement(w->walker, child, &next);
            IUIAutomationElement_Release(child);
            if (FAILED(hr)) break;
            child = next;
        }
    }
}

int32_t haemo_uia_read_tree(uint64_t hwnd_u64, uint8_t *out_json, size_t out_cap) {
    HWND hwnd = (HWND)(uintptr_t)hwnd_u64;
    if (!hwnd || !IsWindow(hwnd) || !out_json || out_cap < 16) return -1;
    HRESULT hrInit = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IUIAutomation *uia = NULL;
    if (FAILED(CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IUIAutomation, (void **)&uia)) || !uia) {
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return -2;
    }
    IUIAutomationElement *root = NULL;
    if (FAILED(IUIAutomation_ElementFromHandle(uia, (UIA_HWND)hwnd, &root)) || !root) {
        IUIAutomation_Release(uia);
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return -3;
    }
    IUIAutomationTreeWalker *walker = NULL;
    if (FAILED(IUIAutomation_get_ControlViewWalker(uia, &walker)) || !walker) {
        IUIAutomationElement_Release(root); IUIAutomation_Release(uia);
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return -4;
    }
    WalkCtx w = { walker, (char *)out_json, out_cap, 0, 0, 128 };
    w.buf[w.pos++] = '[';
    walk_tree(&w, root, 0);
    if (w.pos + 2 <= w.cap) w.buf[w.pos++] = ']';

    IUIAutomationTreeWalker_Release(walker);
    IUIAutomationElement_Release(root);
    IUIAutomation_Release(uia);
    if (SUCCEEDED(hrInit)) CoUninitialize();
    return (int32_t)w.pos;
}

typedef struct FindCtx {
    IUIAutomationTreeWalker *walker;
    const char *target_id;
    int idx;
    IUIAutomationElement *found;
} FindCtx;

static void find_elem(FindCtx *f, IUIAutomationElement *el, int depth) {
    if (!el || f->found || depth > 8 || f->idx >= 128) return;
    if (depth > 0) {
        BSTR bAid = NULL;
        IUIAutomationElement_get_CurrentAutomationId(el, &bAid);
        char aid_u[128]; bstr_utf8(bAid, aid_u, sizeof(aid_u));
        if (bAid) SysFreeString(bAid);
        char eid[65]; elem_handle(aid_u, f->idx, eid);
        f->idx++;
        if (strcmp(eid, f->target_id) == 0) {
            IUIAutomationElement_AddRef(el);
            f->found = el;
            return;
        }
    }
    IUIAutomationElement *child = NULL;
    if (SUCCEEDED(IUIAutomationTreeWalker_GetFirstChildElement(f->walker, el, &child))) {
        while (child && !f->found) {
            find_elem(f, child, depth + 1);
            IUIAutomationElement *next = NULL;
            HRESULT hr = IUIAutomationTreeWalker_GetNextSiblingElement(f->walker, child, &next);
            IUIAutomationElement_Release(child);
            if (FAILED(hr)) break;
            child = next;
        }
    }
}

int32_t haemo_uia_act_background(uint64_t hwnd_u64, const uint8_t *elem_id, size_t elem_len, int32_t action_kind) {
    HWND hwnd = (HWND)(uintptr_t)hwnd_u64;
    if (!hwnd || !IsWindow(hwnd) || !elem_id || elem_len == 0 || elem_len > 64) return -1;
    char target[65]; memcpy(target, elem_id, elem_len); target[elem_len] = '\0';

    HRESULT hrInit = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IUIAutomation *uia = NULL;
    if (FAILED(CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IUIAutomation, (void **)&uia)) || !uia) {
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return -2;
    }
    IUIAutomationElement *root = NULL;
    if (FAILED(IUIAutomation_ElementFromHandle(uia, (UIA_HWND)hwnd, &root)) || !root) {
        IUIAutomation_Release(uia);
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return -3;
    }
    IUIAutomationTreeWalker *walker = NULL;
    if (FAILED(IUIAutomation_get_ControlViewWalker(uia, &walker)) || !walker) {
        IUIAutomationElement_Release(root); IUIAutomation_Release(uia);
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return -4;
    }

    FindCtx f = { walker, target, 0, NULL };
    find_elem(&f, root, 0);
    int32_t rc = -10;
    if (f.found) {
        BOOL enabled = TRUE, is_pwd = FALSE;
        IUIAutomationElement_get_CurrentIsEnabled(f.found, &enabled);
        IUIAutomationElement_get_CurrentIsPassword(f.found, &is_pwd);
        if (!enabled || is_pwd) {
            rc = -12;
        } else {
            IUnknown *p = NULL;
            if (action_kind == 1 && SUCCEEDED(IUIAutomationElement_GetCurrentPattern(f.found, UIA_InvokePatternId, &p)) && p) {
                IUIAutomationInvokePattern *inv = NULL;
                if (SUCCEEDED(IUnknown_QueryInterface(p, &IID_IUIAutomationInvokePattern, (void **)&inv)) && inv) {
                    rc = SUCCEEDED(IUIAutomationInvokePattern_Invoke(inv)) ? 0 : -13;
                    IUIAutomationInvokePattern_Release(inv);
                }
                IUnknown_Release(p);
            } else if (action_kind == 2 && SUCCEEDED(IUIAutomationElement_GetCurrentPattern(f.found, UIA_TogglePatternId, &p)) && p) {
                IUIAutomationTogglePattern *tog = NULL;
                if (SUCCEEDED(IUnknown_QueryInterface(p, &IID_IUIAutomationTogglePattern, (void **)&tog)) && tog) {
                    rc = SUCCEEDED(IUIAutomationTogglePattern_Toggle(tog)) ? 0 : -13;
                    IUIAutomationTogglePattern_Release(tog);
                }
                IUnknown_Release(p);
            } else if (action_kind == 3 && SUCCEEDED(IUIAutomationElement_GetCurrentPattern(f.found, UIA_SelectionItemPatternId, &p)) && p) {
                IUIAutomationSelectionItemPattern *sel = NULL;
                if (SUCCEEDED(IUnknown_QueryInterface(p, &IID_IUIAutomationSelectionItemPattern, (void **)&sel)) && sel) {
                    rc = SUCCEEDED(IUIAutomationSelectionItemPattern_Select(sel)) ? 0 : -13;
                    IUIAutomationSelectionItemPattern_Release(sel);
                }
                IUnknown_Release(p);
            } else {
                rc = -11;
            }
        }
        IUIAutomationElement_Release(f.found);
    }

    IUIAutomationTreeWalker_Release(walker);
    IUIAutomationElement_Release(root);
    IUIAutomation_Release(uia);
    if (SUCCEEDED(hrInit)) CoUninitialize();
    return rc;
}
