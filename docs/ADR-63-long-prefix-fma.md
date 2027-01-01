# ADR-63：长指令前缀协议与 FMA 编码冻结

- **状态**：已裁决（2027-01-02，用户）
- **范围**：TriRV 长指令前缀（opcode 26，40 trit / 8 tryte）与 class 0 FMA（4 操作数标准 FMA）；PyVM/CVM、`isa/asm.py`、C 编译器对象输入（ITAB fmt=6 + `.trvo` LINE 双槽汇编）一次做全
- **前置**：本 ADR 的编码冻结必须先于实现；实现范围按用户裁决一次做全（规范、编码、PyVM/CVM、汇编器、测试、文档），不分批、不做 FMA-to-dst 累加型或 FMUL+FADD 近似。

## 1. 为什么需要长指令

现有全宽指令为 20 trit，字段已经是 `op(3)+rd(4)+funct(2)+rs1(4)+rs2(4)+funct2(3)=20`。标准 FMA 需要 4 个寄存器（rd、rs1、rs2、rs3）：

| 字段 | 宽度 | 累计 |
|---|---:|---:|
| op | 3 | 3 |
| rd | 4 | 7 |
| rs1 | 4 | 11 |
| rs2 | 4 | 15 |
| rs3 | 4 | 19 |
| 剩余 | 1 trit（3 状态） | 20 |

1 trit 不足以编码 4 个 FMA 变体 + 5 个舍入模式 + 2 个精度。因此 FMA 使用 **40-trit 长指令**；不接受把 rs3 隐含为 rd 的累加形式，也不接受先乘后加的非融合近似。

## 2. 长指令前缀协议（冻结）

**opcode 26 = 长指令标记**（40 trit = 8 tryte）：

| 字段 | 宽度 | 位置 | 说明 |
|---|---:|---|---|
| `op` | 3 trit | `t0–t2` | 固定 **26** |
| `class` | 3 trit | `t3–t5` | 9 类 |
| `payload` | 34 trit | `t6–t39` | 布局随 class 定义 |

**`class` 分配（一次冻结）**：

| class | 类别 | 状态 |
|---:|---|---|
| **0** | **FMA（4 寄存器浮点）** | **本次冻结** |
| 1 | 大立即数 / 绝对地址 | 冻结（v1.0 协议，本次不实现语义） |
| 2 | 向量 / SIMD（TV 预留） | 保留 |
| 3 | 原子 / 系统扩展 | 保留 |
| 4–8 | 保留 | 保留 |

**取指与 PC 规则**：

- PC 处 `op(3) != 26` → 短指令（20 trit / 4 tryte），`PC += 4`。
- PC 处 `op(3) == 26` → 长指令（40 trit / 8 tryte），`PC += 8`。
- 槽制（TRV1）中长指令占 **两个连续 20-trit 槽**（低半字 + 高半字）；PC 仍以 tryte 计，必须 4 tryte 对齐，`IALIGN = 4` 不变。
- TRV2 流制中长指令占 **8 tryte**；既有 TC 3 tryte / 全宽 4 tryte 的流制宽度规则与 D-03（流制精确命中指令起点）不变；长指令从指令起点开始，按 8 tryte 消耗。
- `opcode 24/25` **不动**（保留给 TB/TV，本次不占用）。
- 槽制长指令的两个半字：低半字 `t0–t19`（含 op=26、class 与 payload 低段），高半字 `t20–t39`。长指令不能被拆成两条 20-trit 指令解码；对低半字的单独 `decode` 只返回未定义（或由取指器配对高半字）。

## 3. FMA 长指令编码（class 0）

40-trit 精确排布：

| 字段 | 宽度 | 位置 | 值 |
|---|---:|---|---|
| `op` | 3 | `t0–t2` | **26** |
| `class` | 3 | `t3–t5` | **0**（FMA） |
| `rd` | 4 | `t6–t9` | 目标 freg（0–31） |
| `rs1` | 4 | `t10–t13` | 源 1 freg（0–31） |
| `rs2` | 4 | `t14–t17` | 源 2 freg（0–31） |
| `rs3` | 4 | `t18–t21` | 源 3 freg（0–31） |
| `var` | 2 | `t22–t23` | 变体（0–3；4–8 保留） |
| `rm` | 2 | `t24–t25` | 舍入模式（0–4；5–8 保留） |
| `prec` | 1 | `t26` | 精度（0=TF20，1=TF40，2 保留） |
| `reserved` | 13 | `t27–t39` | 必须为 0 |

合计：`3+3+4+4+4+4+2+2+1+13 = 40 trit`。

**非法编码规则**：`reserved != 0`、`var > 3`、`rm > 4`、`prec == 2`，或任一寄存器字段 `>=32`，均视为非法指令（`CAUSE_ILLEGAL_INSTRUCTION`）。

### 3.1 变体 `var`

| 值 | 指令语义 |
|---:|---|
| 0 | `FMADD`：`rd = rs1 × rs2 + rs3` |
| 1 | `FMSUB`：`rd = rs1 × rs2 − rs3` |
| 2 | `FNMSUB`：`rd = −(rs1 × rs2) + rs3` |
| 3 | `FNMADD`：`rd = −(rs1 × rs2) − rs3` |
| 4–8 | 保留（非法） |

### 3.2 舍入模式 `rm`

| 值 | 模式 | 含义 |
|---:|---|---|
| 0 | RNE | Round to Nearest, ties to Even（末位尾数 trit 为偶） |
| 1 | RTZ | Round toward Zero |
| 2 | RDN | Round Down（向 −∞） |
| 3 | RUP | Round Up（向 +∞） |
| 4 | RMM | Round to Nearest, ties to Max Magnitude |
| 5–8 | 保留（非法） | — |

注：FMA 的精确结果是有限 base-3 有理数；相邻可表示数的中点含因子 2 的分母，不能等于有限 base-3 有理数，因此本格式下 RNE 与 RMM 对 FMA 产生相同结果；两者仍各自按定义实现并由测试锁定。

### 3.3 精度 `prec`

| 值 | 格式 | 参数 |
|---:|---|---|
| 0 | TF20 | 1+5+14，bias=121，max_exp=242 |
| 1 | TF40 | 1+10+29，bias=29524，max_exp=59048 |
| 2 | 保留（非法） | — |

### 3.4 指令清单（8 条）

| 指令 | `var` | `prec` |
|---|---:|---:|
| `FMADD.TF20` | 0 | 0 |
| `FMADD.TF40` | 0 | 1 |
| `FMSUB.TF20` | 1 | 0 |
| `FMSUB.TF40` | 1 | 1 |
| `FNMSUB.TF20` | 2 | 0 |
| `FNMSUB.TF40` | 2 | 1 |
| `FNMADD.TF20` | 3 | 0 |
| `FNMADD.TF40` | 3 | 1 |

**`INST` 计数**：当前主干已有 111 条（原 109 条 + A 扩展补齐 `AMOMINU/AMOMAXU` 2 条）。本次加入 8 条 FMA → **119 条**。用户口径中的 109→117 是 A 扩展合并前的旧基线；本仓库按实际主干 111→119 更新所有计数，不删除已有 A 指令。

## 4. FMA 语义（冻结）

### 4.1 值表示

TF 有限非零数：符号 `s ∈ {0,1}`、阶码 `E`、尾数 `M`：

```
value = (-1)^s × M × 3^(E - bias - (mant_trits - 1))
```

- 正规数：`E ∈ [1, max_exp-1]`，`M ∈ [3^(mant_trits-1), 3^mant_trits)`。
- 次正规数：`E = 0`，`M ∈ [1, 3^mant_trits)`；最小正次正规步进 `q0 = 3^(-bias-(mant_trits-1))`，次正规与 E=1 正规数连续衔接。
- `±0`：`E=0, M=0`（s 区分 ±0）；`±Inf`：`E=max_exp, M=0`；`NaN`：`E=max_exp, M≠0`。
- 本格式只有一类 NaN（无独立 quiet/signaling 位）；FMA 对任何 NaN 输入或无效运算返回规范 `QNAN`（`E=max_exp, M=1`，正号）。

### 4.2 FMA 精确计算

`FMADD` 系指令先计算**精确**的 `rs1 × rs2`，再与 `±rs3` 做精确加/减，最后只做一次舍入到目标精度。实现不得先舍入乘积再相加。

- 变体符号：`var 0/1` 乘积符号为 `s1 xor s2`，第三项符号按 ±rs3；`var 2/3` 乘积项整体取负。
- 特殊值优先级：
  1. 任一操作数为 NaN → 返回规范 NaN；
  2. `Inf × 0` 或 `0 × Inf` → 无效运算 NaN（无论 rs3 是否为 NaN，结果仍为 NaN）；
  3. 乘积为 Inf、rs3 为异号 Inf → 无效运算 NaN；同号 Inf → 该 Inf；
  4. 乘积为 Inf 且 rs3 有限 → 乘积 Inf；rs3 为 Inf 且乘积有限 → rs3 Inf；
  5. `±0 × ±0` 产生带乘积符号的零；零乘积与零 rs3 相加的零符号按 IEEE：同号保留、异号时仅 RDN 得 −0，其余 +0；有限非零 rs3 时结果就是 rs3；
  6. 精确有限结果为零（非零项完全抵消）→ 仅 RDN 得 −0，其余 +0。
- 溢出：结果量级超过可表示范围时：
  - RNE/RMM → 带符号 Inf；
  - RTZ → 带符号最大有限数；
  - RDN → 正数最大有限数、负数 −Inf；
  - RUP → 正数 +Inf、负数最大负有限数。
- 下溢：结果按 `E=0` 的次正规步进 `q0` 舍入；舍入为 0 时保留精确结果的符号（有限非零下溢到 ±0），精确抵消零按 §4.2 第 6 条。
- 舍入：按 `rm` 对精确量级在目标阶码的 1 个末位 trit 处取舍；`RNE` 平局取末位 trit 为偶数的候选，`RMM` 平局取量级较大的候选。舍入进位导致尾数达到 `3^mant_trits` 时进位到 `E+1`；`E=0` 次正规进位到 `E=1, M=3^(mant_trits-1)`。
- `fflags/fcsr` 异常标志不在本次范围（TF v2.0 另立）；FMA 本身不写 CSR。

## 5. 实现与验证范围

1. **规范层**：本 ADR-63；`docs/isa/trirv-isa-spec-v1.0.md` 新增长指令/FMA 章节，更新计数 111→119；`docs/isa/trirv-isa-contract-review.md` 同步。
2. **编码层**：`isa/isa.py` 增 8 条 FMA `INST` 条目；`encode_long_word()` 与长指令解码；`isa/gen_isa_h.py` 生成物同步；`isa/test_isa_completeness.py` 与 `tests/tri_isa_guard.py` 更新（长指令不纳入 20-trit 三字段空间审计，单独校验）。
3. **PyVM/CVM**：槽制下长指令按两个 20-trit 槽取指（PC+8）；TRV2 流制按 8 tryte 宽度；实现 `float.py`/`float.h` 的 FMA 精确整数算法，覆盖 4 变体 × 5 rm × 2 精度及 §4.2 边界，双 VM 逐位一致。
4. **汇编器与 C 编译器对象输入**：`isa/asm.py` 接受 8 条 FMA 助记符（`rd, rs1, rs2, rs3, [rm]`，rm 支持 0–4 或 `rne/rtz/rdn/rup/rmm`，缺省 RNE），输出 40-trit 单元素（槽数按 2 计）；C 编译器 ITAB 登记 8 条 FMA（fmt=6），`.trvo` LINE 文本由 `asm_long_parse()` 汇编为低/高两槽，`write_trv2`/TRV1 输出支持长指令（C 源码 codegen 不发射 FMA）。不改变现有 20-trit 编码与 `opcode 24/25`。
5. **测试**：新增 `tests/fma_e2e.py`，覆盖 8 条编码往返、4 变体、5 rm、2 精度、特殊值、Inf×0、±0、次正规、溢出/下溢、非法保留字段/寄存器、PyVM×CVM 逐位差分，并登记 `tests/run_all_tests.py`。
6. **回归**：`vm_`、`compact_e2e`、`trv2_e2e`、`trv2_relax_e2e`、`cc_trv2_sym`、`selfhost_std_lock` 等保持通过。

## 6. 明确拒绝的方案

- FMA-to-dst 累加型（`rd = rd*rs1+rs2`）——不满足标准 4 寄存器语义。
- FMUL+FADD 展开——非融合、两次舍入，不满足精确 FMA。
- 将 FMA 塞入现有 20-trit R 型（裁寄存器或隐式 rs3）——不采用。
- 占用 opcode 24/25——不采用（保留给 TB/TV）。
- 修改 `IALIGN=4` 或槽制 PC 规则——不采用。
