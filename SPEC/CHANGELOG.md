# 变更记录

## v1.3.3（2026-12-06）：精度契约与高位深的分维验收

依据：用户对 16 位能力的三条要求。第一，能打开、存储、保存 16 位文档，不能当作完整的原生 16 位图像处理；与 Photoshop 对标要分别验证存储精度、算子精度、中间计算精度、混合与合成精度和最终导出精度，并为每个算子列出存储精度与计算精度。第二，L0–L4 不是一条阶梯而是五个独立的能力维度（16 位 PNG 无损往返与某个滤镜按 8 位计算可以同时成立）；数据位深、计算精度、数值误差、色彩准确性、往返保真性五个概念严格分开；Float32 与 Float64 的中间精度不违背 16 位目标，要保证的是整条处理链没有未声明的精度损失。第三，把这件事推广为统一媒体内核的精度契约：精度成为类型描述的一部分，建链时检查相邻声明，并遵守六条实施边界（单一事实来源、零热路径负担、预览与最终输出分开、声明与验证分开、第三方库经适配层、媒体类型隔离）；相邻相容不保证累积误差，所以另设整链验收；契约的目的是选对计算路径，而不是处处最高精度。

### 新增
- SPEC-12 1.3.1：§11 精度契约与能力声明。五个概念的定义；八条顶层要求（没有未声明的精度损失，损失须告知用户或写进报告，声明与验证分开，能力按维度与行声明而不按等级，浮点中间精度按输出误差判定，预览与提交分开，矩阵只有一个事实来源，整链预算）；五个维度与条款位置的对照；P-1 至 P-6 六项验收。
- SPEC-03 1.3.1：§11.1 L0 高位深数据存储四条（图层、蒙版与通道、效果与智能对象源、缓冲区描述），§11.2 L1 编辑范围与数据完整性四条（写入掩码、只搬运像素的 op、页面像素载荷、改变尺寸的 op）。
- SPEC-05 1.3.1：§11.1 L2 原生高位深算子五条（登记表里的精度声明，对 float64 参考逐点 ≤ 2 LSB16、邻域与重采样 ≤ 4 LSB16，色带测试保住 ≥ 90 % 级数，8 位运行时告知用户，构造执行计划时选路），§11.2 L3 合成五条（低字节不同的输入 ≤ 2 LSB16，8 位出口四舍五入，预览与提交分开，16 层合成 ≤ 8 LSB16，连续滤镜与重采样的整链预算）。
- SPEC-04 1.3.1：§11 高位深颜色处理与色彩准确性五条（16 位颜色转换 ≤ 2 LSB16，模式转换的舍入，8 位出口规则，色彩准确性按 ΔE 或显示码值单独记录，回执与逐通道登记一致）。
- SPEC-10 1.3.2：§11 高位深文件的导入、导出与往返保真六条（按通道类别登记读写位深，打开时的降位写进报告，16 位往返逐位相等，报告理由与事实一致，每条另存路径都显示报告，编辑后的导出与 Worker 内结果一致）。
- ARCH-EDIT-001 1.3.3：ADR-013 精度契约；§11.8 六个领域管理的精度（图像、视频、动画与特效、矢量、音频、GPU 通用计算）、算子声明与建链检查、选路的例子、六条实施边界；§9 加一条检查项。
- 编辑器 `docs/precision.md`（新）：五个概念，五个维度各自的验收方法、容差、读取方、现状与缺口，覆盖 op 表全部 140 个 op、CPU 与 GPU 合成、颜色转换、导入与导出的精度能力矩阵（存储、输入、计算、中间、输出、低字节、相对 float64 的误差、是否声明、证据），按“先未声明、后已声明但损失大”排序的缺口清单，声明审计，验收方法与整链预算。矩阵是手工基线，由 PC1、PC2 之后的生成结果取代。
- 编辑器 `docs/media-kernel.md`：§7.2 的 `BufferDesc` 加 `precision`；新增 §7.6 精度描述与算子精度声明（公共基类加媒体扩展、每条路径的八个声明字段、建链检查的三条规则、选路、预览与提交、第三方库、暂不做、P1–P6 验收）；§10 加 PC1–PC7，MK5 加 `PrecisionDesc`。全部是提案。

### 更新
- README 的版本行改为 ARCH-EDIT-001 v1.3.3；规范索引加 v1.3.3 一节；规格包 `AGENTS.md` 加一条精度契约的规则。
- 编辑器 `AGENTS.md` 引用的 ARCH-EDIT-001 版本改为 v1.3.3，约定加一条：改写像素、合成、颜色转换或导入导出的代码，同一提交更新 `docs/precision.md` 的对应行。
- 编辑器 README 两种语言：缺项之后加一段，写明 16 位文档哪些部分是 16 位、哪些仍是 8 位；“合并到 HDR Pro”写明是曝光融合、输出 8 位。`docs/native.md` §6.64 的几何、16 位合成与代价三处，以及 §10 的一句，补上修整与显示全部、向下合并、8 位出口截断与 TIFF 的情况。

### 与现行代码的核对
以下各条由本次在 main `35c8d68a` 上读代码核对，没有实测，详见 `docs/precision.md` §3。
- 证实：16 位填充、清除、渐变、调整、通过拷贝、合并图层、盖印与灰度转换从两张平面读入，在 Float32 上计算，写回 16 位（`native/src/operators/composite/raster_ops.cpp` 300、364、423 行，`native/src/operators/adjust/adjust.cpp` 971 行，`native/src/operators/paint/gradient.cpp` 173–176 行，`native/src/document/ops/layer_merge_ops.cpp` 26–73 行）。
- 证实：移动、画布大小、裁剪与旋转 90° 在低字节平面上重放，16 位值逐位搬运（`native/src/document/ops/deep_ops.cpp` 346–356 行）。
- 发现：其余 49 个写图层像素的 op 只读高字节、按 8 位计算，改动过的样本 `lo := hi`，没有任何告知。
- 发现：修整与显示全部只搬运像素，却因栅格尺寸改变而整张 `lo := hi`（`deep_ops.cpp` 560–563 行），图像大小、任意角度旋转与透视裁剪同样整个文档降为 8 位有效。
- 发现：向下合并在高字节上按 8 位混合（`layer_merge_ops.cpp` 225 行），与合并图层的 16 位路径不同。
- 发现：调整里渐变映射的亮度、色彩平衡与照片滤镜保留明度时的亮度、替换颜色的选色距离仍取 8 位输入（`adjust.cpp` 412–423、486–493、507–510、532 行）。
- 发现：8 位合成路径只读高字节，即截断而不是四舍五入，显示、缩略图与全部 8 位导出都经过它（`native/src/operators/composite/composite.cpp` 395 行）。
- 发现：16 位 TIFF 只取高字节并打开为 8 位文档，不报告（`native/src/assets/codecs/tiff_read.cpp` 341–345 行）；TIFF 导出永远 8 位，报告理由写成“格式只能存 8 位”。
- 发现：16 位 PSD 的蒙版与 Alpha 通道读成 8 位、写回 `v · 257`，不报告（`native/src/assets/psd/psd_read.cpp` 192–200、497–498 行）；蒙版、Alpha 通道、选区与效果栅格在 16 位文档里都是 8 位。
- 发现：页面内拷贝粘贴经页面读回高字节，粘贴出的新图层是 8 位（`apps/editor-ui/src/actions/layers/clipboard.ts` 20 行）；Photoshop PDF 由页面拼装，内含 JPEG 的降位报告不显示。
- 发现：混合模式对 float64 参考的 16 位测试把高字节平面同时当低字节平面用，只覆盖 8 位可表示的输入（`native/tests/operators/composite/test_blend.cpp` 337–340 行）；没有一个算子对 float64 参考按 LSB16 检查。
- 证实：没有 32 位或浮点文档模式，菜单项始终禁用，PSD 与 TIFF 读取器拒绝 32 位；合并到 HDR Pro 是输出 8 位的曝光融合。

### 未改动
- 代码不改。界面字符串的修改（Info 面板在 16 位文档里仍写 8-bit，另存说明不写位深等）列在 `docs/precision.md` §5.2，留给后续里程碑。
- 编辑器 `docs/protocol.md` 不改。回执的精度警告、读回回复的 `precision` 字段都是提案，按 ADR-006 评审后才写进协议。

## v1.3.2（2026-12-06）：提交与回执的原子性、有理时间的依据

依据：用户对媒体内核基础的技术分析。分析把基础归结为四个问题：状态归谁所有（ADR-012），资源怎样唯一引用（资产身份），媒体怎样共享时间与数据表示（有理时间与缓冲区描述），操作怎样执行、重试与安全恢复（幂等与持久回执）。关于持久回执，分析强调，如果 Worker 崩溃时文档改动已经持久而请求回执还没有，重试仍会把编辑做两次，所以设计要解决的是提交与回执持久化之间的原子性和崩溃后恢复的一致性，而不只是把内存里的 256 条回执写到盘上。关于时间，分析指出视频帧、音频采样、动画关键帧和图像序列无法在浮点秒上精确同步，这是统一图像、剪辑、合成与矢量各类内核的前提。

### 新增
- ARCH-EDIT-001 1.3.2：§11.7 四个基础问题与 ADR-012、资产身份、有理时间与缓冲区描述、幂等与持久回执的对应表，以及有理时间的依据（double 逐帧累加一小时 29.97 帧每秒的帧长，107893 帧中 47121 帧求错帧号，float32 误差 2.7 秒，丢帧时间码只是显示格式）。
- SPEC-06 1.3.1：§10.4 提交与回执的原子性七条要求（回执与改动同一条记录、一次同步，回复在提交点之后，结果不明时截回而不记为拒绝，检查点带回执窗口，拒绝单独记录的理由，在途重复与载荷冲突，恢复改名先留记录），§10.5 三项验收。
- SPEC-10 1.3.1：§10.5 提交点、日志记录的长度与校验和、目录同步、多文件步骤先记录后补完、发布构建不含故障注入，§10.6 四项验收，把 §6 第一条“在 commit 每个 I/O 阶段强制杀死 Worker”落成逐个杀死点的故障注入测试。
- 编辑器 `docs/media-kernel.md` §4.4（提交与回执的原子性：现行写入顺序、七处发现、不变式、拒绝的处理、崩溃窗口表、残尾与中段损坏、在途表与载荷摘要、恢复别名与前滚、跨文档作业、故障注入），§6.2 为什么不用浮点秒，§6.4 一套类型服务六种数据，§6.5 领域边界的换算规则。实施清单加 MK12（日志分帧）、MK13（故障注入）、MK14（持久化修正），MK2、MK3 的验收加入崩溃窗口与载荷冲突。

### 更新
- 规范索引加 v1.3.2 一节。README 与编辑器 `AGENTS.md` 引用的 ARCH-EDIT-001 版本改为 v1.3.2。

### 与现行代码的核对
以下各条由本次在 main `d12580ca` 上读代码核对，没有实测，详见 media-kernel.md §4.4.1。
- 证实：代码里没有任何一处在提交记录同步之前发布版本或发出回复。提交先同步瓦片包（`native/src/assets/store/journal.cpp` 174–191 行），再同步 WAL（109–125 行），之后才发布（`native/src/document/kernel/kernel_history.cpp` 134–178 行）和回复。
- 发现：WAL 同步失败时记录没有截回（`journal.cpp` 121–124 行），恢复会重放一条回复为失败的编辑。
- 发现：发布之后组装回复可能抛异常（`native/src/worker/methods/edit.cpp` 66–89 行），改动已生效而回复是错误码，JSON 异常时还被记进回执缓存。
- 发现：新建、删除与改名日志文件后不同步目录，截断后不同步文件（`journal.cpp` 93 行、205–234 行），只影响系统崩溃。
- 发现：WAL 只靠换行与 JSON 解析分帧（`journal.cpp` 109–125 行，`native/src/document/kernel/recovery.cpp` 116–130 行），中段损坏与残尾分不开，恢复会截掉损坏点之后的完好记录。
- 发现：每次提交只做普通 `fsync`，同步级别从未设为设备级（`native/include/editor/assets/store/journal.hpp` 65 行），macOS 断电可能丢失已确认的提交。回执与改动同记录以后，编辑恰好生效一次不受影响。
- 发现：压缩的临时文件崩溃后无人清理（`journal.cpp` 146–147 行），恢复的两次改名之间没有记录（211–222 行）。
- 证实：检查点压缩已经是“临时文件、`F_FULLFSYNC`、改名、同步目录”，WAL 先于包改名，两次改名之间崩溃仍可恢复，已有测试覆盖。

### 未改动
- 编辑器 `docs/protocol.md` 不改。§4.4 的字段、错误码 `IDEMPOTENCY_CONFLICT` 与分帧格式都是提案，按 ADR-006 评审后才写进协议。
- 代码不改。七处发现按实施清单的 MK3、MK12、MK14 处理。

## v1.3.1（2026-12-06）：状态所有权与作用域

依据：2026-12-06 的审计对账（编辑器 `docs/audit/2026-12-06_audit-reconciliation.md`，main `f0e62796`）找到三处状态串扰：操控变形的网格缓存是模块级变量且只按图层 id 区分（N1），校样色域缓存是函数内静态量（N3），历史上限是可变静态字段（N6）。用户要求把它们的共同原因，即状态的所有者、作用域和寿命没有约束，作为媒体内核架构的统一规则处理，而不只是逐个修变量。

### 新增
- ARCH-EDIT-001 1.3.1：ADR-012（状态所有权与作用域）。七种具名上下文（Application、Workspace、Document、按“文档 id + 图层 id + 版本”做键的图层缓存、Tool Session、Render、Test）与六条规则；执行方式是页面模块级可变状态与 Worker 可变静态量两项只减不增的门禁，迁移先做 N1、N3、N6。
- ARCH-EDIT-001 §11.6：指向编辑器 `docs/media-kernel.md`，即 §11.4 阶段 1 的设计（六个组件对应到现有代码、最小契约、暂不做的部分、图像阶段验收、实施清单），并记下 §11.3 字段名与代码的四处不一致，留待下次修订。
- ARCH-EDIT-001 §9 加一条检查项（ADR-012）。
- 编辑器 `AGENTS.md` 的约定加一条：可变状态属于具名上下文，模块作用域只放不可变数据。
- 规格包 `AGENTS.md` 加同一条规则（ADR-012）。

### 更新
- 编辑器 `AGENTS.md` 引用的 ARCH-EDIT-001 版本由 v1.2.2 改为 v1.3.1。

## v1.3.0（2026-12-06）：系统审查报告（PSDo）承接

依据：2026-12-06 交付的系统审查报告（《Prism 系统审查与多媒体内核规划》机器可读版），即本目录的 `PSDo_系统审查报告_机器可读版.zip`（SHA-256 `bcce5c5fd591fcba…`，4,849,027 字节），工作区解压副本在 `archive/2026-12-06_psdo-review/`。报告审查的是编辑器 main `419a77f3`，同级对照项目是 PhotoCraft（专审主线 `26ea14b7`，配对实验 `f70dc2b6`）。前七章沿用此前各轮的固定版本与配对数据；第 8 章（多媒体内核）、第 9 章（第三方库）和第 10 章（C++23）是本轮新增，其中第 9、10 章含 12 月 6 日的实测（解压对照在 Intel Xeon Platinum 8573C 上，原生构建在 Debian 13 x86_64、GCC 14.2 上）。报告给出 22 项任务（P0 四项、P1 九项、P2 七项、P3 两项），并建议把 T21 从 P3 提到 P1。

本版只承接报告，不改实现。凡写“审查观测”的，是报告在 `419a77f3` 上实际运行或读代码得到的结果；凡写“要求”“验收”的，是报告的建议经本规格包采纳后的条款。报告的任务号写作“审查报告 Tnn”，因为 ARCH-EDIT-001 §7 已有一套兼容测试编号 T01–T15。

### 新增
- ARCH-EDIT-001 1.3.0：ADR-009（共享媒体内核从图像编辑器起步，产品方向已确定；领域对象留在各自领域）、ADR-010（发布构建保持 C++17，另设 C++23 验证构建；CMake 最低版本按 3.24 记）、ADR-011（第三方实现只替换有边界的一段；对象身份、事务、缓存所有权和专有格式契约留在 Prism）。
- ARCH-EDIT-001 §11：四个领域的对象边界、分层结构图、六个提议组件（资产目录、命令与版本、依赖与失效、时间与格式、作业与预算、适配与 Agent 协议，每个分列现状、设计、边界、验收）、五个拟议接口、四个阶段和第一份跨域夹具。全部标为提议。
- ARCH-EDIT-001 §12：C++23 构建矩阵（只有 Linux x86_64 实测，其余缺测）、标准库特性的用途与条件、切换默认标准的四步、CMake 最低版本。
- ARCH-EDIT-001 §13：已复用的第三方实现、12 个候选库及其阶段（当前优先验证、先作质量对照、实测瓶颈后试验、进入相应媒体域后接入）、libdeflate 解压实测、真实工作流获益的判断方法。
- 11 份 SPEC 各新增“§10 审查承接”，结构统一为审查观测、要求、补充验收；主题与审查任务的对应见 [规范索引](specs/README.md) 的 v1.3.0 一节。
- README 的 v1.3.0 说明与资料来源一行，指向本目录的 zip 和工作区解压副本。zip 留在 `SPEC/` 作为 v1.3.0 的依据。

### 更新
- SPEC-01 1.1.0：对象身份与显示代数分开。原因是撤销产生的新 generation 让 PSD 写出器跳过外链对象的 SoLE 源块（审查报告 §3.4、T03），而且增加路径文字会改写未编辑文字层的 TySh（§5.4、T07）。
- SPEC-02 1.1.0：撤销恢复完整对象身份，跨文档作业逐步回执与补偿。原因是撤销只恢复了像素（T03），而多文档作业没有部分完成的定义（§4.3、T21）。
- SPEC-03 1.3.0：16 位写入只改写入掩码内的样本，冷瓦片换出与空间索引只在给定条件下启动。原因是高低字节按瓦片协调，单点填充改动了同瓦片 65,535 个区域外样本（§3.3、T02）；T13、T20 是有条件的任务。
- SPEC-04 1.3.0：导出回执写实际位深与 ICC，降位在写入前告知，印前原墨有条件生效。原因是 16 位 PNG 在缩放、铺底或颜色转换后输出 8 位而降级列表为空（§3.3、T08）；印前（T14）尚不是目标客群。
- SPEC-05 1.3.0：算子声明写入掩码，形状边缘从几何计算，剪贴与调整合成三路比对。原因是三层椭圆与剪贴调整样本超差（§3.2、T05、T06）。
- SPEC-06 1.3.0：请求标识的回执随日志持久化。原因是报告要求断线重试不重复执行（§2.2），而代码中的回执缓存只在 Worker 进程内（见下文核对）。
- SPEC-09 1.3.0：对外 Agent 编辑接口暂缓，入口保留（见下文暂缓）。
- SPEC-10 1.3.0：覆盖原稿前预检，取消零写入，日志恢复对象身份。原因是页面先写文件、标记已保存，最后才显示兼容性报告（§3.5、T01）。
- SPEC-11 1.2.0：首版插件与批处理契约的启动条件（T19）。
- SPEC-12 1.3.0：逐文件交付门禁、默认门禁反映失败与缺测、同机基线、重算与缩略图分列，以及有条件专项验收表。原因是总数门槛允许进步抵消退步，默认门禁在第七步失败（§3.1、§5.3、T04、T09、T12）。
- SPEC-13 1.3.0：CMake 最低 3.24，C++23 验证构建逐平台登记，Windows 的启动条件（§10.3、§10.4、T17）。
- ARCH-EDIT-001 §6.1 的“核心内核”和“文本/色彩/编解码”两行改为现状；§8 注明多媒体阶段与 G 阶段并行；§9 加五条检查项；§10 加引用 [14]。
- 规范索引加 v1.3.0 一节；“时间轴专业行为”一行指向 ARCH-EDIT-001 §11.2。规格包 `AGENTS.md` 加 C++23 与第三方库规则，以及审查报告的引用写法。

### 暂缓（用户规则）
- 审查报告 T10（版本化的原生 Agent 编辑接口，P1）按用户规则暂缓：“OS 的 agent 接口目前没有完全暴露，可以先暂时搁置（保留入口）”。`/agent/*` 入口保留并继续返回 501，不得删除，也不算已交付能力（SPEC-09 §10）。它依赖的内部机制（SPEC-06 §10 的持久回执、SPEC-02 §10 的作业回执）照常推进。T21 的设计文档可以现在写，跨域原型与 T19 要等 T10 恢复。

### 与现行代码和规范的核对
以下各条由本次承接在 `419a77f3` 上读代码核对，没有实测。
- 证实：PSD 源块复用比较 `layer.generation`（`native/src/document/psd/psd_document.cpp` 462–512 行）；`reconcile_low` 按瓦片把高字节复制为低字节（`native/src/document/ops/deep_ops.cpp` 482–515 行）；保存顺序是 `saveAsset`、`markSaved`、`showCompat`（`apps/editor-ui/src/actions/document/files.ts`）；`/agent/*` 返回 501（`apps/editor-backend/core/backend.ts`）；CMake 声明 3.20 而使用 `LINK_LIBRARY`（`native/CMakeLists.txt`）。
- 补充：报告说开放对外路由还要解决断线重试的重复执行，这低估了现状。Worker 已按 `idempotency_key` 返回已记录的回执，页面以 `transaction_id` 作为提交的键（编辑器 `docs/protocol.md` §0.3）；缺的只是跨 Worker 重启的回执（缓存最多 256 条，只在进程内）和按请求查询状态。
- 补充：报告建议加入按职责的依赖检查。`tools/check-layers.ts` 与原生层检查目标已经检查页面、后端核心和原生库的依赖方向，所以只把“构造违反层边界的反例”列为验收（SPEC-12 §10）。
- 补充：`tools/check.ts` 第 11 步（PSD oracle）在缺 `psd_tools` 时以“optional”跳过且不计入跳过数，最后仍报“all 11 steps passed”，与编辑器 `AGENTS.md` 的“被跳过的检查算失败”相矛盾。这正是 T09 要修的情况。
- 更正：报告把 Fontconfig 列为既有复用，那是 Linux 构建的情况；macOS 构建用 CoreText 发现字体（ARCH-EDIT-001 §13.1）。zlib 是可选依赖，缺失时 `inflate_exact` 是返回失败的桩。
- 注意：`inflate_exact` 除 `tiff_read.cpp` 外还有调用方 `psd_filter_effects.cpp`，libdeflate 试验须替换 TIFF 的调用点而不是函数本身（ARCH-EDIT-001 §13.3）。
- 注意：报告把 T10 列为 T21 原型的前置，而 T10 按用户规则暂缓，所以 T21 的原型阶段被阻塞（ARCH-EDIT-001 §11.4）。
- 规格包之外的过时项（本版不改）：编辑器 `AGENTS.md` 仍写 ARCH-EDIT-001 v1.2.2 与“PSD（PSB read only）”，编辑器 `docs/native.md` 写“CMake ≥ 3.20”。

### 未改动
- SPEC-07、SPEC-08、PLATFORM-BASELINE、PLATFORM-ADAPTATION、`kernel-contract/`。新增要求都是产品逻辑（局限类别 L0），并写成对已有 MUST 的细化，MUST 编号和条数不变，所以 PLATFORM-ADAPTATION 的 66 条判定与计数不受影响。§11.3 的拟议接口尚未进入契约，进入前按 ADR-006 评审 Schema。
- 派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0，没有重新生成；ADR-009–011 与各 SPEC 的 §10 都不在其中。

## v1.2.6（2026-11-22）：上游更新差分（11-22）

依据：内网源码 main 11-22 拉取（libacde `3515cfb`、acdes `231da8d`、acdev `7b091c1`、dopame `8296bef9`、acde-RFC `3bbf237`），与 v1.2.3–v1.2.5 所依据的 libacde `666d8f0`、acdes `4292c9b`、acdev `ba6efaa`、dopame `0559a88b` 逐提交做差分（工作区 `docs/platform/差分分析_2026-11-22.md`；488 个非合并提交）。运行时库有变化，本机重建的二进制（SHA256 `85000751…f537`）与之前的不同，四个实验工程已全部重跑：功能结论逐项相同，数值都在原波动内，旧结果已删除。基线仍只描述上游 main；工作区的修复只作备注。

### 新增
- PLATFORM-BASELINE 2.4.0：**G36**（系统总管接纳会话进程只核对 uid、logind 会话、程序路径，同一用户的原生进程可能冒充会话、自己批准系统操作；源码推断，待实机验证）；PC-IPC-08（管家通道，2.4.0 起发往每个对端的帧排队上限 256 帧 / 8 MiB）；§2 第 5 条列出 3P 可见的新行为：`apps.open` 的 `size` / `outerSize`、经管家的调用不得含中间 `undefined`、`sensitive` 只给系统包、编辑器窗口对 Agent 是 `normal` 档（直接放行、不打污点）、按键可能被即将显示的键盘面板压住最多 2 秒、电源默认不做空闲动作、`QuotaExceededError` 子类。

### 更新
- PLATFORM-BASELINE 2.4.0：
  - G17：根因未修；`waiting.answer` 对系统总管的确认只能拒绝（“允许”须在 acdes 确认页上点），assistant 转发面扩大（`systemAgent.*`、`frontends.*`）。
  - G29 不变（批准表 `decide: auto`）；G30 收窄（要 `dev-debug`）；G31 移到 acdes 的 `manager.node`；**G32 已消失**（编号保留）；G26 部分修复（acdes 也按区间收包，但区间仍只有 1）；G8 改写（libacde、acdes 精确钉直接依赖，`ash` 风险消除，仍不留锁文件）。
  - PC-IPC-09 改为 acdes 只给后台窗口；PC-SEC-06 加保管进程与确认页；PC-DST-01；§1 来源提交；全部实测区间按新二进制。
  - 工作区备注：G12、PC-FS-06、G24 注明 `ps/m8-io`（libacde `d88cdb3` 的 `crypto.subtle.digest`、`46d8860` 的按需读 Blob 请求体，PR libacde #2，未进上游）。
- PLATFORM-ADAPTATION 1.3.0：SPEC-08 M3（不调 `systemAgent.*`、`frontends.*`、`plugins.*`、`waiting.*`）、SPEC-08 M5（`undefined` 规则；编辑器窗口对 Agent 开放，不声称平台保护）、SPEC-11 M5（原生进程不 exec 系统程序，G36）、F15（`apps.open` 开独立窗口）、F17（G26）。
- ARCH-EDIT-001 1.2.6：ADR-002 补“绝不调 `waiting.*`、`systemAgent.*`、`frontends.*`、`plugins.*`”；[13] 版本与提交；平台约束表与 T05、T12 的实测数字；`agentrt` 已删除。
- SPEC-08 1.2.2：§9 加 `acde:` 调用不含 `undefined`、编辑器窗口对 Agent 开放；G17 描述更新。
- SPEC-10 1.2.1：§9 加多窗口做法（`apps.open {newWindow, size}`，宿主未验证）。
- SPEC-11 1.1.1：§9 加“原生 Worker 与插件进程不得 exec 系统程序”（G36）。
- SPEC-13 1.2.1：§9 加契约级别（区间收包，实际仍只收 1）。
- SPEC-03、SPEC-05、SPEC-06、SPEC-07 1.2.3：§9 实测数字换成新二进制的结果。SPEC-07 另加工作区备注（O10/O11 未进上游）和编辑器实测（分块资产数据面：193 MiB PNG 按 25 × 8 MiB 逐块哈希上传 326 ms）；SPEC-03 另加编辑器实测（GPU 驻留跟随视口与 LOD、按页预算：8K PNG 376 MB，16K + 两个 8K 图层 442 MB）。都标明是工作区 / 编辑器的测量，不是平台事实。

### 未改动
- 条款判定的状态（✅/🛠/⛔/❓ 计数）、SPEC-01、02、04、09、12 正文；G1–G7、G9–G11、G13–G16、G18–G20、G22–G25、G27、G28、G33–G35；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2.5（2026-11-21）：输入到上屏延迟的分段实测

依据：工作区 `experiments/latency-probe/`（WebGPU 画布探针，Metal `addPresentedHandler` 取真实上屏时刻，`sample` 火焰图），详细数据与方法见工作区 `docs/os/input-latency.md`。修复在 `ps/os-perf`（libacde `d0ce00b`、acdev `1240455`），**没有进上游**；本基线仍描述上游 main。

### 更正
- PLATFORM-BASELINE 2.3.1：PC-PRC-07、G25 的“rAF 至少约 2 帧延迟”是黑盒结论，分段后实为：WindowServer 固有两帧（约 32 ms）+ 运行时多排的一帧（出帧定时器 0.9 周期比 60 Hz 快、3 个 drawable 的合成队列一直满）+ 输入等下一帧的半帧；最新输入 → 上屏 p50 61 ms。注明工作区修复后 44.5 ms。G25 的影响列加 SPEC-12（延迟预算）。
- ARCH-EDIT-001 1.2.5、PLATFORM-ADAPTATION 只更新所引用的基线版本，条款不变。

## v1.2.4（2026-11-21）：编辑器开发中发现的平台缺陷

依据：编辑器（工作区 `editor/`）在 main 运行时上开发时的剖析与修复（工作区 `docs/os/`）。修复在工作区 `os/` 的本地分支 `ps/os-perf`，**没有进上游**；本基线仍描述上游 main，修复情况只作备注。

### 更正
- PC-INP-01：`pressure` 按下时 0.5、否则 0，是鼠标的标准值；以前写成“固定 0.5”有误（libacde `js/dom/src/dom/input.ts:88`）。

### 新增
- PLATFORM-BASELINE 2.3.0：G33（排队的 pointermove 被覆盖，指针锁定的位移丢失）、G34（`acdev dev` 在 `public/` 有文件时无限重建，macOS）、G35（vello 每个画过的渲染器常驻 165 MiB 中间缓冲）；PC-PRC-04 补充编辑器空闲内存的实测；G4、G22、PC-INP-04 注明工作区已修的部分。
- PLATFORM-ADAPTATION 1.2.0：SPEC-03 M4 的适配补充“空闲时不要无条件重画”（否则 G35 的修复不生效）。

## v1.2.3（2026-11-21）：上游更新差分（19:49）

依据：内网源码 main 19:49 拉取（libacde `666d8f0`、acdes `4292c9b`、acdev `ba6efaa`、dopame `0559a88b`、acde-RFC `3bbf237`），与 v1.2.2 所依据的提交逐个做差分（工作区 `docs/platform/差分分析.md`）。只有 acdes 的一个提交；libacde、acdev 没变，本机重建的二进制与实测所用的逐字节相同（SHA256 `196bfe78…`），实测数据不变。

### 更新
- PLATFORM-BASELINE 2.2.1：G8、PC-DST-01 补充 acdes 的构建政策：不留 `Cargo.lock`、依赖只写第一位、打包不带 `--locked`，同一提交的会话包随构建日期变化；`ash = "0"` 与 libacde wgpu-hal 的 `"0.38"` 在 ash 0.39 发布后会分叉。会话侧的验收结论因此要连同构建日期记录。
- PLATFORM-ADAPTATION 1.1.2、ARCH-EDIT-001 1.2.3：只更新依据版本与来源提交。

### 未改动
- 条款判定、ADR、SPEC-01–13 正文、实测数字；G17、G29–G32；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2.2（2026-11-21）：上游更新差分（18:17）

依据：内网源码 main 18:17 拉取（libacde `666d8f0`、acdes `d017ea7`、acdev `ba6efaa`、dopame `0559a88b`、acde-RFC `3bbf237`），与 v1.2.1 所依据的 libacde `1cb32a6`、acdes `f951e32`、acdev `8729c3b` 逐提交做差分（工作区 `docs/platform/差分分析.md`）。运行时库有变化，本机重新构建的二进制（SHA256 `196bfe78…`）与 v1.2.1 实测所用的不同，四个实验工程已全部重跑，旧结果已删除。

### 新增
- PLATFORM-BASELINE 2.2.0：PC-IPC-09（启动时交给页面的端口，`linePort`）。运行时已支持，但 acdes main 不发、宿主没有管家，第三方应用拿不到；它只走 JSON（单行 ≤262144 字节），不是数据通道，不改变 G2、G3、G7。

### 更新
- PC-CMP-01：MessagePort 一端关闭时，另一端收到 `close` 事件。
- PC-GFX-05：会话 GPU 路径提速（页面挂 fence 提交、合成器在 GPU 上等、一帧一次 vello、按绘制区域切块；上游实测，本机未验证）。G13 的限制不变。
- G8：上游 acdev main 落后于 libacde main，两者编不到一起；本机构建补了两处不改变行为的处理。
- G26：libacde 运行时与 SDK 已接受 `MIN_API_LEVEL..=API_LEVEL`（目前都是 1），acdes 管家仍要求完全相等。PLATFORM-ADAPTATION 1.1.1 的 F17 补充这一点；它的“依据”从过时的 2.0.0 更正为 2.2.0。
- 实测数据（PLATFORM-BASELINE §3；SPEC-03、SPEC-05、SPEC-06、SPEC-07 升到 1.2.2；ARCH-EDIT-001 1.2.2）：全部换成新二进制的结果。功能结论没有任何变化（RFC 一致性与内存上限的输出逐字节相同，`acde:capabilities` 仍缺失，Bun 请求体仍以 128 MiB 为限，WebSocket 消息仍 ≤4 MiB）。数值大多在原有波动范围内；明显变化的是 WebGL2 散射直方图（142–240 → 74–170 ms）和 headless rAF 间隔（p50 约 20.5 → 17.6–18.4 ms），原因未查明。WebGPU 计算 pass 2.9–4.6 ms（原 2.0–3.0 ms），区间有重叠，不作为结论。
- 更正：ARCH-EDIT-001 的 `acde:fs` 一行和平台能力表仍引用 0.1.2 的实测，改为 main。

### 未改动
- G17（libacde 服务宿主仍丢掉 `caller`）、G29–G32、ADR 与 SPEC-01–13 的条款；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2.1（2026-11-21）：上游更新差分

依据：内网源码 main 12:10 拉取（libacde `1cb32a6`、acdes `f951e32`、acdev `8729c3b`、dopame `0559a88b`、acde-RFC `3bbf237`），与 v1.2 所依据的 acdes `adb92bf`、acdev `7b27e09`、dopame `c0a12ab` 逐提交做差分（工作区 `docs/platform/差分分析.md`）。运行时库没有变化；acdev 只改了 `acdev vm`，重新构建的二进制与实测所用完全相同，所以实测数据和性能相关的条款都不变。

### 新增
- PLATFORM-BASELINE 2.1.0：PC-SEC-06（系统总管与会话总管）、PC-PRC-08（服务退避重启）；缺口 G29–G32。G29：声明 `store` 的应用能让系统总管以 root 静默安装官方包；G30–G32 是会话总管、系统总管与管家之间的连接问题。

### 更正与收紧
- G17 补全根因与调用链：管家转发时带 `caller`，libacde 服务宿主把它丢掉；dopame 的会话总管只按连接角色分级，所以 `waiting.answer` 还能批准系统总管只要点击确认的 root 操作；`desk.serve()` 可以被任何声明 `desk` 的应用替换。
- ADR-002、SPEC-08、SPEC-09、PLATFORM-ADAPTATION 1.1.0：编辑器**不声明** `desk`、`store`；声明 `assistant` 时只用对话类方法。

### 未改动
- 性能、图形、文件、IPC 相关的平台事实与条款；派生文件（Atlas、PDF、drawio、xlsx）仍是 v1.0。

## v1.2（2026-11-21）：规范化与适配矩阵

依据：内网源码 main（libacde `1cb32a6`、acdes `adb92bf`、acdev `7b27e09`、dopame `c0a12ab`、acde-RFC `3bbf237`）；**本机从源码构建的 main 运行时**上的实测（工作区 `build/`，`--profile dist`）；全量缺口扫查。只采用最新版本的实测，0.1.1、0.1.2 的结果已删除。

### 新增
- `architecture/PLATFORM-ADAPTATION.md`：66 条 MUST 的条款级适配矩阵（状态 ✅/🛠/⛔/❓，局限类别 L0–L6），以及被平台阻塞的产品功能 F1–F17。
- PLATFORM-BASELINE 2.0.0：能力目录 `PC-<域>-<nn>`；缺口编号规则（一经发布不重排）；新增 G15–G28；运行时版本与构建方式。
- ARCH-EDIT-001：测试项 T15（Backend 传输上限）；架构选项“模式 N（原生 Wayland 应用）”的评估。

### 更正
- **第三方应用可以使用桌面服务**：v1.1 写的是“服务只给桌面包”，实际上第三方不能**定义**服务，但只要在清单 `services` 中声明就能**使用**当前桌面的服务（ADR-002、§1.1、§1.2、SPEC-09）。同时发现服务不校验调用方（G17）。
- **`acde:capabilities` 在会话中同样不安装**（v1.1 只写了宿主）。
- Backend 在 Dopame OS 上由 **Bun** 运行：请求体上限 128 MiB；WebSocket 消息只到 4 MiB；Node 没有 WebSocket（G18，SPEC-06/07）。
- 实测数据全部换成 main 的（SPEC-03/05/06/07、ARCH §1.3 与 §7）。

### 未改动
- `kernel-contract/`；派生文件（Atlas、PDF、drawio、xlsx）仍然是 v1.0，见下文 v1.1 的“派生文件待同步”。

## v1.1（2026-11-21）：平台修订

依据：[PLATFORM-BASELINE](architecture/PLATFORM-BASELINE.md)，内容来自内网源码 main（libacde `1cb32a6`、acdes `adb92bf`、acdev `7b27e09`、dopame `c0a12ab`、acde-RFC `3bbf237`）、macOS 上 acdev 0.1.2 的实测与 acde-RFC 0.1 一致性结果。只采用当前可得的最新运行时的测试，旧版本测试已删除。

### 新增
- `architecture/PLATFORM-BASELINE.md`：平台能力基线，包括两种运行形态、能力矩阵、运行时版本和平台缺口 G1–G13。是平台事实的唯一来源。
- ARCH-EDIT-001 **ADR-007**：区分 Dopame OS 会话与开发机宿主窗口。
- ARCH-EDIT-001 **ADR-008 / 模式 W**：C++17 CPU 算子编成 WASM，在 Worker 中按瓦片转移并行。
- ARCH-EDIT-001 §7：新增 T11（数位板输入）、T12（Worker 与模式 W）、T13（运行时版本与形态），并给 T01–T10 加了状态列。
- 各 SPEC 新增“§9 平台约束（v1.1）”。
- PLATFORM-BASELINE §6：官方 acde-RFC 0.1 一致性结果；ARCH-EDIT-001 §7 新增 T14。

### 修改（设计方向）
- **ADR-001**：交互期 GPU 算子改为 WGSL，在页面 WebGPU 上执行；原生 Metal/D3D12/Vulkan 降为离线可选后端。原因：没有任何零拷贝途径能把原生 GPU 结果送进页面；而页面 WebGPU 已支持 compute、原子操作、`mapAsync`，实测 4096² pass 4.66 ms。
- **ADR-002**：Worker 由 Backend 的 `child_process` 拉起；服务、`ctx.inspect`、shell 模块只给桌面包，第三方编辑器不可用。
- **ADR-004**：平台没有共享内存、纹理导入和 slots 嵌入，“逐平台升级”改为依赖平台缺口；跨进程回传不用于每帧反馈。
- **ADR-005**：Spike 结论：没有原生组件清单字段，二进制放在 `public/`，按架构自行选择，由进程组回收。
- §2.1：取消 v1.0 讨论中的“slots 嵌入原生视口”（Dopame OS 上返回 501）；模式 B 只限第一方桌面发行。
- SPEC-05 MUST 3、4，新增 MUST 6；SPEC-06 MUST 5；SPEC-07 MUST 1、5；SPEC-08 MUST 4；SPEC-13 MUST 1、2、4。

### 修改（事实更正）
- 官方网页文档写 WebGL2“返回 null”，实际可用；`createImageBitmap`“不支持”，实际可用；WebGPU“只在 Linux”，实际 macOS 宿主也有（0.1.2 起）。
- `acde:launch` 不适合作为 Worker 通道：`start` 只接受已安装 `.desktop`、没有 stdio、宿主上返回 501；`embed` 在任何环境都返回 501。
- 指针没有数位板支持：`pressure` 固定 0.5，合并事件是空壳。

### 派生文件待同步
以下文件仍是 v1.0 内容，需要用生成脚本重出：

| 文件 | 过时内容 |
|---|---|
| `Dopame-Prism-Atlas.html` | 组件 P13 的说明“原生后端以 Metal、D3D12、Vulkan 为设计目标”（应改为 WebGPU/WGSL 为交互后端，原生 GPU 离线可选）；P17 的输出“WebGL2 预览画面”（应改为 WebGPU，回退 WebGL2）；内嵌的 SPEC 正文（尤其 SPEC-05 MUST 3、4、6，SPEC-07 MUST 1、5，SPEC-08 MUST 4，SPEC-13 MUST 1、2、4）；旧标准 STD-006 的“Vulkan/Metal/D3D12/CPU 统一执行计划” |
| `Dopame-Prism-Overview.pdf` | 涉及 GPU 后端（Metal/D3D12/Vulkan）与 WebGL2 视口的图示，以及模式 B 的适用范围（未逐页核对，重出时一并检查）；规范依赖关系不变 |
| `architecture/Dopame-Prism-Architecture.drawio` | 进程节点与 GPU 节点同上 |
| `indexes/Dopame-Prism-Relations.xlsx` | 「宿主接口基线」表的状态需要按 PLATFORM-BASELINE §3 改为会话 / 宿主两列 |

### 未改动
- `kernel-contract/`（C++/TS 契约与 Schema 不涉及平台假设）。
- SPEC-01、SPEC-02 的正文（只更新了 §8 的依据链接）。

## v1.0（2026-11-20）
初始规格包（ARCH-EDIT-001 v1.0，SPEC-01–13 v1.0.0）。
