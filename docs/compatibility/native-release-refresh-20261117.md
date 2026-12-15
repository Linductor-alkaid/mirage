# native-release 更新与 sanitizer 构建清理

> 状态：Completed（本地构建、清理及开发流程修订）
> 日期：2026-11-17；负责人：Mirage 维护者
> 工作项：M1-01 构建基线维护；依据 DEC-002 同日修订及维护者明确要求

## 已执行

- `cmake --build --preset native-release --target mirage-native-product -j 4` 返回0，确认
  launcher/service/tray/native/pet 产品目标已更新；缓存保留 PP-OCR、YOLO、随包资源。
  本次 C++ 目标已是最新，仅执行资源同步，没有重建无关测试目标。
- `build/native-release/apps/mirage --version` 返回0，报告 Mirage 0.1.0 / Linux。
- 清理 `build/asan`、`build/ubsan`、`build/tsan`，清理前核对目录非符号链接、CMake
  源码根为当前仓库、flags 含 sanitizer、无被 Git 跟踪的文件且无相关构建/测试在运行。
  三目录实际占用合计30,053,154,816字节（约28.0 GiB），清理后均不存在。
- `build/debug`、`build/native-release`、源代码、视觉资源及历史验证日志保留。
- CMake 全部预设仍可枚举，未删除 sanitizer 预设；本次没有配置、构建或运行 sanitizer。
- 工作流 YAML 解析通过；本地检查 push、PR、普通手动运行均选择 debug/release，
  仅手动 `release_validation=true` 选择五预设。`git diff --check` 通过。

## 流程修订与验证边界

快速开发使用 `native-release` 产品增量构建和相关非 sanitizer 验证；san 系列仅在
发版前执行。同步 AGENTS、工程规范、DEC-002、README 与 CI 入口，避免后续开发
重新生成已清理的 san 构建。该约定不免除发版前完整验证。

本次未提交/推送或触发远程 CI，未安装 actionlint；上述工作流检查仅为 YAML 与矩阵
逻辑静态验证，不声称 GitHub runner 或 sanitizer 执行通过。发版负责人在发布前手动
开启 `release_validation` 补跑，结果归入该版本的发布证据。没有重启用户产品进程。

原始日志：ignored `out/native-release-refresh-20261117/` 中的 `native-build.log`、
`cleanup.json`、`workflow-validation.json`、`presets.log`。
