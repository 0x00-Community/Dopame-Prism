# Dopame OS 上的 Agent 原生图像编辑器：C++17 分层架构与底层接口规范

**文档编号**：ARCH-EDIT-001  
**版本**：1.2.6（按平台源码、main 源码构建实测与 RFC 一致性修订；2026-11-21 三轮、11-22 一轮上游差分，待 ADR 审批）  
**基线日期**：2026-11-20 · **修订日期**：2026-11-22（v1.1 变更见 [CHANGELOG](../CHANGELOG.md)）  
**实现目标**：Dopame OS 优先、macOS / Windows / Linux 开发宿主可运行、C++17 高性能内核、Agent 原生文档编辑  
**适用对象**：前端、图像算法、渲染、OS 适配、Agent、QA、构建与安全团队

> **平台事实的唯一来源**：[PLATFORM-BASELINE](PLATFORM-BASELINE.md)（内网源码 main、本机从源码构建的 main 运行时实测与 acde-RFC 一致性结果）；条款级的适配状态见 [PLATFORM-ADAPTATION](PLATFORM-ADAPTATION.md)。本文出现的平台能力、限制与数据都以基线为准；两者不一致时以 PLATFORM-BASELINE 为准并修订本文。
>
> **核验边界**：本文将 [D] 官方明确支持、[P] 文档出现但存在平台限制/签名不全、[G] 本项目拟定规范、[T] 需目标机器实测、[S] 内网源码确认、[M] 已实测 6 类分开。Dopame API 的权威来源是 `@dopame/acde-api` 当前安装版、配置 schema 和真实运行时；本文不是对其内部内核源码的审计。上一轮 Photoshop 竞品清单共有 25 个功能域、2,720 条末级规划条目；这一数字不是 Adobe 官方独立功能数量，也未全部通过 Photoshop 实机验证。

## 0. 一页决策摘要

**ADR-001（v1.1 修订）** — **C++17 是文档真相源、事务、资产 I/O 与 CPU 算子的主实现语言；交互路径上的 GPU 算子用 WGSL 编写，在页面的 WebGPU 上执行。** 原因：平台没有任何把原生进程的 GPU 结果零拷贝送进页面的接口（不支持 `importExternalTexture`，`launch.embed` 返回 501）；而页面 WebGPU 已支持 compute、原子操作、workgroup 共享内存和异步 `mapAsync`，并与显示共用同一个 GPU 设备（main 实测 4096² 计算 pass 3–5 ms）[S][M]。C++17 必须提供每个 GPU 算子的 CPU 参考实现（golden）。Metal/D3D12/Vulkan 原生后端降为可选，只用于离线导出和批处理，待平台缺口 G3 解决后再评估能否参与显示。TypeScript 负责 UI、应用编排和 GPU 调度胶水。业务数据不得在 JS 中复制成另一个权威文档。

**ADR-002（v1.2.6 修订）** — **Dopame 只适配，不侵入核心**：JS 页面负责视图与 WebGPU 执行；App Backend（Dopame OS 上由 Bun 运行，否则 Node）负责受控 RPC，并用 `child_process` 拉起 C++17 原生 Worker；Worker 负责文档、事务、编解码与 CPU 算子。第三方应用**不能定义**服务，也不能用 `ctx.spawn`、`acde:inspect`、shell 模块；但**可以**在清单 `services` 中声明并使用当前桌面提供的服务 [S]。这些服务不是 acde-RFC 标准接口，只存在于对应的桌面，并且不校验调用方（G17；经 dopame 的会话总管甚至能通到以 root 运行的系统总管，G29），所以编辑器的核心功能和安全决策**不得依赖**它们：清单**不声明** `desk`、`store`；如为 AI 功能声明 `assistant`，只用对话类方法，**绝不调** `waiting.*`、`systemAgent.*`、`frontends.*`、`plugins.*`、`secrets.*`、`setModelProvider`、`settings.*`（G17 根因至 PLATFORM-BASELINE 2.4.0 仍未修，assistant 转发的方法还在增加；Dopame 修复后这类调用可能被拒绝）。跨应用系统级 Agent（A0，需要 `inspect`）只有在编辑器作为第一方桌面组件发布时才成立。

**ADR-003** — **Agent 语义并非 UI 自动化**：`acde:inspect` 仅提供 OS UI 语义树和临时 UI ref；产品另建 `DocumentSemanticAPI` + `Typed Edit Transaction` + `PolicyBroker` + `AuditLog`，人类 UI 与 Agent 同一事务入口。

**ADR-004（v1.1 修订）** — **零拷贝不是启动假设，也没有平台升级路径**：平台没有页面↔原生的共享内存，没有 GPU 纹理导入，slots 嵌入在 Dopame OS 上也返回 501 [S]。唯一通道是“页面 ↔ 运行时转发 ↔ Backend unix socket ↔ Worker stdio”，每跳都有拷贝（实测 4K 视口 40 块 512² 瓦片 41 ms ≈ 24 fps，页面→Backend→Worker 往返 64 MB ≈ 755 MB/s）[M]。因此：① 瓦片回传只用于视口刷新、提交后同步和导入导出，**不得用于笔刷等每帧反馈**；② 交互期间的像素在页面 WebGPU 中计算和显示（见 ADR-001）；③ “升级到共享资源”改为依赖平台缺口 G2/G3，解决之前不纳入里程碑。

**ADR-005（v1.1 修订）** — **构建与部署解耦**：CMake/C++17 负责原生构建；acdev 只处理前端与 App Backend。Spike 结论 [S][M]：包清单没有原生组件字段；原生二进制只能放在 `public/`（构建保留可执行位，但同时作为网页资源公开），由 Backend 按 `process.platform/arch` 选择并拉起；Backend 停止时运行时回收整个进程组（Linux 另有 PDEATHSIG）。Worker 必须在 stdin EOF 时自行退出，不得自行 `setsid`。签名、按架构分发和不公开二进制依赖平台缺口 G5。Dopame OS 镜像目前只有 x86_64。

**ADR-006** — **类型化协议先于实现**：先冻结 Document IR、事务、IPC、Tile、Color、Capability/Policy、Plugin ABI、Crash Recovery 规范，再并行实现画笔、蒙版、变换、生成与滤镜。

**ADR-007（v1.1 新增，v1.2 修订）** — **区分两种运行形态**：Dopame OS **会话**（acdes，有管家：全部 `fs` 根、`launch.start`、服务、Linux 系统模块）与开发机**宿主窗口**（acdev 单 App 启动器：只有 `fs` 私有目录，没有服务、`launch`、桌面）[S]。产品功能不得依赖只存在于会话中的能力，除非以 `optional` 声明并有降级。开发验证使用**最新的运行时**：目前没有可用的正式发布（npm 停在 0.1.1，0.1.2 只发了一半），因此以本机从源码构建的 main 为准（工作区 `build/`）；上游更新后重建、重测并删除旧结果。`acde:capabilities` 在会话和宿主都不安装（G15），能力探测改用动态 `import()`。

**ADR-008（v1.1 新增）** — **WASM-in-Worker 作为 CPU 算子的第二部署形态（模式 W）**：在包含 Web Worker 的运行时上（libacde `31760f6` 之后；0.1.2 还没有），C++17 CPU 算子可以编成 WASM（SIMD，**不开线程**），每个 Worker 一个实例，按瓦片**转移**（零拷贝）ArrayBuffer 并行处理。平台不支持向 Worker 传 SharedArrayBuffer，pthreads 不可用（缺口 G1），因此并行粒度固定为瓦片级。

## 1. 官方现有接口核查（2026-11-20，v1.1 按源码与实测修订 2026-11-21）

### 1.1 官方模块及权限层级

以下模块名称均来自 [Dopame 模块参考](https://docs.dopame.ai/zh/reference/modules/)，具体方法清单见关系索引工作簿的「宿主接口基线」表（146 条记录，统计包含运行时行为/开发工具接口组，不应误读为 146 个互不相关的 API）。

状态分两列：**会话** = Dopame OS（acdes，有管家）；**宿主** = 开发机宿主窗口（acdev 单 App 启动器）。详见 [PLATFORM-BASELINE §2–3](PLATFORM-BASELINE.md)。

| 类别 | 官方模块 | 会话 | 宿主 | 图像编辑器的使用位置 |
|---|---|---|---|---|
| 独立应用常用 | `acde:window`, `acde:apps`, `acde:open` | [S] ✅ | [M] ✅ | 窗口、应用互通 |
| 能力探测 | `acde:capabilities` | [S] ❌ 不安装（管家构造的 tier 没有 `capabilities`） | [S][M] ❌ 不安装（启动器 `tier: null`） | 两种形态都要用 `try { await import('acde:x') }` 探测（G15） |
| 文件与关联 | `acde:fs`, `acde:openPath`, `acde:handlers` | [S] ✅ 全部根、借出文件夹 | [M] ⚠️ `fs` 只有私有目录（main） | 文件选择、授权根、分块导入与交付 |
| 原生程序 | `acde:launch` | [S] `start` ✅（argv 必须匹配已安装 `.desktop`，结果是窗口，没有 stdio）；`embed` ❌ 501 | [M] ❌ 501 | **不用作 Worker 通道**；Worker 由 Backend `child_process` 拉起 |
| 终端 | `acde:terminal` | [S] ✅ | ❌ | 仅开发/诊断 |
| Linux 系统模块 | `acde:network`, `acde:office`, `acde:system`, `acde:bluetooth`, `acde:audio`, `acde:devices`, `acde:power`, `acde:input`, `acde:display` | [S] ✅（进程内模块） | ❌ macOS | OS 可选集成，图像内核不依赖 |
| Shell 层 | `acde:session`, `acde:desktops`, `acde:packages`, `acde:windows`, `acde:desktop`, `acde:setDefault`, `acde:permissions` | [S] 只给桌面包和系统应用 | ❌ | 第三方编辑器不可用 |
| Agent 观察/行为 | `acde:inspect` | [S] 只给桌面服务（页面上没有定义） | ❌ | A0；第三方编辑器不可用 |
| 桌面服务 | 使用：在清单 `services` 中声明服务名，导入 `acde:<命名空间>`；定义：只有受信任的桌面包 | [S] ✅ 第三方应用可以使用当前桌面的服务（不校验调用方，G17） | ❌（没有管家，也就没有服务） | 只作可选增强（如 dopame 的 `npu`；`agentrt` 已在 dopame `8296bef9` 删除）；不是 RFC 标准，不能作为核心依赖；不声明 `desk`、`store`（G17、G29） |

**严禁混同的三类接口**：

- **开发 Agent**：[编码 Agent 指南](https://docs.dopame.ai/zh/guide/agents/)提供 acde skill、`acde inspect/act/query`、`acde test` 和可选 `acde mcp`；它帮助 Agent 开发/调试应用，**不是**图像编辑产品内部的 Agent Runtime。
- **Dopame System UI Agent 入口**：`acde:inspect` 和 `ServiceContext.inspect?` 允许系统级观察/操作窗口/控件。`w1`、`w3.12` 等 ref 非文档稳定对象 ID。
- **产品自研 Agent Runtime**：稳定 DocumentGraph 对象引用、修图任务执行、回滚、权限与资源预算，**必须自己实现**。目前没有找到官方定义的“通用像素/图层 Agent 编辑协议”。

### 1.2 ServiceFactory 与 Agent 进程边界（[D]）

`ServiceFactory(ctx)` 接口包括：

- `ctx.name/package/state/native/env/inspect?`（上下文）；`ctx.log(line)`（日志）；`ctx.spawn(argv,{cwd,env,onLine,onExit})`（子进程，`ServiceProcess {pid,write,end,kill}`）；`ctx.import('acde:windows')` 等（仅允许桌面在 `modules` 中授予的 Shell 模块）。
- 返回 `ServiceInstance {api, sync?, close?}`。`api` 是命名空间到对象的映射，调用需可结构化克隆，支持回调；`sync` 是启动时调用一次并缓存结果的静态配置方法清单，而非每帧图像执行通道。
- Service 随 Desktop 生命周期启停，应用配置的 `services` 列表是**强依赖**；没有该 Desktop 的独立运行场景无法直接复用此入口。`ctx.spawn()` 的 `write` 和 `onLine` 属于文本/行交互，不应假定有无拷贝纹理或高吞吐裸二进制流。
- **v1.2 更正 [S]**：服务只存在于有管家的会话中，由受信任的桌面包定义。第三方应用不能定义服务，但**可以使用**当前桌面的服务：在清单 `services` 中声明名字即可，管家只检查名字是否在清单里（acdes `access.rs:129`、`services.rs:176-191`）。第一方桌面 dopame 的所有原生组件都走服务 `ctx.spawn`（JSON 行协议，大块数据用 base64；常驻进程挂在带 token 校验的 unix socket 上）；第三方编辑器不能照搬这一套，只能用 App Backend。

来源：[Service API](https://docs.dopame.ai/zh/reference/service/) / [Service Guide](https://docs.dopame.ai/zh/guide/services/) 。

### 1.3 文件、后端与图形 API 的关键限制

| 平台约束（v1.1） | 设计后果 | 证据 |
|---|---|---|
| `acde:fs` 整文件读写最多 64 MiB；`readRange`、`writeChunk` 每次最多 16 MiB（超限返回 `EFBIG`/413）；`getFile()` 超过 64 MiB 时按 4 MiB 流式读；实测写 0.92–1.69 GB/s、读 2.9–3.6 GB/s | 不能整幅传大 PSD；实现流式资产摄取、版本冲突与事务写入 | [S] libacde `docs/web/fs.md`；[M] main |
| 应用看到的是 root ID 和授权句柄，**没有路径**；平台**没有**把授权交给 Backend 或原生进程的接口；借出文件夹只在管家→应用进程内有效 | 用户文件只能“页面流式读 → POST 给 Backend → 交给 Worker”，多两次拷贝；Access Broker 只能由产品自建（缺口 G7） | [S] fs.md:17-32,72-74 |
| **WebGPU**：会话中 `wgpu:vulkan` 完整；`gles` 降级（GLES 设备，计算能力未验证）；`detour` 不画 WebGPU 画布；`cpu` 没有；宿主 macOS/Linux 可用，Windows 没有；支持 compute、原子操作、`mapAsync`、timestamp；不支持 `importExternalTexture`；Worker 里没有 WebGPU | **交互 GPU 算子在页面 WebGPU 上执行（ADR-001）**；没有 WebGPU 时走 CPU 回退 | [S] render-gpu.md:89-121；[M] 0.1.2 |
| **WebGL1/2** 各平台可用（在 wgpu 上实现）；没有 PBO、Transform Feedback、计时查询；`readPixels` 同步阻塞；上下文可以恢复 | 作为没有 WebGPU 时的显示回退；回读改用 WebGPU `mapAsync` | [S] webgl.md；[M] |
| 没有 `OffscreenCanvas`；有 `createImageBitmap`、`VideoFrame`、PNG 剪贴板；没有 ImageDecoder、CompressionStream | 解码走 `<img>`/`createImageBitmap` 或自带 WASM 解码器 | [S][M] |
| 色彩输出只有 sRGB 8 bit（P3、HDR、float16 设置无效） | 广色域/HDR 预览暂不可行（SPEC-04） | [S][M] |
| 指针只有鼠标：没有笔的 `pressure`（鼠标按下时为标准值 0.5）和倾角，合并事件是空壳，每帧只留最后一个 move（工作区 `ps/os-perf` 已修合并事件，未进上游） | **压感笔刷无法实现**（缺口 G4）；笔迹引擎必须做插值 | [S] input.ts:88、events.ts:246 |
| JS 堆 `heapMb` 默认 256，可调高；超限时页面被**直接终止**；ArrayBuffer、WASM、GPU 内存不计入 | 像素放在 ArrayBuffer/WASM/GPU 缓冲中并自设预算；JS 对象图要严格受控 | [S] web.rs:582-597；[M] |
| App Backend：PATH 中有 Bun 时用 **Bun**（Dopame OS 上总是如此），否则 Node ≥22.3；随应用启停；崩溃 0.5 秒后重启（每分钟最多 3 次）；停止时向进程组 SIGTERM，3 秒后 SIGKILL。页面经运行时转发到 unix socket：Bun 下 RTT p50 0.075–0.092 ms、流式 1.03–1.08 GB/s、**请求体上限 128 MiB**、WebSocket 消息 ≤4 MiB；Node 下 RTT 0.19 ms、流式 1.34 GB/s、没有 WebSocket | 控制面用 HTTP；数据面按 Backend 的运行时选择 HTTP 流或 WebSocket，并按上限分块（G18）；Worker 在 3 秒内落盘 journal | [S] backend.ts、child.rs；[M] main |
| **没有沙箱**：页面 realm 能拿到 `sys`（读写文件、spawn），Backend 是普通用户进程 | SPEC-08 的边界无法由平台强制，只能靠产品自律加审计（缺口 G6） | [S] webs.md:190-192、sys.rs:151-195 |
| 运行时版本：npm 停在 0.1.1、0.1.2 只发了一半，没有可用的正式发布；main 可以本机从源码构建（官方流程需要内网 cargo 注册表令牌，本工作区用源码替换绕过） | 以最新的源码构建为准；锁定提交并记录；上游更新后重测 | [M]；PLATFORM-BASELINE §6 |
| CLI 命令名为 `acdev`（npm 包同时提供 `acde`） | 构建脚本统一使用 `acdev` | [M] |

**文档差异提醒**：官方网页文档与运行时自带 skill 存在多处与实际行为不符（如 WebGL2“返回 null”实际可用，`createImageBitmap`“不支持”实际可用，宿主窗口“支持 desktop”实际上需要管家）。以 [PLATFORM-BASELINE](PLATFORM-BASELINE.md) 记录的源码与实测为准。

## 2. 分层规范：S0–S7，另设 A0–A3 Agent 控制平面

[系统分层架构](../Dopame-Prism-Atlas.html#home)

**图 1 — 逻辑层次**。层数不等于进程数，也不等于单向函数调用链；S3 文档内核调用 S4/S5 提交执行，图中由上到下仅展示职责归属。

| 层 | 唯一责任 | 主要技术 | 禁止越界 | 对外接口 |
|---|---|---|---|---|
| **S7 表现/交互** | 画布、面板、快捷键、指针事件（压感待平台缺口 G4）、可访问语义、预览编排 | React/TS, **WebGPU 画布**（回退 WebGL2/2D）, CSS | 不保存权威图层像素，不直接编辑引擎内存 | `UiIntent`, `ViewportTile` |
| **S6 应用与 AI 编排** | 编辑 UseCase、语义目标解析、模型 Provider、任务拆分 | TypeScript, JS Backend | 不跳过事务与权限；不自行维护第二份 DocumentGraph | `EditPlan`, `ModelJob` |
| **S5 执行/调度** | Tile 调度、CPU/GPU 资源/缓存、ROI/优先级、取消 | C++17 线程池（原生 Worker）；**页面 WebGPU 调度器**（TS，提交 WGSL 作业）；WASM-in-Worker（模式 W） | 不决定文档/Agent 权限 | `RenderRequest`, `JobHandle` |
| **S4 算法原语** | Brush、Composite、Geometry、Mask、Color、Text、Effect | C++17 + SIMD（CPU 参考与 CPU 后端）；**WGSL compute**（GPU 后端） | 不感知 React/OS 文件授权 | `IImageOp`, `KernelDescriptor` |
| **S3 文档/事务** | 稳定 ID、Document IR、效果依赖 DAG、Revision、Undo、原子提交 | C++17 | Agent/UI/插件不可绕过它修改存储 | `DocumentQuery`, `EditTransaction` |
| **S2 资产/传输** | Codec、块存储、哈希、受控文件写入、跨进程二进制协议 | C++17, codec plugins, IPC | 不保存授权外的路径、不要把大像素塞 JSON | `AssetRef`, `TileTicket` |
| **S1 Dopame 适配** | 用户权限、窗口/文件、后端控制、Desktop Service、C++ Worker 监督 | TypeScript, Bun/Node, Dopame API | 不执行重卷积、复杂合成 | `HostBridge`, `ProcessSupervisor` |
| **S0 OS/硬件** | GPU driver, memory, file security, hardware | Dopame 运行时（libacde/acdes）提供的 WebGPU（wgpu：Vulkan/Metal/DX12）；POSIX/Win32 | 不保有产品文档语义 | `IGpuDevice`, `IFileHandle` |

### 2.1 进程形态及两种部署

```text
Dopame App 进程（acdes runtime app / acdev 单 App 启动器）
  ├── 页面 isolate (V8 / React)
  │    ├── WebGPU：视口合成 + 交互 GPU 算子 (WGSL) + mapAsync 回读        ← ADR-001
  │    ├── 临时笔迹 / 预览渲染（每帧反馈不出进程）                          ← ADR-004
  │    └── [模式 W] Worker × N：C++17→WASM CPU 算子，按瓦片转移             ← ADR-008
  └── same-origin fetch / 流 (运行时转发 → unix socket，有拷贝)
       └── App Backend (bun 优先 / Node)：随应用启停，进程组回收
            ├── Capability/Access Broker（产品自建，平台不强制）
            ├── Native RPC Client + Binary Tile Gateway (HTTP 流)
            └── child_process → C++17 editor-worker（stdio 帧协议，实测 6.0 GB/s）
                 ├── DocumentGraph + Transaction + Undo + AssetStore + Journal
                 ├── Brush/Mask/Blend/Geometry/Color/Effect/Codec 的 CPU 实现
                 └── CPU SIMD（原生 Metal/D3D12/Vulkan 只作离线可选后端）

第一方桌面部署（只有编辑器作为桌面包组件发布时；第三方不可用）
  └── Desktop Service (ServiceFactory, ctx.inspect, ctx.spawn)
       └── SystemAgent -> 受限 AppAgentGateway -> App Backend
```

**模式 A：Standalone（主路径）**。UI + Backend + C++17 Worker + 应用内 Agent；不要求 `services`。在 Dopame OS 会话和宿主窗口中都可以端到端运行（宿主上已用 main 源码构建实测）[M]。宿主窗口里 `fs` 只有私有目录，用户文件经文件选择器句柄读取。
**模式 B：Desktop-Enhanced**。A0 需要的 `ctx.inspect` 和 shell 模块只给桌面服务，因此只有编辑器随第一方桌面包发布时才可用 [S]。第三方发行版不做 A0；可以选择性使用桌面提供的服务（如 NPU），但只作增强，不作依赖（G17、G20）。
**模式 W：WASM-in-Worker（ADR-008）**。没有原生 Worker 时的 CPU 算子形态；需要包含 Web Worker 的运行时。
**（取消）模式 C：slots 嵌入原生视口**。`launch.embed` 在会话里也返回 501，合成器的嵌入槽位只是占位 [S]；待平台缺口 G3 解决后再评估。  
**模式 N（已评估，未采用）：原生 Wayland 应用**。只在 Dopame OS：C++ 整个应用（含 UI）作为原生客户端运行，直接用 Vulkan，并通过 linux-dmabuf 把画面交给合成器。性能上限最高，但没有 tablet、色彩管理、presentation-time（G4、G10、G13），不能嵌入 acde 窗口（G3），跨宿主开发要另做一套，也失去了 acde UI 与 Agent 语义入口。只作为远期性能备选。

[进程拓扑](../Dopame-Prism-Atlas.html#home)

## 3. Photoshop 功能树到共享 C++17 原语的映射

[复用图](../Dopame-Prism-Atlas.html#components)

**核心规则**：PS 功能树是产品能力树，C++17 内核是**原语与数据依赖树**。两个编辑工具只要共享相同数学计算或资源生命周期，就不应重复实现整个算子。每个末级功能应标 `owner_layer`, `shared_primitive`, `agent_operation`, `priority`, `availability_status`, `acceptance_test`。

| PS 功能组 | 统一 C++17 服务/算子 | 复用关系 | 初期策略 |
|---|---|---|---|
| 画笔、铅笔、橡皮擦、蒙版涂画 | StrokeEngine + DabKernel + MaskKernel | 同一笔迹光栅化；写入目标 buffer 不同 | P0 低延迟（笔迹在页面 WebGPU 上实时渲染，松笔后提交；**压感、倾角依赖平台缺口 G4**）；毛刷物理模型 P3 |
| 选区、语义抠图、羽化 | SelectionGraph + MaskKernel + RegionRef | AI 产候选，C++ 优化边界/布尔/羽化 | P0 混合方案 |
| 移动、裁剪、自由变换、透视 | TransformKernel + Resample | 相同变换矩阵、ROI、滤波器 | P0 仿射；复杂变形 P1 |
| 图层混合、透明度、调整层 | CompositeGraph + ColorPipeline | Premultiplied Alpha、混合与校色 | P0 完整数学基准 |
| 模糊、锐化、滤镜、智能对象 | Effect DAG + Tile Scheduler | 参数变化只重算依赖瓦片 | 高频 P1；艺术画廊 P3 |
| 导入、导出、PSD/PNG/JPEG/RAW | CodecRegistry + AssetStore | 同一分块缓存与色彩元数据管道 | PNG/JPEG/P0；PSD 尽早做兼容闭环 |
| 文本、矢量路径、图层蒙版 | TextShaper + PathKernel + Rasterizer | 文本/路径保留可编辑实体 | 基础 P1；特殊印前 P3 |
| 生成移除、扩图、局部重绘 | ModelProvider + Mask + NewLayer | 模型只产资产/区域，不直接覆写原图 | Agent P0，模型能力按需 P1 |

**附表**：[关系索引工作簿的「末级功能」表](../indexes/Dopame-Prism-Relations.xlsx) 保留原规划中的 2,720 条叶子，追加 C++17 组件候选与审查标记。绝大多数继承上一轮按模块/规则得出的 Owner 映射，**不是逐项人工架构验收的结果**。

## 4. Agent 控制平面：A0–A3 是独立层，不是外挂 MCP

| Agent 子层 | 可读状态 | 可调用内容 | 必须执行的防护 |
|---|---|---|---|
| **A0 System Observer** | OS 窗口/DOM 语义树、App 列表 | `ctx.inspect.snapshot/query/act`（限获准主体） | UI ref 短暂有效；不直接操作裸 GPU buffer |
| **A1 Document Semantic** | DocumentSnapshot、稳定对象 ID、坐标域、图层/依赖、只读预览 | `document.query`, `document.describe`, `region.resolve` | 读取范围与资产授权、脱敏 |
| **A2 Planner & Policy** | 能力注册、Op schema、预算、影响范围 | `edit.propose`, `edit.validate`, `policy.require_approval` | 权限最小化、不得自动批准、版本匹配、审计 |
| **A3 Transaction Executor** | 精确文档 revision、编辑区域、结果摘要 | `edit.preview`, `edit.commit`, `edit.undo`, `job.cancel`, `events.subscribe` | 原子提交、可撤销、冲突返回、可取消 |

### 4.1 Agent 必须具备的编辑语义

**读**：`snapshot(document_id)`、`query(selector)`、`resolve(region/layer)`、`capabilities.list()`。  
**计划**：`propose(intent, base_revision, scope, budget)`、`validate(tx)`。  
**预览**：`preview(tx)` 返回 preview ID 和低分辨率/可见瓦片引用，仍**不更改正式 revision**。  
**写**：`commit(tx, expected_revision, authorization)` 必须提交原子编辑包；错误必须可以区分 `REVISION_CONFLICT`、`PERMISSION_DENIED`、`OUT_OF_BUDGET`、`UNSUPPORTED`。  
**恢复**：`undo(tx_id)`、`cancel(job_id)`，提交结果持久记录。  
**观察**：按文档和操作范围订阅事件，避免 UI Agent 轮询整个窗口。  
**系统集成**：SystemAgent 通过窄接口发起 AppAgent 请求，不经 OS UI 模拟跨越文档权限。

### 4.2 一个真实操作闭环

```text
“去掉杯子，但不要改人物”
  -> A0（如需）找到目标应用
  -> A1 从 DocumentGraph 解析水杯实体/ROI/保护区域
  -> A2 产生 EditTransaction，检查模型和文件权限/费用/预算
  -> S6 ModelProvider 产出候选 asset + matte
  -> A3 edit.preview 创建临时效果/图层（不修改正式 revision）
  -> 内核校验 protected ROI 未被更改 + 人类审阅
  -> A3 edit.commit(expected_revision) 原子写新层并记 journal
  -> 可通过 undo(tx_id) 回滚
```

### 4.3 为什么不把 MCP 作为内核

MCP 是可选的外围工具互操作协议，适合连接外部 Agent；本项目的*核心编辑语义*来自版本化 Document IR、TypeScript/C++17 共用的事务 schema 与受控 RPC。给 UI 控件包一层 MCP 命令不会产生稳定对象引用、并发冲突检测、局部预览、跨进程缓存或安全审批。两者并不矛盾，只是处于不同层次。

## 5. 必须先实现的底层规范（实施准入 Gate）

> **MUST**：任何人类 UI、Agent、插件都必须遵守；**SHOULD**：推荐且改变须记录 ADR；**MAY**：可选增强。每一项必须有 owner、schema、单元/集成测试与版本号。下表的验收值是工程目标/测试示例，不是已经测得的性能事实。

| 规范编号 | 必须实现的定义（MUST） | 最低验收门槛 | 前置依赖 |
|---|---|---|---|
| **SPEC-01 Document IR** | 统一稳定 ID、层级/依赖 DAG、图像尺寸、色彩空间、可扩展节点、版本 | Snapshot 序列化反序列化等价；节点 ID 跨 UI 改版不变 | 无 |
| **SPEC-02 Edit Transaction** | typed Op、expectedRevision、validate/preview/commit/undo、原子性 | 人/Agent 对同文档冲突只允许一方提交；preview 不修改正式状态 | 01 |
| **SPEC-03 Tile/Buffer Ownership** | Tile ID、尺寸/stride/format/ROI、引用计数/生命周期、预算与淘汰 | GPU/CPU 异常或取消后零泄漏、瓦片不会悬挂引用 | 01 |
| **SPEC-04 Color & Alpha** | 内部 working space、ICC 描述、色深、线性光/预乘 Alpha 规则、输出变换 | 参考图像 golden tests，多 GPU/CPU 在容差内一致 | 03 |
| **SPEC-05 CPU/GPU Operator** | C++17 `IImageOp` 和 backend dispatch、CPU fallback、Shader 能力探测 | 同一参数输出误差在定义阈值内；GPU 不可用仍可完成任务 | 03,04 |
| **SPEC-06 Native RPC** | 协议版本、请求 ID、deadline、取消、错误码、幂等键、审计 trace | 重放不重复写入、错误明确、进程重启后可重新握手 | 01,02 |
| **SPEC-07 Data Plane** | 分块导入/写出、校验、AssetRef/TileTicket、限额与传输所有权 | 大于 64 MiB 文档完整读写并通过版本检查；无整幅 JSON 传输 | 03,06 |
| **SPEC-08 Host Permission Broker** | `acde:capabilities`/授权根到 worker 的安全令牌映射、撤权、过期 | 未授权访问被拒、撤权后阻断、Worker 无裸越权路径 | 06,07 |
| **SPEC-09 Agent Runtime** | DocumentSemanticAPI、Policy、Capability Registry、Edit DSL、Event & Audit | 模拟 Agent 可全程读→预览→提交→撤销；不可自动批准敏感权限 | 01,02,06,08 |
| **SPEC-10 Crash Recovery** | WAL / journal / checkpoint、原子输出、schema 迁移、损坏隔离 | 在 commit 任一点杀进程后，文档状态只能为完整旧版或完整新版 | 01,02,07 |
| **SPEC-11 Plugin ABI** | 稳定 C ABI 或 RPC 接口、生命周期、CPU/GPU 资源作用域与权限 | 插件崩溃不破坏文档；可拒绝不兼容版本 | 05,06,08 |
| **SPEC-12 Observability & QA** | FPS/P95、Tile 命中率、延迟/内存/GPU 预算、调度轨迹、复现日志 | 同请求可关联 UI→Backend→Worker→GPU；基线跨平台回归 | 所有核心 |
| **SPEC-13 Packaging & Lifecycle** | 多平台原生二进制来源、校验、启动许可、关闭/重启、签名/发布 | macOS arm64 + Windows x64 + Linux x64: 均能完成本地 C++ 核心图像调用与退出恢复 | 06,08 |

**重要先后**：SPEC-13 是工程启动阶段的**阻塞性 Spike**，虽然编号在后，但必须与 01/02/06 并行最先证明。若 Dopame 无法安全地随应用发布并启动自带 C++ Worker，应立即调整为已获许可的独立 Native 宿主或重新评估部署模型，而不是在未经验证的假设上投入完整 GPU 引擎。

## 6. C++17 核心技术与接口划分

### 6.1 栈与编译目标

| 模块 | 推荐 | 备注 |
|---|---|---|
| UI | TypeScript + React + WebGPU（回退 WebGL2/2D） | 页面负责可见 tile、辅助叠层、交互与**交互期 GPU 算子**；没有可用的 WebGPU（会话 `cpu` 模式、`detour` 模式的画布、Windows 宿主）时降级为 WebGL2 显示 + CPU 算子；`gles` 模式的降级设备单独验证 |
| 应用后端 / System Service | TypeScript + Bun/Node + Dopame `@dopame/acde-api` | 轻任务编排、权限、RPC/文件代理；不要以 JS 重型逐像素计算为主 |
| **核心内核** | **ISO C++17 + CMake/Ninja** | `editor-core`, `editor-worker`, `render-scheduler`, `document`, `assets`；同一份 CPU 算子源码另编 WASM（SIMD、不开线程）供模式 W 使用 |
| GPU 算子（交互） | **WGSL**，页面 WebGPU 执行 | 每个 WGSL 算子都有 C++17 CPU 参考实现与 golden 对照；派发单维不超过 65535，大图用二维派发 |
| CPU | C++17 标量参考实现 + SSE4.1/AVX2 (x64) + NEON (ARM64) | 运行时 dispatch，必须有可比对的 scalar 结果；GPU 不可用也能执行 |
| 原生 GPU（可选，离线） | Metal / D3D12 / Vulkan | **v1.1 降级**：结果无法零拷贝进入页面，只用于离线导出、批处理；待缺口 G3 解决后再评估 |
| 文本/色彩/编解码 | 选型待决定的 ICU/HarfBuzz/FreeType、LittleCMS/OpenColorIO、OpenImageIO/libpng 等 | 许可、跨平台和精度要形成独立 ADR，不能在规范里误称已选定 |
| SDK / 插件边界 | `extern "C"` 的 versioned ABI，或带 schema 的进程 RPC | **不得**把 `std::string`/`std::vector`/异常直接跨不同编译器的公共插件 ABI |

**交叉编译矩阵**：`aarch64-apple-darwin`、`x86_64-apple-darwin`、`x86_64-pc-windows-msvc`、`x86_64-unknown-linux-gnu`（Dopame OS 目标；镜像目前只有 x86_64；内核按 x86-64-v3 构建，原生 Worker 可以以 `-march=x86-64-v3`（AVX2/BMI2）为基线），另加 `wasm32`（模式 W）。这分别是 Dopame 当前桌面运行时的平台目标，并不意味着单台 Linux 机器可以免 SDK/授权构建所有目标：Metal 要 macOS SDK/签名；Windows D3D12 通常用对应 Windows SDK/MSVC 或合规 clang-cl 工具链；Linux 建议可复现容器与最低 glibc 基线。**本产品的 C++17 Worker 需要分别在目标平台编译、签名和验收**。

### 6.2 目录与依赖规则

```text
repo/
  apps/editor-ui/                   # S7: React/TypeScript
  apps/editor-backend/              # S1/S6: Bun/Node adapter + RPC
  desktop/system-agent-service/     # A0: Dopame Desktop Service (可选部署)
  packages/contracts/               # JSON Schema/IDL: SSOT
  native/CMakeLists.txt
  native/include/editor/            # C++17 public contract
  native/src/document/              # S3: DocumentGraph / Txn / Undo
  native/src/operators/             # S4: Brush / Mask / Blend / Geometry
  native/src/scheduler/             # S5: Tile / Caches / GPU/CPU jobs
  native/src/assets/                # S2: Blob / Codec / Chunked IO
  native/src/host/                  # S1: process/IPC platform wrappers
  native/src/gpu/{cpu,offline/{metal,d3d12,vulkan}}/  # 原生 GPU 只作离线可选
  apps/editor-ui/src/gpu/          # WGSL 算子与页面 WebGPU 调度 (S5 GPU 侧)
  native/wasm/                      # 模式 W 的 WASM 构建
  native/src/worker/                # C++17 process entrypoint
  model-providers/                  # local/remote inference connectors
  specs/{adr,rfc,test-vectors}/
  e2e/                               # acde test + native conformance
```

**禁止依赖**：`native/src/document` 导入 React/Dopame；C++ 算子直接调用 `acde:fs`；Agent 模型输出指向裸 GPU 指针；插件直接篡改 DocumentGraph；UI 与后端各自管理不同的 revision；在后端用未授权绝对路径绕过文件授权模型。

### 6.3 示例协议（实际提供可编译的类型定义）

交付包 [EditorKernelContracts.hpp](../kernel-contract/contracts/EditorKernelContracts.hpp) 声明 `IEditorKernel::snapshot/validate/preview/commit/undo/cancel`，`EditTransaction` 带 `expected_revision` 与 `PolicyContext`； `document-ir.schema.json`、`edit-transaction.schema.json`、`native-rpc.schema.json` 定义 wire 形态。C++ 头文件已用 `-std=c++17` 编译通过并运行类型烟雾测试。**它是契约草案，不是图像编辑器或可运行 GPU 实现。**

协议必须记录：`protocol_version`, `request_id`, `trace_id`, `document_id`, `expected_revision`, `idempotency_key`, `principal`, `scopes`, `deadline`, `cancel_token`, `error_code`, `artifact_digest`。正式 wire schema v1.1 前需补齐所选编码（JSON/MessagePack/Protobuf）的二进制演进、向后兼容与认证校验。

### 6.4 Tile 内存规范建议

- 第一版设定一个可配置 Tile 边长（候选 256 或 512 px），经 RGBA16F/Cpu/GPU profile 决定；**不得将候选当成既定最优值**。
- working image 以明确的色彩语义（例如线性 RGB + 预乘 Alpha）进行合成；每个 buffer 标记位深、profile、stride、row alignment、ownership、版本和生命周期。
- 参考值：4096×4096×4×16 bit ≈ **128 MiB**；100 个未压缩同尺寸图层约 **12.5 GiB**，还未算 mip/历史/中间纹理，必须做瓦片化和内存/显存预算。
- 前端只接收当前视口和 LOD 所需的 tile，渲染中不能传整份文档 JSON/Buffer。实测基线 [M]：512² 上传 RGBA8 0.21 ms、RGBA16F 0.36 ms；原生 Worker→页面每块约 1–2 ms；4K 视口 40 块并发 41 ms。
- 页面中的像素放在 ArrayBuffer、WASM 内存或 GPU 缓冲里（不计入 `heapMb`），由 S5 维护预算；JS 对象堆超过 `heapMb` 时页面会被直接终止。
- CPU scalar 是 golden reference，SIMD/GPU 路径用容差矩阵测试；局部笔划以低延迟 provisional preview 呈现，松笔再 commit 正式图层数据。

## 7. 必须实测的 Dopame 关键兼容点

> v1.1：状态列来自 [PLATFORM-BASELINE](PLATFORM-BASELINE.md)（[S] 源码 / [M] macOS 实测：main 源码构建）。Dopame OS 真机结果仍待补。

| 测试编号 | 测试点 | 成功判据 | 未通过时退路 | v1.1 状态 |
|---|---|---|---|---|
| T01 | `acde` / `acdev` 实际 CLI 名称及 SDK 版本 | `--version`, `doctor`, `check`, `dev`, `test` 能在目标机器跑 | 锁定配对工具与 runtime，更新脚本 | [M] ✅ CLI `acdev`；没有可用的正式发布，使用 main 源码构建的 CLI 与运行时（工作区 `build/acdev-main`），记录提交 |
| T02 | ~~`acde:launch.start` 启动 Worker~~ → **Backend `child_process` 启动随包 Worker** | 三平台可启动、通信并随应用退出回收 | — | [S] `launch.start` 只接受已安装 `.desktop`、没有 stdio、宿主上 501 → 改用 Backend；[M] main（macOS 宿主，Bun 和 Node Backend）✅ |
| T03 | App Backend 的 native child_process、生命周期 | 最后窗口关闭时未丢 journal，进程树全部退出 | OS service/外部授权宿主 | [M] main ✅ 进程组回收；自己 `setsid` 的孙进程在 macOS 上残留；journal 落盘时限 3 秒 |
| T04 | 大文件 `readRange` 与 `openWrite/writeChunk` | >1GiB 流式往返一致，`ifVersion` 冲突生效 | File System Access API stream（受授权句柄） | [M] ⚠️ 宿主只有私有目录：256 MiB 分块往返 ✅、16/64 MiB 限制 ✅；会话中的用户目录待测 |
| T05 | 进程间 Tile 传输的吞吐/延迟 | 4K 文档视口 ROI 只传必要 tile，交互不卡顿 | 压缩 tiles/降 LOD，独立预览显示通道 | [M] main ⚠️ 40 块 512² 34–43 ms（约 23–29 fps）→ 只用于视口刷新（ADR-004） |
| T06 | WebGL2 功能与上下文丢失 | 离屏纹理/上传/重建按已支持接口完成 | 主动重新建立 canvas/context/重启视口 | [M] ✅ 可用；没有 PBO；[S] 上下文可恢复 |
| T07 | **页面 WebGPU（WGSL）** 在会话 `wgpu:vulkan` / macOS / Linux 宿主上 | WGSL 算子与 C++ scalar golden 在容差内一致 | CPU fallback（会话 `cpu` 模式、`detour` 模式的画布、Windows 宿主）；`gles` 降级设备另测 | [M] main macOS ✅（计算 pass 2–3 ms，`mapAsync` 不阻塞）；会话待测 |
| T08 | `ctx.inspect` 和 A0 权限边界 | Desktop Service 可读 UI 语义，独立 App 不假设有 Shell module | 应用内 A1/A3 仍完整工作 | [S] `inspect` 只给桌面服务（页面上没有定义）；第三方编辑器跳过 A0 |
| T09 | 独立 App 与 Desktop 增强版打包 | 两个模式分别能启动、权限说明一致 | 拆成单独发行包 | [S] 第三方包装到 `$XDG_DATA_HOME/acde/packages`；原生二进制没有清单字段（缺口 G5） |
| T10 | Agent 并发冲突/中止 | revision 冲突明确；cancel 不留下半个提交 | 单文档串行 writer + journal | 产品自身逻辑 |
| T11 | 指针与数位板输入 | 压力、倾角、合并事件采样率满足笔刷需求 | 鼠标插值笔刷；压感功能标为不可用 | [S] ❌ 页面没有笔的压力与倾角（鼠标按下时 `pressure` 是标准值 0.5）、合并事件是空壳；合成器也没有 tablet-v2（缺口 G4）；[M] 工作区 `ps/os-perf` 修好合并事件后，500 Hz 拖动的样本 65 → 500/秒 |
| T12 | Worker 与模式 W | Worker 并行、瓦片转移、WASM SIMD | 原生 Worker 或单线程 WASM | [M] main ✅（转移 64 MB 0.7–0.9 ms，8 个 Worker 约 5 倍）；SAB 不可传（G1）；尚未进入正式发布 |
| T13 | 运行时版本与形态 | 记录运行时版本或源码提交、`ACDEV_RUNTIME`、会话/宿主、Backend 的 JS 运行时（Bun/Node）、会话的 `ACDE_RENDER` | — | 必填，每次验收记录 |
| T14 | acde-RFC 一致性 | 目标运行时在 app 范围（第一方发行时加 shell 范围）通过 RFC 一致性测试 | 记录未通过项，按 PLATFORM-BASELINE 降级 | [M] main 宿主 fail：`acde:capabilities` 缺失（会话同样缺失，G15）；`minsize` 事件已被删除（G16）；`apps.list` 返回 501 |
| T15 | Backend 传输上限 | 在 Bun 与 Node 两种 Backend 下测请求体与 WebSocket 消息上限 | 分块（单个请求 ≤64 MiB，WebSocket 消息 ≤4 MiB） | [M] main：Bun 请求体 128 MiB、WebSocket 消息 ≤4 MiB；Node 没有 WebSocket（G18） |

## 8. 研发阶段与优先级

| 阶段 | 交付物 | 进入下一阶段的硬条件 |
|---|---|---|
| **G0 — 兼容证明** | C++17 worker demo + Dopame UI + App Backend + 文件分块 + WebGPU tile 预览与一个 WGSL 算子；（第一方发行时）Desktop Service 隔离验证 | T01/T02/T03/T04/T06/T07 在 macOS 宿主（最新运行时，目前为 main 源码构建）通过（v1.2：已由 `work_space/dopame/experiments/` 下的四个实验工程在 main 上完成），并在一台 x86_64 + 真实 Vulkan GPU 的 Dopame OS 机器上复验 |
| **G1 — 核心契约** | Document IR、Edit DSL、Native RPC、Tile/Color/Policy Schema、CI 构建矩阵 | Schema 评审冻结、对抗性冲突测试、C++17 type tests |
| **G2 — 最小可用编辑器** | 图层/蒙版/画笔/变换/混合/Undo/PNG/JPEG/基本 PSD 兼容路线 | 人类编辑与 Agent 编辑可互相撤销并记录 provenance |
| **G3 — 高性能/跨平台** | WGSL GPU 算子全集 + CPU SIMD/WASM 后端、GPU/CPU goldens、缓存/性能目标；（可选）原生离线 GPU 后端 | 4K 测试素材 P95 目标达到工程批准的预算，会话与宿主核心行为一致；压感笔刷依赖缺口 G4 |
| **G4 — AI 原生能力** | 语义 Region、ModelProvider、局部修复、可编辑生成节点、任务编排 | 不破坏 mask/保护区域，失败可重试且输出可验证 |
| **G5 — 专业兼容** | 高级 PSD/PSB、文本/矢量/RAW、插件 SDK、印前/专业长尾 | 商业场景优先级 + round-trip 兼容矩阵驱动 |

**不建议首批复刻**：艺术历史画笔、完整物理毛刷模拟、滤镜画廊全部传统艺术预设、Web Slice、视频时间轴、专色印前长尾、Adobe 云订阅生态和仅 Beta 的实验滤镜。**必须保留扩展协议**：`IImageOp`、`EffectNode`、`BrushProvider`、`CodecProvider`、`ModelProvider`、`PluginCapabilityDescriptor`。

## 9. 规范审核清单

- [ ] 每个持久对象有稳定 ID、schema version、对象所属 Document revision，且与 UI ref 脱钩。
- [ ] 每次修改都走 `validate → preview? → commit`，Agent 不能直接修改底层资产。
- [ ] `fs` / `launch` / 模型网络上传均走授权，敏感权限不由 Agent 自动同意。
- [ ] 任意 GPU 驱动缺失都可以降级 CPU 或给出清楚的能力缺失错误。
- [ ] 每个复杂滤镜有声明式输入输出、ROI/色深/边缘策略、取消语义与 golden tests。
- [ ] 传输大图时只传 tile/AssetRef 或授权分块，不复制每层图像到前端 JS。
- [ ] Native Worker 崩溃后 Document journal 可恢复，未提交版本不泄漏给 UI。
- [ ] macOS/Windows/Linux 发行模式、C++17 ABI、依赖和许可有明确责任人。
- [ ] API 清单中 [P] 条目实机验证前不得被声明为必需能力。
- [ ] 平台能力引用 [PLATFORM-BASELINE](PLATFORM-BASELINE.md)，并注明会话 / 宿主与运行时版本。
- [ ] 每帧反馈（笔刷、拖动预览）不跨进程；跨进程只传视口瓦片、提交结果与资产。
- [ ] 每个 WGSL 算子都有 C++17 CPU 参考实现与 golden 测试。
- [ ] 原生 Worker 在 stdin EOF 时退出、不自行 `setsid`，3 秒内完成 journal 落盘。
- [ ] 条款的平台适配状态与 [PLATFORM-ADAPTATION](PLATFORM-ADAPTATION.md) 一致；核心功能和安全决策不依赖第一方桌面服务。
- [ ] 数据面同时适配 Bun 与 Node 两种 Backend 的上限（HTTP 单个请求 ≤64 MiB，WebSocket 消息 ≤4 MiB）。
- [ ] 25 个 PS 功能域与 2,720 个规划节点的实现映射必须由各领域 Owner 复核，不以自动归类当最终需求确认。

## 10. 官方依据与版本治理

- [1] [Dopame Service API](https://docs.dopame.ai/zh/reference/service/)
- [2] [Dopame Services 指南](https://docs.dopame.ai/zh/guide/services/)
- [3] [acde 模块参考](https://docs.dopame.ai/zh/reference/modules/)
- [4] [Capabilities](https://docs.dopame.ai/zh/guide/capabilities/)
- [5] [Files & Folders](https://docs.dopame.ai/zh/guide/files/)
- [6] [Backend](https://docs.dopame.ai/zh/guide/backend/)
- [7] [Web 兼容性](https://docs.dopame.ai/zh/reference/web/)
- [8] [平台支持](https://docs.dopame.ai/zh/reference/platforms/)
- [9] [编码 Agents](https://docs.dopame.ai/zh/guide/agents/)
- [10] [acde 测试 API](https://docs.dopame.ai/zh/guide/testing/)
- [11] [配置](https://docs.dopame.ai/zh/reference/config/)
- [12] [MCP / 调试工具](https://docs.dopame.ai/zh/guide/mcp/)
- [13] [PLATFORM-BASELINE](PLATFORM-BASELINE.md) 2.4.0 与 [PLATFORM-ADAPTATION](PLATFORM-ADAPTATION.md) 1.3.0：内网源码 libacde `3515cfb`、acdes `231da8d`、acdev `7b091c1`、dopame `8296bef9`、acde-RFC `3bbf237`；本机从源码构建的 main 实测（v1.1 起优先于 [1]–[12]）

每次升级 Dopame CLI / runtime，必须生成 `API_DIFF.md`（新增/删除方法、能力需求变化、平台差异），运行 `acde check --platform`（或安装版相应命令）、端到端测试和 native ABI 回归。所有协议须可追溯到明确 schema 版本/ADR；未经评审不得破坏下游插件和已有文档兼容性。
