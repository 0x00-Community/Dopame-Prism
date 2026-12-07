# 页面（`apps/editor-ui/src`）

页面是编辑器的界面，用 React 19 和 TypeScript 写成，跑在 Dopame 运行时里。菜单、面板、对话框和画布上的交互都在这里。每次编辑写成一个事务，经 App Backend 发给 Worker，页面再按回执更新显示。笔迹、调整和滤镜先在 GPU 上即时预览，提交之后由 Worker 算出的像素替换，所以文档的真值不在页面上。

本文写页面内部的结构、不变量、数据表示和资源归属。进程之间怎样协作见 [architecture.md](architecture.md)，GPU 显示引擎的内部见 [gpu.md](gpu.md)，用户命令见 [commands.md](commands.md)，线协议以 [protocol.md](protocol.md) 为准。文中的文件路径都相对 `apps/editor-ui/src`，后端的代码在 `apps/editor-backend/`。

## 怎样读这份文档

§0 描述现在的结构，改动目录、层或注入点时应当同时更新它。§1 到 §10 按主题写现在的不变量、数据表示和约定，其中注明里程碑的段落记录的是当时的测量。§11 以后是按里程碑累积的工程记录，每一节写于标题里的里程碑，里面的行数、文件名和前后对比反映当时的状态，后来的重构不回头改写。

所以要找某个功能现在在哪个文件，应当以 §0 为准。要知道某个做法的来由和测量，再去读对应的里程碑小节。结构一节编为 §0，是为了不改动别的文档已经引用的 §1 到 §25。

| 节 | 内容 | 什么时候读 |
|---|---|---|
| §0 结构 | 八层与依赖、两个注入点、`actions/`、`ui/`、`session/` 与 `state/` 的内部 | 第一次读代码，或者要加文件、命令、对话框 |
| §1 `DocumentSession` | 提交队列、回执的应用顺序、本地提交计数、伪图层 id、关闭、换显示后端 | 改会话或回执处理 |
| §2 图层树 | 扁平顺序、面板行、拖放与显示程序 | 改图层面板或合成程序 |
| §3 显示接口 | `model/display.ts` 的字段、校样的数据流、视图坐标 | 改显示后端或视图变换 |
| §4 应用状态 | `AppState` 的八个切片与含义不明显的字段 | 加状态字段 |
| §5 线上类型 | `model/wire/` 里的类型说明 | 对照协议 |
| §6 辅助模块 | 参考线、路径、透视变换、数字框、对话框外框等共用模块 | 改这些模块 |
| §7 资源归属 | 每种资源的所有者与释放时机 | 加需要释放的资源 |
| §8 平台缺口 | 运行时缺的能力，以及 CPU 显示为此做的事 | 在 Dopame 运行时上遇到行为差异 |
| §9 协议说明 | 页面依赖的协议约定，已移到 protocol.md §10 | 查协议约定 |
| §10 设计令牌 | 颜色、间距、控件尺寸的令牌与检查 | 改样式 |
| §11 到 §25 | 工程记录，见下表 | 想知道某个做法的来由 |

工程记录各节的主题如下。

| 节 | 里程碑 | 主题 |
|---|---|---|
| §11 | M372、M376 | 界面亮度、字号、临时工具、选项栏溢出、键盘可达、对话框下的画布导航 |
| §12 | M377 | 渐变插值方法 |
| §13 | M377 | 三角形工具 |
| §14 | M377 | 湿边 |
| §15 | M377 | 曲率钢笔 |
| §16 | M377 | 导入 .abr |
| §17 | M381 | 竖排文字工具与竖排文字蒙版 |
| §18 | M382 | ⌘S 写到哪里 |
| §19 | M383 | 画板 |
| §20 | M388 | 图层次序、文字图层与组变换的 Photoshop 规则 |
| §21 | M390 | 改名后的应用数据迁移 |
| §22 | M392 | 共用的小抽象 |
| §23 | M397 | 模态编辑、活动文档与命令表 |
| §24 | M401 | 页面源码的目录搬移 |
| §25 | M406 | 选项栏的工具组件、视口端口与命令的单元测试 |
| §26 | M408 | 工具描述对象 |
| §27 | M411 | 稳定命令 id 与快捷键覆盖的迁移 |

§24 记的是 M401 搬移时的目录表，现在的目录以 §0 为准。

## 0. 结构

页面的源码分成八层，每层是 `apps/editor-ui/src` 下的一个或两个顶层目录。一个文件只能引用自己目录树里的文件和更低的层，不能向上或向旁边引用，任何两个模块之间也不能在运行时互相引用。这一节先看层与层之间的依赖（§0.1），再看上层交给下层的两个接口（§0.2），然后依次看命令（§0.3）、界面（§0.4）、会话（§0.5）和应用状态（§0.6）的内部。§1 以后各节再展开其中的不变量。

### 0.1 层与依赖

下图是八层和它们之间的主要依赖。实线表示至少有一处值引用，虚线表示只引用类型。图里只画出相邻两层之间的边和三条跨层的边，其余跨层的引用列在图后的表里。

```mermaid
flowchart TB
  main["7 main.tsx<br/>入口"]
  ui["6 ui/<br/>React 界面"]
  subgraph L5["5 actions/"]
    barrel["index.ts<br/>命令的出口"]
    cmds["十个功能目录"]
  end
  state["4 state/<br/>store 与切片"]
  subgraph L3["第 3 层"]
    session["session/<br/>文档会话"]
    render["render/<br/>GPU 与 CPU 显示"]
  end
  paint["2 paint/<br/>笔迹数学"]
  subgraph L1["第 1 层"]
    formats["formats/<br/>文件格式"]
    platform["platform/<br/>运行时服务"]
  end
  model["0 model/<br/>数据与数学"]
  main --> ui
  ui --> barrel
  barrel --> cmds
  cmds --> state
  cmds --> session
  state -. 类型 .-> session
  ui -- 组合根 --> render
  render --> paint
  session --> formats
  session --> platform
  paint --> platform
  formats -. 类型 .-> model
  platform --> model
```

每层负责的事情如下。

| 层 | 目录 | 负责 |
|---:|---|---|
| 0 | `model/` | 纯数据与数学：线上类型、op 表、颜色、渐变、路径、图层树、显示接口、几何 |
| 1 | `platform/` | 运行时服务：`rpc`、`perf`、偏好、存储、文件访问、调试参数、视口端口 |
| 1 | `formats/` | 不需要文档的文件格式：PDF 封装、.abr 解析、文件名、字节拼接 |
| 2 | `paint/` | 页面上的笔迹数学：印点、对称、双重画笔、颜色动态、笔尖纹理、文字栅格化，已安装字体的列表（`fonts.ts`，§34） |
| 3 | `render/` | 显示引擎：`render/gpu/` 是 WebGPU 引擎，`render/cpu/` 是没有 WebGPU 时的 CPU 显示 |
| 3 | `session/` | 一个打开的文档与 Worker 的对话，临时文档，资产通道，协议核对 |
| 4 | `state/` | 应用 store、按切片分的字段与初值、预设、对话框记忆 |
| 5 | `actions/` | 所有用户命令，菜单、快捷键、面板和动作播放都调用同一批函数 |
| 6 | `ui/` | React 组件：外壳与菜单、选项栏、面板、对话框、视口、叠加层、共用控件 |
| 7 | `main.tsx` | 入口，先导入改名前的旧存储，再挂载 `ui/app/app.tsx` 的 `App` |

完整的跨层引用如下。“值”表示至少有一处值引用，“类型”表示只引用类型，空格表示没有引用。

| 引用方 | `model/` | `platform/` | `formats/` | `paint/` | `render/` | `session/` | `state/` | `actions/` |
|---|---|---|---|---|---|---|---|---|
| `main.tsx` | | 值 | | | | | | |
| `ui/` | 值 | 值 | 值 | 值 | 值 | 值 | 值 | 值 |
| `actions/` | 值 | 值 | 值 | 值 | | 值 | 值 | |
| `state/` | 值 | 值 | | 值 | | 类型 | | |
| `session/` | 值 | 值 | 值 | | | | | |
| `render/` | 值 | 值 | | 值 | | | | |
| `paint/` | 值 | 值 | | | | | | |
| `platform/` | 值 | | | | | | | |
| `formats/` | 类型 | | | | | | | |

`render/` 和 `session/` 在同一层，但彼此不引用。会话只认识 `model/display.ts` 里的 `DisplayBackend` 接口，显示引擎实现这个接口，两者在启动时由界面接起来（§0.2）。

这些规则由 `tools/check-layers.ts` 检查，它在 `bun run check` 里运行。除了层的顺序，它还检查三件事。

| 规则 | 例外表 |
|---|---|
| `ui/` 只经 `actions/index.ts` 引入命令 | `BARREL_BYPASS`，M397 起为空 |
| `ui/` 只从 `render/` 和 `session/` 引入类型 | `UI_VALUE_IMPORTS`，现有七项 |
| 非测试文件不能引用 `*.test.ts` | 无 |

`UI_VALUE_IMPORTS` 里的七项分在三个文件。`ui/app/app.tsx` 和 `ui/app/gpuDevice.ts` 是组合根，要新建 `GpuEngine`、`DocGpu` 和 `CpuDisplay`，也要在启动时核对协议。`ui/viewport/gestures/select.ts` 调用磁性套索的边缘跟踪。M445 去掉了 `app.tsx` 与 `preferences.tsx` 对 `session/session.ts` 的两项：历史配置不再是 `DocumentSession` 的静态字段，界面经 `actions.installHistory` 与 `actions.automaticHistoryBudget` 取用它（§0.2）。

### 0.2 注入点：显示后端、历史配置与视口端口

下层不能引用上层，但会话要用显示引擎和历史配置，命令也要知道视口的尺寸并请求重画。这几处都由下层定义接口和注入函数，由界面在启动或挂载时注入实现。所以下层只依赖接口，测试也能换上假的实现（§25.5）。

```mermaid
flowchart TB
  subgraph uiL["ui/"]
    boot["app/app.tsx<br/>app/gpuDevice.ts"]
    loop["viewport/renderLoop.ts"]
  end
  subgraph actL["actions/"]
    barrel["index.ts"]
    cmds["各命令"]
  end
  factory["session/sessionEnv.ts<br/>SessionEnv"]
  sess["session/session.ts<br/>DocumentSession"]
  subgraph renderL["render/"]
    gpu["gpu/engine.ts<br/>DocGpu"]
    cpu["cpu/display.ts<br/>CpuDisplay"]
  end
  iface["model/display.ts<br/>DisplayBackend"]
  port["platform/viewport.ts<br/>ViewportPort"]
  boot -- new --> gpu
  boot -- new --> cpu
  boot -- setDisplayFactory --> barrel
  barrel -- 转出 --> factory
  cmds -- sessionEnv --> factory
  cmds -- 传入工厂 --> sess
  sess -. 调用 .-> iface
  gpu -. 实现 .-> iface
  cpu -. 实现 .-> iface
  loop -- setViewport --> port
  cmds -- invalidate --> port
```

| 角色 | 显示后端 | 视口端口 |
|---|---|---|
| 接口 | `DisplayBackend`（`model/display.ts`） | `ViewportPort`（`platform/viewport.ts`） |
| 注入函数 | `setDisplayFactory`、`setHistoryConfig`（`session/sessionEnv.ts`） | `setViewport` |
| 界面怎样拿到注入函数 | 经 `actions/index.ts` 转出 | 直接引用 `platform/` |
| 注入方 | `ui/app/gpuDevice.ts` 注入 GPU 工厂 | `ui/viewport/renderLoop.ts` |
| 另一个注入方 | `ui/app/app.tsx` 在没有 WebGPU 时注入 CPU 工厂 | 无 |
| 实现 | `DocGpu` 与 `CpuDisplay` | 渲染循环的端口对象 |
| 谁取用 | 新建、打开、复制文档的命令取工厂，传给 `DocumentSession` | 命令与界面经 `viewport` 转发对象 |

会话自己不调用 `sessionEnv()`。这个函数返回会话环境 `SessionEnv`：显示工厂（Render）和历史配置 `HistoryConfig`（`session/historyConfig.ts`，Application）。命令在新建会话时把它传入（`DocumentSession.create`、`openAsset`、`duplicate`、`fromSnapshot`），会话用其中的工厂建显示后端，载入后用其中的历史配置向 Worker 发 `history.configure`，并记下 Worker 算出的自动预算。换后端时调用 `replaceDisplay`（§1.7），传的是 `sessionEnv().display`。视口端口的细节见 §25.2。

历史配置在启动时由 `ui/app/app.tsx` 按偏好建一份（`actions.installHistory`，`actions/document/purge.ts`），偏好对话框改上限或预算时调用 `configureHistory`，读自动预算用 `automaticHistoryBudget`。M445 之前这三个值是 `DocumentSession` 的可变静态字段，测试之间会互相影响（审计 N6）；现在测试各建一份 `HistoryConfig` 和 `SessionEnv`（`session/historyConfig.test.ts`）。注入点模块里的两个 `let`（`display` 与 `history`）仍是模块状态，列在 `MODULE_STATE` 里，ST6 改成入口创建的 Application 对象以后删掉。

### 0.3 命令（`actions/`）

`actions/` 有十个目录和一个出口文件 `actions/index.ts`。界面只经这个文件调用命令，所以目录内部可以重新划分而不影响界面。动作面板用的整组函数以命名空间 `macros` 转出。

```mermaid
flowchart TB
  ui["ui/"]
  barrel["actions/index.ts"]
  subgraph dirs["actions/ 的十个目录"]
    automate["automate/<br/>动作与批处理"]
    subgraph plain["没有模态编辑"]
      document["document/"]
      layers["layers/"]
      export["export/"]
    end
    subgraph modal["有模态编辑"]
      transform["transform/"]
      paint["paint/"]
      filters["filters/"]
      image["image/"]
      select["select/"]
    end
    core["core/<br/>共用基础"]
  end
  ui --> barrel
  barrel -- 转出 --> dirs
  automate --> plain
  automate --> modal
  document --> layers
  transform --> paint
  plain --> core
  modal --> core
  core -- 模态注册表 --> modal
```

功能目录都引用 `actions/core/`。`actions/core/` 反过来引用五个功能目录，因为模态注册表 `actions/core/modal.ts` 要登记各模态编辑的提交和取消命令（§23.1）。目录之间的这个环不是模块之间的环，`check-layers` 只禁止文件级的运行时环。`actions/automate/` 的动作播放器要调用几十个命令，它直接引用各功能目录，不经 `index.ts`，否则 `index.ts` 与播放器会互相引用（§23.4）。

| 目录 | 放什么 |
|---|---|
| `actions/core/` | 命令共用的内部函数、图层检查 `guard.ts`、模态注册表、活动文档、视图与新文档的接管、历史 |
| `actions/document/` | 新建、打开、保存、恢复整个文档，配置文件与校样，清理内存 |
| `actions/layers/` | 图层、蒙版、图层样式、智能对象与智能滤镜、画板、图层复合、剪贴板 |
| `actions/export/` | SVG、CSS、图像资源与颜色查找表的导出 |
| `actions/select/` | 选区、路径、参考线、标尺与注释 |
| `actions/paint/` | 绘画、画笔、颜色、填充、移除与修复、形状、文字与文字样式、工具预设 |
| `actions/image/` | 图像菜单的命令、调整、裁剪与拉直 |
| `actions/filters/` | 滤镜命令、内容识别填充、液化、模糊画廊 |
| `actions/transform/` | 自由变换、变形、操控变形、透视变形 |
| `actions/automate/` | 动作播放器、批处理、图像处理器、联系表、载入堆栈、Photomerge、合并到 HDR、数据组 |

### 0.4 界面（`ui/`）

`ui/` 按界面的部位分成九个目录。`ui/app/app.tsx` 是唯一的组合根：它建显示引擎、注入显示工厂、读入偏好与预设，再画出菜单栏、工具栏、选项栏、面板、视口和当前对话框。下图画出从入口往下的组装关系，以及各部位对共用控件的引用。

```mermaid
flowchart TB
  main["main.tsx"]
  subgraph app["app/"]
    apptsx["app.tsx<br/>组合根"]
    chrome["chrome.tsx<br/>菜单栏与工具栏"]
    menus["menus.ts<br/>菜单树兼命令表"]
    menufiles["menus/<br/>每个顶层菜单一个文件"]
  end
  subgraph options["options/"]
    bar["optionsBar.tsx"]
    tools["tools/<br/>按工具分的组件"]
  end
  panels["panels/<br/>面板"]
  dialogs["dialogs/<br/>按菜单分目录"]
  subgraph vp["viewport/"]
    viewport["viewport.tsx"]
    gestures["gestures/<br/>画布手势"]
  end
  desc["tools/<br/>工具描述对象"]
  overlays["overlays/<br/>画布叠加层"]
  widgets["widgets/<br/>共用控件"]
  hooks["hooks/<br/>共用 hook"]
  main --> apptsx
  apptsx --> chrome
  apptsx --> menus
  menus --> menufiles
  chrome --> bar
  bar --> tools
  apptsx --> panels
  apptsx --> dialogs
  apptsx --> viewport
  viewport --> gestures
  viewport --> overlays
  gestures --> desc
  bar --> desc
  desc --> tools
  options --> widgets
  panels --> widgets
  dialogs --> widgets
  dialogs --> hooks
  vp --> widgets
  overlays --> hooks
```

| 目录 | 放什么 | 入口 |
|---|---|---|
| `ui/app/` | 外壳、菜单栏、工具栏、工具表、快捷键、右键菜单、浮动面板、GPU 设备 | `app.tsx` |
| `ui/app/menus/` | 每个顶层菜单一个文件，`types.ts` 放菜单项类型与共用状态 | `ui/app/menus.ts` |
| `ui/options/` | 选项栏、溢出菜单、画笔与渐变选择器 | `optionsBar.tsx` |
| `ui/options/tools/` | 每个工具或工具组一个选项组件（§25.1），由工具描述对象引用 | 无 |
| `ui/tools/` | 每个工具一个描述对象：手势、选项组件、设置键（§26） | `index.ts` |
| `ui/panels/` | Layers、Channels、History、Properties 等面板 | `index.tsx` |
| `ui/dialogs/` | 按菜单分的九个子目录，外框 `frame.tsx`，对话框表 `registry.tsx` | `index.tsx` |
| `ui/viewport/` | 画布、文档标签、渲染循环、开始屏幕 | `viewport.tsx` |
| `ui/viewport/gestures/` | 每种工具在画布上的指针手势 | `index.ts` |
| `ui/overlays/` | 画在画布上方的选区、变换框、参考线、路径、标尺等 | 由视口挂载 |
| `ui/widgets/` | 数字框、滑块、色块、弹出菜单、拖动、字体框（`fontPicker.tsx`，§34）等共用控件 | 无 |
| `ui/hooks/` | 对话框导航、叠加层画布、指针、记忆值、Worker 预览防抖 | 无 |

图里省略了几条反向的引用，它们都只取一个共用的定义。

| 引用方 | 被引用的文件 | 取什么 |
|---|---|---|
| `ui/options/`、`ui/panels/`、`ui/dialogs/` | `ui/app/toolDefs.ts` | 工具表（M416 起是按 `TOOL_FACES` 顺序排的描述对象） |
| `ui/dialogs/prefs/` | `ui/app/menus.ts`、`ui/app/shortcuts.ts`、`ui/app/shortcutOverrides.ts` | 快捷键对话框要的命令表、组合键格式与覆盖的存储 |
| `ui/dialogs/prefs/preferences.tsx` | `ui/app/gpuDevice.ts` | 改 GPU 页预算 |
| `ui/panels/layerMenus.tsx` | `ui/app/menus/types.ts` | 菜单项类型，样式管理项与 Layer ▸ Layer Style 共用并带命令 id |
| `ui/viewport/docTabs.tsx` | `ui/app/canvasMenu.tsx` | 标签上的右键菜单 |
| `ui/widgets/` | `ui/dialogs/edit/gradientEditor.tsx` | 渐变编辑器 |
| `ui/widgets/` | `ui/panels/color.tsx`、`ui/panels/thumb.tsx` | 色块与缩略图 |
| `ui/options/` | `ui/panels/` 的画笔、工具预设与文字面板 | 选择器的内容 |
| `ui/overlays/rulers.tsx` | `ui/viewport/gestures/guide.ts` | 从标尺拖出参考线 |
| `ui/hooks/overlayCanvas.ts` | `ui/overlays/overlayFrame.ts` | 叠加层画布的准备 |

### 0.5 会话（`session/`）

`DocumentSession` 是一个打开的文档：它持有 Worker 里那份文档的快照、一个显示后端和提交队列。M403 拆出五个部件，M414 又拆出四个，各部件的职责见 §1 开头的表。下图是 `session/` 里的引用关系。

```mermaid
flowchart LR
  actions["actions/"]
  subgraph s["session/"]
    session["session.ts<br/>DocumentSession"]
    subgraph parts["部件"]
      direction TB
      queue["queue.ts"]
      preview["preview.ts"]
      program["displayProgram.ts"]
      receipt["receipt.ts"]
      history["history.ts"]
      thumbs["thumbs.ts"]
      channels["channels.ts"]
      reads["reads.ts"]
      verify["verify.ts"]
    end
    util["sessionUtil.ts"]
    tx["transaction.ts"]
    temp["tempDoc.ts<br/>临时文档"]
    assets["assets.ts<br/>资产通道"]
  end
  rpc["platform/rpc.ts"]
  actions --> session
  actions --> temp
  actions --> assets
  session --> parts
  queue --> tx
  receipt --> verify
  receipt --> util
  thumbs --> util
  program --> util
  session --> util
  temp --> tx
  temp --> assets
  session --> rpc
  tx --> rpc
  assets --> rpc
```

部件和会话之间还有几条只引用类型的边没有画出：`receipt.ts`、`queue.ts` 和 `preview.ts` 引用 `CommitOptions` 等会话的类型，`receipt.ts` 还引用 `SessionThumbs`，`queue.ts` 引用 `ReceiptApplier`，`preview.ts` 引用 `CommitQueue`，`displayProgram.ts` 引用 `ChannelView`；`tempDoc.ts` 和 `magnetic.ts` 引用 `DocumentSession` 的类型。

| 文件 | 负责 | 谁用 |
|---|---|---|
| `session/session.ts` | `DocumentSession` 与它的九个部件（§1） | 命令与界面 |
| `session/transaction.ts` | 拼出事务的请求体，生成事务 id | 会话与临时文档 |
| `session/tempDoc.ts` | 没有视图的临时文档，用完即关（§7） | 批处理与合成类命令 |
| `session/assets.ts` | 上传与下载资产 | 打开、置入、导出 |
| `session/sessionEnv.ts` | 显示工厂与历史配置的注入点，`SessionEnv`（§0.2） | 启动流程与命令 |
| `session/historyConfig.ts` | 历史步数上限、内存预算与 Worker 回报的自动预算（§0.2） | 启动流程、偏好对话框、会话载入 |
| `session/protocol.ts` | 启动时对照 Worker 的 `capabilities.list` | `ui/app/app.tsx` |
| `session/magnetic.ts` | 磁性套索的边缘图与路径跟踪 | `ui/viewport/gestures/select.ts` |

### 0.6 应用状态（`state/`）

`state/store.ts` 定义 store、`useApp` 和 `AppState`。`AppState` 由 `state/slices/` 的八个接口拼成，每个切片文件导出接口和初值（§4）。切片之间只有类型引用，图里画成虚线。

```mermaid
flowchart TB
  users["actions/ 与 ui/"]
  helpers["notify.ts、extras.ts<br/>panels.ts、cloneSource.ts"]
  stored["presets/<br/>存进 localStorage 的预设"]
  store["store.ts<br/>store、useApp、AppState"]
  subgraph slices["slices/"]
    docs["docs.ts"]
    ui["ui.ts"]
    dialogs["dialogs.ts"]
    tools["tools.ts"]
    paint["paint.ts"]
    modal["modal.ts"]
    view["view.ts"]
    presets["presets.ts"]
  end
  types["types.ts<br/>值类型"]
  session["session/session.ts"]
  users --> store
  users --> helpers
  users --> stored
  helpers --> store
  stored --> store
  store --> slices
  modal -.-> tools
  ui -.-> tools
  dialogs -.-> types
  modal -.-> types
  view -.-> types
  presets -.-> stored
  docs -.-> session
```

`docs.ts` 只引用 `DocumentSession` 的类型。store 里放着会话对象，但 `state/` 不依赖会话的实现。`state/` 对 `paint/` 只有一处值引用：`state/slices/paint.ts` 从 `paint/symmetry.ts` 取对称设置的初值 `NO_SYMMETRY`，其余都只引用类型。

| 文件 | 负责 |
|---|---|
| `state/store.ts` | store、订阅、`AppState` 与初值的拼装 |
| `state/slices/` | 八个切片的接口与初值（§4） |
| `state/types.ts` | 切片共用的值类型 |
| `state/notify.ts` | 拒绝提示、信息提示与状态栏文字 |
| `state/presets/` | 画笔、笔尖、渐变、自定形状、动作与工作区的预设，存在 localStorage |
| `state/dialogMemory.ts` | 对话框记住的上一次设置 |
| `state/extras.ts` | View ▸ Show 里各项额外内容的开关 |
| `state/panels.ts` | 浮动面板的开关 |
| `state/cloneSource.ts` | 仿制源的槽与变换 |

## 1. `DocumentSession`（`session/session.ts`）

一个会话对应 Worker 里的一个文档，加上一个显示后端（`DisplayBackend`，由启动时注入的 `DisplayFactory` 创建，见第 7 节）。

`DocumentSession` 由九个部件组成：M403 拆出回执、历史、缩略图、通道视图和校验，M414 又拆出提交队列、预览、显示程序和读取。每个部件是一个类或一组函数，私有字段跟着用到它们的方法一起搬了过去。`DocumentSession` 持有部件的实例，公开方法和字段原样保留，只是转给部件，所以调用点没有改。部件通过构造时传入的会话本身读写快照、显示后端和当前图层。会话的私有方法以闭包的形式交给部件：`#readPixels` 交给回执和显示程序，`#readTiles`、新建显示后端交给回执，`#ensureOpen` 交给提交队列和预览。显示程序的 `push`（原来的 `#pushLayers`）和 `invalidateEffects` 也以闭包交给回执。

| 文件 | 部件 | 负责什么 | 行数 |
|---|---|---|---:|
| `session/session.ts` | `DocumentSession` | 工厂方法、显示后端与页面加载器、伪图层 id 的读取分派 `#readPixels`、多选、换显示后端、小的读取、关闭 | 579 |
| `session/queue.ts` | `CommitQueue` | 提交队列 `#queue`、`commit`、撤销与重做、`idle`、可取消的在途事务与 `cancelRunning`、`amend` 用的上一次提交 | 99 |
| `session/preview.ts` | `SessionPreview` | 对话框预览的事务与签名，`commitPreview`、`dropPreview`、`keepPreview` | 58 |
| `session/displayProgram.ts` | `SessionProgram` | 显示程序 `push`（原 `#pushLayers`）、移动残影、效果伪图层集合、调整预览 `#adjusting`、蒙版视图的开关 | 131 |
| `session/reads.ts` | 四个函数 | 取点下的图层 `layersAt`、校样 LUT、区域取色 `sampleArea`、导出 | 78 |
| `session/history.ts` | `SessionHistory` | 历史列表与游标、`historyView`、历史画笔的源与伪图层、存盘点（`modified`、`markSaved`）、历史快照 | 115 |
| `session/thumbs.ts` | `SessionThumbs` | 图层、蒙版、通道与颜色缩略图，两个防抖定时器，关闭时停掉它们 | 114 |
| `session/channels.ts` | `ChannelView` | 当前通道、单通道显示、快速蒙版，以及灰度、双色调、通道视图和快速蒙版在显示程序末尾追加的伪图层 | 110 |
| `session/receipt.ts` | `ReceiptApplier` | 回执应用 `apply`、画布尺寸变化 `#reshape`、全量载入 `loadAll`、选区 mask 与图层蒙版的读取和代次、`#local` 计数 | 279 |
| `session/verify.ts` | 四个函数 | 本地笔迹与蒙版的 golden 对照、整幅合成对照、预览对照 | 48 |

### 1.1 提交队列

- `commit`、`undo`、`redo` 都串在 `CommitQueue`（`session/queue.ts`）的同一个 `#queue` 上，严格按调用顺序执行；前一个失败不影响后一个（`then(run, run)`），队列本身吞掉错误，调用者拿到的 promise 仍然会 reject。
- `expected_revision` 在**轮到它执行时**才取 `snapshot.revision`，所以排队中的提交总是基于前一个回执之后的版本。
- 只含回执的回复（M443，protocol §2 “Receipt-only replies”）：改动已经提交，但 Worker 组装完整回复失败，回复里没有 `snapshot` 和 `affected`。`CommitQueue` 用 `model/receiptCompletion.ts` 的 `completeReceipt` 读一次 `document.snapshot` 补全，`ReceiptApplier.apply` 看到 `partial` 就走画布尺寸变化的路径，新建显示后端并整份重读。
- `transaction_id` 同时用作幂等键和 trace id。`amend: true` 时会话把自己上一次同名提交的事务 id 发给 Worker（`amend: "<tx>"`），Worker 只在历史栈顶正是那一步时合并；中间撤销过或栈顶是别人的步骤就新开一步。
- 对话框预览走 `commitPreview` / `dropPreview` / `keepPreview`（`SessionPreview`，`session/preview.ts`）：预览提交带 `preview: true`，Worker 把重做分支暂存在文档的预览槽里；取消调 `edit.preview.drop`（撤销预览并放回重做分支），确定调 `edit.preview.keep`（丢弃重做分支，和任何新编辑一样）。`history.list` 有预览时带 `preview`，`historyView` 据此显示对话框打开前的历史（历史面板只读 `historyView`，撤销逻辑仍用原始 `history` / `historyCursor`）。
- 精度标记（M448）：回执与 `history.list` 的每一项带 `precision: [{op, when, loss}]`（protocol `edit.commit`）。历史面板（`ui/panels/history.tsx`）在有警告的项后面显示 8-bit 标记，状态栏（`ui/viewport/viewport.tsx` 的 `PrecisionChip`）在当前一步有警告时显示 8-bit step；两处的提示文字都由 `model/precision.ts` 的 `precisionSummary` 把不重复的 `loss` 连成一句。标记只读 `historyView`，撤销与重做后跟着当前一步变。M452 起 `history.list` 另带 `base_precision`：裁剪、清空历史或 Worker 重启以后不再列出的步骤里，仍在当前状态中生效的警告。历史面板在第一行（文档名）显示它的 8-bit 标记，状态栏在游标位于第 0 步时显示它（`SessionHistory.basePrecision`，`session/history.ts`）。
- **取消长提交**：`commit` 带 `cancellable: true` 时（滤镜：`applyFilter` 的提交和 `previewWorkerFilter` 的预览提交；Photomerge 的拼接与填充，§36），会话在 `edit.commit` 在途期间记下它的 `transaction_id`；`cancelRunning()` 发 `job.cancel {transaction_id}`（protocol §3），`progress()` 发 `job.progress`，只在 Worker 正在跑的正是这次提交时返回进度与阶段名，否则返回 null；Worker 回 `CANCELLED`，这次提交像其他失败的提交一样 reject，文档、历史、回执和恢复都不受影响。`actions.cancelRunningJob()` 调它，并在没有菜单和对话框时由 Esc 触发；状态栏显示 Cancelled，不弹拒绝提示。`previewWorkerFilter` 每次被调用（参数变了或对话框关闭）先取消还在跑的旧预览；按了 OK 之后再按 Esc，`finishWorkerFilter` 发现预览已被取消就不再重新提交。
- `idle()` 在队列里所有已排的提交、撤销、重做都应用完之后 resolve；动作播放每步之间等它。

### 1.2 回执的应用顺序（`session/receipt.ts` `ReceiptApplier.apply`）

1. 会话已关闭则直接返回；画布尺寸变了走 `#reshape`（新建显示后端、全部重载，旧后端无论成败都在 `finally` 里销毁）。
2. **先取齐数据**：对回执里每个受影响的矩形，按显示后端当前驻留的级别（`residentRects`）读像素；同时读选区 mask 和图层蒙版（并发上限 `PARALLEL` = 6）。`channel` 为 `mask`、`fill` 的矩形不在这里读；效果通道（`shadow`、`stroke`、`glow`、`inner`、`inner_glow`、`satin`、`bevel_highlight`、`bevel_shadow`）换成效果伪图层 id。
3. HUD 打开且带 `verify` 时做 golden 对照（[gpu.md](gpu.md) §8）。
4. **在同一个同步块里一次换上**：替换快照；释放消失的图层的显示资源；修正当前图层（被删时取最上面一层，新建的图层成为当前图层）；保留仍存在的多选；调用 `onApply`；换选区 mask 和图层蒙版；校正 `maskTarget`；对新建和刷新的区域 `invalidate`、上传取到的像素；`SessionProgram.push` 生成新的显示程序。这样画面不会出现半应用的帧。
5. 之后刷新历史列表、请求缩略图、通知订阅者（`changed`）。

### 1.3 本地提交计数（`#local`）

`commitLocal`（`actions/core/internal.ts`）先在 GPU 上把结果 bake 进图层，再提交，提交带 `localLayer`。`#local` 在 `ReceiptApplier` 里，记每个图层还在排队的本地提交数：`commit` 入队时调 `queueLocal` 加一，回执应用后减一，减到 0 时 `display.unpin(layer)`（笔画期间钉住的页可以淘汰了）。回执应用时若该层还有更新的本地提交在排队（计数 > 1），就**不重读**这一层的像素（画面上已经是更新的状态，重读会闪回旧值），`localMask` 时也不重读它的蒙版，golden 也只对最后一个做。提交失败时 `commitLocal` 报错并 `reloadLayers` 整体重读。

### 1.4 显示用的伪图层 id

显示后端只认 id，下面这些 id 不是 Worker 的图层，`#readPixels` / 加载器按 id 的形状分派：

| id | 含义 | 读取 |
|---|---|---|
| `<layer>::<channel>` | 图层样式的效果栅格（`model/layerTree.ts` 的 `EffectChannel`、`effectId`、`parseEffectId`） | `layer.read` 带 `channel` |
| `::quickmask`（`QUICK_MASK_LAYER`） | 快速蒙版通道，走与图层蒙版相同的蒙版页 | `channel.read`（通道 `Q`） |
| `<layer>@<step>@<entry>` | 历史记录画笔的源：该层在第 step 个历史步骤时的像素；`entry` 是那一步的 `transaction_id`（0 步为 `snapshot`），让之后不同的同号步骤区分开 | `layer.read` 带 `step` |

- `historySourceId`：源步骤超过当前历史游标时退回 0；源也可以是快照（`historySnapshotSource`，伪图层 `<id>@s<index>@snapshot`，读 `layer.read {source_snapshot}`）；换源时释放上一个伪图层；新槽在被 `invalidate` 标为缺页之前读作空，之后按需加载。
- 历史记录画笔的源以 Worker 为准：文档载入时 `setHistorySource({step: 0})`，面板里点哪一行（步骤或快照）就发 `history.configure {document_id, source_step | source_snapshot}`；`refreshHistory` 每次回执后从 `history.list` 取回 `source` 与 `memory`，所以裁剪把源换成 `History Brush Source` 快照时画笔图标跟着移过去（native §6.70）。`historyMemory` 给 History 面板菜单的“History: X of Y”与 Purge 对话框用；首选项 Performance 的 History Memory（MiB，0 = 自动）与 History States 一起经 `configureHistory` 发给 Worker。内存拒绝（`OUT_OF_BUDGET` 且 `details.reason = memory`）在拒绝提示里只显示 Worker 的消息，不带错误码前缀。
- `SessionProgram` 的 `#effects` 记上一次显示的效果伪图层，下一次 `push` 时不再出现的那些归还槽位。
- 有显示槽的节点（`#slotNodes`）：除组以外的全部——像素层，以及为了蒙版的调整图层。组只影响合成程序。
- **均匀块不传像素。** 给显示用的读取都经 `#readTiles(method, payload, bpp)`，它加上 `uniform_ok: true`（协议 §3.0），用 `model/tileReply.ts` 解回复：`tileData` 在整块只有一个值时给 `{uniform: [...]}`，否则把紧排的片展开成完整矩形（`expandTiles`）。走这条路的有：页面加载器（图层、蒙版、快速蒙版；加载器的返回类型是 `PageData = Uint8Array | UniformPage`，GPU 后端把 `{uniform}` 交给共享页，见 [gpu.md](gpu.md) §2，CPU 后端用 `pageBytes` 展开）、回执后的重读（展开后 `uploadAt`，`write()` 自己认出均匀块；`[perf] receipt` 的 `bytes` 是实际传输的字节）、移动工具的画布外预览、图层蒙版和快速蒙版的分条读取、CPU 显示的 `composite.read`。golden 对照、复制、导出等其余读取不带 `uniform_ok`，回复与以前相同。

### 1.5 其他状态

- **选区 mask** 的 CPU 副本（`mask`）：按 `generation` 判断是否要重读，按行分块读（每块 ≤ 8 MiB）；`selected(x, y)` 以 128 为界。
- **图层蒙版** 的代次记在 `ReceiptApplier` 的 `#layerMaskGen`。第一次读蒙版或通道时只读 Worker 实际存了值的区域（`stored`），其余是缺省值，由显示后端填（未加载的页取槽的填充值）；之后的整体刷新（撤销、缺省值改变）读全部（`session/sessionUtil.ts` `firstRegion`）。快速蒙版通道走同一条路径。
- **`maskTarget`**：调整图层没有像素，选中它时总是以蒙版为目标（`setActive`）；当前图层没有蒙版时清掉。
- **多选**：`selectedIds` 总是包含当前图层；`selectedTop` 是作为整体移动的那些（自上而下，所选组里面的图层不单独列出）。
- **`#adjusting`**（`SessionProgram`）：Properties 面板编辑调整图层时的参数，`adjustment.update` 提交生效之前只用于显示（`previewAdjustment`）。
- **缩略图**：图层缩略图防抖 120 ms；通道缩略图（`requestChannelThumbs`）防抖 200 ms，在长边 ≤ 256 的级别上读合成和各通道，再用 `boxThumb` 盒式缩到 64 px；颜色缩略图是合成的 R、G、B 三张灰图加 RGB。`boxThumb` 把透明区域合到白底上，和 Photoshop 的通道缩略图一样。

### 1.6 关闭

- `close(notifyWorker = true)`：置 `#closed`，清掉缩略图和通道缩略图的定时器，等队列排空后发 `document.close`（失败忽略），销毁显示后端。恢复流程（`actions/document/recovery.ts`）用 `close(false)`：重启后的 Worker 已经没有这个文档。
- 关闭之后才轮到执行的提交 / 撤销抛 `DocumentClosed`；`actions/core/internal.ts` 的 `report` 只记日志、不在状态栏提示它（关闭文档不应看起来像出错）。已在途的回执到达时 `ReceiptApplier.apply` 直接返回。
- 工厂方法（`create`、`duplicate`、`fromSnapshot`、`openAsset`）首次加载失败时关闭会话再抛出，不泄漏显示资源和 Worker 文档。

### 1.7 换显示后端（`replaceDisplay`）

`replaceDisplay(factory)` 换掉会话的显示工厂，用新工厂建一个显示后端，再走与 `#reshape` 相同的全量重载（`ReceiptApplier.loadAll`：图层程序、各图层失效、选区、图层蒙版、历史、缩略图），旧后端在 `finally` 里销毁。它排在提交队列里，所以不会和在途的提交、撤销交错。只属于旧后端的显示状态在重建前清掉：历史画笔的伪图层、移动残影、效果图层集合，以及快速蒙版 / 通道视图 / 双色调“已显示”的标记（重建后由 `SessionProgram.push` 按当前状态重新放进程序）；蒙版视图在重载后重新失效一次。目前唯一的调用者是 GPU 设备丢失后的恢复（[gpu.md](gpu.md) §9）。

## 2. 图层树：扁平顺序（`model/layerTree.ts`）

快照的 `nodes` 自下而上列出所有图层。组的表头紧挨在它连续的子树**上面**，每个节点带 `parent_id`，所以树是隐含在扁平顺序里的。面板行、拖放目标和 GPU 合成程序都从这张表推出来，会话和面板都不自己遍历树。

- `ownsPixels`：栅格层和文字层；组和调整图层没有像素。
- `pixelSubtree(nodes, id)`：移动 `id` 时一起偏移的像素层（它自己，或组里所有非组图层）。
- `effectiveLocks`：Worker 实际执行的锁——自己的或任一上级组的，`all` 蕴含其他三把（protocol §5.14）。`positionLocked`：自己位置被锁，或（对组）组里任一图层位置被锁。
- `treeRows(nodes, collapsed)`：面板行，自上而下，跳过收起的组的内容。
- `planDrop(nodes, dragId, target, zone, collapsed)`：拖放落点 → `layer.move` 的参数；`index` 是从新父级的子节点里拿掉被拖子树之后、自下而上的位置。什么都不改变或会把组放进自己里面时返回 `null`。
- `displayProgram(nodes, adjusting)`：显示程序，自下而上，每个可见组用 begin / end 包起来，规则与 Worker `layer_tree.cpp` 的 `composite_program` 相同，所以 GPU 和 CPU 显示合成组的方式与 `composite.read` 完全一致。`adjusting` 覆盖正在编辑的调整图层的参数。细节：
  - end 项带组的 id，这样组蒙版的页（按图层 id 存）能找到。
  - **剪贴组**：一个不剪贴的基底层加上紧挨在它上面的剪贴兄弟层，作为一个隔离组合成，用基底层的模式和不透明度；基底层本身以 Normal、不透明度 1 画，剪贴层以 source-atop 画（`atop`）。
  - **图层样式**：Worker 为每个带样式的图层算出各效果的栅格（protocol §5.12），显示成伪图层 `<id>::shadow` 等；颜色叠加和渐变叠加不出栅格，在着色器里直接作用到图层像素（`overlay`、`gradient`，渐变参数见 `gradientMeta`）。图层上方的效果按 Photoshop 的顺序：Satin、Inner Glow、Inner Shadow、Bevel、Stroke。
  - `effectLayers`：每个效果伪图层的像素可能出现的范围 = 图层边界按效果的延伸外扩。
- `actions/core/internal.ts` `topLevel`：顶层节点，自上而下（组代表它的内容）。

## 3. 显示接口里的字段（`model/display.ts`）

- `LayerDisplayMeta.op`：`layer` / `begin` / `end` / `adjust` / `quickmask`；`quickmask` 是快速蒙版通道，显示为 Photoshop 的红色覆盖层（只有蒙版页）。`atop`：剪贴层，source-atop 混合（保留剪贴组的 alpha）。`overlay`：颜色叠加，在着色器里作用到图层像素（protocol §5.12）。`gradient`：渐变叠加，在 `overlay` 之前作用。`mask`：0 无蒙版，1 启用，2 停用。
- `FloatMove.inverse`：选中像素自由变换时的逆矩阵 `[a, b, c, d, e, f]`（此时 `dx`、`dy` 不用）。
- `ViewState.selectionInverse`：Select ▸ Transform Selection 时蚂蚁线经这个逆矩阵绘制。
- `ViewState.flip`：View ▸ Flip Horizontal（里程碑 368）。
- `setProofLut(lut, warn)`、`displaySpace`：CMYK 软校样（里程碑 378）。`lut` 是 Worker 的 `proof.lut` 转成的 `Float32Array`（`model/proofLut.ts` `lutFromWire`，每格点 RGBA，A = 色域外标志），`warn` 是 Gamut Warning。`setProof('cmyk')` 且有 LUT 时显示校样颜色；只有 `warn` 时只把色域外像素画灰。`displaySpace` 是这个文档画布的输出空间（GPU 可能是 `display-p3`，CPU 总是 `srgb`），LUT 按它生成。

**校样的数据流**（`actions/document/proof.ts`）：`App` 的 effect 在 Proof Setup、⌘Y、⇧⌘Y、文档列表变化时调 `syncProof`：需要 LUT 时按（配置文件路径、意图、BPC、模拟、显示空间、文档配置文件哈希）为每个文档取一次 `DocumentSession.proofLut`（`WeakMap` 缓存最后一个键，过期的回复被丢掉），再交给显示后端。配置文件列表（`proof.profiles`）在第一次需要时取一次，`workingCmyk` 是 Worker 选的 Working CMYK。GPU 后端把 LUT 写进存储缓冲、在显示 pass 里采样（[gpu.md](gpu.md) §3）；CPU 后端在校样开着时用 `composite.read` 不带 `to_srgb` 读文档值，载入瓦片时用 `proofPixels` 套 LUT（只开 Gamut Warning 时多读一次 `to_srgb` 的瓦片作为显示颜色），所以每帧没有额外开销，切换时整幅重读。`App` 还订阅当前文档配置文件的哈希（`useActiveProfileHash`，`useSyncExternalStore` 只在哈希变化时重渲染），Assign / Convert 改掉当前文档的配置文件后会重取 LUT；后台文档要等切到它或切换校样开关。

### 3.1 视图坐标（`model/viewXf.ts`）

`DocumentSession.view` 是 `{zoom, panX, panY, rotation, flip?}`，平移以设备像素计。文档点 p 到屏幕：`flat = pan + p·zoom·dpr`，`screen = C + R(rotation)·F·(flat − C)`，其中 C 是画布中心（宽高先取整，与显示着色器的整数画布尺寸一致），F 在翻转时是 `diag(−1, 1)`。`viewRotationMatrix` 给出这个变换的 canvas 矩阵（叠加层用 `applyViewRotation` 设到 2D 上下文上，蚂蚁线、参考线、变换控制柄、路径、裁剪框等都因此跟着翻转），`screenToDoc` / `rotateDelta` 是逆变换，指针、`panBy`、`zoomAt`、`setRotation` 都走这里，所以翻转后画笔、选区落在指针下。`viewAngle` 把笔尖角度换成屏幕角度（翻转时取负再减旋转）。

**View ▸ Flip Horizontal**（`actions.flipView`）只改视图，不进历史、不改文档，与 Photoshop 相同；没有默认快捷键（Photoshop 也没有）。切换时 `rotation` 取负：`F·R(θ) = R(−θ)·F`，所以切换的效果总是屏幕上以画布中心为轴的镜像，旋转后的视图也一样；之后 Rotate View 工具按屏幕方向转。水平标尺跟着镜像（数字从右往左增大，`ui/overlays/rulers.tsx`），垂直标尺不变；标尺仍不随旋转变化（以前就如此）。导航器的缩略图不翻转。平移取整与显示取样见 [gpu.md](gpu.md) §7.1。

## 4. 应用状态（`state/store.ts` `AppState`）

M403 起 `AppState` 的字段按用途分在 `state/slices/` 的八个文件里。每个文件导出一个 `XxxState` 接口和它的初值 `XXX_DEFAULTS`，只属于这一片的类型和常量也放在同一个文件里。`state/store.ts` 用这八个接口拼出 `AppState`，把八份初值展开成 store 的初始状态，并转出调用点用到的类型和常量，所以 `store`、`useApp` 和所有 import 都没有改。`state/store.test.ts` 把初始状态和 `state/initialState.snapshot.json` 逐字段比较，改初值时要同时更新这份快照。

| 文件 | 切片 | 放什么 | 字段数 |
|---|---|---|---:|
| `state/slices/docs.ts` | `DocsState` | 打开的文档、当前文档、显示后端与 Worker 信息、HUD、恢复日志 | 8 |
| `state/slices/ui.ts` | `UiState` | 菜单、状态栏、提示、面板与标签、屏幕模式、工作区、工具栏、图层筛选、快捷键、首选项 | 18 |
| `state/slices/dialogs.ts` | `DialogsState` | 当前对话框 `dialog`、图层样式的页、拾色器，以及只给某个对话框用的参数 | 7 |
| `state/slices/tools.ts` | `ToolsState` | 当前工具、工具预设，以及选区、形状、渐变、油漆桶、吸管、移动、裁剪、文字等工具的设置 | 29 |
| `state/slices/paint.ts` | `PaintState` | 前景色和背景色，画笔、橡皮擦、混合器画笔、减淡加深、模糊锐化、修复与仿制图章的设置 | 24 |
| `state/slices/modal.ts` | `ModalState` | 还没提交的草稿：选区与路径草稿、变换、变形、操控变形、透视变形、模糊画廊、裁剪、文字编辑、参考线、标尺、取样点 | 33 |
| `state/slices/view.ts` | `ViewState` | 标尺、参考线、网格、额外内容、吸附、校样、像素网格、测量与计数 | 26 |
| `state/slices/presets.ts` | `PresetsState` | 画笔、形状、渐变、图案、文字样式、动作等预设，上一次滤镜，当前图层复合 | 13 |

模态编辑的草稿属于文档（M413），M418 起标尺测量线、颜色取样点、仿制源和文档自己的状态栏文字也属于文档，M419 起选中的参考线和选中的注释也是。`state/slices/modal.ts` 的 `DOC_UI_KEYS` 列出这些字段，分四组：

| 组 | 字段 | 加入的里程碑 |
|---|---|---|
| 模态编辑的草稿 | `transform`、`warp`、`puppet`、`perspWarp`、`caFill`、`removeDraft`、`iris`、`tiltShift`、`fieldBlur`、`crop`、`perspCrop`、`textEdit`、`draft`、`penSubpath`、`curvature`，以及跟着子路径走的 `activePath`、`pathAnchor`、`penDrag`、`pathPreview` | M413 |
| 文档上的测量与取样 | `ruler`、`samplers`、`cloneSource`、`cloneOffset`、`cloneXf`、`cloneSlot`、`cloneSlots` | M418 |
| 文档自己的状态栏文字 | `docStatus` | M418 |
| 文档上的选中项 | `guideSelected`（移动工具选中的参考线）、`noteSelected`（Notes 面板与画布上选中的注释的下标） | M419 |

拖动中的参考线 `guideDrag` 仍是全局的，它只在按住鼠标时存在。New Guide Layout 对话框的预览 `guidePreview` 是画布上真画出来的状态，M430 起和 `guideSelected` 一样带着文档 id（`{ doc, guides }`）：参考线覆盖层只用 `guidePreviewOf(doc)` 取属于当前文档的预览，移动工具也只在当前文档有预览时隐藏选中参考线的高亮。它不进条目，因为对话框开着时切换文档被拒绝，对话框关闭时预览清空；带上文档 id 之后，绕过 `switchDocument` 换了前台文档（例如打开文件）也不会把一个文档的预览画到另一个文档上。`selectMask` 也不进条目，因为 Select and Mask 开着时不能切换文档（§23.1）。

顶层的这些字段始终是活动文档的那一份，读写它们的代码和以前一样；其他文档的这些字段停在 `docUi` 里，键是文档 id，值是同样这些字段（`DocUiState`）。所有字段都是初值（空数组算作初值）的文档不占条目；`docStatus` 不参与这个判断，只有别的字段让条目留下时它才跟着留下。仿制源的五个字段里有三个（`cloneXf`、`cloneSlot`、`cloneSlots`）在 `PaintState` 里，所以 `DocUiState` 从 `ModalState` 和 `PaintState` 两片里取字段。

状态栏文字分两种来源，见 §23.2 末段：

| 来源 | 写法 | 切换文档时 |
|---|---|---|
| 文档的消息：模态编辑的提示（移除工具的 Enter 提示、透视变形的提示）、拒绝提示、仿制源的提示 | `notify('refusal', …)`、`hint(text)`，或在同一次 `store.set` 里同时写 `status` 和 `docStatus` | 还显示着时从状态栏去掉，连同它的提示框；旧文档有停放的模态编辑时停进条目，切回时恢复 |
| 应用的消息：`notify('info', …)`（Worker 重启、导出完成）、进度、只写 `status` 的其他消息，以及显式给 `'app'` 的拒绝（GPU 设备丢失、日志恢复失败） | `notify(kind, text, 'app')` 或只写 `status` | 原样留在状态栏上，和以前一样 |

`docStatus` 记的是活动文档最近一次写下的消息。`status` 后来被别的消息覆盖时两者不再相等，`ownedStatus(s)` 返回 `null`，这时状态栏上的是应用的消息，所以切换时不动它，也不停放旧文档的消息。

| 函数（`state/docUi.ts`） | 作用 |
|---|---|
| `switchDocUi(s, to, open, parked?)` | 切换时把顶层字段收进旧文档的条目（`docStatus` 换成 `parked`），再用新文档的条目（没有时用初值）填回顶层；状态栏上是旧文档的消息时清掉它和它的提示框，新文档的条目带着消息时显示它；去掉已关闭文档的条目 |
| `ownedStatus(s)` | 状态栏上正显示着的文档消息，没有时是 `null` |
| `keepDocUi(s, open)` | 不切换时只去掉已关闭文档的条目 |
| `patchDocUi(s, id, patch)` | 改指定文档的草稿：是活动文档就改顶层字段，否则改它的条目；异步提交返回时用，见 §23.2 |
| `renameDocUi(map, from, to)` | Worker 重启后文档换了会话 id，条目跟着换键 |

对话框 id 是 `state/slices/dialogs.ts` 里的常量数组 `DIALOG_IDS`，`DialogId` 由它推出。`ui/dialogs/registry.tsx` 的对话框表带 `satisfies Record<DialogId, ComponentType>`，少登记一个对话框时 `tsc` 报错。

下表只列含义不明显的字段：

| 字段 | 含义 |
|---|---|
| `brush.angle` / `roundness` / `spacing` | 笔尖角度（度）、圆度（0..1]、间距（笔尖大小的比例） |
| `tone` | Dodge / Burn 的 Range、Exposure，Sponge 的 Mode、Flow；大小和硬度用画笔的 |
| `focus` | Blur / Sharpen / Smudge 各自的 Strength（和 Photoshop 一样按工具分开记），以及 Smudge 的 Finger Painting |
| `bgEraser` | Background Eraser：Sampling、Limits、Tolerance（0..255）、Protect Foreground Color |
| `magicEraser` | 油漆桶的设置加 Anti-alias |
| `activePath` / `penSubpath` | Paths 面板选中的路径（显示在画布上）；钢笔工具正在画的开放子路径 |
| `colorSamples` | Color Range 对话框打开时在图像上点出的取样色 |
| `penDrag` | 正在放置、手柄还在拖的锚点（文档像素） |
| `pathPreview` / `pathAnchor` | 拖动编辑时活动路径的子路径；直接选择工具选中的锚点 |
| `cloneSource` / `cloneOffset` | 仿制图章 ⌥ 点击的源点；（Aligned）从绘制点回到源点的偏移，由设源后的第一笔确定；M418 起按文档保存 |
| `guideDrag` | 正在拖的参考线（移动已有参考线时 `from` 带原来的轴和 `index`）；参考线本身在文档快照里（见下文 `guidesOf`） |
| `patterns` | Edit ▸ Define Pattern 加入的图案（页面上的预设，同 Photoshop） |
| `showGrid` / `snapTo` / `gridSpacing` / `gridSubdivisions` | View ▸ Show ▸ Grid、View ▸ Snap To ▸ Guides / Grid / Layers / Document Bounds（`snapTo` 的四个布尔）：每 `gridSpacing` 个文档像素一条网格线，`gridSubdivisions` 个细分（Photoshop 的 Preferences ▸ Guides, Grid） |
| `samplers` | 颜色取样器的点（最多四个，文档像素），显示在 Info 面板；M418 起按文档保存 |
| `ruler` | 标尺工具的测量线（文档像素）；M418 起按文档保存 |
| `docStatus` | 活动文档最近一次写下的状态栏消息（M418），见上文的来源表 |
| `transform` | 自由变换：`selection` = 只变换选中的像素（protocol §5.5）；`outline` = Select ▸ Transform Selection（只动选区，不动像素）；`quad` = 角或边被当作任意四边形拖过（Skew / Distort / Perspective），`mode` 来自 Edit ▸ Transform 或 ⌘ 拖动 |
| `macros` / `macroSelection` / `macroRecording` / `macroPlaying` | 动作面板：组、当前选择、正在录制 / 播放的动作 |
| `spot` | 污点修复画笔的类型（`content_aware` / `texture` / `proximity`）与对所有图层取样，提交时作为 `stroke.apply` 的 `type` / `sample_all` |
| `remove` / `removeDraft` | 移除工具的选项（对所有图层取样、每笔后移除）；还没提交的笔画（每笔 `{size, dabs}`，文档像素）、是否正在画、版本号。正在画的那笔的 `dabs` 由 `actions/paint/remove.ts` 原地追加，版本号 +1 触发叠加层重画；提交成功后只删掉已提交的那几笔，提交期间新画的笔留下。`brush.size`、`spot`、`remove` 存进工具记忆（`dopame.toolbar.memory` 的 `options`），重载后恢复；`spot`、`remove` 也是工具设置键（工具预设、Reset Tool） |

## 5. 类型说明（`model/wire/`）

线上类型按主题放在 `model/wire/` 的六个文件里：图层与混合模式在 `layer.ts`，图层样式、描边与渐变在 `style.ts`，调整与滤镜参数在 `filter.ts`，文字在 `text.ts`，快照、历史、通道与路径在 `snapshot.ts`，动作在 `macro.ts`。`model/types.ts` 把它们全部转出，调用点照旧从 `model/types.ts` 引入。

- `LayerNode.mask.stored`：Worker 实际存了值的区域，区域外蒙版取 `default`（protocol §3）。`clipped`：剪贴到下一层（protocol §6 的剪贴蒙版一段）。`fill_layer`：kind 为 `fill` 时的填充规格（protocol §5.17）。`adjustment`：kind 为 `adjustment` 时线上的调整，扁平的 `{kind, ...params, lut?}`（protocol §5.7）。
- `LayerLocks`：Photoshop 的四把锁（protocol §5.14）。`ShapeSpecWire`：形状图层的几何，文档像素（protocol §5.13）。`FillLayerWire`、`LayerStyleSpec`：线上的填充层与图层样式（protocol §5.17、§5.12）。
- `PathAnchor`：`[x, y, in_x, in_y, out_x, out_y]`（protocol §5.16）。`ChannelInfo`：Alpha 通道，快速蒙版是带 `quick_mask` 的那个（protocol §5.15）。
- `StrokeStyle`：`finger` 涂抹的 Finger Painting 从 `color` 开始；`cloneId` 仿制 / 历史记录画笔取源像素的显示图层（默认是图层自己）；`toneRange` Dodge / Burn 的 0 阴影、1 中间调、2 高光；`cloneOffset` 绘制点 (x, y) 复制图层在 (x − dx, y − dy) 处的像素；`angle` / `roundness` 笔尖；`lockAlpha` 透明像素被锁，画笔保留每个像素的 alpha（protocol §5.14）。
- `Adjustment.points`：曲线的控制点（`lut` 由它算出）。
- `FilterPreview`：各滤镜的参数（protocol §5.11）。`hsMode` HSB/HSL 写入 R、G、B 的顺序；`variance` / `strength` Fibers（1..64）；`kernel` / `scale` / `offset` Custom 的 5×5 核（行优先）；`tileCount` / `maxOffset` Tiles 的块数（沿短边）与最大偏移（%）；`edge` Trace Contour 描哪一侧（`threshold` 是色阶）；`offsetX` / `offsetY` / `undefinedAreas` Offset；`windMethod` / `windFrom` Wind（8 px）或 Blast（24 px），从左或右；`amplitude` / `waveType` Wave，`ridges` / `zigStyle` ZigZag（`amount` 是它的 Amount）；`cell` Mosaic 的格子尺寸；`foreground` / `background` Clouds 在背景（0）和前景（1）之间；`mode` Polar Coordinates 的方向，`wavelength` Ripple 的波长（Size）；`height` Emboss；`distribution` / `monochromatic` Add Noise；`angle` / `distance` Motion Blur。`box` / `canvas` 由页面为预览填写：效果作用的框和画布尺寸（录制动作时去掉，播放时重算）。
- `MacroCommand`：动作里录下的一条命令及其设置，播放时调用同一个命令（`actions/automate/macros.ts`）。代码里叫 “Macro”，以免和 `actions/index.ts` 重名。`MacroSelection`：动作面板选中的组、组里的动作，或动作里的一步。
- `Guides`：水平参考线在文档 y，竖直参考线在文档 x；每个打开的文档一份，只在页面里（v1 不存盘、不恢复）。

## 6. 辅助模块

### 6.1 参考线与吸附（`actions/select/guides.ts`）

`guidesOf(doc)` 取文档快照里的参考线（M177 起参考线是 Worker 的文档状态：进历史、进日志、跟随画布操作、PSD 资源 1032 读写；之前存在页面的 `store.guides`，撤销裁剪 / 画布大小后参考线不会回到原位）。新建 / 移动 / 删除 / 清除各提交一步 `document.guides.set`，历史标签同 Photoshop（New Guide、Move Guide、Delete Guide、Clear Guides）；拖动中只改 `store.guideDrag`，松手才提交。`guideAt` 找 4 个屏幕像素以内的参考线（只在显示参考线时）。吸附距离 `SNAP_PX` = 8 个屏幕像素（同 Photoshop）。`targets(doc, axis, value)` 是一条轴上的吸附目标：参考线、画布边缘，显示网格时加上离 `value` 最近的网格线或细分线（`gridStep`：网格显示且吸附时最细的步长）。`snapValue` 把一个坐标拉到范围内最近的目标（View ▸ Snap 关闭时原样返回）；`snapShift` 返回把 `edges` 里最近的一个对齐到目标所需的位移（没有则 0）。

### 6.2 路径（`model/paths.ts`）

页面上的矢量路径运算（protocol §5.16）：钢笔工具的编辑，以及和 Worker 相同的展平（Stroke Path 和覆盖层用）。坐标取整到 0.01。

- `corner(x, y)`：手柄收在锚点上的角点；`smooth(x, y, hx, hy)`：出手柄在 (hx, hy)、入手柄与之对称的平滑点。
- `flatten`：每个子路径一条折线，闭合的回到起点。
- `hitHandle`：选中锚点的哪个手柄（未收在锚点上的）在容差内；`hitSubpath`：(x, y) 下的子路径（在轮廓上，或闭合时在内部）；`hitSegment`：经过容差内的线段（从锚点 `index` 到下一个）以及最近点的曲线参数 t——先采样，再在最佳样本附近把步长从 1/128 折半细化到 1e-5。
- `moveHandle`：拖一个手柄；除非 `independent`（⌥），平滑点的另一个手柄转到相反方向并保持自身长度。`deleteAnchor`：删锚点，没有锚点的子路径一起删。`insertAnchor`：在 t 处用 de Casteljau 拆分，插入平滑锚点，曲线形状不变。`convertAnchor`：不给手柄时把两个手柄都收回锚点（角点），否则变成出手柄在给定位置的平滑点。

### 6.3 透视变换（`model/geometry/projective.ts`）

Edit ▸ Transform ▸ Skew / Distort / Perspective 把自由变换框当作任意四边形。图层边界经单应矩阵映到四边形（protocol §5.5：`layer.transform` 带 9 个数，行优先）；平行四边形仍用仿射矩阵。

- `Quad`：角点顺序左上、右上、右下、左下。`Homography`：3×3，行优先。
- `homography(s, d)`：把 `s` 映到 `d` 的单应矩阵，8×8 带主元的高斯消元，`m8 = 1`；退化时返回 `null`。`invert3` 是精确逆，所以 `w > 0` 仍表示点在地平线前面。
- `toAffine(m)`：仿射单应矩阵对应的 canvas 风格仿射 `[a, b, c, d, e, f]`（`x' = a·x + c·y + e`）。
- `displayInverse(m)`：显示用的逆 `[a, b, c, d, e, f, g, h, sign]`，`x = (a·X + c·Y + e) / w`，`w = g·X + h·Y + 1`；`w · sign > 0` 时点在地平线前面。
- `dragQuad(q, handle, dx, dy, mode)`：从拖动开始时的四边形出发的一次手柄拖动，规则同 Photoshop（见 [commands.md](commands.md) 编辑一节）。Skew 时角点只沿它的边移动——沿水平边还是竖直边取决于拖动主要沿哪个方向；Perspective 的镜像角点：水平拖动时是共上 / 下边的那个，竖直拖动时是共左 / 右边的那个。

`actions/transform/transform.ts`：`transformHomography` 是自由变换的映射——有四边形时用它的单应矩阵（退化时 `null`），否则用各部分合成的仿射矩阵；`transformAffine` 在映射是仿射时（平行四边形或没有四边形）返回仿射矩阵。`outline` 模式下框的矩阵由显示每帧从 store 读取，不另外推给显示后端。

### 6.4 其他

- `model/gradient.ts`：渐变工具的类型与预设（protocol §5.2）。`gradientT(kind, qx, qy, dx, dy)` 是相对起点偏移 (qx, qy)、拖动向量 (dx, dy) 时的 t，公式与 Worker 的 `gradient.apply` 相同；`gradientSwatch` 生成 w×h 的 RGBA 色板，合在浅色棋盘格上，带 `kind` 时显示从中心拖出的样子（Linear、Reflected 从左边 / 中心）。
- `model/patterns.ts`：图案预设库（不属于文档）；`patternThumb` 平铺生成预览。
- `paint/removeHole.ts`：移除工具的洞，是 Worker `remove_hole`（native §6.71）的页面副本：每一步都用 `Math.fround` 按 float32 算（Worker 以 `-ffp-contract=off` 编译，没有融合乘加，所以逐步取整就能对上），闭合判定 `strokeCloses` 与外扩 `removeDilation` 同规则，从外接框边上的扫描线泛洪找围住的区域；`clipHole` 按 `(洞 × 选区 + 127) / 255` 乘选区。`native/tests/fixtures/remove-hole.json` 的九个用例记着 Worker 的框、面积和 FNV-1a，Worker 测试和页面测试都对它检查，所以两份实现只要有一边变了就会有一边失败。4K 文档上 300 px 的圈 2.6 ms、700 px 10 ms、绕整张图 1200 px 的圈 45 ms（bun）。叠加层（`ui/overlays/removeStrokes.tsx`）把洞画成一张图，整条路径（建洞 `removeHoleSteps` → 乘选区 `clipHoleSteps` → 按行带填图）是一个生成器，由 `platform/slices.ts` 每帧跑一片（见下）；同一时间只有一个重建在跑，跑完若笔画已经变了（版本号或选区代次）就接着按最新的笔画再建一次，笔画结束（`live` 为假）或选区变了时丢掉正在跑的旧重建、立即按最终笔画重建。没建好之前显示上一张洞图，并在上面补画外扩后的笔画。洞图按显示分辨率画：`holeStep(zoom, dpr)` 取不粗于屏幕的 2 的幂步长（1–16），每格取洞的平均值，绘制时开平滑；缩放改变步长时只重画图、不重建洞。M362 之前整条路径在一个任务里同步做（只靠“每 3 倍耗时一次”节流），4K 上一笔 400 点的波浪随笔画变长到 40–90 ms 一次、松手时 70–200 ms 一次，正是 O22 记下的移除工具长任务（不是 Worker 结果到达时）。
- `platform/slices.ts` `runSliced(steps, done, budgetMs = 6)`：页面线程上可分片的长计算。`steps` 是 `Generator<void, T>`，每做完约一小块工作 `yield` 一次；`runSliced` 在每个 `requestAnimationFrame` 回调里跑到预算用完，下一帧接着跑，完成后调 `done(value)`；`cancel()` 取消排着的帧回调并 `return()` 生成器，之后不会再调 `done`。同一个生成器用同文件的 `finish(steps)` 一口气跑完就是同步版本（`removeHole`、`clipHole` 就是这样），所以分片版与同步版逐字节相同（共用夹具测试）。`removeHoleSteps` 每约 64 Ki 像素的工作 `yield` 一次（画墙、泛洪、数面积三遍都算，`removeHole.test.ts` 在 4K 笔画上检查次数）。
- `ui/hooks/pointer.ts`：指针下的文档点，给跟随指针的面板（Info）订阅。
- `model/adjustments.ts`：调整在线上是扁平的 `{kind, ...params, lut?}`（protocol §5.7），页面上是 `{kind, params, lut}`；破坏性的 `adjust.apply` 和调整图层共用这些转换（`adjustArgs`、`adjustmentOf`）。LUT 相关见 [gpu.md](gpu.md) §5。
- `model/styles.ts`：`DEFAULT_STYLE` 是 Photoshop 各效果的默认值（protocol §5.12），没有样式的图层从它开始、全部关闭。
- `state/presets/macroStore.ts`：`replaying` 在播放时为真，被重放的命令不会再录制自己；`recordStep` 由每个可录制的命令在即将提交时调用。
- `ui/widgets/widgets.tsx` `NumberField`：所有数字输入的唯一实现（M177 之前有 Slider 数字框、PopSlider、NumberInput、NumberBox 和对话框里各自的 `digits()` / `props-input` 五类，解析、钳位、回车 / Esc / 方向键各写一套）。规则：
  - 值是数字，显示按 `step` 的小数位（`format` 可改），`unit` 写在框内（`%`、`°`、`‰` 紧贴，其余空一格）；
  - 输入支持单位后缀、逗号小数和四则运算（`model/numberExpr.ts` `evaluateNumber`，Photoshop 数字框的算术），超出范围钳位到最近的合法值（Photoshop 的 “Closest value inserted”）；
  - 回车 / Tab / 失焦提交，Esc 撤销本次输入（`live` 时把输入中已推送的值恢复成聚焦时的值），只有正在输入时 Esc 才不冒泡（否则 Esc 关闭对话框）；方向键 ±step、Shift ×10，每次都提交；
  - `live`：每次键入合法值就 `onChange`（对话框的实时预览 / 读数）；
  - 只有同时给了 `onCommit` 的字段才登记到 `Field` 的标签擦洗（只给 `onChange` 的调用方每次改值都提交一步历史，擦洗会刷出几十步）；
  - 点击聚焦时整段选中（`useSelectOnFocus` 吞掉聚焦后的第一次 mouseup，否则浏览器会把选区收成光标，键入变成追加）。
- `Slider`：Photoshop 式的细轨道 + 圆形滑块，`format` 给出数字时右侧带一个 `NumberField`（“40 px” 拆成数字 “40” 和单位 “px”，没有数字的格式不显示框）；`width` 是整个控件的宽，对话框和面板里由 CSS 拉伸到统一的列宽。`PopSlider` 是 `NumberField` + 弹出的 `Slider`。
- `ColorField`：色块 + 十六进制框的唯一实现（原来图层样式的实时版和属性面板的提交版各一份，十六进制解析写了四遍，现统一为 `model/color.ts` `parseHex`）；`live={false}` 时回车 / 失焦才提交。
- `ui/dialogs/frame.tsx` `DialogFrame({ id, title, buttons, children })`：所有对话框的唯一外框（原来 79 个对话框各写一套 backdrop / 标题 / 按钮列）。规则：
  - 标题栏可拖动；位置按对话框 id 存在 localStorage `dopame.dialogPlaces`，第一次水平居中，之后回到拖到的位置，始终限制在窗口内；
  - 宽度由内容决定（只有最小宽度）；正文里直接的说明文字（`.muted`、`p`、`.dialog-message`）不撑宽对话框，按控件宽度换行；
  - 按钮一列：OK（`buttons.ok`，可改名、可禁用）、Cancel（默认 `close`，`null` 表示没有）、`more` 里的其他按钮、Preview（`buttons.preview`）；`alert` 时按钮一行、`more` 在左（Save Changes）；`layout="own"` 时按钮由对话框自己画（Liquify、拾色器），键盘照样走外框；
  - Enter = OK（OK 禁用或光标在多行文本里时不触发）；Esc = 对话框自己的 Cancel（`useCancel` 栈，见 [commands.md](commands.md)）；Tab / ⇧Tab 在文本和数字框、复选、单选、下拉框之间循环；点对话框外面不关闭；带预览的对话框开着时画布仍可缩放、平移（§11.7）；
  - 按住 ⌥ 时 Cancel 变成 Reset，恢复打开时的值：值来自 `ui/hooks/sticky.ts` 的 `useSticky`（记住、OK 时写入 localStorage `dopame.dialog.<id>`，Cancel 不写）或 `useDialogValues`（只供 Reset，不记住）；读回时逐项按当前默认值校验，缺的、类型不符的、非 JSON 的（类型化数组）或超过 64 KB 的都回到默认值；
  - 叠在别的对话框上的（渐变编辑器、拾色器）带自己的 `id`，位置和值不与下面的对话框混用。Search 是命令面板，不用外框。
  - `Radios` 是一列单选（Photoshop 的 “Operation” 组）。
- `state/notify.ts` `notify(kind, text)`：`refusal`（刚才的操作被拒绝，例如“目标图层已隐藏”）和 `info`（导出完成、恢复了文档）在画布顶部显示约 3 秒的提示条（`ui/viewport/notice.tsx`，不接收点击，不挡回放；M430 起叠在对话框之上，`z-index` 110 高于对话框背板的 100，低于弹出菜单的 120，所以对话框开着时被拒绝的操作也看得见提示；M432 起对话框开着时提示条贴着最上面的对话框：下方放得下就放在对话框下方 8 px，否则放在上方，两边都放不下才放进对话框、标题栏下方 8 px，所以不会盖住对话框的标题；位置在提示出现或对话框换了时量一次，用 `position: fixed`；M443 起还观察对话框的 `style`、`class` 与尺寸，对话框还没定位、仍是 `visibility: hidden` 时提示条也隐藏，定位或尺寸变了就重新放。以前提示条在对话框定位之前量到的是它未定位的框，之后不再重量，所以 M441 截图里导出提示盖住了兼容对话框），文字同时写入状态栏；`status` 只写状态栏（进度、复制完成等）。动作回放照旧：被拒绝的命令不产生新步骤，回放就此停下。

## 7. 资源归属

每个资源只有一个所有者，由它负责释放。

| 资源 | 所有者 | 释放 |
|---|---|---|
| `GpuEngine`（设备、各程序的管线） | 启动流程（`ui/app/app.tsx` `boot`，唯一的组合根）：创建引擎，用 `setDisplayFactory`（`session/sessionEnv.ts`）注入 `DisplayFactory`，把调试参数（`platform/flags.ts` 的 `GpuDebugFlags`：`?probe`、`?prefix=0`、`?prefixverify`、`?pagedelay`，§22）在创建时交给引擎，并在拿到 Worker 握手里的内存大小后设页预算总额（`ui/app/gpuDevice.ts` `applyGpuBudget`：偏好 `gpuMemory` 或 `?budget`，gpu.md §2.1）；store 只存适配器名字符串 `gpuAdapter`。`session/`、`state/`、`actions/` 只依赖 `model/display.ts` 的 `DisplayBackend` 接口，不 import `render/`（`tools/check-layers.ts` 检查） | 页面生命周期 |
| 一个文档的 GPU 资源：两个 `PageAtlas`（图层、蒙版）、级别 uniform、LUT、各 uniform 缓冲、合成纹理、`FilterPass`、笔迹页与页表、选区纹理、meta 与印点缓冲、涂抹的 `accum` | `DocGpu`（`render/gpu/engine.ts`）和它持有的部件（gpu.md §1.1）；LUT 由 `AdjustLut`、meta 缓冲由 `CompositeProgram`、视图 uniform 由 `DisplayPass` 管；笔迹的缓冲由 `StrokePipeline`（`render/gpu/stroke.ts`）管，笔迹页、页表和 `accum` 由 `StrokePipeline` 持有的 `StrokeBuffer`（`render/gpu/strokeBuffer.ts`）管 | `destroy()` 幂等，全部释放（各部件的 `destroy()`，笔迹部分最后经 `StrokeBuffer.dispose()`；同时经 `Residency.dispose()` 调 `PageStreamer.dispose()`，之后不再发起页面加载，已排队的仍会兑现）。缓冲扩容时旧缓冲先进 `#retired` / `#retiredTextures`，提交后再销毁；读回用的暂存缓冲在 `mapRead`（`render/gpu/readback.ts`）的 `finally` 里销毁；每笔的临时纹理和 uniform 在提交后销毁 |
| CPU 显示的瓦片缓存、块画布与重试定时器 | `CpuDisplay`（`render/cpu/display.ts`）；块画布由它持有的 `ChunkPlane`（`render/cpu/chunkPlane.ts`）管，重试定时器由 `StrokePreview`（`render/cpu/strokes.ts`）管 | `destroy()`，依次调 `StrokePreview.destroy()` 和 `ChunkPlane.destroy()`；重试定时器同一时间只有一个，销毁时取消 |
| 显示后端 | `DocumentSession`：构造时经工厂创建 | `#reshape` 和 `replaceDisplay` 换新后端时在 `finally` 里销毁旧的；`close()` 销毁 |
| Worker 里的文档、会话的定时器 | `DocumentSession` | `close()`（见 §1.6）；工厂方法首次加载失败时也会 `close()` |
| 新会话在交给 store 之前的第一批编辑（拉直裁剪的副本、编辑内容的子文档） | `actions/core/view.ts` `adoptWhenReady` | 编辑抛错时 `close()` 会话再抛出，成功后才 `adopt`；`DocumentSession.duplicate` 先等源文档 `idle()` |
| 跟着文档走的缓存（磁性套索的边缘图、生成图像资源的定时器） | `DocumentSession.own(release)` 登记 | 会话 `close()` 时执行（会话自己的 `Disposer`）；数据组变量按会话对象放在 `WeakMap` 里 |
| 批处理类命令的临时 Worker 文档（联系表、载入堆栈、数据组、LUT、图层复合、图像处理器） | `session/tempDoc.ts` `TempDoc` | 只能由 `TempDoc.duplicate`（先等源 `idle()`）或 `TempDoc.openFile`（上传后立即释放上传）得到；`TempDoc.use` 在 `finally` 里 `close()`（幂等） |
| 写文件的流 | `platform/fileAccess.ts` `writeFile` | 成功时 `close()`，任何错误先 `abort()` 再抛出；资产写盘走 `session/assets.ts` `saveAsset` / `writeAsset` |
| 解码出来的 `ImageBitmap` | 用它的代码 | Save for Web：被新结果替换或对话框关闭时 `close()`（effect 清理），过时请求的结果到达即 `close()`；替换内容：`finally` 里 `close()` |
| 已关闭文档在 store 里的状态 | `actions/document/documents.ts` `closeDocument` | 关闭会话，删掉它的参考线；若它是当前文档，再清掉 `transform`、`crop`、`textEdit`、`draft`、`activePath`、`penSubpath`、`pathAnchor` |
| 渲染循环 | `ui/viewport/renderLoop.ts` 的 `useRenderLoop`（`ui/viewport/viewport.tsx` 调用） | 同一时间最多一个 `requestAnimationFrame` 和一个 100 ms 的蚂蚁线定时器；卸载时取消两者、移除 resize 监听和 500 ms 的尺寸轮询，并在当前视口端口仍是自己的时，换上一个保留最后尺寸、`invalidate` 为空的端口（§25.2） |
| 画布上的指针手势 | `Viewport` 的指针 effect | `pointermove` / `pointerup` / `pointercancel` 挂在 `window` 上，`pointercancel` 与 `pointerup` 同样结束手势；卸载时全部移除 |
| 面板里的拖动（滑块、曲线、色板、图层拖放、标尺拖参考线） | `ui/widgets/drag.ts` `dragSession` | 在 `window` 上监听 `pointermove` / `pointerup` / `pointercancel`，抬起或取消时结束；返回的函数供组件卸载时调用 |
| 分片计算（移除工具叠加层的洞图重建） | `ui/overlays/removeStrokes.tsx` 的 `job` ref，经 `platform/slices.ts` `runSliced` | 同一时间最多一个；笔画结束或不在画时步长变了（丢掉旧重建）、选区变了、草稿清空、组件卸载时 `cancel()`（取消排着的帧回调并结束生成器） |
| 一组释放动作 | `platform/dispose.ts` `Disposer` | `dispose()` 按登记的逆序执行，每个释放动作的异常记日志后继续；已释放后再 `defer` 的动作立即执行 |
| `editor-worker` 子进程 | 后端 `WorkerSupervisor`（`apps/editor-backend/core/supervisor.ts`） | 见下 |

`WorkerSupervisor`：

- `ensure()` 同一时间只有一个启动在进行；每分钟最多重启 3 次，超过后状态为 `crashed`，不再拉起。
- 握手失败时 `#abandon`：杀掉子进程、清空 `#child`、拒绝所有挂起的请求，再抛出（不留下孤儿进程，也不会因此再拉起第二个）。
- 请求按 FIFO 与回复配对（Worker 按顺序回帧）；没有对应请求的帧丢弃并记日志；帧解码出错时杀掉 Worker。
- 子进程退出时拒绝所有挂起的请求；`stdin` 的 `error`（Worker 正在退出时的 EPIPE）只记日志，不让后端崩溃。
- `stop()`：关闭 `stdin`，1 s 后 SIGTERM，2.5 s 后 SIGKILL，Worker 退出时 resolve。`server.ts` 在 SIGTERM 和 SIGINT 时等它，最多 3 s。

## 8. 与平台缺口相关的做法

- **`crypto.subtle` 缺失（平台缺口 G12）**：`session/assets.ts` 上传时检测到没有它就打印一行日志，分块不带校验和发送；Worker 仍对整个文件做 SHA-256。
- **`localStorage`（动作面板）**：动作组存在页面的 `localStorage` 里，是页面上第一个持久化的设置（`state/presets/macroStore.ts` `loadMacros`、`update`）。读的时候存储抛异常或内容读不懂，就退回默认组；写失败时不持久化，本次会话里仍然可用。
- **运行时的 2D canvas 保留绘制命令**，直到有一次覆盖全部命令的绘制：`render/cpu/display.ts` 整张重画时以整张 `clearRect` 开始，透明棋盘格每个框一次 `drawImage`（而不是每格一次；里程碑 380 以前是一次图案填充，见下）。
- **CPU 显示只画变了的部分**（里程碑 371）。Dopame OS 的合成器（acdes）只重新光栅损坏区；以前 `CpuDisplay.frame()` 每帧整张清空重画，光标动一下整块画布区域都是损坏区。现在 `frame()` 分三种情况：
  - **整张重画**：视图键（画布宽高、缩放、平移、旋转、翻转、DPR）、棋盘格或背景变了；这块画布上一次是别的文档的显示画的（模块里的 `WeakMap` 记每张画布最后由谁画，切换文档标签时生效）；自上次整张以来已经有 `MAX_PARTIAL`（120）次局部重画、或局部重画的面积合计超过画布的 `PARTIAL_SHARE`（1/4）（运行时保留命令，局部重画不会丢掉旧命令；O25 的宿主替身每帧把整张画布的命令都光栅一遍，叠起来的局部重画就是重复光栅的面积，隔一段整张一次让命令表回到一帧的量）；或者损坏矩形合起来超过画布面积的一半。
  - **局部重画**：损坏记在文档坐标里（`#damage`）：瓦片到达（该瓦片的矩形，任何级别）、实时笔迹新增的点（新点的外接框加半径）、改色（整笔）、笔迹覆盖层被撤掉（刷新到了或超时，整笔的外接框）、`endStroke` 时还没画的点。每帧换算成设备像素框（`damage.ts` 的 `boxOf`，经视图旋转取四角外接框，四周加 2 px），`mergeBoxes` 合并相交或合并后不更大的框，多于 8 个就合成一个。每个框：裁剪到框，画背景、棋盘格（只画框与文档的交）、与框相交的瓦片、与框相交的笔迹点。
  - **不画**：没有损坏、视图没变。以前有选区时渲染循环每 100 ms 唤醒一次（给 GPU 的蚂蚁线动画），CPU 显示每次都整张重画，现在这种帧什么都不画。
  - 每帧仍然遍历可见瓦片：标记使用（LRU 淘汰只看可见范围，与画没画无关）、请求缺的和过期的瓦片。
  - **光标、蚂蚁线、直线参考线**画在 `viewport.tsx` 里叠在主画布上的第二张画布 `viewport-marks`（`pointer-events: none`，GPU 显示时宽高为 0，不用）。`CpuMarks.key`（`render/cpu/marks.ts`）把视图键、选区版本与偏移 / 变换、光标位置与半径、参考线拼成一个键，键变了才重画这张画布。画布只有标记的外接框那么大（`CpuMarks` 的 `#box`：蚂蚁线图经选区变换和视图旋转后的四角、光标圆、参考线两端，加 2·dpr + 2 px，裁到主画布），用行内样式 `left` / `top` / `width` / `height` 放到位置上，绘制时平移 −框原点：运行时把每张 canvas 当作一个自己的图层合成（blitz `draw_canvas_picture`），整个视口大的透明画布每帧也要合成一层；只有光标时这张画布约 (2r + 8·dpr)²。什么标记都没有时宽高为 0。`DisplayBackend.attach(canvas, overlay?)` 多了这个参数；没给第二张画布时退回画在主画布上，标记一变就整张重画。
  - **锐利取样的预放大画布**（gpu.md §7.1）以前在小画布上 `drawImage` 最近邻放大，是矢量画布，画到主画布时运行时当作图片来源并为它开裁剪层；里程碑 371 改成 `upscale.ts` 按 k 倍复制像素后 `putImageData`，是位图来源（O25，工作区 `docs/os/o25-cpu-canvas-path.md` §9）。
  - **瓦片平面**（里程碑 373，gpu.md §7.1）：瓦片像素留在 JS 的 `ImageData` 里，不再每块一张画布；可见瓦片用 `putImageData` 拼进几张 1024 像素、固定在网格上的块画布（只写变了的格，平移时只写新露出的块），主画布每帧把这几块按视图变换各 `drawImage` 一次。块画布只被 `putImageData` 写过，是纯位图（O26 的运行时上原地写）；每帧都被画到主画布（借出），所以瓦片到达后的第一次写入在 GPU 运行时上要先复制那一块（1024² 约 4 MB）。旋转视图不再有 256 像素一格的细缝；局部重画也画整块（被裁剪框限住）。
  - **CPU 光栅运行时上每帧的绘制量**（里程碑 380，工作区 `docs/os/o29-cpu-raster-pan.md` §8）：vello_cpu 把 `clip()` 和带源矩形的 `drawImage` 变成裁剪层，层里不做遮挡剔除，以前每帧的背景、棋盘格、照片三层都光栅、都合成。现在：
    - 块画布从网格格点开始，只向右、向下带 4 像素的 `APRON`（`plane.ts` 的 `chunkAt`：`cw` = 格宽 + 4）；在文档右 / 下边，这 4 像素是边上那列 / 行像素的重复（`upscale.ts` 的 `extend`，`ChunkPlane` 的 `#edged`），所以每块都是一次不带源矩形的整张 `drawImage(canvas, x, y, w, h)`。
    - 不旋转、不翻转且平移是整设备像素时（`alignPan` 保证）不开文档区域的 `clip()`：文档占的设备像素按 GPU 着色器的判定取（像素中心落在文档里，`damage.ts` 的 `centres`），先画棋盘格（只画不全不透明的瓦片的设备框，合并后最多 8 个；瓦片到达时扫一遍 alpha 记 `opaque`，降级显示的父级瓦片用父级的标志，还没有内容的格也画棋盘格），再画块和笔迹，最后把背景画成文档四周最多 4 条整像素矩形（`boxMinus`），顺带切掉文档边外的重复像素。不透明照片满屏时一帧是 `clearRect` + 块数次 `drawImage` + 0–4 次背景 `fillRect`，没有层。
    - 块里有不全不透明的瓦片时，这一块单独裁剪到整像素的接缝框（`ChunkPlane` 的 `#seams`：两边都取 `ceil`，前一块的 4 像素重叠盖住接缝像素，后一块从接缝像素开始），不然重叠区里的半透明像素会叠两次（里程碑 373 记下的缝，实际宽 4 个纹素，透明文档上是一条明显的线）。整像素矩形裁剪在 O29 的运行时（C）上不开层；只有透明内容的块付这个代价。
    - 局部重画（整像素框裁剪，O29 C 不开层）只画与框相交的块。旋转或翻转的视图仍按以前的做法（背景整块、文档区域裁剪），块也画整张，棋盘格在裁剪内按设备坐标画（见下）。
    - **棋盘格不再用图案填充**：两个运行时上 `createPattern` 都不可用——O29 的 CPU 宿主替身上用矢量命令画过的画布做图案源时填出不透明黑色（`putImageData` 写的源正常），GPU 运行时（acdev-o22）上 `?cpu` 时连 `putImageData` 写的源也是黑色（里程碑 380 实测）；所以 main 的 CPU 显示透明处没有棋盘格（替身上露出背景，acdev-o22 上未测 main）。现在是一张与主画布一样大的棋盘格位图（`putImageData` 一次，画布尺寸、格子大小或颜色变了才重写，所有文档共用一张，`render/cpu/checker.ts` 模块里的 `checkerTile`），每个棋盘格框 `drawImage` 同一个框（源矩形 = 目标矩形，整像素，1:1），格子的原点与 GPU 着色器相同（设备像素 0,0）。这是带源矩形的 `drawImage`：在没有 O29 A 的运行时上每个框开一个裁剪层，只有画面里有不全不透明的瓦片时才有。旋转视图里在文档裁剪内按设备坐标画，格子不随视图转（与 GPU 相同；以前随视图转）。
  - `?perf`：`cpu:frame` 是每帧 `frame()` 的时间，`cpu:painted` 是画了的帧里重画面积占画布的比例。
- **画布叠加层只在输入变化时重画**（里程碑 373）：`ui/overlays/*` 的 `transform-overlay` 画布在 `useEffect`（不带依赖）里清空重画，`Viewport` 每次重新渲染都会跑一遍；指针移动时 `Viewport` 为状态栏坐标 `setDocPoint`，于是悬停的每一帧参考线、路径两张视口大小的画布各被清空一次、参考线画布再 `stroke` 一次（空路径），运行时每帧要重新合成这两层。现在这些叠加层由 `ui/viewport/canvasOverlays.tsx` 的 `CanvasOverlays`（`memo`，没有属性）挂载，只有它们自己订阅的东西变了才重新渲染：`useDoc()`（文档版本；视图的缩放、平移、旋转和视口尺寸变化都经 `doc.changed()`）和各自的 `useApp` 选择器。叠加层不读未订阅的 `store.state`（`ui/overlays/` 里只有事件处理函数读它），所以不靠父组件顺带重画。
- **移除工具的洞图复用一张画布**（里程碑 373，O26 编辑器建议 1）：`ui/overlays/removeStrokes.tsx` 以前每次预览 `document.createElement('canvas')` 新建一张、按行带 `putImageData`。现在每个叠加层实例一张（`surface` ref），像素先在 JS 里按行带算完（仍每带让出一次），算完时与这张画布上次的像素逐带比较，只 `putImageData` 变了的行带；尺寸变了才改宽高（清空，全部非空的带重写）。写入都在算完的同一个任务里，叠加层不会画到写了一半的图。这张画布只被 `putImageData` 写，不叠矢量；每次预览后被 `drawImage` 到叠加层一次（借出），下一次写入时 O26 的运行时复制一次（洞图很小）。
- **运行时不画原生复选框的勾**：`ui/dialogs/layer/layerStyle.tsx` 用应用自己画的复选框。

## 9. 协议说明

页面依赖的协议约定（读取的 `step` / `channel`、快速蒙版通道 `"Q"`、回执的 channel 字段、`layer.transform` 的 6 / 9 个数、拖动中用 `amend` 重发、剪贴组与调整图层的合成规则、锁定的继承等）已移入 [protocol.md](protocol.md) §10。

## 10. 界面样式：设计令牌（`styles/app.css` `:root`）

**规则：控件只用令牌，不写原始颜色或像素常量。** 颜色、间距、控件高度和圆角都来自 `:root`；`tools/check-tokens.ts`（`bun run check:tokens`）拒绝令牌块（`:root` 和 §11 的主题、字号块）之外的十六进制、`rgb()` / `hsl()` 和 `white` / `black`，并对每套主题（`:root` 叠上该主题块）检查文字令牌对各背景的 WCAG 对比度（`--text` / `--text-strong` / `--icon` ≥ 4.0，`--text-soft` / `--text-dim` ≥ 2.5，`--text-faint` ≥ 2.0，`--text-on-accent` 对 `--accent` ≥ 4.0）。画布叠加层（`ui/overlays/`）和画在 `<canvas>` 上的图（直方图、曲线、导航器）的颜色仍是 TSX 里的具名常量。

下表的值是默认主题 Pro Dark（`:root`）；另外三套主题的值见 §11.1。

| 令牌 | 值 | 用途 |
|---|---|---|
| `--chrome` | `#2b2b2b` | 应用底色 |
| `--well` | `#1f1f1f` | 下沉区域：菜单栏、直方图 / 预览底、液化画布区 |
| `--canvas` | `#282828` | 画布周围 |
| `--tab-strip` | `#2a2a2a` | 文档标签条、面板标签条、浮动面板标题 |
| `--panel` | `#323232` | 面板、选项栏、工具栏、状态栏 |
| `--surface` / `--surface-border` | `#2f2f2f` / `#4a4a4a` | 对话框、菜单、弹出层及其边框 |
| `--border` | `#1d1d1d` | 区域之间的暗分隔、色块与缩览图的暗边 |
| `--separator` | `#444444` | 浅分隔线（菜单分隔、对话框标题 / 按钮区、面板内分组） |
| `--row-divider` | `#262626` | 列表行之间（图层、通道、动作、快捷键） |
| `--field` / `--field-border` | `#222222` / `#4a4a4a` | 输入框、下拉框、内嵌列表及其边框 |
| `--control` / `--control-border` | `#3d3d3d` / `#555555` | 按钮底与边框；色块、缩览图的外框 |
| `--edge` / `--edge-strong` | `#6a6a6a` / `#8a8a8a` | 复选框、单选、色块等指示器的边框（弱 / 强） |
| `--row-hover` | `#3a3a3a` | 列表行、菜单标题悬停 |
| `--hover` | `#454545` | 按钮、图标按钮悬停 |
| `--pressed` | `#555555` | 按下 / 开启的工具和图标按钮 |
| `--row-selected` | `#4b4b4b` | 选中的列表行（图层、通道、样式页） |
| `--text-strong` / `--text` / `--icon` | `#f0f0f0` / `#d6d6d6` / `#c8c8c8` | 标题与值 / 正文 / 图标 |
| `--text-soft` / `--text-dim` / `--text-faint` | `#b8b8b8` / `#9b9b9b` / `#707070` | 说明文字 / 次要文字与单位 / 禁用 |
| `--text-on-accent` | `#ffffff` | 强调色上的文字与标记 |
| `--accent` / `--accent-fill` / `--accent-soft` / `--accent-text` | `#2d7be5` / `#5b8fd6` / `#24456e` / `#8ab4ff` | 主按钮与选中 / 滑轨填充 / 弱选中底 / 深色底上的强调文字 |
| `--danger` / `--warning` | `#e5383b` / `#e0a030` | 错误、录制、禁用蒙版的叉 / 警告 |
| `--paper` / `--paper-shade` / `--ink-mid` / `--ink-soft` / `--ink` | `#fff` / `#ccc` / `#888` / `#555` / `#000` | 代表图像内容的纯色：预览纸面、棋盘格、色阶三角、图像上的标记 |
| `--shadow` / `--shadow-strong` | 黑 50% / 60% | 弹出层、对话框阴影，滚动边缘的阴影 |
| `--tint-hover` / `--tint` / `--tint-strong` | 白 6% / 10% / 20% | 叠在任意底色上的悬停 / 选中提亮 |
| `--s1`…`--s7` | 2 / 4 / 6 / 8 / 12 / 16 / 24 px | 间距（`gap`、`padding`、`margin`）；面板内边距 `--s4`，对话框内边距 `--s6` |
| `--control-h` / `--row-h` | 22 / 24 px | 控件高度 / 文字列表行高度 |
| `--r-sm` / `--r` / `--r-lg` | 2 / 4 / 8 px | 圆角：小标记 / 控件、菜单、弹出层 / 卡片 |
| `--font-xs` … `--font-2xl` | 10 / 11 / 12 / 13 / 14 / 15 / 16 px | 字号（Small 档；`--font` 是正文）。8、9 px 的小标记和 18 px 以上的标题不随界面字号变 |

例外：1 px 的细线和间隙、`50%` 圆形、图标与色块的固有尺寸、按其他控件宽度算出的对齐缩进（如 `126px`）和居中用的负外边距是几何量，不算间距。新增颜色先找语义相同的令牌；确实没有时在 `:root` 加一个有语义名的令牌并补进上表，不要加只表示某个灰度的名字。

**标签列：** `.rows` 和 `.dialog-body.adjust` 是两列网格，标签列 `minmax(min-content, var(--label-cap))`：按本组最长标签定宽，最多 `--label-cap`（160 px），留出控件的位置。所有 `.field-label`（对话框、面板、选项栏）单行、不收缩、最宽 `--label-cap`，放不下时以省略号结尾；`Field` 和 `PopSlider` 用 `useTruncated`（`ui/widgets/widgets.tsx`）检测截断，截断时加 `.clipped`（只有它带 `text-overflow: ellipsis`）并把完整标签放进 `title`（可擦洗的标签在下一行接着擦洗提示）。省略号不直接写在 `.field-label` 上：运行时把宽度取整，带小数宽度的短标签（“Fill:”、“∠”）会被误画成 “F…”；`.clipped` 切换时标签文字换一个带 key 的 `<span>`，因为运行时不会因 `text-overflow` 变化重排已有的文字。

**菜单不出窗口：** 菜单栏的菜单和子菜单、右键菜单（`PopupMenu`）和下拉列表都用 `ui/widgets/popover.tsx` 的 `placePopup` 定位（`position: fixed`，放不下就翻转并贴边，留 4 px 边距）。菜单栏的菜单留在菜单栏下方（`keepAnchor`），最高为标题下方到窗口底的空间；子菜单向右展开，放不下翻到左边，向上平移到窗口内；其余弹出层最高为窗口高减边距。超出时在内部滚动，`useScrollCues` 在还能向上 / 向下滚动的一端显示 `.scroll-cue`：一条从 `--surface` 渐隐的带和一个小箭头（运行时的 `position: sticky` 不生效，所以箭头是按 `scrollTop` 摆放的绝对定位元素）。

## 11. 界面主题、字号、临时工具、选项栏溢出、键盘、对话框下的画布导航（M372、M376）

### 11.1 四档界面亮度

Photoshop 的 Interface ▸ Color Theme 四档（photocraft 研究 01 §P2-2）。`platform/prefs.ts` 的 `THEMES` 列出 `proDark`（默认，即原来的一套深灰）、`medium`、`lightGray`、`light`；首选项 `theme` 存在 `dopame.prefs`。`applyAppearance` 给 `<html>` 设 `data-theme`（默认主题不设属性），`styles/app.css` 里每套非默认主题一个 `:root[data-theme='…']` 块，只覆盖颜色令牌（浅色两套另外把 `--tint*` 换成黑色叠加、阴影变淡、`color-scheme: light`）。控件只用令牌，所以换主题只是改一个属性；所有主题都要过 `check-tokens` 的对比度（4 套 × 44 对，全部通过）。

| 令牌 | Pro Dark | Medium Gray | Light Gray | Light |
|---|---|---|---|---|
| `--panel` | `#323232` | `#535353` | `#b8b8b8` | `#f0f0f0` |
| `--chrome` / `--tab-strip` | `#2b2b2b` / `#2a2a2a` | `#464646` / `#424242` | `#a9a9a9` / `#a4a4a4` | `#e3e3e3` / `#e0e0e0` |
| `--field` | `#222222` | `#454545` | `#d4d4d4` | `#ffffff` |
| `--row-selected` | `#4b4b4b` | `#696969` | `#9e9e9e` | `#cfcfcf` |
| `--text` / `--text-dim` / `--text-faint` | `#d6d6d6` / `#9b9b9b` / `#707070` | `#ebebeb` / `#c0c0c0` / `#9c9c9c` | `#141414` / `#3e3e3e` / `#5a5a5a` | `#1e1e1e` / `#555555` / `#767676` |
| `--canvas`（画布周围的 Default 底色） | `#282828` | `#282828` | `#9a9a9a` | `#d6d6d6` |

来源：四个面板色和 Medium Gray 的画布底色 `#282828` 取自研究 01（PhotoCraft 对 PS 2026 的实测）；其余令牌（字段、选中行、文字层级、浅色主题的画布底色）是按同样的明暗关系推出来的，没有对照 PS 实测，只保证对比度。

- **画布底色**：首选项里的 pasteboard 为 Default 时 `pasteboardOf` 取当前主题的底色（PS 同样），选了 Black / Dark Gray / Custom 等则不随主题变。
- **标尺**：标尺是 `<canvas>`，颜色来自 `THEMES[].ruler`（`rulerColors`），主题变了按新颜色重画一次。两条刻度画布只在需要时重画（里程碑 364 起，光标位置是另一个 1 px 元素）：`ui/overlays/rulerRedraw.ts` 的 `rulerKeys` 把视口宽 / 高、缩放、平移、dpr、水平翻转和主题拼成每条标尺的键，`rulerStale` 在键变了**或画布元素换了**时为真，画完记下 `{ canvas, key }`。没有文档时 `Rulers` 不渲染画布，新文档会挂上两张新画布（HTML 默认 300 × 150、什么都没画）；里程碑 379 之前只比较键（外加“画布宽为 0”，而新画布宽是 300），关掉全部文档再新建同样大小的文档时视图键不变，两条标尺一直是空的，直到视图变化。切换文档标签不换画布，视图不同时键不同，相同时画布上已是同样的刻度。
- **快捷键**：⇧F1 变暗、⇧F2 变亮（`actions/core/appearance.ts` `stepInterfaceTheme`），两端不循环。
- **首选项**：Edit ▸ Preferences ▸ Interface 的四个色块点下立即换主题（不等 OK），Cancel 换回；画布底色和标尺在 OK 后才跟上，因为它们读的是 store 里的首选项。

### 11.2 界面字号

`uiFont`：`small`（默认）/ `medium` / `large`，`data-ui-font` 属性上的 `:root[data-ui-font='…']` 块把 `--font-xs` … `--font-2xl` 各加 1 / 2 px（正文 12 → 13 → 14 px）。CSS 里 10–16 px 的字号都改成了这些令牌，`body` 的字号是 `var(--font)`。控件高度（`--control-h` 22 px）不变，Large 的 14 px 正文仍放得下；随字号变宽的只有文字，定宽的控件（下拉框、数字框）不变，`PopSlider` 的数值框宽度改为 `3.2em`，跟着字号变。画布、画布上的叠加层和标尺不受影响。PS 的 UI Font Size 要重启才生效，这里立即生效。

### 11.3 临时工具（spring-loaded tools）

`ui/viewport/gestures/spring.ts` 的 `SpringTools`（单元测试 `spring.test.ts`）：

- `press(code, current, next, event)`：`shortcut` 里按工具字母选中工具之前调用，记下按下前的工具和按键时刻；按住同一个键的重复 keydown 被 `shortcut` 过滤掉，`event.repeat` 的也被这里忽略。按住一个键时再按另一个工具键，仍记最初的工具。同一个键没有 keyup 就又来了 keydown（丢了 keyup），旧的按住作废，按轻按处理。
- `release(code, event)`：`App` 的 `keyup`。按住时长 = keyup 与 keydown 的 `event.timeStamp` 之差（事件发生的时刻，不是页面处理的时刻；M377 起。O28 在 TCG 虚拟机里一帧超过 300 ms，按处理时刻算会把轻按当成按住，见 `../docs/os/o28-guest-verification.md` 未决问题 1）；`timeStamp` 缺失或为 0 时退回 `performance.now()`。按住 ≥ `SPRING_MS`（300 ms）或按住期间画布上开始过手势（`gestureStart`），就回到原来的工具；否则什么也不做（轻按是永久切换）。
- `gestureStart` / `gestureEnd`：视口的 pointerdown / pointerup。松键时如果还在拖，回退推迟到 `gestureEnd`，拖动中途不换工具。
- `reset`：窗口 `blur`，丢掉按住的键（不回退），免得漏掉的 keyup 让下一次按键回到很早以前的工具。

回退用 `actions.setTool`，不改工具组记忆以外的东西（临时工具所在组记住临时工具，同 PS）。空格抓手仍是 `viewport.tsx` 的 `spaceDown`（只覆盖手势，不改 `tool`），⌘ / ⌃ 组合、输入框和对话框里的按键都不经过这里。

### 11.4 选项栏溢出（M376 起是 » 菜单）

选项栏是一行，不滚动（`overflow-x: hidden`）。外层 `OverflowStrip`（`ui/options/overflow.tsx`）在 `OptionsBody` 或当前工具的选项组件（§25.1）每次渲染后（`onLayout`）、下一帧和 `ResizeObserver` 回调时量一次：`scrollWidth > clientWidth` 时，第一个右边缘伸进行末 » 按钮（24 px）下面的顶层控件及其后的所有控件（`overflowCut`，`ui/options/overflowCut.ts`）加上 `data-overflow`，在栏里 `visibility: hidden`（不改布局，量出来的位置不变；看不见的控件也不在 Tab 顺序里）。» 的 `aria-label` 写出藏了几个。

点 »（或 Tab 到它按 Enter / 空格）弹出一个 `Popover`，里面是**同一个 `OptionsBody` 的第二份渲染**：两份都读同一个 store，在弹出层里改值，栏里同时变；弹出层的 `onLayout` 把栏里看得见的那些顶层控件标成 `data-overflow-shown`（`display: none`），剩下的就是被藏起来的那几个，按行折返（最宽 560 px，分隔线和 `.grow` 不显示）。键盘打开时焦点进第一个控件；Esc 或点外面关闭，焦点在弹出层里时回到 »。弹出层里再开下拉列表、画笔选取器等照常叠在上面（`Popover` 的关闭栈）。换工具、改窗口宽度时重新量，放得下时 » 和弹出层一起消失。

为什么不再滚动：M372 的 « » 是滚动提示，滚到哪里、哪些看得见随时在变；和 “尾部的控件收进 »” 放在一起，被收进去的控件又会被滚进来，两套模型互相打架。PS 的选项栏不滚动（放不下就截掉），研究 01 §P2-7 要的是标签页和工具栏的同一条规则（尾部放不下的收进行末 »），所以去掉了 «、竖向滚轮横滚和 “Tab 到看不见的控件时滚进来”。

已知限制：标记是直接写在 React 管理的顶层元素上的属性，React 不会清掉它，但工具选项组件里的子组件如果整个换掉了自己的顶层元素，要等那个工具选项组件或 `OptionsBody` 下一次渲染才重新标。运行时对 `display: none` 子树里的元素 `getBoundingClientRect` 返回的不是 0（实测是一个看似可见的位置），所以找焦点只看顶层元素上的标记。

### 11.5 键盘可达

- `Check`：`role="checkbox"`、`aria-checked`、`tabIndex`（禁用时 -1），空格切换。
- `Radios`：`role="radiogroup"` / `role="radio"`，选中项 `tabIndex=0`、其余 -1（roving），↑↓←→ 换选中项并把焦点跟过去。
- `Dropdown`（M376）：按钮是 `role="combobox"`、`tabIndex=0`、`aria-haspopup="listbox"`、`aria-expanded`，名字取外层 `Field` 的标签（或 `label`）；列表 `role="listbox"`，行 `role="option"` / `aria-selected`。焦点一直留在按钮上，高亮行用 `aria-activedescendant` 指出（行 id 来自 `useId`），并滚进列表。关着时 Enter / 空格 / ↑ / ↓ / ⌥↓ 打开并高亮当前值；开着时 ↑↓ 移动（不循环）、Home / End / PageUp / PageDown 到两端、字母键按前缀跳（同一个字母连按在同首字母的行之间轮换，停顿 800 ms 清空），Enter / 空格 / ⌥↑ 选中并关闭，Esc 关闭不改值（`Popover` 的关闭栈先接住 Esc，所以不会同时取消对话框），Tab 关闭后照常移焦点。处理过的键不再冒泡：对话框里在下拉框上按 Enter 是打开 / 选中，不是 OK。关着时字母键不改值，也不拦截（选项栏里的下拉框被鼠标点过后按 B 仍是换画笔，而不是把 Mode 改成 Behind）；用鼠标点开并选完后按钮失焦，焦点不留在选项栏里。
- `PopupMenu`（右键菜单、文档标签菜单等，M376）：打开后焦点进菜单（`role="menu"`，`aria-activedescendant`），↑↓ 循环移动（分隔线跳过，禁用行可以停但不能执行）、Home / End、字母跳、Enter / 空格执行、Esc / Tab 关闭；关闭时焦点回到打开前的元素。打开期间其他键都不冒泡（不会换工具）。
- 菜单栏（M376）：F10 或 ⌃F2 把焦点放到第一个菜单标题（`focusMenuBar`，`ui/app/menuBar.tsx`），不展开；标题上 ←→ 在标题间循环（已展开时跟着换菜单），↓ / Enter / 空格展开并到第一项，↑ 展开并到最后一项，Esc 先收起、再按一次把焦点还给按 F10 之前的元素（没有就失焦），Tab 同样离开。菜单里焦点在项上（`tabIndex=-1`，`.menu-item.active` 与悬停同色）：↑↓ 循环、Home / End、字母跳、Enter / 空格执行或展开子菜单、→ 展开子菜单（不是子菜单时换到右边的菜单）、← 收起子菜单（顶层时换到左边的菜单）、Esc 收起一层。执行一项后菜单关闭，下一帧焦点仍在菜单栏或 body 时还给原来的元素（打开了对话框则不动）。鼠标点标题也会把焦点放到标题上（这样鼠标打开后可以接着用方向键），再点一次收起时离开。菜单开着时没有匹配的字母键被吞掉，不会换工具。全屏模式下菜单栏隐藏，F10 不起作用；对话框开着时不响应（和其他快捷键一样）。
  - 为什么是 F10 和 ⌃F2：Windows 版 PS 用 Alt 或 F10 激活菜单栏（Windows 的标准行为）；macOS 版 PS 的菜单栏是系统菜单栏，键盘进入它靠系统快捷键 ⌃F2（系统设置 ▸ 键盘 ▸ 键盘快捷键 ▸ 键盘 ▸ “将焦点移到菜单栏”），PS 自己没有绑定。我们的菜单栏是页面画的，系统的 ⌃F2 到不了它，所以两个都绑在页面上。不做 “单按 ⌥ / Alt”：macOS 上没有这个行为，而且 ⌥ 在 PS 里是高频修饰键（⌥ 单击工具轮换、对话框里按住 ⌥ 把 Cancel 变成 Reset、⌥ 拖动复制），单按松开就跳到菜单栏容易误触。
- 纯逻辑在 `ui/widgets/menuKeys.ts`：`step` / `edge`（跳过分隔线，可选跳过禁用行）、`TypeAhead` + `findLabel`、`menuKey`（菜单）、`listKey`（下拉列表）、`barKey`（菜单栏标题）、`isMenuBarKey`；组件只把动作落到 DOM 焦点和状态上。单元测试 `menuKeys.test.ts`。
- `DialogFrame` 的 Tab 循环（`FIELDS`）包括复选、单选和下拉框（`[role=combobox][tabindex="0"]`）；`:focus-visible` 画 1 px `--accent` 焦点环（运行时支持 `:focus-visible`，鼠标点击不出环），下拉按钮、菜单标题、» 按钮也有。
- 首选项里的主题色块是 `role="radio"`，Enter / 空格选中。
- 还没做：面板里的图标按钮、图层行等其余自绘控件的键盘；工具栏的键盘焦点。

### 11.6 代价

换主题或字号只改 `<html>` 的一个属性，运行时重算全部样式和布局。在 `acdev-o22`（`acdev-o22-latest`）、Apple M4、Bun 1.4.5、1440 × 900 窗口、一个 1920 × 1080 文档、页面 265 个元素时，改属性后强制读布局（`getBoundingClientRect` + `offsetWidth`）的同步耗时：换主题 4.8–9.7 ms（12 次，中位约 6.9 ms），换字号 5.4–6.6 ms（8 次）；改完后两帧的总时间 31–35.5 ms，与不改时（32–34 ms，即两个 60 Hz 帧）相同，没有掉帧。每帧没有新的工作：渲染循环里只多了 `pasteboardOf` 在 4 项里查主题；标尺只在主题变化时重画；临时工具只在按键和指针按下 / 抬起时动。

### 11.7 对话框开着时画布可导航（M376）

PS 里开着带预览的调整 / 滤镜对话框（色阶、曲线、高斯模糊……）时可以 ⌘+ / ⌘− / ⌘0 / ⌘1 缩放、按住空格拖动平移、滚轮滚动，但不能用工具。这里同样：

- 哪些对话框：`DialogFrame` 带 `buttons.preview` 的（调整、滤镜、Replace Color 等），以及原来就 `passthrough` 的（Color Range、Select and Mask、正在取样的调整）。
- 键盘：`app.tsx` 在窗口捕获阶段挂一个处理器，只在有对话框、`dialogNavigable()` 为真、按着 ⌘ / ⌃ 时看 View 菜单的 Zoom In / Zoom Out / Fit on Screen / 100% 四条命令（`VIEW_COMMANDS`，`menus.ts` `viewShortcut`，按用户改过的快捷键匹配），命中就执行并截住。捕获阶段在 React 之前，所以焦点在对话框的数字框里（`fieldKeys` 会截住冒泡）时也能缩放。其余快捷键照旧不进来（`shortcut` 在有对话框时只处理 Esc），所以不会换工具。
- 指针：非 `passthrough` 的预览对话框的背景层仍然挡住整个窗口（面板、菜单栏、工具栏在对话框开着时仍点不到，和 PS 的模态一致），但落在背景层自己上（`e.target` 是背景层）且在 `.viewport-canvas` 矩形里的滚轮交给 `wheelView`（与视口同一个函数：按偏好缩放或平移）；按下时由 `navGesture` 决定：中键或按住空格 = 平移（`dragSession`，光标 grab / grabbing），⌘ 空格单击放大一倍，⌥ 空格或 ⌘⌥ 空格单击缩小一半，其余按法什么也不做（不会画、不会选）。空格是否按着由 `holdNavigable` 装的捕获阶段键盘监听记下（焦点在输入框里时空格是输入，不算）。逻辑在 `ui/hooks/dialogNav.ts`，单元测试 `dialogNav.test.ts`。
- `passthrough` 对话框的背景层本来就不接指针，画布自己收到事件：`begin` 先处理取样（`adjustPick`、Color Range / Replace Color、Select and Mask），空格仍是抓手；滚轮由视口处理。
- 没做：PS 里单击画布把滤镜对话框小预览框的中心移过去（我们的滤镜预览直接画在画布上，没有小预览框）；色阶 / 曲线开着时光标移到画布上自动变吸管（我们要先点对话框里的吸管按钮）。

## 12. 渐变插值方法（M377）

- 状态：`GradientSettings.interpolation`（工具默认 `perceptual`，同 Photoshop 2023+ 新渐变工具）；`GradientStops.interpolation`（叠加、描边渐变、渐变填充，缺省 = `classic`，与 Worker 的缺省一致，旧文档的样子不变）。
- 发送：`actions/paint/paint.ts` `applyGradient` → `gradientWire(def, reverse, fg, bg, method)`，非 Classic 时加 `interpolation`；样式与填充直接把字段放进规格。
- 显示：`model/layerTree.ts` `gradientMeta` 在有色标或方法不是 Classic 时带 `table`（`stopsTable` → `gradientTable`），GPU 查表，着色器不变。表按（色标、两端、方法）缓存，最多 64 张。
- 公式与参考值：`native.md` §6.84；页面与 Worker 用同一组常数，单元测试 `model/gradient.test.ts` 与 C++ 金标准测试共用参考值。
- 控件：选项栏 Method 下拉；`ui/widgets/gradientField.tsx` `GradientMethod`（图层样式渐变叠加 / 描边渐变、Properties 渐变填充）；渐变条（`gradientSwatch` 的 `method` 参数）按所选方法画。

## 13. 三角形工具（M377）

- 工具 `triangleShape`（形状组，在椭圆与多边形之间，同 PS 的顺序；快捷键 U 轮换），光标十字，手势是 `ui/viewport/gestures/shapes.ts` `drawShape`（kind `triangle`）；Shift 等边（高 = 宽 × √3/2），Alt 从中心。
- 圆角半径存在 `triangleRadius`（与矩形的 `shapeRadius` 分开，PS 的两个工具也各记各的）；`useShapeTarget` 按当前工具读写，选中三角形图层时改图层的 `shape.radius`。选项栏与属性面板都用 `ShapeStyleControls` 的 Radius 行。
- 预览轮廓：`ui/overlays/selection.tsx` 用 `shapeOutline`（含 radius）。

## 14. 湿边（M377）

- `BrushSettings.wetEdges`（画笔设置左栏 Noise 下面的勾选），`ui/viewport/gestures/paint.ts` 在画笔类工具、目标不是蒙版时给 `StrokeStyle.wet`（GPU）与 `stroke.apply` 的 `wet_edges`（Worker）。
- GPU：`COMPOSITE_PARAMS.strokeWet` 与烘焙 uniform 的第 20 个字（`Bake.wet`，uniform 从 80 扩到 96 字节）；`wetEdge` 在 `render/gpu/shaders/common.ts` 的 `BLEND` 里，合成和烘焙共用。

## 15. 曲率钢笔（M377）

- 工具 `curvaturePen`（钢笔组，在自由钢笔之后，同 PS 的位置），手势 `ui/viewport/gestures/paths.ts` `curvaturePen`。状态 `store.curvature = {path, subpath, points: [x, y, corner][]}`，`penSubpath` 指向同一子路径（路径覆盖层画末点）；Esc / Enter（`penFinish`）、选别的路径（`selectPath`）、撤销 / 重做（`afterHistory`）清掉它。
- 每次加点 / 切换角点 / 拖完点：`model/paths.ts` `curvatureAnchors` 从点列算出全部锚点，`actions/select/paths.ts` `curvatureCommit` 把子路径换掉后发 `path.set`。提交串成一条 Promise 链：快速连点时第二次点击不会在第一个 Work Path 建好之前另建一条。拖动中用 `pathPreview` 显示重算的子路径，不提交。
- 双击判定：同一个点两次抬起相隔 < 400 ms。

## 16. 导入 .abr（M377）

- `formats/abr.ts` `parseAbr(bytes)`：只依赖字节，返回 `{version, tips: {key, name, w, h, data(8 位覆盖率，255 = 着色), diameter, spacing}[], notes}`。段结构：`u16 版本 u16 子版本`，然后一串 `8BIM tag u32 长度 …`（长度补齐到 4）。`samp` 里每条记录 `u32 长度`，先是 Pascal 串键（`$` 开头的 UUID），子版本 1 从记录头跳 47 字节、子版本 2 跳 301 字节后是 `top left bottom right`（i32）、`depth`（u16）、`compression`（u8：0 原样，1 = 每行 u16 长度表 + PackBits）。`desc` 是 `u32 16` + 动作描述符（`Objc VlLs TEXT UntF doub long bool enum type tdta UnFl comp`），预设列表在 `Brsh`；遇到别的类型就放弃名称 / 间距并写进 notes。
- `actions/paint/brush.ts` `importBrushes`：`pickFile(.abr)` → 解析 → 每个笔尖经 `coverageFrom` 裁边、超过 `MAX_TIP` 缩小 → 加进 `brushTips`（`localStorage`）与用户预设（组名 = 文件名，`size` = 直径或笔尖长边，`spacing` = 间距或 25 %）→ 通知（有 notes 时是“部分导入”的拒绝样式，列出未导入的动态）。
- 测试 `formats/abr.test.ts` 用测试里写出的 6.1 / 6.2 文件（原样与 PackBits 笔尖、描述符、动态开关、旧版本、截断）。应用里用同样方式生成的 .abr（`showOpenFilePicker` 在会话里替换成返回该文件）导入并画了两笔。


## 17. 竖排文字工具与竖排文字蒙版（M381）

- 工具 `verticalType`、`verticalTypeMask`（`state/slices/tools.ts` `ToolId`），在文字组里按 PS 的顺序：Horizontal Type、Vertical Type、Vertical Type Mask、Horizontal Type Mask，T / ⇧T 轮换（`ui/app/toolDefs.ts`）。图标是横排工具的字形转 90°（`ui/widgets/widgets.tsx` `QUARTER_TURN`），光标 `vertical-text`。`isTypeTool` / `isTypeMaskTool` / `isVerticalTypeTool` 在 `state/store.ts`，手势（`ui/viewport/gestures/text.ts` `typeTool(ctx, mask, vertical)`）、选项栏、`setTool` 都用它们。
- 竖排来自工具，不再来自 `typeSettings.vertical`（这个字段删了）：`beginText(x, y, box?, mask, vertical)` 在规格里写 `vertical: true`，点文字和框文字都可以竖排（以前竖排时框被去掉）。蒙版工具提交时照旧 `render` → `selection.from_bitmap`，所以竖排蒙版就是竖排文字的覆盖率。
- 切换方向（`actions/paint/text.ts` `toggleTextOrientation`，选项栏第一个按钮、Type ▸ Orientation）：正在编辑时改编辑中的规格；选中文字图层时整层重排并提交（历史 “Vertical Orientation” / “Horizontal Orientation”，框文字保留框）；都没有时把当前工具换成另一方向的同类工具（PS 的行为），并记进 `groupTool.type`。
- 插入点与选区（`paint/text.ts`）：竖排时 `caretAt` 给横跨列宽的一条横线，`selectionRects` 每列一个矩形。换列处的下标（前一列 `end` = 后一列 `start`）在 `carets` 里存的是后一列的顶，所以选区到前一列末尾时用 `baseline + width`（横排用 `x + width`）作终点；以前横排框文字的选区跨行时会把这一行行首到选区起点也涂上，同一处修好。
- 方向键（`ui/overlays/text.tsx`）：竖排时 ↑ / ↓ 沿列移动一个 UTF-16 单位（跨过代理对），← / → 到下一列 / 上一列中离当前高度最近的插入点（`verticalCaretMove`），最左列再按 ← 到文末、最右列按 → 到文首；⇧ 扩展选区（`selectionDirection` 记锚点）。⌘ / ⌥ / ⌃ 组合交给 textarea 原来的行为。
- 输入法锚点：隐藏 `textarea` 的位置在竖排时取插入点所在列的右缘、插入点的 y（`imeAnchor`，文档像素，再经 `docToScreen`，与 M368 的视图变换相同），候选窗跟着插入点走；横排仍在锚点 `(x, y)`。运行时的 `acdev input` 只有 `text` 事件（直接插入），没有组合输入事件，候选窗的位置没有在应用里看过。
- 字符面板（`ui/panels/type.tsx`）在竖排文字上多两个勾选：Standard Vertical Roman Alignment（`upright_roman`）和 Tate-Chu-Yoko（`tcy`），作用于选中的字或整层，两者互斥（PS 把它们放在字符面板菜单里）。它们是 run 字段（`model/textRuns.ts` `RUN_KEYS`，`actions/paint/text.ts` `splitCharacterPatch` 按同一张表拆补丁）。`applyToAll` 在没有 run 的文字上改非基础字段（这两个、下划线、仿粗体等）时也写进 run，不写到层上：以前写到层上的下划线不能再按选区关掉，PSD 导出也不带它。
- 段落按钮（选项栏、段落面板）在竖排时换成顶 / 中 / 底对齐的图标与提示（`alignButtons`，图标是左 / 中 / 右的字形转 90°），值仍是 `left` / `center` / `right`。
- 测试 `paint/text.test.ts`（6 个）：竖排插入点、跨两列的选区、换列处的选区终点（竖排与横排）、方向键移动（含代理对）、输入法锚点（含 scale 2）；`model/textRuns.test.ts` 加 1 个（整层的字符标志进 run、可以再关掉）。

## 18. 存储：⌘S 写到哪里（M382）

**规则**（纯函数 `model/saveTarget.ts` `saveTarget`，单元测试 `model/saveTarget.test.ts`；动作 `actions/document/files.ts` `savePsd`）：

| 文档的来源 | ⌘S | Save As…（⇧⌘S） |
|---|---|---|
| 智能对象的内容（`binding.smartLink`） | 更新父文档里的智能对象（不变） | 存储选择器 |
| 未命名（新建、复制、恢复、批处理） | 存储选择器，建议 `<文档名>.psd` | 同左 |
| 打开的 .psd，句柄可写 | **原地写回，不弹窗** | 存储选择器，建议原文件名 |
| 打开的 .psd，句柄只读 | 存储选择器，建议原文件名；状态栏：“… was opened read-only, so Save can’t write to it. Choose where to save; pick … to replace it.” | 同左（不带说明） |
| 打开的 .psd，请求写权限被拒（M386） | 存储选择器，建议原文件名；状态栏：“Writing to … wasn’t allowed, so Save asks where to save instead; pick … to replace it.” | 同左（不带说明） |
| 打开的 .psb（M427 起） | 与 .psd 相同：句柄可写就原地写回 PSB，只读或被拒时存储选择器建议原文件名 | 存储选择器，建议原文件名（.psb） |
| 打开的 PNG / JPEG / GIF / BMP / TIFF / Targa / Portable Bit Map / Photoshop Raw / SVG | 存储选择器，建议 `<名字>.psd`，说明这种格式存不下图层；原文件不动 | 同左 |
| 上次 Save / Save As 写过的文件 | 原地写回，不弹窗 | 存储选择器，建议这个文件名 |
| 原地写回失败（权限、磁盘满、句柄失效） | 状态栏 “Couldn’t write … (原因). Choose where to save it.”，然后出存储选择器 | — |

- 平面格式一律走 Save As，不像 PS 那样在“没有会丢的东西”时原地存 PNG / JPEG：⌘S 是分层存储，在平面格式上原地写会悄悄丢掉图层、调整、蒙版；导出平面格式走 Export / Save a Copy。另外当前运行时打开的文件本来就只读（见下），原地写平面格式也做不到。
- “可写”在按下 ⌘S 时判断（`platform/fileAccess.ts` `writeAccess`，结果 `granted` / `denied` / `readOnly` 交给 `saveTarget` 的 `access`）：`queryPermission({mode: 'readwrite'})` 为 `granted` 就写；为 `prompt` 时 `requestPermission`（Chromium 和 O31 运行时会在这里问用户，⌘S 的按键算用户激活），回 `granted` 就写、否则是 `denied`；`queryPermission` 为 `denied` 也是 `denied`；没有这组接口或抛错（例如没有用户激活时的 `SecurityError`）算 `readOnly`。`acdev-o22` 的 `requestPermission` 不问就回 `denied`，所以在它上面也显示 “wasn’t allowed” 那一句。
- `e2e/save-target.ts` 三种运行时都能跑：先试 `acdev choose write`（O31 的运行时），再试 `acdev choose button 0`（`acdev-o36` 和 `acdev-o40`：合进上游时写权限改成用上游的消息框问，答 0 是允许），CLI 认其中一个（运行时会在第一次 ⌘S 问写权限）就走权限路径，要求第一次 ⌘S `[save] in place`；两个都不认（`acdev-o22`）就照旧排 `choose save <原文件>`，要求 `[save] ask` 并写到原文件。重开后另做一次 Save As；给了 `--dev-log <acdev dev 的输出>` 且运行时在预设答复行里记了 `starts in` 时，要求它是文档所在的文件夹。 M449 起脚本先查运行时的文件身份：同一个文件先打开、再在 Save As 里选中，两个句柄的 `isSameEntry` 都要为真，没有 O42 的运行时在这一项记为失败，之后 Save As 和导出到原文件的几项也会失败（例如 `Save As over the reopened PSB` 等不到预检），所以这个脚本现在要在带 O42 的运行时上跑（默认的 `build/acdev-o44`，或 `build/acdev-o42`）。
- 来源记在 `DocumentSession.binding.source`（`{name, format, handle}`）：File ▸ Open（`openImage`，`pickFileHandle` 同时拿到 `File` 和句柄）设成打开的文件；每次成功的分层存储（`writePsd`）设成刚写的文件，`format` 是 `'psd'` 或 `'psb'`。
- PSD 与 PSB（M427）：分层存储写哪种由选中文件名的扩展名决定（`model/saveTarget.ts` `layeredFormat`：`.psb` 写 PSB，其余写 PSD），Save As 的选择器给两种类型，排在前面的是文档当前的格式；`saveTarget` 对 .psd 与 .psb 用同一套规则，建议名保留原扩展名。Save a Copy 也列出 Large Document Format (*.PSB)，写副本不改变文档的来源。
- 标题跟着文件走（M427）：文档标签显示来源文件名（含扩展名，如 `poster.psb @ 100%`），没有来源时显示文档名；Save As 写到新文件后标签随之改名，Save a Copy 不改，这与 Photoshop 相同。导出与存副本的建议名也用来源文件名去掉扩展名的部分（`actions/document/files.ts` `fileBase`）。
- 平面格式的副本（M427）：Save a Copy 另外列出 Targa、Portable Bit Map 与 Photoshop Raw，各带 Photoshop 对应的选项（`ui/dialogs/file/saveCopy.tsx`）。Portable Bit Map 的 File Type 选 Standard 时由 `formats/fileNames.ts` `netpbmFormat` 按图像模式决定写 PBM（位图）、PGM（灰度）还是 PPM（其余），选 Portable Any Map 写 PAM；Encoding 只对 Standard 有效。Photoshop Raw 的选项是文件头字节数、交错或非交错顺序、16 位文档的字节顺序和是否写 Alpha 通道。三种格式都把图层拼合，打开的文档、标题和存储目标都不变。
- 打开 Photoshop Raw（M427）：Raw 没有文件头描述，`openImage` 看到 `.raw` 扩展名时先等 `actions/document/rawFile.ts` `askRawLayout` 打开的“Photoshop Raw Options”对话框（`ui/dialogs/file/rawOptions.tsx`），取消就不打开。对话框的版式规则在 `model/rawLayout.ts`：初始版式先试正方形的灰度和 RGB（文件长度恰好是边长平方乘 1 或 3），否则按 Guess 的规则；Guess 在已填宽高时把多出的字节算作文件头，否则用当前的通道数、位深和文件头找最接近正方形、恰好用完文件的宽高；Swap 交换宽高；版式需要的字节多于文件时 OK 变灰，并写明差多少。确定的版式本次会话内记住，下次打开 Raw 时只要还装得下就沿用。打开 Raw 不问嵌入的颜色配置文件（Raw 没有）。
- 脏标记：`writePsd` 在导出前取 `savePoint()`，写完 `markSaved(at)`，所以存储进行中又改的步骤保持 `*`。取消选择器、在预检里取消、存副本或写失败时标记不变（关闭时 Save Changes ▸ Save 取消选择器 = 不关闭）。标签上的 `*` 是标题后面单独的一段，标题被省略号截断时也看得见（M442）。
- 每次决定在控制台打一行 `[save] in place <名字>` 或 `[save] ask <建议名>[: 原因]`，`e2e/save-target.ts` 靠它判断走了哪条路。预检另打 `[save] precheck <名字>: N from opening, N changed, N not kept`，每次真正写文件打 `[save] write <名字> <sha256>`，取消打 `[save] cancelled <名字>`；e2e 按 `[save] write` 的行数数写入次数。

**存储前的兼容性预检（M442）。** 2026-12-06 外部审查报告 §3.5 / T01 指出，`writePsd` 以前先写文件、标记已存，再显示 PSD Compatibility 报告，用户看到会丢什么时原文件已经被覆盖。现在存储先在 Worker 里把资源编码一次，再决定要不要问；问的时候还没有写任何东西，用户的选择只决定这同一份资源写到哪里。规则是纯函数 `model/saveFlow.ts`（单元测试 `model/saveFlow.test.ts`）；流程是 `actions/document/saveFlow.ts` `runSave`，编码、询问、选副本位置、写和释放都是注入的端口（单元测试 `actions/document/saveFlow.test.ts` 数写入次数）；对话框是 `ui/dialogs/file/savePrecheck.tsx`。

| 条目 | 来源 | 什么时候列出 |
|---|---|---|
| 打开时就改了（原文件还有这些） | 打开时报告的 `degraded` 与 `lost` | 目标是原文件，且原文件还没被覆盖过 |
| 这次存储改的 | 这次导出报告的 `degraded` | 总是，减去同一目标上次已接受的条目 |
| 没保留的 | 这次导出报告的 `lost` | 总是，减去同一目标上次已接受的条目 |

| 选择 | 写入 | 文档 |
|---|---|---|
| Replace（目标是原文件）或 Save | 预检过的资源写到目标，一次 | 来源改成目标，标记已存，条目记为已接受 |
| Save a Copy… | 出存储选择器（建议 `<名字> copy.<扩展名>`），同一份资源写到副本，一次 | 来源、目标与 `*` 都不变 |
| Cancel（Esc） | 不写 | 不变，`*` 保留 |

- 没有条目时不问，直接写一次，例如新建的文档，或同一目标上次已接受了全部条目。
- “是否原文件”只有是与否（M449）：同一个句柄，或运行时的 `isSameEntry` 为真，就是原文件（`actions/document/fileWrites.ts` `targetFacts`）。O42 起运行时按宿主上的文件身份 `(dev, ino)` 回答 `isSameEntry`（工作区 `docs/os/o42-file-identity.md`），所以 Save As 选回同一路径，或经符号链接、硬链接、只差大小写的名字选中原文件，都判为原文件，对话框写“Saving replaces “…”, the file this document was opened from”。名字相同的另一个文件不是原文件，按普通的已存在文件处理：替换由存储选择器自己问（macOS 存储面板的“已存在，要替换吗”），这与 Photoshop 的 Save As 对任何已存在的文件都问一次相同，页面不再问第二次。被别的程序改名替换过的文件也不是原文件，文档自己的 ⌘S 会被运行时以 409 拒绝，然后出选择器。M442 到 M448 之间还有第三种“可能是”（名字相同而 `isSameEntry` 为假，再读一次目标看它在不在），因为当时的运行时只比较借出的令牌；M449 换到 O42 的运行时后删掉了它。
- 每份文档的存储状态记在 `DocumentSession.binding.saving`（`SaveState`：原文件句柄、上次写的句柄、打开时的条目、原文件是否完好、已接受的条目），`openImage` 用打开报告初始化它。
- 导出与副本（M443）走同一个 `runSave`，种类是 `copy`：Export As、Quick Export as PNG、Export As JPEG、Save a Copy…（任何格式，包括 PSD 与 PDF）、Save for Web、Export as SVG、Color Lookup Tables、Export Contents 与测量记录都先编码一次，这次导出有 `degraded` / `lost` 条目时先问；目标是文档自己的文件（打开的原文件或上次存储的文件）时不论有没有条目都问，按钮是 Replace、Cancel、Choose Another Name…。副本从不改变来源，也从不清除 `*`；写在原文件上时只把原文件记为已被覆盖。另选的文件名还会再判断一次，选回原文件时再问。规则与写入次数见 `actions/document/fileWrites.ts` 与单元测试 `actions/document/saveFlow.test.ts`。
- 写进文件夹的命令（Export Layers to Files、Artboards to Files、Layer Comps to Files、Data Sets as Files、Image Assets、Batch、Image Processor）用 `FolderWrites`：目标文件已经存在且是任何打开文档自己的文件时不写，结果消息列出没有替换的文件名；这些命令是成批运行的，所以不逐个询问，也不为导出条目询问。
- 成批导出的位深声明（M456）：这些命令不逐个询问，所以在运行之前由对话框写出结果，运行中逐个文件记一行，结束时汇总，与 Photoshop 的 Batch 一样不在无人值守的运行里停下来。对话框里的一行（`ui/dialogs/frame.tsx` `OutcomeLine`，降位时用警告色 `.export-narrowed`）：Export Layers to Files、Layer Comps to Files、Artboards to Files 与 Variables 的 Export Data Sets 只有一份文档，用 `model/exportOutcome.ts` `exportOutcome` / `outcomeText`，与 Export As、Save a Copy 同一句（例如“Each file holds 8 bits per channel (the document has 16; the format holds 8) · …”）；Batch 与 Image Processor 用 `bulkOutcome`：来源是打开的文档时数出其中几份是 16 位（“2 of 3 images are 16-bit and are written at 8 bits per channel (JPEG holds 8)”），来源是要选的文件时位深要打开才知道，写成“16-bit images are written at 8 bits per channel (JPEG holds 8)”。运行中每写一个文件，`actions/document/fileWrites.ts` `ExportLog` 按回执的 `written` 与 `export_report` 在控制台记一行 `[export] wrote <名字>: 8-bit RGB, …; 16 bits per channel saved as 8 (the format holds 8)`（Batch 的 PDF 用 `formats/pdf.ts` `pdfReport`），结束消息末尾写“N files written at 8 bits per channel from 16-bit images”。Generate Image Assets 没有对话框（格式写在图层名里），只有逐个文件的记录与汇总。`TempDoc.exportTo` 为此返回导出的回执。
- 导出前的那一句按文档的实际位深写（M456）：8 位 RGB 存 16 bits/pixel 的 Targa 写“5 bits per channel (the document has 8; the format holds 5)”，不再说文档有 16 位；位图模式存 PSD / PSB 写“1 bit per pixel”，与 Worker 的 `written` 相同，不算降位；SVG 写“vector layers kept; other layers embedded as N-bit PNG images”。Export As 的宽度上限与缩放菜单按 Worker 的 16384 像素上限过滤（`exportWidthLimit`、`scaleFits`，宽高两边都算），以前 300 % 可以请求出 Worker 拒绝的尺寸。
- 写在文档自己的文件上以后（Save As 或导出选回原文件、Replace），原文件或上次存储的角色改由刚写的句柄承担（`model/saveFlow.ts` `retarget`，`runSave` 的结果带上这次目标的 `TargetFacts`）。O42 的身份跟着句柄拿着的描述符走：运行时原子替换文件后，写的那个句柄换到新文件上，打开时的旧句柄仍指向被替换掉的文件，再和新选的句柄比较就不是同一个了。M449 的 e2e 查出这一点：Quick Export 以 Replace 写过打开的 PNG 以后，Export As 再选它时没有问。
- 没有 O42 的运行时（`bun run dev:o40`、`dev:o36`、`dev:o22`，以及还没换上 O42 的 Dopame OS 客户机）上，`isSameEntry` 只比较借出的令牌，选回原文件也回 false，于是 Save As 或导出到原文件按“另一个已存在的文件”处理：存储面板照样问替换，但预检不列出打开时就改了的条目，导出到原文件也不再单独问。页面分不出“运行时不认身份”和“确实是另一个文件”（O42 没有给页面加能力标志），按名字的兜底又会在 O42 上把同名的另一个文件说成“可能是原文件”，所以没有保留兜底，默认运行时要求带 O42 的运行时（`build/acdev-o44`，后备 `build/acdev-o42`）。`e2e/save-target.ts` 第一项检查运行时认不认同一个文件（同一路径先打开、再在 Save As 里选中，两个句柄 `isSameEntry` 都为真），不认就记为失败。

**文件绑定在 Worker 重启后保留（M453）。** 打开的文件句柄、存储状态（原文件、上次写的目标、打开时的条目与已接受的条目）和智能对象内容所指的父文档，合在一个 `DocumentBinding` 对象里（`session/binding.ts`），由 `DocumentSession.binding` 持有。它们是页面 Document Context 里不从 Worker 来的状态，Worker 重启以后 Worker 那一侧的文档换了 id，这些状态却不应变。M451 的恢复流程（`actions/document/recovery.ts` `recoverOpenDocuments`）为恢复出的快照建一个新的 `DocumentSession`，以前没有把这些字段带过去，于是标签从 “pattern-5000.png” 变成 Worker 的文档名 “pattern-5000”，`*` 消失（新会话的历史把自己标为已存），打开的 PSD 按 ⌘S 走 Save As 选择器，用户选回原文件时又因为打开时的条目已经丢了而不经预检就覆盖。现在恢复把旧会话的同一个 `DocumentBinding` 交给新会话（`DocumentSession.fromSnapshot` 的第三个参数），标题、⌘S 的目标、预检、导出的建议名都照旧。智能对象内容的文档以父文档的 `DocumentBinding` 而不是文档 id 指向父文档，父文档恢复后 id 变了也找得到。脏标记另外按 `recoveredModified` 带过去：旧会话有未存的改动，或 Worker 恢复出的版本与页面知道的版本不同，新会话就标为已改。撤销历史仍不保留（media-kernel §4.6）。`e2e/recover-binding.ts` 杀掉 Worker 后检查 PSD 与 PNG 两种来源的标题、`*`、⌘S 原地写与预检、PNG 的 Save As 建议名。

**运行时（`acdev-o22`；libacde-next 的 js/dom/src/dom/picker.ts、src/host/picker.rs、src/runtime/fs/ranged.rs 与 access/lent.rs）带来的限制**，编辑器侧只能如上绕开：

1. `showOpenFilePicker` 的文件一律借成只读（picker.rs 的 `pickFiles` → `opened(paths, false)`；`docs/agents/web/fs.md`“选择器：showOpenFilePicker 的文件一律只读”）。句柄 `queryPermission({mode: 'readwrite'})` 是 `prompt`，`requestPermission` 不问用户、直接 `denied`，`createWritable` 是 `NotAllowedError`。所以打开的 PSD 第一次 ⌘S 必然出选择器；选回原文件后，存储句柄可写，以后的 ⌘S 原地写。期望：打开选择器能借可写（或 `requestPermission` 真的询问），PS 式的 ⌘S 才能第一次就不弹窗。
2. `showSaveFilePicker` 只认 `suggestedName` 和 `types`，没有 `startIn`；macOS 的 `NSSavePanel`（acdev-next 的 crates/hostwin/src/system/chooser.rs `save_panel`）不设 `directoryURL`，从系统记住的文件夹开始（这台机器上是 `~/Documents`）。页面拿不到路径，无法让选择器从文档所在文件夹开始。编辑器照标准传 `startIn: <文档句柄>`，运行时支持后自动生效。
3. 写借出的单个文件（选择器给的句柄）不是“临时文件 + 改名”：`createWritable` 先写进系统临时目录的 `.acde-lent-*.part`，`close()` 时 `LentFile::pour` 把它按偏移写回原文件描述符、`set_len`、`sync_data`（实测同一 inode 2375804 三次存储不变）。写到一半崩溃或断电会留下截断 / 混合的文件；目录句柄下的文件才走原子替换（`.acde-part` + rename + fsync 目录）。另外描述符跟着 inode 走：文件存储期间被删除或改名，写入成功地落进已删除 / 改名后的文件，页面看不出来。
4. 存储面板是原生的 sheet，在页面之外：`acdev shot` 拍不到，`acdev input` 的按键也到不了它（回车不会确认）；没有预先 `acdev choose save` 时它一直开着，只能由人点。M382 之前 ⌘S 永远等于 Save As，所以驱动脚本按 ⌘S 后看到的是“没反应”，面板若被确认（在面板上点存储），文件就落在它起始的 `~/Documents`。README 代理看到的 `~/Documents/poster.psd` 应是这样来的；是谁确认的没有查到（复现时注入的回车没有到达面板）。


## 19. 画板（M383）

- **模型**（`model/artboard.ts`，单元测试 `artboard.test.ts`）：节点的 `artboard`（`ArtboardWire`：`rect`、`background`、`color`、`preset`）。`artboardOf` 找图层所在的画板（画板本身或顶层祖先）；`hitArtboard` 按优先级判定：选中画板的 8 个控制柄、四边外侧的 “+” 按钮、画板本体（上面的画板优先）、画板名标签；`resizeArtboard`（⇧ 拖角时等比）、`dragRect`、`besideArtboard`（同尺寸、隔 `ARTBOARD_GAP` = 100 px，遇到已有画板就继续往外跳过它）、`nextArtboardRect`（最右画板右边）、`insideBoard`（显示级别的块中心规则，与 Worker `level_clip` 对照）、`pasteboardRects`（给显示用的画板矩形，叠加拖动偏移或改大小的草稿）。预设 `ARTBOARD_PRESETS`：iPhone 15、iPhone 15 Pro Max、iPad Pro 11"、Android、Web 1920 × 1080、Web 1366 × 768、A4 / Letter（300 ppi）、Instagram 帖子。
- **Artboard 工具**（`ui/viewport/gestures/artboard.ts`，和 Move 同组，V / ⇧V 轮换，`ToolId` `artboard`）：在空白处拖出新画板（虚线草稿，松开 `artboard.create`，背景取选项栏）；拖控制柄改大小（草稿框，松开 `artboard.set`）；拖画板本体或名字移动（画板与子图层都用 `display.setOffset` 预览，GPU 显示上内容、裁剪框和粘贴板一起动；松开 `layer.translate`；移动工具拖选中的画板也给画板 id 设偏移）；点 “+” 在那一侧加一个同尺寸、同背景的画板。点画板即选中它（成为当前图层）。
- **叠加层**（`ui/overlays/artboard.tsx`）：文档有画板时总是画每个画板的名字（左上角上方）和细边框；Artboard 工具下当前画板是蓝框、8 个控制柄和四个 “+”。
- **选项栏**（`ui/options/artboardOptions.tsx`）：Size 预设、W / H（改尺寸不移动内容）、宽高互换、Background（White / Black / Transparent / Other + 取色）、Add New Artboard（当前画板的尺寸，放在最右边）。
- **菜单与对话框**（`ui/dialogs/layer/artboards.tsx`）：Layer ▸ New ▸ Artboard…（名字、预设、宽高、背景）、Artboard from Group（当前图层是顶层普通组时）、Artboard from Layers（所选顶层图层）；File ▸ Export ▸ Artboards to Files…（文件名前缀，每个画板一个 PNG，位深跟文档，对话框写出，`document.export` 带 `layer` = 画板 id，Worker 裁到画板矩形；只有画板自己的内容和背景，散图层不在内）。图层面板里画板是组，图标换成画板（lucide `frame`）；属性面板标题是 Artboard，W / H / X / Y 是画板矩形。
- **画布随画板长**（native.md §6.88）：画布向左 / 上长时 Worker 平移整个文档。会话的 `#reshape` 平常让画布中心不动；画板命令提交前把预计的平移量放进 `DocumentSession.reshapeShift`，`#reshape` 用它把 pan 反向移，屏幕上的内容不跳。`#reshape` 现在也和普通回执一样把新建的图层（`affected.created` 的最后一个）设为当前图层，所以让画布变大的新画板会被选中。
- **粘贴板**：`ViewState.artboards` 不空时，GPU 显示只在画板矩形里画棋盘格（gpu.md §7.4）；CPU 显示（`render/cpu/checker.ts` `drawUnder`）先用粘贴板底色填，再在每个画板矩形（不旋转时取整到像素中心 `centres`，不开裁剪层；旋转 / 翻转时用矩形裁剪）里画棋盘格，帧缓存的键带上画板矩形。CPU 显示显示 Worker 的合成，所以裁剪和背景自动一致；拖动画板时 CPU 显示没有内容预览（`setOffset` 在 CPU 后端是空操作，与移动工具相同），松开后更新。
- **没做的**：画板的参考线、Photoshop 的“自动嵌套到画板”（拖图层到画板上方时自动进画板）、画板内容的“剪切内容”开关（总是裁剪）、导出时的“包含重叠区域”、按画板的 Export As、画板背景在 PSD 之外的格式里单独存。改大小时 GPU 显示只画草稿框，松开后才重合成。

## 20. 图层次序、文字图层与组变换的 Photoshop 规则（M388）

- **活动图层的接替**（`session/receipt.ts` 回执处理，纯函数 `model/layerTree.ts` `nextActive`）：回执删掉活动图层时（Merge Down、Delete Layer、删组），活动图层改为它原位置下面最近的留存图层，没有时取上面最近的，再没有才取最上层。Merge Down 后因此选中结果（下面那层），再按 ⌘E 合并的是结果与它下面的层；以前取最上层，第二次 ⌘E 合并了错误的两层。回执带新建图层时仍选新建的。
- **新文字图层的位置**（`actions/paint/text.ts` `commitText`，纯函数 `insertSlot`）：在活动图层正上方、同一父级；活动图层是组时进组、在组内最上面（`text.create` 的 `parent`，protocol §5.10，空组也对）。以前总放在整个图层栈最上面。
- **文字工具点中已有文字图层**（`ui/viewport/gestures/text.ts`，纯函数 `typeLayerAt` / `effectivelyVisible`）：从上往下找第一个可见（自己和所有祖先组都可见）的文字图层，按文字框判定（段落文字是框，点文字是已排版的字形框；还没在页面排过版的用图层像素范围）。其他图层的范围不参与，隐藏组里的文字图层不会被点中。
- **选项栏的字体、字形、大小、行距、字距、对齐、消除锯齿**（`ui/options/typeOptions.tsx`，纯函数 `ui/options/typePatch.ts` `textPatch`）：编辑中改编辑中的文字（有选中范围时只改范围）；没在编辑时改所有选中的文字图层（`actions/paint/text.ts` `restyleSelectedText`，一个事务，历史 “Character”），同时仍记作下一次的默认值。没在编辑、活动图层是文字图层时，选项栏显示这个图层的值。
- **⌘[ / ⌘]**（`actions/layers/layers.ts` `arrangeLayer`，纯函数 `arrangeStep`）：一次一格，遇到组就进组（向下时成为组的最上层，向上时成为组的最下层），在组的边上再走一步就出组（到组的正下 / 正上方）。画板不进组；Background 上面是底线。⇧⌘[ / ⇧⌘] 仍在兄弟之间到底 / 到顶。
- **组的 Free Transform**（`actions/transform/transform.ts` `beginGroupTransform`、`commitTransform`）：目标是组里所有拥有像素的后代（像素、形状、文字、智能对象、填充图层；调整图层和空图层不算），外接框是它们内容范围的并集；预览与提交走多层变换的同一条路（`layerId` + `also`）。文字图层不能发 `layer.transform`，改用 `text.update`：`model/textRuns.ts` `scaleText` 把等比缩放加平移换算成字号、行距、段落框、各段字号与基线偏移和锚点；旋转、斜切、翻转、非等比与透视都返回 null，整个提交拒绝并说出是哪个文字图层（不部分提交）。组有选区时拒绝；Warp、Content-Aware Scale 对组仍拒绝。形状图层带蒙版时 Worker 的 `layer.transform` 本来就要求先栅格化，这会作为错误报出。
- **Canvas Size 的锚点格**（`styles/app.css` `.anchor-grid`）：改成 `grid-template-columns: repeat(3, 24px)`，格子 `box-sizing: border-box`。以前是 78 px 宽的 flex 换行，格子 24 px 加 1 px 边框是 26 px，三格加两个间距 86 px 放不下，排成两列。四个界面亮度、三种字号下都核对过 3×3（截图 `measurements/2026-12-02_m388-8-canvas-size-after-themes-fonts.jpg`）。

## 21. 改名后的应用数据迁移（M390）

产品从 Dopame PS 改名为 Dopame Prism，应用 id 从 `dopame-ps` 改为 `dopame-prism`（`acde.config.jsonc`）。运行时按应用 id 存两处数据：后端数据目录 `~/.local/share/acde/apps/<id>`（Worker 的日志目录 journal 与资源目录 assets，即恢复文档与资源）和页面的 localStorage `~/.local/share/acde/storage/app-<id>/localstorage.sqlite3`（偏好、快捷键、动作、预设、工作区）。改 id 后第一次启动把旧数据带过来，只对应用 id 恰为 `dopame-prism` 的会话做；改了 id 的开发副本（`dopame-prism-m390` 之类）照旧从空开始。

- **数据目录**（`apps/editor-backend/legacy.ts` `moveLegacyData`，由 Bun 适配层 `server.ts` 在建立 Backend 之前调用）：新目录为空（运行时在启动后端前会建好空目录）、旧目录 `~/.local/share/acde/apps/dopame-ps` 有内容、且没有进程以 `--data-dir <旧目录>` 运行 Worker（`ps -Ao args=`）时，把旧目录里的每一项 `rename` 进新目录（同一文件系统，几十 GB 的日志也是瞬间完成），旧目录留一个 `MOVED.txt` 说明去向。新目录已有数据或旧 Worker 还在用时不动，后端日志写明原因（`[editor-backend] data of the old app id: …`）。
- **localStorage**（`apps/editor-backend/legacy.ts` `legacyStorage`，`GET /legacy-storage`；页面 `platform/legacyStorage.ts`，`main.tsx` 调用）：页面没有标记 `dopame-prism.legacy-storage` 时先向后端要旧应用的条目；后端把旧的 `localstorage.sqlite3`（和 `-wal`）复制到临时目录再用 `bun:sqlite` 读（键和值是 UTF-16LE），不打开原文件；更早的运行时的 `~/.local/share/acde/storage/app-dopame-ps.json` 也认。页面只写入自己还没有的键，写完设标记并读回；标记读得回来且复制了条目，就带上参数 `?legacy-storage-reloaded=1` 用 `location.replace` 重载一次（`legacyReloadUrl`），让在导入时读 localStorage 的各个 store 看到它们。请求失败（3 s 超时）不设标记，下次启动再试。导入不会循环（M431）：标记写不进去或读不回来（存储丢弃写入、写标记时抛错）时不重载；地址带着这个参数而标记仍不在，说明存储没有活过重载（`ACDE_STORAGE=` 时运行时把 localStorage 放在内存里，页面一重载就清空），这时不再导入，直接启动。所以 `bun run dev:e2e` 的会话最多加载两次，之后的存储是空的，不含旧应用的条目。
- **动作**（`state/presets/macroStore.ts`）：存储键改为 `dopame-prism.actions.v1`，新键不存在时读旧键 `dopame-ps.actions.v1`。
- **手动迁移**（自动迁移没做时，例如旧 id 的会话当时还开着）：先退出编辑器，再执行 `mv ~/.local/share/acde/apps/dopame-ps/* ~/.local/share/acde/apps/dopame-prism/`；localStorage 会在下一次启动时自动导入。

## 22. 共用的小抽象（M392）

M392 按 [TypeScript 审计](audit/2026-12-02_ts-audit.md)（第 7 节第 4–9 步）把重复了多份的代码收成一份。都是等价替换，行为不变。

- **显示常量**（`model/display.ts`）：`TILE`（瓦片边长 256）、`MAX_LEVEL`（金字塔最粗级别 4）与 `displayLevel` 放在一起；GPU 图集的 `LEVELS` 是 `MAX_LEVEL + 1`，GPU 引擎、CPU 显示、Navigator、磁性套索、`model/tileReply.ts` 都从这里取，改级别上限只改一处。十六进制颜色统一用 `model/color.ts` `rgbToHex`（要先取整的调用方自己 `map(Math.round)`）。
- **叠加层画布**（`ui/overlays/overlayFrame.ts` `beginOverlay`、`docToOverlay`；`ui/hooks/overlayCanvas.ts` `useOverlayCanvas(ref, draw)`）：画布的设备尺寸取 `Math.round(视口 × dpr)`，不同才改尺寸（改尺寸会清空画布），复位变换、清空，再按视图旋转 / 翻转（`applyViewRotation`）。`draw(begin)` 里先做自己的判断，再调 `begin(view)` 拿 `{ ctx, dpr, w, h }`；`begin()` 不带视图时不旋转（Select and Mask 先清空，有内容时才旋转）；Type 工具传入渲染时的 `dpr`。Remove Strokes 的判断还要取消分片任务，所以保留自己的 effect、直接调 `beginOverlay`。
- **Worker 预览防抖**（`ui/hooks/workerPreview.ts`）：`useDebouncedPreview(deps, show, revert, delay)` 在依赖变化后延迟 `delay` 调 `show`；卸载时若没有提交就调 `revert`；返回的 `settle()` 取消计时并标记已提交（之后调用方自己提交、关闭）。`useWorkerOpPreview(label, op, preview, after?)` 是 `previewWorkerOp` 的 250 ms 版本（Apply Image、Match Color、Focus Area、Calculations；Calculations 用 `after` 切换通道目标）；滤镜对话框的 `useWorkerPreview`（200 ms，卸载时还取消滤镜编辑）和 Filter Gallery（300 ms，`previewWorkerFilters`，M425 起卸载时也取消滤镜编辑）也建在它上面。
- **滑块行**（`ui/widgets/sliderField.tsx` `SliderField`）：`Field` + `Slider`，`unit` 拼在数字后（或给 `format`），宽度照各处原值传入。
- **持久化**（`platform/storage.ts` `persisted(key, parse, fallback, encode?)`）：除了 `platform/legacyStorage.ts`（整体导入旧存储），所有 localStorage 读写都经它：键不存在、JSON 坏、解析函数抛错时取 `fallback()`；`save` 存 `encode(value)` 并返回是否写成功；键可以是列表，只有前面的键不存在时才读后面的（动作的旧键 `dopame-ps.actions.v1`）。键名一个没改（`docs/measurements/2026-12-02_r2-storage-keys.txt`）。新键用 `dopame.<功能>` 或 `dopame.<功能>.<子项>`；内容格式要变时在键尾加 `.v2` 并把旧键放进键列表，不改写旧键。
- **调试参数**（`platform/flags.ts`）：页面地址的查询参数只在这里解析一次（`debugFlags()`，只读的 `DebugFlags`）。GPU 相关的一组（`GpuDebugFlags`）在 `GpuEngine.create(flags.gpu)` 时交给引擎，成为只读字段；设备丢失重建时用同一组。

  | 参数 | 作用 |
  |---|---|
  | `?cpu` | 不建 WebGPU 引擎，用 CPU 显示（`render/cpu/display.ts`） |
  | `?perf` | 打开 `[perf]` 日志与 HUD，启动时打印协议核对结果 |
  | `?budget=<MiB>` | GPU 页预算总额（> 0 时优先于偏好，最少 16 MiB，[gpu.md](gpu.md) §2.1） |
  | `?probe=x,y` | 每帧读回合成纹理在文档坐标 (x, y) 的像素并打印 `[probe]` |
  | `?prefix=0` | 关掉合成前缀缓存（[gpu.md](gpu.md) §6） |
  | `?prefixverify` | 每次用到前缀时与整栈合成比较并打印差异 |
  | `?pagedelay=a-b` | 每次页加载人为延迟 a–b ms（只给一个数时 a = b；空值为 0） |
  | `?new=WxH` | 启动后新建一个 W × H、白色背景的 `Untitled-1`（缺的边取 1920 / 1080），给自动化与测量用 |

- **模糊画廊**（`actions/filters/blurGallery.ts` `blurGallery({ key, name, init, filterOf })`）：Iris Blur、Tilt-Shift、Field Blur 各自只给 store 里的键、名字、初值和滤镜；开始（图层检查，拒绝提示按名字拼出）、更新、250 ms 防抖的 Worker 预览、提交、取消都在工厂里。`filterOf` 可以返回空（Field Blur 所有图钉为 0 时），这时提交等于撤掉预览。叠加层的把手、虚线和描边色在 `ui/overlays/blurGallery.ts`。

## 23. 模态编辑、活动文档与命令表（M397）

M397 按 [TypeScript 审计](audit/2026-12-02_ts-audit.md) 第 7 节第 10–13、15 步整理了三个枢纽：模态编辑、活动文档和菜单命令表。

### 23.1 模态编辑（`actions/core/modal.ts`）

模态编辑是一段还没提交的草稿，它开着的时候 Enter 提交、Esc 取消，画布上的拖动和选项栏也都归它。每个模态编辑在 `actions/core/modal.ts` 里登记一次，登记项有四个部分：`active(s)` 判断草稿是否开着，`commit` 和 `cancel` 是提交和取消命令，`tool` 只有裁剪和透视裁剪有，`keys: false` 只有文字编辑、选区草稿和钢笔有。

裁剪和透视裁剪的草稿是工具自带的框，只要选着裁剪工具就一直存在。因此它们只在选着自己的工具时接 Enter 和 Esc；撤销不结束它们，而是由 `afterHistory` 把框复位。文字编辑、选区草稿和钢笔的按键由各自的输入处理（文字框、多边形套索的退格、钢笔的两种工具），所以它们不接 Enter 和 Esc，但撤销会结束它们。

同一时刻通常只有一个草稿开着。万一有两个，所有地方都按同一张优先级表取第一个：

| 优先级 | 模态编辑 | `AppState` 字段 | 接 Enter / Esc | 撤销时结束 | 点另一个文档标签（M413） |
|---:|---|---|---|---|---|
| 1 | 透视裁剪 | `perspCrop` | 选着透视裁剪工具时 | 否 | 框留在文档上 |
| 2 | 裁剪 | `crop` | 选着裁剪工具时 | 否 | 框留在文档上 |
| 3 | Field Blur | `fieldBlur` | 是 | 是 | 拒绝切换 |
| 4 | 移除工具的笔画 | `removeDraft`（不在画的时候） | 是 | 是 | 留在文档上 |
| 5 | 内容识别填充 | `caFill` | 是 | 是 | 拒绝切换 |
| 6 | 透视变形 | `perspWarp` | 是 | 是 | 留在文档上 |
| 7 | 操控变形 | `puppet` | 是 | 是 | 留在文档上 |
| 8 | Iris Blur | `iris` | 是 | 是 | 拒绝切换 |
| 9 | Tilt-Shift | `tiltShift` | 是 | 是 | 拒绝切换 |
| 10 | 变形 | `warp` | 是 | 是 | 留在文档上 |
| 11 | 自由变换 | `transform` | 是 | 是 | 留在文档上 |
| 12 | 文字编辑 | `textEdit` | 否 | 是 | 留在文档上 |
| 13 | 选区草稿 | `draft` | 否 | 是 | 留在文档上 |
| 14 | 钢笔的开放子路径 | `penSubpath` | 否 | 是 | 留在文档上 |

表格的使用方有四个。`keyModal` 给 `ui/app/app.tsx` 的 Enter / Esc，`sessionModal` 给 `endSession`（撤销、重做、历史跳转前的 `historyBlocked`），`activeModal` 给手势分派（`ui/viewport/gestures/index.ts` 的 `MODAL_GESTURES`）和选项栏（`ui/options/modalOptions.tsx` 的 `MODAL_OPTIONS`）。手势和选项栏只登记了有自己手势或选项栏的那几项，查表时跳过其余各项。Select and Mask 不是模态编辑，它是对话框里的工作区；它开着时，手势和选项栏都先给它。

M397 之前有两套顺序。`endSession` 从自由变换往下取消（变换、变形、操控、透视变形、内容识别填充、移除、Iris、Tilt-Shift、Field Blur、文字、选区草稿、钢笔），Enter / Esc 从透视裁剪往下（就是上表的 1–11）；选项栏先看 Field Blur，再看 Select and Mask。现在三处都用上表，只有在两个草稿同时开着时才看得出差别。

`endAllModals` 按上表取消所有开着的、不属于工具的模态编辑，再清掉裁剪和透视裁剪的框。关闭当前文档（`discardDocument`）、批处理和从日志恢复切换文档时调用它（23.2）。以前关闭文档只清 `transform`、`crop`、`textEdit`、`draft` 等七个字段，变形、操控变形、模糊画廊的草稿会留到下一个文档上。

登记项的 `blocksSwitch` 是拒绝切换时提示里的名字，只有三个模糊画廊和内容识别填充有。`workspaceOpen(s)` 返回开着的这类工作区的名字；没有这类模态编辑而 `selectMask` 不为空时返回 `Select and Mask`（M419）。Select and Mask 的对话框让指针穿过去画到画布上，所以文档标签也点得到；M419 之前点标签会带着开着的对话框换到另一个文档，预览留在原文档上，而画笔、预览请求和 OK 都作用在新文档上。`refuseInWorkspace(verb)` 在有工作区开着时给出“Could not … while … is open. Apply or cancel it first.”并返回 `true`；点标签（`switchDocument`）和新建、打开、关闭文档的命令都用它（M418，§23.2）。

### 23.2 活动文档（`actions/core/activeDocument.ts`）

`setActiveDocument(id, patch?, options?)` 是改 `AppState.activeDoc` 的唯一入口。它在一次 `store.set` 里写入新的活动文档和调用方给的其他字段（例如新加入的文档列表），同时按 §4 的 `switchDocUi` 换上新文档的草稿。`options.modals` 决定活动文档真的变了时怎样处理模态编辑：

| `modals` | 旧文档的草稿 | 新文档停着的草稿 |
|---|---|---|
| `park`（默认） | 模糊画廊和内容识别填充按 Esc 取消，其余停进 `docUi` | 换回顶层，原样继续 |
| `close` | 全部按 Esc 取消（文档要关了） | 换回顶层，原样继续 |
| `end` | 全部按 Esc 取消 | 换回顶层后也全部取消 |
| `keep` | 不动，顶层字段原样保留 | 不换 |

取消在 `store.doc` 还是草稿所属的文档时执行，所以取消命令作用在正确的文档上；`end` 的第二次取消在切换之后执行，作用在新文档上。

| 调用方 | 场合 | `modals` |
|---|---|---|
| `actions/core/view.ts` `adopt` | 新建、打开、复制、置入为新文档、编辑智能对象内容等加入一个文档 | `park` |
| `actions/document/documents.ts` `askSaveChanges` | 关闭有改动的文档前，把它切到前台再问是否存储 | `park` |
| `actions/document/documents.ts` `discardDocument` | 关闭文档；关的是活动文档时切到最后一个文档 | `close` |
| `actions/automate/batch.ts` `runBatch` | 批处理已打开的文档时，只在开始时有模态编辑开着或停着的情况下逐个切到前台（M416，§25.4） | `end` |
| `actions/document/recovery.ts` `recoverJournals` | 从日志恢复文档 | `end` |
| `actions/document/recovery.ts` `recoverOpenDocuments` | Worker 重启后用恢复出的会话替换同一个文档 | `keep`，`docUi` 的条目换到新会话 id |
| `ui/viewport/docTabs.tsx` 经 `switchDocument`（`actions/core/modal.ts`） | 点文档标签 | 模糊画廊或内容识别填充开着时拒绝并提示，否则 `park` |

模糊画廊、内容识别填充或 Select and Mask 开着时，新建、打开、关闭文档和其他会加入文档的命令不可用（M418 起前三条，M419 起其余各条和 Select and Mask）：

| 入口 | M413 | M418 | M419 |
|---|---|---|---|
| File ▸ New…、Open…、Close、Close All 与它们的快捷键 | 取消工作区后照常执行 | 菜单项禁用，快捷键不起作用 | 不变 |
| 文档标签右键菜单的 Close、Close Others | 关闭文档，后台文档关闭时工作区留着 | 菜单项禁用 | 不变 |
| 文档标签上的 ×，以及直接调用 `newDocument`、`openImage`、`closeDocument`、`closeAll`、`closeOthers` 的地方 | 同上 | 命令拒绝并提示，工作区留着 | 不变 |
| Image ▸ Duplicate…、Layer ▸ Smart Objects ▸ Edit Contents | 取消工作区 | 取消工作区 | 菜单项禁用，命令拒绝并提示 |
| File ▸ Automate ▸ Batch…、Contact Sheet II…、Photomerge…、Merge to HDR Pro…、Crop and Straighten Photos，File ▸ Scripts ▸ Load Files into Stack… | 取消工作区 | 取消工作区 | 菜单项禁用，命令拒绝并提示 |
| Actions 面板的 Play 按钮与双击动作 | 动作照常在开着工作区的文档上播放 | 同左 | 按钮禁用，`play` 拒绝并提示 |
| Select and Mask 开着时点另一个文档标签 | 带着对话框切换 | 带着对话框切换 | 拒绝并提示 |
| Color Range、Replace Color，或 Levels、Curves 等调整对话框在吸管取样时点另一个文档标签 | 带着对话框切换 | 带着对话框切换 | 拒绝并提示“Could not switch documents while a dialog is open. Click OK or Cancel first.” |

最后一行来自 `switchDocument`：有对话框开着（`dialog` 不为空）时也拒绝切换。不让指针穿过的对话框本来就挡住了标签，所以这条只对让指针穿过的几个对话框起作用，和 Photoshop 的模态对话框一样。其余各行的拒绝提示都用 `refuseInWorkspace(verb)`，例如“Could not duplicate a document while Field Blur is open. Apply or cancel it first.”。M430 起播放动作还多一条：自由变换（包括 Transform Selection 与内容识别缩放）、变形、操控变形或透视变形开着时，Photoshop 禁用动作面板，这里 Play 按钮禁用，`play` 经 `refuseInTransform` 拒绝并用同样的句式提示（`transformOpen(s)` 给出模式名）。以前动作会带着开着的变换逐步执行。这些命令在打开文件选择器、读 Worker 之前就返回，所以文档和工作区都不变。没有工作区时，自由变换这类可停放的草稿仍按 `park` 停进旧文档：Duplicate 之后切回 A，变换还开着。批处理在开始时有可停放的草稿时仍按 `end` 两边取消，和 M416 相同。

M413 之前（M397 起）所有入口都先结束全部模态编辑。现在按 Photoshop 的做法分两类。自由变换和 Edit ▸ Transform 的各种模式、变形、操控变形、透视变形、移除工具攒着的笔画、裁剪框、文字编辑、多边形套索的未闭合草稿和钢笔的开放子路径在 Photoshop 里都是文档上的待定编辑：切到别的文档再切回来，编辑还开着，可以继续拖、提交或取消。模糊画廊（Iris、Tilt-Shift、Field）和内容识别填充是占住整个窗口的工作区，开着时 Photoshop 不能激活别的文档，所以点标签被拒绝，提示用户先应用或取消。Photoshop 在这两个工作区里也禁用 File 菜单的新建、打开和关闭，M413 曾把这三条命令做成先取消工作区再执行，M418 改为禁用，M419 把复制、编辑智能对象内容、自动化命令和播放动作也改为禁用（上表）。Select and Mask 在 Photoshop 里同样占住整个窗口，M419 起按工作区处理。关闭文档时它的模态编辑随之结束；没在前台的文档关闭时，它停着的草稿直接丢掉，草稿在显示后端上的预览随会话一起销毁。

批处理要在每个文档上播放动作，动作里的命令看见开着的草稿会改变行为，所以批处理切到的文档两边的草稿都取消，和以前一样。M416 起批处理把文档作为参数传给动作的命令，只在开始时有草稿开着或停着时才逐个切换（§25.4）。Worker 重启后的替换不算切换：文档还是同一个，图层 id 也不变，所以草稿保留，用户可以继续提交或取消。

草稿停着时，它在文档上的预览（`display` 上的变换、滤镜场、隐藏的文字图层）留在那个文档的显示后端上，不需要重做。异步提交返回时可能已经换了文档：移除工具的提交完成后用 `patchDocUi` 只从发起提交的那个文档的笔画里删掉已提交的几笔，不碰当前文档的草稿。其他模态编辑在提交时同步清掉自己的草稿，不受影响。操控变形开始时异步读回的图层覆盖率也这样处理：读回后用 `patchDocUi` 只写进发起读取的那个文档的草稿（`PuppetSession.cover`），而且只在草稿仍在等同一个图层、同一个版本时写入。覆盖率随草稿停放和恢复，网格以覆盖率对象为键记在 `WeakMap` 里。M445 之前覆盖率和网格是只按图层 id 区分的模块变量，在另一个文档上开操控变形会换掉它，停着的草稿切回来时没有网格，提交什么也不做；Image ▸ Duplicate 复制了图层 id，原文档还会用副本的像素建网格（审计 N1，`actions/transform/puppet.test.ts`，`e2e/puppet-docs.ts`）。

切换工具（`setTool`，`actions/paint/text.ts`）只改顶层字段，也就是活动文档的草稿，停在别的文档上的草稿不受影响。M418 之前，在 B 上换了工具再回到 A 时，A 的多边形套索草稿和裁剪框虽然随切换回来了，但重新选回多边形套索或裁剪工具会经 `setTool` 清掉草稿、把裁剪框复位成整幅。现在 `setTool` 在所选工具不是当前工具、而活动文档的草稿正属于它时保留草稿：多边形草稿属于多边形套索（带 `magnetic` 的属于磁性套索），裁剪框属于裁剪工具。在草稿所在的文档上换工具时，草稿总是在换工具那一刻就被清掉，所以这条规则只对从别的文档带回来的草稿起作用；在同一个文档上换走再选回，草稿照旧被清掉，裁剪框照旧从整幅开始。带回来的草稿在选回它的工具之前不接这个工具的手势（多边形草稿和裁剪框都不在 `MODAL_GESTURES` 里），裁剪框也只在裁剪工具下显示；这时换成另一个工具，它和同一个文档上的草稿一样被清掉。

状态栏文字也跟着文档走（§4 的来源表）。离开 A 时，状态栏上若是 A 的消息就清掉，B 上不再显示 A 的提示或拒绝；A 有停放的模态编辑（`activeModal` 不为空）时，这条消息随草稿停进 A 的条目，切回 A 时重新显示。没有停放模态编辑的消息（例如一条拒绝提示）不再回来。应用的消息不受切换影响，和以前一样。移除工具的提交在切换之后才返回时，只清掉 A 停着的消息，不再清掉 B 的状态栏。

`actions/core/modal.ts` 在加载时用 `onDocumentSwitch` 把两个函数交给 `activeDocument.ts`：`end` 结束模态编辑，参数说是结束全部还是只结束拒绝切换的那几个；`editing` 判断旧文档是否还有模态编辑，决定状态栏消息是否停放。之所以反过来登记，是因为 `adopt` 所在的 `view.ts` 被选区、裁剪等模态编辑的模块引用，直接引用 `modal.ts` 会成环。

### 23.3 命令表的缓存（`ui/app/menus.ts` `commands`，`ui/app/commandCache.ts`）

菜单树兼作命令表：`commands()` 遍历整棵菜单树，得到带路径、快捷键和 `run` 的命令列表。快捷键分派（`menuShortcut`、`viewShortcut`）、右键菜单（`menuCommand`）和键盘快捷键对话框都调用它；以前每次调用都重建两棵树（一棵带用户覆盖的快捷键，一棵是默认值），每次按键至少一次，打开一次右键菜单要几十次。

现在 `commands()` 记住上一次的结果和它的输入，输入逐项相同（`Object.is`）时直接返回上一次的列表。输入是菜单树读到的全部状态：

| 输入 | 为什么要列出 |
|---|---|
| `store.state` | 每次 `store.set` 都换一个新对象，菜单里的大多数勾选和禁用都从这里读 |
| 活动文档对象和它的 `version` | `changed()` 时加一，覆盖图层、选区、通道的变化 |
| `snapshot`、`activeLayerId`、`maskTarget`、`selectedIds`、`historyCursor`、`view.flip` | 这些字段有的不经 `changed()` 就会改，单独比较 |
| `fadeTarget()` 的三个字段 | Fade 菜单项的文字和可用性取决于最后一步历史 |
| `canTransformAgain()`、`clipboardFull()`、`styleClipboardFull()`、`generatingFor()` | 动作模块里的模块级状态，不在 store 里 |
| 用户工作区的名字 | 存在 localStorage 里，Window ▸ Workspace 子菜单列出它们 |

菜单栏和 Search 对话框用的 `menus()` 不缓存，它们每次打开菜单才调用一次。以后菜单里读到新的模块级状态时，要把它加进 `commandCache.ts` 的 `commandInputs`，否则菜单项会停在旧状态。

M411 起缓存的值除了命令列表，还有一张从命令 id 到命令的表，`menuCommand(id)` 直接查这张表，不再按路径逐条比较。命令 id 与快捷键覆盖见 §27。

### 23.4 界面只经 `actions/index.ts` 调命令

`ui/` 里的文件只从 `actions/index.ts` 引入命令，`tools/check-layers.ts` 的例外表 `BARREL_BYPASS` 从 M397 起是空的。以前有 36 处直接引入具体模块（参考线、动作、恢复、导出、文字样式、工具预设等），现在这些函数和类型都由 `actions/index.ts` 转出；动作面板用的整组函数以命名空间 `macros` 转出。动作播放器 `actions/automate/macros.ts` 反过来要调用几十个命令，它直接从各个模块引入这些命令而不经 `index.ts`，否则 `index.ts`、`batch.ts`、`macros.ts` 会互相引用成环。

### 23.5 要栅格化的图层在对话框打开前就拒绝（`actions/core/pixelDialogs.ts`）

Match Color、Apply Image、Filter Gallery 和由 Worker 预览的滤镜对话框都改写当前图层的像素。文字图层、形状图层、填充图层没有可改的像素，Worker 收到这些命令时回 `INVALID_ARGUMENT … rasterize the type layer first`。以前对话框照常打开，预览发出后状态栏才显示这条原始错误。现在菜单项调用 `openPixelDialog(dialog)`，它先用 `guardLayer` 检查当前图层，不合格就给出与模糊画廊相同的拒绝提示（例如 “This type layer must be rasterized before using Match Color (Layer > Rasterize Type).”），对话框不打开。Photoshop 也是先拦下，再打开对话框。

| 命令 | 拒绝的图层 | 智能对象 |
|---|---|---|
| Match Color、Apply Image | 文字、形状、填充、智能对象 | 询问是否栅格化（M442 起，见下），因为 Worker 只改像素图层 |
| Filter Gallery 与 22 个 Worker 预览的滤镜对话框 | 文字、形状、填充 | 放行，滤镜成为智能滤镜（`guardLayer` 的 `smartFilters`） |

22 个滤镜对话框是 Camera Raw Filter、Lens Correction、Color Lookup、Shadows/Highlights、HDR Toning、Lens Blur、Radial Blur、Shape Blur、Smart Blur、Displace、Shear、Reduce Noise、Color Halftone、Mezzotint、Lighting Effects、Flame、Picture Frame、Tree、Smart Sharpen、Extrude、Oil Paint 和 De-Interlace，名单在 `pixelDialogs.ts` 的 `FILTERS` 里。Displace 在智能对象上仍由 Worker 拒绝（它还不能作为智能滤镜），这一条没有挪到页面上。编辑图层蒙版时（`maskTarget`）不拒绝，因为改的是蒙版。

**智能对象：询问栅格化（M442）。** 2026-12-06 外部审查报告 §3.4 / T03 要求照 Photoshop 拒绝直接改智能对象的像素，并把 Rasterize 作为单独、可撤销的一步给出。以前 `guardLayer` 遇到智能对象只在状态栏写一句拒绝。现在凡是 `guardLayer` 带 `text` 且不放行智能滤镜的命令（画笔类工具的笔画、填充、渐变、调整、上表的对话框等）遇到智能对象时，`askRasterizeSmart` 打开 `ui/dialogs/layer/rasterizeSmart.tsx`：标题 Dopame Prism，正文 “Could not complete your request because the smart object “<名字>” is not directly editable.”，下面一句说明栅格化后内容不能再编辑、链接智能对象的链接也不保留、Edit ▸ Undo 能找回智能对象；按钮 Rasterize 与 Cancel。

| 按钮 | 结果 |
|---|---|
| Rasterize | `rasterizeType(图层)` 提交 `layer.rasterize`，历史里是单独的一步；原来的笔画或命令不接着执行 |
| Cancel（Esc） | 什么都不做 |

链接智能对象（节点的 `smart.file.linked`）在属性面板里显示为 Linked Smart Object，写出链接的文件名并注明不可用；Layer ▸ Smart Objects ▸ Edit Contents 对它拒绝，说链接的文件不可用。Photoshop 的对话框措辞和按钮顺序没有对照过。

Calculations 和 Focus Area 不在名单里。它们读通道或合成图，不改当前图层，在文字图层上也能正常预览和完成；以前在它们的对话框里看到的 Worker 错误，是前一个对话框留在状态栏里的。

## 24. 页面源码的目录（M401）

M401 做完了审计第 7 节的第 14、16 步。菜单表按顶层菜单拆成文件，`actions/` 和 `ui/dialogs/` 按功能分子目录，`TempDoc` 移到会话层，滤镜库的参数表和线上类型移到 `model/`。这些提交都是纯搬移，命令、菜单和快捷键没有变化。

`actions/index.ts` 仍是界面调用命令的唯一入口，`model/types.ts` 仍转出全部线上类型，所以界面和大部分调用点的 import 没有改。新目录如下，文件数不含单元测试：

| 目录 | 放什么 | 文件 |
|---|---|---:|
| `ui/app/menus/` | 每个顶层菜单一个文件，从 `file.ts` 到 `help.ts` | 11 |
| `ui/app/menus/types.ts` | `MenuItem`、`MenuEntry` 和各菜单共用的状态 `menuContext()` | 1 |
| `actions/core/` | 命令共用的基础：`internal.ts`、`guard.ts`、模态注册表 `modal.ts`、`sessions.ts`、`activeDocument.ts`、视图 `view.ts`、`history.ts`、`appearance.ts`、`debug.ts`、`pixelDialogs.ts` | 10 |
| `actions/document/` | 新建、打开、保存、恢复整个文档，配置文件与校样，清理内存 | 6 |
| `actions/export/` | SVG、CSS、图像资源和颜色查找表的导出 | 4 |
| `actions/layers/` | 图层、蒙版、图层样式、智能对象与智能滤镜、画板、图层复合、剪贴板 | 10 |
| `actions/select/` | 选区、路径、参考线、标尺与注释 | 5 |
| `actions/paint/` | 绘画、画笔、颜色、填充、移除与修复、形状、文字与文字样式、工具预设 | 10 |
| `actions/image/` | 图像菜单的命令、调整、裁剪拉直 | 3 |
| `actions/filters/` | 滤镜命令、内容识别填充、液化、模糊画廊与三种模糊 | 7 |
| `actions/transform/` | 自由变换、变形、操控变形、透视变形 | 4 |
| `actions/automate/` | 动作播放器 `macros.ts`、批处理、图像处理器、联系表、载入堆栈、Photomerge、合并到 HDR、堆栈、数据组 | 9 |
| `session/tempDoc.ts` | 无界面的临时文档会话，批处理和合成类命令用它 | 1 |
| `ui/dialogs/file/` | 新建、恢复、文件简介、保存提示、存储副本 | 4 |
| `ui/dialogs/export/` | 导出为、导出图层、存储为 Web 所用格式、图层复合导出 | 4 |
| `ui/dialogs/automate/` | 批处理、图像处理器、联系表、Photomerge、合并到 HDR 等自动化对话框，以及 New Action | 10 |
| `ui/dialogs/edit/` | 填充、渐隐、配置文件、校样设置、清理、自动对齐、渐变编辑器、拾色器、搜索、画笔预设、工具预设 | 10 |
| `ui/dialogs/prefs/` | 首选项、颜色设置、键盘快捷键、工具栏、工作区 | 5 |
| `ui/dialogs/image/` | 调整、图像大小、模式转换、应用图像、计算、匹配颜色、分析 | 13 |
| `ui/dialogs/layer/` | 图层样式、缩放效果、全局光、蒙版、画板、去边、文字变形、智能滤镜的混合选项 | 10 |
| `ui/dialogs/select/` | 选区对话框、焦点区域、描边路径、通道选项 | 4 |
| `ui/dialogs/filters/` | 各滤镜对话框，M401 起也包括液化 | 15 |
| `model/filterGallery.ts` | 滤镜库 47 种效果的参数表 `EFFECTS`，纯数据 | 1 |
| `model/galleryArt.ts` | 滤镜库的值按键解码、Worker 参数与旧数据迁移（M425，§32） | 1 |
| `model/stepText.ts` | 动作面板步骤的说明文字，滤镜步骤只列交给 Worker 的参数（M429，§33.4） | 1 |
| `model/wire/` | 线上类型按主题分的六个文件，见 §5 | 6 |

`ui/dialogs/` 顶层只留三个共用文件：`frame.tsx` 是对话框外框，`index.tsx` 统一导出，`registry.tsx` 是对话框表。

以前写在面板文件里的四个对话框也移进了 `ui/dialogs/`。New Action 在 `ui/dialogs/automate/newAction.tsx`，New Brush 和 Define Brush 在 `ui/dialogs/edit/brushPresets.tsx`，New Tool Preset 在 `ui/dialogs/edit/toolPreset.tsx`。因此 `ui/dialogs/registry.tsx` 不再引入 `ui/panels/` 和 `ui/app/`。

GPU 显示引擎在 M404 拆开了：`render/gpu/engine.ts` 的 `DocGpu` 仍是唯一的入口，笔迹、前缀缓存、颜色与校样、自检、计时各搬进 `render/gpu/` 里的一个文件。M412 又把驻留、合成 pass、调整 LUT 和显示 pass 各搬进一个文件，`engine.ts` 从 1 053 行降到 664 行；M414 拆出选区纹理并让各部件共用一个宿主对象，降到 580 行。各文件放什么、怎样和 `DocGpu` 交互，见 [gpu.md](gpu.md) §1.1。

M415 把剩下的九个长文件拆到 600 行以内，`tools/check-rules.ts` 的 `LONG_FILES` 从此为空。各文件按职责拆成同目录的模块，私有状态跟着用它的方法走，原文件的导出不变：`widgets.tsx` 和 `model/ops.ts` 转出搬走的名字，所以引用它们的文件没有改。新文件如下：

| 原文件 | 新文件 | 放什么 |
|---|---|---|
| `render/cpu/display.ts` | `render/cpu/chunkPlane.ts` | `ChunkPlane`：块画布、锐利取样缓存、父级瓦片的放大 |
| `render/cpu/display.ts` | `render/cpu/strokes.ts` | `StrokePreview`：实时笔迹、等刷新的笔迹与重试定时器 |
| `render/cpu/display.ts` | `render/cpu/marks.ts` | `CpuMarks`：选区蚂蚁线、光标、参考线与标记画布 |
| `render/cpu/display.ts` | `render/cpu/checker.ts` | `drawUnder`：棋盘格位图与画板底色 |
| `render/gpu/atlas.ts` | `render/gpu/pagePool.ts` | `PagePool`：一个级别的页池 |
| `render/gpu/atlas.ts` | `render/gpu/atlasGeometry.ts` | 纸与级别的常量、瓦片几何 |
| `render/gpu/shaders/filter.ts` | `render/gpu/shaders/filterDistort.ts` | 滤镜里扭曲与镜头光晕的 WGSL 函数 |
| `model/ops.ts` | `model/opArgs.ts` | `OpArgs`：每个 op 的参数类型 |
| `ui/widgets/adjustControls.tsx` | `ui/widgets/adjustShared.tsx` | 共用的属性类型、直方图、取样按钮、参数滑块 |
| `ui/widgets/adjustControls.tsx` | `ui/widgets/adjustCurves.tsx` | 曲线 |
| `ui/widgets/adjustControls.tsx` | `ui/widgets/adjustLevels.tsx` | 色阶与三角滑块 |
| `ui/widgets/adjustControls.tsx` | `ui/widgets/adjustHue.tsx` | 色相 / 饱和度与色相条 |
| `ui/widgets/adjustControls.tsx` | `ui/widgets/adjustColor.tsx` | 黑白、色彩平衡、照片滤镜、通道混合器、可选颜色、渐变映射 |
| `ui/widgets/widgets.tsx` | `ui/widgets/icons.tsx` | 图标字形表与 `Icon` |
| `ui/widgets/widgets.tsx` | `ui/widgets/dropdown.tsx` | `Dropdown` |
| `ui/widgets/widgets.tsx` | `ui/widgets/panel.tsx` | `Panel`、`Section` 与记住的折叠和高度 |
| `ui/widgets/widgets.tsx` | `ui/widgets/fieldLabel.ts` | `Field` 提供、`Dropdown` 读取的标签上下文 |
| `ui/dialogs/layer/layerStyle.tsx` | `ui/dialogs/layer/styleFields.tsx` | 各效果页共用的小字段 |
| `ui/dialogs/layer/layerStyle.tsx` | `ui/dialogs/layer/blendIfSection.tsx` | Blend If 色带 |
| `ui/panels/layers.tsx` | `ui/panels/layerLocks.tsx` | 锁按钮与行尾的锁标 |
| `ui/panels/layers.tsx` | `ui/panels/layerSubRows.tsx` | 图层下方的效果行与智能滤镜行 |

## 25. 选项栏的工具组件、视口端口与命令的单元测试（M406）

M406 按 [TypeScript 审计](audit/2026-12-02_ts-audit.md) 第 7 节第 18、21、22 步整理了选项栏、命令层的视口全局量和命令层的测试。这些提交都不改行为。

### 25.1 选项栏按工具分组件（`ui/options/tools/`）

`ui/options/optionsBar.tsx` 以前是一个约 980 行的组件，50 个工具分支共用一个函数，订阅约 40 个状态切片，任何工具设置一变整条栏都重渲染。现在 `OptionsBody` 只订阅当前工具、当前模态编辑和 Select and Mask，自己画工具预设按钮，再按工具取选项组件。M406 时这是 `ui/options/tools/` 里的一张 `TOOL_OPTIONS` 表，M408 起改由工具描述对象的 `Options` 字段给出（§26），表带 `satisfies Record<ToolId, …>`，漏登记一个工具时 `tsc` 报错。

| 文件 | 工具 |
|---|---|
| `ui/options/tools/brush.tsx` | 画笔、铅笔、颜色替换、修复、污点修复、仿制与图案图章、历史记录画笔、橡皮擦 |
| `ui/options/tools/focus.tsx` | 模糊、锐化、涂抹（`FocusOptions`）；减淡、加深、海绵（`ToneOptions`） |
| `ui/options/tools/eraser.tsx` | 背景橡皮擦、魔术橡皮擦 |
| `ui/options/tools/retouch.tsx` | 移除、修补、内容感知移动、红眼 |
| `ui/options/tools/fill.tsx` | 油漆桶、渐变 |
| `ui/options/tools/select.tsx` | 选框与套索、对象选择、快速选择、魔棒 |
| `ui/options/tools/crop.tsx` | 裁剪、透视裁剪 |
| `ui/options/tools/path.tsx` | 钢笔类与路径选择类工具 |
| `ui/options/tools/type.tsx` | 四个文字工具 |
| `ui/options/tools/shape.tsx` | 六个形状工具、自定形状 |
| `ui/options/tools/annotate.tsx` | 注释、计数、颜色取样器、吸管 |
| `ui/options/tools/move.tsx` | 移动 |
| `ui/options/tools/view.tsx` | 抓手、旋转视图、缩放 |
| `ui/options/tools/common.tsx` | 共用的 Size、Hardness、Select and Mask 按钮、100% / Fit / Fill 三个按钮和组件参数类型 |

画板、标尺和混合器画笔沿用原来的 `artboardOptions.tsx`、`rulerOptions.tsx`、`mixerOptions.tsx`，由一个只负责量宽度的外壳包起来，外壳在 `ui/options/tools/measured.tsx`。

每个工具组件只订阅自己的切片，并且自己在每次渲染后调用 `onLayout`。这是 §11.4 溢出（»）规则的前提：标记只在量过之后才对，以前是 `OptionsBody` 因为订阅了所有切片而每次都重量，现在由真正改了内容的那个组件触发。文字工具的组件仍订阅当前文档，因为 `TypeOptions` 在选择器里读 `store.doc` 上的文字图层，以前靠父组件随文档重渲染才刷新。

切换工具时，同一个组件服务的工具之间（例如画笔和铅笔）保留组件实例，这和以前同一位置上的同一段 JSX 一样。

### 25.2 视口端口（`platform/viewport.ts`）

命令要知道视口的宽、高、设备像素比，并在改了显示内容后请求重画。以前这是 `actions/core/internal.ts` 里的一个可变对象 `viewport`，由 `ui/viewport/renderLoop.ts` 直接改字段，测试里无法替换。现在 `platform/viewport.ts` 定义接口和注入函数，和 `session/sessionEnv.ts` 是同一个模式：

| 导出 | 作用 |
|---|---|
| `ViewportPort` | `width`、`height`、`dpr`、`invalidate()` |
| `setViewport(port)` | 换上一个端口；渲染循环在挂载时注入自己的端口，测试注入假的 |
| `viewportPort()` | 取当前端口，渲染循环卸载时用它判断端口是不是自己的 |
| `viewport` | 转发到当前端口的对象，命令和界面照旧写 `viewport.invalidate()`、`viewport.dpr` |

渲染循环挂载时从上一个端口继承尺寸，量到新尺寸写进自己的端口；卸载时换上一个保留最后尺寸、`invalidate` 为空的端口。这与以前的行为相同：卸载后尺寸还在，重画请求被丢掉。`viewport.invalidate` 被取出来稍后再调用时，现在总是转到当前端口。

### 25.3 模态编辑实例里的状态

审计 §2.7 列出 `actions/` 里不属于任何文档的模块级变量。其中两组只在一个模态编辑开着时有意义，现在是实现 `ModalEdit` 的类的私有字段，`actions/core/modal.ts` 直接登记这两个实例：

| 实例 | 文件 | 收进来的状态 |
|---|---|---|
| `caFillEdit`（`ContentAwareFillEdit`） | `actions/filters/contentAwareFill.ts` | 自定义取样蒙版、取样叠加层的改动范围、是否显示过预览、上次的输出、画笔与填充设置（M421） |
| `removeEdit`（`RemoveEdit`） | `actions/paint/remove.ts` | 正在画的那一笔 |

原来导出的函数（`beginContentAwareFill`、`paintSample`、`beginRemoveStroke`、`commitRemove` 等）转发给实例，方法体就是原来的函数体，所以菜单、选项栏、手势和叠加层的调用都没有改。`commit` 和 `cancel` 写成箭头函数字段，取出来单独调用也绑定在实例上。

其余模块级变量还在原处。剪贴板、`Transform Again` 的上一次变换、未命名文档的计数本来就是应用级的；`toggleLastState` 的 `toggled` 记的是最后一次切换的文档和位置，改成按文档记会改变在两个文档之间来回切换时的结果，所以没有动。

M416 把审计 §2.7 列出的预览队列和预览 id 挂到文档会话上。`actions/core/docState.ts` 的 `docState(init)` 返回一个按会话取状态的函数，状态在第一次取时用 `init` 建出，存在以会话为键的 `WeakMap` 里，会话关闭后随它回收。会话层不认识这些状态，所以 `session/` 不用改。

| 状态 | 文件 | 以前 | 现在 |
|---|---|---|---|
| Worker 滤镜预览队列、取消计数 | `actions/filters/filters.ts` | `workerChain`、`cancels` | `previews(doc).worker`、`.cancels` |
| 智能滤镜编辑队列 | `actions/filters/filters.ts` | `editChain` | `previews(doc).edit` |
| Select and Mask 队列 | `actions/select/selection.ts` | `refineChain` | `refine(doc).chain` |
| 矢量蒙版的实时预览范围 | `actions/select/paths.ts` | `live` | `pathPreview(doc).live` |
| 曲率钢笔的提交队列 | `actions/select/paths.ts` | `curvatureChain` | `pathPreview(doc).curvature` |
| 蒙版与矢量蒙版属性的预览 id | `actions/layers/masks.ts` | `maskPreview`、`vectorPreview` | `amending(doc).mask`、`.vector` |
| 不透明度与填充滑块的预览 id | `actions/layers/layers.ts` | `livePreview` | `amending(doc).value` |

这些状态都不属于某个模态编辑：滤镜对话框、Select and Mask 和属性面板的滑块都不是 `ModalEdit`，钢笔的模态编辑只管开放子路径，而曲率队列和矢量蒙版预览在子路径结束后仍在用。所以它们挂在会话上，而不是像 §25.3 的两个实例那样挂在模态编辑上。

同一个文档里的先后与取消和以前相同：每个函数仍在原来的位置读、写同一个队列，只是队列从全局的变成这个文档的。不同之处只在两个文档之间。以前一个文档的预览要排在另一个文档还没跑完的预览后面，现在各排各的；以前在文档 A 上按 Esc 取消正在跑的任务，也会让文档 B 上等着的 `finishWorkerFilter` 放弃，现在只影响 A。每个队列项只作用在自己捕获的文档上，所以结果相同。Worker 重启后 `recoverOpenDocuments` 用新会话替换旧会话，`carryDocState(old, session)` 把旧会话的状态交给新会话，恢复后的预览仍排在旧队列后面，和全局队列时一样。

### 25.4 命令的文档参数

批处理和动作播放（`playSteps`）现在把当前文档显式传给命令。参数是可选的，默认值仍是 `store.doc`，所以菜单和快捷键的调用不变；这一步只改了动作步骤用到的这些命令：

| 命令 | 文件 |
|---|---|
| `newLayer`、`duplicateLayer`、`mergeVisible`、`stampVisible`、`flattenImage` | `actions/layers/layers.ts` |
| `applyAdjust`、`autoAdjust` | `actions/image/adjust.ts` |
| `selectionOp`、`selectAll`、`deselect`、`invertSelection`、`featherSelection` | `actions/select/selection.ts` |

M416 给其余的动作步骤也加上了文档参数，动作能录下的每一种步骤现在都作用在传入的文档上：

| 命令 | 文件 |
|---|---|
| `applyFilter`（第三个参数） | `actions/filters/filters.ts` |
| `resizeImage`、`resizeCanvas`、`rotateImage`、`trimImage`、`cropToSelection` | `actions/image/image.ts` |
| `fillWith` | `actions/paint/fill.ts` |
| `transformActiveLayer` | `actions/transform/transform.ts` |
| `assignProfile`、`convertProfile` | `actions/document/profiles.ts` |
| `newAdjustmentLayer`、`commitAdjustment`、`applyAdjustmentEdit`、`applyLayerStyle`、`deleteLayer`、`mergeDown`、`stampSelected` | `actions/layers/layers.ts` |

`playSteps(set, macro, steps, target?)` 的第四个参数是要播放的文档。不给时和以前一样，每一步开头取 `store.doc`；给了时每一步都用它，文档在播放中被关掉就停下并报告文档已关闭。旋转、裁切、按选区裁剪之后的适合窗口改为 `fit(doc)`，作用在命令的文档上，而不是提交返回时的前台文档。

批处理把每个文档传给 `playSteps`，不再逐个切到前台，前台文档在整个批处理中不变。只有两种情况仍要切换：

| 情况 | 为什么还要切到前台 | 做法 |
|---|---|---|
| 开始时有文档开着或停着模态编辑（`anyModalEdit`） | 以前的切换（`end`）会取消两边的草稿，取消命令只作用在前台文档上，所以整个批处理照旧逐个切换 | `setActiveDocument(id, …, { modals: 'end' })` |
| 删除图层这一步遇到的文档正在编辑带蒙版图层的蒙版 | `deleteLayer` 这时打开 Delete Mask 对话框，对话框作用在前台文档上 | 这一步之前切到前台，同上 |

菜单项的 `run` 都以无参数调用（`item.run?.()`、弹出菜单与搜索对话框的 `run()`），所以 `run: actions.cropToSelection`、`run: actions.mergeDown` 这样直接引用函数的菜单项不会把事件对象当成文档。

### 25.5 `actions/` 的单元测试

命令的单元测试用假的 `DocumentSession` 和假的 `ViewportPort`。假会话是一个只带被测命令读到的字段和方法的对象（`activeLayer`、`layers`、`snapshot`、`selection`、`dropPreview` 等），按 `DocumentSession` 类型强转后放进 `store.state.docs`；假端口用 `setViewport` 注入，数 `invalidate` 的调用次数，测试结束时换回原来的端口。

| 测试文件 | 测什么 |
|---|---|
| `platform/viewport.test.ts` | 端口注入、转发、取出的 `invalidate` 跟随当前端口 |
| `actions/core/guard.test.ts` | `guardLayer` 的拒绝顺序和提示：组、调整图层、隐藏、文字 / 形状 / 智能对象 / 填充、蒙版、通道与快速蒙版、锁定；M442 起智能对象打开栅格化询问（内嵌与链接各一项，滤镜蒙版与智能滤镜不问一项） |
| `actions/document/saveFlow.test.ts` | `runSave`：没有条目时直接写一次；Cancel 写 0 次；Replace 写预检过的同一份资源一次；Save a Copy 只写副本；取消副本选择器不写；写失败时报错，资源仍释放 |
| `actions/filters/blurGallery.test.ts` | 模糊画廊工厂：默认草稿、重画一次、250 ms 防抖、取消会停掉等待中的预览、文字图层的拒绝 |
| `actions/filters/contentAwareFill.test.ts` | `caFillEdit` 作为 `ModalEdit`：没有选区时拒绝、`activeModal` 取到同一个实例、自动与矩形取样范围、自定义蒙版与改动范围、只在预览过之后取消时丢掉预览；M421 加的两项见 §29.3 |
| `actions/paint/remove.test.ts` | `removeEdit`：正在画的一笔不算模态编辑、画完的草稿算、每笔重画一次、少于两个点的笔画被丢掉、每笔后移除提交一次 `stroke.remove`、正在画时不提交、文字图层的拒绝 |
| `actions/automate/documentParam.test.ts` | 带文档参数的命令作用在给定的文档上而不是前台文档；不带参数时仍作用在前台文档；M416 加上滤镜、图像与画布大小、旋转、裁切、裁剪、填充、变换、调整图层、图层样式、配置文件与其余图层步骤 |
| `actions/core/activeDocument.test.ts`（M413 重写） | 每个可停放的模态编辑切走再切回原样恢复、不调用取消；两个文档各有自己的草稿；模糊画廊和内容识别填充拒绝点标签、其他切换取消它们；关闭活动文档取消它的草稿并恢复下一个文档的；关闭后台文档丢掉它的条目；批处理两边取消、Worker 恢复保留；切换后返回的移除提交只改自己文档的笔画 |
| `actions/core/docState.test.ts`（M416） | 每个会话一份状态、只建一次；`carryDocState` 后新会话拿到同一份；不透明度、填充与蒙版属性滑块的预览只在自己的文档上合并成一步 |
| `state/docUi.test.ts`（M413） | `switchDocUi` 停放与恢复、空草稿不占条目、关闭的文档去掉条目，`patchDocUi`、`renameDocUi`；M418 加上状态栏消息的停放与恢复，标尺、取样点与仿制源随文档切换、清空后不占条目；M419 加上选中的参考线与注释随文档切换 |
| `actions/core/docStatus.test.ts`（M418） | 移除工具的提示随文档离开、切回时恢复；没有模态编辑的拒绝提示切换后清掉且不回来；停放的变换带着拒绝提示回来；应用的消息与 `'app'` 拒绝留在状态栏上；被应用的消息覆盖的提示不停放；切换后才返回的移除提交只清自己的消息 |
| `actions/paint/setTool.test.ts`（M418） | 在 B 上换工具不动 A 停着的多边形与裁剪框，回到 A 选回对应工具时恢复；磁性套索草稿只随磁性套索恢复；同一个文档上换工具仍清掉草稿、复位裁剪框；带回来的草稿遇到别的工具时清掉 |
| `actions/document/workspace.test.ts`（M418） | 四种工作区开着时新建、打开、关闭、全部关闭、关闭其他都拒绝，工作区与文档不变；没有工作区时照常关闭；M419 加上复制、编辑智能对象内容、裁剪并拉直、四个自动化命令、批处理与播放动作在 Field Blur 开着时拒绝且不碰文档，没有工作区时照常执行，Select and Mask 开着时切换、关闭与复制拒绝，Color Range 开着时点标签拒绝 |
| `ui/app/menus.test.ts`、`ui/app/canvasMenu.test.ts`（M418 的部分） | Field Blur 开着时 File 菜单的 New、Open、Close、Close All 禁用而 Save 不受影响；内容识别填充开着时标签菜单的 Close、Close Others 禁用；M419 加上 Image、Layer 与 File 菜单里会加入文档的八项 |
| `ui/tools/gestures.test.ts`（M418 的部分） | 在 A 上设的仿制源到 B 上不可用，B 上的仿制图章拒绝，回到 A 时源点还在 |

`actions/core/modal.test.ts` 和 `actions/core/pixelDialogs.test.ts` 在 M397 已有，没有重复。

## 26. 工具描述对象（M408）

M408 按 [TypeScript 审计](audit/2026-12-02_ts-audit.md) §2.3 与第 7 节第 23 步，把一个工具的手势、选项组件和设置键收进一个描述对象。以前这些知识分在四处：`ui/viewport/gestures/index.ts` 里约 45 行 `if (active === '…')`，`ui/options/tools/` 的 `TOOL_OPTIONS` 表，`state/store.ts` 的 `TOOL_GROUPS` 加一条正则兜底，以及新建工具预设对话框里一份能包含颜色的工具名单。现在每个工具在 `ui/tools/` 里有一个 `ToolDescriptor`，表 `TOOL_DESCRIPTORS`（`ui/tools/index.ts`）带 `satisfies Record<ToolId, ToolDescriptor>`，漏登记一个工具时 `tsc` 报错。迁移逐组进行，每组一个提交，全部不改行为。

### 26.1 描述对象的字段

| 字段 | 含义 | 使用方 |
|---|---|---|
| `id` | 工具 id，与表里的键相同 | 单元测试 |
| `gesture` | 在画布上按下时开始的手势，返回 `Gesture` 或 `null` | `ui/viewport/gestures/index.ts` 的 `begin` |
| `Options` | 选项栏组件 | `ui/options/optionsBar.tsx` 的 `OptionsBody` |
| `settings` | Reset Tool 复位、新建工具预设保存的状态键 | `ui/tools/index.ts` 的 `resetTool`、`saveToolPreset` |
| `presetColor` | 新建工具预设时能否勾选 Include Color | `ui/dialogs/edit/toolPreset.tsx` |
| `priority` | 手势在 `begin` 里排在哪一步：`beforeSelectMask` 排在 Select and Mask 之前，`beforeModal` 排在模态编辑之前，`normal` 在最后查表（M412） | `ui/viewport/gestures/index.ts` 的 `begin` |
| `label` | 工具名，工具栏提示、搜索、工具预设里显示（M416） | `ui/app/toolDefs.ts` 的 `TOOLS` 与 `GROUPS` |
| `icon` | 工具栏图标（M416） | `ui/app/toolbar.tsx` |
| `key` | 单字母快捷键，空字符串表示没有（M416） | `ui/app/toolDefs.ts` 的 `toolForKey` |
| `cursor` | 画布上的 CSS 光标，`none` 表示画笔轮廓（M416） | `ui/viewport/viewport.tsx` |
| `canvasMenu` | 右键菜单的工具分组：`view` 给缩放与视图项，`brush` 给画笔选取器，`select` 在默认菜单前加 Select All 与 Reselect，`plain` 只有默认菜单（M416） | `ui/app/canvasMenu.tsx` 的 `canvasMenuFor` |

`ui/tools/descriptor.ts` 的 `tools(ids, gesture, Options, settings, presetColor, priority)` 给一组共用同样内容的工具生成描述对象，`priority` 缺省为 `normal`。后五个字段每个工具各不相同，写在 `ui/tools/faces.ts` 的 `TOOL_FACES` 里，表带 `satisfies Record<ToolId, ToolFace>`，`tools` 按 id 把它们并进描述对象。同一个选项组件服务多个工具时，各描述对象引用的是同一个组件，所以在这些工具之间切换时选项栏的组件实例保留，和 M406 相同。

### 26.2 手势分派

```mermaid
flowchart TB
  down["指针按下"]
  pre["begin 的前置规则"]
  modal["MODAL_GESTURES"]
  table["TOOL_DESCRIPTORS"]
  group["ui/tools/ 的组文件"]
  fn["ui/viewport/gestures/ 的手势函数"]
  down --> pre
  pre --> modal
  pre --> table
  table --> group
  group --> fn
```

`begin` 在查表之前仍按原来的顺序处理不属于某个工具的规则：

| 顺序 | 条件 | 手势 |
|---|---|---|
| 1 | 调整对话框的取样模式 | `adjustPick` |
| 2 | 色彩范围或替换颜色对话框开着 | `sampleColorRange` |
| 3 | 领头的描述对象的 `priority` 是 `beforeSelectMask` | 它的 `gesture` |
| 4 | Select and Mask 开着，且当前工具不是缩放 | `selectMaskStroke` |
| 5 | 领头的描述对象的 `priority` 是 `beforeModal` | 它的 `gesture` |
| 6 | 有登记了手势的模态编辑 | `MODAL_GESTURES` |
| 7 | 其余情况 | 领头的描述对象的 `gesture` |

领头的描述对象是 `TOOL_DESCRIPTORS[e.button === 1 ? 'hand' : active]`：中键按下时是抓手，否则是当前工具，按住空格时 `active` 已经是抓手。M412 之前第 3、5 行写的是 `active === 'hand' || e.button === 1` 和 `active === 'rotateView'`，直接调 `pan` 和 `rotateViewGesture`。现在两条规则查表，只有抓手（`beforeSelectMask`）和旋转视图（`beforeModal`）不是 `normal`，所以先后顺序和以前相同：

| 输入 | Select and Mask 开着 | 自由变换等模态编辑开着 | 都不开 |
|---|---|---|---|
| 抓手工具、空格、中键 | 平移 | 平移 | 平移 |
| 旋转视图工具 | Select and Mask 的笔画 | 旋转视图 | 旋转视图 |
| 缩放工具 | 模态编辑或缩放 | 模态编辑 | 缩放 |
| 其余工具 | Select and Mask 的笔画 | 模态编辑 | 工具的手势 |

移动工具和画笔类工具以前共用 if 链之后的一段尾巴：取消选中的参考线，读当前图层，跑 `paintGuard`，再开始移动或笔画。这段尾巴现在在 `ui/tools/move.ts` 的 `move` 和 `ui/tools/paint.ts` 的 `strokeWith(tool, toning)` 里，顺序不变。

| 文件 | 工具 |
|---|---|
| `ui/tools/move.ts` | 移动、画板 |
| `ui/tools/select.ts` | 选框、单行与单列选框、套索、多边形与磁性套索、对象选择、快速选择、魔棒 |
| `ui/tools/paint.ts` | 画笔、铅笔、颜色替换、混合器画笔、仿制与图案图章、历史记录画笔、橡皮擦、背景橡皮擦、减淡、加深、海绵、模糊、锐化、涂抹 |
| `ui/tools/retouch.ts` | 污点修复、修复画笔、移除、修补、内容感知移动、红眼 |
| `ui/tools/fill.ts` | 油漆桶、渐变、魔术橡皮擦 |
| `ui/tools/crop.ts` | 裁剪、透视裁剪 |
| `ui/tools/type.ts` | 四个文字工具 |
| `ui/tools/shape.ts` | 钢笔类与路径选择类工具、六个形状工具、自定形状 |
| `ui/tools/view.ts` | 抓手、旋转视图、缩放 |
| `ui/tools/annotate.ts` | 吸管、颜色取样器、标尺、注释、计数 |

### 26.3 设置键与工具预设

设置键放在界面层，因为只有界面调用 Reset Tool 和新建工具预设。`state/store.ts` 的 `resetToolSettings(keys)` 和 `actions/paint/toolPresets.ts` 的 `createToolPreset(name, includeColor, keys)` 改为接收键；不带参数的 `resetToolSettings()` 是 Reset All Tools。应用预设（`applyToolPreset`）不查描述对象，它写回预设里存下的键，所以 `localStorage` 里已有的预设照旧可用。

每个工具的键与删掉的 `toolSettingKeys` 给出的结果逐个相同，包括兜底规则的结果：

| 工具 | 键 | 来源 |
|---|---|---|
| 画板、透视裁剪、钢笔与路径类、文字、注释、计数、标尺、抓手、旋转视图等 | `brush` | 不在 `TOOL_GROUPS` 里的工具都落到 `['brush']` |
| 椭圆形状、多边形形状 | `select` | 正则 `/marquee\|lasso\|polygon\|ellipse/i` 也匹配了这两个形状工具 |

这两条看起来不合理，但改掉会改变 Reset Tool 复位的内容和新存的预设，属于行为改动，要单独提交。

### 26.4 名称、图标、快捷键、光标与右键菜单（M416）

M416 把剩下的三处工具知识收进描述对象，一个工具从此只在 `TOOL_FACES` 的一行里描述：

| 知识 | M416 以前 | 现在 |
|---|---|---|
| 图标、名称、快捷键 | `ui/app/toolDefs.ts` 的 `T` 表 | `TOOL_FACES` 的 `icon`、`label`、`key` |
| 光标 | `ui/viewport/input.ts` 的 `CURSORS` | `TOOL_FACES` 的 `cursor` |
| 右键菜单的工具分组 | `ui/app/canvasMenu.tsx` 的 `SELECT_TOOLS`、`TONING_TOOLS`、`VIEW_TOOLS` 与 `isBrushTool` | `TOOL_FACES` 的 `canvasMenu` |

`TOOL_FACES` 的行序就是以前 `T` 表的顺序，`toolDefs.ts` 的 `TOOLS` 按这个顺序列出描述对象，所以搜索、工具预设面板和新建预设对话框里工具的先后不变。`GROUPS` 仍在 `toolDefs.ts` 里，它引用描述对象，决定工具栏怎样分组和排列，这是工具栏的布局，不属于某个工具。

还在描述对象之外的只有一项：笔的橡皮擦端换成橡皮擦的工具范围，仍是 `ui/viewport/gestures/index.ts` 里的 `isBrushTool` 判断加六个调色工具，它和右键菜单的 `brush` 分组差了混合器画笔与背景橡皮擦，合并会改变行为。

### 26.5 单元测试

| 测试文件 | 测什么 |
|---|---|
| `ui/tools/faces.test.ts`（M416） | 每个工具的图标、名称、快捷键与以前的 `T` 表逐行相同且顺序相同；光标与以前的 `CURSORS` 相同；右键菜单分组与以前的三组工具加 `isBrushTool` 得出的相同 |
| `ui/tools/index.test.ts` | 65 个工具每个都有描述对象且登记在自己的 id 下；设置键、选项组件和 Include Color 规则与迁移前的 `toolSettingKeys`、`TOOL_OPTIONS`、对话框名单逐个相同 |
| `ui/tools/gestures.test.ts` | 用假会话和假 `ViewportPort` 跑描述对象的手势：仿制图章 Option 点按设置取样点、没有取样点时仿制图章与修复画笔拒绝、调色类工具与混合器画笔在蒙版上拒绝、缩放工具点按放大、Option 点按与 Zoom Out 设置缩小；`begin` 的先后顺序：把每个描述对象的手势换成带标记的假手势，在 Select and Mask、自由变换、裁剪框开着时按下抓手、空格、中键、旋转视图、缩放和画笔，看哪一步接住（M412） |

## 27. 稳定命令 id 与快捷键覆盖的迁移（M411）

M411 按 [TypeScript 审计](audit/2026-12-02_ts-audit.md) §2.5 第 3 步与第 7 节第 24 步，给每条菜单命令一个与文字无关的 id。以前命令的身份是标签路径，例如 `Edit>Transform>Scale`，右键菜单、对话框下的缩放快捷键和用户改过的快捷键都按路径找命令。菜单改一个字、换一个位置，或者标签随状态变化，这些引用就静默失效。

### 27.1 id 的写法

id 写在菜单项旁边，由顶层菜单、子菜单和命令三段组成，每段是 camelCase。id 定下以后不随标签改动，菜单改名时只改 `label`。

| 情况 | 例子 | 规则 |
|---|---|---|
| 固定标签 | `edit.transform.scale`、`filter.blur.gaussianBlur` | 按 M411 时的路径逐段转成 camelCase，`…` 去掉，`%` 写作 `Percent`，`&` 写作 `and` |
| 顶层的 Panel Menus | `panels.channels.red` | 顶层一段写作 `panels` |
| 标签随状态变化 | `edit.fade`、`layer.mergeDown`、`filter.lastFilter`、`layer.layerMask.toggleEnabled` | 一条命令一个 id，取默认状态下的标签或命令的作用 |
| 由数据生成的一组 | `layer.newAdjustmentLayer.hue_saturation`、`view.show.grid`、`window.layers`、`window.workspace.apply.Painting` | 最后一段是数据里的键：调整种类、样式页、扩展项、面板 id、工作区名 |
| 产品名 | `help.about` | 不把会改的名字写进 id |

`MenuItem` 的类型规定有 `run` 的菜单项必须有 `id`，没有 `run` 的子菜单不能有，所以漏写 id 时 `tsc` 报错。图层面板菜单与 Layer ▸ Layer Style 共用的样式管理项在 `ui/panels/layerMenus.tsx` 里，它们也带 id。

### 27.2 查找

```mermaid
flowchart TB
  files["ui/app/menus/*.ts<br/>菜单项带 id"]
  cache["commandCache.ts<br/>列表与 id 表"]
  keys["menuShortcut<br/>viewShortcut"]
  canvas["canvasMenu.tsx<br/>menuCommand(id)"]
  dialog["快捷键对话框"]
  files --> cache
  cache --> keys
  cache --> canvas
  cache --> dialog
```

| 使用方 | 以前按什么找 | 现在按什么找 |
|---|---|---|
| 右键菜单的 40 处 `fromMenu` | 标签路径 | 命令 id |
| 对话框下的四条缩放命令 `VIEW_COMMANDS`（`ui/hooks/dialogNav.ts`） | 标签路径 | 命令 id |
| 用户改过的快捷键（`store.state.shortcuts`） | 标签路径 | 命令 id |
| 键盘快捷键对话框的行与草稿 | 标签路径 | 命令 id |

### 27.3 快捷键覆盖的存储

| 键 | 格式 | 谁写 |
|---|---|---|
| `dopame.shortcuts.v2` | `{ "version": 2, "keys": { id: 组合键 }, "unmapped": { 旧路径: 组合键 } }` | M411 起的版本 |
| `dopame.shortcuts` | `{ 标签路径: 组合键 }` | M411 以前的版本；M411 起只读，不改也不删 |

组合键为空字符串表示用户去掉了这条命令的默认快捷键，迁移照原样保留。`ui/app/shortcutOverrides.ts` 的 `loadShortcutOverrides` 先读新键，有就直接用；没有新键而旧键在时迁移一次，写出新键，以后的启动不再读旧键。旧键至少保留一个版本，像动作的旧键 `dopame-ps.actions.v1` 一样，所以回到旧版本时旧的覆盖仍在，只是看不到之后改的内容。

### 27.4 旧路径怎样对上 id

`migrateShortcuts(legacy, ids)` 按下面的顺序给每条旧路径找 id，第一条命中的生效。`ids` 是启动时 `commands()` 给出的路径到 id 的表，那时没有打开的文档，所以标签都是默认状态下的写法。

| 顺序 | 规则 | 例子 |
|---|---|---|
| 1 | 现在的路径 | `File>New…` → `file.new` |
| 2 | 改过名的路径与随状态变化的标签，`RENAMED` 表 | `Help>About Dopame PS` → `help.about`；`View>Snap to Grid` → `view.snapTo.grid`；`Layer>Merge Layers` → `layer.mergeDown` |
| 3 | 换了上级菜单名的子菜单，`MOVED` 表 | `Layer>Align Layers to Selection>Left Edges` → `layer.align.leftEdges` |
| 4 | 标签里带变量的命令，`PREFIXES` 表 | `Edit>Fade Select All…` → `edit.fade`；`Window>Workspace>Reset Painting` → `window.workspace.reset` |
| 5 | Filter 顶部的上次滤镜，标签是某个滤镜名 | `Filter>Gaussian Blur` → `filter.lastFilter` |

两条旧路径对上同一个 id 时，现在的路径优先，另一条不应用。以前同一条命令在不同状态下可以各有一个组合键（例如 Merge Down 与 Merge Layers），id 只能有一个，所以这种情况也算对不上。

对不上的条目不丢：它们存进新键的 `unmapped`，每次启动在控制台写一条 `[shortcuts]` 警告，键盘快捷键对话框顶部也用警告色列出它们和原来的组合键。点 Dismiss 清空 `unmapped`，同时去掉 `keys` 里已经没有对应命令的 id。

### 27.5 其他按路径存的数据

| 数据 | 存储键 | 是否引用菜单路径 |
|---|---|---|
| 动作 | `dopame-prism.actions.v1` | 否：动作的每一步存的是命令种类和参数（`MacroCommand`），不是菜单路径，无需迁移 |
| Search 对话框 | 无 | 不存历史，每次打开从 `menus()` 现取 |
| 工具栏自定义 | `dopame.toolbar.extras` | 否：存工具 id |
| 工作区 | `dopame.workspaces`、`dopame.workspace` | 否：存面板开关与标签页 |

### 27.6 单元测试

| 测试文件 | 测什么 |
|---|---|
| `ui/app/menus.test.ts` | 441 条命令都有 id，id 合乎写法且互不相同；`menuCommand` 按 id 找到每一条命令，旧路径找不到 |
| `ui/app/canvasMenu.test.ts` | 右键菜单里每个 `fromMenu` 的 id 都对得上命令 |
| `ui/app/shortcutOverrides.test.ts` | 一份 15 条的旧 `dopame.shortcuts`（含改名、移动、标签带变量、上次滤镜、重复和已删除的命令）迁移后得到预期的 id 表和 3 条对不上的条目；载入写出新键、保留旧键、只警告一次，第二次启动只读新键；保存保留 `unmapped` 直到 Dismiss；按 id 的覆盖出现在命令列表和菜单栏 |

## 28. 字符与段落面板的深度（M420）

字符面板和段落面板补齐 Photoshop 的字偶距、缩放、大小写、上下标、OpenType 特性、缩进与段距。字段的含义和排版做法在 Worker 一侧（native §6.94，protocol §5.10），页面只负责三件事：把字段放进 run 或层，在面板上显示和修改它们，把它们写进文字样式与 Copy CSS。

```
ui/panels/type.tsx           CharacterPage / ParagraphPage / TypePanel（面板菜单）
  └─ ui/panels/typeControls.tsx   KerningField · StyleToggles · OpenTypeToggles · characterMenu · RESET_CHARACTER
actions/paint/text.ts        splitCharacterPatch · styleText（插入点前的那一对）· beginText（默认值）
actions/paint/textStyles.ts  字符样式 / 段落样式带上新字段
actions/export/copyCss.ts    typeFeatureCss
model/textRuns.ts            RUN_KEYS · PARAGRAPH_KEYS · baseStyle · strip · scaleText
model/wire/text.ts           TextCharacter · TextRun · TextParagraph · TextSpec
paint/text.ts                fontFeatures（按字体缓存 text.layout 的 features）
state/slices/tools.ts        typeSettings.character · typeSettings.paragraph
```

### 28.1 run 的折叠

`RUN_KEYS` 有 25 个字段，比 M381 多出 `kerning`、`h_scale`、`v_scale`、`caps`、`position` 和十个 OpenType 开关。`baseStyle(spec)` 是层上所有字符字段加上字体、字号、颜色和字距，所以层上的字符缺省（例如从文字工具默认值来的 Small Caps）也算基础样式。`strip` 去掉 run 里与层相同的值，层上没有这个字段时去掉等于缺省值的值。缺省值表 `RUN_DEFAULTS` 不导出，其中 `ligatures` 没有缺省：未设表示“跟着字距走”（protocol §5.10），显式的 `true` 与 `false` 都要留下。`scaleText`（Free Transform 等比缩放文字）同样缩放五个段落字段。

### 28.2 面板

| 位置 | 控件 | 写入 |
|---|---|---|
| 字符 · 第三行 | 字偶距下拉框 Metrics / Optical / Manual 与数值框（‰ em） | `kerning`：`"metrics"`、`"optical"` 或数字；选 Manual 时写 0 |
| 字符 · 第五行 | 垂直缩放、水平缩放（%） | `v_scale`、`h_scale` |
| 字符 · 样式按钮 | 仿粗体、仿斜体、全部大写、小型大写、上标、下标、下划线、删除线 | 布尔字段与 `caps`、`position`；两个大小写按钮互斥，上标与下标互斥 |
| 字符 · OpenType 按钮 | fi、ơ、st、A、aa、T、1ˢᵗ、½ | `ligatures`、`contextual`、`dligatures`、`swash`、`stylistic`、`titling`、`ordinals`、`fractions` |
| 面板菜单（字符页） | 全部样式项、全部 OpenType 项（含 Oldstyle）、Reset Character | 同上；Reset 写 `RESET_CHARACTER` |
| 段落 · 间距 | 左缩进、右缩进、首行缩进、段前、段后（px；竖排时提示是上 / 下缩进） | `indent_left`、`indent_right`、`indent_first`、`space_before`、`space_after` |
| 面板菜单（段落页） | Reset Paragraph | 五个段落字段归 0，左对齐，关掉两端对齐 |

OpenType 按钮在字体没有这个特性时变暗并在提示里写 “(not in this font)”，已经打开的不变暗，这样能关掉。字体有哪些特性来自 `text.layout` 回复的 `features`（`paint/text.ts` `fontFeatures` 每个字体问一次，失败时不缓存）。

编辑中插入点没有选字、补丁只有数值 `kerning` 时，`styleText` 改插入点前一个字符的 run，也就是 Photoshop 在两个字符之间设字偶距的位置（数值加在前一个字符之后）。面板的字偶距值相应地读插入点前那个字符。没有文字在编辑、也没有选中文字图层时，字符和段落的新字段存进 `typeSettings.character` / `typeSettings.paragraph`，`beginText` 把它们带进下一段新文字。

### 28.3 样式与 CSS

字符样式记下选区起点处的全部字符字段，段落样式记下五个段落字段，应用样式时照常走 run 的折叠。Copy CSS 按第一个字符的字段输出 `text-transform: uppercase`、`font-variant-caps: small-caps`、上下标的 `vertical-align` 与 58.3 % 字号、`font-kerning: none`、`font-feature-settings`、`text-indent` 和左右 `padding`。水平 / 垂直缩放与视觉字偶距没有对应的 CSS，不输出。

### 28.4 单元测试

| 测试文件 | 测什么 |
|---|---|
| `model/textRuns.test.ts`（新增 3 个，另一个加一项） | 等于缺省值的字段从 run 里去掉；显式的 `ligatures: true` 与 `false` 都留下；层上有字符缺省时 run 只留不同的值；`scaleText` 缩放缩进与段距 |

## 29. 内容识别填充工作区、内容识别修补与移动（M421）

M421 之前内容识别填充只能平移匹配（native §6.44），工作区里只有选项栏上的取样区域、画笔和输出；修补工具只有正常模式，内容识别移动没有结构与颜色。M421 在 Worker 上加了旋转、缩放、镜像和颜色适配（native §6.44.1）与内容识别修补（§6.44.2），页面把它们接到 Photoshop 的同名控件上。

### 29.1 内容识别填充的面板

`ui/overlays/contentAwareFill.tsx` 在画绿色取样叠加层的同时挂上 `ui/overlays/contentAwareFillPanel.tsx`。面板停在画布区右上角，三节用 `Section` 收放，下面一排是 Preview、Cancel、OK。选项栏（`ui/options/modalOptions.tsx`）的取样区域、画笔、输出和预览按钮照旧，两处改的是同一份 `caFill`。

| 节 | 控件 | `caFill` 字段 | 进 `fill.content_aware` 的键 |
|---|---|---|---|
| Sampling Area Options | Area（Auto / Rectangular / Custom）、Brush | `sampling`、`brush` | `sample` 蒙版；画出的范围超出默认时加 `context` |
| Fill Settings | Color Adaptation（None / Default / High / Very High） | `color` | `color`，Default 时不写 |
| Fill Settings | Rotation Adaptation（None / Low / Medium / High / Full） | `rotation` | `rotation`，None 时不写 |
| Fill Settings | Scale、Mirror | `scale`、`mirror` | `scale`、`mirror`，关着时不写 |
| Output Settings | Output To（Current Layer / New Layer） | `output` | `output` |

填充设置都在默认值时，op 和 M421 之前一样，Worker 也走原来的路径，所以旧日志重放的结果不变。预览显示过之后，改动填充设置会立刻重新预览，不用再按 Preview；只改取样区域或画笔时不重新预览，免得每画一笔就跑一次。`caFillEdit` 记住上次的输出、画笔和四项填充设置，下次打开从它们开始；取样区域每次从 Auto 开始，因为它跟着选区走。

画布区的 `pointerdown` 由 `ui/viewport/viewport.tsx` 的 `canvas-wrap` 统一接走，落在带 `canvas-panel` 类的元素里时直接返回，所以面板里的下拉框、勾选框和按钮照常工作。最初的做法是在面板上停止 `pointerdown` 的冒泡，结果 React 在根节点上的监听也收不到，下拉框打不开，这是运行验证时发现的。

自定取样区域可以画在离选区很远的地方，而 Worker 只在选区外扩 `context` 的工作区里取样，默认是 `max(64, 选区较长边)`。`fillEdit` 找出蒙版里离选区最远的取样像素，超出默认值时把这个距离作为 `context` 发出。没有这一步时，画在远处的取样区域整个落在工作区外面，填充等于没有取样限制。

### 29.2 修补与内容识别移动

`state/slices/paint.ts` 里 `patch` 是 `{kind, mode, structure, color}`，`caMove` 是 `{mode, structure, color}`，结构默认 4、颜色默认 0，与 Photoshop 的默认值相同。选项栏（`ui/options/tools/retouch.tsx`）的修补工具先是 Patch 下拉框，正常时显示源 / 目标，内容识别时显示 Structure 和 Color 两个滑块；内容识别移动在模式后面显示同样的两个滑块。

| 命令 | 一个事务里的 op |
|---|---|
| 修补，正常 | `patch.apply {dx, dy, mode}`，目标模式再加 `selection.translate` |
| 修补，内容识别 | `patch.apply {dx, dy, mode: "content_aware", structure, color, seed}` |
| 内容识别移动，移动 | `selection.translate(d)`，`patch.apply`（内容识别，偏移 −d），`selection.translate(−d)`，`fill.content_aware`，`selection.translate(d)` |
| 内容识别移动，扩展 | `selection.translate(d)`，`patch.apply`（内容识别，偏移 −d） |

内容识别移动先把选区移到放下的位置，再让修补从原处取样，物体就按结构与颜色融进新位置；移动模式随后回到原处填掉留下的洞，最后选区停在新位置上，和 Photoshop 一样。M421 之前这里用的是目标模式的修复解算，物体边缘按修复画笔融合，没有结构与颜色可调。

### 29.3 单元测试

| 测试文件 | 测什么 |
|---|---|
| `actions/filters/contentAwareFill.test.ts`（新增 2 个） | 填充设置只在非默认时进 op，预览过之后改设置重新预览、改画笔不重新预览，下次打开沿用设置；画到默认范围以外的取样区域让 op 带上 `context` |
| `actions/paint/retouch.test.ts`（新增） | 内容识别修补发一个带结构与颜色的 `patch.apply`；内容识别移动两种模式的 op 与先后 |

## 30. 变形网格、操控变形与内容识别缩放的选项（M422）

Warp、Puppet Warp 和 Content-Aware Scale 补齐 Photoshop 选项栏上的设置。网格的数学和三角网都在页面里，Worker 只多认几个参数：Warp 的网格走 `layer.warp` 的 `cols` / `rows` / `us` / `vs`（protocol §5.5.1），操控变形仍提交 `filter.liquify`，内容识别缩放多 `amount`、`protect`、`skin`（protocol §5.5.2）。

```
ui/options/modalOptions.tsx    WarpOptions · PuppetWarpOptions · ContentAwareFields
ui/viewport/gestures/navigate.ts   warpGesture · puppetGesture
ui/overlays/warp.tsx · puppet.tsx  网格线、锚点与手柄 · 三角网、图钉与旋转圈
actions/transform/warp.ts      beginWarp · setWarpStyle · setWarpGrid · splitWarp · commitWarp
actions/transform/puppet.ts    beginPuppetWarp · setPuppetSettings · setPuppetPinAngle · commitPuppetWarp
actions/transform/transform.ts setContentAwareScale · contentAwareArgs
model/geometry/warp.ts         WarpMesh · identityMesh · meshPoint · meshInverse · dragSurface · splitMesh
model/geometry/warpFit.ts      fitMesh · styleMesh · regrid · bendAfterDrag
model/geometry/puppet.ts       Pin · PuppetSettings · mlsMap · pinHandles
model/geometry/puppetMesh.ts   buildPuppetMesh · geodesic · deformMesh · meshField
render/gpu/warpGrid.ts         warpGridWeights（kind 37 的网格布局，gpu §6）
```

### 30.1 Warp 网格

`WarpMesh` 是列数、行数、源分隔 `us` / `vs` 和 `(3·cols+1) × (3·rows+1)` 个控制点。第 (i, j) 块是从格子点 (3i, 3j) 开始的 4 × 4 个点，相邻块共用边上的点，所以曲面在块之间连续。`meshPoint(mesh, s, t)` 先找 s、t 落在哪一块，再在块里算 Bernstein 和；`meshInverse` 按行优先的顺序在包围盒包含该点的块里做牛顿迭代，顺序与 Worker 和 GPU 相同。

`WarpSession` 记下用户选的网格（`grid` 为 `'default'`、3、4、5 或 `'custom'`，加上 `cols` / `rows`）、当前的曲面、样式、选中的锚点和拆分模式。用户网格与曲面可以不同：选样式后，曲面是拟合出来的更细的网格，用户网格只决定画在画布上的线。

| 操作 | 函数 | 结果 |
|---|---|---|
| 选网格 | `setWarpGrid` | 恒等网格直接换密度；改过的自由网格用 `regrid` 拟合到新密度，形状尽量不变；样式按新密度重新拟合 |
| 拆分 | `splitWarp` | `splitMesh` 用 de Casteljau 在点击处把一列、一行或两者一分为二，曲面逐点不变，用户网格变成拆分后的网格，样式变成 Custom |
| 选样式、改 Bend / H / V / 方向 | `setWarpStyle` | `styleMesh` 拟合 `warpMapper`（`model/geometry/warpStyles.ts`，与变形文字共用） |
| 在样式上拖动 | `warpGesture` | 拖弯曲手柄时用 `bendAfterDrag` 改 Bend；拖网格或锚点时样式变成 Custom，曲面保留 |
| 自由网格上拖动 | `dragNode` / `dragSurface` | 锚点连同它的手柄一起移动；在曲面内拖动时按 Bernstein 权重最小范数地移动所在块的控制点 |

`styleMesh` 先在用户网格上做可分离的最小二乘拟合（每块每个方向 8 个样本），误差大于 0.4 px 就按 `sqrt(误差 / 0.4)` 加密，最多 32 × 32 块。平滑的样式在用户网格上就够了；Twist 和 Fisheye 的映射有折点，会加密到 30 块左右，这时在 1920 px 宽的框上仍有约 2 px 的误差。

### 30.2 操控变形

`beginPuppetWarp` 读图层在最大边不超过 1024 px 的级别上的像素，作为覆盖范围。`puppetMesh` 按浓度和扩展建三角网并缓存，`puppetDeformed` 按模式和图钉算出变形后的顶点。预览与提交都用 `meshField` 把三角网写成液化的位移场，只是节点数不同（预览 257，提交 2 px 一个、最多 2049）。

| 输入 | 动作 |
|---|---|
| 点网格 | `addPuppetPin`，按当前变形反算回原位置 |
| 拖图钉 | `movePuppetPin` |
| ⌥ 点图钉 | `removePuppetPin` |
| 选中图钉后在 28 px 圆环附近 ⌥ 拖 | `setPuppetPinAngle`，图钉变成固定角度 |
| 选项栏 Rotate Auto | `setPuppetPinAngle(i, null)`，角度跟着变形走 |

### 30.3 内容识别缩放

`beginContentAwareScale` 在变换状态里放 `contentAware: {amount: 100, protect: null, skin: false}`，选项栏的 `ContentAwareFields` 改它。`contentAwareArgs` 只发与缺省不同的字段，所以不碰这些选项时提交的参数与以前相同。

### 30.4 单元测试

| 测试文件 | 测什么 |
|---|---|
| `model/geometry/warp.test.ts`（新增 11 个） | 任意网格的恒等曲面；1 × 1 保持 16 点布局；`meshInverse` 还原 `meshPoint`；拖锚点与拖曲面；三种拆分不改变曲面；3 × 3 恒等网格与单块取到相同的源点；15 种样式在 400 × 300 的框上 Bend ±50 % 时误差 ≤ 0.5 px；平滑样式不加密；方向与扭曲改变形状；`regrid` 保持形状；弯曲手柄的方向与范围 |
| `model/geometry/puppet.test.ts`（新增 9 个） | 三种模式都还原平移；刚性、正常、扭曲对缩放与错切的反应；固定角度的卫星控制点；扩展与浓度；测地距离绕过两腿之间的缝隙；拖一条腿另一条腿不动；固定角度转动网格；场在不动时为 0；移走的内容留下透明 |
| `model/geometry/geometry.test.ts` | 去掉旧的单块 Warp 与刚性操控变形的 8 个测试，内容并入上面两个文件 |

## 31. e2e 的确定性：固定屏幕尺寸（M426）

e2e 脚本按画布矩形的比例放指针点。`e2e/runtime-smoke.ts` 在画布宽 30 %、高 40 % 处点出文字，`e2e/determinism.ts` 的正弦笔画也按画布的宽和高取 41 个点。新文档打开时按窗口适配缩放并居中，文档坐标等于屏幕点减去文档在屏幕上的原点再除以缩放，而屏幕点和原点都跟画布的高度有关。所以画布高了或矮了几个像素，同一个脚本就画到文档里别的位置。

清单 `acde.config.jsonc` 要的窗口是 1440 × 900，比开发机的屏幕（1280 × 832 点）大。没设 `ACDE_SIZE` 时宿主窗口的尺寸由 macOS 决定，同一台机器上的不同会话里页面高度出现过 808、812 和 815。下表是 M426 在同一份代码上量到的结果。

| 页面高度 | 画布高度 | 笔画的 op | 存下的 16 位 PSD | runtime-smoke 的 export.png |
|---|---|---|---|---|
| 808 | 690 | 一组点 | 762,470 B | 47,804 B |
| 812 | 694 | 另一组点 | 762,720 B | 47,804 B |
| 815 | 697 | 未测 | 未测 | 47,801 B |

前两行笔画的点平均差 0.4 和 0.9 像素，最多差 1.4 和 2.2 像素，PSD 只在笔画边缘不同，放大的差异图是沿着笔画两侧的两条细线。export.png 里文字下移了 1 个文档像素，压缩后少了 3 个字节。M420 之前的提交 `8e5c655b` 在 697 和 694 两种高度下导出的 PNG 与 `main` 逐字节相同，所以字节数的变化与 M420 的字距改动无关。

Worker 对同样的 op 是确定的。把会话 journal 里的三个事务交给新的 Worker，`--threads` 取 1、2、3、4、7、10，或者带上 `MallocScribble` 和 `MallocPreScribble`，导出的 PSD 都与会话存下的文件逐字节相同。15 个会话里 op 相同的，瓦片摘要和 PSD 也都相同。页面这一侧也不依赖时间：笔画的 `[input]` 行显示 37 到 40 个事件带来了全部 40 个采样（合并的事件保留每个采样），默认平滑为 0，所以笔刷点只取决于采样的位置。打开平滑的追赶或喷枪时，计时器会补点，笔画取决于手的快慢，这和 Photoshop 一样，属于输入本身；journal 记的是算好的笔刷点，重放不受影响。

所以修在 e2e 这一侧。`bun run dev:e2e` 设 `ACDE_SIZE=1280x800`，这个尺寸放得进这块屏幕，也是 `acdev test` 用的尺寸；它同时设 `ACDE_STORAGE=`，工具设置、对话框记忆和新建文档的预设只放在内存里，每个会话都从默认值开始。`ACDE_SIZE` 比屏幕大时（例如 1440x900）macOS 仍会缩小窗口，页面是 1440 × 808，所以不能沿用清单的尺寸。画布相关的脚本开头调用 `Acdev.requireScreen()`，页面不是 1280 × 800 就停下并说明原因。

`e2e/determinism.ts` 新建文档，画正弦笔画，转 16 位，用默认半径做高斯模糊，再存成 PSD。然后它从 `/health` 找到 Worker 的数据目录，读最新 journal 里最后一段的事务，做两项检查。

| 检查 | 通过的条件 | 抓什么 |
|---|---|---|
| op 摘要 | 三个事务的 op（去掉 `target_id`）与文档尺寸的 SHA-256 等于脚本里记下的值 | 屏幕尺寸、默认设置或页面笔画数学的变化 |
| Worker 重放 | 用 `builtWorker()` 在 1、3 和默认线程下重放，导出的 PSD 与会话存下的逐字节相同 | Worker 里依赖线程数、调度或未初始化内存的结果 |

在 1280 × 800 的屏幕上，runtime-smoke 的 export.png 在两个会话里都是 47,671 B。记下的摘要来自 1280 × 800、DPR 2 的会话，`acdev-o36` 和 `acdev-o22` 上相同，在跑过 runtime-smoke 的会话里也相同。改了笔刷点的计算或新建文档的默认值时摘要会变，要在 `bun run dev:e2e` 的会话里重跑并更新脚本里的常量。

## 32. 滤镜库的参数键（M425）

M425 按原生审计 C6 第 19 步，把滤镜库的值从按位置的数组改成按键的对象。Worker 的 `filter.apply` 一直用具名的键，例如 `{kind: "rough_pastels", stroke_length: 30, stroke_detail: 15, relief: 40}`，按位置存值的只有页面。以前一种效果的三个值是 `art: [30, 15, 40]`，含义取决于 `EFFECTS` 里行的顺序，`model/filterArgs.ts` 为 47 种效果各写一行，把下标换成键。动作、对话框记住的值和智能滤镜的对话框状态都存着这种数组，行的顺序一变，存下的值就对不上。Worker 一侧同一步的改动见 [native.md](native.md) §6.19.2。

现在 `EFFECTS` 的每一行有自己的 `key`（与 Worker 的键相同），缺省值 `defaults` 也按键写。一种效果的值是 `GalleryValues`（`Record<键, number>`），对话框、预览、动作、上次滤镜和智能滤镜的状态都用它。

### 32.1 值的去处

```mermaid
flowchart LR
  table["model/filterGallery.ts<br/>EFFECTS：key、范围、defaults"]
  decode["model/galleryArt.ts<br/>galleryValues"]
  dialog["gallery.tsx<br/>按 key 读写滑块"]
  args["filterArgs<br/>galleryArgs"]
  worker["Worker<br/>filter.apply"]
  table --> decode
  decode --> dialog
  decode --> args
  args --> worker
```

| 环节 | 位置 | 做法 |
|---|---|---|
| 解码 | `model/galleryArt.ts` `galleryValues(effect, art)` | 数组按行序取值，对象按键取值，缺的值或不是有限数时取缺省值；页面上只有这里读旧数组 |
| Worker 参数 | `galleryArgs`，`model/filterArgs.ts` 的 `GALLERY_ARGS` | 由 `EFFECTS` 生成 47 项，参数是 `{kind, 各键, 颜色}`，键的顺序与改前相同 |
| 颜色 | `galleryArgs` | 用前景色和背景色的素描滤镜带 `foreground` 和 `background`，扩散亮光与彩色铅笔带 `background`，染色玻璃带 `foreground`，霓虹灯光有前景色时带 `color` |
| 对话框 | `ui/dialogs/filters/gallery.tsx` | 滑块与下拉框按 `r.key` 读写；效果图层的槽用 `galleryLayers` 整理，不认识的效果丢掉 |
| 动作步骤的参数 | `actions/automate/macros.ts` `stepDetails` | `galleryRows` 按滑块名列出，下拉框显示选项名（例如 “Texture: Canvas”）；以前显示 “Art: 30, 15, 40” |

### 32.2 旧数据的迁移

| 数据 | 存在哪里 | 何时迁移 |
|---|---|---|
| 动作 | `localStorage` 的 `dopame-prism.actions.v1` | `loadMacros` 启动时迁移滤镜步骤的 `art`，有变化就写回一次 |
| 对话框记住的值 | `localStorage` 的 `dopame.dialog.filterGallery`（槽依次是效果、各效果的值、预览开关、发光颜色、效果图层、选中层） | 第一次打开对话框时（`state/dialogMemory.ts` 的 `MIGRATIONS`），有变化就写回一次 |
| 智能滤镜的 `ui.slots` | Worker 里智能滤镜的参数，随 journal 恢复 | 重新打开编辑时 `loadSticky` 迁移；编辑提交后存的是键，不编辑就保持原样 |
| 上次滤镜 | 内存 | 不需要 |

读写 `localStorage` 仍只经过 `platform/storage.ts` 的 `persisted`。迁移只改滤镜库效果的数组，别的滤镜和别的对话框原样保留，迁移过的数据再迁移一次不变。迁移写回原来的存储键，所以回到 M425 以前的版本时，旧版本读不懂按键的值：它的 `filterArgs` 对对象取下标得到 `undefined`，用缺省值，对话框的 `conform` 也退回缺省值，不会出错，只是滤镜库的值回到缺省。

### 32.3 编辑滤镜库的智能滤镜

滤镜库一次应用几层效果时，每层成为一个智能滤镜，它们带着同一份 `ui`。双击其中任一个，对话框打开整组效果。M425 之前按 OK 走 `finishWorkerFilters`，它不看 `store.state.filterEdit`，于是整组作为新的智能滤镜追加在最上面，原来的几个还在，编辑状态也没有结束；按 Cancel 也不结束编辑。这在运行验证时发现。

现在 `finishWorkerFilters` 在编辑时交给 `finishStackEdit`。它把与被编辑的滤镜相邻、`ui` 相同的一段当作这一组，删掉这一组和它后面的滤镜，追加新的一组，再按原顺序追加后面的滤镜，原来关掉的仍然关掉。这些都在一个提交里，历史一步 “Edit <滤镜名>”。Worker 没有插入智能滤镜的操作，所以后面的滤镜要先删再加。滤镜库的 Cancel 现在像别的滤镜对话框一样调用 `cancelFilterEdit`。

M425 时两次相邻地应用完全相同的一组效果，两组的 `ui` 相同，会被当成一组，编辑其中一组后两组都被换掉，只剩一组。M432 起每次应用时给 `ui` 加上 `group`，值是应用时文档的 `revision`（`stackOps` 与 `stackEditOps` 里的 `stamped`）。每次提交都会改变修订号，所以相邻的两次应用 `group` 不同，编辑时 `same` 比较整个 `ui`（含 `group`），只认出被编辑的那一组。修订号由 Worker 决定，同样的操作序列得到同样的值；`ui` 只存在 journal 里，不写进 PSD，所以不影响导出的字节。M432 之前存下的智能滤镜没有 `group`，仍按 `ui` 相同划分，行为与以前一样。

### 32.3.1 编辑时的预览

M425 时编辑智能滤镜，对话框打开后只提交一个把被编辑的滤镜关掉的预览，之后 `previewWorkerFilters` 和 `previewWorkerFilter` 看到 `filterEdit` 就直接返回，所以拖动滑块、换效果都看不到新的设置，按 OK 后才看到结果；滤镜库的一组里也只有被双击的那一个被关掉。M432 起编辑时这两个函数改走 `previewEdit`：滤镜库把 `stackEditOps`（与 OK 时相同的删除再追加，`ui` 为空）作为预览事务提交，单个滤镜用 `layer.smart.filter.set {index, enabled: true, args}` 原位替换参数。Preview 关掉时，滤镜库预览去掉这一组后的图层，单个滤镜预览把它关掉。

预览排在 `state.edit` 这条链上，与开始编辑、OK、Cancel 的顺序一致；轮到时如果编辑已经结束（OK 或 Cancel 先到）就跳过。OK 时 `finishStackEdit` 先丢掉预览，再按原来的滤镜列表算出最终的操作，所以预览不会被当成原状。预览期间图层面板显示预览里的滤镜列表，Cancel 后恢复。

### 32.4 单元测试

| 测试文件 | 测什么 |
|---|---|
| `model/galleryArt.test.ts` | 47 种效果的旧数组按行序解码，与按键的值相同，多出的第四个值忽略；缺的值、`null`、`NaN` 和不认识的键取缺省值；每种效果的旧数组与按键的值得到相同的 Worker 参数，键序为 `kind` 后接行的键；下拉框显示选项名；旧的滤镜步骤改成按键，按键的步骤和别的滤镜原样返回；`main` 上记下的整份对话框槽迁移后每种效果按键、效果图层也按键、其余槽不变、再迁移不变；效果图层的整理 |
| `state/presets/storedGallery.test.ts` | 假的 `localStorage` 里存着旧的对话框槽，打开对话框得到按键的值并写回；智能滤镜的旧槽经 `loadSticky` 迁移；`main` 上录的动作载入后滤镜库步骤按键、别的步骤不变、写回一次，再载入不再改写 |
| `actions/filters/filters.test.ts` | 编辑一组两个滤镜库滤镜、换成三个：删掉这一组和后面的滤镜，追加新的三个（带 `ui`），后面的滤镜按原样追加并保持关闭，一个提交，编辑状态结束 |
| `actions/filters/filters.test.ts`（M432） | 两次应用同一组效果，`group` 分别是应用时的修订号；相邻的两组相同效果只编辑被双击的一组；没有 `group` 的旧数据仍按相同的 `ui` 成组；编辑时滤镜库的预览是原位替换后的列表，Preview 关掉时去掉这一组；单个滤镜的预览原位换参数，Preview 关掉时关掉它；编辑已结束时不再提交预览 |


## 33. 智能滤镜的混合选项与滤镜蒙版（M429）

M429 让智能滤镜像 Photoshop 那样各有混合选项，并给智能对象加一个滤镜蒙版，两样都存进 PSD（Worker 一侧见 [native.md](native.md) §6.96，协议见 protocol §5.17.2）。页面上的改动集中在图层面板的智能滤镜行、一个新对话框和画笔的目标；同一批还修了动作面板里滤镜步骤多出的 “Radius: 1”。

### 33.1 图层面板

| 操作 | 结果 |
| --- | --- |
| 双击滤镜行右侧的滑块图标 | 打开 Blending Options（模式与不透明度），带预览 |
| 双击滤镜行的名字 | 照旧重新打开这个滤镜的对话框 |
| 右键 “Smart Filters” 行 | 没有蒙版时可以 Add Filter Mask 或 Add Filter Mask from Selection；有蒙版时可以停用或启用、链接或取消链接、删除 |
| 单击蒙版缩略图 | 以滤镜蒙版为编辑目标，标签显示 “Filter Mask/8” |
| ⇧ 单击蒙版缩略图 | 停用或启用滤镜蒙版 |
| 以滤镜蒙版为目标时按 Delete | 删掉滤镜蒙版，不删图层 |

没有蒙版时 “Smart Filters” 行的蒙版位置是一个虚线框，以前那里是一个白框，看起来像已经有一个蒙版。模式或不透明度不是缺省值的滤镜行显示不透明度的百分比。从 Photoshop 打开的、编辑器不能应用的滤镜（`psd_kept`）显示 Photoshop 的名字（去掉末尾的 “...”），行是灰的；双击它或打开它的眼睛都给出说明，不发 op。

### 33.2 Blending Options 对话框

`ui/dialogs/layer/smartFilterBlend.tsx` 的对话框只有模式下拉框和不透明度滑块。预览经 `previewSmartFilterBlending` 发 `layer.smart.filter.set`（`blend`、`opacity`），第一次是新的预览提交，之后的改动 `amend` 同一步，所以历史里只有一步 “Smart Filter Blending Options”。Cancel 撤销这一步；关掉预览后按 OK 时，只在值变了时提交一次。

### 33.3 在滤镜蒙版上画

会话多一个 `filterMaskTarget`，`setActive(id, mask, filterMask)` 设置它，回执里图层没有滤镜蒙版时复位。画笔、填充和渐变在这个目标上发 `channel: "filter_mask"`（`channelArg`），D 键给出白色前景，与图层蒙版相同。笔画在滤镜蒙版上不走本地预览：本地的蒙版预览会把图层本身遮住，而滤镜蒙版只在加滤镜与不加滤镜的两份渲染之间混合，所以 `paint.ts` 用一个不画任何东西的 `unseenInk`，松手后由 Worker 回执刷新画布。缩略图由 `thumbs.ts` 的 `filterMaskThumbs` 按 `layer.thumbnail {channel: "filter_mask"}` 取。

### 33.4 动作面板的 “Radius: 1”

录 Rough Pastels 等滤镜时，动作面板的步骤下面多出一行 “Radius: 1”。原因是 `FilterPreview` 要求有 `radius`，没有半径的滤镜的对话框都传 `radius: 1` 占位，而 `stepDetails` 把 `FilterPreview` 的每个字段都列出来。现在 `model/stepText.ts` 的 `filterDetails` 只列 `filterArgs` 交给 Worker 的参数，滤镜库的效果只列它的三个控件。

### 33.5 单元测试

| 测试文件 | 测什么 |
| --- | --- |
| `model/stepText.test.ts` | 滤镜库步骤只列效果的控件；没有半径的滤镜不显示占位的半径；有半径的滤镜仍显示，长列表只给个数 |
| `actions/core/guard.test.ts` | 以滤镜蒙版为目标时，画笔发 `channel: "filter_mask"` |
| `ui/panels/layerSubRows.test.ts` | 没有蒙版时菜单给出添加；有蒙版时按启用和链接状态给出相反的命令和删除 |
| `actions/filters/filters.test.ts` | `psd_kept` 滤镜的名字；编辑和打开它都被拒绝且不提交，关掉它照常提交 |

## 34. 已安装字体的字体菜单（M437）

M437 之前选项栏、字符面板和字形面板的字体菜单是 `paint/text.ts` 里写死的 9 个家族，样式菜单只有 Regular、Bold、Italic 和 Bold Italic。Photoshop 列出所有已安装的家族，每个家族有自己的样式，家族框可以直接打字搜索，菜单里每一行带一段用该字体画出的样本。现在页面从 Worker 的 `text.fonts`（protocol §4，native §6.97）取已安装字体的列表，三个面板共用同一个家族框和样式框。

### 34.1 数据流

| 环节 | 文件 | 做什么 |
| --- | --- | --- |
| 取列表 | `paint/fonts.ts` | 第一次有字体框挂载时调用 `text.fonts`，结果放在模块里，整个页面只取一次；控制台记一行 `[fonts] 246 families, 631 faces from coretext (…)` |
| 失败时 | `paint/fonts.ts` | 调用失败或列表为空时退回旧的 9 个家族和四种样式，状态是 `fallback`，菜单底部写明 “Built-in list: installed fonts unavailable”，控制台记下原因 |
| 订阅 | `ui/hooks/fonts.ts` | `useFontList` 用 `useSyncExternalStore` 读列表，列表到达时所有字体框一起刷新 |
| 菜单模型 | `model/fontMenu.ts` | 搜索、样式表、换家族时选样式、样式名到 CSS 字重、键盘动作、可见行，全是纯函数 |
| 界面 | `ui/widgets/fontPicker.tsx` | `FontFamilyField`（可输入的家族框和弹出列表）、`FontStyleField`（样式下拉框）、`useStyleFor` |

字体串的格式见 protocol §5.10：四种经典样式仍写成 `bold italic "Family"`，其他样式写成 `"Family" Style`。`paint/text.ts` 的 `fontString` 和 `parseFont` 负责两种写法，所以文字工具的默认值、字符样式预设和已经存下的文档都不用迁移。

### 34.2 家族框与样式框

家族框是一个 `role="combobox"` 的输入框。单击或按 ↓ 打开列表并定位到当前家族；打字时列表只留匹配的家族，名字以输入开头的排在前面，其次是某个词以输入开头的，再次是名字里含有输入的，最后是去掉空格后含有输入的（输入 “avenirnext c” 也能找到 Avenir Next Condensed）。↑ / ↓ 移动高亮但不回绕，Page Up / Page Down 按一屏移动，Enter 选中高亮的家族，Escape 关闭列表并保留原来的家族，没有匹配时显示 “No font matches”。每行左边是家族名，右边是用这个家族最接近 Regular 的字面写的 “Sample”，字重、斜体和宽度来自列表里的数据，用 CSS 交给运行时画。246 个家族不全部渲染，列表按 24 px 的行高只渲染可见的行和上下各 6 行。文字用的字体不在列表里时（例如打开的 PSD 用了没装的字体），框里显示 `[家族名]`，颜色变暗，提示写明没有安装。

换家族时样式按 `pickStyle` 决定：新家族有同名样式就保留，否则选字重和斜体最接近的样式，正常宽度优先。所以从 Helvetica Bold 换到 Futura 得到 Futura Bold，从 Regular 换到 Futura 得到 Medium（Futura 没有 Regular），换到 Hiragino Sans 时 Bold 落在 W6。样式框列出这个家族的全部样式，顺序与 Worker 相同；当前样式不在列表里时排在最前面，写成 `[样式名]`。

拷贝 CSS 和拷贝 SVG 现在按样式名给出字重：`styleTraits` 认 Thin、Ultra Light、Light、Medium、Demi / Semi Bold、Bold、Extra Bold / Heavy、Black 和 W1–W9，700 仍写成 `bold`，其他写数字，斜体看名字里有没有 italic 或 oblique。

### 34.3 验证

`e2e/font-menu.ts` 在 `bun run dev:e2e` 的会话里新建文档，选文字工具，打开选项栏的家族框，打 “aven”，用 ↓ 和 Enter 选 Avenir Next，在样式框里选 Demi Bold，在画布上打字并提交，再检查选项栏显示的是这个图层的家族和样式，最后确认没有匹配的搜索会说明、Escape 不改家族。`--family` 和 `--style` 可以换成别的字体。截图看过：列表里的样本用的是各自的字体，搜索后只剩 Avenir、Avenir Next 和 Avenir Next Condensed，样式框列出 Avenir Next 的 12 种样式，画布上的字是 Avenir Next Demi Bold，字符面板也显示 Avenir Next / Demi Bold。

| 单元测试 | 内容 |
| --- | --- |
| `model/fontMenu.test.ts` | 搜索的四档排序、不分大小写查家族、未知家族给四种经典样式、换家族时的样式选择、样式名到字重和斜体、预览用的 CSS、退回列表、键盘动作、可见行 |
| `paint/text.test.ts` | 字体串的两种写法与互相转换，经典样式保持前缀写法 |

## 35. 路径文字与形状内文字（M439）

Photoshop 的文字工具停在路径上时光标变成带波浪线的 I 形，单击后插入点落在路径上，文字沿路径排列；停在闭合路径里面时光标变成带括号的 I 形，单击后文字在形状里换行。路径文字的起点和终点各有一个标记，用路径选择或直接选择工具沿路径拖动，拖过路径到另一侧会把文字翻过去；放不下的文字隐藏，终点标记里出现加号。M439 在页面上实现这些操作，排版与栅格化都由 Worker 完成（native §6.98），文字规格的 `path` 字段见 protocol §5.10。

### 35.1 分工

| 环节 | 文件 | 做什么 |
| --- | --- | --- |
| 几何 | `model/geometry/textPath.ts` | 按 Worker 的规则展平子路径，取弧长处的点和切线，求一点到路径的投影、所在一侧，判定点是否在闭合路径里，算起止标记的位置，以及形状图层的轮廓 |
| 起点 | `ui/viewport/gestures/text.ts` | `typePathAt` 在活动路径、活动形状图层的轮廓和矢量蒙版里找目标；`typeTool` 用它开始路径文字或区域文字 |
| 光标 | `ui/viewport/typeCursor.ts`、`viewport.tsx` | 横排与竖排各两种 SVG 光标（路径上、形状内），指针移动时按 `typePathAt` 选择 |
| 标记 | `ui/viewport/gestures/text.ts` `typePathMarker` | 路径选择与直接选择工具先试标记，拖动时预览，松开后提交一次 `text.update` |
| 预览与提交 | `actions/paint/typePath.ts` | `previewTypePath` 藏起图层并把预览规格放进 `typePathDrag`；`commitTypePath` 提交并恢复 |
| 改路径 | `ui/viewport/gestures/paths.ts` | 拖 `tp:` 路径、锚点、手柄或转换点时同时预览重排后的文字，松开后一次提交 |
| 叠加层 | `ui/overlays/typePath.tsx`、`ui/overlays/text.tsx` | 画路径、起点箭头、终点圆圈和溢出加号；编辑中的插入点和选区沿路径画 |

### 35.2 起点与光标

能放文字的路径按以下顺序找：路径面板里选中的路径（路径文字自己的 `tp:` 路径除外）、活动形状图层的轮廓、活动图层的矢量蒙版。形状轮廓由 `shapeSubpaths` 从形状参数算出：椭圆用四段三次曲线（κ = 0.5523），从最右点开始顺时针，与 Photoshop 的椭圆路径相同；圆角矩形、多边形、星形、三角形和直线也各有轮廓，并按形状的旋转转过去。指针离某条路径不超过 4 个屏幕像素时是路径文字，单击处的弧长成为 `start`，四舍五入到 0.01 px；不在路径上但在某个闭合路径里面时是区域文字。竖排文字工具只做路径文字，因为 Worker 不支持竖排的区域文字。正在编辑文字时不找路径。

### 35.3 标记与翻转

起点标记是一条垂直于路径的短线加一个指向行进方向的箭头，终点标记是短线加一个空心圆，都画在文字所在的一侧。拖动时 `dragMarker` 把指针投影到路径上，取投影的弧长作新的起点或终点；开放路径上起点不越过终点，闭合路径上可以拖过第一个锚点。指针在路径某一侧超过 8 个屏幕像素时，文字放到指针所在的一侧（行进方向右侧即 `flip: true`），所以把标记拖过路径就把文字翻过去，Photoshop 也是这样；8 像素以内保持原来的一侧。区域文字没有起止标记，溢出时加号画在路径外接框的右下角。

### 35.4 重排

路径文字的路径作为 `tp:<图层 id>` 出现在路径列表里。用路径选择工具拖整条路径、用直接选择工具拖锚点或手柄、用转换点工具拉手柄时，页面在每次指针移动时把新的子路径放进文字规格，向 Worker 要排版和像素，叠加层画出重排后的文字；松开时只提交一次 `text.update`，历史里是一步。添加或删除锚点的单击直接发 `path.set`，由 Worker 在同一个事务里重排。

### 35.5 验证

在 `build/acdev-o40` 的开发会话（1280 × 800）里，脚本 `pathtype-e2e.ts` 新建文档，按下表操作并截图，截图都看过。

| 场景 | 看到的结果 |
| --- | --- |
| 椭圆工具画圆，文字工具停在圆周上、圆内、圆外 | 三处分别是路径光标、区域光标和普通文字光标 |
| 在圆的左端单击并打字 | 文字从单击处起沿圆周顺时针排在圆外 |
| 用路径选择工具沿圆周拖起点 | 文字跟着起点移动并重排 |
| 把起点拖进圆内 | 文字翻到圆内侧，逆时针读，隐藏形状图层后看得清楚 |
| 钢笔画开放的 S 形曲线，横排文字 | 文字沿两段弧排列，在拐点处平滑转向 |
| 同一曲线上竖排文字 | 汉字与假名直立，拉丁字母转 90°；超出的文字隐藏，终点出现加号 |
| 在终点处单击开始竖排文字 | 范围为零，全部溢出，终点出现加号 |
| 椭圆内的区域文字 | 三行，每行在椭圆内的宽度里居左，放不下的隐藏 |
| 钢笔画五角星，在星内打字 | 第一行在星的上部，第二行分在两只角里，溢出加号在右下角 |

| 单元测试 | 内容 |
| --- | --- |
| `model/geometry/textPath.test.ts` | 展平步数与 Worker 一致、弧长取点、投影与所在一侧、闭合路径的内外、在路径上和在形状内的目标、标记位置与拖动（含起点不越过终点、绕过第一个锚点和翻转）、椭圆、星形、旋转矩形和直线的轮廓 |

## 36. Photomerge（M440）

Photoshop 的 File ▸ Automate ▸ Photomerge 对话框左边是六种布局（Auto、Perspective、Cylindrical、Spherical、Collage、Reposition），中间是源文件列表和 Browse…、Remove、Add Open Files 三个按钮，下面是 Blend Images Together、Vignette Removal、Geometric Distortion Correction 和 Content-Aware Fill Transparent Areas 四个勾选。M440 之前页面只把选中的文件载入堆栈，按链式相位相关平移对齐，再用渐变蒙版遮住重叠处。现在对话框与 Photoshop 相同，拼接全部由 Worker 的 `layers.photomerge`（protocol §4 的 op 表与 Photomerge 一段，native §6.99）完成。

### 36.1 分工

| 环节 | 文件 | 做什么 |
| --- | --- | --- |
| 对话框 | `ui/dialogs/automate/photomerge.tsx` | 布局单选、源列表（`role="listbox"`，单击选中一项）、三个按钮、四个勾选；少于两张时 OK 不可用；布局和勾选按对话框记住 |
| 源 | `actions/automate/loadStack.ts` | `StackSource` 是名字加一个打开临时文档的函数：`fileSource` 打开文件，`docSource` 复制已打开的文档，所以 Add Open Files 不改原文档 |
| 堆栈 | `actions/automate/loadStack.ts` `buildStack` | 逐个拼合成 PNG，放进新文档 `Untitled_Panorama` 的图层，状态栏写 “Photomerge: reading 2 of 3 — …” |
| 拼接 | `actions/automate/photomerge.ts` `photomerge` | 一次可取消的提交 “Photomerge”，带布局和三个勾选；完成后适合窗口，状态栏写放进了几张、画布多大、用了几秒 |
| 进度 | `actions/automate/photomerge.ts` `watchProgress`、`session/queue.ts` `progress` | 提交在途时每 250 ms 调一次 `job.progress`，只在正在跑的是自己的事务时显示，状态栏写 “Photomerge: finding seams 35 % (Esc cancels)” |
| 取消 | `actions.cancelRunningJob` | Esc 发 `job.cancel`（§1.1），Worker 回 `CANCELLED`，状态栏写 Cancelled，文档停在堆栈的样子 |
| 填充透明区域 | `actions/automate/photomerge.ts` `fillTransparent` | 先盖印出一个 “Panorama” 图层，再在同一步里选它的透明区域、扩 2 px、做内容识别填充（种子 1）并取消选区 |

### 36.2 历史

新文档的历史是每张图一步 Place、一步 Delete Layer（删掉空白的底层）和一步 Photomerge；勾选填充时再多一步 Content-Aware Fill（盖印和填充用 amend 合成一步）。撤销 Photomerge 回到未对齐的堆栈。Photoshop 把填充直接做在拼好的图层上；这里放在盖印出的新图层上，因为每张照片的图层要保留各自的像素和蒙版。

### 36.3 验证

在 `build/acdev-o40` 的开发会话（1280 × 800，`ACDE_STORAGE=`）里，`e2e/photomerge.ts` 打开对话框、选布局、经 Browse… 选文件、设四个勾选、截对话框，按 OK 后等状态栏出现 “Photomerge: N of M images” 再截结果；`--mask` 再按住 ⌥ 单击第二个图层的蒙版缩略图看蒙版，`--cancel-after` 在进度出现后按 Esc。截图都看过。

| 场景 | 看到的结果 |
| --- | --- |
| 合成场景 3 × 1600 × 1200，Auto | 柱面布局，三个图层各带一个蒙版，100 % 下看不出接缝 |
| 同上，看第二层的蒙版 | 白色只占中间一段，上下沿是这一张投到柱面后的弯边，左右两条接缝落在与邻图的重叠区里 |
| 同上，Perspective | 中间一张不变形，两边的张向外拉成领结形 |
| 同上，不融合 | 三张的曝光台阶和直边看得见，没有蒙版 |
| 照片场景 3 × 1200 × 800（暗角 0.25），勾选填充 | 透明的角被内容识别填满，“Panorama” 图层在最上面，没有亮带 |
| 同上，看第二层的蒙版 | 接缝在重叠区中间，沿内容曲折，不贴重叠区的边 |
| 同上，不融合 | 曝光台阶和每张的暗角都看得见 |
| 3 × 12 MP，Auto | 8710 × 3073，整个流程 3.7–4.2 s，其中 Worker 约 1.2 s；状态栏依次出现 finding seams、blending、placing layers |
| 3 × 12 MP，进度出现后按 Esc | 状态栏 Cancelled，文档是没有蒙版的堆栈 |

缩小到 25 % 时，两个互补的硬边蒙版之间偶尔有一条细线，这是显示缩小时两层各自取样造成的，像素里没有；100 % 下看不到。

| 单元测试 | 内容 |
| --- | --- |
| `actions/document/workspace.test.ts` | 工作区打开时 Photomerge 被拒绝 |
