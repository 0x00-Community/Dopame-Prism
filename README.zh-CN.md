<p align="center">
  <img src="docs/readme/poster.zh-CN.png" alt="Dopame Prism 海报：透视里的标题立在玻璃棱镜后面，棱镜把一束光分成光谱，四个实测数字在玻璃面板上，在 Dopame Prism 里做的" width="100%">
</p>

<h1 align="center">Dopame Prism</h1>

<p align="center">
  Dopame OS 上的分层图像编辑器。<br>
  预览在 GPU 上画，结果由 C++ Worker 算，编辑器逐像素核对两边。
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-macOS%20%7C%20Linux-0b1328?style=flat-square&labelColor=070b16" alt="platform: macOS | Linux">
  <img src="https://img.shields.io/badge/C%2B%2B-17-38e4ff?style=flat-square&labelColor=070b16" alt="C++17">
  <img src="https://img.shields.io/badge/TypeScript-strict-38e4ff?style=flat-square&labelColor=070b16" alt="TypeScript strict">
  <img src="https://img.shields.io/badge/WebGPU-WGSL-8c63ff?style=flat-square&labelColor=070b16" alt="WebGPU 与 WGSL">
  <img src="https://img.shields.io/badge/tests-941%20native%20%2B%20612%20page-38e4ff?style=flat-square&labelColor=070b16" alt="测试：原生 941 个、页面 612 个全部通过">
  <img src="https://img.shields.io/badge/license-proprietary-5f6f92?style=flat-square&labelColor=070b16" alt="许可：私有">
</p>

<p align="center">
  <a href="#亮点">亮点</a> ·
  <a href="#和-photocraft-比">对比</a> ·
  <a href="#架构">架构</a> ·
  <a href="#构建与运行">构建</a> ·
  <a href="#仓库结构">结构</a> ·
  <a href="#文档">文档</a> ·
  <a href="README.md">English</a>
</p>

<p align="center"><sub>
  上面的海报是在 Dopame Prism 里只用键盘和鼠标输入做的。
  分层源文件 <a href="https://wwaou.lanzouv.com/ics1o4i7418d">poster.psd</a> 放在蓝奏云，提取密码是 5240，制作方法见<a href="#用-dopame-prism-做的">用 Dopame Prism 做的</a>。
</sub></p>

> 状态：开发中。里程碑记到 M437（[docs/milestones.md](docs/milestones.md)）。每次提交前 `bun run check` 的 11 步都要通过。

## 亮点

下面的动图都录自真实运行的编辑器，运行时是 `acdev`，机器是 Apple M4 16 GB。输入只来自 `acdev input`，每一帧都是 `acdev shot` 的截图。

<table>
  <tr>
    <td width="50%" valign="bottom">
      <b>实时编辑图层样式</b><br>
      <sub>给海报标题加渐变描边和外发光。对话框发出每次修改后，新像素 43 ms（p50）上屏。</sub><br><br>
      <img src="docs/readme/layer-style.gif" width="100%" alt="在图层样式对话框里给海报标题加光谱渐变描边和青色外发光">
    </td>
    <td width="50%" valign="bottom">
      <b>应用内的像素核对</b><br>
      <sub>海报的 GPU 合成和 Worker 合成逐个比较 2,880,000 个像素，最大差是 1 / 255。</sub><br><br>
      <img src="docs/readme/pixel-check.gif" width="100%" alt="在 v6.4 海报上画笔，然后运行应用内的 GPU / Worker 像素核对">
    </td>
  </tr>
  <tr>
    <td width="50%" valign="bottom">
      <b>60 层文档里拖动不透明度</b><br>
      <sub>在 3840 × 2160 的文档里拖顶层，GPU 每帧 8.5 ms。关掉前缀缓存后每帧 155 ms。</sub><br><br>
      <img src="docs/readme/layers-60.gif" width="100%" alt="在 60 层 4K 文档里拖动顶层不透明度">
    </td>
    <td width="50%" valign="bottom">
      <b>Worker 崩溃与恢复</b><br>
      <sub>画三笔后用 <code>kill -9</code> 杀掉 C++ Worker，2.4 s 后文档回到最后一步。</sub><br><br>
      <img src="docs/readme/crash-recovery.gif" width="100%" alt="编辑中途杀掉 editor-worker，文档恢复">
    </td>
  </tr>
  <tr>
    <td width="50%" valign="bottom">
      <b>打开大 PSD</b><br>
      <sub>8192 × 8192、8 层的 PSD 打开时 Worker 峰值 1.86 GB。按下打开后 12.0 s 文档上屏，当时机器上别的任务让负载均值在 13 左右。</sub><br><br>
      <img src="docs/readme/big-psd.gif" width="100%" alt="打开 8192 × 8192、8 层 PSD，同时显示 Worker 内存">
    </td>
    <td width="50%" valign="bottom">
      <b>实时预览的光圈模糊</b><br>
      <sub>在海报裁出的 1200 × 675 区域上用光圈模糊让棱镜保持清晰，模糊半径从 15 px 加到 90 px。C++ Worker 每次算预览用 118 到 236 ms。</sub><br><br>
      <img src="docs/readme/iris-blur.gif" width="100%" alt="在海报的裁切区域里把光圈模糊的焦点移到棱镜上，模糊半径从 15 px 加到 90 px">
    </td>
  </tr>
</table>

图层样式的数字来自这段录像里的 12 次修改，量的是从把修改发给 Worker 到变化的像素传上 GPU 的时间，不含对话框的防抖延迟。其中 Worker 自己用了 17 ms（p50）。拖动不透明度那段录像录制时机器上还跑着别的任务，M370 在较空闲时测得每帧 5.6 ms。光圈模糊的时间是 Worker 自己算每次预览的时间，测量时机器上别的任务让负载均值在 40 左右。

## 和 PhotoCraft 比

[PhotoCraft](https://github.com/storytold/photocraft)（Rust 加 egui，MIT 或 Apache-2.0）是我们见过最完整的开源 Photoshop 类编辑器。我们按领域读了它 `e22facf45` 的源码，没有构建和运行。

PhotoCraft 的优势在覆盖面。下表列出它目前领先的地方。

| 方面 | Dopame Prism | PhotoCraft |
|---|---|---|
| 代码量 | 约为 PhotoCraft 的六分之一 | 90.1 万行 Rust |
| 测试 | 原生 941 个，页面 612 个 | 15,454 个 |
| 文档模式 | RGB 文档，CMYK 只有软校样 | CMYK、Lab 和 32 位文档 |
| 自动化 | 还没有 Agent 接口 | MCP 服务和 CLI |
| 扩展 | 还没有插件接口 | wasm 插件 |

我们领先的地方在于怎样保证一次修改安全，以及怎样核对结果。

| 方面 | Dopame Prism | PhotoCraft |
|---|---|---|
| 修改模型 | 每次修改都是原子事务 | `command_batch` 不是原子的 |
| 并发修改 | 每个事务都带 `expected_revision` | 没有 revision 守卫 |
| 预览与结果 | GPU 预览和 Worker 结果逐像素对拍 | 两套合成器靠一句代码注释保持一致 |
| 算子参考 | 每个 WGSL 算子都有带 golden 测试的 C++ 参考 | 部分功能整张画布退回 CPU |
| 崩溃恢复 | 日志每一步都 fsync | 撤销每步存一份 `Arc<Document>`，没有落盘日志 |
| 交互 | 3840 × 2160、60 层，GPU 每帧 5.6 ms | 它自己的记分卡里 84 个性能场景只有 3 个达标 |
| 内存 | 8192²、8 层 PSD 打开峰值 1.8 GB | 没有公布 |
| 分层 | 页面 8 层，逐文件检查 | 只查到 crate 一级，单 `engine-core` 就有 18.8 万行 |
| 文档 | 文档里写到的源码路径不存在时 `check-docs` 直接失败 | 114 个源码路径里有 33 个已经找不到 |

两列数字不是同一台机器、同一负载，只能比量级。我们也从 PhotoCraft 学了不少。快速选择的模型和磁性套索的边缘特征是从它移植的（见 [NOTICE](NOTICE)），一批门禁也是照着它补的。

## 架构

<picture>
  <source media="(prefers-color-scheme: light)" srcset="docs/readme/architecture-light.zh-CN.svg">
  <img src="docs/readme/architecture.zh-CN.svg" width="100%" alt="Dopame Prism 架构：Dopame 运行时里的页面 isolate、App Backend 和 C++ Worker，各自的模块和它们之间的通道">
</picture>

编辑器由三个进程组成。页面是跑在运行时 V8 isolate 里的 React 19 和 TypeScript，视口用 WebGPU 画。App Backend 是一个 Bun 进程，负责拉起 Worker、在崩溃后重启它，并转发 `/rpc` 帧。editor-worker 是 C++17 进程，文档只归它管。

一次编辑会经过这三个进程。指针移动时页面在 GPU 上画预览，松手时把 op 发给 Worker。Worker 在事务里执行它，写进日志，再用回执返回变了的矩形。页面随后在同一帧里用 Worker 的像素换掉预览，两边的结果由 golden 测试和 `e2e/parity.ts` 核对。

每个进程内部的模块都分层，只许向下依赖。页面从 `ui/` 到 `model/` 共 8 层，`tools/check-layers.ts` 检查每一条 import。Worker 每层编成一个静态库，下层库调用上层时链接检查会让构建失败。编辑器碰到平台的限制时，修改做在运行时仓库里（libacde、acdev 和 blitz），不在这里绕过去。进程、模块和主链路逐层的图见 [docs/architecture.md](docs/architecture.md)。

## 功能

| 方面 | 已有 |
|---|---|
| 界面 | Photoshop 布局与快捷键，四档界面亮度，三档字号，临时工具，所有菜单都能用键盘操作 |
| 绘画 | 带压感、动态、双重画笔和纹理的画笔，橡皮，仿制图章，修复画笔，污点修复，移除工具，Perceptual 渐变，油漆桶，27 种混合模式，导入 `.abr` |
| 选区 | 选框，套索，磁性套索，快速选择，对象选择，选择主体，选择并遮住 |
| 图层 | 组，蒙版，剪贴，调整图层，Blend If，5 种效果各最多 10 个实例的图层样式，智能对象，画板 |
| 形状与路径 | 矩形，圆角矩形，椭圆，三角形，多边形，直线，自定形状，钢笔，曲率钢笔 |
| 文字 | Worker 里用 HarfBuzz 和 FreeType 排版，逐字符样式，中日韩断行，竖排文字，路径文字与形状内文字 |
| 文件 | PSD 与 PSB 读写，PNG，JPEG，导出 PDF，⌘S 写回原文件 |
| 自动化 | 用特征点匹配、六种布局、图割接缝和多频段融合的 Photomerge；合并到 HDR Pro（曝光融合，输出 8 位图像），载入堆栈，批处理，联系表 II |
| 色彩 | 用 Little CMS 生成的 33³ LUT 做 CMYK 软校样，色域警告 |
| 显示 | 按 256² 页流式加载的 WebGPU 视口，视口前缀缓存，没有 GPU 时的 CPU 显示 |

编辑器还没有 CMYK、Lab 和 32 位文档模式，也没有挖空和 Agent 接口。

16 位文档的图层像素按每通道 16 位保存，填充、渐变、调整、高斯与方框模糊、渐隐、向下合并和合并图层在 16 位或浮点上计算。画笔、其他滤镜、变换、图像大小和转换为配置文件仍在高字节上按 8 位计算，蒙版与 Alpha 通道是 8 位，屏幕显示 8 位。16 位文档里这样的一步在历史面板和状态栏带 8-bit 标记，重启后标记仍在，打开与保存报告列出每一处降位。PNG、TIFF、Netpbm 与 Raw 导出时缩放、铺底和转为 sRGB 都保持 16 位，Export As 与 Save a Copy 在写入之前写出文件将得到的位深与配置文件。[docs/precision.md](docs/precision.md) 列出每个算子、合成路径和文件格式的精度，其中算子表由 Worker 的声明生成。

## 构建与运行

需要 Apple Silicon 上的 macOS 或 Linux，Clang 20 以上或 GCC，CMake、Ninja、HarfBuzz、FreeType、fontconfig、zlib 和 [Bun](https://bun.sh)。还需要 Dopame 运行时的开发工具 `acdev`，用 `0x00-Community/acdev` 的 1.x 线（最后一个带 `acdev dev` 的版本）加上已合进 libacde main 的运行时修正构建，其中要有 O42 的文件身份：Save As 和导出靠运行时的 `isSameEntry` 判断选中的是不是文档自己的文件，旧运行时上再次选中打开的文件时不会提醒。

```bash
tools/build-native.sh   # 构建 Worker，跑原生测试，复制到 public/bin/<os>-<arch>/
bun install
bun run dev             # 用 acdev 打开编辑器（默认找 ../build/acdev-o44，位置不同就改 package.json）
```

编辑器只能跑在 Dopame 运行时里，浏览器不行，因为页面要用运行时的 `acde:` 系统模块访问文件和选择器。旧应用 id `dopame-ps` 留下的数据目录会在第一次启动时移进 `dopame-prism`，做法见 [docs/page.md](docs/page.md) §21。

## 仓库结构

| 路径 | 内容 |
|---|---|
| `apps/editor-ui/src/ui/` | React 界面：`app/` 里每个菜单一个文件放在 `app/menus/`，`dialogs/` 按菜单分目录，还有 `panels/`、`viewport/` |
| `apps/editor-ui/src/actions/` | 所有用户命令，从 `core/` 到 `automate/` 共 10 个目录 |
| `apps/editor-ui/src/state/` | 应用状态，按 `slices/` 分文件 |
| `apps/editor-ui/src/session/` | 一个打开的文档，以及它的回执、历史、校验和缩略图部件 |
| `apps/editor-ui/src/render/` | `gpu/` 里的 WebGPU 显示引擎和 `cpu/` 里的 CPU 显示 |
| `apps/editor-ui/src/model/` | 纯数据与计算，线上类型在 `wire/` |
| `apps/editor-backend/` | Worker 看护和 `/rpc` 帧代理 |
| `native/src/worker/` | 请求循环，协议方法在 `methods/` |
| `native/src/document/` | 文档模型，分 `kernel/`、`ops/`、`args/`、`psd/` |
| `native/src/operators/` | CPU 算子，分 `paint/`、`filter/`、`style/` 等 8 个目录 |
| `native/src/assets/` | 图像编解码、PSD 字节层和日志存储 |
| `native/src/text/`、`native/src/color/` | 文字排版和 ICC 色彩 |
| `native/include/editor/model/` | 只有头文件的文档数据类型 |
| `native/tests/` | 原生单元测试与端到端测试 |
| `e2e/` | 经 `acdev` 驱动运行中编辑器的检查 |
| `tools/` | 构建、门禁和测量脚本 |
| `docs/`、`SPEC/` | 设计说明、实测记录和产品规格 |

## 质量门禁

每次提交前 `bun run check` 必须通过。它按顺序跑下面 12 步，遇到第一个失败就停，最后列出每一步的结果和登记、运行、跳过、失败的测试数。跳过的测试或缺少的 PSD 语料都不算通过。

| 步骤 | 检查 |
|---|---|
| 1 | `tsc --noEmit` |
| 2 | 页面分层顺序和 import 规则 |
| 3 | 文件长度、存储、路径和模块状态规则 |
| 4 | Worker 里 `document/` 以下的代码碰不到 JSON 库 |
| 5 | Worker 里没有新的命名空间级或静态可变状态 |
| 6 | 没人用的导出 |
| 7 | 设计令牌和对比度 |
| 8 | 页面和 Backend 的单元测试 |
| 9 | 原生构建和 `editor_tests` |
| 10 | `docs/` 里写到的源码路径都存在 |
| 11 | 页面的 op 表和 Worker 一致，docs/precision.md 的精度矩阵和 Worker 的声明一致 |
| 12 | PSD 语料逐文件的交付检查：每个文件的打开、另存、预览、图层树和重算都与登记的结果一致 |

`bun run perf` 拿 24 个基准场景和基线比较，输出摘要必须一致，也不许任何场景变慢。`e2e/parity.ts` 在运行中的编辑器里比较 GPU 和 Worker 的合成。[AGENTS.md](AGENTS.md) 里的工作规则要求代码里不写注释，不许为了过检查改弱测试，移动代码和改行为分开提交。

## 路线图

| 方向 | 内容 |
|---|---|
| Agent 接口 | 无头的 `apps/editor-cli`，MCP 外壳对应 validate、preview、commit 和 undo |
| 色彩 | LUT 型 ICC 配置文件 |
| 功能 | 挖空，WebP |
| 引擎 | 菜单、动作、搜索和 Agent 共用一张命令表 |
| 扩展 | 跑在页面 Web Worker 里的 wasm 插件 ABI |

## 文档

| 文档 | 内容 |
|---|---|
| [docs/architecture.md](docs/architecture.md) | 架构：进程、模块与主链路 |
| [docs/protocol.md](docs/protocol.md) | 页面与 Worker 之间的线协议 |
| [docs/native.md](docs/native.md) | Worker 内部 |
| [docs/gpu.md](docs/gpu.md) | WebGPU 显示 |
| [docs/page.md](docs/page.md) | 页面不变量与源码目录 |
| [docs/commands.md](docs/commands.md) | 每个用户命令和 Photoshop 的对照 |
| [docs/media-kernel.md](docs/media-kernel.md) | 媒体内核第 1 阶段：图像侧契约、状态所有权与实施清单 |
| [docs/milestones.md](docs/milestones.md) | 每个里程碑做了什么、怎么量的 |

## 用 Dopame Prism 做的

<p align="center">
  <b>旧版海报（v4，改名前）的制作过程</b><br><br>
  <img src="docs/readme/make-poster.gif" width="100%" alt="旧版 v4 海报在编辑器里从空白文档做到导出 PNG 的延时动图">
</p>

延时动图里是 v4 海报从一张 2400 × 1200 的空白文档做起的过程，28 分 57 秒的脚本输入压成了 17 秒。这一版海报上还是旧的产品名，后来又改成了顶部这一版。

顶部的海报是在编辑器里做的，全程由脚本经 `acdev input` 发出键盘、鼠标和压感笔事件。场景从一张 2400 × 1200 的空白文档开始搭，标题、面板和署名之后又在存好的 PSD 上改了好几轮。导入的图片只有三张编辑器自己的界面截图和 Dopame 的标志。

整张图共用一个透视。地平线在 y = 600，两个灭点在 (2900, 600) 和 (−841, 600)，地面网格、标题、棱镜和玻璃面板都用 编辑 ▸ 变换 ▸ 扭曲 对到这个透视上。标题的厚度是 32 个副本朝灭点一步步缩进去，越远越暗。玻璃面板的磨砂来自合并拷贝、高斯模糊和剪贴到玻璃上的杂色，光则用了 Perceptual 渐变、动感模糊和滤色、线性减淡两种混合模式。完成的文件顶层有 36 个组和图层。

分层源文件是一个 60.4 MB 的 PSD，所以没有放进仓库，压缩包可以从[蓝奏云](https://wwaou.lanzouv.com/ics1o4i7418d)下载，提取密码是 5240。[layers.jpg](docs/readme/poster/layers.jpg) 是它在编辑器里重新打开的样子。这份中文 README 顶部用的是 [poster.zh-CN.png](docs/readme/poster.zh-CN.png)，同一个 PSD 把标签换成苹方重新打字。[social-preview.png](docs/readme/social-preview.png) 要在仓库设置里上传，因为 GitHub 不从仓库里读它。架构图由 `tools/readme-architecture.py` 生成。

## 许可

保留所有权利（`package.json` 写的是 `UNLICENSED`）。第三方材料和移植来源见 [NOTICE](NOTICE)。
