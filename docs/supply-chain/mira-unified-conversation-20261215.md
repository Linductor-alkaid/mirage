# Mira 统一会话升级审计（2026-12-15）

M15-27 / [DEC-159](../decisions/DEC-159-unified-conversation.md)。从 M15-26 的 `a70f10a` 工作树
切换到 [Mira PR #134](https://github.com/Linductor-alkaid/mira/pull/134) 的已推送提交，完整修订以 `dependencies.lock.json` 的 Mira 条目为准。
公开接口变更涉及请求识别、对话终态和长文处理。继续链接 `Mira::core` 和现有 kairo，无新增依赖、
凭据或许可变化。M15-28 的嵌套 Mirador 锁定及验证见 [DEC-160](../decisions/DEC-160-agent-perception.md)。回退需要配套恢复两端接口与锁文件。
Linux 构建、依赖校验与验收范围见 [M15](../plans/m15-supervised-rpa-experience.md)。
