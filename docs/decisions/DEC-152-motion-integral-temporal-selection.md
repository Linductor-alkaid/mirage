# DEC-152：累计运动时间选帧实验

> 同步 master 时由本地 DEC-138 重编号，避免与已合入的工作流决策冲突；此前原始验收日志保留旧编号。

> 状态：Accepted（维护者于 2026-11-17 授权推进选帧对照方向）
> 日期：2026-11-17
> 负责人：Mirage 维护者
> 工作项：M9-30/32/33；前序 DEC-120/128/132～137

## 背景与问题

时间窗选择只能选择已保留的预览；分层 CV 在识别期间采到的中间过程尚未独立
进入预览。参考 [See Now b5b428f](https://github.com/SAOS-3624/dsh-see-now/blob/b5b428f6f73a47944b695d91744bffb59d4f487d/src/pipeline.js) 的累计运动采样思路，补充产品选帧策略。
不复制其代码、HSV 算法、排布或宿主 token 公式。

## 决策

1. 默认保持 events；`--perception-temporal-selection motion` 显式启用分层采样
   owner 中的同步选帧，要求 layered。嵌入者使用 ServiceConfig / SessionOptions
   的 temporal motion 字段。没有新 worker、timer、队列、模型或采集授权。
2. 使用 pinned Mirador 的既有相邻 ChangeReport.changed_area_ratio，累加已检测
   变化块占比，饱和于 1。阈值 1、最短保留间隔 2 秒、最大间隔 10 秒为实验参数。
   首帧 bootstrap；面积占比至少 0.5 的 large_change 优先；其次 motion_integral；
   最后 maximum_gap。large_change 不等于真实切镜，积分也不等于语义重要性。
   这些是 200ms 参考采样参数，不保证不同帧率的积分或召回一致。
3. 仅成功 CV、非零已建立源 epoch、单调帧序与时间可推进；来源/几何/焦点/暂停/
   失败重置累计量。相邻有效采样间隔超过 2 秒时不跨缺口累加。取消不发布。
   候选直到预览及事件实际保留才提交选帧水位，预算/过滤失败可在后续帧重试。
4. 选中当前采样帧生成非 confirmed、无实体的 visual_sample 事件，
   temporal_keyframe=true，text 明确给出选帧原因。source epoch / 源帧号 /
   观察时间沿既有通路回传。专用 journal
   入口不修改 OCR 时间、对象、识别状态或 upstream drop 基线；dispatch 回显候选、
   保留和拒绝计数，原 Executor/comm 仍是 worker 健康事实源；共享原 8 预览/
   8MiB、256 事件/256KiB、120秒 TTL，同帧延迟识别不得重复占预览槽。
5. 复用时间窗、storyboard、自动供图和 content_ready 等待。拼图回传选帧原因。
   保留不代表已供图，工具返回不代表消费；仍仅由成功 Completed 请求记消费账。
   最大间隔保留不创建模型请求；content_ready 合并等待接受明确标记的 visual_sample，
   不把静态补样称为像素变化。普通 wait 的新事件行为仍受原工具契约约束。

## 能力路由、备选与风险

Mirador 的 change_detection.hpp 已提供变化块报告，continuous_perception.hpp
提供识别覆盖/实体事件；不提供产品历史预览选帧。本策略只组合公开报告，不新增
视觉算法或依赖缺口。kairo integration communication 指南保持现有 mailbox、
Topic 通知与 ACK MpscChannel；选择器不跨上下文共享。

只用识别事件可能遗漏过程；固定间隔忽视运动；增加 HSV/切镜实现重复视觉层。
因此先验现有报告驱动的有界策略。阈值下小文字/颜色变化仍可能漏检，光照/动画
可能误触发；保留帧不是连续观看、语义正确或动作核验。源 epoch 未建立时不选帧，
不捏造新来源。Windows 与真实视频/在线模型收益必须独立验收。

## 验证方式

固定帧/时刻重放，对照原事件选帧与累计运动策略：静态、缓慢循环运动、明显变化、
采样缺口、最短/最大间隔、失败重试和源重建；记录保留数并验证最大间隔边界，不声称问答
质量或 token 收益。用真实现有 worker 验证慢识别期间产生预览、年龄不续期、
同帧去重、容量/取消/权限/关闭及旧流程回归；Debug、ASAN/UBSAN 和适用 TSAN。
验收证据和未执行平台/模型门禁随 M9-30/33 保留。


## 设置入口补充（2026-11-17）

维护者要求可在设置中选择是否开启。原生「桌面工具」增加实验开关；同日
[DEC-153](DEC-153-managed-product-vision-resources.md) 将资源封装为产品内部职责，设置
不再暴露路径。后续按维护者要求移除保存/重新读取，切换自动调用 vision.set 合并
写入，成功后提示重启，不热切源或任务；失败回滚到服务确认值，等待冻结编辑，
沿原 revision 拒绝迟到响应，进入页面自动读取。

vision.set 增加可选 boolean temporal_motion，缺省保留已存偏好（包括旧客户端
只改资源路径）。vision.get/set 同时回显保存偏好、当前启动值和能力；旧服务缺少
这些字段时 UI 只读并提示更新。新响应三字段必须完整且为 boolean，原 v1/golden
向量保留，新增 golden v24。公开结构变更需要嵌入者重编译。

vision.temporal_motion 缺省 false；关闭时不写该可选字段以保留旧文件形状，开启时
严格写入 true。启动从设置读取，显式选帧 CLI 与 legacy 回退优先。保存的 true 在
不支持分层的启动模式下不激活，避免无法启动设置页；UI 不允许新开启，仍允许
关闭既存偏好。编译支持/源是否运行与偏好分别投影，不把保存当作已经采样。

本增量工作项 M9-30/32，沿用 M7-12 桌面设置契约；测试和原生明暗/最小窗口证据见
[设置验证](../compatibility/temporal-settings-20261117.md)。不新增并发、模型、授权
或第三方改动，不切生产默认。
