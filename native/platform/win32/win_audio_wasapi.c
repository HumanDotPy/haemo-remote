// Haemo Remote — Minimal Windows WASAPI Loopback Capture & Render Bridge
// Strictly unavoidable C glue: Windows COM vtables for IMMDeviceEnumerator, IMMDevice,
// IAudioClient, IAudioCaptureClient, and IAudioRenderClient (standard-user, zero drivers/admin).
// All 4:1 IMA-ADPCM audio compression, silence gating, and mTLS framing live in pure Blood (audio.blood).

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const CLSID HAEMO_CLSID_MMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}
};
static const IID HAEMO_IID_IMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}
};
static const IID HAEMO_IID_IAudioClient = {
    0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}
};
static const IID HAEMO_IID_IAudioCaptureClient = {
    0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}
};
static const IID HAEMO_IID_IAudioRenderClient = {
    0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}
};

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

static void make_48k_stereo_s16(WAVEFORMATEX *wfx) {
    memset(wfx, 0, sizeof(*wfx));
    wfx->wFormatTag = WAVE_FORMAT_PCM;
    wfx->nChannels = 2;
    wfx->nSamplesPerSec = 48000;
    wfx->wBitsPerSample = 16;
    wfx->nBlockAlign = 4;
    wfx->nAvgBytesPerSec = 48000 * 4;
}

typedef struct HaemoAudioCap {
    IMMDevice           *dev;
    IAudioClient        *client;
    IAudioCaptureClient *cap;
} HaemoAudioCap;

uint64_t haemo_audio_cap_open(void) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = NULL;
    if (FAILED(CoCreateInstance(&HAEMO_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                &HAEMO_IID_IMMDeviceEnumerator, (void **)&en)) || !en) return 0;
    HaemoAudioCap *a = (HaemoAudioCap *)calloc(1, sizeof(HaemoAudioCap));
    HRESULT hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &a->dev);
    IMMDeviceEnumerator_Release(en);
    if (FAILED(hr) || !a->dev) { free(a); return 0; }
    if (FAILED(IMMDevice_Activate(a->dev, &HAEMO_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&a->client)) || !a->client) goto fail;

    WAVEFORMATEX wfx;
    make_48k_stereo_s16(&wfx);
    DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(IAudioClient_Initialize(a->client, AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, &wfx, NULL))) goto fail;
    if (FAILED(IAudioClient_GetService(a->client, &HAEMO_IID_IAudioCaptureClient, (void **)&a->cap)) || !a->cap) goto fail;
    if (FAILED(IAudioClient_Start(a->client))) goto fail;
    return (uint64_t)(uintptr_t)a;
fail:
    if (a->cap) IAudioCaptureClient_Release(a->cap);
    if (a->client) IAudioClient_Release(a->client);
    if (a->dev) IMMDevice_Release(a->dev);
    free(a);
    return 0;
}

// Drain available loopback PCM packets into out_pcm (48 kHz s16le stereo). Returns bytes written (>=0).
int32_t haemo_audio_cap_read(uint64_t h, uint8_t *out_pcm, size_t cap) {
    HaemoAudioCap *a = (HaemoAudioCap *)(uintptr_t)h;
    if (!a || !a->cap || !out_pcm || cap < 4) return 0;
    size_t written = 0;
    for (int iter = 0; iter < 8; iter++) {
        UINT32 pkt_frames = 0;
        if (FAILED(IAudioCaptureClient_GetNextPacketSize(a->cap, &pkt_frames)) || pkt_frames == 0) break;
        BYTE *data = NULL; UINT32 nframes = 0; DWORD flags = 0;
        if (FAILED(IAudioCaptureClient_GetBuffer(a->cap, &data, &nframes, &flags, NULL, NULL))) break;
        size_t nbytes = (size_t)nframes * 4u;
        if (written + nbytes <= cap) {
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) memset(out_pcm + written, 0, nbytes);
            else if (data) memcpy(out_pcm + written, data, nbytes);
            written += nbytes;
        }
        IAudioCaptureClient_ReleaseBuffer(a->cap, nframes);
        if (written >= cap - 4096) break;
    }
    return (int32_t)written;
}

void haemo_audio_cap_close(uint64_t h) {
    HaemoAudioCap *a = (HaemoAudioCap *)(uintptr_t)h;
    if (!a) return;
    if (a->client) IAudioClient_Stop(a->client);
    if (a->cap) IAudioCaptureClient_Release(a->cap);
    if (a->client) IAudioClient_Release(a->client);
    if (a->dev) IMMDevice_Release(a->dev);
    free(a);
}

typedef struct HaemoAudioPlay {
    IMMDevice          *dev;
    IAudioClient       *client;
    IAudioRenderClient *ren;
    UINT32              buf_frames;
} HaemoAudioPlay;

uint64_t haemo_audio_play_open(void) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = NULL;
    if (FAILED(CoCreateInstance(&HAEMO_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                &HAEMO_IID_IMMDeviceEnumerator, (void **)&en)) || !en) return 0;
    HaemoAudioPlay *p = (HaemoAudioPlay *)calloc(1, sizeof(HaemoAudioPlay));
    HRESULT hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &p->dev);
    IMMDeviceEnumerator_Release(en);
    if (FAILED(hr) || !p->dev) { free(p); return 0; }
    if (FAILED(IMMDevice_Activate(p->dev, &HAEMO_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&p->client)) || !p->client) goto fail;

    WAVEFORMATEX wfx;
    make_48k_stereo_s16(&wfx);
    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(IAudioClient_Initialize(p->client, AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, &wfx, NULL))) goto fail;
    if (FAILED(IAudioClient_GetBufferSize(p->client, &p->buf_frames))) goto fail;
    if (FAILED(IAudioClient_GetService(p->client, &HAEMO_IID_IAudioRenderClient, (void **)&p->ren)) || !p->ren) goto fail;
    if (FAILED(IAudioClient_Start(p->client))) goto fail;
    return (uint64_t)(uintptr_t)p;
fail:
    if (p->ren) IAudioRenderClient_Release(p->ren);
    if (p->client) IAudioClient_Release(p->client);
    if (p->dev) IMMDevice_Release(p->dev);
    free(p);
    return 0;
}

int32_t haemo_audio_play_write(uint64_t h, const uint8_t *pcm, size_t len) {
    HaemoAudioPlay *p = (HaemoAudioPlay *)(uintptr_t)h;
    if (!p || !p->ren || !pcm || len < 4) return 0;
    UINT32 padding = 0;
    if (FAILED(IAudioClient_GetCurrentPadding(p->client, &padding))) return -1;
    UINT32 avail = p->buf_frames > padding ? (p->buf_frames - padding) : 0;
    UINT32 want = (UINT32)(len / 4u);
    if (want > avail) want = avail;
    if (want == 0) return 0;
    BYTE *dst = NULL;
    if (FAILED(IAudioRenderClient_GetBuffer(p->ren, want, &dst)) || !dst) return -2;
    memcpy(dst, pcm, (size_t)want * 4u);
    IAudioRenderClient_ReleaseBuffer(p->ren, want, 0);
    return (int32_t)(want * 4u);
}

void haemo_audio_play_close(uint64_t h) {
    HaemoAudioPlay *p = (HaemoAudioPlay *)(uintptr_t)h;
    if (!p) return;
    if (p->client) IAudioClient_Stop(p->client);
    if (p->ren) IAudioRenderClient_Release(p->ren);
    if (p->client) IAudioClient_Release(p->client);
    if (p->dev) IMMDevice_Release(p->dev);
    free(p);
}
