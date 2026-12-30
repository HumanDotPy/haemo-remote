// Haemo Remote — Minimal Windows Zero-Copy GPU DXGI -> ID3D11VideoProcessor <-> MF H.264 MFT Bridge
// Strictly unavoidable C glue: Windows COM vtables for D3D11VideoDevice, IMFDXGIDeviceManager,
// IMFDXGIBuffer, IMFTransform, ICodecAPI.
// Hardware MFT priority & zero-copy VRAM BGRA->NV12->NVENC/QSV/AMF pattern adapted from
// MIT-licensed BloodDesk (Copyright (c) 2026 Dafenxz0, https://github.com/Dafenxz0/blooddesk).

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <strmif.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <codecapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const GUID HAEMO_IID_ID3D11VideoDevice = {
    0x10ec4d5b, 0x975a, 0x4689, {0xb9, 0xe4, 0xd0, 0xaa, 0xc3, 0x0f, 0xe3, 0x33}
};
static const GUID HAEMO_IID_ID3D11VideoContext = {
    0x61f21c45, 0x3c0e, 0x4a74, {0x9c, 0xea, 0x67, 0x10, 0x0d, 0x9a, 0xd5, 0xe4}
};
static const GUID HAEMO_IID_IMFDXGIBuffer = {
    0xe7174cfa, 0x1c9e, 0x48b1, {0x88, 0x66, 0x62, 0x62, 0x26, 0xbf, 0xc2, 0x58}
};

// ---------- Encoder: Zero-Copy DXGI -> ID3D11VideoProcessor (BGRA->NV12) -> HW H.264 MFT ----------

typedef struct HaemoGpuH264 {
    ID3D11Device                   *dev;
    ID3D11DeviceContext            *ctx;
    IDXGIOutputDuplication         *dupl;
    ID3D11VideoDevice              *vdev;
    ID3D11VideoContext             *vctx;
    ID3D11VideoProcessorEnumerator *vpenum;
    ID3D11VideoProcessor           *vp;
    ID3D11Texture2D                *nv12_tex;
    ID3D11VideoProcessorOutputView *nv12_out_view;
    ID3D11Texture2D                *last_bgra_gpu;
    ID3D11Texture2D                *bgra_stage;
    int                             has_last_bgra;
    IMFDXGIDeviceManager           *dxgi_mgr;
    IMFTransform                   *mft;
    ICodecAPI                      *capi;
    IMFMediaEventGenerator         *evg;
    UINT32                          is_async;
    int                             provides_samp;
    uint32_t                        w, h, fps;
    uint64_t                        frame_idx;
    char                            encoder_name[128];
    uint8_t                         sps_pps[512];
    size_t                          sps_pps_len;
    RECT                           *dirty_scratch;
    size_t                          dirty_scratch_cap;
} HaemoGpuH264;

static int mft_prio(IMFActivate *act, char name_out[128]) {
    WCHAR wname[128] = {0}; UINT32 nlen = 0;
    IMFActivate_GetString(act, &MFT_FRIENDLY_NAME_Attribute, wname, 127, &nlen);
    WideCharToMultiByte(CP_UTF8, 0, wname, -1, name_out, 127, NULL, NULL);
    name_out[127] = 0;
    if (wcsstr(wname, L"NVIDIA")) return 100;
    if (wcsstr(wname, L"Intel") || wcsstr(wname, L"QuickSync")) return 85;
    if (wcsstr(wname, L"AMD")) return 75;
    return 20;
}

static void cache_sps_pps_from_annexb(HaemoGpuH264 *g, const uint8_t *buf, size_t len) {
    // Scan Annex-B start codes for SPS (7) / PPS (8) NALUs and cache them for self-contained IDRs
    size_t i = 0;
    uint8_t tmp[512];
    size_t tlen = 0;
    while (i + 4 < len) {
        size_t sc = 0;
        if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 1) sc = 3;
        else if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 0 && buf[i + 3] == 1) sc = 4;
        if (!sc) { i++; continue; }
        size_t nal_start = i + sc;
        if (nal_start >= len) break;
        uint8_t ntype = buf[nal_start] & 0x1F;
        size_t j = nal_start + 1;
        while (j + 3 < len) {
            if (buf[j] == 0 && buf[j + 1] == 0 && (buf[j + 2] == 1 || (buf[j + 2] == 0 && buf[j + 3] == 1))) break;
            j++;
        }
        if (j + 3 >= len) j = len;
        if (ntype == 7 || ntype == 8) {
            size_t chunk = j - i;
            if (tlen + chunk <= sizeof(tmp)) {
                memcpy(tmp + tlen, buf + i, chunk);
                tlen += chunk;
            }
        }
        i = j;
    }
    if (tlen > 0) {
        memcpy(g->sps_pps, tmp, tlen);
        g->sps_pps_len = tlen;
    }
}

static int annexb_has_sps(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i + 4 < len; i++) {
        if (buf[i] == 0 && buf[i + 1] == 0) {
            if (buf[i + 2] == 1 && (buf[i + 3] & 0x1F) == 7) return 1;
            if (buf[i + 2] == 0 && buf[i + 3] == 1 && i + 4 < len && (buf[i + 4] & 0x1F) == 7) return 1;
        }
    }
    return 0;
}

uint64_t haemo_gpu_h264_open(int32_t mon_index, uint32_t fps, uint32_t bitrate_bps) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return 0;

    IDXGIFactory1 *factory = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory))) return 0;
    IDXGIAdapter1 *ad_sel = NULL; IDXGIOutput1 *out_sel = NULL;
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
                IDXGIOutput_Release(out); break;
            }
            IDXGIOutput_Release(out); cur++;
        }
        IDXGIAdapter1_Release(ad);
        if (out_sel) break;
    }
    IDXGIFactory1_Release(factory);
    if (!out_sel || !ad_sel) return 0;

    HaemoGpuH264 *g = (HaemoGpuH264 *)calloc(1, sizeof(HaemoGpuH264));
    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)ad_sel, D3D_DRIVER_TYPE_UNKNOWN, NULL,
                                   D3D11_CREATE_DEVICE_VIDEO_SUPPORT, NULL, 0, D3D11_SDK_VERSION,
                                   &g->dev, &fl, &g->ctx);
    IDXGIAdapter1_Release(ad_sel);
    if (FAILED(hr)) { IDXGIOutput1_Release(out_sel); free(g); return 0; }

    ID3D10Multithread *mt = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(g->dev, &IID_ID3D10Multithread, (void **)&mt)) && mt) {
        ID3D10Multithread_SetMultithreadProtected(mt, TRUE);
        ID3D10Multithread_Release(mt);
    }

    hr = IDXGIOutput1_DuplicateOutput(out_sel, (IUnknown *)g->dev, &g->dupl);
    IDXGIOutput1_Release(out_sel);
    if (FAILED(hr)) goto fail;

    DXGI_OUTDUPL_DESC dd;
    IDXGIOutputDuplication_GetDesc(g->dupl, &dd);
    g->w = dd.ModeDesc.Width & ~1u;
    g->h = dd.ModeDesc.Height & ~1u;
    g->fps = fps ? fps : 60;

    if (FAILED(ID3D11Device_QueryInterface(g->dev, &HAEMO_IID_ID3D11VideoDevice, (void **)&g->vdev))) goto fail;
    if (FAILED(ID3D11DeviceContext_QueryInterface(g->ctx, &HAEMO_IID_ID3D11VideoContext, (void **)&g->vctx))) goto fail;

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd;
    memset(&cd, 0, sizeof(cd));
    cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    cd.InputWidth = g->w; cd.InputHeight = g->h;
    cd.OutputWidth = g->w; cd.OutputHeight = g->h;
    cd.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
    if (FAILED(ID3D11VideoDevice_CreateVideoProcessorEnumerator(g->vdev, &cd, &g->vpenum))) goto fail;
    if (FAILED(ID3D11VideoDevice_CreateVideoProcessor(g->vdev, g->vpenum, 0, &g->vp))) goto fail;

    // Match BT.709 studio-swing YUV output for consistent encoder/decoder color fidelity
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE in_cs; memset(&in_cs, 0, sizeof(in_cs));
    in_cs.Usage = 0; in_cs.RGB_Range = 0; in_cs.YCbCr_Matrix = 1; in_cs.Nominal_Range = 2; // RGB 0..255
    ID3D11VideoContext_VideoProcessorSetStreamColorSpace(g->vctx, g->vp, 0, &in_cs);
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE out_cs; memset(&out_cs, 0, sizeof(out_cs));
    out_cs.Usage = 0; out_cs.RGB_Range = 0; out_cs.YCbCr_Matrix = 1; out_cs.Nominal_Range = 1; // BT.709 16..235
    ID3D11VideoContext_VideoProcessorSetOutputColorSpace(g->vctx, g->vp, &out_cs);

    D3D11_TEXTURE2D_DESC nd;
    memset(&nd, 0, sizeof(nd));
    nd.Width = g->w; nd.Height = g->h; nd.MipLevels = 1; nd.ArraySize = 1;
    nd.Format = DXGI_FORMAT_NV12; nd.SampleDesc.Count = 1;
    nd.Usage = D3D11_USAGE_DEFAULT; nd.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(ID3D11Device_CreateTexture2D(g->dev, &nd, NULL, &g->nv12_tex))) goto fail;

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd;
    memset(&ovd, 0, sizeof(ovd));
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    if (FAILED(ID3D11VideoDevice_CreateVideoProcessorOutputView(g->vdev, (ID3D11Resource *)g->nv12_tex, g->vpenum, &ovd, &g->nv12_out_view))) goto fail;

    // VRAM BGRA mirror for zero-reinit hybrid lossless HRM1 settle frames (no CPU readback unless requested!)
    D3D11_TEXTURE2D_DESC bd;
    memset(&bd, 0, sizeof(bd));
    bd.Width = g->w; bd.Height = g->h; bd.MipLevels = 1; bd.ArraySize = 1;
    bd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; bd.SampleDesc.Count = 1;
    bd.Usage = D3D11_USAGE_DEFAULT;
    ID3D11Device_CreateTexture2D(g->dev, &bd, NULL, &g->last_bgra_gpu);

    UINT token = 0;
    if (FAILED(MFCreateDXGIDeviceManager(&token, &g->dxgi_mgr))) goto fail;
    if (FAILED(IMFDXGIDeviceManager_ResetDevice(g->dxgi_mgr, (IUnknown *)g->dev, token))) goto fail;

    MFT_REGISTER_TYPE_INFO outInfo = { MFMediaType_Video, MFVideoFormat_H264 };
    IMFActivate **acts = NULL; UINT32 count = 0;
    hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                   MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                   NULL, &outInfo, &acts, &count);
    if (FAILED(hr) || !acts || count == 0) goto fail;

    int best_idx = -1, best_p = -1;
    char tmp_name[128];
    for (UINT32 i = 0; i < count; i++) {
        int p = mft_prio(acts[i], tmp_name);
        if (p > best_p) { best_p = p; best_idx = (int)i; strcpy(g->encoder_name, tmp_name); }
    }
    if (best_idx < 0 || FAILED(IMFActivate_ActivateObject(acts[best_idx], &IID_IMFTransform, (void **)&g->mft))) {
        for (UINT32 i = 0; i < count; i++) IMFActivate_Release(acts[i]);
        CoTaskMemFree(acts);
        goto fail;
    }
    for (UINT32 i = 0; i < count; i++) IMFActivate_Release(acts[i]);
    CoTaskMemFree(acts);

    IMFAttributes *attrs = NULL;
    if (SUCCEEDED(IMFTransform_GetAttributes(g->mft, &attrs)) && attrs) {
        IMFAttributes_GetUINT32(attrs, &MF_TRANSFORM_ASYNC, &g->is_async);
        if (g->is_async) IMFAttributes_SetUINT32(attrs, &MF_TRANSFORM_ASYNC_UNLOCK, 1);
        IMFAttributes_SetUINT32(attrs, &CODECAPI_AVLowLatencyMode, 1);
        IMFAttributes_Release(attrs);
    }
    if (FAILED(IMFTransform_ProcessMessage(g->mft, MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)g->dxgi_mgr))) goto fail;

    if (SUCCEEDED(IMFTransform_QueryInterface(g->mft, &IID_ICodecAPI, (void **)&g->capi)) && g->capi) {
        VARIANT v;
        v.vt = VT_BOOL; v.boolVal = VARIANT_TRUE;
        ICodecAPI_SetValue(g->capi, &CODECAPI_AVLowLatencyMode, &v);
        v.vt = VT_UI4; v.ulVal = 0;
        ICodecAPI_SetValue(g->capi, &CODECAPI_AVEncMPVDefaultBPictureCount, &v);
        v.vt = VT_UI4; v.ulVal = eAVEncCommonRateControlMode_LowDelayVBR;
        ICodecAPI_SetValue(g->capi, &CODECAPI_AVEncCommonRateControlMode, &v);
        v.vt = VT_UI4; v.ulVal = bitrate_bps ? bitrate_bps : 4000000;
        ICodecAPI_SetValue(g->capi, &CODECAPI_AVEncCommonMeanBitRate, &v);
    }

    MFVideoArea disp_area;
    memset(&disp_area, 0, sizeof(disp_area));
    disp_area.Area.cx = (LONG)g->w;
    disp_area.Area.cy = (LONG)g->h;

    IMFMediaType *outT = NULL; MFCreateMediaType(&outT);
    IMFMediaType_SetGUID(outT, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(outT, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    IMFMediaType_SetUINT32(outT, &MF_MT_AVG_BITRATE, bitrate_bps ? bitrate_bps : 4000000);
    IMFMediaType_SetUINT32(outT, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(outT, &MF_MT_FRAME_SIZE, ((UINT64)g->w << 32) | g->h);
    IMFMediaType_SetUINT64(outT, &MF_MT_FRAME_RATE, ((UINT64)g->fps << 32) | 1ULL);
    IMFMediaType_SetUINT32(outT, &MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
    IMFMediaType_SetUINT32(outT, &MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    IMFMediaType_SetBlob(outT, &MF_MT_MINIMUM_DISPLAY_APERTURE, (const UINT8 *)&disp_area, sizeof(disp_area));
    hr = IMFTransform_SetOutputType(g->mft, 0, outT, 0);
    IMFMediaType_Release(outT);
    if (FAILED(hr)) goto fail;

    IMFMediaType *inT = NULL; MFCreateMediaType(&inT);
    IMFMediaType_SetGUID(inT, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(inT, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
    IMFMediaType_SetUINT32(inT, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(inT, &MF_MT_FRAME_SIZE, ((UINT64)g->w << 32) | g->h);
    IMFMediaType_SetUINT64(inT, &MF_MT_FRAME_RATE, ((UINT64)g->fps << 32) | 1ULL);
    IMFMediaType_SetUINT32(inT, &MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    hr = IMFTransform_SetInputType(g->mft, 0, inT, 0);
    IMFMediaType_Release(inT);
    if (FAILED(hr)) goto fail;

    if (g->is_async && FAILED(IMFTransform_QueryInterface(g->mft, &IID_IMFMediaEventGenerator, (void **)&g->evg))) goto fail;
    MFT_OUTPUT_STREAM_INFO osi; memset(&osi, 0, sizeof(osi));
    IMFTransform_GetOutputStreamInfo(g->mft, 0, &osi);
    g->provides_samp = (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
    if (FAILED(IMFTransform_ProcessMessage(g->mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0))) goto fail;
    IMFTransform_ProcessMessage(g->mft, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return (uint64_t)(uintptr_t)g;

fail:
    if (g->evg) IMFMediaEventGenerator_Release(g->evg);
    if (g->capi) ICodecAPI_Release(g->capi);
    if (g->mft) IMFTransform_Release(g->mft);
    if (g->dxgi_mgr) IMFDXGIDeviceManager_Release(g->dxgi_mgr);
    if (g->bgra_stage) ID3D11Texture2D_Release(g->bgra_stage);
    if (g->last_bgra_gpu) ID3D11Texture2D_Release(g->last_bgra_gpu);
    if (g->nv12_out_view) ID3D11VideoProcessorOutputView_Release(g->nv12_out_view);
    if (g->nv12_tex) ID3D11Texture2D_Release(g->nv12_tex);
    if (g->vp) ID3D11VideoProcessor_Release(g->vp);
    if (g->vpenum) ID3D11VideoProcessorEnumerator_Release(g->vpenum);
    if (g->vctx) ID3D11VideoContext_Release(g->vctx);
    if (g->vdev) ID3D11VideoDevice_Release(g->vdev);
    if (g->dupl) IDXGIOutputDuplication_Release(g->dupl);
    if (g->ctx) ID3D11DeviceContext_Release(g->ctx);
    if (g->dev) ID3D11Device_Release(g->dev);
    if (g->dirty_scratch) free(g->dirty_scratch);
    free(g);
    return 0;
}

int32_t haemo_gpu_h264_name(uint64_t h, uint8_t *out, size_t cap) {
    HaemoGpuH264 *g = (HaemoGpuH264 *)(uintptr_t)h;
    if (!g || !out || cap == 0) return 0;
    size_t n = strlen(g->encoder_name);
    if (n > cap) n = cap;
    memcpy(out, g->encoder_name, n);
    return (int32_t)n;
}

int32_t haemo_gpu_h264_dims(uint64_t h, int32_t *out_wh2, size_t len) {
    HaemoGpuH264 *g = (HaemoGpuH264 *)(uintptr_t)h;
    if (!g || !out_wh2 || len < 2) return 0;
    out_wh2[0] = (int32_t)g->w;
    out_wh2[1] = (int32_t)g->h;
    return 1;
}

// Dynamic bitrate adaptation driven by Blood RTT & throughput telemetry (clamped 1.0 - 20.0 Mbps)
int32_t haemo_gpu_h264_set_bitrate(uint64_t h, uint32_t bitrate_bps) {
    HaemoGpuH264 *g = (HaemoGpuH264 *)(uintptr_t)h;
    if (!g || !g->capi) return 0;
    if (bitrate_bps < 1000000u) bitrate_bps = 1000000u;
    if (bitrate_bps > 20000000u) bitrate_bps = 20000000u;
    VARIANT v; v.vt = VT_UI4; v.ulVal = bitrate_bps;
    return SUCCEEDED(ICodecAPI_SetValue(g->capi, &CODECAPI_AVEncCommonMeanBitRate, &v)) ? 1 : 0;
}

// One-pass zero-copy GPU capture + dirty-pixel metric + VRAM BGRA mirror + BGRA->NV12 VP + HW H.264 encode!
// meta2 (optional, len>=2): meta2[0] = dirty_pixel_count, meta2[1] = dirty_rect_count.
// Returns encoded Annex-B byte length (>0), 0 on static/no-frame, or <0 on error.
int32_t haemo_gpu_h264_capture_encode_ex(uint64_t h, uint32_t timeout_ms, int32_t force_idr,
                                         uint8_t *out_nal, size_t out_cap, int32_t *meta2, size_t meta_len) {
    HaemoGpuH264 *g = (HaemoGpuH264 *)(uintptr_t)h;
    if (!g || !out_nal || out_cap < 1024) return -1;
    if (meta2 && meta_len >= 2) { meta2[0] = 0; meta2[1] = 0; }

    DXGI_OUTDUPL_FRAME_INFO info;
    IDXGIResource *res = NULL;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(g->dupl, timeout_ms, &info, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
    if (FAILED(hr)) return -2;

    // Query OS DWM dirty rects (zero pixel scan!) to feed Blood's Hybrid Auto state machine
    if (meta2 && meta_len >= 2) {
        UINT req_bytes = info.TotalMetadataBufferSize;
        if (req_bytes > 0) {
            if (req_bytes > g->dirty_scratch_cap) {
                RECT *nr = (RECT *)realloc(g->dirty_scratch, req_bytes);
                if (nr) { g->dirty_scratch = nr; g->dirty_scratch_cap = req_bytes; }
            }
            if (g->dirty_scratch && g->dirty_scratch_cap >= req_bytes) {
                UINT out_b = 0;
                if (SUCCEEDED(IDXGIOutputDuplication_GetFrameDirtyRects(g->dupl, req_bytes, g->dirty_scratch, &out_b))) {
                    UINT nrects = out_b / sizeof(RECT);
                    int64_t dpix = 0;
                    for (UINT i = 0; i < nrects; i++) {
                        int64_t rw = g->dirty_scratch[i].right - g->dirty_scratch[i].left;
                        int64_t rh = g->dirty_scratch[i].bottom - g->dirty_scratch[i].top;
                        if (rw > 0 && rh > 0) dpix += rw * rh;
                    }
                    if (dpix > 2000000000LL) dpix = 2000000000LL;
                    meta2[0] = (int32_t)dpix;
                    meta2[1] = (int32_t)nrects;
                }
            }
        }
        if (info.AccumulatedFrames > 0 && meta2[0] == 0) {
            meta2[0] = (int32_t)(g->w * g->h);
            meta2[1] = 1;
        }
    }

    ID3D11Texture2D *src_tex = NULL;
    hr = IDXGIResource_QueryInterface(res, &IID_ID3D11Texture2D, (void **)&src_tex);
    IDXGIResource_Release(res);
    if (FAILED(hr) || !src_tex) { IDXGIOutputDuplication_ReleaseFrame(g->dupl); return -3; }

    // Keep VRAM BGRA copy (~0.05 ms GPU-to-GPU) so Hybrid Auto can emit a lossless HRM1 settle frame with 0 re-init!
    if (g->last_bgra_gpu) {
        D3D11_BOX box = { 0, 0, 0, g->w, g->h, 1 };
        ID3D11DeviceContext_CopySubresourceRegion(g->ctx, (ID3D11Resource *)g->last_bgra_gpu, 0, 0, 0, 0,
                                                  (ID3D11Resource *)src_tex, 0, &box);
        g->has_last_bgra = 1;
    }

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd;
    memset(&ivd, 0, sizeof(ivd));
    ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ID3D11VideoProcessorInputView *in_view = NULL;
    hr = ID3D11VideoDevice_CreateVideoProcessorInputView(g->vdev, (ID3D11Resource *)src_tex, g->vpenum, &ivd, &in_view);
    if (SUCCEEDED(hr) && in_view) {
        D3D11_VIDEO_PROCESSOR_STREAM stream;
        memset(&stream, 0, sizeof(stream));
        stream.Enable = TRUE;
        stream.pInputSurface = in_view;
        ID3D11VideoContext_VideoProcessorBlt(g->vctx, g->vp, g->nv12_out_view, 0, 1, &stream);
        ID3D11VideoProcessorInputView_Release(in_view);
    }
    ID3D11Texture2D_Release(src_tex);
    IDXGIOutputDuplication_ReleaseFrame(g->dupl);
    if (FAILED(hr)) return -4;

    if (force_idr && g->capi) {
        VARIANT v; v.vt = VT_UI4; v.ulVal = 1;
        ICodecAPI_SetValue(g->capi, &CODECAPI_AVEncVideoForceKeyFrame, &v);
    }

    IMFMediaBuffer *mb = NULL;
    if (FAILED(MFCreateDXGISurfaceBuffer(&IID_ID3D11Texture2D, (IUnknown *)g->nv12_tex, 0, FALSE, &mb))) return -5;
    IMFSample *in_s = NULL;
    MFCreateSample(&in_s);
    IMFSample_AddBuffer(in_s, mb);
    IMFMediaBuffer_Release(mb);
    LONGLONG dur = 10000000LL / (LONGLONG)g->fps;
    IMFSample_SetSampleTime(in_s, (LONGLONG)g->frame_idx * dur);
    IMFSample_SetSampleDuration(in_s, dur);
    g->frame_idx++;

    if (g->is_async && g->evg) {
        for (int tries = 0; tries < 8; tries++) {
            IMFMediaEvent *ev = NULL;
            if (FAILED(IMFMediaEventGenerator_GetEvent(g->evg, 0, &ev)) || !ev) break;
            MediaEventType met = 0;
            IMFMediaEvent_GetType(ev, &met);
            IMFMediaEvent_Release(ev);
            if (met == METransformNeedInput) break;
        }
    }
    hr = IMFTransform_ProcessInput(g->mft, 0, in_s, 0);
    IMFSample_Release(in_s);
    if (FAILED(hr)) return -6;

    if (g->is_async && g->evg) {
        for (int tries = 0; tries < 16; tries++) {
            IMFMediaEvent *ev = NULL;
            if (FAILED(IMFMediaEventGenerator_GetEvent(g->evg, 0, &ev)) || !ev) return -7;
            MediaEventType met = 0;
            IMFMediaEvent_GetType(ev, &met);
            IMFMediaEvent_Release(ev);
            if (met == METransformHaveOutput) break;
        }
    }

    MFT_OUTPUT_DATA_BUFFER odb; memset(&odb, 0, sizeof(odb));
    if (!g->provides_samp) {
        IMFSample *os = NULL; IMFMediaBuffer *ob = NULL;
        MFCreateSample(&os); MFCreateMemoryBuffer((DWORD)out_cap, &ob);
        IMFSample_AddBuffer(os, ob); IMFMediaBuffer_Release(ob);
        odb.pSample = os;
    }
    DWORD status = 0;
    hr = IMFTransform_ProcessOutput(g->mft, 0, 1, &odb, &status);
    if (odb.pEvents) IMFCollection_Release(odb.pEvents);
    if (FAILED(hr) || !odb.pSample) {
        if (odb.pSample) IMFSample_Release(odb.pSample);
        return (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) ? 0 : -8;
    }

    IMFMediaBuffer *out_mb = NULL;
    int32_t written = -9;
    if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(odb.pSample, &out_mb)) && out_mb) {
        BYTE *ptr = NULL; DWORD cur_len = 0;
        if (SUCCEEDED(IMFMediaBuffer_Lock(out_mb, &ptr, NULL, &cur_len)) && ptr) {
            cache_sps_pps_from_annexb(g, ptr, cur_len);
            if (force_idr && g->sps_pps_len > 0 && !annexb_has_sps(ptr, cur_len) &&
                g->sps_pps_len + cur_len <= out_cap) {
                memcpy(out_nal, g->sps_pps, g->sps_pps_len);
                memcpy(out_nal + g->sps_pps_len, ptr, cur_len);
                written = (int32_t)(g->sps_pps_len + cur_len);
            } else if (cur_len <= out_cap) {
                memcpy(out_nal, ptr, cur_len);
                written = (int32_t)cur_len;
            }
            IMFMediaBuffer_Unlock(out_mb);
        }
        IMFMediaBuffer_Release(out_mb);
    }
    IMFSample_Release(odb.pSample);
    return written;
}

int32_t haemo_gpu_h264_capture_encode(uint64_t h, uint32_t timeout_ms, int32_t force_idr, uint8_t *out_nal, size_t out_cap) {
    return haemo_gpu_h264_capture_encode_ex(h, timeout_ms, force_idr, out_nal, out_cap, NULL, 0);
}

// Read back the cached VRAM BGRA frame on demand (for lossless HRM1 Q0 settle or SSIM measurement).
// Returns BGRA byte count (>0) or <=0 if no frame captured yet.
int32_t haemo_gpu_h264_readback_bgra(uint64_t h, uint8_t *out_bgra, size_t out_cap) {
    HaemoGpuH264 *g = (HaemoGpuH264 *)(uintptr_t)h;
    if (!g || !g->last_bgra_gpu || !g->has_last_bgra || !out_bgra) return 0;
    size_t need = (size_t)g->w * (size_t)g->h * 4u;
    if (out_cap < need) return -1;
    if (!g->bgra_stage) {
        D3D11_TEXTURE2D_DESC sd;
        memset(&sd, 0, sizeof(sd));
        sd.Width = g->w; sd.Height = g->h; sd.MipLevels = 1; sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(ID3D11Device_CreateTexture2D(g->dev, &sd, NULL, &g->bgra_stage))) return -2;
    }
    ID3D11DeviceContext_CopyResource(g->ctx, (ID3D11Resource *)g->bgra_stage, (ID3D11Resource *)g->last_bgra_gpu);
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(ID3D11DeviceContext_Map(g->ctx, (ID3D11Resource *)g->bgra_stage, 0, D3D11_MAP_READ, 0, &map))) return -3;
    size_t row_b = (size_t)g->w * 4u;
    for (uint32_t y = 0; y < g->h; y++) {
        memcpy(out_bgra + (size_t)y * row_b, (const uint8_t *)map.pData + (size_t)y * map.RowPitch, row_b);
    }
    ID3D11DeviceContext_Unmap(g->ctx, (ID3D11Resource *)g->bgra_stage, 0);
    return (int32_t)need;
}

void haemo_gpu_h264_close(uint64_t h) {
    HaemoGpuH264 *g = (HaemoGpuH264 *)(uintptr_t)h;
    if (!g) return;
    if (g->mft) {
        IMFTransform_ProcessMessage(g->mft, MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        IMFTransform_Release(g->mft);
    }
    if (g->evg) IMFMediaEventGenerator_Release(g->evg);
    if (g->capi) ICodecAPI_Release(g->capi);
    if (g->dxgi_mgr) IMFDXGIDeviceManager_Release(g->dxgi_mgr);
    if (g->bgra_stage) ID3D11Texture2D_Release(g->bgra_stage);
    if (g->last_bgra_gpu) ID3D11Texture2D_Release(g->last_bgra_gpu);
    if (g->nv12_out_view) ID3D11VideoProcessorOutputView_Release(g->nv12_out_view);
    if (g->nv12_tex) ID3D11Texture2D_Release(g->nv12_tex);
    if (g->vp) ID3D11VideoProcessor_Release(g->vp);
    if (g->vpenum) ID3D11VideoProcessorEnumerator_Release(g->vpenum);
    if (g->vctx) ID3D11VideoContext_Release(g->vctx);
    if (g->vdev) ID3D11VideoDevice_Release(g->vdev);
    if (g->dupl) IDXGIOutputDuplication_Release(g->dupl);
    if (g->ctx) ID3D11DeviceContext_Release(g->ctx);
    if (g->dev) ID3D11Device_Release(g->dev);
    if (g->dirty_scratch) free(g->dirty_scratch);
    free(g);
    MFShutdown();
}

// ---------- Windows Media Foundation H.264 Decoder MFT (DXVA GPU Decode + GPU NV12->BGRA + 1088->1080 Crop) ----------

static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// Fallback cropped BT.709 NV12 -> BGRA (uses coded_h for UV plane offset and crops to disp_w x disp_h!)
static void nv12_to_bgra_cropped(const uint8_t *nv12, uint32_t stride, uint32_t coded_h,
                                 uint32_t crop_x, uint32_t crop_y, uint32_t disp_w, uint32_t disp_h,
                                 uint8_t *bgra) {
    const uint8_t *y_plane = nv12;
    const uint8_t *uv_plane = nv12 + (size_t)stride * (size_t)coded_h;
    for (uint32_t y = 0; y < disp_h; y++) {
        uint32_t sy = crop_y + y;
        const uint8_t *yp = y_plane + (size_t)sy * (size_t)stride;
        const uint8_t *uvp = uv_plane + (size_t)(sy >> 1) * (size_t)stride;
        uint8_t *dst = bgra + (size_t)y * (size_t)disp_w * 4u;
        for (uint32_t x = 0; x < disp_w; x++) {
            uint32_t sx = crop_x + x;
            int c = (int)yp[sx] - 16;
            int d = (int)uvp[(sx & ~1u)] - 128;
            int e = (int)uvp[(sx & ~1u) + 1u] - 128;
            int c298 = 298 * c;
            // BT.709 studio-swing integer matrix
            dst[x * 4 + 0] = clamp_u8((c298 + 541 * d + 128) >> 8);           // B
            dst[x * 4 + 1] = clamp_u8((c298 - 55 * d - 136 * e + 128) >> 8);  // G
            dst[x * 4 + 2] = clamp_u8((c298 + 459 * e + 128) >> 8);           // R
            dst[x * 4 + 3] = 255;
        }
    }
}

typedef struct HaemoH264Dec {
    IMFTransform                   *mft;
    ID3D11Device                   *dev;
    ID3D11DeviceContext            *ctx;
    ID3D11VideoDevice              *vdev;
    ID3D11VideoContext             *vctx;
    IMFDXGIDeviceManager           *dxgi_mgr;
    ID3D11VideoProcessorEnumerator *vpenum;
    ID3D11VideoProcessor           *vp;
    ID3D11Texture2D                *bgra_tex;
    ID3D11VideoProcessorOutputView *bgra_out_view;
    ID3D11Texture2D                *bgra_stage;
    ID3D11Texture2D                *nv12_upload;
    HWND                            present_hwnd;
    IDXGISwapChain                 *swap;
    uint32_t                        sc_w, sc_h;
    ID3D11Texture2D                *bgra_upload;
    uint32_t                        bu_w, bu_h;
    uint32_t                        vp_in_w, vp_in_h, vp_out_w, vp_out_h;
    int                             dxva_enabled;
    int                             last_used_gpu;
    uint32_t                        req_w, req_h;
    uint32_t                        coded_w, coded_h, stride;
    uint32_t                        crop_x, crop_y, disp_w, disp_h;
    uint64_t                        frame_idx;
    int                             provides_samp;
    DWORD                           out_buf_min;
} HaemoH264Dec;

static void dec_release_vp(HaemoH264Dec *d) {
    if (d->bgra_upload) { ID3D11Texture2D_Release(d->bgra_upload); d->bgra_upload = NULL; }
    d->bu_w = d->bu_h = 0;
    if (d->nv12_upload) { ID3D11Texture2D_Release(d->nv12_upload); d->nv12_upload = NULL; }
    if (d->bgra_stage) { ID3D11Texture2D_Release(d->bgra_stage); d->bgra_stage = NULL; }
    if (d->bgra_out_view) { ID3D11VideoProcessorOutputView_Release(d->bgra_out_view); d->bgra_out_view = NULL; }
    if (d->bgra_tex) { ID3D11Texture2D_Release(d->bgra_tex); d->bgra_tex = NULL; }
    if (d->vp) { ID3D11VideoProcessor_Release(d->vp); d->vp = NULL; }
    if (d->vpenum) { ID3D11VideoProcessorEnumerator_Release(d->vpenum); d->vpenum = NULL; }
    d->vp_in_w = d->vp_in_h = d->vp_out_w = d->vp_out_h = 0;
}

static int dec_ensure_vp(HaemoH264Dec *d, uint32_t in_w, uint32_t in_h, uint32_t out_w, uint32_t out_h);
static int dec_set_nv12_output(HaemoH264Dec *d);

static int dec_ensure_swapchain(HaemoH264Dec *d) {
    if (!d->dev || !d->present_hwnd || !IsWindow(d->present_hwnd)) return 0;
    RECT cr;
    if (!GetClientRect(d->present_hwnd, &cr)) return 0;
    uint32_t cw = (uint32_t)(cr.right - cr.left);
    uint32_t ch = (uint32_t)(cr.bottom - cr.top);
    if (cw < 16) cw = 16;
    if (ch < 16) ch = 16;
    if (d->swap) {
        if (d->sc_w != cw || d->sc_h != ch) {
            if (SUCCEEDED(IDXGISwapChain_ResizeBuffers(d->swap, 2, cw, ch, DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {
                d->sc_w = cw; d->sc_h = ch;
            }
        }
        return 1;
    }
    IDXGIDevice *dxgi_dev = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory *factory = NULL;
    if (FAILED(ID3D11Device_QueryInterface(d->dev, &IID_IDXGIDevice, (void **)&dxgi_dev)) || !dxgi_dev) return 0;
    if (FAILED(IDXGIDevice_GetAdapter(dxgi_dev, &adapter)) || !adapter) { IDXGIDevice_Release(dxgi_dev); return 0; }
    if (FAILED(IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory, (void **)&factory)) || !factory) {
        IDXGIAdapter_Release(adapter); IDXGIDevice_Release(dxgi_dev); return 0;
    }
    DXGI_SWAP_CHAIN_DESC scd;
    memset(&scd, 0, sizeof(scd));
    scd.BufferCount = 2;
    scd.BufferDesc.Width = cw;
    scd.BufferDesc.Height = ch;
    scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = d->present_hwnd;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    HRESULT hr = IDXGIFactory_CreateSwapChain(factory, (IUnknown *)d->dev, &scd, &d->swap);
    IDXGIFactory_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi_dev);
    if (FAILED(hr) || !d->swap) { d->swap = NULL; return 0; }
    d->sc_w = cw; d->sc_h = ch;
    return 1;
}

int32_t haemo_h264_dec_attach_hwnd(uint64_t h_u64, uint64_t hwnd_u64) {
    HaemoH264Dec *d = (HaemoH264Dec *)(uintptr_t)h_u64;
    if (!d || !hwnd_u64) return 0;
    d->present_hwnd = (HWND)(uintptr_t)hwnd_u64;
    return dec_ensure_swapchain(d) ? 1 : 0;
}

static RECT compute_aspect_dst_rect(uint32_t sc_w, uint32_t sc_h, uint32_t src_w, uint32_t src_h) {
    RECT r = { 0, 0, (LONG)sc_w, (LONG)sc_h };
    if (sc_w == 0 || sc_h == 0 || src_w == 0 || src_h == 0) return r;
    if ((uint64_t)sc_w * (uint64_t)src_h > (uint64_t)sc_h * (uint64_t)src_w) {
        uint32_t dw = (uint32_t)(((uint64_t)sc_h * (uint64_t)src_w) / (uint64_t)src_h);
        LONG dx = (LONG)((sc_w - dw) / 2);
        r.left = dx; r.top = 0; r.right = dx + (LONG)dw; r.bottom = (LONG)sc_h;
    } else {
        uint32_t dh = (uint32_t)(((uint64_t)sc_w * (uint64_t)src_h) / (uint64_t)src_w);
        LONG dy = (LONG)((sc_h - dh) / 2);
        r.left = 0; r.top = dy; r.right = (LONG)sc_w; r.bottom = dy + (LONG)dh;
    }
    return r;
}

static int dec_gpu_present_nv12(HaemoH264Dec *d, ID3D11Texture2D *nv12_tex, UINT array_slice) {
    if (!dec_ensure_swapchain(d)) return -1;
    D3D11_TEXTURE2D_DESC src_d;
    ID3D11Texture2D_GetDesc(nv12_tex, &src_d);
    if (!dec_ensure_vp(d, src_d.Width, src_d.Height, d->sc_w, d->sc_h)) return -2;

    ID3D11Texture2D *bb = NULL;
    if (FAILED(IDXGISwapChain_GetBuffer(d->swap, 0, &IID_ID3D11Texture2D, (void **)&bb)) || !bb) return -3;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd;
    memset(&ovd, 0, sizeof(ovd));
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ID3D11VideoProcessorOutputView *bb_view = NULL;
    HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorOutputView(d->vdev, (ID3D11Resource *)bb, d->vpenum, &ovd, &bb_view);
    ID3D11Texture2D_Release(bb);
    if (FAILED(hr) || !bb_view) return -4;

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd;
    memset(&ivd, 0, sizeof(ivd));
    ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ivd.Texture2D.MipSlice = 0;
    ivd.Texture2D.ArraySlice = array_slice;
    ID3D11VideoProcessorInputView *in_view = NULL;
    hr = ID3D11VideoDevice_CreateVideoProcessorInputView(d->vdev, (ID3D11Resource *)nv12_tex, d->vpenum, &ivd, &in_view);
    if (FAILED(hr) || !in_view) { ID3D11VideoProcessorOutputView_Release(bb_view); return -5; }

    // Hardware 1088 -> 1080 crop + GPU NV12->BGRA + aspect-preserving letterbox scaling onto SwapChain BackBuffer!
    D3D11_VIDEO_COLOR bg; memset(&bg, 0, sizeof(bg)); bg.RGBA.A = 1.0f;
    ID3D11VideoContext_VideoProcessorSetOutputBackgroundColor(d->vctx, d->vp, FALSE, &bg);
    RECT src_r = { (LONG)d->crop_x, (LONG)d->crop_y, (LONG)(d->crop_x + d->disp_w), (LONG)(d->crop_y + d->disp_h) };
    RECT target_r = { 0, 0, (LONG)d->sc_w, (LONG)d->sc_h };
    RECT dst_r = compute_aspect_dst_rect(d->sc_w, d->sc_h, d->disp_w, d->disp_h);
    ID3D11VideoContext_VideoProcessorSetStreamSourceRect(d->vctx, d->vp, 0, TRUE, &src_r);
    ID3D11VideoContext_VideoProcessorSetStreamDestRect(d->vctx, d->vp, 0, TRUE, &dst_r);
    ID3D11VideoContext_VideoProcessorSetOutputTargetRect(d->vctx, d->vp, TRUE, &target_r);

    D3D11_VIDEO_PROCESSOR_STREAM stream;
    memset(&stream, 0, sizeof(stream));
    stream.Enable = TRUE;
    stream.pInputSurface = in_view;
    hr = ID3D11VideoContext_VideoProcessorBlt(d->vctx, d->vp, bb_view, 0, 1, &stream);
    ID3D11VideoProcessorInputView_Release(in_view);
    ID3D11VideoProcessorOutputView_Release(bb_view);
    if (FAILED(hr)) return -6;

    IDXGISwapChain_Present(d->swap, 0, 0);
    d->last_used_gpu = 1;
    return 1;
}

// Present a lossless HRM1 Q0 BGRA buffer onto the exact same GPU SwapChain (zero flicker in Hybrid Auto!)
int32_t haemo_h264_dec_present_bgra(uint64_t h_u64, const uint8_t *bgra, size_t len, int32_t w, int32_t h) {
    HaemoH264Dec *d = (HaemoH264Dec *)(uintptr_t)h_u64;
    if (!d || !bgra || w <= 0 || h <= 0 || len < (size_t)w * (size_t)h * 4u) return -1;
    if (!dec_ensure_swapchain(d)) return -2;
    if (!dec_ensure_vp(d, (uint32_t)w, (uint32_t)h, d->sc_w, d->sc_h)) return -3;
    if (!d->bgra_upload || d->bu_w != (uint32_t)w || d->bu_h != (uint32_t)h) {
        if (d->bgra_upload) { ID3D11Texture2D_Release(d->bgra_upload); d->bgra_upload = NULL; }
        D3D11_TEXTURE2D_DESC td; memset(&td, 0, sizeof(td));
        td.Width = (uint32_t)w; td.Height = (uint32_t)h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        if (FAILED(ID3D11Device_CreateTexture2D(d->dev, &td, NULL, &d->bgra_upload))) return -4;
        d->bu_w = (uint32_t)w; d->bu_h = (uint32_t)h;
    }
    ID3D11DeviceContext_UpdateSubresource(d->ctx, (ID3D11Resource *)d->bgra_upload, 0, NULL, bgra, (UINT)w * 4u, 0);

    ID3D11Texture2D *bb = NULL;
    if (FAILED(IDXGISwapChain_GetBuffer(d->swap, 0, &IID_ID3D11Texture2D, (void **)&bb)) || !bb) return -5;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd; memset(&ovd, 0, sizeof(ovd));
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ID3D11VideoProcessorOutputView *bb_view = NULL;
    HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorOutputView(d->vdev, (ID3D11Resource *)bb, d->vpenum, &ovd, &bb_view);
    ID3D11Texture2D_Release(bb);
    if (FAILED(hr) || !bb_view) return -6;

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd; memset(&ivd, 0, sizeof(ivd));
    ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ID3D11VideoProcessorInputView *in_view = NULL;
    hr = ID3D11VideoDevice_CreateVideoProcessorInputView(d->vdev, (ID3D11Resource *)d->bgra_upload, d->vpenum, &ivd, &in_view);
    if (FAILED(hr) || !in_view) { ID3D11VideoProcessorOutputView_Release(bb_view); return -7; }

    D3D11_VIDEO_COLOR bg; memset(&bg, 0, sizeof(bg)); bg.RGBA.A = 1.0f;
    ID3D11VideoContext_VideoProcessorSetOutputBackgroundColor(d->vctx, d->vp, FALSE, &bg);
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE rgb_cs; memset(&rgb_cs, 0, sizeof(rgb_cs));
    rgb_cs.RGB_Range = 0; rgb_cs.Nominal_Range = 2;
    ID3D11VideoContext_VideoProcessorSetStreamColorSpace(d->vctx, d->vp, 0, &rgb_cs);
    RECT src_r = { 0, 0, (LONG)w, (LONG)h };
    RECT target_r = { 0, 0, (LONG)d->sc_w, (LONG)d->sc_h };
    RECT dst_r = compute_aspect_dst_rect(d->sc_w, d->sc_h, (uint32_t)w, (uint32_t)h);
    ID3D11VideoContext_VideoProcessorSetStreamSourceRect(d->vctx, d->vp, 0, TRUE, &src_r);
    ID3D11VideoContext_VideoProcessorSetStreamDestRect(d->vctx, d->vp, 0, TRUE, &dst_r);
    ID3D11VideoContext_VideoProcessorSetOutputTargetRect(d->vctx, d->vp, TRUE, &target_r);

    D3D11_VIDEO_PROCESSOR_STREAM stream; memset(&stream, 0, sizeof(stream));
    stream.Enable = TRUE; stream.pInputSurface = in_view;
    hr = ID3D11VideoContext_VideoProcessorBlt(d->vctx, d->vp, bb_view, 0, 1, &stream);
    ID3D11VideoProcessorInputView_Release(in_view);
    ID3D11VideoProcessorOutputView_Release(bb_view);
    // Restore BT.709 NV12 stream color space for next H.264 frame
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE yuv_cs; memset(&yuv_cs, 0, sizeof(yuv_cs));
    yuv_cs.YCbCr_Matrix = 1; yuv_cs.Nominal_Range = 1;
    ID3D11VideoContext_VideoProcessorSetStreamColorSpace(d->vctx, d->vp, 0, &yuv_cs);
    if (FAILED(hr)) return -8;
    IDXGISwapChain_Present(d->swap, 0, 0);
    return 0;
}

// Zero-Readback GPU Direct Decode & Present: DXVA -> VRAM NV12 -> GPU VP (crop+NV12->BGRA) -> SwapChain!
// Returns 1 on presented frame, 0 if buffering, <0 on error/no-swapchain.
int32_t haemo_h264_dec_decode_present(uint64_t h_u64, const uint8_t *nal, size_t nal_len, int32_t *out_wh2, size_t wh_len) {
    HaemoH264Dec *d = (HaemoH264Dec *)(uintptr_t)h_u64;
    if (!d || !d->swap || !nal || nal_len == 0 || !out_wh2 || wh_len < 2) return -1;

    IMFSample *in_s = NULL; IMFMediaBuffer *in_mb = NULL;
    if (FAILED(MFCreateMemoryBuffer((DWORD)nal_len, &in_mb))) return -2;
    BYTE *p = NULL;
    if (SUCCEEDED(IMFMediaBuffer_Lock(in_mb, &p, NULL, NULL)) && p) {
        memcpy(p, nal, nal_len);
        IMFMediaBuffer_Unlock(in_mb);
        IMFMediaBuffer_SetCurrentLength(in_mb, (DWORD)nal_len);
    }
    MFCreateSample(&in_s);
    IMFSample_AddBuffer(in_s, in_mb);
    IMFMediaBuffer_Release(in_mb);
    IMFSample_SetSampleTime(in_s, (LONGLONG)d->frame_idx * 166666LL);
    IMFSample_SetSampleDuration(in_s, 166666LL);
    if (d->frame_idx == 0) {
        IMFSample_SetUINT32(in_s, &MFSampleExtension_CleanPoint, 1);
        IMFSample_SetUINT32(in_s, &MFSampleExtension_Discontinuity, 1);
    }
    d->frame_idx++;

    HRESULT hr = IMFTransform_ProcessInput(d->mft, 0, in_s, 0);
    IMFSample_Release(in_s);
    if (FAILED(hr)) return -3;

    for (int tries = 0; tries < 4; tries++) {
        MFT_OUTPUT_DATA_BUFFER odb; memset(&odb, 0, sizeof(odb));
        if (!d->provides_samp) {
            IMFSample *os = NULL; IMFMediaBuffer *ob = NULL;
            MFCreateSample(&os); MFCreateMemoryBuffer(d->out_buf_min, &ob);
            IMFSample_AddBuffer(os, ob); IMFMediaBuffer_Release(ob);
            odb.pSample = os;
        }
        DWORD status = 0;
        hr = IMFTransform_ProcessOutput(d->mft, 0, 1, &odb, &status);
        if (odb.pEvents) IMFCollection_Release(odb.pEvents);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            if (odb.pSample) IMFSample_Release(odb.pSample);
            if (!dec_set_nv12_output(d)) return -4;
            continue;
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (odb.pSample) IMFSample_Release(odb.pSample);
            return 0;
        }
        if (FAILED(hr) || !odb.pSample) {
            if (odb.pSample) IMFSample_Release(odb.pSample);
            return -5;
        }
        int32_t ret = -6;
        IMFMediaBuffer *buf0 = NULL;
        if (SUCCEEDED(IMFSample_GetBufferByIndex(odb.pSample, 0, &buf0)) && buf0) {
            IMFDXGIBuffer *dxgi_buf = NULL;
            if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buf0, &HAEMO_IID_IMFDXGIBuffer, (void **)&dxgi_buf)) && dxgi_buf) {
                ID3D11Texture2D *nv12_tex = NULL; UINT sub_idx = 0;
                if (SUCCEEDED(IMFDXGIBuffer_GetResource(dxgi_buf, &IID_ID3D11Texture2D, (void **)&nv12_tex)) && nv12_tex) {
                    IMFDXGIBuffer_GetSubresourceIndex(dxgi_buf, &sub_idx);
                    ret = dec_gpu_present_nv12(d, nv12_tex, sub_idx);
                    ID3D11Texture2D_Release(nv12_tex);
                }
                IMFDXGIBuffer_Release(dxgi_buf);
            }
            IMFMediaBuffer_Release(buf0);
        }
        IMFSample_Release(odb.pSample);
        if (ret > 0) {
            out_wh2[0] = (int32_t)d->disp_w;
            out_wh2[1] = (int32_t)d->disp_h;
        }
        return ret;
    }
    return 0;
}

static int dec_ensure_vp(HaemoH264Dec *d, uint32_t in_w, uint32_t in_h, uint32_t out_w, uint32_t out_h) {
    if (!d->vdev || !d->vctx || in_w == 0 || in_h == 0 || out_w == 0 || out_h == 0) return 0;
    if (d->vp && d->vp_in_w == in_w && d->vp_in_h == in_h && d->vp_out_w == out_w && d->vp_out_h == out_h) return 1;
    dec_release_vp(d);

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd;
    memset(&cd, 0, sizeof(cd));
    cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    cd.InputWidth = in_w; cd.InputHeight = in_h;
    cd.OutputWidth = out_w; cd.OutputHeight = out_h;
    cd.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
    if (FAILED(ID3D11VideoDevice_CreateVideoProcessorEnumerator(d->vdev, &cd, &d->vpenum))) goto vfail;
    if (FAILED(ID3D11VideoDevice_CreateVideoProcessor(d->vdev, d->vpenum, 0, &d->vp))) goto vfail;

    // BT.709 NV12 (16..235) -> Full-range RGB (0..255)
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE in_cs; memset(&in_cs, 0, sizeof(in_cs));
    in_cs.Usage = 0; in_cs.RGB_Range = 0; in_cs.YCbCr_Matrix = 1; in_cs.Nominal_Range = 1;
    ID3D11VideoContext_VideoProcessorSetStreamColorSpace(d->vctx, d->vp, 0, &in_cs);
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE out_cs; memset(&out_cs, 0, sizeof(out_cs));
    out_cs.Usage = 0; out_cs.RGB_Range = 0; out_cs.YCbCr_Matrix = 1; out_cs.Nominal_Range = 2;
    ID3D11VideoContext_VideoProcessorSetOutputColorSpace(d->vctx, d->vp, &out_cs);

    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof(td));
    td.Width = out_w; td.Height = out_h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(ID3D11Device_CreateTexture2D(d->dev, &td, NULL, &d->bgra_tex))) goto vfail;

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd;
    memset(&ovd, 0, sizeof(ovd));
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    if (FAILED(ID3D11VideoDevice_CreateVideoProcessorOutputView(d->vdev, (ID3D11Resource *)d->bgra_tex, d->vpenum, &ovd, &d->bgra_out_view))) goto vfail;

    D3D11_TEXTURE2D_DESC sd;
    memset(&sd, 0, sizeof(sd));
    sd.Width = out_w; sd.Height = out_h; sd.MipLevels = 1; sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(d->dev, &sd, NULL, &d->bgra_stage))) goto vfail;

    d->vp_in_w = in_w; d->vp_in_h = in_h; d->vp_out_w = out_w; d->vp_out_h = out_h;
    return 1;
vfail:
    dec_release_vp(d);
    return 0;
}

static int dec_gpu_nv12_to_bgra(HaemoH264Dec *d, ID3D11Texture2D *nv12_tex, UINT array_slice, uint8_t *out_bgra, size_t out_cap) {
    D3D11_TEXTURE2D_DESC src_d;
    ID3D11Texture2D_GetDesc(nv12_tex, &src_d);
    size_t need_bgra = (size_t)d->disp_w * (size_t)d->disp_h * 4u;
    if (out_cap < need_bgra) return -1;
    if (!dec_ensure_vp(d, src_d.Width, src_d.Height, d->disp_w, d->disp_h)) return -2;

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd;
    memset(&ivd, 0, sizeof(ivd));
    ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ivd.Texture2D.MipSlice = 0;
    ivd.Texture2D.ArraySlice = array_slice;
    ID3D11VideoProcessorInputView *in_view = NULL;
    HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorInputView(d->vdev, (ID3D11Resource *)nv12_tex, d->vpenum, &ivd, &in_view);
    if (FAILED(hr) || !in_view) return -3;

    // Hardware 1088 -> 1080 display aperture crop inside VideoProcessorBlt!
    RECT src_r = { (LONG)d->crop_x, (LONG)d->crop_y, (LONG)(d->crop_x + d->disp_w), (LONG)(d->crop_y + d->disp_h) };
    RECT dst_r = { 0, 0, (LONG)d->disp_w, (LONG)d->disp_h };
    ID3D11VideoContext_VideoProcessorSetStreamSourceRect(d->vctx, d->vp, 0, TRUE, &src_r);
    ID3D11VideoContext_VideoProcessorSetStreamDestRect(d->vctx, d->vp, 0, TRUE, &dst_r);
    ID3D11VideoContext_VideoProcessorSetOutputTargetRect(d->vctx, d->vp, TRUE, &dst_r);

    D3D11_VIDEO_PROCESSOR_STREAM stream;
    memset(&stream, 0, sizeof(stream));
    stream.Enable = TRUE;
    stream.pInputSurface = in_view;
    hr = ID3D11VideoContext_VideoProcessorBlt(d->vctx, d->vp, d->bgra_out_view, 0, 1, &stream);
    ID3D11VideoProcessorInputView_Release(in_view);
    if (FAILED(hr)) return -4;

    ID3D11DeviceContext_CopyResource(d->ctx, (ID3D11Resource *)d->bgra_stage, (ID3D11Resource *)d->bgra_tex);
    D3D11_MAPPED_SUBRESOURCE map;
    hr = ID3D11DeviceContext_Map(d->ctx, (ID3D11Resource *)d->bgra_stage, 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr)) return -5;
    size_t row_b = (size_t)d->disp_w * 4u;
    if (map.RowPitch == row_b) {
        memcpy(out_bgra, map.pData, need_bgra);
    } else {
        for (uint32_t y = 0; y < d->disp_h; y++) {
            memcpy(out_bgra + (size_t)y * row_b, (const uint8_t *)map.pData + (size_t)y * map.RowPitch, row_b);
        }
    }
    ID3D11DeviceContext_Unmap(d->ctx, (ID3D11Resource *)d->bgra_stage, 0);
    d->last_used_gpu = 1;
    return (int32_t)need_bgra;
}

static int dec_set_nv12_output(HaemoH264Dec *d) {
    for (DWORD idx = 0; idx < 32; idx++) {
        IMFMediaType *mt = NULL;
        if (FAILED(IMFTransform_GetOutputAvailableType(d->mft, 0, idx, &mt)) || !mt) break;
        GUID sub;
        if (SUCCEEDED(IMFMediaType_GetGUID(mt, &MF_MT_SUBTYPE, &sub)) &&
            IsEqualGUID(&sub, &MFVideoFormat_NV12)) {
            HRESULT hr = IMFTransform_SetOutputType(d->mft, 0, mt, 0);
            if (SUCCEEDED(hr)) {
                UINT64 fsz = 0;
                if (SUCCEEDED(IMFMediaType_GetUINT64(mt, &MF_MT_FRAME_SIZE, &fsz))) {
                    d->coded_w = (uint32_t)(fsz >> 32);
                    d->coded_h = (uint32_t)(fsz & 0xFFFFFFFFu);
                }
                // Extract exact SPS display aperture crop (fixes 1920x1088 -> 1920x1080!)
                d->crop_x = 0; d->crop_y = 0;
                d->disp_w = d->coded_w; d->disp_h = d->coded_h;
                MFVideoArea area; UINT32 blob_sz = 0;
                if ((SUCCEEDED(IMFMediaType_GetBlob(mt, &MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), &blob_sz)) && blob_sz == sizeof(area)) ||
                    (SUCCEEDED(IMFMediaType_GetBlob(mt, &MF_MT_GEOMETRIC_APERTURE, (UINT8 *)&area, sizeof(area), &blob_sz)) && blob_sz == sizeof(area))) {
                    if (area.Area.cx > 0 && area.Area.cy > 0 &&
                        (uint32_t)(area.OffsetX.value + area.Area.cx) <= d->coded_w &&
                        (uint32_t)(area.OffsetY.value + area.Area.cy) <= d->coded_h) {
                        d->crop_x = (uint32_t)(area.OffsetX.value > 0 ? area.OffsetX.value : 0);
                        d->crop_y = (uint32_t)(area.OffsetY.value > 0 ? area.OffsetY.value : 0);
                        d->disp_w = (uint32_t)area.Area.cx;
                        d->disp_h = (uint32_t)area.Area.cy;
                    }
                } else if (d->req_w > 0 && d->req_h > 0 &&
                           d->req_w <= d->coded_w && d->req_h <= d->coded_h &&
                           (d->coded_w - d->req_w) < 16 && (d->coded_h - d->req_h) < 16) {
                    d->disp_w = d->req_w;
                    d->disp_h = d->req_h;
                }
                UINT32 st = 0;
                if (SUCCEEDED(IMFMediaType_GetUINT32(mt, &MF_MT_DEFAULT_STRIDE, &st)) && st >= d->coded_w) {
                    d->stride = st;
                } else {
                    d->stride = d->coded_w;
                }
                MFT_OUTPUT_STREAM_INFO osi; memset(&osi, 0, sizeof(osi));
                IMFTransform_GetOutputStreamInfo(d->mft, 0, &osi);
                d->provides_samp = (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
                DWORD nv12_min = d->stride * d->coded_h * 3u / 2u;
                d->out_buf_min = osi.cbSize > nv12_min ? osi.cbSize : nv12_min;
                IMFMediaType_Release(mt);
                return 1;
            }
        }
        IMFMediaType_Release(mt);
    }
    return 0;
}

void haemo_h264_dec_close(uint64_t h_u64);

uint64_t haemo_h264_dec_open(uint32_t w, uint32_t h) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return 0;

    MFT_REGISTER_TYPE_INFO inInfo = { MFMediaType_Video, MFVideoFormat_H264 };
    IMFActivate **acts = NULL; UINT32 count = 0;
    HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER,
                           MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                           &inInfo, NULL, &acts, &count);
    if (FAILED(hr) || !acts || count == 0) return 0;

    IMFTransform *mft = NULL;
    for (UINT32 i = 0; i < count; i++) {
        if (SUCCEEDED(IMFActivate_ActivateObject(acts[i], &IID_IMFTransform, (void **)&mft)) && mft) break;
    }
    for (UINT32 i = 0; i < count; i++) IMFActivate_Release(acts[i]);
    CoTaskMemFree(acts);
    if (!mft) return 0;

    HaemoH264Dec *d = (HaemoH264Dec *)calloc(1, sizeof(HaemoH264Dec));
    d->mft = mft;
    d->req_w = w; d->req_h = h;
    d->coded_w = w; d->coded_h = h; d->stride = w;
    d->disp_w = w; d->disp_h = h;

    // Attach D3D11 DXVA device manager for hardware H.264 decode + GPU VideoProcessor NV12->BGRA!
    D3D_FEATURE_LEVEL fl;
    if (SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
                                    D3D11_CREATE_DEVICE_VIDEO_SUPPORT, NULL, 0, D3D11_SDK_VERSION,
                                    &d->dev, &fl, &d->ctx))) {
        ID3D10Multithread *mt = NULL;
        if (SUCCEEDED(ID3D11Device_QueryInterface(d->dev, &IID_ID3D10Multithread, (void **)&mt)) && mt) {
            ID3D10Multithread_SetMultithreadProtected(mt, TRUE);
            ID3D10Multithread_Release(mt);
        }
        ID3D11Device_QueryInterface(d->dev, &HAEMO_IID_ID3D11VideoDevice, (void **)&d->vdev);
        ID3D11DeviceContext_QueryInterface(d->ctx, &HAEMO_IID_ID3D11VideoContext, (void **)&d->vctx);
        UINT tok = 0;
        if (SUCCEEDED(MFCreateDXGIDeviceManager(&tok, &d->dxgi_mgr)) &&
            SUCCEEDED(IMFDXGIDeviceManager_ResetDevice(d->dxgi_mgr, (IUnknown *)d->dev, tok))) {
            IMFAttributes *attrs = NULL;
            UINT32 d3d11_ok = 0;
            if (SUCCEEDED(IMFTransform_GetAttributes(mft, &attrs)) && attrs) {
                IMFAttributes_GetUINT32(attrs, &MF_SA_D3D11_AWARE, &d3d11_ok);
                IMFAttributes_SetUINT32(attrs, &CODECAPI_AVLowLatencyMode, 1);
                IMFAttributes_Release(attrs);
            }
            if (d3d11_ok && SUCCEEDED(IMFTransform_ProcessMessage(mft, MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)d->dxgi_mgr))) {
                d->dxva_enabled = 1;
            }
        }
    }

    ICodecAPI *dcapi = NULL;
    if (SUCCEEDED(IMFTransform_QueryInterface(mft, &IID_ICodecAPI, (void **)&dcapi)) && dcapi) {
        VARIANT v; v.vt = VT_BOOL; v.boolVal = VARIANT_TRUE;
        ICodecAPI_SetValue(dcapi, &CODECAPI_AVLowLatencyMode, &v);
        ICodecAPI_Release(dcapi);
    }

    IMFMediaType *inT = NULL; MFCreateMediaType(&inT);
    IMFMediaType_SetGUID(inT, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(inT, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    IMFMediaType_SetUINT64(inT, &MF_MT_FRAME_SIZE, ((UINT64)w << 32) | h);
    hr = IMFTransform_SetInputType(mft, 0, inT, 0);
    IMFMediaType_Release(inT);
    if (FAILED(hr)) { haemo_h264_dec_close((uint64_t)(uintptr_t)d); return 0; }

    if (!dec_set_nv12_output(d)) { haemo_h264_dec_close((uint64_t)(uintptr_t)d); return 0; }
    IMFTransform_ProcessMessage(mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    IMFTransform_ProcessMessage(mft, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return (uint64_t)(uintptr_t)d;
}

int32_t haemo_h264_dec_is_gpu(uint64_t h_u64) {
    HaemoH264Dec *d = (HaemoH264Dec *)(uintptr_t)h_u64;
    if (!d) return 0;
    return (d->dxva_enabled ? 2 : 0) | (d->last_used_gpu ? 1 : 0);
}

// Decode Annex-B H.264 access unit into exact cropped BGRA (disp_w x disp_h, e.g. 1920x1080).
// Returns >0 (BGRA byte count) on frame output, 0 if buffering, <0 on error.
int32_t haemo_h264_dec_decode(uint64_t h_u64, const uint8_t *nal, size_t nal_len,
                              uint8_t *out_bgra, size_t out_cap, int32_t *out_wh2, size_t wh_len) {
    HaemoH264Dec *d = (HaemoH264Dec *)(uintptr_t)h_u64;
    if (!d || !nal || nal_len == 0 || !out_bgra || !out_wh2 || wh_len < 2) return -1;

    IMFSample *in_s = NULL; IMFMediaBuffer *in_mb = NULL;
    if (FAILED(MFCreateMemoryBuffer((DWORD)nal_len, &in_mb))) return -2;
    BYTE *p = NULL;
    if (SUCCEEDED(IMFMediaBuffer_Lock(in_mb, &p, NULL, NULL)) && p) {
        memcpy(p, nal, nal_len);
        IMFMediaBuffer_Unlock(in_mb);
        IMFMediaBuffer_SetCurrentLength(in_mb, (DWORD)nal_len);
    }
    MFCreateSample(&in_s);
    IMFSample_AddBuffer(in_s, in_mb);
    IMFMediaBuffer_Release(in_mb);
    IMFSample_SetSampleTime(in_s, (LONGLONG)d->frame_idx * 166666LL);
    IMFSample_SetSampleDuration(in_s, 166666LL);
    if (d->frame_idx == 0) {
        IMFSample_SetUINT32(in_s, &MFSampleExtension_CleanPoint, 1);
        IMFSample_SetUINT32(in_s, &MFSampleExtension_Discontinuity, 1);
    }
    d->frame_idx++;

    HRESULT hr = IMFTransform_ProcessInput(d->mft, 0, in_s, 0);
    IMFSample_Release(in_s);
    if (FAILED(hr)) return -3;

    for (int tries = 0; tries < 4; tries++) {
        MFT_OUTPUT_DATA_BUFFER odb; memset(&odb, 0, sizeof(odb));
        if (!d->provides_samp) {
            IMFSample *os = NULL; IMFMediaBuffer *ob = NULL;
            MFCreateSample(&os); MFCreateMemoryBuffer(d->out_buf_min, &ob);
            IMFSample_AddBuffer(os, ob); IMFMediaBuffer_Release(ob);
            odb.pSample = os;
        }
        DWORD status = 0;
        hr = IMFTransform_ProcessOutput(d->mft, 0, 1, &odb, &status);
        if (odb.pEvents) IMFCollection_Release(odb.pEvents);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            if (odb.pSample) IMFSample_Release(odb.pSample);
            if (!dec_set_nv12_output(d)) return -4;
            continue;
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (odb.pSample) IMFSample_Release(odb.pSample);
            return 0;
        }
        if (FAILED(hr) || !odb.pSample) {
            if (odb.pSample) IMFSample_Release(odb.pSample);
            return -5;
        }

        int32_t ret = -6;
        // Fast path: DXVA VRAM NV12 texture -> GPU ID3D11VideoProcessor (hardware crop + NV12->BGRA)!
        IMFMediaBuffer *buf0 = NULL;
        if (SUCCEEDED(IMFSample_GetBufferByIndex(odb.pSample, 0, &buf0)) && buf0) {
            IMFDXGIBuffer *dxgi_buf = NULL;
            if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buf0, &HAEMO_IID_IMFDXGIBuffer, (void **)&dxgi_buf)) && dxgi_buf) {
                ID3D11Texture2D *nv12_tex = NULL;
                UINT sub_idx = 0;
                if (SUCCEEDED(IMFDXGIBuffer_GetResource(dxgi_buf, &IID_ID3D11Texture2D, (void **)&nv12_tex)) && nv12_tex) {
                    IMFDXGIBuffer_GetSubresourceIndex(dxgi_buf, &sub_idx);
                    ret = dec_gpu_nv12_to_bgra(d, nv12_tex, sub_idx, out_bgra, out_cap);
                    ID3D11Texture2D_Release(nv12_tex);
                }
                IMFDXGIBuffer_Release(dxgi_buf);
            }
            IMFMediaBuffer_Release(buf0);
        }

        if (ret > 0) {
            out_wh2[0] = (int32_t)d->disp_w;
            out_wh2[1] = (int32_t)d->disp_h;
            IMFSample_Release(odb.pSample);
            return ret;
        }

        // Software fallback path: cropped CPU BT.709 NV12 -> BGRA
        d->last_used_gpu = 0;
        IMFMediaBuffer *omb = NULL;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(odb.pSample, &omb)) && omb) {
            BYTE *nv12 = NULL; DWORD cur_len = 0;
            if (SUCCEEDED(IMFMediaBuffer_Lock(omb, &nv12, NULL, &cur_len)) && nv12) {
                size_t need_nv12 = (size_t)d->stride * (size_t)d->coded_h * 3u / 2u;
                size_t need_bgra = (size_t)d->disp_w * (size_t)d->disp_h * 4u;
                if (cur_len >= need_nv12 && out_cap >= need_bgra) {
                    nv12_to_bgra_cropped(nv12, d->stride, d->coded_h, d->crop_x, d->crop_y, d->disp_w, d->disp_h, out_bgra);
                    out_wh2[0] = (int32_t)d->disp_w;
                    out_wh2[1] = (int32_t)d->disp_h;
                    ret = (int32_t)need_bgra;
                }
                IMFMediaBuffer_Unlock(omb);
            }
            IMFMediaBuffer_Release(omb);
        }
        IMFSample_Release(odb.pSample);
        return ret;
    }
    return 0;
}

void haemo_h264_dec_close(uint64_t h_u64) {
    HaemoH264Dec *d = (HaemoH264Dec *)(uintptr_t)h_u64;
    if (!d) return;
    if (d->mft) {
        IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        IMFTransform_Release(d->mft);
    }
    dec_release_vp(d);
    if (d->swap) IDXGISwapChain_Release(d->swap);
    if (d->dxgi_mgr) IMFDXGIDeviceManager_Release(d->dxgi_mgr);
    if (d->vctx) ID3D11VideoContext_Release(d->vctx);
    if (d->vdev) ID3D11VideoDevice_Release(d->vdev);
    if (d->ctx) ID3D11DeviceContext_Release(d->ctx);
    if (d->dev) ID3D11Device_Release(d->dev);
    free(d);
    MFShutdown();
}
