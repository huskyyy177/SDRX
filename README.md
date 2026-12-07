# SDRX 1.2.0

SDRX is a Windows x64 software-defined radio application. Tune live signals, inspect their spectrum and waterfall, record IQ, or replay a capture through the same receiver. Seven built-in demo scenes let you try it with just a sound card.

[Download for Windows x64](https://github.com/huskyyy177/SDRX/releases/download/v1.2.0/SDRX-1.2.0-x64-portable.zip) · [1.2.0 release notes](https://github.com/huskyyy177/SDRX/releases/tag/v1.2.0) · [中文使用手册](README.zh-CN.md)

## Run the Windows portable edition

1. Open **Releases → SDRX 1.2.0** on GitHub and download `SDRX-1.2.0-x64-portable.zip`. Extract the entire archive into a new folder and run `sdrx.exe`.
2. On first launch, select the NFM demo to listen to its test tones and follow the carrier at 100.025 MHz. To replay a recording, press **Ctrl+O** and choose an IQ file.
3. To use an RTL-SDR, connect the receiver, select **RTL-SDR USB**, then start reception. The portable build includes the SoapyRTLSDR module and its runtime libraries. The device needs a compatible Windows USB driver.

Switch the interface language under **设置 → 界面 → 界面语言 → English**. To verify the download, run `Get-FileHash .\SDRX-1.2.0-x64-portable.zip -Algorithm SHA256` in PowerShell and compare the result with the [release checksum](release/SDRX-1.2.0-x64-portable.zip.sha256).

## Receiver features

- Tune AM, NFM, WFM stereo, USB, LSB, CW, DSB and raw IQ. Each receiver window supports up to 16 independently tuned VFOs.
- Inspect a live spectrum or waterfall with FFT sizes up to 4,194,304 points. Compatible NVIDIA systems can use cuFFT for large main-spectrum transforms.
- Scan bookmarks or a frequency range, save exclusion lists and revisit hits. Record wideband IQ as WAV/RF64 or SigMF using Float32, Int16 or UInt8 samples, or record demodulated audio to WAV.
- Use SoapySDR hardware, network sources, sound-card IQ or local files. Control the receiver through CAT, Hamlib, WebSocket or gRPC, and read live IQ from Windows shared memory. [gRPC protocol](api/receiver.proto)
- Extend the receiver with native audio, IF and demodulator plugins or per-VFO VST3 effects. [Native plugin SDK](plugins/SDK.md)

## Build and test

Install Visual Studio 2022 with the x64 C++ tools, CMake 3.25 or later, vcpkg, and a Qt 6.8 MSVC 2022 x64 kit with ShaderTools and LinguistTools. The release used Qt 6.8.3. Set `VCPKG_ROOT` to the vcpkg checkout and `QT_ROOT_DIR` to the Qt kit directory, then run these commands from the source root in PowerShell.

```powershell
cmake --preset msvc "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" "-DCMAKE_PREFIX_PATH=$env:QT_ROOT_DIR"
cmake --build --preset release
ctest --preset release --output-on-failure
.\build\bin\Release\sdrx.exe
```

CMake installs the vcpkg dependencies declared in `vcpkg.json`. For a build with the same optional decoder and device runtimes as the portable release, run `.\tools\restore_release_inputs.ps1 -RuntimeDir <extracted-portable-folder>` before configuring. The [Chinese manual](README.zh-CN.md#构建与启动) also describes how to build individual backends.

## Tested with an RTL2832U / FC0013

The Windows x64 release received WFM at 95.000 MHz and 2.048 MSa/s. All six IQ format combinations recorded 917,504 complex samples each. The receiver reported zero dropped source samples during that run. All four CTest targets passed, including 302 core test cases. Full-duplex transmission and second-receiver trunk following were exercised with simulated hardware. [Hardware measurements](verification/1.2.0/fc0013.json) · [Verification summary](release/SDRX-1.2.0-x64-verification.json)
