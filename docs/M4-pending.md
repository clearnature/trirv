# M4 未完成清单（M4-pending）

规则（用户 2026-12-10 裁决）：M4 的图与不变量**增量建**，每建一块就在这里销一项；**清单清零才算 M4 的图建完**。
一项算销掉的条件 = 三对应齐了：图里有位置、[`INVARIANTS.md`](INVARIANTS.md) 有条目（含违反检测方式）、
[`tests/matrix/`](../tests/matrix/README.md) 有对应形状。缺一不算。
骨架在 [`docs/arch/m4-skeleton.md`](arch/m4-skeleton.md)，硬门禁在 [`docs/hard-gates.md`](hard-gates.md) §M4。

## 图

| 状态 | 项 | 完成条件 |
|---|---|---|
| [ ] | 图 1 C23 特性处理阶段分布：逐特性填「落在哪一段」 | 每个已支持的 C23 特性有阶段标注（读代码得出，不是猜的）；其余 C23 关键字 / 属性盘出完整清单 |
| [ ] | 图 1：C23 关键字 / 属性的语义不变量（N-M4-6）逐条写 | 每个关键字 / 属性一条：陈述 / 证据 / 检测 |
| [ ] | 图 2 浮点数据流：Lower 段补全 | M3.5 TF45 双轨解封后：F 指令选择、舍入、调用约定画进图 |
| [ ] | 图 2：浮点折叠一致（N-M4-1 / G-M4-1）建多列差分 | 折叠路径有对拍；期望值按目标编码现算 |
| [ ] | 图 3 musl 边界：盘点接口 | 核心与兼容层之间的全部接口点列全（现在是「C 源文本 + ABI + .trvo」一句概括） |
| [ ] | 图 3：musl 不污染核心（N-M4-5）的检测 | 锁里有「`cc/` 不出现 musl 内部符号名」一类检查，或等价的机检 |
| [ ] | 图 4 ABI 边界：独立成页 | 五条边界各自的代码位置与守着它的校验 / 套件填全；与 STD-TRV-ABI-01 逐条对得上（G-M4-4） |
| [ ] | 图 4：调用签名匹配（N-M4-2 / G-M4-2） | HIR 校验器的调用类检查落地，负例被报出 |
| [ ] | 图 4：sret 类型一致（N-M4-4） | 隐藏指针类型与返回类型一致有直接机检 |
| [ ] | 图 4：`.trvo` 解码一致（N-M4-3 / G-M4-3） | 导出 → 导入 → 比较的往返测试落地 |
| [ ] | 图 4：调试信息与优化 Pass 的交互（N-M4-7） | 先核清 `debugger/` 与产物的关系，再写约定 |

## 不变量

| 状态 | 编号 | 陈述（规划） | 检测 |
|---|---|---|---|
| [ ] | N-M4-1 | 浮点折叠宿主 / guest 一致 | 待补 |
| [ ] | N-M4-2 | 调用点实参类型 / 个数与签名一致 | 待补 |
| [ ] | N-M4-3 | `.trvo` 导入的类型串与本地 Type 解码一致 | 待补（现有 `trirv_cc_trvo_link` H 组是间接的） |
| [ ] | N-M4-4 | sret 隐藏指针类型与返回类型一致 | 待补 |
| [ ] | N-M4-5 | musl 兼容层不污染核心 | 待补 |
| [ ] | N-M4-6 | C23 关键字 / 属性语义 | 部分已有（`trirv_c11_c23_cc.py` 32 项） |
| [ ] | N-M4-7 | 调试信息与优化 Pass 的交互 | 待补 |

## 硬门禁

| 状态 | 编号 | 名称 |
|---|---|---|
| [ ] | G-M4-1 | 浮点折叠一致 |
| [ ] | G-M4-2 | 调用签名匹配 |
| [ ] | G-M4-3 | `.trvo` 解码一致 |
| [ ] | G-M4-4 | ABI 边界图 + 校验 |

## 形态矩阵

| 状态 | 模块 | 完成条件 |
|---|---|---|
| [ ] | 浮点 | 解封后建 `tests/matrix/` 下的浮点模块矩阵（≥ 3 正例 + 3 边界例） |
| [ ] | C23 关键字 / 属性 | `tests/corpus/c11_c23/` 的语料接入模块矩阵索引 |
| [ ] | ABI / 调用约定 | `tests/matrix/` 下的调用约定模块矩阵 |

## 内存安全（M4 口径，不在本清单销项）

M4 **不内化 guest sanitizer**（决策见 [`ADR-53`](ADR-53-MEMORY-SAFETY-STANCE.md)；M3 已定同样口径）。
C23 特性变多会带来新的语义陷阱，替代覆盖按这个顺序加，不加运行时：

1. 形态矩阵扩面（`tests/matrix/` 每个新特性 ≥ 3 正例 + 3 边界例）；
2. 定向探针（宿主 selftest 全绿不算数，必须 guest 自编译验证——DEF-SEG-01 的教训）；
3. 继续用宿主 ASan/UBSan 检测 `trirv_cc` 自身（`--san` 全量），口径写明「不是 guest sanitizer」。

「guest sanitizer 可行性评估」不在 M4，挂在 [`M5-pending.md`](M5-pending.md)。

## 性能待办（记档，不预建缓存）

**`type_compatible` 的结构化回退**（[`../cc/trirv_type.c`](../cc/trirv_type.c) `:805`）：

```text
现状：先 a == b 指针快路径（驻留保证同构只分配一次），不同才递归结构比较。
      12 处 intern(...) 覆盖全部构造器；跨上下文的回退（TRVO 导入、incomplete、TY_OPAQUE 按 tag）
      是语义必需，不是驻留缺陷。
结论：不返工、不建类型等价缓存。
      缓存会掩盖驻留缺陷（缓存命中率高 = 驻留漏了也会被掩盖），且跨上下文 key 不可靠。
待办：若将来 TRVO 导入成为热点，先量（perf 计数：指针命中率 / 递归深度 / 调用次数），
      再决定是否建缓存；不许在无数据时预建。
```

| 状态 | 项 | 触发条件 |
|---|---|---|
| [ ] | `type_compatible` 热点测量（指针命中率 / 递归深度） | TRVO 导入批次出现可测性能回归时 |
| [ ] | 若测量显示回退占主，评估「按 `sdef` 身份 + tag 的二分索引」 | 上一条测出结论之后 |

## 浮点转换遗留待办（B3-4/U3 收缩令留下）

| 状态 | 项 | 前提 | 排期 |
|---|---|---|---|
| [x] | DEEP-CX-ABI：嵌套 struct 内复数成员的载体内存布局 ABI 对齐 ✅ U4-b 销项（`424c3059` / 账本 108 / `trirv_cc_complex_nested.py` 31/0 `--red` 4/4；递归+visited+depth=16、21 形态两列对拍、mx455 真计时 <5s） | 已解决：环检测 A+B（§2）+ depth 32→16 实证订正（§2.5） | U4-b 已销（2026-12-12）；>16 层须换结构指纹判环 |
| [x] | B4-0：赋值语句整浮转换两个真 bug ✅（账本 109 / `d79b9931` / `trirv_cc_f2i_contract.py` 16/0 `--red` 3/3；bug A fsem 判据反转 + bug B eval_store 三处发射 + walker 槽判据；float_guard 9 条据实证转出 91/91） | 已解决：验真修正 f2i 本身正确（208 是一元负污染属 B4-c） | B4-0 已销（2026-12-12）；字面量 `-3.9` 留 B4-c，U4-a' 窄化推迟到 B4 后 |
| [x] | B4-a：F 比较发射地基 + eval_bin 值上下文比较接生产 ✅（账本 110 / `fd19f077` / `trirv_cc_fcmp_emit.py` 39/0 `--red` 6/6；emit_fcmp_v 值域包装 + 订正 `<=`/`>=` 交换方向 + 26 对抗值 printf 对拍；float_convert/float_guard 比较负例据实证转出、fval_domain 11→14 固化表 selftest 43→55） | 已解决：VM tf_cmp 本就正确纯发射缺口；前置方案方向写反已订正落档 §2.1 | B4-a 已销（2026-12-12）；真值上下文字 B4-b、一元负/`-0.0` 字 B4-c、复合赋值字 B4-d |
| [x] | B4-b：浮点真值上下文放行 + 条件比较假绿修复 ✅（账本 111 / `7f6b29cd` / `trirv_cc_ftruth.py` 34/0 `--red` 6/6；gen_brfalse/gen_brtrue 复用 B4-a 比较结果；裸真值 SLTU(raw!=0) 因 FEQ 版 JAL 超 imm13；float_guard 6 条真值负例据实证转出） | 已解决：`if(-3<-2)` 假绿；FEQ 版超 imm13 实证订正为等价口径，FEQ 与 -0.0 留 B4-c | B4-b 已销（2026-12-12）；一元负/`-0.0` 字 B4-c 须同笔恢复 FEQ+搬运槽、复合赋值字 B4-d |
| [x] | ARCH-TRAMPO：TRV2 JAL 长跳转跳板（veneer-in-place）✅（账本 112 / `f8d63af7` / `trirv_cc_trampo.py` 10/0 `--red` 2/2；槽窗 199290 判据 + LUI/ADDI t3 + JALR rd 5 槽展开 + SYMRAW 随流重写；far 800096 tryte 强制越界 VM=宿主 oracle、near 44851 槽零膨胀；AUIPC 验真不可用弃用、实现坑四项实录 ARCH-TRAMPO-PREFLIGHT §2） | 已解决：imm13 架构瓶颈（用户裁决拆独立批）；整数口径被拒（浮点语义泄露=技术债且更占空间） | ARCH-TRAMPO 已销（2026-12-12）；B4-c 恢复原计划（FEQ+搬运槽+一元负+-0.0，RED 锁 /tmp/b4c_fneg_red.py 3/21） |
| [x] | B4-c：一元负 `-a` + emit_ftruth 升级 FEQ(a,+0.0) + -0.0 精确语义 ✅（账本 113 / `f2343538` / `trirv_cc_fneg.py` 24/0 `--red` 3/3；emit_fneg_raw 符号 trit 翻转 raw±P_SIGN、emit_ftruth FEQ+FCVT.F(ZERO)+搬运槽恢复、fsem 双通道放行含复数排除、N_UN 类型传播、fsem_init 类型判据改 adt、float_guard 一元负 2 条据实证转出） | 已解决：imm13 由 ARCH-TRAMPO 兜底；实现坑四项（双临时槽/类型传播/adt 判据/复数排除）实证修复 | B4-c 已销（2026-12-12）；复合赋值字 B4-d、窄化 U4-a'、收官 B4-e |

```text
DEEP-CX-ABI：嵌套 struct 内复数成员的载体内存布局 ABI 对齐 ✅ 已销项（U4-b，2026-12-12）
  销项实证：src_sha256_16=424c305927a5eded / 账本 108 / tests/trirv_cc_complex_nested.py 31/0（--red 4/4）
    type_has_complex 递归化：visited 指针集判环 + depth=16 实证兜底 + 栈上 seen[32]（不进堆峰值）；
    21 形态 trirv_cc+VM 两列对拍（嵌套/匿名/复数数组/union/传参/拷贝/写回/负值）全绿；
    mx455（40 层匿名 struct）真计时 0.008s < 5s（删 depth → TIMEOUT>12s 真红）；
    tri-tcc `_Complex is not yet supported` 按 ADR-17 登记豁免不藏 XFAIL。
  历史现状（已修复）：一层查漏报嵌套复数 → 叶子 double 走 FCVT 无 raw-move 槽 → rc=2
  排期警示：depth 原拟 32 实测 mx455 指数爆炸 167s（同构匿名 struct 每层新 Type 指针使
    visited 判不住环），订正 16（覆盖 ≤4 层留 4× 余量）；将来 >16 层须换结构指纹判环
  关联：账本第 108 条、ADR-56 U4-b 段、INVARIANTS I-22、docs/U4-PREFLIGHT.md §2+§2.5
```

## 批次排期

未排。M4 依赖 M3 完成（含 M3.5 TF45 双轨解封）。排期时在本节列出批次、每批销哪几项。
