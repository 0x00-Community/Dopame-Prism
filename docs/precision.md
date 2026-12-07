# 精度能力矩阵：16 位文档里每一步的实际精度

这份文档回答一个问题：一份 RGB16 文档从打开到导出，每一步实际用多少位在存、在算、在写。能打开、保存 16 位文件，不等于每个算子都按 16 位计算。Photoshop 的 16 位文档在存储、算子、中间结果、合成与导出上都保持高精度，Prism 只在其中一部分做到了。本文按算子逐行列出存储、输入、计算、中间和输出精度，以及相对 float64 参考的数值误差和损失是否告知了用户，让“16 位”这个功能名不能掩盖工程缺口。

内容以 main `35c8d68a`（里程碑 441 之后）为准，全部来自读代码，没有新做测量。凡写“实测”的数字都注明了出处，其余误差是按代码推导的上界，标为“推导”。对应的规格条款是 [SPEC-12](../SPEC/specs/SPEC-12.md) §11（精度契约与能力声明），以及 SPEC-03、04、05、10 的 §11。媒体内核里精度怎样成为类型描述的一部分，见 [media-kernel.md](media-kernel.md) §7.6 与 ARCH-EDIT-001 的 ADR-013。

## 怎样读这份文档

| 节 | 内容 | 什么时候读 |
|---|---|---|
| §1 五个概念 | 位深、计算精度、数值误差、色彩准确性、往返保真性的定义 | 第一次读，或写验收条件时 |
| §2 五个能力维度 | L0–L4 各管什么、怎样验收、现状与缺口 | 判断某项能力能不能对外说 |
| §3 精度能力矩阵 | 每个算子、合成路径、颜色转换、导入与导出格式一行 | 改某个算子或格式之前 |
| §4 缺口清单 | 先列未声明的损失，再列已声明但损失大的 | 排期 |
| §5 声明审计 | README、文档与界面里的位深说法及修改 | 改对外文字时 |
| §6 验收方法 | float64 参考、16 位单位的容差、色带测试、独立解码、整链预算、选路 | 写测试时 |

## 1. 五个概念

这五个概念回答五个不同的问题，单位也不同，所以本文和规格条款里从不混用。一份文件可以是 16 位（位深）而每个样本只有 8 位有效（计算精度），一个算子可以算得很准（数值误差小）而显示出来偏色（色彩准确性），一次往返可以逐位不变（往返保真性）而中间编辑都在 8 位上做。

| 概念 | 英文 | 回答的问题 | 单位 | 本文记在哪里 |
|---|---|---|---|---|
| 数据位深 | Bit Depth | 一个文件或缓冲区每个样本能表示多少个值 | 位 / 样本，如 UInt8、UInt16、FP32 | 矩阵的“存储”列 |
| 计算精度 | Computational Precision | 算子实际在什么类型上做算术 | 类型，如 UInt8、Float32、Float64、GPU FP32 | 矩阵的“输入”“计算”“中间”“输出”列 |
| 数值误差 | Numerical Error | 结果与同一输入上的参考实现差多少 | LSB16（1/65535），或 LSB8（1/255） | 矩阵的“误差”列 |
| 色彩准确性 | Color Accuracy | 颜色空间转换与最终显示是否忠实 | ΔE，或显示码值差 | 矩阵的颜色与显示几行，§2 的 L3 |
| 往返保真性 | Round-trip Fidelity | 导入、编辑、导出之后保住了多少信息 | 逐位相等的样本比例，或最大差 | 矩阵的导入、导出行，§2 的 L4 |

本文的单位：LSB16 是 16 位的一个码值，即 1/65535；LSB8 是 8 位的一个码值，等于 257 LSB16。高字节 `hi` 与低字节 `lo` 组成 16 位值 `v = hi · 256 + lo`。

## 2. 五个能力维度

L0–L4 是五个相互独立的维度，不是一条阶梯。一个维度通过，不说明别的维度通过，也不以别的维度为前提：16 位 PNG 打开再导出逐位不变（L4 的一部分），与高斯模糊在 8 位上计算（L2 未通过）同时成立。所以对外只能按维度、按矩阵的行说能力，不能说“已达到某一级”。

```mermaid
flowchart LR
  IN[导入] --> ST[存储]
  ST --> OP[算子]
  OP --> ST
  ST --> CP[合成与颜色]
  CP --> OUT[导出]
  CP --> DSP[显示]
  L4a([L4]) -.- IN
  L0([L0]) -.- ST
  L1([L1]) -.- OP
  L2([L2]) -.- OP
  L3([L3]) -.- CP
  L4b([L4]) -.- OUT
```

| 维度 | 名称 | 管什么 | 规格条款 | 现状（`35c8d68a`） |
|---|---|---|---|---|
| L0 | 高位深数据存储 | 文档里每类数据用多少位存 | SPEC-03 §11.1 | 部分：图层颜色与透明度 16 位，蒙版、Alpha 通道、选区、效果栅格 8 位 |
| L1 | 编辑范围与数据完整性 | 算子没写到的样本是否逐位不变 | SPEC-03 §11.2 | 部分：M441 修好了瓦片级协调，几处只搬运像素的操作仍丢低字节 |
| L2 | 原生高位深算子 | 算子读、算、写是否都在 16 位或更高 | SPEC-05 §11.1 | 部分：9 个 op 走 16 位或浮点路径（另有高斯与方框模糊），10 个只搬运两张平面，44 个在高字节上按 8 位算并在回执里标记（M452，§3.13） |
| L3 | 高位深合成与颜色处理 | 合成、调整图层、颜色转换的整条链 | SPEC-05 §11.2、SPEC-04 §11 | 部分：CPU 合成器 16 位路径为 Float32，8 位出口读两个字节后舍入（M448），显示与颜色转换为 8 位 |
| L4 | 高位深文件导入与导出 | 实际读进、写出的位深，往返是否保真 | SPEC-10 §11、SPEC-04 §11 | 部分：PSD、PNG、PNM、Raw、TIFF 的颜色 16 位往返（TIFF 由 M448 补上），蒙版与 Alpha 通道 8 位并在报告里声明 |

下面每个维度用同一张表：含义、验收方法、容差、谁来读、现状和证据、缺口。

### 2.1 L0 高位深数据存储

| 项目 | 内容 |
|---|---|
| 含义 | 16 位文档里 Photoshop 按 16 位保存的每类数据，Prism 也按 16 位保存，或者在打开与保存时告知用户 |
| 验收方法 | 用低字节处处不等于高字节的 16 位文件打开，不编辑，经日志恢复后导出，独立解码比对每类数据 |
| 容差 | 逐位相等 |
| 读取方 | `tools/deep-check.py`（自写 PNG 解码与 psd-tools） |
| 现状 | 图层颜色与透明度：两张 RGBA8 平面合成 16 位（`document.hpp:65-66`），日志、撤销、恢复都带低字节（`recovery.cpp:550-573`）。蒙版、Alpha 通道、快速蒙版与选区只有 8 位（`mask.hpp:18`）。图层样式的效果栅格、智能对象的源、图案都是 8 位 |
| 证据 | `recovery_keeps_the_low_bytes_of_16_bit_documents`、`deep_fill_survives_recovery_and_exports_both_bytes` |
| 缺口 | 蒙版与通道 8 位，而且打开 16 位 PSD 时蒙版的舍入没有告知（§4 U10） |

### 2.2 L1 编辑范围与数据完整性

| 项目 | 内容 |
|---|---|
| 含义 | 一个操作没有写到的样本，16 位值逐位不变；只搬运像素、不改像素值的操作，搬过去的样本也逐位不变 |
| 验收方法 | 每个写像素的 op 在 512² 的 RGB16 与半透明 RGBA16 上运行，种子图每个样本的低字节都与高字节不同，比较写入掩码外的每个样本 |
| 容差 | 掩码外逐位相等，几何搬运逐位相等 |
| 读取方 | 原生测试读两张平面，`tools/deep-check.py` 读导出的 PNG 与 PSD |
| 现状 | 里程碑 441 让 `reconcile_low` 逐样本协调（`deep_ops.cpp:49-73`、`:546-586`），填充、清除、通过拷贝走 16 位路径，审查报告 §3.3 的瓦片级缺陷关闭。移动、画布大小、裁剪、旋转 90° 在低字节平面上重放（`deep_ops.cpp:346-356`） |
| 证据 | `test_deep_write_mask.cpp` 的 5 个测试，M441 的表：7 种编辑修改前改了 196,093–784,372 个区域外样本，修改后 0 |
| 缺口 | M448 修好了修整、显示全部、`pixels.move` 与页面内拷贝粘贴（§4 U4、U7 的拷贝粘贴一半），三个新测试逐位比较。剩下的是改变尺寸的重采样（U5）与 8 位算子（U1 已声明） |

### 2.3 L2 原生高位深算子

| 项目 | 内容 |
|---|---|
| 含义 | 算子从两张平面读 16 位输入，在 16 位整数、Float32 或更高精度上计算，每个改动过的样本写回 16 位 |
| 验收方法 | 同一个 UInt16 输入上，与 float64 参考实现逐样本比较；另做色带测试（§6.3） |
| 容差 | 逐点算子 ≤ 2 LSB16，邻域与重采样算子 ≤ 4 LSB16 |
| 读取方 | 原生测试，参考实现写在测试里 |
| 现状 | 走 16 位或浮点路径的 op 共 7 个：`fill.apply`、`pixels.clear`、`gradient.apply`、`adjust.apply`、`layer.merge`、`layer.stamp`、`image.mode`（灰度与深度转换）。另有 10 个 op 只搬运两张平面（§3.13）。其余写像素的 op 只读高字节、按 8 位计算，高字节变了的样本 `lo := hi`，每个都在 §3.14 声明了损失 |
| 证据 | 现有测试对 8 位结果比较（`adjust_channel_kinds_deep_follow_the_8bit_result`、`depth_property_adjustments_agree_between_8_and_16_bits`，差 ≤ 1 LSB8；色阶从 M459 起 ≤ 2 LSB8，因为 8 位色阶按 Photoshop 在三步各取整一次，16 位仍按 Float32 计算，见 native.md §6.116），色带测试只有色阶与渐变（`deep_levels_round_trip_keeps_the_ramp`、`deep_gradient_renders_low_bytes`）。M448 加了 float64 参考的测试（`test_precision_reference.cpp`）：反相 0、色阶 0.505 LSB16、合并图层 0.508 LSB16，色阶在 16 级高字节的色带上保住 3856 级中的全部 |
| 缺口 | 画笔、高斯与方框以外的滤镜、变换与重采样、颜色转换等都是 8 位（M452 修好了高斯与方框模糊、向下合并，以及渐变映射、色彩平衡、照片滤镜、替换颜色的 8 位输入，§4.6）。M448 以后这些损失都有声明（§3.14），在 16 位文档里提交时回执带 `precision` 警告，历史项与状态栏显示 8-bit 标记 |

### 2.4 L3 高位深合成与颜色处理

| 项目 | 内容 |
|---|---|
| 含义 | 图层合成、调整图层、蒙版、颜色转换的整条链在 16 位或浮点上进行，8 位出口按四舍五入量化 |
| 验收方法 | 低字节不等于高字节的输入，27 种混合模式乘不透明度与填充，加蒙版、剪贴、组与调整图层，与 float64 参考逐样本比较；颜色转换与 float64 的矩阵加曲线参考比较 |
| 容差 | 合成 ≤ 2 LSB16，颜色转换 ≤ 2 LSB16，8 位出口与 `round(v · 255 / 65535)` 相等 |
| 读取方 | 原生测试，参考用双精度 W3C 公式 |
| 现状 | CPU 合成器在 Float32 平面上累积，16 位路径按 `(hi · 256 + lo) / 65535` 读图层，输出 `lround(v · 65535)`（`composite.cpp:395-397`、`:424-436`），用于 16 位导出、合并与盖印。8 位路径在 M448 以前只读高字节，即截断而不是舍入；现在低字节存在时同样读 `(hi · 256 + lo) / 65535`，最后舍入到 8 位（`composite.cpp:395-400`），用于全部 8 位导出与原尺寸的读回；M450 起 16 位文档的调整图层在 8 位路径里也按 Float32 值计算，所以 8 位出口就是 16 位合成结果的舍入。缩略图与缩放级别大于 0 的读回仍用高字节，属于预览。页面 GPU 合成在 FP32 上混合，但页、合成目标与输出都是 `rgba8unorm`，调整图层先量化到 8 位（`composite.ts:300`）。颜色转换是 8 位进、8 位出（`color_profile.hpp:63-78`） |
| 证据 | `test_precision_reference.cpp`（M448）在低字节处处不同的噪声与边界值上与 float64 的 W3C 公式比较：六种混合模式的 16 位合成最大 0.51 LSB16；8 位出口最大 0.500 LSB8，修改前最大 1.53 LSB8（正常）与 1.75 LSB8（正片叠底），约 20 % 的样本偏离正确舍入 |
| 缺口 | 颜色转换、蒙版与效果都是 8 位，显示没有抖动（平台只有 XRGB8888 输出，PLATFORM-BASELINE），其余 21 种混合模式还没有 float64 参考 |

### 2.5 L4 高位深文件导入与导出

| 项目 | 内容 |
|---|---|
| 含义 | 每种格式实际读进、写出的位深与申请值一致，降位在发生前告知；能存 16 位的格式往返逐位不变 |
| 验收方法 | 按格式、模式、位深、操作建表，独立解码器读 IHDR、PSD 头、通道样本，与申请值和文档值比较 |
| 容差 | 无损格式逐位相等；降位必须出现在导出或打开报告里 |
| 读取方 | `tools/deep-check.py`、`tools/format-check.py`、psd-tools、Pillow |
| 现状 | 见 §3.10 与 §3.11 两张表。PSD、PSB、PNG、PNM、Raw 的颜色与透明度 16 位往返。缩放、垫底色、转 sRGB 的导出 M441 写 8 位并声明，M454 起写 16 位，M456 让 PNG、TIFF、PNM、Raw 逐样本都在 0.51 LSB16 以内。M448 让 TIFF 读写 16 位，16 位 PSD 的蒙版与 Alpha 通道、Raw 的 Alpha 通道、PDF 副本与打开时的配置文件转换都在报告里声明降位 |
| 证据 | `png_16_bit_round_trips_the_low_bytes`、`psd_16_bit_round_trips_the_low_bytes`、`psb_export_round_trips_layers_masks_and_16_bit_pixels_like_psd`、`pnm_16_bit_ppm_and_pam_keep_both_bytes`、`precision_tiff_sixteen_bit_round_trips_both_bytes`、`precision_reports_declare_eight_bit_masks_channels_and_conversions` |
| 缺口 | 蒙版与 Alpha 通道的存储仍是 8 位（已声明）；批量导出写 8 位格式时在运行前与日志里声明（M456） |

### 2.6 32 位与浮点文档

没有 32 位或浮点文档模式。Image ▸ Mode ▸ 32 Bits/Channel 是始终禁用的菜单项（`menus/image.ts:57`），Worker 拒绝 8 与 16 以外的深度（`deep_ops.cpp:314-315`），PSD 读取器拒绝 32 位文件（`psd_read.cpp:1034-1035`），TIFF 读取器只认 8 与 16 位（`tiff_read.cpp:267-268`），没有 OpenEXR 或 Radiance 编解码器。合并到 HDR Pro 是曝光融合，输出一张 8 位图像（`mergeHdr.tsx:15`），不是 32 位 HDR。浮点只出现在中间结果里：页面 GPU 的前缀缓存是 `rgba32float`，滤镜预览的中间纹理是 `rgba32float` 或 `rgba16float`，Worker 的合成、16 位填充、渐变与调整在 Float32 上算。

## 3. 精度能力矩阵

### 3.1 列与取值

精度契约（ADR-013）要求矩阵只有一个事实来源，即 op 表里的精度声明。M448 把声明写进了代码（`native/src/document/ops/op_precision.cpp`，[media-kernel.md](media-kernel.md) §10 的 PC1），§3.14 由它生成，`bun run check` 检查生成结果是否最新（PC2）。§3.3–§3.11 的手写表保留为对照基线，因为它们还带着实测误差、代码行号，以及合成、颜色转换、导入与导出这些不是 op 的路径；生成表与手写表不一致的地方列在 §3.15。

矩阵每行是一个 op（`native/src/document/ops/registry.cpp` 登记的 op 表），或一条合成路径、一种颜色转换、一种导入或导出格式。不写文档像素的 op（命名、可见性、参考线、路径、链接等）在 §3.9 只列名字。

| 列 | 含义 | 取值 |
|---|---|---|
| 存储 | RGB16 文档里这行写入的数据怎样存 | UInt16 是两张平面，UInt8 是 8 位蒙版或通道 |
| 输入 | 算子读到的像素精度 | UInt16，或 UInt8（高字节），即 `floor(v / 256)` |
| 计算 | 实际算术的类型 | UInt8、16 位整数、Float32、Float64、GPU FP32 |
| 中间 | 中间缓冲或查找表的精度 | 同上，或“无” |
| 输出 | 写回文档的精度 | UInt16，或 UInt8 × 257（高字节变了的样本写 `hi · 257`） |
| 低字节 | 低字节平面怎样处理 | 重算、保留、`lo := hi`（逐样本）、整层 `lo := hi`、搬运 |
| 误差 | 相对同一 UInt16 输入上 float64 参考的误差 | 实测值附测试名，代码推出的上界标“推导”，没有测的标“未测” |
| 声明 | 损失是否在发生前或导出时告知用户 | 无损失、已声明（报告或界面）、未声明 |
| 证据 | 代码位置 | 文件名与行号，路径见 §3.2 |

“存储”到“低字节”六列是精度声明，说的是代码打算怎样算；“误差”一列是验证，说的是结果实际差多少。两者分开记，因为声明为 Float32 并不证明误差在界内：M452 以前曲线声明 Float32，中间却经过 8 位的表（§3.4）；混合模式声明 Float32，测试却只覆盖了 8 位可表示的输入（§3.8）。“声明”一列另指损失是否告知了用户或写进导出报告。

8 位算子在 16 位文档里的误差上界可以直接推出。输入取高字节，相对真实值差 `(lo − hi) / 65535`，最多 ±255 LSB16；输出量化到 8 位再乘 257，最多 ±128.5 LSB16。所以增益为 g 的算子误差不超过 255 · g + 128.5 LSB16，单位增益约 ±1.5 LSB8；色阶把输入拉伸 16 倍时，误差被放大成可见的色带。写入范围内高字节没有变的样本保留原来的 16 位值，与参考差不超过同一上界。下表把这个上界写作“推导 ±(255g + 129)”。

### 3.2 文件位置

| 文件 | 目录 |
|---|---|
| `registry.cpp`、`deep_ops.cpp`、`paint_ops.cpp`、`layer_ops.cpp`、`layer_merge_ops.cpp`、`geometry_ops.cpp`、`color_ops.cpp`、`calc_ops.cpp`、`selection_ops.cpp`、`text_ops.cpp`、`shape_ops.cpp`、`smart_ops.cpp`、`mask_ops.cpp`、`path_ops.cpp`、`channel_ops.cpp`、`object_ops.cpp` | `native/src/document/ops/` |
| `raster_ops.cpp`、`composite.cpp` | `native/src/operators/composite/` |
| `adjust.cpp` | `native/src/operators/adjust/` |
| `gradient.cpp` | `native/src/operators/paint/` |
| `resample_rows.cpp` | `native/src/operators/geometry/` |
| `color_profile.cpp` | `native/src/color/` |
| `exporters.cpp`、`kernel.cpp`、`recovery.cpp` | `native/src/document/kernel/` |
| `psd_read.cpp`、`psd_write.cpp` | `native/src/assets/psd/` |
| `psd_document.cpp`、`psd_layers.cpp` | `native/src/document/psd/` |
| `tiff_read.cpp`、`image_codec.cpp`、`pnm_codec.cpp` | `native/src/assets/codecs/` |
| `layer_tree.cpp` | `native/src/document/` |
| `document.hpp` | `native/include/editor/document/` |
| `mask.hpp` | `native/include/editor/model/` |
| `color_profile.hpp` | `native/include/editor/color/` |
| `composite.ts`（WGSL） | `apps/editor-ui/src/render/gpu/shaders/` |
| `clipboard.ts` | `apps/editor-ui/src/actions/layers/` |
| `menus/image.ts` | `apps/editor-ui/src/ui/app/` |
| `mergeHdr.tsx` | `apps/editor-ui/src/ui/dialogs/automate/` |

### 3.3 绘画

画笔类 op 的笔尖、纹理与图案都是 8 位覆盖率或 8 位 RGBA（页面载荷），颜色参数是 8 位 RGB。

| op | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|---|---|
| `stroke.apply`（画笔、铅笔、橡皮、仿制、修复、历史记录画笔、减淡、加深、海绵、涂抹） | UInt16 | UInt8（高字节） | Float32 | UInt8 瓦片 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:294` |
| `stroke.pattern` | UInt16 | UInt8（高字节） | Float32 | UInt8 瓦片 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:483` |
| `stroke.remove`（移除工具） | UInt16 | UInt8（高字节） | Float32 | UInt8 瓦片 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:566` |
| `patch.apply` | UInt16 | UInt8（高字节） | Float32 | UInt8 瓦片 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:646` |
| `red_eye.apply` | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:787` |
| `stroke.selection`（编辑 ▸ 描边） | UInt16 | UInt8（高字节） | Float32 | UInt8 瓦片 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:1058` |
| `pixels.background_erase` | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:932` |
| `pixels.magic_erase` | UInt16 | UInt8（高字节） | UInt8 容差比较 | UInt8 选区 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:966` |
| `pixels.move` | UInt16 | UInt16 | Float32（软边混合），硬选区为搬运 | 无 | UInt16 | 搬运与重算 | 实测最大 0.504 LSB16，硬选区逐位相等（`deep_pixels_move_carries_both_bytes`，M448） | 无损失 | `paint_ops.cpp:1102`、`move_pixels.cpp` |
| `filter.liquify`（液化、操控变形） | UInt16 | UInt8（高字节），Float32 网格 | Float32 重采样 | UInt8 瓦片 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:878` |

### 3.4 填充、清除与调整

| op | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|---|---|
| `fill.apply` | UInt16 | UInt16，颜色 UInt8 | Float32 | 无 | UInt16 | 重算 | 0 LSB16（M441，羽化填充按公式逐样本） | 无损失 | `paint_ops.cpp:833`、`raster_ops.cpp:300` |
| `fill.apply`，锁定透明像素（M452） | UInt16 | UInt16，颜色 UInt8 | Float32 | 无 | UInt16 | 重算 | 实测 0.502 LSB16（颜色 Alpha 128，`precision_locked_fill_matches_float64_and_keeps_alpha`），16 位 Alpha 逐位不变 | 无损失 | `paint_ops.cpp` 的 `op_fill_apply`，`op_context.cpp` 的 `AlphaLock::open_deep`、`finish_deep` |
| `pixels.clear` | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 0 LSB16（M441） | 无损失 | `paint_ops.cpp:1095`、`raster_ops.cpp:364` |
| `gradient.apply` | UInt16 | UInt16，色标 UInt8 | Float32 | Float32 平面 | UInt16 | 重算 | 未测（色带测试 ≥ 200 级，`deep_gradient_renders_low_bytes`） | 无损失 | `paint_ops.cpp:1049`、`gradient.cpp:173-176`、`:245` |
| `gradient.apply`，锁定透明像素（M452） | UInt16 | UInt16，色标 UInt8 | Float32 | Float32 平面 | UInt16 | 重算 | 颜色与不锁定、Alpha 为 1 的同一渐变逐位相同，16 位 Alpha 逐位不变（`precision_locked_gradient_and_blur_equal_the_unlocked_colours_with_the_old_alpha`） | 无损失 | `paint_ops.cpp` 的 `op_gradient_apply` |
| `fill.flood`（油漆桶） | UInt16 | UInt8（高字节） | UInt8 容差，Float32 混合 | UInt8 选区 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:843` |
| `fill.pattern` | UInt16 | UInt8 图案 | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±129 | 未声明 | `paint_ops.cpp:904` |
| `fill.content_aware` | UInt16 | UInt8（高字节） | Float32 | UInt8 瓦片 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:489` |
| `path.fill` | UInt16 | UInt8 颜色 | Float32 覆盖率 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `path_ops.cpp:171` |
| `adjust.apply`（见下表） | UInt16 | UInt16 | Float32 | 按种类 | UInt16 | 重算 | 反相、色阶、渐变映射、色彩平衡、照片滤镜、替换颜色、带控制点的曲线实测 ≤ 0.528 LSB16，其余种类与 8 位结果差 ≤ 1 LSB8 | 按种类 | `paint_ops.cpp:1167`、`adjust.cpp:971` |
| `adjust.auto`（自动色调、对比度、颜色） | UInt16 | UInt8（高字节） | UInt8 查找表 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:1143` |
| `adjust.match_color` | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:686` |
| `image.apply`（应用图像） | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `calc_ops.cpp:190` |
| `image.calculations`（计算） | UInt8 通道或选区 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 推导 ±(255g + 129) | 未声明 | `calc_ops.cpp:236` |
| `history.fade`（渐隐，M452） | UInt16 | UInt16（前后两个历史状态） | Float32；正常模式按预乘插值，其余模式走 `composite_region_deep` | 无 | UInt16 | 重算 | 实测 0.509 LSB16（`precision_fade_matches_float64`，正常 0.4、正片叠底 0.7） | 无损失 | `raster_ops.cpp` 的 `fade_raster_deep` |
| `layer.matting`（修边） | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `paint_ops.cpp:711` |

`adjust.apply` 在 16 位图层上逐像素读 `(hi · 256 + lo) / 65535`，按种类求目标值，按选区覆盖率混合后 `lround(v · 65535)` 写回（`adjust.cpp:1005-1020`）。调整图层在 16 位合成里走同一个函数（`AdjustMap::apply_deep`，`adjust.cpp:941`），所以下表同时是调整图层在 16 位导出里的精度。屏幕上的调整图层另见 §3.8。

| 种类 | 输入 | 计算 | 中间 | 8 位残留 | 证据 |
|---|---|---|---|---|---|
| 反相、色阶、亮度对比度、曝光 | Float32 | Float32 公式 | 无 | 无 | `adjust.cpp:605-625` |
| 曲线，带控制点（M452） | Float32 | Float32 线性插值 | Float32 的 4096 项表，由控制点的三次样条直接求值 | 无（控制点本身是 0–255 的整数，与 Photoshop 相同） | `adjust.cpp` 的 `curve_table`、`curves_deep`；`curve.cpp` 的 `curve_values` |
| 曲线，只有查找表 | Float32 | Float32 线性插值 | UInt8 的 256 项表 | 表本身是用户给的 8 位形状，插值后平滑；控制点与表不符时也走这条 | `adjust.cpp` 的 `curves_deep` |
| 阈值 | 15 位整数（`round(c · 32768)`） | 整数亮度 `300 R + 590 G + 110 B` 与 `1000 · floor(level · 32768 / 255)` 比较（Photoshop 的 16 位规则，native.md §6.110） | 无 | 输入按 Photoshop 的规则取 15 位值，输出只有黑白两级 | `adjust.cpp` 的 `target_of_deep`；`precision_sixteen_bit_threshold_matches_photoshop_on_fifteen_bit_values`，`adjustments/threshold_16bits_rgb.psd`、`threshold_16bits_grayscale.psd` |
| 色调分离 | UInt16（`lround(c · 65535)`） | 整数 `min(v · L div 65536, L − 1) / (L − 1)`（Photoshop 的 16 位规则，native.md §6.110） | 无 | 无 | `adjust.cpp` 的 `posterize_deep`；`precision_sixteen_bit_posterize_matches_photoshop_on_sixteen_bit_values`，`adjustments/posterize_16bits_rgb.psd`、`posterize_16bits_grayscale.psd` |
| 去色、色相饱和度、自然饱和度、黑白、可选颜色、通道混合器 | Float32 | Float32 公式 | 无 | 无 | `adjust.cpp:637-644`、`:465-530` |
| 照片滤镜 | Float32 | Float32 | 无 | 无（M452 以前保留明度时亮度取 8 位输入） | `adjust.cpp` 的 `pixel_target_deep` |
| 色彩平衡 | Float32 | Float32 | 无 | 无（M452 以前偏移量按 8 位亮度查表，保留明度时亮度取 8 位输入） | `adjust.cpp` 的 `balance_shift_at`、`pixel_target_deep` |
| 替换颜色 | Float32 | Float32 | 无 | 无（M452 以前选色距离按 8 位输入算，选区边缘有 8 位台阶） | `adjust.cpp` 的 `pixel_target_deep` |
| 渐变映射 | Float32 亮度 | 色标直接求值（经典色标）或首尾线性插值 | 无 | 无（M452 以前亮度由 8 位输入算，16 位渐变上只有 256 级输出；现在 4096 级输入得到 4096 级输出） | `adjust.cpp` 的 `pixel_target_deep`，`gradient.cpp` 的 `gradient_classic_color` |

### 3.5 滤镜

`filter.apply` 是一个 op，承载约 100 种滤镜（protocol.md 滤镜表）。M452 起高斯模糊与方框模糊在 16 位图层上走 `apply_filter_deep`：两张平面读成 Float32 预乘值，水平与垂直的方框（或小半径时的直接高斯核）用 Float64 累加、Float32 存中间行，按 128 行的条带处理，结果 `round(v · 65535)` 写回两张平面（`filter_deep.cpp`）。其余种类仍在 `apply_filter(layer.raster, …)` 上运行，只读写高字节平面。智能滤镜重算时走 8 位的函数。

| op | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|---|---|
| `filter.apply` 高斯模糊、方框模糊（M452） | UInt16 | UInt16 | Float32，累加 Float64 | Float32 条带 | UInt16 | 重算 | 实测 0.512 LSB16（`precision_gaussian_and_box_blur_match_float64`，不透明与半透明、直接核与三次方框） | 无损失 | `paint_ops.cpp` 的 `op_filter_apply`、`filter_deep.cpp` |
| `filter.apply`（其余种类，含表面、镜头、动感、径向模糊，锐化，杂色，风格化） | UInt16 | UInt8（高字节） | Float32 或整数，按种类 | UInt8 瓦片，部分种类 Float32 行缓冲 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129)，M441 实测矩形里添加杂色：区域外 0 | 已声明（回执） | `paint_ops.cpp:1229`、`:1256` |
| `layer.smart.filter.set`、`layer.smart.filter.delete` | UInt16 | UInt8（智能对象源） | 同 `filter.apply` | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `smart_ops.cpp:130`、`:225` |

### 3.6 变换、重采样与画布

| op | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|---|---|
| `layer.translate` | UInt16 | UInt16 | 整数搬运，两张平面各一次 | 无 | UInt16 | 搬运 | 0（逐位） | 无损失 | `layer_ops.cpp:173`、`deep_ops.cpp:348` |
| `canvas.resize` | UInt16 | UInt16 | 整数搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `geometry_ops.cpp:225`、`deep_ops.cpp:348` |
| `canvas.crop` | UInt16 | UInt16 | 整数搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `geometry_ops.cpp:309`、`deep_ops.cpp:348` |
| `image.rotate`（90°、180°、翻转） | UInt16 | UInt16 | 整数搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `geometry_ops.cpp:496`、`deep_ops.cpp:351-354` |
| `canvas.trim`（修整） | UInt16 | UInt16 | 整数搬运，框由 8 位合成图测得 | 无 | UInt16 | 搬运 | 0（`deep_trim_and_reveal_all_keep_both_bytes`，M448） | 无损失 | `geometry_ops.cpp`、`deep_ops.cpp` 的 `run_low_twin` |
| `canvas.reveal_all`（显示全部） | UInt16 | UInt16 | 整数搬运 | 无 | UInt16 | 搬运 | 0（同上） | 无损失 | `geometry_ops.cpp`、`deep_ops.cpp` 的 `run_low_twin` |
| `image.rotate`（任意角度） | UInt16 | UInt8（高字节） | Float32 重采样 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129)，全部样本 | 未声明 | `geometry_ops.cpp:410` |
| `image.resize`（图像大小） | UInt16 | UInt8（高字节） | Float32 重采样 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129)，全部样本 | 未声明 | `geometry_ops.cpp:368` |
| `canvas.perspective_crop` | UInt16 | UInt8（高字节） | Float32 重采样 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `geometry_ops.cpp:665` |
| `layer.transform`（自由变换） | UInt16 | UInt8（高字节） | Float32 重采样 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `geometry_ops.cpp:922` |
| `layer.warp` | UInt16 | UInt8（高字节） | Float32 重采样 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `geometry_ops.cpp:829` |
| `layer.perspective_warp` | UInt16 | UInt8（高字节） | Float32 重采样 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `geometry_ops.cpp:892` |
| `layer.content_aware_scale` | UInt16 | UInt8（高字节） | 整数接缝与 Float32 重采样 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `geometry_ops.cpp:729` |
| `image.place`（置入） | UInt16 | 文件解码为 UInt8 | 无 | 无 | UInt8 × 257 | 新图层 `lo := hi` | 16 位源推导 ±255 | 未声明 | `geometry_ops.cpp:953`、protocol.md `image.place` 格式一行 |

“整层 `lo := hi`”的原因是这些 op 改变了图层栅格的尺寸，而 `reconcile_low` 遇到尺寸不符的低字节平面就用高字节平面整张替换。修整与显示全部在 M448 之前也落在这一类；现在它们先在文档上测出一次框，再像裁剪与画布大小一样在低字节平面上重放（`run_low_twin`），所以只搬运像素的几何操作都逐位保留低字节。

### 3.7 图层与文档

| op | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|---|---|
| `layer.duplicate` | UInt16 | UInt16 | 复制瓦片指针 | 无 | UInt16 | 搬运 | 0 | 无损失 | `layer_ops.cpp:103-122` |
| `layer.via_copy`（通过拷贝、通过剪切） | UInt16 | UInt16 | 按选区复制，剪切处 Float32 | 无 | UInt16 | 搬运与重算 | 0（`deep_layer_via_copy_and_cut_keep_both_bytes`） | 无损失 | `layer_ops.cpp:146-162`、`raster_ops.cpp:423` |
| `layer.merge`（合并图层） | UInt16 | UInt16 图层，UInt8 蒙版与效果 | Float32 | Float32 平面 | UInt16 | 重算 | 未测（色带：16 位 ≥ 180 级，`deep_merge_keeps_low_bytes`） | 无损失 | `layer_merge_ops.cpp:26-73`、`:294-295` |
| `layer.stamp`（盖印） | UInt16 | UInt16 图层，UInt8 蒙版与效果 | Float32 | Float32 平面 | UInt16 | 重算 | 未测 | 无损失 | `layer_merge_ops.cpp:359-361` |
| `layer.merge_down`（向下合并，M452） | UInt16 | UInt16 图层，UInt8 蒙版与效果 | Float32 | Float32 平面 | UInt16 | 重算 | 实测 0.509 LSB16（`precision_merge_down_matches_float64`：下层带样式、下层半透明，滤色、正常、正片叠底） | 无损失 | `layer_merge_ops.cpp` 的 `merge_down_deep`：两个图层组成子文档，在上层覆盖的区域（下层带样式时加下层与效果的范围）走 `composite_region_deep`，与 `flatten` 同一条 16 位合成 |
| `layer.rasterize`（文字、形状、填充图层、智能对象） | UInt16 | 矢量或 UInt8 源 | Float32 覆盖率 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129 | 未声明 | `text_ops.cpp:142` |
| `text.create`、`text.update` | UInt16 | 矢量，变形文字为 UInt8 栅格 | Float32 覆盖率 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129 | 未声明 | `text_ops.cpp:74`、`:120` |
| `shape.create`、`shape.update` | UInt16 | 矢量 | Float32 覆盖率 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129 | 未声明 | `shape_ops.cpp:17`、`:36` |
| `fill_layer.create`、`fill_layer.update`（纯色、渐变、图案） | UInt16 | UInt8 参数 | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129，渐变填充层有 8 位色带 | 未声明 | `shape_ops.cpp:72`、`:95` |
| PSD 打开的填充层（M447） | 文件里存的像素 | UInt8 存储像素（16 位文件另有低字节平面） | 无 | 无 | UInt8 | 存储区内读入，存储区外为 0 | 存储区内 0；存储区外按参数渲染，误差同上一行；有矢量蒙版的形状见下一行 | 已声明：打开报告写 “fill layers, showing the pixels stored in the file until they are edited” | `psd_document.cpp` 的 `import_fill`，`layers/gradient-fill.psd` 与 `adjustments/adjustment_clipping.psd` 合成最大差 0 |
| PSD 打开的形状图层（M450，8 位文件，图层标志 0x10、矢量蒙版启用、密度 1、羽化 0） | 文件里存的像素（填充 × Photoshop 的边缘覆盖率） | UInt8 存储像素 | 无 | 无 | UInt8 | 原样读入，矢量蒙版不再乘一次 | 0（存储像素原样显示）；改路径、填充、密度、羽化、反相、启用或像素后按路径重画，边缘按矢量蒙版的覆盖率 | 已声明：打开报告写 “shape layers with the edges stored in the file until their path or fill is edited” | `psd_document.cpp` 的 `shape_in_pixels`、`shape_ops.cpp` 的 `settle_shapes_in_pixels`；`psd_shape_layer_shows_its_stored_edges_until_the_path_or_fill_changes` |
| `layer.smart.convert`、`layer.smart.replace` | UInt16 | UInt8 源 | 无 | UInt8 | UInt8 × 257 | 重渲染后整层 `lo := hi` | 推导 ±255 | 未声明 | `smart_ops.cpp:59`、`:114` |
| `layer.effects.create_layers` | UInt16 | UInt8 效果 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±129 | 未声明 | `layer_ops.cpp:523` |
| `layers.auto_align`、`layers.auto_blend`、`layers.photomerge` | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) | 未声明 | `layer_ops.cpp:343`、`:471`、`:453` |
| `layers.stack`（载入堆栈、合并到 HDR Pro） | UInt16 | 文件解码为 UInt8 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 16 位源推导 ±255 | 未声明，HDR 对话框写明 8 位 | `layer_ops.cpp:566`、`mergeHdr.tsx:15` |
| `pixels.paste`，页面内拷贝粘贴（`depth: 16`） | UInt16 | 两平面载荷，`layer.read` 或 `composite.read` 以 `depth: 16` 读回 | 无 | UInt16 载荷 | UInt16 | 搬运 | 0（`deep_reads_and_paste_carry_both_planes`，M448） | 无损失 | `text_ops.cpp` 的 `paste_planes`、`clipboard.ts`、`model/clipPixels.ts` |
| `pixels.paste`，打开智能对象 | UInt16 | 智能对象源 UInt8 | 无 | UInt8 载荷 | UInt8 × 257 | 新图层 `lo := hi` | 源本来是 8 位，相对源 0 | 智能对象源是 8 位（U14） | `actions/document/documents.ts` |
| `mask.apply`（应用蒙版） | UInt16 | UInt8 蒙版，UInt8（高字节）alpha | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±129 | 未声明 | `mask_ops.cpp:57` |
| `history.snapshot.restore` | UInt16 | UInt16 快照 | 替换整个状态 | 无 | UInt16 | 搬运 | 未测 | 无损失 | `layer_ops.cpp:724-745` |
| `image.mode`，8 → 16 位 | UInt16 | UInt8 | 共享指针，`lo = hi` | 无 | UInt16（`hi · 257`） | 搬运 | 0 | 无损失 | `deep_ops.cpp:320-324` |
| `image.mode`，16 → 8 位 | UInt8 | UInt16 | 整数 `(v + 128) / 257` | 无 | UInt8 | 丢弃 | ±0.5 LSB8（四舍五入） | 用户选择的降位 | `deep_ops.cpp:94-101`、`:325-337` |
| `image.mode`，RGB → 灰度 | UInt16 | UInt16 | Float32 通道混合 | 无 | UInt16 | 重算 | 未测 | 无损失 | `deep_ops.cpp:125-148` |
| `image.mode`，索引、双色调、位图 | 不适用 | 不适用 | 拒绝，须先转 8 位 | 无 | 不适用 | 不适用 | 不适用 | 已声明（错误消息） | `deep_ops.cpp:279`、`:309-312` |
| `selection.refine` 输出到新图层 | 不适用 | 不适用 | 拒绝 | 无 | 不适用 | 不适用 | 不适用 | 已声明（错误消息） | `selection_ops.cpp:453-455` |
| 只写一个通道时的收尾（`keep_components`）、灰度文档的收尾（`keep_gray`） | UInt16 | UInt16 | 还原或 Float32 | 无 | UInt16 | 还原 | 0（M441 只填红通道） | 无损失 | `deep_ops.cpp:411`、`:471` |

### 3.8 合成与显示

| 路径 | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|---|---|
| CPU 合成器，16 位路径（16 位导出、合并、盖印、PSD 合成图） | 不适用 | UInt16 图层，UInt8 蒙版、效果与 Blend If | Float32 | Float32 平面 | UInt16（`lround`） | 读入 | ≤ 1 LSB16，只测了 8 位可表示的输入（`every_blend_mode_matches_the_w3c_reference_at_8_and_16_bits`） | 无损失 | `composite.cpp:395-397`、`:424-436`、`:526` |
| CPU 合成器，8 位路径（原尺寸读回、全部 8 位导出、Info 面板取色） | 不适用 | UInt16 两平面（M448 以前只读高字节） | Float32；16 位文档的调整图层按 Float32 值计算（M450，此前先量化到 8 位再查表） | Float32 平面 | UInt8（舍入） | 读入 | 实测最大 0.500 LSB8，修改前 1.53–1.75 LSB8；偏差的均值接近 0，原文“平均偏暗半个色阶”的推导不成立。带调整图层时与 16 位合成器的舍入结果相比最大 0.498 LSB8，M450 以前平方根曲线 7.97、色阶 3.67 | 无损失（8 位出口本身是用户选的格式） | `composite.cpp` 的 `adjust_span`（`ActiveLayers::wide`）、`precision_eight_bit_exit_rounds_sixteen_bit_layers`、`precision_eight_bit_exit_rounds_the_sixteen_bit_adjustment_result` |
| CPU 合成器，缩放级别大于 0（缩略图、缩小的读回） | 不适用 | UInt8（高字节） | Float32 | Float32 平面 | UInt8 | 不读 | 推导 −1..+0.5 LSB8 | 预览，不写文档 | `readers.cpp` 的 `level > 0` 分支 |
| 16 位合成里的调整图层 | 不适用 | Float32 | Float32 | 按种类，见 §3.4 | UInt16 | 不适用 | 同 §3.4 | 同 §3.4 | `composite.cpp:243-259` |
| 16 位合成器里 alpha 低于 256/65535 的样本（M459） | 不适用 | UInt16 两平面 | Float32 | Float32 平面 | UInt16 | 读入 | 图层的有效范围取高字节与低字节两张瓦片的并集，高字节瓦片为空时按低字节读 16 位值；PSD 读写、合并、盖印与破坏性调整也按两平面的并集逐字节复制；300 × 2、alpha 1–255 的图层导出 PNG、PSD 往返与盖印都逐样本相同（修改前 600 个样本里 599 个 alpha 变成 0，颜色差 200 LSB16），alpha 0xFF00 / 0x0080、颜色两字节都非零的图层 PSD 往返 2048 个样本全部相同（评审修正前 1532 个不同） | 合成、导出 PNG / PSD、盖印、合并与调整无损失；裁切（trim）仍按 8 位 alpha 求范围，选区的 `from_alpha` 读高字节（已声明，见 native.md §6.118） | `composite.cpp` 的 `composite_span_out`、`composite_row`，`overflow.cpp` 的 `gather_content_deep` / `scatter_content_deep`；`precision_sixteen_bit_alpha_below_256_survives_export_save_and_stamp`、`precision_sixteen_bit_byte_planes_survive_alpha_with_a_zero_byte` |
| 挖空（M459） | 不适用 | 与所在路径相同 | Float32 | Float32 平面：挖空目标 K 存在标记槽里，挖空的图层或组隔离画出 E | 与所在路径相同 | 与所在路径相同 | `lerp(背景, K ⊕ 不透明的 E（按填充）, E.a · 不透明度 · 蒙版)`，预乘颜色上插值；语料 9 个挖空文件最大差 0–2 | 公式本身无损失；有声明的近似：一个文档里不同的挖空目标超过 4 个时多出的挖到透明，带叠加类效果的挖空图层的部分蒙版在内部逐次乘（不是只乘一次 `s`），合并图层与向下合并按“无”烘焙（native.md §6.117） | `composite.cpp` 的 `end_knockout`，页面 `composite.ts` 的 `isolated == 5u`；`knockout_targets_follow_the_parent_and_the_nearest_isolated_group` |
| 以调整图层为基底的剪贴组（M447） | 不适用 | 与所在路径相同 | Float32 | Float32 平面（组从背景的拷贝开始） | 与所在路径相同 | 与所在路径相同 | 背景透明度不变，结果按基底的不透明度、蒙版与模式混回背景；`adjustments/adjustment_clipping.psd` 最大差 0 | 无损失 | `composite.cpp` 的 `end_group`（`keep_alpha`），`adjustment_layer_as_clipping_base` |
| 以穿透组为基底的剪贴组（M450） | 不适用 | 与所在路径相同 | Float32 | Float32 平面：组内容在背景的拷贝上跑一遍（结果 R），再隔离地跑一遍（组透明度 a_g） | 与所在路径相同 | 与所在路径相同 | 组自身颜色 `C = clamp((R·a_R − (1 − a_g)·B·a_B) / a_g)`，a_g 很小时 C 的误差放大，但它在结果里乘 a_g，绝对误差不变；`passthrough_clipping_mask_blendmode.psd` 最大差 0，`clipping-mask4.psd` 1 | 无损失 | `composite.cpp` 的 `uncomposite_group`，页面 `composite.ts` 的 `isolated == 4u`；`pass_through_group_as_clipping_base_keeps_its_blending` |
| 矢量路径的边缘覆盖率（M450：矢量蒙版、抗锯齿的 `path.fill` 与 `selection.from_path`） | 不适用 | Float64 路径 | Float64 有向面积累加 | Float64 前缀和，曲线按 0.025 px 容差展平 | UInt8 覆盖率（舍入） | 不适用 | 与 Float64 精确几何比：多边形 0，圆边最大 6、平均 −2.3 LSB8（展平的内切）；修改前 4 × 4 超采样为 41 与 −8.2 | 无损失 | `selection_area.cpp` 的 `rasterize_area`，`path.cpp` 的 `kFlatness`；`vector_mask_edges_are_the_exact_area_of_the_path` |
| 图层样式的效果栅格 | UInt8 | UInt8（高字节） | Float32 | UInt8 | UInt8 | 无 | 推导 ±129 | 未声明 | native.md §6.64 “代价”一段 |
| 页面 GPU 合成（屏幕显示） | `rgba8unorm` 页 | UInt8（高字节） | GPU FP32 | `rgba8unorm` 合成目标，`rgba32float` 前缀缓存 | `rgba8unorm` | 不上传 | 推导 −1..+0.5 LSB8，与 CPU 8 位路径的差 ≤ 1 LSB8（golden）。16 位文档里 GPU 读高字节、调整图层前量化到 8 位，Worker 读两平面、按 Float32 计算，`deep-16bit` 对拍实测差 ≤ 1；调整前的值落在陡曲线的暗部时差可以更大 | 未声明，显示另见 L3 | gpu.md §1，`composite.ts:51`、`:436` |
| 页面 GPU 合成里的调整图层 | 不适用 | 先量化到 UInt8 | GPU FP32 | 无 | `rgba8unorm` | 不适用 | 屏幕预览，不写文档 | 不适用 | `composite.ts:300` |
| 页面 GPU 笔迹、调整与滤镜预览 | `rgba8unorm` | UInt8 | GPU FP32 | 笔迹 FP32 覆盖率，滤镜 `rgba32float` 或 `rgba16float` | `rgba8unorm` | 不适用 | 预览，Worker 结果到达后替换 | 不适用 | gpu.md §6，`render/gpu/filter.ts` |
| 页面 CPU 显示（没有 GPU 时） | `ImageData` | UInt8 | 无 | 无 | UInt8 | 不适用 | 同 CPU 8 位路径 | 未声明 | `render/cpu/chunkPlane.ts` |
| 显示输出 | 交换链首选格式 | UInt8 | 无 | 无 | 平台合成器 XRGB8888 | 不适用 | 无抖动 | PLATFORM-BASELINE 记载 | `render/gpu/device.ts`，SPEC-04 §9 |

表里的路径分两类，精度契约只约束第二类。预览路径允许低精度：屏幕显示的 GPU 合成与 CPU 显示、画笔与涂抹的即时反馈、变换与渐变的拖动预览、调整与滤镜对话框的 GPU 预览，它们只影响屏幕，Worker 的结果到达后替换。提交与导出路径必须满足矩阵登记的精度：Worker 执行的每个 op、16 位合成器、颜色转换、全部导出与另存。页面把像素交给 Worker 写进文档的路径（`pixels.paste`、变形文字的栅格、图案）属于提交路径，所以它们的 8 位载荷记作损失（§3.7）。

### 3.9 颜色转换

| 路径 | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|---|---|
| `image.convert_profile`（转换为配置文件） | UInt16 | UInt8（高字节），256 项线性化表 | Float32 矩阵 | Float32 | UInt8（阈值表编码）× 257 | 逐样本 `lo := hi`，几乎全部样本 | 推导 ±(255g + 129) | 未声明 | `color_ops.cpp:48-98`、`color_profile.hpp:63-78` |
| `image.assign_profile` | 不写像素 | 不适用 | 不适用 | 不适用 | 不适用 | 不适用 | 不适用 | 不适用 | `color_ops.cpp:46` |
| 导出时转为 sRGB，8 位文档 | 不适用 | 8 位合成 | Float32 矩阵 | Float32 | UInt8 | 不适用 | 推导 −1..+1 LSB8 | 已声明（“converted to sRGB”） | `exporters.cpp:189-206` |
| 导出时转为 sRGB，16 位文档（M454、M456） | 不适用 | UInt16 合成，或缩放、垫底之后的 Float32 | Float64：65,536 项线性化表，Float32 输入时插值；插值在格中点偏离曲线超过相对 1e-7 的格（线性段的接点、表的节点、幂次小于 1 的起点、跳变）直接按曲线算；Float64 矩阵 | Float64 | UInt16，65,535 个 Float64 阈值二分查找，即在编码域四舍五入；输出灰度（PGM，灰度文档的 Raw）时先得到不取整的编码值（阈值之间插值，同样标出的格二分求逆），算完灰度再取整 | 不适用 | 实测 ≤ 0.508 LSB16（§3.16 逐项读回）；65,536 个 P3 像素 ≤ 0.500（Float32 矩阵时一个像素 0.516）；线性段附近的小数输入 ≤ 0.500（以前 1.114）；γ 0.5、表节点、type 1 偏移、type 3 末端跳变 ≤ 0.500（以前最大 29656） | 无损失。只有与 sRGB 逐项相同的配置文件跳过转换（`exact_color`），相差在显示容差 5e-4 以内的也转换（以前当作 sRGB 改名） | `color_profile.cpp:543-562`、`:719-800`、`exporters.cpp:162-290` |
| CMYK 软校样 | 不适用 | 8 位合成 | Little CMS 16 位进出采样格点，查 33³ 表 | UInt16 格点 | 8 位显示码值 | 不适用 | 实测 33³ 最大 9、平均 0.109 显示码值（`test_proof.cpp`） | 色彩准确性，单独记录 | native.md §6.84 |

### 3.10 导入

| 格式 | 文件位深 | 读进的颜色 | 读进的透明度 | 读进的蒙版与通道 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|
| PSD、PSB 16 位 | UInt16 | UInt16 两平面 | UInt16 两平面 | UInt8，`round(v · 255 / 65535)` | 颜色 0，蒙版 ±0.5 LSB8 | 已声明：报告写“16 bits per channel”保留，蒙版与通道写“16-bit layer masks and alpha channels rounded to 8 bits per channel”（M448） | `psd_read.cpp:192-200`、`:497-498`、`psd_document.cpp:1235` |
| PSD 32 位 | FP32 | 拒绝 | 拒绝 | 拒绝 | 不适用 | 已声明（错误消息） | `psd_read.cpp:1034-1035` |
| PNG 16 位 | UInt16 | UInt16 两平面 | UInt16 两平面 | 不适用 | 0 | 已声明（打开为 RGB/16） | `image_codec.cpp:308`、`kernel.cpp:60-80` |
| TIFF 16 位（RGB、RGBA、灰度，两种字节序） | UInt16 | UInt16 两平面 | UInt16 两平面，关联 Alpha 在 16 位上反预乘 | 不适用 | 0（`precision_tiff_sixteen_bit_round_trips_both_bytes`） | 已声明（打开为 16 位，M448） | `tiff_read.cpp:299`、`:395`、`image_codec.cpp` |
| TIFF 16 位调色板 | UInt16 索引 | UInt8 | UInt8 | 不适用 | 色表本身按 8 位读 | 打开为 8 位文档 | `tiff_read.cpp:299` |
| 带非 sRGB 配置文件的 16 位文件，打开时转为 sRGB | UInt16 | UInt8 × 257，转换在 8 位上算 | UInt16 | 不适用 | 推导 ±(255g + 129) LSB16 | 已声明（“colors converted to sRGB at 8 bits per channel”，M448；以前低字节保持转换前的值） | `kernel.cpp:219` |
| PNM / PAM，`maxval` > 255 | UInt16 | UInt16 两平面 | UInt16 两平面 | 不适用 | 0（`maxval` = 65535 时） | 已声明（打开为 16 位） | `pnm_codec.cpp:374`、protocol.md Portable Bit Map 一段 |
| Photoshop Raw 16 位 | UInt16 | UInt16 两平面 | 不适用 | Alpha 通道 UInt8 | 通道 ±0.5 LSB8 | 已声明（“alpha channels kept at 8 bits”） | `kernel.cpp:236`、`:310` |
| JPEG、GIF、BMP、Targa、WebP | UInt8 | UInt8 | UInt8 | 不适用 | 0 | 无损失 | `image_codec.cpp` |
| 置入或载入堆栈的 16 位 PNG | UInt16 | UInt8，只取高字节 | UInt8 | 不适用 | 截断 −255..0 LSB16 | 未声明 | protocol.md `image.place` 格式一行 |

### 3.11 导出

“8 位出口”指先走 CPU 合成器的 8 位路径（§3.8）。M448 以后这条路径读两个字节再舍入，误差只剩量化本身（≤ 0.5 LSB8）。

| 格式 | 申请 | 实际写出的颜色 | 实际写出的透明度 | 蒙版与通道 | 误差 | 声明 | 证据 |
|---|---|---|---|---|---|---|---|
| PSD、PSB | 文档位深 | 图层 UInt16 两平面，合成图 Float32 → UInt16 | UInt16 | 蒙版、Alpha 通道 UInt8 × 257 | 图层 0，合成图未测 | 已声明（“layer masks and alpha channels written at 16 bits from 8-bit values”，M448） | `psd_document.cpp:1739`、`psd_layers.cpp:918` |
| PNG，原尺寸、不垫底、不转 sRGB | 16 位 | UInt16 | UInt16 | 不适用 | 0（`png_16_bit_round_trips_the_low_bytes`） | 报告“16 bits per channel”保留 | `exporters.cpp:209-216` |
| PNG，缩放、垫底色或转 sRGB | 16 位 | UInt16：两张平面合成，双三次重采样（预乘，Float64 累加，M456）、垫底、转换，段间传 Float32，最后取整一次 | UInt16 | 不适用 | 实测逐样本 ≤ 0.51 LSB16（六种格式各八种组合，`precision_export_meets_half_an_lsb_per_sample_in_every_sixteen_bit_format`）；放大跨过合成带的缝 ≤ 0.504（`precision_export_upscale_crosses_png_band_seams`，以前中止）；低透明度 ≤ 0.438（以前 1.000）；4096 级色带保住参考的全部级数 | 无损失，报告“16 bits per channel”保留（M454；以前写 8 位并声明） | `exporters.cpp:168`、`:229-290`、`resample_rows.cpp` |
| PNM / PAM | 文档位深 | 同 PNG，缩放、垫底、转换后也是 UInt16（M454）。PBM、PGM、PPM 没有 alpha，压在白色上，这一步与显式垫底相同，在转换与取整之前（M456）；PGM 由 RGB 文档写出时灰度在转换后的不取整编码值上算，只取整一次 | 同 PNG | 不适用 | 同 PNG；PPM 只转换以前 26240 LSB16（先转换、裁剪出色域，再铺白），PGM 以前 0.83–7638 | 无损失 | `exporters.cpp:162-166`、`:239-300` |
| Photoshop Raw | 文档位深 | 同 PPM，压在白色上的一步与显式垫底相同（M456），缩放、垫底、转换后也是 UInt16（M454）。按带读一次合成，交错与平面两种排列都按位置写（M456；以前平面排列每个通道重读一遍） | 不写 | Alpha 通道 UInt8 复制到高低两个字节；回执的通道写“RGB + N alpha” | 颜色同 PNG（以前只转换 26240 LSB16）；通道 ±0.5 LSB8 | 已声明（“alpha channels written from 8-bit values”，M448） | `exporters.cpp:440-490`、`raw_codec.cpp` |
| TIFF，原尺寸、不垫底、不转 sRGB | 16 位 | UInt16，小端 | UInt16 | 不适用 | 0（`precision_tiff_sixteen_bit_round_trips_both_bytes`） | 报告“16 bits per channel”保留（M448） | `exporters.cpp:252`、`raster_formats.cpp` |
| TIFF，缩放、垫底色或转 sRGB | 16 位 | UInt16，同 PNG 的 Float32 链 | UInt16 | 不适用 | 同 PNG（§3.16 逐项读回） | 无损失（M454） | `exporters.cpp:319` |
| JPEG、BMP、GIF、Targa | 8 位（格式上限） | UInt8，8 位出口 | 按格式 | 不适用 | ≤ 0.5 LSB8 | 已声明 | `exporters.cpp:237-252`、`:379-448` |
| Photoshop PDF（页面拼装） | 8 位 | JPEG，8 位出口 | 不写 | 不适用 | ≤ 0.5 LSB8 加 JPEG 误差 | 已声明（“16 bits per channel saved as 8 (the PDF embeds the image as JPEG)”，M448） | `formats/pdf.ts` 的 `pdfReport`、`actions/document/files.ts` |

**垫底的含义**（M456）。垫底色（`matte`）是 8 位的 RGB，在文档的编码 RGB 上合成：C′ = C · a + (m / 255) · (1 − a)，C 是缩放之后的直通颜色，a 是透明度，算完才转换为 sRGB、才取整。所以垫底色按文档的配置文件解释，Display P3 文档的白底是 P3 的白，转换后是 sRGB 的白（内置配置文件的原色按 s15Fixed16 存，P3 白转过去红色是 65534.07，写 65534）；不是先转 sRGB 再铺 sRGB 的颜色。灰度文档垫彩色底时三个通道不再相等，写 PGM 或 Raw 时灰度按 0.30 R + 0.59 G + 0.11 B 在不取整的值上算、只取整一次。PBM、PGM、PPM 与 Photoshop Raw 不写 alpha，它们隐含的白底与显式的白色垫底是同一步、同一个公式（以前隐含的白底在转换与取整之后由编码器做，先转换的颜色在透明处已经裁剪出色域，P3 转 sRGB 时最大 26240 LSB16）。有垫底色时重采样器输出预乘值，透明度低于半个 LSB16 的像素不先清零，颜色按它们的真实覆盖率参与垫底（以前清零后垫底只剩垫底色，650 × 1 缩到 1 × 1、中心 alpha 300/65535 时红色参考 0.565，写成 0）；没有垫底、写 alpha 的格式仍把这种像素写成全透明，因为 alpha 取整为 0 以后颜色没有意义。

批量导出（Batch、Layers to Files、Layer Comps to Files、Artboards to Files、Image Processor、Data Sets）写 8 位格式时，对话框在运行之前写出“16-bit images are written at 8 bits per channel (JPEG holds 8)”一类的一行；这些命令与 Image Assets（没有对话框）每写一个文件在日志里记一行实际位深与降位，完成通知写出降位的文件数；Batch 写 SVG 或 PDF 时日志只有文件名，因为这两种不经过 Worker 的回执（M456，`model/exportOutcome.ts` 的 `bulkOutcome`、`actions/document/fileWrites.ts` 的 `ExportLog`）。旧的 `document.export_png` 只写 8 位、不嵌配置文件，回执的 `written` 写明这一点，16 位或非 sRGB 文档的 `export_report` 列出降位与未嵌入的配置文件。

### 3.12 不写文档像素的 op

以下 op 只改结构、元数据、路径、矢量蒙版或选区，不读写像素平面，精度与位深无关：`layer.create`、`layer.delete`、`layer.rename`、`layer.color.set`、`layer.link`、`layer.unlink`、`layer.reorder`、`layer.move`、`layer.group`、`layer.ungroup`、`artboard.create`、`artboard.set`、`layer.opacity.set`、`layer.fill.set`、`layer.blend.set`、`layer.blend_if.set`、`layer.knockout.set`、`layer.clip.set`、`layer.locks.set`、`layer.visibility.set`、`layer.style.set`、`layer.effects.visible`、`adjustment.create`、`adjustment.update`、`document.comps.set`、`document.guides.set`、`document.info.set`、`document.global_light.set`、`annotations.set`、`image.assign_profile`、`path.set`、`path.rename`、`path.delete`、`path.from_selection`、`vector_mask.add`、`vector_mask.delete`、`vector_mask.enable`、`vector_mask.link`、`vector_mask.properties`、`mask.enable`、`mask.link`、`mask.properties`、`mask.delete`、`channel.delete`、`channel.rename`、`channel.options`。

例外（M450）：8 位文档里从 PSD 打开、显示文件存储边缘的形状图层（`vector_mask.in_pixels`），被 `path.set`、`path.delete`、`vector_mask.*` 或 `layer.rasterize` 改动时，同一事务按填充参数重画整层（与 `fill_layer.update` 同一路径，8 位），之后边缘由矢量蒙版按路径给出。16 位文档不保留形状的存储边缘，所以这些 op 在 16 位文档里仍然不写像素平面。

下列 op 读像素或写 8 位的蒙版、通道与选区，存储列都是 UInt8（L0 的缺口），读像素时输入都是 UInt8（高字节）：`selection.set`、`selection.wand`、`selection.grow`、`selection.quick`、`selection.color_range`、`selection.focus_area`、`selection.object`、`selection.subject`、`selection.refine`、`selection.from_alpha`、`selection.from_mask`、`selection.from_bitmap`、`selection.from_path`、`selection.feather`、`selection.modify`、`selection.translate`、`selection.transform`、`selection.invert`、`selection.clear`、`selection.reselect`、`selection.load`、`mask.add`、`vector_mask.rasterize`、`layer.smart.mask.add`、`layer.smart.mask.delete`、`layer.smart.mask.set`、`channel.save`、`channel.create`、`channel.duplicate`、`quickmask.enter`、`quickmask.exit`。颜色范围、魔棒与快速选择的容差因此按 8 位比较，16 位渐变上选区边界有 8 位台阶。

### 3.13 计数

op 表登记 141 个 op。按 RGB16 文档里写图层像素时的计算精度分：

| 类别 | op 数 | 范围 |
|---|---|---|
| 16 位或 Float32 计算，UInt16 输出 | 9 | `fill.apply`、`pixels.clear`、`gradient.apply`、`adjust.apply`、`layer.merge`、`layer.stamp`、`image.mode`、`layer.merge_down`、`history.fade`（M452 加了后两个；`filter.apply` 的高斯与方框模糊也是 16 位，但默认路径仍按 8 位计） |
| 只搬运两张平面 | 10 | `layer.translate`、`canvas.resize`、`canvas.crop`、`canvas.trim`、`canvas.reveal_all`、`image.rotate`（90° 与翻转）、`layer.duplicate`、`history.snapshot.restore`、`pixels.move`、`layer.via_copy` |
| 新图层写 8 位参数，没有损失 | 1 | `layer.create` |
| 高字节上按 8 位计算、重采样或渲染，UInt8 × 257 输出 | 44 | §3.14 里默认路径声明了损失的写像素 op |
| 只写 8 位蒙版、通道或选区 | 32 | §3.14 里写入一列为“蒙版”的 op |
| 不写像素 | 45 | §3.14 表后的名单 |

表按每个 op 在 16 位文档里的默认路径计数。`image.rotate` 任意角度时、`pixels.paste` 收到 16 位载荷时、`filter.apply` 为高斯或方框模糊时走另一条路径，按 op 名只计一次（M452 以前锁定透明像素的填充与渐变也另走一条）。M448 以前手工统计的五类是 8、6、49、32、45：修整、显示全部与 `pixels.move` 从 8 位一类移到搬运一类，`layer.via_copy` 从计算一类改记为搬运一类，`layer.create` 从“不写像素”改为写像素（§3.15）。

### 3.14 生成的声明表

本节由 `bun tools/precision-matrix.ts` 从 Worker 的 `capabilities.precision` 生成，不要手改；改声明以后重新生成，`bun run check` 的 op 表一步会比较。M452 以后没有“由文档状态决定”的路径了（锁定透明像素与下层带样式两种都改走 16 位）。回执在 `reconcile_low` 报告有样本按 8 位写入、选中的路径又没有损失时，回落到该 op 第一条声明了损失的 16 位路径；一条都没有时记为 `undeclared`，这是检查要拦住的情况。

<!-- precision-matrix:begin -->

op 表登记 141 个 op：写图层像素的 64 个，只写 8 位蒙版、通道或选区的 32 个，不写像素的 45 个。下表每行是一条 16 位文档里的路径（8 位文档只列有条件的路径），共 109 行，其中 56 行声明了损失，没有未声明的行。

| op | 位深 | 条件 | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差上界 | 声明的损失 | 验证 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| `stroke.apply` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `stroke.pattern` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `stroke.remove` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `patch.apply` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `stroke.selection` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `filter.liquify` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `fill.content_aware` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `red_eye.apply` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `pixels.background_erase` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `path.fill` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `adjust.match_color` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `image.apply` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `layer.matting` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `fill.pattern` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `mask.apply` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | 无 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `pixels.magic_erase` | 16 | 默认 | UInt16 | UInt8（高字节） | UInt8 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `fill.flood` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `adjust.auto` | 16 | 默认 | UInt16 | UInt8（高字节） | UInt8 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `filter.apply` | 16 | 高斯或方框模糊 | UInt16 | UInt16 | Float32 | Float32 | UInt16 | 重算 | 实测 0.512 LSB16 | 无损失 | `precision_gaussian_and_box_blur_match_float64` |
| `filter.apply` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | `deep_eight_bit_operators_keep_low_bytes_outside_their_write_mask` |
| `image.convert_profile` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | Float32 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `layer.merge_down` | 16 | 默认 | UInt16 | UInt16 | Float32 | Float32 | UInt16 | 重算 | 实测 0.509 LSB16 | 无损失 | `precision_merge_down_matches_float64` |
| `layer.transform` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `layer.warp` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `layer.perspective_warp` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `layer.content_aware_scale` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 逐样本 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `image.resize` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `canvas.perspective_crop` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `layers.auto_align` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `layers.photomerge` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `layers.auto_blend` | 16 | 默认 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `layer.smart.filter.set` | 16 | 默认 | UInt16 | UInt8 | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `layer.smart.filter.delete` | 16 | 默认 | UInt16 | UInt8 | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | computed at 8 bits per channel | 无 |
| `image.rotate` | 16 | 任意角度 | UInt16 | UInt8（高字节） | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±(255g + 129) LSB16 | resampled at 8 bits per channel | 无 |
| `image.rotate` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | 无 |
| `text.update` | 16 | 默认 | UInt16 | 矢量 | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `shape.update` | 16 | 默认 | UInt16 | 矢量 | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `fill_layer.update` | 16 | 默认 | UInt16 | 矢量 | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `layer.rasterize` | 16 | 默认 | UInt16 | 矢量 | Float32 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `text.create` | 16 | 默认 | UInt16 | 矢量 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `shape.create` | 16 | 默认 | UInt16 | 矢量 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `fill_layer.create` | 16 | 默认 | UInt16 | 矢量 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `layer.effects.create_layers` | 16 | 默认 | UInt16 | UInt8 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±129 LSB16 | rendered at 8 bits per channel | 无 |
| `layer.smart.convert` | 16 | 默认 | UInt16 | UInt8 | 搬运 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±255 LSB16 | the source is decoded at 8 bits per channel | 无 |
| `layer.smart.replace` | 16 | 默认 | UInt16 | UInt8 | 搬运 | UInt8 | UInt8 × 257 | 整层 `lo := hi` | 推导 ±255 LSB16 | the source is decoded at 8 bits per channel | 无 |
| `image.place` | 16 | 默认 | UInt16 | UInt8 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±255 LSB16 | the source is decoded at 8 bits per channel | 无 |
| `layers.stack` | 16 | 默认 | UInt16 | UInt8 | Float32 | UInt8 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±255 LSB16 | the source is decoded at 8 bits per channel | 无 |
| `layer.create` | 16 | 默认 | UInt16 | UInt8 | 无 | 无 | UInt8 × 257 | 新图层 `lo := hi` | 0 | 无损失 | 无 |
| `pixels.paste` | 16 | 16 位载荷 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_reads_and_paste_carry_both_planes` |
| `pixels.paste` | 16 | 默认 | UInt16 | UInt8 | 搬运 | 无 | UInt8 × 257 | 新图层 `lo := hi` | 推导 ±255 LSB16 | pasted at 8 bits per channel | 无 |
| `layer.translate` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_document_keeps_low_bytes` |
| `canvas.resize` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_document_keeps_low_bytes` |
| `canvas.crop` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | 无 |
| `canvas.trim` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_trim_and_reveal_all_keep_both_bytes` |
| `canvas.reveal_all` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_trim_and_reveal_all_keep_both_bytes` |
| `layer.duplicate` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | 无 |
| `history.snapshot.restore` | 16 | 默认 | UInt16 | UInt16 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | 无 |
| `pixels.move` | 16 | 默认 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_pixels_move_carries_both_bytes` |
| `layer.via_copy` | 16 | 默认 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_layer_via_copy_and_cut_keep_both_bytes` |
| `fill.apply` | 16 | 默认 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 0 | 无损失 | `deep_fill_changes_only_samples_inside_the_write_mask` |
| `gradient.apply` | 16 | 默认 | UInt16 | UInt16 | Float32 | Float32 | UInt16 | 重算 | 未测 | 无损失 | `deep_gradient_renders_low_bytes` |
| `history.fade` | 16 | 默认 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 实测 0.509 LSB16 | 无损失 | `precision_fade_matches_float64` |
| `pixels.clear` | 16 | 默认 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 0 | 无损失 | `deep_clear_with_a_feathered_selection_scales_alpha_only_inside_it` |
| `layer.merge` | 16 | 默认 | UInt16 | UInt16 | Float32 | Float32 | UInt16 | 重算 | 实测 0.508 LSB16 | 无损失 | `precision_merge_matches_float64` |
| `layer.stamp` | 16 | 默认 | UInt16 | UInt16 | Float32 | Float32 | UInt16 | 重算 | 未测 | 无损失 | 无 |
| `adjust.apply` | 16 | 渐变映射 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 实测 0.507 LSB16 | 无损失 | `precision_sixteen_bit_adjustments_read_both_planes` |
| `adjust.apply` | 16 | 色彩平衡 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 实测 0.528 LSB16 | 无损失 | `precision_sixteen_bit_adjustments_read_both_planes` |
| `adjust.apply` | 16 | 照片滤镜 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 实测 0.521 LSB16 | 无损失 | `precision_sixteen_bit_adjustments_read_both_planes` |
| `adjust.apply` | 16 | 替换颜色 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 实测 0.510 LSB16 | 无损失 | `precision_sixteen_bit_adjustments_read_both_planes` |
| `adjust.apply` | 16 | 色调分离 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 未测 | 无损失 | `precision_sixteen_bit_posterize_matches_photoshop_on_sixteen_bit_values` |
| `adjust.apply` | 16 | 阈值 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 未测 | Threshold compares 15-bit values (Photoshop's 16-bit rule); the output is black or white | `precision_sixteen_bit_threshold_matches_photoshop_on_fifteen_bit_values` |
| `adjust.apply` | 16 | 曲线，带控制点 | UInt16 | UInt16 | Float32 | Float32 | UInt16 | 重算 | 实测 0.507 LSB16 | 无损失 | `precision_sixteen_bit_adjustments_read_both_planes` |
| `adjust.apply` | 16 | 曲线，只有查找表 | UInt16 | UInt16 | Float32 | UInt8 | UInt16 | 重算 | 未测 | 无损失 | `depth_property_identity_adjustments_keep_16_bit_values` |
| `adjust.apply` | 16 | 默认 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 实测 0.505 LSB16 | 无损失 | `precision_adjust_invert_and_levels_match_float64` |
| `image.mode` | 16 | 转为 8 位 | UInt16 | UInt16 | UInt16 | 无 | UInt8 | 丢弃 | 实测 0.498 LSB8 | 用户选择的降位 | `precision_mode_sixteen_to_eight_rounds` |
| `image.mode` | 16 | 默认 | UInt16 | UInt16 | Float32 | 无 | UInt16 | 重算 | 未测 | 无损失 | 无 |
| `image.mode` | 8 | 转为 16 位 | UInt8 | UInt8 | 搬运 | 无 | UInt16 | 搬运 | 0 | 无损失 | `deep_document_keeps_low_bytes` |
| `selection.from_mask` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.from_bitmap` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.translate` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.invert` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.clear` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.reselect` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.load` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `mask.add` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `layer.smart.mask.add` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `layer.smart.mask.delete` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `layer.smart.mask.set` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `channel.save` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `channel.create` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `channel.duplicate` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `quickmask.enter` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `quickmask.exit` | 8 与 16 | 默认 | UInt8 | UInt8 | UInt8 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.set` | 8 与 16 | 默认 | UInt8 | UInt8 | Float32 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.from_path` | 8 与 16 | 默认 | UInt8 | UInt8 | Float32 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.feather` | 8 与 16 | 默认 | UInt8 | UInt8 | Float32 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.modify` | 8 与 16 | 默认 | UInt8 | UInt8 | Float32 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.transform` | 8 与 16 | 默认 | UInt8 | UInt8 | Float32 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `vector_mask.rasterize` | 8 与 16 | 默认 | UInt8 | UInt8 | Float32 | 无 | UInt8 | 不适用 | 未测 | 无损失 | 无 |
| `selection.wand` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.grow` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.quick` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.color_range` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.focus_area` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.object` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.subject` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.refine` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `selection.from_alpha` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |
| `image.calculations` | 16 | 默认 | UInt8 | UInt8（高字节） | Float32 | 无 | UInt8 | 不适用 | 未测 | reads the colors at 8 bits per channel | 无 |

不写像素的 op：`layer.delete`、`layer.rename`、`layer.color.set`、`layer.link`、`layer.unlink`、`layer.reorder`、`layer.move`、`layer.group`、`layer.ungroup`、`artboard.create`、`artboard.set`、`layer.opacity.set`、`layer.fill.set`、`layer.blend.set`、`layer.blend_if.set`、`layer.knockout.set`、`layer.clip.set`、`layer.locks.set`、`layer.visibility.set`、`layer.style.set`、`layer.effects.visible`、`adjustment.create`、`adjustment.update`、`document.comps.set`、`document.guides.set`、`document.info.set`、`document.global_light.set`、`annotations.set`、`image.assign_profile`、`path.set`、`path.rename`、`path.delete`、`path.from_selection`、`vector_mask.add`、`vector_mask.delete`、`vector_mask.enable`、`vector_mask.link`、`vector_mask.properties`、`mask.enable`、`mask.link`、`mask.properties`、`mask.delete`、`channel.delete`、`channel.rename`、`channel.options`。

<!-- precision-matrix:end -->

### 3.15 生成表与手写表的差异

生成表第一次产出时与 §3.3–§3.13 的手写表逐行比较，差异如下。前两行是手写表的错，其余是两张表的口径不同。

| op 或位置 | 手写表 | 生成表 | 结论 |
|---|---|---|---|
| `layer.create` | 列在“不写像素”里 | 写像素：`fill` 参数把 8 位颜色写进新图层，`lo := hi`，没有损失 | 手写表漏了 `fill` 参数 |
| §3.13 计数 | 8、6、49、32、45 | 7、10、1、46、32、44 | M448 修好的三个 op 换了类，`layer.via_copy` 与 `layer.create` 改了类 |
| `layer.via_copy` | 16 位计算一类 | 搬运一类，剪切处 Float32 | 拷贝逐位搬运，归入搬运更准确 |
| `fill.apply`、`gradient.apply` 锁定透明像素 | 单独一行 | 由文档状态决定的路径 | 锁定在图层上，不在参数里，回执靠 `reconcile_low` 的信号回落；M452 起锁定时也走 16 位，这一行已删 |
| `layer.merge_down` 下层带样式 | 单独一行 | 由文档状态决定的路径 | 同上；M452 起两种情况都走 16 位合成，只剩一行 |
| `adjust.apply` 曲线 | 8 位残留：曲线形状量化到 256 项表 | 中间一列为 UInt8，没有声明损失 | 控制点在 Photoshop 里同样是 0–255 的整数，表间插值在 Float32 上，16 位输入不丢级数。M452 起带控制点时中间为 Float32 的 4096 项表，只有查找表时仍为 UInt8 |
| `adjust.apply` 色调分离 | 输入取最近的 8 位值 | 没有声明损失 | 输出本来只有 2–255 级；M450 改为按 16 位值计算，两表一致 |
| 蒙版与选区 op 的计算一列 | 没有细分 | 几何类（选区形状、羽化、变换、路径）为 Float32，其余为 UInt8 | 生成表更细 |
| 误差一列 | 实测或推导，带测试名 | 只有登记了测试名的路径写“实测”，其余写“推导”或“未测” | 手写表的实测数字仍以手写表为准 |
| 合成、颜色转换、导入、导出 | §3.8–§3.11 | 不在生成表里 | 它们不是 op，留在手写表，导出管线的声明是 PC4 |

### 3.16 导出的申请值与实际值（T08）

PSDo 评审的 T08 发现，419a77f3 上的 16 位 PNG 在缩放、铺底或颜色转换之后写成 8 位。M448 起这种降位已经写进导出报告，M454 把这三段改成 16 位：合成读两张平面，缩放是 Float32 双三次重采样（按行流式，`RowResamplerF32`），垫底在 Float32 上做，转为 sRGB 用 16 位进出的 `ColorTransform16`，段间传 Float32，编码前取整一次。仍然降位的只有格式本身只有 8 位的 JPEG、GIF、BMP 与 Targa（Photoshop PDF 与 Raw 的 Alpha 通道另见 §3.11），它们的降位在写入之前由预检对话框列出（“16 bits per channel saved as 8 (the format holds 8)”，`actions/document/saveFlow.ts` 的 `runSave` 先编码、再问、最后写文件），Export As 与 Save a Copy 对话框在按下导出之前就显示位深与配置文件（`model/exportOutcome.ts`）。导出的回执 `written` 给出文件里的每通道位深、通道、嵌入的配置文件和转换的来源（protocol.md `document.export`）。

下面两张表由 `bun tools/export-matrix.ts` 生成，`bun run check` 的 op 表一步（`tools/check-ops.ts`）重新导出一遍、用 `tools/lib/fileProbe.ts` 读回文件，并要求：回执的位深与文件头一致；16 位文档写成更低位深时报告里有降位一行，没有降位时没有这一行；页面的 `exportBits` 与文件一致；文件里的 ICC 与申请的相同（转为 sRGB 时是 sRGB，否则是文档的配置文件，不能嵌入的格式没有），回执的 `profile` 与文件一致；16 位文件过半的颜色样本用到低字节；尺寸与回执一致；回执的通道（`written.channels`）与文件一致；嵌入的 ICC 与内置的配置文件逐字节相同；PNG、TIFF、PNM、Raw 逐项读回的误差逐样本 ≤ 0.51 LSB16（M456 以前是 0.6，且只查 PNG 与 TIFF）、色阶保住参考的 90 %。任何一项不符，或表与本节不同，这一步失败。PNG 的读取（`inflate` 与反滤波）、TIFF 的 IFD、PNM 头、JPEG 的 SOF 与 APP2、PSD 的 1039 资源和 ICC 的 `desc`、`rXYZ`、`rTRC` 都由这个工具自己解析，不调用 Worker 的解码器。

<!-- export-matrix:begin -->

下表由 `bun tools/export-matrix.ts` 生成：184 次导出，每次读回写出的文件，比较申请值、回执与文件；全部一致。单元格是文件里的每通道位深与嵌入的配置文件；“已申报”指写入前的预检对话框列出了“16 bits per channel saved as 8”。每次还核对回执的通道布局与文件一致、嵌入的 ICC 与内置的 sRGB 或 Display P3 逐字节相同、文件尺寸与回执相同。源文档 64 × 48，Display P3，16 位样本的高低字节不同；8 位文档由它转换而来。

| 模式 | 位深 | 格式 | 原尺寸 | 缩放 50 % | 铺白底 | P3 转 sRGB | 三项同时 |
|---|---|---|---|---|---|---|---|
| RGB | 16 | PNG | 16，P3 | 16，P3 | 16，P3 | 16，sRGB | 16，sRGB |
| RGB | 16 | TIFF | 16，P3 | 16，P3 | 16，P3 | 16，sRGB | 16，sRGB |
| RGB | 16 | PPM | 16，无 | 16，无 | 16，无 | 16，无 | 16，无 |
| RGB | 16 | PAM | 16，无 | 16，无 | 16，无 | 16，无 | 16，无 |
| RGB | 16 | RAW | 16，无 | 16，无 | 16，无 | 16，无 | 16，无 |
| RGB | 16 | PSD | 16，P3 | 不适用 | 不适用 | 不适用 | 不适用 |
| RGB | 16 | JPEG | 8（已申报），P3 | 8（已申报），P3 | 8（已申报），P3 | 8（已申报），sRGB | 8（已申报），sRGB |
| RGB | 16 | GIF | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 |
| RGB | 16 | BMP | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 |
| RGB | 16 | TGA | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 |
| RGB | 8 | PNG | 8，P3 | 8，P3 | 8，P3 | 8，sRGB | 8，sRGB |
| RGB | 8 | TIFF | 8，P3 | 8，P3 | 8，P3 | 8，sRGB | 8，sRGB |
| RGB | 8 | PPM | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| RGB | 8 | PAM | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| RGB | 8 | RAW | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| RGB | 8 | PSD | 8，P3 | 不适用 | 不适用 | 不适用 | 不适用 |
| RGB | 8 | JPEG | 8，P3 | 8，P3 | 8，P3 | 8，sRGB | 8，sRGB |
| RGB | 8 | GIF | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| RGB | 8 | BMP | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| RGB | 8 | TGA | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| 灰度 | 16 | PNG | 16，P3 | 16，P3 | 16，P3 | 16，sRGB | 16，sRGB |
| 灰度 | 16 | TIFF | 16，P3 | 16，P3 | 16，P3 | 16，sRGB | 16，sRGB |
| 灰度 | 16 | PGM | 16，无 | 16，无 | 16，无 | 16，无 | 16，无 |
| 灰度 | 16 | PAM | 16，无 | 16，无 | 16，无 | 16，无 | 16，无 |
| 灰度 | 16 | RAW | 16，无 | 16，无 | 16，无 | 16，无 | 16，无 |
| 灰度 | 16 | PSD | 16，P3 | 不适用 | 不适用 | 不适用 | 不适用 |
| 灰度 | 16 | JPEG | 8（已申报），P3 | 8（已申报），P3 | 8（已申报），P3 | 8（已申报），sRGB | 8（已申报），sRGB |
| 灰度 | 16 | GIF | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 |
| 灰度 | 16 | BMP | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 |
| 灰度 | 16 | TGA | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 | 8（已申报），无 |
| 灰度 | 8 | PNG | 8，P3 | 8，P3 | 8，P3 | 8，sRGB | 8，sRGB |
| 灰度 | 8 | TIFF | 8，P3 | 8，P3 | 8，P3 | 8，sRGB | 8，sRGB |
| 灰度 | 8 | PGM | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| 灰度 | 8 | PAM | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| 灰度 | 8 | RAW | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| 灰度 | 8 | PSD | 8，P3 | 不适用 | 不适用 | 不适用 | 不适用 |
| 灰度 | 8 | JPEG | 8，P3 | 8，P3 | 8，P3 | 8，sRGB | 8，sRGB |
| 灰度 | 8 | GIF | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| 灰度 | 8 | BMP | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |
| 灰度 | 8 | TGA | 8，无 | 8，无 | 8，无 | 8，无 | 8，无 |

逐项读回（RGB 16 位、Display P3 文档，96 × 64 噪声图，缩放到 37 × 29；色阶一列是 4096 级的 16 位渐变经同样操作后的级数）。误差是逐样本对 float64 参考的最大绝对误差，单位 LSB16，上限 0.51；参考链只写公式，配置文件取自写出的 ICC，不调用 Worker 的代码。PPM、PGM、Raw 没有 alpha，参考链在缩放之后、转换之前铺白底，与显式的铺底同一步；PGM 的灰度是转换后 0.30 R + 0.59 G + 0.11 B 一次取整。

| 格式 | 操作 | 申请 | 文件头位深 | 颜色类型 | ICC | 其他颜色块 | 误差 | 用到低字节的颜色样本 | 色阶（参考） |
|---|---|---|---|---|---|---|---|---|---|
| PNG | 原尺寸 | 16 位，Display P3 | IHDR 16 | RGBA | iCCP：Display P3 | 无 | 0.000（24576 个样本） | 100.0 % | 4096（4096） |
| PNG | 缩放 50 % | 16 位，Display P3 | IHDR 16 | RGBA | iCCP：Display P3 | 无 | 0.504（4292 个样本） | 99.6 % | 2048（2048） |
| PNG | 铺白底 | 16 位，Display P3 | IHDR 16 | RGBA | iCCP：Display P3 | 无 | 0.505（24576 个样本） | 99.6 % | 3082（3082） |
| PNG | P3 转 sRGB | 16 位，sRGB | IHDR 16 | RGBA | iCCP：sRGB IEC61966-2.1 | 无 | 0.502（24576 个样本） | 80.4 % | 4096（4096） |
| PNG | 三项同时 | 16 位，sRGB | IHDR 16 | RGBA | iCCP：sRGB IEC61966-2.1 | 无 | 0.502（4292 个样本） | 99.6 % | 2048（2048） |
| TIFF | 原尺寸 | 16 位，Display P3 | BitsPerSample 16 | RGBA | tag 34675：Display P3 | 无 | 0.000（24576 个样本） | 100.0 % | 4096（4096） |
| TIFF | 缩放 50 % | 16 位，Display P3 | BitsPerSample 16 | RGBA | tag 34675：Display P3 | 无 | 0.504（4292 个样本） | 99.6 % | 2048（2048） |
| TIFF | 铺白底 | 16 位，Display P3 | BitsPerSample 16 | RGBA | tag 34675：Display P3 | 无 | 0.505（24576 个样本） | 99.6 % | 3082（3082） |
| TIFF | P3 转 sRGB | 16 位，sRGB | BitsPerSample 16 | RGBA | tag 34675：sRGB IEC61966-2.1 | 无 | 0.502（24576 个样本） | 80.4 % | 4096（4096） |
| TIFF | 三项同时 | 16 位，sRGB | BitsPerSample 16 | RGBA | tag 34675：sRGB IEC61966-2.1 | 无 | 0.502（4292 个样本） | 99.6 % | 2048（2048） |
| PPM | 原尺寸 | 16 位，Display P3 | MAXVAL 16 | RGB | 无 | 无 | 0.505（24576 个样本） | 99.6 % | 3082（3082） |
| PPM | 缩放 50 % | 16 位，Display P3 | MAXVAL 16 | RGB | 无 | 无 | 0.502（4292 个样本） | 99.7 % | 2048（2048） |
| PPM | 铺白底 | 16 位，Display P3 | MAXVAL 16 | RGB | 无 | 无 | 0.505（24576 个样本） | 99.6 % | 3082（3082） |
| PPM | P3 转 sRGB | 16 位，sRGB | MAXVAL 16 | RGB | 无 | 无 | 0.503（24576 个样本） | 93.3 % | 3083（3083） |
| PPM | 三项同时 | 16 位，sRGB | MAXVAL 16 | RGB | 无 | 无 | 0.502（4292 个样本） | 99.6 % | 2048（2048） |
| PGM | 原尺寸 | 16 位，Display P3 | MAXVAL 16 | Gray | 无 | 无 | 0.504（24576 个样本） | 99.6 % | 3082（3082） |
| PGM | 缩放 50 % | 16 位，Display P3 | MAXVAL 16 | Gray | 无 | 无 | 0.507（4292 个样本） | 99.6 % | 2048（2048） |
| PGM | 铺白底 | 16 位，Display P3 | MAXVAL 16 | Gray | 无 | 无 | 0.504（24576 个样本） | 99.6 % | 3082（3082） |
| PGM | P3 转 sRGB | 16 位，sRGB | MAXVAL 16 | Gray | 无 | 无 | 0.506（24576 个样本） | 99.7 % | 3082（3082） |
| PGM | 三项同时 | 16 位，sRGB | MAXVAL 16 | Gray | 无 | 无 | 0.503（4292 个样本） | 99.6 % | 2048（2048） |
| PAM | 原尺寸 | 16 位，Display P3 | MAXVAL 16 | RGBA | 无 | 无 | 0.000（24576 个样本） | 100.0 % | 4096（4096） |
| PAM | 缩放 50 % | 16 位，Display P3 | MAXVAL 16 | RGBA | 无 | 无 | 0.504（4292 个样本） | 99.6 % | 2048（2048） |
| PAM | 铺白底 | 16 位，Display P3 | MAXVAL 16 | RGBA | 无 | 无 | 0.505（24576 个样本） | 99.6 % | 3082（3082） |
| PAM | P3 转 sRGB | 16 位，sRGB | MAXVAL 16 | RGBA | 无 | 无 | 0.502（24576 个样本） | 80.4 % | 4096（4096） |
| PAM | 三项同时 | 16 位，sRGB | MAXVAL 16 | RGBA | 无 | 无 | 0.502（4292 个样本） | 99.6 % | 2048（2048） |
| RAW | 原尺寸 | 16 位，Display P3 | 回执 16 | RGB | 无 | 无 | 0.505（24576 个样本） | 99.6 % | 3082（3082） |
| RAW | 缩放 50 % | 16 位，Display P3 | 回执 16 | RGB | 无 | 无 | 0.502（4292 个样本） | 99.7 % | 2048（2048） |
| RAW | 铺白底 | 16 位，Display P3 | 回执 16 | RGB | 无 | 无 | 0.505（24576 个样本） | 99.6 % | 3082（3082） |
| RAW | P3 转 sRGB | 16 位，sRGB | 回执 16 | RGB | 无 | 无 | 0.503（24576 个样本） | 93.3 % | 3083（3083） |
| RAW | 三项同时 | 16 位，sRGB | 回执 16 | RGB | 无 | 无 | 0.502（4292 个样本） | 99.6 % | 2048（2048） |

<!-- export-matrix:end -->

改动之前（main 8038e6c7 的 Worker，同一个工具，`--worker` 指向旧的二进制）：

| 项 | 之前 | 之后 |
|---|---|---|
| RGB 与灰度 16 位文档，PNG、TIFF、PPM/PGM、PAM、Raw，缩放、垫底、转换及三项同时 | 文件 8 位，报告声明“16 bits per channel saved as 8 (the export is …)” | 文件 16 位，报告“16 bits per channel”保留 |
| 逐项读回的最大误差（LSB16，对 float64） | 缩放 206.27，铺白底 318.71，P3 转 sRGB 1451.42，三项同时 403.01 | 0.50、0.51、0.50、0.51 |
| 4096 级 16 位色带剩下的级数（参考） | 缩放 17（2048），铺白底 13（3082），转换 17（4096），三项 13（2048） | 与参考相同 |
| 回执的 `profile` | 对 GIF、BMP、Targa、PNM、Raw 也写配置文件名，文件里其实没有（120 次导出） | 只写文件里确实嵌入的配置文件，`written.profile` 同 |
| 回执的位深 | 没有 | `written.bits_per_channel`，与文件头一致（184 次） |

P3 转 sRGB 之前的 1451 LSB16（约 5.6 LSB8）比单纯的 8 位量化大，原因是 8 位转换先把输入量化到 8 位，饱和颜色转出色域边界时输出对输入的斜率很大，量化误差被放大。

M456 修了 M454 评审找到的问题。之前是 d07bd6cb 的 Worker 跑同样的测试；单位 LSB16，对 float64：

| 项 | 之前 | 之后 | 测试 |
|---|---|---|---|
| 16 位 PNG 从 16200 × 3 放大到 16200 × 257 | 中止（“rows went backwards”，裁掉零权重后各行的起点不单调） | 0.504 | `precision_export_upscale_crosses_png_band_seams`，加 60 组随机尺寸对照 float64 与 8 位窗口 |
| 平面排列的 Raw 缩放后导出 | 每个通道重读一遍合成，第二遍失败 | 每行只读一次 | `precision_export_planar_raw_reads_each_source_row_once` |
| 4 × 1 缩到 3 × 1、低透明度 | 1.000（Float32 累加相消） | 0.438（Float64 累加） | `precision_export_keeps_colour_under_low_alpha` |
| alpha 低于半个 LSB16，黑底，转换 | 红色 0（参考 0.565） | 1 | 同上 |
| PPM、Raw 只转换 / 缩放加转换 / 只缩放 | 26240 / 18690 / 1.3 | 0.508 / 0.504 / 0.502 | `precision_export_meets_half_an_lsb_per_sample_in_every_sixteen_bit_format` |
| PGM | 0.83–1.07，带转换时 7638 / 5453 | ≤ 0.507 | 同上 |
| 灰度文档垫绿色底写 Raw / PGM | 0.970 / 28221.6（PGM 只取红色通道） | 0.498 / 0.498 | `precision_export_gray_raw_and_pgm_take_the_luminance_once` |
| 线性段附近的小数输入 | 1.114 | 0.500 | `icc_sixteen_bit_transform_is_exact_between_codes_near_the_toe` |
| 与 sRGB 相差 4e-4 的配置文件 | 改名成 sRGB，不转换 | 转换，`converted_from` 写出原名 | `precision_export_converts_near_srgb_profiles_instead_of_relabelling` |
| 非有限（含 Float32 溢出）或下降超过 1e-4 的 ICC 曲线，表的每个节点都查 | 照常解析 | 拒绝，“tone curves that are not finite and increasing are not supported”；接点处 s15 舍入造成的微小下降仍接受 | `icc_parse_rejects_tone_curves_that_are_not_finite_and_increasing` |
| 1 × 16384 缩到 16384 × 1 的重采样内存 | 约 4 GiB（每个源行一份 Float32 行） | 峰值 16.5 MiB（纵向缩小超过一半时按目标行累加，每带 32 行） | `resample_float32_rows_bound_memory_for_large_vertical_reductions` |
| PSD `embed_profile: false` | 仍写 1039 资源，报告写配置文件保留 | 不写，回执与报告都没有配置文件 | `export_receipts_report_the_profile_that_is_written` |
| JPEG 的 ICC 超过 255 段 | 回执写已嵌入 | 回执不写，报告列出未嵌入 | 同上 |
| Raw 带 Alpha 通道 | `written.channels` 写 “RGB” | “RGB + 2 alpha” | `export_raw_receipt_lists_alpha_channels` |

TIFF 在缩放、垫底或转换时仍先在内存里拼出整幅 16 位图再编码（`raster_formats.cpp` 的编码器要整幅输入），16384² 时约 2 GiB，这是已知的上限（native.md §10）。

**软校样的测量条件**（T08 的第 5、6 项）。软校样不写文件，精度是颜色准确性，与位深分开记（§1）。测量都在 `native/tests/color/test_proof.cpp`：sRGB 文档、sRGB 显示，52³ = 140,608 个 8 位输入（步长 5），LUT 采样结果与不优化的 Little CMS 2.16 直接变换比较，单位是 8 位显示码值。可再分发的配置文件与系统配置文件分开：前者设上限、是通过条件，后者只用 `RECORD` 记录，因为它们随系统版本变化，也不能放进仓库。每一行打印时带着下表的意图、黑点补偿、格点与单位。

| 配置文件 | 来源 | 渲染意图 | 黑点补偿 | 格点 | 最大 | 平均 | 上限 | 是否通过条件 |
|---|---|---|---|---|---|---|---|---|
| 合成近似 CMYK（代码生成） | 内置，可再分发 | 相对比色 | 开 | 33³ | 4 | 0.098 | ≤ 5，< 0.3 | 是 |
| 合成近似 CMYK，Adobe RGB 文档、Display P3 显示、模拟纸色 | 内置，可再分发 | 可感知 | 开 | 33³ | 3 | 0.090 | ≤ 5 | 是 |
| colord FOGRA39L | 仓库里钉住，CC0，可再分发（`tests/fixtures/colord-FOGRA39L_coated.icc`） | 相对比色 | 开 | 17³ / 33³ / 65³ | 18 / 9 / 3 | 0.323 / 0.109 / 0.034 | ≤ 18 / 10 / 6，< 0.5 / 0.15 / 0.15 | 是 |
| colord FOGRA39L | 同上 | 可感知 | 开 | 33³ | 9 | 0.109 | ≤ 10 | 是 |
| Generic CMYK Profile（macOS） | 系统，不再分发 | 相对比色 | 开 | 17³ / 33³ / 65³ | 15 / 8 / 5 | 0.328 / 0.108 / 0.034 | 不设，只记录（超出钉住配置文件的上限时标出） | 否 |
| Ghostscript `default_cmyk.icc` 等（Debian 13） | 系统，不再分发 | 相对比色 | 开 | 33³ | 16（PSDo 评审实测） | 0.298 | 不设，只记录 | 否 |

导出时的“转为 sRGB”与“转换为配置文件”不经过 Little CMS：两者都是矩阵加曲线的相对比色，超出色域的值裁剪，不做黑点补偿（protocol.md §3.3），误差单位是 LSB16（16 位文档）或 LSB8。页面的校样设置（Proof Setup）里意图与黑点补偿由用户选，Worker 按 protocol.md §3.3.1 的链路组装；绝对比色时黑点补偿不适用，对话框把它置灰。

## 4. 缺口清单

排序规则：先修未声明的损失，再修已声明但损失大的。未声明的一组里，按用户在 16 位文档里最先看到的损害排：渐变上的调整与模糊在前，画笔与其余滤镜在后。规模：S 是一两天，M 是一周以内，L 超过一周。

### 4.1 未声明的损失

| 编号 | 缺口 | 维度 | 影响 | 做法 | 规模 |
|---|---|---|---|---|---|
| U1 | 8 位算子在 16 位文档里静默降精度 | L2 | 49 个 op，用户以为在 16 位上编辑 | 先声明：Worker 按 §3 的矩阵在事务回执里给出 `precision` 警告，页面在历史与状态栏显示“在 8 位上计算”。修好一个算子就删一行 | S |
| U2 | 调整的 8 位残留：渐变映射、色彩平衡、照片滤镜、替换颜色 | L2、L3 | 渐变映射在 16 位渐变上只有 256 级，色彩平衡与照片滤镜保留明度时同样 | 亮度与选色距离改用 Float32 输入，曲线表改为 Float32 或 4096 项 | S |
| U3 | 模糊类滤镜（高斯、方框、表面、镜头、动感、径向）在 8 位上算 | L2 | 天空、肤色等渐变上的模糊结果只剩 8 位，后续调整出色带 | Float32 平面读入两张平面，先做可分离的高斯与方框模糊，再做其余模糊 | M |
| U4 | 修整、显示全部、`pixels.move` 只搬运像素却丢低字节 | L1 | 修整一次整个文档变成 8 位有效 | 修整与显示全部算出框以后按裁剪与画布大小在两张平面上执行，移动登记为低字节重放 | S |
| U5 | 图像大小、任意角度旋转、透视裁剪、自由变换、变形在 8 位上重采样 | L2 | 图像大小一次整个文档变成 8 位有效 | 重采样核在 Float32 上读两张平面、写 16 位 | M |
| U6 | 向下合并在 8 位上混合，下层带样式时整层丢低字节 | L2 | ⌘E 一次被合并区域降为 8 位 | 改走合并图层已有的 16 位 `flatten` | S |
| U7 | 页面内拷贝粘贴与打开智能对象只传高字节 | L1、L4 | 拷贝粘贴后新图层是 8 位 | 拷贝在 Worker 内完成（复用 `copy_masked_deep`），或载荷带低字节平面 | M |
| U8 | 8 位出口截断而不舍入 | L3、L4 | 全部 8 位导出、缩略图、显示平均偏暗半个色阶 | 8 位合成在低字节存在时读 `(hi · 256 + lo) / 65535` 再舍入 | S |
| U9 | TIFF 16 位读成 8 位文档且不告知 | L4 | 打开 16 位 TIFF 的用户以为仍是 16 位 | 先在打开报告里声明，再把低字节交给第二个行回调（读取器已经读到两个字节） | S |
| U10 | 蒙版、Alpha 通道、快速蒙版与选区只有 8 位，16 位 PSD 的蒙版读成 8 位、写回 × 257，不告知 | L0、L4 | 16 位 PSD 往返后蒙版的低字节丢失 | 先在打开与保存报告里声明；16 位蒙版存储另立项 | 声明 S，存储 L |
| U11 | 转换为配置文件在 8 位上算 | L3 | 一次转换整个文档变成 8 位有效 | `ColorTransform` 加 Float32 进出的路径，16 位文档读两张平面 | M |
| U12 | Raw 导出的 Alpha 通道、PDF 副本的降位没有告知 | L4 | 报告与实际不符 | Raw 报告加“alpha channels saved as 8 bits”，PDF 显示 JPEG 的报告 | S |
| U13 | 渐隐、锁定透明像素时的填充与渐变在 8 位上算 | L2 | 局部操作降为 8 位 | 各自接到现有的 16 位函数 | S |
| U14 | 文字、形状、填充图层、智能对象、置入与载入堆栈在 8 位上渲染或解码 | L0、L2 | 渐变填充层、置入的 16 位文件只有 8 位 | 渲染输出 16 位，解码保留低字节，智能对象源随文档位深 | M |
| U15 | 画笔类（`stroke.apply` 一族）在 8 位上算 | L2 | 柔边画笔在 16 位文档里的渐隐只有 8 位 | 笔迹合成读两张平面，覆盖率本来就是 Float32 | L |
| U16 | 其余滤镜（锐化、杂色、风格化、扭曲、渲染等） | L2 | 按种类不同 | 按族迁移，先做与模糊共用核的种类 | L |
| U17 | 图层样式的效果栅格是 8 位 | L0、L3 | 渐变叠加、投影在 16 位导出里有 8 位台阶 | 效果栅格加低字节平面 | L |

### 4.2 已声明但损失大的

| 编号 | 缺口 | 维度 | 做法 | 规模 |
|---|---|---|---|---|
| D1 | PNG、PNM、Raw 在缩放、垫底色、转 sRGB 时写 8 位 | L4 | 复用 U5 的 16 位重采样与 U11 的浮点转换，垫底在 16 位上做 | M；M454 已修好（§3.16） |
| D2 | TIFF 只写 8 位，报告理由写成“格式只能存 8 位” | L4 | 写 16 位 TIFF，修正报告文字 | M |
| D3 | 屏幕显示 8 位、没有抖动 | L3 | 显示端加有序抖动，10 位输出要等平台补上缺口 | 抖动 S，输出受平台阻塞 |
| D4 | 页面 GPU 的调整与滤镜预览按 8 位算，提交是 16 位 | L3 | 预览与提交的差只记在文档里，评审是否需要告知 | S |

### 4.3 建议的顺序

第一批是 U1、U4、U8、U9、U12 与 U10 的声明，都是 S，加上 media-kernel.md §10 的 PC1、PC2 与 PC6。做完以后矩阵由代码生成，不再有“未声明”的行，只剩已声明的 8 位算子。第二批是 U2、U6、U13（S）和 U3（M），把调整与模糊这两类在 16 位渐变上最常用的操作变成 16 位。第三批是 U5、U11、U7（M）与 D1、D2，第四批是 U14、U10 的存储、U15–U17（L）。

### 4.4 第一批的状态（M448）

| 编号 | 状态 | 证据 |
|---|---|---|
| U1 | 已声明：140 个 op 都有精度声明，8 位算子在 16 位文档里提交时回执带 `precision`，历史项与状态栏显示 8-bit 标记 | `op_precision_receipts_warn_when_an_eight_bit_operator_writes_a_sixteen_bit_layer` |
| U4 | 已修好：修整、显示全部与 `pixels.move` 逐位保留低字节 | `deep_trim_and_reveal_all_keep_both_bytes`、`deep_pixels_move_carries_both_bytes` |
| U7 | 页面内拷贝粘贴已修好，打开智能对象仍是 8 位 | `deep_reads_and_paste_carry_both_planes` |
| U8 | 已修好：8 位出口最大误差从 1.53–1.75 LSB8 降到 0.500 LSB8 | `precision_eight_bit_exit_rounds_sixteen_bit_layers` |
| U9 | 已修好：16 位 TIFF 读成 16 位文档 | `precision_tiff_sixteen_bit_round_trips_both_bytes` |
| U10 | 已声明：打开与保存报告写明蒙版与 Alpha 通道只有 8 位；存储仍是 8 位 | `precision_reports_declare_eight_bit_masks_channels_and_conversions` |
| U12 | 已声明：Raw 的 Alpha 通道与 PDF 副本的降位进了导出报告 | 同上，`formats/pdf.test.ts` |
| D2 | 已修好：TIFF 与 PNG 同条件下写 16 位 | `precision_tiff_sixteen_bit_round_trips_both_bytes` |

### 4.5 16 位文档里的 8 位算子：标记而不禁用

Photoshop 在 16 位文档里禁用滤镜库及其中的艺术效果、画笔描边、素描、纹理等族，其余滤镜、画笔与变换照常可用。Prism 选择对所有族都标记而不禁用。理由是损失的范围不同：一个 8 位算子在 16 位文档里只让它改了的样本降为 8 位，没改到的样本保持 16 位；禁用则逼用户把整个文档转成 8 位，损失更大。

| 族 | Photoshop 在 16 位文档里 | Prism 在 16 位文档里 | 回执标记 |
|---|---|---|---|
| 滤镜库里的族 | 禁用 | 可用，按 8 位计算 | 有 |
| 模糊、锐化、杂色与其余滤镜 | 可用 | 高斯与方框模糊 16 位（M452）；其余可用，按 8 位计算（U3、U16） | 8 位计算的种类有 |
| 画笔、修复、涂抹与油漆桶 | 可用 | 可用，按 8 位计算（U15） | 有 |
| 变换、图像大小、任意角度旋转 | 可用 | 可用，按 8 位重采样（U5） | 有 |
| 填充、渐变、清除、调整命令 | 可用 | 16 位（M452 修好了四种调整的 8 位残留） | 没有 |
| 文字、形状、填充图层、置入 | 可用 | 可用，按 8 位渲染或解码（U14） | 有 |
| 魔棒、色彩范围等从像素建选区 | 可用 | 可用，按 8 位比较颜色 | 没有：结果本来就是 8 位选区，标记会出现在每次选择上 |
| 移动、裁剪、画布大小、拷贝粘贴 | 可用 | 两张平面逐位搬运 | 没有 |

重启以后标记仍在（M452）。提交记录带这一步的 `precision`，每条提交、撤销、重做与检查点记录另带 `precision_state`：这一刻仍在文档状态里生效的警告（没有就省略）。恢复取最后一条记录的 `precision_state` 作为文档的 `base_precision`，历史面板的第一行显示它；裁剪与清空历史把丢掉的步骤并进同一个字段。字段是记录 JSON 里的普通键，M451 的 `R1` 分帧与回执不变，旧日志没有这个键，恢复为空。

标记只在提交时算一次，不进逐像素的循环：`apply_operations` 在每个 op 之后已经调用 `reconcile_low`，它返回低字节平面因此换了内容的瓦片数（瓦片指针变了才算，8 位算子没改任何值时不算）与尺寸变了的图层数；这个数大于 0、或者选中的路径本身声明了与低字节无关的损失（新图层、调整残留）时，回执加一条 `{op, when, loss}`。

### 4.6 第二批的状态（M452）

误差是对 float64 参考的最大绝对误差，单位 LSB16，参考值不取整。“之后”来自原生测试；“之前”是同样的种子图（300 × 200，`lo ≠ hi`）与同样的 float64 参考，经 `layer.read` 的 16 位读取在 M452 之前的 Worker（main `e771f325`）上测的。

| 编号 | 状态 | 之前 | 之后 | 证据 |
|---|---|---|---|---|
| U3 | 高斯模糊与方框模糊已修好；表面、动感、径向、镜头模糊仍是 8 位（已声明） | 253.0–256.0 | 0.505–0.512 | `precision_gaussian_and_box_blur_match_float64`、`precision_blur_then_levels_keeps_the_ramp_on_a_sixteen_bit_band` |
| U2 渐变映射（三个经典色标，中点 0.3） | 已修好；4096 级的 16 位渐变得到 4096 级输出 | 302.3 | 0.507 | `precision_sixteen_bit_adjustments_read_both_planes`、`precision_gradient_map_keeps_the_ramp_on_a_sixteen_bit_band` |
| U2 色彩平衡，保留明度 | 已修好 | 731.8 | 0.517–0.528 | `precision_sixteen_bit_adjustments_read_both_planes` |
| U2 色彩平衡，不保留明度 | 已修好 | 357.1 | 0.505 | 同上 |
| U2 照片滤镜，保留明度 | 已修好 | 246.2 | 0.521 | 同上 |
| U2 替换颜色 | 已修好 | 349.4 | 0.510 | 同上 |
| U2 曲线，带控制点（主曲线加红通道） | 已修好：4096 项 Float32 表；只有查找表的曲线仍按 256 项表插值（不算损失，§3.15） | 263.5 | 0.507 | 同上 |
| U6 向下合并（下层带样式且不透明，上层滤色 0.7；下层半透明，上层正常 0.6 或正片叠底） | 已修好；上层够不到的样本逐位不变，回执不再带 `precision` | 421.4–486.1 | 0.506–0.509 | `precision_merge_down_matches_float64`、`precision_merge_down_keeps_pixels_the_upper_layer_does_not_reach` |
| U13 渐隐（高斯模糊之后，正常 0.4、正片叠底 0.7） | 已修好 | 325.7–344.1 | 0.506–0.509 | `precision_fade_matches_float64` |
| U13 锁定透明像素的填充（颜色 Alpha 128） | 已修好；16 位 Alpha 逐位不变，Alpha 为 0 的样本不动 | 229.3 | 0.502 | `precision_locked_fill_matches_float64_and_keeps_alpha` |
| U13 锁定透明像素的渐变与高斯模糊 | 已修好；颜色与不锁定时逐位相同，16 位 Alpha 逐位不变 | 回执带 8 位警告 | 逐位相同 | `precision_locked_gradient_and_blur_equal_the_unlocked_colours_with_the_old_alpha` |

## 5. 声明审计

搜索范围：README.md、README.zh-CN.md、docs/*.md（milestones.md 是历史记录，不改）、页面的菜单、对话框与面板字符串。没有找到“完整 16 位支持”一类的说法，找到的是几处名不副实或会被读成完整能力的地方。

### 5.1 README 与文档（本次直接修改）

| 位置 | 原文 | 问题 | 修改 |
|---|---|---|---|
| README.md 功能表“Automate”一行 | Merge to HDR Pro | 功能名暗示 32 位 HDR，实际是曝光融合，输出 8 位 | 改为“Merge to HDR Pro as exposure fusion into an 8-bit image” |
| README.zh-CN.md 同一行 | 合并到 HDR Pro | 同上 | 改为“合并到 HDR Pro（曝光融合，输出 8 位图像）” |
| README.md 功能表“Files”一行与缺项一句 | 只写格式，没有位深 | 读者会以为 16 位文档全程 16 位 | 缺项一句加“16-bit documents keep 16 bits in storage, fills, gradients, adjustments and merges, while brushes, filters and transforms compute at 8 bits (docs/precision.md)” |
| README.zh-CN.md 同一句 | 同上 | 同上 | 同上的中文 |
| native.md §6.64“16 位合成”一行 | 用于“合并 / 盖印（`flatten` 同时写两张平面）” | 向下合并不走这条路径 | 写明向下合并在 8 位上混合 |
| native.md §6.64“与像素值无关的几何”一行 | 修整、显示全部“走上一条规则” | 实际是按尺寸不符整层 `lo := hi` | 改写，并指向本文 §3.6 |
| native.md §6.64“代价”一段与 §10 一句 | 列了画笔、滤镜、自由变换 | 漏了图像大小、颜色转换、蒙版与通道、8 位出口截断 | 补全并指向本文 |
| protocol.md `image.place` 格式一行 | 16-bit PNG keeps the high byte | 准确，保留 | 不改 |

### 5.2 界面字符串（留给后续里程碑，本次不改代码）

| 位置 | 现在的字符串 | 问题 | 建议 |
|---|---|---|---|
| `apps/editor-ui/src/ui/panels/info.tsx:51` | `8-bit` | 16 位文档里也显示 8-bit，取色值确实只读高字节 | 已改（M454）：16 位文档读两个平面，显示 0–65535 的值和“16-bit (0–65535)”，Doc 行写出模式、位深与配置文件 |
| `apps/editor-ui/src/ui/app/menus/image.ts:52` | `16 Bits/Channel` | 菜单项本身准确；勾选后没有任何地方说明哪些工具仍是 8 位 | 首次转为 16 位时提示一次，指向帮助里的精度矩阵 |
| `apps/editor-ui/src/ui/viewport/docTabs.tsx`、`properties.tsx:287` | `RGB/16` | 准确（文档位深），不需改 | 不改 |
| 历史面板与状态栏 | 没有精度提示 | 8 位算子静默运行（U1） | 已改（M448）：历史项加“8-bit”标记，状态栏对当前一步显示“8-bit step”，提示文字是回执里的 `loss` |
| `apps/editor-ui/src/ui/dialogs/file/saveCopy.tsx:28` | TIFF：Flattened RGBA, uncompressed, with the colour profile. | M448 以后 TIFF 写 16 位，说明没写 | 已改：加“16 bits per channel when the document is”（M448） |
| `apps/editor-ui/src/ui/dialogs/file/saveCopy.tsx:22`、`:24` | PNG、JPEG 的说明 | 没有写缩放、垫底、转 sRGB 时 PNG 降为 8 位 | 不再需要（M454）：缩放、垫底、转 sRGB 都留在 16 位，对话框另起一行写出实际位深 |
| `apps/editor-ui/src/ui/dialogs/file/saveCopy.tsx:23` | PDF：the flattened image embedded as JPEG | 没写 8 位 | 已改：加“at 8 bits per channel”（M448） |
| `apps/editor-ui/src/ui/dialogs/automate/mergeHdr.tsx:15` | fused into one 8-bit image | 准确 | 不改 |
| Export As、Save for Web | 只有 PNG-24 | 16 位文档导出 PNG 为 8 位，对话框不说 | 已改（M454）：Export As 与 Save a Copy 在导出之前写出位深、转换与嵌入的配置文件（`model/exportOutcome.ts`），导出后的通知写回执里的实际值 |

## 6. 验收方法

### 6.1 参考实现

每个声称 16 位的行，在测试里用 float64 写一个参考实现：输入是同一份 UInt16 样本除以 65535，输出乘 65535 后四舍五入。参考实现只写公式，不调用被测代码。对 8 位结果的比较（现有的 `*_agree_between_8_and_16_bits`）只说明 16 位路径与 8 位路径一致，不能用来证明 16 位精度。

### 6.2 输入样本

种子图的每个样本都满足 `lo ≠ hi`，并覆盖 0、1、254、255、256、32767、32768、65279、65280、65534、65535 这些边界值。现有的混合模式测试把高字节平面同时当低字节平面用（`test_blend.cpp:337-340`），只覆盖 256 个 8 位可表示的值，要补上低字节不同的输入。

### 6.3 色带测试

4096 像素宽的横向渐变，16 位值从 0x2000 到 0x2FFF，每像素加 1，即 4096 个不同的 16 位值只占 16 个高字节。被测算子之后再做一次色阶把这段拉满（输入黑 0x2000、白 0x2FFF），数输出里不同值的个数，与对 float64 参考做同样处理的结果比较。16 位路径应保住参考级数的 90 % 以上，8 位路径最多 17 级。这个测试用来发现输入只读高字节的算子，即使它的公式在 8 位可表示的值上完全正确。

### 6.4 独立解码与报告

导出与往返的验收由独立的解码器读文件：PNG 用 `tools/deep-check.py` 自带的解码，PSD 用 psd-tools，TIFF 与 PNM 用 Pillow。逐项读取文件头的位深、ICC 与通道样本，与导出报告的 `preserved`、`degraded` 两栏和用户申请的值逐项比较；报告说保留 16 位而文件是 8 位，或文件降位而报告为空，都算失败。

### 6.5 链路的端到端误差

相邻两步的声明相容，不保证整条链的累积误差在界内。多层合成、连续滤镜、反复重采样各自需要整链的验收，预算按整链给出，用 float64 参考链对照：

| 链 | 构造 | 预算（RGB16，相对 float64 参考链） |
|---|---|---|
| N 层合成 | 16 层，混合模式轮换，不透明度 0.7，各带 8 位蒙版 | 最大 ≤ 8 LSB16 |
| k 个连续滤镜 | 高斯模糊、USM 锐化、曲线、色阶各一次，重复 3 轮 | 最大 ≤ 16 LSB16，色带测试保住 ≥ 90 % 级数 |
| m 次重采样往返 | 缩小到 50 % 再放大回原尺寸，5 次 | 均方根 ≤ 64 LSB16，与参考链比，不与原图比 |
| 编辑后导出 | 上述三条链之后导出 16 位 PNG 与 PSD，独立解码 | 与 Worker 内的结果逐位相等 |

预算是提案值，第一次实测后按结果和 Photoshop 的同链对照修订。8 位文档用同样的链，预算按 LSB8 给出。

M452 第一次实测了前两条链，参考链全程 float64、不取整：

| 链 | 实际构造 | 预算 | 实测 | 测试 |
|---|---|---|---|---|
| N 层合成 | 16 层 `lo ≠ hi` 噪声，正常、正片叠底、滤色、变暗、变亮、差值轮换，不透明度 0.7，各带 8 位渐变蒙版，合并图层 | 最大 ≤ 8 LSB16 | 最大 0.511，均方根 0.289 | `precision_chain_sixteen_masked_layers_composite_stays_in_budget` |
| k 个连续滤镜 | 色阶（γ 1.3）→ 高斯模糊 r2.5 → 带控制点的曲线，重复 3 轮，4096 级的 16 位渐变 | 最大 ≤ 16 LSB16，级数 ≥ 90 % | 最大 2.672，均方根 0.447；中间一行 1987 级，参考链也是 1987 级（100 %） | `precision_chain_levels_blur_curves_three_rounds_stays_in_budget` |

误差主要来自每一步写回时取整到 16 位，再被后面的色阶与曲线放大（斜率最大约 1.6），三轮累积到 2.7 LSB16。链里换成 USM 锐化时这一步是 8 位（已声明），整链误差回到约 256 LSB16 的量级，预算不适用，等 U16。重采样往返一条链没有做。

M454 实测了导出链本身（合成 → 缩放 → 垫底 → 转为 sRGB → 编码，§3.16）：中间全程 Float32，只在编码前取整一次，七种组合对 float64 参考最大 0.507 LSB16。M456 把重采样的累加改为 Float64（Float32 累加在低透明度处相消，单像素到 1.000 LSB16），隐含的白底移到转换之前，六种 16 位格式逐样本都在 0.51 以内。第一版在每一段之后都取整到 UInt16，单段都在 0.51 以内，串起来以后转换把前一段的取整误差放大，垫底再转换最大 3.95 LSB16；这和上面滤镜链的现象相同，所以导出链改为段间传 Float32。“编辑后导出”一行仍未做：它要先跑上面三条链。

### 6.6 矩阵与代码同步

op 的声明在 `op_precision.cpp`，§3.14 由它生成。`op_precision_declares_every_registered_op` 检查每个登记的 op 恰有一条声明、写像素与写蒙版的 op 在 8 位和 16 位文档里都能选出一条路径、读高字节或 `lo := hi` 的路径都写了损失、`verified_by` 指向的测试存在；`bun run check` 检查 §3.14 是最新的。新增或修改写像素的 op 时，同一提交改声明并重新生成。导出管线与滤镜堆栈的建链检查（PC4、PC5）还没有做，合成与导出的行仍手写在 §3.8–§3.11。

### 6.7 精度契约选路，而不是处处最高精度

契约的用途是让系统选对计算路径，不是在每一步都用最高精度而付出性能。8 位文档的填充、调整与合成继续走 8 位查找表与 8 位瓦片，这是正确的选择：输入与输出都是 8 位，8 位查表的误差 ≤ 0.5 LSB8，已经在 8 位文档的预算以内，而 Float32 路径在 4096² 上要慢一倍以上（M441 的整幅填充 14.3 → 26.7 ms）。同一个 `adjust.apply` 在 16 位文档里选 Float32 路径，因为 8 位查表的误差（±1.5 LSB8，即约 ±390 LSB16）超出了 16 位的预算。选路发生在构造执行计划时，按输入与输出的精度描述和误差预算决定一次，逐像素的循环里没有额外判断。
