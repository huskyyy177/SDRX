# SDRX 验证记录

## 1.2.0 Windows x64 Release（2026-12-05）

四组 CTest 全部通过。核心测试 302 例，2,884,971 个断言通过。控制器 88 例通过，工作台与接收设置两组界面测试分别通过 33 和 25 例，两组最终运行日志的 QML 告警均为 0。

发行验收见[本版记录](verification/1.2.0/README.md)。`tools/verify_iq_formats.py` 通过本机 WebSocket 操作发行程序，从 RTL2832U / FC0013 获取 IQ。脚本解析六种录制的有效载荷与元数据，读回共享内存，检查扫描排除、GPU/CPU 切换及四路窄带信道化。接收配置为 95.000 MHz WFM、2.048 MSa/s，Bias-T 关闭。`tools/verify_plugin_worker.py` 用内置演示源录制自定义解调音频，然后结束该实例的插件进程并验证内置 AM 录音。

| 项目 | 输入与判据 |
| --- | --- |
| 频谱计算 | 相同随机 CF32，每组预热 2 帧、测量 21 帧。1,048,576 点完整帧中位数为 CPU 12.47 ms、cuFFT 9.00 ms。4,194,304 点为 CPU 89.28 ms、cuFFT 60.64 ms。含数据往返、加窗和平滑，原始记录见 `spectrum.csv`。 |
| 集群、双机与发射 | 独立 OP25 控制数据给出 TG 42，模拟语音接收机转至 100.325 MHz，主机保持 100 MHz。DSD-FME 通过本机 rigctl 测试。TETRA/MPT1327 使用模拟 SSE 事件验证筛选和释放。Soapy 模拟设备验证受限时长、中心重调及同时读写。发射射频、实体双机和 USB 双桨的电气输入仍需对应硬件。 |
| 多站定位与分析 | 三站带设备时间戳的合成 SigMF 预设时差为 +3 µs 和 −2 µs，测得 +2.99997 µs 和 −2.00002 µs，并核对地图交点。单台 FC0013 的主机时钟只用于 APT 首行估时。 |
| 插件和目录 | 从 SDR# 上游提交 `8c85a7513fa40cdb1625c89e2acde0b2c8935b61` 构建 Frequency Manager，检查桥接面的打开、标题与独立退出。附近台标用跨日期变更线、接收频率、缓存恢复与失败保留测试。在线服务验收见 `online.json`。 |

## 1.1.1 Windows x64 Release（2026-12-04）

本机 Intel Core Ultra 9 290HX Plus，MSVC 2022 x64。用固定种子生成相同的 CF32 数据，每项先预热两次。4K 和 32K 每项实测 101 次，1M 和 4M 每项 21 次。完整帧含输入、Blackman-Harris 窗、FFT、平滑、独立瀑布和帧交付。下表为单次操作中位耗时，单位毫秒。

| 点数 | 复数 FFT 1.1.0 → 1.1.1 | 完整频谱帧 1.1.0 → 1.1.1 | 积压两帧合并 1.1.0 → 1.1.1 |
| ---: | ---: | ---: | ---: |
| 4,096 | 0.0147 → 0.0062 | 0.0619 → 0.0296 | 0.0236 → 0.0051 |
| 32,768 | 0.1885 → 0.0817 | 0.5779 → 0.2674 | 0.1057 → 0.0351 |
| 1,048,576 | 14.8120 → 5.1301 | 29.6706 → 12.4753 | 3.8774 → 1.3436 |
| 4,194,304 | 90.6351 → 38.8530 | 174.0013 → 74.2868 | 15.0329 → 5.2889 |

4M 完整帧 P95 为 195.7589 → 79.4734 ms。普通单帧交付在本机都低于 1 微秒；这种量级接近计时器分辨率。积压基准在计时外准备两帧，旧版传共享只读引用，新版传独占帧。上述测量包含各自发行配置的编译优化，不单独归因于 IPO 或某一条 SIMD 指令。两版基准分别见[改动前](verification/1.1.1/perf-before.csv)和[改动后](verification/1.1.1/perf-after.csv)。

四组 CTest 通过，带独立参考素材的核心测试通过 294 个用例。新增回归覆盖双点探针的幅度归一化、实数 FFT 的直流和奈奎斯特频点、非对齐输入、频谱池的只读生命周期、跨队列的大窗、真实队列溢出、立体声缓冲和 120 秒模拟输入的持续混音失衡。FC0013 在 95.000 MHz、1.024 MSa/s、Bias-T 关闭时连续生成两张 4M 频谱，诊断记录源、显示队列和混音对齐丢弃均为零。录制期间将监听目标依次改到 230 和 25 ms，并核对 SigMF 回放的 4,096 个复样本与录制数据逐字节相同。实机试验使用无声卡的 headless 接收，监听回调的升降延迟和声道顺序另用确定性测试核对。

12 月 5 日从同版 Setup 还原可选运行库，在新目录重新构建 Windows Release。最终安装包的验收保留了[逐文件散列](verification/1.1.1/payload.sha256)、[接收实测](verification/1.1.1/fc0013/results.json)和[界面工作流检查](verification/1.1.1/full-ui/ui-report.json)。

## 1.1.0 Windows x64 Release（2026-12-04）

| 检查 | 结果 |
| --- | --- |
| 核心与回归样本 | MSVC x64 Release 启用本地可选参考样本，285 个核心用例通过，2,879,704 个断言通过。包括 32 相分信道隔离、突发峰分组、P25 C4FM 合成控制信道、CTCSS/DCS、预录跨写盘队列和高采样率的硬件时间戳连续性。 |
| 控制器与界面 | 79 项控制器检查通过。每日录制覆盖待机启动、调谐、写盘、自动停止、主动取消、切换源、退出和冲突。单次 UTC 时段覆盖重启恢复、AOS 起录和 LOS 截止。两套 Qt 离屏界面检查覆盖接收设置和无线电工作台。 [CTest 报告](verification/1.1.0/ctest.log) |
| 在线短波时刻表 | Qt 经 HTTPS 从 SkyWave 镜像取得 EiBi B26 CSV，490,500 字节，解析并缓存 8,395 条有效记录。单独验证跨 UTC 午夜、语言与异地转播台址、拒绝无效数据后保留原缓存。 |
| 接收与数据出口 | 1.1.0 暂存版用独立配置打开 RTL2832U / FC0013，Bias-T 关闭。中心 94.770 MHz，WFM 95.000 MHz，1.024 MSa/s，立体声锁定，最终计数丢样 0。gRPC 实收 IQ 32,768 帧、48 kHz 双声道 1,536 帧，`rtl_tcp` 收到 16,384 字节，UDP 收到 24 个非空数据包。SigMF 含 3,670,016 个复样本，再用 SDRX 打开，4,096 个回放 IQ 样本与磁盘内容逐字节一致。 [此次实测](verification/1.1.0/fc0013-stage.json) |
| 扩展与时间同步 | 从独立暂存目录的 SDK 构建了两个插件 DLL。模拟 Soapy 验证了同一流中 RX1/RX0 的主参考顺序、两路协商速率、参考抵消和下一 PPS 的设时调用。TDOA 工具以合成的共同纪元验证 17,000 ns 差值，并拒绝缺时戳、非整数时戳和频率不匹配的输入。 |

FC0013 只验证单通道接收。SoapyRemote、AOR、FUNcube、Airspy 专用开关、相干双天线、硬件 PPS 与实际射频发射仍需对应设备。绝对灵敏度需要已知电平的信号源。20–60 MSa/s 持续采集和写盘性能仍需在目标主机测量。

<a id="fc0013-ab"></a>

## FC0013 广播、干扰及校准复测（2026-12-03 至 2026-12-04）

两天使用同一只 RTL2832U / Fitipower FC0013，2.048 MSa/s。12 月 3 日在内置 FM 广播段录了七个频点，每段 4 秒。12 月 4 日复录五个频点，其中 95.0 MHz 使用两个增益档，各段 8 秒。直连 librtlsdr 的通常设置为 19.7 dB。SoapySDR 实际运行时另读得总增益 19.1 dB 和 TUNER 级 9.2 dB。每组处理开关使用完全相同的输入 IQ，保留原始文件的 SHA-256。[12 月 3 日采样及增益记录](verification/rx-upgrade-20261203/captures.json) · [补录频点](verification/rx-upgrade-20261203/extra.json) · [12 月 4 日录音清单](verification/rx-20261204/captures.json)

### 实播 FM 与干扰

同一生产解调器输出 WFM 复合基带和 48 kHz 双声道。比较时跳过首 0.5 秒，使用 32,768 点 Welch 谱。导频指标为距 19 kHz 不超过 80 Hz 的峰值与两侧 250–800 Hz 噪底中位数之比。锁定率为有效数据块中锁定的比例。

| 现场录音或同样本对照 | 结果 |
| --- | --- |
| 12 月 3 日，修订前后立体声检测，均衡关 | 89.6、98.8、102.4 MHz 的锁定率均从 0% 到 100%，90.4 MHz 对照仍为 0%。观察窗各 3.5 秒。 |
| 12 月 3 日，开启 FM 均衡 | 95.0 MHz 导频由 25.91 升到 28.98 dB。104.3 MHz 由 16.89 降到 16.25 dB。 |
| 12 月 4 日，开启 FM 均衡 | 93.1 MHz 由 37.36 升到 41.08 dB。95.0 MHz 由 36.52 降到 35.74 dB，两者都全程锁定。98.8 MHz 由 9.40 降到 8.97 dB，两种设置均未锁定。 |
| 12 月 4 日，实际低增益接收 | 95.0 MHz 在 −9.9 dB 增益时，均衡关闭的导频仅高出 1.66 dB，开关两组均未锁定。90.4 MHz 安静对照同样未锁定。 |
| 实录同通带窄线，两个独立采样中心 | 98.800 MHz 的通带内，中心频率分别设为 98.630 和 99.010 MHz 时均出现 98.816 MHz 窄线。对每段 IQ 在 +16 kHz 设 250 Hz 宽、60 dB 深单边 IF 陷波。窄线 ±24 Hz 内的积分功率分别下降 25.88、30.86 dB，两侧相距 1–3 kHz 的平均功率均变化 −0.022 dB。窄线的物理来源未知。 |

上述数字描述该时段、该接收棒和天线位置。不同天线录音之间的比较受传播与节目变化影响。单天线实播录音没有独立的自然回波时延或干净节目参考。[原检测器结果](verification/rx-upgrade-20261203/before-pilot.json) · [12 月 3 日 A/B](verification/rx-upgrade-20261203/results.json) · [12 月 4 日 A/B](verification/rx-20261204/fm-ab.json) · [窄线录音与双中心核对](verification/rx-20261204/fm-lines.json) · [陷波 A/B](verification/rx-20261204/notch-ab.json)

用 95.0 MHz 原始录音作时间对齐的参考，在线性 IQ 中加入已知损伤后重新解调。误差以 `10 log₁₀(Σ(y−ref)² / Σref²)` 表示，越低越接近参考。

| 受控损伤 | 均衡关 → 开 |
| --- | --- |
| 原录音加入延迟 24 个 RF 样本（11.72 µs）、相对幅度 0.55、相位 0.8 rad 的回波 | 导频 23.77 → 29.18 dB，单声道误差 −8.71 → −11.61 dB，相关系数 0.938 → 0.965。 |
| 将另一段实播录音同频叠加，干扰信道功率相对目标 −8 dB | 单声道误差 −7.65 → −8.21 dB，相关系数 0.910 → 0.923。 |

[受控损伤生成与参数](verification/rx-upgrade-20261203/run-ab.py) · [可复用的回放比较工具](tools/receiver_ab.py)

### 中波、短波与频率参考

12 月 4 日按项目频段表扫描了中波和 15 个短波广播段。直采 I、Q 两路各用两个调谐中心，寻找高于局部噪底的共同窄线。对候选另录 4 秒，换中心重复采样。在 9.600 MHz 和约 3.95928 MHz 重见窄峰。将两侧 300–2800 Hz 的频谱作共轭相关，9.600 MHz 两次的平均幅度平方相干度为 0.0163、0.0208，3.95928 MHz 为 0.0178、0.0146，61 段纯噪声的预期值约 0.0164。12 月 3 日的两段 11 米录音在 25.67–26.10 MHz 内没有通过双中心检验的共同窄峰。现场录音尚未确认带有可辨别调制的 AM 节目。[第一组扫描](verification/rx-20261204/am-survey.json) · [其余广播段](verification/rx-20261204/remaining-bands/am-survey.json) · [双中心载波和边带分析](verification/rx-20261204/am-analysis.json)

将可知的 AM 节目与 11 米实测底噪、选择性载波衰落、延迟路径和窄带干扰叠加后，与干净解调音频的相关系数为包络 0.676、同步 AM 0.719、同步加抗衰落 0.703。[AM 回放与参考](verification/rx-upgrade-20261203/results.json)

对 5、10、15 MHz 标准频率位置执行独立载波 PPM 工具，均未取得满足隔离度与重复性要求的频标。随后对来源未知的 98.816 MHz 窄线作独立复核，两个新采样中心的最强候选频率不一致，工具也拒绝给出 PPM。软件未采用现场 PPM 修正。对实播 19 kHz 导频另做相位拟合，12 月 4 日 95.0 MHz 测得 18,999.8618 Hz，93.1 MHz 测得 18,999.0078 Hz，两台导频各自的偏差包含发射端和采样时钟误差。[频标检查日志](verification/rx-20261204/ppm-live.log) · [未通过校准的窄线](verification/rx-20261204/ppm-unidentified-line.json) · [导频拟合与逐秒波动](verification/rx-20261204/pilot-clock.json)

### 增益、功率校准与接口

95.0、104.3 MHz 在 librtlsdr 报告的 23 档增益上各升降一次，对 170 kHz 通带积分。升档的两端分别为 −51.84 → −33.94 dBFS 和 −51.86 → −33.19 dBFS。同一档升降两次的最大差分别为 0.98 和 2.54 dB。天线口输入电平未知，图中纵轴使用 dBFS。[增益扫描图](verification/rx-20261204/gain-sweep.png) · [逐档数据](verification/rx-upgrade-20261203/captures.json)

控制器用具有独立序列号的 Soapy 测试源注入幅度 1/8、偏移 +24 kHz 的载波，相当于 −18.06 dBFS。给定 −60 dBm 的测试参考，控制器测得 −41.9382 dB 偏移，设置页显示 −41.94 dB。另核验同一配置重开、改频后立即改回、停收中断和 AGC 状态。频率、增益双向插值与越界回退另有单元测试。现场使用真实 FC0013 确认能开始参考测量，并在改频后中断，保存点数仍为零。绝对 dBm 与灵敏度需要有已知输出电平的独立源。[控制器记录](verification/rx-20261204/controller/report.json) · [设置页实测](verification/1.1.0/settings-ui.json) · [校准模型回归](tests/test_stream_kernels.cpp) · [频率估计器测试](verification/rx-20261204/ppm-tests.log)

独立 Python 客户端通过 WebSocket 改频，通过 gRPC 读回结果、切换模式，再由 WebSocket 核对带宽。另测错误响应、重连、20 次并发读取、与 Hamlib 同时工作和服务退出。端口显式启用，地址为 IPv4 回环。在独立暂存目录复现了缺少 SoapyRTLSDR 时的 `Device::make() no match`。补齐同 ABI 的插件后，从该目录直接启动可在 95.0 MHz 锁定立体声，并通过相同的双协议测试。另用独立目录的桌面程序实际接收，WebSocket 调到 95.1 MHz 后由 gRPC 核对，再回到 95.0 MHz 并正常关闭窗口。工作区程序和独立目录主程序的 SHA-256 一致。[工作区真机接口记录](verification/rx-20261204/api-results.json) · [独立目录真机记录和程序指纹](verification/rx-20261204/staged-api-results.json) · [桌面程序双协议记录](verification/rx-20261204/desktop-api.json) · [客户端](verification/rx-20261204/check-api.py)

### SIMD 与复现

本机 Intel Core Ultra 9 290HX Plus，Windows x64 Release。取 95.0 MHz 实录的前 262,144 个复数样本或其功率序列，对同一输入交替运行标量和 AVX2 内核，每组做 9 次并取中位数。数值为内核速度，整机还包含采样、重采样、音频和显示开销。

| 内核 | 标量 / AVX2（ns/样本或频点） | 加速比 |
| --- | ---: | ---: |
| NCO 混频 | 2.968 / 0.442 | 6.72× |
| FM 鉴频 | 13.689 / 0.880 | 15.56× |
| 去加重及去直流 | 2.986 / 0.910 | 3.28× |
| 降噪局部中位数 | 179.879 / 21.934 | 8.20× |

四组 CTest 通过。核心 Catch2 共 275 个用例，268 个通过，7 个可选外部录音或 VST 插件用例跳过。可单独对任一录音比较均衡开关，例如在项目根目录运行以下命令。[测速结果](verification/rx-20261204/bench/results.csv) · [基准源码](verification/rx-20261204/bench/bench.cpp) · [Release 构建记录](verification/rx-20261204/final-build.log) · [CTest](verification/rx-20261204/final-ctest.log)

```powershell
python tools/receiver_ab.py build/bin/Release/sdrx_rx_replay.exe verification/rx-20261204/93100000-92870000-197.cu8 build/replay-931 --rate 2048000 --offset 230000
```

<a id="fc0013-usb"></a>

## SDRX 1.0.0 · RTL2832U / FC0013 USB 接收实测（2026-12-03）

本机 Windows x64 Release。原构建的 SoapySDR 0.8 模块列表为空，选择 RTL-SDR USB 时返回 `SoapySDR::Device::make() no match`。将 SoapyRTLSDR 0.3.4、librtlsdr 2.0.2 和 libusb 放入工作区的运行目录后，原 USB 驱动即可使用。以下数据来自当前接收棒、USB 端口和天线位置。安装包未重制。[初次启动日志](verification/fc0013-live-20261203/baseline/logs/sdrx.log) · [硬件启动日志](verification/fc0013-live-20261203/headless-usb/logs/sdrx.log)

从内置 FM 广播段 87.5–108 MHz 选频。软件调到 95.000 MHz，中心频率 94.770 MHz，WFM 通带 180 kHz，去加重 50 µs，界面总增益 19.1 dB。每秒读取一次立体声锁定、音频欠载和解调 DSP 负载。另按每档约 15 秒，用 RTL2832U 测试模式核对原始字节递增计数。

| 采样率（MSa/s） | 定频接收 | 立体声锁定次数 / 观察次数 | 音频欠载次数 | 解调 DSP 中位数 | USB 计数不连续次数 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1.024 | 60 秒 | 60 / 60 | 0 | 3.4% | 0 |
| 2.048 | 30 秒 | 30 / 30 | 0 | 4.1% | 0 |
| 2.400 | 30 秒 | 30 / 30 | 0 | 4.5% | 0 |
| 3.200 | 30 秒 | 0 / 30 | 9 | 6.0% | 7,434 |

四档的 SDRX 丢样计数均为 0。3.2 MSa/s 的独立 USB 测试在 15.005 秒内检测到至少 1,397,592 个缺失字节。递增计数每 256 字节回绕，统计的是缺失量下限。该档的 USB 缺口未体现在软件的丢样计数中。[USB 原始结果](verification/fc0013-live-20261203/usb-counter.json) · [2.048 MSa/s 指标](verification/fc0013-live-20261203/2048000/receiver.json) · [3.2 MSa/s 指标](verification/fc0013-live-20261203/3200000/receiver.json)

- 在 1.024 MSa/s 下，95.0 MHz 锁定立体声，切到 90.4 MHz 对照频点后连续 6 次观察均解锁，切到 89.6 MHz 后连续 6 次重新锁定。跨频点调谐期间累计出现 1 次音频欠载。停收重启及软件内 IQ 回放均恢复频谱和立体声锁定。95.0 MHz 的 60 秒内未得到有效 RDS 同步。[逐秒记录](verification/fc0013-live-20261203/1024000/receiver.json) · [广播段候选频点](verification/fc0013-live-20261203/fm-candidates.csv)
- 在重编译的桌面程序中点击录音及 IQ 录制按钮。音频文件为 48 kHz 双声道 PCM16，共 482,304 帧（10.048 秒）。IQ 文件为 2.048 MSa/s 的 Float32 I/Q，共 4,194,304 帧（2.048 秒）。两份文件写入丢帧均为 0。修正录音 JSON 固定声明浮点类型的问题后，已核对新录文件的 WAV 头与 JSON。用该 IQ 独立解调，19,000 Hz 导频峰比相邻基线高 37.85 dB。音频验证依据是录音样本及播放设备状态，测试时监听静音。[桌面频谱与瀑布](verification/fc0013-live-20261203/desktop/receiver-window-public.png) · [录音与 IQ 校验](verification/fc0013-live-20261203/desktop/verified-captures.json)

当时试听使用 2.048 MSa/s 和 95.0 MHz。[原始接收配置](verification/fc0013-live-20261203/listen-95MHz/config.toml)

## SDRX 0.5.0 历史验证环境

以下各节保留当时的测试结果。文中的 `build/` 路径记录各版构建时使用的位置。

验证环境：本机 Windows x64 Release，Qt 6.8.3 / MSVC 2022（Asia/Shanghai）。
对应 `build/bin/Release/sdrx.exe` 与同目录 `libliquid.dll`。未连接真实 SDR 硬件。

## 0.5.0 Release 验证（2026-11-21）

Windows 文件版本和产品版本均为 `0.5.0`。此次使用了本机的可选广播与语音后端、接收录音和示例 VST3。三组 CTest 全部通过，Catch2 通过 263 个用例。工作台离屏回归通过 28 项。

可见原生窗口通过 107 项桌面检查，保存 22 张截图。独立的工作台窗口通过 28 项检查，两份报告的意外应用错误均为 0。

| 功能 | 验证内容 |
| --- | --- |
| 调谐与地图 | 顶栏和采样中心使用窗口鼠标事件测试数位边缘、上下半格、进借位、滚轮及 A/B 的独立调谐。APRS 从 I/Q 回放解出后在地图点选，标注贴近边缘时换侧，绕到地球背面时隐藏。检查 2D 和 3D 的 MBTiles 南北瓦片、天空方位、GeoJSON 信标及 APT 轨道配准的几何位置与显示像素。 |
| 位置数据与外设 | ADS-B 汇总位置、呼号、航迹角与高度。APRS-IS 连接本机 TCP 对端，按呼号合并轨迹并显示 IGate。对云台验证方位与仰角计算、协议回报和停止指令，对 Contour 验证飞梭计数回绕，对 Shelly 验证本机协议查询和开关。 |
| 数字语音 | DMR、D-Star、dPMR、YSF 使用独立鉴频录音。P25 Phase 1 恢复 OP25 的 1011 Hz 测试音。P25 Phase 2 使用独立 H-DQPSK 基带、系统参数和单个明文时隙，从 SDRX 音频总线恢复 1031 Hz。NXDN48/96 在两种符号速率下从 MMDVM 校准帧恢复 1031 Hz。Angel61 WB 用四个独立编码的 770 Hz 参考帧和含频偏、截帧的回环检查。见 [测试素材及归属](tests/data/README.md)。 |
| 航空、无人机和数据接收 | 使用独立样本验证 ACARS、HFDL、VDL-2，VDL-2 收到两帧 AVLC。DJI Mavic Air 2 与 Mini 2 样本均解出 CRC 有效的身份报文，仅带有效机体定位的样本生成地图目标。另有寻呼、BPSK31、NAVTEX、ILS、WEFAX 和五种授时信号用例。 |
| 广播与电视 | 从 Bayern DAB 录音选出 PULS 音频，另从 ETI 示例恢复可听节目。DRM30、ATV 亮度和 DVB-S/S2/T/T2 在基带验证。电视窗口从节目片段播放视频，读取 SDT、EIT 和 HbbTV AIT。 |
| 发射、扫描与观测 | 模拟 Soapy 驱动验证 PTT 解锁、部分写入、键控中松开、超时与拔出。原始 UDP、带纠错的 Remote I/Q 在本机回环。扫描命中后检查新录制的 I/Q 样本与中心频率。氢线、太阳连续谱和 SID 检查积分结果，运行中的太阳观测 VFO 实际写入 CSV。 |

**实测范围。** 此次验证使用录音、校准波形和模拟驱动。实际射频输出、云台机械动作、LimeRFE 与 VISA 仪器联动仍待真机验证。DroneID 仅接收机体身份与有效位置。LoRa 已验证 SF7、125 kHz、4:5，AIS 发射基带覆盖单时隙 Type 8，ATV 覆盖亮度，HbbTV 覆盖宽带入口发现与手动打开。

## 较早的工作台基线（2026-11-20）

Windows Release 的三组 CTest 均通过。核心通过 231 个用例，控制器使用同一正式程序，离屏 QML 回归通过 7 步。记录见 `build/workbench-release-ctest.log`、`build/Testing/Temporary/LastTest.log` 和 `build/native-workbench-ui/ui-report.json`。

- 界面回放参考 I/Q 读到 `SDRX TEST`，在同一基带挂载 A/B 两路，卸载 A 后保留 B。发射工作台生成另一份 `.sdriq`，从普通文件入口回放并解出 `LOOP 73`。
- FreeDV 1600、700D、M17 经过合成射频回环。DSDcc 固定版本中的 DMR、D-Star、dPMR、YSF 鉴频录音经过 SDRX 的语音通路产生非零音频。该轮测试未包含 NXDN 校准帧。
- KiwiSDR 通过本机 WebSocket 测试调谐指令、采样率、换频确认以及有符号 I/Q 大小端。Remote I/Q 通过本机 UDP 检查发送端改频、FFT 标签和录制结束后的 WAV 标定。另有擦除元数据和多个数据分片的恢复测试。
- 模拟 rotctld、GS-232A/B 和 SPID 的 TCP 对端检查查询、分片回报、转向和停止指令。过境测试覆盖同一过境仅触发一次预设、固定标称频率的多普勒校正以及下次 AOS 重新捕获。
- 用固定的 DSC 普通呼叫测试字验证 100 Bd 直接 FSK 与 1200 Bd 调频音频 FSK。两种模式均从延迟副本恢复损坏字符，帧校验不符的测试报文被丢弃。本次未用实际海事接收录音验证。
- AX.25 误包率测试核对固定种子下高低信噪比及取消。界面在 15 dB、种子 73 下收齐 24 个编号包。
- 使用 Steinberg VST 3 SDK `v3.8.1_build_84` 自带的 ADelay 作为独立效果器。将 `SDRX_VST_ADELAY` 指向其 x64 Release `.vst3` 包，测试加载、参数枚举、双声道 1500 样本延迟及宿主旁路。C ABI 来源和许可保存在 `third_party/vst3-api`。
- 硬件射频输出、云台机械运动、外部 KiwiSDR 服务器和实际卫星过境仍需实测。

## 多 VFO 与 Hamlib（2026-11-20）

- 同一 Release 构建通过核心与控制器两组 CTest。覆盖动态 VFO 路由、SNR 静噪、开门录音、Morse 解码实例隔离、SDRangel 文件头 CRC、16/24 位样本归一化以及模拟 Soapy 设备跨频段增益记忆。结果见 `build/sdrx-delivery-ctest.log`。
- 常规桌面回归通过 107 项，产生 22 张截图。包含固定射频演示台移动、频率数位上下半格点击、录制、切源与频谱渲染。结果见 `build/sdrx-desktop-delivery/ui-report.json`。
- 官方 Hamlib 4.6.5 `rigctl` 通过 NET 模型对无头 SDRX 设置并读回 `100046000` Hz、USB、`2700` Hz 通带，结果见 `build/extension-hamlib-validation/verified.json`。外部 rigctld 客户端双向频率同步使用本地模拟电台测过。

本轮射频链路以演示流、虚拟设备和文件输出验证。各数字协议的空口解码、硬件射频输出、多设备时钟同步与实际卫星跟踪需要对应输入或设备验证。

## 固定演示台与逐位点击（2026-11-20）

- x64 Release 通过两组 CTest，其中核心套件有 210 个用例。覆盖七种演示场景的移频方向、跨带调谐、返回后的载波相位、带边参考载波筛选、自定义音频滤波响应及配置读回。控制器测试覆盖播放至文件末尾、重新播放和 CSV 收藏的整批校验。记录见 `build/rf-dial-final-ctest.log`。
- 完整界面回归通过 107 项检查，共 22 张截图。将采样中心从 100.000 调到 100.040 MHz 后，100.025 MHz 的峰从 +25 移到 −15 kHz。实际鼠标事件覆盖采样中心与 VFO A/B、跨位进借位、半格点击、细分滚轮和精确输入。另验证 AGC 预设、文件循环键及独立色阶到渲染器的传递。记录见 `build/rf-dial-final-20261120-121708/ui-report.json`。

## 接收带宽、滚轮调谐与总览（2026-11-19）

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Windows x64 Release 与 CTest | 207 个 Catch2 用例通过，控制器自检通过。检查两路 80% 带宽边界、8 MHz 总览、宽输入、平移与缩放保存重开 | `build/tuning-040-final-build.log`、`build/tuning-040-final-ctest.log` |
| QML 离屏回归 | 105 项通过，生成 21 张截图，意外应用错误 0 个。模拟鼠标滚轮调节采样中心的 MHz、kHz 和 Hz 数位，检查顶栏启停 B 及对应通带 | `build/tuning-040-ui/ui-report.json` |
| 总览坐标 | 演示源 240 kSa/s、总跨度 8 MHz 时，IQ 窗口占横轴的 3%，两侧标为“未采样”。截图中可见短波广播、业余通信和授时标签 | `build/tuning-040-ui/21-hf-overview.png` |

## 可调 FFT 重叠与信号工具（2026-11-19）

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Windows x64 Release | 205 个 Catch2 用例、63 个控制器用例通过 | `build/signal-tools-final-ctest.log`、`build/signal-tools-controller/report.json` |
| QML 离屏回归 | 103 项通过，20 张截图，意外应用错误 0 个 | `build/signal-tools-verified-ui/ui-report.json` |
| 主 FFT 帧间隔 | 240 kSa/s、32,768 点时，瀑布按样本时钟在默认 0% 时每秒更新 7.3242 行，在 87.5% 时每秒更新 58.5938 行 | 同上，32768 点实时测试 |
| 三个测量位置 | RAW 测出处理前后负频率陷波的差值超过 55 dB，1.5 kHz 测试音变化小于 0.1 dB。合成 WFM 在 MPX 测得 19 kHz 与 57 kHz 分量，48 kHz 音频测得 1.5 kHz 音调 | `tests/test_signal_tools.cpp`、`build/signal-tools-verified-ui/20-signal-tools-mpx.png` |
| 窄带测量与 SNR | 对 −7.33 Hz 合成载波的测量误差小于 0.04 Hz。12 个噪声实现的平均 SNR 与设定值相差小于 1 dB。QML 测试在关闭工具并选择另一 VFO 后继续写入原 VFO 的 CSV | `tests/test_signal_tools.cpp`、`build/signal-tools-verified-ui/recordings/` |
| 中频处理 | 对带有第二信号的 AM、FM 合成干扰，分别检查干扰分量衰减和目标分量幅度。另覆盖消隐脉宽、谱门降噪、非对称通带、镜像陷波、固定 RF 陷波和两路 VFO 的配置隔离 | `tests/test_signal_tools.cpp`、`tests/test_config.cpp`、QML 回归 |

## 0.4.0 插件、采样窗口与负载（2026-11-19）

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Windows x64 Release 与 CTest | 194 个 Catch2 用例通过，可执行文件的文件版本和产品版本均为 0.4.0 | `build/0.4.0-final-build.log`、`build/0.4.0-ctest.log` |
| 控制器 | 63 项通过，含 AOR 离线调谐、保存、重开和显式速率校准 | `build/0.4.0-controller/report.json` |
| QML 离屏回归 | 101 项通过，19 张截图。运行时将 `QT_QPA_FONTDIR` 指向 Windows Fonts 目录 | `build/0.4.0-ui-final/ui-report.json` |
| 模拟 AOR DLL | 接入 1.125、2.4 和 3 MSa/s 的首选速率，三组均通过 | `build/0.4.0-aor-check/rate-*.log` |

完整 QML 窗口用 AOR 默认速率启动并正常关闭后，保存的主路频偏、带宽和视图偏移仍为 500,000 Hz、1,500,000 Hz 和 500,000 Hz。在当次采用 90% 带宽上限的构建中，模拟设备报告 1.125 MSa/s 后三项分别收窄至 56,249 Hz、1,012,500 Hz 和 492,187.5 Hz。3 MSa/s 时三项原值均落在采样窗口内，VFO B 保持启用。真机联调仍需 AOR 设备与厂商 DLL。

插件回归使用随附的 Demo AGC 和单独的测试增益插件，检查内置 AGC 运行时第三方插件仍处理混音，以及旁路后恢复 Demo AGC 的增益状态。4,194,304 点 FFT 的一次演示采样中，解调与频谱线程的忙时占比分别为 0.4% 和 20.6%。

## 最大 FFT、录制、频率管理与设备协商（2026-11-19）

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Windows x64 Release 与 CTest | 通过，含 186 个 Catch2 用例 | `build/release-feature-validation.log`、`build/Testing/Temporary/LastTest.log` |
| 控制器回归 | 62 项通过 | `build/receiver-feature-controller-20261119/report.json` |
| 可见窗口回归 | 100 项通过，19 张截图 | `build/receiver-feature-verified-20261119094135/ui-report.json` |

240 kSa/s 的演示源实际呈现了 4,194,304 点频谱。界面用例检查约 17.7 秒后收到的帧、实时峰值和 8 倍缩放，同时覆盖主题、强调色、默认频段与频率管理器。定时 IQ 回归检查 WAV 中约一秒的有效样本，并确认自动停止后接收继续。

SpyServer 回归检查离线关闭并重开后带宽和偏移保留，以及 2.4 MSa/s 协商后的通带边界。RFSPACE 回归覆盖 24 位边界、自动切换 16 位和拒绝超限回报。RTL-TCP 回归检查负增益的实际命令字节。FUNcube、AOR 与真实网络设备的接收，以及 CAT 串口联调仍需要对应设备或虚拟串口。

## 信号源与频谱设置（2026-11-19）

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Windows x64 Release 构建 | 通过 | `build/source-display-delivery-build.log` |
| Catch2 核心测试 | 179 个用例通过 | `build/Testing/Temporary/LastTest.log` |
| 控制器自检 | 58 组通过 | `build/source-display-controller-delivery/report.json` |
| 原生 Windows GUI | 95 项通过，17 张截图，1,332 呈现帧，意外应用错误 0 | `build/source-display-delivery/ui-report.json` |

- GUI 检查 14 个信号源入口、各设备面板和网络源手动连接。接入模拟 Airspy 后刷新设备列表，验证采样率与抽取、线性和灵敏度预设的实际前端增益级、SpyVerter 校准及切源后的设置恢复。
- SpyServer 回环覆盖分段握手、IQ 解码、协商采样率、共享中心变化及取消。RFSPACE 回环覆盖 16/24 位、衰减、40 位频率、正负变频器偏移、采样块的中心频率标记及 UDP 序号回绕与丢包。
- GUI 验证 AOR 与 RFSPACE 分别保存变频器偏移和中心频率。旧配置加载时默认频移为 0 Hz。真实 AOR 接收仍需兼容的厂商 DLL 和硬件联调。
- GUI 应用 131072 点 FFT、独立频谱和瀑布色表，并验证纯频谱、纯瀑布两种视图的点击调谐，以及组合视图的峰值标记和时间线。点击回归同时断言鼠标按下和释放均到达绘图区。

截图位于 `build/source-display-delivery/`。`14-rfspace.png` 展示 RFSPACE 连接配置，`15-airspy.png` 展示模拟 Airspy Mini 面板，两张对应的显示截图是 `16-display-settings.png` 和 `17-display-preview.png`。本轮验证采用独立测试配置、模拟接收机和本机协议服务。

## 设备面板与音频路由（2026-11-18）

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Windows x64 Release 构建 | 通过 | `build/hardware-release-build.log` |
| Catch2 核心测试 | 178 个用例通过 | `build/Testing/Temporary/LastTest.log` |
| 控制器自检 | 56 组通过 | `build/hardware-controller-report.json` |
| 原生 Windows GUI | 84 项通过、13 张截图、2039 呈现帧、意外应用错误 0 | `build/hardware-ui-delivery/ui-report.json` |

- 启动本机 SDR++ 1.3.2 Windows 包核对源模块。设备面板对照 SDR++ 的 RTL-SDR、Airspy、Airspy HF+、HackRF 源码及本机 SDR# 的反编译前端控制面板。
- 三种模拟硬件覆盖分步速率和多级前端、R820T 的直接采样与偏移调谐限制，以及固定速率的 HF 接收机。测试了实际值读回、驱动拒绝时的恢复、配置重启、切换设备时清理旧选项、接收中锁定采样模式和采样率。
- 原生窗口验证天线、带宽与分级增益的能力绑定。第 13 张截图展示请求 500 kHz 和驱动读回 480 kHz，也验证了总增益滑杆随驱动范围更新。
- 原生界面枚举并选择了本机的 Windows 播放端点，验证默认输出、监听路由与录音路由。两路合成 AM 电台验证 A/B 分录与混音插件，过幅和 NaN 样本验证单路输出限幅和清理。
- RTL-TCP 回环检查正增益，以及 E4000 的 −1.0 dB 和 FC0012 的 −9.9 dB 所对应的有符号线上值。
- 模拟工厂仅在控制器自检和 GUI 回归中注册。真实设备能力、USB 驱动、连续接收吞吐和各硬件选项仍待真机验证。

## 2026-11-18：IQ 录制来源状态、字体与频谱填充

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Release 构建 | 通过 | `build/iq-ui-delivery-build.log` |
| Catch2 核心测试 | 176 个用例通过 | `build/Testing/Temporary/LastTest.log` |
| 控制器自检 | 53 组通过 | `build/iq-metadata-controller-report.json` |
| 原生 Windows GUI 工作流 | 80 项通过、12 张截图、2066 呈现帧、意外错误 0 | `build/iq-font-spectrum-delivery/ui-report.json` |

- 从引擎写出四种 IQ 处理组合，比较文件内实际 I/Q 样本和参考结果；覆盖每卷 JSON / WAV 记录、关闭 JSON、旧块未知状态、未知扩展、RF64 与录制期间的开关保护。
- 把已处理的 −6 kHz IQ 载入，测得默认回放仍为 −6 kHz；只在手动反转时变为 +6 kHz。换文件后恢复按原样回放，实时输入设置不被改写。
- 在 1080 × 720、130% 界面缩放下选择 Georgia，检查预览、主界面字体绑定、数值等宽不变和自动保存；验证不可用字体回退。
- 验证频谱工具栏、设置与渲染状态同步且瀑布色表不变。补测 10 dB 显示跨度保存和高／低电平范围的双限原子复位。
- RTL-TCP 回归使用本机模拟服务，验证分段首包、IQ 字节转换、频率/采样率/增益/PPM 命令、超时、断开和实际频谱。未测真实 SDR 或远端服务。

主要截图：`01-main.png`（彩色频谱）、`11-spectrum-single-color.png`（单色对照）、`08-settings-scaled.png`（字体与缩放）、`12-iq-processing-playback.png`（回放状态），位于 `build/iq-font-spectrum-delivery/`。

## 2026-11-17：接收控制、跨度与录音类型更新

本轮 Release 已重新构建，记录为 `build/receiver-update-build.log`。

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Catch2 核心测试 | 173 个用例通过 | `build/Testing/Temporary/LastTest.log` |
| 控制器自检 | 48 组通过 | `build/receiver-update-controller/report.json` |
| 原生 Windows GUI 工作流 | 69 项全部通过，8 张截图，1916 呈现帧，意外错误 0 | `build/receiver-update-ui-final/ui-report.json` |

新增验证覆盖：音频 WAV 内嵌类型与旧 JSON 拒绝误载、无标记第三方 IQ 兼容、设置通知与去加重控件联动、
2.4 MSa/s 下的 2 MHz 带宽、RAW 独立 I/Q、CW 音调、AM 同步与短时持锁、IQ 校正/反转的一致性、
硬件选项能力发现与读回、录音期间参数保护。硬件测试使用模拟驱动，未进行真实 SDR 接收验证。

原生窗口已目视检查彩色频谱填充、中文、窄窗口和放大字体设置页。
另增加 240 kSa/s → 30.72 MSa/s → 240 kSa/s 的界面检查，修复输入框范围改变时跨度数字未同步的问题，
同时检查主、副接收器带宽显示。隐藏窗口与 offscreen 运行不能作为原生 GPU 外观的验证依据；以上结果以原生窗口最终运行记录为准。

## 此前自动检查（历史记录）

| 检查 | 结果 | 记录 |
| --- | --- | --- |
| Release 配置与构建 | 通过 | `build/review3-configure.log`、`build/review3-build-delivery.log` |
| Catch2 核心测试 | 148 个用例，2,640,172 个断言通过 | `build/Testing/Temporary/LastTest.log` |
| 控制器自检 | 44 组通过 | `build/review3-controller/report.json` |
| 强制真实 liquid-dsp 后端 | 1 个用例、11 个断言通过 | `build/review3-liquid.log` |
| Soapy / liquid 同时关闭的独立构建 | 构建及两个 CTest 目标通过 | `build/review3-fallback-build.log`、`build/review3-fallback-ctest.log` |
| GUI 完整工作流 | 58 项全部通过，八张截图，32.582 秒 / 1886 呈现帧，意外错误 0 | `build/review3-ui-delivery/ui-report.json` |

GUI 检查运行实际可见 Qt/QML 窗口，在 1440×900 与 1080×720 逻辑尺寸、150% DPI 下检查。
使用 QML 对象调用界面动作并验证状态，不是从 Windows 外部注入鼠标键盘的黑盒测试。
新增 130% 界面字号缩放的设置页检查，以及频段表按钮/文件对话框处理器的导入、导出和清空流程。
文件选择由测试设置 selectedFile 后调用 accepted 处理器，未用外部鼠标键盘操作原生文件选择器。
初次失败暴露了旧单声道断言和 Repeater 视觉对象查找问题，
修复后重新运行全部流程；最终日志没有 QML 警告。截图目视复核主屏、小窗口和缩放设置页。

## 本次新增的回归覆盖

- SoapyRemote 裸地址、TCP URI、IPv6、主机名/端口边界、注入拒绝，以及 UI 生成枚举参数的实际路径。
- IQ 录制期间 PPM 的界面/引擎保护；起录与 PPM 竞争，无论谁先获得锁，JSON 与实际设置一致。
- WFM 19 kHz 导频锁定、左右分离、±2 Hz 频偏、无导频回退、分块连续、50/75 µs 与模式切换；整条引擎双声道录音。
- RDS CRC/组同步、PS/RT 文本、字符集、失步恢复、时钟偏差与从合成 FM IQ 开始的端到端链。
- 消隐保留正常信号、notch 保留邻频、STFT 重建/降噪效果/立体声一致性。
- 两个真实电台的独立 VFO、音量与通带限制；不同抽取链输出帧数保持完整。
- RAW 四种类型、偏移/对齐/浮点错误、循环取消；SigMF 中心/采样时间连续性、格式/扩展与数据边界。
- 分卷内容连续、每卷头、JSON 完成状态/跨卷请求快照、WAV/JSON 重名保护；立体声音频没有 IQ 元数据块。
- 频段 JSON/XML 导入、事务保护、边界与保存后重载；AM/FM/CW 候选和白噪声/未知信号回退。
- 设置字段往返/极值/未知字段保护；RAW/SigMF 类型和中心标定在切到演示后保存、重启恢复。
- GUI 实际顶部频率/模式/带宽、设置分类/缩放、DSP 开关、第二 VFO 到达引擎、RAW 导入。
- GUI 频段表 XML 导入、六项字段映射、JSON 导出、空表按钮状态与清空后的磁盘持久化。

首轮检查继续保留：

- 3.2 / 20 / 30.72 MSa/s 重采样的系数空间、通带、多个混叠频率、逐块精确输出数量。
- 实数和复数 AVX2 点积与标量结果对照、非对齐输入/尾部、非对称 FIR 系数顺序。
- liquid-dsp 1.8.3 DLL 实际加载、FM 音调恢复、分块/复位与自写 FM 对照；关闭构建选项的回退。
- 降低采样率及加载低采样率 WAV 时，保持合理缩放并限制平移范围。
- 使用受控阻塞源重现 IQ 起录边界、起录等待中停止；录制中 seek 不触碰源或关闭句柄。
- RF64/ds64 头、扩展长度表、畸形/截断块、约 4 GiB 边界与超过 4 GiB 的稀疏文件末端定位。
- Soapy 模拟工厂的离散/连续/步进采样率、实际增益/PPM/AGC 读回、无相应控制设备、远程选择参数透传。
- 控制器模拟硬件请求 30,720,000 Sa/s、读回 30,719,984 Sa/s 后重建/保存/重开；设备切换时处理旧 AGC/PPM。
- 收藏扫描越界跳过、频段扫描步进/回绕/范围校验、保持/释放时限，以及 IQ 录制与扫描互斥。
- GUI 扫描对话框、显示/设备页、实际可编辑采样率控件提交 `30.72 MSa/s`、远程输入入口。
- 收藏带宽与 100 MSa/s 配置上限的一致性和保存往返。

模拟设备只用于测试。控制器测试工厂仅在 `--self-test` 的测试调用中注册；普通 GUI 不注册测试设备。
已有七种解调、FFT 参考、WAV、插件、配置保护、录制声音独立于监听静音等检查继续通过。

## 重采样基准

复现命令：`build/bin/Release/sdrx_tests.exe "[resampler-benchmark]"`。
本机一次独立 Release/AVX2 观测如下，原系数空间由修改前的公式计算：

| 输入→48 kSa/s | 原系数字节 | 新系数字节 | 冷配置 ms | 缓存配置 ms | 处理 100 ms 输入的耗时 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 3.2 MSa/s | 26,244,100 | 207,148 | 0.3654 | 0.0024 | 0.9575 |
| 20 MSa/s | 134,344,700 | 215,592 | 0.3461 | 0.0033 | 5.0120 |
| 30.72 MSa/s | 134,344,700 | 199,240 | 0.3214 | 0.0039 | 7.1812 |

原始输出：`build/review-resampler-benchmark.log`。这是单独重采样器数据，不代表完整 DSP 或硬件接收吞吐。

## 界面与录制证据

最终截图和实际录制位于 `build/review3-ui-delivery/`：

1. `01-main.png`：接收页与主频谱。
2. `02-narrow.png`：1080×720 小窗口。
3. `03-zoom-peak.png`：显示页、8 倍缩放与峰值保持。
4. `04-wav-playback.png`：文件回放。
5. `05-wfm.png`：WFM 演示。
6. `06-hardware.png`：设备页、30.72 MSa/s 自定义输入及未连接状态。
7. `07-final.png`：恢复后的主界面。
8. `08-settings-scaled.png`：1080×720 窗口、130% 界面字号的设置页和频段表入口。

GUI 检查同时验证生成录制的 RIFF/chunk 边界、格式、帧数、非零样本和非有限数，
并重新载入 IQ 检查中心频率元数据与持续频谱输出。

## 验证边界

- RTL2832U / FC0013 的 USB、WFM 广播和本地控制服务已经过真机验证。其它设备族和 SoapyRemote 服务器仍依赖各自的驱动与硬件验证。
- 100 MSa/s 是配置上限，实时吞吐受带宽、FFT、CPU 和磁盘影响。RF64 已验证超过 4 GiB 的稀疏文件及长度边界，连续写入 4 GiB 的长时吞吐尚待测试。
- 短波 AM 实播节目、自然反射的绝对时延、经校准仪器测得的灵敏度和绝对 PPM 仍缺现场参考。RDS 和信号类型建议保持实验标记。实播与受控回放数据见[FC0013 对照实验](#fc0013-ab)。
- 同一接收窗口的 VFO 共享采样范围，硬件发出的调谐时间戳取决于驱动。WebSocket 和 gRPC 提供本机接收机控制。SoapyRemote 与 SDR++ 服务器使用各自的协议。

操作说明见[中文使用手册](README.zh-CN.md)，对外部评价的逐项结论见 [REVIEW.md](REVIEW.md)。
