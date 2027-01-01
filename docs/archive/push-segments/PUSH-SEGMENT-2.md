# 第二段推送记录（2026-12-14，Wave 1–3）

本段是 [`PUSH-SEGMENT-1.md`](PUSH-SEGMENT-1.md) 之后的第二次整段推送：把 P0 基线与 Wave 1–3 的
14 笔本地提交一次推出。**推送后只修不回滚**。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（上一段远端头） | `5fe25c1` |
| 终点（推送头） | `0ef4985`（W3 台账笔） |
| 提交数 | 14 |
| tag | `wave3-complete`（annotated，指向 `0ef4985`，已推） |

## 二、提交清单（`git log --reverse --oneline 5fe25c1..0ef4985`）

| 提交 | 主题 |
|---|---|
| `b00bf84` | docs: lock the M3/M4 parallel baseline and the C style gate |
| `0bf4ab3` | refactor(cpp): rename CTypeKind constants to CTY_ and use _Noreturn |
| `1c700f6` | test(f1): add the conversion matrix red lock (49 pass / 7 fail baseline) |
| `f01bc35` | feat(f5): add the machine-readable ABI table and its three-way lock |
| `032c938` | feat(f0b): measure the IR heap cost and settle the node layout |
| `11d9c16` | docs: record the S1 sync of the parallel M3/M4 wave |
| `9205158` | refactor(cpp): privatize CType behind four accessors and make canon_ty pure |
| `02c01cd` | fix(f1): converge narrowing onto one rule and clear the four defect families |
| `378d14e` | gate: advance the diffid baseline to the narrowing convergence |
| `89637cf` | style(ledger): keep the one-space indent used by every earlier entry |
| `c0adeaa` | docs: record the Wave 2 merge (M3-04 narrowing, M4-02 CType privacy) |
| `adf4b27` | test(m4): prove the shared type layer links in all three columns |
| `b5df625` | refactor(f1): make conv_classify the single conversion decision |
| `0ef4985` | docs: record the Wave 3 merge (single classifier, three-column probe) |

## 三、推送门禁（pre-push 全量实跑）

| 项 | 结果 |
|---|---|
| 合计 | **239 套，812.7s，PASS 239 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0** |
| 关键套件 | L3 自编译 + stage2 固定点 278.54s PASS；大常量乘法 82/0；浮点契约锁 43/0；Wasm 三路 193/0；tryte 参考 46164 项 / 0 失败 |
| 远端更新 | `5fe25c1..0ef4985  cpp-frontend -> cpp-frontend` |

## 四、推送后状态

- 远端与本地齐平于 `0ef4985`；tag `wave3-complete` 已推（tag 推送用 `--no-verify`：它指向刚刚全量验证过的同一提交，无新内容）。
- Wave 1–3 的验收数字：std_lock 210/0、Golden 130 20/0、tri-tcc 列 130、转换矩阵 56/0、ABI 锁 40/0、
  census 659（字段直取 51 全在 `cpp_types.c` 内）、diffid 48/48 + 4/4、堆 46.7%（账本 126 条）。
- 下一段（Wave 4）从 `0ef4985` 起：S2 构建窗口 + M4-04（W1b 换底）∥ M3-06（F2-a 表达式 IR）。
  Wave 4 的额外硬约束（堆 50% 红线、S3 前 48.5% 暂停带、ABI 表冻结、严格 c23 编译）见
  [`INVARIANTS.md`](../../INVARIANTS.md) I-39 与 [`hard-gates.md`](../../hard-gates.md) G-HEAP-BUDGET。
