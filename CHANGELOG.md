# CHANGELOG

本文件按工程规范第 10.5 节维护，按发布点记录功能、修复、兼容性影响和依赖变化。
发布点与里程碑计划的"建议发布点"一一对应（见 `docs/plans/`）。

## Unreleased

- M15-29k2（DEC-161）`session.chat` 必须携带 `message_id`，客户端与服务须同步升级。
  新增只读 `session.chat.receipt`。原生界面在接纳超时后补查一次，无法确认时保留草稿。
  保留历史内的同一消息可取回原回执，旧历史仍可读。详见[发送示例](docs/examples/deployment-tools.md)。

- M15-27（DEC-159）同步 Mira 开发版。`session.chat` 移除 `agent`，统一经过 `complete_turn`。
  `access` 缺省禁止桌面访问，客户端与服务须同步升级。草稿和对话正文取消独立 16 KiB 限制。

### 依赖

- pinned `mirador` `cb45a102` → `5565436`（上游 M8-01…06，PR #43/#44/#46/#47）：
  消费预算 OCR 契约（上游 DEC-025，opt-in `BudgetedOcrBackend` SPI +
  `ocr_batch.hpp`）；旧 `OcrBackend`/`run_ocr` 签名与全有或全无语义零变化，
  includes 纯增量，嵌套 googletest 与 ncnn pin 不变。

### 功能

- DEC-156：普通 Agent 结算后保存私有任务经验。已验证的独立应用启动或链接交接步骤
  自动进入工作流目录成为待审草稿，链接需重新填写。CLI 按会话轮次 ID 查询经验。

- DEC-155：修复视觉历史淘汰阻塞已交付事件确认的问题，保存逐请求 ACK 结果。
  较大后台源连续两次全帧执行超时后以较小识别图恢复，显式精读保留原有精度路径。

- DEC-154：会话收尾保存 Mira 运行事件和视觉事件的供给、请求与消费摘要。
  常驻感知区分采集源中断和 OCR/YOLO 降级，提供任务游标及排队、执行两类超时。
  [诊断字段与兼容边界](docs/decisions/DEC-154-session-perception-event-trace.md)。

- DEC-153：Mirage 自动管理随包视觉资源，移除设置中的 JSON 路径和文件选择器；
  历史空路径或自定义路径不覆盖内置模型，坏包提示修复或重装。设置仅保留可调整项，
  移除资源状态和保存/重新读取；开关自动保存，失败回滚，进入页面自动读取。

- DEC-152：新增默认关闭的累计运动时间选帧实验，原生「桌面工具」可切换并保存，
  重启生效；CLI 显式配置优先。分层采样期间独立保留预览，
  补充明显变化和最大间隔样本；复用原时间拼图/自动供图/Completed 消费账。
  选帧不刷新 OCR/对象证据，提供候选/保留/拒绝计数与拼图选帧原因。
  [配置及限制](docs/examples/temporal-motion-selection.md)；真实视频/在线收益待验。

- DEC-137：修复动作验证回填导致过程日志超过分类预算后停止更新；旧详情有界
  省略并保留最新结果/终态。AT-SPI 增加同代多子树原子展开；生产桌面任务要求
  导航/内容用途声明，内容默认自动低清拼图，仍须实际供图和评估才能成功。
  [示例](docs/examples/session-evidence-and-task-purpose.md)说明兼容边界与完整产品构建；
  真实在线成本、意图和视频语义正确性仍待验。

- DEC-136：wait 1.1.0可选until=content_ready，在一次既有工具调用中合并自动
  内容供图尚未就绪的媒体帧唤醒；保留非媒体事件、来源/取消及原日志/ACK，
  原event模式兼容，无新增采图或模型请求。新增默认false的媒体关键帧事实位。
  [示例](docs/examples/content-ready-wait.md)和
  [验收](docs/compatibility/content-ready-wait-20261029.md)限定本机验证范围。

- DEC-135：内容begin可用auto_storyboard=true，让既有模型请求按需携带缓存低清
  拼图，省去取图工具往返；5秒门禁、完成评估/中断停止、低预算与显式待图优先。
  原手动流程兼容，后台CV/识别不降频、不新增模型请求；自动供图会退役旧输入
  引用。受控两帧模型请求4→3、取图工具1→0、图片数不变，见
  [示例](docs/examples/automatic-content-visual-supply.md)与
  [验收](docs/compatibility/automatic-content-visual-supply-20261029.md)。真实在线收益待验。

- DEC-134：storyboard 1.1.0新增window_ms与可选max_frames，从现有缓存选择
  2–4张未消费帧，按观察时间分散为一张拼图；原frame_ids模式保持。失败/预算
  扣留可重试，完成供图后即使ACK失败也不重复选择。没有新增采集或模型请求。
  [示例](docs/examples/observer-window-storyboard.md)与
  [验收](docs/compatibility/observer-window-storyboard-20261028.md)说明稀疏性与语义门禁。

- DEC-133：desktop.vision.content显式声明内容范围/声音要求，凭已完成供图引用评估；
  有效片段答案附固定稀疏说明，完整视频/声音证据不足、未评估或来源失效不能成功。
  [示例](docs/examples/grounded-content-assessment.md)与
  [验收](docs/compatibility/grounded-content-assessment-20261028.md)说明opt-in、语义未验证
  及真实媒体门禁，未增加图像缓存/调度或固定LLM调用。

- DEC-132：连续观察自动携带已完成请求实际呈现的事件帧/拼图时间证据，保留
  最多32样本元数据、时间跨度/间隔和来源中断；失败/未完成/缺图/预算扣留不计数。
  请求ID与完整工件身份防止相同像素误记新帧；事件帧补来源/时刻检查。
  [示例](docs/examples/temporal-video-observation.md)及
  [验收](docs/compatibility/delivered-visual-evidence-20261028.md)明确稀疏、无音频及
  不构成完整视频理解，整体供给仍≤8KiB。

- DEC-131：desktop.vision.focus支持1–4个已完成请求对象及wake/observe优先级，
  原子重验；只延后已确认observe身份的位置/外观唤醒，全部事件仍自动提交。
  关键/未知/非目标变化保守唤醒，任一目标失效整组回退；矩形/单对象兼容。
  [示例](docs/examples/multi-object-wake-priority.md)与
  [验收](docs/compatibility/multi-object-wake-priority-20261028.md)记录范围与限制。

- DEC-130：模型供给连续位置/外观事件可共享元数据，每行最多8次观察，逐次
  cursor/帧/时间/框保留；出现/消失和内容屏障独立。最多16输出行，事件数组
  7000B及完整8KiB预算保留，ACK仅覆盖实际完成请求的前缀。
  [协议示例](docs/examples/lossless-event-batching.md)及
  [验收](docs/compatibility/lossless-event-batching-20261028.md)记录范围与限制。

- DEC-129：desktop.vision.focus支持已完成模型请求的object_ref，按来源/对象/内容
  版本跟随已确认移动；失效恢复全局事件，wait返回attention_invalidated。矩形
  焦点也在来源变更/gap/失败后撤销；原事件ACK与其他任务不受影响。
  [使用示例](docs/examples/versioned-task-attention.md)及
  [验收记录](docs/compatibility/versioned-task-attention-20261028.md)保留跨未知帧继承、
  原首增量范围；普通批次由DEC-130、多对象显式优先级由DEC-131承接，自动语义层仍开放。

- DEC-128：Linux服务在配置OCR资源后默认使用分层视觉（5Hz采样、5秒完整巡检、
  有界跟踪）；旧Host的准入/变化比较同样先用≤320灰度工作图，识别缓存保持原图
  证据，坐标回映。新增`--perception-mode layered|legacy`、
  `--recognition-refresh-ms`、`--object-tracking on|off`，旧实验参数仍可用；
  legacy模式可回退同步策略。Windows保持legacy默认，目标平台门禁未关闭。
  [生产验证](docs/compatibility/layered-perception-production-20261028.md)记录配对性能、
  精度非退化和已知资源限制；640配置768MiB、高清配置1024MiB容量档，高清
  原768MiB目标未达，不宣称完整视频理解或跨平台实时性。

- DEC-118 分层视觉感知首增量（见
  [设计](docs/design/layered-visual-perception.md)）：连续感知管线显著性门控
  （媒体活动区状态机、实体无关微变化抑制、kGlobal 不作媒体确认证据、关键帧
  节流事件）；新增 `desktop.vision.focus` 注意力范围工具与观察摘要 `media`
  状态；`desktop.accessibility.semantic_snapshot` 支持 `max_depth`/`subtree`
  渐进下钻（折叠前沿节点渲染 `(+N children)`），窗口 ID 在标题变化后按应用段
  回退解析；常驻采样周期可配置 100–1000ms（`--perception-period-ms`，默认
  250ms）。媒体周期 OCR 跳过因上游周期账本证据声明契约撤回，登记
  MIRADOR-20261027-001。10Hz 端资源验收未跑，不宣称高频结论。
- DEC-076 交互图片 OCR 路径切换到预算执行（上游 M8-07 消费，见
  [兼容性报告](docs/compatibility/mirador-budgeted-ocr-20261021.md)）：
  `PpOcrPipeline` 并列装载 `PpOcrBudgetedBackend`（缺失即创建失败，不静默
  降级），`read_image_ocr` 以冻结参考配置（K=64、finalize_reserve 500 ms、
  `rec_unit_upper_bound` 100 ms）在 5 秒 deadline 内返回可消费报告——临近
  预算返回 partial（逐行完成态、停止原因、det 触顶与 deferred 几何诊断，
  `ImageOcrOutcome::diagnostics`），超时/取消仍显式失败；partial 仅是事实，
  不发布 actionable 视觉引用。新增受控验收工具
  `tests/manual/ppocr_budget_acceptance.{cpp,py}`（默认构建不参与 CTest、
  不依赖权重）。

## release-beta（2026-09-20）

首个打点发布。对应里程碑 [M1](docs/plans/m1-mira-host.md)、[M1.5](docs/plans/m1.5-ui-parallel-track.md)
与 [M2](docs/plans/m2-desktop-environment.md) 全部完成并通过退出条件复核（M2 复核记录
见里程碑文档验证记录，2026-09-20）。`release-alpha` 未单独打点，其内容随本发布一并
覆盖。

### 功能

- Mira Host 与 Runtime（M1）：Host 生命周期状态机（状态集冻结于 DEC-004）、任务提交 /
  取消 / 排空关闭、Runtime Service 进程形态与 Local IPC（Unix domain socket +
  长度前缀 JSON 帧，协议 v1 冻结于 DEC-007）、事件订阅与 wire schema 事实源
  （DEC-012，golden vectors 双端门禁）、Filesystem / Process Provider（范围 / 预算 /
  取消语义见 DEC-009）、Permission 框架（DEC-010）、本地状态持久化与 Recovery
  （DEC-011）、`mirage` CLI。
- UI 并行轨道（M1.5，DEC-013 harness 优先统一壳）：dev bridge、harness Web 前端壳
  （会话 / 工作流 / 设置），产品化 UI 属 M5。
- Desktop Environment 契约（M2-01，DEC-005 冻结）：Application / Window /
  Accessibility / Screen / Input / Clipboard / Notification 七个 Provider 接口
  （Filesystem / Process 随 M1）、结构化 SemanticSnapshot（节点预算 fail closed +
  确定性文本渲染）、多提示 ElementTarget 与解析顺序契约（reference → semantic →
  structural，visual 保留 M3、raw 显式）、DesktopObservation schema 1.0。
- Linux Backend（M2-02..M2-05，X11 / XWayland 一等路径）：X11 窗口枚举 / 激活 /
  几何与 RandR 显示器、根帧采集（display / window / ROI）、XTest 输入注入、AT-SPI2
  语义树采集与语义动作（activate / set_text，引用注册表随快照整体替换）、剪贴板
  读写（ICCCM / INCR 增量双向）、应用发现 / 启动 / 终止（GIO）、通知投递（GDBus）。
  平台能力缺失时编译 stub、访问器 null fail closed，capabilities 如实收缩（DEC-015）。
- Observation 组装与 Agent 观察面（M2-06）：`ObservationAssembler` 按需组装
  DesktopObservation（失败组件显式不完整、不静默）；`integration/mira` observe 能力
  如实上报，SemanticSnapshot 投影为 pinned `UiTreeSnapshot` 并经上游 validator 复验，
  Semantic Snapshot 进入 Mira 观察面。
- Permission Capability 词表随动作面扩展至 11 项（`window.activate` /
  `screen.capture` / `input.inject` / `clipboard.read` / `clipboard.write` /
  `application.launch` / `application.terminate` / `notification.post` 等）。

### 依赖

- pinned `mira` `cf0af75`（内嵌 executor `2ae4fc8`、mbedtls `068ff08`）与 `mirador`
  `50f5349`，见 `dependencies.lock.json`（M2-07 复核通过负向篡改校验）。
- `MIRA_WITH_MBEDTLS=OFF` 冻结为默认值（DEC-002 变更记录：运行面暂无 TLS 传输；
  接入真实模型网关时按触发条件重开）。
- Linux 系统依赖与事件循环接入决策见 DEC-015（D-Bus 栈选型 libatspi + GDBus、
  剪贴板机会性 pump、可选依赖 stub 策略）。

### 兼容性影响

- 首个发布，无向后兼容义务。IPC 协议 v1 与 DesktopObservation schema 1.0 自本发布
  起为冻结契约，后续变更按 DEC-007 / DEC-005 的变更记录约束执行。

### 已知限制

- `semantic_snapshot` 对真实应用窗口的正路径全链路（标题→AT-SPI 应用映射→DFS→`@eN`）
  已由线协议精确 fixture 覆盖（Xvfb + 私有 D-Bus 拓扑），但未在真实桌面会话执行过
  （复核时会话焦点在 Wayland 原生表面、`:0` 无 X 客户端；补跑条件见 M2 里程碑
  验证记录）。EWMH activate、XTest 注入、剪贴板、屏幕采集等侵入性动作未对真实
  用户会话执行，需专用显示环境取证。
- Wayland 原生（非 XWayland）截图与输入不做一等支持：能力缺失 fail closed 并如实
  上报 capabilities；Portal 路径按需逐项评估。
- Mirador 视觉集成与 Visual Reference（M3）、Windows Backend（M4）、产品化 GUI
  （M5）尚未开始；`VisualHint` 契约字段保留、解析器缺位 fail closed。
- 绑定 `foreground` 组件在 optional structure 降级时 `package_name` 为空，Mira 侧
  跨仓库消费语义未验证。
- 本发布不声明任何未通过目标平台或基准验证的实时性、性能或跨平台保证
  （工程规范第 10.5 节）。
