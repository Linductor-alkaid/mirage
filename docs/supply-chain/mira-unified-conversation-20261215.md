# Mira 统一会话升级审计（2026-12-15）

M15-27 / [DEC-159](../decisions/DEC-159-unified-conversation.md)。从 M15-26 的 `a70f10a` 工作树
切换到 [Mira PR #134](https://github.com/Linductor-alkaid/mira/pull/134) 的已推送提交，完整修订以 `dependencies.lock.json` 的 Mira 条目为准。
公开接口变更涉及请求识别、对话终态和长文处理。继续链接 `Mira::core` 和现有 kairo，无新增依赖、
凭据或许可变化。M15-28 的嵌套 Mirador 锁定及验证见 [DEC-160](../decisions/DEC-160-agent-perception.md)。回退需要配套恢复两端接口与锁文件。
Linux 构建、依赖校验与验收范围见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 生产单轮执行

M15-29j 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `187176b` 切换为 `1c48e1d`。核对依赖反馈台账和两次修订间的变更，未新增第三方来源、许可证、嵌套依赖或凭据。集成层私有链接既有的 `Mira::memory_host`，复用 `ManagedConversation` 的工具投影和单轮执行。Messages 流错误新增专用码，回退时需要同时恢复旧的宿主恢复逻辑和依赖锁。离线配置和 Linux 验收见 [M15-29](../plans/m15-supervised-rpa-experience.md)。该修订目前在本地，远端构建前须先发布 Mira 提交。

## 2026-12-16 受管会话归属

M15-29k3 从 `1c48e1d` 升级到 `bb18c43`。受管入口按认证路由恢复内部身份，桌面工具从当轮上下文读取会话和任务。依赖来源、许可证、嵌套锁和凭据范围不变。回退时同步恢复 gitlink、锁和桌面集成夹具。当前引用本地提交，远端构建前须先发布 Mira 修订。验证见 [M15-29k3](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 单环境任务接纳

M15-29k6 由 `bb18c43` 升级到 `fa2e520`。核对变更，`Mira::core` 增加绑定桌面环境的初始化和无会话参数的任务接纳。无依赖来源、嵌套依赖、许可、凭据或链接目标变更。回退需同步恢复桌面启动和提交接线、gitlink 及锁文件。本地提交须先发布 Mira 再进行远端构建。验证见 [M15-29k6](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 受管轮次和历史检索

M15-29k7 从 `fa2e520` 升级到 `6b21d7a`。核对专用协调器归档、记忆绑定回收、Gateway 只读配置和 `execute_turn` 已授权历史。无新依赖、许可、凭据、网络或链接目标变更。离线锁与嵌套依赖校验通过。回退需同步恢复历史适配、gitlink 和锁。远端构建前需发布 Mira 修订。验证见 [M15-29k7](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 本地进程 MCP

M15-29l 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `6b21d7a` 切换到 `9ef1e9b`。核对 Mira 反馈台账、公开头及嵌套锁，离线依赖验证通过。继续链接既有 `Mira::net_transport`，新增 Linux 进程启动能力，只有部署者明确指定的可信程序可以启动。不新增第三方来源、凭据或许可证。回退需同步恢复锁文件、gitlink 和服务接线。当前引用本地提交，远端构建前须先发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 MCP HTTP 通知与回复续传

M15-29m 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `9ef1e9b` 切换到 `1f6dd59`。同一端点增加清单监听及断流续取 GET，沿用原有网络授权与依赖，未新增凭据、第三方来源或许可。离线锁和嵌套依赖验证通过。回退需同步恢复 gitlink、锁文件、网络 worker 配置及启动器夹具。远端构建前须先发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 受管收件正文校验

M15-29k9 从 `1f6dd59` 升级至 `61e77f8`。普通收件记录 v2 在稳定交付身份之外校验正文摘要。旧记录缺少正文证据，仅按原地址查询。未增加第三方来源、许可、授权、网络行为或嵌套依赖。离线锁和嵌套依赖验证通过。旧版无法读取 v2，回退前需保护收件数据并同步还原 gitlink 和锁文件。远端构建前须先发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 嵌入式收件顺序

M15-29k10 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `61e77f8` 升级至 `a4943178a18121954a88298a18354b83f14e63d4`。`admit_turn` 沿用 kairo 和服务现有存储，未增加第三方来源、许可、权限或嵌套依赖。离线配置已核对锁文件、gitlink 和嵌套依赖。回退时同步还原服务接线、gitlink 和锁文件。远端构建前须先发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 嵌入式消息核验

M15-29k13 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `a494317` 升级至 `2666853ddfb4db1ba293fc870a3293cf0d60d15b`。核对 `resolve_turn` 的借用范围和错误处理。沿用原存储与 `Mira::memory_host`，无新增依赖、许可、网络或权限。离线锁和嵌套依赖通过。回退时同步恢复服务接线、gitlink 和锁。远端构建前需发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 工具轮次的长问答召回

M15-29k18 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `2666853` 升级至 `1fdc125791b5900639f47cc19ffbeeaf1538fb53`。核对 Mira 在嵌入入口按问题选择历史片段的变更，沿用 `Mira::memory_host` 和原持久化格式。无新增依赖、许可、权限或网络请求。离线配置已验证 gitlink、锁和嵌套依赖。回退时同步还原 gitlink、锁及召回验收预期。远端构建前需发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 工具问答来源

M15-29k20 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `1fdc125` 升级至 `3d28abeb5ce74575a9c653a6e084ddfd4cd76ad0`。核对 `SettledConversationTurn` 的时间与结算 ID、重复来源拒绝及上下文投影。离线配置已验证 gitlink、锁和嵌套依赖。无新增依赖、许可、权限或网络请求。回退时同步恢复适配、gitlink 和锁，旧版严格读取器需使用升级前的会话备份。远端构建前需发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 中断后核实工具结果

M15-29k21 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `3d28abe` 升级至 `da36407389b9ab8f013d0b0e8149cefa2c90f822`。核对历史提示、预算和来源投影。离线配置通过，原有依赖、许可、权限和网络范围不变。回退时同步恢复 gitlink、锁及验收预期。远端构建前需发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 按结算来源读取工具经验

M15-29k22 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `da36407` 升级至 `71ffc4b14c7651e7916795738b89f1d88d9051e2`。核对受管入口的经验读取范围、去重与预算。离线配置通过，原有依赖、许可、权限和网络范围不变。回退时同步恢复经验适配、gitlink、锁及验收预期。远端构建前需发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 工具历史与受管记忆合并

M15-29k25 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `71ffc4b` 升级至 `9b51137f5825b8d7c5c91a74672a7f5d372840f2`。核对 `ManagedTurnExecution` 的记忆借用时限、Gateway 已绑定时拒绝和历史候选额度。离线配置已核对 gitlink、锁和嵌套依赖。无新增依赖、许可、权限或网络请求。回退时一并恢复 gitlink 和锁。远端构建前需发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 当前档案偏好

M15-29k26 从 `9b51137` 升级到 `e1e5336`。无关键词的自动召回只允许本人已确认的活跃偏好进入处理器。无新增第三方依赖、许可、凭据或链接目标。回退时同步撤销宿主偏好接线并恢复 gitlink 和依赖锁。远端构建前须发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 受管历史回放核对

M15-29k27 从 `e1e5336` 升级到 `ff239aa550f0099039509b0203dfaa21180f9ffc`。核对助手历史来源和实际发言，保留原事件审计。无新增依赖、许可、权限或网络访问。回退时同步恢复 gitlink 和锁，旧版受管历史可能带出工具参数。远端构建前须发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 统一目录保留名

M15-29k29 从 `ff239aa` 升级到 `1cbcbd7c246fb699396df6191c2ed3b98685bf63`。核对原生、MCP 目录和离线摘要的保留名检查。冲突成员必须在来源改名并重新审批。无新增依赖、许可、权限或网络访问。回退须同步恢复 gitlink、锁和宿主等待工具检查。远端构建前须发布 Mira 修订。验证见 [M15](../plans/m15-supervised-rpa-experience.md)。

## 2026-12-16 持久轮次发言者工具

M15-29k34 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `1cbcbd7` 更新到本地开发提交 `1ea2261`。受管单轮绑定配对的社交目录及主体，新增使用回执分流和本地独占档案擦除恢复。未新增外部依赖、嵌套锁或许可范围。远端构建前需要先推送对应 Mira 提交。回退时同步恢复宿主代码、锁文件及 gitlink。

## 2026-12-16 受管工具投影

M15-29k35 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `1ea2261` 升级至 `11b8558`，使用轮次工具的只读视图准备平台提示和压缩预算。无新权限、依赖及许可。回退时同步恢复宿主、锁与 gitlink，远端构建前须发布 Mira 修订。

## 2026-12-16 默认历史承诺调度

M15-29k36 按 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 从 `11b8558` 升级至 `3209d0b`。新增到期调度使用现有模型端点、独立 provider 和同一个 Executor，私有目录存放目标、检查点和投递事件。专用路由仅增加 `mira.interaction.input` 接纳权限，未扩展桌面、文件、进程和 MCP 权限。无新增外部依赖或许可。回退须同步恢复宿主、锁及 gitlink，保留已接纳目标供核对。远端构建前须先发布 Mira 修订。

2026-12-17，M15-29k36 按 DEC-161 将 Mira 从 `3209d0b` 同步至 `4044302`。MCP 使用已有 kairo 停止令牌，修复 Android 编译及会话结算的静态检查问题。无新增依赖、权限或许可。回退时同时恢复 gitlink 和依赖锁。
