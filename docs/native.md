# 原生 Worker（`editor-worker`）

`editor-worker` 是编辑器的 C++17 原生进程，负责架构里的 S2 到 S5：文档图、事务、撤销与重做、稀疏瓦片存储、CPU 算子、图像编解码和 journal。文档的唯一真值在这里，页面上的 GPU 预览只是近似，提交后由 Worker 算出的像素替换（[gpu.md](gpu.md) §8 说明两边怎样对拍）。

本文只写 Worker 内部的结构、做法、原因与测量。进程之间怎样协作见 [architecture.md](architecture.md)，线协议以 [protocol.md](protocol.md) 为准。

## 进程与构建

App Backend 用 `editor-worker --data-dir <dir>` 拉起 Worker。请求和回执都走 stdin 与 stdout 上的 DPF1 帧，stderr 只写日志。stdin 读到 EOF 时，Worker 先答完已经读到的请求，再关闭 journal，然后以退出码 0 退出（ARCH ADR-005）。

构建由 `tools/build-native.sh` 完成。脚本先在 `native/build/` 里编译，跑完 ctest 之后才把可执行文件复制到页面能找到的位置。设置 `SANITIZE=1` 时，脚本改为构建带 ASan 与 UBSan 的版本，它只跑测试，不复制（§11）。

| 项目 | 取值 |
|---|---|
| 构建系统 | CMake ≥ 3.20 与 Ninja |
| 构建类型 | Release，`-O2` |
| 警告与浮点选项 | `-Wall -Wextra -Werror -ffp-contract=off` |
| 构建目录 | `native/build/` |
| 消毒构建目录 | `native/build-asan/` |
| 安装位置 | `public/bin/<os>-<arch>/editor-worker`，权限 755 |
| macOS 的平台目录 | `darwin-arm64` |
| Linux 的平台目录 | `linux-arm64` 或 `linux-x64` |
| 支持的编译器 | Apple clang、GCC ≥ 14、clang ≥ 20 |

clang 19 及更早的版本在配置阶段就会报错，原因和 Linux 上需要的系统包都在 §6.80。

Worker 用到的第三方代码如下。仓库里的副本都没有修改过。

| 依赖 | 版本 | 来源 | 链接它的库 |
|---|---|---|---|
| nlohmann/json | 3.11.3 | `native/third_party/json.hpp` | 只有头文件，各层都用 |
| stb_image | 2.30 | `native/third_party/stb_image.h` | `editor_io` |
| stb_image_write | 1.16 | `native/third_party/stb_image_write.h` | `editor_io` |
| Little CMS | 2.16 | `native/third_party/lcms2/`（§6.84） | `editor_color`，私有 |
| zlib | 系统自带 | macOS 上是 SDK 的 `libz.tbd`（§6.4） | `editor_io` |
| HarfBuzz | macOS 上从源码构建 15.2.0，其他平台用系统库 | CMake 下载或系统包 | `editor_text`，私有 |
| FreeType | 系统库 | 系统包 | `editor_text`，私有 |

zlib 是可选的。找不到它时 PNG 导出退回 stb_image_write，只是编码不再并行。

## 怎样读这份文档

§1 到 §5 描述现在的代码，改动结构时应当同时更新它们。§6 以后是按时间累积的工程记录，每一条写于对应的里程碑，里面的数字和前后对比反映当时的状态，后来的重构不回头改写。所以要找某个功能现在在哪个文件，应当以 §1 和 §13 为准。要知道它为什么这样做、测出来多少，再去读 §6 与 §7 里对应的条目。

| 节 | 内容 | 什么时候读 |
|---|---|---|
| §1 结构 | 库、目录、op 登记、协议方法适配、`Kernel` 的部件 | 第一次读代码，或者要加文件、加方法、加 op |
| §2 数据结构 | 瓦片与 `Raster`、文档与历史、回执的 `affected`、journal、幂等缓存 | 改文档模型或存储 |
| §3 线程 | 读帧线程、主线程、job 线程、取消、线程池 | 改长任务或并行 |
| §4 方法到代码 | 每个协议方法的入口函数与错误码 | 查某个方法的实现 |
| §5 与契约的对应 | `packages/contracts/` 里的设计契约和 Worker 的名字对照 | 对照契约 |
| §6 算法要点 | 每种算子和格式的做法与原因，按里程碑追加 | 改某个算子之前 |
| §7 测量 | 性能数字与测量方法 | 判断改动有没有变慢 |
| §8 Profile | 采样与火焰图的做法 | 找热点 |
| §9 协议解读与偏差 | protocol.md 没写清楚的地方怎样理解 | 行为与协议看起来不一致时 |
| §10 已知限制 | 内存、性能、行为、格式、色彩与持久化上仍然成立的限制 | 规划工作 |
| §11 测试 | 测试的组织与运行方式 | 加测试 |
| §12 fuzz 与性质测试 | `editor-fuzz`、8 位与 16 位的性质测试、日志回放 | 改解析器 |
| §13 文件索引 | 每个源文件的职责与实现要点 | 找某个函数或类型在哪里 |

§6 的编号有两处不连续：有两个 §6.84（渐变插值与 CMYK 软校样），§6.41 排在 §6.86 之后。引用时以标题为准。

## 1. 结构

Worker 的源码分成四层：入口与服务、文档、算子与格式、基础。每层编成一个或几个静态库，上层只能依赖下层。这一节先看库之间的依赖（§1.1），再看每个库里的目录（§1.2），最后看把各层接起来的三处：op 登记（§1.3）、协议方法适配（§1.4）和 `Kernel`（§1.5）。每个文件的职责列在 §13 的文件索引里。

### 1.1 库与层

下图是 CMake 目标之间的链接关系。箭头是 `target_link_libraries`，标“私有”的外部库不会传给上层。

```mermaid
flowchart TB
  exe["editor-worker<br/>入口：main.cpp"]
  service["editor_service<br/>服务层：worker/"]
  document["editor_document<br/>文档层：document/"]
  subgraph mid["算子与格式层"]
    direction LR
    ops["editor_ops<br/>operators/"]
    color["editor_color<br/>color/"]
    io["editor_io<br/>assets/"]
    text["editor_text<br/>text/"]
  end
  model["editor_model<br/>数据类型：model/"]
  base["editor_base<br/>基础层：base/ scheduler/ host/"]
  lcms["Little CMS"]
  zlib["zlib"]
  hb["HarfBuzz<br/>FreeType"]
  exe --> service --> document
  document --> ops & color & io & text
  document --> model
  ops --> model
  ops & color & io & text --> base
  model --> base
  color -- 私有 --> lcms
  io --> zlib
  text -- 私有 --> hb
```

每个库负责的事情如下。

| 库 | 层 | 源码目录 | 负责 |
|---|---|---|---|
| `editor-worker` | 入口 | `src/worker/main.cpp` | 读帧线程与请求循环 |
| `editor_service` | 服务 | `src/worker/` | 信封、幂等缓存、方法表、job 调度、协议方法适配 |
| `editor_document` | 文档 | `src/document/` | 文档模型、参数解析、PSD 映射、`Kernel`、op |
| `editor_ops` | 算子与格式 | `src/operators/` | CPU 算子，即 golden 参考实现 |
| `editor_color` | 算子与格式 | `src/color/` | ICC 配置文件、色彩转换、CMYK 校样 LUT |
| `editor_io` | 算子与格式 | `src/assets/` | 图像编解码、PSD 字节层、资产库与 journal 文件 |
| `editor_text` | 算子与格式 | `src/text/` | 字体来源、排版、换行、栅格化 |
| `editor_base` | 基础 | `src/base/`、`src/scheduler/`、`src/host/` | 错误码、瓦片与 `Raster`、内存、线程池、DPF1 帧 |
| `editor_model` | 模型 | `src/model/` | 文档数据的结构体与枚举（头文件），名字表与 `Mask` 成员等少数函数的实现 |

`EDITOR_TEXT=OFF` 时，`editor_text` 只编 `text_disabled.cpp`，不链接 HarfBuzz 和 FreeType。

`model/` 服务于两层。文档层和算子层都要用图层蒙版、调整参数、图层样式这些类型。如果类型定义在算子头文件里，`document.hpp` 就得包含算子头，改任何一个算子头都会让文档层和服务层全部重编（审计 C1）。所以这些类型放进 `model/`，算子头只保留函数声明。`model/` 里声明的少数函数（名字表的 `parse_*` 与 `*_name`、`Mask` 的成员、`Contour::identity`）实现在 `src/model/`，编成只链接 `editor_base` 的 `editor_model`，`editor_ops` 与 `editor_document` 都链接它（§6.92）。

“上层只能依赖下层”由构建检查，不靠约定。macOS 的 ld64 不按归档顺序解析静态库，任何一个归档里的符号都能被找到，所以链接顺序本身挡不住下层调用上层。为此每个库另有一个可执行目标 `editor_layer_check_<层>`。它用 `WHOLE_ARCHIVE` 装入这个库的全部目标文件，但只链接它下面的层，因此库里只要有向上的引用，链接就会报 `Undefined symbols`。

`model/` 的边界由 `editor_layer_check_model` 检查，它同时查包含和链接。配置时，CMake 在构建目录里建一个包含目录，里面只有指向 `base`、`scheduler`、`host`、`color`、`model`、`document` 的六个符号链接。每个 `model/*.hpp` 和 `document/document.hpp` 各生成一个只包含它的源文件，编成对象库 `editor_layer_check_model_headers`。这个包含目录里没有 `operators/`，所以这些头文件只要直接或间接包含了算子头，编译就会失败。这些对象再和用 `WHOLE_ARCHIVE` 装入的 `editor_model` 链成可执行文件，只链接 `editor_base`，所以 `src/model/` 里任何对算子的调用都会报 `Undefined symbols`。所有检查目标都属于 `ALL`，普通构建就会运行它们。

除了 `editor-worker`，CMake 还有四个可执行目标，它们都链接 `editor_service`。

| 目标 | 用途 |
|---|---|
| `editor_tests` | 单元测试与经服务端的功能测试（§11） |
| `editor_e2e` | 拉起真实 Worker 进程的端到端测试 |
| `editor-bench` | 基准与 profile 循环（§7、§8） |
| `editor-fuzz` | 解析器 fuzz，只在 `EDITOR_FUZZ` 打开时构建（§12） |

### 1.2 目录

`include/editor/` 与 `src/` 用同一组目录。公共头文件在 `include/editor/<目录>/`，实现在 `src/<目录>/`，大目录再按功能分子目录。所以 `#include "editor/operators/paint/brush.hpp"` 这条路径本身就说明它属于算子层的绘画组。只给同一目录几个文件共用的辅助函数放在私有头 `*_internal.hpp` 里，它和源文件放在一起，不进 `include/`。只有头文件、没有 `src/` 对应目录的是 `include/editor/operators/kernels/`。

`editor_document` 里有五块。下图画出它们之间的包含关系，以及每块主要用到的下层库。实线是 `#include`，虚线是函数调用。

```mermaid
flowchart TB
  service["editor_service<br/>worker/"]
  subgraph lib["editor_document"]
    kernel["kernel/<br/>Kernel 与部件"]
    ops["ops/<br/>op 表与 136 种 op"]
    psd["psd/<br/>PSD 与文档互转"]
    tx["kernel/transaction.hpp<br/>事务头"]
    args["args/<br/>JSON 参数解析"]
    doc["document.hpp 等<br/>文档模型"]
  end
  eops["editor_ops"]
  eio["editor_io"]
  ecolor["editor_color"]
  etext["editor_text"]
  service --> kernel
  service --> args
  kernel -. 调用 apply_operations .-> ops
  kernel --> psd
  kernel --> tx
  ops --> tx
  psd --> tx
  ops --> args
  psd --> args
  kernel --> args
  tx --> doc
  args <--> doc
  ops --> eops
  ops --> etext
  kernel --> ecolor
  kernel --> eio
  psd --> eio
```

`ops/` 没有公共头文件。它的入口 `apply_operations` 声明在 `kernel/transaction.hpp` 里，实现在 `ops/registry.cpp` 里，所以 `Kernel` 调用 op 时只包含事务头，不包含任何 op 文件。反过来，`ops/` 和 `psd/` 也包含事务头，因为画布尺寸上限 `kMaxCanvas`、`check_canvas` 和 `parse_text_spec` 都声明在这里。

`editor_ops` 里的九个子目录分成两组。功能组各自实现一类编辑，共用组提供它们都要用的合成、选区与核。下图里的组间箭头表示组里每个目录至少包含对方组的一个头文件。

```mermaid
flowchart LR
  document["editor_document<br/>ops/、kernel/、psd/"]
  subgraph lib["editor_ops"]
    subgraph feature["功能组"]
      paint["paint/<br/>笔刷、填充、渐变"]
      filter["filter/<br/>滤镜"]
      adjust["adjust/<br/>调整"]
      geometry["geometry/<br/>变换、缩放、液化"]
      segment["segment/<br/>GrabCut、快速选择"]
      sty["style/<br/>图层样式、形状"]
    end
    subgraph core["共用组"]
      composite["composite/<br/>混合、合成、像素读写"]
      selection["selection/<br/>选区网格、图层蒙版"]
      kernels["kernels/<br/>共用核"]
    end
  end
  model["model/<br/>数据类型"]
  base["editor_base<br/>瓦片、线程池"]
  document --> feature
  document --> core
  feature --> core
  composite <--> selection
  composite <--> kernels
  selection --> kernels
  lib --> model
  lib --> base
```

两组之间不是严格的层，因为它们在同一个库里，构建不检查组间方向。共用组也包含几个功能组的头文件：`composite/` 要用 `adjust/` 的调整查表和 `geometry/` 的重采样与变换，`selection/` 的蒙版变换要用 `geometry/`，`kernels/resample.hpp` 要用 `geometry/resize.hpp`。图里只画了功能组依赖共用组的方向。

下表列出每个目录。一行同时指 `include/editor/` 与 `src/` 下的同名目录，“文件”列是两边合起来的文件名，不含扩展名。

| 目录 | 库 | 放什么 | 文件 |
|---|---|---|---|
| `base/` | `editor_base` | 错误码、瓦片与 `Raster`、内存、文件与落盘包装、SHA-256、编码、几何、名字表、帧大小上限 | `blob`、`c_handle`、`cf_ref`、`color_math`、`durable`、`endian`、`geometry`、`hex`、`json_types`、`limits`、`mapped_file`、`memory`、`name_table`、`off_canvas`、`parsed`、`scope_guard`、`scratch`、`sha256`、`status`、`temp_file`、`text_encoding`、`tile_grid`、`tile_store`、`unique_fd` |
| `scheduler/` | `editor_base` | 线程池与中断 | `interrupt`、`thread_pool` |
| `host/` | `editor_base` | DPF1 帧读写 | `frame` |
| `color/` | `editor_color` | ICC 配置文件、色彩转换、lcms2 校样 LUT | `color_convert`、`color_profile`、`proof_lut` |
| `model/` | `editor_model` | 文档数据的结构体与枚举，名字表与 `Mask` 成员的实现 | `adjust`、`blend_if`、`blend_mode`、`fill_layer`、`filter`、`found_photo`、`gradient`、`layer_mask`、`layer_style`、`mask`、`overflow`、`palette`、`shape`、`smart_object`、`transform` |
| `operators/composite/` | `editor_ops` | 混合模式、合成、像素读写、画布外像素平面 | `blend`、`blend_if`、`composite`、`overflow`、`plane`、`raster_internal`、`raster_ops` |
| `operators/paint/` | `editor_ops` | 笔刷、修复、橡皮擦、油漆桶、渐变、移动像素、内容识别填充 | `brush`、`brush_heal`、`brush_internal`、`brush_replace`、`brush_smudge`、`content_aware`、`content_aware_match`、`content_aware_patch`、`erase`、`flood`、`gradient`、`move_pixels`、`retouch` |
| `operators/filter/` | `editor_ops` | 滤镜与它们共用的骨架、对焦区域、曝光融合、位图与索引颜色、堆栈 | `bitmap_mode`、`blend_stack`、`exposure_fusion`、`filter`、`filter_art`、`filter_blur`、`filter_distort`、`filter_extra`、`filter_internal`、`filter_lens`、`filter_lighting`、`filter_other`、`filter_pixelate`、`filter_render`、`filter_stylize`、`filter_tone`、`filter_video`、`focus_area`、`palette`、`render_tree`、`stack_mode` |
| `operators/adjust/` | `editor_ops` | 调整、自动色调、匹配颜色 | `adjust`、`adjust_auto`、`match_color` |
| `operators/selection/` | `editor_ops` | 选区网格与形状、羽化、修改、选择并遮住、图层蒙版、蒙版变换与查表 | `layer_mask`、`layer_mask_internal`、`mask`、`mask_lut`、`mask_transform`、`selection`、`selection_feather`、`selection_internal`、`selection_modify`、`selection_refine`、`selection_shape` |
| `operators/segment/` | `editor_ops` | GrabCut、最大流、快速选择、边缘图、找照片 | `edge_map`、`find_photos`、`grabcut`、`max_flow`、`quick_select`、`segment_internal` |
| `operators/geometry/` | `editor_ops` | 变换、旋转、图像大小、液化、透视变形、接缝裁剪、对齐 | `align`、`liquify`、`perspective_warp`、`resize`、`rotate`、`seam_carve`、`transform` |
| `operators/style/` | `editor_ops` | 图层样式效果与增量重算、填充图层、形状、智能对象 | `effects`、`effects_internal`、`effects_update`、`fill_layer`、`layer_style`、`shape`、`smart_object` |
| `operators/kernels/` | `editor_ops` | 多处算子共用的核：方框模糊、距离变换、Otsu、重采样、缩略图、哈希 | `box_blur`、`edt`、`hash`、`otsu`、`resample`、`thumbnail` |
| `assets/codecs/` | `editor_io` | PNG、JPEG、GIF、TIFF、BMP 等编解码，PackBits 与分段 zlib | `codec_internal`、`compression`、`compression_internal`、`gif_codec`、`gif_write`、`image_codec`、`png_codec`、`pnm_codec`、`raster_formats`、`raw_codec`、`tga_codec`、`tiff_codec`、`tiff_read`、`zlib_stream` |
| `assets/psd/` | `editor_io` | PSD 与 PSB 的字节层：读、写、描述符 | `psd_codec`、`psd_descriptor`、`psd_descriptor_internal`、`psd_internal`、`psd_read`、`psd_write` |
| `assets/store/` | `editor_io` | 资产库与 journal 文件 | `asset_store`、`journal` |
| `text/` | `editor_text` | 字体来源、字体列表、字体名串、排版、换行、栅格化 | `font_catalog`、`font_name`、`font_source`、`layout`、`line_break`、`line_break_internal`、`raster`、`text_disabled`、`text_internal`、`text_layout`、`text_spec` |
| `document/` | `editor_document` | 文档模型：`Document`、图层树、路径、矢量蒙版、双色调、历史字节账、PSD 保留块 | `document`、`duotone`、`history_memory`、`layer_tree`、`path`、`psd_kept`、`smart_filter`、`vector_mask` |
| `document/args/` | `editor_document` | 各结构的 JSON 参数解析 | `adjust_args`、`args`、`asset_args`、`blend_if_args`、`fill_layer_args`、`filter_args`、`gradient_args`、`shape_args`、`style_args`、`text_args` |
| `document/psd/` | `editor_document` | PSD 与文档之间的映射：文档、图层、文字、智能对象 | `psd_document`、`psd_layers`、`psd_smart`、`psd_text`、`psd_text_internal` |
| `document/kernel/` | `editor_document` | `Kernel` 与它的部件、读缓存、恢复、事务 | `document_table`、`exporters`、`history`、`kernel`、`kernel_history`、`kernel_internal`、`persistence`、`read_cache`、`readers`、`readers_proof`、`recovery`、`transaction` |
| `document/ops/` | `editor_document` | op 表与各 op | `calc_ops`、`channel_ops`、`color_ops`、`deep_ops`、`geometry_ops`、`layer_geometry`、`layer_merge_ops`、`layer_ops`、`layer_ops_internal`、`layer_tree_ops`、`mask_ops`、`object_ops`、`op_context`、`op_context_internal`、`paint_ops`、`path_ops`、`registry`、`selection_ops`、`shape_ops`、`smart_ops`、`text_ops` |
| `worker/` | `editor_service` | 信封、方法表、job 调度，以及单独编成 `editor-worker` 的 `main` | `main`、`methods`、`service` |
| `worker/methods/` | `editor_service` | 每组协议方法的参数解析与回执组装 | `assets`、`document`、`edit`、`export`、`journal`、`proof`、`read`、`text` |

测试在 `native/tests/` 下，按同样的子目录分开，例如 `tests/color/`、`tests/operators/filter/`、`tests/assets/psd/`、`tests/document/kernel/`。经服务端测整个功能的测试留在 `tests/document/` 与 `tests/service/`。`tests/assets/test_hostile.cpp` 同时测几种解析器，所以放在 `tests/assets/` 这一级。测试、端到端测试和基准共用的 `harness.hpp`、`service_env.hpp`、`worker_process.hpp`、`test_main.cpp` 在 `tests/support/`，三类目标都把它加进包含路径。

### 1.3 op 登记（`OpSpec`）

op 是事务里的一步编辑，例如 `stroke.apply` 或 `layer.create`。每个 op 在自己所在文件的 `add_*_ops(table)` 里登记一行 `OpSpec{name, apply, keys, binary_slots}`。名字、实现、允许的参数键和要几段二进制写在同一行里，所以新增或改名一个参数只需要改这一行。

| 字段 | 类型 | 含义 |
|---|---|---|
| `name` | `const char *` | 线协议上的 op 名 |
| `apply` | `OpFn` | 实现，收 `OpContext`、整个操作对象与 `args` |
| `keys` | `KeyList`（`std::vector<const char *>`） | `args` 允许的顶层键，报错时按这个顺序列出 |
| `binary_slots` | `std::size_t (*)(const Json &args)` | 给定 `args` 时这个 op 占几段请求二进制，0 表示不收 |

注册表 `registry.cpp` 只把 16 个文件的表按固定顺序连起来。因此 `capabilities.list` 返回的 op 顺序就是登记顺序。

每个 op 另有一条精度声明，写在 `op_precision.cpp` 的表里，按名字与注册表对上（`include/editor/document/precision.hpp`，里程碑 448）。声明列出 op 写什么（图层像素、8 位蒙版与选区、什么都不写）和它在 8 位与 16 位文档里的每条路径：条件、输入、计算、中间、输出的精度，低字节怎样得到，误差上界，告知用户的损失文字，以及验证它的测试名。条件能从参数选出时附一个匹配函数（`adjust.apply` 的 `kind`、`image.rotate` 的 `rotation`、`image.mode` 与 `pixels.paste` 的 `depth`）；取决于文档状态的条件（锁定透明像素、下层带样式）只写进文档。`capabilities.precision` 把整张表交给 `tools/precision-matrix.ts`，它生成 [precision.md](precision.md) §3.14，`tools/check-ops.ts` 检查生成结果是最新的。`apply_operations` 在 16 位文档里每个 op 之后用 `reconcile_low` 的返回值（低字节平面因 8 位写入而换了内容的瓦片数，按瓦片指针比较，加上尺寸变了的旧图层数）和选中的路径决定回执要不要加一条 `precision`，这一步每个 op 做一次，不进逐像素的循环；`run_commit` 把它抄进历史项。

执行一个 op 时，`apply_one` 先查表。名字不在表里时回 `UNSUPPORTED`。名字在表里时，它先用 `args.cpp` 的 `expect_only` 检查操作对象只含 `op`、`target_id`、`args` 三个键，再按 `OpSpec::keys` 检查 `args`。多出的键都回 `INVALID_ARGUMENT`。

大多数实现函数只用 `args`、只用操作对象或只用上下文。这些函数经 `adapt<&f>()` 或 `adapt_op<&f>()` 生成 `OpFn`，不需要手写适配 lambda。调整类 op 和 `filter.apply` 的键表是各 kind 键的并集，放在各自的解析器旁边，分别是 `adjust_args.cpp` 的 `adjust_arg_keys()` 和 `filter_args.cpp` 的 `filter_arg_keys()`。要在已有键表上追加键时用 `with_keys(base, {...})`。凡是收 `channel` 的 op 也收 `channel_id`。

二进制槽数有两种固定写法和三种按参数决定的写法。

| 写法 | 槽数 |
|---|---|
| `no_binary` | 0 |
| `one_binary` | 1 |
| `stroke.apply` | 有 `tip`、`texture` 或 `dual.tip` 时为 1，否则为 0 |
| `fill.content_aware` | 有 `sample` 时为 1，否则为 0 |
| `layer.style.set` | 图案叠加、描边图案和斜面纹理里 `binary_index` 的个数，至少为 1 |

`is_binary_op(name)` 判断的是空 `args` 时槽数是否大于 0。`op_takes_binary(op)` 与 `op_binary_slots(op)` 遇到 `args` 不是对象的操作时，也按空 `args` 计算，后者至少返回 1。

页面的 `model/ops.ts` 是另一张 op 表。`tools/check-ops.ts` 只对照两边的 op 名，不对照参数。

### 1.4 协议方法适配（`worker/methods/`）

一个协议方法由两半组成。服务层的适配函数把请求的 `payload` 解析成类型化参数，调用 `Kernel` 或它的部件，再把结果拼成回执 JSON。文档层的那一半只收结构体、ID 和已解析的值，返回文档、结构体或像素，不认识请求 JSON。

下图是一个请求从读帧到文档层的路径。`main.cpp` 读出帧后交给 `service.cpp`，后者校验信封、查幂等缓存，再按方法表分派给 `methods/` 里的适配函数。几乎所有适配函数都先经 `DocumentTable` 查文档，图里没有画出这些边。

```mermaid
flowchart TB
  main["main.cpp<br/>读帧线程与请求循环"]
  service["service.cpp<br/>信封、幂等、方法表、Dispatcher"]
  subgraph methods["worker/methods/"]
    mdoc["document.cpp"]
    medit["edit.cpp"]
    massets["assets.cpp"]
    mtext["text.cpp"]
    mjournal["journal.cpp"]
    mread["read.cpp<br/>proof.cpp"]
    mexport["export.cpp"]
  end
  kernel["Kernel<br/>跨部件的步骤"]
  subgraph parts["Kernel 持有的部件"]
    table["DocumentTable<br/>打开的文档"]
    history["History<br/>历史预算"]
    textengine["TextEngine<br/>排版"]
    persist["Persistence<br/>journal"]
    readers["Readers<br/>读像素"]
    exporters["Exporters<br/>导出"]
  end
  ops["ops/registry.cpp<br/>apply_operations"]
  main --> service --> methods
  mdoc --> kernel
  medit --> kernel
  massets --> kernel
  medit --> history
  mtext --> textengine
  mjournal --> persist
  mread --> readers
  mexport --> exporters
  kernel --> parts
  kernel -- commit --> ops
```

方法表只在 `service.cpp` 的 `method_table()` 一处。每一项是 `{适配函数, 标志}`。标志有 `kHeavy`、`kSideEffecting`、`kRead`、`kJob` 四种，其中 `kJob` 表示方法要交给 job 线程，`kRead` 表示 job 运行期间可以在主线程上立即处理（§3）。job 方法另有一个返回 `JobWork` 的函数：`JobWork::run` 在 job 线程上运行，`JobWork::finish` 回到主线程把结果装回文档。适配函数的签名统一是 `Reply f(Kernel &, const Json &payload, const InFrame &)`，声明在 `include/editor/worker/methods.hpp` 里。

| 文件 | 协议方法 | 调用的类型化接口 |
|---|---|---|
| `document.cpp` | `document.create`、`document.duplicate`、`document.open_png`、`document.open`、`document.snapshot`、`document.close` | `Kernel::create_document`、`duplicate_document`、`stage_open_png`、`stage_open_asset`、`adopt`、`close_document` |
| `assets.cpp` | `asset.begin`、`asset.chunk`、`asset.commit`、`asset.read`、`asset.release`、`asset.abort`、`asset.profile` | `asset_args.cpp` 的函数、`Kernel::asset_profile` |
| `read.cpp` | `layer.read`、`composite.read`、`edges.read`、`composite.histogram`、`image.find_photos`、`layer.thumbnail`、`selection.read`、`mask.read`、`channel.read`、`path.trace` | `Readers` |
| `export.cpp` | `document.export`、`document.export_png` | `Exporters` |
| `edit.cpp` | `edit.validate`、`edit.commit`、`edit.undo`、`edit.redo`、`edit.preview.drop`、`edit.preview.keep`、`history.list`、`history.snapshot`、`history.configure`、`history.purge` | `Kernel` 的提交与撤销、`History` |
| `journal.cpp` | `journal.list`、`journal.discard`、`document.recover` | `Persistence` |
| `proof.cpp` | `proof.profiles`、`proof.lut` | `Readers::proof_lut` |
| `text.cpp` | `text.layout` | `Kernel::typeset()`、`parse_text_spec` |

`session.handshake`、`capabilities.list`、`system.memory` 与 `job.cancel` 不碰文档，所以留在 `service.cpp` 里。

一个请求同时有几处错误时，回执报的是最先查到的那一处，这个顺序是协议行为的一部分。适配函数因此按固定顺序解析参数，需要文档状态的检查（文档或图层不存在、图层没有蒙版、`expected_revision` 不符）在中途调用类型化接口时完成。

有些参数要等到领域步骤进行到一半才该报错，例如打开时的 `name` 与 `profile_policy`、GIF 导出的 `dither` 与 `colors`、事务的 `channel` 与 `preview`。适配函数会提前把它们解析成 `Parsed<T>`（`include/editor/base/parsed.hpp`）。解析失败时 `Parsed<T>` 保存异常，等 `Kernel` 在该读这个参数的地方调用 `get()` 时才抛出，所以报错顺序与把解析写在领域步骤里时相同。同样处理的还有 `edit.preview.drop` 的 `expected_revision`、`edit.preview.keep` 的 `transaction_id` 和 `history.snapshot` 的 `name`。

事务正文仍然是 `Json`。原因有两个：它要原样写进 journal，op 表也按 JSON 解析各个 op 的参数。

### 1.5 `Kernel` 的组成

`Kernel` 是文档层的组合根。它持有五个部件和 Worker 唯一的 `TextEngine`，自己只保留跨部件的步骤。

| 部件 | 文件 | 持有的状态 | 负责 |
|---|---|---|---|
| `DocumentTable` | `document_table.{hpp,cpp}` | 打开的文档表、文档编号计数、图层编号计数 | 按 ID 查文档与图层、装入与删除文档、分配编号 |
| `History` | `history.{hpp,cpp}` | 全局步数上限、全局字节预算、`MemoryProbe` 的引用 | 预算与内存报告、裁剪历史、快照、`history.configure`、清空历史 |
| `Persistence` | `persistence.{hpp,cpp}`、`recovery.cpp` | `Journal`、线程池、压缩阈值 | 文档与步骤记录、瓦片与蒙版摘要、pack 与 WAL、检查点、journal 的列出、丢弃与恢复 |
| `Readers` | `readers.{hpp,cpp}`、`readers_proof.cpp` | `ReadCache`、线程池 | 级别合成、边缘、直方图、找照片、缩略图、画布外像素、灰度蒙版、描 alpha、校样 LUT |
| `Exporters` | `exporters.{hpp,cpp}` | 线程池、资产库、`TextEngine` 的引用 | PNG 导出、导出区域规划、各格式导出 |

`Kernel` 自己做的步骤如下。

| 步骤 | 为什么留在 `Kernel` |
|---|---|
| 新建、打开、复制、关闭文档 | 要同时改 `DocumentTable` 与 `Persistence` |
| 导入接收 | 要用 `Kernel` 持有的内存探测估算进程还剩多少内存（§6.70） |
| commit 的准备、执行、安装三段 | 要用到全部部件，并跨主线程与 job 线程（§3） |
| undo、redo 与预览 | 要同时改文档、历史与 journal |
| `purge_history` | 必须先清历史，再写检查点 |

部件按依赖顺序声明。`History` 引用 `Kernel` 的 `MemoryProbe`，`Exporters` 引用 `TextEngine`，所以 `TextEngine` 声明在 `Readers` 和 `Exporters` 之前。

`Kernel` 的公开接口有 27 个成员函数，其中 17 个是类型化操作，10 个是访问器与设置（`documents()` 的两个重载、`history()`、`persistence()`、`readers()`、`exporters()`、`typeset()`、`pool()`、`assets()`、`set_memory`）。没有一个成员函数收请求 JSON。因此新增一个读取或导出方法时，只需要改 `readers.hpp` 或 `exporters.hpp` 和对应的适配文件，`kernel.hpp` 不变。这次拆分的经过和前后对照见 [milestones.md](milestones.md) 的里程碑 402。

## 2. 数据结构

### 2.1 瓦片与 `Raster`

- `Tile`：`uint8_t px[256*256*4]`（直通 alpha、sRGB 编码值）+ `bounds`（瓦片内 alpha≠0 像素的包围盒）。
- `Raster`：画布尺寸 + `tiles_x × tiles_y` 个 `shared_ptr<Tile>`。**空指针 = 全透明**（稀疏）。画布不是 256 的倍数时，边缘瓦片超出画布的部分恒为 0，所有写操作都先裁到画布。
- 写入：`Raster::writable(tx, ty)` —— 空则分配全零瓦片；`use_count() > 1`（被别的状态共享）则先克隆，这就是写时复制。写完调用 `finish(tx, ty)` 重算 `bounds`，**整块所有字节都是 0** 时释放成空指针。
  - 不按 alpha 判断：橡皮按 §5 保留 `C = C_l`，alpha 为 0 的像素可能带颜色字节；为让 `layer.read` 与公式逐位一致，只释放全零瓦片（§9 解读 10）。`bounds` 仍按 alpha≠0 计算。
- 并行写不同瓦片安全：每个任务只改自己的网格槽位；同一个 `Tile` 被多个槽位共享时（整层填充），`use_count` 只会被别的任务调小，不会“看到 1 但其实还有人引用”。
- `layer.create` 的 `fill`、文档白底：所有完整的内部瓦片共享**同一块** `Tile`，16384² 白底只占一块 256 KiB。
- **均匀标记**（`Tile::uniform`，原子 64 位）：0 = 未知；`1 << 32 | rgba` = 整块 256² 都是这个颜色；`2 << 32` = 不均匀。`fill_raw` 建共享瓦片时直接 `mark_uniform`（指针即身份，读取时不扫）；其他瓦片在第一次被读取时由 `tile_uniform` 扫一遍并缓存结果。`Raster::writable` 与 `digest_valid` 一起清掉它，所以与摘要缓存依赖同一条不变式：瓦片只经 `writable` 原地修改；`clone_tile` 不复制标记（克隆后常被直接写）。扫描先用 `bounds` 排除“部分透明”的块，再按行 `memcmp` 一行图案，遇到第一个不同字节就停。
- 用途是 `layer.read` / `mask.read` / `channel.read` / `composite.read` 的 `uniform_ok`（protocol §3.0）：`raster_uniform(raster, rect, level)` 把 L 级矩形换回 0 级区域，要求涉及的每块瓦片（在区域内的部分）都均匀且同色，L > 0 时 alpha 为 0 的颜色读作 `(0,0,0,0)`（与盒式平均一致）；`mask_uniform` 对蒙版做同样的事，直接用 `MaskTile::uniform`（`finish_mask_tile` 记下的值，空指针 = 缺省值的共享块），不均匀的块才扫子矩形；`composite.read` 先合成，再逐片扫输出。
- 扫描代价（Apple M4，`/tmp` 一次性微基准，2000 块冷数据）：已标记 0.002 µs/块；均匀但未标记 9–10 µs/块；照片内容 0.6 µs/块（第一行就不同）；只有最后一个像素不同 9 µs/块；同一块 256 KiB 的 `memcpy` 约 4.5 µs，经管道传输约 175 µs（1.5 GB/s）。最坏情况多花一次传输的约 5%，且结果缓存在瓦片上，所以保留完整检查，不只认指针。16 位文档的 `layer.read` 读高字节平面，规则相同（低字节平面不经这条路）。

### 2.2 文档、历史与 undo

```
Document { id, name, revision, generation_clock,
           DocState state,                      // 当前：width、height + vector<Layer>（自底向上）
                                                //       + selection（shared_ptr<const Mask>，空 = 无选区）+ selection_generation
           vector<HistoryEntry> history, cursor }
Layer    { id, name, visible, opacity(double), blend, generation, Raster raster,
           optional<LayerMask> mask,           // LayerMask { MaskPtr grid, value（缺省值）, enabled, generation }
           optional<Json> text, text_version,   // 有 text = 文字图层（§6.16）
           group, pass_through, parent,         // 图层组（§6.22）：group 节点没有像素；parent 是所在组的 id，空 = 顶层
           optional<AdjustParams> adjust, adjust_version,   // 调整图层（§6.23）
           fill, optional<LayerStyle> style, style_version,
           shared_ptr<const LayerEffects> effects }        // 图层样式（§6.24），effects 是派生缓存
HistoryEntry { transaction_id, label, origin, revision,
               DocState before, after,          // 只是瓦片指针网格的拷贝
               pixel_rects, mask_rects, touched }
```

- 事务：`work = doc.state`（拷贝指针网格，不拷像素）→ 按顺序应用 op（写入时 COW）→ 任一 op 抛错就丢弃 `work`，文档原样不动（原子性是结构上保证的，不需要回滚代码）→ 成功则写 journal → `history.resize(cursor)`（丢掉 redo 分支）→ 追加 `{before = 旧 state, after = work}` → 安装。
- undo / redo：安装 `entry.before` / `entry.after` 的拷贝。COW 保证 `before` 的瓦片从未被改，undo 后像素与提交前**逐位相同**（测试 `service_undo_redo_bit_identical` 用 `layer.read` 与 `composite.read` 逐字节比较）。
- **画布尺寸属于 `DocState`**（`width`/`height` 与图层列表在一起），`canvas.resize` / `image.resize` 不需要特殊 undo 代码：undo 安装 `before` 即同时恢复旧尺寸与所有图层像素（测试逐字节比较）。同一事务里排在缩放之后的 op 看到新尺寸（`canvas_of(state)`），之前的看到旧尺寸。
- **选区也属于 `DocState`**（`selection` + `selection_generation`），同样不需要特殊 undo 代码。`Mask` 用与 `Raster` 相同的 256² 瓦片网格（同一个 `(tx, ty)` 下标，遮罩像素 op 时直接按瓦片对齐查找），每块是 64 KiB 的 8 位覆盖率 `MaskTile`，**空指针 = 全 0（未选中）**，而且瓦片**不可变**：每个选区 op 生成一个新的 `Mask`，没变的瓦片直接共享指针（例如 `add` 一个小矩形只新建它碰到的那几块）。事务拷贝 `DocState` 时只多拷一个 `shared_ptr`。
- **为什么用稀疏瓦片而不是稠密数组**：16384² 的稠密 8 位掩码是 256 MiB，每条历史各存一份不可行，全选 / 反选 / 平移也都会变成 256 MiB 的写。瓦片化之后：全选 = 4096 个指针都指向进程里**唯一的一块**全 255 瓦片（`full_mask_tile()`），内存约为 0；§7.4 的 4000×3000 羽化椭圆：192 块里 152 块非空，其中 85 块是共享的全 255 瓦片，只有边缘一圈 67 块（约 4.2 MiB）是独立瓦片。规范化统一在 `finish_mask_tile`：全 0 → 空指针；完整瓦片且全 255 → 共享瓦片；否则记下非零包围盒 `bounds` 与 `uniform`（瓦片矩形内所有像素同值时的那个值，否则 -1；遮罩时 `uniform == 255` 的瓦片等同于 k = 1）。画布边缘的不完整瓦片超出画布的字节恒为 0（与 `Raster` 相同的不变式），不与共享瓦片合并。所有选区 op 的结果都经过 `finish_selection`：一个非空瓦片都没有就存空指针，这就是协议的“覆盖率处处为 0 = 没有选区”。
- **图层蒙版属于 `Layer`**（`optional<LayerMask>`），undo/redo、`layer.duplicate`、删除图层都不需要特殊代码。蒙版复用选区的 `Mask` 类，区别只在于**空指针 = 缺省值 `value`**（选区的空指针 = 0）。规范化用同一个 `finish_mask_tile(tile, local, null_value)`：瓦片在画布内处处等于缺省值 → 空指针；完整瓦片全 255 → 进程里唯一的全 255 瓦片；完整瓦片全 0（缺省值不是 0 时）→ 共享的全 0 瓦片。所以 `reveal_all` / `hide_all` 不分配任何瓦片（16384² 也只是 4096 个空指针），从选区建蒙版（缺省 0）直接**共享选区的 `Mask` 对象**，之后在蒙版上画的瓦片才复制。读取方统一用 `layer_mask_tile(grid, value, tx, ty)`：存储的瓦片，或者“值为 `value` 的共享完整瓦片”，不需要为空指针写分支。蒙版尺寸恒等于画布（画布尺寸变化时随图层一起换网格）。
- **文字图层也属于 `Layer`**：`text` 原样保存协议 §5.10 的 `text` 对象（校验后不改写，多余字段也保留），像素仍在 `raster` 里，undo/redo、`layer.duplicate`、合成、蒙版都不需要特殊代码。`text_version` 每次 `text.update` 加 1，只用来让 `same_meta` 认出“文字内容没变的更新”也是结构变化。
- 内存：每条历史只多占“这一步改过的瓦片”，没改的瓦片在所有状态间共享。历史有两道上限：步数（`history.configure.limit`，缺省 50）与字节（只被历史持有的瓦片字节，缺省物理内存的 1/8），超出时从最老的撤销步开始丢；快照与历史记录画笔的源不会被丢（§6.70）。
- `revision`：创建时 0，commit / undo / redo 各 +1，永不复用。
- `generation`：文档级单调时钟。凡是像素可能变化的图层（`affected.rects` 里有它，或它是新出现的图层）都拿一个新值，**undo/redo 也拿新值**，所以 `(layer_id, generation)` 永远唯一对应一份像素，页面可以拿它做缓存键。
- `content`（M442）：图层的内容身份。只有提交里新建或像素改变的图层取这次的新 `generation`（`assign_content`）；撤销、重做和丢弃预览让它随图层恢复，所以编辑再撤销后它回到原值。PSD 导出用它而不是 `generation` 判断保留的块能否写回（§6.100）。
- `bounds`：各瓦片 `bounds` 的并集，生成快照时现算（最多 4096 块，很便宜）。

### 2.3 affected（回执）

由“前后两个状态的差分”统一算出，commit 与 undo/redo 共用 `diff_states(from, to, pixel_rects, touched)`：

- `created` / `deleted`：图层 ID 集合之差；`structure`：有增删、公共图层相对顺序变了、或名称 / 可见性 / 不透明度 / 混合模式变了。
- `objects`：公共图层中元数据变了、像素矩形非空、或被 op 指定为 target 的。
- **尺寸变化**（`from` 与 `to` 的 `width`/`height` 不同，commit 与 undo/redo 都适用）：`structure = true`，每个公共图层都进 `objects`，`rects` 一律是 `to` 的整张画布（§5.3 “full-canvas rects for every layer”），因此每层都拿新 generation。op 本身也把每层的 `pixel_rects` 设成新画布（替换而不是合并，旧坐标的矩形没有意义），这样“放大再缩回原尺寸”的事务尺寸没变，也仍然报告全部图层变化。
- `selection`：`from.selection` 与 `to.selection` 不是“同一份选区”时为真。“同一份”= 同一个指针，或者尺寸相同且每块瓦片指针都相同（`same_selection`）。所以 `add` 一个完全落在画布外的形状、`selection.translate 0 0`、或者“没有选区时 `selection.clear`”都不算变化；重新算出来、内容碰巧相同的瓦片算“可能变化”（与 `rects` 的语义一致）。为真时 `assign_generations` 给 `selection_generation` 发文档时钟的新值，commit 与 undo/redo 一样。有选区时画布尺寸变化会丢掉选区（§6.11），这时也为真。
- **蒙版**：op 另外累积每层的 `mask_rects`（蒙版值可能变化的包围矩形），`HistoryEntry` 一起保存，undo/redo 复用。差分时只对 `to` 里**有蒙版**的公共图层输出：尺寸变化 → 整张画布；有记录的矩形 → 它（裁到画布）；没有记录但缺省值或瓦片指针变了 → 整张画布（兜底）。新出现的图层有蒙版 → 整张画布。这些矩形进回执 `rects`，带 `"channel": "mask"`，图层进 `objects`，`assign_generations` 给 `mask.generation` 发新值（像素 `generation` 只看像素 rect）。蒙版的有无与 `enabled` 算图层元数据（`same_meta`）：`mask.add` / `mask.delete` / `mask.apply` / `mask.enable` 及其 undo 都是 `structure: true`。文字图层的有无、`text` 对象与 `text_version` 也算元数据，所以 `text.create` / `text.update` / `layer.rasterize`、平移文字图层（锚点变了）、合并到文字图层上（下层变成 raster）及其 undo 都是 `structure: true`。`mask.delete` / `mask.apply` 记的整画布蒙版 rect 在提交时因为 `to` 没有蒙版被过滤掉，undo 时（蒙版回来了）才输出。
- `rects`：op 在执行时累积的每层“可能变化的像素”包围矩形（笔刷 = 所有印点包围盒之并，裁到 clip 与画布；平移 = 旧 bounds ∪ 新 bounds；填充 / 清除 = 裁剪后的矩形；合并 = 上层 bounds；油漆桶 = 实际被填充像素的包围盒；渐变 = 有 `S > 0` 像素的瓦片与 `clip ∩ 画布` 之交的并；调整 = 图层 bounds ∩ 选区包围盒，§9 解读 61）；新出现的图层用它的 `bounds`。undo/redo 复用该条历史的 `pixel_rects`（变化区域相同）。

### 2.4 journal

`<data-dir>/journal/<document_id>.wal`，每行一个 JSON，写完 `fsync` 后才回复（级别见 §6.28 末条）：

| kind | 何时 | 内容 |
|---|---|---|
| `create` / `open_png` | 建文档 | `snapshot` + 全部非空瓦片的摘要 |
| `commit` | 每次提交 | `transaction`（请求里的原始控制 JSON）+ 本次写过的瓦片 |
| `undo` / `redo` | 每次撤销 / 重做 | `transaction_id` + 本次变化的瓦片 |

选区变化（`affected.selection`）的 commit / undo / redo 多一个 `"selection"` 字段：变成没有选区时是 `null`，否则 `{"generation", "bounds", "tiles": [{"tx", "ty", "sha256"}]}`。`tiles` 列出与前一状态指针不同的掩码瓦片（摘要是瓦片 65536 个原始字节的 SHA-256，变成全 0 的瓦片记 `sha256: null`；前一状态没有选区就列出全部非空瓦片）。摘要缓存在 `MaskTile` 上，掩码瓦片不可变所以缓存永不作废，共享的全 255 瓦片整个进程只哈希一次。选区 op 本身的参数已经在 `transaction` 里。

蒙版变化的 commit / undo / redo 多一个 `"masks"` 数组：对 `to` 里每个蒙版与 `from` 不同（有无、缺省值、启用、瓦片指针）的图层，一项 `{"layer_id", "enabled", "default", "generation", "tiles": [{"tx", "ty", "sha256"}]}`（`tiles` 是与前一状态指针不同的蒙版瓦片，前一状态没有蒙版或尺寸不同就列出全部存储的瓦片；`sha256: null` 表示这块回到了缺省值），蒙版被删掉的图层是 `{"layer_id", "mask": null}`。摘要与选区一样缓存在 `MaskTile` 上。

第一次压缩之后，一个文档的日志是一条链：基础文件 `<document_id>.wal` 与 `<document_id>.pack`，加上若干段文件 `<stem>.seg`（WAL 段）与 `<stem>.segpack`（段的瓦片包），`<stem>` 是 `<document_id>-<revision>-<序号>`。每个文件的最后一条记录可以是 `kind: "segment"` 的链接记录 `{"revision", "segment": {"next": "<stem>"}}`，回放读到它就转到下一段。检查点记录多一个 `"segment": {"next", "packs"}`，`packs` 列出检查点还要用到的段瓦片包。写入顺序与崩溃窗口见 §6.103。

瓦片记录：`{"layer_id", "tx", "ty", "sha256"}`（瓦片索引，`tile_size: 256`）；变成全透明的瓦片 `sha256: null`。尺寸变化的 commit / undo / redo 记录多一个 `"canvas": {"width", "height"}`（新尺寸），这时每个图层按“新建”处理：网格整体换掉，列出新网格里**全部非空**瓦片（空瓦片不列，恢复时从新尺寸的空网格开始即可）。256 对齐的画布扩展里搬过去的瓦片还是原来的 `Tile`，摘要缓存命中，不重算。“写过的瓦片” = 前后状态里指针不同的瓦片，所以同一块被多层共享时只算一次哈希；哈希在线程池上并行。摘要缓存在 `Tile` 上（`digest` / `digest_valid`）：共享中的瓦片不可变，任何写入都要先经过 `Raster::writable()`，那里把缓存作废；所以 undo/redo 恢复的是早已哈希过的瓦片，不再重算（undo 从 ~0.9 ms 降到 ~0.16 ms）。写失败会截回原长度并返回 `INTERNAL_ERROR`，**此时状态不安装**（先落盘、后生效）。`document_id` 每个 Worker 会话从 `D1` 重新编号，所以同名文件可能含多个会话的记录（每段以 `create`/`open_png` 开头）；v1 不做恢复。

### 2.5 幂等缓存

`Service` 里一个 FIFO（256 个 key），只对 `document.create`、`document.open_png`、`edit.commit`、`edit.undo`、`edit.redo` 生效。缓存成功与不可重试的错误（例如 `REVISION_CONFLICT`）；`DEADLINE_EXCEEDED` 这类可重试错误不缓存，否则重试永远失败。重放规则见 §9 解读 1。

## 3. 线程

- **读帧线程**：阻塞读 stdin，每帧记时间戳（`deadline_ms` 的起点）后放入有界队列（≤ 8 帧且 ≤ 512 MiB）。
- **主线程**：按序取帧 → `Dispatcher::submit`（`service.cpp`）→ `writev` 写回。没有 job 在跑时，普通方法直接走 `Service::handle`；方法表里带 `kJob` 的方法（`edit.commit`、`document.open`、`document.open_png`、`document.export`、`document.export_png`，即原来标 heavy 或会跑滤镜等长算子的写）由 `Service::begin` 在主线程做信封校验、幂等查找和准备（`Kernel::begin_commit`：找文档、策略、`expected_revision`、二进制切片、amend / preview 判断、`history.reserve`），再交给 job 线程。job 在跑时，带 `kRead` 的方法（`layer.read`、`composite.read`、`composite.histogram`、`layer.thumbnail`、`selection.read`、`mask.read`、`channel.read`、`document.snapshot`、`history.list`、`image.find_photos`、`path.trace`、`capabilities.list`、`system.memory`、`session.handshake`、`job.cancel`、`job.progress`）立即在主线程处理，读的是已安装的状态；其余方法（所有写、`edit.validate`、`asset.*`、`journal.*`、`document.close`、`history.snapshot`……）按到达顺序排队，job 的结果安装后依次处理，遇到下一个 job 就再交出去。所以写永远是串行的，`expected_revision` 在前一个 job 安装之后才检查；页面的提交队列（`session.ts` 的 `#queue`）本来就等到回执才发下一个，不受影响。文档状态仍只在主线程上改。
- **job 线程**（常驻一个）：`Kernel::run_commit` 在 `InterruptScope` 里跑 `apply_operations`，结束时再查一次中断；之后不再可取消，接着做 `diff_states`、代号分配、历史条目、journal 记录（新瓦片 SHA-256）、写 pack、追加 WAL。它只读活文档（`state`、`snapshots`、`packed`、`generation_clock`、`revision`），这些只有写方法会改，而写在 job 期间都在排队，所以不加锁；`next_layer_id` 用副本，安装时取较大值。完成后唤醒主线程（读帧队列上的 `woken` 标志），主线程的 `Kernel::finish_commit` 只做不抛异常的移动（历史、状态、revision、preview 停放）、合并 `packed`、`checkpoint_quietly`，再回执。任何时刻只有一个写者碰 journal，所以 WAL 的顺序就是安装顺序。打开：`stage_open_png` / `stage_open_asset` 解码加 `journal_document` 在 job 线程，`adopt` 在主线程把文档放进 `docs_`；导出：整个 `export_asset` / `export_png` 在 job 线程（只读文档、写资产，`asset.*` 在此期间排队）。
- **取消**：`Interrupt`（`include/editor/scheduler/interrupt.hpp`）是一个原子标志；`InterruptScope` 把它设成线程局部的“当前中断”。`ThreadPool::parallel_for` 记下调用者的当前中断，工作线程在领每个条目前检查它，并在执行期间把它设成自己的当前中断，所以所有走线程池的算子（滤镜按行、缩放、变换、内容感知、导出合成……）每领一行 / 一块瓦片 / 一条带就检查一次，不用改算子签名；串行循环可以自己调 `Interrupt::check()`。检查失败抛 `Error(StatusCode::Cancelled)`，`parallel_for` 等已领的条目做完后在调用线程重新抛出。被取消的 commit 回 `CANCELLED`，文档、历史和 journal 都没动；`CANCELLED` 不进幂等缓存。`job.cancel` 也能按 `job_id` / `transaction_id` 撤掉还在排队的请求，立即回它 `CANCELLED`。同一个 `Interrupt` 还带进度：`Interrupt::progress(fraction, stage)` 把 0..1 的进度（存成千分数）和一个静态的阶段名写进当前中断，没有当前中断时什么也不做；`job.progress` 在主线程读出正在跑的 job 的这两个值（M440，目前只有 Photomerge 报告阶段）。
- **读用的线程池**：`parallel_for` 持有 `call_mutex_`，job 的一次 `parallel_for` 往往就是整个滤镜的一遍（几百毫秒），读若去抢主池就要等它。所以 job 在跑时主线程处理读之前装一个 `ThreadPool::Redirect`，读里的 `parallel_for` 改到一个小池（`--read-threads N`，默认 2 = 调用线程 + 1 个工作线程；`N = 1` 即串行），job 一直独占主池，不让步。选 2 的依据见 §7.9。
- **线程池**（S5）：`hardware_concurrency()` 个参与者（含调用线程，M4 上 = 10）。`parallel_for(n, fn)`：原子计数器领任务，调用线程同时干活，最后等所有已领任务完成；任务里抛的第一个异常在调用线程重新抛出；在池内再调 `parallel_for` 会串行执行（不会死锁）。
- 并行的地方：笔刷（按瓦片，工作量大的先做）、油漆桶（连续：按“轮次”并行处理当前前沿上的瓦片；全局：按瓦片）、渐变（按瓦片）、画布大小 / 图像大小（所有图层 × 目标瓦片放进**一次** `parallel_for`，层与层之间没有屏障）、自由变换（按 ≤ 64×64 的目标块）、调整（按瓦片；内容相同的共享瓦片一组一个任务；带选区时查表的 256 行按行并行）、蒙版（绘制、查表、平移、缩放、变换、`mask.apply` 都按瓦片）、`pixels.move`（按目标瓦片）、合成 / 导出（按瓦片）、`layer.read`（按瓦片）、填充 / 清除 / 平移 / 合并 / 写像素（按瓦片）、缩略图（按输出行）、PNG 编码（滤波按 16 行、压缩按 ~1 MiB 块）、journal 瓦片哈希（按瓦片）。
- **与线程数无关**：笔刷、高斯模糊、合成和 PSD 导出这条路径上，每个并行条目只写自己的瓦片、行或块，条目之间没有浮点归约，所以结果与参与的线程数和领取顺序无关。`tests/service/test_determinism.cpp` 把笔画、转 16 位、高斯模糊和 PSD 导出这一串在 1、3、8 个线程下各跑一遍，要求 PSD 逐字节相同；让 8 个线程时少做一个条目的变异会被它抓到。运行中的编辑器里由 `e2e/determinism.ts` 用 `--threads` 重放会话的 journal 做同样的检查（M426，[page.md](page.md) §31）。

## 4. 方法 → 代码

| 方法 | 入口 | 说明 |
|---|---|---|
| `session.handshake` | `Service::handshake` | `protocol_versions` 不含 `"1.0"` → `UNSUPPORTED`；`capabilities` 是特性字符串，`simd` = `neon`，`threads` = 池大小 |
| `capabilities.list` | `Service::capabilities` | 方法表、`supported_ops()`、`blend_mode_names()` |
| `system.memory` | `memory_report`（`service.cpp`） | `physical_memory()` 与 `process_footprint()`（`base/memory.cpp`，同 §6.70 历史预算用的探测）加 `heap_state()`；握手的 `memory.physical_bytes` 也来自它 |
| `job.cancel` | `Service` | 恒 `{cancelled:false}`（没有长任务） |
| `job.progress` | `Service` → `Dispatcher::progress` | 没有 `Dispatcher` 或没有 job 在跑时回 `{running:false}`，否则回 job 的 `job_id`、`transaction_id`、`progress` 和 `stage` |
| `document.create` | `methods::document_create` → `Kernel::create_document` | 一个 `Background` 层；`white` / `transparent` / `[r,g,b,a]` 直写；尺寸 ≤ 0 → `INVALID_ARGUMENT`，> 16384 → `OUT_OF_BUDGET` |
| `document.open_png` | `methods::document_open_png` → `Kernel::stage_open_png` | 先 `stbi_info` 查尺寸再解码；不是 PNG → `INVALID_ARGUMENT` |
| `document.snapshot` / `document.close` | `methods::document_snapshot` / `document_close` → `Kernel::close_document` | close 关闭 journal fd，文件保留 |
| `document.export_png` | `methods::document_export_png` → `Exporters::export_png` | 全画布 `composite_region` → `encode_png` |
| `layer.read` | `methods::layer_read` → `read_pixels` | 不传 `rect` = 全画布；输出 > `max_bin` → `OUT_OF_BUDGET` |
| `composite.read` | `methods::composite_read` → `Readers::composite` → `composite_region` | 同上 |
| `edges.read` | `methods::edges_read` → `Readers::edges` → `edge_features` | 同上 |
| `layer.thumbnail` | `methods::layer_thumbnail` → `Readers::thumbnail` | `max` 默认 64，范围 1..1024；`channel: "mask"` 返回蒙版的灰度 `(n, n, n, 255)`（盒式平均，四舍五入），没有蒙版 → `NOT_FOUND`；其他 `channel` → `INVALID_ARGUMENT` |
| `mask.read` | `methods::mask_read` → `read_layer_mask` | 不传 `rect` = 整张画布；r8 行优先、`stride = w`，没有存储的区域写缺省值；`generation` 是 `mask.generation`；图层不存在或没有蒙版 → `NOT_FOUND`；`rect` 与画布不相交 → `rect {0,0,0,0}`、`stride 0`、空二进制；输出 > `max_bin` → `OUT_OF_BUDGET` |
| `selection.read` | `methods::selection_read` → `read_selection` | 不传 `rect` = 选区的非零包围盒；r8 行优先、`stride = w`；没有选区 → `rect {0,0,0,0}`、`stride 0`、空二进制（§9 解读 40）；输出 > `max_bin` → `OUT_OF_BUDGET` |
| `edit.validate` | `methods::edit_validate` → `Kernel::validate` | 与 commit 完全相同的检查 + 在副本上真跑一遍，返回 `warnings`（例如某 op 没有影响任何像素），状态不变 |
| `edit.commit` | `methods::edit_commit` → `Kernel::begin_commit` / `run_commit` / `finish_commit` | 顺序：解析（`INVALID_ARGUMENT`）→ 策略（`PERMISSION_DENIED`）→ `expected_revision`（`REVISION_CONFLICT`）→ 拆分二进制 → 应用 op → 差分 → journal → 安装 |
| `edit.undo` / `edit.redo` | `methods::edit_undo` / `edit_redo` → `Kernel::step_history` | 没有可撤销 / 可重做的 → `INVALID_ARGUMENT` |
| `history.list` | `methods::history_list` | 全部条目（含可 redo 的）+ `cursor` |

op（`ops/registry.cpp` 的 `apply_one` 查注册表，实现在 `src/document/ops/*_ops.cpp`）：`fill.flood`（`flood_fill`）、`gradient.apply`（`apply_gradient`）、`canvas.resize`（`resize_canvas`）、`canvas.crop`（`resize_canvas` + `shift_mask`，§6.15）、`image.resize`（`resample_layers`）、`layer.transform`（`transform_raster`；纯整数平移走 `translate_raster`）、`layer.create`、`layer.delete`、`layer.duplicate`、`layer.rename`、`layer.opacity.set`、`layer.visibility.set`、`layer.blend.set`、`layer.reorder`、`layer.move` / `layer.group` / `layer.ungroup`（`move_subtree`，§6.22）、`adjustment.create` / `adjustment.update`（§6.23）、`layer.translate`（`translate_raster`，组 = 组内每个像素图层）、`layer.merge_down`（`merge_onto`）、`stroke.apply`（`apply_stroke`）、`fill.apply`（`fill_over`）、`pixels.clear`（`clear_pixels`）、`image.place`（`decode_png` + `write_pixels`）、`selection.set`（`rasterize_shape` + `apply_coverage`）、`selection.wand`（`flood_select` + `apply_coverage`）、`selection.from_alpha`（`alpha_coverage` + `apply_coverage`）、`selection.invert`（`invert_selection`）、`selection.feather`（`feather_selection`）、`selection.translate`（`translate_selection`）、`selection.clear`、`adjust.apply`（`apply_adjustment`）、`mask.add`（`make_layer_mask`）、`mask.delete`、`mask.apply`（`apply_mask_to_alpha`）、`mask.enable`、`pixels.move`（`move_pixels` + `translate_selection`）、`filter.apply`（`apply_filter`）。`stroke.apply` / `gradient.apply` / `fill.apply` / `adjust.apply` 带 `channel: "mask"` 时分别走 `apply_stroke_mask` / `apply_gradient_mask` / `apply_mask_lut(fill_mask_lut)` / `apply_mask_lut(adjust_mask_lut)`；`layer.translate`、`layer.transform`、`canvas.resize`、`image.resize` 另外对蒙版调用 `shift_mask` / `transform_mask` / `resample_mask`；合成（`visible_layers`、事务里的 `composite_layers`）与 `layer.merge_down` 把启用的蒙版交给 `CompositeLayer` / `merge_onto`。`stroke.apply`、`gradient.apply`、`fill.apply`、`fill.flood`、`pixels.clear`、`adjust.apply` 额外收到当前工作状态的选区（`selection_of(state)`，没有选区时为空指针，算子走原来的代码路径）。未知 op → `UNSUPPORTED`；操作对象或 `args` 里有未声明的键 → `INVALID_ARGUMENT`（`args.<key>: unknown key`，见 `args.cpp` 的 `expect_only`）；target 不存在 → `NOT_FOUND`；文档级 op（`canvas.resize`、`image.resize`、`selection.set`、`selection.invert`、`selection.feather`、`selection.translate`、`selection.clear`）忽略 `target_id`（页面发空串）；`selection.wand` 与 `selection.from_alpha` 的 `target_id` 是读取的源图层；错误消息带 `operations[i] (op): ` 前缀。

信封（`Service::handle`）：JSON 解析失败 / 不是对象 → `INVALID_ARGUMENT`（`request_id: null`）；`protocol_version` 不是 `"1.0"` → `UNSUPPORTED`，不做任何事；超出 `max_json`/`max_bin` 的帧被读掉丢弃并回 `OUT_OF_BUDGET`；帧魔数错误无法再同步，回一帧 `INVALID_ARGUMENT` 后以退出码 2 结束。任何异常都在 `handle` 内变成错误码（`bad_alloc` → `OUT_OF_BUDGET`，其他 → `INTERNAL_ERROR`），不会穿出帧循环。

## 5. 与 contracts 的对应

`packages/contracts/EditorKernelContracts.hpp` 是设计契约，Worker 走 JSON 线协议，没有实现 `IEditorKernel` 这个 C++ 接口。名称对应：

| 契约 | Worker |
|---|---|
| `StatusCode::{Ok, InvalidArgument, NotFound, RevisionConflict, PermissionDenied, OutOfBudget, Unsupported, Interrupted, DeadlineExceeded, InternalError, Cancelled}` | `editor::StatusCode`，名称和数值都相同 |
| `Snapshot` / `LayerSummary{id, name, visible, opacity}` | 快照 JSON 的 `nodes[]`（多出 `kind`、`parent_id`、`blend_mode`、`generation`、`bounds`） |
| `Snapshot::selection` / `SelectionSummary{bounds, generation}` | 快照 JSON 的 `selection`（`null` 或 `{bounds, generation}`）；`document-ir.schema.json` 里加了同名属性 |
| `PixelFormat::Mask8Unorm` | `selection.read` 与 `mask.read` 的 `format: "r8"` |
| `LayerSummary::mask` / `LayerMaskSummary{enabled, default_value, generation}` | 快照节点的 `mask`（`{enabled, default, generation}`，没有蒙版就没有这个字段）；`document-ir.schema.json` 的节点加了同名属性 |
| `EditTransaction` / `PolicyContext{origin, principal, granted_scopes, user_approved}` | 事务 JSON；`TxHeader`；`policy{principal, scopes, approved}` |
| `CommitReceipt{status, new_revision, id}` | 回执 JSON `{transaction_id, revision, journal_id, affected, snapshot}` |
| `TileRef{x, y, digest_sha256}` | journal 瓦片记录 `{layer_id, tx, ty, sha256}` |

`edit-transaction.schema.json` 的 op 枚举与 `native-rpc.schema.json` 的方法枚举还是早期版本（例如没有 `stroke.apply`、`document.create`），Worker 按 protocol.md 实现。选区这次把 7 个 `selection.*` op 加进了 op 枚举、把 `selection.read` 加进了方法枚举；调整把 `adjust.apply` 加进了 op 枚举（`args` 仍是不限定字段的 object，参数校验只在 Worker 里做）；蒙版把 `mask.add`、`mask.delete`、`mask.apply`、`mask.enable`、`pixels.move` 加进了 op 枚举、把 `mask.read` 加进了方法枚举（`args` 里的 `channel` 同样不在 schema 里）。几次都没有补齐此前就缺的其他 op / 方法（是否整体对齐 protocol.md 留给契约的维护者决定）。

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
- 图层组：合成的输入不再是“可见图层列表”，而是 `composite_program` 生成的 Layer / Begin / End 序列（§6.22）。没有组的文档生成的序列与以前的图层列表相同，代码路径和测量都不变。

### 6.3 缩略图

宽高按比例缩进 `max × max`（不放大：小于 `max` 的图层原尺寸返回）。输出像素 `(ox, oy)` 覆盖源区间 `[ox·W/tw, (ox+1)·W/tw)`（整数），盒式滤波在**预乘**空间做（`Σ c·a / Σ a`，`Σ a / n`），避免透明像素把颜色拉黑。

### 6.4 PNG

- 解码（`image_codec.cpp` `decode_image`）：非隔行 PNG 走自己的流式解码——扫描块表（IHDR/PLTE/tRNS/IDAT），zlib `inflate` 每次解出 256 行（= 一行瓦片）的过滤数据，逐行反滤波（5 种滤波）并转成 RGBA8，经 `RowSink` 直接写进图层瓦片。整张图从不同时存在于内存里：8192² 只多 2 × 8 MiB 的条带缓冲。支持全部颜色类型与位深（1/2/4/8/16，调色板 + tRNS，灰度 / RGB 的 tRNS 色键），与 stb 逐字节一致（`png_streaming_matches_stb_for_every_format` 覆盖 18 种组合、5 种滤波、IDAT 分 37 段）。隔行（Adam7）PNG 与 JPEG 仍用 `stb_image`（`STBI_ONLY_PNG` + `STBI_ONLY_JPEG`），整图解出后一次交给 `RowSink`；stb 的内存经 `STBI_MALLOC` 走 `heap_malloc`（§6.18）。16 位取高字节（与 stb 相同）；gAMA/iCCP 等色彩块被忽略（按 sRGB 处理）；块 CRC 不校验（与 stb 相同），压缩数据损坏由 inflate 报错。
- EXIF 方向（`image_orientation`）：JPEG 读 APP1 `Exif\0\0` 段里 TIFF IFD0 的 0x0112，TIFF 读 IFD0 的 274（两者共用 `tiff_read.cpp` 的 IFD 解析；缺失或不在 1–8 时按 1）。解码仍按存储方向写瓦片，之后 `orient_raster`（`rotate.cpp`，复用 `rotate_raster` 的瓦片旋转/翻转）把 8 种方向转正：2 水平翻转，3 转 180°，4 垂直翻转，5 顺时针 90° + 水平翻转（转置），6 顺时针 90°，7 顺时针 90° + 垂直翻转，8 逆时针 90°。打开（`open_flat`）转正后改写文档宽高；`image.place` 方向不为 1 时先整图解到临时 `Raster`、转正、再按转正后的尺寸裁剪放置。`oriented_dimensions` 给出转正后的尺寸，此后图像一律当作方向 1（导出不写方向标签）。测试 `open_and_place_apply_all_eight_exif_orientations` 用 stb 编码的 JPEG 插入手写 APP1，逐个方向核对像素位置。
- JPEG 编码（`encode_jpeg`）：`stb_image_write`，单线程；先把合成结果按 alpha 压到白底（JPEG 没有 alpha）。
- 编码（`encode_png`）：自己写 PNG 容器，行滤波用 libpng 的启发式（5 种滤波各算一遍残差绝对值和，取最小，按 16 行一组并行），压缩按 ~1 MiB 一块并行做原始 deflate（pigz 的做法：每块用前一块末尾 32 KiB 作字典，非末块 `Z_SYNC_FLUSH` 字节对齐，末块 `Z_FINISH`），各块的 adler32 / crc32 用 `adler32_combine` / `crc32_combine` 拼起来，写成一个 IDAT。zlib 级别 3（见 §7 的级别对比）。输出用 Python `zlib`（校验 CRC 与 adler32）和 macOS `sips` 读过。
- 偏差（任务原文“PNG 编解码用 stb”）：stb_image_write 单线程、4096² 照片类图像要 ~1.2 s（§7），所以编码换成上述并行实现（macOS SDK 自带的系统 zlib，不是下载的依赖）；stb 编码保留为 `encode_png_stb`（测试交叉验证、bench 对照），CMake 找不到 zlib 时 `encode_png` 自动退回 stb。

### 6.5 SHA-256

`Sha256` 类，流式 `update`/`finish`。在 `__ARM_FEATURE_SHA2`（Apple Silicon 默认开启）下用 `vsha256hq_u32` / `vsha256h2q_u32` / `vsha256su0q_u32` / `vsha256su1q_u32`，否则用可移植实现。测试覆盖 FIPS 180-2 的向量（空串、`abc`、448 位消息、一百万个 `a`）以及硬件路径与可移植路径在多种长度、分段方式下结果一致。

### 6.6 油漆桶（§5.1，`fill.flood`）

- 参考色：`sample: "layer"` 取目标图层的种子像素（空瓦片 = `(0,0,0,0)`）；`"composite"` 用 `composite_region` 合成 1×1 得到（与 `composite.read` 同一套 §6 代码，用当前事务里的工作状态，可见且 opacity > 0 的图层）。匹配：`max(|ΔR|,|ΔG|,|ΔB|,|ΔA|) <= tolerance`，8 位直通 alpha 值（`match_row` 用 `uabd`/`umax` 向量化，16 路）。
- 区域 = `clip ∩ 画布`（clip 与笔刷同一个解析函数，按像素中心）。区域外的像素一律当“不匹配”，所以 clip 既限制测试也限制填充。
- **两层结构**：每块瓦片一个状态 `Unknown / Empty（无匹配）/ AllMatch（区域内全匹配）/ AllFilled / Mixed`。只有 `Mixed` 才分配 64 KiB 的逐像素状态字节（0 不匹配、1 匹配未填、2 已填）；`AllMatch` 与空瓦片不分配任何东西。瓦片的匹配状态是**惰性**算的：只有填充前沿到达时才算（`sample: composite` 时就地合成这一块）。
- **连续（4 连通）**：从种子瓦片开始按“轮”推进。一轮里把所有有待处理种子的瓦片交给线程池（只有 1 块时直接在调用线程跑，避免唤醒开销），每块瓦片内部是**迭代**扫描线填充（显式栈 `vector<uint32_t>`，不递归）：取种子 → 左右扩展成一段 → `memset` 为已填 → 对上下两行在 `[xl, xr]` 内找“匹配未填”的连续段，每段压一个种子。段碰到瓦片边界时，把相邻瓦片边上的那一段（横向）或那一个像素（纵向）作为种子交给邻居，下一轮处理。`AllMatch` 瓦片收到落在区域内的种子就整块变成 `AllFilled`（矩形 4 连通），只向四个邻居发整条边，不碰像素。瓦片可以被多次访问（迷宫、蛇形走廊），已填像素直接跳过，所以总工作量 ≈ 被填像素 + 段数。8192² 也只用堆内存：栈深度 ≤ 一块瓦片里的段数，跨瓦片靠轮次（测试 `flood_serpentine_revisits_tiles` 是 8192×520 的蛇形走廊，要来回穿过 32 列瓦片 260 次）。
- **全局（`contiguous: false`）**：区域内所有瓦片并行算匹配，匹配即填充。
- **写回**：先分组再并行。`AllFilled` 且区域覆盖整块瓦片的，结果只取决于源瓦片内容，所以按 `(源 Tile 指针, 宽, 高)` 分组，每组只算一次（空瓦片也是一组），然后所有槽位共享同一块结果瓦片 —— 4096² 白底（`fill_raw` 共享同一块）填充后仍只有 1 块瓦片、journal 只哈希 1 次。其余（`Mixed`、部分覆盖的 `AllFilled`）`writable()`（COW）后逐像素合成并 `finish`。没有被填像素的瓦片不会被 COW。
- 合成算术与 `fill.apply` 完全相同（`over_pixel`：§6 normal 公式 + `quantize8`）。两个只改速度不改结果的捷径：颜色 alpha = 255 时直接写颜色字节（`as = 1` 时 `ao = 1`、`Co = cs ± 1 ulp`，量化后恰为原值；`over_pixel_opaque_source_is_a_copy` 对 256 种颜色 × 全部 65536 种 `(Cb, Ab)` 逐个核对）；否则缓存“上一个输入像素 → 输出”，均匀区域每像素只是一次比较。
- 颜色 alpha = 0 时与 `fill.apply` 一样什么都不改（返回空矩形，`edit.validate` 给 warning）。

### 6.7 渐变（§5.2，`gradient.apply`）

- 全部 `float`、按 §5.2 书写顺序：`q = p - a`，`e = b - a`；linear `t = (qx·ex + qy·ey) / (ex·ex + ey·ey)`；radial `t = sqrt(qx·qx + qy·qy) / sqrt(ex·ex + ey·ey)`；`clamp(t, 0, 1)`；`mix(f, t, k) = f·(1-k) + t·k`（WGSL `mix` 的定义）；`S = g_a · opacity`；然后与笔刷相同的 `A = S + A_l(1-S)`、`C = (C_b·S + C_l·A_l·(1-S)) / A`。`-ffp-contract=off`，无 FMA，WGSL 版按同一顺序写即可在 ±1 内对上。
- `|b - a| = 0` 用 float 判断（`ex·ex + ey·ey == 0`，包括下溢到 0 的极短向量），`INVALID_ARGUMENT`；坐标限制在 ±1e7（与印点相同），避免平方溢出。
- 按瓦片并行：每块先算整块的 `t` 与 `S`（两个线程局部 256×256 float 缓冲，循环 4 路向量化），没有 `S > 0` 的瓦片不 COW、不进 journal（例如 `from`/`to` 某端 alpha 为 0 的区域）。然后逐行 SoA：把 RGBA8 转成四个 float 平面 → 公式（`S == 0` 的像素选回原值，`quantize8(v/255) == v` 保证逐位不变）→ 每平面量化 → 交错写回。编译器报告确认这几段循环都是 NEON 向量化的。测试 `gradient_matches_naive_reference` 拿逐像素的朴素实现在 700×530（跨瓦片，含 clip、透明像素、opacity）上逐字节比较。

### 6.8 画布大小（§5.3，`canvas.resize`）

- 偏移：`dx = floor((width - W) * ax + 0.5)`（`anchor_offset`，与 JS `Math.round` 相同，见 §9 解读 27），`dy` 同理。
- 输出：每个图层一个新的 `Raster(width, height)`；所有图层 × 新网格的瓦片放进一次 `parallel_for`。每块目标瓦片（`canvas_tile`）：
  - `part` = 目标瓦片 ∩ 旧画布平移后的位置；为空 → 空瓦片（底层且有 `fill` 时写填充色）。
  - **256 对齐**（`dx % 256 == 0 && dy % 256 == 0`）：目标瓦片对应恰好一块源瓦片。源瓦片的有效区（旧画布内的部分）平移后若恰好等于 `part`（没有被新画布裁掉），直接共享源 `TilePtr`，不碰像素。依据是 §2.1 的不变式：瓦片在画布外的字节恒为 0，所以共享过去后新画布外的部分也是 0。被裁掉的边缘瓦片走下面的复制路径。
  - **共享的均匀瓦片**：op 开始时把“在网格里出现 ≥ 2 次的完整瓦片指针”（`fill_raw` 的白底、`layer.create` 的 `fill`）挑出来，并行检查是否所有 65536 个像素相同。目标瓦片完全被源覆盖、且覆盖它的源瓦片都是同一块均匀瓦片时，直接共享那块（结果与逐像素复制逐位相同）。所以白底 / 纯色图层在非对齐偏移下也不复制像素，journal 也不重算摘要。
  - 其他：新建零瓦片，按源瓦片分段 `memcpy` 行；底层且有 `fill` 时把暴露区（目标有效区减 `part`）逐行写成填充色（直写，与 `layer.create` 的 `fill` / 文档背景一致，不是 source-over）；`update_tile_bounds`，全零则不保存。
- 填充色全零（`[0,0,0,0]`）等同于不填。完整暴露的 256² 瓦片共享同一块预先填好的瓦片。
- 宽高都不变时整个 op 什么都不做，给一条 warning（`canvas size unchanged`）。

### 6.9 图像大小（§5.4，`image.resize`）

- **坐标**：`u = (x + 0.5) * W / width - 0.5`（double）。
- **nearest**：源像素 `floor((2x + 1) * W / (2 * width))`（整数运算，等价于“包含采样点 `(x+0.5)·W/width` 的像素”，再钳到 `W-1`）。直接复制字节；源 alpha 为 0 的像素写 `(0,0,0,0)`（预乘后再除回来的结果，见 §9 解读 29）。
- **bilinear / bicubic**：可分离。每个轴预先算一张权重表（`resample_axis`）：
  - 缩放比 `s = W / width`；`s > 2` 时核放宽 `k = s` 倍（`w = K((i - u) / k)`，半径 `R·k`，R = 1 / 2），`s ≤ 2`（包括恰好 2 倍）不放宽 —— 按 §5.4 的“more than 2×”。
  - 取 `[ceil(u - R·k), floor(u + R·k)]` 内的整数 `i`，越界的下标钳到边（clamp to edge：权重加到 0 或 W-1 上），去掉两端为 0 的权重，再除以权重和（放宽后离散权重和不为 1；不放宽时归一化只改变末位）。权重在 double 里算，存成 float。
  - bicubic `K` 是 Catmull-Rom（a = -0.5）：`|t|<1: (a+2)|t|³-(a+3)|t|²+1`，`1≤|t|<2: a|t|³-5a|t|²+8a|t|-4a`。
- **按目标瓦片**（`filter_tile`）：目标瓦片的源足迹 = 各列 / 各行权重区间之并 `[xmin,xmax]×[ymin,ymax]`。足迹内全是空瓦片 → 结果空瓦片；足迹内全是同一块共享的均匀瓦片（alpha ≠ 0）且目标瓦片是完整 256² → 直接共享那块（常数信号滤波后仍是常数，量化后与原值相同）。否则对足迹内每一源行 `s`：
  1. 读 `[xmin, xmax]` 的像素转成预乘浮点 `(c·a, a)`（`c = v/255`，与 `v/255` 表逐位相同的向量化除法）；整行都是空瓦片则跳过；
  2. 横向：对瓦片内每列按权重表求和（4 通道一组，按权重下标顺序累加）；
  3. 纵向用**散射**：y 轴权重表预先转置成“源行 → (目标行, 权重)”列表（CSR），把这一行乘权重加到 1 MiB 的瓦片累加器里对应的目标行上（`axpy`，16 路向量化）。
  这样每个线程只要一块 256×256×4 float 的累加器 + 一行缓冲，与缩小倍数无关（16384 → 1 也不会按源行数分配内存）；收集式（gather）需要缓存足迹内全部横向结果，极端缩小时每线程可达 64 MiB。
- **输出**：`A = Σ`；`a8 = quantize8(A)`；`A > 0` 且 `a8 ≠ 0` 时 `C = quantize8(P / A)`（`quantize8` 先钳到 0..1，所以 bicubic 的过冲 / 负瓣被钳掉），否则整个像素写 0。用 `P / A` 而不是 `P / clamp(A)`：A 过冲到 1.06 时颜色仍是正确的比值。
- 结果：透明邻居不会染色 —— 白色不透明像素旁边是 `(255,0,0,0)` 时，预乘后红色的贡献是 0，`P/A` 恰好是 1（同一组权重、同一顺序求和，分子分母逐位相同），测试检查 bilinear / bicubic 结果里所有 alpha > 0 的像素都是 `(255,255,255)`。
- bicubic 在两个方向的负瓣相乘时为正：不透明矩形缩小后，矩形外对角的那一个像素会得到 alpha 1（例如测试里 600×400 → 300×200 时 `(99, 49)` = `(0,0,255,1)`），所以 bounds 比矩形大 1 像素。这是公式的结果，没有特殊处理。
- 宽高都不变时不做任何事并给 warning（`image size unchanged`）—— 否则 alpha 为 0 但带颜色字节的像素会被清零，这不是“什么都没变”。

### 6.10 自由变换（§5.5，`layer.transform`）

- 矩阵 `M = [[a, c], [b, d]]` + `(e, f)`，`det = a·d - b·c`；`|det| < 1e-8` 或不是有限数 → `INVALID_ARGUMENT`。逆矩阵 `J = M⁻¹` 在 double 里算一次，目标像素中心 `p'` 的源采样点 `s = J·(p' - (e, f)) - 0.5`（每个像素直接算，不累加增量，避免漂移）。
- **纯整数平移**（`a = d = 1`、`b = c = 0`、`e`、`f` 是整数）直接调用 `layer.translate` 的同一段代码（`translate_layer` → `translate_raster`），所以与 `layer.translate` 逐字节相同（包括 alpha 为 0 的颜色字节）、rect 也相同；单位矩阵就是平移 0，什么都不做（rect 为空、generation 不变、`edit.validate` 给 warning）。
- **核放宽**：用 `J` 的**行**长度 `kx = |(J00, J01)|`、`ky = |(J10, J11)|` 作为“沿源 x / 源 y 轴每走一个目标像素，源坐标最多走多远”；`> 2` 时该轴的核放宽 `k` 倍（与 §5.4 一样严格大于 2），否则不放宽。对“旋转 × 各向同性缩放”这正好是奇异值的倒数，对轴对齐缩放等于 §5.4 的 `W/width`；有切变时是近似（见 §9 解读 34）。
- **只算需要的区域**：裁剪框 `clip` = 旧图层 bounds（alpha ≠ 0 的包围盒）∩ 画布；核支撑能碰到 `clip` 的采样点 `q` 落在 `[clip.x + 0.5 - R·kx, clip.right - 0.5 + R·kx] × …`（nearest：`[clip.x, clip.right)`），把这个矩形的四角正向变换、取包围盒、外扩 1–2 像素再裁到画布。区域外的目标像素一律透明（新 `Raster` 里根本不分配）。bounds 之外的源像素 alpha 都是 0，预乘后贡献为 0，所以按 bounds 裁剪不改变结果。
- **按块并行**：区域切成与 64 对齐的块（每块落在一块瓦片里），所有块一次 `parallel_for`，事先给区域内每块瓦片分配零瓦片，最后并行 `update_tile_bounds`，全零的不保存。块大小按“源足迹 ≤ 2¹⁹ 像素”选（64、32、…、1）：足迹宽 ≈ `B·(|J00|+|J01|) + 2R·kx + 6`。
- **每块**：算出块四角的源采样点，外扩核半径得到足迹矩形，把足迹 ∩ `clip` 转成预乘浮点缓冲（`v/255` 向量化除法，逐位等于查表；足迹的其余部分清零，“源画布外 / 图层外是透明”就这样实现，不需要逐抽头判断边界）。然后逐像素：
  - 支撑完全落在 `clip` 外的像素直接跳过；
  - **不放宽**（两轴 `k = 1`）走固定抽头路径：`f = s - floor(s)`，bilinear 权重 `(1-f, f)`，bicubic 用 Catmull-Rom 在 `f` 处的展开式 `w0 = ((-0.5f+1)f-0.5)f`、`w1 = (1.5f-2.5)f²+1`、`w2 = ((-1.5f+2)f+0.5)f`、`w3 = (0.5f-0.5)f²`（与 `resample_kernel` 在 `1+f, f, 1-f, 2-f` 处的值数学上相同，float 计算）；2×2 / 4×4 抽头，4 个通道用 16 字节向量（`vector_size(16)`，逐元素运算与标量写法逐位相同，`-ffp-contract=off` 下不融合）先按行横向求和、再乘行权重累加；
  - **放宽**走通用路径：`[ceil(s - R·k), floor(s + R·k)]` 内每个抽头 `K((i - s)/k)`（double 求值、存 float），同样先横后纵；
  - 归一化：`norm = Σwx · Σwy`（**包括落在透明区域的抽头**——它们贡献 0 但计入权重和，所以图层边缘会渐隐，而不是像 §5.4 那样钳到边）；`A = Σ(w·a) / norm`，`C = Σ(w·c·a) / Σ(w·a)`（norm 约掉），量化与 alpha 为 0 的处理同 §6.9。
  - 足迹超过 2¹⁹ 像素（bicubic 缩小到约 1/180、bilinear 约 1/360 以下）即使 1×1 的块也放不下：这种极端情况走“直接模式”，逐抽头从瓦片读像素（抽头先裁到 `clip`），慢但不额外占内存。
- **nearest**：`floor(q)`（`q = J·(p' - (e,f))`，即包含采样点 `s + 0.5` 的源像素）在 `clip` 内且 alpha ≠ 0 时复制 4 字节，否则透明。
- `affected.rects` = 旧 bounds ∪ 新图层 bounds（逐像素的结果，不是理论包围盒）。旧 bounds 为空的图层不处理（warning）。

### 6.11 选区（§5.6）

数据结构见 §2.2。所有选区 op 都分两步：先得到一张**覆盖率网格**（同样是 `Mask`，外加 `scale`：值 `v` 表示 `c = v / scale`），再用 `apply_coverage` 与已有选区按 `mode` 组合成新的选区。

- **矩形 / 全选**：`x0 = floor(x + 0.5)`、`x1 = floor(x + w + 0.5)`（`y` 同理，JS `Math.round`），裁到画布；矩形内值 255、`scale = 255`。完整瓦片直接用共享的全 255 瓦片，不分配。
- **椭圆 / 多边形**（`rasterize_shape`）：采样网格每像素 `n × n`（`antialias` 时 n = 4，否则 n = 1）。把第 `s` 个横向子采样点记作 `xs = (s + 0.5) / n`，它恰好等于 `x + (i + 0.5) / 4`（`s = 4x + i`，double 里精确）。
  1. 按 32 像素行一段并行：对每个子采样行 `ys` 求出“在形状内的子采样列区间” `[a, b]`。椭圆：先用 `cx ± rx·sqrt(1 - dy²)` 得到候选端点，再用规范里的逐点判定 `((xs-cx)/rx)² + dy² ≤ 1`（double，`dy = (ys-cy)/ry`）把两端各向内 / 向外修正到第一个不满足的点为止，所以结果与逐点测试**逐位相同**（凸形状每行是一个区间）。多边形：每段先挑出 y 范围相交的边；对每个 `ys`，`ymin ≤ ys < ymax` 的边求交点 `xc = x0 + (ys - y0)(x1 - x0)/(y1 - y0)`（水平边忽略），按 `xc` 排序后累加方向（向下 +1、向上 -1），累计非 0 的区间就是内部：子采样点在内当且仅当 `Σ_{xc ≤ xs} dir ≠ 0`（非零环绕规则）。
  2. 按瓦片并行：每个像素数落在区间里的子采样点（0..16，中间整像素一次加 n，两端按余数），存成瓦片字节；`antialias` 时 `scale = 16`（`c = count / 16`，float 精确），否则 `0/255`、`scale = 255`。瓦片矩形被所有子采样行的某个区间整段覆盖时直接共享“全 16”的瓦片，和区间都不相交的瓦片是空指针，不分配。
- **组合**（`apply_grid`，按瓦片并行）：每块覆盖率分成三类 —— `Zero`（空瓦片，或羽化时离覆盖率包围盒超过核半径）、`One`（`uniform == scale`）、`Values`（逐像素 `c`）。前两类用瓦片级捷径，都与逐像素公式逐位相同（`quantize8(unorm8(m)) == m`，`max(e, 0) = e`，`min(e, 1) = e`）：

  | mode | `Zero` | `One` | `Values` |
  |---|---|---|---|
  | `replace` | 空 | 全 255 | `c` |
  | `add` | 共享旧瓦片 | 全 255 | `max(e, c)` |
  | `subtract` | 共享旧瓦片 | 空 | `min(e, 1 - c)` |
  | `intersect` | 空 | 共享旧瓦片 | `min(e, c)` |

  逐像素：`e = m / 255`（`unorm8`），按表在 float 里算，`m' = quantize8(v)` = `floor(clamp(v, 0, 1)·255 + 0.5)`，只在这里量化一次。结果瓦片经 `finish_mask_tile` 规范化，全空就是“没有选区”。
- **羽化**（`blur_tile`）：`σ = radius / 2`，`R = ceil(3σ)`，权重 `exp(-j²/(2σ²))` 在 double 里算并除以和，再转 float（`gaussian_weights`）。每块输出瓦片：
  1. 横向：对行 `[y0 - R, y1 + R)` 的每一行，读列 `[x0 - R, x1 + R)` 的覆盖率字节（画布外 = 0），转成 `c`；输出 `h(x) = Σ_j w_j · c(x - R + j)`，**j 从小到大、从 `0.0f` 开始 `acc = acc + w·v`**。
  2. 纵向：同样的写法对 `h` 的 `2R + 1` 行求和，得到这块的 `c`，再按上表组合。
  - 捷径（都逐位精确）：窗口内全 0 → 0；横向窗口全是 1 → `S1`（`S1` 就是用同样顺序算的 `Σ w_j·1`）；纵向窗口全是 `S1` → `S2 = Σ w_j·S1`（同样顺序）；纵向求和跳过整行为 0 的行（加 `+0.0f` 不改变 `acc`）。横向用前缀计数判断窗口，纵向用随行滑动的逐列计数。所以只有离边缘 `R` 以内的像素做完整的 `2R + 1` 次乘加，形状内部与远处都是 O(1)。
  - 需要完整计算的连续列段用“j 在外、x 在内”的循环（每个输出的求和顺序不变，内层对 x 向量化）。每个线程一块 `(256 + 2R) × 256` 的 float 缓冲（R = 375 时约 1 MiB）；横向结果按输出瓦片重算，冗余 `(256 + 2R)/256` 倍（R = 60 时 1.5 倍）。
  - 测试 `selection_feather_symmetry_and_reference` 用不带任何捷径的朴素两遍 float 实现逐字节比较（羽化 12 与 40，跨瓦片），以及全选羽化与朴素实现逐字节相同（覆盖 `S1`/`S2` 捷径）。
- **魔棒**（`flood_select`，在 `flood.cpp`）：与 `fill.flood` 共用同一个 `run_flood`（参考色、`max(|Δ|) ≤ tolerance`、连续 4 连通 / 全局、`sample`、按瓦片两层状态），没有 clip；结束后 `AllFilled` 瓦片 → 全 255（完整瓦片共享），`Mixed` 瓦片 → 已填像素 255，`scale = 255`，再按 `mode` 组合。查找区域时不看已有选区。
- **来自 alpha**：图层每块瓦片的 alpha 字节拷成覆盖率（`scale = 255`，`c = A / 255`），空图层瓦片 → 空。
- **反选**：逐瓦片 `255 - m`；空瓦片 → 全 255（完整瓦片共享），全 255 → 空。没有选区 = 全选。
- **平移**：`dx`、`dy` 先钳到 ±画布尺寸；每块目标瓦片取源矩形，256 对齐且是完整瓦片时直接共享源瓦片指针，否则逐行 `memcpy`；移出画布的丢掉。
- **`selection.feather`**：把已有选区当作 `scale = 255` 的覆盖率，羽化后以 `replace` 写回。
- **遮罩**（§5.6 的 masking）：五个像素 op 收到 `const Mask *`，对每块要写的图层瓦片查同一下标的掩码瓦片：空 → 整块跳过（不 COW、不进 journal、不进 rect）；`uniform == 255` → 走没有选区时的原代码（`x·1.0f == x`，逐位相同，包括 `fill.apply` 的共享瓦片、油漆桶的分组与不透明快速路径）；否则逐像素 `k = m / 255`（`unorm8`，与 `float(m) / 255.0f` 逐位相同）。精确的 float 顺序：
  - `stroke.apply`：`s = (1 - P)·opacity; s = s·k`，`s == 0` 的像素不动，之后与 §5 相同。橡皮同样。
  - `gradient.apply`：`s = mix(fa, ta, t)·opacity; s = s·(m / 255.0f)`（单独一个向量化循环），`s == 0` 不动。
  - `fill.apply` / `fill.flood`：`as = color[3] / 255`，`a = as·k`，用 `a` 做 §6 normal source-over（`over_pixel`）；`k == 0` 的像素不动。油漆桶：k = 255 的像素走原来的快速路径（不透明直写 / 记忆化）。
  - `pixels.clear`：`A = quantize8(A_l·(1 - k))`，颜色字节不变；`k == 0` 或 `A_l == 0` 的像素不动（公式结果相同）。没有选区时仍是原来的整块清零（§9 解读 48）。
  - 笔刷与渐变的工作区域先与选区非零包围盒求交，渐变 / 填充 / 清除 / 油漆桶的 `affected.rects` 逐瓦片与掩码瓦片的非零包围盒求交（油漆桶是实际写入像素的包围盒）。
  - 测试里用“左 1/6 k = 0、中间 k = 128、右边 k = 255”的掩码（600×560，跨瓦片，含一整块 k = 255 的完整瓦片）对五个 op 检查：k = 0 处与原图逐字节相同（含 alpha 0 但带颜色字节的像素），k = 255 处与不带选区的结果逐字节相同，k = 128 处等于手算值；笔刷另外在随机掩码 + 随机图层上与按公式逐像素的朴素实现逐字节比较。
- **平移**：`canvas.crop` 把选区平移 `(-x0, -y0)` 到新画布（§6.15）。
- **丢弃**：`canvas.resize` / `image.resize` 在尺寸真的改变时（`install_rasters`）把选区设为空；`layer.translate` / `layer.transform` / `layer.merge_down` / `image.place` 不看选区。
- **`selection.read`**：`rect ∩ 画布` 的掩码字节，行优先、从上到下、每行 `w` 字节（`stride = w`），按瓦片并行 `memcpy`（空瓦片写 0）。字节就是存储值，页面可以直接上传成 `r8unorm` 纹理。

### 6.12 调整（§5.7，`adjust.apply`）

**浮点顺序**（CPU golden；WGSL 预览 / bake 按同一顺序写）。全部 32 位 `float`，`-ffp-contract=off`（无 FMA），`min(a, b) = b < a ? b : a`、`max(a, b) = a < b ? b : a`（输入里没有 NaN，与 WGSL 的 `min`/`max` 相同）：

```
c = v / 255（unorm8 表，与 float(v) / 255.0f 逐位相同）；k = m / 255，没有选区时 k = 1
invert       c' = 1 - c
desaturate   mx = max(max(r, g), b); mn = min(min(r, g), b); l = (mx + mn) / 2; c' = l
threshold    Y = 299·R + 587·G + 114·B（8 位整数，精确）; c' = Y >= 1000·level ? 1 : 0（三个通道相同）
levels       ib = in_black / 255, iw = in_white / 255, ob = out_black / 255, ow = out_white / 255（都是 unorm8 表值）
             inv = 1 / gamma                    （gamma 是 JSON 数的 float32，inv 在 float 里算一次）
             t = clamp((c - ib) / (iw - ib), 0, 1)
             t = t > 0 ? pow(t, inv) : 0        （CPU 是 libm powf；t = 0 不调用 pow）
             c' = ob + (ow - ob) · t
             有逐通道记录（非恒等）时先用该通道的 ib/iw/inv/ob/ow 算一遍，结果再进复合记录：c' = L(复合, L(通道, c))
hue_saturation
             H = float(hue); S = float(saturation) / 100; L = float(lightness) / 100
             mx = max(max(r, g), b); mn = min(min(r, g), b)
             l = (mx + mn) / 2; d = mx - mn
             d == 0:  h = 0, s = 0
             否则:     s = d / (1 - abs(2·l - 1))
                      (num, off) = mx == r ? (g - b, 0) : mx == g ? (b - r, 2) : (r - g, 4)   （先比 r 再比 g）
                      h = 60 · (num / d + off); if (h < 0) h = h + 360
             h2 = h + H; if (h2 < 0) h2 = h2 + 360; if (h2 >= 360) h2 = h2 - 360           （两个 if 依次判断）
             s2 = clamp(s · (1 + S), 0, 1)
             a = s2 · min(l, 1 - l)
             q = h2 / 30
             f(n) = { kk = n + q; if (kk >= 12) kk = kk - 12; l - a · max(min(min(kk - 3, 9 - kk), 1), -1) }
             r' = f(0), g' = f(8), b' = f(4)
             c'' = L >= 0 ? c' · (1 - L) + L : c' · (1 + L)
curves       c' = lut[lut_c[v]] / 255           （v 是本通道 8 位值；lut_c 是该通道曲线，没有时为恒等；unorm8 表）
brightness_contrast
             B = float(brightness) / 255
             C = float(contrast)
             K = contrast >= 0 ? 1 / (1 - C / 101) : 1 + C / 100
             t = (c - 0.5) · K + 0.5 + B        （从左到右：((c - 0.5) · K + 0.5) + B）
             c' = clamp(t, 0, 1)                （§9 解读 79）
posterize    整数（i32，div 向零截断，操作数都非负）：l1 = levels - 1
             t = (2·v·l1 + 255) div 510
             q = (2·t·255 + l1) div (2·l1)
             c' = q / 255                       （unorm8 表）
store        v = c + (c' - c) · k;  byte = floor(clamp(v, 0, 1) · 255 + 0.5)；alpha 字节不变
```

- RGB→HSL 是 §5.7.1 的六棱锥公式；HSL→RGB 用 CSS Color 4 / Wikipedia 的“alternative”写法，常数（3、9、12、30）都精确、无分支（选择理由见 §9 解读 57）。`mod 12` 只需一次条件减法（`kk ∈ [0, 20)`）。`h2` 的两个 `if` 依次判断，理由见 §9 解读 56。
- 代码里 `d == 0` 用“安全除数”（`num / (d == 0 ? 1 : d)`）算完再 `select`，没有 NaN；结果与上面的分支写法逐位相同。
- 色相饱和度 0/0/0 与色阶默认参数（0/255/1/0/255）对全部 2²⁴ 种颜色都是恒等（测试穷举）；反相两次也恒等。

**实现**：

- **查表**：反相、色阶、曲线、亮度/对比度、色调分离的 `c'` 只取决于本通道的 8 位值，阈值的 `c'` 只有 0 / 1 两种，所以输出字节是 `(k, c)`（阈值再加 `c'`）的函数。op 开始时按上面的公式（同一个 `adjust_store`）算一张 `[k][c]` 字节表：没有部分覆盖的掩码瓦片时只算 `k = 255` 一行（256 项），否则 256 行（阈值两张，共 128 KiB，按行并行）。逐像素只是 3 次查表，结果与逐像素浮点逐位相同（测试 `adjust_matches_per_pixel_formula`）。
- **浮点行**：去色、色相饱和度按行做 SoA：RGBA8 → 三个 float 平面（`k` 一个平面）→ 公式（`hue_saturation` 强制内联，分支全写成选择，编译器报告确认整段 4 路 NEON 向量化，含 3 次除法）→ 每平面量化 → 只把 `A ≠ 0 且 k ≠ 0` 的像素写回。
- **瓦片分类**（`apply_adjustment`）：区域 = 图层 bounds ∩ 选区非零包围盒；区域内每块瓦片：图层瓦片为空或 bounds 为空 → 跳过；掩码瓦片为空 → 跳过（不 COW、不进 journal）；掩码瓦片 `uniform == 255` 或没有选区 → `k = 1` 的整块；否则逐像素 `k`。
  - `k = 1` 的整块按 `(源 Tile 指针, 瓦片内 sub)` 分组：同一块共享瓦片（`fill_raw` 的白底等）只算一次，结果瓦片在所有槽位共享（4000×3000 白底反相：165 块内部瓦片只算 1 次、共享 1 块结果；`fill_raw` 本来就不共享的 27 块边缘瓦片各算一次）。只有 1 个槽位的组直接 `writable()`（COW）就地改。
  - 部分覆盖的瓦片先找第一行“`A ≠ 0` 且 `k ≠ 0`”的像素，找不到就不 COW；找到后从那一行开始处理。
  - alpha 不变，所以瓦片 `bounds` 不变，写完不调用 `finish`（省掉一次 64K 像素扫描）；`writable()` 已把摘要缓存作废。
- `affected.rects`：至少处理了一块瓦片时就是“图层 bounds ∩ 选区包围盒”（§5.7 原文），不是逐像素包围盒；一块都没处理（空图层、选区与图层不相交、交集里全是 `k = 0` 或 `A = 0`）→ 空矩形，`edit.validate` 给 `no pixels affected`。

### 6.13 图层蒙版（§5.8）

数据结构见 §2.2（空指针 = 缺省值的 `Mask` 网格）。

**来源**（`make_layer_mask`）：`reveal_all` / `hide_all` = 空网格 + 缺省值 255 / 0；`selection` = 直接共享当前选区的 `Mask`（选区的空指针 = 0 正好是缺省值 0，不复制任何字节）；`selection_inverse` = 缺省值 255，逐瓦片 `255 - m`，选区的空瓦片仍是空指针（255 = 缺省值），选区的全 255 瓦片变成共享的全 0 瓦片。没有选区时 `selection` / `selection_inverse` 退化成 `reveal_all` / `hide_all`。

**合成**（`composite_span_out`、`merge_onto`）：每块瓦片、每个图层先取蒙版瓦片：`uniform == 0` → 这个图层在这块瓦片里整块跳过；`uniform == 255` → 走没有蒙版的原代码（`A·1.0f == A`，逐位相同）；否则走模板化的带蒙版行（循环带同样的 `vectorize(enable)` 提示；没有再用编译器报告核对它确实向量化）。`document.export_png`、`composite.read`、`fill.flood` / `selection.wand` 的 `sample: "composite"` 用同一套代码，所以处处遵守 §5.8。

**在蒙版上画**：`stroke.apply` 与像素共用 `run_stroke`（分箱、`P` 缓冲、选区遮罩完全相同），只是写回目标换成蒙版：新网格先拷指针表，被碰到的瓦片 `editable_mask_tile`（存储的瓦片复制一份，或者按缺省值填一块），写完 `finish_mask_tile(…, value)`，结果处处等于缺省值的瓦片回到空指针。渐变同样复用 `tile_coverage`（`t` 与 `S` 两个缓冲）。`fill.apply` 与 `adjust.apply` 的结果只取决于 `(k, n)`，所以 op 开始时按下面的公式建一张 256×256 的表 `lut[k][n]`（65536 次标量计算），逐像素一次查表，与逐像素浮点逐位相同。没有选区且作用于整张画布（`fill.apply` 不带 `rect` 或 `rect` 覆盖画布；`adjust.apply` 没有选区）时，**缺省值也一起映射**：`value' = lut[255][value]`，只处理存储的瓦片，空瓦片自动就表示新的缺省值 —— 16384² 的 `reveal_all` 蒙版反相是 O(1)，快照的 `default` 变成 0（§9 解读 65）。

**浮点顺序**（CPU golden；WGSL 按同一顺序写，全部 32 位 `float`、无 FMA）：

```
合成      as = (A / 255) * (n / 255) * opacity          （左结合：先 A·k，再乘 opacity；之后是 §6 的公式）
灰度      g  = float(299·R + 587·G + 114·B) / 255000     （整数和精确，最后一次 float 除法）
值        c  = n / 255                                    （unorm8 表）
笔刷/橡皮 S  = (1 - P) * opacity;  有选区时 S = S * (m / 255);  S == 0 → 不动
          n' = quantize8(c + (g - c) * S)                 （橡皮用它的 color，和笔刷一样）
渐变      t  按 §5.2;  S = mix(fa, ta, t) * opacity;  有选区时 S = S * (m / 255);  S == 0 → 不动
          g  = mix(gf, gt, t)，gf / gt 是 from / to 的灰度，mix(a, b, t) = a·(1 - t) + b·t
          n' = quantize8(c + (g - c) * S)
填充      S  = color[3] / 255;  有选区时 S = S * (m / 255);  S == 0 → 不动
          n' = quantize8(c + (g - c) * S)
调整      t  = 把 (n, n, n) 当像素按 §6.12 算出的第一个通道（反相 t = 1 - c）
          n' = quantize8(c + (t - c) * k)，k = m / 255，没有选区时 k = 1（与 §6.12 的 store 相同）
quantize8(v) = floor(clamp(v, 0, 1) * 255 + 0.5)
```

**跟随图层**：

- `layer.translate`（以及纯整数平移的 `layer.transform`）、`canvas.resize`：`shift_mask(src, value, W', H', dx, dy)`。目标瓦片的源区域里没有存储的瓦片 → 空指针（缺省值）；256 对齐且源是完整瓦片 → 直接共享源瓦片指针（含空指针，两边都是缺省值）；否则按缺省值填一块再按源瓦片逐行 `memcpy`。蒙版 rect = 存储瓦片的包围盒 ∪ 它平移后的位置（瓦片粒度，“可能变化”）。图层像素为空时蒙版照样移动。
- `image.resize`：`resample_mask` 用 §5.4 同一张轴权重表（`resample_axis`：钳到边、`> 2` 倍时放宽），单通道、不预乘，可分离 float：对足迹内每一源行先横向 `acc = acc + w·v`（下标从小到大），再纵向同样求和，`quantize8`（bicubic 过冲被钳掉）。足迹里没有存储瓦片的目标瓦片 → 空指针。`nearest` 直接按 `nearest_index` 取字节。
- `layer.transform`：`transform_mask` 用 §5.5 的同一个逆矩阵、同一组核（`resample_kernel`）与放宽系数，在 double 里逐像素算：`v = d + Σ_j wy_j Σ_i wx_i (v_ij − d) / (Σwx · Σwy)`，`d` 是缺省值，画布外与空瓦片的抽头取 `d`（所以只需要遍历落在存储瓦片上的抽头，代价与存储瓦片成正比）；数学上等于“画布外 = 缺省值”的归一化加权平均。目标瓦片的源足迹里没有存储瓦片 → 空指针；足迹里全是同一个均匀值（含缺省值）→ 整块就是这个值（羽化椭圆蒙版内部的完整瓦片因此还是共享的全 255 瓦片）。`nearest`：包含采样点的源像素，画布外 = 缺省值。蒙版 rect = 新旧存储包围盒之并。这条路径不与像素的 float 固定抽头路径逐位一致（蒙版是单独的通道，没有 GPU 镜像）；测试拿朴素 double 实现比较，差 ≤ 1。
- `layer.duplicate`：拷贝 `LayerMask`（共享网格），新图层的蒙版拿新 generation。
- `layer.merge_down`：上层蒙版启用时把它交给 `merge_onto`，合并时 `as = A·(n/255)·opacity`（与合成同一顺序，所以“下层不透明 + normal”时合并结果与合并前的 `composite.read` 逐字节相同，测试核对）；停用的蒙版被忽略；上层（连同蒙版）删除，下层自己的蒙版不变。

**`mask.apply`**（`apply_mask_to_alpha`）：只看有内容的图层瓦片；蒙版瓦片 `uniform == 255` → 不动（不 COW，`n == 255` 的像素逐位不变）；先扫一遍是否存在 `A ≠ 0 且 n ≠ 255` 的像素，没有就不 COW；然后 `A = quantize8(unorm8(A) · unorm8(n))`，颜色字节不变。像素 rect = 处理过的瓦片的 `bounds` 之并；然后删除蒙版。

**读出**：`mask.read` 是 `read_selection` 加一个“空瓦片写缺省值”的参数；`layer.thumbnail` 的 `channel: "mask"` 按与像素缩略图相同的整数区间做盒式平均（`(Σn + count/2) / count`），输出 `(n, n, n, 255)`。

### 6.14 移动选中的像素（§5.9，`pixels.move`）

- 区域 = 选区非零包围盒 ∪ 它平移 `d` 后的位置（裁到画布）。开始前拷一份图层的瓦片指针表 `src`（只是指针），所有读取都从 `src` 读，写入通过 `writable()` COW 到图层，所以读 `p − d` 时总能看到移动前的像素，与并行顺序无关。
- 按目标瓦片并行：把这块的 `k(p)`、`k(p − d)` 与源像素 `L(p − d)` 收集进线程局部缓冲（画布外 = 透明 / 0）。两份选区都没有存储瓦片 → 跳过；没有任何“`k(p−d) ≠ 0` 且源 alpha ≠ 0”或“`k(p) ≠ 0` 且（有 `fill` 或图层瓦片非空）”的像素 → 不 COW。
- 逐像素（32 位 float、无 FMA，WGSL 按同一顺序）：

```
k  = m(p) / 255;  ks = m(p - d) / 255（p - d 在画布外时为 0）
af = (A_L(p - d) / 255) * ks                                  浮动像素的 alpha
k == 0 且 af == 0                    → 像素不动（逐位不变）
洞（fill）：   ah = al + (fa - al) * k                          al = A_L(p) / 255，fa = fill[3] / 255
              ch = ah > 0 ? ((C_L(p) * al) * (1 - k) + (C_F * fa) * k) / ah : 0
洞（无 fill）：ah = al * (1 - k);  ch = C_L(p)（颜色字节原样保留）
af == 0                              → 写洞：A = quantize8(ah)；有 fill 时 C = quantize8(ch)，无 fill 时颜色字节不变
否则（§5 笔刷公式，S = af，C_b = C_L(p - d)）：
              a = af + ah * (1 - af)
              C = a > 0 ? ((C_L(p - d) * af) + (ch * ah) * (1 - af)) / a : 0
              写 quantize8(C)、quantize8(a)
```

  洞不量化，直接以 float 参与合成，只在最后量化一次。没有 `fill` 时洞就是 §5.6 带选区的 `pixels.clear`（`A·(1−k)`、颜色字节不变）。
- 之后选区用 `translate_selection` 平移 `d`（移出画布的部分丢掉），图层蒙版不动。像素 rect = 上面的区域（至少改了一块瓦片时），否则空 + warning。
- 16 位图层（M448）：`move_pixels` 多收一个低字节平面，`move_tile_deep` 把源的两张平面都收集进缓冲（低字节瓦片为空时用高字节瓦片，即 `lo = hi`），按上面同一个公式在 `v = (hi · 256 + lo) / 65535` 上算，`store16` 写回两张平面。硬选区的结果与源逐位相等，羽化边缘与 float64 参考的最大差是 0.504 LSB16（`deep_pixels_move_carries_both_bytes`）。整像素平移的带选区自由变换走同一条路径。

### 6.15 裁剪（§5.3.1，`canvas.crop`）

- 参数 `x, y, w, h` 都是整数（`as_int`：整数值的浮点也接受，`0.5` → `INVALID_ARGUMENT`）；`x`、`y` 在 ±2²⁰，`w`、`h` 在 `0..2²⁰`，缺字段 → `INVALID_ARGUMENT`。
- 先与画布求交：`x0 = max(x, 0)`、`y0 = max(y, 0)`、`x1 = min(x + w, W)`、`y1 = min(y + h, H)`；`x1 <= x0` 或 `y1 <= y0` → `INVALID_ARGUMENT`（含 `w = 0`）。新画布 `(x1 - x0) × (y1 - y0)`，偏移 `(-x0, -y0)`（§9 解读 81）。
- 交集等于整张画布 → 什么都不做 + warning（`crop covers the whole canvas`），与 `canvas.resize` 尺寸不变时一样。
- 像素：复用 §6.8 的 `resize_canvas(rasters, w, h, -x0, -y0, nullptr)`（不填充）；偏移是 256 的倍数时内部瓦片直接共享，否则逐行 `memcpy`，所以裁剪区内逐位相同。
- 蒙版：`shift_mask(grid, default, w, h, -x0, -y0)`（与 `canvas.resize` 相同），缺省值保留。
- 选区：`shift_mask(selection, 0, w, h, -x0, -y0)`；结果为空 → 没有选区（快照 `selection: null`）。`canvas.resize` / `image.resize` 仍然清除选区（不变）。
- 回执与 `canvas.resize` 相同（`install_rasters`）：`structure: true`、每层整画布 rect、有蒙版的层再加整画布 `channel: "mask"` rect；选区变化体现在快照里。undo / redo 走通用的状态快照，恢复尺寸、像素、蒙版与选区。

### 6.16 文字图层（§5.10）

- Worker 不排版、不栅格化文字：页面渲染好 RGBA8 直通 alpha 像素，和 `rect {x, y, w, h}` 一起发来。`text.create` / `text.update` 与 `image.place` 一样算“带二进制的 op”（`split_binaries` 的计数包含这三个），所以单个二进制 op 时请求二进制就是像素本身，多个时用 `u32 count | (u32 len | bytes) × count` 容器，`binary_index` 缺省 0。
- `text` 校验（`parse_text`）：必须是对象；`content`、`font` 字符串；`size`、`leading` 数字且在 `(0, 1e6]`；`color` 3 个 0..255 整数；`x`、`y` 数字且在 ±1e7；`align` ∈ `left/center/right`；`antialias` 布尔；缺字段或类型不对 → `INVALID_ARGUMENT`。通过后整个对象原样存进 `Layer::text`，快照节点 `kind: "text"` 并带 `text` 字段。
- `rect`：`x`、`y` 整数 ±2³⁰，`w`、`h` 整数 `0..65536`；二进制长度必须恰好 `w*h*4`，否则 `INVALID_ARGUMENT`。像素先裁到画布再 `write_pixels`（逐行拷贝，逐位不变）；完全落在画布外 → warning。
- `text.create`：新图层（`name` 缺省为 `content`，`index` 同 `layer.create`），回执 `created` + 它的 bounds。`text.update`：目标必须是文字图层（否则 `INVALID_ARGUMENT`），整层换成新像素，rect = 旧 bounds ∪ 新 bounds，`text_version + 1` 保证 `structure: true`。`layer.rasterize`：目标必须是文字图层，只清掉 `text`，像素与 generation 不变，`rects` 为空、`structure: true`。
- 拒绝的像素 op（`require_raster`，消息 `rasterize the type layer first`，前面带通用的 `operations[i] (op): ` 前缀）：`stroke.apply`、`fill.apply`、`gradient.apply`、`adjust.apply`（都只在 `channel` 为 `pixels` 时）、`fill.flood`、`pixels.clear`、`pixels.move`、`layer.transform`（包括整数平移矩阵），以及 `mask.apply`（会改 alpha，§9 解读 84）。`channel: "mask"` 的绘制、`mask.add/delete/enable`、不透明度 / 混合 / 可见性 / 重排 / 重命名、`selection.from_alpha`、魔棒采样都照常。
- 几何：`layer.translate` 把锚点 `x/y` 加上（钳制后的）`dx/dy`；`canvas.resize` / `canvas.crop` 给所有文字图层的锚点加上同一个像素偏移；整数锚点保持整数，浮点锚点加成浮点。`image.resize` 把所有文字图层变成 raster（像素照常重采样）。`layer.merge_down` 的结果层一律是 raster（上层是文字也好、下层是文字也好）。`layer.duplicate` 复制出的仍是文字图层。

### 6.17 资产（SPEC-07，protocol §3.1）

- `AssetStore`（`asset_store.cpp`）：每个资产是 `<data-dir>/assets/<pid>/<id>.part` 文件，`asset.begin` 时 `ftruncate` 到声明的大小；`asset.chunk` 用 `pwrite` 写到 `offset`，所以分块可以乱序、可以多个在途。每块都在 Worker 里算 SHA-256（硬件指令，16 MiB 约 8 ms），带 `sha256` 时比对，不符 → `INTERRUPTED`（可重试），块不落盘。
- 整文件哈希边收边算：块按顺序到达时直接 `update`；乱序到达的块先落盘，等前面补齐后用 `pread` 读回接着算（`advance_hash`），所以 commit 时通常不需要再读一遍文件。`chunks_sha256` 是各块摘要串起来的 SHA-256：页面用 `crypto.subtle.digest` 只算每块一次就能核对整份上传。
- 提交 = 检查块是否到齐 → 核对摘要 → `publish`：`fsync` 文件 → `rename(.part → .bin)` → `fsync` 所在目录（`durable.hpp` 的 `sync_file` / `sync_parent`），流式输出（`close_output`）与 `put()` 走同样三步，所以断电后不会留下名字已发布、内容或目录项却没落盘的资产。已提交的资产只读，打开 / 置入时 `mmap`（`MappedFile`，`MADV_SEQUENTIAL`），解码直接读映射，不再拷进堆。
- 租约：每次访问续 120 s；每个 `asset.*` 调用先 `sweep()` 删掉过期的。上限：单个 4 GiB、同时 16 个、合计 8 GiB、磁盘至少剩 256 MiB。Worker 退出时删掉自己的目录；启动时删掉已不存在的 pid 的目录（崩溃残留）。
- 导出：`document.export` 合成整张画布 → PNG（并行编码器）或 JPEG → `put()` 写成已提交的资产，页面再 `asset.read` 按 ≤ 16 MiB 一段取回。

### 6.17.1 按级别读取（`layer.read` / `mask.read` / `composite.read` 的 `level`）

`composite.read` 的 L 级：对每个可见图层先按下面的规则取 L 级像素（以及启用的蒙版的 L 级值），写进只覆盖该矩形的临时 `Raster` / `Mask`，再交给同一个 `composite_region`。这与 GPU 显示的做法相同（直接合成 L 级页），所以 CPU 显示与 GPU 显示看到的是同一幅图。测试 `service_composite_read_at_levels_matches_level_layers`：不透明单层时 L 级合成等于 `layer.read` L 级；带椭圆选区蒙版时，alpha 等于 `mask.read` L 级，颜色等于图层 L 级（1–4 级）。

页面只取当前显示级别需要的瓦片（ARCH §6.4）。L 级像素 = 0 级 2^L×2^L 块（只算画布内的像素，n 个）的盒式平均：颜色按预乘求和 `c = round(Σ(c·a) / Σa)`，`a = round(Σa / n)`，`Σa = 0` 时为 `(0,0,0,0)`；蒙版 `round(Σm / n)`。256 是 2^L 的倍数，所以一个块总在同一块瓦片里：`read_level_rgba` 按输出行并行，每个输出像素直接在瓦片里累加（空瓦片直接写 0），不逐像素查找；蒙版按 64 个输出行一段先读出 0 级条带再归约。与朴素实现逐字节一致（`service_level_reads_box_filter_premultiplied`，1000×700 随机 alpha，1–4 级）。GPU 的 `DOWNSAMPLE` 用同一公式（浮点，±1）。

带 `uniform_ok` 时（`src/worker/methods/read.cpp` 的 `read_tiles`）：先把结果矩形按该级的 256 网格切片，逐片问 `raster_uniform` / `mask_uniform`（只看瓦片，不读像素）；有均匀片时只读其余片，按片顺序紧排进二进制，均匀片只在 JSON 的 `uniform` 数组里给一个值。测试 `test_uniform_reads.cpp`：白底各级、混合瓦片、画布边缘的部分矩形、alpha 为 0 的填充色、16 位文档、蒙版与 alpha 通道、合成，每次都把展开结果与不带 `uniform_ok` 的回复逐字节比较。

### 6.18 内存归还（为什么不用 malloc 放大块）

实测（macOS 26.5.2，`tools/measure-open.py` + `footprint` / `vmmap` / `malloc_history -highWaterMark`）：

- 系统 malloc 释放的 256 KiB 瓦片与 ≥ 1 MiB 的大块**不归还**：`vmmap` 显示为 `MALLOC_SMALL (empty)` / `MALLOC_LARGE (empty)`，仍计入 phys_footprint。打开并导出一张 8192² PNG 再关掉文档，Worker 仍占 1105 MB。
- `malloc_zone_pressure_relief(NULL, 0)` 在这台机器上返回 0、什么也不做（单独的测试程序：释放 2048 块 256 KiB 后调用，footprint 不变；`malloc_zone_statistics` 甚至不统计缓存的大块）。
- 所以大块不经 malloc（与运行时 O8 同一结论）：`memory.hpp` 的 `page_alloc` / `page_free` 直接 `mmap` / `munmap`；`kPageBlockMin` = 256 KiB 起走页面。
  - 瓦片像素：`Tile::px` 是一块正好 256 KiB（16 页）的页面块，经 `cached_block_alloc` 分配，最多缓存 64 块（16 MiB）给笔刷的写时复制用，多余的立即 `munmap`。
  - `make_blob` ≥ 256 KiB 走页面；编码器的大缓冲（行滤波结果、每段 deflate 输出、最终 PNG/JPEG）是 `ByteBuffer`（`std::vector` + `PageAllocator`）；stb 的 `STBI_MALLOC/REALLOC/FREE` 走 `heap_malloc`（16 字节头记录大小，≥ 256 KiB 走页面）。
  - 曾经漏掉的一处：PNG 每段 deflate 缓冲约 0.97 MiB（31 行 × 32769 字节），起初阈值是 1 MiB，正好落在 malloc 里，256 段累计 262 MB 不归还；`malloc_history -callTree -highWaterMark` 指出 `DeflatePart` 后把阈值降到 256 KiB。
- `Service::handle` 仍在重请求（打开 / 导出 / 关闭等，或耗时 ≥ 50 ms）之后调 `release_free_heap()`（macOS `malloc_zone_pressure_relief`，glibc `malloc_trim`）；在 macOS 上它目前无效，Linux 上有效。
- 同一个时机，`Service::seal` 先调 `trim_scratch(0)`，把算子留在线程局部 `ScratchBuffer` 里的暂存全部释放，正在租用中的缓冲会跳过，所以和仍在跑的读请求不冲突。这些缓冲大多是行或列大小（都小于 1 MiB），下一次用到时重新分配只要几微秒，而触发这里的请求本身至少 50 ms。8192² 图层样式加 250 px 羽化之后，这部分共 16.5 MiB（`editor-bench --scratch --size 8192`）；按 1 MiB 门槛只释放 0 MiB，所以不设门槛。macOS 上 `release_free_heap()` 之后 footprint 不变（1391.7 MiB，小块留在 malloc 区里），Linux 上 `malloc_trim` 能把它还给系统。
- 测试里的副作用：`Tile` 像素块会被复用（不再是“新鲜的零页”），暴露了两个测试读回执里并不存在的 `warnings` 键（nlohmann 的 const `operator[]` 读不存在的键是未定义行为，原来 1/30 失败，复用后 12/30）。改为从 `edit.validate` 读 warning，40 次全过。

### 6.19 滤镜（§5.11，`filter.apply`）

- **条带**：区域按 128 行一条处理。每条读 `区域 ± r`（`r = ceil(3σ)`，与画布求交）的 RGBA8，转成预乘 float，水平一遍写进 `region.w × (rows + 2r)` 的中间缓冲，再垂直一遍得到 `rows` 行，之后反预乘、USM、选区混合，`write_pixels` 写回。峰值额外内存 ≈ 条带输入 + 两个 float 缓冲（8K 宽、r = 40 时约 30 MB），与图层大小无关。
- **从快照读**：条带之间上下各重叠 `r` 行，所以输入一律从 op 开始时的快照 `const Raster source = raster` 读（只复制瓦片指针；写入时 `writable` 发现 `use_count > 1` 就复制瓦片，撤销本来就共享这些瓦片，所以不多花内存）。最初的版本直接从 `raster` 读，前一条带写回之后，后一条带读到的上方 `r` 行已经是模糊过的结果。这个错误是 `e2e/filter-golden.sh` 发现的：GPU 预览与提交结果的最大差只出现在 y = 4096（第 32 条带的起点）。单元测试的图只有 70 行，不到一条带，所以没有覆盖到。现在参考测试用 300 行。
- **σ < 2**：精确核（`blur_weights`，`2·ceil(3σ) + 1` 个权重），逐像素乘加，按行并行。
- **σ ≥ 2**：三次盒式模糊（`box_plan`，W3C 公式）。水平：每行一次滑动和（`box_row`，O(1)/像素，与半径无关，边缘按索引钳位）。一行分三段：开头 `left` 个和末尾 `right + 1` 个像素的进出下标要钳位，中间一段两个下标都在行内，直接取，不做 `min` / `max`（PhotoCraft `docs/box-blur-performance.md` 的做法）；三段的加减顺序与原来逐像素相同，结果逐字节不变。图层样式的 `box_rows`（`effects.cpp`，越界的样本按 0 算）与对焦区域的 `box_rows`（`focus_area.cpp`）同样分段。垂直：`box_columns` 把列分成 256 像素宽的条，每条并行地逐行滑动（读写都是连续内存，cache 友好），三次盒式各一遍。
- **为什么这样**：最初的版本是逐像素精确核，8K 噪声图 r = 10 要 2093 ms、r = 40 要 16094 ms。`sample` 火焰图里 98% 都在两个卷积 lambda 里，耗时随 taps 线性增长；换成滑动和后与半径基本无关（下表）。
- **USM**：模糊照上面算，结果只拿颜色；`d = o - round(b·255)`，`|d| ≥ threshold` 时 `o + amount·d` 钳到 0..255 再四舍五入，alpha 不变。
- **选区**：区域先与选区非零包围盒求交；每像素 `k = sel / 255`，按 `mix_straight` 混合原像素与滤镜结果。`k == 0` 的像素原样复制，透明像素的颜色字节也保持不变。混合后 alpha 字节为 0 的像素存成 `(0, 0, 0, 0)`。盒式滑动和有 float 残差，会留下 1e-7 量级的 alpha，以前这里只判断 `a > 0`，于是存出“alpha 0、颜色非 0”的像素，与 GPU 不一致。
- **测量**（8192² 噪声图，10 线程，`edit.commit` 的 `workerMs`，2026-11-22，单次）：

  | 操作 | 精确核 | 滑动和 |
  |---|---|---|
  | 高斯 r = 2 | — | 341 ms |
  | 高斯 r = 10 | 2093 ms | 408 ms |
  | 高斯 r = 40 | 16094 ms | 762 ms |
  | USM r = 5 | 1084 ms | 377 ms |

  界面里在 8K 照片上实测：高斯 r = 40 提交 703 ms，USM r = 3 / 300% 326 ms。

#### 6.19.1 参数结构与两张表（里程碑 399）

`FilterParams`（`model/filter.hpp`，原在 `filter.hpp`，里程碑 407 移入 `model/`）只有两个成员：`kind` 和 `args`。`args` 的类型 `FilterArgs` 是一个 `std::variant`，每个备选是一种滤镜的参数结构，字段按含义命名（例如智能模糊的 `quality`、`mode`，镜头模糊的 `blades`、`invert`，波浪的 `wavelength`、`amplitude`、`wave_type`）；只有几种滤镜真正共用同一组含义时才共用一个结构，没有参数的种类是 `std::monostate`。改前所有滤镜共用一个 58 个字段的结构，字段按种类换含义（`distance` 在镜头光晕里是镜头编号，`smart_blur[1]` 是品质），`parse_filter` 与执行函数靠两边的隐含约定对上；现在两边都按种类查表，执行函数用 `params.as<T>()` 取自己的结构，类型对不上时 `std::get` 直接抛出，而不是读到别的滤镜留下的值。

```
filter.apply 的 args（JSON）
 └── parse_filter（filter_args.cpp）
      └── kKindParse：每个 FilterKind 一行 → parse_<名字>(p, args, {canvas, selection})
           └── FilterParams { kind, args: FilterArgs }
                └── apply_filter（filter.cpp）
                     └── kKindApply：每个 FilterKind 一行 → apply_<族>(raster, params, pool, selection)
                          └── params.as<T>()
```

共用结构的种类：

| 结构 | 种类 |
|---|---|
| `RadiusParams` | 高斯模糊、高反差保留、方框模糊、最小值、最大值 |
| `MedianParams` | 中间值、蒙尘与划痕 |
| `DistortParams` | 旋转扭曲、挤压、球面化、极坐标、波纹、波浪、锯齿波 |
| `CloudsParams` | 云彩、分层云彩 |
| `CrystallizeParams` | 晶格化、点状化 |
| `GalleryParams` | 滤镜库的 47 种（木刻到纹理化） |
| `std::monostate` | 模糊、进一步模糊、平均、锐化、进一步锐化、锐化边缘、去斑、查找边缘、曝光过度、扩散、彩块化、碎片、NTSC 颜色 |

其余 39 种各有自己的结构，名字是种类名加 `Params`（`SmartSharpenParams`、`LensBlurParams`、`CameraRawParams` …）；光照效果、树、画框和火焰原来就有的 `LightingParams`、`TreeParams`、`FrameParams`、`FlameParams` 成了备选，挤出也一样（`ExtrudeParams` 现在带着自己的 `seed`）。Filter Gallery 的 47 种滤镜共用 `GalleryParams`（前景色、背景色和 `settings`），`settings` 是 `GallerySettings`，每种滤镜一个备选结构（§6.19.2）。

解析：每个解析函数按改前的顺序读键，所以一组坏参数报的第一个错误（错误码与消息）与改前相同；扭曲一族的 `box`（选区包围盒与画布求交）和拼贴的边长（按画布短边换算）从 `ParseScope` 取画布和选区。没有参数的种类解析成 `std::monostate`。

执行：几种滤镜共用一个执行函数时，各自取自己的结构，例如 `apply_tilt_shift` 用 `std::get_if` 区分移轴、光圈、场景模糊三种结构，`apply_surface_blur` 对表面模糊用 `SmartBlurParams` 的缺省值补齐智能模糊才有的字段，扩散与查找边缘分别用 `WindParams{}`、`EmbossParams{}`。内部调用（智能锐化与减少杂色里的模糊、阴影 / 高光的亮度模糊、HDR 色调后的 Camera Raw 一遍、锐化边缘的 USM）直接构造 `FilterParams(kind, T{...})`。结构的缺省值与改前 `FilterParams` 对应字段的缺省值相同，缺省构造的 `FilterParams` 仍是半径 1 的高斯模糊。

不变的部分：`filter.apply` 的键表 `filter_arg_keys()`（§1.3）、错误消息、智能滤镜存的 `SmartFilter::args`（仍是 JSON，每次渲染重新 `parse_filter`）都没变；页面的预览不读 Worker 的参数结构，Worker 也不把 `FilterParams` 写回 JSON，所以线上格式没有变化。`sizeof(FilterParams)` 从 1216 字节降到 128 字节。

#### 6.19.2 Filter Gallery 的参数结构（里程碑 425）

改前 `GalleryParams` 是唯一按下标取值的结构：每种滤镜三个滑块 `sliders[0..2]`，含义由 `parse_gallery` 里这一种的那一行决定，`filter_art.cpp` 里 125 处 `sliders[i]` 散在共用阶段里（`gallery_paper_tone`、`gallery_sketch`、`gallery_crayon`、`gallery_texture` …），同一个下标在不同滤镜里是不同的设置，例如 `sliders[2]` 在纹理化里是纹理种类、在粗糙蜡笔里是凸现、在绘图笔里是描边方向。

现在 `model/filter_gallery.hpp` 给每种滤镜一个结构（命名空间 `gallery`，名字同 `FilterKind`：`gallery::Charcoal`、`gallery::RoughPastels`、`gallery::Texturizer` …），字段名就是 `filter.apply` 的键，缺省值写在字段初始化里，`kKind` 是它所属的种类，`each(f)` 按键序把每个字段连同键名和范围交给 `f`。键表、范围和缺省值因此只有这一处。`GallerySettings` 是这 47 个结构的 `std::variant`，`GalleryParams` 由它和前景色、背景色组成。

| 环节 | 做法 |
|---|---|
| 解析 | `parse_gallery` 用 `gallery_defaults(kind)` 按 `kKind` 选出备选，再用 `each` 读键：有键就按范围校验，没有就留缺省值。改前没有用处的第三个滑块（键名 `unused`，范围 0..0）没有字段，这个键现在像别的未知键一样被忽略 |
| 执行 | `apply_gallery` 对 `settings` 做一次 `std::visit`，进入 `run_gallery<S>`；每种滤镜有一个 `gallery_plan(const S &)`（柔化半径、是否表面模糊、要不要边缘、边缘加宽次数、色阶）和一个 `gallery_pixel(const Gallery &, const S &, …)`。逐像素不再经过 `switch` |
| 共用阶段 | 只接收具名的数，不再读滑块：`displaced`（玻璃 / 海洋波纹的取样）、`toned` / `inked`（前景到背景的混合）、`diagonals`（深色线条 / 阴影线）、`voronoi`（染色玻璃 / 龟裂缝）、`streak_mean`、`stroke`（成角 / 喷色描边）、`highlight_glow`（胶片颗粒 / 涂抹棒）、`weave_relief` / `textured`（底纹效果 / 纹理化） |

每个表达式按原来的类型和运算顺序改写（编译选项 `-ffp-contract=off`，所以重排成函数不改变舍入）；`tools/gallery-sweep.ts` 在 47 种滤镜 × 5 组设置上比对输出，改前在 main 上记录的 `native/bench/gallery_sweep.json` 235 项全部相同。测试与 `editor-bench` 直接构造结构，例如 `GalleryParams{gallery::Crosshatch{50.0, 20.0, 3.0}}`。

### 6.20 PSD（protocol §3.2）

- **读**：`Reader` 是带边界检查的大端读取器，越界抛 `PsdError`（`read_psd` 内部捕获后转成错误消息，不会越过 Worker 的帧循环）。图层记录先全部解析，记下每个通道的偏移，再按（图层 × 通道）并行解码（`decode_channel`：raw / PackBits 逐行 / zlib 整块 / zlib + 逐行差分，16 位四舍五入到 8 位），最后按画布裁剪组装成 RGBA。这是 `PsdPixels::Buffers` 的做法；打开文件用的 `PsdPixels::Streamed` 按条带解码、直接写瓦片，见 §6.82。PSB 的节长度和部分块长度是 8 字节（`wide_block` 列出这些键），RLE 行长度是 4 字节。
- **名字**：优先 `luni`（UTF-16BE）；没有时 Pascal 名按 MacRoman 解码。psd-tools 写的文件只有 Pascal 名，最初按 UTF-8 读，“é” 变成了 “�”。写出时 Pascal 名按 MacRoman 编码（无法表示的字符写 `?`），另写 `luni` 保存完整名字。
- **分组**：记录顺序是从下往上：分隔记录（`lsct` 3，名字 `</Layer group>`）在组内容的下面，文件夹记录（`lsct` 1/2）在上面。读入时遇到分隔记录就先分配组 id 压栈，其间的图层 `parent` 取栈顶，遇到文件夹记录出栈、建组节点（名字、可见性、不透明度、`pass` → pass-through，其他键 → 对应混合模式）。写出时在每个组的 `subtree_start` 前写分隔记录（同一位置开始的嵌套组写多条），组节点写成文件夹记录。（M10 时组被拍平：隐藏传给子图层、不透明度乘进子图层、混合模式丢弃；M13 起保留为真正的组。）
- **合成图**：Photoshop 存的是按白底合成后的颜色（`c·a + 255·(1 − a)`），psd-tools 和 Preview 读取时再除掉白底。最初写的是未合成的颜色，psd-tools 读出来暗了（128 → 34 @ α147）。现在写出时合成白底，读入（无图层的文件、第 4 通道是透明度时）时除掉。
- **写**：`write_psd` 不在内存里保存整个文件：每组通道（图层的 4 个通道 / 蒙版 / 合成图）先扫一遍算出每行的 RLE 长度（`measure`，只存长度），这样就能先写出各节的长度，再按通道顺序逐行压缩、输出到资产文件（`assets_.append`，边写边算 SHA-256）。合成图共做 5 次（量 1 次 + 输出 4 次，因为 PSD 要求按通道存放）。
- **测量**（Apple M4，10 线程，8192² 照片 + 一个带蒙版的笔迹图层，噪声内容 RLE 压不下去）：导出 1355 ms，文件 399 MB；打开同一文件 660 ms；页面下载 707 ms。
- **对照检查**（`tools/psd-check.py`，用 psd-tools 1.11 独立解码）：系统自带的 23 个 Photoshop 文件逐图层像素全部相同，可见性（含隐藏的组）与名字一致；Worker 导出的 PSD 由 psd-tools 读回，名字、可见性、不透明度、混合模式、图层像素都一致，合成图（白底合成后）差 ≤ 1；psd-tools 生成的 raw / RLE / ZIP / ZIP 预测文件也都通过。与文件里 Photoshop 自己的合成图相比，22 个不同文件中有 20 个差 ≤ 3；其余两个是报告里列出的损失（矢量蒙版和剪贴组、图层效果）。
- **合成图对照（oracle）**：`tools/psd-oracle.py <editor-worker>` 对语料里的每个文件比较 Worker 的合成（`composite.read` 0 级）与文件自己存的合并图（psd-tools 的 `topil()` 读图像数据节，不用 psd-tools 的渲染器；`has_preview()` 为假、即没有真合并图的文件不计）。两边都按白底合成后比较（psd-tools 读时除掉了白底，见上），合并图有透明度时再比 alpha；逐像素取各通道的最大差，报告每个文件差 ≤ 1、≤ 3 的像素比例和最大差。“通过”= 每个像素差 ≤ 3。语料是 psd-tools 的测试集（`tests/psd_files`，提交 `96eb134c`，309 个文件，MIT），由 `tools/psd-corpus.sha256` 钉住：任何文件缺失或哈希不符，工具直接失败；默认位置 `~/.cache/dopame/psd-tools-96eb134`（`--corpus` 或环境变量 `PSD_CORPUS` 可改）。里程碑 447 之前这里有按总数设的地板（能打开的文件数和通过数），一个文件的进步可以抵消另一个文件的退步。现在 `bun run check` 的最后一步换成逐文件的交付检查 `tools/psd-delivery.py`（§6.104），`psd-oracle.py` 只在排查时单独跑，不再有地板。语料或带 psd-tools 的 Python（`PSD_PYTHON`，缺省 `~/.cache/dopame/psd-venv/bin/python`）不在时那一步失败并打印原因；`bun run check --no-corpus` 把它和 `test_psd_stream.cpp` 的语料测试记为跳过，结论是“不是完整通过”（里程碑 441 之前打印原因后跳过，仍报告全部通过）。
- **基线**（2026-11-25，`4659d50`）：309 个文件里 22 个没有可用的合并图（含 psd-tools 自己读不了的 3 个）；打开 247 个（打不开的 40 个：32 位 17、CMYK 15、Lab 5、多通道 1、双色调 1、图层矩形无效 1）；247 个里 87 个通过，105 个至少 99% 的像素差 ≤ 3。差异主要在混合模式、调整图层、剪贴组、16 位合成、knockout 和矢量蒙版运算。

### 6.21 Journal 恢复（protocol §7，SPEC-10）

- **写入顺序**：`persist`（`persistence.cpp`）找出这一步引用、而本文档的 pack 里还没有的瓦片（图层瓦片、选区和蒙版瓦片），一次追加并 `fsync`；然后 `journal_.append` 写记录并 `fsync`；最后回执。崩溃只会落在三个位置：pack 写到一半（对应的记录不存在）、pack 已落盘但记录没写（多出孤立的 blob）、记录写到一半（没有换行，或 JSON 解析失败）。三种情况重放结果都是完整的旧版本。
- **记录**：在原有的瓦片摘要之外，新增 `nodes`（这一步之后的图层列表：`nodes_json`，含组节点与 `parent_id`），安装记录（create / open）新增 `masks`（PSD 打开时带的蒙版）。
- **恢复**（recovery.cpp）：`replay` 逐行解析，维护每个图层、蒙版、选区的“位置 → sha”表，遇到第一条不完整的记录就停。`index_pack` 顺序扫描 pack，并行校验每个 blob 的 SHA-256，遇到第一个坏的就停。重建时瓦片从 pack 里复制，图层瓦片经 `update_tile_bounds` 去掉空瓦片，蒙版瓦片经 `finish_mask_tile` 按缺省值处理。缺瓦片时报错，不改动文件；成功则把两个文件截到有效长度，再改名为新的文档 id。
- **id**：`Kernel` 构造时 `reserve_journal_ids` 让 `next_document_id_` 从现有最大的 journal id 往后数，重启后的 Worker 不会覆盖崩溃前的文件。
- **测试**（`test_recovery.cpp`）：
  - 同一个数据目录换一套 Journal / Kernel / Service（等于重启）后，`journal.list` 列出文档；恢复后快照、图层像素、蒙版字节、选区字节与合成都与崩溃前相同。覆盖的操作：新建图层、半透明填充、选区蒙版、混合与不透明度、删除图层、文字图层、裁剪、选区、撤销。在恢复后的文档上继续提交、再“重启”一次、再恢复，结果仍然一致；关闭后 journal 消失。
  - 把 journal 截在最后两条记录内的每个 7 字节偏移上（14 种截断），恢复出的 revision 都是最后一条完整记录的 revision，合成与当时逐字节相同。
  - pack 被截断、缺瓦片时返回 `INTERRUPTED`，wal 不变，仍可在 `journal.list` 里看到。
- **代价**：8192² 打开多写 256 MiB 的 pack 并 `fsync`：smooth 356 → 411 ms，noisy 604 → 647 ms，JPEG 427 → 474 ms（新旧二进制交替各两次）。一笔笔刷提交的 Worker 时间约 1.0 → 1.5 ms。

### 6.22 图层组（protocol §3、§4、§6）

- **存储**：不引入树结构，仍是 `vector<Layer>`（自底向上）。组节点紧挨在它的内容上面，内容连续，每个节点记 `parent`。这样 undo/redo、journal、COW 拷贝、`same_meta` 差分都不需要新代码：组、`parent`、`pass_through` 只是多出的元数据（`same_meta` 比较它们，变化 = `structure: true`）。`subtree_start(i)` 从组节点往下找到第一个不在组内的位置；子树操作（删除、复制、移动、平移）都是对 `[subtree_start(i), i]` 这一段。
- **不变式**：`check_tree` 检查 parent 存在且是组、没有环、每个组的内容连续且紧挨在组下面。每个事务应用完 op 之后检查一次，违反就是 Worker 的 bug：返回 `INTERNAL_ERROR`，`work` 丢弃，文档不变。
- **插入规则**：新图层（`layer.create`、`image.place`、`text.create`、`layer.reorder` 落点）的 `parent` = 插入点下面那个节点的 `parent`（`parent_for_insert`）。插入点在组的顶层子节点上面 → 进组；在组节点上面 → 与组同级。这与 Photoshop 在选中组内图层时新建图层的行为一致。
- **合成程序**：`composite_program(state)` 从下往上输出：在每个组的 `subtree_start` 处输出 Begin（嵌套组按外层先），图层输出 Layer，组节点处输出 End。不可见（自身或任一祖先隐藏或不透明度为 0）的组整段不输出。`composite_span_out` 给每块瓦片维护一个线程局部的背景栈：Begin 把当前累加器压栈；隔离组把累加器清成透明，pass-through 组保留（子图层直接与下面的图层混合）；End 调用 `end_group` 合回去（公式见 protocol §6）。`composite.read`、导出、`fill.flood` / `selection.wand` 的 `sample: "composite"` 和缩略级别都走这一条路径。
- **页面一致性**：页面的 `displayProgram`（`model/layerTree.ts`）按同一规则生成程序，WGSL 合成用 8 层的 `vec4` 栈执行。`?perf` 下 Ctrl+Alt+G 把显示后端的整张合成与 `composite.read` 逐块比较（`[golden]` 日志）。
- **拒绝**：读写像素的 op 对组返回 `INVALID_ARGUMENT`（`require_raster` / `source_layer`），`mask.add` 对组返回 `UNSUPPORTED`，`layer.merge_down` 遇到组或不同父级的相邻图层返回 `UNSUPPORTED`。
- **测试**（`test_groups.cpp`）：
  - 合成：按协议公式写的逐像素参考实现（只复用 `blend.hpp` 的单像素混合，不经过 `raster_ops.cpp` 的瓦片合成和组程序）对比 pass-through / 隔离 / 隐藏 / 组不透明度 / 嵌套组，差 ≤ 1。
  - op：move（含移进自身被拒）、translate 组、duplicate 组（新 id，子节点的 parent 指向新组）、delete 组、ungroup 再 undo、pass-through 只允许组、插入点规则、空组、组的 bounds。
  - PSD：两层嵌套组（内层 screen）导出再打开，结构、名字、混合模式、合成逐字节相同。

### 6.23 调整图层（protocol §3、§6）

- **存储**：`Layer::adjust`（`optional<AdjustParams>`）和 `adjust_version`。像素网格是空的；新建时带一个 reveal-all 蒙版（与 Photoshop 一样）。`same_meta` 比较有无和 `adjust_version`（每次 `adjustment.update` 加 1），所以改设置、撤销都是 `structure: true`，页面据此重建显示程序。快照与 journal 的 `nodes` 带 `adjustment`（`adjust_json`），恢复时用 `parse_adjust` 读回。
- **合成**：`composite_program` 给调整图层输出 `CompositeOp::Adjust`（带 `AdjustParams*`、不透明度、模式、蒙版）。`active_layers` 为每个这样的条目建一个 `AdjustMap`；`adjust_span` 对每块瓦片里 alpha > 0 的像素：累加器颜色量化到 8 位 → `AdjustMap::apply` → 以 `k = opacity × 蒙版` 按混合模式合回，目标 alpha 当作 1，所以 alpha 不变。蒙版瓦片均匀为 0 时整块跳过，均匀为 255 时不逐行读蒙版。缩略级别（`composite.read` 的 `level`）把降采样后的蒙版也接到 Adjust 条目上。
- **为什么先量化**：`adjust.apply` 的映射定义在 8 位输入上（曲线、阈值、色调分离本来就是整数运算），先量化再映射，worker 与 WGSL 的输入一致，单个调整的差 ≤ 1。叠加时后面的调整把前面的 ±1 乘以自己的斜率：在色相饱和度上面叠一条陡的曲线（暗部斜率约 2.2），实测 960,000 像素中最大差 3（2,335 个大于 1），单独每一层都 ≤ 1。
- **拒绝**：`require_raster` / `source_layer` 拒绝调整图层（所以 `mask.apply`、`layer.transform`、画像素的 op 都不行），蒙版通道上的 op 照常；`layer.merge_down` 遇到调整图层返回 `UNSUPPORTED`；PSD 导出不写调整图层，报告列为 lost。
- **测试**（`test_adjust_layers.cpp`、`test_recovery.cpp`）：按协议公式直接用 `adjust_target` 逐像素算的参考（不经过 `AdjustMap` 和 `raster_ops.cpp`）对比：色阶（normal、蒙版遮住左半 + 60% + 正片叠底）、其余六种（含曲线表）、隐藏、隔离组里无效 / 穿透组里有效、缩略级别，差 ≤ 1；op：默认名字、蒙版、update 与撤销、换种类 / 对普通图层 update 被拒、参数越界、画像素 / `mask.apply` / 合并 / 载入选区被拒、复制、曲线控制点、PSD 报告；恢复：组里带蒙版的色相饱和度图层改过设置后“重启”，快照、蒙版、合成逐字节相同。

### 6.24 图层样式（protocol §5.12、§6）

- **派生栅格**：`render_effects` 在图层范围外扩一个边距（阴影 `size + distance`、描边 `size`）的区域上，把 alpha × 蒙版放进一个浮点平面，然后：描边用两次精确欧氏距离变换（Felzenszwalb：按列、按行各一遍一维下包络，行列分别并行）得到到形状内 / 外的距离，按 §5.12 的覆盖率写成描边栅格；阴影的投射形状 = 图层 + 描边，按 spread 硬扩张、模糊（σ = size/3，每个方向三次盒式模糊近似高斯：滑动和，每像素常数代价；竖直方向一次处理 64 列，按行连续读），平移后乘 `1 − 投射形状`（Photoshop 默认的“图层挖空投影”）；颜色叠加按瓦片克隆并重新着色。结果是普通的 `Raster`，合成、缩略级别、`layer.read` 都直接复用。
- **缓存**：`LayerEffects::Source` 记着生成时的瓦片指针（`TilePtr`，持有引用，避免被释放的地址被复用造成误判）、蒙版网格指针与缺省值、`style_version` 和画布尺寸。`refresh_effects` 在每个事务的 op 之后、恢复之后运行：来源相同就保留共享的结果，所以撤销 / 重做、和这层无关的编辑都不重算；合并向下前也刷新一次，保证烘焙用的是本次 op 时的像素。来源不同时调 `update_effects(旧结果, …)`：按变化的瓦片开窗口只重算受影响的瓦片、只改了某个效果的参数时只重建那个效果，结果与整块 `render_effects` 逐字节相同（§6.29.1）。
- **合成程序**：样式图层输出三条 Layer 条目：阴影（`opacity × 阴影不透明度`、阴影模式、无蒙版）、像素（有颜色叠加时用填充栅格，`opacity × fill`、蒙版）、描边。回执里派生栅格的变化以 `channel: shadow / stroke / fill …` 的矩形给出：新旧栅格都有这个通道时，是瓦片指针不同的那些瓦片（新旧两块）内容范围的并，所以增量重算只报告重算窗口里真的变了的瓦片，页面只重读这些页；整块重算时每块瓦片都是新的，结果就是新旧范围的并集；只有一边有这个通道时是那一边的范围。
- **页面**：阴影和描边作为伪图层 `<id>::shadow` / `<id>::stroke` 显示，按 `layer.read` 的 `channel` 读页；颜色叠加在 WGSL 里对图层像素做（不用填充栅格，可以保留实时笔迹预览和蒙版）。
- **对话框预览**：`edit.commit` 的 `amend`：同标签、同来源的上一步被替换（`before` 用最初那一步的，像素 / 蒙版矩形取并集），所以 Layer Style 对话框拖动时的多次提交只留一步，Cancel 撤销这一步即可。
- **PSD**：Fill 不再并进 opacity，读写 `iOpa`；样式读写 `lfx2`（`style_from_psd` / `style_to_psd`，`psd_layers.cpp`）。里程碑 375 起还读写等高线（投影、内阴影、发光的 `TrnS`，光泽的 `MpgS`，斜面的 `TrnS` + `antialiasGloss` 为光泽等高线、`useShape` + `MpgS` + `AntA` 为等高线子面板；`ShpC` 对象，`Nm  ` 名字，`Crv ` 是 `CrPt` 的 `Hrzn` / `Vrtc`，`Cnty: false` 为角点）、`AntA`、`Nose`、描边的 `PntT`（`GrFl` 时连同渐变的 `Grad` / `Type` / `Angl` / `Scl ` / `Rvrs`）和渐变类型 `Lnr ` `Rdl ` `Angl` `Rflc` `Dmnd`。`*Multi` 列表里同类的第二个及以后的效果仍只取第一个（报告）。
- **测试**（`test_styles.cpp`，里程碑 375 加的在本条末尾）：距离变换与暴力解逐点相同；外 / 内 / 居中描边的像素位置；硬投影的位置、软投影随距离单调变淡、描边也投影、挖空；50% 颜色叠加；Fill 0 只隐藏像素；改像素后效果跟随、撤销恢复；蒙版改变描边形状；缩略级别；`layer.read` 的 channel 与回执矩形；合并向下烘焙后合成差 ≤ 1；amend 三次只多一步、撤销回到原样；参数越界 / 组 / 调整图层的拒绝；PSD 往返 Fill 与 opacity。恢复测试里加了带样式和 Fill 的图层，合成逐字节相同。里程碑 375：`styles_contour_curves_and_noise`（Cone 角点直线、Ring 过控制点且在升段单调、两种查表、Linear 为恒等、杂色在 [0, 1) 均值与中位 0.5 ± 0.01、确定、不同效果不同）；`styles_contour_and_noise_follow_the_cpu_reference`（320×260 椭圆，外发光 / 内发光的 alpha 与“Linear 结果过同一张表”逐像素差 ≤ 2——先量化再查表的误差，Cone 斜率 2；两种消除锯齿；杂色两次渲染逐字节相同，0 < a ≤ 160 的像素全部落在 [0.4a, 1.6a]、过半改变、均值比 1 ± 0.03）；`styles_five_gradient_styles`（五种样式在中心、边、角上的解析值，含 45° 菱形与反向）；`styles_stroke_gradient_and_gradient_styles_through_ops`（红→蓝线性渐变描边左红右蓝、反射样式上下都是终点色、`fill_type: "pattern"`、x 不递增的等高线、noise 1.5 被拒、菱形叠加中心暗角落亮）；`test_recovery.cpp` 的 `pattern_stroke_reads_its_own_pattern_and_survives_recovery`（2 × 1 红蓝条纹描边逐像素、缺像素时拒绝、描边图案 + 图案叠加用容器一次带两张图、恢复后两个通道逐字节相同）；`styles_contours_noise_and_gradients_round_trip_through_psd`（全部新字段经 PSD 导出再打开逐字段相同、合成差 ≤ 1；把光泽等高线写成 Linear、把一个点的输出加 1 这两个变异都被抓到）。`styles_incremental_effects_match_a_full_render` 的随机编辑加了等高线 / 杂色 / 渐变描边 / 五种渐变样式两类改动，仍是 0 个不同。
- **模糊的剖析**（4K 文档、2545×1454 的矩形图层，Layer Style 里拖投影大小；`sample` 采 worker 生成火焰图）：最初用直接卷积（`blur_weights`，抽头数 = ⌈3σ⌉，竖直方向按列跨步读），火焰图里 worker 的活跃时间几乎全在 `blur_plane` 两遍（水平 10%、竖直 13% 的总采样，其余是空闲线程），每次提交 worker 446–656 ms，十步拖动只落下 4 次提交。换成三次盒式模糊后每次提交 worker 11–33 ms（中位约 20 ms）、端到端 24–47 ms，同样的拖动落下 14 次；剩下的时间分散在模糊、缩略图和拷贝上。精度：σ = 2 / 7 / 25 时与 erf 理论曲线最大差 ≤ 3 %（`styles_shadow_blur_approximates_a_gaussian`）；整张 4K 合成 GPU 与 `composite.read` 差 1。运行时进程同期的火焰图基本是等待，没有 OS 层瓶颈。
- **代价**：派生栅格按区域分配浮点平面，覆盖整张 8K 画布的图层加描边时峰值约为 3 个画布大小的 float 平面（按 8192² × 4 B × 3 算约 0.8 GB，未实测），没有分块计算（未做）。

### 6.25 形状图层（protocol §5.13）

- **存储**：`Layer::shape`（`optional<ShapeSpec>`）和 `shape_version`；像素仍在 `raster` 里，由几何渲染。`same_meta` 比较有无与版本，几何每次变化（更新、平移、画布偏移、图像大小、变换）都加版本，所以页面的属性面板拿到新的 X / Y / W / H。
- **跟随几何的地方**：`translate_layer`（整数平移像素，几何同步加 dx / dy）、`shift_anchors`（画布大小 / 裁剪，和文字锚点一起）、`image.resize`（先按原来的方法重采样，再对形状图层按比例缩放几何、`set_shape` 重画，所以边缘保持锐利）、`layer.transform`（`transform_shape`：轴对齐矩阵改几何；旋转 / 斜切或带蒙版时落到 `require_raster` 的“rasterize the shape layer first”）。`layer.merge_down` 合到形状图层上时它变成 raster；`layer.rasterize` 对形状图层去掉几何。
- **测试**（`test_shapes.cpp`，恢复见 `test_recovery.cpp`）：矩形的 bounds 与像素、椭圆的实心中心和抗锯齿边、圆角被切掉的角；更新（结构变化、可撤销）；平移后几何与像素；×2 轴对齐变换后边界像素；旋转被拒并给出提示；像素操作被拒、栅格化后可以；图像大小 ×2 后几何与半径加倍、边缘仍是硬边；参数错误、对非形状图层 update 被拒；PSD 报告。

### 6.26 图层锁定（protocol §5.14）

- **存储**：`Layer::locks`（`kLockTransparent | kLockPixels | kLockPosition | kLockAll` 四位，`document.hpp`）。`same_meta` 比较它，所以 `layer.locks.set` 是一次元数据变化、可撤销；`layer_json` 总写 `locks` 对象；恢复从节点读回；PSD 读写 `lspf`（`psd_document.cpp` 的 `locks_from_protect` / `protect_from_locks`）。
- **检查**（`op_context.cpp`）：`layer_locked(c, idx, bit)` 看自己和所有上层组（`kLockAll` 覆盖其余三位）。`require_paintable` = `require_raster` + 像素锁；`require_movable` 查目标及组内每一层的位置锁；`require_unlocked` 查全部锁定。各 op 在改任何东西之前调用，失败抛 `INVALID_ARGUMENT`，事务整体回滚。
- **锁定透明像素**（`AlphaLock`）：`Paint` 模式在 op 之前把含半透明像素的瓦片复制一份、alpha 全设 255（全不透明的瓦片和空瓶块不动），让画笔 / 填充 / 渐变按“不透明”画；`finish()` 逐块对比 op 前的瓦片指针：没变的跳过，原来空的恢复为空，其余逐像素恢复 alpha 字节，原 alpha 为 0 的像素恢复全部 4 个字节。`Restore` 模式（滤镜）不预处理，只做 `finish()`。代价只落在被锁的图层上：多一次瓦片克隆和一次逐像素扫描，都按瓦片并行。

### 6.27 Alpha 通道与快速蒙版（protocol §5.15）

- **存储**：`DocState::channels`（`AlphaChannel{id, name, LayerMask mask}`，和图层蒙版同样的瓦片 + 缺省值），`last_selection`（Deselect 去掉的选区，给 Reselect）。快速蒙版就是 id 为 `"Q"` 的通道，存在期间文档处于快速蒙版模式。
- **变化追踪**：通道的改动区域借用 `mask_rects`，键为 `"#" + id`（`channel_key`，不会和图层 id 冲突），所以撤销 / 重做不用新增字段；`diff_states` 据此给出 `channel_rects` 和 `channels`，`assign_generations` 给变化的通道新代次。
- **算子**：`channel_ops.cpp`。通道转选区用 `channel_grid`（没存的瓦片按缺省值补成整块，255 用共享的 `full_mask_tile`）再走 `apply_coverage`；绘画走图层蒙版的同一组函数（`apply_stroke_mask`、`apply_gradient_mask`、`apply_mask_lut`），入口在 `alpha_target`。
- **日志与恢复**：`mask_records` / `persist` 把通道当作键为 `#id` 的蒙版写瓦片；记录在通道表变化时带 `channels`（id、名字、缺省值、代次）；恢复时按最后的通道表重建。

### 6.28 日志检查点与压缩（SPEC-10 MUST 2）

- **问题**（`editor-bench --loop journal-growth-off --size 2048 --iterations 1000`，每次一笔 60 个印点的随机笔画）：瓦片包只增不减，1,000 步后 822 MiB（活着的瓦片不到 32 MiB），WAL 3.4 MiB / 1,002 条，恢复要 1,353 ms。撤销历史本来就不恢复，所以包里只需要当前状态的瓦片。
- **检查点**（`Persistence::checkpoint`）：一条 `kind: "checkpoint"` 记录，和文档的第一条记录同样形状（`snapshot` + 全部 `tiles` / `masks`（含通道）/ `selection`），加 `schema_version`、`revision` 和 `manifest`（瓦片数、字节数、按顺序拼接的瓦片摘要的 SHA-256）。回放遇到带 `snapshot` 的记录本来就会重置，所以恢复代码不用改。
- **压缩**（M443 之前是 `Journal::compact`，在提交的路径上同步完成；里程碑 446 起换成段链与后台安装，见 §6.103，本条记的是改之前的做法）：新 WAL（只有检查点一行）和新瓦片包（只有活着的瓦片）先写到 `.tmp` 并落盘，然后**先换 WAL、再换包**，每次 rename 后落盘目录。这里的“落盘”是 `Durability::Device`：macOS 上 `fcntl(F_FULLFSYNC)`（`fsync` 只把数据交给磁盘，磁盘自己的写缓存断电会丢），失败（如文件系统不支持）就退回 `fsync`；其他系统就是 `fsync`。中途崩溃时是“新 WAL + 旧包”：旧包包含新检查点引用的全部瓦片，仍能完整恢复（`recovery_checkpoint_crash_between_renames_keeps_a_complete_journal`）。压缩后 `Document::packed` 换成活着的瓦片；之后撤销回到更早的状态时，变化的瓦片照常补写进包。
- **触发**（`maybe_checkpoint`，每次提交 / 撤销 / 重做之后）：包 ≥ 64 MiB 且 > 3 × 活着的瓦片字节；只在包又长了 64 MiB 之后才重新统计活着的瓦片。失败只记日志，不影响这一步（这一步已经写进 WAL）。测试可用 `Persistence::set_compaction` 调低阈值。
- **结果**（同一基准，`--loop journal-growth`）：1,000 步后包 66 MiB（峰值约 80 MiB），WAL 0.23 MiB / 64 条，恢复 11 ms。
- **每次提交要不要也用 `F_FULLFSYNC`**（`Journal::set_commit_sync`，`editor-bench --loop commit --seconds 10 --commit-sync os|device`，4096² 文档，每轮 = 一笔提交 + 撤销 = 3 次落盘写：WAL 两行 + 瓦片包一次，两种模式交替各跑两次）：`os`（`fsync`）1070 / 1027 轮，每轮 9.3–9.7 ms；`device`（`F_FULLFSYNC`）549 / 454 轮，每轮 18.2–22.0 ms，即每次落盘多约 3–4 ms、每笔提交多约 7 ms，提交延迟翻倍。WAL 防的是 Worker 或页面崩溃，这时 `fsync` 交给内核的数据不会丢；`F_FULLFSYNC` 只多防断电 / 内核崩溃。所以每次提交仍默认 `Durability::Os`，只有检查点与压缩（低频，且会替换整份日志）用 `Device`。
- **里程碑 443 重测**（`editor-bench --commit-latency`，每个提交单独计时，见 §6.101）：内置 SSD 上画笔提交的中位数 4.7 → 26.1 ms，P95 9.1 → 32.2 ms；64 MiB 粘贴的 P95 120.8 → 277.8 ms。结论不变，每次提交仍用 `Os`。
- **里程碑 446**：压缩移出提交的路径，只重写活字节不到一半的包，并在文档空闲 1 s 后补一次 `F_FULLFSYNC`（§6.103）。触发条件不变。

### 6.29 图层样式渲染的性能（`editor-bench --styles`）

样式效果（§6.24）原来在图层像素、蒙版或样式改变后整块重算（现在按损坏区域增量重算，见 §6.29.1；下表测的是整块重算）。M31–M32 加了内发光、渐变叠加、斜面浮雕后，用 `editor-bench --styles`（4096² 画布上 3277² 的圆角矩形，10 线程，每项 5 次中位数）测每个效果单独和全部一起的重算时间，再用 `tools/flame-native.sh`（`sample` + inferno）对 `--loop style-all` 取火焰图找热点：

| 效果（4096²） | 改前 | 改后 |
|---|---|---|
| 投影 20 | 33.6 ms | 25.2 ms |
| 描边 6 | 64.5 ms | 35.1 ms |
| 外发光 20 / 内阴影 20 / 内发光 20 | 30.6 / 36.3 / 34.1 ms | 26.8 / 27.0 / 27.9 ms |
| 斜面浮雕 20 | 126.2 ms | 59.3 ms |
| 渐变叠加 | 31.5 ms | 15.3 ms |
| 全部一起 | 342.5 ms | 179.6 ms |

2048² 时全部一起 44.9 ms。火焰图给出的三处原因与改法：

- **距离变换占 43% 样本**：列方向一遍每读一个 float 跨一整行（`w · 4` 字节），几乎每次都缺缓存。改为 16 列一条带：按行读整条缓存行转成列优先块，在块上做 1D 变换再写回（结果逐位不变）。同时描边、阻塞、斜面需要的“到形状 / 到外部”两张距离图在一次渲染里只算一次（以前描边和斜面各算两张）。改后距离变换降到 6%。
- **主线程串行占约 58% 墙钟**（其他 9 个线程在等）：效果区域上的逐像素循环（取 alpha、距离初始化与开方、描边 / 阴影 / 内阴影 / 内发光的覆盖率、投影挖空、`coverage_raster`、斜面的高度与明暗）原来都在主线程跑。改为按 64K 像素（逐行的按 8 行）分块交给线程池（`each`）；改后主线程串行只剩分配时的清零，约 6%。
- **渐变每像素 `sincos`**：`gradient_position` 每个像素重算方向。拆成每块栅格算一次的 `gradient_line` 和逐像素的 `gradient_at`（填充图层同用）。

正确性：186 个 Worker 测试全过（含距离变换与暴力解的逐像素比对）；页面里对带渐变叠加、内发光、斜面的图层再做整幅金样，最大差 1、差大于 1 的 0 个。

里程碑 375 在 `--styles` 里加了两项（Apple M4，10 线程，负载 3–5，同机有另一个代理；每项 9 次中位数）：“angle overlay + gradient stroke”（角度渐变叠加 + 20 px 菱形渐变描边）75.4 ms；“all + contours + noise”（全部效果，投影 / 发光 / 内阴影 / 内发光 / 光泽 / 斜面光泽与等高线都用 Ring - Double，四个杂色 50 %，渐变描边）236.4 ms，同一轮的“all of them”208.7 ms（第二轮 199.5 ms 对约 200 ms）：等高线和杂色是逐像素的查表与哈希，约多 10–15 %。300 px 擦除点之后的增量重算两者都是 678 × 1096 窗口：13.3 ms 对 14.8 ms。没有慢到需要火焰图的项。

#### 6.29.1 按损坏区域增量重算（`effects_update.cpp` 的 `update_effects`）

以前像素、蒙版或样式一变就整块 `render_effects`：在带全部效果的 3277² 圆角矩形上擦一笔，worker 里约 180–300 ms（随机器负载），还要把每张派生栅格的所有页重新发给页面。思路来自 PhotoCraft 的效果缓存（“一个笔点只重算被碰到的 256² 瓦片外扩效果半径”）。现在 `refresh_effects` 在来源不同时调 `update_effects(旧结果, …)`，结果与整块重算逐字节相同。

- **变化的瓦片 D**：新旧 `Source` 的像素瓦片指针逐块比较，蒙版启用时再比较蒙版网格的瓦片指针（瓦片是写时复制的，指针相同内容就相同）。**整块重算**的条件：没有旧结果；画布尺寸变了；图层包围盒变了（渐变叠加按包围盒对齐，效果区域 r 也由它决定）；蒙版启用状态、缺省值变了或蒙版出现 / 消失、网格尺寸不同；或者所有现有通道都要重建。
- **每个通道的影响半径 R**（切比雪夫距离，按代码推出，`reach`）：盒式模糊三遍的半径和 `blur_reach(σ)`（`box_radii` 的三个半径相加）；截断的距离变换只在距离小于阈值 t 时影响结果，所以只需要 ⌈t⌉ 内的种子，统一加 2 的余量。
  - 描边：`size + 2`（覆盖率在到形状 / 到外部的距离 ≥ size + 1 时为 0）。
  - 投影：`|distance| + 描边 + 收缩 + blur((size − c)/3)`，`c = round(size · spread / 100)`、收缩 `c > 0 ? c + 2 : 0`；投射形状含描边，所以要加描边的半径（只算 size + distance + spread 会漏掉它）。
  - 外发光：`描边 + 收缩 + blur`；内阴影：`|distance| + 收缩 + blur`；内发光：`收缩 + blur`；光泽：`|distance| + blur(size/3)`。
  - 这五个效果的收缩量、模糊 σ 与位移距离来自同一张描述 `effect_shape(bit, style)`（`effects_internal.hpp` 的 `EffectShape`：`distance`、`choke`、`size`、是否叠在描边投射形状上 `cast`；`blurs()` / `sigma()` 是 `size − choke ≥ 1` 与 `(size − choke) / 3`）。`render_planes` 的投影 / 外发光（静态函数 `choke_blur`：扩展 → 收缩 → `gaussian_like_blur`）与内阴影 / 内发光 / 光泽（静态函数 `edge_light`）按它做收缩与模糊，`reach` 按它算半径，改一个效果的收缩或模糊只改这一处。
  - 斜面：`max(size,1) + 3 + blur(√((size/4)² + soften²))`（有向距离在 size + ½ 处饱和，再加中心差分的 1）；比 “size + soften” 大，因为模糊半径约是 3σ。
  - 渐变 / 颜色 / 图案叠加：0（逐瓦片、逐像素）。
- **窗口**：通道 c 的输出瓦片集 O_c = 与某块变化瓦片的瓦片距离 ≤ ⌈R_c / 256⌉ 的瓦片；计算窗口 W = (所有平面通道 O 的外接矩形外扩 R_max) ∩ r。在 W 上跑与整块重算同一个 `render_planes`（步骤一字不改），只把 O_c 内的瓦片写进旧栅格的写时复制副本；新瓦片与旧瓦片逐字节相同时保留旧指针，O_c 外的瓦片全部共享。叠加通道只重算 D 的外接矩形里的瓦片（图案只渲染这些瓦片）。为什么逐字节相同：每一步都是局部的（盒式滑动和、截断距离、平移、斜面的 ±1 差分）；W 的边要么与 r 的边重合（同样的 0 填充、内阴影 / 内发光 / 光泽的 1.0 外圈、斜面的夹边），要么离 O 至少 R，窗口边上的假值（包括内效果在窗口内边上的 1.0 外圈，那里本应是真实像素）只影响离边 R 以内的像素。距离变换只看窗口里的种子，得到的距离 ≥ 真值，最近种子在阈值内时两者相等，超过阈值时两边都被夹到同一个值。
- **前提与已知界限**：盒式模糊的滑动和用 double 累加，窗口从别的列 / 行开始累加；只要每个部分和在 double 里精确（输入是 float，第一遍对 8 位 alpha 总是精确），结果与从 r 的边开始累加的逐位相同。理论上，半径很大时远端尾部很小的值与很大的部分和相加可能舍入，那时末位可能不同；随机测试（下面）在 `size` 到 300、`soften` 到 80 的样式上没有出现过。
- **按效果失效**：样式变了时逐通道比较影响栅格的参数（颜色、尺寸、距离、角度、收缩 / 扩展、源、斜面的样式 / 深度 / 方向 / 高度 / 软化、渐变的端点与色标、等高线 / 消除锯齿 / 杂色、描边的填充类型与渐变…；等高线和杂色都是逐像素的，不改变影响半径；不透明度和混合模式只在合成时用，不算）。投影和外发光还比较描边的 enabled / size / position（投射形状）。没变的通道直接共享，变了的在整个 r 上重建（`render_planes` 只算这些位）。r 变了（例如投影的 size 决定边距）时，依赖 r 边界的通道（投影、外发光、内阴影、内发光、光泽、斜面）也重建；描边和三种叠加不依赖 r（描边的最近种子总在 r 内，r 外的描边为 0），照旧共享。只改不透明度 / 混合模式时什么都不重算。像素和样式同一事务都变时两者合用：重建的通道整块算，其余开窗口。
- **回执**：`add_effect_rects` 对新旧都有的通道按瓦片指针比较，只报告变了的瓦片的内容范围（§6.24）；页面的 `ReceiptApplier.apply`（`session/receipt.ts`）因此只重读这些页。
- **测试**（`test_styles.cpp`）：`styles_incremental_effects_match_a_full_render`：6 种画布（700×520 到 2048×1536，含不对齐 256 的尺寸，一半带蒙版）× 2 个随机样式（全部效果、随机参数、随机图案）、圆角矩形 / 椭圆随机放在边上和角上，每个 6 步随机编辑（包围盒内的画 / 擦圆点、任意位置含画布外、蒙版瓦片编辑、单个效果参数或开关的改动、样式 + 像素同时改），每步把 `update_effects` 的结果与整块 `render_effects` 的每个派生栅格逐字节比较，并要求过半数步走增量、有窄窗口、有样式改动。开发时另用 16 个种子（1152 步）和把大尺寸参数放大到 10 倍的 6 个种子（432 步，投影 / 外发光到 300、斜面到 200 + 软化 80）跑过，0 个不同。`styles_incremental_effects_share_tiles_away_from_a_dab`：2048² 上擦一个 100 px 的点，1 块变化瓦片、窗口小于 1024²、每个通道最多 6 块新瓦片、远处瓦片共享指针；只改投影颜色 + 不透明度时只重建投影、描边共享；只改外发光不透明度时 `Reused`。`styles_paint_on_a_styled_layer_reports_only_the_window`：在带全部效果的图层上用 `stroke.apply` 擦一笔，回执里每个效果通道的矩形都在笔迹周围的窗口内；与“先擦后加样式”的文档逐通道 `layer.read`、合成逐字节相同。
- **数字**（`editor-bench --styles`，4096² 上 3277² 圆角矩形、全部效果、10 线程，每项 5 次的中位数；改前 = main `866c36f` 加上同一个 bench 提交，改后 = 本改动，两者交替跑 3 轮；机器上同时有别的会话，负载 16–20）：

| | 改前 | 改后 |
|---|---|---|
| 全部效果整块重算（`render_effects`） | 167 / 192 / 191 ms | 206 / 201 / 196 ms |
| 300 px 擦除点后的增量重算（`update_effects`） | — | 13.0 / 14.0 / 14.7 ms |
| `edit.commit` 300 px 擦除点（worker_ms） | 180 / 184 / 198 ms | 14.6 / 15.2 / 17.6 ms |

擦除点落在 4 块瓦片上，计算窗口 678 × 1096（整块的效果区域约 3330²）。整块重算两边走同一段代码（只多了按位判断），`--styles` 打印的 8 个效果摘要在 main 与本改动上逐个相同；表里整块重算的差别在这个负载下分不出来（另一次 main 对本改动交替 3 轮是 164 / 198 / 171 对 174 / 185 / 175 ms）。空闲机器上的数字未测。

### 6.30 滤镜逐项（§5.11，`filter_*.cpp`）

每种滤镜的参数在自己的结构里（§6.19.1），字段如下（角度一律是度，从 +x 逆时针）：

| 种类 | 参数 | 算法 |
|---|---|---|
| 高斯模糊 / USM / 高反差保留 | `RadiusParams::radius`；USM 是 `UnsharpMaskParams`（`radius`、`amount` 0..5、`threshold`） | σ < 2 用精确核，σ ≥ 2 用三次方框近似（`box_plan`）；高反差保留 = 中灰 128 + 模糊去掉的细节 |
| 方框模糊 | `RadiusParams::radius` 取整 | 每个方向一个半径 r 的方框 |
| 添加杂色 | `AddNoiseParams`：`amount` 为比例（1 = 100 %），`gaussian`、`monochromatic`、`seed` | 每像素按 (x, y, 通道, seed) 做 PCG 哈希（`unit_hash` 取 24 位，正好能用 float 精确表示，和 WGSL 一致）；高斯分布用 Irwin-Hall（四个均匀数相加，只要加乘，页面预览算出同一个值）；`noise_offset` 是加到 8 位值上、钳制前的量；单色时三个通道都用通道 0；完全透明的像素原样复制 |
| 动感模糊 | `MotionBlurParams`：`angle`、`distance`（长度） | 两端点 (±round(d/2·cos), ∓round(d/2·sin)) 之间的 Bresenham 直线（`motion_offsets`，页面用同一张表），沿线取样的预乘平均（边缘钳制），反预乘后按高斯模糊的方式存 |
| 最小值 / 最大值 | `RadiusParams::radius` 取整 | 正方形 (2r+1)² 窗口；颜色只在 alpha > 0 的样本上取极值（直通色），alpha 在全部样本上取；先行后列，van Herk / Gil-Werman 滑动极值（每块的前缀与后缀极值），边缘复制 |
| 浮雕 / 查找边缘 | 浮雕 `EmbossParams`：光源 `angle`、`height`、`amount`（1 = 100 %）；查找边缘没有参数 | 直通 8 位色的小邻域（边缘钳制），alpha 保持；浮雕的采样偏移 `emboss_offset` = (round(h·cos a), round(−h·sin a))，朝光源方向变亮；查找边缘用 Sobel |
| 扭曲（旋转扭曲、挤压、球面化、极坐标、波纹、波浪、锯齿波） | `DistortParams`，作用在 `box` 上（选区包围盒，否则画布，同 Photoshop）。旋转扭曲 `angle`；挤压 / 球面化 `amount`（−1..1）；极坐标 `polar_mode` 0 = 平面到极坐标、1 = 反向；波纹 `amount`（−2..2）与 `wavelength`；波浪 `wavelength`、`amplitude`（px）、`wave_type`（0 正弦、1 三角、2 方波）；锯齿波 `amount`（−1..1）、`ridges` 起伏数、`zigzag_style`（0 围绕中心、1 从中心向外、2 水池波纹） | 输出像素中心经 `distort_source`（与页面着色器同样的 float 公式）找到源点，双线性预乘采样、边缘重复，选区混合；平面到极坐标时源的顶行变成圆心、宽度绕成一圈 |
| 云彩 / 分层云彩 | `CloudsParams`：`seed`、`background`（0）→ `foreground`（1） | 8 个倍频的值噪声（格子 256 px 到 2 px，每层权重减半，格点间 smoothstep），`fbm_value` 归一到 0..1；fBm 集中在 0.5 附近，所以拉伸 ×2 后钳制，云才能到两种颜色；云彩覆盖整个画布（选区内），分层云彩逐通道取 \|像素 − 云\|，作用在图层像素上 |
| 纤维 | `FibersParams`：`variance` 差异、`strength` 强度（都是 1..64），另有 `seed` 与两种颜色 | 噪声沿竖直方向按强度拉长，差异决定对比度（`fibers_value`） |
| 马赛克 | `MosaicParams::cell`，格子从画布原点开始 | 每个格子（画布内）的预乘平均；只写图层在格子里有像素的地方，经选区混合；按格子行缓存 |
| 曝光过度 | — | 每个通道大于 127 的值取反 |
| 晶格化 / 点状化 | `CrystallizeParams`：`cell`；点状化用 `background` 填空隙 | 在抖动网格上找离像素中心最近的种子（`crystal_seed`，页面着色器一致）：晶格化取种子处的颜色（Voronoi）；点状化在 0.45 格以内取种子颜色（先合成到背景色上，使点落在不透明底上），其余是不透明背景色；作用于画布、限于选区 |
| 模糊 / 进一步模糊 / 锐化 / 进一步锐化 / 去斑 | — | 预乘的二项式 3×3 / 5×5，边缘重复，模糊类的区域按半径外扩；锐化 = p + a(p − blur3×3)，a = 1/3（进一步锐化 a = 1），钳制；去斑 = 3×3 模糊，但亮度 Sobel 幅值 / 4 ≥ 16 的边缘处不动 |
| 中间值 / 蒙尘与划痕 | `MedianParams`：`radius` 取整；`threshold` 只有蒙尘与划痕用 | 每个通道（直通色与 alpha）取 (2r+1)² 正方形的中位数（第 (n−1)/2+1 小），边缘重复，沿行滑动 256 档直方图；中位数按 Huang 的办法跟踪：每个通道记住上一个中位数 m 和窗口里小于 m 的个数，进出一列时顺手更新这个计数，再把 m 上下挪到“累计 ≥ 目标”刚好成立的位置（结果与从 0 开始扫完全相同，相邻像素的中位数通常只差几档）。一行的整条窗口带（行 ± r、列 ± r）里某个通道全是同一个值时（例如不透明图层的 alpha 全是 255），这一行跳过该通道的直方图，中位数就是这个值；蒙尘与划痕只在中位数与原值相差超过阈值处替换 |
| 扩散 / 风 | 风 `WindParams`：`length` 最长条纹（风 8、大风 24），`direction` +1 从左吹（条纹向右）/ −1 从右；扩散用它的缺省值 | 扩散（正常）：取每轴 −1..1 哈希偏移处的像素（边缘重复）；风：逐通道取本像素与上风方向 L 个像素中最亮的，每个按 k·255/(L+1) 变暗，L = round(length·(0.5 + u/2))，u 是逐行的哈希；alpha 同样处理 |
| 位移 | `OffsetParams`：(`horizontal`, `vertical`) px；`undefined`（0 透明、1 重复边缘像素、2 折回） | 画布内（选区内）每个像素取它后面 (dx, dy) 处的像素 |
| 等高线 | `TraceContourParams`：`level` 色阶，`upper` 边缘（false 较低、true 较高） | 逐通道：与右边或下边的邻居跨过色阶（较低：本像素低于色阶而邻居不低于；较高相反）处为 0，其余 255；alpha 不变，边缘重复 |
| 拼贴 | `TilesParams`：`size` 拼贴边长 px（由参数“块数”按画布短边换算），`max_offset` 最大位移（拼贴的比例，参数是 %），空隙填 `background` | 从画布原点起的正方形拼贴，(i, j) 块按哈希偏移最多 `max_offset` 块；按行再按列，后面的块盖住前面的；没有块落到的地方是不透明背景色 |
| 自定 | `CustomParams`：5×5 `kernel`（行优先，中心下标 12）、`scale`、`offset` | 每个颜色通道 floor(Σ k·v / scale + offset + 0.5)，邻域是直通字节（边缘重复），钳制；alpha 不变 |
| 平均 | — | 选区内（按覆盖率加权）或整画布的预乘平均，经选区写回 |
| HSB/HSL | `HsbHslParams::hsl`（false = HSB、true = HSL） | 色相（0..360 → 0..255）、饱和度、亮度（HSB）或明度（HSL）分别写进 R、G、B；alpha 不变 |

#### 6.30.1 逐像素骨架

大部分滤镜的外围相同：读选区覆盖率 → 读源像素 → 按行并行 → 每个结果按覆盖率与原像素混合（`mix_straight`）→ 写回区域。`filter_internal.hpp` 把这段写成两个模板：`run_pixel_filter(raster, source, region, pool, selection, pixel)`（`pixel(x, y, orig, filtered)` 算一个像素的直通 RGBA；HSB/HSL、云彩 / 分层云彩 / 纤维、晶格化 / 点状化、拼贴、位移、扭曲在用）与 `run_window_filter(raster, region, reach, ...)`（同上，但源是外扩 `reach` 像素、边缘重复的 `PixelWindow`；浮雕 / 查找边缘、等高线、3×3 / 5×5 核、自定在用）。添加杂色（透明像素原样复制）、动感模糊与平均（另一种源窗口）、中间值与扩散 / 风（逐行状态）、最小 / 最大值与高斯一族（分带的列方向遍历）、马赛克（先算格子均值）的循环形状不同，没有套用。像素运算、顺序与混合都没变；`editor-bench --filter` 打印 46 个结果的摘要，重构前后逐字节相同。

### 6.31 图层样式字段与效果渲染（§5.12，`layer_style.hpp`、`effects.cpp`）

字段约定：颜色是 8 位 sRGB，不透明度 0..1，尺寸是文档像素。`angle` 是光源方向（度）；`spread` / `choke` 是尺寸的百分比，在模糊之前做硬收缩；斜面的 `depth` 是百分比（1..1000）；渐变叠加的 `angle` 是从 `from` 指向的方向、`scale` 是百分比。缺省值取 Photoshop 的缺省值（`parse_style` 补齐，`style_json` 写全部效果，`parse_style(style_json(s)) == s`）。

投影与内阴影共用 `ShadowFields` 里的 11 个字段，各自只多一个收缩量：投影叫 `spread`，内阴影叫 `choke`，PSD 里两者都是 `Ckmt`。样式有四份字段映射，每份都用一对公共函数处理这 11 个字段，收缩量的键和引用由调用方传入（里程碑 398）：

```
ShadowFields（enabled、global、color、opacity、mode、angle、distance、size、contour、anti_aliased、noise）
 ├── DropShadow  + spread
 └── InnerShadow + choke

            JSON（style_args.cpp）          PSD（psd_layers.cpp）
  读        parse_style → read_common       style_from_psd → read_common
  写        style_json  → write_common      style_to_psd   → write_common（投影再加 layerConceals）
```

| 映射 | 顺序约束 | 原因 |
|---|---|---|
| JSON 读 | 按原来的顺序读字段 | 坏样式先报哪个错由读的顺序决定 |
| JSON 写 | 无 | `Json` 的对象按键排序 |
| PSD 读 | 无 | 只有混合模式会追加报告条目，读的顺序不影响结果 |
| PSD 写 | 按原来的顺序插入键 | `Descriptor` 是 `ordered_json`，键的插入顺序就是 `lfx2` 里的字节顺序 |

各效果：

- **投影**：投射形状 = 图层 + 描边（和 Photoshop 一样，描边也投影）。模糊是 `gaussian_like_blur`：每个方向三次方框（Kutskir 的 “boxes for Gauss”，宽度 w 与 w + 2 使方差相加），平面外为 0，每像素代价与尺寸无关；水平一遍 O(1)/像素，竖直一遍按 64 列一组读，使每步读一行的连续段而不是沿列跨步。按 Photoshop 的缺省“图层挖空投影”：图层自身形状下没有阴影，所以低填充或软边处不会透出。阴影像素 (x, y) 落到 (x + dx, y + dy)。
- **描边**：外 / 内 / 居中；用到形状内、外的精确距离。形状外的环在最后一个像素上淡出；在形状的软边上，它填满图层没盖住的部分。
- **外发光**：形状（与描边）模糊、扩展后的副本，在图层后面；相当于没有偏移、没有挖空的投影，被图层盖住。
- **内阴影**：形状外部（1 − alpha）按 `choke` 向内收缩、模糊、按投影的方式偏移，在图层所在处取样（边上是 1、深处是 0，区域外当作 1），乘图层 alpha。
- **内发光**：同样的“边光”不偏移（源为边缘），或取补（源为居中：中间亮、向边缘变暗），乘图层 alpha。
- **光泽**：形状外部模糊后分别沿 `angle` 移动 +o 与 −o，两者之差（缺省取反）形成光带，限于形状内。
- **斜面和浮雕**（平滑方法）：高度剖面来自到边缘的有向距离（内部为正），“平滑”使剖面变圆，“软化”再模糊；从 `angle` / `altitude` 打光，朝光的坡面加高光、背光的加阴影。内斜面显示在形状内，外斜面在形状外。
- **渐变叠加 / 颜色叠加**：图层像素先经渐变叠加、再经颜色叠加着色（Photoshop 的顺序），各自按“背景不透明”处理，所以 alpha 不变。渐变与图层包围盒对齐（“与图层对齐”）；`GradientLine` 存每块栅格只算一次的部分（样式、中心、单位方向、线性的 `dx / dy`、其余样式的倒半径），逐像素只算 t，页面着色器用同一公式。五种样式（线性、径向、角度、反射、菱形，里程碑 375）的公式见 protocol §5.12；角度样式从 `angle` 方向起按屏幕上的逆时针转一圈（Photoshop 帮助里“counterclockwise sweep”），不受 `scale` 影响。
- **等高线**（里程碑 375）：`Contour` 是控制点（0..255 的输入 / 输出，`corner` 标记角点），`contour_table` 把它变成 257 项的 `ContourTable`（`contour_eval`：分段三次 Hermite，平滑内点的切线取左右邻点连线的斜率，角点和两端取相邻段的斜率，所以两个角点之间是直线；消除锯齿时每项是区间内 8 个样本的平均、查表线性插值，否则取最近项——Photoshop 的“消除锯齿”在这里是平滑查表，没有对照 Photoshop 的像素）。`shape_coverage` 在 `coverage_raster` 之前作用于覆盖率：投影在模糊之后、挖空之前；外发光在模糊之后；内阴影、内发光在边光项上（中心源时先取补），再乘 alpha；光泽在 `|c1 − c2|` 上、取反之前；斜面的“等高线”子面板在高度剖面上（枕状浮雕 `T(p + 1) − 1`），“光泽等高线”在带符号的光照 ℓ ∈ [−1, 1]（高光为正、阴影为负）上：`2T((ℓ + 1)/2) − 1`。Linear（`Contour::identity`）不建表、逐字节不变，所以已有文档、`bun run perf` 的摘要都不变。预设（Linear、Cone、Cone - Inverted、Gaussian、Half Round、Ring、Ring - Double、Rolling Slope - Descending、Rounded Steps、Sawtooth 1）只在页面（`apps/editor-ui/src/model/contours.ts`），点是按形状取的近似，**不是** Photoshop `Contours.shc` 里的数值（手头没有那份文件）；从 PSD 读入的等高线用文件里的点，所以导入的文件画的是 Photoshop 自己的曲线。
- **等高线的已知差别**：外发光与投影的覆盖率在形状边上约为 0.5（M31 起的模糊模型），Photoshop 的发光在边上接近不透明、等高线的输入按 Range（缺省 50 %）沿发光宽度展开。所以同一条 Cone 在 Photoshop 里是离开形状的一圈环，在这里外侧的可见部分只用到等高线输入的 0..0.5（形状下面的那半段被图层挡住）；内阴影、内发光、光泽、斜面不受影响。里程碑 389 起 Range 按 `v' = min(1, v · 50 / R)` 拉伸（见下条），这是本编辑器的映射，没有在 Photoshop 里量过。
- **发光的范围、抖动与渐变**（里程碑 389，`glow_coverage`、`glow_gradient_raster`，`effects.cpp`）：外发光与内发光在等高线之前做 `glow_range`（`min(1, v · 50 / R)`，R = 50 不动、逐字节不变）。`gradient_fill` 时发光栅格不用 `coverage_raster`，而在渐变位置 `p = 1 − v`（范围、等高线、杂色之后；贴着形状 / 源处为 0，发光外端为 1）取渐变颜色，alpha = 渐变的不透明度（内发光再乘 `a`），只在 `quantize8(v) > 0` 的像素上画，所以“颜色 → 透明”的渐变与纯色发光差 ≤ 1（测试里逐像素比过）。`jitter` 只作用于渐变发光：`p += jitter · (style_noise(x, y, salt + 8) − ½)` 再钳到 0..1（外发光 salt 11、内发光 12），确定、按窗口增量重算与整块相同。渐变自己的样式 / 角度 / 缩放不用，`reverse` 翻转 p。增量更新：`same_glow_fill` 比较 range、填充类型，渐变发光再比较 jitter 与渐变。PSD：`Inpr` / `ShdN` 读写；有 `Grad` 即渐变发光（读用 `read_gradient`，写只在渐变发光时写 `Grad`）。没做：发光的“方法”（柔和 / 精确，`GlwT`，仍写 `SfBL`）。
- **斜面的方法**（里程碑 389，`bevel_sigma`）：高度剖面不变，只改剖面的模糊：平滑 `√((S/4)² + 软化²)`；雕刻清晰 `软化`（坡面是平的、在距离场折叠处成锐利的棱，PS 的“精确距离”）；雕刻柔和 `√(max(2, S/8)² + 软化²)`（棱略圆）。两种雕刻的法线方向取梯度场 ∇H 用 `σ_d = max(1.5, S/8)` 模糊后的方向、长度仍用未模糊的 |∇H|（`bevel_direction_sigma`）：到像素化曲线的精确距离，其梯度方向在台阶的角点之间跳变，第一版在椭圆边上画出一道道放射状条纹（对拍用例截图里看到），把高度模糊 σ = 1 也去不掉；只平滑方向既去掉条纹又保留锐利的棱。测试 `styles_bevel_techniques` 的椭圆“波纹”量（高光 − 阴影沿行的二阶差分均值）：平滑 3.13、雕刻清晰 10.18（含真实的棱），不平滑方向时 16.08，阈值取平滑的 4 倍。`effects_update.cpp` 的影响半径用同一个函数。PSD `bvlT`：`SfBL` 平滑、`PrBL` 雕刻清晰、`Slmt` 雕刻柔和。Photoshop 的雕刻柔和是“改进的距离测量”，这里用小半径模糊近似，没有像素对照。
- **斜面的纹理**（里程碑 389，`add_bevel_texture`）：在剖面模糊之后把图案亮度（单独一张高度，梯度直接加到剖面梯度上，所以雕刻的方向平滑不抹掉纹理；含 alpha，双线性、环绕采样，缩放按 `100 / scale`）乘 `深度 / 100`（反相、方向“下”取负）、乘区域权重（内斜面 / 浮雕 / 枕状为 `a`，外斜面为形状外 `size` 以内）加到高度上，再按原来的光照算高光 / 阴影；不再模糊，所以纹理细节保留。“与图层链接”时原点取图层内容的左上角（内容范围变了时 `update_effects` 本来就整块重算），否则取文档原点。图案像素与图案叠加、描边图案同一套传法（`binary_index`、同 id 同尺寸沿用、`op_binary_slots` 计数、journal `~btex`、恢复读回）。PSD 不写纹理（报告 degraded），导入仍报告“bevel texture not applied”（Photoshop 文件里的纹理图案在 `Patt` 资源里，读它没做）。测试 `styles_bevel_texture`：平的内部没有纹理时高光 / 阴影 ≤ 8、有纹理时都 > 40；4 × 4 棋盘在 100 % 下周期 4、200 % 下周期 8；反相把最亮的高光换成阴影；链接时内容右移 1 px 纹理跟着移、不链接时不动；经 op：缺像素被拒、带像素成功、不带像素重发沿用、关掉纹理后合成变化 > 10。
- **杂色**（里程碑 375）：投影、内阴影、外 / 内发光的 `noise`（0..1）在等高线之后乘上 `1 + noise·(2h − 1)` 并钳到 0..1，`h` = `style_noise(x, y, salt)`：文档像素坐标与效果编号（投影 1、内阴影 2、外发光 3、内发光 4）经整数哈希（Chris Wellons 的 lowbias32）取高 24 位。投影按偏移后的位置取，所以颗粒跟着阴影走。坐标是绝对的，按窗口增量重算（§6.29.1）和整块重算结果相同；撤销、恢复后颗粒相同。Photoshop 的杂色算法未公开，这里只求观感相近（均值不变、在 0 与 2 倍之间抖动）。
- **多实例**（里程碑 375）：`LayerStyle` 的 `more_shadows` / `more_inner` / `more_strokes` / `more_overlays` / `more_gradients` 放第 2..10 个投影、内阴影、描边、颜色叠加、渐变叠加。`instance_styles` 把每个额外实例变成“只有这一个效果”的样式，`render_effects` 对它们各跑一次 `render_one`，结果放进 `LayerEffects::more`（与 `instance_styles` 同序）；`update_effects` 对主样式和每个实例各走一次原来的增量路径（`update_one`，旧结果按下标对应），所以 M336 的窗口重算对实例同样成立（随机测试里加了增删改实例，逐字节相同）。合成程序、向下合并、“创建图层”都改用 `effect_draws(fx, style, stage)`：Below / Above 每个效果通道先画主实例、再按数组顺序画额外实例；Overlay 先画主实例的渐变 / 颜色 / 图案叠加，再逐个额外实例——与页面的顺序一致（页面的主渐变 / 颜色叠加在着色器里随内容画，额外叠加是伪图层）。通道名 `<channel>~k`（`effect_channel_raster`、`is_effect_channel`，回执里 `add_effect_rects` 对每个 k 比较新旧实例）。历史内存统计递归计入实例。代价：每个实例是一整次单效果渲染（读 alpha、距离变换各算一遍），`editor-bench --styles` 的“all + 2 shadows, inner shadow, stroke more”约是“all of them”的 1.5–1.6 倍（O28 在同机跑 QEMU，负载 6–17，577–610 对 378–386 ms）；实例之间共用 alpha / 距离图没做。已知差别：额外的投影只由图层自身投射（不含描边），额外的描边不投影；Photoshop 里所有描边都参与。
- **渐变描边**（里程碑 375）：`StrokeEffect::fill` 为 `Gradient` 时描边栅格用 `gradient_raster`：颜色取 `stroke.gradient` 在像素中心的值（与渐变叠加同一个 `gradient_at`，对齐图层包围盒），alpha = 描边覆盖率 × 渐变的不透明度。描边的投影只用覆盖率，不受填充类型影响。`Pattern` 时用 `pattern_raster`：`render_pattern`（与图案叠加、图案填充图层同一采样）只渲染覆盖效果区域的瓦片，颜色取图案、alpha = 覆盖率 × 图案 alpha。描边自己的图案（`StrokeEffect::pattern`，复用 `PatternOverlay` 的字段）由 `layer.style.set` 的 `stroke.pattern.binary_index` 带来、同 id 同尺寸时沿用旧的，journal 键 `<id>~sspat`，恢复时读回；`op_binary_slots` 让一个样式 op 里的两个图案各算一个二进制（请求用容器格式）。PSD 导出写成颜色描边并报告 degraded（图案像素写进 PSD 的 `Patt` 没做）。Photoshop 描边特有的“形状爆炸”样式没做。
- **距离变换**：Felzenszwalb & Huttenlocher 的精确平方欧氏距离（一维下包络，双精度，避免“很远”的 1e20 相互抵消）；到形状与到外部的两张距离图一次渲染只算一次，描边、收缩、斜面共用。列方向按 16 列一条带，使每次读取整条缓存行。效果区域上的逐像素循环按块交给线程池（`each`）。
- **缓存**：`LayerEffects` 与图层一起保存（共享、不可变），还记着生成它的样式和图层包围盒；只在 `source`（瓦片指针、蒙版、样式版本、画布尺寸）不再匹配时更新，所以撤销 / 重做和无关编辑都复用它。更新走 `update_effects`：只重算变化瓦片外扩影响半径的窗口、只重建参数变了的效果，其余瓦片共享（§6.29.1）。派生栅格：投影（已偏移）、描边、填充（有渐变 / 颜色叠加时的着色像素）、外发光（图层后）、内阴影、内发光、光泽、斜面高光、斜面阴影（都在形状内）。

合成顺序由 `layer_style.hpp` 的 `kEffectsBelow`（投影、外发光）与 `kEffectsAbove`（光泽、内发光、内阴影、斜面阴影、斜面高光、描边）两张表给出，`composite_program` 与向下合并都按表迭代（不透明度算法各自保留：前者先 double 相乘再转 float，后者 float 相乘）；回执里派生栅格的 `channel` 名与 `layer.read` 的 `channel` 用 `kEffectChannels`（shadow、stroke、fill、glow、inner、inner_glow、satin、bevel_highlight、bevel_shadow）。

### 6.32 调整的参数与公式（§5.7，`adjust.hpp`、`adjust.cpp`、`adjust_auto.cpp`）

- **字段**：曲线的 `points` 是编辑器的控制点，随图层保存但不参与计算；曝光 `exposure` 单位是档，`offset` 在线性光里相加；自然饱和度同时用 `saturation`；色彩平衡 `balance` 是阴影、中间调、高光 × （青-红、洋红-绿、黄-蓝）；黑白 `bw` 是红、黄、绿、青、蓝、洋红的百分比；照片滤镜 `photo` 是滤镜颜色与浓度（%），缺省是 Photoshop 的加温滤镜（85）25 %，“保留明度”是 `preserve_luminosity`；通道混合器 `mixer` 是每个输出通道（红、绿、蓝）的源红、绿、蓝权重与常数（%），单色时三个都用红行；可选颜色 `selective` 是每个范围（红、黄、绿、青、蓝、洋红、白、中性、黑）的青、洋红、黄、黑变化（−100..100 %），相对模式按已有油墨缩放，绝对模式直接加（线上字段名 `<范围>_<油墨>`）；替换颜色：靠近 `replace` 的像素（色彩范围的取样颜色权重，`fuzziness` 0..200）按该权重移向它的色相 / 饱和度结果（上面的色相、饱和度、明度）。
- **曝光**：在线性光里乘 2^exposure、加 offset，再做灰度系数。
- **自然饱和度**：先做饱和度（同色相 / 饱和度），再做自然饱和度 s·(1 + v·(1 − s))：暗淡的颜色动得最多，灰色不动。
- **黑白**：灰 = min + (mid − min)·次色权重（最大与中间通道：黄、青或洋红）+ (max − mid)·主色权重（最大通道）；并列时红优先于绿优先于蓝。
- **照片滤镜**：颜色乘以滤镜色，按浓度混入；保留明度时恢复 HSL 明度（和色彩平衡一样）。
- **色彩平衡**：每通道的偏移按像素的 8 位 HSL 明度 `l8` = round((max + min)/2)，用 GIMP 的阴影 / 中间调 / 高光蒙版（`color_balance_shift`）。
- **可选颜色**：颜色属于各范围的程度：色相范围按主通道与次大通道之差（红 / 绿 / 蓝）或中间通道与最弱通道之差（青 / 洋红 / 黄），白、黑、中性按亮度（白 = (min − 0.5)·2，黑 = (0.5 − max)·2，中性 = 1 − (\|max − 0.5\| + \|min − 0.5\|)）；并列时先红后绿。页面着色器算同样的值。
- **`AdjustMap`**（调整图层）：在 8 位颜色上求值；逐通道的种类（反相、色阶、曲线、亮度对比度、色调分离）建一次 256 项表，其余逐像素算。
- **自动色调 / 自动对比度 / 自动颜色 / 色调均化**：从选中的、不透明的像素的直方图（每 16 行一块，最后相加）建每通道表。裁剪点是低于 / 高于它的像素占 `clip` 的位置（Photoshop 缺省 0.1 %）。自动对比度三个通道共用一个黑白点（保持色彩平衡）；自动色调每个通道单独拉伸；自动颜色另外中和中间调：每个通道一个灰度系数，把拉伸后的均值移到三个通道均值的平均；色调均化用所有通道的累积直方图作表，使亮度均匀分布。

### 6.33 笔刷工具（§5，`brush*.cpp`、`paint_ops.cpp`）

- **笔尖形状**：Photoshop 的角度与圆度：椭圆的长轴在 `angle` 度（从 +x 逆时针），短轴是长轴的 `roundness` 倍；`TipShape` 是笔尖坐标系（u 沿长轴，v 沿短轴并乘 1/roundness）。
- **仿制图章**：`source` 是从被画像素回到它所复制像素的偏移；从图层在这一笔之前的样子取 (x − clone_dx, y − clone_dy)，源像素按笔刷覆盖率 × 它的 alpha 合成。
- **历史记录画笔**：把 `source`（某一历史步时的图层，由 op 解析，不来自参数）当作无偏移的仿制来画。
- **修复画笔**：先像仿制一样，再把复制来的纹理融进目标的颜色：在笔画的包围盒外加一圈像素上，d = 目标 − 源 在笔画外保持，在笔画内求调和（红黑 SOR；内部从边界差的均值开始迭代），于是源的纹理在笔画边缘取到目标的颜色；f = 源 + d 按覆盖率混入，alpha 跟随源（同仿制）。
- **污点修复画笔**：worker 自己选源（Photoshop 的“近似匹配”）：在离笔画 1.5 倍笔刷大小的 8 个方向里，选平移后的环（包围盒外一像素的边）与目标的环最接近、且平移后的盒仍在画布内的偏移。
- **减淡 / 加深 / 海绵**：改变色调而不是上色；`opacity` 是曝光度，`range` 是作用的色调；作用于直通色，alpha 不变（对应 WGSL 的 toneStroke）。
- **模糊 / 锐化**：把笔画前图层的模糊或锐化副本混入；源是预乘色上的 5×5 二项式模糊（每个方向 (1 4 6 4 1)/16，边缘重复）；模糊按覆盖率混入模糊色，锐化混入 o + (o − blur) 并钳制到合法的预乘色；`opacity` 是强度。
- **涂抹**：印点按顺序进行，沿笔画拖动颜色；`opacity` 是强度，`finger`（手指绘画）时先装上 `color`。每个印点拥有从 (floor(cx) − R, floor(cy) − R) 起的包围盒，R = ceil(r) + 1；同样大小的预乘浮点缓冲按盒内偏移索引。对每个印点、画布与笔画 clip 内的每个像素：accum = accum·S + c·(1 − S)（c 是当前像素），然后像素变成 c + (accum − c)·覆盖率，量化成 8 位直通 alpha。缓冲开始时是第一个印点区域里的像素（其余为 0），手指绘画时是 `color`。实现上先占有盒内的瓦片，各行再并行（每个像素有自己的缓冲项），最后统一收尾瓦片。
- **背景橡皮擦**：印点按顺序；每个印点从笔画前的图层取中心下的颜色（每个印点，或 `sampling: "once"` 时只取第一个），擦除笔刷内颜色在 `tolerance`（逐通道）以内的像素——与中心经匹配像素连通的（`limits: "contiguous"`），或全部（`"discontiguous"`）——按笔刷覆盖率：alpha *= 1 − 覆盖率；`protect`（一个颜色）保护与它相差在容差内的像素。
- **魔术橡皮擦**：`fill.flood` 从 (x, y) 会填的区域，按 `opacity` 擦除（alpha·(1 − k)，颜色保留）；消除锯齿时用区域覆盖率的 3×3 平均柔化边缘；受选区限制。
- **填充 > 图案**：图案瓦片（二进制 RGBA，w × h）从画布原点平铺（`tile_pattern`），按 `opacity` 以正常模式合成到图层上，有选区时经过选区。
- **编辑 > 描边**：沿选区边缘的一条带（`selection_stroke`：内部、居中或外部，位置 0、1、2，覆盖率乘 `opacity`），以颜色画到图层上。

### 6.34 路径（§5.16，`path.hpp`、`path.cpp`、`path_ops.cpp`）

- **表示**：子路径是三次贝塞尔锚点 `[x, y, in_x, in_y, out_x, out_y]`（文档像素），以校验过的 JSON 保存（`parse_subpaths` 校验并规范化）。
- **展平**：每段三次曲线约每 4 px 控制多边形一段，1..64 段；闭合子路径不重复首点。
- **围出的区域**（`path_area`）：每个有三个以上点的子路径按多边形填充（开放的当作闭合）再合并，即 Photoshop 的“合并形状”。“用前景色填充路径”填的是路径区域，不是选区；“将路径作为选区载入”（Cmd-Enter）把这个区域按模式组合进选区。
- **选区生成工作路径**（`trace_selection`）：覆盖率 ≥ 50 % 为内部（读的时候外加一圈空像素）；沿像素边的有向边界边（内部在右侧，屏幕坐标下顺时针）按起点角索引成环，两个对角像素共享的角上向右转（使区域分开）。每个环：转角大于 60°（以 4 px 弦测量）的点保持为精确角点；角点之间的阶梯用两遍 [1 2 1] 滤波平滑（角点不动）再拟合；没有角点的平滑闭合形状从顶边中点开始分四段，所以椭圆在四个极值处得到 Photoshop 的 4 个锚点。拟合按 Schneider（“An Algorithm for Automatically Fitting Digitized Curves”，Graphics Gems 1990）：两端切线固定、最小二乘求手柄长度、牛顿法重参数化，在误差最大的点用中心切线（取几个像素外的邻点，阶梯有噪声）分割，误差限 `tolerance` px；几乎是直线的段变成直线（手柄落在锚点上）。锚点 i 是第 i 段的起点，手柄是相邻的控制点。
- **钢笔工具**：`path.set` 新建路径（缺省名 “Work Path”）或替换几何。
- **PSD**：路径写成 Adobe 路径资源（26 字节记录：填充规则记录、初始填充规则 0，然后每个子路径一条长度记录和它的结点，每点 (y, x) 是相对画布高 / 宽的 8.24 定点数）；两个手柄方向相反时记为“链接”（平滑）。

### 6.35 选区算子补充（§5.6，`selection_ops.cpp`、`selection_modify.cpp`）

- **扩大选取 / 选取相似**：颜色与选区里某个颜色（覆盖率 ≥ 128）逐通道相差在 `tolerance` 内（同魔棒）、且 alpha 在选区 alpha 范围的容差内的像素加入选区——相邻的（4 连通，扩大选取）或全部（选取相似）。选中的颜色记在 256³ 的位图里，再沿蓝、绿、红三轴各做一次按容差的最大值滤波（另两轴固定，沿该轴用滑动计数）；只有沿第 0 轴时不同的外层值写不同的字，其余轴用原子或。
- **快速选择**：一次最小割，见 §6.72。
- **色彩范围**（`ColorRangeSpec`）：靠近取样颜色（`range == Sampled` 时的 `colors`，`fuzziness` 0..200）或位于某个色调范围的像素的软覆盖率，取自图层（给了合成时取自合成）。
- **修改 > 扩展 / 收缩 / 边界 / 平滑**：距离是从选区 50 % 边缘起的精确欧氏距离（与图层样式同一变换）；画布外视为选区按边缘延续（“应用画布边界的效果”关闭）。平滑：(2r+1)² 邻域中过半选中则选中（Photoshop 的平滑）。结果为空时返回没有选区。
- **重新选择**：恢复上一次“取消选择”去掉的选区（`last_selection`）。
- **存储 / 载入选区、快速蒙版**：存储选区新建通道，或把选区组合进已有通道；缺省名是第一个未被占用的 “Alpha N”。载入选区（以及 Cmd-单击通道缩略图）。快速蒙版：选区变成临时通道（白 = 选中，没有选区 = 全部），绘画 op 用 `channel: "alpha"` 编辑它，退出时变回选区。

### 6.36 文档模型字段、锁与错误处理

- **`Layer`**：`adjust` 是调整图层（没有像素，调整下面的内容）；`fill` 是填充不透明度（缩放像素但不缩放效果）；`style` / `effects`（由像素 + 蒙版 + 样式经 `refresh_effects` 派生）；`shape` 是形状图层（像素由几何渲染）；`fill_layer` 是填充图层（像素覆盖画布，由规格渲染；平移时只有蒙版移动）；`locks` 是 `kLock*` 位；`clipped` 是剪贴蒙版（只画在下面的基底——最近的未剪贴同级图层——有像素的地方）。组自身的栅格是空的，包围盒取内容的包围盒。
- **Alpha 通道**：8 位覆盖率，白 = 选中，和图层蒙版一样存（瓦片 + 未存瓦片的值）。快速蒙版期间就是 id 为 `kQuickMaskId` 的通道。通道在 `PixelRects` 与 journal 蒙版记录里的键是 `"#" + id`（`channel_key`），不会与图层 id 冲突。`DocState::paths` 按路径面板的顺序。
- **回执**：`Affected::channels` 表示通道列表、名字或通道像素变化；`paths` 表示路径的增删、改名或改形；`effect_rects` 是变化的派生栅格（图层 id、通道名、矩形），取新旧两个版本里每个通道所在范围的并集，使页面也丢掉移走的部分。
- **历史步**：`history_state(doc, step)`：第 0 步是打开时的快照，第 n 步是第 n 条历史之后；超过游标 → `INVALID_ARGUMENT`。`layer.read` 带 `step` 时读那一步的图层（历史记录画笔的源）；那时不存在的图层或画布不同时读成透明。
- **锁**（protocol §5.14）：`layer_locked` 看自己的锁位和所在组的锁位（锁住的组锁住内容）；`require_paintable` = `require_raster` + 像素锁；`require_movable` 查位置锁（自身，或组内任一图层），用于平移与变换；`require_unlocked` 查全部锁定，用于不透明度、混合模式、填充、样式和蒙版编辑。`AlphaLock`（锁定透明像素）：Paint 模式先把图层半透明的瓦片变成不透明，使 op 的 source-over 恰好得到 source-atop 的颜色，`finish()` 恢复原 alpha（alpha 为 0 处恢复整个原像素）；Restore 模式（滤镜）在真实像素上运行，`finish()` 只恢复 alpha；没有锁时什么都不做。`finish()` 做可能抛异常的线程池工作，所以保持显式调用：`with_alpha_lock(c, idx, mode, fn)` 在加锁与 `finish()` 之间运行 `fn` 并返回它的矩形；`AlphaLock` 不可复制。
- **worker 的错误处理**：`Service::handle` 是 `noexcept`：真正的处理在 `respond()` 里，任何漏出来的异常（包括在 catch 里构造错误体时的 `bad_alloc`）都换成预先构造的 `kFallbackFrame`（`INTERNAL_ERROR`，`request_id` 为 null）；连复制这个字符串都失败时用构造时备好的副本。`main.cpp` 的 `ReaderThread` 拥有帧队列和读线程，析构时请读线程停止并 join，只有 stdout 断开时才 `abandon()`（分离）；读线程的循环整体包在 catch-all 里，出错时以 `IoError` 结束队列。

### 6.37 几何 op 补充（`geometry_ops.cpp`、`rotate.cpp`、`transform.cpp`）

- **路径与通道跟随画布**：每个路径锚点和手柄都经过同一映射（像素怎么动，路径就怎么动）；alpha 通道和选区按各自的缺省值映射到新画布。
- **图像旋转**（§5.19）：每个图层、蒙版、通道、选区和路径无损地旋转或翻转；形状保留（仍轴对齐的）几何；文字图层像图像大小一样栅格化。`rotated_size` / `rotate_point`（像素边在整数上）/ `rotate_rect` 给出新尺寸与位置；`rotate_mask` 的缺失瓦片读作缺省值。
- **形状图层的变换**：沿轴平移或缩放保留几何并重画；其余（旋转、切变，或还有蒙版要变换）需要先栅格化。
- **矩阵**：`layer.transform` 与 `selection.transform` 的 `matrix: [a, b, c, d, e, f]`；9 个数时是行优先的透视映射 x' = (m0 x + m1 y + m2)/(m6 x + m7 y + m8)，y' = (m3 x + m4 y + m5)/(同)，只能用于整个图层（及其蒙版）。
- **变换选区**：选区按矩阵重采样（外面为 0），像素不动。
- **带选区的自由变换**：只有选中的像素移动：先提起（alpha × 覆盖率），洞按 `pixels.move` 的方式清除或填充，提起的像素重采样后合成回去，选区跟着变；整像素平移就是 `pixels.move`，逐位相同。
- **透视变换**：每个像素的源点经 `hinv` 计算；源点在地平线之后（w ≤ 0）时不画；保持齐次比例在被画的一侧为正。每个 64×64 块按块中心处逆映射的局部雅可比放宽滤波器（和 `invert_affine` 对整层做的一样），块的足迹太大无法缓冲时（靠近地平线）直接采样；源跨过地平线时目标区域取整个画布。蒙版的透视变换用双线性（Nearest 时最近邻），源外与地平线之后取缺省值。

### 6.38 剪贴组、合并与图层 op 补充（`layer_tree.cpp`、`composite.cpp`、`layer_*_ops.cpp`）

- **剪贴组**（§6.3）：一个未剪贴的基底和紧挨在它上面的剪贴同级图层，作为一个隔离组合成，组带基底的模式与不透明度；基底在组内按正常、100 % 画，剪贴图层按 source-atop 画（像组到此为止是不透明的那样混合，再还给它自己的 alpha）。组不能被剪贴；隐藏的基底隐藏它的剪贴图层。程序生成时剪贴组的开始放在同处开始的所有组之内、包住基底自己的组。组蒙版按像素缩放组的结果（剪贴基底的也一样）。基底是调整图层时剪贴组不隔离，组的结束保留背景的 alpha，基底的蒙版移到组的结束上（里程碑 447，§6.105）。
- **调整图层的合成**（§6）：到此为止合成的颜色量化到 8 位，经过调整，再按图层模式、覆盖率 k = 不透明度 × 蒙版、背景视为不透明地混回去，所以 alpha 不变、透明像素保持透明。组结束时：结果按组的不透明度 × 填充不透明度 × 蒙版放到背景上（隔离：用组的模式混合；穿透：与背景按比例混合）。
- **向下合并**：上层的效果被烘焙进去（阴影、着色后的像素、描边），所以合并前在本 op 里刷新效果，使它们反映此刻的像素而不是事务开始时的。剪贴图层合并进它的基底时应用剪贴：按不透明的基底合并，再恢复基底自己的 alpha（基底之外没有内容，边缘保持它的覆盖率）。
- **合并图层 / 合并可见 / 拼合图像**：目标（最上面的）与 `with` 里的图层单独合成在透明（或 `background`）上，变成目标位置上的一个栅格图层，其余图层删除；选中的组连同内容一起。**合并组**（只有一个组）：子图层单独合成，组的不透明度、混合模式、蒙版留在结果上，外观不变。
- **新建调整图层**：和 Photoshop 一样带一个显示全部的蒙版，以便把调整画掉。
- **通过拷贝 / 剪切的图层**：选区下目标的像素（alpha × 覆盖率）放到紧挨其上的新图层；剪切同时从目标去掉它们（清除，或像背景上的 `pixels.move` 那样按覆盖率合成 `fill`）；没有选区时拷贝全部像素。
- **平移**：组没有像素，但组的蒙版随内容移动。
- **图层样式**：替换整个样式（null 去掉）；组与调整图层没有像素，不能派生效果。**锁按钮**：替换全部四个锁（缺的字段为不锁）。
- **编辑 > 渐隐**（§5.15）：第 `step` 步留下的图层，向那一步之前的状态渐隐：正常模式是按 `opacity` 的预乘混合；其他模式是这一步的结果按 `opacity` 混合在之前的像素上。
- **编组**（选中多个图层）：其余图层按原堆叠顺序加入目标下面的新组；在另一个选中图层里面的随它移动。
- **新建填充图层**：覆盖画布的填充图层；有选区时从选区得到蒙版（同 Photoshop）。渐变跨整个画布（Photoshop 的渐变填充与覆盖画布的图层对齐），公式同渐变叠加；`FillLayerSpec::gradient` 的 `enabled`、`opacity`、`mode` 不用。
- **编辑 > 粘贴**：新栅格图层，在 `rect` 处放二进制像素（页面剪贴板，直通 RGBA8），放置规则同 `layer.create`。
- **复制文档**（图像 > 复制，§4）：新文档带源文档当前的状态（图层、蒙版、样式、通道、路径和选区；瓦片写时复制共享），历史独立。

### 6.39 持久化顺序与历史（`journal.cpp`、`persistence.cpp`、`kernel_history.cpp`、`recovery.cpp`）

- **检查点的写入顺序**（里程碑 446 起由后台线程执行，段链与保留的包见 §6.103）：新 WAL 与新瓦片包都先写成临时文件并 `fsync`，再**先**改名 WAL：中途崩溃留下的是“新 WAL + 旧包”，旧包含有新 WAL 引用的每块瓦片，所以恢复看到的是旧的或新的 journal，不会混合。临时文件由 `TempFile` 持有：任何一步失败都会删除没有提交的临时文件；包的改名失败时删除新包，保留旧包（仍完整）。
- **检查点的内容**：一条记录装下整个当前状态（和文档的第一条记录一样）加清单，瓦片包只含活着的瓦片。**触发**：一步之后，包超过 `compact_min_` 且大于活瓦片的 `compact_ratio_` 倍；活瓦片大小只在包又长了 `compact_min_` 之后重算（`compact_checked`）。检查点只是优化：失败时这一步已经写进 journal。
- **记录**：`Persistence::step_record` 生成 commit 与 undo / redo 共用的 WAL 记录（ids、revision、时间、瓦片摘要、画布、选区、蒙版、通道、路径、节点），commit 另带 `transaction`；`Json` 的键按字典序保存，所以记录逐字节不变。
- **amend**（对话框通过多次提交预览）：上一步标签与来源相同时这一步替换它，一次撤销就回到第一次预览之前的状态；revision 仍然前进。被替换的步要在撤销 / 重做时报告两步的变化（矩形取并集）。
- **恢复与改名**：恢复出的文档先放进文档表，再把 journal 改名为新 id；改名失败时从文档表中去掉。`Journal::rename` 检查瓦片包的改名：包不存在没关系，其他失败把 WAL 改回旧名并报 `INTERNAL_ERROR`，使旧 journal 仍可恢复（以前忽略这个错误时，新 id 的 WAL 引用的瓦片留在旧包里，下一次检查点跳过它们，下一次恢复报告瓦片缺失）。回放、建索引和还原在 `restore_journal` 里完成（逐层还原的各步是 `JournalRestore` 的成员函数，§6.90），WAL 与包的映射在它返回时释放，然后才截断。
- **失败与持久性**（里程碑 443）：WAL 写入失败时截回、截回失败时文档只读、发布之后的回复失败时只回回执、目录同步与临时文件清理，以及测试构建的杀死点，见 §6.101。
- **导出**：PSD / PNG 导出通过 `OutputAsset`：构造时打开输出资产，`close()` 提交，没提交就析构时释放并吞掉释放的错误，所以页面看到的总是使导出停止的那个错误。

### 6.40 PSD 细节（`psd_codec.hpp`、`psd_read.cpp`、`psd_write.cpp`、`psd_document.cpp`）

- **`lspf`**：位 0 透明、1 像素、2 位置、31 全部（对应四种图层锁）；导出时 `protect` 不为 0 才写 `lspf` 块，填充不透明度低于 255 才写 `iOpa` 块。
- **图像资源块**：`'8BIM'`、id、Pascal 名、数据；路径是 id 2000..2997。
- **Alpha 通道**：名字来自资源 1045（Unicode）或 1006（Pascal），平面（w × h 字节）来自图像数据最后的几个通道。Photoshop 给颜色通道之后的每个通道命名，合并透明度排第一（“Transparency”），其余是 alpha 通道。导出时 alpha 通道跟在合成图的四个通道之后，由 1006 / 1045 命名（名字以 NUL 结尾），资源 1053（alpha 标识）里 0 标记合并透明度，和 Photoshop 写的一样。
- **蒙版**：图层或组的蒙版写成记录的蒙版通道，浓度 / 羽化写成蒙版记录的参数（§6.73）；读入后路径和 alpha 通道一起导入文档（不能解析的路径记为 degraded）。
- **未建模数据的回写**（协议 §3.2 “Unmodelled data”）：`psd_read` 把记录字段以外的每个图层块原样放进 `PsdLayer::kept`（`psd_record_block` 列出例外），`psd_kept_resource` / `psd_kept_global` 决定留下哪些图像资源和图层信息之后的文档级块（`PsdDocument::resources` / `globals`）。导入时去掉由模型重建的块，其余变成 `Layer::psd_kept`（`LayerKept`：图层 id、导入时的 `generation`、矢量蒙版和样式的 JSON、块列表）与 `DocState::psd_kept`（`DocKept`：导入时的画布尺寸、资源、文档级块）；每块是 `KeptBlock`（键或资源 id + 名字、守卫类别、共享的字节、SHA-256）。快照里只放键 / 守卫 / 哈希 / 长度（`layer_kept_json`），字节作为 tile pack 的第 2 类 blob（`PackKind::Blob`）由 `collect_blobs` 写入、恢复时按哈希取回（缺失与瓦片缺失一样拒绝恢复）。导出由 `KeptWriter` 按守卫筛选：自由块总写；样式块在样式（含隐藏开关）与导入时相同时写原始字节并跳过 `style_to_psd`；其余块要求 `generation`、`smart_version`（§6.74）和矢量蒙版（不含 `generation`）都没变。图层 id 不同（复制出来的图层）不写。`write_psd` 把图层的 `kept` 写在自己的块之后、`lsct` 之前，长度照原样（奇数长度补 1 个不计入的 0）；文档级块写在全局蒙版信息之后，长度照原样、补 0 到 4 字节，并在图层信息末尾补 0 / 2 个字节让它们从 4 字节边界开始（我们的读取器按绝对位置对齐，psd-tools 按长度对齐，这样两者一致）。
- **最初的问题**：保留了资源 1057（版本信息）时，psd-tools 的 `has_preview()` 读到原文件“没有真合并图”的标记（原文件关了“最大兼容”），把我们写出的真合并图当作没有。1057 描述的是原文件，所以和缩略图一样不保留。

### 6.42 色彩配置文件（`color_profile.cpp`、`color_convert.cpp`、`color_ops.cpp`）

- `parse_icc`：读头（`acsp`、色彩空间、PCS）与标签表；只接受 RGB + PCS XYZ 且有三条 colorant 与三条 TRC 的配置文件。`curv` 0 项 = 恒等，1 项 = u8Fixed8 伽马（转成 `para` 函数 0），多项 = 16 位表（线性插值）；`para` 函数 0–4 按 ICC.1 公式。名字取 `desc`（v2 ASCII）或 `mluc` 第一条（UTF-16BE）。哈希是整个配置文件字节的 SHA-256。
- `write_icc`：由原色 xy、白点 xy、曲线写 v4 显示器配置文件：`desc`、`cprt`（mluc）、`wtpt` = D50、`chad`（白点到 D50 的 Bradford 矩阵）、colorant = `chad · M_rgb→xyz`、三条 TRC 共用一个 `para` 标签。内置的四个配置文件写出后再解析，所以内存里的值与文件逐位一致。
- `same_color`：哈希相同，或 colorant 差 ≤ 2e-4 且 65 个采样点的线性值差 ≤ 5e-4（Apple / HP 的 sRGB 与内置的判为相同）。`is_srgb(nullptr)` 为真（未标记按 sRGB 显示）。
- `ColorTransform`：输入每通道 256 项线性值（float），矩阵 `inv(dst.to_pcs) · src.to_pcs`，输出用 255 个阈值 `dst.linear((k + 0.5) / 255)` 二分查找，等于在编码域四舍五入、对任何单调曲线都精确；NaN → 0；alpha 为 0 的像素不变。8 位往返误差是物理的：sRGB (0,240,0) → P3 → sRGB 最多差 8（近 0 处 sRGB 斜率 12.92 放大 P3 一级的量化），所以测试对双精度参考比较而不是比往返。
- `convert_raster`：按瓦片指针去重，每个不同的瓦片只转换一次，原来共享的位置仍共享同一个新瓦片（8K 白底不会变成 1024 份）；瓦片 alpha 不变，所以 bounds 不变。
- 软校样（CMYK、LUT 型配置文件、四种意图、BPC）走 lcms2，见 §6.84；文档本身仍只接受矩阵 / TRC 配置文件。
- 日志：`profile_record` 把 ICC 字节写成十六进制（install、checkpoint 记录总写，step 记录在配置文件改变时写）；恢复时最后一个 `profile` 键生效，带快照的记录先清空它。

### 6.43 PSD 描述符、调整 / 填充图层与样式（`psd_descriptor.cpp`、`psd_layers.cpp`）

- `psd_read` 把记录字段以外的所有图层块的原始字节留在 `PsdLayer::kept`（调整、填充、效果的解释从这里按键查找；其余的回写见 §6.40），`psd_write` 写 `PsdOutLayer::blocks`（4 字节对齐）。解释都在 `psd_layers.cpp`（editor_document，因为要用 `AdjustParams` / `LayerStyle`）。
- 描述符：ID 为 `u32 长度 + 字符串`，长度 0 表示 4 字符代码；名字是带 NUL 的 UTF-16 计数。JSON 表示：浮点 = `doub`，整数 = `long`，`{_enum,_value}`、`{_unit,_value}`、带 `_class` 的对象、数组 = `VlLs`、`{_raw,_hex}` = `tdta` / `alis`。写时 4 字符的键都按代码写。
- 格式要点（与 psd-tools 1.11 的解析对过）：levl 版本 2、29 条记录（每条输入下限 / 上限、输出下限 / 上限、伽马 ×100；第 1 条是 RGB，第 2–4 条是红 / 绿 / 蓝）；curv `B is_map · u16 版本 1 · u32 通道位图`（位 0 复合、1–3 红绿蓝，曲线按位顺序排列），点是（输出, 输入），is_map = 1 时每条曲线是 256 字节的表（§6.73）；hue2 版本 2（着色开关、着色三元组、主三元组、六段 × 四个界 + 三个值）；blnc 三组 int16 加保持明度；phfl 版本 2 = 颜色空间 + 4 个 u16（版本 3 才是 XYZ，最初写反了，psd-tools 读出 None 后改正）；selc 第一条记录保留；mixr 每个输出通道 5 个 int16（R G B 黑 常数）。
- 效果：`present` 写成与 `enab` 相同（psd-tools 只认 present 为真的效果）；外发光的扩展写在 `Ckmt`（psd-tools 的 `spread` 属性读的是 `ShdN`，所以校验用 `choke`）。
- 叠加：`overlay_rasters` 每个瓦片一次生成渐变叠加和颜色叠加两个光栅（alpha = 内容 alpha × 蒙版 × 色标不透明度）；`kEffectsOverlay` 在内容之后、`kEffectsAbove` 之前；内容本身不再用重新着色的副本。

### 6.44 内容识别填充（`content_aware.cpp`）

- 工作区 = 选区边界外扩 `context`；`Level` 保存每像素 6 个浮点通道（RGBA + 两个纹理通道）、8 个特征（RGBA、1.5 × 亮度梯度、2 × 纹理通道）、洞、目标列表（补丁与洞相交的像素，按行分带的起点表 `band_start`）、可用源中心（补丁完全在洞外且在图内）、洞像素列表。
- 纹理通道（M353，PhotoCraft 对照 04 §1.3，Newson 非局部补全的做法）：只在最细层从原图算一次——每像素 `|∂L/∂x|`、`|∂L/∂y|`（中心差分，邻点碰到洞就不算），5×5 窗口里对有效值取平均（可分离盒滤波，按行并行）。粗层的纹理通道由 2×2 平均得到，不在粗层重算；洞内的纹理通道和颜色一样被扩散、投票、上采样。以前粗层的噪声纹理被平均成平坦色，粗层把平坦补丁填进洞，细层再也找不回纹理（`content_aware_keeps_noise_texture_instead_of_flat_patches`：左半噪声、右半同均值平坦，洞内标准差 0.78 → 29.4，真值约 29）。`ContentAwareParams::texture = false` 关掉。
- 金字塔：2×2 平均只取非洞像素，四个子像素都是洞才算洞；层数到洞的较长边 / 2^L < 2 × 补丁为止（只有一层时，左右两侧长进来的条纹在中间会错相，加一层后条纹测试 0 个错像素）。
- 最粗层：先扩散填洞，再“剥洋葱”：距离只用已知像素，补丁里已知像素不到三分之一的目标不参与；投票只收距离有效的补丁，所以每轮只有被有效补丁盖到的一圈洞像素变为已知，从洞边往里推进，直到填满；然后正常 EM。（M353 以前不参与的目标也以权重 0、按平均值参与投票，第一轮就把整个洞标成已知，剥洋葱实际只做了一轮。）
- PatchMatch：按 8 行一带并行，带内按目标列表正向 / 反向交替传播；随机搜索半径从工作区宽度减半，所以搜索窗口就是工作区；距离用 `bound × 补丁像素数` 提前退出（不会误拒更好的候选）；每行先算出有效列区间，8 个特征分 8 条累加道（无依赖链，可向量化），每行结束合一次比较界。
- 按目标的并行循环（随机初始化、投票权重、投票后的距离重算）按 256 个目标一块交给线程池：`ThreadPool::run_items` 每取一项做一次原子 `fetch_add`，8 万个目标逐项取时 10 个线程挤同一条缓存行（改前火焰图里 `run_items` 自身占忙碌样本的大头，投票 10 线程比单线程还慢）。输出逐字节不变（`no texture/adapt` 摘要改前改后都是 `8eafd551b87e5a4c`）。
- 投票：每个目标的权重 `exp(−d / 2σ²)` 每次投票算一次，新值先写进按洞列表排列的小缓冲区。最后一次投票取权重最大的补丁，并记下每个洞像素的源像素。
- 颜色适配（M353，`ContentAwareParams::adapt`，默认开）：最后一次投票后在梯度域重建洞内颜色。两洞像素之间的边的引导差分取前一个像素的源补丁里同方向的差分（源在原图里是连续的），洞与已知像素之间的边取当前颜色差（边界条件），解 `ΔC = div(g) − ΔF` 的修正量 C（洞外 C = 0，碰到工作区边按 Neumann）。两块来自不同位置的补丁在洞中间相接时，平移匹配会带来低频色差（光照渐变下的一条明显接缝）；梯度引导里没有这个跳变，所以接缝被摊平到整个洞上。求解：洞的外接框上红黑 SOR（ω = 1.8），粗到细级联（2×2 粗化，四个子像素都是洞的格子才是未知，右端项按子格求和；最粗层迭代 max(64, 4 × 边长) 次，其余每层 24 次）。
- 4K 测量（`editor-bench --remove`，Apple M4，10 线程，3840×2160 条纹 + 光照渐变 + 噪声的合成图，304 px 圆洞，7 次中位数，机器上同时有别的会话）：改前 204–235 ms（搜索 74–101 ms、投票 91–94 ms）；改后 133 ms（搜索 66 ms、投票 25 ms、颜色适配 16 ms），同时加了纹理通道和颜色适配。和无物体的真值比：洞内 25×25 平均色最大误差 12.5 → 6.6，边缘 6 px 带平均误差 4.05 → 3.41。火焰图：`docs/measurements/flame-remove-before.svg` / `-after.svg`（同一 13 s 循环，改前 51 次、改后 83 次；改后 `Matcher::distance` 是剩下的主要热点，约占忙碌样本的 70 %，主要是随机源补丁的缓存未命中）。旧的 800×600 测量：`docs/measurements/flame-content-aware-before.svg` / `-after.svg`（inferno 把模板名截断在 `<`，阶段耗时改用 `ContentAwareStats::search_ms / vote_ms / adapt_ms`）。
- 失败情形（M421 之前）：弯曲的强结构纹理（斑马颈部条纹）会被平滑区域（天空）填上——只做平移匹配；PS 有旋转 / 缩放适配。纹理通道减轻了“平滑补丁胜出”，但结构线的走向仍然不会被续上。M421 补上了下面的适配，与 PS 一样默认关着，由用户在工作区里打开。

#### 6.44.1 旋转、缩放、镜像与颜色适配（M421，`content_aware_match.cpp`）

`ContentAwareParams` 的 `rotation`、`scale`、`mirror`、`gain`、`bias` 任一打开时，填充改走 `TransformMatcher`；全关时仍走原来的 `Matcher`，输出逐字节不变（摘要 `8eafd551b87e5a4c` 不变，`content_aware_outputs_match_the_goldens_recorded_before_adaptation` 还钉住了移除与污点修复的输出）。金字塔层和特征计算为此搬进 `content_aware_internal.hpp`，两种匹配共用。

变换匹配把每个目标的匹配从偏移换成放置：位置、角度、缩放、是否翻转，以及由它们算出的 2×2 矩阵。源补丁按双线性取样，梯度特征按矩阵的转置转进目标坐标系，纹理特征按矩阵绝对值的转置转。一张“清距图”记录每个像素到洞或工作区边的切比雪夫距离（8 邻域两遍倒角），转过的补丁整个落在可用区域里，放置才算数。传播时邻居的放置加上“矩阵乘偏移”，不重算三角函数；随机搜索在位置半径减半的同时，按半径比例扰动角度和对数缩放，镜像在第一步翻转，每轮另外试一个取整到角度 0、缩放 1 的候选和一个全图随机放置。颜色适配的增益与偏移对每个匹配按 RGB 各通道做最小二乘，截到 `[1/gain, gain]` 与 `±bias`，投票时乘上去。

梯度域重建有两种边界。原来的引导里洞边的差分不进右端项，只把内部接缝摊平；High、Very High 和内容识别修补用 `pin_boundary`，在洞边按源补丁的步长定出 Dirichlet 值，粗化时非自由格取子格修正量的平均，所以补丁的整体颜色也向周围靠拢。修正量乘 `adapt_strength`，修补时就是 Color / 10。

质量用单元测试量，数字是洞内与真值的平均误差：

| 场景 | 关 | 开 |
|---|---|---|
| 45° 条纹，只能从竖条纹取样（Rotation Full） | 50.11 | 1.83 |
| 左右对称的屋顶，只能从左半取样（Mirror） | 24.26 | 0.79 |
| 周期 14 px 的条纹，只能从周期 19 px 取样（Scale） | 49.06 | 2.93 |
| 对比度 1.5 倍的区域（Color None、Default → High、Very High） | 20.53、24.85 | 13.06、10.87 |

开销用 `editor-bench --remove --loop remove-<设置>` 量（Apple M4，10 线程，4K 合成图里 304 px 的圆洞，`/usr/bin/time -l` 两个时长相减得每次的指令数，负载约 5）。Low、Medium、High、Scale、Mirror 五行的指令数在 Color 两档改成 `pin_boundary` 之前量，其余各行在合入前重量：

| 设置 | 指令 / 次（G） | 每次（ms） | 峰值 RSS（MB） |
|---|---|---|---|
| 默认 | 6.99 | 114 | 225 |
| Rotation Low、Medium、High | 15.45、17.07、17.60 | — | 203–229 |
| Rotation Full | 16.97 | 250 | 211 |
| Scale、Mirror | 16.61、12.01 | — | 203–229 |
| Color High、Very High | 15.11、16.47 | 200、222 | 210、209 |
| 全部打开 | 27.89 | 400 | 209 |

Full 旋转是默认的 2.4 倍指令、2.2 倍时间，在 3 倍以内；全部打开是 4 倍，超出。峰值内存不变，每个目标多出的放置和清距图相对工作区的浮点层可以忽略。第一版的 Full 是默认的 5.5 倍，火焰图（`sample` 加 `inferno-collapse-sample`）里 65 % 的忙碌样本在双线性的 `distance_as`，13 % 在双线性的投票取样，2.6 % 在 `sincosf`；精确路径因为循环上界是运行时值没有向量化，比原来的 `Matcher` 慢 3 倍。改动依次是：非精确放置的距离隔一个像素取样，精确放置（恒等与翻转）走指针，`Toned` 改成模板参数，投票内联精确取样，传播和不移动的随机搜索不再调 `place()`，增益偏移用 float 累加，最后把变换匹配最细层的轮数从 6 降到 4（误差不变），得到上表的数。最细层占 71 % 的时间。`job.cancel` 照常有效，线程池在每项之间查中断，`full_rotation_stops_when_the_job_is_cancelled` 要求 400 ms 内返回。

M428 把全部打开降到默认的 2.6 倍，输出逐字节不变：`editor-bench --remove` 的 12 种设置和 3 个修补用例的摘要、它们与真值的误差，以及上面质量表里的单元测试误差都和改前相同，另加的 6 个种子的全开试验也一样。改前的火焰图里，双线性的 `distance_as` 占 38 %，投票里的 `sample` 占 23 %，投票本身 14 %。把投票循环做两遍时指令数从 26.13 G 涨到 31.77 G，可见投票约占 22 %。改动按提交依次是：

- 非精确放置每取一个抽头就和上限比一次，以前只在每行末尾比；各分量只增不减，所以在这里被淘汰的补丁到行末也会被淘汰。精确放置仍按行比，按抽头比反而更慢。
- 最后一轮只取权重最大的补丁，以前每个重叠的补丁都要双线性取样，现在只记下胜者的目标和偏移，循环之后取一次。
- 胜者投票之后不再重算特征和距离，之后没有人读它们。
- 随机搜索把 `log(scale)` 和起点的 `log` 提到半径循环外面。
- `bilinear<6>` 和 `bilinear<8>` 改用 `transform.cpp` 里已有的 4 路浮点向量类型，前 4 路一起算，其余照旧。每一路的乘加顺序不变，构建又带 `-ffp-contract=off`，所以逐位相同。
- `distance_as` 的 8 个误差分量和三个通道的色调累加（a、b、ab、bb、aa）也放进向量，精确放置按两个向量读特征，第 4 路的翻转乘 (−1, 1, 1, 1)；和上限比时仍按原来的顺序逐个相加。

| 设置 | 改前指令 / 次（G） | 改后指令 / 次（G） | 改后是默认的几倍 |
|---|---|---|---|
| 默认 | 6.99 | 6.99 | 1.00 |
| Rotation Low | 15.48 | 10.60 | 1.52 |
| Rotation Medium | 17.09 | 11.83 | 1.69 |
| Rotation High | 17.62 | 12.20 | 1.75 |
| Rotation Full | 16.99 | 11.73 | 1.68 |
| Scale | 16.62 | 11.38 | 1.63 |
| Mirror | 12.01 | 8.90 | 1.27 |
| Color High | 15.12 | 10.37 | 1.48 |
| Color Very High | 16.47 | 11.02 | 1.58 |
| 全部打开 | 27.91 | 18.24 | 2.61 |

全部打开逐步是 27.91、27.25、26.72、26.49、26.16、21.68、18.24 G，两次向量化各省约 4 G。同一时段（负载 10–26）每次的时间：全部打开 375–600 → 375–428 ms，Full 428 → 333–375 ms，峰值 RSS 都在 209–220 MB。改后的火焰图里 `distance_as<false, true>` 34 %，投票 31 %，精确距离 11 %，`sample` 降到 5 %。原始数字和火焰图摘要在 `docs/measurements/2026-12-03_m428-instructions.txt` 和 `2026-12-03_m428-flames.txt`。试过但没有留下的：Toned 的最小二乘下界提前退出（指令更多），把 plain 均值改成按需计算（没有收益），以及细化层里把随机搜索的半径限在 16 px、取消全图随机放置。最后一种能到 19.83 G，但 4 个种子下 Rotation Full 的边带误差从 4.40 涨到 4.84–4.91，所以没有采用。

颜色适配的增益（M438）。Color High、Very High 打开时，洞里的对比度会变低：45° 条纹上洞内的标准差只剩原图的 0.87 和 0.78，正好是增益的下限 1/1.15 和 1/1.4。逐项打开适配可以看出，损失全在逐补丁的增益上，旋转、缩放、镜像都是 1.00。原来的增益是目标补丁对源补丁在所有像素上的最小二乘斜率，其中包括洞里当前的估计。估计经过上采样和投票本来就偏模糊，最小二乘又会按没对齐的补丁的相关系数把斜率再缩小，于是每一轮 EM 都选更弱的补丁，增益停在下限上。现在增益是目标补丁里已知像素（不在洞里）的标准差与源补丁对应像素的标准差之比，估计和对齐都不会把它缩小。已知像素不到三分之一的补丁不自己拟合增益，沿用候选带来的增益：传播来的候选带邻居的增益，随机搜索的候选带目标自己的，所以洞边的增益会传到洞的中间。偏移仍按整块补丁拟合。不带增益和偏移的匹配一个字节都没有变。

| 场景 | 改前 | 改后 |
|---|---|---|
| 45° 条纹全部打开，洞内标准差与原图之比 | 0.79 | 1.01 |
| 同上，洞内与原图的平均误差 | 12.80 | 3.03 |
| 对比度 1.5 倍的区域，High、Very High 的误差 | 13.06、10.87 | 7.99、3.76 |
| 4K 图六个种子，Very High 洞内细节（原图 3.29） | 2.47 | 3.42 |
| 同上，全部打开 | 2.30 | 3.30 |
| 同上，全部打开的整洞误差 | 9.72 | 6.50 |
| 同上，Very High 洞边 6 px 带的误差 | 3.29 | 3.85 |

细节是洞内每个像素与 7 × 7 均值之差的平均，`editor-bench --remove` 现在对每种设置都报告它和洞内的标准差，因为平均误差在条纹相位没对准时偏爱发灰的结果。洞边带的误差是唯一变差的一项。指令数 High 10.37 → 11.57 G，Very High 11.00 → 11.39 G，全部打开 18.23 → 17.02 G。测试 `content_aware_colour_adaptation_keeps_the_contrast_inside_the_hole` 要求两档增益下洞内的离散度都超过原图的 95 %，改前是 91 %。

#### 6.44.2 内容识别修补（M421，`content_aware_patch.cpp`）

`content_aware_patch` 把选区周围（外扩 `max(32, 边长 / 2)`）和源位置周围（外扩 `reach` 加补丁余量）读进同一张工作图，两块中间隔开补丁余量，只允许从源那一块取样。`anchor_dx`、`anchor_dy` 是拖动的偏移，每个匹配离它不超过 `reach`，最粗层直接按锚点复制再随机化。Structure 7 时 `reach = 0`，结果是源的逐像素复制；2–6 时 `reach = max(2, 边长 >> (structure − 1))`；1 时不限。单元测试里 Structure 7、Color 0 与源逐像素相同，Color 10 的接缝误差不到 Color 0 的一半，Structure 1 与 7 结果不同且接缝更小。4K 上 Structure 4、Color 0 约 158 ms，Structure 7、Color 10 约 120 ms，Structure 1、Color 5 约 276 ms（负载 37 时量）。

### 6.45 智能对象（`smart_object.cpp`、`smart_ops.cpp`）

- `Layer::smart` 是 `shared_ptr<const SmartObject>`（源图 + 投影矩阵），历史快照共享；每次改矩阵新建对象，源图的瓦片仍共享，所以 `changed_tiles` 比较源图瓦片指针，相同就不再记 `~src` 瓦片。
- `render_smart`：恒等且尺寸相同时直接返回源图（不重采样），仿射走 `transform_raster`（缩小时有加宽的滤波核），否则 `transform_raster_projective`；两者都新增了输出尺寸参数，画布尺寸变化后仍按新画布输出。
- 几何 op 的接入点：`op_layer_transform` 开头的 `transform_smart`、`translate_layer`、画布类 op 的 `remap_smart`（Crop / Canvas Size 平移、Image Size 缩放、Image Rotation 用 `rotate_point` 求出的仿射）。
- 恢复：回放时按节点列表保留瓦片时也保留 `<id>~src`（最初漏了，恢复后的源图是空的——测试发现）。

### 6.46 选择并遮住（`selection_refine.cpp`）

- 先试了 He 的彩色引导滤波：在平坦区域它退化成对输入蒙版的盒式模糊，结果在暗区里是 214 → 63 的斜坡，没有贴到图像边缘（单元测试暴露）。改成三分图 + 局部均值颜色模型：同一测试里选区从 x = 44 贴到真实边缘 x = 50（48 处 255，50 处 0）。`guided_filter` 仍作为公共函数保留。
- 每块 256 px、外扩 `2 · radius` 独立计算，可并行，内存与图像大小无关；不含未知像素的块直接跳过。（M359 起整条流水线按瓦片做，见 §6.75。）
- 已知局限：前景与背景颜色相同时边缘不动；附近其它物体的颜色会混进均值。

### 6.47 液化（`liquify.cpp`、`op_filter_liquify`）

- 页面只发位移场，不发像素：一个 1920 × 1080 文档在 1 级 mip 上是 961 × 541 个节点、4.2 MB；Worker 对每个输出像素插值位移后反向双线性取样，64 行一带并行，再整块写回。
- 预览和提交用同一个映射（节点 `i` 在 `i · W / (gw − 1)`，像素中心在四个节点正中），所以页面预览是同一结果在 mip 级别上的近似：界面实测重新读回的结果与预览只在红白硬边上不同（2 073 600 个通道值中 1 648 个差 > 2，最大 126，来自“先降采样再变形”与“先变形再降采样”的顺序差）。
- 画笔在页面上改场：向前变形 `d′(x) = d(x − w·v) − w·v`（`w` 为衰减 × 压力，位移超过 ¼ 笔刷半径时细分），旋转 / 褶皱 / 膨胀把 `v` 换成绕中心的旋转或径向缩放，重建 `d′ = d · (1 − k·w)`。衰减：半径的 `1 − density` 内为 1，外面余弦降到 0。
- 性能（`docs/measurements/2026-11-24_liquify-sample.txt`，`sample` 采样）：5600 × 4200、约 35 % 像素有位移时一次提交 58–62 ms（含 11.8 MB 位移场）；热点是变形循环本身，其次 `Raster::pixel` 逐像素查瓦片（约为前者的 ¼）和提交路径通用的日志 SHA-256。需要时可改成按瓦片缓存源指针。

### 6.48 变形（`liquify.cpp` 的 `warp_raster`、`op_layer_warp`）

- 曲面是正向定义的（源 `(u, v)` → 画布点），渲染要反向：每个输出像素用牛顿法解 `S(u, v) = p`。同一行里先用左边像素的解作初值，一般 2–3 步收敛；失败才退到固定的 10 个起点（GPU 只用这 10 个起点）。只算控制点包围盒（凸包性质保证曲面在里面）+2 px，64 行一带并行。
- 边缘：解允许落在 `[0, 1]` 外一个源像素以内，取样不截断，于是边缘像素混进框外的透明像素，得到约 1 px 的抗锯齿边（先前截断到 `[0, 1]` 时有明显锯齿）。alpha 四舍五入为 0 的像素颜色清零，和 GPU 一致。
- GPU 预览与 Worker 对照（界面里的 HUD，1920 × 1080，整层白底）：第一版 1 138 个像素差 > 1——GPU 的扭曲取样把画布外夹到边缘像素，Worker 取透明；kind 37 改成画布外取透明后，Arc / Bulge / Flag 分别只剩 46 / 69 / 9 个像素，全在曲面边界上（alpha 0–2 之差，单精度与双精度在收敛判据边上取舍不同）。
- 耗时（界面 `[perf]`）：1920 × 1080 整层一次提交 Worker 28–91 ms（第一次含新层缓存冷启动）。
- 网格（里程碑 422，`warp_grid_raster`）：`WarpGrid` 带列数、行数、源分隔 `us` / `vs` 和 `(3·cols+1) × (3·rows+1)` 的控制点格子，`warp_grid_patch` 取出第 (i, j) 块的 16 个点。1 × 1 直接交给原来的 `warp_raster`，所以旧日志和旧测试的结果逐字节不变。块按行优先的顺序试，第一个在扩展定义域（`[0, 1]` 外一个源像素以内）有解的块胜出，这和 GPU 的顺序相同。
- 网格的第一版（M422）给每块算控制点包围盒（+2 px），按 32 px 的格子建索引，像素落进包围盒就对这一块做牛顿迭代：上一个像素的解只给同一块当初值，否则从固定的 10 个起点开始。相邻块的包围盒在弯曲处大片重叠，像素要先在前一块里把 10 个起点都试完才轮到真正的块，所以 `sample` 折叠后 75 % 的样本在 `newton` 自身。当时的耗时（同下面的临时程序，负载约 3）：Wave 5 × 5 每次 245–256 ms，1 × 1 160–164 ms，Twist 30 × 30 610–618 ms。
- 候选与初值（M428）：每块的扩展定义域用 de Casteljau 截取（`restrict_cubic`）切成最多 16 × 16 片，每片边长约 32 px。一片的 16 个控制点的包围盒（+0.01 px）包含这一片曲面，像素不在任何一片的盒子里，这一块就一定没有解。片按 8 px 的格子存成一个起止数组加一个列表，像素只看自己那一格里的片。对一块，先试左边像素的解（同一块时）和 (0.5, 0.5)，与原来和 GPU 相同；不行再从像素所在各片的中心出发。某片的牛顿迭代不收敛，或收敛到定义域外不到 0.001 的地方时，在试下一块之前补上原来的 10 个起点。少了这一条，32 × 32 的 Twist 上有一个像素收敛到两块交界处定义域外 1e-5 的地方，取了下一块的解，与 GPU 差 2 级。
- 1 × 1 也建同样的片，像素不在任何片的盒子里就跳过，那里牛顿法本来就会失败，所以结果逐字节不变。两条路径都先建好框内的输出瓦片，每行直接写进瓦片，最后 `finish` 去掉全透明的瓦片，不再经过带状缓冲和 `write_pixels`。取样的四个双线性抽头落在同一块瓦片里时只查一次瓦片。
- 与 `main` 比，44 个测试网格（3840 × 2160 上 15 种样式的 5 × 5 与拟合网格、拆分、抖动和 10 个 1 × 1）里 43 个逐字节相同。故意自相交的 fold 网格有 0.037 % 的像素取了另一层，其中 8 个变透明、26 个变不透明。编辑器里 1200 × 800 棋盘加圆环图层上，Wave 5 × 5、Twist、Fisheye 的 HUD golden 都是最大差 1、`over1` 0，Flag 仍是已知的 6 个 alpha 边缘字节。
- 耗时（`editor_ops` 链进临时程序，3840 × 2160 噪声图层，Apple M4 10 线程；指令数是 `/usr/bin/time -l` 下 N = 12 与 N = 2 之差除以 10，ABBA 顺序，负载 5–26）：

| 网格 | 改前指令 / 次（G） | 改后指令 / 次（G） | 改前最快一次（ms） | 改后最快一次（ms） |
|---|---|---|---|---|
| Wave 1 × 1 | 13.76 | 7.75 | 162–183 | 75–77 |
| Wave 5 × 5 | 23.17 | 7.15 | 269–310 | 70–73 |
| Twist 30 × 30 | 53.17 | 8.68 | 694–745 | 87–105 |
| Arc 5 × 5 | 56.02 | 7.23 | 872–1401 | 71–87 |

  峰值 RSS 从 166–183 MB 降到 150–158 MB，省下的是带状缓冲。Wave 5 × 5 现在是 1 × 1 的 0.92 倍指令，以前是 1.68 倍。每一步的数字在 `docs/measurements/2026-12-03_m428-instructions.txt`。火焰图的摘要在 `docs/measurements/2026-12-03_m428-flames.txt`，SVG 只留在本地。改前 Wave 5 × 5 有 62 % 的样本在牛顿迭代（inferno 把匿名命名空间截成 `editor::`），10 % 在 `Raster::pixel`；改后牛顿迭代约 35 %，新建输出瓦片的清零（`__bzero`）24 % 和 `Raster::finish` 的扫描 14 % 看上去成了下一批热点，M438 查明这两个比例是折叠火焰图时丢样本造成的，见下一条。编辑器里同一图层提交 Twist，Worker 时间（`[perf]` 的 `workerMs`）从 104 ms 降到 40–66 ms。
- 输出瓦片的清零与扫描（M438）：`inferno-collapse-sample` 读 macOS `sample` 的调用图时，把带 `(anonymous namespace)` 的帧截成 `editor::`，并丢掉它们的大部分计数。同一份 Wave 5 × 5 的采样（10 个线程，每个 6,355 次）它只留下 1,132 个样本，留下的多是层次浅的清零和扫描栈，所以显得占 60 %。`tools/sample-folded.ts` 自己解析调用图，样本总数与采样相等，`tools/flame-native.sh` 改用它。按完整的调用图，忙碌样本里 `newton_root` 占 64.0 %，双线性取样 19.7 %，逐行回调本身 14.9 %，`__bzero` 0.6 %，`Raster::finish` 0.5 %。在 `render_rows` 里给三个阶段计时也一样：分配并清零 0.52 ms，逐行 67–71 ms，扫描 0.38 ms。试过新建瓦片不清零、只清 `[cx0, cx1) × [cy0, cy1)` 以外的部分、逐行记下每块瓦片里不透明像素的首尾以代替扫描，六个网格的摘要都不变，但指令数没有变（Wave 5 × 5 7.456 → 7.471 G），周期只少 1–2 %，没有留下。`editor-bench --warp` 在 3840 × 2160 的图层上跑六个网格（Wave 1 × 1、Wave 5 × 5、Twist 30 × 30、Arc 5 × 5、缩到 55 % 的 Wave、带透明块的图层上的 Wave），摘要包括像素和每块瓦片的有无与边界，`--loop warp-<网格> --iterations N` 给 `/usr/bin/time -l` 和 `sample` 用。下一步要省的是牛顿迭代。数字在 `docs/measurements/2026-12-04_m438.txt`。

### 6.49 智能滤镜（`smart_ops.cpp` 的 `render_smart_layer`）

- 智能对象的唯一渲染入口：源图按矩阵画到画布，再依次跑启用的滤镜（不传选区）。滤镜参数在进入文档时解析一次，渲染时复制一份，经 `scope_filter` 按这一帧补上画布相关的字段再调 `apply_filter`（§6.91）。变换、画布调整、开关、删除都只是换一个新的 `SmartObject`（共享源图瓦片）后重跑这一条链，所以没有累积误差：关掉滤镜后像素与原图逐字节相同（单元测试）。
- 每次改动都整条重算。滤镜多、图像大时开关一次就是 N 个滤镜的成本；需要时可以缓存每一级的结果（未做）。
- M429 加上每个滤镜的模式与不透明度和整个智能对象的滤镜蒙版，渲染顺序见 §6.96。
- 页面预览：滤镜对话框的 GPU 预览本来按选区混合，智能对象上改成 `whole`（合成着色器 `filterOn == 2` 时选区权重取 1），扭曲类滤镜的中心框也不再取选区，与 Worker 一致。

### 6.50 图案填充图层（`fill_layer.cpp` 的 `render_pattern`）

- 图块存成一个小 `Raster`（`FillLayerSpec::pattern`，共享指针）：改缩放时新旧规格共用同一个图块，日志只在图块指针变化时写 `"<id>~pat"` 瓦片，所以调缩放不重复记录像素。
- 渲染：图块先转成预乘浮点数组，每个画布像素按缩放反算到图块坐标后环绕取双线性。100 % 时采样点正好落在像素中心，结果与图块逐字节相同（单元测试）。
- 转换配置文件时复制一份图块再转换，再重画整层。

### 6.51 表面模糊（`filter_blur.cpp` 的 `apply_surface_blur`）

- 权重只取决于数值差，所以按 alpha 加权的每通道直方图就够了：每行滑动窗口时进出各一列（`2r+1` 次），每像素再扫 `v₀ ± 2.5·Threshold` 范围内的格子。半径 100 也不会变成每像素 4 万次读取。
- 单元测试拿同一公式的暴力窗口实现逐像素对照（0 个不同），并检查平坦区噪声减半、强边缘不动。
- 界面：1920 × 1080 云彩 + 噪声，半径 5、阈值 15，Worker 85–89 ms；HUD 对照可见的 771 290 个像素最大差 1、差 > 1 的为 0。

### 6.52 阴影 / 高光（`filter_tone.cpp`）

- 局部亮度：先把图层转成灰度图，用现有的高斯模糊（同一半径的阴影、高光只算一次），再逐像素算权重和曲线。
- 第一版用平方权重和 `1 + 2·数量` 的伽马，默认 35 % 时最暗处只从 4 提到 16，比 Photoshop 弱得多；改成缓出权重 `c(2 − c)` 和 `1 + 4·数量` 后，同一处从 16 提到 75、中间阴影 87 → 121，亮部（189、238）不变。没有 Photoshop 可对照，公式是近似。
- 页面预览走 Worker（`previewWorkerFilter`）：撤销上一次预览再提交；OK 时参数与最后一次预览相同就直接保留这一步。

### 6.53 逐笔点形状（`brush.cpp`、`stamp.ts`）

- 协议里笔点原来只有坐标；`dab_shapes` 给每个笔点四个系数（大小、流量、角度、圆度），大小和圆度只允许缩小，所以笔画范围、分块与笔点包围盒都不用改，只是每个笔点在自己的循环里换半径、硬核、流量和笔尖。
- GPU：待发笔点队列多一列 shape（与坐标并行，Smudge 截断时同步截断），印章着色器多一个绑定；全是 `[1,1,0,1]` 时走原来的分支，单元测试确认结果逐字节不变。
- 界面：大小抖动 80 %、角度抖动 100 %、圆度 30 % 笔尖、流量抖动 50 %，松手 0.4 s 与 3 s 的截图（预览与提交）在 1550 × 240 区域内逐像素相同。

### 6.54 接缝裁剪（`seam_carve.cpp`）

- 只用梯度能量（向后能量）时，平坦的物体内部能量为 0，接缝会从物体边缘切进去，留下锯齿（界面里右边的圆被切掉一条）；只用向前能量时，测试里的纯色方块会被直接压窄。现在每步代价 = 像素自身梯度 + 移除后新产生的相邻差：两个圆保持原样，云纹被压缩。
- 最初每条接缝重新算一次全图亮度、能量和动态规划，再把整张 RGBA 复制两次：1920 × 1080 缩到 1336 宽（584 条接缝）Worker 1.38 s（`[perf]` 1382 ms），100 条 240–267 ms。现在是只建一次的 `SeamCarver`（思路来自 PhotoCraft `docs/seam-carving-performance.md`、`crates/algo/src/seam.rs` 的 `Dp::update` / `cell`；输出与原实现逐字节相同）：
  - 状态：原步长上的亮度、能量、累计代价三张 float 平面，加每个像素的源列号（int）。每行有效像素从 `off[y]` 开始，共 `cw` 个。
  - 取出一条接缝：每行只移动接缝较短的一侧（左段短就把左段右移一格、`off[y]` 加一，否则右段左移），四张 4 字节平面一起移，RGBA 在搜索中不动；行之间独立，有线程池时 64 行一块并行（op 传 `c.pool`）。结束时按源列号一次取出输出像素。
  - 能量只在接缝附近重算：第 y 行 `[min(s[y−1], s[y], s[y+1]) − 1, max(…)]`。水平邻居变了的是 `s[y] − 1`、`s[y]` 两列；上下邻居换了的是 `s[y]` 与 `s[y±1]` 之间的列。
  - 代价图逐行增量更新：重算“同样的接缝附近区间 ∪ 上一行代价真的变了的区间左右各扩 1”，新值与存着的值逐位比较，只把变了的区间带到下一行。我们的转移项（向前能量）还用到上一行同列与本行左右邻居的亮度；一个格子的这些输入只有在它与上一行、与左右邻居的列对应关系被接缝打乱时才会变，而这些列都落在 `[min(s[y−1], s[y]) − 1, max(s[y−1], s[y])]` 里，已被接缝附近区间覆盖。照片类 1920 × 1080 上每条接缝约重算 10.4 万格（全图约 5 %）。
  - 回溯不存方向平面：从代价和亮度按原来的比较顺序（先正上方，再左上 `<`，再右上 `<`）重新推出来；最后一行取最左的最小值。
  - 放大时同样只建一次：取出至多一半宽度的接缝，按源列号记下被选中的原图列，再把这些列各复制一次（与原来相同）。
  - 没有采用 PhotoCraft 的降低高度的代理搜索，因为它会改变输出。
  - 测试：`test_seam_carve.cpp` 保留原实现作参考，528 个随机用例（1 × 1 到 150 × 12 / 12 × 150，噪声、平滑、大片同色（大量平局）、半透明，缩小、放大、两个方向，带与不带线程池）逐字节相同；另一个测试每取一条接缝后把增量代价图与原实现的全图动态规划逐位比较，接缝与像素也逐一比较。
  - 测量见 §7.8。
- 保护与数量（里程碑 422，`content_aware_scale`）：`SeamCarver` 多一个可选的偏置平面，像素能量加上 `k · 2048 · h / 255`，`k` 是保护值 0..255。偏置随接缝移除一起移动，所以增量更新与原来一样只碰接缝附近。保护值跟着像素走：取完宽度方向后按源列号取出留下的值，放大时被复制的列也复制保护值，高度方向在转置后的平面上做。保护肤色按 YCbCr 判定（`Cb` 77–127、`Cr` 133–173，alpha ≥ 128），与 Alpha 通道取最大值。数量 a < 100 % 时先裁到 `w + a · (目标宽 − w)`，再用双三次缩放到目标。数量 100 % 且没有保护时直接调原来的 `seam_carve`，`test_seam_carve` 的 528 个对照用例与 `bun run perf` 的摘要都不变。
- 测试：30 % 缩小后受保护的那一列像素原样保留（不保护时被裁掉）；数量 0 与双三次缩放逐字节相同，数量 50 % 介于两者之间；肤色块在保护肤色时保留；op 从通道读保护值，并拒绝未知通道与错误的参数类型。

### 6.55 操控变形（页面 `model/geometry/puppet.ts`、`puppetMesh.ts`，提交走液化）

- 没有新的 Worker 算子。页面把变形写成液化的位移场（节点 i 在 `i · W / (gw − 1)`），提交 `filter.liquify`；GPU 预览用 kind 40 对场做双线性插值，对图层做双线性取样（画布外透明，与 Warp 相同）。
- 网格（里程碑 422）：页面读图层在不超过 1024 px 的显示级别上的像素，alpha > 8 的地方算覆盖，再按扩展值用倒角距离变换外扩或内缩。三角网是覆盖区域上的方格，每格两个三角形，格子间距由浓度决定（少 120、正常 350、多 1000 个目标顶点，间距至少 4 px）。
- 权重用网格上的测地距离（每个图钉一次 Dijkstra），所以两条腿之间的缝隙要绕一大圈，拖一条腿时另一条腿基本不动。
- 三种模式都用移动最小二乘：刚性用最优旋转，正常用相似变换（允许均匀缩放），扭曲用仿射。固定角度的图钉在半径 ρ 处加四个随图钉旋转的卫星控制点，卫星的距离按 `sqrt(d² + ρ²)` 计算。
- 渲染需要反向映射：把变形后的三角形光栅化到场的节点上，用重心坐标取回源位置。网格外的节点从最近的网格节点沿用位移；沿用后的源点如果落在原内容附近（3 个取样以内），就改沿用父节点的源点，父节点也不干净时取最近的干净取样点。这样移走的内容留下透明，相邻节点的源点之间也不会穿过内容（早先直接复制源点，网格外拉出了彩色条纹）。
- 预览场 257 点，提交时 2 px 一个节点、最多 2049 点；界面上预览与提交的形状一致。

### 6.56 智能锐化与减少杂色（`filter_tone.cpp`）

- 两者都不新写卷积，而是在整画布副本上组合已有的滤镜（表面模糊、高斯、方框、动感），最后用 `run_pixel_filter` 逐像素合成，所以选区、alpha 与其他滤镜一致。

```
smart_sharpen:  layer ──(reduce_noise>0 ? surface_blur)──▶ B ──blur(remove)──▶ S
                out = B + amount · (B − S)

reduce_noise:   layer ──BT.601──▶ Y ──surface_blur──▶ unsharp ─┐
                             └──▶ Cb/Cr ──gaussian──────────────┴─▶ RGB
```

- 代价：1920×1080 上 Worker 提交约 50 ms（智能锐化，半径 1–4）与约 160 ms（减少杂色，表面模糊半径 4 占大头），dev.log 的 `workerMs`。整画布中间副本最多 4 份（约 33 MB）。

### 6.57 多色标渐变（`gradient.cpp`）

```
stops / opacity_stops ──gradient_lut──▶ 4096 × RGBA float 表 ──┐
                                                               ├─▶ coverage_row: s = lut_a(t)·opacity
t = kind_t(p) ─────────────────────────────────────────────────┤
                                                               └─▶ blend_row: C = lut_rgb(t)，源上合成
```

- 色标与不透明度色标分开采样（各自的中点），一次建表；几何（五种 t）与合成代码不变。
- 性能（`editor-bench --fill`，4096²，10 线程，15 次中位数）：两色 9.2 ms；5 个颜色 + 3 个不透明度色标最初 17.1 ms。`sample` 显示 `tile_coverage` 占比从两色的 0.16 升到 0.44：查表写在算 t 的循环里，整个循环不再向量化，混合时每像素还要三次插值查表。改成先用原来的向量化循环算 t、再单独一遍取最近表项（表从 1024 扩到 4096，误差约 0.03 级），颜色三通道一次取出：12.3 ms（−29 %），两色路径不变。剩下的差距是逐像素的表读取（gather）。
- 没有 `stops` 时走原来的两色路径：颜色先按 `mix(from, to, t)` 填进行缓冲再合成，算术与以前相同，旧 journal 重放逐字节不变；单元测试比较两色色标路径与 `from` / `to` 路径，最大差 1。

### 6.58 渐变映射的色标（`adjust.cpp`、`psd_layers.cpp`）

```
adjustment.args.stops ──parse_color_stops──▶ AdjustParams.gradient_stops ──gradient_lut──▶ Consts.gradient_table
                                                                        (shared_ptr，建一次)        │
pixel → y = (299R+587G+114B)/255000 ── idx = ⌊y·4095 + 0.5⌋ ───────────────────────────────────────┘ → RGB
页面：adjustTable(gradient_map) → 同样 4096 项 → 每图层 LUT 缓冲（a.w = 1，b.w = 基址）→ 着色器同一索引
```

- 色标解析移到 `gradient_args.cpp`（`gradient.apply` 与调整共用），排序、范围、`mid` 0.05..0.95 的规则只有一份。
- PSD：导入保留全部颜色色标与中点（以前只留两端并写进报告），Reverse 标志在导入时翻转色标与中点；导出写出全部色标。往返测试比较节点 JSON 与合成，逐字节相同。
- 预览 LUT 槽从 768 扩到 3 × 4096 个 float（48 KB），破坏性 Gradient Map 对话框的预览表放得下。

### 6.59 渐变叠加与渐变填充图层的色标（`effects.cpp`、`fill_layer.cpp`）

```
GradientOverlay {from, to, …, stops, alpha_stops} ── overlay_table ──▶ 4096 × RGBA（空 = 两色路径）
        │                                                     │
   style_args / fill_layer_args（read/write_stop_fields，sync_gradient_ends）
        │                                                     ▼
   PSD Grdn.Clrs / Trns（Lctn、Mdpn 双向）          worker: t = gradient_at(line, p) → 最近表项
                                                    GPU:    LayerMeta.grOn = 2 + LUT 基址 → 同一索引
```

- 两处共用 `GradientOverlay`；`grOn` 的含义扩成 0 关、1 两色、≥ 2 查表（表在 `lut[grOn − 2]`），图层元数据 48 个字不用加。
- 页面：`layerTree.stopsTable` 按色标 JSON 缓存表（同一数组引用，`setLayers` 用引用比较决定是否重写 LUT 缓冲）。
- 文档换配置文件（`image.convert_profile`）时，填充图层的色标颜色与两端一起转换。

### 6.60 修补工具与红眼工具（`retouch.cpp`）

```
selection m/255 ──▶ coverage S ─┐                    apply_heal（画笔覆盖率）─┐
(dx, dy, mode) ──▶ clone 偏移 ──┴─▶ heal_region（SOR 调和求解，§5 修复画笔）◀──┘
click (x, y) ──▶ 最红种子 ──▶ 8 连通增长（阈值随瞳孔大小）──▶ 3×3 羽化 ──▶ 向暗灰混合
```

- `heal_region` 从 `apply_heal` 里抽出来（覆盖率数组 + 偏移），修复画笔与修补工具共用一份求解；修复相关的旧测试不变。
- 收敛：原来内部从边界均值开始、SOR 每次扫描的改动小于 0.2/255 就停，大区域会过早停下。新测试（线性渐变目标、平坦源，调和解应恰好重现渐变）在 256² 选区上误差 25 级。改成由粗到细的起点（半分辨率网格上同一求解，递归到 24 px，双线性插值回来再 SOR）后误差 1 级；修复画笔也走这条路。
- 代价（`editor-bench --fill`，4096² 噪声层，5 次中位数）：64² 7.1 ms、256² 19.8 ms、512² 41.7 ms（过早停止时是 4.2 / 10.6 / 23.4 ms，但结果不对）。

### 6.61 铅笔与颜色替换（`brush.cpp`、`brush_replace.cpp`）

```
pencil:        dab_row(inner = 1, den = 1) → 覆盖率 0 / 1 → 普通画笔合成
color_replace: 原像素 ──逐笔触点──▶ 取样色（连续 / 一次 / 色板）──▶ 容差匹配 ──(连续: 从中心 8 连通)──▶ match
               dab_row × match → keep *= (1 − a) ──▶ S = (1 − keep)·opacity·选区 ──▶ mix(base, W3C 色相/饱和度/颜色/明度, S)
```

- 铅笔只改 `inner`/`den`，所以笔尖角度、圆度、形状动态照常；遮罩路径共用同一个 job 设置。
- W3C 非分离混合（SetLum / ClipColor / SetSat）只在这个文件里实现，图层混合模式里还没有这四种。

### 6.62 彩色半调与油画（`filter_art.cpp`）

```
color_halftone: 通道 c ──box mean(r/2)──▶ 旋转网格 (θc, 2r) ──3×3 邻近网点──▶ 最大覆盖率（抗锯齿）
oil_paint:      高斯(清洁度) ──▶ R,G,B,L,L² 的 box mean（一次）──▶ 四个象限取方差最小 ──▶ + 光照(∇L · 光向 · 闪亮)
```

- Kuwahara 的四个象限是同一个盒滤波在四个偏移处取样，所以五个浮点平面各做一次可分离盒滤波，每像素 O(1)；内存是每像素 20 字节的浮点平面（1920×1080 约 41 MB）。

### 6.63 内容识别填充的细层起点（`content_aware.cpp`）

```
粗层填好 ──(2×2 父像素)──▶ 细层洞内像素的起点 ──▶ 沿用粗层匹配 ──▶ 投票（权重全下溢时取平均）──▶ 搜索 ...
```

- 以前细层的洞内还是原来的内容：洞里有大块饱和物体时，所有候选距离都很大，投票权重 `exp(−d / 2σ²)` 下溢为 0，这些像素一直不更新，后续搜索去匹配物体的亮度，结果是一块平的深灰。新测试（260 px 洞里 120 px 红圆）在旧代码上失败（中心 G ≤ 90），修正后通过。

### 6.64 16 位/通道：低字节平面（`ops/deep_ops.cpp`）

16 位文档的每个图层 = 原来的 8 位栅格（高字节，显示、`layer.read` 和所有 8 位算子照旧只看它）+ 一张同尺寸的低字节栅格 `Layer::low`（画布外部分 `low_outside`），都是普通的 256² RGBA8 瓦片，写时复制、日志、恢复全部复用。16 位值 = hi · 256 + lo；8 位文档没有低字节平面（零成本）。

| 规则 | 位置 | 说明 |
|---|---|---|
| 8 → 16 | `op_image_mode` | `low = raster`：共享瓦片指针，等于 hi · 257，零拷贝 |
| 16 → 8 | `op_image_mode` / `round_raster` | 只处理 lo ≠ hi 的瓦片，hi = (v + 128) / 257，丢掉低字节平面 |
| 每个操作之后 | `registry.cpp` → `reconcile_low` | 高字节瓦片变了而低字节瓦片仍与操作前共享时，逐样本定低字节：高字节变了的样本 `lo := hi`（这个操作在那里只有 8 位精度），高字节没变的样本保留原来的低字节（原来为空瓦片时按 lo = hi）；结果处处等于高字节时共享高字节瓦片的指针，处处等于原来时保留原指针。瓦片在线程池里并行算。新建图层、尺寸不符的平面整张重建；画布外部分在框不变时同样逐样本，框变了时整张 `lo := hi`（里程碑 441 之前整块瓦片都是 `lo := hi`，写一个像素会改掉同一瓦片里 65535 个样本的低字节） |
| 16 位填充、清除、通过拷贝 / 剪切的图层 | `fill_over_deep`、`clear_pixels_deep`、`copy_masked_deep`（`raster_ops.cpp`），`paint_ops.cpp` `fill.apply` / `pixels.clear`、`layer_ops.cpp` `op_layer_via_copy` | 在 (hi · 256 + lo) / 65535 的浮点上按正常模式合成（羽化选区的覆盖率乘进源的 alpha），量化到 16 位（`v · 65535 + 0.5`）写回两张平面；清除把 alpha16 乘 1 − 覆盖率，颜色样本不动；通过拷贝 / 剪切把两张平面都按选区复制。锁定透明像素的填充仍走 8 位路径 |
| 只写某些分量的 8 位算子 | `keep_components` / `keep_gray`（`deep_ops.cpp`） | 只改一个通道（`channel` 附加参数）或灰度文档时，被还原的分量同时还原高、低字节；低字节瓦片为空时先复制高字节瓦片再写，结束时低字节瓦片处处等于高字节就放回空瓦片 |
| 与像素值无关的几何 | `low_twin_op` / `run_low_twin` | `layer.translate`、`canvas.resize`、`canvas.crop`、`image.rotate`（非任意角度）先在“影子状态”（图层栅格换成低字节平面）上再跑一遍，结果装回 `low`，所以移动、画布大小、裁剪、旋转 90° / 翻转保持 16 位精度。修整与显示全部（M448）先在真实状态上测出框（`trim_canvas`、`reveal_canvas` 的 `measure` 参数），影子状态用同一个框，所以低字节平面不会因为自身的透明度测出另一个框。重采样类操作（图像大小、任意角度旋转、透视裁剪）改变了栅格尺寸，仍按上面“每个操作之后”一行整张 `lo := hi`（[precision.md](precision.md) §3.6） |
| 16 位调整 | `apply_adjustment_deep`（`adjust.cpp`） | 输入取 (hi · 256 + lo) / 65535 的浮点；曲线在 256 项表间线性插值（有通道曲线时先插通道表，得到的浮点再插复合表），逐通道色阶两次浮点公式，色相饱和度的色彩范围 / 着色、黑白色调同 8 位公式，色阶 / 亮度对比度 / 曝光 / 反相 / 去色 / 色相饱和度直接用浮点公式，色调分离、阈值和其余逐像素类型取最近的 8 位输入；结果按选区覆盖率混合后量化到 16 位写回两张平面 |
| 空瓦片约定 | `write_plane`（`raster_ops.cpp`） | 低字节平面里“空瓦片”表示“与高字节相同”，所以写低字节时不能用会把全 0 瓦片丢掉的 `write_pixels`；恢复时缺失的低字节瓦片按 lo = hi 补 |
| 持久化 | `document.cpp` / `recovery.cpp`，`persistence.cpp` `maybe_checkpoint` | 日志键 `<id>~lo`、`<id>~loout`，快照与步骤记录带 `bit_depth`；恢复重建两张平面。压缩日志的条件（包文件大于存活数据的 3 倍）里存活数据同时算高、低两张平面的瓦片（按指针去重）；以前只算高字节，16 位文档每次整幅提交都触发一次压缩 |
| 16 位合成 | `composite.cpp`（`composite_region_deep`）、`layer_tree.cpp composite_program`、`AdjustMap::apply_deep` | 合成器本来就在浮点里累积，所以没有第二个合成器：`CompositeLayer::low` 存在时按 (hi·256+lo)/65535 读图层（低字节瓦片为空时读高字节，等于 lo = hi），调整图层用浮点输入的目标函数，输出量化到 16 位（每像素 8 字节：RGBA 高字节 + RGBA 低字节）。用于 16 位 PNG 导出、PSD 合成图（16 位“垫白”）、合并图层 / 盖印（`flatten` 同时写两张平面）。向下合并（`layer.merge_down`）不走这条路径，它用 `merge_onto` 在高字节上按 8 位混合。8 位导出与原尺寸读回走 8 位路径，同样按 (hi·256+lo)/65535 读两张平面，最后舍入到 8 位（M448 以前只读高字节，即截断，最大误差 1.53–1.75 LSB8，现在 0.500 LSB8）；缩略图与缩小的读回（`level > 0`）仍只读高字节，属于预览 |
| PSD | `psd_read.cpp` / `psd_write.cpp` | 16 位样本精确拆成高 / 低字节；导出时 `build_line` 生成大端 16 位行（图层来自两张平面，蒙版 / Alpha 通道来自 8 位源，按 v · 257）。打开与保存报告都写明蒙版与 Alpha 通道只有 8 位（M448） |
| TIFF | `tiff_read.cpp` `decode_tiff` 的 `low_sink`、`raster_formats.cpp` `encode_tiff_rgba` 的 `depth` | 16 位 RGB(A) 与灰度(+alpha) 读出两张平面（大小端都认，关联 alpha 在 16 位上反预乘），打开 16 位文档；调色板图仍为 8 位。导出与 PNG 同一条件下写 16 位小端样本 |
| 打开时转换配置文件 | `kernel.cpp` `adopt_profile` | 转换在 8 位上算，16 位文档的低字节平面换成高字节（以前保留转换前的低字节，颜色错位），打开报告写 `colors converted to sRGB at 8 bits per channel` |

导出：PNG、TIFF、PNM 与 Raw 的 16 位只在不缩放、不垫底色、不转 sRGB 时写出，其余情况和 JPEG、WebP、GIF 等 8 位格式一样写 8 位，导出报告的 `degraded` 写明 `16 bits per channel saved as 8 (…)` 和原因，页面的兼容性对话框显示它。

代价：16 位文档内存约为 8 位的两倍（与 Photoshop 相同）。只跑在 8 位上的算子（画笔、多数滤镜、自由变换、图像大小、转换为配置文件等 44 个 op；高斯与方框模糊、向下合并、渐隐自 M452 起按 16 位或 Float32 计算，§6.112）在它们改了高字节的样本上降为 8 位精度，没改到的样本保持 16 位。蒙版、Alpha 通道、选区和图层样式的效果栅格是 8 位，屏幕显示按 8 位合成。每个 op 的输入、计算、中间与输出精度见 [precision.md](precision.md) §3。

**写入范围（里程碑 441）。** 规则是：一个操作没有写到的样本，16 位值逐位不变。`tests/document/test_deep_write_mask.cpp` 用 512² 的 RGB16 与半透明 RGBA16 图像（每个样本的低字节都与高字节不同）检查单个像素、跨四块瓦片的 2 × 2、高字节相同而低字节不同、半透明颜色、羽化选区的填充与清除、矩形选区里的添加杂色（8 位算子）、只填红通道、通过拷贝与剪切，每种都在撤销、重做、日志恢复后再比一遍，并解码 16 位 PNG 导出。`tools/deep-check.py` 用自己的 PNG 解码和 psd-tools 读导出的 PNG 与 PSD，独立再查一遍（`~/.cache/dopame/psd-venv/bin/python tools/deep-check.py native/build/editor-worker`）。

**float64 参考（里程碑 448）。** `tests/document/test_precision_reference.cpp` 用 `tests/support/precision_ref.hpp` 的种子图（每个样本的低字节都与高字节不同，并含 0、1、255、256、32767、32768、65280、65535 等边界值）和 4096 级的色带，把 Worker 的结果与测试里用双精度写的公式逐样本比较，误差按 LSB16 或 LSB8 给出最大值、均值、偏差与均方根。覆盖 16 位合成的六种混合模式（最大 0.51 LSB16）、8 位出口的舍入（最大 0.500 LSB8）、反相与色阶（0 与 0.505 LSB16，色带保住 3856 级中的全部）、合并图层（0.508 LSB16）、16 → 8 位转换（0.498 LSB8）、TIFF 往返（逐位相等）以及打开与保存报告的降位声明。

### 6.65 绘画对称与喷枪（页面 `paint/symmetry.ts`、`gestures/paint.ts`；Worker 只改 `paint_ops.cpp` 的校验）

- 对称完全在页面上做：每个笔点（散布、形状动态之后）按对称方式复制成 n 份，一起进 GPU 预览和同一个 `stroke.apply`。所以一笔仍是一个事务、一步历史；各份之间按同一笔的 `keep` 相乘，重叠处不会叠出双倍不透明度（与 Photoshop 一样）。
- 复制只有两种：绕中心旋转 φ，或沿过中心、方向角 α 的轴反射。笔尖的像素函数是 `shape(R(θ)·Δ)`（`u = Δx cos θ − Δy sin θ`，`v = Δx sin θ + Δy cos θ`），θ = 样式角 σ + 逐笔点角 δ。旋转后的笔点是 `shape(R(θ)R(−φ)Δ)`，所以 δ' = δ − φ。反射矩阵 F = R(2α)·D（D = diag(1, −1)），`R(θ)F = D·R(−θ − 2α)`，所以 δ' = −2σ − δ − 2α，并且要把 v 取反。v 取反用负的圆度表示：Worker 的 `tip_with` 和印章着色器都按 `1 / roundness` 乘 v，负号直接把取样笔尖上下翻转；圆形和椭圆笔尖只用 v²，结果逐字节不变（测试 `brush_mirrored_dab_flips_a_sampled_tip_and_leaves_ellipses_alone`）。协议因此允许 `dab_shapes` 的圆度取 −1..−0.01。
- 笔尖是圆的（且没有取样笔尖）时不需要逐笔点形状，只发坐标；有角度 / 圆度或取样笔尖时，没有形状动态也给每份补 `[1, 1, δ', ±1]`。
- 方式：垂直、水平、双轴、对角线（“/” 方向）、径向（n 份旋转，2–12）、曼陀罗（n 份旋转 + n 条镜像轴，共 2n 份）。中心默认在画布中央，存为画布宽高的比例（换文档仍在中央）；画布上拖中心点移动，靠近中线 6 屏幕像素内吸附，Shift 关闭吸附。设置是全局的，适用于画笔、铅笔、橡皮（Photoshop 同样只对这几个工具）。
- 笔尖翻转（里程碑 245）用同一个负圆度：在笔尖坐标里水平翻转 u → −u 等于 `D·R(θ + 180°)`，所以 Flip X = 角度 +180° 且圆度取负，Flip Y = 只把圆度取负，两个都开 = 只转 180°。在 `DabShaper` 里按笔点算；Flip X / Y Jitter 只在形状动态开启时每个笔点 50 % 概率翻转，且只有开了抖动才取随机数，原有笔刷的随机序列不变。
- 没做：Photoshop 的波浪、圆形、螺旋、平行线（基于路径）；对称路径不进“路径”面板，也不能自由变换（只能移中心、设角度）。
- 喷枪（Build-up）：按住不动时每 40 ms 在最后的笔点位置补一个笔点（`DabPath.hold`，带当前笔压 / 倾斜），照常经过散布、形状动态和对称，所以散布笔刷按住会持续喷洒。流量 12 % 的单击约 12 % 覆盖，按住 1.5 s 接近满覆盖。只是更多笔点，Worker 不变；预览与提交 golden 差 1。适用于画笔、仿制 / 图案图章、历史记录画笔、减淡 / 加深 / 海绵、画笔模式的橡皮（与 Photoshop 的喷枪按钮相同）。

### 6.66 双重画笔（`brush.cpp` `process_tile`、`stamp.ts`）

- 模型：主笔点照常累积成覆盖 a（`keep` 行缓冲），双重笔点（自己的大小、间距、散布、数量，流量 1）在同一瓦片的第二个行缓冲里累积成 b，然后逐像素 `a ← combine(a, b)`，再走原来的不透明度、选区、混合。所有模式在 a = 0 处都得 0，所以只需处理主笔点覆盖到的 `cover` 区域；双重笔点不分箱，每个瓦片遍历全部双重笔点的包围盒（数量是主笔点的一两倍，开销可忽略）。
- 实测（`editor-bench`，Apple M4，10 线程，2048²，2000 个 100 px 主笔点）：`apply_stroke` 6.38 ms → 加 4000 个 15 px 双重笔点 6.59 ms（中位数，5 次）。
- GPU：不改合成 / 烘焙 / 蒙版烘焙读取笔迹的方式。笔迹缓冲旁边按同样的页表多开两个平面 `acc`（主覆盖）和 `dual`（双重覆盖），第一次用双重画笔时创建，之后随笔迹缓冲一起扩容、清页。印章着色器两种模式：主笔点在 `acc` 上累积，双重笔点（第二次派发，自己的 uniform / 笔点 / 形状 / 笔尖缓冲，标志位 8）在 `dual` 上累积；两种都把 `combine(acc, dual)` 写进原来的 mask。哪一侧后到都重算，所以结果与先后无关。不用双重画笔时这两个绑定是 16 字节的占位缓冲（两个可写绑定不能是同一个缓冲）。
- 硬混合没做：它是阈值，GPU 与 Worker 的浮点差会让个别像素在 0 与 1 之间跳，golden 无法保证 ≤ 1。画笔设置预览只按正片叠底近似（画布上的预览与提交是精确的）。

### 6.67 逐笔尖颜色（`brush.cpp` `process_tile`、`stamp.ts`、`composite.ts`、`bake.ts`）

- 笔迹缓冲原来只有覆盖率，颜色在混合时统一用 `color`。逐笔尖颜色时每个瓦片多一个 RGB 行缓冲：每个笔点画完后，覆盖从 1 − k₀ 变成 1 − k₁ 的像素，按“盖在已有颜料上”更新颜色（有效 alpha t = (k₀ − k₁) / k₀），所以与每笔点不透明度上限、双重画笔都兼容；混合时每个像素用自己的颜色。
- GPU：每个笔点的颜色放在形状条目第二个 `vec4` 的 `.yzw`（原来只用了 `.x`），不加新的笔点缓冲；笔迹缓冲旁边加一个颜色平面（3 个 float / 像素，页表同上），印章着色器更新它，合成与烘焙在开关打开时按像素读颜色。
- 印章着色器因此用到 9 个存储缓冲，超过 WebGPU 默认的每阶段 8 个。设备创建时按适配器能力申请（最多 12），适配器不足 9 个时 GPU 引擎不创建，页面退回 CPU 显示（里程碑 11）。没申请时管线无效但不报错，笔迹预览与本地烘焙都是空的，golden 立刻变成 255，这是定位方法。
- 页面变量遮蔽踩过一次：`addDabs` 里给颜色起名 `r`，遮住了外层的笔点半径 `r`，笔迹矩形缩成 1 像素宽，GPU 只盖了一条线（golden 255，截图中途可见）。

### 6.68 27 种混合模式、特殊八种的 Fill、溶解（`blend.hpp`、`composite.cpp`、`common.ts`）

- **一个分派点**：`dispatch_blend(mode, f)` 把运行时的 `BlendMode` 变成 `BlendTag<M>`，`select_merge` / `select_composite` / `composite_pixel` / `blend_channel` 都经过它，加模式只改枚举、名字表和 `blend_channel_t` / `blend_pixel_t`。枚举顺序就是 `capabilities.list` 的 `blend_modes` 顺序与 GPU 的模式序号（原有 13 种 0–12 不变，新模式 13–26 追加在后），`tools/check-ops.ts` 对照 `BLEND_INDEX`。
- **可分离与不可分离**：`blend_separable(M)` 为假的六种（深色 / 浅色、色相、饱和度、颜色、明度）按整像素算 `blend_pixel_t`。`composite_row` 对它们和“特殊八种且 Fill < 1”走逐像素的 `composite_pixel_t`，其余模式仍走原来按通道、可向量化的循环，所以老模式的结果逐位不变。`SetSat` 不排序：`max > min ? (C − min) · s / (max − min) : 0` 逐通道，与 W3C 的排序写法在并列时也相等，GPU 写法完全相同。
- **Photoshop 偏差**（参照 PhotoCraft `crates/compose/src/psblend.rs` 的描述按 W3C 重写，未搬代码）：亮光（vivid light）源的极值优先（`Cs = 0` 得 0、`Cs = 1` 得 1，即使背景是白 / 黑）；实色混合按“背景优先”的亮光取阈值，等价为 `Cb ≤ E → 0`、`Cb ≥ 1 − E → 1`、否则 `Cb + Cs ≥ 1 − 1e-5`（不再做除法，CPU 与 GPU 在 `Cb + Cs = 1` 处不会翻转）；颜色加深 / 减淡的端点用 `E = 1e-4`（累加器里本应为 1 的值可能差一个舍入，GPU 与 CPU 的舍入又不同，直接比较 `== 1` 会翻 255 级）。
- **Fill**：`CompositeLayer::fill` 只在特殊八种且 Fill < 1 时不为 1（`composite_program` 设），其余模式照旧把 Fill 乘进不透明度（与原来逐位相同）。`composite_span` 对非特殊模式再把 `fill` 折进 `opacity`；特殊模式由 `composite_fill_pixel_t` 按 protocol §6 的公式算：覆盖率 `o = A · opacity` 作用于背景上，`t = o · fill` 作用于透明处，源色拉向中性色后满强度混合。合并（`layer.merge_down` 等）经 `merge_onto(…, fill)` 同样处理。剪贴组的基底层现在以 Normal 画进隔离组（页面一直如此；对溶解以外的模式结果相同）。
- **深色 / 浅色的并列**：8 位颜色的亮度经常精确相等（0.3 · 66 = 0.11 · 180），GPU 与 CPU 的舍入不同，直接比 `Lum(Cs) < Lum(Cb)` 会让个别像素在两种颜色间翻转（实测 golden 差 180）。改为比较 `Lum(Cs − Cb)` 与 ±1e-5，相等时两边都保留背景。
- **溶解**：噪声用画笔噪声的哈希（`coord_hash`，`brush_internal.hpp` 的 `noised` 也改用它），取低 16 位加 ½ 再除以 65536，像素在 `noise(x, y) < as` 时以 Normal、覆盖率 1 画上，否则不画。坐标是文档坐标（合成输出像素；画笔 / 渐变 / 油漆桶是图层栅格坐标），与瓦片划分、8 / 16 位无关。油漆桶在溶解模式下不再共享整块瓦片的结果、也不走 `OverMemo` 的上一像素缓存。顺带修了油漆桶：不透明颜色 + 非 Normal 模式时，部分填充的瓦片原来直接拷贝颜色（`select_row`），现在也走混合。
- **PSD**：图层记录的模式键补全 27 个（`psd_document.cpp` `kBlendKeys`），图层效果描述符的 `BlnM` 枚举同样补全（`psd_layers.cpp` `kBlendEnums`）；键值与 PhotoCraft `effects_map.rs` / psd-tools 的表一致。
- **测试**：`every_blend_mode_matches_the_w3c_reference_at_8_and_16_bits`（26 种模式 × 216 组背景 / 源 / alpha × 不透明度 1 与 0.7，8 位与 16 位，对照测试里独立写的 double 参考，差 ≤ 1）、`special_eight_fill_pulls_the_source_toward_neutral_instead_of_coverage`（八种 × Fill 50 % × 不透明度 1 / 0.6，8 / 16 位；并验证 Fill 50 % 与不透明度 50 % 不同、透明处 Fill 仍是覆盖率；Multiply 与柔光的 Fill 仍等于覆盖率）、`dissolve_is_a_deterministic_function_of_document_coordinates`（逐像素等于噪声判定，分块合成逐字节相同，16 位的高字节与 8 位相同）、`psd_round_trips_every_blend_mode_key`（27 个键写出、读回模式名一致、无降级报告）。

### 6.69 逐通道曲线 / 色阶、色相饱和度的色彩范围与着色、黑白色调（`adjust.cpp`、`adjust_args.cpp`、`psd_layers.cpp`）

| 部分 | 做法 |
|---|---|
| 参数 | `AdjustParams` 加 `curves[3]`（`ChannelCurve{on, lut, points}`）、`channel_levels[3]`（`LevelsRecord`）、`colorize`、`ranges[6]`（`HueRange{hue, saturation, lightness, bounds[4]}`，缺省 = Photoshop 的六段范围）、`tint` + `tint_color`。线格式见 protocol §5.7；快照只列非恒等的通道记录、非缺省的范围、开着的色调 |
| 8 位查表 | 曲线、色阶的 `build_lut` 建三张平面（每通道一张，`channel_step = 256²`），`lut_row` 按通道取表；其余 LUT 类型 `channel_step = 0`，与原来逐字节相同。调整图层的 `AdjustMap` 表也是 3 × 256 |
| 色彩范围 | `hue_range_consts` 把四个整数界（0..359）换成 `a, B, C, D`（相对 `a` 取模 360），`range_weight` 是梯形；`hue_sat_full`：没有范围编辑时直接调用原来的 `hue_saturation`（结果逐位不变）；有时按原像素色相累加 `dh / dS / dL`，`h' = h + H + dh` 用 `floor` 回绕，饱和度 `clamp(S + dS, −1, 1)`，主明度后再把各通道往最大（dL > 0）或最小通道移 `min(|dL|, 1)`。WGSL `hueSatRanges` 同序，六段范围每段 7 个 float 走 LUT 缓冲区 |
| 着色 | `rgb_of(hue mod 360, min(|sat|/100, 1), lighten(l, L))`，范围忽略 |
| 黑白色调 | 灰度 `g` 之后 `tint_grey`：SetLum（0.3/0.59/0.11）+ ClipColor，再钳制；WGSL `bwTint` 同序，色调颜色（/255）走 LUT 缓冲区 |
| 灰度目标 | 蒙版、Alpha 通道上的 `adjust.apply` 用 `composite_channel_only`（去掉通道曲线 / 色阶记录）再按 §6.13 的灰度路径求值 |
| PSD | `levl` 的第 2–4 条记录读写为红 / 绿 / 蓝记录；`curv` 版本 1 按通道位图依次读写复合 + R/G/B 曲线（`Crv ` 附加段写同样的曲线与通道号；版本 4 头仍只读第一条）；`hue2` 读写着色开关、着色三元组（着色时代替主三元组）、六段范围的四个界与三个值；`blwh` 读写 `useTint` / `tintColor`。这些不再记降级 |

测试：`test_adjust_channels.cpp`（已知值：逐通道曲线 / 色阶先通道后复合、范围在边界处的权重与六段权重和为 1、范围的色相 / 饱和度 / 明度、着色、色调；8 位查表与逐像素公式、`AdjustMap` 逐位相同；16 位低字节平面结果与 8 位结果差 ≤ 1，另检查曲线插值与逐通道 γ 的 16 位精确值）；`test_adjust_matrix.cpp`（一个参数化测试：5 种调整 × 图层 / 调整图层 / 蒙版 / Alpha 通道 × 8 / 16 位 = 40 个组合，与逐像素公式（灰度目标用复合通道）最大差 ≤ 1）；`test_psd_layers.cpp` 的往返用例加了逐通道色阶 / 曲线、色彩范围、着色与色调，往返后快照 JSON 与合成逐字节相同。

### 6.70 历史的字节预算与导入接收（`history_memory.cpp`、`history.cpp`、`kernel.cpp`）

**字节账**（`measure_history`）。每个 `DocState` 都只是瓦片指针网格，同一块瓦片会同时出现在当前状态、几条历史的 `before` / `after` 与快照里，所以不能按 `use_count == 1` 数（相邻两条历史的 `after` / `before` 是同一组指针的两份拷贝，`use_count` 永远大于 1）。做法是按“新到旧”的顺序走一遍，每块瓦片归第一个碰到它的持有者：

```
当前状态 → 快照（按序）→ 预览停放的 redo 分支 → history[n-1].after, .before → … → history[0].after, .before
   │            │                 │                          │
document_bytes snapshot_bytes   parked                  entries[i]（第 i 条独占）
```

- 去重用一个 `unordered_set<const void *>`（瓦片、`Mask` 对象、画布外像素、效果缓存、智能对象都按指针记一次）。`Tile` 记 256 KiB，`MaskTile` 记 `sizeof(MaskTile)`（64 KiB + 头）；空指针（全透明 / 蒙版缺省值）记 0；整层填充共享的那一块只记一次，共享的全 255 蒙版瓦片也只记一次。
- 捷径：走到一个状态时，每个图层先和**上一个走过的状态**里同 id 的图层逐槽比较指针，相同的槽直接跳过（它一定已经入集合），所以没改过的图层只花一次指针比较，不做哈希。`Mask` 对象指针相同直接跳过整张。
- `entries[i]` 的含义：只有第 0..i 条历史都丢掉时才会被释放的字节，所以丢掉最老的 k 条释放 `Σ entries[0..k)`，`drop_for_budget` 从最老的开始累减到不超预算为止。`history_bytes = parked + Σ entries`。
- 代价（§7.10）：2048² 上 1000 步约 0.2–2.3 ms，8192² 上 300 步 1.8 ms（`history.list` 整个请求，含 JSON）。

**裁剪**（`trim_history`，每次 commit 安装新状态之后、`history.configure` 改上限之后）：

1. 步数：超过 `limit` 的最老步（最多丢到 cursor，与 M227 相同）。
2. 字节：`history_bytes` 超过预算时再多丢，但只丢撤销步、并且**保留最新的一步**（cursor − 1 封顶），redo 分支不按字节丢。预览打开时页面依赖顶上那一步是预览，所以这条也保证了预览不会被丢。
3. 预算：文档自己的（`history.configure {document_id, budget_bytes}`）> 全局（`{budget_bytes}`，页面首选项）> 自动 = 物理内存 / 8，夹在 256 MiB..8 GiB，内存未知时 1 GiB（16 GiB 的 M4 上是 2 GiB）。用 1/8 而不是研究里“70 % − 当前占用”的动态值：动态值会随别的文档变化，同一份历史忽长忽短，也没法在面板上给出一个稳定的“X / Y”。
4. 测量本身分配内存；`finish_commit` 在 journal 之后不能抛，所以 `bad_alloc` 时这一步只按步数裁剪。

**快照与历史记录画笔的源**：

- 快照是独立的 `DocState` 拷贝，不在 `history` 里，裁剪永远不碰；它们独占的字节单独报 `snapshot_bytes`，不占历史预算。
- 历史记录画笔的源由页面告诉 Worker（`history.configure {document_id, source_step | source_snapshot}`；页面打开文档时把源设在第 0 步，用户在面板里点哪一行就发哪一行）。裁剪要丢掉源所在的那一步时，先把那个状态复制成名为 `History Brush Source` 的快照（只多占没有别人持有的瓦片），源改指这个快照，然后照常丢；快照已满 64 个时源那一步保留，裁剪停在它前面（上限因此可能被超过，`history.list.memory` 如实显示）。`history.purge` 用同一条规则；源在当前状态上时清空后变成第 0 步。提交丢弃 redo 分支时，如果源在那个分支里，源回到第 0 步（与页面原来的规则一致）。
- 所以“源被悄悄换成另一个状态”的情况只剩一种：页面从没设过源（Worker 不知道，比如 bench 和 agent 直接调用），这时 `source_step: 0` 就是“最老的仍保留的状态”。

**与 journal 一致**：WAL 只记录状态的变化（commit / undo / redo 的瓦片摘要），检查点只写当前状态（§6.28、§6.39），恢复不恢复撤销历史（protocol §7），所以历史条目在内存里被丢掉不需要写任何记录，恢复的结果也不变；被丢的瓦片如果还在瓦片包里，下一次检查点压缩时自然被去掉。

**导入接收**（`Kernel::admit`）：

- 可用 = 进程预算 − 当前占用。进程预算 = 物理内存的 70 %（研究里 PhotoCraft 的缺省；未知时按 4 GiB 算），当前占用 = `phys_footprint`（与 `footprint` 工具同一个数，含被压缩的页）。不看系统剩余内存：macOS 把文件缓存记成 inactive，压缩器与动态交换会腾地方，系统剩余忽高忽低；进程自己的占用是稳定、可复现的量。
- 估算（解码前，只读文件头）：平面图像 = 瓦片网格字节（16 位 PNG ×2，EXIF 方向需要旋转时再 ×2，因为旋转时新旧两份都在）+ 解码工作区（非隔行 PNG 按行流式解码为 0，其他是 `w·h·4`，GIF 再加 `w·h·8`）；PSD = 每条图层记录矩形的瓦片网格（16 位 ×2），没有图层时用画布的瓦片网格；图层通道和合并图按条带直接解码进瓦片（§6.82），不再计 `w·h·4` 解码缓冲（里程碑 369 之前 `read_psd` 先把所有图层解成整块 RGBA 再建瓦片，两份同时存在，估算因此加了这一项）。图层记录读不了（截断、未知结构）时只按画布估，`estimate: "canvas_only"`，消息里写明。
- 位置：`open_flat`（`document.open` 的平面格式与 `document.open_png`，在 `check_canvas` 之后）、`stage_open_asset` 的 PSD 分支（在 `read_psd` 之前）、`begin_commit` / `validate`（事务里所有 `image.place` 的估算相加）。拒绝时什么都没解码、没分配，文档与 revision 不变。
- 错误：`MemoryRefusal`（`Error` 的子类，`OUT_OF_BUDGET`），服务层在 `absorb` 里先于 `Error` 捕获，写 `error.details`；页面把消息原样显示在拒绝提示里。

测试：`test_history_memory.cpp`（手工构造的文档：共享瓦片、同一块瓦片在两个槽位、与当前状态共享的瓦片、整层共享的白瓦片都只记一次；快照接管独占瓦片；预算 2.5 块时 5 次提交丢掉最老 3 条、留下的是最新两条且能撤销到第 3 次的颜色；预算 1 字节时最新一步保留、redo 步不丢；`history.purge` 报告释放 3 块；源在第 0 步时裁剪生成 `History Brush Source` 快照、`source_snapshot` 画回白色、原有快照仍可恢复；64 个快照满时源那一步不被丢、画回第 1 步的颜色；接收：1 MiB 物理内存下 256² PNG 可开、1024² PNG 经 `document.open` / `document.open_png` / `image.place` 都被拒绝且 details 数字正确、文档不变，三层 PSD 的估算等于手算值，截断 PSD 只按画布估）。

### 6.71 移除工具与污点修复的三种类型（`content_aware.cpp` `remove_hole`、`ops/paint_ops.cpp` `op_stroke_remove`、`brush_heal.cpp` `apply_spot`）

```
页面（逐帧，不过进程）            Worker（松手 / ✓ 时一次）
DabPath → 品红叠加画布 ──松手──▶ stroke.remove {strokes, sample_all, seed}
                                   │
                                   ▼
                     remove_hole：胶囊（半径 size/2 + 膨胀）→ 首尾近则闭合
                                   → 从外框边泛洪，围住的区域并入洞 → × 选区
                                   │
                 sample_all? ──是──▶ 合成可见图层（洞外扩 max(64, 长边)）→ 在副本上填 → Normal 合并进目标层（只在洞内）
                                   │否
                                   ▼
                     content_aware_fill（§6.44：纹理通道、剥洋葱、颜色适配）直接写目标层
```

- 洞：每对相邻笔点之间画胶囊，半径 `size / 2 + clamp(round(size / 10), 2, 16)`（Photoshop 的移除工具也会把涂抹区域略为外扩，盖住物体的边缘和阴影的过渡）；首尾距离不超过 `max(2 · size, 0.2 · 外框对角线)` 的笔画补一段闭合胶囊；然后从洞的外接框边上按 4 连通泛洪，没被泛洪到的空白就是被围住的区域，并进洞——所以“圈住物体”和“涂满物体”效果相同。直线笔画的两端相距远，不会被闭合（测试 `remove_hole_closes_a_loop_fills_it_and_dilates`）。
- `sample_all`：在合成上算，再按洞蒙版把结果用 Normal 合并进当前图层，所以在空图层上用时，新图层只有洞内的像素（`stroke_remove_samples_all_layers_into_an_empty_layer`：洞内 α = 255、洞外 α = 0、背景层不变、合成里物体消失）。
- 补丁大小：移除工具和内容识别污点修复用 9×9（`kRemovePatch`），内容识别填充仍是 7×7。真实照片（灯塔 4K 图，去掉灯塔脚下 ~380 px 的小屋，洞 11.8 万像素）上 7×7 在洞的下半部长出一团模糊的墙面（墙顶的补丁一路往上长），9×9 / 11×11 把地平线和墙顶接成直线、天空干净；两个种子结果一致。9×9 比 7×7 慢约 20 %（同一洞 283 ms 对 235 ms），11×11 更慢（359 ms）且看不出更好。改成“细层全部用权重最大的补丁投票”试过，墙面那团更糟，没有采用。
- 污点修复 `type`：`content_aware` 把画笔覆盖率（含硬度衰减、不透明度、选区）当作洞的软边，调 `content_aware_fill`，工作区外扩 `max(32, 2 × 大小)`，结果按覆盖率混合；工作区太小时退回近似匹配。`texture`（创建纹理）先按“近似匹配”的同一环形差排出 8 个方向候选里最像的两个，`max(4, size / 4)` px 的格子角按哈希在两者中挑一个，格子中间三分之一取纯纹理、靠格边按 `clamp(3t − 1, 0, 1)` 过渡，再交给同一个修复求解（`heal_from_source`），低频跟着边界走，高频来自周围的纹理。最初是 8 个候选任挑 + 整格双线性：在灯塔边上会把天空的格子贴进塔身、格子里的颗粒被平均掉，改成上面的做法。`proximity` 是原来的行为，也是线上缺省值，旧客户端不变。三种在 `spot_healing_types_replace_a_blemish` 里都把 54 px 笔刷下的品红圆点去掉。
- 创建纹理仍是“纹理”而不是结构：跨强边缘（塔身和天空交界）时会错开一格；内容识别是缺省类型。
- 页面的洞（M357）：`paint/removeHole.ts` 是 `remove_hole` 的副本，叠加层画的就是要填的洞（含外扩、闭合、围住的区域、乘选区）。两份实现靠共用的 `native/tests/fixtures/remove-hole.json` 保持一致：九个用例（闭合圆、直线、两段弧合围、小数坐标且被画布裁掉、单点、0.6 px 笔刷、U 形、8 字、220 px 笔刷）记着框、洞面积和掩码的 FNV-1a，`remove_hole_matches_the_shared_fixture_the_page_also_checks` 与页面的 `removeHole.test.ts` 都检查它。改这里的规则时先改 Worker，用失败输出里打印的新值更新夹具，再改页面直到页面测试通过。逐位一致依赖 float32 逐步取整与 `-ffp-contract=off`（`CMakeLists.txt`）；`hypotf` 与 JS `Math.hypot` 取整后可能差 1 ulp，只影响恰好卡在闭合阈值上的笔画。
- 污点修复的 `sample_all`（M357）：`stroke_footprint`（`brush_heal.cpp`，复用 `heal_coverage`，覆盖率 > 0 记 255）给出笔刷覆盖范围；`paint_ops.cpp` 把笔画外接框外扩 `max(64, ceil(3 · size)) + 8` 的可见合成写进一张空栅格，在上面按所选类型修复，再以覆盖范围为蒙版 Normal 合并进当前图层（与 `stroke.remove` 的 `sample_all` 同一做法）。测试 `spot_healing_samples_all_layers_into_an_empty_layer` 覆盖三种类型：不带 `sample_all` 空图层保持空，带上后污点在新图层里被修掉、底层不变、合成里没有品红。界面核对：4K 灯塔新建空图层，近似匹配 + 对所有图层取样涂掉塔身小窗，只看 Layer 1 时只有笔刷形状的一块像素。

### 6.72 快速选择的图割与磁性套索的边缘图（`quick_select.cpp`、`max_flow.cpp`、`edge_map.cpp`；页面 `model/liveWire.ts`）

模型、常数和窗口规则移植自 PhotoCraft `crates/algo/src/segment/quick.rs`（e22facf45，MIT OR Apache-2.0，见仓库根目录 `NOTICE`），常数是它对 Photoshop 25.4 黑盒实测的拟合。

```
selection.quick {size, dabs, mode, sample, enhance_edge?}
  │ 笔画包围盒 → 窗口（外扩 max(48, 2·r) 个工作像素，对齐到步长）
  │ 工作分辨率：文档 ≤ 512² 用原图，否则正好一半（2×2 盒式平均，透明处按 50 % 灰合成）
  ▼
三个窗口（m、2m、4m）并行各做一次割 ──► 取最小的、选区不碰窗口内侧边的那个
  │       每个窗口：EDT(笔迹) → 每像素代价 AREA·(1 + DIST·max(d − grow, 0)^POW)
  │                 笔迹外扩 grow = 1.69 + 0.103·r 的部分是硬前景
  │                 8 邻域边权 FLOOR + 1/(1 + (|ΔRGB|/SIGMA)^K)，除以边长
  │       > 10 万节点：先在 ½ 尺寸上割（颜色平均、代价求和、边权 ×2），
  │                    再只在投影边界 3 px 的带里重割（Lombaert 2005）
  │       最大流：≥ 256 节点用 FIFO push-relabel + 全局重标号，否则 Boykov–Kolmogorov
  ▼
双线性放大回原分辨率（边缘 64 / 191）→ enhance_edge：refine_selection(半径 4, 对比度 25) + 边缘内 3 px 降到 253–254
  ▼
apply_coverage(选区, 结果, mode)
```

- **为什么不用 BK 做主求解器**：每个自由像素都有一条很小的汇边（面积代价），BK 每次增广只能推走一个像素的代价，30 px 单击要 100 ms 以上；push-relabel 让超额就地向外扩散，同一单击 13 ms。
- **加选 / 减选**：笔迹附近（距离 ≤ zone = grow + 2·r + 4）已选的像素（减选时是未选的像素）当作硬前景，所以新的一笔会与原选区连上，不在接触处留缝；zone 到 4·zone 之间这些像素代价为 0、彼此之间边权为 0，割不会因为原选区的边界去改动附近的选区；4·zone 以外它们固定为背景（M357）。没有这道外界时，减选笔画横穿一条长条选区会把整条去掉：长条两侧的未选像素全部免费，去掉整条只花面积代价，比横切两刀便宜（界面上 150 px 笔刷横穿 4K 天空上约 240 × 1800 px 的长条，整条消失；`quick_select_subtract_across_a_band_cuts_only_near_the_stroke` 在 1000 × 2000 平坦图上复现）。粗层（½ 尺寸）和 3 px 重割带原来把所有非前景像素都当自由像素，现在固定的背景在两处都保持为背景（之前只有前景是固定的，其他情况结果不变）。原有的“减选能放掉选区外漏出的一条”测试照样通过。这一条是我们的规则，Photoshop 上没有实测。
- **不对所有图层取样时去掉透明像素**（M357，PhotoCraft #12919 的 Photoshop 25.4 实测）：`sample: "layer"` 且目标是像素或文字图层时，按模式合并之后的整个选区再与“该图层 alpha > 0”求交（`opaque_coverage` 只访问选区有瓦片的块），所以在图层的空白处点一下什么也选不到，减选之后剩下的也只有图层上有像素的部分。图层完全透明（栅格 `bounds()` 为空）时结果必为空选区，直接返回、不做图割（6000 × 4000 空图层上每次重发从 33–178 ms 降到 0.5 ms）。形状、填充、智能对象图层保持原结果（PhotoCraft 也没测）。蒙版为目标时页面不区分，照样按像素处理。测试 `quick_selection_photocraft_12919_layer_sample_drops_transparent_pixels`。
- **增强边缘**：PhotoCraft 用平滑 10；我们的 `refine_selection` 平滑是三次盒式模糊，σ 远大于它，边缘会糊成 75 / 179，所以只用半径和对比度。边缘内的 253–254 是 PhotoCraft #12923 的实测值。
- **确定性**：并行的窗口按顺序取第一个不碰边的，与逐个尝试结果相同；同一输入两次结果逐字节相同（单元测试）。
- **性能**（`editor-bench --quick`，Apple M4 10 线程，合成场景，算子本身不含提交）：

| 场景 | 3840×2160 | 6000×4000 |
|---|---|---|
| 30 px 单击背景 | 10.0 ms | 9.5 ms |
| 30 px 单击 500 px 方块（太大，只选笔迹） | 12.6 ms | 7.9 ms |
| 120 px 在大圆里拖 8 点 | 68.5 ms | 44.3 ms |
| 200 px 横扫天空 40 点（选中 83 万 / 172 万工作像素） | 72.8 ms | 66.2 ms |
| 同一笔每次重发（2–40 点）中位 / 最大 | 52.8 / 81.9 ms | 66.2 / 92.4 ms |

  优化顺序（火焰图 `tools/flame-native.sh`，循环 `--loop quick-sky`）：BK → push-relabel（2.9 s → 0.49 s）；直接割的阈值 30 万 → 10 万节点（0.26 s，Photoshop 规则仍全部通过，4 万时弱边规则失败）；带宽用圆盘膨胀代替整幅 EDT、边权查表、只遍历自由像素、EDT 并行（0.14 s）；三个窗口并行（0.07 s）。剩下的热点是 push-relabel 本身（约 60 %），其次是窗口读取与放大。
- **端到端耗时**（M357，`acdev-next`，Bun，Apple M4，页面 `?perf`：`[perf] gesture quick-selection` 从松手到显示新选区的那一帧，`[perf] edit` 是每次重发的提交含回读）：

| 灯塔照片 | 松手 → 显示 | 每次重发 `edit.commit`（其中 Worker） | `selection.read` | 回执 + 历史 |
|---|---|---|---|---|
| 3840 × 3840，150 px 竖扫天空，5 次重发 | 85 ms | 46–79 ms（44–75） | 0.7–2.7 ms（≤ 0.5 MB） | 1–3 ms |
| 6000 × 4000，150 px 竖扫塔身，5 次重发 | 142 ms | 64–128 ms（63–127） | 0.9–2.3 ms（≤ 1.9 MB） | 2–6 ms |
| 同上，增强边缘 | 156 ms | 56–145 ms | — | — |
| 同上，空图层 + 对所有图层取样 | 141 ms | 49–96 ms | — | — |

  时间几乎全在 Worker 的割里。同一笔在 6000 × 4000 上循环 10 s 的火焰图（`docs/measurements/flame-quick-24mp-app.svg`，`tools/flame-native.sh`，按忙样本计）：push-relabel 36 %、`distance_to` 16 %、`finish_mask_tile` 8 %、`selection.read` 1 %，journal 与 SHA-256 合计不到 1 %，所以没有要改的提交或回读热点；页面每次重发在 RPC 之外只多 3–10 ms，没有做 V8 剖析。加 / 减选的基准（`editor-bench --quick`，150 px 横穿 240 px 长条）：3840 × 2160 减选 71–73 ms、加选 79–81 ms，6000 × 4000 减选 153–156 ms、加选 81–83 ms。
- **边缘图**（`edges.read`）：合成在区域外扩 2 px 读入，预乘后的 R、G、B、A 各做 3×3 Sobel，取最强通道；强度 `min(|g|/4, 1)`，梯度轴角度（模 π）量化到 256 级；沿梯度量化到 8 方向做非极大抑制，脊上的亚像素偏移由三点抛物线顶点给出（±0.5 px，int8，0x80 表示不是脊）。页面按 256² 块读取，按文档修订号缓存（最多 256 块），活线搜索在页面上逐帧做（ADR-004）。单块耗时（M357）：`editor-bench --quick` 合成读取 + 边缘图中位 0.40 ms（3840 × 2160）/ 0.41 ms（6000 × 4000）；应用里 Worker 0.65–1.16 ms、往返 1.7–6.6 ms（每块 256 KB）。预取原来是先进先出，快扫（约 5500 文档 px/s）时活线外接框的块排在指针下的块前面，一次扫描 9 次缺块、其中 4 次在中途；现在指针周围（宽度 + 256 px）和活线发现缺的块插到队首，中途缺块为 0，只剩第一下点击时的 5 次（第一块到达前，约 5 ms）；块等待 p50 4.8 ms、p90 6.6 ms、最大 14.4 ms，代价是多取一些块（同一扫描 141 块，原来 88 块）。

### 6.73 PSD 蒙版参数与画出来的曲线（`psd_read.cpp`、`psd_write.cpp`、`psd_document.cpp`、`psd_layers.cpp`，里程碑 356）

- **蒙版记录**（图层记录里的 “layer mask / adjustment layer data”）：`矩形 16 · 缺省色 1 · 标志 1`，标志位 1 停用、位 3 “这个用户蒙版是由别的数据渲染出来的”、位 4 “用户蒙版和 / 或矢量蒙版带参数”。位 4 置位时跟着参数：1 字节位域（位 0 用户蒙版浓度 u8、位 1 用户蒙版羽化 f64、位 2 矢量蒙版浓度 u8、位 3 矢量蒙版羽化 f64），按位顺序只写置位的项，最后补 0 到 4 字节。图层有 −3 通道（“真实用户蒙版”）时，参数之前还有 `真实标志 1 · 真实缺省色 1 · 真实矩形 16`。顺序以 psd-tools 语料里 Photoshop 自己写的文件为准（`mask_parameters.psd`、`mask-density-layervectormask.psd` 都是真实字段在前、参数在后），与公开规范里“参数紧跟标志”的写法相反；没有 −3 通道时参数紧跟标志（`mask-parameters-no-real-channel.psd`，36 字节）。
- **Photoshop 的三种布局**：只有像素蒙版 → −2 就是像素蒙版；只有矢量蒙版 → −2 是 Photoshop 渲染出的矢量蒙版，标志位 3 置位；两者都有 → −2 是渲染出的矢量蒙版（位 3），−3 是像素蒙版，真实字段给它的矩形、缺省色和停用位。
- **读**：`parse_extra` 拿到通道表后才解析蒙版记录，有 −3 通道才读真实字段，再按位 4 读参数（每项先检查不超出记录长度）。文档映射（`import_masks`，组、调整图层、像素图层共用）：有 −3 → 像素蒙版取 −3；否则 −2 带位 3 且矢量蒙版能解析 → −2 只是渲染结果，不建像素蒙版；否则 −2 是像素蒙版（矢量蒙版不能解析时，渲染结果至少给出正确的像素）。组和调整图层的矢量蒙版也导入了（以前作为未建模块原样保留）。浓度 `b / 255` 先吸附到整百分比：`p = round(b · 100 / 255)`，若 `(p · 255 + 50) / 100 == b`（整数运算；用 `p · 2.55` 的浮点会把 50 % 算成 127）则取 `p / 100`，所以 0–100 % 的整百分比都原样往返；羽化取有限值并钳到 0–1000。
- **写**：`psd_mask_record` 生成记录。像素蒙版的浓度 `round(d · 255)`、羽化原值；矢量蒙版的浓度 / 羽化放在同一条记录里。只有矢量蒙版且带参数时写一条“渲染来的”空记录（矩形为空、缺省 255、位 3 + 位 4）加一个空的 −2 通道：Photoshop 会按位 3 忽略它，不认位 3 的读取器看到的是不起作用的全显示蒙版。两个羽化都有时记录到 36 字节以上，psd-tools 1.11 按“长度 ≥ 36 就有真实字段”解析，会把参数读成真实字段并拒绝整个文件（它读 `mask-parameters-no-real-channel.psd` 就是这样失败的），所以这时写入真实字段（与用户蒙版相同的矩形、缺省色、停用位）和一个 −3 通道（像素蒙版的同一份字节）。浓度不是整百分比（例如 0.123 → 31/255 → 读回 0.12）时导出报告 degraded。没有参数的记录与以前逐字节相同（20 字节）。
- **曲线**：Photoshop 的铅笔曲线（任意 256 项表）写在同一个 `curv` 块里，第一字节 is map = 1：`u8 1 · u16 版本 1 · u32 通道位图`，按位顺序每条曲线 256 字节输出值，然后 `'Crv ' · u16 4 · u32 条数`，每条 `u16 通道号 + 256 字节`（psd-tools 1.11 的 `Curves` / `CurvesExtraItem` 就这样读；语料里没有 Photoshop 写的 map 曲线）。Worker 只通过 256 项表应用曲线（8 位查表，16 位在相邻两项间线性插值，`curves_deep`），所以 map 形式在 8 位和 16 位都逐像素无损；以前写成 16 个采样点、读回是过这些点的样条，16 位对拍差 3。is map 对整块只有一个，所以画出来的曲线与带控制点的曲线混在一个调整图层里时全部写成 map：像素不变，带点曲线的控制点丢掉，导出报告 degraded 说明；全是控制点的曲线仍写点形式（`is map = 0`）。读 map 时清空该曲线的控制点。
- **语料对照**（`tools/psd-oracle.py`）：通过（每像素差 ≤ 3）从 90 个到 93 个，新通过 `mask-density-layervectormask.psd`（最大差 191 → 2）、`mask-density-vectormask.psd`、`mask-vector-density.psd`（191 → 1）；`layer_mask_data.ps[db]` 差 ≤ 3 的像素 19.9 % → 70.6 %，`mask-density-layermask.psd` 38 % → 91 %（剩下的差在矢量蒙版的半像素边缘），`passthrough_vector_mask.psd` 最大差 122 → 8；`masks.psd` 98.92 %（以前 99.06 %：它的形状图层以前把 Photoshop 渲染的 −2 当像素蒙版又乘了一次我们的矢量蒙版，边缘跟着 Photoshop 的抗锯齿，现在只用我们自己的矢量渲染）。地板 `within3` 升到 93。
- **测试**（`test_psd_masks.cpp`）：`psd_mask_record` 与三个 Photoshop 文件的蒙版记录逐字节相同（只有用户浓度、只有矢量浓度 + 渲染位、用户羽化 + 矢量浓度 + 矢量羽化无真实字段），四项参数 + 真实字段的布局；像素、矢量、像素 + 矢量（两个羽化，带 −3）、组（像素 + 矢量）、调整图层（矢量 + 像素浓度）各自的浓度 / 羽化导出再读回不变、合成逐字节相同、两边报告都没有 degraded，`read_psd` 直接读写出的字节核对参数值；非整百分比浓度的报告与读回值；画出来的复合 + 红色曲线在 8 位与 16 位导出再打开后调整图层 JSON 相同、8 位合成相同、16 位 PNG 导出逐字节相同，`curv` 字节逐字段核对；混合曲线像素不变并报告丢掉的控制点。psd-tools 1.11 读我们写出的文件：参数、真实字段、`is_map True` 的曲线都读对。

### 6.74 PSD 智能对象往返（`psd_smart.cpp`、`psd_document.cpp`、`psd_descriptor.cpp`，里程碑 358）

- **格式**（按 psd-tools 1.11 的读写代码与语料里 Photoshop 自己写的文件）：图层块 `PlLd` = `'plcL' · u32 3 · Pascal 唯一 id · 页 u32 · 总页 u32 · 抗锯齿 u32 · 类型 u32（2 栅格）· 8 个 f64（左上、右上、右下、左下的文档坐标）· u32 0 · 版本 16 的 warp 描述符`；`SoLd` = `'soLD' · u32 4 · 版本 16 的描述符`（`Idnt` 唯一 id、`placed` 图层实例 id、`Trnf` / `nonAffineTransform` 同样的 8 个数、`warp`、`Sz  ` 内容尺寸、`Rslt` 等）。文档级 `lnk2`（`lnkD` / `lnk3` 同格式）是一串条目，每条 `u64 长度 · 正文 · 补 0 到 4 字节`，正文是 `类别 4（liFD 嵌入 / liFE 外链 / liFA 别名）· u32 版本 · Pascal id · Unicode 文件名 · 类型 4 · 创建者 4 · u64 数据长度 · u8 有无打开描述符（有则 u32 + 描述符）· [liFD：数据] · 版本 ≥ 5 时 Unicode 子文档 id · ≥ 6 时 f64 修改时间 · ≥ 7 时 u8 锁定`。`psd_linked_files` 解析条目，只记偏移，不复制。描述符读写补上 `ObAr`（u32 个数 + 对象体，存为带 `_objarray` 的对象）和 `UnFl`（单位 + u32 个数 + f64 列表，存为 `_unitfloats` / `_values`）；自定义 warp 的网格点用的就是这两种。
- **读**（`smart_from_psd`）：有 `SoLd` / `PlLd` / `SoLE` 的像素图层先找 id（`SoLd` 的 `Idnt`，没有时取 `PlLd` 的 id），再在 `lnk2` / `lnkD` / `lnk3` / `lnkE` 的条目里找文件。下列情况仍按像素导入，报告 `smart object '<name>' imported as pixels (<原因>)`，原始块照旧作为未建模块保留：
  - 只有 `SoLE`，或条目不是 `liFD`（外链）；
  - 描述符读不出；
  - 有 `filterFX`（智能滤镜）；M429 起不再是原因，滤镜按 §6.96 读进来；
  - warp 不是恒等；
  - 找不到条目、内容解码不了、四边形退化。

  warp 恒等指三种情况之一：`warpStyle` 为 `warpNone`；`warpCustom`，但网格点（`customEnvelopeWarp.meshPoints` 的 `Hrzn` / `Vrtc`）与 `bounds` 上均匀的 u×v 网格相差 ≤ 1e-6 × 尺寸；其它样式，但 `warpValue` 和两个透视值都为 0。语料 `placedLayer.psd` 的三个智能对象都是均匀 4×4 网格。

  内容：数据以 `8BPS` 开头（PSD / PSB）时，用 `read_psd` + `import_psd` 读成一个临时文档，再按 `composite_program` 合成一张栅格（最多嵌套 2 层）；否则按文件头嗅探 PNG / JPEG / GIF / BMP / TIFF，用 `decode_image` 解码；尺寸不超过 `kMaxCanvas`。变换依次取 `nonAffineTransform`、`Trnf`、`PlLd` 的 8 个数，用 `quad_homography` 求把内容矩形 `(0,0)–(w,h)` 映到四边形的射影矩阵；m8 归一，m6 / m7 < 1e-12 时置 0（仿射）。同一个文件 id 在一次导入里只解码一次（`PsdSmartCache`）：`rgb-blend-modes.psd` 的 54 个图层共用一个 247 KB 的 PNG 和一份源栅格瓦片。

  图层像素仍取 PSD 里的像素（Photoshop 渲染的预览），所以打开后的合成与以前逐像素相同，下次变换时才从源重新渲染。`SmartObject::file`（id、文件名、类型、字节、SHA-256）记下嵌入的原文件：`layer.smart.replace` 时清掉，变换和智能滤镜只复制指针。快照的 `smart.file` 只放元数据，字节作为第 2 类 blob 进 tile pack，恢复时按哈希取回并核对。
- **写**：智能对象图层的原 `SoLd` / `PlLd` 仍是受像素守卫的保留块，只在 `generation`、`smart_version` 和矢量蒙版都没变时原样写出。`smart_version` 是新加进 `LayerKept` 的：栅格化智能对象不改像素，也不改 `generation`，以前会把 `SoLd` 写给已经栅格化的图层。条件不满足时，`KeptWriter` 不把这些块报告为丢弃，导出改用 `smart_to_psd` 生成：
  - `PlLd` 版本 3，`SoLd` 版本 4；
  - 四边形是矩阵作用于内容四个角的结果，`Trnf` 与 `nonAffineTransform` 写同一个四边形；
  - warp 写 `warpNone`，`Sz  ` 写内容尺寸，`Rslt` 写 72；
  - `placed` 由图层 id 与文件 id 的 SHA-256 生成。

  文件：有 `file` 就用原字节，嵌套 PSD 的图层也随之保留；没有时（编辑器里转换的智能对象）把源编码成 PNG（`encode_png_bands`），id 取 PNG 的 SHA-256 排成 UUID 形式，所以同一内容总得到同一 id 和同一字节。

  `lnk2`：没有新生成的智能对象时，原 `lnk2` / `lnkD` / `lnk3` 按 M348 的规则整块写回。有新生成的智能对象时合成一个 `lnk2`：先原样复制原块里的条目（只取被写出的保留 `SoLd` / `PlLd` 引用、且没有被新文件覆盖的），再为每个新文件加一条 `liFD` 版本 7（无打开描述符、子文档 id 为空、修改时间 0、不锁定）。`lnkE` 仍只在写出保留的智能对象块时才写。启用的智能滤镜只体现在像素里，报告 `smart filters saved only in its pixels`；M429 起智能滤镜写进 `filterFX` 与 `FEid`（§6.96），这条报告只剩下没有 Photoshop 对应项的滤镜。
- **测试**（`test_psd_smart.cpp`；夹具 `native/tests/fixtures/psd-tools-smartobject-layer.psd`、`psd-tools-placedLayer.psd` 取自 psd-tools 语料 96eb134，MIT 许可）：
  - Photoshop 文件打开后是嵌入 32×32 PNG 的智能对象，图层像素与 PSD 逐字节相同，源与嵌入 PNG 的解码逐字节相同；原样保存时 `SoLd` / `PlLd` / `lnk2` 逐字节相同。
  - 恒等网格 warp 的嵌入 PNG 成为平移 (96, 96) 的智能对象；两个外链按像素导入并报告；`lnk2` / `lnkE` 原样写回。
  - 透视变换后保存：生成的块指向原 id，`lnk2` 只有一条，字节就是原 PNG。重新打开后矩阵差 ≤ 1e-9、合成逐字节相同；恢复后再导出，嵌入文件仍在。
  - 编辑器里转换并旋转的智能对象存成 PNG，解码与源逐字节相同；重新打开仍是智能对象，源和合成都相同；再存一次，块与 `lnk2` 逐字节相同。
  - 栅格化后不写 `SoLd` / `PlLd` / `lnk2` / `lnkE`。

  变异测试：关掉导入，5 个测试失败；去掉 `smart_version` 守卫，栅格化那个失败；不生成块，透视那个失败（崩在空指针上）；不恢复 `file`，恢复那段失败；把自定义 warp 一律当作非恒等，`placedLayer` 那个失败。
- **语料对照**：`opened` 247、`within3` 93 不变。与 main 的 Worker 逐文件比较，合成结果全部相同，只有 degraded 条数下降：`rgb-blend-modes` / `gray-blend-modes` 41 → 0，`smartobject-layer` 1 → 0，`placedLayer.ps[db]` 3 → 2，`smart-object-slice.ps[db]` 1 → 0（后者的内容是 1 MB 的嵌套 PSB，合成为 22×20）。psd-tools 1.11 读我们写的文件：透视变换后的智能对象，`kind data`、文件名、类型、id、嵌入数据长度和 `transform_box` 都对；编辑内容后保存的文件，嵌入的是新的 64×64 PNG。
- **测量**（不经 `editor-bench`，由 Python 驱动真实 Worker 进程；Apple M4，同机负载 6–7）：6000×4000 的照片类 PNG（42 MB）转成智能对象，再旋转缩放。
  - 变换 90 ms。
  - 导出 PSD（147 MB）的 `document.export` 调用 780 ms；同样像素的普通图层 430 ms。多出的约 350 ms 是每次保存都把源重新编码成 PNG、再复制进 `lnk2`。
  - 打开这个 PSD 599 ms（热 375 ms）；重新打开后（带原文件）变换并导出 641 ms（含读回）。
  - 峰值内存（`/usr/bin/time -l` 的 peak memory footprint）：导出普通图层 381 MB，导出智能对象 547 MB（多出源栅格 96 MB 和两份 PNG），打开 549 MB。
  - 火焰图 `docs/measurements/flame-psd-smart-export-24mp.svg`（`tools/flame-native.sh`，5 次导出）：主线程上 `write_psd` 71 %、`encode_png_bands` 24 %，其中由 `smart_file_for` 触发的约 10 %，其余压缩在线程池里。
- **没做**：
  - 外链智能对象（`SoLE` / `liFE`）、非恒等 warp、智能滤镜（`filterFX`）仍按像素导入；智能滤镜由 M429 补上（§6.96）。
  - 编辑器里新建的智能对象每次保存都重新编码 PNG，没有缓存。
  - 透视时生成的 `Trnf` 与 `nonAffineTransform` 相同；Photoshop 自己在透视时 `Trnf` 写什么，没有核对。
  - 没有验证 Photoshop 本身能否打开我们生成的块。

### 6.75 选择并遮住的瓦片流水线、智能半径、画笔与净化颜色（`selection_refine.cpp` `refine_selection_tiles`、`ops/selection_ops.cpp` `op_selection_refine`，里程碑 359）

```
selection.refine {radius, smart_radius, smooth, feather, contrast, shift, decontaminate, strokes, show_edge, output}
  │ 活动瓦片：选区瓦片里“混合”的，或与 8 邻居的均匀值不同的，向外扩 ceil((radius + post + 1) / 256) 块；
  │           再加上笔迹包围盒外扩 radius + post + 1 覆盖到的块（post = smooth·12/100 + 3·feather + 2）
  │ 其余瓦片原样共享（同一个 MaskTilePtr，不复制）
  ▼
引导图缓存：活动瓦片外扩 ceil(halo/256) 块，每块合成一次（超过内存预算的一半就不缓存、按区域直接合成）
  ▼
每个活动瓦片一个任务（halo = post + radius + W + smart? radius，W = max(2·radius, 调整边缘笔刷直径, 8)）：
  读瓦片 ⊕ halo 的选区 → 画笔加 / 减 → 带 = 原选区边缘 radius 内 ∪ 调整边缘笔迹 − 画笔画过的像素
  → F/B 局部均值（W 窗口，盒式）→ 颜色线投影 α̂ + 置信度回退 → 智能半径收窄带
  → Smooth / Feather / Contrast / Shift → 只写回瓦片本身
  → 净化颜色（输出到新图层时）：同一 halo 上读图层自身像素，按最终 α 解前景色
  ▼
批量：每个任务约 (256 + 2·halo)² × 120 B，按 512 MiB 预算分批 parallel_for（预算内一批全部并行）
```

- **方法与出处**：带内 alpha 用局部颜色采样（Chuang 等 2001 “A Bayesian Approach to Digital Matting” 的合成方程 `I = αF + (1 − α)B`，`F`、`B` 取窗口内已知前景 / 背景的均值，α 取 `I − B` 在 `F − B` 上的投影），置信度按 Wang & Cohen 2007 “Optimized Color Sampling for Robust Matting” 的颜色失真思路：残差 `|I − B − α̂(F − B)|²` 相对 `|F − B|²` 越大越不信投影，退回硬边值（`exp(−r / 0.1)`）。没有用闭式抠图（Levin 等 2008）：它要在带里解一个稀疏线性系统，跨瓦片时边界难以独立；He 等的引导滤波（§6.46 已试过）在平坦区退化为模糊。在毛发测试图（`docs/measurements/2026-11-30_select-mask-radius20-bw.png`）上加置信度前，带的内半圈有成片的灰洞（深色条纹不在局部颜色线上），加后消失。
- **智能半径**：Photoshop 只说“根据边缘的软硬自动调整半径”，没有公开公式。我们的定义：带里距硬边 1.5 px 以外像素的 `|α − 硬边值|` 在 radius 窗口内求均值 φ；半径缩到 `max(2, radius · clamp((φ − 0.015) / 0.05, 0, 1))`。φ 来自像素自己的 alpha，不看梯度，所以有纹理的硬边（噪声 ±8 级）也会被判为硬：合成测试里 radius 40 的软像素 14127 → 683，MAE 0.0197 → 0.0028；毛发 MAE 0.0135 → 0.0139（几乎不变）。常数先用 0.02 / 0.10，在毛发图上把稀疏的毛剪成 2 px 带（毛的平均偏离只有几个百分点），改为 0.015 / 0.05。
- **画笔**：调整边缘画笔的像素进带（不受智能半径收窄），窗口加大到笔刷直径，所以远离硬边的毛也能找到前景、背景样本；普通画笔直接改选区（加 / 减），这些像素不进带，带只从画笔之前的选区边缘算起。最初让画笔画出的新边缘也进带，在散景上画一笔得到撕裂的边（界面截图），故改。
- **净化颜色**：`F_s = (I − (1 − a)·B)/a` 用图层自身像素的局部背景均值；低 α 处偏向局部前景均值 `F̄`（`t = clamp((a − 0.1)/0.4)`），`F_s` 离 `F̄` 最多 0.2（RGB 距离）。不加这个上限时，毛发图右侧散景亮斑上的低 α 毛被解成近白色（局部背景均值比真实背景暗）。合成测试（220 根毛，α ∈ [0.15, 0.9] 的像素，与真实前景色的平均差）：原图 0.188、数量 50 % 0.097、100 % 0.033。截图 `docs/measurements/2026-11-30_select-mask-decontaminate-off.png` / `-on.png`：不净化时毛带蓝灰边，净化后是棕色。
- **输出**：新图层是目标图层的结构拷贝（共享瓦片），净化过的瓦片用 `write_pixels` 写回，蒙版为结果；“新图层”再 `apply_mask_to_alpha` 去掉蒙版。原图层隐藏、取消选择，一个事务即一个历史步骤。新文档由页面做（复制文档 → 在副本里输出到新图层 → 删掉其它图层），所以副本里是两步历史。16 位文档的新图层输出被拒（`UNSUPPORTED`），因为低位平面没有跟着改。
- **内存与范围**：不再按“选区包围盒 + 边距”整块分配（4K 下整幅选区就是 8.3 M 像素 × 十几个浮点数组）。4000 × 3000 画布上 240 px 的选区只有 36 / 192 块活动；一条 tile 边上的羽化 120 能传到 300 px 外（`k` 按 reach 外扩），测试里平移文档改变瓦片对齐后结果逐字节相同（halo 不足时会出缝，变异测试能抓到）。
- **取消**：每个瓦片任务开始时 `ThreadPool` 检查 `Interrupt`，页面的预览和提交都带 `cancellable`。没有在界面上测过取消。
- **测试**（`native/tests/operators/selection/test_matting.cpp`，合成毛发：半径 120 的圆 + 220 根 0.6–1.8 px 宽、14–44 px 长的毛，`I = αF + (1 − α)B`，误差在圆外 46 px、内 8 px 的环上量）：硬选区 MAE 0.0967 → radius 30 0.0135、智能半径 0.0139、调整边缘画笔（radius 4 + 70 px 弧）0.0123；有噪声的硬边、净化颜色、瓦片平移无缝 + 1 MiB 预算下逐块执行、大画布只处理少数瓦片、画笔加 / 减。`test_select_mask.cpp` 加输出到新图层（带 / 不带蒙版、原层隐藏、撤销）、无选区时画笔加、净化颜色与 `selection` 输出冲突、未知键。变异：投影公式、halo、数量、智能半径、低 α 混合、减法画笔、瓦片外扩各改一处，都有测试失败。
- **性能**（`acdev-next-8651fb4-f7ac8ab`（`build/bin/acdev-next-latest`），Bun 1.4.5，Apple M4 10 线程；同机同时在跑另一个 A/B 基准，数字有噪声）：3840 × 2160 毛发图、1672 × 1282 椭圆选区、radius 20 + 智能半径、60 px 调整边缘画笔沿左边画 4 笔（`acdev input` 回放，每笔约 1 s、60 个移动）。Worker 每次重算（`[perf] edit` 的 workerMs）：只有 radius 58 ms、加智能半径 93 ms、1–4 笔 135 / 182 / 146 / 160 ms；加引导图缓存之前是 92 / 197 / 482–717 ms。Worker 火焰图（`docs/measurements/flame-select-mask-4k-worker.svg`，`tools/flame-native.sh`）：重算占忙样本 96 %，其中 `composite_region` 30 %（缓存前 43 %），其余是盒式均值与数组分配。之后单个正常、不透明、无蒙版的图层直接 `read_pixels` 作引导（透明像素清零，与合成逐字节相同，测试 `matting_single_layer_guide_equals_the_composite`）：火焰图里 `composite_region` 31 % 换成 `read_pixels` 19 %，但同一回放的忙样本数几乎相同（637 → 630），机器负载约每核 0.9，墙钟时间（68 / 119 / 177–295 ms）没有可见改善，`read_pixels` 为什么占这么多没有查；提交、日志、SHA-256 不在前列。宿主火焰图（`flame-select-mask-4k-host.svg`）基本是等待与 IPC，没有编辑器相关热点。页面：拖动期间每帧 p50 16.7、p95 19.4、p99 27.3、最大 41.5 ms（rAF 间隔）；每笔一次 `selection.read`（选区包围盒 2.1–2.3 MB，不是整幅画布，2.5–8.6 ms），没有缩略图重建。试过让预览 amend 上一次预览以省掉一次 drop + 读回，结果在黑白视图里留下被撤掉笔迹的残影（amend 的回执按预览前的状态报告选区变化，只有上一个预览动过的区域没有重读），已撤回。

### 6.76 对象选择与选择主体：经典 GrabCut（`grabcut.cpp`、`ops/object_ops.cpp`；页面 `gestures/select.ts`、`actions/select/selection.ts`，里程碑 360）

算法是 GrabCut（C. Rother, V. Kolmogorov, A. Blake, “GrabCut: Interactive Foreground Extraction using Iterated Graph Cuts”, SIGGRAPH 2004）：前景、背景各一个 5 分量全协方差高斯混合（GMM），与 8 邻域图割交替迭代。最大流复用快速选择的 `FlowGraph`（§6.72，≥ 256 节点用 push-relabel），按条带读图与双线性放大复用 `quick_select.cpp` 的 `read_working` / `upsample`（`segment_internal.hpp`）。代码是自己写的，没有移植 PhotoCraft（本机没有它的 `segment.rs`）。

```
selection.object {shape: rect | polygon, mode, sample, hard_edge?, object_subtract?}
  │ 窗口 = 形状包围盒外扩 max(16, 0.15·长边)，与画布求交
  │ 区域掩码（窗口大小 1 B/px）：矩形直接填，套索用 rasterize_shape 光栅化
  │ 步长 s = ceil(sqrt(窗口面积 / 65536))，read_working 按 s×s 盒式平均读成工作图（不留原分辨率整图）
  ▼
工作图上的 GrabCut
  │ 工作像素过半在区域外 → 固定背景（不进图）；区域内初值为前景
  │ 区域外几乎没有背景（< 2 %，形状盖住整个窗口）时，区域最外一圈作为初始背景、仍可变
  │ 初始化：每类确定性 k-means（最远点取种子，至多 2 万个样本，8 轮）→ 学 GMM
  │ 迭代 ≤ 5 次：按当前标签分配分量 → 重学 GMM → 割；变化 ≤ 0.1 % 停
  │   t 边：−log p_bg / −log p_fg（减去两者较小值，容量非负）
  │   n 边：γ·exp(−β|Δc|²)/距离，γ = 50，β = 1 / (2·⟨|Δc|²⟩)
  │ 清理：去掉小于最大块 5 % 的前景岛，填上不连到窗口边或固定背景、小于前景 1 % 的洞
  ▼
s > 1 时原分辨率带内重割
  │ 粗标签双线性放大，0 < v < 255 的过渡带（宽约 s）再膨胀 2 px；区域外的像素去掉
  │ 只读带所在的 256² 瓦片（合成到 50 % 灰上存 RGB8），带内像素用最终 GMM 做 t 边，
  │ 带外邻居按放大后的标签当作源 / 汇容量，β 在带内重算
  ▼
边缘 1 px 抗锯齿（标签有异的像素取 3×3 平均）；hard_edge 时保持二值
  ▼
sample: "layer" 时与图层不透明像素求交 → apply_coverage(选区, 结果, mode)
```

- **减选**：`object_subtract`（默认开，同 PS 的“对象减去”）时，在形状里照样找对象，再从选区里减去找到的对象；关掉时直接减去形状本身，不做割。加选、交叉同理是“找到的对象”与选区合并。
- **选择主体**（`selection.subject`）：窗口是整幅图。没有模型时用经典显著性做种子（M367 起还加上到图边的颜色屏障和滞后漫水，见 §6.81）：4 % 宽的边框四条边各算平均色，与其他三边差得最多、且超过其他三边平均差 1.5 倍（和 0.3）的那条边视为主体接触的边，不参与背景模型；其余边框像素学一个 GMM，每个像素的分数 = max(0, −log p_border − 边框像素的 95 % 分位) × 中心高斯（σ = 0.35 宽 / 高），3×3 盒式平滑两遍后 Otsu 阈值得到初始前景（占比 < 0.5 % 或 > 70 % 时退回中心圆）。图像最外一圈中未被选为前景、且属于参与背景模型的边的像素固定为背景，其余与对象选择相同，清理时去掉小于最大块 15 % 的块。
- **模型后端的扩展点**：`SubjectBackend { Classic, Model }` 与 `SubjectPrior`（任意尺寸的前景概率图）。`subject_select` 拿到先验时用它代替显著性分数做种子，GrabCut 和原分辨率带内重割照旧，所以将来页面上用 WebGPU 跑的分割模型（SAM 类，许可待审，README C7）只需要把一张低分辨率概率图传进 Worker，边缘仍由这里贴到原图。协议上 `backend: "model"` 已保留，现在回 `UNSUPPORTED`；单元测试用真值缩成 100 × 75 的先验走通了这条路径。
- **内存**：窗口大小的字节数组（区域、标签、过渡带、覆盖，约 4–5 B/px）加工作图（≤ 65536 × 12 B）和带所在瓦片（每块 192 KB）。不保存原分辨率的整窗 RGB。
- **取消**：两个 op 在 `edit.commit` 作业里跑（里程碑 346），每次割前后、读每个瓦片后都检查中断，最大流里也挂了取消探针。
- **越出区域的对象**：框只框住马头时，脖子从框边伸出去，背景环里大半是白色，背景模型学到了对象的颜色，整块都判成背景、什么也选不到。现在初次学完两个模型后，从区域边界向外沿“更像前景”的固定背景像素做一次漫水，这些像素不进背景模型，也不给割加指向汇点的边，所以框住的那一段照常选中、在框边截断（`grabcut_box_through_an_object_selects_the_part_inside`：改前找不到对象，改后 IoU 0.999）。
- **原分辨率细化分级**：步长从 {1, 2, 3, 4, 6, 8, 10, 12, 16, 20, 24, 32, …} 里取够用的最小值，细化时逐级走到原分辨率，每级取不超过当前步长 1/3 的最大约数（20 → 5 → 1，16 → 4 → 1，8 → 2 → 1），每级的带宽约为“级间倍数 + 4”。一步从 1/20 跳到原图时，真实照片（马尾的毛、草）上的带有 51.5 万节点；分两级后原图那一级只剩 20 万。中间级的颜色是原图 k×k 块的平均，用的还是同一批瓦片。
- **最大流求解器**：GrabCut 的图上 BK 比 push-relabel 快（24 MP 合成场景的带内割 130 → 59 ms，粗层每轮 32 → 12 ms），所以这里固定用 BK；快速选择仍按 §6.72 用 push-relabel（它的每个自由像素都有一条小汇边，BK 很慢）。
- **测试**（`test_grabcut.cpp` 15 个、`test_object_service.cpp` 1 个；合成场景是带噪声条纹与色块的纹理背景上的不规则色块，真值已知）：

| 场景 | IoU |
|---|---|
| 框选 640 × 480（框内角落另有同色小点，应被清掉） | 1.000 |
| 套索 640 × 480，旁边同色对象在套索外 | 1.000 |
| 框住两个对象 / 再框右边那个做减选 | 1.000 / 1.000 |
| 3000 × 2000 大框（金字塔 + 原分辨率带） | 0.997 |
| 同上，只放大粗结果、不做带内细化 | 0.989（细化后 0.998） |
| 低对比度对象，框内还压着另一个相近颜色的对象 | 0.989 |
| 框只框住大对象的一部分 | 0.999 |
| 选择主体：居中 / 主体压在下边缘 / 低对比度 / 角上另有一个黄色对象 | 1.000 / 1.000 / 0.991 / 1.000 |
| 选择主体：模型后端，先验是真值缩到 100 × 75 | 1.000 |

  变异检验：去掉带内细化、GMM 重估、平滑项、抗锯齿、前景小岛清理、填洞、单轮迭代、细化时的区域约束、选择主体的“去掉一条边”，都有测试失败；去掉中心先验没有测试失败（合成场景上显著性分数本身已经够分开），记为未覆盖。变异检验做在改用 BK、分级细化和越界修复之前的代码上。
- **性能**（`editor-bench --object`，Apple M4 10 线程，Release，最终版本；测量时机器上同时有别的构建，1 分钟负载 5–10，同一场景两次之间能差到 2 倍，所以给的是范围）：

| 场景 | 3840 × 2160 | 6000 × 4000 |
|---|---|---|
| 合成场景，框住对象（对象约 0.44 h × 0.56 h） | 99–183 ms | 185–361 ms |
| 合成场景，16 边形套索 | 94–148 ms | 180–290 ms |
| 合成场景，选择主体 | 90–99 ms | 185–222 ms |
| 马的照片放大到 6000 × 4000（`--image --box`），框住马头 1260 × 1590 | — | 162 ms |
| 同上，框住整匹马（窗口就是整幅图） | — | 309–653 ms |
| 同上，选择主体 | — | 331–526 ms |

  同一合成 24 MP 框选在负载较低时：push-relabel、单级细化 208 ms；改 BK 后 111 ms。

  M367 把带内割改成分块并行，24 MP 上的数字见 §6.81。

  没有加进 `bun run perf` 的门：新场景必须重录 `native/bench/baseline.json`，而 `--update` 在每核负载 > 1 时拒绝写入（§7.11），这一天机器一直在 5–16 之间。


  火焰图（`tools/flame-native.sh`，`--loop object-box`）：`docs/measurements/flame-object-24mp-before.svg` 是 push-relabel、整窗双线性放大时，push-relabel 占主线程 47 %、整窗放大占全部线程时间的 36 %；`docs/measurements/flame-object-24mp.svg` 是改用 BK 和只在边缘格子插值之后，BK（`augment` / `adopt`）约 45 %，其次是按条带读图（`read_working`，约 13–20 %）。
- **界面端到端**（`acdev-next`，Bun 1.4.5，`?perf` 的 `[perf] gesture`，从松手到显示新选区的那一帧；负载约 5.6）：6000 × 4000 马的照片，框住马头 95–147 ms（中位 108 ms），框住整匹马 390–601 ms（中位 418 ms），选择主体 425–595 ms（中位 580 ms）。`edit.commit` 里 Worker 占绝大部分，`selection.read` 1–35 ms。Worker `footprint`：打开 1024² 一张图并做过几次选择后峰值 216 MB；打开两份 6000 × 4000 并各做十几次对象选择 / 选择主体后峰值 460 MB。

### 6.77 文字排版移进 Worker：HarfBuzz 整形、FreeType 栅格化、逐字符 run（`text/`、`ops/text_ops.cpp`，里程碑 361）

PhotoCraft 对照 README C8 第一阶段、04 §6.1 / §6.2 / §6.5。此前排版和栅格化都在页面的运行时 canvas 上（M99、M102a），Worker 只存 `TextSpec`、收页面发来的像素。canvas 拿不到字体表，letterSpacing 要特性检测，PSD 文字往返也需要 run 和字形位置，所以排版整体移到 Worker，页面只画插入点和选中高亮。

**模型：一层一个段落样式，加一串字符 run**

```
TextSpec（原字段不变，是“基础样式”）
  content, font, size, color, tracking?, x, y, align, leading, antialias, aa?, box?, justify?, warp?, vertical?
  runs?: [{length, font?, size?, color?, tracking?, baseline_shift?, faux_bold?, faux_italic?, underline?, strike?}]
```

- `length` 按 UTF-16 码元计（与页面字符串、`textarea.selectionStart` 一致），所有 `length` 之和必须等于 `content` 的长度，否则 `INVALID_ARGUMENT`。run 里缺的字段取层上的值，所以没有 `runs` 的旧文字就是一个覆盖全文的 run，像素不变。
- 段落属性（对齐、行距、框、两端对齐、竖排、变形、抗锯齿）仍是整层一份；逐段落样式留到以后。行距是固定行距（Photoshop 的数值行距）：大字号的 run 不撑开行，只决定框文字第一条基线（第一行各 run 主字体的最大 ascent，回退字体不算，这样与原 canvas 排版的位置一致）；返回给页面的行盒（插入点、选中高亮的高度）则包括回退字体和基线偏移，免得高的中文字形露出高亮。
- 页面在 `actions/paint/text.ts` 里维护 run：选中一段再改字体 / 字号 / 颜色 / 字距时只拆、改、合并这段的 run（相邻相同的 run 合并，全文同一样式时去掉 `runs` 并把样式写回层字段）；没有选区时改整层（原来的行为），层字段与所有 run 一起改。插入字符继承插入点前一个字符的 run，删除时 run 跟着缩短。

**谁做什么**

| 位置 | 内容 |
|---|---|
| Worker `text/font_source.cpp` | 字体解析的唯一接口：`resolve(family, bold, italic) → {path, face index}`、`fallback(codepoint) → {path, index}`，M437 起还有按样式名找字面的 `by_style(family, style)` 和列出全部字面的 `list()`（§6.97）。macOS 用 CoreText（`CTFontDescriptor` 取 `kCTFontURLAttribute`，`.ttc` 里按 PostScript 名找 face），Linux 用 fontconfig（`FcFontMatch`、`FcFontSort` + 字符集）。测试用 `EDITOR_FONT_DIR` 指向仓库里的子集字体，解析与回退都只在这个目录里找，所以 golden 与机器无关 |
| Worker `text/shape.cpp`（整形，里程碑 420 从 `layout.cpp` 拆出） | 按 run 和字体覆盖切段（主字体缺字时找回退字体，同一回退字体的连续字符合成一段），每段 HarfBuzz 整形（`hb_ft`，不 hint，`kern` / `liga` 默认开），字距在每个簇后加 `tracking / 1000 · size`；里程碑 420 加的字偶距、缩放、大小写、上下标与 OpenType 特性见 §6.94 |
| Worker `text/line_break.cpp` | 断行（UAX #14 的子集）：空格后可断（行尾空格悬挂不计宽）；表意文字、假名、全角符号前后都可断；行首禁则（`，。、；：！？）》」』〉”’…` 等及拉丁 `,.;:!?)]}`）前不断，行尾禁则（`（《「『〈“‘([{`）后不断；一个词比框还宽时在字符间断。`\n` 是段落 |
| Worker `text/layout.cpp`（排版） | 行盒、对齐、两端对齐（加宽空格）、竖排（里程碑 381 起见 §6.87：TTB 整形、拉丁旋转、竖排框文字）、插入点表 |
| Worker `text/raster.cpp` | FreeType 栅格化（`FT_LOAD_NO_HINTING`，字形按 1/64 像素的小数位置平移轮廓后再扫描，所以与缩放无关）；仿粗体 `FT_Outline_Embolden`（字号的 1/24）、仿斜体切变 0.2；下划线 / 删除线用字体的 `post` / `OS/2` 位置和粗细；颜色按 run 在浮点里 over 合成，最后转直通 alpha；抗锯齿方式用与原页面相同的曲线（无 = 阈值 128）；框文字裁到框内 |
| 页面 `paint/text.ts` | 只剩字体列表、`font` 字符串、抗锯齿名称和 `text.layout` 的调用 / 缓存（一次只飞一个请求，后来的覆盖前面的） |
| 页面 `ui/overlays/text.tsx` | 编辑时把 Worker 按视图比例返回的像素画在覆盖层上，插入点和选中高亮用返回的插入点表与行盒画 |
| 页面（暂留） | 变形文字（M187）：Worker 出未变形的像素，页面照旧用 `warpPixels` 网格变形后连同像素提交（`text.update` 带 `rect` + 二进制）。字形面板（M237）的格子缩略图与缺字检测仍用 canvas，这不是图层排版 |

**协议**

- 新方法 `text.layout`（只读，不碰文档）：`{text, scale? 0.05..16, raster?}` → `{rect, lines: [{start, end, x, baseline, ascent, descent, width}], carets: [...], missing}`，`raster` 时附 `rect` 大小的 RGBA 二进制。`carets` 有 `content.length + 1` 项：横排是每个 UTF-16 边界的 x，竖排是 y（连字内部按簇宽均分，代理对的后半与前半相同）。`missing` 是找不到任何字体的码点。所有坐标是文档像素 × `scale`。
- `text.create` / `text.update`：`rect` + 二进制变成可选。没有二进制时 Worker 自己排版、栅格化（新路径）；有二进制时照旧按页面像素写（旧日志重放、变形文字、PSD 导入时文件里带的像素都走这条，所以旧文档、旧日志打开后逐字节不变）。
- 打开文档、导入 PSD 都不会重新栅格化文字；只有改了文字（`text.update` 不带像素）才由 Worker 重画。

**确定性**：同一字体文件、同一 HarfBuzz / FreeType 版本下，字形位置与像素逐字节确定（无 hint、无多线程归约）。golden 测试用 `native/tests/fixtures/fonts/` 里的 Noto Sans / Noto Sans SC 子集（OFL 1.1，许可证在同目录），位置用整数 1/64 像素比较，像素用 SHA-256 比较；HarfBuzz / FreeType 换版本时像素摘要可能变，位置摘要一般不变。

**引擎实例**（里程碑 395）：文字引擎是 `TextEngine`（`include/editor/text/text_layout.hpp`），不再有进程级的 `registry()` / `engine_mutex()`。一个实例持有一个 `FaceRegistry`（FreeType 库、字体来源、已打开的面）和保护它的互斥锁，`layout`、`rasterize`、`font_from_postscript`、`font_postscript_name`、`set_font_dir` 都在这把锁下进行；字体目录也是实例的，构造时取 `EDITOR_FONT_DIR`，没设就用系统字体。`Kernel` 持有 Worker 唯一的实例（`typeset_`），交给用到文字的地方：

| 用的地方 | 怎么拿到 |
|---|---|
| op（`text.create`、`text.update` 不带像素时） | `OpContext::typeset`，由 `apply_operations` 的参数传入 |
| `text.layout` 方法 | `methods::text_layout`（`src/worker/methods/text.cpp`）取 `kernel.typeset()` |
| `text.fonts` 方法 | `methods::text_fonts`（同一文件）取 `kernel.typeset().fonts()`，已安装字体的家族与样式，§6.97 |
| PSD 导入的字体名解析 | `import_psd` → `text_from_psd`，嵌套 PSD 智能对象经 `smart_from_psd` → `decode_nested` 再传给内层的 `import_psd` |
| PSD 导出的 PostScript 名 | `export_psd` → `text_to_psd` |

所以文字调用只在同一个 Kernel 里串行，测试各自设置自己 Env 的字体目录（`env.kernel.typeset().set_font_dir(...)`），不再靠先跑的测试留下的全局状态。

**依赖与构建**：CMake 选项 `EDITOR_TEXT`（默认开）。FreeType 用 CMake 的 `FindFreetype`，HarfBuzz 用 `find_path` / `find_library`；`EDITOR_TEXT_STATIC`（默认开）优先链接 `.a` 并补上它们的私有依赖（libpng、brotli、bzip2、zlib；Apple 上加 `-lhvf` 和 CoreText / ApplicationServices 框架，Linux 上加 fontconfig）。macOS 上 HarfBuzz 由 CMake 从固定版本的源码构建（`EDITOR_HARFBUZZ_SOURCE`，Apple 上默认开，§6.80），不再链接 Homebrew 的 HarfBuzz 和 graphite2；Dopame OS 上用发行版的库：找不到静态 HarfBuzz 时 FreeType 也改用共享库（静态 FreeType 配共享 HarfBuzz 会链接失败），这时 Worker 依赖 `libharfbuzz`、`libfreetype`、`libfontconfig`、`libgraphite2` 的共享库。Debian trixie（HarfBuzz 10.2、FreeType 2.13）上 golden 的位置和像素摘要与 macOS（15.2 / 2.15）相同。关掉 `EDITOR_TEXT` 时 `text.layout` 和不带像素的 `text.create` / `text.update` 返回 `UNSUPPORTED`。

### 6.78 Blend If（混合颜色带）（`blend_if.hpp`、`blend_if_args.cpp`、`composite.cpp`、`layer_tree.cpp`、`psd_document.cpp`，里程碑 364）

- **模型**：`Layer::blend_if` 有 4 个通道（灰色、红、绿、蓝），每个通道分“本图层 / 下一图层”两侧，每侧是一个 `BlendRange{black_lo, black_hi, white_lo, white_hi}`（0–255，顺序与 PSD 字节相同；缺省 0 0 255 255）。黑点或白点没分开时 `lo == hi`；⌥ 拖动把一个点分成两半。全部为缺省时 `is_default()` 为真，合成条目不带指针，像素路径与以前完全相同（`bun run perf` 的摘要不变）。
- **权重**（`blend_range_weight`，按 8 位色阶 v 计）：
  - v < black_lo 或 v > white_hi 时为 0。
  - black_lo ≤ v < black_hi 时乘 `(v − black_lo + 1) / (black_hi − black_lo + 1)`；white_lo < v ≤ white_hi 时乘 `(white_hi − v + 1) / (white_hi − white_lo + 1)`；其余为 1。
  - 分开的点两端各算一级，这是 PhotoCraft 在 Photoshop 2025 里实测的结果（`crates/doc/src/blend_if.rs` 的 `weight_8bit`，注释引 #14855：白点 140/160 下，灰 152 显示 9/21；黑点下半端的值已是 `1 / (hi − lo + 1)`）。
  - 没分开的点是硬阈值：黑点 b 显示 v ≥ b，白点 w 显示 v ≤ w。
- **灰色**（`blend_if_gray`）：`(30 R + 59 G + 11 B + 49) / 100`，整数除法，即按 0.30 / 0.59 / 0.11 加权后“.5 向下取整”。
  - 依据也是 PhotoCraft 的 Photoshop 实测（`crates/compose/src/composite.rs` `blend_if_gray`，#9522）：纯红 66 通过黑点 20 而 65 不通过，纯蓝 251 通过黑点 28 而 250 不通过，(123,126,151) 与 (120,129,149) 都是 128。
  - Rec. 601 的 0.299 / 0.587 / 0.114 加四舍五入，在纯蓝 250 上给出 29（会通过），所以不是这个公式。
- **取值**：
  - 本图层取图层自己的直通颜色（不含不透明度、填充、蒙版）。源 alpha 为 0 的像素不判本图层。
  - 下一图层取到此为止合成结果的直通颜色。它的 alpha 为 0 时不判下一图层。
  - 两者都先量化到 8 位色阶 `floor(clamp(x)·255 + 0.5)`。
  - 总权重 k = 本图层的灰 × R × G × B，再乘下一图层的同样四项，按这个顺序相乘（WGSL 同序）。
- **合成**：k 乘进源的覆盖率（`composite_row` 里 `sa *= k`，在溶解阈值之前）。
  - 这等价于 PhotoCraft 的“合成前后按 k 线性混合”，因为每种模式的 source-over 结果对源 alpha 是线性的。所以 27 种模式和特殊八种在 Fill < 1 时的填充语义（M349：先把源拉向中性色再全强度混合，不透明度最后混入）都不变，k 与不透明度一起作用。溶解的噪声阈值比较的是乘过 k 的覆盖率。
  - 调整图层（`adjust_span`）：本图层是调整后的颜色，下一图层是调整前的颜色，k 乘进 不透明度 × 蒙版。
  - 组（`end_group`，放在 `End` 条目上）：本图层是组内合成（隔离组），或含背景的合成（穿透组，这是近似）；下一图层是组开始前的背景；k 乘进 组不透明度 × 组蒙版。
  - 剪贴组的底层：Blend If 放在剪贴组的 `End` 上，下一图层是剪贴组之下的真实背景，本图层是底层与剪贴层合成后的结果；底层自己的条目不带。被剪贴的图层在组内照常判断。
  - 向下合并（`merge_onto` → `merge_span`）用上层的 Blend If，下一图层是下层的像素。
  - 图层效果（投影、叠加等）不受 Blend If 影响。
- **16 位**：本图层和下一图层也先量化到 8 位色阶再判（PhotoCraft 对 16 位用不分级的斜坡，它也没测过）。GPU 显示用 8 位纹理，两边一致。
- **协议**：`layer.blend_if.set {blend_if}`。`blend_if` 为 `{gray|red|green|blue: {this?: [bl, bh, wl, wh], under?: [...]}}` 或 `null`（复位）。每段要求 0–255 的整数、bl ≤ bh、wl ≤ wh；未知键拒绝。节点 JSON 只在非缺省时带 `blend_if`（四个通道、两侧全部写出），日志恢复读同一格式。
- **PSD**（`psd_read.cpp` / `psd_write.cpp`）：图层记录里的 “blending ranges” 块以前读时跳过、写时长度为 0。
  - 读进 `PsdLayer::blend_ranges`。RGB 文件取复合灰 + 前三个通道，每项 8 字节（本图层 4 + 下一图层 4）。灰度文件把唯一通道的范围放到灰色（规范说复合灰在灰度 / Lab 里无意义）。CMYK / Lab 的非缺省范围报告 degraded 后丢掉（这些模式按 RGB 合成，没有对应）。
  - 写：只有非缺省才写 40 字节（复合灰 + 4 个通道，第 4 个为缺省，与 Photoshop 写的长度相同）；缺省仍写长度 0，所以没有 Blend If 的文件导出逐字节不变。组的范围放在组开始的记录上；调整图层也读写。
  - psd-tools 1.11 的 `LayerBlendingRanges` 读回我们写的 9 个图层的范围全对（`e2e/parity-cases.ts` 的 `blend-if` 用例）。
  - psd-tools 语料库 309 个文件、全部图层记录里没有一个非缺省范围，所以 PSD 对照（93 / 247）不变，地板不动。
- **测试**（`test_blend_if.cpp`，5 个）：
  - 权重的精确值：分开的黑点 10/19、白点 140/160、硬阈值。
  - 灰色公式的 8 个点，含 Photoshop 实测的纯红 65 / 66、纯蓝 250 / 251。
  - 下一图层灰色分开的黑白点：9 个色阶上的精确合成字节，以及不透明度 0.5 下的字节。
  - 本图层的红、灰、绿、蓝；下一图层的绿、蓝；隔离组与穿透组上的 Blend If；向下合并后与合并前的合成逐字节相同。
  - 坏参数被拒绝；PSD 字节布局；导出再打开后 `blend_if` 与合成都相同。
- **变异检验**（10 处，每处只跑 `editor_tests blend_if`）：10 处都有测试失败。分别是：分开的点不算两端（+1 去掉）、灰色换成 Rec. 601 四舍五入、白点分开被忽略、绿通道被忽略、下一图层的权重替换掉本图层的权重、组的 `End` 不乘、向下合并不乘、PSD 写出全 0、PSD 导入丢掉像素图层的范围、普通图层条目不带 Blend If。

### 6.79 PSD 文字图层往返：`TySh` / `EngineData`（`psd_text.cpp`、`psd_document.cpp`、`text/font_source.cpp`，里程碑 365）

PhotoCraft 对照 README C8 第二阶段、04 §6.1 / §10.2。此前 PSD 的文字图层按像素导入（报告 `type layer … imported as pixels`），编辑器的文字图层按像素导出（`saved as pixels`）；没改过的导入图层靠 M348 的保留块把原 `TySh` 写回。

- **格式**（按 psd-tools 1.11 的读写代码与语料里 Photoshop 写的文件）：图层块 `TySh` = `u16 1 · 6 个 f64 变换（xx, xy, yx, yy, tx, ty）· u16 50 · u32 16 · 文字描述符（类 TxLr：Txt 、textGridding、Ornt、AntA、bounds、boundingBox、TextIndex、EngineData）· u16 1 · u32 16 · warp 描述符 · 4 个 i32`。`EngineData` 是 `tdta` 原始数据，内容是 Photoshop 文字引擎的类 PostScript 字典：`<< /Key value >>`、`[ … ]`、`(…)` 字符串（`FE FF` 开头的 UTF-16BE，`(`、`)`、`\` 前加反斜杠）、`/Name`、整数、小数（`.5`）、`true` / `false`。文档级 `Txt2` 是同语法的全局文字数据（键是数字）。
- **EngineData 读写**（`parse_engine_data` / `write_engine_data`）：解析成 `Descriptor`（有序 JSON），字典 → 对象，数组 → 数组，整数和小数分开保存，UTF-16 字符串 → UTF-8，没有 BOM 的字符串 → `{_bytes: hex}`，名字值 → `{_name}`；嵌套上限 64。写回时用 Photoshop 的排版（制表符缩进、字典另起一行、标量数组写在一行），小数最多 8 位、去掉前导 0。Photoshop 文件解析后再写、再解析，树相同。
- **读**（`text_from_psd`）：
  - 内容是 `EngineDict.Editor.Text`，去掉结尾的 `\r`，`\r` 与 `\x03`（软回车）变成 `\n`。
  - 字符样式按 `ResourceDict.StyleSheetSet[TheNormalStyleSheet]` → `StyleRun.DefaultRunData` → 每个 run 的 `StyleSheetData` 叠加；run 长度（UTF-16 码元，与编辑器的 run 相同）截到内容长度，相邻相同的 run 合并。字体是 `FontSet[Font].Name` 的 PostScript 名，经 Worker 的字体源找到已安装的字体（CoreText `CTFontCreateWithName`、fontconfig `FC_POSTSCRIPT_NAME`、测试目录比较 `FT_Get_Postscript_Name`），取其家族名与粗 / 斜体；找不到时按名字猜（`ArialMT` → Arial，`Arial-BoldMT` → Arial 粗体，`MyriadPro-Regular` → Myriad Pro），并报告 `font … is not installed`。字号、基线偏移、固定行距乘变换的缩放；颜色 `FillColor.Values` 是 `[a, r, g, b]`；`Tracking`、`FauxBold`、`FauxItalic`、`Underline`、`Strikethrough` 直接对应。
  - 第一个 run 的样式成为层字段（`font`、`size`、`color`、`tracking`），各 run 只写与层不同的字段；只有一个 run 但带基线偏移、仿粗斜体或下划线 / 删除线时也写 `runs`。
  - 段落：取第一段（`ParagraphSheetSet` → `DefaultRunData` → 第一段）的 `Justification`（0 左、1 右、2 中、3–5 两端对齐且末行左 / 右 / 中、6 全部两端对齐）。自动行距 = 段落的 `AutoLeading` 系数（缺省 1.2）× 最大字号。
  - 点文字与框文字：`Rendered.Shapes.Children[0].Cookie.Photoshop.ShapeType` 0 是点文字，锚点 = 变换的平移；1 是框文字，`BoxBounds` 经变换给出 `x, y, box.w, box.h`。`Ornt` 为 `Vrtc` 时 `vertical`。`AntA`：`Anno` 无、`antiAliasSharp` 锐利、`AnCr` 犀利、`AnSt` 浑厚、`AnSm` 平滑。warp 的 `warpStyle`（去掉 `warp` 前缀，首字母小写，正好是 M187 的样式名）、`warpValue` / `warpPerspective` / `warpPerspectiveOther` 除以 100、`warpRotate` 给方向。
  - 图层像素仍取文件里的像素，打开后合成不变；只有改了文字才由 Worker 重画（§6.77）。
  - 仍按像素导入（原因写进报告）：变换带旋转、斜切或横纵缩放不同；路径文字或形状内文字（`ShapeType` 不是 0 / 1）；多个文字框；Photoshop 5 的 `tySh`；EngineData 读不出。
  - 打开成文字、但改了之后会变的特性，每层每种报告一次 `type layer '…': … kept only in the pixels` 或 `… when edited`：描边（`StrokeFlag`）、无填充、各段对齐不同、各段缩进或段距不同（取第一段）、带数值的自动字偶距（按 Metrics）、逐字符行距不同、全部两端对齐、平台 LCD 抗锯齿、自定义 warp（竖排框文字从里程碑 381 起按框排，§6.87）。水平 / 垂直缩放、大小写、上下标、字偶距、OpenType 开关和段落缩进 / 段距从里程碑 420 起读成字段（§6.94）。
- **写**：
  - 导入的 `TySh` 仍是受像素守卫的保留块；`LayerKept` 新增 `text`（导入时的文字 JSON），只有 generation、矢量蒙版与文字都没变时原样写出（栅格化文字不改 generation，靠这一条不再把 `TySh` 写给已栅格化的图层）。条件不满足时不报告丢弃，改由 `text_to_psd` 生成。
  - 生成的 `TySh`：变换是平移到锚点（缩放 1）；框文字 `ShapeType 1`、`BoxBounds [0 0 w h]`，点文字 `ShapeType 0`、`PointBase [0 0]`；EngineData 有 `Editor`、`ParagraphRun`（每段一个 run，带对齐）、`StyleRun`（每个有效 run 写全部字段：字体序号、字号、仿粗斜体、行距 / 自动行距、字距、基线偏移、下划线、删除线、填充颜色）、`GridInfo`、`AntiAlias`、`Rendered`，`ResourceDict` 与 `DocumentResources` 有 `FontSet`（最后加 `AdobeInvisFont`）、Normal 样式表与段落表、上下标比例；`KinsokuSet` / `MojiKumiSet` 写空数组。字体的 PostScript 名取解析到的字体文件（`FT_Get_Postscript_Name`），用的是合成粗斜体或找不到时由家族名拼出（去空格，加 `-Bold` / `-Italic` / `-BoldItalic`）。自动行距判定：行距等于 1.2 × 最大字号。`bounds` / `boundingBox` 用图层像素范围相对锚点（框文字的 `bounds` 是框）。
  - 有生成的 `TySh` 时，新式（数字键）的 `Txt2` 只替换改过图层的那个文字对象，其余字节照旧（里程碑 453，§6.111）；读不出对象的旧式 `Txt2` 在没有路径文字时不写，报告 `Photoshop's document text data (Txt2) not written because type layers changed`；全部文字层都原样写出时 `Txt2` 照旧整块写回。导出报告 `N type layers with their text and character runs`，不再报 `saved as pixels`。
- **测试**（`test_psd_text.cpp`；夹具 `psd-tools-type-layer.psd`、`psd-tools-text.psd` 取自 psd-tools 语料 96eb134，MIT 许可，见 `native/tests/fixtures/psd-tools-LICENSE.txt`）：
  - EngineData：每种值的解析、按 Photoshop 排版逐字节写回、未结束字符串报错；两个 Photoshop 文件的 EngineData 解析—写—解析相同。
  - `type-layer.psd`：打开成框文字（Arial 30、红、字距 15、居中、浑厚、行距 1.75 × 30、基线偏移 −0.59346 的 run），像素与 PSD 逐字节相同；原样保存时 `TySh`、`Txt2` 逐字节相同。`text.psd`：三段点文字、锚点 (83.812, 119.723)。
  - 编辑器里做的点文字（4 个 run：颜色、字号、仿粗体、下划线、另一字体、基线偏移、删除线、仿斜体、字距）与带 warp 的两端对齐框文字：保存、重新打开后有效 run 相同，锚点、框、对齐、行距、抗锯齿、warp 相同；再保存，`TySh` 逐字节相同。
  - 打开后改文字：写新的 `TySh`，`Txt2` 里只换这一层的对象（M453 之前不写 `Txt2`），读回是新 run；打开后直接栅格化：不写 `TySh`。把夹具的变换改成缩放 2：字号、行距、框、锚点、基线偏移按 2 倍；加上斜切：按像素导入并说明原因。
  - `test_psd.cpp` 的服务层往返：文字图层不再报 `saved as pixels`，重新打开仍是文字。

  变异测试：关掉导入，5 个测试失败；去掉文字守卫，栅格化那个失败；不生成 `TySh`，3 个失败；忽略框，2 个；不拆 run，4 个；忽略缩放、接受旋转，各 1 个；字符串不转义，2 个；照旧写 `Txt2`，1 个。
- **语料对照**（`tools/psd-oracle.py`，与 4d7b487 的 Worker 逐文件比较）：`opened` 247、`within3` 93 不变，所有文件的最大差不变（文字像素仍取文件里的）。degraded 总数 269 → 267：`type-layer.psd`、`text.psd` / `.psb`、`artboard.psd` 1 → 0，`layer_effects.psd` 35 → 24（11 个文字层），`effect-stroke-gradient.psd` 6 → 4，`fill-opacity.psd` 2 → 1；`masks.psd` / `.psb` 7 → 14 / 11 → 18、`masks2.psd` / `.psb` 1 → 2，因为原来一条 `imported as pixels` 换成了逐项说明（ProximaNova / MyriadPro 未安装、手动字偶距、全部大写、平台 LCD 抗锯齿），`masks.psd` 的两个横纵缩放不同的图层仍按像素导入；`blend-and-clipping.psd` 4 条换成 4 条“水平缩放只在像素里”。
- **psd-tools 读我们写的文件**（`tools/psd-check.py <worker> text <files>`）：编辑器里新建的 3 个 run 的文字，以及 11 个语料文件里的文字层原样保存、和把第一个字符改成另一颜色与 1.5 倍字号后保存，psd-tools 1.11 读出的 `kind` 都是 `type`，`text` 与内容相同，合并相邻 run 后的长度、颜色、字号（乘变换缩放）都相同，字体名是 PostScript 名（`ArialMT`、`Arial-Black`、`Helvetica-Bold` 等）：40 项 OK、0 个问题。
- **没做**：
  - 没有在 Photoshop 里打开过生成的 `TySh`（`KinsokuSet` / `MojiKumiSet` 为空、不写 `Txt2`，Photoshop 是否接受没有核对）。
  - 旋转 / 斜切 / 横纵缩放不同的文字、路径文字、多段落不同样式、描边没有建模；视觉字偶距存成 Metrics（§6.94）；竖排框文字按竖排点文字重排（里程碑 381 起按框排，§6.87）。
  - 写出时 `TextIndex` 一律为 0，变换只有平移；`boundingBox` 用像素范围，不是字形墨迹。
  - 有文字层改过时整份 `Txt2` 都不写，没有只更新改过的那一项（里程碑 453 起新式 `Txt2` 按对象拼接，只剩旧式具名键的 `Txt2` 仍不写，§6.111）。

### 6.80 Linux 构建与可移植性（`native/CMakeLists.txt`、`ops/op_context.cpp`、`text/font_source.cpp`，里程碑 366）

Dopame OS 是 Linux（Arch x86_64 的包），此前 Worker 只在 macOS 上跑过。里程碑 361 在 Debian 容器里看到三类问题：clang 19 要 `-Wno-pass-failed`、GCC 14 报 `-Wdangling-reference`、所有提交编辑的服务测试失败且全量运行段错误。本节记录查到的原因和修法。环境：podman 虚拟机 `dopame-build`（applehv，8 CPU / 11 GiB，宿主 Apple M 系列），Debian trixie arm64 原生运行，Arch Linux x86_64 在 Rosetta 下运行；日志摘要在 `docs/measurements/2026-11-30_linux-worker-tests.txt`。

**提交失败与段错误：clang 19 把 `Json x = {y}` 当成拷贝**。测试里普遍这样写单个操作：`d.commit({op(...)})`、`Json ops = {stroke(...)}`。nlohmann::json 的意图（也是 Apple clang 21、GCC 14 / 16、clang 23 的行为）是一个元素的数组 `[y]`；clang 19 却选了拷贝构造，`ops` 变成对象 `y` 本身，Worker 正确地回 `INVALID_ARGUMENT "operations must be a non-empty array"`。这是语言规则的变更（CWG 2137：花括号列表里只有一个与目标同类型的元素时，非聚合类仍优先 `initializer_list` 构造函数；按 clang 的 DR 状态表是 clang 20 才实现的，20 本身没有测过），不是 Worker 的平台差异。同一段探针（`Json a = {obj()}`、`Json c{obj()}`、按值传参 `take({obj()})`）在 clang 19 下都得到 `{"k":1}`，其余编译器都得到 `[{"k":1}]`。之后的段错误发生在一连串 `REQUIRE` 失败之后（最后一条输出是 `clone_stamp_samples_through_a_source_transform`），换 GCC / clang 23 后不再出现，没有逐行追。没有把测试里几百处写法改成 `Json::array(...)`：产品代码里按模式搜不到单元素花括号初始化，但搜索不能保证找全，静默地把数组变成对象的编译器不该用来构建 Worker，所以 CMake 在 clang < 20 时直接报错（Apple clang 不在此列，宿主的 Apple clang 21 行为正确；更早的 Xcode 没有验证）。

**GCC 的 `-Wdangling-reference`**（GCC 14、16，13 处）：`request_binary(c, obj, const std::string &label = "binary_index")` 返回 `c.binaries` 里元素的引用，但每次调用都为 `label` 造一个临时 `std::string`，GCC 的启发式因此认为返回的引用可能指向这个临时对象。引用实际上不悬空，但改法很便宜：`label` 改成 `const char *`，没有临时对象，告警消失，不需要压制。测试 `test_op_sweep.cpp` 里 `for (const Json &bad : {std::nan(""), HUGE_VAL, -HUGE_VAL})` 把引用绑到从 `double` 现造的临时对象上（GCC 16 `-Wrange-loop-construct`），改成显式构造 `Json`。

**clang 的 `-Wpass-failed`**：`composite.cpp`、`gradient.cpp` 里 `#pragma clang loop vectorize(enable)` 的循环会调用 libm（角度 / 径向渐变、部分混合模式）；能否向量化取决于目标平台有没有向量数学库和 clang 版本（clang 19 aarch64 Linux 报 “instruction cannot be vectorized”，Apple clang 能做）。这是优化提示没生效，不是代码问题，所以只对这两个文件、只在 clang 下加 `-Wno-pass-failed`（CMake 里有注释）。Sanitizer 构建原来的 `-Wno-pass-failed`、`-fsanitize-ignorelist` 是 clang 专有参数，GCC 不认；GCC 下改用 `-fno-sanitize=shift-base` 排除 stb_image_write 那处负数左移（GCC 没有 ignorelist，所以排除的是整个程序的这一种检查）。

**fontconfig 的“合成样式”让缺字重的斜体画成正体**（`font_source.cpp` 的 `FontconfigSource::match`）：解析字体时用 `FcFontMatch` 结果里的 `FC_WEIGHT` / `FC_SLANT` 判断要不要仿粗 / 仿斜，但发行版默认启用的 `90-synthetic.conf` 在家族没有该样式时会把匹配结果改写成 `slant = oblique`（加一个 FreeType 不用的错切矩阵）、`weight = bold`，于是 `synthetic_italic` / `synthetic_bold` 永远是 false：Linux 上这类家族的斜体 run 画成正体，M365 写 PSD 时还会把正体那个字面的 PostScript 名当成斜体的名字。现在样式从字体文件本身读（`FcFreeTypeQuery`），匹配结果只用来选文件。容器里的探针（DejaVu Sans 只装了常规和粗体）：要斜体 / 粗斜体时 `synthetic_italic` 由 0 变 1，`postscript_name("DejaVu Sans", 粗, 斜)` 由 `DejaVuSans-Bold` 变为空（按 M365 的约定，没有真字面就不写名字）。M365 新加的 `by_postscript`（`FC_POSTSCRIPT_NAME` 匹配后再核对名字）在 Linux 上第一次编译运行：`DejaVuSans`、`DejaVuSans-Bold` 解析成 DejaVu Sans 常规 / 粗体，没装的 `DejaVuSans-Oblique` 和不存在的名字返回 false。这条路径依赖系统字体，单元测试只用 `EDITOR_FONT_DIR` 的目录源，所以没有自动测试覆盖。

**检查过、在 Linux 上没有问题的平台代码**：`durable.cpp` 的 `F_FULLFSYNC` 在非 Apple 上退回 `fsync`；`memory.cpp` 的 `MAP_ANON`、`_SC_PHYS_PAGES`、`/proc/self/statm`、`malloc_trim`；临时目录用 `TMPDIR` 或 `/tmp`；源码里没有只给 ARM 的计算分支（`__aarch64__` / `__ARM_NEON` 只出现在 SHA-256 的硬件指令和 `capabilities` 里报告的 SIMD 名字）；`tools/build-native.sh` 在 Linux 上用 `nproc`、按 `uname` 选 `public/bin/linux-<arch>/`。

**macOS 打包：不再依赖 Homebrew 的动态库**。Homebrew 的静态 `libharfbuzz.a` 引用 graphite2，而 Homebrew 只有 `libgraphite2.dylib`，所以 Worker 运行时要 `/opt/homebrew/opt/graphite2/lib/libgraphite2.3.dylib`，放进应用包就找不到。Worker 只用 HarfBuzz 的核心整形接口（`hb_buffer_*`、`hb_shape`、`hb_font_*`、`hb_face_create`、`hb_blob_create_from_file_or_fail`、`hb_feature_from_string`），不用 graphite2、glib、ICU、CoreText 或 FreeType 集成，所以 CMake 选项 `EDITOR_HARFBUZZ_SOURCE`（Apple 上默认开）用 FetchContent 下载 HarfBuzz 15.2.0 的发布包（与 Homebrew 同版本，SHA-256 固定），把合并源码 `src/harfbuzz.cc` 编成静态库 `editor_harfbuzz`（`-w -fno-exceptions -fno-rtti`，单文件约 14 s），不带任何可选后端。首次配置需要联网（约 20 MB，之后缓存在 `native/build/_deps/`）；离线时可以 `-DEDITOR_HARFBUZZ_SOURCE=OFF` 退回 Homebrew 的库（又会依赖 graphite2 的 dylib）。FreeType 仍用 Homebrew 的静态库，它的私有依赖 libpng、brotli 也取静态库，bzip2、zlib 用系统的。文字 golden 不变。改后 `otool -L public/bin/darwin-arm64/editor-worker` 只有系统库：`/usr/lib/libz.1.dylib`、`/usr/lib/libbz2.1.0.dylib`、`/usr/lib/libhvf.dylib`、CoreText、CoreFoundation、CoreGraphics、ApplicationServices、`/usr/lib/libc++.1.dylib`、`/usr/lib/libSystem.B.dylib`。

**Linux 依赖**：Linux 上用发行版的共享库（`EDITOR_HARFBUZZ_SOURCE` 默认关，随系统更新）。Worker 直接依赖（`readelf -d` 的 NEEDED）`libz.so.1`、`libharfbuzz.so.0`、`libfreetype.so.6`、`libfontconfig.so.1`、`libstdc++.so.6`、`libm.so.6`、`libgcc_s.so.1`、`libc.so.6`；`ldd` 另外列出它们的间接依赖（glib、graphite2、bzip2、libpng、brotli、expat、pcre2，Debian arm64 上还有 libatomic）。

| 发行版 | 运行时包 | 构建包 |
|---|---|---|
| Arch Linux | `harfbuzz`、`freetype2`、`fontconfig`、`zlib`、`gcc-libs`、`glibc`（字体例如 `ttf-dejavu`） | `cmake`、`ninja`、`gcc`（或 `clang` ≥ 20）、`pkgconf` |
| Debian trixie | `libharfbuzz0b`、`libfreetype6`、`libfontconfig1`、`zlib1g`、`libstdc++6`（字体例如 `fonts-dejavu-core`） | `cmake`、`ninja-build`、`g++`（trixie 的 clang 是 19，不能用）、`libharfbuzz-dev`、`libfreetype-dev`、`libfontconfig-dev`、`zlib1g-dev`、`pkg-config` |

**各平台结果**（2026-11-30，Release）。先在 M361 之后的 4d7b487 上查明并修好（578 个测试），再变基到 eb073b0（加上 M363–M365，592 个测试）重跑：

| 平台 | 编译器 | 构建 | `editor_tests`（4d7b487 上 / 变基后） | `editor_e2e` |
|---|---|---|---|---|
| macOS arm64（宿主） | Apple clang 21 | 无诊断 | 578 / 578；592 / 592，`bun run check` 8 步通过 | 0 失败 |
| Debian trixie arm64 | GCC 14.2 | 无诊断 | 578 / 578（127 s）；592 / 592（52 s） | 0 失败 |
| Debian trixie arm64 | clang 19.1.7 | 现在配置即报错；加检查前 2 个文件 `-Wpass-failed`，压制后能编 | 大量提交失败后段错误（上文） | — |
| Arch x86_64（Rosetta） | GCC 16.2.1 | 无诊断 | 577 / 578（见下）；592 / 592（67 s） | 0 失败 |
| Arch x86_64（Rosetta） | clang 23.1.5 | 无诊断 | 578 / 578（93 s）；592 / 592（58 s） | 0 失败 |
| Arch x86_64（Rosetta），ASan + UBSan | clang 23.1.5 | 无诊断 | 变基后 592 / 592（211 s），没有 ASan / UBSan / LeakSanitizer 报告 | 0 失败 |
| Debian trixie arm64，ASan + UBSan | GCC 14.2 | 失败：`-Werror` 下 GCC 的流分析告警误报（下文） | — | — |

变基后 Debian 上用 `tools/build-native.sh` 也走通了：ctest 两项通过，产物复制到 `public/bin/linux-arm64/editor-worker`。

4d7b487 上 Arch GCC 唯一的失败是 `every_op_survives_adversarial_arguments` 的时间上限（`slowest < 10000 ms`）：最慢的一例是 `filter.apply` 的 187 个参数键各填一个 7 万元素的数组（约 1300 万个数），时间主要花在测试和 `Service::open` 对这条请求的 JSON 序列化与解析上（宿主 `sample`：`Service::open` 里的 `Json::parse` 占 82 % 样本；Worker 自己报 `worker_ms` 260）。那次是 13.1 s，当时另一个容器在编译；这个测试的最慢一例在宿主上 6.5 s，Debian arm64 里 1.8–6.7 s，Rosetta 下变基后 GCC 3.3 s、clang 2.3–3.1 s，随机器负载变化很大。没有放宽这个上限；它量的是 JSON 处理速度，不是 x86_64 代码路径的问题。原生 x86_64 机器上没有跑过。

**`editor-bench --gate` 的跨平台对照**（`--iterations 5`，三处都是 5 次，因为 `doc edit.commit stroke.apply` 的摘要随次数变化）：24 个输出摘要在 macOS arm64（Apple clang）、Debian arm64（GCC 14）、Arch x86_64（clang 23，Rosetta）上全部相同，即同样的输入在三个平台上得到逐字节相同的像素。时间只作基线、不能与 macOS 比（虚拟机 8 个 vCPU，Debian 那次另一个容器在编译，load 5.1；x86_64 是模拟的）：

| 用例（中位数 ms） | macOS M 系列 | Debian arm64 虚拟机 | Arch x86_64 Rosetta |
|---|---|---|---|
| stroke 2000 dabs empty layer 4096 | 7.5 | 12.1 | 10.0 |
| transform rotate 15 bicubic 4096 | 37.6 | 102.6 | 117.1 |
| filter gaussian_blur r8 2048x1536 | 14.3 | 56.9 | 39.2 |
| filter surface_blur r10 t25 2048x1536 | 140.5 | 381.3 | 393.2 |
| adjust hue_saturation 4000x3000 | 18.9 | 42.8 | 49.6 |
| layer style all effects 2048 | 43.5 | 159.4 | 103.0 |
| doc edit.commit stroke.apply 2000 dabs 4096 | 9.9 | 37.6 | 27.6 |
| doc document.export_png 5 layers 4096 | 283.3 | 456.7 | 396.4 |
| psd document.open 5 layers 2048 | 42.8 | 148.9 | 100.6 |
| journal edit.commit 60-dab stroke | 1.64 | 5.23 | 5.74 |

全部 24 项在 `docs/measurements/2026-11-30_linux-worker-tests.txt`。

**Sanitizer 构建**：clang 23 的 ASan + UBSan 构建在 Arch x86_64（Rosetta）上通过，Linux 上 LeakSanitizer 默认开启（macOS arm64 上没有），也没有报告泄漏。GCC 的没有跑通：clang 专有的 `-Wno-pass-failed`、`-fsanitize-ignorelist` 现在只给 clang，GCC 改用 `-fno-sanitize=shift-base`。GCC 14 带 `-fsanitize=address,undefined` 时在 `-Werror` 下报出 Release 构建没有的流分析告警：`psd_layers.cpp` 的两个 `a[0] < b[0]` 排序比较器被相同代码折叠合并后 `-Warray-bounds` 误判越界，`deep_ops.cpp` 对只有一个元素的 `OpSpec` 初始化列表报 `-Warray-bounds`，关掉它之后又报 `-Wstringop-overread`。按“同一检查两种修法都失败就停”的规则，没有再加第三个压制，CMake 里也没有留下这两次尝试；在 Linux 上做 sanitizer 检查请用 clang ≥ 20。

### 6.81 对象选择与选择主体在 24 MP 上：分块并行的带内割、稀疏的带运算、按颜色屏障播种（`grabcut.cpp`，里程碑 367）

M360 在应用里量到 6000 × 4000 马的照片上框住整匹马（窗口就是整幅图）中位 418 ms、选择主体 580 ms，目标是 300 ms。本节先记录时间花在哪里，再记录改法。机器是 Apple M4（10 核），整晚有一台 Dopame OS 虚拟机占着约 6 个核（`Virtualization.framework` 进程 330–590 % CPU），1 分钟负载 4–15，所以下面每个数都带负载，A / B 交替跑。照片是 M360 用的 1024² 白马图（`FlowEdit/Data/Images/horse.png`）用 `sips -z 4000 6000` 拉伸到 6000 × 4000。

**时间花在哪里（M360 的代码，`editor-bench --object --image horse --box 200 800 5300 2700`，负载约 11）**：

| 阶段 | 框住整匹马 | 选择主体 |
|---|---|---|
| 读工作图（步长 20，300 × 200） | 20–26 ms | 18 ms |
| GMM（k-means + 学习） | 7–8 ms | 11 ms |
| 粗层割（7.2 万 / 17.8 万节点，2 / 3 轮） | 52–66 ms | 31–33 ms |
| 逐级细化 20 → 5 → 1（带内 25.0 万 / 22.2 万节点，103 / 80 块瓦片） | 398–450 ms | 330–368 ms |
| 合计 | 483–557 ms | 405–451 ms |

火焰图（`docs/measurements/flame-object-24mp-m367-before.svg`，`--loop object-box` 9 s）里主线程 56 % 在 BK（`augment` 27 %、`adopt` 21 %），23 % 在 `read_working`。细化里原图那一级单独计时：放大 + 分配 16 ms、整幅 24 MP 的膨胀 20 ms、逐像素扫带并逐个 `mark_rect` 30 ms、带内割约 45 ms、`finish_cover` 9 ms。带内割是一个 20 万节点的图，在一个线程上解。

应用里（新代码，Worker 的火焰图 `docs/measurements/flame-object-24mp-m367-app.svg`，连续 6 次框选 + 选择主体）：提交作业线程 96 % 的样本在 `object_select` / `subject_select` 里，`mask_from_bytes`、`opaque_coverage`、journal 追加、SHA-256 合计不到 4 %，所以 Worker 端没有分割以外的热点。页面上一次提交之后还有两次 `selection.read`（4 MB 和 8 MB，各 35–45 ms，负载 12 时一次到 100 ms）和回执 50–60 ms，即“松手到显示”比 Worker 时间多 40–75 ms，这部分本里程碑没有改。

**改法一：带内割切成重叠的块并行解**。带上的成员按 32 px 的格子分桶；每 8 × 8 个格子（256 px，`GrabCutTuning::cut_block`）是一块，块向四周多取一圈格子（32 px，`cut_overlap`）建一个独立的图：块外的带成员和带外像素都按当前标签当作源 / 汇容量（与原来带外邻居的处理相同），用 BK 解，只写回块核心里的结果。各块之间没有依赖，`parallel_for` 并行。带整个放得进一块时（小图、测试里的小场景）只有一块，结果与原来逐位相同。最小割在局部由带外的标签决定，32 px 的重叠足以让块边上的结果和整图一样：3000 × 2000 合成场景 44 块，与一次整图割相比 0 / 201 万像素不同（重叠为 0 时 28 个不同，测试 `grabcut_band_cut_in_overlapping_pieces_matches_one_whole_band_cut` 抓得到）；马的照片上框住整匹马 145 / 448 万、选择主体 71 / 363 万像素不同，马头 0。

**改法二：带的其余运算只碰带附近**。粗层非混合格子按行 `memset` 填；带的膨胀只在“自己或邻居有带像素”的 32 px 块里做（半径 > 8 时退回整幅膨胀）；带成员按条带并行扫描，每次比较 8 字节跳过空白；瓦片先记一张标记表再一次分配，瓦片读取并行。按条带读工作图改成各条带并行读、按整数累加预乘颜色（只给 GrabCut，快速选择仍用原来的 `read_working`，性能门的摘要不动）。读取器在线程池的线程里并发调用；`read_pixels` 与 `composite_region` 只用线程局部的暂存，可以并发。

改完（负载 4，`editor-bench`）：框住整匹马 128 ms（读 27、GMM 6、粗层割 41、细化 72，其中瓦片 1.4、带内割 40 ms，94 块），选择主体 93 ms。

**选择主体的种子：颜色屏障**。马尾是浅橙色，和图下边的枯草几乎同色，边框颜色模型认为它是背景，GrabCut 的背景模型也一样，所以 M360 漏掉马尾。颜色模型分不开，但马尾和下边的枯草之间隔着一大片深绿：从图边走到马尾，路径上的颜色范围很大。现在给工作图算一张最小屏障距离（Minimum Barrier Distance，Zhang、Sclaroff、Lin、Shen、Price、Mech，“Minimum Barrier Salient Object Detection at 80 FPS”，ICCV 2015 的 FastMBD 光栅扫描，正反各 3 遍）：种子是参与背景模型的那几条边的最外一圈，路径的屏障是各通道“最大 − 最小”中的最大值。种子分数改为

`score = max(颜色分 / 颜色分的最大值, max(0, 屏障 − 0.45) / 0.55) × 中心高斯`

颜色分是原来的 `max(0, −log p_border − q95)`；除以最大值不改变只有颜色分时的 Otsu 结果。马尾在照片上的屏障是 0.55，乘上中心先验后低于 Otsu 阈值，只有亮的 18 % 进了种子，GrabCut 照样把它丢掉；所以再从强种子出发，向“屏障 > 0.45 且分数 > 0.3 × 阈值”的相连像素漫水（滞后阈值），马尾整条进种子，GrabCut 的前景模型学到它的颜色，最后保留下来。漫水只走屏障高的像素：不加这个限制时，低对比度场景（主体颜色接近背景）的 IoU 从 0.991 掉到 0.980。

- 新测试（`meadow` 场景：深绿纹理背景，下面 1/8 是枯草色条，白色主体左边连着一条尾巴）：尾巴与枯草同色 0.783 → 1.000（下边的枯草仍不选）；尾巴颜色更暗（屏障弱）只靠屏障 0.732、加漫水后 1.000。
- 中心先验：M360 的变异检验里去掉它没有测试失败。在选择主体的最终结果上很难构造出只由中心先验决定的场景（同色的两个物体 GrabCut 会都选回来，颜色更“响”的偏心物体不管有没有先验都会赢），所以改为直接测种子分数：新的 `subject_seed_score` 返回工作图上的种子分数，两块完全相同的色块，居中的分数 0.744、偏到左上的 0.396（比值 1.88）；σ 设成 1000（等于去掉先验）时比值 0.94，测试要求 ≥ 1.5。
- 变异：屏障阈值设 0（关掉屏障）两条新测试失败；漫水关掉（倍数 1.0）“暗尾巴”失败；默认 σ 改成 1000 两条尾巴测试失败。M360 的 14 个 IoU 打印值全部不变。
- 照片上（`editor-bench --dump` 的叠加图，界面截图 `docs/measurements/2026-11-30_select-subject-24mp-m367-*.png`）：马尾、笼头都选上了，枯草、花都没有选；黑色马蹄部分选上、部分没有。
- 代价：马尾进来后 GrabCut 多跑两轮（3 → 5 轮，粗层累计节点 17.8 万 → 29.7 万），细化的带也长了（22.2 万 → 25.1 万节点）。屏障与漫水本身在 300 × 200 的工作图上，没有单独计时（“GMM”一栏含种子和每轮的 GMM，11 → 13–15 ms）。

**结果（Worker 算子，`editor-bench`，6000 × 4000 马，每格 9 次的中位数，main 与本分支交替 2 轮）**：

| 场景 | main 176aa18（负载 5.8–6.1） | 本分支（负载 5.8–6.2） | 并行读取前的本分支 vs main（负载 11–15） |
|---|---|---|---|
| 框住马头（1260 × 1590） | 233 / 234 ms | 195 / 207 ms | 241、285 vs 273、319 ms |
| 框住整匹马 | 502 / 496 ms | 250 / 207 ms | 361、314 vs 661、691 ms |
| 选择主体 | 409–451 ms | 188–216 ms | 350、307 vs 538、654 ms |

负载 4 时本分支框住整匹马 128 ms、选择主体 93 ms（马尾修正之前）。并行的部分在负载高时收益小：负载 12–15 时同一场景是负载 4 时的 2.5–3 倍。峰值 footprint（`/usr/bin/time -l`）483 → 489 MB：新增的是每块的局部图和 32 px 块的膨胀缓冲，整窗数组没有增加。火焰图（改完，`--loop`）：`docs/measurements/flame-object-24mp-m367.svg`、`flame-subject-24mp-m367.svg`。

**界面端到端**（`acdev-o22`，Bun 1.4.5，页面 `?perf` 的 `[perf] gesture`，松手到显示新选区的那一帧；同一个开发会话里交替换 Worker 二进制、重开照片，每个 Worker 6 批 × 3 次（本分支前 4 批是 `84f9460`，后 2 批是 `404d00b`），日志 `docs/measurements/2026-11-30_object-24mp-m367-ab-app.txt`）：

| 场景 | main p50 / p90 | 本分支 p50 / p90 | Worker p50（main → 本分支） |
|---|---|---|---|
| 框住马头 | 259 / 314 ms | 231 / 275 ms | 245 → 212 ms |
| 框住整匹马 | 630 / 764 ms | 324 / 403 ms | 576 → 270 ms |
| 选择主体 | 520 / 573 ms | 317 / 405 ms | 471 → 262 ms |

负载：main 的批次 5.1–12.6，本分支 4.1–9.5。分批看本分支（整匹马 / 选择主体 p50）：负载 4–9.5 的一批 250 / 254 ms，负载 5.2–6.6 的一批 324 / 323 ms，负载 5.9–7.4 的一批（最终版本）363 / 333 ms；同批的 main 450–652 / 331–520 ms。所以 300 ms 只在负载最低的一批里达到，合计 p50 约 320 ms，没有达到目标。应用里的 Worker 时间比负载相近的 `editor-bench` 算子时间多 20–40 %（最终版本那两批应用里 Worker p50 296 / 265 ms，负载 5.9–7.4；`editor-bench` 在负载 5.8–6.2 时 207–250 / 188–216 ms），原因没有查清：应用里 Worker 作业线程 96 % 的样本在分割里，差别不在提交路径上。

**没做**：粗层割仍是单线程 BK，每轮 15–36 ms（看负载），选择主体要跑 5 轮；没有试图重用上一轮的搜索树（Kohli–Torr 动态图割）、也没有减少轮数。原分辨率的四个整窗数组（区域、标签、带、覆盖，各 24 MB）仍然分配和遍历。页面上的两次 `selection.read` 和回执没有动。`bun run perf` 没有加对象选择的用例：虚拟机一直占着约 6 个核，即使 1 分钟负载偶尔低于 10，录下来的基线也不能代表这台机器。

### 6.82 PSD 按条带流式解码进瓦片（`psd_read.cpp` `psd_layer_rows` / `psd_composite_rows`、`compression.cpp` `InflateReader`、`psd_document.cpp` `import_psd`，里程碑 369）

以前 `read_psd` 先把每个图层的每个通道解成整块平面（16 位时高、低字节各一块），再组装成整块 `pixels.w × pixels.h × 4` 的 RGBA（16 位再加一块低字节 RGBA），`import_psd` 再用 `write_pixels` 把整块写进瓦片：解码出来的整块与最终的瓦片同时存在，8192² × 8 层的文件峰值 footprint 5.3 GB，而打开后的文档只占 1.8 GB。现在打开文件走 `PsdPixels::Streamed`，做法与 §6.4 的流式 PNG 相同：解码器按条带交出 RGBA 行，`RowSink` 直接写进图层瓦片。

```
read_psd(Streamed)                       import_psd
  解析记录、校验每个通道的结构            每个像素图层：
  （raw 长度、RLE 行长度表、ZIP 比例）      psd_layer_rows ─┬─ 条带 k：各通道解出 n 行（并行）
  只记下通道偏移 PsdChannelData            │                ├─ 组装 n 行 RGBA（+ 低字节，并行）
  蒙版 / alpha 通道照旧解成字节            │                └─ RowSink → write_pixels / write_plane
  合并图只记 PsdComposite                  没有图层：psd_composite_rows，同上
```

- **条带**：条带边界对齐画布上的瓦片行（图层从 `pixels.y` 开始，第一条只解到下一个 256 的倍数），所以画布内的每块瓦片只被写一次（画布外的图层写进图层大小的临时 `Raster`，起点不是 256 的倍数时一块瓦片最多被两条写）。每条里每个通道一个条带缓冲（`n × rect.w × bpc`），再加一条 RGBA（16 位再加一条低字节）：8192 宽、4 个 8 位通道约 16 MB，与 PNG 的 2 × 8 MB 同一量级。
- **三种压缩**：raw 按行偏移直接拷贝；RLE 在 `read_psd` 里就把每通道的行长度表变成行起点（`rle_rows`，同时做原来的“行长度短于最短可能 / 超出通道”检查），所以任意行可以单独解，条带内按 16 行一组和通道一起并行；ZIP 只能顺序解，每个通道一个 `InflateReader`，跨条带保持 zlib 状态，条带内各 ZIP 通道并行。ZIP 预测（压缩 3）逐行还原，与以前一样。
- **逐字节相同的规则**：通道到 RGBA 分量的映射（`layer_lane`：-1 → alpha，灰度只取 0 号并复制到 RGB，RGB 取 0–2，其余通道解码但不用）、16 位取高字节、低字节进低平面、没有 -1 通道时 alpha = 255、按 `kMaxOffCanvas` 裁剪的 `pixels`，都与 `Buffers` 路径一致。合并图：颜色通道 16 位取高字节，透明度通道四舍五入到 8 位后除掉白底，没有透明度且 16 位时给低平面；Bitmap（按行字节宽解 1 个通道再拆位）、Indexed（调色板、`palette_count`、透明索引）在同一个组装函数里。
- **错误**：结构性错误（截断、行长度表不对、未知压缩、ZIP 长度不可能、合并图越界）仍在 `read_psd` 里报，消息不变。只有解码时才看得出的两种——PackBits 行不够长（`PSD RLE row is shorter than the layer width`）和 zlib 数据坏（`PSD ZIP channel data is corrupt`）——推迟到条带解码时，`import_psd` 抛 `PsdDecodeError`（`INVALID_ARGUMENT`，消息与以前相同）；嵌入的 PSD（智能对象内容，`decode_nested`）捕获它，和以前 `read_psd` 失败一样退回像素。为了让坏文件与以前一样失败，`pixels` 之外的行（离画布超过 32768 px 的部分、整个落在范围外的图层）和不对应分量的通道也照样解码（只是不写），ZIP 流读到通道末尾。
- **没有流式的部分**：图层蒙版（-2 / -3）和 alpha 通道仍解成整块字节再 `mask_from_bytes`（1 字节 / 像素，是 RGBA 的 1/4；里程碑 374 起蒙版和 alpha 通道改为导入时逐个解码，同一时刻只有一块，§6.83）；部分落在画布外的图层先写进图层大小的临时 `Raster` 再 `scatter_content`，这一层的瓦片短时间有两份。`PsdPixels::Buffers` 保留：测试直接检查 `PsdLayer::rgba`，它也是下面对照测试的参照。
- **合并图通道不够**：RGB 文件的合并图少于 3 个通道（或灰度 0 个）时，以前按空平面下标读（未定义行为），流式路径直接报 `PSD composite image has fewer channels than its color mode needs`。
- **估算**（§6.70）：`estimate_psd` 不再加 `w·h·4`（16 位 ×2）解码缓冲，只算瓦片网格。

**对照**（`tests/document/psd/test_psd_stream.cpp`）：同一文件分别用 `Buffers` 与 `Streamed` 读入并 `import_psd`，比较每个图层的瓦片（逐块 SHA-256 与 `bounds`，空指针也要一致）、低平面、画布外像素与它的框、蒙版、alpha 通道和导入报告。合成文件 30 个：8 / 16 位 × raw / RLE / ZIP / ZIP 预测 × PSD / PSB，每个 517 × 301（不是 256 的倍数），7 个图层（铺满、无 alpha 且下边出画布、带蒙版且上边出画布、空图层、整个在 32768 px 之外、1 × 1 带一个多余通道、2 × 300 竖条）；灰度图层文件；无图层的 RGB / RGBA / 灰度 + alpha 合并图（raw、RLE、8 / 16 位）；Bitmap；带透明索引的 Indexed。另有坏 RLE 行与坏 ZIP 流两个文件：两条路径都失败，消息相同。真实文件：`tests/fixtures` 的 4 个和 psd-tools 语料（`PSD_CORPUS` 或 `~/.cache/dopame/psd-tools-96eb134`，在时）309 个，能导入的 273 个全部相同。变异检验：把流式路径的 16 位低字节改一个像素、把合并图透明度改成不四舍五入，30 个合成文件里 12 个报不同。

**测量**（Apple M4 10 核 16 GB，同机另有一个 Dopame OS 剖析任务，1 分钟负载 4.9–8.2；`tools/measure-open.py --export '' --vmmap`，上传后 `document.open` 的 `worker_ms`，峰值是 `vmmap` 的 `Physical footprint (peak)`；main 0391c2c 与本分支交替三轮，原始输出 `docs/measurements/2026-12-01_psd-stream-ab.txt`；测试文件由 `tools/make-layered-psd.py` 生成）：

| 文件 | 峰值 footprint | 打开后 footprint | `document.open` |
|---|---|---|---|
| 8192² × 8 层 8 位 RLE（噪声，1.55 GB；一层出右上、一层大部分出左下、一层空） | 5.3 → 1.8 GB | 1.8–5.4 → 1.86 GB | 5016–6400 → 2584–4898 ms |
| 8192² × 3 层 16 位 RLE（1.15 GB） | 4.5 → 1.6 GB | 3.6–4.2 → 1.12 GB | 2626–4050 → 747–1324 ms |
| psd-tools 语料 309 个文件依次打开（269 个能开） | 168 → 138 MB | — | 合计 659–700 → 674–695 ms |

“打开后”以前忽高忽低，是因为整块缓冲释放后堆什么时候还给系统不定；现在打开后的 footprint 就是瓦片本身。之后的峰值（1.8 GB / 1.6 GB）与打开后的文档只差条带缓冲和 journal 写瓦片包的缓冲。

火焰图（`sample` 14 s，全部线程，去掉空闲栈；`docs/measurements/2026-12-01_psd-stream-flame-{before,after}.svg`）：以前 `packbits_decode` 占忙碌样本 47 %、`write_pixels` 把整块缓冲拷进瓦片 27 %、清零整块缓冲（`bzero`）6 %、journal 给新瓦片算 SHA-256（`Kernel::hash_tiles`）10 %；现在 `packbits_decode` 70 %（其中 55 % 是它对每个 ≤ 128 字节的字面段调用的 `memmove`，噪声图几乎全是字面段；`memmove` 里也包括第一次读映射文件页面的缺页），`write_pixels` 4 %，`hash_tiles` 10 %，组装 RGBA 行 5 %。**之后的热点是 PackBits 解码本身**（`compression.cpp` `packbits_decode`）。

### 6.83 PSD 打开：PackBits 块拷贝、pread 读条带、一遍交错、蒙版与 alpha 通道逐个解码（`compression.cpp` `packbits_decode`、`mapped_file.cpp`、`psd_read.cpp`、`psd_document.cpp`，里程碑 374）

§6.82 之后 8192² × 8 层文件打开时，火焰图里 `packbits_decode` 占忙碌样本 70 %，其中 `memmove` 56 %。拆开量（临时插桩的构建，没有提交：给条带解码任务和组装任务各计线程时间）发现两件事：PackBits 本身不慢，`editor-bench --packbits` 从堆里解这个文件单线程 14.6 GB/s、10 线程 93 GB/s，整份文件 0.13 线程秒；慢的是十个线程同时第一次读映射文件的缺页，同一个文件解码任务的线程时间在 0.9 s 与 10.4 s 之间跳（`memmove` 的样本其实是停在缺页里）。另外把各通道组装成 RGBA 行用了 1.3 线程秒，比解码还多。

- **PackBits**（`packbits_decode`）：以前每段（≤ 128 字节）调一次 `memcpy` / `memset`。现在字面段按 16 字节块拷贝、重复段用 16 字节块填，条件是长度向上取整到 16 后源和目标行里都还放得下；多写的部分在本行之内，由下一段覆盖，不会写到行外。放不下（行尾、源数据末尾）时退回 `memcpy` / `memset`。所有边界检查不变：源不够时返回 false，`-128` 跳过，输出必须正好填满。
- **pread 代替缺页**：`MappedFile` 映射后保留文件描述符，多了 `read(offset, size, dst)`（`pread`，处理 `EINTR` 和短读，越界返回 false）。`PsdDocument::fetch` 不为空时（只有 `Kernel::stage_open_asset` 设置它），流式解码里的 RLE 通道把一个任务要解的 16 行的压缩字节（行起点表在 `read_psd` 里已经算好，`rows[y0]` 到 `rows[y0 + n]`）一次读进按任务编号复用的缓冲再解，raw 通道直接读进条带。读失败抛 `PSD file could not be read`（`PsdDecodeError`）。ZIP 通道和嵌入的 PSD（智能对象，内容本来就在内存里）不设 `fetch`，仍然直接读内存。`read_psd` 校验结构、读行长度表仍然经映射，只碰文件的一小部分。
- **一遍交错**：以前每个通道单独扫一遍行，跨 4 字节写一个分量，灰度在循环里再复制两次，开始前还把整条清零。现在先为 R、G、B、A 各选一个来源通道（同一分量有多个通道时取最后一个，与以前“后写覆盖”相同；灰度的 G、B 取 0 号；没有的颜色分量指向全 0 行，没有 alpha 指向全 255 行），每行一遍写四个分量（`interleave_lanes<1 / 2>`，16 位时高字节、低字节各一遍），不再清零。
- **蒙版逐层解码**：`Streamed` 时 `read_psd` 以前把所有图层的蒙版（-2）和真实蒙版（-3）一起解成整块字节，`PsdDocument` 一直拿着到导入结束：每个带蒙版的图层每个蒙版像素 1 字节同时在内存里。现在 `read_psd` 只用 `plan_channel` 校验结构（消息相同），在 `PsdMask` 里记下 `deferred`、`offset`、`length`；`import_psd` 建某个蒙版的瓦片之前才调 `psd_mask_bytes` 解这一块，建完就释放。导入用不到的蒙版（同一图层有 -3 时的 -2）在导入最后解一遍再丢，所以坏蒙版仍然让打开失败，消息与 `Buffers` 相同。不是按条带流式：同一时刻最多一块蒙版字节（8192² 是 64 MB）。
- **alpha 通道逐个解码**：合并图后面的 alpha 通道（有名字的额外通道）以前也在 `read_psd` 里全部解成整块画布字节。现在 `Streamed` 时 `read_psd` 只检查（数据在文件内、RLE 行长度表，消息相同），记进 `PsdDocument::alpha_sources`（压缩方式、数据起点与长度、行长度表位置）；`import_extras` 建每个通道的瓦片前调 `psd_alpha_bytes`（把行长度表和数据拼成一个通道再 `decode_channel`，与 `Buffers` 相同）。有图层的文件不读合并图本身（`parse_merged` 的 `composite` 为 false），但 alpha 通道照样要读，所以延迟解码看的是像素方式，不是 `composite`。

**对照与测试**：`test_psd_stream.cpp` 现在三方比较：`Buffers`、`Streamed`、`Streamed` + `fetch`（从内存拷贝的 fetch），30 个合成文件、fixtures 4 个、psd-tools 语料 309 个（能导入的 273 个）全部相同。新测试：两个带蒙版的图层在 `Streamed` 下是 deferred、导入与 `Buffers` 相同，损坏的蒙版行两条路径失败消息相同；无图层 / 有图层 × raw / RLE、带两个命名 alpha 通道的文件同样延迟解码、结果相同，坏的 RLE 行失败消息相同（合成文件因此多了 1006 资源）；fetch 始终失败时 raw 和 RLE 图层都报 `PSD file could not be read`。`test_psd.cpp` 的 PackBits 测试拿以前的实现当参照，跑 20000 个随机与损坏的流（截断、改字节、整段随机、要求的行长与编码时不同），返回值和输出字节都相同，行外的 64 字节哨兵不变；源和目标另用正好大小的堆块再解一遍，给 ASan 查越界。变异检验：16 位低字节取成高字节、灰度的 B 不复制、缺 alpha 填 0，合成文件分别报 87 / 131 / 214 处不同。`editor-bench --packbits` 对四组数据（下表）打印解出的所有行的 SHA-256，新旧解码器相同。8192² × 8 层、16 位、每层带蒙版、带 8 个 alpha 通道四个大文件经 Worker 逐层 `layer.read`（0 级整幅）、`mask.read`、`channel.read` 的 SHA-256，main 与本分支相同（`docs/measurements/2026-12-01_m374-layer-reads.txt`）。ASan + UBSan 构建（`native/build-asan`）下 `editor_tests` 全部 603 个通过，包括 `psd`、`packbits` 和对抗参数扫描 `every_op_survives_adversarial_arguments`，没有 ASan / UBSan 报告。

**测量**（Apple M4 10 核 16 GB；同机有另一个编辑器代理在工作，1 分钟负载 4–10，蒙版那组 13–19；原始输出在 `docs/measurements/2026-12-01_m374-*`）。

PackBits 单线程、从堆里解（`editor-bench --packbits <集合> --threads 1`，`…-packbits-micro.txt`）：

| 数据 | 压缩 → 解出 | 以前 | 现在 |
|---|---|---|---|
| 8192² × 8 层 8 位噪声（`tools/make-layered-psd.py`） | 1360 → 1792 MiB | 14.6 GB/s | 20.5 GB/s |
| 8192² × 3 层 16 位 | 759 → 1024 MiB | 4.8 GB/s | 8.1 GB/s |
| 合成短段（4096 行 × 8192，段长 1–10，一半重复） | 23 → 32 MiB | 0.81 GB/s | 2.5 GB/s |
| psd-tools 语料 221 个有 RLE 的文件 | 4.9 → 99.7 MiB | 12.4 GB/s | 17.0 GB/s |

`document.open`（`tools/measure-open.py --export '' --vmmap`，main 12e10ca 与本分支交替三轮，`…-open-ab.txt`；蒙版文件两轮，`…-masks-ab.txt`）：

| 文件 | `document.open` | 峰值 footprint | 打开后 footprint |
|---|---|---|---|
| 8192² × 8 层 8 位 RLE（1.55 GB） | 2844–3417 → 1792–2446 ms | 1.8 → 1.8 GB | 1856 → 1878–1881 MB |
| 8192² × 3 层 16 位 RLE（1.15 GB） | 784–1095 → 591–640 ms | 1.6 → 1.6 GB | 1122 → 1140 MB |
| 8192² × 8 层、每层一个椭圆蒙版（1.51 GB，`--masks`） | 2800–3904 → 2854–3026 ms | 2.2–2.3 → 1.9–2.0 GB | 2302 → 1995 MB |
| 8192² × 8 层 + 8 个 alpha 通道（1.56 GB，`--alphas`；两轮，`…-alphas-ab.txt`） | 2003–2225 → 1633–1947 ms | 2.4 → 1.9 GB | 2431 → 1991 MB |

打开后多出的约 20 MB 是按任务复用的压缩字节缓冲和条带缓冲释放后留在 malloc 里没有还给系统的部分（解码期间的峰值没有变）。蒙版那组负载 13–19，时间没有可比性，只看内存。`bun run perf` 里 `psd document.open 5 layers 2048` 24.4–24.6 → 20.9–21.2 ms（交替两轮，`…-perf-ab.txt`）。

火焰图（`sample` 9 s，全部线程，去掉空闲栈和上传；`…-flame-main.svg`、`…-flame-m374.svg`）：main 这一次忙碌样本 15890 个，`packbits_decode` 70 %（`memmove` 56 %），与 §6.82 相同；本分支 3710 个，`packbits_decode` 3.7 %，组装行 4.4 %。**之后的热点是 journal 给新瓦片算 SHA-256**（`Kernel::hash_tiles` → `Sha256::compress`，63 % 的忙碌样本；在任务线程上也占打开时间的一半以上），其次 `write_pixels`（18 %）。

**没做**：蒙版和 alpha 通道是逐块解码，不是按条带（同一时刻一块，8192² 是 64 MB）；ZIP 通道仍从映射读（没有大 ZIP 文件的测量）；部分在画布外的图层短时间两份瓦片（§6.82）没有动；`MADV_SEQUENTIAL` 对十个线程交错读的影响没有单独量清楚（把它换成 `MADV_NORMAL` / `MADV_WILLNEED` 的两个试验版本时间波动太大，没有结论），pread 之后像素数据不再经映射读，这个问题绕开了。

### 6.84 渐变插值方法 Perceptual / Linear / Classic（`gradient.cpp` `gradient_lut`、`effects.cpp` `overlay_table`，里程碑 377）

```
色标 sRGB 8 位 ──gradient_to_space(method)──▶ 空间值 ──sample_stops（中点弯曲 u）──▶ 插值 ──gradient_from_space──▶ 4096 × RGBA 表
不透明度色标 ────────────────────────────────────────────────────────────────────────▶ 线性插值（三种方法相同）
```

- Classic：直接在 sRGB 编码值上插值（以前唯一的做法，也是 Photoshop 2022 及以前的做法）。
- Linear：先按 IEC 61966-2-1 解码成线性光（`v ≤ 0.04045 ? v/12.92 : ((v+0.055)/1.055)^2.4`），插值后再编码（`v ≤ 0.0031308 ? 12.92 v : 1.055 v^(1/2.4) − 0.055`，先夹到 0..1）。黑→白中点 = 0.7354（188）。
- Perceptual：线性光再转 Oklab（Björn Ottosson 2020：M1 到 LMS、立方根、M2 到 Lab；逆变换立方、再乘逆矩阵），在 Oklab 上插值，回线性光、编码、夹到 0..1。黑→白中点 = 0.3887（99），红→蓝中点 = (0.5503, 0.3256, 0.6366)。Photoshop 只说 Perceptual 是“按人眼感知”混合、Linear 是“线性光”，没有公开公式；Oklab 是我们的选择，没有拿 Photoshop 画出的像素核对过（这台机器上没有 Photoshop）。文档颜色值一律当 sRGB 处理（工作空间不是 sRGB 时是近似）。
- 两色渐变（`from` / `to`）选了 Linear / Perceptual 时，Worker 用 `two_color_stops` / `two_alpha_stops` 合成两个色标走查表路径；Classic 仍走原来的 `mix(from, to, t)`，旧 journal 与 PSD 逐字节不变（`interpolation` 缺省 = `classic`，Classic 时快照与 PSD 都不写这个键，perf gate 的摘要不变）。
- 页面：`model/gradient.ts` 的 `toGradientSpace` / `fromGradientSpace` / `gradientTable` 是同一套公式（同样的常数）；`layerTree.ts` `stopsTable` 对非 Classic 的两色叠加也建表，GPU 走已有的 `grOn = 2 + LUT 基址` 查表路径，WGSL 没有改动（插值只改表的内容）。C++ 金标准测试 `gradient_interpolation_methods_match_reference_values`（`tests/operators/paint/test_fill.cpp`）与页面 `model/gradient.test.ts` 用同一组参考值（由独立的 Python 脚本按上面的公式算出，表第 2048 项，容差 2e-3），另外各自测往返误差 < 2e-4。
- PSD：渐变叠加、描边渐变、渐变填充图层的描述符读写 `gradientsInterpolationMethod`（枚举类型 `gradientInterpolationMethodType`，`Perc` / `Lnr ` / `Gcls`；按 ag-psd 的键名写的，没有拿 Photoshop 存的文件核对）；其它值（如 `Smoo`）按 Classic 画并写进导入报告。往返测试 `psd_gradient_interpolation_round_trip`。
- 代价（Apple M4，10 线程，`editor-bench --loop … --size 3840`，3 s，负载约 4.5，另一个代理在跑）：3840² 两色 Classic 9.7 ms，两色 Perceptual 13.4 ms（查表路径，与多色标路径同价）；5 色标 Classic 14.9 ms，5 色标 Perceptual 16.6 ms（多出的是建表 + 噪声）。逐像素仍是一次 t 计算 + 一次查表，与以前的多色标路径相同。页面建一张 4096 项表：Classic 0.26 ms，Linear 0.67 ms，Perceptual 0.69 ms（Bun 1.4.5，同机），表按内容缓存，每帧不重算。

### 6.85 三角形形状（`shape.cpp` `triangle_outline`，里程碑 377）

```
框 (x, y, w, h) → 顶点 A(x+w/2, y)、B(x+w, y+h)、C(x, y+h) → 内心 I（按对边长加权）、内切圆半径 rin = w·h / 周长
radius r = clamp(r, 0, rin)，偏移 d（描边内外侧）：
  r > 0 且 r + d > 0：圆心 = I + (V − I)·(rin − r)/rin，半径 r + d，弧从前一条边的外法线扫到后一条边的外法线（每角 4..32 段，ceil((r+d)/2)）
  否则：尖角三角形 = I + (V − I)·(rin + d)/rin（每条边恰好平移 d）
```

- 圆角三角形 = 收缩后的三角形与半径 r 的圆盘的闵可夫斯基和，所以描边偏移只改圆盘半径，边始终平行、宽度处处相等（多边形用的“框外扩”在斜边上不等宽，三角形没沿用）。
- 页面 `model/shapeOutline.ts` `triangleOutline` 是同一公式；C++ `shapes_triangle_outline_matches_the_page_and_renders` 与页面 `shapeOutline.test.ts` 比较同一组参考点（由页面函数算出，差 < 1e-5），并检查 r ≥ rin 时所有点落在内切圆上。
- 渲染走已有的多边形覆盖（`cover`），每像素代价与多边形相同；旋转 180° 时保留 `angle`。PSD 导出与其它形状一样存成像素并报告（形状图层没有矢量导出）。

### 6.86 湿边（`brush.cpp` `wet_edge`，里程碑 377）

```
笔点 → 累积透明度 p（每瓦片缓冲）→ 双重画笔 → 整笔纹理 → [wet_edges] m = 1 − p；p = 1 − m·(2 − 1.5m) → 不透明度 / 选区 / 混合
GPU：印章着色器累积 m 到描边缓冲 → composite.strokeAt / bake 读 m 时套 wetEdge(m)（P.strokeWet / Bake.wet）
```

- `w(m) = m(2 − 1.5m)`：w(0) = 0，w(1) = 0.5，峰值 w(2/3) = 2/3；软边处比中间深，硬笔尖整笔约 50 % 只留 1 px 左右的边。
- 作用在整笔覆盖率上（M194 试过逐笔点上限，每个笔点留一圈，撤掉了），所以一笔内部重叠的笔点不留环；不同笔画叠在一起按各自 50 % 叠加变深，与 PS 观感一致。
- 测试：`brush_wet_edges_lighten_the_middle_and_keep_a_rim`（公式取值、硬笔尖中心 128、软笔尖每个像素等于 w(不开湿边的覆盖率) ±2、边缘峰值 ≥ 168 且比中心深 30 以上）。应用里 GPU 预览对 Worker 的逐笔 golden（性能 HUD 打开）：327,680 像素最大差 1，581,632 像素最大差 0。
- 代价：Worker 每瓦片多一遍覆盖区的乘加（与整笔纹理那一遍同量级）；着色器每像素多一个分支和三次乘加，HUD 显示帧时间 0.5 / 1.5 ms（中位 / 最大），与关闭时相同量级。

### 6.41 其它算子说明

- **渐变**（§5.2）：Photoshop 的五种：t 从起点 a 向终点 b：线性沿 a→b，径向按到 a 的距离，角度是从 a→b 方向开始的逆时针扫角（角度以 y 向上测量，所以在屏幕上是逆时针），对称是关于 a 镜像，菱形是 a→b 坐标系里的 L1 距离（b 是一个角）。
- **形状图层**（§5.13）：矩形、圆角矩形或椭圆（文档像素），单色填充；圆角半径钳制到短边的一半；像素是填充色、抗锯齿覆盖率作为 alpha（矩形对齐整像素，同 Photoshop 的缺省）。
- **合成条目**（`composite.hpp`）：`Layer` 合成一个栅格；`Begin` / `End` 括起一个组；`Adjust` 对到此为止合成的全部内容应用调整图层；`atop` 标记剪贴图层的条目。

### 6.84 CMYK 软校样 LUT（`proof_lut.cpp`、`readers_proof.cpp`，里程碑 378）

- **lcms2**：Little CMS 2.16 原样放在 `native/third_party/lcms2`（MIT，`LICENSE` 在同一目录，NOTICE 有记录），CMake 目标 `editor_lcms2`（C99，`-w`，所以 `-Werror` 不作用于它），只由 `editor_color` 私有链接；头文件只在 `proof_lut.cpp` 里出现，其余代码看不到 lcms 类型。macOS 与 Linux（GCC）都只是普通 C，无额外依赖。矩阵 / TRC 的 RGB 转换（§6.42）仍是我们自己的精确路径，lcms2 只用于校样。
- **链**：`build_proof_lut` 每次调用建一个 lcms 上下文（闹钟码是上下文级的，所以不同请求互不影响），打开文档、校样、显示三个配置文件，用 `cmsCreateExtendedTransform` 建 4 个配置文件的链（意图与 BPC 见 protocol §3.3.1），再建一条带 `cmsFLAGS_GAMUTCHECK` 的同样的链，在 `size³` 个格点（输入 `round(i · 65535 / (size − 1))`，r 变化最快）上各跑一遍。色域标志 = 色域链返回闹钟码 `(0x0101, 0xFEFE, 0x0303)` 而普通链没有返回它。
- **耗时**（Apple M4，负载 8–24，Generic CMYK）：建普通链 0.6 ms，建色域链 222 ms（lcms 的色域检查要在建链时采样一个往返 ΔE 的 CLUT，这是主要开销），跑 33³ 两条链各约 20 ms；`proof.lut` 17³ 约 330 ms、33³ 约 360 ms、65³ 约 640 ms（加上扫描配置文件目录约 18 ms）。色域标志只取决于链的前两段，所以 `proof.lut` 按（文档配置文件哈希、校样配置文件内容的 SHA-256、意图、BPC、边长）把每个格点的闹钟位缓存起来（最近 8 组，加锁），只换模拟纸色 / 黑墨或显示空间时不再建色域链（回复里 `gamut_cached: true`）。缓存是 `Readers` 的成员（`native/include/editor/document/kernel/readers.hpp`），每个 `Kernel` 一份：同一个 Kernel 里的文档共用它，因为键只由值决定；另一个 Kernel（另一个 Worker 或另一个测试）第一次调用总是 `gamut_cached: false`。M445 之前它是函数内 `static`，回执字段取决于进程里之前做过什么（审计 N3，media-kernel.md §9）；键里用的是配置文件路径，同一路径换了文件也会命中旧值。
- **精度**（`test_proof.cpp`，sRGB 文档与显示，相对比色 + BPC，52³ 个 8 位样本与不优化的 lcms2 直接变换比，8 位显示码值）：Generic CMYK 17³ 最大 15、平均 0.328；33³ 最大 8、平均 0.108（差 > 1 的分量 1198 / 421824）；65³ 最大 5、平均 0.034；感知意图 33³ 最大 9、平均 0.110。大误差都在色域边界附近（裁剪的折点落在格点之间）。色域标志与逐样本检查不一致的比例 33³ 2.4 %、65³ 1.3 %（都在边界上）。合成近似配置 33³ 最大 4、平均 0.098。页面默认 33³。测试里的上限对仓库里钉住的配置文件检查（`proof_lut_against_direct_lcms_transform_pinned_cmyk`，`tests/fixtures/colord-FOGRA39L_coated.icc`，来自 Debian colord-data 1.4.7，CC0）：17³ 最大 ≤ 18、33³ ≤ 10、65³ ≤ 6，平均 < 0.5 / 0.15 / 0.15，感知意图 33³ ≤ 10；实测 18 / 9 / 3，平均 0.323 / 0.109 / 0.034，感知 9。17³ 的上限从 16 放到 18，因为这个配置文件在 17³ 上本来就是 18，这是格点太粗，不是实现变了；33³ 和 65³ 的上限没变。系统配置文件（macOS 的 Generic CMYK，Linux 上 Ghostscript 与 colord 的配置文件）每个都跑同样的度量，用 `RECORD` 打印并计数，超出上面的上限时标出来，但不作为通过条件，只要求最大差 < 1000（链建得起来、结果不是垃圾）；里程碑 441 之前这个测试直接用系统配置文件和同一组上限，Debian 13 上 Ghostscript 的 `default_cmyk.icc` 在 33³ 最大 16，所以同一份代码在 Linux 上失败而在 macOS 上通过。macOS 的 ColorSync 内置配置文件对照（`icc_macos_system_profiles_match_builtins`）只在 macOS 上登记，并要求三个文件都比到。
- **17³ 上限的对照实验**（里程碑 446）：上限从 16 放到 18 的同时，测试从 macOS 的 Generic CMYK 换成了钉住的 FOGRA39L，所以 18 可能来自配置文件，也可能来自代码的退化。为此把旧代码（419a77f3，测试还在读系统配置文件的版本）与新代码（main cd73da10）各自的 `libeditor_color.a` 链进同一个探针（`compare_lut` 原样拷贝，sRGB 文档与显示，52³ 个样本），对两个配置文件各跑一遍。旧代码的 `editor_tests` 在这台 Mac 上读的是 `/System/Library/ColorSync/Profiles/Generic CMYK Profile.icc`，打印的数与下表的旧代码行相同。

| 代码 | 配置文件 | 格点 | 最大差 | 平均差 | LUT 字节的 SHA-256 前缀 |
|---|---|---|---|---|---|
| 旧（419a77f3） | Generic CMYK | 17³ | 15 | 0.3278 | `8b79ad42afaaa6e0` |
| 旧（419a77f3） | Generic CMYK | 33³ | 8 | 0.1081 | `fd91a2207df2ba57` |
| 旧（419a77f3） | Generic CMYK | 65³ | 5 | 0.0341 | `98899fafaacd5a85` |
| 旧（419a77f3） | FOGRA39L | 17³ | 18 | 0.3230 | `a5f971f16857f185` |
| 旧（419a77f3） | FOGRA39L | 33³ | 9 | 0.1088 | `b5ccc0ac849554b5` |
| 旧（419a77f3） | FOGRA39L | 65³ | 3 | 0.0340 | `7d914b7d9ce76b87` |
| 新（cd73da10） | Generic CMYK | 17³ | 15 | 0.3278 | `8b79ad42afaaa6e0` |
| 新（cd73da10） | Generic CMYK | 33³ | 8 | 0.1081 | `fd91a2207df2ba57` |
| 新（cd73da10） | Generic CMYK | 65³ | 5 | 0.0341 | `98899fafaacd5a85` |
| 新（cd73da10） | FOGRA39L | 17³ | 18 | 0.3230 | `a5f971f16857f185` |
| 新（cd73da10） | FOGRA39L | 33³ | 9 | 0.1088 | `b5ccc0ac849554b5` |
| 新（cd73da10） | FOGRA39L | 65³ | 3 | 0.0340 | `7d914b7d9ce76b87` |

新旧代码在同一个配置文件上的 LUT 逐字节相同，直接变换的结果也相同，感知意图 33³ 两边同样是 Generic CMYK 9、FOGRA39L 9。`native/src/color`、`native/include/editor/color` 与 `native/third_party` 的 lcms2 在两个版本之间没有改动。所以 17³ 的 18 是 FOGRA39L 在这个格点上的性质，旧代码换上这个配置文件也是 18，上限放宽没有掩盖退化，算法不用改。完整输出（含差 > 1 的分量数、色域标志与直接变换的摘要）在 `docs/measurements/2026-12-06_m446-journal-compaction.txt` 末尾。
- **对照 ColorSync**（`tools/proof-check.ts`，1200 × 600 的色相扫描 + 照片，`sips` 把原图转到 Generic CMYK 再转回 sRGB，ColorSync 用它的默认意图）：与 33³ LUT 的结果整幅平均差 1.09、最大 15、> 3 的分量 8.1 %；未校样的原图与 ColorSync 往返的平均差 15.6，所以两个 CMM 的校样结果基本一致，差别在色域外颜色的映射方式。
- **合成近似配置**（`synthetic_cmyk_profile`，“Dopame Synthetic CMYK”）：没有系统 CMYK 配置文件时（Linux 容器、Dopame OS）的后备，也是测试不依赖系统文件的基础。v2 输出类、PCS Lab：AToB0 是 11⁴ 的 CLUT，模型为每种墨在线性 sRGB 上的透射率 `(1 − 0.9 · ink)·(1 − 0.88 · k)`，再乘一个“不纯墨”混合矩阵（对角 0.8–0.82），纸白 (0.95, 0.94, 0.88)（`wtpt`，模拟纸色用）；BToA0 是 33³ 的解析逆（混合矩阵求逆、100 % GCR、截到可达范围），所以饱和原色在色域外。它不是任何真实印刷条件，界面上标为 “built-in approximation”。
- **安全**：`proof.lut` 只接受 `proof.profiles` 扫出来的路径（或内置名字），不会按任意路径读文件；单个文件上限 64 MiB。
- **C++ 参考**：`sample_proof_lut` 是显示着色器 `proofLut` 的参考（四面体插值，输入夹到 [0, 1]），测试用它对 lcms2；页面的 `model/proofLut.ts` 是同一公式（GPU 与 CPU 显示截图差 ≤ 1，见 milestones 里程碑 378）。

### 6.87 竖排文字：HarfBuzz TTB 整形、拉丁旋转、竖排框文字（`text/layout_vertical.cpp`、`text/line_break.cpp` `vertical_orientation`、`text/raster.cpp`，里程碑 381）

PhotoCraft 对照 README C11、04 §1.4 / §6.5。§6.77 的竖排是“每个码点直立、一字一 em、居中”，没有整形：中文标点仍是横排字形（逗号、句号在左下，括号朝向不对），拉丁字母直立，框文字不能竖排。

- **方向**（`vertical_orientation`，UAX #50 的简化表）：
  - `Upright`：汉字、假名、谚文、全角形式、CJK 符号、注音、私用区、表情、`© ® × ÷ § ±` 等。
  - `Rotated`：其余（拉丁、数字、半角标点、空格），按 Photoshop 的缺省（字符面板 Standard Vertical Roman Alignment 关）顺时针转 90°。
  - `UprightUnlessVert` / `RotatedUnlessVert`（UAX #50 的 Tu / Tr：`、。，．！？`、小假名；括号、`ー`、`〜`、破折号、省略号、弯引号）：先问字体的 `vert` 会不会换字形（单字 TTB 整形，比较字形号）；会就直立走 `vert`；不会时若字体有 Unicode 竖排兼容形式（`U+FE10–FE19`、`FE30–FE48`，`vertical_presentation_form`）就换成它直立排；都没有时 Tu 直立、Tr 旋转（括号、长音转 90° 后方向正确）。
  - 字符属性（run 字段，也可以写在层上）`upright_roman: true` 把 Rotated 的非空白字符也直立排（PS 字符面板菜单的 Standard Vertical Roman Alignment）；`tcy: true` 是直排内横排（Tate-Chu-Yoko）：这个 run 在同一字体里连续的一段横排整形成一个单位，沿列只占一 em，水平以列中线居中，基线按 em 框放（与没有竖排度量时的直立字同一位置）；不压缩，段太长会伸出列外（PS 也不自动压缩）。插入点在单位内均分。
- **整形**：段落按（run、字体、方向）切段。直立段 `hb_buffer_set_direction(HB_DIRECTION_TTB)`，HarfBuzz 自动开 `vert` / `vrt2`，前进量是 `-y_advance`，字形原点 = 竖排原点（列中线、字框顶）+ `(x_offset, y_offset)`；`hb_ot` 的字体函数从 `vmtx` / `VORG` 取竖排度量。旋转段照横排 LTR 整形（`kern`、`liga` 照旧），前进量 `x_advance` 沿列向下。
- **没有竖排度量的字体**（`FT_HAS_VERTICAL` 为假，例如测试用的 Noto Sans）：HarfBuzz 的回退是前进量 = 行高（Noto Sans 1.362 em）、原点 y = hhea 上升；这里改成 Photoshop 式的一 em 字框：前进量 = 字号，原点 x = 横向前进量 / 2，y = 按 `ascender / (ascender + descender)` 缩放到一 em 的上升（与 §6.77 的旧竖排同一位置），GPOS 偏移保留（先加回 `hb_font_get_glyph_v_origin` 再减新的原点）。
- **排版**（`layout_vertical`）：
  - 列 = 行：`TextLine.x` 是列中线，`baseline` 是列顶的 y，`width` 是列长，`ascent` / `descent` 是列左右半宽（该列最大字号的一半，基线偏移向右为正，加到墨迹那一侧）。
  - 点文字：第一列中线在 `x`，之后每列左移 `leading`；`align` left / center / right 对应 PS 竖排的顶 / 中 / 底对齐（相对 `y`）。
  - 框文字：第一列的右缘贴框右边（中线 = `x + w − 第一列半宽`），列从右往左；按框高断行，断行规则与横排相同（§6.77 的避头尾）；框内 left / center / right = 顶 / 中 / 底；两端对齐把空格加宽到框高；栅格化裁到框内（横竖相同）。
  - 旋转字形：基线放在 `列中线 − (em 上升 − em 下降) / 2`，所以字体的 em 框在列中居中；字形位置是 `(基线 x + y_offset, 笔位 + x_offset)`，`PlacedGlyph.rotated` 让 `raster.cpp` 在平移之前把轮廓乘 `[0 1; −1 0]`（顺时针 90°）。
  - 下划线是列右侧的竖线（em 框右缘），删除线在列中线；PS 的“左 / 右下划线”选项没有做。
  - 插入点表 `carets` 仍是每个 UTF-16 边界的 y（簇内均分）；换列处（前一列的 `end` = 后一列的 `start`）这个下标存的是后一列的顶，页面画选区时用列长取前一列的末端（page.md §17）。
- **参考与测试**（`test_text_layout.cpp`，4 个新测试）：
  - 参考是 `hb-shape` 15.2.0（与 Worker 链接的 HarfBuzz 同版本）在测试子集 `NotoSansSC-Test.otf`（有 `vhea` / `vmtx` / `VORG` / `vert`）上的输出：`hb-shape --direction=ttb NotoSansSC-Test.otf '中文，测试。「'` 给 `gid22 39 48 41 46 50 59`，每个 `@-500,-880 +0,-1000`；`'」、'` 给 `gid60 49`；横排 `'Abc'` 给 `gid5 9 10`，前进 `608 618 510`。横排时 `，。、「」` 是 `gid65 13 12 16 17`，所以 48 / 50 / 49 / 59 / 60 是 `vert` 换过的竖排字形。
  - `中文，测试。「Abc」、` 40 px：12 个字形号与上面一致；直立字形在 `(x − 20, 笔位 + 35.203)`（`−880 × 40 / 1000` 按 HarfBuzz 的 26.6 取整），每字前进 40；`Abc` 三个字形 `rotated`，沿列前进 `24.3125 / 24.7188 / 20.4063`，基线 x = `200 − (32.044 − 7.956) / 2`；插入点表、列宽、列长逐项相等（1e-9）。
  - 没有竖排度量：Noto Sans 的 `AB` 缺省旋转（前进 = 横向前进 639 / 1000 em）；`upright_roman` 时每字前进正好 40、水平居中。
  - 竖排框文字：`中文测试。中文`、框 100 × 160、行距 48：第一列 `中文测`（`。` 不进列首，`试` 一起换列），列中线 280 / 232；底对齐时第一列顶 = `y + 160 − 120`；栅格在框内。
  - 旋转拉丁的墨迹横躺（`l` 竖排时宽 > 3 × 高，横排时高 > 3 × 宽）；下划线是 80 px 长的竖线、在列右侧；像素摘要 golden。
  - 直排内横排：`中AB文` 中 `AB` 为 `tcy`：`AB` 一个单位占 40 px（插入点 100 / 140 / 160 / 180 / 220），两个字形不旋转，横向从 `200 − (608 + 657) × 0.04 / 2` 起排，基线 `140 + em 上升`。
  - `test_psd_text.cpp`：编辑器里做的竖排点文字（三个 run：普通、`upright_roman`、`tcy`）和竖排框文字导出 `Ornt Vrtc`、EngineData `Rendered.Shapes.WritingDirection 2`（及 `Lines`），像素高 > 宽；重新打开仍是竖排、框与锚点不变、不报 degraded，有效 run（含两个新标志）相同；三个 run 的 `BaselineDirection` 是（不写、1、3）；再导出 `TySh` 与像素逐字节相同。原来导入时的 `vertical paragraph text is laid out as vertical point text when edited` 说明去掉了。
- **系统字体上看过的**：PingFang SC（`vert` 把 `，。「」、` 换成竖排字形；SC 的竖排逗号、顿号仍在字框左下，这是字体按大陆习惯设计的，`hb-view --direction=ttb --face-index=3` 画出来相同，HK / TC face 是居中的另一个字形）、Hiragino Mincho ProN（`、。` 在右上，小假名右上偏移，`ー` 竖直，括号 `﹁`）。截图见里程碑 381。
- **没做**：
  - PSD 里 `upright_roman` / `tcy` 写成 StyleRun 的 `BaselineDirection` 1 / 3（缺省 2 不写），读竖排文字时反过来（横排文字不读这个键，所以 `text.psd` 等横排文件的导入不变）。取值来自 Adobe 文字引擎在 Illustrator 脚本里的 `BaselineDirectionType`（Standard = 1、VerticalRotated = 2、TateChuYoko = 3），语料里 74 处都是 2；没有 Photoshop 写的竖排文件核对过。
  - 标点挤压（GB/T 15834 / JIS X 4051 的 mojikumi）、竖排的“左 / 右下划线”、字符旋转、`vpal` 等比竖排。
  - 没有 Photoshop 写的竖排 PSD 可对照：psd-tools 语料 309 个文件里没有 `Ornt Vrtc` 的文字层；竖排点文字的锚点（变换平移 = 列中线、列顶）和框文字的 `BoxBounds` 沿用横排的写法，没有和 Photoshop 文件核对。

### 6.88 画板（`document.hpp` `Artboard`、`layer_tree.cpp`、`composite.cpp`、`ops/layer_tree_ops.cpp`、`psd_document.cpp`，里程碑 383）

- **模型**：画板是一个顶层组，`Layer::artboard`（`optional<Artboard>`）带矩形 `rect`（文档坐标）、背景 `background`（白 / 黑 / 透明 / 自定，取值与 PSD 的 `artboardBackgroundType` 1–4 相同）、自定色 `color` 和预设名 `preset`。快照与 journal 的节点多一个 `artboard` 字段（`artboard_json` / `parse_artboard`，恢复时读回），`kind` 仍是 `group`；`same_meta` 比较它，改画板是 `structure: true`。不变式（`check_tree`）：画板一定是组、一定在顶层。`layer.move`、`layer.reorder`、`layer.group` 之后 `require_top_level_artboards` 把画板进组或进画板的结果拒为 `INVALID_ARGUMENT`；`artboard.create` 不接受画板作 `layers`。画板外的图层（散图层）允许存在，照常合成。
- **合成**：`composite_program` 给画板的 Begin / End 都带上 `board`、`clip`（矩形）和 Begin 的 `board_fill`（`artboard_fill`：白 / 黑 / 自定为不透明色，透明为 alpha 0）。画板按组本身的穿透 / 隔离设置合成（新画板是穿透，与 Photoshop 相同）。`composite_span_out`：Begin 处，矩形内的像素在压栈（和隔离时清零）之后直接写成背景色（背景不透明，所以 normal 混合的结果就是背景色本身）；End 处，矩形外的像素直接还原成背景栈里的值（画板对矩形外“什么都不做”），矩形内照常 `end_group`。整块 `sub` 与矩形不相交时跳过从 Begin 到配对 End 的全部条目——与不跳过的结果逐位相同，因为矩形外 End 本来就还原背景栈。效果（投影等）是画板内条目，同样被裁掉。
- **缩略级别**：级别 L（n = 2^L）的像素 o 在画板内，当且仅当它的块中心 `o·n + n/2`（整数除）在矩形内；`level_clip` 把矩形换成该级别的像素矩形，`composite.read` 的 `level > 0` 路径用它。页面的着色器用同一判定（gpu.md §7）。
- **画布规则**：画板 op（`artboard.create`、`artboard.set`、移动画板的 `layer.translate`）之后 `fit_canvas_to_artboards`：画布 = 原画布 ∪ 全部画板矩形的外接矩形；向左 / 上超出时整份文档平移（`resize_canvas_to` 带偏移，图层、蒙版、通道、路径、参考线、画板矩形一起移），超过 16384 拒绝。画布**只长不缩**：移开或缩小画板不收画布，Image ▸ Trim / Canvas Size / Crop 照常可用（之后画板可能部分在画布外，合成只算画布内）。Photoshop 的画板文档在“图像大小”里报告画板的外接区域；我们的画布至少是这个区域，多出的部分是透明像素，显示为粘贴板（page.md §19）。几何 op（画布大小、裁剪、图像大小、旋转、翻转）经 `map_vector_data` 把画板矩形的四角映射过去取外接矩形。
- **op**（protocol §4）：`artboard.create`（三种：给 `rect` 建空画板，放在最上面；`layers` 把这些图层移进新画板，画板放在它们所在顶层单元的最上面，`rect` 缺省为它们内容的外接矩形；`group` 把一个顶层组变成画板，`rect` 缺省为组内容的外接矩形）；`artboard.set` 改矩形 / 背景 / 颜色 / 预设，改矩形不移动内容（与 Photoshop 拖画板边相同）；`layer.translate` 作用在画板上时子图层与矩形一起移；`layer.ungroup` 去掉画板（子图层留在顶层）；合并画板（`layer.merge` 组）得到普通栅格层，`artboard` 清掉。
- **导出**：`document.export` 带 `layer` = 画板 id（不 `trim`）时，只合成这个画板（`solo_layer`）并裁到画板矩形（∩ 画布），所以其它画板和散图层都不在文件里；File ▸ Export ▸ Artboards to Files 每个画板调一次。
- **PSD**：读取组的打开记录里的 `artb` / `artd` / `abdd`（依次找，取第一个能解析、带 `artboardRect` 的描述符；只在顶层组上认画板），`artboardRect` 的 Left/Top/Rght/Btom、`artboardBackgroundType`、`Clr `（RGBC）、`artboardPresetName`（去掉末尾的 NUL）。这三个块因此算“已建模”，不再进 `psd_kept`。写出时组的打开记录带一个 `artb`（描述符版本 16，类 `artboard`：`artboardRect`（`classFloatRect`）、`guideIndeces` 空表、`artboardPresetName`、`Clr `、`artboardBackgroundType`）；不写 `artd` / `abdd`。导出报告在读入时多一行 “N artboards”。
- **验证**：`test_artboards.cpp`（7 个）：裁剪与三种背景（按协议公式逐像素的期望，±1）、穿透画板里滤色子层与自定背景混合、级别读的块中心规则、画布向右长与向左平移（散图层像素跟着移）、移动 / 改矩形 / 撤销、顶层规则的拒绝与 Artboard from Group、导出裁到画板、PSD 往返（节点的 `artboard` 逐字段相同、合成逐字节相同）；`test_recovery.cpp` `recovery_keeps_artboards`（含一个让画布向左平移的画板）。`tools/psd-check.py artboards`：在 Worker 里建的四种背景画板与语料里的 `artboard.psd`、`artboard-bgcolor.psd` 打开再存出，psd-tools 1.11 读成 `Artboard`，矩形、背景、预设、子图层一致。`tools/psd-oracle.py`：`artboard-bgcolor.psd` 的合成与 Photoshop 存的合并图最大差 1（以前不裁剪、不画背景，45 % 的像素差到 255），`artboard.psd` 99.46 % 在 3 以内，剩下的只在文字层的范围里（文字是 Worker 重新排的）；语料 `within3` 93 → 94。没有在 Photoshop 里打开我们写的文件。

### 6.89 资源所有权与异常安全（里程碑 393）

规则：**每个 C / 操作系统句柄都由一个所有者对象持有，不写手工释放**；释放只发生在析构里，所以提前 `return` 和抛异常（主要是 `std::bad_alloc` 和 `fail()` 的 `Error`）都不会漏。所有者都是只能移动的，空句柄的析构什么都不做。

| 所有者 | 在哪 | 管什么 |
|---|---|---|
| `CHandle<T, &Destroy>` | `include/editor/base/c_handle.hpp` | `std::unique_ptr` 加函数删除器 `FnDeleter`（空指针不调用）；各库的别名放在用它的模块里：`text/text_internal.hpp` 的 `FtLibrary`、`FtFace`、`HbBlob`、`HbFace`、`HbFont`、`HbBuffer`，`font_source.cpp` 的 `FcPatternHandle`、`FcCharSetHandle`、`FcObjectSetHandle`、`FcFontSetHandle`（只在 Linux 编），`proof_lut.cpp` 的 `LcmsContext`、`LcmsProfile`、`LcmsTransform`、`LcmsMlu`、`LcmsPipeline`、`LcmsStage` |
| `UniqueDir`、`UniqueFile` | 同上 | `DIR*`（`closedir`）、`FILE*`（`fclose`） |
| `CFRef<Ref>`、`cf_adopt`、`cf_retain` | `include/editor/base/cf_ref.hpp`（只在 Apple 上） | CoreFoundation / CoreText 对象；`cf_adopt` 接手 Create / Copy 规则返回的引用，`cf_retain` 给 Get 规则的引用再加一次计数 |
| `DepthGuard` | `include/editor/base/scope_guard.hpp` | 递归深度这类计数器（构造 `++`、析构 `--`），用于 `psd_smart.cpp` 的嵌套 PSD 解码 |
| `UniqueFd`、`MappedFile`、`TempFile`、`Blob`、`InflateStream` / `DeflateStream`、`HeapPtr` | 已有（§6.18 等） | 文件描述符、映射、临时文件、页分配块、zlib、stb 缓冲 |

- **文字引擎**：`Face` 自己持有 FreeType 面与 HarfBuzz 面 / 字体（成员顺序 `ft`、`hb`、`font`，析构时先 `font` 后 `ft`）；`FaceRegistry` 没有手写析构，`lib_` 声明在 `faces_` 之前，所以 FreeType 库最后释放；`FT_Init_FreeType` 失败时库句柄为空，之后打开面都失败（文字按没有字体处理）。CoreText 的 `CFRelease(nullptr)`（原来 `resolve` 在描述符为空、`fallback` 在 `CFStringCreateWithCharacters` 失败时会崩）不再可能。
- **lcms2**：`Lcms::open` / `keep` 先把新句柄放进所有者再 `push_back`，向量扩容抛异常时句柄随所有者释放；`make_synthetic_cmyk` 检查 MLU、管线和 CLUT 阶段的分配，CLUT 阶段只有插进管线成功后才交出所有权（`insert_clut`）。生成的配置文件逐字节不变。
- **帧循环**（`src/worker/main.cpp`）：`serve()` 建线程池、journal、内核和服务，`CloseJournal` 保证任何退出路径都先 `journal.close_all()`（fsync）；帧循环包在 `pump_guarded()` 里，逃出来的异常（不应发生）写一行 stderr、回一个 `request_id` 为 null 的 `INTERNAL_ERROR` 帧、停读线程并以退出码 70 结束；启动阶段（线程池、管道、journal 目录）抛异常时 `main` 打一行 `fatal:` 并以 70 退出，不再是 `std::terminate` 的 SIGABRT（protocol.md 开头）。`Dispatcher::submit` 把排队时的 `bad_alloc` 变成该请求的 `OUT_OF_BUDGET` 回执（请求先放进局部的 `Waiting`，`deque::push_back` 失败时它还在）；构造时先起 job 线程再登记取消回调，登记失败就停掉线程再抛。
- **解析错误**：`ParseError : Error`（`status.hpp`，码 `INVALID_ARGUMENT`）是文件内容有问题的统一类型，`PsdError`、`ByteRangeError`、描述符、EngineData 与调整图层读取器都抛它（消息不变）。把解析失败降级成说明或 `false` 的 `catch` 先问 `parse_failure(e)`：`std::bad_alloc` 和非解析的 `Error`（取消、`MemoryRefusal`）照原样重抛，于是内存不足回 `OUT_OF_BUDGET`，不再被报成“unreadable”。用在 `psd_text.cpp`（2 处）、`psd_layers.cpp`、`psd_descriptor.cpp`、`psd_read.cpp` `estimate_psd`、`psd_smart.cpp`（3 处）。行为变化只在失败路径：以前漏到服务层的 `ByteRangeError`（例如 TIFF 读取越界）回 `INTERNAL_ERROR`，现在回 `INVALID_ARGUMENT`。
- **故障注入测试**：`editor_tests` 自带一个替换的全局 `operator new`（`tests/support/alloc_fault.cpp`），`AllocFault(k, min_size)` 让本线程第 k 个（不小于 `min_size` 字节的）分配抛 `std::bad_alloc`，`AllocCount` 数分配。`sweep_faults` 对 k = 0, 1, 2… 逐个注入，要求每次要么抛 `bad_alloc`、要么结果与无故障时相同（`test_faults.cpp`：PSD 文字 / 描述符 / EngineData / 调整图层读取、`document.open`、`proof_transform`、`Dispatcher` 排队；`test_text_faults.cpp`：`FaceRegistry` 打开面、回退字体与 PostScript 名，只在启用文字引擎时编）。配合 `leaks --atExit` / LSan 检查这些路径不漏句柄。
- **已知限制**：nlohmann::json 的析构在销毁非空数组 / 对象时会分配一个展平用的栈（`json.hpp` `json_value::destroy`），这次分配失败就在 `noexcept` 析构里 `std::terminate`。所以对大量使用 `Json` 的代码，注入只能针对 ≥ 4 KiB 的分配（`kOutsideJson`），`document.open` 只扫前 12 个这样的分配；真正内存耗尽时 Worker 仍可能在销毁大 JSON 时终止。暂存的 `thread_local` 缓冲（审计 R6）与这个限制都没在本里程碑处理。

### 6.90 长函数按阶段拆分（`filter_art.cpp`、`selection_refine.cpp`、`effects.cpp`、`grabcut.cpp`、`psd_document.cpp`、`psd_write.cpp`、`recovery.cpp`，里程碑 396）

原生审计（2026-12-02）§3.3 列出的九个 300 行以上的函数里，八个按阶段拆成了具名函数，只移动代码、不改行为；`parse_filter` 的拆分是后来按滤镜的参数结构做的（审计计划第 19 步后半，§6.19.1）。拆法统一：函数体逐字搬进新函数，原来闭包按引用捕获的局部变量变成一个文件内结构体的成员（或新函数的参数），原函数只按原来的顺序调用各阶段。因为顺序不变，导入导出报告的条目顺序、generation 编号、恢复时取瓦片的计数都与拆分前一样。

| 原函数 | 共享状态放在 | 拆出的阶段 |
|---|---|---|
| `apply_gallery` | `Gallery`（颜色、柔化后的像素、边缘平面与比例、复印的暗部、色阶） | `gallery_edges`、`dilate_edges`、`photocopy_dark`、`edge_scale`；里程碑 425 起每种滤镜一对 `gallery_plan` / `gallery_pixel` 重载（§6.19.2），取代 `gallery_soften`、`gallery_spread`、`gallery_levels` 和分发用的 `switch` |
| `refine_selection_tiles` | `RefineJob`（输入与引导缓存）、`RefineTile`（一块瓦片的缓冲） | `active_tiles`、`cache_guide`、`read_guide`、`paint_strokes`、`matte_band`（`solve_band`、`limit_smart_radius`）、`adjust_alpha`、`decontaminate`、`refine_tile` |
| `render_planes` | `Planes`（区域、alpha、投射形状、两张按需计算的距离场） | `plane_alpha`、`render_stroke`、`choke_blur`、`render_shadow`、`render_glow`、`edge_light`、`render_inner`、`render_satin`、`render_inner_glow`、`render_bevel`（`bevel_height`、`bevel_directions`、`bevel_shade`） |
| `refine_level` | `BandNodes`（带内节点、颜色、端点代价、β）、`PiecePlan`、`PieceWindow` | `upsample_level`、`clip_to_region`、`band_strips`、`collect_members`、`band_colours`、`band_beta`、`terminal_costs`、`plan_pieces`、`cut_piece`（`piece_window`、`add_piece_edges`） |
| `import_psd` | `PsdImporter`（报告、计数器、已解码的延迟蒙版、链接文件、打开的组栈） | `report_format`、`import_flat`、`collect_linked`、`import_layers`（`import_group`、`import_adjustment`、`import_pixel_layer`）、`close_open_groups`、`report_counts`、`decode_remaining_masks` |
| `export_psd` | `PsdExporter`（报告、输出图层、组分隔、计数器、`KeptWriter`） | `export_flat`、`report_conversions`、`export_layers`（`export_group`、`export_adjustment`、`export_pixel_layer` 与它的 `put_*`）、`alpha_channels`、`document_resources`、`write`、`report_counts` |
| `write_psd` | 无（`Prepared` 移到文件作用域） | `prepare_layers`（`prepare_layer`）、`matted_rows`、`merged_planes_of`、`alpha_planes_of`、`channel_resources`、`write_header`、`write_layer_records`、`write_layer_channels`、`write_globals`、`write_row_counts`、`write_merged_pixels`、`write_alpha_pixels` |
| `restore_journal` | `JournalRestore`（回放结果、瓦片包索引、缺失与还原计数、generation 时钟） | `document_state`、`load_tiles`、`load_mask`、`restore_layer`（`read_layer_fields`、`restore_fill_layer`、`restore_outside`、`restore_style`、`restore_pixels`、`restore_smart`、`restore_mask`）、`restore_paths`、`restore_channels`、`restore_selection` |

在成员函数里建、稍后才调用的读行闭包（`PsdOutLayer::rgba`、蒙版和 Alpha 通道的读取器）原来按引用捕获 `export_psd` 的 `pool` 参数；成员函数里先声明 `ThreadPool &pool = this->pool` 再按引用捕获它，捕获到的是同一个线程池对象（引用按引用捕获时指向被引用的对象），所以这些闭包在 `write_psd` 里调用时仍然有效，ASan 构建的 PSD 测试覆盖这条路径。

### 6.91 JSON 只留在 document 及以上（审计 C2，里程碑 407）

原生审计 C2 指出，`Json` 渗进了文档层以下的三处。智能滤镜在 `model/` 里存请求的 JSON，每次渲染都重新解析一遍；文字引擎的公共接口收 `Json spec`，整形器和栅格化器在深处用宽松的查找读它；PSD 描述符的类型 `Descriptor`（`nlohmann::ordered_json`）声明在 `assets/` 的公共头里。现在这三处都改成在 `document/` 的边界解析一次，下层只收结构体。改动不改行为：回执、journal 字节、导出字节与渲染像素都和改前一样（里程碑 407 的验证表）。

| 位置 | 改前 | 改后 | 解析的地方 |
|---|---|---|---|
| 智能滤镜的参数 | `SmartFilter::args` 是 `Json` | `SmartFilter::params` 是 `Parsed<FilterParams>` | `filter.apply`、`layer.smart.filter.set`、journal 恢复 |
| 智能滤镜的原始参数 | 同上，就是 `args` | `SmartFilterArgs`，模型里只有前向声明与共享指针 | 同上，原样保存 |
| 滤镜参数的类型 | `operators/filter/filter.hpp` | `model/filter.hpp` | 不涉及 |
| 文字引擎的输入 | `layout` 与 `rasterize` 收 `Json` | 两者收 `TextSpec`（`text/text_spec.hpp`） | `text_spec_from_json`（`document/args/text_args.cpp`） |
| `text.layout` 的回执 | `text_layout_json` 在 `text_layout.hpp` | 在 `worker/methods/text.cpp` | 不涉及 |
| PSD 描述符类型 | `include/editor/assets/psd/psd_descriptor.hpp` | `src/assets/psd/psd_descriptor_internal.hpp` | 不涉及 |
| EngineData 的读写函数 | 声明在 `psd_text.hpp` | 声明在 `src/document/psd/psd_text_internal.hpp` | 不涉及 |

**智能滤镜**。`SmartFilter` 在 `model/` 里，`model/` 不能包含算子头，所以 `FilterParams` 和各滤镜的参数结构整体从 `filter.hpp` 移进了只有头文件的 `model/filter.hpp`，`filter.hpp` 只留函数声明。滤镜在进入文档时解析一次：`filter.apply` 打在智能对象上时，`op_filter_apply` 用 `parse_filter_params` 解析后把结果交给 `add_smart_filter`；`layer.smart.filter.set` 换参数时同样解析一次。渲染（`render_smart_layer`）复制存下的参数，再用 `scope_filter` 按这一帧的尺寸补上两个依赖画布的字段，然后调 `apply_filter`。

| 依赖画布的字段 | 怎样算 | 改前在哪里算 |
|---|---|---|
| 扭曲类滤镜的 `DistortParams::box` | 有选区时取选区边界与画布的交，否则取画布 | `parse_distort` |
| 拼贴的 `TilesParams::size` | `max(1, min(画布宽, 画布高) / count)` | `parse_tiles` |

改前每次渲染都按帧尺寸重新解析，现在 `parse_filter` 拆成只读参数的 `parse_filter_params` 和只补这两个字段的 `scope_filter`，`TilesParams` 多存一个 `count` 用来重算。`scope_filter` 不会抛异常，所以挪到参数读取之后不改变任何错误。

**原始参数的保存方式**。`layer.smart.filters[].args`（文档快照与图层回执）和 journal 快照要原样输出请求里的参数（去掉 `channel`）。从 `FilterParams` 重新序列化做不到逐字节相同，原因有两个：`filter.apply` 的键表是所有滤镜键的并集，一个高斯模糊带上 `seed` 也会被接受并原样保存；参数结构也不记录某个键是写了缺省值还是没写、数字写成 `5` 还是 `5.0`。所以原始 JSON 保留下来，放在文档层的 `SmartFilterArgs`（`document/smart_filter.hpp`）里，`SmartFilter` 只持有指向它的 `shared_ptr<const SmartFilterArgs>`，`model/smart_object.hpp` 对它只有前向声明。这样 `model/` 与 `operators/style/smart_object.hpp` 都不再包含 `Json`。每次改智能对象都会复制整个 `SmartObject`，复制时原始参数只增加一次引用计数，不再深拷贝 JSON 树。PSD 导出不写智能滤镜的描述符（`put_smart` 只报告“滤镜只存在像素里”），导入遇到带 `filterFX` 的智能对象也不按智能对象打开，所以 PSD 字节与这些参数无关。M429 之后导出把这些参数写进 `filterFX` 项的私有键 `dopameArgs`（§6.96）。

**恢复时的错误时机**。journal 里的参数由 Worker 自己写出，正常情况下一定能解析。为了在文件被改坏时行为也不变，`restore_smart` 用 `Parsed<FilterParams>::from` 解析：解析失败时它保存异常，等第一次渲染读 `params.get()` 时才抛出。改前也是在渲染时解析失败，错误码与消息相同，被关掉的滤镜同样不会报错。

**文字**。`TextSpec` 的每个字段都对应改前引擎读的一个键，缺省规则照搬引擎原来的写法。`text_spec_from_json` 也用同样宽松的读法，所以没有经过 `parse_text` 校验的 JSON（`test_text_layout.cpp` 的测试规格就是这样）排出来的结果也和改前一样。

| `TextSpec` 字段 | JSON 键 | 没写或类型不对时 |
|---|---|---|
| `content` | `content` | 空串 |
| `style` | `font`、`size`、`color`、`tracking`、`baseline_shift` 与六个开关 | 不设，引擎用 `Style` 的缺省值 |
| `runs` | `runs[]`，每项是 `length` 加同样的样式键 | 不是数组或为空时只有基本样式 |
| `leading` | `leading` | 不设，引擎取字号的 1.2 倍 |
| `x`、`y` | `x`、`y` | 0 |
| `box` | `box.w`、`box.h` | `box` 不是对象时没有文本框 |
| `justify` | `justify` | false，只在有文本框时起作用 |
| `align` | `align` | `left`，`left` 与 `center` 以外的字符串按右对齐排 |
| `vertical` | `vertical` | false |
| `antialias` | `antialias` | true，只有布尔值 false 才关 |
| `aa` | `aa` | `smooth`，不认识的名字也按 `smooth` |

校验仍由 `parse_text` 完成（里程碑 409 起在 `text_args.cpp`，§6.92），`text.create`、`text.update` 校验后转换，`text.layout` 的 `parse_text_spec` 直接返回 `TextSpec`。图层上保存的 `Layer::text` 仍是校验过的 JSON，它属于文档层，PSD 导出与图层回执都从它读。

**PSD 描述符**。`Descriptor` 是 PSD 描述符的内部表示，保留键顺序以便逐字节写回，只有 `assets/psd/` 与 `document/psd/` 用到。它的头文件移到 `src/assets/psd/psd_descriptor_internal.hpp`，`document/psd/` 的源文件用相对路径包含它；读写 EngineData 的两个函数从公共的 `psd_text.hpp` 移到同目录的 `psd_text_internal.hpp`。需要直接构造描述符的测试也用相对路径包含这两个私有头。

**还剩下的 `Json`**。改完以后，`include/editor/` 与 `src/` 下 `document/`、`worker/` 以外的目录里，只有下表三处还和 JSON 有关。

| 位置 | 内容 | 为什么留下 |
|---|---|---|
| `include/editor/base/json_types.hpp` | `Json` 别名的唯一定义 | 别名必须有一处定义；包含它的只有 `document/` 与 `worker/` |
| `include/editor/base/limits.hpp` | `kMaxJsonBytes` | 只是帧里 JSON 段的字节上限，不是 JSON 类型 |
| `src/assets/psd/psd_descriptor_internal.hpp`、`psd_descriptor.cpp` | `Descriptor` 与描述符的读写 | PSD 字节层的内部表示，只给 `assets/psd/` 与 `document/psd/` |

这条边界原来靠检索维持：`editor_layer_check_model` 的包含目录仍带 `third_party/`，因为它也检查包含 `Json` 的 `document/document.hpp`。里程碑 409 起由 `tools/check-native-json.ts` 在 `bun run check` 里检查（§6.92）。

### 6.92 `editor_model`、收窄的包含与 JSON 检查（里程碑 409）

里程碑 400 把文档模型的类型移进了 `model/`，但留下三件事：`model/` 里声明的函数仍在 `editor_ops` 的源文件里实现，算子头之间和 `document/` 头对算子头的包含没有收窄，测试仍从算子头拿模型类型。里程碑 407 把 JSON 收回到 `document/` 及以上，这条边界却只靠检索维持。这一节记录它们的收尾。全部改动是搬移和等价的包含替换，回执、PSD 合成、滤镜与性能门的摘要都和改前相同（里程碑 409 的验证表）。

**`editor_model`**。`model/` 里声明而在算子源文件里实现的函数原样移进 `src/model/`，编成静态库 `editor_model`。它只链接 `editor_base`，`editor_ops` 与 `editor_document` 都链接它。

| 源文件 | 定义 | 原来在 |
|---|---|---|
| `src/model/blend_mode.cpp` | 混合模式名字表、`parse_blend_mode`、`blend_mode_name`、`blend_mode_names` | `src/operators/composite/blend.cpp` |
| `src/model/adjust.cpp` | 调整种类名字表、`parse_adjust_kind`、`adjust_kind_name` | `src/operators/adjust/adjust.cpp` |
| `src/model/gradient.cpp` | `parse_gradient_interpolation`、`gradient_interpolation_name` | `src/operators/paint/gradient.cpp` |
| `src/model/mask.cpp` | `Mask` 的构造函数与 `tile_rect`、`empty`、`bounds`、`at` | `src/operators/selection/mask.cpp` |
| `src/model/layer_style.cpp` | `Contour::identity` | `src/operators/style/effects.cpp` |

`Mask::bounds` 与 `Mask::at` 用到两个读瓦片的内联函数 `mask_row` 和 `mask_tile_bounds`，它们只读 `MaskTile` 的字段，所以从 `operators/selection/selection.hpp` 移到 `model/mask.hpp`。`editor_layer_check_model` 原来只是一个对象库，只检查模型头文件不包含算子头；现在它把这些对象和整个 `editor_model` 链成可执行文件，只链接 `editor_base`（§1.1）。临时在 `src/model/blend_mode.cpp` 里调用算子函数 `blend_channel`，这个目标报 `Undefined symbols`。

**收窄的包含**。一个头文件如果只为模型类型（或 `base/` 的 `Rgba8`）包含算子头，就改为包含模型头，或者直接去掉。原来经这些头间接拿到算子函数的源文件改为自己包含所需的算子头。

| 头文件 | 原来包含的算子头 | 现在包含 |
|---|---|---|
| `operators/adjust/adjust.hpp` | `paint/gradient.hpp` | 只有 `model/adjust.hpp` |
| `operators/paint/brush.hpp` | `composite/blend.hpp` | `model/blend_mode.hpp` |
| `operators/paint/gradient.hpp` | `composite/blend.hpp`、`composite/raster_ops.hpp` | `model/blend_mode.hpp` |
| `operators/paint/flood.hpp` | `composite/blend.hpp`、`composite/raster_ops.hpp`、`selection/selection.hpp` | `model/blend_mode.hpp`、`composite/composite.hpp`、`model/mask.hpp` |
| `operators/paint/move_pixels.hpp` | `composite/raster_ops.hpp` | 只有 `base/` |
| `operators/composite/composite.hpp` | `composite/blend.hpp`、`composite/blend_if.hpp` | `model/blend_mode.hpp`、`model/blend_if.hpp` |
| `operators/composite/plane.hpp` | `geometry/transform.hpp`、`selection/selection.hpp` | `model/transform.hpp`、`model/mask.hpp` |
| `operators/geometry/resize.hpp` | `composite/raster_ops.hpp` | 只有 `base/` |
| `operators/geometry/rotate.hpp` | `selection/selection.hpp` | `model/mask.hpp` |
| `operators/geometry/perspective_warp.hpp` | `geometry/transform.hpp` | `model/transform.hpp` |
| `operators/segment/quick_select.hpp` | `selection/selection.hpp` | `model/mask.hpp` |
| `operators/selection/layer_mask.hpp` | `selection/selection.hpp` | 只有 `model/layer_mask.hpp` |
| `operators/selection/mask_lut.hpp` | `selection/layer_mask.hpp` | `model/layer_mask.hpp` |
| `operators/selection/mask_transform.hpp` | `geometry/transform.hpp`、`selection/selection.hpp` | `model/transform.hpp`、`model/mask.hpp` |
| `operators/selection/selection_modify.hpp`、`selection_refine.hpp` | `selection/selection.hpp` | `model/mask.hpp` |
| `operators/style/layer_style.hpp` | `composite/blend.hpp`、`kernels/hash.hpp`、`paint/gradient.hpp` | 只有 `model/layer_style.hpp` |
| `operators/style/fill_layer.hpp` | `style/layer_style.hpp` | 只有 `model/fill_layer.hpp` |
| `operators/style/smart_object.hpp` | `geometry/transform.hpp` | 只有 `model/smart_object.hpp` |
| `document/args/` 的七个 `*_args.hpp` | 调整、混合颜色带、填充图层、滤镜、渐变、形状、样式的算子头 | 对应的模型头 |
| `document/psd/psd_layers.hpp` | `adjust/adjust.hpp`、`style/fill_layer.hpp`、`style/layer_style.hpp` | 三个对应的模型头 |
| `document/psd/psd_smart.hpp` | `style/smart_object.hpp` | `model/smart_object.hpp` |
| `document/kernel/kernel.hpp` | `composite/raster_ops.hpp` | 不再包含算子头 |
| `document/kernel/exporters.hpp`、`document/layer_tree.hpp`、`document/psd/psd_document.hpp` | `composite/raster_ops.hpp` | `composite/composite.hpp`，只为 `CompositeLayer` |

`document/` 的公共头里还包含算子头的只剩四个：`exporters.hpp`、`layer_tree.hpp`、`psd_document.hpp` 用 `composite.hpp` 的 `CompositeLayer`，`readers.hpp` 用 `find_photos.hpp` 的 `FoundPhoto`，它们都不是模型类型（`FoundPhoto` 后来在里程碑 410 移进了 `model/found_photo.hpp`，§6.93）。七个测试原来只为 `BlendMode`、`Mask` 或 `AdjustParams` 包含算子头，现在包含模型头；一个替换只有在测试能编译、而且没有用到算子头里除前向声明以外的任何名字时才保留。`bench.cpp` 和其他测试都调用所含算子头里的函数，没有改。

改一个算子头之后要重编的目标文件数如下，统计方法与里程碑 400 相同：`ninja -t deps` 里依赖含这个头的 `.o`，不计检查用的小文件。改前是 `main` 的 `fec231a9`，共 258 个目标文件；改后多出 `editor_model` 的 5 个，共 263 个。表里只列有变化的头。

| 算子头 | 改前 | 改后 |
|---|---|---|
| `operators/composite/blend.hpp` | 163 | 103 |
| `operators/composite/blend_if.hpp` | 163 | 2 |
| `operators/kernels/hash.hpp` | 163 | 103 |
| `operators/composite/composite.hpp` | 162 | 145 |
| `operators/composite/raster_ops.hpp` | 162 | 90 |
| `operators/selection/selection.hpp` | 91 | 75 |
| `operators/paint/gradient.hpp` | 46 | 10 |
| `operators/geometry/resize.hpp` | 42 | 38 |
| `operators/geometry/transform.hpp` | 37 | 10 |
| `operators/adjust/adjust.hpp` | 27 | 15 |
| `operators/style/layer_style.hpp` | 26 | 15 |
| `operators/style/smart_object.hpp` | 25 | 21 |
| `operators/filter/filter.hpp` | 24 | 23 |
| `operators/style/fill_layer.hpp` | 13 | 6 |
| `operators/style/shape.hpp` | 9 | 6 |

`composite.hpp` 仍有 145 个，因为 `kernel.hpp` 经 `exporters.hpp` 包含它，而它现在只带模型头，改它的代价接近改一个模型头。`blend.hpp` 剩下的 103 个是 50 个算子源文件、29 个 `document/` 源文件、`worker/methods/read.cpp`、22 个测试和 bench，它们自己包含 `blend.hpp` 或 `raster_ops.hpp`，调用混合公式或像素读写。

**JSON 检查**。`tools/check-native-json.ts` 是 `bun run check` 的第 4 步（M445 起第 5 步是 §6.102 的可变状态检查）。它从 `include/editor/` 与 `src/` 下 `base`、`model`、`operators`、`assets`、`text`、`color`、`scheduler`、`host` 的每个头文件和源文件出发，沿引号形式的 `#include` 走遍所有能到达的仓库内头文件。走到 `third_party/json.hpp`（`nlohmann` 的单头文件）就报错，并打印整条包含链。允许到达的文件列在 `JSON_FILES` 里，这个表只减不增。

| `JSON_FILES` 里的文件 | 为什么允许 |
|---|---|
| `native/include/editor/base/json_types.hpp` | `Json` 别名的唯一定义 |
| `native/src/assets/psd/psd_descriptor_internal.hpp` | PSD 描述符的内部表示 `Descriptor`（§6.91） |
| `native/src/assets/psd/psd_descriptor.cpp` | 描述符的读写 |

在现在的树上它没有找到 `JSON_FILES` 以外的文件，§6.91 末尾的检索结果因此成了门禁。临时让 `model/palette.hpp` 包含 `json_types.hpp`，它报出三个文件：模型头本身，经它到达的 `operators/filter/palette.hpp` 和 `palette.cpp`；临时让 `palette.cpp` 包含 `document/args/args.hpp`，它报出这一个文件。只看直接包含会漏掉后一种情况。

里程碑 430 起，检查也覆盖原生测试和基准。`native/tests/` 下与上面同名的八个目录里的测试，以及 `native/bench/` 下的文件，同样不许到达 `json.hpp`；`tests/document/`、`tests/service/`、`tests/support/` 和 `tests/fuzz/` 测的是 `document/` 及以上，可以用 JSON，不在检查范围内。允许到达的测试列在 `TEST_JSON_FILES` 里，同样只减不增，报错时提示在测试里直接构造结构体，或把测线上参数的用例移到 `tests/document/`。

| `TEST_JSON_FILES` 里的文件 | 为什么允许 |
|---|---|
| `native/bench/bench.cpp` | 经 `worker/service.hpp` 测整条 op 路径 |
| `native/tests/assets/psd/test_psd.cpp` | 经 `service_env.hpp` 打开、提交、快照 PSD 文档 |
| `native/tests/assets/store/test_assets.cpp` | 经 `service_env.hpp` 驱动资源方法 |
| `native/tests/operators/adjust/test_adjust_channels.cpp` | 测调整参数 `adjust_json` 与 `parse_adjust` 的往返 |
| `native/tests/operators/filter/test_filter_extra.cpp` | 测滤镜参数 `parse_filter` 与滤镜库键的解析 |
| `native/tests/text/test_text_features.cpp` | 用 `text_spec_from_json` 从线上参数构造文字 |
| `native/tests/text/test_text_layout.cpp` | 用 `text_spec_from_json` 从线上参数构造文字 |

在现在的树上，检查覆盖 42 个测试和基准文件，只有这七个到达 `json.hpp`。临时让 `tests/base/test_sha256.cpp` 包含 `document/args/args.hpp`，它报出这一个文件和整条包含链。

**文字校验的位置**。`parse_text` 检查 `text.create`、`text.update` 与 `text.layout` 的 `text` 参数，属于参数解析，所以从 `document/ops/text_ops.cpp` 的匿名命名空间原样移到 `document/args/text_args.cpp`，在 `text_args.hpp` 里声明。它用到的 `finite_coordinate`（绘画与选区的 op 也用）同样原样从 `ops/op_context.cpp` 移到 `args/args.cpp`，放在 `as_number` 旁边；`editor::ops` 里的调用不加限定就能找到它，所以调用处没有改。

### 6.93 PSD 导出计时的复查与包含的再收窄（里程碑 410）

**PSD 导出没有变慢。** 2026-12-02 的重构批次（里程碑 394–409）合入后，`main` 的 `97cfa2f5` 上跑 `bun run perf`，每核负载 0.73，门通过，但 `psd document.export 5 layers 2048` 的中位数是 458.4 ms，基线是 269.6 ms，比值 1.70。这个场景在门里只跑 3 次（`iterations / 3`），最小值之比 1.15 仍在容差内，所以判为通过。四个批次动过 PSD 导出：`export_psd` 与 `write_psd` 按阶段拆分（里程碑 396），导出器成了 `Kernel` 的一部分（里程碑 402），目录搬移（里程碑 405），`Descriptor` 改为内部类型（里程碑 407）。复查拿 `main` 与这些批次之前的 `c92cfb14`（里程碑 393）对比，两边的二进制交替运行，每次运行前等 1 分钟负载降到 9 以下。同机一直有其他会话在编译，负载在 4–14 之间。

| 测法 | `c92cfb14` | `main` |
|---|---|---|
| 只跑 PSD 导出，10 线程，5 轮各 10 次 | 中位数 697 ms，最小 326 ms | 中位数 672 ms，最小 472 ms |
| 只跑 PSD 导出，1 线程，3 轮各 5 次 | 中位数 893 ms，最小 695 ms | 中位数 755 ms，最小 662 ms |
| 整套 `editor-bench --gate`，5 轮 | 各轮中位数的中位数 584 ms，最小 417 ms | 各轮中位数的中位数 705 ms，最小 411 ms |
| 每次导出的指令数，1 线程，4 轮 | 13.65–14.19 G，平均 13.95 G | 13.63–13.94 G，平均 13.78 G |
| 每次导出的指令数，10 线程，4 轮 | 14.14–14.44 G，平均 14.27 G | 13.56–14.16 G，平均 13.91 G |

只跑 PSD 导出用的是临时加在 `editor-bench` 里的开关，没有提交：建同样的 5 层 2048² 文档，连续导出，每次读回并释放资源。指令数来自 `/usr/bin/time -l` 的 `instructions retired`，取导出 12 次与 2 次两次运行之差除以 10，建文档的部分因此抵消；它不受同机负载的影响，是这里最稳的量。两边导出的文件逐字节相同（26 070 479 字节，SHA-256 以 `a753630461e2ea74` 开头，与基线的摘要相同）。

计时差在噪声以内，指令数 `main` 还略少，所以重构没有让 PSD 导出变慢，门里的 458 ms 是负载造成的。这个场景对负载格外敏感：10 线程下一次导出用掉约 1.0 s 用户态和 0.5 s 内核态的 CPU 时间，被抢占约 2.2 万次，同机有别的编译时，最慢的那个线程决定整次导出的耗时；同一个 `c92cfb14` 二进制只跑导出、10 线程时，这一晚测到 326–1110 ms。整套门交替跑 5 轮时，没动过的滤镜场景也出现了 1.3–1.5 的中位数比，并且 `main` 总在每轮的第二个跑，负载在上升，这说明比值来自负载的漂移，与代码无关。因为没有找到变慢的提交，也就没有做二分和性能修复。

**基线没有重录。** 复查之后两次在每核负载低于 1 时运行 `bun run perf --update`，负载检查都通过了，但录下的数字没有提交，`native/bench/baseline.json` 仍是 2026-11-26 的那份（§7.11）。

| 运行 | 1 分钟负载（开始） | 5 / 15 分钟负载 | 24 个场景的中位数与旧基线之比 | 摘要 |
|---|---|---|---|---|
| 01:35 | 7.75（每核 0.78） | 19.9 / 25.2 | 0.82–2.52，几何平均 1.49 | 24 个都与旧基线相同 |
| 01:43 | 5.88（每核 0.59） | 14.6 / 21.4 | 0.75–2.36，几何平均 1.45 | 24 个都与旧基线相同 |

第二次运行里，没被这几批重构动过的场景也一起慢了 1.35–1.6 倍。这说明这台机器当晚整体比 11-26 录基线时慢，与代码无关。前面几个小时一直有好几个会话在编译，1 分钟负载降下来时，5 分钟和 15 分钟负载仍在 14–25。把这样的数字写进基线，等于把每个场景的容差放宽约 45 %，以后真的变慢也会被放过，这正是 `--update` 的负载检查要防的情况。所以基线留给一台安静的机器重录。24 个摘要两次都与旧基线相同，这说明里程碑 394–410 没有改变任何一个场景的输出。

**包含的再收窄。** 里程碑 409 之后还有三处头文件包含了用不上的算子头。下面每一处都是一个只换包含的提交，没有移动函数，回执逐字节相同。

| 头文件 | 原来 | 现在 |
|---|---|---|
| `operators/composite/overflow.hpp` | 包含 `plane.hpp`，但没有用到其中的名字 | 只包含 `model/overflow.hpp`，前向声明 `ThreadPool` |
| `document/kernel/readers.hpp` | 为 `FoundPhoto` 包含 `operators/segment/find_photos.hpp` | 包含新的模型头 `model/found_photo.hpp`，`find_photos.hpp` 也从这里取这个类型 |
| `document/ops/op_context_internal.hpp` | 包含 `raster_ops.hpp`、`resize.hpp`、`rotate.hpp`、`selection.hpp`、`style/smart_object.hpp` | 只包含 `model/transform.hpp`，前向声明 `CompositeLayer`、`SelectionShape`、`Resample` 与 `Rotation` |

原来经这些头间接拿到算子函数的源文件改为自己包含所需的头：`overflow.cpp`、`readers.cpp` 与 `ops/layer_geometry.cpp` 包含 `plane.hpp`，`ops/op_context.cpp` 包含 `style/smart_object.hpp`，`ops/shape_ops.cpp` 与 `ops/smart_ops.cpp` 包含 `raster_ops.hpp`。其余 op 文件本来就自己包含了它们用到的算子头。`op_context_internal.hpp` 的 19 个依赖者没有变，变的是这些算子头的依赖者，统计方法与 §6.92 相同（`ninja -t deps`，不计检查用的小文件，改前改后都是 263 个目标文件）。

| 算子头 | 改前 | 改后 |
|---|---|---|
| `operators/segment/find_photos.hpp` | 67 | 3 |
| `operators/composite/plane.hpp` | 12 | 5 |
| `operators/geometry/rotate.hpp` | 28 | 7 |
| `operators/geometry/resize.hpp` | 38 | 19 |
| `operators/style/smart_object.hpp` | 21 | 5 |
| `operators/selection/selection.hpp` | 75 | 68 |
| `operators/composite/raster_ops.hpp` | 90 | 84 |
| `operators/composite/blend.hpp` | 103 | 97 |
| `operators/composite/composite.hpp` | 145 | 142 |

`Resample` 没有写明底层类型，按 C++ 的规则是 `int`，所以前向声明写作 `enum class Resample;`；`Rotation` 的底层类型是 `std::uint8_t`，前向声明必须照写。

**ASan。** 在这三个提交之上运行 `SANITIZE=1 tools/build-native.sh`，开始时 1 分钟负载 9.0，结束时 7.2。`editor_tests` 的 671 个测试和 `e2e_worker` 都通过，没有 ASan 报告。`every_op_survives_adversarial_arguments` 跑了 136 个 op 的 4628 次调用，最慢的一次是 `filter.apply` 收到超大数组，用时 6912 ms，在 10 s 的上限以内。里程碑 394–409 期间这个测试只在负载高时超过上限。

### 6.94 字符与段落的深度：字偶距、缩放、大小写、上下标、OpenType 特性、缩进与段距（`text/features.cpp`、`text/shape.cpp`、`text/layout.cpp`、`text/layout_vertical.cpp`、`text/raster.cpp`、`args/text_args.cpp`、`psd/psd_text.cpp`、`psd/psd_text_write.cpp`，里程碑 420）

Photoshop 的字符面板有字偶距、水平 / 垂直缩放、全部大写、小型大写、上下标和 OpenType 按钮，段落面板有三种缩进和段前段后间距。§6.77 的模型只有字体、字号、颜色、字距、基线偏移和仿粗斜体，PSD 导入时其余各项只留在像素里（§6.79）。这一批把它们做成字段，在排版里实现，并在 PSD 里读写。先做了两个只搬移的提交：`layout.cpp` 拆成 `shape.cpp`（整形）、`layout_vertical.cpp`（竖排）与 `layout.cpp`（解析、断行、横排），`psd_text.cpp` 拆成 `psd_engine_data.cpp`（EngineData 语法）、`psd_text.cpp`（导入）与 `psd_text_write.cpp`（导出）。

```
TextSpec（层）
  字符字段 ── 层上一份，run 里可覆盖
    kerning · h_scale · v_scale · caps · position
    ligatures · contextual · dligatures · swash · stylistic · titling · ordinals · fractions · oldstyle
  段落字段 ── 整层一份
    indent_left · indent_right · indent_first · space_before · space_after

shape()            文本变换 → 切段 → HarfBuzz 特性表 → hb_font_set_scale(x, y) → 视觉字偶距 → 数值字偶距与字距
layout() / vertical  缩进 → 断行宽度 → 段距 → 行盒与插入点
rasterize()        FT_Set_Char_Size(宽, 高)
```

**字符字段**

| 字段 | 取值（缺省） | 整形与排版 | PSD 键 |
|---|---|---|---|
| `kerning` | `"metrics"` / `"optical"` / −1000..10000（`"metrics"`） | Metrics 用字体的 `kern`；Optical 关 `kern`、按字形轮廓算（下文）；数值关 `kern`，在 run 的每个字符后加 `值 / 1000 · 字号` | `AutoKerning`、`Kerning` |
| `h_scale`、`v_scale` | 1..1000 %（100） | `hb_font_set_scale` 的 x、y 分开设，栅格化用 `FT_Set_Char_Size(宽, 高)`；行的 ascent 乘 `v_scale` | `HorizontalScale`、`VerticalScale`（小数） |
| `caps` | `normal` / `small` / `all`（`normal`） | `all` 把段落里的文字转大写再整形；`small` 在字体有 `smcp` 时开 `smcp`，没有时小写转大写、按 0.7 倍字号整形 | `FontCaps` 0 / 1 / 2 |
| `position` | `normal` / `super` / `sub`（`normal`） | 字号乘 0.583，基线上移或下移 0.333 倍字号（叠加 `baseline_shift`） | `FontBaseline` 0 / 1 / 2 |
| `ligatures` | 布尔（未设） | 未设时字距或数值字偶距不为 0 就关 `liga` / `clig`，否则开；设了照设 | `Ligatures` |
| `contextual` | 布尔（`true`） | `false` 关 `calt` 与 `clig` | `ContextualLigatures` |
| `dligatures`、`swash`、`stylistic`、`titling`、`ordinals`、`fractions`、`oldstyle` | 布尔（`false`） | 开 `dlig`、`swsh`、`salt`、`titl`、`ordn`、`frac`、`onum`，作用于整个 run | `DLigatures`、`Swash`、`StylisticAlternates`、`Titling`、`Ordinals`、`Fractions`、`OldStyle` |

0.583、0.333 和 0.7 是 Photoshop 写在 `ResourceDict` 里的 `SuperscriptSize`、`SuperscriptPosition`、`SmallCapSize` 缺省值。大写转换（`upper_case`）覆盖拉丁基本与补充、扩展 A、拉丁扩展附加、希腊、西里尔和全角拉丁，不做 `ß` → `SS` 这类一对多的转换，所以字符数和插入点表不变。合成小型大写要和原样的大写分开整形，所以切段时也按“是否合成小写”分开。字偶距只在一段之内起作用，两个 run 的交界处不做 Metrics 或 Optical 字偶距。

竖排时 `v_scale` 沿列、`h_scale` 横跨列：直立的字形照原样用两个比例，转 90° 的拉丁字形交换两者。

**视觉字偶距**（`optical_kern`）。HarfBuzz 没有视觉字偶距，Photoshop 的算法也没有公开，这里是一个近似。每个字形在 64 px 的 em 上栅格化一次（按字形缓存在 `Face::profiles` 里），把上升部到下降部之间分成 16 条水平带，记下每条带里墨迹离左右两侧边界的距离。一对字形在每条带上的间隙是左字形的右侧距加右字形的左侧距，上限 0.25 em。对两边都有墨迹的带，求“左字形和自己配对、右字形和自己配对的间隙平均”减去“这一对的间隙”，再取平均，就是要加的字偶距。这样 `nn`、`HH`、`oo` 一定是 0，`AV`、`To`、`Ty` 这类斜边和悬挑的字对收紧。按千分之一 em 计的结果如下（`Metrics` 是字体自带的字偶距）。

| 字体 | AV | To | Ty | LT | r. | nn / HH / oo |
|---|---|---|---|---|---|---|
| Helvetica，Metrics | −37 | −55 | −27 | −37 | −27 | 0 |
| Helvetica，Optical | −56 | −55 | −36 | −36 | −46 | 0 |
| Seravek，Metrics | −68 | −75 | −65 | −80 | −65 | 0 |
| Seravek，Optical | −57 | −53 | −46 | −30 | −48 | 0 |
| Georgia（没有 kern 表），Optical | −49 | −67 | −34 | −51 | −54 | 0 |

PSD 没有专门存视觉字偶距的键可以确认，所以导出时写 `AutoKerning true`（即 Metrics），并在导出报告的 `degraded` 里写 `type layer '…': optical kerning saved as Metrics kerning (Photoshop's optical setting is not written)`。

**字体有哪些特性**（`face_features`）。`text.layout` 的回复按 run 列出字体能用的特性，页面据此把按钮变暗。没有 `morx` 的字体读 GSUB 的特性标签。有 `morx` 的字体由 HarfBuzz 按 AAT 整形，GSUB 里写着的特性不一定起作用：Trattatello 的 GSUB 列了 `smcp`、`swsh`、`salt`、`titl`、`ordn`、`onum`，但整形时只有 `liga`、`dlig`、`frac` 改变字形。所以这类字体用一串探测文字（`fi fl ffi … 1/2 3/4 1st 2nd … 0123456789 &`）分别开、关每个特性整形，字形不同才算有。macOS 编辑器字体列表里的字体中，Helvetica 和 Menlo 只有 `liga`，Georgia 一个都没有；Seravek 有 `liga`、`salt`、`ordn`、`frac`、`onum`、`smcp`。

**段落字段**（层上的数值，文档像素 −1e6..1e6，缺省 0）

| 字段 | 横排 | 竖排 | PSD 键 |
|---|---|---|---|
| `indent_left` | 行的左端右移；框文字的可用宽度减少 | 列顶下移 | `StartIndent` |
| `indent_right` | 框文字的可用宽度减少；右对齐的点文字左移 | 列底上移 | `EndIndent` |
| `indent_first` | 每段第一行再加这么多（可为负） | 每段第一列的顶再加 | `FirstLineIndent` |
| `space_before`、`space_after` | 两段之间加两者之和，第一段前和最后一段后不加 | 两列段落之间多空出两者之和 | `SpaceBefore`、`SpaceAfter` |

点文字居中时，行中心在 `x + (indent_left − indent_right) / 2`。段落字段整层一份；Photoshop 允许每段不同，PSD 导入时取第一段的值，各段不同时报告 `paragraphs with different indents or spacing take the first paragraph's values when edited`。

**PSD**（`psd_text.cpp` 读、`psd_text_write.cpp` 写）。读时每个 run 的 `StyleSheetData` 按上表映射，数值夹到字段的范围；`AutoKerning false` 时取 `Kerning` 为数值字偶距，`AutoKerning true` 又带非 0 的 `Kerning` 时按 Metrics 并报告 `a kerning value together with automatic kerning is shown as Metrics kerning when edited`。段落键乘变换的缩放（同字号）。只与层不同的字段写进 run。写时每个 run 都写 `HorizontalScale`、`VerticalScale`、`AutoKerning`、`Kerning`、`FontCaps`、`FontBaseline`、`Ligatures`、`DLigatures`，`ContextualLigatures` 只在设了时写，其余开关只在为真时写；每段的 `ParagraphSheet` 写五个段落键。没改过的文字图层仍由 `LayerKept` 的文字守卫原样写出 `TySh`，所以只打开再保存时逐字节不变。

**验证**

| 检查 | 结果 |
|---|---|
| `test_text_features.cpp`（10 个） | `fi` 连字按开关和间距变化；特性报告（Noto Sans 夹具有 `liga`、`salt`、`ordn`、`frac`、`onum`、`smcp`，新加的 `NotoSansPlain-Test.ttf` 只有 `liga`）；`smcp` 与 `frac` 的字形号；全部大写与合成小型大写（70 % 字号）；`AV` 的 Metrics、关闭、数值 −100（−10 px）与 Optical，`nn` / `HH` / `oo` 的 Optical 等于不加；200 % 水平缩放使宽度加倍；竖排时两个比例的方向；上下标的大小与位置；横排与竖排的缩进和段距 |
| `test_text.cpp` | 新字段的校验（越界、错名、错类型）和快照原样带回 |
| `test_psd_text.cpp`（新增 2 个） | 带全部新字段的文字存 PSD 再打开，有效 run 与段落字段相同、视觉字偶距报告一次；手写的 Photoshop 风格 EngineData 读成对应字段 |
| `tools/psd-check.py … roundtrip` | 用 Worker 生成两个 PSD（每个字段都非缺省的框文字、视觉字偶距的点文字；三个展示用的文字层）：2/2 通过，psd-tools 1.11 读出的 EngineData 键值与上表一致，Worker 重新打开得到同样的字段 |
| `tools/psd-check.py … text`，12 个语料文件 | 42 项 OK、0 个问题，与改前的 Worker 输出逐行相同 |
| `blend-and-clipping.psd` 里 `HorizontalScale 1.2` 的四个 Arial 文字层 | 改文字后由 Worker 重画，墨迹横向范围与文件里 Photoshop 画的相同（`clipping` 20–122 px 对 20–122 px，`none` 20–84 对 20–85）；去掉缩放重画是 20–105 与 20–73 |
| `tools/psd-oracle.py` | 合成最大差逐文件不变；导入报告的 degraded 在有合并图的文件里 241 → 232（`masks.psd` / `.psb` 各少 3、`masks2.psd` / `.psb` 与 `clip-adjustment.psd` 各少 1），`blend-and-clipping.psd` 再少 4 条“水平缩放只在像素里” |
| `text.layout`，60 段共 20,699 个字符的 Helvetica 框文字，12 次中位数 | 改前 3.0–3.2 ms，改后缺省 3.2 ms、Optical 3.5 ms、小型大写加分数 5.4 ms（Helvetica 没有 `smcp`，走合成） |

**没做**：逐段落的段落设置；跨 run 的字偶距；`ß` 等一对多的大写；Photoshop 的“罗马式悬挂标点”、避头尾与连字符设置；视觉字偶距只是近似，没有与 Photoshop 的结果逐对比较。Photoshop 的行为里有几处没有核对：数值字偶距加在字符之后（Photoshop 设在两个字符之间，这里按前一个字符存）、段前间距不加在第一段前、`FontCaps` 1 / 2 与 `FontBaseline` 1 / 2 的对应（按 ag-psd 与脚本接口的枚举）、Photoshop 加字距时是否也断开连字、`frac` 与 `ordn` 对整个 run 生效（Seravek 这类不带上下文规则的字体会把 `1st` 的 `1` 变成分子）。

### 6.95 平面文件格式：Targa、Portable Bit Map、Photoshop Raw（`tga_codec.cpp`、`pnm_codec.cpp`、`raw_codec.cpp`，里程碑 427）

这一节记录 Photoshop 能打开和存储、但 PNG / JPEG / GIF / TIFF / BMP 之外的平面格式。它们都放在 `assets/codecs/` 里，每种格式一个文件，只处理字节，不认识文档：解码器把像素按行交给 `RowSink`（与 PNG、TIFF 相同的接口），编码器从 `BandSource` 按条带取合成图、经 `ByteSink` 流式写进 `OutputAsset`，所以导出不需要整张编码后的副本。

**Targa 读取。** Targa 文件没有魔数，`sniff_image` 在所有有魔数的格式都不匹配之后才试它，并且只认合法的 18 字节文件头：图像类型 1、2、3、9、10、11（色板、真彩、灰度及其 RLE），色板类型 0 或 1，交错位（描述字节的第 6、7 位）为 0，宽高非零，色板项 15 / 16 / 24 / 32 位，像素深度与类型相符，像素数据从文件里开始。真彩支持 15、16、24、32 位，灰度支持 8 位和 8 位加 8 位 alpha，色板图像支持 8 位和 16 位索引（越界的索引读成不透明黑）。RLE 包按整张图连续解码，所以跨扫描线的旧式包也能读。原点由描述字节的第 4、5 位决定（右到左、上到下），四种组合都转成上到下、左到右。解码前先按文件头检查长度：非 RLE 时剩余字节至少要有 `像素数 × 每像素字节`，RLE 时至少要有每 128 个像素一个包（包头加一个像素），否则报 `truncated` 且不分配整幅图像（里程碑 441；以前 65535² 的文件头会先分配 16 GiB，在 Linux 上抛 `std::bad_alloc`）。

**Targa 的 alpha。** 只有描述字节的 alpha 位数大于 0 时才用 alpha：32 位用第 4 字节，16 位用最高位，16 位灰度用第 2 字节。文件末尾有 TGA 2.0 页脚和 495 字节的扩展区时再看其中的 attributes type：0、1、2 表示 alpha 通道里不是透明度，忽略；3 是普通 alpha；4 是预乘 alpha，读时除回去（`round(c · 255 / a)`）。一张标明有 alpha、但 alpha 全为 0 的图按不透明打开，因为这种文件几乎总是写入程序没填 alpha，而不是整张图透明。

**Targa 写入。** `encode_tga` 按 Photoshop 的“Targa 选项”写 16、24 或 32 位真彩（`document.export` 的 `tga_bits`）、可选 RLE（`rle`），原点在左下角（Photoshop 也这样写），末尾带 TGA 2.0 页脚。24 位把合成图压在白色上（与 BMP、JPEG 相同）；32 位写不预乘的 RGBA，alpha 位数 8；16 位写 A1R5G5B5，颜色 `round(c · 31 / 255)`，alpha ≥ 128 时置位，alpha 位数 1。灰度文档（含位图文档）写 8 位灰度（类型 3 或 11），像素是压白后的 `(30R + 59G + 11B) / 100`，与 Photoshop 灰度 Targa 一样没有 alpha。RLE 包不跨扫描线（TGA 2.0 的要求），两个以上相同像素用重复包。打开灰度 Targa 得到灰度文档（`image_mode` 返回 `Gray`）。16 位文档写成 8 位、索引文档写成 RGB，这两条进导出报告的 `degraded`。

**核对。** `tools/format-check.py <editor-worker> tga` 用 Pillow 做独立的编码器和解码器：Pillow 写的 RGB、RGBA、L、LA、P（RLE）以及左上原点的文件，Worker 打开后与 Pillow 自己解码的结果逐像素相同（RGB 只比 alpha 大于 0 的像素）；Worker 写的 16 / 24 / 32 位、RLE 与否的文件，Pillow 解码后与 Worker 的合成相同（24 位与压白后的合成比；16 位差 1，Pillow 把 5 位扩展成 8 位时不用位复制）。

**Portable Bit Map 读取。** `sniff_image` 在 TIFF 之后、Targa 之前认 `P1`–`P7` 加一个空白字符的魔数。P1 / P4 是 PBM（1 = 黑），P2 / P5 是 PGM，P3 / P6 是 PPM，P1–P3 是 ASCII，P4–P6 是二进制，P7 是 PAM（`WIDTH`、`HEIGHT`、`DEPTH` 1–4、`MAXVAL`、可选的 `TUPLTYPE`，以 `ENDHDR` 结束）。文件头里的 `#` 注释到行尾为止，任何位置都跳过。`maxval` 可以是 1–65535：不超过 255 时按 `round(v · 255 / maxval)` 放大到 8 位；超过 255 时样本是两字节大端，按 `round(v · 65535 / maxval)` 放大到 16 位，高字节交给 `RowSink`、低字节交给低字节输出，所以文档以 16 位打开。PAM 的 `BLACKANDWHITE` 要求 `MAXVAL 1` 且 0 = 黑；`TUPLTYPE` 与 `DEPTH` 不符时拒绝；没有 `TUPLTYPE` 时按 `DEPTH` 解释（1 灰度、2 灰度加 alpha、3 RGB、4 RGBA）。大于 `maxval` 的样本夹到 `maxval`。解码前先按文件头算出至少需要的字节数（二进制按样本宽度，ASCII 每个样本至少一个字节），文件不够长就报截断，不会先分配一条超大的条带。

**Portable Bit Map 的颜色模式。** `image_mode` 对 PBM 和 PAM `BLACKANDWHITE` 返回 `Bitmap`，对 PGM 和一通道、两通道的 PAM 返回 `Gray`，其余返回 `Rgb`；打开后的文档分别是位图、灰度和 RGB 模式。

**Portable Bit Map 写入。** `encode_pnm` 写四种文件，`document.export` 的 `format` 为 `pbm`、`pgm`、`ppm` 或 `pam`，`ascii` 选 P1–P3。PBM、PGM、PPM 把合成图压在白色上；PGM 写 `(30R + 59G + 11B) / 100`（灰度文档直接写灰度值）；PBM 在亮度低于一半时写 1（黑）。PAM 写 `RGB_ALPHA`（灰度文档写 `GRAYSCALE_ALPHA`），保留不预乘的 alpha，只有二进制形式，因为 Netpbm 的 PAM 没有 ASCII 变体，`ascii` 与 `pam` 同时给出时报 `INVALID_ARGUMENT`。16 位文档在不缩放、不换颜色空间、没有 `matte` 时写 `maxval 65535` 的两字节样本（与 PNG 共用 `composite_region_deep` 的行源），否则写 8 位并在导出报告的 `degraded` 里记一条；PBM 总是 1 位。ASCII 每行不超过 70 个字符，这是 Netpbm 的要求。

| 导出格式 | 魔数 | 每个样本 | 透明度 | 报告里的 `degraded` |
| --- | --- | --- | --- | --- |
| `pbm` | P4，`ascii` 时 P1 | 1 位 | 压在白色上 | 非位图文档：“tones thresholded to black and white at 50%” |
| `pgm` | P5，`ascii` 时 P2 | 8 或 16 位 | 压在白色上 | 彩色文档：“color converted to grayscale” |
| `ppm` | P6，`ascii` 时 P3 | 8 或 16 位 | 压在白色上 | 索引文档：“Indexed Color saved as RGB” |
| `pam` | P7 | 8 或 16 位 | 保留 | 无 |

**核对。** `tools/format-check.py <editor-worker> pnm` 分三组。第一组让 Worker 打开别人写的文件：Pillow 写的 P6、P5、P4 与 16 位 P5，脚本手写的 ASCII P3、`maxval 1000` 的 P2、P1，以及 PAM 的 `RGB_ALPHA`、`GRAYSCALE_ALPHA` 与 16 位 `RGB`；打开后的像素与 Pillow 的解码（或已知的数组）逐像素相同，颜色模式与位深符合上面的规则。第二组让 Pillow 读 Worker 写的二进制与 ASCII 的 PPM、PGM、PBM，结果与压白后的合成、亮度、50% 阈值逐像素相同；PAM 由脚本解析，与合成相同。第三组把 16 位文档导出成 PAM 和 PPM，`maxval` 是 65535，重新打开后仍是 16 位，合成不变。Photoshop 的 PFM（32 位浮点）没有做，因为文档没有 32 位模式。

**Photoshop Raw。** Raw 文件只有可选的文件头和通道样本，没有任何描述，所以不参与嗅探：打开时由页面的“Photoshop Raw 选项”对话框给出版式，`document.open` 的 `raw` 参数带上宽、高、通道数、位深（8 或 16）、是否交错、字节顺序（`mac` 大端或 `ibm` 小端，只对 16 位有意义）和文件头字节数。`check_raw_layout` 先核对版式：宽高 1–2²⁰、通道 1–56（Photoshop 的上限）、文件头不超过 1 GiB，文件头加 `宽 × 高 × 通道 × 每样本字节` 不超过文件长度，否则报 `INVALID_ARGUMENT` 并写明需要和实有的字节数；文件更长时多出的字节不读，与 Photoshop 相同。`decode_raw` 按条带把每个通道的一段平面交给调用方（条带高度让一条带不超过 8 MiB），交错与否、字节顺序都在这里换成大端平面。`Kernel::open_raw` 用前 1 个或前 3 个通道建灰度或 RGB 的背景层（2 个通道 = 灰度加 1 个 Alpha 通道，4 个以上 = RGB 加 Alpha 通道），其余通道依次成为 `Alpha 1`、`Alpha 2`……；16 位时颜色进 `low` 平面，文档是 16 位，Alpha 通道只保留高字节（导入报告的 `degraded` 记一条）。

**Photoshop Raw 写入。** `document.export {format: "raw"}` 把合成图压在白色上，灰度文档写一个通道（亮度），其余写 R、G、B 三个通道，`alpha_channels`（默认 true）时再按文档顺序写 Alpha 通道（快速蒙版不写）。`interleaved`（默认 true）选交错或逐通道平面，`byte_order` 选 16 位样本的字节顺序，`raw_header` 在前面写那么多个 0 字节（Photoshop 的“文件头”选项）。16 位文档在不缩放、不换颜色空间、没有 `matte` 时写 16 位样本，Alpha 通道的 8 位值复制成高低两个字节。逐通道平面时 `encode_raw` 每写一个通道就重新取一遍合成图，换来不必把整张图留在内存里；交错时只取一遍。

| 选项 | 打开（`raw`） | 写入（`document.export`） |
| --- | --- | --- |
| 尺寸 | `width`、`height`，必填 | 文档或导出区域的尺寸 |
| 通道 | `channels`，1–56 | 1 或 3 个颜色通道加 Alpha 通道 |
| 位深 | `depth`，8 或 16 | 跟随文档 |
| 交错 | `interleaved`，默认 true | `interleaved`，默认 true |
| 字节顺序 | `byte_order`，默认 `mac` | `byte_order`，默认 `mac` |
| 文件头 | `header`，跳过的字节数 | `raw_header`，写 0 字节，最多 1 MiB |

**核对。** `editor_tests raw` 有五个测试：8 / 16 位、交错与否、两种字节顺序和带文件头的往返逐字节相同；一个 2 × 1 像素的例子逐字节核对交错、平面和字节顺序；装不下的版式给出错误；打开时灰度、RGB、Alpha 通道和 16 位都按上面的规则；导出再按同一版式打开，颜色、压白和 Alpha 通道不变。`tools/format-check.py <editor-worker> raw` 用 numpy 独立地排列字节：numpy 写的 5 通道文件（8 / 16 位、交错与否、两种字节顺序、9 字节文件头）打开后颜色与两个 Alpha 通道逐值相同，16 位的那几个再由 Worker 导出，与 numpy 按同一版式排出的字节完全相同；透明图层逐通道导出后与压白的合成相同。模糊测试目标 `raw` 从输入的前 4 个字节推出版式，解码成功时要求按同一版式重新编码得到相同的字节。

**文件头写 0 与 Photoshop 相同（M432 核对）。** M427 记下“写入的文件头总是 0”，M432 查了 Photoshop 的说明：存储 Raw 时的 Header 只是一个字节数，Photoshop 在文件开头插入这么多个 0 作为占位，默认是 0 字节，用户需要真正的文件头时再用十六进制编辑器把这些 0 换掉。这些 0 放在像素之前，文件长度是文件头加 `宽 × 高 × 通道 × 每样本字节`，不覆盖像素；Raw 文件里也没有任何记录宽高、通道或位深的结构。所以 `raw_header` 写 0 与 Photoshop 一致，代码不改。与 Photoshop 不同的只有打开时的 “Retain When Saving”：Photoshop 打开带文件头的 Raw 时可以记住读到的文件头字节，存回 Raw 时原样写回；编辑器打开时跳过文件头、不保留，存 Raw 副本时总是写 0。这一项没有做。

**WebP 的决定：M427 不加。** Worker 现在的第三方代码（§0）都是放进仓库的小型源码（stb、nlohmann/json、Little CMS），或者 FreeType 这样按系统库链接的依赖。WebP 只有 libwebp 一种完整实现，它是 BSD-3 许可（另附 Google 的专利授权），与现有许可兼容，但体量和风险都是一个新的大依赖：Homebrew 的 libwebp 1.6.0 静态库有 112 个目标文件（只解码的 `libwebpdecoder.a` 64 个），链进一个空程序后，arm64 剥离符号的可执行文件从 33 KB 增到 151 KB（只解码）或 302 KB（解码加有损与无损编码，含 `libsharpyuv`）。2023 年 libwebp 无损解码器的堆溢出（CVE-2023-4863）被在野利用过，所以加入时还要固定在修复后的版本、把 WebP 加进模糊测试。可行的做法有两种：一是像 FreeType 那样在 macOS 链接 Homebrew 的静态库、在 Dopame OS 链接发行版的 `libwebp`，构建改动小，但两个平台的版本不同；二是把 libwebp 的源码放进 `native/third_party/`，版本一致，但仓库里要多一个几十 K 行的 C 库。两种都要协调者决定，M427 不做；Photoshop 打开 WebP 只需要解码，若只加解码器，代价是上面的 118 KB。

### 6.96 智能滤镜的混合选项、滤镜蒙版与 PSD 往返（`smart_ops.cpp`、`psd_filters.cpp`、`psd_filter_effects.cpp`、`psd_smart.cpp`，里程碑 429）

Photoshop 的每个智能滤镜有自己的混合选项（模式和不透明度），每个智能对象还有一个滤镜蒙版，三样都存在 PSD 里。M429 之前编辑器一样都没有：存 PSD 时智能滤镜只留在像素里，打开带智能滤镜的 PSD 时整个智能对象按像素导入（§6.74）。这一节记下补上之后的渲染顺序、PSD 里的格式、我们的滤镜与 Photoshop 描述符的对应，以及认不出的滤镜怎么保留。

**渲染。** `render_smart_layer` 仍从源图开始，按矩阵画到画布，再依次跑启用的滤镜。一个滤镜的模式不是 Normal 或不透明度小于 1 时，它的结果用 `fade_raster` 与它自己的输入混合，这与 Edit ▸ Fade 是同一段代码。所有滤镜跑完后，若有启用的滤镜蒙版，结果再按蒙版值与未加滤镜的渲染混合：255 处是滤镜结果，0 处是原样。

| 方面 | 做法 |
| --- | --- |
| 存放 | `SmartObject::mask`，一个文档坐标的 `LayerMask`，与图层蒙版同一种结构 |
| 日志 | 瓦片记在 `<id>~fmask` 下，恢复时与源图一起重建 |
| 编辑 | 画笔、填充、渐变和调整用 `channel: "filter_mask"`，规则与图层蒙版相同（protocol §5.17.2） |
| 链接 | 链接时随智能对象的变换和画布调整一起变，不链接时只随画布调整 |
| 增删 | 没有智能滤镜时不能加蒙版；删掉最后一个智能滤镜时蒙版一起删掉 |

**PSD 里的格式。** 按 ag-psd 的读写代码（`additionalInfo.js`，MIT）和它的五个样本文件（Photoshop 写的）整理。

| 位置 | 内容 |
| --- | --- |
| `SoLd` / `SoLE` 描述符的 `filterFX` | 类 `filterFXStyle`：`enab`、`validAtPosition`、`filterMaskEnable`、`filterMaskLinked`、`filterMaskExtendWithWhite`、`filterFXList` |
| `filterFXList` 的一项 | 类 `filterFX`：`Nm  ` 名字、`blendOptions`（`Opct` 百分比、`Md  ` 模式）、`enab`、`hasoptions`、`FrgC`、`BckC`、`Fltr` 参数、`filterID` |
| 全局块 `FEid` / `FXid` | 版本 3，之后一串条目，每条以 u64 长度开头，补 0 到 4 字节 |
| 条目头 | Pascal id（等于 `SoLd` 的 `placed`）、版本 1、u64 正文长度、矩形（上、左、下、右）、位深、最大通道数 24 |
| 条目的通道 | 26 个槽，每个 u32 存在标志，存在时 u64 长度、u16 压缩和数据；0–2 是 RGB，25 是 alpha |
| 条目的蒙版 | u8 标志，为 1 时跟矩形、u64 长度、u16 压缩和 8 位蒙版 |
| 压缩 | 0 原样、1 RLE（每行 4 字节计数）、2 zip、3 带预测的 zip；我们写 0 |

读的时候 `psd_filter_effects` 按 `placed` 找到这个智能对象的条目，把蒙版解进文档坐标，`filterMaskLinked` 给出链接。写的时候每个带滤镜的智能对象生成一个条目：通道是未加滤镜的渲染，蒙版是滤镜蒙版，没有蒙版时标志写 0。打开时读到的条目，只要它的 `placed` 还在文件里就原样写回。没改过的文件，`SoLd` 与 `FEid` 都是受保护的保留块，逐字节写回。PSB 用同一个写入器，`FEid`、`FXid`、`FMsk` 与 `lnk2` 都走 8 字节长度。

**滤镜的对应。** `psd_filters.cpp` 的两张表把我们的滤镜种类对到 Photoshop 的类、`filterID` 和参数键。读的时候先看项里有没有私有键 `dopameArgs`（我们写的原始参数）：只有用它重新生成的 `Fltr` 与 `filterID` 和文件里的相同时才用它，否则按表反解。“确定”指类名、键名和取值类型与 Photoshop 写的文件一致。

| 范围 | 我们的种类 | 依据 | 把握 |
| --- | --- | --- | --- |
| 模糊 | `gaussian_blur`、`box_blur`、`motion_blur`、`surface_blur`、`smart_blur`、`radial_blur` | ag-psd 样本 | 确定 |
| 锐化 | `unsharp_mask`、`sharpen`、`sharpen_more`、`sharpen_edges` | ag-psd 样本 | 确定 |
| 杂色 | `add_noise`、`median`、`dust_scratches`、`despeckle` | ag-psd 样本 | 确定 |
| 其它 | `high_pass`、`minimum`、`maximum`、`offset`、`custom`、`de_interlace`、`ntsc_colors` | ag-psd 样本 | 确定 |
| 风格化 | `emboss`、`wind`、`trace_contour`、`tiles`、`extrude`、`find_edges`、`solarize` | ag-psd 样本 | 确定 |
| 像素化 | `mosaic`、`crystallize`、`pointillize`、`mezzotint`、`color_halftone`、`facet`、`fragment` | ag-psd 样本 | 确定 |
| 扭曲 | `twirl`、`pinch`、`spherize`、`polar`、`ripple`、`zigzag` | ag-psd 样本 | 确定 |
| 无参数 | `average`、`blur`、`blur_more` | ag-psd 样本 | 确定 |
| 渲染 | `fibers`、`clouds`、`difference_clouds` | 键来自 Photoshop SDK 的 `PITerminology.h`；样本里的颜色是 CMYK | 不确定 |
| 扩散 | `diffuse` 的 Normal 模式 | 样本里只有各向异性 | 不确定 |
| 波浪 | `wave` 的单个生成器 | 样本里是多个生成器 | 不确定 |
| 滤镜库 | 47 种效果，类 `GEfc`、列表 `GEfs`、种类 `GEfk`，`filterID` 1195730531 | 容器键是推测；效果键来自 `PITerminology.h`；没有样本 | 不确定 |

数值的换算只有两处用重新渲染核对过：样本里 Photoshop 的高斯模糊 5.7 和方框模糊 10，我们重新渲染后不透明像素 99.99 % 与 100 % 相差不超过 3。别的换算是推测，例如 ripple 的 8 / 16 / 32 对 `Sml` / `Mdm` / `Lrg`、spherize 只认 `Nrml` 模式、radial_blur 只认中心在正中。

**认不出的滤镜。** 表里没有的类，或值超出我们范围的项，成为 `psd_kept` 滤镜：参数是 `{kind: "psd_kept", name, class, enabled, descriptor}`，`descriptor` 是整项描述符的十六进制。它总是关着，打开它的 op 返回 `INVALID_ARGUMENT`，打开文件时报告 `smart filter '<名字>' kept but not applied (<原因>)`。导出时原样写回，只把 `enab` 写成 false，让文件里的滤镜列表与存下的像素一致。ag-psd 的 55 个滤镜的样本里，留下的是 Curves、Liquify、Smart Sharpen、Reduce Noise、Lens Flare、Shear、Displace、Shape Blur、各向异性的 Diffuse、多生成器的 Wave 和 CMYK 颜色的 Fibers、Clouds、Difference Clouds。反过来，我们的滤镜在 Photoshop 里没有对应项时（如 `oil_paint`）不写进 `filterFX`，导出报告 `smart filter <种类> saved only in the pixels (<原因>)`。

**读的两处修正。** 两处都在智能对象之外，但不修就读不到样本里的 `FEid`。

| 位置 | 以前 | 现在 |
| --- | --- | --- |
| `psd_read.cpp` 的全局块 | 按文件偏移对齐到 4 字节；77 字节的 `CAI ` 块之后的块都读错了位置 | 先跳过把块长补到 4 的倍数的 0，再按原规则对齐 |
| `psd_descriptor.cpp` | `obj ` 引用、`comp`、`type` / `GlbC`、`GlbO`、`Pth ` 读不出或丢掉 | 引用存成 `{_ref}`，`comp` 存成 `{_comp}`，类引用存成 `{_classref, _reftype, _refname}`，`GlbO` 加 `_global`，`Pth ` 存原字节；写回逐字节相同 |

**核对。** `test_psd_smart_filters.cpp` 有四个测试，夹具是 ag-psd 的两个样本（`ag-psd-smart-filter.psd`、`ag-psd-smart-filter-liquify.psd`，MIT 许可，见 `ag-psd-LICENSE.txt`）：

- Average 的样本打开后有滤镜蒙版，不改就存，`SoLd` 与 `FEid` 逐字节相同；
- Liquify 的样本里 Liquify 成为关着的 `psd_kept`，打开它被拒绝，加一个高斯模糊后导出为 `[LqFy 关, GsnB]`，再打开不变；
- 编辑器里做的高斯模糊、Add Noise（Screen 60 %）、Cutout 加一个画过的蒙版，分别存 PSD 和 PSB 再打开：键、参数、蒙版和合成都相同，打开后改一个滤镜，合成随之改变；
- Twirl 加 Oil Paint：Oil Paint 报告只存在像素里，Twirl 写成 `Angl` 40。

`tools/psd-check.py <editor-worker> smart-filters` 让 psd-tools 读我们写的文件：PSD 与 PSB 都读出三个滤镜和各自的模式、不透明度，`FEid` 的蒙版有 960 个黑像素，ag-psd 的五个样本都读得出。psd 流测试的夹具从 4 个变成 6 个，275 个文件不改就存都逐字节相同。五个样本里有合并图的两个，打开后的合成与合并图最大差 1。

**没做。** 从 Photoshop 打开的、我们认得的滤镜没有对话框状态 `ui`，所以双击打不开它的对话框；`FMsk` 只保留，不生成；“没有蒙版”在 `FEid` 里我们写一个 0 字节，Photoshop 自己怎么写没有核对；没有验证 Photoshop 能否打开我们生成的 `filterFX` 和 `FEid`。

### 6.97 已安装字体的列表与命名样式（`text/font_catalog.cpp`、`text/font_source.cpp`、`text/font_name.cpp`、`worker/methods/text.cpp`，里程碑 437）

M437 之前页面的字体菜单是写死的 9 个家族，样式只有 Regular、Bold、Italic 和 Bold Italic 四种，于是 Avenir Next Demi Bold、Helvetica Neue Light 这类字面在编辑器里选不到，打开 PSD 时也会被换成最接近的“粗 / 斜”组合。Photoshop 的字符面板列出所有已安装的家族和每个家族的全部样式。现在 Worker 枚举已安装的字体，用新方法 `text.fonts` 交给页面，字体串也能直接写出样式名。

**枚举。** 每个 `FontSource` 多了 `list`，把能用的字面逐个列出，`group_fonts` 再按家族分组和排序。三种来源的取法如下表。

| 来源 | 列出字面的方式 | 字重 | 宽度 | 集合里的序号 |
|---|---|---|---|---|
| CoreText（macOS） | `CTFontCollectionCreateFromAvailableFonts` 的全部描述符，读家族名、样式名、PostScript 名、文件和字体特征 | `kCTFontWeightTrait` 按最近的 CSS 档换成 100–900 | `kCTFontWidthTrait` 换成百分比 | 不在枚举时算，用到时按 PostScript 名在 `.ttc` 里找 |
| fontconfig（Linux 和 Dopame OS） | `FcFontList`，只要可缩放的字体 | `FcWeightToOpenType` | `FC_WIDTH` 本身就是百分比 | `FC_INDEX` |
| 目录（测试与 `EDITOR_FONT_DIR`） | 用 FreeType 打开目录里的每个字面 | OS/2 的 `usWeightClass` | OS/2 的 `usWidthClass` | 字面序号 |

家族名和样式名都用字体自己的英文名（CoreText 不取本地化的名字，FreeType 优先取排版家族名 ID 16 和 ID 17），所以“苹方-简”在菜单里是 PingFang SC，与 Photoshop 的英文界面相同。家族按名字不分大小写排序，同名不同大小写的家族并在一起，以点开头的隐藏家族不列。家族内的样式先按宽度（正常宽度在前），再按字重，同字重时正体在前，所以 Helvetica Neue 的 Condensed Bold 排在全部正常宽度的样式之后。同一家族里 PostScript 名重复的字面（同一个字体装在两处）只留第一个。

**缓存。** 枚举结果存在 `FaceRegistry` 里，是一个不可变的 `FontCatalog`，以 `shared_ptr` 交出，第二次调用不再枚举。`set_dir` 换字体目录时清掉缓存，`text.fonts` 带 `refresh: true` 时重新枚举（装了新字体之后用）。Worker 启动时不枚举，第一次有人调用 `text.fonts` 才做，所以启动时间不变。枚举在文字引擎的锁里进行，第一次调用期间的 `text.layout` 要等它结束。

**命名样式。** 字体串在原来的 `[bold] [italic] "家族"` 之外多了一种写法 `"家族" 样式名`，例如 `"Avenir Next" Demi Bold`。`parse_font_name` 把右引号之后的文字当作样式名。样式名是 Regular、Bold、Italic 或 Bold Italic（不分大小写）时仍按粗体和斜体两个特征处理，`font_name_string` 也把这四种写回老的前缀形式，所以老文档、日志和预设里的字体串不变。其他样式名由 `FontSource::by_style` 按家族名加样式名找字面：CoreText 用带两个属性的描述符，再核对得到的家族名和样式名；fontconfig 用 `FC_FAMILY` 加 `FC_STYLE` 匹配，再核对；目录来源直接比较。找到的字面不做仿粗或仿斜。找不到时，样式名里有 bold、black 或 heavy 就当粗体，有 italic 或 oblique 就当斜体，走原来的特征解析，缺的样式照旧合成。

**PSD。** 打开 PSD 时 `by_postscript` 同时取回字面的样式名，所以 `AvenirNext-DemiBold` 读成 `"Avenir Next" Demi Bold`，以前读成 `bold "Avenir Next"` 后画的是 Bold 字面。存 PSD 时命名样式经 `by_style` 取回 PostScript 名；字体没装时按“家族去空格-样式去空格”猜一个名字，例如 `MissingFamily-Heavy`，再打开时它和以前一样报告字体未安装并按猜出的粗细显示。

| 测量（Apple M4，本机系统字体，`native/build/editor-worker`，Bun 1.4.5 的 `WorkerClient`，负载约 3.5） | 结果 |
|---|---|
| 家族数与字面数 | CoreText 246 个家族、631 个字面（描述符 655 个，重复的去掉） |
| 第一次 `text.fonts` | 枚举 44–52 ms，往返 45–54 ms（5 个新进程） |
| 第二次 `text.fonts` | 往返 1.1 ms，`cached: true` |
| 回执大小 | JSON 113,571 字节 |
| Worker footprint | 枚举前 1.9 MB，枚举后 7.7–7.8 MB（多出的主要是 CoreText 自己的缓存） |
| 同一台机器上 Homebrew fontconfig 的枚举 | 373 个家族、1,206 个字面，第一次 61 ms，第二次进程 14 ms（只用来核对 fontconfig 的代码路径） |

在 CoreText 上另做的原型里，若枚举时就用 FreeType 打开每个集合文件求序号，冷缓存时要多 225 ms、热缓存时多 25 ms，所以 CoreText 的序号留到用到时再算。

**测试。** `tests/text/test_text_fonts.cpp` 有 4 个：字体串的两种写法与互相转换；目录来源的列表（3 个家族、4 个字面，Noto Sans Plain 的 Regular 和 Demi Bold 的顺序、字重、文件和序号）、缓存、`refresh` 和换目录；分组时不分大小写、去掉隐藏家族与重复字面、排序和字重换算；命名样式的解析、找不到样式时的仿粗，以及 PostScript 名双向的对应。`tests/document/test_text.cpp` 加 1 个，检查 `text.fonts` 的回执形状、缓存标志和参数校验，并确认命名样式画出的像素与常规字面相同（夹具只改了名字）而 `bold` 前缀会仿粗。`tests/document/psd/test_psd_text.cpp` 加 1 个，命名样式和一个没装的命名样式存 PSD 再打开。新夹具 `NotoSansPlainDemi-Test.ttf` 由 `tools/font-variant.py` 从 `NotoSansPlain-Test.ttf` 改名字表和 OS/2 字重得来，字形不变，许可同 OFL；文件名排在 `NotoSansPlain-Test.ttf` 之后，目录来源按特征解析 Noto Sans Plain 时仍先选到原来的常规字面。fontconfig 的分支在本机用 Homebrew 的 fontconfig 编译运行过一次（上表），没有在 Linux 或 Dopame OS 客户机里跑。

### 6.98 路径文字与形状内文字（`text/layout_path.cpp`、`text/path_geometry.cpp`、`ops/path_ops.cpp`、`psd/psd_text_frames.cpp`，里程碑 439）

Photoshop 的文字工具点在路径上时，文字沿路径排列（Type on a Path）；点在闭合路径里面时，文字在路径围出的形状里换行（区域文字）。M439 之前编辑器只有点文字和框文字，PSD 里的路径文字打开后变成文本框。现在 `TextSpec` 多了可选的 `path`（`{mode: "on" | "in", subpaths, start?, end?, flip?}`，protocol §5.10），排版与栅格化都在 Worker 里，页面只画光标、选区和路径上的标记（page §35）。

**沿路径。** `layout_on_path` 先把整段文字当作一行点文字整形（换行当空格），再把路径按 §5.16 的规则展平：直线段一步，曲线段的步数是控制多边形长度向上取整，夹在 4 到 1024 之间。`start` 与 `end` 是沿路径的弧长（文档像素）；开放路径默认从起点到终点，闭合路径的范围可以跨过起点并绕回来。每个字簇的前进宽度中点放在它的弧长上，字形绕这个点转到该处的切线方向，所以字形不会因为曲率而错位。文字在路径行进方向的左侧（屏幕坐标里叉积为负的一侧），`flip` 把路径反着走、文字换到另一侧。对齐在 `start` 与 `end` 之间进行；超出范围的字簇不画，回执的 `overflow` 为真。字距、字偶距、基线偏移、上下标、缩放都在整形时作用，基线偏移沿法线移动字形；下划线与删除线变成沿曲线的多边形带。竖排文字沿路径排一列：中日韩字符保持直立，拉丁字母转 90°，与 §6.87 相同。

**形状内。** `layout_in_path` 把闭合子路径展平成环，从最上沿往下按行距逐行取文字带 `[基线 − 上升, 基线 + 下降]`，用奇偶规则求整条带都在形状内的区间。一条带里有几个区间就依次放几段文字，所以星形的两只角会各放一段。左右缩进从每个区间两端扣除，首行缩进只用于每段的第一行，段前段后间距加在段落之间。断行规则与框文字相同（§6.77）；一个词比所有区间都宽时按字符断开。放不下的文字不画，`overflow` 为真。竖排的形状内文字 → `UNSUPPORTED`。

**栅格化与回执。** 栅格器按任意角度旋转字形轮廓，并能填多边形。`text.layout` 的回执多出 `overflow`、`path_carets`（每个 UTF-16 边界一组 `x, y, angle`）和 `path_length`；`bounds` 是字形实际覆盖的范围，图层的像素范围也取它。

**路径的编辑。** 选中路径文字图层时，快照的 `paths` 多出一条 `tp:<图层 id>`（名字是 “<图层名> Type Path”，带 `type_path`），与 Photoshop 的路径面板一样。对它做 `path.set` 会在同一个事务里替换文字的子路径并重排、重画图层，撤销一步回到原样；重命名和删除被拒绝。移动图层、移动或裁切画布时路径跟着文字原点一起平移。

**PSD。** Photoshop 只在文档级的 `Txt2`（另一份 EngineData）里存路径文字的路径和范围，图层的 `TySh` EngineData 只写 `ShapeType 1` 和路径的外接框。读写时用到的键如下表。

| 位置 | 内容 | 编辑器里的对应 |
|---|---|---|
| `TySh` 的 `TextIndex` | 文字对象在 `Txt2` `/1/1` 里的序号 | 找到图层的文字对象 |
| `Txt2` `/1/1[i]/…/0[0]/0` | 文字对象引用的框（frame）序号 | 找到图层的框 |
| `Txt2` `/0/8/0[j]/0/1/0` | 每段三次曲线 8 个数（起点、两个控制点、终点） | 子路径的锚点与手柄 |
| `Txt2` `/0/8/0[j]/0/2/0` | 框的类型：没有是点文字，1 是框或区域，2 是路径 | 1 且不是矩形时为 `in`，2 为 `on` |
| `Txt2` `/0/8/0[j]/0/2/2` | 框到文字空间的矩阵 | 乘上 `TySh` 的变换后得到文档坐标 |
| `Txt2` `/0/8/0[j]/0/2/6` | 范围 `[起, 止]`，单位是段序号加贝塞尔参数，−1 为默认 | `start` 与 `end`（换成弧长） |
| `Txt2` `/0/8/0[j]/0/2/11/0` | 反向（ag-psd 称 `reversed`） | `flip` |

闭合路径的默认范围从最后一个锚点开始，这与 Photoshop 自己存的样例一致。读不出来的框给出说明并按文本框打开；竖排的区域文字也按文本框打开并说明。写出时，只要文档里有路径或区域文字、且有任何文字图层改过，就为新建和改过的图层生成文字对象与框（字体、字符与段落样式、框）：新式 `Txt2` 把它们拼进原文件，读不出对象的旧式 `Txt2` 重新生成并按原 `TextIndex` 留位；没改过的图层 `TySh` 照原样写（里程碑 453，§6.111；之前所有文字图层按顺序重写 `TySh` 和 `TextIndex`）；`flip` 写成反向的路径，`start` 与 `end` 换回段序号加参数（没有 `end` 时止点写 −1），导出报告写明这个 `Txt2` 没有在 Photoshop 里核对过。文档没有改过时 `Txt2` 和 `TySh` 原样写出，逐字节不变。

| 测量（Apple M4，`editor_tests` 里的计时，与门禁同时运行） | 结果 |
|---|---|
| 2025 个字符排在 40 段的波浪路径上（10,087 px） | 排版 0.32 ms，栅格化 2.66 ms |
| 画在范围内的字形 | 846 个，其余超出 |
| 同一测试在高负载时 | 排版约 0.6 ms，栅格化约 4.5 ms |

**测试。** `tests/text/test_text_path.cpp` 有 15 个：圆上 22 个字形中点的半径误差最大 0.025 px、角度误差最大 0.0045 rad，S 形曲线对照精确的贝塞尔切线（0.0026 rad），超出、对齐、翻转、基线偏移、字距、竖排、带内区间和区域断行，以及上面的计时。`tests/document/test_text_path_ops.cpp` 有 2 个：`tp:` 路径的列出、`path.set` 重排、拒绝重命名与删除、平移与撤销，以及参数校验。`tests/document/psd/test_psd_text_path.cpp` 有 4 个：按 Photoshop 形状手写的框、范围与翻转的往返、ag-psd 的 CS6 路径文字样例（`tests/fixtures/ag-psd-text-path.psd`，MIT，许可在 `ag-psd-LICENSE.txt`）打开后的路径与原样保存，以及编辑器做的路径文字和区域文字存出再打开、再改一次。`tools/psd-check.py text-path` 用 psd-tools 读回 `Txt2`，核对每个路径文字图层的框类型、段数、矩阵和范围；它对编辑器写出的文件和 5 个 Photoshop 样例都报告 0 个问题，ag-psd 30.1.0 也读出了生成的框。语料库 309 个文件里能打开的 269 个导出后与 `main` 的 Worker 逐字节相同，语料库里没有路径文字。

**没有确认的地方。** 生成的 `Txt2` 没有在 Photoshop 里打开过；区域文字的框在 Photoshop 样例里的含义只按 ag-psd 的读法推断；`TxPT`、`TxPR`、`TxMP` 这几个图层键不读也不写；Photoshop 存的显式闭合范围（不是 −1）只在样例里见过一种；字形在路径上的位置没有和 Photoshop 的像素对照。

### 6.99 Photomerge：特征点配准、投影、接缝与多频段融合（`operators/stitch/`、`ops/layer_ops.cpp`，里程碑 440）

Photoshop 的 File ▸ Automate ▸ Photomerge 把几张有重叠的照片拼成全景：先把它们载入一个文档的不同图层，再按特征点配准、投影到一个共同的面上、找接缝、调曝光，最后每张照片仍是一个图层，带一个只露出自己那块的蒙版。M440 之前菜单项只把文件载入堆栈，再用 `layers.auto_align {chain: true}` 按相位相关平移对齐，只能处理平移。现在 Worker 有一个 op `layers.photomerge`（protocol §4 的 op 表与 Photomerge 一段），做完整的流程；页面的对话框与进度见 page §36。

**流程。** 每一步都在一个 `Interrupt` 里跑，开始时用 `Interrupt::progress` 报阶段名和进度（§3），所以页面能显示 “finding seams 35 %”，`job.cancel` 也能在任何一步停下。

| 阶段 | 文件 | 做法 |
|---|---|---|
| 读入 | `photomerge.cpp` `make_work_image` | 每层在画布内的像素按整数倍盒式缩小到不超过 1.5 MP，得到 RGBA 和灰度两份 |
| 特征点 | `features.cpp` | 类 ORB：5 级金字塔（比例 1.3），FAST-9 阈值 16，按 Harris 响应排序并按 10 × 10 的格子分配，每张最多 2500 个；方向用半径 15 的灰度质心，描述子是 256 对点比较（半径 13 内，按方向旋转）的 256 位串 |
| 匹配 | `features.cpp` `match_features` | 所有图像两两之间暴力求 Hamming 最近与次近，比值小于 0.8、距离不超过 80，且双向互为最近 |
| 单对模型 | `registration.cpp` `estimate_pair` | RANSAC：单应 4 点（最多 2000 次）、相似 2 点、平移 1 点（最多 500 次），门限 3 px × 缩小倍数，次数按 99.5 % 置信度提前结束，再用内点重算 3 轮；内点不超过 `8 + 0.3 × 匹配数` 的对丢掉；单应还要求内点外接框的四角映射后仍是同向的凸四边形，面积比在 0.2 到 5 之间 |
| 整体配准 | `bundle.cpp` | 在最大的连通分量里按单对置信度取一棵最大生成树，参考图是树上离心率最小的一张，沿树连乘得到初值，再用 Levenberg–Marquardt 解全部图像（Huber 损失）；平面模型解每张的单应、相似或平移，旋转模型解每张的旋转（3 个参数）、一个共同的焦距和可选的径向畸变 `k1` |
| 投影 | `projection.cpp`、`photomerge.cpp` `make_map` | 旋转模型做波形校正（把各相机的上方向拉到一个平面里），再投影到透视、柱面或球面；画布尺寸超过 16384 时整体缩小并写进警告 |
| 曝光 | `compose.cpp` `fit_vignette`、`solve_gains` | 把每张以不超过 1.5 MP 的总画布分辨率投影一份，用重叠处的均值按 Brown 与 Lowe 的最小二乘解每张每通道的增益（噪声 σ 10、增益先验 σ 3，再以参考图为 1 归一）；勾选 Vignette Removal 时先用重叠处的比值拟合一个共同的径向衰减 `exp(a·r² + b·r⁴)` |
| 接缝 | `compose.cpp` `find_seams` | 同一低分辨率上，每对重叠用图割（push-relabel）分开：边权是两图的颜色差除以梯度，所以接缝走两图一致、纹理强的地方；离重叠区边缘越近另加代价（`kSeamEdgeCost`，按到边缘的 BFS 深度），只被一张图覆盖的像素接到那张图的端点 |
| 变形 | `compose.cpp` `warp_full` | 每张按映射逆向取样（双三次，按 alpha 加权），同时乘上增益与暗角校正（夹在 0.25 到 4 倍），写成画布大小的图层 |
| 融合 | `blend.cpp` `blend_layers` | 接缝标签放大到全分辨率成为 0 / 255 蒙版；拉普拉斯金字塔多频段融合（频段数 `ceil(log2(0.05·√面积)) − 1`，1 到 10），按 256 px 的核心块加 128 px 边距并行，结果写回每层蒙版内的像素 |

**布局。** `layout` 决定模型和投影：Reposition 用平移，Collage 用相似变换，两者都在平面上；Cylindrical 和 Spherical 用旋转模型投到柱面或球面；Perspective 用旋转模型投到参考图的平面，旋转模型比单应差或画布会太大时改用单应。Auto 先比较旋转模型和单应的残差，旋转模型不比单应差太多（不超过 1.5 倍或 1 px）时按视角选投影：水平 100°、垂直 70° 以内且透视画布不超过图像总面积的 2.5 倍时用透视，垂直超过 100° 用球面，其余用柱面；否则用单应。Geometric Distortion Correction 只在旋转模型里有效，单应胜出时写一条警告。

**图层与蒙版。** 每张照片保留为自己的图层，像素换成变形后的图像，画布扩大到全景的大小。勾选融合时每层得到一个硬边蒙版，只露出接缝分给它的部分，蒙版内的像素是融合后的值，蒙版外仍是这张照片自己（校正过增益）的像素，所以以后改蒙版仍能露出原图。不融合时去掉已有的蒙版，图层按堆栈顺序互相遮挡。和别的图都不重叠的照片被隐藏，并在警告里说明。

**两个修正。** 接缝的图割起初把源点和汇点的容量设成 `1e9`，单精度下与 0.1 量级的边权相加后丢掉了全部精度，push-relabel 得到的割常常贴在重叠区的边上，融合的低频段因此在那里出现约 6 级的亮带。容量改成 64 以后，割落在重叠区中间、沿内容的边走。融合时较粗的频段在覆盖范围的边缘外用推拉补洞的值，会把边外的颜色带进来；现在每层在每一级的权重乘上 `1e−3 + valid³²`，`valid` 是这一级和下一级覆盖率的较小值。

**确定性。** RANSAC 的随机数由 `seed`（默认 1）、两张图的序号混合而成；所有并行步骤只写自己的行、块或图像对，没有跨线程的浮点归约，所以同样的图层和参数在不同线程数下得到逐字节相同的图层与蒙版（测试比较 1 个和 6 个线程）。

**基准。** `editor-bench --photomerge` 从一张场景图（`--scene` 读 PNG / JPEG，`--scene-size` 生成合成场景）按已知的旋转、焦距、曝光、暗角和畸变渲染出若干张视图（`--grid`、`--view-size`、`--hfov`、`--overlap`、`--exposure-spread`、`--vignette`、`--distortion`），跑一次 Photomerge，打印各阶段时间、`footprint`、增益、与真值比较的点对误差和接缝处的梯度误差；`--dump` 写出视图、合成图、标签图和各层。以下在 Apple M4 上 10 个线程，场景 8192 × 4096，柱面布局，三张之间的曝光比最大 1.353：

| 测量 | 3 × 12 MP（1 × 3） | 6 × 24 MP（2 × 3） |
|---|---|---|
| 画布 | 8710 × 3073 | 13746 × 7651 |
| 总时间 | 785 ms | 2375 ms |
| 找接缝 | 257 ms | 400 ms |
| 变形 | 171 ms | 697 ms |
| 融合 | 251 ms | 1048 ms |
| 峰值 footprint | 777 MB | 1.87 GB |
| 开始前的 footprint | 320 MB | 798 MB |
| 点对误差（平均 / 最大） | 0.301 / 0.726 px | 0.605 / 1.54 px |
| 校正后的曝光比 | 1.011 | 1.026 |

6 × 24 MP 解出的焦距是 5195.1，真值 5196.2。接缝的可见度用梯度误差量：拿同一组视图在曝光相同时的合成作参照，算结果与参照的横向亮度梯度之差，除以参照的平均梯度；分别统计分属两张图的相邻像素对（接缝处）和同属一张图的像素对（其他地方，是插值和噪声带来的底数）。

| 数据 | 接缝处 | 其他地方 |
|---|---|---|
| 3 × 12 MP | 0.326 | 0.256 |
| 6 × 24 MP | 0.467 | 0.277 |
| 合成场景 3 × 1600 × 1200 | 0.289 | 0.247 |
| 照片场景 3 × 1200 × 800，暗角 0.25 | 0.542 | 0.458 |
| 透视 3 × 12 MP，视角 40°，暗角 0.3，`k1` −0.05 | 0.726 | 0.336 |

最后一行解出的 `k1` 是 −0.0491（真值 −0.05），焦距 5550（真值 5495），暗角 a = −0.292、b = −0.062。视角加到 60°（总跨度 144°）时 Perspective 放不下，改用单应并写一条警告，此时不做畸变校正，接缝处的误差是 2.58。

**火焰图。** 6 × 24 MP 重复 6 次，用 `sample` 采样、`tools/sample-folded.ts` 折叠、inferno 画图。优化前变形占一半以上；`warp_full` 加了不查边界的内部快速路径、暗角的 `exp` 每像素只算一次，`label_rect` 缓存上一次的图层和瓦片，`down` 的横向一遍去掉内部的夹值，6 × 24 MP 的变形从 1223 ms 降到约 660 ms。之后的分布：

| 函数 | 样本占比 |
|---|---|
| `warp_full` | 29 % |
| `label_rect` | 13 % |
| `down` | 11 % |
| `solve_push_relabel`（每对串行） | 10 % |
| 融合的逐块循环 | 5.5 % |
| `detect_features` | 4.8 % |
| `best_two` | 4.7 % |

**测试。** `tests/operators/stitch/test_photomerge.cpp` 有 11 个，场景由 `tests/support/panorama_scene.hpp` 按已知的旋转和焦距渲染：特征点在平移的裁切上 835 个匹配里 814 个在 3 px 内；RANSAC 在离群点中找回单应，角点误差 0.079 px；三张旋转视图对齐到 1 px 以内（Auto 布局平均 0.113 px、最大 0.302 px）；六种布局各选到预期的投影；6 张转满一圈的视图首尾闭合（平均 0.124 px、最大 0.342 px）；Reposition 和 Collage 找回平面上的位移（Collage 最大 0.135 px）；融合把接缝处的梯度误差从硬接缝不调增益的 7.63 降到 0.468（底数 0.177）；1 个和 6 个线程逐字节相同；暗角拟合的角落增益 1.532（真值 1.538）；畸变校正得到 `k1` −0.0751（真值 −0.08），残差从 1.378 降到 0.796 px；最后一个走 op：画布变宽、蒙版互不重叠、撤销复原、Reposition 不融合时没有蒙版、少于两层和错误的布局被拒绝。`tests/service/test_jobs.cpp` 多了 `job.progress` 的两个。

**没有确认的地方。** 没有和 Photoshop 的输出对照过投影的选择、接缝位置或曝光；没有用真正分别拍摄的照片测过，照片场景是从一张照片渲染的视图；Perspective 在跨度很大时退回单应，不做畸变校正；每对重叠的图割串行，6 × 24 MP 时约 0.4 s；`label_rect` 每个块重算一次标签；所有图像两两匹配，所以张数多时匹配按平方增长，op 最多收 250 张。

### 6.100 对象身份：内容身份、链接身份与链接智能对象（`document.cpp`、`kernel_history.cpp`、`recovery.cpp`、`psd_kept.cpp`、`psd_document.cpp`、`psd_smart.cpp`，里程碑 442）

2026-12-06 外部审查报告 §3.4 / T03 指出，PSD 导出用图层的 `generation` 判断从原文件保留下来的块（`SoLd`、`SoLE`、`TySh` 等，protocol §3.2）还能不能写回。`generation` 是显示缓存的计数，撤销和重做也拿新值（§2），所以在智能对象上画一笔再撤销，像素与原来逐字节相同，`SoLE` 却不再写出，重启恢复后同样如此。M442 把“对象是不是原来那个”从显示计数里分出来，分成内容身份和链接身份两部分。

| 字段 | 在哪里 | 什么时候变 | 谁用 |
|---|---|---|---|
| `generation` | `Layer` | 每次像素可能变化，包括撤销与重做 | 页面的瓦片缓存键 |
| `content` | `Layer` | 只在提交里新建图层或改了它的像素时，取这次的新 `generation`（`assign_content`，`run_commit` 在 `assign_generations` 之后调用） | PSD 导出的复用判断 |
| `LayerKept::content` | 打开 PSD 时记下 | 不变 | 与图层当前的 `content` 比较 |
| `LayerKept::link` | 打开 PSD 时记下（`link_state`） | 不变 | 与图层当前的链接状态比较 |

撤销、重做和丢弃预览不调用 `assign_content`，图层连同 `content` 一起回到 `HistoryEntry` 里存的状态，所以编辑再撤销后 `content` 回到打开时的值。日志的节点 JSON 写 `"content"`，恢复时读回；没有这个键的旧日志取 `generation`，旧的 `psd_kept` 记录同样把 `"generation"` 当作 `content` 读。

`link_state` 是智能对象的源到画布矩阵，加上它的文件的 id、名字、类型、sha256 和是否内嵌，不是智能对象时为空。`pixels_kept` 要求内容身份、`smart_version`、链接状态、文字和矢量蒙版都与打开时相同。所以两种反例都会作废旧块：图层编辑后像素碰巧与原来相同（内容身份变了）；Replace Contents 换成像素完全相同的内容（文件 id 和 sha256 变了，导出写新的 UUID 和 `SoLd`）。

**链接智能对象。** 以前只有 `SoLE`、或 `SoLd` 指向外部文件（`liFE` 条目或没有数据）的图层打开成普通像素图层，可以直接在上面画，画完 `SoLE` 就丢了。现在 `psd_smart.cpp` 的 `external_link` 给这种图层一个没有字节的 `SmartFile`（`PsdSmartImport::link`），`import_smart` 把图层的缓存像素当作源，生成一个链接智能对象。

| 情形 | 结果 |
|---|---|
| 打开 | 智能对象，源是缓存像素，节点的 `smart.file.linked` 为真；报告 `degraded` 一条（链接的文件不在文档里），`preserved` 记链接智能对象的个数 |
| 变换 | 与内嵌智能对象相同，从源重画 |
| 改像素 | Worker 拒绝（`rasterize the smart object first`），页面询问是否栅格化（page §23.5） |
| 栅格化 | 普通像素图层；它的 `SoLE` 不报降级，它在 `lnk2` / `lnkE` 里的条目不再写出 |
| 没改动就存储 | 写回打开时的 `SoLE` / `SoLd` / `PlLd`，链接与 UUID 不变 |
| 改动后存储 | 写成内嵌缓存像素的智能对象，报告链接没有写出 |
| Replace Contents | 内嵌新内容，新 id；旧链接条目不再写出 |
| 恢复 | 日志里没有文件字节的 `smart.file` 恢复成链接文件 |
| 画布外有像素 | 仍是像素图层（缓存像素只覆盖画布内） |

**链接条目的清理。** `KeptWriter::attach` 把每个已不再是原智能对象的图层（删除、栅格化、替换）的 `SoLd` / `SoLE` id 记进 `retired_ids`。`kept_documents` 写文档级的 `lnk2` / `lnkE` 时去掉这些 id 的条目，条目全部退役时整块不写；解析不出条目的块照旧整块写。

**验证。** 原生测试五个：撤销与恢复后保留的块逐字节写回、编辑后像素相同的图层不复用（`test_psd_kept.cpp`）；链接智能对象拒绝改像素、栅格化撤销与恢复后完整写回、Replace Contents 换成相同像素后链接到新内容、移动后存成内嵌并报告（`test_psd_smart.cpp`）。`tools/psd-check.py identity <placedLayer.psd>` 对 `linked-png` 做 12 步，每步存成 PSD 并用 psd-tools 读回，比较类型、文件名、UUID、变换、`SoLE` 摘要和图层像素。

### 6.101 日志的持久性与杀死点（`journal.cpp`、`kernel_history.cpp`、`edit.cpp`、`service.cpp`、`recovery.cpp`，里程碑 443）

2026-12-06 的外部审查报告和 [media-kernel.md](media-kernel.md) §4.4.1 列出了日志写入的四个问题（F1、F2、F3、F6）。它们不会让一次编辑在进程崩溃后生效两次，但会让回复与日志的说法不一致，或者让系统崩溃后的状态退回。里程碑 443 修了这四处（MK14），又加了测试构建专用的杀死点（MK13），把 §4.4.4 崩溃窗口表里能测的行变成了测试。

| 编号 | 根因 | 修正 | 测试 |
|---|---|---|---|
| F1 | WAL 的 `fsync` 失败时，`append` 抛 `INTERNAL_ERROR`，写出的那一行留在文件里。内存没有发布，恢复却会重放它，下一次提交还会写出相同的版本号 | 记下追加前的长度。失败时 `ftruncate` 回去再 `fsync`，抛 `JournalFailure`，`settled` 为真。截回也失败时把文档记进 `broken_`，`settled` 为假 | `journal_fsync_failure_rolls_the_record_back_and_is_not_cached` |
| F1 的后果 | 截回失败时，盘上有没有这一步已经说不清 | 该文档此后的提交、撤销、重做和检查点都以 `PERMISSION_DENIED` 拒绝，读取照常。回复的 `details` 写 `{reason: "journal", outcome: "unknown"}`，截回成功时写 `"not_committed"`。两种都不进幂等缓存 | `journal_rollback_failure_leaves_the_document_read_only_with_an_unknown_outcome` |
| F2 | 发布之后组装回复（完整快照、`affected`）或封装回复时抛异常，改动已经生效，回复却是错误码；JSON 异常还会作为不可重试的失败进缓存 | 回执字段在写日志之前算好（`committed_receipt`，放进 `CommitJob` 与 `StepReceipt`）。`edit.cpp` 的 `committed()` 是 `noexcept`，组装失败时退回 `{transaction_id, revision, journal_id, committed: true, partial: true}`。`Service::seal_committed` 在封装失败时同样退回这份回执。`keep()` 是 `noexcept`，记缓存失败也不影响回复 | `a_committed_change_never_answers_with_an_error` |
| F3 | 新建、删除、改名日志文件后不同步目录，截断后不 `fsync`，系统崩溃后新文档可能消失，恢复的改名可能退回 | `open_file` 新建文件后同步目录，同步失败就删掉这个文件并报错。`remove` 与 `rename` 之后同步目录。`truncate` 截断后 `fsync` | `journal_syncs_the_directory_after_create_unlink_and_rename` |
| F6 | 压缩在临时文件写完、改名之前崩溃，`.wal.tmp` 与 `.pack.tmp` 留在数据目录里 | `Kernel` 构造时 `Persistence::sweep_temporaries` 删除它们并同步目录，删了几个写进 stderr | `journal_removes_checkpoint_temporaries_left_by_a_crash`，杀死点 `checkpoint.temp` |

只含回执的回复没有 `snapshot` 与 `affected`。页面的提交队列遇到它时读一次 `document.snapshot`，然后像画布尺寸变了那样整份重读（page §1.1）。

**杀死点。** `include/editor/base/fault.hpp` 的 `EDITOR_FAULT(point)` 只在定义了 `EDITOR_FAULT_POINTS` 时调用 `editor::fault::hit`，否则展开成常量 `Action::None`。CMake 把带杀死点的四个编译单元（`journal.cpp`、`kernel_history.cpp`、`edit.cpp`、`service.cpp`）另编一份对象库 `editor_fault_points`，只链进 `editor_tests`；静态库里的同名成员因此不会被链进来。`editor-worker` 与 `editor-bench` 里既没有 `fault::hit` 符号，也没有杀死点的名字（`nm`、`strings` 查过）。测试端的 `tests/support/fault_points.cpp` 实现 `hit`：记每个点的到达次数，第 n 次到达时按模式 `_exit(86)`、返回 `Fail` 或抛 `bad_alloc`，可以同时布置几个点。

| 部分 | 做法 |
|---|---|
| 杀死 | `fork` 出子进程，在一个临时数据目录上建 Journal、Kernel 与 Service，做出版本 2 的文档后布置杀死点，再提交或撤销 |
| 撕裂写入 | `pack.mid_write`、`wal.mid_write` 在一半字节之后到达 |
| 未到达 | 子进程退出码不是 86 时报“杀死点没有走到”，算失败 |
| 重启 | 父进程在同一目录上建新的一套，先查没有临时文件，再 `document.recover` |
| 断言 | 恢复出的版本是 2 或 3（按表）；带这个请求的 WAL 记录条数符合表；各图层与合成图的 SHA-256 等于不杀进程的参照运行；版本 2 时重试一次后等于参照，版本 3 时重试得到 `REVISION_CONFLICT` |

| 杀死点 | 操作 | 版本增加 | 带请求的记录 |
|---|---|---|---|
| `commit.applied` | 提交 | 0 | 0 |
| `pack.mid_write` | 提交、新建 | 0 | 0 |
| `pack.synced` | 提交、新建 | 0 | 0 |
| `wal.mid_write` | 提交、撤销、新建 | 0 | 0 |
| `wal.written` | 提交、撤销 | 1 | 1 |
| `wal.synced` | 提交、撤销 | 1 | 1 |
| `commit.published` | 提交、撤销 | 1 | 1 |
| `reply.before` | 提交、撤销 | 1 | 1 |
| `reply.after` | 提交 | 1 | 1 |
| `checkpoint.temp` | 压缩 | 1 | 1 |
| `checkpoint.renamed` | 压缩 | 1 | 0（检查点里没有请求键，要等 MK2） |
| `wal.written`、`wal.synced` | 新建 | 多一个日志 | 不适用 |

里程碑 446 给后台压缩加了 19 行，见 §6.103。

撤销那几行不重试，因为恢复本来就不带撤销历史（§6.28）。重试拿到的是版本冲突而不是回放的回执，这要等 MK2 把请求键写进记录。`recover.renamed` 与 `discard.recorded` 两个点要等 MK3 的恢复记录，断电模拟要等 MK12 的分帧，这几行在 media-kernel §4.4.9 标为待做。

**F5：每次提交用 `F_FULLFSYNC` 的代价**（`editor-bench --commit-latency --iterations 8`）。文档 4096²，画笔提交是 400 个印点的 100 px 笔画，粘贴是 4096 × 4096 的 RGBA（64 MiB，PNG 17.6 MiB），用 `image.place`。每次提交之后撤销（撤销不计时），两种模式按轮交替，每轮 25 笔画、3 次粘贴。计时从 `Service::handle` 收到请求到回复，粘贴里含 PNG 解码。表里是变基到 M441 之后的一次（负载每核约 1.3，别的里程碑在同时编译）；完整输出和变基前的一次在 `docs/measurements/2026-12-06_m443-commit-latency.txt`。

| 盘 | 提交 | 模式 | 样本 | P50 | P95 | P99 |
|---|---|---|---|---|---|---|
| 内置 SSD | 画笔，不含压缩 | `fsync` | 184 | 4.7 ms | 9.1 ms | 12.0 ms |
| 内置 SSD | 画笔，不含压缩 | `F_FULLFSYNC` | 184 | 26.1 ms | 32.2 ms | 38.9 ms |
| 内置 SSD | 画笔，全部 | `fsync` | 200 | 4.7 ms | 29.0 ms | 180.3 ms |
| 内置 SSD | 画笔，全部 | `F_FULLFSYNC` | 200 | 26.9 ms | 53.0 ms | 66.6 ms |
| 内置 SSD | 64 MiB 粘贴 | `fsync` | 24 | 106.2 ms | 120.8 ms | 173.1 ms |
| 内置 SSD | 64 MiB 粘贴 | `F_FULLFSYNC` | 24 | 104.9 ms | 277.8 ms | 281.9 ms |
| 外接盘上的稀疏镜像 | 画笔，不含压缩 | `fsync` | 184 | 13.9 ms | 33.2 ms | 46.6 ms |
| 外接盘上的稀疏镜像 | 画笔，不含压缩 | `F_FULLFSYNC` | 184 | 69.6 ms | 110.7 ms | 247.9 ms |
| 外接盘上的稀疏镜像 | 64 MiB 粘贴 | `fsync` | 24 | 107.1 ms | 263.1 ms | 273.9 ms |
| 外接盘上的稀疏镜像 | 64 MiB 粘贴 | `F_FULLFSYNC` | 24 | 168.8 ms | 411.0 ms | 469.8 ms |

变基前的一次与它一致：内置 SSD 上画笔（不含压缩）的中位数 5.1 → 30.9 ms，64 MiB 粘贴 100.3 → 116.3 ms、P95 114.9 → 320.4 ms。“不含压缩”去掉了提交之后瓦片包变小的样本，也就是这次提交同步做了检查点压缩的样本。两种模式各有 16 次（画笔提交的 8 %），都发生在画笔提交上，粘贴提交一次也没有；最长一次在内置 SSD 上 223 ms，在稀疏镜像上 318 ms（`F_FULLFSYNC` 下 659 ms）。它们决定了“全部”几行的 P95 与 P99。基准每轮都粘贴再撤销，包里的死瓦片比平常长得快，所以这个比例比日常使用高。这与 M441 看到的 0.4–1.1 s 单次提交是同一件事，下一个里程碑处理。

**建议。** 每次提交继续用 `fsync`。在内置 SSD 上，`F_FULLFSYNC` 让画笔提交的中位数从 5 ms 变成 26–31 ms，已经超过一帧，连续画画时用户能感觉到；它只多防断电和内核崩溃，而那时最多丢掉最后几步，恢复仍是一个完整的旧版本（media-kernel §4.4.4）。如果以后要缩小这个窗口，更便宜的做法是在空闲时、存储前和关闭文档前各做一次 `F_FULLFSYNC`，不放在每次提交的路径上。这个结论只在 Apple M4 的内置 SSD 和一个外接盘上的稀疏镜像上量过，没有在别的机器上量。

### 6.102 进程级可变状态与它的检查（`readers_proof.cpp`、`tools/check-native-state.ts`，里程碑 445）

ARCH ADR-012 要求可变状态属于一个具名的上下文（[media-kernel.md](media-kernel.md) §9）。Worker 里对应的是：每个进程一个 `Kernel`（Application），每个打开的文档一个 `Document`，命名空间作用域和函数内 `static` 只放不可变数据。里程碑 445 修了唯一一处违反它、又能被观察到的状态，即校样的色域缓存（审计 N3，见上文软校样一节），然后让 `bun run check` 的第 5 步检查这条规则。

`tools/check-native-state.ts` 扫描 `native/src` 与 `native/include` 的每个源文件和头文件。它先把注释、字符串和预处理行换成空白，再按花括号区分命名空间、类、函数体和初始化列表，报告三种可变状态：命名空间作用域的非 `const` 变量，函数内的非 `const` `static`，以及 `thread_local`。类里的 `static inline` 非 `const` 成员也算；普通静态数据成员在类外定义时按命名空间变量算。

| 类别 | 条目 | 变量 |
|---|---|---|
| 进程分配器 | `memory.cpp` 的 `cache`，`scratch.cpp` 的 `registry_mutex` 与 `registry_head` | 3 |
| 共享不可变瓦片 | `mask.cpp` 的 `mutex` 与 `tiles` | 2 |
| 线程路由 | `thread_pool.cpp` 的四个 `tl_*`，`psd_smart.cpp` 的 `nesting` | 5 |
| 每线程暂存 | `transform.cpp` 的 `tx`、`ty`，`mask_transform.cpp` 的 `tx_taps`、`ty_taps`，`effects.cpp` 的两个 `s` | 6 |

这 16 个变量列在 `NATIVE_STATE` 里，每项写类别和个数；另有 41 个 `thread_local ScratchBuffer` 按类别整体放行。表只减不增：新出现的变量、改了名的变量和对不上任何变量的条目都让检查失败。扫描器每次运行先跑 8 组内置样例，其中有带默认实参 `= {}` 的函数声明、传给 `parallel_for` 的 lambda 里的 `thread_local`、模板实参里带 `const` 的 `ScratchBuffer`，结果变了就报扫描器坏了。

两处有意的宽松：声明里出现 `const`（模板实参里的除外）就算不可变，所以指针可变、内容不变的 `const char *names[]` 不报；`extern` 声明不报，因为它的定义在别处会被报。反例：把 `readers_proof.cpp` 换回修之前的版本，检查报 `cache_mutex` 与 `cache` 两项；在 `scratch.cpp` 加一个 `int` 全局变量、把 `memory.cpp` 的 `cache` 改名，检查报三项（新变量、改名后的变量、失效的条目）。

### 6.103 后台压缩、增量压缩与空闲时的 `F_FULLFSYNC`（`journal.cpp`、`persistence.cpp`、`recovery.cpp`，里程碑 446）

M443 的基准里，200 次画笔提交有 16 次同步做了检查点压缩，决定了全部样本的 P99（§6.101），M441 也看到过 0.4–1.1 s 的单次提交。原因是 `checkpoint_quietly` 在提交发布之后、回复之前调用压缩：把全部活瓦片写进新包，两个临时文件各做一次 `F_FULLFSYNC`，再改名并同步目录。火焰图（`sample` 加 `tools/sample-folded.ts` 与 inferno，`editor-bench --loop checkpoint`，64 MiB 活瓦片）里，文件的 `F_FULLFSYNC` 占 82.6 %，`write` 11.2 %，目录的 `F_FULLFSYNC` 3.6 %，改名 1.0 %，JSON 与哈希不到 0.5 %。所以要缩短的不是计算，而是提交等待的那段 I/O。里程碑 446 把这段 I/O 移出提交的路径，并且只重写死瓦片多的包。

**做法。** 主线程只做轮换，后台线程做安装，安装的顺序与 M443 的压缩相同。

| 步 | 线程 | 动作 |
|---|---|---|
| 轮换 | 主线程 | 建新段 `<stem>.seg` 并同步目录，往当前 WAL 追加链接记录并 `fsync`，之后的提交写进新段 |
| 快照 | 主线程 | 复制 `DocState`（瓦片写时复制，只多一层引用），算出检查点记录、要复制的瓦片和要删除的段 |
| 写临时文件 | 后台线程 | 需要时写瓦片包的 `.tmp`，再写只有检查点一行的 `<document_id>.wal.tmp`，两个文件各 `F_FULLFSYNC` |
| 改名 | 后台线程 | 先改名 WAL 并以 `F_FULLFSYNC` 同步目录，再改名包并同步目录，任何一步失败都报错，不删除旧文件 |
| 删除 | 后台线程 | 删除旧的段 WAL 和不再保留的段包，再同步一次目录 |
| 收尾 | 主线程 | 下一次提交发现安装已完成时，更新“摘要在哪个包里”的表和保留的包列表 |

轮换在内置 SSD 上的中位数 1.0 ms，P95 1.8 ms，最长 4.4 ms（`--loop checkpoint`，366 次）。运行中的压缩持有的额外堆内存中位数 117 KiB，因为快照与文档共享瓦片。安装在后台运行时，主线程不会开始第二次压缩；显式的 `checkpoint`（如 `history.purge`）先等它完成，再同步做一次。关闭文档先等安装完成，再删除整条链。

**增量。** 每个包按活字节占比决定去留：至少一半是活瓦片的包保留，其余的包里的活瓦片复制出来，然后删除这些包。基础包不保留时，复制的瓦片写成新的基础包，这就是原来的整份压缩；基础包保留时，复制的瓦片写进 `<stem>-live.segpack`，基础包一个字节也不重写。检查点记录的 `packs` 列出保留的包和被删除的包，所以在 WAL 改名之后、删除之前崩溃，恢复仍能在被删除的包里找到瓦片。最后一轮基准在内置 SSD 上的 35 次压缩里，9 次重写了基础包；M443 的做法每次都重写。

**崩溃窗口。** 杀死点表（`test_kill_points.cpp`）从 21 行增加到 40 行。“一次压缩”从版本 2 开始；“第二次整份压缩”与“第二次增量压缩”先做一次整份压缩，后者再用三次整层填充让段包只剩四分之一的活字节，而基础包还有一半以上，这样第二次压缩一定写出 `-live` 包。测试检查这个包在增量的行里存在、在整份的行里不存在。“压缩中途的提交”用新的 `FaultMode::Hold` 让后台线程停在杀死点，主线程再提交一次，然后子进程退出。

| 杀死点 | 位置 | 操作 | 版本增加 | 带请求的记录 |
|---|---|---|---|---|
| `checkpoint.rotated` | 链接记录 `fsync` 之后，后台线程开始之前 | 一次压缩、第二次整份压缩、第二次增量压缩 | 1 | 1 |
| `checkpoint.temp` | 临时文件写完，改名之前 | 第二次整份压缩、第二次增量压缩 | 1 | 1 |
| `checkpoint.renamed` | WAL 改名之后，包改名之前 | 第二次整份压缩、第二次增量压缩 | 1 | 0 |
| `checkpoint.installed` | 两次改名之后，删除之前 | 一次压缩、第二次整份压缩、第二次增量压缩 | 1 | 0 |
| `checkpoint.retiring` | 删了一个旧段 WAL，还有包没删 | 第二次整份压缩、第二次增量压缩 | 1 | 0 |
| `checkpoint.retired` | 删除与目录同步之后 | 一次压缩、第二次整份压缩、第二次增量压缩 | 1 | 0 |
| `checkpoint.temp`、`checkpoint.renamed`、`checkpoint.installed`、`checkpoint.retired` | 后台线程停在该点，主线程提交 | 压缩中途的提交 | 1 | 1 |

40 行都通过。两次变异确认测试能抓到错误：检查点的 `packs` 不列出被删除的包时，增量压缩的 `checkpoint.renamed` 行恢复失败；增量压缩不复制瓦片时，同一组行既找不到 `-live` 包，恢复也失败。另有两个新测试：增量压缩保留基础包的 inode，撤销后不需要复制时什么也不写（`recovery_partial_compaction_keeps_the_base_pack`）；启动时删除没有任何日志引用的段文件（`journal_removes_segments_that_no_journal_refers_to`）。

**空闲时的 `F_FULLFSYNC`（M443 的 F5）。** 每个文档有一个 `DeviceFlush`：每次提交、撤销、重做之后记一次请求，后台线程等到 1 s 内没有新请求，再对当前 WAL 做一次 `F_FULLFSYNC`。`DeviceFlush` 析构时（文档对象随 Kernel 销毁）不等这 1 s，立即做完；关闭文档时不做，因为日志随即删除。先试过每次提交之后都在后台做一次，内置 SSD 上普通画笔提交的中位数从 4.5 ms 变成 10.6 ms，外接盘上从 21 ms 变成 39 ms，因为提交的 `fsync` 要等正在进行的设备刷新，所以没有采用。空闲版本在连续提交的基准里每个文档只刷新一次：内置 SSD 上每次 3–34 ms，外接盘上 41–399 ms，提交延迟没有可见的变化。测试 `journal_flushes_the_device_once_the_document_is_idle` 检查 5 次连续提交之后，刷新次数少于请求次数，并且最后一次请求也刷到了。

**测量**（`editor-bench --commit-latency --iterations 6`，4096² 文档有一个照片层和一个画笔层；每轮 25 次画笔、10 次 3000 × 2000 填充、4 次整个照片层的色相 / 饱和度、8 位时 3 次 4096² 粘贴，每次提交之后不计时地撤销）。“之前”是同一份基准代码配 M443 的持久化，两个二进制在同一时段交替运行，负载每核约 0.7–1.3。下表是第三轮，第一、二轮与更早的一次 `--iterations 8` 在 `docs/measurements/2026-12-06_m446-journal-compaction.txt`。

| 盘 | 提交 | 样本 | 之前 P50 | 之前 P95 | 之前 P99 | 之前最大 | 之后 P50 | 之后 P95 | 之后 P99 | 之后最大 |
|---|---|---|---|---|---|---|---|---|---|---|
| 内置 SSD | 8 位画笔 | 150 | 5.2 ms | 9.3 ms | 76.0 ms | 88.1 ms | 5.1 ms | 19.4 ms | 52.0 ms | 54.9 ms |
| 内置 SSD | 8 位填充 | 60 | 2.1 ms | 3.6 ms | 4.1 ms | 9.0 ms | 2.0 ms | 2.4 ms | 2.7 ms | 3.0 ms |
| 内置 SSD | 8 位整层调整 | 24 | 116.3 ms | 251.0 ms | 267.2 ms | 267.2 ms | 60.6 ms | 113.6 ms | 123.3 ms | 123.3 ms |
| 内置 SSD | 8 位粘贴 | 18 | 97.4 ms | 137.4 ms | 157.4 ms | 157.4 ms | 93.9 ms | 119.0 ms | 130.5 ms | 130.5 ms |
| 内置 SSD | 16 位画笔 | 150 | 4.9 ms | 8.9 ms | 513.2 ms | 571.5 ms | 5.1 ms | 43.2 ms | 363.5 ms | 442.7 ms |
| 内置 SSD | 16 位填充 | 60 | 4.2 ms | 5.5 ms | 6.7 ms | 6.9 ms | 3.7 ms | 4.9 ms | 5.8 ms | 5.8 ms |
| 内置 SSD | 16 位整层调整 | 24 | 225.0 ms | 400.3 ms | 475.0 ms | 475.0 ms | 80.1 ms | 313.7 ms | 449.2 ms | 449.2 ms |
| 外接盘 | 8 位画笔 | 150 | 24.7 ms | 76.5 ms | 716.8 ms | 731.6 ms | 22.4 ms | 160.6 ms | 269.7 ms | 308.8 ms |
| 外接盘 | 8 位填充 | 60 | 8.9 ms | 35.0 ms | 56.0 ms | 57.6 ms | 8.1 ms | 30.0 ms | 32.4 ms | 39.9 ms |
| 外接盘 | 8 位整层调整 | 24 | 555.0 ms | 875.4 ms | 908.1 ms | 908.1 ms | 380.2 ms | 468.0 ms | 509.8 ms | 509.8 ms |
| 外接盘 | 8 位粘贴 | 18 | 253.9 ms | 444.5 ms | 458.8 ms | 458.8 ms | 205.4 ms | 281.2 ms | 350.3 ms | 350.3 ms |
| 外接盘 | 16 位画笔 | 150 | 23.0 ms | 64.7 ms | 555.6 ms | 646.2 ms | 23.9 ms | 107.4 ms | 179.1 ms | 179.8 ms |
| 外接盘 | 16 位填充 | 60 | 9.9 ms | 29.0 ms | 30.0 ms | 30.5 ms | 12.9 ms | 27.4 ms | 31.1 ms | 34.3 ms |
| 外接盘 | 16 位整层调整 | 24 | 1114.6 ms | 1300.3 ms | 1315.3 ms | 1315.3 ms | 441.0 ms | 843.5 ms | 1088.6 ms | 1088.6 ms |

外接盘是外接 USB 盘上的 APFS 稀疏镜像。下表把同一轮的样本按与压缩的关系分开。“之前”一列是这次提交里做了压缩的样本；“开始”是这次提交触发了压缩，“重叠”是提交开始时后台的压缩还在运行。

| 盘 | 提交 | 之前做压缩的 | 之前中位数 | 之前最大 | 之后开始的 | 之后中位数 | 之后最大 | 之后重叠的 | 重叠中位数 | 重叠最大 |
|---|---|---|---|---|---|---|---|---|---|---|
| 内置 SSD | 8 位画笔 | 5 | 72.8 ms | 88.1 ms | 5 | 6.2 ms | 6.7 ms | 18 | 12.8 ms | 54.9 ms |
| 内置 SSD | 8 位整层调整 | 12 | 128.7 ms | 267.2 ms | 12 | 46.1 ms | 61.5 ms | 12 | 101.9 ms | 123.3 ms |
| 内置 SSD | 16 位画笔 | 5 | 500.5 ms | 571.5 ms | 6 | 6.3 ms | 9.5 ms | 28 | 15.1 ms | 442.7 ms |
| 内置 SSD | 16 位整层调整 | 12 | 366.1 ms | 475.0 ms | 12 | 79.0 ms | 99.3 ms | 7 | 227.1 ms | 449.2 ms |
| 外接盘 | 8 位画笔 | 5 | 587.4 ms | 731.6 ms | 5 | 37.9 ms | 47.5 ms | 34 | 52.7 ms | 308.8 ms |
| 外接盘 | 8 位整层调整 | 12 | 723.3 ms | 908.1 ms | 12 | 178.2 ms | 274.1 ms | 18 | 394.9 ms | 509.8 ms |
| 外接盘 | 16 位画笔 | 5 | 526.7 ms | 646.2 ms | 5 | 35.5 ms | 44.5 ms | 39 | 50.0 ms | 179.8 ms |
| 外接盘 | 16 位整层调整 | 12 | 1204.8 ms | 1315.3 ms | 12 | 323.8 ms | 441.0 ms | 17 | 692.5 ms | 1088.6 ms |

触发压缩的提交不再等压缩：内置 SSD 上 16 位画笔从中位数 500 ms 变成 6 ms，外接盘上 8 位画笔从 587 ms 变成 38 ms。剩下的长尾都在“重叠”一列里。用 `sample` 看重叠时的主线程（60 s，177,640 个样本）：主线程在 `Journal::store` 往段包 `write` 的样本有 6,031 个，同一时段安装线程在 `fcntl(F_FULLFSYNC)` 的样本有 5,367 个，所以这段等待是同一块盘上的 I/O 争用，不是锁，也不是计算。基准每轮都做 4 次整层调整再撤销，每次留下 64 或 128 MiB 的死瓦片，压缩比日常编辑频繁得多，重叠的提交也就多。外接盘上画笔的 P95 因此变差（76.5 → 160.6 ms），P99 与最大值都变好；内置 SSD 上 16 位画笔的 P99 从 513 ms 变成 363 ms。

**比较过、没有采用的做法。**

| 做法 | 结果 | 结论 |
|---|---|---|
| 安装线程用 `IOPOL_THROTTLE` | 内置 SSD 上 16 位画笔的 P99 两轮是 64.9 与 239.5 ms（正常优先级 349.3 与 494.5 ms），但重叠的提交从 24–28 个变成 84–91 个，每次压缩持续得更久；外接盘没有改善 | 不采用：收益只在一块盘上且不稳定，降级的 I/O 在持续的前台写入下可能一直得不到机会 |
| 安装线程用 `IOPOL_UTILITY` | 早期一轮里 16 位画笔最长 220 ms，比正常优先级的 148 ms 差 | 不采用 |
| 每写 8 MiB 做一次 `fsync`，最后再 `F_FULLFSYNC` | 内置 SSD 上 16 位画笔 P99 两轮 662 与 673 ms，正常写法 390 与 349 ms | 不采用：争用发生在设备刷新上，分块不缩短它 |
| 每次提交之后在后台 `F_FULLFSYNC` | 内置 SSD 上普通画笔中位数 4.5 → 10.6 ms | 不采用，改为空闲 1 s 后一次 |
| 只按大小或比例触发、不看空闲 | 现在的做法 | 保留 M443 的触发条件；空闲触发要估计用户的停顿，留作以后 |

后台安装本身（`--loop checkpoint`，每次一笔再压缩一次，366 次）中位数 28.4 ms，P95 111.7 ms，最长 159.2 ms；改之前同步压缩的中位数是 205.6 ms。它的火焰图（18 s，13,048 个样本）里两个临时文件的 `F_FULLFSYNC` 占 83.9 %，目录的 `F_FULLFSYNC` 8.5 %，`write` 4.1 %，删除 1.3 %，改名 1.2 %，打开 0.7 %。`iostat -d -w 1 disk0` 在这个循环里是每秒 250–300 MB、1,400–1,800 次传输，空闲时不到 1.2 MB。没有 sudo，所以没有用 `fs_usage`；`getrusage` 的块写计数在 APFS 上一直是 0，不能用。火焰图与样本在 `/Volumes/dopame/offload/m446/flame/`，不进仓库。

### 6.104 PSD 语料的逐文件交付检查（`tools/psd-delivery.py`，里程碑 447）

外部审查（2026-12-06，T04）指出，原来的语料检查只看两个总数，一个文件的进步可以抵消另一个文件的退步，也分不清“没测到”和“测了没过”。`tools/psd-delivery.py` 对 `tools/psd-corpus.sha256` 钉住的 309 个文件逐个记录下表的检查，再与 `native/tests/fixtures/psd-delivery-expected.json` 里按输入 SHA-256 登记的期望结果逐项比较。比较不设任何总数门槛。

| 检查 | 测什么 | 通过条件 |
|---|---|---|
| `open` | `document.open` | 打开成功；拒绝时记下 Worker 的拒绝原因 |
| `preview.open` | 打开后的 `composite.read` 与输入的合并图 | 白底上逐通道最大差 ≤ 3，合并图有透明度时 alpha 也 ≤ 3 |
| `save.saved` | 原样按输入后缀（PSD 或 PSB）另存，psd-tools 读回 | 能读，版本、模式、位深和尺寸与输入相同 |
| `preview.saved` | 另存文件的合并图与输入的合并图 | 同 `preview.open` |
| `tree` | 另存文件的有序图层类型树（psd-tools 的 `kind`、父子关系和顺序） | 与输入相同 |
| `editable` | 另存文件里文字、形状、智能对象、调整层和填充层的个数 | 每种都与输入相同 |
| `save.renamed` | 把第一个像素层改名后另存，psd-tools 读回 | 能读，表头相同，并能找到新名字 |
| `preview.renamed` | 改名另存文件的合并图 | 同 `preview.open` |
| `rerender.text` | 重新打开，对每个文字层以原参数调用 `text.update`，再合成 | 与输入的合并图差 ≤ 3 |
| `rerender.fill` | 重新打开，对每个填充层以原参数调用 `fill_layer.update`，再合成 | 与输入的合并图差 ≤ 3 |
| `rerender.smart_filter` | 重新打开，对每个启用的智能滤镜以原参数调用 `layer.smart.filter.set`，再合成 | 与输入的合并图差 ≤ 3 |

每项结果是 `pass`、`fail` 或 `missing: <原因>`。缺测原因分开记：输入没有合并图、psd-tools 读不了输入、导入被拒、导出失败、输出没有合并图、尺寸不同。三项重算只对含有这类图层的文件记录。“打开时的预览”和“改了源对象之后的重算”分成两项，所以文字沿用文件里的像素时 `preview.open` 可以通过，而 `rerender.text` 仍然暴露排版的差别。每个文件还登记降级数，即导入报告和原样另存的导出报告里 `lost`、`degraded` 的条数。

期望文件里每个 `fail` 都带一条已知失败记录，写明原因、负责的审查任务和登记时的最大差（预览和重算项）：T05 形状与图层分类，T06 剪贴与合成，T07 文字和填充的重算，T08 位深与颜色，T14 CMYK，T22 长尾模式；没有对应任务的记作 `triage`。T02（16 位写入范围）和 T03（对象身份）在里程碑 441 和 442 已经关闭，语料里没有属于它们的失败。比较规则如下。

| 期望 | 本次 | 结论 |
|---|---|---|
| `pass` | `pass` | 已验证 |
| `pass` | `fail` 或 `missing` | 退步，门禁失败 |
| `fail` | `fail`，最大差不超过登记值 | 已知失败，按任务计数 |
| `fail` | `fail`，最大差超过登记值 | 退步，门禁失败 |
| `fail` | `pass` | 门禁失败，要求用 `--record` 改成必过 |
| `missing: X` | 同一原因 | 按原因计数 |
| `missing: X` | 其他结果 | 门禁失败，要求重新登记 |
| 没有登记 | 任何结果 | 门禁失败 |
| 降级数 | 与登记不同 | 门禁失败，多了是退步，少了要重新登记 |

登记最大差是因为只比较“过”与“不过”会放过已知失败的恶化：本里程碑第一版的填充层改动让 40 多个已知失败的文件最大差从 14 变成 45，状态却都没变。一个已知失败修好以后，门禁先失败，直到期望文件更新，所以每次进步都留在提交记录里。`--record` 把本次结果写成期望，新出现的失败由工具按输入里的图层种类给出原因和任务，提交前要人工核对。读取器版本（psd-tools 1.11.0、Pillow 11.3.0、NumPy 2.0.2、Python 3.9）也写在期望文件里，版本不同时工具直接失败，因为不同版本读出的合并图并不总是相同。

**运行。** 整个语料跑一次约 30 s（Apple M4，Release Worker），所以 `bun run check` 直接跑全部检查，没有另设快速子集或单独的发布命令。门禁的汇总列出文件数、各项结果数、按任务的已知失败数和按原因的缺测数。

**基线（ebe54557）。** 309 个文件共 2315 项检查，通过 1421，失败 816，缺测 78。打开 269 个，拒绝 40 个（32 位 17、CMYK 15、Lab 5、多通道 1、双色调 1、图层矩形无效 1）。`preview.open` 通过 94 个、失败 153 个，`preview.saved` 通过 95 个。已知失败按任务是 T05 415、T06 215、T07 110、T14 15、T22 29、`triage` 32；缺测按原因是没有合并图 57、重算项没有参考预览 12、读取器失败 9。

**与审查数据对照。** 审查的逐文件数据（`datasets/format.jsonl`，419a77f3，Linux，psd-tools 1.27）按输入哈希与本机结果对照。两边都测到另存预览的 247 个文件里，过线与否一致 245 个，最大差完全相同 234 个；类型树一致 266 个，不同 2 个。过线不一致的两个是灰度调整层文件（`invert_grayscale.psd`、`brightnesscontrast_legacy_grayscale.psd`），审查时最大差 23，现在是 0 和 1；另有两个文件因为读取器版本不同只有一边测到。

**里程碑 447 的合成修正之后（§6.105）。** 通过 1460，失败 777，缺测 78，没有退步。已知失败按任务是 T05 415、T06 177、T07 109、T14 15、T22 29、`triage` 32。

**Dissolve（里程碑 450）。** Dissolve 按每像素的随机数决定显示与否，Prism 的随机序列不是 Photoshop 的，逐像素比较永远不会过线，也说明不了对错。含可见 Dissolve 图层的文件另记两项，三份文件（`dissolve.psd`、`gray-blend-modes.psd`、`rgb-blend-modes.psd`）都通过；`dissolve.psd` 的预览与重算项改为以这两项为准的已知失败。

| 检查 | 测什么 | 通过条件 |
|---|---|---|
| `dissolve.repeat` | 同一文件打开两次的合成 | 逐字节相同，即种子固定、结果可重现 |
| `dissolve.density` | 白底上 8 × 8 块的均值与合并图比较，按两边块内方差算 z 值；整张图的均值同样比较 | 块的最大 z ≤ 4，整图 z ≤ 3.5 |

`dissolve.psd` 实测块 z 2.28、整图 z 2.02。阈值用对照实验定：把 Prism 的结果再随机去掉 20 % 的可见像素，整图 z 变成 4.45–8.76，门禁失败。

### 6.105 以调整图层为基底的剪贴组、文件里的填充像素与组的填充不透明度（`layer_tree.cpp`、`composite.cpp`、`psd_document.cpp`，里程碑 447）

审查的 T06 指出 `adjustment_clipping.psd` 另存后的合并图与输入差 95。逐级关掉图层、与 psd-tools 的逐层结果对照后，找到两个独立的原因，各自单独修正后的最大差如下。

| 状态 | `preview.saved` 最大差 |
|---|---|
| 修正前（ebe54557） | 95 |
| 只修剪贴组 | 53 |
| 剪贴组与填充像素都修 | 0 |

**第一个原因：调整图层做剪贴基底时剪贴组是隔离的。** `layer_program` 的 `begin_clip` 总是开一个隔离组（`layer_tree.cpp` 原第 223 行 `b.isolated = true`）。基底是普通图层时这没问题；基底是调整图层时，隔离组从透明开始，调整图层没有可以调整的像素，于是整个剪贴组没有效果。Photoshop 的做法是调整图层作用在背景的副本上，剪贴图层再作用在这个副本上，结果按基底的不透明度 × 蒙版、用基底的模式混回背景，背景的 alpha 不变。现在这种剪贴组以不隔离的组开始，基底在组内按 100 %、不带蒙版调整；组的结束带新的 `keep_alpha` 标志，把组的结果当作不透明的颜色、按 不透明度 × 蒙版 与基底模式混到背景上，alpha 保持背景的。页面的 `displayProgram` 和 WGSL 走同样的程序（`isolated` = 3，见 gpu.md §3）。

**第二个原因：打开 PSD 时填充层按参数重画，丢掉了文件里的像素。** `import_fill` 用 `render_fill_layer` 重画渐变，替换了文件里存的像素。Prism 的渐变插值与 Photoshop 的（"Lnr " 线性光插值、平滑度、中点）不同，`(10, 10)` 处重画的是 (68, 104, 155)，文件里是 (117, 97, 146)。现在先画出填充，再把文件存的那块像素覆盖上去，直到填充被编辑；带矢量蒙版的填充（形状）仍然重画，因为存的像素已经乘过矢量蒙版的覆盖率，再乘一次会让边缘变淡（第一版没有区分，40 多个形状文件的最大差从 14 变成 45，被逐文件检查拦下，见 §6.104）。导入报告的文字改成“显示文件里存的像素，直到它们被编辑”。改填充参数后的差别仍然由 `rerender.fill` 记录（T07）。

**组的填充不透明度。** 语料里的 `transparency/knockout-none-*.psd` 每个像素都差 127：组带填充不透明度 128，Prism 读写图层记录的 `iOpa` 时把组的这个值丢掉了。现在 `import_group` 读入、`export_group` 写出组的 `fill`，组结束的不透明度乘上它（剪贴基底的组只乘 `fill`，不透明度在剪贴组的结束上）。四个文件的 12 项检查转为通过。

**挖空没有实现。** 其余 9 个 `transparency/knockout-*.psd` 带浅挖空或深挖空（`KNOCKOUT_SETTING` 1 / 2），登记为已知失败，原因是“shallow and deep knockout are not composited”。从语料推出的模型是：结果 = (1 − 组内容的覆盖率) × 背景 + 覆盖率 × (组内容按填充不透明度放在 K 上)，深挖空的 K 是 Background 图层或最近的隔离祖先组开始处的状态，浅挖空的 K 是父组的背景。实现它需要在合成程序里保存更早的累积状态（Worker 与 WGSL 都要），GPU 前缀缓存的检查点也要随之移动（gpu.md §7.2）。

**结果。** 逐文件检查里 39 项从失败变成通过，没有退步，也没有已知失败变差。转为通过的文件有 `adjustment_clipping.psd`、`adjustment_backdrop_test.psd`、`colormodes/4x4_8bit_{rgb,rgba,grayscale}.psd`、`noise-gradient-{rgb,grayscale}.psd`、`layers/gradient-fill.psd`、`colorprofiles/north_america_newspaper.psd`（另存预览）和四个 `knockout-none-*.psd`。测试：`adjustment_layer_as_clipping_base`（反相基底 + 剪贴色调分离，蒙版、隐藏剪贴层、基底不透明度 0.5、隐藏基底各验一次，修正前失败），`psd_group_fill_opacity_round_trips_and_scales_the_contents`，组测试里的填充不透明度一步，页面 `layerTree.test.ts` 的两条，以及对拍用例 `clip-to-adjustment`（gpu.md §8.1）。

### 6.106 WAL 记录分帧、持久回执与恢复记录（`wal_frame.cpp`、`crc32c.cpp`、`receipts.cpp`、`recovery.cpp`、`service.cpp`，里程碑 451）

M451 做 media-kernel §4.4 的 MK12、MK2 与 MK3。这一节先写分帧（MK12），回执（MK2）与请求日志、恢复记录（MK3）在 §6.106.1 与 §6.106.2。

**根因（F4）。** WAL 原来每行一条 JSON，只靠换行和 JSON 解析分帧。回放从头逐行读，遇到没有换行的尾巴或解析不了的一行就停下，`document.recover` 再把文件截到停下的位置。这带来两个问题。第一，停在第一条坏记录分不清残尾和中段损坏：第 3 条记录中间坏了一个扇区而后面的记录完好时，恢复会把后面的记录一起截掉，而且不报告。第二，坏了却仍能解析的记录会被接受，例如版本号里的一个数字变了。MK2 把回执改为从记录推出以后，后一种情况会给出错误的回执，所以分帧排在 MK2 之前。

**帧格式。** 每条记录是一行：

```text
R1 <JSON 的字节数> <CRC-32C，8 位小写十六进制> <JSON>\n
```

| 部分 | 规则 | 为什么 |
|---|---|---|
| `R1` | 固定标签，`1` 是帧的版本 | 旧格式的行以 `{` 开头，两种行可以按首字节分开 |
| 字节数 | 十进制，不许前导零，最多 10 位 | 帧的终点不依赖 JSON 解析；长度错了，终点那个字节就不是换行 |
| CRC-32C | 只覆盖 JSON，Castagnoli 多项式，初值与终值异或 `0xFFFFFFFF` | 撕裂与位翻转都能发现，内容寻址仍由瓦片包的 SHA-256 负责 |
| 换行 | 帧的最后一个字节 | 文件仍可按行查看，`grep` 与 `jq` 去掉前缀后照常可用 |

CRC-32C 是自写的（`src/base/crc32c.cpp`，约 100 行），不是第三方代码，所以不涉及 ADR-011 的适配层与许可检查。arm64 上用 ARMv8 的 `crc32cx` 指令，x86-64 在开了 SSE4.2 时用 `crc32q`，其余平台用 8 张查表（slicing-by-8，表在编译期生成，是只读数据）。测试 `crc32c_known_vectors` 核对 RFC 3720 附录 B.4 的四组 32 字节向量与 `123456789` → `e3069283`，`crc32c_hardware_matches_portable_and_streams` 核对指令路径与查表路径在各种对齐和长度上一致、分段累加等于整段。

**回放的判定。** `replay_into` 用 `read_wal_frame` 逐帧读。帧不完整、长度或换行不对、CRC 不符，或者 JSON 解析不了、缺 `revision`，都算坏帧，回放停在它的起点。随后 `wal_frame_follows` 从坏帧起点的下一个字节开始，在每个出现 `R1 ` 的位置完整校验一帧。

| 坏帧之后 | 判定 | `document.recover` |
|---|---|---|
| 直到文件尾再没有完好的帧 | 残尾 | 截到坏帧起点，恢复上一条记录的版本，和以前一样 |
| 还有完好的帧 | 中段损坏 | 不改任何文件，回复 `INTERRUPTED`，`details` 带文件名、坏帧的字节位置和最后一个完好的版本 |
| 中段损坏，调用方带 `truncate_corrupt: true` | 确认截断 | 截到坏帧起点后恢复，后面的段文件成为孤立文件，下次启动清理 |

JSON 字符串里的换行写成 `\n`，所以 `R1 ` 只可能出现在记录开头或 JSON 字符串里；后一种几乎不可能同时通过长度、换行与 CRC 三项检查。中段损坏时，启动清理孤立段文件的那一步保留全部段文件，否则读到损坏处为止的链会把后面的段当成孤立文件删掉。

**旧日志的迁移。** 旧格式不做一次性转换。以 `{` 开头的行按原来的规则读，恢复以后新记录以带帧的形式追加在同一个文件后面，下一次检查点把整份日志写成新格式（检查点记录也经过 `frame_wal_record`）。一个文件里出现过带帧的行之后，再出现旧格式的行就算坏帧，这样一个首字节被改成 `{` 的坏帧不会被当成旧记录。代价是旧格式文件里的中段损坏仍然分不出来，它们会按残尾截断，和 M451 之前相同。旧版本的 Worker 读带帧的日志时第一行就解析失败，报“没有完整记录”，所以降级不受支持。

**测试。** `test_wal_frame.cpp` 检查帧的编码，任意一个字节的三种位翻转与任意位置的截断都被拒绝（包括把版本号里的一个数字改成另一个数字、JSON 仍能解析的情况），旧格式的行能读，以及 `wal_frame_follows` 能越过 JSON 字符串里的假 `R1 ` 找到后面的帧。`test_wal_framing.cpp` 在真实的日志上做恢复：

| 测试 | 做法 | 结果 |
|---|---|---|
| `wal_cut_anywhere_in_the_last_record_recovers_the_one_before`（R13） | 在末条记录内逐字节截断，每次重建一套 Journal、Kernel 与 Service 再恢复 | 每个截断点都恢复上一条记录的版本，WAL 截到末条记录的起点 |
| `wal_damage_in_the_middle_keeps_the_file_and_reports_where`（R14） | 在中间一条记录的标签、长度、CRC、JSON 中部、版本号数字、换行等 8 处各改一个字节 | 每处都回复 `INTERRUPTED`，偏移等于这条记录的起点，WAL 与瓦片包逐字节不变，`journal.list` 带 `damaged`；带 `truncate_corrupt` 后恢复出前一个版本 |
| `wal_simulated_power_loss_torn_sector_and_tail` | 末尾 512 字节扇区清零但文件长度不变（元数据已写、数据没到盘），以及中间一条记录里 512 字节清零 | 前者是残尾，恢复上一个版本；后者是中段损坏，文件不变 |
| `wal_newline_framed_journals_still_open_and_upgrade_at_the_next_checkpoint` | 把日志改写成旧格式，恢复、提交、再恢复，再触发一次检查点 | 旧格式可以恢复，新记录以带帧的形式接在后面，检查点以后整份文件都是新格式 |
| `wal_a_newline_framed_record_after_a_framed_one_ends_the_log` | 带帧的记录之后接一条旧格式的行 | 这一行算坏帧，作为残尾截掉 |

系统崩溃的模拟目前只在文件层面：记录每个文件已 `fsync` 的长度、模拟断电时截到这个长度并撤销未同步的改名，需要测试构建的 Journal 记账，仍待做（media-kernel §4.4.9）。

#### 6.106.1 回执与提交同一条记录（MK2）

**根因。** M451 之前，幂等只靠 Service 内存里最近 256 个完整回复。Worker 重启以后缓存为空，页面用同一个键重试一次已经落盘的提交，得到 `REVISION_CONFLICT`（或者在版本恰好对得上时被再执行一次）；同一个键配另一份载荷时，Service 不比较，直接回放第一次的回复。日志里有足以回答“这个请求最后怎样了”的全部信息，只是没有键。

**做法。** 键、方法和载荷摘要写进改动所在的那条 WAL 记录，回执由记录推出，没有单独的回执文件，也就没有“改动已持久而回执未持久”的窗口。

| 部分 | 做法 |
|---|---|
| 记录字段 | 步骤记录（提交、撤销、重做、丢弃预览）与首条记录（新建、复制、打开 PNG、打开 PSD）加 `request: {idempotency_key, method, payload_sha256}`，与步骤同一行，同一次 `fsync` |
| 提交点 | 不变：瓦片包 `fsync`，再 WAL `fsync`，之后才发布与回复；`Persistence::note` 在 `commit.published` 之前把回执加进索引 |
| 持久方法 | `document.create`、`document.duplicate`、`document.open_png`、`document.open`、`document.recover`、`journal.discard`、`edit.commit`、`edit.undo`、`edit.redo`、`edit.preview.drop`（`kDurable`）；其余带副作用的方法只有内存缓存 |
| 载荷摘要 | SHA-256，依次喂入方法名、`payload` 除 `document_id` 以外的键与值、`transaction` 除 `document_id` 以外的键与值、二进制部分的摘要；`asset_id` 换成资产内容的 SHA-256；二进制按 1 MiB 分块在线程池上并行算 SHA-256，再把块摘要串起来算一次 |
| 冲突 | 同键而摘要或方法不同，或者两次都带 `document_id` 而沿恢复别名解析后不同：`IDEMPOTENCY_CONFLICT`，不执行，不记缓存 |
| 检查点 | 记录带 `receipts`，即这个日志最近 4096 条回执；轮换时从索引取出，所以包括轮换之前旧链上的全部键 |
| 索引 | `ReceiptIndex`（`receipts.cpp`），Kernel 构造时 `Persistence::load_receipts` 读每条日志链建立；每个日志一个 4096 条的窗口，超出时最早的键出索引 |
| 重启后的回放 | 内存缓存没有、索引有：`{restored, committed, partial, method, document_id, revision, journal_id, transaction_id?}`，信封带 `replayed: true`；不带快照，页面按 `partial` 读 `document.snapshot` |
| 请求作用域 | `Kernel::RequestScope` 在 Service 处理请求时持有当前请求的 `RequestStamp`，提交作业复制一份，打开作业在暂存结果里带一份，作业线程不读 Service 的状态 |

回放只用索引里的字段，不重算快照，所以重启后的重试不依赖文档是否已经恢复：文档还没恢复时回复里的 `document_id` 是日志的 id，恢复以后是新 id（索引随恢复改名）。

#### 6.106.2 请求日志、恢复记录与在途请求（MK3）

**根因（F7）。** `document.recover` 先改名 WAL，再改名瓦片包，两步之间没有任何记录。在两步之间崩溃，新 id 的 WAL 找不到同名的包，旧 id 的包成了孤立文件，下次恢复报瓦片缺失。另外，拒绝和丢弃都不写日志，重启后无从回答“这个键被拒绝过”或“这个日志已经丢弃”。

| 部分 | 做法 |
|---|---|
| 请求日志 | `journal/requests.log`，与 WAL 同样分帧，每行一条回执 `{idempotency_key, method, payload_sha256, outcome, revision, time_ms, from?, error_code?}` |
| 拒绝 | 持久方法不可重试的失败在回复之前追加 `outcome: "rejected"`，不 `fsync`；`NOT_FOUND`、冲突、取消与日志写入失败不记；同一个键在 WAL 里是提交时以 WAL 为准 |
| 丢弃 | 带键的 `journal.discard` 先追加 `outcome: "discarded", from` 并 `fsync`（杀死点 `discard.recorded`），再删除文件；启动时有丢弃记录而文件还在的日志补做删除 |
| 请求日志的大小 | 启动时读最后 4096 行进索引，超过 8192 行时写临时文件、改名、同步目录 |
| 恢复记录 | 截掉残尾以后，在旧链最后一个文件末尾追加 `{kind: "recover", document_id, from, to, revision, journal_id, time_ms, request?}` 并 `fsync`，再改名 WAL 与包；回放不把它算作步骤 |
| 前滚 | `load_receipts` 读每条链时顺便检查最后一条恢复记录：文件名仍是 `from` 而 `<to>.wal` 不在，补改名；文件名是 `to` 而包仍在 `from` 名下，补改包名。两种都是幂等的改名，在 `reserve_ids` 之前做 |
| 恢复的重试 | Service 不直接回放恢复的回执；`document.recover` 在旧 id 的 WAL 不在时沿别名找到改名后的日志，文档已经打开就回复它的快照并带 `already_open: true`，否则恢复它并带 `renamed_to` |
| `request.status` | 读路由，作业运行时也立即回答；依次查 Dispatcher 正在运行的作业与等待队列（`in_progress`）、内存缓存、回执索引，都没有就是 `unknown` |

前滚和建索引共用一次读链。M451 之前启动时只在有段文件时读链，现在每次启动都读每条日志链一遍：一条 1002 条记录、不压缩的日志，Kernel 构造 22–34 ms（三次运行）（`receipt_index_build_at_startup_reads_a_1000_record_journal`）。压缩以后的日志只有检查点加尾部，读得更快。

页面一侧只做最少的一件事。`CommitQueue` 在 `edit.commit` 因“worker exited”失败时记下这次提交的标签、操作、事务 id、期望版本和二进制部分（预览与合并提交除外，只记第一次）；`recoverOpenDocuments` 恢复这个文档以后调用 `request.status`，`committed` 时不再提交，`unknown` 时在恢复出的文档上用同一个事务 id 与同一个键提交一次，`rejected` 或重试失败时写进恢复通知。“worker exited”的错误不再单独弹拒绝提示，恢复通知会说明发生了什么。决定逻辑在 `model/lostCommit.ts`，有单元测试。

**测试。**

| 测试 | 做法 | 结果 |
|---|---|---|
| `kill_points_leave_each_commit_applied_exactly_once_or_not_at_all` | 40 行杀死点，重启后数带键的记录、恢复、用同一个键重试两次 | 记录数等于表中的 0 或 1；为 1 时重试得到 `restored` 回执，版本与瓦片等于不杀进程的参照；为 0 时重试执行一次；撤销在写 WAL 之前被杀时重试回复 `INVALID_ARGUMENT` |
| `kill_points_leave_each_recovery_and_discard_done_exactly_once_or_not_at_all` | 恢复的 `wal.mid_write`、`wal.written`、`wal.synced`、`recover.renamed`、`reply.before`，丢弃的 `discard.recorded`、`reply.before` | 恢复：只剩一个 WAL，重试恢复出同一个版本与瓦片，已改名时带 `renamed_to`，再次重试回放同一个文档；丢弃：文件都删掉，重试回放 |
| `receipt_a_commit_retried_after_a_restart_replays_its_receipt`（R1） | 提交、重启、恢复前后各重试一次，再重试新建 | 都是 `restored`，`document_id` 是当时的 id，新建不产生第二个文档 |
| `receipt_an_undo_retried_after_a_restart_is_not_applied_twice`（R2） | 撤销、重启、恢复、重试撤销 | `restored`，版本不变 |
| `receipt_the_first_of_300_commits_survives_the_cache_and_a_compaction`（R3） | 300 次提交，第 200 次时压缩 | 第一个键在缓存淘汰、压缩与重启之后都回放；检查点带至少 200 条回执 |
| `receipt_the_same_key_with_another_payload_is_a_conflict`（R11） | 同一个键换载荷、换方法、换文档 | 重启前后都是 `IDEMPOTENCY_CONFLICT`，什么也不执行 |
| `receipt_a_rejected_request_stays_rejected_after_a_restart`（R4） | 版本冲突的提交，重启 | `request.status` 回答 `rejected` 与错误码；同键同载荷重试回放 `REVISION_CONFLICT`，换载荷是冲突 |
| `receipt_a_recovery_cut_between_its_record_and_the_rename_rolls_forward`（R10） | 恢复以后把文件改回旧名，模拟记录已写、改名未做 | 启动时前滚改名，新文档 id 不与它重号，旧 id 的重试恢复出它并带 `renamed_to` |
| `jobs_report_a_running_commit_in_progress_and_answer_its_duplicate_once`（R12） | 长作业运行时查状态、再发同键请求 | 运行中与排队时都是 `in_progress`，另一个键是 `unknown`；重复的请求拿到同一个版本并带 `replayed`，结束后 `committed` |

**测量。** 2026-12-06 21:09–21:13，Apple M4，外接盘，负载 3–6。`editor-bench --commit-latency --iterations 6` 的改动前（main `2222a90f` 加上带键的基准）与改动后（MK12 加 MK2）交替跑 3 轮，表中是 3 轮的中位数，单位 ms。“普通”是没有压缩在进行的提交。

| 场景（4096²） | 改动前 P50 / P95 / P99 | 改动后 P50 / P95 / P99 | 普通提交改动前 P50 / P95 / P99 | 普通提交改动后 P50 / P95 / P99 |
|---|---|---|---|---|
| 笔刷 400 印点，8 位 | 4.61 / 12.63 / 521 | 4.71 / 12.85 / 572 | 4.55 / 5.89 / 10.75 | 4.65 / 5.96 / 10.62 |
| 笔刷 400 印点，16 位 | 4.98 / 214 / 479 | 5.02 / 218 / 438 | 4.82 / 6.26 / 8.26 | 4.85 / 6.29 / 8.17 |
| 填充 3000 × 2000，8 位 | 1.83 / 2.00 / 2.07 | 1.82 / 1.98 / 2.07 | 1.83 / 2.00 / 2.07 | 1.82 / 1.98 / 2.07 |
| 填充 3000 × 2000，16 位 | 3.77 / 4.94 / 5.23 | 3.80 / 4.79 / 4.95 | 3.77 / 4.93 / 5.00 | 3.80 / 4.79 / 4.95 |
| 粘贴 17.6 MiB PNG，8 位 | 85.1 / 89.3 / 94.2 | 86.6 / 89.0 / 95.3 | 85.1 / 89.3 / 94.2 | 86.6 / 89.0 / 95.3 |
| 色相饱和度整层，16 位 | 80.1 / 342 / 345 | 80.4 / 352 / 364 | 74.2 / 77.2 / 77.2 | 75.8 / 77.2 / 77.2 |

笔刷普通提交的 P50 差 0.1 ms，在两边各自 3 轮的离散之内（改动前 4.54–4.70，改动后 4.64–4.68）。P95 以上和 8 位色相饱和度的 P50 由后台压缩是否重叠决定，两边都在 0.2–0.9 s 之间跳动，不是这次的改动。唯一稳定移动的是粘贴，3 轮都慢 1.2–1.9 ms：二进制部分要算一次 SHA-256。对改动后的基准整段采样 60 s（`sample`，`tools/sample-folded.ts` 折叠），`binary_digest` 及其分块共 147 个样本，每次粘贴约 8 个线程毫秒，铺在线程池上约 1 ms 墙钟，与测到的差一致；`crc32c` 1 个样本，`frame_wal_record` 2 个，载荷摘要没有单独出现。所以 4096² 笔刷提交的 CRC 与摘要没有可测的代价，粘贴多出约 1.5%。

**内存上限。** 一条回执在索引里约 0.75 KiB（33 字符的键、64 位十六进制摘要、方法名与文档 id 各一份字符串，加上哈希表与窗口里的键）：一个满窗口 4096 条约 3.0 MiB（`receipt_index_keeps_a_bounded_window_per_journal`），1002 条约 673 KiB。总量的上限是“日志数 × 3 MiB + 请求日志 3 MiB”，日志数是数据目录里打开与未恢复的文档数；页面的键（`tx-` 加时间与随机数，约 25 字符）比测试的短，实际更小。

### 6.107 PSD 形状图层：文件存储的边缘、图层标志 0x10 与另存的形状像素（`psd_document.cpp`、`shape_ops.cpp`、`vector_mask.cpp`、`psd_read.cpp`、`psd_write.cpp`，里程碑 450）

审查的 T05 指出，27 份 64 × 64 的三层椭圆（`blend-modes/*.psd`）打开后全部超差，最大差 14–83；换成文件里存的图层像素后 26 份达到预览容差。逐层比较边缘 alpha 后，问题分成两部分：Prism 不用文件存的像素、按路径重画边缘，而重画的覆盖率又与 Photoshop 的不同（§6.108）；另存时形状图层丢了图层记录的“像素与外观无关”标志（flags 第 4 位，0x10，只在第 3 位 0x08 置位时有效），psd-tools 和 Photoshop 因此把它读成填充层，102 个文件的图层类型树和可编辑对象数变了。

**Photoshop 存了什么。** 形状图层的像素数据是 Photoshop 自己画好的一份：填充 × 路径的边缘覆盖率，矩形只覆盖形状。标志 0x10 告诉读取方这份像素可以不看，外观由矢量数据决定。矢量蒙版的密度和羽化不在这份像素里：`layer_mask_data.psd` 的形状带密度 80 % 的矢量蒙版，合并图里填充色铺满整张画布，存的像素却只有形状本身。所以存的像素只在“矢量蒙版启用、密度 1、羽化 0”时等于外观。

**打开。** 读取器把 flags 的 0x18 位读进 `PsdLayer::irrelevant`。满足下表条件的图层保留文件里的像素，矢量蒙版记上 `in_pixels`；`effective_mask` 跳过 `in_pixels` 的矢量蒙版，合成时不再乘一次覆盖率（M447 的第一版就是因为乘了两次，边缘变淡，§6.105）。`display_mask` 照旧给出覆盖率，`enabled` 为假，页面的 GPU 合成因此与 Worker 一致。

| 条件 | 原因 |
|---|---|
| 图层记录 flags 有 0x10 | 存的像素是对矢量内容的渲染 |
| 8 位文件 | 16 位的重画要重建低字节，不在本次范围；16 位形状仍按路径重画 |
| 矢量蒙版启用、密度 1、羽化 0 | 否则外观不等于存的像素 |
| 画布内有存储像素 | 没有像素就只能重画 |
| 填充层（`SoCo`、`GdFl`）或没有填充模型的像素层 | 后者是 `vscg` 填充或描边的形状，像 `stroke.psd`，存的像素里有描边，路径外的描边原来被矢量蒙版裁掉 |

打开报告另起一行 “N shape layers with the edges stored in the file until their path or fill is edited”。`in_pixels` 写进日志的节点 JSON，崩溃恢复后仍然成立；op 的参数里出现这个字段会被忽略，页面不能用它把重画关掉。

**编辑后重画。** `settle_shapes_in_pixels`（`registry.cpp` 在每个事务的全部 op 之后调用）逐个比较事务前后的形状。下列任何一项变了，就按填充参数整层重画（与 `fill_layer.update` 同一路径），去掉 `in_pixels`，并报告整张画布的像素与蒙版矩形；没有填充模型的像素层只去掉标志，之后矢量蒙版作用在原像素上，与 M450 之前打开时一样。

| 变化 | 例子 |
|---|---|
| 路径、反相、密度、羽化 | `path.set`、`vector_mask.properties`、`layer.translate`（链接的矢量蒙版随图层移动）、画布旋转与缩放 |
| 矢量蒙版启用状态或被删除、栅格化 | `vector_mask.enable`、`path.delete`、`vector_mask.rasterize` |
| 填充 | `fill_layer.update`（op 自己已重画，这里只去掉标志） |
| 填充模型被去掉 | `layer.rasterize`：先用事务前的填充参数重画，再转成带矢量蒙版的像素层 |
| 图层像素被其他 op 改了 | 报告了这一层像素矩形的任何 op |

撤销回到事务前的状态，存的边缘随之回来。复制图层连同像素和标志一起复制。

**另存。** 8 位文档里，带矢量蒙版的填充层和 `in_pixels` 的图层写 0x10。`in_pixels` 的图层原样写存的像素；其余填充层写“填充 × 矢量蒙版当前的覆盖率”，矩形收到覆盖率不为 0 的范围（`mask_tile_bounds` 的并，不是整块瓦片），与 Photoshop 存的形式一致，不认矢量数据的读取方也看到形状而不是铺满画布的颜色。这份像素在下次打开时又满足上表的条件，所以 Prism 自己另存再打开，形状的合成逐字节相同。没有填充模型、也没有 `in_pixels` 的像素层（普通像素层加矢量蒙版）不写 0x10。

**结果。** 逐文件检查从通过 1460 变成 1848，没有退步；T05 的已知失败从 415 降到 51（图层类型树与可编辑对象数 220 → 24，形状边缘的预览 195 → 27），T06 从 177 降到 153。27 份椭圆里 26 份的 `preview.open`、`preview.saved`、`preview.renamed` 转为通过（最大差 2–3），`dissolve.psd` 见 §6.104 的 Dissolve 检查。测试：`psd_shape_layer_shows_its_stored_edges_until_the_path_or_fill_changes`（存的像素故意与路径不同：打开后显示存的像素，再另存仍带 0x10 和形状矩形；`path.set`、撤销、`fill_layer.update`、`layer.rasterize` 各验一次）与 `psd_shape_pixels_without_the_irrelevant_flag_are_rendered_from_the_path`，修正前都失败。

### 6.108 矢量路径的精确面积覆盖率（`selection_area.cpp`、`path.cpp`，里程碑 450）

§6.107 让打开的形状显示文件存的边缘，但改了路径或填充以后边缘仍由 Prism 自己画。T05 的椭圆按填充参数重画（`fill_layer.update`）后与 Photoshop 的合并图差 14–83，逐像素比较边缘 alpha 后，误差来自两处，与混合模式无关。

| 来源 | 修改前 | 影响 |
|---|---|---|
| 覆盖率 | `rasterize_shape` 的 4 × 4 超采样，每像素只有 17 级 | 斜边与圆弧上 alpha 跳 15 级，三角形实测最大差 15 |
| 曲线展平 | 控制多边形每 4 px 一段，最多 64 段 | 半径 25 px 的圆按 40 段的内接多边形画，圆边整体偏暗，平均 −8.2 级，最大 41 级 |

**精确面积。** 抗锯齿的路径改走 `rasterize_area`：每条边先按包围盒的左右边界切开、夹到盒内，再像 font-rs 那样把有向面积按扫描行分到所跨的像素和右邻的累加单元里，每行从左到右求前缀和，`min(|和|, 1)` 舍入到 8 位。结果是每个像素被多边形覆盖的精确面积，非零规则；路径的加、减、交、排除仍由 `apply_coverage` 组合。不抗锯齿的路径仍用 `rasterize_shape`。

**展平容差。** 曲线按弯曲量 `n = ⌈√(0.75 · bend / tol)⌉` 分段（`bend` 是控制点的二阶差分，上限 4096 段），保证弦与曲线的距离不超过 `tol`。`tol` 由 26 份椭圆重画后的合并图最大差决定，0.025 px 最好：

| tol（px） | 最大差 ≤ 3 | 4 | 5 | 更差 |
|---|---|---|---|---|
| 0.002 | 0 | 8 | 17 | 1 份 92 |
| 0.01 | 6 | 11 | 9 | 0 |
| 0.02 | 12 | 5 | 9 | 0 |
| 0.025 | 21 | 5 | 0 | 0 |
| 0.03 | 16 | 9 | 1 | 0 |
| 0.035 | 0 | 22 | 3 | 1 份 6 |
| 0.05 | 0 | 0 | 0 | 25 份 6，1 份 7 |

更细的容差反而更差，说明 Photoshop 自己也在展平，0.025 px 的内切与它最接近。与 Float64 的精确几何相比，这个容差下圆边最大差 6 级、平均 −2.3 级，多边形为 0（§3.8 的精度行）。

**性能。** 第一版逐行扫整个包围盒，8192² 画布上半径 3500 的圆从 3.4 ms 变成 14 ms，`sample` 显示时间在逐行求和与 `finish_mask_tile` 上。现在每个瓦片行先记下有边经过的瓦片列，没有边的列只记每行的前缀和（同一行里它们的覆盖率是常数），整块相同才用共享的均匀瓦片，否则按行填。只覆盖了部分行的瓦片不能交给 `uniform_tile(局部矩形)`：它把 `uniform` 记成局部的值，`apply_coverage` 当成整块，`masks.psd` 里矩形上方的整块瓦片因此被填满；`rasterize_area_fills_only_the_covered_rows_of_a_tile` 锁住这一点。

| 场景（`path.set` 到重画完成，中位数） | 修改前 | 第一版 | 现在 |
|---|---|---|---|
| 8192² 上半径 3500 的圆 | 3.4 ms | 14 ms | 4.4 ms |
| 8192² 上 400 点的星形 | 31 ms | 29 ms | 26 ms |

圆的剖析里 `rasterize_area` 占忙碌样本的 52 %，`finish_mask_tile` 占 38 %，后者是边缘瓦片的边界扫描。

**结果。** 逐文件检查通过 1848 → 1871。22 份 `blend-modes` 椭圆与 `hidden-layer.psb` 的 `rerender.fill` 转为通过，T07 的已知失败 109 → 86。三项已知失败的最大差变大，重新记录：`layer_comps.psd` 与 `.psb` 229 → 232、230 → 233，超差像素 22721 → 22736（共 40000）；`effects/shape-fx2.psd` 220 → 231，超差像素 356 → 357（共 1024）。这三份失败的原因是渐变填充与描边效果（T07），最大差落在边缘像素上，边缘覆盖率变了，最大值就跟着动，超差范围基本不变。测试：`vector_mask_edges_are_the_exact_area_of_the_path`（三角形最大差 ≤ 1，实测 0，修改前 15；圆最大差 ≤ 6、平均在 (−3, 0.5) 内，实测 6 与 −2.29，修改前 41 与 −8.23），以及 `test_selection_area.cpp` 的三项：随机矩形与七边形跨瓦片、顶点落在瓦片边界的三角形、只覆盖瓦片部分行的像素对齐矩形。

### 6.109 16 位文档的 8 位出口：调整图层按 Float32 值计算（`composite.cpp`，里程碑 450）

M449 让 `e2e/parity.ts` 跑通 `deep-16bit` 以后，这个用例的 4 次对拍都是页面与 Worker 差 2（9 个像素超过 1），M433 时全部通过。用例的背景经过两次 16 位色阶，低字节与高字节不同；上面是柔光、Fill 0.5 的颜色减淡和一个平方根曲线的调整图层。

**原因。** M448 让 CPU 合成器的 8 位路径读两张平面（precision.md §3.8），页面 GPU 仍读高字节，两边的输入从此差不到一个色阶。8 位路径在调整图层之前把累积值量化到 8 位再查表（`adjust_span` 的 `quantize8`），GPU 也是这样（`composite.ts` 的 `c8`）。累积值落在 x.5 附近时，不到一个色阶的输入差就让两边量化到相邻的两级，平方根曲线在 38 与 39 两级之间跳 2（98 → 100），差就成了 2。用 Worker 自己验证：把背景换成只有高字节的 16 位平面（模拟 GPU 的输入）或舍入到 8 位的平面，CPU 合成与原文档都差 2、超过 1 的都是 9 个像素；去掉曲线层两种都 ≤ 1。所以问题不在输入是截断还是舍入，而在 8 位路径里调整前的那一步量化。

**修正。** 那一步量化本身就是 8 位出口的精度损失：16 位文档的 8 位出口应当等于 16 位合成结果的舍入，而它在调整图层处先丢掉了低位，平方根曲线下与 16 位合成器的结果最大差 7.97 LSB8，色阶 20..60 差 3.67。现在只要参与合成的图层带低字节平面（`ActiveLayers::wide`），8 位路径的调整图层就按 Float32 值计算（`apply_deep`，与 16 位合成器同一函数）；8 位文档不变，仍先量化再查表，与 GPU 一致。缩放级别大于 0 的读回把图层换成只有高字节的缩小副本，`wide` 为假，也不变。

| 对照（`deep-16bit`） | 最大差 | 超过 1 的像素 |
|---|---|---|
| 修正后的 8 位出口与 16 位合成结果的舍入 | 0 | 0 |
| 只读高字节的输入（GPU 今天的输入）按 8 位调整，与修正后的 8 位出口 | 1 | 0 |
| 舍入到 8 位的输入按 8 位调整，与修正后的 8 位出口 | 1 | 0 |
| 页面对拍，默认预算与 16 MiB，打开与切回 | 1 | 0 |

页面 GPU 没有改：它仍读高字节、在调整图层前量化。调整前的值落在陡曲线的暗部（平方根曲线 0 → 1 跳 16 级）时，GPU 与 Worker 的差可以超过 1，这是屏幕预览的精度，写在 precision.md §3.8 的 GPU 一行；要消除它，页面需要 16 位的页。

**阈值。** 改完以后语料门禁里 `adjustments/threshold_16bits_grayscale.psd` 的 `preview.open` 从通过变成失败（37 个像素黑白相反）：16 位的阈值用 Float32 亮度与色阶比较，而 Photoshop 的合并图与“先取最近的 8 位值再比较”逐像素一致，protocol.md 对 `adjust.apply` 也是这样写的。`target_of_deep` 的阈值改用四舍五入后的 8 位输入（与色调分离相同），这个文件的打开预览恢复通过，`preview.saved` 与 `preview.renamed`（16 位合并图出自 16 位合成器）也从已知失败变成通过；`adjust.apply` 的阈值在 16 位图层上同样按最近的 8 位值判断。这一步后来在 §6.110 换成了 Photoshop 自己的 15 位规则。

测试：`precision_eight_bit_exit_rounds_the_sixteen_bit_adjustment_result`（随机 16 位图层上平方根曲线与色阶，8 位出口与 16 位合成器的结果之差不超过 0.5 + 0.5 / 257 LSB8；修正前 13204 与 23927 个样本超出，最大 7.97 与 3.67）与 `precision_sixteen_bit_threshold_takes_the_nearest_eight_bit_input`（16 位阈值与最近 8 位输入的 8 位阈值逐样本相同，修正前 198 个样本不同；§6.110 把它换成了 `precision_sixteen_bit_threshold_matches_photoshop_on_fifteen_bit_values`）。语料：通过 1877 → 1879，T06 的已知失败 153 → 151。

### 6.110 单个调整图层的 Photoshop 规则、编组剪贴与穿透组作基底（`adjust.cpp`、`psd_document.cpp`、`layer_tree.cpp`、`composite.cpp`、`layer_ops.cpp`；页面 `common.ts`、`composite.ts`、`layerTree.ts`，里程碑 450）

T06 的已知失败里，单个调整图层的文件差在公式，剪贴的文件差在组。公式是从语料反推的：每个调整图层的蒙版占画布的一条，在同一条里把“隐藏全部调整图层后的合成”（调整的输入）与参考合并图逐值配对，再用候选规则逐个代入，找出与 Photoshop 逐值相同的那一条。

| 调整 | 8 位规则 | 16 位规则 | 原来的规则 | 证据 |
|---|---|---|---|---|
| 色调分离 | `t = v · L div 256`，`v' = t · 255 div (L − 1)` | `t = min(v16 · L div 65536, L − 1)`，`c' = t / (L − 1)` | 四舍五入的分级，16 位取最近的 8 位值 | `posterize_rgb.psd` 128 → 1，`posterize_grayscale.psd` 128 → 0，`posterize_16bits_rgb.psd` 128 → 1，`posterize_16bits_grayscale.psd` 51 → 1 |
| 阈值 | `300 R + 590 G + 110 B > 1000 · level − 500` | 15 位值 `round(c · 32768)`，`300 R + 590 G + 110 B ≥ 1000 · floor(level · 32768 / 255)` | `299 R + 587 G + 114 B ≥ 1000 · level`，16 位取最近的 8 位值 | `threshold_rgb.psd` 255 → 1，`threshold_16bits_rgb.psd` 255 → 1，`threshold_16bits_grayscale.psd` 保持通过 |
| 曝光 | `x = c^2.2 · 2^e + offset`，`x^(1/gamma)`，`clamp(x)^(1/2.2)` | 同一公式 | sRGB 传递函数代替 2.2 | `exposure_rgb.psd` 19 → 1 |
| 灰度文件的色阶与曲线 | 记录 1 是灰色通道，用于全部三个通道 | 同左 | 记录 1 只作用于红色 | `curves_grayscale.psd` 67 → 0，`levels_grayscale.psd` 47 → 11 |

曝光的四个图层分别代入 sRGB 与 2.2 两种曲线，去掉蒙版边缘后的平均差如下；2.2 在四个参数组合上都只差舍入。

| 曝光参数（exposure / offset / gamma） | sRGB 曲线最大差 | sRGB 曲线平均差 | 2.2 最大差 | 2.2 平均差 |
|---|---|---|---|---|
| 2.03 / 0.0775 / 1.52 | 7 | 3.32 | 1 | 0.018 |
| −0.04 / 0.4144 / 0.44 | 48 | 0.835 | 48 | 0.015 |
| 1.25 / 0 / 1.52 | 19 | 1.17 | 1 | 0.010 |
| −1.82 / 0.1203 / 1 | 2 | 0.49 | 1 | 0.012 |

第二行两种曲线的 48 都在蒙版的边缘像素上，那里同时有两个调整图层。页面 GPU 的 `common.ts` 用同样的整数规则与 2.2 曲线，所以 8 位文档上 CPU 与 GPU 在分级边界上一致。

**编组剪贴。** `group-clipping.psd` 里一个组被剪贴到下面的图层，Photoshop 只显示组落在基底上的部分。原来三处都把组排除在剪贴之外：导入丢掉组记录的剪贴标志，`layer.clip.set` 对组返回 `UNSUPPORTED`，`layer_tree.cpp` 与 `layerTree.ts` 找剪贴序列时跳过组。现在组可以剪贴：被剪贴的组隔离合成，组结束时按源顶部（`atop`）落到剪贴组里，页面的组结束代码 2 用同一个 `place(..., atop)`；导出写回标志。基底隐藏时，被剪贴组里的图层也不画（`drawn`，原来只检查被剪贴的那一层，组里的图层照样画出，这是测试发现的）。`group-clipping.psd` 255 → 0。

**穿透组作基底。** `passthrough_clipping_mask_blendmode.psd` 的基底是穿透组，组里有一个线性减淡图层，剪贴层在组上面。原来基底组一律隔离，线性减淡失去了背景，差 124。psd-tools 的做法是：穿透组非隔离地合成到背景上，同时单独记录组自己的透明度 `a_g`，再把结果减去背景得到组自身的颜色 `C = (R·a_R − (1 − a_g)·B·a_B) / a_g`，剪贴层落在 `C` 上，最后按组的透明度、蒙版与不透明度合成回背景。这里照做：剪贴组开始时不隔离（背景的拷贝），组内容先在拷贝上跑一遍，得到 `R`；同样的条目再在一个隔离组里跑一遍，得到 `a_g`；新的组结束 `uncomposite`（页面代码 4）从栈里取 `R` 与背景 `B` 算出 `C`，透明度为 `a_g` 乘组的填充与蒙版。代价是组内容合成两遍，只发生在穿透组作基底时。页面上第二遍的条目带 `shadow`，不参与活动图层的笔迹预览。

| 文件 | 原来 | 现在 |
|---|---|---|
| `passthrough_clipping_mask_blendmode.psd` | 124 | 0 |
| `clipping-mask4.psd` | 255 | 1 |
| `passthrough_clipping_mask_adjustment.psd`（剩下的差来自曝光） | 8 | 2 |
| `passthrough_opacity.psd`、`passthrough_vector_mask.psd`（组里的曝光） | 4、8 | 1、1 |

**没有修的。** 色阶在接近黑色的一段与 `t^(1/g)` 不同（`levels_rgb.psd` 5，`levels_grayscale.psd` 11）。新版亮度/对比度是非线性的，这里仍是旧版的线性公式（177）。灰度文件的曝光用文件配置文件的灰色曲线（Dot Gain 20%，`kTRC` 的有效 gamma 约 1.73），代入 gamma 1.735–1.74 时四个图层都只差 1，但文档里不保存灰度配置文件的曲线，所以 `exposure_grayscale.psd` 仍差 26。穿透组的填充不透明度：`passthrough_fill_adjustment.psd`（69）与“填充小于 100 % 的穿透组隔离合成”逐像素相差不超过 1，`passthrough_fill_blendmode.psd`（19）却落在交叉淡化与隔离两种结果之间（组里是浅色模式，两边亮度只差 1.5），一个模型不能同时解释两者，没有改。

测试：`adjust_posterize_golden` 与 `adjust_invert_desaturate_threshold_golden` 的金值换成语料的边界值；`precision_sixteen_bit_posterize_matches_photoshop_on_sixteen_bit_values`（62 个 16 位分级边界，修正前 82 个输出不符）；`precision_sixteen_bit_threshold_matches_photoshop_on_fifteen_bit_values`（语料里 8 个落在边界两侧的 16 位样本，16 位与 8 位出口都检查）；`adjust_more_exposure_matches_photoshop_in_gamma_two_point_two`（语料四组参数、六个灰阶）；`psd_grayscale_levels_take_the_gray_record_for_every_channel`；`clipping_masks_composite` 末尾的编组剪贴（原来断言 `UNSUPPORTED`）与 `pass_through_group_as_clipping_base_keeps_its_blending`；页面 `layerTree.test.ts` 两条。语料：通过 1879 → 1925，没有回退；T06 的已知失败 151 → 109，T07 85 → 81（4 个文件的填充重绘跟着通过）。

### 6.111 未编辑的文字图层原样保存：Txt2 按对象拼接，TySh 不再重写（`psd_document.cpp`、`psd_text_frames.cpp`、`psd_engine_data.cpp`、`psd_text.cpp`，里程碑 453）

审查 T07 的两条发现都指向另存时怎样处理文字数据。M439 加入路径文字时，Photoshop 要求路径文字的框和路径写在文档级的 Txt2 里，而 Txt2 是一整块引擎数据，按对象下标被各图层的 TySh `TextIndex` 引用。M439 的做法是只要文档里有路径文字又有改过的文字图层，就把所有文字图层的 TySh 按我们的规格重新生成，再生成一份新的 Txt2（main `ee66f308` 的 `plan_text`，`psd_document.cpp:486–499`，丢掉 TySh 在 `:511`、`:521`，丢掉 Txt2 在 `:644`）。没有路径文字时，任何一个文字图层改过就不写 Txt2（`:646–650`）。所以加一个路径文字图层，别的文字图层即使没碰也会被重写；改一个字，整份 Txt2 就没了。

重写不是无害的。引擎数据的写出器按键排序、重排数字格式，并且只写我们模型里有的键：用 psd-tools 把 TySh 里的引擎数据展平成键路径逐个比较，text.psd 未编辑的图层有 186 个值，重写以后少了 62 个（断字、`Zone`、`WordSpacing` 等段落属性），`Leading` 从 0.01 变成 15.6，`AntiAlias` 从 3 变成 4；masks.psd 的 `text replaced` 字号从 22 变成 44（变换里的缩放被并进了字号），layer_effects.psd 的 11 个文字图层各丢 15 个值、改 4 个值。Prism 自己重新打开时看不出来（它读回的规格与重写前相同，两边重排出的像素逐字节一样，截图 `t07-add-path-masks.png` 第四格全黑），但 Photoshop 按文件里的引擎数据重新排字，看到的是另一段文字。

修正按 M447 / M450 的原则：没编辑的照原样写，只重新生成编辑过的部分。

| 情况 | 修正前 | 修正后 |
|---|---|---|
| 未编辑的文字图层 | 有路径文字且有改动时 TySh 按规格重写 | TySh 一律照原样写（`kept_tysh`，`psd_document.cpp:509`） |
| 新式 Txt2（数字键） | 改动时整份重写或不写 | 按对象拼接：编辑过的对象替换原位，新对象接在末尾，其余字节不动（`merge_txt2`，`psd_text_frames.cpp:513`） |
| 旧式 Txt2（具名键，如 text.psd） | 同上 | 读不出对象数时重新生成，但按原 TySh 的 `TextIndex` 留出位置，没用到的位置填空白对象，未编辑图层的 TySh 仍照原样（`dense_text_objects`，`psd_document.cpp:465`） |
| 新建或编辑过的图层 | 生成 TySh 与对象 | 生成 TySh，`TextIndex` 指向自己的对象位置（`text_slot`，`psd_document.cpp:576`） |

拼接靠两件事。一是 `engine_body_array`（`psd_engine_data.cpp:319`）用现有的引擎数据解析器找出某条键路径下数组每个元素的字节范围；Txt2 里对象在 `/1 /1`，框在 `/0 /8 /0`，字体在 `/0 /1 /0`，三处都找到才算可拼接（`txt2_object_count`，`psd_text_frames.cpp:500`）。二是 `tysh_text_index`（`psd_text.cpp:626`）从原 TySh 读出它引用的对象下标，`plan_text`（`psd_document.cpp:533`）据此给每个文字图层分位置：原样保存的图层占自己原来的位置，编辑过的图层沿用原位置，新图层取下一个空位，下标超过 4096 或数据不一致时退回整份重新生成。拼接时从后往前替换，任何一处对不上就返回原字节，不写半份。

验证（`/Volumes/dopame/offload/m453/scripts/t07_resources.py`，四个文件 × 三种编辑，每次另存后按图层逐块比较记录）：

| 文件 | 编辑 | 未编辑图层的 TySh | Txt2 |
|---|---|---|---|
| masks.psd | 加路径文字 | 3 个全部逐字节相同（修正前全部重写） | 16864 → 17492 字节，只有插入 |
| layer_effects.psd | 加路径文字 | 11 个全部相同（修正前 9000 → 6240 等） | 19911 → 20540，只有插入 |
| layers/type-layer.psd | 加路径文字 | 1 个相同 | 10719 → 11347，只有插入 |
| text.psd | 加路径文字 | 1 个相同（修正前 10784 → 7268） | 具名键，重新生成 30498 → 1737 |
| 四个文件 | 改一个字、改字体 | 全部相同 | 替换被编辑的那个对象，约 600–800 字节；修正前不写 Txt2 |

图层记录里余下的差别都不是文字数据：值为 0 的 `lclr` / `lspf` 不写，附加块的顺序不同（`luni` 在前）。12 个输出 psd-tools 都能读；重新打开后未编辑图层的规格不变，加上的路径保留。展平引擎数据比较，三个文件的未编辑图层修正后 0 个值不同。

**正常打开与强制重排。** 第二条发现说同一组文字正常打开与强制重排结果不同。正常打开显示文件存的像素，强制重排用我们的排字；两者的差别来自字体与排字，不来自资源。按两种字体环境各记一遍（`t07_fonts.py`，35 个文字图层，语料里所有含文字的文件）：

| 字体环境 | 来源 | 字族数 | 枚举耗时 |
|---|---|---|---|
| 系统字体 | CoreText | 246 | 68.6 ms |
| 缺字体 | `EDITOR_FONT_DIR` 指向 `native/tests/fixtures/fonts` | 3 | 2.1 ms |

| 文件 | 图层 | 字符 / 字体段 | 原字体 | 断行两种环境 | 重排与合并图最大差 / 超过 3 的像素（有字体） | 同（缺字体） |
|---|---|---|---|---|---|---|
| text.psd | 1 | 29 / 1 | ArialMT | 相同 | 86 / 674 | 255 / 938 |
| artboard.psd | 1 | 14 / 1 | Futura-Medium | 相同 | 186 / 6616 | 255 / 77778 |
| layers/type-layer.psd | 1（框） | 1 / 1 | ArialMT | 相同 | 255 / 305 | 255 / 321 |
| clip-adjustment.psd | 1 | 1 / 1 | ArialMT | 相同 | 72 / 32 | 255 / 35 |
| blend-and-clipping.psd | 4 | 37 / 4 | ArialMT | 相同 | 238 / 2766 | 255 / 5085 |
| layer_effects.psd | 11 | 109 / 11 | Arial-Black | 相同 | 239 / 110993 | 239 / 150462 |
| masks.psd | 4（3 个框） | 36 / 6 | ProximaNova-Regular | 相同 | 255 / 7114 | 255 / 8995 |
| masks2.psd | 1 | 31 / 2 | AdobeInvisFont | 相同 | 255 / 22639 | 255 / 22009 |
| transparency/fill-opacity.psd | 1 | 1 / 1 | ArialMT | 相同 | 0 / 0 | 0 / 0 |

35 个图层两种环境下断行全部相同，没有缺字形，语料里没有路径文字（`pen-text` 是 32 位文件，Worker 不打开）。有字体时的差别：框文字向右 3 px、向下 4 px（type-layer 的 `A`），Proxima Nova 本机没有装（masks 的小型大写字母 `sign in` 用替代字体），LCD 抗锯齿按平滑画。缺字体时差别变大，是因为换成了 Noto Sans（截图 `t07-fonts-missing-masks.png`：`text replaced` 字更大、下移约 16 px）。这些是 `rerender.text` 的 12 项已知失败，本里程碑没有改排字。

**智能滤镜。** 分开检查了原缓存、替换内容后重算、改蒙版与参数（`t07_smart.py`）：

| 检查 | 生成的高斯模糊 | ag-psd-smart-filter.psd（平均） |
|---|---|---|
| 原样另存再打开 | SoLd / PlLd / FEid 逐字节保留，合成差 0 | 块保留，合成差 0 |
| 强制重算与存的缓存 | 0 | 修正前 66，修正后 26 |
| 替换内容后重算，另存再打开 | 变 221，再打开差 0，换回差 0 | 变 10，再打开差 0，换回差 0 |
| 改参数（半径 3 → 6）再改回 | 变 75，再打开保留参数，差 0；改回差 0 | 不适用 |
| 滤镜蒙版 | 隐藏全部差 177，再打开保留，停用等于无蒙版，关滤镜等于隐藏全部的结果 | 文件里的蒙版关掉差 0，再打开仍是关 |

平均的 66 是 `apply_average`（`filter_other.cpp:137`）的错：它把整块区域的 alpha 都设成平均 alpha，形状外面的透明处被涂上一层淡色。Photoshop 保留每个像素的覆盖率，只把颜色换成按 alpha 加权的平均色；修正后形状外与缓存一致（最多差 10，都在淡边上），余下的 26 是平均色本身差 0 到 10 级（我们 138,119,126，Photoshop 138,129,133）在抗锯齿边上的放大，原因没有找到。测试 `psd_average_smart_filter_recompute_matches_the_photoshop_cache`。

**填充图层重排。** 语料里 44 个文件有填充图层，`rerender.fill` 的 54 项已知失败分三类：纯色填充按我们的覆盖率重画矢量蒙版，组合路径的减去、交叉丢失（截图 `t07-rerender-subtract.png`），其余是抗锯齿边差 4–182；渐变填充没有实现“与图层对齐”（渐变铺满画布而不是按矢量蒙版的范围，截图 `t07-rerender-gradient-styles.png`）；杂色渐变不支持。另外修了一处：填充图层的 JSON 把角度、对称、菱形都报成径向（main 的 `fill_layer_args.cpp:13`、`:79`），用报出的规格重画就变成了径向；现在五种都照原样报，属性面板也给出五种。对照实验（`fill_style_ctrl.py`，同一个 Worker 按报出的样式与按径向各重画一次）：gradient-styles.psd 的角度最大差 238 → 219，对称 255 → 157，菱形超过 3 的像素 758 → 677，都还是已知失败，余下的差别来自“与图层对齐”。测试 `fill_layer_gradient_styles_round_trip_through_the_snapshot`。

### 6.112 16 位精度第二批：模糊、四种调整、向下合并、渐隐与锁定透明的填充读两张平面；建链检查；精度写进日志（`filter_deep.cpp`、`adjust.cpp`、`curve.cpp`、`layer_merge_ops.cpp`、`raster_ops.cpp`、`op_context.cpp`、`paint_ops.cpp`、`precision_chain.cpp`、`kernel_history.cpp`、`recovery.cpp`，里程碑 452）

M448 给 16 位文档里仍在高字节上按 8 位计算的算子加了声明与 8-bit 标记，[precision.md](precision.md) §4.1–§4.2 列出待修的 U1–U16。M452 修了其中四项，并把声明从“说明”变成构造期的检查。每项的误差与证据见 precision.md §4.6，整链误差见 §6.5，下面只写实现与代价。

| 项 | 做法 | 位置 |
|---|---|---|
| U3 高斯模糊、方框模糊 | 两张平面读成 Float32 预乘值，沿用 8 位路径的盒式近似（半径 < 2 时直接卷积），行内与列内的累加用 Float64，按 128 行分带，写回 `round(v · 65535)` 到两张平面 | `filter_deep.cpp` 的 `apply_separable_deep` |
| U2 渐变映射、色彩平衡、照片滤镜、替换颜色 | 读两张平面，按 Float32 计算；保留明度的两种在 Float32 上算明度再还原 | `adjust.cpp` 的 `adjust_apply` |
| U2 曲线 | 带控制点的曲线按控制点生成 4096 项 Float32 表（`curve_reproduces` 确认表与控制点一致时才用）；只有 256 项查找表的曲线照原表插值 | `curve.cpp` 的 `Spline`、`curve_lut` |
| U6 向下合并 | 16 位文档里对上层够得到的区域（上层加样式的范围）调用 `composite_region_deep`，下层带样式时连同样式一起合成；`flatten` 不变 | `layer_merge_ops.cpp` 的 `merge_down_deep` |
| U13 渐隐 | 正常模式在预乘的浮点上插值，其他模式走 `composite_region_deep` | `raster_ops.cpp` 的 `fade_raster_deep` |
| U13 锁定透明像素的填充、渐变、模糊 | `AlphaLock` 加 `deep` 标记，打开时记下两张平面的 Alpha，结束时把 16 位 Alpha 原样放回 | `op_context.cpp` 的 `with_alpha_lock_deep`，`paint_ops.cpp` |

**U3 的代价。** 4096 × 4096 RGB16 图层，半径 10，提交的墙钟时间，新旧 Worker 交替各 3 轮：92.5–97.1 ms → 105.7–116.2 ms（+14 %）。用 `sample` 采样、`tools/sample-folded.ts` 折叠（`/Volumes/dopame/offload/m452/prof/*-gauss.svg`），增加的时间分在三处：列方向的盒式累加改用 double（`box_line<double, 0>`，在非空闲样本里与旧的 float 版本占比相近，但样本更多）；日志对低字节瓦片算 SHA-256（13.7 % 对 9.0 %：低字节平面不再与高字节共用瓦片，要散列的字节翻倍）；两张平面的 memmove（11.7 % 对 7.9 %）。vmmap 的物理占用在几次提交之后是 353.7 MB → 381.6 MB，峰值 353.7 MB → 453.6 MB；采样期间的峰值 RSS 是 360 MiB → 462 MiB。多出的部分主要是低字节平面本身（4096² × 4 字节 = 64 MiB，以前与高字节共用瓦片，不占内存），加上撤销需要的旧低字节瓦片。分带的临时内存在 4096 宽、半径 10 时约 35 MB，比 8 位路径多 5 MB，只随带高与宽度增长，不随图像高度增长。

**建链检查（PC4、PC5）。** `precision_chain.cpp` 把一条路径看成若干段 `ChainStage{name, input, output, loss, source}`，从源头的位深开始逐段比较有效位数（`bits_width`：8 位与 8 位扩展为 8，U16 为 16，F32 为 24，矢量为 64）。某一段读入或写出的位数低于上游传下来的位数就是收窄：带 `loss` 的收窄记进结果，不带的在构造期报 `INTERNAL_ERROR`，错误里写第几段、哪一段。`source` 段（读 8 位参数、矢量或新图层）不读上游像素，不算收窄。`apply_operations` 在事务开始时对 16 位文档的每个 op 按参数选出路径检查一次，逐像素的循环不变。导出由 `route_export` 构造“合成 → 缩放 → 垫底 → 转 sRGB → 编码”的链，PNG、TIFF、PNM、Raw 的 16 位选路与保存报告里的降位理由都从这条链取。设计与没做的部分见 [media-kernel.md](media-kernel.md) PC4、PC5 的状态段。

**精度写进日志。** 提交记录多两个键：`precision` 是这一步的警告，`precision_state` 是这一刻仍在文档状态里生效的警告。撤销、重做与检查点记录也带 `precision_state`。恢复时取最后一条记录的 `precision_state` 作为 `Document::base_precision`，历史面板的第一行显示它。裁剪历史与清空历史把丢掉的步骤合并进同一个字段。两个键都是记录 JSON 里的普通键，M451 的 `R1 <len> <crc> <json>` 分帧与回执不变，旧日志没有这两个键，恢复为空。

**界面验证。** e2e 在编辑器目录以外的工作树（`/Volumes/dopame/offload/m452/e2e`）起 `dopame-prism-m452` 会话（`build/acdev-o42`，`ACDE_SIZE=1280x800`）。脚本用 `/rpc` 建三个 16 位文档：“Sky”是径向渐变 → 高斯模糊 r40 → 色阶 95..140 → S 形曲线；“Map”是 98..132 的灰度渐变 → 渐变映射；“Unfixed”是渐变 → 添加杂色。然后杀掉 Worker，恢复后截图，在 Sky 上做 ⌘J、⌘E 与自动色调，再恢复一次。M452 之前的 Worker 与 M452 的 Worker 各跑一遍，截图在 `/Volumes/dopame/offload/m452/shots/`（`base-*`、`final-*`）：

| 截图 | M452 之前 | M452 |
|---|---|---|
| Sky（`*-1-sky`） | 亮斑周围与左下角有一圈圈色带 | 平滑 |
| Map（`*-1-map`） | 清楚的竖条 | 平滑 |
| ⌘J、⌘E 之后（`*-3-after-auto-tone`） | 向下合并没有标记，自动色调有 8-bit | 同左；自动色调仍是 8 位，左下角又出现淡淡的环 |
| 再次恢复后的 Unfixed（`*-r2-1-unfixed`） | 第一行没有标记，状态栏没有提示 | 第一行 8-bit，状态栏“8-bit step” |
| 再次恢复后的 Sky（`*-r2-1-sky`） | 没有标记 | 第一行 8-bit（来自自动色调） |

M452 之前的向下合并也没有标记，是因为 ⌘J 复制出的两层相同，在高字节上混合的结果与低字节一致，`reconcile_low` 没有发现变化，这不说明旧路径是 16 位的。

**没做的。** 表面、动感、径向、镜头模糊，USM 锐化，自动色调与其他从直方图取参数的调整仍是 8 位（已声明）。选路仍写在算子里（`deep_layer(…)` 分支），声明只用来检查。智能滤镜堆栈整段算一条 8 位路径。重采样往返与编辑后导出两条整链没有测。

### 6.113 16 位导出链：缩放、垫底与转 sRGB 留在 16 位，回执写实际位深（`exporters.cpp`、`resample_rows.cpp`、`color_profile.cpp`、`precision_chain.cpp`、`methods/export.cpp`；页面 `exportOutcome.ts`、`exportAs.tsx`、`saveCopy.tsx`、`info.tsx`；工具 `fileProbe.ts`、`exportMatrix.ts`，里程碑 454）

PSDo 评审的 T08 指出，16 位文档缩放到 50 %、铺白底或从 Display P3 转为 sRGB 之后，PNG 写成 8 位，回执也不写实际位深。M448 以后这种降位已经写进导出报告，但三段本身仍是 8 位：`route_export` 把缩放、垫底、转换三段声明为 8 位并带损失（修改前 `precision_chain.cpp:87`、`:90`、`:93`），`exporters.cpp` 先用 8 位的 `resample_layers` 缩放（`:141-150`），垫底在 8 位上做（`:167`），转换调用 8 位的 `ColorTransform::apply_rgba`（`:182`），PNG、TIFF、PNM、Raw 只有在三段都不用时才走 16 位（`:200`、`:212`、`:228`、`:281`、`:309`）。另外回执的 `profile` 不看格式，GIF、BMP、Targa、PNM、Raw 也写了配置文件名（`:473`），文件里其实没有。各项的前后对照与读回的数据见 [precision.md](precision.md) §3.16。

| 段 | 做法 | 位置 |
|---|---|---|
| 合成 | `composite_region_deep` 的两张平面拼成 UInt16，没有改 | `exporters.cpp` 的 `composite16` |
| 缩放 | `RowResamplerF32`：源按 64 行一带、只升序读，预乘成 Float32 后先横向滤波，横向结果放在行队列里，纵向滤波按目标行取用，用完即丢；滤波核与 8 位的 `resample_axis` 相同，结果去预乘后以 Float32 交给下一段 | `resample_rows.cpp` |
| 垫底 | 在 Float32 上 `c · a + m · (1 − a)` | `exporters.cpp` 的 `deep_step` |
| 转为 sRGB | `ColorTransform16`：输入曲线是 65536 项 Float32 线性化表，三条曲线相同时共用一张；矩阵为 Float32；输出用 65535 个阈值做 16 步无分支二分，在编码域里舍入。Float32 输入时在表上线性插值。Display P3 → sRGB 两张表共 512 KiB | `color_profile.cpp` |
| 编码 | 段与段之间传 Float32，写入前取整一次，按大端打包 | `exporters.cpp` 的 `deep_rows` |
| 选路 | 三段改为 `U16 → U16`、不带损失；编码段按格式的位数（`format_channel_bits`）选 U16 或 U8，8 位格式带“the format holds 8” | `precision_chain.cpp`、`exporters.cpp` |
| 回执 | `written`：每通道位深、通道、嵌入的配置文件、转换的来源；`profile` 只在 PNG、TIFF、JPEG、PSD、PSB 时写 | `exporters.hpp`、`methods/export.cpp` |

起初每段输出都取整到 UInt16，三段连用时误差叠加到 3.95 LSB16（转换在饱和色附近的斜率很大，把上一段的舍入放大）。改为段间传 Float32 以后，`precision_export_resize_matte_and_convert_match_float64` 在 96 × 64 噪声图的 8 种组合上对 float64 参考最大 0.507 LSB16。

**页面。** `model/exportOutcome.ts` 由格式、文档位深、配置文件与两个勾选项算出将要写出的位深与配置文件，Export As 的预览下方与 Save a Copy 的说明上方各显示一行，降位时用警告色。导出完成的通知与 `[export] wrote` 日志写回执里的实际值。Info 面板在 16 位文档里读 1 × 1 的两张平面，显示 0–65535 的值，Doc 行写出模式、位深与配置文件。

**读回工具。** `tools/lib/fileProbe.ts` 自己解析 PNG（inflate 与反滤波）、TIFF 的 IFD、PNM 与 PAM、JPEG 的 SOF 与 APP2、GIF、BMP、Targa、PSD 的 1039 资源和 Raw，返回文件头位深、通道、ICC 的位置与 `desc`、其他颜色块和样本。`tools/lib/exportMatrix.ts` 用它对 RGB 与灰度、8 与 16 位、10 种格式、5 种操作做 184 次导出，再对 PNG 与 TIFF 按 ICC 里的矩阵与曲线算 float64 参考，比较误差与色阶。`bun run check` 的 op 表一步运行它，有不一致或 precision.md 的表过时就失败，全程约 2.6 s。

**代价。** 4096 × 4096、5 个图层的文档，`editor-bench --export-deep`（10 线程，O43 的客体机构建同时在跑，负载 3–8，中位数）：

| 操作 | 8 位文档 | 16 位文档 | 16 位文件 |
|---|---|---|---|
| 原尺寸 | 266 ms | 471 ms | 41 MiB |
| 缩放 50 % | 116 ms | 271 ms | 22 MiB |
| 铺白底 | 262 ms | 445 ms | 41 MiB |
| P3 转 sRGB | 340 ms | 690 ms | 67 MiB |
| 三项同时 | 124 ms | 344 ms | 21 MiB |

负载约 6.5 时重跑一遍，两列都慢到 1.5–2 倍，比例相近。用 `sample` 采样 16 位“三项同时”并用 `tools/sample-folded.ts` 折叠（`/Volumes/dopame/offload/m454/prof/export16-all.svg`）：44 % 是线程池等待，29.5 % 在 zlib，`ColorTransform16` 8.2 %，合成约 9 %，`RowResamplerF32` 约 2.4 %。只转换不缩放时 zlib 占 44 %、`ColorTransform16` 13.6 %：sRGB 的 16 位样本比 P3 的更不规则，文件从 41 MiB 涨到 67 MiB，压缩时间随之增加。所以 16 位导出的时间主要在 PNG 的压缩，三段新算法本身不是瓶颈。

**内存。** `vmmap` 的峰值物理占用：8 位原尺寸 252 MB、三项同时 303 MB，16 位原尺寸 253 MB、缩放 277 MB、转换 293 MB、三项同时 277 MB。缩放最初是 419 MB：PNG 编码器一次要大约 1000 行的带，缩放器按带分配，持有的 Float32 行随之变多；改为不管编码器要多少行，都以 64 行为一步向缩放器取，峰值降到 277 MB。缩放器持有的内存只与宽度和滤波核有关，不随图像高度增长（`resample_float32_rows_match_the_tile_resampler_and_read_in_order` 检查上限）。

**界面验证。** e2e 在编辑器目录以外的副本（`/Volumes/dopame/offload/m454/e2e`）起 `dopame-prism-m454` 会话（`build/acdev-o42`，`ACDE_SIZE=1280x800`），运行 `e2e/export-depth.ts`：用 Worker 生成 1200 × 800 的 16 位 Display P3 渐变 PNG，打开后看 Info 面板，再走 Export As（PNG 与 JPG）、Export As JPEG 的预检、Save a Copy（PSD 与 JPEG）、Quick Export，最后打开导出的 16 位 P3 文件与原图并排。截图在 `/Volumes/dopame/offload/m454/shots/`：

| 截图 | 看到的 |
|---|---|
| `1-original-info`、`5-reopened-info`、`6-side-by-side` | 两个文档的 Info 面板同一点都是 R 19021、G 27514、B 28584，“16-bit (0–65535)”，Doc 行 “RGB/16 · Display P3” |
| `2-export-as-png` | 预览下写“16 bits per channel · Display P3 converted to sRGB · sRGB IEC61966-2.1 embedded” |
| `3-export-as-jpg` | 同一行变成警告色：“8 bits per channel (the document has 16; the format holds 8)” |
| `4-precheck-jpeg` | 写入之前的 JPEG Compatibility 对话框列出“16 bits per channel saved as 8 (the format holds 8)”，下方“Nothing has been written yet” |
| `7-save-copy-jpeg` | Save a Copy 选 JPEG 时，说明上方的警告色一行 |

第一次截图时 Export As 预览下的两行文字按很窄的宽度折行，盖到了对话框外。DOM 量到的盒子宽 260 px 而且位置正确，是运行时在 flex 列里给收缩到内容宽度的 `span` 排字时用了过窄的宽度；改成固定 260 px 宽的块元素后正常。Export As JPEG 的保存面板在预检之前就建了一个 0 字节的文件，取消后它仍在（运行时的 `showSaveFilePicker` 行为，内容没有写入）。

**没做的。** “转换为配置文件”（U11，`image.convert_profile`）仍是 8 位；批量导出（图层、画板、图层复合、图像处理器）写文件之前没有预检（M456 补上，§6.115）；导出用的转换是矩阵加曲线的相对比色，超出色域的值裁剪，不做黑点补偿。

### 6.114 日志的止损：启动不再删文件，丢弃按指纹，损坏与留下的文件显示在页面上，丢失的编辑原样重发（`journal.cpp`、`recovery.cpp`、`persistence.cpp`、`receipts.cpp`、`service.cpp`、`methods/journal.cpp`、`durable.cpp`；页面 `queue.ts`、`lostCommit.ts`、`journalHealth.ts`、`recovery.ts`、`documents.tsx`；测试 `durable_ledger.cpp`、`test_power_loss.cpp`，里程碑 455）

M451 之后的独立评审（`/Volumes/dopame/offload/gpt-r1/m451-review.md`）列出 17 处持久性缺陷，修法设计在 `/Volumes/dopame/offload/gpt-d1/m455-design.md`。设计把修复分成三批：止损（P0）、换盘上格式（清单、内部 UUID、隔离、按类型校验、别名）、请求键契约（预留、规范摘要、逐字节重发）。M455 做止损和几处小修，第二批归 M457，第三批归 M458。止损的原则是任何可能有效的文件都不删、不截，留下来并告诉用户；能修的小缺陷顺手修掉，修不完的写明交给哪个里程碑。

**各项的结果。** “已修”指缺陷的场景现在得到正确结果；“止损”指不再丢数据，但契约要等后续里程碑才完整。位置写函数名，因为行号会随后续修改移动。

| # | 缺陷 | 结果 | 做法 | 位置 |
|---|---|---|---|---|
| 1 | 旧的丢弃记录在 id 复用后删掉新文档 | 已修 | 丢弃记录带 `journal_sha256`（基 WAL 的 SHA-256），启动补做删除时只有指纹相同才删，不同或没有指纹就留下并报告；请求日志里出现过的 id 和只剩包的名字也计入 id 预留 | `recovery.cpp`（`finish_discard`、`reserve_ids`） |
| 2 | 中断的新建留下的包污染重试 | 止损，余下归 M457 | 只有包的名字也预留 id，不会被下一个新建接着追加；带尝试号的独立文件名和 O_APPEND 之后的坏字节归 M457 | `recovery.cpp`（`reserve_ids`） |
| 3 | 末帧损坏时启动把完好的段当孤儿删掉 | 已修（止损） | 启动不再删孤立的段与包；末帧坏了而 `next` 可能在其中时，扫描同前缀的段：名字里的版本等于停下的版本的恰好一个、首条记录是下一个版本，就接上它，否则按中段损坏报告并列出这些段；接上的段只用于恢复，丢弃时不删 | `recovery.cpp`（`place_successor`、`removable_files`、`report_kept`） |
| 3 | 链接回滚结果不明时删掉后继 | 已修 | `link` 只有回滚确定成功（`settled()`）时才删后继，否则留下并记日志 | `journal.cpp`（`Journal::link`） |
| 4 | 请求日志撕裂的拒绝挡住后面已同步的丢弃 | 已修 | 读请求日志时越过坏的一段，从下一个完整帧接着读，并把日志标为 `damaged`；尾部未完成的记录在追加之前截掉（截不掉标 `unsealed`）；追加失败后、或启动时没能截掉时，下一次追加之前先截回到上一个完好的末尾，截不回就不追加；截掉的字节先存成 `requests.log.cut-<offset>` | `recovery.cpp`（`load_receipts`）、`journal.cpp`（`append_request`、`seal_requests`） |
| 5 | 首条记录写入结果不明时请求键没有预留 | 归 M458 | 预留记录（`Reserved(key, …)`）是 M458 的内容 | — |
| 6 | 检查点可能丢掉窗口里的持久回执 | 归 M458 | 提交前准备发布、同步后不再抛出是 M458 的内容 | — |
| 7 | 回执窗口过期后无版本守护的方法会重复执行 | 归 M458 | 永久的最小印记是 M458 的内容 | — |
| 8 | 整条记录的 `numbers_fit_int` 丢掉有效记录 | 已修 | 去掉整条检查，只在回放要转换成整数的字段上检查范围：快照与画布的宽高和位深、各处瓦片的 `tx`、`ty`，蒙版的 `default`，选区的 `generation`；超出 int 的整数不再被截断 | `recovery.cpp`（`fits_int`、`converted_numbers_fit`） |
| 9 | 第一次使用时新建的 `journal/` 目录没有同步父目录 | 已修 | `make_dirs` 对路径上的每一层都同步它的父目录：新建的一层同步失败就失败，已有的一层只容忍无权限、只读和不支持，所以上一次建了一半的路径在重试时也会补上同步；`ensure_directory` 每个 Journal 只做一次，失败时抛出确定的 `JournalFailure` | `journal.cpp`（`make_dirs`、`ensure_directory`） |
| 10 | 页面重发时丢了 `channel`，租约支撑的 Place 也被重发 | 止损，逐字节重发归 M458 | 页面记下当初构造好的事务对象，只换 `document_id`，键与 `expected_revision` 不变；操作参数里有 `asset_id` 的事务不重发，通知里说明 | `queue.ts`（`commit`、`#retry`）、`lostCommit.ts`（`leaseBacked`） |
| 11 | 请求目标与结果所有者混在一起 | 归 M458 | — | — |
| 12 | 恢复别名丢失，冷重试再次恢复 | 归 M457 | — | — |
| 13 | 摘要有结构碰撞，资产身份用错 | 归 M458 | — | — |
| 14 | 失败的文件操作被报告为已落定 | 已修 | 拒绝的追加只有 ftruncate 与 fsync 都成功才算落定；unlink、rename、目录同步的结果都检查，删除返回失败的文件名；丢弃删不掉基 WAL 时回复不是成功，回执也不进索引，同一个键重试会再删一次；请求日志改写用唯一的 O_EXCL 临时文件并检查目录同步，请求日志有损坏时不改写 | `journal.cpp`（`append_request`、`rewrite_requests`、`remove`、`rename`）、`recovery.cpp`（`discard`、`finish_discard`） |
| 15 | 坏记录先改了一部分再停下，未知结果当作已提交 | 已修 | 记录的版本必须是非负整数，否则回放在它之前停下；回执的 `outcome` 是严格枚举，未知值和负版本都不当回执 | `recovery.cpp`（`whole_number`）、`receipts.cpp`（`outcome_from_json`） |
| 16 | 取消排队的作业时在调度线程上计算资产摘要 | 已修 | 拒绝只读信封（`request_id`、`trace`、`method`），不再计算载荷摘要 | `service.cpp`（`read_envelope`、`refuse`） |
| 17 | 排在丢失编辑后面的编辑不声不响地消失，`in_progress` 被当成终态 | 已修 | 队列记下 Worker 退出后每一个没有落定的编辑，发出的和没发出的分开；`in_progress` 时每 250 ms 再问一次，最多 20 次；通知逐条写出结果；交接前先等旧队列里排着的提交都失败 | `queue.ts`（`commit`、`settleLost`）、`lostCommit.ts`（`settleLostCommit`） |

**启动时不再删文件。** M446 起启动会删掉没有日志引用的段与段包、只有包没有 WAL 的包和中断的检查点留下的 `.tmp`，评审 #3 说明了“没有引用”可能只是引用所在的帧坏了。现在这一步不删任何东西，`report_kept` 把这些文件连同字节数放进 `JournalHealth.kept`，有日志损坏时在 stderr 上加一句“它们可能仍属于某个日志”。删除只发生在关闭、丢弃和检查点安装之后退役旧段这三处，都是确知文件属于谁的时候。

**丢弃按指纹。** M451 的丢弃记录只有 `from: <journal_id>`。id 从最大的现有日志往后编号，日志删光以后编号会从头开始，于是旧的丢弃记录会在重启时删掉后来复用同一个 id 的新文档（#1）。现在 `journal.discard` 先算基 WAL 的 SHA-256，写进记录的 `journal_sha256`，再删文件。启动时补做删除的条件从“名字还在”改为“名字还在而且指纹相同”。M451 写的没有指纹的记录一律不执行，这个日志留下，`health.undiscarded` 列出它。id 预留也补上了两处：请求日志里任何一行的 `from` 与 `document_id`，以及目录里任何文件名的前导 id（包括只剩 `.pack` 的）。M457 换成内部 UUID 以后 id 不再复用，指纹仍可留作第二道校验。

**放置末帧之后的段。** 基 WAL 或某个段的最后一帧是链接记录，它坏了以后回放停在它之前，`next` 为空。以前这时链到此为止，后面的段成了孤儿。现在回放停下而没有 `next` 时，`place_successor` 在目录里找候选：名字是 `<id>-<rev>-<n>.seg`、前缀是这个链用过的 id、版本不小于停下的版本、至少有一个完整的帧。名字里的版本等于停下的版本的候选恰好一个、它的首条记录是下一个版本时才接上（`Chain.placed`），这是轮换的写法唯一能产生的形状；版本更大的候选是它之后的段，沿真正的链接走到，走不到的作为留下的文件报告。其他情况把日志标为中段损坏，`JournalCorrupt` 的消息和 `journal.list` 的 `damaged.later_segments` 都列出这些段，恢复截断时不碰它们。接上的段是推断出来的，只用于恢复：丢弃这个日志时 `removable_files` 不删它和它后面的段，它们留下并被报告。

**截断之前留副本。** 恢复截断任何文件之前，`truncate` 先把 WAL 与瓦片包被截掉的部分各复制到 `<file>.cut-<offset>` 并同步，名字已被占用时加时间戳与序号，复制失败就不截；启动时封请求日志的尾巴也一样。坏的瓦片包条目之后的完好条目因此不会随截断丢掉。`.cut-` 文件不会被删，`journal.list` 的 `health.kept_files` 列出它们。残尾（进程在写一半时被杀）也留副本，代价是这类文件一直留着并在每次启动时报告，清理工具归 M457。

**启动前滚不覆盖文件。** 恢复记录写完、改名之前被杀时，启动会补做改名。目标名字的瓦片包已经在时（M451 以前“只剩包”的新建会留下这种包），以前 `rename` 会覆盖它；现在前滚遇到目标名字已有文件就不改名，两边都留下并记日志，`Journal::rename` 本身也拒绝覆盖。

**页面上看得到。** `journal.list` 的回复多了 `health: {status, kept_files: [{name, bytes}], kept_bytes, undiscarded, remove_failed, read_only, request_log}`，`damaged` 多了 `last_good_revision` 与可选的 `later_segments`。页面启动时，Recover Documents 对话框在损坏的日志下面写““X” stopped at step N. Later edits may still exist; original recovery files were kept.”，对话框底部和状态栏写 `healthText` 的说明（例如留下了几个文件、多大），同时弹出通知。选 Recover 时损坏的日志带 `truncate_corrupt: true` 恢复，恢复后再通知一次停在哪一步。Worker 中途重启时的恢复通知也带上这两种说明。

**丢失的编辑。** M451 的页面只记下 Worker 退出时正在执行的那一次提交，重发时按标签和操作重新构造事务，`channel`、合并标志都丢了（#10），排在后面的提交被 `DocumentClosed` 吞掉（#17）。现在 `CommitQueue` 在发送失败且判定是 Worker 退出（`worker exited`，或这个文档的 `NOT_FOUND`）时，把当初构造好的事务对象连同二进制部分记进 `#lost`；Worker 已经丢失以后才轮到的提交记为没有发出（`transaction: null`）。预览不记，因为预览会在恢复后的对话框里重新生成。新会话的 `settleLost` 先等旧队列里排着的提交都结束（最多 5 秒），再取出 `#lost`，这样回复晚到的编辑也在其中，然后逐条处理：

| 状态 | 结果 | 通知里的写法 |
|---|---|---|
| 没有发出 | 不发 | “X” was waiting and was not applied; do it again |
| `committed` | 恢复出的版本已经包含它 | “X” was kept |
| `in_progress` | 每 250 ms 再问，最多 20 次，仍在进行就停 | “X” could not be confirmed; check the image before going on |
| `unknown`，参数里有 `asset_id` | 不发，租约已随 Worker 消失 | “X” was not applied again because the file it used is no longer available; do it again |
| `unknown` | 同一个事务、同一个键、同一个 `expected_revision`，只把 `document_id` 换成恢复后的 id | “X” was applied again，被拒绝时 “X” was not applied |
| `rejected` | 不发 | “X” was not applied |
| 查询或重发失败 | 不发 | “X” may not have been applied; check the image before going on |

从启动时的 Recover Documents 恢复出的文档现在标为已修改，关闭时会问是否保存；以前它被当作已保存，不问就关闭并删掉日志。恢复出的文档在页面加载失败时只断开，不再发 `document.close` 删日志。重发的是同一个 JavaScript 对象，不是同样的字节：M458 要求页面保存序列化后的载荷与不可变的 Blob，Place 与打开从第一次就发内容地址，这里没有做。

**断电测试的框架。** `editor_fault_points` 原来只有 `_exit` 一种杀法，它模拟进程被杀，页缓存还在，所以测不到没有同步的目录项（#9）。新加的断电模式由三部分组成，都只编译进 `editor_tests`。

| 部分 | 做法 | 位置 |
|---|---|---|
| 屏障钩子 | `sync_file` 成功以后调用 `EDITOR_FAULT_BARRIER(fd)`，发布构建里是空宏；文件和目录走同一个入口 | `fault.hpp`、`durable.cpp` |
| 持久账本 | `DurableLedger` 在每个屏障上按 inode 记一份快照：文件记下当时的全部字节，目录记下名字 → inode 的边；路径由 macOS 的 `F_GETPATH` 或 Linux 的 `/proc/self/fd` 得到；账本放在父进程能读的临时目录里，`fork` 出的子进程写入 | `tests/support/durable_ledger.cpp` |
| 断电后的目录树 | 子进程在杀死点 `_exit(86)` 以后，`materialise` 从持久的根出发，只沿持久的目录边走，每个文件取它最后一次屏障时的字节，建出一棵新树；重启在这棵树上进行 | 同上，`journal_stack.hpp` 的 `PowerCut` |
| 注入失败 | `requests.mid_write`（请求日志写一半）、`requests.fsync`、`requests.rollback`、`requests.temp`、`requests.renamed`、`journal.unlink`、`remove.dir_sync`、`dir.parent`、`digest.asset` 几个新点，`Fail` 模式让对应的系统调用返回失败 | `journal.cpp`、`service.cpp` |

测试的 Journal、Kernel 与 Service 由 `journal_stack.hpp` 按测试上下文构造，账本也挂在那里，没有新的全局状态，生产代码里只有空宏。每个用到杀死点的测试都检查子进程的退出码是 86，否则报“杀死点没有走到”而失败。

**测试。** 新加 `test_power_loss.cpp` 的 18 个测试和 `test_durable_ledger.cpp` 的 2 个账本自检，改写 `test_journal_durability.cpp` 的两个清理测试和 `test_kill_points.cpp` 的临时文件断言，原生测试从 874 个到 894 个，页面加 `queue.test.ts` 5 个、`journalHealth.test.ts` 4 个，`lostCommit.test.ts` 改写。下表前 15 行的“修之前”是把测试放在只有测试钩子、没有修复的代码上（`0330dc79`）跑的结果，记录在 `/Volumes/dopame/offload/m455/before-native.txt` 与 `before-page.txt`；最后 5 行是独立评审之后加的，“修之前”是把评审后的几处修改临时撤回再跑的结果。

| 测试 | 对应 | 修之前 |
|---|---|---|
| `power_loss_keeps_a_document_created_in_a_fresh_data_directory` | #9 | 失败：断电后 `journal/` 不在，文档没了 |
| `power_loss_after_each_commit_kill_point_applies_the_commit_once`（6 个杀死点，断电模式） | 恰好一次 | 失败：同样因为 #9 |
| `a_discard_does_not_delete_a_later_document_after_two_restarts` | #1 | 失败：第二次重启删掉了复用 D1 的新文档 |
| `a_discard_record_that_cannot_name_its_file_keeps_the_journal` | #1 | 失败 |
| `a_pack_without_a_log_reserves_its_document_id` | #1、#2 | 失败 |
| `a_damaged_final_link_follows_the_segment_that_holds_later_commits` | #3 | 失败：段被删，后来的提交丢失 |
| `a_damaged_checkpoint_keeps_its_segments_and_says_so` | #3 | 失败 |
| `a_link_whose_rollback_fails_keeps_its_successor`（`wal.fsync` 加 `wal.rollback`） | #3 | 失败 |
| `a_torn_rejection_does_not_hide_a_later_discard` | #4 | 失败 |
| `opaque_comp_numbers_do_not_drop_the_record` | #8 | 失败 |
| `a_negative_record_revision_or_unknown_outcome_is_not_a_receipt` | #15 | 失败 |
| `a_negative_revision_in_a_record_stops_replay_before_it` | #15 | 失败 |
| `a_discard_whose_files_cannot_be_removed_is_not_reported_as_done` | #14 | 失败 |
| `refusing_a_waiting_request_reads_only_its_envelope` | #16 | 失败：`digest.asset` 走到 1 次 |
| `startup_keeps_and_reports_temporaries_and_unreferenced_segments` | P0 | 失败 |
| `journal_keeps_and_reports_*`（2 个，改写） | P0 | 失败 |
| `kill_points_*`（2 个，改断言） | P0 | 失败：`.tmp` 被删、没有 `health` |
| 页面 `queue.test.ts`：红色通道填充原样重发、Place 不重发、两个排队的编辑、`in_progress` 等待 | #10、#17 | 4 个都失败，第一个是 `channel` 为 `undefined` |
| `power_loss_keeps_a_document_after_a_failed_first_create_in_nested_new_folders` | #9（评审 R6） | 失败：重试时已有的上层目录没有补同步 |
| `a_damaged_final_link_is_followed_past_later_segments_but_not_deleted_on_discard` | #3（评审 R2） | 失败：更晚的段被当成竞争者，日志被判为损坏 |
| `finishing_a_recovery_at_startup_does_not_replace_a_pack_already_there` | 评审 R1 | 失败：已有的包被覆盖 |
| 页面 `queue.test.ts`：回复晚到的编辑在交接时仍被报告 | #17（评审 R8） | 失败：只报告了第一个 |
| `a_torn_rejection_does_not_hide_a_later_discard`、`a_discard_whose_files_cannot_be_removed_is_not_reported_as_done`（加断言） | 评审 R4、R5 | 失败：封尾没有留副本；删不掉时回执已进索引 |

**提交延迟。** 提交路径上的追加、存储和分帧没有改，变的是启动、删除和请求日志。`editor-bench --commit-latency --iterations 4` 对修之前（`d07bd6cb`）与修之后的 Worker 各跑 3 轮，交替进行，负载 2.6–4.5，下表是 3 轮的中位数（ms，P50 / P95 / P99）。

| 场景 | 修之前 | 修之后 |
|---|---|---|
| 8 位笔画 | 24.0 / 109.8 / 240.2 | 23.5 / 129.8 / 260.8 |
| 8 位笔画，不触发压缩 | 21.7 / 41.7 / 47.1 | 17.1 / 40.7 / 50.9 |
| 8 位填充 | 8.7 / 23.8 / 42.7 | 11.7 / 26.9 / 40.6 |
| 8 位调整 | 314.9 / 460.0 / 486.7 | 367.9 / 500.4 / 547.3 |
| 8 位粘贴 | 238.0 / 312.9 / 584.6 | 215.5 / 345.2 / 454.3 |
| 16 位笔画 | 19.3 / 62.3 / 161.2 | 20.0 / 79.3 / 151.4 |
| 16 位填充 | 15.1 / 35.0 / 41.4 | 10.7 / 30.5 / 31.7 |
| 16 位调整 | 523.9 / 893.2 / 896.3 | 489.4 / 735.6 / 886.4 |

两边互有快慢，差别方向不一致，同一版本相邻两轮的差别也有这么大，所以没有可归因于代码的变化；提交路径没动，没有做火焰图。原始输出在 `/Volumes/dopame/offload/m455/lat/latency.txt`。

**界面验证。** 在编辑器目录以外的工作树起 `dopame-prism-m455` 会话（`build/acdev-o44`，`ACDE_SIZE=1280x800`），运行新的 `e2e/journal-recovery.ts`。脚本在页面里替换 `fetch`，把下一个 `edit.commit` 扣住，用 `SIGSTOP` 停住 Worker 以后放行，再 `kill -9`，这样请求一定在 Worker 处理之前丢失。截图在 `/Volumes/dopame/offload/m455/shots/`。

| 截图 | 看到的 |
|---|---|
| `lost-red-fill` | 选中红色通道（⌘3）后 Fill with Foreground（黑色），Worker 被杀；通知“Recovered “Untitled-1” at revision 0 (“Fill” was applied again)”，画面是青色，`layer.read` 读回 (0, 255, 255, 255)，只有红色变了 |
| `lost-place-embedded` | Place Embedded 一张 4096² 的 PNG，提交在途时 Worker 被杀；通知写“Place Embedded” was not applied again because the file it used is no longer available; do it again，图层数不变 |
| `damaged-1-dialog` | 停掉会话，把一个 5 条记录的 WAL 的第 3 条翻转一位，再放一个 `.tmp`，重启；Recover Documents 在这个文档下写“stopped at step 1. Later edits may still exist; original recovery files were kept.”，底部和状态栏写“1 recovery file that no open or listed document uses was kept (4 KiB).”，同时有通知 |
| `damaged-2-recovered` | 按 Recover 后两个文档都打开，通知写“Untitled-2” stopped at step 1 |

第一次截图时留下的文件大小写成“0.0 MiB”，改为 1 MiB 以下按 KiB 显示；对话框里是“step”，损坏说明原来写“revision”，统一成“step”；健康说明原来只在 3 秒的通知里，对话框开着时容易错过，改为也写进对话框。长通知在状态栏里折成两行、第二行被裁掉，是状态栏原有的布局，这里没有改。

**独立评审。** 提交之前请 gpt-6.2-sol（effort max）只读地评审了改动，它列出 9 处问题和一组测试缺口。每一处都对照代码核实过，结论如下。

| 编号 | 评审说的 | 核实 | 处理 |
|---|---|---|---|
| R1 | 启动前滚会用 `rename` 覆盖目标名字已有的瓦片包 | 成立，只在 M451 以前留下的“只剩包”时出现 | 已修：前滚与 `Journal::rename` 遇到已有文件都不改名，两边留下；改名后的目录同步失败只记日志这一点不改，因为恢复记录是提交点，下次启动会重做改名 |
| R2 | 推断出来的后继会成为删除的依据；更晚的段被当成竞争者 | 两点都成立 | 已修：只比较版本等于停下版本的候选；推断出来的段不随丢弃删除。用自描述的头核对归属归 M457 |
| R3 | 恢复会不留副本地截掉完整但坏的末帧，截瓦片包会丢掉坏条目之后的完好条目，`.cut-` 名字固定，重试会失败 | 成立 | 已修：每次截断都先给 WAL 与瓦片包留副本，名字被占用时换名。Worker 重启时页面自动带 `truncate_corrupt` 恢复这一点不改，因为原来的字节都留着并告诉了用户；分清“写了一半”与“写完但坏了”归 M457 |
| R4 | 启动时封尾失败不挡住后面的追加；改写会丢掉跳过的坏字节 | 成立 | 已修：封尾失败时记下要截回的位置，下次追加先截回，截不回就不追加；封尾前留副本；请求日志有损坏时不改写 |
| R5 | 删除没做完的丢弃仍以“已丢弃”进回执索引 | 成立 | 已修：基 WAL 还在时回执不进索引，同一个键重试会再删一次。没有指纹或指纹不同的旧丢弃仍进索引，因为重新执行它可能删掉新文档；迁移归 M457 |
| R6 | 嵌套的新目录在重试时缺少上层的同步 | 成立 | 已修：路径上每一层都同步父目录 |
| R7 | 文字对象里的浮点数仍会让记录被丢掉；超出 int 的画布宽度会被截断成小数值 | 成立 | 已修：只在要转换的字段上检查范围。记录在类型错误前已经改了一部分状态这一点归 M457 的按类型校验 |
| R8 | 回复晚到的编辑在交接后才进 `#lost`，没人处理；重发的是可变的原对象 | 前一点成立，后一点属实 | 前一点已修（交接前等旧队列，最多 5 秒）；保存不可变的字节归 M458。由别的文档触发恢复时排队的提交：核对后它们发到新 Worker 会得到这个文档的 `NOT_FOUND`，照样被记下，不成立 |
| R9 | 恢复出的文档被当作已保存，关闭时不问就删日志；加载失败时也发 `document.close` | 成立，M455 之前就有 | 已修：从对话框恢复的文档标为已修改，加载失败时只断开 |
| 测试 | 断电测试对版本的断言太宽；封尾、删除失败后重试、交接竞争没有测；账本按 inode 记，inode 复用时可能张冠李戴 | 前几点成立；inode 复用在这些测试里不会发生 | 断言按杀死点改为确定的版本；补了上面 5 行测试。账本加代号、改名与丢弃边界的断电行归后续 |

**没做的。** 归 M457：带版本的清单与内部 UUID、按代与尝试号命名的文件、逻辑隔离、按类型校验整条记录再改状态、持久的恢复别名、留下的文件的清理工具。归 M458：请求键预留与在途表的不确定状态、提交前准备发布、永久印记、规范摘要与资产身份、页面保存序列化字节与 Blob 并逐字节重发、Place 与打开发内容地址。另外，设计里的测试矩阵只做了上表这部分：4096 / 8192 / 8193 行的请求日志边界、打开与复制的首包杀死点、启动前滚中被杀、分配失败与 TSan 都没有做。

### 6.115 16 位导出链的评审修正：放大的带缝、Float64 累加、隐含白底、线性段与配置文件、Raw 单遍、回执（`resample_rows.cpp`、`resize.cpp`、`color_profile.cpp`、`exporters.cpp`、`raw_codec.cpp`、`asset_store.cpp`、`psd_document.cpp`、`png_codec.cpp`、`methods/export.cpp`；页面 `exportOutcome.ts`、`fileWrites.ts`、`frame.tsx` 与七个批量导出的对话框；工具 `exportMatrix.ts`，里程碑 456）

对 M454（§6.113）的独立评审找到 13 处问题，本节逐项修正。数值的前后对照见 [precision.md](precision.md) §3.16，垫底的含义见 precision.md §3.11 表后的一段。

| 问题 | 原因 | 做法 | 位置 |
|---|---|---|---|
| 放大时中止 | 双三次核在边缘裁掉零权重，相邻目标行的起点可能后退一行；行队列按“起点单调”丢弃旧行，16 位 PNG 16200 × 3 放大到 16200 × 257 时在带缝处报 “rows went backwards” | 构造时从下往上取起点的后缀最小值（`keep_from_`），只丢弃之后所有目标行都不再用的源行 | `resample_rows.cpp` 的构造函数与 `read` |
| 低透明度的颜色相消 | Float32 累加正负权重，alpha 很小时颜色和 alpha 的相对误差被去预乘放大，4 × 1 缩到 3 × 1 到 1.000 LSB16 | 预乘、横向与纵向累加都用 Float64；抽头改由 `resample_taps` 以 double 给出，8 位的 `resample_axis` 由它换成 float，结果逐位不变 | `resize.cpp` 的 `resample_taps`、`resample_rows.cpp` |
| 垫底前清零 | 去预乘时把 alpha < 0.5/65535 的像素整个清零，垫底以后只剩垫底色 | 输出分直通（`Output::Straight`，写 alpha 的格式，仍清零）与预乘（`Output::Premultiplied`，有垫底时，不清零，颜色按真实覆盖率参与垫底） | `resample_rows.hpp`、`exporters.cpp` |
| 纵向大幅缩小占内存 | 每个源行保留一份横向结果，1 × 16384 缩到 16384 × 1 约 4 GiB | 源高度超过目标高度两倍时改为按目标行累加：每带 32 个源行横向滤波后加到打开的目标行上，目标行读出即释放；缩放器持有的缓冲峰值 16.5 MiB（不含每个任务的临时行与编码器）。读取必须连续，跳行会先排进全部源行，现在直接拒绝 | `resample_rows.cpp` 的 `scatter_to` |
| 平面 Raw 重读源 | 编码器按通道各走一遍，每遍从头读合成，缩放器只允许读一次 | 编码器按带读一次源，交错与平面都按位置写（`RawWriter(offset, data, size)`），输出资产支持 `pwrite`；写入一直按顺序时摘要边写边算，出现乱序才在关闭时重读文件算摘要 | `raw_codec.cpp`、`asset_store.cpp` 的 `write_output_at` |
| PBM、PGM、PPM、Raw 的白底 | 编码器在转换与取整之后才压白，透明处先转换的颜色已裁出色域 | 白底在导出器里与显式垫底同一步；写 PGM 或灰度文档的 Raw 时转换输出不取整的编码值，算灰度后取整一次（灰度文档垫彩色底时以前 Raw 差 0.970，PGM 只取红色）；报告按实际垫底色写“flattened over white”或“over the matte color” | `exporters.cpp` 的 `flattens`、`gray_out` |
| 曲线被插值抹平 | 65536 项表在 sRGB 曲线线性段与幂段交界处线性插值，小数输入最大 1.114 LSB16；γ 0.5、表节点、type 1 偏移与 type 3 跳变落在格内时误差到 29656 | 构造时逐格比较格中点的插值与曲线，偏差超过相对 1e-7 的格标为“按曲线算”；灰度需要小数输出时，标出的输出格二分求逆（48 步），其余格在阈值间插值；整数输出仍用阈值二分 | `color_profile.cpp` 的 `Curve16`、`linear_in`、`encode_unit` |
| 矩阵在 Float32 里相消 | Display P3 像素 `[29263, 62964, 58412]` 的红色参考 141.484，Float32 矩阵算到阈值之上，写 142（0.516） | 线性化表、矩阵与阈值都改为 Float64；表从 512 KiB 变为 1 MiB 加 128 KiB 标记 | `color_profile.cpp` |
| 近似 sRGB 被改名 | 判断“是 sRGB”用显示用的 5e-4 容差，差一点的配置文件不转换却写成 sRGB | 导出与 8 位的导出转换都用逐项相同（`exact_color`、`ColorMatch::Exact`），显示仍用容差 | `color_profile.cpp`、`exporters.cpp` |
| 坏曲线 | ICC 的曲线可以是 NaN、无穷（包括 double 有限、Float32 溢出的 type 1 γ 256）或下降，阈值二分的前提不成立 | 解析时查表的每个节点、参数曲线的 65536 个点，要求 Float32 有限、下降不超过 1e-4（接点处 s15 舍入的微小下降仍接受，以前接受过的配置文件不因此在恢复时丢掉标签），拒绝时报 “tone curves that are not finite and increasing are not supported” | `color_profile.cpp` 的 `well_behaved` |
| 回执与文件不符 | PSD 的 `embed_profile: false` 仍写 1039，报告也写配置文件保留；JPEG 的 ICC 超过 255 段时没写进去但回执写了；Raw 带 Alpha 通道时回执写 “RGB” | PSD 按选项去掉 1039 并告诉导出器写没写；`jpeg_with_icc` 返回是否写入，没写入时报告加一行；Raw 写 “RGB + N alpha”；回执的配置文件只在确实写入时给出 | `psd_document.cpp` 的 `keep_profile`、`png_codec.cpp`、`exporters.cpp` |
| 旧的 PNG 导出 | `document.export_png` 写 8 位、不嵌配置文件，回执不说 | 回执加 `written`，16 位或非 sRGB 文档加 `export_report` 的降位与未嵌入两行 | `methods/export.cpp` |
| 批量导出不声明 | 批处理、图层导出到文件等七处写 8 位格式时既不预告也不记录 | 对话框运行前显示一行（`bulkOutcome`），每个文件写 `[export] wrote …` 日志，完成通知写降位的文件数（`ExportLog`） | `exportOutcome.ts`、`fileWrites.ts`、`frame.tsx` 的 `OutcomeLine` |
| 界面的位深 | Bitmap 文档存 PSD 写 “8 bits per channel”；Targa 16 位写 “5 bits per channel”；Export As 的尺寸可以超过 16384；近似 sRGB 的文档导出时会转换，预告却不写 | 写 “1 bit per pixel”、Targa 写实际位数、Export As 把宽度与比例限在 16384 以内（按取整后的高度算，12000 × 12001 可到 16383）；SVG 写“矢量图层保留，其他图层嵌成 PNG”；快照加 `exact_srgb`，预告按它判断是否转换 | `exportOutcome.ts`、`exportAs.tsx`、`document.cpp` |

**测试。** 新增 19 个原生测试。在修改前的代码上失败的：放大带缝（中止）、平面 Raw、低透明度相消与亚 LSB alpha、六种格式逐样本 0.51、近似 sRGB、线性段小数输入、曲线的节点与跳变、坏曲线、纵向大幅缩小的内存、灰度的 Raw 与 PGM、回执的配置文件与 Raw 通道；JPEG ICC 是否写入与资产按位置写用到新接口，在修改前不能编译。随机测试 60 组尺寸（46 组收集、14 组累加）对照 float64 最大 0.0020 LSB16，对照 8 位的瓦片缩放器（输入取 8 位精确值）相差 ≤ 1。`test_export_precision.cpp` 里的参考缩放以前照抄了清零，现在不清零，容差从 0.6 收紧到 0.51。`bun run check` 的导出矩阵对 PNG、TIFF、PPM、PGM、PAM、Raw 逐样本要求 ≤ 0.51，并核对回执的通道、ICC 逐字节相同与尺寸。

合入前另请一个模型（gpt-6.2-sol）独立复核，它找到的 Float32 矩阵相消、其他曲线形状的插值、Float32 溢出与奇数节点、灰度文档的两次取整、PSD 报告、跳行读取与界面的近似 sRGB 都在本节修正，测试也在修正前失败；没有修的写在“没做的”里。比较参考时 alpha 现在每个像素都比，参考 alpha 低于半个 LSB16 时只跳过颜色。

**代价。** 4096²、5 个图层、16 位 PNG，`editor-bench --export-deep`，负载 4–6.5，两轮：转换 738 / 880 ms（修改前 690 / 774），缩放 272 / 276（238 / 348），三项同时 278 / 380（316 / 346），原尺寸 428 / 592（448 / 533），差别在噪声以内。采样折叠后转换一项里 `ColorTransform16` 占 17.3 %（修改前 14.8 %），三项同时 9.3 %（7.9 %），`RowResamplerF32` 4.7 %（4.2 %），zlib 仍是最大的一块。第一版的小数输出让转换多了约 18 %，改为只在 PGM 需要时走小数路径后降到约 5 %。峰值物理占用（`/usr/bin/time -l`）：原尺寸 248.6 MB（252.0），缩放 280.4（275.3），转换 256.7（256.5），三项同时 275.1（272.9）。

**没做的。** TIFF 缩放、垫底或转换时仍整幅拼好再编码（§10.1）。16 位合成器按高字节的 alpha 求图层的有效范围，alpha 低于 256/65535 的像素不参与合成（§10.5）。JPEG、GIF、BMP、Targa 先 8 位转换再编码，没有改；Targa 16 位的报告只写 16 → 8，不写最后的 5 位量化。`trim`（Image Assets 与 SVG 总是裁切）按 8 位 alpha 求范围，alpha 低于 256/65535 的边缘会被裁掉。导出转换不做黑点补偿，超出色域裁剪。Export As 的 16384 上限也作用于 SVG，而 SVG 只改外框，本可以更大。恢复日志时遇到不支持的配置文件仍会去掉标签而不告知。批量导出的对话框接线只有模型层的单元测试和截图，没有 e2e。

### 6.116 日志盘上格式第 2 版：清单与内部 UUID、按尝试号命名、逻辑隔离、整条校验、持久别名与恢复文件清理（`journal_layout.cpp`、`journal.cpp`、`persistence.cpp`、`recovery.cpp`、`journal_replay.cpp`、`journal_restore.cpp`、`receipts.cpp`、`service.cpp`；页面 `journalHealth.ts`、`recovery.ts`、`recoveryFiles.tsx`、`documents.tsx`、`frame.tsx`；里程碑 457）

M451 的评审（`/Volumes/dopame/offload/gpt-r1/m451-review.md`）里 #2、#3 的余下部分和 #12 都出在盘上格式：文件名带公开 id，丢弃与改名只能按名字找文件，id 一旦复用旧记录就会删到新文档；损坏时截断文件，后面可能还在的编辑一起没了；恢复改名不留痕迹，冷重试找不到旧 id。M455（§6.114）先止损，本节换格式。设计见 `/Volumes/dopame/offload/gpt-d1/m455-design.md` 的“Disk-format cutover”，协议见 [protocol.md](protocol.md) §7，崩溃窗口见 [media-kernel.md](media-kernel.md) §4.4.4、§4.4.5、§4.4.7、§4.4.9。

**格式。** 每份日志有一个 32 位十六进制的内部 UUID，从不改变也不复用；`D<n>` 只是句柄。文件都由 UUID 开头，内容自己说明身份。

| 文件 | 名字 | 内容 |
|---|---|---|
| 清单 | `<uuid>.<代>.jman` | 一条 R1 帧：`format: 2`、代、`next_file`、有序的日志链（封好的带 `end`）、额外的包、`retained`、`stop`、`adopted`、`document`、`aliases` |
| 日志 | `<uuid>.<序号>.<尝试号>.jlog` | 第一条是头记录（日志、文件名、前驱、基版本、代），之后每步一条 |
| 包 | `<uuid>.<序号>.<尝试号>.jpack` | 与以前相同的按内容寻址的瓦片块 |
| 控制日志 | `requests.log` | 纪元、id 下限、退役记录与回执 |

**做法。** 每一条对应设计里的一项要求，前后两列说的是同一件事。

| 要求 | 以前（main `1813ad44`） | 现在 |
|---|---|---|
| 发布 | 改名覆盖 | O_EXCL 临时文件、`fsync`、`link` 不覆盖、目录同步；链接之后的任何失败都算结果未知 |
| 同步级别 | 一律设备级 | 新建、恢复、轮换的清单与提交同级，后台检查点设备级（设备级让 PSD 打开从 82 ms 到 174 ms，见“代价”） |
| 中断的新建 | 前滚 | 什么都不占；先删清单再删数据，重试用新的序号与尝试号 |
| 损坏 | 截断，复制 `.cut` | 不截断：损坏的日志封在最后一条完整记录之后，后面的日志、它们的包和损坏日志的包记进 `retained`；清单记 `stop` |
| 校验 | 边解码边改状态 | 每条记录先按类型整条校验；恢复记录只许改名所需的字段；`time_ms` 必须是 int64 内的整数 |
| 残尾 | 长度不够即残尾 | 余下字节里已有换行就是损坏；封好的日志变短时重放丢失之前的记录 |
| 回收 | 读到清单就回收旧代 | 最新清单整份读通才回收旧代与没登记的文件，否则全部留下 |
| 身份 | 文件名 | 清单的 `document`；链损坏时 id 与别名取清单里的 |
| 别名 | 只在恢复记录里 | 清单与检查点都带；冷恢复只挂上，不写记录；改名时压平，任意多次恢复后一步解析 |
| 退役 | 按名字删 | 先挡住 UUID 再写退役记录，确知没写进去才解除；清单删不掉时数据留下；关闭用 `keep` 留下隔离的文件 |
| 迁移 | 启动时逐个改写 | 先只读盘点并统计每个文件被谁声称，有冲突、两个名字下都有数据或属于未完成退役的不接管；旧格式的丢弃记录不执行；没有降级 |
| 清理 | 无 | `journal.cleanup` 只删当时列在 `kept_files` 里的名字，先写同步的下限记录；页面 Edit > Purge > Recovery Files… 与 Recover Documents 的 Clean Up… |

**页面。** Recover Documents 写“stopped at revision X. Later edits may still exist; original recovery files were kept.”，有留下的文件时多一个 Clean Up… 按钮。Recovery Files 对话框列出每个文件的名字、大小与原因，旧格式的文件默认不选；删除前单独一步确认，写出个数与总大小，这一步按 Enter 不会删除（`DialogFrame` 的 `destructive`），确认的名字在进入这一步时定下，请求进行中不能再按。删除以后状态栏与通知写“Removed N recovery files”，重启后不再报告。

**测试。** 原生 913 → 941 个，页面与后端 609 → 612 个。`test_journal_cutover.cpp` 的 20 个测试都用持久账本与 `fork` 杀点，杀点没走到即失败。

| 测试 | 情形 | 期望 |
|---|---|---|
| 别名经检查点与重启 | 冷恢复后压缩，再两次重启 | 旧 id 挂上同一份日志，记录数不变，旧键重放 |
| 嵌套目标、格式不对的目标 | 同键换文档，或 `document_id` 为 17、null、数组 | `IDEMPOTENCY_CONFLICT` |
| 清理只删列出的 | 列表外的名字、`requests.log`、`../outside` | 拒绝，重启后不再报告 |
| 清理隔离的文件 | 损坏恢复、压缩、删除 | 损坏日志的包也在列，删后文档仍可恢复 |
| 请求日志 4096、8192、8193 行 | 改写的临时文件、改名处被杀，改名失败 | 只在超过 8192 行时改写，回执不丢 |
| 接管旧日志被杀 | `manifest.temp`、`manifest.linked`、`manifest.published` | 两次启动都是一份完整日志 |
| 关闭与丢弃被杀 | 记录处、第一次删除处，启动时再在删除处被杀 | 文档不回来，其他文档在 |
| 内存不足 | 新建与检查点的 12 个阶段 | 日志可用，像素一致 |
| 追加抛异常 | `wal.mid_write`、`wal.written` 后再提交，两次冷启动 | 版本 3，无损坏 |
| 检查点损坏 | `checkpoint.installed` 被杀后损坏检查点 | 两次启动不删任何文件 |
| 接管后的丢弃被杀 | 删清单、目录同步之后 | 不再接管，旧文件删掉，回执已提交 |
| 两个名字下都有包 | 半改名的旧日志，目标名字下有别人的包 | 不接管，文件原样留下 |
| 最后一帧长度改大 | 余下字节里有换行 | 损坏，恢复答 `INTERRUPTED` |
| 恢复记录带内容字段或超大时间 | `canvas`、`time_ms` 为 2^64−1 | 损坏，停在版本 2 |
| 别名压平 | 79 次改名 | 第一个名字一步到最后一个 |
| 丢弃在记录之后失败 | `discard.recorded` 抛异常 | 同一进程与重启后都不能恢复 |
| 关闭留下隔离的文件 | 损坏恢复、压缩、关闭 | 文件都在，两次重启都报告 |
| 封好的日志变短 | 第一份日志少 10 字节 | 版本 1 可恢复 |

`test_power_loss.cpp` 改为检查损坏的日志在用时不算隔离、之后的日志算；`test_hostile.cpp` 改用 `fuzz::edit_journal_record` 改写第 2 版日志的记录。e2e `journal-recovery.ts` 改用清单读写日志，加 `make-legacy`、`legacy`、`alias`、`alias-after`、清理的各阶段；`determinism.ts` 改读清单。

**联合评审。** 合入前由 gpt-6.2-sol（effort max）只读复核分支，全文与逐条处理在 `/Volumes/dopame/offload/m457/gpt-review.md`。每条都对照代码核实过。

| 发现 | 处理 |
|---|---|
| 启动在核实新清单之前回收旧代 | 修，只在整份读通后回收 |
| 压缩删掉隔离日志的包 | 修；没写完的最后一条不留，它从未得到回复 |
| 关闭在退役没记下时仍删除，丢弃记下后没挡住 | 修，先挡后写，只有确知没写才解除 |
| 追加抛异常时不截回 | 修，日志、包与请求日志都截回 |
| 检查点装好后 `finish` 分配失败 | 修，换入预先算好的链 |
| 迁移把别人的包或段算成自己的 | 修，先盘点再接管，冲突的不接管 |
| 未完成的退役被重新接管 | 修 |
| 清单删不掉时仍删数据 | 修 |
| 接管发布结果未知时不登记 | 修 |
| 无符号 `time_ms`、恢复记录的字段 | 修 |
| 最后一帧长度改大被当成残尾 | 修 |
| 64 次改名后别名失效，安装前删目录项 | 修 |
| 格式不对的目标跳过检查 | 修 |
| Recovery Files 确认步骤按 Enter、名字没定下 | 修 |
| 关闭删掉隔离的文件、封好的日志变短、`determinism.ts` | 修（来自同一评审的代码复核） |
| 链接清单之前的目录屏障 | 没做，见“没做的” |
| UUID 冲突时 `abandon` 删到别人的清单 | 不改：UUID 为 128 位随机数 |

**代价。** `bun run perf` 24 个场景对基线通过。第一版新建路径的清单用设备级同步，`psd document.open` 从 82 ms（main `85b79a49`）到 174 ms，改为与提交同级后同一台机器上交替跑两轮：main 91 / 71 ms，本分支 121 / 74 ms，最小值 35 / 41 对 31 / 31；`journal edit.commit` 中位数 main 6.86 / 7.28 ms，本分支 6.72 / 4.54 ms。这几轮负载 3.5–4.5（另有代理在跑），差别在波动以内。

**界面验证。** 在 `/Volumes/dopame/offload/m457/app` 起 `dopame-prism-m457` 会话（`build/acdev-o44`），截图在 `/Volumes/dopame/offload/m457/shots/`。

| 截图 | 内容 |
|---|---|
| `damaged-1-dialog.png` | Recover Documents 写停在哪个版本，并有 Clean Up… |
| `cleanup-1-before.png` | Recovery Files 列出临时文件与剪下的副本及大小 |
| `cleanup-2-confirm.png` | 确认步骤写个数与总大小 |
| `cleanup-3-after.png` | 删除后的通知 |
| `cleanup-4-after-restart.png` | 重启后 Recovery Files 为空 |
| `damaged-2-recovered.png` | 恢复后的通知 |
| `legacy-1-dialog.png`、`legacy-2-recovered.png` | 旧格式日志被接管并恢复出所有图层 |
| `alias-1-recovered.png`、`alias-2-after-restart.png` | 引擎被杀后以新 id 恢复，重启后旧 id 仍指向它 |

**没做的。** 链接清单之前没有单独的目录屏障：新建、恢复与轮换的后继文件在链接之后才随目录同步落盘，只丢未同步数据的模型下没有问题，名字乱序落盘的文件系统可能留下指向缺失文件的清单，这时启动把它当作损坏并全部留下。`names()`、`exists()` 把读目录失败当作没有文件；清单读不出时不另外记 id 下限；`mark_broken` 在目录同步失败后仍可能分配。控制日志的 `.cut` 复制失败与改写后目录同步失败没有单独的状态。`schema_version`、配置文件、头记录的前驱与代、`numeric_id` 溢出、PSD 保留块的尺寸没有逐项校验；启动建回执索引时不核对包里瓦片的哈希。旧格式最后一个链接校验失败时不再推断后继段，停在那里并留下后面的段。丢弃删到一半、重启后仍删不掉时，同一个键重试答 `NOT_FOUND`，靠每次启动重试。账本只模拟未同步数据全部丢失。请求键的在途表、准备发布、永久印记、规范摘要与页面逐字节重发属于 M458（MK18），本节没有做。

### 6.117 8 位色阶的三次取整与 gamma 的暗部（`adjust.cpp`；页面 `adjustments.ts`，里程碑 459）

§6.110 留下的色阶差在两处：Photoshop 的 8 位色阶在输入范围、gamma 与输出范围三步之后各取整到整数色阶，通道记录先于复合记录，每条记录各取整三次；gamma 大于约 1.45 时，暗部也不是 `t^(1/g)`。做法与 §6.110 相同，在 `levels_rgb.psd` 与 `levels_grayscale.psd` 的每一条里，把隐藏调整图层后的 Worker 合成与参考合并图逐值配对，再代入候选规则。

| 步骤 | 规则 | 证据 |
|---|---|---|
| 输入范围 | `a = ((v − ib) · 510 + span) div (2 · span)`，即四舍五入到整数；`v ≤ ib` 为 0，`v ≥ iw` 为 255 | `levels_rgb.psd` 前三条（gamma 0.47–1.38）逐值相同 |
| gamma | `b = floor(255 · G(a / 255) + 0.5)` | 同上；gamma 1.52、1.78、2.12 的暗部见下 |
| 输出范围 | `floor(ob + (ow − ob) · b / 255 + 0.5)` | 同上 |
| 通道与复合 | 通道记录先算，结果再进复合记录 | 同上 |

`G(t)` 在 gamma ≤ 1.45 时是 `t^(1/g)`；gamma 更大时，`t < 32/255` 的一段换成二次曲线 `s0 · t − c · t²`，它在 `32/255` 处与幂曲线的值和斜率都相同：`p = (32/255)^(1/g)`，`c = p · (1 − 1/g) / (32/255)²`，`s0 = p · (2 − 1/g) / (32/255)`。幂曲线在 0 处斜率无穷，这一段把它限在有限的斜率上。灰度文件 gamma 1.78 的 18 个暗部样本（`a` 从 2 到 27）有 17 个与二次曲线相同、1 个差 1，幂曲线在 `a = 2` 处差 10；`levels_rgb.psd` 第四条（蓝色记录 gamma 2.12）由 6 降到 1。是否用这一段按百分之一精度的 gamma 判断（`lround(gamma · 100) > 145`，Worker 的 `LevelsK::toe` 与页面的 `levelsGamma` 相同；以前 Worker 拿 Float32 的 1.45 的倒数比较，恰好 1.45 时走了二次曲线而页面走幂曲线，输入 3 时差 7 对 12），系数按记录算一次。交界点 32 与阈值 1.45 都是拟合出来的：交界取 16、24、28、40、48 时 gamma 1.78 的样本有 16–27 个不符；阈值在语料里只知道落在 1.38 与 1.52 之间，gamma 1.16 与 1.22 加上这段会多出 26 与 94 个差 1–2 的值。

| 文件 | 修改前 | 只改三次取整 | 三次取整加暗部 |
|---|---|---|---|
| `levels_rgb.psd` | 5 | 6（第四条变差） | 通过 |
| `levels_grayscale.psd` | 11 | 11 | 通过 |

16 位与 Float32 路径（16 位文档、`adjust.apply` 的 16 位输入）用同一个 `G`，只是不在中间取整（`levels_value`）；8 位查表（`levels_channel8`）按上面三步取整。两者因此在同一个 8 位输入上可以差 2 LSB8：暗部的斜率约 4，输入范围那一步的半个色阶被放大。`depth_property_adjustments_agree_between_8_and_16_bits` 里色阶的容差从 1 改为 2；对照实验是同一测试在 main（`1813ad44`）上色阶最大差 0，本分支 2，其他七种调整都是 0。页面的 `levelsTable` 用同样的整数规则生成 GPU 查的 768 项表（以前是浮点公式），`adjustment-layers` 对拍 `maxDiff 1`。

测试：`adjust_levels_follow_photoshop_in_the_gamma_toe`（gamma 1.78 的 12 个暗部样本与 gamma 1.38 的幂曲线）；`adjust_levels_golden` 里 `levels(50, 200, 1.7)` 在 64 处由 65 变为 64、`levels(0, 255, 9.99)` 在 30 处由 206 变为 205（都落在暗部）；`precision_adjust_invert_and_levels_match_float64` 的 float64 参考加上同一段二次曲线；页面 `adjustments.test.ts` 一条。

### 6.118 挖空：浅、深与 Background 图层（`layer_tree.cpp`、`composite.cpp`、`psd_document.cpp`、`psd_read.cpp`、`psd_write.cpp`、`layer_ops.cpp`、`document.cpp`、`recovery.cpp`；页面 `layerTree.ts`、`composite.ts`、`compositeProgram.ts`、`prefix.ts`、`layerStyle.tsx`，里程碑 459）

图层样式的“混合选项”里的挖空（Knockout）以前没有实现：PSD 的 `knko` 块原样保留，合成时当作“无”，语料里 9 个挖空文件差 100–127。规则从这 9 个文件反推，再由 13 个挖空文件（含 4 个“无”）全部通过来检验。

挖空的图层或组先隔离地画出自己的内容 E，结束时不按通常的方式合成，而是把它下面的结果换成挖空目标 K 与 E 的合成：

`out = lerp(背景, K ⊕ E, s)`，在预乘颜色上插值，`s = E.a · 不透明度 · 蒙版`。

`⊕` 是图层（或组）的混合模式，E 当作不透明、按它的填充不透明度合成到 K 上，E 的覆盖率只经 `s` 进入一次。第一版把 E 的 alpha 在 `⊕` 与 `s` 里各乘了一次，`knockout-isolated-groups.psd` 的椭圆边缘因此差 58，改正后为 0。K 按挖空的种类取：

| 种类 | 有父组时 | 在顶层时 |
|---|---|---|
| 浅（shallow，`knko` 1） | 父组开始时的状态：隔离的父组为透明，穿透的父组为它下面的背景 | Background 图层画完后的状态；没有 Background 时为透明 |
| 深（deep，`knko` 2） | 最近的隔离祖先组开始时的状态（透明）；一直是穿透组时按顶层算 | 同上 |

Background 图层是 Photoshop 的概念：PSD 的最底层、顶层、没有透明通道（-1）的像素图层。`knockout-deep-nobg.psd` 的最底层有透明通道，所以深挖空到透明；其余深挖空文件挖到 Background。编辑器以前没有这个概念，现在 `Layer::background` 在导入时设上（`PsdLayer::transparency` 为假），快照写 `background: true`，日志与恢复保留它；导出时只要它仍是最底层、顶层、普通的像素图层、不透明度与填充 100 %、正常模式、没有蒙版且在画布内处处不透明，就不写透明通道（`PsdOutLayer::background`），否则照常写出，重新打开后就不再是 Background。

**合成程序。** 不透明的目标需要记住当时的累加结果，新加的 `CompositeOp::Mark` 把累加器复制到标记槽 `mark`，挖空的 `End` 带 `knockout` 与要读的槽（-1 为透明）。`layer_program` 先找出要挖空的条目：剪贴层、剪贴基底、调整图层与画板不挖空（设置仍保留），父链上有穿透的剪贴基底组时也不挖空；再为每个条目找目标。隔离组开始时累加器为零，所以挖到隔离组的目标不需要标记；需要标记的是穿透的父组（标记紧跟在组的 `Begin` 之后）、有背景色的画板与 Background（标记在它和它的效果之后）。挖空的组的 `Begin` 改为隔离，`End` 的不透明度、填充与模式分开放（穿透组按正常模式）；挖空的图层包在一对隔离的 `Begin` / `End` 里，图层本身与叠加类效果按不透明度 1、填充 1、正常模式画在里面，投影、外发光与描边等效果在外面照常画。页面的 `displayProgram` 逐项照做（`#mark`、`#knockout`、`#knockend` 条目），WGSL 的 `compositeAt` 多一个每像素 4 个 `vec4` 的 `marks` 数组：op 代码 5 写标记，组结束代码 5 做挖空。超过 4 个标记槽时 Worker 与页面都改挖到透明（`KNOCKOUT_MARKS`、`kKnockoutMarks`）。前缀缓存只保存累加器，不保存标记，所以 `prefixCut` 在遇到第一个标记时停下，标记总在缓存之后重新执行。

**界面与协议。** Layer Style ▸ Blending Options 的 Advanced Blending 下加了 Knockout 下拉框（None / Shallow / Deep，调整图层不显示），预览与确定都发 `layer.knockout.set`；动作记录把它写进 `layerStyle` 步骤。`layer_json` 写 `knockout`，恢复读回（`recovery.cpp` 的 `read_layer_fields` 两行）。

| 文件 | 修改前 | 现在 |
|---|---|---|
| `knockout-deep-normal`、`-deep-cyanbg`、`-deep-passthrough`、`-deep-nested`、`-deep-nested-pt`、`-deep-nobg`、`-shallow-nested`、`-shallow-nested-pt` | 127 | 0 |
| `knockout-isolated-groups.psd`（图层挖空，正片叠底的椭圆） | 100 | 2 |
| `knockout-none-*` 4 个 | 通过 | 通过 |

页面对拍（`e2e/parity.ts`，6 个挖空文件，默认预算与 16 MiB，打开与切回）全部 `maxDiff 0`，前缀缓存的核对也是 0。

测试：`knockout_reads_writes_and_knocks_out_to_the_background_layer`（用 PSD 编码器写一个 Background、红色层与填充 128 的深挖空蓝色层：读入的 `background` 与 `knockout`、合成、三种设置切换、非法值、导出后 Background 没有透明通道且 `knko` 为 2、重新打开、重启后恢复）；`knockout_targets_follow_the_parent_and_the_nearest_isolated_group`（穿透组与隔离组里的浅与深、挖空组与它的填充）；`recovery_keeps_knockout_after_a_restart`；页面 `layerTree.test.ts` 两条、`prefix.test.ts` 一条。

**评审后的修正。** 穿透的剪贴基底组里的任何后代都不挖空，先于选目标单独判断（以前沿父链找到目标就停，隔离组里的深挖空会越过外面的穿透基底）；向下合并在 8 位与 16 位都按“无”烘焙（以前 16 位把挖空带进两层的小合成程序，挖穿下层），合并图层与只盖印所选图层也一样，非组的合并结果清掉挖空；Background 在存 PSD 时不再满足条件（例如不透明度改成 50 %）而文档里有挖空时，导出报告写明它存成普通图层、重新打开后挖到透明。测试 `knockout_keeps_out_of_pass_through_clipping_bases_at_any_depth`、`knockout_is_baked_as_none_by_merge_down_at_both_depths` 与第一条测试末尾的报告检查在修正前都失败。

**没有做的。** 带挖空的图层栅格化样式时按“无”烘焙；盖印可见图层按看到的结果（含挖空）。标记槽按整个文档里不同的目标数计，不按同时有效的个数复用，第五个目标即使前面的已经用完也挖到透明。挖空的图层包一层隔离组，GPU 的组栈（16 层）因此少一层可用，嵌套正好 16 层时最里面的挖空图层在 GPU 上会读错背景（Worker 正确，控制台警告）。显示级别大于 0 时 Worker 不缩放挖空组 `End` 上的蒙版而 GPU 用 mip，溶解在级别 1 的取样坐标两边也不同，只影响缩小显示。挖空的图层与组不应用自己的 Blend If（设置保留，挖空设为“无”后照常起作用）。蒙版画在内部，不是在 `End` 上，因为缩小级别大于 0 的读回只缩放 `Layer` 条目的蒙版；部分蒙版时它与“蒙版只乘 `s`”的写法不同，语料里没有这种文件可以判断。

### 6.119 16 位合成器不再丢掉 alpha 低于 256/65535 的样本（`composite.cpp`、`layer_merge_ops.cpp`、`psd_document.cpp`，里程碑 459）

§10.5 记着的缺口：16 位合成器按高字节瓦片的 `bounds` 求图层在瓦片里的有效范围，而 `bounds` 来自 alpha 的高字节，高字节全为零的瓦片在 `Raster::finish` 里还会被整个丢掉。16 位 alpha 在 1–255 之间的样本高字节为 0，于是不参与 16 位导出、合并、盖印与 PSD 合成图。

现在 `composite_span_out` 取高字节瓦片与低字节瓦片 `bounds` 的并集；高字节瓦片不存在而低字节瓦片存在时，`composite_row` 走新的分支，按高字节 0、低字节读 16 位值。8 位出口因此也会看到这些样本：几层这样的样本叠起来，或 alpha 接近 255/65535 的样本，取整后可以是 alpha 1（以前是 0）。同样的范围问题还在三处：`flatten` 与 16 位的 `merge_down` 求范围时加上低字节平面，PSD 导出 16 位像素图层时的记录范围也加上低字节平面，否则导出的图层矩形会把这些样本裁掉。

评审又找到同一类问题的另外几处，都已修正。每张字节平面的 `bounds` 按它自己的 alpha 字节算，alpha 0x0080 的样本不在高字节平面的范围里，alpha 0xFF00 的样本不在低字节平面的范围里，而这些样本的颜色两个字节都可能非零；PSD 导出按各自的范围复制两张平面，丢掉了另一半字节（左半 0xFF00、右半 0x0080 的 256 × 2 图层往返后 2048 个样本里 1532 个不同）。现在 `gather_content_deep` 与 `scatter_content_deep`（`overflow.cpp`）按两张平面范围的并集逐字节复制，低字节瓦片缺失时按高字节读（`read_low_plane`，与合成器的约定相同），PSD 的读入与导出、画布外的部分都走它们。盖印可见图层在结果只有这类样本时不再报“nothing is visible”，带样式的向下合并的范围加上下层的低字节平面，破坏性的 16 位调整（`apply_adjustment_deep`）也处理只有低字节瓦片的地方。测试 `precision_sixteen_bit_byte_planes_survive_alpha_with_a_zero_byte` 在修正前三项都失败。

没有做的：裁切（导出时的 trim 与 `canvas.trim`）仍按 8 位 alpha 求范围；Reveal All 与变换画布外部分时仍按单张平面的范围；`selection.from_alpha` 等选区操作读高字节（precision.md 已声明）。

| 路径（300 × 2，颜色 (200, 100, 0)，alpha 1 + i mod 255，第一个样本 65535） | main `1813ad44` | 本分支 |
|---|---|---|
| 原尺寸 PNG 导出 | 600 个 alpha 里 599 个为 0，颜色最大差 200 LSB16 | 全部相同，颜色 ≤ 1 LSB16 |
| PSD 导出后重新打开的图层 | 同上 | 同上 |
| 盖印可见图层 | 同上 | 同上 |

测试 `precision_sixteen_bit_alpha_below_256_survives_export_save_and_stamp` 在 main 上失败（数字即上表）。界面上 256 × 64 的 16 位 PNG（上半 alpha 0–255，下半 0–65535）经 16 位 PNG 导出的对照见里程碑记录。

### 6.120 请求键契约：在途表与预留、提交前准备发布、永久印记、规范摘要与内容地址、页面逐字节重发（`service.cpp`、`request_digest.cpp`、`request_stamps.cpp`、`recovery.cpp`、`persistence.cpp`、`receipts.cpp`、`document_table.cpp`、`kernel.cpp`、`kernel_history.cpp`、`journal.cpp`、`asset_store.cpp`、`methods/document.cpp`、`methods/journal.cpp`；页面 `queue.ts`、`lostCommit.ts`、`recovery.ts`、`rpc.ts`、`files.ts`、`session.ts`；里程碑 458）

M451 的评审（`/Volumes/dopame/offload/gpt-r1/m451-review.md`）里 #5、#6、#7、#10 的余下部分、#11、#13 与 #16 都出在请求键上：新建、打开、复制的第一条记录写到一半失败时键没有占住，同键重试又建一份；`note()` 在 WAL 之后分配内存，失败时回执丢了，检查点再把它从磁盘上抹掉；没有版本守卫的方法超出 4096 条的窗口后会再执行一次；摘要把键名和值用换行拼接，`1` 与 `1.0` 不同，资产按租约号计；目标与结果混在一起比较；页面在 Worker 重启后用租约号重发，或者把排在后面的编辑丢掉。M455（§6.114）止了损，M457（§6.116）换了盘上格式，本节按设计（`/Volumes/dopame/offload/gpt-d1/m455-design.md` 的“Request-key contract”）补完请求键。协议见 [protocol.md](protocol.md) §2、§3、§7，崩溃窗口见 [media-kernel.md](media-kernel.md) §4.4。

**做法。** 每一行对应设计里的一项要求。

| 要求 | 以前（main `f0b13804`） | 现在 |
|---|---|---|
| 在途表 | 只有 Dispatcher 的等待队列，每次查询都重新解析 JSON | `Service` 在任何 I/O 之前为带键的请求占一个槽（`claim`），执行完由 `settle` 定结果；等待队列在入队时取出键 |
| 预留 | 无 | 没有版本守卫的方法（新建、打开、复制、恢复）在第一次写盘之前向 `requests.log` 追加并 `fsync` 一条 `reserve`，写明键、方法、摘要、目标、将要用的日志 UUID 与文档 id；丢弃的 `retire` 记录同时是预留与提交 |
| 结果不明 | 同键重试照常执行，只读文档的拒绝被当成最终拒绝缓存 | 写入既没成也没撤回时槽留着，标为不明，同键答同样的 `unknown` 错误，`request.status` 答 `uncertain`，直到重启读日志；只读文档的拒绝带 `read_only`，不缓存 |
| 永久印记 | 回执窗口 4096 条，关闭与丢弃时删掉 | 预留在重启时按日志证明定为已提交、未执行或不明，压缩请求日志时折成一条 `stamp`，不计入重写的门槛，关闭与丢弃后仍在 |
| 目标与结果 | 同一个字段 | 回执与印记各带 `scope`（请求指向的文档）与结果（它产生的文档），重放只比较目标；非持久的方法用了持久请求的键也冲突 |
| 准备发布 | WAL 之后分配回执、表项与合并的矩形 | 回执（`StagedReceipt`）、文档表的节点（`DocumentTable::Slot`）、amend 合并的矩形与精度都在写记录之前准备好，之后只做不会失败的移动 |
| 写盘之后失败 | 可能答错误 | 回复是已提交的回执加 `degraded: true`；回执的时间取提交记录里的 `time_ms` |
| 不缓存的错误 | `NOT_FOUND` 与 `OUT_OF_BUDGET` 都缓存 | 只缓存说明请求本身的答复（成功、`INVALID_ARGUMENT`、`REVISION_CONFLICT`、`PERMISSION_DENIED`、`UNSUPPORTED`） |
| 摘要 | 键与值以换行拼接，按 JSON 文本比较 | 第 2 版规范摘要，见下表 |
| 资产 | 只有顶层的 `asset_id` 换成内容 SHA-256，租约释放后变成租约号 | 声明的路径上换成内容 SHA-256 与大小；租约不在时答 `NOT_FOUND`；请求也可以直接用 `asset_sha256` 与 `asset_size` 指内容 |
| 丢弃 | 删不掉文件时答错误 | 退役记录写下即已提交，答 `{removed}`；同键重试只再删文件 |

**规范摘要。** `request_digest.cpp` 用 SAX 直接读请求原文，不经过 `Json` 对象，所以重名在任何一层都能看到。

| 部分 | 编码 |
|---|---|
| 域 | `dopame.request-digest.v2` 加结尾的零字节 |
| 方法、规范载荷 | 各自 8 字节小端长度加内容 |
| 对象 | `o`、成员数、按名字排序的（名字长度、名字、值）；重名即拒绝 |
| 数组 | `a`、元素数、按原序的元素 |
| 数 | `d` 加精确十进制 `数字e指数`：`1`、`1.0`、`10e-1` 都是 `1e0`，任意大的整数照原样 |
| 字符串、真假、空 | `s` 加长度与 UTF-8 字节（解析器只收严格 UTF-8）；`t`、`f`、`n` |
| 资产租约 | `h` 加 32 字节 SHA-256 与 8 字节大小 |
| 二进制部分 | 大小，加每 1 MiB 一段的 SHA-256 再取 SHA-256（并行算，与整体 SHA-256 不同，是声明过的偏离）|

`payload.document_id` 与 `payload.transaction.document_id` 不进摘要，它们是目标，另外比较。密钥纪元升到 2：第 2 版以前的回执与新摘要对不上，同键答冲突，不会再执行一次；不支持降级。

**启动对账。** 每个还开着的预留按它点名的日志定结果。

| 方法 | 已提交 | 未执行 | 不明 |
|---|---|---|---|
| 新建、打开、复制 | 日志在，且有记录或已退役 | 日志不在 | 日志读不了，或损坏且没有记录 |
| 恢复 | 日志的别名或 id 里有结果 | 同上 | 日志读不了，或正在退役 |
| 丢弃 | 退役记录在（它就是提交） | 退役记录不在 | 不出现 |

**页面。** `queue.ts` 发出提交时把事务（去掉 `document_id`）序列化一次，二进制部分存成不可变的 Blob，重发时经 `callRaw` 原样发送，只换两处文档 id。一个提交丢失后队列冻结，后面的提交不再发送，只记下操作；恢复的文档在自己的队列里用一个任务接手，这个任务在文档出现在界面之前入队，所以新的编辑排在它后面。发出的那一个按 `request.status` 处理：`uncertain` 报告无法确认，不重发；`unknown` 时原样重发。等待中的编辑只在前面的都已在图里时才在恢复的文档上重新构建并提交，报告“applied after the restart”，否则报告被挡住，不会挪到别的版本上。置入（Place Embedded）按内容寻址并保留选中的文件，重发前重新上传，SHA-256 与大小不符时不重发；打开也按内容寻址。`recovery.ts` 的 `running` 移进 Workspace 的 `RecoveryCoordinator`，`MODULE_STATE` 少一项。

**测试。** 原生 951 → 970 个（另有改写的两个），页面与后端见里程碑记录。

| 测试 | 情形 | 期望 |
|---|---|---|
| `a_keyed_create_open_or_duplicate_whose_first_record_is_not_settled_makes_one_document` | 三种方法的第一条记录 `wal.fsync` 与回滚都失败，同键重试，重启 | 重试答不明，不建第二份；重启后已提交，同键重放，日志只多一份 |
| `a_keyed_create_open_or_duplicate_that_fails_after_its_record_answers_committed` | 记录之后注入 `bad_alloc` | 已提交加 `degraded`，文档在表里 |
| `a_receipt_published_before_a_failure_survives_a_checkpoint_and_a_restart` | 发布之后失败，紧接压缩，重启 | 回执仍在 |
| `a_create_key_outlives_the_receipt_window_close_and_discard` | 同一文档 4097 个带键提交，重启，丢弃，再重启 | 新建的键始终重放，从不再建 |
| `redo_and_preview_drop_answer_committed_when_they_fail_after_the_sync` | 重做与丢弃预览在同步之后失败 | 已提交，同键重放，重启后仍是 |
| `a_key_conflicts_on_another_target_method_or_payload_but_not_on_the_result`、`durable_conflicts_survive_a_restart_through_the_stamps` | 复制的源与副本、拒绝的目标、省略目标、非持久方法复用键，重启后再试 | 冲突，或按原样重放 |
| `a_place_named_by_content_is_the_same_request_under_a_new_lease` | 按内容置入，重启后不上传就重发，改大小，用租约号 | 重放；冲突；`NOT_FOUND` 且不留状态 |
| `request_digest_*`（6 个） | 名字顺序、数的写法、大整数、结构碰撞、重名、坏 UTF-8、嵌套资产租约的释放与复用、1 MiB 边界 | 见测试名 |
| `jobs_cancel_waiting_keyed_requests_while_an_export_writes_its_asset` | 导出写资产时取消 32 个等待的带键请求 | 都答 `CANCELLED`，槽全空；ThreadSanitizer 构建下没有报告 |
| 杀点表新增 5 行 | `reserve.synced` 与 `install.published`，新建、复制、恢复 | 杀点没走到即失败 |
| `an_unsettled_create_stays_taken_when_its_answer_cannot_be_built` | 第一条记录的同步与回滚都失败，构建答复时再抛出 | 键仍不明，同键不再执行 |
| `a_close_whose_retire_record_is_not_settled_keeps_the_files_until_a_restart` | 关闭时退役记录的同步与回滚都失败 | 文件留着；重启读到退役记录 |
| `a_rejected_recover_stays_rejected_after_a_restart` | 文档开着时恢复被拒，重启后同键再试 | 仍是拒绝，不打开 |

**评审。** 合入前由 gpt-6.2-sol 只读评审 `f0b13804..979d0dc0`（`/Volumes/dopame/offload/m458/gpt-review.md`），逐条对照代码核实。成立并已修的：退役记录不明时，换一个键或不带键的丢弃、以及关闭，都不再删文件（`Persistence::unproven_`，重启再定）；没人定下的预留（答复构建失败时）按不明处理，不再放行第二次执行；预留里提出的文档 id 在启动时抬高 id 下限；已退役的日志只证明退役记录里列出的键，其余为不明；被拒的恢复重启后仍是拒绝；丢弃同键重试时更新缓存的答复；印记的 `state` 按类型读；丢弃有已提交的兜底答复，页面在新建、打开、复制的答复不完整时读快照；等待中的编辑在入队时定下通道；等待中的置入先向新 Worker 上传文件；接手之后到达旧队列的编辑明确报错；重发之后的传输失败报告“may not have been applied”而不是“not applied”。

**没有做的。** 评审里没有修的：有版本守卫的键超出 4096 条后只靠版本守卫，M458 以前的键没有印记；`document.close` 与 `journal.cleanup` 不接受键，`job.cancel` 用共享的事务号时取消的是领头的请求；对已退役日志用新键清理，结果只在内存里；恢复的不完整答复页面还不能接；目标字段是否出现不进摘要（同一文档只写一处时重放同一回执）；撤销与重做不参与冻结。批处理的 Load Stack 与 Contact Sheet 仍用租约号置入，重启后报告无法重发。原来列在这里的孤立日志与 CRC 损坏的预留行、请求日志重写后的目录同步、用新键附着、恢复中 Worker 第二次退出、打开的杀点行，以及设计里没有测的请求日志边界、启动中被杀与目录屏障的逐项故障，都在 M460 完成（§6.121）。

### 6.121 持久性测试矩阵补完与 M457、M458 留下的缺口（`journal.cpp`、`wal_frame.cpp`、`durable.cpp`、`recovery.cpp`、`persistence.cpp`、`service.cpp`、`methods/journal.cpp`；页面 `queue.ts`、`lostCommit.ts`、`recoveryRuns.ts`、`recovery.ts`、`journalHealth.ts`；测试 `durable_ledger.cpp`、`fault_points.cpp`、`test_durability_matrix.cpp`、`test_kill_points.cpp`，里程碑 460）

设计（`/Volumes/dopame/offload/gpt-d1/m455-design.md` 的 Testing）列了一张测试矩阵，M455（§6.114）、M457（§6.116）与 M458（§6.120）各做了一部分，余下的连同三处声明过的缺口留到这里。本节把矩阵补完，并修掉新测试找到的缺陷与那些缺口。每个新测试在杀点或故障点没有走到时失败，并核对三件事：重试与压缩之后每个键在盘上只有一条逻辑记录（或者没有），留下的文件字节不变，修订号与像素 SHA-256 与不中断的一次运行相同。

**测试工具。** 断电模型（§6.114 的 `DurableLedger`）原来只有一种取法：没有屏障覆盖的名字与字节全部丢掉。现在由 `CutPlan` 逐个名字决定取屏障时的旧样子还是现在的新样子，同一目录里的改名整体取一边，只增长的文件可以留下未同步部分的任意前缀，改写或截短的文件留同步过的字节。`fsync` 报 EIO 时数据可能到了盘上也可能没到，`FailedSync` 让一个测试两种都跑。故障点多了 `FailOom`（在该点之后的第 k 次分配抛出 `bad_alloc`）与 `EDITOR_FAULT_SYNC`（让同步失败，并按 `FailedSync` 记或不记屏障），`sync_directory` 里有一个 `dir.sync` 点，日志里多了 `truncate`、`requests.dir_sync`、`requests.dir_synced`、`manifest.names`、`dir.list` 与 `attach.stamped`。这些都只在 `editor_fault_points` 重新编译的测试版本里存在，生产版本里是空宏。

**矩阵。** 每行列出新测试与它找到的问题；“修前”一列是同样的测试在 `b219bf93` 上（只加测试与故障点，不加修正）的结果，原始输出在 `/Volumes/dopame/offload/m460/before-native.txt`。

| 行 | 测试 | 情形 | 修前 | 结论 |
|---|---|---|---|---|
| 请求日志的大小 | `matrix_request_log_sizes_4096_8192_8193_through_real_requests` | 用真实请求（带键新建、带键丢弃、被拒的带键提交）把日志写到印记之外 4096、8192、8193 行，重启两次 | 通过 | 没有缺陷 |
| 重写时被杀 | `matrix_a_power_cut_at_each_step_of_the_request_log_rewrite_keeps_every_record` | 在临时文件同步后、改名后、目录同步后杀掉，断电时取旧名字或新名字 | 通过 | 没有缺陷 |
| 重写后目录同步失败 | `matrix_a_request_log_whose_folder_sync_fails_after_the_rewrite_takes_no_record_until_it_syncs` | 改名之后目录同步失败，再同步追加一条记录，断电 | 失败 | 缺陷：之后同步追加的记录随旧文件一起丢失 |
| 启动中被杀两次 | `matrix_a_kill_during_startup_recovery_then_another_then_two_restarts_match_an_uninterrupted_start` | 封尾截断、采纳旧格式、完成退役、收旧代、清空文件时杀掉，下一次启动在同一处再杀，各取三种断电，再两次干净启动 | 通过 | 原生没有缺陷；页面的第二次退出见下 |
| 目录屏障逐项失败 | `matrix_a_failure_at_each_directory_barrier_and_step_then_a_retry_and_a_power_cut_keeps_every_acknowledged_request` | 第一次建目录时父目录的屏障、37 次目录同步（失败的同步按到了盘与没到盘各跑一次）、7 次删除、1 次截断，每处失败后重试该步，最后断电 | 失败 | 缺陷：检查点布局的目录同步失败后重试，第一次的检查点日志没有布局指着，留作“未引用” |
| 打开 | `kill_points_leave_each_document_open_done_exactly_once_or_not_at_all` | 按内容寻址打开 PNG，11 个杀点，重试前重新上传，像素与不中断的打开比较 | 通过 | 没有缺陷 |
| 提交的断电取法 | `matrix_each_commit_kill_point_under_every_cut_plan_applies_the_commit_once` | 7 个杀点各 8 种取法：不留、全留、留 1 字节、留一半、差最后 1 字节、只留新名字、只留新的布局名、除布局外的新名字 | 通过 | 没有缺陷 |
| 新建的断电取法 | `matrix_each_create_kill_point_under_every_cut_plan_makes_one_document` | 9 个杀点各 8 种取法 | 失败 | 缺口 1：布局名留下、日志名丢了 |
| 检查点的断电取法 | `matrix_each_checkpoint_kill_point_under_every_cut_plan_keeps_the_acknowledged_state` | 9 个杀点各 8 种取法 | 失败 | 缺口 1：同上，启动把文档当作损坏 |
| `fsync` 报 EIO | `matrix_a_log_sync_that_fails_after_reaching_the_disk_or_not_settles_to_one_commit` | WAL 同步失败，到盘与没到盘，回滚成功与失败，两种断电 | 通过 | 没有缺陷 |
| 线程 | ThreadSanitizer 构建下的 `jobs_`、`job_progress`、`request_`、`receipt_` 与带键请求的测试 | M458 评审修正之后重跑，M460 评审修正之后再跑一次（含新的请求日志测试） | — | 46 个、再跑 53 个，全过，没有报告 |

**缺口。** M457 与 M458 声明过的六处，都先写了在修前失败的测试。

| 缺口 | 以前 | 现在 | 测试 |
|---|---|---|---|
| 链接布局之前没有目录屏障（M457） | 新日志与新包的名字没有同步，布局的名字可能先落盘，留下指向缺失文件的布局 | `Journal::publish` 先同步目录再建临时文件，布局点名的文件名都已在盘上，临时文件的名字不会因此落盘；检查点安装不再另做一次同步 | 新建与检查点的断电取法 |
| 读不了的日志目录（M457） | `names()` 打不开目录时返回空，启动当作没有文件，id 从头发，键都答没执行 | 打不开（不存在除外）或读到一半出错时抛出；启动时目录读不了就不建索引，拒绝一切写日志的请求，`health.directory` 写明原因，`request.status` 对所有键答 `uncertain`，页面说明在目录可读之前不能恢复、新建或打开 | `matrix_an_unreadable_recovery_folder_refuses_writes_and_says_so` |
| 目录同步失败后标只读要分配（M457） | `mark_broken` 往集合里插入，内存不够时抛出，文档仍可写 | 每个文档的只读标志在它建第一个文件时分配好，标记只改值；分配不到时所有文档只读；发布之前 JSON 先变成文本，失败展开时不再析构 JSON 树 | `matrix_a_layout_sync_failure_marks_the_document_read_only_even_without_memory` |
| 损坏的预留行与孤立日志（M458） | CRC 不对的行整行跳过，没有布局的日志不算证据，键读作没执行，重试再建一份 | 损坏行里读得出的键为不明，同键重试答不明（`reason: damaged`）；读不出键的损坏行使所有没有记录的键答 `uncertain`；有内容却没有布局的日志使点名它的预留为不明 | `matrix_a_damaged_request_line_or_a_log_without_its_layout_makes_the_key_uncertain` |
| 重写请求日志后目录同步失败（M458） | 只记日志，之后的记录写进可能被断电换回旧文件的新文件 | 记下未同步，下一条记录之前先同步目录，同步不了就不写并答已定的失败；`health.request_log` 为 `unsynced` | `matrix_a_request_log_whose_folder_sync_fails_after_the_rewrite_takes_no_record_until_it_syncs` |
| 用新键附着（M458） | 只记在内存里，重启后键答没执行，可以被别的方法复用 | 附着之后写一条同步的 `stamp`，重启后答已提交，别的方法用它冲突；同键重试照旧再附着一次，不写记录 | `matrix_an_attach_under_a_new_key_is_answered_after_restarts` |

**新测试找到的缺陷。** 目录屏障的扫描找到一处：检查点布局链接之后目录同步失败（结果不明），重试时轮转先发布新的一代，再只删掉旧的布局文件，于是第一次写的检查点日志与包没有任何布局指着，启动按原则留下并报告。现在 `forget_older_layouts` 在新的一代落盘之后用启动时的 `collect`：旧布局点名而新布局不点名的文件先删并同步目录，再删旧布局。修前的同一扫描在第 14 次目录同步失败时就有这个问题，与缺口 1 的修正无关。内存不足的扫描还找到两处在失败展开时析构 JSON 树而结束进程（`Persistence::publish` 的临时对象与 `rotate` 的检查点记录），都改成先转成文本。

**页面：恢复中 Worker 再次退出。** 以前恢复进行中的第二次退出只是加入正在跑的恢复：正在接手的编辑问状态失败，报告“may not have been applied”后就从队列里拿掉，已经接到新 Worker 上的文档没有人再恢复。现在 `settleLostCommit` 认得 Worker 退出（`interrupted`），`CommitQueue` 把正在处理的那一个连同后面的全部原样留在新队列的丢失列表里，不报告；已经发出的那个保留发出时的字节与键。`RecoveryRuns`（Workspace 的 `RecoveryCoordinator` 持有）在一次恢复进行中收到新的丢失时再跑一遍，第二遍按旧 id 逐个恢复，只跳过新 Worker 答“已经打开”的文档（评审之后的改法，见下）；第一遍里因为 Worker 退出而失败的文档不报告，由第二遍报告。

| 测试 | 情形 | 期望 |
|---|---|---|
| `a second worker exit while the interrupted edits are settled leaves them, unchanged, for the next restart` | 第 1 个 Worker 在提交时退出，第 2 个在问状态时退出，期间又排了一个编辑，第 3 个回答 | 第二遍按序“applied again”、两个“applied after restart”，重发的字节与键与第一次相同 |
| `a waiting edit whose send meets a second exit is settled after the next restart by its key, never twice` | 等待中的编辑在恢复的文档上发出时 Worker 退出 | 下一遍按它发出时的键查到已提交，只发过一次 |
| `RecoveryRuns`（3 个） | 一遍进行中的多次丢失、结束后的丢失、一遍抛出 | 只多跑一遍；重新从第一遍开始；不挡后面那遍 |

**界面。** 读不了的恢复目录与未同步的请求日志各有一句说明（`healthText`），截图见里程碑记录。

**评审之后的修正。** 合入前的独立评审（gpt-6.2-sol，effort max，`/Volumes/dopame/offload/m460/gpt-review.md`）找到的问题逐条对照代码核实，成立的先写在修前失败的测试（修前输出在 `/Volumes/dopame/offload/m460/before-review-fixes.txt`），再修。

| 问题 | 以前 | 现在 | 测试 |
|---|---|---|---|
| 启动在读到的内容落盘之前就删文件 | 启动时目录同步失败只记日志，照样收旧代、完成退役、清空文件；断电可能丢掉新布局的名字而留下删除，文档整个不见 | 启动先同步目录与请求日志，任一失败就什么也不删、不压缩，请求日志在目录同步成功之前不写（`request_log: unsynced`） | `matrix_a_start_that_cannot_sync_the_folder_removes_nothing_a_lost_layout_would_need`、`matrix_a_start_that_cannot_sync_the_request_log_finishes_no_retirement` |
| 请求日志最后一行完整但校验不对 | 当作没写完的追加截掉，键读作没执行 | 完整的坏行是损坏，键为不明，行留在原处；只有写到一半的行才截 | `matrix_a_whole_last_request_line_that_fails_its_checksum_is_damage_not_a_torn_write` |
| 截掉之前的副本没有落盘 | 副本或它的目录同步失败后，下一条记录直接截短 | 下一条记录之前重做副本并同步，做不到就不写 | `matrix_an_unfinished_request_record_whose_copy_was_not_synced_is_copied_again_before_it_is_cut` |
| 截断恢复之后收旧代 | 打开损坏布局的有效前缀后，只有旧布局点名的文件被删 | 打开的布局读不完整时，新布局把旧布局点名的文件留作保留文件，显示在 Recovery Files | `matrix_a_truncated_recovery_keeps_the_files_older_layouts_name` |
| 旧布局旁边的孤立日志 | 有旧布局时，没有布局点名的恢复日志不算证据，键读作没执行，重试再恢复一次 | 读得完整的布局旁边有内容的未点名文件，使点名这个日志的预留为不明 | `matrix_a_recovery_log_without_its_layout_beside_an_older_layout_makes_the_key_uncertain` |
| 对已打开的文档附着 | 不写印记，重启后别的方法可以用这个键再建一份文档 | 两条附着路径都写印记，跳过的只有已记为已提交的键，槽在写之前建好 | `matrix_an_attach_to_a_document_already_open_is_answered_after_restarts` |
| 页面：答复之后 Worker 退出 | 补全或应用回执时 Worker 退出，编辑按没发出处理，下一次恢复用新键再发，执行两次 | 按发出时的键与字节留给下一次恢复 | `a waiting edit the worker committed but whose receipt meets a second exit is settled by its key, never sent again` |
| 页面：重发遇到新 Worker | 新 Worker 答 `document … not found`，重发被当作拒绝，编辑丢掉 | 先判断 Worker 是否换了，换了就留给下一次恢复 | `a re-send that the next worker answers with an unknown document waits for the next restart instead of being dropped` |
| 页面：以新 id 恢复后再次退出 | 第二遍按 `journal.list` 的旧 id 过滤，跳过已被上一个 Worker 改名的文档 | 第二遍逐个恢复，只跳过“已在本 Worker 打开”的拒绝 | `openOnWorker` 的单元测试 |
| 页面：一遍恢复结束时的丢失 | 结束与清标记之间报告的丢失不再跑一遍 | 结束的同一步清标记 | `RecoveryRuns` 新测试 |

测试本身也加强了：每个键的逻辑记录数按日志里不同的版本数算，同一日志里执行两次会数出两个；启动中被杀的一行要求至少 12 个情形第二次启动也在同一处被杀（实际 33 个情形中 17 个）；`fsync` 报 EIO 的一行在 Worker 还在运行时取断电结果，到盘与没到盘的预期版本分别断言，不再被析构时的同步合成一种。

**测试数。** 原生 970 → 994 个，页面 625 → 637 个。

**时延。** 对 main `b219bf93`（`/Volumes/dopame/offload/m460/before` 的构建）交替各跑 3 次 `editor-bench --commit-latency`（每个请求都带键），plain 的 p50 范围都与 main 重叠或更低（stroke8 main 20.86–22.11 ms、本分支 17.78–20.10 ms；paste8 161.00–198.87 对 179.38–185.67 ms），没有回退，所以没有再比指令数。数字见里程碑记录。

**没有做的。** 读不出键的损坏行只让 `request.status` 答 `uncertain`，不挡同键的重放：挡住会让请求日志损坏之后永远不能新建，所以这种损坏下同一个键的请求仍可能执行第二次。损坏的退役行只按读得出的键处理，不再当作退役。请求日志有损坏时不再压缩，读不出键的损坏会让没有记录的键一直答 `uncertain`。检查点写完日志、布局还没落盘时被杀（或布局链接后目录同步失败、之后没有重试），检查点日志没有布局指着，启动照 §6.116 的原则留下并报告，可以在 Recovery Files 里清理。nlohmann JSON 析构时要分配内存，失败展开中析构 JSON 树会结束进程：发布与检查点的路径已改，提交答复的路径上还有（内存不足的扫描在答复里停下），Worker 退出后页面按恢复处理。评审里没有修的：一个键名里的字节被改成另一个看似合法的键名时认不出；读不出键的损坏只挡 `request.status` 不挡重放（见上）；校验正确但内容不合格式的请求记录照旧跳过；内存不足时退役记录的准备与分类可能没有记下（M455 起就是这样）；附着的印记写失败时仍答成功（重跑会再附着一次）；每个建过文件的文档在 Journal 里留一个只读标志，关闭后不回收；截短未同步的文件在断电模型里总取旧内容；目录屏障扫描在请求失败处停下；内存不足的扫描把提交答复路径的结束当作边界；打开的杀点行没有压缩与冷启动后的重数；修订（amend）各分配阶段与页面多次重启的加载窗口没有测。§6.120 列的其余各项不变。

## 7. 测量

**共同条件**（下面各小节只写与此不同的部分）：

- 机器：Apple M4（4 性能核 + 6 能效核，共 10 核），Apple clang 21.0.0，Release `-O2`；macOS 26.5（§7–§7.3）/ 26.5.2（§7.4–§7.6）。同机始终有其他会话（编译等），负载按小节注明。
- 被测对象：`editor-bench` 进程内调用（`editor_ops` 等库里的算子与 `editor_service` 的 `Service::handle`，含 JSON 解析 / 序列化、journal 哈希与 `fsync`），**不经过管道，也不是 `acdev` 运行时里的 Worker**，没有运行时二进制、也没有 Backend 的 Bun/Node 参与（唯一例外是 §7 的“经真实进程与管道”表）。`worker_ms` 与外部墙钟只差 JSON 序列化后的几微秒，表中不重复列。
- 统计：除另注外，10 线程 3 轮 × 15 次，表中是 3 轮中位数的中位数与 3 轮里的最小单次；`edit.commit` 含 journal（新瓦片 SHA-256 + `fsync`）、回执与快照。
- 共用场景：“照片类”图像 = 程序生成（渐变 + 正弦纹理 + ±4 噪声）；“照片层”= 它用 `write_pixels` 写入（每块瓦片单独一份，全不透明）；“羽化椭圆”= §7.4 的椭圆 `200,150 3600×2700` 羽化 40（192 块里 40 块空、85 块全 255、67 块边缘逐像素 k）。

```bash
tools/build-native.sh
native/build/editor-bench --iterations 15 --dump native/build/bench-export.png
```

导出的 `bench-export.png` 另外用 Python 逐块核对过 CRC（`zlib.crc32`）、用 `zlib.decompress` 解开 IDAT（会校验 adler32）并检查长度 = `h·(4w+1)`，再用 `sips -g pixelWidth` 读取，都通过。

场景（`bench/bench.cpp`）：4096² 文档，底层是照片类图像（经 `document.open_png` 打开），其上 4 层：空的 Paint 层、整层填充的 multiply / screen(0.7) / overlay(0.35) 层 —— 合成时 5 层都参与。笔刷：size 100、hardness 0.8、2000 个印点从 (0,0) 均匀排到 (4096,4096)。

负载：同机在编译（`rustc`），负载在 5–60 之间波动，单次窗口之间同一指标能差 ±50%。“最终”数据是 2026-11-21 20:18–20:20 的 3 轮（每轮开始前等 1 分钟负载 < 6，轮内负载 5.8–8.4）。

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

级别 3 比 6 快 3.4 倍、文件大 12%，交互式编辑器的导出选 3（改 `kPngDefaultLevel` 即可）。

经真实进程与管道（`editor-bench --worker native/build/editor-worker`：bench 拉起 Worker，读写真 DPF1 帧；“往返”= 写请求帧到读完响应帧）：

| 场景 | 往返中位数 | 其中 `worker_ms` |
|---|---|---|
| `edit.commit` 笔刷（2000 印点） | 6.1 ms | 5.8 ms |
| `layer.read` 全图层 64 MiB | 11.4 ms | 1.7 ms（其余是管道传输，整体约 5.9 GB/s） |
| `layer.read` 256×256 | 0.06 ms | 0.01 ms |

笔刷算子的线程扩展（`apply_stroke` 空图层，60 次中位数，20:17 负载 ~6）：1 线程 14.3 ms，2 线程 7.2，4 线程 3.7，6 线程 3.5，8 线程 2.8，10 线程 2.7。前 4 个线程（性能核）线性；10 线程是单线程的 5.3 倍，约为 4P+6E 理论能力的 80%。

SHA-256 吞吐（单核，64 MiB）：ARMv8 SHA2 路径 2.0 GB/s，可移植路径 0.35 GB/s。

### 7.1 油漆桶与渐变

2026-11-21 21:50，**负载 7–9**（结果偏保守）；3 轮之间中位数差 < 5%。

```bash
tools/build-native.sh
native/build/editor-bench --fill --iterations 15                 # 4096²
native/build/editor-bench --fill --iterations 7 --size 8192      # 8192²
native/build/editor-bench --fill --iterations 7 --threads 1      # 单线程对照
```

场景：白底 = `fill_raw` 的白色图层（所有内部瓦片共享一块）；“不共享瓦片”= 用 `write_pixels` 写入的全白图层（每块瓦片单独一份，相当于打开一张白色 PNG）；噪声图 = 每通道独立均匀分布 `92..164`、alpha 255，种子在中心并设为 `(128,128,128)`，tolerance 32 时连续区域是一个带大量孔洞的连通块，覆盖 69.5% 像素（4096² 中 11,663,832 个）；渐变 = linear `(0,0)→(4096,2048)`，from `(255,120,0,255)` to `(0,60,255,128)`，opacity 0.9。

| 场景（4096²，10 线程） | 中位数 | 最小 |
|---|---|---|
| `flood_fill` 算子，白底，连续，tolerance 0（目标 < 200 ms） | **0.90 ms** | 0.81 ms |
| `flood_fill` 算子，白底但瓦片不共享 | 3.2 ms | 3.0 ms |
| `flood_fill` 算子，噪声图，tolerance 32，连续 | **24 ms** | 23.5 ms |
| `flood_fill` 算子，噪声图，tolerance 32，全局 | 5.5 ms | 5.3 ms |
| `apply_gradient` 算子，linear，不透明图层（含 256 块 COW） | **8.1 ms** | 7.8 ms |
| `apply_gradient` 算子，linear，空图层 | 8.1 ms | 7.6 ms |
| `edit.commit` `fill.flood` 白底（含 journal：1 块哈希 + `fsync`） | 1.3 ms | 1.2 ms |
| `edit.commit` `fill.flood` 噪声图 tolerance 32（256 块哈希） | 28.5 ms | 27.8 ms |
| `edit.commit` `gradient.apply` linear（白底文档） | 12.7 ms | 12.3 ms |
| 以上三者的 `edit.undo` | 0.26–0.38 ms | |

- 8192²（7 次中位数）：白底连续 2.9 ms，不共享瓦片 12.1 ms，噪声连续 92 ms，噪声全局 22 ms，linear 渐变 32 ms；`edit.commit` 噪声 120 ms、渐变 57 ms。
- 单线程（4096²）：白底 2.2 ms，噪声连续 146 ms（10 线程快 6.1 倍），噪声全局 36 ms，渐变 47 ms（5.8 倍）。
- 白底连续填充快：全匹配瓦片只在瓦片层面传播，结果瓦片按源瓦片分组共享；剩下的是每块瓦片一次 64K 像素的匹配判断（同一块共享瓦片在每个槽位各判断一次，没有按指针缓存）和约 32 轮调度；这一项没有单独 profile。

### 7.2 画布大小与图像大小

2026-11-21 22:13，负载 5.9–6.7。

```bash
tools/build-native.sh
native/build/editor-bench --resize --iterations 15              # 源 4096²
native/build/editor-bench --resize --iterations 5 --threads 1   # 单线程对照
```

场景：“5 层”= 照片层 + 空层 + 3 个 `fill_raw` 纯色层（与 §7 的 5 层文档相同：`(250,200,120,160)`、`(20,60,140,200)`、`(128,30,220,255)`）；“5 个照片层”= 5 份独立的照片层（最坏情况：没有可共享的瓦片）。画布扩展都带 `fill` 白色（只作用于底层）。

| 场景（10 线程） | 目标 | 中位数 | 最小 | 单线程 |
|---|---|---|---|---|
| `resample_layers` 4096² → 2048² bicubic，1 个照片层 | < 60 ms | **7.4 ms** | 6.3 ms | 36.2 ms |
| `resample_layers` 2048² → 4096² bicubic，1 个照片层 | < 120 ms | **14.4 ms** | 11.1 ms | 61.2 ms |
| 同上 bilinear（缩小 / 放大） | | 6.2 / 12.1 ms | 4.9 / 9.2 ms | 26.6 / 47.9 ms |
| 同上 nearest（缩小 / 放大） | | 1.3 / 3.6 ms | 1.0 / 2.8 ms | 3.9 / 14.9 ms |
| 4096² → 1000² bicubic（放宽 4.1 倍，每轴 ~17 个权重） | | 9.8 ms | 8.1 ms | 40.8 ms |
| 5 层 4096² → 2048² bicubic（纯色层走共享均匀瓦片） | | 8.2 ms | 6.6 ms | 36.0 ms |
| 5 个照片层 4096² → 2048² bicubic | | 39.9 ms | 35.1 ms | 189 ms |
| `resize_canvas` 5 层 4096² → 5000²，居中（偏移 452，非对齐） | ≪ 100 ms | **4.4 ms** | 4.0 ms | 7.8 ms |
| `resize_canvas` 5 层 4096² → 5000²，左上（偏移 0，只搬指针） | | 0.31 ms | 0.25 ms | 0.43 ms |
| `resize_canvas` 5 层 4096² → 5120²，居中（偏移 512，对齐） | | 0.22 ms | 0.17 ms | 0.06 ms |
| `resize_canvas` 5 个照片层 4096² → 5000²，居中 | | 15.0 ms | 13.2 ms | 26.6 ms |
| `edit.commit` `canvas.resize` 5 层居中（照片层 400 块新瓦片的 SHA-256） | | 15.8 ms | 14.4 ms | |
| `edit.commit` `canvas.resize` 5 层左上 | | 2.6 ms | 2.2 ms | |
| `edit.commit` `image.resize` 1 层 4096² → 2048² bicubic | | 9.0 ms | 8.2 ms | |
| `edit.commit` `image.resize` 1 层 2048² → 4096² bicubic | | 19.9 ms | 17.8 ms | |
| `edit.commit` `image.resize` 5 层 4096² → 2048² bicubic | | 9.8 ms | 9.0 ms | |
| 以上各项的 `edit.undo` | | 0.19–1.6 ms | | |

- 对齐的画布扩展单线程反而更快（0.06 对 0.22 ms）：每块瓦片只是一次指针拷贝，唤醒 9 个工作线程比工作本身贵。没有加“小任务直接在调用线程跑”的分支。
- 画布居中 5 层的 4.4 ms 几乎全是照片层（400 块瓦片的逐行复制 + bounds 扫描）；3 个纯色层按 §6.8 共享均匀瓦片。
- commit 比算子多出的主要是新瓦片的 SHA-256（居中画布：照片层 400 块 = 100 MiB；放大：256 块 = 64 MiB）。
- undo 只安装旧状态 + 摘要缓存命中，0.2–1.6 ms（5 层时要为 5 个图层 × 256–400 块瓦片生成 journal 行）。

### 7.3 自由变换

2026-11-21 22:30，负载 5.5–6.0。照片层 4096²；旋转绕画布中心，50% 缩放把图像放在画布中央（`e = f = 1024`），200% 放大以中心为不动点（只计算画布内的部分，仍是全画布 1600 万像素）。

```bash
native/build/editor-bench --transform --iterations 15
native/build/editor-bench --transform --iterations 5 --threads 1
```

| 场景（4096²，10 线程） | 目标 | 中位数 | 最小 | 单线程 |
|---|---|---|---|---|
| `transform_raster` 旋转 15° bicubic | < 150 ms | **36.1 ms** | 33.4 ms | 184 ms |
| `transform_raster` 缩放 50% bicubic | < 60 ms | **11.9 ms** | 11.4 ms | 60.3 ms |
| 旋转 15° bilinear / nearest | | 26.5 / 12.0 ms | 25.2 / 8.9 ms | 132 / 42.9 ms |
| 缩放 50% bilinear / nearest | | 8.8 / 3.5 ms | 8.4 / 2.7 ms | 45.5 / 11.7 ms |
| 旋转 15° + 缩放 30% bicubic（放宽 3.3 倍，通用路径，每像素约 14×14 抽头） | | 40.9 ms | 33.9 ms | 191 ms |
| 放大 200% bicubic | | 42.2 ms | 36.6 ms | 185 ms |
| `edit.commit` `layer.transform` 旋转 15° bicubic（含 256 块新瓦片 SHA-256） | | 43.8 ms | 39.2 ms | |
| `edit.commit` `layer.transform` 缩放 50% bicubic | | 14.8 ms | 12.9 ms | |
| 以上的 `edit.undo` | | 0.39–0.48 ms | | |

第一次测量（固定抽头路径与 16 字节向量之前，同机负载 20–35）旋转 15° 中位数 135 ms、最小 81 ms，接近目标，所以做了 §8 的 profile；上表是最终版本在负载约 6 时的数据。

### 7.4 选区

2026-11-21 23:18–23:19，负载 2.4–3.9。**只跑了 1 轮**：10 线程 15 次、单线程 5 次，给中位数与最小单次。

```bash
tools/build-native.sh
native/build/editor-bench --selection --iterations 15
native/build/editor-bench --selection --iterations 5 --threads 1
```

场景：4000×3000 文档里的椭圆 `x=200, y=150, w=3600, h=2700`，`antialias: true`（羽化 40 后非零包围盒 `146,96 3708×2808`）；魔棒图像 1920×1080：照片类（种子在中心，tolerance 32 的连续区域 500×288）与 §7.1 的均匀噪声 `92..164`。

| 场景 | 中位数 | 最小 | 单线程中位数 |
|---|---|---|---|
| 椭圆光栅化 + 组合，无羽化（4000×3000） | 1.26 ms | 1.18 ms | 5.97 ms |
| **`selection.set` 椭圆 + `feather: 40`**（σ = 20，121 抽头，4000×3000） | **10.7 ms** | 10.5 ms | 61.2 ms |
| `selection.feather 40`（对上面无羽化的椭圆） | 9.9 ms | 9.7 ms | 56.2 ms |
| 全选 + 羽化 40（4000×3000，只有四条边需要完整计算） | 7.9 ms | 7.7 ms | 42.4 ms |
| `edit.commit` `selection.set` 椭圆 + 羽化 40（含变化掩码瓦片的 SHA-256、journal `fsync`、回执） | 11.1 ms | 10.9 ms | 61.6 ms |
| 它的 `edit.undo` | 0.04 ms | 0.04 ms | |
| `selection.read` 整个羽化椭圆（3708×2808 = 10.4 MB r8，Worker 内部） | 0.17 ms | 0.14 ms | |
| `edit.commit` `stroke.apply` 在羽化椭圆选区内（2000 印点 size 100，白底） | 3.7 ms | 3.65 ms | |
| **`selection.wand` 照片类 1920×1080，tolerance 32，连续** | **0.46 ms** | 0.44 ms | 0.79 ms |
| 同上，全局 / tolerance 0 连续 / tolerance 0 全局 | 0.33 / 0.17 / 0.23 ms | | |
| `selection.wand` 噪声图 1920×1080，tolerance 32，连续 / 全局 | 4.3 / 0.79 ms | 4.2 / 0.78 ms | 16.8 / 4.2 ms |
| `edit.commit` `selection.wand` 照片类 tolerance 32 | 0.55 ms | 0.52 ms | |

- 羽化 10 线程比单线程快 5.7 倍。commit 比算子多出的 0.4 ms 是 67 块边缘掩码瓦片的 SHA-256（内部的共享全 255 瓦片摘要早已缓存）。
- `selection.read` 的 0.17 ms 是 `make_blob` 复用上一次释放的内存之后的数字；第一次（新页缺页）是 4.0 ms（表中的最大值）。过管道按 §7 的 ~5.9 GB/s 估算约 2 ms，没有单独测。
- 魔棒复用油漆桶的区域查找，成本与 §7.1 同量级（照片类区域小，主要是一次 1×1 的参考色读取与少量瓦片的扫描线）。

### 7.5 调整

2026-11-22 00:00，1 分钟负载 5.5–6.4（等负载降到 8 以下才开始）。被测算子 `apply_adjustment`。单线程 2 轮 × 7 次，给两轮的中位数。

```bash
tools/build-native.sh
native/build/editor-bench --adjust --iterations 15
native/build/editor-bench --adjust --iterations 7 --threads 1
```

场景：4000×3000 照片层（192 块瓦片）。每次从同一个原图层的拷贝开始，所以时间**包含**全部 192 块瓦片的 COW 克隆（48 MB `memcpy`），与真实提交相同。选区 = 羽化椭圆。参数：色阶 30/220、γ 1.7、输出 10/240；色相饱和度 73 / 40 / −20。

| 场景（4000×3000） | 10 线程中位数 | 最小 | 单线程（两轮中位数） |
|---|---|---|---|
| 反相（查表） | **2.1 ms** | 1.98 ms | 10.1 / 10.6 ms |
| 去色（SoA 浮点） | **3.4 ms** | 3.10 ms | 18.3 / 18.6 ms |
| 阈值 128（整数亮度 + 查表） | **2.5 ms** | 2.47 ms | 12.6 / 17.4 ms（第二轮有干扰，最小 13.4） |
| 色阶（查表，含 `powf` 建表） | **2.1 ms** | 1.95 ms | 10.4 / 10.6 ms |
| 色相饱和度（SoA 浮点，3 次除法） | **7.8 ms** | 7.60 ms | 44.2 / 44.7 ms |
| 反相，羽化椭圆选区 | 1.65 ms | 1.56 ms | 7.4 / 7.5 ms |
| 去色，羽化椭圆选区 | 2.65 ms | 2.37 ms | 13.6 / 13.7 ms |
| 阈值，羽化椭圆选区（建 2 × 256 行表） | 2.16 ms | 1.88 ms | 9.1 / 9.2 ms |
| 色阶，羽化椭圆选区（建 256 行表） | 1.68 ms | 1.59 ms | 7.3 / 7.4 ms |
| 色相饱和度，羽化椭圆选区 | 5.9 ms | 5.57 ms | 31.9 / 32.3 ms |
| 反相 `fill_raw` 白底（165 块内部瓦片共享，只算 1 次 + 27 块边缘） | 0.25 ms | 0.24 ms | 1.12 ms |
| `edit.commit` `adjust.apply` 反相（含 192 块新瓦片 SHA-256、journal `fsync`、回执） | 5.6 ms | 5.25 ms | |
| 它的 `edit.undo` | 0.30 ms | 0.26 ms | |
| `edit.commit` `adjust.apply` 色相饱和度 | 11.5 ms | 10.9 ms | |
| 它的 `edit.undo` | 0.28 ms | 0.26 ms | |

- 色相饱和度 10 线程比单线程快 5.7 倍；查表类只有 ~5 倍（每像素只有 3 次查表，克隆 48 MB 与内存带宽占比更大；推测，没有单独测克隆）。
- 带选区更快：40 块空瓦片不处理也不克隆，部分覆盖的瓦片只有在有 `A ≠ 0 且 k ≠ 0` 的像素时才克隆。
- commit 比算子多出的约 3.5 ms 是 192 块新瓦片（48 MB）的 SHA-256 与 journal；undo 只安装旧状态（摘要缓存命中）。
- 后加的三种 kind 与裁剪：2026-11-22 另一轮，1 分钟负载 3.3–3.6，10 线程 1 轮 × 15 次，没有跑单线程，命令同上（裁剪也在 `--adjust` 里）。曲线表 `lut[i] = i·i div 255`，亮度/对比度 40/60，色调分离 4；都走查表路径，与反相 / 色阶同量级（同一轮里反相 2.02 ms、色相饱和度 8.15 ms 作对照）：

  | 场景（4000×3000，10 线程） | 中位数 | 最小 |
  |---|---|---|
  | 曲线（查表） | **2.05 ms** | 1.89 ms |
  | 亮度/对比度（查表） | **1.96 ms** | 1.90 ms |
  | 色调分离 4（查表） | **1.97 ms** | 1.92 ms |
  | 曲线，羽化椭圆选区 | 1.59 ms | 1.54 ms |
  | 亮度/对比度，羽化椭圆选区 | 1.56 ms | 1.51 ms |
  | 色调分离，羽化椭圆选区 | 1.56 ms | 1.52 ms |
  | `edit.commit` `adjust.apply` 曲线（JSON 里 256 项表） | 5.48 ms | 5.21 ms |
  | `edit.commit` 亮度/对比度 | 5.33 ms | 5.17 ms |
  | `edit.commit` 色调分离 | 5.30 ms | 5.18 ms |
  | 以上三个的 `edit.undo` | 0.28–0.29 ms | 0.27 ms |
  | `edit.commit` `canvas.crop` → 3000×2000 at (500, 500)（1 层 + 渐变蒙版 + 羽化椭圆选区，非对齐） | **4.30 ms** | 4.20 ms |
  | 它的 `edit.undo` | 0.61 ms | 0.57 ms |
  | `edit.commit` `canvas.crop` → 3584×2560 at (256, 256)（同上，256 对齐，内部瓦片共享） | **0.62 ms** | 0.45 ms |
  | 它的 `edit.undo` | 0.57 ms | 0.49 ms |

  裁剪不对齐时要逐行复制约 24 MB 像素 + 6 MB 蒙版 + 6 MB 选区并对新瓦片算 SHA-256；对齐时只复制边缘瓦片。
- 没有做 profile：最慢的色相饱和度单次 7.8 ms，对一次性的破坏性调整已足够；记忆化或更窄的 SoA 没有尝试。

### 7.6 图层蒙版与移动像素

2026-11-22 03:03–03:06，1 分钟负载 2.3–3.9。单线程 1 轮 × 7 次（“跟随图层”几行是 10 线程 5 次、单线程 3 次）。

```bash
tools/build-native.sh
native/build/editor-bench --mask --iterations 15
native/build/editor-bench --mask --iterations 7 --threads 1
```

场景（4000×3000）：照片层（192 块瓦片）；笔画 = 1000 个印点从 (0,0) 均匀排到 (4000,3000)，size 100、hardness 0.8、黑色；羽化椭圆作为选区，或用 `mask.add from: selection` 变成缺省 0 的蒙版；“渐变蒙版”= 在 `reveal_all` 蒙版上画一条对角黑→白渐变（192 块全部存储、逐像素不同，最坏情况）。合成 = 照片层 + 4 个整层填充层（multiply 1.0 / screen 0.7 / overlay 0.35 / normal 0.8），“5 个蒙版”时每层各一个不同的渐变蒙版。

| 场景（4000×3000） | 10 线程中位数 | 最小 | 单线程中位数 |
|---|---|---|---|
| **蒙版上 1000 印点笔画**，`reveal_all`（碰到的瓦片从缺省值新建） | **1.5 ms** | 1.44 ms | 8.1 ms |
| 同上，全部存储的渐变蒙版（碰到的瓦片复制） | 1.5 ms | 1.46 ms | 8.4 ms |
| 同上，羽化椭圆选区内 | 1.2 ms | 1.12 ms | 5.9 ms |
| `edit.commit` 蒙版笔画（含解析 2000 个坐标、蒙版瓦片 SHA-256、journal `fsync`、回执） | 2.0 ms | 2.00 ms | 9.2 ms |
| 它的 `edit.undo` | 0.06 ms | 0.05 ms | 0.06 ms |
| **`mask.apply`**，羽化椭圆蒙版（107 块要乘，85 块全 255 不动） | **1.2 ms** | 1.12 ms | 6.1 ms |
| `mask.apply`，渐变蒙版（192 块全部要乘） | 2.1 ms | 1.93 ms | 9.5 ms |
| 对照：同一图层拷贝 + 192 块瓦片 COW 克隆（48 MB `memcpy`） | 1.1 ms | 1.07 ms | 1.1 ms |
| `edit.commit` `mask.apply`（羽化椭圆蒙版） | 3.1 ms | 3.02 ms | 17.4 ms |
| **`pixels.move`**，羽化椭圆选区，`(137, -89)` | **6.9 ms** | 6.67 ms | 37.1 ms |
| 同上，带 `fill` | 9.0 ms | 8.73 ms | 49.4 ms |
| 其中选区平移（`translate_selection`） | 0.94 ms | 0.90 ms | 5.7 ms |
| `edit.commit` `pixels.move`（含选区平移、变化瓦片的 SHA-256、journal `fsync`、回执） | 11.0 ms | 10.82 ms | 61.4 ms |
| 它的 `edit.undo` | 0.38 ms | 0.35 ms | 0.31 ms |
| **合成 5 层，每层一个渐变蒙版** | **25.3 ms** | 25.02 ms | 153.4 ms |
| 对照：同样 5 层，没有蒙版 | 25.0 ms | 24.50 ms | 148.4 ms |
| 跟随 `layer.transform` 旋转 15° bicubic（渐变蒙版，全部逐像素） | 55.7 ms | 54.98 ms | 264 ms |
| 跟随 `layer.transform`，羽化椭圆蒙版（内部整块走均匀捷径） | 33.7 ms | 33.05 ms | 255 ms（捷径之前测的） |
| 跟随 `image.resize` 50% bicubic（渐变蒙版） | 2.9 ms | 2.83 ms | 14.9 ms |
| 跟随 `layer.translate (137, -89)`（渐变蒙版） | 1.2 ms | 1.18 ms | 7.1 ms |

- 蒙版让合成多 1–4%（10 线程 1.3%，单线程 3.4%）：每像素多一次 `u8 → float` 与一次乘法，仍是 4 路向量化；全 255 / 全 0 的蒙版瓦片零成本（走原路径 / 整块跳过）。
- 蒙版上的笔画比 §7 的像素笔画（2000 印点 4096²，约 3.4 ms；印点数与画布都不同，只能粗略比较）便宜：只有 1 个通道，写回是一次乘加，不是 source-over。
- `mask.apply` 的下限就是 COW 克隆（1.1 ms）；192 块全部要乘时多约 1 ms。
- `pixels.move` 是逐像素标量代码（洞 + 浮动合成，含 2–3 次除法），10 线程快 5.4 倍；没有为“完全选中的内部”做整块捷径（§10）。commit 比算子多出的约 4 ms 推测主要是新像素瓦片（几乎全部 192 块）的 SHA-256 与 journal，没有单独测。
- 自由变换的蒙版是 double 逐像素 16 抽头，是这组里最慢的；只在提交 `layer.transform` 时发生一次（页面的实时预览不经过 Worker）。羽化椭圆那一行的单线程数字是加均匀捷径之前测的，10 线程数字是之后的。

### 7.7 打开 / 导出大图（里程碑 8）

`tools/measure-open.py <worker> <图像>`：经 stdio 帧直接驱动 Worker（不经页面与 Backend），`footprint` 取 phys_footprint，峰值是 `ru_maxrss`。macOS 26.5.2，安静时（负载 < 6，避开编译）交替跑旧 / 新两轮，取第二轮。旧 = 提交 `64a33dd` 的 Worker（`document.open_png` 整文件一帧），新 = 本里程碑。

| 场景 | 旧：打开 | 新：打开 | 打开后 footprint 旧 → 新 | 导出后 | 关闭文档后 | 峰值 RSS |
|---|---|---|---|---|---|---|
| 8192² 平滑 PNG（22 MiB） | 405–445 ms | 358–378 ms | 833 → 275 MB | PNG 1112 → 309 MB | 1105 → 73 MB | 1112 → 1082 MiB |
| 8192² 噪声 PNG（193 MiB） | 997–1037 ms | 620–627 ms | 1174 → 276 MB | PNG 1453 → 291 MB | — → 50 MB | 1453 → 1209 MiB |
| 8192² JPEG（13.8 MiB，质量 92） | 不支持 | 417–427 ms | — → 267 MB | JPEG → 277 MB | → 37 MB | 748 MiB |

- 上传（Worker 内）：25 块 8 MiB 共 174–179 ms（每块含 SHA-256 校验与 `pwrite`）；commit 0.3 ms（哈希已边收边算完）。
- 打开 = 解码 + 写瓦片 + journal 记录所有瓦片的 SHA-256（`hash_tiles`，线程池并行）。`sample` 火焰图（安静时的新 Worker）：解码（inflate + 反滤波 + 转换，单线程）142 个样本，SHA-256 130 个（分在 10 个线程上），`memmove` 51 个。
- 导出按条带进行（`encode_png_bands`）：每条带约 16 MiB 的过滤数据，合成 → 行滤波 → 分段并行 deflate（每段用前 32 KiB 作字典），写成一个 IDAT 块直接追加到资产文件（`AssetStore::open_output / append / close_output`，边写边算 SHA-256）；首块带 zlib 头，末块带 adler32。16384² 单层：峰值 RSS 3690 → 1883 MiB（PNG + JPEG 都导出时），只导出 PNG 时 1136 MiB（只打开 1124 MiB，导出只多 12 MiB），PNG 编码 1246 → 793 ms；64 个 IDAT 的结果用 `sips`（ImageIO 校验 CRC / adler）解码与原图逐像素相同。JPEG 仍要整张 RGB（3 字节 / 像素，16K 为 768 MiB），因为 stb 的编码器只接受整图；按条带直接合成进 RGB，省掉了整张 RGBA。

### 7.8 滤镜与接缝裁剪的算子提速（2026-11-25）

输出逐字节不变的提速：每项都在测试里保留旧实现作参考，在随机输入上逐字节比较；`editor-bench` 打印的摘要前后相同。测法：旧（`11d4705`）与新的 `editor-bench` 交替各跑 3 轮，每轮 5 次，取 3 轮中位数的中位数。同机有其他会话在编译，负载很高，按行注明（`uptime` 的 1 分钟负载，每轮开始时）。

| 场景（`editor-bench --filter`，2048×1536 照片类，10 线程） | 旧 | 新 | 3 轮中位数（旧 / 新） | 负载 |
|---|---|---|---|---|
| 中间值 r3，整层 | 149.0 ms | 30.3 ms | 512.8 / 133.0 / 149.0 → 26.5 / 30.3 / 34.2 | 17–64 |
| 中间值 r3，羽化椭圆选区 | 133.3 ms | 26.1 ms | 272.0 / 129.5 / 133.3 → 23.0 / 26.1 / 26.2 | 同上 |
| 对照：高斯 r8，整层（未改） | 18.8 ms | 15.7 ms | 53.1 / 13.7 / 18.8 → 16.6 / 13.0 / 15.7 | 同上 |

- 中间值（§6.30）：旧版每个像素、每个通道从 0 扫到中位数，不透明图层的 alpha 每次都走 255 步；现在按 Huang 的办法跟踪中位数，整条窗口带都相同的通道（如 alpha）直接跳过。86 个 `--filter` 摘要在 6 次运行里全部相同。
- 方框行（§6.19，`box_row` / `box_rows`）：头尾钳位、中间直接取下标。`--filter`（10 线程）在负载 20–48 下看不出差别（高斯 r8 25.9 → 26.5 ms、方框 r10 17.3 → 18.2 ms，都在噪声内），86 个摘要不变；`--styles` 新增的 8 个摘要（每个效果的全部栅格）新旧相同，耗时同样在噪声内（全部效果 238 → 245 ms）。单线程下逐项计时（临时程序，同一份源码分别链接旧 / 新 `libeditor_ops.a`，2048×1536，7 次中位数，交替 3 轮，负载 21–28）：

  | 单线程 | 旧 | 新 |
  |---|---|---|
  | `apply_filter` 方框 r10 | 27.98 ms | 27.42 ms |
  | `apply_filter` 高斯 r8 | 41.73 ms | 41.29 ms |
  | 图层样式 `gaussian_like_blur`（σ = 6.67，单平面） | 22.37 ms | 17.24 ms |
  | `focus_area_mask`（杂色 100） | 110.23 ms | 107.67 ms |

  滤镜的 `box_row` 每像素是 4 条互相独立的 float 加法链，瓶颈是加法的延迟，钳位本来就不在关键路径上，所以几乎没有收益；样式的 `box_rows` 是单通道 double 累加，去掉两个分支后快约 20 %。
- 接缝裁剪（§6.54）：`editor-bench --seam`（1920×1080 照片类，每项先不带线程池、再带 10 线程的池各 3 次）。旧二进制 = 同一份 bench 源码去掉线程池参数、链接 `11d4705` 的库（旧实现没有并行，两行跑的是同一段代码）。3 个输出摘要在 6 次运行里新旧相同。负载 21–33 的一组：

  | 场景 | 旧 | 新，1 线程 | 新，线程池 |
  |---|---|---|---|
  | 缩到 1336 宽（584 条） | 3178 ms（2047–4148） | 427 ms（323–458） | 211 ms（203–249） |
  | 缩到 1820 宽（100 条） | 344 ms（302–730） | 80 ms（75–88） | 50 ms（47–60） |
  | 放大到 2020 宽（100 条） | 445 ms（377–835） | 83 ms（80–93） | 51 ms（49–55） |

  旧实现在负载下变慢得多（每条接缝都要扫全图、复制两遍 RGBA）；开发中各跑一次、没有交替的两个单次是旧 1419 ms、新 1 线程 327 ms（与 §6.54 原来记录的 1.38 s 相当）。紧接着的第二组（负载 12–46，波动更大）：584 条旧 3207 ms → 新 955 / 859 ms，100 条缩小 552 → 170 / 153 ms，放大 779 → 202 / 162 ms。新实现剩下的时间约一半是四张平面的行内移动（`memmove`，每条接缝平均移动约 45 万个元素），另一半是代价图的增量更新（每条约 10.4 万格），后者是逐行串行的。

### 7.9 长任务期间的读与取消（`editor-bench --jobs --worker`，2026-11-25）

`editor-bench --jobs --worker <editor-worker> [--iterations N] [--read-threads N]` 拉起真实的 Worker 进程（管道 + DPF1 帧，不经 Backend、不在 `acdev` 运行时里），建 2048 × 1536 文档并加噪声，然后每轮：先单独跑一次径向模糊（Zoom、Best、数量 100），再跑一次同样的滤镜，同时每 16 ms 发一个 256 × 256 的 `layer.read`（瓦片对齐，轮流换位置）和一个 `composite.read`（`level` 2，256 × 256）；回复按 `request_id` 配对，往返时间从发出到读到回复帧。取消：滤镜开始 150 ms 后发 `job.cancel {transaction_id}`，量到 job 自己的回复和 `job.cancel` 回复的时间。旧 = `3ec32f1` 的 Worker，新 = 本节改动；旧新交替 3 轮，每轮每个二进制 3 次滤镜。机器同 §7，负载 12.8 / 15.0 / 17.7（同机有其他会话在编译），数字因此偏慢、偏散。

| | 旧（3 轮） | 新，读池 2（3 轮） |
|---|---|---|
| `layer.read` 往返 p50 | 351 / 382 / 385 ms | 0.19 / 0.21 / 0.21 ms |
| `layer.read` 往返 p95 | 638 / 699 / 712 ms | 16 / 20 / 19 ms |
| `composite.read` L2 往返 p50 | 352 / 383 / 385 ms | 1.95 / 1.98 / 2.21 ms |
| `composite.read` L2 往返 p95 | 638 / 700 / 713 ms | 28 / 34 / 32 ms |
| 滤镜 `worker_ms`：单独 / 同时有读 | 664 / 668，735 / 728，739 / 736 | 689 / 695，734 / 737，739 / 746 |
| 发 `job.cancel` 到 job 回复 p50 | 514 / 565 / 585 ms（滤镜照常做完，回复 ok） | 5.7 / 4.3 / 4.2 ms（`CANCELLED`） |
| 发 `job.cancel` 到它自己的回复 p50 | 与上一行相同（排在滤镜后面） | 0.2 / 0.5 / 0.8 ms |

旧 Worker 的读全部排在滤镜后面，往返就是滤镜剩余的时间。新 Worker 的 p95 尾巴是每次滤镜结束时的 1–2 个读：它们到达时主线程正在安装结果（历史移动、回执与快照、`heap relief`），所以尾巴的个数按 job 计、不随滤镜时长增加（第 3 轮负载更高、滤镜 1.4–1.8 s 时，读池 4 的 253 个读 p95 只有 0.33 ms）。

**读池大小**（同一批运行，`--read-threads` 1 / 2 / 4 交替）：`composite.read` L2 的 p50 在 1 个参与者（串行）时 3.2 / 3.3 / 3.4 ms，2 个时 1.95 / 1.98 / 2.21 ms，4 个时 2.85 / 1.76 / 1.58 ms；`layer.read`（一块瓦片的拷贝）三者都在 0.2–0.4 ms；滤镜的 `worker_ms` 在三种设置下与单独运行的差别都在噪声内（≤ 1–2 %）。读池再大也不再稳定变快，却多占 job 的核，所以默认 2。另一种做法“读和 job 共用主池、互相等 `call_mutex_`”不可取：径向模糊一遍就是一次 `parallel_for`，读要等几百毫秒，和旧 Worker 一样。

### 7.10 历史的字节预算（`editor-bench --loop journal-growth`，2026-11-26）

`editor-bench --loop journal-growth --size 2048 --iterations 1000 --history-limit 1000 [--history-budget 64] --hold 25`：进程内调用（不经管道、不在 `acdev` 运行时里，没有 Backend），2048² 白底 + 一个空图层，每步一笔 60 个印点的随机笔画（§6.28 同一基准）；步数上限放到 1000，让字节预算成为唯一的约束。`footprint` 列是进程自己读的 `phys_footprint`；`--hold` 在结束后停住进程，再用 `footprint <pid>` 与 `vmmap -summary <pid>` 从外面核对。机器同 §7，macOS 26.5.2，1 分钟负载 3.7–6.6。

| 步数 | 自动预算（2048 MiB）：历史步 / 历史字节 / footprint | 预算 64 MiB：历史步 / 历史字节 / footprint |
|---|---|---|
| 100 | 101 / 67.0 MiB / 98.6 MiB | 85 / 63.8 MiB / 96.5 MiB |
| 300 | 301 / 235.5 MiB / 272.3 MiB | 76 / 63.5 MiB / 97.3 MiB |
| 500 | 501 / 401.5 MiB / 443.0 MiB | 74 / 63.3 MiB / 97.4 MiB |
| 1000 | 1000 / 809.3 MiB / 864.9 MiB | 81 / 63.8 MiB / 97.4 MiB |

- 外部核对（第 1000 步之后）：`footprint` 864 MB（其中 `VM_ALLOCATE` 826 MB，3305 个区域）对 97 MB（`VM_ALLOCATE` 82 MB，330 个区域）；`vmmap -summary` 的 Physical footprint 863.6M（峰值 863.6M）对 97.4M（峰值 97.4M）。瓦片块是匿名 `mmap`（§6.18），被丢的历史瓦片立即归还，所以 footprint 与历史字节同步变平，不只是账面数字。
- 每步历史字节在 0.25–1.25 MiB（一笔碰到 1–5 块瓦片）；64 MiB 预算下历史稳定在 74–85 步，始终 ≤ 64 MiB。
- 测量代价（`history.list` 整个请求，含 JSON 与 `measure_history`）：2048²、64 MiB 预算 0.16–0.34 ms；2048²、1000 步 0.2–2.8 ms（一次 5.6 ms 的离群值）；8192²、300 步（562 MiB 历史）1.8 ms。commit 里的裁剪多做一次同样的测量。
- 恢复不受影响：两种预算下 `document.recover` 都是 12 ms、64 条记录、128 块瓦片（历史本来就不恢复）。
- 在运行的编辑器里（运行时 `build/bin/acdev-next-8651fb4-f7ac8ab`，Backend Bun 1.4.5，同一台 M4）：首选项 History Memory 设为 32 MiB，4096² 白底文档用 300 px 画笔经 `acdev input` 画 40 笔，Worker（pid 95124）`footprint` 31 MB → 112 MB（`vmmap` Physical footprint 112.0M，峰值 112.8M）；History 面板菜单显示 `History: 32 MiB of 32 MiB`，只剩 6 步，第 0 步的源被保留成 `History Brush Source` 快照（画笔图标跟着移过去），用历史记录画笔从它画回的是白色。Edit ▸ Purge ▸ Histories 的对话框显示 `History holds 32 MiB in 1 document`，状态栏 `Purged 6 history states (32 MiB) from 1 document.`，footprint 112 → 89 MB（被丢的块先进 16 MiB 的瓦片块缓存，§6.18）。打开一个 16384² × 8 图层的 PSD（674 字节，只有图层记录）：拒绝提示 `Could not open "huge-layers": it needs about 16.0 GiB of memory once decoded, but only 11.1 GiB of the editor's 11.2 GiB memory budget is free.`，footprint 仍是 89 MB，Worker 没有退出。

### 7.11 性能门（`bun run perf`，里程碑 355）

前面各节的数字是在负载 5–60 的机器上逐次测的，同一指标能差 ±50 %，彼此不能直接比较，算子输出变了也没人发现。性能门把一组代表性场景固定下来，与仓库里的基线比较：

```bash
tools/build-native.sh                 # 一次，建好 native/build
bun run perf                          # 与 native/bench/baseline.json 比较
bun run perf --update                 # 安静的机器上重录基线（默认 11 次）
bun run perf --keep /tmp/run.json     # 另存这次的原始结果
```

- **场景**（`editor-bench --gate`，`bench/bench.cpp` 的 `gate_bench`，约 10 s）：4096² 空图层 / 不透明图层上 2000 印点的笔刷、加双重画笔、照片层上 146 印点的涂抹；4096² 旋转 15° 与缩放 50 %（双三次）；2048×1536 照片的高斯 r8、USM r3、中值 r3、表面模糊 r10、动感模糊、镜头模糊 r15；4000×3000 的色阶、色相 / 饱和度、曲线；2048² 圆角矩形上全部图层效果；§7 的 4096² 5 层文档上 `edit.commit` 笔画、`edit.undo`、`composite.read`、`document.export_png`；2048² 5 层文档的 PSD 导出与打开；4096² 文档 1000 次 60 印点的 `edit.commit`（含 journal）与之后的 `history.list`。
- **摘要。** 每个场景记一个输出摘要（SHA-256 前 16 位：结果像素、`layer.read` / `composite.read` 的字节、PNG / PSD 文件、历史条数）。摘要与线程数无关（10 线程与 `--threads 1` 相同），但依赖次数（提交场景的笔画颜色随次数变），所以比较时总是用基线记下的 `iterations`。
- **`--json PATH`**（任何模式都可用）：每个计时场景的 `median_ms`、`min_ms`、`max_ms`、`n`、`digest`、开始时的 1 分钟负载 `load1_start`（取上一场景结束时），以及整个运行开始 / 结束时的 `loadavg_start` / `loadavg_end`、核数 `cores`、线程数。`--filter`、`--styles`、`--seam` 原有的 digest 行也写进对应场景。
- **判定**（`tools/perf-gate.ts`）：摘要不同 → 失败（输出变了）；基线里的场景这次没有、或这次多出基线没有的场景 → 失败；中位数**和**最小值都超过基线 ×（1 + 容差）才算变慢（负载尖峰抬高中位数，很少抬高最小值），并且整套再跑一遍仍然变慢才失败；双双低于基线 /（1 + 容差）报“变快”，不失败，提示重录。容差按场景存在基线里（新场景默认：中位数 < 1 ms 为 100 %，< 5 ms 为 50 %，其余 30 %），可以手改，`--update` 会保留已有的容差。基线来自别的 CPU、核数或构建类型时不比较耗时，直接失败（摘要仍然检查）。
- **基线策略。** `--update` 在运行前、运行开始、运行结束三处检查 1 分钟负载，任何一处超过每核 1（10 核即 10）就拒绝写入并说明原因（退出码 3）：在忙的机器上录的基线偏慢，会放过之后的回归。基线记录机器（CPU、核数、性能核数、内存、系统、构建类型）、提交（工作区有改动时带 `-dirty`）、负载、次数与线程数。改了算子使输出变化、或有意提速后，在安静的机器上重录并和改动一起提交。性能门不在 `bun run check` 里：它的结果依赖机器负载。

当前基线（`native/bench/baseline.json`）：2026-11-26 22:51（3ab4cd3335f6），Apple M4（4P + 6E，10 线程），macOS 26.5.2，Release，`--gate --iterations 11`（1000 次提交的场景 n = 1000，导出场景 n = 3）；开始 / 结束时 1 分钟负载 5.43 / 7.11（每核 0.54 / 0.71），录制前停掉了本工作区的 `acdev-next dev`，同机仍有别的会话。随后在负载 7.1–7.5 下比较一次，24 个场景全部在容差内（中位数比 0.88–1.14）。

| 场景 | 中位数 | 最小 | 容差 |
|---|---|---|---|
| stroke 2000 dabs empty layer 4096 | 8.13 ms | 8.01 ms | 30 % |
| stroke 2000 dabs + dual brush empty layer 4096 | 8.27 ms | 8.12 ms | 30 % |
| stroke 2000 dabs opaque layer 4096 | 7.83 ms | 6.54 ms | 30 % |
| smudge 146 dabs photo layer 4096 | 16.8 ms | 14.1 ms | 30 % |
| transform rotate 15 bicubic 4096 | 39.6 ms | 38.7 ms | 30 % |
| transform scale 50% bicubic 4096 | 13.3 ms | 11.7 ms | 30 % |
| filter gaussian_blur r8 2048x1536 | 15.4 ms | 15.1 ms | 30 % |
| filter unsharp_mask r3 2048x1536 | 15.6 ms | 15.0 ms | 30 % |
| filter median r3 2048x1536 | 25.5 ms | 24.0 ms | 30 % |
| filter surface_blur r10 t25 2048x1536 | 153.8 ms | 149.8 ms | 30 % |
| filter motion_blur 30deg d20 2048x1536 | 20.7 ms | 20.1 ms | 30 % |
| filter lens_blur r15 hex 2048x1536 | 38.1 ms | 36.7 ms | 30 % |
| adjust levels 30/220 gamma 1.7 out 10/240 4000x3000 | 3.01 ms | 2.64 ms | 50 % |
| adjust hue_saturation 73/40/-20 4000x3000 | 21.1 ms | 20.3 ms | 30 % |
| adjust curves (v*v/255) 4000x3000 | 2.62 ms | 2.32 ms | 50 % |
| layer style all effects 2048 | 52.4 ms | 50.1 ms | 30 % |
| doc edit.commit stroke.apply 2000 dabs 4096 | 13.2 ms | 10.5 ms | 30 % |
| doc edit.undo stroke 4096 | 0.20 ms | 0.15 ms | 100 % |
| doc composite.read 5 layers 4096 | 32.6 ms | 31.8 ms | 30 % |
| doc document.export_png 5 layers 4096 | 233.2 ms | 231.4 ms | 30 % |
| psd document.export 5 layers 2048 | 269.6 ms | 268.9 ms | 30 % |
| psd document.open 5 layers 2048 | 35.7 ms | 34.8 ms | 30 % |
| journal edit.commit 60-dab stroke, 1000 edits 4096 | 1.61 ms | 1.02 ms | 50 % |
| journal history.list after 1000 edits | 0.10 ms | 0.10 ms | 100 % |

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
- 试过把每块瓦片切成 32 行一带分别派发（并行 COW → 并行算带 → 并行 finish），交替 A/B 5 轮 × 60 次：按瓦片 2.61–2.96 ms，按带 2.72–2.85 ms，无收益，且会给最后没被改的瓦片也做 COW，**已撤回**。§7 的线程扩展说明剩下的空等主要是大小核差异与两次迭代之间主线程的串行部分（分箱、释放上一轮的瓦片），`sample` 自身的挂起也算在里面。
- 最终版：任务 lambda 28034，`cvwait` 10525，`finish` 563（每块 64K 字节扫描 bounds），其余都 < 120。

**提交路径（commit + undo 循环）**：笔刷 lambda 18132，`cvwait` 15309，`Sha256::compress` 4364，`finish` 367，nlohmann 的 `grisu2`（journal 里把坐标写回 JSON）+ 词法分析（解析请求）合计约 300，`fsync` 35。
- SHA-256 是笔刷之后的第二热点（约占忙碌样本的 18%）。规范要求每块写过的瓦片都要摘要，这部分省不掉；但第一版在 undo/redo 时把恢复回来的瓦片又算了一遍。→ 在 `Tile` 上缓存摘要，`writable()` 时作废：undo 从 0.9 ms 降到 0.16 ms。
- JSON 解析 / 序列化与 `fsync` 都不到 2%，暂不处理。

**合成**：第一版是交错 RGBA 浮点累加器 + 逐像素函数，4096² 5 层约 45 ms（当时机器负载较高）。编译器报告（`-Rpass-missed=loop-vectorize`）说逐像素循环“代价模型认为不划算”，没有向量化。→ 累加器改成 SoA 四平面，混合循环加 `#pragma clang loop vectorize(enable)`（变成 4 路）。之后的 profile：screen 9418、multiply 7978、normal 7448、overlay 5481（各模式的逐像素函数），输出量化循环 5193，`vector::assign`（累加器清零）434，`cvwait` 671（负载均衡良好）。
- 输出量化循环（四个平面交错写成 RGBA8）同样没有向量化。→ 拆成每个平面一个量化循环（16 路）再交错写出；源像素的 `v/255` 也改成可向量化的除法。
- 这几步都在高负载下同一窗口先后对比：单线程 8 秒内 24 → 28 次，10 线程 6 秒内 131–142 → 147–174 次，每步约 15–20%，噪声大，只作方向参考。

**油漆桶（噪声图 4096²，tolerance 32，连续）**：`editor-bench --loop flood-noisy --seconds 8 &` + `sample <pid> 5 -file native/build/profile-flood-noisy.txt`。
- 第一版（约 29 ms）：`process_tile`（内联的扫描线）12577，`over_pixel` 6402，`cvwait` 6041，写回 lambda 3216，`memset` 861，栈 `push_back` 819，`compute_tile`（匹配，已向量化）731。
- 逐像素 source-over 占了忙碌样本约 30%。颜色不透明时它恒等于直接写颜色（见 §6.6，穷举验证）→ 加快速路径，全局模式 11 → 6 ms，连续 29 → 25 ms。
- 又试了把写回改成无分支的 `mask ? color : px` 选择并用 pragma 强制向量化（编译器报告变成 16 路）：同一窗口交替 A/B 4 轮，强制向量化反而更慢（全局 9.5–11.1 ms 对 5.9–6.8 ms，噪声图里被填像素零散、整行 `ld4/st4` 不划算），**已撤回 pragma**，保留标量选择循环。
- 最终版（5 秒）：`process_tile` 18302，`cvwait` 9597，写回 lambda 6717，`memset` 1263（`Mixed` 状态清零 + 填段），`push_back` 1110，`compute_tile` 864，`memmove` 756，`finish` 250。扫描线本身是主要成本（噪声图平均每段只有 ~3 像素，几百万次压栈 / 出栈），`cvwait` 是前沿较窄时（种子附近的前几轮、最后几轮）空闲线程的等待。离 200 ms 目标很远，没有继续优化。

**渐变（linear 4096²，不透明图层）**：`--loop gradient`，5 秒：任务 lambda（内联的 `coverage_row` + `blend_row`）35525，`cvwait` 1285，`memmove`（COW 克隆）985，`finish` 577。几乎全是向量化后的算术，负载均衡良好，没有改动。

**PNG 导出**：第一版用 stb_image_write 要 1.7 s（4096²、5 层）。换成并行编码后第一版是 857 ms，其中滤波 133 ms（每个字节一次 `switch` 选滤波器）、deflate（级别 6）524 ms。→ 5 种滤波各写一个专用循环（滤波降到 9–17 ms）、默认级别改为 3（见 §7 的对比），现在是 ~270 ms，其中合成约 40 ms、编码约 175 ms，其余主要是两块 64 MiB 临时缓冲（合成结果、滤波结果）的分配与首次写入，未单独测量。

**图像大小 / 画布大小**：第一版就满足三个目标（4096² → 2048² bicubic 11–13 ms、2048² → 4096² 19–23 ms、画布 5 层居中约 4 ms），仍 profile 一遍并做了两处小改动：

```bash
native/build/editor-bench --loop resize-up --seconds 8 &     # 2048² → 4096² bicubic 循环
sample $(pgrep -f "editor-bench --loop resize-up") 5 -file native/build/profile-resize-up.txt
native/build/editor-bench --loop resize-down --seconds 8 &   # 4096² → 2048² bicubic
sample $(pgrep -f "editor-bench --loop resize-down") 5 -file native/build/profile-resize-down.txt
native/build/editor-bench --loop canvas --seconds 8 &        # 5 层 4096² → 5000² 居中
sample $(pgrep -f "editor-bench --loop canvas") 5 -file native/build/profile-canvas.txt
```

- 编译器报告（`-Rpass=loop-vectorize`）：纵向 `axpy` 是 16 路向量化；但预乘转换（`kUnorm8` 查表 = gather）和输出的除法 / 量化（带分支）没有向量化，横向求和被向量化成“沿权重下标 4 路 + `ld4` 去交错 + 水平归约”，权重只有 4 个时很不划算。
- 改动 1：预乘转换改成 `float(v) / 255.0f`（与查表逐位相同，§6.1），输出改成无分支的 SoA（每通道一个 `quantize8` 平面再交错写出，与渐变相同的写法），两段都加 `vectorize(enable)`。同一窗口交替 A/B 3 轮：缩小 11.1–12.4 → 8.6–9.6 ms，放大 19.2–20.6 → 14.1–15.6 ms，5 个照片层 54.8–59.0 → 43.1–50.2 ms。
- 改动 2：横向的权重循环禁止循环向量化（`vectorize(disable)`），让 SLP 把 r/g/b/a 四个累加器合成一个 4 路向量（编译器报告 “Stores SLP vectorized”）。同时求和顺序变成按权重下标逐个累加（原来是 4 路部分和再归约），更接近 WGSL 里的自然写法。交替 A/B 3 轮：缩小 7.9–9.6 → 6.3–7.6 ms，放大 12.7–17.5 → 11.9–13.8 ms，放宽 4.1 倍 11.3–15.3 → 8.1–9.3 ms。两处改动后 golden 与朴素参考测试不变（参考比较允许 ±1）。
- 最终 profile（“Sort by top of stack”，5 秒）：
  - 放大：任务 lambda（内联了预乘 / 横向 / `axpy` / 输出）32961，`vector::assign`（每块瓦片清零 1 MiB 累加器）2253，`cvwait` 2085，`update_tile_bounds` 518，`bzero`（新瓦片清零）234，`resample_axis` 76。
  - 缩小：lambda 32428，`cvwait` 3898（只有 64 块目标瓦片，10 个线程里大小核的尾巴更明显），`assign` 1310。
  - 画布 5 层居中：`memmove`（照片层逐行复制）19034，`update_tile_bounds` 6360，lambda 3710，`cvwait` 3503，`bzero` 3006。剩下的明显可省项是“完整覆盖的目标瓦片先清零再整块覆盖”（`bzero`）与复制后重新扫描 bounds；都远低于目标，没有继续做。

**自由变换（旋转 15° bicubic 4096²）**：`editor-bench --loop transform-rotate --seconds 8 &` + `sample <pid> 5 -file native/build/profile-transform-rotate.txt`（同样有 `--loop transform-scale`）。
- 第一版（每像素两次调用通用的 `axis_taps`，抽头放在 `vector<float>` 里，4 个通道是 4 个标量累加器）：任务 lambda 27232，`axis_taps`（没有被内联）9006 —— 约占忙碌样本的 25%，`cvwait` 3345（当时同机负载 20+）。→ 两轴都不放宽时走模板化的固定抽头路径（N = 2 / 4，权重是内联的多项式，循环完全展开）。
- 反汇编显示展开后的累加被 SLP 做成了 2 路（`fmul.2s` / `fadd.2s`），不是 4 路。→ 用 `float __attribute__((vector_size(16)))` 显式写 4 通道向量（GCC / clang 都支持；逐元素运算，与标量写法逐位相同）。单线程交替 A/B 2 轮：旋转 254–260 → 188–211 ms，缩放 50% 79–81 → 61–72 ms。
- 预乘缓冲原来先整块 `memset` 再覆盖，改成只清零 `clip` 外的部分：交替 A/B 3 轮在噪声内（旋转 33.3–36.3 对 33.0–36.9 ms），保留（少一次写）。
- 最终 profile（5 秒，负载约 6）：旋转 —— lambda（内联了缓冲填充、采样、输出）37306，`cvwait` 794，`update_tile_bounds` 559，`bzero`（新瓦片）62；缩放 50% —— lambda 36567，`cvwait` 1174，`update_tile_bounds` 767。负载均衡良好，剩下的是采样本身（每像素 16 次 4 路乘加、两组权重多项式、4 次除法与量化）。两项都比目标快 4–5 倍，没有继续做。

**选区羽化（椭圆 3600×2700 + 羽化 40，4000×3000）**：`editor-bench --loop select-feather --seconds 8 &` + `tools/flame-native.sh <pid> 5 native/build/flame-select-feather`，火焰图存为 [`measurements/flame-native-select-feather.svg`](measurements/flame-native-select-feather.svg)（5 秒内 657 次）。“Sort by top of stack”：`apply_grid` 的任务 lambda（内联了 `blur_tile` 与组合）31950（82%），`finish_mask_tile` 4384（11%），`cvwait` 1336（3%，负载均衡良好），光栅化第二步 468，`memset` 293，`memmove` 275。第一版就是上面描述的带捷径的实现，没有再改：剩下的是边缘带里真正的 121 抽头乘加；`finish_mask_tile` 是逐字节带分支的扫描（每块 64K 字节找非零包围盒与是否同值），改成按 8 字节字比较大约能省一成，没有做。

## 9. 协议解读与偏差

protocol.md 没写死、按“最简单的读法”实现的地方（也列在交付报告的 protocol questions 里）。编号稳定，其他文档按“§9 #NN”引用：

1. **幂等重放**：返回缓存的 `result`/`error` 与二进制，但 `request_id`、`trace_id`、`worker_ms` 用本次请求的，另加 `"replayed": true`。只缓存成功和不可重试的错误（§2.5）。key 不区分方法。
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
21. **`fill.flood` 参数缺省**：`x`、`y`、`color` 必填；`tolerance` 缺省 0、`contiguous` 缺省 `true`、`sample` 缺省 `"layer"`、`clip` 缺省 / `null` = 不裁剪（与 `stroke.apply` 一样宽松）。`x`/`y` 必须是整数，不在画布内 → `INVALID_ARGUMENT`；`tolerance` 不在 0..255 → `INVALID_ARGUMENT`。
22. **种子在 clip 外**：连续模式下种子本身不被测试，所以什么都不填（空矩形 + warning）；全局模式下仍用种子像素作参考色，填 clip 内所有匹配像素。
23. **`sample: "composite"`** 用事务当前的工作状态（同一事务里前面的 op 已生效）合成，规则同 §6（隐藏层、opacity 0 的层不参与）。
24. **`fill.flood` 颜色 alpha 为 0** 时不改任何像素（与解读 8 的 `fill.apply` 一致；按公式 alpha 0 的像素颜色字节会被清零，这里选择不动）。
25. **`gradient.apply` 参数**：`kind`、`x0..y1`、`from`、`to` 必填（坐标可为小数，±1e7 内）；`opacity` 缺省 1；`|b - a| = 0` 的判定见 §6.7。`S == 0` 的像素逐位不变（沿用 §5）。
26. **渐变的 `affected.rects`** 是“有 `S > 0` 的瓦片 ∩ 区域”之并（可能比实际变化的像素稍大），不是逐像素包围盒。
27. **`canvas.resize` 的 `round`** 按 `floor(v + 0.5)`（JS `Math.round`，负的半数向 +∞）：13 → 10 居中 `dx = round(-1.5) = -1`，10 → 13 居中 `dx = 2`。C 的 `round` 会给 -2；页面用 `Math.round` 预览时两边一致。
28. **`canvas.resize` 参数**：`width`、`height`、`anchor` 必填；`anchor` 必须是两个数且各自恰为 0、0.5 或 1，否则 `INVALID_ARGUMENT`；`fill` 可省略或 `null`；`fill` 是直写（同 `layer.create` 的 `fill`），只写底层（`nodes[0]`）新暴露的区域，不管底层是否可见、叫什么名字。尺寸 < 1 → `INVALID_ARGUMENT`，> 16384 → `OUT_OF_BUDGET`（与 `document.create` 一致，解读 4）。`image.resize` 的 `resample` 必填。两者都忽略 `target_id`。
29. **透明像素的颜色字节**：`image.resize` 在预乘空间计算，所以输出 alpha 量化为 0 的像素一律写 `(0,0,0,0)`（包括 nearest：源像素 alpha 为 0 时不复制它的颜色字节）。`canvas.resize` 是纯搬移，逐字节保留（含橡皮留下的颜色字节）。
30. **“more than 2×”** 按严格大于：缩小恰好 2 倍（4096 → 2048）不放宽核，bilinear 是 2 像素平均、bicubic 是普通 4 抽头；2.01 倍起放宽 `k = W/width` 倍。两个轴各自判断。
31. **bicubic 的钳制**：先算预乘的 `P`、`A`，`alpha = clamp(A)`、`C = clamp(P / A)`（不是 `P / clamp(A)`）；`A ≤ 0` 或 alpha 量化为 0 → 全 0。负瓣在两个方向相乘为正，会在不透明块对角外产生 alpha 1 的像素（§6.9）。
32. **尺寸不变**的 `canvas.resize` / `image.resize`：不做任何事、给 warning；事务仍然成功（与其他“没有影响像素”的 op 一样）。
33. **尺寸变化时的回执**：每个公共图层都在 `objects` 和 `rects`（整张新画布）里、都拿新 generation，undo/redo 也一样（rect 是被恢复状态的画布）；新建图层仍只出现在 `created`。journal 记录多 `canvas` 字段（§2.4）。
34. **`layer.transform` 的放宽系数**用逆矩阵的**行**长度（每个源轴各一个，§6.10），不是协议写的奇异值：核在源坐标里沿两个源轴可分离，需要的是每个源轴的缩放量。旋转 + 各向同性缩放、轴对齐缩放时两者相同；有切变或非等比缩放再旋转时是近似（比真正的椭圆足迹略宽或略窄）。严格大于 2 才放宽（同 §5.4）。
35. **图层外 / 画布外是透明而不是钳到边**（§5.5 的 “outside the source canvas is transparent”），而且透明抽头仍计入权重和，所以变换后的图层边缘有约 1 像素（bicubic 2 像素）的 alpha 渐隐；`image.resize` 是钳到边，二者在图像边缘的像素因此不同。
36. **`layer.transform` 参数**：`matrix`（6 个有限数，绝对值 ≤ 1e7）与 `resample` 都必填；奇异判断在参数解析之后。纯整数平移（含单位矩阵）走 `layer.translate` 的代码，保留 alpha 为 0 的颜色字节；其他矩阵的输出与 §6.9 一样把 alpha 量化为 0 的像素写成全 0。
37. **只计算旧 bounds 的变换包围盒**：bounds 按 alpha ≠ 0 计算，所以 bounds 外“alpha 为 0 但有颜色字节”的像素在变换后被清掉，且不一定在 `affected.rects` 里（这些像素不可见）。
38. **`layer.transform` 的 rect** 是旧 bounds ∪ 结果的实际 bounds（逐像素），不是理论上的变换包围盒。
39. **选区的 `generation`** 用文档级时钟（与图层 generation 是同一个计数器，值交错但单调递增）；选区变成“没有”（`selection.clear`、resize 丢弃、undo 掉建立选区的事务）也发新值。`selection.read` 在没有选区时也返回 `generation`（最近一次选区变化时的值，文档从未有过选区则为 0），页面可以用它判断“已知没有选区”是否过期。
40. **`selection.read`**：没有选区时不看 `rect`（只校验格式），返回 `rect {0,0,0,0}`、`stride 0`、空二进制；有选区但 `rect` 与画布不相交时同样返回全 0 的 rect 与 `stride 0`（与 `layer.read` 的解读 5 一致）。默认 rect 是选区**非零**像素的包围盒（与快照 `selection.bounds` 相同）。
41. **选区 op 参数**：`mode` 缺省 `replace`，未知值 → `INVALID_ARGUMENT`；`antialias` 缺省 `true`；`feather` 缺省 0，范围 `[0, 250]`；`selection.feather` 的 `radius` 范围 `(0, 250]`；坐标（`x, y, w, h`、`points`）是有限数且在 ±1e7 内，可以是小数；`polygon` 至少 3 个点；`shape.kind` 未知 → `INVALID_ARGUMENT`。`selection.wand` 的 `tolerance`、`contiguous`、`sample` 缺省与 `fill.flood` 相同（解读 21），种子不在画布内 → `INVALID_ARGUMENT`。`selection.translate` 的 `dx`、`dy` 必须是整数。
42. **矩形取整**：`x`、`y`、`x + w`、`y + h` 各自 `floor(v + 0.5)`（JS `Math.round`，与解读 27 一致）。取整后为空（例如 `w = 0.4`）或完全在画布外时覆盖率为 0：`replace` 的结果就是“没有选区”（相当于 Photoshop 单击取消选择），`add` / `subtract` 不改变选区。`antialias` 对矩形无效。
43. **椭圆 / 多边形的几何**在 double 里算（不是 float），结果与逐个子采样点做规范里的判定逐位相同。WGSL 不需要复现形状光栅化：页面按 §5.6 的最后一句用 `selection.read` 的字节显示和遮罩。
44. **多边形边界**：水平边忽略；边覆盖子采样行 `ys` 当 `min(y0, y1) ≤ ys < max(y0, y1)`；子采样点 `xs` 在内当且仅当 `Σ_{xc ≤ xs} dir ≠ 0`。所以恰好落在边上的点在左边界上算内、右边界上算外（与常见的“左上规则”一致）。子采样点在 `.125/.375/.625/.875` 位置，整数或半整数坐标的边不会碰到这种情况。
45. **羽化的数值细节**：权重与累加顺序见 §6.11（double 算权重再转 float；float 里 j 从小到大、从 0 开始累加，先横后纵，画布外为 0）。`selection.set` 带 `feather` 时先羽化形状的浮点覆盖率 `c`（`count/16`，未量化），再与已有选区组合，只量化一次。
46. **没有选区时**：`selection.invert` = 全选；`selection.translate` 与 `selection.clear` 什么都不做并给一条 warning（`no selection`）；`selection.feather` → `INVALID_ARGUMENT`（协议规定）。
47. **`selection.wand` / `selection.from_alpha` 的 `target_id`** 只是读取的源图层，图层没有被修改，所以**不**进 `affected.objects`、generation 不变（其他带 target 的 op 即使没改像素也会进 `objects`，见解读 15）。
48. **带选区的 `pixels.clear`** 严格按 `A = A_l·(1 - k)`、颜色字节不变：即使 k = 1（完全选中、包括全选），结果也是 `(C, 0)`，而不是没有选区时的 `(0, 0, 0, 0)`。两者都不可见，但 `layer.read` 的字节不同，且这样的瓦片不会被释放（与橡皮的解读 10 一致）。如果希望“全选 + 删除”与“无选区删除”逐字节相同，需要在协议里规定 k = 1 时清零颜色。
49. **带选区的 `fill.flood`**：区域查找不看选区（与魔棒一样在整层上找，连通区域可以穿过未选中的部分），只在写回时乘 k；`affected.rects` 是实际写入（k > 0）像素的包围盒。
50. **不受选区影响的写像素 op**：`layer.merge_down`、`image.place`、`layer.create` 的 `fill`、`layer.duplicate`（协议只列了 5 个被遮罩的 op 和 4 个忽略选区的 op，这几个按“不遮罩”处理，与 Photoshop 一致）。
51. **尺寸不变的 `canvas.resize` / `image.resize`**（warning、什么都不做，解读 32）保留选区；只有尺寸真的变化才丢弃。
52. **`affected.selection`** 按瓦片指针判断（§2.3），不是逐字节比较：例如画布尺寸不是 256 的倍数时“全选后再 `add` 全选”算变化（边缘的不完整瓦片是新算出来的；完整瓦片仍是同一块共享瓦片），“`add` 一个画布外的矩形”不算。
53. **遮罩时 `k = 255` 的整块瓦片走原代码路径**，`k` 介于两者的瓦片逐像素乘 k；两者逐位一致（`x·1.0f == x`），只影响速度。笔刷、渐变的 `rects` 与选区包围盒求交，可能比 `S > 0` 的区域略大，但不会含 k = 0 的整块瓦片。
54. **journal** 的 `selection` 字段（§2.4）是这里定的格式；协议 §7 只说“像其他事务一样记录”。
55. **`adjust.apply` 参数**：`kind` 必填，未知值 → `INVALID_ARGUMENT`（op 本身是支持的，所以不是 `UNSUPPORTED`，与 `gradient.apply` 的未知 `kind` 一致）。`threshold` 的 `level` 必填。`levels` 与 `hue_saturation` 的参数都可省略，缺省是恒等值（`in_black 0`、`in_white 255`、`gamma 1`、`out_black 0`、`out_white 255`；`hue`/`saturation`/`lightness` 0），与 `fill.flood` 的宽松缺省一致（解读 21）。除 `gamma` 外都必须是**整数**（Photoshop 的滑块都是整数；`12.5` → `INVALID_ARGUMENT`，`12.0` 按 12 接受，与其他整数参数相同）；`gamma` 是有限数，范围按 JSON 的 double 判断 `0.1 ≤ γ ≤ 9.99`，然后存成 float32。`in_white > in_black + 1` 在套用缺省值之后检查。`out_black > out_white` 允许（反向输出，Photoshop 也允许；`255/0` 等于反相）。多余字段忽略。
56. **“standard hexcone formula”** 按 §6.12 的写法：最大值的判断顺序是 r、g、b（并列时取前者；并列时几种写法的 `h` 数学上相同，float 里也相同）；r 分支 `h = 60·((g - b)/d)`，负数加 360；`h ∈ [0, 360)`。**“wrapped into 0..360”** 理解为 `[0, 360)`：先 `< 0` 加 360，再 `>= 360` 减 360，两次判断依次进行（`-ε + 360` 在 float 里会舍入成 360，第二次判断把它变成 0）。`hue ∈ [-180, 180]`，所以一次加减就够。
57. **“standard HSL→RGB”** 选 CSS Color 4 的 `f(n) = l − a·max(−1, min(k − 3, 9 − k, 1))`、`k = (n + h/30) mod 12`、`a = s·min(l, 1 − l)`（`n = 0, 8, 4` 分别给 r、g、b），不用 `hue2rgb(p, q, t)`：两者数学上相同，但这个写法没有 1/3、1/6、2/3 这类不精确常数、没有分支，CPU 与 WGSL 更容易逐步对上。`mod 12` 用一次条件减法。
58. **色阶的 `pow`**：`inv = 1 / gamma` 在 float 里算一次，`t = t > 0 ? pow(t, inv) : 0`。CPU 是 macOS libm 的 `powf`（误差 < 1 ulp）；WGSL 的 `pow` 只保证与 `exp2(y·log2(x))` 同精度，且 `x = 0` 时结果未定义，所以 WGSL 必须保留 `t > 0` 的判断。两者差几个 ulp，量化后只在 `.5` 边界上可能差 1。
59. **没有选区时也按 `c + (c' - c)·1` 计算**，不直接存 `c'`（协议写 `k = 1`），两者在 float 里可能差 1 ulp。结果恰好落在 `.5` 边界的像素（例如去色 `(201, 0, 0)`：`l·255 = 100.5` → CPU 得 101；饱和度 +50 的 `(200, 100, 50)`：R = 237.5 → 238）CPU 结果由上述 float 运算决定，GPU 在这些点上可能差 1（协议允许 ±1）。
60. **`k == 0` 与 `A == 0` 的像素逐字节不变**，包括 `A == 0` 但带颜色字节的像素（橡皮留下的，解读 10）；alpha 从不改变，所以调整不会释放或新建瓦片，图层 `bounds` 不变。
61. **`affected.rects`** 严格按 §5.7：图层 bounds（alpha ≠ 0 的包围盒）∩ 选区非零包围盒，只要实际处理了至少一块瓦片；不是逐像素包围盒。交集里没有 `A ≠ 0 且 k ≠ 0` 的像素（空图层、选区落在图层外、交集全是透明像素或 k = 0）→ 空矩形 + warning `no pixels affected`（与其他 op 一样，目标图层仍进 `objects`，解读 15）。
62. **恒等参数**（色阶默认值、色相饱和度 0/0/0）不做特殊处理：照常执行、COW、报告 rect、发新 generation；像素结果逐字节不变（对全部 2²⁴ 种颜色穷举验证过）。
63. **共享瓦片**：`k = 1` 的整块按源瓦片指针分组，结果在原来共享的所有槽位里继续共享（与油漆桶的分组相同，§6.6）；这只影响内存与 journal 哈希次数，不影响像素。
64. **缺省值**：存储层面“没有存储的瓦片 = 缺省值”；`mask.read` 返回的字节已经把缺省值填进去，所以页面不需要知道哪些瓦片存储了。`default` 只在“蒙版移动 / 缩放 / 变换时新露出的区域”有意义（§5.8）。
65. **整幅、与位置无关的编辑会改变缺省值**：没有选区、作用于整张画布的 `fill.apply`（不带 `rect`，或 `rect` 覆盖画布）与 `adjust.apply` 在 `channel: "mask"` 上同时把缺省值映射过去（`default' = f(default)`）。例如 `reveal_all` 后反相 → `default` 变成 0，之后再平移，露出的区域是 0（黑），与 Photoshop 反相蒙版后“蒙版外”也变黑一致。笔刷、渐变、带选区或带部分 `rect` 的编辑不改缺省值。协议只写了 `mask.add` 时的缺省值，这是这里定的。
66. **`mask.generation`** 只在蒙版值或缺省值可能变化时增加（有蒙版 rect 时，包括 `mask.add`、undo 回来的蒙版、新建 / 复制出的图层）；`mask.enable` 不改值，不发新 generation，但算元数据变化：图层进 `objects`、`structure: true`。`mask.add` / `mask.delete` / `mask.apply` 也是 `structure: true`（蒙版的有无与启用和可见性一样，是图层元数据）。图层的像素 `generation` 只跟像素 rect 走，在蒙版上画不改它。
67. **蒙版 rect**：笔刷 = 印点包围盒之并；渐变 = 有 `S > 0` 的瓦片 ∩ 区域；带选区 / `rect` 的填充与调整 = 处理过的瓦片 ∩ 区域；整幅填充 / 调整、`mask.add`、尺寸变化 = 整张画布；平移 / 变换 = 存储瓦片的包围盒（瓦片粒度）新旧之并。`mask.delete` / `mask.apply` 提交时没有蒙版 rect（蒙版已经没了），undo 时是整张画布。
68. **错误码**：图层没有蒙版时 `mask.delete` / `mask.apply` / `mask.enable` / `channel: "mask"` 的 op / `mask.read` / `layer.thumbnail channel: "mask"` → `NOT_FOUND`（与协议给 `mask.read` 定的一致）；`mask.add` 在已有蒙版的图层上、未知的 `from`、未知的 `channel`、`mask.enable` 缺 `enabled` → `INVALID_ARGUMENT`。`from` 省略 = `reveal_all`。`fill.flood`、`pixels.clear`、`pixels.move` 不接受 `channel: "mask"`（`INVALID_ARGUMENT`，而不是悄悄改像素）；`channel: "pixels"` 处处可以显式写。
69. **蒙版上的橡皮必须带 `color`**（像素上可以省略）：协议说它画给定的颜色，省略时没有可用的颜色。
70. **`fill.apply` 在蒙版上颜色 alpha 为 0** 时不改任何值并给 warning（与解读 8 一致）；`S == 0` 的像素逐位不变（笔刷、渐变、填充都一样）。
71. **`mask.apply` 不看 `enabled`**：停用的蒙版也照乘（协议写“multiplies the layer's alpha by the mask”，Photoshop 的“应用图层蒙版”也不看停用状态）。`n = 0` 时结果是 `(C, 0)`，颜色字节保留（与解读 48 一致）。
72. **`layer.merge_down` 的“先应用蒙版”** 按合成的 float 公式 `as = A·(n/255)·opacity` 在合并里做，而不是先 `mask.apply`（把 `A·n/255` 量化成 8 位）再合并：这样合并结果与合并前看到的合成一致（不透明下层 + normal 时逐字节相同），两者最多差 1。下层自己的蒙版保留不变。
73. **像素为空的图层**上 `layer.translate` / `layer.transform` 仍然移动 / 变换它的蒙版；只有两者都没有变化时才给 warning。
74. **蒙版的重采样精度**：`image.resize` 用 §5.4 的 float 轴权重表（与像素同一张），`layer.transform` 在 double 里算（不复用像素路径的 float 固定抽头），两者都不需要与 GPU 对齐；“outside the source → default” 对 `image.resize` 不会发生（钳到边），对 `layer.transform` 是画布外的抽头取缺省值并计入权重和。
75. **`pixels.move`**：没有选区 → `INVALID_ARGUMENT`；`dx = dy = 0` → 什么都不做 + warning（按公式“浮动像素叠回洞”不是逐位恒等）；偏移钳到 ±画布尺寸；`k(p) = 0` 且浮动 alpha 为 0 的像素逐位不变；浮动 alpha 为 0 的像素就是洞（无 `fill` 时颜色字节保留，`A = A·(1−k)`，与带选区的 `pixels.clear` 相同）；洞不量化直接参与合成；`fill` 可省略或 `null`；选区总是跟着移动（即使图层是空的、没有像素变化），蒙版不动。
76. **`layer.thumbnail` 的 `channel`**：省略或 `"pixels"` = 原来的像素缩略图；`"mask"` = 蒙版灰度（含缺省值区域），alpha 恒 255，不放大，盒式平均四舍五入。
77. **`mask.read` 的 `rect`**：省略 = 整张画布（协议）；部分在画布外时裁剪，`rect` 返回裁剪后的；完全在画布外 → `rect {0,0,0,0}`、`stride 0`、空二进制（与解读 5 一致）。
78. **journal** 的 `masks` 字段（§2.4）是这里定的格式。
79. **亮度/对比度的钳制**：§5.7 只写了 `c' = (c - 0.5)·K + 0.5 + B`，没说先钳制再做选区混合。这里 `c'` 先钳到 0..1 再 `c + (c' - c)·k`；k = 1 时与不钳制逐位相同（量化本来就钳），k < 1 时结果是“调整后的颜色按选区淡入”，与其他 kind（`c'` 都在 0..1）一致。WGSL 需要同样先 `clamp`。
80. **色调分离 255 不是恒等**：按 §5.7 的整数公式，`levels = 255` 时只有 v = 127 变成 128（t = (2·127·254 + 255) div 510 = 127，q = (127·510 + 254) div 508 = 128，即 127.5 的四舍五入），其余 255 个值不变。按协议原样实现，测试写的是这个结果；若要恒等需改协议公式（不在本仓库的职责里，报给协议负责人）。
81. **裁剪参数**：`x`、`y` 可以为负、`x + w` 可以超出画布（先求交，与 Photoshop 拖出画布外的裁剪框一致）；`w` / `h` 为负 → `INVALID_ARGUMENT`（`get_int_in` 下限 0），为 0 → 交集为空 → `INVALID_ARGUMENT`。裁剪后选区为空 → 没有选区。整画布 → no-op + warning。
82. **曲线 / 亮度对比度 / 色调分离的参数**：`curves.lut` 必须是恰好 256 个 0..255 的整数（整数值的浮点接受）；`brightness`、`contrast` 是整数，缺省 0（与 hue_saturation 一致）；`posterize.levels` 必填。`channel: "mask"` 时三者都按 §6.13 的灰度路径（`adjust_target` 对 `(n, n, n)` 求值）作用在蒙版上。
83. **文字图层的 `text` 校验**：协议只列了字段；这里全部必填、类型如 §6.16，`size` / `leading` 上限 1e6、`x` / `y` 在 ±1e7（与其他坐标一致）；对象里多余的字段原样保存、原样回到快照。`text.create` 的 `name` 缺省为 `content`（Photoshop 用文字内容命名文字图层）。
84. **`mask.apply` 在文字图层上被拒绝**：§5.10 说蒙版“照常”，但应用蒙版会改图层 alpha，相当于像素编辑，之后文字属性与像素就不一致了（Photoshop 也要求先栅格化）。所以 `mask.apply` 归入被拒绝的像素 op；其余蒙版 op 照常。
85. **`text.update` / `layer.rasterize` 的目标不是文字图层** → `INVALID_ARGUMENT`（`layer … is not a text layer`）。`text.update` 即使文字与像素都没变也是一次 `structure: true` 的提交。
86. **`image.resize` 栅格化文字图层**（协议 v1），undo 恢复文字图层；`canvas.resize` / `canvas.crop` 只移动锚点，不重新渲染，被裁掉的文字像素不会回来（页面若要重新渲染应发 `text.update`）。

87. **滤镜的半径单位**：`radius` 就是 σ（像素），与 Photoshop 对话框的 Radius 同义（Photoshop 的确切核没有公开；常见的复现都按 σ = radius）。上限 250 与 `selection.feather` 一致（Photoshop 是 1000）。
88. **σ ≥ 2 用三次盒式近似**：与真高斯的平均 alpha 差 < 2（测试 `filter_gaussian_matches_naive_2d_reference`），换来与半径无关的耗时；σ < 2 时盒子太窄、误差大，所以用精确核。
89. **USM 的 `amount` 必填、`threshold` 可省略**（缺省 0）；`amount = 0` 合法（结果等于原图，仍是一次提交）。蒙版通道上的滤镜 → `UNSUPPORTED`（v1 未实现，页面在蒙版目标时给出提示）。
90. **滤镜结果 alpha 字节为 0 时颜色也清零**：按量化后的字节判断，不按 float 的 `a > 0` 判断，与 GPU 预览一致；`k == 0` 的像素例外（逐字节不变，§5.11）。

91. **PSD 组展平**：没有图层组，组记录不进文档；组的可见性和不透明度下传给子图层，组的混合模式（含“穿透”以外的模式）丢弃，都列入 `degraded`。
92. **PSD 里不支持的内容**：类型图层、智能对象、填充图层保留像素（Photoshop 存了渲染好的像素），列入 `degraded`；调整图层（没有像素）与图层效果列入 `lost`；剪贴蒙版、矢量蒙版忽略。（后来：未建模的附加信息块原样保留并在图层未变时回写，§6.40。）
93. **PSD 不透明度是 8 位**：导出 `round(opacity · 255)`，所以往返后不透明度变成 `k / 255`；测试用 0.6（= 153/255）检查合成逐字节相同。

## 10. 已知限制 / 未实现

这一节只列现在仍然成立的限制。功能上与 Photoshop 的差距按命令记在 [commands.md](commands.md) 每一行的第三列里，这里写的是 Worker 自身在内存、性能、格式和持久化上的限制。

以前列在这里、后来已经做了的部分不再列出。它们是智能对象（§6.45、§6.74）、矢量蒙版、蒙版的链接与浓度和羽化、色彩配置文件（§6.42）、Worker 里的文字排版（§6.77）、长任务的取消（§3）、日志恢复（§6.21）、色相饱和度的色彩范围与逐通道色阶（§6.69）、画布与图像大小时保留选区、JPEG 的 EXIF 方向与嵌入的 ICC 配置文件。

### 10.1 内存

油漆桶与魔棒的 `Mixed` 瓦片各占 64 KiB 临时状态，只在 op 执行期间存在。最坏情况是 16384² 的画布全是混合瓦片，约 256 MiB，执行前不做预算检查。连续模式的轮数等于前沿穿过的瓦片步数，蛇形或迷宫形的区域会有成千上万轮，不过单块瓦片的轮在调用线程上直接跑，每轮只有微秒级的开销。

选区和图层蒙版在最坏情况下（16384² 全部逐像素不同）各约 256 MiB。每条改动它们的历史各存一份改过的瓦片，没变的瓦片共享。这两处也没有按内存预算检查。

图像大小和不按瓦片对齐的画布大小会给每个非均匀图层分配一整套新瓦片，它们不能与旧状态共享，旧网格留在历史里。一张 4096² 的照片层每做一次约多占 64–100 MiB。历史的字节预算（§6.70）会丢掉旧步，但这一步执行之前不估算内存。

导入接收只在 `document.open`、`document.open_png` 和 `image.place` 上做。`document.create`、`canvas.resize`、`image.resize` 和滤镜等其他大量分配的路径不预估，内存真的用尽时 `bad_alloc` 转成 `OUT_OF_BUDGET`。估算不含 journal 写瓦片摘要时的临时内存，也不含 PSD 的图层蒙版。

TIFF 导出在缩放、垫底或转换时先在内存里拼出整幅 16 位图再编码，16384² 的 RGBA 约 2 GiB；PNG、PNM 与 Raw 按带流式写，不受影响（§6.115）。

历史按步数和字节两道上限裁剪（§6.70）。字节只数像素瓦片，JSON 元数据、路径、PSD 原样保留的块和 `DocState` 里的指针数组都不计入。最新一步总是保留，所以单独一步就超过预算时，历史仍比预算大，页面会显示这个数。历史不溢出到磁盘，这一层交给 macOS 的内存压缩与交换。

### 10.2 性能

自由变换的直接模式逐抽头读瓦片，没有优化。bicubic 缩小到约 1/180 以下、bilinear 缩小到约 1/360 以下时进入这个模式，最坏每个目标像素要读整个图层。

色相饱和度、去色和跨通道的调整逐像素做浮点运算，没有按输入像素记忆结果，大片纯色区域也逐像素算。逐通道的调整走查表（§6.12），不受影响。

蒙版跟随 `layer.transform` 时按 double 逐像素计算，没有向量化。4000×3000、全部存储的蒙版做一次 bicubic 约 56 ms。`image.resize` 的蒙版用收集式的横向缓冲，极端缩小（16384 → 256）时每个任务约 16 MB 临时内存。

`pixels.move` 逐像素按标量计算，完全选中且不带填充的瓦片也没有整块拷贝的捷径。

选区羽化的半径上限是 250，核有 751 个抽头，大半径时每块瓦片的横向结果要重算约 4 次。多边形选区每 32 行一段都要扫一遍全部边，点数在 10⁵ 以上的套索没有优化。

Worker 没有手写的 SIMD 内核，向量化依赖编译器的自动向量化。笔刷和合成的内层循环已经用编译器报告核对过，确实是 4 路 NEON。唯一的例外是 SHA-256，它在 ARM 上用硬件的 SHA 指令。

### 10.3 行为

`deadline_ms` 只在开始执行之前检查。提交、打开和导出这三种 job 在运行中可以用 `job.cancel` 取消，还在排队的请求也能撤掉（§3）。提交的 op 跑完以后，算差异、写历史和写 journal 的阶段不再可取消。其余方法在主线程上同步执行，不能取消。

图层蒙版只在合成时生效。`selection.from_alpha`、魔棒的 `sample: "layer"` 和像素缩略图都只看图层像素，不乘蒙版。

没有 Photoshop 的浮动选区。每次 `pixels.move` 都立即合成进图层，连续拖动时由页面只在松手时提交一次。

一个 Worker 进程只服务一个页面会话，Worker 不读信封里的 `session_id`。

### 10.4 格式

PSD 只接受 RGB、灰度、索引色和位图四种色彩模式，CMYK、Lab、多通道和双色调的文件打不开。位深只接受 8 位和 16 位，32 位的文件打不开。

PSD 里旋转、斜切或不等比缩放的文字按像素导入（§6.79）。外链的、带智能滤镜的或带非恒等变形的智能对象按像素导入（§6.74）。导出时，启用的智能滤镜只体现在像素里。

PSD 里没有建模的块只在图层没有变化时原样写回（§6.40）。Worker 不导出 PSB，图层数据超过 4 GiB 时回 `UNSUPPORTED`，画布上限是 16384² 时实际碰不到。

隔行 PNG 与 JPEG 用 stb 单线程解码，JPEG 也用 stb 单线程编码。JPEG 导出先在内存里生成整份编码结果，再写成资产（峰值见 §7.7）。

### 10.5 色彩

文档只接受矩阵加 TRC 形式的 RGB 配置文件。CMYK 和查表型的配置文件只用于软校样（§6.84 的 CMYK 软校样）。

图层在文档配置文件的编码值上混合，sRGB 文档的 `blend_space` 是 `srgb-nonlinear`，与 Photoshop 的默认相同。Worker 没有在线性光里混合的选项。

打开 PNG 时 `gAMA` 块被忽略。

16 位文档的屏幕显示仍按 8 位合成。只跑在 8 位上的算子（画笔、高斯与方框模糊以外的滤镜、自由变换、图像大小、转换为配置文件等）在它们改了高字节的样本上降为 8 位精度，蒙版、Alpha 通道和图层样式的效果栅格是 8 位（§6.64）。缩放、垫底色或转 sRGB 的 PNG、TIFF、PNM 与 Raw 导出是 16 位（§6.113、§6.115）。M459 以前 16 位合成器按图层 alpha 的高字节求瓦片的有效范围，alpha 低于 256/65535 的像素不参与合成；现在取两张平面的并集（§6.119）。逐项见 [precision.md](precision.md)。

### 10.6 持久化与平台

日志恢复保留 revision，但不恢复撤销历史（§6.21）。

每次提交只用 `fsync` 落盘，不用 macOS 的 `F_FULLFSYNC`。`fsync` 防得住 Worker 或页面崩溃，但断电或内核崩溃时磁盘写缓存里的最近几步可能丢失。里程碑 446 起，文档 1 s 没有新的提交、撤销或重做时，后台线程对它的 WAL 做一次 `F_FULLFSYNC`，所以这个窗口只在连续编辑时存在（§6.103）。检查点与压缩用 `F_FULLFSYNC`（§6.28）。里程碑 443 量过两种做法每次提交的代价，结论与建议见 §6.101。

里程碑 460 起，链接布局之前先同步目录，布局不会先于它点名的文件名落盘；启动时目录或请求日志同步失败就什么也不删；日志目录读不了时启动不建索引，拒绝一切写日志的请求并说明原因，不再当作空目录（§6.121）。清单读不出时不另记 id 下限。检查点写完日志、布局还没落盘时被杀，检查点日志没有布局指着，启动留下并报告。

后台压缩与提交在同一块盘上争用 I/O：内置 SSD 上，与压缩重叠的画笔提交偶尔要等 0.4 s，外接盘上最长 0.3 s（§6.103）。

资产库只有 POSIX 实现（`pwrite`、`mmap`、`statvfs`），Windows 没有写。

`-ffp-contract=off` 依赖 clang 与 GCC 的语义，换编译器要重新核对 golden 测试。

## 11. 测试

`ctest --test-dir native/build`：

**Sanitizer 构建**（ASan + UBSan）：`SANITIZE=1 tools/build-native.sh` 在另一个目录 `native/build-asan/` 里以 CMake 选项 `EDITOR_SANITIZE=ON` 构建（`-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g`，链接同样带 `-fsanitize`），跑 ctest（`editor_tests` 与 `editor_e2e`，超时放宽到 1800 s），**不**复制到 `public/bin/`。也可以手动：

```bash
cmake -S native -B native/build-asan -G Ninja -DCMAKE_BUILD_TYPE=Release -DEDITOR_SANITIZE=ON
cmake --build native/build-asan
native/build-asan/editor_tests
native/build-asan/editor_e2e native/build-asan/editor-worker
```

UB 不可恢复，第一处就中止，所以任何报告都会让测试失败。两处构建层面的调整：`-Wno-pass-failed`（ASan 插桩后 `#pragma clang loop vectorize` 的循环无法向量化，`-Werror` 会把这条优化提示变成错误）；`native/sanitize-ignorelist.txt` 忽略 `stbiw__jpg_writeBits` 的 UB（stb_image_write 1.16 把有符号 `int bitBuf` 左移，负值左移在 C++17 是 UB，是 stb 上游已知问题；所有编译器都按算术移位处理，我们不改第三方代码）。2026-11-25 在 Apple clang、M 系列 Mac 上：`editor_tests` 469 个全过（99 s，普通构建约 20 s）、`editor_e2e` 0 失败；除上面这处 stb 外没有发现 ASan / UBSan 报告。macOS arm64 上 LeakSanitizer 不可用，所以没有泄漏检查。

- `unit`（`editor_tests`，240 个用例；里程碑 8 新增 `test_assets.cpp`：流式 PNG 与 stb 逐字节一致（18 种格式组合）、截断 / 损坏输入、JPEG 往返、资产乱序分块 / 校验失败 / 重复块 / 缺块 / 摘要清单 / 租约过期 / 预算、经服务层的上传 → 打开 → 置入 → 导出 → 分段读回）
  - 笔刷 golden：单印点 `(10.5, 10.5)`、size 20（r = 10）、红色画在透明层上，`A = S`、颜色保持 255：
    - hardness 0（inner 0）：d = 0 → 255；d = 0.2 → `1-0.2²(3-0.4) = 0.896` → 228；d = 0.5 → 0.5 → 128；d = 0.8 → 0.104 → 27；d = 1 → 不动。
    - hardness 0.5（inner 0.5，印点 `(11, 10.5)`）：d = 0.25 → 255；d = 0.55 → t = 0.1 → 0.972 → 248；d = 0.75 → t = 0.5 → 128。
    - hardness 1（inner = 1-1/r = 0.9）：d = 0.8 → 255；d = 1 → 不动。
    - flow 0.5：单印点 → 128；两个重合印点 → `1-0.5²` = 0.75 → 191；opacity 0.5 → 128；两个不同印点交换顺序结果逐字节相同。
    - 不透明红底上 opacity 0.5 的蓝 → `(128, 0, 128, 255)`；橡皮 0.5 → alpha 128、颜色不变；橡皮 1 → `(255, 0, 0, 0)`（保留颜色字节）。
    - clip 外与 `S = 0` 的像素逐位不变（包括 alpha 为 0 但带颜色的像素）；3 组随机参数（含 clip、橡皮）在 700×530（跨瓦片）上与朴素参考实现逐字节一致；`quantize8(v/255) == v` 对全部 256 个值成立。
  - 油漆桶：两块分离的同色红矩形（跨瓦片）—— 连续只填种子所在的一块、全局两块都填，矩形分别是 `{20,20,100,100}` 与二者之并；对角线屏障证明是 4 连通；tolerance 边界（max 通道差恰为 30 的像素：tolerance 29 不填、30 填、0 只填完全相同的，差 31 的只有全局 + 31 才填，255 全填）；clip（只填 clip 内、返回 clip、种子在 clip 外的连续 / 全局两种行为）；`sample: composite`（目标是空层，按合成结果避开下层的红块；opacity 0.5 的下层参与合成）；颜色 alpha 0 不改像素；6 组随机“迷宫”（700×530，66% 通路，含 clip、半透明颜色、全局）与朴素 BFS 参考逐字节一致、矩形一致；8192×520 蛇形走廊与参考一致；8192² 白底填充后结果瓦片共享、原状态未被改；不透明 source-over 恒等于写颜色（穷举）。
  - 渐变 golden：linear `a=(10.5,1)`、`b=(210.5,1)`，黑→白：x=0（起点前，钳到 0）→ 0，x=10（起点）→ 0，x=11 → 1，x=60（t=0.25）→ 64，x=110（中点）→ 128，x=210（终点）→ 255，x=299（终点后钳到 1）→ 255；radial `a=(100.5,100.5)`、`|b-a|=50`，红→蓝：中心 `(255,0,0)`，半径 25 → `(128,0,128)`，`(100,140)`（t=0.8）→ `(51,0,204)`，`(118,124)`（距离 30）→ `(102,0,153)`，`(130,140)`（距离 50）及更远 → `(0,0,255)`；opacity 0.5 / 0.25 的黑色叠白底 → 128 / 191；alpha 渐变（`S = 0` 处带颜色字节的透明像素逐位不变，t=0.5 → `(255,0,0,128)`）；clip 外不变、clip 外瓦片不分配；opacity 0 或两端 alpha 0 → 不碰瓦片；零长度判定；6 组随机参数与朴素实现逐字节一致。
  - 服务层（油漆桶与渐变）：一次事务里 `fill.flood`（composite 采样）+ `gradient.apply`（带 clip），回执两个 rect；undo 后图层与合成逐字节恢复、redo 逐字节重现；全局 flood 的 rect；零长度、未知 kind、种子越界、未知 sample、tolerance 256 → `INVALID_ARGUMENT`，且出错的事务不改文档、不写 journal；种子在 clip 外的连续填充经 `edit.validate` 得到 1 条 warning。
  - 图像大小（`test_resize.cpp`）：
    - 核与权重表：Catmull-Rom `K(0)=1`、`K(1)=K(2)=0`、`K(0.5)=0.5625`、`K(1.5)=-0.0625`；4 → 2 bilinear 每个输出 2 个权重各 0.5（恰好 2 倍不放宽）；4096 → 2048 bicubic 4 个权重；64 → 8 bilinear 放宽后 16 个；201 → 100（2.01 倍）放宽；nearest 下标（4 → 2 取 1、3；2 → 3 取 0、1、1）；`anchor_offset` 的取整（13/10 居中 2，10/13 居中 -1）。
    - bilinear 2×2 → 4×4 golden：R 沿 x、G 沿 y 都是 `0, 64, 191, 255`（u = -0.25 钳到边、0.25、0.75、1.25 钳到边），B 恒 100，A 255。
    - nearest：4 → 2 = `[20, 40]`，4 → 6 = `[10,20,20,30,40,40]`；alpha 0 的源像素（带颜色字节）→ `(0,0,0,0)`。
    - bicubic 阶跃 `[0,0,255,255]` → 8 像素：先确认权重表里未钳制的值在 x=5 处 > 1.05、x=2 处 < -0.05，结果是 `0,0,0,52,203,255,255,255`（过冲与负值被钳掉），B 通道 40 不变。
    - 预乘：白色不透明 + `(255,0,0,0)` → 4 像素 bilinear = `(255,255,255,255)`、`(255,255,255,191)`、`(255,255,255,64)`、`(0,0,0,0)`；8×8 左白右“透明红”缩到 3×3、放到 20×20（bilinear 与 bicubic）后所有 alpha > 0 的像素都是纯白，alpha 0 的像素全 0。
    - 抗锯齿：1 像素棋盘格 64² → 8²，bilinear / bicubic 全部在 124..132，核完全在图内的中间像素恰好 128；nearest 对照全是同一个值（0 或 255，混叠）。
    - 6 组随机尺寸（跨瓦片、放大 / 缩小 / 放宽 / 两轴不同方向，含随机透明像素）与逐像素 double 精度的非可分离朴素实现比较，差 ≤ 1；nearest 逐字节相等。
    - 纯色 `fill_raw` 图层缩放后内部瓦片仍共享原来那块瓦片，且结果与“同样内容但不共享瓦片”的图层逐字节相同。
  - 画布大小（`test_resize.cpp`）：随机内容（含透明）图层 + 白色底层，5 组偏移（对齐 / 非对齐 / 负偏移裁剪 / 原尺寸平移）逐像素对照“平移 + 裁剪”的定义；底层暴露区是填充色、上层是透明；对齐时目标瓦片与源瓦片是同一个指针；不填充时暴露区透明；纯色层非对齐平移后内部瓦片仍共享、边缘逐像素正确。
  - 服务层（`test_service.cpp`）：
    - 5 种锚点（四角 + 居中）300×200 → 400×261：快照尺寸、`structure: true`、两层都是整画布 rect、generation 增加、上层 bounds 恰好平移 `(dx, dy)`、底层暴露区是 `fill`、上层暴露区透明、原内容位置正确。
    - 300² → 812² 居中（偏移 256，对齐）：瓦片指针与提交前相同；再缩到 101×51（偏移 -355/-380，裁剪）；连续两次 undo 依次恢复 812² 与 300²（尺寸、`layer.read`、`composite.read` 逐字节、bounds 相同、generation 增大，回执 rects 是被恢复状态的画布），两次 redo 逐字节重现；journal 9 行，尺寸变化的 commit / undo / redo 带 `canvas`，对齐扩展里上层只记 1 块非空瓦片。
    - 原子性：`image.resize` + 不存在的图层 → `NOT_FOUND`；`canvas.resize` + 非法颜色 → `INVALID_ARGUMENT`；尺寸 0、16385（`OUT_OF_BUDGET`）、未知 resample、锚点 0.25、缺锚点；以上都不改尺寸、像素、revision、journal。一个事务里 `image.resize`（bicubic 缩一半）→ `canvas.resize`（左上、带 fill）→ 在新画布坐标里 `fill.apply`：bounds（含 bicubic 对角的 alpha 1 像素）、像素、rects 正确；undo 逐字节恢复 600×400，redo 逐字节重现；尺寸不变的两个 op 经 `edit.validate` 各给一条 warning。
    - `capabilities.list` 共 78 个 op（op 表见 `src/document/ops/*_ops.cpp`）。
    - `layer.transform`：单位矩阵 → rect 为空、像素与 generation 不变；`[1,0,0,1,37,-12]` 与 `layer.translate` 37/-12 逐字节相同、rect 相同；奇异矩阵、5 个元素、未知 resample、目标不存在 → 错误，且第二个 op 奇异时第一个 op 也不生效；旋转 15° bicubic：`structure: false`、rect = 旧 bounds ∪ 新 bounds、generation 增加；undo 逐字节恢复图层与合成、redo 逐字节重现；journal 行数。
  - 文字图层（`test_text.cpp`）：`text.create` 的像素逐字节等于二进制放在 rect 处、其余透明，快照 `kind: "text"` 与 `text` 原样；部分在画布外时裁剪、完全在外 → warning；二进制长度不对、负宽、每个字段缺失或类型 / 取值错误、非文字图层上的 `text.update` / `layer.rasterize` → `INVALID_ARGUMENT`，不存在的图层 → `NOT_FOUND`，且都不改 revision；`text.update` 的 rect = 旧 ∪ 新、相同内容的更新仍 `structure: true`、undo/redo 逐字节恢复像素与 `text`、journal 行数；7 种像素 op（含整数平移的 `layer.transform`）、`pixels.move`、`mask.apply` 被拒绝且消息含 `rasterize the type layer first`，蒙版通道的 stroke / fill / adjust、`mask.add` / `mask.enable`、不透明度、`selection.from_alpha` 照常；`layer.rasterize` 像素不变、rects 为空、之后可清除、undo 回到文字；复制仍是文字、平移移动锚点与 bounds、合并下来结果是 raster、undo 恢复；浮点锚点平移；`canvas.resize`（右 / 中锚点）与 `canvas.crop` 移动锚点、undo 恢复；`image.resize` 栅格化、undo 恢复；两个 `text.create` 用多二进制容器（`binary_index` 交叉）。
  - 自由变换（`test_transform.cpp`）：
    - 奇异判断（`[1,2,2,4]`、`1e-5` 缩放）与逆矩阵、放宽系数（50% 不放宽，x 25% 放宽 4、y 50% 不放宽，旋转 37° × 0.2 两轴都是 5）。
    - 90° 旋转（`[0,1,-1,0,2,0]`）3×2 不对称图像（含 alpha 128 的像素）：nearest、bilinear、bicubic 三种都与“目标 (x,y) = 源 (y, 1-x)”逐字节相同，bounds `{0,0,2,3}`。
    - 2× bilinear golden：2×2 图（R 沿 x、G 沿 y）→ R/G 沿各自方向 `0, 64, 191, 255, 255`，alpha = 覆盖率乘积（边缘 0.75、角 0.5625 → 143、最外角 0.0625 → 16），B 恒 100，bounds 5×5。
    - 7 组与 double 精度的朴素逆映射参考比较（520×500 画布里 300×270 随机含透明像素的块）：旋转 30° bilinear / bicubic、旋转 -20° × 0.3（放宽）、旋转 73° × 1.7、切变、x 方向 0.11（放宽 9 倍）bilinear，差 ≤ 1；nearest 旋转 30° 逐字节相同。
    - 抗锯齿：1 像素棋盘格 64² 缩 25%（放宽 4 倍）bilinear / bicubic 内部像素 128 ± 1、alpha 255；nearest 对照全是同一个值。
    - 变换到画布外 → 空；空图层 → 空；600² 白色缩到 0.001（走直接模式）→ 1–4 像素宽、颜色白、alpha > 0。
  - 选区算子（`test_selection.cpp`）：
    - 矩形 golden：`(10.4, 20.6, 30.2, 9.8)` → 像素 `[10, 41) × [21, 30)` 恰好 31×9 个 255，四条边外侧都是 0；全选 600×300：完整瓦片是同一块共享瓦片，边缘瓦片画布内 255、画布外 0；画布外 / 取整为空的矩形 → 没有选区。
    - 抗锯齿椭圆 golden：`(0, 0, 8, 8)`（r = 4）在 16×16 上手算 4×4 子采样点：`(0, 2)` 有 11/16 个点在内 → 175，`(0, 1)` 3/16 → 48，`(3, 3)` 255，`(0, 0)` 0；8 个对称位置相等；不抗锯齿时 `(0, 2)` 中心在内 → 255、`(0, 1)` → 0。600×520 上跨瓦片、部分出画布的椭圆，每个像素的子采样计数与 `quantize8(count/16)` 都与逐点参考逐位相同。
    - 多边形：五角星（自相交，非零规则下中心五边形是 16/16）与出画布的三角形，抗锯齿与不抗锯齿都与“射线向右”的独立环绕数参考逐像素相同。
    - 羽化：41×41 方块羽化 10 后左右、上下、对角三种对称逐像素成立；边缘内外两个像素之和 = 255 ± 1；与朴素两遍 float 实现逐字节相同（椭圆羽化 12、40，以及全选羽化 20）；权重表长度 / 和为 1 / 对称。
    - 组合：四种模式的矩形结果，`subtract` / `intersect` 在没有选区或结果为空时 → 没有选区，`add` 画布外形状 → `same_selection`；两个部分重叠的抗锯齿椭圆在四种模式下逐像素等于 `quantize8(f(e, c))`。
    - 魔棒：两块分离红矩形（其中一个像素差 30）——连续 tolerance 0 / 30、全局、`add` 组合；反选两次逐字节复原、反选全选 → 没有选区；6 组平移（含 ±256 对齐时共享瓦片指针、整体移出画布）与逐像素参考相同；来自 alpha 与图层 alpha 逐字节相同。
    - 遮罩（半覆盖掩码，见 §6.11）：笔刷、橡皮、`fill.apply`（含空图层）、`pixels.clear`、渐变（两组）、油漆桶（连续不透明、全局半透明）都满足“k = 0 逐字节不变、k = 255 等于无选区结果、k = 128 等于手算值（笔刷 / 填充 / 渐变 / 油漆桶黑色叠白 = 127，清除 alpha 255 → 127，空图层填红 → `(255,0,0,128)`）”；rects 等于选区包围盒；随机掩码 × 随机图层 × 12 个随机印点与朴素公式逐字节相同；白底共享瓦片上的油漆桶只改有掩码的瓦片，其余仍与原状态共享。
  - 选区服务层（`test_selection_service.cpp`）：没有选区时快照 `selection: null`、`selection.read` 返回空；`selection.set` 的回执（`affected.selection: true`、`objects` / `rects` 为空、快照 bounds 与 generation）；`selection.read` 默认 rect、部分出画布的 rect（裁剪后 `stride = 20` 的字节）、画布外 rect；`add` 羽化椭圆后 generation 增大；带选区的 `fill.apply` 结果 alpha 与掩码逐字节相同、rect 等于选区包围盒、`affected.selection: false`；undo / redo 逐字节恢复选区且每次 generation 都增大；`selection.clear` 与它的 undo；journal 10 行（`selection` 字段：建立时 1 块瓦片的 64 位十六进制摘要、清除时 `null`、undo/redo 时有）。另一组：选区左半边时笔刷只改左半边；来自 alpha 与图层 alpha 相同；`sample: composite` 的魔棒；一次事务里 set → translate → invert → invert；`selection.feather`；`canvas.resize` 丢弃选区、undo 恢复，尺寸不变时保留；`image.resize` 丢弃；9 种非法参数（含没有选区时羽化、出画布的种子、不存在的源图层 → `NOT_FOUND`）都不改选区、revision 与 journal；`edit.validate` 对两个“没有选区”的 op 给 2 条 warning；`capabilities.list` 有 7 个 `selection.*` op 与 `selection.read`，握手特性里有 `selection`。
  - 调整（`test_adjust.cpp`）：期望值由独立的 Python float32 模拟（每一步运算后舍入到 float32，`pow` 用 double 再舍入）按 §6.12 的顺序算出，避开了离 `.5` 边界太近的输入（`.5` 边界上的几个点单独列出，CPU 结果与模拟一致）：
    - 反相 `(10, 200, 255)` → `(245, 55, 0)`，alpha 77 不变；`A = 0` 的 `(12, 34, 56, 0)` 不变。去色 `(200, 100, 50)` → 125，`(10, 20, 30)` → 20，`.5` 边界 `(201, 0, 0)` → 101。
    - 阈值的整数边界：level 128 时灰 128（`Y = 128000`）→ 白、灰 127 → 黑、非灰 `(1, 189, 147)`（`Y` 恰为 128000）→ 白而 level 129 → 黑、`(0, 173, 232)`（`Y = 127999`）→ 黑；level 1：`(4, 0, 0)`（1196）白、`(3, 0, 0)`（897）黑；level 255：只有 `(255, 255, 255)` 是白，`(255, 255, 254)` 黑。
    - 色阶：γ = 2：50 → 113、64 → 128、128 → 181、200 → 226；γ = 0.5：50 → 10、64 → 16、128 → 64、200 → 157；输出 20..200：0 → 20、30 → 41、128 → 110、255 → 200；输入 50..200 + γ 1.7 + 输出 20..200：30 / 50 → 20（钳到下限）、64 → 65、192 → 194、200 / 220 → 200；输出反向 255..0：64 → 191、128 → 127；γ = 0.1：64 → 0、192 → 15、220 → 58；γ = 9.99：30 → 206、64 → 222、192 → 248；默认参数对 256 个灰阶恒等。
    - 色相饱和度：色相环绕 —— 红 −60 → 品红、+120 → 绿、±180 → 青，黄 +180 → 蓝，品红 +120 → 黄（300 + 120 → 60），`(200, 60, 40)` +30 → `(200, 140, 40)`、−170 → `(40, 153, 200)`（7.5 − 170 → 197.5），`(40, 60, 200)` +170 → `(200, 153, 40)`（232.5 + 170 → 42.5）；饱和度 −100 → 灰 125，+100：`(150, 100, 100)` → `(175, 75, 75)`、`(200, 100, 50)` → `(250, 83, 0)`，+50 → `(238, 88, 12)`（`.5` 边界），−50 → `(163, 113, 88)`，灰 100 在 +100（任意色相）下不变；明度 ±100 → 白 / 黑，红 +50 → `(255, 128, 128)`、−50 → `(128, 0, 0)`，`(10, 120, 240)` +30 → `(84, 161, 245)`、−30 → `(7, 84, 168)`；组合 45 / −20 / 10 → `(183, 192, 84)`，alpha 60 不变。
    - 遮罩：k = 128 时反相 `(0, 255, 10)` → `(128, 127, 128)`，色相 180 的 `(200, 100, 50)` → 灰 125，黑色明度 +100 → 128，阈值红 → `(127, 0, 0)`。600×560 的“左 1/6 k = 0、中间 k = 128、右边 k = 255”掩码 × 随机图层（含 `A = 0` 与半透明像素）× 8 组参数（5 种 kind）：k = 0 与 `A = 0` 处逐字节不变，k = 255 处等于无选区结果，k = 128 处等于逐像素公式；rect = 图层 bounds ∩ 选区 bounds。
    - 700×530 随机图层 + 随机掩码（含整块 k = 255 的瓦片），8 组参数 × 有 / 无选区，与逐像素公式（`adjust_target` + `adjust_store`）逐字节相同（覆盖查表、SoA 行、瓦片分类）。
    - 空图层 → 空 rect；600² `fill_raw` 白底反相 → 内部瓦片仍共享同一块结果、原图层不变；选区只在一块瓦片里时其余瓦片仍与原状态共享，选区内 k = 200 → 55；选区与图层不相交 → 空 rect、不 COW。
    - 色相饱和度 0/0/0 与色阶默认值对全部 2²⁴ 种颜色恒等，反相两次恒等。
    - 服务层：渐变图层上 `adjust.apply hue_saturation` 的回执（rect = 整图层、`structure: false`）、结果与逐像素公式相同；undo 后 `layer.read` 与 `composite.read` 逐字节恢复，redo 逐字节重现；同一事务里 `selection.set` 矩形 + 反相 → rect 等于矩形，矩形边界内外各一像素正确；18 种非法参数（未知 / 缺少 kind、level 0 / 256 / 12.5、in_black 254、in_white 1、in_white = in_black + 1、gamma 0.09 / 10 / 字符串、out 越界、hue ±181、saturation 101、lightness −101）→ `INVALID_ARGUMENT`，不存在的图层 → `NOT_FOUND`，都不改像素、revision 与 journal；边界值（in 0/2、γ 9.99、输出 255/0）接受；透明图层上 `edit.validate` 给 1 条 warning；`capabilities.list` 含 `adjust.apply`。
  - 曲线 / 亮度对比度 / 色调分离（`test_adjust.cpp`，期望值手算，见 §6.12 的公式）：
    - 曲线：恒等表对 256 个值恒等、反转表 `255 - i` 对 256 个值等于 `255 - v`，`(10, 200, 255)` → `(245, 55, 0)`，`A = 0` 不变；k = 128 时 `(0, 128, 255)` → `(128, 127, 127)`；阶跃表 `i < 100 ? 7 : 250` 在 99 / 100 处切换。
    - 亮度/对比度：0/0 恒等；亮度 +150：100 → 250、200 → 255（钳）；−150：100 → 0、200 → 50；对比度 100（K = 101）：127 → 77、128 → 178、100 → 0、200 → 255；对比度 −50（K = 0.5）：0 → 64、100 → 114、255 → 191；k = 128 时亮度 +150：100 → 175、200 → 228（钳制后再混合，§9 解读 79）；`A = 0` 不变。
    - 色调分离：2 级 127 → 0、128 → 255；4 级 42 → 0、43 → 85、100 → 85、200 → 170、213 → 255；k = 128 时 2 级 `(127, 128, 255)` → `(63, 192, 255)`；255 级除 127 → 128 外恒等（§9 解读 80）。
    - 300×130 随机图层（含 `A = 0`）× 逐像素变化的掩码 × 8 组参数（曲线 2、亮度对比度 3、色调分离 3），有 / 无选区与 `adjust_target` + `adjust_store` 逐字节相同，`k = 0` / `A = 0` 逐字节不变。
    - 服务层：一个事务里曲线（反转）+ 亮度 50 + 色调分离 2 → 100 灰 → 255；蒙版上曲线 `i div 2` + 色调分离 3 → 255 → 128，像素不变；15 种非法参数（缺 lut、255 项、256 / −1 / 字符串 / 1.5、lut 不是数组、亮度 ±151、对比度 101 / −51 / 2.5、缺 levels、levels 1 / 256）→ `INVALID_ARGUMENT`，revision 不变。
  - 裁剪（`test_mask_service.cpp`）：300×200，上层径向渐变（半透明）+ 来自矩形选区的蒙版 + 另一个矩形选区，裁到 `(50, 40, 200, 100)`：快照尺寸、`structure: true`、2 个像素 rect + 1 个蒙版 rect 都是整画布；两层像素、蒙版、选区、合成都与裁剪前对应子矩形逐字节相同，选区 bounds `x 0 w 190`；undo 逐字节恢复 300×200（像素、蒙版、选区），redo 逐字节重现；部分在画布外的 `(-10, 90, 30, 500)` → 20×10；覆盖整画布 → warning；6 种非法（画布外、w 0、交集为空、w −3、x 0.5、缺 h）→ `INVALID_ARGUMENT`、revision 不变；选区完全在裁剪框外 → 没有选区。
  - 图层蒙版与移动像素算子（`test_mask.cpp`，期望值由独立的 Python float32 逐步模拟按 §6.13 / §6.14 的顺序算出，或由测试里的逐像素朴素实现给出）：
    - 合成：白底上红色层、蒙版 128 → `(255, 127, 127, 255)`，opacity 0.5 → G = 191；没有蒙版（停用）→ 纯红；蒙版 255 与没有蒙版逐字节相同；蒙版 0 与只有底层逐字节相同；600×520 随机图层（含 alpha 0）× 随机蒙版（缺省 77，含空瓦片、全 0 / 全 255 像素）× normal / multiply / screen（opacity 0.8）与逐像素 `composite_pixel` 参考逐字节相同。
    - 四种来源（600×300，跨瓦片的选区含 255 与渐变值）：`reveal_all` / `hide_all` 全 255 / 全 0；`selection` 共享选区对象、字节相同、缺省 0；`selection_inverse` 逐字节 `255 − m`、缺省 255；没有选区时退化为 `reveal_all` / `hide_all`。
    - 笔刷：hardness 0、size 20 的黑色印点在 `reveal_all` 上：中心 0、d = 0.5 → 128、d = 1 → 255，rect `{90,90,21,21}`，没碰到的瓦片仍是空指针；`(200, 100, 50)` 的灰度 → 124；选区 k = 128 → 127；选区只到 x = 100 时 rect 被裁、x = 100 处不变；橡皮与笔刷逐字节相同；600×560 随机蒙版（右半是缺省值的空瓦片）× 14 个随机印点（size 90、hardness 0.4、opacity 0.8、flow 0.6）有 / 无随机选区，与逐像素朴素公式逐字节相同。
    - 填充 / 调整 / 渐变：整幅黑色填充 → 缺省值 0、没有存储瓦片；`hide_all` 上整幅 `(255,255,255,128)` → 缺省 128；带 `rect` 只改矩形；选区 k = 128 时白 128 → 64、黑 → 127；先画一块再整幅反相 → 缺省 0、画过的地方 255、其余瓦片仍为空；带选区反相 → 127；阈值 100 在灰阶上 99 → 0、100 → 255；黑→白线性渐变 x = 0 / 60 / 110 / 299 → 0 / 64 / 128 / 255；红→蓝渐变（先转灰度再插值）→ 76 / 53 / 29；alpha 渐变 × opacity 0.5 × 选区 × clip 与公式相同。
    - `mask.apply`：A 200 × n 128 → 100、A 255 × n 128 → 128；520×300 随机图层逐像素等于 `quantize8(A·n/255)`（`A = 0` 与 `n = 255` 不变、颜色字节不变）；全 255 的瓦片仍与原图层共享（没有 COW）；`reveal_all` 什么都不改。
    - 跟随：`shift_mask` 5 组（含负偏移、256 对齐时共享瓦片指针、扩到 900×700、缩到 400×410）与“平移 + 缺省值”的定义逐像素相同，缺省值 9 的蒙版扩画布后新区域是 9；`resample_mask` bilinear 2 → 4 = `0, 64, 191, 255`，nearest 4 → 2 = `20, 40`，700×530 → 350×265 三种核都保持内部 30 与缺省 200、远处瓦片是空指针；`transform_mask` 平移 +0.5 bilinear 在 255 带边缘给 128、−0.5 时画布右缘取缺省值 255；300×280 非对称蒙版 90° nearest 与“目标 (x,y) = 源 (y, 279−x)、画布外 = 缺省 77”逐字节相同；900×800 蒙版旋转 10° × 0.9 bilinear / bicubic 与朴素 double 参考差 ≤ 1（差 1 的少于 20 个采样点），内部瓦片仍是共享的全 255 瓦片。
    - 合并：带蒙版的 `merge_onto`（multiply 0.7）与同样两层的 `composite_region` 逐字节相同。
    - `pixels.move`：硬选区移动 30 → 洞 `(255,0,0,0)`、目的地红色、其余逐字节不变、rect `{10,10,40,10}`；带白色 `fill` → 洞是白色；k = 128 的选区：只有洞 → alpha 127、颜色保留，红色浮动像素叠在蓝色洞上 → `(171, 0, 84, 191)`，叠在 k = 0 的蓝色上 → `(128, 0, 127, 255)`，带白色 fill → `(192, 64, 127, 255)`；移出画布左边（−15）时 rect 被裁到 `{0,10,20,10}`；620×540 随机图层（含 alpha 0）× 羽化 12 的椭圆选区 × 3 组偏移（含大半移出画布）× 有 / 无 `fill`，与逐像素朴素公式逐字节相同。
  - 蒙版服务层（`test_mask_service.cpp`）：`mask.add` 的回执（`structure: true`、`objects`、`channel: "mask"` 的整画布 rect、没有像素 rect、快照 `mask {enabled, default, generation}`、像素 generation 不变）；`mask.read` 默认整画布、部分出画布的裁剪、画布外为空、没有蒙版 → `NOT_FOUND`；11 种非法请求（重复 `mask.add`、没有蒙版的 `mask.*` 与 `channel: "mask"`、缺 `enabled`、未知 `from` / `channel`、`fill.flood` / `pixels.clear` 带蒙版通道、蒙版上不带颜色的橡皮）都不改 revision 与 journal；`selection` / `selection_inverse` 来源与 `selection.read` 的字节对应，没有选区时 `selection_inverse` 是全 0；`capabilities.list` 有 5 个新 op 与 `mask.read`。在蒙版上画：回执只有蒙版 rect、像素与像素 generation 不变、`mask.generation` 增大、`composite.read` 与导出 PNG 按 §5.8 变化（d = 0.5 处 G = 127）；一个事务里蒙版渐变 + 填充 + 整幅反相（缺省值变 0）；`mask.enable false`（`structure: true`、没有蒙版 rect、合成忽略蒙版）；4 次 undo 与 3 次 redo 逐字节恢复 / 重现蒙版与合成，undo 掉 `mask.add` 后快照没有 `mask`；journal 11 行带 `masks`，含一条 `mask: null`。跟随图层：平移（rect 是瓦片粒度的 `{0,0,286,256}`，露出区是缺省值）、整数 `layer.transform` 平移回来逐字节复原、复制（同样的字节、新的 generation）、向下合并后合成逐字节不变、两次画布大小（新区域是各自的缺省值）、图像大小、90° nearest 变换与定义逐像素相同、undo。`mask.apply` / 停用蒙版的合并 / 蒙版缩略图（512×256 左黑右白 → 64×32）。`pixels.move`：没有选区 → `INVALID_ARGUMENT`；移动后的 rect、`affected.selection`、快照选区 bounds、洞与目的地像素；undo 逐字节恢复像素与选区；带 `fill` 左移出画布；`dx = dy = 0` 经 `edit.validate` 给 1 条 warning；蒙版不随 `pixels.move` 移动。
  - 滤镜（`test_filter.cpp`）：均匀图层模糊后逐字节不变；与朴素二维参考比较（90×300，跨 3 条带；σ < 2 精确核逐像素 ±1，σ ≥ 2 与朴素三次盒式 ±1，且与真高斯的平均 alpha 差 < 2）；单点扩散左右上下对称、σ = 1.5 时中心值等于精确权重的乘积；半覆盖选区下 k = 0 逐字节不变、k = 255 等于无选区结果；USM 让边缘两侧变亮 / 变暗、threshold 大于边缘差时不变、alpha 不变；服务层的 undo 逐字节复原、半径越界 / 未知 kind / 蒙版通道 / 文字图层的错误码；alpha 0 的结果颜色字节为 0、选区内 k = 0 的洞（含带颜色的透明像素）逐字节不变（高斯 / USM × 半径 1.5 / 6）。
  - PSD（`test_psd.cpp`）：服务层往返（Unicode 名字、半透明、不透明度、正片叠底、隐藏、选区蒙版、停用的显示全部蒙版、文字图层）：图层属性、像素、蒙版字节与合成逐字节相同，报告内容；手工构造的 8 / 16 位文件（隐藏且半透明的组、调整图层、文字块、剪贴、未知混合模式、超出画布的图层）的映射与报告；CMYK、截断、签名错误被拒绝；无图层文件用 RLE 合成图。
  - 混合模式：13 种模式在 `(Cb, Cs) = (0.2, 0.6)`、`(0.8, 0.3)` 以及 color-dodge / color-burn / soft-light 的分支边界上与手算的 W3C 值比较（误差 ≤ 1e-5）；部分 alpha 的公式（multiply，ab = as = 0.5 → 0.30667）；`composite_region` 的字节结果（multiply 0.2×0.6 → 31，opacity 0.5 → 41，screen → 173）。
  - 事务：第二个 op 非法 → 文档与 revision 不变、journal 行数不变；`REVISION_CONFLICT`；缺 `document:write` 与 agent 未批准 → `PERMISSION_DENIED`；幂等重放（create / undo / 错误结果）与 256 个 key 的淘汰。
  - undo/redo：图层像素与合成逐字节恢复；undo 掉建层后 `deleted` / redo 后 `created`；新提交后 redo 分支丢弃；删除图层再 undo 恢复结构与像素；generation 单调增。
  - 其余：所有 op、`edit.validate` 的 warnings、`image.place`（单个与多二进制容器）、导出 PNG 解码后等于 `composite.read`、`document.open_png` 往返、journal 记录内容（undo 记录的瓦片摘要等于创建时的摘要）、PNG 编解码往返（含 3 块并行压缩）、SHA-256、线程池（每项恰执行一次、嵌套、异常传播）、COW。
- `e2e_worker`（`editor_e2e <editor-worker>`）：真实进程 + 管道 + DPF1 帧：握手 → 建文档 → 建层 → 提交笔刷 → `layer.read` 校验像素 → 一次写入 3 个请求（undo、read、export）验证按序应答 → 提交 `fill.flood`（空层整层填充，rect 512×512）→ 提交 `gradient.apply`（带 clip）→ `layer.read` 校验渐变中点 128 与填充色 → 提交 `canvas.resize`（512² → 640×600 居中、白色 fill；检查尺寸、rects、bounds 平移、`layer.read` 里的平移像素与透明暴露区）→ 提交 `image.resize`（→ 320×300 bilinear；检查尺寸与像素）→ undo 恢复 640 宽 → 提交 `layer.transform`（50% bilinear；rect `{32,22,544,534}`、bounds 256×256、`layer.read` 中心像素是填充色）→ 提交 `selection.set`（椭圆 `100,100 200×100`，抗锯齿；回执 `affected.selection` 与快照 bounds）→ `selection.read`（`format: r8`、`stride 200`、20000 字节，中心 255、角 0、存在中间值）→ 提交 `fill.apply` 绿色（rect 是选区包围盒；`layer.read` 第 150 行选区外逐字节不变、中心变绿）→ undo 填充（选区不变）→ undo 选区（快照 `selection: null`、`selection.read` 为空且 generation 更大）→ 提交 `adjust.apply invert`（rect 等于快照里该图层的 bounds；`layer.read` 第 150 行：alpha 0 的像素逐字节不变，其余 RGB = 255 − 原值、alpha 不变）→ undo（同一行逐字节恢复）→ 一个事务里 `selection.set` 左半边 + `mask.add from: selection`（回执的 `channel: "mask"` rect、快照 `mask.default 0`）→ `mask.read`（选区边界两侧 255 / 0、generation 与快照一致）→ `composite.read` 在蒙版为 0 处是白底 → 提交 `pixels.move`（选区跟着移动）→ 提交蒙版上的笔刷（回执是蒙版 rect，`mask.read` 中心 0）→ undo（`mask.read` 恢复 255）→ 一个事务里 `adjust.apply posterize 255`（像素）+ `brightness_contrast 0/0`（蒙版，恒等，`mask.read` 逐字节不变）→ 提交 `canvas.crop` `(5, 2, 300, 100)`（快照 300×100、`structure: true`、选区 bounds 平移到 `x 5 w 295`、`layer.read` / `mask.read` 与裁剪前读到的同一矩形逐字节相同）→ 关闭 stdin → stdout EOF、退出码 0 → journal 有 22 行合法 JSON；另起一个进程写入错误魔数 → 收到错误帧、退出码 2。

## 12. 解析器 fuzz、8/16 位性质测试与日志回放（里程碑 387）

### 12.1 editor-fuzz

Apple clang 不带 libFuzzer 运行时（`-fsanitize=fuzzer` 链接时找不到 `libclang_rt.fuzzer_osx.a`），本机也没有 Homebrew LLVM，所以 fuzz 引擎是自带的 `native/tests/fuzz/fuzz_main.cpp`，只依赖 clang 的 SanitizerCoverage：

- **构建**：CMake 选项 `EDITOR_FUZZ=ON`（要求 `EDITOR_SANITIZE=ON` 和 clang）给全部目标加 `-fsanitize-coverage=inline-8bit-counters`，并多出一个可执行文件 `editor-fuzz`。普通构建、`editor_tests` 不受影响。`tools/fuzz.sh build` 在 `native/build-fuzz/`（`.gitignore` 忽略 native 下所有以 `build-` 开头的目录）里构建。
- **覆盖反馈**：每个编译单元的模块构造函数都会用同一段计数器区间调用 `__sanitizer_cov_8bit_counters_init`，引擎按起止地址去重（否则约 6600 万个计数器、每秒只能跑几次）；Worker 全部插桩后约 40.9 万个计数器。每次执行前清零，执行后把每个计数器的值按 libFuzzer 的 8 档（1、2、3、4–7、8–15、16–31、32–127、128+）记为特征，出现新特征的输入进语料并写盘。
- **变异**：单比特翻转、随机字节、“有趣的整数”（0、1、255、256、32767、65535、0x7fffffff、0xffffffff、16384、30000 等，大端 / 小端，1 / 2 / 4 字节）、整数加减 ±16、删除 / 插入 / 区内复制、与另一条语料拼接、截断、0x00 / 0xff 填充、找 `8BIM` / `8B64` 块改写其长度字段，以及一份 PSD 块键 / 描述符类型 / PNG 块 / ICC 标签 / EngineData 关键字 / 日志 JSON 键的词典。每次叠加 1–4 个变异；一半概率从最近四分之一的语料里挑。
- **崩溃**：ASan / UBSan 的死亡回调（`__sanitizer_set_death_callback`）和每次执行的 `setitimer` 超时（默认 20 s）把当前输入写进 `crashes/`；进程随后退出，`tools/fuzz.sh run` 在预算内重启（语料在盘上，不丢）。`ASAN_OPTIONS` 默认 `max_allocation_size_mb=3072:hard_rss_limit_mb=6144`，所以“小文件让解码器分配几 GB”也算发现。`--minimize` 每次尝试 fork 一个子进程，按二分块大小删字节，保留“仍然崩溃”的最短输入。
- **预算限制**：目标函数先用和 Kernel 相同的方式看尺寸（`psd_dimensions` / `image_dimensions` / `estimate_*`），超过 2²² 像素或估计 1 GiB 的输入直接返回，不解码。这是 fuzz 吞吐的取舍：大尺寸本身由 Kernel 的 `check_canvas` / `admit` 拒绝，不在这里测。

### 12.2 目标

| 目标 | 入口 | 覆盖的解析器 |
|---|---|---|
| `psd` | `read_psd(…, Buffers)`、`psd_icc` | 头、色彩模式数据、图像资源、图层与蒙版、PackBits / raw 通道、合成图、Alpha 通道 |
| `psd-import` | `read_psd(…, Streamed)` + `fetch`，`psd_composite_rows`、`psd_alpha_bytes`、`psd_mask_bytes`，`import_psd`（16 位时 `complete_low_planes`） | M369 / M374 的流式路径；`TySh` / EngineData 文字、`lfx2` 样式、调整与填充图层、`SoLd` / `PlLd` / `lnk2` 智能对象（含嵌套 PSD）、`artb` 画板、矢量蒙版 |
| `image` | `sniff_image`、`embedded_icc`、`embedded_xmp`、`image_orientation`、`oriented_dimensions`、`estimate_image`、`decode_image`（含 16 位低字节输出） | 流式 PNG、JPEG（stb）、EXIF、GIF、BMP、TIFF、Portable Bit Map 与 Targa（§6.95） |
| `image-stb` | `decode_image_stb` | stb_image 回退路径 |
| `raw` | `decode_raw`、`encode_raw` | Photoshop Raw 的版式核对、交错与平面、字节顺序；解码成功时按同一版式重新编码必须得到原字节（§6.95） |
| `png` | `decode_png` | 整张 PNG 解码 |
| `tiff` | `decode_tiff`、`tiff_icc`、`tiff_orientation`、`tiff_xmp` | 自己的 TIFF 读取 |
| `icc` | `parse_icc`、`profile_from_icc` + 两个方向的 `ColorTransform`、`linear_table`、`icc_is_cmyk_output`、`icc_description`（lcms2） | 自己的 ICC 曲线 / 矩阵解析与 lcms2 打开描述文件 |
| `icc-proof` | `build_proof_lut`（输入作校样描述文件；以及输入作源、合成 CMYK 作校样） | M378 的 lcms2 校样链 |
| `descriptor` | `read_descriptor`、`read_versioned_descriptor`，成功后再写回 | 描述符（`lfx2`、`TySh`、`artb`、`SoLd` 等共用） |
| `engine` | `parse_engine_data`，成功后 `write_engine_data` | EngineData 文本 |
| `linked` | `psd_linked_files` | `lnk2` / `lnk3` / `lnkD` / `lnkE` |
| `journal` | 前 4 字节（小端）是 WAL 长度，其后是 WAL 和 pack；写进新的数据目录，经 `Service` 调 `journal.list`、`document.recover`，成功时读整张合成图再关闭 | 恢复时的日志回放（`recovery.cpp` `replay`、`index_pack`、瓦片装回） |

`.abr` 由页面解析（`apps/editor-ui/src/formats/abr.ts`），不在 Worker 里；它的变异性质测试在 `abr.test.ts`（4000 个变异文件，要么解析出 `data.length = w·h` 的笔尖，要么抛普通 `Error`，不允许 `TypeError` / `RangeError`）。

### 12.3 种子与用法

```bash
tools/fuzz.sh build                                   # native/build-fuzz/editor-fuzz
tools/fuzz.sh seeds ~/.cache/dopame/psd-tools-96eb134 # FUZZ_DIR（默认 native/build-fuzz/work）/seeds/<target>/
tools/fuzz.sh run psd-import 600                      # nice 10，崩溃后重启，日志 <FUZZ_DIR>/<target>/log.txt
tools/fuzz.sh minimize psd <crash>                    # 写 <crash>.min
tools/fuzz.sh replay psd native/tests/fixtures/hostile/psd/*
```

种子：psd-tools 语料与 `native/tests/fixtures` 里 ≤ 256 KB 的 PSD / PSB（263 个）；`write_psd` 生成的 8 / 16 位、RGB / 灰度、带组、蒙版和 Alpha 通道的小文件；从语料原始字节里切出的版本化描述符（3092 段）、EngineData（39）、`lnk*` 块（7）；编码器产出的 PNG（8 / 16 位、带 iCCP / XMP）、JPEG（带 ICC / XMP、EXIF 方向 3 和 6）、TIFF（带 ICC / XMP）、BMP、GIF、Targa（32 位 RLE、24 位、16 位 RLE、8 位灰度 RLE）、Portable Bit Map（二进制与 ASCII 的 PBM、ASCII PGM、PPM、RGBA 与灰度加 alpha 的 PAM、`maxval 1000` 的 16 位 PGM）；macOS 系统目录里 < 48 KB 的 PNG / JPEG / GIF / BMP / TIFF 与 ICC 描述文件；`record_session` 录的 6 个日志。

### 12.4 发现、忽略表与回归

- 已修四处：PSD 合成图通道数少于色彩模式；PSD 的 Alpha 通道同时是合成图透明度时读已移走的平面；日志回放把超出范围的浮点数转成整数（含非有限值或绝对值超过 2³¹−1 的浮点数的记录按写了一半的行处理，画布超过 `kMaxCanvas` 的日志不恢复）；羽化后为空的蒙版（`refresh_mask_display` 里 `feather_selection` 返回空指针，空结果现在按全 0 处理）。详见里程碑 387。
- 第三方代码里的有符号溢出按 §11 的先例进 `native/sanitize-ignorelist.txt`，不改第三方源码：`stbi__idct_block`（stb_image 2.30 的 JPEG IDCT，损坏的系数让 `int` 乘加溢出，结果最后钳到 0–255）；`_cmsToFixedDomain`（lcms2 2.16 `lcms2_internal.h` 的定点换算内联函数，在 `cmsintrp.c` `Eval4Inputs` 四输入插值、建色域检查管线时溢出；ignorelist 的 `fun:` 按产生检查的函数匹配，内联前的函数是 `_cmsToFixedDomain`，所以写它而不是 `Eval4Inputs`，这也让所有调用处都不再检查这一种溢出）。lcms2 这一处用只开 ASan、不开 UBSan 的单独构建复跑同一个样本，四种意图都建出变换，没有越界访问；两处的样本都在 hostile 语料里，sanitizer 构建会经过它们。

- `tests/fixtures/hostile/<target>/` 里放最小化后的崩溃样本；`editor_tests` 的 `hostile_inputs_from_fuzzing_are_rejected_cleanly` 在普通构建里把每个样本交给同名目标跑一遍（目录名必须是已知目标，样本数为 0 算失败）。在 sanitizer 构建里同一个测试就是 ASan / UBSan 回归。
- 每个修掉的缺陷另有一个在普通构建里也能失败的断言测试（见里程碑 387）。

### 12.5 日志回放

`journal_replay_of_random_sessions_matches_the_live_composite`：8 个随机种子，每个在 16–300 像素见方的文档上做 24 步随机操作（建层、填充矩形、矩形 / 椭圆选区、从选区加蒙版、混合模式、不透明度，约 1/10 概率撤销），记下 revision 和整张合成图的 SHA-256；然后把 WAL + pack 放进新的数据目录，在新的 Kernel 里 `document.recover`，合成图摘要必须相同。录制与回放的函数（`fuzz::record_session` / `fuzz::replay_journal`）与 `journal` fuzz 目标共用。另外两个测试在录好的 WAL 上改字段：最后一条记录的 `time_ms` 改成 `1.79617e+219` / `-4e9` / `1e400` 时恢复落在更早的 revision 且 `discarded_bytes > 0`；快照的 `width` 改成 70000 时不恢复。

### 12.6 8/16 位性质

`tests/operators/composite/test_depth_props.cpp`，61×37（小于一块瓦片）的随机像素，16 位输入取 lo = hi（即 v·257），比较可见像素（alpha 0 的颜色不比较：16 位路径会改写透明像素下的颜色，8 位路径不改，两者都看不见）。“取整到 8 位”是 (hi·256 + lo + 128) / 257。

| 性质 | 算子 | 容差 | 实测 |
|---|---|---|---|
| 16 位结果取整到 8 位与 8 位结果相同 | 调整：反相、去色、色阶、曲线、亮度 / 对比度、曝光度、色相 / 饱和度、通道混合器（各 12 组随机参数） | 1 | 0 |
| 同上 | 渐变：线性、径向、角度、对称、菱形，正常 / 正片叠底，16 组 | 1 | 0 |
| 同上 | 合成：除溶解外的 26 种混合模式，两层随机 alpha，随机不透明度 | 1 | 0 |
| 对合 | 16 位反相两次，hi / lo 独立随机 | 0 | 0 |
| 恒等 | 默认参数的色阶、亮度 / 对比度、曝光度、色相 / 饱和度、通道混合器 | 1（16 位） | 0 |
| 16 位不丢级 | 色阶（输入 16–48、γ 1.4）作用于 16 位渐变：单调，且不同输出值 ≥ 8 位结果的 8 倍 | — | 2253 对 32 |

## 13. 文件索引

下表按层列出每个源文件的职责与实现要点，是 §1.2 目录表的细目。“层”一列用库名的简写：base 是 `editor_base`，color 是 `editor_color`，model 是 `editor_model`，ops 是 `editor_ops`，io 是 `editor_io`，text 是 `editor_text`，document 是 `editor_document`，worker 是 `editor_service` 与 `editor-worker`。

| 文件 | 层 | 职责 |
|---|---|---|
| `include/editor/base/geometry.hpp` | base | `IRect` 与求交、合并、64 位裁剪；`Rgba8`；`level_canvas`（按级别读取的画布尺寸） |
| `include/editor/base/tile_grid.hpp` | base | 瓦片坐标工具：`TileRange` / `tile_range(rect)`、`local_of`（矩形换到瓦片内坐标）、`complete_tile`、`for_each_tile`、`parallel_tiles`（按行优先给出 `(tx, ty, i)`） |
| `include/editor/base/endian.hpp`、`include/editor/base/name_table.hpp` | base | 大 / 小端读写（`load_*` / `store_*`）、带边界检查的 `ByteReader`（越界抛 `ByteRangeError`）与 `ByteWriter`（写入容器或回调，字节序显式）；`NameEntry<E>` 名字表、`find_name`、`name_list`（“a、b 或 c”的报错文本由表生成） |
| `include/editor/base/color_math.hpp` | base | 常数 `kPi`、Rec.601 亮度；sRGB 传递函数 `srgb_to_linear` / `linear_to_srgb`（曝光调整用，不夹值）与 `linear_to_srgb_clamped`（渐变插值用，先夹到 [0, 1]） |
| `include/editor/base/text_encoding.hpp`、`src/base/text_encoding.cpp` | base | UTF-8 ↔ UTF-16（含代理对）与 Mac Roman；PSD 名字、描述符字符串、ICC `mluc` 共用 |
| `include/editor/base/durable.hpp`、`src/base/durable.cpp` | base | 落盘：`sync_file`（`Durability::Os` = `fsync`；`Device` = macOS `F_FULLFSYNC`，失败退回 `fsync`）、`sync_directory` / `sync_parent`（rename 之后落盘目录项） |
| `include/editor/base/status.hpp`、`src/base/status.cpp` | base | `StatusCode`（协议错误码）、`Error` 异常、`retryable` 规则；`MemoryRefusal`（导入接收拒绝，带估算 / 可用 / 预算字节，服务层写进 `error.details`，§6.70） |
| `include/editor/base/tile_store.hpp`、`src/base/tile_store.cpp` | base | 256² RGBA8 瓦片、`Raster`（稀疏瓦片网格 + 写时复制）、瓦片内非透明包围盒 |
| `include/editor/base/memory.hpp`、`src/base/memory.cpp` | base | 页分配与瓦片块缓存、堆归还（§6.18）；`physical_memory`（macOS `hw.memsize`，Linux `_SC_PHYS_PAGES`，其他 0 = 未知）与 `process_footprint`（macOS `TASK_VM_INFO.phys_footprint`，Linux `/proc/self/statm` 常驻页），§6.70 |
| `include/editor/base/sha256.hpp`、`src/base/sha256.cpp` | base | 自写 SHA-256：ARMv8 SHA2 指令路径 + 可移植路径 |
| `include/editor/base/crc32c.hpp`、`src/base/crc32c.cpp` | base | 自写 CRC-32C（Castagnoli）：ARMv8 CRC32 指令、x86-64 SSE4.2 指令与 8 张表的可移植路径（§6.106） |
| `include/editor/base/mapped_file.hpp`、`src/base/mapped_file.cpp` | base | 只读 `mmap` 的 RAII 封装（资产、WAL、瓦片包）；保留文件描述符，`read` 用 `pread` 读一段（流式 PSD 解码用它代替经映射读，§6.83） |
| `include/editor/base/blob.hpp`、`unique_fd.hpp`、`temp_file.hpp` | base | RAII：响应二进制的共享所有权；只能移动的文件描述符；`TempFile`（析构时删除，`commit()` 后保留，`moved_to()` 跟随 rename） |
| `include/editor/assets/codecs/zlib_stream.hpp` | io | 不可复制的 `InflateStream` / `DeflateStream`（zlib 在 `z_stream` 里存了回指，不能移动） |
| `include/editor/scheduler/thread_pool.hpp`、`src/scheduler/thread_pool.cpp` | base | 固定线程池，`parallel_for`（原子计数领取任务，调用线程也干活；嵌套调用在当前线程串行；领每个条目前查当前 `Interrupt`；`Redirect` 把本线程的调用转到另一个池或串行，§3） |
| `include/editor/scheduler/interrupt.hpp` | base | `Interrupt`（原子取消标志）与 `InterruptScope`（线程局部的当前中断），实现在 `thread_pool.cpp`（§3） |
| `include/editor/base/scratch.hpp`、`src/base/scratch.cpp` | base | 算子的线程局部暂存：`thread_local ScratchBuffer<T>` 加作用域内的 `ScratchLease<T>`（像 `std::vector<T>` 一样用，可给最小长度）；每个缓冲登记在一个全局链表里，`trim_scratch(keep)` 释放不在租用中、超过 `keep` 字节的缓冲，返回释放的字节数。租用中的缓冲不会被别的线程释放；同一线程里嵌套租用同一个缓冲时共用它（与原来的 `thread_local std::vector` 一样） |
| `include/editor/base/limits.hpp` | base | 帧大小上限 `kMaxJsonBytes` / `kMaxBinBytes`；`document/` 的读像素与导出也按它拒绝过大的结果，所以放在 `base/`，不依赖帧传输 |
| `include/editor/host/frame.hpp`、`src/host/frame.cpp` | base | DPF1 帧读写（`writev` 一次写出头 + JSON + 二进制）、超限帧丢弃（上限取自 `base/limits.hpp`） |
| `include/editor/color/color_profile.hpp`、`src/color/color_profile.cpp` | color | ICC 配置文件的解析、合成与描述（§6.42）；16 位进出的矩阵加曲线转换 `ColorTransform16`（§6.113），线性段按公式、逐项相同才算同一配置文件、曲线有限且不降的检查（§6.115） |
| `include/editor/color/color_convert.hpp`、`src/color/color_convert.cpp` | color | 矩阵 / TRC 色彩转换（§6.42） |
| `include/editor/color/proof_lut.hpp`、`src/color/proof_lut.cpp` | color | lcms2 软校样 LUT（§6.84） |
| `include/editor/model/blend_mode.hpp`、`src/model/blend_mode.cpp` | model | 混合模式 `BlendMode` 与它的名字表（`parse_blend_mode`、`blend_mode_name`、`blend_mode_names`） |
| `include/editor/model/gradient.hpp`、`src/model/gradient.cpp` | model | 渐变色标 `GradientColorStop` / `GradientAlphaStop`、插值方式 `GradientInterpolation` 与它的名字函数 |
| `include/editor/model/mask.hpp`、`src/model/mask.cpp` | model | 不可变的 256² 8 位瓦片网格 `Mask` 与它的成员、`MaskTile`，指针别名 `MaskPtr` / `SelectionPtr`，瓦片内读行的 `mask_row` 与 `mask_tile_bounds` |
| `include/editor/model/layer_mask.hpp` | model | `LayerMask`（网格、画布外部分、浓度与羽化、显示缓存）与读显示网格的内联函数 |
| `include/editor/model/transform.hpp` | model | 变换矩阵 `Affine`、`Projective` |
| `include/editor/model/palette.hpp` | model | 索引颜色的调色板 `PaletteColor` 与查找表指针 `PaletteLut` |
| `include/editor/model/shape.hpp` | model | 形状图层 `ShapeSpec` 与它的枚举 |
| `include/editor/model/blend_if.hpp` | model | 混合颜色带 `BlendRange`、`BlendIf` |
| `include/editor/model/adjust.hpp`、`src/model/adjust.cpp` | model | 调整参数 `AdjustParams` 与它的成员类型、`AdjustKind` 的名字函数 |
| `include/editor/model/overflow.hpp` | model | 画布外像素的别名 `Overflow`、`MaskOverflow` |
| `include/editor/model/found_photo.hpp` | model | 找照片的结果 `FoundPhoto`（中心、宽高与角度） |
| `include/editor/model/layer_style.hpp`、`src/model/layer_style.cpp` | model | `LayerStyle`、各效果的结构体与等高线 `Contour`（`Contour::identity`） |
| `include/editor/model/fill_layer.hpp` | model | 填充图层 `FillLayerSpec` |
| `include/editor/model/filter_kind.hpp` | model | 滤镜种类 `FilterKind`（里程碑 425 从 `filter.hpp` 移出，Filter Gallery 的参数结构要用它） |
| `include/editor/model/filter.hpp` | model | 各滤镜的参数结构与 `FilterParams`（§6.19.1） |
| `include/editor/model/filter_gallery.hpp` | model | Filter Gallery 47 种滤镜的参数结构（键、范围、缺省值）、`GallerySettings`、`GalleryParams`（§6.19.2） |
| `include/editor/model/smart_object.hpp` | model | `SmartObject`、`SmartFile`、`SmartFilter`（已解析的 `Parsed<FilterParams>` 与指向原始参数的共享指针，§6.91） |
| `include/editor/operators/kernels/hash.hpp` | ops | 决定像素的哈希与噪声：`coord_hash`（溶解、笔刷抖动）、`cell_hash`（污点修复的纹理格）、`hash3`（内容识别的随机选点）、`pcg_hash` / `unit_hash`（滤镜的杂色、纤维、晶格）、`style_noise`（图层样式的杂色）；各自的常数不同，集中在一处但算法不合并 |
| `include/editor/operators/kernels/box_blur.hpp` | ops | 滑动窗口方框均值 `box_line<Edge, Norm, Acc, Lanes>`：一条线上 `n` 个位置，每个位置 `Lanes` 个相邻的值（行方向是一个像素的通道，列方向是一条带的整行）；边界规则 `BoxClamp`（重复边上的值）、`BoxZero`（界外按 0）、`BoxShrink`（窗口在边上收缩、按实际个数平均）；归一 `BoxScale`（乘 `1 / 窗口宽` 的 `float`）或 `BoxDivide`（用累加类型除）；累加类型 `float` / `double`。各调用点原来的运算顺序（夹边时先算两数之差再累加，按 0 时分开加减）都保留，所以输出逐字节不变 |
| `include/editor/operators/kernels/otsu.hpp` | ops | `otsu_threshold(values, hi)`：256 个分箱的 Otsu 阈值，分箱范围是 [0, `hi`]；对焦区域传 1，对象选择（`grabcut.cpp`）传最大得分 |
| `include/editor/operators/kernels/edt.hpp` | ops | 一维平方距离变换（Felzenszwalb）`edt_1d<Capped>(f, d, n, v, z, inf)`：输入 / 输出可以是 `float` 或 `double`；`Capped` 时结果夹到 1e20（图层样式的距离场），否则不夹（快速选择）；`inf` 是包络的哨兵值，两处原来分别用 1e300 与 1e30，照旧传入 |
| `include/editor/operators/kernels/resample.hpp` | ops | 重采样的公共件：`AxisTaps<W>` 与 `resample_taps<W>`（一条轴上按 `resample_kernel` 取的抽头，权重类型 `float` 给自由变换、`double` 给蒙版变换，和都用 `double` 累加）；`premul_texel`（8 位像素 → 预乘浮点，空瓦片为 0）与 `bilinear_premul(texel, fx, fy, acc)`（四个预乘取样的 `float` 双线性，越界规则由调用方的 `texel` 决定；镜头校正、扭曲、置换在用）。液化（`double` 权重、跳过越界取样）与艺术效果滤镜的单通道双线性运算顺序不同，没有合并 |
| `include/editor/operators/kernels/thumbnail.hpp` | ops | `block_thumbnail<Sums>`：按块平均缩小的骨架（尺寸、列映射、按输出行并行），图层缩略图（RGBA，按 alpha 加权）与蒙版缩略图（8 位）各给一个累加函数与一个输出函数 |
| `include/editor/operators/composite/blend.hpp`、`src/operators/composite/blend.cpp` | ops | 27 种混合模式（含不可分离的 HSL 与深色 / 浅色）、特殊八种的 Fill、溶解噪声 `dissolve_noise`、§6 合成公式、`dispatch_blend`（运行时模式 → 模板实例）、`v/255` 查表、8 位量化、`clamp01` |
| `include/editor/operators/composite/composite.hpp`、`src/operators/composite/composite.cpp` | ops | 区域合成（`composite_region`、单瓦片 `composite_tile`）、组的背景栈、调整图层、剪贴（source-atop）、`merge_onto`（向下合并） |
| `include/editor/operators/composite/raster_ops.hpp`、`src/operators/composite/raster_ops.cpp`、`raster_internal.hpp` | ops | 读写像素、填充（直写 / source-over）、清除、平移、图案平铺 `tile_pattern`、按级别读取 `read_level_rgba`、缩略图；`over_pixel` |
| `include/editor/operators/paint/brush.hpp`、`src/operators/paint/brush.cpp`、`brush_heal.cpp`、`brush_smudge.cpp`、`brush_internal.hpp` | ops | §5 笔刷流水线（按瓦片分箱、按瓦片并行；画笔 / 橡皮 / 仿制 / 历史记录 / 减淡加深海绵 / 模糊锐化）；修复画笔与污点修复（`brush_heal.cpp`）；涂抹（`brush_smudge.cpp`）；同一套覆盖率写到蒙版（`apply_stroke_mask`） |
| `include/editor/operators/paint/erase.hpp`、`src/operators/paint/erase.cpp` | ops | 背景橡皮擦、魔术橡皮擦的像素算法（参数结构 `BackgroundEraseParams` / `MagicEraseParams`） |
| `include/editor/operators/paint/flood.hpp`、`src/operators/paint/flood.cpp` | ops | §5.1 油漆桶与魔棒的区域查找（按瓦片分层的扫描线填充、按轮次并行、整块瓦片快速路径） |
| `include/editor/operators/paint/gradient.hpp`、`src/operators/paint/gradient.cpp` | ops | §5.2 五种渐变（按瓦片并行、SoA 向量化）；写到蒙版（`apply_gradient_mask`） |
| `include/editor/operators/geometry/resize.hpp`、`src/operators/geometry/resize.cpp` | ops | §5.3 画布大小、§5.4 图像大小 |
| `include/editor/operators/geometry/resample_rows.hpp`、`src/operators/geometry/resample_rows.cpp` | ops | §6.113、§6.115 导出用的流式重采样（按行升序读源，Float64 累加；纵向缩小超过一半时按目标行累加，内存有界；输出直通或预乘） |
| `include/editor/operators/geometry/transform.hpp`、`src/operators/geometry/transform.cpp` | ops | §5.5 自由变换（仿射与透视，逆映射、预乘采样、按 64×64 目标块并行） |
| `include/editor/operators/geometry/rotate.hpp`、`src/operators/geometry/rotate.cpp` | ops | §5.19 图像旋转 / 翻转（无损） |
| `include/editor/operators/stitch/features.hpp`、`src/operators/stitch/features.cpp` | ops | §6.99 类 ORB 特征点（FAST-9、Harris、方向、256 位描述子）与双向比值匹配 |
| `include/editor/operators/stitch/registration.hpp`、`src/operators/stitch/registration.cpp`、`stitch_math.hpp` | ops | §6.99 单对 RANSAC（单应、相似、平移）、3 × 3 矩阵与小型线性代数 |
| `src/operators/stitch/bundle.cpp` | ops | §6.99 生成树初值、平面与旋转模型的 Levenberg–Marquardt 整体配准、焦距与 `k1`、波形校正 |
| `include/editor/operators/stitch/photomerge.hpp`、`src/operators/stitch/photomerge.cpp`、`projection.cpp` | ops | §6.99 Photomerge 流程、布局选择、透视 / 柱面 / 球面投影（`PanoMap`）、画布放置、进度 |
| `src/operators/stitch/compose.cpp`、`stitch_internal.hpp` | ops | §6.99 低分辨率投影、暗角拟合、增益、图割接缝、全分辨率变形 |
| `src/operators/stitch/blend.cpp` | ops | §6.99 接缝标签到蒙版、分块的拉普拉斯多频段融合 |
| `include/editor/operators/selection/selection.hpp`、`src/operators/selection/mask.cpp` | ops | `Mask` 的成员实现与瓦片工具（共享的全 255 / 均匀瓦片、`finish_mask_tile`） |
| `src/operators/selection/selection_shape.cpp` | ops | 形状光栅化（矩形 / 椭圆 / 多边形 / 全选，4×4 超采样）、`rasterize_shape` |
| `src/operators/selection/selection_feather.cpp` | ops | 可分离高斯羽化（`blur_tile`、`gaussian_weights`）、组合模式（`apply_grid`、`apply_coverage`）、`feather_selection` |
| `src/operators/selection/selection.cpp`、`selection_internal.hpp` | ops | 组合模式名、色彩范围、来自 alpha、反选、平移、`selection.read` 的读出 |
| `include/editor/operators/selection/selection_modify.hpp`、`src/operators/selection/selection_modify.cpp` | ops | §5.6.1 选择 > 修改、编辑 > 描边的带 |
| `include/editor/operators/selection/layer_mask.hpp`、`src/operators/selection/layer_mask.cpp`、`layer_mask_internal.hpp` | ops | §5.8 图层蒙版的四种来源、瓦片访问、读出 / 缩略图 / 按级别读取、`mask_from_bytes`、`mask.apply` |
| `include/editor/operators/composite/plane.hpp`、`overflow.hpp`、`src/operators/composite/overflow.cpp` | ops | 画布外像素（`OffCanvas`）的平面通用几何：平移、重采样、旋转、变换、收集 / 散开、按蒙版遮罩；只用到算子层的类型，所以和其他算子放在一起 |
| `include/editor/operators/selection/mask_transform.hpp`、`src/operators/selection/mask_transform.cpp` | ops | 蒙版跟随图层：平移 / 画布（`shift_mask`）、图像大小（`resample_mask`）、仿射与透视变换 |
| `include/editor/operators/selection/mask_lut.hpp`、`src/operators/selection/mask_lut.cpp` | ops | 蒙版上的填充 / 调整：`(k, n)` 查表 `apply_mask_lut` |
| `include/editor/operators/paint/move_pixels.hpp`、`src/operators/paint/move_pixels.cpp` | ops | §5.9 `pixels.move` |
| `include/editor/operators/adjust/adjust.hpp`、`src/operators/adjust/adjust.cpp`、`adjust_auto.cpp` | ops | §5.7 调整（逐通道查表、SoA 浮点行、选区遮罩、共享瓦片分组）、`AdjustMap`（调整图层）；自动色调 / 对比度 / 颜色与色调均化（`adjust_auto.cpp`） |
| `include/editor/operators/filter/filter.hpp`、`src/operators/filter/filter*.cpp`、`filter_internal.hpp` | ops | §5.11 滤镜：`filter.cpp`（名字表、分发、高斯 / USM / 高反差 / 方框核心）、`filter_blur.cpp`（动感、3×3 / 5×5、中间值、最小 / 最大值）、`filter_stylize.cpp`（浮雕 / 查找边缘、扩散 / 风、等高线、拼贴、马赛克 / 曝光过度、晶格化 / 点状化）、`filter_distort.cpp`（扭曲、位移）、`filter_render.cpp`（添加杂色、云彩、纤维）、`filter_other.cpp`（自定、平均、HSB/HSL）；共用的 `run_pixel_filter` / `run_window_filter` 骨架（§6.30.1） |
| `include/editor/operators/style/layer_style.hpp`、`src/operators/style/effects.cpp` | ops | §5.12 图层样式与派生栅格 `render_effects`、距离变换、类高斯模糊；效果通道表 `kEffectsBelow` / `kEffectsAbove` / `kEffectChannels`（§6.31） |
| `include/editor/operators/style/shape.hpp`、`src/operators/style/shape.cpp` | ops | §5.13 形状图层的光栅化 |
| `include/editor/operators/style/fill_layer.hpp`、`src/operators/style/fill_layer.cpp` | ops | §5.17 填充图层的光栅化 `render_fill_layer` |
| `include/editor/assets/codecs/png_codec.hpp`、`src/assets/codecs/png_codec.cpp` | io | PNG 编解码（并行编码：行滤波 + 分块 zlib）、JPEG 编码、`flatten_over_white` |
| `include/editor/assets/codecs/image_codec.hpp`、`src/assets/codecs/image_codec.cpp`、`codec_internal.hpp` | io | 流式 PNG 解码、JPEG 解码、尺寸探测、解码前的内存估算 `estimate_image` / `tile_grid_bytes`（§6.70）；`codec_internal.hpp` 放两边共用的 `kPngSignature`、PNG 块遍历 `walk_png_chunks`、JPEG 段遍历 `walk_jpeg_segments`、Paeth 预测器与 stb 缓冲的 `HeapPtr` |
| `src/assets/psd/psd_descriptor_internal.hpp`、`psd_descriptor.cpp` | io | PSD 描述符：`Descriptor`（`nlohmann::ordered_json`）的读写与取值函数，只给 `assets/psd/` 与 `document/psd/`（§6.91） |
| `include/editor/assets/psd/psd_codec.hpp`、`src/assets/psd/psd_read.cpp`、`psd_write.cpp`、`psd_internal.hpp` | io | PSD / PSB 读、PSD 写；只处理字节，不认识文档；`read_psd` 有两种像素方式：`PsdPixels::Buffers` 把图层与合并图解成整块 RGBA（测试与对照用），`PsdPixels::Streamed` 只校验结构、记下通道位置，由 `psd_layer_rows` / `psd_composite_rows` 按条带经 `RowSink` 交出 RGBA 行（打开文件走这一种，§6.82；`PsdDocument::fetch` 设了时条带的压缩字节用它读，蒙版、alpha 通道由 `psd_mask_bytes` / `psd_alpha_bytes` 在导入时逐个解，§6.83）；`estimate_psd` 只走图层记录的矩形，不解码（§6.70） |
| `include/editor/assets/psd/psd_filter_effects.hpp`、`src/assets/psd/psd_filter_effects.cpp` | io | 全局块 `FEid` / `FXid`：按条目解析（`placed` id、矩形、通道、滤镜蒙版），生成未压缩的条目与版本 3 的块（§6.96） |
| `include/editor/assets/codecs/pnm_codec.hpp`、`src/assets/codecs/pnm_codec.cpp` | io | Portable Bit Map 读写（§6.95）：P1–P7 文件头与注释、maxval 1–65535（超过 255 时 16 位）、PBM / PGM / PPM 的二进制与 ASCII 写入、带 alpha 的 PAM 写入 |
| `include/editor/assets/codecs/raw_codec.hpp`、`src/assets/codecs/raw_codec.cpp` | io | Photoshop Raw 读写（§6.95）：版式核对、按条带把交错或平面、两种字节顺序的样本换成大端平面，以及反方向的写入（按带读一次源、按位置写，§6.115） |
| `include/editor/assets/codecs/tga_codec.hpp`、`src/assets/codecs/tga_codec.cpp` | io | Targa 读写（§6.95）：文件头校验兼嗅探、RLE、四种原点、色板、alpha 位数与扩展区、16 / 24 / 32 位与灰度写入 |
| `src/assets/codecs/compression.cpp`、`compression_internal.hpp` | io | PSD 与 TIFF 共用的 PackBits 编解码、`inflate_exact`（按 `UINT_MAX` 分段喂 zlib，产出必须正好等于期望字节数）、`InflateReader`（同一规则的分段版：每次 `read` 交出要的字节数，流提前结束或数据坏了返回 false）、`inflate_fits`（按 deflate 最大压缩比先拒绝不可能的尺寸） |
| `include/editor/assets/store/asset_store.hpp`、`src/assets/store/asset_store.cpp` | io | 资产库（类型化接口，不认识 JSON）、`OutputAsset`（导出中途失败时自动释放；`write_at` 按位置写，关闭时重新算摘要，§6.115） |
| `include/editor/assets/store/journal.hpp`、`src/assets/store/journal.cpp` | io | WAL 追加写 + `fsync`、瓦片包、检查点压缩、包头编解码 |
| `include/editor/assets/store/wal_frame.hpp`、`src/assets/store/wal_frame.cpp` | io | WAL 记录的帧：`R1`、长度、CRC-32C 的编码与读取，判断坏帧之后是否还有完好的帧（§6.106） |
| `include/editor/text/text_spec.hpp` | text | 文字引擎的输入 `TextSpec`：内容、基本样式、逐 run 的可选样式、行距、原点、文本框、对齐、竖排、抗锯齿与路径 `TextPathSpec`（§6.91、§6.98） |
| `include/editor/text/text_path.hpp`、`src/text/path_geometry.cpp`、`path_internal.hpp`、`layout_path.cpp` | text | 路径文字（§6.98）：子路径展平、弧长与位置互换、带内区间；沿路径与形状内的排版 |
| `include/editor/document/args/args.hpp`、`src/document/args/args.cpp` | document | JSON 参数校验（类型、范围 `get_int_in` / `get_number_in`、名字表 `get_enum` 与 `name_to_enum`（后者收已取出的字符串和报错用的字段名，消息同样是“<字段> must be a, b or c”）、颜色、矩形、坐标 `finite_coordinate`），错误统一成 `INVALID_ARGUMENT` |
| `include/editor/document/args/*_args.hpp`、`src/document/args/*_args.cpp` | document | 各结构的 JSON 形式：调整、形状、样式（含 `refresh_effects`）、填充图层、滤镜（`parse_filter` = `parse_filter_params` + `scope_filter`）、文字（校验的 `parse_text` 与转换的 `text_spec_from_json`，§6.91、§6.92）、资产请求（`asset_begin` / `asset_chunk` / `asset_commit` / `asset_read`、`asset_json`） |
| `include/editor/document/smart_filter.hpp` | document | `SmartFilterArgs`（智能滤镜的原始参数，回执与 journal 原样输出）与 `make_smart_filter`（§6.91） |
| `include/editor/document/document.hpp`、`src/document/document.cpp` | document | `Layer` / `DocState` / `Document` / `HistoryEntry`，状态差分、generation 分配、变化瓦片枚举、快照 JSON |
| `include/editor/document/history_memory.hpp`、`src/document/history_memory.cpp` | document | 历史的字节账：`measure_history`（当前状态、快照、预览停放分支、各条历史各自独占的瓦片字节，按指针去重）、`drop_for_budget`、`default_history_budget`（§6.70） |
| `include/editor/document/layer_tree.hpp`、`src/document/layer_tree.cpp` | document | 图层组的树操作与合成程序 `composite_program`（§6.22） |
| `include/editor/document/path.hpp`、`src/document/path.cpp` | document | §5.16 路径：校验、展平、围出的区域、选区描边成路径（§6.34） |
| `src/document/psd/psd_text_internal.hpp` | document | EngineData 的读写 `parse_engine_data` / `write_engine_data`（实现在 `psd_engine_data.cpp`），收发 `Descriptor`；`RunStyle` 与 run 的 JSON 互转；只给 `psd_text.cpp`（导入）、`psd_text_write.cpp`（导出）与测试（§6.91、§6.94） |
| `src/document/psd/psd_text_frames.cpp` | document | `Txt2` 的框（§6.98）：读出路径与范围、框换成路径、路径换成框，生成整个 `Txt2`，按对象拼接新式 `Txt2`（§6.111） |
| `src/document/psd/psd_filters_internal.hpp`、`psd_filters.cpp` | document | `filterFX` ↔ 智能滤镜：我们的滤镜与 Photoshop 类、`filterID`、参数键的对应表，滤镜库的效果表，`psd_kept` 的保留与写回，私有键 `dopameArgs`（§6.96） |
| `include/editor/document/psd/psd_document.hpp`、`src/document/psd/psd_document.cpp` | document | PSD ↔ `DocState`、报告；流式读入的像素行直接写进图层瓦片，条带解码失败抛 `PsdDecodeError`（§6.82） |
| `include/editor/document/kernel/transaction.hpp`、`src/document/kernel/transaction.cpp` | document | 事务头解析、策略检查、多二进制拆分 |
| `src/document/ops/registry.cpp` | document | op 注册表（名字 → `OpSpec`）、`supported_ops()`、`op_arg_keys`、`is_binary_op()` / `op_takes_binary` / `op_binary_slots`（都从 `OpSpec::binary_slots` 算）、“尚未定型”清单 `incomplete_arg_ops()`（目前为空，`every_op_declares_its_argument_keys` 只允许它变短）、`apply_operations`；`apply_one` 先用 `expect_only` 查操作对象（`op` / `target_id` / `args`）再按 `OpSpec::keys` 查 `args`，多出的键 → `INVALID_ARGUMENT` |
| `tests/document/ops/test_op_sweep.cpp` | 测试 | 对注册表里每个 op 喂对抗参数：缺参数、错类型（对象）、-1、±1e9、7 万元素的数组、空串、`true`（经服务端提交，失败时 revision 不变、错误码不能是 `INTERNAL_ERROR`），再直接调 `apply_operations` 喂 NaN / ±∞，并把错误消息里列出的每个枚举值（如 `filter.apply` 的全部 `kind`）配上这些坏值各跑一遍；约 4,150 次调用、9 s，最慢一次不得超过 10 s |
| `include/editor/document/precision.hpp`、`src/document/ops/op_precision.cpp` | document | 每个 op 的精度声明表（§1.3），`select_precision_path` 按参数选路径，`fallback_precision_path` 给只由文档状态决定的 8 位路径，`op_precision_json` 供 `capabilities.precision` |
| `src/document/ops/op_context.cpp`、`op_context_internal.hpp` | document | `OpContext`、`OpSpec`（§1.3）与适配模板 `adapt` / `adapt_op`、`no_binary` / `one_binary`、`with_keys`，共用辅助函数，图层锁与 `AlphaLock` / `with_alpha_lock`（§6.26） |
| `src/document/ops/*_ops.cpp` | document | 按功能分的 136 种 op（16 个文件：`layer`、`layer_tree`、`layer_merge`、`paint`、`geometry`、`selection`、`mask`、`text`、`shape`、`channel`、`calc`、`path`、`color`、`smart`、`deep`、`object`），每个文件一个 `add_*_ops(table)`，每个 op 的名字、实现、允许键与二进制槽数写在同一行 `OpSpec` 里（§1.3） |
| `include/editor/document/kernel/kernel.hpp`、`src/document/kernel/kernel.cpp` | document | 组合根（§1.5）；建 / 开 / 复制 / 关文档、导入接收 |
| `include/editor/document/kernel/document_table.hpp`、`src/document/kernel/document_table.cpp` | document | 打开的文档、文档与图层编号 |
| `include/editor/document/kernel/history.hpp`、`src/document/kernel/history.cpp` | document | 历史的步数与字节预算、裁剪、快照、清空 |
| `include/editor/document/kernel/persistence.hpp`、`src/document/kernel/persistence.cpp` | document | journal 记录、pack、检查点；`recovery.cpp` 里的列出、丢弃与恢复也属于它 |
| `include/editor/document/kernel/receipts.hpp`、`src/document/kernel/receipts.cpp` | document | 请求戳、回执记录与它的 JSON 形式，回执索引：每个日志 4096 条的窗口、请求日志的 4096 条、恢复改名的别名（§6.106.1） |
| `include/editor/document/kernel/readers.hpp`、`src/document/kernel/readers.cpp`、`src/document/kernel/readers_proof.cpp` | document | 读像素、缩略图、直方图、边缘、找照片、描 alpha、校样 LUT |
| `include/editor/document/kernel/exporters.hpp`、`src/document/kernel/exporters.cpp` | document | 导出 |
| `include/editor/document/kernel/read_cache.hpp`、`src/document/kernel/read_cache.cpp` | document | `ReadCache`：`layer.read` 的画布外像素（按蒙版遮罩、缩放到画布）与灰度蒙版视图的单份缓存，`Kernel` 只持有它 |
| `src/document/kernel/kernel_history.cpp`、`kernel_internal.hpp` | document | commit / undo / redo / 预览（记录由 `Persistence::step_record` 生成，两者共用） |
| `include/editor/worker/methods.hpp`、`src/worker/methods/*.cpp` | worker | 协议方法适配（§1.4）；`Reply`、`JobWork` |
| `include/editor/base/parsed.hpp` | base | `Parsed<T>`：提前解析、在第一次读取时才抛出的参数（§1.4） |
| `include/editor/worker/service.hpp`、`src/worker/service.cpp` | worker | 信封校验、`protocol_version`、`deadline_ms`、幂等缓存、方法表（每个方法带 heavy / side-effecting 标志）、`worker_ms`；`handle` 不抛异常（§6.36） |
| `src/worker/main.cpp` | worker | 参数、`ReaderThread`（读帧线程 + 有界队列，析构时 join）、请求循环、退出码 |
| `tests/<模块>/*.cpp`、`tests/support/`（`harness.hpp`、`service_env.hpp`、`worker_process.hpp`、`test_main.cpp`） | — | 单元测试 + 端到端测试；`TempDir`（析构时删除目录）与 `WorkerProcess`（管道带 `FD_CLOEXEC`，析构时关管道、杀掉未等待的子进程并 `waitpid`）由测试、e2e 与 bench 共用 |
| `bench/bench.cpp` | — | `editor-bench` 基准与 profile 循环（`--filter` 还打印每个结果的摘要，用来确认重构逐字节不变） |
| `bench/photomerge_bench.cpp` | — | `editor-bench --photomerge`：按已知相机渲染视图，跑 Photomerge，打印各阶段时间、footprint、点对误差与接缝误差（§6.99） |
