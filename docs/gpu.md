# WebGPU 显示与预览（`apps/editor-ui/src/render/gpu`）

这一部分是页面上的 GPU 显示引擎。图层按页驻留在显存里，每一帧只合成可见区域。笔迹、调整和滤镜在 GPU 上即时预览，提交之后由 Worker 算出的像素替换。Worker 是唯一的真值，它的 CPU 参考实现见 [native.md](native.md)。这里的每个 WGSL 算子都要和对应的 C++ 函数对得上，第 8 节说明怎样核对。

页面里各模块的分工见 [architecture.md](architecture.md) §2，显示后端在其中的位置见 §2.4。本文写 `render/gpu/` 内部的结构与约定。

## 怎样读这份文档

第 1 节描述现在的结构，改动文件或部件时应当同时更新它。第 2 节到第 7 节按主题写各部分的约定，其中带里程碑编号的段落记录当时的测量，数字反映那时的状态。

| 节 | 内容 | 什么时候读 |
|---|---|---|
| §1 结构 | `GpuEngine`、`DocGpu` 与它的部件、每帧的顺序、文件 | 第一次读代码，或者要加部件、加 pass |
| §2 页图集与页表 | 分页、页表、共享的均匀页、显存预算、加载顺序 | 改驻留或预算 |
| §3 Uniform 布局 | `UniformLayout`、颜色转换与校样、手写的 WGSL 结构 | 改着色器的参数 |
| §4 笔迹模式码 | 各绘画工具在合成里的模式码 | 加绘画工具 |
| §5 调整码与 LUT 布局 | 调整预览的编码 | 加调整 |
| §6 滤镜预览 | 滤镜的计划、pass 与中间纹理 | 加滤镜预览 |
| §7 WGSL 程序 | 每个程序的入口与作用，显示取样、视口前缀缓存、合成区域、画板 | 改着色器 |
| §8 与 Worker 的一致性 | golden 对拍与自动对拍 | 预览与提交结果不一致时 |
| §9 设备丢失 | 设备丢失后的重建 | 处理 GPU 故障 |

## 1. 结构

引擎分两级。`GpuEngine`（`device.ts`）全局只有一份，持有 WebGPU 设备、全部管线和所有文档共用的页预算。`DocGpu`（`engine.ts`）每个文档一份，持有这个文档在 GPU 上的全部资源，并安排每一帧的工作。

页面的其他部分只经 `model/display.ts` 的 `DisplayBackend` 接口使用显示引擎，这个接口大约有 30 个方法。`DocGpu` 和没有 WebGPU 时使用的 `CpuDisplay` 都实现它，所以会话和视口不知道背后是哪一种。只有启动代码直接引用 `render/gpu/`：`ui/app/app.tsx` 创建 `GpuEngine`，`ui/app/gpuDevice.ts` 把“新建 `DocGpu`”注册为显示工厂，并按偏好设置页预算。

```mermaid
flowchart TB
  apptsx["ui/app/app.tsx<br/>启动"]
  gpudev["ui/app/gpuDevice.ts<br/>显示工厂与预算"]
  viewport["ui/viewport/<br/>出帧与绘画手势"]
  session["session/<br/>DocumentSession"]
  backend["model/display.ts<br/>DisplayBackend 接口"]
  subgraph gpu["render/gpu/"]
    doc["DocGpu<br/>engine.ts"]
    engine["GpuEngine<br/>device.ts"]
  end
  cpu["CpuDisplay<br/>render/cpu/"]
  model["model/<br/>颜色、图层树、视图变换"]
  apptsx -- GpuEngine.create --> engine
  gpudev -- new DocGpu --> doc
  gpudev -- 预算 --> engine
  session -. 调用 .-> backend
  viewport -. 调用 .-> backend
  doc -- 实现 --> backend
  cpu -- 实现 --> backend
  doc --> engine
  doc --> model
```

图里实线是 `import`，虚线是经接口的调用。

### 1.1 `DocGpu` 和它的部件（里程碑 404、412、414）

`DocGpu` 自己只保留各部件共用的东西：两个页图集、级别 uniform、槽表、合成纹理与合成区域、选区纹理（M414 起由 `SelectionTexture` 持有）和图层的变换。它还负责每一帧的顺序（`frame`），并在构造时把各部件接起来。其余状态连同用到它的方法分在几个部件里，`DocGpu` 持有每个部件的一个实例，并把相应的公开方法转发过去。

部件不直接读 `DocGpu` 的私有字段。每个部件在构造时拿到一个由闭包组成的宿主接口（`ResidencyHost`、`CompositeHost`、`AdjustHost`、`DisplayHost`、`StrokeHost`、`PrefixHost`、`VerifyHost`），通过它读图集、选区和合成区域，调用合成 pass，提交命令编码器，并把用完的缓冲交给 `DocGpu` 回收。M414 起构造函数先建一个共用的宿主对象，放进几个部件都要的成员（图集、槽、图层顺序、合成区域、选区、合成 pass、提交与回收等），再把它展开进每个部件的宿主接口，只另写这个部件独有的成员。同名成员在各部件里本来就是同一个闭包，所以部件拿到的行为不变。`PageStreamer` 由 `Residency` 持有，它的宿主 `PageHost` 也由 `Residency` 提供。部件之间不互相持有。例如笔迹要让合成失效时调用宿主的 `markLayer`，由 `DocGpu` 转给 `PrefixPass`；`PrefixPass`、`Verifier`、`StrokePipeline` 要合成时调用宿主的 `compositePass`，由 `DocGpu` 转给 `CompositeProgram`。

下图是 `render/gpu/` 里文件之间的 `import` 关系。“部件”到“共用基础”的箭头表示部件各自引用其中几个模块。

```mermaid
flowchart TB
  doc["DocGpu（engine.ts）<br/>共享资源、每帧顺序"]
  subgraph frame["每帧的部件"]
    residency["Residency<br/>residency.ts"]
    program["CompositeProgram<br/>compositeProgram.ts"]
    display["DisplayPass<br/>displayPass.ts"]
    prefix["PrefixPass<br/>prefixPass.ts"]
    stroke["StrokePipeline<br/>stroke.ts"]
  end
  subgraph other["其余部件"]
    adjust["AdjustLut<br/>adjustLut.ts"]
    color["ColorPipeline<br/>colorPipeline.ts"]
    verify["Verifier<br/>verify.ts"]
    timer["PassTimer<br/>timers.ts"]
    filter["FilterPass<br/>filter.ts"]
    selection["SelectionTexture<br/>selection.ts"]
  end
  subgraph helpers["部件的辅助模块"]
    streamer["PageStreamer<br/>pageStreamer.ts"]
    queue["pageQueue.ts"]
    bake["bakeStroke<br/>strokeBake.ts"]
    sbuf["StrokeBuffer<br/>strokeBuffer.ts"]
    pfx["prefix.ts<br/>region.ts"]
    readback["readback.ts"]
  end
  subgraph shared["共用基础"]
    atlas["PageAtlas<br/>atlas.ts"]
    layout["UniformLayout<br/>layout.ts、uniforms.ts"]
    engine["GpuEngine<br/>device.ts"]
    budget["GpuMemory<br/>budget.ts"]
    shaders["WGSL 程序<br/>shaders.ts、shaders/"]
  end
  doc --> frame
  doc --> other
  residency --> streamer
  streamer --> queue
  display --> timer
  stroke --> bake
  stroke --> sbuf
  bake --> sbuf
  prefix --> pfx
  verify --> pfx
  verify --> readback
  frame --> shared
  other --> shared
  doc --> shared
  engine --> budget
  engine --> shaders
```

| 部件 | 文件 | 持有的状态 | 负责 | 行数 |
|---|---|---|---|---:|
| `DocGpu` | `engine.ts` | 页图集、级别 uniform、槽、合成纹理与区域、图层变换、浮动移动、调整预览 | 实现 `DisplayBackend`，安排每帧的顺序，接起各部件 | 580 |
| `SelectionTexture` | `selection.ts` | 选区纹理、裁到画布内的选区边界 | `setSelection`，给各部件读选区纹理、边界与矩形，算 `memoryBytes` 里的选区字节 | 56 |
| `Residency` | `residency.ts` | 帧号、`PageStreamer` | 每帧按可见区域请求缺页，`residentRects`，页上传，降采样 | 255 |
| `CompositeProgram` | `compositeProgram.ts` | meta 缓冲 | 写每层的 meta，编码 `COMPOSITE` 与 `COMPOSITE_PREFIX` | 216 |
| `AdjustLut` | `adjustLut.ts` | 调整 LUT 缓冲、各图层 LUT 的偏移 | 写调整预览与调整图层的 LUT，调整的本地 bake | 135 |
| `DisplayPass` | `displayPass.ts` | 视图 uniform、`DisplayTimer` | 写视图 uniform，编码 `DISPLAY` 渲染 pass 并计时 | 112 |
| `StrokePipeline` | `stroke.ts` | 笔迹样式、待画的印点、笔迹矩形、取样所有图层的快照、印点与笔尖等缓冲、印章与 bake 的 uniform | 开始与结束一笔，每帧把印点或涂抹编进命令 | 573 |
| `bakeStroke` | `strokeBake.ts` | 无，每次调用时拿到 `BakeContext` | 笔画结束时把笔迹写进图层页或蒙版页 | 239 |
| `StrokeBuffer` | `strokeBuffer.ts` | 当前一笔的分页笔迹缓冲、页表及其 CPU 副本、涂抹的 `accum` | 按笔迹经过的 0 级瓦片分配笔迹页 | 156 |
| `PrefixPass` | `prefixPass.ts` | 脏矩形、检查点、检查点以下的矩形、推迟的像素、前缀纹理与它的 meta 拷贝、两个合成 uniform | 决定每帧合成哪些像素、要不要用视口前缀缓存（§7.2），接收所有失效 | 261 |
| `ColorPipeline` | `colorPipeline.ts` | `ColorXf` uniform、显示空间、校样设置、校样 LUT、色域警告 | 写颜色转换与校样参数，按显示空间配置画布上下文（§3） | 89 |
| `Verifier` | `verify.ts` | 逐帧核对的计数与最差一帧、取样帧号 | 前缀缓存自检、`?prefixverify` 的逐帧核对、`?probe` 取样 | 176 |
| `PassTimer` | `timers.ts` | 时间戳查询集与读回缓冲 | `?perf` 下给合成 pass 计时 | 126 |
| `PageStreamer` | `pageStreamer.ts` | 加载队列、在途请求、每块的代次、上传计量、统计 | 按需加载缺页并写进图集（§2.2） | 248 |
| `FilterPass` | `filter.ts` | 预览目标、覆盖纹理、中间纹理、两个 uniform | 滤镜预览（§6） | 398 |

`StrokeBuffer` 由 `StrokePipeline` 持有，`PageStreamer` 由 `Residency` 持有，`DisplayTimer` 由 `DisplayPass` 持有，它们都不由 `DocGpu` 直接持有。`bakeStroke` 是函数，不是类，`StrokePipeline` 在笔画结束时调用它。`DocGpu.destroy()` 只在第一次调用时释放资源，它依次调用各部件的 `destroy()`。

拆分前 `DocGpu` 是一个 2 154 行的类。里程碑 404 拆出笔迹、前缀缓存、颜色、自检和计时，降到 1 053 行；里程碑 412 再拆出驻留、合成 pass、调整 LUT 和显示 pass，降到 664 行；里程碑 414 拆出选区纹理，并让各部件共用一个宿主对象，降到 580 行。三次拆分都只搬移代码，不改每帧的 GPU 命令，核对方法见 [milestones.md](milestones.md) 的里程碑 404、412 和 414。

### 1.2 每一帧的顺序

画笔的一帧最能说明各部件怎样配合。下图从指针事件开始，到命令提交为止。

```mermaid
sequenceDiagram
  participant P as gestures/paint.ts
  participant R as renderLoop.ts
  participant D as DocGpu
  participant S as StrokePipeline
  participant X as PrefixPass
  participant L as Residency
  participant C as CompositeProgram
  participant Q as GPU 队列
  P->>D: addDabs(印点)
  D->>S: addDabs
  Note over S: 只记录，不编码
  R->>D: frame(view)
  D->>S: encode(encoder)
  S->>S: STAMP 计算 pass
  S->>X: markLayer（经 StrokeHost）
  D->>D: 更新合成区域
  D->>L: touch，请求缺页
  D->>X: encode(encoder)
  X->>C: compositePass（经 PrefixHost）
  Note over C: COMPOSITE 或 COMPOSITE_PREFIX
  D->>D: DisplayPass 编码 DISPLAY
  D->>Q: submit
  L-->>X: 页写进图集后 markLayer
  Note over R,X: 下一帧重合成新到的页
```

指针移动时，`ui/viewport/gestures/paint.ts` 把采样得到的印点交给 `DocGpu.addDabs`。这一步只把印点存进 `StrokePipeline`，不碰 GPU，所以一帧之内无论来多少次指针事件，印点都在下一帧一次派发。

`ui/viewport/renderLoop.ts` 在每个动画帧调用 `DocGpu.frame(view)`。`frame` 只建一个命令编码器，所有 pass 都编进它，按下面的顺序进行。

| 步骤 | 谁来做 | 结果 |
|---|---|---|
| 1. 印点 | `StrokePipeline.encode` | `STAMP` 计算 pass 把本帧的全部印点画进笔迹缓冲 |
| 2. 标脏 | `StrokePipeline` 经宿主调 `PrefixPass.markLayer` | 笔迹矩形成为当前图层的脏区域 |
| 3. 合成区域 | `DocGpu.#updateRegion` | 按视图算出合成纹理覆盖的显示级别矩形（§7.3） |
| 4. 驻留 | `Residency.touch` | 向 `PageStreamer` 请求可见区域里缺的页 |
| 5. 合成 | `PrefixPass.encode` 经宿主调 `CompositeProgram.pass` | 只在脏矩形里运行 `COMPOSITE`，能用前缀缓存时先用 `COMPOSITE_PREFIX` 合成检查点以下的图层（§7.2） |
| 6. 显示 | `DisplayPass.encode` | `DISPLAY` 渲染 pass 把合成纹理画到画布上，同时画棋盘格、蚂蚁线、笔刷轮廓和颜色转换 |
| 7. 提交 | `DocGpu.#submit` | 命令编码器交给 GPU 队列 |

涂抹工具的第 1 步不同。涂抹的结果取决于印点的先后，所以 `StrokePipeline` 按笔画顺序为每个印点派发一次 `SMUDGE`，直接写进图层页。

缺的页是异步到达的。`PageStreamer` 把页写进图集之后，经宿主调用 `PrefixPass.markLayer` 标脏，于是下一帧只重合成新到的那几块。

笔画结束时，`DocGpu.endStroke` 等笔迹经过的页全部到齐，再由 `bakeStroke` 用 `BAKE` 或 `MASK_BAKE` 把笔迹写进图层页或蒙版页。之后页面把同一份印点作为 `stroke.apply` 提交给 Worker，回执到达后 Worker 的像素覆盖 GPU 的结果（[architecture.md](architecture.md) §5.1）。

### 1.3 文件

下面按用途列出 `render/gpu/` 里的文件。部件的文件已经在 §1.1 的表里，这里只列其余的。

| 文件 | 主要导出 | 负责 | 详见 |
|---|---|---|---|
| `device.ts` | `GpuEngine` | 适配器、设备、全部管线和页预算，全局一份 | §9 |
| `budget.ts` | `GpuMemory`、`budgetBytes`、`shareBudget`、`waterFill` | 所有文档共用的页预算与挤压 | §2.1 |
| `atlas.ts` | `PageAtlas`、`shrinkAtlases`、`atlasBytes`、`pinnedBytes` | 分级分页的纹理图集与页表，按预算淘汰 | §2 |
| `pagePool.ts` | `PagePool` | 一个级别的页池：按纸增长、整理、共享的均匀页、填充缓冲 | §2 |
| `atlasGeometry.ts` | `SHEET`、`LEVELS`、`MISSING`、`levelGeometry`、`tilesOf`、`cellOf`、`levelRect` | 纸与级别的常量、瓦片几何，都是纯函数 | §2 |
| `pageQueue.ts` | `pickNext`、`UploadMeter` | 加载顺序与每 16 ms 的上传上限，都是纯函数 | §2.2 |
| `prefix.ts` | `prefixCut`、`ownerOf`、`firstChange`、`metaChanged` | 视口前缀缓存的检查点与失效判断，都是纯函数 | §7.2 |
| `region.ts` | `nextRegion` | 合成区域的选择，是纯函数 | §7.3 |
| `readback.ts` | `mapRead`、`readAtlas`、`readTexture`、`encodeProbe` | 从 GPU 读回像素，暂存缓冲在 `finally` 里销毁 | §8 |
| `layout.ts` | `UniformLayout`、`ADJUST_CODES` | uniform 结构的唯一定义 | §3 |
| `uniforms.ts` | `strokeCode`、`strokeColor`、`adjustUniform`、`grayOf` | 写 uniform 时用的换算 | §3、§4 |
| `shaders.ts` | 全部 WGSL 程序 | 汇出 `shaders/` 下的模块 | §7 |

WGSL 程序每个模块一个，都在 `shaders/` 下。共用的页表查找、混合模式与调整函数在 `shaders/common.ts`，其他模块把它们拼进自己的代码。

| 程序 | 模块 | 管线类型 | 由谁编码 |
|---|---|---|---|
| `STAMP` | `stamp.ts` | 计算 | `StrokePipeline` |
| `SMUDGE` | `smudge.ts` | 计算 | `StrokePipeline` |
| `BAKE` | `bake.ts` | 计算 | `bakeStroke` |
| `CLONE_RESAMPLE` | `cloneResample.ts` | 计算 | `bakeStroke` |
| `MASK_BAKE` | `maskBake.ts` | 渲染 | `bakeStroke` |
| `COMPOSITE`、`COMPOSITE_PREFIX` | `composite.ts` | 计算 | `CompositeProgram.pass` |
| `ADJUST` | `adjust.ts` | 计算 | `AdjustLut.bake` |
| `DOWNSAMPLE` | `downsample.ts` | 计算 | `Residency.downsample` |
| `filterShader` | `filter.ts`，扭曲与镜头光晕的函数在 `filterDistort.ts` | 计算 | `FilterPass` |
| `DISPLAY` | `display.ts` | 渲染 | `DisplayPass.encode` |

## 2. 页图集与页表

常量在 `atlasGeometry.ts`：一张纸 `SHEET` = 2048²，每张纸 `PAGES_PER_SHEET` = 64 页，级别 `LEVELS` = `MAX_LEVEL + 1` = 5（0–4 级，第 L 级是 1/2^L）；瓦片 `TILE` = 256 和 `MAX_LEVEL` = 4 定义在 `model/display.ts`，GPU、CPU 显示和 Worker 读回共用（M392）。

- **两个页池。** 每个 `PageAtlas` 有 0 级池（图层为 `rgba8unorm`，蒙版为 `r8unorm`）和 1–4 级池（一律 `rgba8unorm`，带 `STORAGE_BINDING`，由 GPU 降采样写入）。池从 0 张纸开始（只有一个 1×1 的占位纹理，空文档不占页内存），按纸增长（`PagePool.#growFor`：先向全局预算申请多长 1/4 的纸，不批准就只申请刚好够的；`#grow` 整体拷贝到更大的纹理数组），预算不批准时先淘汰本文档最久没用的页（本帧用过的、钉住的不淘汰），实在腾不出就照样增长并打印一次 “exceed the GPU budget”。
- **页表。** 一个 `u32` 数组，按“槽 × 级别 × 瓦片”排：`entryIndex(slot, l, q) = slot * Lv.stride + lvOffset(l) + ty * lvTx(l) + tx`（`shaders/common.ts` 的 `LEVEL_LOOKUP`；偏移和每行瓦片数来自 `levelGeometry`，经 `LEVELS_STRUCT` 的 `Levels` uniform 传入，4 级单独放在 `offset4` / `tx4`）。条目取值：`0` = 空（图层透明，蒙版取槽的填充值），`MISSING`（`0xffffffff`）= 在 Worker 里但不在显存，其他 = 页号 + 1。
- **页内寻址。** `cellXY(page, q)`：页在纸上的格子（8×8 格）加上 `q & 255`；`sheetOf(page)` = `page / 64`。`tileIndex` / `tilesPer` 是 0 级的瓦片编号；`strokeIndex(page, q)` 是笔迹 mask 缓冲（每页 65536 个 `f32`）里的下标。
- **缺页回退。** `LAYER_AT` 的 `layerAt(slot, l, q)` 从第 l 级往粗的级别找，遇到 `MISSING` 就去下一级，遇到 `0` 返回透明。缩小显示时因此可能读到更粗的级别；这也是第 8 节里 golden 前要先把 0 级页取齐的原因。
- **共享的均匀页。** 一个页池里每种颜色最多一页（`PagePool.share(key)`，`key` 是 rgba8 池的 32 位小端字 `r | g<<8 | b<<16 | a<<24`、r8 池的字节值；蒙版的 1–4 级在 rgba8 池里，值 v 存成 `(v, v, v, 255)`，与 `DOWNSAMPLE` 的输出一致），带引用计数；页的 `owner` 是 `-2`，所以永远不在淘汰候选里，引用减到 0 才归还。页表里任意多个条目可以指向同一页。来源：`PageStreamer` 收到加载器给的 `{uniform}`（协议 §3.0，整块 256² 只有一个值）时调 `writeUniform`；`write()` 自己也逐块检查数据（`uniformAt`），完整且均匀的块不上传，直接共享；`claimLevel` 发现一个 L 级块下面在画布内的 0 级块全都指向同一个共享页时，L 级块直接共享对应的 L 级值（像素 alpha 为 0 时是空条目）。等于槽填充值的均匀块仍是空条目 `0`。只共享在该级完整的 256² 块；画布边缘的不完整块照旧建私有页（在本地填色，不经管道）。
- **写之前先取消共享。** 共享页一旦被写，所有指向它的瓦片都会变，所以任何 GPU 写页之前都要换成私有页：`#unshare` 新分配一页，用该颜色的填充缓冲 `copyBufferToTexture` 填满（不能用页到页的纹理拷贝：同一纹理数组的同一层不能既是源又是目标），再把条目指过去、旧页引用减一。入口：`ensure()`（笔画 bake、蒙版 bake、涂抹都先调它）、`unshare()`（`bakeAdjust`）、`write()`（部分块先取消共享；完整块直接换新页，不用填）、`claimLevel()`（降采样要写的 L 级块）。守卫：每个写页的 pass 发出前调 `assertPrivate(slot, rect, level)`，矩形里还有共享页就抛错，不会悄悄写进共享页。降采样一次 dispatch 覆盖整个矩形，着色器会写到矩形里每个有页的条目，所以矩形内还有共享的 L 级块时（`sharedIn`）改为逐块 dispatch，只写 `claimLevel` 返回的块。
- **统计。** `PageStreamer.stats`（`loadedBytes`、`pages`、`uniformPages`、`uniformBytes`）；`?perf` 下每阵加载结束打 `[perf] {"kind":"gpu","name":"stream",...}`：页数、其中均匀页数、实际传输字节、起止时间 `t0` / `t1`（`performance.now()`），以及图层图集的 0 级页、1–4 级页、蒙版 0 级页、共享页数和引用数。
- **8192² 白底的实测**（Apple M4，`acdev-main`（acdev-os 上游 main 运行时），Bun 1.4.5，worker 0.1.0；改前为 `11d4705` 加同样的计时，改后为本分支）：

  | 场景 | 改前 | 改后 |
  |---|---|---|
  | 新建后适合窗口（2 级，4 页预热 + 64 页） | 17 MiB 像素；1–4 级页 68；新建到清晰 94 / 97 / 130 ms（另一次遇到运行时 `acde-rt` 卡顿 27 s） | 0 字节像素（92 个回复共约 25 KB JSON）；共享页 1（引用 68）；56 / 56 / 90 ms |
  | 切到 100%（0 级 24 页） | 6 MiB；54 / 63 ms（另一次卡顿 23 s） | 0 字节；0 级页 1（共享）；39 / 53 / 41 / 78 ms |
  | 整个文档的 0 级页（Ctrl+Alt+G 的 `verifyComposite` 先取齐 1024 页） | 1000 次 `layer.read`，262 MB；0 级页 1024；页加载约 8.3 s（与比较用的 `composite.read` 交错） | 1000 次，0.27 MB；0 级页 1，共享引用 1092；约 3.5 s |

  golden 改前改后都是 `maxDiff 0`。剩下的时间主要是每块一次的 RPC 往返（中位 2–6 ms，6 路并发）；改前的两次长卡顿都是运行时 `acde-rt` 线程的 watchdog 报的停顿，发生在连续传整块像素时；改后这三个场景里没有出现，但别的大传输（例如全选后 64 MiB 的 `selection.read`，不在本改动范围内）仍会触发。
- **槽。** 图层、蒙版、效果伪图层（`<id>::shadow` 等）、快速蒙版（`::quickmask`）、历史记录画笔的源（`<id>@<step>@<entry>`）各占一个槽（`DocGpu.slotOf`）；`release(id)` 归还槽和它的页。新槽在页被标为 `MISSING`（`invalidate`）之前读作空，之后按需加载。

### 2.1 显存预算（所有文档共用）

WebGPU 查不到显存，也查不到内存；在 Apple 芯片上 GPU 内存就是系统内存。改前每个文档各有一份固定上限（0 级 3072 + 1–4 级 1024 页，蒙版各 1/4，约 1.25 GiB），没有跨文档的总额，后台文档也从不归还：10 个 8K 文档全读一遍后页面进程占 3.6 GiB。

- **总额。** Worker 在握手里报告内存大小（[protocol.md](protocol.md) §3 `memory.physical_bytes`），页面启动时（`ui/app/app.tsx`）用 `budgetBytes` 算总额：内存 × 偏好 “GPU Cache”（Preferences ▸ Performance，5–75 %，默认 25 %），限在 512 MiB–8 GiB；内存未知时 2 GiB；`?budget=<MiB>`（测试用，最少 16 MiB）优先。改偏好时 `applyGpuBudget`（`ui/app/gpuDevice.ts`）重设，设得更小会立即挤压。设备丢失重建时沿用旧总额。
- **记什么。** 页池纹理：每个文档 4 个池（图层 0 级 / 1–4 级、蒙版 0 级 / 1–4 级），字节 = 纸数 × 一张纸的字节（rgba8 16 MiB，r8 4 MiB）；以及视口前缀纹理（§7.2，每像素 16 字节，`held()` 里加上；分配前 `request`，不批准就不用缓存）。页表、合成纹理、笔迹缓冲不计（合成纹理在文档转入后台时释放，见下）。挤压到某个文档时（`#shrink`）先丢掉它的前缀纹理。
- **当前文档。** `DocGpu.frame` 调 `GpuMemory.activate`；换了文档时，前一个文档 `#park()`：丢掉排队中的视图请求（`PageStreamer.park`），销毁合成纹理（换成 1×1，`displayLevel` 记住原来的级别），下次显示时重建并整幅重合成。
- **什么时候挤压。** 只在有池要长纸、而所有文档合计会超过总额时（`GpuMemory.request`），以及总额变小时。总额够时后台文档保留全部页，切回来不必重新加载。挤压按 `shareBudget` 分：当前文档先得 `min(已有 + 申请 + 总额/16, 总额 − 后台保底之和)`（总额/16 是余量，免得每长一张纸就挤一次），剩下的在后台文档之间按 max-min 公平（`waterFill`：需求小的拿满，其余平分）。保底 = 不能淘汰的页所占的纸：钉住的页、共享的均匀页，当前文档还有本帧用过的页。申请者自己不被挤压，它拿不到就淘汰自己的旧页。
- **怎样缩小。** `shrinkAtlases`（`atlas.ts`）：把该文档 4 个池里可淘汰的页按最近使用的帧号从旧到新排（两个图集共用 `Residency` 的帧号），逐页标成 `MISSING` 归还，直到按纸取整的字节不超过目标；然后每个池 `compact()`：纸数降到 ⌈在用页 / 64⌉，高处的页拷到低处的空位（不同纸之间 `copyTextureToTexture`），新建较小的纹理数组、拷入、销毁旧的，页表里私有页按 `owner` 改、共享页按映射扫一遍该池的级别改。被淘汰的蒙版页和图层页一样是 `MISSING`，切回后由每帧的 `Residency.touch` 按需重读（`mask.read` / `layer.read`），1–4 级页同理。
- **`?perf` 日志。** `gpu activate`（`t` = `performance.now()`、该文档的字节、合计、总额），`gpu shrink`（目标、前后字节、淘汰页数、耗时），`gpu stream` 多了 `dropped` 与 `gpuBytes`（合计）。切换后的“清晰时间”= 切换后最后一阵 `stream` 的 `t1` − `activate` 的 `t`。

实测（Apple M4 16 GB，`acdev-next-8651fb4-f7ac8ab`，Bun 1.4.5，worker 0.1.0；10 个 8192² 噪声 JPEG（`tools/gen-image.cpp` 加 `sips` 旋转 / 翻转），每个打开后适合窗口并跑一次 Ctrl+Alt+G（读齐全部 0 级页），`footprint` 量页面进程）：

| 预算 | 10 个文档后，物理占用 / 其中 GPU（`owned unmapped (graphics)`） | golden |
|---|---|---|
| 改前（每文档 1.25 GiB 上限） | 3.90 / 3.60 GB（空闲 20 s 后），峰值 4.2 GB；每多一个文档 +0.38 GB | 全部 `maxDiff 0` |
| 默认（25 % × 16 GiB = 4 GiB） | 3.82 / 3.41 GB（10 个文档 × 约 300 MiB 的页还没到总额） | 全部 0 |
| `?budget=1024` | 第 3 个文档起不再增长：1.88–1.96 / 1.44–1.59 GB；空闲后 1.58 / 1.19 GB | 全部 0 |
| `?budget=256` | 0.82–1.20 / 0.42–0.77 GB | 全部 0 |

切换标签（`?budget=64`，6 个文档，d0 适合窗口且带 Reveal Selection 蒙版，其余 100 %）：后台文档被挤压到 0–20 MiB；切回 100 % 的文档重读 24 页（6 MiB）、清晰时间 10–19 ms；切回适合窗口的 d0 重读 64 个 2 级页（16 MiB）、40–95 ms。被挤压、压缩、再恢复的 d0 上 Ctrl+Alt+G 为 `maxDiff 0`（`?budget=16` 下给蒙版拉了渐变再挤压、恢复，同样为 0；该次 golden 期间 0 级蒙版页被淘汰并重读约 1000 次）。截图（切换后立刻、2 s 后）没有黑块或缺页，各文档内容正确。总额 4 GiB 下同样的切换不重读任何页。

### 2.2 加载顺序与上传上限

- **从视图中心开始。** `#pump` 每次用 `pickNext` 从队列里挑：先挑比显示级别粗的页（缺页时的回退，量小），再挑中心离视图中心（`PageHost.focus()`，0 级像素）最近的。
- **离开视图就不取。** `Residency.touch` 发出的请求带 `view = true`，记下发出时的帧号（`PageHost.frame()`）；之后每一帧仍缺的页会被重新请求、刷新帧号。轮到它时若帧号早于当前帧（已不在视图里，或显示级别变了），直接丢弃、不读 Worker（`stats.dropped`，`?perf` 的 `gpu stream` 里的 `dropped`）。读取前还会再查一次代次。`resident`、`warm`、golden 的请求不带 `view`，不会被丢；同一页先有非视图请求时也不会被丢。`#pump` 推迟到微任务里，一次 `Residency.touch` 发完全部请求后再排序。
- **每帧上传上限。** 非均匀页写进图集前过 `UploadMeter`：每 16 ms 的窗口最多 32 MiB（第一块总放行），超出的等下一个窗口。本机 Worker 一页 2–6 ms、6 路并发，实测从没碰到上限；它针对的是远端或很慢的大传输一次压住一帧。
- 本机 Worker 足够快，实际操作里排队很短，丢弃很少发生（8192² 上 100 % 快速滚动、切换标签时 `dropped` 都是 0）；丢弃和顺序由 `pageStreamer.test.ts` 用假的图集和加载器检查。

## 3. Uniform 布局

显示管线 binding 4 是 `ColorXf`（4160 字节，`model/colorProfile.ts` `displayTransformData`）：三行 `vec4` 为文档线性 RGB → 线性 sRGB 的矩阵，`on: vec4<u32>`（x = 1 时启用），`lut: array<vec4<f32>, 256>` 为每个编码值的三通道线性值。`toDisplay()` 在片元着色器里先插值查表、乘矩阵、再做 sRGB 编码，然后才与棋盘格混合；sRGB 文档 `on = 0`，结果与之前逐位相同。`DisplayBackend.setColor` 只在配置文件哈希变化时重写它。合成纹理与 golden 都还是文档值，显示转换由截图取样对比 Worker 的 `composite.read to_srgb` 核对（milestones 里程碑 92）。



校样块（`ColorPipeline` 持有的 `ColorXf` 的 `p0`..`p2` / `pm`，`PROOF_BYTES` = 64，`model/colorProfile.ts` `proofData`）：`pm.x` 是模式（1 色盲矩阵，2 Mac 伽马，3 CMYK LUT），`pm.y` 是 LUT 边长（0 = 没有 LUT），`pm.z` = 1 时 Gamut Warning。LUT（里程碑 378）在 binding 5 的存储缓冲 `proofNodes: array<vec4<f32>>` 里（`ColorPipeline.setProofLut` 按需建，33³ 时 575 KB；没有 LUT 时绑 `GpuEngine.emptyStorage`，16 字节）。`toDisplay` 在 `pm.y ≠ 0` 时先对**文档编码值**（合成纹理的值，未经 `ColorXf` 矩阵）做四面体插值 `proofLut`：按 `fx, fy, fz` 的大小顺序选六个四面体之一，沿 `000 → … → 111` 的路径 `p0 + (p1 − p0)·w1 + (p2 − p1)·w2 + (p3 − p2)·w3`（`lutPath`）；`pm.z ≠ 0` 且插值后的标志 ≥ 0.5 时返回灰 128/255，否则 `pm.x = 3` 时返回 LUT 的显示值（LUT 已含文档 → 显示的转换，所以跳过矩阵），只开警告时走原来的路径。C++ 参考是 `native/src/color/proof_lut.cpp` `sample_proof_lut`，页面参考是 `model/proofLut.ts` `sampleProofLut` / `proofPixels`（CPU 显示用的就是它），三者是同一公式。校样只在显示 pass 里，合成纹理、§7.2 的前缀缓存和 §7.3 的合成区域都不受影响；校样关时每个片元只多一次 uniform 分支。

`?perf` 下显示 pass 也带时间戳（`DisplayPass` 持有的 `DisplayTimer`，里程碑 378）：每帧打 `[perf] {"kind":"gpu","name":"display","ms":…,"w","h","proof","mode","warn","clock":"timestamp"}`，`proof` 是 LUT 边长；上一帧的读回没完成时这一帧不计。偶尔出现负值或很大的值（时间戳跨了 GPU 的计时重置），统计时去掉 ≤ 0 和 > 50 ms 的样本。
`layout.ts` 的 `UniformLayout(name, fields)` 是 uniform 结构的唯一定义：按 WGSL 的对齐规则算偏移（标量 4 字节对齐，`vec2` 8，`vec4` 16，结构大小向上取到 16 的倍数），生成 WGSL `struct` 文本（`.wgsl`，拼进着色器），并给 JS 一个按字段名写的 `UniformWriter`（值的个数不对会抛错）。用它定义的结构：

- `COMPOSITE_PARAMS`（WGSL `Params`，合成程序）：`origin` / `size` 是这次合成的脏矩形，`canvas`，`count` 与 `activeIndex`（当前图层在 `metas` 里的下标），笔迹的 `tool`（第 4 节的模式码；画蒙版时为 1）、`strokeOpacity`、`color`，选区 `selOn` / `selRect`，调整预览 `adjKind` / `adjA` / `adjB`，移动像素的 `floatOn` / `floatD`，选中像素自由变换的 `floatM`（2×2）/ `floatT`（平移，逆矩阵），滤镜覆盖 `filterOn` / `filterO`，`region` / `level`（合成纹理的原点与显示级别），仿制的 `cloneD`（偏移）/ `cloneSlot` / `cloneOwn`，前缀缓存（§7.2）的 `start`（从第几个条目开始；> 0 时累加器从 binding 18 的前缀纹理读）/ `prefixO`（前缀纹理的原点，显示级别坐标）；`count` 是循环的终点（前缀 pass 时是检查点）。
- `FILTER_PARAMS`（`Filt`）与 `FILTER_PASS`（`Pass`，每个模糊 pass 一份，256 字节一格）：见第 6 节。

手写在 WGSL 里的结构：

- `LayerMeta`（`shaders/composite.ts`，每项 `META_STRIDE` = 240 字节，由 `CompositeProgram.writeMetas` 逐字段写）：`opacity`、`fill`（只在特殊八种模式且 Fill < 1 时不为 1，其余模式的 Fill 已乘进 `opacity`；`displayProgram` 的 `fillOf`）、`biOn` / `biThis` / `biUnder`（Blend If，里程碑 364：`biOn` = 1 时有效；两个 `vec4<u32>` 依次是灰、红、绿、蓝的范围，每项打包成 `black_lo | black_hi << 8 | white_lo << 16 | white_hi << 24`，由 `model/blendIf.ts` 的 `packBlendIf` 生成，在 `displayProgram` 里放到图层、组的 `end`、剪贴组底层的 `#clipend` 上，与 Worker 的 `composite_program` 相同）、`mode`（`BLEND_INDEX` 的混合模式序号）、`visible`、`slot`；`m` / `t` 是图层变换的逆矩阵（自由变换预览）；`interp` 0 = 最近邻，1 = 双线性，3 = 透视且 `w < 0` 一侧在前；`pw` 是透视预览的分母 `w = pw.x·X + pw.y·Y + 1`；`pad` 是蒙版状态（0 无，1 启用，2 停用）；`maskValue` 是蒙版缺省值；`op` 0 图层，1 组开始，2 组结束，3 调整图层，4 快速蒙版，5 挖空标记（里程碑 459：把当前 `acc` 存进每像素寄存器 `marks[adjKind]`，`MARKS` = 4 格，native.md §6.118）；`isolated` 1 隔离组，2 剪贴（source-atop），3 以调整图层为基底的剪贴组的结束（里程碑 447：组的结果当作不透明颜色，按 不透明度 × 蒙版 与基底模式混到背景上，alpha 保持背景的，对应 Worker 的 `keep_alpha`，native.md §6.105），4 穿透组作基底时组自身颜色的分离（里程碑 450：从栈里取组内容在背景拷贝上的结果与背景本身，`C = clamp((R·a_R − (1 − a_g)·B·a_B) / a_g)`，alpha 为隔离那一遍的 `a_g` 乘填充与蒙版，对应 Worker 的 `uncomposite`，native.md §6.110）；5 挖空图层的结束（里程碑 459：组内容当作不透明颜色，先按 填充 与图层模式混到挖空目标上，目标是 `marks[adjKind − 1]`，`adjKind` = 0 时为透明，再按 组 alpha × 不透明度 在背景与它之间插值，对应 Worker 的 `end_knockout`）；组结束也用 2 表示被剪贴的组落到基底上；`adjKind` / `adjA` / `adjB` 调整参数；`ovColor` / `ovMode` / `ovOn` 颜色叠加；`gr*` 渐变叠加（`grLine` / `grStyle` / `grDir` 见第 5 节；`grDir` 是里程碑 375 放进 `biOn` 之后原来的对齐空位的 `vec2<f32>`，`META_STRIDE` 不变）。
- `Stamp`（`shaders/stamp.ts`）：`tip` = (cos 角度, sin 角度, 1 / 圆度, 圆形时为 1)。
- `View`（`shaders/display.ts`）：`rot` 是视图旋转的 (cos, sin)；`viewFlags` 位 0 = View ▸ Flip Horizontal（旋转后的 x 取负，以画布中心为轴，见 [page.md](page.md) §3），位 1 = 整数倍放大且未旋转、用最近邻（见 §7.1）；`tipCos` / `tipSin` / `tipRound` 是光标轮廓的笔尖（圆度 0 表示圆）；`selM` / `selT` / `selXf` 是 Transform Selection 预览时蚂蚁线用的逆矩阵。
- `Bake`（`shaders/bake.ts`）：Blur / Sharpen 时 `color.xy` 是笔迹矩形在 `cloneSrc` 里的偏移，`color.zw` 是它的尺寸。
- `Smudge`、`Down`（降采样）、`adjust.ts` 的 `Params`：字段即用途。

叠加（2026-11-24 起）：`LayerMeta` 的 `grLine.w` / `grTo.w` 放渐变的起止不透明度，`ovColor.a` / `grFrom.a` 是绝对不透明度（图层 × 效果，不含 Fill）。合成循环先 `place` 内容（`m.opacity` 含 Fill），再 `place` 渐变叠加和颜色叠加（颜色 + 内容的 alpha），剪贴组里的图层同样走 `place` 的 atop 分支；`m.opacity` 为 0 但有叠加的条目不跳过。

宽色域输出（2026-11-24）：`GpuEngine.wideOutput` 启动时探测运行时是否校验 `colorSpace`（未知值抛 TypeError）。支持时，带非 sRGB 配置文件的文档用 `display-p3` 画布，`ColorXf` 的矩阵换成 sRGB→P3 × 文档→sRGB；画布上下文被多个文档共用，`DocGpu.frame` 每帧按当前文档的空间重配（`CONFIGURED` WeakMap 记已配的空间）。

## 4. 笔迹模式码

`uniforms.ts` `strokeCode(stroke)` → 着色器的 `tool`：

| 码 | 工具 | 着色器里的处理（`shaders/common.ts`） |
|---|---|---|
| 0 | Smudge | 不叠加笔迹：涂抹在 `StrokePipeline` 的 `#encodeSmudge` 里边画边直接写图层页 |
| 1 | 画笔（以及画蒙版） | `applyStroke`：颜色按覆盖率 over 到图层上 |
| 2 | 橡皮 | `applyStroke`：alpha 乘 (1 − 覆盖率) |
| 3 | 锁定透明像素时的画笔 | `applyStroke`：只改颜色，alpha 不变（protocol §5.14） |
| 4 | 仿制（Clone Stamp、History Brush，Healing 的预览） | 颜色取自源（见第 7 节 `BAKE` / `COMPOSITE`），按源的 alpha 叠加 |
| 5 / 6 | Dodge / Burn | `toneStroke` |
| 7 / 8 | Sponge 加饱和 / 去饱和 | `toneStroke` |
| 9 / 10 | Blur / Sharpen | `focusStroke` |

`strokeColor`：笔迹颜色 uniform；色调工具（5–8）在 `.r` 里放 Range（0 阴影，1 中间调，2 高光），不放颜色。

- `toneStroke`：先把颜色量化到 8 位；亮度 `l = 0.299 r + 0.587 g + 0.114 b`；Dodge / Burn 的权重按 Range 取 `(1−l)²`、`4l(1−l)`、`l²`；Sponge 以亮度为中心按 `1 ± s` 缩放色度；alpha 不变。运算顺序与 Worker 相同。
- `focusStroke`：`b` 是笔画开始前图层的 5×5 二项式模糊（每个方向 (1 4 6 4 1)/16，边缘像素重复），在预乘颜色上算；Sharpen 的目标是 `2·o − b`。运算顺序与 Worker 相同。

## 5. 调整码与 LUT 布局

`layout.ts` `ADJUST_CODES`：invert 1、desaturate 2、threshold 3、levels 4、hue_saturation 5、curves 6、brightness_contrast 7、posterize 8、exposure 9、vibrance 10、color_balance 11、black_white 12、gradient_map 13、photo_filter 14、channel_mixer 15、selective_color 16、replace_color 17；`ADJUST_CONSTS` 生成同名的 WGSL 常量 `ADJ_*`，`satisfies Record<AdjustKind, number>` 保证不漏种类。`uniforms.ts` `adjustUniform` 把参数换成两个 `vec4`（`a`、`b`）；用表的种类把表的起点放在 `b.x`（`lutBase`）。

LUT 是一个 `f32` 存储缓冲（`AdjustLut` 持有）：

- 前 `PREVIEW_LUT` = 768 项给对话框的破坏性预览（Color Balance 要 3 × 256）；
- 之后每个用表的调整图层一块，`AdjustLut` 的 `#bases` 记 “图层 id → 块的起点”，缓冲不够时加倍重建，并拷回预览那一块。

各种类的表（`model/adjustments.ts` `adjustTable`）：

| 种类 | 表 |
|---|---|
| curves | 256 项，来自曲线的 `lut` |
| color_balance | 768 项：每个 8 位亮度的偏移，红、绿、蓝依次各 256（`colorBalanceTable`，按 Worker 的构造方法，protocol §5.7） |
| channel_mixer | 12 项：每个输出通道的红、绿、蓝权重和常数（%/100），顺序 `MIXER_KEYS` |
| selective_color | 36 项：9 个范围 × (c, m, y, k)，键名 `<range>_<ink>`，顺序 `SELECTIVE_KEYS`（着色器按这个顺序读）；`a.x` 是 Relative |

另外几个约定：Photo Filter 的 `a.w` 是 Density，`b.y` 是 Preserve Luminosity（恢复 HSL 亮度）；Hue/Saturation 的色相以度为单位，饱和度、明度是 −1..1；Replace Color 的 `a.xyz` 是取样色、`a.w` 是 Fuzziness，`b.xyz` 是 H/S/L 的改变量。

渐变叠加（`model/layerTree.ts` `gradientMeta`，对应 Worker 的 `gradient_position`）：`grStyle` 0 线性 `t = dot(p, line.xy) + line.z`；其余样式 `line.xy` 是包围盒中心 `c`、`line.z` 是倒数半径（反射用半长 `h`，径向 / 角度 / 菱形用 `R`），`grDir` 是角度方向 `u = (cos θ, −sin θ)`，`v = p − c`、`along = v·u`、`side = v.x·u.y − v.y·u.x`：1 径向 `|v| · line.z`，2 角度 `atan2(side, along) / 2π`（负值加 1），3 反射 `|along| · line.z`，4 菱形 `(|along| + |side|) · line.z`（里程碑 375，公式见 protocol §5.12）。投影、发光、光泽、斜面、描边的等高线、杂色和渐变描边都在 Worker 的派生栅格里算好，页面照常按 `channel` 读页显示，所以没有对应的 WGSL。多实例（里程碑 375）的额外投影、内阴影、描边、颜色叠加、渐变叠加是 `displayProgram` 里的伪图层 `<id>::<channel>~k`（`model/styles.ts` 的 `styleInstances` 编号），放在对应主效果之后；额外的颜色 / 渐变叠加读 Worker 的 `color_overlay~k` / `gradient_overlay~k` 栅格（alpha 已是内容 × 蒙版），排在图案叠加之后，与 Worker 的 `effect_draws` 同序。

## 6. 滤镜预览

`FilterPass`（`filter.ts`）每帧在显示级别上算可见区域，结果写进一张覆盖纹理，合成时替换目标图层（`filterOn` / `filterO`）。流程：`load`（从页图集读进中间纹理）→ 若干模糊 pass → `finish`（按 `Filt.kind` 收尾，写覆盖纹理）。中间纹理精确时用 `rgba32float`，否则 `rgba16float`。

**计划。** `filterPlan(radius, level)`（高斯类：Gaussian Blur、Unsharp Mask、High Pass）：模糊在 `max(显示级别, ⌈log₂(radius / 8)⌉)` 级上做（≤ 4），σ = radius / 2^级别，taps = ⌈3σ⌉；σ ≥ 2 时用三次盒式模糊近似（`boxPlan`），否则精确核。其他种类走 `kindPlan(params, level)`，返回 `null` 表示用 `filterPlan`。Box Blur 和 Motion Blur 在显示级别上直接算（没有模糊金字塔），偏移和半径按级别缩放。

**passes。** Add Noise、Motion Blur、Emboss、Find Edges 和所有 kind ≥ 9 的滤镜不跑模糊 pass，`finish` 直接读已加载的图层；Minimum / Maximum 两个方向各跑一次 `extreme`；有 `boxes` 时每个方向三次 `box`；否则每个方向一次 `convolve`。

**kind 码**（`KIND_CODES`，`finish` 按它分支）：unsharp_mask 1、add_noise 2、motion_blur 3、high_pass 4、emboss 5、find_edges 6、minimum 7、maximum 8、twirl 9、pinch 10、spherize 11、polar 12、ripple 13、clouds 14、difference_clouds 15、mosaic 16、solarize 17、wave 18、zigzag 19、crystallize 20、pointillize 21、blur 22、blur_more 23、sharpen 24、sharpen_more 25、median 26、diffuse 27、wind 28、offset 29、dust_scratches 30、trace_contour 31、tiles 32、custom 33、fibers 34、despeckle 35、hsb_hsl 36。

**weights 布局**（`kindPlan` 写，`finish` 读）：

| 滤镜 | 计算级别 | weights |
|---|---|---|
| Emboss | 显示级别 | `[ox, oy]`：Worker `emboss_offset` 的偏移按级别缩放 |
| Mosaic | 使格子最多 16 texel 宽的最粗级别（不细于显示级别） | `[cell, canvas w, h]` |
| Crystallize / Pointillize | 显示级别 | `[cell, 背景 r, g, b, canvas w, h]`；种子可能在两个格子之外，taps 按 2·cell 算 |
| Offset | 显示级别 | `[dx, dy, 空出区域 (0 透明, 1 重复, 2 环绕), canvas w, h]`；环绕可能从任何地方取像素，所以要整个级别 |
| Custom | 显示级别 | `[25 个核值, scale, offset, canvas w, h]` |
| Tiles | 显示级别 | `[块大小, 最大偏移 px, 背景 r, g, b, canvas w, h]`；块大小按 Worker 的方法由短边上的块数算出 |
| Trace Contour | 显示级别 | `[level, 0 下侧 / 1 上侧, canvas w, h]` |
| Wind | 显示级别 | `[最长条纹, 方向 (+1 从左), canvas w, h]` |
| Median / Dust & Scratches | 使半径最多 5 texel 的最粗级别 | `[该级别的半径, canvas w, h, 阈值]`（阈值 −1 表示 Median） |
| Clouds / Difference Clouds / Fibers | 显示级别 | `[种子 (按位), 前景 r, g, b, 背景 r, g, b, variance, strength]` |
| 扭曲类（Twirl、Pinch、Spherize、Polar、Ripple、Wave、ZigZag） | 显示级别 | `[框 x, y, w, h, 值, mode / 波长 / ridges, canvas w, h, type / style]` |
| Motion Blur | 显示级别 | 偏移对的展平数组 |
| Warp，一块（kind 37） | 显示级别 | `[框 x, y, w, h, 0, 0, canvas w, h, 16 个控制点]` |
| Warp，网格（kind 37，里程碑 422） | 显示级别 | `[框 x, y, w, h, cols, rows, canvas w, h, 控制点格子, us, vs, 每块的包围盒 4 个数, 格子原点 x, y, 格子边长 32, 格子列数, 行数, 每格的起止偏移, 各格的块号]` |

Warp 的两种布局靠第 5 个数区分：一块时它是 0，`finish` 走 `warpSource`；网格时它是列数，走 `warpGridSource`。`warpGridSource` 先按像素所在的 32 px 格子取出候选块，再按行优先的顺序逐块做包围盒测试和牛顿迭代，第一个有解的块胜出，与 Worker 的 `warp_grid_raster` 一致（native §6.48）。牛顿迭代在块原点的相对坐标里做，收敛判据是误差平方 < 1e-6：用文档绝对坐标、判据 1e-3 时，单精度在大坐标上舍入，Fisheye 有 327 个字节差大于 1，Inflate、Squeeze 各有 203、291 个。

对照结果（里程碑 422，1200 × 800 的棋盘加圆环图层，每种样式 Bend 50 % 提交一次，HUD 的 `[golden]`）：12 种样式最大差 1、`over1` 0。Flag、Wave、Rise 分别有 6、3、6 个字节差大于 1，都在曲面边缘 alpha 为 0 或 1 的像素上（Worker 透明、GPU alpha 1，颜色字节差到 200），是单精度与双精度在收敛判据边上取舍不同。4 × 4 自定网格拖动锚点、再垂直拆分和交叉拆分成 6 × 5 后提交，最大差 1、`over1` 0。

## 7. WGSL 程序

| 导出（模块） | 入口 | 作用 |
|---|---|---|
| `PAGES`、`LEVEL_LOOKUP`、`LEVELS_STRUCT`、`LAYER_AT`、`selAt(uniform, enabled)`（`shaders/common.ts`） | — | 页表查找片段，拼进各程序（第 2 节）；`selAt` 生成选区取样函数（选区关时为 1，选区纹理外为 0），bake、adjust、composite、smudge、maskBake 只差 uniform 名和开关字段名，M392 起由同一模板生成，生成的 WGSL 与之前逐字节相同；`LAYER_AT` 另有 `focusBlurAt`：Blur / Sharpen 预览用的、显示级别上的 5×5 模糊（100% 时精确，缩小时是显示像素上的模糊） |
| `BLEND`（`common.ts`） | — | 27 种混合模式：可分离的 `blend1`，整像素的 `blend3`（深色 / 浅色比较 `lumOf`，HSL 四种用 `setSat` / `setLum` / `clipColor`）；`overFill`（特殊八种的 Fill，protocol §6）、`over`（Fill = 1）、`overAt`（溶解：`dissolveNoise` 与 Worker 的 `coord_hash` 同一哈希，坐标为文档坐标 `o · n`）；以及笔迹函数 `applyStroke`、`paintStroke`（带坐标，供溶解）、`toneStroke`、`focusStroke` |
| `ADJUST_FN`（`common.ts`） | — | `adjustRgb` 与 HSL 辅助函数：Hue/Saturation 对应 Worker 的 `hue_saturation`；Color Range 的权重（取样色 `a.xyz`、Fuzziness `a.w`，按 8 位像素算），像素按权重移向它的 Hue/Saturation 结果 `b.xyz`；Photo Filter（乘滤色，按 Density 混合）；Selective Color 对应 Worker `adjust.cpp` 的 `selective_color`（先算各范围的权重，每种油墨按 权重 ×（自身改变量 + 黑色改变量）移动，Relative 时再乘油墨量） |
| `STAMP`（`stamp.ts`） | `main` | 把一批印点画进分页的笔迹 mask；乘积形式，与印点顺序无关；椭圆笔尖：u 沿长轴，v 垂直于长轴再除以圆度（Worker 的椭圆笔尖） |
| `COMPOSITE`、`COMPOSITE_PREFIX`（`composite.ts` 的 `compositeShader(format)`，输出 `rgba8unorm` / `rgba32float`） | `main` | 按 `metas[start, count)` 合成可见区域到合成纹理（`start` > 0 时从前缀纹理接着合成，§7.2）（Blend If：`blendIfWeight` 用 `biLevel` / `biRange` / `biSide` 算出与 Worker `blend_if_weight` 相同的权重——8 位色阶、灰 `(30R + 59G + 11B + 49) / 100`（`model/blendIf.ts` 的 `blendIfGray` 是同一公式的 TS 参考，单元测试用 Worker 的取值核对）、分开的点两端各算一级、本图层四项再乘下一图层四项——普通图层乘进 `place` 的不透明度，调整图层乘进 不透明度 × 蒙版，组的 `end` 乘进组的 k；剪贴层的下一图层按 source-atop 把 alpha 当作 0 / 1，见 native.md §6.78）：组的 begin / end（组蒙版逐像素缩放组的不透明度，对应 Worker 的 `end_group`）；调整图层（把到此为止合成的 8 位颜色调整后，按 不透明度 × 蒙版 当作不透明背景混回，alpha 不变，对应 Worker 的 `adjust_span`）；剪贴层 source-atop（当作组目前不透明来混合，保留组的 alpha）；快速蒙版（未选中处画 Photoshop 的红色，`meta` 的不透明度 50%；画笔预览画到通道上）；渐变叠加在颜色叠加之前，两者都当作不透明背景，alpha 不变（颜色叠加像 Worker 的 fill raster 那样重新着色）；选中像素的自由变换（经逆矩阵双线性取样，提交时是双三次）；当前图层上的实时笔迹（Clone Stamp：源偏移处图层自己的像素，按 覆盖率 × alpha；History Brush：源是另一个显示槽） |
| `BAKE`（`bake.ts`） | `main` | 笔画结束时把笔迹写进图层页（乘选区）。Blur / Sharpen：`cloneSrc` 存笔迹矩形外扩 2 px（裁到画布）的图层；Clone Stamp：`cloneSrc` 存源偏移处的图层，与 `source` 对齐 |
| `SMUDGE`（`smudge.ts`） | `main` | 涂抹预览，每个印点一次 dispatch，按笔画顺序，与 Worker 步骤相同：mode 0 装载画笔缓冲（Finger Painting 的颜色，或第一个印点的框）；mode 1 跑一个印点：在框内每个像素拾取 `accum = accum·S + c·(1−S)`，再把 `c + (accum − c)·覆盖率` 写进图层页 |
| `ADJUST`（`adjust.ts`） | `main` | 破坏性调整的本地 bake（`DocGpu.bakeAdjust` 转给 `AdjustLut.bake`：先在 GPU 上写进图层页，再由 `commitLocal` 提交） |
| `MASK_BAKE`（`maskBake.ts`） | `vs` / `fs` | 笔画结束时把笔迹写进蒙版页（渲染管线，目标 `r8unorm`，乘选区） |
| `DOWNSAMPLE`（`downsample.ts`） | `main` | 从 0 级降采样到 1–4 级（上传或 bake 之后） |
| `filterShader(format)`（`filter.ts`） | `load`、`convolve`、`box`、`extreme`、`finish` | 滤镜预览（第 6 节）。`extreme`：Minimum / Maximum 沿一个轴的滑动极值；第一遍读已加载的预乘图层、在直通颜色上算，透明样本取中性值（min 为 2，max 为 −1），第二遍读第一遍的结果 |
| `DISPLAY`（`display.ts`） | `vs` / `fs` | 视图变换、棋盘格、蚂蚁线（Transform Selection 时经逆矩阵）、笔刷光标轮廓（椭圆距离除以梯度，线宽均匀）、校样与色域警告（`proofLut`，§3） |

`finish` 的各分支与 Worker 函数的对应：

| 滤镜 | 对应 Worker（`filter.cpp` 等） | 说明 |
|---|---|---|
| Clouds / Difference Clouds / Fibers | `clouds_value`、`fbm_value`、`fibers_value` | fBm：8 个八度的 smoothstep 值噪声，归一化，再拉伸到两种颜色；在块中心像素处求值 |
| 扭曲类（kind 9–13、18、19） | `distort_source` | Worker 的逆映射，文档像素坐标，在图层上双线性取样。Wave：`[4]` 振幅、`[5]` 波长、`[8]` 类型（正弦、三角、方波）；ZigZag：`[4]` amount、`[5]` ridges、`[8]` 样式（around、out、pond） |
| Add Noise | `noise_offset` | 8 位色阶上的偏移（protocol §5.11） |
| Motion Blur | `motion_offsets` | 已加载的预乘图层按 weights 中的偏移取平均 |
| Custom | `apply_custom` | 每通道 `floor(Σ k·v / scale + offset + 0.5)`，在 5×5 直通字节上；alpha 不变 |
| Tiles | `apply_tiles` | 对块中心像素求值（0 级精确） |
| Trace Contour | — | 每通道与右邻或下邻跨越 level 时为 0，否则 255 |
| Offset | `apply_offset` | 落后 (dx, dy) 的像素；画布外取透明、最近边缘像素或环绕 |
| Diffuse / Wind | `apply_diffuse_wind` | 0 级精确 |
| Median / Dust & Scratches | — | 每通道在 F.level 上 (2r+1)² 窗口的中值，用对 8 位值的二分查找（数 ≤ 它的样本个数）；Dust & Scratches 在中值与原值相差不超过阈值处保留原像素 |
| Blur / Blur More / Sharpen / Sharpen More | `apply_small_kernel` | 二项式 3×3 / 5×5，Sharpen 为 `p + a(p − 3×3 模糊)`，预乘像素，边缘重复 |
| Despeckle | — | 亮度 Sobel 幅值 / 4 ≥ 16 处保留原像素 |
| Crystallize / Pointillize | `crystal_seed` | 块中心像素的种子，取种子处颜色；Pointillize 在 0.45 格以外是背景，点画在背景上 |
| Mosaic | — | 包含块中心的格子（从画布原点起）的预乘均值，取 F.level 上中心落在格内的 texel |
| HSB/HSL | — | 字节的色相、饱和度、亮度 / 明度写入 R、G、B |
| Solarize | — | 大于 127 的通道反相 |
| Emboss / Find Edges | — | Worker 的公式，在直通 8 位颜色上，alpha 保留 |
| High Pass | — | 中灰加上模糊去掉的细节 |

### 7.1 显示取样（`sampleDoc`，里程碑 368）

设备像素对文档像素的放大率 m = `zoom·dpr·scale`（`scale` 是显示级别的 2^L）。

- **m 是整数（误差 < 1e-4）且没有旋转**：最近邻（`textureLoad(floor)`）。平移在没有旋转时总是取整到设备像素（下面），所以 100 %、200 %……时纹素边落在设备像素边上，100 % 的屏幕像素就是合成纹理的字节。
- **其余 m ≥ 1**（133 %、150 %、Retina 上的 66.7 % 即 m = 1.33，或任何旋转）：锐利双线性。在纹素中心坐标 `t = at − 0.5` 上取 `i = floor(t)`、`f = t − i`，权重 `w = clamp((f − 0.5)·m + 0.5, 0, 1)`（`model/viewXf.ts` 的 `sharpWeight` 是同一公式，有单元测试），四个 `textureLoad`（下标夹在 `region` 内，不经 sampler，不会取到区域外的纹素）按预乘 alpha 插值后再除回。纹素内部是平的，只有纹素边上约一个设备像素宽的过渡：不会出现 150 % 时 1、2 个设备像素交替的列宽在平移时闪烁，旋转视图也没有锯齿。m 越接近 1 越接近普通双线性；m = 1 且旋转时就是双线性。
- **m < 1**：不变，合成纹理上 4 个双线性样本近似足迹面积平均。

Photoshop 在放大时是最近邻、像素边缘清晰；这里在整数倍时与它相同，非整数倍时边缘多一个设备像素的抗锯齿（与 PhotoCraft 的做法相同，research 05 §2.2）。golden（§8）比的是 0 级合成纹理，不经过 `sampleDoc`，不受影响。

**平移对齐。** `actions/core/view.ts` 的 `setPan` 是所有改平移的入口（适合窗口、填满屏幕、`zoomAt`、`panBy`、旋转、导航器、Match Location、画布尺寸改变后的 `#reshape`），视图没有旋转时用 `alignPan` 把 `panX` / `panY`（设备像素）取整；舍去的小数留在 `panRest` 里，下一次 `panBy` / `setRotation` 加回去，所以触控板一次不到半个设备像素的滚动累积起来仍会移动。旋转时不取整（取整误差会随旋转工具的每一小步累积成漂移）；回到 0° 时再取整。翻转的轴是 `Math.round(画布宽)/2`，与显示着色器用的整数画布宽相同，所以翻转不破坏对齐。

**CPU 显示**（`render/cpu/display.ts`）用同一个判定（`sharpSampling`）：需要锐利双线性且 k = ceil(m) ≤ 4 时，先把 0 级瓦片按 k 倍最近邻放大（`upscale.ts`，放大结果按瓦片缓存，每帧没用到的丢掉）写进“瓦片平面”（里程碑 373，见下），再开着平滑把平面缩小到目标大小（缩小 m/k ∈ (0.5, 1]，过渡约一个设备像素）。不用 floor(m) 再放大：这个运行时的 Canvas 2D 放大滤波很宽，1 px 棋盘格在 133 % 时整片发灰（灰度只在 36–219 之间）。m > 4 且没有旋转时用最近邻（列宽差 1 个设备像素，相对 ≥ 4 个已经不明显），旋转时仍按 k = 4 放大后平滑。整数倍时与以前相同（关平滑），m < 1 开平滑。与 GPU 的结果样子相同但不是逐字节相同（里程碑 368 实测见 milestones.md）。

**CPU 显示的瓦片平面（里程碑 373）。** 以前每块 256² 瓦片单独 `drawImage` 到主画布。旋转视图里每块的目标矩形是一个斜的四边形，光栅器给每块的边各自算覆盖率再 source-over 叠起来：共享边上的像素 A 覆盖 c、B 覆盖 1 − c 时叠出来的不透明度只有 (1 − c) + c·c = 1 − c·(1 − c)（c = ½ 时 3/4），背景从每条瓦片边透出来，成了 256 文档像素一格的细灰线（M371 的截图）。现在可见瓦片先按显示级别的纹素（锐利取样时 ×k）用 `putImageData` 拼进几张轴对齐的“块”画布（`#plane`；可见范围乘 k 超过 `PLANE_SIDE` 8192 时退到更粗一级），主画布每帧按视图变换把这几块各画一次，只做一次重采样，与 GPU 从合成纹理取样相同。块不是一整张：O26 记下运行时（vello 的图片图集）在图集放不下时静默丢掉大图，`?cpu` 在 GPU 运行时（acdev-o22）上一张 3840² 的平面整张不显示、局部重画时缺一块，所以按 `CHUNK`（1024 画布像素，k 倍时取整到瓦片）切块。块固定在显示级别的网格上（第 i 块从 i·per 块瓦片开始，`plane.ts` 的 `chunkAt`），与可见瓦片范围（四周多一块瓦片）相交的块保留，平移时只为新露出的块建画布、写瓦片；级别或 k 变了才全部换掉（画布回收复用，最多留 8 张备用）。块与块的接缝用重叠消掉（`plane.ts` 的 `chunkAt`；`plane.test.ts` 按网格铺满整个平面检查覆盖与重叠）：每块画布四周多存 `APRON`（4）个画布像素的邻块内容，画时向右、向下各多画这 4 像素，先画的块盖住后画的块的左 / 上边缘，后画的块边上的抗锯齿只与同样的内容混合；四周多存的像素也让双线性取样在块边上取到真实的邻居。对不透明内容这样没有缝；半透明像素在块的左 / 上边那 1 个设备像素宽的抗锯齿带里会被叠两次（每 1024 纹素一条，比以前每 256 一条且透出背景轻得多），没有消掉。每个块按格记着放进去的是哪块瓦片（或哪块父级的降级内容、或空），每帧只写可见范围里变了的格（一块瓦片在块边上时也写进邻块的重叠区）；主画布每帧只有可见块数次 `drawImage`（原来每块瓦片一次）。

**块整张画、不开文档裁剪（里程碑 380）。** 为了在 CPU 光栅的运行时上不产生裁剪层，块画布改成只向右、向下带 4 像素重叠（文档右 / 下边是重复的边缘像素），每块画整张；不旋转时文档区域按像素中心判定（与上面 `fs` 里 `all(doc >= 0) && all(doc < V.canvas)` 相同），背景最后画在文档外，所以文档边是硬边，与 GPU 一致（以前是裁剪的抗锯齿边，边上那一列混进了棋盘格和背景）。左 / 上块边的取样：块画布左边没有邻块的像素，最左半个纹素的双线性取样夹在边上；后画的块盖在前一块的重叠区上面，所以接缝处像素中心离块边不到半个纹素的那一列设备像素用的是夹取的值（只在开平滑时；最近邻没有差别；实测见 milestones.md 里程碑 380）。细节见 page.md §8。

### 7.2 视口前缀缓存（里程碑 370）

拖动当前图层的不透明度、Fill、混合模式、Blend If、可见性，或者在当前图层上画画时，当前图层下面的条目每帧都一样，却被每帧重新合成一遍。前缀缓存把“检查点以下”的合成结果按当前视口存起来，之后每帧从检查点接着合成，代价从 O(全部条目) 变成 O(检查点以上的条目)。只缓存当前视口，不缓存整份文档（PhotoCraft 的整块 chunk 缓存、上限 512 MiB 的做法不照搬，research photocraft 02 §P1-5、05 §1.4）。

**数据结构**（`PrefixPass`，§1.1）：

- `#prefix`：一张 `rgba32float` 纹理（`STORAGE_BINDING | TEXTURE_BINDING`），存检查点处着色器的累加器 `acc`（直通颜色 + alpha，f32）。用 f32 而不是 f16：前缀之后的每一步都和不用缓存时逐位相同，因此缓存与不缓存的合成纹理逐字节相同（f16 的舍入误差会被上面的色彩减淡等模式放大，超过 golden 的 1 级）。
- `#prefixAt = {level, cut, rect}`：纹理对应的显示级别、检查点、矩形。矩形 = 可见矩形 `#visible` 四周各加 2 个纹素（锐利双线性取样会碰到可见矩形外一个纹素），裁到 `#region`；不是整个 `#region`（它在可见区域外还有 25 % + 64 的余量，面积约是可见区域的 2.25 倍）。纹理多分配 64 纹素的余量，够用且面积不超过需要的 2 倍时重用。新分配前向预算 `request`；不批准时记下“尺寸 + 总额”，两者都没变就不再申请（`request` 会先挤压后台文档，不能每帧来一次），这期间按不缓存合成。
- `#prefixMetas`：建前缀时 `metas` 缓冲前 `cut` 个条目的 `u32` 拷贝；每次用缓存前和这一帧的 `metas` 比，任何一个字不同就整张重建（覆盖变换、`setHidden`、槽号、蒙版状态、渐变参数等不经 `setLayers` 比较的字段）。
- `#below`（文档坐标）：前缀需要重算的矩形；`#belowFresh`：上一帧以来是否有检查点以下的变化。
- `#stale = {rect, hole}`（显示级别坐标）：用前缀的帧只合成 `hole`（即前缀矩形）里的部分，`rect` 减去 `hole` 是合成纹理里推迟了的像素。

**检查点**（`prefixCut(order, activeId)`）：从当前图层的第一个条目（`ownerOf` 去掉 `::效果`、`#begin` / `#clip` / `#clipend`、`@历史源` 后缀后与当前图层 id 相同的第一个条目；效果伪图层如投影在图层之前）往前，取最近的一个“组深度为 0”的边界。只在顶层设检查点：深度 0 时着色器的全部状态就是 `acc`（组栈为空），所以从检查点接着合成与一次合成完全相同，与组、穿透组、隔离组、组蒙版、剪贴组（`displayProgram` 把剪贴组包成 `#clip` / `#clipend` 的隔离组）、Blend If（读 `acc` 作为下一图层）、调整图层（读 `acc`）、溶解（按文档坐标）的语义无关。当前图层在组里时，检查点在它所在的顶层组之前；当前图层是剪贴层或剪贴底层时，在整个剪贴单元之前。挖空（里程碑 459）的目标存在寄存器 `marks` 里而不在前缀纹理里，所以 `prefixCut` 遇到第一个 `mark` 条目就停：检查点不会越过 Background 或挖空组开始处的标记，从检查点接着合成时标记都还会重新写一遍。快速蒙版时当前条目是 `::quickmask`，检查点在它之前。检查点 < `MIN_CUT`（2）时不用缓存。

**每帧**（`PrefixPass.encode`）：

1. 前缀矩形变了（平移、缩放、旋转、窗口尺寸或 DPR 变化都会改变可见矩形）且有推迟的像素时，把 `#stale.rect` 并进这一帧要合成的矩形。
2. 没开缓存（`?prefix=0`）、检查点 < 2、上一帧以来有检查点以下的变化（`#belowFresh`）、或预算不批准前缀纹理时：照旧整栈合成脏矩形（并上推迟的像素），`#below` 保留，留到下一个只有上层变化的帧再重建前缀。这样只改下层的操作（例如在底层上画画时检查点却在上面）不多付建前缀的代价。
3. 否则：纹理的级别、检查点、矩形或 `#prefixMetas` 不符时 `#below` = 整个文档；`#below` ∩ 前缀矩形非空时用 `COMPOSITE_PREFIX` 合成 `metas[0, cut)` 写进前缀纹理（`activeIndex` 置空，笔迹、滤镜、浮动选区、调整预览都不进前缀）；然后用 `COMPOSITE` 从 `start = cut` 合成脏矩形 ∩ 前缀矩形；脏矩形超出前缀矩形的部分记进 `#stale`。

两个 pass 用各自的 uniform 缓冲（`PrefixPass` 的 `#compositeUniform`、`#prefixUniform`），因为同一个命令编码器里的 `writeBuffer` 都在提交前生效。

**失效**（都在 `PrefixPass`：`markDirty` = 合成脏 + 前缀脏；`markAbove` = 只有合成脏；`markLayer(rect, id)`：`id` 在 `#order` 里第一次出现的位置 ≥ 检查点时只标合成脏，否则两者都标；不在 `#order` 里的 id 一律当作下层）：

| 变化 | 处理 |
|---|---|
| `setLayers`：`firstChange` 找到的第一个不同条目 ≥ 检查点，且检查点不变 | 只标合成脏（拖不透明度、Fill、混合模式、Blend If、上层的可见性、选中图层不变时上层的增删） |
| `setLayers`：第一个不同条目 < 检查点，或者检查点变了（选了别的图层） | 前缀整张作废（检查点变了但条目没变时不标合成脏） |
| `invalidate`、`uploadAt`、`upload`、`uploadMask`、`clearLayer`、`bakeAdjust`、`setTransform`、页加载（`PageStreamer` 的 `markDirty(rect, id)`） | 按 id：上层只标合成脏，下层两者都标 |
| 建前缀时下层有页还没到（`MISSING`，`layerAt` 用更粗级别的替身或透明） | 不另外记：真页到达时按 id `markDirty`（上一行，`toBase` 换成文档坐标），下一个只有上层变化的帧重建那块前缀；替身页被淘汰见下面“图集淘汰页”。里程碑 384 用 `?pagedelay` 与 `?prefixverify` 在页加载期间拖动、缩放核对过 |
| 笔画预览、笔画 bake、涂抹、`sampleAll` 快照 | 按当前图层（bake 按开始笔画时的图层）；当前图层总在检查点或以上 |
| `setFloat`、`setAdjust`、`setFilter` | 只标合成脏：着色器只在 `activeIndex` 上用它们 |
| `setHidden(id)` | 前后两个 id 都在上层时只标合成脏，否则两者都标 |
| `setColor`、`setProof` | 两者都标（保守；它们其实只影响显示 pass） |
| `release(id)`、`dropLevels(id)`（下层） | 只把 `#below` 设为整个 / 该矩形（不改合成脏，与以前一样） |
| 图集淘汰页（`PageAtlas.evictions` 变了） | `#below` = 整个文档：被淘汰的页之后会退到更粗的级别 |
| 视图变化（平移、缩放、旋转、翻转、视口尺寸、DPR） | 前缀矩形变了，整张重建；推迟的像素合成 |
| 预算挤压（`#shrink`）、文档转入后台（`#park`）、`destroy` | 释放前缀纹理 |
| 设备丢失 | 新的 `DocGpu`，没有前缀 |
| 切换文档 | 前一个文档 `#park`，前缀释放；切回后第一次上层变化时重建 |
| `metas` 前 `cut` 个条目的任何一个字变了 | 整张重建（兜底） |

**显存**：一个视图一张，`rgba32float` = 可见纹素 × 16 字节（加最多 64 纹素的余量）。3840 × 2160 文档适合窗口（0 级，可见 3840 × 2160）时 3904 × 2224 × 16 = 139 MB；100 % 时只有可见部分。后台文档不保留。计入 §2.1 的预算。

**`?perf` 日志**：每帧有合成时打 `[perf] {"kind":"gpu","name":"composite","ms":…}`：`clock` 为 `timestamp` 时 `ms` 是这一帧各合成 pass 的 GPU 时间之和（适配器有 `timestamp-query` 时 `GpuEngine` 请求它，`PassTimer` 给每个合成 pass 写起止时间戳，`pass` 是各 pass 的毫秒；上一帧的读回还没完成时这一帧退回 `clock: "queue"`，即提交到 `onSubmittedWorkDone` 的墙钟时间，含排队，分析时只用 `timestamp`）；`mode`：`hit`（用了前缀）、`build`（这一帧重算了前缀，`prefixPx` 是重算的像素）、`below`（有下层变化，整栈合成）、`off`（`?prefix=0`）、`none`（检查点 < 2）、`budget`（预算不批准）；`metas`、`cut`、`px`（这一帧在合成纹理里合成的像素）、`level`。

**自检**：Ctrl+Alt+Shift+P（`DisplayBackend.checkPrefix`，由 `Verifier.check` 实现）先等到没有待合成的脏矩形（每 `CHECK_WAIT_MS` = 16 ms 看一次，最多 `CHECK_WAITS` = 120 次），然后在**同一个命令编码器**里同步编出三件事：把合成纹理在前缀矩形里的部分拷到读回缓冲；用同一份 `metas` 对同一矩形、同一级别不用缓存重新合成并拷出；有前缀时再按检查点重建一份 `rgba32float` 前缀，与 `#prefix` 一起拷出。编完才提交、等读回，所以两边读到的是同一时刻的图层、页表、页内容和 `metas`，读回期间到达的页或处理到的拖动事件不会只进其中一边。打 `[prefix] {"cut","metas","level","rect","cached","pending","pixels","maxDiff","differing","box","evicted","missing","prefixDiff","prefixDiffering","prefixBox"}`：`box` 是不同像素的外接矩形（显示级别坐标）；`evicted` 是上次合成以来本文档图集淘汰的页数；`missing` 是前缀矩形里可见条目在显示级别上还缺的页数（这些像素用的是更粗级别的替身，真页到了会按 id 标脏）；`prefixDiff` / `prefixDiffering` / `prefixBox` 是缓存的前缀与重建的前缀之差（按 8 位级），用来区分“前缀旧了”和“前缀之上或前缀之外的合成旧了”。`pending` 为 true 表示等满了仍有没合成的脏矩形，结果不算数；滤镜预览开着时合成纹理含滤镜而对照不含，也不算数。里程碑 370 的结果见 milestones.md。

里程碑 384 之前的自检先记下 `pending`、再 `await` 合成纹理的读回、读回之后才编对照合成：读回期间处理到的拖动事件（`setLayers` 改了当前图层的不透明度）或到达的页只进了对照，于是报出 `pending: false`、`maxDiff` > 0 的假失败，几秒后再查又是 0。对拍里两次“前缀偶发失败”都是它，不是缓存旧了（里程碑 384）。

**逐帧核对**（`?prefixverify`，测试用）：每个用了前缀的帧（`hit` / `build`）在帧自己的编码器里紧跟合成 pass，不用缓存把前缀矩形重新合成一遍并拷出，提交后异步比较；不一致时打 `[prefix-verify] {"frame","mode","cut","prefixPx","px","level","rect","maxDiff","differing","box","missing"}`，自检结果里再带上自上次自检以来的 `verified`（核对的帧数）、`mismatched`、`worst`。比较的是整个前缀矩形，不只是这一帧合成的部分，所以没有标脏就变了的像素也会被抓到。每帧多一次整栈合成和一次读回，只用于压力测试。

**慢页**（`?pagedelay=a-b`，测试用，单位 ms）：`PageStreamer` 每次读页之前先等 a–b 之间的随机时间（`PageHost.delay`，`GpuEngine.pageDelay`），页因此晚到、乱序到，用来在页还在加载、显示还用着替身的时候拖动和缩放。`e2e/parity.ts --early --query 'pagedelay=100-1500&prefixverify'` 就是这样跑的（§8.1）。

**CPU 显示**（`render/cpu`）没有改：它显示 Worker 合成好的瓦片（`CompositeLoader`），页面上没有逐层合成。

### 7.3 合成区域（`#region`，里程碑 371）

合成纹理 `#composite` 只覆盖显示级别上的一个矩形 `#region`：可见矩形 `#visible` 四周各加 25 % + 64 纹素（`region.ts` 的 `nextRegion`），裁到该级别的大小。余量让小的平移不必换区域；换区域时合成纹理按新尺寸重建，`#stale` 清空，整个区域标脏。

以前只有可见矩形移出区域（或级别变了）才换。从适合窗口放大时级别仍是 0、可见矩形一直在旧区域里，区域就一直是整幅文档：不用前缀缓存的每一帧（`?prefix=0`、检查点以下有变化的帧、滤镜预览开着时 `rect = region`）都把整幅文档重新合成（里程碑 370 的 3840 × 2160、30 层文档放大到只看见 506 × 320 时一帧仍是 8.3 M 像素、117 ms）。现在旧区域面积超过“按当前视图算出的区域”的 `REGION_SHRINK`（3）倍时也换：放大一两步就缩到视图附近，同一缩放下的平移面积比约为 1，不会来回换。

新区域四周至少还有 64 纹素，锐利双线性多取的 1 个纹素和前缀矩形（可见矩形四周 2 纹素，裁到区域，§7.2）都在里面；换区域时前缀矩形随视图变化本来就要重建，与以前平移出区域时相同。

### 7.4 画板（里程碑 383）

- **合成**：`displayProgram` 给画板的 begin / end 条目带 `board: {rect, fill}`（`model/artboard.ts` `artboardFill`，与 Worker 的 `artboard_fill` 同值）。`CompositeProgram.writeMetas` 把它写进 begin / end 条目里本来不用的字段：`adjKind = 9`（`BOARD`），`adjA` = 矩形（f32，整数精确），`adjB` = 背景色 / 255 与 alpha。拖动画板时（`setOffset(画板 id)`）矩形按该 id 的平移量偏移，子图层的偏移照旧按各自的 id。着色器 `compositeAt`：判定点是显示级别像素 o 的块中心 `o·n + n/2`（与 Worker `level_clip` 同一规则，native.md §6.88）；begin 处点在矩形外时进入跳过状态（`skipping` 计数 begin / end 嵌套，配对的 end 之后恢复），所以矩形外的像素完全不算画板内的条目，结果就是背景栈里的值；点在矩形内时照常压栈 / 清零，背景不透明时 `acc` 直接写成背景色；end 处点在矩形外时 `acc = back`（不跳过时也成立，与 Worker 逐像素相同）。`metaChanged` 比较 `board`，改画板矩形或背景就作废检查点以下的前缀或只标上层脏（§7.2 的规则不变）。
- **前缀缓存**：画板是顶层组，它的 begin 在组深度 0，检查点规则“只在深度 0 设检查点”不用改：当前图层在画板里时检查点在画板的 begin 之前，画板的背景、裁剪都在检查点以上，每帧重算；画板之间的顶层边界都可以作检查点。从检查点接着合成仍然与一次合成逐位相同（`skipping` 从 0 开始，检查点不会落在画板内部）。`prefix.test.ts` 有画板顺序的用例。
- **粘贴板**：显示着色器的 `View` uniform 从 256 字节扩到 512，`boards: array<vec4<f32>, 16>`（`MAX_BOARDS`），个数放在 `checker.w`（以前恒为 1，没人读）。`under(doc, screen)`：没有画板（或超过 16 个）时是棋盘格；否则文档点在任一画板矩形内才画棋盘格，其余是粘贴板底色（`V.background`），所以画板之间的空隙显示粘贴板而不是透明文档的棋盘格，散图层的像素照常画在粘贴板上。画板矩形来自 `ViewState.artboards`（`renderLoop.ts` 用 `pasteboardRects`，拖动 / 改大小时用预览的矩形）。CPU 显示用同一组矩形（page.md §19）。
- **对拍**：`e2e/parity-cases.ts` 的 `artboards` 用例（§8.1）。

## 8. 与 Worker 的一致性（golden）

每个 WGSL 算子都有 C++ 参考实现，页面在提交后对照（`platform/golden.ts` `GoldenDiff`，差值统计用 `model/pixelDiff.ts` 的 `pixelDiff`，引擎的 `diffStats`、`e2e/parity-cases.ts` 和 `tools/proof-check.ts` 也用它）：逐字节比较 Worker 的结果与 GPU 的结果，记最大差（`maxDiff`）和差大于 1 的字节数（`over1`），日志 `[golden]`。**合格标准是最大差 ≤ 1**（8 位量化和浮点运算顺序带来的一个色阶）。对照的入口：

- 笔画 / 本地 bake：`DocumentSession.#verify`、`#verifyMask`（HUD 打开时，`commitLocal` 带 `verify`，只对没有更新的本地提交排队时做）；
- 滤镜预览：`DocumentSession.verifyPreview`；
- 整个文档：`DocumentSession.verifyComposite`，把显示的合成（GPU 着色器或 CPU 瓦片）按 1024² 分块和 `composite.read` 比较。组、混合模式、蒙版都在这里汇合，所以 `displayProgram` 与 Worker `composite_program` 之间的任何偏差都会被它发现。`DocGpu.readPixels('composite')` 先把可见图层的 0 级页全部取齐：缺页时着色器会退到更粗的级别，0 级的 golden 会把它当成偏差（8K 文档缩小显示时会出现）。

必须与 Worker 逐位一致的地方：

- **取整。** C++ `std::lround` 是“半数远离零”，JS 的 `Math.round` 把 −2.5 取成 −2；凡是要和 Worker 取整一致的地方用 `filter.ts` 的 `lround`（Motion Blur 的端点、Emboss 的偏移）。Tiles 的偏移用 `Math.fround` 复现 Worker 的单精度运算。
- **迭代顺序。** Motion Blur 的偏移序列是两个取整端点之间的 Bresenham（`motionOffsets`，对应 `motion_offsets`）；涂抹逐印点按笔画顺序 dispatch；`toneStroke`、`focusStroke` 的运算顺序与 Worker 相同；合成顺序由 `displayProgram` 按 `composite_program` 的规则生成（见 [page.md](page.md)）。
- **相同的公式与常量。** 上面第 5、7 节列出的对应函数（`hue_saturation`、`selective_color`、`adjust_span`、`end_group`、`gradient_position`、`emboss_offset`、`clouds_value` 等）；Color Balance 的表由 `colorBalanceTable` 按 Worker 的方法构造；画笔光标与选项栏的笔尖预览按 Worker 画一个印点的方式生成。
- **哪些可以被 golden 检查到。** 多数滤镜预览只在 0 级（100% 显示）精确：Mosaic 在格子 ≤ 16 px、Median / Dust & Scratches 在半径 ≤ 5 时于 0 级计算，因此这个范围内的预览受 golden 检查；更大时在更粗的级别上近似。Box / Motion Blur、Blur / Sharpen 工具的预览在缩小显示时是显示像素上的近似。选中像素的自由变换预览是双线性，提交是双三次，两者本来就不同。
- **以 Worker 为准。** Healing、Spot Healing、Smudge 的预览只是示意（仿制 / 深色笔画 / GPU 涂抹），提交时总是由 Worker 的像素替换（`commitStroke` 不走本地 bake）。

校样（里程碑 378）不在 `GoldenDiff` 里（它比的是文档值的合成，校样只改显示）。它的核对：C++ 测试 `test_proof.cpp` 把 LUT 采样与 lcms2 直接变换比（52³ 个 8 位样本）；页面的 `proofLut.test.ts`；运行中的编辑器里 GPU 与 `?cpu` 两个显示后端在 100 % 下截图逐像素比（结果见 milestones 里程碑 378）。

### 8.1 自动对拍（`e2e/parity.ts`，里程碑 355）

`verifyComposite` 原来只在手按 Ctrl+Alt+G 时跑。`e2e/parity.ts` 把它变成一组固定的用例，在默认预算和 16 MiB 的极小预算下各跑一遍：

```bash
../build/acdev-o44 dev --verbose                         # 记下日志里 listening on …/<pid>.sock 的 pid
ACDEV_CLI=../build/acdev-o44 bun e2e/parity.ts --session <pid> [--budgets default,16] [--only blend-modes,masks] [--out /tmp/parity]
```

- **用例**（`e2e/parity-cases.ts`）直接拉起 `native/build/editor-worker`（不经过页面），用 op 建 10 个文档，导出为 PSD（`blend-if` 是里程碑 364 加的，见本节末尾）：`blend-modes`（1024×1040，26 种非 normal 混合模式各一条带渐变 alpha 的横条，一半不透明度 0.7）、`special-eight-fill`（特殊八种，Fill 0.45）、`clipping`（椭圆底层上 4 个剪贴层，normal / multiply / screen / overlay）、`groups-nested-12`（12 层嵌套组，pass-through 与隔离组交替，部分组不透明度 0.9）、`masks`（羽化椭圆蒙版、渐变蒙版 + multiply、density / feather、停用的蒙版、带 density / feather 的组蒙版、带 density / feather 的矢量蒙版、像素蒙版与矢量蒙版都带羽化的图层）、`adjustment-layers`（11 种调整图层，不同不透明度与混合模式，部分蒙版遮掉一列；最后一个是画出来的曲线：复合与红色通道各一张没有控制点的 256 项表，斜率 ≤ 1，见下）、`layer-styles`（投影、描边、外发光、内阴影、内发光、斜面、光泽、颜色叠加、渐变叠加、组合 + Fill 0.4）、`layer-style-depth`（里程碑 375：等高线 Cone / Ring - Double / Half Round / Sawtooth 1 + 杂色的投影、外发光、内阴影、内发光，光泽与斜面光泽等高线，斜面等高线，菱形 / 角度渐变描边，角度 / 反射 / 菱形 / 径向渐变叠加）、`deep-16bit`（16 位，柔光、Fill 0.5 的颜色减淡 + 蒙版、曲线调整图层，低字节与高字节不同）、`large-2048`（2048²，6 个带噪声的照片层）。不透明度和 Fill 取 k / 255，PSD 往返不改变它们。每个文档导出后在 Worker 里重新打开，检查该用例的特征（混合模式、Fill、剪贴、组深度、蒙版数、density < 1 且 feather > 0 的像素蒙版 / 矢量蒙版数、调整图层数、画出来的曲线数、样式数、位深）还在，并报告原文档与重新打开后的合成之差（Worker 内的 PSD 往返）；这个差 > 1 也算失败（里程碑 356 起），节点的 `mask`、`vector_mask`、`adjustment` 等字段有变化时逐条打印。
- **驱动**：按预算把页面导航到 `?perf`（默认）或 `?perf&budget=16`，从控制台的 `[gpu] page budget N MiB` 确认预算生效。每次导航后等页面报告 `journal.list` 的结果（`actions/document/recovery.ts` 的 `offerRecovery` 打印 `[recovery] N journals offered`，失败时 `[recovery] journal.list failed`，60 s 内没有就失败），N > 0 时再等 Recover Documents 对话框出现（最多 15 s）并只按 Escape 关掉（**从不点 Discard**：Discard 删除对话框里列出的全部日志，其中有别的会话的）；每个用例打开、切回和按 Ctrl+Alt+G 之前再检查一次（`[aria-modal="true"]`）：还是 Recover Documents 就按 Escape，别的对话框开着就停下整轮并写明是哪个对话框；等打开、等金样期间出现对话框时这一次立即失败，不再等满 600 s。应用 id 取项目根的 `acde.config.jsonc`（`ACDEV_WEB` 可覆盖），所以从改了 id 的副本运行也能用；`e2e/runtime-smoke.ts` 同样（开始前等 `[recovery]` 行、只按 Escape）。里程碑 376、378 两次对拍都因为对话框在一次性检查之后才弹出、挡住 Ctrl+Alt+G，丢了每种预算的第一个用例（里程碑 379）。第一轮依次 `acdev choose open` + ⌘O 打开 9 个 PSD（都保持打开，先开的被挤到后台），每个打开后按 Ctrl+Alt+G；第二轮逐个点标签切回去再按一次，这时 16 MiB 下后台文档的页已被淘汰、纹理已压缩，切回要重读。每次从控制台取 `[golden]` 行，并统计这段时间的 `gpu stream` 页数与 `gpu shrink` 淘汰页数，截图存到 `--out`。最后关掉全部文档，页面导航回默认预算。
- **判定**：每次都要有 `[golden]`、比较的像素数等于文档像素数、`maxDiff` ≤ 1、期间没有控制台错误、页面没有重载（改了源文件时 `acdev dev` 会重载页面，查询参数丢失，算失败）。任何一次不满足就退出 1。

结果（2026-11-26，`acdev-next-8651fb4-f7ac8ab`，Bun 1.4.5，Apple M4；36 次 = 9 用例 × 2 预算 × 打开 / 切回）：全部 `maxDiff 1`、`over1 0`。16 MiB 下切回时重读 36–448 页（例如 `blend-modes` 140 页，`large-2048` 448 页），切换时其他文档被淘汰 10–455 页；默认 4 GiB 下切回不重读。截图（16 MiB 切回后的图层样式、蒙版、12 层组等）没有黑块或缺页。

PSD 往返的差异（Worker 内，与 GPU 无关）：`masks` 最大差 64——`mask.properties` 的 density / feather 不写进 PSD（重新打开后为 1 / 0），所以对拍用例里这一项实际上没有被页面检查到；`deep-16bit` 最大差 3——曲线调整图层的任意 LUT 以控制点写出，读回时略有不同。其余用例往返为 0。

里程碑 356 修正了这两处（[native.md](native.md) §6.73）并扩展了用例（上面的 `masks` 与 `adjustment-layers`）。重跑（2026-11-26，`acdev-next-8651fb4-f7ac8ab`，Bun 1.4.5，Apple M4）：9 个用例的 Worker 往返全部 0、节点字段没有变化（旧 Worker 上 `masks` 139、`adjustment-layers` 1 且画出来的曲线变成了控制点、`deep-16bit` 3）；页面 36 次全部 `maxDiff 1`、`over1 0`，16 MiB 下切回时 `masks` 重读 53 页、`adjustment-layers` 60 页。用例里画出来的曲线故意取斜率 ≤ 1：第一版用了相邻项跳 16 级的锯齿表，页面与 Worker 在曲线之前的调整里允许的 ±1 被曲线放大，`adjustment-layers` 出现 2 个差 2 的像素（GPU 与 Worker 都是对同一张合并后的表做整数查表，`ADJ_CURVES` / `curves_channel`，差来自输入）；任何陡的曲线都会这样放大上游的 ±1，所以这不是曲线本身的偏差。

里程碑 364 加了 `blend-if` 用例（1024×768，9 个带 Blend If 的条目：本图层灰色两点都分开、下一图层灰 + 红且正片叠底、本图层绿 + 蓝且颜色减淡 Fill 0.45、隔离组的下一图层蓝、穿透组的本图层灰、色相 / 饱和度调整图层的下一图层灰、剪贴组底层的下一图层灰、被剪贴的滤色层的本图层红、不透明度 0.6 的溶解层的下一图层灰），往返检查的字段加上 `blend_if`。结果（2026-11-30，`acdev-next`（`acdev-next-latest`），Bun 1.4.5，Apple M4，负载 20 以上）：Worker 往返 0、`blend_if` 没有变化；页面上 `blend-if`、`special-eight-fill`、`clipping`、`adjustment-layers` 在默认预算与 16 MiB 下打开 / 切回共 16 次全部 `maxDiff 1`、`over1 0`。其余 6 个用例（`blend-modes`、`groups-nested-12`、`masks`、`layer-styles`、`deep-16bit`、`large-2048`）同一会话里重跑 24 次，也全部 `maxDiff 1`、`over1 0`。

里程碑 383 加了 `artboards` 用例（1400 × 800，四个画板：白 / 黑 / 自定色 / 透明背景，每个画板里一个溢出画板的渐变层（椭圆外清掉）和一个正片叠底 / 滤色 / 叠加 / 差值、不透明度 0.8 的矩形层，下面是带噪声的渐变背景层，最上面一个散图层），检查四种背景的画板在 PSD 往返后都还在，`KEPT` 里加了 `artboard`。用例变成 12 个后，第 12 个文档的标签落进标签栏的 » 菜单，切回时找不到标签（`no tab for …`），关闭也停在 11 个（`tabCount` 只数看得见的标签）：`tabCount` 现在加上 » 按钮标题里的隐藏文档数，`revisitCase` 找不到标签时从 » 菜单里点。结果见 milestones 里程碑 383。

里程碑 384：`--query <参数>` 把参数加到每次导航的查询串后面（例如 `pagedelay=100-1500&prefixverify`，§7.2）；`--early` 在每次打开 / 切回之后、金样之前（页还在加载时）先做一组前缀步骤：选中顶层、拖不透明度、⌘= 放大、⌘− 缩小三次、⌘0 适合窗口，每步拖完 300 ms 就自检，最后一步在拖动的输入序列中间按 Ctrl+Alt+Shift+P（拖到一半时自检）。早期步骤里 `pending` 不算失败（页还在来），`pending: false` 而 `maxDiff` > 0、或逐帧核对有不一致才算。任何一步失败时 3 s 后再查一次，两次的 `box`、`evicted`、`missing`、前缀之差与逐帧核对一起写进失败说明，区分持续的旧像素和一闪而过的竞争。

里程碑 447 加了 `clip-to-adjustment` 用例（1024×768：色相 / 饱和度调整图层做剪贴基底，蒙版一段黑、一段灰，不透明度 0.8，上面剪贴一条画出来的曲线和一个正片叠底的渐变层；再一个反相调整图层做基底，明度模式、不透明度 0.6、蒙版遮掉下部，上面剪贴色调分离），检查剪贴层数。结果（2026-12-06，`acdev-o40`，Apple M4）：Worker 往返 0；页面上 16 个用例（另加语料里的 `adjustment_clipping.psd` 与 `transparency/knockout-none-normal.psd`）在默认预算与 16 MiB 下打开 / 切回共 64 次全部 `maxDiff` ≤ 1、`over1 0`，前缀缓存 192 次核对全部 `maxDiff 0`。`deep-16bit` 没有跑：打开时弹出 PSD Compatibility 对话框（16 位蒙版取整到 8 位），`parity.ts` 遇到对话框就停，这在 main 上也一样。

里程碑 449 让 `parity.ts` 记下并关掉打开时的兼容报告（`fbe636e3`），`deep-16bit` 于是跑到了，4 次都是差 2（9 个像素超过 1）。里程碑 450 查明原因在 Worker 的 8 位出口：16 位文档的调整图层之前先量化到 8 位，GPU 读高字节、Worker 读两平面，不到一个色阶的输入差在 x.5 附近量化到相邻两级，平方根曲线再把一级放大成 2（[native.md](native.md) §6.109）。8 位出口改为按 Float32 计算调整图层以后（2026-12-06，`acdev-o42`，Apple M4），`deep-16bit` 在默认预算与 16 MiB 下打开 / 切回 4 次全部 `maxDiff 1`、`over1 0`，前缀缓存 12 次核对全部 `maxDiff 0`。

里程碑 459 用语料里的 6 个挖空文件（`transparency/knockout-deep-normal`、`knockout-deep-cyanbg`、`knockout-shallow-nested-pt`、`knockout-deep-nested`、`knockout-deep-nobg`、`knockout-isolated-groups`，改名为 `parity-<名字>.psd` 放进 `--cases`）检查 GPU 的挖空。结果（2026-12-07，`acdev-o44`，Apple M4）：默认预算与 16 MiB 下打开 / 切回共 24 次全部 `maxDiff 0`、`over1 0`，前缀 72 次核对全部 `maxDiff 0`（默认预算下 4 个文件用了缓存，`cut` 为 2 或 23–24；另 2 个文件和 16 MiB 下的全部文件检查点不到 `MIN_CUT`，不用缓存）；同一会话里 `adjustment-layers` 与 `deep-16bit` 仍是 `maxDiff 1`。

## 9. 设备丢失

`GpuEngine` 的 `device.lost` 兑现时（驱动重置、切换显卡、`device.destroy()`），`ui/app/gpuDevice.ts` 的 `installGpu` 注册的回调重建显示：

1. 状态栏提示正在重建；`GpuEngine.create(debugFlags().gpu)` 新建适配器、设备和全部管线，带上与启动时相同的调试参数（`?probe` 等，`platform/flags.ts`），失败时隔 0.25 s、1 s、4 s 再试；
2. 成功后沿用旧引擎的预算总额（`memory.total`），把显示工厂换成新引擎的 `DocGpu`，对每个打开的文档调 `DocumentSession.replaceDisplay`（[page.md](page.md) §1.7），与改画布尺寸时的 `#reshape` 是同一条全量重载路径。画布元素不变，新 `DocGpu` 在下一帧 `attach` 时用新设备重新 `configure` 同一个 `webgpu` 上下文；
3. 四次都失败时设 `gpuError`，并以拒绝提示告诉用户先保存再重载编辑器（文档的真值在 Worker，保存不受影响）。

为什么重建 GPU 而不是退回 `CpuDisplay`：一个 canvas 只能有一种上下文，已经拿过 `webgpu` 的视口画布拿不到 `2d`，退回 CPU 得重新挂载视口；CPU 显示也没有笔刷、滤镜、调整的即时预览。设备丢失通常是暂时的，像素的真值在 Worker，重建只是重新取页，实测 1920×1080 一层的文档 33 ms 恢复画面。

测试入口：Ctrl+Alt+Shift+L 调 `simulateDeviceLoss()`（`device.destroy()`）。恢复后 Ctrl+Alt+G（`verifyComposite`）应报 `maxDiff` ≤ 1；在 acdev-main dev 上实测 0，恢复后的新笔画、撤销和第二次丢失同样为 0。
