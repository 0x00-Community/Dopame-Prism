# 页面架构说明（`apps/editor-ui/src`）

页面这一侧的不变量、数据表示和资源归属。模块总表在 [architecture.md](architecture.md) §2，GPU 内部见 [gpu.md](gpu.md)，用户命令见 [commands.md](commands.md)。文件路径相对 `apps/editor-ui/src`（后端在 `apps/editor-backend`）。

## 1. `DocumentSession`（`core/session.ts`）

一个会话对应 Worker 里的一个文档，加上一个显示后端（`DisplayBackend`，由启动时注入的 `DisplayFactory` 创建，见第 7 节）。

### 1.1 提交队列

- `commit`、`undo`、`redo` 都串在同一个 `#queue` 上，严格按调用顺序执行；前一个失败不影响后一个（`then(run, run)`），队列本身吞掉错误，调用者拿到的 promise 仍然会 reject。
- `expected_revision` 在**轮到它执行时**才取 `snapshot.revision`，所以排队中的提交总是基于前一个回执之后的版本。
- `transaction_id` 同时用作幂等键和 trace id。`amend: true` 让 Worker 用这次提交替换上一历史步骤（同名时），对话框预览就靠它只留下一步。
- `idle()` 在队列里所有已排的提交、撤销、重做都应用完之后 resolve；动作播放每步之间等它。

### 1.2 回执的应用顺序（`#apply`）

1. 会话已关闭则直接返回；画布尺寸变了走 `#reshape`（新建显示后端、全部重载，旧后端无论成败都在 `finally` 里销毁）。
2. **先取齐数据**：对回执里每个受影响的矩形，按显示后端当前驻留的级别（`residentRects`）读像素；同时读选区 mask 和图层蒙版（并发上限 `PARALLEL` = 6）。`channel` 为 `mask`、`fill` 的矩形不在这里读；效果通道（`shadow`、`stroke`、`glow`、`inner`、`inner_glow`、`satin`、`bevel_highlight`、`bevel_shadow`）换成效果伪图层 id。
3. HUD 打开且带 `verify` 时做 golden 对照（[gpu.md](gpu.md) §8）。
4. **在同一个同步块里一次换上**：替换快照；释放消失的图层的显示资源；修正当前图层（被删时取最上面一层，新建的图层成为当前图层）；保留仍存在的多选；调用 `onApply`；换选区 mask 和图层蒙版；校正 `maskTarget`；对新建和刷新的区域 `invalidate`、上传取到的像素；`#pushLayers` 生成新的显示程序。这样画面不会出现半应用的帧。
5. 之后刷新历史列表、请求缩略图、通知订阅者（`changed`）。

### 1.3 本地提交计数（`#local`）

`commitLocal`（`core/actions/internal.ts`）先在 GPU 上把结果 bake 进图层，再提交，提交带 `localLayer`。`#local` 记每个图层还在排队的本地提交数：入队时加一，回执应用后减一，减到 0 时 `display.unpin(layer)`（笔画期间钉住的页可以淘汰了）。回执应用时若该层还有更新的本地提交在排队（计数 > 1），就**不重读**这一层的像素（画面上已经是更新的状态，重读会闪回旧值），`localMask` 时也不重读它的蒙版，golden 也只对最后一个做。提交失败时 `commitLocal` 报错并 `reloadLayers` 整体重读。

### 1.4 显示用的伪图层 id

显示后端只认 id，下面这些 id 不是 Worker 的图层，`#readPixels` / 加载器按 id 的形状分派：

| id | 含义 | 读取 |
|---|---|---|
| `<layer>::<channel>` | 图层样式的效果栅格（`core/layerTree.ts` 的 `EffectChannel`、`effectId`、`parseEffectId`） | `layer.read` 带 `channel` |
| `::quickmask`（`QUICK_MASK_LAYER`） | 快速蒙版通道，走与图层蒙版相同的蒙版页 | `channel.read`（通道 `Q`） |
| `<layer>@<step>@<entry>` | 历史记录画笔的源：该层在第 step 个历史步骤时的像素；`entry` 是那一步的 `transaction_id`（0 步为 `snapshot`），让之后不同的同号步骤区分开 | `layer.read` 带 `step` |

- `historySourceId`：源步骤超过当前历史游标时退回 0；换源时释放上一个伪图层；新槽在被 `invalidate` 标为缺页之前读作空，之后按需加载。
- `#effects` 记上一次显示的效果伪图层，下一次 `#pushLayers` 时不再出现的那些归还槽位。
- 有显示槽的节点（`#slotNodes`）：除组以外的全部——像素层，以及为了蒙版的调整图层。组只影响合成程序。

### 1.5 其他状态

- **选区 mask** 的 CPU 副本（`mask`）：按 `generation` 判断是否要重读，按行分块读（每块 ≤ 8 MiB）；`selected(x, y)` 以 128 为界。
- **图层蒙版** 的代次记在 `#layerMaskGen`。第一次读蒙版或通道时只读 Worker 实际存了值的区域（`stored`），其余是缺省值，由显示后端填（未加载的页取槽的填充值）；之后的整体刷新（撤销、缺省值改变）读全部（`core/sessionUtil.ts` `firstRegion`）。快速蒙版通道走同一条路径。
- **`maskTarget`**：调整图层没有像素，选中它时总是以蒙版为目标（`setActive`）；当前图层没有蒙版时清掉。
- **多选**：`selectedIds` 总是包含当前图层；`selectedTop` 是作为整体移动的那些（自上而下，所选组里面的图层不单独列出）。
- **`#adjusting`**：Properties 面板编辑调整图层时的参数，`adjustment.update` 提交生效之前只用于显示（`previewAdjustment`）。
- **缩略图**：图层缩略图防抖 120 ms；通道缩略图（`requestChannelThumbs`）防抖 200 ms，在长边 ≤ 256 的级别上读合成和各通道，再用 `boxThumb` 盒式缩到 64 px；颜色缩略图是合成的 R、G、B 三张灰图加 RGB。`boxThumb` 把透明区域合到白底上，和 Photoshop 的通道缩略图一样。

### 1.6 关闭

- `close(notifyWorker = true)`：置 `#closed`，清掉缩略图和通道缩略图的定时器，等队列排空后发 `document.close`（失败忽略），销毁显示后端。恢复流程（`core/recovery.ts`）用 `close(false)`：重启后的 Worker 已经没有这个文档。
- 关闭之后才轮到执行的提交 / 撤销抛 `DocumentClosed`；`core/actions/internal.ts` 的 `report` 只记日志、不在状态栏提示它（关闭文档不应看起来像出错）。已在途的回执到达时 `#apply` 直接返回。
- 工厂方法（`create`、`duplicate`、`fromSnapshot`、`openAsset`）首次加载失败时关闭会话再抛出，不泄漏显示资源和 Worker 文档。

## 2. 图层树：扁平顺序（`core/layerTree.ts`）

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
- `core/actions/internal.ts` `topLevel`：顶层节点，自上而下（组代表它的内容）。

## 3. 显示接口里的字段（`core/display.ts`）

- `LayerDisplayMeta.op`：`layer` / `begin` / `end` / `adjust` / `quickmask`；`quickmask` 是快速蒙版通道，显示为 Photoshop 的红色覆盖层（只有蒙版页）。`atop`：剪贴层，source-atop 混合（保留剪贴组的 alpha）。`overlay`：颜色叠加，在着色器里作用到图层像素（protocol §5.12）。`gradient`：渐变叠加，在 `overlay` 之前作用。`mask`：0 无蒙版，1 启用，2 停用。
- `FloatMove.inverse`：选中像素自由变换时的逆矩阵 `[a, b, c, d, e, f]`（此时 `dx`、`dy` 不用）。
- `ViewState.selectionInverse`：Select ▸ Transform Selection 时蚂蚁线经这个逆矩阵绘制。

## 4. 应用状态（`core/store.ts` `AppState`）

只列含义不明显的字段：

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
| `cloneSource` / `cloneOffset` | 仿制图章 ⌥ 点击的源点；（Aligned）从绘制点回到源点的偏移，由设源后的第一笔确定 |
| `guides` / `guideDrag` | 每个文档 id 的参考线；正在拖的那条（移动已有参考线时带 `index`） |
| `patterns` | Edit ▸ Define Pattern 加入的图案（页面上的预设，同 Photoshop） |
| `showGrid` / `snapGrid` / `gridSpacing` / `gridSubdivisions` | View ▸ Show ▸ Grid、View ▸ Snap To ▸ Grid：每 `gridSpacing` 个文档像素一条网格线，`gridSubdivisions` 个细分（Photoshop 的 Preferences ▸ Guides, Grid） |
| `samplers` | 颜色取样器的点（最多四个，文档像素），显示在 Info 面板 |
| `ruler` | 标尺工具的测量线（文档像素） |
| `transform` | 自由变换：`selection` = 只变换选中的像素（protocol §5.5）；`outline` = Select ▸ Transform Selection（只动选区，不动像素）；`quad` = 角或边被当作任意四边形拖过（Skew / Distort / Perspective），`mode` 来自 Edit ▸ Transform 或 ⌘ 拖动 |
| `macros` / `macroSelection` / `macroRecording` / `macroPlaying` | 动作面板：组、当前选择、正在录制 / 播放的动作 |

## 5. 类型说明（`core/types.ts`）

- `LayerNode.mask.stored`：Worker 实际存了值的区域，区域外蒙版取 `default`（protocol §3）。`clipped`：剪贴到下一层（protocol §6.3）。`fill_layer`：kind 为 `fill` 时的填充规格（protocol §5.17）。`adjustment`：kind 为 `adjustment` 时线上的调整，扁平的 `{kind, ...params, lut?}`（protocol §5.7）。
- `LayerLocks`：Photoshop 的四把锁（protocol §5.14）。`ShapeSpecWire`：形状图层的几何，文档像素（protocol §5.13）。`FillLayerWire`、`LayerStyleSpec`：线上的填充层与图层样式（protocol §5.17、§5.12）。
- `PathAnchor`：`[x, y, in_x, in_y, out_x, out_y]`（protocol §5.16）。`ChannelInfo`：Alpha 通道，快速蒙版是带 `quick_mask` 的那个（protocol §5.15）。
- `StrokeStyle`：`finger` 涂抹的 Finger Painting 从 `color` 开始；`cloneId` 仿制 / 历史记录画笔取源像素的显示图层（默认是图层自己）；`toneRange` Dodge / Burn 的 0 阴影、1 中间调、2 高光；`cloneOffset` 绘制点 (x, y) 复制图层在 (x − dx, y − dy) 处的像素；`angle` / `roundness` 笔尖；`lockAlpha` 透明像素被锁，画笔保留每个像素的 alpha（protocol §5.14）。
- `Adjustment.points`：曲线的控制点（`lut` 由它算出）。
- `FilterPreview`：各滤镜的参数（protocol §5.11）。`hsMode` HSB/HSL 写入 R、G、B 的顺序；`variance` / `strength` Fibers（1..64）；`kernel` / `scale` / `offset` Custom 的 5×5 核（行优先）；`tileCount` / `maxOffset` Tiles 的块数（沿短边）与最大偏移（%）；`edge` Trace Contour 描哪一侧（`threshold` 是色阶）；`offsetX` / `offsetY` / `undefinedAreas` Offset；`windMethod` / `windFrom` Wind（8 px）或 Blast（24 px），从左或右；`amplitude` / `waveType` Wave，`ridges` / `zigStyle` ZigZag（`amount` 是它的 Amount）；`cell` Mosaic 的格子尺寸；`foreground` / `background` Clouds 在背景（0）和前景（1）之间；`mode` Polar Coordinates 的方向，`wavelength` Ripple 的波长（Size）；`height` Emboss；`distribution` / `monochromatic` Add Noise；`angle` / `distance` Motion Blur。`box` / `canvas` 由页面为预览填写：效果作用的框和画布尺寸（录制动作时去掉，播放时重算）。
- `MacroCommand`：动作里录下的一条命令及其设置，播放时调用同一个命令（`core/macros.ts`）。代码里叫 “Macro”，以免和 `core/actions.ts` 重名。`MacroSelection`：动作面板选中的组、组里的动作，或动作里的一步。
- `Guides`：水平参考线在文档 y，竖直参考线在文档 x；每个打开的文档一份，只在页面里（v1 不存盘、不恢复）。

## 6. 辅助模块

### 6.1 参考线与吸附（`core/guides.ts`）

`guidesOf(doc)` 取文档的参考线。`guideAt` 找 4 个屏幕像素以内的参考线（只在显示参考线时）。吸附距离 `SNAP_PX` = 8 个屏幕像素（同 Photoshop）。`targets(doc, axis, value)` 是一条轴上的吸附目标：参考线、画布边缘，显示网格时加上离 `value` 最近的网格线或细分线（`gridStep`：网格显示且吸附时最细的步长）。`snapValue` 把一个坐标拉到范围内最近的目标（View ▸ Snap 关闭时原样返回）；`snapShift` 返回把 `edges` 里最近的一个对齐到目标所需的位移（没有则 0）。

### 6.2 路径（`core/paths.ts`）

页面上的矢量路径运算（protocol §5.16）：钢笔工具的编辑，以及和 Worker 相同的展平（Stroke Path 和覆盖层用）。坐标取整到 0.01。

- `corner(x, y)`：手柄收在锚点上的角点；`smooth(x, y, hx, hy)`：出手柄在 (hx, hy)、入手柄与之对称的平滑点。
- `flatten`：每个子路径一条折线，闭合的回到起点。
- `hitHandle`：选中锚点的哪个手柄（未收在锚点上的）在容差内；`hitSubpath`：(x, y) 下的子路径（在轮廓上，或闭合时在内部）；`hitSegment`：经过容差内的线段（从锚点 `index` 到下一个）以及最近点的曲线参数 t——先采样，再在最佳样本附近把步长从 1/128 折半细化到 1e-5。
- `moveHandle`：拖一个手柄；除非 `independent`（⌥），平滑点的另一个手柄转到相反方向并保持自身长度。`deleteAnchor`：删锚点，没有锚点的子路径一起删。`insertAnchor`：在 t 处用 de Casteljau 拆分，插入平滑锚点，曲线形状不变。`convertAnchor`：不给手柄时把两个手柄都收回锚点（角点），否则变成出手柄在给定位置的平滑点。

### 6.3 透视变换（`tools/projective.ts`）

Edit ▸ Transform ▸ Skew / Distort / Perspective 把自由变换框当作任意四边形。图层边界经单应矩阵映到四边形（protocol §5.5：`layer.transform` 带 9 个数，行优先）；平行四边形仍用仿射矩阵。

- `Quad`：角点顺序左上、右上、右下、左下。`Homography`：3×3，行优先。
- `homography(s, d)`：把 `s` 映到 `d` 的单应矩阵，8×8 带主元的高斯消元，`m8 = 1`；退化时返回 `null`。`invert3` 是精确逆，所以 `w > 0` 仍表示点在地平线前面。
- `toAffine(m)`：仿射单应矩阵对应的 canvas 风格仿射 `[a, b, c, d, e, f]`（`x' = a·x + c·y + e`）。
- `displayInverse(m)`：显示用的逆 `[a, b, c, d, e, f, g, h, sign]`，`x = (a·X + c·Y + e) / w`，`w = g·X + h·Y + 1`；`w · sign > 0` 时点在地平线前面。
- `dragQuad(q, handle, dx, dy, mode)`：从拖动开始时的四边形出发的一次手柄拖动，规则同 Photoshop（见 [commands.md](commands.md) 编辑一节）。Skew 时角点只沿它的边移动——沿水平边还是竖直边取决于拖动主要沿哪个方向；Perspective 的镜像角点：水平拖动时是共上 / 下边的那个，竖直拖动时是共左 / 右边的那个。

`core/actions/transform.ts`：`transformHomography` 是自由变换的映射——有四边形时用它的单应矩阵（退化时 `null`），否则用各部分合成的仿射矩阵；`transformAffine` 在映射是仿射时（平行四边形或没有四边形）返回仿射矩阵。`outline` 模式下框的矩阵由显示每帧从 store 读取，不另外推给显示后端。

### 6.4 其他

- `core/gradient.ts`：渐变工具的类型与预设（protocol §5.2）。`gradientT(kind, qx, qy, dx, dy)` 是相对起点偏移 (qx, qy)、拖动向量 (dx, dy) 时的 t，公式与 Worker 的 `gradient.apply` 相同；`gradientSwatch` 生成 w×h 的 RGBA 色板，合在浅色棋盘格上，带 `kind` 时显示从中心拖出的样子（Linear、Reflected 从左边 / 中心）。
- `core/patterns.ts`：图案预设库（不属于文档）；`patternThumb` 平铺生成预览。
- `core/pointer.ts`：指针下的文档点，给跟随指针的面板（Info）订阅。
- `core/adjustments.ts`：调整在线上是扁平的 `{kind, ...params, lut?}`（protocol §5.7），页面上是 `{kind, params, lut}`；破坏性的 `adjust.apply` 和调整图层共用这些转换（`adjustArgs`、`adjustmentOf`）。LUT 相关见 [gpu.md](gpu.md) §5。
- `core/styles.ts`：`DEFAULT_STYLE` 是 Photoshop 各效果的默认值（protocol §5.12），没有样式的图层从它开始、全部关闭。
- `core/macroStore.ts`：`replaying` 在播放时为真，被重放的命令不会再录制自己；`recordStep` 由每个可录制的命令在即将提交时调用。
- `ui/widgets.tsx` `Slider`：Photoshop 式的细轨道 + 圆形滑块，`format` 给出数字时带可编辑的数字框和单位（“40 px” 拆成数字 “40” 和单位 “px”，没有数字的格式不显示框）；`width` 是整个控件的宽，对话框和面板里由 CSS 拉伸到统一的列宽。输入中的文本同时放在 ref 里：Esc 先清空再失焦，失焦处理必须看到清空后的值，而不是这次渲染的草稿。
- `ui/dialogs/frame.tsx`：`Radios` 是一列单选（Photoshop 的 “Operation” 组）；`useCancel` 见 [commands.md](commands.md)。

## 7. 资源归属

每个资源只有一个所有者，由它负责释放。

| 资源 | 所有者 | 释放 |
|---|---|---|
| `GpuEngine`（设备、各程序的管线） | 启动流程（`ui/App.tsx` `boot`，唯一的组合根）：创建引擎，用 `setDisplayFactory` 注入 `DisplayFactory`，自己保留引擎引用做 `?budget` / `?probe`；store 只存适配器名字符串 `gpuAdapter`。`core/` 只依赖 `DisplayBackend` 接口，不 import `gpu/` 或 `cpu/` | 页面生命周期 |
| 一个文档的 GPU 资源：两个 `PageAtlas`（图层、蒙版）、级别 uniform、LUT、各 uniform 缓冲、合成纹理、`FilterPass`、笔迹页与页表、选区纹理、meta 与印点缓冲、涂抹的 `accum` | `DocGpu`（`gpu/engine.ts`） | `destroy()` 全部释放。缓冲扩容时旧缓冲先进 `#retired` / `#retiredTextures`，提交后再销毁；读回用的暂存缓冲在 `mapRead` 的 `finally` 里销毁；每笔的临时纹理和 uniform 在提交后销毁 |
| CPU 显示的瓦片缓存与重试定时器 | `CpuDisplay`（`cpu/display.ts`） | `destroy()`；重试定时器同一时间只有一个，销毁时取消 |
| 显示后端 | `DocumentSession`：构造时经工厂创建 | `#reshape` 换新后端时在 `finally` 里销毁旧的；`close()` 销毁 |
| Worker 里的文档、会话的定时器 | `DocumentSession` | `close()`（见 §1.6）；工厂方法首次加载失败时也会 `close()` |
| 已关闭文档在 store 里的状态 | `core/actions/documents.ts` `closeDocument` | 关闭会话，删掉它的参考线；若它是当前文档，再清掉 `transform`、`crop`、`textEdit`、`draft`、`activePath`、`penSubpath`、`pathAnchor` |
| 渲染循环 | `ui/Viewport.tsx` 的渲染 effect | 同一时间最多一个 `requestAnimationFrame` 和一个 100 ms 的蚂蚁线定时器；卸载时取消两者、移除 resize 监听和 500 ms 的尺寸轮询，并在 `actions.viewport.invalidate` 仍指向自己时把它重置为空函数 |
| 画布上的指针手势 | `Viewport` 的指针 effect | `pointermove` / `pointerup` / `pointercancel` 挂在 `window` 上，`pointercancel` 与 `pointerup` 同样结束手势；卸载时全部移除 |
| 面板里的拖动（滑块、曲线、色板、图层拖放、标尺拖参考线） | `ui/drag.ts` `dragSession` | 在 `window` 上监听 `pointermove` / `pointerup` / `pointercancel`，抬起或取消时结束；返回的函数供组件卸载时调用 |
| 一组释放动作 | `core/dispose.ts` `Disposer` | `dispose()` 按登记的逆序执行，每个释放动作的异常记日志后继续；已释放后再 `defer` 的动作立即执行 |
| `editor-worker` 子进程 | 后端 `WorkerSupervisor`（`apps/editor-backend/worker.ts`） | 见下 |

`WorkerSupervisor`：

- `ensure()` 同一时间只有一个启动在进行；每分钟最多重启 3 次，超过后状态为 `crashed`，不再拉起。
- 握手失败时 `#abandon`：杀掉子进程、清空 `#child`、拒绝所有挂起的请求，再抛出（不留下孤儿进程，也不会因此再拉起第二个）。
- 请求按 FIFO 与回复配对（Worker 按顺序回帧）；没有对应请求的帧丢弃并记日志；帧解码出错时杀掉 Worker。
- 子进程退出时拒绝所有挂起的请求；`stdin` 的 `error`（Worker 正在退出时的 EPIPE）只记日志，不让后端崩溃。
- `stop()`：关闭 `stdin`，1 s 后 SIGTERM，2.5 s 后 SIGKILL，Worker 退出时 resolve。`server.ts` 在 SIGTERM 和 SIGINT 时等它，最多 3 s。

## 8. 与平台缺口相关的做法

- **`crypto.subtle` 缺失（平台缺口 G12）**：`core/assets.ts` 上传时检测到没有它就打印一行日志，分块不带校验和发送；Worker 仍对整个文件做 SHA-256。
- **`localStorage`（动作面板）**：动作组存在页面的 `localStorage` 里，是页面上第一个持久化的设置（`core/macroStore.ts` `loadMacros`、`update`）。读的时候存储抛异常或内容读不懂，就退回默认组；写失败时不持久化，本次会话里仍然可用。
- **运行时的 2D canvas 保留绘制命令**，直到有一次覆盖全部命令的绘制：`cpu/display.ts` 每帧以整张 `clearRect` 开始，透明棋盘格用一次图案填充（而不是每格一次）。见 architecture.md 的 `cpu/display.ts` 一行。
- **运行时不画原生复选框的勾**：`ui/layerStyle.tsx` 用应用自己画的复选框。

## 9. 协议说明（待移入 protocol.md）

下面这些是代码注释里描述线协议行为的内容，暂放这里：

- `layer.read` 的 `step`：读图层在某个历史步骤时的像素（历史记录画笔的源）。`layer.read` 的 `channel`：读图层样式的效果栅格，取值 `shadow`、`stroke`、`glow`、`inner`、`inner_glow`、`satin`、`bevel_highlight`、`bevel_shadow`；颜色叠加和渐变叠加没有栅格，由显示端自己算。
- 快速蒙版通道的 id 是 `Q`（页面直接用 `channel.read` 读 `channel_id: 'Q'`），快照里带 `quick_mask` 的通道就是它；通道只在快速蒙版模式期间存在（§5.15）。
- 回执的 `affected.rects[].channel` 取值 `mask`、`fill` 和上面的效果通道；Alpha 通道的变化在 `affected.channel_rects`。
- `mask.stored`（以及通道的 `stored`）：Worker 实际存了值的区域，区域外取 `default`（§3）。
- `layer.transform`：非仿射映射发 9 个数的 3×3 矩阵，行优先（§5.5）；仿射发 6 个数。
- Background Eraser 与 Quick Selection：拖动中反复发送到目前为止的整条笔画，第一次是新步骤，之后 `amend`。
- 仿制：`stroke.apply` 的 `cloneOffset` 表示绘制点 (x, y) 复制图层在 (x − dx, y − dy) 处的像素；Smudge 的 `finger` 从 `color` 开始；Dodge / Burn 的 `range`、Sponge 的 `mode`；`lockAlpha` 保留每个像素的 alpha（§5.14）。
- Magic Eraser 作用在 Background 上时 Worker 先把它变成普通图层 “Layer 0”（§5.1）。
- 填充图层有选区时由 Worker 遮罩到选区（§5.17）。`fill.apply` 的图案填充随 op 发送图案块的像素（§5.1 `fill.pattern`）。
- `document.duplicate`：Worker 复制整个文档（§4）。
- 自动调整（Auto Tone / Contrast / Color、Equalize）由 Worker 从图层直方图计算（§5.7）。
- 扭曲类等滤镜在选区边界内（没有选区时整个画布）计算（§5.11）。
- 合成规则（§6）：剪贴组 = 基底层 + 紧挨其上的剪贴兄弟层，作为隔离组以基底层的模式和不透明度合成，基底层以 Normal 画，剪贴层 source-atop；组蒙版逐像素缩放组的不透明度；调整图层把到此为止的合成取 8 位后调整，再按 不透明度 × 蒙版 当作不透明背景混回，alpha 不变。
- 锁（§5.14）：生效的锁 = 自己的或任一上级组的，`all` 蕴含其他三把；组的位置锁包括组内任一图层的位置锁。
