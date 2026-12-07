# 数字语音互通测试素材

这些小文件只供 `sdrx_tests` 离线回放。它们由 SDRX 以外的工具生成，测试会核对输出音频的频率。

| 文件 | 来源和内容 | SHA-256 |
| --- | --- | --- |
| `angel61-wb-cells.bin` | 使用用户提供的 SDRangel 源码包，独立编译 `DVAngel61::finishBlock` 与 `DVAngel61::buildFrame`。输入为 770 Hz 测试音的四个 184 字节 Opus 包，模式为 WB tier 3，帧计数 0–3。每帧 768 个复数星座点。每个点存成一个字节 `6 × I + Q`，I、Q 分别取六个幅度从小到大的索引。协议参数归属见 [Angel61 说明](../../third_party/angel61-wire/NOTICE.txt)。 | `adbb07d072cfc11924ef60747e536535250e3a0045029817e2f3c7eafb0e4c34` |
| `p25-phase1-tone.bin` | Michael Ossmann 的 OP25 `p25craft.py`，版本 1.0（GPL-2.0-or-later）。`--superframes 4 --1011` 的二进制输出，含 4 个明文语音超帧。每字节存 4 个 dibit，从高位开始。测试在分块 I/Q 输入中恢复 1011 Hz 音调。[固定版本的生成器](https://github.com/boatbod/op25/blob/c96c9312e5ab8de4d1e3e59c42c13e30ff7c8873/op25/gr-op25_repeater/apps/tx/p25craft.py) | `8ad4f1051000b43d0bb14021dfbd13e8fb59b57dae1fc0e1eec4b7a2601594db` |
| `nxdn-cal-1031.bin` | MMDVM `CalNXDN.cpp` 中的 `NXDN_CAL1K` 校准帧。固定提交 `81518bf74ca634599f7454e0845d712e6ebc07f1`。按行依序取四组 48 字节数据，去掉每行首字节的本机接口标记。NXDN48 和 NXDN96 接收测试使用同一组语音数据。见 [MMDVM 源文件](https://github.com/g4klx/MMDVM/blob/81518bf74ca634599f7454e0845d712e6ebc07f1/CalNXDN.cpp) 和 [许可证](https://github.com/g4klx/MMDVM/blob/81518bf74ca634599f7454e0845d712e6ebc07f1/LICENCE)。 | `431b98307251654ef5a3be02e3ef91a98a519eb30bac287bca01b9033d859d10` |
| `p25-phase2-1031.ci8` | [OnAir](https://github.com/adswill/OnAir/tree/3d3f1ca9935650d2336631bcf45a3329e7adb229) 独立 Phase 2 测试调制器生成的 48 kSa/s 有符号交错 I/Q。载荷取自上述 MMDVM 校准帧的首个 AMBE 半速率语音字，取代生成器默认的随机语音位。12 个超帧，单个明文时隙，WACN `BEE00`、SYSID `3A5`、NAC `293`。测试在 SDRX 的音频输出中检测 1031 Hz。生成器归属 Kristijonas Adomaitis 和 OnAir 贡献者，GPL-3.0-or-later。 | `207c380b40c24de8a0b1dc77085070d2e3d5f5db57d55ee954e350045a9c2c6d` |

FT8 音频的上游文件名及出处见 [FT8 来源记录](../../third_party/ft8/UPSTREAM.txt)。


## 本机可选回归素材

常规测试使用本目录随源码分发的样本。要复测发行版的可选项目，请自行备齐下列独立输入，并按示例放在 `tests/local-fixtures`。完整 Windows Release 需部署相应的接收解码器和 VST3 宿主。在项目根目录用 PowerShell 运行：

```powershell
$fixtures = (Resolve-Path 'tests/local-fixtures').Path
$env:SDRX_DSD_FIXTURES = "$fixtures/dsdcc"
$env:SDRX_VST_ADELAY = "$fixtures/vst3/adelay.vst3"
$env:SDRX_ACARS_CAPTURE = "$fixtures/acarsdec/test.wav"
$env:SDRX_PAGER_FIXTURES = "$fixtures/pager"
$env:SDRX_HFDL_CAPTURE = "$fixtures/hfdl/hfdl-dial.cf32"
$env:SDRX_DRONE_BURSTS = "$fixtures/drone"
$env:SDRX_VDL2_CAPTURE = "$fixtures/vdl2/vdl2_model_16b_1050kHz.wav"
$env:SDRX_REQUIRE_LIQUID = '1'
ctest --preset release --output-on-failure
```

输入包括 DSDcc 的四段鉴频录音、Steinberg ADelay x64 示例、acarsdec 的四路 WAV、gen-ng 的 FLEX / POCSAG 鉴频样本、13.351 MHz 的 HFDL 录音、DroneSecurity 的两段样本和 dumpvdl2 的 1.05 MSa/s 测试 WAV。FC0013 的本机广播录音另见[实测记录](../../VALIDATION.md#fc0013-ab)。
