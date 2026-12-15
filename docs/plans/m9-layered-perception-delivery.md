# M9 三层视觉闭环交付计划

> 状态：In Progress
> 负责人：Mirage 维护者
> 所属计划：[Mirage 实施总计划](mirage-implementation-plan.md)
> 父工作项：M9-23/24；编号 M9-25～33 只在本文维护明细
> 前置：DEC-117/118 已交付接线；DEC-120 时间拼图实验
> 建议发布点：先实验接口，配对/目标平台门禁后再切生产默认
> 更新日期：2026-11-17

## 目标、范围与非目标

按 [DEC-121](../decisions/DEC-121-three-tier-perception-delivery.md) 建成高频 CV/
跟踪、事件驱动识别和低频任务语义闭环，降低实际识别/模型开销并保持事件和
内容任务质量。覆盖基线/账本、跟踪、识别调度、语义注意、时间证据、平台 damage、
可观测性、资源及产品默认切换。

不修改 pinned 依赖，不引入第二个 Executor、GPU 视频栈或默认 NanoTrack，不把
固定采样间隔当实得频率，不在无声音/覆盖证据时宣称完整观看。后续确认缺口按
现有反馈流程处理；本计划不隐式授权升级或直接修改 third_party。

## 设计与决策依据

- [DEC-121](../decisions/DEC-121-three-tier-perception-delivery.md) 为本计划完整契约。
- [DEC-122](../decisions/DEC-122-deferred-recognition-unknown-evidence.md) 冻结默认关闭的媒体延后/未知投影实验。
- [DEC-125](../decisions/DEC-125-layered-capture-owner.md) 冻结独立采样owner和异步产品实验接线。
- [DEC-124](../decisions/DEC-124-bounded-recognition-dispatch.md) 冻结慢识别原帧、latest、消费背压和代次屏障。
- [设计](../design/layered-visual-perception.md) 区分目标态与当前接线。
- [研究](../research/2026-10-27-layered-perception-and-video-storyboards.md) 核对 IG-VLM、VideoAgent、StreamForest、Screenpipe、PipeWire、OmniParser。
- Mirador 公共 change/ObjectTracker/ContinuousPerception 与 kairo integration
  为能力事实源；已有 resource/progress policy 和 M9-12 为发布退出门禁。

## 工作项与依赖

| 项目 | 状态/依赖 | 可验收结果 |
| --- | --- | --- |
| M9-25 | In Progress；Linux 参考契约已验证，MSVC 待验 | 两条变化基线 + 显式 sample_only 请求；同配置 bootstrap 后零 OCR/detector/融合/语义推进，采样进入/退出无盲周期；正常/失败/拒绝/取消/超时/关闭与源/策略变更测试 |
| M9-26 | In Progress；Linux保守生产配置已验，精确reuse/平台/在线A-B待验 | 按 DEC-122 交付保守媒体识别延后/未知投影与有界强制重识别；实验开关、实际调用计数、原年龄及显式精读回退；精确跨帧reuse仍需按公开契约核对，不虚构覆盖 |
| M9-27 | In Progress；25、M9-08；DEC-123首批本机验证通过；全量门禁未闭合 | ObjectTracker 外观/结构验证、几何候选、遮挡/失踪/重捕获生产接线；相似对象不串 ID、内容变化失效标签；模板/目标/搜索工作和总字节有界；公开 API 不足登记反馈 |
| M9-28 | In Progress；26/27；DEC-124～128派发、独立采样、raw ROI及旧Host迁移；DEC-154拆分期限、DEC-155增加降档恢复；Linux生产配置已验，精确覆盖/平台门禁未闭合 | CV 与慢识别分频；按候选/文字变化/低置信/布局/年龄产生有界 ROI 工作；外围重验；每源一个在途+一个 latest，过载/drop 与迟到结果明确；全生命周期/sanitizer 门禁 |
| M9-29 | In Progress；DEC-129对象注意、DEC-130批次、DEC-131多目标、DEC-155积压确认；自动语义去噪待验 | 任务焦点、重要性、对象语义与版本绑定；合并普通事件，关键屏障不过滤；按相关变化/歧义升级 Mira 推理，完成时不再轮询 capture；跨消费者隔离和标注过期测试 |
| M9-30 | In Progress；28/29、24；DEC-132时间账、DEC-133评估/收口、DEC-134时间窗、DEC-135自动供图、DEC-136内容就绪等待、DEC-152累计运动选帧实验；播放器/真实内容待验 | 内容任务状态/覆盖账本、时间窗选帧和按需拼图/ROI；证据时间、缺帧、暂停/跳播/结束区分；无音频明确；打开播放不等于看过/看完，有内容问题和不足路径验收 |
| M9-31 | Planned；25，可与26/27并行实施 | XDamage / PipeWire VideoDamage 能力探测和退化；平台类型只在 Backend；实际支持才跳静态工作，被动变化与缺 metadata 路径不中断；Windows 独立构建和对应源能力验证 |
| M9-32 | In Progress；本机有界诊断、DEC-152选帧计数及DEC-154/155会话事件记录，目标平台退出依赖28～31 | capture/CV/识别/发布/模型分别计数和时延；记录跳过原因、年龄/覆盖、drop、背压、预算、源重置与取消；复用 Executor/comm 诊断；统一常驻/峰值字节表 |
| M9-33 | In Progress；DEC-128授权Linux生产配置，完整视频/平台门禁保留 | 固定版本/模型/任务和预登记阈值，完成5/10Hz、CPU/RSS、漏报、视频理解、token/完成率 A/B；分阶段Linux生产按DEC-128开放，完整退出仍需平台/故障门禁及配置/迁移/回退证据 |

清单只在完整退出条件满足后勾选：

- [ ] M9-25 基线与 sample_only 契约验收。
- [ ] M9-26 证据/覆盖安全复用。
- [ ] M9-27 稳定目标跟踪与重捕获。
- [ ] M9-28 识别分频与 ROI 调度。
- [ ] M9-29 任务语义与注意力。
- [ ] M9-30 内容时间证据闭环。
- [ ] M9-31 平台 damage 与兼容退化。
- [ ] M9-32 有界资源与诊断证据。
- [ ] M9-33 配对验收与生产默认切换。

## 阶段与交付顺序

第一阶段 25→26：先把“采样成功”和“识别证据成功”分开，通过无盲周期和未知
投影测试。第二阶段 27→28：轻量跟踪与慢识别解耦，不能在 CV 循环中同步等待
全帧 OCR。第三阶段 29→30：任务相关语义升级和时间证据；31 在平台侧推进，
不阻断无 damage 的回退。32 随各阶段补齐，33 集中收口，不预先降低默认采样
间隔或开启每帧 detector。各阶段可独立评审/回退，不能为刷资源指标吞掉事件。

## M9-28 分步验收

1. 有界派发原语（DEC-124）：Executor worker、一个在途/待消费结果加一个 latest、
   两个像素代次槽、原帧时间/序号、完成消费背压、代次/取消/超时/异常/关闭。
   先用受控 capture host/慢 observer 验证，不在此步开启产品异步识别。
2. 采样 owner 迁移：CV 双基线与 tracker 只归采样上下文所有；识别 session 保持
   单独串行，使用原帧/代次结果重建识别基线和模板。OCR 运行期间仍处理采样，
   并验证历史/未知投影、旧标注失效及显式前台优先，禁止跨线程共享 session。
3. ROI 与产品实验接线：按候选/文字变化/低置信/年龄形成有界工作，公开空间计划
   与实际证据覆盖一致。DEC-126先交付不作覆盖承诺的raw区域观察和年龄完整巡检，
   复用默认关闭的async实验；局部身份/精确覆盖、资源峰值和质量退出门禁仍开放。
   Windows、真实桌面与模型质量/CPU/5–10Hz 配对结果作为最终退出门禁。

## 验证矩阵与退出条件

| 场景 | 必须观察到的结果 |
| --- | --- |
| 静态/微动/累积慢变化 | 采样计数推进；识别/模型调用分频；累积变化相对识别基线仍可见，不能因相邻帧相似而永久忽略 |
| 媒体/字幕/首帧全屏/短暂插入 | 启发式不作语义保证；任务相关证据不被一律抑制；缺帧/漏检/观察延迟如实统计 |
| 新候选/遮挡/相似对象/重现 | 再识别路径明确；loss 不冒充消失；有效覆盖后确认；身份与语义版本不串用 |
| 来源/尺寸/策略/权限变更 | 旧基线/计划/标注失效；重新 bootstrap；迟到结果不能复活旧对象或授权 |
| 正常/后端异常/拒绝/运行中取消/超时/shutdown | 每个 future 明确终态；不提交失败基线/覆盖；停止无悬挂、无自等待 |
| 多消费者/无用户任务/前台精读 | 独立 ACK/focus，常驻源生命周期正确，前台按需刷新不被后台节流挡住 |
| 视频任务 | 定位、播放、内容理解、覆盖评估分别验证；回答动作/字幕内容问题并说明范围，音频缺失不能推断；不足与中断有明确结果 |
| 单图/多图一次请求/拼图/ROI | 相同帧集/区间，记录 token、调用数、质量、细节升级率、延迟及资源，不能仅比较图片数量 |

5/10Hz、资源和质量阈值需在 M9-33 配对运行前登记：基线、目标硬件、模型、
任务集、测试时长、样本数及统计方法。冻结负责人 Mirage 维护者，最迟在 M9
生产默认切换前完成；未冻结/未运行的项保持 Planned，不能用单测宣称性能。

## 风险、阻塞与处理

| 风险 | 处置与解除条件 |
| --- | --- |
| MIRADOR-20261027-001 混淆 Adapter 与依赖职责 | 25 先交付不推进账本的 CV 请求；26 独立验证覆盖复用，不将25局部交付写成整个反馈已解决 |
| OCR 占满原串行 worker | 25 只证明阶段隔离，不宣称5/10Hz；28 使用 kairo 分离慢阶段并冻结帧/计划预算 |
| 跟踪/摘要错误累积 | 对象版本和覆盖校验、年龄重验、外围巡检、显式精读，配对质量门禁 |
| 平台/模型/低端设备未就绪 | 负责人 Mirage 维护者；目标设备、授权 compositor、固定模型和可复位任务就绪后按33补跑，不能标完成 |

## 验证记录

### 2026-11-18 M9-28、M9-29、M9-32 感知过载恢复

- 范围为 [DEC-155](../decisions/DEC-155-perception-progress-under-load.md)。验证滚动
  淘汰与来源缺口的确认边界、两消费者隔离、ACK 结果落盘、连续执行超时触发降档、
  坐标回映和来源尺寸变化恢复。
- Ubuntu 24.04.5 x86_64、Linux 7.0.0-43、GCC 13.3.0，`native-release` 完整产品
  构建通过，11 项业务测试及 2 项隔离 fixture 共 13/13 通过（13.89 秒）。
  工作树基于 `f83a647`，Mira `2c42627` 与 Mirador `2a9f483` 均未改变。
- 用随包 PP-OCRv5/OmniParser 执行同一隔离语料的 1600×900 与 960×540 配对。
  960 语料由 1600 的 PPM 以 Pillow BOX 等比缩小得到。第一次使用重放工具默认
  3 秒执行期限，1600 为 12/12，960 的空白控制超时（11/12）。将配对改用生产
  5 秒期限后，两档各 12/12。生产预算下全帧巡检在本次重放约 1190/1175 ms，
  只能确认两档保留测试语料中的文字、ROI 和空白门禁。证据保存于本机
  `out/perception-progress-20261118/` 的 `replay-*.json` 和 `production-*.json`。
- Linux Portal/B 站在线复测和密集小字的性能、召回门禁仍开放。维护者使用同一
  视频页与模型，在相同采样配置下比较新旧的确认推进、重复供给、识别超时和
  降档次数。发布窗口补跑 sanitizer 和 Windows 构建。当前回放无法给出真实视频
  的吞吐或小字召回保证。

```bash
cmake --build --preset native-release --target mirage-native-product \
  ppocr_pipeline_test runtime_service_test persistence_test task_perception_test \
  continuous_recognition_test layered_perception_test perception_storyboard_test \
  continuous_perception_consumer_test perception_semantics_test desktop_image_supply_test \
  temporal_frame_selection_test layered_perception_acceptance -j 7
ctest --preset native-release -j 4 \
  -R '^(ppocr_pipeline_test|runtime_service_test|persistence_test|task_perception_test|continuous_recognition_test|layered_perception_test|perception_storyboard_test|continuous_perception_consumer_test|perception_semantics_test|desktop_image_supply_test|temporal_frame_selection_test)$' \
  --output-on-failure
runner=build/native-release/tests/layered_perception_acceptance
manifest=build/native-release/share/mirage/vision/ppocrv5-mobile-v1/manifest.json
fixture=out/layered-production-20261028/real-final-1600
evidence=out/perception-progress-20261118
"$runner" "$manifest" "$evidence/production-1600.json" "$fixture"/{base,changed,blank}.ppm --production-deadline
"$runner" "$manifest" "$evidence/production-960.json" "$evidence"/{base,changed,blank}.ppm --production-deadline
```

### 2026-11-18 M9-28、M9-32 会话感知事件修复

- 范围为 [DEC-154](../decisions/DEC-154-session-perception-event-trace.md) 的排队/执行超时、
  分阶段降级、每轮事件留存和任务游标；运行时记录不包含文字、图片和工具参数。
- 环境为 Ubuntu 24.04.5 x86_64、Linux 7.0.0-43、GCC 13.3.0，
  `feat/temporal-motion-selection` 工作树基于 `f83a647`，pinned Mira `2c42627`、
  Mirador `2a9f483`。`native-release` 开启 PP-OCR、YOLO 和随包视觉资源。
- 完整 `mirage-native-product` 增量构建通过。下列 12 项业务测试与 2 项隔离
  fixture 共 14/14 通过（13.54 秒）。第一次附加 OCR 测试时旧脚本未按 DEC-137
  先声明用途，改为先走 navigation 工具并只检查 OCR 回执，随后通过。
- 重放随包 PP-OCRv5 与 OmniParser 的 1600×900 受控画面，12/12 门通过。
  报告为本机 `out/session-perception-event-trace-20261118/layered-1600.json`，
  模型 manifest SHA256 为 `ec703acaba9325c40d4e34c5ef542df63941481f9af4a6b2339aa5aee8545097`。
  仓库格式与公开头边界检查通过。
- 目标平台退出保持开放。维护者在 Linux Portal 授权和在线模型可用时重跑同一 B 站
  任务，对比排队、执行超时计数和供给/ACK；发布窗口补跑 sanitizer 及 Windows 目标
  验证。原会话缺失的事件未参与回填。

```bash
cmake --build --preset native-release --target mirage-native-product \
  ppocr_pipeline_test runtime_service_test persistence_test task_perception_test \
  continuous_recognition_test layered_perception_test perception_storyboard_test \
  continuous_perception_consumer_test perception_semantics_test model_profile_endpoint_test \
  desktop_image_supply_test temporal_frame_selection_test layered_perception_acceptance -j 7
ctest --preset native-release -j 4 \
  -R '^(ppocr_pipeline_test|runtime_service_test|persistence_test|task_perception_test|continuous_recognition_test|layered_perception_test|perception_storyboard_test|continuous_perception_consumer_test|perception_semantics_test|model_profile_endpoint_test|desktop_image_supply_test|temporal_frame_selection_test)$' \
  --output-on-failure
build/native-release/tests/layered_perception_acceptance \
  build/native-release/share/mirage/vision/ppocrv5-mobile-v1/manifest.json \
  out/session-perception-event-trace-20261118/layered-1600.json \
  out/layered-production-20261028/real-final-1600/{base,changed,blank}.ppm
```

2026-10-27：维护者批准三层方向与调研借鉴。建立 DEC-121 和本计划，M9-25
进入 In Progress；保留此前时间拼图及记忆治理工作树，不修改依赖或切生产默认。
首阶段结果、命令和限制追加在本文及对应兼容性记录。

2026-10-28（M9-25）：实现 sample_only/kSampled 和 Adapter 独立采样基线；
相邻差分与累计识别差分同时返回，采样零 OCR/detector、无融合/覆盖/语义推进，
取消/失败不提交水位，识别恢复无盲周期，companion 基线隔离。最终 Debug 相关
回归18/18，ASAN/UBSAN/TSAN 专项各6/6，原生 Release 前端/服务构建、公开边界和受影响格式检查通过；
命令、源码摘要和失败轮次见
[阶段验证](../compatibility/layered-perception-phase1-20261027.md)。MSVC 与真实
平台/资源门禁未执行，M9-25 勾选保持开放；下一阶段 M9-26 可先在已验证的
Linux 契约上推进覆盖/年龄/未知投影，最终平台证据按 M9-33 联合收口。


2026-10-28（M9-26）：接入服务实验开关（0默认关闭、100～5000ms）与媒体 CV-only
分频、未知历史对象、原识别年龄和标签失效；区外/来源/焦点/期限恢复真实识别，
显式 OCR 保持。小型 NCNN 产品 fixture 在两个后续媒体变化帧默认调用2次、
实验0次；不是预训练模型质量或 CPU/token 收益结论。最终 Debug 相关20/20，
ASAN/UBSAN/TSAN 专项各10/10，原生构建与产品专项4/4，CLI12组、公开头和
本轮格式检查通过；全仓格式仍停在既存未改文件。命令、源码摘要、失败轮次及
未执行门禁见 [第二阶段验证](../compatibility/layered-perception-phase2-20261028.md)。
M9-26 精确覆盖复用、Windows/真实平台/线上与资源门禁未关闭，勾选保持开放；
下一阶段按27→28推进对象跟踪与慢识别解耦，维持生产默认关闭。


2026-10-28（M9-27 / M9-08）：DEC-123将公共ObjectTracker接入后台原worker，
预算8目标/64KiB池、单目标1MiB验证工作，近邻外观/失踪/重捕获与几何候选
分别报告；歧义/预算/新候选同帧重识别，前台隔离、来源/策略/实例重置和停止
释放闭合。首次验证失败亦失效旧标签，跟踪位置不签发引用、不刷新文字年龄。
ASAN还揭示已settled前台请求的收尾窗口误阻后台准入，新增显式完成可见性并
补24轮切换回归。最终Debug21/21、ASAN/UBSAN/TSAN各11/11、原生5/5、CLI16组、
公开头和本轮格式通过；全仓格式既存失败保留。源码/命令/失败轮次和范围见
[第三阶段验证](../compatibility/layered-perception-phase3-20261028.md)。M9-27仍
In Progress：运动补偿/远距离重捕获/结构联合身份、平台及资源门禁未关闭。
下一步按28分离慢识别、建立有界ROI/latest调度，生产默认仍关闭。


2026-10-28（M9-28第一批）：按DEC-124交付私有慢识别派发原语，每源一个在途/
待消费结果与一个latest，两份≤10MiB原帧槽；普通替换不取消在途识别，消费背压、
原帧时间/代次、迟到屏障、后端异常/拒绝/期限/取消/关闭已验证。首轮TSAN暴露
Adapter锁内调用start_worker的反向锁序，改为锁外启动并补重复注册/提前关闭回归。
最终Debug相关22/22，ASAN/UBSAN/TSAN各6/6，原生前端/服务构建与新专项3/3；
新专项269断言，格式/公开边界通过，全仓格式既存失败保留。命令、摘要、失败轮次
与未执行项见[第四阶段验证](../compatibility/layered-perception-phase4-20261028.md)。
本原语尚未接入产品主循环；CV/tracker owner迁移、ROI/外围重验与实得频率/质量
继续按本项第2/3步推进，M9-28保持In Progress，生产默认不变。


2026-10-28（M9-28第二批）：按DEC-125接入默认关闭的独立采样/异步识别实验。
采样owner持双签名、模板和journal，OCR经原Host串行执行；原帧时间/尺寸回流，
后续帧当前语义未知。真实pipeline阻塞OCR时CV推进，静态额外CV不增加OCR/事件；
前台精读、短暂停顿、来源/焦点/尺寸、取消/超时/拒绝和关闭已覆盖。接线发现并
修复取消token强引用Job占满像素槽、worker退出准入未必关闭，以及保留观察token
延迟平台session释放；均有专门反例，无预算放宽或依赖修改。最终Debug23/23，
ASAN/UBSAN/TSAN各11/11，原生前端/服务与专项6/6，Release关闭专项连续12轮，
CLI9组、本轮格式/公开边界通过，全仓格式既存失败保留；
[第五阶段记录](../compatibility/layered-perception-phase5-20261028.md) 提供源码摘要、
失败轮次和未执行项。M9-28继续In Progress：下一步ROI/外围重验、精确历史对象/
当前覆盖投影和平台/资源/视频质量门禁，保持生产默认关闭。


2026-10-28（M9-28第三批）：按[DEC-126](../decisions/DEC-126-selective-regional-recognition.md)
接入async实验的能力选择与一个有界raw ROI；完整识别包含可用YOLO，文字/检测hint
分别选能力，未知组合。局部结果不融合/不推进覆盖或时间实体，只输出未确认历史观察；
局部签名和内容摘要分别抑制重复识别/通知，完整年龄和外围巡检保持。最终验证见
[第六阶段记录](../compatibility/layered-perception-phase6-20261028.md)。M9-28保持
In Progress，局部身份/精确coverage、历史对象/任务注意力和平台/资源/视频质量门禁
继续开放，生产默认关闭。

本批收口：完整串行相关回归Debug23/23、ASAN/UBSAN/TSAN各11/11、native5/5；
只读缓存诊断补齐后，最终源码在上述5配置的直接专项各7/7。native前端/服务
重链接、18份C++格式和公开边界通过；早期并行矩阵超时/测试空事件失败及全仓
既存格式失败均保留在第六阶段记录，未扩大timeout、未修改依赖或切默认。


2026-10-28（能力验证启动）：维护者要求验证已接入能力。在M9-28/33范围增加本机
预训练PP-OCRv5/OmniParser只读受控重放，复用已有验证过的模型manifest和公开
文字/本地表单。核对真实调用/裁剪/原坐标、自动路由与静态去重；记录失败与实际
耗时，不以少量样本替代视频理解或5/10Hz质量/资源A-B。该验证不安装/重启用户
服务、不改变实验默认。结果追加第六阶段记录和本计划。

能力验证收口：真实权重初次9/10发现文字框边缘量化误判，补8px有界路由容差、
交叠/混合框与32-hint不足回退后10/10；中英文/小字/2×文本质量4/4，独立X11
像素/融合标注2/2及6目标坐标通过。常规Debug/ASAN/UBSAN/TSAN/native各7/7，
测试同步竞态已修，原大图TSAN下CV预算退化作为独立压力条件保留。详情见
第六阶段记录的“预训练权重能力验证”，未将小样本收益或压力退化改写为5/10Hz、
广域召回率、视频理解或资源门禁完成。

2026-10-28（M9-25/27/28分辨率策略）：维护者要求各层在精度允许范围内降分辨率。
按[DEC-127](../decisions/DEC-127-layer-specific-image-resolution.md)实施独立320最长边
灰度CV工作图，跟踪/几何/签名统一坐标并回映；小模板排除、源尺寸屏障、区域去重与
年龄巡检保留。OCR/YOLO模型尺寸暂不调低；受控分辨率对照出现高置信度文本变化，
保留失败结果。新增640/1600真实模型重放，暴露并修正按固定像素路由/裁剪的问题。
验证结果和未执行项见[第七阶段记录](../compatibility/layered-perception-phase7-20261028.md)。
本项保持In Progress；维护者在M9-33补跑目标平台长任务、配对CPU/RSS/漏报、视频
覆盖及旧Host双分辨率契约后才能迁移生产默认。

2026-10-28（生产开放授权）：维护者明确要求旧Host迁移、完整性能/精度验收与生产
默认切换并提交。[DEC-128](../decisions/DEC-128-layered-perception-production-profile.md)
冻结Linux分阶段生产配置、回退及本机配对门槛，Windows在目标平台证据前保持legacy
默认。M9-28旧Host迁移、M9-32资源诊断与M9-33本机配置进入本轮收口；精确复用、
任务相关语义、完整视频/音频、Portal/Windows门禁不因此勾选。默认值/资源失败和
实际验收见[生产记录](../compatibility/layered-perception-production-20261028.md)。

## Linux生产配置（2026-10-28，DEC-128）

旧Host的变化/准入/跟踪迁移至最长边320的CV图，原图能力缓存契约不变。Linux
生产默认启用独立采样、200ms周期、5000ms完整巡检与有界跟踪；稳定CLI及legacy
回退见[使用示例](../examples/layered-visual-sampling.md)。识别在途的相同工作按
最后实际接纳帧去重，独立4KiB签名保留累计缓慢变化；不生成识别证据或续期。

[生产验收记录](../compatibility/layered-perception-production-20261028.md)记录
精度、5/10Hz资源、旧Host缓存/坐标回归、取消/关闭和五配置门禁及实际失败。
这是M9-28/32/33的本机配置增量；完整视频/音频、在线token/完成率、Windows
和Portal长任务未由此次重放证明。Windows保持legacy默认，负责人与补跑条件
仍为Mirage维护者在目标会话/CI及固定任务语料可用后执行。

## M9-29首增量启动（2026-10-28）

按[DEC-129](../decisions/DEC-129-versioned-task-attention.md)扩展消费者局部focus，
绑定已完成请求的对象版本、跟随已确认移动，失效恢复全局并明确唤醒等待。沿用
现有快照/取消和串行任务owner，不改变识别分频。完成后追加专项证据；多目标
重要性、普通事件合并、跨未知帧精确继承及内容时间账本继续开放。

M9-29首增量收口：版本认证、移动跟随、失效后全局回退与等待明确中断、双消费者
隔离、工具参数和自动供给已交付。完整Debug120/120，ASAN/UBSAN/TSAN/native
专项各11/11，服务/原生前端构建及公开边界/格式通过。首轮夹具失败与修正、源码
hash、命令及未执行范围见[注意力验收](../compatibility/versioned-task-attention-20261028.md)。
M9-29整体仍In Progress，多目标重要性与跨未知帧精确继承继续开放；
M9-30内容覆盖账本/实际视频内容验收未因focus接线关闭。


## M9-29普通事件批次增量（2026-10-28）

按[DEC-130](../decisions/DEC-130-lossless-event-batching.md)接通模型supplier的
无损窗口表示。位置/外观事件不能安全当成纯移动，故保留每次观察，仅省重复
身份/类型/文本；最多8样本/行、16行、事件7000B、完整供给8192B。内容变化、
出现/消失和来源屏障独立提交；截断仅消费实际完成请求内的连续前缀。

受控25次观察从25行/6792B变为4行/3798B，全量恢复逐次字段；真实supplier测试
覆盖失败重供给、外层8KiB裁剪与ACK。实际构建/回归、首轮Release诊断及未执行
范围见[批次验收](../compatibility/lossless-event-batching-20261028.md)。多目标重要性、
按任务语义抑制/升级、跨未知帧精确继承及M9-30内容时间账本仍开放，不能将
序列化收益当成在线LLM调用、视频理解或M9退出验收。


## M9-29多对象显式重要性增量（2026-10-28）

按[DEC-131](../decisions/DEC-131-multi-object-wake-priority.md)推进最多4对象及
wake/observe显式优先级，逐引用认证、整组原子重验；准确observe身份的位置/
外观变化可延后wait唤醒，所有事件仍自动供给，关键/未知/非目标保持唤醒。
任一失效则整组恢复全局，不新建后台任务、队列或图像缓存，预算保持。

本轮实现与实际门禁见[专项验收](../compatibility/multi-object-wake-priority-20261028.md)。
M9-29继续In Progress：自动任务语义去噪/推理升级与跨未知帧精确继承未交付；
M9-30内容时间账本、真实视频/音频及在线模型收益继续开放。


## M9-30实际供图时间证据首增量（2026-10-28）

按[DEC-132](../decisions/DEC-132-delivered-visual-evidence-ledger.md)接通已完成模型
请求的历史供图账：请求guard/工件身份/来源段匹配才计数，32样本元数据窗口，
稀疏span/间隔/年龄、截断和来源/权限/gap中断自动随下一请求供给。文字、播放
状态、失败/未完成/缺图/预算扣留均不能推进，不增加图像保留或后台调用。

[专项验收](../compatibility/delivered-visual-evidence-20261028.md)记录实际矩阵及
原始失败。M9-30整体继续In Progress：本阶段只交付证据子状态与基础账，播放器
身份/进度/暂停/跳播/结束、按任务内容评估与完整视频验收继续开放；不把稀疏帧
呈现误报为观看完整或语义理解。M9-29自动语义与跨未知帧继承门禁保持。


## M9-30显式内容评估与产品收口增量（2026-10-28）

按[DEC-133](../decisions/DEC-133-grounded-content-task-assessment.md)连接已完成供图
引用、不可降级的显式范围和有界assessment。只有有效片段评估才能成功；完整视频、
声音、未评估或来源失效返回不足/失败。模型自由终答不能替换片段评估并扩大范围，
取消/原动作失败优先，不新增worker、缓存或LLM调用。预算保持，见
[协议示例](../examples/grounded-content-assessment.md)与
[配置矩阵/失败记录](../compatibility/grounded-content-assessment-20261028.md)。

M9-30继续In Progress：模型漏声明/意图解释、回答语义正确性尚未独立验证，播放器
覆盖和真实视频/声音/在线模型验收仍开放。该增量不表示用户的完整视频目标已可完成；
M9-29自动语义去噪与跨未知帧精确继承也未关闭。


## M9-30观察时间窗拼图增量（2026-10-28）

按[DEC-134](../decisions/DEC-134-observer-window-storyboard-selection.md)接通window_ms
与max_frames，一次从现有缓存选择2–4张未完成消费的时间分散帧；原frame_ids模式
兼容。不额外采集/推理，复用实际供图认证、PNG预算及源/gap屏障，失败可重试，
ACK失败也不重复选择已完成样本。协议与矩阵见
[示例](../examples/observer-window-storyboard.md)及
[验收](../compatibility/observer-window-storyboard-20261028.md)。

M9-30保持In Progress：时间窗不代表语义覆盖或播放器区间；ROI/真实视频/在线模型
精度与成本、播放起止和声音来源、模型主动声明与意图一致性仍未验收。M9-29自动
语义去噪、跨未知帧精确继承不因本增量关闭。


## 减少内容取图往返（2026-10-29）

M9-30/29按[DEC-135](../decisions/DEC-135-content-automatic-visual-supply.md)在既有
模型请求按需自动供图；begin显式auto_storyboard=true，观看提示推荐使用。共享
现有低清拼图和消费账，5秒门禁、待图重试、预算/评估/来源停止，不增加采样或
后台模型请求。旧手动模式默认保留，自动图退役旧输入引用并明确披露。

[受控对照与矩阵](../compatibility/automatic-content-visual-supply-20261029.md)验证
同两帧模型请求4→3、取图工具1→0、图片数不变；不宣称全任务相同比例或真实
token收益。M9-30/29保持In Progress，模型声明/真实内容正确性、播放器/声音、
自动语义去噪/未知帧继承与目标平台门禁继续开放。


## M9-30/29内容就绪等待增量（2026-10-29）

按[DEC-136](../decisions/DEC-136-content-ready-wait.md)把自动供图冷却和候选不足时
的媒体关键帧唤醒合并在同一次有限工具调用中。wait的until=content_ready保持原
事件日志/Completed ACK，非媒体/失效优先；原event模式兼容。明确事实位沿两条
实际媒体生产路径和JSON保留，不使用文字启发式；无新增采图或模型/后台任务。
[验收](../compatibility/content-ready-wait-20261029.md)记录可控时间、真实工具交接、
失败修正及最终矩阵。M9-30/29继续In Progress，语义去噪、真实模型收益和播放器/
声音/完整内容覆盖、目标平台验收没有因本增量关闭。负责人：Mirage维护者。


## 最新同类视频会话复盘（2026-10-29）

[复盘](../analysis/m9-video-session-comparison-20261029.md)对照5条留存B站任务：最新
相对10月27日显式capture仍8次，模型22→33、累计88.266→174.044秒，宿主failed；
content/storyboard/vision.wait均未调用，不能作为DEC-132～136的真实收益验收。
确定的交付遗漏是实际产品载体mirage-tray仍为10月27日旧产物，前次只构建独立
service和native；本轮已补链接托盘并核对新功能标记，未启动服务或重放任务。
因缺少历史loaded-image/build ID，运行版本归因仍需实证。40KiB工具展示预算耗尽，
两条失败详情丢失；优先跟踪实际入口构建/版本证明、内容闭环采用和有界诊断保留。
M9-29/30/33保持In Progress，负责人Mirage维护者；补跑条件为新产品进程及同模型/
同起点的实际任务，不能用本次补构建替代业务/视频/成本验收。


22:54跟进：[同页后续](../analysis/m9-video-session-comparison-20261029.md)已核对实际
/proc映像为补构建后的新托盘；宿主ok，但模型74次、capture计时41次。过程投影
停在早期，不能按可见工具数当全程或断言新内容工具全程未用；分类40KiB与核验
回写总64KiB规则不一致需优先受控复现。两条可见子树失败为旧snapshot引用过期。
完整效果验收继续开放，不用新运行版本或ok状态替代内容/成本验收。

## 最新会话问题修复（2026-10-30，本机修复完成）

按 [DEC-137](../decisions/DEC-137-session-evidence-and-task-purpose.md) 修复工具分类预算
导致过程冻结、同代多子树展开与生产用途漏声明。复用既有产品聚合构建目标。
负责人 Mirage 维护者；可控回归、消毒器及完整产品构建通过，见
[验收](../compatibility/session-evidence-and-task-purpose-20261030.md)：完整矩阵Debug
121/121、其他四配置14/14；补验实际入口截断顺序后最终五配置专项各9/9。
源码/产物摘要、失败修正与兼容边界已同步。
M9-29/30/33 的真实内容正确性、在线成本与跨平台验收仍开放。


## 2026-11-17：累计运动时间选帧（M9-30/32/33）

同日产品资源封装修正（M7-12/13、M9-30 本机资源与设置增量 Completed）：按维护者要求和
[DEC-153](../decisions/DEC-153-managed-product-vision-resources.md)，移除用户清单配置，
由 Mirage 自动管理随包资源；历史路径不覆盖内置模型，功能偏好独立保存。
Debug/native 各6/6、ASAN/UBSAN 5/5，实际产品19/19，覆盖旧配置、真实开关/重启
及坏包拒绝；见[资源封装验收](../compatibility/managed-vision-20261117.md)。M9完整门禁保留。

同日设置交互收敛（本机 UI 增量 Completed）：只保留可调整选项，移除资源状态、保存/重新读取及
权限刷新。开关自动保存，失败回滚；进入页面自动读取，不覆盖在途写入。平台不支持
记住系统授权时隐藏该分组。原生 view 与夹具3/3，实际产品21/21，明暗/最小窗口及
失败提示已确认。沿用 DEC-153，验收见[设置自动保存](../compatibility/settings-autosave-20261117.md)。

维护者授权推进 See Now 调研中的累计运动选帧方向。按
[DEC-152](../decisions/DEC-152-motion-integral-temporal-selection.md)，在现有分层采样
owner 内使用 Mirador 相邻变化块比例，增加默认关闭的预览保留实验，复用时间窗、
自动供图和 Completed 消费账。事件与预览有界，识别状态和证据年龄不受选帧更新。

本轮验收：固定像素/时刻选帧对照、慢识别期间预览、容量/源屏障/取消/关闭、旧模式
回归及 sanitizer；准确结果见
[验证记录](../compatibility/temporal-motion-selection-20261117.md)。M9-30/33 保持
In Progress；真实视频问答、在线 token/CPU/RSS 和 Portal/Windows 门禁需维护者在
固定模型、授权桌面与相同起点准备后补跑，未执行前不切默认、不宣称质量收益。


2026-11-17（M9-30/32 设置补充）：维护者要求在设置选择是否开启。按 DEC-152
补充把开关接入原生桌面工具、vision.get/set、设置合并写回和启动读取，区分保存/
当前/支持状态，重启生效，CLI 优先。兼容旧消息、错误/缺字段和失败保留已验证；
[设置验收](../compatibility/temporal-settings-20261117.md)保留实际测试、私有产品
重启与明暗/最小窗口截图。M9真实内容/跨平台门禁仍开放，不切生产默认。
