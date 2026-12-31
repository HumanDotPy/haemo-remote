// Haemo Remote — Canonical Cross-Platform Native Adapter ABI Contract
// All protocol validation, policy/trust/mesh auth, CUA revision/lease orchestration,
// HRM1/HRA1 codecs, hybrid switching, file transfer, MCP server, signed self-updater,
// and Blood `pkg/ui` desktop UI live in pure Blood (`native/src/*.blood`).
//
// Each OS adapter (`win32/`, `macos/`, `linux/`) implements ONLY this minimal C ABI
// over reviewed OS/system libraries (Schannel/CNG, Security.framework, OpenSSL 3,
// DXGI/ScreenCaptureKit/PipeWire, UIA/AXUIElement/AT-SPI2, WASAPI/CoreAudio/PipeWire).

#ifndef HAEMO_PLATFORM_H
#define HAEMO_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Desktop / secure-session status codes (must fail closed on non-zero!)
#define HAEMO_DESKTOP_OK                 0
#define HAEMO_DESKTOP_LOCKED_OR_SECURE   1
#define HAEMO_DESKTOP_PROTECTED_ELEVATED 2
#define HAEMO_DESKTOP_NO_PERMISSION      3

// UIA / Accessibility action kinds (matching native/src/cua.blood)
#define HAEMO_ACT_INVOKE     1
#define HAEMO_ACT_TOGGLE     2
#define HAEMO_ACT_SET_VALUE  3
#define HAEMO_ACT_SELECT     4
#define HAEMO_ACT_FOCUS      5
#define HAEMO_ACT_EXPAND     6
#define HAEMO_ACT_COLLAPSE   7

// ---------- Identity & Reviewed mTLS 1.3 Transport ----------
// NOTE: Retain TODO(blood-tls-audit) in each OS TLS file until Blood external TLS audit completes.
uint64_t haemo_identity_create(const uint8_t *label, size_t len, int32_t persisted);
int32_t  haemo_identity_fingerprint(uint64_t id_h, uint8_t *out_hex, size_t cap);
int32_t  haemo_identity_export_pub(uint64_t id_h, uint8_t *out_pub65, size_t cap);
int32_t  haemo_identity_sign(uint64_t id_h, const uint8_t *msg, size_t msg_len, uint8_t *out_sig64, size_t cap);
int32_t  haemo_verify_ecdsa_pub(const uint8_t *pub65, size_t pub_len, const uint8_t *msg, size_t msg_len, const uint8_t *sig64, size_t sig_len);
void     haemo_identity_destroy(uint64_t id_h);

uint64_t haemo_tls_accept(uint64_t sock_fd, uint64_t id_h, uint32_t timeout_ms);
uint64_t haemo_tls_connect(uint64_t sock_fd, uint64_t id_h, uint32_t timeout_ms);
int32_t  haemo_tls_peer_fingerprint(uint64_t tls_h, uint8_t *out_hex, size_t cap);
uint32_t haemo_tls_protocol_id(uint64_t tls_h);
int32_t  haemo_tls_send(uint64_t tls_h, const uint8_t *data, size_t len);
int32_t  haemo_tls_recv_exact(uint64_t tls_h, uint8_t *out, size_t len);
void     haemo_tls_close(uint64_t tls_h);

// ---------- Display Capture, Monitors, Windows & Secure-Desktop Guard ----------
uint64_t haemo_dxgi_open(int32_t mon_index);
int32_t  haemo_dxgi_width(uint64_t cap_h);
int32_t  haemo_dxgi_height(uint64_t cap_h);
int32_t  haemo_dxgi_acquire(uint64_t cap_h, uint32_t timeout_ms, uint8_t *bgra, size_t bgra_cap,
                            int32_t *dirty, size_t dirty_cap, int32_t *meta4, size_t meta_cap);
void     haemo_dxgi_close(uint64_t cap_h);

int32_t  haemo_desktop_status(void);
int32_t  haemo_enum_windows_raw(uint8_t *out, size_t cap);
int32_t  haemo_enum_monitors_raw(int64_t *out_rows, size_t cap_i64);

// ---------- Resident Background Accessibility / Semantic Control ----------
uint64_t haemo_uia_open(void);
void     haemo_uia_close(uint64_t uia_h);
int32_t  haemo_uia_read_tree(uint64_t win_id, uint8_t *out_json, size_t cap);
int32_t  haemo_uia_read_tree_v2(uint64_t uia_h, uint64_t win_id, int32_t max_elements, int32_t max_depth,
                                uint8_t *out_json, size_t cap, int32_t *meta2, size_t meta_cap);
int32_t  haemo_uia_act_background(uint64_t win_id, const uint8_t *elem_id, size_t elem_len, int32_t action_kind);
int32_t  haemo_uia_act_v2(uint64_t uia_h, uint64_t win_id, const uint8_t *elem_id, size_t elem_len,
                          int32_t action_kind, const uint8_t *arg_utf8, size_t arg_len);

// ---------- Hardware Video Encode / Decode (optional; pure-Blood HRM1 fallback always available) ----------
uint64_t haemo_gpu_h264_open(int32_t mon_index, uint32_t fps, uint32_t bitrate_bps);
int32_t  haemo_gpu_h264_name(uint64_t h, uint8_t *out, size_t cap);
int32_t  haemo_gpu_h264_dims(uint64_t h, int32_t *out_wh2, size_t cap);
int32_t  haemo_gpu_h264_set_bitrate(uint64_t h, uint32_t bitrate_bps);
int32_t  haemo_gpu_h264_capture_encode(uint64_t h, uint32_t timeout_ms, int32_t force_idr, uint8_t *out_nal, size_t cap);
int32_t  haemo_gpu_h264_capture_encode_ex(uint64_t h, uint32_t timeout_ms, int32_t force_idr, uint8_t *out_nal, size_t cap, int32_t *meta2, size_t meta_cap);
int32_t  haemo_gpu_h264_readback_bgra(uint64_t h, uint8_t *out_bgra, size_t cap);
void     haemo_gpu_h264_close(uint64_t h);

uint64_t haemo_h264_dec_open(uint32_t w, uint32_t h);
int32_t  haemo_h264_dec_is_gpu(uint64_t h);
int32_t  haemo_h264_dec_attach_hwnd(uint64_t h, uint64_t native_view);
int32_t  haemo_h264_dec_decode(uint64_t h, const uint8_t *nal, size_t nal_len, uint8_t *out_bgra, size_t bgra_cap, int32_t *out_wh2, size_t wh_cap);
int32_t  haemo_h264_dec_decode_present(uint64_t h, const uint8_t *nal, size_t nal_len, int32_t *out_wh2, size_t wh_cap);
int32_t  haemo_h264_dec_present_bgra(uint64_t h, const uint8_t *bgra, size_t bgra_len, int32_t w, int32_t h_px);
void     haemo_h264_dec_close(uint64_t h);

// ---------- Standard-User Audio Loopback & Render (48 kHz stereo s16le -> pure-Blood HRA1) ----------
uint64_t haemo_audio_cap_open(void);
int32_t  haemo_audio_cap_read(uint64_t h, uint8_t *out_pcm, size_t cap);
void     haemo_audio_cap_close(uint64_t h);
uint64_t haemo_audio_play_open(void);
int32_t  haemo_audio_play_write(uint64_t h, const uint8_t *pcm, size_t len);
void     haemo_audio_play_close(uint64_t h);

// ---------- Host Banner & Viewer Surface ----------
uint64_t haemo_ui_banner_start(const uint8_t *status_text, size_t len);
int32_t  haemo_ui_banner_is_revoked(uint64_t h);
int32_t  haemo_ui_banner_poll_window(uint64_t h, uint64_t *out_win1, size_t cap);
void     haemo_ui_banner_watch(uint64_t h, uint64_t peer);
void     haemo_ui_banner_stop(uint64_t h);

#ifdef __cplusplus
}
#endif

#endif // HAEMO_PLATFORM_H
