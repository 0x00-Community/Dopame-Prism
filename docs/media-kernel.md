# 媒体内核的图像侧契约（阶段 1 设计）

这份文档是 ARCH-EDIT-001 §11.4 第一阶段“先固定图像侧契约”的设计。产品方向由 ADR-009 确定：图像、矢量、合成与剪辑四个领域在同一工程中协作，共享层只提供跨域引用、版本和求值所需的信息。阶段 1 不引入新领域，也不引入新进程。它要做的是把六个提议组件在今天的图像 Worker 里对应到哪段代码说清楚，再把以后各领域都要遵守的最小契约先在图像域固定下来，并给出现在就能跑的验收。

文中的代码位置以 main `f0e62796` 为准（与 `419a77f3` 的代码相同，之后只改了文档）。审查报告指 2026-12-06 交付的系统审查报告，工作区解压副本在 `archive/2026-12-06_psdo-review/`；规格条款见 [ARCH-EDIT-001](../SPEC/architecture/ARCH-EDIT-001.md) 的 ADR-009 与 §11，以及 SPEC-01、02、06、09、10 的 §10。

## 怎样读这份文档

第 1、2 节交代范围和整体结构。第 3 节到第 8 节每节写一个组件，结构相同：先列现有代码，再写现在要固定的契约，然后写暂不做的部分及其触发条件，最后写图像阶段能运行的验收。第 9 节是状态所有权的统一规则，它和第 5 节的缓存寿命是同一个问题的两面。第 10 节是可以排期的实施清单，第 11 节记录 ARCH §11 与代码不一致的地方。

| 节 | 内容 | 什么时候读 |
|---|---|---|
| §1 范围与标记 | 阶段 1 做什么、四种标记、并行的工作 | 第一次读 |
| §2 结构 | 三层结构图，六个组件与现有模块的对应 | 要找某个组件的起点 |
| §3 资产目录与持久引用 | 持久引用与传输租约 | 改资产、智能对象或 PSD 链接 |
| §4 命令、版本与回执 | 请求键、持久回执、状态查询、提交与回执的原子性、崩溃窗口、作业回执 | 改提交、日志或重试 |
| §5 依赖、失效与派生缓存 | 显示代数、对象身份、派生缓存键的寿命 | 加缓存或改 PSD 源块复用 |
| §6 时间、采样与格式描述 | 有理时间、换算规则、颜色描述 | 引入任何带时间的数据 |
| §7 作业、预算与缓冲区 | 缓冲区描述、三本预算账、精度契约 | 加长作业、新的像素通道，或改任何写像素的算子 |
| §8 适配层 | 对外 Agent 接口暂缓时的边界 | 恢复审查报告 T10 时 |
| §9 状态所有权 | 七种上下文、六条原则、盘点、门禁、迁移顺序 | 加任何模块级或静态状态 |
| §10 实施清单 | 里程碑大小的条目、依赖、能否现在开始 | 排期 |
| §11 与 ARCH §11 的出入 | 规格写法与代码现状不一致之处 | 修订规格 |

## 1. 范围、标记与前提

### 1.1 阶段 1 做什么

阶段 1 的交付是“用现有 PSD 操作固定资产标识、版本回执和显示缓存失效的边界”（ARCH §11.4）。因此这里定义的每个类型都必须能在图像域里找到真实的用途：智能对象的源文件就是一份资产，`edit.commit` 的回执就是版本回执，图层的 `generation` 就是显示代数。时间类型在图像域没有消费者，但它是纯值类型，可以先用单元测试固定换算规则，以免各领域以后各写一套。

阶段 1 不做三件事。它不开放对外 Agent 路由，因为审查报告 T10 按用户规则暂缓（SPEC-09 §10）。它不新增进程，因为 ADR-009 要求接口先在现有 Worker 中实现。它也不引入解码、音频时钟或时间线数据，这些属于阶段 2 和阶段 3。

### 1.2 标记

文中每条契约都带一个标记，说明它今天的效力。

| 标记 | 含义 | 生效方式 |
|---|---|---|
| 现状 | 代码今天的行为，附文件与行号 | 已生效 |
| 规范 | [protocol.md](protocol.md) 已写明的线上行为 | 已生效，改动要同时改 protocol.md |
| 提案 | 本文建议新增或修改的字段、方法或规则 | 按 ADR-006 评审后写进 protocol.md 或 kernel-contract 才生效 |
| 草图 | 文中的 C++ 或 TypeScript 片段 | 只表达形状，不是要提交的代码 |

### 1.3 前提与并行的工作

审查报告 T03（对象身份与显示代数分开）由 M442 实现，已于 2026-12-06 合入。M442 让对象身份独立于显示代数，并按内容身份与链接身份决定 PSD 源块能否复用（SPEC-01 §10.2）。本文不重新设计这部分，只在第 3、5 节说明资产引用和派生缓存键怎样建立在它的结果上。凡依赖 T03 的条目，在第 10 节都标为“M442 合入后”。

对外 Agent 接口暂缓，入口 `/agent/*` 保留并返回 501（`apps/editor-backend/core/backend.ts:14-23`、`:77`）。本文所有验收都走现有的页面、后端、Worker 路由。ARCH §11.4 允许阶段 2 也先走这条内部路由，前提是它满足 SPEC-06 §10 的请求标识与重启后回执，这正是第 4 节要固定的契约。

## 2. 结构

下面三张图从系统到模块逐层展开。第一张是系统层：今天只有图像域，其余三个领域是规划范围，用虚线表示。

```mermaid
flowchart TB
  subgraph APP[Dopame Prism]
    PAGE[页面]
    BE[后端]
    WK[Worker]
  end
  DATA[(数据目录<br/>日志 资产)]
  AG[对外 Agent<br/>暂缓 501]
  VEC[矢量域]
  MOT[合成域]
  CLP[剪辑域]
  PAGE --> BE --> WK --> DATA
  AG -.-> BE
  VEC -.-> WK
  MOT -.-> WK
  CLP -.-> WK
```

第二张是进程层，标出六个组件今天落在哪个进程。适配层在后端，作业预算横跨页面（GPU）和 Worker（CPU 与暂存盘），其余四个组件都在 Worker。

```mermaid
flowchart TB
  subgraph P[页面]
    Q[提交队列]
    G[GPU 页与预算]
  end
  subgraph B[后端]
    GW[适配层]
    SUP[Worker 监管]
  end
  subgraph W[Worker]
    AST[资产目录]
    TXN[命令与回执]
    DEP[依赖与缓存]
    TIM[时间与格式]
    SCH[作业与预算]
  end
  Q --> GW --> SUP --> TXN
  TXN --> AST
  TXN --> DEP
  DEP --> SCH
  AST --> TIM
  G -.-> SCH
```

第三张是 Worker 的模块层。每个组件下面是它的起点模块，箭头是调用方向。

```mermaid
flowchart TB
  subgraph SVC[Service]
    CACHE[回执缓存 256]
    DISP[Dispatcher]
  end
  subgraph KER[Kernel]
    TX[事务 提交]
    HIS[历史 撤销]
    PER[Persistence]
    RD[Readers]
  end
  subgraph STO[存储]
    AS[AssetStore 租约]
    JR[Journal WAL 包]
  end
  subgraph EXE[执行]
    TP[ThreadPool]
    INT[Interrupt]
  end
  DISP --> CACHE
  DISP --> TX
  TX --> HIS
  TX --> PER --> JR
  TX --> AS
  RD --> TP
  TX --> TP
  TX --> INT
```

六个组件与现有代码的对应关系如下。“阶段 1 交付”一列只写契约，实现条目在第 10 节。

| 组件 | 层 | 现有起点 | 阶段 1 交付 | 详见 |
|---|---|---|---|---|
| 资产目录与持久引用 | 项目服务 | `AssetStore`、`SmartFile` | `AssetRef` 与 `AssetLease` 分开 | §3 |
| 命令、版本与日志 | 项目服务 | `Kernel` 提交、`Service::replay` | 请求键入日志、状态查询 | §4 |
| 依赖、失效与派生缓存 | 项目服务 | `generation`、`Affected`、`ReadCache` | 三种标识的寿命与缓存键组成 | §5 |
| 时间、采样与格式描述 | 公共值类型 | 无时间类型，`ColorProfile` | `Rational`、`TimeRange`、`ColorDesc` | §6 |
| 作业、预算与缓冲区 | 执行服务 | `Dispatcher`、`Kernel::admit`、`GpuMemory`、`Blob` | `BufferDesc`、三本预算账 | §7 |
| 适配层与 Agent 协议 | 入口与适配 | `createBackend`、`/agent/*` 501 | 只固定内部路由的契约 | §8 |

## 3. 资产目录与持久引用

### 3.1 现有代码

Worker 里叫“资产”的东西今天只有一种：传输用的暂存文件。它服务于分块上传、导出和大文件读取，生命期是一个 Worker 进程，并且受租约约束。另一方面，智能对象的源文件已经带着稳定标识和内容摘要，它是今天最接近持久引用的结构。

| 事实 | 位置 | 对持久引用的意义 |
|---|---|---|
| 资产标识是 `"A" + 序号`，序号从 1 开始 | `native/src/assets/store/asset_store.cpp:180` | 不同 Worker 进程会重复使用同一个标识 |
| 资产目录按进程号建立，启动时清空 | `native/src/assets/store/asset_store.cpp:86-95` | Worker 重启后旧资产全部消失 |
| 每次访问把租约延长 120 秒，`sweep` 删除过期条目 | `native/include/editor/assets/store/asset_store.hpp:24`、`native/src/assets/store/asset_store.cpp:123-141` | 句柄会在用户不操作时失效 |
| 同时最多 16 个资产、共 8 GiB | `native/include/editor/assets/store/asset_store.hpp:18-20` | 句柄是稀缺资源，不能长期占用 |
| 页面类型 `AssetRef` 表示一份已上传的租约 | `apps/editor-ui/src/session/assets.ts:6-12` | 名字与 ARCH §11.3 的 `AssetRef` 冲突 |
| 智能对象源文件带 `id`、`name`、`type` 与 SHA-256 摘要 | `native/include/editor/model/smart_object.hpp:29-35` | 已经有稳定标识和内容版本 |
| 恢复时按摘要校验源文件字节 | `native/src/document/kernel/recovery.cpp:597-609` | 内容版本已经能跨重启验证 |
| 外链智能对象导入为像素 | [protocol.md](protocol.md) §5.17.1 | 还没有“定位信息”的消费者 |
| 日志记录 `transaction` 原文，其中 `image.place` 带租约 `asset_id` | `native/src/document/kernel/persistence.cpp:292-303` | 恢复不读它，但租约标识已经进了持久数据 |

### 3.2 契约：持久引用与传输租约分开

持久引用回答“这是哪一份源、要哪个版本、到哪里去找”，传输租约回答“这几块字节现在暂存在哪里”。两者的寿命相差几个数量级，所以必须是两种类型，字段名也不能重叠。

| 字段 | 类型 | 含义 | 图像阶段的来源 | 标记 |
|---|---|---|---|---|
| `stable_id` | 字符串，UUID | 源的身份，跨版本、跨移动不变 | PSD `lnk2` 条目的 id，或编辑器新建时生成 | 提案 |
| `content_version` | 字符串，`sha256:<hex>` | 源字节的内容版本 | `SmartFile::digest` | 提案 |
| `locator` | 对象 | 到哪里找字节 | 嵌入源为 `{kind: "embedded"}` | 提案 |
| `policy` | `"pinned"` 或 `"follow"` | 固定在 `content_version`，或跟随定位处的当前内容 | 嵌入源为 `pinned` | 提案 |

`locator` 有三种形式。`embedded` 表示字节保存在文档自身（日志包里的 Blob 与 PSD 的 `lnk2`）。`file` 带 `path`、`name` 与 `size`，用于外链文件。`project` 带工程内的资产目录条目，留给阶段 2。传输租约保留现在的名字和字段，但页面类型改名为 `AssetLease`，它的 `asset_id` 只出现在请求与回复里，不写进日志、PSD 或任何 `AssetRef`。

```cpp
struct AssetRef {
  std::string stable_id;
  Sha256Digest content_version;
  AssetLocator locator;
  RefPolicy policy = RefPolicy::Pinned;
};

enum class Resolution : std::uint8_t { Resolved, Updated, Moved, Missing };
```

解析遵守四条规则。第一，固定引用只解析到写下的 `content_version`；定位处的字节变了，就回到文档自身保存的同摘要副本，找不到则报告 `Missing`，绝不悄悄换成别的内容。第二，跟随引用解析到定位处的当前内容；摘要变了就报告 `Updated`，附旧版本与新版本，并产生一条失效记录（§5.3）。第三，跟随引用发现更新以后，文档的变化仍要经一笔事务完成，这样更新可以撤销，也会得到回执；解析器本身从不改文档。第四，按摘要和文件名在配置的根目录里找回移动过的文件时，只改 `locator`，`content_version` 不变，结果报告 `Moved`。

Photoshop 的两种智能对象正好对应两种策略，这让图像阶段不需要发明新语义。

| Photoshop 对象 | 字节在哪里 | 对应策略 | 图像阶段的状态 |
|---|---|---|---|
| 嵌入智能对象（`liFD`） | 文档内 | `pinned` | 已支持，源文件带摘要 |
| 外链智能对象（`liFE`） | 外部文件 | `follow` | 导入为像素，等 MK9 |
| 库链接对象 | 云端 | `follow` | 不在范围内 |

内容版本用摘要而不用序号，原因是文档的 `revision` 在撤销和重做时也会增加（`native/src/document/kernel/kernel_history.cpp:196`），撤销回到旧内容时摘要不变，序号却会变。夹具里“第 7 版”“第 8 版”这样的序号属于资产目录，由阶段 2 的目录在发布时分配，并且只作展示，解析一律按摘要。

### 3.3 线上协议提案

| 提案 | 内容 | 影响 |
|---|---|---|
| 智能对象节点加 `smart.file.ref` | 节点 JSON 带 `{stable_id, content_version, locator, policy}` | 日志与恢复照现有 `smart.file` 的路径保存 |
| protocol.md §3.1 加一句 | `asset_id` 是一次 Worker 会话内的传输租约，不能持久保存 | 只改文档 |
| 页面类型改名 | `AssetRef` 改为 `AssetLease`，字段不变 | 只改页面，一个文件加调用处 |
| kernel-contract 的 `AssetRef` | 字段按上表，不再用 `asset_id` 和 `revision` | 改 ARCH §11.3 的写法（§11） |

### 3.4 暂不做

| 内容 | 触发条件 |
|---|---|
| 工程级资产目录（多文档共享一份条目、发布序号） | 第二个文档或第二个领域引用同一份源，即阶段 2 |
| 外链文件的定位、重定位与跟随更新 | MK8 合入，且运行时的文件授权（打开文件的写权限与目录访问）满足要求 |
| 网络或云端定位 | 出现真实需求 |

### 3.5 验收

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| A1 | 打开带嵌入智能对象的 PSD，读节点的 `smart.file.ref`，另存后重开 | `stable_id` 与 `content_version` 不变，`policy` 为 `pinned` | 原生服务测试 |
| A2 | 同一份源在两个文档里，各自撤销、重做、恢复 | 两个文档的 `stable_id` 相同，摘要按内容变化 | 原生服务测试 |
| A3 | 构造解析器单元测试：同一 `stable_id` 登记两个摘要，分别以 `pinned` 和 `follow` 解析，再改 `locator` | 分别得到旧摘要、`Updated` 与 `Moved`，旧摘要缺失时得到 `Missing` | 原生单元测试 |
| A4 | 扫描日志与 PSD 输出 | 不出现 `A<n>` 形式的租约标识作为引用字段 | 原生服务测试 |

## 4. 命令、版本与回执

### 4.1 现有代码

单文档事务已经具备版本检查、原子性和持久性，Service 也已经按 `idempotency_key` 返回记录过的回执。缺的是重启以后的回执，以及按请求查询最终状态（SPEC-06 §10）。

| 事实 | 位置 |
|---|---|
| 提交前比较 `expected_revision` 与文档版本，不等则 `REVISION_CONFLICT` | `native/src/document/kernel/kernel_history.cpp:65-70` |
| `run_commit` 在工作线程上算出新状态，并把步骤记录与瓦片写进日志 | `native/src/document/kernel/kernel_history.cpp:107-132` |
| `finish_commit` 在日志写入之后才发布新状态，返回 `CommitReceipt` | `native/src/document/kernel/kernel_history.cpp:134-182` |
| 撤销与重做的步骤记录带的是被撤销条目的 `transaction_id` | `native/src/document/kernel/kernel_history.cpp:197-198` |
| 步骤记录的字段：`kind`、`document_id`、`journal_id`、`revision`、`transaction_id` 等 | `native/src/document/kernel/persistence.cpp:292-300` |
| 检查点压缩日志，只留一条快照记录，其中没有任何 `transaction_id` | `native/src/document/kernel/persistence.cpp:194-232` |
| 回执里的 `journal_id` 是 `"j-" + revision`，不是日志文件名 | `native/src/document/kernel/kernel_internal.hpp:34` |
| 回执缓存最多 256 条，只在进程内 | `native/include/editor/worker/service.hpp:30`、`:65-66` |
| 读出 `idempotency_key`，只对有副作用的方法生效 | `native/src/worker/service.cpp:397-399` |
| 先查缓存再执行；成功或不可重试的失败才记入缓存 | `native/src/worker/service.cpp:403-425` |
| 页面把 `transaction_id` 当提交的键，撤销与重做每次生成新键 | `apps/editor-ui/src/session/queue.ts:68-71`、`:108` |
| 每个文档的提交逐个排队 | `apps/editor-ui/src/session/queue.ts:41-45` |
| Worker 退出时后端拒绝所有挂起请求，页面据此恢复文档 | `apps/editor-backend/core/supervisor.ts:152-161`、`apps/editor-ui/src/platform/rpc.ts:82` |
| 恢复后的文档换了新的 id，版本保留，撤销历史不保留 | [protocol.md](protocol.md) §7 |

### 4.2 现状的缺口

SPEC-06 §10.1 说日志在每一步记录 `transaction_id`，只是重启后没有按它重建索引。读代码以后，缺口比这更大，有四处。撤销与重做的记录带的是被撤销那一步的 `transaction_id`，而它们自己的请求键根本没有写进日志，所以光靠 `transaction_id` 区分不了一次提交和对它的撤销。检查点压缩会丢掉之前所有步骤记录，所以即使加了键，压缩以后也查不到。不可重试的拒绝（例如内存不足）只进内存缓存，重启后同一个键会被再执行一次。最后，恢复会给文档换一个新 id，重试时带的旧 `document_id` 找不到文档，回复是 `NOT_FOUND`，这和版本冲突一样，都不是首次的回执。

下图是补上这些缺口以后的提交与重启查询路径。键与步骤写在同一条日志记录里，因此“步骤已持久”和“回执已持久”是同一个事件，§4.4 按代码核对这一点并逐个杀死点检查。

```mermaid
flowchart TB
  subgraph P[页面]
    Q[提交队列]
    ST[状态查询]
  end
  subgraph W[Worker]
    RP[查回执索引]
    RUN[run_commit]
    FIN[finish_commit]
    IDX[回执索引]
  end
  subgraph D[数据目录]
    WAL[WAL 记录<br/>含请求键]
    CK[检查点<br/>含回执窗口]
    RJ[请求日志]
  end
  Q --> RP
  RP -- 未命中 --> RUN --> WAL
  RUN --> FIN --> IDX
  RP -- 命中 --> Q
  WAL -. 启动时读 .-> IDX
  CK -. 启动时读 .-> IDX
  RJ -. 启动时读 .-> IDX
  ST --> IDX
```

### 4.3 契约：请求键、回执记录与状态

请求键沿用线上的 `idempotency_key`。线上的 `request_id` 是逐跳的关联标识，后端会把它改写成自己的 `b<n>`（`apps/editor-backend/core/supervisor.ts:80`），不能拿来做幂等，所以契约里一律不叫 `request_id`（§11 第 1 条）。

| 规则 | 内容 | 标记 |
|---|---|---|
| 键的作用域 | 一个数据目录内全局唯一，不分方法；今天是一个 Worker 会话内（protocol.md §9 第 1 条） | 提案 |
| 键的生成 | 调用方生成；页面的 `newId` 带时间与 64 位随机数，可以直接沿用 | 现状 |
| 已提交的步骤 | 日志步骤记录（`commit`、`undo`、`redo`）和文档的首条记录（`create`、`open`、`duplicate`）加 `idempotency_key` 字段 | 提案 |
| 压缩 | 检查点记录带 `receipts` 数组，保存最近 4096 个已提交请求的回执记录 | 提案 |
| 拒绝 | 不可重试的失败写入数据目录下的请求日志，按行追加，启动时只保留最近 4096 行 | 提案 |
| 载荷摘要 | 提交记录与拒绝记录都带 `payload_sha256`，同一个键配不同载荷时回复 `IDEMPOTENCY_CONFLICT`（§4.4.6） | 提案 |
| 索引 | Service 构造时扫一遍日志、检查点与请求日志，在内存里建键到回执记录的索引，内存缓存继续存放完整回复 | 提案 |
| 重放 | 内存缓存命中时行为不变；只在索引命中时，回复带 `replayed: true` 与 `restored: true`，内容见下 | 提案 |

一条回执记录的字段如下。它只存足以回答“这个请求最终怎样了”的信息，不存快照，因为快照可以随时按当前版本重新读。

| 字段 | 含义 |
|---|---|
| `idempotency_key` | 请求键 |
| `method` | 方法名 |
| `payload_sha256` | 载荷摘要，算法见 §4.4.6 |
| `outcome` | `committed` 或 `rejected` |
| `document_id` | 记录时的文档 id，恢复后由索引改写为新 id |
| `revision` | 提交后的版本，拒绝时为空 |
| `transaction_id` | 事务 id，撤销与重做时是被撤销条目的 id |
| `error_code` | 拒绝时的错误码 |
| `time_ms` | 记录时间 |

按请求键查询时，状态分四种。前三种与 SPEC-06 §10.2 的“已提交、已拒绝、未知”一一对应，第四种只在同一个键的请求还在执行时出现（§4.4.6）。

| 状态 | 条件 | 调用方应该做什么 |
|---|---|---|
| `committed` | 索引里有已提交记录 | 采用记录的版本，用 `document.snapshot` 刷新 |
| `rejected` | 索引里有拒绝记录 | 按错误码处理，不要用同一个键重试 |
| `unknown` | 索引里没有 | 请求没有留下持久效果，可以用同一个键重新提交 |
| `in_progress` | 在途表里有 | 等待原请求的回复，或稍后再查 |

并非所有有副作用的方法都需要持久回执。资产和导出的效果本来就不跨重启，重启后报告 `unknown` 并重新执行才是正确行为。

| 方法 | 效果是否跨重启 | 重启后的状态 |
|---|---|---|
| `edit.commit`、`edit.undo`、`edit.redo`、`edit.preview.drop`、`edit.preview.keep` | 是，在日志里 | 按日志记录回答 |
| `document.create`、`document.open`、`document.open_png`、`document.duplicate` | 是，首条记录 | 按日志记录回答 |
| `document.recover` | 是，恢复记录写在日志里，随后改名 | 按恢复记录回答（§4.4.7） |
| `journal.discard` | 是，丢弃记录写在请求日志里，随后删除 | 按丢弃记录回答（§4.4.7） |
| `asset.begin`、`asset.commit`、`document.export` | 否，资产目录随进程清空 | `unknown`，重新执行 |
| `history.configure`、`history.purge` | 否，只改内存 | `unknown`，重新执行 |

**状态（M451，2026-12-06）。** MK2 与 MK3 已实现，根因、记录格式与测量见 [native.md](native.md) §6.106。上面三张表里标“提案”的行都已成立，实现与表述有下面几处不同。

| 规则 | 现在的行为 |
|---|---|
| 已提交的步骤 | 字段是一个对象 `request: {idempotency_key, method, payload_sha256}`，不是单独的 `idempotency_key` 字段 |
| 拒绝 | 请求日志是 `<数据目录>/journal/requests.log`，与 WAL 同样分帧；启动时读最后 4096 行，超过 8192 行时重写；`NOT_FOUND` 不记，因为重启后文档 id 本来就会变 |
| 索引 | 在 Kernel 构造时由 `Persistence::load_receipts` 建，不在 Service 里；每个日志一个 4096 条的窗口，请求日志另有 4096 条 |
| 重放 | 恢复出的回复不带快照，带 `partial: true`，页面按 F2 的同一条路径读 `document.snapshot` |
| `edit.preview.keep` | 不写日志记录（预览那一步已经在日志里），所以不是持久方法，重启后是 `unknown` |
| 关闭的文档 | `document.close` 删除日志，它的回执随之删除，之后同一个键是 `unknown` |

跨文档作业不是事务（SPEC-02 §10.2 第 4 条）。作业协调者逐步提交，每步各带请求键，作业回执按步骤汇总。图像阶段只固定它的形状，协调者放在页面会话层，第一个用户出现时再实现（MK10）。

| 字段 | 含义 |
|---|---|
| `job_id` | 作业标识 |
| `steps[].document_id` | 这一步的文档 |
| `steps[].idempotency_key` | 这一步的请求键 |
| `steps[].status` | `committed`、`rejected`、`not_started` 或 `unknown` |
| `steps[].revision` | 已提交时的版本 |
| `steps[].compensation` | `none`、`possible`、`done` 或 `impossible` |

```ts
interface JobStep {
  readonly document_id: string
  readonly idempotency_key: string
  readonly status: 'committed' | 'rejected' | 'not_started' | 'unknown'
  readonly revision?: number
  readonly compensation: 'none' | 'possible' | 'done' | 'impossible'
}
```

### 4.4 提交与回执的原子性

把请求键写进日志，只回答了“重启以后还查不查得到”。更难的是顺序：如果文档改动已经落盘而回执还没有，Worker 恰好在这时崩溃，同一个键的重试就会把编辑再做一次。所以本节先按代码列出今天的真实顺序和每个可能死掉的位置，再写出要固定的不变式，然后逐个杀死点核对它成立，最后把核对变成故障注入测试。

本节区分两种崩溃。进程崩溃指 Worker 被杀或异常退出，这时内核的页缓存还在，已经 `write` 出去的字节不会丢。系统崩溃指断电或内核崩溃，这时只有 `fsync` 过的字节和同步过的目录项可靠。下文默认讨论进程崩溃，系统崩溃在 §4.4.4 末尾单独说明。

#### 4.4.1 今天的顺序

下表是 `edit.commit` 从收到请求到发出回复的顺序。Journal 的提交同步级别默认是 `Os`，也就是普通 `fsync`（`native/include/editor/assets/store/journal.hpp:65`），代码里没有任何地方把它改成 `Device`，即 macOS 的 `F_FULLFSYNC`（`native/src/base/durable.cpp:13-41`）。

| 步 | 动作 | 线程 | 同步 | 位置 |
|---|---|---|---|---|
| 1 | 解析信封，按键查内存缓存，未命中 | 主线程 | 无 | `native/src/worker/service.cpp:457-466` |
| 2 | 检查 `expected_revision`，准备作业 | 主线程 | 无 | `native/src/document/kernel/kernel_history.cpp:82-105` |
| 3 | 在候选状态上执行操作，文档本身不变 | 作业线程 | 无 | `kernel_history.cpp:107-114` |
| 4 | 生成步骤记录，其中有瓦片摘要 | 作业线程 | 无 | `kernel_history.cpp:115-130` |
| 5 | 新瓦片追加进瓦片包 | 作业线程 | 包文件 `fsync` | `native/src/assets/store/journal.cpp:174-191` |
| 6 | 步骤记录作为一行 JSON 追加进 WAL | 作业线程 | WAL 文件 `fsync` | `journal.cpp:109-125` |
| 7 | 发布新状态、历史与版本 | 主线程 | 无 | `kernel_history.cpp:134-178` |
| 8 | 日志超过阈值时同步做检查点压缩 | 主线程 | 见下表 | `kernel_history.cpp:180` |
| 9 | 组装回复，其中有完整快照 | 主线程 | 无 | `native/src/worker/methods/edit.cpp:66-75` |
| 10 | 成功或不可重试的失败记进内存缓存 | 主线程 | 无 | `service.cpp:493-507` |
| 11 | 封装回复并写到标准输出 | 主线程 | 无 | `service.cpp:528-566`、`native/src/worker/main.cpp:234` |

其他有副作用的操作用的是同一套写入函数，顺序如下。

| 操作 | 持久写入的顺序 | 何时发布 | 目录同步 | 位置 |
|---|---|---|---|---|
| 撤销、重做、丢弃预览 | 包 `fsync`，再 WAL `fsync` | 两次 `fsync` 之后 | 无 | `kernel_history.cpp:184-207` |
| 新建、复制文档 | 包 `fsync`，再新建 WAL 写首条记录并 `fsync` | 首条记录之后 | 无 | `native/src/document/kernel/kernel.cpp:125-160`、`native/src/document/kernel/persistence.cpp:270-289` |
| 打开文档 | 作业线程解码以后写首条记录 | 主线程 `adopt` 时 | 无 | `native/src/worker/methods/document.cpp:62-81` |
| 检查点压缩 | 两个临时文件各自 `F_FULLFSYNC`，先改名 WAL，再改名包 | 第 7 步已发布 | 每次改名后一次，结果被忽略 | `persistence.cpp:194-232`、`journal.cpp:143-172` |
| `journal.discard` | 关闭时 `fsync`，再删除 WAL 和包 | 不涉及 | 无 | `native/src/document/kernel/recovery.cpp:795-803`、`journal.cpp:205-209` |
| `document.recover` | 按路径截掉残尾但不 `fsync`，先改名 WAL 再改名包 | 改名之后安装 | 无 | `recovery.cpp:805-830`、`journal.cpp:211-234` |

结论有好有坏。好的一面是，代码里没有任何一处在提交记录 `fsync` 之前发布版本或发出回复，“先持久后确认”今天已经成立。坏的一面是下表七处。它们不会让编辑在进程崩溃后生效两次，但会让回复与日志的说法不一致，或者让系统崩溃以后的状态退回。

| 编号 | 发现 | 位置 | 后果 | 归入 |
|---|---|---|---|---|
| F1 | WAL `fsync` 失败时记录留在文件里，没有截回 | `journal.cpp:121-124` | 恢复时这条记录也被重放，回复为失败的编辑出现在恢复结果里 | MK14 |
| F2 | 发布之后组装回复可能抛异常 | `edit.cpp:66-89`、`service.cpp:497-506` | 改动已经生效，回复却是错误码 | MK14 |
| F3 | 新建、删除、改名日志文件后不同步目录，截断后不 `fsync` | `journal.cpp:93`、`:205-234` | 系统崩溃后新文档可能消失，恢复的改名可能退回 | MK14 |
| F4 | WAL 只靠换行和 JSON 解析分帧，没有长度和校验 | `journal.cpp:109-125`、`recovery.cpp:116-130` | 中段损坏与残尾分不开 | MK12 |
| F5 | 每次提交只做普通 `fsync` | `journal.hpp:65` | macOS 上断电可能丢失已确认的提交 | 已知限制 |
| F6 | 压缩的临时文件在崩溃后没有人清理 | `journal.cpp:146-147` | 数据目录里留下 `.wal.tmp` 与 `.pack.tmp` | MK14 |
| F7 | 恢复分两次改名，中间没有记录 | `journal.cpp:211-222` | 两次改名之间崩溃，新 WAL 找不到同名的包 | MK3 |

F1 还有一个后续：记录留在文件里而内存没有发布，下一次提交会写出相同的版本号。F2 的两种异常结果不同，内存不足时回复 `OUT_OF_BUDGET` 且不记缓存，JSON 异常时回复 `INVALID_ARGUMENT` 并作为不可重试的失败记进缓存，此后同一个键一直得到这个错误。

**状态（M443，2026-12-06）。** F1、F2、F3、F6 已修（MK14），F5 已测量，默认值不变；F4 等 MK12（M451 已修，§4.4.5），F7 等 MK3（M451 已修，§4.4.7）。上面两张表里的行号是写作时的位置，修正后的顺序与根因见 [native.md](native.md) §6.101。

| 编号 | 现在的行为 |
|---|---|
| F1 | `fsync` 失败时把 WAL 截回到这条记录之前并 `fsync`，回复 `INTERNAL_ERROR`，`details` 为 `{reason: "journal", outcome: "not_committed"}`。截回也失败时 `outcome` 为 `"unknown"`，文档变成只读，之后的写入回复 `PERMISSION_DENIED`。两种失败都不记缓存 |
| F2 | 回执字段在写 WAL 之前算好；发布之后组装或封装回复失败时，回复只含回执字段的成功回复（`committed: true, partial: true`），同键重试回放它 |
| F3 | 新建、删除和改名日志文件后同步目录，截断后 `fsync` |
| F5 | 每次提交用 `F_FULLFSYNC` 时，内置 SSD 上画笔提交的中位数从 4.7 ms 变成 26.1 ms，64 MiB 粘贴的 P95 从 121 ms 变成 278 ms（native.md §6.101）。建议保持 `fsync`，需要时在空闲、存储与关闭前补一次 `F_FULLFSYNC` |
| F6 | Worker 启动时删除残留的 `.wal.tmp` 与 `.pack.tmp` |

**状态（M446，2026-12-06）。** 第 8 步不再在提交的路径上：主线程只轮换到新的 WAL 段（追加一条链接记录并 `fsync`，内置 SSD 上中位数 1.0 ms），临时文件、`F_FULLFSYNC`、改名、目录同步和删除旧段都在后台线程上，顺序不变。F5 改为文档空闲 1 s 后在后台对 WAL 做一次 `F_FULLFSYNC`，每次提交仍是 `fsync`。设计、崩溃窗口与测量见 [native.md](native.md) §6.103。

| 编号或步骤 | 现在的行为 |
|---|---|
| 第 8 步 | 触发压缩的提交只做轮换；后台的安装与之后的提交争用同一块盘的 I/O，重叠的提交在内置 SSD 上最长 0.44 s |
| 检查点压缩 | 至少一半是活瓦片的包保留，其余包里的活瓦片复制出来；检查点记录列出保留与将删除的包，删除在两次改名与目录同步之后 |
| F5 | 空闲 1 s 后 `F_FULLFSYNC`，断电只可能丢掉连续编辑中最后 1 s 左右已确认的步骤 |

#### 4.4.2 不变式

回执不是单独的产物，它从提交改动的那条持久记录里推出来。请求键、方法、载荷摘要和结果与步骤本身写在同一条 WAL 记录里，一次写入，一次 `fsync`。这条记录的 `fsync` 返回就是提交点。在它之前死掉，请求等于没有发生。在它之后死掉，请求已经提交，回执也已经在盘上。“改动已持久而回执未持久”因此在构造上不可能出现，既不需要两阶段提交，也不需要单独的回执文件。

| 规则 | 内容 | 标记 |
|---|---|---|
| 一条记录 | `idempotency_key`、`method`、`payload_sha256` 与步骤写在同一条 WAL 记录里，首条记录也一样 | 提案 |
| 提交点 | 该记录的 `fsync` 返回，瓦片包的 `fsync` 在它之前 | 现状 |
| 回复 | 只在提交点之后发出 | 现状 |
| 提交点之后 | 结果固定为已提交，完整回复组装失败时退回只含回执字段的回复，修 F2 | 提案 |
| 结果不明 | WAL 写入或 `fsync` 报错时截回记录起点并再 `fsync`，修 F1 | 提案 |
| 截回失败 | 文档转为只读，这个键记为未知而不是拒绝 | 提案 |
| 压缩 | 回执窗口与它替换的状态写在同一条检查点记录里，随同一次改名生效 | 提案 |
| 拒绝 | 写进请求日志，不要求与任何东西原子，理由见 §4.4.3 | 提案 |

压缩今天已经按“临时文件、`F_FULLFSYNC`、改名、同步目录”的顺序进行（`journal.cpp:148-171`），而且 WAL 先于包改名。M446 把它移到后台线程以后，新 WAL 仍只有一条检查点记录，链接记录与段文件只在旧链上，所以回执窗口放进检查点记录的做法不变；需要注意的只是窗口要包括轮换之后、安装之前写进新段的键，因为这些步骤记录在新链上仍然存在，回放会把它们加回索引。新 WAL 里只有一条检查点记录，所以只要把回执窗口放进这条记录，它就和被替换的状态一起原子地生效。回执窗口由 `Persistence` 按文档维护，内容是上一个检查点的窗口加上其后各步骤记录里的键，截到最近 4096 个。在 WAL 已改名、包还没改名时崩溃，留下的是新 WAL 和旧包。旧包是新包的超集，因为每个活瓦片在写进步骤记录之前都已追加进包，而包只在压缩时缩小。现有测试 `recovery_checkpoint_crash_between_renames_keeps_a_complete_journal` 覆盖了这种情况（`native/tests/document/kernel/test_recovery.cpp:506-537`）。

```mermaid
flowchart TB
  subgraph MEM[Worker 内存]
    FLY[在途表]
    CAND[候选状态]
    PUB[发布版本]
    IDX[回执索引]
  end
  subgraph DISK[数据目录]
    PACK[瓦片包<br/>fsync]
    REC[提交记录<br/>键 摘要 结果<br/>fsync]
  end
  OUT[回复]
  FLY --> CAND --> PACK --> REC
  REC --> PUB --> IDX --> OUT
```

图中 REC 的 `fsync` 返回就是提交点。在它之前的一切死掉都可以丢弃，在它之后的一切都可以从 REC 重建。

**状态（M451，2026-12-06）。** 表中标“提案”的规则都已成立。请求的 `request` 字段与步骤在同一条 WAL 记录里，一次写入，一次 `fsync`，回复仍在它之后；提交点之后组装回复失败时仍走 F2 的回执字段回复。检查点记录的 `receipts` 由 `Persistence` 在轮换时从回执索引取出，包含轮换之前写进旧链的全部键；轮换之后写进新段的键在新链的步骤记录里，回放时加回索引。

#### 4.4.3 拒绝为什么可以单独记

拒绝不改文档状态。被拒绝的请求在提交点之前就停下了，既没有写 WAL，也没有发布任何东西，所以拒绝记录和文档状态之间没有需要保持一致的关系。丢了一条拒绝记录，代价只是同一个键的重试会被重新执行：原因还在时它再被拒绝一次，原因已经消失时（例如内存已经释放）它第一次也是唯一一次生效。两种结果里编辑都至多生效一次，所以丢失拒绝记录只改变重试得到哪一种合法的回答，不改变生效次数。

据此决定，拒绝记录在回复之前追加进请求日志，但不单独 `fsync`。进程崩溃不会丢掉它，因为字节已在页缓存里。只有系统崩溃可能丢掉它，而那时重新执行正是正确的行为。同一个键在请求日志里是拒绝、在某个文档的 WAL 里是提交时，以 WAL 为准，因为 WAL 是文档状态的权威来源。只有提交点之前的失败才算拒绝，例如版本冲突、参数错误和预算不足。`CANCELLED` 与可重试的错误码不记，这与今天的 `keep` 相同（`service.cpp:418-425`），F1 那种结果不明的失败也不记。

#### 4.4.4 崩溃窗口

下表逐个列出杀死点。“重试”指用同一个键、同一份载荷再发一次。“恢复看到什么”一列今天已经成立，“同键重试得到什么”一列是 MK2、MK3 实现以后的行为，今天同样的重试得到的是版本冲突或 `NOT_FOUND`，不是回执。每一行的最后一列都应当是“一次”或者不涉及编辑，这些杀死点也就是 §4.4.9 故障注入测试的杀死点。

| 杀死点 | 恢复看到什么 | 同键重试得到什么 | 编辑生效次数 |
|---|---|---|---|
| 写任何文件之前 | 上一个版本 | `unknown`，重新执行 | 一次 |
| 瓦片包写完，WAL 未写 | 上一个版本，包尾有无引用的瓦片 | `unknown`，重新执行 | 一次 |
| WAL 记录写了一半 | 残尾，按 §4.4.5 截掉 | `unknown`，重新执行 | 一次 |
| WAL 记录写完，`fsync` 之前 | 新版本 | 回放回执，带 `restored: true` | 一次 |
| `fsync` 之后，发布之前 | 新版本 | 回放回执 | 一次 |
| 发布之后，回复之前 | 新版本 | 回放回执 | 一次 |
| 回复发出之后 | 新版本 | 回放回执 | 一次 |
| WAL `fsync` 报错，进程未死 | 截回成功时是上一个版本 | `unknown`，重新执行 | 一次 |
| 检查点临时文件写到一半 | 旧 WAL 与旧包 | 回放回执，键在旧 WAL 里 | 一次 |
| 压缩的两次改名之间 | 新 WAL 与旧包 | 回放回执，键在回执窗口里 | 一次 |
| 轮换的链接记录 `fsync` 之后，后台安装之前（M446） | 旧 WAL 加新段，链完整 | 回放回执，键在旧链的记录里 | 一次 |
| 后台安装中途，同时有新的提交（M446） | 旧链或新检查点，新提交在新段里 | 回放回执 | 一次 |
| 两次改名之后，删除旧段之前（M446） | 新检查点，被删除的包仍被它列出 | 回放回执，键在回执窗口里 | 一次 |
| 恢复截掉残尾之后 | 日志仍用旧 id | `unknown`，重新恢复 | 不涉及编辑 |
| 恢复记录写完，改名之前 | 日志仍用旧 id，末条是恢复记录 | 启动时前滚改名，回放恢复回执 | 不涉及编辑 |
| 恢复的两次改名之间 | 新 WAL 与旧 id 的包 | 启动时前滚改名，回放恢复回执 | 不涉及编辑 |
| 启动时建索引或前滚 | 只读，或幂等的改名 | 下次启动重做 | 不涉及编辑 |
| 第一次建 `journal/` 目录后断电（M455） | 新建的目录项已同步到父目录，文档在 | 回放回执 | 一次 |
| 链接记录 `fsync` 失败且回滚失败（M455） | 旧链，后继段留在目录里，按 §4.4.5 放置或报告 | `unknown`，重新执行 | 一次 |
| 末帧（链接记录）损坏，后继段完好（M455） | 唯一能放置的后继接上，链完整；放不下时报损坏，段全部留下 | 回放回执 | 一次 |
| 请求日志的拒绝写了一半（M455） | 启动时截掉；后面已同步的记录照常读到 | 按那些记录回答 | 不涉及编辑 |
| 丢弃记录写完，删到一半（M455） | 基 WAL 的指纹与记录相同时补做删除，不同或删不掉时留下并报告 | 基 WAL 已删时回放丢弃回执，还在时再删一次 | 不涉及编辑 |

系统崩溃时，没有 `fsync` 的字节和没有同步的目录项都可能丢失，表中“`fsync` 之前”一行会变成“整条记录在，或者残尾，或者整条丢失”。结论仍然是一次，因为记录在时回执就在，记录不在时回执也不在，重试会重新执行。这正是把回执放进提交记录的好处，“恰好一次”不依赖同步级别。同步级别影响的是另一件事，即已经回复“已提交”的编辑在断电后是否还在。今天每次提交只做普通 `fsync`（F5），它在 macOS 上不清空磁盘的写缓存，断电后可能丢失最后几次已确认的提交，页面会看到恢复出的版本比它记得的旧。改成每次 `F_FULLFSYNC` 可以消除这一点，但代价要先在目标机上测，所以 MK14 只测量并记录，暂不改默认值（§4.6）。F3 的目录同步只在新建、删除和改名时发生，次数少，MK14 直接补上。

**状态（M451，2026-12-06）。** 上表各行都已由 `kill_points_*` 两个测试核对（native.md §6.106），47 行的生效次数都是“一次”或者不涉及编辑，结果如下。“记录数”是重启后带这个键的记录条数，检查点的回执窗口也算在内。

| 杀死点 | 操作 | 行数 | 记录数 | 同键重试得到什么 | 生效次数 |
|---|---|---|---|---|---|
| `commit.applied`、`pack.mid_write`、`pack.synced`、`wal.mid_write` | 提交 | 4 | 0 | 执行，版本加一；再次重试回放缓存 | 一次 |
| `wal.written`、`wal.synced`、`commit.published`、`reply.before`、`reply.after` | 提交 | 5 | 1 | `restored: true` 的回执，版本不变 | 一次 |
| `checkpoint.*`：一次压缩、第二次整份压缩、第二次增量压缩、压缩期间的提交 | 压缩 | 21 | 1 | `restored: true` 的回执，键在检查点窗口或段记录里 | 一次 |
| `wal.mid_write` | 撤销 | 1 | 0 | `INVALID_ARGUMENT`，恢复不带撤销历史，无可撤销 | 零次 |
| `wal.written`、`wal.synced`、`commit.published`、`reply.before` | 撤销 | 4 | 1 | `restored: true` 的回执 | 一次 |
| `pack.mid_write`、`pack.synced`、`wal.mid_write` | 新建 | 3 | 没有日志 | 执行，新建一个文档 | 一次 |
| `wal.written`、`wal.synced` | 新建 | 2 | 1 | `restored: true`，带原来的文档 id，日志仍只有一个 | 一次 |
| `wal.mid_write` | 恢复 | 1 | 0 | 正常恢复，残尾截掉 | 不涉及编辑 |
| `wal.written`、`wal.synced`、`recover.renamed`、`reply.before` | 恢复 | 4 | 1 | 启动时前滚改名，重试沿别名恢复同一个日志，回复带 `renamed_to` | 不涉及编辑 |
| `discard.recorded`、`reply.before` | 丢弃 | 2 | 请求日志 1 条 | 启动时补做删除，重试回放丢弃回执 | 不涉及编辑 |

撤销那一行是唯一的“零次”。撤销在写 WAL 之前被杀，恢复出的文档没有历史，同键重试无从撤销，回复 `INVALID_ARGUMENT`；这仍满足“至多一次”，但调用方看到的是拒绝而不是重新执行。

**状态（M455，2026-12-07）。** M451 的评审指出上表在系统崩溃和几处失败路径上不成立，M455 先止损（native.md §6.114）。上表末尾五行是新加的，由下表的测试核对；断电模式按 §4.4.9 的账本在杀死点之后只保留已同步的字节和目录项。

**状态（M457，2026-12-07）。** 盘上格式换成第 2 版（native.md §6.116），崩溃窗口按文件而不是按名字界定：每个日志与包带内部 UUID、文件序号与尝试号，清单 `<uuid>.<代>.jman` 只经 O_EXCL 临时文件、`fsync`、`link`、目录同步发布，创建、恢复、轮换的清单与提交同级同步，后台检查点在设备级同步。提交前被打断的新建不占任何东西，重试用新的文件，不前滚。追加与写包在写到一半抛异常时也先截回原长再抛出，后面的提交不会落在半条记录之后。启动时只有最新清单整份读通（日志无损、包都在且建了索引）才回收旧代与没登记的文件，否则全部留下。

| 杀死点或故障 | 模式 | 测试 | 结果 |
|---|---|---|---|
| `pack.synced`、`wal.written`、`wal.synced`、`commit.published`、`reply.before`、`reply.after` | 断电 | `power_loss_after_each_commit_kill_point_applies_the_commit_once` | 6 行都是一次；`reply.after` 时版本必定是新的 |
| 新数据目录里第一次新建后断电 | 断电 | `power_loss_keeps_a_document_created_in_a_fresh_data_directory` | 文档在 |
| `wal.fsync` 加 `wal.rollback` 于轮换的链接记录 | 失败 | `a_link_whose_rollback_fails_keeps_its_successor` | 后继段留下 |
| 基 WAL 或检查点的末帧翻转一位 | 文件损坏 | `a_damaged_final_link_follows_the_segment_that_holds_later_commits`、`a_damaged_checkpoint_keeps_its_segments_and_says_so` | 前者接上后继，后来的提交都在；后者报损坏，段都留下 |
| `requests.mid_write` 于拒绝，之后同步的丢弃 | `_exit` | `a_torn_rejection_does_not_hide_a_later_discard` | 丢弃在重启后完成，回执可查 |
| 丢弃、id 复用、写入、两次重启 | 正常退出 | `a_discard_does_not_delete_a_later_document_after_two_restarts` | 新文档在 |
| `journal.unlink` 于丢弃 | 失败 | `a_discard_whose_files_cannot_be_removed_is_not_reported_as_done` | 回复不是成功，`health.remove_failed` 列出它 |

#### 4.4.5 残尾与中段损坏

WAL 今天是每行一条 JSON。恢复从头逐行读，遇到没有换行的尾巴或解析不了的一行就停下（`recovery.cpp:116-130`、`:278-279`），`document.recover` 再把文件截到最后一条完好记录之后（`recovery.cpp:813`）。现有测试在后几条记录内每隔七个字节截断一次，确认恢复落在最后一个完整版本（`test_recovery.cpp:203-254`）。瓦片包的每个条目都带长度和 SHA-256，坏条目在恢复时能被识别（`recovery.cpp:288-315`），包的格式不需要改。

WAL 的问题有两个。第一，“停在第一条坏记录”分不清残尾和中段损坏。如果第 3 条记录中间坏了一个扇区，而第 4 到第 40 条完好，恢复会把第 4 到第 40 条一起截掉，而且没有任何提示。第二，坏了却仍能解析的记录会被接受，比如版本号或请求键里的一个数字变了。回执改为从记录推出以后，后一种情况会给出错误的回执。所以 WAL 记录要加长度和校验，这是单独的条目 MK12，排在 MK2 之前。

| 规则 | 内容 |
|---|---|
| 帧格式 | 每行依次是 `R1`、JSON 的字节数、8 位十六进制 CRC-32C 和 JSON，用空格隔开，以换行结尾 |
| 旧格式 | 以 `{` 开头的行按今天的规则读，下一次检查点以新格式重写整个文件 |
| 残尾 | 坏帧之后直到文件尾再没有完好的帧，截到坏帧起点 |
| 中段损坏 | 坏帧之后还能找到完好的帧，不截断，恢复失败并报告位置 |
| 损坏时的文件 | 原样保留，调用方确认以后才截断 |
| 校验算法 | CRC-32C，足以发现撕裂和位翻转，内容寻址仍由瓦片包的 SHA-256 负责 |

中段损坏时保留原文件，对应 SPEC-10 的验收“损坏 checkpoint 不覆盖最后一份可读备份”。恢复失败的回复带损坏的字节位置和最后一个完好的版本，调用方确认要从那里恢复时再带 `truncate_corrupt: true` 调用一次。

**状态（M451，2026-12-06）。** MK12 已按上表实现，F4 已修，根因与帧格式见 [native.md](native.md) §6.106。实现与上表有三处需要说明。

| 规则 | 现在的行为 |
|---|---|
| 帧格式 | `R1 <字节数> <crc> <json>\n`，CRC-32C 只覆盖 JSON；长度不许有前导零，CRC 用小写十六进制 |
| 旧格式 | 以 `{` 开头的行只在文件里第一条带帧的行之前接受，带帧的行之后再出现旧格式的行按坏帧处理；旧版本的 Worker 读不了带帧的日志，降级不受支持 |
| 中段损坏的判定 | 从坏帧起点之后的每个字节位置找 `R1 `，并完整校验长度、换行与 CRC；只靠换行的旧格式文件里的中段损坏仍然分不出来，按残尾处理 |
| 损坏时的回复 | `INTERRUPTED`，`details: {reason: "corrupt", file, offset, last_good_revision}`；`journal.list` 给这个日志加 `damaged: {file, offset}`；启动时清理孤立段文件的那一步遇到损坏的日志就保留全部段文件 |

**状态（M455，2026-12-07）。** 启动时不再清理任何文件（孤立的段与段包、没有 WAL 的包、临时文件），全部留下并由 `journal.list` 的 `health` 报告，页面在 Recover Documents 对话框、状态栏和通知里说明。末帧损坏时 `next` 可能就在那一帧里，回放停下而没有 `next` 时按下表找后继。M457 给每个后继加自描述的头以后，这一步改为读头而不是猜名字。

**状态（M457，2026-12-07）。** 损坏不再触发任何截断：清单记下停止点（文件、偏移、版本、原因），损坏的日志在链里封在最后一条完整记录之后，之后的日志、它们的包和损坏日志自己的包都记在 `retained`（没写完的最后一条不算损坏，它从未得到回复，不单独留下），压缩与关闭都不删它们，只有 Edit > Purge > Recovery Files… 或 Recover Documents 里的 Clean Up… 在列出大小、经过确认以后删除。页面写“Stopped at revision X. Later edits may still exist; original recovery files were kept.”。封好的日志丢了尾部时仍重放丢失之前的记录；最后一帧长度被改大、余下字节里已有换行时算损坏，不算没写完。每条记录先按类型整条校验再改状态，恢复记录只能带改名所需的字段，`time_ms` 必须是不越过 int64 的整数。

| 规则 | 现在的行为 |
|---|---|
| 候选 | 名字是 `<id>-<rev>-<n>.seg`，前缀是这个链用过的 id，版本不小于停下的版本，至少有一个完整的帧 |
| 接上 | 名字里的版本等于停下的版本的候选恰好一个，它的首条记录是下一个版本；版本更大的候选沿它的链接走到 |
| 其他情况 | 按中段损坏处理，`damaged` 多一个 `later_segments` 列出候选，恢复截断时不碰它们 |
| 推断的段 | 只用于恢复，丢弃日志时不删，留下并报告 |
| 截断 | 任何截断（残尾、`truncate_corrupt: true`、请求日志封尾）之前，把 WAL 与瓦片包被截掉的部分复制到 `<file>.cut-<offset>` 并同步，复制失败就不截；这些副本由 `health.kept_files` 报告，不会被删 |
| 页面 | 对话框写“stopped at step N. Later edits may still exist; original recovery files were kept.”，Recover 时带 `truncate_corrupt: true` |

#### 4.4.6 并发重复与键的复用

今天 Dispatcher 让所有写请求串行。作业运行时，新到的写请求进等待队列，作业结束并把回执记进缓存以后才启动下一个（`service.cpp:628-685`）。因此同一个键的第二次请求不会在第一次结束之前执行，轮到它时直接命中缓存。作业运行时只有读路由并行，而提案中的 `request.status` 正是读路由，它不能在请求执行期间回答 `unknown`，否则调用方会用同一个键再发一次。

| 情况 | 现状 | 提案 |
|---|---|---|
| 同键同载荷，第一次还在执行 | 排队，轮到时命中缓存 | 第二次挂在在途表的第一次上，拿到同一份回复，带 `replayed: true` |
| 同键查询，第一次还在执行 | 没有查询方法 | `request.status` 查在途表，回答 `in_progress` |
| 同键不同载荷 | 回放第一次的回复，不比较载荷 | 回复 `IDEMPOTENCY_CONFLICT`，不执行，不记缓存 |
| 等待方的 `deadline_ms` 先到 | 不涉及 | 等待方收到 `DEADLINE_EXCEEDED`，第一次照常执行 |

在途表按请求键登记，在 `begin` 时写入，在 `keep` 之后删除，归 Service 所有，属于 Workspace 上下文（§9.2）。这里选择让第二次请求挂起等待，而不是立即回复一个“执行中”的错误，因为调用方重发同一个请求本来就是为了拿到结果，让它轮询只会多出往返，而串行的 Dispatcher 今天的表现也正是等待。

载荷摘要 `payload_sha256` 只覆盖决定效果的内容，不覆盖逐跳字段。

| 部分 | 计入方式 |
|---|---|
| 方法名 | 原样计入 |
| `payload` | JSON 规范序列化，对象的键按字典序，`Json` 的对象本来就有序 |
| 二进制部分 | 计入它的 SHA-256 |
| `asset_id` | 换成该资产的内容摘要，因为租约 id 在重启后重新编号（§3.1） |
| `document_id` | 不计入，按恢复别名解析以后单独比较（§4.4.7） |
| `request_id`、`trace_id`、`deadline_ms` | 不计入 |

**状态（M451，2026-12-06）。** 在途表没有单独建，Dispatcher 本来就让写请求串行：`request.status` 查正在运行的作业和等待队列里的帧，键在其中就回答 `in_progress`；同键的第二次请求在等待队列里，轮到时命中缓存，拿到同一份回复并带 `replayed: true`。同键不同载荷回复 `IDEMPOTENCY_CONFLICT`，不执行，不记缓存，也不进请求日志。`document_id` 不计入摘要，按上面摘要表的最后一行单独比较：第一次与这一次都带 `document_id` 时，两者沿恢复别名解析后必须相同。

**状态（M458，2026-12-07）。** 在途表建了，归 Service（`slots_`）：带键的请求在任何 I/O 之前占槽，结果由 `settle` 定下后才放开；写入既没成也没撤回时槽留着并标为不明，同键答同样的 `unknown` 错误，`request.status` 答 `uncertain`，直到重启读日志。等待队列在入队时取出键，不再每次查询都解析 JSON。等待方被取消或超时只答它自己，不动第一次。摘要换成第 2 版（native.md §6.120）：直接读请求原文，任何一层重名都拒绝，名字排序，数按精确十进制比较，`1` 与 `1.0` 相同，大整数照原样；资产在声明的路径上（打开的 `asset_id`、置入的 `transaction.operations[*].args.asset_id`）换成内容 SHA-256 与大小，租约不在时答 `NOT_FOUND`，请求也可以直接用 `asset_sha256` 与 `asset_size` 指内容。目标（`scope`）与结果分开存，复制的副本、恢复出的文档不参与比较；非持久的方法复用持久请求的键也冲突。

#### 4.4.7 恢复改写文档 id 与丢弃日志

恢复会给文档换一个新 id（`recovery.cpp:815`），而回执记录里写的是提交时的 id。回执索引因此要维护一张别名表，旧 id 指向新 id，多次恢复形成一条链。别名表必须持久，否则重启以后无从知道 D3 后来叫 D7。提案让 `document.recover` 先在旧 WAL 末尾追加一条恢复记录再改名，这条记录同时也是恢复请求的回执。

| 步 | 动作 | 同步 |
|---|---|---|
| 1 | 回放并截掉残尾 | 截断后 `fsync`，修 F3 |
| 2 | 追加恢复记录，含 `from`、`to`、恢复出的 `revision`、请求键与载荷摘要 | WAL `fsync`，这是提交点 |
| 3 | 先改名 WAL，再改名包 | 改名后同步目录 |
| 4 | 安装文档，发出回复 | 无 |

恢复记录必须带 `revision`，因为今天的回放遇到没有 `revision` 的记录就停下（`recovery.cpp:128`）。回放读到恢复记录时只更新别名，不改文档状态。启动时，在 `reserve_ids`（`recovery.cpp:772-776`）之前先做一次前滚。末条是恢复记录而文件名仍是 `from` 的日志，补做改名。名为 `to` 的 WAL 找不到同名的包而 `from` 的包还在时，补改包名。前滚只做幂等的改名，所以前滚本身被杀也无妨，F7 也随之修掉。回放回执时，记录里的 `document_id` 沿别名链解析到当前 id，回复带当前 id 与 `restored: true`。比较载荷时 `document_id` 也先沿链解析，所以调用方用旧 id 或新 id 重试都算同一个请求。

`journal.discard` 删除的是整个日志，回执不能写进被删的文件，所以它的记录写进 Worker 级的请求日志。与拒绝不同，丢弃记录要在删除之前 `fsync`：先追加 `kind: "discard"` 记录并 `fsync`，再删除 WAL 与包，最后同步目录。启动时，对已有丢弃记录而文件还在的日志补做删除。同一个键重试时回放成功的回复，不再回复 `NOT_FOUND`。

**状态（M451，2026-12-06）。** 按上表实现，F7 已修。恢复记录是 `{kind: "recover", document_id, from, to, revision, journal_id, time_ms, request?}`，追加在旧链的最后一个文件末尾；前滚放在 `Persistence::load_receipts` 里，与建索引共用一次读链，仍在 `reserve_ids` 之前。与上文不同的有三处。第一，丢弃记录是请求日志里的一条回执，`outcome: "discarded"`、`from: <journal_id>`，不是单独的 `kind: "discard"`。第二，恢复的回执不由 Service 直接回放：同键重试时 `document.recover` 自己处理，旧 id 的 WAL 不在就沿别名找到改名后的日志，文档已经打开时回复它的快照并带 `already_open: true`，没有打开时恢复它并带 `renamed_to`，这样重启之后的重试也能拿到文档，而不是一份没有快照的回执。第三，恢复不带撤销历史（§4.6），所以页面在 Worker 重启以后看到的历史只有恢复出的状态和之后的编辑。

**状态（M455，2026-12-07）。** 只凭名字补做删除是错的：id 从最大的现有日志往后编号，日志删光以后会复用，旧的丢弃记录于是删掉新文档。现在丢弃记录多一个 `journal_sha256`，即删除之前基 WAL 的 SHA-256；启动时只有名字还在而且指纹相同才补做删除，没有指纹（M451 写的记录）或指纹不同就留下，`health.undiscarded` 列出它。id 预留也计入请求日志里出现过的 id 和只剩包的名字。删除的每个 `unlink` 与目录同步都检查，删不掉时 `journal.discard` 不回复成功，重启时 `health.remove_failed` 列出它；基 WAL 还在时回执不进索引，同一个键重试会再删一次。M457 换成内部 UUID 以后丢弃按 UUID 退役，名字不再复用。

**状态（M457，2026-12-07）。** 文件不再带公开 id，所以 D-id 不会因为文件名而复用；清单记 `document` 与 `aliases`，冷恢复只挂上已有别名、不写记录，检查点之后别名仍在，别名在改名时压平，多次恢复后仍一步解析。丢弃与关闭按 UUID 退役：退役记录写入之前先把 UUID 挡住，只有确知没写进去的失败才解除；关闭的退役记录带 `keep`，损坏后留下的文件不随关闭删除；清单删不掉或目录同步失败时数据一律留下。旧格式的日志先只读盘点，两份旧日志声称同一个文件、或新旧两个名字下都有非空的包时不接管，未完成的退役点到的文件也不接管；旧格式的丢弃记录从不执行，键带纪元，不降级。

#### 4.4.8 跨文档作业

跨文档作业没有全局的提交点，每一步在自己文档的 WAL 里各自提交（SPEC-02 §10.2 第 4 条）。协调者另有一份作业日志，但它不需要与任何一步原子，因为每一步的结果都能按键从那一步所在文档的日志里查到。为此步骤键要能从作业推出来，而不是随机生成。

| 规则 | 内容 |
|---|---|
| 步骤键 | `<job_id>/<序号>`，补偿步骤为 `<job_id>/<序号>/undo` |
| 作业日志的内容 | 第一步之前写一次，含 `job_id` 与每一步的文档、方法和载荷摘要，并 `fsync` |
| 作业日志的结尾 | 全部步骤结束或补偿结束以后写一条完成记录 |
| 崩溃以后 | 读作业日志，逐步调用 `request.status` |
| 状态为 `committed` | 跳过这一步 |
| 状态为 `unknown` | 用同一个键重发这一步 |
| 状态为 `rejected` | 停下，按倒序补偿已提交的步骤 |
| 补偿 | 本身是带键的步骤，在各自文档里提交，所以补偿也恰好一次 |
| 作业日志的位置 | 与数据目录一样持久，MK10 决定由 Worker 还是后端保存 |

页面内存与 `localStorage` 都不能保存作业日志，因为前者随页面消失，后者不保证写入顺序与落盘。

#### 4.4.9 故障注入测试

SPEC-10 §6 的第一条验收是“在 commit 每个 I/O 阶段强制杀死 Worker，重启后状态一致”。§4.4.4 的崩溃窗口表把它展开成一组具体的杀死点，测试按下表实现。

| 部分 | 做法 |
|---|---|
| 钩子 | 原生代码在每个杀死点调用 `fault_point`，只在测试构建的 CMake 选项打开时编译进去，发布构建里不存在 |
| 杀死方式 | 测试 `fork` 出子进程运行 Service，子进程第 n 次到达指定杀死点时调用 `_exit`，不跑析构函数，也不 `fsync` 其他文件，效果等同 SIGKILL |
| 撕裂写入 | `pack.mid_write` 与 `wal.mid_write` 两个点只写出一半字节再 `_exit` |
| 未到达 | 子进程正常退出说明杀死点没有被走到，测试失败，不算跳过 |
| 重启 | 父进程在同一个数据目录上构造新的 Journal、Kernel 与 Service，恢复日志，再用同一个键、同一份载荷重试 |
| 断言 | 版本恰好比基线多一，带这个键的记录恰好一条，各图层瓦片的 SHA-256 与不杀进程的参照运行相同，再次重试回放同一份回执 |
| 系统崩溃 | 测试构建的 Journal 记下每个文件已 `fsync` 的长度和未同步的目录操作，模拟断电时截到已同步长度并撤销未同步的改名，用来验证 F3 与 F5 |

| 杀死点 | 位置 | 覆盖的操作 |
|---|---|---|
| `commit.applied` | 候选状态算完，写包之前 | 提交 |
| `pack.mid_write` | 包写了一半 | 提交、撤销、新建、打开 |
| `pack.synced` | 包 `fsync` 之后，写 WAL 之前 | 提交、撤销、新建、打开 |
| `wal.mid_write` | WAL 记录写了一半 | 提交、撤销、新建、打开、恢复 |
| `wal.written` | WAL 写完，`fsync` 之前 | 提交、撤销、新建、打开、恢复 |
| `wal.synced` | WAL `fsync` 之后，发布之前 | 提交、撤销、新建、打开、恢复 |
| `commit.published` | 发布之后，压缩之前 | 提交、撤销 |
| `checkpoint.temp` | 临时文件写完，改名之前 | 压缩 |
| `checkpoint.renamed` | WAL 改名之后，包改名之前 | 压缩 |
| `checkpoint.rotated` | 链接记录 `fsync` 之后，后台安装之前（M446） | 压缩 |
| `checkpoint.installed` | 两次改名之后，删除旧段之前（M446） | 压缩 |
| `checkpoint.retiring` | 删了一个旧段 WAL 之后（M446） | 压缩 |
| `checkpoint.retired` | 删除与目录同步之后（M446） | 压缩 |
| `recover.renamed` | 恢复的 WAL 改名之后，包改名之前 | 恢复 |
| `discard.recorded` | 丢弃记录 `fsync` 之后，删除之前 | 丢弃 |
| `reply.before` | 回复写出之前 | 全部 |
| `reply.after` | 回复写出之后 | 全部 |
| `requests.mid_write`（M455） | 请求日志的记录写了一半 | 拒绝、丢弃 |
| `requests.fsync`、`requests.rollback`（M455） | 请求日志 `fsync` 失败、截回失败 | 拒绝、丢弃 |
| `requests.temp`、`requests.renamed`（M455） | 请求日志改写的临时文件写完、改名之后 | 启动 |
| `journal.unlink`、`remove.dir_sync`（M455） | 删除一个文件、删除后的目录同步失败 | 关闭、丢弃 |
| `dir.parent`（M455） | 新建目录后同步父目录失败 | 第一次写日志 |
| `digest.asset`（M455） | 计算载荷里资产的摘要；拒绝时不应走到 | 拒绝 |

**状态（M443）。** 钩子、`fork` 框架和“未到达即失败”已实现（`native/tests/document/kernel/test_kill_points.cpp`，`native/tests/support/fault_points.cpp`），每行的结果见 native.md §6.101。还没做的部分如下，它们不靠假数据补上。

| 部分 | 状态 | 等什么 |
|---|---|---|
| `commit.applied`、`pack.*`、`wal.*`、`commit.published`、`reply.*` 对提交 | 已测，版本与记录数与 §4.4.4 一致 | 无 |
| 同样的点对撤销 | 已测版本与记录数；恢复不带撤销历史，所以不重试 | 无 |
| 新建 | 已测 `pack.*`、`wal.*`：日志在或不在，在时恢复为版本 0 | 无 |
| `checkpoint.temp`、`checkpoint.renamed` | 已测版本与瓦片；M451 起检查点带回执窗口，键在其中 | 无 |
| 后台压缩（M446） | 已测 19 行：一次压缩、第二次整份压缩、第二次增量压缩在 `checkpoint.rotated` 到 `checkpoint.retired` 各点，以及后台线程停在四个点时的新提交，见 native.md §6.103 | 无 |
| 同键重试回放回执 | M451 已测：40 行提交、压缩、撤销与新建，记录数与重试结果见 §4.4.4 的状态表 | 无 |
| `recover.renamed`、`discard.recorded` | M451 已测，另加恢复的 `wal.*` 与两者的 `reply.before`，共 7 行 | 无 |
| 打开文档 | 待做 | 打开走后端资产，框架要能在 `fork` 里准备资产 |
| 系统崩溃模拟 | M451 做了文件层面的三种：末扇区清零（长度已写、数据没到盘）、中段一个字节翻转或一段清零、末条记录内逐字节截断。M455 加了持久账本：`sync_file` 成功后的屏障钩子按 inode 记下文件的字节与目录的名字 → inode 边，子进程被杀以后只沿持久的边建出新树，再在新树上重启（native.md §6.114） | 只丢弃未同步数据的情形已测；“允许的未同步前缀”与改名新旧两种结果的枚举、`fsync` 报 EIO 时的两种结果待做 |

**状态（M457，2026-12-07）。** `test_journal_cutover.cpp` 有 20 个测试，用持久账本切断：请求日志 4096、8192、8193 行与改写各点被杀，接管旧日志在 `manifest.temp`、`manifest.linked`、`manifest.published` 被杀，关闭与丢弃在记录处与第一次删除处被杀后启动时再在删除处被杀，检查点装好以后检查点损坏，接管后的丢弃在删清单之后被杀，追加在写到一半与写完时抛异常，新建与检查点各阶段内存不足。每个被杀的用例都要求子进程确实停在那一点，否则失败。账本仍只模拟“未同步的全部丢失”，允许的未同步前缀与改名两种结果的枚举没有做。

**状态（M460，2026-12-07）。** 账本按名字取断电时的旧样子或新样子（同一目录里的改名整体取一边），只增长的文件可以留下未同步部分的任意前缀，`fsync` 报 EIO 时按到了盘与没到盘各跑一次；故障点多了按次数让分配失败的模式。`test_durability_matrix.cpp` 用这些补完了设计的测试矩阵：请求日志 4096、8192、8193 行经真实请求写成，重写的三处被杀与目录同步失败，启动中被杀两次再干净启动两次，每一处目录屏障、删除与截断失败后重试再断电，提交、新建与检查点的杀点各 8 种断电取法，WAL 同步报 EIO；打开有了单独的杀点行。合入前的评审又补了启动时目录或请求日志同步不了就什么也不删、完整的坏行算损坏、截短之前副本先落盘、截断恢复保留旧布局的文件几处。找到并修掉的见 native.md §6.121。

### 4.5 线上协议提案

| 提案 | 内容 |
|---|---|
| 新方法 `request.status` | 读路由，`{idempotency_key}` 返回 `{status, method?, document_id?, revision?, transaction_id?, error?: {code}}` |
| `request.status` 的第四种状态 | `in_progress`，键在在途表里（§4.4.6） |
| 新错误码 `IDEMPOTENCY_CONFLICT` | 同一个键配不同载荷，不可重试，不记缓存（§4.4.6） |
| 重启后的重放回复 | `edit.*` 回复 `{transaction_id, revision, journal_id, replayed: true, restored: true, document_id}`，文档已打开时附当前 `snapshot`，不带 `affected` |
| protocol.md §2 | “Worker 保留最近 256 个键”改为“内存保留 256 个完整回复，日志保留已提交请求的回执记录” |
| protocol.md §7 记录字段 | WAL 记录加请求键与载荷摘要，检查点记录加回执窗口（§4.3） |
| protocol.md §7 分帧 | 每行加 `R1`、长度与 CRC-32C 前缀，中段损坏不截断（§4.4.5） |
| protocol.md §7 恢复 | 恢复先写恢复记录再改名，启动时前滚（§4.4.7） |
| `document.recover` 的损坏回复 | `INTERRUPTED`，`details` 带损坏位置与最后完好的版本，`truncate_corrupt: true` 时截断后恢复 |
| `journal.discard` 的重试 | 同一个键回放成功的回复，不再回复 `NOT_FOUND`（§4.4.7） |
| protocol.md §9 第 1 条 | 键的作用域从一个 Worker 会话扩大到一个数据目录 |
| 页面提交队列 | 收到“worker exited”且文档恢复以后，对在途请求的键调用 `request.status`，`committed` 时按恢复的回执刷新，而不是报失败 |

**状态（M451，2026-12-06）。** 上表都已写进 protocol.md，有两处不同。重启后的重放回复不附快照，带 `partial: true`，页面读 `document.snapshot`。页面提交队列只记下 Worker 退出时正在执行的那一次提交（预览与合并提交除外），文档恢复以后查 `request.status`：`committed` 时什么也不做，因为恢复出的版本已经包含它；`unknown` 时把同一个事务用同一个键在恢复出的文档上提交一次；`rejected` 时在恢复通知里说明。排在它后面的提交不重试。

**状态（M455，2026-12-07）。** 页面重发时丢了 `channel` 与合并标志，排在后面的提交被吞掉，`in_progress` 被当成终态。现在页面记下当初构造好的事务对象，只换 `document_id`，键与 `expected_revision` 不变；参数里有 `asset_id` 的事务不重发，因为租约随 Worker 消失，通知里说明要重做；排在后面的提交逐条报告（已发出的照样查询，没发出的写“was waiting and was not applied”）；`in_progress` 每 250 ms 再问，最多 20 次。保存序列化后的字节与 Blob、逐字节重发、Place 与打开发内容地址归 M458。

**状态（M458，2026-12-07）。** 页面发出提交时把事务序列化一次，二进制部分存成不可变的 Blob，重发时原样发送，只换两处文档 id，摘要不计它们。一个提交丢失后队列冻结，后面的不再发送；恢复的文档在界面上出现之前就在自己的队列里排好接手的任务，新的编辑排在它后面。等待中的编辑只在前面的都已在图里时才重新构建并提交，否则报告被挡住，不挪到别的版本上。置入与打开按内容寻址，置入保留选中的文件，重发前重新上传并核对 SHA-256 与大小。`uncertain` 报告无法确认，不重发。恢复进行中 Worker 再次退出时（M460），正在接手的编辑连同后面的原样留在恢复的文档的队列里，下一遍恢复再处理，已经收到答复、回执还没应用完的也按发出时的键处理；协调者在一遍进行中收到新的丢失时再跑一遍，第二遍按旧 id 逐个恢复，只跳过已在新 Worker 上打开的文档。

### 4.6 暂不做

| 内容 | 触发条件 |
|---|---|
| 跨文档作业协调者与补偿 | 出现第一个一次改多个文档的命令，或阶段 2 开始 |
| 恢复撤销历史 | SPEC-10 另行要求；本文的回执不依赖撤销历史 |
| 回执签名或跨机器的请求键 | 对外 Agent 接口恢复（审查报告 T10） |
| 每次提交改用 `F_FULLFSYNC` | MK14 在目标机测出代价以后，或出现断电丢失已确认提交的报告（§4.4.4） |

### 4.7 验收

这些验收都不需要外部 Agent。原生服务测试可以在同一个临时数据目录上先后构造两套 `Journal`、`AssetStore`、`Kernel` 与 `Service`，用来模拟 Worker 重启，现有的恢复测试就是这样做的（`native/tests/document/kernel/test_recovery.cpp`）。

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| R1 | 提交一次，重建 Service，用同一个键重试 | 回复带 `restored: true`，版本与首次相同，文档只多一步 | 原生服务测试 |
| R2 | 撤销一次，重建 Service，用撤销的键重试 | 不再撤销第二次，状态 `committed` | 原生服务测试 |
| R3 | 连续提交 300 次越过内存缓存容量，并触发一次检查点压缩，然后查询第一个键 | 状态 `committed`，版本正确 | 原生服务测试 |
| R4 | 内存预算不足的 `image.place` 被拒绝，重建 Service 后查询 | 状态 `rejected`，错误码 `OUT_OF_BUDGET` | 原生服务测试 |
| R5 | 第二步引用不存在的图层，整笔失败 | 像素、历史与版本都不变（SPEC-02 §10.3） | 原生服务测试 |
| R6 | 在编辑器里提交时杀掉 Worker，等待恢复 | 页面不报“提交失败”，历史里只有一次该操作 | e2e，需开发会话 |
| R7 | 对 `edit.commit` 在 §4.4.9 的每个杀死点杀死 Worker，重启、恢复、同键重试 | 版本恰好多一，带该键的记录一条，瓦片摘要与参照运行相同 | 原生服务测试，故障注入 |
| R8 | 对撤销、重做、新建、复制与打开做 R7 | 版本恰好多一，带该键的记录一条，瓦片摘要与参照运行相同 | 原生服务测试，故障注入 |
| R9 | 在压缩的两个杀死点杀死 Worker，再用压缩前最后一次提交的键重试 | 回执从检查点的回执窗口回放，状态与参照运行相同 | 原生服务测试，故障注入 |
| R10 | 在恢复与丢弃的杀死点杀死 Worker，重启后同键重试 | 启动前滚以后回放恢复或丢弃的回执，没有 `NOT_FOUND`，也没有瓦片缺失 | 原生服务测试，故障注入 |
| R11 | 同一个键改一个参数重发 | 回复 `IDEMPOTENCY_CONFLICT`，文档不变 | 原生服务测试 |
| R12 | 提交作业执行时用同一个键重发，并查询状态 | 重发拿到同一份回复，查询为 `in_progress` | 原生服务测试 |
| R13 | 在末条记录内逐字节截断 WAL | 恢复截到上一条记录 | 原生服务测试 |
| R14 | 把中间一条记录改一个字节 | 恢复失败并报告位置，文件不变 | 原生服务测试 |
| R15 | 注入 WAL `fsync` 失败 | 记录被截回，下一次提交的版本正确，恢复状态与内存相同（M443 通过） | 原生服务测试，故障注入 |
| R16 | 注入发布之后的回复组装失败 | 回复为只含回执字段的成功回复，同键重试回放它（M443 通过） | 原生服务测试，故障注入 |

## 5. 依赖、失效与派生缓存

### 5.1 三种标识与它们的寿命

ARCH §11.2 说显示代数、对象身份和派生缓存键各有不同寿命。代码里实际有七种看起来相近的标识，把它们分清楚是 T03 那个缺陷的根本修法：PSD 写出器用显示代数判断能否复用源块，撤销产生新代数，于是源块被丢掉（`native/src/document/psd/psd_document.cpp:462-469`）。

| 标识 | 例子 | 作用域 | 什么时候变 | 是否持久 | 允许的用途 | 不允许的用途 |
|---|---|---|---|---|---|---|
| 显示代数 | `Layer::generation` | 一个文档 | 每次像素或蒙版变化，包括撤销与重做 | 随日志恢复 | 让视口与缩略图失效 | 判断源块能否复用，跨文档比较 |
| 文档版本 | `Document::revision` | 一个文档 | 每次提交、撤销、重做 | 随日志恢复 | 乐观并发检查、回执 | 比较内容是否相同 |
| 对象 id | `Layer::id` | 一个文档 | 新建对象时 | 随日志，复制文档时原样复制 | 在文档内寻址 | 不带文档 id 的跨文档键 |
| 对象身份 | `objectId` 与内容身份（M442） | 工程 | 换源、换链接 | 随日志与 PSD | 源块复用、跨域引用 | 刷新显示 |
| 内容版本 | `SmartFile::digest` | 全局 | 字节变化 | 是 | 固定引用、派生缓存键 | 无 |
| 派生缓存键 | 本节 §5.3 | 缓存 | 任一输入变化 | 可选 | 命中缓存 | 无 |
| 传输租约 | `asset_id` 的 `A<n>` | 一个 Worker 进程 | 释放或 120 秒未用 | 否 | 上传、导出、分块读 | 任何持久引用 |

显示代数由每个文档的时钟分配（`native/include/editor/document/document.hpp:61`、`:178`，`native/src/document/document.cpp:316`），恢复时从日志读回并把时钟推到最大值（`native/src/document/kernel/recovery.cpp:453-454`）。复制文档会连同对象 id 与代数时钟一起复制（`native/src/document/kernel/kernel.cpp:154-160`），所以两个文档可以有 id 相同、代数相同而内容不同的图层，任何只用图层 id 做键的跨文档缓存都会串（§9）。

### 5.2 现有缓存与它们的键

| 缓存 | 位置 | 键 | 判断 |
|---|---|---|---|
| PSD 源块复用 | `native/src/document/psd/psd_document.cpp:462-469` | `generation` 与若干版本号 | 错误，M442 改为内容身份与链接身份 |
| 蒙版与溢出区读缓存 | `native/src/document/kernel/read_cache.cpp:11-58` | 源对象的 `shared_ptr` 地址 | 正确，但一个 Kernel 只有一份，跨文档共用一个槽 |
| 校样色域警告 | `native/include/editor/document/kernel/readers.hpp:58-59` | 文档配置摘要、校样配置内容摘要、意图、BPC、尺寸 | 正确，M445 起是 `Readers` 的成员，每个 Kernel 一份（N3） |
| 页面缩略图 | `apps/editor-ui/src/session/thumbs.ts:87` | 图层 `generation` | 正确，挂在 `DocumentSession` 上 |
| GPU 页上传 | `apps/editor-ui/src/render/gpu/pageStreamer.ts:54`、`:87` | 页面自增的上传代数 | 正确，挂在 `DocGpu` 上 |
| 操控变形网格 | `apps/editor-ui/src/actions/transform/puppet.ts:17-28` | 草稿里的覆盖率对象 | 正确，M445 起挂在按文档停放的草稿上（N1） |
| 磁性套索边缘 | `apps/editor-ui/src/session/magnetic.ts:10-19` | 文档 id 与版本 | 键正确，但模块级单槽 |

### 5.3 契约：失效记录与派生缓存键

失效从源出发向外传播。图像阶段只有空间区域，回执里的 `affected` 已经按对象列出变化的矩形（`native/include/editor/document/document.hpp:191-200`，页面类型见 `apps/editor-ui/src/model/wire/snapshot.ts:98-115`）。带邻域的效果（模糊半径、图层样式的扩展）先把区域按邻域扩大，这与现在的核宽扩展规则相同（protocol.md §9 第 6 条）。时间区间是阶段 2 才有的维度，字段先留出来。

| 字段 | 含义 | 图像阶段的来源 | 标记 |
|---|---|---|---|
| `source` | 变化的源：对象身份或 `AssetRef` | 回执的 `affected.objects` | 提案 |
| `from_version` | 变化前的内容版本 | 对象身份（M442） | 提案 |
| `to_version` | 变化后的内容版本 | 对象身份（M442） | 提案 |
| `regions` | 每个受影响对象的矩形，已按邻域扩大 | `affected.rects` | 提案 |
| `time` | 受影响的时间区间，缺省表示全部时间 | 图像阶段总是缺省 | 提案 |
| `reason` | `edit`、`relink` 或 `update` | 事务类型 | 提案 |

派生缓存键由五部分组成，每一部分都只描述“算出这个结果需要什么”，因此同样的输入在撤销、恢复或另一个文档里都会得到同样的键。

| 组成 | 内容 | 为什么需要 |
|---|---|---|
| 源 | 源对象的内容版本 | 内容不变，结果不变 |
| 参数 | 效果或算子参数的规范化摘要 | 同一源，不同参数 |
| 颜色配置 | 输出的 `ColorDesc` 与校样设置（§6.8） | 同一像素，不同色彩管理 |
| 质量 | 金字塔层级或质量档 | 预览与导出分开 |
| 范围 | 瓦片或区域，以及时间区间 | 局部求值 |

由此得到三条规则。持久的或跨文档的派生缓存，键里不得出现显示代数、文档版本、对象 id 或传输租约。会话内的显示缓存可以用显示代数做快速判断，但这个缓存必须挂在所属文档的上下文上，随文档关闭而释放（§9）。只按图层 id 做键的缓存，键里必须同时带文档 id，并说明哪个事件让它失效。

### 5.4 暂不做

| 内容 | 触发条件 |
|---|---|
| 跨文档、跨领域的依赖图与跟随者列表 | 阶段 2 的资产目录 |
| 时间区间的传播与时间邻域扩展 | 第一个带时间的领域进入工程 |
| 持久的派生缓存（落盘） | 阶段 3 测量证明重算是瓶颈 |

### 5.5 验收

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| D1 | 外链智能对象栅格化再撤销，或在另一个图层上填色，再另存 PSD | 源块写回，撤销前后内容身份相同（SPEC-01 §10.3）。M442 起链接智能对象拒绝直接填色，所以不能在它上面填色 | 原生服务测试（`test_psd_smart.cpp`、`test_psd_kept.cpp`） |
| D2 | 对一个调整层改参数再撤销，比较派生缓存键 | 撤销后的键与改之前相同，显示代数不同 | 原生单元测试 |
| D3 | Image ▸ Duplicate 之后在两个文档里各开一次操控变形 | 各自的网格来自各自的像素（N1 的验收） | 页面单元测试（`apps/editor-ui/src/actions/transform/puppet.test.ts`，M445 通过） |
| D4 | 两个 Kernel 各请求一次相同的校样 LUT | 第二个 Kernel 的首次回执 `reused` 为 false，LUT 字节相同（N3 的验收） | 原生服务测试（`native/tests/document/test_color_service.cpp`，M445 通过） |

## 6. 时间、采样与格式描述

### 6.1 现有代码

Worker 里没有时间类型。图像文档在各领域眼里是不随时间变化的源，原有图层不需要逐帧存储（审查报告 §8.2），所以图像阶段对时间的唯一要求是：带时间的请求可以把图像当作在任何时刻都相同的源来读。颜色方面，文档带一份 ICC 配置（`native/include/editor/document/document.hpp:134`，`native/include/editor/color/color_profile.hpp:27-35`），像素读回的回复已经写明格式与 alpha 规则（`native/src/worker/methods/read.cpp:61-66`）。

### 6.2 为什么不用浮点秒

四个领域要在同一条时间轴上对齐视频帧、音频采样、关键帧和图像序列。用浮点秒表示时间，问题主要不在误差有多大，而在边界判断会翻转：某一时刻属于哪一帧，从哪个采样开始，两个时刻是否相等。这些判断只要差一个最低位就会得出不同的整数，而且结果随运算顺序、编译器和设备而变，页面用 double，GPU 着色器多半用 float32。

29.97 帧每秒的帧长是 1001/30000 秒，23.976 帧每秒是 1001/24000 秒。两者的分母含因子 3 和 5，写成二进制是无限循环小数，double 只能存一个近似值。下表在 double 上按常见写法计算帧号与起始采样，范围是 29.97 帧每秒的一小时，即 107893 帧，d 是 double 里的 1001/30000，参照值用有理数精确计算。

| 计算 | 判错的帧数 | 第一次判错 |
|---|---|---|
| 帧号 floor(n × d / d) | 1944 | 第 31 帧，算得 30.999999999999996 |
| 逐帧累加 t 后求帧号 floor(t / d) | 47121 | 第 6 帧 |
| 逐帧累加 t 后求 48 kHz 起始采样 floor(t × 48000) | 9423 | 第 10 帧 |
| 逐帧累加 t 后求 44.1 kHz 起始采样 floor(t × 44100) | 471 | 第 300 帧 |

累计误差本身在 double 上很小，在 float32 上就不能接受了。下表是逐帧累加 29.97 帧每秒帧长的结果。

| 表示 | 累加的帧数 | 约合时长 | 累计误差 | 折合 48 kHz 采样 |
|---|---|---|---|---|
| double | 107892 | 1 小时 | 1.9 纳秒 | 0.0001 个 |
| double | 2589410 | 24 小时 | 5.6 微秒 | 0.27 个 |
| float32 | 1798 | 1 分钟 | 0.54 毫秒 | 26 个 |
| float32 | 107892 | 1 小时 | 2.7 秒 | 129536 个 |

float32 还有分辨率的问题。从 256 秒起，相邻两个可以表示的时刻相差 1.46 个 48 kHz 采样，所以 4 分 16 秒以后它已经无法指名每一个采样。

其余几种数据有同样的边界问题，有理时间把它们都变成整数运算。

| 数据 | 浮点秒的问题 | 有理时间的做法 |
|---|---|---|
| 音频剪辑 | 29.97 帧每秒的一帧是 1601.6 个 48 kHz 采样，或 1471.47 个 44.1 kHz 采样，切点要落在整数采样上 | 端点按 §6.5 取整，5 帧正好 8008 个 48 kHz 采样，100 帧正好 147147 个 44.1 kHz 采样 |
| 帧间关键帧 | 第 300 帧之后三分之一帧的时刻 (300 + 1/3) × 1001/30000 秒存不准 | 用时基 1001/90000 存值 901，与帧的时刻交叉相乘比较 |
| 小数帧率的图像序列 | 第 i 个文件的时刻 i × 1001/24000 秒同样存不准 | 文件序号就是值，时基是 1001/24000 秒 |
| NTSC 丢帧时间码 | 把时间码当作时间，会把被跳过的标签当成真实的帧 | 时间码只是帧号的显示格式，与帧号互换都是整数运算 |

丢帧时间码需要多说一句。29.97 帧每秒的视频如果按每秒 30 个标签计时间码，每小时比墙钟慢 3.6 秒。丢帧时间码在每分钟开头跳过 `;00` 和 `;01` 两个标签，逢十的分钟除外，每小时一共跳过 108 个标签，剩下的误差约为 0.108 帧，即每小时 3.6 毫秒。它跳过的是标签而不是帧，所以不能当作时基。时间轴上存的永远是帧号，时间码只在显示和交换文件时从帧号算出来。

另一种常见做法是全局只用一个很细的刻度，例如每秒 705600000 个刻度（flicks）。它能整除 24、25、30、30000/1001 与 24000/1001 帧每秒的帧长，也能整除 44.1、48 与 96 kHz 的采样间隔，却不能整除电影转 NTSC 时常见的 47.952 kHz 降速音频（705600000 / 47952 不是整数），而且按采样访问音频时每次都要先乘一次。所以本文让每条时间轴带自己的有理时基，只在边界上精确换算。

### 6.3 契约：有理时间

时间用整数值加有理时基表示。时基是“每个刻度多少秒”，不是“每秒多少帧”，两者互为倒数。ARCH §11.3 的 `rate_num`、`rate_den` 写的是帧率，本文改用时基（§11 第 4 条）。

| 类型 | 字段 | 约束 | 标记 |
|---|---|---|---|
| `Rational` | `num`、`den`，均为 int64 | `den > 0`，约到最简 | 提案 |
| `Time` | `value`（int64）、`base`（`Rational`） | `base` 是每刻度的秒数 | 提案 |
| `TimeRange` | `start`、`end`（int64），共用一个 `base` | 左闭右开，`start <= end` | 提案 |

| 时间轴 | 时基 | 一个刻度 |
|---|---|---|
| 29.97 帧每秒视频 | 1001/30000 秒 | 一帧 |
| 48 kHz 音频 | 1/48000 秒 | 一个采样 |
| 静态图像 | 无 | 所有时刻相同 |

```cpp
struct Rational {
  std::int64_t num = 0;
  std::int64_t den = 1;
};

struct TimeRange {
  std::int64_t start = 0;
  std::int64_t end = 0;
  Rational base;
};

std::int64_t rescale_floor(std::int64_t value, Rational from, Rational to);
std::int64_t rescale_ceil(std::int64_t value, Rational from, Rational to);
```

### 6.4 一套类型服务六种数据

同一组 `Rational`、`Time` 与 `TimeRange` 覆盖四个领域里所有带时间的数据，区别只在值的含义和时基。

| 数据 | 值的含义 | 时基 | 区间 |
|---|---|---|---|
| 静态图像 | 不随时间变化 | 无 | 全部时刻 |
| 图像序列 | 文件序号 | 声明的帧长，例如 1001/24000 秒 | [首个序号, 末个序号 + 1) |
| 视频帧 | 帧号 | 帧率的倒数，例如 1001/30000 秒 | [入点, 出点) |
| 音频采样 | 采样号 | 采样率的倒数，例如 1/48000 秒 | [入点, 出点) |
| 合成关键帧 | 合成时间轴上的刻度 | 合成帧长，帧间关键帧用它的整数分之一 | 单个时刻 |
| 矢量动画关键帧 | 路径控制点所在的刻度 | 合成帧长，帧间关键帧用它的整数分之一 | 单个时刻 |

静态源的“全部时刻”用一个专门的标记表示，而不是用 int64 的最大值和最小值，换算时原样保留，以免溢出检查把它当成错误。图像文档今天就是这种源：带时间的求值请求在任何时刻读它，读到的都是同一个已提交版本，所以图像阶段不需要任何时间字段也能参与跨域求值。

### 6.5 换算规则

换算 `value × from / to` 用 128 位整数中间值计算（GCC 与 Clang 的 `__int128`，C++17 即可，ADR-010），结果超出 int64 时报错，不截断。区间的两端各自独立换算，从粗时基到细时基时两端都向下取整。因为相邻区间共用同一个端点，而同一个端点总是换算成同一个整数，所以首尾相接的区间换算后仍然首尾相接，既不重叠也没有缝。反方向（从采样边界找帧）用向上取整：结果是第一个起始采样不早于该边界的帧。这样帧到采样再到帧的往返是精确的。

在领域的交界处按下表处理。各条规则的共同点是：时间在整个时间域里保持为整数和有理数，只在离开时间域的那一步才变成浮点数，例如交给缓动曲线的插值参数和界面上显示的秒数。

| 边界 | 规则 |
|---|---|
| 帧区间到采样区间 | 两端各自向下取整 |
| 采样边界到帧 | 向上取整，得到第一个起始采样不早于该边界的帧 |
| 帧的求值时刻 | 帧 n 在它的起点 n × 时基求值 |
| 关键帧与帧比较 | 两个有理数交叉相乘，用 128 位整数比较 |
| 关键帧之间的插值参数 | 先按有理数算出 (t − t0) / (t1 − t0)，最后一步才转成 double |
| 静态源 | 任何时刻都读同一个版本，区间不参与换算 |
| 显示 | 秒数与时间码只从整数算出，从不反向写回时间轴 |

### 6.6 算例：第 300 帧起的 90 帧

这是第一份跨域夹具的切点（ARCH §11.5）。一帧对应 48000 × 1001 / 30000 = 1601.6 个采样，即帧号乘以 8008/5。

| 量 | 帧 | 秒 | 采样 |
|---|---|---|---|
| 起点 | 300 | 10.01 | 480480 |
| 终点（不含） | 390 | 13.013 | 624624 |
| 长度 | 90 | 3.003 | 144144 |

两端都恰好是整数，因为 300 与 390 都是 5 的倍数。

### 6.7 算例：不能整除的单帧切点

在第 301 帧处切开，切点不落在整数采样上。按 §6.5 的规则，第 301 帧的起点是 floor(301 × 8008 / 5) = floor(482081.6) = 482081。

| 片段 | 帧区间 | 采样区间 | 采样数 |
|---|---|---|---|
| 前段 | [300, 301) | [480480, 482081) | 1601 |
| 后段 | [301, 390) | [482081, 624624) | 142543 |
| 合计 | [300, 390) | [480480, 624624) | 144144 |

反向换算 ceil(482081 × 5 / 8008) = ceil(300.9996) = 301，回到原来的帧。连续五帧的采样数依次是 1601、1602、1601、1602、1602，合计 8008，正好等于五帧的精确长度。

如果改成逐帧取整再累加，每帧 round(1601.6) = 1602，结果会漂移。

| 做法 | 90 帧的终点采样 | 误差 | 一小时的误差 |
|---|---|---|---|
| 两端按绝对帧号换算 | 624624 | 0 | 0 |
| 逐帧取整再累加 | 624660 | 多 36 个采样，0.75 毫秒 | 约 43157 个采样，0.9 秒 |

### 6.8 契约：颜色描述

颜色描述跟着缓冲区走（§7.2），也是派生缓存键的一部分（§5.3）。字段要能同时描述今天的 ICC 文档和以后的视频帧。

| 字段 | 取值 | 图像阶段的值 | 标记 |
|---|---|---|---|
| `primaries` | `srgb`、`display_p3`、`bt2020`、`icc` | 由 ICC 配置推出，推不出时为 `icc` | 提案 |
| `transfer` | `srgb`、`linear`、`bt709`、`pq`、`hlg`、`icc` | 同上 | 提案 |
| `matrix` | `rgb`、`bt709`、`bt2020nc` | `rgb` | 提案 |
| `range` | `full`、`limited` | `full` | 提案 |
| `alpha` | `none`、`straight`、`premultiplied` | Worker 瓦片与读回为 `straight` | 提案 |
| `icc` | 配置摘要 | `ColorProfile::hash` | 提案 |

`alpha` 必须显式写出，因为同一份像素在不同阶段确实用不同约定：Worker 的瓦片和 `layer.read` 回复是直通 alpha，而缩放取平均和多数 GPU 滤镜在预乘颜色上计算（protocol.md `layer.read` 一行，[gpu.md](gpu.md) §6）。印前原墨（双色调油墨、专色通道）不是颜色描述的一种取值，它随印版通道保存在文档里（`DocState::duotone`、`channels`），这与 ARCH §11.2 的边界一致。

### 6.9 暂不做

| 内容 | 触发条件 |
|---|---|
| 页面侧的时间类型 | 页面出现时间线界面 |
| 可变帧率与时间重映射 | 剪辑域立项 |
| 色度子采样与 YUV 平面布局的实际使用 | 第一条视频解码链路（阶段 3） |

### 6.10 验收

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| T1 | §6.6 的切点换算 | 采样区间 [480480, 624624)，144144 个 | 原生单元测试 |
| T2 | §6.7 的单帧切点，再对 [300, 390) 逐帧求和 | 每个切点往返精确，逐帧采样数之和等于 144144 | 原生单元测试 |
| T3 | 换算接近 int64 上限的值 | 报错，不截断 | 原生单元测试 |
| T4 | 读 sRGB、Display P3 与灰度文档的颜色描述 | 字段与配置一致，`alpha` 为 `straight` | 原生单元测试 |
| T5 | 对 29.97 帧每秒一小时内的每一帧，先求起点时刻再反查帧号 | 107893 帧全部回到自身 | 原生单元测试 |
| T6 | 丢帧时间码与帧号互换，覆盖 24 小时 | 每个帧号往返精确，`00:01:00;02` 是第 1800 帧，`00:10:00;00` 是第 17982 帧 | 原生单元测试 |
| T7 | 在第 300 帧之后三分之一帧处放关键帧 | 晚于第 300 帧的起点，早于第 301 帧的起点，比较结果不随运算顺序变化 | 原生单元测试 |
| T8 | 把静态源的“全部时刻”换算到几种时基 | 标记原样保留，不报溢出 | 原生单元测试 |

## 7. 作业、预算与缓冲区

### 7.1 现有代码

调度、预算和缓冲区所有权都已经有雏形，只是分散在三处，各管一种资源，也没有按作业汇报。

| 事实 | 位置 |
|---|---|
| Service 同一时间只跑一个作业，其余写请求排队，读请求在作业运行时直接处理 | `native/include/editor/worker/service.hpp:72-111`、`native/src/worker/service.cpp:628-643` |
| 线程池一次执行一个 `parallel_for`，带中断检查 | `native/include/editor/scheduler/thread_pool.hpp:17-61`、`native/include/editor/scheduler/interrupt.hpp:7-24` |
| CPU 预算是物理内存的 70%，只在打开与置入时按估计值准入 | `native/src/document/kernel/kernel.cpp:416-435` |
| 撤销历史有自己的内存预算 | `native/include/editor/document/kernel/history.hpp:45-62` |
| 暂存盘只在资产分配时检查剩余空间，留 256 MiB 余量 | `native/src/assets/store/asset_store.cpp:24`、`:151-170` |
| 页面的 GPU 预算按账户分配，前台账户优先 | `apps/editor-ui/src/render/gpu/budget.ts:38-61`、`:69` |
| GPU 页池在超预算时先回收，回收不动才越界并警告 | `apps/editor-ui/src/render/gpu/pagePool.ts:172-192` |
| `Blob` 用 `shared_ptr` 的删除器同时表达所有者和释放方式 | `native/include/editor/base/blob.hpp:13-31` |
| 16 位图层是两个平面：高字节 `raster` 与低字节 `low` | `native/include/editor/document/document.hpp:62`、`:64` |
| 瓦片 256 × 256，RGBA8，行距 1024 字节 | `native/include/editor/base/tile_store.hpp:14-16` |
| 读回回复带 `rect`、`stride`、`format`、`alpha` | `native/src/worker/methods/read.cpp:61-66` |
| 导出输出在析构时释放，未完成的输出不会留下 | `native/include/editor/assets/store/asset_store.hpp:110-124` |

### 7.2 契约：缓冲区描述

缓冲区描述让执行适配器可以借用一块像素，而不必知道它来自哪个领域。领域模型只持有稳定引用（§3），缓冲区只在一次求值的期间存在。

| 字段 | 内容 | 图像阶段的例子 | 标记 |
|---|---|---|---|
| `width`、`height` | 像素尺寸 | 瓦片为 256 × 256 | 提案 |
| `planes[]` | 每个平面的 `format`、`offset`、`stride` | 8 位一个 `rgba8` 平面；16 位为高字节与低字节两个平面 | 提案 |
| `color` | `ColorDesc`（§6.8） | 文档配置，`straight` | 提案 |
| `precision` | `PrecisionDesc`（§7.6）：样本类型、位深、编码与范围，加媒体扩展 | 8 位为 `u8`；16 位为 `u16`，图像扩展写明拆成高低字节两张平面 | 提案 |
| `device` | `cpu`、`gpu` 或 `mapped` | Worker 为 `cpu`，资产映射为 `mapped`，页面 GPU 页为 `gpu` | 提案 |
| `owner` | 持有者名称 | `tile`、`read`、`asset:A12`、`atlas` | 提案 |
| `release` | 释放方式 | `shared_ptr` 删除器、`asset.release`、销毁纹理 | 提案 |

```cpp
struct PlaneDesc {
  PixelFormat format;
  std::size_t offset = 0;
  std::size_t stride = 0;
};

struct BufferDesc {
  int width = 0;
  int height = 0;
  std::vector<PlaneDesc> planes;
  ColorDesc color;
  PrecisionDesc precision;
  Device device = Device::Cpu;
  Blob owner;
};
```

借用者在释放或设备同步之前必须持有 `owner`。在 Worker 里这就是持有 `Blob` 的 `shared_ptr`，因此 `release` 不需要单独的回调；跨进程时 `owner` 变成租约名，`release` 变成一次调用。

### 7.3 契约：三本预算账

三种资源各记一本账，因为它们的耗尽后果不同：CPU 内存不足会让 Worker 被系统杀掉，GPU 不足会让页面回收显示页，暂存盘不足会让导出或日志写入失败。

| 账 | 所在进程 | 今天的来源 | 记什么 | 标记 |
|---|---|---|---|---|
| CPU 内存 | Worker | `Kernel::admit` 的估计与 `MemoryProbe` 的占用 | 每个作业的预留与峰值 | 提案 |
| 暂存盘 | Worker | `AssetStore::live_bytes` 与日志包增长 | 每个作业的预留与实际写入 | 提案 |
| GPU | 页面 | `GpuMemory` 的账户 | 预览账户与文档账户的持有量 | 现状，只补汇报 |

每个作业有一条记录：作业 id（即 `transaction_id`）、类别（`interactive` 或 `background`）、截止时间（沿用信封的 `deadline_ms`）、CPU 与暂存盘的预留、两者的峰值，以及排队等待的毫秒数。作业结束或取消时预留全部归还。

| 提案 | 内容 |
|---|---|
| `job.progress` 回复加 `budget` | `{cpu_reserved, cpu_peak, scratch_reserved, scratch_written, waited_ms}` |
| 导出与打开的拒绝 | 暂存盘不足时与内存不足一样回复 `OUT_OF_BUDGET`，`details.reason` 为 `scratch` |
| 页面性能记录 | GPU 账户的持有量随作业进度一起写进 `perf` 的 span |

### 7.4 暂不做

| 内容 | 触发条件 |
|---|---|
| 多个作业并发与按优先级抢占 | 阶段 3 的后台导出与播放同时运行 |
| 解码设备上的缓冲区（硬件帧） | 第一条视频解码链路 |
| 作业跨进程迁移 | 某个服务因设备或隔离要求拆成独立进程（ADR-009） |

### 7.5 验收

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| B1 | 对 8 位与 16 位文档读回同一区域，检查描述 | 平面数分别为 1 与 2，行距正确 | 原生单元测试 |
| B2 | 导出大 PSD 时取消 | 资产数与 `live_bytes` 回到导出前，`budget` 预留归零 | 原生服务测试 |
| B3 | 导出进行中在页面开滤镜预览 | 记录导出的 CPU 峰值、GPU 持有量与预览等待；取消后目标文件哈希不变 | e2e，需开发会话 |

### 7.6 契约：精度描述与算子精度声明（v1.3.3）

这一节是 ARCH-EDIT-001 ADR-013 与 §11.8 在图像侧的设计。用语沿用 [precision.md](precision.md) §1 的五个概念：数据位深、计算精度、数值误差、色彩准确性、往返保真性。精度描述登记位深，算子声明登记计算精度，数值测试测量误差，三者分开。今天每个算子的实际精度逐行列在 precision.md §3，那是手工基线，本节的 PC1 与 PC2 之后由登记表生成。

#### 7.6.1 精度描述

精度描述有一个公共基类和按媒体的扩展。基类只放所有媒体都有的字段，扩展各管自己的属性，图像阶段只实现基类与图像扩展。

| 层 | 字段 | 取值 | 图像阶段的值 | 标记 |
|---|---|---|---|---|
| 基类 | `sample` | `u8`、`u10`、`u12`、`u16`、`f16`、`f32`、`f64` | `u8` 或 `u16` | 提案 |
| 基类 | `encoding` | `unorm`、`snorm`、`float`、`int` | `unorm` | 提案 |
| 基类 | `range` | `full`、`limited`、`scene_linear` | `full` | 提案 |
| 图像扩展 | `split` | `none`、`hi_lo` | 16 位为 `hi_lo`（`raster` 与 `low` 两张平面） | 提案 |
| 图像扩展 | `channels` | `rgba`、`gray_a`、`mask` | 图层为 `rgba`，蒙版与 Alpha 通道为 `mask`，且今天只有 `u8` | 提案 |
| 视频扩展 | `chroma`、`matrix` | `420`、`422`、`444`；颜色矩阵见 §6.8 | 不实现 | 第一条视频解码链路时 |
| 音频扩展 | `pcm`、`layout` | `s16`、`s24`、`s32`、`f32`；声道布局 | 不实现 | 第一条音频链路时 |
| 几何扩展 | `coord`、`tolerance` | `f32`、`f64`；绝对容差 | 不实现 | 矢量域立项时 |
| GPU 扩展 | `texture` | `rgba8unorm`、`rgba16float`、`rgba32float` 等 | 页面登记预览纹理，不参与提交检查 | 提案 |

`PrecisionDesc` 是值类型，按 ADR-012 属于不可变数据，可以放在模块作用域的登记表里。

#### 7.6.2 算子声明

每个算子在登记表里为每条执行路径写一条声明。今天的 op 表是 `OpSpec{name, apply, keys, binary_slots}`（`native/src/document/ops/op_context_internal.hpp:51-56`），声明作为新字段加在它旁边。

| 字段 | 含义 | 例子：`adjust.apply` 的 16 位路径 | 例子：`filter.apply` 在 16 位文档 |
|---|---|---|---|
| `when` | 这条路径适用的输入描述 | `u16`，`hi_lo` | `u16`，`hi_lo` |
| `input` | 实际读入的精度 | `u16` | `u8`（只读高字节） |
| `compute` | 算术类型 | `f32` | `f32` 或整数，按种类 |
| `intermediate` | 中间缓冲或表 | 无；曲线为 `u8` 的 256 项表 | `u8` 瓦片 |
| `output` | 写回的精度 | `u16` | `u8`，写 `hi · 257` |
| `bound` | 声明的误差上界，单位 LSB16 | 2 | 384（推导，单位增益） |
| `loss` | 收窄时告知用户的文字，没有收窄为空 | 空 | “computed at 8 bits per channel” |
| `preview` | 是否只是预览路径 | 否 | 否 |

声明不等于验证。`bound` 是承诺，每条声明另有一个对 float64 参考的数值测试（PC6），测试未做的声明在生成的矩阵里显示“未测”。

#### 7.6.3 建链检查

处理链在三处构造：事务解析（`apply_operations`，`native/src/document/ops/registry.cpp:118-165`）、导出管线（合成、缩放、垫底、颜色转换、编码，`native/src/document/kernel/exporters.cpp:128-460`）和智能滤镜堆栈。检查器在构造时从源到汇比较相邻声明，规则只有三条。

| 规则 | 条件 | 结果 |
|---|---|---|
| 相容 | 下游的 `input` 不低于上游的 `output` | 通过 |
| 声明的收窄 | 下游的 `input` 低于上游的 `output`，这一步带 `loss` | 通过，`loss` 进入回执的警告与导出报告的 `degraded` |
| 未声明的收窄 | 下游的 `input` 低于上游的 `output`，这一步没有 `loss` | 构造期错误，测试构建里失败，发布构建里按声明的收窄处理并记日志 |

检查只在构造时运行一次，逐像素的循环不变（ADR-013 实施边界“零热路径负担”）。今天导出报告里手写的降位字符串（`exporters.cpp:217-222`、`:442-447`）会由检查器从声明里汇总，这样报告与实际路径不会再像 TIFF 那样不一致（precision.md §3.11）。

相邻相容不保证整链的累积误差在预算内，所以检查器之外另有整链验收（precision.md §6.5，SPEC-05 §11.2）。

#### 7.6.4 选路

一个 op 可以登记多条路径。构造执行计划时，检查器取满足误差预算的路径里最便宜的一条：8 位文档的 `adjust.apply` 选 8 位查找表（误差 ≤ 0.5 LSB8，在 8 位预算内），16 位文档选 Float32 路径（8 位查表约 ±390 LSB16，超出 16 位预算）。今天这个选择写在 `op_adjust_apply` 的 `if (deep_layer(…))` 里（`native/src/document/ops/paint_ops.cpp:1167`），PC5 之后改由声明驱动。目的是选对路径，不是处处最高精度。

#### 7.6.5 预览与提交

| 类别 | 路径 | 契约 |
|---|---|---|
| 预览 | 页面 GPU 显示与 CPU 显示、画笔与涂抹的即时反馈、变换与渐变的拖动预览、调整与滤镜对话框的 GPU 预览 | 只登记精度，不参与建链检查，Worker 结果到达后替换 |
| 提交 | Worker 执行的每个 op、16 位合成器、颜色转换 | 满足声明，收窄必须带 `loss` |
| 提交 | 页面交给 Worker 写进文档的像素载荷（`pixels.paste`、变形文字的栅格、图案） | 载荷的精度描述随请求发送，Worker 按提交路径检查 |
| 导出 | 全部导出与另存，包括页面拼装的 PDF | 满足声明，收窄进入导出报告 |

#### 7.6.6 第三方库

外部库经适配层暴露精度，不改库的内部（ADR-011、ADR-013）。适配器声明它实际调用库的方式：Little CMS 用哪种像素类型建变换（今天软校样是 16 位进出，`ColorTransform` 是自写的 8 位实现），zlib 与 libdeflate 只处理字节、不改变精度，HarfBuzz 与 FreeType 输出 8 位覆盖率。以后接入 FFmpeg 与 OpenColorIO 时，同样由适配器把解码格式与视图变换的精度写成声明。

#### 7.6.7 暂不做

| 内容 | 触发条件 |
|---|---|
| 视频、音频、几何扩展的实现 | 各领域的第一条链路 |
| 16 位蒙版与 Alpha 通道的存储 | precision.md §4 U10 立项 |
| 页面 GPU 的 16 位或浮点显示 | 平台提供 10 位以上的扫描输出（PLATFORM-BASELINE） |

#### 7.6.8 验收

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| P1 | 遍历 op 登记表 | 每个 op 至少一条声明，写像素的 op 在 8 位与 16 位文档各有适用的声明 | 原生单元测试 |
| P2 | 由登记表生成 precision.md 的矩阵，与提交的文件比较 | 相同；首次生成时与手工基线逐行对照，每处差异有结论 | `bun run check` |
| P3 | 构造一条带未声明收窄的导出管线 | 测试构建里构造失败，错误指出是哪一步 | 原生单元测试 |
| P4 | 16 位文档导出缩放的 PNG | 报告的 `degraded` 来自声明，与今天的文字一致 | 原生单元测试 |
| P5 | 每条声明为 `u16` 输出的路径对 float64 参考 | 误差不超过 `bound`，种子图 `lo ≠ hi` | 原生单元测试 |
| P6 | 整链：16 层合成、连续滤镜 3 轮、50 % 缩放往返 5 次 | 在 precision.md §6.5 的预算内 | 原生单元测试 |

## 8. 适配层与 Agent 协议

适配层今天就是后端：页面的帧经 `/rpc` 转给 Worker，后端加上审批标记和会话名（`apps/editor-backend/core/backend.ts:29-58`）。对外编辑入口 `/agent/*` 返回 501，单元测试断言这个状态（`apps/editor-backend/core/backend.test.ts:182`）。这个入口按用户规则保留，不删除，也不算已交付能力（SPEC-09 §10.2）。

阶段 1 只为内部路由固定契约，并让这些契约在恢复 T10 时可以直接复用。能力查询已有 `capabilities.list`，校验已有 `edit.validate`，提交已有 `edit.commit`，状态查询由第 4 节的 `request.status` 补上。远程请求只传协议值和 `AssetRef`，第三方库对象的生命周期留在适配器内，这一条对内部路由同样成立：页面从不持有 Worker 的指针，只持有标识与租约。

| 内容 | 触发条件 |
|---|---|
| 对外 Agent 路由、认证与审批 | 审查报告 T10 恢复 |
| UI 与 Agent 提交同一笔触的对比验收 | 同上（SPEC-09 §10.3） |
| 插件与批处理契约 | 审查报告 T19，依赖 T10 |

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| G1 | 请求 `/agent/edit` | 仍为 501 | 后端单元测试（已有） |
| G2 | 经后端 `/rpc` 重复提交同一个键 | 只执行一次，两次回执相同 | 后端加 Worker 的集成测试 |

## 9. 状态所有权、作用域与生命周期

### 9.1 问题

审计对账（[2026-12-06_audit-reconciliation.md](audit/2026-12-06_audit-reconciliation.md) §3.1）列出的三处串扰看起来是三个局部缺陷，原因却是同一个：状态的所有者、作用域和寿命没有约束。操控变形的网格缓存是模块级变量，只按图层 id 区分，而草稿已经按文档停放，于是另一个文档会覆盖它（N1，`apps/editor-ui/src/actions/transform/puppet.ts:16-23`）。校样色域缓存是函数内静态量，进程里所有 Kernel 共用，回执字段取决于之前别的文档或测试做过什么（N3，`native/src/document/kernel/readers_proof.cpp:28-29`）。历史上限是 `DocumentSession` 的可变静态字段，由两处写入，测试之间互相影响（N6，`apps/editor-ui/src/session/session.ts:61-63`）。媒体内核会带来更多文档、更多领域，以后还有并发的 Agent，同类问题只会更多，所以这里定一条统一规则，而不是逐个修变量。M445 修了这三处，并让 §9.5 的两项门禁进了 `bun run check`；上面的行号是修之前的位置。

### 9.2 七种上下文

每一份可变状态都属于一个具名的上下文。上下文有明确的所有者、创建点和释放点，状态的寿命不长于它的上下文。

| 状态 | 上下文 | 所有者 | 寿命 | 创建 | 释放 |
|---|---|---|---|---|---|
| 应用程序全局配置 | Application Context | 页面入口与 Worker 的 `main` | 进程 | 启动 | 退出 |
| 工作区状态 | Workspace Context | 页面入口 | 一个窗口 | 启动 | 退出 |
| 文档数据及缓存 | Document Context | `DocumentSession`、Worker 的 `Document` | 打开到关闭 | 新建、打开、复制、恢复 | 关闭 |
| 图层相关缓存 | 键（文档 id + 图层 id + 版本）挂在 Document Context 上 | 所属文档 | 键变即失效 | 首次求值 | 键变或文档关闭 |
| 临时工具编辑草稿 | Tool Session | 所属文档的 Document Context | 工具开始到提交或取消，切走时停放 | 工具开始 | 提交、取消或文档关闭 |
| 渲染中间资源 | Render Context | `GpuEngine`、`DocGpu`、`CpuDisplay` | 设备或文档 | 设备创建 | 设备丢失或文档关闭 |
| 测试状态 | Test Context | 每个测试 | 一个测试 | 测试开始 | 测试结束 |

这些上下文都能在现有对象上找到落点，不需要新的框架。

| 上下文 | 页面现有对象 | Worker 现有对象 |
|---|---|---|
| Application | `store` 的偏好切片、`perf`、字体列表、剪贴板 | `Kernel` 及其 `History` 上限、`ThreadPool`、`AssetStore`、`Journal` |
| Workspace | `store` 的界面、对话框、工具切片，视口端口，对话框栈 | 无；后端的 `createBackend` 闭包 |
| Document | `DocumentSession`、`docState` 附着槽、`DocGpu` | `DocumentTable` 中的 `Document` |
| 图层缓存键 | 缩略图、GPU 页上传代数 | `ReadCache`，今天在 `Readers` 里跨文档共用一槽 |
| Tool Session | `docUi` 的草稿键与停放机制（`DOC_UI_KEYS`）、`ModalEdit` | 预览事务 `preview_tx` 与停放的重做分支 |
| Render | `GpuEngine`、`DocGpu`、`PagePool`、`CpuDisplay` | `thread_local` 暂存缓冲区 |
| Test | 每个测试新建的 `Store` 与会话 | `test_support::Env`，每个测试一个临时目录 |

下图从上到下是所有权的嵌套：上层创建并释放下层，同层之间不互相持有。Test Context 不在嵌套里，它在每个测试中新建一棵完整的树。

```mermaid
flowchart TB
  subgraph PG[页面进程]
    APP[Application]
    WS[Workspace]
    subgraph PD[每个文档]
      DOC[Document]
      TS[Tool Session]
      LK[图层缓存键]
      RD[Render 文档部分]
    end
    RG[Render 设备部分]
  end
  subgraph WK[Worker 进程]
    KER[Kernel]
    subgraph WD[每个文档]
      WDOC[Document]
      PV[预览事务]
      WLK[读缓存]
    end
    SH[显式共享缓存]
  end
  TST[Test Context]
  APP --> WS --> DOC
  DOC --> TS
  DOC --> LK
  DOC --> RD
  APP --> RG --> RD
  KER --> WDOC
  WDOC --> PV
  WDOC --> WLK
  KER --> SH
  TST -.-> APP
  TST -.-> KER
```

### 9.3 六条原则

| 原则 | 页面 TypeScript | Worker C++ | 怎样检查 |
|---|---|---|---|
| 模块作用域只放不可变数据 | 模块级只允许 `const` 的不可变值，集合用 `ReadonlySet` 或 `ReadonlyMap` 类型；可变状态放进上下文对象 | 命名空间作用域与函数内 `static` 只允许 `const` 或 `constexpr`；可变状态做成 `Kernel`、`Document` 或 `Readers` 的成员 | §9.5 的两项门禁 |
| 每个派生缓存都有显式失效 | 缓存挂在 `docState` 或会话上，写明键和让它失效的事件 | 缓存是文档或 Kernel 的成员，键按 §5.3 组成 | 代码评审对照 §5.3 |
| 图层 id 不单独做跨文档键 | 键带文档 id，或缓存本身挂在文档上 | 同左；复制文档会复制图层 id（`native/src/document/kernel/kernel.cpp:154-160`） | 评审；D3 验收 |
| 草稿寿命独立于活动文档 | Tool Session 属于某个文档，切换时停放、切回时恢复、关闭时释放 | 预览事务属于文档，`edit.preview.drop` 或 `keep` 结束它 | 停放测试（N1 验收） |
| 测试之间状态隔离 | 每个测试新建 `Store`、会话与配置，不读写类的静态字段 | 每个测试一个 `Env`，不依赖函数内静态量 | 测试打乱顺序运行仍通过 |
| 不同文档上的并发调用不串扰 | 没有跨文档的可变单例；必须共享的缓存按值做键 | 进程级可变量只允许显式共享、线程安全、按值做键的缓存 | 门禁的例外表逐项写明理由 |

“显式共享、线程安全、按值做键”有严格的含义。共享要写进例外表并说明理由；线程安全指访问有互斥量或只在单线程上发生；按值做键指同样的输入一定得到同样的值，与是哪个文档、哪个测试先算的无关。满足这三条的例子是共享的均匀蒙版瓦片（`native/src/operators/selection/mask.cpp:26-27`）：值由字节值唯一决定，创建后不再改，访问有互斥量。N3 的色域缓存键值也正确，但它把“是否命中”通过回执的 `reused` 暴露出去，于是可观察的行为取决于历史，所以仍要搬进 Kernel。

### 9.4 盘点

逐项清单在 [state-inventory.md](state-inventory.md)，按文件列出位置、目标上下文、风险和规模。汇总如下。

| 范围 | 条目 | 已符合规则 | 只需改成只读 | 要迁移 | 其中有跨文档风险 | 其中有跨测试风险 |
|---|---|---|---|---|---|---|
| 页面模块级 `let` | 47 | 0 | 0 | 47 | 10 | 47 |
| 页面模块级集合 | 30 | 14 | 0 | 16 | 0 | 16 |
| 页面类的可变静态字段 | 0 | 0 | 0 | 0 | 0 | 0 |
| 页面与后端的模块级单例 | 9 | 4 | 0 | 5 | 1 | 5 |
| Worker 函数内可变 `static` | 3 | 3 | 0 | 0 | 0 | 0 |
| Worker 命名空间级可变量 | 2 | 2 | 0 | 0 | 0 | 0 |
| Worker `thread_local` | 52 | 52 | 0 | 0 | 0 | 0 |

这是 M445 之后的数。盘点时（main `f0e62796`）页面模块级 `let` 有 48 项、集合 29 项、类的可变静态字段 3 项，Worker 函数内可变 `static` 有 5 项。M445 迁移了 N1 的两个 `let`、N6 的三个静态字段和 N3 的两个 `static`，把四个常量集合改成只读，注入点模块多了一个 `let`（历史配置），操控变形多了一个以覆盖率为键的 `WeakMap`。

页面一侧“已符合”的集合里有十个以上下文对象为键的 `WeakMap` 或 `WeakSet`（例如 `actions/core/docState.ts` 的附着槽），它们本身就是把状态挂到所有者上的机制；另外四个是 M445 改成只读的常量集合。有跨文档风险的 11 项里，9 项是工具草稿或单槽缓存，归 Tool Session，这正是 N1 的同类问题；另外 2 项（图像资源的监视与注释队列）归 Document。Worker 一侧的 `thread_local` 全部是每线程的暂存缓冲区或线程路由标记，内容不跨调用保留语义，归 Render 与执行层的例外类别。

### 9.5 门禁

两项检查的例外表都只减不增。原设计照 `LONG_FILES` 与 `STORAGE_SITES` 按文件记数量；M445 实现时改成按变量列条目，键是文件路径加名字，值是目标上下文（页面）或类别与个数（Worker），因为按文件记数时，一个文件里迁走一个、又加一个新的，数量不变，检查看不出来。新出现的状态、改了名的状态和对不上任何变量的条目都让检查失败。两个扫描器每次运行先跑内置的好坏样例（页面 8 组、Worker 8 组），结果变了就报“扫描器坏了”，这是检查本身的反例证明。

| 检查 | 范围 | 识别什么 | 例外表 | 放在哪里 |
|---|---|---|---|---|
| 页面模块状态 | `apps/editor-ui/src` 与 `apps/editor-backend` 的非测试文件 | 顶层 `let`；顶层 `const` 绑定到 `new Map`、`new Set`、`[]`、`{}` 而类型不是只读；类的非 `readonly` 静态字段；顶层 `new` 出来的类实例 | `MODULE_STATE`，M445 时 68 项；`WeakMap`、`WeakSet` 和无状态的 `TextEncoder`、`TextDecoder`、`UniformLayout` 不计 | `tools/check-rules.ts`，第 3 步 |
| Worker 可变静态量 | `native/src` 与 `native/include` | 非 `const` 的函数内 `static`；命名空间作用域的非 `const` 变量；类里的 `static inline` 非 `const` 成员；`thread_local` | `NATIVE_STATE`，M445 时 15 项、16 个变量，每项写类别：进程分配器、共享不可变瓦片、每线程暂存、线程路由；41 个 `thread_local ScratchBuffer` 按类别整体放行 | `tools/check-native-state.ts`，第 5 步 |

Worker 扫描器先把注释、字符串和预处理行换成空白，再按花括号判断作用域（命名空间、类、函数体、初始化列表）。它有两处有意的宽松：声明里出现 `const`（模板实参里的除外）就算不可变，所以 `const char *names[]` 这种指针可变、内容不变的表不报；类里只有 `static inline` 的成员算数，普通静态数据成员在类外定义时按命名空间变量算，不重复计。

### 9.6 迁移顺序

先修三处已经确认的串扰，再立门禁，这样例外表的初值就不包含它们；然后按上下文分批搬迁，每批让例外表缩短。

| 顺序 | 条目 | 内容 | 上下文 | 状态 |
|---|---|---|---|---|
| 1 | N1 | 操控变形的覆盖率放进草稿本身（`PuppetSession.cover`），随草稿停放、恢复和释放；网格以覆盖率对象为键 | Tool Session | M445 完成 |
| 2 | N3 | 色域缓存改为 `Readers` 的成员 | Application（Kernel） | M445 完成 |
| 3 | N6 | 历史上限与预算改为注入的配置对象 `HistoryConfig`，经 `SessionEnv` 传给会话 | Application | M445 完成 |
| 4 | 门禁 | 两项检查进 `bun run check`，例外表按盘点减去前三项 | 无 | M445 完成 |
| 5 | Tool Session | 内容感知填充、移除工具、选区手势、调整取色、磁性套索的模块状态搬进按文档停放的 Tool Session | Tool Session | 未做 |
| 6 | Application 与 Workspace | 剪贴板、字体、对话框记忆、传输钩子、视口端口、显示工厂、历史配置与 GPU 设备在入口处创建，测试各建一份 | Application、Workspace | 未做 |
| 7 | Worker 读缓存 | `ReadCache` 从 `Readers` 搬到每个 `Document` | Document | 未做 |

第 1 步原来写“键带文档 id”。实现时发现草稿本身就是按文档停放的，把覆盖率放进草稿比另建一个按文档 id 做键的缓存更直接：切换文档时它跟着草稿停放，关闭文档时跟着草稿释放，不需要另外的失效规则。异步读回的覆盖率只写进发起请求的那个文档的草稿，并且只在草稿仍在等同一个图层、同一个版本时写入，所以取消后在同一图层上重开不会拿到旧像素。

## 10. 分阶段实施清单

规模按里程碑估计：S 是一两天，M 是一周以内，L 超过一周。“现在可做”指不依赖 T10，也不依赖 M442。依赖 M442 的条目在它合入以后开始。所有条目都不需要对外 Agent 接口。

| 编号 | 内容 | 规模 | 依赖 | 现在可做 | 验收 |
|---|---|---|---|---|---|
| ST1 | N1：操控变形缓存搬进 Tool Session | S | 无 | M445 完成 | D3，审计 N1 的 `puppet.test.ts` |
| ST2 | N3：色域缓存搬进 `Readers` | S | 无 | M445 完成 | D4 |
| ST3 | N6：历史配置改为注入 | S | 无 | M445 完成 | 审计 N6 的测试 |
| ST4 | 门禁：页面 `MODULE_STATE` 与 Worker 可变静态量检查 | S | ST1–ST3 | M445 完成 | 新增一个模块级 `let` 时 `bun run check` 失败 |
| MK1 | 名称分离：页面 `AssetRef` 改为 `AssetLease`，protocol.md 写明租约语义 | S | 无 | 是 | A4 |
| MK2 | 请求键与载荷摘要写进提交记录，检查点带回执窗口，启动时建回执索引，在途表，重启后重放（§4.4） | M | MK12、MK13，与 M442 都改 `recovery.cpp` 时先合 M442 | M451 完成 | R1、R2、R3、R7、R8、R9、R11、R12 |
| MK3 | `request.status` 与 `in_progress`、请求日志（拒绝与丢弃）、恢复记录与启动前滚、页面在 Worker 重启后查询在途请求 | M | MK2 | M451 完成 | R4、R6、R10 |
| MK4 | `Rational`、`TimeRange` 值类型、换算函数与丢帧时间码换算 | S | 无 | 是 | T1、T2、T3、T5、T6、T7、T8 |
| MK5 | `ColorDesc`、`PrecisionDesc` 与 `BufferDesc` 值类型，读回回复加 `color` 与 `precision`（提案经评审后） | S | 无 | 是 | T4、B1 |
| MK6 | 作业预算账：CPU 与暂存盘预留、`job.progress` 汇报、取消归还 | M | 无 | 是 | B2、B3 |
| ST5 | Tool Session 统一（§9.6 第 5 步） | M | ST4 | 是，ST4 之后 | 例外表减少，停放测试 |
| ST6 | Application 与 Workspace 上下文对象（§9.6 第 6 步） | M | ST4 | 是，ST4 之后 | 测试打乱顺序运行通过 |
| ST7 | `ReadCache` 搬到每个文档 | S | 无 | 是 | 两个文档交替读，命中率不互相影响 |
| MK7 | 派生缓存键与失效记录，`generation` 只留在显示缓存 | M | T03（M442） | 否 | D1、D2 |
| MK8 | `AssetRef` 落到智能对象：`smart.file.ref`、PSD `lnk2` 映射、日志与恢复 | M | T03（M442）、MK1 | 否 | A1、A2、A3 |
| MK9 | 外链智能对象：定位、重定位、跟随更新作为事务 | L | MK8，运行时文件授权 | 否 | 移动外部文件后重定位，固定版本可重放，跟随引用报告新版本 |
| MK10 | 跨文档作业协调者与作业回执 | M | MK2、MK3 | 否，等第一个多文档命令 | SPEC-02 §10.3 第二项 |
| MK11 | 阶段 2 的品牌片尾夹具，经内部路由 | L | T03 完成，MK2、MK3、MK8、MK10，评审同意走内部路由或 T10 恢复 | 否 | ARCH §11.5 |
| MK12 | WAL 记录分帧：`R1`、长度与 CRC-32C，残尾截断，中段损坏保留文件并报告（§4.4.5） | S | 与 M442 都改 `recovery.cpp` 时先合 M442 | M451 完成 | R13、R14，现有恢复测试照常通过 |
| MK13 | 故障注入：测试构建的杀死点钩子与 `fork` 测试框架，发布构建不含钩子（§4.4.9） | S | 无 | 已完成（M443） | 每个杀死点都能被走到，未走到时测试失败 |
| MK14 | 持久化修正：F1 截回、F2 只含回执的回复、F3 目录同步、F6 清理临时文件，并测量每次提交 `F_FULLFSYNC` 的代价（F5） | S | MK13 | 已完成（M443） | R15、R16，F5 的测量写进 native.md |
| MK15 | 检查点压缩移出提交的路径（WAL 段链与后台安装），按包增量压缩，空闲时 `F_FULLFSYNC`（F5） | M | MK13、MK14 | 已完成（M446） | 触发压缩的提交不再等压缩，杀死点覆盖新的崩溃窗口（native.md §6.103） |
| MK16 | 止损：启动不删文件而报告，丢弃按指纹，末帧损坏时放置后继，链接回滚不明时留下后继，请求日志封尾，拒绝只读信封，页面原样重发与逐条报告，持久账本（§4.4.4、§4.4.5、§4.4.7、§4.4.9） | M | MK12、MK2、MK3 | M455 完成 | native.md §6.114 的 18 个断电与止损测试，修之前都失败 |
| MK17 | 盘上格式：带版本的清单、内部 UUID、按代与尝试号命名、后继的自描述头、逻辑隔离、按类型校验、持久别名 | L | MK16 | M457 完成（native.md §6.116） | 评审 #2、#3 的余下部分、#12 |
| MK18 | 请求键契约：在途表与预留、提交前准备发布、永久印记、规范摘要与资产身份、页面逐字节重发 | L | MK16，与 MK17 可并行 | M458 完成（native.md §6.120） | 评审 #5、#6、#7、#10 的余下部分、#11、#13 |
| PC1 | op 登记表加精度声明（§7.6.2），按 precision.md 的手工基线为 140 个 op 填写；测试：每个 op 都有声明 | S | MK5 | M448 完成 | P1 |
| PC2 | 由登记表生成 precision.md 的矩阵段（Worker 输出声明表，`tools/` 下的脚本写文档），`bun run check` 检查生成结果最新；手工矩阵由生成结果取代 | S | PC1 | M448 完成 | P2 |
| PC3 | 回执带精度警告：执行时把选中路径的 `loss` 写进回执，页面在状态栏与历史项显示（precision.md §4 U1） | S | PC1 | M448 完成 | 8 位 op 在 16 位文档里提交时回执有警告 |
| PC4 | 导出管线的建链检查：每段声明精度，构造时比较，报告的降位从声明汇总 | M | PC1 | M452 完成：PNG、TIFF、PNM、Raw 的 16 位选路与报告的括号文字来自声明。M454：缩放、垫底、转 sRGB 三段声明为 16 位，编码段按格式的位数选，回执 `written` 写实际位深，`bun run check` 读回 184 次导出的文件核对 | P3、P4 |
| PC5 | 滤镜与智能滤镜堆栈的建链检查与选路，`adjust.apply`、填充与渐变的位深分支改由声明驱动 | M | PC1、PC4 | M452 完成检查：事务构造时逐个 op 检查；选路仍写在算子里 | 8 位与 16 位文档选中的路径与今天相同 |
| PC6 | 数值测试框架：float64 参考、`lo ≠ hi` 种子图、色带测试、LSB16 容差；先覆盖今天声明为 16 位的 8 个 op 与合成器 | S | 无 | M448 完成框架与第一批 | P5 |
| PC7 | 整链验收：16 层合成、连续滤镜 3 轮、重采样往返 5 次、编辑后导出 | M | PC6 | M452 做了前两条（precision.md §6.5） | P6 |

建议的第一个里程碑是 ST1、ST3、ST2、ST4，即用户点名的 N1、N3、N6 加门禁，四项都是 S，都不碰 M442 正在改的文件。M445 做完了这四项。第二个里程碑是 MK1、MK4、MK5，三个纯值类型和改名，可以并行。MK2 与 MK3 是阶段 1 最重要的交付，因为阶段 2 能否走内部路由取决于它们，建议在 M442 合入后紧接着做，以免与它在恢复代码上冲突。它们之前先做 MK13 和 MK14：前者提供杀死点，后者修掉 §4.4.1 的 F1、F2、F3 与 F6，两项都不碰回放逻辑，现在就可以开始。MK12 改回放，和 MK2 一样排在 M442 之后，并且先于 MK2 合入，因为回执改从记录推出以后，记录必须能自证完好。

精度契约的条目可以与上面并行，因为它们只碰 op 表、导出管线与测试，不碰恢复代码。建议先做 PC1、PC2、PC3 与 PC6，四项都是 S：做完以后精度矩阵由代码生成，8 位算子在 16 位文档里会告知用户，16 位路径有了对 float64 的测试。PC4、PC5 把检查放进导出管线与滤镜堆栈，PC7 补整链验收。算子本身升到 16 位的工作按 precision.md §4 的缺口清单另行排期。

**状态（M448）。** PC1、PC2、PC3 与 PC6 的第一批已完成，做法与 §7.6.2 有两处不同。声明没有作为 `OpSpec` 的新字段，而是单独一张表（`native/src/document/ops/op_precision.cpp`），按 op 名与注册表对上，测试检查两边一一对应；这样 16 个 op 文件不用改，声明集中在一处，生成的矩阵与代码评审都只看这一个文件。精度值用一个小枚举（`u8`、`high8`、`u8x257`、`u16`、`f32`、`copy`、`vector`）而不是 MK5 的 `PrecisionDesc`，因为 MK5 还没有做；MK5 落地时换成它。PC6 的框架在 `native/tests/support/precision_ref.hpp`，第一批覆盖 16 位合成的六种混合模式、8 位出口、反相、色阶、合并图层、16 → 8 位转换与 TIFF 往返；填充、渐变、清除与盖印仍只有 M441 的逐位测试或色带测试，没有 float64 参考。

**状态（M452）。** 建链检查在 `native/src/document/precision_chain.cpp`。一段的声明是 `ChainStage{name, input, output, loss, source}`，检查器从源头的位深出发逐段比较：这一段读入或写出的有效位数低于上游传下来的位数，就是收窄；收窄带 `loss` 时记进结果，不带时在构造期报 `INTERNAL_ERROR`，错误指出第几段、哪一段（P3，`precision_chain_rejects_an_undeclared_narrowing_and_names_the_step`）。`source` 段（读 8 位参数、矢量或新图层）不读上游数据，不算收窄。事务在 `apply_operations` 开始时对 16 位文档的每个写像素的 op 按参数选出路径再检查一次，代价是每个 op 一次查表，逐像素的循环不变；测试遍历 76 条 16 位路径，没有未声明的收窄，31 条带声明的收窄（`precision_chain_accepts_every_declared_sixteen_bit_path`）。导出由 `route_export` 构造“合成 → 缩放 → 垫底 → 转 sRGB → 编码”的链：下游全部能收 16 位时合成走 16 位，否则合成在 8 位上做，降位理由取第一段只收 8 位的声明，报告里“16 bits per channel saved as 8 (…)”的括号就是这段声明的 `loss`，与此前手写的文字逐字相同（P4，`precision_chain_routes_exports_from_the_declared_stages` 与已有的 `precision_reports_declare_eight_bit_masks_channels_and_conversions`）。没有做的：选路仍写在算子里（`deep_layer(…)` 分支），声明只用来检查；智能滤镜堆栈整段登记为一条 8 位路径，堆栈内部没有逐段检查；JPEG、GIF 等只有 8 位的格式仍用手写的“the format holds 8”。

## 11. 与 ARCH-EDIT-001 §11 的出入

以下几处是 v1.3.0 的 ARCH §11 与代码不一致或容易误读的地方，建议在下一次规格修订时改写。它们都是读代码得到的，没有实测。

| 编号 | ARCH 的写法 | 代码现状 | 建议 |
|---|---|---|---|
| 1 | §11.3 `EditRequest` 用 `request_id`，并说它对应 `idempotency_key` | 线上的 `request_id` 是逐跳关联标识，后端改写为 `b<n>`（`apps/editor-backend/core/supervisor.ts:80`） | 契约字段改名为 `idempotency_key` |
| 2 | §11.3 `AssetRef` 用 `asset_id` | `asset_id` 是进程内租约，重启后从 `A1` 重新编号（`native/src/assets/store/asset_store.cpp:86-95`、`:180`）；页面已有同名类型 `AssetRef` 表示租约（`apps/editor-ui/src/session/assets.ts:6`） | 改为 `stable_id`，页面类型改名 `AssetLease` |
| 3 | §11.3 `AssetRef` 用 `revision` 表示版本 | 文档 `revision` 在撤销与重做时也增加，从不复用（`native/src/document/kernel/kernel_history.cpp:196`） | 改为内容摘要 `content_version`，序号只作展示 |
| 4 | §11.3 `TimeRange` 用 `rate_num`、`rate_den`，同时说“有理时基” | 帧率与时基互为倒数，30000/1001 是帧率 | 改为时基 `base`，每刻度秒数 |
| 5 | §11.2 与 SPEC-06 §10.1 说日志每步记录 `transaction_id`，只是没有重建索引 | 撤销与重做记录的是被撤销条目的 id（`kernel_history.cpp:198`），它们的请求键不进日志；检查点压缩丢掉步骤记录（`native/src/document/kernel/persistence.cpp:194-232`） | 日志加 `idempotency_key`，检查点带回执窗口（§4.3） |
| 6 | §11.4 阶段 1 交付“版本回执” | 回执的 `journal_id` 是 `j-<revision>`（`native/src/document/kernel/kernel_internal.hpp:34`）；恢复后文档换新 id（protocol.md §7） | 回执记录按请求键索引，跨域引用不用文档 id |
| 7 | §11.2 作业一行的现状只写“独立的 GPU 视口缓存” | 页面已有按账户的 GPU 预算（`apps/editor-ui/src/render/gpu/budget.ts:69`），Worker 有 CPU 准入（`native/src/document/kernel/kernel.cpp:421-435`） | 现状补全；缺的是暂存盘记账和按作业汇报 |
