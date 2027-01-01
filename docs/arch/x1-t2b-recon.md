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

## 六′、T2-b-1 开工前只读盘点（2026-12-20；X1 非虚多基 = 布局 + 上转 + 接收者 + 成员路径）

**镜像目标 = 降级 C 在 C 前端 HIR 路径上的节点形态**（`cc/cc.c` `hir_lvalue_addr` / `hr_lower` 实读）：

| 降级 C | C 前端 HIR | X1 现状 |
|---|---|---|
| `&(pd->__base1)` | `H_MEMBER(a=pd 值节点, ty=ptr(B), slot=偏移)`（取成员地址不另发 ADDR） | 拒「上转型指针值」（本批防御） |
| `&(obj.__base1)` / `&(obj.__base.__base1)` | `H_MEMBER(H_FRAME(obj), …)` / `H_MEMBER(H_MEMBER(H_FRAME(obj), ptr(C), 0), …)` | 拒「上转型取地址」 |
| `&(this_->__base1)`（接收者 / ctor 位 i 基实参） | `H_MEMBER(LOCAL(this_), ptr(B), 偏移)`——无 CONV | 位 0 发 `CONV NONE`（cast 实参慢路径同序）；位 i>0 拒「多基接收者」/「多基或非位 0 基类构造」 |
| `this_->__base1.b`（隐式 this 成员） | ~~`H_MEMBER(H_MEMBER(LOCAL(this_), …`~~ **盘点时按读码推断，实现期裁决器实测更正：C 前端 HIR 路径对它回退**（值位的「指针基 + 点号链」混合链不在 `hr_lower` 的 `N_MEMBER` 判据里）。改发单箭头形态 `(&this_->__base1)->b` 才在 HIR 路径上（§六″） | `ir_check_owner` 只沿位 0 链 → 拒「跨类成员访问」 |
| `(&pd->__base)->a`、`obj.__base1.b`、`(&pd->__base.__base1)->b`（显式对象） | 同上，基址换成 pd 值 / `H_FRAME(obj)`（单箭头 / 点号链均在 HIR 路径上） | 门禁拒「继承成员路径」（已撤，见 §六″） |
| 构造：`B_ctor(&this_->__base1, y)` | 首实参 = 成员地址节点 | 拒 |
| 析构：用户体之后逆序 `B_dtor(&this_->__base1); A_dtor((struct A *)this_)` | 成员地址节点 + cast 实参 | 拒「多基析构」 |
| `struct D *__new_x = __tri_new(…); D_ctor(__new_x); struct B *x = &(__new_x->__base1);` | 两条声明 + 成员地址 | 注记节点拒收 |

布局：`struct D { struct A __base; struct B __base1; int d; }`——基 i 偏移 = 前序基完整尺寸累计（空基占位 9）；
X1 的 STRUCT 行平铺 = 逐基平铺 + 自身成员；装载器拒绝同名字段，但 sema 对任意同名成员（含单继承遮蔽）一律 E0 二义
（探针 `probe_shadow.py` 四例两轨同拒）——平铺不会撞同名。`sema_class_size` 已对多基求和。
**实现期更正**：平铺表示法行不通——装载器 `hirl_member_ok` 要求「MEMBER 的基指针所指结构体在该偏移上有类型兼容的字段」，
子对象 MEMBER（`&(p->__base1)`、`(&p->__base)->__base1`）要求派生类里真有 `struct(B)` 字段；STRUCT 行改按降级 C 结构体
**逐字段嵌套镜像**（§六″）。

## 六、分批（每批 = 生产者 + 门禁 + `tests/cpp_ir_dual.py` 同笔；红锁先行）

| 批 | 内容 | 动 `cc.c`？ | 状态 |
|---|---|---|---|
| T2-b-0 | 模式 0 多基：基路径根修（九面）+ 切片 E0 止血 + `cpp_mode0_golden` 红锁 | 否 | **已落**（§四） |
| T2-b-0b | 模式 0：`this` / 对象左值 / 引用绑定的上转注记、子对象路径文本改单箭头形态、ctor 引用实参取地址、显式 `this->` 继承成员的括号 | 否 | **已落**（§六″；与 T2-b-1 同日，位置矩阵探针在 X1 镜像期核出，单独成笔） |
| T2-b-1 | X1 非虚多基直出：嵌套 STRUCT 行 + 子对象路径 + 上转 / 接收者 / 成员路径 + 构造析构 + new 声明上转；门禁三条撤除 | 否 | **已落**（§六″；`cpp_ir_dual` 1484/0，test43 入模块集） |
| T2-b-2 | X1 per-base / **嵌套**虚表 + thunk + ctor 多槽赋值（test44 / 53）+ 合成正例；手搓点入机制③审计表 | 否 | **T2-b-2a 已落（非嵌套，§六⁗；`cpp_ir_dual` 1628/0）**；T2-b-2b（嵌套，先换模式 0 两处生成器）待做。须镜像：`X_vt<seq>`（直接基 seq=i、嵌套 ≥ nbases）、`X_th<seq>_<slot>`、`__dc_N` 的 owner 形（`ir_dc_flush` 现只发 `return obj`，已拒收需要 owner 形的站点） |
| T2-b-3 | 虚根：模式 0 布局（口径待裁决）→ X1 镜像 | 否 | 待裁决 |
| T2-b-4 | dynamic_cast 右值源：模式 0 提临时 → X1 撤从严 | 否 | 待做 |

验收：涉及文件两轨 TRV2 逐字节相同 + VM exit == 手算；`cpp_ir_dual` PIN 顺延实测；E0 文件保持两轨一致拒；
`prod_handwritten_scan` 对 thunk / ctor 赋槽的新手搓点先红后补审核记录。T2-b-1 放行非虚多基类时，
`cpp_mode0_golden` 的「X1 全部拒收」钉会红——这是设计：被放行的例须迁入 `cpp_ir_dual` 的 SYNTH。

## 六″、T2-b-0b + T2-b-1 实现实录（2026-12-20）

### 1. X1 的表示法（实测后定，推翻 §六′ 的平铺方案）

- **STRUCT 行 = 降级 C 结构体的逐字段嵌套镜像**：虚根头两字段（T2-a）、每个基一条 `__base` / `__base<i>:struct(<基类>):<偏移>`、
  自身成员。装载器 `hirl_member_ok` 只认「基指针所指结构体在该偏移上有类型兼容的字段」——X1-T1 把位 0 基成员平铺进派生类，
  之所以一直成立，只因全零路径从不发子对象 MEMBER。多基的 `&(p->__base1)`、`(&p->__base)->__base1`、`this_->__base1.b`
  都要求派生类里真有 `struct(B)` 字段，平铺给不出。
- **布局三处同一套规则**（`ir_struct_size` / `ir_member_offset` / `ir_struct_fields`，共用 `ir_own_start` / `ir_key_span`）=
  `cc/type.c layout_struct` 施加在降级 C 结构体上的结果：每个成员（含基子对象成员）放到 9 的倍数、按自身尺寸推进、
  零尺寸成员按 9、有字段时至少 9、末尾取整到 9。此前 `ir_c_size` = `sema_class_size`（每成员一槽的近似值）+ 直接空基各 9：
  **嵌套空基漏计**（`class E {}; class B : E { int b; }; class C : B { int c; }` 的 C 结构体是 27，X1 按 18 给 `new C` 分配，
  写 `c` 越过堆块——`DEF-X1-NESTED-EMPTY-01`，静默）、**char 成员后的成员偏移不同**（char-char 成员按 1 对齐平铺，
  装载器按 9 对齐拒收——`DEF-X1-CHARCHAR-LAYOUT-01`，响亮）。两面单继承即可触发，随布局镜像顺带根修。
- **子对象路径**：`ir_subobj`（基路径含非零跳：逐跳 MEMBER，`ty = ptr(基类)`、偏移 = 该基子对象偏移；全零路径原样返回）；
  `ir_member_base`（成员访问的基址：非零跳同上，**全零路径包 `CONV NONE(ptr(声明类))`**——降级 C 的
  `((struct A *)this_)->a` 在 C 前端同为此形，`hr_lower` 对强转一律落显式节点，CONV NONE 发射直通，产物字节不变）；
  `ir_root_base`（`__vtbl` / `__owner` 只声明在虚根类，基址静态类 ≠ 虚根时转虚根视图：ctor 赋槽 / dynamic_cast / typeid 三处）。
- **取地址语境** `ir_addr_arg`（引用形参实参 / 引用声明 / 引用返回：带基路径注记的节点已是子对象地址，取值不再取地址）；
  **ctor / new 实参** `ir_value_arg` + 门禁 `ir_gate_ctor_args`（按形参判：引用形参收左值对象 = 取地址语境）。
- **new 声明上转**：`struct D *__new_<var>` 临时槽先于变量槽建（C 前端按声明序配槽），再 `struct B *<var> = &(__new_<var>->__base…)`。
- **多基析构**：任一基带析构即拆分；用户体之后逆序——位 i>0 传子对象地址（MEMBER），位 0 传 cast 形（CONV NONE）。
- **门禁**：撤「继承成员路径」（两处 + `cpp_ir_expr.c` 的生产者越界拒收）、「上转型取地址」、「多基接收者」、「多基析构」、
  「多基或非位 0 基类构造」；`ir_gate_addr` 对带基路径注记的节点改看源指针。带虚的多基仍拒（T2-b-2）。

### 2. 实现期探针抓到的面（探针先于修复；两轨字节相同 ≠ 对）

**X1 自己的错（归 (a)，黄金 47 例之外的位置矩阵才暴露）**：

| 缺陷 | 形态 | 现象 |
|---|---|---|
| `DEF-X1-NEWDECL-UPCAST-01` | `B* pb = new D(4);`（new 结果直接上转到位 i>0 基） | X1 放行但 **exit 4（手算 5）**：`__new_<var>` 未镜像，把 `new D` 的结果直接当 `B*`。门禁撤除后才从「拒收」变成「静默错编」 |
| `DEF-X1-NESTED-EMPTY-01` | 嵌套空基尺寸 | `new C` 少分配 9 tryte（见上） |
| `DEF-X1-CHARCHAR-LAYOUT-01` | char-char 成员 | 装载器拒收（响亮） |

**门禁漏放（本批最重要的发现）**：X1 放行、两轨字节也相同，但 C 前端 HIR 路径对降级 C **回退**——X1 直出的结构前提
（降级 C 全函数走 HIR 路径）不成立，字节相同是「X1 HIR ↔ C 旧路径」的巧合一致。把黄金 47 例 + 补充形态逐例过裁决器
（`HIRFN`），**20 处漏放**，根因一个：T2-b-0 给指针型子对象路径选的文本是混合链 `this_->__base1.b`、`&(p->__base.__base1)`，
C 前端的 HIR 判据只认每一跳一个 `->`。裁决器实测的形态表：

| 降级 C 形态 | C 前端 HIR 路径 |
|---|---|
| `p->__base1.b`（值位）、`&(p->__base.__base1)`、`p->__base.__base1.b = …` | **回退** |
| `(&p->__base1)->b`、`(&(&p->__base)->__base1)->b`、`f(&(p->__base1))`、`&(&p->__base)->__base1` | 走 |
| `o.__base.a.b`（值位 / 赋值位，任意深度点号链） | 走 |
| `&(o.__base.__base1)`（三层及以上点号链**取址**） | **回退**；`&(&(o.__base))->__base1` 走 |

处置选「模式 0 改发 C 前端认的形态」而不是改 C 前端：根因是模式 0 的文本形态选在了 C 前端覆盖面之外，且与既有的
「`(&m)->f` 单箭头」约定一致；不动 `cc.c`（自举账本 / 堆 / L3 都不在测量面）。新增统一生成器：`l_sub_ptr` / `l_sub_addr` /
`l_sub_member`（指针：`(&x->h1)`、`(&(&x->h1)->h2)`）、`l_obj_addr`（对象：`&(x.h1)`；n≥2 首跳点号其后箭头），
六处调用点统一。**漏放 20 → 0**。C 前端缺的 `p->x.y` 值位 / `&(x.a.b)` 取址 / `&*p` 是独立的 M3 覆盖项（见 §5）。

### 3. T2-b-0b：模式 0 的 `this` / 引用面（位置矩阵 + 宿主 oracle 核出，两轨字节相同但都错）

**一个根因**：`this` 的静态类型是对象类型（`ctype_class`），`sema_note_upcast` 只认指针 / 引用源——`this` 出现在任何
需要上转的位置都不注记。

| 缺陷 | 形态 | 修前模式 0（X1 同错或同拒） |
|---|---|---|
| `DEF-MB-THIS-ARG-01` | `takeB(this)` | 实参原样传完整对象，读到位 0 的成员（exit 10，手算 20） |
| `DEF-MB-THIS-RET-01` | `B* asB() { return this; }` | `struct B *f(struct E *this_) { return this_; }`——指针类型不兼容，编不出 |
| `DEF-MB-MEMBERINIT-ARG-01` | 成员初始化清单 `pb(this)` | 不调偏移（exit 11，手算 21） |
| `DEF-MB-REFBIND-01` | 基类引用绑定派生类对象 / `*p` / `*this`、基类引用返回 `return *this;`、ctor 的引用形参 | 绑到完整对象（exit 3，手算 4；exit 10，手算 20） |
| `DEF-CTOR-REFARG-01`（**单继承即有**） | ctor / new 的引用形参收左值对象：`X(A& r) : s(r.a) {}` 配 `X x(a);` | 降级成 `X_ctor(&x, a)`——传结构体，不是合法 C；trirv_cc 按「struct 实参传地址」碰巧接受，宿主编译器拒收 |
| `DEF-LOWER-THISARROW-01`（**单继承即有**） | 显式 `this->a` 访问继承成员 | cast 少一层括号：`(struct A *)this_->a`，C 按 `cast(this_->a)` 解析，trirv_cc 报 unknown member |

修法：`sema_note_upcast` 认对象型源 + 引用目标（指针源仍只对指针目标注记——引用左值的赋值是经引用写对象，不是重新绑定）；
`sema_check_args` 引用分支、return 位（引用返回类型）补注记点；降级 `l_upcast_expr` 增对象左值形、`l_addr_expr`（取地址语境
对注记节点不重复包 `&`）、`l_value_args` 带签名按形参判。X1 镜像同批（`ir_upcast` 对象左值取地址、`ir_addr_arg`、`ir_value_arg`）。

### 4. 实测

- **红锁**：`tests/cpp_mode0_golden.py` **64 例 258/0**（47 → 64：T2-b-0b 八面 + 显式 `this->` 一例 + 镜像期探针六例；
  每例 VM / 宿主 clang++ / 宿主 clang 跑降级 C 三面同值；X1 去向钉：42 例放行、22 例拒收——带虚的多基 20 例 + C 前端自己回退的
  `mb_this_member_compound`（成员左值复合赋值）/ `mb_ref_addr_upcast`（`&引用变量`））。
- **`tests/cpp_ir_dual.py` 1484/0**（原 1178）：模块集 43 文件 / 227 函数 / 3955 节点（test43 入集：7 函数 / 91 节点；
  既有模块 +8 节点 = CONV NONE：test28 +1、test24 +1、test27 +1、test32 +3、test33 +2）；SYNTH +50
  （42 个多基例的源码单源在黄金套件、这边钉两轨字节 + 裁决器全走 HIR + 节点数；8 个单继承布局 / `this->` / ctor 引用实参例）；
  24 个既有虚函数 SYNTH 例节点数 +1～+16（同一原因）。**逐字节**：语料 130 文件降级 C 对 HEAD 逐字节相同。
- **门禁负例**：`cpp_ir_gate_negative` 114/0 XFAIL 1（`--red` 145/0、`--holes-red` 116/0；各比此前少 4 = 三条已销理由的 4 个源例）。
- **手搓点审计**：`prod_handwritten_scan` 28 处全部有审核记录（新增 `ir_member_base` / `ir_root_base` 两处 CONV）。
- 其余套件见 `docs/archive/push-segments/PUSH-SEGMENT-37.md`。

### 5. 边界与另案（如实记）

- **C 前端 HIR 路径的覆盖缺口（M3 项，本批用模式 0 文本形态绕开，没修 C 前端）**：`p->x.y` 值位、`&(x.a.b)` 取址
  （`hir_expr_tree` 的 `N_ADDR` 分支只收 `m->l` 是变量）、`&*p`。判据放宽各一处即可，但动 `cc.c`。
- **子集外（两轨同拒或 sema E0，与多基无关）**：`for (B* pb = new D(4); …)`、`B* arr[2];`（指针数组）、`B& rb = ob;`
  （引用变量声明）、`sizeof(类)`、`(B*)pd`（C 风格强转）。
- **响亮失败（另案）**：`(new D(4))->gb()`——模式 0 降级期不变式违反（`l_bug` abort）；裸 `new` 语句同（#43）。
- **sema 不拒重复基**：`class D : public C, public B`（`C : B`，C++ 非法）两轨都收，还各取一个 `b`（exit 82 / 122，字节不同）——
  非法程序上的两轨分歧，`DEF-SEMA-DUPBASE-01`。
- **`DEF-IMPMEMBER-OBJ-01`**（单继承，§四）仍开放。

## 六‴、T2-b-2 开工前只读盘点（2026-12-20；X1 带虚多基 = 附加虚表 + thunk + ctor 多槽 + 子对象上的虚操作 + `__dc_N` owner 形）

**范围**：类自己 `nvslots > 0` 且 `nbases > 1`、位 0 基链是多态根（虚根 `DEF-VROOT-01` 仍归 T2-b-3）。不动 `cc.c`。
探针脚本（gitignore）：`tmp/x1gateneg/t2b2_scan.py`（语料形态 + 裁决器）、`arb_rej.py`（黄金拒收例的裁决器）、
`probe_vrecv.py`（虚调用接收者形态）、`t2b2/*.c`（手写形态）。

### 1. 镜像目标（降级 C 实测：test44 / 53、黄金带虚 20 例）

| 面 | 降级 C（模式 0） | 发射处 |
|---|---|---|
| 附加虚表 | `struct <根>_v X_vt<seq>;`——直接基 i>0 的链根 seq=i；基子树里的嵌套虚根从 nbases 起顺次编号（`l_extra_vts`）；位置在 `X_vt` 之后、`X_ti` 之前。例：`struct VB_v D_vt1;` | `cpp_lower_vtbl.c` `l_emit_vtbls` |
| thunk | `int D_th1_fb(struct VB *this_) { return _ZN1D2fbEv(this_->__owner); }`——紧跟该类的方法定义、ctor 之前；附加表的槽：实现者是挂点根自身 → 直填，否则填 thunk | `l_emit_thunks`（`cpp_lower_tu.c:288`） |
| ctor | 基 ctor 链 → 主表块（位 0，同 T2-a）→ **附加表块** `((struct VB *)&this_->__base1)->__vtbl = &D_vt1; …->__owner = this_; D_vt1.__ti = D_ti; D_vt1.fb = D_th1_fb;` → 本类新槽 | `l_ctor_vset` |
| 虚调用 | 经位 i 子对象：`(*(struct VB_v **)&(this_->__base1))->fb(&(this_->__base1))`；经 `VB*` 指针 = 位 0 形态（T2-a 已有） | `cpp_lower_call.c` |
| typeid（动态） | `(((struct VB *)&(*(pb)))->__vtbl->__ti == E_ti)` | `cpp_lower_expr.c` |
| dynamic_cast 下行 | `__dc_N`：`if (dyn == (void *)&D_ti) { return ((struct D *)((struct VB *)obj)->__owner); }`；目标类不在完整对象偏移 0 时再给子对象地址 | `cpp_lower_meta.c` `dc_result` |

类结构体同 T2-b-1（嵌套；每个虚根类自带 `__vtbl` / `__owner` 头，派生类无头）。

### 2. 消费端就绪度（裁决器实测，`5a610be`）

| 集 | 数 | 全 1 | 回退 |
|---|---|---|---|
| 语料带附加虚表 | 3 文件（test44 / test45 / test53） | 3 | 0 |
| 黄金带虚多基 | 20 例 | 13 | 7 |

- **7 个回退**：嵌套派生 6 例（`mb_nested_*` ×3、`mb_dcast_nonleaf_from_base1` / `desc_from_base1` / `up_indirect`）都是 **`E_ctor`**
  一个函数——附加表接收者的旧混合链生成器（§3）；`mb_virt_call_recv` 的 `main`——**调用结果作虚调用的接收者**，位 0 同样回退
  （手写 C 探针：`(*(struct VA_v **)(getR(&o)))->fa(getR(&o))` → 0；同一接收者上的 `&(getR(&o)->__base1)` → 1）。后者是 C 前端缺口
  （M3 项）；X1 现状一致拒收——单继承接收者形态探针 10 例（`probe_vrecv.py`）：指针返回的调用「接收者形态」、引用返回的调用
  「按值使用的聚合体」，三目 / 赋值表达式 / 二级解引用同拒，**无漏放**。
- **13 个就绪例覆盖**：隐式 `this` 调位 1 虚函数、对象 / 指针 / 引用形参 / 指针成员作接收者、经位 1 指针的 typeid、
  dynamic_cast 位 0 下行与位 1 下行（owner 形，nt=0）、`new` / 调用结果的上转。
- test45_integration 另被「带异常处理的 TU」拒（EH 轨），不入本批 → 模块集 43 → **45 文件**（test44 / test53 各 9 函数、53 行；
  两文件 `main` 同形，只经 `VB*` 局部指针调用）。

### 3. 模式 0 前置：两处混合链生成器（嵌套例的结构前提）

`cpp_lower_vtbl.c:144`（附加表接收者 `l_hop_text("this_", path, n, 1)`）与 `cpp_lower_meta.c:175`（`dc_result` 的 `"&(%s)"` +
`l_hop_text`）：n≥2 发 `this_->__base.__base1` / `…->__base->__base1`，C 前端回退。
**替换形态已过裁决器（手写 C，`HIRFN` 全 1，n=2 / n=3）**：n=1 文本逐字节不变（语料 130 文件无嵌套例）；n≥2 用 `l_sub_ptr`
指针表达式、**不另加 `&`**——ctor 块 `((struct VB *)(&(&this_->__base)->__base1))`、`dc_result`
`return (&(&((struct E *)((struct VB *)obj)->__owner)->__base)->__base1);`、嵌套虚调用 `(*(struct VB_v **)(&(&this_->__base)->__base1))`。
`&(l_sub_ptr(…))` 是对右值取地址（非法 C）——候选形态手写时错过一次；探针文本要用生成器同款代码拼。
C 前端判据（`cc.c` `hir_expr_tree` 实读）：`&X->m` 收 ⟺ `X` 可入表达式位；值位箭头成员收 ⟺ 成员是字标量且基址可入表达式位；
点号链的基址须是变量 / 全局。

### 4. X1 拒收点与要镜像的件

| 件 | 位置 | 现状 → 做法 |
|---|---|---|
| 类放行 | `cpp_ir_emit.c` `ir_class` | `nvslots > 0 && nbases > 1` 拒 → 撤 |
| 附加虚表 GLOB | `cpp_ir_emit.c` 全局段 | 现只发 `X_vt` + `X_ti` → 之间按 `l_extra_vts` 序发 `GLOB X_vt<seq> struct(<根>_v) 9·(nvslots+1) 0 全零`；`ExtraVt` / `l_extra_vts` 未导出，`cpp_lower.h` 补声明；超限走 `ir_fail` 不 `l_bug` |
| thunk | 新 `ir_emit_thunks` | 逐类方法之后；体 = 一个 CALL：首实参 `LOAD(MEMBER(this_, ptr(void), 9))`，其余 = 形参；手搓 CALL 进机制③ AUDIT |
| ctor 附加表块 | `cpp_ir_stmt.c` `ir_ctor_vset` | `ir_fail("多基虚表（T2-b）")` → 主表块之后、本类新槽之前逐张发；接收者 = `CONV NONE(ptr(根))` 包子对象地址 |
| `__dc_N` owner 形 | `ir_dc_add` / `ir_dc_flush`、`ir_dyncast` | 现只发 `return obj`、需要 owner 形即拒 → DC 表扩成 (ti 名, 逐 ti 类键, 源类, 目标类)，命中 ti 的返回值按 `dc_result` |
| 虚调用 / typeid 经子对象 | `cpp_ir_expr.c` `ir_call` / typeid 分支 | 接收者已走基路径（T2-b-1）；vptr 基址的节点形态待实测 |
| 门禁登记 | `tests/cpp_ir_gate_negative.py` | `PRODUCER_MULTI` 等理由随撤随销 |

### 5. 位置矩阵（探针先行，再撤条款）

操作（ctor 附加块 / thunk / 虚调用 / typeid / dynamic_cast 下行）× 虚根位置（位 1 / 位 2 / 嵌套两跳 / 嵌套三跳）× 源形态
（隐式 `this` / 类指针变量 / 对象 / 引用形参 / 派生类指针 / 基指针）。现有 = 黄金 20 例（手算 exit + 宿主两面 + 裁决器）。
**要补**：thunk 带参；不覆写（根自身直填、无 thunk）；两张附加表（`D_vt1` / `D_vt2`）；隐式 `this` 调位 i>0 虚函数的嵌套两跳形态；
`typeid` 的对象形；dynamic_cast 向非叶子**间接**基（`dc_result` n≥2）；位 0 基是非虚空类（= 虚根，预期仍拒，T2-b-3）。

### 6. 待实测的风险（盘点不下结论）

1. **节点复用**：`(*(struct VB_v **)&(this_->__base1))->fb(&(this_->__base1))` 里子对象地址在文本里出现两次——C 前端是两个节点；
   X1 现用一个节点两用（vptr 基址 + 接收者实参）。位 0 时接收者是 LOCAL（无代码），共用无害；跳为 MEMBER 后共用可能少一次
   地址加算（(c) 两轨都对但字节不同）。
2. **强转包裹**：`((struct VB *)&this_->__base1)`、`((struct VB *)obj)`——C 前端对强转落显式 CONV（不产生指令，但影响消费端路径选择）。
3. vptr 直取（LOAD 不经 MEMBER）在基址是 MEMBER 节点时是否仍是 C 前端的形态（T2-a 只在 LOCAL 基址上实证过）。
4. 装载器对第二种表结构类型的全局（`struct(VB_v)`）。

### 7. 分批

| 批 | 内容 | 锁 |
|---|---|---|
| **T2-b-2a** | 非嵌套：类放行 + 附加虚表 GLOB + thunk + ctor 附加表块 + `__dc_N` owner 形 + 虚调用 / typeid 经子对象 | test44 / test53 入模块集（45 文件）；黄金 13 例由拒转放行（带裁决器钉） |
| **T2-b-2b** | 嵌套：模式 0 两处生成器换形态（n≥2）→ X1 嵌套附加表（`E_vt2` / `E_th2_*` / ctor 块两跳）+ `dc_result` n≥2 | 黄金 6 例；语料降级 C 逐字节比对（应不变） |
| 不入本批 | `mb_virt_call_recv`（C 前端缺口）、test45（EH）、`(new D())->gb()`（模式 0 abort，另案）、虚根（T2-b-3）、右值源（T2-b-4） | — |

验收（每批）：两轨字节 + VM exit + 宿主 + 裁决器全 1；`cpp_ir_dual`（MODULES + SYNTH）、`cpp_mode0_golden` 去向钉、
`cpp_ir_gate_negative`（`--red` / `--holes-red`）、`prod_handwritten_scan`；漏放扫描 0。

## 六⁗、T2-b-2a 实现实录（2026-12-20；非嵌套带虚多基直出）

### 1. 表示法（实测后定；§六‴ 6 的四条风险逐条有了答案）

| 面 | 降级 C | X1 |
|---|---|---|
| 附加虚表 | `struct VB_v D_vt1;` | `GLOB D_vt1 struct(VB_v) 9·(nvslots+1) 0 全零`，`l_extra_vts` 序，`X_vt` 之后、`X_ti` 之前 |
| thunk | `int D_th1_fb(struct VB *this_) { return _ZN1D2fbEv(this_->__owner); }` | 逐类方法之后；体 = CALL(impl, LOAD(MEMBER(this_, ptr(void), 9)), 形参 LOCAL…)；void 时是 EVAL 不是 RETURN |
| ctor 附加表块 | `((struct VB *)&this_->__base1)->__vtbl = &D_vt1; …` | `CONV NONE(ptr(VB))` 包 `ir_path_subobj` 的 MEMBER 链；接收者每行各发一份（`ir_xvt_store`） |
| `__dc_N` owner 形 | `return ((struct D *)((struct VB *)obj)->__owner);` | `CONV NONE(ptr(D))`(LOAD(MEMBER(CONV NONE(ptr(VB))(LOCAL obj), ptr(void), 9)))；DC 表扩成 (ti, 类键, 源类, 目标类) |
| 虚调用接收者 | `(*(struct VB_v **)&(this_->__base1))->fb(&(this_->__base1))` | 调到**虚根**（`ir_recv_hop_to(…, root)`），两份节点（实参 + vptr 基址） |
| 调用结果作基址 | `((struct D *)__dc_1(…))->__base1` | `ir_typed_base`：节点类型 ≠ ptr(struct(源类)) 时补 CONV NONE |

装载器对第二种表结构类型的全局（`struct(VB_v)`）照收（§六‴ 6 风险 4 不成立）；vptr 直取（LOAD 不经 MEMBER）在
MEMBER 基址上仍是 C 前端的形态（风险 3 不成立，字节恒等）。风险 1（节点复用）成立，见 §2。

### 2. 探针核出的面（全表在覆盖矩阵 #78–#86）

| 面 | 现象 | 归类 | 处置 |
|---|---|---|---|
| 虚调用接收者调到声明类 | `mb_virt_this_call` 等五例 exit 20 对 30 | (b) 镜像不全 | 接收者调到虚根 |
| 接收者节点两用 | 少一条地址加算（177 对 173 指令） | (c) | 按文本出现次数发两份 |
| ptr(void) 节点作 MEMBER 基址 | `mb_virt_typeid` 装载器拒「坏的 NODE 行」 | 响亮 | `ir_typed_base` |
| 「虚根」判据过严 | 位 0 基非虚、槽全在附加表（`mb_virt_only_base1_virt`）被误拒 | 误拒 | 有槽不在附加表里才是虚根 |
| void thunk | `RETURN(空类型调用)` 消费端跑不出 | (b) | void → EVAL |
| dynamic_cast 空指针源 | 降级 C 先解引用空指针；宿主 UB（VM 碰巧 3） | (a)，单继承即有 | **DEF-DCAST-NULLSRC-01** 另案 |
| 交叉 dynamic_cast | sema E0「无关类型」，两轨同拒 | 子集边界 | 登记（黄金 REJECTS） |
| 方法体内指针成员作调用接收者（**单继承即有**） | `p->m()` 的接收者传了成员地址；虚调用 exit 0 对 20、被调读成员 18 对 7 | (b)，X1 静默错编 | **DEF-X1-PMEMBER-RECV-01**——单独成笔先修（`e3a3e9e`），再提交本批；3 条合成正例 |
| 强转表达式作虚调用接收者 `static_cast<VB*>(&d)->fb()` | 降级 C 在 C 前端回退（`FB main`） | C 前端缺口 | X1 以「接收者形态」一致拒（起初以为是从严误拒，实测更正） |

### 3. 实测

- **先于本批单独成笔**：`e3a3e9e` 修 `DEF-X1-PMEMBER-RECV-01`（HEAD 基线 X1 在 0 / 18 / 36，期望 20 / 7 / 8；`ir_recv` 改取成员值；
  红锁 3 条，`cpp_ir_dual` 1484 → 1502/0，快车道 226 套 306.7s 226/0）。它是 2a 放行面的补充探针（接收者形态 × 出现位置）
  扫到的**相邻既有形态**——多基变体 `class T { VB* p; int g() { return p->fb(); } }` 若不先修，2a 会新放行并算错。
- `cpp_ir_dual` 1502 → **1646/0**：MODULES **45 文件 / 245 函数 / 4305 节点**（test44 / test53 各 9 / 175）；SYNTH +22
  （黄金原拒的虚多基 13 例 + 位置矩阵补充 9 例，带裁决器全走 HIR 钉）；既有模块节点钉不变（`measure_modules` 复核）。
- `cpp_mode0_golden` 64 → **77 例 311/0**（X1 去向钉：64 放行 / 13 拒收；REJECTS 2 = 类值切片 + 交叉 dynamic_cast）。
- 门禁负例 114/0 XFAIL 1（本批门禁文件无条款增删；`--red` 145/0、`--holes-red` 116/0）；`prod_handwritten_scan` 28 → 32/32。
- 回归与推送：见 `docs/archive/push-segments/PUSH-SEGMENT-38.md`。

### 4. 边界（如实记）

- 嵌套虚根（`E : D`，附加表挂点两跳）仍拒「嵌套附加虚表（T2-b-2b）」：模式 0 的附加表接收者还是混合链，C 前端回退。
- `dynamic_cast` 目标类不在完整对象偏移 0 的 owner 形（非叶子目标 + 派生自多基类）随嵌套归 T2-b-2b，拒「owner 形的目标类
  不在完整对象偏移 0（T2-b-2b）」。
- 调用结果作虚调用接收者、强转表达式作接收者（`static_cast<VB*>(&d)->fb()`）：C 前端 HIR 路径缺口（位 0 同样回退），X1 一致拒
  （单继承 10 形态探针无漏放）——M3 项。
- 交叉 dynamic_cast：sema 只收上 / 下行，E0「无关类型」。
- **DEF-DCAST-NULLSRC-01**：空指针源的 dynamic_cast，降级 C 先取 vptr（UB）；修它要改 helper 形状（动冻结的 Python oracle）。
- test45_integration 带附加虚表但另有 try/catch（EH 轨拒收），不入模块集。
- **T2-b-2b 准备时核出的既有缺陷**（矩阵 #88 / #89 / #90）：
  **DEF-MB-ISANCESTOR-01 已修**（单独成笔，先于 2b）——`l_is_ancestor` 只沿位 0 基链，`dynamic_cast` 可接受集（模式 0 与 X1 镜像）
  和 `catch` 匹配集都漏掉「经位 i>0 基派生」的类：`class C : public VB; class D : public VA, public C; class E : public D;`，
  `dynamic_cast<C*>(&e)` 的 helper 只比 `C_ti` → 返回 0（宿主 5）；`class K : public VA, public T`（T 非多态）`throw k; catch (T&)`
  落到 `catch (...)`（99）。改法 = 全基深度优先（与 `slot_dfs` 同法），读者三处同时修；红锁 `cpp_mode0_golden` 77 → 82 例
  （HEAD 基线二进制 5 红 → 328/0；X1：两例 dynamic_cast 仍一致拒到 2b，catch 例 EH 拒）。
  **DEF-EH-CATCH-OFFSET-01 开放**（#90，另案）——#88 修复后 catch 首臂命中，暴露下一层：臂体把引用绑到异常对象起点
  `struct T *t = (struct T *)__ex_h1_obj;`，不调到 T 子对象，`catch (T& t) { return t.c; }` 读到位 0 的 `VA::a`（VM 0，宿主 5）。
  匹配 helper 只回 0/1，不知道命中的是哪个派生类——要 helper 按命中类给出子对象路径（或臂内逐类分支），与 #89 同属
  匹配 helper 的形状，动冻结的 Python oracle。没有门禁钉（#88 的 catch 红锁只在臂里返回常量）。
  **DEF-EH-CATCH-POLY-01 开放**——按多态类型的引用 `catch (T& x)`，降级 C 引用虚类没有的 `T_tiid`，编不出；单继承即有，另案
  （匹配 helper 要改成比 `vptr->__ti`，动冻结的 Python oracle）。
  **DEF-LOWER-STORE-SHADOW-01 已修**（单独成笔；给 #88 铺 catch 对照例时踩到，矩阵 #91；**单继承、无异常**）——降级的
  「名字 → 存储名」表（`l_store_find` 的 store 链）只登记 RAII 对象，普通声明 / catch 形参只在 sema 作用域：内层同名声明
  被解析到外层 RAII 存储。`T k(5); { int k = 7; return k; }` 发成 `return __raii_1_k`（VM 27 对宿主 7）；七种形态全部
  静默算错，catch 形参同名则编不出。X1 用同一张表：三种形态两轨字节相同、一起错。修法 = `l_decl_local`（声明同时登记
  作用域与 store），模式 0 两套语句降级器与 X1 的声明处全换；X1 的 for 条件门禁挪到初始化语句之后。红锁黄金 82 → 90 例
  （359/0）+ `cpp_ir_dual` SYNTH +7。
  **DEF-EH-CM-DROP-01 已修**（单独成笔，矩阵 #92；定长表纪律；单继承即有）——catch 匹配 helper 的两张定长表：匹配集 16 条，
  `l_cm_add` 超限静默丢第 17 条（`T` 的派生类到 16 个时，抛最后一个落到 `catch (...)`，宿主 5 / VM 99）；单个 try 的类引用臂
  32 个，第 33 个的 helper 名不登记（实测：tricpp 退出 0、降级 C 照写，trirv_cc 链接期报 `__cm_N` 未定义——不是静默算错，
  但前端不报）。两处都改前端硬报错。红锁黄金 90 → 92 例（367/0）+ `HARD_ERRORS` 2 例。
- 模式 0 给「基 i>0 自带多态基」的类发**两张**同址附加表（`class D : public VA, public C`（`C : public VB`）：`D_vt1` 路径 `[1]`、
  `D_vt3` 路径 `[1,0]`，内容相同、后写覆盖先写）。冗余但无错；X1 按 `l_extra_vts` 同序镜像以保字节恒等，不在此批处理。

## 六⁵、T2-b-2b 开工前只读盘点（2026-12-20；段 38 推送之后、动手之前）

对象：嵌套的带虚多基——附加虚表的挂点路径 ≥2 跳（`class D : public VA, public VB; class E : public D;` 的 `E_vt<seq>`，
挂点 `[0, 1]`），以及 `dynamic_cast` helper 的 owner 形里「完整对象 → 目标子对象」≥1 跳的目标。只读；不动代码。

**一、形态与现状**（6 个候选，模式 0 三面 + 裁决器，`tmp/x1gateneg/probe_2b.py`；ISANCESTOR 修复之后量的）

| 形态 | 例 | 宿主 / VM | 裁决器回退的函数 |
|---|---|---|---|
| 嵌套虚根上 `this->fb()`（三跳 `F : E : D`，E 覆写） | `n2_vcall_three_hops` | 120 / 120 | `E_ctor`、`F_ctor` |
| 嵌套虚根上带参虚调用（thunk 转发实参） | `n2_thunk_param_nested` | 60 / 60 | `E_ctor` |
| 嵌套虚根上的 `typeid(*this)` | `n2_typeid_this_nested` | 3 / 3 | `E_ctor` |
| 两张嵌套附加表（`E : D`、`F : D, VC` 各自的覆写） | `n2_two_nested_tables` | 85 / 85 | `E_ctor`、`F_ctor` |
| `dynamic_cast<C*>(pb)`，目标经位 1 的间接基（两跳） | `n2_dcast_indirect_base` | 5 / 5 | `D_ctor`、`E_ctor`、`__dc_1` |
| 同上三跳 + 一个本就命中的 `dynamic_cast<D*>` | `n2_dcast_three_hops` | 6 / 6 | `D_ctor`、`E_ctor`、`G_ctor`、`__dc_1`、`__dc_2` |

读法：模式 0 的**语义**六个形态全对；回退只落在两处生成器发的文本上——ctor 的附加表接收者（`D_ctor` / `E_ctor` /
`F_ctor` / `G_ctor`）和 `__dc_N` 里 owner 形的目标路径。这正是 2a 留下的两条 X1 拒收条款所对应的形态。

**二、模式 0 要动的生成器（两处；n = 1 / nt = 1 的文本不变）**

| 位置 | 现在（n ≥ 2） | 换成 |
|---|---|---|
| `cpp_lower_vtbl.c` `l_ctor_vset` 附加表接收者 | `((struct R *)&this_->__base.__base1)` | `((struct R *)l_sub_ptr("this_", path, n))`，不另加 `&` |
| `cpp_lower_meta.c` `dc_result`（nt ≥ 2） | `&(full->__base.__base1)` | `l_sub_ptr(full, pt, nt)` |

替换形态在 2a 盘点时已用生成器同款代码拼出来过裁决器（全 1）。**语料不受影响**：130 个降级 C 里带附加虚表的只有
test44 / 45 / 53，嵌套混合链形态 0 处——换生成器后语料降级 C 应逐字节不变（`corpus_diff.sh` 验收）。

**三、X1 要动的（三处，都是撤 / 补，不是新机制）**

1. `cpp_ir_emit.c` `ir_class`：撤「嵌套附加虚表（T2-b-2b）」。
2. `cpp_ir_stmt.c` `ir_dc_owner`：撤「owner 形的目标类不在完整对象偏移 0（T2-b-2b）」，nt ≥ 1 时在完整对象上接
   `ir_path_subobj(f, full, kc, pt, nt)`（逐跳 MEMBER，镜像 `l_sub_ptr`）。
3. ctor 附加表块 `ir_xvt_store` 已经走 `ir_path_subobj`（不省略零偏移跳），n ≥ 2 预期不需要改——实测为准。

**四、是否需要新 IR 节点：不需要**（预期）。用的全是既有节点：MEMBER 链、CONV NONE、LOAD / STORE、SYM、GLOB、CALL；
装载器规则 `hirl_member_ok` 自 T2-b-1 起就接受嵌套 STRUCT 行上的 MEMBER 链。不开 RFC-M4-04。若实现期发现装载器
拒收或裁决器仍回退，停下按「X1 字节恒等契约三种不一致」归类后再定，不临时加节点。

**五、堆预估：不触发**。2b 只动 `cpp/c`（生产者）与模式 0 的两处文本生成器，`cc/cc.c` 与 `--hir` 装载器不动——
自举堆峰值 23,188,977 = 46.1% 不变（净增行 × 1,940 tryte/行 的估算是 cc.c 的账）。不到 48%，不启动堆预案评估。
实现期若被迫动 cc.c（不应该），先停步重估。

**六、验收面**：黄金 12 例从 X1 拒收翻为放行（6 个 `mb_*` 嵌套 + 4 个 `mv_*` 嵌套 + 2 个 ISANCESTOR 的 dynamic_cast），
加上表里 6 个形态中不重复的 4 个新例；每个放行例进 `cpp_ir_dual` SYNTH（两轨字节 + 裁决器全走 HIR + 节点数）；
语料降级 C 逐字节不变；门禁负例数字不变（两条条款不在 `cpp_ir_gate.c`）。

**七、已知会把水搅浑的两件事**：① 模式 0 给「位 i>0 基自带多态基」的类发两张同址附加表（`D_vt1` 路径 `[1]`、
`D_vt3` 路径 `[1,0]`），冗余但无错——X1 按 `l_extra_vts` 同序镜像以保字节恒等，不在这批清理；② thunks 的形状不随
嵌套变（`this_` 是挂点子对象的指针，`__owner` 在挂点虚根的头字段里），但要以实测为准。

**八、审计追加（2026-12-20，段 38 推送后；「只沿位 0 链」假设族的剩余实例）**：按 `->base` 单链遍历把降级器 / X1 / sema
过了一遍（`grep -nE "\->base([^sa_0-9]|$)"`），逐处读上下文并用宿主做 oracle 实测（`tmp/x1gateneg/probe_chain.py`）。
核出两处**误拒**（矩阵 #93 / #94，已登记、未修）：`sema_find_static_owner`（非位 0 基的静态成员 → E0）与
`sema_guard_access` 的 protected 可见性（非位 0 基的 protected 成员 → E0）；位 0 对照例都正常，语料没有这两种形态。
其余单链不是缺陷（留档在矩阵 #95）：`l_root_of`、`l_class_order`、X1 主表块的 `sema_chain_impl`（非菱形下与 DFS 等价）。
教训：#88 是被探针踩到才修的，没有顺手审计同族——这次是补上。
**处置实录**：`DEF-MB-STATIC-OWNER-01` 已单独成笔修掉（`sema_find_static_owner` 改按名字查找语义的递归：本类声明即结果，
否则各直接基各自递归、结果合并，多处 = E0 二义；红锁黄金 +4 例与 REJECTS +1）。给它铺限定写法的锁时核出第三个独立缺口
**DEF-SEMA-QUALSTATIC-METHOD-01**（矩阵 #96）：成员函数里 `VB::sb` 一律 E0（本类自己的也是）——成员语境那一支在当类名
解析失败处就返回，走不到限定静态分支；与基的位置无关——已单独成笔修掉（`sema_qualified_static` 抽函数，成员语境先试它、查不到再当
类名；黄金 +5 例，基线 9 红）。#94 `DEF-MB-PROTECTED-BASE1-01` **已修**（单独成笔：`sema_guard_access` 改用 sema 既有的全基判定
`sema_is_derived_from`；黄金 +3 例、REJECTS +2，基线 6 红）。至此这一族的已登记实例全部清掉。

**九、#94 修后复探（2026-12-20；「修掉一层，对新可达的面立刻再探」）**：新可达面 = 多基的可见性 × 遍历规模。把 protected 成员
放到很远的直接基上逐位量（`tmp/x1gateneg/probe_ptbound*.py`、`probe_seen2.py`，宿主 clang++ 做 oracle），核出四个**既有**问题
（HEAD 基线二进制上同样复现），登记矩阵 #97–#100；盘点同族定长表时又核出一个（#101）。**四处全部已修，各自单独成笔**（本地提交 `9c72c3d` / `0b397eb` / `1136579` / `72d721b`，每笔 = 定向小链 + 提交钩子快车道 226 套；**段 39 只推了 #93 / #94 / #96 三笔（用户 2026-12-20 裁决）；这四笔随之后的推送上去**）：
- #98 `DEF-SEMA-BASES-OVF-01`（内存安全）：`phase_b` 的 `bkeys[64]` 无上界写入——65 个直接基 tricpp 直接 abort，无诊断（64 个正常）。
  改前端硬报错「基类数超限」；黄金 +1 例「恰满 64」+ `HARD_ERRORS` +1。
- #100 `DEF-SEMA-METHODSEEN-OVF-01`（内存安全）：`sema_find_method_owner` 的 `seen[seen_n++]` 无守卫——可达类 65 个且遍历走满时
  ASan 报 stack-buffer-overflow WRITE（`cpp_sema_find.c:126`），普通构建 abort。栈与已访问表改 `sema_ptrs_push` 动态扩容；
  黄金 +1 例（64 个基、方法在第一个基）。
- #97 `DEF-SEMA-DERIVEDSTACK-01`（静默丢条）：`sema_is_derived_from` 的显式栈 `sp < 60` 守卫丢基——protected / static_cast /
  dynamic_cast 到第 60 位的基仍被误判「无关」（第 58 / 59 位正常）。栈与已访问表改动态扩容；黄金 +6 例（三正例 + 三对照）。
- #101 `DEF-PARSE-TMPLVARS-OVF-01`（内存安全）：解析器 `p_templatedef` 的类型参数表 `tvars[16]` 存入有守卫、计数照加，读者按计数读——
  模板类型参数 17 个（函数 / 类模板都是）越界读栈、段错误（ASan：`cpp_parser_tmpl.c:131`）。改入口硬报错；黄金 +2 例「恰满 16」
  + `HARD_ERRORS` +2。
- #99 `DEF-MB-THIS-CAST-01`（误拒、安侧，**未修、另案**）：以 `this` 为源的 cast 一律被拒（单继承即有；`this` 的静态类型是对象类型）。
量级说明（实测）：语料 130 文件里最宽的基子句是 2 个基（`test43_multiinherit`），黄金（修前）最宽 3 个（`mv_two_extra`），
模板参数最多 2 个——这些在现有语料上不可达；修它们是定长表纪律与内存安全的要求，不是能力缺口。
同族里**核过不是缺陷**的（留档，免得下次再读一遍）：`sema_class_size` 的 throw 容量检查（72 放行、81 / 90 拒、非虚菱形 99 拒——
`nseen` 按值传，兄弟分支间本就不去重；按码读曾怀疑它少算，实测否）、`fmo` 的 `seen[64]`（有守卫，只丢去重；重复访问必是不同子对象 =
本就二义）、X1 `ir_dyncast` 的 `tis[16]`（超限 `ir_fail`）、`cpp_sema_clinst.c` 的 `parts[16]`（`split2` 封顶）、`ctor_usable` 的
`path[S_MAX_CLASSES]`（只作环检测）、`cpp_sema_call.c` 的 `tvn[16]` / `concs[16]`（#101 之后恒 ≤ 16）。
方法上的教训：这五处都是「定长表 + 守卫只管存入或只管读」的同一类错，逐处读码找不全——是探针（宽基逐位、sanitizer 构建）找出来的；
探针自己也错了四次（重复声明、没生效的字符串替换、成员名撞二义、成员未定义），每次都是对照例 / 宿主 oracle 抓出来的。
**cpp/c 的定长表全量审计（ASan 扫描）未做**——按用户 2026-12-20 裁决「同族审计到此为止、不再深挖」，不开审计批；如需另议。

**十、T2-b-2b 实现记录（2026-12-20；按 §六⁵ 的顺序，先定向后全量）**

- **红锁更严（用户裁决）**：黄金的 X1 面原先只验「放行」，字节恒等靠 `cpp_ir_dual` 的 SYNTH（只钉了部分用例）。先给黄金
  **每个放行例**加两项——X1′ = X1 的 `.hir` 用 `--hir` 编出来在 VM 上跑、退出码 == 手算；X1″ = 两轨 `.trv` 逐字节相同。
  加严后在动代码之前的树上：92 个放行例全绿（645/0），没有翻出与 2b 无关的问题。
- **红锁**：12 个嵌套例从 `X1_REJECT` 翻为放行 + 新增 20 例（盘点四形态 `n2_*`；取值敏感 `n2s_*` 八例——被调的虚函数读 this
  相对的数据成员、每层不同的值；相邻形态 `n2x_*` 八例——三跳嵌套表、owner 形目标路径三跳、`new` 对象、双参 thunk、
  自由函数形参、成员函数里经 D* 拿嵌套子对象、成员函数里的 typeid、两层两个根）。动代码前 **24 红**（全是 X1 面）。
- **模式 0**：`l_ctor_vset` 的附加表接收者、`dc_result` 的 owner 形目标路径在 n ≥ 2 时换成 `l_sub_ptr` 的单箭头子对象指针
  表达式；n = 1 文本不变——语料降级 C 对 HEAD **130/130 逐字节相同**；24 个嵌套例的裁决器回退 → **0**；模式 0 的 VM 值不变。
- **X1**：撤 `ir_class` 的「嵌套附加虚表」与 `ir_dc_owner` 的「owner 形的目标类不在完整对象偏移 0」，后者在 nt ≥ 1 时接
  `ir_path_subobj`（`__dc_N` 的两跳 / 三跳目标路径两轨逐字节一致）。ctor 附加表块 `ir_xvt_store` 不用改。
- **加严的 X1″ 抓到一处镜像不全（归 (b)，矩阵 #102 `DEF-X1-OWNSLOT-NESTED-01`）**：4 个嵌套例字节不同、同一根因——
  `E_ctor` 主表块模式 0 发 `E_vt.fa`、`E_vt.fb` 两条（位 0 直接基 D 的槽数多于链根 VA 时填直接基的整张槽表），X1 的
  `ir_ctor_vset` 用 `sema_chain_impl`（只走主链）找 `fb`（位 1 的 VB 声明）找不到、跳过这条存储。该槽不被任何调用读到，
  X1 产物在 VM 上照样对——只验放行 / 只看退出码都看不见。改用与模式 0 相同的 `l_slot_impl_owner`（全基 DFS）。
  **顺带更正 §八 / 矩阵 #95 的一条审计结论**：我当时把这处单链判成「不是缺陷」，理由「主表只填虚根的槽」只对非嵌套成立。
- **数字**：`cpp_mode0_golden` 114 → **134 例 789/0**（X1 钉 124 放行 / 10 拒收：6 例带异常处理的 TU、3 例 C 前端回退、
  1 例 16 形参函数模板）；`cpp_ir_dual` 1814 → **2006/0**（SYNTH +32，裁决器全走 HIR 钉）；门禁负例 114/0 XFAIL 1 不变
  （`--red` 145/0、`--holes-red` 116/0——撤的两条不在 `cpp_ir_gate.c`）；`x1_preflight` 77 文件 513/513 两轨不等 0；
  cport lower 77/0 / sema 77/0 / e2e 76/0；`cpp_frontend_e2e` 267/0；模糊 REAL_DIFF 0；`routeb_golden` 20/0；
  `selfhost_build` PASS；`selfhost_l2_tcc` 77/53/0；手搓点扫描无新登记。cc.c 不动，堆不触发；没有新 IR 节点，没有 RFC。
- **探针自误两处**（都被宿主抓出）：双参 thunk 那例 `VA` 定义了两遍；「两层两个根」那例手算 33、宿主 43（9 + 11 + 9 + 3 + 11）。
- **下一步**：T2-b-3 虚根（`DEF-VROOT-01`，矩阵 #10）——非多态基类下由派生类新增虚函数，模式 0 没给它布局 `__vtbl`，
  布局口径需要用户裁决。
