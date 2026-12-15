# DEC-160 由 Mira 管理视觉会话及工作记忆

> 状态：Accepted
> 日期：2026-12-15
> 负责人：Mirage 维护者
> 计划：[M15-28](../plans/m15-supervised-rpa-experience.md)，对应 Mira DEC-291，修订 DEC-001 的视觉依赖归属。

原先桌面服务和 Agent 分别持有感知状态，探索难以复用常驻观察。Mirage 移除单独的 Mirador 子模块，随 Mira 逐层校验版本。前台、图像及后台采样分别使用 `Mira::perception_mirador` 的 `VisualSession`，每个采样序列由既有串行 worker 推进。换源由 Mira 重置缓存并推进时序代次。几何、绘制和识别适配仍可私下使用同一份 Mirador。

Mirage 保留授权、桌面采集、坐标与输入、产品界面及生命周期。随 M39 逐步移交通用保留、注意力和调度。历史帧只供回顾，输入仍要求新鲜的目标验证。两个锁和两套通用记忆会产生版本偏差和不同的淘汰结果，故删除已迁移的宿主实现。

## 验证

2026-12-15，Linux native-release 开发工作树，Mira `e26face`，Mirador `2a9f483`。关闭依赖抓取的配置通过，故意传错嵌套 googletest pin 后配置检查拒绝。`layered_perception_test`、`continuous_recognition_test`、`continuous_capture_test`、`continuous_perception_consumer_test` 4/4 通过。发布前须先发布本地 Mira 提交。

2026-12-15，Mira `afef5eb`，`PerceptionJournal` 将事件、预览、读取确认和断档统计交给 Mira `History`，保留桌面场景、跟踪和媒体投影。本地 8 项感知与图像供给测试及 2 项隔离夹具通过。首次测试暴露媒体夹具未设置有效来源，现已补测代次 0 拒绝和迟到样本隔离。常驻调度和多入口合流仍在后续计划中。
