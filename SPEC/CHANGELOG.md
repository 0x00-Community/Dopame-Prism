# 变更记录

## v1.2.6（2026-11-22）：上游更新差分（11-22）

依据：内网源码 main 11-22 拉取（libacde `3515cfb`、acdes `231da8d`、acdev `7b091c1`、dopame `8296bef9`、acde-RFC `3bbf237`），与 v1.2.3–v1.2.5 所依据的 libacde `666d8f0`、acdes `4292c9b`、acdev `ba6efaa`、dopame `0559a88b` 逐提交做差分（工作区 `docs/platform/差分分析_2026-11-22.md`；488 个非合并提交）。运行时库有变化，本机重建的二进制（SHA256 `85000751…f537`）与之前的不同，四个实验工程已全部重跑：功能结论逐项相同，数值都在原波动内，旧结果已删除。基线仍只描述上游 main；工作区的修复只作备注。

### 新增
- PLATFORM-BASELINE 2.4.0：**G36**（系统总管接纳会话进程只核对 uid、logind 会话、程序路径，同一用户的原生进程可能冒充会话、自己批准系统操作；源码推断，待实机验证）；PC-IPC-08（管家通道，2.4.0 起发往每个对端的帧排队上限 256 帧 / 8 MiB）；§2 第 5 条列出 3P 可见的新行为：`apps.open` 的 `size` / `outerSize`、经管家的调用不得含中间 `undefined`、`sensitive` 只给系统包、编辑器窗口对 Agent 是 `normal` 档（直接放行、不打污点）、按键可能被即将显示的键盘面板压住最多 2 秒、电源默认不做空闲动作、`QuotaExceededError` 子类。

### 更新
- PLATFORM-BASELINE 2.4.0：
  - G17：根因未修；`waiting.answer` 对系统总管的确认只能拒绝（“允许”须在 acdes 确认页上点），assistant 转发面扩大（`systemAgent.*`、`frontends.*`）。
  - G29 不变（批准表 `decide: auto`）；G30 收窄（要 `dev-debug`）；G31 移到 acdes 的 `manager.node`；**G32 已消失**（编号保留）；G26 部分修复（acdes 也按区间收包，但区间仍只有 1）；G8 改写（libacde、acdes 精确钉直接依赖，`ash` 风险消除，仍不留锁文件）。
  - PC-IPC-09 改为 acdes 只给后台窗口；PC-SEC-06 加保管进程与确认页；PC-DST-01；§1 来源提交；全部实测区间按新二进制。
  - 工作区备注：G12、PC-FS-06、G24 注明 `ps/m8-io`（libacde `d88cdb3` 的 `crypto.subtle.digest`、`46d8860` 的按需读 Blob 请求体，PR libacde #2，未进上游）。
- PLATFORM-ADAPTATION 1.3.0：SPEC-08 M3（不调 `systemAgent.*`、`frontends.*`、`plugins.*`、`waiting.*`）、SPEC-08 M5（`undefined` 规则；编辑器窗口对 Agent 开放，不声称平台保护）、SPEC-11 M5（原生进程不 exec 系统程序，G36）、F15（`apps.open` 开独立窗口）、F17（G26）。
- ARCH-EDIT-001 1.2.6：ADR-002 补“绝不调 `waiting.*`、`systemAgent.*`、`frontends.*`、`plugins.*`”；[13] 版本与提交；平台约束表与 T05、T12 的实测数字；`agentrt` 已删除。
- SPEC-08 1.2.2：§9 加 `acde:` 调用不含 `undefined`、编辑器窗口对 Agent 开放；G17 描述更新。
- SPEC-10 1.2.1：§9 加多窗口做法（`apps.open {newWindow, size}`，宿主未验证）。
- SPEC-11 1.1.1：§9 加“原生 Worker 与插件进程不得 exec 系统程序”（G36）。
- SPEC-13 1.2.1：§9 加契约级别（区间收包，实际仍只收 1）。
- SPEC-03、SPEC-05、SPEC-06、SPEC-07 1.2.3：§9 实测数字换成新二进制的结果。SPEC-07 另加工作区备注（O10/O11 未进上游）和编辑器实测（分块资产数据面：193 MiB PNG 按 25 × 8 MiB 逐块哈希上传 326 ms）；SPEC-03 另加编辑器实测（GPU 驻留跟随视口与 LOD、按页预算：8K PNG 376 MB，16K + 两个 8K 图层 442 MB）。都标明是工作区 / 编辑器的测量，不是平台事实。

### 未改动
- 条款判定的状态（✅/🛠/⛔/❓ 计数）、SPEC-01、02、04、09、12 正文；G1–G7、G9–G11、G13–G16、G18–G20、G22–G25、G27、G28、G33–G35；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2.5（2026-11-21）：输入到上屏延迟的分段实测

依据：工作区 `experiments/latency-probe/`（WebGPU 画布探针，Metal `addPresentedHandler` 取真实上屏时刻，`sample` 火焰图），详细数据与方法见工作区 `docs/os/input-latency.md`。修复在 `ps/os-perf`（libacde `d0ce00b`、acdev `1240455`），**没有进上游**；本基线仍描述上游 main。

### 更正
- PLATFORM-BASELINE 2.3.1：PC-PRC-07、G25 的“rAF 至少约 2 帧延迟”是黑盒结论，分段后实为：WindowServer 固有两帧（约 32 ms）+ 运行时多排的一帧（出帧定时器 0.9 周期比 60 Hz 快、3 个 drawable 的合成队列一直满）+ 输入等下一帧的半帧；最新输入 → 上屏 p50 61 ms。注明工作区修复后 44.5 ms。G25 的影响列加 SPEC-12（延迟预算）。
- ARCH-EDIT-001 1.2.5、PLATFORM-ADAPTATION 只更新所引用的基线版本，条款不变。

## v1.2.4（2026-11-21）：编辑器开发中发现的平台缺陷

依据：编辑器（工作区 `editor/`）在 main 运行时上开发时的剖析与修复（工作区 `docs/os/`）。修复在工作区 `os/` 的本地分支 `ps/os-perf`，**没有进上游**；本基线仍描述上游 main，修复情况只作备注。

### 更正
- PC-INP-01：`pressure` 按下时 0.5、否则 0，是鼠标的标准值；以前写成“固定 0.5”有误（libacde `js/dom/src/dom/input.ts:88`）。

### 新增
- PLATFORM-BASELINE 2.3.0：G33（排队的 pointermove 被覆盖，指针锁定的位移丢失）、G34（`acdev dev` 在 `public/` 有文件时无限重建，macOS）、G35（vello 每个画过的渲染器常驻 165 MiB 中间缓冲）；PC-PRC-04 补充编辑器空闲内存的实测；G4、G22、PC-INP-04 注明工作区已修的部分。
- PLATFORM-ADAPTATION 1.2.0：SPEC-03 M4 的适配补充“空闲时不要无条件重画”（否则 G35 的修复不生效）。

## v1.2.3（2026-11-21）：上游更新差分（19:49）

依据：内网源码 main 19:49 拉取（libacde `666d8f0`、acdes `4292c9b`、acdev `ba6efaa`、dopame `0559a88b`、acde-RFC `3bbf237`），与 v1.2.2 所依据的提交逐个做差分（工作区 `docs/platform/差分分析.md`）。只有 acdes 的一个提交；libacde、acdev 没变，本机重建的二进制与实测所用的逐字节相同（SHA256 `196bfe78…`），实测数据不变。

### 更新
- PLATFORM-BASELINE 2.2.1：G8、PC-DST-01 补充 acdes 的构建政策：不留 `Cargo.lock`、依赖只写第一位、打包不带 `--locked`，同一提交的会话包随构建日期变化；`ash = "0"` 与 libacde wgpu-hal 的 `"0.38"` 在 ash 0.39 发布后会分叉。会话侧的验收结论因此要连同构建日期记录。
- PLATFORM-ADAPTATION 1.1.2、ARCH-EDIT-001 1.2.3：只更新依据版本与来源提交。

### 未改动
- 条款判定、ADR、SPEC-01–13 正文、实测数字；G17、G29–G32；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2.2（2026-11-21）：上游更新差分（18:17）

依据：内网源码 main 18:17 拉取（libacde `666d8f0`、acdes `d017ea7`、acdev `ba6efaa`、dopame `0559a88b`、acde-RFC `3bbf237`），与 v1.2.1 所依据的 libacde `1cb32a6`、acdes `f951e32`、acdev `8729c3b` 逐提交做差分（工作区 `docs/platform/差分分析.md`）。运行时库有变化，本机重新构建的二进制（SHA256 `196bfe78…`）与 v1.2.1 实测所用的不同，四个实验工程已全部重跑，旧结果已删除。

### 新增
- PLATFORM-BASELINE 2.2.0：PC-IPC-09（启动时交给页面的端口，`linePort`）。运行时已支持，但 acdes main 不发、宿主没有管家，第三方应用拿不到；它只走 JSON（单行 ≤262144 字节），不是数据通道，不改变 G2、G3、G7。

### 更新
- PC-CMP-01：MessagePort 一端关闭时，另一端收到 `close` 事件。
- PC-GFX-05：会话 GPU 路径提速（页面挂 fence 提交、合成器在 GPU 上等、一帧一次 vello、按绘制区域切块；上游实测，本机未验证）。G13 的限制不变。
- G8：上游 acdev main 落后于 libacde main，两者编不到一起；本机构建补了两处不改变行为的处理。
- G26：libacde 运行时与 SDK 已接受 `MIN_API_LEVEL..=API_LEVEL`（目前都是 1），acdes 管家仍要求完全相等。PLATFORM-ADAPTATION 1.1.1 的 F17 补充这一点；它的“依据”从过时的 2.0.0 更正为 2.2.0。
- 实测数据（PLATFORM-BASELINE §3；SPEC-03、SPEC-05、SPEC-06、SPEC-07 升到 1.2.2；ARCH-EDIT-001 1.2.2）：全部换成新二进制的结果。功能结论没有任何变化（RFC 一致性与内存上限的输出逐字节相同，`acde:capabilities` 仍缺失，Bun 请求体仍以 128 MiB 为限，WebSocket 消息仍 ≤4 MiB）。数值大多在原有波动范围内；明显变化的是 WebGL2 散射直方图（142–240 → 74–170 ms）和 headless rAF 间隔（p50 约 20.5 → 17.6–18.4 ms），原因未查明。WebGPU 计算 pass 2.9–4.6 ms（原 2.0–3.0 ms），区间有重叠，不作为结论。
- 更正：ARCH-EDIT-001 的 `acde:fs` 一行和平台能力表仍引用 0.1.2 的实测，改为 main。

### 未改动
- G17（libacde 服务宿主仍丢掉 `caller`）、G29–G32、ADR 与 SPEC-01–13 的条款；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2.1（2026-11-21）：上游更新差分

依据：内网源码 main 12:10 拉取（libacde `1cb32a6`、acdes `f951e32`、acdev `8729c3b`、dopame `0559a88b`、acde-RFC `3bbf237`），与 v1.2 所依据的 acdes `adb92bf`、acdev `7b27e09`、dopame `c0a12ab` 逐提交做差分（工作区 `docs/platform/差分分析.md`）。运行时库没有变化；acdev 只改了 `acdev vm`，重新构建的二进制与实测所用完全相同，所以实测数据和性能相关的条款都不变。

### 新增
- PLATFORM-BASELINE 2.1.0：PC-SEC-06（系统总管与会话总管）、PC-PRC-08（服务退避重启）；缺口 G29–G32。G29：声明 `store` 的应用能让系统总管以 root 静默安装官方包；G30–G32 是会话总管、系统总管与管家之间的连接问题。

### 更正与收紧
- G17 补全根因与调用链：管家转发时带 `caller`，libacde 服务宿主把它丢掉；dopame 的会话总管只按连接角色分级，所以 `waiting.answer` 还能批准系统总管只要点击确认的 root 操作；`desk.serve()` 可以被任何声明 `desk` 的应用替换。
- ADR-002、SPEC-08、SPEC-09、PLATFORM-ADAPTATION 1.1.0：编辑器**不声明** `desk`、`store`；声明 `assistant` 时只用对话类方法。

### 未改动
- 性能、图形、文件、IPC 相关的平台事实与条款；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2（2026-11-21）：规范化与适配矩阵

依据：内网源码 main（libacde `1cb32a6`、acdes `adb92bf`、acdev `7b27e09`、dopame `c0a12ab`、acde-RFC `3bbf237`）；**本机从源码构建的 main 运行时**上的实测（工作区 `build/`，`--profile dist`）；全量缺口扫查。只采用最新版本的实测，0.1.1、0.1.2 的结果已删除。

### 新增
- `architecture/PLATFORM-ADAPTATION.md`：66 条 MUST 的条款级适配矩阵（状态 ✅/🛠/⛔/❓，局限类别 L0–L6），以及被平台阻塞的产品功能 F1–F17。
- PLATFORM-BASELINE 2.0.0：能力目录 `PC-<域>-<nn>`；缺口编号规则（一经发布不重排）；新增 G15–G28；运行时版本与构建方式。
- ARCH-EDIT-001：测试项 T15（Backend 传输上限）；架构选项“模式 N（原生 Wayland 应用）”的评估。

### 更正
- **第三方应用可以使用桌面服务**：v1.1 写的是“服务只给桌面包”，实际上第三方不能**定义**服务，但只要在清单 `services` 中声明就能**使用**当前桌面的服务（ADR-002、§1.1、§1.2、SPEC-09）。同时发现服务不校验调用方（G17）。
- **`acde:capabilities` 在会话中同样不安装**（v1.1 只写了宿主）。
- Backend 在 Dopame OS 上由 **Bun** 运行：请求体上限 128 MiB；WebSocket 消息只到 4 MiB；Node 没有 WebSocket（G18，SPEC-06/07）。
- 实测数据全部换成 main 的（SPEC-03/05/06/07、ARCH §1.3 与 §7）。

### 未改动
- `kernel-contract/`；派生文件（Atlas、PDF、drawio、xlsx）仍然是 v1.0，见下文 v1.1 的“派生文件待同步”。

## v1.1（2026-11-21）：平台修订

依据：[PLATFORM-BASELINE](architecture/PLATFORM-BASELINE.md)，内容来自内网源码 main（libacde `1cb32a6`、acdes `adb92bf`、acdev `7b27e09`、dopame `c0a12ab`、acde-RFC `3bbf237`）、macOS 上 acdev 0.1.2 的实测与 acde-RFC 0.1 一致性结果。只采用当前可得的最新运行时的测试，旧版本测试已删除。

### 新增
- `architecture/PLATFORM-BASELINE.md`：平台能力基线，包括两种运行形态、能力矩阵、运行时版本和平台缺口 G1–G13。是平台事实的唯一来源。
- ARCH-EDIT-001 **ADR-007**：区分 Dopame OS 会话与开发机宿主窗口。
- ARCH-EDIT-001 **ADR-008 / 模式 W**：C++17 CPU 算子编成 WASM，在 Worker 中按瓦片转移并行。
- ARCH-EDIT-001 §7：新增 T11（数位板输入）、T12（Worker 与模式 W）、T13（运行时版本与形态），并给 T01–T10 加了状态列。
- 各 SPEC 新增“§9 平台约束（v1.1）”。
- PLATFORM-BASELINE §6：官方 acde-RFC 0.1 一致性结果；ARCH-EDIT-001 §7 新增 T14。

### 修改（设计方向）
- **ADR-001**：交互期 GPU 算子改为 WGSL，在页面 WebGPU 上执行；原生 Metal/D3D12/Vulkan 降为离线可选后端。原因：没有任何零拷贝途径能把原生 GPU 结果送进页面；而页面 WebGPU 已支持 compute、原子操作、`mapAsync`，实测 4096² pass 4.66 ms。
- **ADR-002**：Worker 由 Backend 的 `child_process` 拉起；服务、`ctx.inspect`、shell 模块只给桌面包，第三方编辑器不可用。
- **ADR-004**：平台没有共享内存、纹理导入和 slots 嵌入，“逐平台升级”改为依赖平台缺口；跨进程回传不用于每帧反馈。
- **ADR-005**：Spike 结论：没有原生组件清单字段，二进制放在 `public/`，按架构自行选择，由进程组回收。
- §2.1：取消 v1.0 讨论中的“slots 嵌入原生视口”（Dopame OS 上返回 501）；模式 B 只限第一方桌面发行。
- SPEC-05 MUST 3、4，新增 MUST 6；SPEC-06 MUST 5；SPEC-07 MUST 1、5；SPEC-08 MUST 4；SPEC-13 MUST 1、2、4。

### 修改（事实更正）
- 官方网页文档写 WebGL2“返回 null”，实际可用；`createImageBitmap`“不支持”，实际可用；WebGPU“只在 Linux”，实际 macOS 宿主也有（0.1.2 起）。
- `acde:launch` 不适合作为 Worker 通道：`start` 只接受已安装 `.desktop`、没有 stdio、宿主上返回 501；`embed` 在任何环境都返回 501。
- 指针没有数位板支持：`pressure` 固定 0.5，合并事件是空壳。

### 派生文件待同步
以下文件仍是 v1.0 内容，需要用生成脚本重出：

| 文件 | 过时内容 |
|---|---|
| `Dopame-Prism-Atlas.html` | 组件 P13 的说明“原生后端以 Metal、D3D12、Vulkan 为设计目标”（应改为 WebGPU/WGSL 为交互后端，原生 GPU 离线可选）；P17 的输出“WebGL2 预览画面”（应改为 WebGPU，回退 WebGL2）；内嵌的 SPEC 正文（尤其 SPEC-05 MUST 3、4、6，SPEC-07 MUST 1、5，SPEC-08 MUST 4，SPEC-13 MUST 1、2、4）；旧标准 STD-006 的“Vulkan/Metal/D3D12/CPU 统一执行计划” |
| `Dopame-Prism-Overview.pdf` | 涉及 GPU 后端（Metal/D3D12/Vulkan）与 WebGL2 视口的图示，以及模式 B 的适用范围（未逐页核对，重出时一并检查）；规范依赖关系不变 |
| `architecture/Dopame-Prism-Architecture.drawio` | 进程节点与 GPU 节点同上 |
| `indexes/Dopame-Prism-Relations.xlsx` | 「宿主接口基线」表的状态需要按 PLATFORM-BASELINE §3 改为会话 / 宿主两列 |

### 未改动
- `kernel-contract/`（C++/TS 契约与 Schema 不涉及平台假设）。
- SPEC-01、SPEC-02 的正文（只更新了 §8 的依据链接）。

## v1.0（2026-11-20）
初始规格包（ARCH-EDIT-001 v1.0，SPEC-01–13 v1.0.0）。
