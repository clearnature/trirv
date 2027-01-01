# TriRV ISA 与离散数学库（Base/Trit + 八要素展示群）对齐审计

> 2026-11-30。对照物：`~/work/discrete-mathematics`（只读，不运行其门禁）。
> 目的：回答两个问题——**ISA 底层定义偏离数学库了吗？我们在使用序吗？**
> 结论先行：GF(3) 代数核心对齐；`negate` 与 `⊗` 均可由现有指令复合表出，无需新增 ISA；
> ISA 在表示层额外引入格运算与序（文档化扩展）；`tryte` 宽度是不同编码要求，
> 不做技术对齐。**2027-01-02 ADR-64 增补**：CSR 地址有效域按 4320D 信息轨道拓扑对齐为 4320
> （6 轴×720，54 个 ECC 拓扑冗余）——这是 ISA **原生三进制语义层**的对齐，不是 2b/t 物理层对齐。

## 1. 对照源

| 来源 | 内容 |
|---|---|
| `src/Sovereign/Base/Trit.agda` | `Trit{T₀,T₁,T₂}`、`tritToℕ`(0/1/2)、`_⊕_`(模 3 加)、`_⊗_`(模 3 乘)、`negate`、`c3-cw/c3-ccw`、§4 5 trit/byte 打包 |
| `src/Sovereign/Foundation/Base.agda` | 独立 `Trit`、`_+ᵍᶠ_`、`gf3Neg`；**`Tryte = Vec Trit 6`（729 态）** |
| `src/Sovereign/Application/Geometry/ProjectiveCore.agda` | `c3 x = x ⊕ T₁`、`c2: T₁↔T₂`、G 在 T⁶ 上的作用 |
| `src/Sovereign/Synthesis/Physics/HolographicSpace.agda` | `theorem-maximality-4320`：729×6−54=4320 |
| `docs/duodecimal/11-type-theory-presentation.md` | 八要素展示群（载体/生成元/关系/相位/时钟/归零/刚性/核对）；「要素数 8 ≠ 元素数 12」 |
| `src/Sovereign/Synthesis/CRT/TQ10.agda` / `NumberTheory/LCM.agda` | `pack5/unpack5`：5 trit 打包字节（243 态） |

ISA 侧：`isa/isa.py:4`（非平衡 0/1/2）、`vm/c/vm.c:558-572`
（LUT 构造）、`vm/c/vm.c:1454-1458`（TAND/TOR/TNOT/TNEG/TSEXT）、
`vm/trirv_vm.py:1115-1137`（PyVM 同源实现）。

## 2. 代数核心：对齐

| 数学库 | ISA | 判定 |
|---|---|---|
| `Trit {T₀,T₁,T₂}`，`tritToℕ` = 0/1/2（`tritToℤ T₂=+2`，**非平衡**） | 寄存器/字 = 45 trit，每 trit 0/1/2 | ✅ 对齐 |
| `_⊕_`：模 3 加（`T₂⊕T₂=T₁`） | `OP_XOR` / `LUT_XOR[a][b]=(a+b)%3` | ✅ 对齐 |
| `c3-cw x = x⊕T₁` | `LIT1`：逐 trit `(t+1)%3` | ✅ 对齐 |
| `c3-ccw x = x⊕T₂` | `LIT2`：逐 trit `(t+2)%3` | ✅ 对齐 |
| `negate`：T₀→T₀,T₁↔T₂（加法逆/手征共轭，逐 trit） | 无单条指令；**两条复合精确表出**：`negate = TNOT∘LIT2 = LIT1∘TNOT` | ✅ 代数上可表出（243 值穷举恒等）。单条指令只是编码/性能优化，不是数学缺口 |
| `⊕-inverse : x ⊕ negate x = T₀` | `x ^ (TNOT(LIT2(x))) == 0` | ✅ 由复合 negate 成立；单用 `LIT2` 不成立（x=0 得全 2s），反例保留作区分 |
| `(x⊕x)⊕x = T₀` | `x ^ x ^ x == 0`（逐 trit） | ✅ |
| 有限穷举/refl 风格 | LUT 243×243 全表 | ✅ 同一有限主义口径 |

## 3. 表示层扩展（数学库没有，ISA 有）

| ISA | 语义 | 与库的关系 |
|---|---|---|
| `TAND`/`AND`（也 `TMIN`） | 逐 trit `min(a,b)`，自然序 0<1<2 | 扩展：`Trit.agda` **无 min/max、无 `≤`** |
| `TOR`/`OR`（也 `TMAX`） | 逐 trit `max(a,b)`，自然序 0<1<2 | 同上 |
| `TNOT`（C 的 `~`） | 逐 trit `2−t` | 扩展：库无此运算；**不是 `negate`**（`negate(0)=0`，`TNOT(0)` 为全 2s）。词级恒等 `TNOT(x) ≡ −x−1 (mod 3^45)`，即 C 二进制 `~` 的三值对应 |
| `TNEG` | 词级三补码取负 `u(−a)` | 扩展：库只有逐 trit `negate`，无 45-trit 词级加法逆 |
| `ADD/SUB/MUL/DIV/REM` | 词级整数环 `Z/3^45` 运算（带进位） | 扩展层：**不是** GF(3) 逐 trit 运算。`x+x+x=3x ≠ 0`，而 `x⊕x⊕x=0` |
| `LB/LH/LW4/TSEXT` | 按 `(3^n−1)/2` 阈值做三补码符号扩展 | 扩展：库的 Trit 无符号（`T₂=+2`）；ISA 的“符号”是词级数值约定，不是 trit 值 |

**逐 trit 运算的可表出性**：
1. `negate` **无需新增指令**：`negate = TNOT∘LIT2 = LIT1∘TNOT`（两条现有指令，243 值穷举恒等）。
   加单条指令只省一条指令周期，属编码/性能选择，不是数学层必要性。
2. 通用逐 trit 乘法 `_⊗_` **没有单条指令，但可由现有运算复合表出**（显式构造）：

   ```
   χ1(a) = min(a, TNOT(a))          // a=1 → 1，否则 0
   χ2(a) = χ1(LIT2(a))              // a=2 → 1，否则 0
   τ(χ)  = LIT1(TNOT(χ))            // 0→0，1→2
   mask(b, χ) = min(b, τ(χ))        // χ=0→0；χ=1→b（保 0/1/2）
   neg(b) = TNOT(LIT2(b))           // 库 negate
   a⊗b = mask(b, χ1(a)) ⊕ mask(neg(b), χ2(a))
   ```

   验证：9/9 逐 trit 真值表 + 300 组随机 45-trit 字（`tests/trit_algebra.py`）。
   `MUL` 仍是词级整数乘法（带进位），不替代逐 trit `_⊗_`。

**库内注释勘误**：`Trit.agda:235-237` 称「negate = c3-ccw 因为 −1≡2 mod 3」，
但作为 `Trit` 上的函数二者在 `T₀` 处不同：`negate T₀ = T₀`，`c3-ccw T₀ = T₀⊕T₂ = T₂`。
该等式只在非零元上成立；引用时以函数定义为准，勿以注释为定理。

## 4. 我们在使用序吗？——是，但只在表示层

- **数学库**：`Trit.agda` 不定义 `≤`/`<`，不定义 min/max；GF(3) 作为域**不存在**
  与 `⊕/⊗` 相容的全序；T⁶/群轨道/展示群八要素都不含序。
- **ISA 确实用序**：
  1. `TAND/TOR`：逐 trit 自然序 `0<1<2`（`LUT_MIN/MAX`）；
  2. `SLT/SLTU/SLTI/SLTIU`：45-trit 词的**有符号/无符号数值序**（三补码）；
  3. `LB/LH/LW4/TSEXT`：以 `(3^n−1)/2` 为阈值的符号约定（数值序）。
- **判定**：这是**编码/机器层的序**，不是 GF(3) 域序，也不是数学库的对象。
  工程上比较/排序必需；但不得把 `min/max` 或 `<` 当作域运算或域序使用。
  `tests/trit_algebra.py` 锁定该边界（含 `ADD` 与 `XOR` 的层级反例）。

## 5. `tryte` 宽度：不同编码要求，不做技术对齐

- 库内 `Foundation/Base.agda:76`：**`Tryte = Vec Trit 6`**，729 态 = `3^6` = T⁶。
- 库内 `Base/Trit.agda` §4：硬件 VAVX3 用 **5 trit/byte** 打包（243 态）；
  `TQ10.agda`/`LCM.agda` 的 `pack5/unpack5` 也是 5 trit 打包字节（注释亦称 tryte）。
- **ISA 口径**：tryte = **5 trit = 243 态**，word = 9 tryte = 45 trit。
  这是机器打包的编码选择（对应库的 5-trit 硬件打包），与数学层的
  `Foundation.Base.Tryte`（6 trit / T⁶）**不要求技术对齐**。
- 仅提醒：不要把 TriRV 的 5-trit 打包态说成 T⁶（729 态），也不要把 4320
  （独立自由度）当作字长/元素数。两者是不同编码层的对象，无需互相对齐。

### 5.1 ADR-64 增补（2027-01-02）：4320 对齐到 CSR 语义地址域

- **数学证明（实读并 Agda 2.9.0 实测 exit 0、0 postulate）**：
  - `Sovereign/Algebra/Holographic/4320D.agda`：`dim-4320-expanded : 4320 ≡ 2*12*36*5`（:67）；
    `t6-yao-space = 729*6`（:102–103）、`gauge-redundancy-54 = 54`（:105–106）、
    `dim-4320-729 : 4320 ≡ t6-yao-space ∸ gauge-redundancy-54`（:108–109）、
    `gauge-is-27x2 : 54 ≡ 27*2`（:119–120）、`independent-info-is-4320`（:126–127）。
  - `Sovereign/Application/Geometry/ProjectiveOrbit.agda`：`total-yao-space = 729*6`（:33–34）、
    `G-cardinality = 54`（:37–38）、`info-dim-4320 = 729*6 ∸ 54`（:41–42）、
    `shao-yong-identity : 729*6 ∸ 54 ≡ 4320`（:53–54）。
  - `Sovereign/Synthesis/Combinatorics/BurnsideT6.agda`：`yao-4320`（:137）；
    并证明 G=(C₃)³×C₂ 在 T⁶ 上的实际轨道划分为 14 条（1×27 + 13×54 = 729，:143–207）。
    **4320 是独立信息维度，不是 Burnside 轨道条数**（BurnsideT6 注释明确“非 Burnside”）。
  - `Sovereign/Algebra/Analytic/SpecialValues.agda`：`fact-6 : 720 ≡ 720`（:28）、`fact-recurrence-6`（:31–32）。
  - 只读库 `docs/discrete-projective-geometry.md` :26/:38/:44–48 把 54 记为
    **ECC 拓扑冗余**（`|(C₃)³⋊C₂|`）、4320 为独立信息维度。
- **编码约定（用户六轴/主循环解释，非库中既有定理）**：原始 CSR 域
  `2×3^7 = 4374 = 6×729`（6 个结构轴）；每轴 `6! = 720` 个唯一因果序列对应轴内偏移
  `0..719`，每轴余下 9 个、共 `6×9 = 54` 个为 ECC 拓扑冗余；主循环 `720×6 = 4320`。
  库中没有单独形式化“6 轴×720 主循环”的 Agda 定理；该句按用户解释落入 ISA 编码。
- **落点**：`isa/isa.py` 的 `csr_topology_ok()`；汇编器、双 VM 与 C 编译器对象输入拒绝 54 个
  空洞；`tests/csr_4320_e2e.py`（48 PASS / 0 FAIL）。详见 [ADR-64](../ADR-64-csr-4320-topology.md)。
- **层级边界（D3=A，2027-01-02 确认）**：语义地址域是 **7 trit × 2 bank = 4374**
  （4320 有效 + 54 ECC 冗余），**不是 8-trit/6561**。2b/t 物理层（每 trit 2 bit；
  8 trit=16 bit 容器，65536 位串中合法三进制 6561、含 `11` 58975；或 15b 直驱
  1 bank+7×2b/t：32768 位串、语义原域 4374；或 13b 二进制压缩：8192 串、4320 有效）
  是硬核/RTL 规划契约，当前未实现；当前 VM 软核走 base-243，不建模 2b/t、
  不实现 `11` 陷阱。效率口径：10.01% 是 16b 位串合法率，非效率；4320 状态在
  16b/15b/13b 中信息效率分别约 75.48%/80.51%/92.90%。详见
  [ADR-64](../ADR-64-csr-4320-topology.md) 与 [4320-CSR-REFERENCE.md](../fpga/4320-CSR-REFERENCE.md)。

## 6. 八要素展示群：ISA 只覆盖加法生成元层

| 八要素 | 数学库 | ISA |
|---|---|---|
| 载体 | `DuodecPoint = Trit × AlphaPower` | 45-trit 寄存器/内存（只有 Trit 分量） |
| 生成元 | `Trit`（F₃ 加法）+ `AlphaPower`（⟨α⟩ 乘法相位） | Trit 加法侧：`⊕`/`c3`，`negate` 由 `TNOT∘LIT2` 复合；**无 AlphaPower** |
| 关系 | `⊕³=T₀`、`α⁴=a₀`、`α²=−1`、`mixedOp^12` | 只有 `⊕³=T₀`（`x^x^x==0`） |
| 相位 | 每元素 C₄ 相位 | 无 |
| 时钟 | `mixedOp^12` 走钟 | 无 |
| 归零 | `ZeroOblivion` record 四层 | 无 record 层；仅有 `⊕³=T₀` |
| 刚性 | GF9 Frobenius / `galoisConjugate` | 无（`TSEXT` 不是 Frobenius） |
| 核对 | refl 穷举 + N1–N10 约束 | LUT 穷举（仅三值运算面） |

结论：ISA 是**八要素展示群之下的加法生成元/字级机器层**，不是其实现，
也不声称实现相位/时钟/刚性。这是**层级范围差异**，不是代数矛盾。
「要素数 8 ≠ 元素数 12」同样适用：不得把 4320 当元素数。

## 7. 总结

1. **代数核心对齐**：Trit 编码、`⊕`（XOR）、`c3-cw`（LIT1）、`c3-ccw`（LIT2）与库逐点一致；
   库的 `negate`（加法逆）无单条指令，但由 `TNOT∘LIT2`（= `LIT1∘TNOT`）精确表出——
   **不需要新增 ISA 指令**，单条化只是编码/性能选择。
2. **有表示层扩展**：min/max（自然序）、`TNOT=2−t`、词级 `TNEG/ADD/MUL`、符号扩展。
3. **我们使用序**：仅在编码/机器层；GF(3) 域与数学库均无序。
4. **命名冲突**：TriRV tryte=5 trit（PackedByte），非库 `Tryte`=6 trit（T⁶）。
5. **逐 trit 环运算闭合**：`negate` 与 `⊗` 均可由现有指令复合表出（显式构造 + 穷举/随机验证）；
   单条指令只是编码/性能优化。`MUL` 是词级整数乘，不替代 `⊗`。
6. **库内注释勘误**：`negate = c3-ccw` 在 `T₀` 不成立（0 固定 vs 0→2）。

验证：`tests/trit_algebra.py`（穷举 243 值 + 指令级真值表 + 序/层级反例）。
