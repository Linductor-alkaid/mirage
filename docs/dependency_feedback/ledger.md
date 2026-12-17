# 依赖问题反馈台账

> 状态：Active
> 负责人：Mirage维护者
> 更新日期：2026-11-19
> 维护规则：[工程规范9.4](../project/project-standards.md)
> 本轮工作项：[Mira 上游同步 2026-11-11](../plans/mira-upstream-sync-20261111.md)（SYNC-01～05）；既有[依赖复用整改](../plans/dependency-reuse-remediation.md)（REUSE-16/17/18
> 台账一致性收口）；既有条目分别溯源至 M6、M7-06、M8/M9 各工作项

## 分依赖台账

2026-11-19：复核当前 Mira pin 与远端 master 同为 `39db9bc`。开放项修复按阶段进入
[Mira PR #132](https://github.com/Linductor-alkaid/mira/pull/132)。MinGW 原缺陷
已在现用 Kairo pin 的目标构建复验通过；M31 跨存储治理与 Mirage 产品接线仍开放。
逐项状态、实际验证和接线见 [Mira 开放项复核](mira.md#2026-11-19-mira-开放项复核)。

同日 M15-25 的会话动态召回复用 Mira 分段、词法排序和请求准入。相邻汉字的词项
投影已在 2026-12-16 随 M15-29k7 删除。原生检索和重启联验见 [MIRA-20261119-002](mira.md#mira-20261119-002)。

M15-26 将 pin 同步到 #132 的 master 合并提交 `a70f10a`。原生历史前置、上游恢复
异常结算和多次尝试已接入；Linux 复用 Mira PNG。独占目录和日志准入已做视觉持久
夹具验收。跨存储引用治理、常驻记忆和通用轨迹留在各自条目。
见 [M15-26 验收](../plans/m15-supervised-rpa-experience.md)。

2026-11-14～16（M15-17）：维护者授权补齐 Mira 并升级至 2c42627；DEC-111 的 SQLite
元数据文件总量/预留/快照已由产品 owner 消费，默认 Workflow 学习开启。原
MIRA-20261112-001 的视觉工件/EventStore/跨层恢复部分仍 Open，MIRA-20261112-002/003
也未关闭；详见[验收](../compatibility/workflow-learning-20261114.md)和
[升级审计](../supply-chain/mira-workflow-learning-20261114.md)。

2026-11-12（M15-15）：本地登记
[MIRA-20261112-002](mira.md#mira-20261112-002)（恢复异常可能穿透 future/关停）与
[MIRA-20261112-003](mira.md#mira-20261112-003)（异步查询旧缓存与新尝试混淆）。Host
预览限定每 Run 一次，provider 入口用单一 Adapter 收敛异常，不自建恢复引擎；多轮和
产品模型共享/自动触发保持关闭。未修改依赖或向上游发送消息。

2026-11-12（M15-14）：新增本地
[MIRA-20261112-001](mira.md#mira-20261112-001)（Open），补充既有 M31 的持久总量/
部分写入恢复边界。公开工件接口的单字节微配额提交/擦除仍造成目录元数据增长；
Supervisor 只约束在途操作，SQLite 也没有全库预留。继续复用 Mira 的有限操作与存储
接口，产品长期视觉 owner 等待公开容量/恢复契约；不修改依赖、不自建配额引擎，未发送。

2026-11-11（M15）：新增本地登记
[MIRA-20261111-001](mira.md#mira-20261111-001)（Open）：pinned `be44e36`
具备 Workflow Run 捕获/编译，但普通 Agent 事件流到成功轨迹的提取仍是上游
DEC-038 未实现方向。M15-02 先复用已交付接口提供 Host 只读候选；不能宣称普通
历史任务已可自动学习。不修改依赖、不自建通用 Trace；未向上游发送新消息。

2026-11-11：同步 Mira master `be44e36`（PR#112～127，嵌套 kairo v0.7.0→v0.7.4）。
[MIRA-20261016-003](mira.md#mira-20261016-003) 保持 Open：v0.7.4 交付 keyed
admission、TaskResult/submit_task_result、CpuGpuTask 与空 cpu_affinity 自由调度
（Mirage 零代码迁移），QoS 标注与 AdaptiveScheduler 仍延期。
[MIRA-20261027-001](mira.md#mira-20261027-001) 转 Accepted（部分交付）：上游 M28
（PR#112/113，源自本条目扩展的 mira#111）交付主体级输入接纳与最小路由闭环
（interaction_coordinator），M29/M30/M31 仅范围边界；Mirage 未接线，接线评估见
[2026-11-11 升级审计](../supply-chain/mira-upstream-sync-20261111.md)。
本轮接线 PR#118 的 `ModelProfile::allow_private_endpoint` host 同意缝，用户配置的
本地/内网模型 endpoint 可达；并对齐新网关默认路径的 Layer 0 完整请求准入
（DEC-101）：Mirage 预算装配按测量前缀/工具集预留准入份额（校准计数器 +
profile 窗口一致性钳制 + transformer 工具余量），推导与 fixture 影响见
[2026-11-11 升级审计](../supply-chain/mira-upstream-sync-20261111.md)。
无新增台账条目。

2026-10-28：按 DEC-121/M9-25，以现有公开 CV API 在 Mirage Adapter 交付显式
sample_only 和独立比较基线，无 digest 翻转、无识别/语义推进；本机回归和
sanitizer 通过，见[阶段验证](../compatibility/layered-perception-phase1-20261027.md)。
[MIRADOR-20261027-001](mirador.md#mirador-20261027-001) 保持 Open，覆盖复用、
未知/年龄投影和产品自动分频由 M9-26 继续核对，未修改 pinned 依赖。
同日 M9-26 按 [DEC-122](../decisions/DEC-122-deferred-recognition-unknown-evidence.md)
接入默认关闭的媒体延后识别，历史对象 pending、不续期、不虚构新帧覆盖。
[验证](../compatibility/layered-perception-phase2-20261028.md) 记录调用数和原年龄；
精确跨帧 reuse/单字符/遮挡证明继续 Open，未向上游发送或升级依赖。

2026-10-28：DEC-123 / M9-27 在既有后台worker私有消费公共ObjectTracker，
外观/近邻重捕获与几何候选均有界；跟踪只提供advisory，不签发新内容/覆盖。
精确reuse仍由同一条目跟踪，本批无需新增依赖或更改pin；证据见
[第三阶段验证](../compatibility/layered-perception-phase3-20261028.md)。

2026-10-27：DEC-118 独立验证实证媒体周期 OCR 跳过与 mirador 周期账本证据声明
契约冲突（digest 翻转产生盲周期），新增
[MIRADOR-20261027-001](mirador.md#mirador-20261027-001)（Open）：连续周期保留
变化比较基线的同时跳过识别阶段的能力诉求；集成侧预测式 OCR hold 相应撤回，
事件侧显著性门控不受影响，见 [DEC-118](../decisions/DEC-118-significance-gated-perception-and-scoped-snapshots.md)。

2026-10-27：维护者澄清独立 Agent 需求为完整交互闭环，
[MIRA-20261027-001](mira.md#mira-20261027-001) 与上游
[mira#111](https://github.com/Linductor-alkaid/mira/issues/111)（Proposed）据此扩展：
用户始终通过一个入口输入，由 Mira 内部安排会话/任务、上下文与记忆，并统一返回
结果和进度。回忆反馈/激活排序保留为子能力。Mira 承担通用协调，Mirage 提供产品 UI、
IPC、认证/权限配置和平台能力；既有组件优先复用。来源、范围与验收见
[反馈计划](../plans/agent-memory-upstream-feedback-20261027.md)。
部署补充由 [DEC-119](../decisions/DEC-119-bounded-memory-and-session-retention.md) 记录：
记忆/管理中会话/归档均有界，选择性遗忘包括物理清理；完全结束且无依赖的会话退出
管理名额并最终清理，预算接纳与跨存储回收机制须先设计验证。已补入同一 #111。
该提案不改变 MIRA-20261016-001 的部分交付状态，也不宣称新产品交互已启用。

2026-10-25：同步 Mira master `68a8bf1`，消费上游 PR#108/109/110。
[MIRA-20261022-001](mira.md#mira-20261022-001) 转 Resolved（Linux 消费范围）：
结果字段/终态事件可观测，harness 删除 summary 文本锚点，按 MaxOutputTokens
精确分类。其它 incomplete 不再作为答案；过滤/拒绝直接终止。
记忆前瞻 [MIRA-20261016-001](mira.md#mira-20261016-001) 转 Accepted（部分交付）：
已有 embedding 生产者/可重建索引契约，产品供给与质量仍开放。
[升级审计](../supply-chain/mira-upstream-sync-20261025.md)记录适用测试与限制。
旧记录保留历史状态，当前状态以本段与详情为准。

2026-10-22：截断观测收口新增 [MIRA-20261022-001](mira.md#mira-20261022-001)
（Open，已提报上游
[mira#100](https://github.com/Linductor-alkaid/mira/issues/100)）：pinned
`ConversationLoopResult` 与 `ConversationSettled` 事件不携带输出
截断结构化原因，harness 耗尽 settle 只能文本匹配 `safe_summary`，事件订阅方完全
无法感知截断。Mirage 同步在自有边界交付 [DEC-112](../decisions/DEC-112-output-limit-failure-category.md)
消费面：`DialogCompletion` 结构化标记、IPC 对话轮 `error_kind` 封闭词表
（"output_limit"）与 dialog 截断正文保留；文本锚点为临时方案，上游字段落地后移除。

2026-10-22：[MIRADOR-20261019-001](mirador.md#mirador-20261019-001) 保持 Accepted
（部分消费）：Mirador `2a9f483` 已交付 M9-01～05，Mirage 新消费 token/覆盖采纳与
确认状态/事件，产品前置 ROI、供给与资源验收仍开放。pin 和验证见
[消费审计](../supply-chain/mirador-continuous-perception-20261022.md)。

2026-10-19：M9 连续感知与注意策略诉求登记为
[MIRADOR-20261019-001](mirador.md#mirador-20261019-001)（Proposed），关联已有
[Mirador #41 补充](https://github.com/Linductor-alkaid/mirador/issues/41#issuecomment-6258623068)。
复用已交付 ROI/cache/change/tracker，通用连续协调契约待评审；与 #41 的直接 OCR
性能反馈 MIRADOR-20261018-001 分开跟踪，不新增上游留言或改变 pin。

2026-10-16 台账一致性整改（[REUSE-16/17/18](../plans/dependency-reuse-remediation.md)）：
修正索引与详情的过期状态（Mirador 三条、MIRA-20261005-001、20261014-005 孤儿表、
20261004-001/002 与 20261006-001/002、20261008-001 的上游合并回执）；为
MIRA-20261013-001 补齐状态/负责人字段；补登记 DEC-085 系列上游交付
[MIRA-20261016-002](mira.md#mira-20261016-002)（追记，Resolved）、kairo 0.7.0 延期
能力 [MIRA-20261016-003](mira.md#mira-20261016-003)（Open）、RGBA→PNG 编码缝
[MIRA-20261016-004](mira.md#mira-20261016-004)（Open）；为 M10 预备清单预留的
语义相似度确认登记 [MIRA-20261016-001](mira.md#mira-20261016-001)（Proposed 占位）。

长程任务调查新增 [MIRA-20261015-002](mira.md#mira-20261015-002)：pinned
ConversationLoop 的 model/tool 累计上限没有公开的“不设总次数限制”模式；增大数值
仍会终止正常长任务，`max_turns=0` 也不表示持续运行。状态 Open；上游已按维护者
授权提交并合并 [PR #99](https://github.com/Linductor-alkaid/mira/pull/99)，24/24
检查成功；pin 已升级至 a29374a 且 Linux 消费验收完成，公开能力缺口为 Resolved，见
[审计](../supply-chain/mira-continuous-loop-20261015.md)。
初次调查只登记本地
API/源码与真实 16 步失败证据，未提交上游、未改依赖。方案见
[持续任务与本地视觉闭环](../analysis/session-budget-and-native-pet-regression-20261015.md)。

M8-11 新增 [MIRA-20261014-004](mira.md#mira-20261014-004)：公开正文预览不提供
实时思考分类入口；已由 [Mira PR#94](https://github.com/Linductor-alkaid/mira/pull/94) 的独立公开 thinking sink 解决，授权消费合并提交22d9577并复验fixture，状态Resolved。PR已合并；供应商在线与平台验证单独记录。

DEC-088 Phase 1 新增 [MIRA-20261014-005](mira.md#mira-20261014-005)：ConversationLoop
供给缝无跨轮输入复用身份标注入口，已由
[PR#95](https://github.com/Linductor-alkaid/mira/pull/95) 解决（授权合并 9e7b729）；
Mirage 随 pin 消费跨轮计数并复验 fixture，状态 Resolved；真实会话对照实验待真实
provider 环境补跑。相同截图逐轮重现属 DEC-053 契约内行为，但循环与模型无从得知
复用身份，重复识图浪费思考 token。

DEC-088 能力 2/3 新增 [MIRA-20261014-006](mira.md#mira-20261014-006)：ConversationLoop
工具历史回放无宿主可插入的压缩缝，已由
[PR#96](https://github.com/Linductor-alkaid/mira/pull/96) 解决（授权合并 93e2eae）；
Mirage 随 pin 消费 DesktopContextBuilder 并复验 fixture，状态 Resolved；真实会话
token 验收待真实 provider 环境补跑。

DEC-088 能力 2/3 新增 [MIRA-20261014-007](mira.md#mira-20261014-007)：
ConservativeTokenCounter 不计工具载荷字节（ToolCallPart.arguments /
ToolResultPart.result），工具密集请求水位系统性低估、压缩触发偏晚；已由
[PR#97](https://github.com/Linductor-alkaid/mira/pull/97) 解决（授权合并
7391df7），Mirage 随 pin 消费并复验（载荷驱动压缩触发回归 + 旧算术反证），
状态 Resolved。

DEC-088 能力 4 新增 [MIRA-20261015-001](mira.md#mira-20261015-001)：部分文本
续写锚点按字节切取，多字节脚本下产生非法 UTF-8 feedback；真实会话验收发现，
已由 [PR#98](https://github.com/Linductor-alkaid/mira/pull/98) 解决（授权合并
560da5ec），Mirage 随 pin 消费，状态 Resolved。真实会话验收证据见
[dec088-live-acceptance-20261015](../compatibility/dec088-live-acceptance-20261015.md)
（能力 1 live PASS；能力 2/3 修复后 live 触发收缩、重放段约 −81%；能力 4 live
触发受 provider 小 max_tokens 流式不稳定阻塞）。

| 依赖 | 详细台账 | 已确认问题 | 说明 |
| --- | --- | --- | --- |
| Mira | [Mira台账](mira.md) | 既有状态见详细台账；Open 7 项：MIRA-20260922-001（MinGW 构建）、MIRA-20261008-002（-Wuseless-cast）、MIRA-20261012-002（ProviderCircuit cooldown）、MIRA-20261013-001（`Result::value()` 防线）、MIRA-20261016-003（kairo 0.7.0 延期能力跟踪）、MIRA-20261016-004（PNG 编码缝）、MIRA-20261111-001（Agent 成功轨迹提取）；20261016-001 为 Accepted（部分交付）、20261022-001 为 Resolved；MIRA-20261016-002 为追记 Resolved | Runtime/模型/工具/workflow及随Mira交付的Executor；PR#86 已消费，三方言 fixture 与 MiniMax 截图工具在线 2/2 |
| Mirador | [Mirador台账](mirador.md) | 既有 M7-06 三项 Resolved；20261016-001 Proposed、20261016-002 In Progress；20261018-001 Open、20261019-001 Proposed | PR#35 三项本地消费已收口；#41 的密集 OCR 性能及连续感知/注意契约分别跟踪，其他状态及平台/权重限制见详细台账 |

executor经pinned Mira传递引入，编号使用`MIRA-YYYYMMDD-NNN`，不直接向Executor提交。
Mirador使用`MIRADOR-YYYYMMDD-NNN`。EUI是用户授权的UI依赖，其既有问题仍在
[独立EUI台账](eui-ledger.md)，不混入本索引。台账不改变依赖锁定或引入额外并发设施。

条目必须包含版本/API核对、现象与复现、应用职责排除、影响、最小期望能力、延期影响、
验收与临时措施移除条件；每项维护负责人、Open/Proposed/Accepted/Resolved/Rejected及
上游链接/复核时间。缺陷状态与提交状态分开；上游修复后须授权升级并复验后再标记Resolved。

## 历史编号入口

以下标题保留原锚点，已有代码/文档引用仍有效；详细证据和跟进在分依赖台账维护。

## MIRA-20261012-001：网络阶段超时不可重试，单次网络停滞判死整轮

详见 [Mira 台账](mira.md#mira-20261012-001)。Resolved；真实 DeepSeek 会话
（2026-10-12 09:56）单次 TLS/write 阶段停滞 ≥10s 使第 6 次模型调用以
"exchange stage deadline exceeded" 判死整轮，与同会话 10 秒前 4 次成功带图请求对照，
排除负载与工具因素。上游 [PR#88](https://github.com/Linductor-alkaid/mira/pull/88)
经维护者授权合并（57c3062）：阶段 deadline 携带 retryable 提示、total 预算约束保持
不可重试、循环恢复白名单 admitting 该码；pin 已消费并复验：mira 105/105（Debug+ASAN），
Mirage 71/71 全量 + 集成 356 checks（含 retryable 重试成功/不可重试立即失败/post-write
恢复预算恰好用尽三个行为用例），ASAN/UBSAN 干净。Mirage 侧配套放宽 profile
tls/write deadline 至 20s/30s 并按 RULE-08 信封阈值启用恢复预算（capacity ≥ 10）。

## MIRA-20261009-002：Messages SSE 解析器对 max_tokens 截断流 fail-closed

详见 [Mira 台账](mira.md#mira-20261009-002)。Resolved；真实 MiniMax 在线抓流与离线
逐字节复现（孤立 `content_block_stop`、`tool_use` 参数 JSON 截断，均报
"invalid Messages SSE lifecycle or budget"），入库复验工件
[minimax-cutoff-sse.cpp](repro/minimax-cutoff-sse.cpp)。用户感知为 minimax 会话
思考档位切换后整轮 SSE 报错（实为档位切换改变每轮输出预算，截断概率随之变化）。
上游 [PR#87](https://github.com/Linductor-alkaid/mira/pull/87) 经维护者授权合并
（c75378b），pin 已消费并复验：真实抓流 4/4 解码为 Incomplete 终态。无 Mirage 侧
临时缓解。

## MIRA-20261009-001：ConversationLoop 工具产生图片的逐轮结构化输入入口

详见 [Mira 台账](mira.md#mira-20261009-001)。Resolved（Linux 合成图范围）；[PR#86](https://github.com/Linductor-alkaid/mira/pull/86)
已交付公开入口，已授权升级至 698fc77，公开 API 探针与上游供给 fixture 本机通过。
M7-04/05 图片链路、三方言 fixture 与 MiniMax 在线两例已通过，见
[图片验收](../compatibility/desktop-image-supply-20261009.md)。本轮未操作 #85，沿用最后回读 Open。
[升级审计](../supply-chain/mira-image-supply-20261009.md)记录回归范围。

## MIRA-20260922-001：executor 的 MinGW-w64 交叉构建失败

详见 [该条目](mira.md#mira-20260922-001)。

## MIRA-20260927-001：同内容草稿记录遮蔽可运行版本

详见 [该条目](mira.md#mira-20260927-001)。

## MIRA-20261004-001：通用对话 harness 缺少无观察循环入口

详见 [该条目](mira.md#mira-20261004-001)。

## MIRA-20261004-002：OpenSSL TLS Adapter 未发送 SNI

详见 [该条目](mira.md#mira-20261004-002)。

## MIRA-20261005-001：真实流式预览与Chat Completions SSE

详见[该条目](mira.md#mira-20261005-001)。

## MIRA-20261006-001：Messages协议

公开API核对、影响和验收见[Mira台账](mira.md#mira-20261006-001anthropic-messages方言缺口)。Resolved（Linux本地范围），[上游PR#80](https://github.com/Linductor-alkaid/mira/pull/80)已合并（2026-10-08 master d5c7d06 复核含 PR#79/80/81）；无临时调度设施。

## MIRA-20261006-002：Messages 思考控制与签名回填

详见 [Mira 台账](mira.md#mira-20261006-002)。Linux 本地修复与授权 pin 复验完成；[上游 PR#81](https://github.com/Linductor-alkaid/mira/pull/81) 已合并（2026-10-08 master 复核）。

## MIRA-20261008-001：Responses / Chat Completions 方言丢弃思考输出

详见 [Mira 台账](mira.md#mira-20261008-001)。两服务在线对照确认：Messages 方言思考内容端到端可见，Chat Completions 的 `reasoning_content` 只留摘要或被丢弃。Resolved（PR#84 已合并并授权消费，2026-10-08 真机复验收口，详见 Mira 台账）。

## MIRADOR-20261009-001：常量缩放失真影响真实 OCR

详见[Mirador 台账](mirador.md#mirador-20261009-001)与
[公开复现](repro/README.md#mirador-常量缩放复现m7-06)。Resolved：上游 PR#35 经
维护者授权合并（master `ae8cf87`）；Mirage 当前的 `v0.3.0-desktop-yolo` 分支 pin
（`cb45a10`）包含该修复，YOLO 增量见下条。

## MIRADOR-20261016-001 / 002：桌面感知质量与 YOLO 预处理

见 [Mirador 台账](mirador.md)。001 已有 issue #36/PR #37；002 对应 issue #38，
本轮维护者授权直接修复并通过分支 pin 接入 Mirage，M7-23 / DEC-097。
上游 PR 评审、合并状态独立记录，不以本地分支 pin 冒充 master 已发布。

## MIRADOR-20261018-001：PP-OCR rec 逐框串行，密集帧超交互预算

新增 [MIRADOR-20261018-001](mirador.md#mirador-20261018-001)（Open）：pinned
`PpOcrBackend` rec 阶段逐框串行、无批处理/截断/部分结果，密集桌面帧（512 候选）
无法进入 DEC-076 冻结的 5 秒 OCR 预算；生产会话连续 `native_ocr_expired` 与本地
基准（359 框 ≈12.9s，rec 占 98%，多线程 rec 在默认调度下反而劣化 1.6–1.8×）为证。
Mirage 侧临时边界为 det 四线程、rec 单线程；上游能力交付前，密集整屏 OCR 依赖
DEC-107 的"分析未完成"反馈与 ROI 小图绕行。2026-10-19 已提报上游
[mirador#41](https://github.com/Linductor-alkaid/mirador/issues/41)，进展随 issue 跟踪。

2026-10-21 转为 **Resolved**：上游 M8-01…06 交付预算 OCR（rec batching 为
有证据的 no-go，top-K/partial 契约落地）；pin 升级至 `5565436` 并消费复验，
69 框密集场景在 5 秒预算内稳定返回可消费 partial（AC8-10 两轮受控验收，
跨进程 digest 逐位一致），移除条件满足，见
[M8-07 兼容性报告](../compatibility/mirador-budgeted-ocr-20261021.md)。
连续感知/关系事件后续诉求仍归 MIRADOR-20261019-001（M9），独立推进。
