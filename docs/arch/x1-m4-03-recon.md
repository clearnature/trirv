# RFC-M4-03 只读盘点（2026-12-19，用户裁决 §四：结构门先定再开工）

## 一、实测阻塞面（三个部分覆盖文件的精确形态）

`x1_preflight` 510/513，部分覆盖三文件逐一探针（TRV_HIR_EXPR=1 + HIRFN 逐函数）：

| 文件 | 阻塞形态 | 归属 |
|---|---|---|
| test67_incdec（main） | `int b = (a++);`（decl-init 值位置 ++）+ `while (((i++) < 4))`（条件位） | **RFC-M4-03 ✓** |
| test73_loop_ctrl（main） | `while (((++k) == 7))`（条件位） | **RFC-M4-03 ✓** |
| test66_compound_assign（main） | `r = (*(_Z4getpv()) += 5);`、`q = (x += fi(10));`、`s += (k += 10);`——**值位置复合赋值**（表达式结果的寄存器纪律），与 ++/-- 无关 | **不在本 RFC**（另立小批，形态家族：值位置 +=/-= 的 rwcopy 结果值） |

**口径修正（对决策文档 §八）**：RFC-M4-03 解 test67/73 → preflight **510 → 512/513**；
test66 需「值位置复合赋值」独立小批 → 513/513。

三形态最小探针（`HIRFN main 0` 实证）：
`r = (x += 2)`（复合值位）、`int b = (a++)`（decl-init 值位 ++）、`while ((i++) < 4)`（条件位 ++）。

## 二、节点定义（结构门定案）

`H_INCDEC` 值节点，`HirOp` 表 **+1（40 → 41 种）**：

```c
H_INCDEC, /* 值位置 ++/--：a = 左值地址（H_LOCAL/H_SYM/H_MEMBER，与 H_S_EVAL 左值形态
             一致）；sub = 1 前置 / 2 后置（复用 H_S_EVAL 编码）；u.slot = ±1 步长；
             结果 = 后置取旧值 / 前置取新值；副作用 = 左值写回；ty = 左值对象类型 */
```

**触发线核对**：41 首次越过「40+」，但「大量重复语义」半条不成立——值-副作用复合是
H_S_EVAL 语句流表达不了的形态（T0c-2 片 1 实测差 7 字节的裁决证据），不重构。

**与 RFC 原案的差异**：u.slot 复用 ±1 步长编码（原案写 `u.post`——字段不存在，落
HirNode 的 u.slot 与 H_S_EVAL 同约定，两处发射器共用同一段解析）。

## 三、发射器（复用实测：语句位置发射器已是镜像目标）

`hr_emit_incdec(lv, post, d)`（cc/cc.c:14181，语句位置 H_S_EVAL 的发射器）逐分支与
legacy eval 的 N_POSTINC/N_PREINC 序列一致（hir_dual 片 2a 940/0 已证）。改造：

- **`hr_emit_incdec_val(lv, post, d)`：加返回结果寄存器**——post 各分支的结果 =
  `oldv`（装载出的旧值寄存器）；pre 各分支的结果 = `r`（自增后的新值寄存器）；
  **指令序列零变化**（语句位置调用点丢弃返回值，双轨字节不受影响）。
- 指针步长缩放已在（lv->ty 剥一层判 ptr ×es）——值节点直接复用。
- `hr_emit_expr` 的 `H_INCDEC` 分支 = `return hr_emit_incdec_val(n->a, n->sub==2, n->u.slot)`。

## 四、判据（M3 侧，与语句位置同型）

`hir_incdec_val_ok(e)`：左值形态与类型面同 `hir_incdec_stmt_ok`（INT/CHAR/PTR 的
局部/全局/成员；volatile 拒；_Bool 拒——真依赖）；接点：
`hir_expr_tree`（N_PREINC/N_POSTINC 分支）、`hir_cond_tree_ok`（条件位随之消解）、
`hir_leaf_ok`（decl-init 的叶子判）。

## 五、生产者（cpp 侧，与消费者同批）

- `cpp_ir_expr.c` 的 `NK_INCDEC`（值位置）→ `NODE INCDEC <sub 1|2> <tytok> -1 <±1> 0 <lvid>`——
  lvid 取法与语句位置同（LOCAL 标量 / ADDR 成员·全局）。
- 门禁：`ir_gate_expr` 的 NK_INCDEC 条款（当前 default 拒）按同一左值判据放行。
- 语句位置 `EVAL sub u.slot lvid` 不变（cpp_ir_stmt.c:546 既有）。

## 六、消费者装载（--hir 路径）

- `hirl_opcode`：`"INCDEC"` → H_INCDEC。
- `hirl_node_line`：H_INCDEC 构造（a=ka 必须非空；sub/u.slot 同 H_S_EVAL）。
- `hirl_shape_ok`：`a != NULL && b == NULL && c == NULL && (sub==1||sub==2) && (u.slot==1||u.slot==-1)`。
- `hir_verify`（cc/hir.c）：H_INCDEC 的 ty 须与 a 的对象类型同 kind；a 是 H_LOCAL/
  H_SYM/H_MEMBER（可寻址左值地址形态）。

## 七、红锁（先红后绿）

| 用例 | 判据 |
|---|---|
| hir_dual `valpos_postinc_decl` / `valpos_preinc_decl`（`int b = (a++); int c = (++a);`） | 未接时判据拒（fn=0）红 → 修后两轨字节恒等 |
| hir_dual `valpos_postinc_cond`（`while ((i++) < 4)`） | 同上（条件位随之消解） |
| cpp_ir_dual SYNTH 对应（值位置 ++/-- 的 C++ 形态） | exit/fns/nodes 实测钉入 |
| `incdec_value_fallback`（既有登记） | False → True |

## 八、验收

| 项 | 判据 |
|---|---|
| 红锁翻绿 | 上述四组 |
| preflight | **510 → 512/513**（test67/73 main 解锁；test66 归值位置复合赋值小批） |
| 节点表 | 41（hir.h 契约 + typed-hir.md 同步） |
| 堆 | ≤100k（实现批实测入账；发射器无新分配路径） |
| 双锁 | hir_dual / cpp_ir_dual 全绿无回归 |

## 九、test66 值位置复合赋值（后续小批的勘察起点；2026-12-19 首轮探针已录）

**实测（段 32 后首轮探针，TMP/x1neg/cv0.c）**：`int x = 1; int r; r = (x += 5);`
（x/r 均寄存器常驻）legacy 序列 3 条：

```
ADDI a0, a0, 5      ← 自更新就地（与语句位置复合的捷径同一发射）
ADDI a1, a0, 0      ← 复合表达式值物化（eval_r 纪律：结果经临时）
ADDI a0, a1, 0      ← 外层 store r = t（r 与 x 同槽：x 活区已结束）
```

HIR 侧现状：语句位置复合走 H_S_STORE 的 self-update 捷径（值丢弃）；**值位置无节点**——
HIRFN main 0（判据拒）。候选设计两支：
(a) H_BIN 私有 sub（+=/-= 复合值形态，a=左值值节点、b=rhs；发射器 = 就地更新 + 值物化
    临时，外层 H_S_STORE 通用路径自然衔接——零新 op，镜像 ternary -1/rwcopy -2 先例）；
(b) H_S_STORE 值位置变体（c 标记扩展）。

**test66 的三形态（main 唯余此三处）——二轮探针（cv1/cv2）关键发现**：

| 形态 | legacy 序列（实测） | 物化纪律 |
|---|---|---|
| `q = (x += 7)`（全局左值，q 寄存器常驻） | `ADDI tp,&x; LW t0; ADDI t1,7; ADD t0,t0,t1; ADDI tp,&x; SW t0; ADDI a0,t0,0`（7 条） | 复合值 = 存储用寄存器 t0（无额外拷贝）；外层赋值 store 直接用 |
| `s += (k += 10)`（嵌套，寄存器常驻） | `k+=10 就地（a0）；ADD a1,a1,a0（外层就地，操作数直接用 a0 无物化）；return s+k 经 t0` | **操作数位置不物化**——内层复合值 = 左值寄存器本体 |
| `r = (x += 5)`（赋值 RHS，寄存器常驻） | `就地；ADDI a1,a0,0（物化！）；ADDI a0,a1,0（外层 store）` | **赋值 RHS 位置物化**——与 dstof「表达式结果不原地改写」一致 |

**设计关键（与 H_INCDEC 同族）**：复合值节点的发射器返回「更新后的自然寄存器」；
物化与否由**消费语境**决定——H_BIN 操作数路径直用本体（cv2），赋值 RHS 经 H_S_STORE
通用路径时须先 dstof 物化（cv0 的 `ADDI a1,a0,0`）。候选落点：发射器统一返回本体 +
消费端两处（H_BIN 操作数分支 / H_S_STORE 的赋值 RHS 分支）按 legacy 加 dstof——
需第三轮探针（解引用-调用左值 `*getpv() += 5` 的「地址只求一次」通道）后定稿。

1. `r = (*(_Z4getpv()) += 5)`：**第三轮探针（cv3）已实测**——`JAL getpv; ADDI t0,a0,0;
   SW t0,9(s0)（地址暂存 CSAVE）；LW t0,9(s0); LW t0,0(t0)（载入 *p）；ADDI t1,5;
   ADD t0,t0,t1（更新）；LW t1,9(s0)（地址**重载自同一暂存槽**——地址只求一次）；
   SW t0,0(t1)（存）；ADDI s6,t0,0（外层 store 把值寄存器 t0 物化进 r=s6）`。
   与 H_S_STORE 通用路径的 `v->reg != r → ADDI` 完全同形（值=t0 临时、无需 dstof）。

**设计定稿要点（三轮探针后；2026-12-19 深夜精化——双变体编码）**：

legacy 的 eval/eval_r 双纪律在复合节点上的投影 = **HIR 双变体**（hr_lower 在下沉时已知
语境）：
- **H_BIN sub=-3（复合-值）**：赋值 RHS / return 语境——发射器 = 就地更新 + `dstof`
  物化（cv0 的 `ADDI a1,a0,0`）；H_S_STORE 通用路径直用其结果（cv0 `ADDI a0,a1,0` ✓、
  cv3 `ADDI s6,t0,0` ✓——deref/全局的更新已在临时，dstof 等价无拷贝或一次拷贝）。
- **H_BIN sub=-4（复合-操作数）**：H_BIN 操作数语境——发射器 = 就地更新 + 返回左值
  本体寄存器（cv2 的 `ADDI a0,a0,10` + 外层直用 a0）；H_BIN 的操作数分支对复合节点
  分派 raw 变体（`hr_emit_compound_raw`）。
- **self-update 捷径扩展**：H_S_STORE 的捷径rhs = 复合节点时，内联调 raw 变体取左值
  寄存器再就地 `ADD s->reg, s->reg, kreg`（cv2 精确镜像；通用路径会重算 s+k ✗）。
- NODE 文本编码：`NODE <id> CADD|CSUB <ty> ... a=<左值值节点> b=<rhs>`（hirl_bin_sub
  增 CADD/CSUB → -3/-4；与 ternary -1/rwcopy -2 私有编码同族）；HIR 双轨两侧同批。
- 判据：hir_expr_tree 的复合 N_ASSIGN 分支（左值面 = hir_incdec_lv_ok 同族 + rhs 可
  降级）；门禁 ir_gate_expr 的 NK_ASSIGN 值位置条款同步放行。
- 复合值节点发射器 = 「就地更新 + 返回更新寄存器」；寄存器常驻左值的更新落在**左值本体
  寄存器**（cv0/cv2），临时左值（deref/成员/全局）落在更新用临时（cv1/cv3 的 t0）。
- 消费端两处分档：**H_BIN 操作数路径直用本体**（cv2 `ADD a1,a1,a0`）；**赋值 RHS 经
  H_S_STORE 通用路径**——cv0 需 dstof 物化（`ADDI a1,a0,0`+store）、cv1/cv3 的值已在
  临时无需物化——**物化判据 = 值寄存器是否左值本体寄存器**（persistent-lvalue 寄存器
  → dstof；临时 → 直用），与「plain `r = x` 单拷贝」不冲突（那是源寄存器不可变）。
- 嵌套复合 `s += (k += 10)`：H_S_STORE 的 self-update 捷径须**扩展收复合节点**（a 为
  同槽复合节点时走就地 `ADD a1,a1,a0`，非通用路径的「s+k 重算再存」）。

**红锁清单（实现批）**：hir_dual 四例 = cv0 形（赋值 RHS）/ cv1 形（全局）/ cv2 形（嵌套）/ 
cv3 形（deref-调用）；cpp_ir_dual 对应 SYNTH；验收 = preflight 512 → **513/513（X1 全覆盖收口）**。

红锁纪律：三形态各出 hir_dual 用例（未接时判据拒红）→ 实现后翻绿。验收：preflight
512 → 513/513（X1 全覆盖收口）。

## 十、test66 实现批收口（2026-12-19）

**四形态两轨逐字节相同 + VM exit=65 == golden（154 指令）；cpp_ir_dual 695/0；
hir_dual 976/0；preflight 512 → 513/513 = 100.0%（X1 全覆盖收口）。**

实现中根因修正三处（设计定稿要点落地时的实测偏离）：

1. **单次求值重构（NK_ASSIGN 三分支）**：`o = ir_expr(e->a)`、RHS 在 stmt_pos=0
   块降 `v = ir_expr(e->b)`、`b = ir_value(v)`——值面 CADD/CSUB、语句面 STORE+BIN、
   普通 STORE 三分支全复用 `o/v/b`，`e->a/e->b` 各只求值一遍。初版实现曾双求值
   （值面分支重降 e->a、普通赋值尾部重降 e->b），SYM/整棵 RHS 树成对、装载器
   可达性检查（hirl_unreached）拒收——节点号在 .hir 文本里与发射无关
   （hr_emit 按树结构走），只要可达树形与 M3 一致即字节恒等。
2. **CADD 的 a = 左值地址节点**（hir_lvalue_addr 同面：标量局部=LOCAL、全局=SYM、
   解引用=UN 外壳里的操作数地址节点）——初版误发 LOAD 值节点（ir_value），
   cv1/cv3 发射器按 a->op 分派，LOCAL/SYM 之外的 LOAD 会掉进 cv3 解引用支错编。
   u.slot=__cmpd 判据镜像 collect_decls 的 `n->l->k!=N_VAR`：解引用/成员等非 ID
   左值都分配（初版漏解引用 → cv3 读 CG.LOC[-1]）。
3. **语句/值位分档（stmt_pos）**：值位置（+/-）→ CADD/CSUB；语句位置（全算子）
   → STORE+BIN——指针 ± 整型必须走 T0c-2 片 2b 缩放通路（CADD raw 发射不缩放，
   `p += 3` 裸 CADD 错编）。嵌套 `s += (k += 10)`：外层语句面 STORE+BIN +
   自更新捷径扩展（cv2 精确镜像），内层值面 CADD。

消费端同批两处根修：

- **cv0 落栈分支去就地 ADDI**：legacy 的 x=x±c 捷径只对寄存器常驻；落栈目标恒走
  BIN 路径 `[LW; ADDI t1,c; ADD t0,t0,t1; SW]`——常量经新临时 load_imm、无 -c 取反
  （BIN SUB 的常量不取负）。cv0 曾在落栈临时上就地 ADDI，`s += (k += 10)`
  （k 落栈）差 1 条指令。
- **装载器 __cmpd 槽落栈标记**（hirl_mark_frames）：CADD/CSUB 的 u.slot（1 基）
  所指槽必须 spilled——cv3 以 h->off 走帧偏移，ptr(int) 槽按类型不落栈会把地址
  暂存写进帧首（镜像 M3 collect_decls 的直接 h->spilled=1）。
- **hir_verify T2 镜像 T0c-2 片 2b 三分支**（hv_ptr_arith_pair）：恰一侧指针/数组
  的 ±（缩放发）、指针/数组两侧的 -（元素差发）放行；HIR 文本仅 X1 装载器路径
  跑 hir_verify（M3 --hir 路径不跑——实证 ptr±int 语句复合在 M3 路径从未被验）。

钉入（以两轨实测修正）：MODULES +test66_compound_assign（65/4/144，VM exit=65）；
PIN 37/187/3065 → **38/191/3190**；四文件与 8 个 SYNTH 节点数去孤儿后按实测改钉
（test69 152→148、test70 132→130、test71 127→120、test74 198→192、
continue 28→27、复合赋值 12→11、自更新大常量 12→11、复合乘除赋值 18→16、
减赋值 16→15、全局复合赋值 17→15、析构循环 break 42→41、循环内 switch 带
continue 45→42）。TRV_CV_DEBUG 四处调试打印清除。
