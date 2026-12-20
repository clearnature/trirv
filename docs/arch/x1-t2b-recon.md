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

## 四、模式 0 的多基缺陷（T2-b 开工前探针 → T2-b-0 根修，2026-12-20）

探针 = 内联源码、手算 exit；外部 oracle = 同一份源码交宿主 clang++ 编译运行（手算错过两处——
`88→87`、`174→182`——以宿主为准更正）。T2-b-0 前后对照（修前 = `tmp/x1gateneg/mb/base/`）：

| 缺陷 | 形态 | 修前模式 0 | 处置 |
|---|---|---|---|
| `DEF-MB-UPCAST-PTR-01` | 经**指针值**上转到位 i>0 基：`B* pb = pd;` / `pb = pd;` / 实参 / `return pd;` / `static_cast<B*>(pd)` / `dynamic_cast` 上行 / `new D()` 结果 / 调用结果 | 降级成 `struct B * pb = pd;`，不调偏移（exit 2 对 3；13 对 23；1 对 2；10 对 20） | 根修 |
| `DEF-MB-INDIRECT-UPCAST-01` | 上转到**间接基**（`D : C`，`C : A, B`） | `sema_base_index` 只查直接基 → 不调偏移（exit 14 对 24） | 根修 |
| `DEF-MB-MEMBER-OFFSET-01` | 派生类方法里读 / 写 / 复合赋值位 i>0 基的数据成员 | 降级成 `((struct B *)this_)->b`，没有偏移（exit 8 对 9；写落到位 0） | 根修 |
| `DEF-MB-THIS-CALL-01` | 派生类方法里经隐式 `this` 调位 i>0 基的方法 | sema E0「自由函数无匹配参重载」——查找只沿位 0 链（诚实拒，但误拒） | 根修 |
| `DEF-MB-PTR-PATH-01` | 基跳转落在**指针型接收者**上：`fa() + fb()` 里的 `this`、`pd->fb()`、`p->fb()`（指针成员）、`get(obj).fb()`（引用返回） | 降级成 `&(this_.__base1)` / `&(pd.__base1)`（对指针用了点号），trirv_cc 编不出 | 根修 |
| `DEF-MB-DCAST-OWNER-01` | 位 i>0 基指针 dynamic_cast **下行**（含非叶子目标、目标有派生类） | `__dc_N` 原样返回源指针——子对象地址被当成完整对象（exit 0 对 7） | 根修 |
| `DEF-MB-DERIVED-VTBL-01` | 派生自多基类的类 `E : D`（`D : VA, VB`）：经 `VB*` 的 typeid / dynamic_cast / 派生类覆写 | ctor 只给直接基挂表，位 1 子对象的虚表停在中间类（`D_vt1`，ti = D）→ `dynamic_cast<E*>` 得 0、`typeid(*pb) == typeid(E)` 为假 | 根修 |
| `DEF-MB-ABSTRACT-01` | 位 i>0 基的**非纯虚**函数未被派生类覆写（`D : VA, VB`，不写 `fb`） | `sema_is_abstract` / 槽声明·实现查找只沿位 0 链：误判抽象类 E0；放过去后表结构发射「虚槽无声明」硬崩 | 根修 |
| `DEF-MB-SLICE-01` | 类值切片到位 i>0 基（`int use(B b)` 传 `D` 对象） | 静默把派生对象首地址当基子对象（exit 1 对 2） | **E0 止血**（未实现；位 0 链的切片仍走 C 结构复制） |

**单一根因**：模式 0 把「基子对象调整」建成**单个直接基下标**（`up_base` / `recv_base` / `owner` 强转），
而不是**基路径**；降级时又把这一跳发成「不带偏移的强转」或「不分接收者是否指针的点号路径」。
沿位 0 链查找的还有 `name_in_visible` / `sema_is_abstract` / `l_slot_decl` / `l_slot_impl`——同一建模缺陷的四个出口。

**T2-b-0 的实现**（全部在 `cpp/c`，不动 `cc.c`；既有语料 130 文件降级 C 逐字节不变）：
- **sema**：`sema_base_path(from, to, path[])`（声明序 DFS；-1 非祖先 / -2 二义 / -3 过深，均 E0）；
  `sema_note_upcast` 从「只认 `&obj` 的直接基位」泛化为任意类指针源，注记 `Node.up_path / up_n`
  （`up_base` = 首跳，dump 与旧读者不变；物化替换节点继承注记）。注记点 = 初始化 / 赋值 / 实参 / return /
  static_cast / dynamic_cast 上行 / 两侧类指针的比较 / ctor 与 new 实参 / 初始化清单。
  **全零路径不注记**（零调整，文本不变）。`name_in_visible`、`sema_is_abstract`、槽声明 / 实现查找改全基 DFS。
- **降级**：`l_expr` 顶层包裹 `l_upcast_expr`（`&obj` 对象形 `.`；类指针 / 类引用指针形 `->`）；
  隐式 this 的成员与接收者、非虚与虚调用的显式接收者统一走基路径（到声明类 / 虚根；指针接收者首跳 `->`）；
  `new` 结果上转先落 `__new_<var>`；`__dc_N` 命中 ti 时经 `__owner` 回完整对象再走基路径（全零时仍 `return obj`）；
  附加虚表从「直接基 i>0」泛化到「基子树里的嵌套虚根」（`X_vt<seq>`：直接基 seq = i，嵌套从 nbases 起编号）。
- **X1**：多基面仍未镜像。`ir_expr` 对注记节点拒收（深度防御）；`&` 形与门禁条款改判 `up_n`
  （`[0,1]` 形首跳为 0，旧判 `up_base` 会漏）；`ir_dyncast` 对需要 owner 形的 helper 拒收。
- **红锁**：`tests/cpp_mode0_golden.py`——47 例，每例三面同值（VM / 宿主 C++ / 宿主降级 C）+ X1 全部拒收
  + 止血例；对 HEAD 基线 67 FAIL、修后 143/0。不加进 `cpp/tests`：那是 Python 冻结 oracle 的差分语料，
  Python 带着同样的缺陷。

**边界（不是本批缺陷，如实记）**：`static_cast<B&>(obj)` parser 两轨同拒；三目两侧不同类指针 = 既有 E0；
`class A { char c; };`（char 数据成员）parser 两轨同拒（与多基无关）。

**另案（不混批）`DEF-IMPMEMBER-OBJ-01`——单继承**：隐式类类型成员作基表达式。`m.a` 降级成 `this_->a`
（`l_member_obj` / `l_recv_expr` 对非指针成员返回 `this_`）、`m.f()` 的接收者传外层 `this_`；成员不在偏移 0
即静默读错（exit 4 对 5，虚调用 exit 135），T 另有同名成员 `a` 时读错成员。X1 因类类型成员初始化未镜像而拒收
（不是镜像了错的）。全零路径的旧文本本批不动（字节恒等），该缺陷单独成批修。

## 五、虚根与 dynamic_cast 右值源（模式 0 先修）

- **虚根 `DEF-VROOT-01`**：`class_size_r` 只给「无基类且有虚槽」的类加 18 头；`decl_class` 同理——
  非多态位 0 基 + 派生类新增虚函数 = 既没 `__vtbl` 也没 `__owner`。cfront 式候选口径：链上第一个多态类自成虚根
  `{ __vtbl; __owner; struct A __base; … }`（位 0 基偏移 18，上转 +18；其派生类按位 0 多态根处理）。
  **布局口径动 ABI，动手前请用户裁决。**
- **`DEF-DCAST-DOUBLE-EVAL-01`**：模式 0 把右值源表达式写两遍 → 降级器先把源提到临时，X1 镜像同一序后撤从严。

## 六、分批（每批 = 生产者 + 门禁 + `tests/cpp_ir_dual.py` 同笔；红锁先行）

| 批 | 内容 | 动 `cc.c`？ | 状态 |
|---|---|---|---|
| T2-b-0 | 模式 0 多基：基路径根修（九面）+ 切片 E0 止血 + `cpp_mode0_golden` 红锁 | 否 | **已落**（§四） |
| T2-b-1 | X1 多基布局（`__base<i>` 平铺 / 位 i 成员偏移）+ 上转镜像（test43）+ 合成正例 | 否 | 待做。须镜像：`up_path` 注记的指针形（`&(p->__base…)`）与 `&obj` 对象形、隐式 this 成员路径 `this_->__base…->m`、非虚接收者路径 |
| T2-b-2 | X1 per-base / **嵌套**虚表 + thunk + ctor 多槽赋值（test44 / 53）+ 合成正例；手搓点入机制③审计表 | 否 | 待做。须镜像：`X_vt<seq>`（直接基 seq=i、嵌套 ≥ nbases）、`X_th<seq>_<slot>`、`__dc_N` 的 owner 形（`ir_dc_flush` 现只发 `return obj`，已拒收需要 owner 形的站点） |
| T2-b-3 | 虚根：模式 0 布局（口径待裁决）→ X1 镜像 | 否 | 待裁决 |
| T2-b-4 | dynamic_cast 右值源：模式 0 提临时 → X1 撤从严 | 否 | 待做 |

验收：涉及文件两轨 TRV2 逐字节相同 + VM exit == 手算；`cpp_ir_dual` PIN 顺延实测；E0 文件保持两轨一致拒；
`prod_handwritten_scan` 对 thunk / ctor 赋槽的新手搓点先红后补审核记录。T2-b-1 放行非虚多基类时，
`cpp_mode0_golden` 的「X1 全部拒收」钉会红——这是设计：被放行的例须迁入 `cpp_ir_dual` 的 SYNTH。
