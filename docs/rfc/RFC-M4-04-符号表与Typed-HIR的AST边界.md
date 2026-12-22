# RFC-M4-04：符号表函数条目与 Typed-HIR 的 AST 边界（去装载器 `Node*`）

状态：**已受理（2026-12-22 用户批准；按草案推进 W2.4-①c；约束：30 函数/42 次 + 6 原型边界允许表逐条注释理由；「不改 ABI」是承诺，发现需要改须另立 RFC）** ｜ 提交：2026-12-22 ｜ 来源线：M3（内部符号表边界）｜
相关：W2.4-①c、[`w24-tail-audit.md`](../arch/w24-tail-audit.md)、[`RFC-M4-02`](RFC-M4-02-Typed-HIR输入边界.md)、
`tests/hir_backend_purity_lock.py`

## 一、现状与输入特征

W2.4-①b 已把 HIR 准入/降低族的 `expr_type_adt` 迁到 AST 预标注（HIR 族 0 次），HIR 发射器本体
（`hr_emit_const` .. `hr_lower` 前）0 AST `Node*`（`tests/hir_backend_purity_lock.py`）。剩余 `Node*` 分两类：

1. **C 前端 AST→HIR 边界**（有意保留）：定义体内 30 函数 / 42 处，另有 6 处前置原型，合计 48 处。
   这些函数是 `hir_leaf_ok` / `hir_expr_tree` / `hir_tree_lower` / `hr_lower` 等，输入本来就是 C AST
   `Node *`；它们不是 HIR 发射器，也不在 `--hir` 纯文本输入路径执行。
2. **HIR 装载/函数容器**：`--hir` 的消费者路径仍虚构一棵 AST 来挂进符号表：
   - `hirl_endfunc`（`cc/cc.c:17717`、`17757`）为每条 `FUNC` 执行 `nnew(N_FUNC)`、建空
     `N_BLOCK` 作 `fbody`、分配 `NodeFuncExt` 并挂 `SYM.FNS`/`SYM.DEFER_FNS`；
   - `HirlRec.fnode`（`cc/cc.c:16991`）保存这个假 `Node*`；
   - `gen_func_hir(Node *f)`（`cc/cc.c:18112`）靠 `fnode` 反查 `HIR_RECS`，实际只需要
     `f->s`、`f->fx->nparams/variadic/ret_adt` 与 `fbody` 壳；
   - `LinkState.REL_Q`（`cc/cc.c:18417`）是 AST 释放队列，属解析/legacy 路径，与 HIR 无关。

复现特征：`trirv_cc --hir in.hir out.trv` 对纯 HIR 文本（例如 `HIR 1; FUNC main … ENDFUNC; END`）也走
`nnew(N_FUNC)`/`nnew(N_BLOCK)`/`SYM.FNS` 的 AST 形状；`--hir` 文本本身没有任何 AST 节点。

## 二、现有契约为什么表达不了

- `HirFunction`（`cc/hir.h`）已有 `name / fty / is_static / nslots / slots / body`，足够消费者生成帧与函数体；
  `HirModule` 已有函数/对象表。缺的是 `cc/cc.c` 内部符号表 `SYM.FNS` 的类型：它是 `Node **`
  （`cc/cc.c:2312`，44 处 `SYM.FNS[` 访问），共享驱动（`main` 的 `have_lsm`/`have_main`、未定义引用检查、
  `FNRETS` 表、defer 循环、TRVO 导入/导出）都按 `Node->fx` 字段取函数元数据。
- 因此 `hirl_endfunc` 只能造一个「名字 + `fx` 元数据 + 空 `fbody`」的假 AST 壳；`gen_func_hir`
  只能再按 `fnode` 找回真正的 `HirlRec`。这使 `--hir` 消费者依赖 AST 容器布局与 `NodeFuncExt`，
  与「Typed-HIR 是前端/后端契约」的方向相反；后续任何 `Node`/`NodeFuncExt` 调整都会连带触碰纯 HIR 路径。
- 本 RFC 只提议改 `cc/cc.c` 内部函数表边界；**不动** `cc/hir.h`、`cc/hir.c`、`HIR 1` 文本格式、HIR 节点表、
  ABI 规范与 C++ 生产者（`cpp/c`）。若复核认为符号表变更还必须走 `cc/hir.h` 契约，则按 `RFC-M4-02`
  条件 1 的「消费者落点」另行记录。

## 三、建议的变更

1. **内部中性函数条目 `SymFn`**：在 `cc/cc.c` 内引入
   `struct SymFn { int kind; const char *name; Node *ast; HirlRec *hr; }`（具体字段在实现批按自举子集定稿），
   `kind` 区分 C AST 定义 / 导入 `.trvo`（`ast` 非空）与 HIR 模块记录（`hr` 非空）。`SYM.FNS` 从
   `Node **` 迁为 `SymFn **`；`SYM.DEFER_FNS` 仍存下标，`lower_function_now(int fnsidx)` 按 `kind` 分派
   `lower_ast_fn(Node *, int)` / `lower_hir_fn(HirlRec *, int)`（或等价拆名，保持单函数 ≤500 行）。
2. **提供访问助手**：`symfn_name / symfn_nparams / symfn_variadic / symfn_is_static / symfn_ret_adt /
   symfn_rettype / symfn_ast / symfn_hir`，把 44 处 `SYM.FNS[` 访问按共享驱动与 parser-only 路径分开迁移；
   `ast` 为空的 HIR 条目在 parser-only 路径永不被调用（`--hir` 不进入 C 解析器）。
3. **装载器去假 AST**：`hirl_endfunc` 不再 `nnew(N_FUNC)`/`nnew(N_BLOCK)`，只把 `HirFunction`/`HirlRec`
   以 `kind=HIR` 登记入 `SYM.FNS`/`DEFER_FNS`；`HirlRec.fnode` 删除；`gen_func_hir(HirlRec *rec, int fni)`
   直接读 `rec->name / rec->hfn / rec->ret_adt / rec->nparams / rec->variadic / rec->is_static`；
   `main` 的 HIR 路径跳过 `ast_depth_ok` 与 `ast_release`（或仅对 `kind=AST` 调用）。
   导入的 `.trvo` 仍按 `kind=AST_IMPORT` 保留既有 `Node` 壳，不改 TRVO 链接语义。
4. **AST 边界不收编**：上述 30 函数/42 处 + 6 原型的 `Node*` 是 C 前端准入/降低输入，保留并加
   **只减不增**白名单棘轮（按函数名与计数，新增 `Node*` 必红）；HIR 发射器与装载器/容器 0 AST `Node*`。
   要从根上消除 AST `Node*`，需等 W2.2 覆盖完成后的 legacy 退役或 typed-AST 边界，不在本 RFC。
5. `LinkState.REL_Q` 明确落入 parser/legacy 释放队列，HIR 模式不追加；不计入 HIR 容器面，若用户希望
   也迁移到中性释放表，另立工作项。

## 四、对 C 侧的影响

| 判据 | 结论 | 证据 |
|---|---|---|
| 1 C 侧产物不变 | **实测成立（`a943feb`）** | 仅 `cc/cc.c` 内部函数表迁移；HIR 文本格式与节点发射器不改；`hir_dual` 1144/0、`hir_general_c` 231/0、`cpp_ir_dual` 2057/0、`x1_preflight` 513/513；diffid 输入 53 / 接受 52 / 目标对象 52/52、不同 0 / 最终链接 4/4、ASan/UBSan 0；L3 固定点 PASS；全量 280/280（903.0s） |
| 2 堆不越线 | **实测在红线内（`a943feb`）** | 全量门禁 `selfhost_heap` 17/0 峰值 **19,745,505 = 39.28%**（隔离 worktree `push_w24d`；较 ①b 19,458,837 +286,668，仍 <60% 红线）；`N_FUNC`/`N_BLOCK` 假 AST 壳删除，SymFn 表/访问器带来的增量入账 |
| 3 合自举子集 | 设计满足 | 纯 ISO C、无变长数组、无二元位运算、不引自举链接单元外符号、函数 ≤500 行 |
| 4 有生产者也有消费者 | 不适用（无新节点）；现有双轨已测 | HIR 文本生产者 `cpp/c`、HIR 节点/契约与消费者发射器不改；仅 `cc/cc.c` 内部函数表迁移，现有生产者—消费者双轨锁见判据 1 |
| 5 不新增第二套语义 | 设计满足 | 不改类型转换、布局、帧槽与发射器；只改函数表容器与分派 |
| 6 带回归护栏 | **已落地** | `tests/hir_ast_boundary_lock.py` 3/0（`--red` 6/0）；30 函数/42 次 + 6 原型允许表逐条 `RFC-M4-04 boundary:` 理由注释、`hirl_endfunc`/`gen_func_hir`/`HirlRec` 0 AST `Node*`、允许表只减不增；双轨/负例/变异锁沿用 |

## 五、替代路径

- **保留假 AST 壳（现状）**：改动最小，但纯 HIR 消费者永远依赖 `NodeFuncExt` 与假 `N_BLOCK`；不满足
  W2.4-①c 的方向，且每次改 `Node`/`NodeFuncExt` 都会连带 `--hir` 路径。
- **只在 `SYM.FNS` 旁加 `HIR_FNS` 平行数组**：避开替换 `SYM.FNS` 类型，但共享的 `main` 扫描/导出/
  未定义检查要同时读两套表，实际会出现两套符号真相，违背不新增第二套语义；不推荐。
- **等 W4/M5 前端合流或 typed AST 再处理**：把 ①c 无限后推；不影响当前 HIR 文本功能，但每次
  `Node` 生命周期/容器调整都要为 `--hir` 兜底。可接受为暂缓项，但需明确用户裁决。
- **本 RFC 方案（推荐）**：中性 `SymFn` + 访问器 + 装载器去假 AST；分阶段落地（先启动访问器迁移和锁，
  再切 `hirl_endfunc`/`gen_func_hir`），每阶段单独提交、字节恒等与堆实测入账。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 2026-12-22 | 草案（待复核） | W2.4-①c 前置：不改 HIR ABI / `cc/hir.h` / HIR 1 文本格式，仅内部符号表边界迁移 | —— |
| 2026-12-22 | **受理（用户批准）**：按草案推进 ①c；约束 = 30 函数/42 次 + 6 原型边界允许表逐条注释理由；「不改 ABI」是承诺（需要改须另立 RFC） | 不改外部接口、装载器去假 AST、允许表棘轮 | `a943feb` |
| 2026-12-22 | **实现落地**：`SymFn` 表+访问器（HIR 条目用 `hr_ix` 索引，修 HIR_RECS 扩容搬移指针的 ASan UAF）；`hirl_endfunc` 去 `N_FUNC/N_BLOCK`、`gen_func_hir(HirlRec*)`、删除 `HirlRec.fnode`、`lower_function_now(int)`；30+6 函数逐条 `RFC-M4-04 boundary:` 注释；`tests/hir_ast_boundary_lock.py` 3/0（`--red` 6/0） | 字典式函数表无假 AST；不改 `cc/hir.h`/HIR 1/ABI；准入/降低 AST 边界只减不增 | `a943feb` |
| 2026-12-22 | **终验通过**：隔离 worktree `push_w24d @a943feb` 全量 **280/280 PASS（903.0s）**、`selfhost_heap` 19,745,505 = 39.28%、L3 固定点 PASS；diffid 52/52+4/4、ASan/UBSan 0；`hir_ast_boundary_lock`/`hir_backend_purity_lock`/`hir_type_annot_lock` 全绿 | 不改 ABI 承诺兑现；堆在红线内 | `a943feb` |
