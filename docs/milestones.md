# 编辑器里程碑记录（历史）

> 这是开发过程的流水账：每个里程碑当时验证了什么、量到的数字、当时还没做什么。**它记录写作时的状态，不随代码更新**；文中“未完成 / 未进上游”等说法以写作时间为准。当前结构见 [architecture.md](architecture.md)，给人看的整体架构见工作区 `docs/architecture/编辑器架构.md`，当前的已知不足见 architecture.md §4。2026-11-23 起的工作见 git 提交说明。各里程碑小节的先后顺序是当时追加的位置，不完全按编号或时间。

## 里程碑记录（M1 起，按写作时间累积）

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

**里程碑 175：按美观度逐个复查组件**：用户反馈双列工具栏不美观，要求每处修改都先考虑美观、并对其他组件同样要求。做法：先在真实状态（多文档、多图层、带调整层、各对话框和浮出面板）下截图，问“信息变多以后它还整齐吗”，再改成通用规则而不是单点修补。

| 组件 | 之前 | 之后 |
|---|---|---|
| 工具栏 | 放不下时变双列（奇数组留空、分隔线断节奏） | 单列：先均匀压缩行高与分隔，再把底部工具组收进“…” |
| 对话框标签列 | 固定 120 px，短标签对话框左侧大片空白；独立滑块固定缩进 126 px；冒号有无不一；数字框与文本框同宽且无单位 | 一套网格：标签列按本对话框最长标签定宽、右对齐带冒号，控件 / 复选框 / 独立滑块统一在第二列；无数字框的滑块在对话框里预留数字框位置，所有滑轨右端对齐；数字框短并带单位；图像大小的约束比例链接用括线连在宽高旁 |
| 只读值 | 画成输入框的样子但不能操作 | 灰色纯文字 |
| 停靠浮出面板 | 固定 280 px，画笔设置被裁、各行参差；信息面板“8-bit”折成两行 | 按内容 280–420 px；面板也用同一套标签列网格；8-bit 与十六进制同一行 |
| 文档标签 | 十多个文档时标题折成三行压到选项栏上 | 单行省略号，最窄 96 px，放不下的收进 » 列表，当前文档始终可见 |
| 图层缩览图 | 16:9 文档在方框里上下是黑条 | 只框图像本身 |

验证：每项在应用里截图前后对比；`tsc` 无错；Worker 测试未改动（330 个）。还没逐个看的：其余约 80 个对话框（共用同一外壳和规则）、菜单栏的子菜单。

**里程碑 174：浮层与工具栏的统一结构**：用户反馈左侧工具栏仍溢出，并要求先自问“SPEC 大部分功能落地后，这个结构还能否承载高信息密度而不别扭”。盘点发现浮层有 8 份实现（下拉、弹出滑块、右键菜单、工具组浮出、停靠浮出、画笔 / 渐变选取器、画布菜单），点外关闭、Esc、贴边各写各的；App 和画布还各自用一串类名判断“有没有浮层开着”；选项栏的 `overflow` 会裁掉其中的下拉。

| 项 | 之前 | 之后 |
|---|---|---|
| 浮层 | 8 处各自绝对定位，挂在触发元素里，会被父级 `overflow` 裁掉；超出窗口不翻转 | 一个 `Popover`（`ui/popover.tsx`）：挂到 `body`、固定定位、按锚点（元素 / 坐标 / 函数）向下 / 左 / 右放，放不下就翻转并夹在窗口内；一个栈统一处理点外关闭和 Esc（只关最上层，嵌套浮层互不误关）；关闭浮层的那次点击不会落到画布上（`dismissedPopover`） |
| 工具栏 | 单列约 773 px，窗口低于约 970 px 时颜色块和快速蒙版掉出窗口；第一版改成双列，用户反馈双列不美观（奇数组留空、分隔线打断节奏、不像 PS） | 保持 PS 的单列：放不下时先整体均匀压缩行高（32→28 px）、再收紧分隔线、最低 26 px；仍放不下才把底部的工具组收进“…”按钮（浮层按原分组列出，当前工具在里面时按钮高亮），颜色块和快速蒙版始终可见；渲染后再核一次，确保不溢出。815 px 窗口：28 px 行高、全部可见；工具栏限高 420–700 px 逐档检查都正好放下 |
| 验证 | — | 工具组浮出贴工具栏外沿；画笔选取器完整显示在工具栏和画布之上；图层右键菜单下方放不下时翻到指针上方并贴右边；混合模式下拉向上展开；历史浮出对齐图标；点画布关闭浮层且不落笔（历史无新步骤） |

**里程碑 173：画布外的蒙版与统一的图层几何**：用户反馈图层本体移出画布再移回已正常，但蒙版仍被裁掉，并追问“为什么修好一处，另一处还是同样的问题”。根因是同一件事写了两套：像素的画布外逻辑（M170）只接进了像素路径，蒙版的平移 / 变换 / 画布大小 / 旋转各自另写一遍、没有画布外；12 个几何操作各自手写“对每个图层做像素 + 蒙版 + 类型特判”，同一个类型判断写了约 7 次。日志里图层蒙版和 Alpha 通道的瓦片差分、恢复里蒙版 / 通道 / 选区的瓦片读取也各复制了一份。

| 项 | 之前 | 之后 |
|---|---|---|
| 画布外算法 | `overflow.cpp` 只认 `Raster` | `plane.hpp`：`RasterPlane` / `MaskPlane` 两个平面类型 + 一套模板算法（`relayout_plane`、`gather_plane`、`scatter_plane`、`transform_plane`、缩放、旋转），像素和蒙版共用 |
| 每图层的几何分派 | 12 个操作各写一遍 | `ops/layer_geometry.cpp`：`shift_*_plane`、`transform_*_plane`、`capture_planes` / `relayout_planes`、`edit_layer_planes`，类型规则只有 `pixels_are_source` 一处 |
| 蒙版移出画布 | 裁掉 | 保留（快照 `mask.outside`、日志 `<id>~mout`、恢复），拖动幽灵层按蒙版（含密度 / 羽化）显示，拖回中途与松手后截图一致 |
| 日志 / 恢复 | 4 段相同的附属栅格差分、2 段蒙版差分、3 段蒙版读取 | 一个 `grid_delta` 模板、一个 `changed_mask_planes` 枚举、一个 `load_mask_tiles`；画布尺寸变化时旧瓦片位置会写清除记录（以前恢复可能读回残留瓦片） |
| 变形 / 内容识别缩放 | 只改画布内像素，推出画布的被裁，变形不带蒙版 | 都在整块内容上做并保留画布外部分；变形带蒙版；内容识别缩放遇到蒙版明确拒绝 |
| 测试 | — | `layer_masks_keep_values_outside_the_canvas`（移出移回、变换、恢复、画布加宽、幽灵层按蒙版）、`warp_carries_the_mask_and_keeps_pixels_past_the_canvas`、`content_aware_scale_keeps_pixels_past_the_canvas_and_refuses_masks`；把蒙版画布外保留改回丢弃，新测试 7 处失败。330 个测试全过 |

**里程碑 172：第二轮界面与交互整改**：用户反馈右侧面板堆叠把组件挤出、顺序不对；图层右键唤不出菜单；调整菜单格式不统一、切换效果时跳动；选项栏利用不足、有的工具没有；蒙版操作与 PS 不一致；移出画布后再拖回时隐藏部分闪烁。先让三个子代理只读审查（选项栏逐工具、蒙版逐项、对话框版式），再逐项在应用里复现、修复、截图复测。

| 项 | 之前 | 之后 |
|---|---|---|
| 拖回画布外部分 | 每次移动都让幽灵显示层失效重载，加载完之前是空的 → 闪烁 | Worker 一次返回缩放到画布大小的隐藏像素（`layer.read` `outside` + `fit`，内核缓存），拖动中只改显示变换；连续 40 步拖动的两张截图都完整（`…-offcanvas-ghost-stream.png`） |
| 右键菜单 | 运行时里右键图层行打不开；画布右键没有菜单 | 图层行按下右键 / Ctrl-点击即打开；画布：移动工具列出指针下的图层（1×1 读回命中测试），有选区时是 PS 的选区菜单，否则是图层 / 编辑命令（`…-canvas-context-menu.png`） |
| 右侧面板 | 打开的面板全部堆在一列，挤出图层面板底部按钮 | 主列：颜色 / 属性 / 图层（PS Essentials 顺序）；历史、导航器、直方图、信息、画笔设置、字符、图层复合放到左侧图标条，点开为浮出面板，点别处收起（`…-dock-strip.png`） |
| 对话框跳动 | 背景层居中，内容高度变化就整体上下跳；图层样式按当前页决定大小 | 对话框贴顶、只向下长、超高时正文滚动；图层样式固定 860×586，切换页面标题位置不变（`…-layer-style-stable.png`）；点效果名同时启用该效果 |
| 调整图层属性 | 每次提交按整个调整 JSON 重新挂载，拖动曲线通道会跳回；色阶 / 阈值直方图为空 | 按图层 id 挂载、随提交同步；直方图显示合成 |
| 预览被遮暗 | 对话框背后整幅画面压暗 45 %，预览颜色失真 | 不再压暗（同 PS） |
| 色阶 | 只有数字框 | 直方图下的黑 / 灰 / 白三角可拖（灰三角改 gamma）、输出渐变条与两个三角（`…-levels-triangles.png`） |
| 选项栏 | 钢笔 / 路径类 7 个工具为空；大量假控件（静态文字、永远禁用的勾选框、禁用的选择并遮住） | 移动：自动选择（图层 / 组、⌘ 切换）+ 对齐 6 / 分布 2；选框：样式（正常 / 固定比例 / 固定大小）；选择类：选择并遮住可用；裁剪：比例预设；吸管：取样大小 / 取样来源；缩放：放大 / 缩小切换、填满屏幕；自由变换：X/Y/W/H/角度可输入；画笔：角度；橡皮：画笔 / 铅笔模式；路径类：建立选区 / 填充 / 描边 / 从选区建立 / 删除；工具图标菜单：复位工具 / 复位所有工具；去掉假控件，栏过长时可横向滚动（`…-options-move.png`） |
| 蒙版 | 选中蒙版时按删除会删掉整个图层；前景色不变灰；点图层名丢失蒙版目标；滤镜不能用于蒙版；没有蒙版属性 | 删除时询问“删除前应用蒙版？”；色板显示灰度、D 为白 / 黑；点当前图层行保持蒙版目标；⌘ 点蒙版缩览图载入选区（Shift 加 / Option 减 / 两者交）、Option 点蒙版看灰度蒙版、右键蒙版菜单；滤镜可作用于蒙版；属性面板“蒙版”页：浓度与羽化（非破坏，合成 / 合并 / 应用 / 显示用缓存的效果蒙版，羽化前边缘外延避免画布边变暗）、选择并遮住、色彩范围、反相、载入 / 应用 / 停用 / 删除（`…-mask-properties.png`、`…-mask-view-feather.png`） |

测试：327 个全过（新增蒙版选区 / 蒙版滤镜 / 灰度视图 / 浓度 50 % / 羽化 / 撤销浓度，`fit` 幽灵读回，智能对象转换）；`tsc` 无错。

未做：所有对话框统一成一套版式（标签列、滑块宽度、单位列、按钮列；目前只修了跳动与预览遮暗）；蒙版与图层的链接 / 取消链接、拖动蒙版到其他图层、矢量蒙版；色阶的分通道与自动 / 选项。

**里程碑 171：面板与交互集中整理**：手动测试反馈“参数显示、调整、交互、面板折叠不及预期”。先让子代理只读审查界面代码找交互缺陷（15 条，带文件行号和复现步骤），再逐条在应用里复现、修复、复测。

| 项 | 之前 | 之后 |
|---|---|---|
| 面板折叠 | 不能折叠，“…”面板菜单点了没反应 | 双击标签栏或点 ⌃ 折叠到标题栏（按浏览器记住），点折叠面板的标签展开；“…”打开面板菜单：图层（新建 / 复制 / 删除 / 编组 / 合并 / 拼合）、历史（前进 / 后退 / 切换 / 新快照），以及折叠 / 关闭 |
| 面板高度 | 固定比例 | 拖面板下边缘调高度（按浏览器记住，`…-panel-resize.png`：属性面板拖到 265 px，图层面板让出空间），双击边缘恢复默认 |
| 数值调整 | 只能拖滑块或输入 | 滑块左侧的标签可以左右拖动改值（Shift ×10、Option ÷10，松手一个历史步骤），同 Photoshop 的“擦洗”标签 |
| 图层面板不透明度 / 填充 | 整条滑块，窄面板里 “%” 被裁掉；拖动时画布不变、松手才更新 | “100% ▾” 小框 + 弹出滑块 + 可擦洗标签；拖动中画布、行标签实时变化（amend 提交，整次拖动一个历史步骤） |
| 属性面板 | W/H/X/Y 只读 | 可折叠的“变换”分组，W/H（可链接比例）、X/Y 可输入，一次移动或一次自由变换 |
| 数字框 | 回车提交后失焦又提交一次：输入 X 100 实际移动两次 | 只提交一次，值不变不提交，Esc 还原 |
| 图层行拖动 | 只在松手时比较竖直 4 px，靠近行边界的点击会变成“Layer Order”；右键也能拖；拖到列表外落到最底 | 任意方向移动 5 px 才开始拖、只认左键、列表外松手取消、拖到智能滤镜行放在其智能对象下 |
| 双击图层行 | 点眼睛 / 三角 / 蒙版也会改名，改名不变也记一步 | 双击名字改名、其余位置打开混合选项（像素图层），眼睛等不响应；名字没变不提交 |
| 对话框里的回车 / Esc | 在数值框里按回车被框吞掉，要按两次；Esc 取消不了对话框 | 回车先提交框里的值再按“确定”（实测高斯模糊输入 12 回车一次即按 12 应用）；Esc 先还原正在编辑的值，再按一次取消 |
| 菜单打开时点画布 | 关菜单的同时画了一笔 | 只关菜单（实测画笔工具下无历史步骤） |
| 面板按钮 | 在 pointerup 触发：从别处拖过来松手在“删除”上会删图层；历史面板吞掉 pointerup 让拖动卡住 | 改为 click（按下和松开在同一按钮上才触发） |
| ⌥ 快捷键 | ⌥⌘G、⌥⇧⌘B、⌥⇧⌘L、⌥⇧⌘W 无效，⌥⌘R 没有 | 按物理键判断；⌥⌘R 打开选择并遮住 |
| 子菜单 | 斜着移向子菜单时经过别的项就关掉 | 已有子菜单时切换延迟 250 ms，回到原项取消 |
| Esc 与弹出层 | 只能关菜单栏菜单；有弹出层时 Esc 会先取消裁剪 / 变换 | 右键菜单、下拉框、弹出滑块都能 Esc 关闭；有弹出层时 Esc 只关弹出层 |
| 按住方向键 / [ ] | 只响应一次 | 连续响应 |
| 转换为智能对象 | 只有像素图层可用 | 文字、形状、填充图层也可（以当前像素为内容），画布外的隐藏像素一起放进智能对象 |
| 形状选项栏的数字 | 超出范围的输入被静默忽略 | 夹到范围内并显示实际值 |

截图：`docs/measurements/2026-11-24_panel-fold-and-menu.png`、`…-layers-pop-slider.png`、`…-layers-opacity-live.png`、`…-properties-transform.png`。测试：`smart_convert_keeps_hidden_pixels_and_takes_shapes`，326 个全过；`tsc` 无错。

未做：多选图层一起拖动排序；整列折叠为图标；数值框的擦洗（目前只有滑块标签）；属性面板按 W/H 缩放后边缘有 1 px 双三次外溢（W 300 显示 301）。

**里程碑 170：画布外像素与拖动预览**（protocol §5.3.2）：手动测试发现两处与 Photoshop 不符。一是图层移出画布就被裁掉：现在像素图层把画布外的像素存成稀疏的“隐藏像素”栅格（自带文档坐标框，新文件 `document/overflow.cpp`），移动、自由变换（仿射和透视都以整块内容为源）、画布大小、裁剪（选项栏 “Delete Cropped Pixels” 不勾选时保留）、新增的 Image ▸ Reveal All、图像大小、旋转 / 翻转画布都带着它，日志里存为 `<id>~out` 瓦片、恢复读回，PSD 导出写整块内容（坐标可以为负或超出画布）、导入保留画布外 32768 px 以内。Properties 的 W/H/X/Y、自由变换框、移动吸附用整块范围（快照新字段 `content_bounds`）。拖动时隐藏的部分也实时显示：`layer.read` 新通道 `outside` 按当前拖动偏移返回移进画布的那部分，页面在拖动期间加一个临时显示层。二是拖动带图层样式的图层时，效果（投影、图案叠加等）留在原地、松手才跟上：移动和自由变换的预览现在把该图层的效果通道一起平移（`carriedIds`）。

| 检查 | 结果 |
|---|---|
| 测试 | `layers_keep_pixels_outside_the_canvas`：整块移出再移回逐字节相同；移出一半再移回相同；撤销；恢复后 `content_bounds` 不变；画布加宽后隐藏像素出现；`delete_cropped: false` 保留、默认删除；旋转 180° 后隐藏框位置正确再移回；放大 4 倍（大部分到画布外）再缩小 1/4 回到原处；`outside` 通道按偏移返回原像素；Reveal All 的画布尺寸。`psd_keeps_layer_pixels_outside_the_canvas`：移出后导出 PSD、再打开、移回，像素相同；原来的 PSD 导入测试改为“画布外不再裁掉”。325 个测试全过 |
| 界面：移出画布（`docs/measurements/2026-11-24_offcanvas-moved-out.png`） | 黑色矩形拖到画布右侧外：画布上看不到，Properties 显示 W 545、X 2149 |
| 界面：拖回（`…-offcanvas-drag-back.png`） | 拖动中（未松手）矩形已经完整显示在新位置，Properties 仍是拖动前的 X 2149；松手后 X 876、整块回来 |
| 界面：Reveal All、变换框（`…-offcanvas-reveal-all.png`、`…-offcanvas-transform-box.png`） | 矩形一半在画布外时 Reveal All：画布 1920 → 2148，背景图层新部分为白色；撤销后 ⌘T 的变换框中心 X 1875.5 = 1603 + 545/2，框伸出画布 |
| 界面：拖动带效果的图层（`…-move-drag-effects.png`） | 修复前拖动中黑色像素走了、图案叠加和投影留在原处；修复后拖动中图案叠加、投影与图层一起移动；形状图层、智能对象、组、文字图层在 55 % 和 440 %、连续移动时都实时显示 |

未做：图层蒙版的画布外部分、带选区移动的像素、合并 / 转换为智能对象时的隐藏像素；拖动预览里隐藏部分不带图层效果（松手后由 Worker 重新计算）。

**里程碑 169：图案叠加**：Layer ▸ Layer Style ▸ Pattern Overlay…（protocol §5.12），排在渐变叠加之后，同 Photoshop 的列表顺序。Worker：`PatternOverlay` 样式、新效果栅格 `pattern_overlay`（与图案填充图层共用 `render_pattern` 的平铺 + 双线性缩放），alpha 为图案 alpha × 图层 alpha × 蒙版；`layer.style.set` 现在接收二进制（图案像素），没有像素时沿用图层原有的同一图案；日志里图案存为 `<id>~spat` 瓦片，恢复时读回。页面：效果通道表加 `pattern_overlay`，显示程序把它画在图层之后、光泽之前；回执里的效果通道改用同一张通道表判断（原来是手写的一串比较，新通道会被漏掉），`activeStyle` 原来也是手写的效果列表——第一次截图里图案没出现就是因为这两处；现在 `activeStyle` / `hasEffects` 遍历样式里的全部效果，`StylePage` 由 `LayerStyleSpec` 的键得出。

| 检查 | 结果 |
|---|---|
| 测试 | `pattern_overlay_style_tiles_reuses_and_survives_recovery`（16×8，4×1 图案）：没有像素、像素字节数不对都被拒绝；效果通道逐像素等于图案、形状外 alpha 0、半透明图案 alpha 128 保留；合成里取样是绿；只改不透明度时沿用原图案（通道不变）；换 `pattern_id` 而不带像素被拒绝；恢复后通道逐字节相同。顺带修掉一个回归：已有样式写出的 `pattern_overlay.w = 0` 让恢复失败（`recovery_keeps_groups_adjustment_layers_and_styles`），尺寸改为允许 0。323 个测试全过 |
| 界面（`docs/measurements/2026-11-24_pattern-overlay-dialog.png`、`…-bricks-recovered.png`、`…-diagonal.png`、`…-flattened.png`） | 对话框：混合模式、不透明度、四个图案、缩放；黑色矩形上砖块 200 %：砖块约 64×32 文档像素，只在矩形内；页面重载后“恢复”，砖块还在（图案从日志读回）；改成斜线 50 % 正常：黑 / 灰相间斜纹，历史一步 “Layer Style”；拼合图像（Worker 合成）后画面与预览相同；页面的“有没有效果”改为遍历样式里的全部效果后，新文档上投影 + 圆点图案（`…-dots-shadow.png`）两者都显示 |

未做：“与图层链接”“贴紧原点”、图案预设管理；同时开颜色 / 渐变叠加时的上下顺序与 PS 相反；PSD 不读写图案叠加。

**里程碑 168：镜头模糊**：Filter ▸ Blur ▸ Lens Blur…，新滤镜 `lens_blur`（protocol §5.11）、新文件 `operators/filter_lens.cpp`；按半径预先算好每行的光圈跨度，用每行前缀和求平均，耗时与半径成正比；景深图可取图层透明度或图层蒙版（蒙版在 `filter.apply` 里读出来交给滤镜）。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_lens_blur_iris_depth_and_specular`（48² 黑底单个白点）：半径 0 不变；圆形光圈（弯度 100）上下左右对称、半径外为 0；六边形光圈点亮的像素比圆形少；镜面高光（亮度 100、阈值 200）让中心亮度 3 倍以上；透明度景深、焦距 255 时不透明点不被模糊。322 个测试全过 |
| 性能（2048×1536，10 线程；对照 Twirl 15.7 ms） | 半径 15：37.7 ms；半径 100：252.7 ms |
| 界面（`docs/measurements/2026-11-24_lens-blur-dialog.png`、`…-dots-before.png`、`…-bokeh.png`） | 对话框分组同 Photoshop；黑底上画 5 个白点，半径 25、六边形、亮度 100：每个点变成边缘是六边形的光斑、中心更亮；云彩上半径 45 是很强的模糊，亮处在阈值 205 以上时整片泛白；一步 “Lens Blur”，1920×1080 Worker 59 ms |

未做：在预览上点按设置焦点、杂色分布选项、预览的“更快 / 更加准确”。

**里程碑 167：滤镜库的效果图层**：Photoshop 的滤镜库可以叠加多个效果：设置下方是效果图层列表，每层有自己的效果、设置和眼睛，“新建效果图层”复制当前层，“删除效果图层”删掉它，点左侧效果改的是选中的那一层，从下往上依次应用。页面新加 `previewWorkerFilters` / `finishWorkerFilters`：可见的各层变成同一个事务里的多个 `filter.apply`（智能对象上每个都成为一个智能滤镜），历史只有一步。对话框原有的粘滞设置槽位不变（新槽位排在后面），旧的智能滤镜 / 上次滤镜记录打开时用记住的效果作为唯一一层。

| 检查 | 结果 |
|---|---|
| 界面（`docs/measurements/2026-11-24_gallery-effect-layers.png`、`…-effect-layer-hidden.png`） | 云彩上 Cutout 上叠 Glowing Edges：预览是木刻色块的发光轮廓、历史显示 “Filter Gallery”；关掉 Cutout 的眼睛后只剩云彩上的照亮边缘；只有一层可见时确定，历史是 “Glowing Edges”；两层都可见确定后当前步骤 “Filter Gallery”，撤销一次回到 “Clouds” |
| 类型检查 | `tsc` 通过；没有 Worker 改动 |

未做：效果缩略图；上次滤镜（⌃⌘F）只重做最上面那一层；拖动重排效果图层。

**里程碑 166：绘画涂抹的画笔类型**：Paint Daubs 的“画笔类型”下拉（简单、未处理浅色、未处理深色、宽锐化、宽模糊、火花），Worker 参数 `brush_type`。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_paint_daubs_brush_types`（40² 平灰，锐化 20）：简单 / 宽锐化 / 宽模糊不改变平灰；浅色只变亮（最小 128、最大 > 135）；深色只变暗；火花有 > 200 的亮点、其余保持 128。321 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-paint-daubs-sparkle.png`） | 云彩上锐化 40、“Sparkle”：画面上散布亮点；确定后一步 “Paint Daubs” |

**里程碑 165：纹理化的纹理类型**：Texturizer 多一个“纹理”下拉（砖形、粗麻布、画布、砂岩；默认画布，与 Photoshop 相同），程序化生成，Worker 参数 `texture`。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_texturizer_textures_differ`（48² 平灰，凸现 50）：四种纹理都改变图像且两两不同（第一版还检查了砖块的周期性，但砖面带随机颗粒，这个预期不成立，删掉）。320 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-texturizer-brick.png`、`…-sandstone.png`） | 云彩上凸现 50：砖形是错缝的砖墙凹凸；砂岩是颗粒状的石面；确定后一步 “Texturizer” |

**里程碑 164：光照方向与喷色方向**：浅浮雕、塑料效果的“光照”（下、左下、左、左上、上、右上、右、右下；默认分别是下、上，与 Photoshop 相同）和喷色描边的描边方向接成滤镜库的下拉菜单。浅浮雕的默认光照从原来的左上改成 Photoshop 的“下”，原测试改为显式指定左上。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_light_and_spray_directions`（40²）：浅浮雕在竖直分界上光照“下”时为半混合（只看纵向梯度）、光照“左”时偏离 30 以上；横条纹上喷色描边（半径 0）水平方向保持条纹、垂直方向把相邻条纹混在一起。319 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-bas-relief-bottom.png`、`…-left.png`） | 云彩上浅浮雕从“下”换到“左”，浮雕的明暗走向从横向变成竖向；确定后一步 “Bas Relief” |
| 格式 | prettier 会顺带折行 `ops.ts`、`filterArgs.ts` 里原有的长行；这两个文件还原后只手工改了三处 |

**里程碑 163：滤镜库的下拉选项**：效果参数行可以是下拉菜单（`options`，值存成序号）；绘图笔的描边方向（右对角线 / 水平 / 左对角线 / 垂直）、半调图案的图案类型（网点 / 圆形 / 直线）接上 Worker 的 `direction`、`pattern`。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_graphic_pen_direction_and_halftone_pattern`（60² 平灰）：水平描边沿行方向的变化次数不到沿列方向的一半、垂直描边反之；直线半调每行内无变化、行间有变化；圆形半调到中心距离相同的两点值相同。318 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-graphic-pen-horizontal.png`、`…-halftone-line.png`） | 云彩上绘图笔选 “Horizontal” 后是水平的钢笔线；半调图案选 “Line” 是横向线网；确定后一步 “Halftone Pattern” |
| 格式 | 第一次用默认参数跑 prettier 把整个文件改成双引号加分号；改用项目的写法（`--single-quote --no-semi --print-width 160`）后差异只剩改动处 |

**里程碑 162：霓虹灯光的发光颜色、滑块端点不压标签**：滤镜库选中 Neon Glow 时多一行 “Glow Color”（与图层样式相同的色块 + 十六进制输入，默认 #2574ff，记在对话框的粘滞设置里），发给 Worker 的 `color`；所有滑块左右各留 7 px，值为 0 / 最大时 12 px 的滑块不再盖住左边的标签（对焦区域的 “Noise Level:” 就是这样被压住的；标签也改成 Photoshop 的写法）。

| 检查 | 结果 |
|---|---|
| 界面（`docs/measurements/2026-11-24_gallery-neon-glow-color.png`、`…-slider-thumb-inset.png`） | 云彩上霓虹灯光，颜色输入 ff3300 后预览变成橙红色辉光，确定后一步 “Neon Glow”；对焦区域对话框里 0 位置的滑块与 “Noise Level:” 之间有空隙 |
| 滑块映射 | 改边距后点轨道右端（内缩 1 px）得 99、左端得 0 |
| 类型检查 | `tsc` 通过 |

**里程碑 161：滤镜库补全 47 种**：Colored Pencil、Fresco、Rough Pastels、Smudge Stick、Underpainting、Texturizer（protocol §5.11），各组与 Photoshop 的列表一致（艺术效果 15、画笔描边 8、扭曲 3、素描 14、纹理 6、风格化 1）；需要纹理文件的地方用同一个程序化画布纹理。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_pencil_fresco_pastels_smudge_underpainting_texturizer`（50²）：彩色铅笔的像素不是原色就是纸色、暗侧笔触比亮侧多 200 个以上；壁画在平灰图上是单一值；粗糙蜡笔、涂抹棒、底纹效果、纹理化在中性参数下平灰图不变，纹理化与底纹效果打开凸现后出现 10 种以上值（第一版画布纹理周期 4 px，`sin` 只取到 0 / ±1，值太少，改成 6 px 加纤维噪声）。317 个测试全过 |
| 列表溢出（`docs/measurements/2026-11-24_gallery-list-scrolls.png`） | 47 项后左侧列表把对话框撑出窗口（顶部 −164 px，标题与“确定”看不见），测试脚本点到了别的项；列表改成限高（≤ 420 px）自身滚动后对话框在 158–658 px 内 |
| 界面（`docs/measurements/2026-11-24_gallery-colored-pencil.png` 等六张） | 云彩上：彩色铅笔是纸上的斜向铅笔笔触；壁画是对比强的分色色块；粗糙蜡笔是斜向笔触加画布凹凸；纹理化是画布凸纹；提交 “Texturizer” 1920×1080 Worker 32–34 ms |

未做：纹理下拉菜单（砖形、粗麻布、砂岩、载入纹理）、光照方向与反相；效果图层叠加与缩略图。

**里程碑 160：滤镜库 ▸ 素描与画笔描边补齐**：Conte Crayon、Angled Strokes、Sprayed Strokes、Sumi-e（protocol §5.11）；素描（14）和画笔描边（8）两组与 Photoshop 的列表一致，下拉菜单（炭精笔纹理、喷色描边方向）固定为默认值。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_conte_angled_sprayed_sumi_e`（50²，前景红、背景蓝）：炭精笔的像素都在前景—背景连线上、暗侧偏前景、亮侧偏背景；成角的线条（锐度 0）、喷色描边、烟灰墨（压力 0、对比 0）在平灰图上不变；喷色描边让分界右侧出现 3 个以上暗像素；烟灰墨对比 40 把暗侧压到 < 10。316 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-conte-crayon.png`、`…-angled-strokes.png`、`…-sprayed-strokes.png`、`…-sumi-e.png`） | 云彩上：炭精笔是带画布纹理的纸面色调；成角的线条是斜向笔触；喷色描边是颗粒状喷点；烟灰墨是柔和而对比加强的墨色；确定后一步 “Sumi-e”，1920×1080 Worker 25.6 ms |

**里程碑 159：滤镜库 ▸ 素描补齐到 13 种**：Graphic Pen、Halftone Pattern、Plaster、Water Paper（protocol §5.11）；素描组只差 Conte Crayon。上色的素描效果列表提到模块常量 `SKETCH_COLORED`。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_sketch_graphic_pen_halftone_plaster_water_paper`（50²，前景红、背景蓝）：绘图笔只有纯前景 / 纯背景两种像素，暗侧前景占绝大多数、亮侧很少；半调图案在纯白上没有前景、纯黑上前景过半；塑料效果的像素都在前景—背景连线上；水彩画纸亮度 50 时平灰图不变（±1）。315 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-graphic-pen.png`、`…-halftone-pattern.png`、`…-plaster.png`、`…-water-paper.png`） | 云彩上：绘图笔是斜向的钢笔线；半调图案是网点；水彩画纸是带纤维的柔化；塑料效果在默认平衡 20 下大部分是平的中间色，只在暗处边缘有浮雕（云彩大多高于阈值）；确定后一步 “Water Paper”，1920×1080 Worker 28.1 ms |

未做：Conte Crayon；绘图笔方向、半调图案的圆形 / 直线类型、塑料效果光照方向这些下拉菜单。

**里程碑 158：滤镜库 ▸ 艺术效果再补四种**：Neon Glow、Paint Daubs、Palette Knife、Sponge（protocol §5.11）。霓虹灯光的颜色是参数 `color`，默认 Photoshop 那样的蓝；第一版用前景色（默认黑），在黑底上看不见光，所以改成独立参数，对话框里还没有拾色器。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_artistic_paint_daubs_palette_knife_sponge_neon_glow`（50²）：绘画涂抹在平灰图上不变、在分界暗侧过冲到 < 50；调色刀在渐变上最多 12 级；海绵定义 0 时平灰图不变、定义 25 时有 50 个以上凹点；霓虹灯光平坦处是 0.35 · Y、分界处红光比远处高 50 以上且 G = B。314 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-neon-glow.png`、`…-paint-daubs.png`、`…-palette-knife.png`、`…-sponge.png`） | 云彩上：霓虹灯光是暗底上的蓝色辉光；调色刀是平涂的色块；海绵是满布的暗色孔洞；确定后一步 “Sponge”，1920×1080 Worker 34.0 ms |

未做：彩色铅笔、壁画、粗糙蜡笔、涂抹棒、底纹效果；霓虹灯光拾色器；绘画涂抹的画笔类型。

**里程碑 157：滤镜库 ▸ 素描再补四种**：Bas Relief、Chalk & Charcoal、Charcoal、Chrome（protocol §5.11），排在素描组前面（字母顺序）。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_sketch_charcoal_chalk_bas_relief_chrome`（50²，前景红、背景蓝）：炭笔暗侧正好前景色、亮侧正好背景色；粉笔和炭笔在 128 灰上是前景与背景的半混合，暗侧偏前景、亮侧偏背景；浅浮雕平坦处是半混合、分界处偏离 30 以上；铬黄是灰色、平灰图上处处相同。313 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-bas-relief.png`、`…-chalk-charcoal.png`、`…-charcoal.png`、`…-chrome.png`） | 云彩上：浅浮雕是灰色浮雕；粉笔和炭笔是暗处黑色斜线、亮处浅色斜线、中间灰；炭笔是黑色斜向笔触；铬黄是平滑的金属色带；提交 “Chrome” 1920×1080 Worker 21.7 ms |

未做：浅浮雕的光照方向菜单；绘图笔、半调图案、塑料效果、水彩画纸、粉笔（Conte Crayon）。

**里程碑 156：滤镜库 ▸ 纹理补四种**：Craquelure、Mosaic Tiles、Patchwork、Stained Glass（protocol §5.11），按字母顺序排进纹理组；染色玻璃的铅条用前景色。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_texture_stained_glass_craquelure_tiles_patchwork`（60²）：平灰图上染色玻璃（光照 0）只有铅条 0 与原值 128 两种值、铅条像素占比在合理范围，光照 10 时有 100 个以上像素变亮；龟裂缝深度 0 时不变、深度 10 时出现 50 个以上暗缝像素；马赛克拼贴的灰缝值符合公式；拼缀图同一方块内部相同。312 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-craquelure.png`、`…-mosaic-tiles.png`、`…-patchwork.png`、`…-stained-glass.png`） | 云彩上：龟裂缝是网状暗缝、缝间有起伏；马赛克拼贴是浅色灰缝隔开的方砖；拼缀图是带斜面明暗的小方块；染色玻璃第一版铅条太宽（10 px 的格子里约六成是黑），把格子放大 1.6 倍、铅条带宽减半后是细黑线隔开的平涂色块。提交 “Stained Glass” 1920×1080 Worker 35.9 ms |

未做：纹理化（Texturizer）；拼缀图与马赛克拼贴的随机高低。

**里程碑 155：滤镜库 ▸ 画笔描边补四种**：Accented Edges、Crosshatch、Dark Strokes、Spatter（protocol §5.11），按字母顺序排进画笔描边组。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_brush_strokes_accented_dark_spatter_crosshatch`（50²，左 60 右 190）：强化边缘亮度 50 比亮度 0 在分界处亮 60 以上、平坦处不变（±2）；深色线条把暗侧压到 < 20、亮侧提到 > 230；喷溅半径 0 时平灰图不变、半径 6 时分界右侧一列出现 3 个以上暗像素且远处不变；阴影线锐度 0 时平灰图不变、锐度 20 时一行出现 4 种以上值。311 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-accented-edges.png`、`…-dark-strokes.png`、`…-spatter.png`、`…-crosshatch.png`） | 马赛克云彩上：强化的边缘把方块边描亮；深色线条暗处更暗、亮处更亮；喷溅是颗粒状的散点；阴影线第一版只有 ↘ 一个方向的线，补上 ↗ 方向后是交叉的细线；提交 “Crosshatch” 1920×1080 Worker 29.5 ms |

未做：成角的线条、喷色描边、烟灰墨。

**里程碑 154：滤镜库 ▸ 艺术效果补四种**：Dry Brush、Film Grain、Plastic Wrap、Watercolor（protocol §5.11），按 Photoshop 的字母顺序排进艺术效果组；干画笔、水彩与木刻共用表面模糊预处理。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_artistic_film_grain_dry_brush_plastic_wrap_watercolor`（50²，左右两块各带纵向渐变）：胶片颗粒 0 时输出与输入逐字节相同、颗粒 20 时一行出现 5 种以上值；干画笔（细节 0）红通道最多 4 级；塑料包装在分界处变亮 20 以上、平坦处不变（±2）；水彩在分界处变暗 20 以上。310 个测试全过。第一版测试用 48² 图时塑料包装的平坦处也被提亮：99 % 分位数每 16 像素取样，在 48 宽的图上只取到 x = 0 / 16 / 32、全落在平坦处，比例尺落到下限 0.02；图宽改成 50 后取样覆盖分界，真实图片不会这样对齐 |
| 界面（`docs/measurements/2026-11-24_gallery-dry-brush.png`、`…-film-grain.png`、`…-plastic-wrap.png`、`…-watercolor.png`） | 马赛克云彩上：干画笔是平滑后的分色色带；塑料包装沿明暗变化出现高光波纹；水彩是柔和的色块、色调变化处有暗边；确定后一步 “Watercolor”，1920×1080 提交 Worker 112.5 ms（表面模糊占大头） |

未做：其余艺术效果（彩色铅笔、壁画、霓虹灯光、绘画涂抹、调色刀、粗糙蜡笔、涂抹棒、海绵、底纹效果）。

**里程碑 153：滤镜库 ▸ 素描补四种**：Note Paper、Reticulation、Stamp、Torn Edges（protocol §5.11），和 Photoshop 一样用当前前景色 / 背景色上色；素描组按 Photoshop 的字母顺序排。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_sketch_uses_foreground_and_background`（48²，左暗右亮，前景红 (200,0,0)、背景蓝 (0,0,200)）：图章、撕边在远离分界处正好是前景 / 背景色；图章、撕边、网状的每个像素都落在前景—背景连线上（G = 0、R + B = 200 ± 2）；网状密度 0 时平灰图输出处处相同；便条纸两侧是纯前景 / 背景、分界附近有浮雕明暗。309 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-stamp.png`、`…-torn-edges.png`、`…-reticulation.png`、`…-note-paper.png`） | 云彩上（前景黑、背景白）：图章是黑白块面；撕边是带毛刺的边；网状是暗处密、亮处疏的颗粒；便条纸是白纸上的黑块、分界有浮雕阴影和纸纹；确定后一步 “Note Paper”，1920×1080 提交 Worker 31.4 ms |

**里程碑 152：像素网格**：View ▸ Pixel Grid，缩放 ≥ 500 % 时在叠加层画逐像素网格（与 Grid 同一个 2D 画布，同一套坐标换算），只遍历可见范围。

| 检查 | 结果 |
|---|---|
| 界面（`docs/measurements/2026-11-24_pixel-grid-on.png`、`…-off.png`） | 云彩放大到 880 %：开时画面上是边长约 17.6 设备像素（8.8 × dpr 2）的细网格，关掉后消失；55 %（低于 500 %）时不画 |
| 类型检查 | `tsc` 通过；没有 Worker 改动 |

**里程碑 151：几个常用快捷命令**：Edit ▸ Toggle Last State（⌥⌘Z）、File ▸ Revert（F12）/ Close All（⌥⌘W）、Select ▸ All Layers（⌥⌘A）/ Similar Layers、Layer ▸ Hide Layers（⌘,）。只有页面改动；带 ⌥ 的快捷键按 `e.code` 判断（macOS 上 ⌥ 会改 `e.key`）。

| 检查 | 结果 |
|---|---|
| 界面（`docs/measurements/2026-11-24_select-all-layers.png`） | 云彩 + 两个新图层：⌥⌘A 选中 Layer 1、Layer 2，Background 不选；⌘, 得到历史 “Hide Layers”；⌥⌘Z 第一次当前步骤回到 “New Layer”、第二次回到 “Hide Layers”；File ▸ Revert 后只剩 Background；⌥⌘W 后没有文档 |
| F12 | 测试工具发不出 F12；在页面里派发 F12 keydown 后同样回到只有 Background |
| 类型检查 | `tsc` 通过；没有 Worker 改动 |

**里程碑 150：选择性粘贴**：Edit ▸ Paste Special ▸ Paste in Place / Paste Into / Paste Outside，`pixels.paste` 加 `mask`（protocol §5）。

| 检查 | 结果 |
|---|---|
| 测试 | `test_transform_selection.cpp` 的粘贴测试加了：没有选区时贴入 → INVALID_ARGUMENT；有选区时贴入后新图层带蒙版、快照里选区为 null；外部粘贴同样带蒙版。308 个测试全过 |
| 界面（`docs/measurements/2026-11-24_paste-into.png`） | 云彩上框选一块 ⌘C、取消选区，另框一个较小的方形后 ⌥⇧⌘V：新 “Layer 1” 带黑底白方块的蒙版，贴进来的云彩只在方形里可见、图层外接矩形 546×491 居中在方形上，蚂蚁线消失；历史 “Paste Into” |

未做：⌘V 贴到视图中心（仍是原位）；贴入后蒙版与图层的链接状态没有单独显示。

**里程碑 149：颜色查找**：Image ▸ Adjustments ▸ Color Lookup…，载入 `.cube` 3D LUT（页面 `core/cube.ts` 解析），Worker 滤镜 `color_lookup` 三线性插值（protocol §5.11）。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_color_lookup_interpolates_the_table`：2³ 与 17³ 的恒等表输出与输入相差 ≤ 1；9³ 反相表得到 255 − v（≤ 1），alpha 不变；定义域 0–2 时输入先减半。308 个测试全过 |
| 界面（`docs/measurements/2026-11-24_color-lookup.png`） | 用生成的 9³ “Warm Test” 表（红 ×1.08 + 0.04、蓝 ×0.8、S 曲线），把页面的 `showOpenFilePicker` 换成返回该文件的桩后点“Load 3D LUT…”：灰色云彩变成暖褐色、对比加强，对话框显示 “Warm Test · 9×9×9”；确定后一步 “Color Lookup” |
| 性能 | 1920×1080 提交时 Worker 19.5 ms（请求体 13.9 KB） |

未做：内置 LUT 列表、调整图层形式、Abstract / Device Link；33³ 以上的表以 JSON 数字发送（约 1 MB），没有改走二进制。

**里程碑 148：向下盖印**：只选一层时 ⌥⌘E 把它的副本合并到下一层、自己保留（Photoshop 的 Stamp Down），`layer.merge_down` 加 `keep`；补上里程碑 142 留下的一项。

| 检查 | 结果 |
|---|---|
| 测试 | `groups_stamp_down_keeps_the_upper_layer`：红层上放正片叠底的半透明蓝层，向下盖印后层数不变、蓝层像素不变、红层像素等于盖印前两层的合成。307 个测试全过 |
| 界面（`docs/measurements/2026-11-24_stamp-down.png`） | 云彩 → ⌘J → ⌘I → ⌥⌘E：历史 “Stamp Down”，两层缩略图都是反相的云彩；只显示 Background 时画面与只显示副本时相同 |

**里程碑 147：对焦区域**：Select ▸ Focus Area…，新操作 `selection.focus_area`（protocol §5），计算在 `operators/focus_area.cpp`。

| 检查 | 结果 |
|---|---|
| 测试 | `focus_area_selects_the_sharp_half`（160×80，左半 2 px 棋盘格、右半平滑渐变）：自动阈值下左半 > 200、右半 < 40，不柔化时正好 255 / 0；对焦范围 0 时右半为 0。306 个测试全过（选区操作数 16 → 17、总操作数 98 → 99） |
| 界面（`docs/measurements/2026-11-24_focus-area-dialog.png`、`…-quickmask.png`） | 云彩 + 杂色，左半用矩形选区高斯模糊 8 px 后打开对焦区域（自动）：快速蒙版里左半全红（未选）、右半清晰处被选中，分界落在模糊边上（上下端各有一小块跨过分界）；历史 “Focus Area” 一步 |
| 性能 | 1920×1080 提交时 Worker 28.6 ms（dev 日志 `edit.commit`） |

未做：视图模式、加减画笔、输出到图层蒙版 / 新图层、杂色级别的自动估计；对话框里“Image Noise Level:”标签离滑块太近。

**里程碑 146：滤镜库 ▸ 扭曲**：Diffuse Glow、Glass、Ocean Ripple（protocol §5.11），排在 Brush Strokes 与 Sketch 之间（与 Photoshop 相同）；扩散亮光用当前背景色。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_glass_ocean_ripple_diffuse_glow`（64²，左半竖条纹、右半上下两块平色）：扭曲量 0 / 波纹幅度 0 / 亮光 0 时输出与输入逐字节相同；玻璃、海洋波纹让条纹区 200 个以上像素改变且仍在原值范围内，离条纹 16 px 外的平色块不变；扩散亮光让暗像素不变、亮像素推向白。305 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-glass.png`、`…-ocean-ripple.png`、`…-diffuse-glow.png`） | 马赛克云彩上：玻璃把方块边缘变成磨砂的波浪边；海洋波纹是水面状的网纹；扩散亮光让亮处泛白并带颗粒、暗处不变；一步 “Diffuse Glow” |
| 性能（2048×1536，10 线程；对照 Twirl 15.3 ms） | Glass 20.6 ms、Ocean Ripple 26.0 ms、Diffuse Glow 7.5 ms |

未做：玻璃的块状 / 画布 / 小镜头纹理与反相、载入纹理；扩散亮光的颗粒形状与 Photoshop 逐像素一致。

**里程碑 145：特殊模糊**：Filter ▸ Blur ▸ Smart Blur…（protocol §5.11），与表面模糊共用滑动直方图；顺带把表面模糊的逐级权重换成查表。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_smart_blur_smooths_inside_and_keeps_edges`（32²，40 / 200 两级台阶加 ±10 的噪声）：三档品质下两侧的起伏都变小，台阶两侧像素仍 < 60 / > 180；仅限边缘只在第 15、16 列是 255、其余 0；叠加边缘在边上是 255、别处与正常模式相同。304 个测试全过 |
| 界面（`docs/measurements/2026-11-24_smart-blur-before.png`、`…-normal.png`、`…-edge-only.png`） | 白底黑矩形加杂色后，正常模式的预览两侧噪点都抹平、矩形边缘仍锐利；仅限边缘得到黑底上的白色矩形边框，噪点没有被当成边；一步 “Smart Blur” |
| 性能（2048×1536，半径 10、阈值 25，10 线程；对照 Twirl 15.2 ms） | 特殊模糊 高 88.5 ms、低 63.0 ms。第一版让共用路径里的表面模糊从 147 ms 变成 155–167 ms（内层每级多一次判断和除法）；改成滤镜开始时算好一张 256 项权重表后表面模糊 129–136 ms，比改动前还快 |

未做：Photoshop 的品质对结果的具体影响（这里是隔行取样）。

**里程碑 144：像素化补齐**：Filter ▸ Pixelate 按 Photoshop 的顺序补上 Facet、Fragment、Mezzotint…（protocol §5.11），新文件 `filter_pixelate.cpp`。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_facet_fragment_mezzotint`（32²）：碎片把单个白点变成 (±4, ±4) 四个 64 的点、原位置为 0；彩块化后黑白分界一行逐像素不变；十种铜版雕刻在 128 灰上只有 0 / 255、白点占比在 50 % ± 17 % 内；长线在一行 32 px 里最多变 4 次。303 个测试全过 |
| 界面（`docs/measurements/2026-11-24_mezzotint-long-strokes.png`、`…-mezzotint-100pct.png`、`…-fragment-rect.png`、`…-facet-rect.png`） | 云彩上铜版雕刻 “Long Strokes”：100 % 下是纯原色的 ↘ 斜线、暗处纯黑（55 % 缩放时亮处看起来是平灰，是显示降采样把稀疏的线平均掉了）；白底黑矩形上碎片的角变成两级灰阶（两份重叠的边带中灰、一份的外角浅灰），彩块化保持硬边；每次一步历史 |
| 性能（2048×1536，10 线程；对照 Twirl 15.1 ms） | Facet 28.0 ms、Fragment 6.3 ms、Mezzotint 长描边 11.0 ms |

未做：铜版雕刻的样式与 Photoshop 的逐像素一致（随机方式不同）。

**里程碑 143：径向模糊**：Filter ▸ Blur ▸ Radial Blur…，新滤镜 `radial_blur`（protocol §5.11），对话框照 Photoshop：数量、旋转 / 缩放、三档品质、模糊中心框。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_radial_blur_spins_and_zooms_around_the_center`（64²）：旋转对同心圆环、缩放对扇形各自几乎不变（离边界 1.5 px 以外最大差 ≤ 3）；旋转让扇形交界、缩放让圆环交界变成中间灰（60–200）；中心像素不变。302 个测试全过 |
| 界面（`docs/measurements/2026-11-24_radial-blur-spin.png`、`…-zoom.png`） | 马赛克云彩上，旋转 10 的预览是绕中心的弧形拖影；缩放 60、中心点在框内左上 (0.3, 0.35)：射线从该点向外，四角最明显；确定后一步 “Radial Blur” |
| 性能（`editor-bench --filter --size 2048`，2048×1536，10 线程；对照组 Twirl 15.05 → 15.22 ms） | `sample` 看到 28 % 在 `Raster::pixel`（逐像素查瓦片）、6 % 在 `sincosf`；改成先 `read_pixels` 成一块连续 RGBA8、旋转时每个像素只算一次 sin / cos 再逐步旋转向量后：旋转 10 / 好 338 → 155 ms，缩放 60 / 最好 1063 → 588 ms（最小值） |

未做：数量大时 Photoshop 的“草图”颗粒感；预览不降采样，最好品质的大图预览要等约 1 秒。

**里程碑 142：盖印图层**：⌥⇧⌘E 盖印可见图层、⌥⌘E 盖印所选图层（≥ 2 层），新操作 `layer.stamp`（protocol §5）；`layer.merge` 与它共用合成部分（`flatten`、`subset`、`chosen_subtrees`）。

| 检查 | 结果 |
|---|---|
| 测试 | `groups_stamp_visible_and_selected_keep_the_originals`：盖印可见后只留盖印层可见，合成与之前最大差 ≤ 1；目标不是最上层时 INVALID_ARGUMENT；盖印红 + 蓝（正片叠底）得到的像素与只显示这两层时的合成相同，原红层像素不变。原有合并测试照常通过，共 301 个 |
| 界面（`docs/measurements/2026-11-24_stamp-visible.png`、`…-stamp-visible-hidden.png`、`…-stamp-layers.png`） | 云彩 → ⌘J → ⌘I → ⌥⇧⌘E：顶部出现 “Layer 2”；隐藏反相副本后画面仍是反相的云彩，再隐藏 Layer 2 是原来的云彩（明暗正好相反）；选 Layer 2 与副本后 ⌥⌘E 得到 “Layer 2 (merged)”，四层都在；历史分别是 “Stamp Visible”、“Stamp Layers” |

未做（向下盖印见里程碑 148）：动作面板回放已能录这两条命令但没有单独测。

**里程碑 141：滤镜库补三种效果**：画笔描边 ▸ Ink Outlines、素描 ▸ Photocopy、纹理 ▸ Grain，仍是 `filter.apply`（protocol §5.11）；参数解析改成一张表，六种效果共用。

| 检查 | 结果 |
|---|---|
| 测试 | `filter_gallery_photocopy_grain_ink`（64×32 黑白对半图与纯灰图）：影印在黑白交界的暗侧 < 120、平坦黑区 > 240（白）；颗粒在纯灰一行上出现 10 种以上取值、均值仍在 128 ± 6；墨水轮廓在交界处 < 60、平坦白区仍是 255。300 个测试全过 |
| 界面（`docs/measurements/2026-11-24_gallery-photocopy.png`、`…-ink-outlines.png`、`…-grain.png`） | 云彩上：影印是白底黑色斑点（局部比周围暗的地方）；墨水轮廓是原色调上叠一层黑色细线；颗粒是细噪点加对比度；每种一步历史 |
| 旧的粘滞参数 | 对话框读 `values[id] ?? defaults`，旧版本保存的设置里没有新效果也不会报错 |

未做：颗粒的其它类型（Regular 以外）、墨水轮廓的描边方向、影印的半色调网点。

**里程碑 140：修边**：Layer ▸ Matting ▸ Defringe… / Remove Black Matte / Remove White Matte，新操作 `layer.matting`（protocol §5）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 透明层上 (64,64,64,α128) 去黑杂边后颜色约 128、α 不变；红色不透明块旁的半透明绿列去边（宽 2）后变红、α 不变，不透明区不变；全部 299 个通过 |
| 界面（`docs/measurements/2026-11-24_remove-black-matte.png`） | 透明层上灰色笔画去黑杂边后边缘半透明像素变亮；一步 “Remove Black Matte” |

未做：颜色净化。

**里程碑 139：滤镜库（三种效果）**：Filter ▸ Filter Gallery…，分组列表 + 参数面板，三种 Worker 滤镜：木刻（Cutout）、海报边缘、照亮边缘（protocol §5.11）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 黑白各半：照亮边缘两侧为黑、交界亮（> 150）；海报边缘交界被压暗（< 100）、白侧不变；渐变做木刻（4 级）后至多 4 种取值；全部 298 个通过 |
| 界面（`docs/measurements/2026-11-24_filter-gallery.png`、`…-glowing-edges.png`） | 第一版照亮边缘在平滑的大图上几乎全黑（Sobel 值很小）；改成按 99 % 分位数归一化后，光谱 + 差值云彩上是霓虹线条；一步 “Glowing Edges” |

未做：其余约 44 种效果、缩略图、多效果叠加。

**里程碑 138：镜头校正**：Filter ▸ Lens Correction…（⇧⌘R），Worker 滤镜 `lens_correction`（protocol §5.11）：几何扭曲、分通道的色差缩放、晕影、角度与比例。

| 检查 | 结果 |
|---|---|
| 单元测试 | 灰图晕影 −100（中点 0）：中心不变、角落 < 40；扭曲 100：中心不变、角落出现透明；全部 297 个通过 |
| 界面（`docs/measurements/2026-11-24_lens-correction.png`） | 棋盘图案上移去扭曲 60、晕影 +40：画面向内收、边缘成弧形，四周提亮；一步 “Lens Correction” |

未做：自动校正（镜头配置文件）、垂直 / 水平透视、网格与边缘填充选项。

**里程碑 137：图案图章工具**：仿制图章组补上 Pattern Stamp Tool（S / ⇧S 循环），新二进制操作 `stroke.pattern`：图案贴满（对齐到文档原点或第一笔）后走仿制图章的路径。

| 检查 | 结果 |
|---|---|
| 单元测试 | 2×2 红白棋盘图案、对齐：笔画内 (10,10) 红、(11,10) 白、(11,11) 红，笔画外不变；操作数 96；全部 296 个通过 |
| 界面（`docs/measurements/2026-11-24_pattern-stamp.png`） | 内置 “Checkerboard”、175 px、硬度 80 % 横涂：笔画内是棋盘格、边缘柔和；历史一步 “Pattern Stamp” |

未做：印象派效果。

**里程碑 136：HDR 色调**：Image ▸ Adjustments ▸ HDR Toning…（局部适应），Worker 滤镜 `hdr_toning`（protocol §5.11），对话框分“边缘光 / 色调和细节 / 高级”三组。

| 检查 | 结果 |
|---|---|
| 单元测试 | 左暗（20）右亮（235）带纹理：灰度系数 2、细节 50 后暗半边均值升高 > 15、亮半边降低，暗部纹理幅度不减；全部 295 个通过 |
| 界面（`docs/measurements/2026-11-24_hdr-toning-before.png`、`…-after.png`） | 光谱 + 差值云彩，灰度系数 0.6、细节 150：局部对比明显加强、色彩更饱和；一步 “HDR Toning” |

未做：色调曲线、曝光度和灰度系数 / 高光压缩 / 色调均化直方图三种方法。

**里程碑 135：应用图像**：Image ▸ Apply Image…，新操作 `image.apply`（源：合并或某图层；通道；反相；混合模式与不透明度），对话框沿用通用 Worker 预览。

| 检查 | 结果 |
|---|---|
| 单元测试 | 新图层左侧红块，绿通道、正片叠底应用到白背景：红块处变黑、其余仍白；“合并 + 反相 + 滤色”可提交；全部 294 个通过 |
| 界面（`docs/measurements/2026-11-24_apply-image.png`） | 背景光谱、Layer 1 云彩（隐藏），以 Layer 1、RGB、正片叠底应用到背景：光谱被云彩压暗；OK 后一步 “Apply Image” |

未做：别的文档作源、蒙版、保留透明区域。

**里程碑 134：匹配颜色**：Image ▸ Adjustments ▸ Match Color…，新操作 `adjust.match_color`（protocol §5）；对话框用新的通用 Worker 预览（任意单个操作提交后撤销），以后不必为每个功能做成滤镜种类。

| 检查 | 结果 |
|---|---|
| 单元测试 | 冷色目标匹配暖色源后三通道均值与源相差 ≤ 3；渐隐 100 时像素不变；全部 293 个通过 |
| 界面（`docs/measurements/2026-11-24_match-color.png`） | 背景：云彩 + 照片滤镜 80 %（暖褐）；Layer 1：灰云彩；匹配后 Layer 1 变成同样的暖褐色调；勾选“中和”回到中性灰；OK 后一步 “Match Color” |

未做：以别的文档为源、“使用选区计算”选项。

**里程碑 133：直方图在 Worker 上统计**：Histogram 面板原来每次编辑后把合成读到页面（1920×1080 时取 level 1，2 MB）再用 JS 统计；改成新请求 `composite.histogram`，Worker 按 512 行分带合成、16 行一块并行统计，只回 4 × 256 个计数（约 5.6 KB），而且是 level 0 的精确值。

| 检查 | 结果 |
|---|---|
| 单元测试 | 40×30 白底左侧 10 列红：R[255] = 1200、G[0] = 300、G[255] = 900、L[76] = 300；全部 292 个通过 |
| 耗时（dev.log `[perf]`，1920×1080 云彩，反相后） | 旧：`composite.read` 14–22 ms、2 MB（level 1 近似）+ 页面统计；新（串行统计）8.7–19.8 ms；新（并行统计）6.6–12.1 ms（Worker 5.0–10.2 ms），5.7 KB |
| 界面（`docs/measurements/2026-11-24_histogram-exact.png`） | 面板显示 Pixels 2073600，没有 “Cached Data Level” 提示 |

**里程碑 132：裁切在 Worker 上计算**：Image ▸ Trim… 原来把整幅合成读到页面（1920×1080 是 8.3 MB）再用 JS 扫描；改成新操作 `canvas.trim`，在 Worker 里合成、找边界、裁剪，一个事务。

| 检查 | 结果 |
|---|---|
| 单元测试 | 白底 64×48 上 20×12 红块，按左上角颜色裁切 → 20×12；只裁左边 → 54×48；全部 291 个通过 |
| 耗时（dev.log `[perf]`，1920×1080，矩形形状层） | 旧：`composite.read` 53 ms（Worker 只占 2 ms，其余是 8.3 MB 传输）+ 约 50 ms 页面扫描 + 3 ms 提交 ≈ 106 ms；新：一次 `edit.commit` 6.2 ms（Worker 5.0 ms），结果同为 727×546、历史一步 “Trim” |
| 无可裁切 | 全黑画布再按左上角裁切：状态栏提示 “nothing to keep”，不产生历史步骤 |

**里程碑 131：自由钢笔与单行 / 单列选框**：钢笔组补上 Freeform Pen Tool，选框组补上 Single Row / Single Column Marquee Tool；都只用已有的 `path.set` / `selection.set`。

| 检查 | 结果 |
|---|---|
| 自由钢笔（`docs/measurements/2026-11-24_freeform-pen.png`） | 拖出两个周期的正弦：得到平滑的 Work Path，约 30 个锚点，历史一步 “Work Path” |
| 单行选框（`…single-row-marquee.png`） | 点一下得到横跨整幅画布、1 px 高的选区，历史一步 “Single Row Marquee” |

未做：自由钢笔的曲线拟合设置与磁性模式（锚点比 Photoshop 多）。

**里程碑 130：磁性套索工具**：套索组补上 Magnetic Lasso Tool（L / ⇧L 循环），选项栏有宽度、对比度、频率；实时路径与自动锚点在页面上计算（`core/magnetic.ts`），结果是普通多边形选区，不需要新的 Worker 操作。

| 检查 | 结果 |
|---|---|
| 界面（`docs/measurements/2026-11-24_magnetic-lasso-wire.png`、`…-selection.png`） | 白底黑矩形，指针沿矩形外约 12 px 绕一圈：实时路径贴着矩形边缘；Enter 后选区沿边缘，历史一步 “Magnetic Lasso”；起点离边缘约 22 px、超出 10 px 宽度，所以起点处留一小段直线（与 Photoshop 一致） |
| 性能 | 1920×1080 合成上 node `--cpu-prof`：`pop` 占 50 %（解构交换每次分配数组）、过期堆项被重复展开占 38 %；改成无分配的下滤并跳过过期 / 已定项后，实时路径中位数 50 px 8.0 → 0.32 ms、150 px 11.2 → 1.5 ms、300 px 27.9 → 6.8 ms、600 px 75.9 → 22.2 ms；默认频率下锚点间隔约 96 px，所以每次移动通常在 2 ms 内。边缘图一次 64 ms |
| 类型检查 | `tsc` 通过；没有 Worker 改动 |

未做：闭合段的实时路径、钢笔压力、按 [ ] 调宽度；文档改动后边缘图要等下次开始套索才重读。

**里程碑 129：内容识别移动工具，修正内容识别填充的大洞**：修补组补上 Content-Aware Move Tool（模式 移动 / 扩展），由 `patch.apply`（目标）+ `fill.content_aware` + `selection.translate` 组成一个事务；做这个工具时发现内容识别填充在大选区里会留下一块平的深灰（细层沿用洞内原内容、投票权重下溢），已修正（native §6.63）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 新增“洞内原内容不影响结果”：旧代码失败、新代码通过；全部 290 个通过 |
| 修正前（`docs/measurements/2026-11-24_content-aware-fill-before-fix.png`） | 云彩上红圆 + 套索，Edit ▸ Fill ▸ Content-Aware：中间留下一块平的深灰圆 |
| 内容识别移动（`…content-aware-move-select.png`、`…-result.png`） | 选中红圆向右下拖：红圆到了新位置、边缘融合，原处是连续的云彩纹理；一步 “Content-Aware Move Tool” |

未做：结构 / 颜色滑块、放下时变换。

**里程碑 128：彩色半调与油画滤镜**：Filter ▸ Pixelate ▸ Color Halftone…、Filter ▸ Stylize ▸ Oil Paint…，Worker 滤镜 `color_halftone`、`oil_paint`（protocol §5.11，native §6.62），Worker 预览对话框。

| 检查 | 结果 |
|---|---|
| 单元测试 | 50 % 灰半调后均值 133.8（目标 128）、84 % 像素为纯 0 / 255；油画：噪声台阶边缘两侧保持（±12）、噪声方差降到一半以下；全部 289 个通过 |
| 彩色半调（`docs/measurements/2026-11-24_color-halftone.png`） | 光谱渐变、最大半径 12：三个通道各自旋转的网点，点大小随通道值变化 |
| 油画（`…oil-paint-before.png`、`…-after.png`） | 加 25 % 杂色后风格化 6、闪亮 3：颗粒变成成片的笔触，边缘有光照起伏 |

未做：油画的缩放与硬毛刷细节；彩色半调的 CMYK 第四通道（文档只有 RGB）。

**里程碑 127：多边形与直线工具**：形状工具组补上 Polygon Tool 与 Line Tool（U / ⇧U 循环）；`shape.create` 增加 `polygon`（边数、星形比例）与 `line`（粗细）（protocol §5.13）；图像缩放时直线粗细一起缩放，旋转 90° / 180° 时保留直线的起止点方向。

| 检查 | 结果 |
|---|---|
| 单元测试 | 三角形顶点朝上、底角外为空；五角星中心实、尖端有覆盖、凹处为空；负方向直线覆盖反对角线、离线 3.5 px 处为空；全部 288 个通过 |
| 界面（`docs/measurements/2026-11-24_polygon-line-shapes.png`） | 星形比例 50 % 的五角星、按住 Shift 拉出的 12 px 直线（W = H = 502，正好 45°）；图层名 “Polygon 1” / “Line 1”，历史 “Polygon Tool” / “Line Tool” |

未做：箭头、平滑拐角 / 缩进、自定形状。

**里程碑 126：铅笔与颜色替换工具**：画笔组补上 Pencil Tool 与 Color Replacement Tool（B / ⇧B 循环）；`stroke.apply` 增加 `tool: "pencil"` 与 `"color_replace"`（protocol §5，native §6.61）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 铅笔：alpha 只有 0 与 255；颜色替换：红色区域变绿且明度不变（±2），蓝色不变；从蓝色起笔时“连续”限制不碰红色；全部 287 个通过 |
| 颜色替换（`docs/measurements/2026-11-24_color-replacement.png`） | 光谱渐变上用蓝色、颜色模式、连续取样、容差 30 % 横涂：红 → 深蓝、黄 → 浅紫（明度保留），一步 “Color Replacement Tool” |
| 铅笔（`…pencil-aliased.png`） | 放大后笔画边缘是纯阶梯，没有过渡像素；选项栏没有硬度与流量 |

未做：铅笔的自动抹除、颜色替换的“查找边缘”与消除锯齿开关。

**里程碑 125：修补工具与红眼工具**：修复画笔组补上 Patch Tool 与 Red Eye Tool（J / ⇧J 循环），选项栏同 Photoshop（修补：源 / 目标；红眼：瞳孔大小、变暗量）；新操作 `patch.apply`、`red_eye.apply`（protocol §5.0a，native §6.60），操作数 90 → 92。

| 检查 | 结果 |
|---|---|
| 单元测试 | 修补“源”：深色方块被右侧内容替换，与周围亮度一致（±2）；“目标”：方块内容出现在 +60 px 处、原处不变；红眼：瞳孔 R 降到 < 60 且 R ≈ G，虹膜与皮肤像素不变，灰图上不改像素；全部 285 个通过 |
| 修补（`docs/measurements/2026-11-24_patch-select.png`、`…-drag.png`、`…-result.png`） | 云彩上画黑点，套索圈住，拖到右侧：拖动时选区轮廓跟随，松开后黑点被云彩纹理替换，接缝看不出；选区留在原处（源模式） |
| 红眼（`…red-eye-before.png`、`…-after.png`） | 纯红圆点（#EA0A0A）点一下变成暗中性灰，边缘柔和，周围不变 |

| 收敛（native §6.60） | 线性渐变测试暴露修复求解过早停止（误差 25 级）；改成由粗到细起点后 1 级，512² 修补 41.7 ms |

未做：修补的“内容识别”模式、扩散、透明；红眼没有自动检测整张图。

**里程碑 124：渐变叠加与渐变填充图层的色标**：图层样式的渐变叠加和渐变填充图层的属性面板都改成一个渐变条，点开渐变编辑器；`gradient_overlay` 与 `fill.kind = "gradient"` 增加 `stops` / `opacity_stops`（protocol §5.12、§5.17，native §6.59）；PSD 双向保留全部色标、不透明度色标与中点（以前多于两个色标时只留两端并写进报告）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 渐变叠加（三色标 + 两个不透明度色标）与渐变填充图层：中间纯红、左端纯蓝；导出 PSD 再打开，样式 JSON、填充 JSON、合成逐字节相同；全部 283 个通过 |
| 渐变叠加（`docs/measurements/2026-11-24_gradient-overlay-stops.png`） | 编辑器里选 Spectrum，图层样式对话框里实时预览，OK 后一步 “Layer Style”；100 % 合成金标 `maxDiff 0`（2 073 600 像素） |
| 渐变填充图层（`…gradient-fill-stops.png`） | 属性面板选 Chrome（5 个色标），一步 “Edit Fill Layer”；合成金标 `maxDiff 0`；Recover 后色标仍在 |

至此渐变工具、渐变映射、渐变叠加、渐变填充四处都用同一套色标与同一张表。未做：平滑度、杂色渐变。

**里程碑 123：渐变映射的多色标**：Image ▸ Adjustments ▸ Gradient Map 与渐变映射调整图层都可以点渐变条打开渐变编辑器（叠在对话框 / 属性面板之上，只有颜色色标）；`gradient_map` 增加 `stops`（protocol §5.7，native §6.58），PSD 双向保留全部色标。

| 检查 | 结果 |
|---|---|
| 单元测试 | 三色标映射（黑 → 红 50 %（中点 25 %）→ 白）；PSD 往返加一条三色标渐变映射，节点与合成逐字节相同；全部 282 个通过 |
| 破坏性对话框（`docs/measurements/2026-11-24_gradient-map-editor.png`） | 在编辑器里加 70 % 红色标，Enter 只关编辑器，Gradient Map 对话框仍在、预览为黑 → 红 → 白；OK 后一步 “Gradient Map” |
| 调整图层（`…gradient-map-layer-stops.png`、`…-reverse.png`） | 属性面板改色标后一步 “Modify Gradient Map Layer”；100 % 时 Ctrl+Alt+G 合成金标：GPU 与 Worker `maxDiff 0`（2 073 600 像素）；Recover 后色标仍在；Reverse 得到白 → 红 → 黑 |

未做 / 已知：Reverse 复选框不保持勾选（翻转直接写进色标，没有单独的 reverse 字段，与以前相同）；渐变叠加样式与渐变填充图层仍只有两色。

**里程碑 122：渐变编辑器（多色标）**：选项栏渐变条打开 Gradient Editor（预设格、名称 + New、上方不透明度色标、下方颜色色标、中点菱形、Stops 区的不透明度 / 颜色 / 位置 / Delete），色标可为前景 / 背景 / 用户色；`gradient.apply` 增加 `stops` / `opacity_stops`（protocol §5.2，native §6.57），内置预设增加到 9 个，用户预设存浏览器本地。

| 检查 | 结果 |
|---|---|
| 单元测试 | 两色色标与 from/to 路径差 ≤ 1；三色标中间纯红、中点 25 % 处的值；不透明度色标在中间透明；`gradient_lut` 端点保持；全部 281 个通过 |
| 编辑器（`docs/measurements/2026-11-24_gradient-editor.png`） | 点色标行加色标、改 #00ff00、点上方加 75 % / 0 % 不透明度色标；拖中点 50 % → 24 %；把色标拖离 36 px 删除（3 → 2）；任何改动后名称变成 Custom，New 存入本地并在重新载入后仍在 |
| 画布（`…gradient-stops-linear.png`、`…-radial-reverse.png`） | 红 → 绿（50 %，中点 24 %）→ 75 % 处透明露出白底；Reverse + 径向：中心白、透明环、绿、外圈红，中点随之镜像；历史一步 “Gradient” |

| 性能（native §6.57） | 4096² 五色标渐变 17.1 → 12.3 ms（`sample` 定位到不再向量化的 t 循环与三次插值查表），两色 9.2 ms 不变 |

未做：平滑度、杂色渐变、导入 / 导出；渐变叠加样式、渐变填充图层、渐变映射仍只有两色（下一步接到同一个 `gradient_lut`）。

**里程碑 121：智能锐化与减少杂色**：Filter ▸ Sharpen ▸ Smart Sharpen…、Filter ▸ Noise ▸ Reduce Noise…，Worker 滤镜 `smart_sharpen`、`reduce_noise`（protocol §5.11，native §6.56）；Worker 预览的对话框改用共享的 `useWorkerPreview`（阴影/高光、Camera Raw 也换用它）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 智能锐化在台阶边缘两侧出现下冲 / 上冲、平坦处不变；减少杂色把 ±15 的彩色噪声误差降到一半以下；全部 280 个通过 |
| 减少杂色（`docs/measurements/2026-11-24_reduce-noise-before.png`、`…-after.png`） | 加 40 % 彩色噪声后默认参数（6 / 60 / 45 / 25）：彩色杂点基本消失，亮度颗粒变弱，底下的纹理保留 |
| 智能锐化（`…smart-sharpen-before.png`、`…-after.png`、`…-dialog.png`） | 400 %、4 px、镜头：岩面纹理明显变清楚，无溢出色块；“动感模糊”时出现角度行，数值跨次打开保留 |
| 回归 | 阴影/高光预览与取消照旧：取消后历史里只留一条变暗的可重做项 |

未做：智能锐化的阴影 / 高光渐隐、真正的镜头模糊反卷积；减少杂色的逐通道高级模式与 JPEG 伪影去除。

**里程碑 120：Camera Raw 滤镜（基本面板）**：Filter ▸ Camera Raw Filter…（⇧⌘A），白平衡、色调六项、清晰度 / 自然饱和度 / 饱和度，Worker 滤镜 `camera_raw`（protocol §5.11），对话框由 Worker 预览。

| 检查 | 结果 |
|---|---|
| 单元测试 | 全 0 逐字节不变；曝光 +1 变亮；色温 +50 红升蓝降；饱和度 −100 变灰；alpha 不变；全部 279 个通过 |
| 界面（`docs/measurements/2026-11-24_camera-raw.png`、`…-result.png`） | 色温 +60、曝光 +0.5、清晰度 +80：中灰 128 → (184, 166, 148)，纹理更清楚；历史一步 “Camera Raw Filter” |

未做：ACR 的其余面板、直方图与剪切警告、局部调整、预设。

**里程碑 119：场景模糊**：Filter ▸ Blur Gallery ▸ Field Blur…，每个图钉一个模糊量，按距离平方反比插值（`field_blur`，protocol §5.11）。模糊画廊的场景 / 光圈 / 移轴三种都有了。

| 检查 | 结果 |
|---|---|
| 单元测试 | 左边 0 px、右边 6 px 两个图钉：左图钉处逐像素不变，右图钉处被模糊；全部 278 个通过 |
| 界面（`docs/measurements/2026-11-24_field-blur.png`） | 左 0 px、中 15 px、右 60 px：左侧保留噪点，向右逐渐模糊；✓ 后历史一步 “Field Blur” |

**里程碑 118：操控变形**：Edit ▸ Puppet Warp，画布上加图钉、拖动弯曲、⌥ 点删除；移动最小二乘刚性变形，GPU 预览（kind 40）与 `filter.liquify` 提交共用位移场约定（native §6.55）。

| 检查（界面，`docs/measurements/2026-11-24_puppet-warp.png`，左预览右提交） | 结果 |
|---|---|
| 竖直粗笔画，上中下三个图钉，把上面的拖到右上 | 笔画绕中间图钉弯曲、上下两段基本保持刚性；网格随之变形 |
| Enter | 提交结果与预览形状一致；历史一步 “Puppet Warp” |

未做：正常 / 扭曲模式、浓度、扩展、图钉深度、图钉旋转角；有选区时的变形。

**里程碑 117：光圈模糊**：Filter ▸ Blur Gallery ▸ Iris Blur…，与移轴共用六级模糊插值，距离换成椭圆半径（`iris_blur`，protocol §5.11）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 条纹图：中心附近逐像素不变，四角与上边被模糊；全部 277 个通过 |
| 界面（`docs/measurements/2026-11-24_iris-blur.png`） | 拖动中心钉后，虚线内保留噪点，到实线椭圆逐渐模糊，外面全模糊；历史一步 “Iris Blur” |

**里程碑 116：移轴模糊（模糊画廊）**：Filter ▸ Blur Gallery ▸ Tilt-Shift…，画布上的中心钉 / 实线 / 虚线 / 旋转点与选项栏的模糊量；Worker 用六级高斯模糊按到中心线的距离插值（`tilt_shift`，protocol §5.11）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 条纹图：中心线所在行逐像素不变，远离中心线处被模糊成灰（60–200）；全部 276 个通过 |
| 界面（`docs/measurements/2026-11-24_tilt-shift.png`） | 云彩 + 噪点：拖蓝点旋转约 −29°，斜向的清晰带保留噪点，两侧模糊；Enter 后历史只有一步 “Tilt-Shift”；Worker 112 ms（2135 × 1541） |

未做：场景 / 光圈 / 路径 / 旋转模糊，扭曲、散景、GPU 预览。

**里程碑 115：图层复合**：Window ▸ Layer Comps，新建 / 应用 / 更新 / 删除 / 上一个 / 下一个；复合列表由 Worker 存进文档状态并写入日志（`document.comps.set`）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 设置后快照里有复合；非法参数被拒；撤销后为空，重做恢复；恢复文档后仍在；全部 275 个通过 |
| 界面（`docs/measurements/2026-11-24_layer-comps.png`） | Layer 1 可见时建 Comp 1，隐藏后建 Comp 2；应用 Comp 1 → Layer 1 可见，应用 Comp 2 → 隐藏；各一步 “Apply Layer Comp” |

未做：复合改名 / 注释、只记录部分属性的选项、导出到 PSD。

**里程碑 114：历史快照**：History 面板底部的相机按钮创建快照（Worker 保存当时的 `DocState`，瓦片写时复制，不复制像素），快照行点击后以一步历史回到那个状态（`history.snapshot`、`history.snapshot.restore`）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 填色 → 快照 → 再填色并新建图层 → 恢复快照：图层回到 1 个、像素与快照时相同；撤销后回到 2 个图层；不存在的快照被拒；全部 274 个通过 |
| 界面（`docs/measurements/2026-11-24_history-snapshot.png`） | 画一笔 → 相机 → 反相 → 点 “Snapshot 1”：画布与反相前逐像素相同（最大差 0），历史末尾 “Snapshot 1” |

未做：快照作为历史画笔的源、快照改名、“从合并图层”快照。

**里程碑 113：镜头光晕**：Filter ▸ Render ▸ Lens Flare…，Worker（`lens_flare`）与 WGSL 预览（kind 39）同一公式（protocol §5.11）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 黑色图层上中心变成接近白色（> 240），远角较暗，alpha 不变；全部 273 个通过 |
| 界面（`docs/measurements/2026-11-24_lens-flare.png`） | 缩略图上点选中心，左上出现亮核与暖色光晕、淡光环和沿中心线的彩色鬼影；HUD 对照 3 290 035 个像素最大差 1；历史 “Lens Flare” |

**里程碑 112：任意角度旋转画布**：Image ▸ Image Rotation ▸ Arbitrary…（角度、°CW / °CCW），`image.rotate` 新增 `arbitrary`（protocol §5.19）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 100 × 50 的蓝色图层转 30°：画布 112 × 94；带 fill 时四角为白色、中心仍是蓝色；不带 fill 时四角透明；90° 时正好 50 × 100；全部 272 个通过 |
| 界面（`docs/measurements/2026-11-24_rotate-arbitrary.png`） | 1920 × 1080 转 15° CW：画布 2135 × 1541，背景图层四角为背景色，历史 “Rotate Canvas”，Worker 24 ms |

**里程碑 111：内容识别缩放**：Edit ▸ Content-Aware Scale（⌥⇧⌘C）。变换框拖到新尺寸后，Worker 用接缝裁剪把图层内容缩放到目标框（protocol §5.5.2、native §6.54）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 灰底上两个 5×5 红块：宽 60 → 40、60 → 90、(60, 20) → (50, 14) 后红色像素仍是 50 个；操作把结果放到目标框、原框其余部分透明；全部 271 个通过 |
| 界面（`docs/measurements/2026-11-24_content-aware-scale.png`，左前右后） | 云彩上两个黑圆，宽度 1920 → 1336：两个圆保持正圆和原大小，中间的云被压缩；历史一步 “Content-Aware Scale”；Worker 1.38 s |

未做：拖动时的接缝预览、Amount 混合、保护通道 / 肤色、选区内容的缩放。

**里程碑 110：形状动态与传递**：Brush Settings 新增 Shape Dynamics（大小抖动、最小直径、角度抖动、圆度抖动、最小圆度）和 Transfer（流量抖动）。笔点协议加可选的 `dab_shapes`，Worker 与 GPU 印章逐笔点使用（protocol §5.1、native §6.53）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 一半大小的笔点覆盖约 1/4 像素、中心 alpha 128（流量 0.5）；角度 +90° 把扁笔尖转成竖的；全为 1,1,0,1 时与不带 `dab_shapes` 逐字节相同；全部 269 个通过 |
| 界面（`docs/measurements/2026-11-24_shape-dynamics.png`，上预览下提交） | 笔点大小、方向、深浅各不相同；两张截图逐像素相同；历史一步 “Brush Tool” |

未做：压力 / 倾斜控制、不透明度抖动、颜色动态、纹理、双重画笔；治疗画笔和涂抹不使用逐笔点形状。

**里程碑 109：画笔设置面板与散布**：Window ▸ Brush Settings（F5），左侧分区（笔尖形状、散布），右侧参数，底部描边预览；散布在页面上展开笔点（每个间距点按 Count 复制，垂直于笔画或双轴随机偏移），提交的就是这些笔点。

| 检查（界面，`docs/measurements/2026-11-24_brush-scattering.png`） | 结果 |
|---|---|
| F5 打开面板 | 笔尖预览、五个滑块、S 形描边预览 |
| 散布 200 %、数量 3，画一笔 | 笔点沿笔画两侧散开；面板预览同样散开；历史一步 “Brush Tool” |
| 关闭散布 | 回到连续笔画 |

未做：形状动态、传递、颜色动态、纹理、双重画笔（需要逐笔点的大小 / 不透明度，协议里笔点只有坐标）；画笔设置的持久化。

**里程碑 108：字符 / 段落面板**：Window ▸ Character、Window ▸ Paragraph 打开同一面板的两个标签，值取自正在编辑的文字 → 选中的文字图层 → 文字工具设置；改动作用到同一对象，选中文字图层时整层重新排版提交（`restyleTextLayer`）。

| 检查（界面，`docs/measurements/2026-11-24_character-panel.png`） | 结果 |
|---|---|
| 选中文字图层，面板读出 | Helvetica Regular、72 px、行距 86 px、字距 100 ‰、#000000 |
| 大小改 110 | 图层重新排版换行，历史 “Character” |
| Paragraph 标签点居中 | 各行居中，历史 “Paragraph” |
| 没有文字图层时改大小 | 面板写着 “Settings for the next type layer”，只改文字工具默认值（110 / 132） |

**里程碑 107：阴影 / 高光**：Image ▸ Adjustments ▸ Shadows/Highlights…（阴影、高光各自的数量、色调、半径），实现为滤镜种类 `shadows_highlights`，因此也可作为智能滤镜；对话框预览由 Worker 计算（protocol §5.11、native §6.52）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 只开阴影：暗半边从 30 提到 60 以上，亮半边 230 不变；只开高光：亮半边低于 210，暗半边不变；数量都为 0 时逐字节不变 |
| 界面（`docs/measurements/2026-11-24_shadows-highlights.png`，左前右后） | 默认 35 %：最暗处 16 → 75，中间阴影 87 → 121，亮部不变；历史一步 “Shadows/Highlights” |

未做：颜色校正、中间调、黑白剪切、GPU 预览。

**里程碑 106：表面模糊**：Filter ▸ Blur ▸ Surface Blur…（Radius 1–100、Threshold 2–255），Worker 与 GPU 预览同一公式（protocol §5.11、native §6.51）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 与暴力窗口参考逐像素一致；平坦区噪声降到一半以下；50 / 200 的边缘两侧保持 |
| 界面（`docs/measurements/2026-11-24_surface-blur.png`，100 % 局部，左前右后） | 噪声去掉，云彩的明暗结构保留；HUD 对照最大差 1 |
| 耗时 | 1920 × 1080，半径 5：Worker 85–89 ms |

**里程碑 105：图案填充图层**：Layer ▸ New Fill Layer ▸ Pattern… 与图层面板 “+” 菜单里的同名项不再置灰。图案图块作为二进制随 `fill_layer.create` / `update` 发送，存在图层上并写入日志；缩放只发参数（protocol §5.17、native §6.50）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 4×1 图块 100 % 平铺逐像素正确；尺寸不符的二进制被拒；200 % 不发像素，x = 2 处为 75 % 绿 + 25 % 红（191 / 64）；恢复后缩放仍为 200，再改回 100 % 不带像素，结果与最初逐字节相同；全部 266 个通过 |
| 界面（`docs/measurements/2026-11-24_pattern-fill.png`） | 新建后 Properties 显示图案与 Scale；换成 Bricks 后整层砖纹，Scale 300 砖块放大 3 倍，各一步 “Edit Fill Layer”；页面重载恢复后仍是 Bricks、300 % |

未做：图案角度、与图层链接、贴紧原点、PSD 中的图案填充（导出为像素）。

**里程碑 104：重新编辑智能滤镜、上次滤镜、对话框记住设置**：双击智能滤镜重新打开带原设置的对话框，OK 替换参数（`layer.smart.filter.set` 的 `args`）；Filter 菜单顶部的上次滤镜与 ⌃⌘F；所有滤镜对话框打开时是上次的设置（`useSticky`，对话框状态的值按顺序保存，也随智能滤镜存进文档）。

| 检查（界面） | 结果 |
|---|---|
| 高斯模糊 12 后再打开对话框 | 半径显示 12 |
| 双击智能滤镜 “Gaussian Blur” | 对话框显示 12，该行变暗（临时关闭），预览在未模糊的图上 |
| 改成 3 后 OK | 历史为 Gaussian Blur → Edit Gaussian Blur（临时步骤已撤销），模糊变轻 |
| ⌃⌘F | 追加第二个 Gaussian Blur 智能滤镜，历史 “Gaussian Blur” |
| 单元测试 | 用 `args` 把半径 3 换成 1 后模糊变轻，`ui` 原样保存，非法参数被拒；全部 265 个通过 |

**里程碑 103：智能滤镜**：Filter ▸ Convert for Smart Filters；对智能对象使用的滤镜不再报“先栅格化”，而是追加到图层的滤镜列表，像素 = 源图 → 变换 → 启用的滤镜。图层面板列出 Smart Filters 与各滤镜，可单独 / 整体开关、删除、清除（protocol §5.17.2、native §6.49）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 高斯模糊作为智能滤镜后像素改变、快照里有 1 个滤镜；关掉后与原图逐字节相同；整体打开后与模糊结果相同；缩小 0.5 再放大 2 后仍与模糊结果相同（滤镜在变换后重算）；越界索引被拒；删除后回到原图；关闭状态的滤镜经恢复后仍在；全部 265 个通过 |
| 界面（`docs/measurements/2026-11-24_smart-filters.png`） | 转换后套高斯模糊 12：画面模糊，图层下出现 “Smart Filters / Gaussian Blur”；点眼睛关闭后边缘恢复锐利、该行变暗，历史 “Disable Smart Filter”；右键 Delete Smart Filter 后两行消失 |

未做：重新编辑参数（各滤镜对话框还不能带入已有参数）、滤镜蒙版、混合选项、拖动排序、液化 / 变形作为智能滤镜、PSD 中的智能滤镜（导出仍为像素）。

**里程碑 102a：字距用 canvas `letterSpacing`**：运行时 O14（`acdev-os-29c2d7a-759e3ec`）给 2D canvas 加上 `letterSpacing` / `wordSpacing` 后，`tools/text.ts` 先做特性检测（属性存在、读回 "10px"、"ab" 宽度正好多 20 px），支持时整行用 `letterSpacing` 量宽和绘制，两端对齐的额外间距用 `wordSpacing`；不支持（旧运行时）仍逐字绘制。整行绘制保留了字偶距（AV、To），量宽与绘制来自同一次排版。

| 检查（新运行时，界面截图 `docs/measurements/2026-11-24_letter-spacing.png`） | 结果 |
|---|---|
| 特性检测 | 新运行时 true；`5940404-72c1cf0` 上 false（O14 报告） |
| 段落文字，字距 100，两端对齐 | 行宽撑满文本框，提交后的图层与编辑时的覆盖层换行、字位一致；历史 “Type Layer” |

**里程碑 102：变形（Warp）**：Edit ▸ Transform ▸ Warp。PS 式网格：角点、方向线手柄、网格内拖动；选项栏 Warp 样式 Custom / Arc / Bulge / Flag 与 Bend。GPU 预览逐像素对双三次曲面求逆，提交 `layer.warp`（16 个控制点）由 Worker 用同样的求逆在全分辨率上重采样（protocol §5.5.1、native §6.48）。

| 检查 | 结果 |
|---|---|
| 单元测试 | 恒等曲面像素完全不变；控制点整体右移 7 → 内容右移 7 px（边界像素精确）；把边上的手柄外推 → 面积变大；控制点个数不对被拒；全部 264 个通过 |
| 界面（`docs/measurements/2026-11-24_warp.png`）：Arc 预览、拖网格内部与右下角点 | 网格线与图像一起弯；拖内部时光标下的点跟着走，拖角点时两个手柄随之移动 |
| 提交后 HUD 对照（1920 × 1080） | Arc / Bulge / Flag：差 > 1 的像素 46 / 69 / 9（共 2 073 600），都在曲面边界，alpha 差 ≤ 2；历史一步 “Warp” |
| 边缘 | 加 1 px 抗锯齿后，弧形边缘不再有阶梯 |

未做：Rise、Wave、Fish 等其余样式，拆分网格与网格密度，选中像素的变形，图层蒙版随之变形，智能对象的非破坏变形，折叠处取最前一层。

**里程碑 101：液化**：Filter ▸ Liquify…（⇧⌘X）。PS 式独立工作区：向前变形、重建、顺时针旋转扭曲（⌥ 逆时针）、褶皱、膨胀；大小 / 密度 / 压力 / 速率；Restore All、逐笔撤销、显示网格、预览开关。页面在 mip 级别上实时预览，OK 时把位移场作为二进制随 `filter.liquify` 提交，Worker 在全分辨率上反向取样（protocol §5.1、native §6.47）。

| 检查 | 结果 |
|---|---|
| 单元测试：零位移场 / 均匀位移 (−10, 0) / 尺寸不符 | 像素不变 / 内容右移 10 px / `INVALID_ARGUMENT`；全部 263 个通过 |
| 界面（`docs/measurements/2026-11-24_liquify.png`）：椭圆右缘向右拖、左下角旋转扭曲、显示网格 | 内容被拉出、卷起；网格线贴着内容弯曲 |
| OK 后 | 历史只多一步 “Liquify”；重开对话框读回的结果与提交前预览只在硬边上有差别（0.08 % 的通道值差 > 2） |
| 5600 × 4200 提交（`sample` 采样） | 58–62 ms；热点为变形循环、`Raster::pixel`、日志 SHA-256 |

未做：冻结 / 解冻蒙版、平滑 / 左推工具、脸部液化、工作区内缩放平移、显示背景、网格存取、作为智能滤镜；有选区时不限制在选区内；预览按图层原始数值显示，不经过文档色彩配置文件转换。

**里程碑 100：选择并遮住**：Select ▸ Select and Mask… 不再置灰。边缘检测（半径内三分图 + 局部颜色模型，贴到图像边缘）、平滑、羽化、对比度、移动边缘；视图 Overlay / On Black / On White 由显示着色器直接按选区值画；输出到选区或图层蒙版（protocol §5.6.1.1、native §6.46）。

| 检查 | 结果 |
|---|---|
| 单元测试：选区比暗 / 亮边缘少 6 px，半径 12 | 贴到边缘：x = 48 为 255，x = 50 为 0；羽化变软、对比度变硬、输出到图层蒙版后取消选择、无选区时拒绝 |
| 鹰的照片，粗略椭圆，半径 24（`docs/measurements/2026-11-24_select-and-mask.png`） | 头部和喙旁的暗背景被去掉 |
| 界面：On Black 视图、半径 60 预览、OK | 视图只显示选区内容；OK 后历史只留一步 “Select and Mask”，视图复原 |

未做：调整边缘画笔、智能半径、净化颜色、输出到新图层 / 新文档；前景与背景同色时（均匀背景里的粗略框）边缘不动。

**里程碑 99：段落文字、两端对齐、行距、字距**：文字工具拖出文本框即段落文字（点击仍是点文字）；选项栏新增“两端对齐（末行左对齐）”、行距、字距（‰ em）。排版只在页面：一份布局（按空格贪心换行，过长的词按字符断开）同时用于提交的像素、编辑时的覆盖层和光标位置；运行时不支持 `letterSpacing`，字距按字逐个画（protocol §5.10）。

| 检查（界面截图） | 结果 |
|---|---|
| 拖出文本框后输入一句话 | 在框内按词换行 |
| 两端对齐 | 除最后一行外左右齐平 |
| 字距 100 | 字距变宽并重新换行；提交后的图层与编辑时的覆盖层换行、位置完全一致；历史“Type Layer” |
| 单元测试 | 261 个通过（新增：box / tracking / justify 原样保存，非法值拒绝） |

未做：拖动控制点改文本框大小、字符 / 段落面板、连字符、逐字样式、PSD 文字引擎数据（文字图层仍按像素保存）。

**里程碑 98：内嵌智能对象**：Layer ▸ Smart Objects ▸ Convert to Smart Object；变换、移动、图像大小、画布大小、裁剪、旋转画布都从内嵌的原像素重画，不累积重采样（protocol §5.17.1、native §6.45）。

| 检查 | 结果 |
|---|---|
| 单元测试：缩到 25 % 再放大 400 % | 智能对象与原图平均差 < 1；普通图层 > 20 |
| 移出画布 200 px 再移回；图像大小缩小再放大 | 智能对象恢复原样（平均差 < 1） |
| 恢复后再放大 | 源图随 journal 恢复，结果与原图平均差 < 1 |
| 界面：云彩 + 添加杂色 60，复制并转换，图像大小 1920 → 480 → 1920，100 % 查看 | 智能对象保留杂点（水平梯度均值 23.7），下面的普通图层成了模糊（1.1）；属性面板“Embedded Smart Object 1920 × 1080 px”；缩略图带标记 |

未做：编辑内容、链接的智能对象、智能滤镜、PSD 里智能对象的读写（导入仍按像素、导出写像素并报告）；Free Transform 拖动时的预览仍是当前像素。

**里程碑 97：宽色域运行时上按 Display P3 显示**：运行时支持 `display-p3` 画布（OS O13，未合入上游）时，带非 sRGB 配置文件的文档按 P3 显示，不再裁剪到 sRGB；不支持的运行时行为不变。检查见工作区 `docs/os/wide-gamut-output.md` §8：新运行时上画布 (0,166,81) 带 `cICP`、旧运行时 (0,169,70)；同时在新运行时上做了冒烟测试（界面截图只差对话框里的文档名，画笔 / 合成 / 滤镜 golden 最大差 0–1）。

**里程碑 96：内容识别填充（Edit ▸ Fill ▸ Contents: Content-Aware）**：PatchMatch 由粗到细补全（细节见 native.md §6.44、protocol §5.0）。

| 检查 | 结果 |
|---|---|
| 竖条纹中挖洞（单元测试） | 条纹按相位接上，错像素 < 5 %（加一层金字塔前 12 %，之后 0） |
| macOS 自带照片（`docs/measurements/2026-11-24_content-aware.png`） | 禅石螺旋、叶面水珠、草地上的斑马胡须：自然；猫头鹰：留有小块斑点；斑马颈部条纹：被天空填上（已知局限） |
| 界面：云彩上画黑色笔迹，椭圆选区，Fill ▸ Content-Aware | 笔迹消失、云纹接上；Worker 336 ms |
| 剖析（sample + inferno） | `exp` 24 % → 5 %；投票 505 → 389 ms；4K 照片 800×600 洞约 1.3 s |

过程里排除的错误方向（都有截图对比）：只靠扩散初始化 → 平滑天空胜出；收窄采样区 → 三张图都更差；加大梯度权重 1.5 / 3 / 5 → 几乎无差别。

**里程碑 93–95：PSD 里的调整图层、填充图层、图层样式，以及与 Fill 无关的叠加（protocol §3.2、§5.12、§5.17、§6）**

- 93：Adobe 描述符编解码（`psd_descriptor.cpp`，ordered_json 保持条目顺序）；15 种调整图层（levl、curv、brit+CgEd、hue2、blnc、vibA、expA、mixr、selc、thrs、post、nvrt、phfl、blwh、grdm）和 SoCo / GdFl 填充图层双向读写。导入的曲线点用与页面相同的自然三次样条算查找表。
- 94：图层样式 `lfx2` / `lmfx` 双向读写（九种效果，`*Multi` 列表取第一个）；导入后调用 `refresh_effects`（之前导入的样式不画，直到下次编辑——新的合成往返测试发现）；带样式的填充图层不再被覆盖掉 lfx2 块。
- 95：渐变的两端不透明度（`from_opacity` / `to_opacity`，填充图层与渐变叠加；PSD 的 Trns 色标）；颜色叠加与渐变叠加改为独立的效果光栅，在内容之后按自己的模式与不透明度绘制，不受 Fill 影响（PS 默认），GPU 合成着色器同样处理，Fill 为 0 但有叠加的图层不再被跳过。图层样式的渐变叠加页、渐变填充的属性面板加了起止不透明度。

| 检查 | 结果 |
|---|---|
| 15 种调整 + 2 种填充：导出 PSD 再打开 | 节点 JSON 逐字节相同，合成逐像素相同，报告无丢失 / 降级 |
| 九种效果全开（非默认参数）：导出再打开 | 样式 JSON 相同，合成相同 |
| `tools/psd-check.py layers`（psd-tools 1.11 读我们的文件） | 26/26：调整参数、曲线点（输出, 输入）、Exposure 浮点、可选颜色各色版、照片滤镜分量、渐变映射色标、填充颜色 / 角度 / 类型、九种效果的颜色 / 不透明度 / 模式代码 / 角度 / 距离 / 大小 |
| `tools/psd-check.py roundtrip`，本机 23 个 Photoshop 文件 | 23/23 |
| PageGradient.psd（Photoshop 文件，渐变填充 Fill 0 % + 渐变叠加，靠不透明度色标成形）与文件里 Photoshop 自己的合成图 | 最大差 28、平均 13.8（M10 起就如此）→ 最大 2、平均 0.8 |
| 界面：蓝色图层 + 黑→白渐变叠加（终点不透明度 0），HUD 合成 golden | Fill 0 %：最大差 1（2,073,600 像素，大于 1 的 0 个），屏幕为白底上的灰色渐变；修正着色器跳过之前 Fill 0 时屏幕什么都没有而 Worker 画了叠加（golden 255）。Fill 100 %：最大差 1 |
| 单元测试 | 257 个通过 |

未做 / 未验证：用 Photoshop 本身打开我们写的文件；本机没有带调整图层的真实 PS 文件（导入只用我们写的文件和 psd-tools 校验）；超过两个色标的渐变取两端；Color Lookup、图案叠加、渐变 / 图案描边、斜面的雕刻技法；“将内部效果混合成组”不建模（按 PS 默认的关）。图层样式对话框里“反向”的原生复选框没有勾选标记（运行时不画原生复选框，之前就存在）。

**里程碑 92：色彩配置文件（SPEC-04 MUST 1、2、5）**：文档带 ICC 配置文件（`DocState.profile`，空 = 未标记，等同 PS 的“不做色彩管理”）。打开 PNG / JPEG / PSD 时读嵌入的配置文件，与工作空间（sRGB）不同就弹出 Embedded Profile Mismatch（使用嵌入的 / 转换到工作空间 / 丢弃）；Edit ▸ Assign Profile… / Convert to Profile…；新建文档可选配置文件；导出嵌入配置文件（PNG iCCP、JPEG APP2、PSD 1039），Export As 默认转换到 sRGB；置入的图像从它的配置文件转换到文档的。显示：着色器把文档值经 256 项线性表 + 3×3 矩阵 + sRGB 编码转到屏幕（CPU 显示与导航器走 Worker 的 `to_srgb`）。标签标题与 PS 一样显示 RGB/8*（非工作空间）、RGB/8#（未标记）。转换核心是 Worker 的 C++（`color_profile.cpp`）：矩阵 / TRC 配置文件，按编码域的 255 个中点阈值取整；内置 sRGB、Display P3、Adobe RGB (1998)、ProPhoto RGB 由原色写成 ICC v4。

| 检查 | 结果 |
|---|---|
| `tools/icc-check.py`：系统的 8 个 RGB 配置文件嵌入 17³ 色格，Worker 转 sRGB，对比 LittleCMS 2 | 全部最大差 1，p99 0–1，平均 ≤ 0.011 |
| 同上，对比 ColorSync（`sips --matchTo`） | 5 个最大差 1；ITU-709 / ITU-2020 / DCI(P3) 差 28 / 89 / 13：ColorSync 对这三个视频配置文件用显示 EOTF（BT.1886 等），不按配置文件里的曲线（灰 128：ColorSync 121，配置文件曲线 140；LittleCMS 与本实现一致） |
| 显示路径（keep + `to_srgb`）与转换路径 | 8 个配置文件逐像素相同 |
| 界面：sRGB 文档填 #00A651，截图 | (0,166,81) |
| Convert to Profile ▸ Display P3 | 文档值变为 (74,163,90)，屏幕 (5,165,81) = Worker 对该值的 `to_srgb`（8 位往返，近 0 处 sRGB 斜率大）；标题 RGB/8*；撤销回到 (0,166,81) |
| Assign Profile ▸ Display P3 | 文档值不变，屏幕 (0,169,70) = Worker 参考值 |
| `?cpu` 重载后 Recover | CPU 显示 (0,169,70)、RGB/8*：配置文件随 journal 恢复 |
| 单元测试 | 252 个通过（新增 12 个：解析 / 写出 / 变换对双精度参考 / 系统配置文件 / 服务层打开、导出、置入、恢复） |

未做 / 未验证：16 / 32 位（SPEC-04 MUST 4）；LUT 型（A2B0）、灰度、CMYK、Lab 配置文件只报告“不支持”并按未标记打开；渲染意图只有相对比色（矩阵型配置文件的感知意图与之相同）、没有黑场补偿；Convert 不转换图层样式与调整图层参数里的颜色；拾色器与信息面板显示文档值（与 PS 相同），色板不做色彩管理；广色域显示（P3 屏）受运行时限制只输出 sRGB（G10，平台缺口）；Embedded Profile Mismatch 对话框与 Export As 要经过原生文件面板，夜间显示器休眠无法驱动，只有 Worker 服务层测试覆盖。

**里程碑 91：滤镜 ▸ 其它 ▸ HSB/HSL**：对话框（输入模式 RGB，行序 HSB / HSL）：把每个像素的色相、饱和度、亮度（或明度）写进红、绿、蓝通道，与 Photoshop 的同名滤镜一样，常用来在通道里单独处理色相或饱和度。

| 检查 | 结果 |
|---|---|
| colors.png HSB（HUD golden） | 最大差 1、大于 1 的 0 个；截图红通道为色相渐变，右缘色相在 360° / 0° 处折回 |
| 单元测试 | 纯绿 → (85, 255, 255)，灰 128 → (0, 0, 128)；HSL 下纯绿的明度为 128 |

**里程碑 90：滤镜 ▸ 杂色 ▸ 去斑**：去斑（直接执行）：除了边缘（亮度 Sobel 幅值 / 4 ≥ 16）之外都做 3×3 二项式模糊，边缘保持锐利。Worker 和 GPU 都复用“模糊”的核代码。

| 检查 | 结果 |
|---|---|
| colors.png 加杂色后去斑（HUD golden） | 最大差 0 |
| 单元测试 | 100 灰底上 110 的淡斑被模糊成 103；100 / 220 的硬边两侧保持不变 |

**里程碑 89：滤镜 ▸ 渲染 ▸ 纤维**：对话框（差异 1–64、强度 1–64、“随机化”换种子）：在前景色和背景色之间生成竖直的纤维纹理。实现上把云彩的 8 倍频值噪声提取成共用的 `fbm_value`，纤维在横向密、纵向按强度拉长的坐标上取样，差异控制对比度；GPU 着色器同样拆出 `fbmValue`。

| 检查 | 结果 |
|---|---|
| colors.png 纤维 16 / 4（HUD golden） | 最大差 1、大于 1 的 0 个；截图为竖直黑白纤维 |
| 重构后再跑云彩 | golden 最大差 1、大于 1 的 0 个（未受影响） |
| 单元测试 | 结果与 `fibers_value` 逐像素一致；相邻像素横向变化是纵向的 2 倍以上；差异 0 被拒绝 |

**里程碑 88：滤镜 ▸ 其它 ▸ 自定**：Photoshop 的“自定”卷积：对话框里 5×5 的数字格（默认是 Photoshop 的锐化例子：中心 5、上下左右 −1）、缩放、位移；每个颜色通道 `floor(Σ k·v / 缩放 + 位移 + 0.5)`（边缘重复），alpha 不变。GPU 预览把 25 个系数放在权重缓冲区里算同一公式。

| 检查 | 结果 |
|---|---|
| colors.png 默认锐化核（HUD golden） | 最大差 0；对话框截图与 Photoshop 布局一致 |
| 单元测试 | 单位核不变；位移 +30、缩放 2 的数值；3×3 均值核在 100 / 200 竖边上得到 133 / 167；核长度不对被拒绝 |

未验证：Photoshop 的“存储 / 载入”核文件（.acf）。

**里程碑 87：滤镜 ▸ 风格化 ▸ 拼贴**：对话框（拼贴数 1–99，最大位移 1–99%，空白处填背景色）：把图像切成方块（拼贴数按短边算），每块按哈希随机位移，后面的块盖住前面的，空出来的地方是背景色。GPU 预览逐像素一致（注意 C++ `lround` 是“远离零”舍入，WGSL `round` 是“到偶数”，着色器里用 `sign · floor(|v| + 0.5)` 对齐）。

| 检查 | 结果 |
|---|---|
| colors.png 拼贴 10、10%，背景白（HUD golden） | 最大差 0；截图为错位的方块和白色缝隙 |
| 单元测试 | 每个像素要么是原图颜色要么是背景色、有缝隙且原图占多数；缺少背景色被拒绝 |

未验证：Photoshop 的“前景色 / 反选图像 / 未改变的图像”填充方式。

**里程碑 86：滤镜 ▸ 风格化 ▸ 等高线**：对话框（色阶 0–255，边缘：较低 / 较高）：每个通道在亮度跨过色阶的地方（与右侧或下方像素比较）画 0，其余为 255，得到白底上的彩色等高线。GPU 预览逐像素一致。

| 检查 | 结果 |
|---|---|
| colors.png 等高线 128、较低（HUD golden） | 最大差 0；截图为白底上的青 / 洋红 / 黄色线条 |
| 单元测试 | 50 灰底上的 200 亮条：较低只标亮条左侧的暗像素，较高只标亮条右缘的亮像素；色阶 300 被拒绝 |

**里程碑 85：滤镜 ▸ 杂色 ▸ 蒙尘与划痕**：对话框（半径 1–100、阈值 0–255 色阶）：与中间值相同的窗口中位数，但只在它与原像素相差超过阈值的通道上替换，细节（差值小于阈值）保留。Worker 复用中间值的滑动直方图；GPU 预览复用中间值的二分查找再与原像素比较。

| 检查 | 结果 |
|---|---|
| colors.png 加杂色后蒙尘与划痕 半径 1、阈值 32（HUD golden） | 最大差 0；±16 级的杂色低于阈值、基本保留 |
| 单元测试 | 灰 100 上的 255 杂点被替换为 100；差 10 的淡点在阈值 20 时保留，阈值 0 时等同中间值被去掉 |

顺带：着色器里用了保留字 `self` 导致滤镜管线编译失败（预览全透明、golden 报 255），改名后通过——WGSL 保留字要避开。

**里程碑 84：滤镜 ▸ 其它 ▸ 位移**：位移对话框（水平 / 垂直，默认为画布的一半；未定义区域：设为透明 / 重复边缘像素 / 折回），做无缝贴图的常用命令。Worker 每个画布像素取向后 (dx, dy) 处的像素；GPU 预览算同一映射，折回时请求整级页面（源像素可能来自画布任何地方）。

| 检查 | 结果 |
|---|---|
| colors.png 位移 600 / 400、折回（HUD golden） | 最大差 0；截图四个象限对调 |
| 单元测试 | 右移 20：折回时右边的红带出现在 10–19 列、绿带移到 20–29；重复时左侧 20 列为绿；透明时左侧为空；未知选项被拒绝 |

未验证：大文档（8K）上折回预览请求整级页面的显存与耗时。

**里程碑 83：滤镜 ▸ 风格化 ▸ 扩散、风**：扩散（Photoshop 的“正常”模式，直接执行）：每个像素换成 3×3 邻域里由哈希决定的一个像素。风（对话框：方法 风 / 大风，方向 从右 / 从左）：亮的像素沿风向拖出逐渐变暗的条纹（每行的条纹长度由行哈希在 50%–100% 之间变化）。两者都是确定性的，GPU 预览与 Worker 逐像素一致。

| 检查 | 结果 |
|---|---|
| colors.png 风（大风、从右）HUD golden | 最大差 0（这张平滑渐变图上条纹不明显，条纹在锐利的亮边上才看得出，由单元测试检查） |
| 扩散 HUD golden | 最大差 0 |
| 单元测试 | 白色竖条：风从左时只向右拖尾且逐渐变暗，大风从右时向左拖得更长；扩散后每个像素都是自己 3×3 邻域里的某个像素，竖条两侧边缘变得参差 |

未验证：Photoshop 风的“飓风”（Stagger）方法和扩散的变暗 / 变亮 / 各向异性模式；与 Photoshop 的逐像素对比（随机性不同）。

**里程碑 82：滤镜 ▸ 杂色 ▸ 中间值**：中间值对话框（半径 1–100 px）：每个通道取以像素为中心的 (2r+1)² 方形窗口的中位数（边缘重复），Worker 用逐行滑动的 256 格直方图，耗时与 r 成正比而不是 r²。GPU 预览对每个通道做 8 步二分查找（数窗口里 ≤ 中值的样本），半径 ≤ 5 时在第 0 级、与 Worker 一致，更大半径在更粗的一级上近似。

| 检查 | 结果 |
|---|---|
| colors.png 加杂色后中间值 2（HUD golden） | 最大差 0；截图杂色变成中间值特有的柔和斑块 |
| Worker 耗时（1200 × 800，半径 2） | 38 ms |
| 单元测试 | 每个像素每个通道与 5×5 窗口排序后的第 13 个值相同；孤立杂点被去掉；半径 0 被拒绝 |

未验证：Photoshop 的中间值用的是圆形窗口还是方形（这里是方形）；大半径预览的误差（近似，不做 golden）。

**里程碑 81：模糊 / 锐化的无对话框命令**：滤镜 ▸ 模糊 加了 平均、模糊、进一步模糊，滤镜 ▸ 锐化 加了 锐化、进一步锐化（与 Photoshop 一样直接执行）。模糊 / 进一步模糊是 3×3 / 5×5 二项式核，锐化是 `p + a(p − 3×3 模糊)`（a = 1 / 3），都在预乘像素上算；平均把选区（或画布）填成按覆盖率加权的平均色。四个核滤镜有 GPU 预览（HUD 开时先显示 300 ms 再提交并比较），平均没有预览。

| 检查 | 结果 |
|---|---|
| colors.png，HUD golden | 模糊 0、进一步模糊 1、锐化 0、进一步锐化 0（大于 1 的都是 0 个） |
| 平均 | 整张图变成一个灰色（彩色图的平均） |
| 单元测试 | 0 / 200 的竖边：模糊在两侧各扩 1 px（50、150），进一步模糊扩 2 px（13、188），锐化过冲到 250、进一步锐化截到 255，平均为 100 |

未验证：Photoshop 这些命令的确切卷积核（未公开，这里是常见的二项式核）。

**里程碑 80：滤镜 ▸ 像素化 ▸ 晶格化、点状化**：像素化子菜单现在是 晶格化 / 马赛克 / 点状化。两者都在“抖动网格”上放种子点（每格一个，位置由 PCG 哈希决定），每个像素取最近种子处的颜色：晶格化得到 Voronoi 晶块；点状化只在离种子 0.45 格以内画点，其余为背景色（不透明）。每个像素只查周围 3 × 3 格，所以 GPU 预览能逐像素复现。

| 检查 | 结果 |
|---|---|
| colors.png 晶格化 10（HUD golden） | 最大差 0 |
| 点状化 8，背景白色（HUD golden） | 最大差 0；截图为白底上的彩色圆点 |
| 单元测试 | 晶格化后每个像素等于原图在 `crystal_seed` 处的颜色；点状化的空隙为背景色、点内为种子颜色；缺少背景色 / 格子过小被拒绝 |

未验证：Photoshop 点状化的随机色彩变化；种子位置与 Photoshop 不同（算法未公开）。

**里程碑 79：滤镜 ▸ 扭曲 ▸ 波浪、水波**：扭曲子菜单加了波浪（波长、波幅，正弦 / 三角形 / 方形；一个生成器，两个方向用同一个波，边缘重复）和水波（数量、起伏、样式：围绕中心 / 从中心向外 / 水池波纹，作用在选区外接框的内切椭圆里，向边缘衰减）。两者都是 M72 的逆映射框架里的新映射，GPU 预览算同一个映射（权重缓冲区多一个类型 / 样式参数）。

| 检查 | 结果 |
|---|---|
| colors.png 波浪 40 px / 10 px 正弦（HUD golden） | 灰带边缘成正弦波；预览与提交后最大差 1、大于 1 的 0 个 |
| 水波 数量 70、起伏 5、水池波纹 | 截图为同心波纹加旋转；golden 最大差 1、大于 1 的 0 个 |
| 单元测试 | 波幅 / 数量为 0 不变；三种波形结果不同；三种水波样式结果不同、角落不变；未知波形被拒绝 |

顺带：部署时后端重启和页面重载同时发生会让状态栏显示 “worker crashed”（工作进程在重载那一刻未就绪），再次重载即恢复为 ready；不是本次改动引起的。

未验证：Photoshop 波浪的多个生成器、随机化、比例和“折回”；与 Photoshop 的逐像素对比。

**里程碑 78：滤镜 ▸ 像素化 ▸ 马赛克、风格化 ▸ 曝光过度**：马赛克对话框（单元格大小 2–200）；每个单元格（从画布左上角对齐）变为单元格内像素的预乘平均色。曝光过度（Solarize）没有对话框，把高于 127 的通道反转。GPU 预览：马赛克从金字塔中选“每格最多 16 个纹素”的最粗一级求平均（16 px 以内为第 0 级、与 Worker 一致，更大的格子是近似）；顺带修正了预览按滤镜计划请求页面——此前非模糊滤镜的计划级别不参与页面请求，大格子马赛克的预览会是空白。

| 检查 | 结果 |
|---|---|
| colors.png 马赛克 8（HUD golden） | 预览与提交后最大差 1、大于 1 的 0 个 |
| 马赛克 51 | 修正前预览全透明；修正后预览的格子布局与提交结果一致（截图）；提交结果为 51 px 色块 |
| 曝光过度（HUD golden） | 最大差 0；截图亮部反转 |
| Worker 耗时（1200 × 800） | 曝光过度 9.9 ms |
| 单元测试 | 5 px 红黑条纹做 10 px 马赛克后每格为半红；半透明格子颜色不变、alpha 减半，空格保持透明；曝光过度 200 → 55、100 不变、128 → 127；格子 1 被拒绝 |

未验证：Photoshop 其他像素化滤镜（彩色半调、晶格化、点状化等）；大格子预览与 Worker 的逐像素差（近似，不做 golden）。

**里程碑 77：替换颜色（图像 ▸ 调整）**：Photoshop 的“替换颜色”：对话框打开时单击画布吸取颜色，颜色容差控制匹配范围（与“色彩范围”同样的灰度预览，白色为被替换的部分），色相 / 饱和度 / 明度改变匹配到的像素，对话框不挡画布。Worker 的 `adjust.apply` 新增 `replace_color`：权重与色彩范围的取样颜色公式相同，结果在原色与色相 / 饱和度结果之间按权重插值（protocol §5.7）；GPU 预览在着色器里算同一公式（色相 / 饱和度提取成共用函数）。

| 检查 | 结果 |
|---|---|
| colors.png：吸取左侧红色，容差 176，色相 +140 | 红 / 橙区域变为绿 / 青，蓝色区域不变，灰度预览与之对应；确定后预览与 `layer.read` 最大差 1、大于 1 的 0 个 |
| 单元测试 | 吸取的纯红色相 +120 变纯绿、相近的红也变、远处的蓝不变、过渡区部分改变；容差 0 只改完全相同的颜色；超范围参数被拒绝 |

未验证：Photoshop 的“本地化颜色簇”、多次吸取（+ / − 吸管）、结果色块；与 Photoshop 的逐像素对比。

**里程碑 76：可选颜色（图像 ▸ 调整 / 调整图层）**：加了 Photoshop 的“可选颜色”：颜色下拉（红、黄、绿、青、蓝、洋红、白、中性色、黑）、青 / 洋红 / 黄 / 黑四个滑块（−100%..100%）和相对 / 绝对方法；既可以在图像 ▸ 调整里破坏性应用，也可以作为调整图层（属性面板里编辑）。Worker 的 `adjust.apply` / 调整图层新增 `selective_color`（protocol §5.7），GPU 预览把 36 个值放进已有的 LUT 缓冲区，在着色器里算同一个公式。

| 检查 | 结果 |
|---|---|
| colors.png，对话框：红色 青 +94%、绝对 | 预览中红色区域变暗、其他颜色不变；确定后预览与 `layer.read` 最大差 1、大于 1 的 0 个 |
| 调整图层：属性面板把红色的青和洋红调到 +83%（相对） | 偏红的混合色变暗，纯红基本不变（相对模式下纯红没有青 / 洋红油墨可放大）；Ctrl+Alt+G 合成 golden（含 1 个调整图层）最大差 0 |
| 单元测试 | 全 0 不变；红色 +100% 青：相对不变、绝对变黑，灰和蓝不受影响；中性色 +50% 黑与公式一致、纯白不算中性色；超范围参数被拒绝；调整图层合成与破坏性结果一致 |

未验证：与 Photoshop 的逐像素对比（Photoshop 的公式未公开，这里是常见的近似）；PSD 不读写可选颜色调整图层（与其他调整图层相同）。

**里程碑 75：滤镜 ▸ 渲染 ▸ 云彩 / 分层云彩**：滤镜菜单加了“渲染”子菜单。云彩用当前前景色和背景色生成随机云彩（8 个倍频的值噪声，每次新的种子），覆盖整个画布（有选区时只在选区内）；分层云彩把云彩与图层像素做差值（Photoshop 的大理石纹理做法）。和 Photoshop 一样没有对话框；HUD 开时先显示 300 ms 的 GPU 预览，再提交并逐像素比较。

| 检查 | 结果 |
|---|---|
| colors.png 上云彩（黑 / 白），HUD golden | 预览与提交后最大差 1、大于 1 的 0 个；截图为柔和的黑白云彩 |
| 再执行分层云彩 | golden 最大差 1、大于 1 的 0 个；截图出现大理石状的暗色纹路 |
| Worker 耗时（1200 × 800） | 云彩 16 ms，分层云彩 25 ms |
| 单元测试 | 结果与 `clouds_value` 逐像素一致、完全不透明、亮度跨度 > 100；同种子分层云彩把云彩抵消为黑色；选区外不变；缺少颜色参数被拒绝 |

未验证：Photoshop 的云彩算法未公开，图案只是外观接近；⌥ 键“更强烈的云彩”未做；图层像素以外的空白区域的预览只覆盖可见区域。

**里程碑 74：图层组蒙版**：图层组现在可以加蒙版（图层 ▸ 图层蒙版、图层面板按钮与右键菜单），与 Photoshop 一样一次隐藏组里的全部内容：Worker 在组结束时把组的不透明度乘以蒙版值（隔离组按混合模式合成，穿透组与下方混合），GPU 显示程序的组结束项带上组的蒙版并在着色器里做同样的运算。组蒙版可以用画笔等绘制（实时预览同普通蒙版）、Shift 单击停用，移动组时蒙版跟着移动，PSD 存在文件夹记录的蒙版通道里，合并组时保留在结果图层上；组没有像素，“应用蒙版”不可用。

| 检查 | 结果 |
|---|---|
| colors.png：反相副本成组，选区后“显示选区”加组蒙版 | 只在选区矩形内看到反相内容，组行出现蒙版缩略图；Ctrl+Alt+G 合成 golden（含 1 个组）最大差 0 |
| 在组蒙版上用黑色画笔横画一笔 | 笔迹处露出背景，蒙版缩略图同步；golden 最大差 0 |
| 移动工具拖动组 | 内容和蒙版一起移动 (124, 62)；golden 最大差 0 |
| 单元测试 | 组蒙版遮住的一半露出背景、显示的一半与公式一致；滤色 50% 时蒙版乘到不透明度上；停用后整组可见；`mask.apply` 被拒绝；平移组时蒙版跟着移动；PSD 导出再打开保留蒙版且合成逐字节相同；合并组后外观不变 |

未验证：自由变换组时组蒙版不跟着变换；组蒙版的密度 / 羽化（属性面板）；嵌套组各自带蒙版只经单元测试的单层组覆盖。

**里程碑 73：图层 ▸ 合并组**：选中一个图层组时，⌘E / 图层菜单 / 图层面板右键菜单变为“合并组”。组内图层（不含隐藏的）单独合成为一个像素图层，保留组的名称、可见性、不透明度和混合模式（穿透变为正常），所以非穿透的组合并前后外观相同；穿透组里带混合模式的子图层会失去与下方图层的混合，与 Photoshop 一致。Worker 的 `layer.merge` 在目标是组且没有 `with` 时走这条路径（protocol §4）。

| 检查 | 结果 |
|---|---|
| colors.png：复制图层、反相、⌘G 成组、组设为滤色，⌘E | 图层变为 “Group 1”（像素图层，滤色）/ Background；合并前后画布截图逐像素相同（差异 0 个）；Ctrl+Alt+G 合成 golden 最大差 0 |
| 单元测试 | 滤色 40% 的组合并后合成最大差 ≤ 1，节点保留 id、名称、滤色和 0.4；穿透组合并后为正常模式且合成不变 |

未验证：组蒙版（组还不能加蒙版）；带图层样式的子图层在组合并中的效果只经过已有的合并路径，未单独截图。

**里程碑 72：滤镜 ▸ 扭曲**：滤镜菜单加了“扭曲”子菜单：挤压、极坐标、波纹、球面化、旋转扭曲，和 Photoshop 一样作用在选区外接框（没有选区时为整个画布）内的内切椭圆上（极坐标和波纹作用于整个框）。Worker 的 `filter.apply` 新增 5 种 kind（protocol §5.11），对每个像素算源点再做预乘双线性采样；页面预览在 GPU 滤镜着色器里算同一个映射，参数借用权重缓冲区传递，uniform 布局不变。

| 检查 | 结果 |
|---|---|
| colors.png（1200 × 800），HUD 开，确定后预览与 `layer.read` 逐像素比较 | 旋转扭曲 914°、挤压 50%、球面化 100%、极坐标（平面→极坐标）最大差 1、大于 1 的 0 个；波纹 100% 中最大差 0 |
| 截图 | 旋转扭曲在内切椭圆内成螺旋，四角不变；极坐标把图像绕中心卷起；波纹让灰带边缘成规则波浪 |
| 497 × 373 矩形选区内旋转扭曲 | 螺旋以选区中心为中心，选区外像素不变；预览与提交后形状一致 |
| Worker 耗时 | 旋转扭曲 1200 × 800：10.5 ms |
| 单元测试 | 参数为 0 时不变；旋转扭曲中心与外缘像素不动、中间半径改变；两种极坐标结果不同；选区外不变；挤压数量 2 被拒绝 |

未验证：与 Photoshop 的逐像素对比（Photoshop 的映射未公开，这里是常见的公式）；波纹的“大小”只有三档波长，Photoshop 的波纹还带有随机扰动；切变、波浪、水波、置换等其余扭曲滤镜未做。

**里程碑 71：图像 ▸ 复制**：图像菜单的“复制…”把当前文档复制成新标签页（名称 “<原名> copy”）。Worker 新方法 `document.duplicate`：复制当前文档状态（图层、蒙版、样式、通道、路径、选区；瓦片写时复制共享），历史从新开始，并像新建文档一样写入日志（崩溃后可恢复）。

| 检查 | 结果 |
|---|---|
| colors.png 加一层并反相后复制 | 新标签 “colors copy”，图层 “Background copy / Background”，历史只有快照；对副本 Ctrl+Alt+G 最大差 0 |
| 单元测试 | 新 id、名称、两层、合成与原文档逐字节相同；改副本不影响原文档；副本历史只有 1 条 |

未验证：Photoshop 的“复制图像”对话框（改名、“仅复制合并的图层”）；内存（瓦片共享，改动后才各自分配）。

**里程碑 70：背景橡皮擦工具（E 组）**：橡皮擦组现在与 Photoshop 一样是 橡皮擦 / 背景橡皮擦 / 魔术橡皮擦。背景橡皮擦用橡皮擦的大小与硬度，选项有取样（连续 / 一次）、限制（连续 / 不连续）、容差（默认 50%）、保护前景色。Worker 新操作 `pixels.background_erase` 按笔触顺序从笔画前的图层取样，在笔刷内擦掉容差内的颜色（连续时只擦与中心相连的部分），只改 alpha；页面拖动时每 120 ms 重发整段笔画并 amend，一笔只留一个历史步骤。

| 检查 | 结果 |
|---|---|
| colors.png 副本（隐藏背景），40 px 沿浅色带划过 | 浅色像素被擦成透明，到下方饱和色的分界处停住（截图）；历史 “Background Eraser”；Ctrl+Alt+G 最大差 0 |
| 单元测试 | 一次取样（白）时擦白留红；连续取样时红也被擦；保护前景色（红）时红保留 |

未验证：拖动中的预览来自 Worker 往返（每 120 ms 一次），没有 GPU 即时预览；“查找边缘”限制。

**里程碑 69：颜色取样器工具（I 组）**：吸管组加了颜色取样器：单击放置取样点（最多 4 个，画布上画 Photoshop 的带编号靶标），⌥ 单击删除最近的一个，选项栏有“全部清除”；信息面板列出每个取样点的 RGB，文档改动后重读，放第一个取样点时自动打开信息面板。

| 检查 | 结果 |
|---|---|
| colors.png 放两个取样点 | 画布上 1 号靶标（截图）；信息面板 #2 为 R 43 G 103 B 212，与 png.py 读原图 (729, 534) 一致 |

未验证：拖动移动取样点；取样大小（3×3 平均等）。

**里程碑 68：标尺工具与拉直图层（I 组）**：吸管组加了标尺工具（⇧I 切换）。拖出测量线（⇧ 约束到 45° 的倍数），线两端画 Photoshop 的十字；选项栏显示 X、Y、W、H、A（逆时针为正）、L1，以及“拉直图层”和“清除”。拉直图层把当前图层绕画布中心旋转，使测量线变水平（超过 45° 时变垂直），走已有的双三次 `layer.transform`。

| 检查 | 结果 |
|---|---|
| colors.png 复制图层，量一条向右下倾斜的线 | 选项栏 “X 232.3 Y 223.6 W 496.9 H 49.7 A −5.7° L1 499.4” |
| 拉直图层 | 副本逆时针转 5.7°，四角露出下面的背景（截图）；历史 “Straighten Layer”；Ctrl+Alt+G 最大差 0 |

未验证：Photoshop 新版拉直后自动裁剪画布的行为（这里只转图层）；量角器模式（Option 拖第二条线）；“使用测量比例”。

**里程碑 67：快速选择工具（protocol §5.6，W 组）**：魔棒组前加了快速选择（Photoshop 的顺序），大小即画笔大小（`[` `]` 可调，光标为圆），选项有新建 / 添加 / 减去、对所有图层取样；第一笔用“新建”后自动切到“添加”，⌥ 减去、⇧ 添加。Worker 新操作 `selection.quick`：笔刷下的像素作种子，种子颜色量化到 16³ 网格并膨胀一格作为颜色模型（可以容纳多种颜色），再从种子按 4 邻接扩散到颜色在模型内且边缘强度（Sobel/4）低于 48 的像素。页面拖动时每 120 ms 把整段笔画发一次，第一次是新的历史步骤，之后 amend，所以一笔只留一个 “Quick Selection”。

| 检查 | 结果 |
|---|---|
| 白底上的黑色椭圆，在椭圆内拖一小段 | 第一版限定在笔画外扩 4 倍笔刷大小的范围内，选区成了椭圆里的矩形（截图）；改为画布 ≤4096² 时全图扩散后，蚂蚁线贴着椭圆边缘（截图）；Worker 每次约 5 ms（1920×1080）；历史只有一个 “Quick Selection” |
| 单元测试 | 红色半边整片被选、停在蓝色处；画蓝色添加、⌥ 减去；均匀区域整片被选 |

未验证：与 Photoshop 图割结果的差异（纹理、渐变区域可能扩散不同）；“增强边缘”；8K 以上文档上每次重算的耗时。

**里程碑 66：直方图面板**：窗口 ▸ 直方图（默认关闭）。通道可选 RGB、红、绿、蓝、明度、颜色（三色叠加）；统计显示平均值、标准差、中间值、像素数。数据取 Worker 合成里不超过约 100 万像素的级别（级别大于 0 时像 Photoshop 一样注明“高速缓存级别”），文档改动后 400 ms 重算。

| 检查 | 结果 |
|---|---|
| colors.png（1200×800） | 面板截图；平均值 127.37、像素 960 000，与用 png.py 从原图独立计算的明度平均值 127.37、像素数一致 |

未验证：来源切换到“选中的图层 / 调整复合”；Photoshop 的 RGB 平均值算法细节（这里 RGB 的统计用明度）。

**里程碑 65：信息面板（F8）**：窗口 ▸ 信息（F8，默认关闭）。显示指针处合成的 8 位 RGB（与十六进制，60 ms 去抖后向 Worker 取 1×1 合成）、X / Y、选区宽高、文档尺寸；有透明时附带 alpha。指针位置由视口发布到一个小的订阅模块（core/pointer.ts）。

| 检查 | 结果 |
|---|---|
| colors.png，指针在 (244, 229) | 面板显示 R 206 G 255 B 31（#ceff1f）；用 png.py 读原图同一像素为 (206, 255, 31) |

未验证：CMYK 与第二取样点（Photoshop 的颜色取样器）；面板选项。

**里程碑 64：导航器面板**：窗口 ▸ 导航器（默认关闭，与 Photoshop 的“基本功能”工作区相同），停靠在面板栏顶部。缩略图取 Worker 合成的较粗级别（最多第 4 级，画到 ≤220×150 的画布里），文档改动后 300 ms 重读；红框是当前视图在缩略图上的范围（按平移 / 缩放每 100 ms 跟随）；点击或拖动缩略图把视图中心移过去；下方是百分比和对数缩放滑块（1%–3200%）。

| 检查 | 结果 |
|---|---|
| photo-8k.jpg（8192²），⌘1 后打开导航器 | 缩略图与中心处的红框（截图） |
| 点击缩略图 70% / 70% 处 | 视图滚到 x≈6000–7000、y≈5400–6000（标尺），红框随之移动（截图） |

未验证：缩略图在每次改动后整体重读（大文档上频繁编辑时的开销）；面板菜单项（面板选项）。

**里程碑 63：定义图案与图案填充（protocol §5.1）**：编辑菜单加了 定义图案…（取矩形选区——或整个画布——内的合成），填充对话框的内容加了“图案”和图案选取器（四个内置图案：棋盘、斜线、圆点、砖墙，加上定义的图案）。与 Photoshop 一样图案是预设而不是文档内容：页面保存图案库，填充时把图案块作为二进制随 `fill.pattern` 操作发送，Worker 从画布原点平铺并在选区内合成。

| 检查 | 结果 |
|---|---|
| 新文档 → ⇧F5 → 图案 → 砖墙 | 对话框截图（四个色块）；整幅铺满砖墙；Ctrl+Alt+G 最大差 0（2 073 600 像素） |
| 矩形选框 → 定义图案 | 图案库多出 “Pattern 5 (73 × 54)” |
| 单元测试 | 2×2 棋盘从原点平铺；选区内 50% 叠在白色上；尺寸与二进制不符时拒绝 |

未验证：图案叠加样式、图案填充图层、图案图章、油漆桶的图案源；图案库不跨会话保存。

**里程碑 62：编辑 ▸ 渐隐（Fade，protocol §5.15）**：编辑菜单的“渐隐 <上一步名称>…”（⇧⌘F），对话框有不透明度、模式和预览。Worker 新操作 `history.fade` 按步号从历史记录里取该步前后的图层像素：正常模式为预乘线性混合（渐隐一次擦除就是擦一半），其它模式为把结果按该模式与不透明度叠在之前的像素上。预览通过提交 + amend：每次都从同一对前后状态计算，对话框最后只留下一个 “Fade …” 历史步骤，取消时撤销它。

| 检查 | 结果 |
|---|---|
| colors.png 反相 → ⇧⌘F，不透明度 50% | 预览时整幅变为中灰（反相与原图各半，截图）；确定后历史 “Invert / Fade Invert”；Ctrl+Alt+G 最大差 0 |
| 单元测试 | 50% 正常为中灰；amend 再预览 25% 时从原来的前后状态算（164）；正片叠底 100% 为 200×55/255；步号 0 被拒绝 |

未验证：渐隐画笔笔画、滤镜之外的结构性操作（新建 / 删除图层等会被拒绝）；Photoshop 只允许紧接在操作之后渐隐，这里菜单项在上一步不是渐隐时都可用。

**里程碑 61：选择 ▸ 扩大选取 / 选取相似（protocol §5.6）**：选择菜单在修改之后加了 扩大选取、选取相似，容差与“对所有图层取样”取魔棒的设置。Worker 新操作 `selection.grow`：把选中像素（覆盖 ≥128）的颜色记在 256³ 位表里，再沿三个通道各做一次宽度为容差的滑动最大值（与魔棒的逐通道容差一致），alpha 用选中像素的范围加容差；扩大选取从选区出发按 4 邻接扩散，选取相似取全图。

| 检查 | 结果 |
|---|---|
| colors.png 在浅色带画小矩形选框 → 选取相似 | 选区扩展为浅色带上容差内的一段（截图）；历史 “Similar” |
| 单元测试 | 扩大选取覆盖连通的红色半边、不含孤立的同色块与蓝色；选取相似包含孤立红块；容差 5 时不含；无选区时拒绝 |

未验证：大图上的耗时（8K 时要整图读两遍并保存每像素一个字节）；与 Photoshop 判定颜色范围的细节差异。

**里程碑 60：网格与对齐网格**：视图菜单加了 网格（⌘'）与 对齐网格。网格按 Photoshop 默认样式画在画布上：每 100 px 一条灰色实线、4 个细分（虚线，缩得太小时省略），只覆盖画布；对齐沿用参考线的对齐路径，网格可见且“对齐网格”开启时，最近的网格线或细分线加入对齐目标。

| 检查 | 结果 |
|---|---|
| 新文档 1920×1080，⌘' | 网格截图（实线 + 虚线细分） |
| 同一笔矩形选框后裁剪 | 网格开：400×275（25 px 细分的整数倍）；网格关：409×271 |

未验证：首选项里修改网格间距 / 细分 / 颜色（目前固定 100 px / 4）；网格只在页面上，PSD 不保存。

**里程碑 59：剪贴蒙版（protocol §6）**：图层 ▸ 创建 / 释放剪贴蒙版（⌥⌘G）。被剪贴的图层在图层面板里缩进并带 ↳，基底图层名加下划线（与 Photoshop 相同）。合成规则在 Worker 的 composite_program 与页面的 displayProgram 里一致：基底和其上连续的被剪贴图层组成一个隔离组，组用基底的模式和不透明度合成到下方；组内基底按正常 100% 画，被剪贴图层的每个条目（像素与效果）按 source-atop 混合——当作组内已有内容不透明来混色，组的 alpha 不变，所以只在基底有像素处可见。基底隐藏时被剪贴图层也隐藏；组不能被剪贴（可以作基底）。PSD 读入不再报“剪贴蒙版被忽略”，导出也写剪贴标志。

| 检查 | 结果 |
|---|---|
| colors.png：椭圆 “Layer 1”，其上背景副本反相后 ⌥⌘G | 反相只出现在椭圆内，外面是原图（截图）；面板 ↳ 与下划线；历史 “Create Clipping Mask”；Ctrl+Alt+G 最大差 0 |
| PSD 往返（tools/psd-check.py，20 个系统 PSD） | 20/20 |
| 单元测试 | 剪贴蓝色只在基底内；基底 50% 不透明度作用于整组；组内正片叠底基于基底颜色；基底隐藏时剪贴层隐藏；释放后全画布可见；组被剪贴时拒绝；PSD 读入保留剪贴标志 |

随后补上：向下合并被剪贴的图层时按 source-atop 合并进基底（合并前后合成逐字节相同，基底外仍透明）。

未验证：Option 点击两图层之间创建剪贴；“将剪贴图层混合成组”等高级混合选项。

**里程碑 58：图层样式“光泽”（Satin，protocol §5.12）**：图层样式对话框在内发光后加了光泽页（混合模式、颜色、不透明度、角度、距离、大小、反相，默认与 Photoshop 相同：黑色、正片叠底、50%、19°、11、14、反相）。Worker 用内阴影的“边缘光”工具取两份沿角度相反偏移的模糊外部，取差（默认反相）再乘以图层 alpha，作为 `satin` 效果通道；合成顺序在叠加之后、内发光之前，合并图层时同样烘焙。页面把它当作 `<id>::satin` 伪图层显示。

| 检查 | 结果 |
|---|---|
| colors.png 椭圆选区 → 通过拷贝的图层，背景隐藏，应用默认光泽 | 对话框截图；椭圆内整体被正片叠底压暗、沿 19° 方向的边缘出现亮带；Ctrl+Alt+G 最大差 1 |
| 单元测试 | 反相时中心满覆盖、沿偏移方向的边缘弱、垂直方向的边缘较强、外部为 0；不反相时相反；JSON 回读 |

未验证：等高线（Contour）与消除锯齿选项；PSD 中光泽效果的读写。

**里程碑 57：笔尖角度、圆度、间距（protocol §5）**：选项栏的笔刷预览变成 Photoshop 的“画笔预设”选取器：点开有笔尖预览、大小、硬度、角度、圆度，以及（Photoshop 放在画笔设置面板里的）间距；预览按钮本身也画出当前笔尖。Worker 与 GPU 的盖印都在笔尖坐标系里算椭圆距离（同一公式），画笔、橡皮、仿制、历史记录画笔、减淡组、模糊 / 锐化和修复画笔都用它；涂抹保持圆形。间距按笔尖短轴（大小 × 圆度）计算——按直径算时 20% 圆度的扁笔在 25% 间距下会断成一节一节。

| 检查 | 结果 |
|---|---|
| 新文档，90 px、角度 46°、圆度 20% | 选取器截图里笔尖为斜椭圆；书法笔画随方向粗细变化（截图）；每笔 GPU 与 Worker golden 最大差 0 |
| 间距按直径（第一次）对按短轴（修正后） | 前者在笔画与笔尖短轴垂直处出现分离的椭圆；后者连续 |
| 单元测试 | 水平椭圆沿长轴 15 px 内、横向 3 px 内上色，8 px 外不上色；转 90° 后反过来；圆度 0 被拒绝 |

光标随后也改成笔尖轮廓（显示着色器里用椭圆距离除以梯度，线宽均匀；截图核实为 46° 的细椭圆）。

未验证：画笔设置面板的其它项（散布、形状动态等）；数位板压力。

**里程碑 56：魔术橡皮擦（protocol §5.1，E 组）**：橡皮擦组加了魔术橡皮擦（⇧E 切换），选项栏有容差、消除锯齿、连续、对所有图层取样、不透明度。Worker 新操作 `pixels.magic_erase`：用油漆桶的区域查找得到区域，按不透明度擦除（只改 alpha），消除锯齿时边缘取 3×3 平均覆盖率；选区限制范围，锁定透明像素时拒绝。在背景图层上，与 Photoshop 一样先把它变成 “Layer 0”（同一个事务）。

| 检查 | 结果 |
|---|---|
| colors.png 点左上暗区（容差 32） | 该区域变透明（截图）；图层改名 “Layer 0”；历史 “Magic Eraser”；Ctrl+Alt+G 最大差 0 |
| 单元测试 | 连通区域（含容差内的 245）被擦、其它保留；50% 不透明度 + 消除锯齿时边缘 alpha 170 / 213（6/9 与 3/9 覆盖）；锁定透明像素时拒绝 |

未验证：背景橡皮擦工具（另一个 E 组工具）未做；擦除没有本地预览，等 Worker 回传（与油漆桶相同）。

**里程碑 55：自动色调 / 自动对比度 / 自动颜色 / 色调均化（protocol §5.7）**：图像菜单按 Photoshop 的位置加了 自动色调（⇧⌘L）、自动对比度（⌥⇧⌘L）、自动颜色（⇧⌘B），调整子菜单加了 色调均化；都没有对话框，直接执行。Worker 新操作 `adjust.auto`：先统计选区内非透明像素的每通道直方图（按 16 行分块并行），再按 0.1% 裁切点生成每通道的查找表。

| 检查 | 结果（photo-8k.jpg，8192²，8% 显示） |
|---|---|
| 四个命令依次执行 | 历史 “Auto Tone / Auto Contrast / Auto Color / Equalize”；Worker 122 / 81 / 378 / 175 ms（直方图并行前 166 / 121 / 300 / 207 ms，自动颜色两次测量波动大） |
| Ctrl+Alt+G | 修复前：未改动的 8K 文档就报最大差 16——golden 在 0 级合成时，缺 0 级页面的地方着色器退回粗一级，比较的是模糊数据；现在先加载该块的 0 级页面（单独提交），新打开与四个命令之后都是 0（67 108 864 像素） |
| 单元测试 | 由直方图生成的表（每通道拉伸、共用范围、均化）；操作层面暗淡图层拉满、自动对比度保持中间值的位置、错误的 mode 被拒绝 |

未验证：自动颜色与 Photoshop 的“查找深色与浅色 + 对齐中性中间调”算法不同（这里是每通道拉伸 + 均值对齐的伽马）；自动选项对话框。

**里程碑 54：历史记录画笔（protocol §5，Y）**：工具栏在仿制图章后加了历史记录画笔，选项与画笔相同；历史记录面板每行左侧多了 Photoshop 的“源”方框，点它设置画笔的源（默认是打开时的快照）。Worker 的 stroke.apply 新增 `tool: "history"`，按 `source_step` 从历史记录里取该图层当时的像素（历史条目本来就保存着写时复制的前后状态），像无偏移的仿制图章那样画；`layer.read` 也接受 `step`。页面把源当作伪图层 `<id>@<step>@<条目 id>` 放进 GPU 图集（条目 id 防止撤销后再操作时同一步号指向不同状态），拖动时合成着色器从它取样实时预览，松手后本地烘焙（与仿制图章同一路径）再由 Worker 计算。

| 检查 | 结果 |
|---|---|
| colors.png 反相后，用快照作源画一笔 125 px 的波浪 | 笔画处恢复原图颜色（截图）；拖动中与提交后截图只有 10 个像素差 1；本笔 GPU 烘焙与 Worker golden 最大差 1；Ctrl+Alt+G 最大差 0 |
| 修复前 | 拖动中看不到预览、烘焙也没画上：新分配的图集槽位的页面默认是“空”而不是“缺失”，所以源从未加载；现在创建伪图层时先标记缺失 |
| 单元测试 | 从第 1 步（红）和快照（白）取源；`layer.read` 按步读取；超过当前步、该步不存在的图层被拒绝 |

未验证：历史记录艺术画笔；源步骤在撤销后被新操作截掉时，页面回退到快照（未在应用里点验）。

**里程碑 53：照片滤镜、通道混合器（protocol §5.7）**：图像 ▸ 调整 和 图层 ▸ 新建调整图层 都按 Photoshop 的位置加了 照片滤镜…、通道混合器…。照片滤镜有 Photoshop 的 20 个预设（加温滤镜 (85) 等，带颜色块）、浓度、保留明度；通道混合器有输出通道、红 / 绿 / 蓝 / 常数、单色（Gray，起始 40/40/20）和“总计”提示（不等于 100% 时变黄）。Worker 在 AdjustMap 里逐像素计算（破坏性调整与调整图层共用）；GPU 的 adjustRgb 加了两种，通道混合器的 12 个权重放在 LUT 缓冲区。

| 检查 | 结果 |
|---|---|
| colors.png，照片滤镜默认值（加温 85、25%、保留明度） | 对话框截图；预览与 Worker golden 最大差 1 |
| 通道混合器调整图层，属性面板勾单色 | 画面变灰（截图）；历史 “New / Modify Channel Mixer Layer”；Ctrl+Alt+G（含 1 个调整图层）最大差 0 |
| 单元测试 | 红蓝互换、常数、单色、照片滤镜 100% 红（不保留明度时等于相乘）、保留明度时灰色亮度不变；两种都加入了调整图层 AdjustMap 与参考实现逐像素比较 |

未验证：可选颜色、颜色查找等其余调整；照片滤镜的自定义颜色（选项里只有预设，自定义值只能来自已有图层参数）；PSD 中这两种调整图层的读写。

**里程碑 52：高反差保留、最小值 / 最大值、浮雕、查找边缘（protocol §5.11）**：滤镜菜单按 Photoshop 的顺序排成 模糊 / 杂色 / 锐化 / 风格化 / 其它，新增 风格化 ▸ 浮雕…（角度、高度、数量）、查找边缘（无对话框，直接执行），其它 ▸ 高反差保留…、最大值…、最小值…（半径，保留方形）。Worker：高反差保留沿用 USM 的模糊路径（128 + 细节）；最小 / 最大值可分离地做 van Herk / Gil-Werman 滑动极值（与半径无关，每像素 O(1)），透明样本的颜色不参与；浮雕、查找边缘是小邻域运算。预览：浮雕、查找边缘在滤镜 finish pass 里用量化后的直通颜色复算；最小 / 最大值新增一个可分离的 extreme pass。

| 检查 | 结果（colors.png 1200×800，HUD 开启，每个滤镜记录预览与 Worker 的 golden） |
|---|---|
| 浮雕（135°、3 px、100%） | golden 最大差 1 |
| 最大值 / 最小值（1 px） | golden 最大差 0 / 0 |
| 高反差保留（4 px；10 px 时预览在粗一级上算，不比） | golden 最大差 1 |
| 查找边缘 | 平滑渐变处近白，y = 400 硬边成一条暗线（截图） |
| 提交后 Ctrl+Alt+G | 整体合成最大差 0；Worker 每个滤镜 5–10 ms |
| 单元测试 | 最小 / 最大值与朴素窗口逐像素比较（含透明、半径 1 / 3）；高反差保留平坦处 128、边缘两侧分开；查找边缘、浮雕的边缘取值；最大值扩张透明图层上的红方块且颜色仍为红；参数越界拒绝 |

未验证：中间值（Median）、马赛克等需要大窗口的滤镜没有做；最小 / 最大值的“保留圆度”；查找边缘无预览（与 Photoshop 一样直接执行）。

**里程碑 51：斜切 / 扭曲 / 透视（protocol §5.5）**：编辑 ▸ 变换 子菜单加了缩放、旋转、斜切、扭曲、透视。自由变换框可以变成任意四边形：扭曲自由移动角点；透视拖角点时，同一条边上的另一个角点反向等量移动（梯形）；斜切让边沿自身方向滑动（保持平行四边形，仍是仿射矩阵）；与 Photoshop 一样，自由变换里按住 ⌘ 拖角点是扭曲、拖边是斜切。框是平行四边形时页面仍发 6 个数，否则发 3×3 单应矩阵；Worker 按逐像素精确逆映射重采样，缩小时的滤波加宽取每个 32 px 块中心处逆映射的雅可比，地平线（w ≤ 0）之后不画；图层蒙版同样变换。GPU 预览在合成着色器里做同样的除法（图层元数据多了两个透视系数）。有选区时只能斜切（扭曲、透视只作用于整个图层，Worker 拒绝）。

| 检查 | 结果 |
|---|---|
| colors.png 复制图层，透视，左上角右拖 200 px | 上边对称收窄成梯形（截图）；历史 “Perspective”；Worker 5 ms；提交后 Ctrl+Alt+G 整体合成最大差 0 |
| 预览（双线性）对提交（双三次） | 远离硬边处最大差 1；y = 400 硬边附近最大差 13（双三次的过冲，与仿射自由变换相同） |
| 自由变换里 ⌘ 拖右下角 | 角点自由移动（扭曲），框跟随四边形；预览与提交最大差 1；历史 “Free Transform” |
| 单元测试 | 仿射矩阵写成 3×3 时与仿射路径逐像素差 ≤ 1（放大 / 缩小 × 三种插值）；正方形到梯形的覆盖与边界；跨地平线的映射；操作层面带蒙版的透视、选区下拒绝、奇异矩阵拒绝 |

未验证：变换选区（Transform Selection）与选区内像素的扭曲 / 透视；数值输入框对四边形的显示（选项栏仍显示原来的 X / Y / W / H）；变形（Warp）。

**里程碑 50：涂抹工具（protocol §5）**：模糊组第三个工具（手指图标），选项栏有强度（默认 50%）和“手指绘画”（先用前景色）。涂抹必须按笔触顺序逐个处理：笔刷大小的缓冲区在每个位置先拾取（accum = accum·S + c·(1−S)），再按覆盖率贴回，颜色就沿笔画被拖开。Worker 逐笔触计算；页面在 GPU 上每个笔触一次“复制笔触框 → 计算着色器写图层图集”，拖动时实时显示，松手后 Worker 的结果替换预览（与修复画笔一样走非本地提交）。缩小显示时笔刷下的全分辨率页面不在显存里，预览会在该笔触处停下、加载页面后按顺序继续。笔触间距用笔刷的 5%（25% 时有明显台阶），并把强度换算成每个笔触的拾取率，使涂抹长度不随间距变化。

| 检查 | 结果 |
|---|---|
| colors.png，30 px 涂抹从亮区向下拖过 y = 400 的硬边 | 青色被平滑地拖进下方（截图）；拖动中截图与提交后截图逐像素相同（差 0） |
| 8K 照片（8% 显示），225 px 涂抹 | 修复前：拖动中看不到涂抹，松手后才出现（全分辨率页面未加载）；修复后拖动中即可见，与提交结果最大差 1 |
| 性能（`editor-bench --loop smudge`，8192²，225 px、292 个笔触；火焰图 `tools/flame-native.sh`） | 单线程 47.0 ms：89% 像素循环、6% 每笔触每瓦片的 `Raster::finish`、4% 反复清零新瓦片。改为瓦片在整笔结束时只 finish 一次、每个笔触的行分块并行后 25.5 ms；剩下的主要是每个笔触一次线程池唤醒（每笔触只有约 5 万像素） |
| 单元测试 | 强度 1 时红色原样拖进蓝色 15 px、强度 0 逐字节不变、50% 沿笔画衰减、手指绘画先画绿色、选区限制贴回、蒙版上拒绝 |

未验证：“对所有图层取样”（灰显）；数位板压力；跨多个笔触的波前并行（可进一步降低 Worker 耗时，但预览已在 GPU 上实时完成，Worker 结果在松手后才需要）。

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
- 移动图层和自由变换保留画布外像素（里程碑 170），但图层蒙版、带选区移动的像素仍会丢掉画布外的部分；选区自由变换时图层蒙版不跟着变；蒙版不能与图层取消链接。
- 参考线不进历史、不存 PSD、不随恢复；没有智能参考线和网格。
- 钢笔没有自由钢笔和橡皮筋模式，没有自定形状、图案填充图层；形状图层只有矩形、圆角矩形、椭圆，没有描边属性（可以用图层样式的描边）、不能旋转（需先栅格化）、PSD 里存成像素；图层样式有投影、外发光、内阴影、内发光、斜面和浮雕、描边、颜色叠加、渐变叠加（两色、线性 / 径向；斜面浮雕只有“平滑”方法、没有光泽等高线 / 纹理；没有光泽、图案叠加，渐变编辑器只有起止两色），组和调整图层不能加样式，PSD 不读写样式（`lfx2`），没有“效果”子列表和单个效果的眼睛开关，样式参数不能在画布上拖动调整；调整图层不能向下合并，PSD 里的调整图层读写都没做（打开时报告丢失，保存时不写、效果留在合成图里），Properties 里没有直方图；组蒙版不随自由变换（只随移动），收起状态不进文档；文字只有点文字（无段落文字、字符 / 段落面板）。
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

