// Haemo Remote — Shared POSIX Fallback Shims for Hardware Video & Audio (macOS & Linux)
// Pure-Blood HRM1 lossless dirty-tile codec and HRA1 4:1 ADPCM audio codec run identically
// on all platforms; OS-specific VideoToolbox/VA-API and CoreAudio/PipeWire backends plug in here.

#include "../haemo_platform.h"

#if defined(__APPLE__) || defined(__linux__)

uint64_t haemo_gpu_h264_open(int32_t mon_index, uint32_t fps, uint32_t bitrate_bps) {
    (void)mon_index; (void)fps; (void)bitrate_bps;
    return 0; // Pure-Blood HRM1 lossless delta codec engages automatically when HW H.264 unavailable
}
int32_t haemo_gpu_h264_name(uint64_t h, uint8_t *out, size_t cap) { (void)h; (void)out; (void)cap; return 0; }
int32_t haemo_gpu_h264_dims(uint64_t h, int32_t *out_wh2, size_t cap) { (void)h; (void)out_wh2; (void)cap; return -1; }
int32_t haemo_gpu_h264_set_bitrate(uint64_t h, uint32_t bitrate_bps) { (void)h; (void)bitrate_bps; return -1; }
int32_t haemo_gpu_h264_capture_encode(uint64_t h, uint32_t timeout_ms, int32_t force_idr, uint8_t *out_nal, size_t cap) {
    (void)h; (void)timeout_ms; (void)force_idr; (void)out_nal; (void)cap; return -1;
}
int32_t haemo_gpu_h264_capture_encode_ex(uint64_t h, uint32_t timeout_ms, int32_t force_idr, uint8_t *out_nal, size_t cap, int32_t *meta2, size_t meta_cap) {
    (void)h; (void)timeout_ms; (void)force_idr; (void)out_nal; (void)cap; (void)meta2; (void)meta_cap; return -1;
}
int32_t haemo_gpu_h264_readback_bgra(uint64_t h, uint8_t *out_bgra, size_t cap) { (void)h; (void)out_bgra; (void)cap; return -1; }
void    haemo_gpu_h264_close(uint64_t h) { (void)h; }

uint64_t haemo_h264_dec_open(uint32_t w, uint32_t h) { (void)w; (void)h; return 0; }
int32_t  haemo_h264_dec_is_gpu(uint64_t h) { (void)h; return 0; }
int32_t  haemo_h264_dec_attach_hwnd(uint64_t h, uint64_t native_view) { (void)h; (void)native_view; return -1; }
int32_t  haemo_h264_dec_decode(uint64_t h, const uint8_t *nal, size_t nal_len, uint8_t *out_bgra, size_t bgra_cap, int32_t *out_wh2, size_t wh_cap) {
    (void)h; (void)nal; (void)nal_len; (void)out_bgra; (void)bgra_cap; (void)out_wh2; (void)wh_cap; return -1;
}
int32_t  haemo_h264_dec_decode_present(uint64_t h, const uint8_t *nal, size_t nal_len, int32_t *out_wh2, size_t wh_cap) {
    (void)h; (void)nal; (void)nal_len; (void)out_wh2; (void)wh_cap; return -1;
}
int32_t  haemo_h264_dec_present_bgra(uint64_t h, const uint8_t *bgra, size_t bgra_len, int32_t w, int32_t h_px) {
    (void)h; (void)bgra; (void)bgra_len; (void)w; (void)h_px; return -1;
}
void     haemo_h264_dec_close(uint64_t h) { (void)h; }

uint64_t haemo_audio_cap_open(void) { return 0; }
int32_t  haemo_audio_cap_read(uint64_t h, uint8_t *out_pcm, size_t cap) { (void)h; (void)out_pcm; (void)cap; return 0; }
void     haemo_audio_cap_close(uint64_t h) { (void)h; }
uint64_t haemo_audio_play_open(void) { return 0; }
int32_t  haemo_audio_play_write(uint64_t h, const uint8_t *pcm, size_t len) { (void)h; (void)pcm; (void)len; return -1; }
void     haemo_audio_play_close(uint64_t h) { (void)h; }

#endif // __APPLE__ || __linux__
