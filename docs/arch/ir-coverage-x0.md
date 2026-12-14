# IR 覆盖率实测（M4-07 / X0）

2026-12-14。工具：[`tools/ir_coverage.py`](../../tools/ir_coverage.py)。
方法：77 条 Golden 正例经 `tricpp` 降级成 C，再交给插桩的 C 前端（`nnew` 按 `NodeKind` 计数，
解析结束打印直方图），汇总后按 [`typed-hir.md`](typed-hir.md) §四的节点表映射。
产物与中间文件在 `tmp/ir_coverage/`，不碰仓库源码。

## 一、实测（77/77 条正例全部降级成功）

| AST 节点 | 次数 | IR 对应 |
|---|---|---|
| `N_VAR` | 3710 | H_SYM / H_FRAME |
| `N_EXPR` | 1454 | H_S_EVAL |
| `N_NUM` | 1431 | H_CONST |
| `N_BLOCK` | 1331 | H_S_SEQ |
| `N_ASSIGN` | 935 | H_S_STORE |
| `N_FUNC` | 871 | HirFunction |
| `N_BIN` | 764 | H_BIN / H_FBIN / H_ADD / H_SUB / H_ICMP |
| `N_CALL` | 745 | H_CALL |
| `N_DECL` | 706 | H_S_STORE / H_S_ALLOCA |
| `N_IF` | 691 | H_S_IF + H_S_BRANCH |
| `N_RETURN` | 463 | H_S_RETURN |
| `N_MEMBER` | 460 | H_ADD + H_LOAD |
| `N_ADDR` | 433 | H_ADD |
| `N_UN` | 267 | H_UN / H_FUN |
| `N_CAST` | 217 | H_CONV |
| `N_STR` | 117 | H_SYM |
| `N_INDEX` | 68 | H_ADD + H_LOAD |
| `N_DEREF` | 49 | H_LOAD |
| `N_WHILE` | 38 | H_S_LOOP |
| `N_POSTINC` | 19 | H_LOAD + H_BIN + H_S_STORE |
| `N_SIZEOF` | 17 | H_CONST |
| `N_CASE` | 16 | H_S_CASE |
| `N_FOR` | 12 | H_S_LOOP |
| `N_BREAK` | 12 | H_S_BREAK |
| `N_SWITCH` | 6 | H_S_SWITCH |
| `N_DEFAULT` | 6 | H_S_DEFAULT |
| `N_PREINC` | 4 | H_LOAD + H_BIN + H_S_STORE |
| `N_CONT` | 4 | H_S_CONTINUE |
| **合计** | **14846** | —— |

## 二、结论

1. **现有 C++ 子集不需要新的 IR 节点。** 全部 28 种 AST 节点都能落到 `HirOp` / `HirStmtOp`
   的现有种类：`N_ASSIGN` → `H_S_STORE`，`N_PREINC`/`N_POSTINC` → `H_LOAD + H_BIN + H_S_STORE`
   的组合，其余逐条在表内。这证实了 [`typed-hir.md`](typed-hir.md) §六的推断。
2. **语句种类的主负载是控制流与赋值**：`N_EXPR` 1454、`N_BLOCK` 1331、`N_IF` 691、
   `N_RETURN` 463——F3（语句树 + 控制流降级）的节点集是必需的，不是可选项。
3. **类型转换节点 `N_CAST` 217 次**，与 F1 的「转换显式化」一致；`H_CONV` 是真正被用到的节点。
4. **异常展开仍是唯一缺口**：现有子集经 `terminate` 路径不需要非局部退出节点；
   T3 语料的真正展开需要新终结节点，已按 RFC 机制起草（[`RFC-M4-01`](../rfc/RFC-M4-01-异常展开终结节点.md)，状态：草案）。

## 三、口径与限制

- 计数是**解析期**节点（含声明与函数节点）；代码生成期合成节点不计，对种类覆盖无影响。
- 次数是 77 条语料的合计，不是单程序规模；单程序规模见 [`ir-heap-probe.md`](ir-heap-probe.md)。
- 本页只回答「节点种类够不够」；`lower_expr` 的具体重写规则在 F2-b（M3-07）。
