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

// ---------- Windows Desktop Session & Protected-Window Guard ----------

// Returns bitmask: bit 0 = interactive "Default" desktop available (0 => locked / Winlogon / UAC secure desktop!)
// bit 1 = current process elevated (0 = standard user)
int32_t haemo_desktop_status(void) {
    int32_t flags = 0;
    HDESK hdesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (hdesk) {
        wchar_t name[128] = {0};
        DWORD need = 0;
        if (GetUserObjectInformationW(hdesk, UOI_NAME, name, sizeof(name), &need)) {
            if (_wcsicmp(name, L"Default") == 0) flags |= 1;
        }
        CloseDesktop(hdesk);
    }
    HANDLE tok = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok) && tok) {
        TOKEN_ELEVATION elev; DWORD sz = 0;
        if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &sz) && elev.TokenIsElevated) {
            flags |= 2;
        }
        CloseHandle(tok);
    }
    return flags;
}

static int hwnd_is_protected(HWND hwnd) {
    DWORD aff = 0;
    if (GetWindowDisplayAffinity(hwnd, &aff) && (aff == 0x11 || aff == 0x01)) return 1;
    return 0;
}

// ---------- Resident Windows UI Automation COM Engine (Zero Per-Call CoCreateInstance!) ----------

typedef struct HaemoUiaResident {
    IUIAutomation           *uia;
    IUIAutomationTreeWalker *walker;
    IUIAutomationCondition  *true_cond;
    IUIAutomationCacheRequest *cache_req;
    int                      com_init;
} HaemoUiaResident;

uint64_t haemo_uia_open(void) {
    HRESULT hrInit = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IUIAutomation *uia = NULL;
    if (FAILED(CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IUIAutomation, (void **)&uia)) || !uia) {
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return 0;
    }
    IUIAutomationTreeWalker *walker = NULL;
    if (FAILED(IUIAutomation_get_ControlViewWalker(uia, &walker)) || !walker) {
        IUIAutomation_Release(uia);
        if (SUCCEEDED(hrInit)) CoUninitialize();
        return 0;
    }
    HaemoUiaResident *r = (HaemoUiaResident *)calloc(1, sizeof(HaemoUiaResident));
    r->uia = uia;
    r->walker = walker;
    r->com_init = SUCCEEDED(hrInit) ? 1 : 0;

    // Pre-build resident single-IPC CacheRequest for 10x+ faster UIA observation!
    IUIAutomation_CreateTrueCondition(uia, &r->true_cond);
    if (SUCCEEDED(IUIAutomation_CreateCacheRequest(uia, &r->cache_req)) && r->cache_req) {
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_ControlTypePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_NamePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_AutomationIdPropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_BoundingRectanglePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsEnabledPropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_HasKeyboardFocusPropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsPasswordPropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_NativeWindowHandlePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsInvokePatternAvailablePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsTogglePatternAvailablePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsSelectionItemPatternAvailablePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsValuePatternAvailablePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsExpandCollapsePatternAvailablePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsScrollPatternAvailablePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_ValueValuePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_ToggleToggleStatePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_ExpandCollapseExpandCollapseStatePropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_SelectionItemIsSelectedPropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_RuntimeIdPropertyId);
        IUIAutomationCacheRequest_AddProperty(r->cache_req, UIA_IsTextPatternAvailablePropertyId);
        IUIAutomationCacheRequest_put_TreeScope(r->cache_req, TreeScope_Element);
    }
    return (uint64_t)(uintptr_t)r;
}

void haemo_uia_close(uint64_t h) {
    HaemoUiaResident *r = (HaemoUiaResident *)(uintptr_t)h;
    if (!r) return;
    if (r->cache_req) IUIAutomationCacheRequest_Release(r->cache_req);
    if (r->true_cond) IUIAutomationCondition_Release(r->true_cond);
    if (r->walker) IUIAutomationTreeWalker_Release(r->walker);
    if (r->uia) IUIAutomation_Release(r->uia);
    if (r->com_init) CoUninitialize();
    free(r);
}

static const char *ct_role(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId:      return "button";
        case UIA_CheckBoxControlTypeId:    return "checkbox";
        case UIA_EditControlTypeId:        return "edit";
        case UIA_TextControlTypeId:        return "text";
        case UIA_ListItemControlTypeId:    return "listitem";
        case UIA_ListControlTypeId:        return "list";
        case UIA_ComboBoxControlTypeId:    return "combobox";
        case UIA_MenuItemControlTypeId:    return "menuitem";
        case UIA_TabItemControlTypeId:     return "tabitem";
        case UIA_RadioButtonControlTypeId: return "radio";
        case UIA_TreeItemControlTypeId:    return "treeitem";
        case UIA_DocumentControlTypeId:    return "document";
        case UIA_HyperlinkControlTypeId:   return "link";
        case UIA_WindowControlTypeId:      return "window";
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
    int count, max_nodes, max_depth, truncated;
    RECT win_rc;
} WalkCtx;

static void walk_tree_v2(WalkCtx *w, IUIAutomationElement *el, int depth) {
    if (!el) return;
    if (depth > w->max_depth || w->count >= w->max_nodes || w->pos + 384 >= w->cap) {
        w->truncated = 1;
        return;
    }
    CONTROLTYPEID ct = 0;
    BOOL is_pwd = FALSE, is_en = TRUE, is_foc = FALSE;
    RECT br = {0, 0, 0, 0};
    IUIAutomationElement_get_CurrentControlType(el, &ct);
    IUIAutomationElement_get_CurrentIsPassword(el, &is_pwd);
    IUIAutomationElement_get_CurrentIsEnabled(el, &is_en);
    IUIAutomationElement_get_CurrentHasKeyboardFocus(el, &is_foc);
    IUIAutomationElement_get_CurrentBoundingRectangle(el, &br);

    UIA_HWND nhwnd = NULL;
    if (!is_pwd && SUCCEEDED(IUIAutomationElement_get_CurrentNativeWindowHandle(el, &nhwnd)) && nhwnd) {
        if (ct == UIA_EditControlTypeId && (GetWindowLongPtrW((HWND)nhwnd, GWL_STYLE) & ES_PASSWORD)) {
            is_pwd = TRUE;
        }
    }

    BSTR bName = NULL, bAid = NULL;
    IUIAutomationElement_get_CurrentName(el, &bName);
    IUIAutomationElement_get_CurrentAutomationId(el, &bAid);
    char name_u[128], aid_u[128], val_u[128];
    val_u[0] = '\0';
    bstr_utf8(bName, name_u, sizeof(name_u));
    bstr_utf8(bAid, aid_u, sizeof(aid_u));
    if (bName) SysFreeString(bName);
    if (bAid) SysFreeString(bAid);

    IUnknown *pat = NULL;
    int p_inv = 0, p_tog = 0, p_sel = 0, p_val = 0, p_exp = 0, p_scr = 0;
    int tstate = -1, estate = -1, sstate = -1;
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
        p_sel = 1;
        IUIAutomationSelectionItemPattern *sp = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface(pat, &IID_IUIAutomationSelectionItemPattern, (void **)&sp)) && sp) {
            BOOL iss = FALSE;
            if (SUCCEEDED(IUIAutomationSelectionItemPattern_get_CurrentIsSelected(sp, &iss))) sstate = iss ? 1 : 0;
            IUIAutomationSelectionItemPattern_Release(sp);
        }
        IUnknown_Release(pat); pat = NULL;
    }
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(el, UIA_ValuePatternId, &pat)) && pat) {
        p_val = 1;
        if (!is_pwd) {
            IUIAutomationValuePattern *vp = NULL;
            if (SUCCEEDED(IUnknown_QueryInterface(pat, &IID_IUIAutomationValuePattern, (void **)&vp)) && vp) {
                BSTR bv = NULL;
                if (SUCCEEDED(IUIAutomationValuePattern_get_CurrentValue(vp, &bv)) && bv) {
                    bstr_utf8(bv, val_u, sizeof(val_u));
                    SysFreeString(bv);
                }
                IUIAutomationValuePattern_Release(vp);
            }
        }
        IUnknown_Release(pat); pat = NULL;
    }
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(el, UIA_ExpandCollapsePatternId, &pat)) && pat) {
        p_exp = 1;
        IUIAutomationExpandCollapsePattern *ep = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface(pat, &IID_IUIAutomationExpandCollapsePattern, (void **)&ep)) && ep) {
            enum ExpandCollapseState es = ExpandCollapseState_Collapsed;
            if (SUCCEEDED(IUIAutomationExpandCollapsePattern_get_CurrentExpandCollapseState(ep, &es))) estate = (int)es;
            IUIAutomationExpandCollapsePattern_Release(ep);
        }
        IUnknown_Release(pat); pat = NULL;
    }
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(el, UIA_ScrollPatternId, &pat)) && pat) {
        p_scr = 1; IUnknown_Release(pat); pat = NULL;
    }

    if (depth > 0) {
        char eid[65];
        elem_handle(aid_u, w->count, eid);
        const char *disp = is_pwd ? "[REDACTED]" : name_u;
        const char *vdisp = is_pwd ? "[REDACTED]" : val_u;
        int rx = br.left - w->win_rc.left;
        int ry = br.top - w->win_rc.top;
        int rw = br.right - br.left;
        int rh = br.bottom - br.top;
        int n = snprintf(w->buf + w->pos, w->cap - w->pos,
                         "%s{\"element\":\"%s\",\"role\":\"%s\",\"name\":\"",
                         w->count ? "," : "", eid, ct_role(ct));
        if (n > 0 && w->pos + (size_t)n < w->cap) w->pos += (size_t)n;
        w->pos = esc_append(w->buf, w->cap, w->pos, disp);
        n = snprintf(w->buf + w->pos, w->cap - w->pos, "\",\"value\":\"");
        if (n > 0 && w->pos + (size_t)n < w->cap) w->pos += (size_t)n;
        w->pos = esc_append(w->buf, w->cap, w->pos, vdisp);
        // Build compact patterns array
        char pats[96]; pats[0] = '\0';
        int pc = 0;
        if (p_inv) { strcat(pats, "\"invoke\""); pc++; }
        if (p_tog) { if (pc++) strcat(pats, ","); strcat(pats, "\"toggle\""); }
        if (p_sel) { if (pc++) strcat(pats, ","); strcat(pats, "\"select\""); }
        if (p_val && !is_pwd) { if (pc++) strcat(pats, ","); strcat(pats, "\"set_value\""); }
        if (p_exp) { if (pc++) strcat(pats, ","); strcat(pats, "\"expand\",\"collapse\""); }
        if (p_scr) { if (pc++) strcat(pats, ","); strcat(pats, "\"scroll\""); }
        n = snprintf(w->buf + w->pos, w->cap - w->pos,
                     "\",\"bounds\":[%d,%d,%d,%d],\"enabled\":%s,\"focused\":%s,\"redacted\":%s,\"toggleState\":%d,\"expandState\":%d,\"selected\":%d,\"patterns\":[%s]}",
                     rx, ry, rw, rh,
                     is_en ? "true" : "false", is_foc ? "true" : "false", is_pwd ? "true" : "false",
                     tstate, estate, sstate, pats);
        if (n > 0 && w->pos + (size_t)n < w->cap) w->pos += (size_t)n;
        w->count++;
    }

    IUIAutomationElement *child = NULL;
    if (SUCCEEDED(IUIAutomationTreeWalker_GetFirstChildElement(w->walker, el, &child))) {
        while (child && w->count < w->max_nodes) {
            walk_tree_v2(w, child, depth + 1);
            IUIAutomationElement *next = NULL;
            HRESULT hr = IUIAutomationTreeWalker_GetNextSiblingElement(w->walker, child, &next);
            IUIAutomationElement_Release(child);
            if (FAILED(hr)) break;
            child = next;
        }
        if (child) { w->truncated = 1; IUIAutomationElement_Release(child); }
    }
}

static int cached_bool_prop(IUIAutomationElement *el, PROPERTYID pid) {
    VARIANT v; VariantInit(&v);
    int res = 0;
    if (SUCCEEDED(IUIAutomationElement_GetCachedPropertyValue(el, pid, &v))) {
        if (v.vt == VT_BOOL && v.boolVal != VARIANT_FALSE) res = 1;
        VariantClear(&v);
    }
    return res;
}

static int cached_int_prop(IUIAutomationElement *el, PROPERTYID pid, int def) {
    VARIANT v; VariantInit(&v);
    int res = def;
    if (SUCCEEDED(IUIAutomationElement_GetCachedPropertyValue(el, pid, &v))) {
        if (v.vt == VT_I4) res = (int)v.lVal;
        else if (v.vt == VT_BOOL) res = (v.boolVal != VARIANT_FALSE) ? 1 : 0;
        VariantClear(&v);
    }
    return res;
}

static void cached_str_prop(IUIAutomationElement *el, PROPERTYID pid, char *out, size_t cap) {
    out[0] = '\0';
    VARIANT v; VariantInit(&v);
    if (SUCCEEDED(IUIAutomationElement_GetCachedPropertyValue(el, pid, &v))) {
        if (v.vt == VT_BSTR && v.bstrVal) bstr_utf8(v.bstrVal, out, cap);
        VariantClear(&v);
    }
}

static void cached_runtime_id(IUIAutomationElement *el, char *out, size_t cap) {
    out[0] = '\0';
    VARIANT v; VariantInit(&v);
    if (SUCCEEDED(IUIAutomationElement_GetCachedPropertyValue(el, UIA_RuntimeIdPropertyId, &v))) {
        if ((v.vt == (VT_ARRAY | VT_I4)) && v.parray) {
            LONG lb = 0, ub = -1;
            if (SUCCEEDED(SafeArrayGetLBound(v.parray, 1, &lb)) &&
                SUCCEEDED(SafeArrayGetUBound(v.parray, 1, &ub)) && ub >= lb) {
                int32_t *vals = NULL;
                if (SUCCEEDED(SafeArrayAccessData(v.parray, (void **)&vals)) && vals) {
                    size_t p = 0;
                    int cnt = (int)(ub - lb + 1);
                    if (cnt > 8) cnt = 8;
                    p += (size_t)snprintf(out + p, cap - p, "r:");
                    for (int k = 0; k < cnt && p + 12 < cap; k++) {
                        p += (size_t)snprintf(out + p, cap - p, "%s%d", k ? "." : "", (int)vals[k]);
                    }
                    SafeArrayUnaccessData(v.parray);
                }
            }
        }
        VariantClear(&v);
    }
}

static void read_text_pattern_preview(IUIAutomationElement *el, char *out, size_t cap) {
    out[0] = '\0';
    IUnknown *pat = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(el, UIA_TextPatternId, &pat)) && pat) {
        IUIAutomationTextPattern *tp = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface(pat, &IID_IUIAutomationTextPattern, (void **)&tp)) && tp) {
            IUIAutomationTextRange *rng = NULL;
            if (SUCCEEDED(IUIAutomationTextPattern_get_DocumentRange(tp, &rng)) && rng) {
                BSTR bt = NULL;
                if (SUCCEEDED(IUIAutomationTextRange_GetText(rng, 256, &bt)) && bt) {
                    bstr_utf8(bt, out, cap);
                    SysFreeString(bt);
                }
                IUIAutomationTextRange_Release(rng);
            }
            IUIAutomationTextPattern_Release(tp);
        }
        IUnknown_Release(pat);
    }
}

static int aid_already_seen(char seen[][65], int seen_cnt, const char *id) {
    for (int i = 0; i < seen_cnt; i++) {
        if (strcmp(seen[i], id) == 0) return 1;
    }
    return 0;
}

// Resident single-IPC batched UIA tree read (FindAllBuildCache -> zero per-node COM round-trips!).
// meta2 (optional): meta2[0] = node_count, meta2[1] = truncated (0/1).
int32_t haemo_uia_read_tree_v2(uint64_t uia_h, uint64_t hwnd_u64, int32_t max_elements, int32_t max_depth,
                               uint8_t *out_json, size_t out_cap, int32_t *meta2, size_t meta_len) {
    HWND hwnd = (HWND)(uintptr_t)hwnd_u64;
    if (!hwnd || !IsWindow(hwnd) || !out_json || out_cap < 16) return -1;
    if ((haemo_desktop_status() & 1) == 0) return -21; // Desktop locked / secure desktop -> fail closed!
    if (hwnd_is_protected(hwnd)) return -20;           // WDA_EXCLUDEFROMCAPTURE -> fail closed!

    HaemoUiaResident *r = (HaemoUiaResident *)(uintptr_t)uia_h;
    uint64_t temp_h = 0;
    if (!r) {
        temp_h = haemo_uia_open();
        r = (HaemoUiaResident *)(uintptr_t)temp_h;
        if (!r) return -2;
    }

    IUIAutomationElement *root = NULL;
    if (FAILED(IUIAutomation_ElementFromHandle(r->uia, (UIA_HWND)hwnd, &root)) || !root) {
        if (temp_h) haemo_uia_close(temp_h);
        return -3;
    }
    RECT wrc = {0, 0, 0, 0};
    GetWindowRect(hwnd, &wrc);
    int mn = (max_elements > 0 && max_elements <= 512) ? max_elements : 128;

    // Fast path: single-IPC FindAllBuildCache fetches all descendants + all 18 properties at once!
    IUIAutomationElementArray *arr = NULL;
    if (r->true_cond && r->cache_req &&
        SUCCEEDED(IUIAutomationElement_FindAllBuildCache(root, TreeScope_Descendants, r->true_cond, r->cache_req, &arr)) && arr) {
        int total = 0;
        IUIAutomationElementArray_get_Length(arr, &total);
        char *buf = (char *)out_json;
        size_t pos = 0;
        buf[pos++] = '[';
        int emitted = 0, trunc = 0;
        char (*seen)[65] = (char (*)[65])calloc((size_t)(mn > 0 ? mn : 1), 65);
        for (int i = 0; i < total; i++) {
            if (emitted >= mn || pos + 512 >= out_cap) { trunc = 1; break; }
            IUIAutomationElement *el = NULL;
            if (FAILED(IUIAutomationElementArray_GetElement(arr, i, &el)) || !el) continue;

            CONTROLTYPEID ct = 0;
            BOOL is_pwd = FALSE, is_en = TRUE, is_foc = FALSE;
            RECT br = {0, 0, 0, 0};
            UIA_HWND nhwnd = NULL;
            IUIAutomationElement_get_CachedControlType(el, &ct);
            IUIAutomationElement_get_CachedIsPassword(el, &is_pwd);
            IUIAutomationElement_get_CachedIsEnabled(el, &is_en);
            IUIAutomationElement_get_CachedHasKeyboardFocus(el, &is_foc);
            IUIAutomationElement_get_CachedBoundingRectangle(el, &br);
            IUIAutomationElement_get_CachedNativeWindowHandle(el, &nhwnd);
            if (!is_pwd && nhwnd && ct == UIA_EditControlTypeId && (GetWindowLongPtrW((HWND)nhwnd, GWL_STYLE) & ES_PASSWORD)) {
                is_pwd = TRUE;
            }
            BSTR bName = NULL, bAid = NULL;
            IUIAutomationElement_get_CachedName(el, &bName);
            IUIAutomationElement_get_CachedAutomationId(el, &bAid);
            char name_u[128], aid_u[128], val_u[256], rid_u[65];
            bstr_utf8(bName, name_u, sizeof(name_u));
            bstr_utf8(bAid, aid_u, sizeof(aid_u));
            if (bName) SysFreeString(bName);
            if (bAid) SysFreeString(bAid);
            cached_runtime_id(el, rid_u, sizeof(rid_u));

            int p_inv = cached_bool_prop(el, UIA_IsInvokePatternAvailablePropertyId);
            int p_tog = cached_bool_prop(el, UIA_IsTogglePatternAvailablePropertyId);
            int p_sel = cached_bool_prop(el, UIA_IsSelectionItemPatternAvailablePropertyId);
            int p_val = cached_bool_prop(el, UIA_IsValuePatternAvailablePropertyId);
            int p_exp = cached_bool_prop(el, UIA_IsExpandCollapsePatternAvailablePropertyId);
            int p_scr = cached_bool_prop(el, UIA_IsScrollPatternAvailablePropertyId);
            int p_txt = cached_bool_prop(el, UIA_IsTextPatternAvailablePropertyId);
            int tstate = p_tog ? cached_int_prop(el, UIA_ToggleToggleStatePropertyId, -1) : -1;
            int estate = p_exp ? cached_int_prop(el, UIA_ExpandCollapseExpandCollapseStatePropertyId, -1) : -1;
            int sstate = p_sel ? cached_int_prop(el, UIA_SelectionItemIsSelectedPropertyId, -1) : -1;
            val_u[0] = '\0';
            if (p_val && !is_pwd) cached_str_prop(el, UIA_ValueValuePropertyId, val_u, sizeof(val_u));
            // Real-app WinUI3/RichEdit Document text extraction (e.g. Windows 11 Notepad!)
            if (val_u[0] == '\0' && p_txt && !is_pwd && (ct == UIA_DocumentControlTypeId || ct == UIA_EditControlTypeId)) {
                read_text_pattern_preview(el, val_u, sizeof(val_u));
            }
            IUIAutomationElement_Release(el);

            // Skip empty non-interactive layout containers (WinUI/Electron chrome noise)
            int any_pat = p_inv | p_tog | p_sel | p_val | p_exp | p_scr | p_txt;
            if (!any_pat && !is_pwd && name_u[0] == '\0' && val_u[0] == '\0' &&
                (ct == UIA_GroupControlTypeId || ct == UIA_PaneControlTypeId || ct == UIA_CustomControlTypeId || ct == UIA_ImageControlTypeId)) {
                continue;
            }

            char eid[65];
            if (aid_u[0] != '\0' && strlen(aid_u) < 60 && (!seen || !aid_already_seen(seen, emitted, aid_u))) {
                elem_handle(aid_u, emitted, eid);
            } else if (rid_u[0] != '\0') {
                strncpy(eid, rid_u, 64); eid[64] = '\0';
            } else {
                elem_handle("", emitted, eid);
            }
            if (seen && emitted < mn) { strncpy(seen[emitted], eid, 64); seen[emitted][64] = '\0'; }

            const char *disp = is_pwd ? "[REDACTED]" : name_u;
            const char *vdisp = is_pwd ? "[REDACTED]" : val_u;
            int rx = br.left - wrc.left, ry = br.top - wrc.top;
            int rw = br.right - br.left, rh = br.bottom - br.top;
            int n = snprintf(buf + pos, out_cap - pos, "%s{\"element\":\"%s\",\"role\":\"%s\",\"name\":\"", emitted ? "," : "", eid, ct_role(ct));
            if (n > 0 && pos + (size_t)n < out_cap) pos += (size_t)n;
            pos = esc_append(buf, out_cap, pos, disp);
            n = snprintf(buf + pos, out_cap - pos, "\",\"value\":\"");
            if (n > 0 && pos + (size_t)n < out_cap) pos += (size_t)n;
            pos = esc_append(buf, out_cap, pos, vdisp);
            char pats[128]; pats[0] = '\0'; int pc = 0;
            if (p_inv) { strcat(pats, "\"invoke\""); pc++; }
            if (p_tog) { if (pc++) strcat(pats, ","); strcat(pats, "\"toggle\""); }
            if (p_sel) { if (pc++) strcat(pats, ","); strcat(pats, "\"select\""); }
            if (p_val && !is_pwd) { if (pc++) strcat(pats, ","); strcat(pats, "\"set_value\""); }
            if ((p_val || p_txt) && !is_pwd && (ct == UIA_EditControlTypeId || ct == UIA_DocumentControlTypeId)) { if (pc++) strcat(pats, ","); strcat(pats, "\"type_text\""); }
            if (p_exp) { if (pc++) strcat(pats, ","); strcat(pats, "\"expand\",\"collapse\""); }
            if (p_scr) { if (pc++) strcat(pats, ","); strcat(pats, "\"scroll\""); }
            n = snprintf(buf + pos, out_cap - pos,
                         "\",\"bounds\":[%d,%d,%d,%d],\"enabled\":%s,\"focused\":%s,\"redacted\":%s,\"toggleState\":%d,\"expandState\":%d,\"selected\":%d,\"patterns\":[%s]}",
                         rx, ry, rw, rh, is_en ? "true" : "false", is_foc ? "true" : "false", is_pwd ? "true" : "false",
                         tstate, estate, sstate, pats);
            if (n > 0 && pos + (size_t)n < out_cap) pos += (size_t)n;
            emitted++;
        }
        if (seen) free(seen);
        if (pos + 2 <= out_cap) buf[pos++] = ']';
        if (meta2 && meta_len >= 2) { meta2[0] = emitted; meta2[1] = trunc; }
        IUIAutomationElementArray_Release(arr);
        IUIAutomationElement_Release(root);
        if (temp_h) haemo_uia_close(temp_h);
        return (int32_t)pos;
    }

    // Fallback walker if FindAllBuildCache unavailable
    int md = (max_depth > 0 && max_depth <= 32) ? max_depth : 8;
    WalkCtx w = { r->walker, (char *)out_json, out_cap, 0, 0, mn, md, 0, wrc };
    w.buf[w.pos++] = '[';
    walk_tree_v2(&w, root, 0);
    if (w.pos + 2 <= w.cap) w.buf[w.pos++] = ']';
    if (meta2 && meta_len >= 2) { meta2[0] = w.count; meta2[1] = w.truncated; }

    IUIAutomationElement_Release(root);
    if (temp_h) haemo_uia_close(temp_h);
    return (int32_t)w.pos;
}

int32_t haemo_uia_read_tree(uint64_t hwnd_u64, uint8_t *out_json, size_t out_cap) {
    return haemo_uia_read_tree_v2(0, hwnd_u64, 128, 8, out_json, out_cap, NULL, 0);
}

typedef struct FindCtx {
    IUIAutomationTreeWalker *walker;
    const char *target_id;
    int idx;
    IUIAutomationElement *found;
} FindCtx;

static void find_elem(FindCtx *f, IUIAutomationElement *el, int depth) {
    if (!el || f->found || depth > 16 || f->idx >= 512) return;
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

static int send_fg_named_key(const char *spec) {
    if (!spec || !spec[0]) return -11;
    // Block restricted security/system shell shortcuts unconditionally!
    if (_stricmp(spec, "ctrl+alt+del") == 0 || _stricmp(spec, "win+l") == 0 ||
        _stricmp(spec, "alt+f4") == 0 || _stricmp(spec, "alt+tab") == 0) {
        return -12;
    }
    WORD mod = 0, vk = 0;
    const char *k = spec;
    if (_strnicmp(spec, "ctrl+", 5) == 0) { mod = VK_CONTROL; k = spec + 5; }
    else if (_strnicmp(spec, "shift+", 6) == 0) { mod = VK_SHIFT; k = spec + 6; }
    else if (_strnicmp(spec, "alt+", 4) == 0) { mod = VK_MENU; k = spec + 4; }

    if (_stricmp(k, "enter") == 0 || _stricmp(k, "return") == 0) vk = VK_RETURN;
    else if (_stricmp(k, "tab") == 0) vk = VK_TAB;
    else if (_stricmp(k, "escape") == 0 || _stricmp(k, "esc") == 0) vk = VK_ESCAPE;
    else if (_stricmp(k, "backspace") == 0) vk = VK_BACK;
    else if (_stricmp(k, "delete") == 0 || _stricmp(k, "del") == 0) vk = VK_DELETE;
    else if (_stricmp(k, "space") == 0) vk = VK_SPACE;
    else if (_stricmp(k, "up") == 0) vk = VK_UP;
    else if (_stricmp(k, "down") == 0) vk = VK_DOWN;
    else if (_stricmp(k, "left") == 0) vk = VK_LEFT;
    else if (_stricmp(k, "right") == 0) vk = VK_RIGHT;
    else if (_stricmp(k, "home") == 0) vk = VK_HOME;
    else if (_stricmp(k, "end") == 0) vk = VK_END;
    else if (_stricmp(k, "pageup") == 0) vk = VK_PRIOR;
    else if (_stricmp(k, "pagedown") == 0) vk = VK_NEXT;
    else if (strlen(k) == 1 && ((k[0] >= 'a' && k[0] <= 'z') || (k[0] >= 'A' && k[0] <= 'Z') || (k[0] >= '0' && k[0] <= '9'))) {
        char ch = k[0];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        vk = (WORD)(unsigned char)ch;
    } else {
        return -11;
    }

    INPUT inps[4]; memset(inps, 0, sizeof(inps));
    UINT cnt = 0;
    if (mod) { inps[cnt].type = INPUT_KEYBOARD; inps[cnt].ki.wVk = mod; cnt++; }
    inps[cnt].type = INPUT_KEYBOARD; inps[cnt].ki.wVk = vk; cnt++;
    inps[cnt].type = INPUT_KEYBOARD; inps[cnt].ki.wVk = vk; inps[cnt].ki.dwFlags = KEYEVENTF_KEYUP; cnt++;
    if (mod) { inps[cnt].type = INPUT_KEYBOARD; inps[cnt].ki.wVk = mod; inps[cnt].ki.dwFlags = KEYEVENTF_KEYUP; cnt++; }
    return (SendInput(cnt, inps, sizeof(INPUT)) == cnt) ? 0 : -13;
}

// Resident UIA targeted action:
// action_kind: 1=invoke, 2=toggle, 3=select, 4=set_value, 5=expand, 6=collapse,
//              7=scroll_down, 8=scroll_up, 9=bg_click, 10=fg_click,
//              11=type_text (background-first), 12=fg_type (leased), 13=fg_key (leased)
// Return codes: 0=ok, -10=not_found, -11=unsupported, -12=denied(disabled/password/restricted), -13=failed, -20=protected, -21=locked
int32_t haemo_uia_act_v2(uint64_t uia_h, uint64_t hwnd_u64, const uint8_t *elem_id, size_t elem_len,
                         int32_t action_kind, const uint8_t *arg_utf8, size_t arg_len) {
    HWND hwnd = (HWND)(uintptr_t)hwnd_u64;
    if (!hwnd || !IsWindow(hwnd) || !elem_id || elem_len == 0 || elem_len > 64) return -1;
    if ((haemo_desktop_status() & 1) == 0) return -21;
    if (hwnd_is_protected(hwnd)) return -20;

    char target[65]; memcpy(target, elem_id, elem_len); target[elem_len] = '\0';
    HaemoUiaResident *r = (HaemoUiaResident *)(uintptr_t)uia_h;
    uint64_t temp_h = 0;
    if (!r) {
        temp_h = haemo_uia_open();
        r = (HaemoUiaResident *)(uintptr_t)temp_h;
        if (!r) return -2;
    }

    IUIAutomationElement *root = NULL;
    if (FAILED(IUIAutomation_ElementFromHandle(r->uia, (UIA_HWND)hwnd, &root)) || !root) {
        if (temp_h) haemo_uia_close(temp_h);
        return -3;
    }

    FindCtx f = { r->walker, target, 0, NULL };
    if (strncmp(target, "r:", 2) == 0) {
        // Fast single-IPC lookup by RuntimeId ("r:42.11665714...") for unnamed/duplicate real-app controls!
        int32_t rids[8]; int rcnt = 0;
        const char *p = target + 2;
        while (*p && rcnt < 8) {
            char *endp = NULL;
            long v = strtol(p, &endp, 10);
            if (endp == p) break;
            rids[rcnt++] = (int32_t)v;
            if (*endp == '.') p = endp + 1;
            else break;
        }
        if (rcnt > 0) {
            SAFEARRAY *sa = SafeArrayCreateVector(VT_I4, 0, (ULONG)rcnt);
            if (sa) {
                int32_t *dst = NULL;
                if (SUCCEEDED(SafeArrayAccessData(sa, (void **)&dst)) && dst) {
                    memcpy(dst, rids, (size_t)rcnt * sizeof(int32_t));
                    SafeArrayUnaccessData(sa);
                }
                VARIANT v_rid; VariantInit(&v_rid);
                v_rid.vt = VT_ARRAY | VT_I4;
                v_rid.parray = sa;
                IUIAutomationCondition *rid_cond = NULL;
                if (SUCCEEDED(IUIAutomation_CreatePropertyCondition(r->uia, UIA_RuntimeIdPropertyId, v_rid, &rid_cond)) && rid_cond) {
                    IUIAutomationElement_FindFirst(root, TreeScope_Descendants, rid_cond, &f.found);
                    IUIAutomationCondition_Release(rid_cond);
                }
                VariantClear(&v_rid);
            }
        }
    } else {
        // Fast single-IPC lookup by AutomationId before falling back to tree walk!
        wchar_t wtid[65] = {0};
        MultiByteToWideChar(CP_UTF8, 0, target, -1, wtid, 64);
        VARIANT v_aid; VariantInit(&v_aid);
        v_aid.vt = VT_BSTR; v_aid.bstrVal = SysAllocString(wtid);
        IUIAutomationCondition *aid_cond = NULL;
        if (v_aid.bstrVal && SUCCEEDED(IUIAutomation_CreatePropertyCondition(r->uia, UIA_AutomationIdPropertyId, v_aid, &aid_cond)) && aid_cond) {
            IUIAutomationElement_FindFirst(root, TreeScope_Descendants, aid_cond, &f.found);
            IUIAutomationCondition_Release(aid_cond);
        }
        VariantClear(&v_aid);
        if (!f.found) find_elem(&f, root, 0);
    }
    int32_t rc = -10;
    if (f.found) {
        BOOL enabled = TRUE, is_pwd = FALSE;
        IUIAutomationElement_get_CurrentIsEnabled(f.found, &enabled);
        IUIAutomationElement_get_CurrentIsPassword(f.found, &is_pwd);
        UIA_HWND nhwnd = NULL;
        if (!is_pwd && SUCCEEDED(IUIAutomationElement_get_CurrentNativeWindowHandle(f.found, &nhwnd)) && nhwnd) {
            CONTROLTYPEID ct = 0;
            IUIAutomationElement_get_CurrentControlType(f.found, &ct);
            if (ct == UIA_EditControlTypeId && (GetWindowLongPtrW((HWND)nhwnd, GWL_STYLE) & ES_PASSWORD)) is_pwd = TRUE;
        }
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
            } else if (action_kind == 4 && SUCCEEDED(IUIAutomationElement_GetCurrentPattern(f.found, UIA_ValuePatternId, &p)) && p) {
                IUIAutomationValuePattern *vp = NULL;
                if (SUCCEEDED(IUnknown_QueryInterface(p, &IID_IUIAutomationValuePattern, (void **)&vp)) && vp) {
                    wchar_t wval[512] = {0};
                    if (arg_utf8 && arg_len > 0) {
                        int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)arg_utf8, (int)(arg_len < 511 ? arg_len : 511), wval, 511);
                        wval[n > 0 ? n : 0] = 0;
                    }
                    BSTR bv = SysAllocString(wval);
                    rc = (bv && SUCCEEDED(IUIAutomationValuePattern_SetValue(vp, bv))) ? 0 : -13;
                    if (bv) SysFreeString(bv);
                    IUIAutomationValuePattern_Release(vp);
                }
                IUnknown_Release(p);
            } else if ((action_kind == 5 || action_kind == 6) && SUCCEEDED(IUIAutomationElement_GetCurrentPattern(f.found, UIA_ExpandCollapsePatternId, &p)) && p) {
                IUIAutomationExpandCollapsePattern *ep = NULL;
                if (SUCCEEDED(IUnknown_QueryInterface(p, &IID_IUIAutomationExpandCollapsePattern, (void **)&ep)) && ep) {
                    HRESULT hr = (action_kind == 5) ? IUIAutomationExpandCollapsePattern_Expand(ep) : IUIAutomationExpandCollapsePattern_Collapse(ep);
                    rc = SUCCEEDED(hr) ? 0 : -13;
                    IUIAutomationExpandCollapsePattern_Release(ep);
                }
                IUnknown_Release(p);
            } else if ((action_kind == 7 || action_kind == 8) && SUCCEEDED(IUIAutomationElement_GetCurrentPattern(f.found, UIA_ScrollPatternId, &p)) && p) {
                IUIAutomationScrollPattern *sp = NULL;
                if (SUCCEEDED(IUnknown_QueryInterface(p, &IID_IUIAutomationScrollPattern, (void **)&sp)) && sp) {
                    enum ScrollAmount amt = (action_kind == 7) ? ScrollAmount_SmallIncrement : ScrollAmount_SmallDecrement;
                    rc = SUCCEEDED(IUIAutomationScrollPattern_Scroll(sp, ScrollAmount_NoAmount, amt)) ? 0 : -13;
                    IUIAutomationScrollPattern_Release(sp);
                }
                IUnknown_Release(p);
            } else if (action_kind == 9) {
                // Background window-message click without moving system cursor or stealing foreground focus!
                HWND target_h = (nhwnd && IsWindow((HWND)nhwnd)) ? (HWND)nhwnd : hwnd;
                RECT cr = {0, 0, 0, 0}; GetClientRect(target_h, &cr);
                LPARAM lp = MAKELPARAM((cr.right - cr.left) / 2, (cr.bottom - cr.top) / 2);
                PostMessageW(target_h, WM_LBUTTONDOWN, MK_LBUTTON, lp);
                PostMessageW(target_h, WM_LBUTTONUP, 0, lp);
                rc = 0;
            } else if (action_kind == 10) {
                // Explicit foreground fallback click (ONLY reachable when Blood verified active foreground lease!)
                RECT br = {0, 0, 0, 0};
                if (SUCCEEDED(IUIAutomationElement_get_CurrentBoundingRectangle(f.found, &br)) && br.right > br.left && br.bottom > br.top) {
                    SetForegroundWindow(hwnd);
                    Sleep(20);
                    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
                    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
                    if (vw > 1 && vh > 1) {
                        int cx = (br.left + br.right) / 2, cy = (br.top + br.bottom) / 2;
                        INPUT inps[3]; memset(inps, 0, sizeof(inps));
                        inps[0].type = INPUT_MOUSE;
                        inps[0].mi.dx = (LONG)(((int64_t)(cx - vx) * 65535) / (vw - 1));
                        inps[0].mi.dy = (LONG)(((int64_t)(cy - vy) * 65535) / (vh - 1));
                        inps[0].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
                        inps[1].type = INPUT_MOUSE; inps[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                        inps[2].type = INPUT_MOUSE; inps[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
                        rc = (SendInput(3, inps, sizeof(INPUT)) == 3) ? 0 : -13;
                    }
                } else { rc = -13; }
            } else if (action_kind == 11) {
                // Background-first text insertion: try ValuePattern first, then background WM_CHAR on native Win32/RichEdit HWND!
                if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(f.found, UIA_ValuePatternId, &p)) && p) {
                    IUIAutomationValuePattern *vp = NULL;
                    if (SUCCEEDED(IUnknown_QueryInterface(p, &IID_IUIAutomationValuePattern, (void **)&vp)) && vp) {
                        wchar_t wval[512] = {0};
                        if (arg_utf8 && arg_len > 0) {
                            int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)arg_utf8, (int)(arg_len < 511 ? arg_len : 511), wval, 511);
                            wval[n > 0 ? n : 0] = 0;
                        }
                        BSTR bv = SysAllocString(wval);
                        rc = (bv && SUCCEEDED(IUIAutomationValuePattern_SetValue(vp, bv))) ? 0 : -13;
                        if (bv) SysFreeString(bv);
                        IUIAutomationValuePattern_Release(vp);
                    }
                    IUnknown_Release(p);
                } else if (nhwnd && IsWindow((HWND)nhwnd) && arg_utf8 && arg_len > 0) {
                    wchar_t wval[512] = {0};
                    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)arg_utf8, (int)(arg_len < 511 ? arg_len : 511), wval, 511);
                    for (int k = 0; k < n; k++) {
                        PostMessageW((HWND)nhwnd, WM_CHAR, (WPARAM)wval[k], 0);
                    }
                    rc = 0;
                } else {
                    rc = -11;
                }
            } else if (action_kind == 12) {
                // Explicit foreground-leased Unicode text typing (ONLY reachable when Blood verified active cua.lease!)
                if (!arg_utf8 || arg_len == 0) {
                    rc = -11;
                } else {
                    SetForegroundWindow(hwnd);
                    Sleep(20);
                    IUIAutomationElement_SetFocus(f.found);
                    Sleep(15);
                    wchar_t wval[512] = {0};
                    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)arg_utf8, (int)(arg_len < 511 ? arg_len : 511), wval, 511);
                    rc = 0;
                    for (int k = 0; k < n; k++) {
                        INPUT inps[2]; memset(inps, 0, sizeof(inps));
                        inps[0].type = INPUT_KEYBOARD; inps[0].ki.wScan = wval[k]; inps[0].ki.dwFlags = KEYEVENTF_UNICODE;
                        inps[1].type = INPUT_KEYBOARD; inps[1].ki.wScan = wval[k]; inps[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                        if (SendInput(2, inps, sizeof(INPUT)) != 2) { rc = -13; break; }
                    }
                }
            } else if (action_kind == 13) {
                // Explicit foreground-leased named key/shortcut (ONLY reachable when Blood verified active cua.lease!)
                if (!arg_utf8 || arg_len == 0 || arg_len >= 64) {
                    rc = -11;
                } else {
                    char spec[64]; memcpy(spec, arg_utf8, arg_len); spec[arg_len] = '\0';
                    SetForegroundWindow(hwnd);
                    Sleep(20);
                    IUIAutomationElement_SetFocus(f.found);
                    Sleep(15);
                    rc = send_fg_named_key(spec);
                }
            } else {
                rc = -11;
            }
        }
        IUIAutomationElement_Release(f.found);
    }

    IUIAutomationElement_Release(root);
    if (temp_h) haemo_uia_close(temp_h);
    return rc;
}

int32_t haemo_uia_act_background(uint64_t hwnd_u64, const uint8_t *elem_id, size_t elem_len, int32_t action_kind) {
    return haemo_uia_act_v2(0, hwnd_u64, elem_id, elem_len, action_kind, NULL, 0);
}
