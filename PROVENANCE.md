# Origin and contributions

The kit uses independently authored Blood source and the standard library from the pinned Blood 0.0.26 compiler release. CI downloads the official compiler and verifies the archive against its pinned SHA-256 before extraction. There are no external runtime packages. Review the compiler runtime notices before distributing executable builds.

Design inputs are product requirements, implementation-neutral research and public documentation linked under docs. RustDesk is an external behavioral and benchmark reference only. No source, translations, tests, protocol constants, imagery or old prototype material are accepted from it or its derivatives.

Windows zero-copy Media Foundation hardware H.264 MFT activation and `ID3D11VideoProcessor` BGRA→NV12 patterns in `native/platform/win32/win_gpu_h264.c` were informed by and adapted from MIT-licensed [BloodDesk](https://github.com/Dafenxz0/blooddesk) (`Copyright (c) 2026 Dafenxz0`, MIT License). No BloodDesk crypto or TLS code is reused; Haemo Remote uses reviewed OS platform Schannel TLS 1.3 and CNG/BCrypt exclusively.

Pure-Blood `std.simd.u8x16` swizzle/weave pixel-packing techniques in `native/src/codec.blood` (`nv12_to_bgra_blood_simd`) were informed by MIT-licensed [smear](https://github.com/alecharmon/smear) (`Copyright (c) 2026 smear contributors`, MIT License, `libs/frames/yuv.blood`). Haemo Remote does not invoke `smear` or FFmpeg as a CLI subprocess and does not reuse smear's Linux-only NVIDIA (`dlopen`) or third-party notice-bearing codec modules.

For each contribution identify author, design inputs and rights to distribute under MIT. Review the diff for private information and inherited code. Record each dependency's source, version, hash, SPDX license, transitive notices, linkage and distribution rights before adoption. Require compatible permissive terms and separate codec patent review. Keep unverified material out of builds. Produce an SBOM and retain review evidence per release.
