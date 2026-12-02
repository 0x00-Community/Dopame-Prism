# 实施规范与前置关系

正文沿用 13 项 C++17 规范的原编号、版本和验收条件。工程按需求查主要与协作规范，同一规范可以约束多个组件。下面的“首个验收用例”摘自对应正文，完整条件在各自第 6 节。

| 规范 | 主题 | 负责层 | 直接前置 | 首个验收用例 |
|---|---|---|---|---|
| [SPEC-01](SPEC-01.md) | 文档对象模型 | S3 | 无 | 同一 snapshot 序列化后重载得到等价图和稳定 ID。 |
| [SPEC-02](SPEC-02.md) | 编辑事务 | S3 | [SPEC-01](SPEC-01.md) | 两名客户端基于相同 Revision 同时提交时只能有一个成功。 |
| [SPEC-03](SPEC-03.md) | 瓦片与内存 | S2/S5 | [SPEC-01](SPEC-01.md) | 使用 ASan/TSan 在取消、并发写入和异常路径下无 UAF 与泄漏。 |
| [SPEC-04](SPEC-04.md) | 色彩与 Alpha | S4 | [SPEC-03](SPEC-03.md) | sRGB、Display P3、线性 RGB 的测试向量与参考实现比较。 |
| [SPEC-05](SPEC-05.md) | 算子调度 | S4/S5 | [SPEC-03](SPEC-03.md)、[SPEC-04](SPEC-04.md) | 无 GPU、GPU 丢失、驱动报错后 CPU fallback 可完成基础编辑。 |
| [SPEC-06](SPEC-06.md) | 控制面协议 | S1/S2 | [SPEC-01](SPEC-01.md)、[SPEC-02](SPEC-02.md) | 重放同一个 commit request 只修改一次。 |
| [SPEC-07](SPEC-07.md) | 分块数据通道 | S2 | [SPEC-03](SPEC-03.md)、[SPEC-06](SPEC-06.md) | 超过 64MiB 的资产流式传输且峰值内存受控。 |
| [SPEC-08](SPEC-08.md) | 宿主授权 | S1/A2 | [SPEC-06](SPEC-06.md)、[SPEC-07](SPEC-07.md) | 未授权访问和越权路径访问始终失败。 |
| [SPEC-09](SPEC-09.md) | 原生 Agent 接口 | A0–A3 | [SPEC-01](SPEC-01.md)、[SPEC-02](SPEC-02.md)、[SPEC-06](SPEC-06.md)、[SPEC-08](SPEC-08.md) | 无 UI 自动点击时 Agent 可完成创建图层、修改遮罩、预览、提交、撤销。 |
| [SPEC-10](SPEC-10.md) | 持久化恢复 | S2/S3 | [SPEC-01](SPEC-01.md)、[SPEC-02](SPEC-02.md)、[SPEC-07](SPEC-07.md) | 在 commit 每个 I/O 阶段强制杀死 Worker，重启后状态一致。 |
| [SPEC-11](SPEC-11.md) | 插件边界 | S1/S4 | [SPEC-05](SPEC-05.md)、[SPEC-06](SPEC-06.md)、[SPEC-08](SPEC-08.md) | 故意崩溃插件不损坏文档及主进程。 |
| [SPEC-12](SPEC-12.md) | 可观测与质量 | 全层 | [SPEC-01](SPEC-01.md)、[SPEC-02](SPEC-02.md)、[SPEC-03](SPEC-03.md)、[SPEC-04](SPEC-04.md)、[SPEC-05](SPEC-05.md)、[SPEC-06](SPEC-06.md)、[SPEC-07](SPEC-07.md)、[SPEC-08](SPEC-08.md)、[SPEC-09](SPEC-09.md)、[SPEC-10](SPEC-10.md) | 一个 traceId 能串联调用链与 tile 操作。 |
| [SPEC-13](SPEC-13.md) | 部署生命周期 | S1 | [SPEC-06](SPEC-06.md)、[SPEC-08](SPEC-08.md) | macOS arm64、Windows x64、Linux x64 均执行 native CPU 图片处理闭环。 |

## 实施顺序与验证口径

1. **及早验证宿主可行性。** SPEC-13 的最小试验验证允许的 Worker 启动、退出和权限路径，可与核心契约设计并行。正式的部署验收使用 SPEC-06 的握手和 SPEC-08 的授权。（v1.1：macOS 宿主首轮已完成，结论见 SPEC-13 §9；平台事实统一记在 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)，各规范新增“§9 平台约束”。）
2. **按正式前置推进。** 一种满足原索引的拓扑分批为 01 → {02, 03} → {04, 06} → {05, 07} → {08, 10} → {09, 11, 13} → 12。同批只表示前置已具备。SPEC-12 的显式前置为 01–10，验收和观测用例可在各模块开发时同步准备。
3. **把专项验收附到对应组件。** PSD/PSB、字体、无障碍、依赖治理等仍保留独立条款。原生后端、分块 I/O 与宿主授权的实际结果由目标机器记录。

## v1.2.6 上游差分（2026-11-22）

SPEC-08 升到 1.2.2：`acde:` 调用参数不得含 `undefined`（会话里抛 `TypeError`，宿主不报）；编辑器窗口对 Agent 是 `normal` 档，平台不保护，规范不声称保护；声明 `assistant` 时绝不调 `systemAgent.*`、`frontends.*`、`plugins.*`、`waiting.*`。SPEC-10 升到 1.2.1（多窗口用 `apps.open {newWindow, size}`，宿主未验证）；SPEC-11 升到 1.1.1（原生 Worker 与插件进程不 exec 系统程序，G36）；SPEC-13 升到 1.2.1（契约级别按区间收，实际仍只收 1）。SPEC-03、SPEC-05、SPEC-06、SPEC-07 升到 1.2.3，换了“§9 平台约束”里的实测数字；SPEC-03、SPEC-07 另加编辑器实测备注（工作区测量，不是平台事实）。平台基线升到 2.4.0（新增 G36，G32 已消失，G17 仍未修）。

## v1.2.2 上游差分（2026-11-21 18:17）

各 SPEC 条款不变。运行时库有变化（MessagePort `close`、启动端口、最低契约级别、会话画面性能），重新构建后实测已全部重跑；SPEC-03、SPEC-05、SPEC-06、SPEC-07 升到 1.2.2，只换了“§9 平台约束”里的实测数字。平台基线升到 2.2.0（新增 PC-IPC-09，更新 G8、G26）。第三方应用没有得到新能力，G17 没有修。

## v1.2.1 上游差分（2026-11-21）

SPEC-08、SPEC-09 升到 1.2.1：清单不声明 `desk`、`store`，声明 `assistant` 时只用对话类方法（G17、G29）。其余条款不变；运行时二进制没有变化，实测数据仍然有效。

## v1.2 规范化（2026-11-21）

各条款在 Dopame 上的适配状态见 [PLATFORM-ADAPTATION](../architecture/PLATFORM-ADAPTATION.md)。v1.2 更正了服务的可用范围（第三方可以使用桌面服务，G17），并把实测数据全部换成 main 源码构建的结果；SPEC-03/04/05/06/07/08/09/10/12/13 升到 1.2.0。

## v1.1 平台修订（2026-11-21）

| 规范 | 版本 | 修订要点 |
|---|---|---|
| SPEC-01 / 02 | 1.0.1 | 仅 §8 平台依据改指 PLATFORM-BASELINE |
| SPEC-03 | 1.1.0 | 像素放在 ArrayBuffer/WASM/GPU 缓冲（不计入 `heapMb`）；跨进程租约按“拷贝 + 版本”实现 |
| SPEC-04 | 1.1.0 | 显示只有 sRGB 8 bit；P3 不作预览验收 |
| SPEC-05 | 1.1.0 | GPU 后端改为页面 WebGPU（WGSL）；新增 MUST 6（GPU 作业切片）；原生 GPU 降为离线可选；模式 W |
| SPEC-06 | 1.1.0 | 传输：运行时转发的 HTTP + stdio 帧协议；Node 不支持 WS |
| SPEC-07 | 1.1.0 | 删除“共享内存”选项；跨进程回传不用于每帧反馈；文件只能经页面中转 |
| SPEC-08 | 1.1.0 | 平台无沙箱，撤权由产品自律 |
| SPEC-09 | 1.1.0 | A0 只给第一方桌面组件 |
| SPEC-10 | 1.1.0 | 3 秒退出时限；应用崩溃不重启；`suspend/resume` 不发送 |
| SPEC-11 | 1.1.0 | 插件隔离由产品自建 |
| SPEC-12 | 1.1.0 | WebGPU timestamp；记录运行时版本与形态 |
| SPEC-13 | 1.1.0 | Spike 结论；Worker 由 Backend 拉起，不用 `launch.start` |

## 旧总册到当前阅读入口

| C++20 旧文档 | C++17 查阅位置和取舍 |
|---|---|
| SPEC-001 系统架构与组件边界 | [ARCH-EDIT-001](../architecture/ARCH-EDIT-001.md)、[架构职责与旧图别名](../Dopame-Prism-Atlas.html#roles)。保留逻辑分层，使用 C++17 Worker |
| SPEC-002 Dopame 接口清点与证据等级 | [接口工作簿](../indexes/Dopame-Prism-Relations.xlsx)中「宿主接口基线」与「宿主方法历史」，配合 SPEC-08 和 SPEC-13 |
| SPEC-003 Agent Runtime 与系统介入契约 | SPEC-02 / 08 / 09。旧 A4 Model Executor 对应 S6 的 P16 ModelProvider，预算在 A2，修改文档经过 A3 与 S3 |
| SPEC-004 C++20 内核、GPU 与跨平台工程 | SPEC-03 / 04 / 05 / 11 / 13。C++17 统一内核，目标平台原生构建；旧版 ABI 示例另行评审后才能启用 |
| SPEC-005 底层协议、安全、可靠性与测试 | SPEC-01 / 02 / 06 / 07 / 08 / 10 / 11 / 12。区分控制消息、像素数据、事务恢复和测试责任 |
| SPEC-006 实施路线图与阻塞项 | [ARCH-EDIT-001 第 7–8 节](../architecture/ARCH-EDIT-001.md)及 SPEC-12 / 13。分别登记宿主试验、契约完成和平台验收 |

## 28 项旧标准逐项衔接

“主体承接”描述规范主题有明确归口。“部分承接”和“专项保留”保留更窄的测试约束。“调整后承接”记录语言基线变化。原责任方、优先级、必须实现、原约束和原验收完整保存在[关系索引](../indexes/Dopame-Prism-Relations.xlsx)及[旧标准视图](../Dopame-Prism-Atlas.html#legacy)。
| 旧 ID / 主题 | 关联现行规范 | 衔接程度 | 保留事项 |
|---|---|---|---|
| STD-001 系统能力与授权 | [SPEC-08](SPEC-08.md) | 主体承接 | 授权、撤权和审计由宿主代理承担。 |
| STD-002 文档模型与稳定ID | [SPEC-01](SPEC-01.md) | 主体承接 | 稳定 ID、依赖与修订的约束集中到文档 IR。 |
| STD-003 编辑操作与事务协议 | [SPEC-02](SPEC-02.md)、[SPEC-06](SPEC-06.md) | 部分承接 | 幂等与并发由事务和 RPC 协作；Redo 对外接口仍需对齐。 |
| STD-004 像素和色彩格式规范 | [SPEC-03](SPEC-03.md)、[SPEC-04](SPEC-04.md) | 主体承接 | 存储布局归瓦片，数值与 Alpha 语义归色彩。 |
| STD-005 瓦片缓存与内存治理 | [SPEC-03](SPEC-03.md)、[SPEC-05](SPEC-05.md) | 主体承接 | 内存租约和预算与调度协作。 |
| STD-006 GPU 后端与恢复 | [SPEC-05](SPEC-05.md)、[SPEC-03](SPEC-03.md) | 主体承接 | 处理后端选择、资源释放与设备丢失。 |
| STD-007 跨进程协议 | [SPEC-06](SPEC-06.md) | 主体承接 | 协议握手、版本、取消与结构化错误集中在控制面。 |
| STD-008 图像二进制数据平面 | [SPEC-07](SPEC-07.md)、[SPEC-03](SPEC-03.md) | 主体承接 | 数据校验、分块、租约与背压归数据通道。 |
| STD-009 文件访问与持久化 | [SPEC-07](SPEC-07.md)、[SPEC-08](SPEC-08.md)、[SPEC-10](SPEC-10.md) | 部分承接 | 分块、授权、恢复分属三份规范；ifVersion 的宿主行为待实测。 |
| STD-010 历史与崩溃恢复 | [SPEC-02](SPEC-02.md)、[SPEC-10](SPEC-10.md) | 主体承接 | 撤销链由事务维护，持久化重放由日志承担。 |
| STD-011 Agent 会话执行抽象 | [SPEC-09](SPEC-09.md)、[SPEC-06](SPEC-06.md) | 部分承接 | 会话 checkpoint 与重复 step 的恢复语义需补细则。 |
| STD-012 Agent授权预算和人机审批 | [SPEC-08](SPEC-08.md)、[SPEC-09](SPEC-09.md) | 主体承接 | 宿主授权与 Agent 规划预算在授权链上交汇。 |
| STD-013 语义对象定位 | [SPEC-01](SPEC-01.md)、[SPEC-09](SPEC-09.md) | 主体承接 | 文档身份来自快照，解析候选携带修订与区域。 |
| STD-014 变化事件与订阅 | [SPEC-06](SPEC-06.md)、[SPEC-09](SPEC-09.md) | 部分承接 | 保留游标、断线回放、补快照与背压的专项验收。 |
| STD-015 效果DAG和插件能力声明 | [SPEC-01](SPEC-01.md)、[SPEC-05](SPEC-05.md)、[SPEC-11](SPEC-11.md) | 主体承接 | 效果依赖、算子描述和扩展注册分工承接。 |
| STD-016 模型供应商与生成溯源 | [SPEC-09](SPEC-09.md)、[SPEC-07](SPEC-07.md)、[SPEC-12](SPEC-12.md) | 部分承接 | 保留模型版本、输入哈希、候选资产和费用的字段级验收。 |
| STD-017 C++ 进程管理 | [SPEC-13](SPEC-13.md)、[SPEC-06](SPEC-06.md) | 主体承接 | 生命周期和重连分别由启动管理、控制协议承担。 |
| STD-018 C++跨平台构建与ABI | [SPEC-13](SPEC-13.md)、[SPEC-11](SPEC-11.md)、[SPEC-12](SPEC-12.md) | 调整后承接 | 内核采用 C++17；保留四个构建目标与三类主机验收的区别。 |
| STD-019 混合与合成精度 | [SPEC-04](SPEC-04.md)、[SPEC-05](SPEC-05.md) | 部分承接 | 颜色与算子有通用标准；各混合模式及隔离组须补参考图。 |
| STD-020 UI 语义可观测性 | [SPEC-09](SPEC-09.md)、[SPEC-12](SPEC-12.md) | 专项保留 | 保留 UI role/name/动作和实际界面可访问性验收。 |
| STD-021 格式互操作性 | [SPEC-07](SPEC-07.md)、[SPEC-01](SPEC-01.md)、[SPEC-10](SPEC-10.md) | 专项保留 | 保留 PSD/PSB 分层、未知块往返与降级报告。 |
| STD-022 文字与字体 | [SPEC-01](SPEC-01.md)、[SPEC-05](SPEC-05.md)、[SPEC-12](SPEC-12.md) | 专项保留 | 保留字体加载、文本整形、字体缺失与跨平台视觉验收。 |
| STD-023 监控与性能基准 | [SPEC-12](SPEC-12.md) | 主体承接 | 记录可复现的场景、设备、指标与回归。 |
| STD-024 C++插件与SDK ABI | [SPEC-11](SPEC-11.md) | 主体承接 | 版本协商、不透明句柄和资源归还归插件 ABI。 |
| STD-025 安全威胁模型与沙箱 | [SPEC-08](SPEC-08.md)、[SPEC-07](SPEC-07.md)、[SPEC-11](SPEC-11.md)、[SPEC-12](SPEC-12.md) | 部分承接 | 保留解码输入、资源耗尽及沙箱隔离的专项威胁分析。 |
| STD-026 运行时能力探测 | [SPEC-05](SPEC-05.md)、[SPEC-13](SPEC-13.md)、[SPEC-09](SPEC-09.md) | 部分承接 | 分别探测设备、宿主与模型；须维护组合能力矩阵。 |
| STD-027 一致性与测试矩阵 | [SPEC-12](SPEC-12.md) | 主体承接 | 建立需求 ID、回归、证据与签核的追踪关系。 |
| STD-028 第三方库、证据与版本治理 | [SPEC-13](SPEC-13.md)、[SPEC-12](SPEC-12.md) | 专项保留 | 继续维护依赖许可、SBOM、供应链散列和 SDK 锁定。 |

## 尚需专项细化的验收

| 专项 | 对应组件或职责 | 原验收如何落到工程样例 |
|---|---|---|
| PSD/PSB 往返 · STD-021 | P12、P03、P01 | 样本按图层、蒙版、文本和未知块分组。读入、写回后逐项比较，输出保留、降级与丢失清单 |
| 字体与排版 · STD-022 | P11、P08、P17 | 用混排、缺字、回退字体和路径文字样本，比对字形、位置与换行；记录平台、字体文件和版本 |
| 界面可访问性 · STD-020 | UI、Viewport、UISem | 用键盘和可访问性树定位图层面板、工具和动作，核对 role/name；重排面板后仍通过文档稳定 ID 定位图层 |
| 依赖治理 · STD-028 | Conformance、Worker | 每个目标产物关联 SDK、编译器、依赖版本、哈希与许可清单，保留可复现构建记录 |
| 事件回放与生成溯源 · STD-014 / 016 | RPC、Audit、P16、P03 | 断线重连后按游标回放或补快照。生成任务记录模型版本、输入摘要、输出资产、授权与费用，重试不重复提交 |
| 时间轴专业行为 | P19、P04、P05 | SPEC-01/02 承接对象与事务。时间基准、关键帧插值和格式互操作属于有待决定的专项设计 |
