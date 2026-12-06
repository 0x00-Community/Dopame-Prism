# 可变状态盘点（2026-12-06）

这是 [media-kernel.md](media-kernel.md) §9 的附表，列出页面、后端和 Worker 里所有模块级或进程级的可变状态，以及每一项按 §9.2 应该归属的上下文。盘点基于 main `f0e62796`。M445 迁移了审计点名的三处（N1、N3、N6，media-kernel.md ST1–ST3），把四个常量集合改成只读，再以剩下的条目为 §9.5 两项门禁的初值：页面的 `MODULE_STATE`（`tools/check-rules.ts`）68 项，Worker 的 `NATIVE_STATE`（`tools/check-native-state.ts`）15 项、16 个变量。之后每迁移一项，就从这里和例外表各删一行；例外表里没有的新状态让 `bun run check` 失败，表里不再对得上的条目也让它失败。

盘点方法如下。页面与后端找的是非测试文件里的四种写法：行首的 `let`，行首 `const` 绑定到 `new Map`、`new Set`、`new WeakMap`、`new WeakSet`、`[]` 或 `{}`，类的非 `readonly` 静态字段，以及行首 `new` 出来的类实例。Worker 找的是 `native/src` 与 `native/include` 里非 `const` 的函数内 `static`、命名空间作用域的非 `const` 变量和 `thread_local`。闭包里的状态和类实例的字段不在范围内，因为它们已经有所有者。

页面的路径相对于 `apps/editor-ui/src`，后端与 Worker 写全路径。三个风险列的含义：“跨文档”指状态描述的是某一个文档，却没有按文档区分或只有一个槽；“跨测试”指一个测试留下的值会被下一个测试读到；“并发”指以后两个调用方在不同文档上同时工作时会互相影响。规模 S 表示搬进现有的上下文对象即可，M 表示要先建上下文对象或改调用链。

## 1. 页面模块级 `let`（47 项）

| 位置 | 名称 | 内容 | 目标上下文 | 跨文档 | 跨测试 | 并发 | 规模 |
|---|---|---|---|---|---|---|---|
| `actions/core/activeDocument.ts:9` | `hooks` | 切换文档时的钩子 | Workspace | 否 | 是 | 否 | S |
| `actions/core/history.ts:33` | `toggled` | 撤销键的切换状态，带文档 id | Document | 否 | 是 | 是 | S |
| `actions/document/documents.ts:13` | `untitled` | “未标题-N”的序号 | Workspace | 否 | 是 | 否 | S |
| `actions/document/documents.ts:37` | `pendingClose` | 关闭确认对话框的回调 | Workspace | 否 | 是 | 是 | S |
| `actions/document/files.ts:66` | `svgNote` | SVG 提示的文字 | Workspace | 否 | 是 | 否 | S |
| `actions/document/proof.ts:9` | `listing` | 正在列出的校样配置 | Application | 否 | 是 | 否 | S |
| `actions/document/recovery.ts:17` | `running` | 正在进行的恢复 | Workspace | 否 | 是 | 否 | S |
| `actions/export/copyCss.ts:244` | `gradientSeq` | 生成 CSS 时的渐变序号，跨调用累加 | 单次调用的局部量 | 否 | 是 | 是 | S |
| `actions/export/imageAssets.ts:161` | `watch` | 图像资源生成器正在监视的文档 | Document | 是 | 是 | 是 | S |
| `actions/image/adjust.ts:81` | `pickHandler` | 调整对话框的取色回调 | Tool Session | 是 | 是 | 是 | S |
| `actions/layers/clipboard.ts:12` | `clipboard` | 图层像素剪贴板 | Application | 否 | 是 | 否 | S |
| `actions/layers/styleClipboard.ts:10` | `clipboard` | 图层样式剪贴板 | Application | 否 | 是 | 否 | S |
| `actions/select/annotations.ts:23` | `queue` | 注释提交的串行队列，跨文档共用 | Document | 是 | 是 | 是 | S |
| `actions/transform/transform.ts:18` | `lastTransform` | “再次变换”用的上一次矩阵 | Workspace | 否 | 是 | 是 | S |
| `paint/fonts.ts:11` | `current` | 已安装字体列表 | Application | 否 | 是 | 否 | S |
| `paint/fonts.ts:12` | `pending` | 正在读取的字体列表 | Application | 否 | 是 | 否 | S |
| `platform/canvasLimits.ts:6` | `side` | 画布最大边长的探测结果 | Application | 否 | 是 | 否 | S |
| `platform/flags.ts:39` | `parsed` | 解析过的调试开关 | Application | 否 | 是 | 否 | S |
| `platform/rpc.ts:33` | `workerLost` | Worker 退出时的钩子 | Application | 否 | 是 | 否 | S |
| `platform/rpc.ts:34` | `documentOpen` | 判断文档是否打开的钩子 | Application | 否 | 是 | 否 | S |
| `platform/rpc.ts:46` | `sequence` | 请求序号 | Application | 否 | 是 | 否 | S |
| `platform/viewport.ts:8` | `port` | 视口尺寸与重绘入口 | Workspace | 否 | 是 | 否 | S |
| `render/cpu/checker.ts:5` | `checkerTile` | 棋盘格底图 | Render | 否 | 是 | 否 | S |
| `session/assets.ts:22` | `warnedNoDigest` | 缺少摘要接口时只警告一次 | Application | 否 | 是 | 否 | S |
| `session/sessionEnv.ts:9` | `display` | 显示后端的工厂 | Render | 否 | 是 | 否 | S |
| `session/sessionEnv.ts:10` | `history` | 入口按偏好建的历史配置（M445 起） | Application | 否 | 是 | 否 | S |
| `session/magnetic.ts:19` | `cache` | 磁性套索的边缘瓦片，带文档 id 与版本，单槽 | Tool Session | 是 | 是 | 是 | S |
| `session/magnetic.ts:20` | `listener` | 边缘瓦片就绪的回调 | Tool Session | 是 | 是 | 是 | S |
| `state/notify.ts:7` | `next` | 通知序号 | Workspace | 否 | 是 | 否 | S |
| `state/presets/macroStore.ts:9` | `nextId` | 动作序号 | Workspace | 否 | 是 | 否 | S |
| `state/presets/macroStore.ts:12` | `replaying` | 是否正在回放动作 | Workspace | 否 | 是 | 是 | S |
| `ui/app/commandCache.ts:31` | `cached` | 命令表的记忆值 | Workspace | 否 | 是 | 否 | S |
| `ui/app/gpuDevice.ts:11` | `current` | 当前的 `GpuEngine` | Render | 否 | 是 | 否 | S |
| `ui/app/menuBar.tsx:40` | `returnTo` | 关闭菜单后归还焦点的元素 | Workspace | 否 | 是 | 否 | S |
| `ui/app/shortcutOverrides.ts:82` | `unmapped` | 没有对上命令的快捷键 | Application | 否 | 是 | 否 | S |
| `ui/dialogs/automate/photomerge.tsx:24` | `entryCount` | 源列表条目的序号 | Tool Session | 否 | 是 | 否 | S |
| `ui/dialogs/file/rawOptions.tsx:7` | `last` | 上次的 Raw 布局 | Application | 否 | 是 | 否 | S |
| `ui/dialogs/image/statistics.tsx:22` | `remembered` | 上次的统计模式 | Application | 否 | 是 | 否 | S |
| `ui/hooks/dialogNav.ts:31` | `holders` | 占用对话框导航的组件数 | Workspace | 否 | 是 | 否 | S |
| `ui/hooks/dialogNav.ts:32` | `space` | 空格键是否按下 | Workspace | 否 | 是 | 否 | S |
| `ui/hooks/pointer.ts:5` | `current` | 指针位置 | Workspace | 否 | 是 | 否 | S |
| `ui/overlays/text.tsx:20` | `typedAt` | 最后一次输入文字的时间 | Tool Session | 是 | 是 | 是 | S |
| `ui/viewport/gestures/paths.ts:158` | `lastClick` | 钢笔工具判断双击用的上次点击 | Tool Session | 是 | 是 | 是 | S |
| `ui/viewport/gestures/select.ts:177` | `guide` | 选区手势的参考线 | Tool Session | 是 | 是 | 是 | S |
| `ui/viewport/gestures/select.ts:178` | `lastCursor` | 选区手势的上次光标 | Tool Session | 是 | 是 | 是 | S |
| `ui/viewport/gestures/select.ts:179` | `startPending` | 选区手势是否等待开始 | Tool Session | 是 | 是 | 是 | S |
| `ui/widgets/popover.tsx:16` | `installed` | 全局监听是否已装上 | Workspace | 否 | 是 | 否 | S |

## 2. 页面模块级集合（30 项）

前 10 项以上下文对象（文档会话、图层数组、网格、覆盖率、画布、事件）为键，是把状态挂到所有者上的正确做法，门禁不计。接下来 4 项内容不变，M445 把类型改成了只读，门禁也不计。其余 16 项是真正的可变状态。

| 位置 | 名称 | 内容 | 目标上下文 | 跨文档 | 跨测试 | 并发 | 规模 |
|---|---|---|---|---|---|---|---|
| `actions/automate/dataSets.ts:24` | `defined` | 以会话为键的变量与数据组 | 已符合（Document） | 否 | 否 | 否 | 无 |
| `actions/core/docState.ts:3` | `attached` | 以会话为键的附着槽 | 已符合（Document） | 否 | 否 | 否 | 无 |
| `actions/core/view.ts:7` | `panRest` | 以会话为键的平移余量 | 已符合（Document） | 否 | 否 | 否 | 无 |
| `actions/document/proof.ts:8` | `LUTS` | 以会话为键的校样 LUT | 已符合（Document） | 否 | 否 | 否 | 无 |
| `model/artboard.ts:41` | `rectCache` | 以图层数组为键的画板矩形 | 已符合（Document） | 否 | 否 | 否 | 无 |
| `model/geometry/puppetMesh.ts:231` | `geodesics` | 以网格为键的测地距离 | 已符合（Tool Session） | 否 | 否 | 否 | 无 |
| `actions/transform/puppet.ts:17` | `meshes` | 以草稿的覆盖率为键的网格（M445 起） | 已符合（Tool Session） | 否 | 否 | 否 | 无 |
| `render/cpu/display.ts:28` | `owners` | 以画布为键的 CPU 显示 | 已符合（Render） | 否 | 否 | 否 | 无 |
| `render/gpu/colorPipeline.ts:5` | `CONFIGURED` | 以画布上下文为键的显示色彩空间 | 已符合（Render） | 否 | 否 | 否 | 无 |
| `ui/widgets/popover.tsx:12` | `dismissed` | 以事件为键的已处理标记 | 已符合（Workspace） | 否 | 否 | 否 | 无 |
| `actions/paint/textStyles.ts:122` | `BASE` | 常量键集合 | 已符合（M445 改为 `ReadonlySet`） | 否 | 否 | 否 | 无 |
| `ui/app/app.tsx:84` | `REPEATS` | 常量键集合 | 已符合（M445 改为 `ReadonlySet`） | 否 | 否 | 否 | 无 |
| `ui/dialogs/prefs/shortcuts.tsx:10` | `MODIFIERS` | 常量键集合 | 已符合（M445 改为 `ReadonlySet`） | 否 | 否 | 否 | 无 |
| `ui/options/tools/fill.tsx:9` | `KIND_ICONS` | 启动时生成的图标 | 已符合（M445 改为 `ReadonlyMap`） | 否 | 否 | 否 | 无 |
| `actions/export/copyCss.ts:195` | `svgPixels` | 文字渲染结果，按规格做键，没有上限 | Application，加上限 | 否 | 是 | 否 | S |
| `model/layerTree.ts:117` | `TABLES` | 查找表，按值做键，上限 64 | Application | 否 | 是 | 否 | S |
| `paint/brushTexture.ts:15` | `cache` | 画笔纹理，按值做键，上限 16 | Application | 否 | 是 | 否 | S |
| `paint/fonts.ts:13` | `listeners` | 字体列表的订阅者 | Application | 否 | 是 | 否 | S |
| `paint/text.ts:81` | `featureCache` | 字体的 OpenType 特性，按字体做键 | Application | 否 | 是 | 否 | S |
| `paint/text.ts:98` | `cache` | 文字排版结果，按规格做键，上限 64 | Application | 否 | 是 | 否 | S |
| `state/dialogMemory.ts:17` | `memory` | 对话框记住的参数 | Application | 否 | 是 | 否 | S |
| `state/dialogMemory.ts:18` | `seeds` | 对话框的初值 | Application | 否 | 是 | 否 | S |
| `state/dialogMemory.ts:19` | `sessions` | 打开中的对话框 | Workspace | 否 | 是 | 否 | S |
| `ui/dialogs/frame.tsx:68` | `frames` | 对话框栈 | Workspace | 否 | 是 | 否 | S |
| `ui/hooks/pointer.ts:6` | `listeners` | 指针位置的订阅者 | Workspace | 否 | 是 | 否 | S |
| `ui/overlays/rulers.tsx:12` | `LABEL_WIDTHS` | 标尺文字宽度，按值做键 | Render | 否 | 是 | 否 | S |
| `ui/panels/glyphs.tsx:59` | `shown` | 字形是否可显示，按字体做键 | Application | 否 | 是 | 否 | S |
| `ui/panels/glyphs.tsx:60` | `notdef` | 缺字形的占位，按字体做键 | Application | 否 | 是 | 否 | S |
| `ui/widgets/panel.tsx:12` | `foldListeners` | 面板折叠的订阅者 | Workspace | 否 | 是 | 否 | S |
| `ui/widgets/popover.tsx:9` | `stack` | 弹出层栈 | Workspace | 否 | 是 | 否 | S |

## 3. 页面类的可变静态字段（0 项）

盘点时有三项：`DocumentSession` 的 `historyLimit`、`historyBudget` 与 `automaticHistoryBudget`（N6）。M445 把它们换成入口创建、随 `SessionEnv` 传给每个会话的 `HistoryConfig`（`session/historyConfig.ts`，Application），见 [page.md](page.md) §0.2。

## 4. 页面与后端的模块级单例（9 项）

| 位置 | 名称 | 内容 | 目标上下文 | 跨文档 | 跨测试 | 并发 | 规模 |
|---|---|---|---|---|---|---|---|
| `render/gpu/layout.ts:88` | `COMPOSITE_PARAMS` | 不可变的 uniform 布局 | 已符合（不可变） | 否 | 否 | 否 | 无 |
| `render/gpu/layout.ts:128` | `FILTER_PARAMS` | 不可变的 uniform 布局 | 已符合（不可变） | 否 | 否 | 否 | 无 |
| `render/gpu/layout.ts:143` | `FILTER_PASS` | 不可变的 uniform 布局 | 已符合（不可变） | 否 | 否 | 否 | 无 |
| `state/store.ts:57` | `store` | 应用状态的根 | Application 与 Workspace 的根，测试各建一份 | 否 | 是 | 否 | M |
| `platform/perf.ts:75` | `perf` | 性能记录 | Application | 否 | 是 | 否 | S |
| `actions/filters/contentAwareFill.ts:177` | `caFillEdit` | 内容感知填充的模态编辑，持有草稿字段；打开时禁止切换文档 | Tool Session | 否 | 是 | 是 | M |
| `actions/paint/remove.ts:84` | `removeEdit` | 移除工具的模态编辑，持有进行中的笔画 | Tool Session | 是 | 是 | 是 | S |
| `ui/viewport/gestures/spring.ts:68` | `springTools` | 按住切换工具的状态 | Workspace | 否 | 是 | 否 | S |
| `apps/editor-backend/server.ts:12` | `backend` | 后端进程的根 | 已符合（Application 的根） | 否 | 否 | 否 | 无 |

第 4 节前三项与最后一项不计入门禁。`store` 是允许存在的根对象，它的问题不在于是单例，而在于测试直接共用它；ST6 之后测试改为各建一份。

## 5. Worker

| 位置 | 名称 | 内容 | 类别 | 目标上下文 | 跨文档 | 跨测试 | 并发 | 规模 |
|---|---|---|---|---|---|---|---|---|
| `native/src/operators/selection/mask.cpp:26` | `mutex` | 共享均匀瓦片的互斥量 | 共享不可变瓦片 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| `native/src/operators/selection/mask.cpp:27` | `tiles` | 256 个共享均匀蒙版瓦片，由字节值唯一决定 | 共享不可变瓦片 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| `native/src/base/memory.cpp:47` | `cache` | 大块内存的回收缓存，有互斥量 | 进程分配器 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| `native/src/base/scratch.cpp:9` | `registry_mutex` | 暂存槽登记表的互斥量 | 进程分配器 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| `native/src/base/scratch.cpp:10` | `registry_head` | 暂存槽登记表，用于统一收缩 | 进程分配器 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| `native/src/scheduler/thread_pool.cpp:10-13` | `tl_inside_pool` 等 4 个 | 当前线程属于哪个池、中断与重定向 | 线程路由 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| `native/src/document/psd/psd_smart.cpp:34` | `nesting` | 嵌套 PSD 的递归深度 | 线程路由 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| 11 个算子与编解码文件 | 41 个 `thread_local ScratchBuffer` | 每线程暂存缓冲区，只保留容量，内容不跨调用 | 每线程暂存 | 保留，按类别整体放行 | 否 | 否 | 否 | 无 |
| `native/src/operators/geometry/transform.cpp:309-310`、`native/src/operators/selection/mask_transform.cpp:230-231` | 4 个 `thread_local` 插值表 | 每线程的插值系数 | 每线程暂存 | 保留，写进例外表 | 否 | 否 | 否 | 无 |
| `native/src/operators/style/effects.cpp:433`、`:459` | 2 个 `thread_local Scratch` | 每线程的图层样式暂存 | 每线程暂存 | 保留，写进例外表 | 否 | 否 | 否 | 无 |

盘点时这里还有校样色域缓存的两个函数内 `static`（`cache_mutex` 与 `cache`，N3）。M445 把它们改成 `Readers` 的成员 `gamut_mutex_` 与 `gamut_cache_`（`native/include/editor/document/kernel/readers.hpp:58-59`），每个 Kernel 一份，见 [native.md](native.md) 软校样一节。

`Readers` 的成员 `ReadCache`（`native/include/editor/document/kernel/readers.hpp:57`）不是静态量，不在门禁范围内，但它在一个 Kernel 里跨文档共用一个槽，读请求将来并行时会成为并发风险，所以列为 ST7。

## 6. 门禁与本表

两张例外表按变量列条目，键是文件路径加名字，不按文件记数。页面的 `MODULE_STATE` 每项写目标上下文（Application、Workspace、Document、Tool Session、Render，或 `call-local` 表示应改成单次调用的局部量）；Worker 的 `NATIVE_STATE` 每项写类别和个数（`effects.cpp` 的两个 `s` 同名）。本表第 1、2、4 节里“要迁移”的 68 项与 `MODULE_STATE` 一一对应，第 5 节除去按类别放行的 41 个 `thread_local ScratchBuffer` 以外的 16 个变量与 `NATIVE_STATE` 对应。

剩下的条目按风险数如下。页面跨文档的 11 项是 10 个 `let` 加单例 `removeEdit`，都归 Tool Session 或 Document，是 ST5 的范围；Worker 的 16 个变量都是保留项，没有这三种风险。

| 风险 | 页面 | Worker |
|---|---|---|
| 跨文档 | 11 | 0 |
| 跨测试 | 68 | 0 |
| 并发 | 17 | 0 |
