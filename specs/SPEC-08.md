# SPEC-08 — Host Permission Broker / 宿主授权

> 状态：Draft for Implementation · 版本：1.2.2（2026-11-22 平台修订 v1.2.6） · 语言：C++17 + TypeScript · 责任层：S1/A2

## 1. 目标与边界

本规范定义 **Host Permission Broker / 宿主授权** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-06, SPEC-07。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** Dopame 授权从 Host Adapter 进入；不得把宿主直接授予 JS 的能力无验证转发给 Native Worker。
2. **MUST** 授权令牌必须绑定 principal、resource、operations、expiry、scope 与审计信息。
3. **MUST** Agent 提议不等于用户授权；敏感写文件、外传模型、进程执行需独立审批。
4. **MUST** 撤权必须可传播至运行中任务；Worker 只访问显式允许的文件/服务。平台**没有沙箱**（缺口 G6），这一条由产品代码自律与审计保证，规范和对外说明中不得声称由平台强制。
5. **MUST** 区分 App、Shell、System Service 权限等级；禁止默认借用桌面超级权限。

## 4. 接口与数据模型

- `PermissionGrant{principal,resource,actions,expiry,nonce}`
- `IPermissionBroker::authorize/revoke/check`
- `HostAdapter(Dopame/macOS/Windows/Linux)`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 未授权访问和越权路径访问始终失败。
- [ ] 用户撤销后进行中的文件/网络操作必须停止或安全结束。
- [ ] 伪造 UI ref / Token 不可取得文档对象写权限。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。平台能力、限制与实测数据以 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md) 为准（v1.1 起取代官方网页文档作为依据），并注明会话 / 宿主与运行时版本。

## 9. 平台约束（v1.1）

以下事实来自 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)（[S] 源码 / [M] 实测）。平台缺口编号 G1–G13 见该文件 §5。

- 平台没有 Landlock/seccomp；页面 realm 能拿到运行时的 `sys`（读写文件、spawn）；Backend 和原生 Worker 是普通用户进程，可以读整个 home [S][M]。
- Backend 不能导入 `acde:` 模块，也拿不到用户所选文件的路径；授权只能以“句柄读出的字节”形式经页面传给 Backend（缺口 G7）[S]。
- 只有相机、麦克风、空闲检测会弹出用户授权；其他能力在清单里声明即授予 [S]。`acde:capabilities` 在会话和宿主都不安装（G15）[S][M]，能力探测须用动态 `import()` 加降级。
- 桌面服务不校验调用方（G17）[S]：第三方应用只要在清单 `services` 中声明，就能调用 dopame `assistant` 的 `waiting.answer`（批准 dopame 本地审批；系统总管的确认自基线 2.4.0 起只能拒绝）、`secrets.*`、`setModelProvider`、`systemAgent.*`、`frontends.*`；声明 `desk` 的应用能劫持设置窗口发来的机密，声明 `store` 的应用能让系统总管静默安装官方包（G29）。编辑器的审批和密钥管理必须自建，不得借用第一方服务；**清单不得声明 `desk`、`store`**，声明 `assistant` 时只用对话类方法，绝不调 `systemAgent.*`、`frontends.*`、`plugins.*`、`waiting.*`；该问题应报告给 Dopame。
- **`acde:` 调用参数不得含 `undefined`**（v1.2.6）[S]：会话里经管家的调用会去掉末尾的 `undefined`，中间位置或数组里的 `undefined` 直接抛 `TypeError`（宿主没有管家，不会报错，开发期发现不了）。可选参数省略或传 `null`；Host Adapter 在发出前检查，并有单元测试覆盖。
- **编辑器窗口对 Agent 开放**（v1.2.6）[S]：第三方应用不能自标 `sensitive`，窗口在系统总管眼里是 `normal` 档，Agent 经 `inspect` 操作编辑器窗口直接放行、不要确认，dopame 也不把看到的窗口内容当作不可信。平台没有让应用拒绝 Agent 的手段；规范和产品文案**不得声称**编辑器窗口受平台保护。需要保护时向 Dopame 提需求，产品侧的审批（M3）照常在编辑器内完成。

