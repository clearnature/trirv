# M4 线程文档（现场指针 / 只读任务 / 状态校准）

> **口径（BASE-A3，2026-12-22）**：本页的通过/覆盖/完成均为**语料内已测**（所列套件与提交），不代表全语言正确；
> 口径与证据表见 [`arch/silent-miscompile-catalog.md`](arch/silent-miscompile-catalog.md) §6。

**开工先读**：本页 + [`M3-M4-PARALLEL.md`](M3-M4-PARALLEL.md)（§三 M4 线、§十二看板 M4 行）+ [`M4-pending.md`](M4-pending.md) + [`rfc/RFC-M4-01-异常展开终结节点.md`](rfc/RFC-M4-01-异常展开终结节点.md)。
**领地纪律**：M4 批只改 `cpp/`、`tests/trirv_cpp_*`、`tests/routeb_golden.py`、`tests/selfhost_l2*.py`、`docs/M4*`；共享契约（`cc/type.[ch]`、`cc/hir.[ch]`、typed-hir.md 节点清单）只有 M3 侧提交能改且必须引用已受理的 RFC；台账铁律：M4 分支永不写 `docs/progress-ledger.json`。

## 一、现场指针（2026-12-20，按仓库实测校准；X1-T2-a 单继承虚表 / RTTI 已推送 + 字节恒等契约纪律五机制；同日晚完成度审核校准 [`arch/m3-m4-completion-audit.md`](arch/m3-m4-completion-audit.md)）

| 项 | 值（实测） |
|---|---|
| 主线状态 | **M4-01…M4-07 全部已合流**（`0bf4ab3`、`9205158`、`adf4b27`、`9eadbd4`+`487ce0b`、`487ce0b`、`cf3cb61`、`8b35678`）；**X1-T0a/T0b 已落地并推送**（`4eb4f94`/`6a7055e`/`643db93` + 段 26 R-2 修复 + **段 27 审计响应 7 笔**，RFC-M4-02）；远端 `b68d41d`（第二十九段聚合体 ABI 收官 + **第三十段 242 套 616.3s（X1-T1 单继承收官）** + **第三十一段 242 套 613.3s（RFC-M4-03 H_INCDEC）** + 第三十二段 242 套 555.0s（T1p char/bool 成员）+ **X1-test66 值位置复合赋值（CADD/CSUB）实现批收口——X1 全覆盖 513/513 = 100.0%、cpp_ir_dual 695/0**；段 33 已推 `283fd84`；**段 34 已推 `80b61a3`（2026-12-20，pre-push 全量 245 套 525.9s 245/0）**：X1-T2-a 单继承虚表 / RTTI 直出（`65278d2`）+ 机制② 首轮修复与五机制套件 / 工具（`d53203f`）+ docs 两笔（`1adc5a2` 极简证明内核入蓝图 / `80b61a3` 契约纪律）；cpp_ir_dual **934/0**；远端 `80b61a3`）；**段 35 已推 `f336c7a`（2026-12-20，两次 pre-push 全量 245 套 619.0s / 591.0s 均 245/0）**：cc.c 发射器小批 ①②（`0992224`：值位置复合赋值 `hr_emit_compound_raw` 重写为旧路径 `eval_store` 决策树镜像——`DEF-HIR-CVAL-DEREF-01` / `CONST-01` / `PTR-01`；sret 返回调用 `DEF-HIR-RET-SRET-CALL-01`；X1 生产端 `DEF-X1-CADD-TY-01`；门禁理由 71 → 69）+ 覆盖矩阵 ❓ 格子探针回填（`f336c7a`）；`hir_dual` **1141/0**、`cpp_ir_dual` **1178/0**；远端 `f336c7a`；**T2-b-0 已落（2026-12-20）**：模式 0 多基九面根修
（基路径取代「单个直接基下标」）+ 切片 E0 止血 + 红锁 `tests/cpp_mode0_golden.py`（47 例 × 三面同值，基线 67 FAIL → 143/0）；
不动 `cc.c`，语料 130 文件降级 C 逐字节不变；T2-b 盘点 `ec92ff4`；**段 36 已推**（`66d8a02`：pre-commit fast 226 套 280.6s 226/0、
pre-push 全量 246 套 628.8s 246/0；回填 [`PUSH-SEGMENT-36.md`](archive/push-segments/PUSH-SEGMENT-36.md)）；**T2-b-0b + T2-b-1 已落（2026-12-20）**：模式 0 的 `this` / 引用面根修 + X1 非虚多基直出（STRUCT 行嵌套镜像；`cpp_ir_dual` **1484/0**，PIN 43/227/3955；门禁漏放 20 → 0）；见 `arch/x1-t2b-recon.md` §六″；**段 37 已推**（`5a610be`：pre-commit fast 226 套 296.3s / 297.0s 均 226/0、
pre-push 全量 246 套 642.9s 246/0；回填 [`PUSH-SEGMENT-37.md`](archive/push-segments/PUSH-SEGMENT-37.md)）；**T2-b-2 盘点 + 2a 已落（2026-12-20）**：盘点 `arch/x1-t2b-recon.md` §六‴
（消费端就绪度逐例过裁决器：语料带附加虚表 3 文件全走 HIR、黄金带虚 20 例 13 就绪 / 6 嵌套 `E_ctor` 回退 / 1 调用结果作接收者
= C 前端缺口且 X1 一致拒；两处混合链生成器的替换形态已过裁决器）；2a = 非嵌套带虚多基直出（附加虚表 GLOB / thunk / ctor
附加表块 / `__dc_N` owner 形 / 虚调用接收者调到虚根；`cpp_ir_dual` **1628/0**，PIN 45/245/4305；`cpp_mode0_golden` 77 例
311/0）；同日先于 2a 单独成笔 `e3a3e9e` 修 **DEF-X1-PMEMBER-RECV-01**（单继承既有的 X1 静默错编：方法体内指针成员作调用接收者
传地址不传值；`cpp_ir_dual` 1502 → 1646/0）；见 §六⁗；**段 38 已推**（`633a989`：六笔——A `e3a3e9e` / B `1d0fa5f` / C `98814aa` / M5 docs `363c207` / E `ae818cd` / D `633a989`；pre-commit fast 各 226/0，pre-push 全量 246 套 637.5s 246/0；回填 [`PUSH-SEGMENT-38.md`](archive/push-segments/PUSH-SEGMENT-38.md)）：三个既有缺陷各自成笔——`DEF-MB-ISANCESTOR-01`（`dynamic_cast` 可接受集 / catch 匹配集只沿位 0 链）、`DEF-LOWER-STORE-SHADOW-01`（**单继承、无异常的静默错编**：内层同名声明被解析到外层 RAII 存储，X1 两轨字节相同一起错）、`DEF-EH-CM-DROP-01`（catch 匹配表超限静默丢条）；`cpp_ir_dual` **1688/0**，`cpp_mode0_golden` 92 例 367/0；M5 证明内核定位按两次审计更正（可计算见证是路线灵魂；纯文档，不阻塞主线）；下一步 T2-b-2b（嵌套：先换模式 0 两处生成器，开工前只读盘点）→ T2-b-3 → T2-b-4 |
| W1b 换底 | **已合流**（`9eadbd4` + `487ce0b`）：`cpp/c/cpp_types.h:14` `typedef Type CType;`，`cpp_types.c` 构造函数走 `type_basic/ptr/ref`；census **C 0 / D 0**（总 412：A 84 B 73 E 255）；「W1b 未开始 / 只读盘点」不成立 |
| RFC-M4-02 | **已受理（2026-12-17 M3 侧复核通过，条件绑定实现批次）；T0a/T0b-1/T0b-2 已落地**（`4eb4f94`/`6a7055e`/`643db93`：模块装载器 + gen_func_hir + 生产者 27 文件/124 函数 + 准入门禁 `cpp_ir_gate.c` + `hirl_shape_ok`；`tests/cpp_ir_dual.py` **1178/0**：聚合体 ABI + X1-T1 单继承 + T1p char/bool + RFC-M4-03 值位置 ++/-- + X1-test66 值位置复合赋值 CADD/CSUB + **X1-T2-a 单继承虚表 / RTTI**（test24/27/32/33）+ 机制② 首轮 10 条 + 发射器小批 32 条（值位置复合矩阵 21、sret 返回 11）+ 矩阵 ❓ 格子 9 条合成正例，全形态字节恒等，MODULES **42 文件/220 函数/3856 节点**）；**X1 全覆盖收口 513/513 = 100.0%**；T2-a 已落地（`65278d2`）；T2-b（多基 / thunk / 虚根）待后续批——前置已清：五机制已建（`d53203f`）、矩阵 ❓ 格子已探（`f336c7a`）、降级 C 的 test43/44/53 在 C 前端 HIR 路径上 HIRFN 全 1（消费端就绪、不动 cc.c）；模式 0 多基缺陷已于 **T2-b-0 根修**（探针从五面扩到九面：另含 `DEF-MB-DCAST-OWNER-01` / `DEF-MB-DERIVED-VTBL-01` /
`DEF-MB-ABSTRACT-01`，类值切片 `DEF-MB-SLICE-01` E0 止血；盘点 `arch/x1-t2b-recon.md` §四）；**T2-b-0b**（同日）：`this` 的静态类型是对象类型 → `sema_note_upcast` 对它直接返回，`takeB(this)` / `return this` / 成员初始化清单 `pb(this)` / 基类引用绑定全部漏注记（四面），加 ctor 引用实参取地址（单继承即有）与显式 `this->` 继承成员的括号；**T2-b-1 已落**：X1 非虚多基直出——STRUCT 行按降级 C 结构体嵌套镜像（平铺给不出装载器要的 `struct(B)` 字段）、`ir_subobj` / `ir_member_base` / `ir_root_base`、多基析构、new 声明上转、门禁五条撤除；`cpp_ir_dual` 1484/0（MODULES 43 文件/227 函数/3955 节点 + 42 个多基 SYNTH + 8 个单继承面）；**T2-b-2a 已落**：非嵌套带虚多基
直出——附加虚表 `X_vt<seq>`、thunk、ctor 附加表块、`__dc_N` owner 形、虚调用接收者调到**虚根**子对象（模式 0 的 `recv_hop(…, rn, root)`）、
ptr(void) 调用结果作 MEMBER 基址补强转、「虚根」判据收紧；`cpp_ir_dual` 1628/0（MODULES 45 文件/245 函数/4305 节点，test44 / test53
入集，+22 个带裁决器钉的 SYNTH）；**T2-b-2b 已落（`1ba5d33`，2026-12-20）**：嵌套虚根直出——12 个嵌套例翻放行 + 新增 20 例；黄金 X1 面加严（X1′ = VM 实跑、X1″ = 两轨 `.trv` 逐字节相同）抓出 `DEF-X1-OWNSLOT-NESTED-01`（矩阵 #102）；`cpp_ir_dual` **2006/0**（MODULES 45 文件 / 245 函数 / 4305 节点）、黄金 134 例 789/0（X1 钉 124 放行 / 10 拒收）；下一步 T2-b-3（虚根；**2026-12-20 裁决暂停**）→ T2-b-4；
受理条件见 RFC §七 |
| RFC-M4-01 | **已受理（2026-12-14 重提后复审通过，条件绑定实现批次）**——不是「被打回待补齐重提」；§六打回 → §七补材料 → §八受理。实现未开始（RFC 索引落地提交 `——`；`cc/hir.h` 无 `H_S_UNWIND`/`H_S_CATCH`；无 `tests/cpp_eh_dual.py`） |
| X1 合同 | 已冻结（`95efa97`，[`arch/x1-contract.md`](arch/x1-contract.md)）；**T0a/T0b 已落地（RFC-M4-02）**：`TRV_CPP_IR=1`（生产者 `cpp/c/cpp_ir_*.c` + 准入门禁 `cpp_ir_gate.c`：生产者接受面 = C 前端 HIR 准入选件镜像 + 装载器校验三条从严——T4/T9/T2 指针操作数、聚合体赋值、负 case 标签）→ `.hir` → `trirv_cc --hir`（模块装载器 + `gen_func_hir` + `hirl_shape_ok`）；27 文件/124 函数/2195 节点两轨 `.trv` 逐字节相同；前置 `hir_dual` 覆盖 **95.7%**（491/513）；条件 4 = 行数模型上界×1.2 + 绝对峰值 ≤48.5% 逐批实测在闸；**措辞修订（2026-12-20 用户裁决）**：逐字节相同**除显式登记的白名单**——三种不一致 (a) 模式 0 自己错 / (b) 镜像不全 / (c) 两轨都对但字节不同分开归类、四方向盲区、五个发现机制见 [`arch/byte-identity-contract.md`](arch/byte-identity-contract.md)；准入门禁拒收理由逐条登记在 `tests/cpp_ir_gate_negative.py`（变异自证；首轮 71 条，发射器小批 ①② 后现存 69 条；
T2-b-0 把「上转型取地址」条款的判据从 `up_base` 改为 `up_n`，理由文本不变、登记不增；**T2-b-1 销三条**「继承成员路径 / 上转型取地址 / 多基接收者」——现存 NEG / SHADOW / DEAD / INTERNAL 合计 114 + XFAIL 1（`--red` 145/0、`--holes-red` 116/0）；T2-b-1 的教训「两轨字节相同 ≠ 结构前提成立」见契约文档） |
| X2 | T1/T1p/T2 分级开闸（5+7+6 例）；**W3.7a 默认直出完成（2026-12-22，`5abf9dc`）**：`tricpp` 默认 Typed-HIR（`TRV_CPP_IR=0`/`--text` C 文本逃生舱），`tests/x2_default_direct.py` 31/0、隔离 worktree 全量 284/284（925.9s）、heap 31.75%；**W3.7b 删目录完成（`7ab0e54`）**：`cpp/src`+`transpiler.py` 删除，冻结套件含 `--red` + 全量 284/284（924.2s）全绿 |
| W4 | oracle 已冻结（`cecf8b4`）；W4a Python 引用已收（`tools/audit_iter.py` 需 `TRV_LEGACY_PY_FRONTEND=1`）；**W3.6 已完成活对照解耦（2026-12-22）**：预审 12 套 + 清单外 4 套与 9 工具切到 Golden 冻结快照/C 前端（详见 [`arch/w3.6-live-oracle-decoupling.md`](arch/w3.6-live-oracle-decoupling.md)）；**W3.7b 已删除 `cpp/src` + `transpiler.py`（2026-12-22，`7ab0e54`）**：归档标签 `archive/pre-w4-python-oracle @ b3723f7` 保留；**机制更正（2026-12-18 晚审计）**：W4 删的是 Python 前端，C 文本路径（cpp/c mode 0）W4 后仍在；聚合体 ABI 进 X1 完成范围（用户裁决推翻「X1 之后」）卡的是 X2 之后的 C 文本路径退役，不是 W4 本身 |
| M4-pending 真缺口 | **W3.8 已清零：仍归 M4 的 14 项 14/14 销项（2026-12-23，`c62bfc6` 实现笔 + 终验收口）**；`N-M4-1..4` / `G-M4-1..3` / `G-M4-4` C 侧按 2026-12-14 裁决转 M3（M4 14 项之外，M3-10 已收官）；17 份 EH TU 按 RFC-M4-01 路径 B 在 `M4-pending.md` §待做（M5）逐份登记；逐项图/不变量/矩阵证据见 [`M4-pending.md`](M4-pending.md) §W3.8 销项证据、[`arch/w3.8-m4-pending-closure.md`](arch/w3.8-m4-pending-closure.md) |
| 堆 | 发射器小批 ①② 批 gate_fast 实测 **23,188,977 = 46.1%**（cc.c 20,409 行不变，sha16 `0f9646be6a4f87db`；账本 227；T2-b 不动 cc.c——降级 C 已在 HIR 路径上逐字节恒等，
T2-b-0 实测亦未动 cc.c）；此前 T2-a 批 23,193,045 = 46.1%（cc.c 未动，sha16 `4c267358e86acdd3`；机制② 修复只动 cpp/c，不在测量面）；此前 X1-test66 批 23,192,730 = 46.1%（较账本 224 降 238,248——hr_emit_store_stmt 拆分与单次求值重构改变分配形状；cc.c 20,409 行 sha16 `4c267358e86acdd3`；48% 触发堆优化预案评估——off[] 913k / TypeCtx intern / IR 节点池化，留 T2 期） |
| **三个覆盖率口径**（2026-12-20 审核定口径；**禁止再写成单一「100%」**） | (a) **C++ 直出 IR**（`TRV_CPP_IR=1`，生产者 `tricpp`）：77 条正例语料整文件直出 **60 / 77 = 77.9%**（不降 17 = 带异常处理的 TU 17；去异常 **60 / 60 = 100%**；2026-12-22 W3.3 收口 test23/29/77）。(b) **C 前端 IR 路径消费降级 C**（`TRV_HIR_EXPR=1`）：**513 / 513 = 100.0%**，两轨不等 0。(c) **C 前端 IR 路径消费一般 C**（`tests/corpus` / `tests/matrix` / `cc/*.c` / `cpp/c/*.c`，按对象文件）：**607 / 2,010 = 30.2%**，开启后 106 份可编文件 105 同 / 1 处等价差异 / 0 崩溃（审核时 606 / 2,006、100 同 / 5 异 / 1 段错误，矩阵 #103–#106；2026-12-20 修复批次 H1 / H3 / H2 之后，见审核页 §十）。C 前端的 IR 路径是选择启用，默认编译与自举不走它。详见 [`arch/m3-m4-completion-audit.md`](arch/m3-m4-completion-audit.md) §二 |

## 二、原子任务表（F3-a 期间 M4 只做只读，不写代码）

| ID | 任务 | 状态 | 产物 / 判据 |
|---|---|---|---|
| **M4-T1** | 状态校准：看板 M4-08 行旧读数、`arch/x1-contract.md` 旧 4.5%、RFC 状态表述、`M4-pending` 状态对照 | 已落（2026-12-17 S3 校准） | 只改事实不改排期规则；校准值写 489/513 = 95.3%、RFC 受理/实现未开始、W1b 已合流 |
| **M4-T2** | RFC-M4-01 实现预备审计（只读） | 本批（docs） | 新建 [`arch/rfc-m4-01-impl-preflight.md`](arch/rfc-m4-01-impl-preflight.md)（≤200 行）：生产者落点（`cpp/c/cpp_lower_eh.c`/`cpp_lower_eh_stmt.c`）、消费者落点（`cc/cc.c` 语句分派、`cc/hir.c` 规格表、`H_STMT_BASE+32/33` + `hir_unwind` 宏）、T3 语料清单与 `tests/cpp_eh_dual.py` 设计、verify 锁两行 + `--red`、堆预算与实测方案；不写实现代码 |
| **M4-T3** | M4-pending 真缺口盘点（只读） | 本批（docs） | 新建 [`arch/m4-pending-audit.md`](arch/m4-pending-audit.md)：逐项标「已做 / 已转 M3 / 真待做 / 阻塞于 X1」 |
| M4-09（后置） | RFC-M4-01 同批实现（生产者 + 消费者） | 待触发 | 前置 F3 已满足；**硬约束见 §三之二**；须同一提交带 `RFC-M4-01`、`cpp_eh_dual.py` 启用断言 + 字节恒等、verify 锁两行、失败回滚 |
| M4-10（后置） | X1 实现（`TRV_CPP_IR=1` IR 直出，T0→T1→T1p→T2 逐字节） | T0a / T0b / T1 / T1p / T2-a / T2-b-0…2b / T2-b-3 已落地；降级 C 在 C 前端 IR 路径上的回退为 0（`x1_preflight` 513/513，2026-12-22 实测）；**余 T2-b-4（dynamic_cast 右值源）未做 = 当前子集外开放项（M5/M6 追踪，不进 W3.8 14/14、M4 当前子集不含）** | T0：27 文件/124 函数/2195 节点两轨逐字节相同，`cpp_ir_dual` **541/0**（钉死 + 43 合成正例 + 裁决器 + 三组负例 + 变异红 + 130 语料扫描）；准入门禁 `cpp_ir_gate.c`（接受面 = 准入选件镜像）；堆 45.90%；当时读数；现状见 §一「三个覆盖率口径」行 |
| M4-11（后置） | X2 分级开闸（T1/T1p/T2） | 阻塞（历史状态：仅指 T2-b-4 右值源 = 当前子集外开放项，M5/M6 追踪，不进 14/14） | T2-b-4 未做；不改变 M4 当前子集收官口径 |
| M4-12（后置） | W4 删 `cpp/src` + `transpiler.py`（独立批） | **已完成（2026-12-22，`7ab0e54`）** | W3.6 对照产线解耦 + W3.7a 默认直出全绿推送后，W3.7b 零引用扫描（活跃引用 0）+ 物理删除 `cpp/src` 7 模块 6,292 行 + `transpiler.py` 58 行；冻结套件含 `--red` + 隔离全量 284/284（924.2s）全绿；归档标签 `archive/pre-w4-python-oracle` @ `b3723f7` 保留 |
| M4-13（后置） | M4-pending 真缺口（N-M4-5 musl / N-M4-6 C23 / N-M4-7 调试 / G-M4-4 C++ 侧 / 图与矩阵） | **已完成（W3.8，2026-12-23，`c62bfc6`）** | 14/14 项三对应齐：图 `m4-c23.md`/`m4-float-dataflow.md`/`m4-musl-boundary.md`/`abi-boundary.md`/`m4-debug-pass.md`；不变量 `INVARIANTS.md` §四；矩阵 `matrix/c23.c`/`float.c`/`abi_callconv.c` + `tests/cc_matrix.py` 167/0；新锁 `musl_boundary_lock.py` 8/0（`--red` 5/0）、`debug_info_boundary_lock.py` 6/0（`--red` 4/0）；`M4-pending.md` §W3.8 销项证据逐项锚点 |

## 三、M4-pending 真缺口（摘要；逐项对照见 [`arch/m4-pending-audit.md`](arch/m4-pending-audit.md)）

| 项 | 状态 |
|---|---|
| 图 1 C23 特性阶段分布 / C23 关键字语义不变量（N-M4-6） | **已销（W3.8）**：`docs/arch/m4-c23.md` §1/§2；`tests/matrix/c23.c` 12 形状；`c11_c23_cc.py` 40/0、`c23_features_diff.py` 63 例 |
| 图 2 浮点数据流 / 浮点折叠一致（N-M4-1 / G-M4-1） | 数据流 **已销（W3.8）**：`docs/arch/m4-float-dataflow.md` + `matrix/float.c` 10 形状；浮点折叠一致归属 **转 M3 F4/F1**（M4 14 项之外） |
| 图 3 musl 边界 / N-M4-5 不污染核心 | **已销（W3.8）**：`docs/arch/m4-musl-boundary.md`（`MUSL-IF-1..6`）；`tests/musl_boundary_lock.py` 8/0（`--red` 5/0） |
| 图 4 ABI 边界独立成页 / 调用签名匹配（N-M4-2 / G-M4-2） | ABI 页 **已销（W3.8）**：`docs/arch/abi-boundary.md`；调用签名匹配转 M3 F4（`cc_hir_f4_lock.py` 25/0） |
| 图 4 sret 类型一致（N-M4-4） | 转 M3 F4 T8（`cc_hir_f4_lock.py` 25/0）；W3.8 `matrix/abi_callconv.c` 形状补齐 |
| 图 4 `.trvo` 解码一致（N-M4-3 / G-M4-3） | 转 M3 F4（`cc_trvo_link.py` 57/0 + `trvo_e2e.py` 36/0） |
| 图 4 调试信息与优化 Pass 交互（N-M4-7） | **已销（W3.8）**：`docs/arch/m4-debug-pass.md`；`tests/debug_info_boundary_lock.py` 6/0（`--red` 4/0） |
| 形态矩阵（浮点 / C23 / ABI） | **已建（W3.8）**：`tests/matrix/float.c` / `c23.c` / `abi_callconv.c`；`cc_matrix.py` 167/0 |
| 性能待办（`type_compatible` 结构化回退） | 记档，不预建缓存 |

### 三之二、RFC-M4-01「条件绑定实现批次」的硬约束（实现前必读）

「受理（条件绑定实现批次）」不是「可以分批做」：以下五条是合并前提，任一不满足即回滚该批。

| # | 约束 | 说明 |
|---|---|---|
| 1 | **生产者 + 消费者同批** | `cpp/c/cpp_lower_eh*.c`（M4 侧生产者）+ `cc/cc.c`、`cc/hir.c`（M3 侧消费者）**不能分两笔提交**；一个 commit 同时含两侧改动 |
| 2 | **同批提交带 `RFC-M4-01`** | 提交信息里带 RFC 编号作批次标识（`git log -1 --format=%B` 可核） |
| 3 | **不得降级为 terminate** | 必须真的构造 `H_S_UNWIND` / `H_S_CATCH` 终结节点并走双轨；「terminate 也算过」不接受 |
| 4 | **失败整批回滚** | 任一门禁失败 → 回滚整个批次，不得只留一侧或部分文件 |
| 5 | **`cpp_eh_dual.py` 启用断言 + 字节恒等同时为绿** | 与 `hir_dual` 同款防假绿：unwind/catch 计数断言（直出侧真的构造了节点）+ 两条路径最终 `.trv` 逐字节相同；禁止只测一轨 |

另：契约面按 E 形态定形（独立枚举 `H_STMT_BASE+32/33` + `hir_unwind` 宏）——**不扩 `HirStmtOp`、不新增构造器函数符号**（§七-1 实测两种形态各 +840k 台阶，否决）；堆按三类预算数字实测记账，超 F2-b 剩余预算或峰值 ≥49% 停下回报。详见 [`rfc/RFC-M4-01-异常展开终结节点.md`](rfc/RFC-M4-01-异常展开终结节点.md) §七/§八与 [`arch/rfc-m4-01-impl-preflight.md`](arch/rfc-m4-01-impl-preflight.md)。

## 四、门禁（M4 批）

- 每个代码批：Golden 130（`tests/routeb_golden.py` 20/0）、census（`tools/cpp_ctype_census.py` C/D 0）、`selfhost_l2_tcc.py`（77 正/53 反/0 FAIL）、diffid 48/0 + 4/4 + ASan 0、L3 26+/固定点、`std_lock`、快车道。
- RFC-M4-01 实现批另加：`tests/cpp_eh_dual.py` 启用断言（unwind/catch 计数）+ 逐字节恒等；terminate 负例（`test46d_try_nocatch` main 134）；`tests/cc_hir_verify_lock.py` 两行规格 + `--red`。
- 只读批（本批）：只验文档存在、锚点、无代码改动（`git diff --stat` 无 `.c/.h`）。

## 五、更新规则

1. 每批 M4 改动：看板 M4 行状态/提交/读数、对应报告页、必要时的 `docs/M4-pending.md` 销项。
2. 只读批不改代码、不进 `progress-ledger.json`（台账铁律）。
3. RFC 状态流转：文首状态行 + `docs/rfc/README.md` 索引同批更新；实现/验证提交必须由 M3 侧发且带 RFC 编号。
4. 同步点（S4 前）跑跨线联合门禁并刷新四份台账（`INVARIANTS.md`、`hard-gates.md`、`M4-pending.md`、`M3-M4-PARALLEL.md`）。
