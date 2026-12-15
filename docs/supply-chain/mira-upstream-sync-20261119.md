# Mira 主线升级与记忆接线审计（2026-11-19）

> 工作项：[Mira 主线同步](../plans/mira-upstream-sync-20261119.md)
> 负责人：Mirage 维护者

## 提交与供应链

- 旧 pin `2c42627a23da83c6d04825c28163836f9f747ec3` 来自 Mira 的
  `feat/bounded-memory-storage`，与初始 master `3c8b671` 从 `be44e36` 分叉。
- 新 pin `39db9bc63adb27282c36a6a6cc1b25f476632926` 是
  [Mira #131](https://github.com/Linductor-alkaid/mira/pull/131) 的 squash 合并提交。
  保留原 pin 的 SQLite 文件容量、维护预留、快照、Windows 原生 VFS 路径、
  Workflow 恢复输出配置和嵌入式架构扫描。容量与恢复决策在主线编号为 DEC-116/117。
- 新增 [#128](https://github.com/Linductor-alkaid/mira/pull/128) 的向量生产者身份、
  混合检索与 schema 迁移，[#129](https://github.com/Linductor-alkaid/mira/pull/129) 的
  默认 RRF 和装配 API，以及 [#130](https://github.com/Linductor-alkaid/mira/pull/130)
  的抽取模型供给、证据追加和冲突处置。无向量时默认 RRF 沿用词法顺序。
- Mira 代码树与通过 CI 的 PR head `455193e` 相同。kairo v0.7.4、mbedtls、
  vendored SQLite、Mira AGPL-3.0、独立 mirador 和 eui-neo 锁定项均未改变。

## 记忆接线与重叠评估


下表为升级当时的评估。后续 [DEC-157](../decisions/DEC-157-mira-dialog-memory-reuse.md)
已接同会话分段/词法检索和 Agent Episode 裁决。独立长期 MemoryAgentService 的工作槽
与原生角色接缝见 [MIRA-20261119-001](../dependency_feedback/mira.md#mira-20261119-001)。

| 现状 | 核对结果 |
| --- | --- |
| [WorkflowLearningStore](../../integration/mira/src/workflow_learning_store.cpp) 和 [Host 学习注入](../../runtime/mira_host/src/mira_host.cpp) | 已复用 Mira SQLite 的容量、索引和读写，以及 Mira Workflow Runtime 的 Episode/Lesson。Mirage 负责目录、预算、作用域和关停。新版向量维护需要 Mira 的 `IMemoryEmbeddingIndex`，可从同一个 Store 接入。 |
| [普通 Agent 经验](../decisions/DEC-156-agent-task-experience.md) | 直接写入私有、按 turn ID 查询的 Episode，与 Mira 的通用 Record/promotion 在长期写入职责上部分重叠。新版抽取接口产出有证据的记忆候选，尚未提供等价的 turn 元数据、已验证桌面步骤到轨迹、草稿目录和现有查询契约。迁移需要保持这些行为并避免同一结算双写。 |
| [同会话 transcript](../../runtime/service/src/runtime_service.cpp) 和 [桌面回放](../../integration/mira/src/model_layer.cpp) | transcript 与 Mira 原生角色回忆在给模型供应历史的职责上重叠。产品暂存近轮文本；Mira 能按作用域和完整请求预算准入记忆。接线时只让同一条历史进入请求一次。桌面工具调用/结果成组裁剪、图片锚点和观测预算继续由桌面适配层维护。 |
| [视觉记忆](../../integration/mira/src/visual_memory_write.cpp) | 写入经 Mira ContextMemorySupervisor 和 IMemory，工件完整性和桌面证据内容属于 Mirage。通用记忆抽取接口没有桌面证据验证或跨存储容量和清理保证。 |

可先为普通 Agent 用已验证的会话事实测试显式启用的词法召回。Runtime Service 持有唯一 Kairo owner
和有界 SQLite Store，按已认证用户与会话构造作用域，使用 Mira
`MemoryAgentService` 和 `ModelGateway::set_context_supplier`，由 Mira 执行候选准入。
结合 `InteractionCoordinator::set_memory_service` 验证输入确认、纠正、取消、接管、
终态、删除和关停；同一事件经唯一通道成为提取来源。现有 DialogEventTrace/SessionJournal
使用进程内事件存储，跨重启的长期 Record 需要有界、耐久的事件事实源，并按保留与删除契约管理。
Mira 的离线 host 示例已覆盖各自 API；产品仍需验证持久作用域、原生角色去重、旧库重开、
拒绝与关闭，再按 ADR 决定生产接线。

`wire_hybrid_retrieval` 可按独立配置增加 embedding，后台 repair 走 Mira Supervisor。
重排需要单独的 Layer 2 调用点和预算。模型抽取可走 `wire_extraction_supply` 与 Mira
写入策略，配置模型、数据范围和显式偏好审批后再评估；本轮维持 Mirage 现有产品行为。
[语义召回](../dependency_feedback/mira.md#mira-20261016-001)、[普通 Agent 轨迹](../dependency_feedback/mira.md#mira-20261111-001)
与[长期工件治理](../dependency_feedback/mira.md#mira-20261112-001)沿既有台账跟踪。

## 验证

Mira PR head `455193e` 的 GCC Release 全量 194/194，分支与 PR CI 共 24/24。
隔离 Mirage 工作树使用同一代码树，`native-release` 定向接口回归 10/10（含两个测试夹具）。
该构建关闭 PP-OCR、YOLO、视觉资源打包与 Pet 预览。

Mirage 当前工作树的 `native-release` 配置通过全部 pin 校验，保留该构建目录的
PP-OCR、YOLO、视觉资源打包与 Pet 配置。Ubuntu 24.04.5 x86-64 / GCC 13.3 /
CMake 3.28.3 下重建 CLI、Service 及测试目标，定向 **12/12**（10 个测试和 2 个
隔离夹具，30.57 秒）。覆盖容量和恢复公开契约、Host/Service 恢复、学习存储、
普通 Agent 结算经验 CLI 及视觉记忆。

```bash
cmake --preset native-release
cmake --build --preset native-release -j 8 --target mirage mirage-service \
  workflow_learning_store_test mira_memory_capacity_contract_test mira_recovery_contract_test \
  workflow_recovery_host_test workflow_learning_host_test visual_memory_test \
  visual_memory_write_test workflow_recovery_service_test
ctest --preset native-release -j 4 \
  -R '^(workflow_learning_store_test|mira_memory_capacity_contract_test|mira_recovery_contract_test|workflow_recovery_host_test|workflow_learning_host_test|visual_memory_test|visual_memory_write_test|workflow_recovery_service_test|workflow_recovery_cli_test|workflow_experience_cli_test)$'
```

Windows Mirage 构建、真实模型/桌面和新增长期记忆路径仍由 Mirage 维护者在目标
环境及专门接线工作项中验证。上游 Windows 和 sanitizer CI 属于 Mira 证据。
