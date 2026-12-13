# ARCH-TRAMPO 前置验真与实现口径

批次：ARCH-TRAMPO（JAL 长跳转跳板基础设施）· 2026-12-12
裁决来源：用户长文《决策：拒绝选项 2，采纳选项 1，但拆成 ARCH-TRAMPO 独立批前置》

## 0. 裁决要点（原文口径）

- 拒绝整数口径（`raw!=0 && raw!=ZERO_NEG`）：浮点语义泄露到整数路径是技术债，
  且两条整数比较实际比一条 FEQ 更占空间。
- imm13 越界是 TRV2 后端架构瓶颈，不是 B4-c 一家的困境；TRV2 有 JAL+imm13
  而无 trampoline 是后端缺失基础设施。
- ARCH-TRAMPO 独立批前置：TDD 先行、独立提交、不改现有行为、变异真生效、
  不推远端；完成后 B4-c 恢复原计划（FEQ 升级 + 一元负 + -0.0）。

## 1. 前置验真四项（全部落地实证）

| # | 问题 | 结论 | 证据 |
|---|---|---|---|
| 1 | TRV2 有 JALR 吗 | **有**。op=6，I 型（rs1=trit9..12，imm=trit13..19）。VM exec：`pc = align(rs1+imm)`，packed 流制严格命中指令起点（未命中停机），槽制向下取整 | vm/trirv_vm.c:1937 / vm/trirv_vm.py:1022-1034；Python VM 语义实验（JALR ra 链接=JALR 下一条 tryte 8，绝对目标跳转、ra 回跳 slot3 全对） |
| 2 | 有 AUIPC 吗 | **有但不可用于跳板**。exec 语义 `rd = PC + immraw*3^7`——无符号、2187-tryte 粒度、不可负向（跳目标常在调用点前方且几乎不在 2187 边界） | vm/trirv_vm.c:1939 `case OP_AUIPC:v->reg[rd]=u(oldpc+immraw*POW3[7])`。裁决书原案 "AUIPC+JALR" 不可行，改 LUI/ADDI 绝对装载 |
| 3 | 汇编器单遍/多遍 | 多遍：多轮定点计数（while idx!=prev，2~3 轮收敛）+ ASM_FINAL 编码轮 + 外层 RELAX_HIT 弛豫迭代（≤6 轮）+ write_trv2 delta 重写。ADR-16 分支弛豫（rlx_mark→计数占 2 槽→编码展开→收敛）是成熟先例，veneer 挂同一框架 | cc/trirv_cc.c assemble_all；ADR-16 |
| 4 | TRVO 跳板重定位 | **无需新机制**。TRVO 是文本汇编导出（LINE 记录）、导入端重汇编；TRV2 内部函数地址常量段（LINK.SYM_S/E/LBL + write_trv2 按 off[] 重编、NOP 填充）已是现成「地址随流重写」，veneer LUI 槽的 SYMRAW 表直接复用同一循环口径 | write_trv2 函数地址常量段重编循环 |

## 2. 实现形态：veneer-in-place（5 槽原位占位）

越窗 `JAL rd, target` 在汇编层原位展开为：

```text
LUI  t3, hi          # SYMRAW 登记槽号+标签槽，write_trv2 按 off[] 随流重编
ADDI t3, t3, lo      # TRV_COMPACT=1 时总占此槽，即使编码阶段 lo==0
JALR rd, 0(t3)       # rd 沿用原 JAL rd：RA=链接返回 / ZERO=纯跳
0                    # 剩余固定槽（ADD zero,zero,zero）
0                    # 共占 TRV_TRAMPO_SLOTS=5 槽
```

- **判据**（`TRV_TRAMPO_SLOTWIN 199290`）：TRV2 imm13 窗 ±797161 tryte，
  密度 3~4 tryte/槽 → 保守槽窗 = 797161/4。4×199290=796160 确定装得下；
  199291 起可能越窗必跳板（可能越就跳，绝不漏）。TC 近调用（±2460）先行判定
  不受影响。
- **计数/编码一致**：veneer 行计数 `idx += TRV_TRAMPO_SLOTS(5)`；编码轮按
  RLX 表 `RLX_TRAMPO[rlx]` 分派 `asm veneer 展开`；外层 RELAX_HIT 迭代收敛。
- **write_trv2 零决策**：只新增 SYMRAW 重写循环（与既有 LINK.SYM 段重编同
  口径：`taddr = off[标签槽]`，off[] 已是 tryte 偏移**勿再 ×4**——踩过一
  次实证）；LUI/ADDI 词刷新，JALR 词不动。压缩 TRV2 即使初算低段为零也预留 ADDI 槽，
  否则实际 `off[slot] % 2187` 非零时没有槽可刷新（DEF-TRAMPO-LO-01）。
- **安全性验真**：调用点活跃临时在 JAL 前已压 CSAVE（eval N_CALL「2) 保存
  活跃临时」先于 emit_jal）；t3=28 是 caller-clobbered；`JALR ra` 链接=
  JALR 下一条 = 原单槽 JAL ra 返回地址（Python VM 实验与本锁 T2 端到端实证）；
  `JALR zero, 0(t3)` 纯跳已在生产尾声使用。

### 实现期挖出的五个坑（全部实证修复）

1. **编码轮前向引用**：rec_label_slot 只在 RELAX_MODE 下用 prev_label；编码轮
   对前向函数标签 lt=-1。veneer 判距需要上一轮布局 → rec_label_slot 增加
   `!RELAX_MODE` 时 prev_label fallback（计数轮 fallback 在 JAL 块内补）。
2. **SYMRAW 表跨轮污染**：NSYMRAW=0 复位放外层 for 循环外 → 6 轮迭代累积
   陈旧记录，把正确 LUI 覆盖回旧值。复位必须在每轮外层开头，且只登记
   ASM_FINAL 轮。
3. **off[] 口径**：write_trv2 的 off[] 是 tryte 偏移表；`taddr=off[lbl]*4`
   多乘 4 使跳板落点偏 4 tryte（跳过 FP 建立指令 → 栈溢出实证）。与既有
   LINK.SYM 段重编 `nv=off[SYM_LBL[s]]` 同口径修正。
4. **计数轮前向引用**：veneer 判据首轮对前向标签 lt=-1 永不触发（_start 的
   JAL main 漏标记 → main 头部被执行期踩烂）。JAL 块计数轮补 prev_label
   fallback 后 outer0 即标记。
5. **压缩低段槽**（DEF-TRAMPO-LO-01）：若 slot*4 的 lo==0 就省 ADDI，压缩后
   `off[slot]%2187` 可能非零，但固定的 SYMRAW 记录没有低段槽可写。`TRV_COMPACT=1`
   时即使初始 lo 为零也发 ADDI 0；write_trv2 用实际 `off[]` 刷新该槽，槽数不变。

## 3. 验收实证

| 项 | 结果 |
|---|---|
| 强制越界 | far（20 万语句，JAL≈800096 tryte > 797161）编译成功、VM 输出与宿主 gcc 一致（400002） |
| 低段边界 | T6 从实际标签槽表断言命中 slot 225261 = 2187×103，packed tryte 698857（余 1204）；T7 压缩 VM 与宿主均输出 2751246；T8 非压缩控制组同值；旧省槽变异输出为空（VM rc=0） |
| 空间影响 | near（4 万语句，JAL≈16 万 tryte < 窗）指令数 44851 不变、零 veneer 膨胀 |
| 独立锁 | `tests/trirv_cc_trampo.py` 15/0（V1–V7 + T1–T8）；`--red` 3/3（两项越窗变异 + M3 低段省槽变异，且非压缩控制仍绿） |
| 公共回归 | diffid 48/48 + 4/4、ASan/UBSan 0；L3 与 hermetic 固定点 PASS；堆 42.3%；fast 212/212 PASS、0 FAIL/XFAIL/XPASS/TIMEOUT（1022.6 秒） |

## 4. 对后续批次的影响

- B4-c 恢复原计划：emit_ftruth 恢复 FEQ(a,+0.0)+搬运槽、emit_fneg_raw
  （raw±P_SIGN 符号 trit 翻转）、-0.0 精确语义；RED 锁副本
  /tmp/b4c_fneg_red.py（3/21 真红）。
- B4-d（复合赋值）、U4-a'（窄化）、M4 C23 / M5 C++23 的源码增长不再受
  imm13 单点硬约束。
- 分支（BEQ/BNE）imm12 越界已有 ADR-16 反条件弛豫，本批不动。
