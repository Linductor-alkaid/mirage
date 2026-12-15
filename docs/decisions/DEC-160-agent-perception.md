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

### 2026-12-15 首批回归

Linux `8c5632d` 开发工作树含原有未提交修改，启用 PP-OCR 和 YOLO。`cmake --build build/native-release -j7` 和 `ctest --test-dir build/native-release -j5 --output-on-failure` 149/149 通过。隔离的 `mirage-service` 使用本地模拟模型，三种权限配置均完整读取 19 页。另从 `8c5632d` 导出提交源码，复用锁定依赖，关闭 PP-OCR、YOLO 和模型打包，独立配置并编译视觉会话、连续桌面采集和媒体门控测试对象通过。Mira 全量 236/236 通过，随后仅更新说明与证据，锁定至 `f7559a2` 后离线配置通过。真实视觉成本和跨入口共用待 M39-05～06 在同源观察接通后由两仓维护者联验。

2026-12-15，M15-28，Mira `84e84de`。常驻源保留平台授权和等待，任务投影、注意力失效、唤醒及交付确认交给 Mira。Linux native-release 开发工作树 `task_perception_test`、`desktop_image_supply_test`、`continuous_perception_consumer_test` 及隔离夹具 5/5 通过。工作树有交付代次扩展，提交基线按累计丢失数判断断档。

2026-12-15，M15-28，Mira `24769d8`。服务从现有授权源附加只读租约。完整识别沿用原采集时间和物理帧号，交付前重核来源、代次和暂停状态。仅提供观察内几何和文字，禁止生成输入句柄。Linux 开发工作树编译服务通过，`mira_binding_test`、`task_perception_test` 和夹具 4/4 通过，覆盖无新增采集、旧帧验证拒绝、暂停恢复和撤权。分层异步识别与动作后等待仍待联验。

2026-12-15，Mira `b74814b`。动作后使用同一来源的有界订阅等待新帧，最长 3 秒，尊重更早的截止时间和撤权。跨暂停、代次和断档均拒绝。Linux 开发工作树绑定、任务观察和隔离夹具 4/4 通过，含短截止、取消和下一次实际采集。

2026-12-15，分层源仅在提交整帧识别时计算原始像素 SHA-256。授权观察在读取时核验最新原始画面尺寸、行跨度、摘要和物理帧号，交付前复核，保留原识别帧序号与采集时间。局部结果、近似变化信号和历史预览均不能替代此检查。`view.scene` 继续保持未识别状态，额外保留一份有界识别快照和摘要。Linux 开发工作树分层、任务感知与夹具 4/4 通过，覆盖静态复用和未触发 OCR 的微小变化拒绝。摘要开销待 M39-06 测量。

2026-12-15，Mira `de579d8`。`task_perception_test` 与隔离夹具 3/3 通过。同一模拟常驻源保留对话只读租约，AgentLoop 经脚本模型和新观察确认场景，WorldState 投影对照来源与实体。WorkflowRuntime 首次执行模拟工具并通过验证，第二次在工具内撤权后拒绝完成。计数器共递增两次，桌面输入次数为零。

2026-12-15，Mira `edc3c29` 的 `schedule_recognition` 决定首帧、过期、跟踪复核、媒体抑制和局部识别资格。分层验证及零时效读取经授权租约向原 kairo 队列提交一次整帧需求，采集端合并同一暂停代次的有效请求。排队成功不代表观察成功，仍需验证新采集时间、原始画面与授权。宿主保留采样、区域计算、时序选帧和有界识别派发。Linux native-release 开发工作树 `layered_perception_test`、`task_perception_test` 和隔离夹具 4/4 通过。5 秒识别周期下，微变和静态两次验证各在 2 秒截止前获得新帧，普通读取拒绝复用已变化的画面。

2026-12-15，M15-28，`67e8ecd` 开发工作树。`layered_perception_acceptance.py` 使用本地 PP-OCRv5、YOLO 和 NotoSansCJK 合成 640、1600 宽图片，每档 14/14 通过。各有两段 20 帧静态输入无后端调用，文字变化仅调用局部 OCR，验证触发整帧 OCR 和检测并读到 SAVED。另用 `layered_production_acceptance` 同权重 640 宽、5 Hz、15 秒回放，连续同步对照通过，分层组未通过 `saved_observed`。跟踪显示第 52 帧完整识别读到 SAVED，但仅发布区域变化，下一次整帧时已进入空白阶段。由 Mirage 和 Mira 维护者补充确认调度后以相同参数复跑。

2026-12-15，Mira `3f81fb6`。完整识别后将尚未确认的对象和区域变化交给 `needs_confirmation`。`layered_perception_test` 和隔离夹具 3/3 通过。`layered_perception_acceptance.py` 在两档尺寸均通过 15/15，核对在显式验证前自动发布包含 SAVED 的已确认 `text_changed`。详见[受控回放](../compatibility/m39-recognition-20261215.md)。

2026-12-15，最终回归。Linux native-release `7bf2859` 开发工作树 149/149 通过，`unified_conversation_acceptance.py` 本地服务三种权限配置均完整读取 19 页。另导出提交源码，关闭模型打包、PP-OCR 和 YOLO，独立配置并编译服务、环境绑定、常驻租约、连续采集、分层采样及两项测试共七个对象通过。Mira `3f81fb6` 238/238 通过，跟进验收文档至 `523c706` 后离线配置通过。M15-28 的受管对话双循环联验及长期成本由两仓维护者在模型任务夹具接通后复测。
