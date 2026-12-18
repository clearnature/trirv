# X1-T0b 只读盘点报告（27 文件 / 124 函数）

日期：2026-12-17 ｜ 基线：`e3378b5`（X1-T0a 已推）｜ 范围：`x1_preflight` 全函数走 IR 的 27 个 T0 文件
数据来源：`tmp/x1_preflight/*.c`（77 正例降级 C）、`*.cpp_0.trvo`（C 文本路径产物）、
`tmp/x1t0b/`（插桩 C 前端 `HIRNODES`/`HIRSUBSTAT`/`HIRVP` 实测）、`selftest-check-dump`（sema AST）。

## 一、结论

**不需要新 HIR 节点（0 新节点、0 新构造器符号）；不需要 RFC-M4-03。**
T0b 与 T0a 的差异不在节点种类，而在「模块级文本格式 + 多函数装载器 + 通用 `gen_func_hir`
帧布局 + C++ 前端按 `lower_tu_run` 规则把 AST 降到既有节点」。继续按 RFC-M4-02 条件绑定批次走。

## 二、规模与形态

| 项 | 实测 |
|---|---|
| 文件 / 函数 | 27 文件 / **124 函数**（与 `x1-t0-plan` §1.2 名单一致） |
| 函数构成 | 44 method + 28 ctor + 27 main + 20 free + 5 dtor |
| 结构体 | 28 个定义 / 17 个唯一名；**全部仅 int 字段**（无继承/虚/位域/数组成员） |
| 全局 / 字符串 | 62 globals（28 个 `_ti` char[]、28 个 `_tiid` int、6 个用户/static int；全部常量或字符串初值，**0 RELOC**）；28 STR |
| 降级 C | 615 行（单文件 5–49 行） |
| libc 链接 | 3 文件：`test15_new`、`test19_dtor`、`test30_newdel`（`__tri_new`/`__tri_delete`） |
| 参数面 | 157 形参：`struct X*`（含 `const struct X*`）70、`int` 61、`int*` 11、`char` 1、`_Bool` 5、`void*` 1；≤4 参 |
| 返回面 | void 39 / int 76 / int\* 1 / const int\* 1 / void\* 1 / bool 5 / char 1；无聚合体返回、无 sret、无变参 |

## 三、HIR 节点需求（插桩 C 前端在 27 文件上实测，共 2226 节点）

| 节点 | 数 | 节点 | 数 |
|---|---|---|---|
| H_LOCAL | 503 | H_S_IF | 10 |
| H_S_SEQ | 371 | H_S_CASE | 10 |
| H_CONST | 228 | H_S_LOOP | 8 |
| H_S_STORE | 172 | H_S_SWITCH | 3 |
| H_SYM | 170 | H_S_DEFAULT | 3 |
| H_BIN | 148 | H_S_BREAK | 2 |
| H_CALL | 143 | H_CONV | 1 |
| H_FRAME | 101 | H_UN | 1 |
| H_S_RETURN | 96 | H_S_CONTINUE | 1 |
| H_MEMBER | 80 | | |
| H_LOAD | 76 | | |
| H_S_EVAL | 66 | | |
| H_ICMP | 33 | | |

**22 种既有节点，无 H_FBIN/H_FCMP/H_VAARG/H_ADD/H_SUB/H_S_COPY/H_S_ALLOCA/H_S_INTRIN/H_S_GOTO/H_S_TAG/H_S_LABEL/H_S_JUMP**。
单函数最多 139 节点（`test74` main）；标签 190；最大槽数 13；最大常量 1000（<1093 → 常量池 `CC_N=0`）；
最大调用实参 4；89 leaf / 35 nonleaf；39 need_frame；max spill 81。

私有编码实测（`HIRSUBSTAT`）：`H_BIN.sub=-1`（三目 4）、`H_S_STORE.sub=1`（解引用地址 2）、
`H_S_STORE.c` 声明标记 53、`H_S_EVAL.sub=1/2 + u.slot`（`++/--` 7）、`H_CONST.sub=-1`（sizeof 6）；
`H_CALL` 全为直接调用 `sub=0`。

## 四、校验与 T0a 缺口

- ~~现有 `hir_verify`（T1–T5/T9/T10，T0a 落地）对 124 函数 **0 违规**。~~
  **订正（T0b-1 实施期实测）**：这条前提是错的。T0a 的 T1 实现对一切值节点拒绝 void、并要求
  `H_SYM` 带 ty；而 C 前端把 void 函数的调用降低成 `ty=void` 的 `H_CALL`、给 `H_SYM` 留空 ty
  （`cc/cc.c` 注释「C 前端降低时留空、发射只看名字」）。真实模块一装进 T0a 的校验器就被拦。
  规格 `typed-hir.md §五` 的 T1 文字本就只排除 `TY_ERROR`/数组/函数/不完整类型、没排除 void。
  处置：T1 细化为「void 只许是 `H_CALL` 的结果类型（弃值调用），其余值节点带 void 仍违规」；
  文本契约改为 `H_SYM` 的 ty 写所指对象的指针类型。详见本文 §六。
- T0a 消费者只支持：单函数、0 形参、local int 槽、H_CONST/H_LOCAL/H_BIN/H_S_STORE/H_S_RETURN。
- T0b 缺的是：
  1. **模块级 HIR 1 文本**：多函数、STRUCT 布局、GLOB（含 char[] 常量串）、STR、PARAM、子类型 token、H_CALL 实参；
  2. **`hirl_boot` 模块加载器**：`type_struct/complete`、`type_ptr/array`、`Global` 直接落 data、STRSEG 追加、`-l` 支持、逐函数 `hir_verify`、全函数注册 `SYM.FNS`+`DEFER_FNS`；
  3. **通用 `gen_func_hir`**：镜像 `gen_func` 的 `has_call/has_any_call`、`max_args`、调用嵌套深度、`collect_fn_consts`、`pp_set`、形参装载、溢出判定（char/bool/struct/volatile/H_FRAME 引用）、帧公式、序言/尾声；
  4. **生产者**：按 `lower_tu_run`/`l_expr`/`l_stmt1` 规则逐条移植到 HIR 节点构造（M4 侧 `cpp/c/`），不是另写语义。

## 五、分批（每批独立 commit，带 `RFC-M4-02`）

| 批 | 文件 / 函数 | 新形态 |
|---|---|---|
| **T0b-1** | 13 文件 / **61 函数**（test48 楔子回归 + 12 文件 60 函数）：test01/04/05/06/11/13/14/20/22/50/51/56 | 多函数、struct+`this_`、const 方法、引用返回/形参、默认实参、static 成员/方法、嵌套类、namespace、extern "C"、成员运算符重载（含 bool）、`if`、全局读写、字面量 |
| **T0b-2** | 14 文件 / **63 函数**：test08b/10/12/15/19/30/31c/58/60/61/69/70/71/74 | `__tmp` 物化/引用延寿、`new`/`delete`/operator new、RAII 提升与作用域/return 析构、`switch/for/while/break/continue`、三目/`&&`/`||`/`++/--`/复合赋值、char/bool 局部与字面量、强转、非块体包裹、libc 链 3 文件 |

**堆预算**：按 RFC-M4-02 条件 4 修订口径（净增行×1,940×1.2 且绝对峰值 ≤48.5%；当前 44.09%，
余量 2.22M）。T0b 两批 consumer 预计 +500–700 行、producer +700–1,100 行；若实测跨 48.5% 或新
G-ALLOC-CLIFF 站点立即停下回报。**「每批 ≤400 行」与「各 ~60 函数」不能同时满足**（T0a 单项已
650 行），以实测闸门为准；若要求严格 ≤400 行则需再拆 4 微批（偏离各 ~60 函数）。

## 六、T0b-1 实施结果与订正（2026-12-18）

**交付**：消费者（`cc/cc.c` 模块加载器 `hirl_boot` + 通用 `gen_func_hir` + `-l` 管线）、生产者
（`cpp/c/cpp_ir.h` / `cpp_ir_emit.c` / `cpp_ir_stmt.c` / `cpp_ir_expr.c`）、`tests/cpp_ir_dual.py`。
13 文件 / 61 函数 / 790 节点：两轨最终 `.trv` 逐字节相同 13/13；生产者写出的模块文本与 C 前端
自己的 HIR（降级 C → trirv_cc 的节点表）逐文件相同（只归一两项写出器口径：STRUCT 行按内部
结构体表序输出、`EVAL` 未用 slot 写 0）。

**订正盘点结论**（都是实施期实测推翻的）：

1. §四「现有 `hir_verify` 对 124 函数 0 违规」不成立（两处）：
   - T0a 的 T1 实现对一切值节点拒 void、并要求 `H_SYM` 带 ty，而 C 前端给 void 调用建 `ty=void`
     的 `H_CALL`、给 `H_SYM` 留空 ty。已细化 T1：void 只许是 `H_CALL` 的结果类型；文本契约改为
     `H_SYM` 写所指对象的指针类型。
   - T0b-2 的 `test69_switch` / `test70_char_literal` / `test71_bool_literal`：C 前端自己的 HIR 里
     `H_BIN` / `H_ICMP` 的操作数类型不同（char/bool 对 int 的整数提升不建 `CONV`），被 T2 / T4 拦下。
     T0b-2 须正面定规则，不放宽 T2/T4：`typed-hir.md` R5「对齐操作数的转换是 `H_CONV`，不在运算节点
     里隐含」+ 未决 1 已定「表示相同的转换一律落显式节点」。缺的一步在 C 前端 `hr_lower` 的
     BIN/ICMP 分支（操作数各带原类型、只改结果类型），而发射器对 `CONV` 的 NONE/EXT 本来就只换类型、
     不发出指令。所以 T0b-2 两个前端一起补操作数对齐的显式 `CONV`（单边补会让模块文本和节点数对不上
     oracle），产物字节不变由 `hir_dual` 与 `x1_preflight` 两轨锁作证。
2. §四「`hirl_boot` 模块加载器……检查序号/越界/重复」起初没做到位：探针实测 9 类畸形被静默接受
   （槽类型 token 未知、void/未完成结构体槽、欠对齐槽、未完成返回类型、形参重名、结构体字段类型
   未声明/void、字段偏移与自然布局不符、`MEMBER` 偏移越出结构体）。现已全部拒收，并加三条：
   `ROOT` 须是语句节点、`NODE` 表须从 `ROOT` 全可达（孤儿节点会混进 HIRCONS 计数）、`RETURN` 与
   返回类型自洽。
3. 生产者的错误通道不能用 `setjmp/longjmp`：0.1.17 起退役，port 与 guest libc 没有 `setjmp.h`，
   前端在 VM 上自举会断。改为毒化标志（`ir_fail` 记原因置位，各入口见标志返回 -1，`ir_fail` 之后
   一律 `return`——有 5 处继续走会读到越界的槽/实参表）。

**实施期抓到的缺陷**（都在提交前修掉，各留了常设检查）：

| 缺陷 | 抓到它的检查 | 处置 |
|---|---|---|
| 消费者对负数常量的符号位装错（`HirWord` 符号单列） | 模块对拍 | `hirl_word` |
| 加固里的可达性检查用了宿主 `qsort`，guest libc 没有 → 自举编译器链接失败 | 差分恒等的最终链接层 | 改成装载时记邻接表，按下标走 |
| 函数体读写全局变量走错分支（`sema_sc_find` 连根作用域的全局也查得到）→ SIGABRT；13 个文件一个都没碰到，而 T0a 的全局负例已被撤 | 全语料扫描 | `sema_sc_find_local`；全局读写补成合成正例 |
| 按值类类型形参（`dot(&a, b)`）：C 前端对它走旧代码生成，直出路径接受后产物不同（test02 / test57 静默错编） | 全语料扫描的「接受即相同」 | 生产者拒收（X1 回退族，T0c 收口） |
| 消费者用 `type_to_string` 往旧字段（`Global.ty` / `fx->rettype` / `fx->ptypes` / `LocVar.ty`）灌类型串，bridge 棘轮 0 → 4 | 实现标准锁（STD-TRV-SELFHOST-03） | 审计确认 `.trv` 产出路径不读这些串：直出路径只带 `Type*`，串留空；`--hir` 配 `.trvo` 输出改显式拒绝；`global_add` 容忍空类型串 |
| 装载器切 STRUCT 字段 token 的两处 `strchr` 没登记，ty_strchr 清点不闭环 | 同上 | 入 EXCL 登记（模块文本 token，非类型串；类型串口径 15 不变，全量 33 → 35） |
| `main` 被入口逻辑顶到 503 行（硬上限 500） | 同上（函数行数） | `--hir` 入口整段移入 `hirl_main`，`main` 483 行 |
| 生产者 `ir_emit_line` 用了 `va_copy`，guest libc 没有它 → 前端在 VM 上自举链接失败。宿主构建不受影响，所以双轨对拍、全语料扫描、第二列全是绿的 | `selfhost_build`（定稿源码的终轮门禁；此前一轮没把它列进必跑项） | 改回 `lo_printf` 的两趟 `va_start` 写法；复跑 `selfhost_build`、生产者相关四项与 `gate_fast`。此后凡动 `cpp/c` 必跑 `selfhost_build`（0.5 秒） |
| 两个新文件的「数组后跟带初值标量」声明 trirv_cc 解析不了 → 前端在 VM 上自举失败、旧基线拒收 | `selfhost_build`、差分恒等目标文件层 | 拆成两条声明；差分恒等登记数随之 48 → 51（输入 52，接受 51） |

**`tests/cpp_ir_dual.py`**（143/0）：13 文件两轨对拍 + 2 个合成正例 + 18 个越界负例（每条都先证 mode 0 可
降级，负例不是假的）+ 31 个畸形模块负例 + 7 个变异红 + 全语料扫描（130 份：只许「直出成功 /
越界拒绝 / 前端诊断」三种结局，成功的必须两轨逐字节相同）。红锁先行：同一份测试对 HEAD
（`221dddb`，T0a 状态）的前端 / 编译器是 50/93、50/93、90/52，楔子 12 项照旧全绿。

**门禁与堆**（定稿源码 `cc/cc.c` 指纹 7f26c24c907cfb60；日志在 `tmp/x1t0b/gates/`）：`hir_dual` 829/0；
`x1_preflight` 491/513 = 95.7%、两轨不等 0；`cpp_ir_dual` 143/0；`routeb_golden` 20/0；`gate_fast` 全绿
（差分恒等输入 52、基线接受 51、目标文件相同 51/51、最终链接相同 4/4、ASan 0；堆 16/0；规格 14/0、
校验 34/0、ownership 22/0；格式门 5 个文件）；L3 stage1 29/0 + stage2 29/0 + 固定点；实现标准锁
215/0；`selfhost_build` PASS；`l2_tcc` 77/53/0；`heap_phase_probe` rc=0。堆峰值 23,028,543 =
45.81%（T0a 22,162,347 = 44.09%，Δ +866,196；自举单元净增 908 行 → 954 tryte/行；预算线
908×1,940×1.2 + 22,162,347 = 24,276,171 = 48.30%，余量 2.48 点）。`heap_phase_probe` 大请求站点
19 个（T0a 18）：多出的是 `cc.c:1960 lex` 的缓冲 realloc（116,865 tryte，刚过 64KB 阈值，grew 0），
是既有分配点随源码变大跨过统计阈值，不是新分配点；事件 114 → 123、brk 增长 69 → 72
（`tok_push` 48 → 50、`rec_block_end_keep` 0 → 2、`atom_intern` 1 → 0），无新增 grew>0 的分配点。

**未完成（不算本批交付）**（两项都已在 T0b-2 关闭，见 §七）：

- `-l` 在 `--hir` 模式的字节恒等**已实测成立**：13 个 T0b-1 模块各带 `-l libc -l musl -l rt` 用两条路径
  编译，13/13 逐字节相同（`tmp/x1t0b/lx2/run.sh`，库取 `tmp/cpp_oracle/`）。此前记的「test15 段数
  10 对 8、libc 非零全局段少 2 段」是误判：解析 TRV2 段表后两路指令流 19,696 字节完全相同，差别是
  HIR 一侧多两个串段，内容正是 libc 的两条串——对拍用的临时转储器把 `-l` 导入的串也写进了模块的
  `STR` 行，装载时重复追加。同一转储器遍历 `SYM.FNS` 时还会撞上导入函数 `_XF1_tri_umax`（链接器给
  库内 static 函数的改名），报「没走 HIR 路径、模块不完整」。两处都是对拍口径的问题，不是消费端缺陷；
  真正的生产者不链库，只写自己的串。**本批没有为 `-l` 留常设检查**，T0b-2 的 3 个 libc 文件带 `-l` 入测时补上。
- 含回退族形态（按值类类型形参等）、char/bool 槽与成员、析构、循环/switch/三目/new 的程序都在
  生产者侧拒收；模块集之外目前只有 test07_overload、test16_operators 两份被接受（实测恰好逐字节相同）。

## 七、T0b-2 实施结果（2026-12-18）

**交付**：

- 生产者（`cpp/c/cpp_ir_stmt.c` 重写为「链根」式，`cpp_ir_expr.c` 补三目 / 逻辑 / `static_cast` /
  复合赋值 / char·bool）：RAII 存储提升、作用域析构、`return` 前析构（`__ret_tmp_N`）、`__tmp` 物化、
  `new` / `delete`（含类内 `operator new`，发 `<Cls>_new` / `<Cls>_delete`）、`switch`、`for` / `while` /
  `break` / `continue`、语句位置的 `++` / `--`、非块体；`l_dtor_list`（`cpp_lower_stmt.c`）把析构链按
  作用域 / 活跃 / 到边界三种口径导出给生产者。
- 消费者（`cc/cc.c`）：`hr_lower` 的 BIN / ICMP 分支补操作数对齐（char 系 / `_Bool` 的非常量操作数包
  `CONV EXT int`，R5；只动恒落栈的窄类型，发射器对 `CONV` NONE/EXT 直通，产物字节不变——`hir_dual`
  829/0、`x1_preflight` 两轨不等 0 作证；short / enum / 同表示的 int↔unsigned↔long 归 M3-10 F4）；
  空结构体的槽按 `complete` 标志判完整（原以 `type_size≠0` 代替，模板特化出的空类 test55 被误拒）；
  `hirl_shape_ok`：语句节点的结构与私有编码取值域（见下）。
- **准入门禁** `cpp/c/cpp_ir_gate.c`（新文件）：C 前端 HIR 路径准入选件在 C++ AST 上的镜像。
- `tests/cpp_ir_dual.py`：27 文件 / 124 函数 / 2195 节点（合计钉死）+ 43 个合成正例 + 裁决器 + 三组负例。
- 推送期缺陷修复：T0b-1 装载器可达性检查 `hirl_unreached` 用 `goto done` 做清理汇合，多出 ADR-57 R-2
  的第 6 个 goto 目标标签（pre-push 全量 241/242 唯一红，棘轮 ≤5）。根因修复不登记豁免、不动棘轮：
  嵌套 if 等价清理汇合（净 +2 行，语义逐路径等价）；`safety_rails` 4/0、`cpp_ir_dual` 541/0、堆 +441。

**结果**：27 个文件两轨最终 `.trv` 逐字节相同 27/27，模块文本与 C 前端自己的 HIR 相同（3 个 libc 文件
两条路径都带 `-l`，库用工作树编译器按 `selfhost_build` 的同一组命令现编；`-l` 的字节恒等由此入常设检查）。
全语料 130 份：接受 31 份，全部两轨逐字节相同、且 C 前端对降级 C 全走 HIR 路径；门禁拒 9（8 份 C 前端
确实回退 + 1 份从严项）；T0 之外 37；前端诊断 53。

**准入门禁为什么必须有（本批最重要的发现）**：默认的 C 路径（降级 C → trirv_cc）**永远走旧树代码生成**；
C 前端只在 `TRV_HIR_EXPR=1` 时按准入选件走 HIR，不合选件的函数按函数回退、没有诊断。所以「生产者
接受、C 前端会回退」的形状没有 oracle。生产者初版恰好比准入选件宽，探针实测：

| 形态 | 加门禁之前 | C 前端自己的裁决 |
|---|---|---|
| 成员 / 解引用上的复合赋值（`n += 1`、`p->n += 3`、`(*r) += 2`） | 接受，字节不同（如 19939 / 19911） | 回退 |
| `p++` | 接受，**错编**（`ADDI p, p, 1`，旧路径按被指类型缩放为 9） | 回退 |
| `x += 2000`、`x = x + 2000` | 接受，字节不同（多一条指令） | 回退 |
| 9 个实参的调用、值位置的赋值 `x = (y = 3)` | 接受，字节不同 | 回退 |
| `&r`、`&(*p)` | 接受，少一层 rwcopy 包装，字节不同 | 不回退（`BIN sub=-2`，装载器不收） |
| `b = a`（聚合体）、`p == 0`、`if (p)`、`p && q`、`int f() { return; }` | 接受，装载器校验拒绝 | 不回退 |
| 另有 15 类（`x *= 2`、`x = f(x)`、`a * 1000`、`c.n++`、char `++`……） | 接受，字节碰巧相同 | 回退 |

门禁按同一组判据预测 C 前端的裁决（`hir_expr_tree` / `hir_call_fast_ok` / `hir_assign_stmt_ok` +
`hir_self_update_ok` / `hir_incdec_stmt_ok` / `hir_decl_stmt_ok`），外加装载器自己的三条（`hir_verify`
T4 / T9 / T2 对指针操作数的要求）。每个会产出 C 语句的位置先过门禁。裁决器
`TRV_HIR_EXPR=1 TRV_HIR_EXPR_STATS=1`（`HIRFN <函数> 1/0`）进了测试：门禁接受的必须全 1，以
「C 前端回退」拒绝的必须确有 0。

**写明的从严项**（C 前端不回退，门禁仍拒；测试 `GATE_STRICTER` 盯着分组）：聚合体赋值（`H_S_COPY`
不在本批节点集）；指针比较 / 指针作条件 / 指针作逻辑操作数（`hir_verify` T4 / T9 / T2）；非 void
函数的空 return；`&引用变量` 与 `&(*p)`（rwcopy 包装只有一个子节点，装载器的 `H_BIN` 分支不收）；
负的 case 标签（见下）。

**消费侧补的形态检查**：新加的畸形负例抓到装载器静默接受越域编码——`EVAL sub=3`、`DEFAULT` 带常量
都能编出产物（`hir_verify` 只管类型）。`hirl_shape_ok` 现在拒收：IF / LOOP / SWITCH / STORE 缺子节点、
CASE 的常量位不是 CONST、DEFAULT 带常量、BREAK / CONT / RETURN 带多余子节点、LOOP / STORE / EVAL
的 sub 与步长越域。

**回退规则的依赖审计（2026-12-18，用户要求；查「每条回退是不是真的有依赖」）**。方法：读旧路径对应
通道的真实触发条件 → 裁决器确认实际裁决 → 换常驻 / 落栈 / 循环 / 回绕 / 实参位等状态实测两轨字节与
VM 退出码（140 个边界形态 + 45 个状态变体 + 全语料）。

1. **判据比通道窄（会出错，C 前端 M3 的洞）**：`hir_assign_stmt_ok` 只排除「基址是变量名」的成员复合
   赋值，而旧路径 `eval_store` 的单次求址通道对**任何非 `N_VAR` 左值**触发（`n->r->l==lv && lv->k!=N_VAR`）。
   `p->next->v += 1`、`getp()->v += 5` 被判为走 HIR（`HIRFN f 1`）却与旧路径字节不同。X1 门禁对成员 /
   解引用上的复合赋值一律拒，不受影响。
   **已修（DEF-HIR-ASSIGN-HOLE-01，2026-12-18 独立子批）**：成员箭头支的复合排除去基址限制，
   与 DEREF/INDEX 两支的无条件排除同口径（本子批探针复测：HIRFN f 1 + 两轨 1351/1355、1089/1109；
   点号基址非变量与局部点号链两支本就安全，HIRFN f 0）。修复后 `hir_dual` **856/0**（+4 用例）、
   `cpp_ir_dual` 541/0（GATE_STRICTER 的「基址不是变量名的成员复合赋值」迁入 GATE_FALLBACK——
   选件与门禁一致拒绝后从严理由消失）、`x1_preflight` 491/513 无覆盖回归（语料无此形态）。
2. **C 前端 HIR 路径错编负 case 标签**：`hir_tree_lower` 的 N_CASE 把折叠后的负数直接写进 `HirWord.lo`
   （`w.lo=(unsigned long long)it->numw`，没带符号位）。`case -1:` 在 `TRV_HIR_EXPR=1` 下退出码 85，
   旧路径 53（正确）。X1 门禁拒收负的 case 标签。
   **已修（DEF-HIR-NEGCASE-01，2026-12-18 独立子批）**：根因比盘点时更深——全文件 7 处生产侧
   `w.lo=(unsigned long long)numw` 丢符号/截高位、发射侧 10 处 `(tri_wide)w.lo` 零扩展回读
   （`(long long)` 的 2 处靠回绕恰好对）。修 = `hr_word_of` / `hr_wide_of` 唯一转换对
   （neg + hi/lo 绝对值；guest 列 hi 恒 0、全值在 lo，与 `load_imm128` 的 3^20 分段同源自洽），
   红锁先行 `hir_dual` +6 用例（841/3 真红 → **844/0**）。`hir_leaf_ok` 的负数/`>2^63-1` 回避闸
   未动（放宽归后续覆盖批）；X1 门禁负 case 条款未撤（生产者侧放宽同批再议）。
3. **陈旧规则（声称的依赖已不成立，丢覆盖）**——下列形态换状态实测两轨全部字节相同：

   | 回退规则 | 变体数 | 它声称依赖的旧通道 |
   |---|---|---|
   | `*=` / `/=` / `%=`（`hir_self_update_ok` 只认 + -） | 11 | 目标驱动 `x = x * c` 加法链——发射器的乘法强度削减已逐条镜像 |
   | 右值提到左值（`x = f(x)`、`x = -x`、`x = y + x`……） | 10 | 目标驱动捷径——通用路径已镜像 |
   | 字面量乘法不满足强度削减（`a*1`、`a*1000`、`a*4096`、`0*a`） | 9 | 通用 MUL——已镜像 |
   | 局部对象点号成员的 `++`（`hir_incdec_stmt_ok` 的点号分支只认全局结构体基址） | 4 | `addr_of` 的局部结构体分支——`H_FRAME` 同形 |
   | char 局部的 `++`（判据只认 `TY_INT`） | 5（含回绕） | LB / SB 窄化——发射器已按槽类型处理 |

   对语料的代价：只损失 5 个文件，全是字面量乘法这一条（test07 / test16 / test68 / test72 / test75）。
   **已放宽（DEF-HIR-STALE-01，2026-12-18 独立子批，MULLIT 并入本批）**：五处判据同批放宽
   （`hir_self_update_ok` 收 `*` `/` `%`、调用点 mentions 闸改走 `hir_expr_tree`、`hir_expr_tree`
   的 mul 门撤 0/±1/双字面量/cost>12 三道、`hir_incdec_stmt_ok` 点号支收局部结构体基址、char 局部
   收入 `TY_CHAR`——_Bool 自增是真依赖仍拒；`num_fits_ll` 守卫保留防 `(long long)` 截断误触削减），
   X1 门禁镜像同步撤（`g_self_update` 算符、`g_mul_literal_ok`、`ir_gate_incdec`、mentions 分支），
   `hir_dual` +12 用例 + 4 登记翻转 = **901/0**，`cpp_ir_dual` 7 条迁正例 = **581/0**，
   `x1_preflight` **491 → 500/513 = 97.5%**（+9 函数，全 IR 文件 58→67）。
4. **真依赖（回退是对的）**：成员 / 解引用复合赋值的单次求址（IR 求两次地址；**① 修后选件
   一律回退**）；`x = x ± c` 且 |c| > 1093、目标常驻——旧路径走「`x = x op y`」原地加，IR 发射器在
   右操作数是越界常量时掉到通用路径多一条指令（**发射器缺口，可修**，不是旧路径独有通道；
   **已修（DEF-HIR-BIGADD-01，2026-12-18 独立子批）**：发射器对越界常量走「常量池装载 + 就地
   ADD/SUB」（与旧路径 `x=x op y` 同形），判据同步去 |c|≤1093 界（hir_leaf_ok 的 float/>2^63-1
   仍拒），X1 门禁镜像 `g_self_update` 同步撤界换 2^63-1 表示域上界；`hir_dual` +3 用例
   865/0、`cpp_ir_dual` 「x ± 常量超过 1093 ★」迁正例组 546/0、x1_preflight 491/513 无覆盖变化）；
   bool 自增（`++b; b++` 字节不同）；指针自增（缩放）；> 8 个实参；值位置的赋值（HIR 的赋值是
   语句节点）；位运算与移位（`H_BIN` 无对应 sub）；按值类类型（T0c 族）。

   处置建议：四笔独立的 M3 子批，都先立 hir_dual 红锁——① 判据洞修严（`hir_assign_stmt_ok` 对任何
   非 `N_VAR` 基址的成员复合赋值回退）；② 负 case 标签的符号位；③ `x = x ± c` 越界常量的发射器缺口；
   ④ 陈旧规则放宽（放宽后 X1 门禁的对应条款同步撤，语料多 5 个文件）。X1 的规矩：**先改 C 前端的
   准入选件，再放宽门禁镜像，不单独放宽生产者。**

**其它发现**：大常量（常量池，> 1093）此前 X1 没走过，10 个门禁放行的形态两轨全部相同；cpp 前端
`D() : p(new C) {}` 在降级路径 abort（rc=134，「裸 New 未经物化改写」），与 X1 无关；27 份语料的降级 C
在 C 前端全走 HIR 路径但生产者不收（异常 12、继承 / 虚表 11、char / bool 成员 2、成员初始化 1、拷贝
初始化 1）——这些是生产者一侧的覆盖缺口，不是 C 前端的瓶颈。

**门禁与堆（全部实测，2026-12-18）**：

| 项 | 结果 |
|---|---|
| `cpp_ir_dual` | **541 / 0**（27 文件 / 124 函数 / 2195 节点钉死 + 43 合成正例 + 裁决器 + 三组负例 + 变异红 + 130 语料扫描） |
| `hir_dual` | 829 / 0（R5 操作数对齐后两轨不变） |
| `x1_preflight` | 491 / 513 = 95.7%，两轨不等 0 |
| `routeb_golden` | 20 / 0 |
| `selfhost_l2_tcc` | 77 正例 / 53 反例 / 0 FAIL |
| diffid（登记 51 → 52） | 输入 53；基线接受 52（仍只拒 `declit_whitebox.c`）；目标文件 52/52 相同；最终链接 4/4；ASan/UBSan 0 |
| `selfhost_l3` | stage1 / stage2 电池 29/0 × 2 + 固定点 PASS |
| `std_lock` | 215 / 0（账本第 205 条入账后跑；R-2 修复订正指纹后复核 4/0 与 541/0 已重跑） |
| verify 锁 | 34 / 0（T0b-1 加 T1 细化用例后的实测；33/0 是 2eded27 时代的读数） |
| `selfhost_build` | PASS |
| `gate_fast` | 六类 rc=0（修复后重跑 455s；类型探针 16/0+8/0、VMT 36/0、契约锁 14/0+34/0+22/0、格式门 6 文件；diffid 数字同上不变） |
| 堆 | **23,059,926 / 50,266,112 = 45.90%**（T0b-1 45.81%，Δ +31,383 = 0.09 点；自举单元净增 77 行（本体 75 + R-2 修复 2）→ 407 tryte/行，消费侧改动全在既有函数体内、无新静态表；条件 4 上界 178,896 ≥ Δ；48.5% 线余量 1,319,138） |
| `heap_phase_probe` | 大请求站点 19（T0b-1 19 持平）、事件 117（T0b-1 123）、brk 增长 72 次（持平）；无新分配点，源码线性成本 |

