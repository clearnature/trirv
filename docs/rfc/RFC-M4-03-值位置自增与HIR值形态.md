# RFC-M4-03：值位置自增/自减的 HIR 值节点（`H_INCDEC`）与条件位形态

状态：**草案（2026-12-18，T0c-2 片 1 实测裁决后起草）** ｜ 提交：2026-12-18 ｜ 来源线：M3/M4 共同
（生产者 `cpp/c` + 消费者 `cc/cc.c` 同批）｜ 相关：X1 合同、M4-10、typed-hir.md 节点清单、
T0c-2 盘点（[`x1-t0c-recon.md`](../arch/x1-t0c-recon.md) §六/§七）、DEF-HIR-NEGCASE-01

## 一、实测依据（为什么语句级解糖到不了）

X1 的铁律是 `TRV_CPP_IR=1` 与 C 文本路径**逐字节相同**（`hir_dual` 锁）。T0c-2 片 1
（值位置 ++/--，`int b = (a++);`、`x = (++a);` 等）的语句级解糖按 [`x1-t0c-recon.md`](../arch/x1-t0c-recon.md)
§七 的实测裁决实施后，`hir_dual` 实测两轨差 **7 字节**（tmp/x1neg/vp0/vp1.trvo 对比，
`int f(int a){ int b = (a++); return b*10 + a; }`）。

根因：旧路径 `eval` 的 N_POSTINC/N_PREINC 是「旧值/新值寄存器 + 副作用序列」的复合值
（post：`oldv` 由 `tacq()` 现取、直接作表达式结果；pre：原地自增、结果寄存器即新值），
**HIR 语句流没有跨语句值寄存器**——解糖要么多一次装载/回拷、要么寄存器分配时点对不上。
HIR 的纯值 DAG 表达不了「值-副作用」复合，红锁实测已裁决。

## 二、提案：一个值节点 `H_INCDEC`

`HirOp` 表 **+1**（值节点 15 → 16，总 37；节点表触发线 40+ 未到）：

```c
H_INCDEC, /* 值位置 ++/--：a 是左值地址，sub=前/后置（复用 1/2 编码），u.slot=±1 步长；
             结果 = 后置取旧值 / 前置取新值；副作用 = 左值写回。ty = 左值的对象类型 */
```

设计要点：

1. **复用语句位置 `H_S_EVAL` 的字段约定**（sub=1 前置 / 2 后置、u.slot=±1 步长），不新引入
   枚举语义；`a` 是左值地址（`H_LOCAL`/`H_FRAME`/`H_MEMBER`——与 `H_S_EVAL` 的左值形态一致）。
2. **发射器镜像 `eval` 的 N_POSTINC/N_PREINC 全序列**（`cc/cc.c:11938/11995`）：
   post = 装载旧值 + `inc_step_add` + 写回 + 结果=旧值寄存器；pre = 原地自增 + 结果=新值。
   char/_Bool 窄化（mod 243 / SLTU 归一）与指针步长缩放（×元素大小）随左值类型处理——
   指针 ++/-- 由此**并入本节点**（T0c-2 片 2 的语句位置指针 ++ 用 `H_S_EVAL` 既有编码、
   其步长缩放由发射器补，与本 RFC 分工见 §五）。
3. **`hir_verify` T1**：`H_INCDEC` 的 ty = 左值对象类型；a 必须是可寻址左值地址形态。
4. **生产者侧**：`cpp_ir` 同节点发射（`NODE INCDEC` 行，sub/u.slot 同编码），X1 镜像同批；
   门禁 `cpp_ir_gate.c` 的 `ir_gate_decl` / 赋值支放行（内层左值判据镜像 `hir_incdec_lv_ok`）。

## 三、条件位随之消解

`while ((i++) < 4)`、`if ((--a) == 0)`：`H_INCDEC` 是**值节点**，可直接出现在 `H_S_LOOP`
的 cond / `H_S_BRANCH` 的条件子树里——副作用随值求值发生，**不需要**单独的
「cond-带-效果」形态（原 §六 勘察里列的 RFC 候选点由本节点一并覆盖）。
发射器在 cond 位置按同一序列发射，字节恒等由语料（test67/73 main）对拍验收。

## 四、验收

| 项 | 判据 |
|---|---|
| 红锁翻绿 | `hir_dual` 的 `valpos_postinc_decl` / `valpos_preinc_decl` / `valpos_postinc_assign` / `valpos_predec_assign` 四例 False → **True**（两轨逐字节相同） |
| 既有锁 | `incdec_value_fallback` False → True（值位置 ++ 既有登记） |
| 语料解锁 | test67_incdec / test73_loop_ctrl main 走 HIR（`x1_preflight` ≥502/513） |
| 条件位 | `while ((i++) < 4)` 形态进 `hir_dual`（条件位用例 + test67 语料） |
| X1 镜像 | 生产者同节点发射；`cpp_ir_dual` 对应用例迁正例 |
| 堆 | ≤100k（实现批实测入账） |

## 五、不在本 RFC 范围

- **指针算术的 `bin:ptr-arith`**（`p + 1` 二元形态）：发射器 H_BIN 的元素缩放是独立批
  （T0c-2 片 2）；语句位置指针 ++ 的步长缩放随本节点的左值类型处理一并做。
- **聚合体 ABI**：`HirCall.sret_buf` + `H_S_COPY` 已在 HIR，缺调用约定实现——独立盘点批，
  不需要本 RFC 的节点。
- **hir_verify 其它规则**、HIR 节点表重构（触发线 40+ 未到）。
