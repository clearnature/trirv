# 第十六段推送记录（2026-12-16，SIZEOF 编译期折叠 `sizeof`）

本段从第十五段远端头 `184537b` 起，推出第十五段回填笔与 SIZEOF（编译期折叠 `sizeof`，F3-a-25）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十五段远端头） | `184537b` |
| 代码终点 | `69679a6`（SIZEOF；`cc/cc.c` 18,282 行 / sha16 `d429df42b687001e`） |
| 提交数 | 2 笔（`184537b..69679a6` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `7bcaee3` | docs: record push segment 15 (241/241 in 869.0s, d849885..184537b) |
| `69679a6` | feat(f3a): compile-time sizeof expressions in the dual track (SIZEOF) |

## 三、本段关键数字

- **SIZEOF**（`69679a6`）：`hir_expr_tree` 放行 `N_SIZEOF`（类型形态 / 串字面量 / 标量与聚合体
  表达式；VLA 与 VMT 运行期步长形态仍回退）；`hr_lower` 按旧 `eval_leaf` 公式算值（`cx->fty` 的
  `type_size` / `N_STR` 的 `slen` / `expr_type_adt` 的 `type_size`，空操作数 9），降为 `H_CONST`
  并置 `sub=-1` 标记；`hr_emit_expr` 的 H_CONST 遇 `sub==-1` 走 `tacq()+load_imm128`（旧路径不走
  常量池缓存）；所有 H_CONST 字面量快路径加 `sub!=-1` 守卫（`H_CALL` fast 实参、`H_S_STORE`
  本地/落栈初始化、`x=x±c`、乘法强度削减）。`hir_dual` 旧 `global_array_sizeof_fallback` 改判启用 +
  新增 8 例（7 启用 + 1 VLA 回退对照），红 698/8 → 绿 **706/0**；X1 428/513=83.4% →
  **434/513=84.6%**（+6：test15_new/test19_dtor/test24_virtual/test27_purevirtual/test30_newdel/
  test33_dyncast 的 `main`；无丢失；全函数走 IR 33→39）；回退 85→79、UNKNOWN 0；`sizeof` 标签清零。
- **堆**：峰值 **21,453,804 = 42.68%**（Δ +10,017；49% 暂停带余量 3,176,590，50% 红线余量
  3,679,252）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 386s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，899.3s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/sz_push.log`） |
| 远端更新 | `184537b..69679a6  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `69679a6`；本页回填笔在推送后追加，随下一段推 |
