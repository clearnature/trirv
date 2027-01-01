# 第十三段推送记录（2026-12-16，DEREF-WRITE 解引用左值显式赋值）

本段从第十二段远端头 `9d6cbea` 起，推出第十二段回填笔与 DEREF-WRITE（解引用左值显式赋值，F3-a-22）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十二段远端头） | `9d6cbea` |
| 代码终点 | `251dafb`（DEREF-WRITE；`cc/cc.c` 18,250 行 / sha16 `8ae009a3291723d9`） |
| 提交数 | 2 笔（`9d6cbea..251dafb` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `9d69492` | docs: record push segment 12 (241/241 in 921.9s, 6ac8c86..9d6cbea) |
| `251dafb` | feat(f3a): explicit dereference-lvalue assignment in the dual track (DEREF-WRITE) |

## 三、本段关键数字

- **DEREF-WRITE**（`251dafb`）：`hir_assign_stmt_ok` 放行 `N_DEREF` 左值（指针表达式可降级、
  被存类型字标量；复合 `*p += 1` 共享同一 N_DEREF 节点走帧槽单次求址通道，同 SMALL-2 口径仍回退）；
  `hir_lvalue_addr` 对 `N_DEREF` 返回指针表达式的 `hr_lower`（地址=指针值）；
  `hir_expr_chain_lower` 给 `H_S_STORE` 置 `sub=1`；`hr_emit_expr` 的 `H_S_STORE` 以 `sub!=1`
  守卫 `H_SYM` 快分支、`sub==1` 走「先求 RHS 再求地址」通用分支（镜像 `eval_store` 的 N_DEREF 分支）。
  `hir_dual` 旧 `ptr_deref_write_fallback` 改判启用 + 新增 5 例，红 649/3 → 绿 **652/0**；
  X1 394/513=76.8% → **397/513=77.4%**（+3：test05 `bump`、test09 `add1`、test66 `bump`）；
  回退 119→116、UNKNOWN 0；`DEREF-WRITE` 切片行清零。
- **堆**：峰值 **21,466,872 = 42.71%**（Δ +3,555；49% 暂停带余量 3,163,522，50% 红线余量
  3,666,184）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 400s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，868.1s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/dw_push.log`） |
| 远端更新 | `9d6cbea..251dafb  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `251dafb`；本页回填笔在推送后追加，随下一段推 |
