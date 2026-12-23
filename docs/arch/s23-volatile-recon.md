# S23-0 只读盘点：VOLATILE 5（volatile 局部/结构体/形参/指针读）+ 接入设计（2026-12-23）

状态：**S23-0 只读盘点完成**（不改主树 `cc/cc.c`）；基线 HEAD `ec9e69f`（S22 已推送；`cc/cc.c`
22,327 行 / sha16 `f812e2b4491ac620`；全表 2,406 函数 / IR 2,376 = 98.8% / 回退 30）。

## 一、目标盘点（5 个，全部在 `tests/matrix/type_qualifier.c`）

| # | 函数 | 源码形态 | 阻塞点（survey SITE） |
|---:|---|---|---|
| 1 | `sh_volatile_local` | `volatile int v=3; v=v+4; return v;` | `hir_decl_stmt_ok#5`（volatile 标量声明带初值）+ `hir_assign_stmt_ok#37`（volatile 左值赋值） |
| 2 | `sh_volatile_struct` | `volatile struct S s; s.a=1; s.b[0]=2; return ...;` | `hir_decl_stmt_ok#3`（volatile 聚合体无初值声明） |
| 3 | `addv` | `static int addv(volatile int a){ a=a+2; return a; }` | `hir_assign_stmt_ok#37`（volatile 形参赋值） |
| 4 | `sh_const_volatile_ptr` | `volatile int x=1; const volatile int *p=&x; x=*p+6; return x;` | `hir_decl_stmt_ok#5` + `hir_assign_stmt_ok#37` |
| 5 | `sh_volatile_agg_read` | `volatile struct S s; ... first(&s)+s.b[0]` | `hir_decl_stmt_ok#3` |

- 同文件其余形态（`sh_volatile_ptr_write`、`sh_volatile_member`、`sh_const_volatile_ptr` 外的指针/成员
  形态）已在既有双轨内；本轮只收上表 5 个回退函数。
- S23 后预期回退 **30 → 25**、IR **2,376 → 2,381 / 2,406 = 98.96%**；小扫掠面 27→22 左右，S23-3 实测后
  调阈值（S23 目标为 `tests/matrix/type_qualifier.c` 单独 5 函数，红锁改前必红）。
