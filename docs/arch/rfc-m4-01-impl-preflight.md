# RFC-M4-01 实现预备审计（只读，2026-12-15）

**目的**：RFC-M4-01 已受理（2026-12-14 重提后复审通过，条件绑定实现批次）、前置 M3 F3 已合流；本页只做
实现前的只读清点——落点、护栏、预算，不写任何实现代码。审计对象为当前树 `16231f9`（`cc/cc.c` 17,965 行）。
依据：[`rfc/RFC-M4-01-异常展开终结节点.md`](../rfc/RFC-M4-01-异常展开终结节点.md) §七/§八。

## 一、契约面（已受理，定形为 E 形态）

| 项 | 内容 |
|---|---|
| 独立枚举（不动 `HirStmtOp`） | `enum { H_S_UNWIND = H_STMT_BASE + 32, H_S_CATCH = H_STMT_BASE + 33 };`（`H_STMT_BASE = 64`，`cc/hir.h:147`；`HirStmtOp` 现有 21 个成员，末尾 `H_S_BRANCH`） |
| 构造入口 | 统一走 `hir_stmt`（`hir_unwind(hc, obj, tag, land)` 宏）；**不新增构造器函数符号**（§七-1：A/B/D 形态 +840k 台阶被否决，E 形态 +5,031） |
| `H_S_UNWIND` 语义 | `a` 对象地址、`b` 类型标签、`c` 落地标签：存异常快照并置在飞标志，跳到本函数 catch 分派垫片 |
| `H_S_CATCH` 语义 | `u.label` 入口标签、`b` 处理器语句链、`ty` 捕获类型（NULL=`catch(...)`）；进入时快照异常并清在飞 |
| 跨帧传播 | 不引入运行时展开器：沿用函数级检查点 `l_eh_ckpt` → `if (__ex_active) { 析构; return; }`，清理序列由生产者照常发 `H_CALL` + `H_S_RETURN` |
| 复用（判据 5） | `l_scope_dtors`（`cpp/c/cpp_lower_stmt.c:57`）、`l_live_dtors`（`:76`）、`l_eh_ckpt`（`cpp/c/cpp_lower_eh.c:94`）、`l_eh_ret`（`cpp_lower_stmt.c:162`）、析构包装器唯一出口（`cpp/c/cpp_lower_ctor.c:309-323`） |

## 二、生产者落点（M4 侧，`TRV_CPP_IR=1` 分支）

| 位置 | 现状（只读观察） | 需做 |
|---|---|---|
| `cpp/c/cpp_lower_eh_stmt.c` throw | 文本降级：`__throw_obj(&(x), sizeof, ti)` / `__throw(v, sz)`，bare rethrow 重抛 `__ex_h*` 快照（`cpp_lower_eh_stmt.c:334-352` 附近） | `TRV_CPP_IR=1` 时改为发 `hir_unwind(hc, obj, tag, land)` 终结节点 |
| `cpp/c/cpp_lower_eh_stmt.c` `eh_try`（`:95` 起） | 文本降级：`__ex_new` 快照/清态（`:113-114`）、按 `__ex_ti` 分派 arm（`:157-165`）、分派垫片 `if (__ex_active) { chain }`（`:174`）、`l_eh_ckpt` 检查点（`:176`） | 落地改发 `H_S_CATCH`（`u.label` + 处理器链）；进入处理器时的快照/清态序列保持为普通语句 |
| `cpp/c/cpp_lower_eh.c` | `l_eh_ckpt`（`:94`）、`l_eh_ret`（`cpp_lower_stmt.c:162`）、`l_eh_guard`（`:91`）、`l_eh_call_count` / `l_eh_has_call` | 检查点与返回面继续复用；跨帧清理仍走 `l_live_dtors` / `l_scope_dtors` |
| `cpp/c/cpp_lower_ctor.c` | 析构包装器：在飞状态暂存/清零/恢复 + 逃逸析构体 = `exit(134)`（`:309-323`） | 不变（唯一出口） |
| `cpp/c/cpp_lower_stmt.c` | `l_scope_dtors` / `l_live_dtors` / `l_eh_ret` | 不变 |
| 自举子集约束 | — | 新增代码零 VLA、无二元 `& | ^`、不引链接单元外符号、单函数 ≤500 行 |

## 三、消费者落点（M3 侧，`cc/`）

| 位置 | 现状 | 需做 |
|---|---|---|
| `cc/cc.c` 语句发射分派 | `hr_emit_expr`（或同层语句分派）处理 `H_S_SEQ / H_S_EVAL / H_S_SWITCH / H_S_IF / H_S_LOOP / H_S_BREAK / H_S_CONTINUE / H_S_STORE / H_S_RETURN` 等（`cc/cc.c:13831` 起）；`H_S_LABEL / H_S_JUMP / H_S_BRANCH` 在降级后发射 | 新增 `H_S_UNWIND`（存快照 + 置在飞 + `emit_jal` 到垫片）与 `H_S_CATCH`（`lbl(u.label)` + 处理器链）两个分支，镜像既有文本协议序列 |
| `cc/cc.c` `hr_slot_check_walk` | 只校验 `H_LOCAL` / `H_FRAME` 槽（`cc/cc.c:14403-14436`） | 新节点若含槽引用需补遍历（当前 `H_S_UNWIND` 的 `a` 是对象地址表达式、`H_S_CATCH` 的 `b` 是语句链——确认是否需要入表） |
| `cc/hir.c` 规格/校验表 | 层 1 `REC_SPEC[]` 是记录（`REC_*`）规格，不是 `HirStmtOp` 规格；语句级校验在 `tests/cc_hir_verify_lock.py` 与 `cc_hir_spec_lock.py` | 按 RFC §七-2：校验器增 `H_S_UNWIND`（a/b/c 非空、c 标签可解析）与 `H_S_CATCH`（`u.label` 唯一、b 非空）；形态与行为二选一与现有校验器对齐后落两行规格 + 两行负例 |
| `cc/hir.h` | `HirStmtOp` 21 个成员 + `HirOp` 值节点；`HirNode` 共用一个 `u`（`int label` / `const char *sym`） | 只加独立 `enum { H_S_UNWIND = H_STMT_BASE + 32, H_S_CATCH = H_STMT_BASE + 33 };` 与 `hir_unwind` 宏（`cc/hir.h` 属共享契约，M3 侧提交，引用已受理 RFC） |
| `tests/cc_hir_verify_lock.py` | 现行 31/0；`WRITE_PAT`/`REBUILD_PAT` 只扫记录字 | 加两行规格（字段缺失 / 标签未定义各一）+ `--red` 变异要求锁红 |

## 四、测试护栏设计（`tests/cpp_eh_dual.py`，待实现）

- **语料**：T3 组 10 文件（`cpp/tests/`：`test35_eh.cpp`、`test35b_rethrow.cpp`、`test36_multicatch.cpp`、
  `test36b_rethrow_scope.cpp`、`test36c_terminate.cpp`、`test37_raii.cpp`、`test38_exinherit.cpp`、
  `test54_eh_rethrow.cpp`、`test80_ctor_body_throw.cpp`、`test83_dtor_throw_normal.cpp`、
  `test84_dtor_throw_member.cpp`、`test85_dtor_throw_unwind.cpp`；RFC 计 `throw` 14 / `try` 20 / `catch` 20）。
- **双轨比较**：C 文本路径 vs `TRV_CPP_IR=1` 直出路径的最终 `.trv` 逐字节相同（与 `hir_dual.py` 同口径）。
- **防真空断言（G-NOT-VACUOUS）**：直出侧真的构造了终结节点——每条含 `throw` 的语料 `unwind` 计数 ≥1、
  `catch` 计数与语料一致（由生产者/消费者计数探针输出，assume 环境变量）；mode 0 必须 `unwind=0`。
- **负例**：无匹配 catch → `main` 返回 134（`test46d_try_nocatch.cpp`）；catch 外 rethrow → 诚实拒绝。
- **形态矩阵**：`tests/matrix/` 只承接校验器可构造的形态（C 侧可表达部分）；C++ 专属以 `cpp_eh_dual.py` 为准。

## 五、堆预算与实测方案（受理条件 3）

- 受理条件：F2-b 剩余预算内 + 按三类预算数字记账；E 形态契约面 +5,031 tryte（46.65%，`1dbf224` 基线）。
- 当前基线（P2 后）：22,632,840 = 45.03%，49% 暂停带余量 1,997,554；实现批按 §七-1 的教训——
  **不得扩 `HirStmtOp`、不得新增构造器函数符号**；消费者发射分支与 `hir_stmt` 分派新增代码按批实测
  `tests/selfhost_heap.py` + `tools/heap_phase_probe.py`，若增量 > 剩余预算或峰值 ≥49% 停下回报。
- 实测步骤：实现批先跑 `selfhost_heap.py` 与 `heap_phase_probe.py`，读阶段表与 19 站点表；再 `hir_dual`
  / `cpp_eh_dual` / `routeb_golden` / `l2_tcc` / `diffid` / L3 / `gate_fast`。

## 六、条件绑定清单（落地时逐条核）

| # | 受理条件 | 核对方式 |
|---|---|---|
| 1 | 前置 M3 F3 合并 | 已满足（F3-a 十三片 + F3-b 三片，`6e085e3`） |
| 2 | 生产者与消费者同批合并，提交信息带 `RFC-M4-01` | `git log -1 --format=%B` 检查 |
| 3 | F2-b 剩余预算内，三类预算数字记账 | 账本 `heap_peak_tryte` + `heap_note`（实测） |
| 4 | `cpp_eh_dual.py` 启用断言（unwind/catch 计数）与字节恒等同时绿，禁止只测一轨 | 新套件 rc=0 且两断言行都 PASS |
| 5 | 失败即回滚该批，不降级成「terminate 也算过」 | 回滚记录（若失败） |
| 6 | 不新增第二套语义（清理序列走既有实现） | 生产者只发 `H_CALL` + `H_S_RETURN`；消费者只发协议序列 |

## 七、结论

RFC-M4-01 实现是**已受理、前置已满足、落点与护栏清楚**的同一批任务（生产者 M4 `cpp/c` + 消费者 M3
`cc/` 同提交）。本轮只读审计完成，未改任何代码；实现批次待 M3 F3-a 收尾/用户授权后按第五节方案启动。
