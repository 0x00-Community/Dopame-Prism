# 编辑器架构

本文从上往下讲 Dopame Prism 编辑器的结构。第 1 节是整个系统：三个进程、它们之间的通道，以及每条通道上传递什么。第 2 到 4 节各讲一个进程，先给出进程里的主要模块和它们之间的依赖，再把结构复杂的模块放大一层。第 5 节用三条主链路把这些模块串起来，第 6 节是按问题查目录的索引，第 7 节列出结构上还没解决的问题。

图里的模块和边都取自代码。页面的边来自 import 关系（统计方法与 `tools/check-layers.ts` 相同），Worker 的边来自 `native/CMakeLists.txt` 的库链接和 `#include`。图只画主要的边，所以图里没有的边不一定不存在，但图里画出的边都存在。

各模块内部的约定写在专门的文档里：页面的会话、状态和资源归属见 [page.md](page.md)，GPU 显示见 [gpu.md](gpu.md)，Worker 见 [native.md](native.md)，线协议见 [protocol.md](protocol.md)，每个用户命令与 Photoshop 的对照见 [commands.md](commands.md)，每个里程碑做了什么、怎样验证见 [milestones.md](milestones.md)。本文不重复这些细节。

## 1. 系统

编辑器由三个进程组成。页面负责界面和即时预览，App Backend 负责转发请求和看护 Worker，C++ Worker 持有文档并完成所有像素运算。文档的唯一真值在 Worker 里：页面在 GPU 上画出的笔迹、滤镜和调整只是预览，提交之后都换成 Worker 算出的像素，两者逐像素的差不超过 1。

```mermaid
flowchart LR
  subgraph host["Dopame 运行时"]
    page["页面 isolate<br/>React、WebGPU"]
    fwd["同源请求转发"]
  end
  gpu[("GPU")]
  store[("页面存储<br/>首选项、预设")]
  user[("用户文件")]
  subgraph be["App Backend 进程"]
    server["HTTP 路由"]
    sup["Worker 看护"]
  end
  subgraph wk["editor-worker 进程"]
    svc["请求分派"]
    kernel["文档内核"]
  end
  data[("应用数据目录<br/>journal/、assets/")]
  page -- "fetch /rpc" --> fwd
  fwd -- "unix socket" --> server
  server --> sup
  sup -- "DPF1 帧，stdio" --> svc
  svc --> kernel
  kernel -- "日志、资产块" --> data
  page -- "WebGPU" --> gpu
  page -- "localStorage" --> store
  page -- "文件选择器" --> user
```

页面运行在 Dopame 运行时的一个 V8 isolate 里，用 TypeScript 和 React 写成，源码在 `apps/editor-ui/src`。它发出的 `fetch('/rpc')` 是同源的非资源请求，运行时把它转发到应用 Backend 监听的 unix socket 上。在默认的 1.x 运行时上 Backend 是一个 Bun 进程（源码在 `apps/editor-backend`），由运行时的启动器拉起；在 acdev 2.0 上它是运行时进程里的一个 V8 isolate（§3.1）。它在第一次收到请求时启动 Worker，把请求封成 DPF1 帧写进 Worker 的标准输入，再从标准输出读回回执。

Worker 是 C++17 写的 `editor-worker`，源码在 `native/`。它启动时拿到运行时给应用的数据目录（`--data-dir`），每个打开的文档在其中的 journal 目录下有一份日志，上传中的文件和待取回的导出结果放在 assets 目录下。Worker 崩溃以后，Backend 会重新启动它，新进程从日志里恢复文档（§5.3）。只改页面代码而重载页面时，运行时保留 Backend 和 Worker，所以打开的文档还在。

每条通道上传递的东西是固定的，下表按通道列出。

| 通道 | 两端 | 传递的内容 | 实现位置 |
|---|---|---|---|
| `/rpc` | 页面 → Backend | 一个请求帧：长度前缀、JSON 信封、可选的二进制块 | `apps/editor-ui/src/platform/rpc.ts` |
| DPF1 帧 | Backend → Worker | 同一个请求帧，按到达顺序写进标准输入 | `apps/editor-backend/core/frames.ts` |
| 回执 | Worker → 页面 | 结果 JSON、受影响的图层与矩形、可选的像素块 | `native/src/worker/service.cpp` |
| WebGPU | 页面 → GPU | 按 256² 分页的图层纹理、每帧的合成与显示命令 | `apps/editor-ui/src/render/gpu/` |
| 日志 | Worker → 数据目录 | 每个文档一份 WAL 和一份按内容寻址的瓦片包 | `native/src/assets/store/journal.cpp` |
| 页面存储 | 页面 → 运行时存储 | 首选项、快捷键、预设、动作组 | `apps/editor-ui/src/platform/storage.ts` |
| 文件选择器 | 页面 ⇄ 用户文件 | 用户选中的文件或文件夹句柄 | `apps/editor-ui/src/platform/fileAccess.ts` |

页面拿到的文件句柄不会交给 Worker。Worker 需要文件内容时，页面先把内容分块上传到 Worker 的资产库（§5.2）。帧格式、方法表和错误码见 [protocol.md](protocol.md) §1–3。

## 2. 页面

页面的代码按层分在八个顶层目录里。每一层只能导入同层或更低层的模块，同一层的两个兄弟目录也不能互相导入。`tools/check-layers.ts` 在每次 `bun run check` 时检查这条规则，同时检查运行时导入不成环。

```mermaid
flowchart TB
  main["main.tsx<br/>入口"] --> ui
  ui["ui/<br/>React 组件"]
  actions["actions/<br/>用户命令"]
  state["state/<br/>应用状态"]
  subgraph L3[" "]
    render["render/<br/>显示后端"]
    session["session/<br/>文档会话"]
  end
  paint["paint/<br/>笔画数学"]
  subgraph L1[" "]
    platform["platform/<br/>运行时服务"]
    formats["formats/<br/>文件编码"]
  end
  model["model/<br/>数据与数学"]
  ui -- "只经 index.ts" --> actions
  ui -- "订阅" --> state
  ui -. "ui/app 注入工厂" .-> render
  actions --> state
  actions --> session
  state -. "只有类型" .-> session
  session -- "rpc" --> platform
  render --> paint
  session -- "调用 DisplayBackend" --> model
  render -- "实现 DisplayBackend" --> model
  paint --> model
  platform --> model
  formats --> model
```

图里从上到下依次是第 7 层到第 0 层，框在一起的两个目录是同一层的兄弟。所有层都会导入 `model/`，`platform/` 也被大多数层用到，图里只画了几条有代表性的边。

最关键的一条边是会话和显示之间的那条：`session/` 和 `render/` 是兄弟，互相不导入。会话只认识 `model/display.ts` 里的 `DisplayBackend` 接口，GPU 显示 `DocGpu` 和 CPU 显示 `CpuDisplay` 都实现这个接口。具体用哪一个在启动时决定：有 WebGPU 时，`ui/app/gpuDevice.ts` 通过 `setDisplayFactory` 注册新建 `DocGpu` 的工厂；没有时，`ui/app/app.tsx` 注册 `CpuDisplay` 的工厂。会话新建显示后端时只调用这个工厂，所以整个页面里只有 `ui/app/` 知道显示的实现。

视口用同样的方式注入。命令需要知道视口的宽、高和设备像素比，改了显示内容以后还要请求重画，但命令在第 5 层，不能导入第 6 层的画布组件。因此 `platform/viewport.ts` 定义了 `ViewportPort` 接口，`ui/viewport/renderLoop.ts` 在挂载时用 `setViewport` 放进自己的端口，命令只通过这个接口读尺寸、请求重画。`actions/` 的单元测试也借这一点换上假的端口（[page.md](page.md) §25.2）。

界面和命令之间也有两条额外的规则。`ui/` 只能从 `actions/index.ts` 导入命令，不能导入具体的命令模块。`ui/` 对 `render/` 和 `session/` 只能导入类型，例外记在 `tools/check-layers.ts` 的 `UI_VALUE_IMPORTS` 里，这张表只许缩小。

| 层 | 目录 | 负责 | 文件数 |
|---:|---|---|---:|
| 7 | `main.tsx` | 挂载应用 | 1 |
| 6 | `ui/` | 菜单、工具栏、画布、面板、对话框、选项栏 | 210 |
| 5 | `actions/` | 所有用户命令，菜单、快捷键、面板和动作回放共用 | 69 |
| 4 | `state/` | 应用状态 store、预设、对话框记忆 | 21 |
| 3 | `session/` | 一个打开的文档与 Worker 之间的往来 | 13 |
| 3 | `render/` | 把文档画到画布上，GPU 和 CPU 两种实现 | 35 |
| 2 | `paint/` | 指针样本到印点、对称、双重画笔、文字栅格化 | 8 |
| 1 | `platform/` | RPC、文件选择与写入、存储、性能计数 | 12 |
| 1 | `formats/` | 不依赖文档的编码：PDF、ABR、字节拼接、文件名 | 4 |
| 0 | `model/` | 文档类型、op 表、颜色、几何、显示接口 | 44 |

文件数不含单元测试。

### 2.1 界面（`ui/`）

`ui/` 按角色分成八个子目录。它们共同依赖 `actions/index.ts` 和 `state/`，彼此之间的依赖从外壳向下走：外壳组装画布、面板、对话框和选项栏，这些部分再使用共用的控件和钩子。

```mermaid
flowchart TB
  subgraph UI["ui/"]
    app["app/<br/>外壳、菜单、快捷键"]
    viewport["viewport/<br/>画布、手势"]
    overlays["overlays/<br/>画布叠加层"]
    panels["panels/<br/>图层、历史等面板"]
    dialogs["dialogs/<br/>对话框"]
    options["options/<br/>选项栏"]
    widgets["widgets/<br/>共用控件"]
    hooks["hooks/<br/>共用钩子"]
  end
  app --> viewport
  app --> panels
  app --> dialogs
  app --> options
  viewport --> overlays
  dialogs --> widgets
  dialogs --> hooks
  panels --> widgets
  options --> widgets
  overlays --> hooks
  UI --> idx["actions/index.ts"]
  UI --> st["state/"]
```

`ui/app/` 是外壳：`ui/app/app.tsx` 负责启动和组装，`ui/app/menus.ts` 与 `ui/app/menus/` 是菜单树，菜单树同时是命令表，快捷键分派和右键菜单都从这里查命令（[page.md](page.md) §23.3）。`ui/viewport/` 持有画布元素，按当前工具在 `ui/tools/` 的描述对象表里取出手势，把指针事件交给 `ui/viewport/gestures/` 里的手势函数，手势在拖动时直接调用会话的显示后端画预览，松开时调用命令提交（[page.md](page.md) §26）。`ui/overlays/` 是画在画布上方的 2D 叠加层，例如选区草稿、变换框和网格。选项栏 `ui/options/optionsBar.tsx` 只订阅当前工具，再从同一张描述对象表里取出这个工具的选项组件，每组相近的工具在 `ui/options/tools/` 里占一个文件（[page.md](page.md) §25.1）。对话框都在 `ui/dialogs/registry.tsx` 里登记，它把对话框 ID 映射到组件。

### 2.2 命令（`actions/`）

命令按功能分在十个子目录里，界面通过 `actions/index.ts` 调用它们。所有子目录都依赖 `actions/core/`，它放着命令共用的基础。

```mermaid
flowchart TB
  ui["ui/"] --> idx["actions/index.ts"]
  idx --> groups["功能子目录<br/>document/、layers/、select/、paint/<br/>image/、filters/、transform/、export/"]
  idx --> automate["automate/<br/>动作播放、批处理"]
  automate -- "直接引用" --> groups
  subgraph core["actions/core/"]
    internal["internal.ts<br/>commitLocal、guarded"]
    guard["guard.ts<br/>前提检查、commitStroke"]
    view["view.ts<br/>adopt"]
    modal["modal.ts<br/>模态注册表"]
    active["activeDocument.ts<br/>切换活动文档"]
  end
  groups --> internal
  groups --> guard
  groups --> view
  modal -- "提交、取消" --> groups
  view --> active
  modal -. "onDocumentSwitch" .-> active
  internal --> session["session/"]
  active --> state["state/"]
```

一个命令通常分三步。它先用 `guard.ts` 检查前提，比如有没有文档、当前图层是否锁定。检查不通过时，它在状态栏说明原因并返回。检查通过以后，它把要做的编辑写成一组 op，交给会话提交。需要先在本地画出结果的命令走 `internal.ts` 的 `commitLocal`，它先在 GPU 上 bake，再提交，回执到了以后核对两边的像素。

`actions/automate/macros.ts` 是动作播放器，它要调用几十个命令，所以直接从各个子目录导入，而不经过 `actions/index.ts`。如果经过 `index.ts`，`index.ts`、`batch.ts` 和 `macros.ts` 会互相导入成环。

模态编辑和活动文档是 `actions/core/` 里的两个枢纽。模态编辑是还没提交的草稿，比如自由变换、变形、裁剪框和文字编辑，每一种在 `modal.ts` 里登记一次提交和取消命令。Enter、Esc、撤销、手势分派和选项栏都按这张表找当前的草稿。`setActiveDocument` 是改活动文档的唯一入口，活动文档真的变了时，它先取消所有草稿。

取消草稿的函数在 `modal.ts` 里，但 `activeDocument.ts` 并不导入它，而是由 `modal.ts` 在加载时通过 `onDocumentSwitch` 登记过去。原因是 `modal.ts` 导入了选区、裁剪等命令模块，这些模块又经 `view.ts` 用到 `activeDocument.ts`。如果 `activeDocument.ts` 反过来导入 `modal.ts`，就会成环。两张表的内容见 [page.md](page.md) §23。

### 2.3 会话（`session/`）

一个 `DocumentSession` 对应 Worker 里的一个文档，再加上一个显示后端。它把命令交来的 op 排成串行的提交队列，收到回执后更新快照和显示。会话由一个主类和九个部件组成，部件各自持有自己的状态，主类把公开方法转给它们。

```mermaid
flowchart TB
  actions["actions/"] --> S
  subgraph S["DocumentSession（session.ts）"]
    queue["提交队列"]
    program["显示程序"]
  end
  S --> history["SessionHistory<br/>历史与存盘点"]
  S --> thumbs["SessionThumbs<br/>缩略图"]
  S --> channels["ChannelView<br/>通道与快速蒙版"]
  S --> receipt["ReceiptApplier<br/>应用回执"]
  receipt --> verify["verify.ts<br/>golden 对照"]
  receipt --> thumbs
  queue --> tx["transaction.ts<br/>构造事务"]
  tx --> rpc["platform/rpc.ts"]
  history --> rpc
  receipt --> rpc
  receipt -- "上传像素" --> display["DisplayBackend"]
  program --> display
```

提交队列保证同一个文档的提交、撤销和重做严格按调用顺序执行，每个事务在轮到它时才取当前的 revision，所以排队中的提交总是基于前一个回执之后的版本。回执由 `ReceiptApplier` 应用：它先按回执里受影响的矩形把像素全部读回，再在同一个同步块里换上快照和像素，画面因此不会出现应用了一半的帧。

`session/` 里还有几个不属于 `DocumentSession` 的模块。`assets.ts` 把文件按 8 MiB 分块上传给 Worker，也把导出的结果分块取回。`tempDoc.ts` 是没有界面的临时文档，批处理和合成类命令用它。`displayFactory.ts` 保存启动时注入的显示工厂。部件的字段和回执的应用顺序见 [page.md](page.md) §1。

### 2.4 显示（`render/`）

`render/` 有两个实现，都实现 `model/display.ts` 的 `DisplayBackend`。有 WebGPU 时用 `render/gpu/` 的 `DocGpu`，没有时（或地址带 `?cpu`）用 `render/cpu/` 的 `CpuDisplay`。

```mermaid
flowchart TB
  session["DocumentSession"] --> iface["DisplayBackend<br/>model/display.ts"]
  iface -.-> doc
  iface -.-> cpu
  subgraph G["render/gpu/"]
    doc["DocGpu<br/>每帧顺序、合成 pass"]
    subgraph parts["DocGpu 持有的部件"]
      direction TB
      stroke["StrokePipeline<br/>实时笔迹"]
      prefix["PrefixPass<br/>合成哪些像素"]
      color["ColorPipeline<br/>颜色与校样"]
      verifyG["Verifier<br/>自检、取样"]
      timers["timers.ts<br/>GPU 计时"]
      streamer["PageStreamer<br/>按需取页"]
      filter["FilterPass<br/>滤镜预览"]
    end
    subgraph shared["共用基础"]
      direction TB
      atlas["PageAtlas<br/>页图集"]
      device["GpuEngine<br/>设备、管线、显存预算"]
    end
    doc --> parts
    parts --> shared
    doc --> shared
  end
  subgraph C["render/cpu/"]
    cpu["CpuDisplay<br/>瓦片队列、每帧顺序"] --> cparts["ChunkPlane、StrokePreview、CpuMarks、drawUnder<br/>块画布、笔迹、标记、棋盘格"]
    cparts --> plane["plane.ts、damage.ts、upscale.ts<br/>纯函数"]
  end
```

`DocGpu` 是一个文档在 GPU 上的全部资源。它自己只保留各部件共用的东西（两个页图集、合成纹理、选区纹理、调整 LUT）和每帧的顺序，笔迹、前缀缓存、颜色、自检、计时、取页和滤镜预览各在一个部件里。部件不读 `DocGpu` 的私有字段，而是在构造时拿到一个宿主接口，通过它读图集、调用合成 pass。`GpuEngine` 是全局唯一的，所有文档共用它的设备、管线和显存预算。部件之间的引用、每帧的顺序和每个文件的职责见 [gpu.md](gpu.md) §1–1.3。

`CpuDisplay` 不做实时预览，它显示 Worker 用 `composite.read` 按显示级别合成好的 256² 块，每帧只重画变了的区域。它自己保留瓦片队列和每帧的顺序，块画布、笔迹覆盖层、标记画布和棋盘格各在一个部件里（M415），部件不读 `CpuDisplay` 的私有字段，构造时拿到要用的瓦片表、帧号或回调。它的做法和运行时 2D 画布的约束见 [page.md](page.md) §8。

## 3. App Backend

Backend 分成两层。核心（`apps/editor-backend/core/`）负责路由、帧编解码、事务盖章、回执转发和 Worker 监管，它只用 Web 标准接口（`Request`、`Response`、`Uint8Array`、`DataView`、`TextEncoder`、计时器），不碰进程、文件和环境变量。适配层负责这些宿主相关的事：找到 Worker 可执行文件、起子进程、给出数据目录和平台，再把核心的 `fetch` 交给运行时。

适配层有两个，核心对两者是同一份代码。Bun 适配层是 1.x 运行时的清单入口，今天 `bun run dev` 跑的就是它。acde 适配层（`apps/editor-backend/acde/`，M424）是 acdev 2.0 的入口：2.0 的后端跑在运行时进程里的一个 V8 isolate 中，不能导入 `node:` 和 `bun:` 模块，Worker 只能用 `acde:backend` 的 `spawnWorker` 起，而且只能起包里 backend 目录的 workers 子目录下的可执行文件。怎么在 2.0 上跑见 §3.1。

```mermaid
flowchart TB
  page["页面 /rpc"] --> AD
  subgraph AD["适配层：每种运行时一个"]
    direction LR
    bun["Bun 适配层（1.x）<br/>server.ts、worker.ts<br/>locate.ts、legacy.ts"]
    acde["acde 适配层（2.0）<br/>acde/server.ts、host.ts<br/>child.ts、modules.d.ts"]
  end
  subgraph CORE["核心 core/：不依赖运行时"]
    direction LR
    backend["backend.ts<br/>路由"]
    sup["supervisor.ts<br/>Worker 监管"]
    codec["frames.ts<br/>帧编解码"]
    stamp["approval.ts、relay.ts<br/>盖章、回执"]
    host["host.ts<br/>宿主接口"]
  end
  subgraph HOST["宿主"]
    direction LR
    cp["node:child_process"]
    sw["acde:backend<br/>spawnWorker"]
    proc["editor-worker"]
    dir[("数据目录")]
  end
  AD --> CORE
  bun --> cp --> proc
  acde --> sw --> proc
  bun -- "legacy.ts" --> dir
```

| 文件 | 层 | 负责 |
|---|---|---|
| `apps/editor-backend/core/backend.ts` | 核心 | `createBackend(host)`：把 `/rpc`、`/health` 和 `/agent/*` 分给各自的处理函数，`shutdown()` 停 Worker |
| `apps/editor-backend/core/supervisor.ts` | 核心 | `WorkerSupervisor`：Worker 的启动、握手、重启上限和停机，按请求 ID 把回执配给请求 |
| `apps/editor-backend/core/frames.ts` | 核心 | HTTP 帧体和 DPF1 帧的编码与解码 |
| `apps/editor-backend/core/approval.ts` | 核心 | 给 `edit.commit` 和 `edit.validate` 的事务写上来源和授权 |
| `apps/editor-backend/core/relay.ts` | 核心 | 把页面自己的 `request_id` 放回回执 |
| `apps/editor-backend/core/host.ts` | 核心 | 适配层要实现的接口 `BackendHost` 和 `NativeChild` |
| `apps/editor-backend/server.ts` | Bun 适配层 | 1.x 清单入口：建宿主、迁旧数据、处理 `/legacy-storage`，其余请求交给核心；SIGTERM 和 SIGINT 时等核心停机，最多 3 s |
| `apps/editor-backend/worker.ts` | Bun 适配层 | `bunHost()`：用 `node:child_process` 起 Worker，补执行位、建数据目录 |
| `apps/editor-backend/locate.ts` | Bun 适配层 | Worker 可执行文件的候选路径 |
| `apps/editor-backend/legacy.ts` | Bun 适配层 | 把改名前的 `dopame-ps` 数据目录和页面存储迁到 `dopame-prism` |
| `apps/editor-backend/acde/server.ts` | acde 适配层 | 2.0 清单入口：默认导出 `{fetch, shutdown}`，都交给核心 |
| `apps/editor-backend/acde/host.ts` | acde 适配层 | `acdeHost()`：用 `acde:backend` 的 `info` 填宿主，用 `spawnWorker` 起 Worker |
| `apps/editor-backend/acde/child.ts` | acde 适配层 | 把 2.0 的 Worker 句柄包成 `NativeChild`，算出包里 Worker 的 URL |
| `apps/editor-backend/acde/modules.d.ts` | acde 适配层 | `acde:backend` 的类型声明，照 libacde 1.1.10 写 |

适配层要实现的接口只有两个。`BackendHost` 描述宿主，`spawn` 起出来的 `NativeChild` 描述一个长期运行的原生子进程。

| 成员 | 含义 | Bun 适配层 | acde 适配层 |
|---|---|---|---|
| `runtime` | `/health` 里的运行时名 | `bun <版本>` | 固定的 `acde` |
| `pid` | 会话标识和 `/health` 用的进程号 | `process.pid` | `info.pid` |
| `platform` | `<os>-<arch>`，用于报错 | `process.platform`、`process.arch` | `info.os`、`info.arch` |
| `dataDir` | 应用数据目录，作为 `--data-dir` 传给 Worker | `ACDE_APP_DATA` | `info.dataDir` |
| `worker` | Worker 可执行文件，找不到时为 `null` | `locate.ts` 的第一个存在的候选 | 包里 `backend/workers/<os>-<arch>/editor-worker` 的 URL |
| `spawn(binary, args, output)` | 起 Worker，stdout 和 stderr 的字节块交给 `output` | `spawn`，三条管道 | `spawnWorker`，stdout 按 64 KiB 一块回调 |
| `NativeChild.write(bytes)` | 写 stdin | `stdin.write` | `worker.write`，失败只记日志 |
| `NativeChild.closeStdin()` | 发 EOF，Worker 读到就退出 | `stdin.end()` | `closeStdin()`，失败只记日志 |
| `NativeChild.kill(signal)` | 结束子进程 | `kill('SIGTERM' / 'SIGKILL')` | `terminate()`，两种信号都发 SIGKILL |
| `NativeChild.exited` | 退出码和信号 | `exit` 与 `error` 事件 | `exited`，信号号换成 `SIGTERM` 这样的名字 |

核心不依赖运行时这一点由门禁守住。`tools/check-layers.ts` 不许 `apps/editor-backend/core/` 里的文件导入 `node:`、`bun:`、npm 包或适配层，只有核心的单元测试可以导入 `node:test` 和 `node:assert/strict`。acde 适配层守同样的规则，此外只能导入核心和 `acde:backend`。`tools/tsconfig.backend-core.json` 不加载 Node 和 Bun 的类型，对核心和 acde 适配层再做一次类型检查，所以这两处写 `process` 或 `Buffer` 都通不过。

请求体超过 64 MiB 时，核心回 413 `OUT_OF_BUDGET`，不转发给 Worker。核心按读到的字节数判断，不信 `content-length`，因为没有这个头的请求也可能很大。2.0 运行时自己对请求体另有 272 MiB 的上限，超过时运行时直接回 413，响应体为空，请求到不了核心。`/agent/*` 是给 Dopame OS 智能体接口预留的入口，目前回 501。

Bun 适配层按 `locate.ts` 的顺序找 Worker 可执行文件，用第一个存在的。第一个候选 `../web/bin/` 对应 `build/acdev-o22`（`bun run dev:o22`）的包：后端打包在包里的 backend 目录下，`public/` 拷进包里的 web 目录。第二个 `../../../web/bin/` 对应新一些的 acdev（`ca3557c3` 起，1.x 线末端 `d93379c3` 和默认的 `build/acdev-o36` 都是）：后端按源码路径打包到 `backend/apps/editor-backend/server.js`，所以从后端往上三级才是包根。其余三个（`./bin/`、工作目录的 `public/bin/`、`../../../public/bin/`）是更早的布局。acde 适配层不找候选：2.0 把后端打包到 `backend/apps/editor-backend/acde/server.mjs`，Worker 固定在 `backend/workers/<os>-<arch>/`，从后端往上三级就是包里的 backend 目录。

`WorkerSupervisor` 用适配层找到的 Worker 可执行文件，在第一次请求时启动它，并用 `session.handshake` 确认协议版本。Worker 退出时，所有在途请求都以 “worker exited” 失败。下一个请求到来时，它再启动一个新的 Worker。如果一分钟内已经启动了三次，它就不再启动，请求直接失败，`/health` 报告的状态是 `crashed`。

### 3.1 在 acdev 2.0 上运行

2.0 的 `acdev build` 读项目根下的 `acde.config.jsonc`，用 esbuild 打包 `backend.entry`，并且不收未编译的 `.ts` 和 `.tsx` 页面文件。编辑器的页面今天由 1.x 的 `acdev dev` 现场编译，所以 `tools/build-acde.ts`（`bun run build:acde`）先在一个暂存目录里把包备齐，再交给 2.0 的 `acdev build`。默认的 Bun 路径不受影响，`bun run dev` 仍用 1.x 运行时和 Bun 适配层。

| 步骤 | 做什么 |
|---|---|
| 页面 | `Bun.build` 从 `apps/editor-ui/index.html` 打包到暂存目录的 web 子目录（浏览器目标、ESM、压缩、分块） |
| 后端 | 把 `apps/editor-backend/core/` 和 `apps/editor-backend/acde/` 的源码（不含测试）拷进暂存目录，入口是 `apps/editor-backend/acde/server.ts` |
| Worker | 把 `public/bin/<os>-<arch>/editor-worker`（没有时用 `native/build/` 的）拷到 `workers/<os>-<arch>/`，列进 `backend.files` |
| 清单 | 从项目的 `acde.config.jsonc` 取 `label`、`icon`、`capabilities` 等键，写出 2.0 清单，`--id` 可以换应用 id |
| 构建 | `acdev build <stage> --web-root web --out dist/acde/package`，再 `acdev check` |

2.0 的 CLI 默认是工作区的 `build/acdev2`，用环境变量 `ACDEV2` 或 `--acdev` 换。它是 `os/topics/o38-acdev2/build.sh` 从 acdev `main` 原样构建的运行时和 CLI，没有加我们的补丁。2.0 没有 `acdev dev`，所以直接让运行时打开包：

```sh
bun run build:acde --id dopame-prism-test
ACDE_PATH=dist/acde/package ../build/acdev2 runtime app dopame-prism-test
```

再设 `ACDE_DEV=<socket 路径>` 时，运行时在这个 unix socket 上提供开发接口，每行一个 JSON 请求（`eval`、`input`、`shot`、`choose`、`console` 等）。1.x 的 `acdev` 认不得这个 socket，所以 `e2e/` 下的脚本今天还不能直接在 2.0 上跑，M424 用一个临时的兼容层驱动它们。

Worker 在 2.0 上拿到的环境变量是空的，工作目录是应用数据目录。它需要的东西都显式传进去：数据目录走 `--data-dir`，找用户 ICC 目录时 `HOME` 为空就从密码库查主目录。`EDITOR_FONT_DIR` 只是可选的覆盖，没有它时 Worker 向系统要字体（macOS 上是 CoreText，Linux 上是 fontconfig）。

## 4. Worker

Worker 的源码分在七个静态库里，库之间的依赖只能向下。`native/CMakeLists.txt` 为每个库生成一个 `editor_layer_check_<库>` 目标，只用下层的库去链接这一层的全部代码，所以任何向上的引用都会在链接时报错。头文件目录 `native/include/editor/` 和源码目录 `native/src/` 用同一套子目录，一个模块在两边的位置相同。

```mermaid
flowchart TB
  exe["editor-worker<br/>main.cpp"] --> SV
  subgraph SV["editor_service"]
    direction TB
    service["worker/<br/>Service、Dispatcher"]
    methods["worker/methods/<br/>协议适配"]
  end
  subgraph DOC["editor_document"]
    direction TB
    dmodel["document/<br/>文档与图层树"]
    args["document/args/<br/>参数解析"]
    kernel["document/kernel/<br/>Kernel"]
    ops["document/ops/<br/>编辑 op"]
    dpsd["document/psd/<br/>PSD 映射"]
  end
  operators["editor_ops<br/>operators/"]
  io["editor_io<br/>assets/"]
  text["editor_text<br/>text/"]
  color["editor_color<br/>color/"]
  subgraph BASE["editor_base"]
    direction TB
    base["base/<br/>瓦片、内存、状态码"]
    scheduler["scheduler/<br/>线程池"]
    host["host/<br/>DPF1 帧"]
  end
  model["model/<br/>只有头文件"]
  SV --> DOC
  DOC --> operators
  DOC --> io
  DOC --> text
  DOC --> color
  operators --> BASE
  io --> BASE
  text --> BASE
  color --> BASE
  operators --> model
  DOC --> model
```

图里每个大框是一个库，框里是这个库的源码目录。`editor_ops`、`editor_io`、`editor_text` 和 `editor_color` 是同一层的四个库，彼此不链接。`native/include/editor/model/` 不是库，它只有头文件，放图层样式、调整参数这类纯数据结构，文档层和算子层都包含它，所以文档模型不需要依赖算子的头文件。请求里的 JSON 在 `native/src/document/args/` 里解析成结构体，算子收到的是这些结构体，少数例外见 §7。

每个库负责什么、链接哪些外部库，以及层次怎样由构建检查，见 [native.md](native.md) §1.1。每个目录里有哪些文件见 [native.md](native.md) §1.2。

### 4.1 一个请求在 Worker 里怎么走

`main.cpp` 起一个读帧线程，主线程循环处理读到的帧。帧先交给 `Dispatcher`，它按方法的标志把请求分成读、写和长任务三类，再交给 `Service`。`Service` 解开信封，查幂等缓存，在方法表里找到适配函数。

```mermaid
flowchart LR
  stdin(["stdin"]) --> reader["ReaderThread<br/>读帧"]
  reader --> disp["Dispatcher<br/>读、写、长任务"]
  disp --> service["Service<br/>信封、幂等缓存、错误码"]
  disp -- "长任务" --> job["job 线程<br/>可取消"]
  job --> service
  service --> methods["worker/methods/<br/>JSON 与类型互转"]
  methods --> kernel["Kernel"]
  service --> out["写帧"] --> stdout(["stdout"])
```

没有长任务在跑时，每个请求都在主线程上依次处理。打开文件和导出这类长任务在单独的 job 线程上跑，可以被 `job.cancel` 中断。长任务在跑的时候，读请求（比如 `layer.read`）仍然立即处理，它们改用一个单独的读线程池。写请求则排在长任务后面，等它结束再执行。

适配函数在 `native/src/worker/methods/` 里，每个文件管一组协议方法。适配函数把 `payload` 解析成类型化参数，调用 `Kernel` 或它的部件，再把结果拼成回执 JSON。方法与适配文件的对照见 [native.md](native.md) §1.4，线程模型见 [native.md](native.md) §3。

### 4.2 Kernel 和它的部件

`Kernel` 是文档内核的组合根。它持有五个部件和唯一的文字引擎，自己只保留跨部件的步骤，比如新建、打开、关闭文档和一次提交的几个阶段。

```mermaid
flowchart TB
  methods["worker/methods/"] --> kernel
  subgraph K["document/kernel/"]
    kernel["Kernel<br/>组合、提交、撤销"]
    table["DocumentTable<br/>打开的文档"]
    history["History<br/>历史预算与裁剪"]
    persist["Persistence<br/>日志与恢复"]
    readers["Readers<br/>读像素、缩略图"]
    exporters["Exporters<br/>导出"]
  end
  kernel --> table
  kernel --> history
  kernel --> persist
  kernel --> readers
  kernel --> exporters
  kernel -- "apply_operations" --> ops["document/ops/<br/>op 登记表"]
  ops --> operators["operators/"]
  persist --> journal["assets/store/<br/>journal"]
  exporters --> codecs["assets/codecs/<br/>assets/psd/"]
  exporters --> dpsd["document/psd/"]
  kernel --> dpsd
```

一次提交由 `Kernel` 分三段完成。第一段在当前状态的副本上依次执行事务里的 op，任何一个失败就丢弃整个副本，文档不受影响。第二段由 `Persistence` 把这一步写进日志。第三段把副本装成当前状态并追加一条历史，然后 `History` 按预算裁剪旧的历史。历史里存的是每一步前后的整个状态，瓦片在状态之间共享，所以撤销只需要装回上一步的状态，不需要为每个 op 写反向操作。各部件持有的字段见 [native.md](native.md) §1.5，文档、历史和日志的数据结构见 [native.md](native.md) §2。

### 4.3 编辑 op 和算子

一个编辑 op 分两层实现。`native/src/document/ops/` 里的 op 读参数、找图层、处理选区和撤销需要的状态。真正的像素运算在 `native/src/operators/` 里，它不认识文档，只处理瓦片和栅格。

```mermaid
flowchart TB
  kernel["Kernel<br/>apply_operations"] --> registry
  subgraph OPS["document/ops/"]
    registry["registry.cpp<br/>按名字查 OpSpec"]
    add["16 个 *_ops.cpp<br/>op 实现与 OpSpec 登记"]
    registry --> add
  end
  add --> groups
  subgraph groups["operators/ 的功能算子"]
    direction TB
    paintO["paint/<br/>笔刷、填充、渐变"]
    filter["filter/<br/>滤镜、堆栈"]
    adjust["adjust/<br/>调整"]
    geometry["geometry/<br/>变换、液化"]
    styleO["style/<br/>图层样式、形状"]
    segment["segment/<br/>分割、找照片"]
  end
  groups --> shared
  subgraph shared["operators/ 的共用基础"]
    direction TB
    composite["composite/<br/>混合、合成、栅格"]
    selection["selection/<br/>选区、蒙版"]
    kernels["kernels/<br/>模糊、距离变换、重采样"]
  end
```

每个 op 在自己文件的 `add_*_ops` 里登记一行 `OpSpec`，这一行写着 op 名、实现函数、允许的参数键和要几段二进制数据。`registry.cpp` 只把这些表连起来，所以 `capabilities.list` 返回的 op 顺序就是登记顺序。页面的 `model/ops.ts` 是 op 表的另一份，`tools/check-ops.ts` 在 `bun run check` 时对照两边的 op 名。

算子按功能分成九个子目录，其中三个是共用的基础。合成（`native/src/operators/composite/`）和选区（`native/src/operators/selection/`）几乎被所有功能算子用到，因为绘画、滤镜和几何变换最后都要按选区把结果混合回图层。`native/include/editor/operators/kernels/` 只有头文件，放从多个算子里合并出来的小算法，例如方框模糊和距离变换。功能算子之间也有少量依赖，例如图层样式用到绘画算子里的渐变，图里没有画出。各算子的公式见 [protocol.md](protocol.md) §5–6，实现要点见 [native.md](native.md) §6。

## 5. 三条主链路

### 5.1 一笔画的完整路径

画笔是最典型的编辑：拖动过程中的每一帧都只在页面的 GPU 上完成，松开以后才把整笔提交给 Worker。

```mermaid
sequenceDiagram
  participant V as 画笔手势
  participant G as DocGpu
  participant A as commitStroke
  participant S as DocumentSession
  participant B as Backend
  participant W as Worker
  V->>G: beginStroke
  loop 每帧
    V->>G: addDabs
    G->>G: 印点、合成、显示
  end
  V->>G: endStroke
  G-->>V: bake 完成
  V->>A: 提交这一笔
  A->>S: commit(stroke.apply)
  S->>B: POST /rpc
  B->>W: DPF1 帧
  W->>W: 执行 op、写日志
  W-->>S: 回执（受影响矩形）
  S->>W: layer.read
  W-->>S: 像素
  S->>G: 上传像素、换显示程序
```

按下指针时，`ui/viewport/gestures/paint.ts` 调用显示后端的 `beginStroke`。移动时，手势把合并的指针样本交给 `paint/dabs.ts` 变成印点，再用 `addDabs` 交给 `DocGpu`。每一帧 `DocGpu` 都把新印点画进笔迹缓冲，合成可见区域，再画到屏幕上。这些步骤都不离开页面进程，所以拖动的反馈不受进程间通信的影响。

松开指针时，`endStroke` 把笔迹 bake 进图层纹理，然后手势调用 `actions.commitStroke`。命令把同一份印点写成一个 `stroke.apply` op，经 `commitLocal` 交给会话。会话把它排进提交队列，经 Backend 送到 Worker。Worker 用 CPU 参考实现执行这一笔，把这一步写进日志，再回一个列出受影响矩形的回执。

`ReceiptApplier` 收到回执以后，按矩形读回 Worker 的像素，在同一个同步块里换上快照并上传像素。从这时起，屏幕上显示的是 Worker 算出的结果。如果这一层还有更新的本地笔迹在排队，旧回执就不重读这一层，否则画面会闪回旧值（[page.md](page.md) §1.3）。

### 5.2 打开一个 PSD

打开文件要把整个文件传给 Worker，再由 Worker 解码。文件可能有几百 MB，所以上传是分块的，解码在 job 线程上进行。

```mermaid
sequenceDiagram
  participant A as 打开命令
  participant F as 文件选择器
  participant U as assets.ts
  participant W as Worker
  participant S as DocumentSession
  A->>F: pickFileHandle
  F-->>A: File
  A->>U: uploadFile
  loop 每块 8 MiB，3 块并行
    U->>W: asset.chunk 与 SHA-256
  end
  U->>W: asset.commit
  A->>W: asset.profile
  W-->>A: 嵌入的配置文件
  A->>W: document.open
  Note over W: job 线程上解码 PSD，<br/>映射成文档，写日志
  W-->>A: 快照
  A->>S: openAsset，adopt
  S->>W: 读可见的页
```

图里省略了 Backend：这条链路上每个发往 Worker 的请求，都和 §5.1 一样经 Backend 转发。

`actions/document/files.ts` 先通过 `platform/fileAccess.ts` 让用户选文件。`session/assets.ts` 把文件切成 8 MiB 的块，每块先用 `crypto.subtle` 算 SHA-256，最多三块同时上传。Worker 的资产库逐块校验，再写进数据目录。上传完成后，命令用 `asset.profile` 查文件里嵌入的色彩配置文件，必要时问用户是保留还是转换。

接着命令发出 `document.open`。这是一个长任务，Worker 在 job 线程上用 `native/src/assets/psd/` 读出 PSD 的字节结构，用 `native/src/document/psd/` 把图层、蒙版、文字和样式映射成文档，并为新文档建一份日志。回到主线程以后，`Kernel` 才把文档装进文档表。页面拿到快照后建立 `DocumentSession`，`adopt` 把它设为活动文档，显示后端随后只读取可见区域需要的页。

### 5.3 崩溃与恢复

Worker 的每一步都先写进日志再回执，所以 Worker 崩溃后，文档可以恢复到最后一个已确认的步骤。

```mermaid
sequenceDiagram
  participant S as 页面 rpc
  participant R as recovery.ts
  participant B as Backend
  participant W1 as 旧 Worker
  participant W2 as 新 Worker
  W1-xB: 进程退出
  B-->>S: 在途请求失败
  S->>R: onWorkerLost
  R->>B: document.recover
  B->>W2: 启动、握手
  B->>W2: document.recover
  W2->>W2: 读 WAL 与瓦片包，重建文档
  W2-->>R: 新文档 ID、revision
  R->>R: 换上新会话
```

日志在数据目录的 journal 目录下，每个文档一个 `.wal` 文件和一个 `.pack` 文件。`.pack` 按内容存放瓦片，先 `fsync` 再写 WAL 的那一行，因此 WAL 里记下的每一步，它需要的瓦片都已经在磁盘上了。

Worker 退出时，Backend 让所有在途请求以 “worker exited” 失败。`platform/rpc.ts` 看到这个错误，或者看到某个仍然打开的文档在 Worker 里找不到，就调用 `actions/document/recovery.ts` 登记的处理函数。它对每个打开的文档发 `document.recover`，Backend 在转发这个请求前先启动新的 Worker，新 Worker 读日志把文档重建到最后一步。页面用恢复出的会话替换旧会话，图层 ID 不变，所以未提交的草稿也保留下来。

页面启动时还会用 `journal.list` 查有没有上次留下的日志。有的话，它弹出恢复对话框，让用户选择恢复还是丢弃。日志格式见 [protocol.md](protocol.md) §7，恢复的实现见 [native.md](native.md) §6.21。

## 6. 去哪里找

| 想了解的问题 | 目录 | 文档 |
|---|---|---|
| 页面的分层规则 | `tools/check-layers.ts` | 本文 §2 |
| 一个菜单项做什么 | `apps/editor-ui/src/ui/app/menus/` | [commands.md](commands.md) |
| 一个命令怎样提交 | `apps/editor-ui/src/actions/` | [page.md](page.md) §1.1 |
| 模态编辑与活动文档 | `apps/editor-ui/src/actions/core/` | [page.md](page.md) §23 |
| 应用状态的字段 | `apps/editor-ui/src/state/slices/` | [page.md](page.md) §4 |
| 回执怎样应用 | `apps/editor-ui/src/session/receipt.ts` | [page.md](page.md) §1.2 |
| GPU 显示与预览 | `apps/editor-ui/src/render/gpu/` | [gpu.md](gpu.md) |
| CPU 显示 | `apps/editor-ui/src/render/cpu/` | [page.md](page.md) §8 |
| 页面与 Worker 像素一致 | `apps/editor-ui/src/session/verify.ts` | [gpu.md](gpu.md) §8 |
| 资源由谁释放 | `apps/editor-ui/src/platform/dispose.ts` | [page.md](page.md) §7 |
| Backend 与 Worker 进程 | `apps/editor-backend/` | 本文 §3 |
| 在 acdev 2.0 上打包和运行 | `tools/build-acde.ts` | 本文 §3.1 |
| 线协议与方法 | `native/src/worker/` | [protocol.md](protocol.md) §1–3 |
| 一个 op 的参数与公式 | `native/src/document/ops/` | [protocol.md](protocol.md) §4–6 |
| 一个算子的实现 | `native/src/operators/` | [native.md](native.md) §6 |
| 撤销、历史与日志 | `native/src/document/kernel/` | [native.md](native.md) §2 |
| PSD 读写 | `native/src/assets/psd/` | [native.md](native.md) §6.20 |
| 每个里程碑的验证 | [measurements/](measurements/) | [milestones.md](milestones.md) |

## 7. 结构上的不足

功能上与 Photoshop 的差距按命令记在 [commands.md](commands.md) 每一行的第三列里，这里只列结构上的问题。

页面和 e2e 脚本里已经没有超过 600 行的 TypeScript 文件：M415 拆完了最后九个，`tools/check-rules.ts` 的 `LONG_FILES` 是空表，新文件超过 600 行时门禁直接失败。拆出的文件见 [page.md](page.md) §24。

编辑器在原样的 acdev 2.0 上能打开、绘画和存盘，但还不能取代 1.x，差距都在运行时一侧。2.0 没有 `acdev dev`，所以 `e2e/` 的脚本没有可用的客户端。层级子菜单不显示，也点不到。第一次 ⌘S 不会询问写权限，而是退回到另存为。`layer.read` 一次读 64 MiB 比 Bun 慢约一倍，时间花在后端 isolate 和页面里的整块拷贝上。数字和剖析见 [milestones.md](milestones.md) 的 M424。

op 表在页面和 Worker 各有一份。`check-ops` 只对照 op 名，参数的形状要靠 `model/opArgs.ts` 里的类型和 [protocol.md](protocol.md) §4 人工保持一致。

Worker 里仍有一些审计记下的耦合没有处理，例如 `SmartFilter` 的参数和 PSD 描述符仍以 JSON 出现在文档层以下。审计的结论和剩下的步骤见 `docs/audit/2026-12-02_native-audit.md`，页面一侧见 `docs/audit/2026-12-02_ts-audit.md`。

文档的语言也不统一：[protocol.md](protocol.md) 是英文，其余文档是中文。
