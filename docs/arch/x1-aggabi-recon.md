# X1 聚合体 ABI 只读盘点（2026-12-19；用户裁决「进 X1 完成范围」后的实现前勘察）

口径：只读（不改代码）；行号取 HEAD `0905c6a`。四组形态 = `fn:return-type:agg` / `fn:sret`
（按值返回）、`call-param:agg`（按值传参）、`call-ret:agg`（调用结果做聚合体）、
`var-local:agg` / `member:agg`（局部/成员聚合体读写）。现状残余回退 11 个函数里聚合体组 9 个。

## 一、旧路径约定（全部读全，实现以它为逐字节镜像目标）

| 环节 | 机制（行号） |
|---|---|
| 调用点缓冲编号 | `sret_slot_walk`（10118）：每个「返回聚合体的调用」在 `SRET_BASE + sret_off` 各占独立缓冲（防 `f(g(),h())` 互覆），`*cur += type_size(rtt)`；复合字面量同区 |
| 调用点装载 | 慢路径：聚合实参**强制 fast=0**（「struct 实参必须传地址」12105）；每个实参 `eval` 后**地址**写进 `arg_stage+i*9`（12198）；sret 缓冲地址装 a0（12151） |
| 被调序言 | a0 = 调用方给的缓冲地址 → 存进局部 `__sretptr`（15372）；参数窗口 abase=1（sret 占 a0）；a 寄存器参数与 t6 块参数两条路径都做「块里放的是**源地址**：`copy_words` 拷进本地副本」（15386-15400）——之后就是普通局部结构体 |
| 被调返回 | 把返回值写进 `*__sretptr`（`copy_words(dst,src,FUNC_RET_BYTES)` 12878） |
| 整块拷贝原语 | `copy_words(dst,src,bytes)`（9980）：固定 SCRATCH 走 9-tryte 字 |
| 无签名护栏 | 聚合体语境调无签名函数指针 = 硬报错（10011 族，ADR-48） |

## 二、HIR 侧现状（缺口精确到行）

| 侧 | 状态 |
|---|---|
| **被调侧 `gen_func_hir`** | **大半已就位（T0b-1 通用化的存量）**：聚合形参双路径 `copy_words` 已在（16640s，`hirl_is_rec`）；帧公式有 `sret_bytes` 项（16633）。**缺口**：①`hirl_sret_walk` 不存在——`sret_bytes` 恒 0（只初始化从未累加，HIR 树里没有数 sret 调用点的遍历）；②sret 序言缺失（a0→`__sretptr` 保存、abase=1 平移）；③按缓冲返回的尾声缺失 |
| **调用侧 `hr_emit_expr` 的 H_CALL** | **零聚合体形态**：聚合实参不会地址化进 arg 块、sret_buf 不装 a0、无「聚合实参强制慢路径」 |
| **契约** | `HirCall.sret_buf` 字段**全管线零构造零消费**（cc/hir.h:123 定义后无人引用）；`hir_call` 构造器形参备好 |
| **已有积木** | `H_S_COPY`（ABI-1a，局部聚合体整块拷贝）；`H_FRAME`/`H_MEMBER`（局部聚合体取址/成员读写）；`copy_words` 原语 |

## 三、RFC-M4-03 结论

**无需新节点。** `sret_buf` + `H_S_COPY` + `H_FRAME`/`H_MEMBER` 覆盖四组形态；缺的全部是
**实现**（构造、消费、发射序）。节点表保持 37 种（离触发线 40+ 差 3）。RFC-M4-03 保持
「值位置 ++/-- 的 H_INCDEC」单一主题，聚合体批不走 RFC、按实现批次推进（生产者+消费者同批
带红锁，与 T0b 系纪律相同）。

## 四、实现批计划（三批，每批独立提交 + 红锁先行）

| 批 | 内容 | 验收 |
|---|---|---|
| **A 被调侧收口（M3）** | ①`hirl_sret_walk`（数 HIR 树里返回聚合体的 H_CALL，SRET_BASE 起各占缓冲，镜像 sret_slot_walk）；②gen_func_hir 的 sret 序言（a0→`__sretptr` 槽、abase=1）；③尾声按缓冲返回（copy_words 进 `*__sretptr`）；④C 前端准入选件放行 sret 函数（`hir_*` 族对返回聚合体/聚合形参的口径） | `hir_dual` 红锁：sret 函数双轨字节恒等（先红后绿） |
| **B 调用侧（M3）** | H_CALL 发射：聚合实参地址化进 arg 块（`hirl_is_rec` 判据）、sret_buf 装载 a0、聚合实参强制慢路径；`hir_call` 构造器接 sret_buf | 同上；`f(g(),h())` 双缓冲用例 |
| **C 生产者+门禁（M4）** | gate 放行四组标签（含 `var-local:agg` 的局部聚合体声明/读写、`member:agg` 的成员传址）；生产者构造 sret_buf、聚合实参按地址发射；`cpp_ir_dual` 迁移正例 | 语料 test17/18/59 全函数走 IR（`x1_preflight` ≥506/513） |

## 五、边界与备注

- **聚合体成员布局**（`class H { I a; }` 的结构体成员声明，C++ 侧）随批 C 的生产者部分一并做
  （tricpp 的布局/门禁面）；**C++ sema 解引用-算术缺口**（`*(p+2)` E0）独立小批。
- **无签名护栏**：HIR 路径的调用全带签名（ HirCall.fty 或 loader 校验），护栏形态由门禁
  「无 sret_buf 的聚合返回调用」拒绝承担。
- off[] 悬崖（913k）仍暂缓；实现批堆增量按 ≤100k 逐批实测入账。
