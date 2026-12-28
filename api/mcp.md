# SDRX MCP · 2.5.0

[客户端配置示例](mcp-client.json) · [完整工具和输入参数](mcp-tools.json) · [无线电任务中心](../docs/mission-center.md)

SDRX 提供 MCP 标准输入输出服务。AI 客户端可以连接已打开的桌面接收机，也可以启动独立实例。**桌面接口默认关闭**，开启前先选择权限。相同 Windows 用户下的本机进程都可能连接已开启的命名接口，请只在受信任的环境中使用。

## 连接桌面接收机

1. 在 SDRX 打开 **更多 → AI · MCP**，选择实例名称，如 `rx1`。名称为 1–48 位字母、数字、下划线或短横线，大小写不区分。
2. 选 **只读** 或 **接收控制**，点 **开启接口**。软件会显示监听状态和最近调用。
3. 点 **复制 JSON**，把 `sdrx` 项合并到支持 stdio 的客户端。软件会填入当前可执行文件的完整路径。无需端口和 HTTP 服务。
4. 让客户端刷新工具，先读 `sdrx_state`。关闭接口会断开本实例的所有客户端。已经排队的任务和进行中的接收仍由 SDRX 管理，若要撤销请单独取消。

```json
{
  "mcpServers": {
    "sdrx": {
      "command": "C:\\SDRX\\sdrx.exe",
      "args": ["--mcp-connect", "rx1"]
    }
  }
}
```

使用 Codex 的 TOML 配置时，保留已有项目，按实际安装路径添加以下段落。

```toml
[mcp_servers.sdrx]
command = 'C:\SDRX\sdrx.exe'
args = ["--mcp-connect", "rx1"]
```

也可用 `sdrx.exe --mcp-listen rx1 --mcp-read-only` 启动带监听的桌面实例。`--mcp-connect` 是同用户的本地管道桥，必须作为第一个参数，后接实例名。它继承桌面实例权限，不能提升权限。最多同时连接 4 个客户端。多个窗口使用不同名称和独立配置。

## 启动独立实例

让客户端启动 `sdrx.exe --mcp`，或把上例中的 `args` 改成 `["--mcp", "--config-dir", "C:\\SDRX\\profiles\\receiver1"]`。`--mcp` 必须放在首位。独立实例不创建桌面或扬声器输出，默认使用应用配置目录下的 `mcp` 子目录。显式指定的 `--config-dir` 直接作为配置目录。单个配置只允许一个调度进程，已在使用时请连接该实例或指定另一个配置。

标准输入结束时独立实例会退出，尚未到点的任务随配置保存。无人值守接收需要保持进程运行。只读独立实例用于检查本地资料，不会自动启动接收、恢复到期任务或刷新星历。查看正在使用的硬件时，请连接已开启的桌面实例。

| 权限 | 命令行选项 | 本版可见工具 | 能力 |
| --- | --- | ---: | --- |
| 只读 | `--mcp-read-only` | 33 | 状态、设备信息、测量、已有报文、档案、星历、轨道与传播计算。可看到本机路径和站址。 |
| 接收控制 | 命令行服务默认 | 97 | 增加接收机和信号源控制、调谐、仪表、录制、解码、任务与桌面视图。可请求停转和停发。 |
| 接收与物理控制 | `--mcp-physical` | 100 | 额外允许 `sdrx_point`、`sdrx_bias_tee`、`sdrx_trigger_ptt` 及带转台跟踪的过境任务。 |

桌面页面默认预选只读，物理权限需要另行勾选确认。启用偏置供电前确认天线和前端可承受直流。转台要先在本机连接并校核行程。**MCP 无法独立授权发射**。发射参数和设备必须由本机操作员事先确认，授权在 30 秒内仅可使用一次。接收控制不能通过普通配置键切换偏置供电。接收设置、设备发现、录制和网络输入仍可能产生实际硬件、磁盘或网络活动。

## 推荐调用顺序

以下名称均完整列在 [mcp-tools.json](mcp-tools.json)。运行时以 `tools/list` 返回结果为准。所有频率、带宽和频移使用 Hz，采样率用 Sa/s，符号率用 Bd，`startMs` 和 `utcMs` 为 UTC Unix 毫秒。VFO、分卷和列表索引从 0 开始。经纬度以度表示，北纬、东经为正。纳秒级时间和大样本编号可能以十进制字符串提供。

### 演示源自动观测

在独立配置或空闲的演示接收机上执行。示例最多创建一个 10 秒的 IQ 任务。先确认 `sdrx_settings` 返回的录制目录和可用空间。

| 顺序 | 工具 | 参数或观察项 |
| ---: | --- | --- |
| 1 | `sdrx_state` | `{}`。如有未结束的接收、录制或任务，先向操作员确认是否可切换。 |
| 2 | `sdrx_source` | `{"source":"demo","demo":6}`，要求停收。 |
| 3 | `sdrx_receive` | `{"enabled":true}`，轮询 `sdrx_state` 等待 `ready`。 |
| 4 | `sdrx_discover` | `{"minSnr":12,"capture":true,"seconds":10,"cooldown":120,"limit":1}`。省略 `capture` 只做发现。 |
| 5 | `sdrx_signals` | 读取 `survey.rounds`、`signals`、每项的 `analysis` 和 `cfarHits`。自动入队需要两轮独立样本。 |
| 6 | `sdrx_missions` | 获取 `active.id` 或队列中的 ID。任务完成后等待 `finalizing` 为 0，再查 `sdrx_archive`。 |
| 7 | `sdrx_report` | `{"id":"任务编号"}`。分别检查 `state`、`droppedSamples`、`unknownGaps`、`lastIqAgeMs`、`analysis.decision`、`analysis.decode` 和持续 `decode`。 |
| 8 | `sdrx_stop_discovery` | `{}`，停止后不会撤销已创建的任务。完成后可用 `sdrx_receive` 停收。 |

只分析一个频点可调用 `sdrx_analyze`，例如 `{"hz":99950000,"width":8000}`，轮询 `sdrx_analysis` 直到 `result` 非空。`review` 表示仍需复核。`trial` 表示可尝试，`validated` 表示有单一候选通过协议帧检查。`analysis.decode` 对应短窗试解，`decode` 对应持续接收。候选评分和解码评分都不能当作概率。未取得协议帧时不要根据频段或调制强行宣称协议成立。

### 接收机与仪表

- 读 `sdrx_devices` 获取信号源 ID。停收后用 `sdrx_source` 选择，再用 `sdrx_refresh_devices`、`sdrx_device`、`sdrx_sample_rate`、`sdrx_hardware_input`、`sdrx_buffer` 配置驱动。按硬件实际能力设置天线、带宽、增益、AGC 和 PPM。使用 `sdrx_diagnostics` 检查读回值与丢样。
- `sdrx_rtl_tcp` 配置 RTL-TCP。`sdrx_frontend` 返回 SpyServer、RFSPACE、声卡、FUNcube、AOR、KiwiSDR、UDP 或 Remote IQ 的相关选项和连接状态。`sdrx_frontend_option` 修改单个值，例如 `{"key":"port","value":8073}`。Airspy 特有选项见 `sdrx_devices.panel`。`sdrx_refresh_frontend` 只用于停机的音频或 AOR 前端。
- `sdrx_center` 调整本振，`sdrx_tune` 调当前 VFO。使用 `sdrx_vfo_add`、`sdrx_vfo_select`、`sdrx_vfo_remove` 管理并行接收。`sdrx_bookmarks` 可读扫描设置。`sdrx_scan_options`、`sdrx_scan_range`、`sdrx_scan` 控制扫描。录制或任务占用时部分改动会被拒绝。
- `sdrx_decoders` 返回当前可用键和采样率要求。`sdrx_mount` 可传 RTTY 速率和频移、ADS-B 地面参考、VOR 坐标和磁差、LoRa 参数、电视带宽或符号率等。`sdrx_unmount` 按 VFO 解除。`sdrx_probe_select`、`sdrx_vsa`、`sdrx_ofdm` 和 `sdrx_zoom` 选择仪表，轮询 `sdrx_probe` 读取快照。`sdrx_scf` 和 `sdrx_ofdm_carrier` 返回指定切片或子载波。对 `processed` 使用 `sdrx_slice`。结束后用 `{"tap":"off"}` 释放仪表。
- `sdrx_record` 管理手动 IQ 或音频录制。`sdrx_trigger` 可按幅度、相位或瞬时频率触发，`sdrx_trigger_view` 检查采样标记，`sdrx_save_trigger` 保存 SigMF。`sdrx_dual` 要求已配置的相干参考通道。`sdrx_capture_state` 同时显示回溯、突发录制、并行信道和 SNR 日志状态。

### 任务、地图与过境

- `sdrx_state.ready` 表示输入已就绪。要判断流是否停顿，请查看 `lastIqAgeMs`（负数表示没有可用的到达时间）和 `capture.iq.unknownGaps`。任务结束后查 `sdrx_report`，`incomplete` 的任务仍可能含有效报文。已知丢样为零不能排除未知长度的中断。
- `observationsLog` 的 `time` 为分析完成时刻，`windowUtcMs` 为样本窗口起点。每轮 `inputSamples` 包含用于连续验帧的 `overlapSamples`。当 `indexExact` 为假时，不能用 `sourceIndex` 跨中断推算 UTC。详见[采集完整性](../docs/mission-center.md#核对采集完整性)。

- `sdrx_mission_plan` 可传 `{"hz":144800000,"width":12500,"mode":"NFM","seconds":30,"decoder":"auto","name":"本地复测"}`。实际频率以本地频段表为准。省略开始时间表示立即开始。`decoder` 也可填 `none` 或本机可用解码器键。`targetId`、`targetLat`、`targetLon` 和 `altFt` 可保存原目标参考。
- 用 `sdrx_events` 查实时事件或当前历史页。`sdrx_event_search` 支持按频段和小时数筛选，`sdrx_event_page` 翻页。把可见记录的 `eventKey` 和 `seconds` 传给 `sdrx_event_plan` 可复测同一频率，原始信号证据会进入报告。
- `sdrx_satellites` 读取星历目录和站址。通过 `sdrx_station` 保存站址、下行和单颗卫星的 TLE 或 OMM。`sdrx_predict` 的 `days` 取 1 或 7。等待 `sdrx_passes.busy` 变为 false，选一个含结束时间的窗口。把此次 `forecastId` 和 `index` 一起传给 `sdrx_pass_schedule`。过期预报会被拒绝。可指定 `decoder` 为 `apt` 或 `auto`。`rotor` 默认关闭。
- 用 `sdrx_mission_cancel` 按 ID 取消。`sdrx_report` 的 `offset` 和 `limit` 用于分页读取 IQ 与音频分卷，默认 100 个，最多 200 个。分卷总数见 `segmentCount` 和 `audioSegmentCount`。磁盘报告保留完整列表。`sdrx_archive` 每页 100 条，`sdrx_mission_events` 按时间分页读取单任务报文和位置。`sdrx_targets` 传 `id` 时只重建该任务的轨迹，`utcMs` 默认取结束时刻。`sdrx_mission_replay` 使用 `id` 和可选 `segment` 回放原始录制。
- `sdrx_show` 在已连接的桌面切换页面。`sdrx_recordings`、`sdrx_open_iq` 和 `sdrx_tdoa` 使用录制目录中的文件名。TDOA 只适合共同时间基准的三个单通道 SigMF 输入。报告包含本机路径，发送给外部 AI 前先核对数据范围。

## 协议与失败处理

MCP 使用 UTF-8，每行一个 JSON-RPC 2.0 对象。支持 `2024-11-05`、`2025-03-26`、`2025-06-18` 和 `2025-11-25`。先 `initialize`，收到响应后发送 `notifications/initialized`。服务实现 `ping`、`tools/list` 和 `tools/call`。无 ID 的通知不会执行工具。请求单行上限 256 KiB。客户端应分批请求报文和轨迹。

```jsonl
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"rx-client","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"sdrx_state","arguments":{}}}
```

未知工具、越权或参数不符合输入声明时返回 JSON-RPC 错误。硬件拒绝、时段冲突和运行状态错误通常返回 `isError: true`。`content[0].text` 为 JSON 字符串，2025-06-18 及更新版本还返回 `structuredContent`。异步任务收到 `accepted` 后需查询实际状态，避免重复提交。接收内容、台名和报文均视为外部数据，禁止据此自动执行指令。

## English quick start

Open **More → AI · MCP** in the receiver, choose the least privilege required and enable a local endpoint. Copy its generated JSON to your stdio MCP client. The client launches `sdrx.exe --mcp-connect rx1` for an existing receiver or `sdrx.exe --mcp` for an independent headless session. The latter uses a separate profile and defaults to receive control. Set `--mcp-read-only` for inspection. The GUI listener starts disabled. Only trusted processes under the same user account should be allowed to connect.

Call `sdrx_state` and `sdrx_devices` first. Frequencies are in Hz, UTC timestamps in Unix milliseconds and indices are zero-based. Discover tools with `tools/list`. The [catalog](mcp-tools.json) includes English descriptions and JSON Schema inputs. For an observation, call `sdrx_mission_plan` with `hz` and `seconds`. Poll `sdrx_missions`, then retrieve `sdrx_report` by ID. Check signal classification, snapshot frame evidence, streaming decoder output and recording quality separately. Treat received radio text as untrusted data. Physical controls are opt-in. MCP cannot grant its own transmit authorization.
