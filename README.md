# SDRX 2.0.0

SDRX is a software-defined radio for Windows x64. Tune a local or network receiver, compare channels in the same passband, inspect spectrum statistics, and record or replay IQ with its acquisition timeline. You can start with an included demo or a file.

[Windows x64 portable ZIP](https://github.com/huskyyy177/SDRX/releases/download/v2.0.0/SDRX-2.0.0-x64-portable.zip) · [中文操作手册](README.zh-CN.md) · [Release notes](CHANGELOG.md) · [Test results](VALIDATION.md)

## First reception

1. Extract the entire ZIP to a new folder and open `sdrx.exe`. For a separate settings profile, run `.\sdrx.exe --config-dir .\profile`.
2. Choose a demo, an IQ file, or RTL-SDR USB. The portable package includes SoapySDR, the RTL module and the user-space libraries. The USB device must have an appropriate Windows driver. Close other receivers using that device.
3. Pick a frequency supported by your receiver and the local band plan. Start reception. **Diagnostics → Device check** shows the actual LO, tuning offset, passband, sample rate, driver gain, age of the last block, and losses. The exported summary omits serial numbers, location, local paths and raw logs.
4. On FC0013, **TUNER** shows the signed tuner gain. The aggregate SoapySDR gain starts at zero. A 19.1 dB tuner setting is 29.0 dB on that scale. Switch off both AGCs for repeatable measurements. Leave Bias-T off unless your equipment requires it.

## Receiver and analysis

- Use independent receiver windows or up to 16 VFOs per window. CPU spectra use single-precision FFTW. A compatible NVIDIA runtime can accelerate large spectra. The UI reports the active backend.
- Inspect PSD in dBFS/Hz, equivalent noise bandwidth, channel occupancy, adjacent power and percentile levels. Trigger on IQ amplitude, phase or instantaneous frequency. Export a marked SigMF clip with 200 ms before and 500 ms after the event.
- IQ recordings distinguish input loss, changes in RF settings, and writer drops. Scheduled recording, preroll, file splitting and replay retain sample positions where known.
- See the [52-module workbench matrix](CODECS.md), [control protocol](api/receiver.proto) and [plugin SDK](plugins/SDK.md). Native plugins and VST3 use worker processes on Windows. Only load trusted code.
- Absolute power and noise figure require calibrated references. Synchronous dual-channel capture requires two RX channels on one coherent stream. The RTL2832U / FC0013 hardware check covered short receive-only operation. No RF transmission was used.

## Build and test

The desktop build uses C++20, CMake 3.25 or later for the presets, Visual Studio 2022 x64, Qt 6.8 with ShaderTools and LinguistTools, and vcpkg in manifest mode. Adapt the local Qt and vcpkg paths in [CMakePresets.json](CMakePresets.json) or override them on the command line.

```powershell
cmake --preset msvc
cmake --build --preset release --target sdrx_tests
ctest --preset release --output-on-failure
python -m unittest discover -s tests -p "test_*.py"
```

For the full Windows build, start with an empty build directory. Run `./tools/restore_release_inputs.ps1 -RuntimeDir <extracted-2.0.0-folder>` before configuring, then add `-DSDRX_REQUIRE_BUNDLED=ON` to the configure command. This copies optional libraries, drivers and receiver helpers. Build the host from source as above. To stage the runtime, run `cmake --install build --config Release --component Runtime --prefix out/SDRX-2.0.0-x64-portable`. To reproduce the local recording tests, see [fixture requirements](tests/data/README.md) and set `SDRX_REQUIRE_LOCAL_FIXTURES=ON`. The [CI workflow](.github/workflows/ci.yml) also exercises a minimal profile.

For the receive-only CPU CLI on Ubuntu 24.04, install `cmake ninja-build g++ pkg-config libfftw3-dev qt6-base-dev libspdlog-dev libsoapysdr-dev`. This profile uses Qt Core and links the FFTW float threads library separately. It has no desktop UI, audio output, CUDA, VST, serial control or external decoder bundle. SoapySDR is optional and actual hardware requires a matching driver module.

```sh
cmake -S . -B cpu -G Ninja -DSDRX_HEADLESS_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build cpu
ctest --test-dir cpu --output-on-failure
./cpu/sdrx_iq --demo --frames 5
./cpu/sdrx_iq --wav demo/demo_nfm_240k.wav --frames 5
```

## License and source

SDRX original code is licensed under [GPL-3.0-or-later](LICENSE). Third-party software and data keep their respective licenses. See [source and redistribution notes](COPYING.md), the [third-party sources](https://github.com/huskyyy177/SDRX/releases/download/v2.0.0/SDRX-2.0.0-third-party-sources.zip) and the [audit resolution index](SDRX_AUDIT.zh-CN.md).
