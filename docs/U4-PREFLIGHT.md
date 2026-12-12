# U4 开工前置分析（U4-PREFLIGHT）

> 用户裁决（2026-12-12）：U4-a 开工前必须先画出 `eval_cast` 分支流程图；U4-b 开工前必须先出
> `type_has_complex` 环检测方案。不允许边写边试——mx455 的教训（递归成环致编译卡死 300s+，
> 基线 0.47s）不能再犯。
>
> 本页两份产物都是**开工前置分析，不是实现**。行号基于 `c2dbd70` / 源码指纹 `a82ad6785dd78a97` /
> 15392 行。U4 全部子笔完成前不推远端（6 笔本地提交攒着一起推 7 笔）。

---

## §1 `eval_cast` 分支流程图（U4-a 前置）

### 1.1 完整控制流

```
eval_cast(Node *n, int d0)                              cc/trirv_cc.c:10822
  │
  ├─ n->k == N_CAST ? ─────────否────────> return -1                      (10896)
  │       │ 是
  │       ├─ ckt = expr_type_adt(n); ck_kind = type_kind(ckt)             (10826)
  │       │
  │       ├─【1】ck_kind == TY_CHAR                                       (10832)
  │       │        v=eval(n->e) → load_imm SCRATCH,243 → REM d,v,SCRATCH
  │       │        ⛔ return d                                            (10839)
  │       │
  │       ├─【2】ck_kind == TY_BOOL                                       (10841)
  │       │        v=eval(n->e) → bool_canon_value(TY_BOOL, v)  [SLTU]
  │       │        ⛔ return                                              (10844)
  │       │
  │       ├─【3】ck_kind == TY_TBOOL                                      (10846)
  │       │        v=eval(n->e) → REM d,v,SCRATCH (243)
  │       │        ⛔ return d                                            (10851)
  │       │
  │       ├─【4】cat = expr_type_adt(n); type_kind(cat)==TY_BITINT         (10853~10862)
  │       │        ⚠ 此分支判 cat 不是 ck_kind（与其他四支不同）
  │       │        v=eval(n->e) → (d!=v ? ADDI d,v,0) → bitint_canon(d,bw,bs)
  │       │        ⛔ return d                                            (10861)
  │       │
  │       ├─【5】ck_kind == TY_TINT2                                      (10863)
  │       │        v=eval(n->e) → tacq f/g → REMU 3^20 → SLTU/SLTIU
  │       │                    → MUL f,f,3^20 → SUB d,d,f → 回收 f/g
  │       │        ⛔ return d                                            (10879)
  │       │
  │       └─【6】U3 标量 FCVT（只有绕过【1】~【5】才到达）                 (10881~10893)
  │                v=eval(n->e)
  │                ett=type(n->e); ettgt=type(n)
  │                ef=type_is_float_t(ett); tf=type_is_float_t(ettgt)
  │                tf && !ef                    → emit_fcvt_raw(v,1,d0)  i2f  (10890)
  │                !tf && ef && !expr_has_cx_part → emit_fcvt_raw(v,0,d0) f2i (10891)
  │                其余                          → return v                    (10892)
```

### 1.2 五个窄化分支的返回时机（相对 U3 FCVT 判据 10884 行）

| # | 目标类型 | 分支行 | 发射内容 | return 行 | 相对 FCVT 判据 | U4-a 处置 |
|---|---|---|---|---|---|---|
| 1 | `TY_CHAR` | 10832–10840 | `REM 243`（signed mod+sx5） | 10839 | **提前 return** | 源浮点时 v 是 TF45 raw，`REM` 拿 raw 取模 → 错；需先 f2i |
| 2 | `TY_BOOL` | 10841–10845 | `bool_canon_value` → `SLTU` | 10844 | **提前 return** | raw 非 0 判定语义错；需先 f2i |
| 3 | `TY_TBOOL` | 10846–10852 | `REM 243` | 10851 | **提前 return** | 同 CHAR；需先 f2i |
| 4 | `TY_BITINT` | 10853–10862 | `ADDI` + `bitint_canon` | 10861 | **提前 return** | 用 `cat` 判据（与其他支不同）；raw 被位型还原 → 错；需先 f2i |
| 5 | `TY_TINT2` | 10863–10880 | `REMU 3^20` + 符号归一 + `SUB` | 10879 | **提前 return** | 20-trit 取模拿 raw → 错；需先 f2i |

**结论**：五支全部在 FCVT 判据（10884）之前 `return`，这正是用户诊断的"窄化分支绕过 FCVT"。
U3 收缩令在 `is_narrow_int_type`（5111–5115）和 `float_conv_ok`（5136–5137）里明确拒绝它们，
是**主动保底**，不是遗漏。

### 1.3 U4-a 修复切入点（规划，先写锁再动手）

1. **发射面**：五支的 `eval(n->e)` 之后统一插入 f2i 前置——当 `is_float(expr_type_adt(n->e))`
   时先 `emit_fcvt_raw(v, 0, d0)`，再走原有 `REM/SLTU/bitint_canon/REMU` 窄化链。
   建议抽 helper（如 `cast_src_int(v, d0)`），避免五处复制粘贴漏一处——U3 的"按下葫芦浮起瓢"
   就是三条初始化路径逐一补出来的。
2. **帧槽**：`farith_slot_walk` 的 `float_conv_slot_seen`（10315）当前只覆盖混合算术与浮点字面量
   （10318/10324/10328）。U4-a 的窄化 cast 必须置位，否则
   `internal: F conversion without raw-move slot`。
3. **契约面**：`float_conv_ok` 的 5136/5137 两行窄化排除要按 U4-a 放行面**逐形态转正**，
   不能整行删——指针/数组/结构/复数（5126–5132）的拒绝要保留。
4. **RED 锁先行**：`tests/trirv_cc_float_convert.py` 扩 U4-a 组（≥8 形态：
   `(char)3.9`、`(_Bool)0.0`、`(_Bool)2.5`、`(__tbool)1.0`、`(_BitInt(4))9.0`、
   `(__tint2)1.0`、窄化源 `char c=(char)3; double d=c;` 等），`--red` 变异必须真红。
5. **对拍**：每子笔 ≥20 例 cc / tri-trit / VM 三列对拍，XPASS 归零。

---

## §2 `type_has_complex` 环检测方案（U4-b 前置）

### 2.1 环成因（有实证，不是猜的）

三处源码构成递归链：

```
5781  sd.anon_adt[g-1] = an->adt;      /* 匿名组的类型 = 匿名聚合体自身 */
6457  slot_adt(sd, mi):
          g = sd->m[mi].anon;
          return g ? sd->anon_adt[g-1] : sd->m[mi].adt;   /* 匿名组成员 → anon_adt */

递归：struct_of(sd) → m[mi].anon → sd->anon_adt[g-1] → struct_of(an->adt) → ...
```

40 层匿名 struct 嵌套时该链不收敛。初版 `type_has_complex` 递归展开 struct 成员 →
`init_matrix` 的 `mx455` 编译卡死 300s+；HEAD 基线（`bff3a6c9`，无 U3）编同一用例 **0.47s**。
对照实证已写入账本第 106 条 decision。U3 终稿把递归砍成"目标 + 直接成员一层"
（11687–11695），mx455 恢复 0.47s，`member_complex` exit=15。

### 2.2 方案对比

| 方案 | 做法 | 优点 | 缺点 | 判定 |
|---|---|---|---|---|
| A：visited 指针集 | 递归路径上维护 `Type* seen[]`，进入前查重，命中停该分支 | `Type` 经 `intern` 驻留，指针即身份；O(路径长)；栈上数组不进堆峰值 | 容量需定；环后深层复数漏报 | **推荐主判据** |
| B：深度上限 | `depth > MAX` 即停 | 一行实现，绝对不卡死 | 无法区分环与合法深链；40 层无环嵌套被误截 | 只做兜底 |
| A+B | visited 判环 + depth 兜底 | 不卡死，且能查到环之前的复数成员 | 实现略多 | **采用** |

### 2.3 推荐实现骨架（伪代码，非提交代码）

```c
static int type_has_complex_r(Type *t, Type **seen, int nseen, int depth){
    if(!t || depth > 16) return 0;                     /* B 兜底：深链截断（实证 16，原拟 32 见 §2.5） */
    if(type_is_complex_t(t)) return 1;                 /* 命中即真，先于环判 */
    for(int i=0;i<nseen;i++) if(seen[i]==t) return 0;  /* A 判环：停该分支，兄弟继续 */
    if(nseen >= 32) return 0;                          /* 容量保护 */
    seen[nseen] = t;
    int k = type_kind(t);
    if(k==TY_ARRAY) return type_has_complex_r(type_base(t), seen, nseen+1, depth+1);
    StructDef *sd = struct_of(t);
    if(sd) for(int i=0;i<sd->nm;i++)
        if(type_has_complex_r(slot_adt(sd,i), seen, nseen+1, depth+1)) return 1;
    return 0;
}
static int type_has_complex(Type *t){
    Type *seen[32];                                    /* 栈上，不改堆峰值 */
    return type_has_complex_r(t, seen, 0, 0);
}
```

关键约束：

- `seen` 记录**当前路径**而非全局访问过，兄弟分支互不污染——环命中只停那一条分支，
  其他分支里的复数仍能查到。
- 用指针相等判身份依据项目 `intern` 驻留保证（见 `M4-pending.md` 的 `type_compatible`
  条目：同构类型只分配一次）。
- ~~深度上限 32~~ → **实证改为 16**（见 §2.5）：原拟 32 在 mx455 上指数爆炸（167s），
  16 实测 0.5s。U4-b 验收要求 ≥3 层嵌套复数，16 覆盖 ≤4 层形态留 4× 余量。
- 栈数组不分配堆，账本堆峰值（`20759841`）无需重测。

### 2.5 开工实证订正：depth 32→16（U4-b 实现期发现）

开工前置 §2.3 原拟 `depth>32`。GREEN 实现后 mx455（40 层匿名 struct）编译从基线 0.5s
**退化到 167s**——这不是卡死，是指数展开：每层匿名 struct 的 `anon_adt[g-1]=an->adt`
是**新分配的 Type 指针**（不是同一指针），visited 指针集 `seen[i]==t` 判不住"结构同构但
指针不同"的环，只能靠 depth 截断；depth=32 时分支展开到 2^depth 级。

分层计时实证（同一 mx455 源码，只改 `depth>N` 常量）：

| depth | 8 | 12 | 16 | 20 | 24 | 32 |
|---|---|---|---|---|---|---|
| 编译耗时 | 0.51s | 0.49s | 0.51s | 1.01s | 1.60s | 167s |

临界点在 16–20 之间。选 **16**：覆盖 U4-b 全部嵌套复数形态（实测最深 4 层，留 4× 余量），
mx455 回 0.5s。将来若需 >16 层嵌套复数，须换**结构指纹判环**（按 `type_to_string` 规范化
串而非指针）替代 visited 指针集，并同步提 seen 容量——不再是简单调 depth 数字。

性能锁订正：`tests/trirv_cc_complex_nested.py` 的 mx455 锁从"只看 returncode"（假绿：
180s 超时内编过即通过）改为**真计时 <5s**（12s subprocess timeout 兜底）。
RED 自证：临时删 depth 上限 → mx455 超时真红；恢复后 0.5s 真绿。

### 2.4 U4-b 验收门槛（开工前先写锁）

1. **性能回归锁**：mx455（40 层匿名 struct 嵌套）编译 < 5s，防止环检测退化成无界递归。
2. **功能正例**：嵌套 struct 内复数载体 ≥3 形态端到端对拍（`struct { int tag; double _Complex z; }`
   含匿名 struct 内复数），re/im 按 FCVT 组合正确搬运。
3. **RED 自证**：临时去掉环检测 → mx455 性能锁真红（超时）；恢复后真绿。
4. **不制造 XPASS**：现有 `member_complex`（exit=15）、复数 10/0、type_matrix 57/0 不回归。
5. **销项关联**：完成后在 `M4-pending.md` 销 DEEP-CX-ABI 项（三对应：图 / INVARIANTS / 形态矩阵）。

---

## §3 U4 子笔与验收（用户 2026-12-12 裁决摘录）

| 子笔 | 范围 | 前置 |
|---|---|---|
| U4-a | 窄化组合：`(char)double`、`(_Bool)double`、`(__tint2)double`、`(_BitInt)double` | 本页 §1 流程图 |
| U4-b | 复数载体 ABI 对齐（含嵌套场景） | 本页 §2 环检测方案 |
| U4-c | 剩余 float_guard 负例转正 + XFAIL/XPASS 清零 | 依赖 a、b |
| U4-d | 全量门禁 + 三列对拍 + 推 7 笔 | 依赖 a、b、c |

**验收升级**：不再是"全绿 201/201"就够，而是**不再有仍被拒绝的浮点转换形态**
（永久豁免：TRVO 边界、诊断渲染）。冷缓存全量 + pre-push 全量；每子笔 ≥20 例三列对拍。
每子笔走 RED 锁 → GREEN → 对拍 → XPASS 归零，不留假绿。
