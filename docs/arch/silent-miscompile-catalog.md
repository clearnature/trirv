# 静默错编 / 静默降级清单（BASE-A1）

状态：**BASE 工作线 A1 只读盘点**（2026-12-22；W4.2；不碰 `cc/cc.c`，不改堆）。对应工作线见
[`workstreams.md`](workstreams.md) §四「BASE 线：退可守底座」；任务口径见
[`m3-m4-completion-audit.md`](m3-m4-completion-audit.md) W4.2。

## 1. 口径

本清单把「编译器没给出正确行为」拆成五类，避免把不同性质混成一句「不支持」：

| 类 | 判据 | 是否本清单重点 |
|---|---|---|
| **静默错编** | 编译器接受并产出可执行产物（不报错），运行结果与源码/目标模型语义不符 | **是** |
| **静默丢条 / 静默清零** | 定长表满、越界或未初始化路径导致某条记录/某语义被悄悄丢弃或归零 | **是** |
| **响亮拒绝** | 非零退出 + 诊断（`UNSUPPORTED:` / 语法错误）+ 不写产物 | 否（是安全侧；目录见 §4） |
| **显式回退 / 降级** | 目标子集不支持时整函数回退旧路径，或模式 0 文本降级；有计数/门禁/诊断，不伪装成完成 | 记录边界；单列为「降级」 |
| **目标模型差异** | 45-trit 整数/本征位运算/TF40/TriRV ABI 与宿主 C 不同，按目标模型正确则不是缺陷 | 否（用目标 oracle 判） |

判据必须有**可复现证据**：红锁（改前 FAIL / 改后 PASS）、宿主/VM 手算期望、双轨逐字节对拍、ASan/UBSan、
diffid/L3 或源码审计锚。只看「测试全绿」不等于无静默错编——见 §5 的覆盖边界。

## 2. 盘点基数（只读扫描）

对 `docs/`、`tests/`、`cc/`、`cpp/c/`、`tools/` 扫描本轮关键词（静默错编/降级/DEF-/未修/语料内已测等）：
**1,223 处命中 / 163 文件**（原始明细见本地只读产物 `tmp/w24/w42_a1_inventory.txt`，不入库）。高频 `DEF-*` 标识包括
`DEF-RELAX-01`、`DEF-F2BOOL-CAST-01`、`DEF-FCMP-TYPE-01`、`DEF-TRVO-PARAM-01`、`DEF-COND-TYPE-01`、
`DEF-INIT-STR-01`、`DEF-ALND-01`、`DEF-COMPOUND-AGG-01`、`DEF-DECL-MIX-01`、`DEF-PARAM-01`、
`DEF-FNEG-CONTEXT-01`、`DEF-TRAMPO-LO-01`、`DEF-HIR-STALE-01`、`DEF-FLOAT-STATIC-INIT-01`、`DEF-INT-LIT-01`、
`DEF-GLOB-CL-01`、`DEF-HIR-CVAL-DEREF-01`、`DEF-INIT-ANON-01`、`DEF-FPARSE-01`、`DEF-LEX-ESCAPE-01`、
`DEF-CL-NARROW-01`、`DEF-HIR-NEGCASE-01`、`DEF-HIR-DROP-NULLSTMT-01`。这不是缺陷总数：很多是已修复条目的
回指/回归注记；正式状态以 `INVARIANTS.md`、审核页、账本与各锁为准。

`cc/cc.c` 的 `fprintf(stderr,"UNSUPPORTED:` 扫描（同日）集中为：VLA 维度/初始化式/空首维、`_Generic` 限定符、
全局非恒量初始化、`_BitInt` 静态初始化非整常量、VMT 维度超限、局部空数组、表达式临时深度/帧偏移范围、
未声明标识符/寄存器取址/未知成员、`_Complex` 非子集上下文、`__tint/__tbool` 约束、freg 池耗尽、负/超大移位、
`__builtin_tri_lit` 实参、数据区越栈基址等。这些是**显式拒绝**，不应统计为静默错编；其测试覆盖随各锁流转。

## 3. 已关闭的静默错编 / 静默丢条实例（证据锚）

| 缺陷 / 族 | 症状（错编面） | 关闭证据 |
|---|---|---|
| `DEF-HIR-LOOPIDX-SUM-01` | 循环 `return (char *)(s + i)` 算成 `s + 0`（索引寄存器未乘元素大小） | 修 H1 `ef2e857`；`tests/hir_ptrarith.py` 273/0（形态矩阵 + 5 份实害） |
| `DEF-HIR-DROP-NULLSTMT-01` / `DEF-HIR-ADMIT-EARLYRET-01` | lowering 失败空树被当空语句/跳过；准入漏检提前 return/聚合实参 | 修 `7150c6c` / `320df03`；`tests/hir_fallback.py` + 发射前结构校验 |
| `DEF-HIR-ARRDECAY-SCALE-01` | 退化局部数组名在指针算术/指针差/存储宽度三消费点按整个数组取尺寸 | 修 `e9c5398`；`tests/hir_arrdecay_arith.py` + T11 数组槽形态 |
| `DEF-HIR-CVAL-DEREF-01` / `-CONST-01` / `-PTR-01` | 值位置复合赋值：解引用基址/常量双重取负/指针对象不按 pointee 缩放 | 修 `0992224`（发射器决策树镜像）；`hir_dual` cmpnd 45 例矩阵 + 合成正例 |
| `DEF-HIR-RET-SRET-CALL-01` | `return b.make(5)` 直返被调方暂存缓冲地址 | 修 `0992224`；`H_S_RETURN` 分支序镜像 + sret 矩阵 16 例 |
| `DEF-X1-CADD-TY-01` | X1 生产端 CADD/CSUB 节点类型误写为槽指针类型 | 修 `0992224`；`cpp_ir_dual` 合成正例 + `cpp_ir_gate.c` 契约 |
| `DEF-HIR-NEGCASE-01` | HIR 路径负常量字面量丢符号位（17 站点 `HirWord` 转换） | 修 `d7ad8f2`；`hir_dual` 844/0 |
| `DEF-RELAX-01` / `DEF-TRAMPO-LO-01` | 汇编弛豫定点/压缩跳板低段 ADDI 槽不可重写 | 修 `a96d2db`/`4347419`；`cc_relax_fixpoint.py`、`cc_trampo.py` |
| `DEF-LEX-ESCAPE-01`（#107） | 词法/字符字面量转义 `\v\f` 等按字母静默解码 | 修 `92937f5`；`cc_declit*` 四列锁 336/0 |
| `DEF-FPARSE-01` | 浮点十进制→TF40 经宿主 binary64 的舍入/架构错误 | 架构重写（三进制纯整数解析）；`cc_float_parse.py`、`cc_float_guard.py` 等 |
| `DEF-COND-TYPE-01` / `DEF-FCMP-TYPE-01` / `DEF-F2BOOL-CAST-01` | 条件/比较/真值表达式结果误标 double / 截断转 bool | 各条件/比较/浮点转 bool 锁（`cc_cond_type.py`、`cc_cmp_type.py`、`cc_f2bool.py`） |
| `DEF-COMPOUND-AGG-01` / `DEF-FNEG-CONTEXT-01` | 聚合体复合赋值误接受；一元负在赋值/二元/return 误拒或错判 | 各契约锁（`cc_compound_agg.py` 19/0、`cc_b4e_contract.py` 43/0） |
| 窄化族 `DEF-CAST-NARROW-*` | `(char)` 运行期/常量/静态/return 三路给出不同答案 | `cc_float_narrow_threeway.py` 23 项、`cc_float_convert.py`、threeway 对拍 |
| 初值族 `DEF-INIT-STR-01/02`、`DEF-DIAG-STRLEAF-01`、`DEF-INT-2DSTR-01` | 字符串/二维数组初始化重复规则、诊断与展开器漂移；二维串按行容量 | `cc_init_*` 锁、`cc_init_2dstr.py`、ADR-52 视图 |
| `DEF-TRVO-PARAM-01`、`DEF-ALND-01`、`DEF-PARAM-01` | 固定表/导入形参越界静默丢条或编译器越界写 | `cc_trvo_param.py`、`cc_alnd.py`、`cc_param.py`；定长表生命周期页 |
| TRVO 局部标签（本轮 G-M3-1 暴露） | 转发闭包 `_X<seq>_<n>` 再导入撞名；用户 `goto` 标签（musl `tail:`）跨单元重名 | 修 `162477f`；`tvo_relabel`/`tvo_ulabel_rename` + `trvo_e2e` 36/0、`cc_trvo_link` 57/0、`cc_fn_addr_static` 56/0 |

补充：上述 C 前端/源码缺陷的当前总验收由 **281/281 隔离全量门禁**（`push_w51b @363556e`，933.9s；含 W5.1 lazy lex、
W4.1 探针适配与 W2.4-①c/BASE-A2 锁）与 `diffid` 52/52 + 4/4（ASan/UBSan 0，`fd9325a`）、L3 stage2 固定点覆盖；详见 `docs/archive/push-segments/PUSH-SEGMENT-51.md` 与账本 260。
（前一段 W2.4 尾账基线 277/277 见 `docs/archive/push-segments/PUSH-SEGMENT-48.md` 与账本 256。）

## 4. 仍在册的降级 / 未清项（不误报为「已解决」）

这些项不等于都已触发静默错编，但属于「退可守」必须持续登记的面；改动时按对应锁/审核页复核：

- **M3 架构债（非静默错编；①b/①c 已完成，仅留边界允许表）**：`W2.4-①b` 已迁 AST 预标注 + `ast_node_ty`（HIR 族
  0 `expr_type_adt`）；`W2.4-①c` 已按 RFC-M4-04（用户 2026-12-22 批准，`a943feb`）把 `SYM.FNS` 统一为 `SymFn` 表 +
  访问器，`hirl_endfunc`/`gen_func_hir` 去假 `N_FUNC/N_BLOCK`、`HirlRec.fnode` 删除，不改 HIR ABI/文本；准入/降低
  30 函数/42 次 + 6 原型 AST `Node*` 留作边界允许表（逐条理由 + `tests/hir_ast_boundary_lock.py` 只减不增）；
  legacy/parser 164 次 `expr_type_adt`/424 次 `Node*` 保留给 `TRV_HIR_EXPR=0` 与 107 回退函数；详见
  [`w24-tail-audit.md`](w24-tail-audit.md)、[`RFC-M4-04`](../rfc/RFC-M4-04-符号表与Typed-HIR的AST边界.md)。C++ T2-b 的
- **C++ 已知静默/两轨同错**：`DEF-CPP-INT-LIT-01`（>64 位整数字面量按宿主 long long 回绕；XFAIL 1，直出/降级
  契约待修）；新的 `c-testsuite`/C++ 语料若落入未支持降级，按其分类器+红锁处理，不按「全绿」推断全语言正确。
- **显式回退不是静默正确**：`TRV_HIR_EXPR=0`（旧路径）、`TRV_HIR_EXPR_STATS` 的 `HIRFB` 回退、`TRV_PEEP`
  研究开关、`TRV_UNRESOLVED=ignore-all`（部分链接）都必须保持显式门禁/计数；正常默认编译不得靠关校验或
  忽略返回码通过。默认 HIR 路径当前有 `hir_default_gate` 13/0 与 `hir_pass_gate_lock` 7/0 钉住。
- **不被本清单当作 C 语义的差异**：45-trit 字宽（`sizeof(int)` 9 tryte）、本征 `& | ^ << >>` 逐 trit 语义
  （如 `1<<1=3`、`6^3=0`、`13&7=4`）、TF40 raw、`_Bool`/char 模型、TRVO 链接 ABI、VLA 维度/内存上限；
  对拍必须用目标模型/相应 oracle，不拿宿主二进制结果反推缺陷。
- **OS/运行时边界**：guest 无 fork/exec/pipe/getdents 等；不在清单的「可执行程序」范围内，属于目标平台约束。
- **未完成 BASE 子项**：原 A2（unsafe 面 + 只减不增统计锁）、A3（「语料内已测」措辞修正）已于 2026-12-22 落档
  （[`unsafe-surface.md`](unsafe-surface.md) + `tests/unsafe_block_lock.py`；本页 §6 口径与证据回填）；本文件保持 A1 盘点范围。

## 6. 「语料内已测」口径（BASE-A3，2026-12-22；用户已批准，5 个状态页文首限定）

**定义**：状态页里的「通过 / 全绿 / 覆盖 100% / 已完成」除特别注明外，均指**所列语料 + 所列套件 + 所列提交**内的实测；
不得外推为全语言（任意合法 C/C++/Rust 输入）或未列出的优化/平台组合正确。测试全绿是必要证据，不是语言完备性证明。

**证据回填表（可复现口径；数字只在所列语料/提交上成立）**

| 声明 | 语料 / 范围 | 证据命令 / 产物 | 最近实测 |
|---|---|---|---|
| 全量门禁 | 仓库登记 281 套 | `python3 tests/run_all_tests.py --jobs 4`；日志 `tmp/push-full-20261222-w51b.log` | 281/281 PASS，933.9s（`push_w51b @363556e`）；`selfhost_heap` 17/0 峰值 19,110,384 = 38.02%；W4.1 16/0；L3 固定点 PASS |
| 差分恒等 | `tools/diffid.py` 目标/链接/ASan | `tmp/check_diffid` 产物（见段 49） | 输入 53 / 接受 52（拒 1），目标 52/52、链接 4/4、ASan/UBSan 0（`e09a60e`） |
| C 前端 IR 覆盖（一般 C） | `tests/corpus` / `tests/matrix` / `cc/*.c` / `cpp/c/*.c`，128 文件 | `tools/hir_fallback_survey.py --sites`（`tmp/w24/b0_survey.json`）；`tests/hir_general_c.py` | 门禁 W1.6 输出 2,220/2,326；B0 只读盘点 2,318 函数 / IR 2,211 = 95.4% / 回退 107（两处扫掠口径不同，均按各自输出） |
| C++ 直出 IR | 77 条正例 C++ 语料 | `tests/cpp_ir_dual.py` | 2095/0（2026-12-22 W3.3）；按整文件 60/77 = 77.9%（去异常 60/60 = 100%；见 [m3-m4-completion-audit](m3-m4-completion-audit.md) §二、[w3.3-non-eh-corpus-closure](w3.3-non-eh-corpus-closure.md)） |
| C 前端 IR 消费降级 C | 77 份降级 C / 513 函数 | `tools/x1_preflight.py` | 513/513，两轨不等 0 |
| 自举固定点 | `cc/cc.c` stage1→stage2 | L3 / 隔离门禁 | stage2 与 stage1 逐字节一致；hermetic 默认关 |
| C11/C23 目标集 | `tests/c11_c23_cc.py`（trirv_cc 列） | 同上 | 门禁内通过；历史记录 40 PASS / 0 FAIL / 0 XFAIL（2026-12-20；以现跑为准） |

**措辞修正落点**：`docs/arch/m3-m4-completion-audit.md`、`docs/TRIRV-COMPLETE-FUNCTIONALITY.md`、`docs/M4-THREAD.md`、
`docs/M3-M4-PARALLEL.md`、`docs/M4-pending.md`、`docs/M5-pending.md` 文首统一加「语料内已测」口径声明；
历史快照（`cac846e` 等）与段记录不改原文，只在文首限定。全量门禁通过 ≠ 全语言正确；未列语料/未列形态仍按
§4 开放项与本清单登记处理。

## 5. 维护规则（后续每次改 `cc/cc.c` / 前端锁）

1. 新发现的「接受但错」实例先登记 `DEF-*`（症状 + 最小复现 + 红锁改前 FAIL 证据 + 归类 a/b/c），再修；
   不得只改测试期望让它变绿。
2. 新增 `UNSUPPORTED` 拒绝点须带诊断与不产生产物的负例；若它落在 HIR 准入/降低族，先过 `hir_type_annot_lock`。
3. 每次动准入判据/类型标注/发射器，复跑对应定向锁 + `diffid`（目标层/最终链接/ASan 0）+ 全量里程碑门禁；
   全量日志落 `tmp/` 并回填账本。
4. 本节清单以「已关闭有证据 / 开放明确登记 / 口径不混」为准；若发现同一缺陷的新形态，按缺陷族补矩阵而非
   只补单例（参见 `docs/arch/byte-identity-contract.md` 的 (a)/(b)/(c) 分类与 `x1-t2b-recon.md` 的探针记录）。
