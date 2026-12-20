# X1-T2-b 只读盘点（2026-12-20，用户裁决 §五：多基 / thunk / 虚根开工前必盘点）

## 一、语料形态清单（cpp/tests，`TRV_CPP_IR=1` 逐文件实测）

| 文件 | 现状 | 归属 |
|---|---|---|
| test43_multiinherit（41 行） | 拒「多基继承（本批只收单基位 0）」 | **T2-b-1**：非虚多基布局 + 位 i 成员 + 上转 |
| test44_mivirtual（42 行） | 拒「多基继承」 | **T2-b-2**：per-base 虚表 + thunk + ctor 多槽赋值 |
| test53_mi_virtual | 拒「多基继承」 | T2-b-2 |
| test44b_same_slot | sema E0（多基类同名虚槽） | 契约保持拒 |
| test43b_ambiguous_member | sema E0（成员二义） | 契约保持拒 |
| 虚根（非多态基类下派生类新增虚函数） | 直出源头拒；模式 0 运行期读垃圾 | 模式 0 先定布局，X1 再镜像（T2-b-3） |
| test45_integration | 拒「带异常处理的 TU」 | 不在 T2（RFC-M4-01） |

拒点：`cpp/c/cpp_ir_emit.c` `ir_class` / `ir_struct_fields` / `ir_member_offset` 的 `nbases > 1` 三处。

## 二、mode 0 降级 C 的机制（`tmp/x1gateneg/t2b/*.c` 实测——X1 的镜像目标）

- **布局**：`struct D { struct VA __base; struct VB __base1; … }`——基 i 作成员 `__base`（位 0）/ `__base<i>`，嵌套子对象即偏移表；
  位 0 零调整，位 i>0 偏移 = 前序基完整尺寸累计（`cpp_lower_tu.c` `decl_class`）。
- **虚表**（`cpp_lower_vtbl.c` `l_emit_vtbls`）：`struct D_v { __ti; <vslots 并集：位 0 子树全序 → 位 1 新槽 → 本类新虚> }` + `D_vt`；
  位 i>0 附加表 `struct <根_i>_v D_vt<i>;`（类型 = 该基链根的表结构，只含根槽）；`D_ti`。
- **thunk**（`l_emit_thunks`）：`int D_th1_fb(struct VB *this_, …) { return _ZN1D2fbEv(this_->__owner, …); }`——
  位 i>0 子对象的槽若由非根类实现，表项指向 thunk，经 `__owner` 回指调主实现；发射位置 = 方法定义之后、ctor 体之前。
- **ctor 赋槽**（`l_ctor_vset`）：每位虚基 i：`((struct R *)this_)->__vtbl = &D_vt<i>; …->__owner = this_; D_vt<i>.__ti = D_ti;`
  + 逐槽（位 0：全部槽直填主表；位 i>0：实现者是根 → 直填，否则 → thunk）；本类新槽 → `D_vt.<slot>`。
- **上转**：位 0 = `(struct R *)this_`；位 i>0 取址形 = `&(obj.__base<i>)`。**虚调用形态不变**：`(*(struct VB_v **)pb)->fb(pb)`。
- dynamic_cast / typeid：位>0 基 = 子集边界（E0 文档化）。

## 三、消费者就绪度（关键实测）

降级后的 test43 / test44 / test53 在 C 前端 HIR 路径（`TRV_HIR_EXPR=1`）上 **HIRFN 全 1、与旧路径逐字节相同**
（exit 21 / 33 / 33；`tmp/x1gateneg/t2b_arb.py`）→ **T2-b 不需要动 `cc/cc.c`**（0 新 HirOp、0 发射器改动），
全部工作在生产端 + 门禁镜像；自举堆不在测量面（仍跑 gate_fast 复核，现 46.1%）。

## 四、模式 0 的多基缺陷（T2-b 开工前探针；语料只覆盖了能用的那几个形状）

`tmp/x1gateneg/cands_t2b3.py` / `cands_t2b4.py` / `cands_t2b5.py`，手算期望 vs 模式 0 实测：

| 缺陷 | 形态 | 模式 0 现象 |
|---|---|---|
| `DEF-MB-UPCAST-PTR-01` | 经**指针值**上转到位 i>0 基：`B* pb = pd;` / 实参 `use(pd)` / `return pd;` / `static_cast<B*>(pd)` | 降级成 `struct B * pb = pd;`，不调偏移（exit 2 对 3；13 对 23；1 对 2） |
| `DEF-MB-INDIRECT-UPCAST-01` | 上转到**间接基**（`D : C`，`C : A, B`；`B* pb = &d;`） | `sema_base_index` 只查直接基 → 不调偏移（exit 14 对 24） |
| `DEF-MB-MEMBER-OFFSET-01` | 派生类方法里读 / 写位 i>0 基的数据成员 | 降级成 `((struct B *)this_)->b`，没有偏移（exit 8 对 9；写 `b = 7` 落到位 0） |
| `DEF-MB-THIS-CALL-01` | 派生类方法里经隐式 `this` 调位 i>0 基的方法 `gb()` | sema E0「自由函数无匹配参重载」——查找只沿位 0 链（诚实拒，但误拒） |
| `DEF-MB-PTR-PATH-01` | 基跳转落在**指针型接收者**上：`fa() + fb()` 里的 `this`、`pd->fb()`、`pd->gb()`、多基下的 dynamic_cast 结果 | 降级成 `&(this_.__base1)` / `&(pd.__base1)`（对指针用了点号），trirv_cc 编不出 |

归类：全部 **(a) 模式 0 自己错**（静默算错四处 + 编不出 / 误拒三处）；X1 目前对这些形态一律以「多基继承」拒，
没有静默错码。语料的 test43/44/53 恰好只用能用的形状：取址形直接基上转、经基指针调方法、ctor 初始化。

**单一根因**：模式 0 把「基子对象调整」建成**单个直接基下标**（`up_base` / `recv_base` / `owner` 强转），
而不是**基路径**；降级时又把这一跳发成「不带偏移的强转」或「不分接收者是否指针的点号路径」。

**修法（T2-b-0，先于任何 X1 镜像）**：
1. **止血**：上述形态在 sema 以 E0 诚实拒绝（把静默算错变成拒绝；`DEF-MB-THIS-CALL-01` 已是 E0，改理由文本）。
2. **根治**：sema 增 `sema_base_path(from, to, path[])`（DFS 带记忆，二义 → 既有 E0）；节点带路径；降级统一
   `l_base_hop(文本, 是否指针, path)` → `x.__base.__base1` / `x->__base.__base1`；落点六处：数据成员访问、
   非虚方法接收者、虚调用接收者、隐式转换（初始化 / 赋值 / 实参 / return）、显式强转、`&obj` 上转。
3. 红锁：语料新文件（手算 exit）钉每一处：指针值上转、间接基上转、成员读 / 写、隐式 this 调用、指针接收者跳转。

## 五、虚根与 dynamic_cast 右值源（模式 0 先修）

- **虚根 `DEF-VROOT-01`**：`class_size_r` 只给「无基类且有虚槽」的类加 18 头；`decl_class` 同理——
  非多态位 0 基 + 派生类新增虚函数 = 既没 `__vtbl` 也没 `__owner`。cfront 式候选口径：链上第一个多态类自成虚根
  `{ __vtbl; __owner; struct A __base; … }`（位 0 基偏移 18，上转 +18；其派生类按位 0 多态根处理）。
  **布局口径动 ABI，动手前请用户裁决。**
- **`DEF-DCAST-DOUBLE-EVAL-01`**：模式 0 把右值源表达式写两遍 → 降级器先把源提到临时，X1 镜像同一序后撤从严。

## 六、分批（每批 = 生产者 + 门禁 + `tests/cpp_ir_dual.py` 同笔；红锁先行）

| 批 | 内容 | 动 `cc.c`？ |
|---|---|---|
| T2-b-0 | 模式 0 多基：止血 E0 → 基路径根治 + 语料红锁 | 否 |
| T2-b-1 | X1 多基布局（`__base<i>` 平铺 / 位 i 成员偏移）+ 上转镜像（test43）+ 合成正例 | 否 |
| T2-b-2 | X1 per-base 虚表 + thunk 函数 + ctor 多槽赋值（test44 / 53）+ 合成正例；手搓点入机制③审计表 | 否 |
| T2-b-3 | 虚根：模式 0 布局（口径待裁决）→ X1 镜像 | 否 |
| T2-b-4 | dynamic_cast 右值源：模式 0 提临时 → X1 撤从严 | 否 |

验收：涉及文件两轨 TRV2 逐字节相同 + VM exit == 手算；`cpp_ir_dual` PIN 顺延实测；E0 文件保持两轨一致拒；
`prod_handwritten_scan` 对 thunk / ctor 赋槽的新手搓点先红后补审核记录。
