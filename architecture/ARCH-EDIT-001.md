# Dopame OS 上的 Agent 原生图像编辑器：C++17 分层架构与底层接口规范

**文档编号**：ARCH-EDIT-001  
**版本**：1.0.0（架构提案，待 ADR 审批）  
**基线日期**：2026-11-20  
**实现目标**：Dopame OS 优先、macOS / Windows / Linux 开发宿主可运行、C++17 高性能内核、Agent 原生文档编辑  
**适用对象**：前端、图像算法、渲染、OS 适配、Agent、QA、构建与安全团队

> **核验边界**：本文将 [D] 官方明确支持、[P] 文档出现但存在平台限制/签名不全、[G] 本项目拟定规范、[T] 需目标机器实测 4 类分开。Dopame API 的权威来源是 `@dopame/acde-api` 当前安装版、配置 schema 和真实运行时；本文不是对其内部内核源码的审计。上一轮 Photoshop 竞品清单共有 25 个功能域、2,720 条末级规划条目；这一数字不是 Adobe 官方独立功能数量，也未全部通过 Photoshop 实机验证。

## 0. 一页决策摘要

**ADR-001** — **C++17 是所有像素数据、文档真相源和性能敏感计算的主实现语言**。不再以 Rust 为主内核；允许 Objective-C++ (`.mm`) 对 Metal 接口封装、HLSL/GLSL/Metal Shading Language 用于 GPU Shader、TypeScript 用于 UI 与应用编排。业务数据不得在 JS 中复制成另一个权威文档。

**ADR-002** — **Dopame 只适配，不侵入核心**：JS 页面负责视图，App Backend 负责受控 RPC，C++17 原生 Worker 负责文档/渲染/编解码。Desktop Service 负责跨应用系统级 Agent；普通独立 App 不把该 Service 设为必需依赖。

**ADR-003** — **Agent 语义并非 UI 自动化**：`acde:inspect` 仅提供 OS UI 语义树和临时 UI ref；产品另建 `DocumentSemanticAPI` + `Typed Edit Transaction` + `PolicyBroker` + `AuditLog`，人类 UI 与 Agent 同一事务入口。

**ADR-004** — **零拷贝不是启动假设**：Dopame 未公开承诺把原生 GPU 纹理跨进程导入 WebGL2。首版先采用可验证的压缩/原始瓦片回传 + WebGL2 纹理上传，随后用能力探测逐平台升级共享资源路径。

**ADR-005** — **构建与部署解耦**：CMake/C++17 负责 Native 三平台构建；Dopame 工具只处理前端、应用 Backend、Desktop Service 和已确认的打包路径。Native 二进制放置、签名、启动权限与生命周期必须通过 Spike 验证，不能预设 acde 自动安装它。

**ADR-006** — **类型化协议先于实现**：先冻结 Document IR、事务、IPC、Tile、Color、Capability/Policy、Plugin ABI、Crash Recovery 规范，再并行实现画笔、蒙版、变换、生成与滤镜。

## 1. 官方现有接口核查（2026-11-20）

### 1.1 官方模块及权限层级

以下模块名称均来自 [Dopame 模块参考](https://docs.dopame.ai/zh/reference/modules/)，具体方法清单见关系索引工作簿的「宿主接口基线」表（146 条记录，统计包含运行时行为/开发工具接口组，不应误读为 146 个互不相关的 API）。

| 类别 | 官方模块 | 官方状态 | 图像编辑器的使用位置 |
|---|---|---|---|
| 独立应用常用 | `acde:window`, `acde:capabilities`, `acde:apps`, `acde:open` | [D] | 窗口、能力探测、应用互通 |
| 文件与关联 | `acde:fs`, `acde:openPath`, `acde:handlers` | [D] 有权限约束 | 文件选择、授权根、分块导入与交付 |
| 原生程序/终端 | `acde:launch`, `acde:terminal` | [D] 用户授权；`embed` 仅 Dopame OS | Native 启动 Spike；终端仅开发/诊断 |
| Linux 专有 | `acde:network`, `acde:office` | [P] 平台限定 | OS 可选集成，图像内核不依赖 |
| Shell 层 | `acde:session`, `acde:desktops`, `acde:packages`, `acde:windows`, `acde:desktop`, `acde:setDefault`, `acde:permissions` | [D] Shell / 系统应用限制 | 桌面管理、授权和系统 Agent |
| Agent 观察/行为 | `acde:inspect`（`snapshot`、`act`、`run`、`open`、`query`） | [D] Shell / Service 可接入 | A0 系统级语义观察，不等于编辑器内核 API |
| 服务自定义模块 | Desktop `ServiceFactory` 返回 `api` 命名空间，页面调用 `acde:<命名空间>` | [D] 依赖服务所在 Desktop | 系统 Agent Service 发布的专用 API |
| 另见平台表 | `acde:system`, `acde:bluetooth`, `acde:audio`, `acde:devices`, `acde:power`, `acde:input`, `acde:display` | [P] 平台页提及，模块参考无稳定签名 | 保留 feature detection，不作为 P0 依赖 |

**严禁混同的三类接口**：

- **开发 Agent**：[编码 Agent 指南](https://docs.dopame.ai/zh/guide/agents/)提供 acde skill、`acde inspect/act/query`、`acde test` 和可选 `acde mcp`；它帮助 Agent 开发/调试应用，**不是**图像编辑产品内部的 Agent Runtime。
- **Dopame System UI Agent 入口**：`acde:inspect` 和 `ServiceContext.inspect?` 允许系统级观察/操作窗口/控件。`w1`、`w3.12` 等 ref 非文档稳定对象 ID。
- **产品自研 Agent Runtime**：稳定 DocumentGraph 对象引用、修图任务执行、回滚、权限与资源预算，**必须自己实现**。目前没有找到官方定义的“通用像素/图层 Agent 编辑协议”。

### 1.2 ServiceFactory 与 Agent 进程边界（[D]）

`ServiceFactory(ctx)` 接口包括：

- `ctx.name/package/state/native/env/inspect?`（上下文）；`ctx.log(line)`（日志）；`ctx.spawn(argv,{cwd,env,onLine,onExit})`（子进程，`ServiceProcess {pid,write,end,kill}`）；`ctx.import('acde:windows')` 等（仅允许桌面在 `modules` 中授予的 Shell 模块）。
- 返回 `ServiceInstance {api, sync?, close?}`。`api` 是命名空间到对象的映射，调用需可结构化克隆，支持回调；`sync` 是启动时调用一次并缓存结果的静态配置方法清单，而非每帧图像执行通道。
- Service 随 Desktop 生命周期启停，应用配置的 `services` 列表是**强依赖**；没有该 Desktop 的独立运行场景无法直接复用此入口。`ctx.spawn()` 的 `write` 和 `onLine` 属于文本/行交互，不应假定有无拷贝纹理或高吞吐裸二进制流。

来源：[Service API](https://docs.dopame.ai/zh/reference/service/) / [Service Guide](https://docs.dopame.ai/zh/guide/services/) 。

### 1.3 文件、后端与图形 API 的关键限制

| 官方约束 | 设计后果 | 证据 |
|---|---|---|
| `acde:fs` 的普通整文件 read/write 最多 64 MiB；`readRange`、`writeChunk` 单次最多 16 MiB；支持 `openWrite/commitWrite/abortWrite` 等分块流程 | 不能整幅传大 PSD；实现流式资产摄取、版本冲突与事务写入 | [文件指南](https://docs.dopame.ai/zh/guide/files/) |
| 应用看到的是 root ID/用户授权句柄而非任意绝对路径 | 不应把 UI 文件地址直接交给任意 C++ 原生进程；需 Access Broker | 同上 |
| 标准 WebGL1/2 跨桌面宿主，WebGPU 当前 Linux/Dopame OS 可用 | 统一 UI 视口用 WebGL2，原生计算用 Metal/D3D12/Vulkan | [Web 兼容性](https://docs.dopame.ai/zh/reference/web/) / [平台支持](https://docs.dopame.ai/zh/reference/platforms/) |
| `OffscreenCanvas`、`createImageBitmap` 不支持；WebGL context 恢复不完整；PBO 上传/读回不可作为依赖 | 预览回传与 GPU 上传必须有 fallback，不采用 Chromium 专属假设 | [Web 兼容性](https://docs.dopame.ai/zh/reference/web/) |
| 页面 V8/自研渲染器，应用每窗 JS heap 默认 256 MiB | JS 不持有全部高位深像素；只保存 UI state/可见瓦片 | [配置](https://docs.dopame.ai/zh/reference/config/) |
| App Backend 在 Bun/Node 上运行，同源 `fetch('/api')`；后端按窗口生命周期启停；socket/pipe 路径受宿主管理 | 控制面可用，Native RPC/二进制 Data Plane 仍需建立，退出时保存 journal | [Backend](https://docs.dopame.ai/zh/guide/backend/) |
| 文档中 CLI 出现 `acde` 与 `acdev` 两种表述 | 本机以 `--help/--version` 和装入版本的 skill/schema 为准，构建脚本统一使用实际命令 | [配置](https://docs.dopame.ai/zh/reference/config/) / [Agent 指南](https://docs.dopame.ai/zh/guide/agents/) |

**文档差异提醒**：`acde:fs` 模块参考页列出的接口比文件指南中的大文件分块接口少；权限指南对某些共享根批准时机的描述也可能随版本变化。应以安装版本 TypeScript SDK、`acdev check`/`acde check` 和真实行为为准。不能仅凭网页宣称接口在所有平台均通过验证。

## 2. 分层规范：S0–S7，另设 A0–A3 Agent 控制平面

[系统分层架构](../Dopame-PS-Atlas.html#home)

**图 1 — 逻辑层次**。层数不等于进程数，也不等于单向函数调用链；S3 文档内核调用 S4/S5 提交执行，图中由上到下仅展示职责归属。

| 层 | 唯一责任 | 主要技术 | 禁止越界 | 对外接口 |
|---|---|---|---|---|
| **S7 表现/交互** | 画布、面板、快捷键、压力事件、可访问语义、预览编排 | React/TS, WebGL2, CSS | 不保存权威图层像素，不直接编辑引擎内存 | `UiIntent`, `ViewportTile` |
| **S6 应用与 AI 编排** | 编辑 UseCase、语义目标解析、模型 Provider、任务拆分 | TypeScript, JS Backend | 不跳过事务与权限；不自行维护第二份 DocumentGraph | `EditPlan`, `ModelJob` |
| **S5 执行/调度** | Tile 调度、CPU/GPU 资源/缓存、ROI/优先级、取消 | C++17, thread pool, GPU backend | 不决定文档/Agent 权限 | `RenderRequest`, `JobHandle` |
| **S4 算法原语** | Brush、Composite、Geometry、Mask、Color、Text、Effect | C++17, SIMD, compute shaders | 不感知 React/OS 文件授权 | `IImageOp`, `KernelDescriptor` |
| **S3 文档/事务** | 稳定 ID、Document IR、效果依赖 DAG、Revision、Undo、原子提交 | C++17 | Agent/UI/插件不可绕过它修改存储 | `DocumentQuery`, `EditTransaction` |
| **S2 资产/传输** | Codec、块存储、哈希、受控文件写入、跨进程二进制协议 | C++17, codec plugins, IPC | 不保存授权外的路径、不要把大像素塞 JSON | `AssetRef`, `TileTicket` |
| **S1 Dopame 适配** | 用户权限、窗口/文件、后端控制、Desktop Service、C++ Worker 监督 | TypeScript, Bun/Node, Dopame API | 不执行重卷积、复杂合成 | `HostBridge`, `ProcessSupervisor` |
| **S0 OS/硬件** | GPU driver, memory, file security, hardware | Metal/D3D12/Vulkan, POSIX/Win32 | 不保有产品文档语义 | `IGpuDevice`, `IFileHandle` |

### 2.1 进程形态及两种部署

```text
Dopame UI App (V8 / React / WebGL2)
  └── same-origin fetch -> App Backend (Bun / Node)
       ├── Auth/Session/Capability Broker
       ├── Native RPC Client + Binary Tile Gateway
       └── C++17 editor-worker (独立可测试的原生进程)
            ├── DocumentGraph + Transaction + Undo + AssetStore
            ├── Brush/Mask/Blend/Geometry/Color/Effect/Codec
            └── CPU SIMD + GPU Metal/D3D12/Vulkan

Dopame Desktop 增强部署（不能取代独立 App 路径）
  └── Desktop Service (ServiceFactory, ctx.inspect, ctx.spawn)
       └── SystemAgent -> 受限 AppAgentGateway -> App Backend
```

**模式 A：Standalone**。UI + Backend + C++17 worker + 应用内 Agent；不要求 `services`。适合 macOS/Windows/Linux 宿主运行。Native Worker 的启动方式仍需目标系统实测。  
**模式 B：Desktop-Enhanced**。在 Dopame OS 的 Desktop 中额外运行 JS SystemAgent Service；可用 `ctx.inspect` 与获准的 Shell 模块完成跨应用感知；回调应用内的 Gateway 请求编辑，不能直接开无授权文件/任意修改图层。

[进程拓扑](../Dopame-PS-Atlas.html#home)

## 3. Photoshop 功能树到共享 C++17 原语的映射

[复用图](../Dopame-PS-Atlas.html#components)

**核心规则**：PS 功能树是产品能力树，C++17 内核是**原语与数据依赖树**。两个编辑工具只要共享相同数学计算或资源生命周期，就不应重复实现整个算子。每个末级功能应标 `owner_layer`, `shared_primitive`, `agent_operation`, `priority`, `availability_status`, `acceptance_test`。

| PS 功能组 | 统一 C++17 服务/算子 | 复用关系 | 初期策略 |
|---|---|---|---|
| 画笔、铅笔、橡皮擦、蒙版涂画 | StrokeEngine + DabKernel + MaskKernel | 同一笔迹光栅化；写入目标 buffer 不同 | P0 低延迟；毛刷物理模型 P3 |
| 选区、语义抠图、羽化 | SelectionGraph + MaskKernel + RegionRef | AI 产候选，C++ 优化边界/布尔/羽化 | P0 混合方案 |
| 移动、裁剪、自由变换、透视 | TransformKernel + Resample | 相同变换矩阵、ROI、滤波器 | P0 仿射；复杂变形 P1 |
| 图层混合、透明度、调整层 | CompositeGraph + ColorPipeline | Premultiplied Alpha、混合与校色 | P0 完整数学基准 |
| 模糊、锐化、滤镜、智能对象 | Effect DAG + Tile Scheduler | 参数变化只重算依赖瓦片 | 高频 P1；艺术画廊 P3 |
| 导入、导出、PSD/PNG/JPEG/RAW | CodecRegistry + AssetStore | 同一分块缓存与色彩元数据管道 | PNG/JPEG/P0；PSD 尽早做兼容闭环 |
| 文本、矢量路径、图层蒙版 | TextShaper + PathKernel + Rasterizer | 文本/路径保留可编辑实体 | 基础 P1；特殊印前 P3 |
| 生成移除、扩图、局部重绘 | ModelProvider + Mask + NewLayer | 模型只产资产/区域，不直接覆写原图 | Agent P0，模型能力按需 P1 |

**附表**：[关系索引工作簿的「末级功能」表](../indexes/Dopame-PS-Relations.xlsx) 保留原规划中的 2,720 条叶子，追加 C++17 组件候选与审查标记。绝大多数继承上一轮按模块/规则得出的 Owner 映射，**不是逐项人工架构验收的结果**。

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
| UI | TypeScript + React + WebGL2 | WebGL2 负责可见 tile、辅助叠层和交互，不是 PSD 核心算法 |
| 应用后端 / System Service | TypeScript + Bun/Node + Dopame `@dopame/acde-api` | 轻任务编排、权限、RPC/文件代理；不要以 JS 重型逐像素计算为主 |
| **核心内核** | **ISO C++17 + CMake/Ninja** | `editor-core`, `editor-worker`, `render-scheduler`, `document`, `assets` |
| CPU | C++17 标量参考实现 + SSE4.1/AVX2 (x64) + NEON (ARM64) | 运行时 dispatch，必须有可比对的 scalar 结果；GPU 不可用也能执行 |
| macOS GPU | Metal + Objective-C++ `.mm` 包装 | GPU 资源由 C++17/Obj-C++ 原生进程拥有 |
| Windows GPU | D3D12 + HLSL | MSVC 工具链、DXC 编译与设备失效回退 |
| Linux / Dopame OS GPU | Vulkan + SPIR-V | Vulkan loader/driver 版本与设备能力检查 |
| 文本/色彩/编解码 | 选型待决定的 ICU/HarfBuzz/FreeType、LittleCMS/OpenColorIO、OpenImageIO/libpng 等 | 许可、跨平台和精度要形成独立 ADR，不能在规范里误称已选定 |
| SDK / 插件边界 | `extern "C"` 的 versioned ABI，或带 schema 的进程 RPC | **不得**把 `std::string`/`std::vector`/异常直接跨不同编译器的公共插件 ABI |

**交叉编译矩阵**：`aarch64-apple-darwin`、`x86_64-apple-darwin`、`x86_64-pc-windows-msvc`、`x86_64-unknown-linux-gnu`。这分别是 Dopame 当前桌面运行时的平台目标，并不意味着单台 Linux 机器可以免 SDK/授权构建所有目标：Metal 要 macOS SDK/签名；Windows D3D12 通常用对应 Windows SDK/MSVC 或合规 clang-cl 工具链；Linux 建议可复现容器与最低 glibc 基线。**本产品的 C++17 Worker 需要分别在目标平台编译、签名和验收**。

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
  native/src/gpu/{metal,d3d12,vulkan,cpu}/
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
- 前端的 WebGL2 只接收当前视口和 LOD 所需的 tile，渲染中不能传整份文档 JSON/Buffer。
- CPU scalar 是 golden reference，SIMD/GPU 路径用容差矩阵测试；局部笔划以低延迟 provisional preview 呈现，松笔再 commit 正式图层数据。

## 7. 必须实测的 Dopame 关键兼容点

| 测试编号 | 测试点 | 成功判据 | 未通过时退路 |
|---|---|---|---|
| T01 | `acde` / `acdev` 实际 CLI 名称及 SDK 版本 | `--version`, `doctor`, `check`, `dev`, `test` 能在目标机器跑 | 锁定配对工具与 runtime，更新脚本 |
| T02 | `acde:launch.start` 对带签名自带 C++ Worker 的路径与授权 | 三平台经用户批准后可启动并退出；资源可回收 | App Backend 自进程管理的合法路径；无法部署则更改产品 packaging |
| T03 | App Backend 的 native child_process、生命周期 | 最后窗口关闭时未丢 journal，进程树全部退出 | OS service/外部授权宿主 |
| T04 | 大文件 `readRange` 与 `openWrite/writeChunk` | >1GiB 流式往返一致，`ifVersion` 冲突生效 | File System Access API stream（受授权句柄） |
| T05 | 进程间 Tile 传输的吞吐/延迟 | 4K 文档视口 ROI 只传必要 tile，交互不卡顿 | 压缩 tiles/降 LOD，独立预览显示通道 |
| T06 | WebGL2 功能与上下文丢失 | 离屏纹理/上传/重建按已支持接口完成 | 主动重新建立 canvas/context/重启视口 |
| T07 | macOS Metal / Windows D3D12 / Linux Vulkan | GPU backend 和 scalar golden images 在预定容差内一致 | CPU fallback、分平台 feature gating |
| T08 | `ctx.inspect` 和 A0 权限边界 | Desktop Service 可读 UI 语义，独立 App 不假设有 Shell module | 应用内 A1/A3 仍完整工作 |
| T09 | 独立 App 与 Desktop 增强版打包 | 两个模式分别能启动、权限说明一致 | 拆成单独发行包 |
| T10 | Agent 并发冲突/中止 | revision 冲突明确；cancel 不留下半个提交 | 单文档串行 writer + journal |

## 8. 研发阶段与优先级

| 阶段 | 交付物 | 进入下一阶段的硬条件 |
|---|---|---|
| **G0 — 兼容证明** | C++17 worker demo + Dopame UI + App Backend + 文件分块 + WebGL2 tile 预览；Desktop Service 隔离验证 | T01/T02/T03/T04/T06 至少在主开发平台通过 |
| **G1 — 核心契约** | Document IR、Edit DSL、Native RPC、Tile/Color/Policy Schema、CI 构建矩阵 | Schema 评审冻结、对抗性冲突测试、C++17 type tests |
| **G2 — 最小可用编辑器** | 图层/蒙版/画笔/变换/混合/Undo/PNG/JPEG/基本 PSD 兼容路线 | 人类编辑与 Agent 编辑可互相撤销并记录 provenance |
| **G3 — 高性能/跨平台** | Metal/D3D12/Vulkan Backend、GPU/CPU goldens、缓存/性能目标 | 4K 测试素材 P95 目标达到工程批准的预算，三平台核心行为一致 |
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

每次升级 Dopame CLI / runtime，必须生成 `API_DIFF.md`（新增/删除方法、能力需求变化、平台差异），运行 `acde check --platform`（或安装版相应命令）、端到端测试和 native ABI 回归。所有协议须可追溯到明确 schema 版本/ADR；未经评审不得破坏下游插件和已有文档兼容性。
