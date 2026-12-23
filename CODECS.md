# SDRX 2.0.0 接收模块与组件清单

在“无线电工作台”中选择模块，先检查**有效复采样率**。硬件抽取后的速率必须满足下表，整个通带还要落在可用频带内。带宽为名义值，实际要求随参数变化。表中 Hz 与 Sa/s 均为十进制。列表来自 [rxModules](src/radio/NativeChannel.h)，运行时只列出具备相应组件的模块。

## 读数的含义

- 工作台显示本次会话的结果数。报文类以解出的报文计数。语音、图像、授时、观测与 TS 模块分别按音频块或帧、图像或行、授时事件、观测记录和传输包等计数。文件与 AFC 模块应检查写入状态或频差。不同类型的计数不能直接相加。
- Mode S 与 LoRa 另报被拒的候选帧。噪声、同步失败及错误候选均可能导致丢弃。未提供拒收计数的后端不具备推算误帧率的依据。只有已知发送比特和对齐条件时才能计算 BER。工作台另有误包率实验。
- Mode S 可接收 DF11、DF17 和 DF18 CF0。DF4/5/20/21 仅在地址与近期有效目标相符时采用。地面 CPR 需要参考经纬度，不能由单站盲猜象限。表中采样率不代表调谐器能覆盖 1090 MHz。
- LoRa 接收支持显式头、CRC、SF7–12、编码率 4/5 至 4/8。125、250、500 kHz 带宽分别要求 192、384、768 kSa/s。发射面板使用既有 SF7 方案。未验证与 ChirpChat 互通。
- DVB-T/T2 的有效速率至少为所选带宽的 1.25 倍，DVB-S/S2 至少为符号率的 2 倍。表内为模块标称值。窄带模式还需遵守设备允许的速率和转换条件。

## 接收矩阵

| ID | 模式 | 名义带宽 Hz | 最低 Sa/s | 组件 |
| --- | --- | ---: | ---: | --- |
| rtty | RTTY · ITA2 | 1,200 | 24,000 | 内置 |
| ax25 | AX.25 / APRS · Bell 202 | 12,500 | 24,000 | 内置 |
| ais | AIS · 9 600 Bd | 24,000 | 48,000 | 内置 |
| adsb | ADS-B · 1090ES | 1,600,000 | 2,000,000 | 内置 |
| dv1600 | FreeDV 1600 | 6,500 | 24,000 | Codec2 |
| dv700 | FreeDV 700D | 6,500 | 24,000 | Codec2 |
| angel61 | Angel61 · WB Opus 18.4k | 13,000 | 48,000 | Opus |
| m17 | M17 · Codec2 3200 | 12,500 | 24,000 | Codec2 |
| dmr | DMR / MOTOTRBO | 12,500 | 24,000 | DSDcc |
| dstar | D-Star | 12,500 | 24,000 | DSDcc |
| dpmr | dPMR | 6,250 | 24,000 | DSDcc |
| ysf | Yaesu System Fusion | 12,500 | 24,000 | DSDcc |
| nxdn48 | NXDN · 4 800 bit/s | 6,250 | 24,000 | DSD-FME 或 DSDcc |
| nxdn96 | NXDN · 9 600 bit/s | 12,500 | 24,000 | DSD-FME 或 DSDcc |
| dsc_hf | DSC · MF/HF 100 Bd | 1,000 | 12,000 | 内置 |
| dsc_vhf | DSC · VHF 1200 Bd | 16,000 | 24,000 | 内置 |
| atv625 | ATV · 625/50 亮度 | 1,500,000 | 2,000,000 | 内置 |
| atv525 | ATV · 525/59.94 亮度 | 1,500,000 | 2,000,000 | 内置 |
| navtex | NAVTEX · SITOR-B 100 Bd | 650 | 8,000 | 内置 |
| pocsag | POCSAG · 512/1200/2400 Bd | 16,000 | 24,000 | multimon-ng |
| flex | FLEX · 寻呼 | 18,000 | 24,000 | multimon-ng |
| p25p1 | P25 · Phase 1 | 12,500 | 24,000 | DSD-FME |
| p25p2 | P25 · Phase 2 | 12,500 | 24,000 | DSD-FME |
| vdl2 | VDL Mode 2 · AVLC | 24,000 | 48,000 | sdrx_vdl2 |
| hfdl | HFDL · 航空短波数据 | 5,500 | 12,000 | dumphfdl |
| droneburst | DJI DroneID · 机体识别与定位 | 9,600,000 | 10,000,000 | 内置 |
| acars | ACARS · VHF MSK 2400 | 12,500 | 24,000 | 内置 |
| psk31 | PSK31 · BPSK / Varicode | 200 | 12,000 | 内置 |
| ils | ILS · 90/150 Hz 调制度 | 8,000 | 12,000 | 内置 |
| wefax | WEFAX · IOC 576 / 120 LPM | 2,200 | 12,000 | 内置 |
| dcf77 | DCF77 · 德国授时 | 400 | 1,000 | 内置 |
| tdf | TDF / ALS162 · 法国授时 | 400 | 1,000 | 内置 |
| wwvb | WWVB · 美国授时 | 400 | 1,000 | 内置 |
| jjy | JJY · 日本授时 | 400 | 1,000 | 内置 |
| msf | MSF · 英国授时 | 400 | 1,000 | 内置 |
| ft8 | FT8 · USB 数据 | 6,200 | 12,000 | 内置 ft8_lib |
| dvbt | DVB-T · 地面电视 | 6,000,000 | 7,500,000 | DecDVB-T |
| dvbt2 | DVB-T2 · 地面电视 | 1,712,000 | 2,140,000 | DecDVB-T |
| hline | 射电天文 · 氢线频谱 | 0 | 24,000 | 内置 |
| solar | 太阳射电 · 连续谱功率 | 0 | 1,000 | 内置 |
| sid | SID · 授时/长波信标功率 | 0 | 1,000 | 内置 |
| dvbs2 | DATV · DVB-S2 | 350,000 | 500,000 | LeanSDR |
| dvbs | DATV · DVB-S QPSK 1/2 | 350,000 | 500,000 | LeanSDR |
| drm | DRM30 · 数字广播 | 22,000 | 32,000 | DRM |
| dab | DAB / DAB+ · Mode I | 1,580,000 | 2,000,000 | DAB |
| lora | LoRa · SF7–12 | 145,000 | 192,000 | 内置 |
| rs41 | RS41 · 探空定位 | 14,000 | 24,000 | 内置 |
| vor | VOR · 径向方位 | 28,000 | 48,000 | 内置 |
| apt | APT · 气象图像 | 40,000 | 64,000 | 内置 |
| file | File Sink · 信道 I/Q | 0 | 1,000 | 内置 |
| afc | AFC · 窄带载波跟踪 | 0 | 1,000 | 内置 |
| p25cc | P25 · FDMA 控制信道 | 12,500 | 24,000 | 内置 |

## 可选运行库和进程

Windows 自有桥使用 C ABI，导出 `unsigned sdrx_codec_abi(void)` 并返回 1。加载前检查版本和所需符号，读取后先检查有符号返回值、容量和交错步长。状态错误、长度越界或版本不匹配时关闭受影响的模块。进程内解码库仍须可信。插件的独立工作进程与解码 DLL 是两种接口。

| 运行文件 | 版本或接口 | 输入与输出约束 | 测试输入及许可 |
| --- | --- | --- | --- |
| `libcodec2.dll` | Codec2 1.2.0，FreeDV API 15 | 3200 语音帧或 FreeDV 请求的短帧，输出不得超过分配的 PCM 样本 | M17、1600、700D 合成回环，LGPL 2.1 文本及 libm17 许可 |
| `sdrx_opus.dll` | Opus 1.5.2，接受 `libopus 1.x` | Angel61 WB 每包 184 字节，必须返回约定长度的单声道音频 | `angel61-wb-cells.bin`，Opus BSD 许可，协议材料见 `third_party/angel61-wire` |
| `sdrx_dvoice.dll` | DSDcc、mbelib，ABI 1 | 每次最多 480 点鉴频输入、2048 帧双时隙输出 | NXDN 校准帧、假库故障，DSDcc GPLv3 及 mbelib 声明 |
| `sdrx_dab.dll` | dab-cmdline、FFTW 3.3.10、FAAD2 2.11.2、zlib 1.3.1，ABI 1 | Mode I 复输入，偶数个交错 PCM 样本 | `demo/dab_sdrx.eti`，各许可见 `licenses/dab` |
| `sdrx_eti.dll` | DecDAB，ABI 1 | ETI(NI) 读入，按完整帧产生复样本 | 同一 ETI，GPL-3.0-or-later |
| `sdrx_drm.dll` | DecDRM、FDK AAC 2.0.3、libxaac、Opus，ABI 1 | DRM30 复输入，双声道 PCM，帧容量受调用方限制 | DRM 调制与接收回环，GPL、FDK、Apache 和 Opus 许可见 `licenses/drm` |
| `sdrx_terrestrial.dll` | DecDVB-T，ABI 1 | DVB-T/T2 流和完整的 MPEG TS 包 | `demo/television.ts`，GPL-3.0-or-later |
| `sdrx_dvbs*_rx.exe`、`sdrx_dvbs*_tx.exe` | LeanSDR，独立进程 | IQ 与 188 字节 TS 包，结束前排空管道 | 同一 TS，GPL-3.0-or-later |
| `multimon-ng.exe` | 1.6.1 | 22050 Hz 音频到寻呼文本 | POCSAG、FLEX 用例，见 `pager/COPYING` |
| `dsd-fme.exe` | 20260715 | 48000 Hz 鉴频音频到语音或事件 | P25 两期和 NXDN 向量，见 `p25/COPYRIGHT` 及 Cygwin 组件许可 |
| `dumphfdl.exe`、`sdrx_vdl2.exe` | 1.7.0、2.7.0 | 分别为 12000、105000 Sa/s IQ 到报文，后者由本项目重建 | HFDL、VDL2 本地样本，见各自 LICENSE 及 libacars 许可 |

## 构建与复验

- [工作台测试](tests/test_workbench.cpp)、[解码尾包](tests/decoder_tail.cpp)、[异常 DLL](tests/codec_faults.cpp)和[部署清单](tests/Runtime.cmake)覆盖内置向量、进程退出、错误 ABI、异常返回及并行健康通道。参考向量和可选环境变量见[测试数据](tests/data/README.md)。独立 SF7 录音与多参数合成回环的证据强度不同。
- 构建入口为 `tools/build_codec2.ps1`、`build_voice_codecs.ps1`、`build_opus.py`、`build_dab.py`、`build_drm.py`、`build_eti.py`、`build_terrestrial.py`、`build_dvbs.py`、`build_vdl2.py`、`build_liquid.ps1` 和 `install_receiver_codecs.py`。桥接源在 `cmake`，具体上游版本、补丁、构建参数见对应脚本和 NOTICE。可以从同版本 Windows 包恢复现成依赖，详见 [README](README.md#build-and-test)。
- 第三方软件和测试材料保留各自许可。独立进程位于 `receivers`，版本与来源见各目录的 `SOURCE.txt`。可替换动态库保留在应用目录。对应源码与许可说明见 [COPYING.md](COPYING.md)。
