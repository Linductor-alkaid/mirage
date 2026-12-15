# 普通 Agent 任务经验与应用草稿验收

> 2026-11-18 · M15-23 / [DEC-156](../decisions/DEC-156-agent-task-experience.md)
> 负责人：Mirage 维护者

## 范围

从 `f83a647` 的当前开发工作树增量构建。Ubuntu 24.04.5 LTS x86_64，
Linux 7.0.0-43，GCC 13.3.0，clang-format 18.1.8。依赖 pin 保持
Mira `2c42627`、Mirador `2a9f483`、eui-neo `19acab6`。
核对 Mira `workflow_compiler.hpp`、`workflow_ir.hpp`、`memory_contracts.hpp` 和
`workflow-contracts.md` 的宿主编译、验证谓词和 Episode 作用域契约。

## 命令

```sh
cmake --build --preset native-release --target mirage-native-product harness_desktop_tools_test runtime_service_test workflow_learning_store_test ipc_protocol_test ipc_protocol_golden_test desktop_image_supply_test ppocr_pipeline_test -j 6
ctest --preset native-release -j 4 -R '^(harness_desktop_tools_test|runtime_service_test|workflow_learning_store_test|ipc_protocol_test|ipc_protocol_golden_test|workflow_experience_cli_test|workflow_recovery_cli_test|desktop_image_supply_test|ppocr_pipeline_test)$' --output-on-failure
cmake -DROOT_DIR=/home/linductor/mirage -P cmake/CheckFormat.cmake
cmake -DROOT_DIR=/home/linductor/mirage -P cmake/BoundaryCheck.cmake
git diff --check
```

## 验收点

`mirage-native-product` 和所列测试目标增量构建通过。CTest 11/11（含隔离环境安装、
清理 fixture，11.55 秒）。全仓格式、公开头文件边界（68 个头文件，0 项违规）、
`git diff --check` 和本文涉及的 10 份文档中 649 个本地链接检查通过。

- 脚本模型和桌面 Provider 走真实服务、串行结算、IPC 和私有 SQLite。
  普通桌面任务有按轮次读取的 Episode。应用权限拒绝只记录轮次，实际获准的
  链接交接才出现一项工作流草稿。Episode 和草稿均不带原链接、用户正文或执行 scope。
- 会话与工作流目录重开后按同一轮次读取相同元数据，草稿仍不可运行。
  未填写链接的原草稿无法发布。审阅者显式填写后通过 DryRun，
  再由 Strict Run 移交测试链接并匹配 Provider 的进程状态观察。
  Provider 计数覆盖结算、草稿读取、启动恢复、DryRun 与一次显式运行。
- IPC 校验按轮次的新请求、身份与结构；原容量请求及已有 golden 向量继续通过。
  私有产品进程的 CLI 测试覆盖未知轮次、原容量查询和按工作流 ID 导出当前定义。

## 未执行

本轮使用测试 Provider，不采用真实用户会话、浏览器账号或 Portal，没有对历史 B 站
任务做补录。任意多步轨迹等待
[MIRA-20261111-001](../dependency_feedback/mira.md) 的公开提取接口和真实样本。
生产桌面、Windows 和 native 图形交互由 Mirage 维护者在目标设备及隔离测试账号就绪后
补验。存储故障注入及 ASAN/UBSAN/TSAN 未运行，由维护者在发版门禁执行。
