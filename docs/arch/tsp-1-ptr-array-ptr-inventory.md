# TSP-1：`_Ptr` / `_Array_ptr` 口径盘点与 Safe Profile 分层对表（只读）

状态：只读盘点（W4.3-TSP-1 前置）；**不新增任何语法/类型/节点，不碰 cc.c**。

## 1. 全仓检索结论（`_Ptr` / `_Array_ptr`）

- 生产源码（`cc/`、`cpp/c/`、`isa/`、`vm/`、`tests/`）：**0 命中**（无 Checked C 扩展语法、无边界标注类型）。
- 唯一命中在 `tinycc/win32/include/{malloc.h,tchar.h}`：`_Ptr` 是 Windows 头文件里的普通形参名/宏名，
  与 Checked C 的 `_Ptr<T>` 类型无关，**不计入**。
- 文档中的既有对应只出现在 [`safety-depth-map.md`](safety-depth-map.md)：把它当作「静态分析（类型状态）」
  的思想参照，并明确记录仓内现有机制是 HIR `type_src` 四态标记（`TY_SRC_NONE/ADT/TEMP/NA`，层 1 的
  `REC_SPEC[]` 表驱动）——这标记“类型来源阶段”，不是指针边界静态检查。

## 2. Safe Profile 分层对表（现状 → TSP-1 边界）

| 层 | 现有仓内实物 | 与本任务关系 | 是否新增代码 |
|---|---|---|---|
| L1 词法锁 | C 方言/关键词与严格可移植风格门、`selfhost_std_lock`（C23 工程子集） | TSP 层不重造词法锁；TSP-1 只对表，不新增关键字 | 否 |
| L2 类型锁 | `cc/type.h` TypeKind 33 值；HIR 层 1 `type_src` 标记与校验器；转换矩阵门禁 | `_Ptr`/`_Array_ptr` 若将来要做，属于新类型/新 HIR 语义，须 RFC；本次只记缺口 | 否 |
| L3 运行时锁 | VM 越界/内存访问检查、宿主 ASan/UBSan 门禁、guest 三进制 VM 的边界语义文档 | 边界检查在 VM 层已有运行时行为；静态指针标注是另一层，阶段 2 再议 | 否 |
| TSP 层（M5–M6） | 阶段 1 盘点（本文件）→ 阶段 2 借镜检查（借鉴给 TriRV 自己的 Safe Profile，**不是 Rust 前端**） | TSP-1 产出 = 缺口表 + 未来 RFC 入口，不提前实现 | 否 |

## 3. 后续（不阻塞主线）

- 阶段 1 立项时才选 `_Ptr`/`_Array_ptr` 的替代语法（或仅做 HIR 级边界标注）；先走 RFC-M4-03/M5 流程，
  不改 `cc/hir.h` 的既有 41 个节点枚举名。
- 不与 RF 线混谈：Rust 预留只文档化扩展点；TSP 是对 TriRV 自身 C 方言的安全 Profile 分层。
