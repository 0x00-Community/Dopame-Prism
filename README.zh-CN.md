<p align="center">
  <img src="docs/readme/poster.zh-CN.png" alt="Dopame Prism 海报：透视里的标题立在玻璃棱镜后面，棱镜把一束光分成光谱，四个实测数字在玻璃面板上，在 Dopame Prism 里做的" width="100%">
</p>

<p align="center">
  <b>Dopame OS 上的 Photoshop 级图像编辑器。</b><br>
  预览在 GPU 上画，结果由 C++ Worker 算，两边逐像素核对。
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-macOS%20%7C%20Linux-0b1328?style=flat-square&labelColor=070b16" alt="platform: macOS | Linux">
  <img src="https://img.shields.io/badge/C%2B%2B-17-38e4ff?style=flat-square&labelColor=070b16" alt="C++17">
  <img src="https://img.shields.io/badge/TypeScript-strict-38e4ff?style=flat-square&labelColor=070b16" alt="TypeScript">
  <img src="https://img.shields.io/badge/WebGPU-WGSL-8c63ff?style=flat-square&labelColor=070b16" alt="WebGPU">
  <img src="https://img.shields.io/badge/tests-636%20native%20%2B%20280%20page-38e4ff?style=flat-square&labelColor=070b16" alt="tests: 636 native + 280 page passing">
  <img src="https://img.shields.io/badge/license-proprietary-5f6f92?style=flat-square&labelColor=070b16" alt="license: proprietary">
</p>

<p align="center">
  <a href="#亮点">亮点</a> ·
  <a href="#和-photocraft-比">对比</a> ·
  <a href="#架构">架构</a> ·
  <a href="#构建与运行">构建</a> ·
  <a href="#文档">文档</a> ·
  <a href="README.md">English</a>
</p>

<p align="center"><sub>
  上面的海报是在 Dopame Prism 里只用键盘和鼠标输入做的。
  分层源文件：<a href="docs/readme/poster/poster.psd.zip">poster.psd</a>（顶层 36 个组和图层） ·
  <a href="docs/readme/poster/layers.jpg">在编辑器里重新打开的样子</a> ·
  <a href="#用-dopame-prism-做的">制作过程</a>
</sub></p>

> 状态：开发中，私有仓库。里程碑记到 M386（[docs/milestones.md](docs/milestones.md)）。每次提交前 `bun run check` 8 步全过。

## 亮点

下面的动图都录自真实运行的编辑器：Dopame 运行时 `acdev`，Apple M4 16 GB。输入只用 `acdev input`，画面是 `acdev shot` 的截图。

<table>
  <tr>
    <td width="50%" valign="top">
      <b>60 层文档里拖动不透明度</b><br>
      3840 × 2160、60 层的文档，拖顶层的不透明度。当前视口里活动图层以下的部分已经缓存，这段录像里 GPU 每帧 8.5 ms（p50）；关掉缓存（<code>?prefix=0</code>）同样的拖动每帧 155 ms。录的时候机器上还跑着别的任务；M370 在较空闲时测得 5.6 ms。<br><br>
      <img src="docs/readme/layers-60.gif" alt="在 60 层 4K 文档里拖动顶层不透明度">
    </td>
    <td width="50%" valign="top">
      <b>Worker 崩溃与恢复</b><br>
      画三笔，然后在终端里对 C++ Worker 执行 <code>kill -9</code>。Backend 重新拉起它，Worker 按日志重建文档，2.4 s 后页面回到最后一步，接着就能继续画。<br><br>
      <img src="docs/readme/crash-recovery.gif" alt="编辑中途杀掉 editor-worker，文档恢复">
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <b>打开大 PSD</b><br>
      8192 × 8192、8 层的 PSD（文件 1.55 GB）。通道按 256 行的条带直接解码进瓦片，这段录像里 Worker 的 footprint 峰值 1.86 GB。改成条带解码（M369）之前，同样尺寸和层数的文件峰值 5.3 GB。<br><br>
      <img src="docs/readme/big-psd.gif" alt="打开 8192 × 8192、8 层 PSD，同时显示 Worker 内存">
    </td>
    <td width="50%" valign="top">
      <b>应用内的像素核对</b><br>
      在海报文档上画两笔，每一笔的 GPU 预览都和 Worker 的结果比较（最大差 0 和 1）。再按 Ctrl+Alt+G 比较整幅 GPU 合成和 Worker 合成：2,880,000 个像素，最大差 1，没有超过 1 的。Ctrl+Alt+Shift+P 比较前缀缓存和整栈重算：最大差 0。<br><br>
      <img src="docs/readme/pixel-check.gif" alt="在海报上画笔，然后运行应用内的 GPU / Worker 像素核对">
    </td>
  </tr>
</table>

## 和 PhotoCraft 比

[PhotoCraft](https://github.com/storytold/photocraft)（Rust + egui，MIT / Apache-2.0）是我们见过最完整的开源 Photoshop 类编辑器。我们按领域读了它 `e22facf45` 的源码，没有构建运行。

它领先的地方：代码量约是我们的 6 倍（90.1 万行 Rust，15,454 个测试），68 个工具齐全，有 CMYK / Lab / 32 位文档、MCP 与 CLI、wasm 插件。这些我们还没有，或只有一部分。

我们领先的地方：

| | Dopame Prism | PhotoCraft |
|---|---|---|
| 修改 | 原子事务，带 `expected_revision` 守卫，幂等 | 设计文档里有 Op / Transaction，代码里没有；`command_batch` 不是原子的，没有 revision 守卫 |
| 预览与结果 | GPU 预览和 Worker 结果逐像素对拍（golden ≤ 1），每个 WGSL 算子都有 C++ 参考 | 两套合成器靠一句 “keep them in sync” 注释同步；部分功能整张画布退回 CPU |
| 崩溃恢复 | 日志每步 fsync（检查点用 `F_FULLFSYNC`），重开回到最后一步 | 撤销每步存一份 `Arc<Document>`，没有同等的落盘日志 |
| 交互（实测） | 3840 × 2160、60 层，拖顶层不透明度：GPU 每帧 5.6 ms，与层数无关 | 自己的记分卡：84 个性能场景 3 个达标；改属性 p95 423–535 ms，预算 10–25 ms |
| 内存 | 8192² × 8 层 PSD 打开峰值 1.8 GB（之前 5.3 GB） | — |
| 分层 | 页面 8 层，逐文件检查依赖方向和环 | 只查到 crate 一级；`engine-core` 18.8 万行，`ui-egui` 27.9 万行 |
| 文档 | 文档里写到的源码路径不存在时 `check-docs` 直接失败 | 114 个源码路径里 33 个已经找不到；自评“约 45 % 能用于真实工作” |

两边的数字不是同一台机器、同一负载，只看量级。我们也从 PhotoCraft 学了不少：快速选择的模型和常数、磁性套索的边缘特征和活线算法是移植过来的（见 [NOTICE](NOTICE)），一批门禁和测试方法也是照着它补的。

## 架构

<p align="center">
  <img src="docs/readme/architecture.zh-CN.svg" alt="Dopame Prism 架构：页面、App Backend、C++ Worker，跑在 Dopame 运行时上" width="100%">
</p>

三个进程，各管一件事：

1. **页面**（React 19 + TypeScript，跑在 Dopame 运行时的 V8 里）：Photoshop 布局的界面和 WebGPU 视口（WGSL 合成、笔迹、显示），没有 GPU 时用 CPU 显示。笔刷、拖动预览这类每帧反馈都在 GPU 上，不出进程。
2. **App Backend**（Bun）：拉起并看护 Worker，转发 `/rpc` 帧。`/agent/*` 入口已经留好，目前返回 501，等 Dopame OS 的 Agent 接口。
3. **editor-worker**（C++17）：文档只归它管。每次修改都是带 `expected_revision` 的原子事务，写进每步 fsync 的日志。每个 WGSL 算子在这里都有 CPU 参考实现。

一次编辑：页面先在 GPU 上画预览，松手时把 op 交给 Worker；Worker 在事务里算完、写日志、返回变了的矩形；页面在同一帧里换上 Worker 的像素。两边的结果由 golden 测试和 `e2e/parity.ts` 核对。

编辑器碰到平台瓶颈时，改的是运行时仓库（libacde-next、acdev-next、blitz），不在编辑器里绕。模块说明见 [docs/architecture.md](docs/architecture.md)。

## 功能

| 方面 | 已有 |
|---|---|
| 界面 | Photoshop 布局与快捷键；四档界面亮度、三档字号；按住工具键 ≥ 300 ms 的临时工具；菜单、下拉、右键菜单都能用键盘（F10 / ⌃F2）；对话框开着时仍能缩放、平移画布 |
| 绘画 | 画笔（压力、形状动态、散布、双重画笔、纹理、颜色动态、湿边）、橡皮、仿制图章、修复画笔、污点修复（含内容识别）、移除工具、渐变（Perceptual / Linear / Classic）、油漆桶；27 种混合模式；导入 `.abr` 取样笔尖 |
| 选区 | 选框、套索、磁性套索（亚像素活线）、快速选择（图割）、对象选择与选择主体（GrabCut）、选择并遮住（调整边缘、智能半径、净化颜色） |
| 图层 | 组、蒙版、剪贴、调整图层（分通道曲线 / 色阶、色相 / 饱和度六色域……）、Blend If、图层样式（等高线、杂色、渐变 / 图案描边、5 种渐变样式、5 种效果各最多 10 个实例）、智能对象、画板（裁剪、背景、导出 PNG、PSD 往返） |
| 形状与路径 | 矩形、圆角矩形、椭圆、三角形（圆角）、多边形、直线、自定形状；钢笔与曲率钢笔 |
| 文字 | Worker 里用 HarfBuzz + FreeType 排版；逐字符样式；中日韩断行；竖排文字工具和竖排文字蒙版（HarfBuzz 竖排整形、直排内横排、标准竖排罗马字对齐）；PSD 文字图层往返，竖排也一样 |
| 文件 | PSD / PSB 读写（未知块原样写回；智能对象、文字、图层样式往返），按条带流式解码；⌘S 写回文档原来的文件；PNG、JPEG（EXIF 方向）；导出 PDF |
| 色彩 | CMYK 软校样：视图 ▸ 校样设置，用系统里的 CMYK 配置文件；校样颜色（⌘Y）走 Worker 里 Little CMS 生成的 33³ LUT；色域警告（⇧⌘Y）；GPU 和 CPU 显示用同一张 LUT |
| 显示 | WebGPU 视口，256² 页按视口流式加载，视口前缀缓存，锐利双线性；CPU 显示只重画变了的部分，不开裁剪层 |

还没有：CMYK / Lab / 32 位文档模式（软校样有了，文档模式还没有）、挖空（Knockout）、Agent 接口（MCP / CLI）。

## 构建与运行

需要：macOS（Apple Silicon）或 Linux；Clang ≥ 20 或 GCC、CMake、Ninja、HarfBuzz、FreeType、fontconfig、zlib；[Bun](https://bun.sh)；Dopame 运行时的开发工具 `acdev`（从 `Akira-TL/acdev-next` 构建）。

```bash
tools/build-native.sh   # 构建 Worker 并跑原生测试 → public/bin/<os>-<arch>/editor-worker
bun install
bun run dev             # 用 acdev 打开编辑器（默认找 ../build/acdev-o22，位置不同就改 package.json）
```

从旧应用 id `dopame-ps` 升级：`dopame-prism` 第一次启动时把 `~/.local/share/acde/apps/dopame-ps`（日志、恢复文档）移进新的应用目录，并复制旧的偏好、预设和动作（[docs/page.md](docs/page.md) §21）。如果日志说没有动旧目录，退出编辑器后执行 `mv ~/.local/share/acde/apps/dopame-ps/* ~/.local/share/acde/apps/dopame-prism/`。

编辑器只能跑在 Dopame 运行时里，浏览器不行：页面用到 `acde:` 系统模块（文件、选择器），也依赖运行时的 WebGPU 和 2D canvas。

## 仓库结构

| 路径 | 内容 |
|---|---|
| `apps/editor-ui/` | 页面：React + TypeScript，WebGPU 视口与 WGSL（`src/render/gpu/`），分层规则见 [AGENTS.md](AGENTS.md) |
| `apps/editor-backend/` | App Backend：看护 Worker、转发 `/rpc` 帧 |
| `native/` | C++17 Worker：文档图、事务、撤销、瓦片、算子、编解码、文字；测试在 `native/tests/` |
| `SPEC/` | 产品规格：ARCH-EDIT-001、SPEC-01–13、PLATFORM-BASELINE、内核契约 |
| `docs/` | 设计与实测（见[文档](#文档)） |
| `e2e/` | 经 `acdev` 驱动真实编辑器的端到端检查（GPU / Worker 对拍、运行时冒烟） |
| `tools/` | 构建、门禁、性能和测量脚本 |

## 质量门禁

- `bun run check` 共 8 步：tsc → 分层检查 → 设计令牌与对比度 → 页面单元测试 → 原生构建与测试 → 文档路径检查 → op 表与 Worker 对照 → PSD 合成图对照（psd-tools 语料，地板只许升）。每次提交前必须全过。
- `bun run perf`：24 个基准场景和基线比较（摘要必须一致，不许变慢），带负载守卫。
- `e2e/parity.ts`：在运行中的编辑器里逐像素比较 GPU 和 Worker 的合成，包括前缀缓存自检。
- 规则（[AGENTS.md](AGENTS.md)）：代码里不写注释，说明写进 `docs/`；不许为了过检查改弱测试；移动代码和改行为分开提交；像素不进 JSON。

## 路线图

来自 PhotoCraft 对照的结论矩阵（工作区 `docs/research/photocraft/README.md` §4），按计划顺序：

| 方向 | 内容 |
|---|---|
| Agent 接口 | 无头 `apps/editor-cli` 加 MCP 外壳，工具一一对应 validate / preview / commit / undo；`capabilities.list` 带 JSON Schema；只能访问声明过的读写根；日志记下 principal 和审批来源 |
| 色彩 | LUT 型 ICC（CMYK 软校样已在 M378 完成） |
| 功能 | 挖空、Photomerge（特征点匹配、多频段融合）、WebP |
| 引擎 | 菜单、动作、搜索、Agent 共用一张命令表；组内的前缀缓存；解析器 fuzz 和日志回放测试 |
| 扩展 | wasm 插件 ABI v1，跑在页面的 Web Worker 里，可取消 |

## 文档

| 文档 | 内容 |
|---|---|
| [docs/architecture.md](docs/architecture.md) | 模块总表 |
| [docs/protocol.md](docs/protocol.md) | 页面与 Worker 之间的线协议（规范性） |
| [docs/native.md](docs/native.md) | Worker 内部：文档、事务、算子、编解码 |
| [docs/gpu.md](docs/gpu.md) | WebGPU 显示：分页、合成、前缀缓存、golden 对照 |
| [docs/page.md](docs/page.md) | 页面不变量：会话、图层树、界面 |
| [docs/commands.md](docs/commands.md) | 每个用户命令：Photoshop 怎么做，我们怎么做 |
| [docs/milestones.md](docs/milestones.md) | 每个里程碑做了什么、怎么量的 |

## 用 Dopame Prism 做的

顶部的海报是在编辑器里做的，全程由脚本经 `acdev input` 发键盘、鼠标和压感笔事件。场景从一张 2400 × 1200 的空白文档开始搭，标题、面板和署名之后在存好的 PSD 上改了好几轮。导入的图片只有三张编辑器自己的界面截图（曲线、图层、直方图）和 Dopame 的标志（SVG，置入）。用到的东西：

- 一个相机：地平线在 y = 600，两个灭点在 (2900, 600) 和 (−841, 600)。地面网格、标题、棱镜、玻璃面板和界面卡片都用 编辑 ▸ 变换 ▸ 扭曲 对到这个透视上，四个角由两个灭点算出
- 标题：文字栅格化后扭曲进透视；立体厚度是 32 个副本朝灭点一步步缩进去，越远用亮度/对比度压得越暗，再合并；正面用渐变叠加，"PRISM" 上叠一层剪贴的颜色，2 px 的亮边来自 选择 ▸ 修改 ▸ 边界
- 玻璃面板：圆角矩形（选择 ▸ 修改 ▸ 平滑），磨砂效果是合并拷贝、原位粘贴、高斯模糊和添加杂色剪贴到玻璃上，斜面和浮雕做边，光泽渐变，投影，地面倒影（垂直翻转、扭曲、渐变蒙版）
- 光：Perceptual 渐变、大号软画笔，高斯模糊和动感模糊做泛光和体积光，混合模式（滤色、线性减淡、颜色、柔光、正片叠底），红 / 青错位副本做色差
- 底部的 "powered by Dopame" 署名：用置入嵌入对象放 Dopame 标志，闪电是带压感粗细的画笔描边，白色芯加两层光晕
- 顶层 36 个组和图层，最后用柔光调色

源文件：[docs/readme/poster/poster.psd.zip](docs/readme/poster/poster.psd.zip)（PSD 60.4 MB，所以压缩了）。[在 Dopame Prism 里重新打开的图层面板](docs/readme/poster/layers.jpg)。

这份中文 README 顶部用的是 [docs/readme/poster.zh-CN.png](docs/readme/poster.zh-CN.png)：同一个 PSD，把小标题和面板标签换成苹方重新打字。[docs/readme/social-preview.png](docs/readme/social-preview.png)（1280 × 640）是这个 PSD 改图像大小得到的；GitHub 不会从仓库里读它，要在仓库设置里上传（Settings ▸ General ▸ Social preview）。

## 许可

私有项目，保留所有权利（`package.json`：`UNLICENSED`）。第三方材料和移植来源见 [NOTICE](NOTICE)。
