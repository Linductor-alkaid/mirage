# 累计运动时间选帧实验

> 日期：2026-11-17；负责人：Mirage 维护者
> 工作项：M9-30/32/33；依据：[DEC-152](../decisions/DEC-152-motion-integral-temporal-selection.md)

可在「设置 → 桌面工具」中切换「累计运动选帧（实验）」，更改会自动保存，再从
托盘退出并重新启动整个应用。默认关闭；保存期间开关只读，保存失败会恢复原设置
并提示重试。进入页面自动读取服务确认的配置。当前运行模式不支持时禁止
新开启，既存偏好仍可关闭；旧服务会提示更新。

完整产品的模型资源由 Mirage 自动管理，无需选择或填写 JSON 清单。历史清单路径
不覆盖内置模型；资源不可用时请修复或重新安装 Mirage（DEC-153）。

在独立服务实例中也可使用现有 OCR manifest 和已授权源：

```sh
mirage-service --perception-mode layered --perception-temporal-selection events
mirage-service --perception-mode layered --perception-temporal-selection motion
```

默认 events 保留原识别/媒体事件行为。motion 在已有 CV 采样 owner 中额外保留
bootstrap、large_change、motion_integral、maximum_gap 候选；最短 2 秒、最长
10 秒，积分阈值为累计检测变化块比例 1。连续采样超 2 秒无有效进展时重置积分。
事件 kind=visual_sample 且 temporal_keyframe=true，静态补样不声称像素发生变化。
这些是实验选择参数，不是关键动作召回或完整观看保证；200ms 以外需重新校准。

`--perception-mode legacy` 同时关闭实验；若之后再次指定 motion，服务启动以
invalid_argument 拒绝。CLI 参数只覆盖本次启动，不写设置；设置页保存的 vision.temporal_motion 在下次启动读取。
CLI 显式值优先，legacy 回退不激活已保存的实验偏好；设置操作不重启已有服务。
嵌入者可设置 `ServiceConfig::perception_temporal_motion=true`；底层使用
`PerceptionSessionOptions::temporal_motion=true` 配合 connect_layered_desktop。
同步 connect_continuous_desktop 不接纳该选项，保留原 session、返回空 feed。
公开配置/诊断结构有追加字段，嵌入消费者须随库一起重编译；JSON 元数据为增量字段。

需要成功识别建立 source epoch，以及非零递增的平台 source_sequence；缺失时不
捏造样本。单张预览最多 1MiB，8张/8MiB、120秒 TTL 与现有事件预算保持。识别
期间允许保留当前像素；同帧识别晚到只占一个槽。丢失/过期仍可能导致样本不可用。
dispatch.temporal_candidates/temporal_retained/temporal_rejected 计量实际候选、
保留和失败；失败未提交保留水位，后续帧在原采样节奏重试，不创建额外调度。

内容观察仍走 content begin、自动供图及 content_ready 等待。选帧不会自行发起
模型请求，普通 event 等待仍可被新事件唤醒。storyboard 的 tiles.selection_reason
返回选帧原因，未标记的历史事件帧为 event。拼图为历史、不可执行的稀疏证据；
必须实际进入成功 Completed 请求才计消费。原 OCR 年龄、对象覆盖与输入权限保持。

本地固定像素重放及实际 worker 回归：

```sh
cmake --build --preset debug --target temporal_frame_selection_test
ctest --preset debug -R '^temporal_frame_selection_test$'
```

此重放比较相同像素/时刻下的旧媒体关键帧条件与新保留策略，不是完整产品在线
A/B。真实视频须另固定模型/素材/起点，比较内容问答、字幕/动作漏报、模型请求、
实际图像 token、延迟、CPU/RSS；未验前不切生产默认。结果见
[验证记录](../compatibility/temporal-motion-selection-20261117.md)。
