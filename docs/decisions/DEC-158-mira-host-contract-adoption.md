# DEC-158 消费 Mira 宿主契约

> 状态：Accepted
> 日期：2026-11-19
> 负责人：Mirage 维护者
> 工作项：M15-26
> 上游：[Mira PR #132](https://github.com/Linductor-alkaid/mira/pull/132)

- Mira gitlink 和锁文件同步至 master 合并提交，嵌套依赖保持同一 pin。
- 复用 Mira 的原生历史角色和当前 User 前置。Mirage 继续按相关性选择轮次，再按
  会话顺序交给 Mira。预算和原始工具往返由 Gateway 保护。
- 通过 Mira 的尝试身份关联手动 Workflow 恢复。Runtime Service 继续管理已有模型
  保留和等待 Agent 的权限门禁。重复读用 EventId 区分；ordinal 表示服务已消耗的
  尝试额度。保留旧格式输入与回执解码。
- Linux 使用 Mira PNG Adapter 和系统 libpng。宿主保留 BGRA 转换、像素预算和取
  消边界。Windows 现有构建保留编码器，待目标 libpng 与安装包验收后淘汰。
- 已有学习库继续使用 Mira SQLite。长期视觉存储与常驻记忆服务按独占 owner、
  授权来源和关停顺序接线。通用轨迹只消费有可验证实参和对应证据的历史。
