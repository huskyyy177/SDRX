# SDRX 音频分析库

`sdrx_audio_analysis` 是 C++20 静态库。它接收 8–192 kHz 双声道浮点 PCM，默认 48 kHz，输出不可变测量帧和带采样位置的短时频谱行。使用界面请看[音频分析工作区](../../README.zh-CN.md#音频分析工作区)。

## 复用

Windows x64 便携版包含独立的 `sdk/audio` 开发包。在便携版根目录执行 `cmake -S sdk/audio -B build/audio -A x64` 和 `cmake --build build/audio --config Release`，即可用随附 FFTW 开发文件构建示例。详细步骤见 `sdk/audio/README.md`。下文中的源码路径相对于完整源码包。

桌面构建已提供 `sdrx_audio_analysis` 目标。单独的 CMake 工程也可以通过 `add_subdirectory` 引入本目录，保留上级 `core`、`dsp` 中共享的类型、SPSC 队列、FFTW 封装和信号处理内核。链接库不要求 Qt、接收机、声卡或网络服务。

```cmake
add_subdirectory(path/to/sdrstudio/src/analysis audio-analysis)
target_link_libraries(my_analyzer PRIVATE sdrx_audio_analysis)
```

Windows 使用 FFTW3f 的 CMake 配置，非 Windows 平台使用 pkg-config 的 `fftw3f` 和 `fftw3f_threads`。父工程提供 xsimd 目标时可用 AVX2 运行时分派，否则使用标量内核。直接构建此目录时也可将 `src/analysis` 用作 CMake 源目录。

源码包提供独立示例 `tools/audio-analysis-example`。它生成 997.25 Hz 参考信号并打印一个稳定的 8192 点分析结果。可选参数为采样率，例如 `audio_example.exe 96000`。以下命令使用 Windows、Visual Studio 2022 和已有的 64 位 FFTW3f。请在源码根目录执行。如果 FFTW3f 装在其他位置，将第一行改为相应的安装前缀。

```powershell
$fftw = (Resolve-Path build/vcpkg_installed/x64-windows).Path
cmake -S tools/audio-analysis-example -B build/audio-independent -G "Visual Studio 17 2022" -A x64 "-DCMAKE_PREFIX_PATH=$fftw"
cmake --build build/audio-independent --config Release --target audio_example
$env:PATH = "$fftw\bin;$env:PATH"
.\build\audio-independent\Release\audio_example.exe
```

**在线输入** 由一个生产者和一个消费者共享一个 `AudioStream`。控制线程用 `start` 订阅，改变配置时创建新的订阅代次。生产者每块读取一次 `subscription()`，按返回的通道和采样点取样。每个 span 的长度以 float 计数，布局为 L、R、L、R。双路输入的长度必须一致。下例展示各线程的职责。

```cpp
#include "analysis/AnalysisEngine.h"

using namespace sdrx::audio;
auto port = std::make_shared<AudioStream>();
AnalysisWorker worker(port);

void startMeters() {
    Settings options;
    options.input = {Tap::Filtered, Tap::Demodulated, 0};
    options.sampleRate = 96000;  // Use the producer clock.
    options.fftSize = 8192;
    options.averages = 8;
    options.trace = Trace::Transfer;
    worker.start(options);
}

void onPcm(std::span<const float> filtered, std::span<const float> raw,
           int delayFrames, bool gap) {
    auto to = port->subscription();
    if (to) port->publish(to, filtered, raw, delayFrames,
                          gap ? Boundary::SourceGap : Boundary::None);
}

void refreshDisplay() {
    Update update = worker.take();
    if (update.changed && update.latest) {
        const Frame& frame = *update.latest;
        // Read spectrum, auxiliary, phaseDeg, coherence, groupDelayMs or impulse.
    }
    // Consume every row in update.lines, including measurement boundaries.
}
```

`worker.stop()` 解除订阅并结束分析线程。每个端口只能有一个读者。额外消费者应有自己的队列。无音频块可发时可用 `interrupt` 单独报告断点。上例固定为 B 对 A，动态切换采样点时须按当前订阅选取信号。

**离线输入** 可直接构造 `AnalysisEngine(settings)` 并依次调用 `push(packet, output)`。每包最多 256 个双声道帧。连续段的 `token` 固定，`first` 为本包首个采样帧的序号，`frames` 为本包双声道帧数。零样本断点允许空数据。回调中的空 `FramePtr` 表示上一段已失效。所有 `end` 为尾后序号，除以 `Settings::sampleRate` 可得该订阅内的音频秒数。源没有报告丢失长度时，时间轴不能恢复缺失的墙钟时间。

**离线参考** 设 `Settings::generator.enabled = true`，再调用 `AnalysisEngine::referenceFrames(frames, output)` 可直接生成指定帧数并计算读数。它和在线工作线程使用相同的连续相位激励。每次调用都从一个新测量段开始。正弦使用 `testHz`，双音、八音和对数扫频使用 `firstHz` 与 `lastHz`。扫频长度为 `seconds`，其余激励包括 MLS、白噪声和粉红噪声。双音测量同时指定 `imdFirstHz` 和 `imdSecondHz` 并关闭单音拟合。设置输入采样率后应按该时钟检查频率范围。

文件、声卡、WASAPI 回环和 UDP 的适配层在桌面工程的 `src/audio/AnalysisInput.cpp`。独立使用本库时，外部程序也可以直接发包，保持真实采样时钟。声道分离测量选 `Component::Right`，主信号包内放 LR，参考包内放 LL，设置 `referenceOnLeft=true`。这会让仪表和波形中的 L 显示对齐后的参考，R 继续显示测量路。

## 从接收机到工作区

下表的界面与接收机实现文件位于完整源码包。便携版开发包只包含分析库及其依赖的处理代码。

| 组件 | 职责 |
| --- | --- |
| [AudioStreamBus](../audio/AudioStreamBus.h) | 在 DSP 块开始时汇总订阅。同一 VFO 只解调一次，按需复制所选阶段。原有通道路由、录制、网络转发和播放接口各自接收对应的信号。 |
| [AudioStream](AudioStream.h) | 预分配的 SPSC 队列，发布不分配内存、不加锁、不等待。队列满时舍弃剩余分析数据并记录帧数。新的订阅代次拒收旧包。 |
| [AnalysisEngine](AnalysisEngine.h) | 完整处理每个重叠窗，按需计算高级曲线。工作线程和 GUI 之间只交换结果。读者落后时最多暂存约 128 行，丢行会标出断点。 |
| [AudioAnalyzerModel](../app/AudioAnalyzerModel.cpp) | 每个接收窗口独立，以约 33 ms 间隔读取分析结果，管理约 45 秒历史、冻结快照、标记和导出。关闭分析时解除订阅。 |
| [AudioPlot](../ui/AudioPlot.cpp) | 使用 Qt Quick、现有主题和色图。支持的设备上，[RHI 瀑布图](../ui/AudioWaterfall.cpp) 将半精度的原始 dB 数据按行写入循环纹理，缩放和调整配色无须重新上传历史。软件后端使用 QImage。波形按像素列保留极值。 |
| [TapRecorder](../audio/TapRecorder.cpp) | 另一个订阅和磁盘线程。录音固定在启动时的采样点，切换显示设置不会改变录音来源。分析端阻塞或丢行不影响录音。 |

采样点 A 取解调后、去加重和静噪前的双声道音频。WFM 已分离左右声道。其他解调模式按需要用独立历史的重采样器与主路径对齐。B 取音频处理后、内置 AGC 前，C 取 AGC 后、逐通道音效和混音前。D 位于主监听音量和平衡后、播放缓冲队列前。网络转发继续使用监听音量前的数据。

`delay` 等于主信号延迟减去参考延迟，单位为双声道帧。正值延迟参考，负值延迟主信号。对齐缓冲未填满时不产生读数。内置谱降噪延迟 512 帧，切换效果的交叉淡化期间暂不对比 A 与后级。多 VFO 混音及替换后的解码语音无法与单路信号配对。需要估计未知时延时开启 `Settings::autoAlign`。每个连续段用前 max(4096,N) 个样本计算去均值、补零后的线性互相关，按重叠能量归一。对互功率谱补零作 8 倍插值，并在主峰处细化。搜索半径不超过该段的三分之一或 100 ms。相关峰低于 0.45、旁峰过强或峰值落在搜索边缘时保留已知延迟。可靠估计采用整数移位和 31 抽头窗化 sinc 分数延迟补偿。具体见 [Alignment](Alignment.h)。

`Frame::appliedDelay` 是实际使用的相对时延，单位帧，`delay` 为输入端报告的整数延迟。`autoAligned` 指示估计是否生效，`delayConfidence` 给出归一化相关峰。两台独立时钟产生的漂移和滤波器的频变群延迟无法由单个常数修正。

源缺口、队列溢出、无效样本、通道处理条件或路由改变会重置测量窗、平均、峰值保持、单音锁定和响度积分。GUI 跳过旧行只影响历史显示和片段连续性。冻结时仍可在后台采集，停收后保留已冻结的快照。重新开始接收、改变分析条件或关闭工作区会清除快照。

## 单位与测量条件

分析滤波器默认旁路。可选二阶 Butterworth 高通或低通、两者串联的带通，以及按数字 −3 dB 带宽设计的二阶陷波。每个声道独立保存状态。滤波在双路时延补偿之后，仅作用于主路测量和历史片段。参考信号、接收机、监听、网络和连续录音保持原始采样点的数据。界面在单音与双音测试期间自动旁路分析滤波，库会拒绝同时启用这两项的设置。

- PCM 满刻度为 ±1。RMS 与采样峰值以 1 为参考，满幅正弦 RMS 为 −3.01 dBFS。峰峰值以 FS 表示。采样峰值不包含过采样真峰值估计。Mid 与 Side 分别为 (L+R)/2 和 (L−R)/2。声道相关性为去均值后的 Pearson 系数，平衡为右减左。
- FFT 点数为 512–16384 的二次幂，步长 N/2。短窗最多 48 个显示行每秒，Welch 平均仍使用每个窗。幅度谱按相干增益归一，单边 PSD 按窗能量和采样率归一，直流与奈奎斯特频点不翻倍。平均为最近 1–32 个窗在线性功率域的算术平均。峰值保持和历史行使用未平均的每窗结果。
- 频点间隔为 Fs/N Hz。等效噪声带宽为 Fs × Σw²/(Σw)² Hz，Fs 为当前输入采样率。底噪是去除直流和奈奎斯特后的单边 PSD 中位数，单位 dBFS/Hz。主峰排除直流，用相邻三个对数功率点作抛物线插值。它是谱峰估计，和单音拟合读数可能略有差异。
- 自相关先去直流，用两倍长度的补零 FFT 计算线性相关，并以零时延值归一。实倒谱对加窗幅度谱取自然对数再逆变换。示波器以 25% 预触发位置搜索最近一次合适的边沿，找不到时自动扫描并标记等待。
- H1 使用主信号 Y 和参考 X，按窗累加后计算 Σ(Y·X*)/Σ|X|²。显示 20 log₁₀|H1| 和 ±180° 内的相位。相干性为 |Σ(Y·X*)|²/(Σ|X|²·Σ|Y|²)。少于两帧、参考低于 −150 dBFS/Hz 或相干性小于 0.60 时省略对应增益与相位。双路 RMS 差为当前时域窗的功率比。AGC、静噪和降噪随信号变化，频响只能说明当前激励下的表现。
- 群延迟由相邻复频响的相位增量计算，单位 ms。任一相邻点无效就留空。至少八分之一频点有效时对 H1 逆变换，缺失频点置零，零时延移至数组中央。这是带限脉冲估计，尖锐频带边缘可能产生振铃。
- LUFS 按输入时钟构造双声道 BS.1770 K 加权。400 ms 窗每 100 ms 更新，短时窗长 3 秒。积分使用 −70 LUFS 绝对门和 −10 LU 相对门，使用 0.1 LU 直方图近似，以限制长时间运行内存。LRA 用 3 秒短时值按秒抽样，应用 −70 LUFS 与 −20 LU 门限，取 95% 与 10% 分位数之差。真峰值按输入速率使用 4 倍、2 倍插值或 192 kHz 原样本。两者均为估计值，未进行标准一致性认证。
- 单音模式默认关闭。要求已知 20–9900 Hz 正弦、至少 4096 点且每窗至少 6 个周期。测试频率上界还受当前测量带宽的 49.5% 限制。频率偏差须在指定值的 ±1% 内，基波功率至少占去直流信号的 95%，THD+N 不超过 10%。相邻窗频率变化不超过 0.1%，基波电平变化不超过 0.5 dB，连续三窗稳定且无 ADC 或音频过载才报告结果。
- 单音拟合固定使用 Hann 窗，逐次投影去除基波和带内第 2 至 10 次谐波，在 20 Hz 到 20 kHz 或奈奎斯特频率下方一个频点之间积分剩余噪声，取较低上限，不加权。记基波、谐波和剩余噪声功率为 S、D、N。SNR 为 10 log₁₀(S/N)，SINAD 为 10 log₁₀((S+D+N)/(D+N))，THD 为 100√(D/S)%，THD+N 为 100√((D+N)/S)%。广播节目和多音输入不适用于该测量。
- [双音 IM3](ToneFit.h) 先拟合两主音，再按残差投影估算 2f₁−f₂ 与 2f₂−f₁。每侧用相邻主音归一。合计 IMD3 为两侧三阶功率和除以两主音功率和的平方根乘以 100%。拒绝明显剪切、主线不足及无法分辨的频率布局。实际读数含对应频点的噪声和杂散。
- 内部参考是分析线程中的数值测试输入。开启时不订阅接收机，禁止引用其他采样点、缓存或导出音频。它只用于核对数字读数。信号源、接收机、声卡等设备的物理指标仍需外部校准信号。

## 保存和网络

CSV 保存当前频谱的采样位置、采样点、通道、分量、窗、实际平均帧数、频率和单位。双路增加参考和补偿帧数。频响页增加 H1 增益、相位、相干性和群延迟，脉冲响应可单独导出，未满足条件的值为空。选中瀑布行时，即使是最新一行，也导出该时刻的原始 STFT，平均帧数为 1。

片段缓存默认关闭。启用后只保留所选主信号的连续双声道 PCM，最长 45 秒，遇断点缩短。导出使用独立文件任务、带抗混叠滤波的重采样和群时延补偿。连续录音固定 48 kHz，独立于缓存，断流、处理条件变化或磁盘写入失败时结束。两种方式输出 PCM16，超出满刻度的值会限幅。Windows FLAC 通过系统 MediaTranscoder 编码。连续 FLAC 先创建同目录的 `.partial.wav`，转换失败会保留已完成的 WAV。缺少 Windows 媒体组件时可直接使用 WAV。

网络 IQ 缺包率按缺失序号数除以接收与缺失包数之和计算。无有效序号时留空。调谐往返时间来自接收源的确认。UDP 转发显示本机从发布到取出音频块的排队时间、发送数据报数、发送错误和读取时跳过的音频块数。发送端无法据此测出远端丢包率、传输耗时或声卡输出总延迟。
