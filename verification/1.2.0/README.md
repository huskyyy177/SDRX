# SDRX 1.2.0 验收记录

Windows x64 便携 ZIP 为 123,198,532 字节。解压后逐个核对了 488 个文件的 SHA-256，并在解压目录运行了接收、插件和界面测试。Windows 文件版本和产品版本均为 1.2.0。

| 验收项 | 观测结果 | 记录 |
| --- | --- | --- |
| 发布文件 | ZIP 完整性校验通过，主程序 SHA-256 与硬件测试所用文件相同 | [校验文件](../../release/SDRX-1.2.0-x64-portable.zip.sha256)、[文件清单](payload-sha256.json)、[Windows 版本](version.json) |
| 回归 | 四组 CTest 均通过。核心 302 例，控制器 88 例。工作台和接收设置分别 33 和 25 例，最终两组 QML 日志的告警数均为 0 | [CTest](ctest.log)、[回归配置](regression.json)、[控制器](controller.json)、[工作台日志](ui-workbench.log)、[设置日志](ui-settings.log) |
| 独立目录启动 | 缩减 Windows PATH 后，解压目录的接收设置界面通过 25 例 | [便携包界面测试](portable-ui.json) |
| 接收实机 | RTL2832U / FC0013，采样中心 94.770 MHz，WFM 95.000 MHz，2.048 MSa/s，Bias-T 关闭。源丢样 0，共享信道化 4 路。启用 262,144 点 cuFFT 后切回 CPU，频谱继续更新 | [接收实测](fc0013.json) |
| IQ 文件与共享内存 | WAV 与 SigMF 的 Float32、Int16、UInt8 都录到了 917,504 个复样本。每种容器对应载荷依次为 7,340,032、3,670,016、1,835,008 字节。校验头部、采样率、样本值和环形区会话序号。扫描轮过四个频点，跳过配置的 95.000 MHz | [录制与扫描数据](fc0013.json)、[可复现脚本](../../tools/verify_iq_formats.py) |
| FFT 性能 | 4,194,304 点完整帧的 CPU 中位数 89.28 ms，RTX 5080 Laptop GPU 的 cuFFT 中位数 60.64 ms。每项 21 个样本，计入主机与 GPU 之间的数据传输 | [基准原始数据](spectrum.csv) |
| 插件 | `X-ENVELOPE` 录出 179.80 Hz。终止该实例的原生辅助进程后，内置 AM 仍录出 179.80 Hz。旧版 Frequency Manager 已在独立面板打开并退出。随包 SDK 的三种示例均可独立编译 | [音频与进程结果](plugin-recovery.json)、[面板记录](online.json) |
| 地理与卫星目录 | 按同一观测点、50 km 半径和测试频率窗口，得到 26 个机场频率标注、27 个中继台标注。测试还取回 40 条 SatNOGS 下行、航线资料、船舶总吨和距录制约 0.126 天的历史 TLE。启用网络和面板的控制器测试共 90 例通过 | [在线回归](online.json) |
| TDOA、集群与发射 | 三站共同时间基准的合成 SigMF 恢复 +3 µs 与 −2 µs。独立 P25 控制数据把模拟第二台接收机引向 100.325 MHz。全双工与跨中心分段在模拟 Soapy 驱动上运行，TETRA/MPT1327 适配通过本机 SSE 夹具验证 | [逐项输入与结果](controller.json) |

实地射频发射、实体双机集群、USB 双桨触点和三站同步定位仍待相应硬件验证。APT 硬件首行时间采用主机时钟估计。TETRA 需要外部接收机处理语音，VST3 使用主进程，SDR# 桥接面的验证对象是旧版 WinForms Frequency Manager。

公开记录以 `%USERPROFILE%` 和 `<workspace>` 代替本机路径，以 `redacted` 代替接收机序列号。
