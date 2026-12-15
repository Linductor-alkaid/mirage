# 给 Mirage 会话接入外部工具

适用于嵌入 `RuntimeService` 的 C++ 宿主，依据 [DEC-161](../decisions/DEC-161-host-tool-catalog.md)。
`ModelLayerConfig::deployment_tools` 接收一个已经过 Mira 准入的目录，以及宿主提供的实时授权函数。
CLI、`service.json` 和模型设置界面尚未提供服务器配置入口。

## 装配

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
config.model.deployment_tools = std::move(binding);
```

`session` 由服务从产品会话传入。授权函数根据当前主体和会话检查权限，不能信任模型参数中自称的身份。
`args == nullptr` 表示检查可见性。有实参时会在执行前和结果返回时分别检查。回调应有界、线程安全，允许重复检查。抛异常时拒绝授权。

| 会话权限 | 外部工具范围 |
| --- | --- |
| 纯聊天或缺失会话身份 | 不加载外部目录 |
| 只读 | 仅显式授权且风险为 `R0ReadOnly` 的成员 |
| 完整 | 逐项检查宿主授权，执行前复核实参 |

避免使用 `mirage.*` 模块 ID、桌面工具名及其下划线别名、`read`、`write`、`edit`、`exec`、`wait` 和 Mira 发现控制工具名。目录重名冲突会阻止该轮执行。带副作用的外部工具需要在实现中验证结果，桌面输入继续使用桌面原子及其验证流程。

## 收拢与验证

关闭时先停止新请求、撤销连接，等待服务和当轮调用退出。释放共享目录后显式结束 MCP 会话，再关闭传输及其外部 Executor。撤销不能回滚已发出的请求。重连需要重新列举并验证清单。

Linux 启用 OpenSSL 验签且可用 Python 3 时可运行以下联验。

```bash
cmake --build build/debug --target deployment_tools_test
ctest --test-dir build/debug -R '^deployment_tools_test$' --output-on-failure
```

[集成测试](../../tests/integration/deployment_tools_test.cpp)使用生产 ModelLayer、脚本模型、模拟桌面和独立回环 HTTP 服务。服务端核对初始化、两页列举、一次调用和一次会话删除。测试使用已签名的固定清单，无需配置真实账户。
