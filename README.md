# Dopame-PS

**面向 Dopame OS 的 Photoshop 级图像编辑器。** 界面与操作对标 Photoshop；每一个像素结果都能被验证：页面上的 GPU 实时预览与 C++ Worker 的权威结果逐像素对拍，差 ≤ 1。

> 状态：开发中（私有）。里程碑记录到 376，`bun run check` 8 步门禁全过：原生测试 611 个、页面单元测试 203 个、134 个编辑 op、27 种混合模式。

## 演示

以下 GIF 都是在真实运行的编辑器里录的：Dopame 运行时 `acdev`（macOS 宿主窗口，Apple M4），只用键盘和鼠标输入驱动（`acdev input`），逐帧截图（`acdev shot`）合成。

**画笔、渐变与图层**：新建文档 → 渐变工具铺底 → 新建图层 → 画笔画螺旋和波浪 → ⌘I 反相图层。

![画笔、渐变与图层](docs/readme/demo-paint.gif)

**对话框开着时导航画布**：曲线（⌘M）拖动中点，预览实时生效；对话框不关，⌘+ 放大、空格拖动平移，⌘0 回到适合窗口，Enter 应用。

![曲线与画布导航](docs/readme/demo-curves.gif)

**Photoshop 的四档界面亮度**：⇧F2 变亮、⇧F1 变暗，Pro Dark → Medium Gray → Light Gray → Light，所有面板、标尺和粘贴板一起换。

![四档界面亮度](docs/readme/demo-themes.gif)

## 架构

![Dopame-PS 架构图](docs/readme/architecture.svg)

三个进程，各管一件事：

1. **页面**（React 19 + TypeScript，跑在 Dopame 运行时的 V8 里）：Photoshop 布局的界面，WebGPU 视口（WGSL 合成、笔迹、显示），没有 GPU 时用 CPU 显示。笔刷、拖动预览这类每帧反馈全在 GPU 上，不出进程。
2. **App Backend**（Bun）：拉起并看护 Worker，把页面的 `/rpc` 帧转给它。Agent 入口 `/agent/*` 已保留（目前返回 501，等 Dopame OS 的 Agent 接口开放）。
3. **editor-worker**（C++17）：文档的唯一权威。所有修改都是带 `expected_revision` 的原子事务，写进每步 fsync 的日志；每个 WGSL 算子在这里都有一份 CPU 参考实现。

一次编辑怎么走：页面先在 GPU 上画出预览 → 松手时把 op 交给 Worker → Worker 在事务里计算、写日志、返回受影响的区域 → 页面一次性换上 Worker 的像素。两边的结果由 golden 测试和 `e2e/parity.ts` 逐像素核对。

编辑器遇到平台瓶颈时，修改做在运行时仓库（libacde-next、acdev-next、blitz）里，不在编辑器里绕过去。每一处运行时修改都有文档、火焰图和给人看的代码结构图（工作区 `docs/os/`）。

模块级的说明见 [docs/architecture.md](docs/architecture.md)。

## 和 PhotoCraft 比

[PhotoCraft](https://github.com/storytold/photocraft)（Rust + egui，MIT / Apache-2.0）是目前最完整的开源 Photoshop 类编辑器。我们逐个领域读过它的源码（`e22facf45`，没有构建运行），结论和证据在工作区 `docs/research/photocraft/`。

**它领先的地方，先说清楚**：规模大约是我们的 6 倍（90.1 万行 Rust、15,454 个测试）；68 个工具全有；有 CMYK / Lab / 32 位文档模式、MCP / CLI、wasm 插件。这些我们还没有，或只做了一部分。

**我们的优势在它的短处**：

| | Dopame-PS | PhotoCraft |
|---|---|---|
| 修改的原子性 | 每次修改是原子事务，带 `expected_revision` 守卫，幂等 | 设计文档里的 Op / Transaction 没有实现；`command_batch` 不是原子的，也没有 revision 守卫 |
| 预览与结果一致 | GPU 预览与 Worker 结果逐像素对拍（golden ≤ 1）；每个 WGSL 算子都有 C++ 参考 | 两套合成器（WGSL 1,603 行）靠注释 “keep them in sync” 手工同步；部分功能会把整个画布退回 CPU |
| 崩溃恢复 | 日志每步 fsync（检查点用 `F_FULLFSYNC`），重启后从最后一步恢复 | 撤销是每步整份 `Arc<Document>`，没有同等的持久化日志 |
| 交互性能（实测） | 3840×2160、30 / 60 层文档拖顶层不透明度：GPU 每帧 5.6 ms，与层数无关（视口前缀缓存） | 自己的记分卡：84 个性能场景 3 个在预算内；改属性 p95 423–535 ms（预算 10–25 ms） |
| 内存 | 8192² × 8 层 PSD 打开峰值 1.8 GB（按条带流式解码）；历史按字节预算；跨文档 GPU 预算 | — |
| 分层 | 页面 8 层，逐文件检查依赖方向、无环（`check-layers`） | 只检查到 crate 一级；`engine-core` 18.8 万行、`ui-egui` 27.9 万行，内部的环管不到 |
| 文档可信 | `check-docs` 保证文档里提到的每个源码路径都存在；里程碑记录写实测数字 | 文档里 114 个源码路径有 33 个已经找不到；多处数字互相矛盾；自评“能用于真实工作约 45 %” |
| Agent 接口 | 入口保留，等平台的 Agent 接口；设计要求原子、预览、冲突检测与审计 | 已有 MCP / CLI，但鉴权是黑名单、没有审计 |
| 平台 | 与 Dopame OS 一起演进：平台瓶颈在运行时里修（canvas 路径、GPU 写入、输入延迟、字体回退……），并在 Dopame OS 虚拟机里实测 | 通用桌面程序（egui） |

两边的性能数字不是同一台机器、同一负载，只说明量级。我们也从 PhotoCraft 学了不少：快速选择的模型与常数、磁性套索的边缘特征和活线算法是移植过来的（见 [NOTICE](NOTICE)），一批门禁和测试方法照着它补齐。

## 功能

- **界面**：Photoshop 布局与快捷键；四档界面亮度、三档界面字号；按住工具键 ≥ 300 ms 的临时工具；菜单、下拉、弹出菜单都能用键盘操作（F10 / ⌃F2 进菜单栏）；对话框开着时仍可缩放平移画布；选项栏放不下的控件收进 »。
- **绘画**：画笔（压力、形状动态、散布、双重画笔、纹理、颜色动态）、橡皮、仿制图章、修复画笔、污点修复（含内容识别）、移除工具、渐变、油漆桶，27 种混合模式与“特殊八种”的填充语义。
- **选区**：选框、套索、磁性套索（亚像素活线）、快速选择（图割）、对象选择与选择主体（GrabCut）、选择并遮住（调整边缘、智能半径、净化颜色）。
- **图层**：组、蒙版、剪贴、调整图层（分通道曲线 / 色阶、色相 / 饱和度六色域……）、Blend If、图层样式（等高线、杂色、渐变 / 图案描边、5 种渐变样式、多实例）、智能对象。
- **文字**：Worker 里用 HarfBuzz + FreeType 排版，逐字符样式，CJK 断行；PSD 文字图层往返。
- **文件**：PSD / PSB 读写（未知块原样写回，智能对象、文字、图层样式往返），按条带流式解码；PNG、JPEG（EXIF 方向）；PDF 导出。
- **显示**：WebGPU 视口，按视口流式加载 256² 页、视口前缀缓存、锐利双线性；没有 GPU 时 CPU 显示只重画变了的部分（Dopame OS 虚拟机里实测）。

## 仓库结构

| 路径 | 内容 |
|---|---|
| `apps/editor-ui/` | 页面：React + TypeScript，WebGPU 视口与 WGSL（`src/render/gpu/`），分层见 [AGENTS.md](AGENTS.md) |
| `apps/editor-backend/` | App Backend：拉起 Worker、`/rpc` 帧代理 |
| `native/` | C++17 Worker：文档图、事务、撤销、瓦片、算子、编解码、文字；`native/tests/` 是原生测试 |
| `SPEC/` | 产品规格：ARCH-EDIT-001、SPEC-01–13、PLATFORM-BASELINE、内核契约（带它自己的提交历史） |
| `docs/` | 设计与实测：[protocol.md](docs/protocol.md)（线协议，规范性）、[native.md](docs/native.md)、[gpu.md](docs/gpu.md)、[page.md](docs/page.md)、[commands.md](docs/commands.md)、[milestones.md](docs/milestones.md)、`measurements/`（截图、火焰图、A/B 数据） |
| `e2e/` | 经 `acdev` 驱动真实编辑器的端到端检查（GPU / Worker 对拍、运行时冒烟） |
| `tools/` | 构建、门禁、性能与测量脚本 |
| `.acde-sdk/` | Dopame 应用 SDK 的类型声明 |

## 构建与运行

需要：macOS（Apple Silicon）或 Linux；Clang ≥ 20 或 GCC、CMake、Ninja、HarfBuzz、FreeType、fontconfig、zlib；[Bun](https://bun.sh)；Dopame 运行时的开发工具 `acdev`（从 `Akira-TL/acdev-next` 构建）。

```bash
tools/build-native.sh        # 构建 Worker 并跑原生测试 → public/bin/<os>-<arch>/editor-worker
bun install
bun run dev                  # 用 acdev 打开编辑器（脚本默认在 ../build/acdev-o22 找 acdev，可按自己的位置改）
```

浏览器以外的运行环境只有 Dopame 运行时：页面用到 `acde:` 系统模块（文件、选择器），也依赖运行时的 WebGPU 与 2D canvas 实现。

## 质量门禁

- `bun run check`：tsc → 分层检查 → 设计令牌与对比度 → 页面单元测试 → 原生构建与测试 → 文档路径检查 → op 表与 Worker 对照 → PSD 合成图对照（psd-tools 语料，只许升的地板）。每次提交前必须全过。
- `bun run perf`：24 个基准场景与基线比较（输出摘要必须一致、不许变慢），带负载守卫。
- `e2e/parity.ts`：在运行中的编辑器里，GPU 合成与 Worker 合成逐像素比较（含视口前缀缓存自检）。
- 规则（[AGENTS.md](AGENTS.md)）：代码里不写注释，说明写进 `docs/`；不许为了过检查删弱测试；移动代码与改行为分开提交；像素从不进 JSON。

## 许可

私有项目，保留所有权利（`package.json`：`UNLICENSED`）。第三方材料与移植来源见 [NOTICE](NOTICE)。
