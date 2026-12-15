# Mirage 项目协作约定

## 适用范围

本文件适用于 Mirage 仓库中的全部自研代码、测试、文档与构建配置。`third_party/`
中的上游代码（pinned `mira`、`mirador`、`eui-neo` 及其内嵌依赖）遵循其自身约定；除非任务明确
要求升级或修复依赖，否则不要修改其中的代码。本文件是仓库级最高强制约束，与
[项目管理与工程规范](docs/project/project-standards.md)（下称"工程规范"）配套使用：
本文件定义底线，工程规范定义完整流程、模板与证据要求。

## 项目管理与文档规范

所有计划、里程碑、设计、决策、验证证据和文档变更必须遵循工程规范第 1-8 节。开始非平凡
变更前，必须确认所属计划工作项、相关设计和决策依据；完成时必须同步更新任务状态、测试
结果、验收证据以及受影响文档。环境限制导致的未执行验证不得标记为完成，必须记录原因、
负责人和补跑条件。

## 产品目标

Mirage 是基于 Mira 构建的 Linux / Windows 桌面端产品，为 Mira 提供完整的 PC 运行
环境、桌面交互能力与产品界面，使通用 Agent 能够进入用户真实的桌面工作环境执行任务。
核心闭环为：

`用户在 Mirage 提交任务 -> Mira 规划并产生行为 -> Desktop Environment 执行桌面动作
-> Desktop Observation 回流 -> Mira 验证并继续`

实现必须保持 Agent 行为层与具体平台解耦：UI Automation、AT-SPI2、X11、Wayland 等
平台能力只能通过 Platform Backend 接入，不得渗入 Desktop Environment 接口或 Mira
行为层。优先围绕以下接口形成稳定边界（见设计文档
[《Mirage：Linux - Windows 桌面端设计方案》](docs/design/Mirage：Linux%20-%20Windows%20桌面端设计方案.md)）：

- `DesktopEnvironment`：以 Provider（Application / Window / Accessibility / Screen /
  Input / Clipboard / Filesystem / Process / Notification）形式提供统一的 PC 环境
  能力。
- `DesktopObservation`：向 Mira 提供结构化的桌面状态，使 Semantic 与 Visual 快照
  共同构成可验证的感知输入。
- `ElementReference` / `VisualReference`：为 Snapshot 中的可交互对象提供可执行、可
  解析的临时引用，由 Mirage 在行为执行时解析为平台对象或坐标。

## 并发与生命周期：使用 mira 交付的 kairo（Executor）能力

Mirage 的核心直接依赖为 pinned `mira`，由其锁定 `mirador`；UI 专用依赖 `eui-neo`（dev 完整提交锁定）由维护者明确授权，边界见 DEC-033，不使用其 async/network/audio 承载业务并发。executor 是 mira 交付、随其传递引入
的并发能力组件（`third_party/mira/third_party/kairo`，上游 v0.6.0 起由 Executor 更名而来，下称 kairo），不是独立的
第三个依赖：Mirage 通过 pinned mira 使用其能力管理所有并发任务和运行生命周期，不自建、
不单独 pin 第二份 Executor。集成时以其公开头文件、
`third_party/mira/third_party/kairo/docs/API.md`
和 `third_party/mira/third_party/kairo/docs/skill/kairo-integration/SKILL.md`
为准；本地资源与 pinned 版本一致，优先于其他版本的文档。

以下规则是强制要求：

1. 所有异步任务、延时任务、周期任务、依赖任务、阻塞 I/O worker、实时控制任务及其启动、
   停止、等待和诊断，必须通过 Executor 的公开能力管理。创建、接纳、取消、排空、关闭、
   完成和失败必须对 Executor 保持可见。
2. 自研代码不得使用 `std::thread`、`std::jthread`、`std::async`、自建线程池、私有定时
   调度器、detached worker 或脱离 Executor 生命周期的 fire-and-forget 工作。平台 API
   要求线程亲和时（如 UI Automation / AT-SPI2 事件循环、Win32 消息循环），将其封装在
   Platform Backend 中，并通过 Executor 支持的外部事件循环或扩展边界协调。
   测试脚手架豁免：`tests/` 中模拟平台线程亲和（GLib 主循环、Win32 消息循环/线程池
   定时器）或注入取消/竞态的受控线程，允许直接使用 `std::thread`，但必须随 fixture
   RAII join、生命周期对测试可见，且不得替代被测代码自身的 Executor 路径。
3. 普通有限任务优先使用 `submit_auto()`，并保留、消费其 `future`。成功入队只表示
   admission，不等于执行成功；影响任务结果的异常不得被丢弃。
4. 跨执行上下文通信按语义选用 `executor::comm` 组件：逐条 FIFO 用 `MpscChannel`，最新
   状态用 `LatestMailbox`，一致快照用 `DoubleBuffer`，实时路径用 `RealtimeChannel`，
   多订阅广播用 `Topic`，启动阶段协调用 `PhaseGate`。不得自建 ad-hoc 队列，也不得以
   "共享可变状态 + mutex + 条件变量"替代 executor 通信。Agent 事件流向 Mirage UI 的
   推送属于多订阅广播或多路状态分发，必须优先映射到上述组件。
5. 长期阻塞 I/O 使用 Executor 的 blocking worker 生命周期能力；允许抖动的后台周期任务
   使用 timer 能力（`submit_delayed`/`submit_periodic` 及 `TimerHandle`）；固定周期或
   低延迟控制使用 realtime/low-latency 能力。不得用普通周期任务冒充实时控制。
6. 取消必须是协作式的：优先 `submit_cancellable` + `StopToken`/`request_task_cancel`，
   使排队期与运行期取消进入 Executor 生命周期视图。长任务和循环必须定期检查取消状态，并
   保证等待、网络和平台动作具有可解除阻塞的路径。超时不是强制终止，queued soft timeout
   不覆盖运行中任务。
7. Executor 必须由明确的外部 owner 初始化和关闭，每个进程的 owner 唯一。Mirage 按进程
   确定唯一 owner：主服务进程（含托盘载体，DEC-045）的 owner 是 Runtime Service（见设
   计文档第 12 节）；pet、native 前端等独立 UI 进程在各自进程内持有唯一的进程级 owner
   （DEC-030 EXEC-01、DEC-037）。关闭顺序为：停止任务生产者，发出取消
   或停止请求，回收 worker/实时路径，等待需要完成的有限任务，最后由非 worker 线程执行
   `shutdown(true)`。不得从 Executor worker 内完成自等待或最终 teardown。
8. Runtime Service、Mira Host、Desktop Environment 和 Platform Backend 不得各自隐藏
   全局 Executor 生命周期。依赖通过构造参数或明确 context 传递；资源所有权、任务句柄和
   关闭顺序必须可见且可测试。
9. 使用 Executor 的监控、状态、失败事件和 `executor::comm` 统计作为任务健康的事实源；新
   任务路径必须使 admission 拒绝、执行失败、超时/取消、背压和关闭状态可经 Executor 设施
   观察。不得建立平行任务监控子系统。
10. 队列容量（含 `max_in_flight_tasks` 总量准入）、背压/drop 策略、超时、取消和关闭中的
    提交必须转化为明确结果与事件，不得静默重试、无限排队或吞掉失败。
11. 第三方库回调（平台 SDK、MCP 传输等）只做有界校验和投递，业务 handler 不得直接在
    第三方线程执行；经第三方事件循环的延续派发须遵守集成指南的豁免纪律并保持可追溯。

## mira / mirador 能力路由与文档

Mirage 的功能优先复用 pinned `mira` 与 `mirador` 已交付的对应能力。实现任何非平凡能力
前，先按下列路由确认承载方，并核对该依赖的公开头文件与文档，不得重复实现依赖已有的
能力：

- 并发任务、定时、取消、生命周期与进程内通信 → mira 交付的 executor 能力（强制规则见
  上一节）。
- Agent 运行控制面与任务 / 会话状态机 → pinned `MiraRuntime`（`Mira::core`），API 文档
  见 `third_party/mira/docs/api/`。
- JSON 编解码 → mira 的 `mira/json.hpp`。
- 视觉感知（变化检测、OCR / 检测后处理、证据融合、SoM 渲染等）→ mirador 对应模块，
  以其公开头文件与 `third_party/mira/third_party/mirador/docs/`（design、decisions）为准。
- Mirage 产品特有面（本地 IPC、桌面 Provider、权限判定、产品状态持久化等）由 Mirage
  自研，但实现前必须先核对 mira / mirador 公开 API，确认依赖确无对应能力后再自研。

设计和实现并发行为前，先使用 pinned 依赖自带的资源，按其路由说明只加载相关的 router 和
capability card，不读取无关卡片或实现源码：

- 应用集成：`third_party/mira/third_party/kairo/docs/skill/kairo-integration/SKILL.md`。
- 仅在获得修改 Executor 本体的明确指示后，才使用
  `third_party/mira/third_party/kairo/docs/skill/kairo-maintainer/SKILL.md`，并
  遵循其 source、invariant、test 和 documentation 检查。maintainer skill 不是修改依赖
  的隐式授权。
- 用户指南：`third_party/mira/third_party/kairo/website/`（zh/en）中 lifecycle、
  submission、communication、monitoring、failure、realtime 与 reliability 各节。公开
  头文件与 pinned 指南是权威，优先公共 facade 和文档化组件，而非本地抽象或实现细节。

## 依赖能力缺口与反馈台账

Mirage 的核心直接依赖为 pinned `mira`，由其锁定 `mirador`，另有 UI 专用 `eui-neo`（DEC-033）；kairo（含于 mira，前名 executor）经 mira 传递引入。
不得为了绕过依赖的能力边界而静默引入另一套并发或生命周期设施。当确认 mira / mirador 无法
满足 Mirage 的合理需求时，必须按工程规范第 9.4 节执行反馈流程：

1. 先核对依赖当前版本的公开头文件、API 文档、集成指南及相关测试，排除 API 选型错误、配置
   错误、平台限制和应用层职责；涉及 kairo 时，先确认其公开接口确实无法承载。
2. 在 `docs/dependency_feedback/ledger.md` 中新增唯一编号（`MIRA-YYYYMMDD-NNN` 或
   `MIRADOR-YYYYMMDD-NNN`）的反馈记录，附可复现证据、影响范围、期望语义、建议的最小能力、
   延期影响和可验收结果。只写"依赖不支持"不构成有效记录。kairo 层缺口以 `MIRA-*` 条目
   登记（executor 由 mira pin 并交付，Mira 上游经其自身的 executor 反馈流程消化），不直接
   向 executor 反馈。
3. 在相关代码、测试或设计文档中引用该反馈编号。
4. 确需临时方案时，将其限制在单一 Platform Backend / Adapter 边界内，说明行为差异、风险、
   移除条件和测试覆盖；临时方案不得创建线程、队列或调度器。
5. 未经明确授权，不直接修改 `third_party/` 下任何 pinned 代码（mira、mirador 及其内嵌
   依赖）来掩盖集成问题，也不把项目特有策略下沉到通用依赖；先报告并等待明确指示。

以下情况不是依赖能力缺口：UI Automation / AT-SPI2 适配、X11 / Wayland / Portal
映射、桌面业务状态机策略、错误使用已有 API、平台本身不提供所需权限（如 Wayland 截图
授权）。它们应在 Mirage 对应的 Platform Backend 或 Desktop Environment 层解决。

## Runtime 与状态模型

- 核心对象必须实现为可推进、可观测、可中断的显式状态机，而不是不可中断的单体 `run()`。
  Mira Host、Task 与 Desktop Action 的标准状态集在 M1 里程碑冻结并写入设计文档。
- 每个推进步骤应是有界工作单元；耗时网络请求、I/O 和控制循环交给 Executor 管理，并通过
  结构化结果推动状态转换。
- Task 与 Session 必须有稳定 ID、取消上下文和生命周期所有者。终态必须幂等；迟到的响应或
  动作结果不得让已取消/已完成任务重新进入活动状态。
- Human Takeover / 紧急停止必须阻止新的自主动作，取消或安全收敛正在执行的键鼠输入与
  桌面操作，并在恢复前重新观察环境。

## 工程约束

- 使用 C++20 和 CMake（≥ 3.25）+ `CMakePresets.json`；公开 API 避免暴露平台与第三方
  类型（包括 mira / mirador 及其内嵌 executor 的头文件类型），平台相关编译单元保持
  可选。依赖方向指向抽象：`apps/ui -> runtime -> desktop -> platform`，`integration`
  适配 pinned 依赖；Adapter 依赖 Core 接口，不得反向依赖。
- 所有跨线程共享状态必须有明确所有权或使用 Executor 提供的通信原语；不得依赖隐式全局
  可变状态。所有队列、缓存和并发 operation 都有容量或预算上限。
- 为状态转换、取消竞态、关闭顺序、队列拒绝、平台边界校验和 Snapshot 引用解析编写测试。
  新增并发路径时至少验证：正常完成、任务异常、提交拒绝、执行中取消、超时、shutdown。
- 快速开发阶段不配置、构建或运行 ASAN/UBSAN/TSAN，以 `native-release` 增量构建及
  相关非 sanitizer 测试验证。san 系列只在发版前执行；发版前运行 ASAN/UBSAN，涉及
  跨上下文状态、关闭或多进程存储时纳入 TSAN/故障注入。保留预设，未执行不得标记通过。
- 变更公开契约时同步更新设计文档和示例。不得宣称未通过目标平台或基准验证的实时性、性能
  或跨平台保证。

## Git 提交与仓库纪律

Commit、分支、MR、评审与合并必须遵循工程规范第 10 节。要点：

- Commit Message 使用 `<type>(<scope>): <subject>`；type 限于
  `feat`/`fix`/`refactor`/`perf`/`docs`/`test`/`build`/`ci`/`chore`/`revert`，scope 取自
  仓库约定的模块词表（`desktop`、`runtime`、`platform`、`integration`、`apps`、`ui`、
  `tests`、`docs`、`build`、`deps`）。一个 Commit 对应一个独立逻辑修改；含义不明确的提交
  说明不可接受。
- `master` 是保护分支，只能经 MR 合入；不得 force-push 或改写已发布历史。
- MR 标题同 Commit 格式，描述必须包含修改内容、修改原因、实际执行的测试和影响范围；
  未执行测试不得填写"测试通过"。
- 提交前检查 `git status` / `git diff` / `git diff --cached`：不包含无关格式化、临时 Debug
  代码、运行日志、编译产物、IDE 文件、大文件和敏感信息；不把无关工作树改动带入提交。
  `third_party/mira`、`third_party/mira/third_party/mirador`、`third_party/eui-neo` 只能以 submodule 指针变更进入提交，且必须与
  `dependencies.lock.json` 同步更新。
- `user.name` 与 `user.email` 必须是提交者本人，严禁使用他人身份提交。
- Agent 可以在需要触发或验证 CI 时创建范围化 commit 并以普通非 force 方式 push 当前工作
  分支（含同一请求内修复 CI 失败的后续提交），但不得合并 PR、创建 release/tag、修改仓库
  设置或推送他人分支；这些操作仍需用户明确授权。
- 认证凭据不得打印、复制进仓库、写入远程 URL、暴露于进程参数或日志。`gh` CLI 可用于
  GitHub API 操作，使用前以 `gh auth status` 确认身份。

## 完成定义

一项 Mirage 变更只有在以下条件满足时才算完成：职责位于正确层；未重复实现 mira /
mirador 已交付的对应能力（路由见「mira / mirador 能力路由与文档」一节）；全部任务受
Executor 管理；取消和 shutdown 路径闭合；失败对调用方和 Observer 可见；关键事件可复现；
相关测试通过；计划状态、设计、决策和验收证据已经同步；Commit 与 MR 符合仓库纪律；若
遇到依赖（mira / mirador）能力缺口，反馈台账已经按要求登记并被实现引用。
