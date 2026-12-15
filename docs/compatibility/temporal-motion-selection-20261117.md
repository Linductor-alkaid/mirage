# 累计运动时间选帧验证

> 状态：Completed（本机实验接线与矩阵；真实平台/模型收益独立保留）
> 日期：2026-11-17；负责人：Mirage 维护者
> 工作项：M9-30/32/33；依据：[DEC-152](../decisions/DEC-152-motion-integral-temporal-selection.md)

## 实现范围

分层采样 owner 在成功 CV 后使用 Mirador ChangeReport 累计变化块比例，独立于
慢识别保留当前预览；事件使用 visual_sample，避免静态补样冒充像素变化。
默认关闭，无新 worker/timer/队列/模型/依赖改动。CLI、
嵌入配置、候选/保留/拒绝计数、选帧原因和同帧预览去重已接通。源 epoch、平台
源帧序和取消边界不放宽；对象、OCR 时间、识别覆盖与 upstream drop 基线不受
视觉保留更新。原时间窗/拼图/自动供图/content_ready 与 Completed 账复用。

本机 Linux 7.0.0-43-generic x86_64、GCC 13.3、CMake/Ninja。固定依赖：
Mira be44e360、Mirador 2a9f4830、kairo 10e870bc；本轮不修改第三方源码、指针或依赖锁。原始日志位于
ignored `out/temporal-motion-selection-20261117/` 及各 build 的 Testing 目录。

## 固定输入对照

新专项使用真实 Mirador 签名/分块报告，在同一 128×128 像素源和单调时间戳上
比较原媒体关键帧条件（相似度 <.92，且有变化）与新保留策略。原条件计数只是
此条件的命中数，不代表整个旧产品的事件/预览数；未把对象/布局事件路径排除后
冒充完整产品 A/B。慢运动为固定 16×32 亮块在固定路径上往返，30秒输入。

首轮 200ms / 150 帧：旧媒体条件 0，新策略 9；首轮专项 670 断言通过。
最终专项 2183 断言通过；四臂实际结果如下，像素路径按观察时刻对齐：

| 采样周期 | 输入 | 帧数 | 原媒体关键帧条件命中 | 新保留数 |
| --- | --- | --- | --- | --- |
| 100ms | 静态 | 300 | 0 | 3 |
| 100ms | 缓慢往返 | 300 | 0 | 9 |
| 200ms | 静态 | 150 | 0 | 3 |
| 200ms | 缓慢往返 | 150 | 0 | 9 |

两档在此样本上一致，不推广为任意帧率/画面的采样不变性。
静态最大间隔样本会增加预览保留，并不承诺静态零编码/零模型成本。

专项还验证：候选未保留可重试、积分饱和、最短/最大间隔、序号/时间倒退、非法
报告、采样缺口、epoch 重置；journal 年龄/媒体/drop 不变、晚到同帧识别去重、
容量/过滤/清空；真实 worker 在第二次识别阻塞时继续保留预览、撤权取消、默认
关闭与 Executor 优先关闭。实际拼图/时间窗及消费账串联确认：构图不消费，
显式模拟成功 Completed 后才消费；这不是在线模型看懂内容的证明。

## 实际命令与结果

```sh
cmake --build --preset debug -j 3 --target temporal_frame_selection_test task_perception_test layered_perception_test perception_storyboard_test significance_gating_test continuous_recognition_test continuous_capture_test runtime_service_test mirage-service
ctest --preset debug -R '^(temporal_frame_selection_test|task_perception_test|layered_perception_test|perception_storyboard_test|significance_gating_test|continuous_recognition_test|continuous_capture_test|runtime_service_test)$' --output-on-failure --output-log out/temporal-motion-selection-20261117/debug.log
cmake --build --preset debug --target mirage-boundary-check mirage-format-check
```

Debug 首轮8项及隔离共10/10，扩展重放后追加3项及隔离5/5；静态补样改为
visual_sample 后，最终10项相关测试及隔离共12/12通过。CLI help/合法/非法参数
5/5通过且未启动服务。公开头边界0违规、全仓格式检查通过。

ASAN（缓存实际为 address,undefined）语义修正前后两轮7项感知测试及隔离均
9/9通过。TSAN 按 CI 的 setarch x86_64 -R 执行4项核心相关测试及隔离6/6通过。
独立 UBSAN 7项感知测试及隔离9/9通过。完整 native-release 产品构建通过，
包含 launcher/service/tray/native/pet；4项核心相关测试及隔离6/6通过。
汇总如下（数量含既有隔离夹具）：

| 配置 | 范围 | 结果 |
| --- | --- | --- |
| Debug | 10个不同相关测试 + setup/cleanup | 12/12 |
| ASAN + UBSAN | 7个感知测试 + setup/cleanup | 9/9 |
| 独立 UBSAN | 同上 | 9/9 |
| TSAN（setarch -R） | 4个核心相关测试 + setup/cleanup | 6/6 |
| native-release | 完整产品构建；4个核心相关测试 + setup/cleanup | 构建通过；6/6 |

sanitizer/原生复现命令（在仓库根目录）：

```sh
cmake --build --preset asan -j 2 --target temporal_frame_selection_test task_perception_test layered_perception_test perception_storyboard_test significance_gating_test continuous_recognition_test continuous_capture_test
ctest --preset asan -R '^(temporal_frame_selection_test|task_perception_test|layered_perception_test|perception_storyboard_test|significance_gating_test|continuous_recognition_test|continuous_capture_test)$' --output-on-failure
cmake --build --preset ubsan -j 2 --target temporal_frame_selection_test task_perception_test layered_perception_test perception_storyboard_test significance_gating_test continuous_recognition_test continuous_capture_test
ctest --preset ubsan -R '^(temporal_frame_selection_test|task_perception_test|layered_perception_test|perception_storyboard_test|significance_gating_test|continuous_recognition_test|continuous_capture_test)$' --output-on-failure
cmake --preset tsan
cmake --build --preset tsan -j 2 --target temporal_frame_selection_test task_perception_test layered_perception_test perception_storyboard_test
setarch x86_64 -R ctest --preset tsan -R '^(temporal_frame_selection_test|task_perception_test|layered_perception_test|perception_storyboard_test)$' --output-on-failure
cmake --build --preset native-release -j 3 --target mirage-native-product temporal_frame_selection_test task_perception_test layered_perception_test perception_storyboard_test
ctest --preset native-release -R '^(temporal_frame_selection_test|task_perception_test|layered_perception_test|perception_storyboard_test)$' --output-on-failure
```

原始日志 debug-final.log、asan-final.log、ubsan.log、tsan.log 与 replay-final.txt
及 native-release.log 保留实际结果。source-sha256.json 保存变更源码与测试/产品
二进制摘要；未安装产物、重启用户服务、调用在线模型或变更生产默认。

首次专项编译误用了 JsonValue::as_bool，按 pinned mira 公共 API 改为 as_boolean
后通过；未修改依赖或降低编译告警。ASAN 既有缓存实际同时启用 address,undefined，
UBSAN 独立配置也已完成；TSAN 使用仓库 CI 的 setarch -R，本机允许且已完成运行。

静态补样语义复核后改用 visual_sample，并将 content_ready 回归改为混合两类
明确时间事件；随后重新运行 Debug、ASAN、UBSAN、TSAN 与原生专项。完整产品
构建触发既有依赖缓存重编译，存在上游告警但未失败；依赖代码和 pin 均未修改。

## 保留门禁

- [ ] Portal / Windows 实机授权源与长任务；本机合成源不能替代。
- [ ] 固定公开视频、人工动作/字幕标注、同模型同起点的内容问答与漏报对照。
- [ ] 实际供图/token/缓存/模型请求、端到端延迟和 CPU/RSS 配对。

负责人均为 Mirage 维护者；准备固定模型、授权桌面、可复位播放器和人工标注后，
以 events/motion 两个配置复跑并登记阈值。完成前 M9-30/33 保持 In Progress，
实验默认关闭，不声称完整观看、语义正确、目标帧率或端到端收益。
