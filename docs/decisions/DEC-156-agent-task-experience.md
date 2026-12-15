# DEC-156 普通 Agent 结算经验与应用步骤草稿

> 状态：Accepted
> 日期：2026-11-18
> 负责人：Mirage 维护者
> 工作项：M15-23，推进 M15-03；关联 DEC-071、DEC-146、DEC-151、DEC-154

## 背景

普通 Agent 通过 ConversationLoop 和 Mira Task 结算。WorkflowRuntime 的结算
学习只处理 Workflow Run，因此默认开启学习也无法收录普通 Agent 轮次。固定
应用运行条件是 Mirage 自己能核实的产品事实。Mira 公开编译器支持宿主投影的
轨迹，普通 Agent 通用轨迹提取仍由
[MIRA-20261111-001](../dependency_feedback/mira.md)
跟踪。

## 决策

1. 学习与会话持久化都启用时，普通 Agent 有可靠的 ConversationSettled
   事件且 Mira Task 结算成功后，在服务既有串行上下文写入私有 Mira Episode。
   以 turn ID 幂等创建。只保存会话、任务、轮次及结算事件 ID、终态、目标摘要
   digest、计数和可选候选 ID。成功、失败和取消都可记录。查阅走
   `workflow.learning.experience`，按 turn ID 读取，同一存储预算和 Episode
   过期策略继续生效。经验按私有 Agent 域保留，删除会话或目录条目不会同步清除
   Episode。此增量只处理新的结算事件。
2. 完成轮中最近一个已验证且独立的应用启动或 HTTP(S) 链接交接步骤可创建草稿。
   要求有实际派发、释放和新 Provider 应用运行状态，且无不确定副作用或前序
   动作依赖。通过 Mira 字段参数化和编译生成单步骤 Strict IR。每个稳定应用 ID
   和方法对应一个 ID，不覆盖已有草稿或发布定义。链接只有必填参数，保留
   独立步骤的实际证据边界。聊天正文、原始 URL、桌面截图、坐标和临时引用
   不写入 Experience 或自动草稿。草稿只通过产品目录写入，发布仍须显式操作
   并通过 DEC-151 门禁。原生目录显示草稿，参数默认值经
   `mirage workflow get ID` 导出文件修改，再用现有 publish CLI 发布。
3. 真实运行使用产品 Workflow 原子工具，重新枚举并唯一解析应用，然后复用
   DEC-071 的新 scope、动作权限、派发和进程运行检查。链接交接的证据范围
   限于应用运行。页面、导航和业务结果需独立观察，草稿没有这些步骤和断言。
4. 先提交 Episode，再原子提交目录。目录关闭、容量不足、写入异常或进程中止
   时，候选 ID 可能已有记录但目录中无对应项，查询按当前目录返回存在性。
   两份存储及会话快照独立提交，失败不阻断 Agent 结算，服务日志报告学习失败。
   之后同一应用方法的合格执行可重新尝试创建草稿。复用当前 Kairo 串行路径，
   不增加 worker、重试队列或启动重放。

## 验证与限制

见 [普通 Agent 学习验收](../compatibility/agent-task-experience-20261118.md)。
M15-03 的完整多步骤轨迹、旧历史提取和真实应用验收仍开放。
