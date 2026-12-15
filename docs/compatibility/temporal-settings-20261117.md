# 累计运动选帧设置验收

> 状态：Completed（Linux 本机设置闭环；Windows/真实视频门禁保留）
> 日期：2026-11-17；负责人：Mirage 维护者
> 工作项：M9-30/32；关联 M7-12；依据 DEC-152 设置补充

> 同日后续：[DEC-153](../decisions/DEC-153-managed-product-vision-resources.md) 移除了清单
> 配置；本文保留此前版本的执行证据。当前产品资源封装和页面验收见
> [后续记录](managed-vision-20261117.md)。

## 范围与结果

「设置 → 桌面工具」新增「累计运动选帧（实验）」，沿用既有开关、颜色、字体和
滚动表单。与资源路径共用保存和重新读取；待保存与实际启动值区分，保存后重启
整个应用生效，不切换在途感知源。服务能力不可用时不允许新开启，仍可关闭旧偏好；
旧服务缺少新字段时只读并提示更新。IPC 响应修订号、等待冻结和失败保留草稿沿用
既有设置路径，无新线程、队列、模型调用、授权或依赖变更。

持久化 vision.temporal_motion 缺省 false，关闭时省略。vision.set 可选 boolean
temporal_motion，省略保留旧偏好；新响应同时给出保存值、当前启动值和可用性。
解析拒绝非布尔和不完整三字段，原 golden 向量不变，新增 v24 向量。启动读取与
资源路径 CLI 覆盖互相独立，显式选帧参数和 legacy 回退优先。

| 检查 | 实际结果 |
| --- | --- |
| Debug：协议、golden、持久化、Runtime Service | 4项 + 隔离夹具共6/6 |
| native-release：相同4项 | 6/6 |
| ASAN（现有缓存同时启用 address,undefined）：协议、golden、持久化 | 3项 + 隔离共5/5 |
| 完整原生产品目标 | launcher/service/tray/native/pet 构建通过 |
| 私有实际原生产品交互 | 11/11检查通过 |
| 格式、公开头边界与 diff 空白 | 全仓格式通过，公开头0违规，diff通过 |
| Impeccable 机械检查 | 原生 app.cpp 无发现；实际视觉仍以截图复核为准 |

服务回归覆盖开启/关闭、旧客户端只改资源仍保留偏好、不支持构建的明确拒绝、
模型/权限/其他设置保留及既有读取/写入失败。仅保存不使 active 值改变，重启
由真实产品交互独立验证。没有新增并发状态；本补充不以旧选帧矩阵替代新设置验证。

## 实际产品交互与视觉

使用 tests/manual/temporal_settings_acceptance.py，在独立 XDG、DBus、Xvfb 中
启动实际 launcher、托盘及原生窗口。模型关闭，OCR 资源置空，不调用在线模型，
不申请桌面采集授权，不操作用户的桌面/配置/正在运行的应用。实际核对：

- 默认关闭、能力字段可用。
- 在 UI 开启并保存，保存值 true、启动值 false，明确待重启；其他模型配置保留。
- 正常退出并重启产品，启动值变为 true，待重启状态消失。
- 在 UI 关闭并保存，再次重启后保存/启动均 false。
- 保存的选帧偏好独立于显式 OCR 路径覆盖。

第一批截图一次检查 1180×820 和 860×620 的明暗主题：开关/文案/保存按钮可见，
无裁切或重叠；小窗口中其他内容继续由原滚动表单访问。没有为此次窄范围增量
重设计页面。截图、11项检查及启动记录在 ignored
out/temporal-settings-20261117/ui-final/，包括 off-light.png、on-light.png、
on-dark.png、on-min-light.png、on-min-dark.png。

首次私有驱动按安装目录假定定位托盘/前端，因 build 树使用子目录而在创建窗口前
报 executable missing；驱动改为显式 --tray/--shell 后通过，未修改产品定位逻辑。
失败目录 ui/、ui-retry/ 保留。系统 Python 缺 Xlib，使用本机已有、包含 Xlib/Pillow
的 Python 运行外部驱动；未安装包。私有总线退出的 portal 日志不作为功能失败。

## 复现

环境：Linux 7.0.0-43-generic x86_64，GCC 13.3，现有 CMakePresets；依赖 pin 未变。

```sh
cmake --build --preset debug -j 3 --target persistence_test ipc_protocol_test ipc_protocol_golden_test runtime_service_test mirage-service
ctest --preset debug -R '^(persistence_test|ipc_protocol_test|ipc_protocol_golden_test|runtime_service_test)$' --output-on-failure
cmake --build --preset native-release -j 3 --target mirage-native-product persistence_test ipc_protocol_test ipc_protocol_golden_test runtime_service_test
ctest --preset native-release -R '^(persistence_test|ipc_protocol_test|ipc_protocol_golden_test|runtime_service_test)$' --output-on-failure
cmake --build --preset asan -j 2 --target persistence_test ipc_protocol_test ipc_protocol_golden_test
ctest --preset asan -R '^(persistence_test|ipc_protocol_test|ipc_protocol_golden_test)$' --output-on-failure
python3 tests/manual/temporal_settings_acceptance.py --build build/native-release --output out/temporal-settings-20261117/ui-final
cmake --build --preset debug --target mirage-boundary-check mirage-format-check
```

测试日志与当前源码/产物摘要在 out/temporal-settings-20261117/。Windows 设置窗口、
物理高 DPI、真实视频问答和成本收益未执行，负责人 Mirage 维护者；在对应设备及
固定模型/素材就绪后按 M9-30/33 补跑。未关闭这些门禁，不切生产默认。

## 2026-12-15 PR #128 编译复验

[Windows MSVC 构建](https://github.com/Linductor-alkaid/mirage/actions/runs/49473828552) 在只读时序开关的滑块横坐标处报告 C4244。坐标改用 `float` 字面量，保留两个位置和警告门禁。Linux native-release 重建 `mirage-native`，原生对话、集成、视图、输入性能及隔离夹具 6/6 通过。Windows 编译与自动测试由本次 PR 的 CI 复验，实际显示设备验收范围不变。
