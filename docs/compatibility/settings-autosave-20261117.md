# 桌面设置精简与自动保存验收

> 状态：Completed（Linux 本机 UI 与自动保存闭环）
> 日期：2026-11-17；负责人：Mirage 维护者
> 工作项：M7-12、M9-30；依据 DEC-153 同日交互修订及维护者明确要求

## 行为

「桌面工具」仅保留选帧开关与当前平台支持的授权操作。移除视觉资源状态、管理说明、
重复模型入口、保存/重新读取、权限刷新及平台能力介绍；功能说明与必要的授权帮助保留。
明确不支持记住系统授权时隐藏授权分组，读取失败仍显示可恢复的错误提示。

切换选帧开关自动保存，写入期间只读；提交拒绝或服务写入失败时恢复服务最后确认值，
显示失败和重试提示。成功后仅在保存值与启动值不同时提示重启；不热切当前感知。
进入页面读取最新配置与授权，读取不覆盖在途写入；沿用 RuntimeBridge、修订号和
原有 IPC/原子存储，不增加线程、队列、周期任务、下载或在线模型调用。

## 验证

原生 view 测试验证非设置元素消失、授权操作保留、不支持分组隐藏、提交拒绝回滚，
以及页面读取不覆盖在途写入；修改旧图标断言以匹配实际操作。私有实际产品驱动
验证单击自动保存、其他配置保留、开/关与重启、外部变更后重新进入自动读取，
并通过占用私有服务的原子写临时文件，验证保存失败提示、开关恢复及文件未改写。

| 检查 | 实际结果 |
| --- | --- |
| 原生产品与 native_conversation_view_test 构建 | 通过 |
| 原生 view 回归及隔离夹具 | 3/3；两轮均通过 |
| 私有真实 launcher/tray/native 产品 | 21/21；首轮及最终确认均通过 |
| 格式、公开头边界、diff 空白 | 通过；67个公开头0违规 |
| Impeccable detector / 外部驱动语法 | 无发现 / py_compile 通过 |

同批检查1180×820、860×620明暗主题和保存失败界面；首轮后统一隐藏不支持的授权
分组并修正旧刷新提示，最终确认各尺寸无重叠或横向裁切，错误提示可见。仅进行一次
统一修正及一次确认，不追加其他视觉重设计。支持授权的平台操作在 view fixture
保留验证；实际 Xvfb 不支持记住系统授权，对应分组正确隐藏。

原始证据在 ignored `out/settings-autosave-20261117/`：`native-confirm-build.log`、
`native-view-final.log`、`ui-final.log`、`ui-final/report.json`、明暗/错误截图、
`design-detect.json` 和 `source-sha256.json`。首轮证据仍保留，不覆盖前轮验收记录。
私有驱动继续回归历史路径不覆盖内置模型、托管路径修改拒绝、故障包错误；故障仅修改
独立安装副本，不修改实际构建资源、用户配置或用户桌面。

## 复现

```sh
cmake --build --preset native-release --target mirage-native-product native_conversation_view_test mirage-format-check mirage-boundary-check -j 4
ctest --test-dir build/native-release --output-on-failure -R '^native_conversation_view_test$'
python3 tests/manual/temporal_settings_acceptance.py --build build/native-release --output out/settings-autosave-20261117/ui-final
```

本轮仅修改 UI 行为和外部驱动，协议、存储、后端、第三方 pin 均未进一步修改。
本轮未额外运行 sanitizer；未以旧 sanitizer 矩阵声称新 UI 已受其验证。Linux Xvfb
用于原生交互，不代表 Windows、原生 Wayland 真机及在线模型/真实视频理解已验证；
相应平台/内容门禁继续由维护者在对应工作项补跑。
