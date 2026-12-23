# S21-0 只读盘点：STMT 9（goto / 具名标签）+ what-if 探针（2026-12-23）

状态：**S21-0 只读盘点完成**（不改主树 `cc/cc.c`）；基线 HEAD `0925590`（S20 收口，`cc/cc.c`
22,231 行 / sha16 `201eca4fb54ce5f7`；全表 2,406 函数 / IR 2,358 = 98.00% / 回退 48）。

## 一、目标盘点：9 个函数全部落 `hir_tree_ok#13`

| # | TU : 函数 | 函数内语法 | 阻塞点 |
|---:|---|---|---|
| 1 | `tests/corpus/type_whitebox.c:parse_suffixes` | `goto bad` ×4 + `bad:` | `hir_tree_ok#13`（返回 0，最终 `return 0`） |
| 2 | `cc/type.c:parse_suffixes` | 同上（`type.c` 独立 TU） | 同一实现，同上 |
| 3 | `cc/cc.c:parse_suffixes` | 同上（`type.c` 经 `#include` 进 `cc/cc.c` TU） | 同一实现，同上 |
| 4 | `tests/matrix/asm_layout.c:rl_fc` | `if(n<0) goto rl_cskip;` + `rl_cskip:` | `hir_tree_ok#13` |
| 5 | `cc/cc.c:pp_process` | `goto skip` ×7 + `skip:` | `hir_tree_ok#13` |
| 6 | `cc/cc.c:parse_decl` | `goto next_declarator` + `next_declarator:` | `hir_tree_ok#13` |
| 7 | `cc/cc.c:parse_decl_simple_adt` | `goto fail` ×14 + `fail:` | `hir_tree_ok#13` |
| 8 | `cc/cc.c:struct_def_semi` | `goto member_reg` + `member_reg:` | `hir_tree_ok#13` |
| 9 | `cc/cc.c:parse_program` | `goto top_fn_begin` + `top_fn_begin:` | `hir_tree_ok#13` |

**口径**：`parse_suffixes` 在 3 个 TU 各编译一次（同一份 `cc/type.c` 源码），合计 9 个被扫掠函数、
7 个唯一源码函数；全部是 C11 6.8.1/6.8.6 的合法 `goto`/标签语句。排除的 39 个（S20 后）中没有
其他 STMT 形态；`hir_tree_ok` 的 switch/for/while/do/break/continue/if/块/声明均已覆盖。

## 二、无设计性回退确认（S21-1）

- `cc/hir.h:178-179` 已有 `H_S_GOTO`（`u.sym`）与 `H_S_TAG`（`u.sym`，`b` 其后语句链）两节点；
  旧路径 `cc/cc.c:12850-12851` 已按 `lbl(n->s)+ngtlbl(GOTOL)` / `emit_jal(ZERO,n->s)+ngtlbl(GOTOG)`
  发射；缺少的只是 HIR 判据、降低、树结构校验与发射器分支。
- **0 新 HIR 节点、0 新 sub、0 `cc/hir.h`/`cc/hir.c` 改动**（`hir_verify` 默认分支不拒绝这两节点；
  `goto_check()` 在 `lower_function_now` 第 19874 行统一调用，`gen_func_hir` 第 17094 行逐函数清零
  标签集；旧路径按 `u.sym` 原名建 atom，HIR 发射同一标签名保持逐字节恒等）。
- 9/9 目标均为合法 C 静态语义/控制流形态，无 `_Complex`/位域/不可表达节点等设计边界；不触发
  RFC-M4-07。唯一既有边界：不同函数内同名标签会被全局 atom 预检拒绝（`mode0` 同样拒绝，非本片范围）。

## 三、只读 what-if 探针（`tmp/w24/s21_probe`，临时副本，不改主树）

在临时 `cc/cc.c` 副本加 24 行（`hir_tree_ok` 联合条件、`hir_tree_lower` N_LABEL/N_GOTO 两分支、
`hr_tree_struct_bad` 两分支、`hr_emit_expr` 两分支），用宿主 `gcc -O2` 建探针编译器：
- 目标 TU 全部通过且目标函数 HIRFN=1：`type_whitebox.c` **150/150** IR、`cc/type.c` **85/85**、
  `asm_layout.c` **23/23**、`cc/cc.c` **1014/1017**（剩余 3 个为 `hv_const_ok`/`cx_errorf`/
  `hirl_remap_slots`，分属 S26/S24/S25）。
- 4 个目标 TU 的 `TRV_HIR_EXPR=0/1` 产物逐字节相同（`tw`/`ty`/`al`/`cc.trvo` 全 cmp 相同）。
- 8 个形态（`goto_forward=4`、`goto_loop=10`、`label_nested=3`、`goto_block=10`、
  `goto_two_sources=4`、`label_at_end=5`、`goto_inside_if=10`、`goto_switch=4`）：宿主 clang /
  模式 0 / IR 三列退出码一致且两轨 `.trv` 逐字节相同；未定义标签在两轨均报同一诊断并非零退出。
- 反例：不同函数同名标签在模式 0/1 都被既有全局 atom 预检拒绝，不纳入 S21 支持面。
- 预期落地后：回退 **48 → 39**、IR **2,358 → 2,367 / 2,406 = 98.38%**；小扫掠面回退 39→30
  （阈值在 S21-3 实测后下调，不预写）。

## 四、实现面与风险（预计 +24 行，0 新节点/sub）

1. `hir_tree_ok`（`cc/cc.c:14421`）：把 `st->k==N_LABEL||st->k==N_GOTO` 并入 `N_BREAK||N_CONT`
   的 `return 1`（不新增 return 序号，survey `hir_tree_ok#13` 锚不漂）。
2. `hir_tree_lower`（`cc/cc.c:15075`）：`N_LABEL→H_S_TAG`、`N_GOTO→H_S_GOTO`，`u.sym` 用
   `arena_strdup(&hc->pool,st->s)`；C 前端把标签作为 `H_S_SEQ` 链中的叶节点（`H_S_TAG.b=NULL`，
   后续语句留在外层链；发射/结构校验支持可选 `b` 链）。
3. `hr_tree_struct_bad`（`cc/cc.c:17034`）：新增 `H_S_GOTO`（只带 `u.sym`，无 a/b/c）与 `H_S_TAG`
   （`u.sym` 非空、a/c 空、可选递归 `b`）合法分支；否则发射前内部校验必失败。
4. `hr_emit_expr`（`cc/cc.c:16036`）：`H_S_GOTO` 镜像 `emit_jal(ZERO,SYM)+ngtlbl(GOTOG,SYM)`；
   `H_S_TAG` 镜像 `lbl(SYM)+ngtlbl(GOTOL,SYM)`（有 `b` 时递归发射）；不改 `CG.TDN`（与旧路径
   N_LABEL/N_GOTO 一致）。
- 风险：`H_S_TAG` 漏结构校验 → 现仓库出口为 `internal: HIR 树结构校验失败（发射前）`（探针已实
  测抓到并补）；`goto_check` 依赖两条 `ngtlbl` 登记，漏登记会误报未定义标签；标签名沿用 atom 原名，
  无 `newlbl` 重编号。无需改 `cc/hir.c`（不放松验证）。

## 五、下一步（S21-2 → S21-5）

S21-2 红锁 `tests/hir_stmt.py`（9 目标 HIRFN 钉 + 形态矩阵 8 格 + `--red` 准入/降低/值变异），基线应
9 目标 + 8 形态全红、A 段绿；S21-3 实现并复测全表（预期回退 39）、survey 锚点/阈值、`hir_dual`/
`hir_general_c`；S21-4 diffid/L3/heap/phase/std_lock + 账本；S21-5 隔离全量 289 套 + 推送。

## 六、S21 落地结果（2026-12-23；红锁 `c4a4b82` / 实现 `c874254`）

- **9/9 翻转**：`tests/hir_stmt.py` 改前 **11 PASS / 17 FAIL** → 落地 **28 / 0**；`--red` **6 / 0**（准入/降低 B 红 +
  跳转漏发/重复发 A 红）。`cc/cc.c` 22,231→22,254 行（+23），sha16 `b939a66cbc9d2b8e`；0 新节点/0 新 sub/
  0 `cc/hir.c` 改动（复用既有 `H_S_GOTO`/`H_S_TAG`；标签为 `H_S_SEQ` 链叶节点 `b=NULL`，发射/结构校验
  支持可选 `b` 链）。
- **覆盖复测**：全表 **2,406 函数 / IR 2,367 = 98.4% / 回退 39**（48−9）；`hir_general_c` **237/0**（131 文件 /
  模式0可编 117 / 两轨逐字节相同 117 / HIRFB 0）、`hir_dual` **1144/0**（0 改判）、`hir_survey_tool` **20/0**
  （小扫掠 1,389 / IR 1,353 / 回退 36 / 19 拒绝点；MIN_FALLBACK 31 / MIN_SITES 16）、`hir_agginit` 72/0、
  `hir_static` 25/0、`hir_float` 60/0、`hir_local_init` 98/0、`hir_fallback` 439/0、`cc_matrix` 167/0、
  `cc_type_unit` 16/0、`hir_word_scalar` 806/0、`hir_cond_unsigned` 608/0、`hir_arr_2d` 120/0、`hir_str_literal` 132/0。
- **四道门 / 实测**：`diffid` 输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标相同 52 不同 0 / 最终链接
  4/4 / ASan·UBSan 0（自编译输入 1,263,629 B sha256 `9fb9676277b0f23a…`）；`L3` 固定点 PASS（stage2≡stage1 +
  电池 29/0×2；hermetic 未跑）；`selfhost_heap --tag s21` 17/0 峰值 **16,155,072 / 50,266,112 = 32.14%**
  （较 S20 +62,802 tryte / +0.12 点；≤33% 余 432,744 tryte / 0.86 点；解析完成 15,635,331 = 31.11%）；
  `heap_phase_probe --steps 75000000000 --tag s21` **61,788,234,443 步 / 564.47 s / 109.46 MIPS** / halted=1，
  75e9 余量 13,211,765,557 步（17.62%），较 S20 +747,310,999 步（+1.22%），未触 100e9；阶段 brk 峰值
  32,932,252 − 16,777,216 = 16,155,036（32.14%），大请求 15 站点 / 96 事件 / grew 43 / 合计 12,140,955 /
  maxhole 519,849，无新增悬崖；`selfhost_std_lock` 217/0、`unsafe_block_lock` BASE-A2 31/0、`test_script_paths`
  18/0、`hir_default_gate` 13/0。
- **隔离全量（S21-5）**：worktree `tmp/routeb/step10/s21 @ d2062c2`（`--jobs 4`）**290/290 PASS**，966.1 s，
  0 FAIL/XFAIL/XPASS/TIMEOUT/MISS（日志 `tmp/w24/s21_full.log`；worktree 自举堆峰值 16,155,045；主树
  `--tag s21` 实测 16,155,072 = 32.14%）。
