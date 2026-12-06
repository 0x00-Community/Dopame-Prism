# Dopame-Prism 规格包

C++17 设计基线 · ARCH-EDIT-001 **v1.3.2** · 整理日期 2026-11-20 · 平台修订 2026-11-21–22 · 系统审查承接、状态所有权、回执原子性与时间依据 2026-12-06（见 [CHANGELOG](CHANGELOG.md)）

> **v1.1 说明**：Markdown 源文件（`architecture/*.md`、`specs/*.md`）已按平台源码与实测修订，平台事实统一记在 [PLATFORM-BASELINE](architecture/PLATFORM-BASELINE.md)。**派生文件尚未重新生成**，仍是 v1.0 内容：`Dopame-Prism-Atlas.html`、`Dopame-Prism-Overview.pdf`、`architecture/Dopame-Prism-Architecture.drawio`、`indexes/Dopame-Prism-Relations.xlsx`。具体过时之处见 CHANGELOG「派生文件待同步」。两者冲突时以 Markdown 为准。

> **v1.3.0 说明**：本版承接 2026-12-06 的系统审查报告（审查对象为编辑器 main `419a77f3`，同级对照项目为 PhotoCraft）。报告的机器可读版 `PSDo_系统审查报告_机器可读版.zip` 随规格包保存在本目录，是 v1.3.0 的依据，不随后续版本删除；工作区另有一份解压副本 `archive/2026-12-06_psdo-review/`（从 `README.md` 和 `manifest.json` 开始读，`report_flat.md` 是十章的纯文本）。架构层面的决定是 ARCH-EDIT-001 的 ADR-009–011 与 §11–§13，条款层面的承接是 11 份 SPEC 新增的“§10 审查承接”。报告在 `419a77f3` 上的观测与它的建议分开记载，引用时写作“审查报告 §x.y / Tnn”。派生文件仍未重新生成。

**先打开 [全量架构、组件与功能图](Dopame-Prism-Atlas.html)。** 点击“复用矩阵”中的一个方格，看到功能域、组件归属及其主要规范。点击“功能树”，可从 25 个域展开到每个原始 ID。HTML 的数据、图形和导航都在文件内，可下载到本地离线使用。

| 我想做什么 | 阅读入口 |
|---|---|
| 在评审会上讲清系统、组件和功能的关系 | [9 页架构图册](Dopame-Prism-Overview.pdf)。第 2 页看系统与 Agent，第 3–4 页看组件，第 5–6 页看完整复用矩阵，第 7 页看规范依赖 |
| 按真实功能走一遍 | [灰阶绘制](Dopame-Prism-Atlas.html#f/PS28-07-00760)、[生成候选](Dopame-Prism-Atlas.html#f/PS28-17-02088)、[PSB 大文件](Dopame-Prism-Atlas.html#f/PS28-20-02361) |
| 修改节点图 | [可编辑架构图](architecture/Dopame-Prism-Architecture.drawio)。在 diagrams.net 桌面程序打开，第一页是可点选的矩阵，另有 25 页按域展开的全量功能树 |
| 确定一个组件需要遵守的条款 | [20 个组件目录](Dopame-Prism-Atlas.html#components) → 组件 → 主要／协作 SPEC → 验收用例；[规范索引与旧标准衔接](specs/README.md)链接全部规范原文 |
| 查看架构决策、进程边界、平台与部署假设 | [架构基线 ARCH-EDIT-001](architecture/ARCH-EDIT-001.md) |
| 查系统审查报告的任务、多媒体内核方向、C++ 基线与第三方库规则 | [CHANGELOG v1.3.0](CHANGELOG.md)、[ARCH-EDIT-001](architecture/ARCH-EDIT-001.md) 的 ADR-009–011 与 §11–§13、各 SPEC 的 §10 |
| 查 Dopame 平台实际提供什么、限制与实测数据 | [平台能力基线 PLATFORM-BASELINE](architecture/PLATFORM-BASELINE.md) |
| 查某条 SPEC 条款在 Dopame 上能否满足、怎么适配、哪些功能被平台阻塞 | [条款级适配 PLATFORM-ADAPTATION](architecture/PLATFORM-ADAPTATION.md) |
| 核对 C++、TypeScript 与 wire 协议 | [契约对照与可运行的类型检查示例](kernel-contract/README.md) |
| 用表格筛选全部记录、交接给各领域负责人 | [关系索引工作簿](indexes/Dopame-Prism-Relations.xlsx)。含末级 ID、规则、源状态、Agent 能力、宿主接口和旧标准 |

## 一笔灰阶蒙版如何读

在 **M07 蒙版 → 像素蒙版 → 图层蒙版 → 灰阶绘制** 找到 `PS28-07-00760`。原表将这条功能归给 S4。M07 的共享组合登记了 P06 蒙版、P05 合成、P09 色彩和 P01 文档图。具体到用笔涂一笔，笔迹覆盖率还来自绘画域同样使用的 P07，P04 调度脏瓦片，P17 显示预览，P02 在 S3 提交。通过这个例子可以分别核对算法负责人、跨域协作和文档写入边界。

在 [P06 蒙版引擎](Dopame-Prism-Atlas.html#p/P06) 反向可查到 7 个登记复用的功能域及其完整功能树。25 个域各有一条针对具体叶子的设计示例；其余末级行保留原表证据粒度。

## 覆盖范围与关系定义

| 对象 | 本包范围 | 关系含义 |
|---|---:|---|
| 系统与控制面 | S0–S7、A0–A3、治理 G0 | 系统层负责实现，控制面约束观察、计划与编辑；治理记录版本边界。架构基线第 8 节同名的阶段 G0 指兼容性试验 |
| 架构节点 | 30 个历史图节点 + 4 个配套职责 | 进程、适配器、服务和 Agent 角色。Worker、数据通道、日志、验收可独立查找；角色可组合多个原语 |
| 共享组件 | P01–P20 | 每个组件记录所属层、输入输出、主要与协作 SPEC；名称别名可搜。跨层协作保留组件的登记层 |
| 功能树 | 25 个域、163 个二级分组、415 个三级功能、2,720 条末级 | 每条保留 PS28 原始 ID。2,648 条正式版基线、21 条 Neural 内部 Beta、30 条 28.1 Beta、21 条范围审查 |
| 域级复用 | 94 条 M → P | 同域的末级行继承同一套关联组件。记录中的原研优先级 P0–P3 与组件 ID P01–P20 含义不同 |
| Agent 自研能力 | 5 组、26 条 AN 记录 | 另行登记主责平面、操作草案与验收，可从 SPEC 或共享组件反查 |
| 现行底层规范 | 13 份、33 条直接前置关系 | SPEC 正文与源包一致。主要规范、协作规范和旧新衔接是本次整理的工程解释 |
| 旧专项标准 | STD-001–028 | 保留原约束与验收。主体承接 15 项、部分承接 8 项、调整后承接 1 项、专项保留 4 项 |
| 宿主接口 | 现行基线 146 条 / 30 组；历史方法表 252 条 / 36 组 | 两份源表粒度不同，记录官方来源和当时的证据等级。实际 SDK、系统权限与设备行为按目标版本验证 |

末级候选负责层沿用源表。1,310 行按一级域默认归属，1,410 行来自二／三级关键词规则。组件级规范映射、旧 STD 衔接、25 条设计示例用于评审；当前材料覆盖的是规划记录和工程契约，逐项功能签核、GPU 与宿主集成验收另计。

## 资料来源与版本取舍

| 原始材料 | 本版采用内容 | 源文件 SHA-256（前 16 位） |
|---|---|---|
| Dopame_CPP17_13项底层SPEC_完整开发包.zip | 13 份规范正文、规范直接前置、优先级和 5 份类型／Schema 契约。 | dddd128dc7d11f0a |
| DopameOS_CPP17_Agent原生图像编辑器_完整架构规范包.zip | ARCH-EDIT-001、C++17 逐行责任归属、146 条宿主记录和原版三页架构图。 | 2af708cc1e604168 |
| Dopame_AI图像编辑器_系统架构_交叉编译_Agent规划包.zip | 组件 P01–P20、模块 M01–M25、94 条复用关联，以及 16 个架构节点和 14 个 Agent 角色。语言选型以较新 C++17 文档为准。 | 8653c33e8af23aa8 |
| Dopame_OS_CPP20_AgentNative_系统规范全套资料.zip | 28 项 STD 的原约束与验收、252 条历史方法记录。六份旧 SPEC 的承接见规范目录。 | fababecdcca88d64 |
| Photoshop_AI时代_全功能树_研发分级与Agent架构_资料包.zip | 26 项 Agent 原生能力、研发优先级、候选 Agent 操作与调优领域。 | ac1ff1c0e8dac649 |
| Photoshop_28_全功能清单.csv | 2,720 个 PS28 ID、原始路径、状态和竞品证据。另与原功能树的 25 / 163 / 415 / 2720 统计核对。 | cc8854c1f6509f0f |
| PSDo_系统审查报告_机器可读版.zip（2026-12-06） | 22 项审查任务、九项借鉴建议、多媒体内核方向、C++ 语言基线与 12 个第三方库候选，承接为 v1.3.0。观测针对编辑器 `419a77f3`。 | bcce5c5fd591fcba |

历史 ZIP、重复导出、旧语言的示例工程和旧预览图未纳入实施目录。两份独立交付过的 C++17 接口文件与规范包同名文件逐字节一致。
