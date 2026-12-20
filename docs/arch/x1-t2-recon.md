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

## 七、落地记录与缺陷台账（2026-12-20）

### 7.1 T2-a（`65278d2`）

- 交付：单继承虚表 / RTTI 直出——虚分派（LOAD vptr → LOAD 槽 `9*(k+1)` → `H_CALL sub=1`）、
  typeid（静态 → `X_ti` 地址；动态 → 接收者 vptr → `__ti`）、dynamic_cast（源单次求值；可接受集 =
  目标类 ∪ 派生类；`__dc_N` helper 排在自由函数之后、main 之前）；模块级全局 / 字符串池两段序。
- 模块集 42 文件 / 220 函数 / 3856 节点（PIN），`cpp_ir_dual` 872/0；`hir_dual` 976/0；
  `x1_preflight` 513/513；gate_fast 483 s（堆 23,193,045 = 46.1%）；L3 固定点 PASS。
- 同批修复：`DEF-VTBL-OWNSLOT-01` ①②（模式 0 + 镜像）、`DEF-DCAST-MULTI-TI-01`、
  `DEF-DCAST-TICHAIN-01`（两轨硬报错，动态扩容未做）、`DEF-X1-AGG-INIT-MCALL-01`
  （手搓 CALL 丢接收者 / 丢虚分派）、虚根源头拒（`DEF-VROOT-01` 开放，T2-b）。

### 7.2 机制②（判据枚举 + 负例）首轮：跑一遍抓到 4 个

`cpp/c/cpp_ir_gate.c` 实测 **71 条**拒收理由（含三目写法里的第二条；同日发射器小批 ①② 根修两条从严项后
撤条款，**现存 69 条 = NEG 32 / SHADOW 21 / DEAD 6 / INTERNAL 10**），逐条登记在
[`tests/cpp_ir_gate_negative.py`](../../tests/cpp_ir_gate_negative.py)：

| 类 | 条数 | 含义 |
|---|---|---|
| NEG | 34 | 有源码触发、配两轨恒等正例；摘掉条款重编后负例不再以该理由拒（`--red`：34/34 钉住，其中 18 条摘掉即放行） |
| SHADOW | 21 | 形状存在但更早的一道先开口（parser / sema E0 / 生产者越界拒收 / 另一条门禁理由），运行时验证遮蔽者 |
| DEAD | 6 | 不可达：`dynamic_cast 缺源`（前一条已要求 `e->a`）、强转 4 条（`ir_conv_kind` 构造排除）、`右值提到左值的赋值`（op == NULL 的调用点吞掉失败） |
| INTERNAL | 10 | 结构守卫（缺操作数 / 缺注解 / 查不到帧槽），无源码可触发，钉守卫文本 |

| 缺陷 | 发现途径 | 归类 | 现状 |
|---|---|---|---|
| `DEF-X1-GATE-CVALMEMBER-01` 成员左值的值位置复合赋值被当成全局放行 | 给「值位置复合赋值」条款配负例 | 盲区三「gate 放行但未验证」（裁决器报 HIRFN 0） | **已修**：`g_value` 只认 NK_ID，成员左值改拒；4 条负例 |
| `DEF-HIR-CVAL-DEREF-01` `(*p += 2)`（p 是指针变量）直出 exit 21 / 旧路径 6 | 给该条款配正例 | **(a) 消费端**：C 前端 HIR 路径与直出逐字节同形同错；`hr_emit_compound_raw` 按 `a` 的 op==H_LOCAL 分支就地更新 p | **已修**（发射器小批 ①）：发射器重写为旧路径 `eval_store` 决策树镜像；配红锁时铺开 45 例矩阵，同一段手写序列再核出 `DEF-HIR-CVAL-CONST-01`（`-=` 常量双重取负）、`DEF-HIR-CVAL-PTR-01`（指针对象不缩放）；X1 生产端 `DEF-X1-CADD-TY-01`（CADD 节点 ty = 槽指针类型）同批修 |
| `DEF-X1-BASE-DTOR-01` 基类析构不被调用 | XFAIL 登记机制本身 | (b) 镜像不全 | **已修**：镜像 `l_emit_dtor` 分离形态；5 条合成正例 |
| `DEF-X1-EMPTYBASE-LAYOUT-01` 空基类占位被平铺成零字段 | 修上一个之后的残余字节差 | (b)：布局事实不同（不是 (c)） | **已修**：STRUCT 占位字段 + `ir_c_size`；5 条合成正例 |

同轮顺带核出、未修的（都不是字节恒等破口，但如实记）：

| 项 | 现象 | 性质 |
|---|---|---|
| `DEF-CPP-INT-LIT-01` > 64 位字面量 | 词法层按宿主 long long 回绕；回绕成负数时直出拒「负的字面量节点」、降级 C 轨静默算错；回绕成正数时两轨字节相同一起错（exit 7，手算 99） | **(a) 两轨同错**；`cpp_ir_gate_negative.py` H2 XFAIL 登记 |
| `DEF-LOWER-UPBASE-DEREF-01` `*this->p`（p 声明在基类） | 模式 0 降级成 `*((struct C *)this_->p)`，上转型错套在指针值上，降级 C 编不出；直出以「继承成员路径」拒 | 模式 0 降级错；两轨都拒 |
| 裸 `new D();` 语句 / `new` 作接收者 | 模式 0 降级期内部不变式违反（`l_bug`，abort）；直出以「值位置的赋值、new 等表达式种类」拒 | 模式 0 缺诊断（parser 收、降级器不认） |
| 静态数据成员无类外定义 | 直出放行并产出 `.hir`，两轨都在消费端失败（C：`undeclared identifier 'K_m'`；`--hir`：`[asm] unknown symbol &K_m`） | 直出应在源头拒 |
| `DEF-DCAST-DOUBLE-EVAL-01` dynamic_cast 右值源 | 模式 0 把源表达式写两遍 | 从严拒；模式 0 待修（T2-b 连带） |
| `DEF-HIR-RET-SRET-CALL-01` | `return <按值返回类对象的调用>` 发射器直返 a0 | **已修**（发射器小批 ②）：`H_S_RETURN` 镜像旧分支序（sret 聚合返回先于调用直返），`hr_emit_sret_ret` 增收 H_CALL 源；从严条款撤除 |

### 7.3 修后读数（同日）

机制② 首轮修后：`cpp_ir_dual` 874 → **934/0**（新增 10 条合成正例：基类析构 5、空基类布局 5，exit 全部手算）；
`cpp_ir_gate_negative` **122/0，XFAIL 1**（H2 `DEF-CPP-INT-LIT-01`）；`--holes-red` 124/0；
`hir_dual` 976/0；`x1_preflight` 513/513；`cpp_frontend_e2e` 267/0；`routeb_golden` 20/0。

### 7.3′ 发射器小批 ①② 修后读数（同日，cc.c 消费端 + X1 生产端 / 门禁同批）

- `hir_dual` 976 → **1141/0**：值位置复合赋值矩阵 39 例（`cmpd`：左值 = 寄存器常驻 / 落栈 / 形参 / 全局 / 解引用
  六种基址 × `+=`/`-=` × 小常量 / 越界常量 / 变量 rhs × 嵌套外层运算 / 作实参）+ sret 返回矩阵 16 例；
- `cpp_ir_dual` 934 → **1124/0**（合成正例 +32：值位置复合 21、sret 返回 11，exit 全部手算；从严项销 2 条；
  模块集 PIN 42/220/3856 不变）；
- `cpp_ir_gate_negative` NEG 34 → **32**（销「解引用变量指针的值位置复合赋值」「聚合返回的调用直接 return」），
  `--red` 逐条变异自证同步更新。

### 7.4 五个「发现未知」机制（用户 2026-12-20 裁决）落点

| 机制 | 落点 | 验收 |
|---|---|---|
| ① 语料覆盖矩阵 | [`cpp-coverage-matrix.md`](cpp-coverage-matrix.md) | 35 行 + 机制② 新增 10 行；未覆盖清单在 §五 |
| ② gate 判据枚举 + 负例 | [`tests/cpp_ir_gate_negative.py`](../../tests/cpp_ir_gate_negative.py) | 首轮 71 条全登记（现存 69）；变异自证 32/32；首轮抓到 4 个，发射器小批 ① 的矩阵探针（机制① ❓ 格子）再抓 4 个 |
| ③ 手搓节点扫描 | [`tools/prod_handwritten_scan.py`](../../tools/prod_handwritten_scan.py) | 每个手搓点一条镜像审核记录（`--markdown` 出表）；未审 / 陈旧即红 |
| ④ 字节恒等白名单 | [`byte-identity-contract.md`](byte-identity-contract.md) + `tests/golden/byte-identity-whitelist.yaml` + `tests/cpp_byte_identity_wl.py` | 契约改措辞；白名单现为空（尚无确认的 (c) 条目）；消费测试 `--red` 自证 |
| ⑤ 第三方 oracle 设计 | [`oracle-design.md`](oracle-design.md) | 盘点 O1–O5 + 三 oracle 交叉判定表 + 实施方案 |

### 7.5 T2-b 开工前

先清 §7.2「未修」里属于 T2-b 范围的两项（`DEF-VROOT-01`、`DEF-DCAST-DOUBLE-EVAL-01`），并给矩阵 §四′ 的
❓ 格子逐格打探针回填（**已做**：#12/#27/#28/#33 恒等入锁，#29/#31/#35 子集外——见矩阵 §四）；
模式 0 的多基三缺陷（矩阵 §四‴ #52–#54，归 (a)）先于 X1 镜像修掉；降级 C 的 test43/44/53 在 C 前端 HIR 路径上
HIRFN 全 1、逐字节恒等，T2-b 不需要动 cc.c（自举堆不在测量面，仍跑 gate_fast 复核）。发射器两缺陷
（`DEF-HIR-CVAL-DEREF-01`、`DEF-HIR-RET-SRET-CALL-01`）已随发射器小批 ①② 根修（§7.3′、§7.6），不再混 T2-b。

### 7.6 发射器小批 ①② 落地记录（2026-12-20，cc.c 消费端 + X1 生产端 / 门禁同批）

| 项 | 内容 |
|---|---|
| 消费端 ① | `hr_emit_compound_raw` 重写 = 旧路径 `eval_store(N_ASSIGN)` 的决策树镜像：捷径面（寄存器常驻的变量左值 × 非指针对象：小常量 ADDI / 其余右值求值后就地 ADD·SUB）之外一律走通用路径——读左值与 rhs 合成 `H_BIN` 交给 `hr_emit_expr`（指针缩放 / 常量池 / char 装载沿用表达式发射器），非平凡左值 = 地址恰一次（`rwcopy`）→ 存 `__cmpd` 槽 → 两侧经槽。修复 `DEF-HIR-CVAL-DEREF-01` / `DEF-HIR-CVAL-CONST-01` / `DEF-HIR-CVAL-PTR-01` + cv1 的两处字节差 |
| 消费端 ② | `H_S_RETURN` 镜像旧分支序：sret 函数的聚合返回先于「调用直接 return」；`hr_emit_sret_ret` 增收 H_CALL 源（缓冲指针临时由调用序列经跨调用区保存 / 恢复）。修复 `DEF-HIR-RET-SRET-CALL-01` |
| 生产端 | `DEF-X1-CADD-TY-01`：CADD/CSUB 节点 ty 与值类型 = 左值对象类型（此前写成 `__cmpd` 槽的指针类型）；「对象类型 == TY_PTR 即拒」的护栏撤除（`*pp += 1` 放行）；`cc/hir.h` 的 H_BIN 私有编码注释更正 |
| 门禁 | 撤「解引用变量指针的值位置复合赋值」「聚合返回的调用直接 return」两条从严条款；理由 71 → **69**（NEG 32 / SHADOW 21 / DEAD 6 / INTERNAL 10），登记同步销两条 |
| 红锁 | 探针 `tmp/x1gateneg/cmpd_probe.py`（45 例：修前 18 例不同——其中 16 例 VM exit 与旧路径不同）、`sret_probe.py`（16 例：修前 10 例调用形态字节不同）→ 钉入 `hir_dual`：cmpd 矩阵 39 例 + sret 矩阵 16 例 |

修后读数：

- `hir_dual` 976 → **1141/0**；`cpp_ir_dual` 934 → **1124/0**；`cpp_ir_gate_negative` **118/0，XFAIL 1**
  （`--red` 149/0 = 32/32 钉住；`--holes-red` 120/0）；`x1_preflight` 77 文件全走 IR、两轨不等 0；
  `cpp_frontend_e2e` 267/0；`routeb_golden` 20/0；`selfhost_build` L1 PASS；`l2_tcc` 77/53/0；
  `prod_handwritten_scan` 全审；`std_lock` 215/0（账本 227）。
- cc.c 20,409 行不变（sha16 `0f9646be6a4f87db`）；gate_fast 499 s：diffid 53 例 52/0 + 4/0 + ASan 0、
  堆 **23,188,977 = 46.1%**、锁 14/34/22、格式 6 文件；L3 固定点 PASS（29/0 × 2，stage2 ≡ stage1）。

方法记录（留给后面的发射器批次）：

- `hir_dual` 只比 `.trvo` 字节、**不跑 VM**——发射器的语义错不会自己报。给 #38 配红锁时 `-=` 一格先报字节不同，
  铺成 45 例矩阵后才看清同一段手写序列里还有两处语义错（`-=` 常量双重取负、指针对象不缩放）。
  修发射器前先用「手算 exit + 两轨字节 + VM 运行」的探针把形态矩阵铺开，再动手。
- 按形态手写指令序列的发射器会漂移：修法不是逐形态补丁，是镜像旧路径的决策树，算术交给既有表达式发射器。
- 消费端开始读节点 `ty` 的那一刻，两个生产者的类型注记必须已对齐——X1 的 CADD ty 写错在旧发射器下只表现为
  char 对象的 LB/SB 差异，新发射器下直接错编（int 对象被按 9 缩放）。
