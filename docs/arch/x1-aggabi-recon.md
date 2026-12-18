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

## 四点五、批 A+B 实施设计（2026-12-19，红锁已入库：hir_dual sret_ret_direct/copy 两例 944/2 真红）

> **历史记录（已被 §五 改形部分修订）**：本节与 §四点六 是批 A/B 开工时的设计；实施后
> §五 记录了四处根因/缺陷修正（__sretptr 位置律、sret_buf 直写→两步 COPY、慢路径 a0 序、
> ir_recv 接收者值）。冲突处以 §五 为准。

关键事实：`hr_lower` 的 `hir_call(hc,ft,…)` 已带 `c->fty`（14935）；`gen_func_hir` 的
`CG.SRET_BASE` 赋值已在（16632，与 gen_func:15340 同形）；`CG.FUNC_RET_BYTES` 在 gen_func_hir
恒 0（16541）。六处接线点：

1. **`hirl_sret_walk`（新，镜像 sret_slot_walk:10118）**：gen_func_hir 帧布局前走 HIR 树；
   每个 `struct_of(type_ret(c->fty))` 的 H_CALL：在 CG.LOC 追加合成 spilled 槽（adt=返回类型），
   `c->sret_buf =` H_LOCAL 节点（u.slot=该下标），`sret_bytes += type_size`。合成槽的 off
   在 `CG.SRET_BASE` 赋值后统一置 `SRET_BASE+k*size`（**在 spillbase 调整循环之后**——
   它们不占 spill 区）。
2. **gen_func_hir 的 FUNC_SRET**：从 `f->fx->ret_adt`（AST 在手，镜像 gen_func:15221）；
   `__sretptr` 槽 + a0 保存（15372 同形）；`abase=1`（参数窗口 a1..）；`FUNC_RET_BYTES`。
3. **尾声（H_S_RETURN 发射）**：`CG.FUNC_SRET && 值节点为聚合类型` → `copy_words(从
   __sretptr 装载的地址, 值的帧地址, FUNC_RET_BYTES)` + a0 = 缓冲指针；标量路径不变。
4. **H_CALL 发射（调用侧）**：`c->sret_buf != NULL` → 强制慢路径（fast=0）；先发
   sret_buf 的地址进 a0（H_LOCAL→`addr_add_off`）；聚合实参（`hirl_is_rec(参数类型)`）
   求值结果即源地址，`store_off(r,8,arg_stage+i*9,slot_int_t())` 只存地址（12198 同形）。
5. **聚合结果的消费**：调用返回后 a0 = 缓冲地址；`H_S_STORE` 的目标为聚合类型且值为
   H_CALL/H_LOCAL 聚合 → `copy_words(目标地址, 值寄存器, size)`（12790 同形——decl-init
   `struct P p = mk(5)` 走这里；H_S_COPY 的 var-var 已由 ABI-1a 覆盖）。
6. **C 前端准入选件**：`hir_call_fast_ok`/`hir_ret_expr_ok`/`hir_assign_stmt_ok`/
   `hir_decl_stmt_ok` 对聚合体返回/聚合形参/局部聚合体声明+成员读写的放行（var-local:agg、
   member:agg 随批 A 放行或批 C 分开——按实测最小放行面定）。

X1 生产者侧（批 C）不动：`sret_buf` 文本形态 = `NODE <id> LOCAL <slot>` 引用（契约 §
「调用方帧内缓冲的地址（H_FRAME）」——装载器按 H_LOCAL/H_FRAME 语义读），实现批 A+B 后
再定文本编码细节。

## 四点六、批 A+B 设计增补（2026-12-19，实施首日发现）

**第七处接线点**：`hr_emit_expr` 的 H_LOCAL 分支对**聚合体槽**（`v->adt && hirl_is_rec(v->adt)`
且 spilled）必须返回**地址**（`addr_add_off(d,8,v->off)`），不得装载首字——镜像 legacy 的
「值语境聚合体 = 首地址」约定（11184/11208：`struct_of(v->adt) → addr_of(n)`）。这是批 A 的
前置（`return p;` 聚合局部、聚合实参、H_S_COPY 的源址全都依赖它）；hir.h 契约同步一行
（H_LOCAL 对聚合槽给地址）。构造器事实核对：`hir_call` 已接 sret_buf（cc/hir.c:114）、
`hir_frame`/`hir_load` 就绪；合成 sret 槽用 **H_FRAME 节点**（地址语义，契约原文）+
`is_static=1`（跳过 spillbase 调整与寄存器分配），off 在 SRET_BASE 赋值后置。

**装载路径的分批边界**：gen_func_hir 的 FUNC_SRET 从 `f->fx->ret_adt`（AST 在手）推导；
`--hir` 装载路径（hf->fty=NULL）的 sret 支持归批 C（loader 侧 FUNC 行 rettytok 的 Type 化 +
合成节点补 fx），批 A 红锁（hir_dual）只走 C 前端进程内路径。

## 五、批 C 状态（2026-12-19，字节恒等改形收官）

**改形实录（两根因 + 一序缺陷 + 一接收者缺陷，全部红锁先行/后证）**：

1. **根因 1（VM exit=0）**：批 A 曾把 `__sretptr` 插在 `CG.LOC[0]`（槽循环之前）——违反
   gen_func:15375 铁律「必须排在形参之后：下面按 LOC[i] 索引形参」。prologue 参数循环把
   a1（首形参值）写进 `__sretptr` 槽，破坏缓冲指针，且 H_LOCAL/H_FRAME 的 `CG.LOC[u.slot]`
   解析整体错位一档。修：`__sretptr` 移到形参槽之后、局部槽之前（`loc_new` 后整体后移一位），
   局部槽 u.slot 同步 +1（`hirl_remap_slots`，只动 H_LOCAL/H_FRAME——H_S_EVAL 的 u.slot 是
   ±1 步长）。dbg.hir 复测 VM exit=5 ✓。
2. **根因 2（字节恒等）**：批 C 的「生产者 sret_buf 直写」（`ir_call_node_sret`，NODE 行
   b 字段）偏离字节恒等目标——C 文本路径对 `r = make(5)` 是两步（专用暂存缓冲 a0=s0+216、
   调后 copy_words，帧 243），直写是一步（46 指令，帧 234）。且实测：赋形 `r = call` 在
   C 前端本就不走 IR（HIRFN main 0——`H_S_COPY` 降级分支要求 RHS 是 N_VAR），字节目标 =
   legacy gen_stmt 序列。逐指令核对：**`H_S_COPY(H_FRAME(r), CALL)` 的发射序与 legacy 完全
   吻合**（目标地址先入临时→调用自带 CSAVE 暂存→copy_words→结果寄存器）。修：生产者
   COPYINIT→`COPY(FRAME(局部槽), CALL)`、撤 `ir_call_node_sret`；消费者撤 b 字段读、两个
   walk 无条件暂存（`is_static=1` 补上——批 A 设计有、实现漏，非 0 ns 函数的缓冲地址会被
   spillbase 调整污染）。cpp_ir_dual 的 byret 迁 SYNTH 正例（5,3,27，两轨 52 指令逐字节
   相同）。
3. **序缺陷（type_whitebox 红锁）**：H_CALL 慢路径的 `a0=sret 缓冲` 原在实参装载之前——
   legacy 12209 是实参装载之后才发 a0。修：移到 aN 装载循环之后。
4. **接收者缺陷（test57 红锁）**：按值形参放行（`ir_gate_args` 聚合局部实参 + M3
   `hir_call_fast_ok` 同批）解锁 test57，其 `h.p->get()` 的接收者被发成裸 MEMBER（地址）——
   C 文本对指针/引用成员接收者恒传成员值（LOAD 包裹，M3 15149 同形）。修：ir_recv 的
   ptr/ref 成员支包 `ir_value`。
5. **表达式位置补齐（test17/18）**：`ir_call` 聚合返回放行（弃值 EVAL + 物化拷贝消费）；
   hoist 通道 2（调用结果对象物化 `struct X tn; tn = call;`）→ `COPY(FRAME(tn), CALL)`，
   重载算子的物化节点是 NK_BIN（带 ->call 注记）——降到其算子调用。test17/18/57/59
   四文件两轨逐字节相同并钉进 MODULES（PIN 31 文件/146 函数/2517 节点）。

**门禁终值（2026-12-19）**：hir_dual **952/0**（+sret_call_assign / agg_byval_param 两红锁）；
cpp_ir_dual **631/0**；x1_preflight **510/513 = 99.4%**（+4；余 3 = test66/67/73 的
RFC-M4-03 值位置 ++/--，另批）。

**勘误（原清单「gate 逐类扫描修正（test28 误伤）」撤销）**：test28_access 实际含真继承
（`class Gadget : public Widget`），gate 的 `ir_class` 本就是逐类判（`ci->nbases`/
`nvslots`）——「文件级关键词匹配误伤单类文件」的前提错误，无需修。x1-t1-verify.md §四
同步更正。

## 六、边界与备注

- **聚合体成员布局**（`class H { I a; }` 的结构体成员声明，C++ 侧）随批 C 的生产者部分一并做
  （tricpp 的布局/门禁面）；**C++ sema 解引用-算术缺口**（`*(p+2)` E0）独立小批。
- **无签名护栏**：HIR 路径的调用全带签名（ HirCall.fty 或 loader 校验），护栏形态由门禁
  「无 sret_buf 的聚合返回调用」拒绝承担。
- off[] 悬崖（913k）仍暂缓；实现批堆增量按 ≤100k 逐批实测入账。
