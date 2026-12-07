# SDRX 1.2.0

SDRX 是面向 Windows 的 SDR 桌面收发软件，使用 C++20、Qt 6/QML、SoapySDR 和 miniaudio。
信号源菜单覆盖内置演示、IQ 文件、USB 接收机、声卡基带和网络电台。频谱与瀑布由 Qt RHI/GPU 绘制。
没有接收硬件也可以体验完整的调谐、解调、收藏和录制流程。

当前版本仍处于开发阶段。已使用 RTL2832U / FC0013 通过 SoapySDR 实测 USB 接收、WFM 立体声及 IQ 录放。
RDS 与信号类型建议仍属实验功能。各项边界见下文“已知限制”，版本变化见 [CHANGELOG.md](CHANGELOG.md)，
本次构建的检查结果与范围见 [VALIDATION.md](VALIDATION.md)。
针对外部评价的逐项核对、修改与保留边界见 [REVIEW.md](REVIEW.md)。

## 主要功能

| 类别 | 当前能力 |
| --- | --- |
| 信号源 | 七种演示场景、IQ WAV/RF64/RAW/SigMF/SDRangel `.sdriq`、SoapySDR、RTL-SDR USB / TCP、Airspy R2 / Mini、Airspy HF+、HackRF、SpyServer、RFSPACE、AOR IQ、FUNcube Pro / Pro+、声卡基带 |
| 解调 | NFM、AM、WFM、USB、LSB、CW、DSB、RAW，八种内置模式，以及由原生插件注册的 `X-` 模式。可调 CW 音调、AM 同步检波与抗衰落 |
| 频谱与瀑布 | 1024–4,194,304 点 FFT、七种窗函数、三种视图、独立色表与升降平滑、实时峰值、峰值保持、瀑布时间线、缩放与平移 |
| 调谐 | 绝对频率输入、数位上下半格点击、逐位滚轮、按步进调谐、接收频率与采样中心分开控制 |
| 音频 | 48 kHz 双声道、WFM 立体声、去加重、RF 静噪、每路独立 AGC、监听路由、延迟、声像与单位增益 |
| 信号处理 | 可选 IQ 直流/增益/相位校正、反转频谱、基带和音频脉冲消隐、NFM/WFM 自适应多径均衡、带强度预设的维纳谱降噪、可调音频 notch；实验 RDS 与信号类型建议 |
| 硬件控制 | 按驱动能力提供采样模式、RTL AGC、调谐器 AGC、偏移调谐、Bias-T、增益、PPM；支持外置变频器频移 |
| 多 VFO | 每窗口默认 A，最多 A–P 共 16 路，共享该窗口的 IQ。每进程最多 RX1–RX8 **总共 8 个窗口**（含主窗口），各有独立信号源。可为 VFO 分配独立声卡 |
| 录制 | 源采样率 IQ WAV/RF64 或 SigMF，可选 Float32、Int16、UInt8，手动预录、相对定时、每日/工作日/周末计划、静噪开门分段、48 kHz 单/双声道音频 WAV |
| 频率管理与扫描 | 分组、搜索、调谐偏移、收藏、台标、JSON / CSV 导入导出、频率轮巡与扫描 |
| 电台联动 | TS-2000 串口 CAT、本机 Hamlib rigctld、WebSocket JSON、gRPC 接收机控制、外部 rigctld 双向频率同步 |
| 配置与诊断 | 分类设置页、系统字体选择与 100–150% 界面缩放、TOML 配置、实时指标与日志 |
| 频段 | 默认标注常用接收频段，可导入 JSON 或 SDR# BandPlan.xml 叠加业务标签并使用调谐预设 |
| 扩展 | 原生 C ABI 音频、IF 处理与解调，逐 VFO 的 VST3，以及独立窗口中的旧版 SDR# WinForms 控制面板 |

主频谱使用 CPU PFFFT，262,144 点及以上可在 **设置 → 显示** 选用 NVIDIA cuFFT。Windows 构建需含 CUDA 头文件，运行时从 `CUDA_PATH` 查找相应 CUDA 12/13 库。缺少设备、库或执行失败时自动回到 CPU，诊断页可查看当前后端。音频、MPX 探针和音频频谱降噪使用实数变换。接收机按 CPU 能力选择显式 SIMD。AVX2 处理频谱功率与 dB 换算、FIR、抽取与重采样、NCO 混频、FM 鉴频、AM 包络、信道功率、去加重、去直流、脉冲检测功率、静噪渐变、多路混音、频谱降噪和 FM 回波抽头。x64 的 SSE2 在同一反馈步并行计算 I/Q 或左右声道，覆盖同步 AM、导频跟踪、复数陷波、AM 同频抵消和音频滤波。锁相、AGC 保持、消隐判定保留跨样本顺序。短块尾部与不支持 AVX2 的机器有对应处理路径。
同一采样窗内至少四路 AM/NFM/CW/DSB 的窄通带落在子带平坦区时，共享一组 32 路多相分析滤波器。宽带、跨子带、启用基带消隐或 SNR 静噪的通道使用原逐路接收链。重采样按级抽取，最多缓存四张分数相位表。诊断页显示当前 FM 后端。内核速度和接收效果见[实测记录](VALIDATION.md#fc0013-ab)。
频谱和瀑布通过 GPU 纹理绘制，瀑布使用环形行更新。

## 无线电工作台

从 **设置 → 无线电工作台** 进入。所有页面使用正在运行的 SDRX 和同一份 VFO 配置。

| 页面 | 操作 |
| --- | --- |
| 接收信道 | 在当前 VFO 挂载 RTTY、AX.25/APRS、AIS、DSC（MF/HF 或 VHF）、ADS-B、APT、AFC、信道 I/Q 录制或数字语音。选“并行添加 VFO”可在同一采样窗口监听另一信号。每个 VFO 独立保留滤波器与解码状态。APT 图像可导出 PNG。 |
| 发射信道 | 添加带独立频偏的 AM、NFM、WFM、USB、LSB、DSB、CW、连续波、RTTY、AX.25、802.15.4 O-QPSK、数字语音或 `.sdriq` 文件通道。选输出采样率和时长后生成复数基带。默认写录制目录，可直接回放。模拟语音和数字语音可用测试音或本地音频文件。 |
| 特色功能 | 离线 2D 地图和 3D 地球汇总 ADS-B、AIS、APRS、RS41 和 VOR 径向线。地图可与频谱并排显示，点选目标查看报文，按图层筛选。天空视图按观测站地平坐标显示日月、卫星和自定义射电源。输入观测站经纬度和 TLE 可预报 24 小时内的过境。选择收藏后启用过境调谐，在 AOS 应用其模式和带宽，并用收藏的标称频率计算下行多普勒。支持太阳、月球和自定义赤经赤纬。 |
| 设备 | 选择硬件、文件、KiwiSDR、原始 UDP 或 Remote I/Q 输入。硬件收发能力和可用速率由已安装的 Soapy 驱动报告。 |

**回放验证。** 打开 `demo/rtty_sdrx.sdriq`，调谐至文件的采样中心。在工作台选择 RTTY，保持 45.45 Bd、170 Hz 频移，挂到当前 VFO 并启动接收，结果区会出现 `SDRX TEST`。

### 地图操作

在 **设置 → 无线电工作台 → 特色功能** 点 **与频谱并排显示**。也可用主界面的 **更多 → 显示目标地图** 切换侧栏。顶部切换 **2D 地图 / 3D 地球 / 天空**。滚轮可向下浏览地图控件。拖动可平移地图，Ctrl 加滚轮或地图上的加减按钮可缩放。点图标可看报文和轨迹，点右侧列表中的目标可把它移到视图中央。飞机有高度、地速、航迹角或升降率报文时，这些数值会出现在图标旁。AIS、APRS 和探空仪使用各自的图层。天空视图使用下方填写的观测站坐标。

地图默认显示离线地形晕渲。区域放大后可查看主要公路、河流、行政界线和地名。搜索框可以输入目标呼号、ICAO、中文或英文城市名，也可输入“纬度,经度”。点选目标后点击 **跟随**，地图会随新位置移动。侧栏标题的 **展开** 可把地图放大，**并排** 可切回频谱。**图层** 菜单可切换地形、经纬网、标签、轨迹和目标类型。

三维地球按报文高度放置飞机和探空仪，按 SGP4 计算的高度绘制卫星。使用 TLE 点击 **预报 24 小时**，可查看未来一圈的空间轨道、星下点轨迹，以及相对观测站的过境方位、峰值仰角和 UTC 时刻。通过 **图层 → 历史轨道示例** 可以直接查看 Vanguard 1 在 2000-06-27 的轨道，点地图上的日期即可关闭。昼夜光照可在三维视图中切换。

**本地地图图层** 可导入 GeoJSON 点信标、带经纬度边界的云图和使用 TMS 行号的栅格 MBTiles（PNG、JPEG、WebP）。内置地形、地名和区域线图来自公共领域的 Natural Earth，随程序部署。在 **图层 → 街道地图（在线）** 可按当前视口加载 OpenStreetMap 街道瓦片。离线街区细节取决于导入的 MBTiles。要叠加原始 APT 云图，填入与录制时刻对应的卫星 TLE、图像**首行** UTC（如 `2024-01-01T12:00:00Z`）。可输入 NORAD 编号，从本地 TLE 档案按历元匹配，或点 **查询历史星历** 访问 SatChecker 并缓存结果。活动硬件接收可点 **估计实机首行 UTC**，此值来自接收主机的时钟，导出 PNG 会保存它。然后选择图像 A 或 B，再点 **配准本地 APT** 或 **配准活动 VFO**。本地图像应保留完整双通道，每行 2080 像素。首行时间和星历会直接影响地面位置。

点选 ADS-B 或 AIS 目标可查询公开资料。adsbdb 返回可用的机型、注册号、运营人、航线和照片链接，Fintraffic 按 MMSI 返回有记录的船名、船旗和总吨。查询会把所选标识发送给相应服务，成功结果缓存在本机。在卫星页面按 NORAD 编号可查询 SatNOGS 的有效下行台表。

**APRS-IS 网关** 使用接收模式。填写服务器、呼号、观测站经纬度和半径即可查看附近台站。目标附带经过的 IGate（报文提供时）。DroneID 接收使用会话内标识，有有效机体坐标的报文才会生成地图目标。飞手位置与 DroneID 发射未实现。

### 信号、外设与测量

**基带网络。** 原始 UDP 采用交错小端 Float32 I/Q，需要两端手动匹配采样率和中心频率。Remote I/Q 从带 CRC 的元数据读取采样率和中心，带 Cauchy MDS 冗余和缓冲区时钟补偿。远端换频时，IQ 录制从新中心的样本开始写入下一卷。KiwiSDR 使用用户指定服务器的 WebSocket I/Q 声音流，连接和换频均由接收机确认。发射工作台也接受原始 UDP 和带纠错的 Remote I/Q 作为基带输入，使用零通道频偏并使输入、输出采样率一致。输入超时或速率不匹配会停止输出。

**云台。** `rotctld` 填写 `主机:端口`。GS-232A/B 和 SPID ROT2Prog 可填 Windows COM 口、波特率或串口网桥的 `tcp://主机:端口`。连接后显示设备回报的方位和仰角。可手动转向，或跟踪卫星、天体和地图选中的 ADS-B 飞机。飞机跟踪需要观测站位置及近期的机体位置与高度。可随时点“停止转动”。

在 **飞梭、射频前端与外部仪器** 中，Contour 内轮按步进调谐、外环连续调谐。LimeRFE 可读取状态、配置接收滤组、陷波和衰减。VISA/SCPI 需要本机 VISA 运行库，Shelly Gen2+ 可查询和切换指定输出。

**音效与误包率。** 在特色功能页选择本地 `.vst3` 文件或 Windows x64 插件包。在 **VST3 音效路由** 中可选择 48 kHz 混音总线或具体 VFO。每条路由可加载一个独立效果器，调节参数或旁路。逐 VFO 效果在混音前生效，混音效果在汇总后生效。当前宿主支持单输入和单输出音频总线。AX.25 误包率工具可设置测试包数、基带信噪比和噪声种子。统计只计入校验正确且内容匹配的编号包。

**广播、电视和数据通道**

| 通道 | 支持的收发范围 |
| --- | --- |
| DAB / DAB+ | Mode I 接收、枚举节目、选台及音频。发射从 6144 字节一帧的 ETI(NI) 节目复用流生成 I/Q，保留输入中的节目编码和保护级别。随附 `demo/dab_sdrx.eti` 可在 2.048 MSa/s 下回放并收到 `SDRX Tone`。 |
| DRM | DRM30 接收。发射使用 Mode B、10 kHz 和 HE-AAC，支持测试音或本地音频。 |
| 电视 | ATV 625/50 与 525/59.94 亮度图像收发。DVB-S、DVB-S2、DVB-T 和 DVB-T2 接收后写入 MPEG-TS，可从 `.ts` 文件调制发射。点“播放与节目表”可播放录制、查看 SDT 节目名和 EIT 节目表。含 HbbTV AIT 的片段还可经确认在浏览器打开宽带入口。卫星电视设置符号率，地面电视选择 6、7 或 8 MHz，T2 另支持 1.712 MHz。 |
| 数字语音 | DMR、D-Star、dPMR、YSF、NXDN、P25 接收。P25 Phase 2 可填写 WACN、SYSID 和 NAC。FreeDV 1600/700D、M17 和 Angel61 WB（Opus 18.4 kbit/s）收发。 |
| 航空、海事与气象 | ACARS、VDL-2、HFDL、ILS、VOR、ADS-B、RS41、DSC、AIS、WEFAX 与 APT 接收。AIS 发射基带限于单时隙 Type 8 应用数据。 |
| 数据与授时 | FT8、BPSK31、NAVTEX、POCSAG、FLEX，以及 JJY、DCF77、WWVB、MSF、TDF 接收。LoRa 收发配置为 SF7、125 kHz、4:5。 |

**硬件输出。** 在工作台“发射信道”准备好基带后，选择 SoapySDR 硬件及设备参数，填写中心频率、输出采样率、增益和限时。每次发射在本机解锁，再按住 PTT 开启 TX 流。也可在工作台预设并授权一次有时限的远程启动。取得首块有效基带后才启用硬件。松开、失焦、超时、写流失败和退出均走停发路径。设备支持的采样率和增益由驱动决定。设备报告支持全双工、且收发使用相同设备参数时，可在保持 RX 的同时开启 TX。跨频段输出使用 **硬件频点** 列表，按约定驻留时间在相邻发射段之间重调中心。PTT、重调和同时收发已用模拟驱动验证，射频输出待收发机实测。

**信道测量与回放。** 分析器提供时域、星座、频谱和 3D 信道频谱。报告通道功率、99% 占用带宽以及适用于单音的 THD、THD+N、SINAD 和 SFDR。噪声系数由热、冷功率与 ENR 按 Y 因子计算。氢线积分谱、太阳连续谱功率和 SID 通带功率可按所选积分时间写入录制目录中的 CSV。即时 I/Q 回放保留最多 8 秒或 32 MiB，导出的文件可直接重新打开。

**可选运行库。** 在主程序的 CMake 配置前，可运行 `tools/build_dab.py`、`tools/build_eti.py`、`tools/build_drm.py`、`tools/build_dvbs.py`、`tools/build_dvbs.py --s2` 和 `tools/build_terrestrial.py`。这些脚本分别构建 DAB 接收、ETI 调制、DRM30、DVB-S、DVB-S2 和 DVB-T/T2 后端。Rust 后端使用 MSVC x64 工具链，DAB 接收和卫星电视工具使用 MinGW-w64。源码版本和归档校验值固定在脚本中。部署后的同目录 `licenses` 保存后端归属及许可证。

## 多 VFO、静噪与 Hamlib

左侧“接收通道”的“添加”可继续增加 VFO。点击活动通道即可调整它的解调模式、频率、静噪和 IF 处理。通道使用稳定的字母编号，移除 C 后仍可继续监听或录制 D。启用“按信噪比静噪”后，门限单位为 dB，独立于诊断窗口。录制页开启“静噪触发”并开始音频录制后，每次开门产生一个带 UTC 时间的 WAV，持续静噪期间不创建空文件。

在 **设置 → CAT / Hamlib** 选择监听，在 Hamlib 客户端选 NET rigctl，可以读写活动频率、模式、通带或切换 VFO。选择“连接电台的 rigctld”则双向同步当前接收频率。卫星软件可作为本机服务的调谐客户端。以下命令进行 60 秒无头接收。

```powershell
.\build\bin\Release\sdrx.exe --headless --rigctl-port 4532 --duration 60
```

### WebSocket 和 gRPC 接收机控制

桌面及无头模式都支持这两个接口。各服务仅监听 `127.0.0.1`，省略参数或传 0 时关闭对应服务。选择两个不同的空闲端口，客户端可共用同一个接收机。活动 VFO、Hz 频率、模式、带宽、硬件增益、丢样和校准状态都能读回。VFO 索引从 0 开始。[协议定义](api/receiver.proto)

```powershell
.\build\bin\Release\sdrx.exe --headless --ws-port 8765 --grpc-port 50051
```

另开一个终端，在项目根目录安装示例客户端依赖并生成 Python 存根。

```powershell
python -m pip install websockets grpcio grpcio-tools
python -m grpc_tools.protoc -I api --python_out=build --grpc_python_out=build api/receiver.proto
```

WebSocket 每条文本消息发送一个 Protobuf JSON 命令。成功时返回状态，失败时返回带 `id` 和 `error` 的对象。浏览器客户端的 Origin 须为同端口的本机 HTTP 来源。

```python
import json
from websockets.sync.client import connect

with connect("ws://127.0.0.1:8765") as ws:
    ws.send(json.dumps({"id": "status", "getState": {}}))
    print(json.loads(ws.recv()))
    ws.send(json.dumps({"id": "tune", "tune": {"frequencyHz": "95000000"}}))
    print(json.loads(ws.recv()))
```

gRPC 的 `sdrx.v1.Receiver/Execute` 使用相同的操作。以下客户端读回刚才的调谐结果，再把活动 VFO 切到 180 kHz 宽带 FM。

```python
import sys
import grpc
sys.path.insert(0, "build")
import receiver_pb2 as pb
import receiver_pb2_grpc as rpc

with grpc.insecure_channel("127.0.0.1:50051") as channel:
    receiver = rpc.ReceiverStub(channel)
    print(receiver.Execute(pb.Command(get_state=pb.Empty()), timeout=3).frequency_hz)
    print(receiver.Execute(pb.Command(set_mode=pb.Mode(name="WFM", bandwidth_hz=180000)), timeout=3))
```

**能控制什么：** 创建、移除和选择 VFO，收停、调谐、解调及带宽、硬件增益、录制启停、扫描和收藏，以及界面已支持的显示、音频、录制、解调与 IF 设置。`measurePowerReference` 需要已知输入电平。`startTx` 消耗工作台本地授予的一次启动许可，使用已经确认的参数和时限。`stopTx` 可随时停发。具体键和参数见协议；这不是对所有界面操作的映射。

**如何取样本：** WebSocket 只收文本。用 gRPC `StreamIQ(Empty)` 和 `StreamAudio(Empty)` 订阅独立二进制流。`pairs` 是小端 float32 的 I/Q 或左右声道，后者是主音量前的 48 kHz 监听路由。按 `session`、`sequence`、`skipped_blocks` 判断重启与缺块。Python 示例：

```python
with grpc.insecure_channel("127.0.0.1:50051") as channel:
    stream = rpc.ReceiverStub(channel).StreamIQ(pb.Empty(), timeout=5)
    block = next(stream)
    print(block.sample_rate, block.center_hz, len(block.pairs) // 8)
    stream.cancel()
```

Windows 客户端可在启动 SDRX 时加 `--iq-shm myradio`。同一登录会话的读端可打开 `Local\SDRX-IQ-myradio`，从 32 槽环形区直接读取交错 CF32。每槽最多 4,096 个复样本，含序号、流会话、采样率和中心频率。读前后须确认槽代数一致，序号跳变表示读端落后。写端复制一次，慢读端不会阻塞接收。SDK 示例见 `tools/read_shared_iq.py`。

`--rtl-server-port 1234` 可启用只读 `rtl_tcp` IQ 镜像，默认仅本机；仅在可信网络内显式指定 `--rtl-server-bind <本机地址>`。客户端须采用主机的中心和速率；它不能调主机，也不是 SpyServer。网络接收可在设置中启用断线重连，退避 1–30 秒，手动停止会取消重试。重连不补写中断的数据。

## 监听与分析工作流

| 想做什么 | 操作与边界 |
| --- | --- |
| 给外部解码器送音频 | **设置 → 录制 → 预触发与外部解码器** 勾选转发，目的为 `127.0.0.1` 的指定 UDP 端口；格式为无包头单声道 48 kHz PCM S16LE，不是 RTP。只接受声卡输入的软件（如 WSJT-X、MMSSTV）可选已安装的虚拟声卡：SDRX 输出选 Cable Input，解码器输入选 Cable Output。安装包不安装驱动；不同 VFO 可选择不同输出端点。 |
| 找到此刻的短波电台 | **设置 → 界面 → 频段表** 主动更新 EiBi、选 SkyWave HTTPS 镜像或导入 CSV。频谱按 UTC、星期及有效日期显示台名、语言、发射国/台址（未知保留代码）；不确定的特殊播期不做推断。缓存与自定义 `bandplan.json` 分开；更新失败沿用原缓存。显示的是计划，不是对实际在播的确认。未接 Short-Wave.info 或 RepeaterBook。词典按 EiBi / Eike Bierwirth 的 README.TXT 生成。 |
| 在当地找机场或中继台 | **设置 → 界面 → 频段表 → 附近台站** 输入经纬度和半径。选择 OurAirports 或 Hearham 后显示附近台标，可分别加载以叠加。目录按需下载并在本机筛选，再次换位置可直接用缓存。点击频谱台标按公布的接收频率调谐。目录记录不表示当时有信号。 |
| 同时抓多处突发 | **信号工具 → 宽带捕获**，在固定的采样窗口检测相对背景新出现的峰簇，用空闲 VFO 分别保存 AM/NFM 音频，最多同时 4 路；用户已有的通道不被占用。它依赖实际 FFT 帧率，短于更新间隔的突发可能漏检。等间隔固定信道可改选 32 相分析滤波器组，按设定间隔一次录制 2–20 个 AM/NFM 信道。 |
| 不漏下录制前的呼号 | **设置 → 录制 → 预录秒数** 默认 10 秒，可设 0–30 秒。手动 IQ 和所选路由的连续音频录制可带入已有样本。IQ 内存上限 96 MiB，高采样率下实际秒数较短；面板显示已缓冲时长。换中心或改变 IQ 处理将丢弃旧预录。静噪触发和日历计划不带入此前内容；即时回放仍是独立工具。 |
| 无人值守与回放长文件 | 在录制页选本地时间、每日/工作日/周末、可选目标频率和时长。应用须运行，可处于停收状态；到点启动，收到调谐后的样本才起录，结束恢复原频率和启停状态。每个本地日期至多触发一次；不唤醒电脑、不补录关机时段。IQ 文件的缩略频谱在后台抽样生成，点击可跳转；窄脉冲可能落在抽样间隙。 |
| 检查未知 OOK / 2-FSK | **信号工具 → 比特切片器** 选择幅度或鉴频，冻结波形、拖动门限，查看符号率拟合、双符号眼图、交替前导、比特串，或与参考帧作比较。它不识别任意帧格式或解密协议。 |
| 跟随集群组呼 | **信号工具 → 宽带捕获** 选系统和目标组。内置 P25 FDMA 控制解码可分配带内语音 VFO，也可填写另一台 Soapy 接收机的唯一设备参数，主机守控、第二台按授权重调。P25 I/II、DMR Tier III、NXDN48/96 可由 DSD-FME 经本机 rigctl 控制换频，相关系统可加载信道映射 CSV。TETRA/MPT1327 可订阅本机 GopherTrunk 事件流，按系统和组过滤。MPT 带内模拟组呼可分配 NFM 语音 VFO，TETRA 控制解码和语音需外部接收机。 |
| 双天线与统一时间 | Soapy 设备停止时选实际 RX 通道、驱动报告的时钟源/时间源。相干双 RX 可用同一采样流中的参考天线自适应抵消干扰；参考天线也接收到目标信号时可能抵消目标。不能把两只独立 USB 棒当成相干阵列。报告支持 PPS 的设备可设置下一沿的纪元；在 **工作台 → 特色功能 → 地图** 选择三个站点的单段 SigMF，填写坐标并确认同一时基。软件按设备时间对齐共同样本窗口，互相关估算两条时差，在地图显示等时差线及二维候选交点。三站须同中心、同采样率且有精确的 `sdrx:device_time_ns`。`tools/tdoa_export.py` 也可单独使用。 |
| 保存业余电台日志 | 在工作台为已听到的 FT8 或手填条目核对呼号、UTC、频率及模式，写入录制目录的 `contacts.adi`。收听记录默认 SWL，不自动标成已完成通联，不上传 LoTW/eQSL。 |

过载时优先减少显示负担：连续受压先限制到 12 帧/秒，再到 4 帧/秒，并取消 FFT 重叠；压力持续解除后分级恢复。诊断页显示当前级别。保护不改变 IQ 录制或音频采样率，不能保证磁盘满、设备掉线或持续 CPU 过载时不断流。

诊断页把源丢样、频谱队列丢弃的 IQ 样本、混音对齐丢弃的立体声帧分开计数。频谱工作线程跨传输块累计完整窗口，不要求队列能装下一整窗。4,194,304 点在 1.024 MSa/s 下需要先收 4.096 秒样本，再加上计算与显示耗时。

接收中可修改 **设置 → 音频 → 输出延迟**（20–250 ms）。这是主监听和各 VFO 播放端的缓冲目标，不是端到端延迟保证；上调可能短暂静音以补足缓冲，下调会跳过旧监听音频。射频源、文件录制和网络音频不重启。

**单次日期或卫星过境：** 录制页“一次性 UTC 时段”可输入带 `Z` 的 ISO 起止时间。工作台用真实 TLE、站点经纬度预报后，也可点“安排本次过境 IQ 录制”填入 AOS 至 LOS（已升起时取当前时间至 LOS）。一个窗口可保存一个重复计划和一个不超过 24 小时的单次时段；两者同时到点优先单次，接收机忙则不抢占。窗口跨应用重启保存，错过结束时刻不补录。安排的是指定下行频率的原始 IQ，不自动启动多普勒跟踪。

**发射输入：** 模拟语音可用默认麦克风；CW 可选工作台键盘直键 `K` 或原文本编码。步进载波可在输出采样窗内改变基带频偏，也可为硬件设置跨中心频率列表。双桨 CW 支持使用 CTS/DSR 触点的 USB 串口适配器，可设置发报速度。FC0013 的实测范围为接收。

## 界面布局

**设置 → 界面** 可保存和切换命名工作区，包括当前接收源、各 VFO、扫描、窗口布局以及各路 VST3 文件和参数。收藏和快捷键由用户共用。快捷键可改为单个组合键，默认 `Alt+↑/↓` 步进、`Alt+1…8` 切换内置模式、`Alt+[/]` 调带宽、`Ctrl+Shift+B` 收藏当前频率。密集的频谱书签按屏幕像素聚合，放大可展开。

参考 SDR++ 的分组，以及本机 SDR# 的大号频率、紧凑无线电控件和频谱优先布局。
正文默认 14 px，辅助文字默认 12 px。“设置 → 界面”可选择系统字体并即时预览，也可选择 100%、115%、130%、150% 缩放。
“自动（推荐）”使用应用的默认字体；如果保存的字体不再可用，也会自动回退。频率和电平读数保留等宽显示。
顶部常驻启停、活动 VFO、精确频率、信号电平和静音；左侧信号源选择器在“接收 / 显示 / 设备（或连接）”各页都可用。
点击频谱工具栏的“电平”就能调整或复位显示范围；鼠标停在频谱或瀑布上可读出当前位置的频率。
新配置默认开启频谱曲线下的蓝—青—黄—红填充。频谱工具栏“彩色 / 单色”可立即切换，
也可在“设置 → 频谱 / 瀑布”选择仅曲线、动态渐变、静态渐变和单色填充。频谱和瀑布分别提供五种预设色表和一个自定义色表。点击色片选择渐变端点会激活当前区域的自定义色表。
同一页可切换 Dark 或 Light，也可从色片选择界面强调色或输入自定义颜色。界面色、频谱、瀑布和标记色可以分别设置。
主频谱支持最大 4,194,304 点 FFT，由独立 CPU 线程计算。在“设置 → 频谱 / 瀑布”可将窗重叠率设为 0–95%，默认 **0%**。首帧始终收满一窗样本。以 240 kSa/s、32,768 点为例，首帧需要 136.5 ms，此后 0% 重叠约为 7.32 帧/秒，87.5% 重叠约为 58.59 帧/秒。两者频点间隔都是 7.32 Hz。实际帧率还受刷新上限和 CPU 速度影响。在同一采样率下，最大点数的首帧需要约 17.48 秒。
可选择双视图、仅频谱或仅瀑布。实时峰值显示当前最强频点，峰值保持累计历史最大值，瀑布时间线按接收到的样本推进。
在 **设置 → 界面 → 界面语言** 选择 **English** 或 **简体中文**。切换立即生效，并随配置保存。英文界面的路径是 **Settings → Interface → Interface language**。
频谱底部标注中波和短波广播、业余通信、FM 广播、航空、海事、地面电视、移动通信与卫星导航等用途。BPM 授时和 AIS 等单频以刻线标出，鼠标悬停可读取名称。内置标签供接收时参考，各地区的实际用途以当地规划为准。
“设置 → 界面 → 频段表”可导入 JSON 或 SDR# BandPlan.xml。导入后优先显示自定义标签，并保留其他内置参考。在“信号工具 → 射频指标”可以查看当前频率匹配的业务名称和类型。导出仅包含自定义表，频段标记开关也在同页。
主界面精简解释文字，具体操作提示放在悬停提示和本文。
底部集中收藏、扫描和两种录制。扫描对话框支持收藏轮巡与指定频段，运行时显示状态并提供“跳过”。
当驱动报告连续或分步速率时，可以在设备页输入 `6M`、`10 MSa/s` 或 `30.72 MSa/s` 等采样率。

## 无硬件快速体验

运行 `SDRX.cmd` 或 `build\bin\Release\sdrx.exe`。首次使用默认为演示。选择网络信号源后，填写连接参数再点“连接服务器”。
在信号源区选择“演示信号”，再选择场景，程序会设置相应解调模式和常用带宽。

| 演示场景 | 默认解调 | 固定射频位置 |
| --- | --- | --- |
| NFM · 多音调制 | NFM | 100.025 MHz |
| AM · 幅度调制 | AM | 100.025 MHz |
| WFM · 宽带调频 | WFM | 100.000 MHz |
| USB · 上边带 | USB | 100.025 MHz 上边带 |
| LSB · 下边带 | LSB | 100.025 MHz 下边带 |
| CW · 莫尔斯电码 | CW | 100.025 MHz，重复 SOS |
| 多信号 · 强弱与邻道 | NFM | NFM 100.025、AM 99.950、USB 100.065、CW 99.910 MHz |

切换演示场景会调到该场景的主台。之后改变采样中心时，显示偏移等于电台频率减去采样中心。例如把中心从 100.000 调到 100.040 MHz，NFM 主台会从中心右侧 25 kHz 移到左侧 15 kHz。在“全宽”视图中最容易看清这个移动。演示源按整路调制信号的带宽筛选窗口边缘的台站，两个弱参考载波分别按其频点筛选。调到整组演示台以外时会收到底噪，点击信号源卡片的“主台”可调回。

普通演示采用至少 240 kSa/s，WFM 演示采用至少 480 kSa/s，并含 19 kHz 导频与不同左右声道音调。默认中心为 100 MHz。
FM/AM 使用带变化包络的合成多音，SSB 使用合成单边带信号；这些不是实际人声或空中广播。
DSB 和 RAW 是可选的解调模式，没有对应的额外演示场景。

## IQ 文件回放

使用“打开 IQ 文件”或 `Ctrl+O` 打开本地文件。WAV 和 RF64 可读 PCM 8/16/24/32 位、IEEE Float 32/64 位，支持 1–32 对交错的 I/Q 声道。每对的第一个声道是 I，第二个是 Q。多对声道时，在导入窗口选择要接收的一对。

SDRX 通过 WAV 内嵌的媒体标记、中心频率块及旧版 `.wav.json` 识别录音。对于无标记的 WAV，程序抽查文件开头、中段和末段，根据声道相关性、功率平衡和相邻样本的相位特征判断。符合正交特征的文件直接打开。疑似音频或证据不足时，导入窗口会显示判断，允许取消或选择“按 IQ 打开”。单声道文件和明确标记为解调音频的录音会给出提示。
回放栏的“循环”默认开启，适用于 WAV、RF64、RAW 和 SigMF。播放中可切换，关闭后在本遍文件末尾停止，再次启动会从头播放。可拖动滑块或回到开头。
载入无效文件会显示错误并保留原来的信号源。采样率、声道、位宽、数据对齐及文件边界均会校验，
浮点文件中的 NaN/Infinity 样本会触发读取错误。

SDRX 自己录制的 IQ WAV 带有开始时的中心频率；新录制还内嵌本次写入时的 IQ 校正、频谱反转开关。
回放栏显示这些状态；未记录的旧文件显示“未知”，不误报为“关”。所有 IQ 文件默认按样本原样回放，
不继承实时接收设置，也不根据录制标记重复处理。仍可手动校正或反转当前文件，不影响下一次回放或实时接收设置。
其他普通 IQ WAV 若无中心元数据，可手动设定采样中心来标定文件的频率刻度。
录制过程中需要先停止录制再跳转，以保持录音时间连续。

### RAW 与 SigMF

RAW 可手动指定采样率、中心频率和交错复数格式。支持 8 位有符号和无符号整数，16/32 位有符号和无符号整数、24 位有符号整数，以及 32/64 位浮点数。多字节分量可选大端或小端。

打开 `.sigmf-meta` 或 `.sigmf-data` 时，程序读取 SigMF 1.x 元数据，可从最多 64 个交错复数通道中选择一路。导入窗口列出每个采集段的起始样本、中心频率和可用的 UTC 时间。连续、同中心且没有内部头部的段可以一起播放。跨中心、有时间缺口或带内部头部时可以单独选择一段，其采样范围用于回放、跳转和循环。相邻数据文件路径、段边界、完整样本和必需扩展在打开前校验。

## 信号源和设备配置

在左侧“信号源”下拉框中选择设备，页面会切换到对应的“设备”或“连接”配置。USB 接收机可在停止状态下刷新设备列表并配置。网络源需主动连接。源的中心频率和设备参数按来源保存，切换 USB 设备时会重置前端选项及 Bias-T。

| 信号源 | 独立设置 | 接收依赖 |
| --- | --- | --- |
| RTL-SDR USB | 驱动报告的采样率、调谐器或直接 I/Q 采样、数字 AGC、调谐器 AGC、偏移调谐、增益、PPM、Bias-T | SoapyRTLSDR 与相应 USB 驱动 |
| Airspy R2 / Mini | 硬件采样率、软件抽取、USB 样本打包、线性优先 / 灵敏度优先 / 手动分级增益、SpyVerter 本振校准、Bias-T | SoapyAirspy 与相应 USB 驱动 |
| Airspy HF+ 系列 | 可用采样率、硬件 AGC、LNA 或 RF 增益级，随型号和驱动报告而变化 | SoapyAirspyHF 与相应 USB 驱动 |
| HackRF | 接收采样率、硬件滤波带宽、天线及分级增益，按驱动报告提供 | SoapyHackRF 与相应 USB 驱动 |
| SoapySDR · 通用设备 | 按驱动能力提供采样率、天线、带宽和增益，也可使用手动参数或 SoapyRemote | 与设备匹配的 SoapySDR 模块 |
| AOR IQ | 自动检测或指定 COM 口、型号、采样率、天线、前置放大与衰减，选项由设备报告 | 可兼容的厂商 x64 `aor_iq.dll` 及其依赖，DLL 放在 `sdrx.exe` 同一目录 |
| FUNcube Dongle Pro / Pro+ | 音频端点、I/Q 声道交换、PPM 和 HID 增益。Pro 为 96 kSa/s，Pro+ 为 192 kSa/s 并提供中频增益和 Bias-T | 系统可用的双声道端点和 Windows USB HID 设备 |
| 声卡基带输入 | 双声道设备、采样率、I/Q 顺序及中心频率标定 | 接入 I/Q 的双声道录音端点 |
| RTL-SDR TCP、SpyServer、RFSPACE | 地址、端口与各协议的采样格式和射频控制 | 可访问的相应服务器或网络电台 |

构建时找到 SoapySDR 核心库后，还需安装对应设备模块。模块必须与 SDRX 的 x64 SoapySDR ABI 匹配，并进入运行时搜索路径。可用 `SOAPY_SDR_PLUGIN_PATH` 指定模块目录。驱动提供固定采样率时，页面显示只读值。硬件滤波带宽由驱动控制，接收通道的解调带宽在接收页设置。设备拒绝设置时，界面显示原因。

RTL-SDR 的直接采样绕过调谐器，并按驱动报告的频段调整中心。R820T 和 R828D 的低中频模式禁用偏移调谐。其它外置变频器可使用 Soapy 面板的“变频器偏移”，显示频率等于设备中心频率加偏移。

Airspy 的增益预设需要驱动公开完整的 `LNA`、`MIX`、`VGA` 增益级。SpyVerter 模式按 120 MHz 本振及输入的 ppm 校准把 1 kHz 至 60 MHz 的射频映射到接收机。Bias-T 供电单独控制。跟踪滤波器和 HDR 仅在驱动公开相应开关时可用；未用 Airspy 实机验证。

“IQ 输入处理”提供 DC / I/Q 校正和频谱反转，作用于频谱、解调和 IQ 录制。IQ 录制时，输入校正设置保持固定。共享网络电台改变采样中心后，录制自动进入新卷。

FUNcube Pro+ 会自动识别设备名中的 `FUNcube Dongle V2.0`。系统若显示为通用 USB 音频名称，可在设备页手动选择对应的双声道输入，并将 Windows 录音端点设为 192 kSa/s。Pro 使用 96 kSa/s。

AOR IQ 和 RFSPACE 的变频器偏移可在各自的面板设为 −2 GHz 至 +2 GHz。0 Hz 关闭频移。修改时需停止接收，显示中心等于设备中心加偏移。AOR 检测到设备后展示所选采样率对应的 IQ 采样跨度。选择“设备默认”时，离线保存会保留两路 VFO 和视图偏移，收到 IQ 后按设备报告的实际速率校准通带和视图。

### SoapyRemote

设备页“远程接收 / 连接参数”可输入 `192.168.1.20:55132` 并搜索远端设备；留空或点“本机”返回本地枚举。
也可在手动参数中输入 `driver=remote,remote=192.168.1.20:55132,remote:driver=rtlsdr`。
官方 SoapyRemote 同样支持 `remote=tcp://192.168.1.20:55132`；界面会规范化裸地址为该形式。
IPv6 可写为 `[::1]:55132`。端口、主机名与 IPv6 会检查，路径、凭据、查询参数和逗号注入会拒绝。
该入口通过 SoapySDR 的 SoapyRemote 模块接收 CF32 流，需要客户端模块、远端 SoapySDRServer 和设备驱动。
当前本机没有部署 SoapyRemote 模块；参数传递和缺模块错误经过测试，远程服务器端到端接收尚未验证。
SDRX 本机接收机控制使用 WebSocket 和 gRPC，两种服务的启用方式见[接口示例](#websocket-和-grpc-接收机控制)。

### RTL-TCP 直连

1. 在接收机所在的电脑启动标准 `rtl_tcp` 服务。在 SDRX 左侧信号源中选择 **RTL-SDR TCP**。
2. 在“连接”页输入主机名或 IP（不含协议和端口）以及端口（默认 `1234`）。填写采样率，例如 `2400000` 或 `2.4 MSa/s`，选调谐器自动增益或输入手动增益，也可设 PPM。
3. 点 **连接服务器**，或按 `F5`。看到“已接收 IQ”后，可用普通频谱、解调、扫描和录制功能；再次按 `F5` 可取消或断开。要改采样率、增益或 PPM，请先断开；接收中的频率调谐可直接使用。

网络线程处理 DNS、`RTL0` 握手和无符号 8 位交错 IQ；握手/数据超时或断线会显示原因，缓冲区溢出计入“丢样”。
标准 `rtl_tcp` 的 `0x04` 以有符号的十分之一 dB 解释增益参数。E4000 和 FC0012 等调谐器有负增益档位。
界面显示请求值。`rtl_tcp` 没有参数确认或精确的调谐样本边界，实际增益和有效范围由服务器及接收机决定。
### SpyServer 与 RFSPACE

- **Airspy SpyServer** 默认端口为 `5555`。可选择 8 位无符号、16 位整数、24 位整数或 32 位浮点 IQ，并设置抽取和远端增益档。连接后显示设备和协商的格式、采样率、抽取及控制权限。共享模式下，VFO 可在收到的 IQ 窗口内调谐，采样中心跟随服务器。离线保存保留带宽和偏移，连接后按协商出的采样窗口调整。
- **RFSPACE 网络电台** 默认端口为 `50000`。可设 IQ 采样率、16 / 24 位和 0 / −10 / −20 / −30 dB 衰减。最低为 32,000 Sa/s，24 位最高 1,333,333 Sa/s，16 位最高 2,000,000 Sa/s。超过 24 位上限会自动切到 16 位。设备通过 TCP 确认采样率与中心频率，通过 UDP 发送样本。启用同端口的本机 UDP 接收，并检查电台的 UDP 目标地址与防火墙。页面报告序号缺口计数。

RTL-TCP、SpyServer 和 RFSPACE 的解析和连接生命周期已用本机模拟服务验证。这三种网络接收入口仍待对应服务器与实机联调。

实现对照了本机 SDR# 的前端及 SDR++ 对应源模块。设备和协议细节也核对了上游资料。 [libairspy](https://github.com/airspy/airspyone_host) · [SoapyAirspy](https://github.com/pothosware/SoapyAirspy) · [SpyVerter R2](https://airspy.com/spyverter-r2/) · [RFSPACE NetSDR 接口规范](https://moetronix.com/files/NetSdrInterfaceSpec105.pdf) · [rtl_tcp](https://github.com/osmocom/rtl-sdr/blob/master/src/rtl_tcp.c)

## 调谐与频谱操作

一个接收窗口有一组 A–P 的 VFO。要同时接收另一个采样窗口，在左侧接收面板的 **多路 VFO → 新建独立接收窗口** 中新建 RX2，并在 RX2 选择信号源。每个窗口有自己的采样中心、接收链和录制控制，每个进程合计可打开八个窗口（主窗口 RX1 加 RX2–RX8）。

左侧采样中心和顶栏活动 VFO 都按 Hz 分组显示。点击某位数字的上半格加一个该位单位，下半格减一个，悬停时高亮当前半格。滚轮作用于指针所在数位。`0.100.025.000 Hz` 中，点击 `025` 的末位改变 1 kHz，点击最右一位改变 1 Hz。点击 `Hz`、右键或用 Tab 聚焦可以键入完整频率，Enter 应用，Esc 取消。
输入支持 `Hz`、`kHz`、`MHz`、`GHz`，例如 `100.025 MHz`、`125 kHz`、`6000 Hz`。无单位的小于 10000 的数值按 MHz 解释，较大的数值按 Hz 解释。

接收频率是当前解调通道，中心频率是整个 IQ 采样窗口的中心。硬件调谐目标超出当前窗口时会自动重调中心；
演示默认启用“自由调谐”，接收频率超出采样窗口时会移动采样中心，窗口内可见的演示台随之变化。文件回放仍限制在文件真实的 IQ 覆盖范围。
IQ 录制期间可调整中心频率和设备支持的 PPM 校正。首次收到新设置下的样本时程序自动分卷。窗口内仅改变 VFO 频率时继续写入当前卷。

“带宽”控制 VFO 的解调滤波器，A、B 两路的上限均为实际输入采样率的 **80%**。240 kSa/s 输入最多设为 192 kHz，2.4 MSa/s 输入最多设为 1.92 MHz。降低采样率或切换到更窄的文件时，通带会随实际输入范围收缩。SpyServer 和使用设备默认速率的 AOR IQ 在确认速率后再调整。

“跨度”控制屏幕可见频率范围。新配置默认以采样中心为中点，总共显示 **8 MHz**（左右各 4 MHz）。输入宽于 8 MHz 时，总览显示完整采样窗口。超出 IQ 覆盖的区域标为“未采样”，频谱和瀑布只绘制采集到的数据。已有配置会恢复保存的缩放，可以点“总览”或将缩放滑杆拖到最左端切换。

新配置默认只启用 VFO A。在左侧“接收通道”添加或移除 VFO，在顶栏选择要调谐的通道。A–P 共享同一 I/Q 采样窗口，各自保留频率、模式、带宽和音量。音频录制默认只列 VFO A。添加通道后可选择任一已创建的 VFO 或全部通道混音，按静噪分段录音时可选择单个通道。

| 操作 | 效果 |
| --- | --- |
| 在采样区域内单击或拖动 | 按当前步进调谐，拖动通带边缘可改带宽 |
| 普通滚轮 | 按当前步进调谐 |
| Shift + 滚轮 | 按当前步进的 10 倍调谐 |
| 右键或中键拖动 | 平移显示范围 |
| Ctrl + 滚轮 | 围绕鼠标位置缩放 |
| “缩放”滑杆 | 从最左端的总览连续放大至 32 倍（相对于 IQ 全宽） |
| “跨度”输入框及其 `−` / `+` 按钮 | 以 Hz 调整显示宽度，最窄为采样率的 1/32，最宽为总览跨度 |
| “总览” / “全宽” | “总览”回到最宽显示范围，“全宽”只显示实际 IQ 采样窗口。窗口较窄时可用滑杆最左端回到总览 |
| 双击采样区或点“居中” | 在可平移范围内将当前通道置于视图中心 |
| 双击“未采样”区域 | VFO A 开启自由调谐、允许改变采样中心时，调谐到该位置 |
| 拖动频谱与瀑布之间的分隔线 | 调整两者高度比例 |
| `Ctrl+O` | 载入 IQ WAV |
| `Ctrl+L` | 打开接收频率输入 |
| `F5` | 开始/停止接收 |

显示设置可调整 FFT 点数、平滑、dB 上下限、色表、峰值保持与清除。频谱与瀑布可独立选择 1–120 帧/秒或行/秒的上限，滑块最右端为「不限」，也是默认设置。瀑布可暂停，在不限时随新频谱数据写行，时间轴根据收到的行和采样时间估算。
新配置默认使用彩色频谱填充，可在工具栏切换到单色。瀑布色阶默认跟随频谱电平范围。在“设置 → 显示 → 瀑布”启用“独立瀑布色阶”，可单独设置色阶上下限，已有瀑布历史也会按新色阶着色。
缩放改变可视范围，FFT 点数决定频率 bin 的宽度；放大视图不会扩大实际接收带宽。
频谱纵轴默认使用 dBFS。启用手动偏移时可按用户输入的固定偏移显示 `dBm*`。顶部信道功率表支持按设备、频率与增益选择校准曲线。

### 设备电平与频率校准

1. 接入已知输入电平的稳定载波。选择实际 USB 接收机，关闭调谐器 AGC 和 RTL 数字 AGC，使用固定采样率与前端设置，让载波落在活动 VFO 通带的平坦部分。
2. 在 **设置 → 频谱 / 瀑布 → 电平标尺** 启用“使用校准后的 dBm 标尺”和“信道功率使用设备校准曲线”。输入接收机天线口处的已知 dBm，点击“测量参考点”。每点测量约 2.5 秒，在解调和 IF 均衡前对信道线性功率取平均。改频、改增益、停收或丢样会中断测量。
3. 在工作频段的两端及常用增益档重复测量。设置页列出每点的频率、增益轴和偏移。仪表先在同一增益档沿频率插值，再在包围当前增益的两档间插值。设备、采样率和前端配置须匹配。没有包围点时顶部仪表回到 dBFS，曲线模式下频谱纵轴仍显示 dBFS。参考点随配置保存，同频同档重测会替换该点。

RTL-SDR 的频率校准工具支持已知频率的独立连续载波。停止正在使用 USB 的接收进程，按实际频标填写 `--reference-hz`。工具在两个采样中心实测驱动的 PPM 变化方向与斜率，然后回测候选整数 PPM，结束时还原测试前的值。只有报告含 `verified_ppm` 时，再把该值填入设备面板的 PPM。以下 100 MHz 仅为接入相应频标时的命令示例。

```powershell
python -m pip install numpy
python tools/rtl_carrier_calibration.py --reference-hz 100000000 --gain-db 19.7 --output build/ppm.json
```

## 广播与噪声处理

WFM 根据 19 kHz 导频恢复 38 kHz 副载波，分离左右声道后分别低通和去加重。
没有可靠导频时自动渐变到单声道；可强制关闭立体声，并选择 50 或 75 µs 去加重。
RDS 默认关闭。除 PI、PTY、TP、PS 和 RadioText 外，可读 FM 备频 AF、交通通告 TA、4A 时钟 CT 与部分 14A/14B EON 信息；取决于广播实际发送的组。在 WFM 的 RDS 设置中可开启 **弱信号时验证并跟随 RDS 备频**。单路空闲接收时短暂试调，PI 与原台一致且电平改善才保留，否则返回原频。扫描、录制和多 VFO 时会暂停试频。NFM 支持按指定 CTCSS 音调或 DCS 码（含极性）开门，不会代替 RF 静噪。

CW 频移可在 100–3000 Hz 内调节接收音调，默认 700 Hz。
AM 的“锁定载波”启用载波锁相环和同步检波；“粘滞锁定”在短时载波消失时保留已估计的频率。
“抗衰落”启用同步检波并用有界增益补偿缓慢的电平变化。这些是本项目的算法实现，
不保证与 SDR# 的同名功能完全一致，也不能恢复完全丢失的边带或替代多径均衡。

RAW 模式将调谐、滤波后的复数基带重采样为 48 kHz，左声道为 I，右声道为 Q，
保留两路差异并绕过解调器内的去加重、直流阻断和音频降噪/notch。
RAW 接收时旁路音频插件，仍经过静噪、VFO 混音和监听音量流程，不能替代源采样率的 IQ 录制。

“设置 → 音频 → 噪声处理”分别提供基带和音频脉冲消隐，两者均可调整门限、脉冲宽度与检测窗口。自适应谱降噪可选强度预设或连续调节，使用 512 点 STFT、语音存在加权噪声估计、判决导向维纳增益及立体声共享的重叠相加，增加约 10.7 ms 延迟。

### FFT 分析与中频处理

在“更多 → 信号工具”或按 **Ctrl+Shift+T** 打开工具窗口，在左侧选择分析或中频处理功能。窗口内可切换活动 VFO，各 VFO 独立保存中频处理参数，各项处理默认关闭。带测量点的页面可通过 **分析输入** 订阅同一窗口另一 VFO 的数据，该选择逐 VFO 保存。订阅改变分析器显示，解调输入和混音路由各自独立。

| 工具 | 用途 |
| --- | --- |
| 微调谐器 | 查看调谐点两侧各 30 Hz 的窄带频谱、峰值偏移和当前频率。稳定载波可用“调至峰值”微调。 |
| 信号诊断 | 在通道滤波前、IF 处理前后、解调音频和 WFM 复合基带之间选择测量点。按窗口内样本的线性功率求均值，可获取参考、读取相对 dB 并重置。 |
| 音频 / 中频 / FM MPX 频谱 | 音频显示 48 kHz 立体声的中置声道。中频保留正负频率，可切换处理前后，独立设置通带两端。MPX 取自 WFM 鉴频后、立体声及 RDS 解码前。 |
| SNR 记录器 | 固定记录启动时所选的 VFO。CSV 保存在录制目录，包含 UTC、经过时间、VFO、频率、带宽、估计 SNR 和有效标志。图上显示最近 300 条。关闭窗口可继续记录，停止接收会关闭文件。算法用通带两侧的噪声谱估算等带宽噪声，频带拥挤时可能有偏差，没有足够参考时保留空值。 |
| IF 多陷波 | 每个 VFO 可配置 8 项有符号偏移、宽度和深度。可跟随 VFO 或锁定绝对射频，使用单边或镜像陷波，并在主频谱标出位置。 |
| IF 降噪 / 噪声抑制器 | 降噪使用复数中频谱门，中波、语音和数据各有门限预设。脉冲消隐独立设置相对门限、脉宽和检测时间。 |
| AM / FM 同频干扰消除器 | AM 使用载波相位估计重建并扣除同相调制成分，支持保留载波和自动跟踪。FM 估计选定频带内占主导的恒包络信号并扣除。先把估计中心对准干扰台，再调整带宽、相位或强度。完全重叠、等强的信号仍可能一起衰减。 |

音频 notch 可设置中心和带宽，用于抑制固定音调。在 **设置 → 音频 → 噪声处理** 可以启用 **FM 多径均衡（NFM / WFM）**。均衡器在鉴频前用 16 个延迟抽头自适应补偿反射回波，切换频率、模式、带宽或开关后重新收敛。

**更多 → 信号工具 → 射频指标** 显示活动 VFO 的占用带宽、分类特征评分和匹配的业务标签。候选包括稳定窄载波、AM、FM、2-FSK、BPSK、QPSK、8-PSK 和 16-QAM。它是基于特征的调制建议，不是对任意信号可靠的通用 AMC。重叠信号、短突发或低信噪比可能显示“信息不足”。同一窗口的“S 表与功率历史”显示最近 60 秒的信道 dBFS；启用功率参考后才显示 S0–S9+ 刻度。可拖动频谱通带中心调谐，或用 M1/M2 读取 Δf 和相对 ΔdB。冻结后用左右箭头回看主频谱历史（最多 256 帧、96 MiB），也可用瀑布双游标测量行间 Δt。比特切片器对冻结 IQ 给出循环前缀 OFDM 的子载波间隔、突发重复周期、相位跳变时钟候选。后者可提示过采样直接序列信号的码片率，取决于实际波形和信噪比。

## 音频、IQ 与音频录制

每路可按通道电平（dBFS）或估计 SNR（dB）静噪。关闭静噪后保留门限。
在“设置 → 音频”可刷新声卡列表，选择系统默认输出或指定设备。切换声卡前请先停止接收。
监听可选混音或任一已创建的 VFO。VFO B 关闭时，B 路监听静音。监听音量与静音使用约 5 ms 渐变，单位增益会恢复监听电平为 1 倍。还可设置输出延迟、声像和音频滤波。
内置 AGC 默认关闭。启用后各 VFO 分别维护增益状态，使用设置中的门限、衰减时间和保持开关。衰减可选快（100 ms）、中（500 ms）、慢（1500 ms），也可直接输入 20–5000 ms。用“学习门限”可从当前活动通道估算门限。

“设置 → 音频”中的“音频滤波”默认按模式选择通带。启用“自定义音频通带”可以分别指定高通和低通截止频率。

“IQ 录制”保存源采样率的 I/Q。启用的去直流、输入 I/Q 校正与频谱反转会先作用于样本，
解调模式、监听音量和静音不影响它。要保留未经输入处理的样本，请关闭这些输入处理选项。
在“设置 → 录制”可独立选择混音或某个 VFO。开始 B 路录音前须启用 VFO B，关闭 VFO B 会结束进行中的 B 路录音。录制期间锁定录音通道。
单路录制取所选 VFO 的解调、静噪及已启用的音频处理输出。混音在这个基础上还会应用已启用的混音插件，已打开内置 AGC 时会跳过示例 AGC 插件。RAW 模式保留 I/Q 两路并旁路音频插件。
各路由统一清理非有限样本并限幅到 ±1。监听音量、声像和静音独立于录制。音频 WAV 为 48 kHz，可选单声道或立体声，以及 PCM8、PCM16 或 Float32。IQ WAV/RF64 和 SigMF 都可选 Float32、Int16 或 UInt8，按 I/Q 交错写盘。10 MSa/s 下有效载荷分别约为 80、40 和 20 MB/s。整数格式包含量化，默认 Float32。IQ 与音频录制可以同时开启。
在录制设置中可查看已写入字节数、时长和写盘丢帧。IQ 可设置自动停止时长，再选择延时启动。定时触发时需要信号源已接收 IQ。
音频录制始终标记为音频，包括在 RAW 模式下录制的 48 kHz 输出；需要可直接回放的射频 IQ 文件时使用“IQ 录制”。

默认保存目录为系统“文档”目录下的 `SDRX Recordings`，可在设置页选择目录，或修改 TOML 根字段 `recording_directory`。
界面“录制目录”按钮可打开该目录。文件名包含 UTC 时间与开始时的接收频率，不覆盖已有文件。

停止接收、更换信号源或重建采样率会结束录制；修改当前窗口内的通道、解调、FFT、音量不会关闭文件。
小文件保存为标准 RIFF，超出 RIFF 长度范围时，收尾自动升级为 RF64/ds64，解除约 4 GiB 上限。
RF64 支持 64 位长度与回放定位；设置中可选按大小自动分卷（MiB），0 表示不限文件大小，IQ 录制仍会按射频参数或设备时间的变化分卷。
新卷使用 `.part002.wav` 等文件名，按完整采样帧分割，遇到重名会停止并报错，避免覆盖已有数据。
默认生成每卷 `.wav.json`，包括采样率、起始中心/PPM、卷起始样本、完成状态、丢帧及接收参数请求记录。
IQ 的 JSON 额外包含布尔值 `iq_correction` 与 `invert_spectrum`，记录本次写盘前的实际输入处理开关；音频 JSON 不写这两个字段。
每卷 IQ WAV/RF64 同时将它们保存在 `sdrx` 块中，关闭 JSON 或只拷贝 WAV 也能读取。旧版仍能读出块开头的中心频率。
这些状态不是回放命令，也不推断被导入样本在本次录制前的处理历史。JSON 不是 SigMF 数据集；接收参数请求事件仍使用入队样本序号。
仍需文件系统和磁盘吞吐支持相应采样率。
每卷 IQ 的 `sdrf` 块另存起始样本和 PPM。启用 JSON 时，`sample_start`、`center_frequency_hz` 和 `frequency_correction_ppm` 标出各卷对应的实际读块边界。SoapySDR 返回有效设备时间戳时，`rf_block_time_ns` 保存读块首个输出样本对应的设备时间（纳秒）。软件抽取时会补偿抽取相位和 FIR 群延迟。`rf_block_sample_offset` 是卷首相对该读块的输出帧数，除以输出采样率得到秒数，加到块首时间即可定位卷首。设备时间发生跳变、出现或消失时也会分卷。没有设备时间的卷仍保存样本序号，JSON 时间字段为 `null`。这些时间定位采样块，前端的模拟稳定时间取决于设备。

## 频率管理与扫描

点底部“频率”打开管理器，可搜索名称、分组、频率或模式，按分组或收藏筛选。每条记录可编辑频率、调谐偏移、模式、带宽和台标可见性，最多 1000 项。调用与扫描使用频率加偏移。
可导入和导出 JSON 或 UTF-8 CSV。导入会在整批校验成功后追加到现有记录。CSV 首行为列名，至少包含 `name,frequency`。可选列为 `mode,bandwidth,group,offsetHz,favorite,showOnSpectrum`，频率、带宽和偏移均以 Hz 为单位。带逗号或换行的名称用双引号包围，字段内的双引号写成两个。
可导入的 JSON 对象示例：

```json
{
  "format": "SDRX memories",
  "version": 1,
  "bookmarks": [
    {"name": "演示 NFM", "frequency": 100025000, "mode": "NFM", "bandwidth": 12500}
  ]
}
```

“扫描”打开设置，可选择轮巡收藏，或指定起始/结束频率和步进（最多 100000 个点）。
每点驻留可设 20–10,000 ms，信号消失后再等 0–30,000 ms。两项默认值分别为 900 和 2,700 ms，最长保持可设 1–120 秒。静噪打开即保持，实际速度取决于接收机换频、测量数据和信号状态。
最长保持包含间歇信号和释放等待，门限过低也不会永久停住；可随时点击“跳过”。
可按电平或 SNR 设静噪。频段扫描可选频谱快跳，利用当前采样窗中的新频谱略过空信道。开启识别联动后，开门且有足够置信度的 AM、FM 或 CW 才临时切换解调，下一点恢复基础模式。收藏扫描沿用各条收藏的预设。
演示与文件扫描只覆盖已有 IQ 范围，越界收藏会跳过，越界频段设置会拒绝。
勾选“发现信号时停止扫描并录制 I/Q”后，命中即停扫并开始录制。手动启动的 IQ 或音频录制可以随扫描继续，中心改变时 IQ 自动分卷。
范围、模式、最长保持、驻留、挂起、快跳、模式联动及排除频率均随配置保存。排除列表可输入 Hz 或带单位的频率，最多 1,024 项。

## CAT 串口控制

在“设置 → 设备与高级”选择 COM 口并连接。外部控制软件可按 Kenwood TS-2000 的接收命令子集配置串口，参数为 19200 baud、8N1、无流控。支持读取和设置 A/B 频率、读取和切换活动 VFO 与模式。
同机软件可通过一对虚拟串口连接。命令解析已用测试覆盖，系统串口与第三方控制程序的联调仍待验证。

## 安装与启动

在 [SDRX 1.2.0 发布页](https://github.com/huskyyy177/SDRX/releases/tag/v1.2.0) 下载 [Windows x64 便携包](https://github.com/huskyyy177/SDRX/releases/download/v1.2.0/SDRX-1.2.0-x64-portable.zip)。解压到新目录，打开其中的 `sdrx.exe`。同目录的 `.sha256` 文件可与 PowerShell 的 `Get-FileHash -Algorithm SHA256` 输出核对。若要用独立配置试运行，可在解压目录执行 `.\sdrx.exe --config-dir .\profile`。

## 构建与启动

需要 CMake ≥ 3.24、Visual Studio 2022 C++ 工具链、Qt 6.8 或更高版本及 ShaderTools、LinguistTools。
当前本机 preset 使用以下路径：

- Qt 6.8.3 MSVC 2022 x64：`D:\Qt\6.8.3\msvc2022_64`。
- vcpkg：`D:\vcpkg`；依赖由 manifest 管理，包括 SoapySDR、miniaudio、PFFFT、xsimd、gRPC / Protobuf、IXWebSocket、spdlog、toml++ 和 Catch2。
- Visual Studio 2022 x64，当前开发环境为 MSVC 14.44、Windows SDK 10.0.26100。

在项目根目录的 PowerShell 中执行：

```powershell
cmake --preset msvc
cmake --build --preset release
.\build\bin\Release\sdrx.exe
```

双击源码根目录的 `SDRX.cmd` 可启动 Release 构建或已解压的本版便携程序。只有 ZIP 时会在资源管理器中选中它。Release 默认在编译器支持时启用 IPO，可用 `-DSDRX_RELEASE_IPO=OFF` 关闭。`cmake --build --preset release --target sdrx_spectrum_bench` 可生成不随安装包分发的频谱基准工具。

制作安装包需 Inno Setup 编译器及简体中文语言文件。构建 Release 后，将运行文件安装到新的空暂存目录，再编译安装脚本：

```powershell
$stage = Join-Path (Resolve-Path build) ("setup-" + [guid]::NewGuid())
cmake --install build --config Release --component Runtime --prefix $stage
ISCC.exe "/DPayloadDir=$stage" build/SDRX.iss
```

Windows 暂存目录同时包含接收机协议 `api/receiver.proto` 和 `tools/rtl_carrier_calibration.py`。工作区已部署 SoapyRTLSDR 时，安装步骤将其放入应用目录下对应 ABI 的 `lib/SoapySDR/modules*`。也可在配置时通过 `SDRX_RTLSDR_MODULE` 指定模块文件，并把匹配的 librtlsdr 与 libusb DLL 放在 Release 主程序旁。
清空 `build` 后，如需重建与本版发行物相同的 Windows **Release** 可选运行库组合，可先运行 `./tools/restore_release_inputs.ps1 -RuntimeDir "$env:LOCALAPPDATA/Programs/SDRX"`，再 `cmake --preset msvc`。参数也接受便携包的完整解压目录。脚本不覆盖已有的不同文件，不复制主程序或用户配置；Debug 版 Qt Multimedia 仍需匹配的 Debug 套件。
构建会复制内置 IQ 文件、Qt 运行时、依赖 DLL 和示例插件。`debug` preset 可用于 Debug 构建。
迁移机器时，调整 `CMakePresets.json` 中的 vcpkg 与 Qt 路径，或显式传入相应 CMake 路径。

CMake 选项 `SDRX_BUILD_TESTS`、`SDRX_WITH_SOAPY`、`SDRX_WITH_LIQUID`、`SDRX_DEPLOY_QT` 默认开启。
`SDRX_WITH_SOAPY=OFF` 或未找到 SoapySDR 库时，演示与文件回放仍可用，硬件源会报告不可用。
例如关闭硬件支持：

```powershell
cmake --preset msvc -DSDRX_WITH_SOAPY=OFF
cmake --build --preset release
```

### 可选数字语音编解码器

以下命令从固定 Git 提交构建 Codec2、DSDcc、mbelib 和 libm17。编译需要 Git、MinGW-w64 GCC/G++、CMake 和 Ninja。两个脚本均接受 `-MingwBin`，默认目录为 `D:/mingw64/bin`。

```powershell
.\tools\build_codec2.ps1
.\tools\build_voice_codecs.ps1
cmake --preset msvc
cmake --build --preset release --target sdrx_tests
$env:SDRX_DSD_FIXTURES = (Resolve-Path 'build/native-voice-src/dsdcc/samples').Path
ctest --preset release --output-on-failure
```

工作台根据已部署的库启用 FreeDV 1600/700D、M17 收发和 DMR、D-Star、dPMR、YSF、NXDN 接收。CMake 将库和许可文本复制到程序目录。其余收发模块也可以单独构建使用。

Angel61 WB 使用 `python tools/build_opus.py` 构建的 Opus 1.5.2。`python tools/install_receiver_codecs.py` 可部署寻呼、VDL-2、HFDL 和 P25/NXDN 的独立接收程序，可单独指定 `pager`、`vdl2`、`hfdl` 或 `p25`。`p25` 包含 DSD-FME，NXDN48 和 NXDN96 优先使用它，只有 DSDcc 时沿用该后端。VDL-2 的 Windows 构建使用二进制 I/Q 输入。运行这些脚本后重新执行 `cmake --preset msvc` 和 Release 构建。发行验收使用了七组可选回归输入，所需样本、环境变量和复测命令见[测试素材说明](tests/data/README.md)。

电视播放使用与 Qt 主程序匹配的 Qt Multimedia QML 模块和 FFmpeg 后端。使用私有 Qt 套件时通过 `SDRX_MEDIA_PREFIX` 指定目录，默认 `build/qt-media`。部署后可在程序旁的 `qml/QtMultimedia` 和 `multimedia` 找到相应模块。读取 EPG 与录制 MPEG-TS 独立于视频播放。

### 可选 liquid-dsp 后端

Windows/MSVC 构建通过 C 指针接口加载固定版本 liquid-dsp 1.8.3，避免跨工具链传递按值复数。
构建脚本固定 upstream 提交 `10041f70cebbe3b97887e75bb41e48b73dda1b23`，使用 MinGW 的 GCC/CMake/Make，
并带 Windows 计时兼容代码。依赖 Git 和联网下载；本机 MinGW 位于 `D:/mingw64/bin`：

```powershell
.\tools\build_liquid.ps1 -MingwBin D:/mingw64/bin
cmake --preset msvc
cmake --build --preset release
```

脚本生成 `build/liquid/install/bin/libliquid.dll` 和许可文本；CMake 会把它们部署到可执行文件旁。
自定义目录可通过 `-DSDRX_LIQUID_DLL=<绝对路径>` 指定。DLL 缺失或版本不匹配时使用自写 FM，并在诊断页说明。
`SDRX_WITH_LIQUID=OFF` 完全禁用加载，即使程序目录已有 DLL。当前此加载集成面向 Windows。
生产接收链在支持 AVX2 时使用内置向量鉴频。其它 CPU 可使用已加载的 liquid-dsp 解调 NFM/WFM，缺少 DLL 时使用内置标量鉴频。

## 测试与诊断

```powershell
ctest --preset release
```

默认包含 Catch2 核心测试、`sdrx --self-test -platform offscreen` 控制器检查，以及原生工作台和接收设置的两组离屏界面回归。接收设置测试覆盖中英文、100% 和 150% 缩放、选项文字宽度与独立接收窗口。
核心测试覆盖 FFT、滤波/重采样、七种解调、WAV 解析和回放、录制、源异常与安全停止、配置保护、插件等。
新增覆盖高比例重采样混叠抑制/分块样本数、SIMD 尾部与非对称 FIR、IQ 起录竞争、录制中跳转保护、
RF64 头部/大文件定位、设备能力和设置读回、扫描保持时限及切源后的视图边界。
控制器检查不加载 QML、不启动声音，并使用临时配置。

可单独运行并把报告放入指定目录：

```powershell
$checkDir = Join-Path $PWD "build\controller-check"
$check = Start-Process .\build\bin\Release\sdrx.exe -ArgumentList ("--self-test --config-dir `"{0}`" -platform offscreen" -f $checkDir) -Wait -PassThru
$check.ExitCode
```

GUI 自动冒烟检查在静音模式下切换演示、回放、窗口尺寸和硬件状态，检查录制并保存截图。
退出码 0 表示通过。输出包含 `ui-report.json`、界面截图和录音文件。
此检查单独运行，不属于默认 CTest；当前还验证设置缩放、双 VFO、RAW 导入及频段表导入/导出/清空：

```powershell
$smokeDir = Join-Path $PWD "build\ui-smoke"
$smoke = Start-Process .\build\bin\Release\sdrx.exe -ArgumentList ("--smoke-test `"{0}`"" -f $smokeDir) -Wait -PassThru
$smoke.ExitCode
```

程序还支持 `--config-dir <目录>` 隔离配置与日志，以及 `--verbose` 增加日志。
诊断页分别显示解调 DSP 与频谱 FFT 的线程忙时占比，每项以该线程的测量时长为 100%。还能查看 FFT 帧率、丢样、音频欠载、音频错误和混音插件链状态。
通过自动测试并不代表设备驱动、天线环境或实际接收效果已经过真机验证。

内置 IQ 文件可重新生成：

```powershell
python tools/gen_demo_iq.py demo/demo_nfm_240k.wav
```

黄金频谱位于 `tests/data/golden_demo_nfm_spectrum.csv`；缺失时相应测试会跳过。
只有确认 DSP 或参考录音的预期变化后才更新黄金文件：

```powershell
$env:SDRX_UPDATE_GOLDEN = "1"
.\build\bin\Release\sdrx_tests.exe "[golden]"
Remove-Item Env:SDRX_UPDATE_GOLDEN
```

## 配置与插件

通常配置路径为 `%LOCALAPPDATA%\SDRX\SDRX\config.toml`，日志位于对应的 `logs\sdrx.log`。
实际路径以诊断页为准，`--config-dir` 可改变位置。配置版本为 `schema_version = 3`。旧配置中两项刷新率均为默认的 30 时，升级后切换为不限。
旧版本迁移前会创建 `.vN.bak` 备份；无法解析或来自未来版本的配置会保留原文件，不由当前程序覆盖。
保存采用原子替换，并保留未知字段。

示例片段：

```toml
schema_version = 3
recording_directory = "D:/SDRX Recordings"
frequency_step = 1000.0

[source]
type = "demo"  # demo | wav | raw | sigmf | sdriq | soapy
center_frequency = 100000000.0
sample_rate = 240000.0
direct_sampling = 0  # 0 正交，1 直接 I，2 直接 Q；须驱动支持
rtl_agc = false
offset_tuning = false
bias_tee = false
frequency_shift_enabled = false
frequency_shift_hz = 0.0
iq_correction = false
invert_spectrum = false

[demod]
mode = "NFM"   # NFM | AM | WFM | USB | LSB | CW | DSB | RAW
offset_hz = 25000.0
bandwidth_hz = 12500.0
cw_shift_hz = 700.0
anti_fading = false
lock_carrier = false
sticky_lock = false

[display]
theme = "dark"  # dark 或 light
accent_color = ""  # 空字符串使用主题色，或输入 #RRGGBB
font_family = ""  # 空字符串表示自动；也可填写已安装的字体族
ui_scale = 1.0
color_trace = true  # 频谱填充，与瀑布色表无关
fft_overlap_percent = 0.0  # 主频谱重叠率，0–95%
spectrum_rate = 0.0  # 0 为不限，1–120 为帧/秒上限
waterfall_rate = 0.0  # 0 为不限，1–120 为行/秒上限

[audio]
volume = 0.7
squelch_db = -95.0
squelch_enabled = true
muted = false
agc_enabled = false
plugins_enabled = false
deemphasis = true
```

插件接口定义在 `src/plugin/PluginApi.h`，提供混音音频处理、通道解码、可串联的 IF 处理器与自定义解调器四类能力。原生 `cw_decoder` 示例从每路 CW 的 IF 独立识别莫尔斯键控。
插件通过版本化 C ABI 协商。随附 `demo_agc`、`cw_decoder`、`dtmf_monitor`、`burst_statistics` 和注册 `X-ENVELOPE` 解调模式的 `envelope_demod`。安装目录 `sdk` 含头文件、可独立构建的示例及说明；源码树见 [SDK 指南](plugins/SDK.md)。突发统计不鉴定流星或发射源。
在“设置 → 音频”中打开“启用混音音频插件”，混音监听和混音录音就会经过插件链。新配置默认关闭，旧配置沿用原来音频 AGC 对应的插件链状态。升级后两个开关独立保存。
内置 AGC 关闭时，`demo_agc` 可以作为混音 AGC 使用。打开内置 AGC 时仅旁路这个示例，其他混音插件照常运行。单声道插件处理立体声中置分量，再保留左右差分还原立体声。
Windows 将原生 ABI 插件装入一个共用的辅助进程。该进程退出或回调超时会旁路原生插件，内置解调可继续接收。VST3 在主进程中运行。辅助进程以当前用户权限运行，请只加载可信插件。

## 已知限制

- SoapySDR 的 RTL-SDR USB 入口已用 FC0013 验证。各设备族需要对应的 Soapy 模块和底层驱动。见 [接收实测](VALIDATION.md#fc0013-usb)。
- FC0013 的实播导频、弱信号锁定、通带内窄线、录音叠加回波和同频干扰均有开关对照。均衡器在不同实播录音上有增益也有损失。RDS 仍属实验功能。[逐频点结果](VALIDATION.md#fc0013-ab)
- AM 同步检波已用实录短波底噪叠加受控节目、衰落和干扰验证。现场两条可重复窄线均缺少可确认的节目边带。
- IQ 自动校正假设统计上的 I/Q 功率平衡、互不相关；刻意不对称的基带或中心载波可能不满足该假设，校正默认关闭。
- **设置 → 音频 → 打开 SDR# 旧版面板** 可选择可信的 .NET Framework WinForms 插件 DLL 及其配套 `SDRSharp.Common.dll` 目录。独立 x64/x86 桥支持频率、模式和带宽等控制。已验证旧版 Frequency Manager。要求 IQ/DSP 流钩子、新版 .NET 宿主或专有 UI 的插件超出此接口范围。
- 无标记立体声 WAV 的样本可能同时符合音频和 IQ 特征。程序给出识别结果，歧义文件保留手动确认入口。
- 设备提供有效采样时间时可定位到录制的读块。硬件调谐和稳定的准确时刻需要设备本身提供对应信息。
- SigMF 回放按所选通道、采集段工作。实数数据、采集段内变速率和未实现的必需扩展会给出错误说明。
- 绝对 dBm 要用已知输入电平建立参考点，绝对 PPM 要用已知频率的独立载波。此次 FC0013 天线测试得到相对增益扫描，绝对灵敏度仍待标定。
- 同一采样流中的 VFO 只能接收它覆盖的频率。需要同时接收不同频段时，在“多路 VFO”下选择“新建独立接收窗口”，为新窗口选择另一台设备、网络流、文件或演示源。各窗口分别保存配置，每组 VFO 独立混音。
- SoapyRemote、厂商 AOR IQ DLL 和 FUNcube HID 尚待设备联调。RTL-TCP、SpyServer 与 RFSPACE 已通过本机模拟协议回归。
- 支持配置高采样率不等于保证任意设备、带宽和磁盘下都能实时处理，需观察诊断页的负载/丢样。

## 源码与依赖

`src/core` 管理信号源、引擎与录制，`src/dsp` 实现信号处理，`src/audio` 管理监听输出，
`src/app` 管理应用状态，`src/ui` 与 `qml` 提供界面和 GPU 显示，`tests` 保存回归测试。
项目名和界面名称仍可调整。

依赖许可包括 Qt 6（LGPLv3/商业许可）、SoapySDR（BSL-1.0）、spdlog（MIT）、toml++（MIT）、
miniaudio（MIT-0）、Catch2（BSL-1.0）和可选 liquid-dsp（MIT）；分发时应核对各依赖随附的许可文本。
