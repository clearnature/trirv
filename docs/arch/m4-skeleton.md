# M4 骨架：C23 阶段分布 / 浮点数据流 / musl 边界 / ABI 边界

状态：**骨架**（2026-12-10 建）。M4 还没开工，这里只搭四张图的架子：每张图写明它回答什么、现在代码里已有的锚点、
要等哪个特性落地才补哪一块。未完成清单在 [`M4-pending.md`](../M4-pending.md)，清单清零才算 M4 的图建完。
建图口径：按特性增量补，不一次画重；图里标 **待建** 的环节不许画成已存在。
对应硬门禁：[`G-M4-1`](../hard-gates.md) 浮点折叠一致、`G-M4-2` 调用签名匹配、`G-M4-3` `.trvo` 解码一致、`G-M4-4` ABI 边界图 + 校验。

四张图的共同底座是 M3 的流水线（[`m3-pipeline.md`](m3-pipeline.md)）：Parse → Lower → HIR 校验关口 → Emit。
M4 不改阶段划分，改的是每个阶段里**多处理哪些东西**。

## 图 1：C23 特性处理阶段分布

回答：每个 C23 特性在哪一段被认出来、在哪一段定语义、在哪一段落到产物。
**骨架阶段只列特性与现状**；「落在哪一段」要逐项读代码后才能填，现在填会是猜的（`M4-pending.md` 第 1 项）。

| 特性 | 语料（`tests/corpus/c11_c23/`） | 现状 | 处理阶段 |
|---|---|---|---|
| `_Static_assert` | `01_static_assert.c` | 已支持 | 待盘点 |
| `_Generic` | `02_generic.c` | 已支持 | 待盘点 |
| `_Alignas` / `_Alignof` | `03_alignas.c`、`04_alignof.c` | 已支持；局部 static 的 `_Alignas` 表 `ALND[256]` 超限静默丢对齐（DEF-ALND-01，未修） | 写入在 parse、消费在 hoist，见 `m3-fixed-table-lifecycle.md` |
| 匿名 struct / union | `05_anonymous_struct_union.c` | 已支持；初始化落位六项缺陷批 1 修（ADR-52） | 解析 → 脱糖 → 展开，见 `aggregate-init-engine.md` |
| 柔性数组成员 | `06_flexible_array.c` | 已支持 | 待盘点 |
| 指定初始化器 | `07_designated_init.c` | 已支持；落位规则批 1 修 | 同上 |
| 复合字面量 | `08_compound_literal.c` | 已支持；标量收窄 DEF-CL-NARROW-01 已修（`0bf4853`） | 待盘点 |
| `typeof` / `typeof_unqual` | `09_typeof.c`、`10_typeof_unqual.c` | 已支持 | 待盘点 |
| 浮点（字面量 / 类型 / 算术） | `guest_float_consts.c`（另一目录） | **拦截中**（`TRV-TEMP-FLOAT-GUARD`）；解封排 M3.5 | 见图 2 |
| 其余 C23 关键字 / 属性 | 目录里还有 100 号起的 `reject_*` 例等，共 43 个文件 | 未逐项盘点 | 待盘点 |

「已支持」的依据：`tests/trirv_c11_c23_cc.py` 31 PASS / 0 FAIL / 1 XFAIL，唯一的 XFAIL 是浮点后端（蓝图 §4.2）。

## 图 2：浮点数据流

回答：一个浮点值从源文本到产物经过谁；哪一段现在被拦、哪一段要等 TF45。

```text
 源文本里的浮点字面量 / float double long double 类型 / 浮点算术
      │
      ▼
 ① Parse ── 字面量在这里被认出（TRV-TEMP-FLOAT-GUARD，语义层拦截；cc/trirv_cc.c 内 17 处标记）
      │      放行：同类型载体搬运（声明、原型、指针、sizeof、va_arg、同类型赋值 / 传参 / 返回）
      │      拦下：出现浮点值计算或跨类型数值转换
      ▼
 ② Lower ── 【待建：M3.5 TF45 双轨解封】硬件 F 指令的选择、舍入、调用约定
      ▼
 运行时 ── 【已有】float/（trirv_float）、musl_tri 的 ecvt / fcvt / gcvt；套件 trirv_float_libc_e2e、trirv_guest_float_const
      ▼
 ④ Emit ── 【待建】F 指令编码、TF45 记录种类的字段自洽（接 H-1）
```

**不变量（M4-1）浮点折叠宿主 / guest 一致**：编译期常量折叠出的浮点结果与 guest 运行期算出的逐位相同。
检测方式**待补**：现在浮点不过折叠路径（全被拦截），没有可用的对拍；解封那一批同时建多列差分。

## 图 3：musl 兼容层边界

回答：哪些代码是「编译器核心」、哪些是「musl 兼容层」、两者只通过什么接口说话。

```text
 ┌ 编译器核心 cc/ ───────────────────────────────────────────────────────────────┐
 │ trirv_cc.c + trirv_type.c + trirv_arena.c（自举链接单元）                       │
 │ 不 include 任何 musl 头；不认识任何 musl 内部符号                                 │
 └───────────────────────────────────┬───────────────────────────────────────────┘
                                     │  唯一接口：C 源文本 + 目标 ABI（STD-TRV-ABI-01）+ .trvo 线格式
 ┌ musl 兼容层 ──────────────────────┴───────────────────────────────────────────┐
 │ musl_tri/        musl 的三值移植（bignum_tri、ctype_tri、div_tri、ecvt / fcvt / gcvt …）│
 │ libc-musl/       批量编译与预处理脚本（preprocess_musl.py、batch_musl_*.py）     │
 │ 运行库单元        trirv_libc.c（guest 分配器）等，按 .trvo 链接                   │
 └───────────────────────────────────────────────────────────────────────────────┘
 边界两侧各自的测试：核心 = 全量门禁 + L3；兼容层 = trirv_musl_e2e / musl_tri_e2e / tri_musl_e2e /
                    musl_real_e2e / musl_wide_e2e / float_libc_e2e / libc_realloc_wb / bchar_libc
```

**不变量（M4-5）musl 兼容层不污染核心**：核心里出现 musl 专有分支即违规。
检测方式**待补**：候选是锁里加一条「`cc/` 下不得出现 musl 内部符号名」的检查（先盘点有哪些符号名）。

## 图 4：ABI 边界

回答：编译器与外界（VM、别的编译器 tri-tcc、别的编译单元、运行库）之间有哪些约定，各自由什么守着。

```text
             ┌──────────────── 编译器 ────────────────┐
 源语言 C ──►│  数据模型 │ 调用约定 │ 对象格式 │ 链接   │──► .trv / .trvo ──► VM
             └────────────────────────────────────────┘
 边界 1  数据模型（STD-TRV-ABI-01）：int 9 tryte 进制 243、char 1 tryte、指针 9 tryte、三值位运算
         【已有】黄金例（`1<<1=3`、`6^3=0` …）与 trirv_cc_type_matrix；含位运算的期望值一律 VM 实测
 边界 2  调用约定：实参寄存器 / 参数块、变参、按值传聚合体、sret 隐藏指针
         【已有】trirv_cc_fnptr_agg_ret、trirv_cpp_vcall_agg_ret；【待建】HIR 校验器的调用类检查（M4-2）
 边界 3  对象格式：TRVO 线格式（FUNC / GLOB / PARAM / STR / LINE 记录、类型串带长度前缀）
         【已有】trirv_cc_trvo_link、trirv_trvo_e2e；【待建】往返一致校验（M4-3）
 边界 4  与 tri-tcc 的interop：同一 VM、同一运行库、同一 .trvo
         【已有】tri-tcc 第二列自举、c-testsuite；【待建】写成图 + 校验（G-M4-4）
 边界 5  调试信息：产物里没有调试信息段；源码里的 TRV_DUMP_ASM / TRV_DUMP_LOC / TRV_MAP 是转储开关，
         不是进产物的信息。debugger/ 目录与产物的关系没有核过
         【待建】调试信息与优化 Pass 的交互约定（M4-7）
```

## 三对应（骨架；全部待落地）

| 图 | 不变量（规划） | 代码位置 | 违反检测 | 形态矩阵 | 状态 |
|---|---|---|---|---|---|
| 图 1 | M4-6 C23 关键字 / 属性语义 | 待逐项盘点 | `trirv_c11_c23_cc.py`（已有 32 项） | `tests/corpus/c11_c23/` | 部分已有 |
| 图 2 | M4-1 浮点折叠一致 | `TRV-TEMP-FLOAT-GUARD` 各处 | 待补 | 待建 | 待 M3.5 |
| 图 3 | M4-5 musl 不污染核心 | `cc/`、`musl_tri/`、`libc-musl/` | 待补 | 兼容层 e2e 套件 | 骨架 |
| 图 4 | M4-2 调用签名匹配、M4-3 `.trvo` 解码一致、M4-4 sret 类型一致、M4-7 调试信息与 Pass | `eval_r` 的 `N_CALL`、`sret_slot_walk`、TRVO 导入导出 | 已有部分（见上图）；校验器部分待 M3-3c 之后 | 待建 | 骨架 |
