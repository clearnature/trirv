# 第十二段推送记录（2026-12-16，TERNARY 值语境三目 + 谓词闭包根修）

本段从第十一段远端头 `6ac8c86` 起，推出第十一段回填笔、TERNARY（值语境三目，F3-a-21）
及其顺带根修的 HEAD 既有谓词闭合漏洞。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十一段远端头） | `6ac8c86` |
| 代码终点 | `9d6cbea`（TERNARY；`cc/cc.c` 18,231 行 / sha16 `70895869abc0362d`） |
| 提交数 | 2 笔（`6ac8c86..9d6cbea` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `d1dfc78` | docs: record push segment 11 (241/241 in 910.7s, ab4a7a5..6ac8c86) |
| `9d6cbea` | feat(f3a): value-context ternary in the dual track; close predicate leaks |

## 三、本段关键数字

- **TERNARY**（`9d6cbea`）：`hir_expr_tree` 放行 `N_IF`（条件非浮点真值/复数、非无符号比较；
  结果须字标量；两臂递归校验）；`hr_lower` 降为 `H_BIN` 三目形态（`sub=-1`，`a=cond`、
  `b=then`、`c=els`，不改 `hir.h`）；`hr_emit_expr` 入口优先认 `sub=-1`，镜像 `eval_r` 的
  `N_IF`（`tern_els`/`tern_end` 标签同序，结果落 `TPOOL[d0]`）。`hir_dual` +14 例，红 606/4 →
  绿 **637/0**；X1 390/513=76.0% → **394/513=76.8%**（+4：test68 `pick`/`sign`、test71 `countb`、
  test72 `pick__int`）；回退 123→119、UNKNOWN 0。
- **顺带根修 HEAD 既有谓词闭合漏洞**（经三目两臂暴露，均两轨不等实证）：`hir_leaf_ok` 排除
  浮点字面量（`0.0` 的 TF45 raw 落 long long 范围，`return 0.0;` / `0.0 == -0.0` 在 HEAD 上就分叉）；
  `N_VAR` 全局分支按字标量收紧；`N_DEREF`/`N_INDEX`/`N_MEMBER` 按字标量校验；`N_CAST` 只放行
  发射器实现的 NONE/EXT/TRUNC/TRUTH（`(int)p`、`(int)double_global` 改回退，不再到 emit 才
  `internal` 退出）；`H_BIN`/`H_ICMP` 按操作数符号性发 `DIVU`/`REMU`/`SLTU`，`hr_lower` 的
  `H_BIN` 结果 `ty` 取 `expr_type_adt`；间接调用目标按 `call_target_reg` 解引用跳过规则校验。
- **堆**：峰值 **21,463,317 = 42.70%**（Δ +69,615；49% 暂停带余量 3,167,077，50% 红线余量
  3,669,739）；`heap_phase_probe` 19 站点（新增 `cc.c:1960` lex realloc 67,905 一次，`grew_n=0`、
  margin +873，无悬崖）；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 403s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，921.9s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/tern_push.log`） |
| 远端更新 | `6ac8c86..9d6cbea  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `9d6cbea`；本页回填笔在推送后追加，随下一段推 |
