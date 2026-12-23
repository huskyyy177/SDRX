# SDRX 2.0.0 验证记录

2026-12-23，Windows x64 Release，Visual Studio 2022、Qt 6.8.3、FFTW3f。以下数据来自本机短测。计时随硬件、系统负载、驱动和输入变化。公开记录只保存测试参数和汇总，不包含射频录音、设备序列号或原始日志。

## RTL2832U / FC0013 接收

随包程序和驱动从独立安装目录运行，使用隔离配置。WFM 拨盘 95 MHz，硬件中心 94.770 MHz，数字偏移 +230 kHz，带宽 180 kHz，静音，关闭 Bias-T、硬件 AGC 和数字 AGC。本次复测只做接收。

| 检查 | 结果 |
| --- | --- |
| [设备和首块](verification/2.0.0/rtl-io.json) | SoapySDR 0.8、rtlsdr、FC0013。驱动返回 23 个 TUNER 档位，范围 −9.9 至 19.7 dB。TUNER 读回 19.1 dB，总增益 29.0 dB。两个值相差最低档的偏移。 |
| [格式、共享内存与扫描](verification/2.0.0/rtl-formats.json) | 约 6.6 秒，2.048 MSa/s。WAV 和 SigMF 各测 Float32、Int16、UInt8。每份 917,504 或 1,044,480 对 IQ，回读首次 RF 事件、样本序号、增益和数据长度。共享内存读者可见连续会话。262,144 点使用 GPU 后可切回 CPU。扫描跳过 95 MHz 排除项，4 路窄带 VFO 进入信道化。 |
| [CPU 4M 与本机回环](verification/2.0.0/rtl-io.json) | 约 10.6 秒，含文件回放。1.024 MSa/s，2 个 4,194,304 点窗口，0.24414 帧/秒。gRPC 读取 32,768 对 IQ 和 1,536 帧 48 kHz 音频，均有源位置。UDP 24 包共 4,608 帧，rtl_tcp 读取 16,384 字节。 |
| 预录、写入与回放 | 含预录的 SigMF 共 3,670,016 对 IQ。文件回放取得的 4,096 对与文件中第 405,504 对起的数据逐字节一致，回放音频有信号。控制等待峰值 16.56 ms，队列峰值 1,015,808 字节，预录追赶 4.57 ms。 |
| 连续性 | 两轮设备溢出、接收丢样、频谱队列丢样、混音丢帧和跳窗计数均为 0。第二轮写盘丢弃为 0。计数只能反映可检测的损失，不能排除设备内部静默丢失。 |

初次验收发现 Soapy 总增益范围错误地过滤了 TUNER 的负值。原驱动也会在转换为十分之一 dB 前截断小数。改为从 librtlsdr 获取当前设备的原始增益表，选择最近的离散值并检查驱动写入结果。表中数据来自修正后的两轮复测。没有扫全频段、长时间接收、发射或测量绝对灵敏度。

## 自动化验证

| 运行环境 | 结果 | 说明 |
| --- | --- | --- |
| Windows 完整部署 | 8/8 | 核心 364 例、2,900,746 个断言通过，无跳过。另含控制器、部署清单、工作台、分析页、设置、D3D11 瀑布、异常 DLL。使用本地独立录音和 VST3 样本。 |
| 便携运行库的隔离副本 | 364/364 | 将测试程序临时放入独立副本，限制系统搜索路径，使用随包解码器和精简的辅助进程依赖。测试程序未打入发行包。 |
| Windows 最小构建 | 7/7 | 关闭 Soapy、liquid 和 Qt 部署，使用开发套件的 Qt。核心 330 例通过、19 例因缺可选组件或素材跳过。缺失可选组件时的降级不等于完整部署通过。 |
| Windows 纯 CPU 命令行 | 3/3 | 演示、IQ WAV 和非法 FFT 长度。 |
| Python | 8/8 | 载波校准、Y 因子、非法输入、单级增益与故障还原。 |
| [插件进程故障](verification/2.0.0/worker.json) | 通过 | 演示源启动 5 个独立进程。结束其中一个测试解调器进程，另外 4 个仍在运行，内置解调得到 179.8 Hz 主音，频谱继续更新 77 帧。 |
| 包内容 | 通过 | 主程序与产品版本均为 2.0.0。安装清单、同版可选依赖恢复、SDK 的 burst_statistics、dtmf_monitor 和 envelope_demod 独立编译通过。 |

完整部署的必需样本缺失会报错。第三方录音、个人接收数据和 VST3 测试件不进仓库，按[数据说明](tests/data/README.md)单独准备。CI 的完整组要求公开样本和发行依赖，本机另启用私有样本要求。每次的异步路径断言次数可能随块数变化。

## 一致输入下的性能

[短窗计时](verification/2.0.0/fft.csv)包含计划、FFT、窗口与完整频谱路径。[冷启动与切换](verification/2.0.0/startup.csv)每种长度在新进程中先记录一次启动，再测 101 次切换。单次启动没有可推断的尾部分布。8K、16K 加窗加独立输出的中位分别是 0.0255 和 0.0544 ms，原位为 0.0264 和 0.0568 ms。24,000 个 WFM 样本的单声道与立体声中位分别为 1.567 和 1.969 ms。

[接收机矩阵](verification/2.0.0/receiver-matrix.json)在 D3D11 窗口回放同一 2.048 MSa/s 合成 IQ，使用静音监听。每组约 2.5 秒，大窗组合约 5.3 秒。下表是各接收机的窗满至呈现 P99 与进程峰值私有内存。采集一个完整 FFT 窗所需的时间另计。

| 窗口 × 每窗 VFO | FFT | 呈现 P99（ms） | 私有内存（MiB） |
| --- | ---: | ---: | ---: |
| 1 × 1 | 131072 | 4.965 | 451.8 |
| 1 × 16 | 131072 | 4.298 | 468.5 |
| 2 × 16 | 131072 | 4.062–4.089 | 784.5 |
| 4 × 16 | 131072 | 4.576–14.018 | 1435.2 |
| 1 × 16、10,000 条标注、缩放与导出 | 4194304 | 50.013 | 672.9 |

最后一行只有两帧，50.013 ms 是此次较大观测值。5 ms 界面计时器的最长间隔 41.018 ms，选中目标正确，导出成功。262,144 点、1 窗 4 路的 1/2/4/8 CPU 线程与 GPU 对照中，呈现 P99 分别为 9.282、5.248、4.603、5.701、5.410 ms。15 组均无报告的 IQ、FFT、混音丢失、跳窗或监听欠载。这是短时对照，不能据此断定固定线程数适合所有机器。

## 受控音质与仪器边界

[同一 IQ 的音质对照](verification/2.0.0/audio.json)使用 480 kSa/s、180 kHz 通带、75 kHz 频偏、50 µs 去加重、固定电平和关闭 AGC。每例 2.2 秒，音频分析去除前 0.5 秒。正常输入旁路时，左右 SINAD 为 36.61、34.56 dB，分离度为 36.63、34.57 dB。完整报告包含导频残留、电平和静音帧。

| 场景 | 旁路 RDS 组数 | 多径补偿 RDS 组数 | 观察 |
| --- | ---: | ---: | --- |
| 正常、回波、邻台、切换 | 各 24/24 | 各 24/24 | 首组 102.4 ms。静噪、陷波、降噪切换无整段 10 ms 静音。 |
| 弱信号 | 19/24 | 18/24 | 分离度也降低，补偿保留手动选择。 |

组数由 RDS 校验通过计数和预期首个 PI 判断。回波场景下左声道分离度从 10.9 提高到 28.7 dB，右声道从 9.2 提高到 26.3 dB。这些是合成基准，不代表天线现场的绝对性能。

IQ 触发用 10 kSa/s 合成流核对 7,000 对样本、绝对触发序号 104,500 与文件偏移 2,000。双通道分路、独立声卡漂移、磁盘故障、PTT、校准源和仪器控制采用模拟或故障注入。未对两台独立物理声卡、相干多输入硬件、校准噪声源、射频发射或第三方服务器逐一实测。

## 复验

按 [构建说明](README.md#build-and-test) 配置。下面前半段使用本机开发环境和合成输入。末两条需要接好 FC0013，关闭其他占用程序。Python 依赖包括 NumPy、websockets、grpcio 和 grpcio-tools。测试目录和报告名请选择新路径。

```powershell
cmake --build --preset release --target sdrx_tests sdrx_spectrum_bench sdrx_rx_replay
ctest --preset release --output-on-failure
python -m unittest discover -s tests -p "test_*.py"
$bin = "build/bin/Release"
& "$bin/sdrx_spectrum_bench.exe" --small
& "$bin/sdrx_spectrum_bench.exe" --startup 8192
python tools/receiver_matrix.py "$bin/sdrx.exe" build/windows.json --case all
python tools/audio_scenarios.py "$bin/sdrx_rx_replay.exe" build/audio.json
python tools/noise_figure.py tools/noise_example.json build/noise.json
$exe = "out/SDRX-2.0.0-x64-portable/sdrx.exe"
python tools/verify_iq_formats.py $exe build/formats.json --require-timeline
python tools/verify_receiver_io.py $exe build/receiver-check --usb --large-fft --cpu-fft --require-origin
```
