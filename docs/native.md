# 原生 Worker（`editor-worker`）

C++17 实现的 S2–S5：文档图、事务、undo/redo、稀疏瓦片存储、CPU 算子（golden 参考实现）、PNG 编解码、journal。线协议以 [protocol.md](protocol.md) 为准，本文只写 Worker 内部怎么做、为什么这样做、测出来多少。

- 进程模型：Backend 拉起 `editor-worker --data-dir <dir>`，stdin/stdout 走 DPF1 帧，stderr 只写日志。stdin 到 EOF 后答完已读到的请求、关闭 journal，退出码 0（ARCH ADR-005）。
- 构建：`tools/build-native.sh`（CMake ≥ 3.20 + Ninja，Release `-O2`，`-Wall -Wextra -Werror -ffp-contract=off`）→ `native/build/` → 跑 ctest → 复制到 `public/bin/darwin-arm64/editor-worker`（755）。
- 依赖：`native/third_party/`（nlohmann/json 3.11.3、stb_image 2.30、stb_image_write 1.16，均未修改）+ 系统 zlib（macOS SDK 自带的 `libz.tbd`，见 §6.4）。找不到 zlib 时 PNG 导出自动退回 stb_image_write。

## 1. 模块地图

| 文件 | 层 | 职责 |
|---|---|---|
| `include/editor/geometry.hpp` | — | `IRect` 与求交、合并、64 位裁剪 |
| `include/editor/status.hpp`、`src/assets/status.cpp` | — | `StatusCode`（协议错误码）、`Error` 异常、`retryable` 规则 |
| `include/editor/tile_store.hpp`、`src/assets/tile_store.cpp` | S2 | 256² RGBA8 瓦片、`Raster`（稀疏瓦片网格 + 写时复制）、瓦片内非透明包围盒 |
| `include/editor/png_codec.hpp`、`src/assets/png_codec.cpp` | S2 | PNG 解码（stb_image，只编进 PNG 解码器）、并行 PNG 编码（行滤波 + 分块 zlib）、stb 编码参考 |
| `include/editor/sha256.hpp`、`src/assets/sha256.cpp` | S2 | 自写 SHA-256：ARMv8 SHA2 指令路径 + 可移植路径 |
| `include/editor/journal.hpp`、`src/assets/journal.cpp` | S2 | `<data-dir>/journal/<document_id>.wal` 追加写 + `fsync` |
| `include/editor/blob.hpp` | S2 | 响应二进制的共享所有权（幂等缓存重放时不复制） |
| `include/editor/thread_pool.hpp`、`src/scheduler/thread_pool.cpp` | S5 | 固定线程池，`parallel_for`（原子计数领取任务，调用线程也干活） |
| `include/editor/blend.hpp`、`src/operators/blend.cpp` | S4 | 13 种混合模式、§6 合成公式、`v/255` 查表、8 位量化 |
| `include/editor/brush.hpp`、`src/operators/brush.cpp` | S4 | §5 笔刷 / 橡皮（按瓦片分箱、按瓦片并行） |
| `include/editor/raster_ops.hpp`、`src/operators/raster_ops.cpp` | S4 | 读写像素、填充（直写 / source-over）、清除、平移、向下合并、区域合成、缩略图 |
| `include/editor/document.hpp`、`src/document/document.cpp` | S3 | `Layer` / `DocState` / `Document` / `HistoryEntry`，状态差分（affected）、generation 分配、变化瓦片枚举、快照 JSON |
| `include/editor/args.hpp`、`src/document/args.cpp` | S3 | JSON 参数校验（类型、范围、颜色、矩形），错误统一成 `INVALID_ARGUMENT` |
| `include/editor/transaction.hpp`、`src/document/transaction.cpp` | S3 | 事务头解析、策略检查、多二进制拆分、14 种 op 的应用 |
| `include/editor/kernel.hpp`、`src/document/kernel.cpp` | S3 | 文档表、ID 分配、各方法的语义（commit / undo / redo / 读像素 / 导出……）、journal 记录 |
| `include/editor/frame.hpp`、`src/host/frame.cpp` | S1 | DPF1 帧读写（`writev` 一次写出头 + JSON + 二进制）、超限帧丢弃 |
| `include/editor/service.hpp`、`src/worker/service.cpp` | worker | 信封校验、`protocol_version`、`deadline_ms`、幂等缓存、方法分发、`worker_ms` |
| `src/worker/main.cpp` | worker | 参数（`--data-dir`、`--threads`、`--verbose`）、读帧线程 + 有界队列、请求循环、退出码 |
| `tests/*.cpp`、`tests/harness.hpp` | — | 单元测试（自写断言框架）+ 端到端测试（拉起真实进程） |
| `bench/bench.cpp` | — | `editor-bench` 基准与 profile 循环（不进 ctest） |

CMake 目标：`editor_core`（S1–S5 全部，静态库）、`editor_service`（`service.cpp`，依赖 core）、`editor-worker`、`editor_tests`、`editor_e2e`、`editor-bench`。

## 2. 数据结构

### 2.1 瓦片与 `Raster`

- `Tile`：`uint8_t px[256*256*4]`（直通 alpha、sRGB 编码值）+ `bounds`（瓦片内 alpha≠0 像素的包围盒）。
- `Raster`：画布尺寸 + `tiles_x × tiles_y` 个 `shared_ptr<Tile>`。**空指针 = 全透明**（稀疏）。画布不是 256 的倍数时，边缘瓦片超出画布的部分恒为 0，所有写操作都先裁到画布。
- 写入：`Raster::writable(tx, ty)` —— 空则分配全零瓦片；`use_count() > 1`（被别的状态共享）则先克隆，这就是写时复制。写完调用 `finish(tx, ty)` 重算 `bounds`，**整块所有字节都是 0** 时释放成空指针。
  - 只看 alpha 不够：橡皮按 §5 保留 `C = C_l`，alpha 为 0 的像素可能还带颜色字节。为了让 `layer.read` 返回的字节与公式逐位一致，只有全零瓦片才释放；`bounds` 仍按 alpha≠0 计算。
- 并行写不同瓦片是安全的：每个任务只改自己的网格槽位；同一个 `Tile` 被多个槽位共享时（整层填充会共享），`use_count` 只会被别的任务调小，不会出现“看到 1 但其实还有人引用”的情况。
- `layer.create` 的 `fill`、文档白底：所有完整的内部瓦片共享**同一块** `Tile`，16384² 白底只占一块 256 KiB。

### 2.2 文档、历史与 undo

```
Document { id, name, width, height, revision, generation_clock,
           DocState state,                      // 当前：vector<Layer>，自底向上
           vector<HistoryEntry> history, cursor }
Layer    { id, name, visible, opacity(double), blend, generation, Raster raster }
HistoryEntry { transaction_id, label, origin, revision,
               DocState before, after,          // 只是瓦片指针网格的拷贝
               pixel_rects, touched }
```

- 事务：`work = doc.state`（拷贝指针网格，不拷像素）→ 按顺序应用 op（写入时 COW）→ 任一 op 抛错就丢弃 `work`，文档原样不动（原子性是结构上保证的，不需要回滚代码）→ 成功则写 journal → `history.resize(cursor)`（丢掉 redo 分支）→ 追加 `{before = 旧 state, after = work}` → 安装。
- undo / redo：安装 `entry.before` / `entry.after` 的拷贝。因为 COW，`before` 里的瓦片从未被改过，所以 undo 后像素与提交前**逐位相同**（测试 `service_undo_redo_bit_identical` 用 `layer.read` 与 `composite.read` 逐字节比较）。
- 内存：每条历史只多占“这一步改过的瓦片”，没改的瓦片在所有状态间共享。历史条数不设上限（见 §10）。
- `revision`：创建时 0，commit / undo / redo 各 +1，永不复用。
- `generation`：文档级单调时钟。凡是像素可能变化的图层（`affected.rects` 里有它，或它是新出现的图层）都拿一个新值，**undo/redo 也拿新值**，所以 `(layer_id, generation)` 永远唯一对应一份像素，页面可以拿它做缓存键。
- `bounds`：各瓦片 `bounds` 的并集，生成快照时现算（最多 4096 块，很便宜）。

### 2.3 affected（回执）

由“前后两个状态的差分”统一算出，commit 与 undo/redo 共用 `diff_states(from, to, pixel_rects, touched)`：

- `created` / `deleted`：图层 ID 集合之差；`structure`：有增删、公共图层相对顺序变了、或名称 / 可见性 / 不透明度 / 混合模式变了。
- `objects`：公共图层中元数据变了、像素矩形非空、或被 op 指定为 target 的。
- `rects`：op 在执行时累积的每层“可能变化的像素”包围矩形（笔刷 = 所有印点包围盒之并，裁到 clip 与画布；平移 = 旧 bounds ∪ 新 bounds；填充 / 清除 = 裁剪后的矩形；合并 = 上层 bounds）；新出现的图层用它的 `bounds`。undo/redo 复用该条历史的 `pixel_rects`（变化区域相同）。

### 2.4 journal

`<data-dir>/journal/<document_id>.wal`，每行一个 JSON，写完 `fsync` 后才回复：

| kind | 何时 | 内容 |
|---|---|---|
| `create` / `open_png` | 建文档 | `snapshot` + 全部非空瓦片的摘要 |
| `commit` | 每次提交 | `transaction`（请求里的原始控制 JSON）+ 本次写过的瓦片 |
| `undo` / `redo` | 每次撤销 / 重做 | `transaction_id` + 本次变化的瓦片 |

瓦片记录：`{"layer_id", "tx", "ty", "sha256"}`（瓦片索引，`tile_size: 256`）；变成全透明的瓦片 `sha256: null`。“写过的瓦片” = 前后状态里指针不同的瓦片，所以同一块被多层共享时只算一次哈希；哈希在线程池上并行。摘要缓存在 `Tile` 上（`digest` / `digest_valid`）：共享中的瓦片不可变，任何写入都要先经过 `Raster::writable()`，那里把缓存作废；所以 undo/redo 恢复的是早已哈希过的瓦片，不再重算（undo 从 ~0.9 ms 降到 ~0.16 ms）。写失败会截回原长度并返回 `INTERNAL_ERROR`，**此时状态不安装**（先落盘、后生效）。`document_id` 每个 Worker 会话从 `D1` 重新编号，所以同名文件可能含多个会话的记录（每段以 `create`/`open_png` 开头）；v1 不做恢复。

### 2.5 幂等缓存

`Service` 里一个 FIFO（256 个 key）。只对 `document.create`、`document.open_png`、`edit.commit`、`edit.undo`、`edit.redo` 生效。缓存“执行过的”结果：成功，或不可重试的错误（例如 `REVISION_CONFLICT`）；`DEADLINE_EXCEEDED` 这类可重试错误不缓存，否则重试永远失败。重放时 `result`/`error` 与二进制原样返回，`request_id`/`trace_id`/`worker_ms` 用本次请求的，并附加 `"replayed": true`。

## 3. 线程

- **读帧线程**：阻塞读 stdin，读完一帧记下时间戳（`deadline_ms` 从这里起算）放入有界队列（≤ 8 帧且 ≤ 512 MiB）。
- **主线程**：按序取帧 → `Service::handle` → `writev` 写回。所有文档状态只在这个线程上改，不需要锁。
- **线程池**（S5）：`hardware_concurrency()` 个参与者（含调用线程，M4 上 = 10）。`parallel_for(n, fn)`：原子计数器领任务，调用线程同时干活，最后等所有已领任务完成；任务里抛的第一个异常在调用线程重新抛出；在池内再调 `parallel_for` 会串行执行（不会死锁）。
- 并行的地方：笔刷（按瓦片，工作量大的先做）、合成 / 导出（按瓦片）、`layer.read`（按瓦片）、填充 / 清除 / 平移 / 合并 / 写像素（按瓦片）、缩略图（按输出行）、PNG 编码（滤波按 16 行、压缩按 ~1 MiB 块）、journal 瓦片哈希（按瓦片）。

## 4. 方法 → 代码

| 方法 | 入口 | 说明 |
|---|---|---|
| `session.handshake` | `Service::handshake` | `protocol_versions` 不含 `"1.0"` → `UNSUPPORTED`；`capabilities` 是特性字符串，`simd` = `neon`，`threads` = 池大小 |
| `capabilities.list` | `Service::capabilities` | 方法表、`supported_ops()`、`blend_mode_names()` |
| `job.cancel` | `Service` | 恒 `{cancelled:false}`（没有长任务） |
| `document.create` | `Kernel::create_document` | 一个 `Background` 层；`white` / `transparent` / `[r,g,b,a]` 直写；尺寸 ≤ 0 → `INVALID_ARGUMENT`，> 16384 → `OUT_OF_BUDGET` |
| `document.open_png` | `Kernel::open_png` | 先 `stbi_info` 查尺寸再解码；不是 PNG → `INVALID_ARGUMENT` |
| `document.snapshot` / `document.close` | `Kernel::snapshot` / `close_document` | close 关闭 journal fd，文件保留 |
| `document.export_png` | `Kernel::export_png` | 全画布 `composite_region` → `encode_png` |
| `layer.read` | `Kernel::layer_read` → `read_pixels` | 不传 `rect` = 全画布；输出 > `max_bin` → `OUT_OF_BUDGET` |
| `composite.read` | `Kernel::composite_read` → `composite_region` | 同上 |
| `layer.thumbnail` | `Kernel::layer_thumbnail` → `thumbnail` | `max` 默认 64，范围 1..1024 |
| `edit.validate` | `Kernel::validate` | 与 commit 完全相同的检查 + 在副本上真跑一遍，返回 `warnings`（例如某 op 没有影响任何像素），状态不变 |
| `edit.commit` | `Kernel::commit` | 顺序：解析（`INVALID_ARGUMENT`）→ 策略（`PERMISSION_DENIED`）→ `expected_revision`（`REVISION_CONFLICT`）→ 拆分二进制 → 应用 op → 差分 → journal → 安装 |
| `edit.undo` / `edit.redo` | `Kernel::step_history` | 没有可撤销 / 可重做的 → `INVALID_ARGUMENT` |
| `history.list` | `Kernel::history` | 全部条目（含可 redo 的）+ `cursor` |

op（`transaction.cpp::apply_one`）：`layer.create`、`layer.delete`、`layer.duplicate`、`layer.rename`、`layer.opacity.set`、`layer.visibility.set`、`layer.blend.set`、`layer.reorder`、`layer.translate`（`translate_raster`）、`layer.merge_down`（`merge_onto`）、`stroke.apply`（`apply_stroke`）、`fill.apply`（`fill_over`）、`pixels.clear`（`clear_pixels`）、`image.place`（`decode_png` + `write_pixels`）。未知 op → `UNSUPPORTED`；target 不存在 → `NOT_FOUND`；错误消息带 `operations[i] (op): ` 前缀。

信封（`Service::handle`）：JSON 解析失败 / 不是对象 → `INVALID_ARGUMENT`（`request_id: null`）；`protocol_version` 不是 `"1.0"` → `UNSUPPORTED`，不做任何事；超出 `max_json`/`max_bin` 的帧被读掉丢弃并回 `OUT_OF_BUDGET`；帧魔数错误无法再同步，回一帧 `INVALID_ARGUMENT` 后以退出码 2 结束。任何异常都在 `handle` 内变成错误码（`bad_alloc` → `OUT_OF_BUDGET`，其他 → `INTERNAL_ERROR`），不会穿出帧循环。

## 5. 与 contracts 的对应

`packages/contracts/EditorKernelContracts.hpp` 是设计契约，Worker 走 JSON 线协议，没有实现 `IEditorKernel` 这个 C++ 接口。名称对应：

| 契约 | Worker |
|---|---|
| `StatusCode::{Ok, InvalidArgument, RevisionConflict, PermissionDenied, OutOfBudget, Unsupported, Interrupted, InternalError}` | `editor::StatusCode` 同名枚举值，另加 `NotFound`、`DeadlineExceeded`（protocol §2 有这两个码） |
| `Snapshot` / `LayerSummary{id, name, visible, opacity}` | 快照 JSON 的 `nodes[]`（多出 `kind`、`parent_id`、`blend_mode`、`generation`、`bounds`） |
| `EditTransaction` / `PolicyContext{origin, principal, granted_scopes, user_approved}` | 事务 JSON；`TxHeader`；`policy{principal, scopes, approved}` |
| `CommitReceipt{status, new_revision, id}` | 回执 JSON `{transaction_id, revision, journal_id, affected, snapshot}` |
| `TileRef{x, y, digest_sha256}` | journal 瓦片记录 `{layer_id, tx, ty, sha256}` |

`edit-transaction.schema.json` 的 op 枚举与 `native-rpc.schema.json` 的方法枚举还是早期版本（例如没有 `stroke.apply`、`document.create`），Worker 按 protocol.md 实现。

## 6. 算法要点

### 6.1 笔刷 / 橡皮（§5）

- 全部 `float`，按 §5 的书写顺序计算；整个工程用 `-ffp-contract=off` 编译，禁止编译器把 `a*b+c` 合成 FMA，否则 CPU 结果会随编译器 / 优化级别漂移。`v/255` 用 `constexpr` 生成的表（编译期 IEEE 除法，与运行时 `float(v)/255.0f` 逐位相同）。
- 印点包围盒：像素 `x` 可能被影响当且仅当 `|x+0.5-cx| < r`，取 `[floor(cx-r-0.5), ceil(cx+r-0.5)+1)`（多留 1 像素余量），再裁到 `clip ∩ 画布`。clip 按像素中心判断（整数 clip 时就是普通半开矩形）。
- 分箱：每个印点按包围盒挂到覆盖到的瓦片上（保持印点原顺序，乘积顺序与公式一致）。瓦片按“Σ 包围盒 ∩ 瓦片面积”从大到小排序后交给线程池（最大任务先做，大小核混合时尾巴最短）。
- 每块瓦片：线程局部的 256×256 `float` 缓冲 `P[] = 1`（只初始化各印点包围盒的并集）；对瓦片内每个印点，只在其包围盒 ∩ 瓦片内循环，`P *= 1 - flow·a(d)`。这个内层循环被向量化（`fsqrt.4s` + 2×`fdiv.4s`）。超出半径的像素 `a = 0`、因子恰为 1，乘上去不改变 `P`，所以只遍历包围盒与遍历全部印点逐位相同（测试 `brush_tiled_parallel_matches_reference` 拿逐像素、逐印点的朴素实现做逐字节比较）。
- 之后 `S = (1-P)·opacity`，`S == 0` 的像素不动；否则按 brush / eraser 公式写回并量化 `floor(clamp(v)*255+0.5)`。
- 只有存在 `S > 0` 的像素时才对瓦片做 COW（`writable`），所以落在印点包围盒角上、实际没被覆盖的瓦片不会被复制，也不会进 journal。写完调用 `finish` 更新 `bounds`。
- `opacity == 0` 或 `flow == 0` 时直接返回空矩形，不碰任何瓦片。

### 6.2 合成（§6）

- 每块瓦片一个 SoA 浮点累加器（R、G、B、A 四个平面），从透明开始，自底向上叠可见且 `opacity > 0` 的图层，最后量化成 RGBA8。
- 每行先把源像素转成 `v/255` 浮点（向量化的除法，逐位等于查表），再用模板化的混合函数计算，循环用 `#pragma clang loop vectorize(enable)` 强制向量化（clang 的代价模型默认认为不划算，实测向量化更快）。
- 源 alpha 为 0 的像素（以及整块空瓦片、瓦片 `bounds` 之外的像素）跳过。按公式此时 `Co = (ab·Cb)/ab`，与 `Cb` 至多差 1 ulp，量化后实际不会变；跳过使空白区域零成本。
- `fill.apply` 与 `layer.merge_down` 用同一套逐像素公式（normal / 上层混合模式与不透明度），源 alpha 为 0 的像素不动，所以合并空白区域是逐位不变的。

### 6.3 缩略图

宽高按比例缩进 `max × max`（不放大：小于 `max` 的图层原尺寸返回）。输出像素 `(ox, oy)` 覆盖源区间 `[ox·W/tw, (ox+1)·W/tw)`（整数），盒式滤波在**预乘**空间做（`Σ c·a / Σ a`，`Σ a / n`），避免透明像素把颜色拉黑。

### 6.4 PNG

- 解码：`stb_image`（`STBI_ONLY_PNG`），一律转成 RGBA8。16 位 PNG 会被 stb 降到 8 位；gAMA/iCCP 等色彩块被忽略（按 sRGB 处理）。
- 编码（`encode_png`）：自己写 PNG 容器，行滤波用 libpng 的启发式（5 种滤波各算一遍残差绝对值和，取最小，按 16 行一组并行），压缩按 ~1 MiB 一块并行做原始 deflate（pigz 的做法：每块用前一块末尾 32 KiB 作字典，非末块 `Z_SYNC_FLUSH` 字节对齐，末块 `Z_FINISH`），各块的 adler32 / crc32 用 `adler32_combine` / `crc32_combine` 拼起来，写成一个 IDAT。zlib 级别 3（见 §7 的级别对比）。输出用 Python `zlib`（校验 CRC 与 adler32）和 macOS `sips` 读过。
- 偏差说明：任务原文是“PNG 编解码用 stb”。stb_image_write 单线程、4096² 照片类图像要 ~1.2 s，太慢，所以编码换成上述并行实现（用的是 macOS SDK 自带的系统 zlib，不是下载的依赖）；stb 编码保留为 `encode_png_stb`（测试里交叉验证、bench 里做对照），CMake 找不到 zlib 时 `encode_png` 自动退回 stb。

### 6.5 SHA-256

`Sha256` 类，流式 `update`/`finish`。在 `__ARM_FEATURE_SHA2`（Apple Silicon 默认开启）下用 `vsha256hq_u32` / `vsha256h2q_u32` / `vsha256su0q_u32` / `vsha256su1q_u32`，否则用可移植实现。测试覆盖 FIPS 180-2 的向量（空串、`abc`、448 位消息、一百万个 `a`）以及硬件路径与可移植路径在多种长度、分段方式下结果一致。

## 7. 测量

机器：Apple M4（4 性能核 + 6 能效核，共 10 核），macOS 26.5，Apple clang 21.0.0，Release `-O2`。被测对象：`editor_service` 进程内调用（`Service::handle`，含 JSON 解析 / 序列化、journal 哈希与 `fsync`，**不含**管道传输）；`worker_ms` 与外部计时一致。命令：

```bash
tools/build-native.sh
native/build/editor-bench --iterations 15 --dump native/build/bench-export.png
```

导出的 `bench-export.png` 另外用 Python 逐块核对过 CRC（`zlib.crc32`）、用 `zlib.decompress` 解开 IDAT（会校验 adler32）并检查长度 = `h·(4w+1)`，再用 `sips -g pixelWidth` 读取，都通过。

场景（`bench/bench.cpp`）：4096² 文档，底层是程序生成的“照片类”图像（渐变 + 正弦纹理 + ±4 噪声，经 `document.open_png` 打开），其上 4 层：空的 Paint 层、整层填充的 multiply / screen(0.7) / overlay(0.35) 层 —— 合成时 5 层都参与。笔刷：size 100、hardness 0.8、2000 个印点从 (0,0) 均匀排到 (4096,4096)。

机器负载：同机还有其他会话在编译（`rustc`），负载在 5–60 之间波动，单次窗口之间同一指标能差 ±50%。下面的“最终”数据是 2026-11-21 20:18–20:20 的 3 轮（每轮开始前等 1 分钟负载 < 6，轮内负载 5.8–8.4），每轮 15 次取中位数，表中给 3 轮中位数的中位数和 3 轮里的最小单次。`worker_ms` 与外部墙钟只差 JSON 序列化后的几微秒，表中不重复列。

| 场景（4096²） | 中位数 | 最小 | 备注 |
|---|---|---|---|
| `apply_stroke` 算子，空图层（2000 印点，size 100，hardness 0.8） | 3.4 ms | 2.5 ms | 3 轮中位数 2.67 / 3.69 / 3.43 |
| `apply_stroke` 算子，不透明图层（含 COW 克隆约 48 块） | 3.7 ms | 2.7 ms | 4.77 / 3.23 / 3.72 |
| `edit.commit`（同一笔，含 JSON 解析 4000 个坐标、journal：约 48 块 SHA-256 + 一行 JSON + `fsync`、回执与快照） | 5.8 ms | 4.4 ms | 6.96 / 5.52 / 5.83 |
| `edit.undo`（撤销这一笔，摘要命中缓存） | 0.16 ms | 0.10 ms | |
| `composite.read` 全画布，5 层（normal 照片 + 空层 + multiply + screen 0.7 + overlay 0.35） | 41 ms | 35 ms | 较安静时（20:00，负载 ~6，同一实现）测到过 28.8 ms |
| `layer.read` 全图层（64 MiB 输出） | 2.6 ms | 2.2 ms | 只是 Worker 内部；过管道见下 |
| `document.export_png`（上述 5 层合成 + 编码，22.1 MB） | 271 ms | 258 ms | 270.7 / 439.8 / 266.2；较安静时测到过 194 ms |
| 对照：stb_image_write 编码照片层（单线程） | 1221 ms | 1210 ms | 输出约 26–31 MB |

PNG 编码级别（只编码照片层 4096²，不含合成；滤波 10–13 ms，其余是 deflate）：

| zlib 级别 | 中位数 | 大小 |
|---|---|---|
| 1 | 74 ms | 19.29 MB |
| **3（默认）** | 175 ms | 18.45 MB |
| 6 | 593 ms | 16.42 MB |

级别 3 比 6 快 3.4 倍、文件大 12%；交互式编辑器的导出选 3。改 `kPngDefaultLevel` 即可。

经真实进程与管道（`editor-bench --worker native/build/editor-worker`：bench 拉起 Worker，读写真 DPF1 帧；“往返”= 写请求帧到读完响应帧）：

| 场景 | 往返中位数 | 其中 `worker_ms` |
|---|---|---|
| `edit.commit` 笔刷（2000 印点） | 6.1 ms | 5.8 ms |
| `layer.read` 全图层 64 MiB | 11.4 ms | 1.7 ms（其余是管道传输，整体约 5.9 GB/s） |
| `layer.read` 256×256 | 0.06 ms | 0.01 ms |

笔刷算子的线程扩展（`apply_stroke` 空图层，60 次中位数，20:17 负载 ~6）：1 线程 14.3 ms，2 线程 7.2，4 线程 3.7，6 线程 3.5，8 线程 2.8，10 线程 2.7。前 4 个线程（性能核）线性；10 线程是单线程的 5.3 倍，约为 4P+6E 理论能力的 80%。

SHA-256 吞吐（单核，64 MiB）：ARMv8 SHA2 路径 2.0 GB/s，可移植路径 0.35 GB/s。

## 8. Profile

命令（profile 期间 bench 进程在循环里跑，`sample` 每 1 ms 采一次全部 11 个线程，5 秒）：

```bash
native/build/editor-bench --loop stroke --seconds 10 &      # 只循环 apply_stroke（4096²，2000 印点）
sample $(pgrep -f "editor-bench --loop stroke") 5 -file native/build/profile-stroke.txt
native/build/editor-bench --loop commit --seconds 10 &      # edit.commit + edit.undo 交替
sample $(pgrep -f "editor-bench --loop commit") 5 -file native/build/profile-commit.txt
native/build/editor-bench --loop composite --seconds 12 &   # composite.read 全画布
sample $(pgrep -f "editor-bench --loop composite") 5 -file native/build/profile-composite.txt
```

下面是 “Sort by top of stack” 的样本数（`dab_row` 等被内联进了任务 lambda，所以 lambda 本身就是印点内层循环）。

**笔刷（第一版）**：任务 lambda 29506，`__psynch_cvwait` 8928（工作线程空等），`Raster::finish` 737，`__bzero` 111。
- 反汇编确认印点内层循环已向量化（`fsqrt.4s`、2×`fdiv.4s`）。但写回像素的那段是标量，每个被改的像素做 4 次 `v/255` 除法 + 3 次除以 A。→ 改成 `constexpr` 生成的 `v/255` 表（与运行时除法逐位相同，测试覆盖全部 256 个值）。
- 空等：一笔对角线只碰到约 16 块“重”瓦片（对角线上）+ 30 块“轻”瓦片，10 个线程里 6 个是能效核，尾巴拖在慢核上。→ 瓦片按工作量从大到小派发。
- 又试了把每块瓦片切成 32 行一带分别派发（三段：并行 COW → 并行算带 → 并行 finish），交替 A/B 5 轮 × 60 次：按瓦片 2.61–2.96 ms，按带 2.72–2.85 ms，没有收益，且会给最后没被改的瓦片也做 COW，**已撤回**。上面的线程扩展数据说明剩下的空等主要是大小核差异与两次迭代之间主线程的串行部分（分箱、释放上一轮的瓦片），`sample` 自身的挂起也算在里面。
- 最终版：任务 lambda 28034，`cvwait` 10525，`finish` 563（每块 64K 字节扫描 bounds），其余都 < 120。

**提交路径（commit + undo 循环）**：笔刷 lambda 18132，`cvwait` 15309，`Sha256::compress` 4364，`finish` 367，nlohmann 的 `grisu2`（journal 里把坐标写回 JSON）+ 词法分析（解析请求）合计约 300，`fsync` 35。
- SHA-256 是笔刷之后的第二热点（约占忙碌样本的 18%）。规范要求每块写过的瓦片都要摘要，这部分省不掉；但第一版在 undo/redo 时把恢复回来的瓦片又算了一遍。→ 在 `Tile` 上缓存摘要，`writable()` 时作废：undo 从 0.9 ms 降到 0.16 ms。
- JSON 解析 / 序列化与 `fsync` 都不到 2%，暂不处理。

**合成**：第一版是交错 RGBA 浮点累加器 + 逐像素函数，4096² 5 层约 45 ms（当时机器负载较高）。编译器报告（`-Rpass-missed=loop-vectorize`）说逐像素循环“代价模型认为不划算”，没有向量化。→ 累加器改成 SoA 四平面，混合循环加 `#pragma clang loop vectorize(enable)`（变成 4 路）。之后的 profile：screen 9418、multiply 7978、normal 7448、overlay 5481（各模式的逐像素函数），输出量化循环 5193，`vector::assign`（累加器清零）434，`cvwait` 671（负载均衡良好）。
- 输出量化循环（四个平面交错写成 RGBA8）同样没有向量化。→ 拆成每个平面一个量化循环（16 路）再交错写出；源像素的 `v/255` 也改成可向量化的除法。
- 这几步都是在高负载下、同一窗口先后运行对比的：单线程 8 秒内 24 → 28 次，10 线程 6 秒内 131–142 → 147–174 次，每步大约 15–20%，噪声大，只作方向参考。

**PNG 导出**：第一版用 stb_image_write 要 1.7 s（4096²、5 层）。换成并行编码后第一版是 857 ms，其中滤波 133 ms（每个字节一次 `switch` 选滤波器）、deflate（级别 6）524 ms。→ 5 种滤波各写一个专用循环（滤波降到 9–17 ms）、默认级别改为 3（见 §7 的对比），现在是 ~270 ms，其中合成约 40 ms、编码约 175 ms，其余主要是两块 64 MiB 临时缓冲（合成结果、滤波结果）的分配与首次写入，未单独测量。

## 9. 协议解读与偏差

protocol.md 没写死、按“最简单的读法”实现的地方（同时列在交付报告的 protocol questions 里）：

1. **幂等重放**：返回缓存的 `result`/`error` 与二进制，但 `request_id`、`trace_id`、`worker_ms` 用本次请求的，另加 `"replayed": true`。只缓存成功和不可重试的错误。key 不区分方法。
2. **`deadline_ms`**：`已等待 ≥ deadline_ms` 即超时，所以 `deadline_ms: 0` 必然 `DEADLINE_EXCEEDED`。只在开始执行前检查。
3. **没有可撤销 / 可重做的条目** → `INVALID_ARGUMENT`。
4. **尺寸**：`width`/`height` ≤ 0 → `INVALID_ARGUMENT`；> 16384（含 PNG 尺寸）→ `OUT_OF_BUDGET`；读像素的输出 > 256 MiB → `OUT_OF_BUDGET`。
5. **`layer.read` / `composite.read` 的 `rect` 可省略**（= 全画布）；与画布不相交时返回 `rect {0,0,0,0}`、`stride 0`、空二进制。
6. **缩略图不放大**（小于 `max` 的图层按原尺寸返回），盒式滤波在预乘空间做。
7. **`layer.merge_down`**：上层隐藏时不参与合成但仍被删除；下层自己的 opacity / 混合模式 / 可见性不变；最底层 → `INVALID_ARGUMENT`。
8. **`layer.create` 的 `fill` 与文档背景是直写**（不是 source-over），`fill.apply` 才是按 §6 normal 公式叠到图层像素上；`fill.apply` 颜色 alpha 为 0 时不改变任何像素。
9. **合成跳过源 alpha 为 0 的像素**（公式结果与 `Cb` 至多差 1 ulp）。
10. **橡皮保留颜色字节**（`C = C_l`），所以 alpha 为 0 的像素可能带颜色；只有整块全零才释放瓦片。页面合成时这些像素不可见。
11. **`clip`** 允许非整数，按像素中心是否在矩形内判断；`clip: null` 或缺省 = 不裁剪。橡皮的 `color` 可省略。
12. **事务字段**：`schema_version` 可省略，给了就必须是 `"1.0"`；`transaction.document_id` 可省略，给了必须与 `payload.document_id` 相同；缺 `policy` → `PERMISSION_DENIED`，字段类型错 → `INVALID_ARGUMENT`；未知 op → `UNSUPPORTED`；op 的 `target_id` 对 `layer.create` / `image.place` 不需要。检查顺序：解析 → 策略 → revision → 各 op。
13. **`image.place`** 的二进制规则严格按“本事务里 `image.place` 的个数”判断：1 个就是整段 PNG，≥ 2 个就是 `u32 count | (u32 len | bytes)×count` 容器。`name` 默认 `"Image"`，`x`/`y` 默认 0。
14. **`generation`** 用文档级时钟，undo/redo 也发新值（不恢复旧值）；新出现的图层（含 undo 删除操作而恢复的图层）也发新值。
15. **affected**：`objects` = 元数据或像素变化、或被 op 指定为 target 的已存在图层；新建图层只出现在 `created`，其 `rects` 是它的 `bounds`；被删图层不给 `rects`。
16. **`edit.validate`** 在副本上完整执行事务（因此会消耗图层 ID；含 `image.place` 时也需要附带二进制）。
17. **握手的 `capabilities`** 是特性字符串（`transactions`、`undo`、`journal`、`idempotency`、`png`、`composite`、`thumbnail`、`tiles-256`）。
18. **帧错误**：魔数错误 → 回一帧 `INVALID_ARGUMENT` 后退出码 2；stdin 在帧中途 EOF → 丢弃半帧，退出码 0；stdout 写失败 → 退出码 1。
19. **journal** 额外记录 `create` / `open_png`；瓦片坐标是瓦片索引；释放的瓦片记 `sha256: null`。
20. **PNG 编码**不用 stb（见 §6.4），解码仍用 stb。

## 10. 已知限制 / 未实现

- 历史条数不设上限，内存随“改过的瓦片”增长（COW 只存变化的瓦片；4096² 上一笔 2000 印点约 48 块 = 12 MiB）。没有按内存预算裁剪历史。
- journal 只写不读：v1 不做恢复（protocol §7）。`fsync` 在 macOS 上不等于落到盘片（需要 `F_FULLFSYNC`，慢一个数量级），这里按协议用 `fsync`。
- `deadline_ms` 只在开始执行前检查；执行中的操作不可中断，`job.cancel` 恒返回 `false`。
- 只有 `raster` 图层；没有组、蒙版、调整层、文字。`parent_id` 恒为 `null`。
- 色彩：只有 sRGB 编码值上的合成（`blend_space: srgb-nonlinear`），不做色彩管理；打开 PNG 时忽略嵌入的 ICC / gAMA。
- 单进程单会话：`session_id` 只回显，不区分会话；文档只存在内存里。
- 没有 SIMD 手写内核：向量化依赖 clang 自动向量化（已用编译器报告核对过笔刷内层与合成内层确实是 4 路 NEON）。
- `-ffp-contract=off` 依赖 clang/gcc 语义；换编译器需要重新核对 golden 测试。

## 11. 测试

`ctest --test-dir native/build`：

- `unit`（`editor_tests`，31 个用例）
  - 笔刷 golden：单印点 `(10.5, 10.5)`、size 20（r = 10）、红色画在透明层上，`A = S`、颜色保持 255：
    - hardness 0（inner 0）：d = 0 → 255；d = 0.2 → `1-0.2²(3-0.4) = 0.896` → 228；d = 0.5 → 0.5 → 128；d = 0.8 → 0.104 → 27；d = 1 → 不动。
    - hardness 0.5（inner 0.5，印点 `(11, 10.5)`）：d = 0.25 → 255；d = 0.55 → t = 0.1 → 0.972 → 248；d = 0.75 → t = 0.5 → 128。
    - hardness 1（inner = 1-1/r = 0.9）：d = 0.8 → 255；d = 1 → 不动。
    - flow 0.5：单印点 → 128；两个重合印点 → `1-0.5²` = 0.75 → 191；opacity 0.5 → 128；两个不同印点交换顺序结果逐字节相同。
    - 不透明红底上 opacity 0.5 的蓝 → `(128, 0, 128, 255)`；橡皮 0.5 → alpha 128、颜色不变；橡皮 1 → `(255, 0, 0, 0)`（保留颜色字节）。
    - clip 外与 `S = 0` 的像素逐位不变（包括 alpha 为 0 但带颜色的像素）；3 组随机参数（含 clip、橡皮）在 700×530（跨瓦片）上与朴素参考实现逐字节一致；`quantize8(v/255) == v` 对全部 256 个值成立。
  - 混合模式：13 种模式在 `(Cb, Cs) = (0.2, 0.6)`、`(0.8, 0.3)` 以及 color-dodge / color-burn / soft-light 的分支边界上与手算的 W3C 值比较（误差 ≤ 1e-5）；部分 alpha 的公式（multiply，ab = as = 0.5 → 0.30667）；`composite_region` 的字节结果（multiply 0.2×0.6 → 31，opacity 0.5 → 41，screen → 173）。
  - 事务：第二个 op 非法 → 文档与 revision 不变、journal 行数不变；`REVISION_CONFLICT`；缺 `document:write` 与 agent 未批准 → `PERMISSION_DENIED`；幂等重放（create / undo / 错误结果）与 256 个 key 的淘汰。
  - undo/redo：图层像素与合成逐字节恢复；undo 掉建层后 `deleted` / redo 后 `created`；新提交后 redo 分支丢弃；删除图层再 undo 恢复结构与像素；generation 单调增。
  - 其余：所有 op、`edit.validate` 的 warnings、`image.place`（单个与多二进制容器）、导出 PNG 解码后等于 `composite.read`、`document.open_png` 往返、journal 记录内容（undo 记录的瓦片摘要等于创建时的摘要）、PNG 编解码往返（含 3 块并行压缩）、SHA-256、线程池（每项恰执行一次、嵌套、异常传播）、COW。
- `e2e_worker`（`editor_e2e <editor-worker>`）：真实进程 + 管道 + DPF1 帧：握手 → 建文档 → 建层 → 提交笔刷 → `layer.read` 校验像素 → 一次写入 3 个请求（undo、read、export）验证按序应答 → 关闭 stdin → stdout EOF、退出码 0 → journal 有 4 行合法 JSON；另起一个进程写入错误魔数 → 收到错误帧、退出码 2。
