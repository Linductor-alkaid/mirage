# Mirage

[![ci](https://github.com/Linductor-alkaid/mirage/actions/workflows/ci.yml/badge.svg)](https://github.com/Linductor-alkaid/mirage/actions/workflows/ci.yml)

Mirage 是基于 [Mira](https://github.com/Linductor-alkaid/mira) 构建的 Linux / Windows
桌面端产品：为 Mira Agent Harness 提供完整的 PC 运行环境、桌面交互能力与产品界面，并
通过 Mira 锁定的 [Mirador](https://github.com/Linductor-alkaid/mirador) 处理桌面
截图与局部图像的 OCR、目标检测和几何结构。视觉会话、缓存重置和历史帧保留由 Mira 管理，见 [DEC-160](docs/decisions/DEC-160-agent-perception.md)。

设计文档：[docs/design/Mirage：Linux - Windows 桌面端设计方案.md](docs/design/Mirage：Linux%20-%20Windows%20桌面端设计方案.md)。

已采用 EUI-NEO 原生前端；旧 TS/CEF 与 Web 调试桥已按 DEC-037 退役。构建并打开：
`cmake --preset native-release`，
`cmake --build --preset native-release --target mirage-native-product`，
`./build/native-release/apps/mirage start`。
需要 YOLO 图标检测时，配置阶段增加
`-DMIRAGE_YOLO_MODEL_DIR=/absolute/path/to/converted-models`；该目录须包含
`packaging/vision/yolo.lock.json` 锁定的 `validated_ui.param` 和 `validated_ui.bin`。
原生预设默认编译 YOLO 后端，但只有提供模型目录才会将权重、detector 清单及许可证
加入构建与安装包；运行时不会下载。检测在视觉标注请求中按需执行，见
[YOLO 接入说明](docs/compatibility/yolo-mirage-integration-20261016.md)。
托盘内嵌 Agent Runtime，持有独立前端子进程；窗口关闭保留任务，托盘退出有活动工作时
要求确认。无在线托盘不能打开前端，Linux 需要 SNI 通知区宿主。模型设置与无屏幕通用
harness 已接入。Linux 会话已接结构化桌面工具；模型设置开启“识图”后，可逐次授权
display/window/ROI 截图并将 PNG 送入下一轮模型输入，见
[M7 验收范围](docs/compatibility/desktop-image-supply-20261009.md)。
普通键鼠返回执行事实，在状态依赖和任务边界观察；业务条件可选，显式必需条件未满足或
执行/释放不确定时不能进入成功终态。物理点击默认本地平滑接近并到达重验，无模型时间参数，
范围与平台限制见 [DEC-110](docs/decisions/DEC-110-continuous-input-and-device-compatibility.md)。Linux X11 的激活、文本回显与提交落盘已取证，见
[动作后核验](docs/compatibility/post-action-verification-20261009.md)。
真实 OCR/SoM 已交付 Linux 首增量；在线模型选号、宿主与 Windows/安装包验收继续推进，见
[原生前端说明](apps/native/README.md) 与 [DEC-045](docs/decisions/DEC-045-tray-runtime-owner.md)。

## 仓库结构

```text
mirage/
├── apps/          # 可执行入口：cli、service、tray、native（EUI）
├── runtime/       # Mira Host、Runtime Service、IPC、持久化、权限
├── desktop/       # 跨平台 Desktop Environment（Provider 接口与 Observation）
├── platform/      # Linux（AT-SPI2 / X11 / Wayland）与 Windows（UIA / Win32）后端
├── integration/   # pinned mira / mirador / mcp 的适配边界
├── tests/         # 测试（自研轻量 harness，ctest 标签驱动）
├── third_party/   # pinned 依赖：mira（内含 mirador）、UI 专用 eui-neo（git submodule）
└── docs/          # 设计、决策、计划、规范与验证记录
```

依赖方向固定为 `apps/ui -> runtime -> desktop -> platform`，`integration` 是 pinned
依赖的唯一边界层。规则详见根 [AGENTS.md](AGENTS.md) 与
[docs/project/project-standards.md](docs/project/project-standards.md)。

## 构建

依赖以 pinned submodule + `dependencies.lock.json` 锁定，configure 时自动校验
commit（[DEC-001](docs/decisions/DEC-001-dependency-pinning.md)）：

```bash
git submodule update --init --recursive   # 或依赖 configure 时的自动同步
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/apps/mirage --version
```

可用预设：`debug`、`release`、`asan`、`ubsan`、`tsan`（sanitizer 覆盖源码树内构建的
依赖目标）。快速开发使用 `native-release` 产品增量构建及相关非 sanitizer 测试，
不配置、构建或运行 san 系列；ASAN/UBSAN/TSAN 只在发版前执行。
普通 push/PR CI 运行 debug/release，发版前手动运行 CI 并开启 `release_validation`
恢复完整五预设矩阵。注意：内核 ASLR 熵较高时 TSan 可能报 `unexpected memory mapping`，用
`cd build/tsan && setarch $(uname -m) -R ctest` 运行即可（见
[M1 验证记录](docs/plans/m1-mira-host.md)）。离线/CI 只校验模式：
`cmake --preset debug -DMIRAGE_FETCH_DEPENDENCIES=OFF`。

Linux 默认复用 Mira 的 PNG 适配器。构建需要系统 libpng ≥ 1.6（Ubuntu 的
`libpng-dev`）。没有 libpng 的构建可设 `-DMIRAGE_WITH_MIRA_PNG=OFF`。

X11 Backend 测试（M2-02 起）需要本机有 Xvfb：`sudo apt install xvfb`，或无 root
时将发行包提取到用户前缀并导出 `MIRAGE_XVFB=<路径>`（定位顺序
`$MIRAGE_XVFB` → `$PATH` → `~/.local/mirage-sysroot/usr/bin/Xvfb`；缺失时
`x11_backend_test` 响亮失败而非跳过，[DEC-015](docs/decisions/DEC-015-linux-backend-dependencies-and-event-loop.md)）。

Linux 桌宠与桌面工具的整窗避让（M8-06，
[DEC-103](docs/decisions/DEC-103-pet-desktop-exclusion.md)）需要 `libxres-dev`、
`libxext-dev` 和支持 X-Resource 1.2 / Shape 的 X server。缺少这些能力时，运行中的
桌宠会使相关桌面工具明确拒绝，不能以标题或 PID 白名单绕过；未启动桌宠的嵌入不受影响。
本增量仅验证 X11，原生 Wayland/Portal 和 Windows 保留独立门禁；这些环境如需使用
桌面工具，可先从托盘停止桌宠，避免呈现排除能力缺席导致拒绝。
直接 IPC `desktop.observe` 也执行排除与恢复；配置 pet owner 的视觉请求需要启用
本地 OCR 管线，在排除后新采集，仅有缓存视觉注册表时明确拒绝。

Windows Backend 编译门禁（M4-01 起，[DEC-017](docs/decisions/DEC-017-windows-backend-toolchain-and-event-loop.md)）：
在 Linux 主机上用 MinGW-w64 交叉构建平台子集——无 root 时按用户前缀引导
（`apt-get download g++-mingw-w64-x86-64` 及其依赖 + `dpkg -x` 到
`~/.local/mirage-mingw`），然后：

```bash
export MIRAGE_MINGW_PREFIX=~/.local/mirage-mingw
cmake -S . -B build/win64-cross -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-x86_64.cmake \
      -DMIRAGE_FETCH_DEPENDENCIES=OFF
cmake --build build/win64-cross --target mirage_desktop mirage_platform win32_backend_test
```

交叉构建只证明「可以编译」（工程规范第 7 节证据分级）；运行取证来自 CI 的
MSVC windows 作业（platform 子集 + 可运行测试）与维护者 Windows 机器。
MSVC 为产品主工具链，MinGW-only 的代码不被接受。

## 运行 Runtime Service 与 CLI（M1）

后台 Runtime Service 经 Local IPC 服务于 CLI / GUI（[DEC-007](docs/decisions/DEC-007-local-ipc-and-runtime-service.md)）：

```bash
mkdir -p /tmp/mirage-demo && printf hello-mirage > /tmp/mirage-demo/note.txt
./build/debug/apps/mirage service start \
    --read-root /tmp/mirage-demo           # 拉起 mirage-service 并等待就绪
./build/debug/apps/mirage service status
TASK=$(./build/debug/apps/mirage task submit \
    --goal "read a file and run a shell command" \
    --read /tmp/mirage-demo/note.txt --exec "printf hello-mirage" | cut -d' ' -f2)
./build/debug/apps/mirage task list
./build/debug/apps/mirage task inspect "$TASK"
./build/debug/apps/mirage task cancel "$TASK"   # 运行中任务可随时取消
./build/debug/apps/mirage service shutdown
```

M1 任务由 Service 内的宿主侧驱动循环按提交的有序 steps（`--read` / `--exec`）确定性
推进。文件读取强制 `--read-root` 读范围（未声明时拒绝一切读取，越界/symlink 逃逸
fail closed），命令执行有长度/时长/输出预算并支持协作取消；范围、预算与取消语义见
[DEC-009](docs/decisions/DEC-009-provider-scope-budget-cancellation.md)。

Desktop Permission 判定（`RULE-05`，[DEC-010](docs/decisions/DEC-010-m1-permission-framework.md)）
在每一步动作副作用前生效，默认策略为读取与执行放行、写入拒绝。可用
`service start --perm CAPABILITY=allow|confirm|deny`（可重复）调整，配
`--confirm allow|deny` 选择确认挂点结果（默认拒绝，确认 UI 属 M5）：

```bash
./build/debug/apps/mirage service start \
    --read-root /tmp/mirage-demo \
    --perm process.execute=confirm --confirm allow
```

被拒绝的步以 `permission_denied` 结算并在 `task inspect` 中显示
`perm=denied` / `perm=confirmation_rejected`；放行的步显示 `perm=allowed` /
`perm=confirmed`。M1 拓扑仍限开发与测试用途
（[DEC-008](docs/decisions/DEC-008-m1-environment-binding-and-reference-providers.md)）。

### 本地配置与任务恢复状态（M1-07）

Mirage 自有状态经 `runtime/persistence` 落盘
（[DEC-011](docs/decisions/DEC-011-m1-local-state-persistence.md)，schema v1
JSON + 原子写入）：

- **任务恢复状态**：`task-recovery.json`，默认在
  `$XDG_STATE_HOME/mirage/`。任务结算与停机时写入快照，服务重启后历史任务
  仍可 `task list` / `task inspect` 观察（对已恢复任务 `task cancel` 以
  `invalid_state` 拒绝）。`service start --state-dir DIR` 换目录，
  `--no-recovery` 关闭。
- **本地配置**：`service.json`，默认路径 `$XDG_CONFIG_HOME/mirage/`（M1 仅
  显式加载）。`service start --config PATH` 以文件为基线，命令行旗标逐项
  覆盖；文件损坏时启动失败（fail closed），恢复文件损坏时降级运行并告警。

持续集成见 [.github/workflows/ci.yml](.github/workflows/ci.yml)：格式与公共头
边界检查 + `debug` / `release` / `asan` / `ubsan` / `tsan` 预设矩阵（TSan 在
runner 上以 `setarch -R` 关闭 ASLR 运行），依赖以 verify-only 模式在
configure 阶段校验锁定。

## 开发流程

计划与进度见 [docs/plans/mirage-implementation-plan.md](docs/plans/mirage-implementation-plan.md)，
架构与产品默认值决策见 [docs/decisions/](docs/decisions/)，依赖（mira / mirador）问题反馈见
[docs/dependency_feedback/ledger.md](docs/dependency_feedback/ledger.md)。提交与 MR 规范、
验证证据要求见 [docs/project/project-standards.md](docs/project/project-standards.md)。

### 默认 OCR 与编号图（M7-13 / M7-14）

Linux 原生产品的 `native-debug/release` 预设默认封装已验证的 Mirador、ncnn CPU 和
PP-OCRv5 mobile 资源，首次启动自动加载，无需填写模型清单或安装推理环境。资源仅在
构建期按固定提交和哈希获取，运行期离线使用；包内包含模型、字典和许可证。
自定义资源可在「设置 → 桌面工具」保存并重启托盘，显式空清单保持关闭。headless
开发服务仍用 `mirage-service --ocr-manifest PATH` 显式启用。默认增加
`desktop.vision.ocr`，并为 visual observation 接入单显示器 PP-OCR 管线。
正式 pin 的公开语料字符/位置复验 4/4，见
[正确性记录](docs/compatibility/real-ocr-correctness-20261009.md)；默认包供应链见
[资源审计](docs/supply-chain/bundled-vision-20261011.md)，资源格式见 [DEC-057](docs/decisions/DEC-057-real-ocr-composition.md)。

支持图片的模型同时获得 `desktop.vision.mark`，同源编号图可按全局像素 ROI 裁剪。
允许桌面修改且 Backend 支持完整输入时获得 `desktop.vision.click`：使用本轮 scope、
编号、epoch 和窗口 ID，点击前核对新截图、几何与前台，动作后强制新观察。
编号不声明交互语义；严格像素核对会拒绝动画。契约见
[DEC-058](docs/decisions/DEC-058-scoped-visual-marks.md)，范围见
[验证记录](docs/compatibility/scoped-visual-marks-20261010.md)。

明确未派发的参数拒绝可以在重新观察后修正；错误回执会指出字段名，并保留可解析的
action_id。历史中的失败卡片不会把后续已验证的纠正再次判失败。编号超预算时按提示
缩小 ROI；空编号不能作为目标。未知或不确定输入仍需核验/接管，详见
[恢复验收](docs/compatibility/desktop-rejection-recovery-20261011.md)。

Linux X11 Backend 另支持 `desktop.vision.scroll` / `desktop.vision.drag`（M7-09）：
滚动使用当前编号及两轴离散步数，总量最多 16；完整左键拖拽使用同 scope 起点/
终点编号，最多 2048 像素、16 段、1 秒，取消或超时仍释放自有按钮。继续要求
新截图重验和固定后条件；派发不等于任务成功。首增量及其他平台限制见
[验收记录](docs/compatibility/bounded-scroll-and-drag-20261010.md)。
原生 GTK 滚动与分隔条效果已[另验](docs/compatibility/gtk-pointer-effects-20261010.md)；
原生列表 XDND 已在系统 XRes 可用时通过[正负验收](docs/compatibility/x11-native-dnd-20261010.md)。
缺少 XRes 时安全拒绝；用户 Xorg 的滚动、重排、禁用与取消已分别
[取证](docs/compatibility/user-host-gtk-pointer-20261011.md)，间歇守卫拒绝原因与其他平台仍待验。

动作可预先声明 `verify_kind=visual_text_exists` 与 `expected_text`，随后用新截图/OCR
核验目标窗口内唯一文本命中（confidence ≥ 0.8）；`desktop.action.verify` 只读重验
原条件，不重新输入。受控真实 Xvfb Canvas 四类文本与画面不变负例 5/5，契约见
[DEC-059](docs/decisions/DEC-059-visual-text-postconditions.md)，范围见
[Canvas 验收](docs/compatibility/visual-text-canvas-20261010.md)。用户宿主与无闭合
轮廓图标装配仍待验；本地模板与在线选号增量见下文。

无文字闭合区域可在清单中显式设置 `"geometry_marks": true`（缺省关闭），让
`desktop.vision.mark` 复用 Mirador 几何提案生成编号。只接受面积不超过整帧 1/4 的
几何候选，不赋予按钮/交互语义；普通 OCR 和业务后条件仍使用原路径。受控 Xvfb
两个无文字目标与不重绘负例已验，见
[DEC-060](docs/decisions/DEC-060-geometric-visual-marks.md)和
[几何编号验收](docs/compatibility/geometric-visual-marks-20261010.md)。
可另在清单中配置审核过的 `templates`，以本地 BGRA8 patch 匹配闭合几何候选。
编号映射中的 `template_id` 表示唯一外观匹配；点击仍使用当次 scope/编号。受控 Xvfb
双模板、位置交换与不重绘负例已验，配置见
[资源说明](docs/supply-chain/visual-template-resources-20261010.md)，边界见
[DEC-061](docs/decisions/DEC-061-geometric-template-resources.md)和
[模板验收](docs/compatibility/geometric-template-resources-20261010.md)。
MiniMax-M3 已实际从公共编号图区分两个图案，位置交换和不重绘门禁 3/3，见
[在线 Canvas 验收](docs/compatibility/online-visual-canvas-20261010.md)。候选没有模板
身份提示；不重绘时宿主拒绝成功回答。无闭合轮廓图标、用户宿主、跨主题/尺度与
其他在线模型仍待验。


高分辨率显示器上的小窗口可在清单显式设置 `"roi_capture": true`（缺省关闭）：
窗口范围或 mark crop 在采集前生效，编号、全局坐标和点击前像素重验使用同一 ROI。
owner 可为后条件装配局部 OCR，保留物理显示器身份与原预算；默认全屏路径不变。
契约见 [DEC-063](docs/decisions/DEC-063-regional-visual-pre-capture.md)，
[4K 局部验收](docs/compatibility/regional-visual-capture-20261010.md)单独记录证据。
该范围不声明全屏 4K、任意 DPI、跨屏窗口或原生 Wayland 支持。


2026-10-11（M7-12）：产品托盘已显式探测 Linux 桌面 Provider；新增桌面工具设置、
持久化 OCR 清单与统一启动器传递。DEC-068 后普通 native 产品默认带固定视觉包；首次启用、
坏资源恢复和平台范围见[原生使用说明](apps/native/README.md#桌面工具预览m7-12--linux-xorg)。
实际原生 MiniMax-M3 OCR/编号图任务已完成，产品检查 23/23；完整结果见
[产品启用验收](docs/compatibility/product-desktop-vision-20261011.md)。

2026-11-11（M15-10）：`mirage workflow experience` 可从当前服务已完成的真实
Workflow Run 导出候选 IR，stdout 为审阅正文，stderr 为来源和内容摘要。
导出不入库或重复执行；审阅后单独调用既有 publish 门禁。普通 Agent 历史提取、
长期视觉记忆与 native 审阅仍待实现，见[经验候选示例](docs/examples/workflow-experience-draft.md)。
M15-11 增加 `--also-run`（同版本/策略的 2～16 个成功 Run）和 `--review`，
导出参数提议、全部观测与来源；默认仍输出参数化 IR，审阅后独立发布。
M15-12 增加 `workflow import --file candidate.review.json`：支持用户文件跨服务重启
导入，核对内容身份后只生成不可运行的草稿，再单独发布。目标冲突明确拒绝；自动资产
保存/恢复、历史 Run 与验证等级恢复仍未接入。
2026-11-12（M15-13）：新增动作前后图的视觉 Episode 候选适配器，复用 Mira 工件/记忆
接口；隔离存储的重开、作用域隔离及擦除见[视觉记忆示例](docs/examples/visual-memory-candidate.md)。
产品自动采集与持久存储 owner 尚未接线。
M15-14 增加 Mira Supervisor 管理的有限写入、真实事件回执核对与阶段失败回报；
长期总量准入/部分写入恢复的上游缺口已登记，产品默认仍不采集或持久保存截图。
M15-15 提供 Host 的单次显式 Agent 恢复：失败等待、补丁校验、atom 续跑及取消/关闭，
并验证修复后的 Run 可生成新候选；见[接线示例](docs/examples/workflow-agent-recovery.md)。
产品模型共享与 IPC/native 自动触发仍待后续；受控在线验收见下项，多轮恢复受上游回执缺口限制。
2026-11-14（M15-16）：surface 可选注入会话内学习存储，复用 Mira 的终态 Episode、
显式成功恢复 Lesson 和失败检索；后续模型能读取同签名经验，仍须通过当前权限门禁。
该 Host 增量可选绑定；后续产品默认与持久 owner 按 M15-17 / DEC-146 接通。
M15-17 默认开启 Workflow 元数据学习，长期保存于 state 目录的
`workflow-learning/memory.sqlite`；文件长度总预算 64 MiB（4 MiB 维护预留）。
同一 OS 用户的私有库采用固定 Agent scope，跨 Session 经验只作数据，不提升权限。
在 `service.json` 的 `runtime` 中设置 `workflow_learning_enabled:false` 可关闭；缺省为 true。
通过 `mirage workflow learning` 查询默认学习开关及文件长度/限额/维护预留/进程峰值，
输出 JSON；查询不打开已关闭的存储，不返回路径或记忆正文（DEC-147/M15-18）。

M15-23 在普通 Agent 的新结算中写入私有 Episode，已验证的独立应用启动或链接交接
可生成待审工作流。用 `mirage workflow learning TURN_ID` 查阅结算与候选状态，
TURN_ID 来自 `session.chat.history`。草稿可在「工作流」目录查看，或用
`mirage workflow get ID` 导出。审阅链接草稿时，在定义中填写 `uri` 的
`default` 并设 `required: false`，再用 `mirage workflow publish --file PATH`
提交 DryRun。原生编辑器本轮只提供草稿查看和现有节点操作，链接参数默认值通过文件
修改。完整步骤与证据范围见 [DEC-156](docs/decisions/DEC-156-agent-task-experience.md)。

M15-19 提供 `mirage workflow recovery start|status|cancel|lesson RUN_ID`，在当前服务中
显式恢复 waiting_agent Run，并单独保存已成功恢复的 Lesson。与聊天复用同一配置模型；
恢复尝试结算前拒绝聊天，首次绑定后切换模型需重启服务。start 是接纳，status 是模型
尝试结果，Run 完成状态另查 `workflow runs`。用法与限制见
[产品恢复示例](docs/examples/workflow-agent-recovery.md#产品服务显式恢复m15-19)。
M15-20 交付原生目录、运行与学习状态、默认参数运行、停止、显式恢复/查询及成功恢复
经验保存；状态变化后需刷新，范围见[原生验收](docs/compatibility/native-workflow-controls-20261116.md)。
其标题栏主入口布局已由 M15-21 的侧栏左上「会话 / 工作流」工作空间切换替代；侧栏
收起时仍提供标题栏切换，运行与恢复保留独立视图。

2026-11-16（M15-21 / DEC-150）：原生工作流空间显示真实 IR 顺序图、条件/验证、失败
回退与有界回环。可编辑原子任务和多行 JSON 参数、提取连续任务段为独立工作流草稿、
显式保存/验证发布，并进入被调用工作流和返回来源。工作流彼此独立，调用按 ID 在分派时
使用最新已发布目标，进行中的单次调用不重放；发布前拒绝直接与间接调用环路。
默认调用深度2只限制资源，不代替环路检查。保存/发布通过 `expected_head` 检查版本；
旧服务未声明 `safe_workflow_editor` 时只读，冲突/失败保留本地草稿。
M15-21 首步目录只在当前服务保留；M15-22 的默认持久目录见下文，学习元数据仍为独立
存储。完整候选审阅、自动恢复和完整 M15 仍开放；本轮无 Windows、在线模型或真实桌面验收声明。
使用见[原生说明](apps/native/README.md#workflow-graph-calls)，
契约见[DEC-150](docs/decisions/DEC-150-workflow-graph-composition.md)，
范围见[本轮验证](docs/compatibility/workflow-graph-calls-20261116.md)。
2026-11-17（M15-22 / DEC-151）：默认持久保存各工作流的编辑 head 与最后发布定义；
保存草稿不撤销此前发布目标，保存也不等于验证发布。服务重启开放 IPC 前校验整个目录、
摘要和调用 DAG，并按依赖顺序重新 DryRun/发布以重建调用入口。独立 ID 调用仍在分派时
使用最新已发布目标；不恢复 Run、活动任务或模型尝试，不自动执行或重放桌面动作。
默认文件位于 session state 根的 `workflows/workflow-catalog.json`；服务配置
`workflow_state_directory` 可独立指定目录，`persist_workflow_state=false` 显式关闭持久化。
`safe_workflow_editor` 与 `durable_catalog` 分别确认安全编辑和持久目录能力；UI 在能力
确认前显示“持久化状态待服务确认”，持久能力确认后只承诺已保存工作流可恢复，已确认
旧服务仍提示仅当前服务保留。学习元数据的 Mira SQLite 存储保持独立。
损坏、超限或重验失败会阻止启动并保留原文件；没有恢复本地未保存编辑或历史版本的承诺。
使用见[原生持久目录说明](apps/native/README.md#workflow-durable-catalog)，
契约见[DEC-151](docs/decisions/DEC-151-durable-workflow-catalog.md)。本限定增量不关闭完整
M15，也不宣称 Windows、在线模型或真实用户桌面实跑。

真实模型受控 Workflow 在线闭环及独立进程重开记录见
[验收证据](docs/compatibility/workflow-learning-20261114.md)。截图长期采集与原生自动恢复另验。

2026-10-11（M7-11 首增量）：产品 workflow 目录新增 `desktop.knowledge.activate`，
IR 保存应用/页面/目标语义，执行时重新解析引用、权限判定、一次激活并验证新后条件，
已知步骤无需模型请求。可通过现有 CLI/IPC 发布运行；原生会话选知识
与自动任务恢复仍在后续范围；定义目录跨重启恢复见 M15-22。见[示例](docs/examples/local-semantic-workflow.md)。

2026-10-11（M7-11 第二增量）：workflow 新增 `desktop.knowledge.visual_click`，
保存窗口标题、页面文字与 OCR/模板目标，每次获取新证据、唯一解析、一次点击并验证
新 OCR 后条件。Linux 默认视觉包可直接承载 OCR；应用模板沿用已校验资源清单。
已知步骤无需模型请求；原生会话自动选择和任务恢复仍待推进；定义目录跨重启恢复见 M15-22。
见[操作示例](docs/examples/local-visual-workflow.md)与[验收](docs/compatibility/local-visual-workflow-20261011.md)。

2026-10-11（M7-13 / M7-14）：固定视觉包默认启动、32 MiB 高 DPI 采集与 1600 边只读
预览、4096 节点语义树及明确无副作用拒绝恢复已接入。观察和工具参数仍需符合范围、
权限与时效；截图不生成 @e 引用，不确定副作用保持封锁。结果与实际限制见
[验收](docs/compatibility/bundled-vision-and-tool-recovery-20261011.md)。

会话应用入口（DEC-071）：有桌面工具权限时，可从 `desktop.application.list` 的最新 scope /
epoch 调用 `desktop.application.launch` 或 Linux `desktop.application.open_uri`。后者将一个
HTTP(S) URL 交给指定已安装应用，包括已运行的浏览器。`application_running` 仅验证进程
存在；网页与业务结果仍需新窗口列表和页面观察。Linux 默认钥匙环若为 GNOME 临时
session 集合，新保存的 Key 改用已存在的持久 login 集合；旧临时 Key 需在新版设置中
重新保存一次。不存在的旧凭据清理成功，锁定/歧义/服务失败仍有明确诊断。

### 通用 GUI 回退（DEC-072 / M7-15）

快捷应用/网址工具不可达时，会话可利用截图区域点击、完整键盘组合和文本输入继续操作。
`desktop.vision.click_region` 不需要 OCR 编号：选择已供给图片中的区域，显式绑定窗口或
显示器上下文，执行前重新捕获该区域核对源像素；支持桌面图标、面板及纯图形控件。
五秒供图新鲜度保持，已供图意图最长六十秒且必须本地重验，旧图不能证明操作后的结果。
窗口/显示坐标由产品按图片比例转换，无来源坐标仍不可用。例子见
[GUI 操作示例](docs/examples/gui-fallback.md)。线上自主选路和任意应用范围需独立验收。

### 原生 Wayland 观察（DEC-073 / M7-10 首增量）

Linux 默认桌面后端按会话选择：Wayland 使用 ScreenCast/PipeWire，用户在系统窗口选择
一个显示器并点击“共享”，本轮任务可复用共享读取最多八张新图，任务结束即关闭。仅缺 SDK 或授权前确认接口不存在时
使用 Screenshot；失败不重复弹窗。产品包带运行库依赖，用户无需配置 OCR/ncnn 或 SDK。
识图模型可取得图片，文本模型可使用默认 OCR；现有 screen.capture 权限仍生效。

工具按实际能力开放 `desktop.screen.capture({"source":"desktop"})` 和
`desktop.vision.ocr({})`（DEC-075）：图片与 OCR 文字只读，不生成
显示器/窗口 ID、可执行坐标、区域点击或 XTest 输入；原生 Wayland 的键鼠需要后续
RemoteDesktop 会话增量。每轮最多一次授权，每次新图重新检查权限，取消/超时/共享撤销明确反馈；授权结束后
起算供图期限。GNOME 3200×2000 实机单帧已取得，Screenshot 保存成功但 URI 回传失败
的负例保留，见[验收记录](docs/compatibility/wayland-portal-observation-20261011.md)。

DEC-074 已验证 GNOME 一次授权后的连续观察及接管关闭；应用列表候选在执行前与
权限等待后本地重验，等待共享或模型响应不再受原五秒候选期限限制。见
[任务内共享验收](docs/compatibility/task-scoped-wayland-observation-20261011.md)。

DEC-075 将默认 PP-OCR/ncnn 接到当前任务的新共享图像，首次请求一次系统共享，
后续与截图共用任务共享、无累计帧数上限，近期 ROI/窗口预览可直接用于 OCR；无需显示器或窗口 ID。文本框采用预览图像像素，不能用于点击。
被 Mirage 遮挡时需用户移开或最小化窗口，再重新观察。见
[原生图像 OCR 验收](docs/compatibility/native-shared-frame-ocr-20261011.md) 和
[观察节奏与桌宠恢复增量](docs/compatibility/observation-efficiency-20261018.md)。

DEC-076：密集文字的原生 OCR 返回完整区域前缀，`truncated=true` 表示未覆盖全部
文字，不能据此断言页面没有某段文字；仍保持 16 KiB 总预算。共享流超时关闭会话，
错误中提供有限阶段诊断；下述 DEC-077 增加任务内原生 Wayland 键鼠。

### 原生 Wayland 键鼠（DEC-077 / M7-10 第五增量）

Agent 在第一张 `desktop.screen.capture` 中传 `source=desktop, interaction=true`，
经 Mirage 的读屏/输入权限和系统 RemoteDesktop 授权，共享单显示器及键鼠。
后续 `desktop.session.click/key/type_text/scroll` 使用已供模型的 image_scope、
environment_epoch 和图内目标矩形；前置新采集重验像素，后置新图回流。只读任务省略
interaction，不请求输入；同任务不能变更授权模式或在失败后再次弹授权。
输入支持组合键、最多 4096 字节 printable ASCII 和有界滚动，不暴露持续按下接口。
非 ASCII 明确拒绝，不把 GNOME 丢弃 Unicode keysym 的 D-Bus 成功当成输入完成；
输入法对 ASCII/Enter 的处理仍需要据新图核对。静态画面未交帧时有界失败关闭。
工具卡“局部已核验”仅说明释放和新观察（或同源文字命中），页面业务仍需模型据新图核对。
GNOME 锁屏禁止创建会话，需要用户解锁；不改变锁屏/系统安全配置。
共享前需打开“允许远程交互／远程控制”，只共享显示器会返回键鼠权限缺失。
本机英文输入状态下完整 URL、Enter、点击与滚动实测通过；中文输入法兼容仍待验。
本增量不提供 Wayland 窗口/焦点查询、拖拽、多显示器跨屏或任意动态 DPI 保证。
验收状态见 [Wayland 键鼠验收](docs/compatibility/wayland-task-input-20261011.md)。

### 记住 Wayland 桌面授权（DEC-078）

从托盘完整退出旧进程并重新启动后，点击会话输入框内的访问模式按钮，选择「完全访问」以申请并记住键鼠授权；
需要重试时在设置页的「桌面授权」中点击「授权并记住」。系统共享窗口中开启远程控制并允许记住选择。偏好保存在本机配置，
单次恢复令牌仅保存在系统钥匙环；后续任务及重启创建新会话尝试恢复。
「忘记授权」停止复用并删除本机令牌；系统仍可撤销授权或要求重新选择显示器。
未记住授权或系统拒绝恢复时仍需授权。当前自动验证已覆盖恢复协议；真实 GNOME 跨任务、跨进程免弹窗
验收按维护者要求暂缓，见[验收记录](docs/compatibility/remembered-desktop-authorization-20261011.md)。

### 会话访问模式（DEC-080）

输入框菜单仅包含三个模式选项，选择后收起；桌面授权管理位于设置页。
禁止桌面访问时不提供桌面工具；视觉模式可观察屏幕/OCR，不能修改；完全
访问可使用已授权的桌面操作。完全访问选择与键鼠授权联动，视觉首次实际读屏时
由系统请求共享；授权与任务运行时先完成或停止，再切换模式。已记住的系统授权
不覆盖模式限制，已有偏好继续保留。模型每轮获得实际工具集合，OCR 刷新后的
可交互引用与画面一起回流。原生静态读屏可复用最新源帧，动作验证仍要求新增源帧。

`mirage start --mcp-config PATH` 和 `mirage-service --mcp-config PATH` 可以接入已签名的只读 HTTP MCP 工具。Linux 本地 stdio 部署另传 `--mcp-executable /absolute/path` 授权启动可信程序。嵌入服务还可提供原生工具及实时授权函数。详见[外部工具装配与授权](docs/examples/deployment-tools.md)。

### 默认思考与任务预算（DEC-082）

MiniMax-M3 的默认档显式开启独立思考通道，正文直接作答，思考放在折叠过程里；
可选择「关闭」，其他模型默认行为保持。已知 Messages 思考型号最多 16 次模型调用、
32 次工具执行；单次模型请求默认 2 分钟，Agent 整任务独立默认 10 分钟，仍可停止。
会话访问菜单左对齐访问按钮并在其上方展开，间隔 4px。最新验证见
[思考通道、任务预算与菜单锚点](docs/compatibility/reasoning-and-menu-anchor-20261012.md)。
