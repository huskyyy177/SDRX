# SDRX 2.5.0

SDRX is a software-defined radio for Windows x64. Tune a local or network receiver, compare channels in the same passband, inspect spectrum statistics, and record or replay IQ with its acquisition timeline. You can start with an included demo or a file.

Windows x64 local build · [中文操作手册](README.zh-CN.md) · [Release notes](CHANGELOG.md) · [Test results](VALIDATION.md)

## Radio Mission Center

Choose **More → Radio Mission Center**. Start a survey with the multi-signal demo and select a detection. The inspector shows modulation, occupied bandwidth, symbol timing, synchronization and candidate protocols where supported. Frame checks and streaming results are separate from feature scores. Enable **Auto IQ** to schedule bounded observations after two independent detections.

Create a plan from a signal, a CFAR event, a map target, a decoded packet or a satellite pass. The scheduler checks receiver availability, allocates a VFO and records the full IQ window. The archive links the capture, timestamped telemetry, tracks, decoder evidence and offline HTML and JSON reports. Satellite observations can track Doppler and an explicitly enabled rotator. Synchronized APT lines can produce a PNG and two georeferenced VRTs. See the [mission guide](docs/mission-center.md) and [geospatial guide](docs/geo-guide.md).

**More → AI · MCP** connects local AI clients to this receiver. The desktop listener is off by default. Copy its generated client configuration or launch `sdrx.exe --mcp` for an independent session. Read-only, receive and physical controls have separate permissions. Transmit authorization stays with the local operator. See the [MCP setup](api/mcp.md) and [tool catalog](api/mcp-tools.json).

## First reception

1. Extract the entire ZIP to a new folder and open `sdrx.exe`. For a separate settings profile, run `.\sdrx.exe --config-dir .\profile`.
2. Choose a demo, an IQ file, or RTL-SDR USB. The portable package includes SoapySDR, the RTL module and the user-space libraries. The USB device must have an appropriate Windows driver. Close other receivers using that device.
3. Pick a frequency supported by your receiver and the local band plan. Start reception. **Diagnostics → Device check** shows the actual LO, tuning offset, passband, sample rate, driver gain, age of the last block, and losses. The exported summary omits serial numbers, location, local paths and raw logs.
4. On FC0013, **TUNER** shows the signed tuner gain. The aggregate SoapySDR gain starts at zero. A 19.1 dB tuner setting is 29.0 dB on that scale. Switch off both AGCs for repeatable measurements. Leave Bias-T off unless your equipment requires it.

## Check for updates

Open **Settings → Check for updates** and click **Check for updates**. Only this action contacts the [official GitHub releases](https://github.com/huskyyy177/SDRX/releases) for version information. SDRX skips prereleases, compares numeric versions, and shows the latest release date and notes when the API supplies them. If the API is unavailable, the release page can still provide a stable tag. You can cancel a pending check. A matching official portable ZIP opens in your default browser. Installation is manual. The updater sends no receiver settings, device identifiers or listening history.

## Receiver and analysis

- **Diagnostics → Device check** reports FFT production and live display updates separately, including the 95th percentile and maximum frame intervals over the last two seconds. A display update can combine several FFT windows. Check the estimated buffer interval and the stream MTU alongside sample losses and overflows.
- Stop reception and open **Device → USB receive buffers** to select driver defaults, automatic low latency or manual size and count. The available controls depend on the local SoapySDR module. Settings follow the driver and device ID, falling back to the device selector. Automatic mode targets 8 ms using the hardware rate before software decimation. On FC0013 it is enabled by default and selects 32 KiB at 2.048 MSa/s. The bundled RTL driver defaults to 256 KiB (64 ms) when left in control. Other devices start with driver defaults. If overflows increase, try larger buffers or restore the defaults.
- **Settings** opens in its own movable window. **Network check → Check now** checks DNS and TLS for nine built-in data providers with an eight-second timeout. Leaving the page cancels pending connections. A successful handshake does not guarantee API data. Custom receiver addresses and APRS gateways are outside this check.
- Use independent receiver windows or up to 16 VFOs per window. CPU spectra use single-precision FFTW. A compatible NVIDIA runtime can accelerate large spectra. The UI reports the active backend.
- Inspect PSD in dBFS/Hz, equivalent noise bandwidth, channel occupancy, adjacent power and percentile levels. Trigger on IQ amplitude, phase or instantaneous frequency. Export a marked SigMF clip with 200 ms before and 500 ms after the event.
- IQ recordings distinguish input loss, changes in RF settings, and writer drops. Scheduled recording, preroll, file splitting and replay retain sample positions where known.
- See the [52-module workbench matrix](CODECS.md), [control protocol](api/receiver.proto) and [plugin SDK](plugins/SDK.md). Native plugins and VST3 use worker processes on Windows. Only load trusted code.
- Absolute power and noise figure require calibrated references. Synchronous dual-channel capture requires two RX channels on one coherent stream. The RTL2832U / FC0013 hardware check covered short receive-only operation. No RF transmission was used.

## Signal tools

Open **More → Signal tools** or press **Ctrl+Shift+T**. Drag the native title bar or the strip beside the heading to move this window to another display. Reopening the tool restores its page and position within the same session. You can minimize or close it while the receiver continues running.

| View | What to measure |
| --- | --- |
| [Zoom FFT](docs/zoom-fft.png) | Click the IF overview to select a sub-band. A dedicated downconverter and cascaded decimators feed a Hann FFT. Check the actual RBW and window duration, set video bandwidth and choose a detector. A held window supports a carrier counter, small-angle SSB phase noise, two-tone IM3 or mean density. |
| [Vector analysis](docs/vsa-reference.png) | Recover PSK or square QAM through 1024QAM. Select 16APSK, OQPSK, 2/4FSK or GMSK manually. Compare time and symbol traces, RC/RRC filtering, adaptive equalization, timing, carrier tracking and I/Q imbalance. Frequency modes report discriminator errors in Hz. A known preamble supports separate payload EVM, BER and FER. |
| [OFDM](docs/subcarriers.png) | Estimate cyclic prefix, spacing, fractional offset and PAPR. Supply the pilot map, optional repeating polarity and data constellation to estimate integer offset, common phase, channel response and per-carrier EVM. |
| [Cyclic spectrum](docs/scf-focus.png) | Inspect complex spectral correlation density and magnitude-squared coherence even without an OFDM lock. Hold a cell, focus on a narrow range of cycle frequencies, plot a slice or try the selected rate in the VSA. The two tools share the held IF samples. |
| Spectrum events | Arm CA-CFAR on unmerged FFT windows. Monitoring continues in the background until you stop it or stop receiving. Query the local SQLite archive by time and frequency, inspect a timeline and export the visible page. |
| [Coherent RX pair](docs/coherent-pair.png) | Open a paired SDRX SigMF capture. An independent splitter measurement enables path correction and per-bin sum and difference beams. The peak angle assumes one far-field source and retains front/back ambiguity. |

**Try the included signals.** Open either SigMF metadata file with **Ctrl+O** and leave its matching data file alongside it. Set the dial to 95 MHz, mode to NFM and bandwidth to 16 kHz. Mute playback. Both signals use a 48 kSa/s sample rate.

- [16QAM](demo/vsa-16qam.sigmf-meta) uses 4800 Bd, RRC roll-off 0.35 and a +73 Hz carrier offset. See the [VSA example](docs/vsa-rrc.png).
- [OFDM](demo/ofdm-pilots.sigmf-meta) uses 256 useful samples, a 32-sample prefix and 16QAM. Enter `-24,-8,8,24:-1` as the pilots and leave polarity blank. Expect 43 data carriers and a total offset near −347 Hz. See the [pilot grid](docs/ofdm-16qam.png).

The [FC0013 measurements](verification/2.4.0/fc0013-signals.json) cover stream continuity and CPU use. The antenna survey found no qualifying stereo pilot. Digital accuracy checks used synthetic IQ. [Measurement guide in Chinese](docs/measurement-guide.md).

The DSP and spectrum queues share read-only IQ pages while retaining independent loss accounting. At least four eligible narrowband VFOs can share a 16–256 channel polyphase bank at critical sampling or 2× oversampling. The receiver falls back to individual channels when the sub-band geometry or processing chain requires it. The audio and RF analyzers reuse bounded FFTW plans.

## Audio Analyzer

Press **Ctrl+Shift+A** or choose **More → Audio analyzer**. The analyzer opens in a separate, resizable window and keeps the RF display in place. Drag its title bar to move it. **Dock** moves it into the receiver, **Float** brings it back out, and **Esc** exits full screen. Select the demodulator output, filtered audio, post-AGC signal or monitor output. A second tap provides a synchronized reference. Analysis reads 48 kHz stereo PCM directly from the receiver. The first three taps work with the monitor muted. The last tap reflects listening gain and mute before the playback queue.

Use **Input** to analyze WAV or FLAC files, a capture device, Windows loopback, stereo PCM datagrams or an internal reference while reception is stopped. Files and devices retain their native 8–192 kHz rate. Select two of up to 32 channels, or use R as the measured signal and L as the reference. Choose **Response** to inspect delay, impulse response, group delay and coherence. Automatic alignment uses a fractional lag only when the correlation peak is reliable. Disable it to measure the original delay. Internal excitations include a sine, logarithmic sweep, two or eight tones, MLS, white noise and pink noise.

![WFM stereo demo with post-AGC audio overlaid on the demodulator reference, two frequency markers and a triggered scope](docs/audio-analyzer.png)

Use the FFT, Welch PSD, STFT history, dual-channel scope, vectorscope, LUFS, autocorrelation, real cepstrum and H1 response views. Click the waterfall to freeze a spectrum, or enable the optional 45-second audio history for clip export. The measurement filter affects the primary trace and history clips. A separate recorder captures a fixed tap continuously while you change views. Both support PCM16 WAV and Windows FLAC.

The Windows portable package includes a standalone C++20 kit under `sdk/audio`. It builds with CMake and Visual Studio using the included FFTW files. The full source package provides the external consumer example in `tools/audio-analysis-example`.

For a quick check, select receiver input, open **Distortion → Single tone** and enable the internal signal source with reception stopped. The default 1% second harmonic should yield about 1% THD and 40 dB SINAD. The reference stays inside the analysis worker. [Two-tone IM3](docs/audio-imd.png), estimated true peak and loudness range are also available. See the [C++ library and measurement notes](src/analysis/README.md).

## Measurement plans

Use `sdrx.exe --rx-bench tools/rx-bench.json rx-report.json` for a receive-only benchmark on one to eight independent Soapy devices. Adapt the device selectors and frequency to your hardware first. Use `sdrx.exe --audio-bench tools/audio-bench.json audio-report.json` for an offline sweep. The [audio example](tools/audio-bench.json) includes a low-level point where fixed noise causes THD+N to exceed its limit. The resulting failure and exit code 1 demonstrate threshold reporting. Each command requires a new output file. The [measurement guide](docs/measurement-guide.md) includes input formats, units and interpretation.

## Build and test

The desktop build uses C++20, CMake 3.25 or later for the presets, Visual Studio 2022 x64, Qt 6.8 with ShaderTools and LinguistTools, and vcpkg in manifest mode. Adapt the local Qt and vcpkg paths in [CMakePresets.json](CMakePresets.json) or override them on the command line.

```powershell
cmake --preset msvc
cmake --build --preset release --target sdrx_tests
ctest --preset release --output-on-failure
python -m unittest discover -s tests -p "test_*.py"
```

For the full Windows build, start with an empty build directory. Run `./tools/restore_release_inputs.ps1 -RuntimeDir <extracted-2.5.0-folder>` before configuring, then add `-DSDRX_REQUIRE_BUNDLED=ON` to the configure command. This copies optional libraries, drivers and receiver helpers. Build the host from source as above. To stage the runtime, run `cmake --install build --config Release --component Runtime --prefix out/SDRX-2.5.0-x64-portable`. To reproduce the local recording tests, see [fixture requirements](tests/data/README.md) and set `SDRX_REQUIRE_LOCAL_FIXTURES=ON`. The [CI workflow](.github/workflows/ci.yml) also exercises a minimal profile.

Until the 2.5.0 portable assets are published, the full CI job can use the compatible 2.4.0 driver and codec inputs with `-CompatibleCodecs`. The host is always compiled from the current source. Local input restoration requires a matching version by default.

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
