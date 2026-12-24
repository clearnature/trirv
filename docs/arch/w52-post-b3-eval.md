# W5.2-3 完成后的两项简短评估（2026-12-24）

状态：**只读评估 + 剖面实测**（不改代码）。B3-1 已落地 `5d6152a` / 回填 `cd39f2f`；本页回应 B3 收口后的两个指定问题。

## 1. `cc_deep`（fast 占 47.6%）为何慢，能否拆重子例提速 fast

**实测剖面**（`tmp/w52_probe/profile_cc_deep.py`，`tmp/w52_probe/cc_deep_profile.log`）：整测 **192.26s**，其中：

| 子进程 | 耗时 | 内容 |
|---|---:|---|
| `trirv_vm` × 1 | **190.39s** | `stage1.trv -- chain1500.c chain-1500_guest.trvo`（guest 编译器在 VM 里编译 1500 项链表达式，要求与 host `.trvo` 逐字节恒等，产物 63,073 B） |
| `trirv_vm` × 5 | 0.03–1.95s | `paren400` 0.19s、`longstr-20k` 0.36s、`paren10000_g` 0.38s、`deepcall.trv` 0.03s、`blocks1500.trv` 0.03s、`chain10000_g` 1.95s |
| host `trirv_cc` × 14 | 0.00–1.62s | `stage1` 构建 1.62s、`cap_chain_4315` 1.07s、`chain1500_host` 0.14s，其余 ≤0.01s |
| PyVM | — | deepcall 栈陷阱 `exit=135` |

- **为何慢**：不是死循环、不是步帽耗尽；是 guest `stage1.trv`（VM 解释执行的编译器）对 1500 项有效表达式走完整 parse/lower/emit 全链路——同一输入 host 编译仅 0.14s，VM 解释放大 + 63KB 产物发射使单次 guest 编译耗 190s。其余全部 19 个子进程合计仅 ~5.8s。
- **能否拆**：**能，且建议拆**。`chain-1500` 的 host 编译（0.14s）、`chain10000`/`paren10000` 双侧拒绝（~2s）、cap 边界、栈陷阱、blocks 已覆盖 fast 的浅层判定；guest `chain-1500` 字节恒等是唯一重子例，可移入 slow/full（或独立 `cc_deep_heavy.py`，由 Tier 2/里程碑跑）。
  - 预期：`cc_deep` 套件 192s→约 6s；fast 总墙钟节省约 **80–100s**（4 worker 下不是 190s 全墙，因其余套件并行填位；需实测确认）；fast 套件数不变或 +1（移出脚本登记 slow）。
  - 风险：guest 端 1500 深链栈安全字节恒等不再是 fast 每提交覆盖，只在里程碑/pre-push 全量覆盖；在 `cc_deep.py` 注释/登记中写清，禁止静默丢（列入 `run_all_tests.py` slow=True 而非删除）。
- **T1 落地实测（2026-12-24，提交 `917b51f`，未改 `cc/cc.c`）**：
  - `tests/cc_deep.py`：fast 侧 `chain-1500` 改 `chain_host_only`（只验 host 编译 63,073 B）；仍 12 项，**12/0，4.31s**（原 192.26s）。
  - 新增 `tests/cc_deep_heavy.py`（`run_all_tests.py` 登记 `slow=True`；full 282→**305** 套，fast 仍 **282** 套）：S 保留检查 + B guest stage1 恒等 63,073 B，**2/0，197.03s**（`--red` 3/0）。
  - 提交钩子 `.githooks/pre-commit --fast`：**282 套 466.1s 全绿**（PASS 282 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；日志 `tmp/w52_probe/t1_commit.log`）；较 B3-1 `531.9s` **省 65.8s（−12.4%）**。低于 80–100s 预估：重子例移出后墙钟由其他并行 VM/宿主套件长尾决定。
  - 门禁面照旧：`cc/cc.c` sha16 `5a4e237699e47fd1`、heap **14,106,636 = 28.064%**、`diffid`、golden、`BASE-A2` 350/353 均沿用 B3-1；全量 305 套留里程碑/pre-push。

## 2. M4-1a（host/guest 字节恒等矩阵，0.5–1.5 天）何时插队

- M4-1a 只加测试/契约（不改 `cc/cc.c` 语义）：以 `build_host_cc()` 编出的宿主 `trirv_cc` 与 VM guest stage1 编译器对固定矩阵（各整数宽度/符号、`char` 符号、移位、常量折叠、TF45 字面量、结构布局、`.trvo` 端序/编码）逐字节比对；失败项归因 host/guest 语义差，不先放锁。
- **建议时机**：在 B4 共享词法内核与 B5 统一诊断层之前插队（B3 已收口、当前无冲突改动）；收益是先把 host/guest 等价基线钉死，后续 B4/B5 每片可直接跑矩阵而不只看宿主列。执行顺序建议：
  - **T2 已落地（2026-12-24，提交 `c928d70`；[`m4-1a-matrix.md`](m4-1a-matrix.md)）**：`tests/cc_host_matrix.py` 15/0（2.63s；--red 8/0），11 正例 `.trvo` 字节恒等 + 3 负例诊断一致；fast 283/0 451.0s。
  1. 先做 `cc_deep` 拆分（测试面小改，约半天，立刻把 fast 反馈环拉短）；
  2. 紧接 M4-1a 矩阵（0.5–1.5 天），若发现实际 host/guest 差异则先修/登记再进 B4；
  3. 再续 B4（共享词法内核）→ B5（统一诊断，顺手把 `cpp_lexer.c` 的 `getenv("TRV_DIAG_COL")` 上移为 driver 标志）→ B6 收口。
- **不**在此阶段新造 `cc_host` 编译器或 Tier 0 运行器；Tier 0 成员表待 W5.2 收口后按 C1 评估另开小批。
