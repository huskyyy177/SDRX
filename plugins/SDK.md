# SDRX receiver SDK · ABI 1

The Windows distribution includes `sdk/include/PluginApi.h` and a standalone example project under `sdk/monitor_tools`. Build with an x64 C++ compiler and CMake.

```powershell
cmake -S sdk/monitor_tools -B plugin-build -A x64
cmake --build plugin-build --config Release
```

Close SDRX, copy the compiled DLLs from `plugin-build/bin/Release/plugins` into the application's `plugins` directory, and enable native plugins in Audio settings. Each DLL needs a unique plugin ID. On Windows all native ABI plug-ins share a helper process running under the user's account. A crash or a callback timeout bypasses that worker's processing. Built-in demodulation continues. Load plugins you trust. VST3 audio effects have their own in-process host.

## Implement a plugin

Export `sdrx_plugin_entry` with C linkage. Return static, size-tagged descriptors, and check the negotiated ABI. Existing ABI 1 audio and decoder descriptors remain valid. Allocate per-VFO state in `create` and release it in `destroy`. The host owns the buffers for the duration of the callback. Keep callbacks short and perform disk, network, and UI work elsewhere.

| Capability | Callback and data |
| --- | --- |
| `SDRX_CAP_AUDIO_PROCESSOR` | `process` modifies mono mid-channel audio in place. The host preserves the stereo side component. |
| `SDRX_CAP_CHANNEL_DECODER` | `channel_decoder` receives read-only interleaved CF32 channel IF and tuning metadata. Return nonzero to replace the displayed UTF-8 text, respecting `text_size`. |
| `SDRX_CAP_IF_PROCESSOR` | Append `channel_dsp` to the vtable, set descriptor sizes, and implement `process_if`. Registered stages modify channel I/Q in filename order before demodulation. |
| `SDRX_CAP_DEMODULATOR` | Supply an `X-` mode ID followed by 1–13 uppercase ASCII letters or digits, a default bandwidth and `demodulate`. Fill one mono float per input frame at channel rate. The host gates and resamples to 48 kHz. The mode appears in the receiver selector and through the control API. |

`envelope_demod` demonstrates `X-ENVELOPE`. `cw_decoder` reports Morse, `demo_agc` processes mixed audio, `burst_statistics` measures threshold crossings and duty, and `dtmf_monitor` confirms tone pairs in consecutive 40 ms discriminator windows. External tools can read local I/Q on Windows with `sdrx --iq-shm KEY` and `python tools/read_shared_iq.py KEY`, or use gRPC IQ/audio and loopback PCM UDP.

## Legacy SDR# panels

In Audio settings choose **Open legacy SDR# panel**, select the plugin DLL, then select the directory containing its matching `SDRSharp.Common.dll` and dependencies. The Windows .NET Framework bridge opens an independent WinForms window and can retry in a 32-bit process. It supports the `ISharpPlugin` lifecycle, frequency, detector mode and filter bandwidth controls, and a small set of status properties. The legacy Frequency Manager is the tested reference panel. Stream hooks and newer .NET host APIs require a different host. Panel settings are kept under the SDRX configuration directory.
