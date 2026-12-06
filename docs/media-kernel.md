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
| §4 命令、版本与回执 | 请求键、持久回执、状态查询、作业回执 | 改提交、日志或重试 |
| §5 依赖、失效与派生缓存 | 显示代数、对象身份、派生缓存键的寿命 | 加缓存或改 PSD 源块复用 |
| §6 时间、采样与格式描述 | 有理时间、换算规则、颜色描述 | 引入任何带时间的数据 |
| §7 作业、预算与缓冲区 | 缓冲区描述、三本预算账 | 加长作业或新的像素通道 |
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

审查报告 T03（对象身份与显示代数分开）由 M442 实现，目前在进行中。M442 让对象身份独立于显示代数，并按内容身份与链接身份决定 PSD 源块能否复用（SPEC-01 §10.2）。本文不重新设计这部分，只在第 3、5 节说明资产引用和派生缓存键怎样建立在它的结果上。凡依赖 T03 的条目，在第 10 节都标为“M442 合入后”。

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

下图是补上这些缺口以后的提交与重启查询路径。键与步骤写在同一条日志记录里，因此“步骤已持久”和“回执已持久”是同一个事件。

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
    RJ[拒绝日志]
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
| 拒绝 | 不可重试的失败写入数据目录下的拒绝日志，按行追加，启动时只保留最近 4096 行 | 提案 |
| 索引 | Service 构造时扫一遍日志、检查点与拒绝日志，在内存里建键到回执记录的索引；内存缓存继续存放完整回复 | 提案 |
| 重放 | 内存缓存命中时行为不变；只在索引命中时，回复带 `replayed: true` 与 `restored: true`，内容见下 | 提案 |

一条回执记录的字段如下。它只存足以回答“这个请求最终怎样了”的信息，不存快照，因为快照可以随时按当前版本重新读。

| 字段 | 含义 |
|---|---|
| `idempotency_key` | 请求键 |
| `method` | 方法名 |
| `outcome` | `committed` 或 `rejected` |
| `document_id` | 记录时的文档 id，恢复后由索引改写为新 id |
| `revision` | 提交后的版本，拒绝时为空 |
| `transaction_id` | 事务 id，撤销与重做时是被撤销条目的 id |
| `error_code` | 拒绝时的错误码 |
| `time_ms` | 记录时间 |

按请求键查询时，状态分三种，与 SPEC-06 §10.2 的“已提交、已拒绝、未知”一一对应。

| 状态 | 条件 | 调用方应该做什么 |
|---|---|---|
| `committed` | 索引里有已提交记录 | 采用记录的版本，用 `document.snapshot` 刷新 |
| `rejected` | 索引里有拒绝记录 | 按错误码处理，不要用同一个键重试 |
| `unknown` | 索引里没有 | 请求没有留下持久效果，可以用同一个键重新提交 |

并非所有有副作用的方法都需要持久回执。资产和导出的效果本来就不跨重启，重启后报告 `unknown` 并重新执行才是正确行为。

| 方法 | 效果是否跨重启 | 重启后的状态 |
|---|---|---|
| `edit.commit`、`edit.undo`、`edit.redo`、`edit.preview.drop`、`edit.preview.keep` | 是，在日志里 | 按日志记录回答 |
| `document.create`、`document.open`、`document.open_png`、`document.duplicate` | 是，首条记录 | 按日志记录回答 |
| `document.recover`、`journal.discard` | 是，改名或删除日志文件 | `unknown`，调用方重新列出日志 |
| `asset.begin`、`asset.commit`、`document.export` | 否，资产目录随进程清空 | `unknown`，重新执行 |
| `history.configure`、`history.purge` | 否，只改内存 | `unknown`，重新执行 |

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

### 4.4 线上协议提案

| 提案 | 内容 |
|---|---|
| 新方法 `request.status` | 读路由，`{idempotency_key}` 返回 `{status, method?, document_id?, revision?, transaction_id?, error?: {code}}` |
| 重启后的重放回复 | `edit.*` 回复 `{transaction_id, revision, journal_id, replayed: true, restored: true, document_id}`，文档已打开时附当前 `snapshot`，不带 `affected` |
| protocol.md §2 | “Worker 保留最近 256 个键”改为“内存保留 256 个完整回复，日志保留已提交请求的回执记录” |
| protocol.md §7 | WAL 记录与检查点记录各加一个字段（上表） |
| protocol.md §9 第 1 条 | 键的作用域从一个 Worker 会话扩大到一个数据目录 |
| 页面提交队列 | 收到“worker exited”且文档恢复以后，对在途请求的键调用 `request.status`，`committed` 时按恢复的回执刷新，而不是报失败 |

### 4.5 暂不做

| 内容 | 触发条件 |
|---|---|
| 跨文档作业协调者与补偿 | 出现第一个一次改多个文档的命令，或阶段 2 开始 |
| 恢复撤销历史 | SPEC-10 另行要求；本文的回执不依赖撤销历史 |
| 回执签名或跨机器的请求键 | 对外 Agent 接口恢复（审查报告 T10） |

### 4.6 验收

这些验收都不需要外部 Agent。原生服务测试可以在同一个临时数据目录上先后构造两套 `Journal`、`AssetStore`、`Kernel` 与 `Service`，用来模拟 Worker 重启，现有的恢复测试就是这样做的（`native/tests/document/kernel/test_recovery.cpp`）。

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| R1 | 提交一次，重建 Service，用同一个键重试 | 回复带 `restored: true`，版本与首次相同，文档只多一步 | 原生服务测试 |
| R2 | 撤销一次，重建 Service，用撤销的键重试 | 不再撤销第二次，状态 `committed` | 原生服务测试 |
| R3 | 连续提交 300 次越过内存缓存容量，并触发一次检查点压缩，然后查询第一个键 | 状态 `committed`，版本正确 | 原生服务测试 |
| R4 | 内存预算不足的 `image.place` 被拒绝，重建 Service 后查询 | 状态 `rejected`，错误码 `OUT_OF_BUDGET` | 原生服务测试 |
| R5 | 第二步引用不存在的图层，整笔失败 | 像素、历史与版本都不变（SPEC-02 §10.3） | 原生服务测试 |
| R6 | 在编辑器里提交时杀掉 Worker，等待恢复 | 页面不报“提交失败”，历史里只有一次该操作 | e2e，需开发会话 |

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
| 校样色域警告 | `native/src/document/kernel/readers_proof.cpp:24-48` | 配置摘要、目标、意图、尺寸 | 键正确，但它是函数内静态量，回执里的 `reused` 取决于别的文档或测试（N3） |
| 页面缩略图 | `apps/editor-ui/src/session/thumbs.ts:87` | 图层 `generation` | 正确，挂在 `DocumentSession` 上 |
| GPU 页上传 | `apps/editor-ui/src/render/gpu/pageStreamer.ts:54`、`:87` | 页面自增的上传代数 | 正确，挂在 `DocGpu` 上 |
| 操控变形网格 | `apps/editor-ui/src/actions/transform/puppet.ts:16-23` | 只有图层 id | 错误，跨文档串扰（N1） |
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
| 颜色配置 | 输出的 `ColorDesc` 与校样设置（§6.5） | 同一像素，不同色彩管理 |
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
| D1 | 外链智能对象上填色、撤销，再另存 PSD | 源块写回，撤销前后内容身份相同（SPEC-01 §10.3，M442 负责） | 原生服务测试 |
| D2 | 对一个调整层改参数再撤销，比较派生缓存键 | 撤销后的键与改之前相同，显示代数不同 | 原生单元测试 |
| D3 | Image ▸ Duplicate 之后在两个文档里各开一次操控变形 | 各自的网格来自各自的像素（N1 的验收） | 页面单元测试 |
| D4 | 两个 Kernel 各请求一次相同的校样 LUT | 第二个 Kernel 的首次回执 `reused` 为 false，LUT 字节相同（N3 的验收） | 原生单元测试 |

## 6. 时间、采样与格式描述

### 6.1 现有代码

Worker 里没有时间类型。图像文档在各领域眼里是不随时间变化的源，原有图层不需要逐帧存储（审查报告 §8.2），所以图像阶段对时间的唯一要求是：带时间的请求可以把图像当作在任何时刻都相同的源来读。颜色方面，文档带一份 ICC 配置（`native/include/editor/document/document.hpp:134`，`native/include/editor/color/color_profile.hpp:27-35`），像素读回的回复已经写明格式与 alpha 规则（`native/src/worker/methods/read.cpp:61-66`）。

### 6.2 契约：有理时间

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

### 6.3 换算规则

换算 `value × from / to` 用 128 位整数中间值计算（GCC 与 Clang 的 `__int128`，C++17 即可，ADR-010），结果超出 int64 时报错，不截断。区间的两端各自独立换算，从粗时基到细时基时两端都向下取整。因为相邻区间共用同一个端点，而同一个端点总是换算成同一个整数，所以首尾相接的区间换算后仍然首尾相接，既不重叠也没有缝。反方向（从采样边界找帧）用向上取整：结果是第一个起始采样不早于该边界的帧。这样帧到采样再到帧的往返是精确的。

### 6.4 算例：第 300 帧起的 90 帧

这是第一份跨域夹具的切点（ARCH §11.5）。一帧对应 48000 × 1001 / 30000 = 1601.6 个采样，即帧号乘以 8008/5。

| 量 | 帧 | 秒 | 采样 |
|---|---|---|---|
| 起点 | 300 | 10.01 | 480480 |
| 终点（不含） | 390 | 13.013 | 624624 |
| 长度 | 90 | 3.003 | 144144 |

两端都恰好是整数，因为 300 与 390 都是 5 的倍数。

### 6.5 算例：不能整除的单帧切点

在第 301 帧处切开，切点不落在整数采样上。按 §6.3 的规则，第 301 帧的起点是 floor(301 × 8008 / 5) = floor(482081.6) = 482081。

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

### 6.6 契约：颜色描述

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

### 6.7 暂不做

| 内容 | 触发条件 |
|---|---|
| 页面侧的时间类型 | 页面出现时间线界面 |
| 可变帧率与时间重映射 | 剪辑域立项 |
| 色度子采样与 YUV 平面布局的实际使用 | 第一条视频解码链路（阶段 3） |

### 6.8 验收

| 编号 | 做法 | 通过条件 | 运行位置 |
|---|---|---|---|
| T1 | §6.4 的切点换算 | 采样区间 [480480, 624624)，144144 个 | 原生单元测试 |
| T2 | §6.5 的单帧切点，再对 [300, 390) 逐帧求和 | 每个切点往返精确，逐帧采样数之和等于 144144 | 原生单元测试 |
| T3 | 换算接近 int64 上限的值 | 报错，不截断 | 原生单元测试 |
| T4 | 读 sRGB、Display P3 与灰度文档的颜色描述 | 字段与配置一致，`alpha` 为 `straight` | 原生单元测试 |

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
| `color` | `ColorDesc`（§6.6） | 文档配置，`straight` | 提案 |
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

审计对账（[2026-12-06_audit-reconciliation.md](audit/2026-12-06_audit-reconciliation.md) §3.1）列出的三处串扰看起来是三个局部缺陷，原因却是同一个：状态的所有者、作用域和寿命没有约束。操控变形的网格缓存是模块级变量，只按图层 id 区分，而草稿已经按文档停放，于是另一个文档会覆盖它（N1，`apps/editor-ui/src/actions/transform/puppet.ts:16-23`）。校样色域缓存是函数内静态量，进程里所有 Kernel 共用，回执字段取决于之前别的文档或测试做过什么（N3，`native/src/document/kernel/readers_proof.cpp:28-29`）。历史上限是 `DocumentSession` 的可变静态字段，由两处写入，测试之间互相影响（N6，`apps/editor-ui/src/session/session.ts:61-63`）。媒体内核会带来更多文档、更多领域，以后还有并发的 Agent，同类问题只会更多，所以这里定一条统一规则，而不是逐个修变量。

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
| 页面模块级 `let` | 48 | 0 | 0 | 48 | 12 | 48 |
| 页面模块级集合 | 29 | 9 | 4 | 16 | 0 | 16 |
| 页面类的可变静态字段 | 3 | 0 | 0 | 3 | 0 | 3 |
| 页面与后端的模块级单例 | 9 | 4 | 0 | 5 | 1 | 5 |
| Worker 函数内可变 `static` | 5 | 3 | 0 | 2 | 0 | 2 |
| Worker 命名空间级可变量 | 2 | 2 | 0 | 0 | 0 | 0 |
| Worker `thread_local` | 52 | 52 | 0 | 0 | 0 | 0 |

页面一侧“已符合”的九个集合都是以上下文对象为键的 `WeakMap` 或 `WeakSet`（例如 `actions/core/docState.ts` 的附着槽），它们本身就是把状态挂到所有者上的机制。有跨文档风险的 13 项里，11 项是工具草稿或单槽缓存，归 Tool Session，这正是 N1 的同类问题；另外 2 项（图像资源的监视与注释队列）归 Document。Worker 一侧的 `thread_local` 全部是每线程的暂存缓冲区或线程路由标记，内容不跨调用保留语义，归 Render 与执行层的例外类别。

### 9.5 门禁

两项检查都沿用 `tools/check-rules.ts` 里 `LONG_FILES` 与 `STORAGE_SITES` 的做法：例外表按文件记数量，数量只减不增，文件不存在或数量下降时提示删表项。

| 检查 | 范围 | 识别什么 | 例外表 | 放在哪里 |
|---|---|---|---|---|
| 页面模块状态 | `apps/editor-ui/src` 与 `apps/editor-backend` 的非测试文件 | 顶层 `let`；顶层 `const` 绑定到 `new Map`、`new Set`、`[]`、`{}` 而类型不是只读；类的非 `readonly` 静态字段；顶层 `new` 出来的类实例 | `MODULE_STATE`，初值按盘点填入，以上下文对象为键的 `WeakMap` 与 `WeakSet` 不计 | `tools/check-rules.ts` 新增一节 |
| Worker 可变静态量 | `native/src` 与 `native/include` | 非 `const` 的函数内 `static`；命名空间作用域的非 `const` 变量；`thread_local` | `NATIVE_STATE`，每项写类别：进程分配器、共享不可变瓦片、每线程暂存、线程路由；`thread_local ScratchBuffer` 按类别整体放行 | tools 目录下新脚本 `check-native-state.ts`，作为 `bun run check` 的一步 |

### 9.6 迁移顺序

先修三处已经确认的串扰，再立门禁，这样例外表的初值就不包含它们；然后按上下文分批搬迁，每批让例外表缩短。

| 顺序 | 条目 | 内容 | 上下文 |
|---|---|---|---|
| 1 | N1 | 操控变形的覆盖率与网格挂到 Tool Session（草稿）上，键带文档 id | Tool Session |
| 2 | N3 | 色域缓存改为 `Readers` 的成员 | Application（Kernel） |
| 3 | N6 | 历史上限与预算改为注入的配置对象，不再是静态字段 | Application |
| 4 | 门禁 | 两项检查进 `bun run check`，例外表按盘点减去前三项 | 无 |
| 5 | Tool Session | 内容感知填充、移除工具、选区手势、调整取色、磁性套索的模块状态搬进按文档停放的 Tool Session | Tool Session |
| 6 | Application 与 Workspace | 剪贴板、字体、对话框记忆、传输钩子、视口端口、显示工厂与 GPU 设备在入口处创建，测试各建一份 | Application、Workspace |
| 7 | Worker 读缓存 | `ReadCache` 从 `Readers` 搬到每个 `Document` | Document |

## 10. 分阶段实施清单

规模按里程碑估计：S 是一两天，M 是一周以内，L 超过一周。“现在可做”指不依赖 T10，也不依赖 M442。依赖 M442 的条目在它合入以后开始。所有条目都不需要对外 Agent 接口。

| 编号 | 内容 | 规模 | 依赖 | 现在可做 | 验收 |
|---|---|---|---|---|---|
| ST1 | N1：操控变形缓存搬进 Tool Session | S | 无 | 是 | D3，审计 N1 的 `puppet.test.ts` |
| ST2 | N3：色域缓存搬进 `Readers` | S | 无 | 是 | D4 |
| ST3 | N6：历史配置改为注入 | S | 无 | 是 | 审计 N6 的测试 |
| ST4 | 门禁：页面 `MODULE_STATE` 与 Worker 可变静态量检查 | S | ST1–ST3 | 是 | 新增一个模块级 `let` 时 `bun run check` 失败 |
| MK1 | 名称分离：页面 `AssetRef` 改为 `AssetLease`，protocol.md 写明租约语义 | S | 无 | 是 | A4 |
| MK2 | 请求键写进日志与检查点，启动时建回执索引，重启后重放 | M | 无；与 M442 都改 `recovery.cpp` 时先合 M442 | 是 | R1、R2、R3 |
| MK3 | `request.status`、拒绝日志、页面在 Worker 重启后查询在途请求 | S | MK2 | 是，MK2 之后 | R4、R6 |
| MK4 | `Rational`、`TimeRange` 值类型与换算函数 | S | 无 | 是 | T1、T2、T3 |
| MK5 | `ColorDesc` 与 `BufferDesc` 值类型，读回回复加 `color`（提案经评审后） | S | 无 | 是 | T4、B1 |
| MK6 | 作业预算账：CPU 与暂存盘预留、`job.progress` 汇报、取消归还 | M | 无 | 是 | B2、B3 |
| ST5 | Tool Session 统一（§9.6 第 5 步） | M | ST4 | 是，ST4 之后 | 例外表减少，停放测试 |
| ST6 | Application 与 Workspace 上下文对象（§9.6 第 6 步） | M | ST4 | 是，ST4 之后 | 测试打乱顺序运行通过 |
| ST7 | `ReadCache` 搬到每个文档 | S | 无 | 是 | 两个文档交替读，命中率不互相影响 |
| MK7 | 派生缓存键与失效记录，`generation` 只留在显示缓存 | M | T03（M442） | 否 | D1、D2 |
| MK8 | `AssetRef` 落到智能对象：`smart.file.ref`、PSD `lnk2` 映射、日志与恢复 | M | T03（M442）、MK1 | 否 | A1、A2、A3 |
| MK9 | 外链智能对象：定位、重定位、跟随更新作为事务 | L | MK8，运行时文件授权 | 否 | 移动外部文件后重定位，固定版本可重放，跟随引用报告新版本 |
| MK10 | 跨文档作业协调者与作业回执 | M | MK2、MK3 | 否，等第一个多文档命令 | SPEC-02 §10.3 第二项 |
| MK11 | 阶段 2 的品牌片尾夹具，经内部路由 | L | T03 完成，MK2、MK3、MK8、MK10，评审同意走内部路由或 T10 恢复 | 否 | ARCH §11.5 |

建议的第一个里程碑是 ST1、ST3、ST2、ST4，即用户点名的 N1、N3、N6 加门禁，四项都是 S，都不碰 M442 正在改的文件。第二个里程碑是 MK1、MK4、MK5，三个纯值类型和改名，可以并行。MK2 与 MK3 是阶段 1 最重要的交付，因为阶段 2 能否走内部路由取决于它们，建议在 M442 合入后紧接着做，以免与它在恢复代码上冲突。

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
