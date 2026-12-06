# Dopame OS 上的 Agent 原生图像编辑器：C++17 分层架构与底层接口规范

**文档编号**：ARCH-EDIT-001  
**版本**：1.3.3（2026-12-06 新增 ADR-013 精度契约与 §11.8；1.3.2 同日新增 §11.7 四个基础问题与有理时间的依据；1.3.1 同日新增 ADR-012 状态所有权与作用域、§11.6；1.3.0 同日承接系统审查报告，新增 ADR-009–011 与 §11–§13；此前按平台源码、main 源码构建实测与 RFC 一致性修订，2026-11-21 三轮、11-22 一轮上游差分；待 ADR 审批）  
**基线日期**：2026-11-20 · **修订日期**：2026-12-06（各版变更见 [CHANGELOG](../CHANGELOG.md)）  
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

**ADR-009（v1.3.0 新增，产品方向已确定）** — **共享媒体内核从图像编辑器起步**：产品方向是让图像、剪辑、动态图形和矢量绘图在同一项目中协作（审查报告 §8.1，决策 `decision.media`）。可编辑的源对象留在所属领域：图像域拥有图层，矢量域拥有路径，合成域拥有关键帧，剪辑域拥有轨道上的片段。共享层只提供跨域引用、版本和求值所需的信息，由六个提议组件承担（§11.2）。这些接口先在现有图像 Worker 中实现；只有解码设备、进程隔离或部署方式提出实际要求时，才把某个服务拆成独立进程。第一份跨域工程必须在重开后继续编辑四种对象，并且只有这个用例证实可复用的组件才列入共用内核（审查报告 T21）。

**ADR-010（v1.3.0 新增）** — **发布构建保持 C++17，另设 C++23 验证构建**（审查报告 §10，决策 `decision.standard`）。多媒体内核眼下需要的资产身份、时间与资源所有权契约都能在 C++17 上完成，而切换默认标准本身不解决瓦片复制、解码吞吐或 GPU 驻留问题，所以发布基线不变。验证构建的价值在于让文字编码（C++20 起 `u8` 字面量的元素类型是 `char8_t`）、标准库缺项和平台差异在模块较少时暴露出来。默认值切换之前，源代码必须同时能以 C++17 和 C++23 编译，编辑器 `AGENTS.md` 的“C++17 only”对生产代码继续有效。切换按 §12.3 的四步进行。另外，原生 CMake 声明的最低版本 3.20 与实际用到的 `$<LINK_LIBRARY:WHOLE_ARCHIVE,…>`（CMake 3.24 引入）不符，最低版本按 3.24 记（§12.4）。

**ADR-011（v1.3.0 新增）** — **第三方实现只替换有边界的一段**（审查报告 §9，决策 `decision.reuse`）。对象身份、事务、缓存所有权和专有格式契约（PSD 源块、日志、撤销）留在 Prism，第三方库只承担字节或像素上的一段计算。引入顺序是先验证有界解压（TIFF 条带的 `inflate_exact` 调用点）和独立的质量对照（LibTIFF、Skia PathOps、OpenCV），再依据同机实测的瓶颈扩大替换范围。每项试验只改变一个边界，并保留原实现作同输入对照；集成前须通过同输入读回、错误语义和整项资源成本三项验证（§13）。发行配置另记许可、链接方式、包大小、可部署平台和更新责任。

**ADR-012（v1.3.1 新增）** — **状态所有权与作用域**：每一份可变状态都属于一个具名上下文，状态的寿命不长于它的上下文。上下文共七种：应用程序全局配置属于 Application Context，工作区状态属于 Workspace Context，文档数据及缓存属于 Document Context，图层相关缓存以“文档 id + 图层 id + 版本”为键挂在所属文档上，临时工具编辑草稿属于所属文档的 Tool Session，渲染中间资源属于 Render Context，测试状态属于每个测试各自的 Test Context。由此有六条规则：模块作用域（页面的模块顶层，Worker 的命名空间作用域与函数内 `static`）只放不可变数据；每个派生缓存写明它的键和让它失效的事件；图层 id 不单独做跨文档的键，因为复制文档会复制图层 id；工具草稿的寿命独立于活动文档，切走时停放、关闭文档时释放；测试之间不共享可变状态；不同文档上的并发调用不得串扰，Worker 里进程级的可变量只允许显式共享、线程安全、按值做键的缓存。起因是 2026-12-06 审计对账里的三处串扰：操控变形的网格缓存只按图层 id 区分，校样色域缓存是函数内静态量，历史上限是可变静态字段。它们的共同原因是状态的所有者、作用域和寿命没有约束，而媒体内核会带来更多文档、更多领域和以后的并发调用方（§11），所以这条规则作为架构约束，而不是逐个修变量。执行方式是两项只减不增的门禁（页面的模块级可变状态、Worker 的可变静态量），例外表的初值来自编辑器 `docs/state-inventory.md` 的盘点。迁移先修上述三处，再立门禁，然后按上下文分批搬迁。上下文与现有对象的对应、门禁与迁移顺序见编辑器 [docs/media-kernel.md](../../docs/media-kernel.md) §9。

**ADR-013（v1.3.3 新增）** — **精度契约（Precision Contract）**：精度是类型描述的一部分，而不是测试之后才发现的结果。每个缓冲区描述带一个精度描述（样本类型、位深、编码与范围，按媒体另有扩展），每个算子声明它接受的输入精度、计算精度、中间精度、输出精度，以及声明的损失或误差上界。构造处理链（渲染图、滤镜堆栈、导出管线，以后的时间线与音频图）时，检查器比较相邻两步的声明：没有声明的收窄是构造期错误，有意的收窄必须带声明的损失，并一路传到导出报告与界面。由此，“处理链上没有未声明的精度损失”成为可以在建链时检查的架构性质（SPEC-12 §11）。契约的目的是选对计算路径，而不是处处使用最高精度：输入、输出与误差预算都允许时选 8 位快路径，需要时选 Float32。起因是 2026-12-06 用户对 16 位能力的要求：能打开、保存 16 位文件不等于原生 16 位处理，而编辑器 main `35c8d68a` 的 140 个 op 里有 49 个在 16 位文档中按 8 位计算且不告知用户（编辑器 `docs/precision.md`）。媒体内核（ADR-009）会把同一个问题带到视频的 10 与 12 位、音频的 24 与 32 位、矢量的坐标与求交误差上，所以它作为内核契约，而不是逐个算子修补。描述符与声明是具名上下文（ADR-012）里的不可变数据。实施边界、六个领域管理的精度与图像阶段的第一步见 §11.8。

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
| **核心内核** | **ISO C++17 + CMake/Ninja** | `editor-core`, `editor-worker`, `render-scheduler`, `document`, `assets`；同一份 CPU 算子源码另编 WASM（SIMD、不开线程）供模式 W 使用。v1.3.0：CMake 实际最低 3.24；C++23 只作验证构建（ADR-010、§12） |
| GPU 算子（交互） | **WGSL**，页面 WebGPU 执行 | 每个 WGSL 算子都有 C++17 CPU 参考实现与 golden 对照；派发单维不超过 65535，大图用二维派发 |
| CPU | C++17 标量参考实现 + SSE4.1/AVX2 (x64) + NEON (ARM64) | 运行时 dispatch，必须有可比对的 scalar 结果；GPU 不可用也能执行 |
| 原生 GPU（可选，离线） | Metal / D3D12 / Vulkan | **v1.1 降级**：结果无法零拷贝进入页面，只用于离线导出、批处理；待缺口 G3 解决后再评估 |
| 文本/色彩/编解码 | v1.3.0：已采用 HarfBuzz、FreeType、Little CMS 2.16、zlib 与 stb（§13.1）；ICU、OpenColorIO、OpenImageIO 等仍未选定 | 新增库按 ADR-011 逐项试验；许可、跨平台和精度各自记录，不能在规范里误称已选定 |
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

v1.3.0：多媒体内核的四个阶段（§11.4）与 G0–G5 并行推进，不改变 G 阶段的进入条件。图像侧的原稿保护修复（审查报告 T01–T04）优先于跨域原型。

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
- [ ] （v1.3.0）显示代数只用于使缓存失效；PSD 源块的复用以内容身份和链接身份为准（SPEC-01 §10）。
- [ ] （v1.3.0）覆盖原稿前完成兼容性预检，预检与写入使用同一份已编码资产（SPEC-10 §10）。
- [ ] （v1.3.0）发布记录逐文件登记通过、失败与缺测，必测语料缺席不算通过（SPEC-12 §10）。
- [ ] （v1.3.0）C++23 验证构建与 C++17 发布构建在每个承诺平台分别登记，缺测不记为通过（ADR-010、SPEC-13 §10）。
- [ ] （v1.3.0）每个新增第三方库只替换一个有边界的调用点，并保留原实现作对照（ADR-011）。
- [ ] （v1.3.1）新增的可变状态属于一个具名上下文；模块作用域与函数内 `static` 只放不可变数据，例外表只减不增（ADR-012）。
- [ ] （v1.3.3）新增或修改写文档像素、合成、颜色转换、导入或导出的路径，在算子登记表里声明输入、计算、中间与输出精度；收窄要么满足误差预算，要么作为损失告知用户（ADR-013、SPEC-12 §11）。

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
- [14] 系统审查报告（PSDo，2026-12-06，审查 Prism `419a77f3`，同级项目 PhotoCraft）：规格包内 `PSDo_系统审查报告_机器可读版.zip`，工作区解压副本 `archive/2026-12-06_psdo-review/`。本文与各 SPEC 写作“审查报告 §x.y / Tnn”

每次升级 Dopame CLI / runtime，必须生成 `API_DIFF.md`（新增/删除方法、能力需求变化、平台差异），运行 `acde check --platform`（或安装版相应命令）、端到端测试和 native ABI 回归。所有协议须可追溯到明确 schema 版本/ADR；未经评审不得破坏下游插件和已有文档兼容性。

## 11. 多媒体内核与共享组件（v1.3.0，提议）

本节承接审查报告第 8 章。产品方向已由 ADR-009 确定；本节列出的组件、接口和阶段则是审查报告的提议，在 `419a77f3` 上都还没有实现，也没有经过跨域用例的验证。下文凡写“现状”的，是审查报告在 `419a77f3` 上的观测；凡写“设计”“验收”的，是建议。

审查报告的任务号 T01–T22 与本文 §7 的兼容测试编号 T01–T15 是两套编号。本文和各 SPEC 引用审查任务时一律写成“审查报告 Tnn”，单写 Tnn 时指 §7 的测试项。

### 11.1 领域对象与交付边界

每个领域保存自己的可编辑对象，并对其可再编辑性负责。图像编辑是迁移起点，其余三个领域是规划范围（审查报告 §8.1）。

| 领域 | 产品参照 | 可编辑对象 | 该领域负责保存 | 在 Prism 中的状态 |
|---|---|---|---|---|
| 图像编辑 | Photoshop | 图层、蒙版、调整层、智能对象 | 编辑区域、图层结构与 PSD 源块 | 已实现的迁移起点 |
| 矢量绘图 | Illustrator | 画板、路径节点、描边与填充 | 曲线控制点与可撤销的路径操作 | 规划中的领域模型 |
| 动态图形 | After Effects | 合成、效果节点、关键帧与预合成 | 给定时间和区域的图像及其依赖 | 规划中的领域模型 |
| 影音剪辑 | Premiere Pro | 序列、轨道、片段、转场与音频区间 | 剪切点、源入出点和轨道编排 | 规划中的领域模型 |

下图按层次画出提议的结构。最上层是三类调用方的适配器，第二层是四个领域，第三、四层是共享服务，最下层是今天已有的图像 Worker 部件，虚线表示“现有部件是该服务的起点”。

```mermaid
flowchart TB
  subgraph GW[入口与适配]
    UI[UI 适配]
    AGT[Agent 适配]
    PLG[插件适配]
  end
  subgraph DOM[领域]
    IMG[图像]
    VEC[矢量]
    MOT[合成]
    CLP[剪辑]
  end
  subgraph PRJ[项目服务]
    AST[资产目录]
    TXN[命令与版本]
    DEP[依赖与失效]
  end
  subgraph EXE[执行与值类型]
    SCH[作业与预算]
    TIM[时间与格式]
  end
  subgraph NOW[现有图像 Worker]
    STORE[AssetStore]
    KH[事务与日志]
    GEN[显示代数]
    POOL[线程池与瓦片]
  end
  GW --> DOM
  DOM --> TXN
  DOM --> AST
  DOM --> DEP
  TXN --> DEP
  DEP --> SCH
  DOM --> TIM
  STORE -.-> AST
  KH -.-> TXN
  GEN -.-> DEP
  POOL -.-> SCH
```

### 11.2 六个提议组件

六个组件的每一项都分开记录现状、设计、边界与验收（审查报告 §8.2，`planning/components/`）。

| 组件 | 所在层 | 现状（419a77f3） | 设计 | 边界 | 验收 |
|---|---|---|---|---|---|
| 资产目录与持久引用 | 项目服务 | 现有 AssetStore 暂存上传和导出内容，条目受租约约束。 | 为项目资产保存稳定标识、内容版本、定位信息与固定或跟随策略。 | 原始路径可以改变，受租约约束的传输句柄不能作为永久引用。 | 移动外部文件后重新定位，固定版本仍可重放，跟随引用明确报告新版本。 |
| 命令、版本与日志 | 项目服务 | Worker 按预期版本提交单文档事务，写入变动和日志后才发布版本。 | 各领域把编辑命令交给同一套版本校验、提交回执和恢复机制。 | 一个文档内保持原子性，多个文档组成的作业记录每步结果和补偿状态。 | 构造第二步冲突，核对回执、已提交版本、撤销边界与断线重试的副作用。 |
| 依赖、失效与派生缓存 | 项目服务 | 图层显示已有失效代数，PSD 写出还要判断导入源块能否复用。 | 以源资产版本为起点传播受影响的空间区域和时间区间，再按效果邻域扩展。 | 显示代数、可编辑对象身份和派生缓存键各有不同寿命。 | 改动一个标识后核对所有跟随者，独立素材以及固定旧版本的快照仍命中原缓存。 |
| 时间、采样与格式描述 | 公共值类型 | 现行图像文档可以作为不随时间变化的源，原有图层无需逐帧存储。 | 时间使用整数值与有理时基，区间左闭右开，帧和音频采样在边界显式换算。 | 颜色描述带原色、传递函数、范围和 alpha 规则，印前原墨随印版保存。 | 用 30000/1001 帧率和 48 kHz 音轨做切点往返，按既定舍入规则验证首尾位置。 |
| 作业、预算与缓冲区 | 执行服务 | Prism 已有线程池、写时复制瓦片和独立的 GPU 视口缓存。 | 作业按时限与优先级调度，CPU 内存、GPU 显存及暂存盘分别记账。 | 缓冲区携带所有者、步长、设备和释放方式，领域模型只持有稳定引用。 | 并发预览和导出时记录峰值与等待，取消后释放临时资源并保住上次成功的输出。 |
| 适配层与 Agent 协议 | 入口与适配 | 页面和后端已通过帧协议调用 Worker，对外编辑路由 `/agent/*` 返回 501。 | UI、Agent 和插件各自适配同一组有版本的能力查询、校验、预览、提交与状态查询。 | 远程请求传递协议值和资产引用，第三方库对象的生命周期留在适配器内。 | 同一操作经 UI 与原生 Agent 接口提交，比较版本、回执及导出物的内容摘要。 |

“依赖、失效与派生缓存”一行与 SPEC-01 §10 的规则相同：显示代数只负责刷新画面，对象身份决定源块能否复用。“适配层与 Agent 协议”的对外入口按用户规则暂缓（SPEC-09 §10），入口保留。

### 11.3 拟议的最小接口

下表的字段名取自审查报告表 `table.media_interfaces`。它们还不在 [kernel-contract](../kernel-contract/README.md) 里；进入契约前按 ADR-006 先评审 Schema。

| 契约 | 主要字段 | 消费者 | 约束 |
|---|---|---|---|
| AssetRef | `asset_id`, `revision`, `policy` | 资产目录解析引用 | 固定版本或跟随当前版本 |
| TimeRange | `start`, `end`, `rate_num`, `rate_den` | 领域适配器换算区间 | 整数、正分母、左闭右开 |
| BufferView | `planes`, `stride`, `device`, `color`, `owner` | 执行适配器借用缓冲区 | 释放或设备同步前须保留所有者 |
| EditRequest | `object_id`, `expected_revision`, `request_id`, `operations` | 事务服务接受写入 | 相同请求的重试返回已记录的回执 |
| EvalRequest | `asset_revision`, `time_range`, `region`, `quality` | 求值服务读已提交版本 | 缓存键还要区分效果参数与色彩配置 |

EditRequest 的 `request_id` 对应现行协议的 `idempotency_key`（事务用 `transaction_id`）。现行实现只在 Worker 进程内记住回执，重启后不能按请求查询结果，所以 SPEC-06 §10 要求把回执索引随日志持久化。

### 11.4 四个阶段

每一阶段都交付一份可以打开、修改和重放的工程。只有前一阶段的验收结果足以支撑下一阶段时，才增加新的运行时依赖（审查报告 §8.4）。

| 阶段 | 启动条件 | 交付 | 验收 | 负责 |
|---|---|---|---|---|
| 1. 固定图像侧契约 | 现在，与原稿保护修复并行设计 | 用现有 PSD 操作固定资产标识、版本回执和显示缓存失效的边界 | 旧工程重开后仍能撤销，逐文件预览与可编辑对象继续满足原有基线 | 文档内核与协议维护者 |
| 2. 验证最小跨域用例 | 资产身份可恢复，版本化编辑接口可以测试 | 用一个可编辑徽标、一个模板、一个合成和一个序列片段完成换标 | 验证固定引用、跟随引用、局部失效、重复请求及部分失败后的恢复 | 图像、矢量、合成与时间线模块负责人 |
| 3. 验证播放和资源成本 | 最小用例运行后，目标设备满足可重复测量条件 | 引入一条视频解码和音频时钟链路，分别计量预览与后台导出 | 同机记录持久编辑、冷启动及稳态的 P95、P99、峰值和掉帧 | 运行时与性能维护者 |
| 4. 扩展第二种真实工程 | 取得需要跨域改稿的代表性工程 | 按实际需求增加时间线交换、动画效果或矢量外部格式 | 在接手软件再做一次约定编辑，逐项登记保留、降级与缺测 | 各领域与文件交换维护者 |

审查报告把 T21 从 P3 提到 P1，并写明跨域原型以 T03（对象身份恢复）和 T10（版本化原生编辑接口）可用为条件。T10 按用户规则暂缓（SPEC-09 §10），因此阶段 1 的设计文档现在就可以写，阶段 2 要等 T10 恢复，或者等到评审确认阶段 2 可以先用内部的页面—后端—Worker 路由完成。后一种做法需要该路由满足 SPEC-06 §10 的请求标识与回执要求。

### 11.5 第一份跨域夹具

第一份跨域夹具是一条品牌片尾（审查报告 §8.3）。矢量画板保存可移动控制点的徽标，图像模板把徽标作为可换源对象，合成给模板的不透明度加关键帧，剪辑序列把这段合成放在第 300 帧至第 390 帧（不含）之间。把徽标从第 7 版改为第 8 版，同时让一份已交付快照固定在第 7 版：更新应到达跟随版本的模板和合成，序列只申请受影响范围内的新帧，带时间邻域的效果先扩展求值区间。

时基取每秒 30000/1001 帧和 48 kHz 音频。这段片段有 90 帧，时长 3.003 秒，对应音频采样索引 480480 至 624624（不含），共 144144 个采样。帧边界和音频采样边界各自独立换算，并按记录的舍入规则取整；另测一个不能整除的单帧切点，以免逐帧四舍五入后累积漂移。重开工程后分别移动矢量控制点、更换图像源、调整关键帧和移动剪辑入点，检查固定快照、未受影响的轨道与撤销历史；再模拟第二步提交时的版本冲突，重试后每个成功步骤只出现一次。这项验收发生在 Prism 工程内，交回 PSD 或进入其他软件后的可编辑性要由各自的文件适配器另行验证。

### 11.6 图像侧契约的设计（v1.3.1）

阶段 1 的设计写在编辑器 [docs/media-kernel.md](../../docs/media-kernel.md)。它把六个组件逐一对应到现有代码，给出现在要固定的最小契约：持久资产引用与传输租约分开，请求键随日志持久化并可按键查询状态，显示代数、对象身份与派生缓存键各有寿命，时间用有理时基，缓冲区与颜色有统一描述，CPU、GPU 与暂存盘分账记预算。每个组件另列暂不做的部分及其触发条件、图像阶段能运行的验收，文末是可排期的实施清单。该文 §11 列出本节 §11.3 的字段名与代码不一致之处（`request_id`、`asset_id`、以 `revision` 表示内容版本、以帧率代替时基），下次修订本节时据此改写。状态的归属遵循 ADR-012。

### 11.7 四个基础问题与有理时间的依据（v1.3.2）

六个组件背后有四个更基础的问题。媒体内核能否让四个领域共用，取决于这四个问题是否各有一个明确的答案，而且答案不随领域改变。下图上层是领域，下层是四个基础，每个领域都依赖全部四个。

```mermaid
flowchart TB
  subgraph DOM[领域]
    IMG[图像]
    VEC[矢量]
    MOT[合成]
    CLP[剪辑]
  end
  subgraph FND[四个基础]
    OWN[状态所有权]
    AID[资产身份]
    TIM[有理时间<br/>缓冲区描述]
    IDM[幂等与<br/>持久回执]
  end
  DOM --> OWN
  DOM --> AID
  DOM --> TIM
  DOM --> IDM
```

| 问题 | 名称 | 规则 | 条款 | 编辑器设计 |
|---|---|---|---|---|
| 状态归谁所有 | State Ownership | 每份可变状态属于一个具名上下文，寿命不长于它 | ADR-012 | [media-kernel.md](../../docs/media-kernel.md) §9 |
| 资源怎样唯一引用 | Asset Identity | 持久引用用稳定标识加内容版本，传输租约不作引用 | SPEC-01 §10 | [media-kernel.md](../../docs/media-kernel.md) §3 |
| 媒体怎样共享时间与数据表示 | Rational Time 与 BufferDesc | 时间是整数值加有理时基，缓冲区带格式、颜色与所有者 | 本节 §11.3 | [media-kernel.md](../../docs/media-kernel.md) §6、§7 |
| 操作怎样执行、重试与恢复 | Idempotency 与 Persistent Receipt | 回执与改动写在同一条持久记录里，重试按请求标识回放 | SPEC-06 §10、SPEC-10 §10 | [media-kernel.md](../../docs/media-kernel.md) §4 |

第四个问题的关键是顺序而不是存储。如果改动已经持久而回执还没有，Worker 恰在此时崩溃，同一标识的重试就会把编辑再做一次，所以只把内存里的回执写到盘上并不够。v1.3.2 要求回执从提交改动的那条日志记录里推出，一次写入，一次同步，回复在同步之后发出（SPEC-06 §10.4），并要求在每个持久化阶段杀死 Worker 来验证编辑恰好生效一次（SPEC-10 §10.5）。

第三个问题选择有理时间，是因为视频帧、音频采样、动画关键帧和图像序列无法用浮点秒精确同步。29.97 与 23.976 帧每秒的帧长 1001/30000 秒与 1001/24000 秒在二进制里是无限循环小数。在 double 上逐帧累加一小时 29.97 帧每秒的帧长再求帧号，107893 帧里有 47121 帧落到错误的帧上，求 48 kHz 起始采样时有 9423 帧出错，用 float32 累加一小时误差达 2.7 秒。NTSC 丢帧时间码跳过的是标签而不是帧，只是帧号的显示格式，不能当作时基。因此时间一律是整数值加有理时基，每条时间轴用自己的时基，只在领域边界按记录的舍入规则换算，静态图像是在全部时刻相同的源（media-kernel.md §6.2–§6.5）。

### 11.8 精度契约（v1.3.3）

ADR-013 把精度写进类型描述。它沿用 SPEC-12 §11.1 的五个概念：数据位深、计算精度、数值误差、色彩准确性、往返保真性。描述符登记前两个，数值测试测量第三个，色彩准确性与往返保真性分别由颜色与文件适配器验收。

**六个领域管理的精度。** 精度描述有一个公共基类，每种媒体只加自己的扩展，不把所有媒体的属性堆进一个结构。

| 领域 | 对标 | 管理的精度 | 描述符扩展 | 首个验收 |
|---|---|---|---|---|
| 图像 | Photoshop | UInt8、UInt16、FP16、FP32、HDR 场景线性 | 通道布局与平面拆分（今天的 16 位是高低字节两张平面） | 编辑器 `docs/precision.md` 的矩阵由登记表生成 |
| 视频 | Premiere | YUV 8、10、12 位，色度二次采样，颜色空间 | 采样格式（4:2:0、4:2:2、4:4:4）与 `matrix`、`range`（media-kernel.md §6.8） | 10 位素材解码、调色、编码往返的误差预算 |
| 动画与特效 | After Effects | 中间缓冲精度、合成精度、时间采样精度 | 每帧中间缓冲类型，运动模糊的子帧数与有理时间的舍入 | 多层合成与运动模糊的整链误差 |
| 矢量 | Illustrator | 几何坐标精度、曲线求交误差、栅格化精度 | 坐标类型与容差，覆盖率的采样数 | 布尔运算后的控制点误差与边缘覆盖率 |
| 音频 | 无对标产品 | PCM 16、24、32 位，浮点混音精度，重采样误差 | 采样格式与声道布局，混音总线类型 | 长时间混音与重采样往返的误差预算 |
| GPU 通用计算 | 无对标产品 | FP16、FP32、FP64，纹理格式与量化误差 | 纹理格式，存储缓冲的元素类型 | 预览与 CPU 参考的差，按格式登记 |

**算子声明与建链检查。** 每个算子声明接受的输入精度、计算精度、中间精度、输出精度和声明的误差上界。建链时检查器从源到汇比较相邻声明：下游接受的精度低于上游输出，而这一步没有登记损失，就是构造期错误；登记了损失的收窄合法，损失随执行计划进入回执与导出报告。相邻相容只说明没有未声明的收窄，不保证累积误差在界内，所以多层合成、连续滤镜、反复重采样和长时间音频处理另有整链验收（SPEC-05 §11.2、SPEC-12 §11.4）。

**选路是契约的目的。** 同一个算子可以登记多条路径，检查器按输入与输出的描述和误差预算选一条。图像阶段的例子：8 位文档的调整走 8 位查找表，误差 ≤ 0.5 LSB8，已在 8 位预算内，而 Float32 路径在 4096² 上要慢一倍以上；同一调整在 16 位文档里走 Float32 路径，因为 8 位查表的误差（约 ±390 LSB16）超出 16 位预算。选路只在构造执行计划时发生一次。

**实施边界。**

| 原则 | 要求 | 图像阶段的做法 |
|---|---|---|
| 单一事实来源 | 精度声明只写在算子登记表里，文档与矩阵由它生成，不同时手工维护代码和矩阵 | 原生 op 表加精度字段，生成 `docs/precision.md` 的矩阵，门禁检查生成结果是最新的；现在的手工矩阵是首次生成时的对照基线 |
| 零热路径负担 | 相容检查与选路只在建链或生成执行计划时做，不在逐像素、逐采样的循环里重复 | 检查在解析事务、构造导出管线与智能滤镜堆栈时运行，内核函数的签名与循环不变 |
| 区分预览与最终输出 | 交互预览可以低精度，提交与导出必须满足契约 | 页面 GPU 显示、画笔反馈与拖动预览登记为预览路径；Worker 的 op、16 位合成器与全部导出登记为提交路径 |
| 区分声明与验证 | 声明的类型不证明误差上界，每个声明都要有对 float64 参考的数值测试 | 矩阵分列精度声明与相对 float64 的实测误差，未测的行记为未测，不记为通过 |
| 第三方库适配 | 外部库经适配层暴露契约，不修改库的内部 | Little CMS、HarfBuzz 与 FreeType、zlib 与 libdeflate，以后的 FFmpeg 与 OpenColorIO，各由适配器声明实际使用的精度（如 lcms2 的 16 位或浮点像素类型），与 ADR-011 的边界一致 |
| 媒体类型隔离 | 公共精度描述基类加每种媒体的扩展，不做一个包含所有媒体属性的大结构 | 图像阶段只实现基类与图像扩展；视频、音频、几何与 GPU 扩展在各自领域立项时加入 |

描述符字段、建链检查的规则与图像阶段的分步实施（PC1–PC7）见编辑器 [docs/media-kernel.md](../../docs/media-kernel.md) §7.6 与 §10，逐行现状见编辑器 `docs/precision.md`。全部内容是提案，图像阶段的第一步不改变线上协议。

## 12. C++ 语言基线与构建矩阵（v1.3.0）

本节承接审查报告第 10 章，决策见 ADR-010。

### 12.1 同一提交的构建实测

审查在 Debian 13 x86_64、GCC 14.2、libstdc++ 14、CMake 3.31.10 和 Ninja 1.13.2 上构建 `419a77f3`，两个原生目标都启用文字后端。只改语言标准时，完整测试目标在编译阶段失败，原因是测试夹具把 `u8` 字面量数组传给接收 `std::string` 的函数。隔离副本在 4 个测试文件的 17 处显式转换 UTF-8 字节后可以编译，运行 775 项、通过 773 项。两种可运行配置失败的是同样两项：系统 CMYK 配置的软打样容差和受损 TGA 的错误返回。

| 环境 | 与基线的差异 | 进程间检查 | 原生测试目标 |
|---|---|---|---|
| Linux x86_64，C++17 | 上游原样 | 50 项通过 | 773 / 775 通过 |
| Linux x86_64，C++23 | 仅改语言标准 | 50 项通过 | 编译未通过 |
| Linux x86_64，C++23 | 另加测试专用 UTF-8 转换 | 沿用同一 Worker | 773 / 775 通过 |
| macOS arm64 | 需选定 Xcode、SDK 与部署目标 | 本轮缺测 | 本轮缺测 |
| Linux arm64 | 需选定编译器与标准库组合 | 本轮缺测 | 本轮缺测 |
| Windows x64 | 需验证宿主移植与 MSVC 工具集 | 本轮缺测 | 本轮缺测 |

Linux x86_64 的结果只代表表中列出的组合。仓内 Little CMS 以 C99 单独编译（`C_STANDARD 99`），C++ 方言的决定不改变它。

### 12.2 标准库特性的用途与条件

审查用 C++17、C++20 和 C++23 分别编译检查特性宏并执行最小调用的小程序（GCC 14.2 与 libstdc++ 14）。这些特性只在私有实现里采用；跨进程协议继续传递有版本的字段和错误码，插件边界继续使用约定的句柄与结构尺寸（SPEC-11 MUST 2）。

| 接口 | 引入标准 | 本机探针 | 候选用途 | 使用条件 |
|---|---|---|---|---|
| `std::span` | C++20 | C++20 与 23 可用 | 表达连续字节视图 | 所有者与步长另行描述 |
| `std::expected` | C++23 | 基本接口可用 | 统一适配器内部的成功值和错误 | 对外转换成稳定的错误码 |
| `std::byteswap` | C++23 | 可用 | 简化整数端序转换 | 按原字节序和边界样本验收 |
| `std::mdspan` | C++23 | 本机缺少头文件 | 描述二维或多平面视图 | 保留现行带步长视图并单独验证库支持 |

多维视图只描述寻址方式，并不拥有像素内存。它能否省掉一次复制，取决于生产者的缓冲区寿命、消费端步长和设备同步。

### 12.3 切换默认标准的四步

1. 把 C++17 基线和 C++23 候选做成可选的 CMake 配置，CI 记录每个配置的实际编译命令。这一步不允许在源代码里使用 C++20 以上的特性，`u8` 字面量之类的差异用两种标准都能编译的写法消除。
2. 只给试用模块配置 `PRIVATE cxx_std_23`，同时继续校验项目公开头文件能以 C++17 编译。到这一步时须同步修订编辑器 `AGENTS.md` 的“C++17 only”，写明哪些模块例外。
3. 在已承诺发布的平台上运行同一组文字、事务、PSD 往返、资源回收与故障测试，并检查 JSON 回归和浮点一致性。与 C++17 相同的已知失败单列，发布门槛继续跟踪它们。
4. 当一个已经立项的媒体模块或必要依赖明确受益，并且所有发布平台的标准库探针与回归都达标时，才把默认值提升到 23。CI 保留上一个可用配置以验证回退。

`std::mdspan` 这类当前机器缺失的接口，先用项目已有的描述传递地址、尺寸与步长；每个目标工具链分别通过头文件、特性宏和实际调用探针之后才启用。

### 12.4 CMake 最低版本

`native/CMakeLists.txt` 声明 `cmake_minimum_required(VERSION 3.20)`，但原生层检查目标使用 `$<LINK_LIBRARY:WHOLE_ARCHIVE,…>`，这个生成器表达式由 CMake 3.24 引入（审查报告 §10.4；D13 在 `419a77f3` 上核对过这两处）。最低版本按 3.24 记。先在真实构建镜像上验证，再同步修改声明和搭建文档（编辑器 `docs/native.md` 同样写作“CMake ≥ 3.20”）。这个差异与 C++ 方言无关。

## 13. 第三方实现的复用与试验（v1.3.0）

本节承接审查报告第 9 章，决策见 ADR-011。

### 13.1 固定提交中已经复用的实现

先确认每个库实际承担的那一段，再评估剩下的循环、缓冲区分配与文件映射（审查报告 §9.1）。

| 实现 | 承担的职责 | 代码定位 |
|---|---|---|
| HarfBuzz、FreeType | 文字整形和字形栅格化 | 原生文字构建 `editor_text` |
| Fontconfig | 非 Apple 平台的字体发现 | 原生文字构建，非 Apple 分支 |
| Little CMS 2.16 | ICC 软打样，以仓内 C99 源码构建 | 打样变换 `editor_lcms2` |
| zlib | TIFF 条带的有界解压与并行 PNG 写出 | 压缩适配，可选依赖 |
| stb_image、stb_image_write | 轻量图像读写，常规 JPEG 写出 | 图像编码 |
| nlohmann/json | 文档命令和 Worker 消息的 JSON 值 | 限制在 `document/` 及以上（`tools/check-native-json.ts`） |
| PhotoCraft 局部算法 | 快速选择、边缘特征与磁性套索成本，有移植声明 | `NOTICE` |

审查报告的表把 Fontconfig 列在文字组件里，那是 Linux 构建的情况。macOS 构建用 CoreText 发现字体，Fontconfig 只在非 Apple 分支链接（`native/CMakeLists.txt` 的 `if(APPLE)` 分支）。zlib 是可选依赖：没有找到 zlib 时 PNG 写出退回 stb，`inflate_exact` 编译成直接返回失败的桩。

### 13.2 候选库与阶段

审查报告列出 12 个候选，按启动方式分成四个阶段。“当前优先验证”指现在就可以做的有界试验；“先作质量对照”指先当独立参照，不进入生产路径；“实测瓶颈后试验”要等同机测量证明该段是瓶颈；“进入相应媒体域后接入”要等 ADR-009 的对应领域立项。

| 库 | 承接模块 | 阶段 | 首个试验 | 边界 |
|---|---|---|---|---|
| libdeflate | TIFF 条带解压 | 当前优先验证 | 先替换一个已知输出大小的调用点，保留原实现作同输入对照 | 分带 PNG 使用连续数据流，独立压缩块不能直接拼成多个 zlib 流 |
| LibTIFF | TIFF 读入与格式扩展 | 先作质量对照 | 先作为独立读取器验证已支持的子集，再按需要增加条带或瓦片适配 | 面向显示的 RGBA 转换可能丢失位深、印版或浮点范围 |
| Skia PathOps | 矢量路径布尔求值 | 先作质量对照 | 先对比布尔几何结果，保留原操作数和控制点，单独测试栅格化边缘 | 等面积轮廓不能证明编辑节点、PSD 类型树或抗锯齿取样保持一致 |
| OpenCV stitching | 全景特征匹配与配准 | 先作质量对照 | 先选一个阶段与现有实现对照，沿用 Prism 的取消点和结果落层机制 | 单一拼接总耗时会掩盖配准失败、视差错位以及全帧缓冲的开销 |
| Google Highway | CPU 合成与选区 | 实测瓶颈后试验 | 从一个有采样证据的行合成或掩码内核开始，同时保留标量参照 | SIMD 不修复 16 位写入边界，尾部像素与舍入规则仍由 Prism 定义 |
| libjpeg-turbo | JPEG 解码、缩略图和写出 | 实测瓶颈后试验 | 在相同色度抽样和质量目标下比较缩略图与大图导出 | JPEG 是有损编码，文件字节或质量参数相同都不足以证明保真度相同 |
| LZ4 与 Zstandard | 冷瓦片和代理缓存 | 实测瓶颈后试验 | 按同一瓦片集比较两种编解码器及直接落盘，分别量冷读延迟与写入字节 | 缓存键、页淘汰、校验与错误恢复由 Prism 负责 |
| libvips | 批量缩放与平面导出 | 实测瓶颈后试验 | 以只读区域接入缩放和缩略图，与现行分瓦片路径比较 | 外部线程池与操作缓存叠加资源开销，图层、历史和 PSD 对象仍由 Prism 持有 |
| Vulkan Memory Allocator | 原生 Vulkan 设备内存 | 实测瓶颈后试验 | 确认建设原生 Vulkan 后端且分配成本进入热点后才试验 | 原生内存池不能替换 WebGPU 图集中的页身份与淘汰规则 |
| FFmpeg | 音视频解复用、解码与输出 | 进入相应媒体域后接入 | 先接一种视频和一条音轨，把 PTS、时基、平面步长及颜色标签映射到共享描述 | AVFrame 的所有权与硬件设备句柄留在适配器内，剪辑点与撤销留在时间线域 |
| OpenTimelineIO | 时间线交换 | 进入相应媒体域后接入 | 先导入和导出一个已声明支持的交换子集，逐个映射源区间与工程区间 | 媒体解码、效果计算和专有工程往返另行验收 |
| OpenColorIO | 影视工作色彩空间与视图变换 | 进入相应媒体域后接入 | 在影视适配器引入显式、可版本化的色彩变换，并与已有 ICC 路径核对交接 | 屏幕视图不写回场景线性源值，ICC 分版和原墨仍按原契约保留 |

每个候选的验收条件见审查报告 `planning/libraries/*.json`。VMA 一行还意味着：现阶段先在已有的 WebGPU 页池上采集峰值、命中率和上传量，因为 ADR-001 规定原生 GPU 只作离线后端。

### 13.3 一个解压入口的实测

审查在 Intel Xeon Platinum 8573C 上把 Prism 的 `inflate_exact` 与 libdeflate 的整缓冲区解码做了对照（审查报告 §9.3）。三份输入各解压为 200 × 200 个 RGBA8 像素（160,000 字节），测试固定在一个逻辑 CPU 上，先预热 5 轮，再交替测量两个实现各 35 轮，每轮连续调用 12 次，所有输出都与未压缩输入逐字节比较。单位是微秒，分位数来自各轮的单次平均耗时。

| 输入 | 压缩字节 | 现行 P50 | 候选 P50 | 现行 P95 | 候选 P95 |
|---|---|---|---|---|---|
| 剪贴样图 | 1,440 | 123.9 | 76.4 | 136.6 | 86.8 |
| 合成渐变 | 128,336 | 787.3 | 368.7 | 925.7 | 431.0 |
| 固定噪声 | 160,056 | 52.9 | 5.8 | 80.0 | 8.3 |

这组数据只覆盖有效、长度已知的压缩块，不能回答整份 TIFF 打开要多久，也没有给出进程内存峰值、畸形条带处理和其他 CPU 上的结果。两个实现的语义也不同：`inflate_exact` 在输出填满时可以提前结束，候选适配器还要求消耗全部输入，所以先要由 TIFF 调用方确定对不完整输入、尾随数据和声明长度错误的兼容规则。`inflate_exact` 另有一个调用方 `native/src/assets/psd/psd_filter_effects.cpp`，试验应替换 `tiff_read.cpp` 的调用点，而不是改函数本身，否则会同时改变 PSD 智能滤镜数据的解压语义。

### 13.4 怎样判断真实工作流能否获益

先用同一份真实工程测出解码、颜色转换、合成、缓冲区复制和磁盘读写各占多少时间。对每个候选锁定输入、CPU 线程预算、GPU、并发数、缓存容量与输出质量，冷启动、暖缓存和后台导出分开记录。每次试验都记录整项操作的 P50、P95、P99 与样本数；CPU 常驻内存、GPU 分配峰值、暂存盘峰值、复制字节和取消后仍持有的缓冲区各自计量，并用原实现运行同一夹具作为回退对照（SPEC-12 §10）。

WebGPU 页池能统计 Prism 申请的页和纹理，设备的实际占用要结合平台测量；按主机内存比例推算的预算只是策略输入。性能之外还要检查可编辑对象、位深、ICC、透明边缘与撤销重做：无损操作逐字节比较可比的样本，有损编码分别报告失真与文件体积，错误返回、输出长度不足和中途取消作为独立用例。
