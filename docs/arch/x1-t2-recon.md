# X1-T2 只读盘点（2026-12-19，用户裁决 §五：虚表/RTTI 开工前必盘点）

## 一、语料形态清单（cpp/tests 全扫，TRV_CPP_IR=1 逐文件实测）

| 文件 | 现状（实测 rc） | 归属 |
|---|---|---|
| test24_virtual（29 行） | 拒「虚表」 | **T2-a**：单继承虚分派 |
| test27_purevirtual（37 行） | 拒「虚表」 | T2-a |
| test32_typeid（43 行） | 拒「虚表」 | T2-a |
| test33_dyncast（53 行） | 拒「虚表」 | T2-a |
| test43_multiinherit（41 行） | 拒「多基继承（本批只收单基位 0）」 | **T2-b**：多基布局+分派 |
| test44_mivirtual（42 行） | 拒「虚表」 | T2-b：per-base 虚表+thunk |
| test53_mi_virtual | 拒「虚表」 | T2-b：位 0/位 1 两表 |
| test27b_abstract_new | **sema E0（抽象类不可实例化）** | 契约保持拒（两轨一致） |
| test32b_operand | sema E0（typeid 操作数） | 契约保持拒 |
| test33b_unrelated | sema E0（dynamic_cast 无关类型） | 契约保持拒 |
| test43b_ambiguous_member | sema E0（成员二义） | 契约保持拒 |
| test45_integration（81 行） | 拒「带异常处理的 TU」 | **不在 T2**（EH 归 RFC-M4-01） |

拒点：`cpp/c/cpp_ir_emit.c:111`（虚表）、`:153/:209`（多基继承）。

## 二、mode 0 降级 C 的机制（`tmp/lower_diff/*_c.c` 实测——IR 的镜像目标）

- **vtable 布局**：`struct X_v { const char *__ti; <槽 fn 指针> }`；实例首成员
  `__vtbl` + `__owner`（完整对象回指）。`__vtbl` 最前 = 单继承零 this 调整。
- **赋槽 = ctor 运行时幂等**（`Shape_ctor` 里 `X_vt.area = _ZN...`）——**全局 fn
  地址静态初始化被 trirv_cc 拒**（test24 头注释探针实证），mode 0 自己也不用
  GLOB fn-reloc——**IR 路径同样不需要 GLOB 扩容**（`hirl_glob_line` cc.c:16122
  只收 hex，保持不变；运行时赋槽 = H_S_STORE(成员地址, H_SYM fn) 既有节点可表达）。
- **虚分派**：`(*(struct X_v **)this_)->area(this_)`——LOAD vptr → LOAD 槽 →
  **H_CALL sub=1 间接调用**（`hir.h:298` 契约在册；发射器 cc.c:14623 `indirect=
  (n->sub==1)`；装载器 hirl H_CALL 支 `hx->sub = sub` 原样透传 cc.c:16434）；
  **hir_dual SMALL-4 已双列验证间接调用**（indirect_member_call/indirect_ptr_call）。
- **dynamic_cast**：TU 级 `__dc_<seq>` helper 函数（`__dc_1(obj, dyn)`：obj==0 → 0；
  `dyn == (void *)&X_ti` → obj；无关类型链 → 0）——普通函数，节点面 = ICMP 指针
  相等 + LOAD(SYM ti)；调用点 = `((struct T *)__dc_1(a, ((struct A *)a)->__vtbl->__ti))`。
- **typeid**：静态类名 → `X_ti` 字符串地址；动态 → `vtbl->__ti`（cpp_lower_expr.c:87-108）。
- **多基/虚基（T2-b）**：`struct C { struct A __base; struct B __base1; int c; }`
  位 0 零调整、位 1 成员偏移；虚根 = `{ __vtbl; __owner; }`，**thunk**（位 i>0 子对象
  `D_th1_fb(struct VB*)` → `this_->__owner` 回指主实现）+ vslots 并集（两基同名虚槽 E0）。

## 三、HIR 节点需求（结构门结论）

**0 新 HirOp——不需要 RFC-M4-04**。41 种既有节点全够：
H_CALL sub=1（间接）、H_SYM（fn/ti 地址）、H_ICMP（指针相等，T4 已收同型指针）、
H_S_STORE（运行时赋槽）、LOAD/H_MEMBER（vptr/槽）、H_S_RETURN。

生产者侧真实缺口 = **机制落地**，不是节点：
1. `ir_emit_struct` 虚表拒撤 + vtable/`__ti` 字符串/`__owner` 布局生成；
2. ctor 内赋槽序（ctor 链先基后派生，幂等重赋——mode 0 同序镜像）；
3. 虚调用点（recv 为对象基址 → LOAD vptr → LOAD 槽 → H_CALL sub=1）；
4. `__dc_<seq>` helper 函数发射（cpp_lower_expr 的注册链 l_dc_add 镜像）；
5. T2-b：多基布局（基类完整尺寸累计已有）+ per-base 虚表 + thunk 函数 + vslots 并集；
6. 准入门禁 `cpp_ir_gate.c` 相应条款（虚调用/dyncast/typeid 形态面）。
消费者侧缺口 = 装载器/校验对 H_CALL sub=1 的 X1 面准入确认（hir_verify 对
间接调用签名面 NULL 的放行——`hir.h:132`「签名未知的间接调用 fty=NULL」在册）。

## 四、堆预估与分批

7 文件 lowered C 共 ~315 行、fns ~54；生产者+消费者净增估 **+300–450 行**
（vtable 生成 ~150、__dc ~60、thunk/虚基 ~120、门禁/装载 ~50——
[[trirv-batched-landing-rule]] 每批实测闸）。按 2,000–2,400 tryte/行：

| 批 | 内容 | 净增估 | 堆预估（基线 46.1%） |
|---|---|---|---|
| T2-a | test24/27/32/33（单继承虚表 + typeid + dyncast） | +200–280 行 | **+0.4–0.7M → 47.0–47.5%** |
| T2-b | test43/44/53（多基 + thunk + 虚根） | +100–170 行 | +0.2–0.4M → **47.3–48.0% ⚠️** |

**T2-b 落地前必须跑 heap probe 实测**；若逼近 48% 触发线 → 按用户预案评估
三案（off[] 913k / TypeCtx intern / IR 节点池化）再动。T2-a 独立可交付。

## 五、生产者+消费者同批纪律（用户裁决）

每批 = 生产者（cpp_ir_emit/expr/stmt + gate）+ 消费者（hirl/hir.c 需要处）
+ tests/cpp_ir_dual.py 钉入 + 红锁先行，与 T1/T1p 同法；**不混 T2 与门禁脚本
缺陷修复**（独立小批，tools/ 面走 fast 车道）。

## 六、验收口径（预告）

- T2-a/T2-b 各批：涉及文件两轨 TRV2 逐字节相同 + VM exit == golden；
  cpp_ir_dual PIN 顺延实测；红锁 = 虚分派/thunk/__dc 各一例未接判据拒红。
- E0 四文件保持拒（sema 契约，两轨一致）。
- test45 归 RFC-M4-01（EH），T2 不申报。
