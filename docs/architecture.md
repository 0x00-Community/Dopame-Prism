# 编辑器代码结构（给开发者）

> 给人看的整体架构（进程、分层、一次编辑怎么走、谁释放什么）在工作区 `docs/architecture/编辑器架构.md`；本文是开发者用的模块表与平台关系。里程碑流水账（历史）移到 [milestones.md](milestones.md)。页面细节见 [page.md](page.md)、[gpu.md](gpu.md)、[commands.md](commands.md)；Worker 见 [native.md](native.md)；协议见 [protocol.md](protocol.md)。

对应 ARCH-EDIT-001 的模式 A（页面 + App Backend + C++17 原生 Worker）。规格在本仓库的 `SPEC/`，平台事实只引用 PLATFORM-BASELINE；平台本身的修改在 `../os/`，说明在 `../docs/os/`。

## 1. 进程与数据流

```
┌──────────────────────── Dopame 应用进程（acdev 宿主窗口 / acdes 会话）────────────────────────┐
│ 页面 isolate (V8)                                                                              │
│  React UI (S7)  ── actions.ts ──►  DocumentSession (session.ts) ──► rpc.ts ──fetch('/rpc')──┐ │
│      │                                  │  ▲ receipt: affected rects                         │ │
│      │ pointer/keys                     ▼  │                                                  │ │
│  Viewport.tsx ─ DabPath ─► DocGpu (render/gpu/engine.ts) ── WGSL: stamp / composite / bake / display │ │
│                  (每帧反馈全在 GPU，不出进程：ADR-004)                                         │ │
└──────────────────────────────────────────────────────────────────────────────────────────────┼─┘
                       运行时转发：同源非资源路径 → 应用的 unix socket（有拷贝，PC-IPC-01）       │
┌─────────────────────────── App Backend（Bun，Node 也可）S1/S6 ──────────────────────────────▼─┐
│ server.ts: /rpc 帧代理、/health、/agent/*（入口保留，返回 501）                                  │
│ worker.ts: WorkerSupervisor（定位 public/bin/<os>-<arch>/editor-worker、拉起、握手、FIFO、     │
│            崩溃后重启：每分钟最多 3 次）   frames.ts: DPF1 帧编解码                             │
└───────────────────────────── stdin/stdout（私有管道，DPF1 帧）──────────────────────────────────┘
┌─────────────────────────── editor-worker（C++17）S2–S5 ─────────────────────────────────────────┐
│ document/  DocumentGraph、稳定 ID、revision、事务（原子、幂等、expected_revision）、undo/redo    │
│ operators/ 笔刷/橡皮、混合、填充/油漆桶、渐变、缩放/变换、选区、调整、蒙版、移动像素（CPU 参考）│
│ assets/    256² 稀疏瓦片存储（写时复制，供 undo）、PNG 编解码、SHA-256、journal                  │
│ scheduler/ 线程池（按瓦片并行）      host/ 帧 I/O      worker/ 主循环与分发                       │
└──────────────────────────────────────────────────────────────────────────────────────────────────┘
```

规范性的线协议见 [protocol.md](protocol.md)，Worker 内部见 [native.md](native.md)。

## 2. 页面模块（`apps/editor-ui/src`）

| 文件 | 层 | 职责 | 依据 |
|---|---|---|---|
| `platform/rpc.ts` | S1 客户端 | HTTP 帧体（`u32 json_len · json · bin`）、请求 ID、trace ID、耗时拆分（总耗时 / Backend / Worker） | SPEC-06 M2、SPEC-12 M1 |
| `session/session.ts` | S6 | 一个文档：快照、提交队列（串行、自动带 `expected_revision`）、undo/redo、选区 mask 的 CPU 副本（点在选区内的判断）；回执应用（先取齐受影响区域和选区 mask，再在同一个同步块里上传 GPU，不出现半应用的帧）在 `session/receipt.ts`，历史在 `session/history.ts`，缩略图在 `session/thumbs.ts`，通道视图在 `session/channels.ts`，CPU↔GPU golden 校验在 `session/verify.ts`（[page.md](page.md) §1） | SPEC-02、SPEC-05 M3 |
| `actions/*`（`actions/index.ts` 统一导出） | S6 | 所有用户命令（菜单、快捷键、面板共用），按功能分在十个子目录里（`actions/core/`、`actions/document/`、`actions/export/`、`actions/layers/`、`actions/select/`、`actions/paint/`、`actions/image/`、`actions/filters/`、`actions/transform/`、`actions/automate/`，见 [page.md](page.md) §24），常用的模块有：`documents`（新建 / 关闭；显示工厂注入点 `setDisplayFactory` 在 `session/displayFactory.ts`）、`files`、`layers`、`selection`、`masks`、`paths`、`text`、`shapes`、`fill`、`image`、`adjust`、`filters`、`transform`、`paint`、`brush`、`clipboard`、`history`、`view`、`color`、`profiles`、`debug`，公共部分在 `internal`、`guard`。`guardLayer`：隐藏 / 文字 / 蒙版目标的拒绝提示集中在这里；`commitLocal`：先在本地 bake，再提交并做 golden，出错时提示并重读图层；`commitStroke`：画布只负责逐帧的笔迹，提交在这里 | — |
| `model/ops.ts` | S6 | 编辑 op 的类型：`OpArgs`（op 名 → 参数形状，按 protocol §4）、`op(name, target, args)`、`OP_NAMES`（`Record<OpName, true>`，漏掉任何 op 都编译不过） | protocol §4 |
| `model/filterArgs.ts` | S6 | 滤镜设置（`FilterPreview`）→ `filter.apply` 参数的映射表：按全部滤镜种类列出，漏一种就编译不过（原先是 `applyFilter` 里落空到高斯模糊的长条件表达式） | protocol §5.11 |
| `model/colorProfile.ts` | S6 | 快照里 `color.profile` 的类型、内置配置文件列表、ICC 曲线求值（与 Worker 相同的公式）、显示管线 `ColorXf` uniform 的打包、标题标记（`*` / `#`） | SPEC-04、protocol §3.3 |
| `model/proofLut.ts` | S6 | CMYK 软校样：校样设置类型、Worker LUT 的解码、四面体采样（GPU `proofLut` 与 CPU 显示的参考）、色域警告 | protocol §3.3.1、gpu.md §3 |
| `model/display.ts` | S7 | `DisplayBackend`：会话、动作、画布用到的显示接口（约 30 个方法），以及 `DisplayFactory`、`PageLoader`、`ViewState` 等共用类型。`DocGpu` 和 `CpuDisplay` 都实现它 | SPEC-05 M4 |
| `render/cpu/display.ts` | S7 | `CpuDisplay`：没有 WebGPU（或 `?cpu`）时使用。只画变了的部分（里程碑 371，[page.md](page.md) §8）：视图、画布尺寸、棋盘格或背景变了时整张重画（先整张 `clearRect`：运行时的 2D canvas 保留命令，铺满的 `fillRect` 不会丢掉旧命令，见工作区 `docs/os/canvas-put-image-bitmap.md`）；瓦片到达、笔迹增长、笔迹覆盖层撤掉时只在这些矩形里（裁剪后）重画背景、棋盘格、瓦片和笔迹；什么都没变的帧不画。光标、蚂蚁线、直线参考线画在单独的 `viewport-marks` 画布上，光标移动不碰主画布。透明棋盘格是一张画布大小的位图，每个框 1:1 `drawImage` 一次（原来每格一次 `fillRect`，4K 文档每帧几千条命令；里程碑 380 以前是图案填充，两个运行时上都画成黑色），只画在不全不透明的瓦片下。不旋转时整张重画没有裁剪：块整张画，背景最后画在文档四周（里程碑 380，[page.md](page.md) §8）。每块是 Worker `composite.read` 按显示级别算好的 256² 合成，像素留在 JS 的 `ImageData` 里；按可见范围请求（4 路并发），用 `putImageData` 拼进几张轴对齐的块画布（瓦片平面，`plane.ts` 切块，块向右、向下多存 4 像素重叠，里程碑 373 / 380，[gpu.md](gpu.md) §7.1），主画布每帧按视图变换把这几块各画一次，旋转视图里没有瓦片缝；放大时用最近邻（锐利取样时瓦片先用 `upscale.ts` 在 JS 里按 k 倍放大再拼）；缺块时退到更粗级别的块；失效按矩形和代次计算（请求进行中失效的块，到达后仍然标为过期）；笔迹在提交回执刷新前画成覆盖层；蚂蚁线由选区 mask 预先生成边缘图（最长边 ≤ 2048）；最多缓存 512 块 | SPEC-05 M4 |
| `model/layerTree.ts` | S6 | 图层组在页面上的树运算：`treeRows`（面板行：自顶向下、深度、跳过收起的组）、`planDrop`（拖放落点 → `layer.move` 的 `{parent, index}`）、`pixelSubtree`（移动组时一起偏移的图层）、`displayProgram`（与 Worker `composite_program` 相同规则的 begin / layer / end 显示程序） | protocol §3、§6 |
| `ui/overlays/selection.tsx`（形状草稿） | S7 | 除了选区轮廓，也画形状工具拖动中的预览（按填充色、圆角、椭圆） | — |
| `model/styles.ts` | S6 | 图层样式的默认值（与 Photoshop 相同）、对话框的页、`styleOf` / `hasEffects` | protocol §5.12 |
| `model/adjustments.ts` | S6 | 调整的两种形式互转（线上是扁平的 `{kind, ...params, lut?, points?}`，页面是 `{kind, params, lut, points}`）、名字、新调整图层的默认值、菜单里的种类顺序 | protocol §5.7 |
| `session/protocol.ts` | S6 | 启动时用 `capabilities.list` 核对页面的 op 名与 `BLEND_INDEX` 的顺序，不一致时 `console.warn` | — |
| `state/store.ts` | S7 | 应用状态与 React 订阅（`useSyncExternalStore`）；字段和初值按用途分在 `state/slices/`（[page.md](page.md) §4） | — |
| `platform/perf.ts` | — | 滑动窗口 P50/P95、`[perf]` 日志（`?perf` 打开） | SPEC-12 M2/M5 |
| `session/assets.ts` | S1 客户端 | 分块数据通道（protocol §3.1）：`uploadFile` 把 File 按 8 MiB 切片、3 路并行、每块 `crypto.subtle` SHA-256、可重试错误重发、块摘要清单提交；`downloadAsset` 按 8 MiB 顺序取回（预取一块）写进保存流 | SPEC-07 |
| `render/gpu/atlas.ts` | S5-GPU | `PageAtlas`：每个图集两个页池（0 级；1–4 级用 rgba8，GPU 可写），2048² 纸、每页 256²；一张页表按“槽 × 级别 × 瓦片”排，条目 = 空（透明 / 蒙版 255）/ 缺（在 Worker 里，不在显存）/ 页号；每页记最近使用的帧号；页池从 0 张纸开始，长纸要向所有文档共用的预算（`render/gpu/budget.ts` `GpuMemory`，默认内存的 25 %，`?budget=MiB` 测试用）申请，后台文档在当前文档需要时按 LRU 淘汰并压缩纹理（gpu.md §2.1），本帧用过的与钉住的页不淘汰 | SPEC-03 M4、ARCH §6.4 |
| `render/gpu/device.ts`、`render/gpu/engine.ts`、`render/gpu/pageStreamer.ts`、`render/gpu/strokeBuffer.ts`、`render/gpu/readback.ts` | S5-GPU | `device.ts`：WebGPU 设备与能力（`GpuEngine`）；`pageStreamer.ts`：页的按需加载与驻留（`PageStreamer`）；`strokeBuffer.ts`：每笔的 GPU 状态（`StrokeBuffer`）；`readback.ts`：回读（`mapRead` 保证释放暂存缓冲）；`engine.ts`：每个文档的 GPU 状态（`DocGpu`，拥有上述部件和 `stroke.ts`、`prefixPass.ts`、`colorPipeline.ts`、`verify.ts`、`timers.ts` 里的部件，见 gpu.md §1.1，`destroy()` 幂等、释放全部 GPU 对象）：分级分页的图层 / 蒙版、分页的笔迹 mask（每笔重置）、按选区边界大小的选区纹理、**只覆盖可见区域、按显示级别 L 合成的纹理**（L = ⌊log₂(1/(zoom·dpr))⌋ ≤ 4，直接读 L 级页，缺页退到更粗的级别）；每帧：按可见区域请求缺的瓦片（经会话的加载器读 Worker，6 路并发，离视图中心近的先取，离开视图的排队请求不取）；上传 / bake 后 GPU 从 0 级降采样到 1–4 级；笔迹先把经过的 0 级瓦片取回并钉住，`endStroke` 等到齐再 bake；滤镜预览（`FILTER` 三段、覆盖纹理）；`?probe=x,y`（测试用）每帧把合成纹理在文档坐标 (x, y) 处的像素读回并打印 `[probe]`，用来检查提交交接时是否闪回 | ADR-001、SPEC-05 M6、SPEC-03 M4 |
| `render/gpu/layout.ts` | S5-GPU | uniform 结构的唯一定义：`UniformLayout` 按 WGSL 对齐规则算偏移，生成 WGSL `struct` 文本，并给 JS 一个按字段名写入的 writer（合成 `Params`、滤镜 `Filt` / `Pass`）；`ADJUST_CODES` 与生成的 WGSL 常量 `ADJ_*` | — |
| `render/gpu/filter.ts` | S5-GPU | 滤镜预览 `FilterPass`：计划（`filterPlan`：级别、taps、精确核或三次盒式）、管线、中间纹理缓存、覆盖纹理；`DocGpu` 只传入页图集、级别表与槽位 | protocol §5.11 |
| `render/gpu/shaders/*`（`render/gpu/shaders.ts` 统一导出） | S4-GPU | WGSL，每个程序一个模块：`PAGES`（页表查找：`cellXY`、`sheetOf`、`tileIndex`）、`STAMP`（笔迹覆盖率，乘积形式与顺序无关）、`COMPOSITE`（W3C 混合 + 当前图层的实时笔迹，乘选区）、`BAKE`（把笔迹写进图层，乘选区）、`DISPLAY`（视图变换、棋盘格、从选区 mask 的 50% 边界画蚂蚁线、笔刷轮廓） | protocol §5–6 |
| `paint/dabs.ts` | S7 | 指针采样 → 笔刷印点（间距 25%，余量跨段累计） | — |
| `ui/dialogs/layer/layerStyle.tsx` | S7 | Layer Style 对话框：效果列表 + 每种效果的设置，防抖后 `amend` 提交预览，Cancel 撤销 | — |
| `actions/automate/macros.ts`、`ui/panels/actions.tsx` | S6 / S7 | Actions 面板（History 的第二个标签，对齐 Photoshop）：组 → 动作 → 步骤，勾选列开关步骤，展开步骤看参数；底栏 停止 / 录制 / 播放 / 新组 / 新动作 / 删除。**录制**：可录的命令（滤镜、图像调整、自动调整、新调整图层、图像大小、画布大小、旋转、修整、裁切到选区、填充、图层新建 / 复制 / 删除 / 合并 / 拼合、全选 / 取消选择 / 反选 / 羽化）在 `actions/index.ts` 里检查通过、提交之前调 `recordStep(标签, 命令)`，被拒绝的命令不留步骤；滤镜的预览框和画布尺寸不录，播放时重算。**播放**：用同样的函数逐条执行（关掉录制），每步之后等 `DocumentSession.idle()`（提交队列清空）；一步没让文档版本变化就停下并提示“命令当前不可用”。动作组存在页面的 `localStorage`（页面第一个持久的设置；读写出错时退回默认组），默认组是 Sepia Toning (layer) 和 Quick Enhance | — |
| `ui/widgets/widgets.tsx` | S7 | 通用控件。`Slider`：4px 细轨道 + 圆形滑块 + 可输入的数字框 + 单位（单位从 `format` 的结果拆出）；数字框 Enter / 失焦提交、Esc 还原、↑↓ 步进（Shift ×10）。`Field`：标签 + 控件一行 | — |
| 对话框与面板布局（`styles/app.css`、`ui/dialogs/*`，`ui/dialogs/index.tsx` 统一导出；`ui/panels/*`；`ui/app/menus.ts` 与 `ui/app/menus/`、`ui/app/toolDefs.ts`、`ui/options/*`） | S7 | 按 Photoshop 排：标题下左边是内容（120px 右对齐的标签列，滑块统一 300px，复选框和说明对齐到控件列），右边是按钮列（OK、Cancel，Preview 在按钮下）。`useCancel`：Esc 执行对话框自己的 Cancel——Layer Style、Fade 用历史步骤做预览，Esc 必须撤掉那一步。右侧面板栏只有 Properties 收缩（`flex-shrink: 1`；小于 1 时只分到那个比例的溢出），太高时内部滚动，History 至少留两行 | — |
| `ui/viewport/viewport.tsx`、`ui/viewport/*` | S7 | 画布组件：`Viewport.tsx` 只持有 ref、事件接线和 JSX；`ui/viewport/input.ts`（手势类型、光标、坐标换算）、`ui/viewport/renderLoop.ts`（`useRenderLoop`：出帧、蚂蚁线定时器、卸载清理）、`ui/viewport/gestures/*`（按工具分组的手势：`navigate`、`sample`、`paths`、`shapes`、`select`、`text`、`crop`、`region`、`fill`、`move`、`paint`，由 `ui/viewport/gestures/index.ts` 的 `begin` 分派）、`ZoomField` / `PerfReadout` / `StartScreen` | — |
| `ui/widgets/adjustControls.tsx` | S7 | 每种调整的控件（色阶输入框 + 直方图、曲线图、滑块），`onChange` 预览、`onCommit` 结束一次操作；Image ▸ Adjustments 对话框（`AdjustDialog`）和调整图层的 Properties 共用 | — |
| `ui/*/*.tsx` | S7 | 菜单栏、选项栏、工具栏、文档标签与画布（`Viewport`）、Color / Properties / Layers / History 面板、对话框；`SelectionOverlay` 画选区拖动中的形状（2D canvas 虚线），`TransformOverlay` 画变换框 | — |

### 一笔画的完整路径

```
pointerdown ─► DocGpu.beginStroke(style)
pointermove ─► getCoalescedEvents() ─► DabPath.add() ─► DocGpu.addDabs()        （只记录，不提交）
rAF         ─► DocGpu.frame(): STAMP（本帧全部印点一次派发）→ COMPOSITE（脏矩形）→ DISPLAY
pointerup   ─► DocGpu.endStroke(): 复制图层区域 → BAKE（写回图层并清 mask）
            ─► session.commit('stroke.apply', 同一份印点) ─► Backend ─► Worker（CPU 参考实现写入权威像素）
receipt     ─► layer.read(受影响矩形) ─► 同步上传覆盖 GPU 结果；HUD 打开时先回读 GPU 比对（golden Δ）
```

页面上的 GPU 结果只是预览；文档的唯一真相在 Worker（ARCH ADR-001）。同一图层上还有更新的本地笔迹未确认时，旧回执不覆盖该图层（`session/receipt.ts` 的 `#local` 计数），避免闪回。

## 3. 与平台缺口的关系

| 现象 | 平台条目 | 处理 | 状态 |
|---|---|---|---|
| 笔刷的指针采样每帧只有一个、`getCoalescedEvents()` 为空壳、排队的 move 被覆盖 | G4、G33 / PC-INP-01 | 在 `../os/` 修复（`../docs/os/input-pointer-cursor.md`）；编辑器按标准读 `getCoalescedEvents()` | ✅ 宿主已修，已在上游 main（O1）；数位板压感仍缺 |
| CSS `cursor` 被忽略，画笔轮廓下仍有系统箭头 | G22 / PC-INP-04 | 同上；编辑器写 `cursor: none` 并由 `DISPLAY` 着色器画轮廓 | ✅ 宿主已修，已在上游 main（O2）；会话侧待 acdes |
| 空闲进程的 GPU 内存（vello 每个渲染器 165 MiB） | G35 / PC-PRC-04 | 运行时空闲 2 秒后释放（`../docs/os/gpu-memory-footprint.md`）；编辑器只在尺寸变化时重画 | ✅ 空闲 footprint 728–734 → 317–321 MB |
| 笔刷输入到上屏延迟（rAF 不跟 vsync，合成队列多排一帧） | G25 / PC-PRC-07 | macOS 宿主改为跟 `CVDisplayLink` 出帧、2 个 drawable（`../docs/os/input-latency.md`）；编辑器在新运行时回归：画笔 GPU/CPU 对比最大差 1，渐变、自由变换截图核对 | ✅ 宿主已修，已在上游 main（O5）：最新输入 → 上屏 p50 61.3 → 44.5 ms；剩下约 32 ms 是 WindowServer 固有 |
| 原生 Worker 放进 `public/` 后 `acdev dev` 无限重建 | G34 | 修 acdev 的监听（`../docs/os/dev-watch-clone-loop.md`） | ✅ |
| 页面 ⇄ Backend 的瓦片通道 | PC-IPC-01、G2 | 剖析（`../docs/os/ipc-tile-path-profile.md`）：没有单点 OS 缺陷；改进在编辑器侧（视口读取、复用缓冲） | 分析完成，未改 |
| 没有 `<input type=color>` | G27 | Color 面板用 2D canvas 自绘 HSB | ✅ |
| 分块导入：没有 `crypto.subtle`；按需读的大 File 切片不能作请求体 | G12 / 新（里程碑 8） | 在 `../os/` 修复 O10、O11（`../docs/os/web-crypto-blob-body.md`）；编辑器按标准用 `crypto.subtle.digest`，缺失时记一次日志并不带块校验（Worker 仍算整文件哈希） | ✅ 宿主已修（libacde 合并请求 #2）：8 MiB SHA-256 3.5–4.2 ms |
| 大文档：macOS malloc 不归还释放的瓦片与大块 | 与 O8 同一根因（在 Worker 进程里） | 编辑器 Worker 改用 `mmap` 页面块（`native.md` §6.18），不是 OS 改动 | ✅ 8K 打开并导出后关文档：1105 → 73 MB |
| ~~模态遮罩没盖住菜单栏和面板~~ | — | **误报，已撤回**：当时凭肉眼看暗色截图下的结论；对同一张截图取样，菜单栏 31→17、选项栏 50→27、面板 43→24，全部按 ×0.55 变暗（`../docs/os/retracted/stacking-fixed-overlay.md`） | 不是缺陷 |

## 4. 当前已知不足（2026-11-23）

- **CPU 显示**没有实时预览：调整、滤镜、变换、移动的拖动过程看不到效果，确定后由 Worker 结果刷新；笔刷预览是平涂圆。
- **选区与通道**：没有 Select and Mask；色彩范围没有本地化颜色簇和按色相选择；魔棒没有抗锯齿；（新建 / 复制通道和在 Alpha 通道上绘画已在 M199 补上。）
- **移动与变换**丢弃画布外像素（Photoshop 会保留）；选区自由变换时图层蒙版不跟着变；蒙版取消链接已在 M200 补上。
- **参考线**不进历史、不存 PSD；没有智能参考线。
- **钢笔与形状**：没有自由钢笔、橡皮筋模式、自定形状；形状图层只有矩形 / 圆角矩形 / 椭圆，不能旋转，PSD 里存成像素。
- **颜色深度**：只有 8 位 sRGB；PSD 的 16 位通道转成 8 位；嵌入的智能对象作为智能对象打开和保存（native §6.74），外链、带智能滤镜或变形的仍按像素导入。
- **动作**还不能录画笔（变换、调整图层修改、图层样式已在 M201 补上）。
- **结构**：`session/session.ts` 在 M403 拆出历史、缩略图、通道视图、回执和校验五个部件后仍有 778 行，提交队列和显示程序还在里面。快捷键已在 M198 合成一张命令表（菜单项的 `keys`）。
- **文档语言**：`protocol.md` 是英文，其余中文。
- 只在 macOS 宿主上运行过；Linux、Dopame OS 会话、Windows 都没跑。

