# 不变量清单（INVARIANTS）


> **ADR-01 v2 字长修订注记（2026-12-29）**：XLEN 已由 45 trit 冻结为 **40 trit**（tryte/word 9→8、MOD 3^45→3^40、TF40→TF40 重推），冻结参数表与影响面盘点见 `docs/ADR-01-v2-trit40.md`、`docs/trit40-inventory.md`。本文中 45-trit / 9 tryte / 3^45 等表述属 trit-45 时期历史叙述，暂不改写；凡涉及现行参数处一律以 ADR-01 v2 为准。

**这份文档回答什么**：什么必须永远成立——输入 / 输出的坐标系、清零契约、越界行为、所有权归属。
架构图（`docs/arch/` 与蓝图 §二）回答「谁负责什么、阶段怎么流转、生命周期归谁」。两者是两种文档，不能互相替代：
架构图更新了，不等于不变量更新了（2026-12-10 用户裁决，起因是匿名成员初始化的坐标系错位）。
总索引：硬门禁在 `docs/hard-gates.md`，图在 `docs/arch/README.md`，模块矩阵在 `tests/matrix/README.md`
（运行器 `tests/cc_matrix.py`：每个模块的代表形态，正例 × 边界 × 错误形态 × 能力上限；穷举版在各套件）。

## 使用规则（架构治理硬规则 1）

动核心数据结构或算法的同一笔改动，必须同时交三样，缺一样不合并：

1. **架构图更新**——阶段 / 模块边界变了才改；
2. **本清单更新**——坐标系、契约、越界行为、所有权；
3. **形态矩阵扩展**——新特性涉及的语法组合形状，至少 3 个正例 + 3 个边界例；矩阵红项归零是验收条件。

条目格式：**陈述 / 证据 / 机检 / 变更条件**。没有机检的条目写明「无机检」。
登记范围：只登记「一旦破坏就静默算错」的微观契约。目标机器不变量与架构红线在蓝图 §一，不重复。

**两个更新触发器**（用户 2026-12-10 裁决）：

| 文档 | 什么时候必须更新 | 在哪 |
|---|---|---|
| 架构图 | 阶段 / 模块边界变了；流水线多了一个环节 | `docs/arch/`（文本格式：ASCII 或 Mermaid） |
| 本清单 | 每次动核心数据结构或算法 | 本页，按里程碑分节：§一–§三 M3、§四 M4、§五 M5 |

## 评审清单（三对应）

每个新特性或每批动核心结构的改动，评审时逐项核对；**缺一，该特性不算落地**：

- [ ] **图 ↔ 不变量**：图里每新增一个环节，本清单有对应条目；本清单每新增一条，图里有位置（`docs/arch/`）。
- [ ] **不变量 ↔ 代码**：每条不变量有代码位置（函数 / 表 / 校验器）和违反检测方式（锁 / 套件 / 校验器）；
      没有检测方式的在下面总表里标「待补检测」，评审时点名。
- [ ] **代码 ↔ 形态矩阵**：所属模块的矩阵（`tests/matrix/`）扩展了对应形状，至少 3 个正例 + 3 个边界例；矩阵红项为 0。
- [ ] 硬门禁（`docs/hard-gates.md`）里对应的条目状态已更新；属于 M4 / M5 的，在 `M4-pending.md` / `M5-pending.md` 销项。

## 总表：违反检测方式一览

「待补检测」= 现在没有任何东西会在它被破坏时变红。评审遇到「待补检测」的条目要点名；新条目不许以「待补检测」入库，
除非同一笔写明补检测的批次。

| 编号 | 一句话 | 违反检测方式 | 状态 |
|---|---|---|---|
| G-1 | 定长表不得静默丢条 | 逐表机检见 G-1 的表 | 已收口（形参三张 / VOLP / ALND / `.trvo` 导入形参表逐表机检齐；ALND 为 `tests/cc_alnd.py`） |
| I-1 | 清零契约 | `cc_zero_contract.py` 19 项 | 已有 |
| I-2 | 统一坐标：槽与叶子 | `cc_init_designator.py` 529 + `cc_init_matrix.py` 632 | 已有；位置决策只有一份代码（I-10） |
| I-3 | 表示契约（五种表项） | 同上；矩阵形态 C / D / E | 已有 |
| I-4 | 叶子项 / 整体项判法一致 | 形态矩阵的花括号省略 R4 组（聚合体值）、R5 组（字符串作指针叶子）；落位契约的「结构体变量作位置项」各组 | 已有 |
| I-5 | 脱糖幂等 | 落位契约 `W7 {.z=1, {.b=2, .a=1}}` 三项 | 已有 |
| I-6 | union 规则 | 落位契约 union 各组；矩阵形态 C / D / E；目标编码别名 60 项 | 已有 |
| I-7 | 越界行为 | 矩阵的错误形态 5 + 能力上限 3 + 边界例；`tests/cc_matrix.py` 的错误形态 5、能力上限 4 | 已有 |
| I-8 | 所有权与生命周期 | 间接：L3 固定点、堆探针、ASan 版编译器跑三套 | 间接；没有泄漏检查 |
| I-9 | 下一个子对象：花括号省略时的落点 | `cc_init_matrix.py` 花括号省略 168 项（旧编译器 83 红）；`tests/matrix/aggregate_init.c` elide 9 个 | 已有 |
| I-10 | 位置决策只有一份代码 | 锁 L12（调用点名单 + 能红自证）；花括号省略 R7 组（设计器与位置项混用）21 项 | 已有 |
| I-11 | char 系数组的字符串初始化两条路径同一判法 | 花括号省略 S02 组 36 项（旧编译器 20 红）；`tests/matrix/string_init.c` 9 个 | 已有 |
| I-12 | 字符串叶子初始化的诊断严格性（@reject / @limit） | `cc_trvo_param.py` B 组 8 例（旧编译器 5 红）；`init_str_check` 判据唯一 | 已有 |
| I-13 | 助记符表完整：VM 能解码的编码，ITAB 必须能编出；未命中不得静默 NOP | `tests/cc_itab_lock.py` 84 项（`--red` 98）：正向 VM⊆ITAB∪豁免∪特判 / 反向死条目四层对照 / 豁免不得陈旧 / 整数与 F 两套寄存器面 / **G 组 02a 字段核对 + H 组 F 寄存器面 + I 组 02b F 算术/比较 + J 组 02c F 访存/转换 + K 组 23 条运行时端到端** | **部分完成**：T-PACK 族 + 未知助记符硬失败 + `x1..x4` + 对账锁已落；**已收口（02a/02b/02c 共补 33 条，豁免 35→2）**：剩 PRIV 2 条永久豁免（用户态不发射）；L 组断言「VM−ITAB−特判 恰等于豁免集」 |
| I-14 | 同一条声明里声明符各自决定对象/函数，`*` 不跨逗号传染 | `tests/cc_decl_mix.py`：形态矩阵 + Python VM 实跑 + 4 例变异红自证（关识别 / 丢声明 / 不重建容器 / 不接回函数定义） | **已落地（批 3，2026-12-11）**：按 **PARTIAL** 口径——文件作用域登记原型、块作用域只计数 `declmix`，任何形态不因混写报错 |
| I-15 | 文件作用域复合字面量：静态存储期 + 匿名静态对象 + 重定位 | `tests/cc_gcl.py`：七个形态 + c-testsuite 00149/00150 VM 实跑 + 反面形态 + 跨单元 + 变异红自证 | **已落地（批 4，2026-12-11）**：**真落地**（不是 PARTIAL）；非常量成员继续诚实明拒；宿主参考列用 c23 不用 c11 |
| I-16 | F 发射原语封闭边界 = **原语 + v 包装层两层**（整数物理号 0..31 / freg 虚拟号 64..95 隔离，包装层可进原语但两层都禁进 `eval`/`load_mem` 生产面） | `tests/cc_freg_emit.py` 22、 `cc_fmem_move.py` 35、`cc_fval_domain.py` 50（含 `--red` 各 30/45/60）；机器码由 `isa.encode` 独立复算 | **已落地（B3-1/2/3b，2026-12-12）**：**架构契约演进**（封闭链路 1 层→2 层，非「为过锁改锁」）；包装层是封闭链路合法一层，但新增断言要求包装本身不进生产面 |
| I-17 | 浮点操作数不得走整数常量折叠：强度削减前按 `expr_type_adt` 判 `nm`/`vr` 浮点即切断，落通用数值路径 | `tests/cc_float_literal.py` 13（`--red` 21）：双判据存在且先于 `mul_chain_cost`、整数路径保留、5 自检+整数行为不回归 | **已落地（B3-4/U1-0，2026-12-12）**：`nm->numw` 是 45-trit 位模式，浮点当整数展开加法链即静默错编；判据走唯一类型视图 `expr_type_adt` |
| I-18 | 浮点字面量走三进制原生走位直接产 TF40 raw（无 binary64/IEEE 中间层），且字面量必须置 `LEX.FLOAT_SEEN` 让 `fsem` 语义走查覆盖「只有字面量、无类型名」的程序 | `tests/cc_float_parse.py` 14（`--red` 12）：无 binary64/浮点关键字、×3 归一化+base-10^N+3^34、16 组 Fraction oracle + 15 组端到端 VM 逐位对拍、两处 `FLOAT_SEEN=1` | **已落地（B3-4/U1-1，2026-12-12）**：binary64 路径经用户判定为架构错误已撤销；`FLOAT_SEEN` 漏置会让 `int x=1.5` 静默错编（修复前 VM exit=57/59） |
| I-19 | 同类型浮点四则经 F 后端生产面（facq→FLW→emit_farith_v→FSW→LW），freg 虚拟号 64..95 不进整数 TPOOL；复数分量子树排除 | `tests/cc_float_arith.py` 13（`--red` 13）：双操作数分派、四类发射原语、in_tpool 词边界隔离、fsem 算术放行但比较/真值仍拦、TF40 raw 独立复算+4 组逐 tryte 对拍、整数不回归 | **已落地（B3-4/U2，2026-12-12）**：裁判为 TF40 raw 精确算术（非十进制再编码）；复数分量整数载荷按类型误收曾致 exit 0，已修 |
| I-20 | 整浮转换走 FCVT 且按 ITAB funct 严格判向（f2i=FCVT.W.T funct8 向零截断=C cast；i2f=FCVT.F funct7 整数位精确）；放行全宽整数↔浮点标量（U4-a 起含窄化组合，见 I-21），指针↔浮点/比较/真值仍拒 | `tests/cc_float_convert.py` 60（`--red` 6）：fsem 转换/混合放行判据、eval_cast 与三条初始化路径接入包装层、funct 方向硬校验、帧槽专判据 float_conv_slot_seen、freg 隔离；端到端 VM 对拍（复用 U2 TF40 raw helper） | **已落地（B3-4/U3，2026-12-12）**：float_guard 负例表 XPASS 转 PASS（100/100），复数分量经 is_cx_member_node 排除、复数载体经展开入口 type_has_complex 整体跳过 FCVT（回退 U2 整数载荷，ABI 对齐留后续笔）；窄化组合见 I-21 |
| I-21 | 窄化整浮转换先 f2i 向零截断再按目标窄化（char/tbool mod 243、bool 归一、bitint 位宽符号还原、tint2 mod 3^20+sx20），复数整数载荷分量排除 | `tests/cc_float_narrow_threeway.py` 23（`--red` 2）：trirv_cc/tri-tcc/VM 三列 20 例退出码逐值一致、_BitInt 两条按 ADR-17 登记 tcc __bin_from_native 缺失豁免不藏 XFAIL、结构判据 eval_narrow_src 接 f2i；`cc_float_convert.py` U4A 组 18 例 | **已落地（B3-4/U4-a，2026-12-12）**：eval_cast 五支经 eval_narrow_src 插 f2i、float_conv_ok 删窄化无条件拒、farith_slot_walk 补 N_DECL 初值差异判据；float_guard `(char)a`/`(_Bool)a` XPASS 转 PASS；开工前置 `docs/U4-PREFLIGHT.md` §1 |
| I-22 | 嵌套 struct / 匿名 struct 内复数载体经 type_has_complex 递归识别（visited 指针集判环 + depth=16 实证兜底 + 栈上 seen[32]），整体跳过 FCVT 回退 U2 整数载荷；mx455（40 层匿名 struct）编译 < 5s 真计时 | `tests/cc_complex_nested.py` 31（`--red` 4）：21 形态 trirv_cc+VM 两列对拍、tri-tcc `_Complex is not yet supported` 按 ADR-17 豁免不藏 XFAIL、7 结构判据、mx455 真计时锁（非只看 returncode）；删 depth → TIMEOUT 真红 | **已落地（B3-4/U4-b，2026-12-12）**：一层查漏报嵌套复数 rc=2 → 递归闭合；depth 原拟 32 实测 167s 指数爆炸、订正 16（0.5s）；M4-pending DEEP-CX-ABI 销项；开工前置 `docs/U4-PREFLIGHT.md` §2+§2.5 |
| I-23 | 赋值语句整浮转换经 eval_store 接 emit_fcvt_raw（i=a f2i / a=i / a='c' i2f），fsem N_ASSIGN 判据目标节点按 g 反选（f?n->r:n->l）；只处理右值类型 adt 可靠的裸标量/算术形态，复数分量与三目/复合字面量各自语义闭环不误转；printf stdout 逐值对拍不用 return code | `tests/cc_f2i_contract.py` 16（`--red` 3）：6 结构判据（判据/三处发射/a='c'/FCVT.W.T/walker 槽）+ 10 端到端 printf 对拍（减法负值 -3/-2/0、i2f a=i/a='c'/a=65）；float_guard 9 条隐式赋值负例据实证转出 91/91 | **已落地（B4-0，2026-12-12）**：验真修正 f2i 本身正确（208 是一元负污染属 B4-c）；bug A 判据反转误报 double->double + bug B eval_store 无发射静默存 raw（vm=65/95）同笔修，缺一即拒绝或 XPASS；adt 不可靠节点（三目/复合字面量）误转回归已对比 HEAD 基线修复；账本 109、堆 41.4% |
| I-24 | 浮点关系比较（`< > <= >= == !=`）由 emit_fcmp_v 发 FEQ/FLT/FLE 到 VM tf_cmp 真语义，rd 整数 0..31 / fs fval 64..95 值域严格，`<=`→FLE(a,b) 不交换、`>=`→FLE(b,a) 交换（订正前置方案写反的方向）；比较结果落整数 return 0、walker 预留搬运槽 | `tests/cc_fcmp_emit.py` 39（`--red` 6）：13 结构判据 + 26 对抗值 printf 逐位对拍（负负序/异指数/a-b 不对称/mixed，oracle=trirv_float.f_cmp 非 double）；float_convert/float_guard 比较负例据实证转出、fval_domain 固化表 11→14 selftest 43→55 | **已落地（B4-a，2026-12-12）**：VM tf_cmp 本就正确纯发射缺口；emit_frr 硬编码 op19 不可复用；防御性判据靠 selftest 逆例转红非端到端；账本 110、堆 41.7% |
| I-25 | 浮点真值上下文（if/while/for/do/`!`/`&&`/`||`/三目）放行；条件 rel 必须复用 B4-a 的 F 比较结果（不得走整数 SLT/SUB 假绿）；裸真值当前用 `SLTU(raw!=0)`（TF40 raw=0 唯一对应 +0.0，`-0.0` 不可构造时与 `a!=0.0` 同值），FEQ 升级与搬运槽留 B4-c；switch/浮点下标永久拒绝 | `tests/cc_ftruth.py` 34（`--red` 6）：8 结构判据 + 26 对抗值 printf 对拍（负值/异指数/六比较算子条件假绿、0.0/非0/负值裸真值、`!`/`&&`/`||`/循环；oracle=trirv_float.f_cmp）；裸真值变异 e2e 不红按结构判据判红 | **已落地（B4-b，2026-12-12）**：FEQ+双 FLW 版 JAL 超 imm13（798912/798384 > 797161），实证收缩为整数 SLTU；float_guard 6 条裸真值负例据实证转出；账本 111、堆 41.7% |
| I-26 | TRV2 JAL 越窗必须有跳板（veneer-in-place）：槽距 >`TRV_TRAMPO_SLOTWIN 199290`（=imm13 797161÷4，密度保守）原位展开 `LUI t3,hi/ADDI t3,lo/JALR rd` 5 槽；LUI 槽 SYMRAW 随流重写；压缩 TRV2 即使编码期 lo==0 也预留 ADDI 槽，非压缩只有 lo!=0 时需要；JALR rd 沿用原 rd（链接=下一条）；无越界零额外代码；write_trv2 零决策（只重写不生成）；TC ±2460 近调用先行不受影响 | `tests/cc_trampo.py` 15/0（`--red` 3/3）：V1–V7 结构判据 + T1–T8 端到端（far 800096 tryte 越窗 VM=宿主 oracle、near 44851 槽零膨胀 VM=宿主）；变异（窗常量改大/TRV2 条件摘除）far 真红 `TRV2: JAL 超 imm13` near 仍编译 | **已落地（ARCH-TRAMPO，2026-12-12）**：AUIPC exec=PC+immraw*3^7 无符号不可负向故弃用；实现坑四项实录见 ARCH-TRAMPO-PREFLIGHT §2；账本 112、堆 41.7% |
| I-27 | 浮点一元负 `-a` 必须 emit_fneg_raw 翻转 TF40 符号 trit（raw±P_SIGN），禁整数 `-raw`/FSUB(0,a)；裸真值 emit_ftruth 必须 FEQ(a,+0.0)（-0.0 正确为假），搬运槽必须预留；N_UN 一元负的表达式类型必须传播操作数类型（恒 int 曾令 (int)(-a) raw 未 f2i）；fsem_init 类型判据用 expr_type_adt 非 fsem 协议值 | `tests/cc_fneg.py` 24（`--red` 3）：P1/P2 前置对拍 + S1–S6 结构 + E00–E15 端到端 16 例（-0.0 真值/比较/短路全覆盖）；变异取负恒等/fsem 摘负/真值退 SLTU 全红 | **已落地（B4-c，2026-12-12）**：imm13 由 ARCH-TRAMPO 兜底后恢复完整 FEQ；实现坑四项（双临时槽/N_UN 类型传播/fsem_init 类型判据/复数排除）账本 113 |
| I-28 | 浮点复合赋值与 `++/--`：`+= -= *= /=` 展开成 `a = a op b` 后必须走 `eval_bin` 的 F 算术与赋值通用路径；放行要求两操作数都是算术标量（C 6.5.16.2）——指针 / 数组 / 聚合体 / 函数指针作某一侧配浮点必须拒绝；`eval_store` 变量快路径的三条整数捷径在左值或右操作数是浮点标量时必须让路；浮点 `++/--` 的步长是 TF40 raw(1.0)，必须走 FADD/FSUB（禁 ADDI 1），后缀返回旧值、前缀返回新值，经地址访问的左值地址只求一次；`++/--` 的表达式类型仍是浮点；搬运槽判据必须带浮点类型条件（整数 `+=` 不得占 F 槽——会改帧布局、破坏差分恒等）；赋值通用路径整浮转换的目标是 `_Bool` 时必须取真值（禁向零截断）；`%`、`%=`、`~` 对浮点永久拒绝 | `tests/cc_fcompound.py` 116/0（`--red` 9/9）：11 结构判据 + 91 端到端 printf 对拍（四则 / 展开一致 / 非平凡左值 / 副作用只一次 / 前后置 / `-0.0` 符号 / 整型左值 × 浮点右值 / 浮点 → `_Bool`）+ 永久拒绝 14；旧编译器基线 21 绿 / 95 红 | **已落地（B4-d，2026-12-13）**：XPASS——只按运算符放行时 10 个指针 / 聚合体形态静默算错，收紧判据后入永久拒绝；不可达的字面量快路径 `_Bool` 分支删除；实现坑六项与变异自证两次订正见账本 114、堆 42.1% |
| I-29 | 先固定标签布局，再按同一坐标判距；新标记次轮占槽，编码刷新目标 | `cc_relax_fixpoint.py`、`tests/matrix/asm_layout.c`、G-ASM-FIXPOINT | DEF-RELAX-01，账本 116 |
| I-30 | 压缩 TRV2 的 veneer 即使 slot*4 低段为零，也必须保留可由实际 packed tryte 偏移重写的 ADDI 槽 | `cc_trampo.py` T6/T7/T8、M3、G-TRAMPO-LO | DEF-TRAMPO-LO-01，账本 117 |
| I-31 | 静态存储期初值按叶子目标类型求值：目标是浮点类型、或初值子树含浮点字面量时，值必须由浮点感知的常量求值得出（`s_fval` → TF40 raw；`s_ival` → 整数）；两条换算与运行期 FCVT 同算法（`tf_from_i128` 最近舍入半升 / `tf_to_i128_trunc` 向零截断、Inf→0），静态初值 = 运行期同值 = 十进制判据；一元负翻符号 trit；折叠不了与越界的必须 `cx_errorf`，不得落回整数折叠 | `tests/cc_fstatic_init.py` 138（`--red` 参考重编 + 7 变异，各过四前置）：A 浮点目标 53（逐 tryte）/ B 整数目标←浮点常量 27 / C 静态=运行期=判据 32 / D 响亮拒绝 16 / E 结构 10；基线 `4795732` 15 绿 / 123 红 | **已落地（B4.5-a，2026-12-13）**：此前 `double g=-3.0;` 得 0、`double g=3;` 得 0、`int g=(int)3.9;` 得 raw 当整数——运行期路径自 B4-0 起是对的，只有静态路径错 |
| I-32 | 整数字面量在乘加前按 45-trit 字域拒绝 | `tests/cc_int_lit.py` 28（`--red` 32）；`tests/matrix/boundary.c` | 已落地（DEF-INT-LIT-01，账本 119） |
| I-33 | 条件表达式结果类型 = 两臂整数提升后的常用算术转换 | `tests/cc_cond_type.py` 12（`--red` 16）；`tests/matrix/cond_expr.c` | 已落地（DEF-COND-TYPE-01，账本 120） |
| I-34 | 比较与逻辑运算结果类型恒为 int | `tests/cc_cmp_type.py` 14（`--red` 18）；`tests/matrix/cmp_expr.c` | 已落地（DEF-FCMP-TYPE-01，账本 121） |
| I-35 | 浮点值转 `_Bool` 非零即真 | `tests/cc_f2bool.py` 17（`--red` 21）；`tests/matrix/bool_conv.c` | 已落地（DEF-F2BOOL-CAST-01，账本 122） |
| I-36 | 聚合体左值的复合赋值必须拒绝 | `tests/cc_compound_agg.py` 19（`--red` 22）；`tests/matrix/boundary.c` | 已落地（DEF-COMPOUND-AGG-01，账本 123） |
| I-37 | 浮点契约：标量整浮转换全路径同值，保留项逐条列明 | `tests/cc_b4e_contract.py` 43（`--red` 6/6） | 已落地（B4-e，账本 124） |
| I-38 | 转换判据只有一份语义，运行期 / 常量折叠 / 静态初值三条路径同值 | `tests/cc_conv_matrix.py` 56（`--baseline` 0 XPASS）；标准锁 L13 | 已落地（M3 F1 `02c01cd` / `b5df625`） |
| I-39 | 并行期堆预算：50% 硬红线、49% 暂停带，三类数字同写 | `tests/selfhost_heap.py`（每批实测）；账本 `heap_peak_tryte` | 进行中（Wave 4；2026-12-17 S3 合流实测 21,499,596 = 42.77%） |
| I-40 | 分配悬崖：>64KB 单次请求先评估；必须整块的记录「请求 vs 最大空闲块」与首次适配失败；不依赖「刚好的空洞」 | `tools/heap_phase_probe.py`（阶段表 `maxhole` / 大请求站点表 `margin_min` / `grew_n`）；`tests/selfhost_heap.py` | 已落地（2026-12-15；无机检拦截，靠评审清单与每片必跑） |
| I-41 | guest 堆单调：brk 只增不减，先占后放的优化一律无效；降堆只在峰值前的分配请求上做（减量或改大小），与 I-40 分工 | `tests/selfhost_heap.py`（brk 高水位）；`tools/heap_phase_probe.py`（阶段表）；A1/A2 实测回滚 | 已落地（2026-12-15 用户裁决；G-BRK-MONOTONIC） |
| H-1 | typed 记录字段自洽 | —— | **已落地（A12 层 1）**：`TRV_HIR_SELFTEST=1` 9 项样本 + 实编译零误报 |
| H-2 | 定长表引用 ≤ 容量 | 同 G-1 | 部分 |
| H-3 | 标签：定义在引用前，或前向引用有显式占位 | `cc_trvo_link.py` I 组（间接） | **已落地（A13 层 2）**：标签定义唯一 + 本地 `_L` 标签引用必须已定义（外部符号跳过） |
| H-4 | `rec_text` 只生成不解析 | —— | **待补检测**（校验器源码里出现 `rec_text` 即违规，可进锁） |
| H-5 | HIR 不变量：每条记录有 kind、kind 合法、字段自洽 | —— | **已落地（A12 层 1）**：五类判据 + 报错上限 8 |
| H-6 | Pass 前后记录流合法 + 产物逐字节不变 | 差分恒等 + L3 固定点（只覆盖「插入点自身不改产物」） | 部分；Pass 校验待建 |
| H-7 | 叶子字段视图 | 同 I-1…I-11；`tests/matrix/aggregate_init.c` 31 个（含 elide 9 个）+ `string_init.c` 9 个代表形态 | 已有 |
| H-8 | 冲突访问（窄口径）：同帧同偏移、**同宽度**、一写一读（或两写）、中间无调用 / 屏障 / 标签边界 | **已机检**：`tests/cc_hir_l3.py` 21 项 + 白盒矩阵 12 例；**永不 REJECT**（只计数 + 打印线索），开关 `TRV_VERIFY_L3` 默认关 | **已落地**（报告器定位，不是门禁判据） |
| H-9 | `RecBlock` 阶段专属不变量（S0 / **S1a 函数块** / **S1b 普通块** / S2 / S3；`frame=0` 不是违规判据） | **已落地**（`A15`，2026-12-11）：五档常量 + 层 2 按阶段分流 + 块归属位 `isfn` + `HIR_STAGE_SELFTEST` 16 项（四类负例）+ 锁 F 组 11 项 + `--red` 三条阶段变异 | 实现（[`arch/hir-verify-infrastructure.md`](arch/hir-verify-infrastructure.md) §二） |
| H-10 | 变更后验证不可绕过（mutator 返回前必调唯一入口；开关只能加严） | **已落地**（`A14`，2026-12-11）：`G-M3-5a/b/c` 三条锁 = `tests/cc_hir_verify_lock.py`（A15 后 30 项 + `--red` 38 项）；层 1（A12）/层 2（A13）已实现，`unimpl=0` 由锁断言 | 实现（架构页 §三） |
| O-1 | 所有权登记完备：每个跨函数存活的堆对象 / 定长表在 `OWNERSHIP.md` 有登记行 | **已机检**（O-1a/O-1b：`cc_ownership_lock.py` 22 项；O-1c：`cc_hir_l3.py` 21 项，永不 REJECT） | 已落地（11 组对账 + 层 3 报告器） |
| S-1 | guest 侧 sanitizer 缺口：M3 / M4 不给 guest 提供通用检测能力 | 无检测（能力缺口本身）；替代 = 形态矩阵 + 定向探针 + diffid + L3 + 堆探针 | 规划（M5 前评估，见 `M5-pending.md`） |
| N-M4-1…4 | M4（2026-12-14 转 M3 F1/F4） | T7/T8/T12/浮点三列见 §四 | 已转 M3（M4 14 项之外；见 §四） |
| N-M4-5…7 | M4（W3.8 已落地） | musl 锁 / C23 矩阵 / 调试-优化锁 | **已落地（W3.8）**：见 §四 |
| N-M5-1…8 | M5 规划 | —— | **待补检测**（随特性落地） |

## 一、通用

### G-1 定长表不得静默丢条（硬规则 2）

**陈述**：任何定长表超限只有两条路——动态扩容，或硬报错（诊断 + 非零退出 + 不产出文件）。
禁止 `if (N < 上限) { 写入 }` 这种满了就不写的写法。

**已核过的表**（未做全量普查；下面只列查过的）：

| 表 | 现状 | 机检 |
|---|---|---|
| 形参三张表（`ptypes` / `params` / `padts`，原各按 32 分配） | 动态扩容（`6e9a685`） | `tests/cc_param_count.py` |
| volatile 形参表 `VOLP`（原定长 128） | 动态扩容（`6e9a685`） | 同上（`volatile_130_volp_peak`） |
| `_Alignas` 局部 static 表 `ALND`（原 256 定长） | **已修（DEF-ALND-01，2026-12-11）**：与 VOLP 同法——堆上按需翻容 + `CAPALND` + `ALND_PEAK`；超限翻倍、不静默丢条；`TRV_TABLE_DEBUG` 增 `ALND peak` | `tests/cc_alnd.py`（8/256/257/300/513 个 `_Alignas(18)` static 的 VM 实跑地址对齐 + 峰值探针；变异红自证 3 例） |
| `.trvo` 导入的形参表 | **已修（DEF-TRVO-PARAM-01，2026-12-10）**：去掉 `pi>=32` 遗留上限；记录按到达顺序先收、ENDFUNC 核对下标恰为 0..n−1（缺号/重号/越界硬报错、不留产物），按实际个数建表；PARAM 分支坏记录从 `continue` 静默丢改为硬报错，与 GLOB 分支纪律对齐 | `tests/cc_trvo_param.py` A 组（32/33/40/100 形参 + 两类坏记录；旧编译器 5 红） |
| 函数式宏形参名表 16 | 硬报错（能力上限，合规） | `tests/cc_param_count.py`（`macro_params_16_ok` / `macro_params_17_hard_error`，2026-12-10 补） |
| 初始化引擎的五处上限 | 见 I-7 | `tests/cc_init_matrix.py` |

**变更条件**：新表入表时按本条检查；存量表逐表改造，改造一笔登记一行。

### I-14 同一条声明里声明符各自决定对象/函数（DEF-DECL-MIX-01；2026-12-11 批 3）

**陈述**：C 的一条声明里每个声明符独立决定「对象还是函数」。`T *p, f(void), g(int);` 中 `p` 是 `T*`
对象、`f`/`g` 是返回 `T` 的函数——说明符的 `*` 只作用于直接带它的声明符，**不得跨逗号传染**。
函数定义 `T *p, f(void){...}` 是同一条声明的另一合法形态，必须接回常规函数路径。

**处理等级**：按用户裁决走 **PARTIAL**，不是硬拒也不是静默丢弃：
文件作用域的函数声明符登记进原型表（与单条原型同口径）；块作用域混写只计数进 `declmix`
（`TRV_VERIFY_REPORT` 可见），不登记原型、不打印诊断。任何形态**不得因「混写」本身报错**。

**判据（三条，机检）**：
1. 对象声明符先提交再登记后面的函数声明符（`top_obj_commit` → `proto_register_ftype`）；
2. 函数声明符的返回类型取自己折叠出的 `type_ret(gdi2.fty)`，不取说明符基类型
   （`*f(void)` 返回指针，不是 int）——「格式相同 ≠ 字段语义相同」的第五例；
3. 提交后 `decl_container_init` 重建五个并行数组，否则后续声明符写进已释放内存。

**违反检测**：[`tests/cc_decl_mix.py`](../tests/cc_decl_mix.py) —— 形态矩阵（对象在前/函数在中/
函数在后/结构体返回/带形参名/块作用域/函数定义）+ Python VM 实跑返回值 + 4 例变异红自证
（关掉混写识别、丢声明、不重建容器、不接回函数定义路径）。**旧编译器在这些形态上全部 REJECT**，
所以红自证不是「造出来的错」，而是真实旧行为。

**不是**（防止高估）：不做 C 的完整声明符文法（函数指针、数组函数混排等复杂形态仍走原有路径），
不做跨声明的原型一致性比较（那是 `G-M4-2`），不做块作用域原型的符号表登记。

### I-15 文件作用域复合字面量：静态存储期与匿名对象（DEF-GLOB-CL-01；2026-12-11 批 4）

**陈述**：C23 6.5.2.5p5（自 C99 起未变）规定文件作用域的复合字面量具有**静态存储期**。
`struct S *p = &(struct S){1,2};` 必须建一个匿名静态对象，`p` 的地址初值记一条指向它的重定位；
`struct S g = (struct S){1,2};` 按值折叠进目标对象自己的静态展开路，不需要匿名对象。
块作用域那套 `eval_compound` 的帧内 `sret` 缓冲在文件作用域**不可复用**（没有帧）。

**处理等级**：**真落地**，不是 PARTIAL 降级——合法 C 必须编得过且产物正确。
用户裁决：`PARTIAL` 在这里等于「放过但产物随便写」，比明拒更糟（写零 = 静默错值）。
**非常量成员仍必须诚实明拒**（`f()` / 变量），绝不能静默折叠成零。

**判据（三条，机检）**：
1. `gcl_lower_globals()` 在主流程插在 **TRVO 导入 / static 提升之后、`assign_glob_addrs()` 之前**——
   匿名对象与真全局同表布局，`reloc_resolve(0)` 才会回填实际地址，跨 `.trvo` 导出才正确；
2. 下降用动态 `NGLOB` 作上界（匿名对象的初值里还可能嵌 `&(T){...}`，下一轮继续下降）；
   类型串走 `ty_print` 驻点，不直接调 `type_to_string`（bridge 棘轮恒 0）；
3. `init_encode` 剥 `N_COMPOUND`：取 `expr_type_adt(init)` 作展开类型，交给同一条静态展开路。

**违反检测**：[`tests/cc_gcl.py`](../tests/cc_gcl.py) —— 七个形态矩阵 + c-testsuite 00149/00150
真用例（Python VM 实跑 `main` 返回值）+ 反面形态（非常量成员必须继续明拒）+ 跨单元 `.trvo`
重定位 + 变异红自证（关下降 / 丢匿名对象 / 错重定位名 / 不剥按值 CL）。

**标准口径**：目标语言按 `STD-TRV-LANG-02` 的 C23 目标集；宿主参考列用 `-std=c23 -pedantic-errors`。
`-std=c11` 会把 C23 新增写法全拒掉，不得用作合法性裁判。

**不是**（防止高估）：不做数组型复合字面量作数组初值（`int a[3] = (int[3]){1,2,3};` 在
c99/c11/c23 三档均被宿主拒绝，可不实现）；不做运行时动态初值；不做块作用域 CL 的改动。

### I-16 F 发射原语封闭边界：原语 + v 包装层两层（B3-1/2/3b；2026-12-12 架构契约演进）

**陈述**：F 后端（`cc/cc.c`）的发射原语分两层，两层都不得进入 `eval` / `eval_bin` / `load_mem` /
`store_mem` 生产面，封闭链路的终点始终是「报告器 / 自检探针」：

| 层 | 设施 | 编号空间 | 谁能调 |
|---|---|---|---|
| 一层·原语 | `emit_frr`（算术）/ `emit_flw`/`emit_fsw`（访存） | 直接收物理 freg 号 `0..31`，整数 base 寄存器 `0..31` | 仅 v 包装层 + 原语自检 |
| 二层·v 包装 | `emit_farith_v`/`emit_flw_v`/`emit_fsw_v`/`emit_fcvt_v` + `facq`/`frel`/`fin_fp`（8 槽池） | 只收 freg **虚拟号** `64..95`（`=64+物理号`）；`trv_fidx` 区间判据当场拒整数号混入 | 仅 `fval_selftest` |

整数物理号 `0..31` 与 freg 虚拟号 `64..95` 在数值上隔离：整数 5 与 f5 分别是 5 与 69，
底层硬件无需区分，但任何软件层混用立即被断言拦下——「格式相同 ≠ 字段语义相同」落成机器判据。
FCVT 本身是混合编号（`FCVT.W`: rd 整数 / rs1 freg；`FCVT.F`: rd freg / rs1 整数），按 ITAB funct 判向，逆向即拒。

**证据（契约演进，不是改数字）**：B3-3b 接入 v 包装后，B3-1/B3-2 旧锁的「精确计数断言」报警
（原语被多调了一次）。处理方式是**延长封闭链路**：允许 `emit_*_v` 包装层调用底层原语（合法的一层），
同时**新增断言要求包装层本身绝不进 `eval`/`load_mem`**。相比「把计数 4 改成 5」，这把安全区与禁区
同时外扩一层——若日后有人在 `eval` 里直接调原语或调包装，两条锁都会红。

**违反检测**：`tests/cc_freg_emit.py`（22 项 / `--red` 30）、`cc_fmem_move.py`（35/45）、
`cc_fval_domain.py`（50/60）；11 组机器码由 `isa.encode` 独立复算，不靠期望表自证。

**变更条件**：新增发射原语 / 包装层，或把任一包装接进生产调用面（须先解 D4 `float_guard`，
并与 tri-tcc/VM 列对拍，届时本条同步升级为「端到端对拍覆盖」）。

### I-17 浮点常量不得走整数常量折叠（B3-4/U1-0；2026-12-12）

**陈述**：`eval_bin` 的常量乘法强度削减（加法链展开）只对整数操作数合法。执行前必须按唯一类型视图
`expr_type_adt` 判定操作数 `nm`/`vr`，只要任一为浮点（`TY_FLOAT/DOUBLE/LDOUBLE`）就切断优化、落到
下方通用数值路径；判据必须位于 `mul_chain_cost` 之前。

**理由**：`nm->numw` 是 45-trit **位模式**。浮点常量被当整数常量展开成加法链，等于把 TF40 raw
当整数做加法——静默错编。这是「格式相同 ≠ 字段语义相同」在常量折叠面的具体化；U2 接 `emit_farith_v`
后，被切断的浮点路径才做真正的 F 算术发射。

**违反检测**：`tests/cc_float_literal.py`（13 项 / `--red` 21）：文本锁钉死双判据存在、判据先于
强度削减、走 `expr_type_adt`、整数路径保留、U1-0 边界未接 F 发射；四变异（删双判据 / 删 vr 单判 /
判据恒真 / 删整数加法链）真生效且命中对应断言，不靠「变异体编译失败」偷懒。

**变更条件**：U2 在通用路径接 `emit_farith_v` 后，本条从「文本锁」升级为「端到端对拍覆盖」，
届时锁的 `eval_bin 未接 emit_farith_v` 边界断言按**契约演进**同步（非改数字），三对应文档同步。

### I-18 浮点字面量：host/guest 同一份精确换算内核 + 舍入半升 + FLOAT_SEEN 语义走查总开关（B3-4/U1-1 起；B4.5-0′ 重写，2026-12-13）

**陈述**：C 源码的浮点字面量文本与 `strtod` 的十进制主体序列，只能经 `cc/declit.c` 这**同一份源码**
换成 TF40 raw——编译器（`cc/cc.c`）与 libc（`libc-musl/musl/strtod.c`）各自 `#include` 它，
中间不许有第二份实现，也不许任何分支绕开它（DEF-FPARSE-01，G-FLOAT-PARSE）。换算是**精确有理数**的：

- 十进制幂只以精确整数参与：limb 底 2^32 只是运算用的进制，不是二进制宿主的依赖——中间值恒 < 2^64 < 3^45，
  只用 `× / % + −` 与比较，无移位、无位运算、无浮点、无库调用，所以宿主与 45-trit 的 guest 算同一个结果；
- 全部有效数字参与，没有位数上限；归一化区间 [3^33, 3^34)；
- **舍入 = round-to-nearest 半升**（`float/float.py:239` 的 2r ≥ den），**不是 ties-to-even**。
  本条 2026-12-12 初版写的「ties-to-even/sticky」是文档错误：实现从第一天起就是半升，2026-12-13 订正；
- 窗口快速路径只是同一判据的加速：判定得了，结果必须与精确路径逐字节相同；判定不了必须落回精确路径。
  快车道不得静默给出不同的值，也不得靠丢掉误差界来「判定得了」。

禁止 binary64 位模式 / IEEE 754 / `struct.pack('<d')` 作为中间件或裁判（ADR-56 D3 精确有理数唯一裁判 +
ADR-50 零浮点锁）。同时，每处字面量解封点必须置 `LEX.FLOAT_SEEN=1`——它是 `fsem` 语义走查的总开关，
否则「只有浮点字面量、无浮点类型名」的程序会跳过整条语义检查而静默错编。

**理由**：binary64 是二进制执行层的 IEEE 表示，三进制原生架构不存在该层——初版引入该中间件被用户
判定为架构错误、全数回滚（`docs/B3-4-D4-UNBLOCK-PLAN.md` §0）。十进制仅是 C 输入文本的记数法，
不落数值中间表示进编译器内部。「同一份源码」的根据是实测：U1-1 的编译器侧与 `strtod.c` 的 libc 侧
是两份各自转写的实现，测试里的 oracle 又是它们的转写——三处同错（恰 20 位有效数字的输入小 10 倍、
100 位的 π 比 20 位的 π 差 1 ulp、大指数慢到 VM 触顶），门禁全绿。`FLOAT_SEEN` 漏置实测后果：
`int x = 1.5` 编译通过、VM exit=57/59——静默错编比响亮拒绝更糟，故列为不变式。

**违反检测**：
- `tests/cc_fparse_edge.py`（G-FLOAT-PARSE 同构锁，69 项 / `--red` 12 个变异全命中）：两处接入的是
  同一份内核、编译器侧无 binary64 与浮点、十进制幂以精确整数参与、窗口开关两版逐字节相同、
  `|E10| ≥ 13000` 必须走窗口、落回只发生在贴舍入平局的邻域、E1–E26 边界形态逐 tryte 对判据。
- `tests/declit_unit.py`（12 项 / `--red` 6 个变异全命中）：大数原语 4080 条、窗口乘法链 260 条、
  带误差界的比较 5400 条、入口 722 条；gcc 严格档与 clang ASan/UBSan 两列输出逐字节相同。
- `tests/cc_include_dotdot.py`（13 项 / `--red` 1 个变异命中）：自举编译器在 VM 沙箱里重建
  strtod 单元，与宿主产物逐字节相同（DEF-INCDOT-01）。
- 判据 `tests/_tf40_dec.py` 只做数学（Fraction 精确有理数），四套测试共用，不看任何被测实现。
- 变异一律过四前置：锚恰好一次、变异体编译成功、产物与原样逐字节不同、指定判据红。

**变更条件**：U3 实现 hex-float（C23 `0x1p3`）语义时，hex 字面量纳入内核并同步本条（2 的幂路径，
分母只含 2，舍入平局可以真的出现——届时半升规则照旧），`float_guard` 的 hex 拒绝断言按契约演进同步；
字面量若接入 `emit_farith_v` 算术路径（U2），端到端对拍覆盖随之扩展，三对应文档同步。

### I-19 同类型浮点四则走 F 后端生产面 + freg 虚拟号不进整数 TPOOL（B3-4/U2；2026-12-12）

**陈述**：`eval_bin` 在左右操作数都是浮点（`type_is_float_t(lt/rt)`）、op ∈ `+ - * /` 且表达式不含
复数分量子树时，必须经 `facq()` 取 freg 虚拟号（64..95）、`FLW` 把 TF40 raw 载入 freg、
`emit_farith_v(FADD/FSUB/FMUL/FDIV)` 精确算术、`FSW` 搬回栈槽、`LW` 回 `TPOOL[d0]`。
freg 虚拟号在 `in_tpool` 入口显式排除，绝不当整数临时；比较 / 真值 / 整浮转换 / 复数分量仍拦（U3/U4）。

**理由**：U1-1 后浮点字面量以 raw 落整数栈槽，同类型四则若落整数 `emit_rr` 就是把 45-trit 位模式
当整数算。`__real__`/`__imag__` 分量是「类型视图 double、存储为整数载荷」的既有 ABI，按类型误收
致复数正例 `(int)(__real__ c*10+__imag__ c)` 从 46 塌成 0（实测真回归）；`expr_has_cx_part`
整棵子树排除后恢复。裁判必须是 **TF40 raw 精确算术**，不是「精确十进制结果再编码」——
1.5=3/2 在三进制无限，字面量已舍入，二者差 1 ulp（与 U1-2 ADR-17 同类表示层差异）。

**违反检测**：`tests/cc_float_arith.py`（13 项 / `--red` 13）：eval_bin 双操作数分派、
`emit_farith_v`/`facq`/FLW/FSW、`in_tpool` 词边界隔离、fsem 算术放行但比较/真值仍拦、
独立 Fraction→TF40 raw 复算、4 组端到端逐 tryte 对拍、整数侧不回归；F 地基四锁契约演进后
仍钉死「裸原语不进 eval_bin」。

### I-20 整浮转换走 FCVT 严格判向 + 窄化/比较留 U4（B3-4/U3；2026-12-12）

**陈述**：整浮标量转换必须经 `emit_fcvt_raw` 包装层按 ITAB funct 严格判向——f2i 走
`FCVT.W.T`（funct 8，`tf_to_i128_trunc` 向零截断 = C cast 语义，不是 funct 5 `llround`），
i2f 走 `FCVT.F`（funct 7，整数位精确）；两个方向的结果都落整数寄存器（浮点值 = TF40 raw），
维持 U2 的 TPOOL 不变量。放行面只到**全宽整数 ↔ 浮点标量**：`N_CAST` 显式强转、标量初始化
（`int a=1.0` / `double d=i`）、聚合/数组初始化、复合字面量、一侧 float 一侧 int 的四则混合。
窄化整数目标（char/_Bool/__tbool/__tint2/_BitInt）是「转换+窄化」组合——U4-a 起经
`eval_narrow_src` helper 在五支窄化运算前插 f2i（向零截断）后放行（见 I-21）；指针↔浮点、
比较、真值、一元负、复合赋值、实参、返回、函数指针实参仍留 U4-b/c。

**理由**：U3 之前 `float_conv` 一律拒，放行后在三处曾踩真回归：① 声明初始化 `int a=1.0`
走 N_NUM 快路径把 TF40 raw 当整数装变量（VM exit 119）；② 变量初始化 `double d=i` 走通用
路径未接 i2f（exit 0）；③ 复数 `__real__ z` 初始化标量时类型视图丢失，被当普通 i2f 触发
FCVT（`internal: F conversion without raw-move slot`）——分量经 `is_cx_member_node` 纯结构判据
排除；载体在展开入口经 `type_has_complex()` 一次性识别，整体跳过 U3 转换、回退 U2 整数载荷
（收缩令：U3 不碰复数，ABI 对齐留后续笔；不在叶子按 st.adt 逐个判——叶子已是标量 double；
判据只查一层不递归——匿名 struct 40 层嵌套的 anon_adt 成环会让递归版卡死，一层版恢复）。
三条初始化快路径（N_INITLIST / N_NUM / 通用）逐一接入后才全形态正确。

**违反检测**：`tests/cc_float_convert.py`（60 项 / `--red` 6）：fsem 放行判据、
eval_cast 与三条初始化路径接入包装层、funct 方向硬校验、帧槽专判据 `float_conv_slot_seen`、
freg 隔离，加端到端 VM 对拍（复用 U2 的 TF40 raw helper，D3 精确有理数口径）。
`float_guard` 负例表 XPASS 转 PASS 后 100/100；复数 10/0、U2 13/0 不回归。

### I-21 窄化整浮转换先 f2i 再按目标窄化（B3-4/U4-a；2026-12-12）

**陈述**：浮点标量 → 窄化整数目标（char/_Bool/__tbool/__tint2/_BitInt）的转换，
必须先把 TF40 raw 经 `FCVT.W.T` 向零截断成全宽整数（I-20 同方向判据），再按目标类型窄化：
char/__tbool `mod 243`（signed REM ≡ mod+sx5）、_Bool 归一 0/1、`_BitInt(n)` 按位宽符号还原、
`__tint2` `mod 3^20 + sx20`。窄化整数源 → 浮点走 i2f。eval_cast 五支窄化分支原先在 U3
FCVT 判据之前就 return（把 raw 当整数直接取模），U4-a 起统一经 `eval_narrow_src` helper
插 f2i 前置——复数整数载荷分量（`__real__/__imag__`）在 helper 内排除。

**理由**：U3 收缩令把窄化留 U4 是主动保底（eval_cast 窄化分支先 return 无法承载 FCVT），
不是遗漏。开工前置 `docs/U4-PREFLIGHT.md` §1 画出五支返回时机图后才动手，避免 U3 式
"三条初始化路径逐一补、按下葫芦浮起瓢"。`__tbool b=a` 变量初值曾因 farith_slot_walk 只认
N_CAST/N_NUM、不认裸 N_VAR 初值而写出帧外（`internal: F conversion without raw-move slot`），
补 N_DECL 初值浮点差异判据后闭合（宁可多占帧不漏判）。

**违反检测**：`tests/cc_float_narrow_threeway.py`（23 项 / `--red` 2）：trirv_cc／
tri-tcc／VM 三列 20 例退出码逐值一致，`_BitInt` 两条按 ADR-17 登记 tri-tcc
`__bin_from_native` 缺失豁免（不藏 XFAIL）；`cc_float_convert.py` U4A 组 18 例 +
f2i 前置结构判据；`float_guard` `(char)a`/`(_Bool)a` XPASS 转 PASS（100/100）。

### I-22 嵌套复数载体 ABI 对齐 + 环检测（B3-4/U4-b；2026-12-12）

**陈述**：嵌套 struct / 匿名 struct 内的复数载体（`struct O{struct I{double _Complex z;} i;}`、
`struct { struct { double _Complex z; } a; }`，含复数数组、union 内复数、传参/拷贝/写回）
必须和直接成员一样，经 `type_has_complex` 递归识别后整体跳过 U3 FCVT、回退 U2 整数载荷
搬运——`__real__/__imag__` 分量退出码 = re+im+整数。判据用 visited 指针集判环（intern
驻留、指针即身份，环命中只停该分支）+ 深度上限 16 兜底 + 栈上 `seen[32]`（不进堆峰值）；
复数命中优先于环判（先验真）。

**理由**：U3 一层查在叶子 adt 上是标量 double、看不到复数来源，嵌套载体漏报 → 叶子走
FCVT 又无 raw-move 槽 → `internal: F conversion without raw-move slot`（rc=2）。开工前置
`docs/U4-PREFLIGHT.md` §2 先验环成因（anon_adt 自引用）；实现期 §2.5 又实测订正 depth
32→16——32 让 mx455（40 层同构匿名 struct）指数爆炸 167s（每层新分配 Type 指针使
指针判环失效），16 覆盖 ≤4 层嵌套复数留 4× 余量、mx455 回 0.5s。性能锁从只看
returncode 的假绿改为真计时 `<5s`（删 depth → TIMEOUT>12s 真红）。将来 >16 层须换
结构指纹判环，不再简单调 depth。tri-tcc `_Complex is not yet supported` 按 ADR-17
登记豁免（有实证不藏 XFAIL）。

**违反检测**：`tests/cc_complex_nested.py`（31 项 / `--red` 4）：21 形态 trirv_cc+VM
两列对拍、7 结构判据（递归辅助/visited/深度上限/栈上seen/递归成员/包装层/跳过FCVT入口）、
tri-tcc 豁免实证、mx455 真计时 `<5s`；删 depth 上限或递归成员判据 → `--red` 真红。
M4-pending DEEP-CX-ABI 销项；复数 10/0、type_matrix 57/0 不回归。

### I-23 赋值语句整浮转换：判据 + 发射同笔修（B4-0；2026-12-12）

**陈述**：赋值语句 `i = a`（浮点源 → 整数目标）、`a = i` / `a = 'c'`（整数源 → 浮点目标）必须经
`emit_fcvt_raw` 真实转换后存值，不得静默把 TF40 raw 当整数存，也不得被误判为 `double -> double`
拒绝。两个 bug 必须同笔修：只修判据则放行后静默错编（XPASS 死罪），只修发射则仍编译拒绝。

**验真修正**（`docs/B4-FCMP-PREFLIGHT.md` §0.2b，推翻裁决书末行归因）：VM 的
`tf_to_i128_trunc` 符号位显式取反（`p.s ? -x : x`），f2i 截断本身正确；声明初始化路径
`gen_init_at` 早已接 `emit_fcvt_raw`（实测 `1.0-4.9` → -3 正确）。所谓「f2i 负数 → 208」是关掉
全部 guard 后一元负裸发射成整数 SUB 的静默错编污染（属 B4-c 范围），不是 f2i 缺陷。

**证据**（两个真 bug）：
- bug A（诊断层）：`fsem` N_ASSIGN 判据 `float_conv_ok(..., f?n->l:n->r, ...)` 用左操作数（目标）
  选目标节点，f=0 时 from/to 都选中 `n->r`（浮点），`i=a` 误报 `double -> double`。修为
  `f?n->r:n->l`，与 N_IF 三目的互补写法一致。
- bug B（代码生成层）：`eval_store` 变量快路径裸 `ADDI` 直拷 raw、通用路径存前无转换。三处接
  `emit_fcvt_raw`：变量快路径对类型不匹配跳过、通用路径对 rsafe 右值接 FCVT、N_NUM 快路径对
  字符常量/整数字面量赋浮点接 i2f（`a='c'` 曾 vm=0，已修得 99）；`farith_slot_walk` 补
  N_ASSIGN 整浮差异预留搬运槽（漏判则帧外写）。

**机检**：`tests/cc_f2i_contract.py` 16/0（`--red` 3/3）：6 结构判据 + 10 端到端
**printf stdout 逐值对拍**（不用 return code 避 `exit=a0&0xFF` 截断假象）。负值用减法
`1.0-4.9` 构造以隔离 f2i，避开 B4-c 一元负；字面量 `-3.9` 形态留 B4-c。
右值 adt 不可靠形态（三目 `cond?a:b`、复合字面量 `(double){a}`、`__real__ z` 复数分量）经
rsafe 白名单排除——曾误转回归 va_arg/compound/cx_writeback 三正例，已对比 HEAD 基线修复。
float_guard 9 条隐式赋值负例据实证转出（91/91），端到端对拍由本锁承担。账本 109、堆 41.4%。

### I-24 浮点关系比较发射：值域严格 + 方向订正（B4-a；2026-12-12）

**陈述**：浮点关系比较 `< > <= >= == !=` 必须由 `emit_fcmp_v` 发射 FEQ/FLT/FLE 到 VM `tf_cmp` 真语义比较，不得对 TF40 raw 做整数 `SLT/SUB`——后者在负值/跨指数下序颠倒，小正数「通过」是假绿。比较结果 0/1 落整数寄存器（`fsem` 返回 0 而非 1），`<=`/`>=` 方向以 VM「第一操作数 op 第二操作数」为准。

**验真订正**（`docs/B4-FCMP-PREFLIGHT.md` §2.1）：前置方案原稿把 `<=` 写成「FLE 交换」、`>=` 写成「FLE 不交换」，方向反了；不对称值 `-3<=-2`（真）/`-2<=-3`（假）可证伪。正确映射：`<`→FLT(a,b)、`>`→FLT(b,a) 交换、`<=`→FLE(a,b) 不交换、`>=`→FLE(b,a) 交换、`==`→FEQ、`!=`→FEQ+SLTIU 取反。另验真 `emit_frr` 硬编码 `d->op==19` 不可复用，新包装器按 ITAB 直接 `rec_pack`（与 `emit_fcvt_v` 同构）。

**机检**：`tests/cc_fcmp_emit.py` 39/0（`--red` 6/6）：13 结构判据（op 白名单 FEQ/FLT/FLE 且 op=21 f2=1 排 `.S` 档、rd 整数/fs fval 值域、isa 固化 3 例、生产面封闭）+ 26 对抗值 **printf stdout 逐位对拍**（负负序、异指数 1e-10 双向、a/b 不对称钉死交换方向、mixed int<float；oracle 用 `trirv_float.f_cmp` 非 double；负字面量属 B4-c 故用减法构造）。变异自证中防御性判据（rd 域、op 白名单、固化值）靠 selftest 逆例转红而非端到端——生产面传入的 rd/fs 本就合法，端到端不会红，这是正确的判据口径。
契约演进有实证：`float_convert` 比较负例 1 条、`float_guard` 比较负例 7 条据实测转出；`fval_domain` 固化表 11→14 条（加 C 组独立 `isa.encode` 复算）、selftest 43→55（+12 = C 组 3×2 + 逆例 6）。账本 110、堆 41.7%。

### I-25 浮点真值上下文：条件假绿修复 + imm13 约束下的等价口径（B4-b；2026-12-12）

**陈述**：浮点真值上下文（`if(a)`/`while(a)`/`for`/`do`/`!a`/`a&&b`/`a||b`/`a?x:y`）必须真实放行；条件比较若仍走整数 `SLT/SUB`，负值 raw 序颠倒会把假写成真、把真写成假——这是比拦截更危险的编译期假绿。本笔条件 rel 复用 `eval(c)` 的 `emit_fcmp_v` 结果（0/1）后按极性分支，裸真值用 `SLTU(raw!=0)`。

**实证订正**（`docs/B4-FCMP-PREFLIGHT.md` §2.2/§2.4）：开工测得 `if(1.0-4.0 < 1.0-3.0)`（-3<-2 应为真）vm=0，根因是 `gen_brfalse`/`gen_brtrue` 的 rel 分支未接 B4-a 比较。原拟 FEQ+双 FLW 的 `emit_ftruth` 令 `arena_strdup→strlen` 的 JAL 距离达 798912（插桩）/798384（生产）tryte，超 imm13 上限 797161；HEAD 编译器+HEAD 源码 200875 指令可编、HEAD 编译器+B4-b 源码即超窗，排除编译器版本因素。TF40 raw=0 唯一对应 +0.0 且 `-0.0` 当前不可构造，故 `SLTU(raw!=0)` 与 `(a!=0.0)` 同值；FEQ 与搬运槽留 B4-c 与 `-0.0` 同笔升级，不能靠改数字过锁。

**机检**：`tests/cc_ftruth.py` 34/0（`--red` 6/6）：8 结构判据（两组条件 rel 复用 eval 比较、fsem 三处放行、裸真值 BEQ/BNE、`emit_ftruth` 整数 SLTU 不占 freg、switch/下标永久拒）+ 26 对抗值 **printf stdout 逐值对拍**（负值/异指数/六比较算子条件假绿、0.0/非0/负值裸真值、`!`/`&&`/`||`/三目/while/for/do；oracle=`trirv_float.f_cmp`，负字面量属 B4-c 故用减法构造）。变异 6/6 命中：rel 两组与 fsem 放行 e2e 真红，裸真值两组 e2e_red=0 是语义等价实证，按结构判据判红。契约演进有实证：`float_guard` 6 条裸真值负例、`float_convert` truth reject 据实测转出。账本 111、堆 41.7%。

### I-26 TRV2 JAL 长跳转跳板：veneer-in-place（ARCH-TRAMPO；2026-12-12）

**陈述**：imm13 越界是 TRV2 后端架构瓶颈，不是任何单一功能笔的困境——TRV2 有 JAL+imm13 而无 trampoline 是后端缺失基础设施。JAL 目标槽距越出 `TRV_TRAMPO_SLOTWIN`（797161÷4=199290，密度保守：4×199290=796160 确定装得下）必须在汇编层原位展开跳板，**不得**用整数口径绕过任何浮点语义，也**不得**改 eval/emit_* 调用面。

**验真订正**（`docs/ARCH-TRAMPO-PREFLIGHT.md`）：裁决书原案 "AUIPC+JALR" 不可行——AUIPC 的 exec 语义是 `rd = PC + immraw*3^7`（vm/c/vm.c:1939），无符号、2187-tryte 粒度、不可负向；跳目标常在调用点前方且几乎不在 2187 边界。改 LUI/ADDI 绝对装载 + JALR（op=6，VM packed 流制严格命中指令起点）。`JALR ra` 链接=JALR 下一条 = 原单槽 JAL ra 返回地址（Python VM 逐条实验 + 端到端 printf 对拍双重实证）；t3=28 是 caller-clobbered，调用点活跃临时在 JAL 前已压 CSAVE 槽。

**实现坑实录**（全部实证修复，防复发）：① 编码轮前向引用 lt=-1 需 prev_label fallback（rec_label_slot 原只在 RELAX_MODE 下回退）；② SYMRAW 表复位必须在每轮外层开头——放外层循环外会跨轮累积陈旧记录把正确 LUI 覆盖回旧值；③ write_trv2 的 off[] 已是 tryte 偏移，`*4` 多乘使跳板落点偏 4 tryte、跳过 FP 建立指令（栈溢出 exit=135 实证）；④ 计数轮前向标签 lt=-1 使 _start 的 JAL main 永不标记（漏标→main 头部指令被踩烂），JAL 块计数轮补 prev fallback。

**机检**：`tests/cc_trampo.py` 15/0（`--red` 3/3）：V1–V7 结构判据（含压缩零低段槽预留与 SYMRAW 刷新）+ T1–T8 端到端（far 20 万语句 JAL≈800096 tryte 强制越界编译成功且 VM stdout=宿主 gcc 现跑 oracle；near 4 万语句窗内指令数 44851 不变零膨胀且 VM=宿主）。变异自证：窗常量改大 / TRV2 条件摘除 → far 真红 `TRV2: JAL 超 imm13` 而 near 仍编译——红的是「跳板被删后越界恢复报错」，不是编译失败吞红。账本 112、堆 41.7%。

### I-27 浮点一元负与 FEQ 真值：符号 trit 翻转口径（B4-c；2026-12-12）

**陈述**：TF40 的取负是翻转符号 trit（raw±P_SIGN），不是整数取负；裸真值是 FEQ(a,+0.0) 取反而不是整数 SLTU（-0.0 必须为假）；一元负的表达式类型必须传播操作数类型，否则下游 (int) cast 的 f2i 判据失效。

**实证**（`docs/B4-FCMP-PREFLIGHT.md` §2.3/§2.4）：FSUB(0,a) 把 +0 变 +0 得不到 -0——TF40 raw=s·3^44+rest，精确取负只有符号 trit 翻转一条路。-0.0 唯一 raw=P_SIGN=984770902183611232881（float.py 实证）。

**实现坑四项**（全部实证修复）：① emit_fneg_raw 单临时槽被 load_imm128 多段装载自覆写（BGEU 读空槽）→ P_SIGN 与结果分槽；② expr_type_calc 的 N_UN 恒返 int → (int)(-a) 的 eval_cast 判 ef=0 走整→整直通、raw 未 f2i（t04 输出 raw 实证）→ 一元负传播操作数浮点类型；③ fsem_init 的 ef 用 fsem 放行协议值（浮点放行恒 0）→ double b=-a 被误判 i2f（L2 double->double 实证）→ 类型判据改 expr_type_adt；④ gen_brfalse/brtrue 裸真值未排复数分量 → 复数正例 F truth without raw-move slot 帧外写 → expr_has_cx_part 排除与 fsem 同口径。

**机检**：`tests/cc_fneg.py` 24/0（`--red` 3/3）：P1 符号翻转对拍（±0/±Inf 与 FloatFormat.decompose 逐位）+ P2 ZERO_NEG 唯一性 + S1–S6 结构判据 + E00–E15 端到端 16 例 printf stdout 对拍（oracle=宿主 gcc/trirv_float）；变异取负恒等（e2e 5 红）/fsem 双通道摘负（16 红）/真值退回 SLTU（8 红）全命中。ftruth 主锁同笔升级 FEQ 口径 34/0 `--red` 6/6。float_guard 一元负 2 条负例据实证转出 76/76。账本 113、堆 41.8%。


### I-29 汇编定点与同坐标判距（DEF-RELAX-01）

**陈述**：① 计数轮只数布局，文本行记法共用 `asm_txt_count`。② `labels_settled` 比较标签数与各标签位置，不能只比总槽数。③ `rlx_decide_pass` 在布局定点后运行，当前行按打标前的占槽量推进。④ 已标记分支固定反条件短跳跨两槽，随后 JAL；分支和跳板均按当前标签表刷新目标。⑤ 内外层到上限仍不收敛或编码与计数总槽数不一致，必须拒绝，不交付未定点产物。

**理由及违反检测**：前向函数取址从 7 槽预占回缩后，混用两轮坐标可使短跳误标、目标陈旧。独立程序区分 `TRV2: JAL 越界` 错拒与程序内静默错跳；按引用数、方向、跨引用分支、长循环和槽数增量检验。见[代码位置与形态矩阵](arch/asm-fixpoint.md)、[G-ASM-FIXPOINT](hard-gates.md)和[平台宪章 §4.2](TRIRV-PLATFORM-AND-BOOTSTRAP.md)。总槽数相等不是每个目标正确的充分条件。

### I-30 压缩 TRV2 跳板低段必须可重写（DEF-TRAMPO-LO-01）

**陈述**：veneer 固定占 5 个槽。非压缩 TRV2 的流偏移为 `slot*4`，编码时低段为零即可省 ADDI；压缩 TRV2 的实际 `off[slot]` 可能不是 `slot*4`。因此只要 `TRV_COMPACT` 开启，即便编码期 `slot*4 % 2187 == 0`，仍须在低段位置编码 `ADDI t3,t3,0`，给 `write_trv2` 留出一个不改变槽数的重写位置。发射阶段按 `off[target_slot]` 更新 LUI 高段与 ADDI 低段；不得因需写回而重排流或改变 `TRV_TRAMPO_SLOTS`。

**实测反例**：2187 个依次布置的远调用目标，每个目标固定 5 槽、返回值互异；函数体之前放未调用填充函数以使目标越过 veneer 窗口。T6 通过 `TRV_MAP` 对齐实际标签表，断言恰有一个目标 slot 为 2187 的倍数，且 packed `off[slot] % 2187 != 0`；本次命中 `lo_t1548`，slot 225261，实际 tryte 698857（余 1204）。独立宿主 oracle 输出 2751246；省槽变异的压缩镜像 VM 退出码虽为 0，但 stdout 为空；非压缩控制输出 2751246。此证据说明“程序正常 halt”不等于控制流语义正确。

**机检**：`tests/cc_trampo.py` 15/0（`--red` 3/3）；T6 锁定地址错位前置，T7 压缩 VM 与宿主逐值对拍，T8 非压缩控制组；M3 逐项核对唯一变异锚、变异编译成功、变异编译器及 `.trv` 均与原样不同、指定语义断言红，并确认非压缩控制仍绿。V6/V7 分别锁定压缩零低段仍留槽及 SYMRAW 低段重写；差分恒等 48/48 + 4/4、ASan/UBSan 0、L3/hermetic 固定点 PASS、堆 42.3%；fast 212/212 PASS、0 FAIL/XFAIL/XPASS/TIMEOUT（1022.6 秒）。

**范围**：只修既有 veneer 与 `TRV_COMPACT=1` 的地址写回交互。不改 ISA、寻址单位、槽窗、近调用压缩或非压缩低段省槽规则。`TRV_MAP=1` 继续兼容旧的 debug 路径；本锁把专属文件名传给 `TRV_MAP`，标签图直接写入进程专属项目 scratch，不产生共享临时文件。
### I-31 静态浮点初值：按叶子目标类型求值，与运行期 FCVT 同算法（B4.5-a；2026-12-13）

**陈述**：
1. `init_encode` 对每个标量叶子按目标类型分派。若根对象含 P5 `_Complex`（含嵌套、数组、union），整个初始化树沿用 U4-b 整数载荷路径，和运行期 `gen_init_at` 的 `type_has_complex` / `IN_CX_INIT` 同源；复数的 `__real__` / `__imag__` 类型视图是 double、载荷仍是整数。此例外优先于浮点分派，包含同级浮点叶子。其他对象中，目标是浮点类型或初值子树里有浮点字面量时，值必须由浮点感知常量求值得出：`s_fval`（值 = TF40 raw）或 `s_ival`（值 = 整数）。其余初值走原路径，产物不变。
2. 编译期的两条换算与 `float/float.h` 的运行期实现逐位同算法：整数 → TF40 同 `tf_from_i128`
   （e ≤ 33 精确，否则除法取尾数、`2r ≥ 除数` 进位），TF40 → 整数同 `tf_to_i128_trunc`（向零截断，Inf / NaN → 0）。
   同一个常量写进静态对象和在运行期转换，结果逐位相同。
3. 一元负是翻转符号 trit（同 I-27），`-0.0` 与下溢的负零保号。
4. `_Bool` ← 浮点常量按 C 6.3.1.2：值 ≠ 0 即 1。
5. 折叠不了的——浮点算术 / 比较 / 调用、含浮点字面量的整数算术组合（`3*(int)2.0`）、浮点 constexpr 对象作初值——
   和有限值越出 45-trit 有符号范围的浮点 → 整数，必须经 `cx_errorf` 响亮拒绝，不得落回 `s_static` 的整数折叠。

**理由**：TF40 raw 是「符号 trit + 阶码 + 尾数」的 45-trit 字，不是数值。运行期路径（`gen_init_at` →
`emit_fcvt_raw` → VM 的 FCVT）自 B4-0 起是对的；静态路径没有浮点概念，把 raw 当整数：`double g=-3.0;` 得 0、
`double g=3;` 得 0、`double g=-1e-14131;` 丢负号、`double g=1.0-4.0;` 得垃圾、`int g=(int)3.9;` 得
492401016461391971905。只有正的浮点字面量碰巧对。编译期换算不复现越界的回绕值：那是 C 的未定义行为，
运行期给的 `1137061880347498661358` 没有语义可对齐，拒绝才是对的。

**实现坑（全部由锁或扫掠抓出）**：
- 条件表达式的类型恒报 `int`（`expr_type_calc` 没有 `N_IF` 分支，DEF-COND-TYPE-01）。求值器按节点类型分派时，
  `1 ? 2.5 : 9.0` 走了整数分支，2.5 被截成 2——三目必须按结构取选中的一臂再换算。
- 锁的读数模板用 `k`、`rp` 做循环变量，被测对象里恰有 `k=5`：读到的是循环变量。模板变量加前缀。
- `1e14086` 在 TF40 里是有限值（数量级 14087 < 14100），上溢要 `1e14100`——期望值取自判据的锁，在值域顶上也要自证。
- P5 `_Complex` 的静态初值不能只看展开后的 `double` 叶子：`complex_bin_into` 仍对整数载荷做 ADD/SUB，运行期初始化入口用 `type_has_complex` / `IN_CX_INIT` 保持此 ABI。静态入口也必须把该上下文传过整个递归，否则文件作用域 `_Complex double a={1,2}` 被写成 TF40，与复数运算不匹配。

**边界（登记，不在本条）**：
- DEF-COND-TYPE-01：两臂同为浮点的静态初值已按结构处理；混合类型三目（`1 ? 2.5 : 3`、`int g=1 ? 2.5 : 9;`）
  语义层现在就拒；运行期 `double g=c ? x : y;` 静默错编。独立缺陷子批。
- DEF-F2BOOL-CAST-01：`_Bool` ← 浮点的运行期一半还是「截断后非零」（`(_Bool)0.5` 得 0）。本条的静态 / 运行期
  对拍因此不含 `_Bool`，那一项归 B4.5-c 的锁。
- 浮点常量表达式的编译期折叠（`1.0/3.0`、`1.0-4.0`）归 N-M4-1。落地之前 `3.0/1`、`3.0*1` 这类碰巧算对的
  恒等式也从「编过」变成「拒绝」。
- 诊断没有行号（AST 节点不带行号，静态初值的既有诊断同样如此），带对象名与数据偏移。

**违反检测**：`tests/cc_fstatic_init.py` 142 项（`--red` 参考重编 + 7 个变异全命中）。期望值不取自任何被测实现：
浮点字面量用 `tests/_tf40_dec.py` 的 `judge()`，整数 → TF40 用 `exact_round(n, 1)`，TF40 → 整数用 `value_of` 截断。
C 段把静态初值、运行期同值、判据三者两两对拍；A52–A55 另锁 P5 复数直接 / 嵌套 / 提升 static，以及含复数聚合体的同级 double 静态与自动载荷一致。
锁外扫掠 396 个形态（6 种目标 × 66 种初值，基线与修后逐形态对拍）：两边都接受的 310 个全部等于判据，修后新拒的 68 个全属「折叠不了 / 越界」，新收 0。
相关门禁：`cc_float_guard.py` 71/71，`cc_compound_lvalue.py` 27/0，`cc_matrix.py` 109/0；模块矩阵的 P5 读数选择与 Clang 数值语义相等的整值组件，含复数聚合体同级 double 的既有 raw 载荷边界由专锁覆盖。


### I-32 整数字面量范围检查：乘加前按 45-trit 字域拒绝（DEF-INT-LIT-01；2026-12-13）

**陈述**：
1. 词法器对十进制、八进制、十六进制、二进制及带数字分隔符的整数字面量，必须在每次 `value * base + digit` 前检查结果是否超过字域上界 3^45-1（45 trit 全 2）；不得先累加再看回绕。C 源里的进制前缀与十进制数字只是**拼写**，判据是目标 trit 数。
2. 第一个越界值是 3^45（46 trit）。平台的第二原生进制为十二进制：12^19 在字域内，12^20 已越过 3^45。宿主容器不能代替目标字域——unsigned __int128 只容纳到 3^80，3^81 起回绕，因此预检在 host 与 guest 两条路径都不可省。
3. 一旦某位越界，标记保持到 token 结束；后续数字不得再次更新累计值而绕过拒绝。host 侧保留最终比较作防御，并须同时检查溢出标记。

**违反检测**：`tests/cc_int_lit.py` 28/0（3^44 与 12^19 按 Python 任意精度余数判据运行、3^45-1 上界可编译、数字分隔符拼写、3^45 / 12^20 / 3^81 / 3^128 / 82 trit 十进制拼写 / 三种进制拼写共 8 组越界拒绝）；`--red` 32/0（唯一变异移除预乘守卫：合法 3^44 逐字节/逐值不变，82 trit 拼写恢复泄漏并可运行）；`tests/matrix/boundary.c` 有 1 个 46-trit `@reject`，模块矩阵 111/0。基线红锁 10/24：≥81 trit 的十进制文本与超宽十六/八进制被宿主编译器回绕后静默接受并产出镜像。

**变更条件**：改词法数值累加、基数切换、数字分隔符扫描或字域定义时，复跑本锁、变异、boundary 矩阵、host/guest 差分与 L3；不得以宿主整数宽度或十进制/二进制位数代替 trit 判据。

### I-33 条件表达式结果类型：两臂整数提升后的常用算术转换（DEF-COND-TYPE-01；2026-12-13）

**陈述**：
1. `expr_type_calc` 的 `N_IF` 结果类型由两臂决定，不得恒为 int：两臂先按 C23 6.3.1.1 做整数提升（bool / char 系 / short / enum → int），数组先退化为指向首元素的指针；任一侧指针则取该指针类型；任一侧是 P5 复数载体则保留复数类型；其余按常用算术转换（`type_usual_arith`）。两臂同为结构体时取该结构体类型。
2. 该类型会被 `_Generic` 关联、混合算术的整浮换算与调用方转换判据读取；错误类型会让 `_Generic(c?x:y, double:…)` 读错支，并让 `(c?a:b)+1.0` 对 TF40 raw 做 i2f。
3. 运行期声明初始化 / 赋值 / return 三处对 `N_IF` 右值本就在 `rsafe` 白名单外、不做整浮换算（既有闭环，不由本条改变）；本条修复的是类型视图与算术上下文。

**违反检测**：`tests/cc_cond_type.py` 12/0；`--red` 16/0（变异把 N_IF 分支退回恒 int：G1 读 2、V3 值被改坏）。基线红锁 6/12：G1–G5 五类关联读 int、V3 算术上下文错值；G6 与 V1/V2/V4/V5/V6 作回归。`tests/matrix/cond_expr.c` 3 正例 + 3 边界，模块矩阵 117/0。自举 L3 见账本 120。

**变更条件**：改 `expr_type_calc`、整数提升、指针/数组退化或常用算术转换时，复跑本锁、变异、cond_expr 矩阵、L3 与差分恒等；差分若出现预期内的三目产物变化，须先分离归因再决定基线处理。

### I-34 比较与逻辑运算结果类型恒为 int（DEF-FCMP-TYPE-01；2026-12-13）

**陈述**：`expr_type_calc` 的 `N_BIN` 对 `<` `>` `<=` `>=` `==` `!=` `&&` `||` 一律返回 int（C23 6.5.8 / 6.5.9 / 6.5.13 / 6.5.14），与操作数是否浮点、是否 long long 无关。该结果作为整型值参与存储、算术与转换；`if` / `while` 条件上下文不依赖结果类型，保持不变。

**理由**：此前落到 `type_usual_arith`，`double a,b` 上的 `a==b` 被标成 double，`int r=(a==b)` 把 0/1 再经 FCVT.W.T 当 TF40 raw 截断成 0；`(a==b)+7` 把 7 转 TF40 再加 raw，得巨大错值。

**违反检测**：`tests/cc_cmp_type.py` 14/0；`--red` 18/0（撤掉比较/逻辑 int 分支：C1 读 2、C6 错值）。基线红锁 4/14：C1–C9、C11 十项红；C10 与 R1–R3 作回归。`tests/matrix/cmp_expr.c` 3 正例 + 3 边界，模块矩阵 123/0。L3 见账本 121。

**变更条件**：改 `N_BIN` 类型分派时复跑本锁、变异、cmp_expr 矩阵、L3 与差分；long long 比较的结果类型从 long long 变为 int 属预期，若产物变化须先归因再处理基线。

### I-35 浮点值转 _Bool：非零即真（DEF-F2BOOL-CAST-01；2026-12-13）

**陈述**：浮点值转 `_Bool` 在所有路径（强转、局部声明初始化、聚合体成员 / 数组元素初始化、实参、返回、赋值）都按 C23 6.3.1.2 取真值：值为 ±0.0 得 0，其余（含 0.5、1e-10、-0.5）得 1。实现必须走 `emit_ftruth`（FEQ 与 +0.0 比较）——不得先 FCVT.W.T 向零截断（0.5 → 0），也不得用 `raw != 0`（-0.0 的 TF40 raw 非零，会被判真）。静态存储期初值同判据，由 I-31 的 `s_ival` 分支承担。

**理由**：此前强转与初始化先 f2i 再归一，`(_Bool)0.5` 与 `_Bool b=0.5` 得 0；实参 / 返回的浮点→`_Bool` 还被 float_guard 当作数值整浮转换整体拒绝。赋值语句已在 B4-d 改为 `emit_ftruth`，本条补齐其余路径并放行该真值转换。

**违反检测**：`tests/cc_f2bool.py` 17/0；`--red` 21/0（强转分支退回 f2i：B2 变 0，声明路径 B1 对照仍为 1）。基线红锁 6/17：B1–B3、B6–B12、B16 红（截断错值与两条拒收）；B4/B5/B13–B15/B17 作回归。`tests/matrix/bool_conv.c` 3 正例 + 3 边界，模块矩阵 129/0。L3 见账本 122。

**变更条件**：改 `eval_cast` 的 `_Bool` 分支、初始化 / 实参 / 返回的浮点转换判据或 `emit_ftruth` 时，复跑本锁、变异、bool_conv 矩阵、L3 与差分；整数→`_Bool` 仍走「非零」归一，不受本条影响。

### I-36 复合赋值的左值必须是算术类型（DEF-COMPOUND-AGG-01；2026-12-13）

**陈述**：复合赋值 `E1 op= E2` 的左操作数必须是可修改的算术类型左值（指针仅 `+=` / `-=`，C23 6.5.16.2）。结构体 / 联合体左值（含 `*p` 解引用得到的聚合体）一律拒绝，诊断含 `compound assignment`，不产出 `.trv`。判据放在解析层复合赋值展开处：总是执行，不受 `FLOAT_SEEN` 门控，且解析错误保证零产物。合法标量、成员、数组成员、指针 `+=` / `-=`、结构体普通赋值与浮点复合赋值不受影响。

**理由**：此前聚合体左值只在任一侧浮点时才被检查，而该检查在 `fsem` 内、受 `FLOAT_SEEN` 门控——`struct S s; s *= 1;` 两侧都非浮点，语义走查整体跳过，解析后按 `s = s * 1` 放行，代码生成整块拷贝，值静默不变。

**违反检测**：`tests/cc_compound_agg.py` 19/0（10 个聚合体负例 + 9 个正例，含 `_Complex` 复合赋值）；`--red` 22/0（撤掉判据：负例重新被接受并产物）。基线红锁 8/18：10 个聚合体复合赋值全部 rc=0 且产物。`tests/matrix/boundary.c` 增 3 个 `@reject`（struct `*=`、union `+=`、解引用 `*p /=`），模块矩阵 135/0。L3 见账本 123。

**变更条件**：改复合赋值的解析展开、`fsem` 的算术类型判据或聚合体左值代码生成时，复跑本锁、变异、boundary 矩阵、L3 与差分；指针 `op=` 的运算符限制（仅 `+=` / `-=`）若收紧须另立条目与形状。

### I-37 浮点契约：标量整浮转换全路径（B4-e；2026-12-14）

**陈述**：标量整数 ↔ 浮点的数值转换在所有值上下文都成立，语义层放行与代码生成发射一一对应：

1. **类型传播**：一元负 `-a` 的结果保持操作数浮点性（C 6.5.3.3）；`!` 与 `~` 结果落整数域。语义走查（`fsem`）与类型计算（`expr_type_calc`）口径一致。
2. **转换位置**：强转、初始化、赋值、复合赋值、`return`、调用实参（直接调用与**签名已知**的间接调用）、三目选中臂，全部按目标类型发射 `emit_fcvt_raw`（整数↔浮点）或 `emit_ftruth`（`_Bool` 真值）。判据统一为 `float_conv_ok`（两侧都是非指针 / 非数组 / 非聚合 / 非复数的标量，且恰好一侧浮点）。
3. **真值**：`&&` / `||` 每侧按自己的类型取真值——浮点侧 `FEQ(a,+0.0)`（`-0.0` 为假），整数 / 指针 / 数组侧 `SLTU(x != 0)`；混合形态合法。
4. **搬运槽**：任何可能发射 FCVT / FEQ / F 算术的节点都必须在 `farith_slot_walk` 里置位，`FSPILL_OFF=-1` 上的 `emit_fcvt_raw` 是内部错误。新增转换点（`N_RETURN` / `N_CALL` / `N_IF`）已补判据。
5. **保留拒绝**（逐条原因见 [`B4E-CONTRACT.md`](B4E-CONTRACT.md) §三）：
   - C 约束违规：浮点 `%` / `%=` / `~`、`switch` 浮点控制、浮点数组下标、指针 ↔ 浮点强转、聚合体 / 指针作复合赋值某一侧；
   - 实现边界：复数载体（P5）参与数值转换与真值、十六进制浮点字面量、签名未知的函数指针 + 浮点实参（ABI 守卫）。

**理由**：B4-e 之前，`fsem` 对上述形态逐条拒绝，而其中多数在代码生成层已有或只需对称补上的 FCVT 发射；更严重的是已知签名函数指针的整数实参（`double (*fp)(double); fp(1)`）不查签名也不转换，编译通过并把整数 raw 当浮点实参——活的静默错编（B4-e 红锁 T19 实测 guest 0 / 宿主 65）。只删语义守卫会扩大静默错编面，因此本批是「判据 + 发射 + 搬运槽」三件同步。

**违反检测**：`tests/cc_b4e_contract.py` T 组 22 形态（每个都与宿主同源程序 stdout 逐值对拍）+ R 组 10 保留项（拒绝且带诊断，并区分 C 约束与实现边界）；`--red` 6 个变异逐项撤掉放行/转换判据，被点名的 T 用例必须真红。`cc_float_guard.py` 收缩为 60/60（只留保留项）。`cc_fcompound.py` / `f2i_contract.py` / `float_convert.py` / `ftruth.py` / `fneg.py` / `fcmp_emit.py` / `fstatic_init.py` 回归全绿。L3 与差分见账本 124。

**变更条件**：改 `fsem` 的转换/真值/一元判据、`eval_call` 的实参转换或快路径让路、`N_RETURN` / `N_IF` 的发射、`farith_slot_walk` 的槽判据时，复跑本锁与变异、`float_guard`、对应定点套件、L3 与差分；新增放行形态必须先补宿主 oracle 与保留项分类。

### I-38 转换判据只有一份语义，三条路径同值（M3 回补 F1；2026-12-14）

**陈述**：一个转换（源类型 × 目标类型 × 上下文）在运行期、常量折叠、静态初值三条路径上必须得到同一个值；
合法性判定只有一个入口（`hir_conv_classify` 落地前的过渡期：矩阵锁钉住现状，修复按缺陷族逐条销）。
目标语义以 `STD-TRV-ABI-01` 为准：`char` 是 1 tryte（5 trit，模 243，值域 0..242），不是宿主的 8 位字节；
`int` / `long long` 对小整数恒等；`_Bool` 按非零（浮点不等于 ±0.0）。

**理由**：转换语义今天有六份拷贝（`fsem` 7 处 `float_conv_ok`、`farith_slot_walk` 3 处、`eval_*` 16 处
`emit_fcvt_raw`、`const_eval`、`s_static`、以及运行期窄化的各分支），B4 系列逐形态补的就是这些拷贝之间的缝。
2026-12-14 的红锁实测证明缝还在：同一个 `(char)` 收窄在四条路径上给出三种答案。

**违反检测**：`tests/cc_conv_matrix.py`——56 个生成式用例（强转 / 初始化 / 赋值 / 实参 / return / 三目臂 /
真值 / 静态初值 / enum 初值 / `_Static_assert`）。基线（`b00bf84`）**49 PASS / 7 FAIL**，红集恰为四个缺陷族：
`DEF-CAST-NARROW-CAST-NEG-01`、`DEF-CAST-NARROW-RET-01`、`DEF-CAST-NARROW-CONST-01`、
`DEF-CAST-NARROW-STATIC-01`。`--baseline` 只接受登记红集，出现未登记红或 XPASS 都判红。

**状态**：**已落地**（M3-04 `02c01cd`）：常量三路径走 `conv_narrow_const`、运行期 `mod_floor_imm`（REMU）、return 补窄化；矩阵 56/0，四条缺陷登记已清空。M3-05 `b5df625` 把「算不算整浮转换、发哪一种」收到 `conv_classify` 一处（标准锁 L13：定义恰 1 次、`float_conv_ok` 纯委托 ≤15 行，含能红自证），产物与上一基线逐字节相同。

**变更条件**：改窄化 / 转换 / 常量折叠 / 静态初值的任何一条路径时，复跑矩阵（默认模式要求 56/0）；
新增转换形态先加用例与目标语义模型，再改代码。

### I-39 并行期堆预算：50% 硬红线、S3 前 48.5% 暂停带（2026-12-14 用户裁决）

**陈述**：Wave 4 起两条并行线各自的堆增量有硬上限，合流前有暂停带：

1. **单批上限（2026-12-14 修正）**：M4-04（W1b 换底）增量 ≤ **1.5M tryte**；M3-06（F2-a 表达式 IR）
   增量 ≤ **600k tryte**；F2-b 增量 ≤ **500k tryte**。每条线独立完成时用 `tests/selfhost_heap.py`
   实测，数字写进账本与看板。
2. **硬红线 50%**：自举堆峰值不得超过容量 50,266,112 tryte 的 50%（25,133,056 tryte）。
   M3-06 之前的存量基线是 23,454,855 = **46.66%**（不可压缩，不动存量）；M3-06 增量 ≤600k
   → 峰值 ≤24,054,855 = **47.85%**；F2-b 再 +500k → 峰值 ≤24,554,855 = **48.85%**。
3. **S3 暂停带 49%**（2026-12-14 由 48.5% 上调，红线不动）：两条线合流（S3）前峰值超过
   49%（≈24,630,000 tryte）必须停下优化，不许带着超线状态合流。
4. **优化方向**（按优先级）：`TypeCtx` 的 intern 池复用（不新建对象）→ IR 节点池化 →
   `Type*` 驻留；不许靠删测试、放宽红线或跳过堆探针「解决」。

**理由**：Wave 4 是 M4 换底 + F2 表达式 IR 的双线大改，堆是两条线唯一的共同物理约束；
不设独立预算，单线各自「绿」、合流后一起撞线时已无法定位来源。

**预算三类数字（2026-12-14 追加）**：绝对峰值 %、累计增量 tryte（对 46.66% 基线）、总增量 tryte
（跨批）必须同写；换算 `峰值% = 基线% + 总增量/50,266,112×100`。只写一个数字视为口径不全。
算术纠正：曾把「峰值 ≤46%」与「增量 ≤600k」混为一谈，而 46% 低于存量基线、不可达。

**违反检测**：`tests/selfhost_heap.py`（每批实测，峰值进账本）；S3 合流笔与
`docs/M3-M4-PARALLEL.md` 看板的堆列；超过 1.5M / 0.8M 的批次不得合入主干。

**变更条件**：红线或暂停带只在用户裁决后可改；任何方案增加常驻内存结构（新池、新全局表）
必须在本条登记预算后再落地。

### I-40 分配悬崖：大请求先评估，峰值余量不按对象数估（G-ALLOC-CLIFF；2026-12-15 用户裁决）

**陈述**：自举堆峰值是 brk 高水位；guest `malloc` 是地址升序首次适配，`free` 不回退 brk。

1. **单次请求 > 64KB（65,536 tryte）的分配点**，新增或改动前必须给出两项评估——请求大小与当时
   最大空闲块的关系；能否改为分块写入 / 复用现有缓冲 / 流式输出。评估不写入账本条目的批次不得合入。
2. **必须整块分配的**，`tools/heap_phase_probe.py` 的大请求站点表必须有该站点的读数：
   `margin_min`（最大空闲块 − 请求）与 `grew_n`（首次适配失败、brk 被顶高的次数）。
3. **禁止**依赖「刚好的空洞」：请求恰好放得进当前空闲块不是稳定状态，源码净增百余行就可能越界。
4. **峰值余量的估法**：按阶段表与 `tests/selfhost_heap.py` 实测入账；不按「IR 节点数 × 节点大小」
   估——堆探针不设 `TRV_HIR_EXPR`，运行期 HIR 零分配。

**理由**：F3-a 第四片实测——源码净多 131 行，`write_trv2` 流缓冲请求 908,736 → 917,048（+0.9%），
`off[]` 之后剩下的最大空闲块约 913k，首次适配失败 → brk +917,073，峰值 47.60% → 49.93%；
改成 64KB 分块写后 48.11%。增量与源码行数、IR 节点数都不同比例，只与「请求是否跨过空洞边界」有关。

**证据**：[`arch/f3a-heap-account.md`](arch/f3a-heap-account.md)（分阶段只读堆账 + HEAD 大请求站点全表）；
`docs/hard-gates.md`「持续：分配悬崖」。

**机检**：`tools/heap_phase_probe.py`（阶段表 `maxhole` / `freesum`；大请求站点表
`req / need / maxhole / grew`）。没有拦住「新增大请求」的自动检查——靠评审清单与每片必跑。

**违反检测**：站点表出现新的 `grew_n>0` 且 `req` ≥ 64KB 的站点，或既有站点 `margin_min` 跌破 0，
即停下评估，不得带着越线状态合入。

**变更条件**：64KB 阈值、首次适配分配器、`cg_out_release` 的释放时机任一变化时重估本条；
guest 分配器加 trim 不改变本条（trim 只降峰值过后的驻留，不降峰值）。

### I-41 guest 堆单调：brk 只增不减，先占后放一律无效（G-BRK-MONOTONIC；2026-12-15 用户裁决）

**陈述**：guest 堆的 `brk` 只增不减；`free` / `realloc` 收缩不降低高水位。任何「先分配、之后释放」
的优化策略都是无效的——降堆只能在**峰值前发生的分配请求**上做：减少请求量，或改变请求大小。

1. **无效策略清单**：把大块推迟释放、边拷边 free、定稿后缩容量、在峰值过后 `free` 大对象——均不
   降低自举堆峰值，不得作为降堆成果入账（实测无下降即回滚，不得保留「看起来更省」的代码）。
2. **唯一有效方向**：在到达峰值之前的阶段减少分配请求的数量，或让每个请求变小 / 能放进当前最大
   空闲块（后者同时受 I-40 / G-ALLOC-CLIFF 约束）。
3. **读数口径**：堆余量按 `tests/selfhost_heap.py` 的 brk 高水位、`tools/heap_phase_probe.py` 的阶段表
   与 `maxhole/freesum` 实测判断；不用存活对象量或释放后的空闲合计推断峰值。
4. **与 I-40 的分工**：I-40 管「请求本身跨过最大空闲块」（请求可经分块 / 减小尺寸避免抬高 brk）；
   本条管「请求发生之后的释放无助于峰值」（峰值由请求序列的历史最大 brk 决定，不是当前存活量）。

**理由**：A1/A2 两项 A 级尝试（2026-12-15）——A1 收缩 `LABS`/`PLABS` 容量、A2 `rec_concat_blocks`
边拷边释放 slab——实测 24,248,880 / 24,244,803，对基线 24,243,282 无下降，均回滚。原因是
`brk` 单调：请求在峰值前已经发生，之后的释放只形成空洞，不改变历史最高水位。

**证据**：[`arch/heap-slim-audit.md`](arch/heap-slim-audit.md) §六–§九（A1/A2 实测表、峰值前的两个大
请求、P2/P3 决策）；`docs/hard-gates.md`「持续：brk 单调」。

**违反检测**：每批降堆改动必须同时给出 `tests/selfhost_heap.py` 实测峰值与 `heap_phase_probe.py`
阶段表；以「峰值后释放 / 缩容」为卖点而无峰值下降的批次不得合入。无机检自动拦截，靠评审与每批实测。

**变更条件**：guest 分配器若将来实现 `brk` 回退（trim），本条需重估；在此之前红线与口径不变。

## 二、初始化落位引擎（ADR-52；六项缺陷批 1 `ac935f5d8b0c44bd`、批 2 `be0865d0c672bc02` 已落地）

引擎在 `cc/cc.c`，三段：解析期（`parse_initval_r` / `parse_init_item`）→ 脱糖期（`init_desugar`）→
展开期（`init_list_expand`），落位由 `gen_init_at` 一个入口负责。架构图见
[`docs/arch/aggregate-init-engine.md`](arch/aggregate-init-engine.md)。
验收记录见 ADR-52 第七节（批 1：三个套件在旧编译器上红自证，修后全绿；锁 201 / 0）与第八节（批 2：位置决策合成一处，
I-9…I-11；锁 205 / 0）。行号取自批 2 的修复提交 `6d34fee`（13,012 行）。

### I-1 清零契约

**陈述**：带初始化列表的对象，在套用列表之前整体清零一次；之后按列表写，同一个 tryte 后写者胜。
三类对象都算：全局 / 静态（含提升的函数内 static）、局部自动聚合体、复合字面量。

**证据**：ADR-52 §二（@`6e9a685` 行号表：`global_init_data` 的 `calloc`、`case N_DECL` 的清零循环、
`eval_compound` 两处、`gen_init_at` 四个调用点）。

**机检**：`tests/cc_zero_contract.py` 19 项——局部用脏栈（先调同深度的 `dirty()` 再部分初始化），
带 1 项对照（不初始化必须读到脏值；对照失效报 FAIL，意思是栈布局变了、这份证明不成立）。

**变更条件**：任何「省掉清零」「按需清零」的优化都要先改本条并重做脏栈取证。I-6 的 union 规则以本条为前提。

### I-2 统一坐标：槽与叶子

**陈述**：聚合体按**槽**看——数组的每个元素一槽；结构体的普通成员一槽，匿名 struct / 匿名 union 整个一槽；
union 只有一槽（首成员）。标量在槽内的位置叫**叶子**。三段的**定义**来自同一组函数，不许各自数各自的：
什么是槽（`slot_adt` / `slot_next`，脱糖与解析器经 `view_nslot` / `view_slot_mi` / `view_mslot` / `view_slot`）、
一个槽有几个叶子（`agg_cap`，解析器与脱糖经 `slot_cap`）、第几个叶子在哪（`agg_leaf`）、
一个项是不是整体项（`init_item_whole`）、含第 n 个叶子的直接子对象（`agg_child`）。
「一个项落到哪、光标前进多少」是同一件事，只有一份定义：`init_slot_place`（位置决策，I-9）；`cursor_step`
（解析器与脱糖调）、`init_desugar_union` 的成员计数、展开器的 `init_slot_item` 都是它的调用方（I-10）。
批 1 建图时这里是「同一条规则、两处代码」，批 2 修 DEF-INIT-STR-01 时合成一处——两处写的是同一条错规则。

**证据**：`init_member_index` 之后的视图块；调用点 `parse_init_item`、`parse_initval_r`、`init_desugar_h`、
`init_list_expand`（蓝图 §2.3 有图）。缺陷来由：原实现脱糖按「成员一格」、展开器按「叶子」消费，只在「每槽一个叶子且成员下标等于
槽下标」时重合——匿名成员（2026-12-05 起）与多叶子槽（数组成员、聚合体成员）都打破它。

**机检**：`tests/cc_init_designator.py` 529 项、`tests/cc_init_matrix.py` 632 项。

**变更条件**：动 `StructDef` 的成员表示、加新的聚合体种类、或改 `slot_next` / `slot_adt` 时必须重审。
改 `init_slot_place` 的调用方集合时重审 I-10（锁 L12 的名单同一笔改）。

### I-3 表示契约

**陈述**：脱糖之后交给展开器的列表里只有五种表项，展开器按下表消费，别无分支：

| 表项 | 含义 | 展开器 |
|---|---|---|
| 标量表达式 | 叶子项（或整体项，按 I-4） | 写一个叶子 / 整槽 |
| 零节点 `N_NUM 0` | 空位（标量槽） | 写 0（冗余，为产物字节稳定保留） |
| 子列表 `{0}` | 空位（多叶子槽） | 首叶子写 0，整槽跳过 |
| 子列表（带设计器或多项） | 该槽自己的列表 | 递归 |
| 成员跳转项（`N_INITLIST`，`Node.numw` = 成员下标 + 1） | union 层用 | 光标落到该成员，内容作为它的列表递归 |

**证据**：`init_hole`、`init_desugar_h` 末尾的归并循环、展开器循环开头的跳转项分支。
`numw` 是 `Node` 现成的「其余种类借放小整数」槽，不加字段。

**机检**：同 I-2；成员跳转项由矩阵的形态 C / D / E 与落位契约的 union 各组守着。

**变更条件**：给展开器加新的表项种类，或改 `numw` 的借用方，必须同步改本表。

### I-4 叶子项 / 整体项的判法一致

**陈述**：一个初始化项是「叶子」（占槽内一个位置）还是「整体」（占一个子对象），由 `init_slot_place` 判
（落点规则见 I-9）；整体项可以是本槽，也可以是槽内恰好从 pos 开始的子对象。解析器的光标与展开器的消费
调的是同一个函数（I-10）。`init_item_whole` / `init_whole_ok` 用的类型信息在解析期只有
「已声明的局部变量与已知函数」才有。

**证据**：`init_slot_place` 6311、`init_item_whole` 6245、`init_str_fits` 6286、`init_whole_ok` 6292；调用方 `cursor_step` 3915、
`init_desugar_union` 4049、`init_slot_item` 6342。

**机检**：形态矩阵的花括号省略 R4 组（聚合体值 6 项）、R5 组（字符串作指针叶子 9 项）；落位契约里「结构体变量作位置项」各组。

**变更条件**：解析期能拿到的类型信息变多（或变少）时重审——不一致只可能来自这里。

### I-5 脱糖幂等

**陈述**：同一个带花括号的子列表会被走两遍（自身解析结束时一遍，父列表按槽归并时一遍）。脱糖只认两种形状：
带设计器的原始列表、带成员跳转项的 union 列表；已经脱成位置列表的原样通过。union 的「位置项截到首成员容量」
只对原始列表做。

**证据**：`init_desugar_h` 开头的 union 分支（截断条件排除首项是跳转项的列表）。

**机检**：落位契约 `W7 {.z=1, {.b=2, .a=1}}` 三项（复现：第二次若照截，跳转项之后的项会丢）。

**变更条件**：改脱糖的调用时机，或让脱糖产出新的列表形状。

### I-6 union 规则（宿主口径；clang 与 gcc 逐例一致）

**陈述**：
- **U1** union 在一份初始化列表里只进入一个成员；位置项进首成员，设计器选中哪个成员就进哪个。
- **U2** union 列表不给别的成员补零；被选中成员内部的空位也不写零（对象已清零，见 I-1）。
- **U3** 链尾落在成员内部时，位置项在该成员内部续接；成员耗尽即整个 union 耗尽。
- **U4** union 耗尽之后的位置项是多余项，不写入（宿主是 warning；本实现不诊断）。
- **U5** 同一 union 内多个设计器按列表顺序，后者覆盖；**U5′** 设计器换到另一个成员时，前一个成员的初始化
  整个作废——同宽成员上与覆盖同值，宽度不同的成员上才看得出来。
- **U6** 匿名 union 是外层的一槽，选中即整槽耗尽，位置项续接到外层下一成员；匿名 struct 在组内续接。
- **S1**（非 union）设计器与位置项按叶子光标落位，多叶子槽的空位整槽跳过。

**证据**：`init_desugar_union`（U1–U5′）、`desg_slot`、解析器的帧栈弹出条件（U3 / U6）、`init_hole`（U2 / S1）。

**机检**：落位契约的 union 各组（含 U5′ 三例）；矩阵形态 C / D / E。
跨宽度别名读数（`int` 与 `char[4]`）宿主不是 oracle，按 TriRV 编码算期望（矩阵的目标编码别名 60 项）。

**变更条件**：改 union 的展开（`agg_cap` / `agg_leaf` 的 union 分支）、或给编译器加 warning 通道（U4 就该诊断了）。

### I-7 越界行为

**陈述**：

| 情形 | 行为 |
|---|---|
| 设计器链超过 32 步 | 硬报错 `designator chain too deep (>32)` |
| **设计器路径深度超过 41**（匿名 struct 嵌套超过 40 层） | 硬报错 `designator nesting depth exceeds 41`。硬上限 41，不扩容量（用户 2026-12-10 裁决四） |
| 设计器展开超过 65536 个槽 | 硬报错 `designated initializer expands to too many elements (>65536)` |
| 数组设计器下标越界 / 不是常量 / 用在非数组上 | 硬报错（三条诊断各自独立） |
| 成员设计器指向不存在的成员 | 硬报错 |
| 超出对象容量的位置项、union 耗尽后的多余项 | 接受，不写入，不诊断（宿主是 warning） |
| 初始化列表嵌套超过 `AST_DEPTH_MAX` | 硬报错（原有） |

前三条是能力上限：宿主接受、本实现报错。「路径深度」这一条是批 1 立的——续接帧栈 `fr[INIT_FR_MAX]` 40 格，
原先满了就不再压帧，实测匿名 struct 嵌套 41 层的 `{ .v = 1, 2 }` 会静默编出 `w = 0`（旧引擎在这一形态上是对的）。
**口径**：路径深度 = 一条设计器路径经过的层数；匿名 struct 嵌套 k 层时，`.v` 这一步的路径深度是 k + 1。
所以正例是「深度 41 = 嵌套 40 层」，反例是「深度 42 = 嵌套 41 层」。用户裁决：设硬上限 41、超限硬报错、不扩容量
（C 标准没有规定设计器嵌套上限，41 层足够覆盖真实代码）；诊断文本定为 `designator nesting depth exceeds 41`。

**证据**：`parse_init_item` 的三处检查、`init_desugar_h` 的槽数检查、展开器循环的 `mi >= sd->nm` 退出。

**机检**：矩阵的「错误形态」5 项与「能力上限」3 项；边界「设计器链到上限（32 步）」「匿名 struct 嵌套到上限（40 层）」。

**变更条件**：放宽任一上限 = 同一笔改上限值、改本表、改矩阵里对应的边界例与能力上限例。

### I-8 所有权与生命周期

**陈述**：
- `DESG` 条目的键是初始化项的 `Node*`，只在本次顶层初始化内有效；最外层进入 `parse_initval` 时清空上一组
  （M3-04-2c 的契约，批 1 未动）。
- 设计器链的层数组 `InitLv` 在堆上（guest 栈小，不给每个初始化项加栈帧），`parse_init_item` 的每条返回路径都释放。
- 续接帧栈是 `parse_initval_r` 的局部数组，随列表结束而亡；只对紧随其后的位置项有效，新的设计器项会重置它。
- 脱糖的临时表（`vals` / `slot` / `ovr` 与每槽的 `ent` / `ecap` / `ene`）在 `init_desugar_h` 返回前释放；
  归并后的 `out` 接管列表。
- 成员跳转项借 `Node.numw`，不新增 `Node` 字段。

**证据**：`parse_initval` 入口的 `NDESG = 0`、`parse_init_item` 各返回点的 `free(lv)`、`init_desugar_h` 末尾的释放。

**机检**：间接——L3 固定点、堆探针、差分恒等；`tests/trirv_cc_init_*.py` 用 ASan + UBSan 版编译器跑一遍零报告
（批 1 验收记录）。没有专门的泄漏检查。

**变更条件**：动 AST 释放（流式释放）或 `DESG` 的键时必须重审。

### I-9 下一个子对象：花括号省略时的落点（C11 6.7.9p17–20；六项缺陷批 2）

**陈述**：位置项落在光标（当前槽 + 槽内已填的叶子数 pos）上的「下一个子对象」，由 `init_slot_place` 判
（只决策、不发射；带例子的图在 [`arch/aggregate-init-engine.md`](arch/aggregate-init-engine.md)）：
- 标量 → 第 pos 个叶子；
- 子列表 → pos==0 是本槽；否则是恰好从 pos 开始的直接子对象；没有这样的子对象（子对象已填到一半）时，
  子列表是这个叶子的花括号标量初始化式（6.7.9p11），多出的项不取；
- 字符串字面量 → 从 pos 起、经「恰好从 pos 开始」的子对象往里，第一个元素类型是 char 系的数组（按一维判：
  `char n[2][3]` 收两个串分别落 `n[0]`、`n[1]`）；
- 聚合体类型的表达式 → 同上，第一个与表达式同定义的结构体 / 联合体；
- 字符串 / 聚合体值往里找不到落点 = 叶子项（`char *p` 成员 ← 字符串）；
- char 数组的列表首项是字符串字面量 → 整个数组由它填（6.7.9p14，花括号可省），其后的项不取；
- 整体项占掉的叶子数 = 落点子对象的叶子数，占满本槽才进下一槽。
**任何一条路径都不许「关掉当前槽、把项丢给下一个槽」，也不许丢项。**

**证据**：`init_slot_place` 6311（决策）、`init_slot_item` 6342（发射）、`agg_child` 6263、`init_str_fits` 6286、
`init_whole_ok` 6292、展开器数组分支的首项字符串判定 6385。缺陷来由（DEF-INIT-STR-01）：批 2 之前解析 / 脱糖与展开器
两处光标都是「整体项在 pos>0 时关掉当前槽」、pos==0 时只认本槽——`struct P a[2] = { 1, "ab", { 2, "c" } }`
把 `"ab"` 当标量存进 `n[0]`，把 `{ 2, "c" }` 丢给不存在的 `a[2]`。

**机检**：`tests/cc_init_matrix.py` 花括号省略 168 项（56 个形态 × 全局 / 局部 / static；期望 = clang 现跑；
旧编译器（`6a23ac7`）83 红）；`tests/matrix/aggregate_init.c` 的 elide 9 个形状（旧编译器 9 红）。

**变更条件**：改 `init_slot_place` 的落点规则、加新的初始化项种类，同一笔在 ELIDE 表与模块矩阵加形态。
宿主口径以 clang 为准（`-std=c11 -O0`）：「子对象填到一半又来子列表」clang 给 `braces around scalar initializer`
警告、读数按叶子算；本实现不诊断（同 U4）。

### I-10 位置决策只有一份代码（六项缺陷批 2）

**陈述**：初始化项落到哪、光标前进多少，全引擎只有 `init_slot_place` 一份定义。它的调用点恰好四处：
`cursor_step`（解析器与脱糖的光标）、`init_desugar_union` 的两处成员计数、展开器的 `init_slot_item`。
解析 / 脱糖与展开器之间**不许再各写一套光标规则**。

**证据**：批 1 建图时登记的「同一条规则、两处代码」（`item_is_leaf` / `cursor_step` 对展开器循环）在批 2 合并：
两处写的是同一条错规则，DEF-INIT-STR-01 在两边各错一遍；只修一边时，设计器与位置项混用的形态
（`{ 1, "ab", 2, [1].n[2] = 9 }`）两边光标打架。`item_is_leaf` 已删。

**机检**：锁 L12——`init_slot_place` 的调用点恰为上述四处、`item_is_leaf` 不存在（含能红自证：名单外调用点、
调用方改名、旧判法回来各被报出）；形态矩阵的花括号省略 R7 组 21 项。

**变更条件**：新增调用方时同一笔改 L12 的名单，并写明它为什么不自带规则。

### I-11 char 系数组的字符串初始化：两条路径同一判法（C11 6.7.9p13–14；六项缺陷批 2）

**陈述**：元素类型是 char 系（`TY_CHAR` / `TY_SCHAR` / `TY_UCHAR`，可带 const）的数组由字符串字面量初始化——
逐字符拷入、不足补 NUL；装不下结尾 NUL 时不要 NUL；花括号可省。运行期（`gen_init_at` 的串分支）与静态期
（`init_encode` 的串分支）都按 `is_char_t` 判；声明最外层的 `{ "ab" }` 由 `unwrap_char_str` 拆开，
成员 / 元素位置的由展开器的数组分支处理（I-9）。**两条路径的判定不许分叉。**

**证据**：`is_char_t` 5185、`is_char_array_t` 6415、`init_encode` 6423、`gen_init_at` 串分支 10181、`unwrap_char_str` 2898。
缺陷来由（DEF-INIT-STR-02）：静态期那份判定只有 `TY_CHAR`——M3-3b B2 把「打印串以 `char[` 开头」换成语义判定时
保留了同一口径；`signed` / `unsigned char` 的 `"pq"` 落到「串地址 + 重定位」一支，数组位置链接报 `重定位越界`，
成员位置截成错值。

**机检**：花括号省略 S02 组 36 项（12 个形态 × 全局 / 局部 / static；旧编译器 20 红）；`tests/matrix/string_init.c` 9 个形状。

**变更条件**：加新的 char 系种类、动字符串字面量的节点表示、或把静态期编码改成另一条路时，两条路径一起重审。

### I-12 字符串叶子初始化的诊断严格性（DEF-DIAG-STRLEAF-01，2026-12-10）

**陈述**：字符串字面量作初始化式时，落点决定合法性与诊断——串 → char 系数组（未超长）合法、
串 → 指针合法；串 → 标量（含成员标量、省略花括号的叶子）与该报、超长（字符数 > 元素数）与该报。
判据只有 `init_str_check` 一份，落位前统一调用；全局 / static 的静态期初值在第二道 `err_gate`（`gen_glob_data`
之后）拦，局部声明在分派前拦（标量走 eval、char 数组走逐字符拷贝、列表走 `gen_init_at`，三条路径都覆盖）。

**矩阵标注与宿主口径**（clang 23.1.5，`-std=c11 -O0` 实测）：

| 类 | 形态 | clang 默认 | 本实现 | 标注 |
|---|---|---|---|---|
| A | 串 → 标量（`char c = "abc"`、成员、省略花括号叶子） | 错 rc=1 | 错 | `@reject` |
| B | 超长（`char c[3] = "abcd"`） | 只警告 rc=0；`-pedantic-errors` 才错 | 硬报错 | `@limit` |
| C | 串 → 指针（`char *p = "abc"`）、恰好装下（`char g[2][3]={"ab","abc"}`） | 无诊断 | 无诊断 | 正常 |

**`@limit` 的含义**：宿主默认接受（可能带警告），本实现只有报错通道（`cx_errorf`，无 warning），
按 `-pedantic-errors` 严格口径硬报错。这是**比宿主严的设计选择，不是缺陷**——未来有人看到
`char c[3] = "abcd"` 编译不过，不要当成 bug 修。

**机检**：`tests/cc_trvo_param.py` B 组 8 例（A 类 3、B 类 2、C 类 3；旧编译器 b4b5ac6 上 5 红：
局部标量 / 成员 / 局部超长静默通过，全局标量报的是"重定位越界"而非本条诊断）。

**变更条件**：加诊断通道（warning）、动 `cx_errorf` 的"同一声明只报首条 / 出错即止"模型、或改字符串节点
表示（借 `numw` 放行号）时重审；第二道闸门与第一道独立计数——若将来允许多诊断收集，须保证解析期错 +
静态初始化期错都能报出，不被首道闸门吞掉。

**登记不并入本批的相邻边界**（2026-12-10 量出，只登记、待确认）：

| 边界 | clang | 本实现 | 处置 |
|---|---|---|---|
| 二维数组直接吃一个串 `char s[2][4] = "abcd"` | 严格档拒绝（`initializer must be an initializer list`）；`{"abcd"}` 接受 | 两者都接受且**逐字节相同**：`abcd\0\0\0\0`（只初始化第一行，余行全 0） | **`DEF-INIT-2DSTR-01` 已定性销项（2026-12-11）**：不是静默错编——语义确定、与宿主合法写法一致、超长按**行容量 4** 诚实报 `too long`（`"abcdefgh"` 8 字符即红）。机检 `tests/cc_init_2dstr.py` 12 项 / `--red` 16 |
| 标量多项超长 `char c[3] = {'a','b','c','d'}` | 默认只警告 | 待测（多项超长按 I-7 截到容量、不诊断） | 登记，后续评估；不并入 A/B 三类 |

## 三、M3 剩余（流水线、记录缓冲、定长表、Pass）

图：[`docs/arch/m3-pipeline.md`](arch/m3-pipeline.md)、[`m3-record-buffer.md`](arch/m3-record-buffer.md)、
[`m3-fixed-table-lifecycle.md`](arch/m3-fixed-table-lifecycle.md)、[`m3-optimization-pass.md`](arch/m3-optimization-pass.md)。
行号取自 `6df1b58`。这一节的条目多数还没有直接检测——它们是 M3-3c 的输入，不是已经守着的东西。

### H-1 typed 记录字段自洽

**陈述**：每条指令记录的 kind 落在指令表范围内；寄存器号 < 32；立即数在 ±797161 的偏置范围内；atom id < NATOM；
RAW 原文 id < NRAW。typed 发射点核不过的一律回退文本路，不允许带着越界字段 `rec_pack`。
违反后记录仍能编码，但编出的是别的指令或别的寄存器——静默算错。

**证据**：`emit_rr` … `emit0`（7830–7931）的范围判断与回退；`rec_pack`（7408）；`rec_encode`（11914）按字段直接编码、不再核范围。

**违反检测**：**待补检测**。现有的是间接的（差分恒等 + L3 固定点），只证明已知输入没出错。M3-3c 层 1 逐条核。

**变更条件**：加新的发射点、改记录的字段布局、改立即数偏置。

### H-2 定长表引用 ≤ 容量

**陈述**：任何定长表的下标写入前都在容量内；超限走 G-1 的两条路之一。本条是 G-1 的「引用侧」说法：G-1 管不丢条，
本条管不越界。

**证据**：形参三张表（6824–6831 翻倍在写之前）；VOLP（4269）；VMT（动态扩容）。

**违反检测**：同 G-1 的逐表机检（ALND 2026-12-11 补齐：`tests/cc_alnd.py`）；其余各表在 `tests/matrix/boundary.c` 另有贴界形状
（形参 32 / 33、宏形参 16）与越界例（宏形参 17）。

**变更条件**：同 G-1。

### H-3 标签：定义在引用前，或前向引用有显式占位

**陈述**：一条记录引用的标签，要么在它之前已有定义，要么是前向引用——前向引用在汇编的计数轮里按保守上界占位，
下一轮解析；到最终编码轮仍解析不了的引用是硬错误，一次报全。唯一的出口是显式的 `TRV_UNRESOLVED=ignore-all`
（部分链接：逐个点名并写明后果）。

**证据**：`assemble_all` 的三阶段（11969 起；计数轮里未命中的 `&` 引用按 7 槽预占）；`rec_label_slot` 的
`asm_undef`（11907–11913）；`ASM.ASM_FINAL`；函数级的未定义引用预扫 `scan_undef_node` 与 parse 之后的
`link error: undefined reference`（12724–12732）。

**违反检测**：`cc_trvo_link.py` I 组（static 函数的前向引用经多单元链接后仍指向本单元；未定义标签硬错误；
`TRV_UNRESOLVED` 是显式出口）。这是间接的——证明的是行为，不是逐条记录的引用可解析。
**直接检测（A13 层 2，2026-12-11）**：整程序级判「同一 atom 不得有两条 LABEL」+「分支 / `JAL` 引用的 `_L` 本地标签必须已定义」；
外部符号（`main` / `__str_*` / 导入函数）不在本地标签域，跳过——否则会把合法跨单元引用判成悬空。

**变更条件**：改 `assemble_all` 的阶段划分、改 TRVO 导入体的拼接位置、加新的引用种类。

### H-4 `rec_text` 只生成不解析

**陈述**：记录 → 文本只有一个函数 `rec_text`，它的全部用途是生成给人看或给线格式用的文本（诊断原文、汇编转储、
TRVO 导出、窥孔原型）。校验器**不得**把记录还原成文本再解析——那等于把 H-1 / H-5 的检查建在会丢信息的表示上。

**证据**：`rec_text`（7606）的调用点：`rec_from_line` 的往返校验（7812）、`rec_encode` 的诊断原文（11921）、
`assemble_all` 的文本记录分支（12019、12078）、汇编转储（12767、12773）、TRVO 导出（12856）、窥孔原型（11790）。

**违反检测**：**待补检测**。做法：锁里加一条「校验器所在函数范围内出现 `rec_text` 即 FAIL」。

**变更条件**：给记录加新的文本消费方。

### H-5 HIR 不变量

**陈述**：函数块里每条记录都有 kind；kind 合法（EMPTY / LABEL / RAW / RAW_SYM / SYM / DELETED / 指令）；
kind 之下的字段自洽（同 H-1）。这是 HIR 校验器层 1 的全部内容，是最小的一条——不含类型。

**证据**：`RecBlock`（7141）；封块 `rec_block_end_keep`（7532）；kind 定义（7396–7401）。

**违反检测**：**待补检测**（M3-3c 层 1，含能红自证：逐类注入坏记录）。

**变更条件**：加新的记录 kind。

### H-6 Pass 前后记录流合法 + 产物逐字节不变

**陈述**：优化 Pass 的插入点位于整程序记录流拼平之后、汇编之前（`rec_concat_blocks` 之后，`rec_finalize` 之前）。
两件事必须同时成立：(a) 不启用任何 Pass 时，插入点不改变产物；(b) 每个 Pass 前一遍与后一遍，记录流都过 HIR 校验。

**证据**：`rec_concat_blocks`（7567，调用点 12766）与 `rec_finalize`（7587，调用点 12779）之间现在只有汇编转储和
默认关闭的窥孔原型（12778）。恒开的 `drop_jump_to_next` 跑在拼接之前（12755），产物已冻结在基线里。

**违反检测**：(a) 差分恒等 44 例 + 最终链接 1 例、L3 固定点——**已有**，但只覆盖「没有插入点」的现在；
插入点落地那一批靠它们证明没改产物。(b) **待补检测**（依赖 H-5 的校验器；Pass 链为空时无从触发）。
Pass 若要改变产物，另过 `G-M3-1` 自噬校验。

**变更条件**：加第一个 Pass；把 `drop_jump_to_next` 或窥孔原型挪进 Pass 链。

### H-7 叶子字段视图

**陈述**：同 §二 I-1…I-11（初始化落位的统一坐标：槽 + 叶子；位置决策；字符串初始化两条路径）。在这里登记是为了让 M3 的七条与流水线图对得上：
它属于 ① Parse 与 ② Lower 里的初始化路径。

**证据 / 违反检测 / 变更条件**：见 §二与 [`docs/arch/aggregate-init-engine.md`](arch/aggregate-init-engine.md)。

### H-8 冲突访问（窄口径）

**陈述**：同一函数帧内，同一静态偏移（`s0+off`）、**同宽度**，被两条记录一写一读（或两写），
且中间没有调用、内存屏障 / 原子操作、标签边界——这是一条**冗余访存线索**，不是错误。
命中只计数并打印线索（`TRV_VERIFY_L3=1` 时），**永不 `REJECT`**，也不改变任何校验结论。

**为什么坚决不 REJECT（2026-12-11 用户裁决）**：
① C 允许两个指针指向同一对象，`store [s0+8]` 后紧跟 `load [s0+8]` 只是重赋值 / 读取（`x=1; y=x;`），
合法，只是冗余；② 没有全程序指向分析就**永远证明不了「无别名」**——「证明无别名才 REJECT」是悖论，
一旦 REJECT 必定打红合法程序。所以层 3 的定位是**优化线索报告器**，不是门禁杀手；
内存安全的守门员是 ASan（第 1 层）与层 2 帧边界。

**这不是借用检查器**：它不做所有权转移、不做生命周期推断、不做跨函数分析；只有「同帧同偏移的冗余访问」
这一条可判形态。名字不许混用，否则会高估能力（[`arch/memory-safety-model.md`](arch/memory-safety-model.md) §三）。

**窄在哪（「不检测」四条，落地时逐条写进测试注释，不许只写「窄口径」三个字）**：

| 不检测 | 为什么 | 什么时候才谈 |
|---|---|---|
| 跨函数冲突（`f` 写、`g` 读同一全局/堆位置） | 需要过程间分析（调用图 + 摘要） | M4 之后，且要先有调用图基础设施 |
| 多线程 / 并发冲突 | C11 `_Atomic`、`atomic_*` 未实现（A 扩展 9 条还在豁免清单） | C11 atomic 批次（M4 起）之后 |
| 通过指针别名的冲突（`*p` 与 `s0+off` 指向同一处） | 需要别名分析 / 指向分析 | M3-3d 候选之后的独立批 |
| 同一记录内部的一读一写（`*p = *p + 1`） | 合法形态，记录内部顺序已定 | 永不报（这是必须留档的合法反例） |

**同理「窄」还窄在三处判据**：① 只认 `s0+off` / `sp+off` 的**静态偏移**，base 是任何其他寄存器
（数组的「基址+下标×9」、全局的 `tp`——同一函数内 `tp` 会被重载成不同符号）**一律跳过**；
② 只在**同帧**内比；③ **不看 `type_src` 做判定**，只用它做跳过（`TEMP` 是编译器合成节点，偏移不可信）。

**证据**（已落地，`34caa29` 之后）：`cc/cc.c` 的 `hir_l3_scan_block`（封块点扫一次：
`rec_block_end` / `rec_block_end_keep`——块内恰是单函数记录流，拼接只是平移指针不再重扫）；
白盒矩阵 12 例（`TRV_HIR_L3_SELFTEST=1`）；锁 [`tests/cc_hir_l3.py`](../tests/cc_hir_l3.py) 21 项。
合法反例已留档并进矩阵：`*p = *p + 1` 是 load→store，层 3 只配 store→(store|load)，**不报**。

**实测（自编译 561,631 条记录，`TRV_VERIFY_L3=1`）**：`l3ss=62` / `l3sl=3987` / `l3wide=0` /
跳过 `TEMP 210`、`动态地址 20515`、`宽档未定 0`。3987 是「写完立刻读回同一槽」的普遍形态
（本身是栈槽复用 / 寄存器分配的线索），62 条连续两次写同槽是**真冗余写候选**。

**违反检测**：**已落地**，落点是上述锁 + 矩阵。**不进 strict 门禁**（开关默认关闭）：
误报率需先由全量数据确认；且它按定义不产出 `REJECT`，所以永远不会让套件红。

**变更条件**：加新的记录种类、改帧布局或偏移语义、改屏障 / 调用的发射形态。

### H-9 `RecBlock` 阶段专属不变量

**陈述**：`RecBlock` 有**五个阶段**（S1 拆成两个子类，编号 S1a/S1b——**同阶段的不同不变量，不是两个独立阶段**），
每个阶段只允许该阶段的校验，判定按阶段来：

| 阶段 | 判据（怎么认） | `frame` | 允许的校验 | 该阶段的不变量 |
|---|---|---|---|---|
| **S0 OPEN** | 记录还在 `REC_SLABS` 流里，没有块 | 不适用 | **不许跑任何块级校验** | 单记录自洽（`kind`/`type_src`/字段取值域）；尾记录未封块 |
| **S1a SEALED·函数块** | `CG.FBLOCKS` 有货且 `CG.BLOCKS` 还空；块的 `isfn=1` | `∈ {-1, >0}`，`0` 仅表示「未算出」 | 层 1 + 层 2 | 层 2 全部：**`s0+off` 必须在帧内**（`frame>0` 时）；`frame=-1`（`need_frame` 为假、本无栈帧）时**不做帧内偏移校验**、也不记 PARTIAL；`frame=0`（帧大小未算出）记 **PARTIAL**。标签类判据此时**不可判**（跨块引用看不见），留给 S2 |
| **S1b SEALED·普通块** | `CG.BLOCKS` 有货；块 `isfn=0`（`_start` / TRVO 导入体），或含**已平移**进来的函数块（`isfn=1` 随块走） | 普通块**恒 0**；平移进来的函数块保留原值 | 层 1 + 层 2（**逐块按 `isfn` 分流**） | 普通块无帧语义：不跑 `s0+off` 帧内校验，**也不记 PARTIAL**（旧实现按 `frame<=0` 一律记 PARTIAL，白记）；平移进来的函数块照 S1a 规则跑 |
| **S2 CONCATENATED** | `CG.RECF_SLABS` 持整程序 slab 视图（`hir_stage_of` 第二判据；P2 前是单块 `CG.RECF`） | 已拷进 RECF slab 视图 | 层 1 + **整程序层 2** | 跨块：标签定义唯一、本地 `_L` 标签可解析；**不再有块级层 2**（块已释放，给块指针即 UAF） |
| **S3 ENCODED / FREED** | `CG.HIR_FREED` 置位（`cg_out_release` 单调置位；释放后 `NREC/BLOCKS/RECF_SLABS` 全 0，与 S0 同形，**只能靠这个标记区分**） | 不适用 | **不校验**；请求校验即 **REJECT**（不说 CLOSED） | —— |

**S1a 与 S1b 的差别只有两条，写实现时不许合并**：① 层 2 是否跑帧内偏移校验（S1a 在 `frame>0` 时跑，
S1b 的普通块恒不跑）；② PARTIAL 的归属（只有 S1a 的 `frame=0` 记 PARTIAL，S1b 的普通块不记）。
**两条共同点**：都要跑层 1；都不许在 S0 阶段被跑（块不存在）。

**`isfn` 的语义（A15 定案，防误读）**：`RecBlock.isfn` 记的是**块出身**——`rec_block_end_keep` 产的函数块为 1，
`rec_block_end` 产的普通块为 0。**它不表示「是否已封块」**（块对象存在即已封，未封时记录还在 `REC_SLABS` 流里、
没有 `RecBlock`）；**也不表示「属于当前函数」**（`rec_block_append_fblocks` 平移进 `BLOCKS` 后出身不变）。
组合判定表（**判据顺序：先 `isfn`，后 `frame`**）：

| `isfn` | `frame` | 语义 | 层 2 帧内偏移 | 判定 |
|---|---|---|---|---|
| 1 | `>0` | 函数块，帧已算出 | 查下界 | 违规 REJECT，否则 CLOSED |
| 1 | `0` | 函数块，帧**未算出**（中途失败/复位后未算） | 跳过 | **PARTIAL**（不是 REJECT） |
| 1 | `-1` | 函数块，`need_frame=0`、本无栈帧 | 跳过 | CLOSED，计 `l2noframe` |
| 0 | `0` | 普通块（`_start` / TRVO 导入体 / 全局数据块） | 不适用 | CLOSED，**不记 PARTIAL** |
| 0 | `≠0` | **非法组合**：普通块不得带帧 | —— | **REJECT**（块级结构判据） |

**判据顺序不许反**：平移进 `BLOCKS` 的函数块 `frame>0`，若以「`frame>0` ⇒ 非普通块」反推、或在 S1b 里以
「普通块 frame>0 即违规」为大前提，会把**每个函数**打红。

**关键**：**`frame == 0` 不是违规判据**。函数块的 0 是「帧大小未算出」（层 2 PARTIAL）；普通块的 0 是
「本来无栈帧」（`rec_block_end` 恒写 0，正常态）。
**A15 定案：阶段判据用块上的 `isfn` 位，不用 `frame`**。理由：函数块被 `rec_block_append_fblocks` 整结构
拷进 `BLOCKS` 之后「在哪张表」这条判据就废了，而 `frame` 又不能当判据（两种 0 语义不同）；只留 `frame`
的话 S1a/S1b 必然要靠 `frame==0` 反推，正是本条禁止的写法。`isfn` 由封块路径写死
（`rec_block_end`→0 / `rec_block_end_keep`→1），平移时随结构拷走。

**证据**：`rec_block_end_keep`（7715–7734，`frame=CG.CUR_FRAME`）；`CUR_FRAME` 定于 11027、复位 0 于 11913；
`rec_block_end`（7696–7714）；`rec_concat_blocks`（7751–7774，拷完 free 块表与 slab）；`rec_finalize`（7775）。
阶段表见 [`arch/hir-verify-infrastructure.md`](arch/hir-verify-infrastructure.md) §二。

**违反检测**：**已落地（`A15`，2026-12-11）**。五档常量 `HIR_S0_OPEN / HIR_S1_FN / HIR_S1_ORD /
HIR_S2_CONCAT / HIR_S3_DONE`；`hir_stage_of()` 只读对象状态（`HIR_FREED` / `RECF` / `NBLOCKS` / FBLOCKS 残留）；
层 2 按常量分流，不在函数里再 `if` 阶段。白盒自检 `HIR_STAGE_SELFTEST` 16 项，四类负例各一：
① S1a 对象上声明 S0 阶段 → REJECT；② 普通块（`isfn=0, frame=0`）跑层 2 → 不跑且不记 PARTIAL；
③ S2 阶段给块对象 → REJECT；④ 对 S3 跑任何校验 → REJECT。锁 [`tests/cc_hir_verify_lock.py`](../tests/cc_hir_verify_lock.py)
F 组 11 项（含 `HIR_S1_BLOCKS` 已退役、五档取值互异、`isfn` 位两处封块路径）+ `--red` 三条阶段变异红自证。

**变更条件**：加新的块表、改封块路径、改拼接顺序、给块加新的阶段标记。

### H-10 变更后验证不可绕过

**陈述**：任何修改记录流的函数（mutator：`drop_jump_to_next`、`peephole`、`relabel_fns_order`、未来的优化 / 变换 Pass）**返回前必须**调用唯一入口 `hir_verify_stage`；`hir_verify_record` / `hir_verify_function`
只许被该入口调用。运行时开关只能加严（`TRV_VERIFY=strict` 把 PARTIAL 升 REJECT），**没有关掉校验的开关**。

**证据**：**已落地（`A14`，2026-12-11）**——`tests/cc_hir_verify_lock.py` 12 项 + `--red` 五种注入 17 项。
三个 mutator 此前**一个都没被校**：`drop_jump_to_next`（8289）、`peephole`（12146，默认关闭）、`relabel_fns_order`（12086，
在 S1 块内重写记录字；必须手工带走 `rec_tsrc` 否则标记退化 NONE——正好说明「改完必须证明改对了」为什么不能靠人）。
**阶段判据的实测更正**：`peephole` 收尾时 `rec_reset` 已释放 `RECF`、`rec_from_line` 重建到 slab 流，对象是 **S0** 不是 S2；
`drop_jump_to_next` 在 `append_fblocks` 之后，是 **S1**。阶段只能按对象状态判，不能按调用点位置猜。

**违反检测**：**已落地**——三条锁逐条编号（与 [`hard-gates.md`](hard-gates.md) `G-M3-5a/b/c` 同名同义），机检在
`tests/cc_hir_verify_lock.py`：

| 锁 | 判据 | 防的是什么 |
|---|---|---|
| **`G-M3-5a`** | `MUTATOR_REGISTRY[]` 名单内每个函数**返回前**有 hook 调用 | 「登记了但忘了调」 |
| **`G-M3-5b`** | `hir_verify_*` 只出现在 `hir_verify_stage` 函数体内（形态同 H-4 的 `rec_text` 黑名单） | 「绕过唯一入口直接调」 |
| **`G-M3-5c`** | 源码里有「写 `recs[]` / 改 `nrec` / 改块表」形态的函数，必须在 `MUTATOR_REGISTRY[]` 里；不在即 FAIL | 「加了 mutator 但忘了登记」 |

`a` 只能防「登记了没调」，`c` 才能防「调了没登记」——**两条方向相反，缺一不可**。
能红自证：删掉一处 hook 调用（`a` 报）、在名单外新增一处 `hir_verify_*`（`b` 报）、
新增一个改 `recs[]` 的函数不登记（`c` 报）。

**变更条件**：加新的 mutator、加新的校验层、改开关语义。

## HIR 校验器接口（M3-3c 开工前定稿）

用户 2026-12-10 定的签名，**逐字为准**；M3-3c 的实现必须与这一节一致：

```c
TriPhase hir_verify_function(const RecBlock *fn, const TypeCtx *tc, DiagSink *d);
TriPhase hir_verify_record(const Rec *r, const TypeCtx *tc, DiagSink *d);
```

| 返回值 | 含义 | 调用方怎么做 |
|---|---|---|
| `TRI_CLOSED` | 合法 | 放行 |
| `TRI_REJECT` | 非法，诊断已写入 `d` | 记错；沿用「一次报全」的契约，在统一出口退出、不产出文件，不逐条退出 |
| `TRI_PARTIAL` | 待定（校验器此刻判不了） | 不阻断，不记错 |

**与现状的对照**（`6df1b58`）：

| 名字 | 现在有没有 | 说明 |
|---|---|---|
| `RecBlock` | 有（7141：`long long *recs; int nrec;`；M3-3c 加 `frame`） | 函数级记录块，封块后放在 `CG.FBLOCKS[fnsidx]` |
| `TypeCtx` | 有（`CX.types`） | 类型驻留上下文 |
| `Rec` | **没有** | 记录现在就是打包的 `long long`；`typedef long long Rec;` 即可，不需要结构体 |
| `DiagSink` | **没有** | 诊断现在走 `cx_errorf`（计数进 `CX.err_cnt`，统一出口退出） |
| `TriPhase` / `TRI_*` | **没有** | 新增枚举 |

**层的划分**（逐层扩展，M3-3c 先做两层）：

- 层 1（记录级）= `hir_verify_record`：H-1 + H-5。
- 层 2（函数级）= `hir_verify_function`：先逐条层 1，再做 H-3（标签定义唯一、引用可解析）与帧槽下标在帧内。

**约定**（接口定稿时要一并确认的；下面是按现有契约给的草案）：

1. **调用点**：`lower_function_now` 里 `rec_block_end_keep(fnsidx)`（11709）之后——此时块已封、记录齐全。
   立即下降（调用点 7035）与延迟下降（调用点 12718）都进这一个函数，所以全编译器只有这一个调用点。
2. **只读**：校验器不改记录、不改任何全局状态（诊断除外）。
3. **不碰文本**：遵守 H-4。
4. **零产物影响**：加校验器前后产物逐字节相同（差分恒等 + L3）。
5. **自举约束**：校验器本身要用自举子集写（不用二元 `&` `|` `^`，不引入自举链接单元之外的符号）；guest 栈帧要小；
   自举输入 174,885 条记录多走一遍的耗时要量，入账本。

**开工前待定**三项（探针数据见 [`docs/arch/m3-pipeline.md`](arch/m3-pipeline.md) 末节）：

1. 层 1 的「类型匹配」拿什么当输入——**已裁决（用户 2026-12-10 裁决六）：选丙**。每条记录携带类型来源标记
   `type_src`，**四值**：`TY_SRC_NONE=0`（未设置，层 1 拒）/ `TY_SRC_ADT=1`（有 `Type*`）/
   `TY_SRC_TEMP=2`（编译器合成的临时节点）/ `TY_SRC_NA=3`（帧管理与控制流，不适用值类型）。
   校验器按标记分流：ADT 正常校验、TEMP 宽松校验并登记、NA 跳过值类型检查、NONE 报错。
   标记在打包时由发射方显式设置，不设默认值；编码占 **2 个** trit（trit 37..38，基址乘 `3^37`，取值域 `%9`，四值取
   0..3），trit 39 留空，记录仍是一个 9-tryte 打包字，`rec_kind` / `rec_a` / `rec_b` / `rec_c` 不变
   （实现更正：原「一个 trit」只能装 3 个值，A08 白盒自检抓出后改 2 trit）。TEMP 按节点来源判（`Node.synth`），不按 `n->ty` 有无判。
   把「临时节点没有类型」从隐式缺陷变成显式状态。落地要点见 `m3-pipeline.md`「四值标记与 TEMP 判定依据」。
2. 帧大小从哪来——签名里没有帧大小参数，它是 `gen_func` 的局部变量。**已定案**：给 `RecBlock` 加一个
   `frame` 字段，封块时填，签名不变。**三态**：`0` 未封块（层 2 报 PARTIAL）/ `-1` 已封块无栈帧（跳过 s0 校验）/
   `>0` 帧大小（校验 `s0+off+宽度 ≤ frame`）。
3. 关口的覆盖范围——函数级关口不覆盖 `_start`、TRVO 导入体与全局数据。**已定案**：尾段在 `rec_concat_blocks`
   之后再加一道整程序校验，位置即优化 Pass 插入点的「校验·前」那一格。

**`type_compatible` / `type_struct_same`（用户 2026-12-10 裁决二）**：接进层 1，不删。接入前各补了 3 个正例 + 3 个反例
（`tests/corpus/type_whitebox.c` 的 `l1_callsig` 节，白盒 479 → 495 项，三列同源全过）。单测钉住的口径：
`type_compatible` 是**严格同型**判定——`int` 对 `unsigned`、`char` 对 `int`、`long long` 对 `int`、数组对指针都是 0，
变参与否算在签名里，结构体按 `sdef` 身份比。所以它不能直接拿来比调用点的实参与形参（合法的隐式转换会被报成错），
层 1 的调用签名校验要先按 C 的实参转换规则归一，再用它；`type_struct_same` 比的是字段（跨上下文、不同标签的同构结构体为 1）。

## 六、M5 预留：`type.c` 的 C++ 预留 API（用户 2026-12-10 裁决一）

**裁决**：保留，不删。规则 4 的 A / B / C 三类装不下这 24 个函数——不是死代码，不是测试缺口（白盒有），也不是自举专用。
登记为「M5 预留」：对应 M5 要落的 C++ 特性，删了要重写、白盒用例也会跟着变。

| 对应 C++ 特性 | 函数（括号内 = 代码行数） |
|---|---|
| class | `type_class_set`(10) `type_is_class`(3) `type_class_info`(3) `type_class_same`(16) `is_record`(3) `class_of`(3) |
| class · 非平凡析构 | `type_set_ntrivial_dtor`(7) `type_has_ntrivial_dtor`(4) |
| vslot | `type_vslot_find`(10) `type_vslot_add`(19) `type_vslot_count`(4) `type_vslot_name`(6) |
| super | `type_super_add`(18) `type_super_count`(4) `type_super_type`(6) `type_super_offset`(6) `super_same`(8) |
| ref | `type_ref`(23) `type_is_ref`(3) `type_is_rvalue_ref`(3) |
| memptr | `type_memptr`(21) `type_is_memptr`(3) `type_member_class`(3) |
| type_error | `type_error`(1) |

共 24 个函数、187 行，引自 `6b9edd0`（M1 ②）。

**覆盖率两列口径**（2026-12-10 实测，行覆盖）：

| 列 | 行覆盖 | 函数执行 |
|---|---|---|
| 生产（接入生产路径的函数） | **65.1%**（630 / 968） | 47 / 61 |
| 预留（上表 24 个） | **0.0%**（0 / 187） | 0 / 24 |
| 两列合并 | 54.5%（630 / 1155） | 47 / 85 |

生产列 = 工具合计减去预留函数的行。以后报 `type.c` 的覆盖率一律报三格：生产、预留、合并。
账本口径：59.3% → 54.5% 的下降来自 M5 预留（首测之后新增的这 187 行），不是类型串退役——没有任何函数因退役失去执行（蓝图 §5.1.1）。

**陈述**：这 24 个函数可以存在、可以被白盒测，但不得被生产路径调用。

**证据**：`cc/cc.c` 里 24 个名字的调用点 0 处；`cc/type.c` 里只有预留组内部互调（`class_of` → `is_record` 等）。

**违反检测**：锁 L11——名单里的名字在 `type.c` 都有定义、`cc/cc.c` 里 0 个调用点（不论是否在 `#ifdef` 里、
运行时是否可达）、`type.c` 里预留组之外 0 个调用点、名单与本节同源；含能红自证。

**口径加注（2026-12-14，W1b / S2）**：L11 只扫 `cc/cc.c` 的 C 编译器生产路径。C++ 前端（`cpp/c`）
在 W1b 换底后合法使用 `type_ref` / `type_is_ref` / `type_quals` / `type_struct_incomplete` 等预留组 API
（`cpp_types.c` 的构造与访问器），属设计范围，不算生产路径调用；`cpp/c` 不参与 L11 的扫描面。

**变更条件**：只有 M5 路线明确放弃 C++ 前端时才整批删除；删时连带白盒用例（`cc_type_unit`）一并处理。
新增预留函数：同一笔写进上表与锁的 `M5_RESERVE`。

## 四、M4（W3.8 收官）

状态：**14 / 14 M4 项已销（W3.8，2026-12-23）**；2026-12-14 裁决把 N-M4-1…4、G-M4-1…3 与
G-M4-4 的 C 侧转给 M3 F1/F4/F5（M4 14 项之外，验收归属 M3）。图见 `docs/arch/m4-c23.md`、
`m4-float-dataflow.md`、`m4-musl-boundary.md`、`abi-boundary.md`、`m4-debug-pass.md`；
清单与逐项证据见 [`M4-pending.md`](M4-pending.md) §W3.8 销项证据。口径：语料内已测。

| 编号 | 陈述 | 证据 / 违反检测 | 状态 |
|---|---|---|---|
| N-M4-1 | 浮点折叠宿主 / guest 一致 | 2026-12-14 转 M3 F1/F4；M3 侧多列差分见 `M3-M4-PARALLEL.md`。M4 侧当前浮点数据流与不可折叠诊断：`docs/arch/m4-float-dataflow.md`、`tests/cc_float_threeway.py`、`tests/float_grid.py`、`tests/cc_fstatic_init.py`（不能折叠的浮点算术/比较按 N-M4-1 响亮拒绝，D01–D16） | **转 M3**（不计 M4 14 项） |
| N-M4-2 | 调用点实参的类型 / 个数与被调函数签名一致 | 转 M3 F4 T7：`tests/cc_hir_f4_lock.py` 25/0（T7 正例 + 数量/类型/变参提升负例）；W3.8 `tests/matrix/abi_callconv.c` 10 形状补运行期调用约定代表 | **转 M3**（不计 M4 14 项） |
| N-M4-3 | `.trvo` 导入的类型串与本地 Type 解码一致 | 转 M3 F4：`tests/cc_trvo_link.py` 57/0（H 类型字段/超长记录）、`tests/cc_trvo_param.py` 26/0、`tests/trvo_e2e.py` 36/0（T9b double 形参） | **转 M3**（不计 M4 14 项） |
| N-M4-4 | sret 隐藏指针的类型与返回类型一致 | 转 M3 F4 T8：`tests/cc_hir_f4_lock.py` 25/0（sret_buf 形态/槽类型/装载器空值放行）；`tests/matrix/abi_callconv.c` 的 sret 代表形状 | **转 M3**（不计 M4 14 项） |
| N-M4-5 | musl 兼容层不污染核心 | **W3.8 已落地**：核心 9 文件无 musl/port include、无 musl 内部符号、共享 `cc/declit.c` 仅兼容层反向 include、接口锚点齐；`tests/musl_boundary_lock.py` 8/0（`--red` 5/0）；边界图 `docs/arch/m4-musl-boundary.md`（`MUSL-IF-1..6`） | **已落地（W3.8）** |
| N-M4-6 | C23 关键字 / 属性语义 | **W3.8 已落地**：`docs/arch/m4-c23.md` §2 每个关键字/属性一条「陈述/证据/检测」；`tests/matrix/c23.c` 12 形状（宿主 `-std=c23`）；`tests/c11_c23_cc.py` 40/0、`tests/c23_features_diff.py` 63 例、`tests/c11_c23.py` 列 | **已落地（W3.8）** |
| N-M4-7 | 调试信息与优化 Pass 的交互 | **W3.8 已落地**：`docs/arch/m4-debug-pass.md`（产物无调试段、调试器读最终产物、转储只写 stderr/sidecar、Pass 约定）；`tests/debug_info_boundary_lock.py` 6/0（`--red` 4/0）；Pass 前/后校验 `tests/hir_pass_gate_lock.py` 7/0 | **已落地（W3.8）** |

**变更条件**：N-M4-5/6/7 的扫描面/语料/约定变更必须同步改本表与对应锁；转 M3 的 4 条不在 M4 验收内，
如 M3 口径变化以 `M3-M4-PARALLEL.md` / `docs/hard-gates.md` 为准。

## 五、M5（规划，未落地）

同上；未完成清单在 [`M5-pending.md`](M5-pending.md)，骨架图在 [`docs/arch/m5-skeleton.md`](arch/m5-skeleton.md)。

| 编号 | 陈述 | 落地时要有 |
|---|---|---|
| N-M5-1 | 模板实例化后 HIR 合法 | 实例化产物过层 1 + 层 2（`G-M5-1`） |
| N-M5-2 | 重载决议唯一性 | 歧义被报出的负例 |
| N-M5-3 | 析构顺序确定性 | 成员 / 基类 / 数组逆序链的机检 |
| N-M5-4 | 异常安全 | 栈展开路径的析构调用全被测到（`G-M5-3`） |
| N-M5-5 | ODR | 同一实体跨单元同名；冲突例被报出（`G-M5-4`） |
| N-M5-6 | 命名修饰全局唯一 | 不同实体不同名（`G-M5-4`） |
| N-M5-7 | 概念约束在实例化前检查 | 约束失败的诊断先于实例化错误 |
| N-M5-8 | 模板实例化内存上限 | 超限是诊断 + 非零退出；超限例机检（`G-M5-2`） |

## 七、内存安全与 sanitizer（规划；[`arch/memory-safety-model.md`](arch/memory-safety-model.md)）

**分层先说清**：这一节管的是「第 1 层编译器自身」与「第 3 层 guest 运行期」；第 2 层（产物）归 H-1…H-8。
两者不互相顶替——`OWNERSHIP.md` 保护不了 guest 代码，HIR 校验器也保护不了 `trirv_cc` 的堆。

| 编号 | 陈述 | 违反检测 | 状态 |
|---|---|---|---|
| O-1 | 所有权登记完备：每个跨函数存活的堆对象 / 定长表在 [`OWNERSHIP.md`](OWNERSHIP.md) 有登记行，四栏（所有者 / 借用者 / 生命周期 / 违反检测）齐全 | **已机检**：`G-MEM-2`（`O-1a`）与 `G-MEM-3`（`O-1b`）由 [`tests/cc_ownership_lock.py`](../tests/cc_ownership_lock.py) 22 项核；`G-MEM-4`（`O-1c`）由 [`tests/cc_hir_l3.py`](../tests/cc_hir_l3.py) 21 项核（**永不 REJECT**，只报线索） | **已落地**（登记表 11 组双向对账；层 3 窄口径报告器） |
| S-1 | guest 侧 sanitizer 缺口：M3 / M4 不向 guest 程序提供通用内存检测能力；`trirv_cc` 是 sanitizer 的**被检测对象**，不是**提供者** | 无检测（这是能力缺口，不是违规形态）；替代覆盖 = 形态矩阵 + 定向探针 + diffid + L3 + 堆探针 | 缺口登记在案；M5 前做可行性评估（[`M5-pending.md`](M5-pending.md)） |

**O-1 的边界**：登记表只覆盖「跨函数存活」的对象；函数内局部量、单语句临时对象不登记（[`OWNERSHIP.md`](OWNERSHIP.md) §四
列了不登记项及理由）。`Node` 本体是 `calloc` + `ast_release_flush` 显式释放，**不在** Arena 里——登记表 §二.4 单列，
不许用「Arena 管所有节点」概括。

**S-1 的口径**：账本与提交说明里出现「ASan/UBSan 0」时必须写明测的是 `trirv_cc` 自身
（[`ADR-51`](ADR-51-TYPE-TERMINAL.md) §8.5 的更正；[`ADR-53`](ADR-53-MEMORY-SAFETY-STANCE.md)「口径更正」表）。
三进制 guest 环境做 ASan 需要影子内存映射、9-tryte 红区、tryte 级插桩、guest 运行时库、三进制栈回溯五件重设计，
是独立子系统；最小可行三步见架构页 §八。
