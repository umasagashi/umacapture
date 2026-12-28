<div align="center"><img src="https://raw.githubusercontent.com/umasagashi/umacapture/develop/logo.png" width="400" alt="umacapture_logo"/></div>

# umacapture

<div align="center">

[![release](https://img.shields.io/github/v/release/umasagashi/umacapture)](https://github.com/umasagashi/umacapture/releases/latest)
[![License](https://img.shields.io/github/license/umasagashi/umacapture)](LICENSE)
![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Web-blue)

</div>

umacapture is a software that extracts in-game information from the game [ウマ娘](https://umamusume.jp/) using only image recognition.
This software is designed not to interfere with the game client or server and is not intended to violate the terms of use.

NOTE: Currently, only supports the game client for the Japanese market.


## Which version to use

umacapture comes as a Windows app and as a web app. Both capture the game screen live and import recorded videos
(H.264 in MP4).

- **Windows app**: [download the latest release](https://github.com/umasagashi/umacapture/releases/latest). Choose this
  to capture the DMM or Steam client on your PC with an installed app.
- **Web app (trial release)**: open <https://umacapture.com/>. Choose this to use umacapture without installing
  anything. It may stop or change without notice, and data stored on the server (shared and synced records) may be
  lost.

The web app supports desktop Chromium-based browsers and Firefox. Chrome on Android supports only video import, sync,
managing saved data, and importing and viewing records from share links. iOS is not supported.


## System requirements

The Windows build imposes no CPU requirement beyond the x86-64 baseline. No `/arch:` switch appears anywhere in
this repository's build files, so every first-party translation unit is compiled for MSVC's default x64 baseline,
and the bundled native libraries select wider instruction sets at run time rather than requiring them: the shipped
`opencv_world4130.dll` records `Baseline: SSE SSE2 SSE3`, with SSE4.1 / SSE4.2 / AVX / AVX2 / AVX-512 built as
runtime-dispatched code paths, and ONNX Runtime likewise chooses its kernels from a CPU-feature probe.

The web build is the stricter of the two. The recognition core is compiled with WebAssembly SIMD (`-msimd128`) and
pthreads, and ONNX Runtime is loaded as its SIMD + threaded build, so the browser must support both WebAssembly
SIMD and `SharedArrayBuffer`. Browsers gate `SharedArrayBuffer` behind cross-origin isolation, so the page has to
be served with `COOP: same-origin` and `COEP: require-corp`; without it the worker refuses the session rather than
falling back to a slower path.


## Docs

under development


## Community

Discord: https://discord.gg/Ph9hEGHR4M [Japanese/日本語]

X: https://x.com/umasagashi

## Licence

MIT License
