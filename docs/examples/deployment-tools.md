# 给 Mirage 会话和工作流接入外部工具

服务启动时可装配一个已签名的 HTTP 或 Linux 本地 stdio MCP 目录。嵌入 `RuntimeService` 的 C++ 宿主也可以直接提供原生或 MCP 目录和实时授权函数。两种入口共用 [DEC-161](../decisions/DEC-161-host-tool-catalog.md) 的授权规则，不能同时指定。

审核时请检查所有分页的工具名。Mira 会拒绝与内建工具同名的成员，即使它不在授权名单中。点号和连字符转成下划线后也需检查。例如 `decide.follow-up` 与 `decide_follow_up` 冲突。请在来源改名、重新获取完整清单并签名。原生目录与 MCP 部署使用同一规则。

对话在发现分页前核对获准目录的模型别名。`remote.read` 与 `remote_read` 都映射成 `remote_read`，不可同时加入 `read_tools`，分别授权可以使用。Workflow 按原名解析，独立的 `workflow_read_tools` 可同时包含两者。

嵌入方使用动态授权时，当前轮只能使用首次名称检查通过的工具。撤权后立即停止披露和派发，返回结果也需重新核对权限。中途新增的工具从下一轮开始参与检查。例如本轮只获准 `remote.read`，中途改为仅允许 `remote_read`，本轮两者都不能调用。下一轮可调用 `remote_read`。

## 通过启动参数接入

使用具备 OpenSSL Ed25519 验签支持的构建。将部署文件与模型配置分开保管，仅允许受信任的部署者写入。使用默认模型设置时，可直接从产品入口传入 MCP 部署文件。

```bash
mirage start --mcp-config /path/to/mcp.json
```

`mirage start --no-tray --no-shell` 和 `mirage service start` 同样支持 `--mcp-config`。每次启动只能指定一份部署文件。已有服务运行时请先正常关闭，再带上部署文件重启。启动器不保存部署路径。需要指定模型配置或直接查看启动诊断时，使用前台服务入口。

```bash
mirage-service --config /path/to/service.json --mcp-config /path/to/mcp.json
```

下面是 `mcp.json` 模板。替换端点、会话 ID、公钥、离线签名及清单对应字段后使用。

```json
{
  "schema": 1,
  "endpoint": "https://tools.example.org/mcp",
  "module": "office.status",
  "signer": "office",
  "public_key": "<base64-ed25519-public-key>",
  "signature": "<base64-detached-signature>",
  "max_concurrent": 1,
  "max_result_bytes": 4096,
  "sessions": ["<product-session-id>"],
  "read_tools": ["remote_read"]
}
```

- `sessions` 填入产品历史 ID。默认历史可通过省略 `session_id` 的 `session.chat.history` 获取，额外历史使用 `session.open` 的返回值。空历史不会持久化。使用 `["*"]` 会授权所有有身份的会话，包括以后新建的会话。纯聊天仍然看不到工具。
- `read_tools` 是允许调用的只读工具名。授权范围包括符合该工具参数规格的全部调用。完整访问的会话也受这份名单限制。需按实参细分授权时使用下方 C++ 接口。
- 使用模块版本 `1.0.0` 和 `ed25519` 算法，按 [Mira 离线审批说明](../../third_party/mira/docs/api/model-agent-loop.md#固定公钥验证进程外清单) 签署完整清单。并发上限和结果字节预算参与签名。签名不覆盖端点、授权范围和公钥本身。部署文件是信任根，不能交给模型或不受信任的工具改写。
- 使用 HTTPS 和系统信任库。仅对本机测试开放 `http://127.0.0.1:端口/路径`。HTTP 入口不支持凭据、URL 查询参数或重定向。`service.json` 和模型设置界面不保存部署信息。

服务声明支持清单变化通知时，Mira 在首次列举前建立独立 HTTP GET。请确保服务器按时发送心跳，默认空闲读取期限为 30 秒。HTTP 405 表示仅使用带内通知。监听断流、清单变化或非法通知会撤销本代远端目录。重新连接需重启并重新验签。工具的 SSE 响应中断后，若有有效游标，Mira 可通过 GET 续取一次，不会重新提交原调用。

### 为工作流单独授权

默认只有会话使用上面的名单，即使 `sessions` 为 `["*"]`，工作流也不会继承。要向**该服务内所有工作流**开放只读工具，可在模板中额外加入 `"workflow_read_tools": ["remote_read"]`。该字段适用于 HTTP 和 stdio。名单必须非空、无重复，且每个名字都能在签署的清单内找到。`sessions` 和 `read_tools` 仍需填写。两个工具名单可以不同。

启动后通过 `workflow.atom.catalog` 核对工具。在 `tool_call` 步骤的 `arguments.tool` 中填写 `wire_name`。发布时的 DryRun 不调用工具，执行时与会话共享同一连接、配额和撤销状态。清单撤销后，重新查询目录即可确认工具已消失。工作流按当前部署解析工具，更换服务或签署新清单前请检查存量工作流的参数和用途。启用工作流授权时，整份部署清单须留出 `workflow.` 前缀供动态发布使用，包括未授权的成员。

### 启动 Linux 本地 stdio 服务

在启用 `MIRA_HAS_MCP_STDIO` 的构建中，将模板中的 `endpoint` 改为 `"stdio"` 并保持 `max_concurrent` 为 `1`。每次启动还需单独授权可执行文件的绝对路径。HTTP 部署不能携带此参数。

```bash
mirage start --mcp-config /path/to/local.json --mcp-executable /opt/office/bin/status-server
```

本地程序在清单验签前就会以宿主权限执行。只授权可信、不可被非授权用户替换的程序。签名仅认证工具清单，不验证二进制或提供沙箱。程序以空环境启动，Mirage 不传额外参数，部署文件不能指定程序、参数或环境变量。一次只处理一个请求。断线或撤销后请关闭服务并重新传入路径授权。

### 签署与关闭

在 Mirage 仓库中执行以下命令，可为上方示例生成待签摘要。`tools.json` 应由所有审核过的分页合并而成，保留未授予会话的工具。

```bash
cmake --build build/debug --target mira_mcp_digest
build/debug/third_party/mira/mira_mcp_digest office.status office 1 4096 tools.json
```

按照 [Mira 命令行签名示例](../../third_party/mira/docs/api/model-agent-loop.md#在命令行准备离线签名)将输出的十六进制摘要还原为 32 字节后离线签名。把签名和公钥分别填入 `signature` 和 `public_key`。服务无需私钥。

启动时服务使用现有 kairo Executor 建立连接。发现失败、验签失败、工具不存在或不符合只读策略时启动失败。改动配置或重新连接需重启。关停时服务先撤销连接，等对话写入经验后再删除远端会话或回收本地子进程，最后关闭传输。取消无法回滚已发出的远端请求。

## 通过 C++ 嵌入服务

在服务启动前通过 `mira::ToolCatalog::create` 准入原生模块或 MCP 会话。MCP 的初始化、分页列举、离线签名和验签见
[Mira 接入说明](../../third_party/mira/docs/api/model-agent-loop.md#由-mira-建立-mcp-http-会话)。
将同一部署的目录分配给 `ServiceConfig::model`，保持连接和处理函数依赖的资源存活。示例中的 `catalog` 是准入成功的共享目录，`policy` 是宿主持有的权限服务。

```cpp
#include <mirage/integration/desktop_atom_toolset.hpp>
#include <mirage/runtime/runtime_service.hpp>

auto binding = std::make_shared<mirage::integration::DeploymentTools>();
binding->catalog = catalog;
binding->authorize = [policy](std::string_view session, std::string_view module,
                              const mira::ModuleToolSpec &tool, const mira::JsonValue *args) {
    return module == "office.status" && tool.name == "remote_read" &&
           policy->allows(session, module, tool, args);
};
// 可选。独立授权给整个服务内的工作流，仅支持 R0ReadOnly。
binding->authorize_workflow = [policy](std::string_view module, const mira::ModuleToolSpec &tool,
                                       const mira::JsonValue *args) {
    return module == "office.status" && tool.name == "remote_read" &&
           policy->allows_workflow(module, tool, args);
};
config.model.deployment_tools = std::move(binding);
```

`session` 由服务从产品会话传入。授权函数根据当前主体和会话检查权限，不能信任模型参数中自称的身份。
`args == nullptr` 表示检查可见性。有实参时会在执行前和结果返回时分别检查。回调应有界、线程安全，允许重复检查。抛异常时拒绝授权。

| 会话权限 | 外部工具范围 |
| --- | --- |
| 纯聊天或缺失会话身份 | 不加载外部目录 |
| 只读 | 仅显式授权且风险为 `R0ReadOnly` 的成员 |
| 完整 | 逐项检查宿主授权，执行前复核实参 |

避免使用 `mirage.*` 模块 ID、`workflow.` 前缀、桌面工具名及其下划线别名、`read`、`write`、`edit`、`exec`、`wait` 和 Mira 发现控制工具名。目录重名冲突会阻止该轮执行。嵌入目录中的隐藏名也占用注册位置，可能导致工作流装配或发布失败。带副作用的外部工具需要在实现中验证结果，桌面输入继续使用桌面原子及其验证流程。

生产会话由 Mira 合并当轮桌面目录和部署目录。Mira 为后续行动和记忆保留工具名，例如 `decide_follow_up`、`deliver_follow_up` 和 `retain_preference`，即使当轮未启用这些工具也会拒绝重名。Mirage 继续校验宿主命名空间、会话权限和实参。

流式调用遇到 Messages 协议次序错误时，只有当轮还没有派发工具且恢复预算充足，Mira 才会关闭流式预览并以非流式请求重试一次。该请求仍计入当轮模型步数。已派发工具的会话会报告错误，避免重放桌面输入或远端调用。

启用历史持久化时，服务先保存输入再确认接收。写入失败会拒绝本轮，模型和工具不会启动。服务意外退出后，未完成结算的输入会以原轮次 ID 显示为失败。外部操作的实际结果可能未知，请先核实，再决定是否重试。重启不会自动重放。

## 发送超时后查询回执

客户端和服务须同步升级。首次发送可直接调用 `session.chat`，无需先调用 `session.open`。发送、查询回执、读历史和取消都可省略 `session_id`。如果使用额外的产品历史来分开展示和授权，请在这四类操作中传入同一个历史 ID。Mira 自行分配执行会话和任务。

每次主动发送生成一个新的 128 位 `message_id`，编码为 32 位小写十六进制。请在提交前保存该值。下面两帧使用同一消息 ID 和不同的帧 ID。第一帧发出后如果没有及时收到回执，在可用连接上发送第二帧即可。

```json
{"v":1,"id":31,"op":"session.chat","message_id":"1234567890abcdef1234567890abcdef","text":"查询服务状态","access":"read_only"}
```

```json
{"v":1,"id":32,"op":"session.chat.receipt","message_id":"1234567890abcdef1234567890abcdef"}
```

备份或迁移会话状态时，请一同保存 `sessions/` 同级的 `local-profile.v1` 及学习库。删除该文件会在下次启动时创建新档案，原档案的工具经验和已确认偏好将无法查询。文件格式损坏时服务拒绝启动，请从备份恢复。旧版未绑定档案的经验只能在追问时经历史来源核对后使用。

启用历史持久化和学习库后，Mira 可以在同一档案的不同对话中参考已确认的用户偏好。工具撤权后仍可参考这些偏好。更换档案不会清除已获准读取的问答历史。当前服务只读取已有的确认记录，聊天正文不会自动写成已确认偏好。

新轮次会把已核对的输入事件 ID 和绑定摘要随历史保存。重启后，如果输入来源与当前档案或原记录不一致，追问仍能使用已获准的问答，但不会带入该轮的工具执行经验。删除历史会同时删除其中的来源记录，学习库中的独立经验仍保留。

回执只表示服务曾接纳输入。用返回的 `turn_id` 在 `session.chat.history` 核对结果。新轮次可用同一 ID 对照 `workflow.learning.experience` 中的 `agent_experience.task_id`。同一会话保留最近 200 轮。在此范围内重投原请求将取回原回执，更改正文、权限、推理选项或替换目标会被拒绝。主动发送相同正文并使用新 ID 会启动新一轮。

写入失败时，客户端也可能收到 `unavailable`。请先按原 `message_id` 查询。服务在替换文件后无法确认目录同步时会保留失败回执，本轮不会调用模型或工具。可按 `turn_id` 查看失败原因。若目录始终无法同步，重启后能否找回这条记录取决于存储状态。

记录被替换、淘汰或删除后，查询会返回 `not_found`。此时仍可能发生过外部操作，请先核实，避免自动重发。未开启历史持久化时，重启后无法查询上次进程的回执。旧历史没有消息 ID，仍可阅读。

## 收拢与验证

嵌入方关闭时先停止新请求、撤销连接，等待服务和当轮调用退出。释放共享目录后显式结束 MCP 会话，再关闭传输及其外部 Executor。撤销不能回滚已发出的请求。重连需要重新列举并验证清单。

Linux 启用 OpenSSL 验签且可用 Python 3.11 及以上版本时可运行以下联验。

```bash
cmake --build build/debug --target mirage mirage-service deployment_tools_test
python3 -B tests/manual/unified_conversation_acceptance.py build/debug/apps/mirage-service
ctest --test-dir build/debug -R '^(deployment_tools_test|mcp_service_acceptance|mcp_launcher_acceptance|mcp_stdio_launcher_acceptance|mcp_stdio_recovery_acceptance|mcp_offline_approval)$' --output-on-failure
```

[集成测试](../../tests/integration/deployment_tools_test.cpp)使用生产 ModelLayer、脚本模型、模拟桌面和独立回环 HTTP 服务。服务端核对初始化、两页列举、一次调用和一次会话删除。测试使用已签名的固定清单，无需配置真实账户。

[服务进程测试](../../tests/manual/mcp_service_acceptance.py)使用私有目录、回环模型和独立 MCP 服务。测试恢复一个真实产品会话，验证指定会话可见性、跨会话隔离、返回值、配置错误及撤销。阻塞调用分别验证正常关停和进程被强制终止。正常关停后通过 `workflow.learning.experience` 查验取消记录。异常退出后通过 `session.chat.history` 查验中断的轮次，并核对 MCP 服务没有收到重复调用。

[stdio 恢复测试](../../tests/manual/mcp_stdio_recovery_acceptance.py)使用默认输入入口，在工具等待中和服务重启后重投同一消息，核对原回执及服务进程收到的调用次数。正常关闭时由宿主回收程序。宿主被强制终止后，测试程序收到标准输入 EOF 自行退出。部署本地程序时请确认它能在 EOF 后停止，尤其是在执行耗时操作时。强制退出后，宿主无法保证仍在运行的程序已经停止或操作已经撤销。

有 OpenSSL 3 或更高版本命令行工具以及 `mira_mcp_digest` 构建目标时，`mcp_offline_approval` 还会生成临时 Ed25519 密钥，签署离线摘要并复跑同一组服务进程测试。私钥仅经管道传递，不写入文件或命令行。

`mcp_launcher_acceptance` 使用带空格的路径，在 Linux 上分别启动后台服务和无托盘产品入口，检查实际远端调用和会话关闭。在具备 Xvfb、D-Bus 和托盘测试依赖的环境，可再执行 `python3 -B tests/manual/mcp_launcher_acceptance.py build/debug/apps/mirage --tray` 验证真实托盘与远端工具共同装配。此测试关闭前端窗口。

## 清除当前档案的用户记忆

同一操作系统用户可通过本地 IPC 发起此操作。当前仅提供协议入口，未添加命令行、界面或模型工具。确认前请核对当前档案。操作会清除整个 User 范围，包括已确认和未确认的偏好。聊天原文、Agent 工具经验、Workflow 和独立的 SocialObject 范围仍然保留。已经发给模型的内容无法撤回。

每次新操作请生成并保存一个随机非零的 32 位小写十六进制 `operation_id`。下面使用固定值演示首次请求和成功回执。

```json
{"v":1,"id":33,"op":"memory.user.forget","operation_id":"33333333333333333333333333333333","confirm":true}
```

```json
{"v":1,"id":33,"ok":true,"forgotten_user_memory":"33333333333333333333333333333333","replayed":false}
```

收到 `invalid_state` 时，请等待持有偏好快照的轮次结束。收到 `unavailable` 时，请核对原档案和持久状态、学习库是否可用。连接中断或结果未知时，始终在原档案复用同一个操作 ID。`replayed` 为真表示复用已完成的回执。自动换 ID 会发起另一次清除，可能误删新记录。

### 本地社交画像

启用持久档案时，Mira 可在所有对话权限下使用当前发言者的偏好及关系工具。`chat_only` 仍禁止桌面、工作区和外部工具。选中保留后，Mira 只根据当前轮已核对的用户原文写入画像。换一份聊天历史仍可按当前档案召回。社交画像和普通偏好分别清除。

以下本地 IPC 请求将永久清除并禁用当前档案的社交画像。执行前核对档案并等待对话收拢。原始聊天历史仍然保留，历史召回可能再次提供其中的信息。

```json
{"v":1,"id":34,"op":"memory.social.disable","confirm":true}
```

## 默认历史中的跟进

在启用持久历史、档案身份和模型服务的环境中，可以直接向默认入口发送「两分钟后提醒我休息」。Mira 自行判断是否接受。`decide_follow_up` 表示选择工具，工具执行成功只说明已收到选择。原回答保存并确认后才会登记目标。到期时独立任务只看见 `deliver_follow_up`，使用同一模型端点。成功投递的提醒显示在原历史，`user_text` 为空。无需创建新会话。

关闭服务期间无法投递，重启恢复原档案和默认历史后继续检查。其他历史不接收这条提醒。删除历史没有撤销承诺的语义，同一运行期间仍可能收到提醒。如果默认历史标识变化，旧目标将留在原目录，不转投新历史。回复落盘与登记目标之间进程中断时需要对账，重新发送相同消息 ID 只会返回原回执。
