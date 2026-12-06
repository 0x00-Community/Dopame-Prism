# 12-02 两份审计与当前代码的对账（2026-12-06）

范围：[原生审计](2026-12-02_native-audit.md)（52 条发现、21 步计划）和 [TypeScript 审计](2026-12-02_ts-audit.md)（70 条发现、25 步计划）。两份审计的基线都是 main `c078be9e`，这次对照的是 main `419a77f3`（M440），中间有 408 个提交。这是只读核对，没有改代码，也没有构建、跑测试或开编辑器。外部评审（2026-12-06，T18）要求沿用旧编号逐条标出已完成、部分完成或仍可复现，并先处理会让异常越过帧循环、让文档或测试之间状态串扰、或多出整块拷贝的路径。

路径约定与两份审计相同：原生表里的路径相对 `native/`，TypeScript 表里不带前缀的路径相对 `apps/editor-ui/src`，其余相对仓库根。行号指 `419a77f3`。

## 1. 方法

每一条都回到当前代码里查，而不是照抄里程碑的说法。里程碑（M391–M419）只用来找到对应的提交和它自己记下的“没做”，结论以 `419a77f3` 上的源码为准：句柄有没有换成所有者类型看 `grep` 出的释放调用，宽 `catch` 逐个读上下文看是否先问 `parse_failure`，模块级状态逐个看是否按文档区分，重复代码看调用点是否还在。长函数用原审计的 `func_len.py` 重新量了一次，模块级 `let`、`store.set`、`useApp`、横向 import 用和原审计相同的正则重新数。

三种状态的判定：

| 状态 | 含义 |
|---|---|
| 已完成 | 审计指出的调用点已经不在了，或者剩下的部分由里程碑判定为“合并会改字节”并记录在案 |
| 部分完成 | 主体做了，但有审计点名的调用点、检查或文档还没跟上 |
| 仍可复现 | 审计描述的情况在当前代码里原样存在 |

核对中还碰到几处不在旧清单里、但属于评审优先类别的问题（异常、串扰、拷贝）。它们不占旧编号，单独列在第 3 节的短名单里，编号以 `N` 开头。

## 2. 汇总

| 清单 | 条目 | 已完成 | 部分完成 | 仍可复现 |
|---|---:|---:|---:|---:|
| 原生发现（R / C / D / S / §3.3） | 52 | 48 | 3 | 1 |
| 原生计划步骤 | 21 | 20 | 1 | 0 |
| TS 发现（摘要 1–12、D、§4、§5、§6） | 70 | 42 | 10 | 18 |
| TS 计划步骤 | 25 | 19 | 6 | 0 |
| 合计 | 168 | 129 | 20 | 19 |

原生一侧几乎做完：N1–N12（M393–M410）按审计的步骤顺序推进，RAII、帧循环兜底、解析器异常映射、去重、目录重组、`Kernel` 拆分、文字引擎实例化都已合入。剩下的是名字表的尾巴、窗口滤镜的开头、错误约定没写进文档、文档里的 op 数落后。

TS 一侧结构性的大项都做了：状态切片、按文档的界面状态、模态注册表、活动文档入口、工具描述对象、稳定命令 id、`DocGpu` 与 `DocumentSession` 拆分、600 行上限。开着的多是“放错位置的文件”和三条没加的检查，加上一处真正的跨文档串扰（N1，操控变形的覆盖率缓存）。

## 3. 待办短名单

### 3.1 按优先级排的前十项

排序先看评审点名的三类：异常越过帧循环、文档或测试之间的状态串扰、多余的整块拷贝。同类里先排有用户可见后果的。每一项都给出用回执、像素或文件哈希判定的验证办法。规模：S 不超过半天，M 一到两天，L 多次提交。

| 排名 | 编号 | 类别 | 问题 | 当前位置 | 规模 | 验证 |
|---|---|---|---|---|---|---|
| 1 | N1（TS 发现 7 余项） | 状态串扰 | 操控变形的覆盖率与网格缓存是模块级变量，只按图层 id 区分，而操控变形的草稿自 M413 起按文档停放 | `apps/editor-ui/src/actions/transform/puppet.ts:16-23` | S | 新单元测试 `puppet.test.ts`：A 停放操控变形后在 B 上开一次，切回 A 时 `puppetMesh` 仍是 A 的覆盖率。再在 A 上提交，`layer.read` 的 SHA-256 与只开一个文档时相同 |
| 2 | N2（原生 R4 余项） | 异常越过帧循环 | nlohmann::json 销毁大数组时要分配展平栈，内存耗尽时在 `noexcept` 析构里 `std::terminate`，Worker 以信号退出，没有退出码 70，也没有 `INTERNAL_ERROR` 帧 | `docs/native.md:2241`（M393 记下的已知限制） | M | `editor_e2e` 加子进程用例：故障注入落在一次大回执的 `Json` 析构上，断言退出码 70 或回执 `OUT_OF_BUDGET`，而不是 SIGABRT |
| 3 | N3 | 状态串扰 | 校样的色域警告缓存是函数内 `static`，进程里所有 `Kernel` 共用，回执字段 `gamut_cached` 取决于之前别的文档或测试是否算过 | `native/src/document/kernel/readers_proof.cpp:27-46` | S | 新测试：两个 Env 各建一个 kernel，第二个 kernel 第一次 `proof.lut` 的回执 `gamut_cached` 为 false，两次的 LUT 字节哈希相同 |
| 4 | N4（TS D12 余项） | 额外拷贝 | 页面发请求时把二进制整块再拷进请求体，帧编解码也没有和后端 `core/frames.ts` 共用 | `apps/editor-ui/src/platform/rpc.ts:59-62` | M | 先在 acdev 上量 64 MiB `pixels.paste` 的页面堆峰值与耗时，再改。改后回执逐字节相同，`layer.read` 的 SHA-256 相同 |
| 5 | N5 | 额外拷贝 | 置入带 EXIF 方向的图像时，转正后的栅格先整块读进 `rgba` 暂存，再写进图层，比直接按瓦片写多一次整图拷贝 | `native/src/document/ops/geometry_ops.cpp:981-994` | S | 方向 2–8 各一张夹具，改前改后图层像素 SHA-256 相同，`editor-bench` 记录峰值 RSS 下降 |
| 6 | N6（TS 发现 7 余项） | 测试串扰 | `DocumentSession.historyLimit` 与 `historyBudget` 是可变静态字段，由两处写入，测试之间会互相影响 | `apps/editor-ui/src/session/session.ts:61-62`、`ui/app/app.tsx:44-45`、`actions/document/purge.ts:36-37` | S | 改成注入的配置后加测试：一个测试改上限，另一个测试读到的仍是默认值 50 |
| 7 | N7（原生 C9 余项） | 异常映射 | `read_psd` 最后的 `catch (const std::exception &)` 把非解析的 `Error`（取消、`MemoryRefusal`）变成字符串，调用方再报成 `INVALID_ARGUMENT`。今天 `document.open` 不在 `InterruptScope` 里，所以还碰不到。C9 的边界约定也没写进 `docs/native.md` §6.36 | `native/src/assets/psd/psd_read.cpp:1116`、`native/src/document/kernel/kernel.cpp:336-337` | S | 单元测试：设好 `InterruptScope` 并请求取消，用索引色夹具走 `parse_flat`，断言抛出码为 `CANCELLED` 的 `Error` |
| 8 | TS §6 模块级 `let` | 状态串扰的防线 | `actions/` 里还有 16 个模块级 `let`，没有只减不增的检查，N1 这类问题会再出现 | `tools/check-rules.ts`（没有这条规则） | S | 规则进 `bun run check`，例外表按现状 16 条填入，删掉 N1 的两条后表随之减少 |
| 9 | TS 发现 5 余项 | 绕过命令层 | 菜单里仍有 106 处直接 `store.set({ dialog })`，打开对话框不经 `actions/`，动作录制看不到 | `apps/editor-ui/src/ui/app/menus/` | M | 命令导出脚本（M397 用过的 441 条命令 × 10 种状态）改前改后逐字节相同，录制一个打开对话框的动作能回放 |
| 10 | 原生 D15 | 重复 | 5 个窗口滤镜仍手写“区域、扩边、读像素、读选区”的开头，没有用 `run_window_filter` | `native/src/operators/filter/filter_blur.cpp:53-67`、`:271-275`、`:394-398`，`filter_stylize.cpp:89-93`、`:223-227` | S | `editor-bench --filter` 的 86 个摘要不变，`bun run perf` 的 24 个摘要不变 |

N1 的后果比一般的缓存失效更具体。草稿停放以后，在另一个文档上开操控变形会覆盖模块级的 `cover`，切回原文档时 `puppetMesh` 因为图层 id 对不上返回空，`commitPuppetWarp`（`puppet.ts:153`）就静默清掉预览、不提交，用户放的图钉白放。更坏的情况来自 Image ▸ Duplicate：`Kernel::duplicate_document`（`native/src/document/kernel/kernel.cpp:154-160`）连图层 id 一起复制，副本上同 id 的图层会让原文档拿到副本的像素建网格。修法与 M416 给预览队列做的一样，把缓存挂到会话或草稿上。

N2 是 M393 自己记下的限制，后来没有批次处理。它是旧清单里唯一还能让 Worker 绕过 `pump_guarded` 直接终止的路径。

### 3.2 其余开着的项

下面是短名单以外仍开着或部分完成的旧编号，按类别排，供以后排里程碑时取用。

| 编号 | 清单 | 剩下的事 | 当前位置 | 规模 |
|---|---|---|---|---|
| TS 发现 1 | TS | `Store.set` 仍通知全部订阅者，299 个 `useApp` 每次都重算 | `state/store.ts:40-44` | L |
| TS D2 | TS | 模态编辑的提交流程仍各写一遍，没有 `liveCommit` | `actions/transform/perspectiveWarp.ts:131`、`puppet.ts:153-161`、`warp.ts:159`、`transform.ts:351` | S |
| TS D5 | TS | Liquify 的滑块行仍是局部写法 | `ui/dialogs/filters/liquify.tsx:228` | S |
| TS D6 | TS | 三个面板的防抖读取没有 `useDocQuery` | `ui/panels/navigator.tsx:21`、`histogram.tsx:29`、`info.tsx:29` | S |
| TS D7 | TS | 5 个滤镜对话框仍直接用 `DialogFrame` | `ui/dialogs/filters/blur.tsx:19`、`:32`、`:48`，`sharpen.tsx:16`，`noise.tsx:51` | S |
| TS §4.2 组装根 | TS | 没有 `boot.ts`，UI 仍创建 GPU 与 CPU 显示 | `ui/app/gpuDevice.ts`、`tools/check-layers.ts:77-83` | M |
| TS §4.2 磁性套索 | TS | 手势直接调会话层 | `tools/check-layers.ts:85` | S |
| TS §4.2 其余 | TS | `cloneMatrix`、`toolbarPrefs`、面板持久化、SVG 生成、Worker 预览库仍在原处 | 见第 5 节 | S |
| TS §4.3 | TS | 三处命名问题没动 | `actions/core/sessions.ts`、`state/slices/modal.ts:82` | S |
| TS §4.4 | TS | `session/` 仍没有单元测试 | `session/` | M |
| TS §5.4 | TS | 改名迁移代码没有记移除里程碑 | `apps/editor-backend/legacy.ts`、`platform/legacyStorage.ts` | S |
| TS §6 其余 | TS | 横向依赖、page.md 字段、`store.set` 趋势三条检查没加 | `tools/check-rules.ts` | S |
| 原生 D10 | 原生 | M407 新加了两条手写的名字链 | `src/document/args/text_args.cpp:204-219` | S |
| 原生 S6 | 原生 | 文档里的 op 数仍写 136，登记表现在有 140 项 | `docs/native.md:141`、`:3694` | S |

### 3.3 核对时看到、但不必单列的

`func_len.py` 重新量出 4 个 300 行以上的函数，原审计的 9 个都已拆掉，这 4 个是之后新写的：`src/operators/stitch/blend.cpp:372` `blend_layers`（398 行）、`src/operators/stitch/photomerge.cpp:244` `photomerge`（332 行）、`src/document/psd/psd_text_write.cpp:100` `text_to_psd_object`（328 行）、`src/document/kernel/exporters.cpp:128` `Exporters::export_asset`（319 行）。`actions/export/copyCss.ts:195` 的 `svgPixels` 是没有上限的进程级缓存，按文字规格做键，不会串扰，只会涨。`src/document/kernel/history.cpp:67` 的 `keep_source` 与 `persistence.cpp:264` 的 `checkpoint_quietly` 有意吞掉全部异常，前者 M393 已经说明，后者只影响可选的检查点。

## 4. 原生审计

### 4.1 发现

| 编号 | 原发现 | 状态 | 证据 | 说明 |
|---|---|---|---|---|
| R1.1 | `DirSource` 的 `DIR*` 与 `FT_Face` 手工释放 | 已完成 | `abe78cf7` | `src/text/font_source.cpp:74` 用 `UniqueDir`，`:35-41` 返回 `FtFace` |
| R1.2 | 探测用的 `FT_Face` 写法易碎 | 已完成 | `abe78cf7` | `font_source.cpp:44-47` 的探测走 `open_ft_face` |
| R1.3 | `file_of` 的 `CFStringRef` 泄漏 | 已完成 | `abe78cf7` | 全部 CF 对象由 `CFRef` 持有 |
| R1.4 | `CoreTextSource::resolve` 对空指针 `CFRelease` | 已完成 | `abe78cf7` | `font_source.cpp:261-283` 全部是 `CFRef`，析构判空 |
| R1.5 | `fallback` 对空指针 `CFRelease` | 已完成 | `abe78cf7` | 同上 |
| R1.6 | fontconfig 句柄手工释放 | 已完成 | `abe78cf7` | `font_source.cpp:389-390` 定义 `FcPatternHandle`、`FcCharSetHandle` |
| R1.7 | `Face` 没有析构，`push_back` 抛异常时泄漏 | 已完成 | `abe78cf7` | `src/text/text_internal.hpp:71-75` 的 `Face` 持有 `FtFace`、`HbFace`、`HbFont` |
| R1.8 | `FaceRegistry::postscript` 抛异常时泄漏 | 已完成 | `abe78cf7` | 当前 `src/text/` 里没有手写的 `FT_Done_Face`、`CFRelease` |
| R2 | `hb_buffer_t` 手工销毁 | 已完成 | `abe78cf7` | `src/text/shape.cpp:56`、`:190` 用 `HbBuffer` |
| R3.1 | `Lcms::open` / `keep` 入向量前泄漏 | 已完成 | `8cc0bc07` | `src/color/proof_lut.cpp:31-50` 先接住再入向量 |
| R3.2 | `make_synthetic_cmyk` 手写清理 | 已完成 | `8cc0bc07` | `proof_lut.cpp:221-230` 全部是 `CHandle` 别名 |
| R3.3 | `icc_description` 泄漏 | 已完成 | `8cc0bc07` | `proof_lut.cpp:386-387` |
| R4.1 | `main` 没有顶层兜底 | 已完成 | `47efe000`、`93225a57` | `src/worker/main.cpp:200-210` `pump_guarded`，`:173-178` `CloseJournal`，`:319-323` 退出码 70 |
| R4.2 | `Dispatcher::submit` 的 `bad_alloc` 穿出循环 | 已完成 | `93225a57`、`6463a1c1` | `src/worker/service.cpp:641` 回 `OUT_OF_BUDGET`，故障注入测试覆盖 |
| R4.3 | `Dispatcher` 构造先登记回调再起线程 | 已完成 | `93225a57` | `service.cpp:571-579` 先起线程，失败时清回调 |
| R5 | 5 处宽 `catch` 吞掉 `bad_alloc` | 已完成 | `63ede082` | 10 处都先问 `parse_failure`（`include/editor/base/status.hpp:41`），`read_psd` 自己的 `catch` 不在原清单，见 N7 |
| R6 | 52 处 `thread_local` 暂存只增不减 | 已完成 | `c2714b78`、`f57c88d7`、`95bf9c53` | 41 处改为 `ScratchBuffer`，`service.cpp:544` 在重请求后 `trim_scratch` |
| R7.1 | `psd_smart` 手写嵌套计数 | 已完成 | `c01e7d0e` | `src/document/psd/psd_smart.cpp:229` `DepthGuard` |
| R7.2 | `memory.cpp` 的 `FILE*` | 已完成 | `c01e7d0e` | `src/base/memory.cpp:215` `UniqueFile` |
| R7.3 | `journal.cpp` 拼接后才读 `errno` | 已完成 | `c01e7d0e` | `src/assets/store/journal.cpp` 每处先存 `saved` |
| C1 | 模型类型住在算子头里 | 已完成 | `e2444be8` 至 `cf10f77f`、`8ae8ec90` | `include/editor/document/document.hpp:10-20` 只含 `model/` |
| C2 | JSON 渗到算子、IO、文字三层 | 已完成 | `78973593` 至 `5f501ee0` | `tools/check-native-json.ts` 进门禁 |
| C3 | `Kernel` 是上帝对象 | 已完成 | `b41756a2` 至 `f91e4f91` | `include/editor/document/kernel/kernel.hpp` 165 行，协议适配在 `src/worker/methods/` |
| C4 | `document/` 为帧上限包含 `host/frame.hpp` | 已完成 | `d1407faf` | `include/editor/base/limits.hpp` |
| C5 | op 元数据分三处 | 已完成 | `de59aea9` | `src/document/ops/op_context_internal.hpp:51-56` 的 `OpSpec` 带键与槽数 |
| C6 | `FilterParams` 大杂烩 | 已完成 | `edae5960` 至 `d8ceb91b`、`ce1d870c` | `include/editor/model/filter.hpp:361` 是 `std::variant` |
| C7 | 文字引擎是进程单例 | 已完成 | `1d8bae07` | `TextEngine` 由 `Kernel` 持有，`registry()` 已删除 |
| C8 | 样式影响范围两处手工同步 | 已完成 | `3255c3d9` | `src/operators/style/effects.cpp:664` `effect_shape`，`effects_update.cpp:162` 共用 |
| C9 | 三种错误约定并存 | 部分完成 | `63ede082` | `ParseError` 已有，但 `bool` + 字符串仍跨边界，约定没写进 `docs/native.md` §6.36，见 N7 |
| D1 | 7 份方框模糊 | 已完成 | `cd1c2b3f` 至 `2ac9cfd6` | `include/editor/operators/kernels/box_blur.hpp`，GrabCut 与曝光融合按 M394 有意保留 |
| D2 | 两份 Otsu | 已完成 | `be793e54` | `kernels/otsu.hpp` |
| D3 | 两份一维距离变换 | 已完成 | `aa2d3076` | `kernels/edt.hpp` |
| D4 | 两份 HSL 辅助函数 | 已完成 | `2c908a74`、`d9b89555` | 颜色替换改用 `blend.hpp` 版本 |
| D5 | 两份 PSD 通道解码 | 已完成 | `99fa705f` | 整块解码走 `plan_channel` |
| D6 | 重采样抽头与双线性 | 已完成 | `99612027` | `kernels/resample.hpp`，液化与艺术效果按 M394 有意保留 |
| D7 | 样式效果流水线 | 已完成 | `3255c3d9` | `effects.cpp:788` `choke_blur` |
| D8 | 4 份样式字段映射 | 已完成 | `e8e65dae`、`b6dfbac1`、`a91c8768` | `include/editor/model/layer_style.hpp:51` `ShadowFields` |
| D9 | `parse_filter` 685 行、`apply_gallery` 761 行 | 已完成 | `9647735b`、`edae5960` 至 `d8ceb91b` | `src/operators/filter/filter.cpp:337` `kKindApply` |
| D10 | 118 处字符串到枚举的 `if` 链 | 部分完成 | `5db63867` 至 `5448e73d`、`8ca9942a` 至 `da350bc7` | 剩 87 处，多为按工具分派，但 `src/document/args/text_args.cpp:204-219` 是 M407 新写的名字链 |
| D11 | 39 个适配 lambda | 已完成 | `de59aea9` | 47 处 `adapt<` |
| D12 | 两份缩略图 | 已完成 | `60b3bdcb` | `kernels/thumbnail.hpp` |
| D13 | 两份 sRGB 传递函数 | 已完成 | `60b3bdcb` | `include/editor/base/color_math.hpp` |
| D14 | 树、画框、火焰的收尾 | 已完成 | `60b3bdcb` | `src/operators/filter/render_tree.cpp:79` `over_source` |
| D15 | 窗口滤镜的开头 | 仍可复现 | `src/operators/filter/filter_blur.cpp:53-67` | 另有 `:271`、`:394` 与 `filter_stylize.cpp:89`、`:223` |
| D16 | 散落的哈希 | 已完成 | `60b3bdcb` | `kernels/hash.hpp` |
| S1 | `operators/` 平铺 | 已完成 | `948ae642` 至 `5c142027` | 9 个子目录 |
| S2 | `document/` 混四件事 | 已完成 | `a29e6653`、`6ed10452`、`73cf32b5` | `document/args`、`psd`、`kernel` |
| S3 | 色彩管理分三层 | 已完成 | `45c9778f` | `src/color/` 成为 `editor_color` |
| S4 | PSD 分在两层 | 已完成 | `584ec4a1`、`6ed10452` | `assets/psd/` 与 `document/psd/` 各自成组 |
| S5 | 私有头命名不一 | 已完成 | `ec67a194` | 全部 `*_internal.hpp` |
| S6 | 文档与代码不同步 | 部分完成 | `docs/native.md:141` | `editor_text` 已补，op 数仍写 136，登记表现在 140 项 |
| §3.3 | 9 个 300 行以上的函数 | 已完成 | `9647735b` 至 `a28f908d`、`d8ceb91b` | 原来的 9 个都已拆掉，新出现的 4 个见 3.3 |

### 4.2 计划步骤

| 步骤 | 内容 | 状态 | 证据 | 说明 |
|---|---|---|---|---|
| 1 | 文字引擎句柄 | 已完成 | `abe78cf7` | M393 |
| 2 | lcms2 句柄 | 已完成 | `8cc0bc07` | M393 |
| 3 | 小件 | 已完成 | `c01e7d0e` | M393 |
| 4 | 帧循环兜底 | 已完成 | `47efe000`、`93225a57`、`6463a1c1` | M393，JSON 析构的终止留作 N2 |
| 5 | 解析器异常映射 | 已完成 | `63ede082` | M393 |
| 6 | 帧上限常量下沉 | 已完成 | `d1407faf` | M394 |
| 7 | 逐字相同的重复 | 已完成 | `60b3bdcb` | M394 |
| 8 | PSD 通道解码合一 | 已完成 | `99fa705f` | M395 |
| 9 | 方框模糊族 | 已完成 | `cd1c2b3f`、`be793e54`、`aa2d3076` | M394 |
| 10 | 效果流水线 | 已完成 | `3255c3d9` | M394 |
| 11 | 颜色替换用 `blend.hpp` | 已完成 | `2c908a74`、`d9b89555` | M394 |
| 12 | 重采样抽头与双线性 | 已完成 | `99612027` | M394 |
| 13 | 暂存缓冲 | 已完成 | `c2714b78`、`f57c88d7`、`95bf9c53` | M394 与之后的 Worker 接线 |
| 14 | 模型类型独立 | 已完成 | `e2444be8` 至 `cf10f77f` | M400、M409 |
| 15 | 样式映射去重 | 已完成 | `e8e65dae`、`b6dfbac1`、`a91c8768` | M398 |
| 16 | 名字表 | 部分完成 | `5db63867` 至 `5448e73d` | 见 D10 |
| 17 | op 元数据合一 | 已完成 | `de59aea9` | 可选的“键进 `capabilities.list`”按 M395 的理由不做 |
| 18 | 目录重组 | 已完成 | `45c9778f` 至 `ec67a194` | M405，之后新增的 op 让文档的数字落后，见 S6 |
| 19 | 滤镜参数与 `apply_gallery` | 已完成 | `9647735b`、`edae5960` 至 `d8ceb91b` | M396、M399 |
| 20 | `Kernel` 拆分 | 已完成 | `b41756a2` 至 `f91e4f91` | M402 |
| 21 | 文字引擎实例化 | 已完成 | `1d8bae07` | M395 |

## 5. TypeScript 审计

### 5.1 发现

| 编号 | 原发现 | 状态 | 证据 | 说明 |
|---|---|---|---|---|
| 1 | `AppState` 158 个字段的全局对象 | 部分完成 | `a6fd58eb`、`6bf199c8`、`5db29679` | 类型按切片分在 `state/slices/`，草稿按文档存，但 `state/store.ts:40-44` 仍通知全部订阅者 |
| 2 | 模态编辑没有抽象 | 已完成 | `4d7411c4`、`ad82348e` | `actions/core/modal.ts` 一张注册表 |
| 3 | `DocGpu` 1 935 行 | 已完成 | `0795ff02` 至 `ea60300c`、`e14754c3` 至 `e7742567`、`74b82740` | `render/gpu/engine.ts` 580 行 |
| 4 | 工具没有描述对象 | 已完成 | `3e91fa3e` 至 `8b282ce9`、`561c78ae` | `ui/tools/descriptor.ts`，`ui/viewport/gestures/index.ts` 已没有 `active ===` 链 |
| 5 | 菜单树兼作命令表 | 部分完成 | `6054aa98`、`7daff0cb`、`166a5eb0`、`e46ad5f8` | 稳定 id 与缓存都有了，`ui/app/menus/` 仍有 106 处直接 `store.set({ dialog })` |
| 6 | 活动文档是隐式全局 | 已完成 | `b8640a71`、`91a5a82c`、`fc3d39e9` | `actions/core/activeDocument.ts:30` 是唯一入口，命令带文档参数 |
| 7 | 隐藏的全局状态 | 部分完成 | `c3060bfb`、`65132443`、`c1827a5c` | 按行首 `let` 数，`actions/` 的模块级变量从 `c078be9e` 的 29 个降到 16 个，剩下的含 N1，另有 N6 与 `ui/app/app.tsx:124-127` 的调试快捷键 |
| 8 | e2e 与工具各带一套客户端 | 已完成 | `a59afcfa`、`32100efe`、`901e3a88` | `e2e/lib/`、`tools/lib/` |
| 9 | 模糊画廊三件套复制 | 已完成 | `b1427a02`、`8ed75cba` | `actions/filters/blurGallery.ts` |
| 10 | UI 里反复手写的模式 | 部分完成 | `997cfa9b`、`ce5f822a`、`6ddeb838`、`3b176897` | 见 D5、D6、D7 |
| 11 | 平铺目录与绕过统一入口 | 已完成 | `dbd4e64a` 至 `0e06a0b2`、`17bbb665`、`124fa93c` | `tools/check-layers.ts:74` 的 `BARREL_BYPASS` 为空 |
| 12 | 持久化分散在 15 个文件 | 已完成 | `858c6e7d`、`d01a4e75` | `tools/check-rules.ts:18-20` 只剩 `legacyStorage.ts` |
| D1 | Iris 与 Tilt-Shift 复制 | 已完成 | `8ed75cba` | 工厂 |
| D1′ | Iris 与 Field Blur | 已完成 | `8ed75cba` | 同一工厂加图钉命令 |
| D1″ | 两个叠加层复制 | 已完成 | `b1427a02`、`c96d0e3a` | `ui/overlays/blurGallery.ts` |
| D2 | 模态编辑的提交流程 | 仍可复现 | `actions/transform/perspectiveWarp.ts:131` | `puppet.ts:153-161`、`warp.ts:159`、`transform.ts:351` 各写一遍 |
| D3 | 5 个对话框的 Worker 预览 | 已完成 | `6ddeb838` | `ui/hooks/workerPreview.ts` |
| D4 | 18 个叠加层的画布序言 | 已完成 | `ce5f822a` | `ui/hooks/overlayCanvas.ts` |
| D5 | 16 个局部滑块行 | 部分完成 | `3b176897` | `ui/dialogs/filters/liquify.tsx:228` 仍是局部写法 |
| D6 | 三个面板的防抖读取 | 仍可复现 | `ui/panels/navigator.tsx:21` | `histogram.tsx:29`、`info.tsx:29` 同样写法，M392 判断收益小 |
| D7 | 5 个滤镜对话框不用 `FilterDialog` | 仍可复现 | `ui/dialogs/filters/blur.tsx:19` | 另有 `blur.tsx:32`、`:48`、`sharpen.tsx:16`、`noise.tsx:51` |
| D8 | e2e 的 `cli` / `page` 复制 | 已完成 | `a59afcfa`、`32100efe` | `e2e/lib/acdev.ts` |
| D8′ | `consoleLines` 等复制 | 已完成 | `32100efe` | 同上 |
| D8″ | 当前标签的两种选择器 | 已完成 | `32100efe` | `e2e/lib/dom.ts` |
| D9 | 3 份 Worker 客户端 | 已完成 | `32100efe`、`901e3a88` | `tools/lib/worker.ts` |
| D10 | 2 份 PNG 编码 | 已完成 | `32100efe` | `tools/lib/png.ts` |
| D11 | 4 份像素差统计 | 已完成 | `a59afcfa`、`32100efe` | `model/pixelDiff.ts` |
| D12 | HTTP 帧体两份 | 部分完成 | `f1503c69` | 后端已改为 `Uint8Array`，页面 `platform/rpc.ts:59-62` 仍自写并多拷一次，见 N4 |
| D13 | 显示级别与瓦片常量 | 已完成 | `a220f69b`、`4c657b66` | `model/display.ts:146-147` |
| D14 | 4 份十六进制颜色 | 已完成 | `4c657b66` | `model/color.ts:4` |
| D15 | 默认测量比例 | 已完成 | `470c0a07` | 死导出已删 |
| D16 | 5 份 WGSL `selAt` | 已完成 | `0543b452`、`772dcc96` | `render/gpu/shaders/common.ts` 的模板 |
| D17 | `localStorage` 读写 30 处 | 已完成 | `d01a4e75` | `platform/storage.ts` |
| §4.1 `actions/` | 66 个文件平铺 | 已完成 | `dbd4e64a` 至 `0e06a0b2` | 10 个子目录 |
| §4.1 `ui/dialogs/` | 58 个文件平铺 | 已完成 | `17bbb665` | 按菜单分组 |
| §4.1 `model/` | 线上类型与算法混放 | 部分完成 | `305df2ce` | `model/wire/` 已分出，`color`、`layers`、`paths` 没分 |
| §4.1 `ui/overlays/` | 22 个文件 | 已完成 | `ce5f822a` | 抽出钩子后不必再分 |
| §4.2 `tempDoc` | 放在命令层 | 已完成 | `0f198650` | `session/tempDoc.ts` |
| §4.2 磁性套索 | UI 手势直接调会话层 | 仍可复现 | `tools/check-layers.ts:85` | `ui/viewport/gestures/select.ts` 仍直接引入 |
| §4.2 `cloneMatrix` | 矩阵运算放在 `state/` | 仍可复现 | `state/cloneSource.ts` | 被 `ui/viewport/renderLoop.ts:10` 与 `gestures/paint.ts:1` 引入 |
| §4.2 组装根 | UI 创建引擎 | 仍可复现 | `tools/check-layers.ts:77-83` | 没有 `boot.ts`，M401 记为不是纯搬移 |
| §4.2 `toolbarPrefs` | 界面状态放在 `platform/` | 仍可复现 | `platform/toolbarPrefs.ts` | 原位 |
| §4.2 面板持久化 | 放在控件文件 | 部分完成 | `ui/widgets/panel.tsx:10` | 已经走 `persisted`，但仍在控件文件里 |
| §4.2 面板里的对话框 | 放在 `ui/panels/`、`ui/app/` | 已完成 | `e34854e3` | 回到 `ui/dialogs/` |
| §4.2 滤镜库参数表 | 放在 UI | 已完成 | `9cf41029` | 进了 `model/` |
| §4.2 SVG 生成 | 名叫“复制 CSS” | 仍可复现 | `actions/export/copyCss.ts` | 仍被 `svgExport`、`imageAssets` 当库用 |
| §4.2 Worker 预览库 | 放在 `filters.ts` | 仍可复现 | `actions/filters/filters.ts:108-208` | 没有 `workerPreview.ts` |
| §4.3 “session” 四用 | 命名 | 仍可复现 | `actions/core/sessions.ts` | 没改名 |
| §4.3 字段缩写 | 命名 | 仍可复现 | `state/slices/modal.ts:82` | `perspWarp`、`caFill` 仍在 |
| §4.3 存储键规则 | 命名 | 仍可复现 | `docs/page.md` | 没有写新键的规则 |
| §4.4 | `actions/`、`session/`、`state/` 没有单元测试 | 部分完成 | `13d02fe2` | `actions/` 15 个、`state/` 3 个测试文件，`session/` 仍是 0 |
| §4.5 共用库 | e2e 与工具没有共用库 | 已完成 | `a59afcfa` | 同 D8–D10 |
| §4.5 绝对路径 | 脚本写死主目录 | 已完成 | `2d5493a5` | `check-rules.ts` 禁止 `/Users/` |
| §4.5 入口说明 | 没有“怎么跑 e2e”的说明 | 仍可复现 | `docs/page.md` §31 | 只讲确定性，没有统一入口 |
| §5.1 | 7 个死导出 | 已完成 | `470c0a07` | `tools/check-exports.ts` 防止再出现 |
| §5.2 | 只被测试用的函数 | 已完成 | `470c0a07` | 参考实现已在 gpu.md 注明 |
| §5.3 | 文档漂移 | 已完成 | `470c0a07`、`65132443` | `?new` 已写进 page.md §22 |
| §5.4 | 改名迁移代码 | 仍可复现 | `apps/editor-backend/legacy.ts` | 没有记移除里程碑 |
| §6 统一入口 | `ui/` 只经 `actions/index.ts` | 已完成 | `2d5493a5`、`124fa93c` | 例外表为空 |
| §6 值引入 | `ui/` 不引入 `render/`、`session/` 的值 | 部分完成 | `tools/check-layers.ts:76-86` | 规则在，例外表还有 9 条 |
| §6 横向依赖 | `actions/` 模块之间只引入 `core/` | 仍可复现 | `tools/check-layers.ts` | 没加规则，现在 53 条横向边 |
| §6 行数上限 | 文件不超过 600 行 | 已完成 | `tools/check-rules.ts:13` | `LONG_FILES` 为空 |
| §6 存储 | `localStorage` 只在 `storage.ts` | 已完成 | `tools/check-rules.ts:18-20` | 例外只剩旧存储导入 |
| §6 模块级 `let` | 只减不增 | 仍可复现 | `tools/check-rules.ts` | 没加规则，见短名单第 8 项 |
| §6 死导出 | 全仓无引用即失败 | 已完成 | `tools/check-exports.ts` | 进门禁 |
| §6 e2e 辅助函数 | 不得自定义 `cli` / `page` | 已完成 | `tools/check-rules.ts:22` | 进门禁 |
| §6 绝对路径 | 脚本不含 `/Users/` | 已完成 | `2d5493a5` | 进门禁 |
| §6 对话框覆盖 | `DIALOGS` 覆盖全部 `DialogId` | 已完成 | `3a5aaa3d` | `tsc` 保证 |
| §6 page.md 字段 | §4 表中的字段存在于 `AppState` | 仍可复现 | `tools/check-docs.ts` | 只查路径，不查字段 |
| §6 `store.set` 趋势 | 只打印次数 | 仍可复现 | `tools/check-rules.ts` | 没加，现在全仓 632 处、`ui/` 377 处 |

### 5.2 计划步骤

| 步骤 | 内容 | 状态 | 证据 | 说明 |
|---|---|---|---|---|
| 1 | 检查先行 | 部分完成 | `2d5493a5` | 横向依赖、模块级 `let`、page.md 字段三条没加 |
| 2 | 删死导出 | 已完成 | `470c0a07` | M391 |
| 3 | e2e 与工具的共用库 | 已完成 | `a59afcfa`、`32100efe` | M391 |
| 4 | 常量与小函数去重 | 部分完成 | `a220f69b`、`4c657b66` | D12 的页面一侧没做 |
| 5 | WGSL `selAt` 模板 | 已完成 | `0543b452`、`772dcc96` | M392 |
| 6 | UI 帮助函数 | 部分完成 | `997cfa9b`、`ce5f822a`、`6ddeb838`、`3b176897` | D6、D7 与 Liquify 没做 |
| 7 | `persisted()` | 已完成 | `858c6e7d`、`d01a4e75` | M392 |
| 8 | 调试参数一次解析 | 部分完成 | `65132443`、`5fd991da` | 调试快捷键仍在 `ui/app/app.tsx:124-127` |
| 9 | 模糊画廊工厂 | 已完成 | `b1427a02`、`8ed75cba` | M392 |
| 10 | `ModalEdit` 注册表 | 已完成 | `4d7411c4` | M397 |
| 11 | 统一模态优先级 | 已完成 | `ad82348e` | M397 |
| 12 | `setActiveDocument` | 已完成 | `b8640a71` | M397 |
| 13 | `commands()` 缓存 | 已完成 | `6054aa98` | M397 |
| 14 | 菜单按顶层拆文件 | 已完成 | `7daff0cb` | M401 |
| 15 | UI 只经统一入口 | 已完成 | `81564f70`、`124fa93c` | M397 |
| 16 | 目录分组与组装根 | 部分完成 | `dbd4e64a` 至 `305df2ce` | `boot.ts`、`workerPreview.ts`、SVG 库没做 |
| 17 | 状态切片与 `DIALOG_IDS` | 已完成 | `a6fd58eb`、`3a5aaa3d` | M403 |
| 18 | 选项栏按工具拆组件 | 已完成 | `7fdbfe97` | M406 |
| 19 | `DocGpu` 拆分 | 已完成 | `0795ff02` 至 `ea60300c`、`e14754c3` 至 `e7742567`、`74b82740` | M404、M412、M414 |
| 20 | `DocumentSession` 拆分 | 已完成 | `6260ae09`、`7319ad8b` | M403、M414 |
| 21 | 视口端口、模块状态、文档参数 | 部分完成 | `c3060bfb`、`91a5a82c`、`c1827a5c`、`fc3d39e9` | 还有 16 个模块级 `let`，见 N1 |
| 22 | 第一批 `actions/` 单元测试 | 已完成 | `13d02fe2` | M397、M406 |
| 23 | 工具描述对象 | 已完成 | `3e91fa3e` 至 `8b282ce9`、`487392de` | M408、M412 |
| 24 | 稳定命令 id 与快捷键迁移 | 已完成 | `166a5eb0`、`e46ad5f8` | M411 |
| 25 | 按文档的 UI 状态 | 已完成 | `6bf199c8`、`5db29679`、`aaadf480`、`49292b68`、`d979a3ea` | M413、M418、M419 |
