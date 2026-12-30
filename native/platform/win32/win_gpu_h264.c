// Haemo Remote — Minimal Windows Zero-Copy GPU DXGI -> ID3D11VideoProcessor (BGRA->NV12) -> MF H.264 MFT Bridge
// Strictly unavoidable C glue: Windows COM vtables for D3D11VideoDevice, IMFDXGIDeviceManager, IMFTransform, ICodecAPI.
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

typedef struct HaemoGpuH264 {
    ID3D11Device                  *dev;
    ID3D11DeviceContext           *ctx;
    IDXGIOutputDuplication        *dupl;
    ID3D11VideoDevice             *vdev;
    ID3D11VideoContext            *vctx;
    ID3D11VideoProcessorEnumerator *vpenum;
    ID3D11VideoProcessor          *vp;
    ID3D11Texture2D               *nv12_tex;
    ID3D11VideoProcessorOutputView *nv12_out_view;
    IMFDXGIDeviceManager          *dxgi_mgr;
    IMFTransform                  *mft;
    ICodecAPI                     *capi;
    IMFMediaEventGenerator        *evg;
    UINT32                         is_async;
    int                            provides_samp;
    uint32_t                       w, h, fps;
    uint64_t                       frame_idx;
    char                           encoder_name[128];
    uint8_t                        sps_pps[512];
    size_t                         sps_pps_len;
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

    // Enable D3D11 multithread protection (required for shared MF DXGI device manager!)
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

    // Setup ID3D11VideoProcessor for zero-copy VRAM BGRA -> NV12 color conversion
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

    UINT token = 0;
    if (FAILED(MFCreateDXGIDeviceManager(&token, &g->dxgi_mgr))) goto fail;
    if (FAILED(IMFDXGIDeviceManager_ResetDevice(g->dxgi_mgr, (IUnknown *)g->dev, token))) goto fail;

    // Enumerate hardware H.264 encoders (NVENC > QuickSync > AMF)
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

    IMFMediaType *outT = NULL; MFCreateMediaType(&outT);
    IMFMediaType_SetGUID(outT, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(outT, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    IMFMediaType_SetUINT32(outT, &MF_MT_AVG_BITRATE, bitrate_bps ? bitrate_bps : 4000000);
    IMFMediaType_SetUINT32(outT, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(outT, &MF_MT_FRAME_SIZE, ((UINT64)g->w << 32) | g->h);
    IMFMediaType_SetUINT64(outT, &MF_MT_FRAME_RATE, ((UINT64)g->fps << 32) | 1ULL);
    IMFMediaType_SetUINT32(outT, &MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
    hr = IMFTransform_SetOutputType(g->mft, 0, outT, 0);
    IMFMediaType_Release(outT);
    if (FAILED(hr)) goto fail;

    IMFMediaType *inT = NULL; MFCreateMediaType(&inT);
    IMFMediaType_SetGUID(inT, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(inT, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
    IMFMediaType_SetUINT32(inT, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(inT, &MF_MT_FRAME_SIZE, ((UINT64)g->w << 32) | g->h);
    IMFMediaType_SetUINT64(inT, &MF_MT_FRAME_RATE, ((UINT64)g->fps << 32) | 1ULL);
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
    if (g->nv12_out_view) ID3D11VideoProcessorOutputView_Release(g->nv12_out_view);
    if (g->nv12_tex) ID3D11Texture2D_Release(g->nv12_tex);
    if (g->vp) ID3D11VideoProcessor_Release(g->vp);
    if (g->vpenum) ID3D11VideoProcessorEnumerator_Release(g->vpenum);
    if (g->vctx) ID3D11VideoContext_Release(g->vctx);
    if (g->vdev) ID3D11VideoDevice_Release(g->vdev);
    if (g->dupl) IDXGIOutputDuplication_Release(g->dupl);
    if (g->ctx) ID3D11DeviceContext_Release(g->ctx);
    if (g->dev) ID3D11Device_Release(g->dev);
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

// One-pass zero-copy GPU capture + BGRA->NV12 VideoProcessor + HW H.264 encode!
// Returns encoded Annex-B byte length (>0), 0 on static/no-frame, or <0 on error.
int32_t haemo_gpu_h264_capture_encode(uint64_t h, uint32_t timeout_ms, int32_t force_idr, uint8_t *out_nal, size_t out_cap) {
    HaemoGpuH264 *g = (HaemoGpuH264 *)(uintptr_t)h;
    if (!g || !out_nal || out_cap < 1024) return -1;

    DXGI_OUTDUPL_FRAME_INFO info;
    IDXGIResource *res = NULL;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(g->dupl, timeout_ms, &info, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
    if (FAILED(hr)) return -2;

    ID3D11Texture2D *src_tex = NULL;
    hr = IDXGIResource_QueryInterface(res, &IID_ID3D11Texture2D, (void **)&src_tex);
    IDXGIResource_Release(res);
    if (FAILED(hr) || !src_tex) { IDXGIOutputDuplication_ReleaseFrame(g->dupl); return -3; }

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

    // Wait for async MFT METransformNeedInput if async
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

    // Drain encoded Annex-B H.264 output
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
            if (cur_len <= out_cap) { memcpy(out_nal, ptr, cur_len); written = (int32_t)cur_len; }
            IMFMediaBuffer_Unlock(out_mb);
        }
        IMFMediaBuffer_Release(out_mb);
    }
    IMFSample_Release(odb.pSample);
    return written;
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
    if (g->nv12_out_view) ID3D11VideoProcessorOutputView_Release(g->nv12_out_view);
    if (g->nv12_tex) ID3D11Texture2D_Release(g->nv12_tex);
    if (g->vp) ID3D11VideoProcessor_Release(g->vp);
    if (g->vpenum) ID3D11VideoProcessorEnumerator_Release(g->vpenum);
    if (g->vctx) ID3D11VideoContext_Release(g->vctx);
    if (g->vdev) ID3D11VideoDevice_Release(g->vdev);
    if (g->dupl) IDXGIOutputDuplication_Release(g->dupl);
    if (g->ctx) ID3D11DeviceContext_Release(g->ctx);
    if (g->dev) ID3D11Device_Release(g->dev);
    free(g);
    MFShutdown();
}

// ---------- Windows Media Foundation H.264 Decoder MFT (Annex-B -> BGRA for Viewer) ----------

static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// Fast integer BT.601 studio-swing NV12 -> BGRA conversion
static void nv12_to_bgra(const uint8_t *nv12, uint32_t stride, uint32_t w, uint32_t h, uint8_t *bgra) {
    const uint8_t *y_plane = nv12;
    const uint8_t *uv_plane = nv12 + (size_t)stride * (size_t)h;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *yp = y_plane + (size_t)y * (size_t)stride;
        const uint8_t *uvp = uv_plane + (size_t)(y >> 1) * (size_t)stride;
        uint8_t *dst = bgra + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; x++) {
            int c = (int)yp[x] - 16;
            int d = (int)uvp[(x & ~1u)] - 128;
            int e = (int)uvp[(x & ~1u) + 1u] - 128;
            int c298 = 298 * c;
            dst[x * 4 + 0] = clamp_u8((c298 + 516 * d + 128) >> 8);             // B
            dst[x * 4 + 1] = clamp_u8((c298 - 100 * d - 208 * e + 128) >> 8);   // G
            dst[x * 4 + 2] = clamp_u8((c298 + 409 * e + 128) >> 8);             // R
            dst[x * 4 + 3] = 255;
        }
    }
}

typedef struct HaemoH264Dec {
    IMFTransform *mft;
    uint32_t      w, h, stride;
    uint64_t      frame_idx;
    int           provides_samp;
    DWORD         out_buf_min;
} HaemoH264Dec;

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
                    d->w = (uint32_t)(fsz >> 32);
                    d->h = (uint32_t)(fsz & 0xFFFFFFFFu);
                }
                UINT32 st = 0;
                if (SUCCEEDED(IMFMediaType_GetUINT32(mt, &MF_MT_DEFAULT_STRIDE, &st)) && st >= d->w) {
                    d->stride = st;
                } else {
                    d->stride = d->w;
                }
                MFT_OUTPUT_STREAM_INFO osi; memset(&osi, 0, sizeof(osi));
                IMFTransform_GetOutputStreamInfo(d->mft, 0, &osi);
                d->provides_samp = (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
                d->out_buf_min = osi.cbSize > (d->stride * d->h * 3u / 2u) ? osi.cbSize : (d->stride * d->h * 3u / 2u);
                IMFMediaType_Release(mt);
                return 1;
            }
        }
        IMFMediaType_Release(mt);
    }
    return 0;
}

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

    IMFAttributes *attrs = NULL;
    if (SUCCEEDED(IMFTransform_GetAttributes(mft, &attrs)) && attrs) {
        IMFAttributes_SetUINT32(attrs, &CODECAPI_AVLowLatencyMode, 1);
        IMFAttributes_Release(attrs);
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
    if (FAILED(hr)) { IMFTransform_Release(mft); return 0; }

    HaemoH264Dec *d = (HaemoH264Dec *)calloc(1, sizeof(HaemoH264Dec));
    d->mft = mft; d->w = w; d->h = h; d->stride = w;
    if (!dec_set_nv12_output(d)) { IMFTransform_Release(mft); free(d); return 0; }
    IMFTransform_ProcessMessage(mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    IMFTransform_ProcessMessage(mft, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return (uint64_t)(uintptr_t)d;
}

// Decode Annex-B H.264 access unit into BGRA buffer. Returns >0 (BGRA byte count) on frame output, 0 if buffering, <0 on error.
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

        IMFMediaBuffer *omb = NULL;
        int32_t ret = -6;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(odb.pSample, &omb)) && omb) {
            BYTE *nv12 = NULL; DWORD cur_len = 0;
            if (SUCCEEDED(IMFMediaBuffer_Lock(omb, &nv12, NULL, &cur_len)) && nv12) {
                size_t need_nv12 = (size_t)d->stride * (size_t)d->h * 3u / 2u;
                size_t need_bgra = (size_t)d->w * (size_t)d->h * 4u;
                if (cur_len >= need_nv12 && out_cap >= need_bgra) {
                    nv12_to_bgra(nv12, d->stride, d->w, d->h, out_bgra);
                    out_wh2[0] = (int32_t)d->w;
                    out_wh2[1] = (int32_t)d->h;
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
    free(d);
    MFShutdown();
}
