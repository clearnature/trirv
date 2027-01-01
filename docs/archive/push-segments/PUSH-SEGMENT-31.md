# 第三十一段推送记录（2026-12-19，RFC-M4-03 H_INCDEC；拆两推的第 2 轮——新节点独立推）

本段从第三十段回填之后的远端头 `fbf7bf8` 起，推 **1 笔**（RFC-M4-03 实现，
H_INCDEC 是新 IR 节点，按用户裁决「新节点走独立 RFC 流程/独立推送」）。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `fbf7bf8`（第三十段回填） |
| 代码终点 | `8232eaf`（`cc/cc.c` 20,212 行 / sha16 `641aa168c1600f65`） |
| 提交数 | 1 笔 + 本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 |
|---|---|
| `8232eaf` | **RFC-M4-03 H_INCDEC**：值位置 ++/-- 的 IR 值节点（HirOp 40→41）——发射器 = 语句位置同一序列 + 结果寄存器（post=oldv / pre=r，指令零变化）；判据 `hir_incdec_lv_ok` 语句/值位置共享；`hir_expr_tree` 接点（decl-init/赋值右值/实参/条件位自动生效）；hr_lower 下沉 + 装载器（opcode/shape/node_line）+ `hir.c` T1 规则 + cpp 生产者 `NODE INCDEC` 与 gate 放行同批；hir_dual 四 valpos + fallback 翻 True + 条件位新例；cpp_ir_dual 三 SYNTH 正例（实测） |

## 三、关键数字

- **X1 覆盖**：510 → **512/513 = 99.8%**（test67/73 解锁；**唯余 test66** = 值位置复合赋值
  `r = (x += 5)` 族——非 ++/-- 形态，另立小批，盘点起点见 `docs/arch/x1-m4-03-recon.md` §九）。
- **锁**：`hir_dual` 961 → **964/0**（四 valpos + fallback 翻 True + `valpos_postinc_cond`）；
  `cpp_ir_dual` 660 → **677/0**（三 SYNTH：251/1/20、240/1/36、3/1/13）。
- **堆**：**23,430,978 = 46.6%**（Δ +40,158 ≈ 446 tryte/行 × 净增 90 行；预算 209,520 ✓；
  16/0；距 48% 触发线余 1.4 点——用户堆纪律 ≤47% ✓）。
- **门禁**：`std_lock` **215/0**；`selfhost_build` L1 PASS；节点表 **41 种**（触发线核对：
  「大量重复语义」半条不成立——不重构）。

## 四、过程实录

- **L5 单写点锁误中**：hr_lower 新建节点的局部变量名 `sn` 尾缀撞上锁正则 `n->ty\s*=`
  （无左侧词边界）→ 改名 `nd`（构造器对新建节点写 ty 与其余构造器同法，锁意图不受影响）。
- 两个 SYNTH golden 初值手算错（511/411）→ 按纪律以两轨实测（251/240）修正后钉入。
- 盘点修正（对决策文档）：RFC-M4-03 解 test67/73（512/513），**test66 的阻塞是值位置
  复合赋值**——非 ++/--，不在本 RFC；盘点报告 `x1-m4-03-recon.md` §一 已列。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | ****242 套，613.3s：PASS 242 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/x1neg/push31.log`）**（日志 `tmp/x1neg/push31.log`） |
| 远端更新 | **`fbf7bf8..67491f0  cpp-frontend -> cpp-frontend`** |
| 推送后状态 | 队列：T1p（开工前只读堆预估）→ T2 → X2 → W4；test66 复合赋值小批 |
| 回填时点 | 2026-12-19 |
