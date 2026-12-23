# SDRX 2.0.0 审计处理记录

本页沿用原审计的 A1–D8 编号，记录每个风险的处理、回归入口与验证边界。实际测量与复验命令见 [VALIDATION.md](VALIDATION.md)。接收棒只做短时静音接收。时间跨度大、容易损伤设备或需要额外硬件的路径采用确定性模拟、故障注入或录音回放。

## P0 · 采样边界、授权和录制

| 编号 | 当前行为 | 验收要点 |
| --- | --- | --- |
| A1 | [引擎](src/core/ReceiverEngine.cpp)按块传递样本索引、时钟、射频版本、配置和缺口。射频变化淘汰旧块并重置相关状态，单路变化独立生效。 | [堵塞解调、重调和缺口](tests/test_engine.cpp)淘汰 11,520 对旧 IQ。已知缺口 111 对，未知缺口单独标识，旧峰没有进入新记录。只改 B 时 A 的录制连续。另测[抽取前时间跳变](tests/test_soapy.cpp)。 |
| A2 | [远程 IQ](src/radio/RemoteFrames.cpp)区分修复分片、丢整帧、重启和本地排队丢样，第一块有效数据携带缺口。 | [乱序、迟到、重启和回绕](tests/test_radio_input.cpp)覆盖 65532 到 0 之间丢三帧，正确计入 48,006 对 IQ。参数变化时保留不确定性。协议无独立启动标识，重启判据依赖有效的较新发送时间与序号。 |
| A3 | [事件表](src/core/RecordingTimeline.cpp)按文件样本位置写入 WAV/RF64 的 sdre 块及 JSON、SigMF annotations，保留源位置和已知、未知丢样信息。 | [预录、分卷、写入拒绝和旧格式](tests/test_recording_features.cpp)逐段回读。输入损失与写盘丢弃分开，旧文件缺失的时间或位置不做推断。 |
| A4 | [远程 PTT](src/app/AppControllerRadio.cpp)绑定信道、参数、输入文件或默认麦克风。授权 30 秒内只可用一次，编辑、换源、失焦或过期撤销。 | [控制器及 QML](src/app/SmokeTest.cpp)覆盖编辑、同大小文件替换、超时、重复启动和释放。失效授权的模拟设备打开、写入均为零。 |
| A5 | [日历](src/app/AppControllerRecording.cpp)分别保存每日和一次性 UTC 的来源、频率、窗口、状态，保留最近 32 条记录。 | 同时到点优先 UTC，已在执行的录制优先。忙碌、跨日、重启和唤醒后只在剩余时段内恢复。验证剩余 120 秒、等待有效 IQ、让位于手动录制并恢复调谐。 |

## P1 · 调谐、显示和操作一致性

| 编号 | 当前行为 | 验收要点 |
| --- | --- | --- |
| B1 | [Soapy](src/core/SoapySource.cpp)先验证实际 LO、增益、分级增益、AGC、PPM 和目标通带，失败回滚，无法核实则停收关闭。 | [模拟驱动](src/app/SelfTestSoapy.h)覆盖 15 个读回故障、1 个实际中心不合格、1 个回滚失败，支持重新打开已验证的配置。 |
| B2 | [文件提示](src/app/AppControllerFileSource.cpp)区分手动标定与实录中心，配置迁移警告单独显示。 | 无中心 SigMF 切换、修改、重开和拒绝无效文件。未来版本和损坏 TOML 在析构后仍保留原内容。 |
| B3 | [频率输入](qml/components/FrequencyDialog.qml)预览 Hz。频率无单位时小于 10000 按 MHz，其余按 Hz。步进无单位时始终用 Hz。 | 95,5 被拒绝，95,500,000 正常。步进 1000、1e3、1 kHz 等价。无效值不改变频率或扫描范围。 |
| B4 | [调谐限制](src/core/TuningLimits.h)统一判断拨盘和 IF 中心，隐藏的 RTTY 参数不影响其他模式。 | 240 kSa/s 下 USB、LSB 分别在边缘测试 3 kHz 带宽、100 Hz 偏差。最终误差绝对值均小于 10 Hz。 |
| B5 | [突发捕获](src/core/BurstCapture.cpp)独立短窗检测，保留最多 125 毫秒或 4,194,304 对 IQ。有效观测消失约 1.3 秒后释放，单段上限 60 秒。 | 4M 主窗下捕获 50 毫秒 AM。首样本 855,040，起始 972,800，触发窗 976,896。模拟单调时钟验证无后继帧仍停止。启动学习期约 0.5 秒，极短或过弱的信号仍可能漏检。 |
| B6 | [瀑布时间](src/ui/WaterfallTimeline.h)随实际纹理行写入。重复行时间相同，跨未知缺口不计算。合并行使用最强轨迹的代表窗，不能精确定位每个频点的到达时刻。 | D3D11 实际绘制 122 行间隔对应 4096.000 毫秒。另测 250 毫秒脉冲、变速、合帧、回绕及历史峰 −2 kHz 与实时峰 +15 kHz。 |
| B7 | [信号工具](qml/components/SignalTools.qml)把编辑绑定到 VFO 和行版本，分开显示测量源和调峰目标。 | A、B 切换、复用已删除的编号、独立分析输入、录音路由和 QML 操作。旧选择不能改写另一通道的陷波。 |
| B8 | [地图](qml/components/StationMap.qml)按 observer 标识固定距离和方位的原点。 | 两个 TDOA 候选、零解、图层隐藏及跨日期变更线。该测试目标距站 111 km，方位 90.0°。 |

## P1 · 实时性、解码完整性与资源上限

| 编号 | 原风险与处理 | 验证依据 |
| --- | --- | --- |
| C1 | [接收引擎](src/core/ReceiverEngine.cpp)缩短源控制锁范围，录制使用有界队列，8/16 位转换在写盘线程完成。独立统计控制等待、写入高水位和预录追赶。写失败封口到最后完整帧。 | [慢盘、拒写、回绕与预录](tests/test_recording_features.cpp)，[取消阻塞读](tests/test_engine.cpp)，[实机读数](verification/2.0.0/rtl-io.json)。未实际填满用户磁盘。 |
| C2 | Windows 为每个原生插件和 VST3 效果隔离工作进程。观察类回调异步接收，实时路径使用预算并记录耗时、超时与旁路。异常只移除受影响的处理。 | [3、20、150、800 ms 慢插件、异常和退出](tests/test_plugin.cpp)，[ADelay 立体声与自动化](tests/test_vst.cpp)。进程隔离不限制插件的用户权限。 |
| C3 | [外部流](src/radio/ExternalStream.h)区分正常 EOF、取消和故障。正常结束送完队列、关闭写端、收取最后的报文和传输包。FT8 无需追加虚拟样本。取消时后台回收。 | [末行无换行、TS 尾包、FT8 和 100 次取消](tests/test_workbench.cpp)，[尾包子进程](tests/decoder_tail.cpp)。 |
| C4 | [语音和文件缓冲](src/radio/ReceiverBuffers.h)按帧限制排队，48 kHz 语音保留至多 250 ms，过期整帧丢弃并计数。观测结果与 TS 写入按序后台执行。 | [超量 PCM、阻塞写入、前缀保留和拒绝覆盖](tests/test_workbench.cpp)。文件错误与接收器状态分开。 |
| C5 | [监听缓冲](src/audio/MonitorBuffer.h)根据各设备水位小幅补偿时钟偏差，校正限幅 ±500 ppm。录音与分析沿用输入时基。 | [两个独立端点的加速时钟](tests/test_engine.cpp)模拟正负漂移、调度停顿与重新填充。未连接两块独立物理声卡。 |
| C6 | [功率窗](src/dsp/PowerWindow.h)按连续样本先稳定 0.5 秒，再累计 2 秒线性功率、方差与过载。[校准档案](src/config/PowerCalibration.h)区分通道、增益、条件、日期和不确定度。失配时回退相对读数。 | [已知多频、多增益、过载和缺口](tests/test_stream_kernels.cpp)。合成参考不能给出这根接收棒的绝对 dBm 精度。 |
| C7 | [样本事件](src/core/SampleEvents.h)区分采集时间、设备相对时间及解码完成时间。FT8、APT 等回放保留文件时基。集群跟随按序领取授权，队列越界报告丢弃数。 | [工作台授时与事件队列](tests/test_workbench.cpp)，[录制时间线回读](tests/test_recording_features.cpp)。没有 UTC 的输入不编造 UTC。 |

## P2 · 性能与可维护性

| 编号 | 实现选择 | 验证依据 |
| --- | --- | --- |
| D1 | [FFTW](src/dsp/Fft.cpp)使用对齐缓冲和独立输出的小变换，保留低开销计划。主频谱、信道及实数变换统一使用 FFTW3f。 | [原位与独立输出](verification/2.0.0/fft.csv)、[冷启动与切换](verification/2.0.0/startup.csv)、[黄金谱](tests/test_golden.cpp)、[重建误差](tests/test_conditioner.cpp)。并非每一档都更快。 |
| D2 | FFT 线程预算由进程中的活动接收机共享。避免每个窗口独占所有核心。大窗可选 cuFFT，故障回退 CPU。 | [单进程 1、2、4 窗 × 每窗 1、4、16 路及线程对照](verification/2.0.0/receiver-matrix.json)，[计划释放](tests/test_fft.cpp)。 |
| D3 | [WFM 单声道](src/dsp/WfmStereoDecoder.cpp)保留导频指示，淡出后省去差声道工作。切回时对齐时延并淡入。[重采样](src/dsp/Resampler.cpp)锁外建表后复查。 | [立体声](tests/test_stereo.cpp)、[RDS](tests/test_rds_groups.cpp)、[同一输入音质对照](verification/2.0.0/audio.json)。运行中启用降噪的起始空块也已修复。 |
| D4 | [每个引擎的时间和队列读数](src/core/ReceiverTiming.h)按接收机区分呈现、音频、缓冲与损失原因。诊断导出和控制状态带接收机标识。 | [不同速率并行和独立停止](tests/test_engine.cpp)，[多窗运行](src/app/ReceiverBench.cpp)，[远程状态](api/receiver.proto)。 |
| D5 | [网络输入](src/core/NetworkIqSource.cpp)和 [rtl_tcp](src/core/RtlTcpSource.cpp)区分等待确认与估计稳定期。[序号跟踪](src/core/StreamSequence.h)处理重启与回绕，长度不确定只计事件。 | [本地服务和端点回环](tests/test_radio_input.cpp)，[变长帧与迟到包](tests/test_engine.cpp)。未连接所有型号的远端硬件。 |
| D6 | 设备枚举、回看导出、目录、频段表和地图处理后台执行。按请求版本丢弃过时结果。频段标签使用范围索引和优先级。 | [10,000 条标注、同频 16 路、4M 放大及导出](verification/2.0.0/receiver-matrix.json)，[界面自动化](src/app/SmokeTest.cpp)。 |
| D7 | 统一[调谐与带宽](src/core/TuningLimits.h)、步进、分割比例及插件模式边界。配置加载保留迁移和错误原因，保存检测并行写入与外部变化。 | [配置保存重载、冲突和非法值](tests/test_config.cpp)，[控制器与界面](src/app/SmokeTest.cpp)。 |
| D8 | [解码 ABI 和输出校验](src/radio/CodecLibrary.h)限制可选库的版本、状态和实际长度。最小、完整部署与私有样本分开要求。 | [组件矩阵](CODECS.md)、[异常 DLL](tests/codec_faults.cpp)、[部署必需项](tests/Runtime.cmake)和 [CI](.github/workflows/ci.yml)。 |

## 接收和测量工作流

| 原建议 | 2.0.0 的入口与验收 |
| --- | --- |
| RTL-SDR 开箱、回读和故障定位 | [自检页](qml/components/ReceiverCheck.qml)与[脱敏摘要](src/app/ReceiverCheck.cpp)区分未装模块、占用、打开失败、量化、等待首块、停滞与有效接收。实机定位到驱动截断小数的问题。[随包模块补丁](cmake/soapy-rtl/gain.patch)直接提供当前设备的增益表。Soapy 已完成短测，没有引入第二套独占 USB 的输入路径。 |
| 密度谱、ENBW 和占用率 | [密度统计](src/dsp/SpectrumDensity.cpp)使用未合并的瞬时 FFT。ENBW = Fs × Σw² / (Σw)²。按未重复样本计权，报告掩模、邻道、P50/P95 和有效覆盖。[脉冲与白噪声](tests/test_fft.cpp)覆盖多个窗和 FFT 长度。 |
| 多轨 IQ 触发 | [幅度、相位、瞬时频率](src/core/IqTrigger.cpp)使用同一绝对样本游标，支持边沿、脉宽、保持、单次与重复捕获。[回读用例](tests/test_sigmf.cpp)核对 200 ms 预录、500 ms 后录及标记位置。 |
| 插件管理和调试 | [插件页](qml/components/PluginList.qml)逐个列出架构、依赖、能力、耗时、旁路及故障。[SDK](plugins/SDK.md)明确原生处理、VST3 和旧式 WinForms 控制面的边界。 |
| 逐模块能力与数字解码 | [矩阵](CODECS.md)列出 52 个模块的采样率及限制。[Mode S](src/radio/Aircraft.cpp)增加地面定位和更多 DF，[LoRa](src/radio/ChirpModem.cpp)扩展 SF、带宽和编码率。结果与拒收计数分开，无已知发送序列时不声称测得 BER。 |
| 噪声系数任务 | [Y 因子工具](tools/noise_figure.py)支持手动或 VISA 切换、稳定期、重复、ENR 插值、损耗与不确定度。[模拟测试](tests/test_noise_figure.py)覆盖失效和还原。没有标定时只报相对结果。 |
| 双路同步 | [相干采集](src/core/CoherentCapture.cpp)在参考抵消与抽取前记录 65,536 组双路复样本。输出双通道 SigMF、整数时延、相位、相关和失锁指示。[分路模拟](tests/test_sigmf.cpp)覆盖 7 样本时延、相位和失锁。单路 USB 未实测双通道。 |
| 跨平台入口 | [纯 CPU 命令行](cmake/Headless.cmake)覆盖演示、IQ WAV/RF64、按需 Soapy 和单独的 FFTW 线程库。桌面界面、驱动套件、串口、VST3 与外部进程的发布目标为 Windows x64。 |
| 扫描与音质对照 | 驻留等待调谐、剔除旧数据并复核新结果，超时不足记未判定。按内置或导入的本地频段与排除表工作。[对照工具](tools/audio_scenarios.py)在相同通带下测声道分离、SINAD、导频残留、RDS 与静音片段。 |

## 发布边界

自有代码按 [GPL-3.0-or-later](LICENSE) 许可。第三方组件保留各自许可，构建材料和来源见 [COPYING.md](COPYING.md)。本页描述的是 2.0.0 的实现与可重复检查，未对其他接收机、整夜稳定性、仪器精度、实际发射或同类产品性能作推断。
