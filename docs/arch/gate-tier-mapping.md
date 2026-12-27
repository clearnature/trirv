# 门禁入口 × 三层 Tier 映射总表（L1a-3，2026-12-27）

状态：**决策落档（用户 D7 启动；只改文档，钩子零改动）**。
唯一真值仍是 [`../hard-gates.md`](../hard-gates.md)「门禁使用口径」；本页是它的映射附录。

## 1. 入口清单（全部）

| 入口 | 触发 | 跑什么 | 实测 |
|---|---|---|---|
| `.githooks/pre-commit` | 每笔 commit | impact 分流：纯文档跳过；单测试脚本改动 → `--only` 该脚本；代码/工具面 → `ci_local.sh --fast`（288 套 fast 集） | ~460s（M2） |
| `.githooks/pre-push` | 每次 push | **不跑门禁**，只打提示放行（2026-12-24 裁决）；`TRV_GATE_FULL/FORCE=1` 时代跑全量 | 0 / ~700s |
| GitHub CI（`.github/workflows/ci.yml`） | push 事件 | `run_all_tests.py --fast`（fast 288 套）+ 按需全量 `--jobs 4` | — |
| `tools/gate_fast.sh --quick` | 手跑 | ①②⑤⑥（构建 + 类型/VMT/契约/格式；**含编译器构建与行为探针**） | 16s |
| `tools/gate_fast.sh` 默认 | 手跑 | ①②③⑤⑥ + heap（master warm 才跑；diffid `--jobs 8`） | 148s |
| `tools/gate_fast.sh --full` | 手跑 | ①②③④⑤⑥（heap 强制） | ~146s+ |
| `run_all_tests.py --tier 0` | 手跑 | 14 套宿主静态/契约锁（**纯锁、无编译器构建**） | 19.6s |
| `run_all_tests.py --tier 1` | 手跑 | 全集 − 9 排除集 = 302 套 | 109.7s warm / 2–5min 冷 |
| `run_all_tests.py --tier 2` / `TRV_GATE_FULL=1 ci_local.sh` | 里程碑 | 全集 311 套 + EXCLUSIVE 串行尾（单真源） | 709.6s（M2 warm） |

## 2. 包含关系（机检口径）

- **`--fast` 集（288）⊇ Tier 0（14）**：Tier 0 成员全部 `slow=False`，pre-commit 与 CI 的
  `--fast` **天然每次都在跑全部 Tier 0 成员**——这就是「pre-commit 不需要下沉为 --tier 0」
  的量化依据（`tests/tier0_lock.py` 可机检 TIER0 ⊆ fast 集）。
- **Tier 1（302）⊇ Tier 0**，且含 14 个 `slow=True` 套件（fuzz / wasm_e2e / selfhost_build 等
  实测 <11s 的"慢标记快跑"成员）——Tier 1 不是 `--fast` 的子集，它是按排除集定义的回归层。
- **Tier 2 ≡ `TRV_GATE_FULL=1 ci_local.sh`**：同一 SUITES 清单 + 同一 EXCLUSIVE 串行尾，
  单真源无第二份枚举（`--tier 2 --list` 与全量清单逐行一致）。

## 3. 决策（L1a-3 裁决）

| # | 决策 | 理由 |
|---|---|---|
| **D-a** | **pre-commit 不下沉为 `--tier 0`，维持 `--fast`** | `--fast` ⊇ Tier 0 已机检成立；下沉 = 把 288 套换成 14 套 = **削弱**提交门禁。gate_impact 单脚本分流保留 |
| **D-b** | **gate_fast 与 Tier 双入口保留、不合并** | 角色不同：gate_fast = 「编译器行为快车道」（构建 + diffid 差分 + heap + 格式门，`--quick` 含行为探针）；Tier 0 = 「纯静态锁机检层」（无构建）。二者都 ≤30s 但成员与判据正交——合并会造成「二选一」错觉。hard-gates 同时列出 |
| **D-c** | **pre-push 维持不挂门禁**（2026-12-24 裁决不变） | 推送频次高；27 分钟全量教训仍在。**可选建议（待用户单独批准，不实施）**：若要推送前廉价安全网，可在 pre-push 挂 `--tier 1`（warm ~110s / 冷 ≤5min，日志落 `tmp/`）——收益 = 双机推送前兜底；成本 = 每次推送 2 分钟 |
| **D-d** | **CI 不变** | ci.yml `--fast` ⊇ Tier 0 天然覆盖；全量仍按里程碑手跑 |

## 4. 速查：我现在该跑哪个

| 场景 | 入口 |
|---|---|
| 改了 `cc/`/工具，提交前 | `ci_local.sh --fast`（pre-commit 自动） |
| 日常改编译器行为，想 30 秒内反馈 | `gate_fast.sh --quick` |
| 提交前完整编译器行为检查 | `gate_fast.sh` 默认（148s） |
| 改了锁/契约，想只验锁 | `run_all_tests.py --tier 0`（20s） |
| 中等回归（推送前/批量改动后） | `run_all_tests.py --tier 1`（2–5min） |
| 里程碑收口 | `TRV_GATE_FULL=1 sh tools/ci_local.sh`（= Tier 2） |
