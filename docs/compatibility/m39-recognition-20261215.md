# M15-28 常驻识别回放

2026-12-15，Linux native-release，Mirage `be221a8` 开发工作树，Mira `3f81fb6`，依据 [DEC-160](../decisions/DEC-160-agent-perception.md)。本地 PP-OCRv5 和 YOLO 清单 SHA-256 为 `ec703acaba9325c40d4e34c5ef542df63941481f9af4a6b2339aa5aee8545097`。合成 READY、SAVED 和空白帧，无真实桌面采集、输入或模型 API 请求。

## 复现

```bash
b=build/native-release
m=$b/share/mirage/vision/ppocrv5-mobile-v1/manifest.json
out=$(mktemp -d)
cmake --build "$b" --target layered_perception_acceptance layered_production_acceptance
for width in 640 1600; do
  python3 -B tests/manual/layered_perception_acceptance.py --binary "$b/tests/layered_perception_acceptance" \
    --manifest "$m" --font /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \
    --source-width "$width" --output "$out/$width"
done
for mode in legacy layered; do
  "$b/tests/layered_production_acceptance" "$m" "$out/$mode.json" "$mode" 5 15 "$out/640/"{base,changed,blank}.ppm
done
```

两档图片均通过 15/15。两段各 20 帧的静态采样无额外后端调用。文字变化仅触发局部 OCR。到期整帧识别后，调度器自动安排复核，收到已确认的文字事件。随后对相同画面显式验证，再调用整帧 OCR 和检测。

## 640 宽、目标 5 Hz、预热 5 秒后观察 15 秒

| 调度 | 实际 Hz | 首次看见 SAVED（秒） | OCR / 检测次数 | CPU | 峰值 RSS（KiB） |
|---|---:|---:|---:|---:|---:|
| 同步对照 | 3.60 | 2.323 | 7 / 7 | 37.99% | 682360 |
| 分层，修复前 | 5.00 | 未出现 | 5 / 5 | 30.24% | 681292 |
| 分层，修复后 | 5.00 | 0.213 | 9 / 8 | 44.56% | 694976 |

对照与修复前分层取自 Mira `edc3c29`，仅分层调度受本次修复影响。首次看见包括未确认的局部文字，不能作为动作成功回执。后端调用数含预热。修复后分层通过全部 8 项门槛，采样间隔 p95 为 200.20 ms。短回放中额外确认增加了 CPU 和后端调用。该结果仅描述单次受控输入。真实应用、持续负载和视觉 Token 成本由两仓维护者在同任务模型夹具具备后复测。
