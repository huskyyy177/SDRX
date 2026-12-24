# SDRX 音频分析 C++ 示例

示例使用 997.25 Hz 内部参考信号，输出预热后的 8192 点分析窗所测的频率、THD 和 SNR。二次谐波设为 1%，预期读数接近 1%。程序仅使用 C++20、线程库与单精度 FFTW。无需打开 SDRX，也无需声卡。

## Windows x64 便携版

在含 `sdrx.exe` 的目录打开 PowerShell。需安装 CMake 3.24 或更新版本和 Visual Studio 2022 的 C++ 桌面工具。以下命令使用便携版内置的 FFTW 头文件、导入库和运行库，构建目录位于用户临时目录。

```powershell
$build = Join-Path $env:TEMP "sdrx-audio-example"
cmake -S sdk/audio -B $build -G "Visual Studio 17 2022" -A x64
cmake --build $build --config Release --target audio_example
& "$build\Release\audio_example.exe"
```

可在可执行文件后加输入采样率，例如 `audio_example.exe 96000`。允许 8000–192000 Hz，默认 48000 Hz。示例使用在线工作线程。离线数值测量也可直接用 `AnalysisEngine::referenceFrames`，无需按墙钟等待。

如需在自己的 CMake 工程中使用，将以下两行放在定义应用目标之后。作为子目录引入时只生成库，不会构建示例程序。

```cmake
add_subdirectory("path/to/SDRX/sdk/audio" sdrx-audio)
target_link_libraries(my_analyzer PRIVATE sdrx_audio_analysis)
```

运行自有程序前，把便携版的 `fftw3f.dll` 放在程序旁边。单独移动开发包时，复制整个 `sdk/audio` 目录，并将同一 DLL 放到其 `fftw` 子目录中。保留许可和来源说明。算法与输入约定见便携版的 `src/analysis/README.md`。

## 完整源码包

完整源码包的 `tools/audio-analysis-example` 直接使用源码树中的 `src/analysis`。Windows 下通过 `CMAKE_PREFIX_PATH` 指定外部 FFTW3f 开发包。非 Windows 平台需要 pkg-config、`fftw3f` 和 `fftw3f_threads`。构建示例和接口说明见 `src/analysis/README.md`。
