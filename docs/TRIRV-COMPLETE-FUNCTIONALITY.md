# TriRV 完整功能目标与阶段契约（P0，2026-12-04）

本文冻结“完整功能”的目标边界、分层、ABI 与阶段验收。后续 P1–P8
均以此为唯一口径；未列入的能力不得用“语法接受”冒充“语义完成”。

> **口径（BASE-A3，2026-12-22）**：本页「已完成 / 100% / 全绿」均为**语料内已测**（各阶段列明的语料与套件，
> 历史提交口径保留），不代表全 C/C++ 或任意输入已正确；当前总验 281/281（隔离 worktree `push_w51b @363556e`，
> 933.9s，日志 `tmp/push-full-20261222-w51b.log`）。口径定义与证据表见
> [`arch/silent-miscompile-catalog.md`](arch/silent-miscompile-catalog.md) §6。

## 1. 完整功能的定义

“完整”= **声明目标集全覆盖 + ABI/运行时/格式自有闭环**，不是
“所有 ISO C / GNU 扩展”。

### 1.1 目标集（纯三进制主线）

- C89/C99 主体：声明符、typedef、函数类型/指针、数组、结构体/联合、
  枚举、VLA、`_Complex`、`long double`（TF40）。
- C11 实用子集：`_Generic`、`_Static_assert`、`_Alignas`、匿名
  struct/union。
- C23 目标集（不含二进制值语义）：`nullptr`、`typeof/typeof_unqual`、
  `constexpr`、标准属性、数字分隔符。
- 运行时：guest libc 子集、TF40、`_TritInt`、`bignum_tri`。
- 格式：TRVOBJ 内部可重定位格式；自有 ELF 对象/loader 为可选部署项。

### 1.1a 可选二进制兼容分支（不阻塞主线）

- `_BitInt(N)`（2^N 语义）、二进制位域、二进制 C ABI；
- `_BinBig` 多肢二进制运行时（仅兼容分支）；
- 外部 GNU ELF loader/ld 互操作。
- 这些能力可由 tri-tcc 第二列保留/验证，不作为 trirv_cc 主线发布阻塞项。

### 1.2 明确非目标

- GNU `ld` 直接链接 TriRV 目标（需外部注册 e_machine/reloc）；
- 完整 POSIX/线程/`_Atomic` 全语义；
- 任意外部 ELF ABI 互操作；
- 把 VM 改成二进制硬件；TriRV 执行层仍是三进制；
- 把 `_BitInt`/位域塞进普通 `int` 语义或热路径。

## 2. 分层与表示

| 层 | 规则 |
|---|---|
| 执行层 | 三进制：trit / tryte(243) / 45-trit 字 |
| 原生表示层 | 十二进制；base 3 仅作执行层记数 |
| 十进制 | 只允许 C ABI/oracle/外部引用；不得进入原生输出 |
| 原生大整数 | `_TritInt(N)`（3^N）、`bignum_tri`（base 3^13） |
| 二进制兼容 | `_BitInt`/位域/`_BinBig` 仅可选分支；与 `_TritInt` 严格分离 |

## 3. ABI 口径

- `char`=1 tryte；其余标量/指针=9 tryte；默认 9 对齐。
- struct/union 成员按类型对齐；默认最大对齐 9。
- VLA：栈向上生长；基址=旧 SP，栈顶=新 SP，作用域恢复用栈顶槽。
- `_TritInt(N)`：三进制字段，值域 `3^N`，按 trit 打包/截断；
  与 `_BitInt` 的 `2^N` 语义严格分离。
- `_Complex float/double`：两个 TF40 字（实部、虚部），9 对齐。
- `_BitInt`/位域/`_BinBig` 的 ABI 只在可选兼容分支定义，不进入主线 ABI。

## 4. 阶段与验收

| 阶段 | 内容 | 验收 |
|---|---|---|
| P0 | 本契约 + WBS | 文档冻结；测试清单入册 |
| P1 | `trirv_cc` Type ADT + declarator + 布局/类型规则 | 现有 e2e 全绿；与 tri-tcc 差分 0 分歧 |
| P2 | `trirv_cc` 主路线切换 | 默认 strict；strict 子集 100%；Python 仅显式 `TRV_CC=py`/`TRV_CC_STRICT=0` 并记录 |
| P3 | VLA（trirv_cc 对齐 tri-tcc；三进制长度/栈） | 已完成：VLA/VMT 双前端 15 项（N 维，内层 ≤8；155/155） |
| P4（可选） | 位域：二进制布局，仅兼容分支 | 若启用：8/16/32/64 单元一致 |
| P5 | `_Complex`（TF40 pair，非二进制语义） | 已完成加减轻量：pair ABI/add/sub 10 项；乘除后续 |
| P6（可选） | `_BitInt≤64` trirv_cc 对齐 tri-tcc | 若启用：1..64 双前端一致 |
| P7（可选/暂缓） | `_BitInt 65..4096` + `_BinBig` | 非纯三进制主线；单列兼容分支 |
| P8 | C23/libc/自有 ELF psABI；外部 GNU 单列 | 已完成复核：ET_REL/linker 闭环；tri-tcc C23 18/18；trirv_cc C23/libc 缺口清单入档；GNU 互操作非目标 |

每阶段必须：清重建、产物哈希、全量门禁、差分证据；不得跳阶段。
P4/P6/P7 只在兼容分支启用，不作为纯三进制主线阻塞项。

## 5. 原子任务（TDD 顺序）

### P0
- P0.1 目标集/ABI/非目标冻结（本文）。
- P0.2 测试矩阵登记：每阶段新增套件名、输入、期望、oracle。
- P0.3 失败即红的门禁占位；不允许 SKIP 冒充 PASS。

测试矩阵（已登记）：
| 阶段 | 套件 | oracle |
|---|---|---|
| P1 | `tests/cc_type_unit.py` | 独立 `Type` ADT 单元断言 |
| P3 | `tests/tcc_vla.py` + trirv_cc VLA 套件 | tri-tcc VLA / c-testsuite |
| P6/P7 | `tcc_bitint` + trirv_cc `_BitInt` 套件 | Python int/GMP |

### P1
- P1.1 `cc/type.[ch]`：`TypeKind`/`Type`/`TypeCtx`/interning。
- P1.2 构造与布局：basic/ptr/array/func/struct/union/enum/bitfield/
  bitint/complex/VLA。
- P1.3 类型规则：compatible/promote/usual arithmetic/assign convert。
- P1.4 declarator 解析：指针/数组/函数/位域/VLA/限定符/抽象声明符。
- P1.5 AST/表达式迁移 `Type*`；字符串类型 shim 逐项退场。
- P1.6 删除 `expr_type_adt` 的“未知按 int”兜底；类型错误必须诊断。

执行记录：
- 2026-12-04：P1.1–P1.3 + P1.4a（独立 declarator parser）已实现，
  `tests/cc_type_unit.py` 通过；commit `7c9a8d5`。
- 2026-12-04：P1.4b 生产布局接入完成——`type.c` unity include；
  `ty_bytes_w` 的 struct/array 走 Type ADT（标量保留原生快路径）；
  `struct_type_cb` 占位+complete 支持自引用；`trirv_cc` L3 自编译、
  深度/回审恢复。新增 `cc_type_fuzz.py`（随机 struct/数组/
  `__tint2` 布局，Python oracle），门禁 150/150。
- 2026-12-04：P1.4c 声明/typedef 类型 canonicalize——`canon_type` 经
  Type ADT 生成规范类型串；struct tag 改为 ADT 持有副本（修复
  `struct \x01` 悬垂）；新增 `cc_type_decl.py` 6 项；门禁
  151/151。注意：`parse_decl` 的 token 流仍手工解析，尚未替换为
  `decl_parse`。
- 2026-12-04：P1.4d `decl_parse` 接入生产 `parse_decl` 的复合声明符
  （指针/多维数组）；函数指针/块内原型仍走旧路径；简单标量/单指针
  留旧路径以避免自举 codegen 漂移。修复 Type ADT 多维数组顺序
  （外层维度在前），multiarray 15/15、深度 12/12。
- 2026-12-04：P1.5 起步——`Node.dtypes_adt`、`Global.adt`、`LocVar.adt`、
  `Member.adt` 已填充；`TRV_TYPE_ASSERT=1` 在 global_add/collect_decls
  校验 ADT size 与字符串 ty_size 一致；新增 `cc_type_ast.py`。
- 2026-12-04：P1.5 表达式迁移——`expr_type_adt` 覆盖 N_VAR/INDEX/MEMBER/
  DEREF/ADDR/ASSIGN/CALL/UN/BIN；`addr_of` 的 N_INDEX 用
  `type_base`/`type_size`；eval 的 N_INDEX/N_MEMBER/N_DEREF 走
  `load_mem_t`。`LocVar`（含形参）/`Global`/`Member` 的 adt 已填充，
  `N_VAR` 在 adt 缺失时回退 `type_from_string`。修复自举 stage1 上
  「同一表达式先写 `n->dtypes` 再把它作为 call 实参」读到 NULL 的
  求值敏感点（显式分步）。152/152 全绿，L3 stage1 自编译 PASS。
- 2026-12-04：P1.5 收尾——`load_glob`/`store_glob` 切到
  `load_mem_t`/`store_mem_t`；`addr_of` 的 N_MEMBER、赋值/自增、
  `sizeof`、分支比较全部改走 `expr_type_adt`；新增
  `type_struct_info`（ADT 结构体字段直查，去 `member_find` 字符串
  依赖）；**字符串 `expr_type` 已删除**，`expr_type_adt` 成为唯一
  类型视图。`type_from_string` 仍是外部字符串输入/兼容桥（声明与
  cast 字符串），不是表达式类型判定路径。152/152 全绿，L3 PASS，
  cc 双编译器回审 43/43。

### P2
- P2.1 `TRV_CC_STRICT` 默认；Python fallback 仅显式请求。
- P2.2 现有 e2e/差分/ABI 全绿；覆盖率清单归档。
- P2.3 主路线文档与 tri-tcc 角色切换。

执行记录（2026-12-04）：
- P2.1 已落地：`trirv_cc_backend` 未设置 `TRV_CC_STRICT` 时默认 strict；
  `TRV_CC_STRICT=0` 才允许回退 Python（stderr 一次 + `TRV_CC_LOG`）；
  `TRV_CC=py` 仍是显式参考实现。`run_all_tests --no-strict` 显式写 0；
  TDD §5.2 锁定“未设置→抛错 / =0→回退 / =1→抛错”三态。
- P2.2 已归档：`docs/archive/snapshots/P2-STRICT-COVERAGE.md`；全量 strict 152/152
  PASS（80.1s），后端日志 1025 次编译 = 1011 C + 14 显式负例/注入
  失败，strict 正例零回退。
- P2.3 已切换：`trirv_cc` C 后端=主路线；tri-tcc=第二列/ABI 与
  ELF/VLA/_BitInt 参考；Python 编译器=差分/对照参考，仅显式启用。

### P3 执行记录（2026-12-04）
- `trirv_cc` 局部 VLA 已落地：独立 `parse_vla_decl` 入口（`parse_decl`
  保持 P2 原样，避免自举 stage1 对帧/寄存器形状敏感而误编译）；
  1D/2D VLA，维度表达式运行时求值，基址按 9 对齐，size/stride/基址
  落隐式槽；`sizeof` 读运行时 size；VLA 形参退化为指针。
- 向上栈：分配抬高 SP；块退出按 scope 标记恢复 SP；`break`/`continue`
  经块标记栈回退到循环入口；`return` 由函数尾声 `s0` 恢复。
- 契约：`tests/vla_dual.py` 对同一 9 例分别跑 trirv_cc 与
  tri-tcc，exit code 双侧一致；`tests/cc_array_size.py` 更新
  “非字面量局部数组=VLA”预期。
- 边界：VLA 初始化器、三维及以上 VLA、`switch case` 内 VLA 生命周期
  未纳入本轮；负字面量维度诚实拒绝。
- VMT 形参：N 维 runtime VMT（内层维度 ≤8）在 prolog 从内层到外层
  逐层求值 `d[l]*stride[l+1]`，每层一个 stride 槽；支持
  `a[][m]`/`a[n][m]`/`a[][m][k]`/`a[n][m][k]`/`(*p)[m][k]`/4D，
  静态内维混合（`a[][5][m]`）；`sizeof(*p)`/`sizeof(p[0])`/
  `sizeof(p[0][0])` 读对应层行宽；`p±k`/`p-q` 用首层 stride。
- 局部 VLA 同步升到 N 维（≤8）：分配时逐层写 stride 槽，
  `a[i]`/`a[i][j]` 按深度取槽；`sizeof(a)`/`sizeof(a[0])`/
  `sizeof(a[0][0])` 正确；3D/4D 已测。
- 契约：`tests/cc_vmt_param.py` 18 项；双前端 VLA/VMT 18 项。
- 2026-12-07 补修（M2-3b）：解引用与指针运算此前取不到运行期步长（`(*p)[i][j]`、
  `(*p) + 1`、`&a[i] - a`、局部 VLA 的 `(*a)[j]` 等，至少自 M2-3a 收官起即错），步长表
  条目还会跨函数串用；现按「取下标 / 解引用 / 取地址 / 指针 ±」统一数深度，下标、
  `sizeof`、指针运算共用步长表，表按函数登记。套件增至 36 项（2026-12-07 晚补：非叶 + 纯运行期二维指针形参、循环内 VLA 作用域栈水位三形态、
  类型形态 VLA sizeof 的诚实拒绝负例；锁增 L4「自举源码 VLA 计数 == 0」）。
- 验证：全量 **155/155 PASS**（299.9s），L3 stage1 自编译逐字节恒等
  PASS，双前端 VLA/VMT 18/18。

### P5 执行记录（2026-12-04）
- `_Complex float/double`（含 `double _Complex` 拼写）映射为内部 pair
  `struct __trv_complex { double re; double im; }`（re@0/im@9，size 18，
  align 9）；复用既有 struct 按值参数/sret 返回 ABI。
- 支持：花括号 `{re, im}` 初始化、`__real__`/`__imag__` 读写、
  复数 `+`/`-`、复数拷贝、复数数组/指针解引用、按值传参/返回。
- 契约：`tests/cc_complex.py` 10 项（RED 0/10 → 10/10）；
  验证 pair stride=18、sizeof=18、加/减分量正确、sret 返回正确。
- 边界：乘/除法、`conj`、`_Complex` 标量初始化（`z=1`）与浮点
  字面量解析未纳入本轮；tri-tcc 仍拒绝 `_Complex`。
- 验证：全量 **154/154 PASS**（291.5s），L3 stage1 自编译 PASS。

tri-tcc VMT 形参根修（2026-12-04）：`int (*p)[m]` 的 VT_VLA 在声明符
内层 ref 链，旧 `func_vla_arg` 只看顶层、且数组符号在非 TYPE_NEST
时释放 `vla_array_str`，导致 prolog 的 stride 槽未初始化。修法：
`func_vla_arg` 递归检查内层 VLA；token 保存条件加入 TYPE_PARAM。
`tcc_vla.py` 新增指针到 VLA/全局维度/C23 typeof 3 项，12/12。

### P3–P7
按第 4 节顺序；每个特性先写 RED 测试，再实现，再双前端差分。

### P8
- P8.1 C23 剩余特性清单。
- P8.2 libc/ABI 缺口。
- P8.3 自有 ELF ET_EXEC/loader；外部 GNU 互操作单列依赖。

P8 执行记录（2026-12-04，`docs/archive/audits/P8-AUDIT.md`）：
- 自有 ELF：`tests/tcc_elfobj.py` PASS（ET_REL 对象 + reader/
  linker，两对象链接 exit 49）；`tcc_writer.py` PASS；`llvm-readelf`
  识别 ELF64 ET_REL、e_machine=243、完整节/symtab/rela；`.text` 与 TRV
  指令体逐字节一致。
- ET_EXEC + VM 直接 ELF loader **未实现且非主线目标**：VM 只加载
  TRV1/TRV2，`.elf` 是检查镜像；外部 GNU ld/loader 互操作因
  e_machine/reloc 未注册列为非目标。
- C23：tri-tcc 目标集 `tools/c11_c23_probe.py --strict` **18/18 PASS**；
  trirv_cc 主线实测 10 项 C11/C23 构造全部未实现（`_Static_assert`/
  `_Generic`/`_Alignas`/`nullptr`/`typeof`/`constexpr`/数字分隔符/
  二进制字面量/`[[attr]]`/`_Atomic`），作为 P8.1 backlog 入档。
- libc：c-testsuite 196 PASS + 24 精确分类（target_model 7 /
  honest_reject 2 / libc_gap 10 / host_abi 5），libc_gap 清单入档；
  musl/busybox 48、crt 29、real musl 11、guest ABI 11 全绿。

### P9 trirv_cc 主线补齐（第一批，2026-12-04/05）
目标：不改并行自举固定点的前提下补齐主线 C 编译面。每项都有契约套件，
全量门禁 161/161（291.4s）；L3 的 stage2 固定点纳入门禁默认口径
（`TRV_L3_STAGE2=0` 关闭）。

- 缺失 `#include` 硬报错 `file:line: fatal error: 'x.h' file not found`
  （`cc_include.py` 14 项）。
- `volatile` 解析入 Type ADT `quals`，访问不被寄存器缓存合并
  （`cc_honest_reject.py` 17 项，含 `#pragma pack` /
  `__attribute__((packed))` 诚实拒绝）。
- 静态初值常量折叠（地址常量/三元/逐 trit 位运算/比较，宿主与 guest
  逐值一致只用 `+ - * / %`；函数地址作数据初值、读非常量对象=诚实拒绝）
  （`cc_static_init.py` 53 项）。
- 变参调用根修（`cc_varargs.py` 16 项）：TRVO `FUNC name nparams v`
  带变参标志；原型登记形参数；已知签名非变参函数的实参个数检查；
  间接/函数指针调用一律布置参数块。背景见下「自举相关根因」。
- 两例静默错码根修：数组退化指针算术（`*(a+i)` 基址被乘积冲掉；
  `cc_ptr_arith.py` 31 项）、最内层作用域名字解析（外层后声明的
  同名量抢走内层引用；`cc_scope.py` 14 项）。
- TRV2 符号地址展开记录：旧驱动 TRV2 路径汇编两次，长分支弛豫令布局
  错位后函数地址展开静默错编（HEAD 实测 func/长函数×1、×2 两例 exit
  20/154，期望 77；`cc_trv2_sym.py` 12 项）。
- `cc/type.c` 限定符集合改进制中立（除法取位，不用 `& |`）。
- 自举容量根修：AST 在 gen+未定义引用扫描后释放、token 数组与预处理
  文本在语法分析后释放。stage1 自编译堆峰值 50,198,301/50,266,112
  （99.86%，末段大分配失败后 NULL 写砸穿低地址区：栈帧被毁、VM 以
  exit 0 停机且无产物）→ **38,271,519（76.1%）**。guest libc `malloc`
  堆耗尽改为 `write(2, …)` + exit 134（`musl_e2e.py` 51 项）。
- L3 新增 stage1/stage2 电池各 19 例（聚合初值/字符数组/指针数组/
  函数指针/局部变参/导入变参未给原型），产物与宿主逐字节一致。

自举相关根因（两个独立缺陷，勿混为一谈）：
1. **变参原型缺陷**（HEAD 的 stage1 在电池上 9/16 失败的直接根因）：
   `fn_is_variadic()` 只认本单元见过的原型，导入函数不带变参标志，
   `cpp/c/port/stdio.h` 又缺 `sprintf` 声明——调用既不报错也不布置
   t6 参数块，被调方读到垃圾。`type_to_string` 经 `sprintf` 产出乱码
   类型名，表现为聚合初值被拒/错编。
2. **TRV2 符号记录缺陷**：独立的静默错编（见上），不是 stage1 乱码的
   根因；二者同日修复，归属以本节为准。

## P10 C++ 第一档-1 与探针挖出的既有缺陷（2026-12-05）

口径：C++ 语言支持完全运行在纯三进制 VM 语义之上（与 ADR-43 二进制兼容层正交）。
本轮做四档路线的第一档（表达式层 + switch），探针同时暴露 trirv_cc 与 C++ 前端的
一批**既有**静默错编/挂死——全部先定位（clang/gcc 宿主 oracle + ASan）再修。

### C++ 前端第一档（Python 原型 + 纯 C 移植同步）

- 新语法：`template<class T>` 别名、`bool/true/false` 局部与字面量、字符字面量
  `'a' '\n' '\x41' '\101'`（值域 0..242；两后端实测 char=0..242 回绕）、三目、
  前缀/后缀 `++`/`--`、复合赋值（`+= -= *= /= %=`，左值单次求值）、
  `switch/case/default` + `break`/`continue`（循环/switch 边界、臂内块级 RAII）、
  case 标签整型常量表达式折叠（位运算不折叠：后端逐 trit 语义）。
- 语料：57→**68 正例**（clang++ oracle 逐例 exit 一致；Python 降级 ≡ C 移植降级
  逐字节；trirv_cc ≡ tri-tcc）、33→**51 反例**（clang++ 同拒 16 + 子集边界 2）。
- 前端根修 4 项（均既有）：
  1. 非块体子句一律包 C 块——降级文本常是多条 C 语句（析构+跳转 / 临时+析构+
     return / ctor 声明+调用），此前"无 dtor 才不包"把跳转变无条件；
  2. 赋值/复合赋值在表达式位加括号（`f() + k += 10` 非法 C，trirv_cc 曾静默编错）；
  3. 非块体子句 / for-init 声明不外溢作用域（C++ 法）；
  4. 字符字面量值域 126→242 更正。

### trirv_cc 既有缺陷（全部可稳定复现，三版本均复现；#8–#12 由第一档契约套件的扩展用例二次挖出）

| # | 缺陷 | 现象 | 根因 | 契约 |
|---|---|---|---|---|
| 1 | `switch` 内 `continue` | 跳垃圾标签，VM 静默 exit 0；`break` 把 sp 回卷到外层循环入口 | switch 只压 `LOOPEND`，不记 continue 目标/入口块深 | `cc_switch_ctrl.py` |
| 2 | VLA 标记悬空指针 | **输出非确定**：4 个 VLA 兄弟块 6/6 次编译失败，6 个块指令数 256/259 随机 | `loc_new()` 返回指向 `LOC` 的指针，`LOC` 倍增 realloc；`VLA_MARK` 存指针、N_DECL 里 `v` 跨 `loc_new` 续用。ASan：heap-use-after-free @ gen_stmt_r | 同上 B 组 |
| 3 | 块标记栈定长 64 / VLA 标记槽定长 256 | 超深嵌套静默跳过 push 照常 pop（记账漂移）；scope≥256 的 VLA 不回收栈 | 定长数组 | `BLKMARK` 动态化；VLA scope 上限诚实拒绝 |
| 4 | 声明/标签作单语句体 | `if (c) int x;` 静默编过（名字泄漏）；`while (c) lab: x;` 的 x 变无条件 | parse_stmt 兼作块项解析 | 诚实拒绝 |
| 5 | 预处理器变参宏 | **挂死**：c-testsuite 00083/84/85/97 >300s 不返回 | 形参表遇非标识符字符（`...`）原地死循环 | `cc_pp.py` 26 项（14→26） |
| 6 | 预处理器静默截断 | 宏体 >4095、宏名/形参名超长、宏表 >512、实参 >16 静默丢弃 | 定长缓冲 | 动态化 / 硬错误 |
| 7 | 赋值/`++` 目标无左值检查 | `a + b = 5`、`f() = 7`、`(a*2)++`、数组整体赋值静默编过 | 无检查 | 诚实拒绝（const 写保护仍未做） |
| 8 | 复合赋值 × 非平凡左值 | **静默错编**：`*getp() += 5`、`p[i++] += 1`、`get()->b += a` 的地址副作用执行两次（tri-tcc/宿主一次；`i++` 推进 2）。L6 变异模糊 fz0046 挖出 | 解析期展开 `N_ASSIGN{l=lv, r=Bin(op, lv, r)}`，r 与 l 共享 lv 节点，求值与存储各走一遍 | `collect_decls` 按语句站点分配帧内地址槽；地址求一次入槽，两侧左值换成 `*槽`。`cc_compound_lvalue.py` 27 项 |
| 9 | 调用点活跃临时 ≥8 | **静默错编**：`v[0]+(v[1]+…+(v[7]+f()))` 宿主 136、trirv_cc 44 | 非叶子函数 `TPOOL[7]==a0`；调用后按序恢复活跃临时把 a0 里的返回值冲掉 | 先恢复其余临时 → 返回值挪进新临时 → 最后恢复 a0。`cc_expr_depth_vla.py` 56 项 |
| 10 | 局部 VLA 维度表达式不在预遍历内 | **静默错编**：`int g(int n){ int v[n + f(1)]; … }` 的 n 变成 f 的返回值；函数被当叶子（ra 不存、形参留 a 系） | `has_any_call/has_call/max_args/call_argblk_walk/sret_slot_walk` 都不走 `dvla_dims` | 五个预遍历补走维度表达式 |
| 11 | VLA 判定只看 `[` 后首 token | `int v[2 * n]` 被当定长数组，定长路径报 `expect ']'`（诚实但错拒合法 C） | `is_vla_decl_ahead` 的首 token 启发式 | 扫到配对 `]`：出现标识符/`sizeof` 即运行期维度 |
| 12 | `_Complex` 的 Bin 落到通用数值路径 | `s = a + b` 作声明初始化式/实参：两个"值=首地址"的操作数被 ADD 成悬空地址再整块拷贝（实测 0,0） | 逐分量加减只在 `c = a ± b`/`c ±=`/`return a ± b` 三处拦截 | 其余上下文诚实拒绝；`_Complex` 复合赋值的地址双求值同 #8 修复 |

未覆盖面说明：c-testsuite 语料门禁跑的是 tri-tcc，trirv_cc 在该语料上的行为此前
无门禁；#5 即由此漏过。const 写保护（两后端均接受 `const int c; c = 2;`）仍开放；
VMT 形参维度以常量开头（`int p[2 * n]`）仍拒绝；VLA 运行期 0/负维度无运行期诊断
（C 未定义行为，编译期只拦字面量）。

门禁：162→**164 套全绿**（新增两套契约）；strict oracle 重分类 119 语料
（L1 66 same/1 target/1 UB，L2 61/1/6，L3 64/2/1/1，L4 42 agree/9 subset，L5 66/1，
0 未分类）；L6 语义变异模糊 REAL_DIFF 3→0。自举固定点不受影响：L3 stage2≡stage1
逐字节一致。

## 6. 硬红线

1. 不把 `_BitInt` 映射到 `_TritInt`；不把 `bignum_tri` 冒充 `_BinBig`。
2. 不在 `VT_STRUCT_MASK` 里塞 `_BitInt` 宽度/位域位置。
3. 不把十进制带回原生表示层。
4. 不用“语法接受”或“单侧测试”宣布特性完成。
5. 不改 45-trit ISA 来实现 `_BitInt`；用软件 limb。
