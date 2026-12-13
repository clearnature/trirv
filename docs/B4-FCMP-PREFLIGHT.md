# B4 开工前置分析（F 比较与真值转换发射）

> 用户裁决（2026-12-12）：U4-c 遇架构冲突——「转正比较/真值/一元负/复合赋值」需要新建
> F 比较发射后端（B4，六笔串行 U1-0→U4 时从未执行），不是删 guard 能解决的。用户裁定
> **先做 B4 再 U4-c**。本页是开工前置分析，不是实现。按纪律先出方案+验真，再 TDD 原子笔。
>
> 行号基于 `e8c283f`（U4-b，源码指纹 `424c305927a5eded` / 15427 行）。B4 全部完成前不推远端
> （本地已攒 8 笔，B4 各笔继续本地提交，U4 收官后一起推）。

---

## §0 验真结论（先验证再裁决，已实测）

### 0.1 VM 侧是真浮点比较，无需改 VM

- `vm/trirv_vm.c:2186-2188` 的 `L_FEQ/L_FLT/L_FLE` 调 `tf_cmp(f, freg[rs1], freg[rs2], opn, max_exp)`。
- `trirv_float.h:460` 的 `tf_cmp` 是符号/指数/尾数全序比较（`tf_dec` → 全序键 zero=0、
  num=±2、inf=±3；正规数先比 E 再比 M、负数取反），不是 raw 整数位比较。
- 有实测回归证据：`trirv_float.h:465-471` 注释记载曾把 TF_NUM 误映射成 0 导致
  `1e300 == 0`，由 TF45 扩域探针抓出并修复（PyVM 参考一直正确）。
- ISA/ITAB/汇编器三处齐全：`isa/trirv_isa.py:176` FEQ/FLT/FLE=(21,fu 0/1/2,funct2=1)，
  `cc/trirv_cc.c:326` ITAB 同，`cc/trirv_cc.c:12926` 汇编器 `d->op==21` 分支按
  `rd=整数, fs1/fs2=freg` 校验。

**结论**：B4 纯粹是**编译器发射面缺口**——`eval_bin`/`gen_brfalse` 从没调 FEQ/FLT/FLE，
只在 raw 整数上做 `SLT`/`SUB`。VM 不需要动。

### 0.2 当前比较"假绿"的实证（关 guard 后 VM 实测）

| 用例 | 期望 | 实测（关 guard） | 根因 |
|---|---|---|---|
| `-3.0 < -2.0` | 1（真） | **0** | raw 整数比较，负 TF45 尾数取反后序颠倒 |
| `-2.0 > -3.0` | 1（真） | **0** | 同上 |
| `0.5 < 2.0` | 1 | 1（碰巧对） | 同号同指数正数 raw 序 == 浮点序 |
| `double a=-3.9; int i=a;` | 253（-3） | **208** | 标量 f2i 负值也有缺陷（另案） |

这正是「格式相同 ≠ 字段语义相同」：TF45 raw 的整数序只在正数同指数下与浮点序一致，
负值/跨指数下背离。删 guard 放行 = 静默错编 = XPASS 死罪。**必须先建发射**。

#### §0.2b B4-0 开工验真修正（2026-12-12，实测推翻 §0.2 末行归因）

§0.2 表格末行「`double a=-3.9; int i=a;` → 208 = 标量 f2i 负值缺陷」**归因错误**，B4-0 开工复测订正如下：

| 实测项 | 结果 | 结论 |
|---|---|---|
| VM `tf_to_i128_trunc`（`trirv_float.h:131-156`） | `p.s ? -x : x`，符号位显式取反 | f2i 截断本身**正确**，无需改 VM |
| 声明初始化 `double a=1.0-4.9; int i=a;` | `-3`（253）✓ | gen_init_at 路径（12052）已接 `emit_fcvt_raw`，正确 |
| 赋值语句 `double a=3.9; int i; i=a;` | 编译拒绝 "double -> double" | **bug A（诊断层）**：fsem 5266-5268 目标节点 `f?n->l:n->r` 反转，f=0 时 from/to 都选中 n->r（浮点），误报 double→double |
| 只修 bug A 后 `i=a` | vm=65/95/32/176（错） | **bug B（代码生成层）**：eval_store 变量快路径（11301 裸 ADDI）与通用路径（11310 存前）缺整浮转换，静默存 TF45 raw |
| §0.2 的 208 来源 | 关**全部** guard 后一元负裸发射成整数 SUB | 是 `int i=-3.9` 的一元负静默错编污染（B4-c 范围），**非 f2i 缺陷** |

**B4-0 精确范围**（两个 bug 必须同笔修，缺一即 XPASS 死罪或仍编译拒绝）：
- bug A：fsem N_ASSIGN 目标节点改 `f?n->r:n->l`（与 N_IF 5277 行互补写法一致）。
- bug B：eval_store 变量快路径对类型不匹配跳过、通用路径存前接 `emit_fcvt_raw(v,0,d0)`。
- 验收用例用**减法构造负值**（`1.0-4.9`）隔离 f2i，避开 B4-c 的一元负拦截；字面量 `-3.9` 形态在 B4-c 覆盖。

### 0.3 真值/比较的形态边界（B4 要覆盖什么）

| 类别 | 形态 | 落点 |
|---|---|---|
| 关系比较（值上下文） | `i = (a < b)` 等 `< > <= >= == !=` | `eval_bin` → 结果落整数 TPOOL |
| 关系比较（条件上下文） | `if(a<b)` / `while` / `for` / `do` / 三目 cond | `gen_brfalse`/`gen_brtrue` 的 rel 分支 |
| 真值判断 | `if(a)` / `while(a)` / `!a` / `&&` / `||` / `switch(a)` / `x[a]` / `a?b:c` | 浮点值 → 与 0.0 比较 → 0/1；`&&`/`||` 短路 |
| 一元负 | `-a`、`i=-a` | FSUB(0,a) 或 raw 符号位翻转，见 §2.3 |
| 复合赋值 / ++-- | `a+=b`、`a++` | 展开成 N_ASSIGN{N_BIN}，接 F 算术后存回 |

**不在 B4 范围**（U4-c 后续或永久豁免）：`%`（C 对浮点本就非法）、`~`（非法）、
浮点↔指针强转（TRVO 边界）、经函数指针的浮点实参（签名不进类型系统）、负值 f2i 缺陷（另案）。

---

## §1 `emit_fcmp_v` 包装器设计（原称 B4-1 地基笔，已并入用户裁决的 B4-a）

### 1.1 值域约束（沿用 B3-3b 的 fval 隔离口径）

```
emit_fcmp_v(const char*op, int rd, int fs1, int fs2)
  ├─ op 必须是 FEQ/FLT/FLE（opcode 21，funct2=1 TF45 档）；FEQ.S/.S 档按 funct2=0 另判
  ├─ rd 是**整数**寄存器 0..31（比较结果是 0/1，落整数域）
  ├─ fs1/fs2 是 fval 虚拟号 64..95（trv_fidx 换算），整数号混入一律 return -1 不产记录
  └─ 底层 rec_pack 按 ITAB 条目编码（与 emit_frr 同构，但 fd 位放整数 rd）
```

**关键差异**（与 emit_farith_v 不同，别照抄）：算术的 fd/fs1/fs2 **全是 freg**；
比较的 **rd 是整数、fs1/fs2 才是 freg**。ITAB `{"FEQ",21,0,1,0}` 的 fu=0 是 funct、
funct2=1 是档位。`emit_frr(op, d, a, b)` 现成的 R 型编码可直接复用——它不校验寄存器
类别（碰巧），所以包装器必须在进入前手工判 `rd∈[0,31]`、`fs1/fs2∈fval`，否则整数号混进
freg 位会静默编出错误语义。这正是 B3-3b「格式相同≠字段语义相同」的同型陷阱。

### 1.2 机器码固化（isa.encode 独立 oracle）

取边界寄存器号组，逐位比对 `emit_fcmp_v` 产出记录与 `isa.encode("FEQ"/"FLT"/"FLE", rd, rs1, rs2)`：

| op | rd | fs1(fval) | fs2(fval) | 物理号 |
|---|---|---|---|---|
| FEQ | 0 | 64 | 65 | rd=0, f0, f1 |
| FLT | 5 | 95 | 64 | rd=5, f31, f0 |
| FLE | 31 | 72 | 88 | rd=31, f8, f24 |

逆例（必须 return -1 且不产记录）：rd=64（fval 混入整数位）、fs1=5（整数混入 freg 位）、
fs2=96（越界）、op="FADD"（非比较）。

### 1.3 自检白盒（fval_selftest 扩组）

在 `fval_selftest` 加 F 比较 3×2=6 项，与 §1.2 oracle 逐位一致；逆例 5 项全拒不产记录。
调用面封闭：包装器只在自检体+后续生产发射点+`eval_bin`/`gen_brfalse` 出现，
`lex` 与 init 路径不碰（与 B3-3b 封闭链路同口径）。

### 1.4 RED 锁（tests/trirv_cc_fcmp_emit.py）

源码文本锁（包装器定义+值域判据+op 白名单）+ isa oracle 固化 6 组 + selftest 6 项不回归 +
调用面封闭判据。`--red` 变异：①删 rd 整数判据②删 fs 的 fval 判据③op 白名单放宽到任意
21④机器码期望值改错 1——四个变异全部真生效且命中对应断言（变异体编译失败不算红）。

---

## §2 生产接入设计（B4-2/B4-3）

### 2.1 `eval_bin` 值上下文比较（B4-2）

```
eval_bin N_BIN，op ∈ {<,>,<=,>=,==,!=}，两侧 expr_type_adt 浮点且非复数：
  a=eval(n->l); b=eval(n->r);          // TF45 raw 在整数寄存器
  fa=facq(); fb=facq();                // 借两个 freg
  store_off(a,8,so_fa); emit_flw_v("FLW",fa,...);
  store_off(b,8,so_fb); emit_flw_v("FLW",fb,...);
  emit_fcmp_v(cmp_op, CG.TPOOL[d0], fa, fb);   // rd=整数结果
  frel()×2; CG.TDN=d0+1; return CG.TPOOL[d0];
```

`cmp_op` 映射：`<`→FLT(a,b)、`>`→FLT(b,a) 交换、`<=`→FLE(a,b) **不交换**、
`>=`→FLE(b,a) 交换、`==`→FEQ(a,b)、`!=`→FEQ(a,b) 后 `SLTIU d,d,1` 取反。
**关键**：FEQ/FLT/FLE 都是「fs1 op fs2」，交换操作数只用于 >/>=，不要引入
FGT/FGE（ISA 没有，别造）。

> **B4-a 开工验真订正（2026-12-12）**：本段原稿把 `<=` 写成「FLE 交换」、`>=`
> 写成「FLE 不交换」，方向反了——用不对称值 `-3<=-2` / `-2<=-3` 即可证伪。
> 正确映射以 VM `tf_cmp(a,b,op)` 的「第一操作数 op 第二操作数」为准（op 1=lt、
> 2=le），实现已按订正后的映射落地，`tests/trirv_cc_fcmp_emit.py` 用 26 例
> 对抗值（含负负序、异指数、正负序、a/b 不对称、mixed）逐位钉死方向。

混合类型比较（一侧浮点一侧整数）：整数侧先 `emit_fcvt_raw(v,1,d0+2)` 转 TF45 raw 再入
freg——与 U3 混合算术同构。

### 2.2 `gen_brfalse`/`gen_brtrue` 条件上下文（原称 B4-3，已并入 B4-b）

现实现（11815-11866）对 rel 运算发整数 `SLT/SUB`+分支。改为：若两侧浮点 → 走 §2.1 的
F 比较序列把 0/1 落进整数 d，再对 d 按原分支语义 `BEQ/BNE d,ZERO,lbl`。
真值判断（`if(a)` 非 rel 形态）走 §2.4。

> **B4-b 开工验真（2026-12-12）**：`if(a<b)` 此前**编译通过但静默错编**——
> `if(1.0-4.0 < 1.0-3.0)`（-3<-2 应为真）实测 vm=0。B4-a 只修了 `eval_bin` 值上下文，
> `gen_brfalse`/`gen_brtrue` 的条件 rel 分支还是 raw 整数 `SLT/SUB`——负值序颠倒，
> **比拦截更危险（假绿）**。实现改为浮点 rel 复用 `eval(c)` 的 B4-a 比较块得 0/1
> 后按极性分支（`float_truth_ok(op,...)` 判据），整数路径原样保留。
>
> **语义等价实证**：TF45 raw=0 唯一对应 +0.0（`F.encode(0.0)=0`），故裸真值
> `if(a)`/`!a`/`&&`/`||` 用整数 `SLTU`（raw!=0）与 `(a!=0.0)` 对除 `-0.0` 外
> 的所有浮点同值——`-0.0` 属 B4-c。因此这些形态的 `emit_ftruth` 变异端到端
> 不红是正确现象，靠结构判据转红命中（与 B4-a 防御性判据同口径），不是漏锁。
>
> **B4-b 收口实证（imm13 硬约束）**：FEQ 版 `emit_ftruth`（两个 freg + 两次 FLW
> + FEQ + 取反）令 `arena_strdup→strlen` 的 JAL 距离在插桩自举源码达 798912
> tryte、生产源码 798384 tryte，超 imm13 上限 797161；HEAD 编译器 + HEAD 源码
> 200875 指令可编、HEAD 编译器 + B4-b 源码即超窗，排除编译器版本因素。故 B4-b
> 把裸真值收缩为整数 `SLTU(raw!=0)`（当前能力下与 `a!=0.0` 同值），不借 freg、
> 不占搬运槽；FEQ 版与 `farith_slot_walk` 槽留 B4-c 与 `-0.0` 同笔升级。

### 2.3 一元负（B4-4）

两种实现，开工时实测选一：
- **FSUB(0,a)**：借一个 freg 装 0（FCVT.F 从整数 0 或 load TF45 +0 常量），再
  `emit_farith_v("FSUB", fa, fzero, fa)`。优点语义干净；缺点占多一个 freg + 常量搬运。
- **raw 符号位翻转**：TF45 raw 的符号 trit 在最高位域，整数做一次 XOR/减法翻转。
  **风险**：需确认 TF45 编码里符号是单独 trit 而非偏移表示——`tf_parts` 返回 `pa.s`，
  看符号字段位置。开工前必须实测 `tf_enc(-x)` 与 `tf_enc(x)` 的 raw 是否只差符号位，
  不能凭猜。

### 2.4 真值转换（B4-3 内）

`bool(浮点)` = 与 +0.0 比较 `!=`。原方案：借 freg 装 a 和 +0.0，
`emit_fcmp_v("FEQ", d, fa, fzero)`，需要真值时取反；+0.0 的 TF45 raw 是固定常量
（整数 0），可从 int 0 经 `emit_fcvt_raw(0,1,...)` 得到（走 FCVT.F 保语义一致）。
**B4-b 实测订正**：FEQ 版越过 imm13（见 §2.2 收口实证），本笔用 `SLTU(raw!=0)`——
TF45 raw=0 唯一对应 +0.0 且 `-0.0` 当前不可构造，故语义等价；B4-c 放开 `-0.0`
时同笔改回 FEQ 并恢复搬运槽判据，不能靠改数字过锁。

### 2.5 fsem 放行判据（B4-5，随各生产笔同步）

`fsem` 的 N_BIN 比较/真值、`N_UN` 一元负、`N_IF` 条件、语句级 if/while/for/do/switch/下标，
按各生产笔实际接通的能力**逐形态放行**，每笔 RED→GREEN，不放过锁。复数分量、指针、
函数指针实参仍拒（U4-c 后续或永久豁免）。

---

## §3 原子笔分解与验收（按用户 2026-12-12 裁决的五子笔编号）

| 笔 | 范围 | 前置 | 状态 |
|---|---|---|---|
| B4-0 | 两个真 bug：bug A fsem N_ASSIGN 判据反转 + bug B eval_store 三处发射缺失（含 a='c' i2f + walker 槽判据）；验真修正 f2i 本身正确（§0.2b） | §0.2b | ✅ 完成（账本 109 / `d79b9931` / 16 锁 `--red` 3/3 / fast EXIT=0） |
| B4-a | `emit_fcmp_v` 地基 + `eval_bin` 值上下文比较接生产（FEQ/FLT/FLE，负值/异指数/不对称方向/mixed 对抗值 printf 对拍；`-0.0` 字面量属 B4-c） | B4-0 / §1+§2.1 | ✅ 完成（账本 110 / `fd19f077` / 39 锁 `--red` 6/6 / fast 见提交） |
| B4-b | 真值上下文（if/while/!/&&/||/?:/条件）+ `gen_brfalse`/`gen_brtrue` 条件比较 + 真值转换（imm13 收口：裸真值 SLTU(raw!=0)，FEQ 留 B4-c） | B4-a / §2.2+§2.4 | ✅ 完成（账本 111 / `7f6b29cd` / 34 锁 `--red` 6/6 / fast EXIT=0 堆 41.7%） |
| ARCH-TRAMPO | TRV2 JAL 长跳转跳板（veneer-in-place）——imm13 架构瓶颈独立批（用户 2026-12-12 裁决） | B4-b / docs/ARCH-TRAMPO-PREFLIGHT.md | ✅ 完成（账本 112 / `f8d63af7` / `trirv_cc_trampo.py` 10/0 `--red` 2/2 / fast EXIT=0） |
| B4-c | 一元负 `-a`（`-0.0` 符号位必测，字面量 `-3.9` 在此覆盖）+ emit_ftruth 恢复 FEQ(a,+0.0)+搬运槽 | ARCH-TRAMPO / §2.3 | ✅ 完成（账本 113 / `f2343538` / `trirv_cc_fneg.py` 24/0 `--red` 3/3 / ftruth 升级 34/0 `--red` 6/6） |
| B4-d | 复合赋值 + ++/--（展开 a=a op b）；放行要求两操作数都是算术标量（C 6.5.16.2） | B4-a/c / §3 | ✅ 完成（账本 114 / `8a80404d` / `trirv_cc_fcompound.py` 116/0 `--red` 9/9 / 快车道 rc=0 差分 43/0 堆 42.1%） |
| B4.5 | 0′ 字面量内核 → DEF-RELAX-01 → DEF-TRAMPO-LO-01 → a/b/c/d 逐笔修复 | B4-d | 0′ 已落账；后续按[原子任务表](M3.5-EXECUTION.md)①–④ |
| B4-e | fsem 逐形态放行 + float_guard 契约清零（保留永久豁免）+ 文档与账本 + 冷缓存全量 | B4.5-d | 第一段推送边界，笔数以届时实测为准，不自动推送 |
| 降级方言设计 | 仅文档，不实现 | B4-e | 见原子任务表⑥ |
| HIR L2 扩展 | 帧槽越界及访问宽度 | 降级方言设计 | 见原子任务表⑦ |
| U4-a′ | 窄化组合独立批，之后执行 M3.5 终验 | HIR L2 扩展 | 见原子任务表⑧ |

**验收铁律**（每笔）：
1. RED 锁先建（当前形态确被拒/错编），变异自证真红，禁止"变异体编译失败即红"。
2. 三列对拍 ≥20 例，且**必须含负值/跨指数用例**（`-3<-2`、`0.1>0.05` 等）——
   只用 `1<2` 会假绿，这是 §0.2 的教训。
3. XPASS 归零；契约演进（float_guard 负例表移动）必须有实证，不是改数字过锁。
4. 文档三对应：ADR-56 + INVARIANTS + 账本（含堆峰值标注）；本地提交不推。
5. 冷缓存全量只在 U4-d push 前跑一次，不在中间笔滥用。
