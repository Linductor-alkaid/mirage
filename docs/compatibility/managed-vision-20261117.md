# Mirage 产品视觉资源封装验收

> 状态：Completed（Linux 本机产品资源与设置闭环）
> 日期：2026-11-17；负责人：Mirage 维护者
> 工作项：M7-12/13、M9-30；依据 [DEC-153](../decisions/DEC-153-managed-product-vision-resources.md)

> 后续交互已简化：移除资源状态和保存/重新读取，开关自动保存。本文保留此前版本的
> 执行证据；当前页面与失败回滚验收见[后续记录](settings-autosave-20261117.md)。

## 结果

完整 Linux 产品自动定位并校验随包视觉资源。旧设置的空路径或自定义路径不再关闭、
替换内置模型，不产生虚假的待重启提示；历史路径数据保留。设置页移除清单输入及
选择器，只显示本地视觉状态、功能开关和保存/重新读取。开关保存不传资源路径，
不热切管线，不改变其他模型/权限设置。托管模式拒绝 IPC 路径修改；显式开发 CLI
覆盖保留。坏包拒绝启动并提示修复或重新安装 Mirage。

资源布局、身份/哈希校验、PP-OCR 与检测器仍沿用现有打包和 Mirador 适配；不修改
第三方依赖，不重写视觉算法，不新增线程、调度器、下载器或模型调用。

| 验证 | 实际结果 |
| --- | --- |
| Debug 协议、golden、持久化、Runtime Service | 4项加隔离夹具，6/6 |
| native-release 同4项 | 6/6 |
| ASAN/UBSAN（缓存同时启用 address,undefined）协议、golden、服务 | 3项加隔离夹具，5/5 |
| mirage-native-product | launcher/service/tray/native/pet 目标构建通过 |
| 私有实际产品资源与设置 | 19/19 |
| 私有实际产品 OCR 观察回归 | 16/16；两次识别公开测试画布「任务已保存」 |
| 全仓格式、公开头边界、diff 空白 | 通过；67个公开头0违规 |
| Impeccable detector / 外部验收驱动语法 | 无发现 / 两个驱动 py_compile 通过 |

服务测试覆盖托管模式忽略旧路径、独立偏好保存、模型和旧路径保留、显式路径拒绝，
沿用原子写失败/坏设置不覆盖等回归；golden v25 增加不携带路径的 true/false 请求，
旧请求与响应字节顺序保留，错误类型和显式 null 路径被拒绝。

## 实际产品与故障包

`tests/manual/temporal_settings_acceptance.py` 在私有 XDG/DBus/Xvfb 启动真实
launcher、tray 和 native，加载构建中已有的 PP-OCR/检测器资源，无在线模型请求，
不改用户设置或操作用户桌面。验证历史空路径不关闭模型、UI 开启/保存/重启、
UI 关闭/保存/重启、历史自定义路径不覆盖模型、托管 IPC 拒绝路径修改且不改文件、
偏好保存保留旧路径和其他模型设置，以及显式开发空覆盖。

缺失/损坏测试复制托盘程序及87MiB资源到全新私有安装布局，仅修改副本 rec_bin；
两种故障均非零退出，stderr 含「修复或重新安装 Mirage」，未建立服务端点。
实际 build 资源未变。私有总线关闭时的 portal/IBus 日志不表示检查失败。

同批复核1180×820、860×620的明暗截图，状态、开关与保存均可见，无重叠或
横向裁切；权限说明仍在原滚动容器内。原始截图、19项报告、包故障日志在 ignored
`out/managed-vision-20261117/ui/`。没有增加无关页面重设计或平台权限。

额外运行 `product_vision_acceptance.py --bundled-default`，验证自动装配的真实 OCR 能
在重启前后识别公开测试画布。原驱动继承宿主 WAYLAND_DISPLAY，首次在私有 Xvfb
误选 Portal，读取显示失败；已在两个私有驱动清除该变量，保持产品平台选择规则不变。
修正后16/16通过；首次失败在 `ocr-product/`，成功记录在 `ocr-product-x11/`，不隐藏
失败或将其记为推理通过。全程未启用在线服务商参数。
相同隔离修正后资源/开关驱动再确认19/19，记录在 `ui-x11/`；最小浅色截图确认无回归。

## 复现与边界

```sh
cmake --build --preset debug --target runtime_service_test ipc_protocol_test ipc_protocol_golden_test -j 4
cmake --build --preset native-release --target mirage-native-product runtime_service_test ipc_protocol_test ipc_protocol_golden_test persistence_test mirage-format-check mirage-boundary-check -j 4
ctest --test-dir build/debug --output-on-failure -R '^(runtime_service_test|ipc_protocol_test|ipc_protocol_golden_test|persistence_test)$'
ctest --test-dir build/native-release --output-on-failure -R '^(runtime_service_test|ipc_protocol_test|ipc_protocol_golden_test|persistence_test)$'
cmake --build --preset asan --target runtime_service_test ipc_protocol_test ipc_protocol_golden_test -j 4
ctest --test-dir build/asan --output-on-failure -R '^(runtime_service_test|ipc_protocol_test|ipc_protocol_golden_test)$'
python3 tests/manual/temporal_settings_acceptance.py --build build/native-release --output out/managed-vision-20261117/ui
python3 tests/manual/product_vision_acceptance.py --build build/native-release --manifest build/native-release/share/mirage/vision/ppocrv5-mobile-v1/manifest.json --bundled-default --output out/managed-vision-20261117/ocr-product-x11
```

使用已有包含 Xlib/Pillow 的 Python；SNI watcher 使用系统 Python 的 gi，不安装新包。
首次泛化 native 构建在编译无关测试时主动中止，随后范围化构建完整产品和上述检查，
成功日志为 `native-product-build.log`；不把中止的全量构建宣称成功。
构建/测试日志、detector 与源文件摘要均在 ignored `out/managed-vision-20261117/`。

本次无新增并发路径，未额外跑 TSAN。Windows 打包/真机、原生 Wayland、在线模型
收益和真实视频语义正确性未在本项验证；维护者在相应平台及M9完整门禁下补跑，
不因资源封装关闭这些工作项。本记录不代表已安装到用户桌面或发布安装包。
