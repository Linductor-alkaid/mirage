# M15：任务经验、视觉记忆与 Agent 监督的 RPA

> 状态：In Progress
> 负责人：Mirage 维护者
> 所属计划：[Mirage 实施总计划](mirage-implementation-plan.md)
> 前置：M5 Workflow 服务面、M7 本地知识 atom；Mira 已交付编译/学习/恢复公开能力
> 建议发布点：经验候选/显式恢复 CLI 预览；native 入口与发布标签另验
> 更新日期：2026-12-16

## M15-29 宿主工具接入

按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 联验 Mira M40。

- [x] 文件和进程工具使用受信任的模块目录，验证权限、取消、身份和实际文件操作。
- [x] M15-29a 会话桌面原子和基础工具共同准入，验证观察身份、只读拒绝、动作及平台验证。
- [x] M15-29a 补验 X11 窗口列表与前台查询一致性，在私有桌面切换会话权限。
- [x] M15-29b 视觉、受控输入和动作验证共同准入，复验权限、调用及回执。
- [x] M15-29c 受管会话按任务构造桌面目录，联验重投与跨轮观察隔离。
- [x] M15-29d 组合已准入的文件工具和任务桌面目录，验证身份、授权和观察隔离。
- [x] M15-29e 在生产 ModelLayer 上联验已签名的 HTTP MCP 工具、会话授权与桌面工具共同投影。
- [x] M15-29f 服务启动读取部署文件，验证真实 IPC 会话调用、授权、配置拒绝及关停。
- [x] M15-29g 通过 Mira 离线摘要工具和临时签名验证从审批到真实服务的完整流程。
- [x] M15-29h 升级 Workflow 工具绑定，验证恢复、补丁及原生工具回归。
- [x] M15-29i 启动器向托盘和后台服务传递 MCP 部署路径，验证实际调用、已运行服务及无效参数。
- [x] M15-29j 桌面原子动作、观察和验证接入受管单轮执行，复核授权、协议恢复和观察生命周期。
- [x] M15-29k 迁移持久会话收发，复核产品会话身份、重启、重投、记忆和关闭。
  - [x] M15-29k1 在工具派发前保存已接纳输入，验证写入拒绝、意外退出、重启和不重放。
  - [x] M15-29k2 按产品会话和消息身份去重，验证回执丢失、冲突、重启和工具调用次数。
  - [x] M15-29k3 同步 Mira 自管会话身份，验证受管桌面工具直接使用运行时签发的任务上下文。
  - [x] M15-29k4 清除生产历史对运行时会话的选择，统一三档聊天与显式任务的接纳，复核关闭、重启和授权隔离。
  - [x] M15-29k5 无需预先打开历史即可投递、查询和取消，验证默认历史重启连续性。
  - [x] M15-29k6 由 Mira 在初始化时绑定桌面环境，生产提交只传目标，复验工作流、取消和停机。
  - [x] M15-29k7 将历史检索和本轮注入交给 Mira，移除宿主中文索引补丁，联验超过 40 轮后的中文追问和会话隔离。
  - [x] M15-29k8 默认输入下验证 stdio 工具在途关停、异常退出、回执恢复和跨重启防重放。
  - [x] M15-29k9 验证受管入口拒绝同一消息 ID 更改正文，复核文件访问、桌面观察和真实 IPC。
  - [x] M15-29k10 将接纳顺序交给 Mira，复核未写入拒绝、重投、预览、审批、关停及恢复。
  - [x] M15-29k11 新轮次使用 Mira 根任务 ID，联验经验、取消、跨重启重投和旧回执。
  - [x] M15-29k12 统一排队轮次在主动取消、关闭历史和服务退出时的根任务取消与回执结算。
  - [x] M15-29k13 移除服务端独立的消息匹配和冲突判断，使用 Mira 的收件查询，联验工具重投、历史隔离与重启。
  - [x] M15-29k14 联验工具轮次终态保存与发布顺序，验证写入失败、同步结果未知、原回执和重投不重做。
  - [x] M15-29k15 在 Mira 受管入口联验 Mirage 文件读取、承诺结算、撤权、重开后重投与记忆召回。
  - [x] M15-29k16 区分执行中与保存终态中的工具轮次，联验迟到取消、历史查询和回执。
  - [x] M15-29k17 受管工具轮次在撤权后实际到期，验证原路由跟进与工具隔离。
  - [x] M15-29k18 联验工具撤权并重启后，从已授权长问答中段召回证据，检查跨历史隔离。
  - [x] M15-29k19 核对受管工具跟进的履约证据，重开后查询原承诺并验证不会再次投递。
  - [x] M15-29k20 工具问答沿用产品记录时间与结算来源，验证诊断裁剪、撤权、重启和旧历史。
  - [x] M15-29k21 召回中断的工具请求时保留外部结果未确认的提示，验证 HTTP 和 stdio 重启与防重投。
  - [x] M15-29k22 生产追问按已授权的历史来源读取持久工具经验，核对撤权、重启、来源冲突及隔离。
  - [x] M15-29k23 共享执行会话下，验证命令输出仅可在原产品历史续读，配额按历史核算。
  - [x] M15-29k24 将本地档案主体绑定至 Runtime，验证工具经验按主体隔离、重启恢复和损坏拒绝。
  - [x] M15-29k25 跟进 Mira 受管记忆与工具历史合并，联验桌面工具和产品历史回归。
  - [x] M15-29k26 将当前档案已确认偏好接入生产工具对话，验证重启、撤权、切档案和使用回执。
  - [x] M15-29k27 联验受管对话中外部读取与发言者画像的证据隔离、撤权后召回及重投。
  - [x] M15-29k28 生产工具对话保存发言来源，验证重启核对、来源冲突、诊断裁剪与历史删除。
  - [x] M15-29k29 跟随 Mira 目录准入统一保留名，验证生产部署、模型别名和 Workflow。
  - [x] M15-29k30 在发现分页前核对对话目录的模型别名，验证跨页冲突、授权隔离与真实 MCP 部署。
  - [x] M15-29k31 隔离 Workflow 学习接口与生产对话偏好、工具经验，验证越权读写和删除均被拒绝。
  - [x] M15-29k32 联验当前档案 User 范围的显式清除，核对在途轮次、重启重投、跨档案与后续写入。
  - [x] M15-29k33 联验对话轮次中途变更外部工具授权，验证撤权、跨页别名和新轮次重新授权。
  - [x] M15-29k34 接入 Mira 当前发言者社交工具与证据，验证跨轮召回、擦除和档案隔离。
  - [x] M15-29k35 核对受管轮次装配后的工具清单、模型提示、输出和历史预算，验证撤权与发现。
  - [x] M15-29k36 嵌入轮次接入承诺选择与交付确认，验证保存失败、撤权、重投、重启及独立到期任务。
- [x] M15-29l 在服务与启动器接入获准的本地 MCP stdio 进程，隔离验证清单、会话授权、实际调用和停止。
- [x] M15-29m HTTP 工具使用 Mira 的独立通知与回复续传，验证旧目录撤销、同轮桌面工具与关停。
- [x] M15-29n 将 Workflow 桌面原子接入 Mira 工具目录，验证稳定身份、授权、知识回执、工作流发布和恢复。
- [x] M15-29o 将独立授权的部署只读工具投影到工作流，验证默认隔离、真实调用、撤销与关闭。

2026-12-15，Linux Debug，Mira `77e9e7a`。`basic_agent_toolset_test`、`desktop_image_supply_test` 和状态隔离夹具共 4/4 通过。
`mirage.basic` 的四个成员按平台能力构造，模型只能看到会话获准的成员。相同能力下只读与完整访问的 `read` 身份和摘要相同。
完整访问的 `write` 提案交给只读视图时，在进入平台授权前被拒，临时目录未产生文件。复测实际读写、编辑、进程、保留输出、取消及桌面验证。

2026-12-15，`managed_desktop_tools_test` 使用相同目录供应函数和 `MiraEnvironmentBinding`，通过受管入口与脚本模型读取临时工作区文件。结果标记回到模型并留下会话观察，重投合计一次平台读取、两次模型请求和一次回复。
Linux Debug 不含 native frontend。首轮 138/139，私有总线激活了系统 Portal，破坏 `absent` 场景。将 `XDG_DATA_DIRS` 指向仅含测试 Openbox 资源的目录，在私有 HOME、Xvfb、Openbox 和 D-Bus 下重跑 `ctest --test-dir build/debug -j4 --output-on-failure`，含新增联验 140/140 通过。生产 ModelLayer 仍使用逐轮执行视图。Mirage 维护者在后续受管入口迁移时补验生产关闭、跨轮授权和桌面操作，Windows 和 native frontend 留给对应构建环境。

2026-12-15，Mira `9ecc7c8`。关闭自动抓取后 CMake 核对 Mira 与嵌套依赖锁成功。沿用上述隔离环境，Linux Debug 全量 140/140 通过。该依赖版本允许宿主提供已建立的 MCP 连接，本次 Mirage 只使用原生模块，未配置外部服务器。

2026-12-15，执行 `python3 -B tests/manual/unified_conversation_acceptance.py build/debug/apps/mirage-service` 通过。
真实 Linux 服务使用临时 HOME、独立工作区和回环模型，同一会话从默认权限切到只读和仅对话，依次暴露三项文件工具、仅 `read` 和零项基础工具。
默认轮模型提出写入，平台拒绝后未生成文件且模型收到拒绝回执。只读轮读取的文件标记只在工具返回后进入请求。未启用 `exec`。
三种权限下的长文分段、历史恢复与会话隔离一并通过。脚本需等服务链接完成后执行。

2026-12-15，Mira `136d5b3`，关闭自动抓取并开启依赖校验，CMake 配置通过。Linux Debug `managed_desktop_tools_test` 的 18 项检查通过。
模型工具上限分别为 64、10、4 时，受管入口均读取临时文件并记录会话观察，每档重投后平台读取仍为一次。初验时 7 个内建工具超出 4 槽预算，Mira 将内建工具也纳入按需发现后通过。
在私有 HOME、XDG 目录、Xvfb、Openbox 和 D-Bus 下全量 140/140 通过。重跑上述真实服务脚本，回环模型在三种权限下均完整收到 19 页长文，重启恢复、只读访问和写入拒绝通过。
本次小预算验证使用受管入口集成测试。生产 ModelLayer 迁移及桌面动作、观察和验证仍由 Mirage 维护者在 M15-29 接线后补验，Windows 与 native frontend 待对应构建环境验证。

2026-12-15，M15-29a。Linux Debug 在上述私有桌面下运行 `harness_desktop_tools_test`、`desktop_action_policy_test`、`action_contract_test`、`post_action_verification_test`、`input_method_state_fixture_test`、`basic_agent_toolset_test`、`managed_desktop_tools_test` 和两个隔离夹具，9/9 通过。
首轮旧断言要求每轮首个工具随机换 ID。改为按名检查 `desktop.window.front` 跨轮的身份和规格摘要，另验证同任务新一轮拒绝旧观察、只读视图拒绝完整权限的文本输入提案，两次均未进入平台授权和输入。复测动作验证、语义树、取消和失败处理。工作流编辑器的独立参数契约保持不变。

2026-12-15，`566fa93`，`managed_desktop_tools_test` 的 21 项检查通过。模型上限 10 和 4 时，受管入口在六次请求中发现工具、加载并读取真实临时文件、切换到模拟窗口前台查询、回传结果并回复。64 槽用例仅授权 `read`。私有桌面全量 140/140 和真实服务三档权限长文联验通过。
额外启动真实托盘，在 Openbox 下 `desktop_window_list` 返回标题为空的窗口装饰框，未找到已显示的 `xmessage` 客户端。按 DEC-161 补验。

2026-12-15，`060466b` 修正 X11 枚举。`x11_backend_test` 与隔离夹具 3/3 通过，覆盖两种客户端属性、空表、格式错误、超限、取消和裸 Xvfb。Linux Debug 私有桌面全量 140/140 通过。
`77e0110`，执行 `python3 -B tests/manual/unified_desktop_acceptance.py build/debug/apps/tray/mirage-tray` 三次通过。使用私有 HOME、D-Bus、Xvfb、Openbox、托盘 watcher、两个 `xmessage` 窗口和回环模型。
同一会话默认和只读都能查询客户端，观察作用域各异，仅对话无工具。恢复默认权限后按最新列表切换焦点，使用动作回执复核，与前台查询和 X11 焦点一致。初验脚本漏传 `action_id`，动作未验证，系统拒绝完成。补齐后通过。重跑真实服务长文、权限和恢复验收通过。私有总线不提供 AT-SPI，本次托盘仅验 X11。

2026-12-15，M15-29b `f7cf481`。视觉、受控输入、输入法、验证和原子动作进入同一目录。隔离桌面定向测试 5/5 通过，补充权限用例后 `desktop_image_supply_test` 与夹具 3/3 通过。
同一完整目录收窄为只读时，保留 OCR 和普通截图，隐藏会话点击和动作验证。显式传 `interaction` 的两种布尔值均在平台授权前被拒绝，未创建会话，普通截图成功且不可输入。
Linux Debug 私有桌面全量 140/140 通过。真实服务与回环模型三档权限长文均为 19 页，重启恢复和读写权限通过。真实托盘脚本三档权限、窗口激活、回执和 X11 焦点复核通过。
生产 `ModelLayer` 按轮向 `ConversationLoop` 提供执行视图。Mirage 维护者在 M15-29 后续迁移时补验生产受管生命周期，Windows、native frontend 和 AT-SPI 待对应环境补验。

2026-12-15，M15-29c `cea29f6`，依赖锁核验 Mira `5b39186` 通过。受管联验 `managed_desktop_tools_test` 36 项检查通过。
模型上限 10 和 4 时，各用两个任务共 11 次请求。第二个任务尝试使用上轮观察发起文本输入，收到 `stale_observation`，授权和输入调用均为零，重新观察后得到新作用域。重投没有重复装配、读取和回复。
首次脚本模型错误使用排序 JSON 摘要，模型桥拒绝多字段提案。按协议对实际序列化内容计算摘要后通过。Linux Debug 私有桌面 140/140，真实服务三档权限 19 页长文、恢复、真实托盘权限及 X11 激活复核通过。
本项使用模拟窗口和真实工作区，生产入口、Windows、原生前端和 AT-SPI 的待验边界同上。

2026-12-15，M15-29 依赖联验。Mira `b787f75` 增加 HTTP MCP 会话适配器并修复 HTTP 排队和关闭竞态。
关闭自动获取并开启依赖校验后，Linux Debug 私有 HOME、XDG、Xvfb、Openbox 和 D-Bus 全量 140/140 通过。
`unified_conversation_acceptance.py` 在三种权限下均完整读取 19 页，`unified_desktop_acceptance.py` 三档权限和窗口激活通过。
本次真实服务与托盘使用回环模型和原生目录。HTTP MCP 由 Mira 受管入口联验，Mirage 生产部署配置尚未接入。
Mirage 维护者在配置、凭据和签名验证接通后补验外部服务。Windows、native frontend 仍待目标环境验证。

2026-12-15，M15-29d `86b7eef`，核验 Mira `f3214f7` 依赖锁。`managed_desktop_tools_test` 43 项检查通过。
同一文件目录与两个独立桌面目录组合。64 槽第二轮撤销文件权限后未投影 `read`，10 和 4 槽下窗口工具的 ID 和规格摘要跨轮相同，旧观察仍被拒绝，重新观察获得新作用域。
Linux Debug 私有 HOME、XDG、Xvfb、Openbox 和 D-Bus 全量 140/140 通过。真实服务三档权限各 19 页、真实托盘权限及窗口激活通过。生产受管入口和外部 MCP 配置待 Mirage 维护者接线后补验，平台限制同上。

2026-12-15，M15-29e `0967f65`、`2eb13ad`，核验 Mira `1568f7c` 依赖锁。生产 `ModelLayer` 使用[部署目录](../examples/deployment-tools.md)、脚本模型和模拟桌面。`deployment_tools_test` 47 项检查通过。独立回环服务提供两页清单，固定公钥验证 Ed25519 签名。六轮输入共七次模型请求，服务只收到一次工具调用和一次会话删除。覆盖桌面与外部工具共同投影、实参和结果授权、跨会话隔离、撤权、断连、名称冒用及只读限制。
Linux Debug 私有 HOME、XDG、Xvfb、Openbox 和 D-Bus 全量 141/141 通过。格式和公共头边界检查通过。真实服务和托盘仍使用原生工具与回环模型，三档权限各 19 页、重启恢复、窗口激活及焦点复核通过。
本项验证 C++ 嵌入配置。CLI 和 `service.json` 尚未提供接入入口。Mirage 维护者在生产受管入口、第三方服务及凭据可用后补验相应接线，Windows 和 native frontend 待对应环境补验。

2026-12-15，M15-29f `f3e786a`，核验 Mira `affcd3c`。服务新增[部署文件](../examples/deployment-tools.md)，`deployment_tools_test` 和 `mcp_service_acceptance` 2/2 通过。私有目录内执行真实 IPC 会话恢复、会话名单、纯聊天隔离、只读调用与结果回流。无效文件拒绝启动。篡改签名与工具名错误均未调用工具，远端各收到一次 DELETE。
首轮测试按裸值检查工具响应，按实际 `status` 和 `result` 协议更正断言。阻塞关停时发现经验存储先于对话任务关闭。调整为先取消并等待对话写入，再关闭学习存储、MCP 和 Executor。连续 5 次验证阻塞请求收拢、一次 DELETE 和重启后查到 `cancelled` 经验。
Linux Debug 私有桌面全量 142/142，格式与公共头检查通过。原生目录三档权限长文各 19 页、恢复与托盘窗口激活通过。MCP 使用独立回环服务和回环模型。Mirage 维护者在提供目标服务和凭据后补验真实第三方服务，Windows、native frontend 和生产受管入口仍待前述条件。

2026-12-15，M15-29g `40b3f88`、`909f65f`，核验 Mira `4b25e9b`。按[离线审批示例](../examples/deployment-tools.md)生成两页工具清单的摘要，用临时 Ed25519 密钥签署原始 32 字节。`deployment_tools_test`、`mcp_service_acceptance` 和 `mcp_offline_approval` 3/3 通过，临时密钥流程额外连续通过 3 次。真实服务仅向指定会话提供获批工具，回环模型收到调用结果。改签名、改结果预算或改未授权工具的描述均导致准入失败，远端仅完成发现与会话删除。阻塞调用在关停后写入取消经验，重启后可查询。
Linux Debug 私有 HOME、XDG、Xvfb、Openbox 和 D-Bus 全量 143/143 通过。格式与 68 个公共头边界检查通过。原生工具服务与托盘回归覆盖三档权限各 19 页、重启恢复、X11 窗口激活和焦点复核。生产仍由 `ModelLayer` 装配 `ConversationLoop`，受管迁移由 Mirage 维护者在 M15-29 后续接线时验证。第三方服务与凭据、Windows、native frontend 待 Mirage 维护者在相应环境就绪后补验。

2026-12-15，M15-29h `fc9b3f4`，禁用依赖抓取并核验 Mira `187176b`。Mira 的 `mira_workflow_catalog_test` 等 5/5 通过，覆盖恢复时工具版本、权限、替代补丁与中断写入复核。Mirage Linux Debug 在私有 HOME、XDG、Xvfb、Openbox 与 D-Bus 下全量 143/143 通过。格式检查通过，68 个公共头零违规，保留 DEC-096 两处已登记依赖。真实服务与托盘使用回环模型，原生工具三档权限各 19 页、重启恢复、X11 窗口激活与焦点复核通过。M15-29 生产受管入口、第三方部署、Windows 和 native frontend 仍由 Mirage 维护者在前述条件就绪后补验。

2026-12-15，M15-29i `6b7381b`、`fa46e7b`。`mirage start`、`mirage start --no-shell --no-tray` 与 `mirage service start` 均可转交带空格的部署路径。空值、重复指定、文件不存在和已运行服务拒绝，普通产品入口仍可复用服务。`deployment_tools_test`、`mcp_service_acceptance`、`mcp_launcher_acceptance` 和 `mcp_offline_approval` 4/4 通过。

首次托盘验证发现私有 XDG 环境没有系统 GSettings 描述，辅助功能服务未启动。为隔离测试单独指定系统描述目录和内存后端，确认辅助功能总线成功启动。`python3 -B tests/manual/mcp_launcher_acceptance.py build/debug/apps/mirage --tray` 在私有 D-Bus 和 Xvfb 上连续 3 次通过。每次在同一只读轮收到 `remote_read` 的真实 HTTP 回执、原生视觉导航和带作用域的窗口观察，切换仅对话后不再投影工具。回环服务每次只记录一次调用和一次 DELETE。

Linux Debug 私有桌面全量 144/144，格式、公共头检查通过。真实服务与托盘原生工具复测三档权限各 19 页、重启恢复、X11 窗口激活与焦点复核通过。使用回环模型与测试 MCP 服务，关闭前端窗口。Windows、native frontend 和真实第三方服务由 Mirage 维护者在相应构建、图形及授权环境就绪后补验。生产受管会话迁移仍按 M15-29 跟进。

2026-12-16，M15-29j 锁定 Mira `1c48e1d`，离线配置核对 Mira、kairo、Mirador、mbedtls、googletest 和 EUI 锁定通过。[升级审计](../supply-chain/mira-unified-conversation-20261215.md)记录接口差异。

2026-12-16，M15-29j 生产 `ModelLayer` 通过 `ManagedConversation::execute_turn` 运行已接纳任务，目录交给 `project_tools` 合并。隔离 X11 下 `deployment_tools_test`、`managed_desktop_tools_test`、`harness_desktop_tools_test` 及两项环境夹具 5/5 通过。验证受管保留名、只读授权、观察隔离和回执。流式降级计入两个模型步骤，已派发五次工具后遇到协议错误时共六次模型请求，按键只执行一次。

2026-12-16，M15-29j `8c60c91` Linux Debug 私有桌面全量 144/144 通过，格式和公共头检查通过。三档权限长输入各 19 页逐字还原，重启后能查询原会话。托盘验证窗口激活、焦点和同轮 HTTP MCP、视觉与窗口观察。

2026-12-16，M15-29k1 在旧版 `8c60c91` 强制终止已发出 MCP 调用的服务，重启后 `session.chat.history` 拒绝查询原会话。修复后 `persistence_test`、`native_agent_integration_test`、`mcp_service_acceptance`、`mcp_offline_approval` 及隔离夹具 6/6 通过。临时文件占用时拒绝追加和替换，历史和序号保持不变。强制退出前远端收到一次调用，重启后只重新发现工具，原轮次显示失败且同一会话可继续。完整收发迁移和新 IPC 请求重投去重仍属 M15-29k。

2026-12-16，`029ddc5` Linux Debug 私有 X11 全量 144/144 通过，格式和公共头检查通过。再次验证三档权限各 19 页、重启历史、桌面窗口激活和托盘同轮混合工具。使用回环模型、独立 MCP 服务与隔离产品状态。Windows、native frontend 和第三方云端服务由 Mirage 维护者在目标系统、图形环境与授权就绪后补验。

2026-12-16，M15-29k2 服务侧在隔离 Linux Debug 下通过协议黄金向量、持久化、原生服务集成、签名 MCP 与离线审批及夹具 7/7。已结算、运行中和强制退出后恢复失败的轮次均返回原回执。相同正文的新消息正常推进，另一个会话可独立使用同一 ID。修改请求的四项内容均拒绝，替换和写入失败后查询不到失效回执。远端对中断轮次只收到一次工具调用。客户端超时补查待验。

2026-12-16，M15-29k2 客户端在隔离 Linux Debug 下通过前述 7 项及 `session_client_test`、`native_chat_model_test`，合计 9/9。原生 RuntimeBridge 在真实 IPC 主连接未回包时通过已有第二条连接发出一次仅含身份的查询，分别验证取回原轮次与无法确认两种结果。先到的终态不释放发送状态，迟到回执保留新草稿和已到答复。

2026-12-16，M15-29k2 队列拥塞复验。隔离 Linux Debug 局部 9/9 通过。`native_agent_integration_test` 不消费普通事件直到观察到队列溢出，随后重投 16 次同一已结算请求。再提交一批串行查询，确认回执均已入队。第 17 次重投在发出前被拒绝，已保留回执按序优先交付，普通查询恢复成功。

2026-12-16，M15-29k2 保留范围复验。`python3 -B tests/manual/unified_conversation_acceptance.py build/debug/apps/mirage-service` 使用回环模型、隔离目录和未修改的持久化文件。三档权限各 19 页，重启恢复通过。同一会话连续 201 轮相同正文、不同消息 ID，每轮调用模型一次。第 200 轮时能查到首条回执，第 201 轮时首条返回 `not_found`，第 2 和第 201 条在重启前后均可查。删除后原回执返回 `not_found`。

2026-12-16，M15-29k2 的服务 `2b82344`、前端 `85de392`、`0fc2e71` 和保留范围测试 `cbd0bcc` 共用 Mira `1c48e1d`。Linux Debug 隔离 X11 全量 144/144 通过，格式和公共头检查通过。首次全量运行撞上集成测试程序重新链接，该项未启动，重新构建后整套复跑通过。托盘三档权限和窗口激活通过，首次退出清理目录时遇到 Mesa 缓存写入，独立复跑正常退出。`mcp_launcher_acceptance.py --tray` 同轮 HTTP MCP 和桌面观察通过。

`native_frame_presentation_acceptance.py` 使用 Debug 托盘和 Release 原生窗口，在私有 X11 完成启动、程序调整窗口尺寸、恢复同一窗口及正常关闭，全程不推理。IPC 验收使用回环模型与测试 MCP。Windows、实际云模型及真实桌面发送和回执体验由 Mirage 维护者在目标环境、测试账户及授权就绪后补验。持久交付、记忆和关闭仍由 M15-29k 跟踪。

## M15-28 感知归属迁移

按 [DEC-160](../decisions/DEC-160-agent-perception.md) 分步消费 Mira M39。

- [x] 统一依赖锁和计算会话，保留平台采集和已有 worker。
- [x] 迁移视觉事件和历史帧保留。
- [x] 常驻租约使用 Mira 的任务注意力、事件投影、消费游标和唤醒策略。
- [x] 只读租约接入同步完整识别的环境观察，验证同源、暂停、恢复和撤权。
- [x] 分层异步识别核验整帧摘要，验证细微变化和原始采集时间。
- [x] 同一模拟常驻源联验对话租约、WorldState、AgentLoop 和工作流，含动作中撤权。
- [x] 分层识别采用 Mira 的调度决策，验证请求可触发下一帧完整识别。
- [x] 同权重回放静态、文字变化、自动确认和显式验证，检查短时资源开销。
- [ ] 核查时序选帧与区域策略归属，在同一模型任务中验证资源和 Token 成本。

## 目标

按维护者本轮要求重新推进早期双路径目标：从已执行任务沉淀可解释的经验，以视觉证据
帮助再次定位，稳定步骤由 Workflow 执行，Agent 负责监督、介入和恢复。先核对历史目标
与真实可用 API，再逐段交付，不把已有上游模块当成 Mirage 产品已接通。

M15 是 Mirage 新分配的具体里程碑；与 Mira 的同号 M15 评估 Harness 无关。
持续个体路线图的 M11～M14 保留原编号；其中 M15+ 原为未分配的长期范围，本项将
经验/RPA 部分独立验收，不要求注意力/身份/多任务提案全部完成后才开始。

## 范围与非目标

- 已完成执行的事实与验证来源 -> 经验候选 -> 审阅/参数化 -> 发布/实跑门禁。
- 任务相关视觉前后证据与有界持久化、再次定位，不复用过期坐标或执行引用。
- Episode/Lesson、已验证 Workflow/Skill 和 Agent 恢复的公开能力装配。
- 现有单入口中的候选审阅、执行状态、等待/接管/取消反馈。

首轮完成能力核对与 Host 只读 Run 草稿接口，后续 M15-10 接入 IPC/CLI 导出；
M15-11 提供同版成功多 Run 的参数归纳及审阅；M15-12 提供用户候选文件跨重启导入草稿。
最初增量不启用历史批量导入、录屏、自动发布、无人监督重放或 native 新页面。
本工作树最初基于 `1f9fba1`（现有 Mira 上游同步开发线），不合并该开发线。M15-17
按维护者明确授权补齐 Mira 并升级 pin，新增受控 Host 在线恢复验收；产品原生自动触发仍后续。

## 设计与决策依据

- [专项设计与证据表](../design/supervised-rpa-experience-and-visual-memory.md)
- [DEC-138](../decisions/DEC-138-workflow-experience-draft.md)：首个 Host 契约已冻结。
- [DEC-023](../decisions/DEC-023-workflow-contract-face.md)、[DEC-067](../decisions/DEC-067-local-semantic-workflow-grounding.md)、[DEC-069](../decisions/DEC-069-local-visual-workflow-grounding.md)、[DEC-119](../decisions/DEC-119-bounded-memory-and-session-retention.md)。
- Mira DEC-014/M11/M13/M14：见专项设计的本地来源链接；Mira DEC-038 自动轨迹仍未交付。
- pinned `kairo-integration` 的 by-api router / tasks-and-lifecycle card：有限任务的
  future 消费与外部 owner 关闭要求；首接口同步执行，无新并发路径。

## 工作项

- [x] `M15-01` 早期目标与能力/接线矩阵（Completed）：定位原始方向、已交付 API、
  Mirage 空缺与上游未实现边界；设计/总计划/反馈互链并通过链接核查。
- [x] `M15-02` 成功 Workflow Run -> 只读经验草稿（Completed）：Host 只透出 std
  结果，委托 Mira 捕获/编译，保留来源、有效参数和确定性 digest；拒绝不合格 Run；
  不入库、不新增动作；Debug/ASAN/UBSAN 与边界/格式检查，状态与证据同步。
- [ ] `M15-03` 普通 Agent 历史 -> 轨迹候选（In Progress，应用步骤增量见 M15-23）：推动
  [MIRA-20261111-001](../dependency_feedback/mira.md#mira-20261111-001)，冻结可重建的
  事件投影、原生任务关联、成功/缺失/截断判定和有界提取；同事实前缀同候选，未知
  工具或缺验证明确拒绝。就绪后接 Mira 公开提取接口，不私建通用 Trace。
- [ ] `M15-04` 视觉记忆契约与预算（In Progress，首增量 M15-13）：定义动作前后图/ROI/文字/应用页面/
  事件来源、工件与记忆关联、敏感内容、授权、总/主体/任务配额和物理遗忘；先在
  单一参考任务验证跨会话新观察/唯一目标重定位，再启用任何长期保存。
- [ ] `M15-05` 审阅、参数化和资产保存（In Progress，增量 M15-11/12）：复用 `induce_parameters`、Mira
  版本与 Skill 生命周期，区分常量/参数/秘密/临时目标；草稿不覆盖已验证资产。
  冻结跨重启资产/来源恢复、删除与兼容策略，DryRun 和实际验证分别呈现。
- [ ] `M15-06` 学习存储装配（In Progress，受控写入/Host 学习/默认长期元数据增量 M15-14/16/17）：共享既有 scope-bound Memory/ArtifactStore，
  在 Workflow surface 设置 learning context，验证终态 Episode、成功恢复 Lesson、
  失败检索和写失败可观测；不得另建 MemoryStore、JSON 经验库或图片数据库。
- [ ] `M15-07` Agent 监督与恢复（In Progress，Host/受控在线/显式产品增量 M15-15/17/19/20）：装配 Mira RecoveryOrchestrator，冻结
  检查点/失败触发、次数/期限/成本预算、权限及副作用不确定行为；patch 校验后续跑，
  失败明确等用户/停止，取消/接管与 shutdown 期间零新增自主动作。
- [ ] `M15-08` native 单入口接线（In Progress，图编辑/独立调用与运行/恢复增量 M15-20/21）：呈现候选来源与验证等级、审阅/发布、
  运行状态/等待原因、接管/取消；复用现有 IPC 并按需求加法扩展，不做第二套状态机。
- [ ] `M15-09` 参考任务与收益验收（Proposed）：跑前冻结应用/版本/输入及任务集，
  比较首次探索和复用的成功率、模型调用、耗时/成本、错误副作用与恢复率；包括窗口
  移动、布局/内容变化和错误页面。受控测试、真实 Linux 与 Windows 分别记录。
- [x] `M15-10` 经验候选 IPC/CLI 导出（Completed，Linux 本机增量）：按
  [DEC-139](../decisions/DEC-139-workflow-experience-export.md) 接通只读 Host 接口；
  用户能从当前服务的成功 Run 导出 IR，来源与候选状态明确，错误、超限和旧服务
  明确拒绝；验证未自动入库/执行与私有 CLI 导出/发布门禁闭环。
- [x] `M15-11` 多次成功 Run 的参数归纳（Completed，Linux 本机增量）：按
  [DEC-140](../decisions/DEC-140-workflow-experience-parameter-induction.md) 复用 Mira
  归纳/参数化编译，导出有来源和观测值的候选；CLI 显式多样本与 review；验证
  单 Run 兼容、默认/显式绑定、预算和失败零变更。资产持久化/native 审阅仍另验。
- [x] `M15-12` 自持候选文件跨重启导入（Completed，Linux 本机增量）：按
  [DEC-141](../decisions/DEC-141-workflow-experience-archive-import.md) 导入已有 review
  文件，经 Mira 校验 IR 身份后只创建 NotValidated 草稿；验证独立服务重启、正文
  改写/错身份/超限/冲突/容量拒绝、再发布运行与旧 Run 不复活。自动资产库仍后续。

- [x] `M15-13` 视觉 Episode 候选适配器（Completed，Linux 本机适配器增量）：按
  [DEC-142](../decisions/DEC-142-visual-action-evidence-candidate.md) 编码有来源的动作前后图，
  单工件 + Task-scoped MemoryRecord；实际隔离 Mira 存储验证重启、查询、失效与擦除。
  不启用自动捕获或第二存储，产品总量与生命周期仍由 M15-04/06 冻结。

- [x] `M15-14` Supervisor 管理的视觉记忆写入（Completed，Linux 本机有限操作增量）：按
  [DEC-143](../decisions/DEC-143-supervised-visual-memory-write.md) 接真实事件回执/回读与
  Memory apply，验证在途容量、阶段失败/部分写入、取消及关闭；长期总量 owner 仍依赖
  上游容量/回收契约，不以进程内计数替代持久配额。

- [x] `M15-15` Host 显式 Agent 恢复（Completed，Linux 本机受控 Host 增量）：按
  [DEC-144](../decisions/DEC-144-host-workflow-recovery.md) 接 attach/start/poll/cancel/shutdown，
  每 Run 一次，复用 Mira 的有界编排与审计，验证受控失败/修复/续跑及取消竞态。产品模型共享/重载、
  IPC/native/自动触发和在线模型另验。

- [x] `M15-16` Host 会话内学习接线（Completed，Linux 本机受控增量）：按
  [DEC-145](../decisions/DEC-145-host-workflow-learning.md) 注入既有 IMemory，固定 primary
  Session scope，复用 Mira 的 Episode/失败检索/显式恢复 Lesson；真实隔离存储验证
  幂等、失败降级、关闭/重开与恢复模型上下文。产品长期 owner/跨会话召回仍另验。

- [x] `M15-17` 默认学习、长期 owner 与在线验收（Completed，Linux 元数据/受控在线增量）：
  [DEC-146](../decisions/DEC-146-default-workflow-learning.md) 与
  [最小依赖补齐方案](../dependency_feedback/workflow-memory-default-on-proposal.md)；维护者
  已授权 Mira 增量/pin。默认 true/明确关闭、长期元数据 owner、私有跨会话召回与两轮
  隔离在线验收已实施；最终回归及 CI 结果见下方记录，完整视觉/原生产品闭环仍另验。

- [x] `M15-18` 学习存储只读状态（Completed，Linux IPC/CLI 增量）：按 [DEC-147](../decisions/DEC-147-workflow-learning-status.md)
  接 IPC/CLI，使用 Mira 真实容量快照；验证默认开/显式关、只读与坏响应拒绝。

- [x] `M15-19` 产品服务显式恢复接线（Completed，Linux 受控 IPC/CLI 增量）：按
  [DEC-148](../decisions/DEC-148-service-workflow-recovery.md) 复用当前模型栈，增加
  IPC/CLI start/status/cancel/lesson，冻结推理互斥与模型配置生命周期；验证实际 atom
  恢复/学习、异常/拒绝/取消/超时/shutdown。native/自动触发及真实桌面收益仍另验。

- [x] `M15-20` native 工作流运行与显式恢复（Completed，Linux 受控原生增量）：按
  [DEC-149](../decisions/DEC-149-native-workflow-controls.md) 接现有窗口/RuntimeBridge，
  查看目录与 Run、默认参数启动、取消、显式恢复/结果查询与成功经验保存；验证有界投影、
  错/迟到响应、事件缺口、真实服务接线和明暗/最小窗口。资产编辑/自动恢复另验。

- [x] `M15-21` 工作流图编辑与独立工作流调用（Completed，Linux 限定增量）：按
  [DEC-150](../decisions/DEC-150-workflow-graph-composition.md) 迁移侧栏切换，提供 IR 图与
  条件/原子任务编辑、任务段提取、动态调用与目标跳转；拒绝直接/间接调用环路，验证
  目标更新、并发快照、取消、CAS 与旧服务只读。证据见
  [图与调用验收](../compatibility/workflow-graph-calls-20261116.md)。

- [x] `M15-22` 默认工作流目录持久化（Completed，Linux 限定增量）：按
  [DEC-151](../decisions/DEC-151-durable-workflow-catalog.md) 分离草稿与发布定义、原子提交
  和依赖优先重建；验证重启零动作、动态目标更新、循环/删除保护、导入和故障保留。
  功能矩阵、能力三态和限定复核完成；准确证据见
  [目录持久化验收](../compatibility/workflow-catalog-persistence-20261117.md)。

- [x] `M15-23` 普通 Agent 结算经验与应用步骤草稿（Completed，Linux 隔离服务限定增量）：
  [DEC-156](../decisions/DEC-156-agent-task-experience.md) 将新结算元数据写入 Mira Episode，
  对有已验证的独立应用启动/链接交接步骤写入待审草稿。复用 Mira 轨迹编译、目录提交及
  DEC-071 重验；验证及未执行项见[验收记录](../compatibility/agent-task-experience-20261118.md)。

- [x] `M15-24` 会话召回与经验写入复用（Completed，Linux 定向增量），按
  [DEC-157](../decisions/DEC-157-mira-dialog-memory-reuse.md) 接通 Mira 分段、检索、完整请求准入
  及结算经验的 consolidation，验证会话隔离、无重复、预算和旧记录兼容。

- [x] `M15-25` 按最新用户输入动态装卸会话上下文（Completed，Linux 定向增量）。依据
  [DEC-157](../decisions/DEC-157-mira-dialog-memory-reuse.md)，复用 Mira 统一检索会话
  近期和较早历史。验证话题切换卸载、再次召回、中文、短追问连续性、预算、会话隔离、
  替换已结算轮次以及普通对话和桌面 Agent 的请求装配。

- [x] `M15-26` 消费 Mira PR #132（Completed，Linux 定向增量）。按
  [DEC-158](../decisions/DEC-158-mira-host-contract-adoption.md) 同步 master pin，
  复用原生会话回放、逐次恢复回执和可用平台的 PNG 编码。复验上下文预算与工具往返、
  恢复故障与多次尝试、图像解码、存储准入和当前部署边界。

- [x] `M15-27` 按 [DEC-159](../decisions/DEC-159-unified-conversation.md) 同步 Mira M37-12，
  合并会话入口、移除旧字段、接入长文阅读并完成 Linux 隔离验收。

## 风险与阻塞

| 风险/依赖 | 负责人 | 解除条件/处置 |
| --- | --- | --- |
| 普通 Agent 自动轨迹提取尚无公开 API | Mira/Mirage 维护者 | 本地反馈 MIRA-20261111-001；上游契约交付并授权升级后接线；M15-02 可独立推进 |
| 旧历史可能只有文本/有界摘要，无完整动作证据 | Mirage 维护者 | 审计真实样本；缺证据返回不支持，只从具备证据的新任务开始，不补造历史 |
| 长期视觉容量、删除与多存储一致性未冻结 | Mira/Mirage 维护者 | [MIRA-20261112-001](../dependency_feedback/mira.md#mira-20261112-001) 与 M15-04/06：公开容量/恢复契约及 DEC-119 预算/故障/擦除测试；未通过前不启用产品长期保存 |
| 恢复热重绑与生产环境验证 | Mirage 维护者 | M15-26 已接 Mira 异常结算和多次尝试。无缝模型重绑待保留回执/预算的生命周期契约，Windows 产品运行和真实模型测试待目标环境 |
| 一次成功或 DryRun 被误标为可重复技能 | Mirage 维护者 | 审阅等级、实跑门禁、新引用与后条件；错误/不确定副作用禁止盲目重放 |
| 基于尚未合并的 Mira 同步开发线 | Mirage 维护者 | 合并/重放时确认同步线进入目标分支并补回归，不能丢失所核对的 pin 基线 |

尚未冻结的后续设计保持 Proposed，不用已完成增量的状态关闭产品里程碑。

## 测试与退出条件

| 范围 | 验证方式 | 当前边界 |
| --- | --- | --- |
| Run 草稿 | 实际 Host + 受控 desktop atom 执行，核对源/候选 digest、有效参数、确定性、未入库与零额外动作 | M15-02；不证明桌面资产可复用 |
| 负向/生命周期 | DryRun、失败、未知/错误 ID、普通 Task、同源目标、元数据超限、surface 关闭拒绝；WaitingAgent/取消 Run 的受控测试 | 不从不合格状态推断成功；不据此宣称执行中取消全覆盖 |
| 原生历史 | 配对工具结果、缺失/截断/迟到、混合任务、失败/取消、同输入确定性 | M15-03；API 与样本就绪后执行 |
| 视觉/持久化 | 新 scope/移动/重名/错页/旧图，重启、磁盘满、共享引用删除、索引重建、总容量收敛 | M15-04～06；真实目标环境必验 |
| 监督 | 正常、异常、接纳拒绝、执行中取消、超时、接管、shutdown，恢复预算与不确定副作用 | M15-07；新并发路径六类门禁 + TSAN/故障注入 |
| 产品收益 | 已冻结任务集多次探索/复用对照，真实 Linux、Windows、在线模型分开 | M15-08/09；无数据不写改善指标 |

- [ ] M15-01～20 均完成，所需后续决策已冻结。
- [ ] 至少一个真实桌面任务达到执行 -> 候选 -> 审阅/发布 -> 重启后再用 -> 变化交给
  Agent -> 经验证恢复 -> Lesson 的闭环。
- [ ] 视觉长期预算/遗忘与隐私删除实际通过；缺失证据不继续执行。
- [ ] 取消/接管/故障/shutdown 与目标平台及收益矩阵通过并保留准确证据。

## 验证记录

### 2026-11-11：M15-01/02 首增量

- 基线：`1f9fba1`；独立 worktree `supervised-rpa-experience`，分支
  `feat/supervised-rpa-experience`。Mira `be44e36` / kairo `10e870b`（v0.7.4），
  Mirador `2a9f483`；只初始化锁定子模块，没有修改指针或第三方内容。
- 核对：Mira DEC-014、DEC-038、M11 计划、Workflow API、compiler/learning/runtime/
  artifact 公共头与 m11_compile_test；Mirage 原设计、DEC-023/067/069/109/119/132、
  Host 装配、native Workflow 提示与 SessionJournal 投影。
- 实现：Host 只读经验草稿入口及对应现有 atom 场景的契约测试；完整方案另列后续项。
- 初次配置：`cmake --preset debug -DMIRAGE_FETCH_DEPENDENCIES=OFF
  -DCMAKE_CXX_COMPILER_LAUNCHER=ccache` 因未初始化 eui-neo 拒绝；按锁定指针初始化
  后重跑，不关闭依赖校验。后续实测结果完成后追加。
- 初次构建因新增测试误将 `WorkflowParameterBindings` 当 JSON 编译失败，改为读取
  `.values` 后构建通过。初次 Debug 矩阵 5/6 通过，新权限回调取消夹具未获得预期
  cancelled 终态（2 个断言失败）；改用 WaitingAgent 稳定边界验证取消后的捕获拒绝，
  不将该用例作为执行中取消保证。最终专项命令与结果在完成验证后追加。
- 未执行产品范围：普通历史提取、视觉记忆持久化、native 入口、在线监督恢复、真实桌面
  复用收益、Windows；负责人 Mirage 维护者，按 M15-03～09 依赖/契约就绪后补跑。

最终验证（同日，`1f9fba1` 上的本工作树改动）：

- 环境：Ubuntu 24.04.5 LTS / x86_64，Linux `7.0.0-42-generic`，GCC 13.3.0，
  CMake 3.28.3 / Ninja，clang-format 18.1.8。默认非 native/OCR 配置，依赖校验开启。
- Debug 配置最终用
  `cmake --preset debug -DMIRAGE_FETCH_DEPENDENCIES=OFF -DCMAKE_CXX_COMPILER_LAUNCHER=`；
  本机无 ccache，清空初次指定的 launcher。构建命令：
  `cmake --build --preset debug --target mira_host_test local_semantic_workflow_test local_visual_workflow_test workflow_event_bridge_test -j 6`。
  `ctest --preset debug -R '^(mira_host_test|local_semantic_workflow_test|local_visual_workflow_test|workflow_event_bridge_test)$' --output-on-failure`
  **6/6 通过，0 skip**（4 个业务 binary + setup/cleanup）；Host 195、事件桥 44、
  视觉 Workflow 177、语义 Workflow 125 个检查，0 失败。
- 分别执行 `cmake --preset asan -DMIRAGE_FETCH_DEPENDENCIES=OFF`、
  `cmake --preset ubsan -DMIRAGE_FETCH_DEPENDENCIES=OFF`、
  `cmake --preset tsan -DMIRAGE_FETCH_DEPENDENCIES=OFF`，并以
  `cmake --build --preset <preset> --target mira_host_test -j 4` 构建。
  `ctest --preset asan -R '^mira_host_test$' --output-on-failure` 与
  `ctest --preset ubsan -R '^mira_host_test$' --output-on-failure` 各 **3/3 通过，0 skip**；
  `setarch x86_64 -R ctest --preset tsan -R '^mira_host_test$' --output-on-failure`
  **3/3 通过，0 skip**。各含 Host 的 195 检查和两个隔离 fixture；无 sanitizer 报告。
- `cmake --build --preset debug --target mirage-boundary-check mirage-format-check`
  通过：67 个头，0 新违规；DEC-096 的两条既有 seam 如实保留。
  变更的 9 份 Markdown 去除代码围栏后核对 605 个本地链接，0 缺失路径；
  `git diff --check` 通过。
- 契约证据：实际 atom Run 生效值/来源/digest 一致，重复编译相同；权限调用计数及
  Run 事件计数不增加，目标未自动入库；DryRun/Failed/WaitingAgent/Cancelled、普通
  Task、未知/错误 ID、同源目标、超限/空元数据、surface 关闭均拒绝。
- M15-01/02 完成，仅限本机 Host 契约增量。M15 保持 In Progress，M15-03～09 和
  退出条件保持未完成；没有启动/重启用户产品、导入真实历史、保存截图或发送上游消息。

### 2026-11-11：M15-10 只读候选导出

- 范围：在原工作树与相同 pin 上，新增 DEC-139、协议 v1 的
  `workflow.experience.compile`、Runtime Service 串行处理和 `workflow experience`
  CLI；Host 捕获/编译接口复用不变。返回专用 candidate 信封和来源，stdout 仅为
  用户显式导出的 IR，诊断只有 ID/digest，输出失败非零；不新建任务、版本、候选库、
  Memory 或事件，不自动执行。参数化、长期保存与 native 仍未实现。
- 测试增量：共享 golden v24 的两个请求、一种响应及九个负向样本；固定元数据/IR
  预算边界、候选不能降格为 workflow.get；RuntimeService 实际 fake atom 成功后
  导出，满产品目录仍只读、来源/digest/确定性、目录和 Run 不增加、未知/DryRun/同源
  目标拒绝。私有无显示真实服务/CLI 完成文件读取 -> 导出 -> 显式发布门禁，验证失败
  Run、未知来源、用法拒绝、stdout/stderr 写入失败和无诊断正文泄漏。
- 首次 Debug 矩阵 **4/5 通过**：golden 的数组 definition 拒绝样本失败。发现
  `object_member_text` 仅序列化、调用方必须校验对象形状；本分支补上 `is_object()`，
  不修改既有响应解码。修复后的矩阵和新 CLI 门禁见下方，保留此次失败记录。
- 环境：沿首增量 Ubuntu 24.04.5 / x86_64、GCC 13.3.0、CMake 3.28.3/Ninja、
  clang-format 18.1.8，debug/asan/ubsan/tsan 预设，native/OCR 关闭，pin 校验开启。
- 构建：分别执行
  `cmake --build --preset <preset> --target mirage mirage-service ipc_protocol_test ipc_protocol_golden_test runtime_service_test -j 4`
  （Debug 构建使用 `-j 5`）。stdout/stderr 错误收口后四配置追加
  `cmake --build --preset <preset> --target mirage -j 4`，确保最终 CLI 已重建。
- Debug：
  `ctest --preset debug -R '^(ipc_protocol_golden_test|ipc_protocol_test|runtime_service_test|workflow_experience_cli_test)$' --output-on-failure`
  **6/6 通过，0 skip**（四个业务门禁 + 两个状态隔离 fixture）；最终 CLI 输出错误
  收口后 `ctest --preset debug -R '^workflow_experience_cli_test$' --output-on-failure`
  **1/1 通过**。
- ASAN/UBSAN：对相同正则分别执行 `ctest --preset asan` 和 `ctest --preset ubsan`
  （均带 `--output-on-failure`），各 **6/6 通过，0 skip**；TSAN 使用
  `setarch x86_64 -R ctest --preset tsan` 携带相同正则与输出参数，
  **6/6 通过，0 skip**，无 sanitizer 报告。各配置 codec/golden/service 分别
  516/1703/710 检查、0 失败；Python 门禁使用独立目录与受控子进程，均成功回收。
- 兼容与质量：297 个既有 golden 样本逐个与 HEAD 基线比较完全一致；新增负向
  向量作为协议回归输入语料。格式/公共头检查通过，67 头、0 新违规，DEC-096 两个
  既有 seam 保留；12 份变更 Markdown 的 696 个本地链接及标题/围栏检查通过；
  `git diff --check` 通过。最终检查若有新增计数仅反映文档同步，不改变功能验收。
- 同步：总计划、主设计/专项设计、DEC-138 后续说明、协议、CLI 示例及 README。
  M15-10 完成；整体 M15 仍 In Progress。Windows 运行/native UI、真实视觉任务复用、
  旧服务进程互操作尚未实测，负责人 Mirage 维护者；在对应构建/设备与服务版本就绪后
  补验 M15-08/09。旧服务器未知 op 的现有错误契约已保持，不据此宣称旧二进制实测。

### 2026-11-11：M15-11 多次成功执行的参数归纳

- 范围：在原 `1f9fba1` 工作树及相同 pin 上，按 DEC-140 扩展 Host/IPC/CLI，2～16 个
  同版本/策略的不同成功 Run -> Mira induce_parameters -> 参数化 compile_workflow。
  anchor 默认值、全部来源与非 null 标量观测值可 review；64 KiB 审阅预算超限整次
  拒绝。新 CLI --also-run/--review；单 Run 默认字面量输出保持，不自动发布、执行、
  保存或写 Memory。M15-05 只完成参数化首增量，资产持久化/native 审阅未交付。
- 开发期失败：首次新增 Host 测试触发 `-Werror=shadow`，已更名修复；该构建失败后
  曾误跑旧测试二进制，golden 对新增向量有两处不匹配，该轮不作为完成证据。之后
  所有验证先检查构建退出码，再运行测试；以下结果来自最终重建的可执行文件。
- 测试：Host 直接校验空/单个/重复/超量来源、9 个变化参数造成的真实审阅预算拒绝、
  失败零产物/零额外权限调用、关闭拒绝。Codec 包含 64 KiB 精确边界/越界和不完整
  producer 信封拒绝；golden 新增多样本正向及重复/坏来源、混合元数据、无效候选/
  null 或非标量观测、缺成对成员等输入。v24 的 309 个样本逐条比较保持完全一致。
- 私有实际服务/CLI：两个只读文件的真实成功 Run -> 完整来源/观测 review -> 参数化
  IR -> 独立 publish -> 默认/显式 file_path 运行完成，错误类型绑定拒绝。无差异返回
  空候选、重复请求确定、导出不改变目录/Run；重复/DryRun/失败/未知、混合版本和
  生效策略拒绝。无显示、在线模型、用户设置或用户桌面参与。
- 环境沿首增量 Ubuntu 24.04.5 x86_64、GCC 13.3.0、CMake 3.28.3/Ninja、
  clang-format 18.1.8；默认非 native/OCR，依赖校验开启，无第三方或 pin 修改。
- 最终对 debug/asan/ubsan/tsan 各执行
  `cmake --build --preset <preset> --target mirage mirage-service mira_host_test ipc_protocol_test ipc_protocol_golden_test runtime_service_test -j 4`，
  构建退出码均为 0。对前三个配置执行
  `ctest --preset <preset> -R '^(mira_host_test|ipc_protocol_test|ipc_protocol_golden_test|runtime_service_test|workflow_experience_cli_test)$' --output-on-failure`；
  TSAN 在该命令前加 `setarch x86_64 -R`。四配置均 **7/7 通过、0 skip**
  （5 个业务门禁 + 2 个隔离 fixture），无 sanitizer 报告。各配置 Host/codec/golden/
  service 为 **208/520/1775/710** 个检查、0 失败；独立 CLI 子进程均正常回收。
- `cmake --build --preset debug --target mirage-boundary-check mirage-format-check` 通过，
  67 头、0 新违规，两个 DEC-096 seam 保留；13 份变更 Markdown 的 705 个本地链接、
  标题与围栏检查通过，`git diff --check` 通过。同步 DEC-140、原决策后续说明、
  协议/专项设计、总计划、示例和 README。
- M15-11 完成，M15-05 与整体 M15 保持 In Progress；Windows/真实视觉任务上的
  泛化、持久资产、native 审阅和普通 Agent 自动历史提取未验收。负责人 Mirage
  维护者，按 M15-03～09 的上游接口、设计及目标设备条件补跑，不以本机文件任务代替。

### 2026-11-11：M15-12 候选文件跨重启导入

- 范围：同一工作树与 pin，按 DEC-141 提供 `workflow.experience.import` 和 CLI
  `workflow import --file`。完整 review 响应/用户文件限 384 KiB，复用既有 reader；
  Host 用 Mira 解析 IR 与规范化 digest 核对内容身份，服务预检目录容量与目标冲突后
  复用原 save 路径追加 NotValidated 草稿。来源声明留在文件中，不复活旧 Run、原验证
  等级或版本历史，不新增并发、受管文件库或 MemoryStore。CLI 文件 helper 有界读取并
  拒绝读取长度不一致，已有定义/参数文件默认受 IPC 帧预算约束。
- 开发期 Debug 首轮 **6/7 通过**：两个新 golden 请求遗漏向量顶层 correlation id，
  导致生成 id=0，出现 6 个检查失败；已补齐样本元数据，未改 codec，单项含 fixture
  **3/3 通过**。以下最终矩阵来自修复后重新构建的二进制和最终测试文件。
- Host：坏正文、错 ID/digest 拒绝且返回空身份，失败后目标仍保持原不存在的拒绝；
  正常导入只创建不可运行草稿，权限计数/Run 事件不增加；surface 关闭后拒绝。
  Codec：archive 精确 384 KiB 与越界；golden v26 新增 2 个导入请求与 11 个拒绝
  样本（缺失、错类型、未知字段、其他/失败响应、错版本/状态/摘要、半份审阅）。逐项
  对照增量前快照，v25 的 **332 个既有样本保持完全一致**。
- 实际私有服务/CLI：第一进程导出两个成功文件读取 Run 的参数化 review 并正常退出；
  第二独立进程初始目录/Run 为空。正文改写、错身份/摘要、坏 JSON/IR、空/超限文件、
  错用法拒绝；有效导入后 head 为 not_validated、不可运行，重复导入不改变目录。
  显式发布后默认/显式参数均执行完成，重新导入不会降级已发布 head，旧来源 Run
  仍不可捕获。服务契约测试另覆盖满目录拒绝且无产品目录/Run 变化。
- 环境沿前增量 Ubuntu 24.04.5 x86_64、GCC 13.3.0、CMake 3.28.3/Ninja、
  clang-format 18.1.8；非 native/OCR，无显示、在线模型、用户配置或桌面参与。
  四配置均执行
  `cmake --build --preset <preset> --target mirage mirage-service mira_host_test ipc_protocol_test ipc_protocol_golden_test runtime_service_test -j 4`，
  构建退出码 0；随后执行
  `ctest --preset <preset> -R '^(mira_host_test|ipc_protocol_test|ipc_protocol_golden_test|runtime_service_test|workflow_experience_cli_test)$' --output-on-failure`。
  TSAN 前缀 `setarch x86_64 -R`。Debug/ASAN/UBSAN/TSAN 均 **7/7 通过，0 skip**，
  无 sanitizer 报告；各配置 Host/codec/golden/service 为 **224/523/1805/712**
  检查、0 失败，两次服务生命周期及 CLI 子进程正常回收。
- `mirage-boundary-check` / `mirage-format-check` 通过，67 个头、0 新违规，两个
  DEC-096 seam 保留；14 份 Markdown 的 718 个本地链接、标题/围栏检查通过，
  `git diff --check` 通过。DEC-141、专项/主设计、协议、总计划、示例和 README 已同步；
  无第三方内容或依赖 pin 变更，未提交/推送。
- M15-12 完成；M15-05、整体 M15 与其他退出条件保持 In Progress/未完成。自动受管
  资产恢复、断电/磁盘故障、长期视觉保存/删除、native 审阅、普通 Agent 历史提取、在线
  监督恢复及 Windows 未验收；负责人 Mirage 维护者，待相应 M15-03～09 设计、公开
  接口和目标设备就绪后补跑。本机文件任务不能代替真实桌面经验复用验收。

### 2026-11-12：M15-13 动作前后视觉证据候选

- 基线：本分支 `e00debf`；沿既有 Mira/Mirador/kairo pin，没有依赖指针或第三方源码
  变更。冻结 DEC-142，M15-04 进入 In Progress。核对 Mira artifact_store、MemoryRecord/
  IMemory、SqliteMemoryStore 公共头、durable-memory-host 指南、M4 secret/作用域测试；
  SQLite 生命周期沿 pinned kairo-integration 的 by-api / blocking-io 卡片。
- 实现：新增 integration 的 prepare_visual_action_evidence / make_visual_memory_record /
  review_visual_memory。宿主提供的前后 BGRA8、应用/页面描述和来源编为单工件，丢弃
  padding；manifest/每帧/整体均核对摘要，Task Episode 的 statement 只有摘要。
  敏感度与内容绑定，Secret 遵循 Mira 禁止进入 Memory 的规则，拒绝而不降级。取消、
  超时、过期、错 scope/来源/类型/等级、缺失与篡改拒绝；底层读失败保留错误码但不
  复制错误正文。历史图不带 source_sequence、执行引用、授权或坐标。
- 操作预算由 caller 显式提供，并约束于 8 MiB/帧、16 MiB/工件、8 KiB manifest、
  120 秒观察窗口的上界；不设置产品总量或默认保留期。适配器不创建 Store、不 apply、
  不捕获/输入/写磁盘或自建任务。外部 owner 仍负责授权、来源真实性、总量接纳、
  孤儿/共享引用处理和完整关闭，不把生成候选标为已经入库。
- 开发期：三次构建分别暴露测试临时目录 helper 带入 IPC 头、JsonValue::as_object
  只读、遗漏 Mira::state_store 链接；已改用独立可移植临时目录、重建 JSON 对象和
  显式测试链接。首次运行有 2 个失败，原因是测试误以为重复内容会改变原工件标签；
  独立 Store 后验证拒绝。随后 Secret 正例与 Mira MemoryRecord 禁止 Secret 的契约
  冲突，包含加诊断定位的一次重复失败；已把准备/绑定/读取全部收敛为拒绝 Secret。
  最终以下结果来自最后构建，不使用失败构建后的旧二进制作为完成证据。
- 新测试 229 检查：确定性、padding 剔除、完整预算边界与溢出、源/时间/上下文/取消/
  期限、闭集/非整数/版本/偏移/正文/敏感度/来源篡改、错误码和诊断隔离；真实
  FileArtifactStore/SqliteMemoryStore 的写入、幂等重放、总工件容量拒绝、Task scope
  get/query 与隔离、关闭重开后图像恢复、显式擦除后再次重开记录和工件仍不可读。
  存储在独占私有临时目录；SQLite worker 由唯一测试 Executor 管理，close 后再
  shutdown，无私有线程/队列。这里是进程内重建存储对象，不是产品服务跨进程恢复。
- 环境沿前轮 Ubuntu 24.04.5 x86_64、GCC 13.3.0、CMake 3.28.3/Ninja、
  clang-format 18.1.8，非 native/OCR，无用户桌面/配置和在线模型。
  四配置各执行
  `cmake --build --preset <preset> --target visual_memory_test local_visual_workflow_test mira_host_test mirage mirage-service -j 4`，
  构建均退出 0；Debug 另含 mirage-format-check / mirage-boundary-check。
  随后执行
  `ctest --preset <preset> -R '^(visual_memory_test|local_visual_workflow_test|mira_host_test|workflow_experience_cli_test)$' --output-on-failure`，
  TSAN 前缀 `setarch x86_64 -R`。Debug/ASAN/UBSAN/TSAN 均 **6/6 通过、0 skip**
  （4 个业务测试 + 2 个隔离 fixture），无 sanitizer 报告。各配置视觉记忆/本地视觉
  Workflow/Host 为 **229/177/224** 检查、0 失败；实际 CLI 的经验文件闭环仍通过。
- 格式与公共头检查通过：67 头、0 新违规、DEC-096 两个既有 seam；7 份 Markdown
  的 540 个本地路径及标题/围栏检查通过，git diff --check 通过。同步主/专项设计、
  DEC-142、总计划、专项计划、调用示例和 README；本增量未提交/推送。
- M15-13 完成，M15-04 与总体 M15 保持 In Progress；M15-06 仍待产品共享 owner/
  全局预算方案。未接 Runtime Service/CLI/native 的自动视觉记忆，未从原生 Agent
  历史生成图像，未验收真实桌面重定位、断电/磁盘故障、共享工件隐私删除、全局物理
  占用/峰值、Agent 在线恢复或 Windows。负责人 Mirage 维护者，按 M15-03～09 的
  上游接口、owner/预算设计和目标设备条件补跑；本机受控图不代表产品闭环完成。

### 2026-11-12：M15-14 Supervisor 写入与持久容量缺口

- 基线仍为 e00debf，加同工作树未提交的 M15-13；无第三方/依赖 pin 变更。
  DEC-143 冻结有限写入协议，M15-06 进入 In Progress。核对 pinned Mira 的
  ContextMemorySupervisor、EventStore、Memory/ArtifactStore 公共头及 M4 监督/存储
  测试；kairo-integration 的 by-api / tasks-and-lifecycle 约束 future 消费和外部 owner
  排空。Mira DEC-069/M31 和记忆维护计划明确尚无长期总量/恢复 facade。
- 接线：schedule_visual_memory_write 借用唯一外部 Supervisor 与共享 Store，Critical
  有限操作持有不可变输入，顺序执行准备、工件提交/核验、来源事件提交/按序号限一条
  回读、Memory apply。ProcessCrash/PowerLoss 回执、真实 runtime/session/task/event/
  sequence/payload 必须匹配，才可写 Memory；事件只有来源与工件身份，不含像素/页面。
  不自建线程、队列、Store、任务监控或持久配额。
- 失败：保留错误码、业务阶段及已知工件 ID，异常正文不进入诊断；不自动重试或 erase。
  commit/apply 错误可能已经写入，回执异常也不能伪装回滚。apply 期间取消但已成功时，
  返回真实回执和 completed_after_cancel，不改变上层 Task 状态。关闭先停止生产、
  Supervisor 关键排空/消费 future、关闭/析构 Store，最后外部非 worker owner 关闭
  Executor；测试 owner 在末轮复核后改为由 RAII 保证 Executor 最后析构。
- 开发期首轮 Debug 新测试 **306 检查、1 失败**：关闭后的测试误期望 InvalidState；
  pinned Supervisor 的文档/测试约定实际是 Unavailable，修正测试后 **3/3**（含 fixture）
  通过，没有改依赖或改变原错误码。末轮 owner 析构调整后重建并重跑完整专项矩阵。
- 新测试最终 306 检查：16 类阶段故障，包括真实提交后报错、异常、Buffered/坏序号、
  无/错来源回读、Memory apply 拒绝和提交后坏回执；检查后续层零新增写入、部分结果
  标识、无自动删除、Supervisor failed 统计与诊断隔离。另验空输入、排队/提交后取消、
  排队/受控 I/O 超时、apply 后取消的实际成功、满容量拒绝、Critical 排空与关闭拒绝。
  真实 FileEventStore/FileArtifactStore/SQLite 关闭重开后来源与图像仍匹配。所有 Store
  与取消 probe 活过 future；对象重建是进程内测试，不宣称产品服务恢复。
- 容量证据：公开 FileArtifactStore(root, 1) 接口做 16 次不同单字节提交/erase，旧工件
  open 均拒绝。目录普通文件长度合计在 8 轮后为 **1760 字节**、16 轮后 **3520 字节**，
  四配置一致。它证明正文限额不能当作整目录总量；不是文件系统块分配、可回用空间、
  SQLite/WAL 规模或全局物理占用/峰值基准。登记 MIRA-20261112-001（Open，未发送），
  延伸既有 M31/容量反馈，不用 Mirage 私有计数/数据库绕过。
- 环境沿前增量 Ubuntu 24.04.5 x86_64、GCC 13.3.0、CMake 3.28.3/Ninja、
  clang-format 18.1.8，非 native/OCR，无用户桌面/配置或在线模型。四配置各先构建
  `cmake --build --preset <preset> --target visual_memory_write_test visual_memory_test local_visual_workflow_test mira_host_test mirage mirage-service -j 4`，
  owner 收口后各追加构建 visual_memory_write_test，退出码均 0。最终执行
  `ctest --preset <preset> -R '^(visual_memory_write_test|visual_memory_test|local_visual_workflow_test|mira_host_test|workflow_experience_cli_test)$' --output-on-failure`，
  TSAN 前缀 setarch x86_64 -R。Debug/ASAN/UBSAN/TSAN 均 **7/7 通过，0 skip**
  （5 个业务测试 + 2 个隔离 fixture），无 sanitizer 报告；写入/视觉记忆/本地视觉
  Workflow/Host 分别 **306/229/177/224** 检查、0 失败，真实 CLI 经验文件闭环仍通过。
- 格式/公共头检查通过，67 头、0 新违规、DEC-096 两条既有 seam；10 份 Markdown
  的 681 个本地路径、标题/围栏检查与 git diff --check 通过。同步 DEC-143、专项设计、
  计划、示例、README 和依赖反馈；代码和文档未提交/推送。
- M15-14 完成，M15-04/06 与总体 M15 保持 In Progress。产品长期存储 owner 的总量/
  原子预留/孤儿恢复仍依赖上游 M31；真实桌面采集、服务跨进程恢复、磁盘/断电故障、
  共享证据隐私删除、Agent 监督 RPA、native/Windows 和收益未验收。负责人 Mira/Mirage
  维护者，待公开契约/授权升级和 M15-03～09 的目标环境就绪后补跑。

### 2026-11-12：M15-15 Host 显式 Agent 恢复

- 基线 e00debf，加本工作树未提交的 M15-13/14；冻结 DEC-144，M15-07 进入
  In Progress。核对 Mira workflow_recovery、ModelGateway/IModelProvider、Workflow
  公共头、API 与 M14 测试，以及 kairo-integration by-api / tasks-and-lifecycle 卡片。
  不读取 ModelLayer 私有 gateway，不新建模型栈/线程/队列/任务状态机，不改依赖。
- Host 提供 attach/start/poll/cancel/shutdown，外部注入同一 Executor 上的模型对象；
  强引用快照活过恢复对象。每 Run 一次、同时一次；请求期限 1ms～30s、尝试内修复
  0～1 次、跟踪 1～32 条，费用/token 沿外部 profile。Mira 承载决策/schema/补丁/
  权限/epoch/续跑与同桥审计；Host 只投影关联 ID、outcome/reason 和 ordinal。
  启动只是接纳，回执结算不是 Run 完成；poll 至多等待 1ms，游标只排除已读回执。
- 正向路径：真实 DesktopAtomToolset 的受控文件读取失败 -> WaitingAgent -> 脚本
  模型修改失败步骤实参 -> 实际 atom 成功续跑 -> Completed Run 编译新候选，候选
  包含修正路径、不含旧失败路径。模型请求 ToolChoice::None、无参数秘密值，审计
  可关联且无 rationale/参数/异常正文；本机 fixture 不访问用户文件或网络。
- 取消尝试保留等待；取消 Run 同时取消恢复生产者，迟到回答不能复活终态。关闭先
  恢复排空，再 WorkflowRuntime/MiraRuntime，最后外部 Gateway/Executor；Host 不再
  丢弃 workflow 关闭失败。已关 surface 不可查询 Run，以真实终态事件核验关闭取消。
- 开发期：首轮遗漏事件解析头导致编译失败，补头后重建；测试将 outcome 误写为
  下划线已改为公开名称的连字符。故障注入复现 provider 异常穿透 future/析构而
  Subprocess aborted，登记 MIRA-20261112-002，在单一 integration Adapter 增加
  provider 异常边界，保留错误身份/重试属性并固定正文；不宣称任意内部异常已修复。
  多轮 need_user/次数耗尽又复现旧回执，即使游标过滤仍在 10 秒内无新回执，登记
  MIRA-20261112-003，将范围收敛为单次；没有自建 tracking 或更换 Run 绕过预算。
  后续取消测试的返回体不符 pinned 模型取消契约、关闭后仍查询 Run 的错误预期均已
  修正。最终以下矩阵均来自修正后重新构建的二进制，不使用失败构建后的旧结果。
- 最终恢复测试 **544 检查、0 失败**：修复/续跑/新候选、四类决策、坏 JSON/补丁、
  provider 错误/异常/诊断异常、绑定/期限/修复预算参数拒绝、重复/并发容量拒绝、
  执行中取消、模型期限、取消 Run 后迟到返回、权限拒绝与关闭排空。权限拒绝场景
  即使得到 patched-and-resumed，Run 仍等待且无成功读，验证回执不冒充实际成功。
- 环境沿前增量 Ubuntu 24.04.5 x86_64、GCC 13.3.0、CMake 3.28.3/Ninja、
  clang-format 18.1.8，非 native/OCR。四配置各先执行
  `cmake --build --preset <preset> --target workflow_recovery_host_test mira_host_test runtime_service_test visual_memory_test visual_memory_write_test local_visual_workflow_test mirage mirage-service -j 4`，
  退出 0；再执行
  `ctest --preset <preset> -R '^(workflow_recovery_host_test|mira_host_test|runtime_service_test|visual_memory_test|visual_memory_write_test|local_visual_workflow_test|workflow_experience_cli_test)$' --output-on-failure`，
  TSAN 前缀 setarch x86_64 -R。Debug/ASAN/UBSAN/TSAN 均 **9/9 通过，0 skip**
  （7 个业务测试 + 2 个隔离 fixture），无 sanitizer 报告；恢复/Host/服务/视觉记忆/
  监督写入/本地视觉 Workflow 分别 **544/224/712/229/306/177** 检查、0 失败。
  原始日志在本机 build/m15-recovery-<preset>-final-build.log / final-test.log。
- mirage-format-check / mirage-boundary-check 通过，67 头、0 新违规，DEC-096 两条
  既有 seam；12 份 Markdown 的 704 个本地路径、标题/围栏与 git diff --check 通过。已同步 DEC-144、
  主/专项设计、总/专项计划、反馈、README 和接线示例；本工作树增量未提交/推送。
- M15-15 完成，M15-07 与整体 M15 保持 In Progress。后续负责人 Mirage/Mira 维护者：
  上游异常/尝试身份契约交付并授权升级后解除临时限制；模型共享/串行推理/热重载边界
  冻结后接 Runtime Service/IPC/native 与显式或自动触发；M15-06～09 的长期 Lesson、
  在线模型、真实桌面变化/接管、磁盘/断电、Linux/Windows 和收益矩阵仍未验收，待相应
  owner/公开接口与目标设备就绪后补跑。本增量不代表产品监督 RPA 闭环完成。

### 2026-11-14：M15-16 Host 会话内学习

- 基线 8f05a5b，工作树起始干净；Mira be44e36 / kairo 10e870b、Mirador 2a9f483、
  eui-neo 19acab6 均不变。按 DEC-145 核对 Mira workflow_runtime/learning/events、
  IMemory/SqliteMemoryStore 公共头、Workflow API、DEC-030 与 M13 测试；并发遵循
  pinned kairo-integration 的 by-api / tasks-and-lifecycle 卡片。不修改第三方源码。
- attach_workflow_surface 可选注入 WorkflowLearningMemory，空 memory 拒绝且不占用
  surface，省略保持关闭。Mira 安装前共享句柄按值传递，修改 caller binding 不会丢失
  Runtime 的强引用。scope 固定 primary Session 真实 ID，无外部 scope/热替换入口。
  默认单次检索 8 条/1024 token/250ms 为 Mira 暂定值，非产品容量/延迟校准。
- Episode、失败检索和显式恢复 Lesson 均由 Mira 承载；新 Host 接口只返回 run/lesson
  ID/digest，错误码加固定说明。自动 Episode 写失败不改写已结算终态；检索失败降级
  为空但继续 WaitingAgent；Lesson 错误可能已真实写入，沿同 Run mutation ID 幂等，
  不创建私有数据库、线程、队列、后台重试或自动擦除。
- WaitingAgent 快照可以先于检索结束；启用学习时，恢复准入调用 Mira wait_run 最多
  1ms 确认当前驱动完成，尚未就绪返回 invalid_state 且不启动模型。真实 SQLite 的
  受控查询阻塞验证这个边界，解除后显式下一次驱动成功，未用 sleep 猜测检索已完成。
- 正向：失败 atom -> Agent patch -> 实际成功 -> 终态 Episode -> 显式 Lesson ->
  下一 Run 同签名失败 -> Lesson 进入模型请求且 lessons_kept > 0 -> 实际恢复完成。
  第三 Run 撤销权限后即使得到 patched-and-resumed 也继续等待、无新增成功动作，
  Lesson 不提升权限。无参数值/路径/rationale/后端错误正文进入记忆或审计。
- 受控存储为唯一外部 Executor 的真实 SqliteMemoryStore；故障 probe 只转发公开接口，
  没有第二记录表。验证 Completed/Failed/Cancelled Episode、DryRun/缺 context 不写、
  Lesson 负向准入、幂等 ID/版本、空 binding、写失败、真实提交后报错、查询降级、
  会话 scope 隔离。关闭 Host 后关闭/重开 SQLite，实际记录仍可读；显式擦除 Session
  后再重开仍不可读。全部 Store 在 Executor 之前关闭/析构，无用户文件或网络参与。
- 开发期首次构建因新测试遗漏 DesktopAtomToolset::build 的权限 gate 参数失败，补齐
  明确拒绝 gate 后重建；Debug 定向含 fixture **5/5 通过**。旧恢复 fixture 提取为
  共用测试头以复用同一模型/真实 atom，旧恢复仍 **544 检查、0 失败**。下述完整矩阵
  来自修正后重新构建的所有目标，不使用失败构建后的旧二进制。
- 环境：Ubuntu 24.04.5 x86_64、GCC 13.3.0、CMake 3.28.3/Ninja、clang-format
  18.1.8；fetch OFF、无 ccache、沿非 native/OCR 配置。四配置各执行
  `cmake --build --preset <preset> --target workflow_learning_host_test workflow_recovery_host_test mira_host_test runtime_service_test visual_memory_test visual_memory_write_test local_visual_workflow_test mirage mirage-service -j 4`，
  退出码 0；随后执行
  `ctest --preset <preset> -R '^(workflow_learning_host_test|workflow_recovery_host_test|mira_host_test|runtime_service_test|visual_memory_test|visual_memory_write_test|local_visual_workflow_test|workflow_experience_cli_test)$' --output-on-failure`，
  TSAN 前缀 setarch x86_64 -R。Debug/ASAN/UBSAN/TSAN 均 **10/10 通过，0 skip**
  （8 个业务测试 + 2 个隔离 fixture），无 sanitizer 报告。新测试逐配置检查数见下项，
  恢复/Host/服务/视觉记忆/监督写入/本地视觉均 **544/224/712/229/306/177**，0 失败。
  日志在本机 build/m15-learning-<preset>-final-build.log / final-test.log。
- 新测试 Debug/ASAN/UBSAN 为 **283**、TSAN 为 **282** 检查，均 0 失败；事件审计遍历
  的检查数受读取时点影响，核心结果断言一致。格式/公共头检查通过，67 头、0 新违规、
  DEC-096 两条既有 seam；7 份 Markdown 的 563 个本地路径、标题/围栏检查与
  git diff --check 通过。同步 DEC-145、主/专项设计、总/专项计划、示例和 README。
- M15-16 完成，M15-06 与整体 M15 保持 In Progress；代码/文档尚未提交或推送。
  产品长期 owner/总量/恢复、跨会话授权、普通 Agent 轨迹、模型共享/热更、IPC/native
  自动触发、在线模型、真实桌面/接管、磁盘/断电、Windows 与收益仍未验收。负责人
  Mirage/Mira 维护者，待 M15-03～09 的公开接口、owner/容量方案和目标设备就绪补跑。
  本机对象重开不能当作产品跨进程或断电恢复保证。


### 2026-11-14～16：M15-17 默认学习、长期元数据与受控在线验收

- 维护者明确要求默认学习开启、确认“在线验收”，并授权补齐 Mira 及升级 pin。
  DEC-146 冻结产品默认、私有作用域、预算与验收边界；复用 pinned public
  SqliteMemoryStore/WorkflowRuntime/RecoveryOrchestrator、ModelGateway 与 kairo
  StoreChannel，不引入第二存储、任务队列、线程或调度器。
- Mira be44e36 -> 2c42627a23da83c6d04825c28163836f9f747ec3：88c6836 为 DEC-111
  文件长度接纳/预留/snapshot，e1eab33 为 DEC-112 显式恢复输出协议与生成预算；
  232c9d1 修正 Windows 原生 VFS 文件名匹配，2c42627 修正嵌入式架构检查。
  四个范围化提交已普通推送 feat/bounded-memory-storage，未合并 master、发 tag
  或修改 kairo/Mirador/eui-neo。gitlink/lock 同步，供应链见
  [审计](../supply-chain/mira-workflow-learning-20261114.md)。
- Runtime Service 默认打开产品 state/workflow-learning/memory.sqlite；缺省 true，
  service.json runtime.workflow_learning_enabled=false 明确关闭。共享外部 owner
  使用 OS 用户私有目录及固定 Agent scope mirage.workflow.local-user.v1，允许本
  主体跨 Session 召回，权限检查保持独立；直接 Host binding 默认仍 primary Session。
  文件长度硬限额 64 MiB，普通写入留 4 MiB 维护预留，在途 64、单操作 2s、busy 250ms。
  超限/坏配置/目录不可用明确拒绝，不删除旧库、不换内存库、不无限重试。
- 实际存储 owner 在 Workflow 排空后、Executor 关闭前释放；遗留共享 facade 返回
  Unavailable。验证默认服务 Episode 落盘、服务关闭后另一 Executor 重开读取、显式
  关闭不创建库、错误预算/阻挡文件启动拒绝、设置 false 编解码及其他设置更新不丢失。
  容量测试独立测量目录四文件总长度，验证满额拒绝、保留旧记录/幂等、独占冲突、
  重开、擦除可能失败、超限旧库拒绝且不截断；四配置每项 58 检查。
- 专用 Workflow ModelLayer 模式复用生产 Gateway/provider/传输，拒绝普通聊天并用；
  binding 由公开 integration 接口给 Host，不访问私有对象。Text/JsonObject/
  StrictJsonSchema 显式选择，Text 回复仍经 Mira 同源本地 schema/补丁/权限/epoch
  校验；默认输出 2048 token，Host 允许 128～8192，显式思考模式，受信任白名单参数
  投影。空投影继续隐藏值。产品原生模型共享/热更和自动触发仍后续。
- 真实配置模型 deepseek-flash / anthropic.messages.v1，Text、关闭思考、30s 期限、
  输出 2048 token、单 Run 单次恢复。两轮均 patched-and-resumed，实际文件 atom
  完成；首轮写 Lesson，第二轮上下文带 1 条历史 Lesson 并再写成功。输入/输出
  合计 1818/363 token，3319ms。另一独立进程打开同库，按确定性 ID 核对 2 条
  Episode、2 条 Lesson；文件长度运行快照 337848、重开 110592 字节，均低于预算。
  使用隔离合成文件/状态、标准钥匙环解析，无凭据、用户文件正文或原始模型输出进入报告。
- 开发与最终共 6 次恢复尝试，4 次失败、最终 2 次成功，未改写失败。首轮 Host 5s
  默认期限错误、gpt InvalidModelRequest 具体远端字段未确认；两轮 Messages 的
  decision-invalid 分别暴露本地 parser 接线缺失及无法逐字归因的决策失败。补同源
  parser 和明确 step ID/value 契约后最终通过。只有 5 次 provider 调用有仪表，首轮
  未仪表化，缺失 usage 不填零；详见[脱敏证据](../compatibility/workflow-learning-20261114.md)。
- 在线请求后模型协议代码未再变化。最终 pin 的 VFS/工具修正及 Host 恢复准入结算
  边界由离线矩阵验证；重建最终验收入口后再次以 --inspect 独立进程核对原库通过，
  未追加付费请求。该入口只经 MIRAGE_BUILD_MANUAL_ACCEPTANCE 构建，不进 CTest/CI。
- 回归期间一次 UBSAN 的 cancel 决策停留 WaitingAgent；检查确认公开 WaitingAgent
  先于 carrier epoch/当前驱动结算，原 1ms wait_run 门禁只对学习启用。现所有恢复
  准入均先有界结算，未就绪返回 invalid_state 且不消耗尝试；fixture 只对该明确
  暂态继续驱动，其他错误立即失败。恢复 Debug 连续 20 次通过，取消状态/零新增动作
  断言保留。另有端点探针在 sanitizer 回归中未匹配预期网络阶段错误；词表未覆盖明确 DNS 超时，补精确 DNS
  阶段超时结果，继续拒绝 EndpointPolicyDenied；不把旧失败或失败构建后的二进制作为验收。
- CI 首轮 Windows open 失败修正后两 Windows 配置通过；第二轮 quality 显示既有
  sqlite_memory_store 规模违规。本地检查器按绝对路径过滤 third_party，实际漏扫，
  原“架构通过/陈旧基线删除”撤销作为证据。2c42627 改为相对仓库根过滤，补普通/
  third_party/build 三种父路径测试并恢复 be44e36 既有规模债务；真实扫描 16 项
  既有债务、0 stale、0 新违规，没有新增豁免或提高预算。
- 最终 Mira [CI 43784628663](https://github.com/Linductor-alkaid/mira/actions/runs/43784628663)
  **12/12 job 通过**：Linux GCC/Clang Debug/Release、Windows Debug/Release、Android
  两 ABI、ASAN/UBSAN/TSAN 与 quality。该 CI 不替代 Mirage Windows 产品设备验收。
- Mirage 最终四配置构建/测试与文档检查结果见下方收口记录。
- 完成范围仅 Linux 默认 Workflow 元数据、受控 Host/生产 ModelLayer/真实模型与跨
  进程重开；M15-04～09 其余、完整 M15 保持 In Progress。普通 Agent 自动轨迹提取、
  视觉工件长期总量/跨 store 回收、native 模型共享/自动恢复、真实桌面布局变化/接管、
  真断电/磁盘故障、Windows 设备及收益矩阵尚未验收。负责人 Mira/Mirage 维护者，
  待公开接口、owner/容量方案和相应设备就绪按原门禁补跑，不用元数据增量关闭完整 M31。


#### 最终收口（2026-11-16）

- 四配置分别配置 `cmake --preset <preset> -DMIRAGE_FETCH_DEPENDENCIES=OFF -DCMAKE_CXX_COMPILER_LAUNCHER=`，
  并执行 `cmake --build --preset <preset> --target workflow_learning_store_test mira_memory_capacity_contract_test mira_recovery_contract_test workflow_learning_host_test workflow_recovery_host_test mira_host_test runtime_service_test visual_memory_test visual_memory_write_test local_visual_workflow_test persistence_test model_profile_endpoint_test mirage mirage-service -j 2`。
  各目标构建退出 0；最终端点断言调整后四配置重新构建 model_profile_endpoint_test，
  退出 0。Debug 另重建 workflow_learning_online_acceptance，仅离线 --inspect 读取通过。
- 最终执行 `ctest --preset <preset> -R '^(workflow_learning_store_test|mira_memory_capacity_contract_test|mira_recovery_contract_test|workflow_learning_host_test|workflow_recovery_host_test|mira_host_test|runtime_service_test|visual_memory_test|visual_memory_write_test|local_visual_workflow_test|persistence_test|model_profile_endpoint_test|workflow_experience_cli_test)$' --output-on-failure`；
  TSAN 前缀 `setarch x86_64 -R`，四配置顺序运行，避免同时压入真实 DNS 探针。
  Debug/ASAN/UBSAN/TSAN 各 **15/15 通过，0 skip**（13 业务测试 + 2 隔离 fixture），
  无 sanitizer 报告。Host/恢复/学习/容量/owner/端点/本地视觉/服务/持久化/视觉记忆/
  写入各 **224/600/282/58/38/43/177/727/584/229/306** 检查，四配置均 0 失败。
  原恢复断言保留，fixture 对明确的 drive-is-settling 暂态驱动替代一次 ok 检查；
  历史轮次事件遍历数也可随读取时点不同，不用旧计数推断覆盖变化。
- 本地日志 build/m15-final-<preset>-configure.log、-build.log、
  m15-final-<preset>-endpoint-build.log（UBSAN 为 m15-endpoint-ubsan-build.log）及
  build/m15-accepted-<preset>-test.log。旧失败日志保留，不用其结果覆盖最终矩阵。
  恢复额外 `--repeat until-fail:20` Debug 通过，日志 m15-final-recovery-repeat-debug.log。
- mirage-format-check / mirage-boundary-check / format-check / architecture-check /
  platform-boundary-check / docs-check / sbom-check 全部退出 0。Mirage 67 公共头、0
  新违规、DEC-096 两条既有 seam；Mira 379 文件格式、真实架构扫描与检查器回归通过。
  锁文件比对仅 Mira commit/说明与日期变化，嵌套 pins/artifacts 和其他依赖不变。
  本轮 Markdown 本地路径/标题/围栏及 git diff --check 通过。
- M15-17 限定增量完成，M15-06/07 和整体 M15 仍 In Progress。Mira 功能分支已推送，
  Mirage 主工作树代码/文档/pin 保留未提交；没有合并、发布或修改仓库设置。


### 2026-11-16：M15-18 学习存储只读状态

- 以当前未提交 M15-16/17 增量为基线，按 DEC-147 核对 Mira 的公开
  SqliteMemoryStore::capacity_snapshot 与既有 WorkflowLearningStore、服务串行请求
  路径。没有修改任何 pinned 源码/gitlink/lock，没有新增异步任务、线程、队列或缓存。
- 增加 v1 加法操作 workflow.learning.status 和 mirage workflow learning。直接投影
  Mira 的文件长度、限额、维护预留和进程已接纳峰值；读取失败返回固定 unavailable。
  关闭时返回 false/四个零且不打开库；不返回路径、主体、记忆正文，不修改配置或记录。
  CLI 无修改/清理选项，未知操作数拒绝，旧服务/错误 payload 明确失败。
- 协议验证回环、缺字段、布尔错类型、负数、小数、越限、预留越界、峰值越界和关闭
  却非零响应；保留既有 golden 契约。实际服务验证默认启用、64MiB/4MiB 预算、
  显式关闭无数据库。独立服务进程的 CLI 验证精确数值字段集合、查询前后容量一致、
  无效操作数拒绝，继续原经验导出/归纳/发布/重启导入流程，零在线模型请求。
- Ubuntu 24.04.5/GCC 13.3/CMake 3.28.3，沿既有非 native/OCR 与 fetch OFF 配置。
  四配置各构建 ipc_protocol_test ipc_protocol_golden_test runtime_service_test mirage
  mirage-service（cmake --build --preset <preset> --target <以上目标> -j 2；Debug -j 4），
  退出 0；随后执行
  `ctest --preset <preset> -R '^(ipc_protocol_test|ipc_protocol_golden_test|runtime_service_test|workflow_experience_cli_test)$' --output-on-failure`，
  TSAN 前缀 setarch x86_64 -R。Debug/ASAN/UBSAN/TSAN **各 6/6 通过，0 skip**
  （4 业务测试 + 2 隔离 fixture），无 sanitizer 报告。协议/golden/服务各
  **537/1805/731 检查、0 失败**。日志本机 build/m15-status-<preset>-build.log / -test.log。
- mirage-format-check / mirage-boundary-check 退出 0，67 公共头、0 新违规、DEC-096
  两条既有 seam；git diff --check 与 Markdown 本地路径/标题/围栏检查通过。
  DEC-147、主/专项设计、IPC v1 契约、总/专项计划、接线示例与 README 已同步。
- M15-18 限定增量完成；整体 M15 与 M15-04～09 保持原开放状态。Linux 以外产品
  设备验收、跨 store 回收/视觉长期总量、原生共享模型和自动恢复仍未验收，负责人
  Mira/Mirage 维护者，待相应公开接口/owner/设备就绪补跑。工作树继续保留未提交。


### 2026-11-16：提交收口

维护者要求提交。默认学习、长期元数据 owner、受控在线验收及配套只读容量诊断作为
同一完整产品增量提交；Mira 指针/lock 与供应链审计同步，Mira 功能分支此前已推送。
Mirage 未推送。提交前复核状态/差异/暂存区与本人 Git 身份，无无关文件、编译产物或
凭据。沿用已记录四配置学习链路各 15/15、诊断专项各 6/6 与 Mira CI 12/12 结果，
本次仅同步提交记录，不重复运行模型请求或无变更测试。此前“未提交”描述保留为历史状态。

### 2026-11-16：状态统一与 M15-19 产品恢复接线

- 总计划 Planned、M10 索引 Proposed 及 DEC-095 待冻结的滞后说明已按专项事实更新。
  总计划、M10、M15 的状态和已完成增量范围统一；历史失败与未验门禁保留。
- 基线 7b5bc28 上的本轮未提交工作树；新增 DEC-148，复用产品 ModelLayer 的独占预留，
  接显式 IPC/CLI start/status/cancel/lesson。首次绑定后模型切换需重启；不重建编排器
  重置预算，不创建第二模型栈或后台轮询，不修改第三方依赖。
- 实际 RuntimeService/脚本模型验证缺失文件 -> patch -> atom 续跑 -> completed ->
  显式 Lesson；验证聊天互斥、模型配置拒绝、重入/容量、异常、取消、实际 30s 超时和关闭。
  Debug/ASAN/UBSAN/TSAN **各 12/12，0 skip**，格式/67 公开头边界检查通过；
  11 份 Markdown/629 个本地路径链接与围栏、345 个既有 golden 不变核查通过。
  准确命令、检查计数、开发期失败及限制见
  [验收记录](../compatibility/workflow-recovery-service-20261116.md)。
- M15-19 限定增量完成；M15-03～09 与完整退出门禁继续开放。native/自动触发、
  真实桌面变化/收益、长期视觉配额与 Windows 实跑未验，不由受控 Linux 测试替代。

#### M15-19 提交收口（2026-11-16）

维护者要求提交并继续推进；本次将状态同步、DEC-148、产品恢复接线、测试和验收记录
作为同一产品增量本地提交，不推送。提交前复核本人身份、工作树/差异/暂存区和既有
四配置各 12/12 结果；仅补提交记录，不重复运行未改变的模型请求或测试。以上“未提交”
为验证时状态，后续 native 接线以本次提交为新基线。

### 2026-11-16：M15-20 原生运行与显式恢复入口

- 基线：M15-19 已按维护者要求本地提交为 `89fc251`，未推送；在相同工作树继续。
  DEC-149 冻结现有窗口标题栏入口、目录/Run/学习快照、默认参数运行、取消、显式
  恢复/查询/经验保存；用户草稿/会话保留。M15-08 进入 In Progress，完整审阅/资产入口未关闭。
- UI 只存有界投影和请求修订号，复用 RuntimeBridge 的 Executor/串行请求/事件通道。
  失败或事件缺口保留旧目录/Run 并标为过期，禁用依赖状态的动作；无自动恢复、重试或新轮询。
- Debug/ASAN/UBSAN/TSAN 的投影/真实原生 IPC 链路/既有服务和 Agent 回归各 **6/6**；
  评审修正后受影响两门禁各 **4/4**，0 skip。native-debug、ASAN、UBSAN 产品及 renderer
  构建通过，最终 renderer 各 **3/3，34215 检查**、0 失败；TSAN GPU renderer 未运行，
  跨上下文路径使用功能 TSAN。格式/公开头边界检查通过。
- 14 份真实产品渲染的合成场景覆盖明暗、常规/最小、收起侧栏、长名称/等待/失败/终态/
  实际滚动。独立首评 fix 的两项（选中行对比度、刷新优先提示）经一次修正后均 resolved；
  复核的 ship 只覆盖这两项。开发期失败、准确命令、记录位置与限制见
  [验收记录](../compatibility/native-workflow-controls-20261116.md)。
- M15-20 限定增量完成；M15-03～09 与完整产品退出门禁继续开放。资产审阅/参数编辑/
  导入发布、自动恢复、视觉长期配额/回收、真实桌面收益和 Windows 实跑仍后续。

最终文档收口：产品说明、原生使用/设计和专项设计同步；14 份 Markdown/572 个本地
路径链接与围栏、14 份截图尺寸/hash 及 git diff --check 通过。既有 DESIGN/token
保持不变。89fc251 是已提交服务增量；本轮新增 native 增量仍在工作树，尚未提交。

### 2026-11-16：M15-21 工作流图编辑与独立调用

- 状态：Completed（Linux 限定增量）；负责人：Mirage 维护者；依据：[DEC-150](../decisions/DEC-150-workflow-graph-composition.md)。
- 将入口迁移为侧栏左上角会话/工作流切换；工作流资产选择、真实 IR 图与节点检查器。
- 复用 Mira 公共 IR 与 Skill API，实现显式保存/发布、条件与原子任务编辑、最新已发布版本调用、循环检验及跳转。
- 验收：Debug 功能 8/8；ASAN/UBSAN 含 renderer 各 9/9；TSAN 功能 8/8；native renderer
  最终 40657 检查、0 失败，26 图尺寸/SHA 验证。独立首评 fix 的五项同批修正，首次评分
  四项 resolved / F1 hover partial；单色补正后 F1 resolved，最终 ship 只评分这五项。
- UI、服务、CLI 产品构建、格式/公开头边界与文档同步完成；未执行 Windows、真实桌面/
  在线模型质量和目录跨重启恢复。当前目录只在服务内，长期学习存储另行持久化。
  完整 M15-08/09 保持开放。准确命令、历史失败与补跑责任见
  [图与调用验收](../compatibility/workflow-graph-calls-20261116.md)。
- 沿用当前工作树，保留 M15-20 增量；本轮尚未提交或推送，不升级依赖。

M15-21 最终收口：产品 UI/服务/CLI 构建通过，21 份 Markdown/628 本地链接与26图尺寸/
SHA、git diff --check通过，无新增超过1MiB文件；依赖 pin 和既有 DESIGN/token未变。
保留当前工作树全部 M15-20/21 增量，尚未提交或推送。

### 2026-11-17：M15-20/21 提交收口

维护者要求提交并继续。本次提交已验收的原生运行/恢复、工作流图编辑、独立动态调用、
循环检验、相关测试与文档证据，不推送。上文“尚未提交”为各次验收时状态；后续以本次
提交为基线推进工作流目录跨服务重启持久化，完整 M15 仍保持 In Progress。

### 2026-11-17：M15-22 工作流目录持久化

- 状态：Completed（Linux 限定增量）；负责人：Mirage 维护者；基线：`26899ba`（M15-20/21 已提交，未推送）。
- 依据：[DEC-151](../decisions/DEC-151-durable-workflow-catalog.md)。保存草稿与最后发布定义，
  重启按调用 DAG 重建可调用目标，维持最新发布语义，不自动执行任务。
- 覆盖保存/发布/导入/删除原子落盘、失败保留、依赖/环路检查及重启零桌面动作。
  Debug10/10、ASAN/UBSAN各11/11、TSAN10/10；最终受影响补测与真实renderer
  41426检查0失败，产品/格式/边界通过。六图有效，独立F1评分resolved/ship。
- [验收记录](../compatibility/workflow-catalog-persistence-20261117.md)说明准确命令、
  历史失败、底层rename后错误窗口与未执行责任。完整 M15-08/09 继续开放；
  新增目录持久化增量尚未提交或推送，依赖pin和DESIGN/token/sidecar保持不变。

最终取证收口：15份Markdown/610个本地路径链接及围栏/H1、六图尺寸/SHA256、
42个变更/新增文件的1MiB上限和git diff --check通过，无依赖或设计系统改动。


### 2026-11-17：M15-22 提交收口

维护者要求提交。本次将默认工作流目录持久化、依赖优先的重启恢复、能力三态提示、
对应测试和文档证据作为同一增量本地提交，不推送。以上“尚未提交”为验收时状态。
提交前复核本人身份、工作树/差异/暂存区和既有成功矩阵；本轮仅补提交记录，不重复
运行未改变的功能测试或模型请求。M15-22 保持 Linux 限定 Completed，完整 M15 仍为
In Progress，Windows/故障注入/真实桌面与在线收益的补跑边界不变。

### 2026-11-17：PR #127 全量 CI 反馈

- BUG-20261117-001：默认持久目录启用后，旧tray夹具跨场景共用目录、经验CLI仍假设
  重启清空目录；首次CI五个Linux配置均失败于这两项，原专项证据不替代全量门禁。
- 负责人：Mirage维护者；修正范围为夹具路径隔离及CLI显式验证恢复、旧Run不复活后
  再删除源夹具并导入候选。生产默认值/重验和循环门禁保持。
- 本轮适用CI门禁重新进入验证中；不以历史M15-22限定Completed标记当前PR可合并。
  [失败与复验记录](../compatibility/workflow-catalog-persistence-20261117.md)保留原失败。

本机修正回归：Debug/ASAN/UBSAN/TSAN各6/6、0skip，格式及差异检查通过；原产品
契约未改。修正提交后继续跟进[PR #127](https://github.com/Linductor-alkaid/mirage/pull/127)
完整CI，不以重试旧提交替代修复；前置依赖升级在PR #126独立评审。


### 2026-11-19：M15-24 复用 Mira 会话召回与经验写入

Ubuntu 24.04.5 x86-64、GCC 13.3、CMake 3.28.3，Mira pin `39db9bc`。现有服务模型
任务内调用 Mira ConversationSegmentation、InMemoryContextIndex 和 Gateway 准入，
无需新增 Executor 作业。普通 Agent 在现有服务串行结算路径调用 Mira Consolidator，
沿用学习库容量、turn ID 和查询契约。

```bash
cmake --build --preset native-release -j 8 --target mirage mirage-service runtime_service_test \
  harness_desktop_tools_test native_agent_integration_test workflow_learning_store_test \
  workflow_recovery_service_test visual_memory_test visual_memory_write_test
ctest --preset native-release -j 4 \
  -R '^(runtime_service_test|native_agent_integration_test|harness_desktop_tools_test|workflow_learning_store_test|workflow_recovery_service_test|workflow_experience_cli_test|workflow_recovery_cli_test|visual_memory_test|visual_memory_write_test)$'
```

CLI/Service/测试增量构建通过，CTest 11/11（9 项测试及 2 项隔离夹具）。
服务夹具从真实持久会话加载，验证普通对话和 Agent 召回、角色边界、会话隔离、替换、
历史预算、禁止内容与不重复供给。学习存储夹具确认重复提交、关闭重开及冲突身份拒绝。
全量、Windows、真实模型、长会话质量及发布期 sanitizer 由 Mirage 维护者按目标环境补验。
常驻 MemoryAgentService 与原生角色历史前置见
[MIRA-20261119-001](../dependency_feedback/mira.md#mira-20261119-001)。

### 2026-11-19：M15-25 会话上下文动态选择

Mirage 本地工作树，Ubuntu 24.04.5 x86-64、GCC 13.3、CMake 3.28.3，Mira
`39db9bc`。复用现有 Runtime Service 的 Executor 任务和 Mira 请求准入。在正常
`session.chat` 路径验证普通对话、桌面 Agent、从磁盘加载历史、切换中文主题卸载旧内容、
回到原主题重新召回、短追问保留前一轮、强相关项优先、当前输入保护、内容门禁、替换
已结算轮和会话隔离。桌面工具测试覆盖既有请求往返。

```bash
cmake --build --preset native-release -j 8 --target mirage mirage-service runtime_service_test \
  harness_desktop_tools_test conversation_budget_test mira_host_test workflow_learning_store_test
ctest --preset native-release -j 4 \
  -R '^(runtime_service_test|harness_desktop_tools_test|conversation_budget_test|mira_host_test|workflow_learning_store_test)$' \
  --output-on-failure
```

CLI、Service 和测试构建通过，CTest 7/7（含 2 个隔离夹具）。该阶段索引覆盖同会话最近
40 个已结算轮次。M15-29k7 后使用 Mira 公共词法能力。跨会话长期记忆、真实模型质量、
Windows 运行及发版 sanitizer 由 Mirage 维护者在授权作用域与目标环境就绪后补验。

### 2026-11-19：M15-26 同步 Mira master 并消费宿主契约

Mira `a70f10a4ad5e9b4b0b83bfb6f6cba356b31214c6` 是
[PR #132](https://github.com/Linductor-alkaid/mira/pull/132) 的合并提交。PR 与分支
CI 共 24/24；核对合并与通过 CI 的提交代码树一致。Mirage gitlink 和依赖锁同步，
kairo/mbedtls 等嵌套 pin 保留。工作树基于 `feat/temporal-motion-selection`。

Ubuntu 24.04.5 x86-64、GCC 13.3、libpng 1.6.43，`native-release` 验证通过。
普通对话和桌面 Agent 的过去回答以前置原生 Assistant 角色装配；动态中英文召回、
相关性预算、工具往返和会话隔离仍通过。恢复在 Host 与 Local IPC 中验证连续
attempt_id、超时再试、预算拒绝、provider 异常与取消。IPC golden v29 保留旧响应。
视觉持久夹具启用新目录/事件限制，覆盖目录耗尽、日志写前拒绝、重开核对与墓碑；
未发布事件不会推进 SQLite。CLI、Service、Native 和 Tray 构建通过。

```bash
cmake --preset native-release -DMIRAGE_FETCH_DEPENDENCIES=OFF -DMIRAGE_WITH_MIRA_PNG=ON
cmake --build --preset native-release -j 10 --target mirage mirage-service mirage-native mirage-tray \
  runtime_service_test workflow_recovery_host_test workflow_recovery_service_test ipc_protocol_test \
  ipc_protocol_golden_test desktop_image_supply_test visual_memory_test visual_memory_write_test \
  mira_memory_capacity_contract_test mira_recovery_contract_test conversation_budget_test \
  harness_desktop_tools_test workflow_learning_host_test workflow_learning_store_test native_workflow_model_test
ctest --preset native-release -j 5 \
  -R '^(runtime_service_test|workflow_recovery_host_test|workflow_recovery_service_test|workflow_recovery_cli_test|ipc_protocol_test|ipc_protocol_golden_test|desktop_image_supply_test|desktop_png_decode_check|visual_memory_test|visual_memory_write_test|mira_memory_capacity_contract_test|mira_recovery_contract_test|conversation_budget_test|harness_desktop_tools_test|workflow_learning_host_test|workflow_learning_store_test|native_workflow_model_test)$' \
  --output-on-failure
```

定向 CTest **19/19**（17 项测试和 2 个隔离夹具）。格式、公共头边界检查和 GCC
`-Wuseless-cast -Werror` 消费头编译通过。独立 PNG 检查核对像素/Alpha/CRC，
Linux DEB 生成后 `dpkg-deb -f` 确认包含 `libpng16-16t64`。
关闭 libpng 的兼容路径通过 Linux 语法编译。Windows 实跑、Windows PNG 打包替换、
真实模型、全量 Mirage 和发版 sanitizer 由维护者在对应平台与发版门禁补验。
长期 MemoryAgent owner、跨存储共享引用回收及具备可信实参/验证证据的普通轨迹
仍由既有反馈项跟踪。

### 2026-12-15：M15-27 统一 Mirage 对话入口

按 [DEC-159](../decisions/DEC-159-unified-conversation.md) 升级本地 Mira。删除 `agent` 字段及
分离的模型调用接口，桌面授权独立传递，桌面任务继续接受取消和动作验证。取消草稿和对话正文
单独的 16 KiB 门槛。按模型窗口选取会话历史，去掉只能召回两段的限制。预览、索引和存储仍有预算。

Linux `native-release` 全量 CTest 149/149 通过。开启依赖校验，使用私有 HOME / XDG，隐藏真实桌面。构建缓存原指向已失效的
Openbox 路径，临时解包 Ubuntu 3.6.1 测试程序及依赖，私有 Xvfb 窗口切换 115 项检查通过。

```sh
python3 -B tests/manual/unified_conversation_acceptance.py build/native-release/apps/mirage-service
```

隔离的真实服务和回环模型通过。切换权限和服务重启后同会话可见项目代号，另一会话未收到代号。
三种权限在 128000 窗口均一次发送 70006 字节，在 32000 窗口均读完 300015 字节中文，19 页
拼接等于原文。辅助请求无工具，末次工具集合与短消息一致，中间笔记未出现在可见 parts 中。
再次启动服务可取回原文。以上验证了请求内容与存储，不衡量真实模型的记忆质量。

Mirage 维护者在取得目标平台、授权桌面和测试模型后补跑 Windows、真实模型与真实桌面验收。
跨用户鉴权、主动投递和社会记忆待 Mira 与 Mirage 维护者接通托管身份、渠道和原生工具生命周期后验证。

2026-12-16，M15-29k3 的 `managed_desktop_tools_test` 在 Linux Debug 通过。桌面工具连续两轮收到同一个非空内部会话和不同任务，重复投递未重建目录，撤权后读工具不可用。依赖见[升级审计](../supply-chain/mira-unified-conversation-20261215.md)。生产收件另行迁移。

2026-12-16，M15-29k4，Linux Debug 私有 X11 下 `runtime_service_test`、`harness_desktop_tools_test`、`managed_desktop_tools_test` 与隔离夹具 5/5 通过。已恢复历史可主动提交全新任务，产品关闭不再销毁运行时会话。全量和 IPC 默认历史联验随下一项进行。

2026-12-16，M15-29k5，Linux Debug 私有 X11、D-Bus 和目录下全量 144/144 通过，格式和公共头检查通过。`unified_conversation_acceptance.py` 使用真实服务和回环模型，省略历史 ID 即可首次发送、查回执、查历史和取消。重启后默认历史与原回执一致，重投未增加模型调用，其他历史看不到默认历史的测试标记。另在临时副本模拟无标记的旧数据，验证旧历史保持可读且不自动选用、模型等待中取消和双标记拒绝启动。测试首次查找旧数据遗漏 XDG 下的 `mirage` 子目录，修正后整套通过。三档权限各 19 页、201 轮保留与删除、真实托盘窗口激活和启动器同轮 MCP 与桌面工具均通过。

M15-29k 继续跟踪受管持久收件、记忆、承诺与关闭。生产仍由已接纳的 worker 调用 `execute_turn`。Mirage 维护者待 Windows 设备、真实桌面授权和第三方测试凭据就绪后补验对应平台和服务。本次未修改原生窗口，未复跑 Release 原生窗口测试。

2026-12-16，M15-29k6，Mira `fa2e520` 在初始化时绑定桌面执行环境。聊天与显式任务提交只传目标，工作流和执行记录使用 Mira 返回的身份。依赖锁与嵌套依赖离线校验通过。Linux Debug 私有目录、D-Bus 和 X11 下全量 144/144 通过，含工作流、取消与停机，格式检查通过，68 个公共头无新增违规。

`mcp_launcher_acceptance.py --tray` 省略历史 ID，在同一轮调用获准的 `remote_read`、`desktop_vision_content` 和 `desktop_window_list`，纯聊天未调用工具。`unified_desktop_acceptance.py` 三档权限和窗口激活通过。`unified_conversation_acceptance.py` 使用真实服务与回环模型，复验各档 19 页、旧历史隔离、在途取消、双默认标记拒绝、201 轮回执淘汰、重启、重投与删除。原生窗口仍可创建产品历史以分隔展示和授权。生产收件、记忆与承诺调度仍由 M15-29k 跟踪。本步未改前端，未复跑 Release。Mirage 维护者在目标设备、授权桌面及测试账户就绪后补验 Windows、真实发送与第三方云服务。

2026-12-16，M15-29k7。Mira `6b21d7a` 在 `execute_turn` 选择当前授权日志的问答。删除宿主最近 40 轮截取、中文投影及供应器。Linux Debug 私有 X11 与 D-Bus 下局部 5/5 通过。`runtime_service_test` 验证插入 50 轮后中英文召回、角色、内容门禁、紧预算和其他日志隔离。真实服务与回环模型在 201 轮后重启，正确区分第 4 轮、第 1 轮已淘汰记录和第 5 轮其他话题。三档权限的长输入各 19 页完整。离线依赖锁、格式和公共头边界检查通过。全量另记。

2026-12-16，M15-29k7 联验。Linux Debug 隔离全量 144/144 通过。`unified_conversation_acceptance.py` 分别覆盖指定历史和默认入口，各完成 201 轮后重启，核对早期中文召回、回执淘汰与删除。默认入口的提交、追问、历史和回执查询均省略 ID，仅删除时读取产品历史 ID。`mcp_launcher_acceptance.py --tray` 通过。桌面脚本首次未找到 Openbox，加入隔离环境中的可执行目录后，`unified_desktop_acceptance.py` 三档授权与激活通过。修复反馈台账的旧模型适配链接，变更文档链接和 IPC 示例通过。限 Linux 隔离桌面和回环模型。Windows、授权真实桌面与云模型由 Mirage 维护者在对应平台和测试账号就绪后补验。

2026-12-16，M15-29l 锁定 Mira `9ef1e9b`，离线核对嵌套依赖通过。Linux Debug 隔离部署、服务、HTTP 与 stdio 启动器、离线审批共 5/5 通过。私有 X11 的 `mcp_launcher_acceptance.py --tray --stdio` 通过，验证含空格路径、缺失许可、混用 HTTP、签名拒绝、纯聊天隔离、同轮本地 MCP 与桌面工具及关停。使用回环模型和本地测试进程。Mirage 维护者待目标平台、测试账户与授权就绪后补验 Windows 和生产第三方服务。

2026-12-16，M15-29m 锁定 Mira `1f6dd59`，离线核对依赖锁和嵌套依赖通过。Linux Debug 部署专项 5/5，私有目录、X11 与 D-Bus 全量 145/145，格式和公共头检查通过。`mcp_launcher_acceptance.py --tray` 与 `--tray --stdio` 均通过。HTTP 监听收到清单变化后，同一历史的下一轮不再提供远端工具，桌面窗口工具仍可用。无托盘启动时，提前结束的 SSE 回复通过一次 GET 取回，服务只收到一次工具调用。使用回环模型和本地 MCP 测试服务。Mirage 维护者在目标设备、授权及凭据就绪后补验 Windows 和第三方生产服务。

2026-12-16，M15-29k8 复用指定历史 HTTP 服务的在途测试，新增默认输入的 `mcp_stdio_recovery_acceptance`。发送、重投、回执和历史查询全程省略历史 ID。真实服务正常关停后查到取消经验且回收子进程，强制退出后恢复原失败回执并提示核实。两个场景分别只有一次工具派发。强制退出场景由测试进程回收收到 EOF 后退出的本地程序，不能据此保证任意程序都会停止。Linux Debug 部署专项 6/6，新增测试连续三次通过，私有目录、X11 和 D-Bus 全量 146/146，格式、公共头、文档链接和 IPC 示例通过。使用回环模型与本地夹具。M15-29k 的生产持久收件迁移仍开放，Windows 和第三方服务由 Mirage 维护者待目标平台、授权及凭据就绪后补验。

2026-12-16，M15-29k9 锁定 Mira `61e77f8`。受管 `receive` 集成测试用相同消息 ID 请求不同文件，确认冲突后重投原文仅访问一次文件、观察一次桌面。真实 IPC 的 HTTP 和 stdio 在途与重启场景均拒绝正文变化，保留原回执且只调用一次。生产服务仍使用产品收件账本和 `execute_turn`，持久收件迁移留在 M15-29k。Linux Debug 专项 7/7，私有 HOME、X11、Openbox、D-Bus 全量 146/146，格式、公共头和离线依赖检查通过。Windows、真实模型和第三方生产服务由 Mirage 维护者在目标环境、授权与凭据就绪后补验。

2026-12-16，M15-29n。旧版重复构造的原子 ID 和摘要不一致，新增测试复现。改为 `mirage.workflow` 宿主模块后相同清单重建保持身份，平台权限随绑定实时判断。Linux Debug 专项 6/6，覆盖操作去重、语义与视觉回执、取消和授权。私有桌面、D-Bus 和 HOME 全量 146/146，包含工作流组合发布、恢复、应用交接，格式、公共头、文档链接与 IPC 示例通过。Windows 与其他桌面后端由 Mirage 维护者待目标环境就绪时补验。

2026-12-16，M15-29o。Linux Debug 部署专项 7/7，私有 HOME、X11、Openbox 和 D-Bus 全量 146/146，格式、公共头、文档链接和 IPC 示例通过。真实服务和托盘分别通过 HTTP 与 stdio 发布并执行严格工作流。HTTP 观察到聊天与工作流各调用一次，撤销后两个目录同步隐藏。无托盘通配会话授权未进入工作流。另验独立名单、无效配置、实参拒绝、撤权后的旧提案、危险操作过滤、冒名及隐藏名称冲突。使用回环模型和本地工具夹具。Windows、真实模型及第三方生产服务由 Mirage 维护者在目标平台、授权及凭据就绪后补验。

2026-12-16，M15-29k10。Mira `a494317` 通过离线依赖校验。Linux Debug 私有目录、X11 和 D-Bus 专项 11/11，涵盖原生服务、持久化、授权投影、回环 HTTP、stdio、重启及离线审批。占用临时文件拒绝新消息和末轮替换，不推进序号。按消息 ID 在文件替换后注入目录同步失败，原回执可查，重投只返回该失败轮次，磁盘可见同一终态，模型调用未增加。仅按目录注入会误中上一轮结算，已改为核对目标消息。关闭和在途取消覆盖真实 IPC。Windows、第三方服务和生产模型由 Mirage 维护者在目标环境、授权及凭据到位后补验。

2026-12-16，M15-29k10 `a753207` 补验 Linux Debug 私有桌面全量 146/146。M15-29k11 在该提交复现同一次成功调用的 `task_id` 与 `turn_id` 不一致。改用 Mira 根任务 ID 后，真实 HTTP、stdio 工具的成功经验与重启后取消经验均能对照原回执。旧历史夹具在重启后查询、原文重投均保留独立的旧 ID。专项 11/11，私有 X11、D-Bus 和用户目录全量 146/146，格式、公共头、文档链接和 IPC 示例通过。`unified_conversation_acceptance.py` 三档均逐字还原 19 页，在途取消、201 轮淘汰、中文召回、重启及删除通过。使用回环模型及测试工具。Windows、真实模型和第三方 MCP 由 Mirage 维护者待目标设备、授权和凭据就绪后补验。

2026-12-16，M15-29k12。`queued_dialog_test` 用 kairo 未满足的任务依赖固定排队状态，连续 10 次通过。主动取消、关闭历史和服务退出均令 Mira 根任务进入 Cancelled，未执行驱动，已回滚任务保持 Failed。磁盘重读保留两条原消息和取消回执，已关闭的记录没有重建。Linux Debug 隔离专项 12/12，私有 X11、D-Bus 和用户目录全量 147/147，格式、公共头、文档链接及 IPC 示例通过。排队注入使用服务内部测试，运行中的取消覆盖真实服务 IPC。Windows、真实模型和第三方 MCP 由 Mirage 维护者在目标平台、授权和凭据就绪后补验。

2026-12-16，M15-29k13。升级 Mira `2666853`，Linux Debug 私有目录和桌面专项 12/12 通过。HTTP、stdio 在途及重启后核对原回执，改动正文、权限或替换目标均拒绝，原消息未重复调用工具。服务集成另验推理选项冲突。三档各 19 页、两种历史各 201 轮、淘汰、重启召回、删除和跨历史隔离通过。离线依赖、文档链接和 IPC 示例通过。Windows 和外部模型、第三方工具由 Mirage 维护者在目标设备和授权凭据就绪后补验。

2026-12-16，M15-29k13 补验。`7a77592` 在 Linux Debug 私有 X11、D-Bus 与用户目录全量 147/147 通过，格式和公共头检查通过。

2026-12-16，M15-29k14 初验。旧版 `native_agent_integration_test` 加入故障注入后复现两次错误成功和一次过早可见。新接线下，实际 `wait` 工具调用后阻止临时文件创建或在文件替换后暂停并拒绝目录同步，保存期间仍能读到进行中的历史，失败后可核对原回执且模型调用未增加。Linux Debug 隔离专项 12/12 通过。`unified_conversation_acceptance.py` 用实际服务和回环模型读取临时文件，确认收到回复后立即强制结束服务。重启关闭工具后，原回复、回执及重投一致。三档各 19 页、两种历史各 201 轮、取消、淘汰、重启召回及删除通过。

2026-12-16，M15-29k14 终验。Linux Debug 私有 X11、D-Bus 和用户目录全量 147/147 通过，格式、公共头、文档链接与 IPC 示例检查通过。此次使用回环模型和实际本地工具。Windows、真实模型及第三方 MCP 由 Mirage 维护者在目标环境和授权凭据就绪后补验。

2026-12-16，M15-29k15。Linux Debug 私有桌面 `managed_desktop_tools_test` 通过。真实读取临时文件后，脚本模型调用 `decide_follow_up` 接受一次性承诺。撤权后重开同一数据目录，重投复用投递 ID 和承诺，后续请求含会话记忆与一个待履约目标。共三轮、一读、三次交付。范围限受管集成，生产 IPC 和实际到期履约待接线验证。

2026-12-16，M15-29k16。旧版在目录同步暂停时错误受理取消。修复后同期查询仍能读到原回执和 `pending` 历史，取消返回 `invalid_state`，执行中与排队中取消正常。Linux Debug 隔离专项 12/12 通过。

2026-12-16，M15-29k17。`managed_desktop_tools_test` 实际到期与投递专项连续 5 次通过。文件读取后在原回复交付时撤权，到期时只见 `deliver_follow_up`，按原用户、渠道与目的地交付一次，投递 ID 独立，未再次装配目录或读取文件。验收到跟进送达和关闭，未断言后续扫描的目标核销。M15-29k15 至 k17 在 Linux Debug 私有 X11、D-Bus 与用户目录全量 147/147 通过，格式、公共头、文档链接及 IPC 示例通过。生产 IPC 的长期记忆与承诺待 M15-29k 接线，Windows、真实模型及第三方 MCP 由 Mirage 维护者在目标环境与授权凭据就绪后补验。

2026-12-16，M15-29k18。`unified_conversation_acceptance.py` 在旧版中遗漏长消息中段的项目编号。升级至 Mira `1fdc125` 后，Linux Debug 私有目录和回环模型联验通过。真实服务读取文件并发出终态后被 SIGKILL，撤权重启后重投命中原回执。原历史追问召回编号，另一历史未召回，两次追问各一次模型请求，均无工具、文件原始载荷或整段填充内容。三档各 19 页、取消及两种历史淘汰用例通过。隔离专项 12/12 通过。

2026-12-16，M15-29k19。`managed_desktop_tools_test` 在 Linux Debug 私有桌面连续 5 次通过。脚本模型以受管入口调用文件工具并建立承诺，撤权后只发送一次。跨三个扫描周期检查重复投递，关闭时核对一次履约。目标库为独占资源，关闭受管入口后按原用户和承诺 ID 读取，确认 `Fulfilled` 和非空证据。释放读者并重开后重投复用原回执，普通追问可见履约时间和待办为零，累计只读一次。M15-29k18、k19 全量 147/147、格式、公共头与文档通过。生产 IPC 的长期记忆与承诺接线仍在 M15-29k。Windows、真实模型和第三方 MCP 由 Mirage 维护者在目标设备和授权凭据就绪后补验。

2026-12-16，M15-29k20。Mira `3d28abe`，Linux Debug 私有桌面专项 12/12，新增 MCP 来源核对后专项 5/5，全量 147/147。文件读取后强制退出，核对原始结算 ID 和时间，再在私有夹具调整记录时间，撤权重启后正确显示一次历史时间。两组 201 轮试验未改磁盘内容，较早轮次诊断已被裁剪，原结算 ID 和记录时间跨重启保持不变。HTTP 成功、HTTP 和 stdio 取消记录与工作流经验一致，执行中强制退出没有伪造结算。离线锁、公共头、格式、文档和 IPC 示例通过。生产长期记忆、承诺仍由 M15-29k 跟踪。Windows、真实模型与第三方 MCP 待 Mirage 维护者取得目标环境和授权凭据后补验。

2026-12-16，M15-29k21。旧版在 stdio 强退后缺少核实提示。Mira `da36407` 在 Linux Debug 私有桌面专项 12/12、全量 147/147 通过。HTTP 和 stdio 中断后重启，原消息重投仅取回回执，另一条新消息追问时能看到核实提示，未注入旧工具响应。独立 IPC 恢复、离线锁、公共头、格式、文档和 IPC 示例通过。Windows、真实模型和第三方 MCP 待 Mirage 维护者取得环境及授权凭据后补验。

2026-12-16，M15-29k22。Mira `71ffc4b` 在 Linux Debug 私有桌面专项 13/13、MCP 复验 5/5、全量 147/147 通过。独立 IPC 在文件读取、强退、撤权和重启后只对原历史返回调用次数和执行状态。HTTP 重复问答仅取最新来源，HTTP 和 stdio 在途强退不生成虚假结算，取消按已记录次数处理。来源冲突、不同历史和旧独立 ID 均未投影。离线锁、格式、公共头、文档和 IPC 样例通过。验证使用受控工具和回环模型。Windows、生产模型及第三方 MCP 由两仓维护者在环境与授权凭据就绪后补验。

2026-12-16，M15-29k23。`a5702bb` 的默认历史执行 `printf` 后，另一只读历史凭原引用能读到测试内容。初版强制 UUID 使 `deployment_tools_test` 的非 UUID 授权失败，改用完整历史键摘要。Linux Debug 隔离专项 15/15，原全量 147/147，新增 `tool_history_acceptance` 1/1，独立 IPC、格式、公共头、文档和样例通过。跨历史只返回 `output_expired`，原历史仍能续读。一份历史用完 16 字节测试额度后，另一历史仍可执行，更改执行会话无法重置原额度。Windows 未提供该 Linux 命令工具。真实模型与第三方 MCP 由两仓维护者在环境和授权凭据就绪后补验。

2026-12-16，M15-29k24。Mira `71ffc4b`，Linux Debug 私有桌面专项 18/18。首次全量与重链接重叠，三个测试无法正常启动，托盘通知超时。构建完成后重新运行全量 148/148 通过。独立 IPC 保留同一历史和学习库，更换本地档案后查询不到原工具经验，追问也未带入该记录。损坏档案拒绝启动，恢复原档案后可以再次查询。另验旧版记录的来源核对、无主体拒绝、格式、公共头、文档及 IPC 示例。本地档案限单用户，生产长期记忆和到期承诺仍由 M15-29k 跟踪。Windows、生产模型及第三方 MCP 由两仓维护者待目标环境与授权凭据就绪后补验。

2026-12-16，M15-29k25。升级 Mira 至 `9b51137`。Linux Debug 私有桌面专项 18/18，全量 148/148，独立 IPC 三档各 19 页、跨历史输出隔离、切换档案、撤权重启、两组 201 轮与中文追问通过。离线锁、格式、公共头、文档和两份 IPC 示例通过。此步仅验证依赖升级，生产记忆和到期承诺仍在 M15-29k。Windows、生产模型和第三方 MCP 由两仓维护者在目标环境和授权凭据就绪后补验。

2026-12-16，M15-29k26。Mira `e1e5336` 在 Linux Debug 私有桌面专项 19/19、全量 149/149 通过。`tool_preferences_acceptance` 用私有 SQLite、测试夹具预置偏好和回环模型验证，人工确认记录在文件工具前后各准入一次，撤权重启后在两份获准历史各一次，恢复原档案后一次。累计使用回执 5 次，未确认记录 0 次，重投未追加。换档案看不到原偏好，档案损坏拒绝启动。独立 IPC 三档各 19 页、跨历史输出隔离、撤权重启、切换档案、两组 201 轮和中文追问通过。离线锁、公共头、格式、文档和两份 IPC 示例通过。生产入口只读召回，确认写入、遗忘和到期承诺仍由 M15-29k 跟踪。Windows、生产模型和第三方 MCP 由两仓维护者在环境及授权凭据就绪后补验。

2026-12-16，M15-29k27。Mira `e1e5336` 拒绝将文件引文作为偏好后，历史回放仍把审计参数中的引文送回了模型。升级到 `ff239aa` 后，脚本模型读取临时文件，先提交文件引文遭拒，再用当前发言者原话写入一条推断偏好。撤权并关闭重开后，重投复用回执且无新增诊断，按需召回只见当前发言者的 advisory/inferred/unverified 偏好，最终请求不含文件引文。共两项任务、六次推理、一次文件读取、两次回复。Linux Debug 私有桌面专项 1/1、全量 149/149 通过。独立 IPC 三档各 19 页、跨历史隔离、撤权重启、两组 201 轮与中文追问通过。离线锁、格式、公共头、文档链接及两份 IPC 示例通过。画像试验覆盖受管入口 `open/receive`，生产 IPC `execute_turn` 的画像写入、遗忘和到期承诺仍在 M15-29k。Windows、生产模型与第三方 MCP 由两仓维护者待目标环境和授权凭据就绪后补验。

2026-12-16，M15-29k28。Mira `ff239aa`，Linux Debug 首次专项的两个服务用例缺少来源字段，构建与编辑重叠，核实旧模型层目标文件未引用新函数。重新构建后私有桌面专项 19/19、全量 149/149、独立 IPC、格式、公共头、文档与两份 IPC 示例通过。临时档案中仅替换原输入事件 ID，重启后仍见获准的原问答，工具执行经验被拒绝。HTTP 成功及 HTTP、stdio 取消保留输入和结算来源，在途和强退未结算不生成来源。两组 201 轮在诊断裁剪后保留来源，删除历史后来源随轮次移除。三档各 19 页、撤权重启、档案切换与中文追问通过。生产画像写入、遗忘控制与到期承诺仍在 M15-29k。Windows、生产模型和第三方 MCP 由两仓维护者在目标环境和授权凭据就绪后补验。

2026-12-16，M15-29k29。跟随 Mira `1cbcbd7`。Linux Debug 私有桌面专项 19/19 通过。7 个原生保留名和别名在建目录时拒绝，4 个未授权冲突成员在离线签名前拒绝。真实服务回环模型、临时 Ed25519 密钥、HTTP 与 stdio、托盘和 Workflow 独立授权回归通过。全量随下一项联验。Windows、生产模型和第三方服务由 Mirage 维护者在目标设备和授权凭据就绪后补验。

2026-12-16，M15-29k29、k30。原生目录的两个冲突名称分处 34 个工具的首尾，修复前同时授权未被拒绝。修复后专项 6/6，分别授权各 33 项，Workflow 可使用全部 34 项。新增回环 HTTP 分页和临时 Ed25519 签名用例后复验 2/2。对话授权冲突拒绝启动，Workflow 独立授权成功，两个场景均无工具调用。Linux Debug 私有桌面全量 149/149，格式、公共头、文档与两份 IPC 示例通过。生产画像写入、遗忘控制与到期承诺仍在 M15-29k。Windows、生产模型和第三方 MCP 由两仓维护者待目标设备与授权凭据就绪后补验。

2026-12-16，M15-29k31。修复前 Workflow 学习接口可以读取、删除已有的工具经验并接受用户范围查询。改为单一授权范围后，跨域查询、写入、压缩和删除均被拒绝，原任务记录仍可召回。离线注入旧数据需释放夹具数据库句柄并沿用容量配置，修正后 Linux Debug 存储专项含夹具 3/3，私有桌面专项 19/19 通过。全量随下一步联验。Windows、生产模型和第三方 MCP 由两仓维护者待目标设备和授权凭据就绪后补验。

2026-12-16，M15-29k32。Linux Debug 存储、协议、服务、偏好含夹具 6/6，私有桌面全量 149/149、格式、公共头、文档链接及 IPC 示例检查通过。独立服务 IPC 验证三档各 19 页、重启追问、两组 201 轮及隔离。文件读取期间清除被拒，空闲时确认清除后强退重启，两条原记录均不存在。聊天仍可读，按原轮次查询 `workflow.learning.experience` 保留一次工具调用。跨档案复用拒绝，原档案重放回执后新记录仍可召回。生产 SocialObject 写入与遗忘、到期承诺仍在 M15-29k。Windows、生产模型和第三方 MCP 由两仓维护者待目标设备与授权凭据就绪后补验。

2026-12-16，M15-29k33 和 k34。沿用 `7fb9e5d` 的授权投影并升级到 Mira `1ea2261`。Linux Debug 私有 X11、D-Bus 和临时档案专项 10/10。首次全量发现原生集成和四个 MCP 测试将 `chat_only` 等同于零工具，改为核对完整的社交工具集合。原生复验 3/3、MCP 复验 5/5、全量复验 149/149。独立服务回环验收通过，三档权限各 19 页还原输入。偏好验收覆盖重启换历史、换档案、原文不匹配、诊断脱敏、读取期间拒绝清除、User 清除范围及永久禁用后重启。离线依赖、公共头和格式通过。使用 Mira 全仓文档脚本检查 Mirage 时存在历史链接和代码片段误报，本项单独检查变更文档。Windows 和真实模型由维护者在具备对应 runner 和凭据后补验。

2026-12-16，M15-29k35。Linux Debug 离线依赖校验、私有桌面专项 17/17、全量 149/149、格式与公共头检查通过。独立服务回环模型核对三档权限与大输入各 19 页后的实际工具名称和提示，验证工作区权限及停用社交目录后的空集合。动态发现由 Mira 的逐请求投影决定。Windows 和真实模型由维护者在目标 runner 与凭据就绪后补验。

2026-12-16，M15-29k36 初验。Linux Debug 离线锁核对通过。独立服务回环模型验证失败保存后目标库为空、重投回执、重启到期、前台轮次与主动投递交错、上下文用量和履约召回。完整统一会话脚本通过。首次到期实测发现档案身份没有任务接纳授权，已在专用路由补齐并复验。继续验证空档案和全量回归。

2026-12-16，M15-29k36。`8f7e616` 在私有 X11 桌面通过工具、MCP、审批、IPC 和存储专项 18/18。随后将首次调度延后到默认消息成功保存后，避免空档案启动留下孤立目录。重启仍会立即恢复已有的持久历史。`tool_follow_up_acceptance` 和 `tool_preferences_acceptance` 2/2 通过，已核对首次空启动退出后没有调度目录。

2026-12-16，M15-29k36 桌面联验。以 `4229a71` 和 Mira `3209d0b` 为基准，在 Linux x86_64、GCC 13.3、Debug 及回环模型下更新并执行以下脚本。每次使用临时用户目录、Xvfb 和独立 D-Bus 会话。桌面脚本使用 Openbox 和合成窗口。

```bash
python3 -B tests/manual/unified_desktop_acceptance.py build/debug/apps/tray/mirage-tray
python3 -B tests/manual/mcp_launcher_acceptance.py build/debug/apps/mirage --tray
python3 -B tests/manual/mcp_launcher_acceptance.py build/debug/apps/mirage --tray --stdio
```

三次均通过。指定的其他历史在三档授权下均有六个社交工具，均无 `decide_follow_up`。只读桌面工具符合白名单，默认权限下切换焦点并验证了目标窗口。托盘默认入口在 HTTP 与 stdio 部署下均能调用已审核 MCP 工具，切换到 `chat_only` 后只保留社交工具和 `decide_follow_up`。

### M15-29k36 与持久会话验收（2026-12-16）

Linux x86_64、GCC 13.3、Debug，Mira `3209d0b`、Mirage `4229a71` 及测试 `14a2fad`。在临时 HOME、XDG 目录、私有 X11、Openbox 与 D-Bus 下使用回环模型和本地 MCP 夹具。以下命令分别核对离线依赖、构建、全量测试、公共头边界与格式。独立服务脚本自行隔离状态。

```bash
cmake -S . -B build/debug -DMIRAGE_FETCH_DEPENDENCIES=OFF -DMIRAGE_VERIFY_DEPENDENCIES=ON
cmake --build build/debug -j6
ctest --test-dir build/debug -j4 --output-on-failure
cmake --build build/debug --target mirage-boundary-check mirage-format-check
python3 -B tests/manual/unified_conversation_acceptance.py build/debug/apps/mirage-service
```

首次全量 150/150 通过。更新桌面脚本后复跑 149/150，`portal_screen_fixture` 在 `cast_failed` 分支未收到预期的 `portal_failed`，原断言未打印实际错误码。工具和 MCP 验收均通过。新建隔离环境后全量 150/150，`ctest --test-dir build/debug -R '^portal_screen_fixture$' --repeat until-fail:3 --output-on-failure` 连续三次通过。原因未确定，Mirage 维护者在再次出现时采集实际错误码与阶段信息。

`tool_follow_up_acceptance` 覆盖空档案启动、保存失败后零承诺、重投、重启、主动提醒与前台输入交错、履约召回与其他历史隔离。独立服务脚本验证三档权限各 19 页长输入、工具回执和历史隔离。离线依赖、公共头、格式、变更文档链接和两份 IPC 示例通过。

[部署说明](../examples/deployment-tools.md#默认历史中的跟进) 记录默认历史路由及删除行为。产品日志与目标库之间的中断仍需对账，见 Mira M37-08。Windows、真实模型和第三方 MCP 由两仓维护者待目标设备、授权服务及测试凭据就绪后补验。未操作用户桌面或真实档案，未执行远端 CI 或发布。

2026-12-17，M15-29k36 复验。更新至 Mira `4044302` 后，离线依赖核对和 Linux Debug 构建通过。在临时 HOME、XDG 目录、Xvfb 和 D-Bus 中执行 `ctest --test-dir build/debug --output-on-failure -R '^(managed_desktop_tools_test|tool_(history|preferences|follow_up)_acceptance|deployment_tools_test|mcp_.*)$'` 通过 10/10。远端矩阵以 PR #129 更新依赖后的 CI 为准。
