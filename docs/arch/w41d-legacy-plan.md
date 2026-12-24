# W4.1d A-3：legacy 退役逐符号计划（只读盘点，2026-12-24）

状态：**A-4 停点前置件；未删任何 `eval_*`/`gen_*`/`s_static` 主体；未改 `cc/cc.c`**。基线 `50d9ea2`
（代码仍 `ddb1548`，`cc/cc.c` 22,558 行，sha16 `dc706e54ffc2dacb`）。配套：[`architecture-blueprint-2026-12-24.md`](architecture-blueprint-2026-12-24.md)、
[`s27-gate-closure.md`](s27-gate-closure.md)、[`s28-enum-vla-recon.md`](s28-enum-vla-recon.md)、
[`w41d-object-lifecycle.md`](w41d-object-lifecycle.md)（B 轨分支）。

## 0. 四个对码订正（蓝图 A 轨的前提要跟着改）

| # | 蓝图原话 | 对码事实 | 影响 |
|---|---|---|---|
| 1 | 「A-2 修 `cpp/c` 的 parser/sema，严禁动 `cc/cc.c:4977/5021`」 | 6 个函数只是**住在** `cpp/c`；解析它们的是 `cc/cc.c` 的 C 前端——误判在 `is_vla_decl_ahead`（`:4977`，判别行 `:5014`）；`cpp/c` 没有自己的 C parser | A-2 的修复点必然在 `cc/cc.c`；红锁已写（`tests/hir_enum_vla.py`），修复**未落地**，等裁决 |
| 2 | 「A-6 只删 legacy-only（`eval_*`/`gen_*` 主体）」 | 正则调用图（过近似）：**legacy-only = 5 个函数 / 406 行**（`gen_stmt`@12938、`gen_stmt_r`、`gen_brtrue`@10534、`gen_vla_decl`@12867、`ret_conv_needed`@12929）；`eval_*` 8 个**全部共享**（`eval()` 有 57 个调用点，含 HIR 侧 `hir_expr_tree`@13791、`hir_tree_lower`@15125 与 `gen_func`@17635、`addr_of`@11321） | 按名前缀删会删掉共享代码；A-6 的可删面比蓝图设想小一个量级 |
| 3 | 「`_Complex` 7 = 1 个永久边界 + 6 例改显式拒绝」 | `_Complex` 是**已交付的 P5 子集特性**：`cc/cc.c` 8 个函数（`complex_type`@2926、`at_complex_declarator`@3749、`is_cx_part`@5265、`complex_struct_init`@5779、`type_is_complex_t`@11430、`complex_bin_into`@11435、`type_has_complex`@12684）+ `cc/type.c` `type_complex`@589；测试侧 **14 个套件**引用 | A1 = 撤特性 + 改写 14 套件，不是改绑 1 个探针 |
| 4 | 「吃满 0.963 点」 | 484,236 tryte 是 registry 第 6 行的「legacy 同台比较」估值，**未实测** | 不得当收益承诺 |

分类方法：`tmp/w41d/legacy_classify.py`（worktree `wt-legacy`）——抽 824 个顶层函数 → 正则调用图 →
以 `main` 为根、剪掉进入 legacy 入口 `gen_stmt` 的边（`gen_func` `:17667–17677` 的分派：IR 走
`gen_tree_body_via_hir`，回退或 `TRV_HIR_EXPR=0` 才 `gen_stmt`）→ 非可达集 = legacy-only。

## 1. 逐符号分类（A-3 交付物）

| 类别 | 符号 | 处置 |
|---|---|---|
| **legacy-only**（5 / 406 行） | `gen_stmt`、`gen_stmt_r`、`gen_brtrue`、`gen_vla_decl`、`ret_conv_needed` | 第一波删除候选；每删一个重算可达集（有二级孤儿） |
| **共享设施：被上述 5 个直接调用的 41 个** | `eval`、`eval_bin`/`eval_call`/`eval_cast`/`eval_compound`/`eval_leaf`/`eval_store`、`addr_of`、`findloc`、`gen_brfalse`、`gen_init_at`、`emit_ldst`、`emit_jal`/`emit_jalr0`、`load_imm`/`load_imm128`… | **不删**；`emit_*` 同时是 `gen_func_hir`/`hr_emit_*` 的发射层，`eval_*` 是表达式求值/常量折叠的单一实现 |
| **共享（非 legacy-only 直接调用）** | `eval_r`（只被 `eval` 调）、`collect_decls`（只被 `gen_func` 调）、`gen_glob_data`（只被 `main` 调）、`gen_init_list_node`、`s_static` | 同样不删；列入只为说明「名字像 legacy」≠ legacy-only |
| **HIR 边界** | `hr_lower`、`hr_*`、`hir_*_ok` 准入族、`hir_expr_tree`、`gen_func_hir`、`gen_tree_body_via_hir` | 生产者，不删 |
| **P5 `_Complex` 子集** | §0 #3 的 8 + 1 个函数 | 归 A1/A2 裁决，不混入 A-6 |

「二级孤儿」：删掉 5 个 legacy-only 后，41 个共享设施里只被它们调用的那部分会变成新的
legacy-only——必须**迭代到不动点**，每波独立提交、独立门禁，不一次性按名单删。

## 2. A-2（enum-VLA 6）与 DEF-ENUM-SHADOW-01：同一根因，同一把钥匙

**根因**：parser 前瞻 × sema 作用域视图不一致。`is_vla_decl_ahead` 把 `[...]` 内任何 `TK_ID` 判成运行期维度；
`parse_primary`（`:3405`）与 `named_const`（`:2748`）查枚举常量只看 `SK_ENUMC` 一类、**无视被变量/形参遮蔽**。

**DEF-ENUM-SHADOW-01（本次新发现，既有静默错编，两轨都错）**：

```c
enum { N = 4 };
int f(void){ int N = 3; return N; }      /* 应 3，VM 得 4 */
int g(void){ int N = 3; return N + 10; } /* 应 13，VM 得 14 */
int h(int N){ return N * 2; }            /* 应 6，VM 得 8 */
```
宿主 59，VM 两轨皆 45。合法 C、无诊断、结果错。

**what-if 实测**（`tmp/w41d/a2fix`、`a2sh`；宿主 gcc 构建，秒级；不落仓库源码）：

| 变体 | 内容 | 6 目标 HIRFN | `cc.c` 自身 1,034 函数 HIRFN 分布 | 63 单元产物变化（模式 0） | 遮蔽错编 |
|---|---|---|---|---|---|
| a2fix | 最窄前瞻：维度恰为「一个当前可见的枚举常量」才算定长 | 0→**1（6/6）** | 逐行不变 | **恰 2 个**（`cpp_ir_expr.c` 227,015→233,614 B；`cpp_ir_stmt.c` 602,077→596,803 B） | 仍错 |
| a2sh | a2fix + `parse_primary`/`named_const` 同走可见性判定 | 6/6 | 逐行不变 | 与 a2fix **逐字节相同**（遮蔽修复 0 波及） | **修复（VM=宿主=59）** |

红锁 `tests/hir_enum_vla.py`（未注册进 runner）：基线编译器 **15 PASS / 16 FAIL**（改前红）；a2sh **30 / 1**
（剩 D 锚点，因修复未落进真源码）。同族症状：`int a[N], b[M];` 在基线直接 `expect ';' got ','`。

**落地需要**：① 放行修改 `cc/cc.c`（`is_vla_decl_ahead` 判别 + 1 个可见性助手 + `parse_primary`/`named_const` 两处）；
② diffid 基线前移协议：恰 2 个输入（`cpp_ir_expr.c`/`cpp_ir_stmt.c`）的冻结期望改变，须独立迁移笔并登记；
③ 堆/L3 重测。**遮蔽修复单独看是 diffid 中性**（59 个可编单元 0 变化），可作独立缺陷子批先行。

## 3. `_Complex` 7：A1 / A2 对比

| | A1 显式拒绝 | A2 真语义（HIR） |
|---|---|---|
| 做什么 | 删 P5 子集（`cc.c` 8 函数 + `type.c` `type_complex`），`_Complex` 出诊断并非零退出 | 把 P5 的「内部 pair struct（re@0/im@9）」映射进 HIR，7 例转真支持 |
| 测试面 | **14 套件改写为拒绝断言**（`cc_complex`、`cc_complex_nested`、`cc_b4e_contract`、`cc_fstatic_init`、`cc_type_matrix`、`hir_float`、`hir_static`、`hir_other`、`hir_agginit`、`hir_default_gate`、`cc_compound_agg`、`cc_compound_lvalue`、`cc_float_guard`、`selfhost_std_lock`）+ `expectations.json`/`c_constructs.json` | 现有断言不动，回退 13→6→0 |
| 语言面 | **收缩**（撤掉已交付特性） | 不变 |
| 堆 | P5 代码行量级（未测，估 ≤0.1 点） | 未知 |
| 真实依赖 | `grep`：自举单元/运行库/`cpp/c` 输入里只有 `cc/type.c` 与 `cc/cc.c` 自身用到 `_Complex`；无 libc/头文件依赖 | — |

**建议（我的判断，待裁决）**：A1 的代价被蓝图低估了一个量级，而收益（边界清零 + 小量堆）不匹配；
A2 的 P5→HIR 映射是结构性工作但保住语言面。在 Month 4–6 之前，可接受「单一真值带一条登记在册的例外
（`_Complex` 7 走 legacy）」，不强行 A1。若仍选 A1，须用户明确批准语义边界变化，并按 14 套件排期。

## 4. oracle 替换设计（删 legacy 的前置）

现状：`TRV_HIR_EXPR=0` 的旧路径是活 oracle——引用该变量的测试文件 **330 个**，主用户 `hir_dual`（1144）、
`cpp_ir_dual`（2100）、`hir_general_c`（237）、`hir_default_gate`。legacy 一删，这些「两轨逐字节相同」的判据失去参照。

替换为三层，**先改绑、后删**：
1. **冻结 golden（对象层）**：在「mode0 ≡ mode1 对全部输入成立」的最后一笔，批量生成每个 dual 输入 mode1 产物的
   SHA-256 → `tests/golden/hir_dual_sha.json`、`cpp_ir_dual_sha.json`（输入路径 + 源 sha → 产物 sha）。`hir_dual`/
   `cpp_ir_dual`/`hir_general_c` 改为「mode1 产物 == golden」；`--red` 用「改一个输出字节必红」自证。
2. **diffid 扩面**：`tools/diffid.py`（`BASE_COMMIT=92937f5`，对象层 48 + 链接层 4）本来就是与 legacy 无关的
   冻结二进制 oracle；把 dual 输入集并入其对象层，作为第二只眼。
3. **行为三列**：宿主 clang / VM 退出码 + stdout 对拍，覆盖 golden 无法表达的语义。

**删除顺序**（每步独立提交 + diffid 0 + golden + L3 + 堆实测）：A-2 落地（13→7）→ 遮蔽缺陷修复 →
golden 改绑三套件 → `_Complex` 裁决落地（A1 或 A2）→ 撤 `TRV_HIR_EXPR=0` 逃生舱（回退 0）→
删 5 个 legacy-only（第一波）→ 重算可达集删二级孤儿（迭代到不动点）→ `eval_*` 不删（共享），留待 HIR 常量折叠替换。

## 5. A-4 停点请裁决

1. **A-2 修复点**：是否放行修改 `cc/cc.c`（`is_vla_decl_ahead` + 可见性助手）并迁移 2 个 diffid 输入的基线？
2. **DEF-ENUM-SHADOW-01**：既有静默错编，修复 diffid 中性——是否作为独立缺陷子批立即修（先于 A-2）？
3. **`_Complex`**：A1（撤特性 + 改 14 套件）还是 A2（HIR 真语义）/ 暂留例外？
4. **A-6 预期**：legacy-only 仅 5 函数 / 406 行，「−0.963 点」未实测——是否仍把 ≤28% 的主杠杆押在 A-6？

## 6. A-5 执行记录（2026-12-24；rebase + A-1 重测 + 两笔修复）

- **rebase**：`feat/rfc-m406-legacy-retire` 从 `50d9ea2` 迁到 `cpp-frontend` `8c6194c`（含 B 轨合并 `9789b19` + 推送回填；全量 299/299 PASS 1601.3s）。冲突 1 处（`docs/arch/README.md` 两行并列，已保留双方）。rebase 后两笔：`ebb8e1f`（A-2 红锁）→ `bb80ca7`（A-3 本计划）。
- **A-1 重测（弃）**：`lh` 负载阈值 0.75→0.70 变体（同树、同源仅此一处）官方堆 **14,245,542**（28.34%）vs 当前树 **14,206,347**（28.26%）→ **+39,195 更差** → 按「不降就弃」不落地。
- **DEF-ENUM-SHADOW-01 修复（`274e050`，diffid 中性）**：`is_enum_const_visible(name)`（普通标识符命名空间栈顶首个同名非标签条目须为 `SK_ENUMC`）+ `parse_primary`/`named_const` 两处查找过可见性。新红锁 `tests/hir_enum_shadow.py`（8 形态三列）：旧编译器 2 PASS / 7 FAIL → 9/0；`--red` 两变异 4/0。门禁：`hir_dual` 1144/0、`cpp_ir_dual` 2100/0、diffid 成立、heap 14,184,675 = 28.22%、L3 固定点 PASS、`std_lock` 208/0。
- **A-2 enum-VLA（`72c1bc1`）**：`is_vla_decl_ahead` 最窄规则——整个维度恰是一个当前可见的枚举常量 → 定长（C11 6.6p6）；其余带标识符维度照旧 VLA。`tests/hir_enum_vla.py` 注册：改前 15/16 红 → **31/0**，`--red` 两变异 4/0。门禁：`hir_dual` 1144/0、`cpp_ir_dual` 2100/0、`cpp_ir_gate_negative` 109/0（XFAIL 1）、`hir_default_gate` 13/0、`hir_general_c` 237/0、`hir_enum_shadow` 9/0、`hir_survey_tool` 20/0（小扫掠面 1,399 / 回退 **13→7** / 拒绝点 6→2，IR 1,392；下限 1050/5/2）、heap **14,185,791 = 28.22%**、L3 固定点 PASS、`std_lock` 208/0。diffid 对旧基线 92937f5：对象 50 同 / **不同 2**（`cpp_ir_expr.c`、`cpp_ir_stmt.c` = 修复面）、链接 4/4 同、ASan 0 → **基线前移到 `72c1bc1`**（`tools/diffid.py` + G-DIFFID 登记），前移后复测 52/52 + 4/4 + ASan 0。
- **残余回退 7 = `_Complex` 边界**（A-5 时点记录：当时按 §3 建议不选 A1；**已被 §8 的 A1 落地取代**——2026-12-24 按蓝图 A-4/A-7 定稿改为 A1 显式拒绝，解析期即拒、残余回退清零）。不删 `eval_*`/`gen_*` 主体（共享设施；legacy-only 5 函数 / 406 行的删除是 A-6）。

## 7. oracle 改绑冻结 golden（2026-12-24，`tests/_golden_dual.py`）

- 实现：`tests/_golden_dual.py`（`Golden`）；在「mode0 ≡ mode1 对全部输入成立」的最后一笔冻结每个 dual 输入的 mode1 产物 sha256 →
  `tests/golden/hir_dual_sha.json`（386 条）、`cpp_ir_dual_sha.json`（348 条）、`hir_general_c_sha.json`（117 条）；条目 = {src: 输入源 sha16, out: mode1 产物 sha256, rc: 退出码}。
- 判据改绑：三个双轨锁新增 `G golden <file>：N 条全匹配`（缺条目 / 源 sha 变 / 退出码变 / 产物 sha 变即红）+ `G golden 能红自证（改一个 nibble 必红）`；legacy 删除后仍可逐字节对照。
- 重新冻结只在两轨相同成立时：`TRV_GOLDEN_RECORD=1 python3 tests/<suite>.py`（正常运行绝不写文件）。
- 覆盖：`hir_dual` 1146/0（原 1144）、`cpp_ir_dual` 2438/0（原 2100）、`hir_general_c` 239/0（原 237）；三套新增的 `G` 行均为独立检查。

## 8. A1 `_Complex` 显式拒绝（2026-12-24 落地）

- **决策**：按蓝图 A-4/A-7 的 A1 定稿执行（撤销 P5 复数子集；真语义留 Month 4–6 tricpp 轨）。§3 的建议与 §6 的「不选 A1」为 A-5 时点记录，已被本批取代。
- **编译器**：`cc/cc.c` `parse_type_adt` 三处类型说明符入口（`long double _Complex`、`_Complex [float|double|long double]`、`double/float _Complex`）统一调 `cx_reject_complex()`：`L%d: UNSUPPORTED: _Complex 不支持（W4.1d A1 显式拒绝；P5 复数子集已撤）` → `exit(2)`、不产出产物；原 `complex_type()` 无调用点随之删除。净 −3 行（+11/−14），**无新增堆分配路径**。
- **测试面改判（全部实测）**：
  - `tests/cc_complex.py`：原 P5 10 项成功契约 → 10 拒绝断言 + 6 个 `aggregate_init` 迁出形态 = **16/0**（非零 + `UNSUPPORTED: _Complex` + 不产物）。
  - `tests/cc_complex_nested.py`：原 22 个嵌套/匿名/数组/写回/传参/union `_Complex` 形态 → 22 拒绝断言 + tri-tcc 同拒（两编译器一致）+ mx455 40 层匿名 struct <5s = **24/0**；`--red` 两变异（删诊断/删调用点）全红 **2/0**。
  - `tests/cc_float_guard.py`：移除 `_Complex` 正例豁免；`NEG_CX` 12 拒绝断言（含原 11 P5 拼写 + 原 `double r = __real__ z`）；D2 抽掉拒绝体变异全表红；D4 放行分支锚点更新；**59/59**（`--red` 59/59）。
  - `tests/cc_compound_lvalue.py`：原 2 个 `_Complex` 成功 OUT_CASE 迁入 NEG 拒绝表（现有 4 条 `_Complex` 拒绝），**27/0**；`tests/cc_compound_agg.py` 移除 `_Complex +=` 正例 **18/0**。
  - `tests/cc_b4e_contract.py`：R09 改判解析期拒绝（`UNSUPPORTED: _Complex`）**43/0**；`tests/cc_type_matrix.py` `member_complex` → `want_reject` **57/0**；`tests/cc_fstatic_init.py` A52–A55 → D17–D20 拒绝 **142/0**。
  - `tests/matrix/aggregate_init.c`：移除 `_Complex` 结构体/静态对象/6 个形状（3 正例 + 3 边界），矩阵 28/16 → **25/13**，`tests/cc_matrix.py` **161/0**（aggregate_init 38 形状）；`tests/matrix/README.md` 同步。
  - `tests/hir_float.py`：移除 6 个 `_Complex` HIRFN=0 排除钉（28 目标不动）**54/0**；`tests/hir_agginit.py`：90_reject_complex 改两轨拒绝钉 **68/0**；`tests/hir_default_gate.py`：`_Complex` 边界默认与 `TRV_HIR_EXPR=0` 两档显式拒绝 **12/0**。
  - `tests/corpus/c11_c23/expectations.json`：90_reject_complex 的 `trirv_cc` 覆盖改为 `reject / UNSUPPORTED: _Complex`（`c11_c23_cc` **40/0**）；`tests/corpus/c_constructs.json`：`complex_real_imag` 改 `by_design / cc=false`（`cc_c_constructs` **3/0**，收 107/127，M2-3a 缺口仍 0/12）。
  - `tests/hir_survey_tool.py`：小扫掠面 **1,392 函数 / 回退 0 / 拒绝点 0（IR 1,392 = 100%）**，`KNOWN_SKIP` 14→15（90_reject_complex 进模式 0 不可编清单），下限调 1050/0/0；`--red` 改为合成回退记录自证（零回退世界）**32/0**。
  - `tests/hir_general_c.py`：扫掠 **131 文件 / 模式 0 可编 116 / 2,432 函数 / IR 2,432 = 100.0% / HIRFB 0**；golden 重冻 116 条（`TRV_GOLDEN_RECORD=1`；删 `S:90_reject_complex.c`，变更 2 条 = `S:cc/cc.c`、`S:tests/matrix/aggregate_init.c`，均源 sha 变）；正常复核 **237/0**（116 条全匹配）。
- **未做/边界**：P5 内部残留 `complex_struct_init` / `type_is_complex_t` / `complex_bin_into` / `type_has_complex_r` / `type_has_complex` / `is_cx_part` / `is_cx_member_node` / `cc/type.c:type_complex` 仍为不可达死路径（`at_complex_declarator` 是 C 声明符文法助手，不是 P5，**不得按名删除**）；清理归 A1-b 单列，不混入 A-6。堆未重测（按 2026-12-24 门禁口径默认不跑门禁；无新分配路径），账本沿用 A-2 实测 14,185,791 = 28.22% 并注明。diffid 输入面（`tests/corpus/*.c`、`cpp/c/*.c`、`cc/cc.c`）无 `_Complex` 关键字，未重跑；里程碑/推送前按基线协议复测。

## 9. 撤 `TRV_HIR_EXPR=0` 逃生舱 + A-6 前置核查（2026-12-24）

- **编译器**：`cc/cc.c` `gen_func` 的 `hbase` 去掉 `!(hx && !strcmp(hx,"0"))`（`hx=getenv("TRV_HIR_EXPR")` 整行删除）；IR 路径成为唯一代码生成路径，`TRV_HIR_EXPR` 不再改变分派（`TRV_HIR_EXPR_STATS` 保留为 HIRFN/HIRSTATS/HIRFB 诊断开关）。准入层（VMT/返回类型/形状）与 `hir_tree_ok` 失败时的整函数回退仍然保留（回退计数 HIRFB + `gen_stmt` 尾接）。
- **缓存键**：`tests/_build_cache.py` `compile_env_key` 移出 `TRV_HIR_EXPR`（默认/0/1 三态同键；`TRV_CPP_IR` 仍区分，`x2_default_direct` 31/0 复核）。
- **测试改判（定向实测）**：`hir_default_gate.py` 12/0（B 改为「逃生舱已撤：=0 仍走 IR，ir/HIRFN 与默认相同」；E 改为三态同键；A/C/D 不变）；`hir_dual.py` 765/0（去掉 mode 0 编译与「mode 0 ir=0」钉；单轨 IR + 冻结 golden 386 条全匹配；`CASES` 的 15 个 `want_ir=False` 回退钉仍照旧）；`hir_fallback.py` 439/0；`hir_type_annot_lock.py` 4/0；`lex_escape.py` 336/0（含自举列）；`hir_arr_2d.py` 120/0；`hir_call_misc.py` 96/0；`hir_general_c.py` 237/0（golden 重冻 116 条；仅 `S:cc/cc.c` 的 src/out 变，`S:tests/matrix/aggregate_init.c` 不变；131 文件/可编 116/2,432 函数 IR 100%/HIRFB 0）；冒烟：简单函数两档 HIRFN 1/1、`HIRSTATS ir=2 total=2`。
- **A-6 前置核查（未删任何 `eval_*`/`gen_*` 主体；阻塞项）**：
  - `TRV_HIR_EXPR=0` 已撤且扫掠面回退为 0（小扫掠 1,392/0/0；`hir_general_c` 2,432/2,432 IR），但**这不是全语言回退 0**：`hir_dual` 仍有 15 个 `want_ir=False` 回退形态（VLA、全局 char 复合赋值、下标复合赋值、`(*q).v +=`、VLA sizeof、double 指针写、聚合体数组成员取址、VLA 下标基址、VLA 退化、静态局部 struct、volatile 全局实参等）；VLA 冒烟（`int f(int n){ int a[n]; ... }`）两档均 `HIRFN f 0`、`ir=1 total=2`；VMT（运行期数组形参）在 `hbase` 里仍 `hvmt` 回退。
  - `gen_func` 仍在两处调用 `gen_stmt`（`if(!hdid) gen_stmt(...)` 与 `else gen_stmt(...)`），因此 A-3 列出的 legacy-only 5 函数（`gen_stmt`/`gen_stmt_r`/`gen_brtrue`/`gen_vla_decl`/`ret_conv_needed`）**不是死代码**；此时按 A-6 删除会直接打断 VLA/VMT 等已交付语义（`hir_enum_vla`、`hir_dual` 回退钉会红）。A-6 阻塞，待用户裁决：① 暂不删、保留 legacy fallback 为已登记边界；② 先把剩余回退形态在 HIR 落地（或改硬拒）再删；③ 只做 A1-b P5 死代码清理后转 A-7。
