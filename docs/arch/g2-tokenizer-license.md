# G2 tokenizer 许可状态（2026-12-22）

状态：**待处理（未入库）**。`tools/deepseek_v4_tokenizer/` 仍保持未跟踪，`deepseek_v4_tokenizer.zip` 已由
`.gitignore` 忽略；不阻塞其他工作。

## 已核对

- 来源包 `deepseek_v4_tokenizer.zip` 内容（`unzip -l`）：仅
  `deepseek_v4_tokenizer/deepseek_tokenizer.py`（277 B）、`tokenizer_config.json`（3,128 B）、
  `tokenizer.json`（6,367,096 B）三个上游文件；**包内无 `LICENSE` / `COPYING` / NOTICE 文件**。
- `tokenizer_config.json` / `README.md` 无许可声明；README 仅记录来源包与调用方式（并已说明外部参照数据、
  不参与编译器构建）。
- 上游项目页/许可证获取在前序会话网络请求超时，尚未确认再分发许可。
- 当前跟踪状态：`git status --short` 仅显示 `?? tools/deepseek_v4_tokenizer/`；`deepseek_v4_tokenizer.zip` 未跟踪且被忽略。

## 处理规则（用户 2026-12-22 裁决）

1. 确认上游许可证文件后：若允许再分发 → 入库 `tools/deepseek_v4_tokenizer/` 并标注 license 来源；
2. 若不允许 → 不入库，仅保留调用说明，`tokenizer.json` 由上游下载；
3. 若 3–5 天内仍无法确认许可 → 保持未跟踪状态并记入待处理项，不阻塞主线。

**下一步**：由用户/上游确认许可证；在此之前不执行 `git add tools/deepseek_v4_tokenizer/`，不把 zip 入库。
