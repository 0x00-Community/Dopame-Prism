# 原生 Worker 审计（2026-12-02）

范围：`native/src`（157 个文件，约 5.7 万行）、`native/include`（约 5.9 千行）、`native/tests`（约 3.3 万行）、`native/CMakeLists.txt`；基于 `main` `c078be9e`。只读审计，没有改代码。下文的源码路径默认相对 `native/`，行号指 `c078be9e`。

关注四件事：RAII 与异常安全、模块耦合、重复实现、目录结构。最后给出按顺序执行的小步重构计划。

## 0. 结论摘要

总体：基础设施层的 RAII 做得好——全仓库没有一处裸 `new` / `delete`，没有手写 `lock()` / `unlock()`，文件描述符、`mmap`、临时文件、zlib 流、stb 缓冲、线程都有专门的所有者类型，`editor_tests` 655 个测试在 macOS `leaks --atExit` 下 0 泄漏。问题集中在**直接调第三方 C API 的边缘代码**（文字引擎的 FreeType / HarfBuzz / CoreText / fontconfig、lcms2 校样），以及**少数异常会越过帧循环或被宽泛 `catch` 吞掉**的位置。耦合与重复是“主线跑得快”留下的典型形状：模型类型住在算子层、`Kernel` 是上帝对象、同一个 op 的元数据分在三张表里、7 份方框模糊、4 处手写的图层样式字段映射。

| # | 类别 | 级别 | 发现 | 位置 | 修法 | 计划步骤（§5） |
|---|---|---|---|---|---|---|
| R1 | RAII | 高 | 文字引擎的 FreeType / HarfBuzz / CoreText / fontconfig / `DIR*` 句柄全部手工释放（`font_source.cpp` 38 处、`layout.cpp` 2 处）；`Face` 持有三个裸句柄却没有析构函数，`faces_.push_back` 抛异常即泄漏；`CFRelease(nullptr)` 会崩 | `src/text/font_source.cpp:52`、`:183`、`:207`、`:249`、`:419`–`:439`、`:501`、`:529`；`src/text/text_internal.hpp:41` | `base/c_handle.hpp`：`CHandle<T, Fn>`（`unique_ptr` + 函数指针删除器）与 Apple 专用 `CFRef<T>`；`Face` 改成持有这些句柄 | 1 |
| R2 | RAII | 中 | `hb_buffer_t` 横跨 100 行、含多次 `push_back` 的循环后才 `hb_buffer_destroy` | `src/text/layout.cpp:165`–`:271`、`:281`–`:290` | `CHandle<hb_buffer_t, hb_buffer_destroy>` | 1 |
| R3 | RAII | 中 | lcms2：已有 `Lcms` 所有者结构，但 `make_synthetic_cmyk`、`icc_description` 没用它，手写 6 步清理；`Lcms::open` / `keep` 在 `push_back` 抛异常时泄漏刚建的句柄 | `src/base/proof_lut.cpp:21`–`:53`、`:205`–`:251`、`:380`–`:393` | `LcmsContext` / `LcmsProfile` / `LcmsPipeline` / `LcmsMlu` 句柄（同一个 `CHandle`），`Lcms` 改用它们 | 2 |
| R4 | 异常 | 中 | 帧循环外没有兜底：`main` 没有顶层 `try`；`Dispatcher::submit` 的 `waiting_.push_back` 抛 `bad_alloc` 会穿出循环 → `std::terminate`，Backend 只看到 SIGABRT，`journal.close_all()` 不执行 | `src/worker/main.cpp:210`–`:276`；`src/worker/service.cpp:685`、`:628`–`:632` | 循环内对 `submit` 兜底成 `OUT_OF_BUDGET` 回执；`main` 顶层 `catch` → 日志 + 退出码 + `close_all` | 4 |
| R5 | 异常 | 中 | 5 处解析器用 `catch (const std::exception &)` 把一切（含 `std::bad_alloc`）变成“不可读 / 降级”，内存不足被报成文件内容问题 | `src/document/psd_text.cpp:531`、`:565`；`src/document/psd_layers.cpp:734`；`src/assets/psd_descriptor.cpp:226`；`src/assets/psd_read.cpp:1011` | 先 `catch (const std::bad_alloc &) { throw; }`；解析错误统一成一个 `ParseError` | 5 |
| R6 | 资源寿命 | 低–中 | 52 处 `thread_local` 暂存缓冲（14 个文件）只增不减，随池线程活到进程结束，堆归还（§6.18）与历史预算都看不到它们 | 例 `src/operators/selection_feather.cpp:33`–`:39`、`src/operators/resize.cpp:374`–`:376`、`src/operators/effects.cpp:518` | `ScratchBuffer<T>`（线程局部、登记到池，堆归还时按阈值收缩） | 13 |
| C1 | 耦合 | 高 | 文档模型的类型（`LayerStyle`、`AdjustParams`、`FillLayer`、形状、智能对象、调色板……）定义在算子头文件里；`document.hpp` 直接包含 11 个 `operators/*.hpp`，`operators/smart_object.hpp` 还带 `Json` | `include/editor/document/document.hpp:3`–`:22`；`include/editor/operators/smart_object.hpp:3`、`:17` | 拆出 `include/editor/model/`（纯数据），算子只依赖模型 | 14 |
| C3 | 耦合 | 高 | `Kernel` 是上帝对象：40 个公开方法都收 `const Json &payload`，横跨 8 个源文件，直接依赖 journal、资产库、算子、协议帧常量 | `include/editor/document/kernel.hpp:58`–`:159` | JSON 方法适配移到 `worker/`，`Kernel` 拆成文档表 / 历史 / 持久化 / 读取 / 导出 | 20 |
| C5 | 耦合 | 中 | 一个 op 的元数据分在三处手工同步：`OpSpec`（各 `*_ops.cpp`）、允许键表 `op_keys.cpp`（139 项）、`registry.cpp` 里硬编码的二进制槽特例 | `src/document/ops/op_keys.cpp`、`src/document/ops/registry.cpp:69`–`:118` | `OpSpec` 带 `keys` 与 `binary_slots` | 17 |
| D1 | 重复 | 高 | 方框 / 类高斯模糊 7 份实现、3 种边界规则 | §3.1 | `operators/kernels/box_blur.hpp`，按边界规则与累加类型模板化 | 9 |
| D8 | 重复 | 高 | 图层样式字段映射 4 份手写（JSON 读 / 写、PSD 读 / 写），且投影与内阴影在每份里各抄一遍 | `src/document/style_args.cpp:206`、`:460`；`src/document/psd_layers.cpp:1030`、`:1279` | 投影 / 内阴影共用字段基类与公共字段读写函数 | 15 |
| D5 | 重复 | 中 | PSD 通道解码两份（整块 / 流式），`unpredict` 在整块路径里内联又抄一遍 | `src/assets/psd_read.cpp:38`–`:112` 对 `:160`–`:260` | 整块解码 = 计划 + 逐行解码全部行 | 8 |
| S1 | 结构 | 中 | `src/operators/` 71 个文件 2.5 万行平铺；`src/document/` 30 个文件混放模型、参数解析、Kernel、PSD 映射；`base/` 里有 lcms2 色彩管理；`editor_text` 不在 `docs/native.md` §1.1 的层表里 | §4 | 按子模块分目录、`color` 独立成库 | 18 |

## 1. RAII 与异常安全

### 1.1 方法与测量

- grep 全部资源获取点（脚本与输出在 `/Volumes/dopame/offload/audit-native/`：`resource-grep.txt`）：`new` / `delete`、`malloc` / `free`、`fopen`、`open` / `close`、`mmap`、zlib、lcms2、HarfBuzz、FreeType、stb、CoreFoundation、fontconfig、`opendir`、`std::thread`、`release()`、`lock()`。
- 逐个看错误路径与抛异常路径。注意这里的“泄漏”多数只在**抛异常时**发生（主要是 `std::bad_alloc`，以及 `fail()` 抛的 `Error`）；正常路径都释放了。
- 用 `leaks --atExit` 跑全部 `editor_tests`（本审计在 `/Volumes/dopame/offload/audit-native/build` 用 Release 重新编译）：655 个测试、0 个泄漏（`leaks-all.txt`，46.9 s）；文字、校样、PSD、PNG、TIFF、JPEG、journal、资产、恢复、智能对象几个子集单独跑也都是 0（`leaks-*.txt`）。这说明正常路径干净；抛异常路径没有测试覆盖，所以下面的发现靠读代码，不靠工具。macOS 上 ASan 没有 LeakSanitizer，Linux 容器里的 ASan + UBSan + LSan 在里程碑 361 跑过（`docs/native.md` §6.80），也没有报告。

### 1.2 已经做对的（保持）

| 资源 | 所有者 | 位置 |
|---|---|---|
| 文件描述符 | `UniqueFd`（只能移动，`noexcept`） | `include/editor/base/unique_fd.hpp` |
| 只读映射 + `pread` | `MappedFile` | `include/editor/base/mapped_file.hpp`、`src/base/mapped_file.cpp` |
| 临时文件 | `TempFile`（析构删除，`commit()` 保留，`moved_to()` 跟随 rename） | `include/editor/base/temp_file.hpp` |
| 响应二进制 / 页分配块 | `Blob`（`shared_ptr` + `page_free` 删除器）、`PageAllocator`、瓦片块 `TileBlockFree` | `include/editor/base/blob.hpp`、`memory.hpp`、`src/base/tile_store.cpp:19` |
| zlib | `InflateStream` / `DeflateStream`（不可复制，因为 `z_stream` 有回指） | `include/editor/assets/zlib_stream.hpp` |
| stb 缓冲 | `HeapPtr<T>`（`unique_ptr` + `heap_free`） | `src/assets/codec_internal.hpp:15` |
| 导出中途失败 | `OutputAsset`（析构时释放未关闭的输出） | `src/assets/asset_store.cpp:448` |
| 线程 | `ThreadPool`（构造一半失败也会 join）、`ReaderThread`（析构 stop + join）、`Dispatcher`（析构 join） | `src/scheduler/thread_pool.cpp:58`、`src/worker/main.cpp:109`、`src/worker/service.cpp:634` |
| 线程局部中断 | `InterruptScope`、`ThreadPool::Redirect` | `src/scheduler/thread_pool.cpp:43` |
| 目录遍历 | `unique_ptr<DIR, int (*)(DIR *)>` | `src/assets/journal.cpp:231` |
| 事务原子性 | `finish_commit` 用 `static_assert(is_nothrow_move_*)` 保证 journal 追加之后不会抛 | `src/document/kernel_history.cpp:222` |

`service.cpp` 的 `handle` / `begin` / `finish` / `refuse` / `fallback` 都是 `noexcept` 且内部 `catch (...)`，`absorb` 把异常类型映射到协议错误码（`MemoryRefusal` → `OUT_OF_BUDGET` 带 details、`Error` → 自身码、`Json::exception` → `INVALID_ARGUMENT`、`bad_alloc` → `OUT_OF_BUDGET`、其余 → `INTERNAL_ERROR`）。所以“请求处理”这一层满足“异常不越过帧循环”；R4 是循环本身。

### 1.3 违规清单

| # | 位置 | 资源 | 风险 | 修法 |
|---|---|---|---|---|
| R1.1 | `src/text/font_source.cpp:52`–`:87` `DirSource` 构造 | `DIR*`；两层循环里的 `FT_Face` | `files.push_back` 抛异常 → `DIR*` 泄漏；`df.family = …` / `df.postscript = …` 抛异常 → `FT_Face` 泄漏 | `CHandle<DIR, closedir>`；`FtFace = CHandle<FT_FaceRec_, FT_Done_Face>` |
| R1.2 | `font_source.cpp:113`–`:127`、`:150`–`:169` | 探测用 `FT_Face` | 当前两段之间没有会抛的调用，安全但模式易碎（`journal.cpp` 同一件事用了 `unique_ptr`） | 同上，统一写法 |
| R1.3 | `font_source.cpp:183`–`:201` `file_of` | `CFURLRef`、`CFStringRef ps` | `out.path = path`、`face_index_for(…)`、`cf_string(ps)` 都可能抛 → `ps` 泄漏 | `CFRef<CFStringRef>` |
| R1.4 | `font_source.cpp:207`–`:247` `CoreTextSource::resolve` | 6 个 CF 对象 | `CFDictionaryCreate` / `CTFontDescriptorCreateWithAttributes` 返回空时 `CFRelease(desc)`（`:219`）对空指针崩溃；`lower(cf_string(got))` 抛 → `got`、`base`、`name` 泄漏 | `CFRef<T>`（析构里判空） |
| R1.5 | `font_source.cpp:249`–`:280` `fallback` | `CFStringRef str`、`CTFontRef` | `CFStringCreateWithCharacters` 返回空时 `CFRelease(str)`（`:270`）崩溃 | `CFRef<T>` |
| R1.6 | `font_source.cpp:310`–`:399` `FontconfigSource` | `FcPattern*`、`FcCharSet*`、`FcFontMatch` 结果、`FcFreeTypeQuery` 结果 | `match` 里 `lower(...)`、`out.path = …` 抛 → `m`、`pat` 泄漏；`FcCharSetCreate` 返回值未检查。只在 Linux 编译，macOS 上的测试碰不到 | `CHandle<FcPattern, FcPatternDestroy>`、`CHandle<FcCharSet, FcCharSetDestroy>` |
| R1.7 | `src/text/text_internal.hpp:41` `Face`；`font_source.cpp:426`–`:439`、`:461`–`:503` | `FT_Face`、`hb_face_t*`、`hb_font_t*` | `Face` 无析构，释放写在 `FaceRegistry::~FaceRegistry` 的循环里；`open` 末尾 `faces_.push_back(std::move(face))`（`:501`）抛 → `unique_ptr<Face>` 删掉 `Face` 但三个句柄泄漏；`FT_Init_FreeType` 返回值未检查 | `Face` 的三个成员改成 `FtFace` / `HbFace` / `HbFont`；`FaceRegistry` 析构 `= default`，`FT_Library` 也用 `CHandle<FT_LibraryRec_, FT_Done_FreeType>`，并且注意成员顺序：库必须最后析构（声明在 `faces_` 之前） |
| R1.8 | `font_source.cpp:529`–`:563` `FaceRegistry::postscript` | `FT_Face f` + CoreText 对象 | `family = f->family_name`、`family = cf_string(fam)` 抛 → 全部泄漏 | 同上 |
| R2 | `src/text/layout.cpp:165`–`:271`、`:281`–`:290` | `hb_buffer_t*` | 循环里 `local.push_back`、`p.glyphs.push_back`、`p.clusters.push_back` 抛 → 缓冲泄漏 | `HbBuffer = CHandle<hb_buffer_t, hb_buffer_destroy>` |
| R3.1 | `src/base/proof_lut.cpp:41`–`:53` `Lcms::open` / `keep` | `cmsHPROFILE`、`cmsHTRANSFORM` | `profiles.push_back(p)` 抛 → `p` 泄漏 | 先用 `LcmsProfile` 接住再移入向量，或先 `reserve` |
| R3.2 | `proof_lut.cpp:205`–`:251` `make_synthetic_cmyk` | 上下文、占位配置文件、2 个 MLU、2 条管线 | 手写清理块；`bytes.resize(size)`（`:239`）抛 → 全部泄漏；`cmsMLUalloc` / `cmsPipelineAlloc` 返回值未检查 | 同一组句柄；结构 `Lcms` 已经在同一文件里，应复用 |
| R3.3 | `proof_lut.cpp:380`–`:393` `icc_description` | 上下文、配置文件 | `name = buf` 抛 → 泄漏 | 同上 |
| R4.1 | `src/worker/main.cpp:210`–`:276` | 进程级 | 没有顶层 `try`：`ThreadPool` / `ReaderThread` 构造（`std::thread`、`pipe` 失败抛 `system_error`）、帧循环里任何逃出的异常都 → `std::terminate`，`journal.close_all()`（`:273`）不执行，退出码是信号。journal 每次追加都 `fsync`，所以不丢数据，但 Backend 无法区分“崩溃”与“环境错误” | 顶层 `catch` → stderr 一行 + 退出码（例如 70）+ `close_all`；帧循环内对 `submit` / `poll` 兜底 |
| R4.2 | `src/worker/service.cpp:685` `Dispatcher::submit` | 排队 | `waiting_.push_back` 抛 `bad_alloc` → 穿出帧循环（R4.1）。请求已从读帧队列取出，既没回执也没排上 | `catch (const std::bad_alloc &)` → `service_.refuse(in, OutOfBudget, …)` 并 `emit_` |
| R4.3 | `service.cpp:628`–`:632` `Dispatcher` 构造 | 取消回调 | 先 `set_cancel([this] …)` 再起线程；`std::thread` 构造抛异常时析构不会运行，`Service` 里留下指向已销毁对象的回调 | 先起线程再登记，或构造失败时清回调 |
| R5 | `src/document/psd_text.cpp:531`、`:565`；`src/document/psd_layers.cpp:734`；`src/assets/psd_descriptor.cpp:226`；`src/assets/psd_read.cpp:1011` | 错误码映射 | `catch (const std::exception &)` 吞掉 `std::bad_alloc`，变成 `notes` 里的“unreadable”或解析失败；`Error` 也派生自 `std::exception`，以后若在这些路径加 `Interrupt::check()`，取消也会被吞掉 | 这些 `catch` 前加 `catch (const std::bad_alloc &) { throw; }` 与 `catch (const Error &) { throw; }`；长期把 `PsdError`、`ByteRangeError`、`std::runtime_error("EngineData…")` 收敛成 `base/` 里的 `ParseError : Error` |
| R6 | 52 处 `thread_local`（`move_pixels`、`mask_transform`、`effects`、`resize`、`selection_feather`、`flood`、`composite`、`transform`、`gradient`、`brush`、`selection`、`png_codec`……） | 暂存堆内存 | 只增不减，最大一次作业的峰值会被每个池线程永久保留；`release_free_heap` 只能归还空闲块，这些是“在用”的 | `ScratchBuffer<T>`：仍是线程局部，但登记到一个全局表，`Service` 做堆归还时（`service.cpp:606`–`:614`）把超过阈值的缓冲 `shrink_to_fit`；逐字节不变 |
| R7.1 | `src/document/psd_smart.cpp:216`–`:226` | 递归深度计数 `thread_local int nesting` | 手写 `++` / `--`，靠 `catch (...) { --nesting; throw; }` 维持；再加一个返回路径就会漏减 | `DepthGuard`（构造 `++`、析构 `--`） |
| R7.2 | `src/base/memory.cpp:213`–`:220`（Linux） | `FILE*` | 当前中间无会抛的调用；模式与全仓库不一致 | `CHandle<FILE, fclose>` 或改用 `UniqueFd` + `read` |
| R7.3 | `src/assets/journal.cpp:89`、`:93`、`:119`、`:184`、`:209`、`:221` | `errno` | `"…" + path + ": " + std::strerror(errno)`：`errno` 在拼接字符串（可能分配内存）之后才读（同文件 `:112`、`:147` 已先存 `saved`） | 统一先存 `errno` |

### 1.4 建议的包装（放在 `include/editor/base/`）

- `c_handle.hpp`：`template <auto Fn> struct FnDeleter { template <class T> void operator()(T *p) const noexcept { if (p) Fn(p); } };`，`template <class T, auto Fn> using CHandle = std::unique_ptr<T, FnDeleter<Fn>>;`（C++17 的 `auto` 非类型模板参数）。不同库的句柄别名放在各自模块的私有头里（`text_internal.hpp`、`proof_lut.cpp`），`base` 不包含第三方头。
- `cf_ref.hpp`（仅 Apple，放在 `src/text/` 私有）：`CFRef<T>`，析构判空后 `CFRelease`，`get()` / `release()`。
- `scope_guard.hpp`：只给计数器一类的“恢复原值”用（`DepthGuard`），不提供通用 `defer`，避免把清理逻辑写散。
- 不需要新的文件 / 映射包装：`UniqueFd`、`MappedFile`、`TempFile` 已够，问题只是 R7 两处没用。

## 2. 耦合

### 2.1 库与模块依赖图（实测）

按 `#include` 统计模块之间的边（`scripts/include_graph.py`，输出 `include-graph.txt`；数字 = 包含行数）：

```mermaid
graph TD
  worker["worker (editor_service + main)"] -->|4| document
  worker -->|1 blend 名表| operators
  worker -->|1 journal| assets
  worker -->|2| host
  ops["document/ops (22 文件)"] -->|56| document
  ops -->|97| operators
  ops -->|2| assets
  ops -->|1| text
  document -->|60| operators
  document -->|34| assets
  document -->|6 只为 kMaxBinBytes| host
  document -->|1| text
  operators -->|110| base
  operators -->|66| scheduler
  assets -->|42| base
  assets -->|3| scheduler
  text -->|2| base
  host -->|1| base
  base -->|2 tile_grid / color_profile| scheduler
```

库层次（CMake）：`editor_base`（`base` + `scheduler` + `host`，私有链接 lcms2）← `editor_ops`、`editor_io`（zlib）、`editor_text`（HarfBuzz / FreeType）← `editor_document` ← `editor_service` ← `editor-worker`。`editor_layer_check_*` 保证没有向上的链接引用，这一点是好的；下面的问题都在“同一方向内依赖过宽”。

被包含最多的头：`scheduler/thread_pool.hpp` 93、`operators/raster_ops.hpp` 72、`operators/selection.hpp` 69、`operators/blend.hpp` 50、`operators/layer_mask.hpp` 44、`document/args.hpp` 41。

### 2.2 问题与解耦方案

| # | 现状 | 后果 | 方案 |
|---|---|---|---|
| C1 | `include/editor/document/document.hpp:10`–`:20` 包含 `adjust`、`blend`、`blend_if`、`fill_layer`、`layer_mask`、`layer_style`、`overflow`、`palette`、`selection`、`shape`、`smart_object` 共 11 个算子头。图层的字段类型（样式、调整参数、填充、形状、智能对象）定义在算子层，与它们的光栅化函数同文件 | 任何算子头改动都会让 `document/`、`document/ops/`、`worker/` 全部重编；未来插件 C ABI 要暴露的“模型”与内部算子缠在一起；模型类型也就无法脱离算子库复用（测试、bench、将来的插件宿主） | 新建 `include/editor/model/`（纯数据 + 名字表，零 `.cpp` 或很少），把 `LayerStyle` 等结构体与枚举移进去；`operators/*.hpp` 只保留函数声明，包含 `model/`；`document.hpp` 只包含 `model/`。仅移动，逐字节不变 |
| C2 | `operators/smart_object.hpp:17` 的 `SmartFilter::args` 是 `Json`；`assets/psd_descriptor.hpp:12` 的 `Descriptor` = `nlohmann::ordered_json`；`text/text_layout.hpp` 收 `Json spec` | JSON 渗到算子、IO、文字三层；“`Json` 只在 document 及以上”的边界不存在 | `SmartFilter` 保存已解析的 `FilterParams`（解析留在 `document`）；文字接口收结构化的 `TextSpec`；`Descriptor` 作为 PSD 内部表示可以保留，但移出公共头（只给 `assets/psd_*` 与 `document/psd/` 用） |
| C3 | `Kernel`（`kernel.hpp:58`）40 个公开方法都是 `Reply f(const Json &payload)`，实现散在 `kernel.cpp`、`kernel_export.cpp`、`kernel_history.cpp`、`kernel_persist.cpp`、`kernel_read.cpp`、`kernel_proof.cpp`、`recovery.cpp`、`read_cache.cpp` | 协议解析与领域逻辑混在一起；任何新方法都改同一个头；`Kernel` 依赖 journal、资产库、算子、帧常量 | 两步：(1) 每个方法的 JSON 解析 / 回执组装移到 `worker/methods/*.cpp`，`Kernel` 暴露类型化接口；(2) `Kernel` 拆成 `DocumentTable`、`History`、`Persistence`（journal + 检查点 + 恢复）、`Readers`、`Exporters`，`Kernel` 只做组合 |
| C4 | `document/` 6 个 `kernel*.cpp` 包含 `host/frame.hpp`，只为 `kMaxBinBytes` | 领域层依赖传输层 | 帧大小上限移到 `include/editor/base/limits.hpp`，`frame.hpp` 也从那里取 |
| C5 | op 元数据三处：`OpSpec{name, fn, binary}`（16 个 `add_*_ops`，136 项）、`op_keys.cpp`（139 项）、`registry.cpp:69`–`:118` 硬编码 `stroke.apply` / `fill.content_aware` / `layer.style.set` 的二进制规则；页面 `ops.ts` 是第四处 | 新增 / 改名一个参数要改 2–4 个文件；条件二进制只能写特例 | `OpSpec{name, fn, keys, binary_slots(const Json &)}`，在各自 `add_*_ops` 里声明；`op_keys.cpp`、`op_takes_binary` / `op_binary_slots` 的特例删掉；`capabilities.list` 可顺带输出每个 op 的键，`tools/check-ops.ts` 就能连键一起对照 |
| C6 | `FilterParams`（`include/editor/operators/filter.hpp:206`，60 行字段）是所有滤镜共用的“大杂烩”，字段按滤镜复用含义（`distance` 在镜头光晕里是镜头编号，`smart_blur[1]` 是品质） | `parse_filter`（685 行）与 `apply_filter` / `apply_gallery` 通过隐含约定耦合；字段含义只能看两边代码对照 | 每种滤镜一个参数结构，`FilterParams` 变成 `kind` + `std::variant`（或按族分组）；解析与执行各查一张表 |
| C7 | 文字引擎是进程全局单例：`registry()`、`engine_mutex()`（`src/text/font_source.cpp:613`–`:621`），`set_text_font_dir` 改全局状态 | 所有文字调用串行；测试之间共享字体目录状态；`Kernel` 看不到这个依赖 | `TextEngine` 实例由 `Kernel`（或 `Service`）持有并注入；锁成为实例成员 |
| C8 | 图层样式的“影响范围”公式在 `effects_update.cpp:150`–`:185` `reach()` 里按效果重算一遍，必须与 `effects.cpp:780` `render_planes` 的收缩 / 模糊顺序保持一致 | 两处手工同步，改一个效果的算法容易漏改增量重算的范围（§6.29.1） | 每个效果一个描述（收缩、模糊 σ、位移），`render_planes` 与 `reach` 都从描述算 |
| C9 | 错误约定三种并存：抛 `Error`（`fail`）、抛 `PsdError` / `ByteRangeError` / `std::runtime_error`、返回 `bool` + `std::string &error` | 每个调用点要知道下层用哪种；R5 就是这样产生的 | 解析器内部可以继续抛，但跨模块边界只用 `Error`（含新的 `ParseError`）或 `bool` 二选一，并写进 `docs/native.md` §6.36 |

## 3. 重复

### 3.1 测量

- 逐行相同窗口（`scripts/dup.py`，忽略 `{`、`}`、`break;` 等平凡行）：8 行窗口完全相同的行占非平凡行的 1.1 %（498 / 44,265）；把标识符与数字归一后 10 行窗口占 2.6 %（1,157 行）。输出：`dup-exact-k8.txt`、`dup-norm-k10.txt`。
- 也就是说**逐字复制不多**；重复主要是“同一算法写了好几遍、每遍细节不同”，靠按函数名族群检索（`defs.txt`，2,028 个定义）再人工对照找到。下表的“相似度”是人工对照的结构相似度估计。

### 3.2 发现

| # | 内容 | 位置 | 相似度 | 差异（合并时必须保留才能逐字节不变） | 方案 |
|---|---|---|---|---|---|
| D1 | 方框模糊（含三次方框近似高斯） | `src/operators/filter.cpp:21`–`:90`（`box_plan` / `box_row` / `box_columns`，RGBA float，夹边）；`src/operators/effects.cpp:65`–`:176`（`box_radii` / `box_rows` / `box_cols` / `gaussian_like_blur`，单通道，越界按 0，`double` 累加）；`src/operators/focus_area.cpp:14`–`:63`（夹边，`double`，原地）；`src/operators/blend_stack.cpp:14`–`:40`（夹边）；`src/operators/grabcut.cpp:1310`（O(r) 朴素、收缩窗口）；`src/operators/selection_refine.cpp:15`–`:52` `box_mean`（收缩窗口）与 `:55` `gaussian`（三遍）；`src/operators/exposure_fusion.cpp:38` | 70–85 % | 边界规则（夹边 / 按 0 / 收缩窗口归一）、累加类型（`float` / `double`）、半径规划公式（`box_plan` 与 `box_radii` 不同）、并行粒度 | `operators/kernels/box_blur.hpp`：`box_pass<Edge, Acc, Channels>(src, dst, w, h, left, right, pool)`；半径规划两种都保留为具名函数 |
| D2 | Otsu 阈值 | `src/operators/focus_area.cpp:71`；`src/operators/grabcut.cpp:1332` | 约 70 % | 分箱：固定 [0, 1] 对按最大值归一 | 一个函数 + 分箱参数 |
| D3 | 一维平方距离变换（Felzenszwalb） | `src/operators/effects.cpp:21` `edt_1d`；`src/operators/quick_select.cpp:99` `distance_1d` | 约 90 % | 输入 `float` / `double`；结果是否夹到 1e20 | `template <class In> edt_1d(...)` + 夹值参数 |
| D4 | 不可分离混合的亮度 / 饱和度辅助函数 | `src/operators/brush_replace.cpp:24`–`:63`（`lum`、`clip_color`、`set_lum`、`sat`、`set_sat`）；`include/editor/operators/blend.hpp:215`–`:257`（`blend_lum`、`blend_clip_color`、`blend_set_lum`、`blend_set_sat`） | 约 85 % | `blend.hpp` 版本对 `l − n = 0`、`x − l = 0` 有保护，`brush_replace` 版本会除以 0；`set_sat` 两种写法在中间通道上的舍入不同 | 颜色替换改用 `blend.hpp` 版本（行为变化，只在退化输入上；单独提交并加测试） |
| D5 | PSD 通道解码 | `src/assets/psd_read.cpp:38`–`:112` `decode_channel`（`PsdPixels::Buffers`）；`:164`–`:260` `plan_channel` / `decode_rows`（`Streamed`）；`:92`–`:104` 与 `:201`–`:212` `unpredict` 逐行相同 | 约 75 % | RLE 行长校验写了两遍（`rle_rows` 与内联循环），错误信息相同 | 整块解码 = `plan_channel` + `decode_rows(0, h)` |
| D6 | 重采样抽头与双线性取样 | 抽头：`src/operators/transform.cpp:77` `axis_taps`（`float` 权重）与 `src/operators/mask_transform.cpp:46` `mask_taps`（`double`），核都是 `resize.cpp:449` `resample_kernel`。预乘双线性：`src/operators/liquify.cpp:19` `sample`、`src/operators/filter_art.cpp:305`、`src/operators/filter_distort.cpp:90` 与 `:255`、`src/operators/filter_extra.cpp:66` | 抽头 85 %；取样 60–80 % | 权重类型；越界规则（跳过 / 夹边）；`float` 与 `double` | `template <class W> axis_taps`；`bilinear_premul<Edge, T>` |
| D7 | 图层样式效果流水线 | `src/operators/effects.cpp:846`–`:870`（投影）与 `:872`–`:888`（外发光）的“扩展 → 距离 → 收缩 → `gaussian_like_blur`”；内阴影 / 内发光走 `edge_light` 又一遍；范围公式在 `effects_update.cpp:150` 再写一遍（C8） | 约 80 % | 各效果的覆盖率函数（`shape_coverage` / `glow_coverage`）与位移 | `choke_blur(cast, size, spread_pct, pool)` + 效果描述表 |
| D8 | 图层样式字段映射 | JSON 读 `src/document/style_args.cpp:206`（253 行）、JSON 写 `:460`（150 行）、PSD 读 `src/document/psd_layers.cpp:1030`（248 行）、PSD 写 `:1279`（181 行）；投影 / 内阴影结构 `include/editor/operators/layer_style.hpp:70` 与 `:102`（13 个字段里 11 个相同）；四份映射里投影与内阴影的块各自几乎相同（`style_args.cpp:211`–`:224` 对 `:281`–`:293`；`psd_layers.cpp:1131`–`:1141` 对 `:1143`–`:1153`；`:1293`–`:1307` 对 `:1308`–`:1321`） | 块与块 90 % | `spread` 对 `choke` 的字段名与 PSD 键（都是 `Ckmt`）；只有投影有 `layerConceals` | `ShadowFields` 公共基类 + 每份映射里的 `read_common` / `write_common`；`Descriptor` 是 `ordered_json`，**键的插入顺序决定 PSD 字节**，抽函数时顺序必须不变 |
| D9 | 滤镜参数 | `src/document/filter_args.cpp:13` `parse_filter` 685 行（内部 `:39` 与 `:592` 一段几乎相同）；`src/document/ops/op_keys.cpp` 的 `kFilterKeys` 再列一遍全部键；`src/operators/filter_art.cpp:124` `apply_gallery` 761 行（一个函数里 30 多种滤镜，`params.kind ==` 比较 107 处） | — | — | 见 C6；`apply_gallery` 拆成每个滤镜一个函数 + 分发表 |
| D10 | 手写字符串 → 枚举 | `src/document/` 里 118 处 `if (x == "name")` 链（`paint_ops.cpp` 16、`selection_ops.cpp` 16、`style_args.cpp` 15、`psd_layers.cpp` 11、`deep_ops.cpp` 10 ……），另有 54 处 `? "a" : "b"` 反向映射；`base/name_table.hpp` 的 `NameEntry` / `get_enum` 只用了 26 处 | — | 错误信息文字（`name_list` 生成“a、b 或 c”） | 改成名字表；错误信息有变化的单独提交 |
| D11 | op 登记样板 | 136 项登记里 39 项是形如 `[](OpContext &c, const Json &, const Json &args) { op_x(c, args); }` 的适配 lambda；`op_keys.cpp` 139 项与登记表平行 | — | — | `adapt<&op_x>()` 模板生成适配；键表并入 `OpSpec`（C5） |
| D12 | 缩略图（按块平均缩小） | `src/operators/raster_ops.cpp:395` `thumbnail` 与 `src/operators/layer_mask.cpp:133` 蒙版缩略图 | 约 90 % | 取样对象（RGBA 瓦片 / 8 位蒙版瓦片） | 按像素访问器模板化 |
| D13 | sRGB 传递函数 | `src/operators/gradient.cpp:420` `srgb_decode` 与 `src/operators/adjust.cpp:346` `srgb_to_linear` 逐字相同；`srgb_encode` 与 `linear_to_srgb` 只差一个 `clamp` | 95–100 % | `clamp` | 放进 `base/color_math.hpp` |
| D14 | 树 / 画框 / 火焰滤镜的“画布叠在原图上”收尾 | `src/operators/render_tree.cpp:431`–`:441`、`:461`–`:471` 及火焰 | 100 % | — | 一个 `over_source(cv)` 函数 |
| D15 | 窗口滤镜的开头（区域、扩边、读像素、读选区） | `src/operators/filter_blur.cpp:52`–`:66`、`:257`、`:376`；`src/operators/filter_stylize.cpp:211`–`:224` | 约 95 % | 扩边量 | 这些滤镜改用已有的 `run_window_filter`（§6.30.1） |
| D16 | 哈希 / 噪声 | `include/editor/operators/blend.hpp:70` `coord_hash`、`src/operators/filter_internal.hpp:84` `pcg_hash`、`src/operators/brush_heal.cpp:306` `cell_hash`、`src/operators/content_aware.cpp:40` `hash`、`src/operators/effects.cpp:652` `style_noise` | 结构相似、常数不同 | 输出决定像素，不能统一算法 | 只把它们集中到一个头文件并具名，不改算法 |

**已经抽象好的（不要再动）**：PackBits 只有 `src/assets/compression.cpp` 一份（PSD 读写、TIFF 共用）；zlib 分段解压 `inflate_exact` / `InflateReader` 一份；PNG 块 / JPEG 段遍历在 `codec_internal.hpp` 一份；16 位/通道用“低字节平面”（§6.64），算子没有 8 / 16 位两套循环，调整的 8 位与深色路径（`adjust.cpp:559` `target_of` 与 `:605` `target_of_deep`）共用同一组公式函数；滤镜有 `run_pixel_filter` / `run_window_filter` 骨架；混合模式 `dispatch_blend` 是模板实例表。

### 3.3 超长函数

`scripts/func_len.py`（`func-len.txt`）：1,778 个函数，≥ 300 行 9 个，≥ 200 行 16 个，≥ 150 行 31 个，≥ 100 行 68 个。≥ 300 行的：

| 行数 | 函数 | 位置 |
|---|---|---|
| 761 | `apply_gallery` | `src/operators/filter_art.cpp:124` |
| 685 | `parse_filter` | `src/document/filter_args.cpp:13` |
| 375 | `import_psd` | `src/document/psd_document.cpp:715` |
| 348 | `refine_selection_tiles` | `src/operators/selection_refine.cpp:342` |
| 348 | `export_psd` | `src/document/psd_document.cpp:1104` |
| 339 | `restore_journal` | `src/document/recovery.cpp:337` |
| 308 | `write_psd` | `src/assets/psd_write.cpp:289` |
| 304 | `render_planes` | `src/operators/effects.cpp:780` |
| 301 | `refine_level` | `src/operators/grabcut.cpp:928` |

前两个是“一个 `switch` 装几十种滤镜”，按 C6 / D9 拆表即可；其余是流水线式长函数，按阶段拆出具名静态函数（仅移动）。≥ 1,000 行的文件 11 个，最大 `src/operators/grabcut.cpp` 1,759 行。

## 4. 目录结构

现状（`src/`）：

| 目录 | 文件 | 行数 | 库 |
|---|---|---|---|
| `base/` | 9 | 1,959 | `editor_base` |
| `scheduler/` | 1 | 176 | `editor_base` |
| `host/` | 1 | 163 | `editor_base` |
| `operators/` | 71 | 25,387 | `editor_ops` |
| `assets/` | 14 | 5,300 | `editor_io` |
| `text/` | 7 | 1,949 | `editor_text` |
| `document/` | 30 | 12,834 | `editor_document` |
| `document/ops/` | 22 | 8,062 | `editor_document` |
| `worker/` | 2 | 1,050 | `editor_service` / 可执行 |

问题：

- **S1 `operators/` 平铺 71 个文件**：前缀里 `filter_*` 14 个、`selection_*` 6 个、`brush_*` 5 个、`mask_*` 3 个、`effects*` 3 个，其余 30 多个各自一个名字（`grabcut`、`max_flow`、`quick_select`、`edge_map`、`segment_internal.hpp` 其实是同一个“分割”子系统；`liquify`、`perspective_warp`、`transform`、`rotate`、`resize`、`overflow`、`mask_transform` 是“几何”）。按文件名找不到归属。
- **S2 `document/` 混四件事**：模型（`document`、`layer_tree`、`path`、`vector_mask`、`duotone`、`psd_kept`）、JSON 参数（10 个 `*_args.cpp`）、Kernel（6 个 `kernel*.cpp`、`recovery`、`read_cache`、`history_memory`、`transaction`）、PSD 映射（`psd_document`、`psd_layers`、`psd_text`、`psd_smart`，约 4,600 行）。
- **S3 目录与库不一一对应**：`scheduler/`、`host/` 各一个文件却是独立目录，编进 `editor_base`；`base/` 里有 lcms2 校样（`proof_lut.cpp`）与色彩配置文件（`color_profile.cpp`），而 `color_convert.cpp` 在 `operators/`，`color_ops.cpp` 在 `document/ops/`——色彩管理分在三层。
- **S4 PSD 分在两层**：字节层 `assets/psd_read.cpp`、`psd_write.cpp`、`psd_descriptor.cpp`；映射层在 `document/` 平铺。
- **S5 私有头命名不一**：多数叫 `*_internal.hpp`，但有 `src/assets/compression.hpp`、`src/document/ops/op_context.hpp`、`src/text/line_break.hpp`。
- **S6 文档与代码不同步**：`docs/native.md` §1.1 的层表没有 `editor_text` / `src/text/`；§1.2 说 `src/document/ops/` 有“78 种 op”，登记表现在是 136 项。

建议的目标结构（每一步都只是 `git mv` + 改包含路径 + CMake 源列表；库边界不变，只有 `color` 是新库）：

```
include/editor/  与 src/ 一一对应
  base/        错误、内存、瓦片、文件包装、编码、limits.hpp、c_handle.hpp
  scheduler/   线程池、中断（仍编进 editor_base）
  host/        DPF1 帧（仍编进 editor_base）
  model/       纯数据：样式、调整参数、填充、形状、智能对象、调色板、蒙版结构（C1）
  color/       color_profile、proof_lut、color_convert（新库 editor_color，私有链接 lcms2）
  operators/
    composite/ blend、blend_if、composite、raster_ops、render_tree?、overflow、plane
    paint/     brush*、erase、retouch、flood、gradient、move_pixels
    filter/    filter*、focus_area、exposure_fusion、bitmap_mode、palette、stack_mode、blend_stack
    adjust/    adjust、adjust_auto、mask_lut、match_color
    selection/ mask、selection*、layer_mask、mask_transform
    segment/   grabcut、max_flow、quick_select、edge_map、find_photos、segment_internal
    geometry/  transform、rotate、resize、liquify、perspective_warp、seam_carve、align
    style/     effects、effects_update、fill_layer、shape、smart_object
    kernels/   box_blur、edt、resample taps、bilinear（新，D1/D3/D6）
  assets/
    png/ jpeg/ tiff/ gif/  codec 与 compression
    psd/       psd_read、psd_write、psd_descriptor
    store/     asset_store、journal
  text/
  document/
    model/     document、layer_tree、path、vector_mask、duotone、history_memory
    args/      *_args
    psd/       psd_document、psd_layers、psd_text、psd_smart、psd_kept
    kernel/    kernel*、recovery、read_cache、transaction
    ops/
  worker/
    methods/   （§5 步骤 20 之后）每组协议方法的 JSON 适配
tests/  同上分子目录（tests/operators/filter/…），共享 support/ 不动
```

## 5. 重构计划

原则：每个里程碑单独可合并、过门禁；**移动与行为变化分开提交**（AGENTS.md）；凡是动到像素路径的，`bun run perf` 的输出摘要必须不变。

验证手段缩写：

- **check**：`bun run check`（含 native 构建 + `editor_tests`、`check-docs`、`check-ops`，最后一步 `tools/psd-oracle.py --quiet`）。
- **oracle**：`tools/psd-oracle.py <editor-worker>` 逐文件对比上一个提交的 Worker（`opened` / `within3` 与每个文件的最大差都不变；degraded 计数不变）。
- **perf**：`bun run perf`（`editor-bench --gate` 24 个摘要相同、无超时）。
- **san**：`SANITIZE=1 tools/build-native.sh`（ASan + UBSan，`native/build-asan/`）。
- **gcc**：Arch x86_64 容器里 GCC 16 构建 + 测试（podman `dopame-build`，§6.80 的配方；Linux 才编 fontconfig 路径，里程碑 385 修过一个只在 GCC 出现的 `-Wextra` 错误，所以动到头文件 / 模板的都要跑）。
- **leaks**：macOS `leaks --atExit -- native/build/editor_tests`（应保持 0）。
- **fuzz**：`EDITOR_FUZZ` 构建跑现有语料一遍（§12），动 PSD / 描述符解析时用。

| 步骤 | 里程碑 | 类型 | 做什么 | 新抽象 | 必须逐字节不变 | 验证 | 规模 |
|---|---|---|---|---|---|---|---|
| 1 | 文字引擎句柄 | 行为中性 | `text/` 全部 FreeType / HarfBuzz / CF / fontconfig / `DIR*` 改为所有者类型；`Face` 持有句柄，`FaceRegistry` 析构 `= default`；检查 `FT_Init_FreeType` 返回值 | `base/c_handle.hpp`（`CHandle<T, Fn>`）、`src/text/cf_ref.hpp`（`CFRef<T>`） | 文字布局与光栅（`test_text_layout`、PSD 文字测试） | check、leaks、san、**gcc（唯一能编到 fontconfig 分支的地方）** | S |
| 2 | lcms2 句柄 | 行为中性 | `Lcms`、`make_synthetic_cmyk`、`icc_description` 用同一组句柄；`open` / `keep` 先接住再入向量 | `LcmsContext` 等 `CHandle` 别名（`proof_lut.cpp` 私有） | 合成 CMYK 配置文件字节、校样 LUT（`proof_*` 测试） | check、leaks、san、gcc | S |
| 3 | 小件 | 行为中性 | `psd_smart` 的 `DepthGuard`；`memory.cpp` 的 `FILE*`；`journal.cpp` 6 处先存 `errno` | `base/scope_guard.hpp`（只含 `DepthGuard` 类计数器） | 全部 | check、gcc | S |
| 4 | 帧循环兜底 | 行为变化（只在故障路径） | `Dispatcher::submit` / `poll` 的分配失败 → `OUT_OF_BUDGET` 回执；`Dispatcher` 构造先起线程再登记取消；`main` 顶层 `catch` → stderr + 退出码 + `journal.close_all()`；`docs/protocol.md` 写明退出码 | 无 | 正常路径的全部回执 | check（加一条用故障注入的服务测试：让 `waiting_` 入队抛 `bad_alloc`，断言回执与 revision）、`editor_e2e`、gcc | S |
| 5 | 解析器异常映射 | 行为变化（只在内存不足时） | 5 处宽 `catch` 前重抛 `bad_alloc` / `Error`；新增 `ParseError : Error`（`INVALID_ARGUMENT`），`PsdError`、`ByteRangeError`、`EngineData` 的 `runtime_error` 改派生自它（`catch` 点不变） | `ParseError` | 所有现有错误码与消息（hostile fixtures） | check、oracle、fuzz、san | S |
| 6 | 帧上限常量下沉 | 仅移动 | `kMaxJsonBytes` / `kMaxBinBytes` → `base/limits.hpp`；6 个 `kernel*.cpp` 不再包含 `host/frame.hpp` | `base/limits.hpp` | 全部 | check、gcc | S |
| 7 | 逐字相同的重复先合 | 仅移动 | D13 sRGB → `color_math.hpp`；D14 `over_source`；D12 缩略图模板；D16 哈希集中到 `operators/kernels/hash.hpp`（不改算法） | `operators/kernels/` 目录 | 全部像素 | check、perf、gcc | S |
| 8 | PSD 通道解码合一 | 行为中性 | `decode_channel` 改为 `plan_channel` + `decode_rows(0, h)`；删内联 `unpredict` | 无 | PSD 读出的每个像素、每条错误消息 | check、oracle、fuzz、san | M |
| 9 | 方框模糊族 | 行为中性（逐个调用点迁移，一处一提交） | D1 的 7 份 → `box_pass<Edge, Acc, Channels>`；D2 Otsu；D3 EDT | `operators/kernels/box_blur.hpp`、`edt.hpp` | 滤镜、样式、对焦区域、堆栈、GrabCut、选择并遮住的全部输出 | check、perf（每一步）、gcc；`editor-bench --styles` 时间不退步 | M |
| 10 | 效果流水线 | 行为中性 | D7：`choke_blur` + 效果描述表，`render_planes` 与 `effects_update::reach` 共用描述（C8） | 效果描述表 | 样式栅格、增量重算范围（`test_styles` 里的增量 = 全量对照） | check、perf、oracle（样式文件） | M |
| 11 | 颜色替换用 `blend.hpp` 的 HSL 辅助 | 行为变化（退化输入） | D4；先加覆盖 `l = n`、`x = l` 的测试再换 | 无 | 非退化输入的颜色替换输出 | check、perf | S |
| 12 | 重采样抽头 / 双线性 | 行为中性 | D6：`axis_taps<W>`、`bilinear_premul<Edge, T>` | `operators/kernels/resample.hpp` | 变换、蒙版变换、液化、几个扭曲滤镜 | check、perf、gcc | M |
| 13 | 暂存缓冲 | 行为中性（内存曲线变化） | 52 处 `thread_local` → `ScratchBuffer<T>`；堆归还时收缩 | `base/scratch.hpp` | 全部像素 | check、perf（时间不退步）、san；记录一次大文档操作后的 footprint | M |
| 14 | 模型类型独立 | 仅移动 | C1：结构体与枚举移到 `include/editor/model/`；`document.hpp` 只含 `model/`；`SmartFilter` 先保留 `Json`（C2 的类型化另起一步） | `include/editor/model/` | 全部 | check、gcc、`editor_layer_check_*` | M |
| 15 | 样式映射去重 | 行为中性 | D8：`ShadowFields` 基类；四份映射各抽 `read_common` / `write_common`；`ordered_json` 键顺序不变 | 无 | `layer.style.get` 的 JSON、导出 PSD 的字节（往返测试比较字节）、导入结果 | check、oracle、`tools/psd-check.py` | M |
| 16 | 名字表 | 行为变化（错误消息文字） | D10：118 处 `if` 链按文件逐个换成 `NameEntry` 表 | 无 | 成功路径全部；错误码不变，消息可能变 | check（测试里断言的消息同步改）、`test_op_sweep` | M |
| 17 | op 元数据合一 | 行为中性 | C5 / D11：`OpSpec{name, fn, keys, binary_slots}`；删 `op_keys.cpp` 与 `registry.cpp` 的特例；`adapt<&op_x>()` | 新 `OpSpec` | `capabilities.list` 的 op 名列表、每个 op 的允许键、二进制槽数 | check（`check-ops`、`every_op_declares_its_argument_keys`、`test_op_sweep`）、gcc | L |
| 18 | 目录重组 | 仅移动（一个子目录一提交） | §4 的目标结构；`docs/native.md` §1 同步（补 `editor_text`、op 数）；`color/` 成为 `editor_color` 库并加 `editor_layer_check_color` | `editor_color` | 全部 | check（`check-docs` 会抓文档里的旧路径）、gcc、perf | L |
| 19 | 滤镜参数与 `apply_gallery` | 先移动后变化 | 先把 `apply_gallery` 每个分支抽成函数（仅移动）；再 C6 的按滤镜参数结构（行为中性，`parse_filter` 跟着拆） | 滤镜描述表 | 全部滤镜输出与错误消息 | check、perf、`test_filter` | L |
| 20 | `Kernel` 拆分 | 先移动后变化 | C3：先把 JSON 适配移到 `worker/methods/`（移动），再拆 `DocumentTable` / `History` / `Persistence` / `Readers` / `Exporters` | 上述类 | 全部回执、journal 文件字节、恢复结果 | check、`editor_e2e`、`test_recovery`、san、gcc | L |
| 21 | 文字引擎实例化 | 行为中性 | `TextEngine` 由 `Kernel` 持有；全局 `registry()` / `engine_mutex()` 删除 | `TextEngine` | 文字布局与光栅 | check、gcc | M |

先后的理由：1–5 是 RAII 与异常安全，改动小、风险低、对用户可见的稳定性收益最大；6–7 是零风险的去重，给后面的 `kernels/` 目录开头；8–13 是带逐字节约束的算法合并，每步都有 `perf` 摘要兜底；14 之后是结构性改动，量大，放在重复消掉之后做，移动的文件更少、冲突更少。

## 6. 产物

脚本与原始输出在 `/Volumes/dopame/offload/audit-native/`：

| 文件 | 内容 |
|---|---|
| `scripts/include_graph.py`、`include-graph.txt` | 模块间包含边与每条边的来源文件 |
| `scripts/func_len.py`、`func-len.txt` | 函数长度（支持多行签名） |
| `scripts/dup.py`、`dup-exact-k8.txt`、`dup-norm-k10.txt` | 相似行窗口检测（逐字 / 归一） |
| `defs.txt` | 2,028 个函数定义的名字与位置（找同名族群用） |
| `resource-grep.txt` | 资源获取点 grep |
| `leaks-all.txt`、`leaks-*.txt` | `leaks --atExit` 结果（Release 构建，`build/`） |

未做：没有在 Linux 上跑 LeakSanitizer（macOS 上 ASan 不带 LSan）；没有做故障注入去实际触发 R1–R5 的抛异常路径，这些结论来自读代码；没有跑 `bun run perf` 与 PSD 对照（本审计不改代码）。
