# 编辑器代码结构（里程碑 1）

对应 ARCH-EDIT-001 v1.2.2 的模式 A（页面 + App Backend + C++17 原生 Worker）。规格在 `../Dopame-PS/SPEC`，平台事实只引用 PLATFORM-BASELINE；平台本身的修改在 `../os/`，说明在 `../docs/os/`。

## 1. 进程与数据流

```
┌──────────────────────── Dopame 应用进程（acdev 宿主窗口 / acdes 会话）────────────────────────┐
│ 页面 isolate (V8)                                                                              │
│  React UI (S7)  ── actions.ts ──►  DocumentSession (session.ts) ──► rpc.ts ──fetch('/rpc')──┐ │
│      │                                  │  ▲ receipt: affected rects                         │ │
│      │ pointer/keys                     ▼  │                                                  │ │
│  Viewport.tsx ─ DabPath ─► DocGpu (gpu/engine.ts) ── WGSL: stamp / composite / bake / display │ │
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
| `core/rpc.ts` | S1 客户端 | HTTP 帧体（`u32 json_len · json · bin`）、请求 ID、trace ID、耗时拆分（总耗时 / Backend / Worker） | SPEC-06 M2、SPEC-12 M1 |
| `core/session.ts` | S6 | 一个文档：快照、提交队列（串行、自动带 `expected_revision`）、回执应用（先取齐受影响区域和选区 mask，再在同一个同步块里上传 GPU，不出现半应用的帧）、undo/redo、历史、缩略图、CPU↔GPU golden 校验；选区 mask 的 CPU 副本（点在选区内的判断） | SPEC-02、SPEC-05 M3 |
| `core/actions.ts` | S6 | 所有用户命令（菜单、快捷键、面板共用）：文件、图层、选区、视图、颜色。`guardLayer`：隐藏 / 文字 / 蒙版目标的拒绝提示集中在这里；`commitLocal`：先在本地 bake，再提交并做 golden，出错时提示并重读图层；`commitStroke`：画布只负责逐帧的笔迹，提交在这里 | — |
| `core/ops.ts` | S6 | 编辑 op 的类型：`OpArgs`（op 名 → 参数形状，按 protocol §4）、`op(name, target, args)`、`OP_NAMES`（`Record<OpName, true>`，漏掉任何 op 都编译不过） | protocol §4 |
| `core/display.ts` | S7 | `DisplayBackend`：会话、动作、画布用到的显示接口（约 30 个方法），以及 `DisplayFactory`、`PageLoader`、`ViewState` 等共用类型。`DocGpu` 和 `CpuDisplay` 都实现它 | SPEC-05 M4 |
| `cpu/display.ts` | S7 | `CpuDisplay`：没有 WebGPU（或 `?cpu`）时使用。每帧先整张 `clearRect` 再画（运行时的 2D canvas 保留命令，铺满的 `fillRect` 不会丢掉旧命令，见工作区 `docs/os/canvas-put-image-bitmap.md`），透明棋盘格用一次图案填充（原来每格一次 `fillRect`，4K 文档每帧几千条命令，每几帧触发一次整张离屏渲染）。每块是 Worker `composite.read` 按显示级别算好的 256² 合成，放在一个 2D canvas 里；按可见范围请求（4 路并发），在 2D 上下文里缩放绘制，放大时用最近邻，坐标对齐整像素以免拼缝；缺块时退到更粗级别的块；失效按矩形和代次计算（请求进行中失效的块，到达后仍然标为过期）；笔迹在提交回执刷新前画成覆盖层；蚂蚁线由选区 mask 预先生成边缘图（最长边 ≤ 2048）；最多缓存 512 块 | SPEC-05 M4 |
| `core/layerTree.ts` | S6 | 图层组在页面上的树运算：`treeRows`（面板行：自顶向下、深度、跳过收起的组）、`planDrop`（拖放落点 → `layer.move` 的 `{parent, index}`）、`pixelSubtree`（移动组时一起偏移的图层）、`displayProgram`（与 Worker `composite_program` 相同规则的 begin / layer / end 显示程序） | protocol §3、§6 |
| `ui/SelectionOverlay.tsx`（形状草稿） | S7 | 除了选区轮廓，也画形状工具拖动中的预览（按填充色、圆角、椭圆） | — |
| `core/styles.ts` | S6 | 图层样式的默认值（与 Photoshop 相同）、对话框的页、`styleOf` / `hasEffects` | protocol §5.12 |
| `core/adjustments.ts` | S6 | 调整的两种形式互转（线上是扁平的 `{kind, ...params, lut?, points?}`，页面是 `{kind, params, lut, points}`）、名字、新调整图层的默认值、菜单里的种类顺序 | protocol §5.7 |
| `core/protocol.ts` | S6 | 启动时用 `capabilities.list` 核对页面的 op 名与 `BLEND_INDEX` 的顺序，不一致时 `console.warn` | — |
| `core/store.ts` | S7 | 应用状态与 React 订阅（`useSyncExternalStore`） | — |
| `core/perf.ts` | — | 滑动窗口 P50/P95、`[perf]` 日志（`?perf` 打开） | SPEC-12 M2/M5 |
| `core/assets.ts` | S1 客户端 | 分块数据通道（protocol §3.1）：`uploadFile` 把 File 按 8 MiB 切片、3 路并行、每块 `crypto.subtle` SHA-256、可重试错误重发、块摘要清单提交；`downloadAsset` 按 8 MiB 顺序取回（预取一块）写进保存流 | SPEC-07 |
| `gpu/atlas.ts` | S5-GPU | `PageAtlas`：每个图集两个页池（0 级；1–4 级用 rgba8，GPU 可写），2048² 纸、每页 256²；一张页表按“槽 × 级别 × 瓦片”排，条目 = 空（透明 / 蒙版 255）/ 缺（在 Worker 里，不在显存）/ 页号；每页记最近使用的帧号，每帧按预算裁剪（默认 768 + 256 MiB，`?budget=MiB` 测试用），可见与钉住的页不淘汰 | SPEC-03 M4、ARCH §6.4 |
| `gpu/engine.ts` | S5-GPU | WebGPU 设备与能力；每个文档的 GPU 状态：分级分页的图层 / 蒙版、分页的笔迹 mask（每笔重置）、按选区边界大小的选区纹理、**只覆盖可见区域、按显示级别 L 合成的纹理**（L = ⌊log₂(1/(zoom·dpr))⌋ ≤ 4，直接读 L 级页，缺页退到更粗的级别）；每帧：按可见区域请求缺的瓦片（经会话的加载器读 Worker，6 路并发）、裁剪到预算；上传 / bake 后 GPU 从 0 级降采样到 1–4 级；笔迹先把经过的 0 级瓦片取回并钉住，`endStroke` 等到齐再 bake；滤镜预览（`FILTER` 三段、覆盖纹理）；`?probe=x,y`（测试用）每帧把合成纹理在文档坐标 (x, y) 处的像素读回并打印 `[probe]`，用来检查提交交接时是否闪回 | ADR-001、SPEC-05 M6、SPEC-03 M4 |
| `gpu/layout.ts` | S5-GPU | uniform 结构的唯一定义：`UniformLayout` 按 WGSL 对齐规则算偏移，生成 WGSL `struct` 文本，并给 JS 一个按字段名写入的 writer（合成 `Params`、滤镜 `Filt` / `Pass`）；`ADJUST_CODES` 与生成的 WGSL 常量 `ADJ_*` | — |
| `gpu/filter.ts` | S5-GPU | 滤镜预览 `FilterPass`：计划（`filterPlan`：级别、taps、精确核或三次盒式）、管线、中间纹理缓存、覆盖纹理；`DocGpu` 只传入页图集、级别表与槽位 | protocol §5.11 |
| `gpu/shaders.ts` | S4-GPU | WGSL：`PAGES`（页表查找：`cellXY`、`sheetOf`、`tileIndex`）、`STAMP`（笔迹覆盖率，乘积形式与顺序无关）、`COMPOSITE`（W3C 混合 + 当前图层的实时笔迹，乘选区）、`BAKE`（把笔迹写进图层，乘选区）、`DISPLAY`（视图变换、棋盘格、从选区 mask 的 50% 边界画蚂蚁线、笔刷轮廓） | protocol §5–6 |
| `tools/dabs.ts` | S7 | 指针采样 → 笔刷印点（间距 25%，余量跨段累计） | — |
| `ui/layerStyle.tsx` | S7 | Layer Style 对话框：效果列表 + 每种效果的设置，防抖后 `amend` 提交预览，Cancel 撤销 | — |
| `ui/adjustControls.tsx` | S7 | 每种调整的控件（色阶输入框 + 直方图、曲线图、滑块），`onChange` 预览、`onCommit` 结束一次操作；Image ▸ Adjustments 对话框（`AdjustDialog`）和调整图层的 Properties 共用 | — |
| `ui/*.tsx` | S7 | 菜单栏、选项栏、工具栏、文档标签与画布（`Viewport`）、Color / Properties / Layers / History 面板、对话框；`SelectionOverlay` 画选区拖动中的形状（2D canvas 虚线），`TransformOverlay` 画变换框 | — |

### 一笔画的完整路径

```
pointerdown ─► DocGpu.beginStroke(style)
pointermove ─► getCoalescedEvents() ─► DabPath.add() ─► DocGpu.addDabs()        （只记录，不提交）
rAF         ─► DocGpu.frame(): STAMP（本帧全部印点一次派发）→ COMPOSITE（脏矩形）→ DISPLAY
pointerup   ─► DocGpu.endStroke(): 复制图层区域 → BAKE（写回图层并清 mask）
            ─► session.commit('stroke.apply', 同一份印点) ─► Backend ─► Worker（CPU 参考实现写入权威像素）
receipt     ─► layer.read(受影响矩形) ─► 同步上传覆盖 GPU 结果；HUD 打开时先回读 GPU 比对（golden Δ）
```

页面上的 GPU 结果只是预览；文档的唯一真相在 Worker（ARCH ADR-001）。同一图层上还有更新的本地笔迹未确认时，旧回执不覆盖该图层（`session.ts` 的 `#local` 计数），避免闪回。

## 3. 与平台缺口的关系（里程碑 1 实测）

| 现象 | 平台条目 | 处理 | 状态 |
|---|---|---|---|
| 笔刷的指针采样每帧只有一个、`getCoalescedEvents()` 为空壳、排队的 move 被覆盖 | G4、G33 / PC-INP-01 | 在 `../os/` 修复（`../docs/os/input-pointer-cursor.md`）；编辑器按标准读 `getCoalescedEvents()` | ✅ 宿主已修（未进上游）；数位板压感仍缺 |
| CSS `cursor` 被忽略，画笔轮廓下仍有系统箭头 | G22 / PC-INP-04 | 同上；编辑器写 `cursor: none` 并由 `DISPLAY` 着色器画轮廓 | ✅ 宿主已修（会话侧待 acdes） |
| 空闲进程的 GPU 内存（vello 每个渲染器 165 MiB） | G35 / PC-PRC-04 | 运行时空闲 2 秒后释放（`../docs/os/gpu-memory-footprint.md`）；编辑器只在尺寸变化时重画 | ✅ 空闲 footprint 728–734 → 317–321 MB |
| 笔刷输入到上屏延迟（rAF 不跟 vsync，合成队列多排一帧） | G25 / PC-PRC-07 | macOS 宿主改为跟 `CVDisplayLink` 出帧、2 个 drawable（`../docs/os/input-latency.md`）；编辑器在新运行时回归：画笔 GPU/CPU 对比最大差 1，渐变、自由变换截图核对 | ✅ 宿主已修（未进上游）：最新输入 → 上屏 p50 61.3 → 44.5 ms；剩下约 32 ms 是 WindowServer 固有 |
| 原生 Worker 放进 `public/` 后 `acdev dev` 无限重建 | G34 | 修 acdev 的监听（`../docs/os/dev-watch-clone-loop.md`） | ✅ |
| 页面 ⇄ Backend 的瓦片通道 | PC-IPC-01、G2 | 剖析（`../docs/os/ipc-tile-path-profile.md`）：没有单点 OS 缺陷；改进在编辑器侧（视口读取、复用缓冲） | 分析完成，未改 |
| 没有 `<input type=color>` | G27 | Color 面板用 2D canvas 自绘 HSB | ✅ |
| 分块导入：没有 `crypto.subtle`；按需读的大 File 切片不能作请求体 | G12 / 新（里程碑 8） | 在 `../os/` 修复 O10、O11（`../docs/os/web-crypto-blob-body.md`）；编辑器按标准用 `crypto.subtle.digest`，缺失时记一次日志并不带块校验（Worker 仍算整文件哈希） | ✅ 宿主已修（libacde 合并请求 #2）：8 MiB SHA-256 3.5–4.2 ms |
| 大文档：macOS malloc 不归还释放的瓦片与大块 | 与 O8 同一根因（在 Worker 进程里） | 编辑器 Worker 改用 `mmap` 页面块（`native.md` §6.18），不是 OS 改动 | ✅ 8K 打开并导出后关文档：1105 → 73 MB |
| ~~模态遮罩没盖住菜单栏和面板~~ | — | **误报，已撤回**：当时凭肉眼看暗色截图下的结论；对同一张截图取样，菜单栏 31→17、选项栏 50→27、面板 43→24，全部按 ×0.55 变暗（`../docs/os/retracted/stacking-fixed-overlay.md`） | 不是缺陷 |

## 4. 里程碑 1 已验证 / 未完成

**已验证（截图 + 日志，macOS 宿主，补丁运行时 `acdev-os-f7556ce-dc69ad6`，Bun Backend）**：新建文档、文档标签、画笔（GPU 实时预览 → bake → Worker 提交；golden 比对 446,022 像素最大差 1）、新建图层、拾色、混合模式（Multiply 结果正确）、历史面板与 undo/redo、缩略图、属性面板、空闲内存、Worker 监管（重启上限、SIGTERM 视为停止）。原生 Worker：31 个单元测试 + 真实进程 e2e。

**里程碑 2（与 PS 对齐，均截图 / 取样核实）**：工具按组（右下角小三角、右键或长按弹出、Shift+字母循环）；每个工具一套选项栏（未实现的选项置灰，不做假功能）；渐变工具（线性 / 径向，拖动引导线，Shift 吸附 45°）与油漆桶（容差、连续、所有图层）；标尺（⌘R）、可输入的缩放比例、方向键微移；面板标签可切换、Swatches、图层面板的种类筛选 / 锁定 / Fill 行、右键菜单、⌘ 点缩略图载入选区；Image Size（⌥⌘I）与 Canvas Size（⌥⌘C，锚点、相对尺寸）及撤销恢复尺寸；自由变换（⌘T：缩放 / 旋转 / 移动的实时预览，回车提交，Esc 取消；预览用双线性，提交用双三次，边缘差几级）。Worker 新增 `fill.flood`、`gradient.apply`、`canvas.resize`、`image.resize`、`layer.transform`（64 个单元测试）。

**里程碑 3：选区（protocol §5.6，均截图 / 取样核实，运行时 `acdev-os-d0ce00b-1240455`）**：选区是 Worker 文档状态里的 8 位 mask，进历史、可撤销；所有画像素的操作都乘选区。工具：矩形 / 椭圆选框（M 组）、套索 / 多边形套索（L 组，多边形单击加点、双击或点回起点闭合、回车闭合、Esc 取消、⌫ 删最后一点）、魔棒（W，容差 / 连续 / 所有图层）；新建 / 添加 / 减去 / 交叉四种模式（选项栏或 Shift / Option / Shift+Option）；拖动开始后 Shift 约束正方 / 正圆、Option 从中心；在选区内拖动移动选区轮廓（任何选区工具）。Select 菜单：全选、取消选择、反选（⇧⌘I）、羽化（⇧F6）；⌘ 点图层缩略图与右键 Select Pixels 载入图层透明度。

| 验证 | 结果 |
|---|---|
| 椭圆选区内画笔，GPU 预览与 Worker 结果逐像素比较 | 227,500 像素最大差 1，大于 1 的 0 个；笔迹在椭圆边缘截断 |
| 魔棒点白色 → 反选 → 羽化 5 → 新图层上渐变 | 渐变只落在螺旋笔迹上，边缘外侧取样 252→237→220→160→35（约 7 文档像素的过渡） |
| Shift + 套索 | 与原选区合并（边界 1143×650） |
| 矩形选区再 Shift+Option 椭圆 | 交叉成四分之一椭圆（364×273） |
| 取消选择后 ⌘Z | 选区恢复 |
| 多边形套索双击闭合，再在选区内拖动 | 历史记录 Polygonal Lasso、Move Selection，轮廓移动 |

Worker 侧的设计、测量与协议解读见 `docs/native.md` §6.11、§7.4、§9（39–54）：稀疏 256² 不可变瓦片，历史状态共享未改的瓦片；4000×3000 上椭圆 + 羽化 40 为 10.7 ms（10 线程），1920×1080 魔棒 0.46 ms。与 PS 不同的解读：油漆桶找区域时不看选区（只在写入时乘选区）；清除在选区内只把 alpha 乘 `1 - k`，颜色字节不变。

**图像 > 调整（protocol §5.7）**：Levels（⌘L，直方图，输入 / 灰度系数 / 输出）、Hue/Saturation（⌘U）、Threshold（直方图）、Invert（⌘I）、Desaturate（⇧⌘U），作用于当前图层并乘选区；Image 菜单支持子菜单，PS 里还没实现的调整（Curves、Exposure、Color Balance 等）列出但置灰。WGSL 的 `adjustRgb()` 与 Worker 的浮点顺序一致（HSL→RGB 用 CSS Color 4 的 `f(n)` 形式、色相两步回绕、`pow` 在 0 处保护、阈值用整数亮度）：对话框里是合成管线上的实时预览；确定后先在 GPU 上烘焙图层，再提交，与 Worker 返回的字节逐像素比较（与画笔同一路径）。

| 验证（截图 + golden，Worker `cb7ab96`） | 结果 |
|---|---|
| Invert / Desaturate，1920×1080 整层 | 2,073,600 像素最大差 0 / 1（1 为 .5 舍入的边界） |
| Hue/Saturation +116 / +39（红渐变 → 绿） | 最大差 0 |
| 椭圆选区内 Levels 灰度系数 3 | 580,580 像素最大差 0，选区外不变 |
| Threshold 预览、取消 | 预览按 128 分界；取消后取样与原图相同 |

Worker 侧（`docs/native.md` §6.12、§7.5）：4000×3000 不透明图层 10 线程 invert 2.1 ms、hue_saturation 7.8 ms，完整 `edit.commit` 5.6 / 11.5 ms。

**图层蒙版与移动选区内像素（protocol §5.8、§5.9，Worker `fd7c0c8`）**：每个图层可有一个 8 位蒙版（与图层槽位并行的 `r8unorm` 纹理数组），合成时源 alpha 乘蒙版，顺序与 Worker 相同；图层面板的蒙版缩略图（单击编辑、Shift 单击停用显示红叉、标签页显示 `Layer Mask/8`）、面板底部按钮（有选区时按选区，Option 反转）、右键菜单与 Layer > Layer Mask 子菜单（显示全部 / 隐藏全部 / 显示选区 / 隐藏选区 / 删除 / 应用 / 停用）。画笔、橡皮（画背景色）、渐变、填充、反相、清除可作用于蒙版（`channel: "mask"`）；画笔在合成管线里实时预览，松开后用渲染通道烘焙到蒙版（`r8unorm` 不能做存储纹理），再与 `mask.read` 逐字节比较。移动工具在有选区时只移动选区内像素：合成管线预览“洞 + 浮起的像素”，提交 `pixels.move`，选区一起移动，Background 层的洞填背景色。

| 验证（截图 + 取样 + golden） | 结果 |
|---|---|
| 蒙版上画黑色笔画 | 沿笔画露出下层；蒙版 484,704 像素最大差 1 |
| Shift 单击停用 / 再启用 | 红叉，整层显示；恢复 |
| 矩形选区 + 移动工具拖动 | 原处透明露出下层，像素与蚂蚁线一起移动，预览与提交一致 |
| 蒙版上从黑到白的渐变 | 图层由左向右渐显 |
| 应用图层蒙版 | 取样像素前后相同，蒙版缩略图消失，图层边界缩到 1496×1080 |

**裁剪工具与更多调整（protocol §5.3.1、§5.7，Worker `b3928ea`）**：裁剪工具（C）：整画布裁剪框、角与边手柄、三分线、框外压暗，框内拖动移动、框外拖动重画，回车提交 `canvas.crop`、Esc 复位；实测 1920×1080 裁到 1589×942，历史记录 Crop。调整新增 Curves（⌘M，直方图背景上的曲线，过控制点的自然三次样条，点击加点、拖出图删点；以 256 项查表发送，CPU 与 GPU 用同一张表）、Brightness/Contrast、Posterize。Posterize 4 与 S 曲线的 GPU/CPU 对比在 1,496,838 像素上最大差 0。Brightness/Contrast 没有通过界面验证。

**文字工具（protocol §5.10，Worker `8d59d7f`，页面 `47140c5`）**：横排文字工具（T）。单击放置后输入，画布上实时显示文字、光标和文字框；⌘Enter 提交，Esc 取消；单击已有文字图层、或双击 T 缩略图，就地重新编辑（编辑时隐藏原图层）。文字由运行时的 canvas 2D 文字引擎渲染（自动行距 120%），以原始 RGBA8 发给 Worker；图层以文字内容命名，内容改了名字跟着改（手动改过名的除外）。选项栏有字体、样式、字号、对齐、颜色和提交 / 取消；属性面板显示 Type Layer；画笔、橡皮、油漆桶遇到文字图层会提示先栅格化（Layer > Rasterize Type）。运行时探针（`experiments/text-probe`）显示：具名系统字体、中文回退、彩色 emoji、粗斜体都正常；`measureText` 的 actualBoundingBox 原来返回字体框而不是字形墨迹，已在 OS 里修复（O9，`../docs/os/canvas-text-metrics.md`）。另一个运行时差异：放在屏幕外的隐藏 textarea 在指针抬起后会失去焦点，输入框改放到文字锚点处并在编辑中自动收回焦点。未验证：输入法中文输入、多行、编辑中改字体或字号。

**滤镜（protocol §5.11，M9）**：Filter > Blur > Gaussian Blur…、Filter > Sharpen > Unsharp Mask…（Amount %、Radius 像素、Threshold 色阶；半径滑块按对数刻度，0.1–250，可直接输入）。对话框打开时在 GPU 上实时预览：`FILTER` 着色器三遍（水平 → 垂直，预乘 `rgba16float` 中间纹理 → `finish` 在显示级别 L 上双线性取样、反预乘、USM），结果作为覆盖纹理（binding 15，按图层坐标 `filterO` 取样）在合成里乘选区混入当前图层。σ / 2^L > 8 时改在更粗的级别 Lb（最多 4）上模糊，使 taps ≤ 24：8K 图在 100% 下半径 250 也只算 1/16 分辨率。确定后提交 `filter.apply`，在回执的同一帧里撤掉预览（`onApply`），不做本地 bake。预览按 Worker 的算法执行：load → 精确核 2 遍，或 3 次盒式 × 2 个方向 → finish；每遍的参数放在同一块 uniform 的 256 字节槽里。在 L0 上用 rgba32float 中间纹理（其他级别用 rgba16float），所以 L0 上与 Worker 的差 ≤ 1。HUD 打开时，确定前读回预览纹理的可见部分，提交后与 Worker 像素比较，输出 `[golden] {preview: …}`。golden 测试发现了 Worker 的两个问题：条带边界读到已经模糊过的行；透明像素的颜色字节与 GPU 不一致。两处都已修复，见 native.md §6.19。

| 检查（8K 照片，截图取样） | 结果 |
|---|---|
| 100%，高斯 40（预览在 L3 计算，15 taps） | 对话框及阴影以外，预览 ÷ 遮罩 0.55 与提交结果平均差 0.5–0.6 级 |
| 100%，USM 300% / 3 px / 0 | 远离对话框处平均差 0.70，p99 3.5（精确核 vs 三次盒式经 3 倍放大） |
| 适合屏幕（7.86%，L4），高斯 100 | 棋盘格完全抹平，画布边缘按钳位处理，无暗边 |
| 取消 | 与打开时的截图相同（只有光标所在的 38 个像素不同） |
| Worker 耗时 | 高斯 40：703 ms；USM 3 px：326 ms（8192²，10 线程） |
| golden（`e2e/filter-golden.sh`，100%，HUD 开）：高斯 0.8 / 1.5 / 3 / 7.5、USM 1.2 / 4，预览纹理与提交后 `layer.read` 逐字节比较 | 8K 照片与带 5 档 alpha 的 2048² PNG，每例 770,592 像素，最大差 1，大于 1 的 0 个 |
| 确定时是否闪回（`?probe=4094,3900` 每帧读回合成像素） | 原图 (156,95,113) → 预览 (164,94,104) → 提交后各帧 (164,94,104)，没有出现原图值 |

**里程碑 49：模糊 / 锐化工具（protocol §5）**：工具栏在减淡组前加了 Photoshop 的模糊组（水滴 / 三角图标，与 Photoshop 一样没有默认快捷键），选项栏有大小、硬度、模式（Normal）、强度（默认 50%，两工具各记各的）、“对所有图层取样”和锐化的“保护细节”（后两项暂未实现，灰显）。笔画把笔画前图层的 5×5 二项式模糊（预乘颜色、边缘像素外延）按覆盖率 × 强度混入；锐化混入 o + (o − 模糊)。拖动时合成着色器在显示级别上取同样的 25 个样本实时预览；松手后 GPU 本地烘焙（读笔画矩形外扩 2 px 的副本），Worker 算出同样的结果。

| 检查 | 结果 |
|---|---|
| colors.png（1200×800）沿 y = 400 的硬边，80 px 模糊、强度 50% | 涂过的列硬边变成两行过渡（(215,255,180)、(137,255,33)），没涂的列仍是一行跳变 |
| 同一条边另一段锐化 | 亮侧最后一行 220 → 239，暗侧红通道 55 → 29（边缘加强），没涂的列不变 |
| 每笔 GPU 烘焙与 Worker 的 golden | 最大差 1，超过 1 的像素 0；提交后 Ctrl+Alt+G 整体合成最大差 0（960 000 像素） |
| 单元测试 | 边缘取值（116 / 134、锐化 92 / 158）、画布角外延、透明图层上无暗边（α 80 / 175，颜色仍是纯红）、蒙版上拒绝 |

未验证：缩小显示时的预览按显示像素模糊（与提交结果略有不同，提交后以 Worker 为准）；“对所有图层取样”、“保护细节”、模式下拉；8K 大笔刷的耗时（这次 80 px 笔画 stroke→sync 21.7 ms）。涂抹工具留到下一个里程碑。

**里程碑 48：渐变工具五种类型与预设（protocol §5.2）**：选项栏与 Photoshop 一样有渐变拾色器和五个类型按钮（线性、径向、角度、对称、菱形），按钮缩略图用与 Worker 相同的公式画出。拾色器弹出 “Basics” 预设：前景色到背景色、前景色到透明、黑白；透明部分以棋盘格显示；“反向” 交换两端。角度渐变从拖动方向起逆时针扫一圈（接缝在拖动线上），对称渐变以起点为中心两侧镜像，菱形渐变的一个角在终点。

| 检查 | 结果 |
|---|---|
| 1920×1080 白底，菱形，从中心向右拖 227 px | 中心黑色，向外渐白，角在终点（截图） |
| 角度，从约 (605, 539) 向上拖 | 拖动线左侧起为黑，逆时针渐亮，到拖动线右侧为白（截图） |
| 前景色到透明 + 对称，叠在角度渐变上 | 起点处黑带（最暗列在物理 x 1499，期望 1500），两侧 ±80 px 内取样差 ≤ 3，再往外透出下层；Ctrl+Alt+G 整体合成 golden 最大差 0（2 073 600 像素） |
| 单元测试 | 三种新类型的 t 值与像素 golden；10 轮随机参数（每种类型两轮）与朴素实现逐字节相同 |

未验证：仿色（Dither）仍未实现；渐变编辑器（多色标、自定义预设）未做。

**里程碑 47：PSD 读写 Alpha 通道与路径（protocol §3.2）**：导出时 Alpha 通道写在合成图第 4 个通道（透明度）之后，用 1006 / 1045 资源命名（与 Photoshop 一样，第一个名字是 “Transparency”），1053 资源给透明度标 0；路径写成 2000+ 号资源（Adobe 路径记录，8.24 定点、相对画布）。读入时按同样的规则把名字对应到通道、跳过透明度，2000–2997 号资源还原成路径。导出报告里通道和路径从 “lost” 变为 “preserved”。

| 检查 | 结果 |
|---|---|
| Worker 测试：带 Alpha 通道（名字含 é）和两条子路径（闭合 / 开放）的文档导出 PSD 再打开 | 通道名一致、通道字节完全相同；路径锚点和手柄差 < 0.02 px（8.24 定点取整）；195 个测试全部通过 |
| psd-tools 1.11 读导出的文件 | 5 个通道；1006 / 1045 = ["Transparency", "Mask é"]；路径资源解码为 PathFillRule / InitialFillRule / ClosedPath；合成图 alpha 正确（写 1053 之前 psd-tools 把最后一个通道当透明度，结果全透明——据此补上 1053） |
| macOS ImageIO（sips）读同一个文件 | 合成图颜色与 alpha 正确 |
| `tools/psd-check.py roundtrip` 系统里 20 个 Photoshop 文件 | 20/20（它们的 “Edges” Alpha 通道现在被读入并写回；改 1053 之前 0/20、改名字规则之前 1/20） |

**里程碑 46：污点修复画笔（Spot Healing Brush，J 组第一个）**：不用取样，直接涂在瑕疵上：拖动时显示半透明黑色笔画（Photoshop 的样子），松手后 Worker 在笔画周围 8 个方向、1.5 倍笔刷距离处挑与笔画边框最接近的一块作源，再按修复画笔的拉普拉斯融合（protocol §5）。

| 检查（colors.png + 杂色，黑点笔刷 50 px 画在明暗交界上） | 结果 |
|---|---|
| 污点修复 90 px 涂过黑点 | 黑点消失，交界线和颗粒延续过去（交界处略有涂抹痕迹，与 Photoshop 的近似匹配模式类似）；历史 “Spot Healing Brush” |
| 笔刷与黑点同为 50 px 时 | 软边只盖住一部分，留下一道月牙（笔刷须大于瑕疵，Photoshop 同样） |
| 修复后整幅合成金样 | 960,000 像素，最大差 0 |
| Worker 测试（灰底上 4×4 黑斑修复后为底色；另以 colors.png 加 12 种杂色种子各修一次交界上的黑点，交界两侧颜色都正确——临时测试，未提交） | 194 个全部通过 |

**里程碑 45：修复画笔（Healing Brush，J）**：⌥ 点击取样（与仿制图章共用取样点和“对齐”），拖动时按仿制图章预览；松手后 Worker 在笔画区域解拉普拉斯方程（目标减源的差在笔画外固定、笔画内取调和插值，红黑 SOR），得到“源的纹理 + 目标的颜色”，按笔刷覆盖率混合（protocol §5），页面随后显示 Worker 的结果。

| 检查（colors.png 加单色高斯杂色作纹理） | 结果 |
|---|---|
| J → ⌥ 点击绿色区域 → 在红 / 橙区域横拖一笔 | 按住时：绿 / 青色带（仿制预览）；松手后：色带消失，笔画处是周围的红 / 橙色并保留杂色颗粒；历史 “Healing Brush” |
| 之后整幅合成金样 | 960,000 像素，最大差 0 |
| Worker 测试（纯白源修到灰色目标后为目标灰色、源里的暗点以相对暗度带过来、笔刷外与源不变） | 193 个全部通过 |

**里程碑 44：添加 / 删除锚点与转换点工具（钢笔组）**：钢笔组（P，⇧P 轮换）新增 Add Anchor Point（点击路径段，在最近点用 de Casteljau 分割插入平滑锚点，曲线形状不变）、Delete Anchor Point（点击锚点删除）、Convert Point（点击锚点变为角点；从锚点拖出成对的平滑手柄；拖已选锚点的手柄则单独移动该手柄）。都在页面里算出新的子路径后用 `path.set` 提交，一步一条历史。

| 检查（1109×254 文档，椭圆选区生成的工作路径，4 个锚点） | 结果 |
|---|---|
| Add Anchor Point 点击右上 45° 处 | 该处出现新锚点，曲线形状不变；历史 “Add Anchor Point” |
| Delete Anchor Point 点击左端锚点 | 锚点删除，路径经剩下的锚点重连；历史 “Delete Anchor Point” |
| Convert Point 点击底部锚点 / 再从它向右拖 | 先变成尖角，再拉出左右对称的手柄、曲线变平滑；两条 “Convert Point” |

**里程碑 43：参考线与对齐吸附（View ▸ Guides / Snap / Lock Guides / Clear Guides / New Guide…）**：从上 / 左标尺拖出水平 / 垂直参考线（青色 1 px），移动工具可拖动参考线、拖出画布即删除；⌘; 显示 / 隐藏、⇧⌘; 吸附开关、⌥⌘; 锁定参考线；New Guide 对话框按方向和像素位置添加。吸附：矩形 / 椭圆选框、形状工具的起止点，以及移动工具拖动图层时图层的左 / 中 / 右（上 / 中 / 下）边，在 8 个屏幕像素内吸到参考线或画布边。参考线是页面里每个文档的状态，v1 不进历史、不存进 PSD、不随崩溃恢复（与 Photoshop 的差别）。

| 检查（1109×254 文档） | 结果 |
|---|---|
| 从上标尺、左标尺各拖出一条 | 画布上出现青色水平线和垂直线（x ≈ 349） |
| 移动工具把灰色图层（x = 349）右移 40 px 再左移 37 px | 吸附打开：回到 x = 349（吸到参考线）；⇧⌘; 关闭吸附后同样两次拖动：x = 352 |
| 移动工具把垂直参考线拖到画布左边外 | 参考线消失，水平线保留；历史没有多出步骤 |

**里程碑 42：填充对话框与裁切（Edit ▸ Fill… ⇧F5，Image ▸ Trim…）**：Fill 对话框按 Photoshop 的“内容”（前景色 / 背景色 / 黑色 / 50% 灰色 / 白色）和不透明度填充选区或整层（混合模式只有正常，界面标明）；Trim 对话框按透明像素、左上角或右下角像素颜色，在勾选的上 / 下 / 左 / 右边裁掉与基准相同的部分（读合成图找边界，`canvas.crop` 提交）。

| 检查（三个矩形的 1920×1080 文档） | 结果 |
|---|---|
| Image ▸ Trim…（左上角像素颜色，四边） | 画布变为 1109×254，正好是矩形的外接框；历史 “Trim” |
| 新图层 + 矩形选区 → ⇧F5 → 内容 50% Gray → OK | 选区里填入 (128, 128, 128)（截图取样）；历史 “Fill” |

**里程碑 41：排列、对齐与分布（Layer ▸ Arrange / Align / Distribute）**：Arrange 子菜单与快捷键 ⇧⌘] 置为顶层、⌘] 前移一层、⌘[ 后移一层、⇧⌘[ 置为底层（在同级图层之间移动，不能移到 Background 下面，Background 本身不能排列）；Align（有选区时为 “Align Layers to Selection”）顶边 / 垂直居中 / 底边 / 左边 / 水平居中 / 右边：对齐到选区，否则对齐到所选图层的合并边界（只选一个图层时对齐到画布）；Distribute（选 3 个以上图层）按边或中心均匀分布。都用已有的 `layer.move` / `layer.translate`，一步一条历史。

| 检查（1920×1080，三个矩形形状图层） | 结果 |
|---|---|
| 选中三个图层 → Layer ▸ Align ▸ Top Edges | 三个矩形顶边对齐；历史 “Align” |
| Layer ▸ Distribute ▸ Horizontal Centers | 中心间距相等（屏幕上 376 / 374 px，55% 缩放取整）；历史 “Distribute” |
| 只选 Rectangle 3：⌘[、⇧⌘]、⇧⌘[ | 顺序依次变为 R2 > R3 > R1、R3 > R2 > R1、R2 > R1 > R3 > Background（停在 Background 上方）；历史 Send Backward、Bring to Front |

**里程碑 40：方框模糊与动感模糊（Filter ▸ Blur，protocol §5.11）**：模糊子菜单新增 Box Blur（半径）与 Motion Blur（角度、距离），都有实时预览。方框模糊复用高斯模糊的方框通道（每方向一个方框）；动感模糊沿 Bresenham 直线取整数偏移求预乘平均，页面算出同一份偏移表交给着色器，所以预览与 Worker 逐位一致。Worker 的方框流程从写死“三个方框”改成按方框表循环。

| 检查（colors.png 1200×800，HUD 打开） | 结果 |
|---|---|
| Filter ▸ Blur ▸ Box Blur…（半径 10），回车 | 中间的硬边变柔；预览 vs Worker：960,000 像素，最大差 0 |
| Filter ▸ Blur ▸ Motion Blur…（0°，10 px），回车 | 预览 vs Worker：960,000 像素，最大差 0；历史 Box Blur、Motion Blur |
| Worker 测试（单点在方框模糊后为 5×5 均值、0° / 90° 动感模糊为 11 像素的横 / 竖线、距离 0 拒绝；高斯模糊结果不变） | 192 个全部通过 |

**里程碑 39：添加杂色（Filter ▸ Noise ▸ Add Noise，protocol §5.11）**：对话框有数量（0.1–400%）、分布（平均 / 高斯）、单色和预览。杂色来自像素坐标、通道和种子的整数哈希（PCG），高斯用四个均匀数相加（只用加乘），所以 GPU 预览与 Worker 结果逐位相同；每次打开对话框换一个种子。

| 检查（colors.png 1200×800） | 结果 |
|---|---|
| Filter ▸ Noise ▸ Add Noise…（12.5%，平均）| 对话框打开时画布上即有颗粒预览；回车后历史 “Add Noise” |
| 打开 Performance HUD 后再做一次：预览 vs Worker 结果 | 960,000 像素，最大差 0 |
| 提交后整幅合成金样 | 最大差 0 |
| Worker 测试（数量范围、均值、彩色 / 单色、同种子相同 / 不同种子不同、非法数量拒绝） | 191 个全部通过 |

**里程碑 38：减淡 / 加深 / 海绵工具（O，protocol §5）**：工具栏新增 O 组（Dodge、Burn、Sponge，⇧O 轮换）。减淡 / 加深的选项栏有范围（阴影 / 中间调 / 高光）和曝光度，海绵有模式（降低 / 增加饱和度）和流量；大小、硬度与画笔共用。Worker 在笔画覆盖率上按亮度权重改色调（公式见 protocol §5，alpha 不变），GPU 预览与本地烘焙用同一个 WGSL `toneStroke`。

| 检查（colors.png 1200×800） | 结果 |
|---|---|
| O → 中间调 50% 横拖一笔；按住时截图 vs 提交后 | 一条变亮的带；74 个像素差 1（8 位取整），没有差大于 1 的；历史 “Dodge Tool” |
| ⇧O 加深一笔、⇧O 海绵（降低饱和度）一笔 | 上面一条变暗、下面一条变灰；历史 Burn Tool、Sponge Tool |
| 每步之后整幅合成金样 | 960,000 像素，最大差 0 |
| Worker 测试（减淡 / 加深中间调的精确值、高光权重、海绵降低 / 增加饱和度、非法范围拒绝） | 190 个全部通过 |

**里程碑 37：仿制图章工具（Clone Stamp，S，protocol §5 Clone Stamp）**：工具栏画笔下方新增仿制图章。⌥ 点击设定取样点，之后的笔画把当前图层在取样偏移处的像素按笔刷覆盖率 × 源 alpha 画上来；选项栏有画笔大小 / 硬度 / 不透明度 / 流量（与画笔共用）、Aligned（对齐：第一笔之后偏移固定，取消勾选则每笔从取样点重新开始）、Sample: Current Layer 和取样点坐标；没设取样点时按 Photoshop 的提示拒绝。GPU 预览在合成着色器里按偏移采同一张图层纹理；松手后的本地烘焙把偏移处的区域拷到第二张临时纹理与笔画区域对齐，所以预览、本地结果与 Worker 结果一致。

| 检查（colors.png 1200×800） | 结果 |
|---|---|
| S → ⌥ 点击黄色区域（270, 224）→ 在蓝 / 品红区域横拖一笔 | 笔画处出现取样点附近的黄绿 → 青色像素，随笔画向右对齐移动；选项栏 “Source 270, 224”；历史 “Clone Stamp” |
| 按住未松开时截图 vs 松开提交后截图 | 整个画布 0 个像素不同 |
| 提交后整幅合成金样（GPU 显示 vs Worker） | 960,000 像素，最大差 0 |
| Worker 测试（偏移复制、半不透明度混合、透明源不改变像素、蒙版上拒绝） | 189 个全部通过 |

**里程碑 36：图像旋转、变换预设、裁剪到选区（protocol §5.19）**：Image 菜单新增 Image Rotation（180° / 90° 顺时针 / 90° 逆时针 / 水平翻转画布 / 垂直翻转画布，无损，图层、蒙版、通道、选区、路径、形状都跟着转）和 Crop（裁到选区外接矩形）；Edit ▸ Transform 新增 Rotate 180° / 90° CW / 90° CCW / Flip Horizontal / Flip Vertical（对当前图层，有选区时只对选中像素；矩阵的中心取整到像素网格、最近邻采样，所以不改变任何像素值）。顺带修正：裁剪、画布大小、图像大小以前不移动路径，现在路径与像素一起移动 / 缩放。

| 检查（colors.png 文档，4 个图层） | 结果 |
|---|---|
| Image ▸ Image Rotation ▸ 90° Clockwise | 画布变为 800×1200，原上边到了右边，图层尺寸互换；历史 “Rotate 90° Clockwise” |
| 再 90° Counter Clockwise，与旋转前的截图比较 | 画布 0 个像素不同（只有笔刷光标圈的位置不同） |
| 选 Layer 2 → Edit ▸ Transform ▸ Flip Horizontal，两次 | 第一次色块左右镜像、边界不变；两次后该区域 0 个像素不同 |
| 矩形选区 → Image ▸ Crop | 画布变为 621×373（选区外接矩形）；历史 “Crop” |
| Worker 测试（90° 后像素位置、来回无损、180° / 翻转两次还原、选区 / 路径 / 形状跟着转、非法参数拒绝、裁剪移动路径） | 188 个全部通过 |

**里程碑 35：剪切 / 拷贝 / 粘贴、合并拷贝、通过拷贝 / 剪切的图层（protocol §5.18）**：Edit 菜单新增 Cut（⌘X）、Copy（⌘C）、Copy Merged（⇧⌘C）、Paste（⌘V）；Layer ▸ New 子菜单新增 Layer…、Layer via Copy（⌘J）、Layer via Cut（⇧⌘J）。拷贝取选区外接矩形里的像素并乘选区覆盖率（无选区时取整层 / 整幅合成），存在页面里的剪贴板，可跨文档粘贴；粘贴为活动图层上方的新图层、位置与拷贝时相同。剪切 / 通过剪切在 Background 上用背景色填洞（与 Photoshop 一致）。无选区时 ⌘J 复制图层。顺带修正快捷键冲突：⇧⌘E 原来同时绑了 Export As PNG 和 Merge Visible（后者永远触发不了），Export As 改为 Photoshop 的 ⌥⇧⌘W。

| 检查（colors.png 1200×800） | 结果 |
|---|---|
| 矩形选区 → ⌘C → ⌘V，移动工具拖开 | 新图层 “Layer 1”（187×124）是选区内容；状态栏 “Copied 187 × 124 px.”；历史 Paste、Move |
| 选 Background，新选区 → ⇧⌘J，拖开 | “Layer 2”（199×137）带走选区像素，Background 原位置填白色（背景色）；历史 “Layer via Cut” |
| 选区覆盖 Layer 1 的一块和背景 → ⇧⌘C → ⌘V → 隐藏 Layer 1 | 合并粘贴的 “Layer 3”（248×174）与原合成一致：隐藏前后整个画布 0 个像素不同 |
| Worker 测试（通过拷贝的范围与内容、Background 上通过剪切的填充与撤销、无选区时整层拷贝 / 剪切被拒、粘贴的位置与内容、尺寸不符被拒） | 187 个全部通过 |

**里程碑 34：图层样式渲染提速（用火焰图找热点，native.md §6.29）**：4096² 画布上的大图层同时开投影、描边、外发光、内阴影、内发光、斜面、渐变叠加时，每次重算 342 ms → 180 ms（2048²：45 ms）；斜面 126 → 59 ms、渐变叠加 31 → 15 ms。三处改动：距离变换按 16 列分条带（列方向不再逐元素缺缓存）且两张距离图在一次渲染里共享；逐像素循环交给线程池（主线程串行从约 58% 墙钟降到 6%）；渐变的三角函数每块只算一次。Worker 测试 186 个全过，页面整幅金样最大差 1。

**里程碑 33：填充图层（Layer ▸ New Fill Layer ▸ Solid Color / Gradient，protocol §5.17）**：图层菜单和图层面板底部的“调整”按钮菜单（与 Photoshop 一样排在调整图层前面）新增纯色 / 渐变填充图层（Pattern 置灰）。新建时用前景色（渐变为前景色 → 背景色、线性 90°）；有选区时自动带上选区蒙版。填充图层覆盖整个画布，图层面板显示填充缩略图 + 蒙版缩略图；属性面板编辑颜色、渐变起止色、线性 / 径向、角度、缩放、反向，每次改动一步历史（“Edit Fill Layer”）。画笔等像素工具提示先 Layer ▸ Rasterize Fill Content；改画布 / 图像大小时按新画布重画；移动只动蒙版。日志恢复保留填充图层。与 Photoshop 的差别：Photoshop 新建时会先弹拾色器 / 渐变填充对话框，这里直接用前景 / 背景色建好、在属性面板里改。

| 检查（1920×1080，WebGPU） | 结果 |
|---|---|
| 椭圆选区 → Layer ▸ New Fill Layer ▸ Gradient… | 新图层 “Gradient Fill 1”：渐变缩略图 + 椭圆蒙版缩略图，画布上只在椭圆里看到黑→白（下→上）的渐变；历史 “New Fill Layer”；整幅合成金样最大差 1，差大于 1 的 0 个 |
| 页面重载后 Recover | 填充图层、蒙版和属性面板都在；金样最大差 1 |
| 属性面板 Style 改为 Radial | 缩略图变为以画布中心为圆心的径向渐变，椭圆里向画布中心变暗；历史 “Edit Fill Layer”；金样最大差 1 |
| Worker 测试（纯色铺满、修改、像素工具拒绝、移动不变、选区蒙版、渐变取值、改画布大小重画、栅格化后可画、撤销回到填充图层；恢复后仍可编辑） | 186 个全部通过 |

**里程碑 32：斜面和浮雕（Bevel & Emboss）**：Layer Style 列表最上面（与 Photoshop 一致）新增 Bevel & Emboss：样式（内斜面 / 外斜面 / 浮雕 / 枕状浮雕）、深度、方向（上 / 下）、大小、软化、角度、高度、高光与阴影各自的混合模式 / 颜色 / 不透明度；方法只有“平滑”（雕刻清晰 / 柔和未做，界面上标明）。Worker 用到边缘的精确距离做高度剖面，平滑后按光照方向算法线明暗，输出高光、阴影两张效果栅格（protocol §5.12 有公式），页面作为两个伪图层显示在内阴影与描边之间；向下合并一起烘焙。

| 检查（1920×1080，上一里程碑的矩形：渐变叠加 + 内发光） | 结果 |
|---|---|
| fx ▸ Bevel & Emboss…，大小调到约 30 px，OK | 左边缘提亮、右 / 下边缘压暗、四角斜接，内斜面的典型外观 |
| 整幅合成金样（Ctrl+Alt+G） | 2,073,600 像素，最大差 1，差大于 1 的 0 个 |
| Worker 测试（120° 光：左 / 上为高光、右 / 下为阴影、中间平；方向“下”对调；外斜面只在外侧；浮雕两侧都有；枕状浮雕内亮外暗；非法样式 / 高度拒绝；向下合并与合成一致） | 184 个全部通过 |

**里程碑 31：图层样式——内发光与渐变叠加（protocol §5.12）**：Layer Style 对话框和 fx 菜单按 Photoshop 的顺序新增 Inner Glow（混合模式 / 不透明度 / 颜色 / 源：居中或边缘 / 阻塞 / 大小）和 Gradient Overlay（混合模式 / 不透明度 / 两色渐变预览 / 起止颜色 / 反向 / 线性或径向 / 角度 / 缩放，按图层边界对齐）。内发光由 Worker 生成效果栅格（与内阴影共用“边缘光”计算，去掉偏移），页面作为伪图层 `<id>::inner_glow` 显示在图层与内阴影之间；渐变叠加像颜色叠加一样在着色器里逐像素算（页面先把渐变线算成系数，Worker 用同一公式），在颜色叠加之前。向下合并时一起烘焙。

| 检查（1920×1080，黑色矩形形状图层 545×364，WebGPU） | 结果 |
|---|---|
| fx ▸ Gradient Overlay…（默认黑→白、90°） | 矩形从下黑到上白；fx 菜单与对话框列表按 Photoshop 顺序出现两个新效果 |
| 再勾 Inner Glow（默认 5 px，Screen 浅黄） | 矩形暗的下边缘内侧出现浅黄细边；大小调大后四周内侧明显发光 |
| 两次的整幅合成金样（Ctrl+Alt+G，GPU 显示 vs Worker 合成） | 2,073,600 像素，最大差 1，差大于 1 的 0 个 |
| Worker 测试（边缘 / 居中两种源的衰减方向、线性 0° / 90° / 反向 / 径向的取值、颜色叠加在渐变之上、向下合并与合成一致、非法参数拒绝） | 183 个全部通过 |

**里程碑 30：工作路径的曲线拟合**：从选区生成的路径改用 Schneider 的三次贝塞尔拟合（最小二乘求手柄长度、牛顿法重参数化、误差超过容差就在最差点按中心切线拆开，接点保持平滑），角点按 4 px 弦的转角（> 60°）检测、保留像素角的精确位置，近似直线的段收成直线；没有角点的闭合形状从上边中点起分四段，所以椭圆和 Photoshop 一样是上 / 右 / 下 / 左 4 个锚点（里程碑 27 时约 44 个）。

| 检查 | 结果 |
|---|---|
| colors.png 上椭圆选框（约 448×286）→ 路径面板 “Make work path from selection”，取消选区看路径 | 4 个锚点，在椭圆的上 / 右 / 下 / 左端点，曲线与原蚂蚁线重合；历史 “Make Work Path” |
| Worker 测试：矩形 → 4 个精确角点；椭圆 40×20 / 70×50 / 90×70 容差 2 → 各 4 个（容差 0.5 → 4–8 个）；矩形 + 椭圆的并集 → 矩形角精确、5–14 个锚点；路径回转为选区面积差 < 3% | 182 个全部通过 |

**里程碑 29：变换选区（Select ▸ Transform Selection）**：与自由变换同一个变换框（缩放 / 旋转 / 移动、Shift 约束、回车提交、Esc 取消），只变换选区本身，像素不动。拖动中蚂蚁线实时跟着变：显示着色器的蚂蚁线判断加一个逆矩阵（GPU 显示与 CPU 显示都支持），提交 `selection.transform`（双线性重采样选区）。

| 检查（colors.png 1200×800） | 结果 |
|---|---|
| 矩形选区 → Select ▸ Transform Selection，拉宽到 127.8%、旋转 −11.3° | 拖动中蚂蚁线沿斜框；回车后历史 “Transform Selection”，选区 494×310（斜矩形） |
| 提交前后（无蚂蚁线的区域） | 0 个像素不同；预览与提交的差别只在中心标记 |
| Worker 测试（移动并拉宽、撤销、移出画布 → 无选区、无选区 / 奇异矩阵拒绝） | 182 个全部通过 |

**里程碑 28：自由变换选区内的像素（protocol §5.5）**：有选区时 ⌘T 的变换框套在选区（与图层内容的交集）上，只变换选中的像素：原位置留下透明（Background 图层填背景色，与 Photoshop 一致），变换后的像素合成回图层，选区跟着同一个矩阵变换；变换期间蚂蚁线隐藏（Photoshop 也如此）。预览复用移动选区像素的“浮动”着色器路径，加一个逆矩阵（双线性采样，`floatOn = 2`）；提交为双三次。整数平移与 `pixels.move` 逐位相同。形状图层仍按几何变换（忽略选区）。

| 检查（colors.png 1200×800，Background，WebGPU） | 结果 |
|---|---|
| 矩形选区后 ⌘T，拖右下角放大到 148.5%，回车 | 只有选区内容放大，其余不动；历史 “Free Transform”；选区变为 536×337 |
| 上一步预览截图 vs 提交后截图 | 变换区域内部最大差 1（双线性预览 vs 双三次提交）；变换区域外 0 个像素不同；差别只在变换框手柄 / 中心标记处 |
| 撤销后缩小到 58.7% 并旋转 −16.8°，回车 | 原位置填白色（背景色），旋转后的选区蚂蚁线沿斜矩形；预览 vs 提交：内部最大差 1，外部 0 |
| Worker 测试（只动选中像素、留下透明洞、Background 填充、整数平移 = `pixels.move`、空选区 / 透明锁拒绝） | 181 个全部通过 |

**里程碑 27：从选区生成工作路径**：路径面板底部 “Make work path from selection” 可用（有选区时）：Worker 沿像素边界追踪选区 50% 的边，简化（容差 2 px，Photoshop 默认；里程碑 30 起为曲线拟合），转角大于 60° 的为角点、其余为平滑点；新路径叫 “Work Path” 并被选中。

| 检查（1600×1000） | 结果 |
|---|---|
| 椭圆选框（700×467）后点该按钮 | 画布上出现沿椭圆的闭合路径（约 44 个平滑锚点）；路径面板出现 “Work Path”；历史 “Make Work Path” |
| Worker 测试（矩形 → 正好 4 个角点、椭圆 → 平滑点且回转为选区面积差 < 3%、两块 → 两条子路径） | 178 个全部通过 |

（里程碑 30 改为曲线拟合，见上。）

**里程碑 26：色彩范围（protocol §5.6.2）**：Select ▸ Color Range…：对话框浮在画布右侧、不挡画布，在图像上单击取样（⇧ 加取样，最多 32 个，色块列在对话框里），颜色容差 0–200，选择：取样颜色 / 高光 / 中间调 / 阴影；对话框里有灰度预览（页面按同一公式在粗一级的合成图上计算），确定后 Worker 的 `selection.color_range` 生成软选区。

| 检查（1200×800 色相 × 明度测试图） | 结果 |
|---|---|
| 在浅绿处单击取样，容差 40 → 120 | 预览的白色区域随容差变大、边缘柔和 |
| 确定 | 蚂蚁线围出与预览相同形状的浅绿区域；历史 “Color Range” |
| Worker 测试（相近颜色在容差 40 / 20 下的完全与部分覆盖、两个取样、高光 / 阴影、只看图层时透明处不选） | 177 个全部通过 |

**里程碑 25：合并图层、合并可见图层、拼合图像**：⌘E 在多选时为 Merge Layers（菜单项名字随之改变），单选时仍是向下合并；⇧⌘E 合并所有可见图层到最上面的可见图层（隐藏图层保留）；Layer ▸ Flatten Image 把全部可见内容压到白底上成为一个不透明的 “Background”，丢弃隐藏图层。三者都是 Worker 的 `layer.merge`：被合并的图层单独合成（样式、调整、不透明度、填充都烘进去），结果成为一个普通、可见、100% 的像素图层；与 Photoshop 一样，混合模式只对合并在一起的图层起作用。

| 检查（1600×1000，三块黑色方块，Layer 2 不透明度 50%） | 结果 |
|---|---|
| 选 Layer 2 + Layer 1，⌘E | 两层变为一层 “Layer 2”（100%），画布区域截图前后逐像素相同；历史 “Merge Layers” |
| Layer ▸ Flatten Image | 只剩 “Background”，画布区域逐像素相同；历史 “Flatten Image” |
| Worker 测试（带投影 / 填充 / 正片叠底的合并保持合成结果、隐藏图层、拼合到白底、非最上面的目标被拒） | 176 个全部通过 |

**里程碑 24：修改选区与描边（protocol §5.6.1）**：Select ▸ Modify 子菜单：Border…、Smooth…、Expand…、Contract…、Feather…（Photoshop 的位置），各自一个像素数输入框（“Apply effect at canvas bounds” 置灰：画布边缘不收缩，与 Photoshop 默认一致）。Edit ▸ Stroke… 按 Photoshop 的对话框：宽度、颜色（前景色）、位置（内部 / 居中 / 外部）、不透明度。Worker 用图层样式的同一个精确距离变换计算（扩展的角是圆的）。

| 检查（1600×1000） | 结果 |
|---|---|
| 矩形选区（699×388）后 Select ▸ Modify ▸ Expand… 60 | 选区变为 819×508、四角圆；历史 “Expand” |
| Edit ▸ Stroke… 宽度 12、居中、黑色 | 沿圆角选区一圈 12 px 黑边；历史 “Stroke” |
| Worker 测试（扩展 / 收缩的精确边、圆角、边界两侧、平滑去掉 1 像素毛刺、整画布收缩保留边缘、三种描边位置的精确像素列） | 175 个全部通过 |

**里程碑 23：多选图层**：图层面板里 ⇧ 点击选中活动图层到该行之间的所有行，⌘ 点击（在名字上；缩略图上的 ⌘ 点击仍是载入像素选区）加选 / 减选；选中的行都高亮，最后点的是活动图层。对多选：删除（面板的删除按钮，一次 “Delete Layers”）、编组（⌘G，Worker 的 `layer.group` 加 `with`，保持叠放顺序）、移动工具拖动与方向键微移（所有选中图层一起，一步历史）。选中组里的图层随组一起动、不重复处理（`DocumentSession.selectedTop`）。

| 检查（1600×1000，三块黑色方块分在背景、Layer 1、Layer 2） | 结果 |
|---|---|
| 选 Layer 2 后 ⇧ 点击 Layer 1，移动工具向下拖 | 两行都高亮；两块方块一起下移，背景上的不动；历史一步 “Move” |
| ⌘G | 新建 Group 1，里面 Layer 2 在上、Layer 1 在下；历史 “Group Layers” |
| 撤销后再多选两层，点删除按钮 | 两层一起删除；历史 “Delete Layers” |
| Worker 测试（多层编组的顺序、父子、嵌套选择与拒绝） | 173 个全部通过 |

**里程碑 22：外发光与内阴影（protocol §5.12）**：图层样式对话框按 Photoshop 的顺序列出：混合选项、描边、内阴影、颜色叠加、外发光、投影（fx 菜单同样顺序）。外发光：混合模式（默认滤色）、不透明度、颜色（默认浅黄 #ffffbe）、扩展、大小；内阴影：混合模式（默认正片叠底）、颜色、不透明度、角度、距离、阻塞、大小。Worker 派生两张新栅格（与投影 / 描边一起缓存），页面作为伪图层 `<id>::glow`（投影之上、图层之下）和 `<id>::inner`（图层之上、描边之下）显示；向下合并按同样顺序烘焙。对话框里回车即确定。

| 检查（1600×1000，黑底上一块白色矩形，WebGPU） | 结果 |
|---|---|
| fx ▸ Outer Glow…（大小约 40 px），再勾选 Inner Shadow（大小 30 px），确定 | 矩形外一圈浅黄光晕、矩形内左上边缘灰色内阴影；图层行显示 fx；历史 “Layer Style” |
| Ctrl+Alt+G 整图合成对比 | 1,600,000 像素最大差 1 |
| Worker 测试（外发光颜色与衰减、内阴影只暗受光反面的边、阻塞范围、样式 JSON、向下合并 = 合成） | 172 个全部通过 |

**里程碑 21：路径选择与直接选择工具**：Type 之后的 A 组：路径选择工具（黑箭头）拖动整条子路径；直接选择工具（白箭头，⇧A 轮换）单击选中锚点（实心并显示手柄），拖动锚点（连同手柄），拖动选中锚点的手柄时平滑点的另一侧手柄保持反向、长度不变（按住 Option 则各自独立），Delete 删除选中的锚点（子路径不足三点时不再闭合，删空的路径整条删除）。在路径外按下时会选中光标下的路径。拖动中画布上实时预览，松开时一次 `path.set`，历史 “Drag Path” / “Drag Anchor Point” / “Drag Handle” / “Delete Anchor Point”。全部在页面完成（`core/paths.ts` 的命中测试与几何函数），Worker 不变。

| 检查（1600×1000） | 结果 |
|---|---|
| 路径选择工具在路径内拖动 | 路径整体平移，像素与选区不动；历史 “Drag Path” |
| 直接选择工具拖动锚点 | 该锚点移动、变为实心；历史 “Drag Anchor Point” |
| 选中平滑点后拖动一侧手柄 | 另一侧手柄反向转动、长度不变，曲线随之改变；历史 “Drag Handle” |
| 选中锚点后按 Delete | 锚点删除，剩三个锚点仍闭合；历史 “Delete Anchor Point” |

**里程碑 20：钢笔工具与路径面板（protocol §5.16）**：工具栏 Type 之前的钢笔工具（P）：单击加角点，拖动加平滑点（手柄跟随指针、对称），单击开放子路径的第一个锚点闭合，Enter / Esc 结束当前子路径；没有选中路径时第一下新建 “Work Path”，否则往选中的路径里加。画布上按 Photoshop 的样子画选中的路径：细线、空心方锚点、正在放置和最后一个锚点的手柄，拖动时预览将要加上的那段曲线。路径面板（Paths 页）列出路径（缩略图 + 名字，Work Path 斜体），点击选中、双击改名、⌘ 点击载入为选区（⇧ 加、⌥ 减）；底部按钮：用前景色填充路径、用画笔描边路径、载入为选区、删除。⌘Enter 把选中的路径变成选区。路径存在文档里（Worker），随撤销、日志恢复；描边路径在页面按画笔间距沿展平的路径生成印点，再提交一次 `stroke.apply`。

| 检查（1600×1000，WebGPU） | 结果 |
|---|---|
| 钢笔：三次单击 + 一次拖动 | 三个角点、一个平滑点（拖动中显示两侧手柄和预览曲线）；历史 “Work Path”、“Add Anchor Point” ×3 |
| 单击第一个锚点 | 路径闭合，历史 “Close Path”；路径面板出现斜体 “Work Path” 和缩略图 |
| 填充路径（前景黑）、交换颜色后描边路径（白色 30 px 画笔）、⌘Enter | 路径内填黑、沿路径一圈白色描边、蚂蚁线沿曲线；历史 Fill Path / Stroke Path / Make Selection，各 6–18 ms |
| Worker 测试 `test_paths.cpp`（2 个）+ 恢复测试 | 169 个全部通过 |

**里程碑 19：更多调整（protocol §5.7）**：Image ▸ Adjustments 的曝光度（Exposure / Offset / Gamma Correction，线性光里计算）、自然饱和度（Vibrance / Saturation）、色彩平衡（阴影 / 中间调 / 高光三档单选，青-红、洋红-绿、黄-蓝，保持明度，⌘B）、黑白（六个色相权重，Photoshop 默认 40/60/40/60/20/80，⌥⇧⌘B）、渐变映射（默认前景色 → 背景色，反向）都可用；同样的五种也能做调整图层（图层面板的半黑半白按钮，按 Photoshop 的顺序），属性面板里改参数。预览在 GPU 上：新增着色器代码 9–13；色彩平衡的三通道偏移表（按 8 位明度 256 项 × 3）由页面和 Worker 用同一公式各自算出，放在调整查表缓冲里（预览占前 768 项，之后每个用表的调整图层按表长分块）。Worker 侧逐通道的曝光度走 256 项表，其余四种逐像素浮点计算，并照常用于蒙版 / 通道（`adjust_mask_lut`）和调整图层合成（`AdjustMap`）。

| 检查（1200×800 色相 × 明度 × 饱和度测试图，100%，`?perf`） | 结果 |
|---|---|
| 黑白（默认）确定：GPU 烘焙预览 vs Worker 结果（`[golden]`） | 960,000 像素差 0 |
| 渐变映射（反向）/ 曝光度（约 +2）/ 自然饱和度（+70）/ 色彩平衡（中间调 红 +60、黄蓝 −50，保持明度） | 最大差 1 / 0 / 1 / 1，没有差大于 1 的 |
| 新建黑白调整图层，再在属性面板把红色拖到 264；每次 Ctrl+Alt+G 整图合成对比 | 两次都差 0；历史 “New Black & White Layer”、“Modify Black & White Layer” |
| Worker 测试 `test_adjust_more.cpp`（6 个：每种与独立的双精度参考值比较，调整图层合成 = 破坏性结果） | 167 个全部通过 |

**里程碑 18：选区补全——快速蒙版、存储 / 载入选区、重新选择（protocol §5.15）**：Q 键、工具栏色块下方的按钮或 Select ▸ Edit in Quick Mask Mode 进入快速蒙版：选区变成名为 Quick Mask 的临时通道，未选中的地方盖 50% 红色（Photoshop 的默认），画笔 / 橡皮 / 渐变 / 填充 / 调整都画在这个通道上（黑色 = 不选，白色 = 选，灰色 = 部分选），与图层锁无关；再按 Q 变回选区。标签页标题显示 “Quick Mask/8”。画笔预览走图层蒙版的同一条着色器路径（显示程序末尾加一个只有蒙版页的伪图层 `::quickmask`，op 4 着色），所以预览与 Worker 的结果一致。Select ▸ Save Selection… / Load Selection… 按 Photoshop 的对话框（目标 / 来源通道、名字、反相、四种运算）；Select ▸ Reselect（⇧⌘D）找回上次取消的选区。通道面板（Layers 旁的 Channels 页）列出 RGB / 红 / 绿 / 蓝（合成图缩略图）、Alpha 通道和快速蒙版；⌘ 点击通道缩略图载入选区（⇧ 加、⌥ 减、⇧⌥ 交），双击改名，底部按钮载入 / 存储 / 删除。通道随撤销、日志恢复、画布大小 / 图像大小变化。画布大小和图像大小不再丢掉选区。

| 检查（1600×1000，WebGPU） | 结果 |
|---|---|
| 矩形选区后按 Q | 选区外 50% 红色，选区内不变；标题 “Quick Mask/8”；工具栏按钮为按下状态；历史 “Quick Mask” |
| 快速蒙版里用黑色画笔横穿选区：按下未松开时截图 vs 提交后截图（画布区域） | 1,712 个像素差 1（浮点预览 vs 8 位结果），没有差大于 1 的；选区内多出一条红带，被锁定的图层像素不变 |
| 再按 Q | 蚂蚁线变成两个矩形（选区减去画过的带）；历史 “Clear Quick Mask” |
| Select ▸ Save Selection…，OK | 通道面板出现 “Alpha 1”，缩略图是白色矩形中间一条黑带；历史 “Save Selection” |
| ⌘D 后 ⇧⌘D | 选区回来，与之前相同；历史 Deselect、Reselect |
| ⌘D 后 ⌘ 点击 Alpha 1 缩略图 | 选区载入；历史 “Load Selection” |
| 页面重载、Worker 重启后 Recover | Alpha 1 和选区都在 |
| Worker 测试 `test_channels.cpp`（4 个）+ 恢复测试 | 161 个全部通过 |
| 7680×4320 文档（`?perf`）：进入快速蒙版（无选区）/ 有矩形选区时 / 快速蒙版里画一笔 / 退出 | 3.8 / 27.9 / 19.5 / 46.5 ms（Worker 0.16 / 0.58 / 2.6 / 0.87 ms）。首次读通道和蒙版只读 Worker 存了值的范围（快照里的 `stored`），其余按缺省值由显示层按需分页读：进入从 54 ms 降到 3.8 ms；退出的 40 ms 是读回整个选区（与 M18 之前相同） |

**里程碑 17：图层锁定（SPEC-01 的图层属性；protocol §5.14）**：图层面板 “Lock:” 一行的按钮按 Photoshop 的顺序：锁定透明像素、锁定图像像素、锁定位置、（画板防自动嵌套，未实现，灰）、锁定全部。点一下切换，历史 “Lock Layer” / “Unlock Layer”，可撤销。被锁的图层行右侧有锁标记（全部锁定为实心，部分锁定为半透明）；锁只因上层组或 “锁定全部” 而生效时按钮显示为暗的 “开”。组的锁作用于组内所有图层。页面在发命令前按有效锁拦下并在状态栏提示 Photoshop 的句子（“Could not use the eraser tool because the layer is locked.”），Worker 同样拒绝（`INVALID_ARGUMENT`，整批回滚）。锁定透明像素时画笔预览用着色器模式 3（`mix(dst.rgb, color, s)`，alpha 不变），与 Worker 的结果一致。锁随日志恢复、随 PSD（`lspf`）导入导出。

| 检查（1600×1000 白底文档，黑色矩形图层，WebGPU） | 结果 |
|---|---|
| 点 “锁定透明像素”，白色画笔横穿、斜穿矩形 | 白色只出现在矩形里，矩形外和下层红色图层上没有；按钮为开、行尾半透明锁 |
| 画笔按下未松开时截图 vs 松开提交后截图（画布区域） | 2,074 × 1,294 像素中 2 个差 1，其余相同（预览 = Worker 结果） |
| 锁定透明像素时用橡皮擦 | 没有新历史；状态栏 “Could not use the eraser tool because the layer is locked.” |
| 再点 “锁定全部”，移动工具拖动 | 没有 “Move”；状态栏 “Could not use the move tool because the layer is locked.”；行尾锁变实心 |
| Worker 测试 `test_locks.cpp`（4 个）+ 恢复测试 | 透明锁下整张不透明填充 / 画笔 / 模糊后 alpha 逐像素不变；各锁的拒绝；组的锁；向下合并；PSD 往返；恢复后 `locks` 相同。全部 157 个测试通过 |

**里程碑 16：形状图层（SPEC-01 MUST 3 的 VectorPlaceholder）**：工具栏新的 U 组：矩形、圆角矩形、椭圆工具（Shift+U 轮换）。在画布上拖动画出形状（坐标对齐整像素；Shift 正方形 / 圆，Option 从中心），拖动中按填充色画预览，松开建一个形状图层（前景色填充，名字 “Rectangle 1” 等）。选项栏有填充色和圆角半径。属性面板对形状图层显示 W / H / X / Y、圆角半径和填充色，回车或离开输入框即提交 `shape.update`。移动工具、轴对齐的自由变换、图像大小都改几何后重画，边缘不糊；画笔等像素工具提示先栅格化（Layer ▸ Rasterize Shape）。

| 检查（`?perf`，1600×1000 白底文档） | 结果 |
|---|---|
| U 工具拖矩形 | 拖动中预览为半透明红色 + 蓝边；松开后图层 “Rectangle 1”，历史 “Rectangle Tool”，属性面板 “Rectangle” |
| Shift+U 换圆角矩形、椭圆各画一个 | 图层 “Rounded Rectangle 1”、“Ellipse 1”；圆角、椭圆抗锯齿边正常 |
| 属性面板把椭圆 W 改成 500 | 历史 “Edit Shape”，椭圆变宽且边缘仍锐利；Ctrl+Alt+G 1,600,000 像素差 0 |
| 页面重载、Worker 重启后 Recover | 三个形状图层和几何都在 |
| 在椭圆上用画笔 | 没有新历史（提示先栅格化） |
| 移动工具拖椭圆 | 历史 “Move”，属性面板 X / Y 421 / 616 → 544 / 554；差 0 |

**里程碑 15：图层样式（SPEC-01 MUST 3 的 Effect 节点）**：投影、描边（外 / 内 / 居中）、颜色叠加，以及真正的填充不透明度。入口：图层面板的 fx 按钮（菜单）、Layer ▸ Layer Style ▸ …、右键 Blending Options…、双击图层上的 fx 标记。Layer Style 对话框按 Photoshop 的布局：左边效果列表带勾选框，右边是选中效果的设置（混合模式、颜色、不透明度、角度、距离、扩展、大小 / 位置），Blending Options 页有 Opacity 和 Fill Opacity；从某个效果打开时自动勾上。拖动即预览（防抖后用 `amend` 提交），OK 只留一步 “Layer Style”，Cancel 撤销这一步。图层面板的 Fill 滑块可用，带样式的图层显示 fx。描边也投影、图层挖空投影，与 Photoshop 默认一致。

| 检查（`?perf`，1920×1080，黑色矩形图层） | 结果 |
|---|---|
| fx ▸ Stroke…，颜色 #ff0000、大小 22 | 外描边 22 px、圆角；历史只有一步 “Layer Style”；Ctrl+Alt+G 2,073,600 像素差 0 |
| 页面重载、Worker 重启后 Recover | 描边还在；差 0 |
| Drop Shadow，距离 31、大小 21 | 阴影由矩形 + 描边一起投出、向右下偏移；差 1 |
| Color Overlay #2060ff | 矩形变蓝（着色器内完成）；差 1 |
| Fill 滑块拖到 0 | 历史 “Fill Opacity”；矩形内部变成背景白（挖空投影），描边和外面的阴影保留；差 1 |
| 打开 Stroke 改大小后 Cancel | 历史回到打开前那一步，画布与之前逐像素相同（只差光标） |
| 在这个 Fill 0 的图层上画一笔 | 笔迹周围自动出现描边和阴影；差 1 |
| ⌘E 合并向下 | 画布与合并前最大差 1；合并后差 0 |
| `?cpu` 显示 | Ctrl+Alt+G 差 0；与 GPU 截图只在硬边缘差 1 像素宽（55% 缩放下重采样不同）和光标 |

**里程碑 14：调整图层（SPEC-01 MUST 3 的 Adjustment 节点）**：Layer ▸ New Adjustment Layer（Brightness/Contrast、Levels、Curves、Hue/Saturation、Invert、Posterize、Threshold），图层面板底部的调整按钮，Properties 旁的 Adjustments 页。新图层带白色蒙版，缩略图位置显示调整图标；选中时目标总是蒙版（标题栏 “Layer Mask/8”），画笔在蒙版上擦掉调整，与 Photoshop 一致。Properties 面板显示它的设置（与 Image ▸ Adjustments 对话框共用 `AdjustControls`）：拖动时只改显示程序里的参数（GPU 实时预览），松开、离开输入框或回车才提交一步 `adjustment.update`；Reset、显示 / 隐藏、删除。双击图层的调整图标打开 Properties。曲线保存控制点，重新打开还能继续编辑。Properties 面板过高时滚动，不再挤掉图层列表。

| 检查（`?perf`，渐变图 1200×800） | 结果 |
|---|---|
| 新建 Hue/Saturation（默认值） | 画面不变，Ctrl+Alt+G 差 0 |
| 拖 Hue 到 131 | 拖动中历史不变；松开后多一步 “Modify Hue/Saturation Layer”；拖动中的画面与提交后逐像素相同；绿色取样 (78,162,24) → (24,53,162)；差 1 |
| 在它的蒙版上用黑色画一笔 | 笔迹处回到原图颜色；蒙版 golden 差 0，合成差 1 |
| 再加 Curves，在曲线上拖一个点 (64,64) → (64,140) | 历史 “Modify Curves Layer”；合成差 3（2,335 个大于 1）。隐藏色相饱和度后只剩曲线：差 0 —— 是陡曲线放大了下面一层的 ±1 |
| 页面重载、Worker 重启后 Recover | 两个调整图层、曲线控制点、蒙版笔迹都在；差不变 |
| ⌘G 把 Curves 放进组（穿透） / 组改 Normal（隔离） | 取样不变 / 曲线效果消失，与只有色相饱和度时相同；差 1 |
| Image ▸ Adjustments ▸ Levels（对话框改成共用控件后的回归） | 历史 “Levels”，图层 golden 差 0 |
| `?cpu` 显示 | Ctrl+Alt+G 差 0；与 GPU 截图只差笔迹软边（81% 缩放下的重采样）和光标 |

**里程碑 13：图层组**：Layer ▸ New Group / Group Layers（⌘G）/ Ungroup Layers（⇧⌘G），图层面板底部的文件夹按钮，右键菜单的 Group from Layers / Ungroup Layers。图层面板按树显示：组行有展开三角和文件夹图标，组内图层缩进；拖到组行中间 = 移进组（放在最上面），拖到行的上 / 下半 = 放在它上面 / 下面（与它同级；展开的组行下沿 = 组内最上面）。组的混合模式下拉多一项 Pass Through（新组的默认值），选别的模式即隔离。移动工具可以拖整个组（预览时组内每个图层一起偏移）；画笔、橡皮、油漆桶、渐变、调整、滤镜、自由变换、添加蒙版对组给出 “target layer is a group” 的提示，不提交。属性面板显示 Group 和组内容的边界。PSD 的组按真正的组打开和保存（里程碑 10 时是拍平的）。崩溃恢复保留组结构。

| 检查（`?perf`，Apple M4，渐变图 1200×800 + 白色 Difference 图层） | 结果 |
|---|---|
| ⌘G 成组（Pass Through） | 画面不变：矩形内仍是反相 (231,90,90)；整张合成 GPU vs `composite.read`（Ctrl+Alt+G）960,000 像素差 0 |
| 组改为 Normal（隔离） | 矩形内变成纯白 (255,255,255)（Difference 只在组内对透明背景起作用），矩形外不变；差 0 |
| 组不透明度 51% | 矩形内 (142,211,211)；差 1，大于 1 的 0 个 |
| 隐藏组 | 矩形内回到原图 (24,165,165)（= 255 − 反相值）；差 0 |
| 收起 / 展开组；新图层拖进组、再拖出到组上面 | 行列表分别为 Group 1 · Background / Group 1 · Layer 3（缩进）· Layer 1 · Background / Layer 3 · Group 1 · … |
| 移动工具拖组 | 拖动中的画面与提交后相同；属性面板 X 300→362、Y 201→238；差 1 |
| ⇧⌘G 解组，⌘Z | 组消失，差 0；撤销后组回来，差 1 |
| 选中组用画笔 | 没有新的历史记录 |
| 换新 Worker 后 Recover | 组、组内图层、Normal 51% 都在；差 1 |
| `?cpu` 显示 | Ctrl+Alt+G 差 0；与 GPU 画面截图相比，只有矩形边缘 1 像素（81% 缩放下两种重采样不同）和笔刷光标不同 |

**里程碑 12：崩溃恢复（SPEC-10）**：Worker 每一步先把新瓦片写进按内容寻址的 pack 并 `fsync`，再写 journal 记录。Worker 被杀掉后，后端会重启它；页面从 “worker exited” 或 `NOT_FOUND document …` 发现这一情况，对每个打开的文档调用 `document.recover`，原位替换，保留缩放和平移，并在状态栏说明恢复到第几步、撤销历史没有保留。下次启动时，Recover Documents 对话框列出上次没有关闭的文档，旧格式的 journal 标为不可恢复。

| 检查 | 结果 |
|---|---|
| 新建文档 → 新建图层 → 两笔 → 矩形选区 → 添加蒙版 → 取消选择，然后 `kill -9` Worker，再画一笔 | 这一笔失败，触发恢复：D8 → D9，第 6 步；画布与 kill 前相同（不同的 70 个取样点都在笔刷光标的圆圈上） |
| 带着这个文档停掉应用，再启动 | 对话框列出该文档，点 Recover 后画布与停之前逐像素相同（277,376 个取样点，差 0） |
| 启动时遗留的旧 journal（没有 pack） | 列为 “cannot be recovered (written by an older version)”，Discard 删除 |

**里程碑 11：没有 GPU 时的 CPU 显示（SPEC-05 M4：“无 GPU、GPU 丢失、驱动报错后 CPU fallback 可完成基础编辑”）**：WebGPU 初始化失败，或地址带 `?cpu` 时，文档用 `CpuDisplay`：画面由 Worker 按显示级别合成好（`composite.read` 新增 `level`），页面只负责拼块、缩放和叠加层；编辑照常经 Worker 提交。之前没有 WebGPU 时编辑器打不开任何文档；Dopame OS 会话在 `render: cpu`（没有 GPU 的虚拟机）下就是这种情况。

| 检查（`?cpu&perf`，截图取样） | 结果 |
|---|---|
| 新建文档 + 笔刷 | 提交后由 Worker 合成刷新；修复前块边界有浅色接缝（目标坐标是小数），对齐整像素后，整行取样全白 |
| 8K PSD（带蒙版的笔迹图层）在适合屏幕下 | 64 块，每块 Worker 约 1.3 ms；与 GPU 显示比较：平均差 0.91，p99 6；较大的差值出现在 1 像素宽的笔迹上和光标圆圈处 |
| 8K 照片高斯模糊 60 px，再放大到 100% | Worker 885 ms，画面刷新为模糊后的结果；一帧约 1.2 ms |
| 矩形选区 | 蚂蚁线沿选区边缘显示 |
| GPU 模式回归 | 滤镜 golden PASS，笔刷 golden 差 0 |

**里程碑 10：PSD（protocol §3.2，STD-021 的基本路线）**：File ▸ Open 能打开 PSD / PSB；File ▸ Save As…（⇧⌘S）保存为 PSD。有内容被改动或丢失时，弹出 PSD Compatibility 对话框，分 Changed / Not kept / Kept 三栏列出（打开和保存都会）。分组展平；类型图层、智能对象按像素读入；调整图层、图层效果丢失，都写在报告里（细节见 native.md §6.20）。

| 检查 | 结果 |
|---|---|
| 系统自带的 23 个 Photoshop 文件（`tools/psd-check.py roundtrip`，psd-tools 独立解码） | 23/23：读入的图层像素与 psd-tools 逐字节相同，名字、可见性（含隐藏的组）一致；再导出后 psd-tools 读回，属性与像素一致，合成图 ≤ 1 |
| psd-tools 生成的 raw / RLE / ZIP / ZIP 预测 PSD | 4/4 |
| 与文件里 Photoshop 自己的合成图比较 | 22 个不同文件中 20 个差 ≤ 3；`traffic-lights`（矢量蒙版、剪贴组）与 `PageGradient`（图层效果）差得多，两者的报告都列出了这些损失 |
| 界面里打开 `traffic-lights_2.psd` | 对话框列出 5 个展平的组、3 个忽略的矢量蒙版；保留 4 个图层、3 个蒙版 |
| 8K 两图层（带蒙版）另存为 PSD，再打开 | 导出 1.36 s（399 MB），打开 0.66 s；重新打开后画布截图与保存前逐像素相同（180,900 个取样点，差 0） |

**顺带修复的 GPU 蒙版问题（在 M10 的 8K 测试里发现，之前就存在）**：
- 蒙版页的“空”只表示 255。从选区建的蒙版缺省值是 0，所以选区外每块全 0 的瓦片都要占一页。8K 需要约 1024 页，超过 768 页的预算后被淘汰；而 `maskAt` 在条目为空、或各级都缺页时返回 1.0（显示）。结果是缩小视图下蒙版外的笔迹又露了出来。Worker 的合成是对的。
- 现在每个槽位有自己的缺省值（`PageAtlas.setSlotFill`）：`write` / `ensure` / 读回 / 降采样都用它，`LayerMeta.maskValue` 传给 `maskAt`；缺省值变了，就先把该槽位的页全部标为缺失。
- `claimLevel` 以前给每个非缺失的级别瓦片都分配页（8K 蒙版的 1–4 级共 340 多页，超过 256 的预算）。现在只在对应的 0 级源瓦片里有存储页时才分配。`#downsample` 改成先分配所有级别的页、再编码各个 pass，避免页池扩容销毁纹理后，同一个编码器里前面的 pass 还引用着旧纹理（以前的 WebGPU validation error）。
- 验证：重新打开后，缩小视图下笔迹停在蒙版边缘；在蒙版缺省为 0 的区域画白色，蒙版 golden 差 0（182,688 像素）；滤镜 golden 与笔刷 golden 不变。

**解耦（2026-11-22 审查后）**：Worker 端 op 注册表按功能拆分（native.md §1）；页面端 op 有类型，启动时与 Worker 核对；uniform 结构从 `gpu/layout.ts` 一处生成；滤镜预览从 `DocGpu` 拆到 `gpu/filter.ts`；画布不再拼协议 op。还没做（行为不变的机械拆分，留到下一轮）：
- `DocGpu` 里的页面驻留 / 加载与笔迹缓冲拆成 `gpu/residency.ts`、`gpu/stroke.ts`。
- 菜单快捷键与 `App.onKey` 合并成一张命令表。
- `kernel.cpp` 的导入导出与读取拆成单独的文件。
- 11 个对话框共用一个外壳组件。

**已知代价（已测，交给运行时修）**：选区存在时蚂蚁线每 100 ms 重画一次画布，运行时“2 秒没有新内容才修剪 vello 缓冲池”的条件一直不成立：同一进程有选区时 footprint 1180 MB，取消选择空闲 35 秒后 814 MB。另外长时间运行的开发进程里有约 385 MB `MALLOC_LARGE (empty)`（已释放、仍计入 footprint 的大块，3–4 MB 一块，和瓦片传输大小一致）；开关 5 个文档（754→748 MB）和 5 次页面重载（748→720 MB）都不再增长，所以不是泄漏。两项都在 `../os/` 处理，见 `../docs/os/gpu-memory-footprint.md`。

**未完成 / 未验证**：
- CPU 显示（里程碑 11）没有实时预览：调整、滤镜、自由变换、移动的拖动过程看不到效果，确定后由 Worker 结果刷新；笔刷预览是把印点画成平涂圆，不是 GPU 的笔迹 mask；蚂蚁线是静止的。
- 选区：没有 Select and Mask；色彩范围没有“本地化颜色簇”和按色相（红色 / 黄色…）选择；魔棒没有抗锯齿。通道：不能新建空通道、不能单独查看 / 在 Alpha 通道上绘画（只有快速蒙版可画）、通道眼睛开关不可用，CPU 显示下快速蒙版没有红色覆盖（只看蚂蚁线变化）。
- 移动图层和自由变换丢弃画布外像素（PS 会保留）；选区自由变换时图层蒙版不跟着变；蒙版不能与图层取消链接。
- 参考线不进历史、不存 PSD、不随恢复；没有智能参考线和网格。
- 钢笔没有自由钢笔和橡皮筋模式，没有自定形状、图案填充图层；形状图层只有矩形、圆角矩形、椭圆，没有描边属性（可以用图层样式的描边）、不能旋转（需先栅格化）、PSD 里存成像素；图层样式有投影、外发光、内阴影、内发光、斜面和浮雕、描边、颜色叠加、渐变叠加（两色、线性 / 径向；斜面浮雕只有“平滑”方法、没有光泽等高线 / 纹理；没有光泽、图案叠加，渐变编辑器只有起止两色），组和调整图层不能加样式，PSD 不读写样式（`lfx2`），没有“效果”子列表和单个效果的眼睛开关，样式参数不能在画布上拖动调整；调整图层不能向下合并，PSD 里的调整图层读写都没做（打开时报告丢失，保存时不写、效果留在合成图里），Properties 里没有直方图；图层组没有组蒙版、不能合并组（Merge Group）、不能多选图层一起成组，收起状态不进文档；文字只有点文字（无段落文字、字符 / 段落面板）。
- 显存：图层页面按可见区域与显示级别驻留、按预算淘汰（里程碑 8）；蒙版变化时仍整块读入（有单独的较小预算）；缩小视图下的调整 / 笔刷 / 变换预览是在 L 级像素上近似（PS 同样如此），确定后由 Worker 回执刷新。变换提交后偶见一列瓦片边界的亮缝（合成纹理残留，下一次重新合成即消失，GPU 页面数据经 golden 校验无误，原因未定位）。Journal 有检查点与压缩（native §6.28：1,000 笔后瓦片包 822 → 66 MiB，恢复 1,353 → 11 ms）；插件；Agent 网关只保留入口（返回 501）。
- 文档 `protocol.md` 是英文，其余是中文，后续统一。
- Linux / Dopame OS 会话、Windows 均未运行。

**里程碑 8：大文档（protocol §3.1，均截图 / 取样核实，运行时 `acdev-os-46d8860-9647c4f`，Bun 1.4.5，Apple M4）**

| 方面 | 之前 | 之后 |
|---|---|---|
| 能打开的文件 | PNG，≤ 60 MiB（整文件一个请求） | PNG / JPEG，任意大小（分块资产，单个 ≤ 4 GiB）；File ▸ Open / Place Embedded / Export As PNG / JPEG |
| 打开 193 MiB 8192² PNG | 被拒绝 | 约 1.2 s（上传 326 ms、解码 627 ms、GPU 载入 255 ms）；导出再读回逐像素相同 |
| Worker 打开 8K 后 / 导出后 / 关闭后 | 833 / 1112 / 1105 MB | 275 / 309 / 73 MB（流式解码 + `mmap` 页面块） |
| 运行时打开 8K 单层文档 | 2144–2337 MB（GPU 1957 MB），GPU 载入 266–272 ms | 376 MB（GPU 188 MB），GPU 载入 9.5 ms：分页图集 → 只合成可见区域 → 按显示级别懒加载、按预算淘汰 |
| 16384² 文档 + 两个 8K 图层 | 光背景就要 1 GiB 显存 | 运行时 442 MB（GPU 188 MB） |
| 校验 | — | 笔刷（1080p、8K 上 2600 万像素）、橡皮、选区内笔刷、选区内反相、蒙版绘制的 GPU/Worker golden 最大差 0–1；GPU 合成与 Worker 导出的合成一致 |

细节：Worker 侧 `native.md` §6.4、§6.17、§6.18、§7.7；协议 `protocol.md` §3.1；OS 侧 `../docs/os/web-crypto-blob-body.md`。
