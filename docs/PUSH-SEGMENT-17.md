# 第十七段推送记录（2026-12-16，ADDR-MEMBER-LOCAL `&局部结构体.成员`）

本段从第十六段远端头 `69679a6` 起，推出第十六段回填笔与 ADDR-MEMBER-LOCAL（`&局部结构体.成员`，
F3-a-26）。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十六段远端头） | `69679a6` |
| 代码终点 | `9908cdf`（ADDR-MEMBER-LOCAL；`cc/cc.c` 18,299 行 / sha16 `64fe225eeac9ee74`） |
| 提交数 | 2 笔（`69679a6..9908cdf` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `3e7ba26` | docs: record push segment 16 (241/241 in 899.3s, 184537b..69679a6) |
| `9908cdf` | feat(f3a): address-of member on local aggregates in the dual track (ADDR-MEMBER-LOCAL) |

## 三、本段关键数字

- **ADDR-MEMBER-LOCAL**（`9908cdf`）：`hir_expr_tree` 的 `N_ADDR` 成员点号分支接受落栈局部 struct
  基址（此前只认 `global_find`；本地结构体落栈槽走 `H_FRAME` 基址 + `H_MEMBER` 偏移）；`hir_lvalue_addr`
  的点号基址新增本地结构体分支（`H_FRAME`，`ty=type_ptr(struct)`；全局仍 `H_SYM`），同名局部遮蔽
  全局时不回查全局；分类器 `addr:member-dot-base` 同步；值语境/左值点号成员（`s.a` 读/写）仍回退。
  `hir_dual` +3 例（2 启用：`&s.b` 传参、`&s.b + &s.a`；1 回退：`&a[0].a` 聚合体数组成员取址），
  红 713/2 → 绿 **715/0**；X1 434/513=84.6% → **438/513=85.4%**（+4：test43_multiinherit main、
  test44_mivirtual main、test45_integration `_Z4raiiv`、test53_mi_virtual main；无丢失；全函数走
  IR 39→42）；回退 79→75、UNKNOWN 0；`addr:member-dot-base` 标签清零。
- **堆**：峰值 **21,458,493 = 42.69%**（Δ +4,689；49% 暂停带余量 3,171,901，50% 红线余量
  3,674,563）；`heap_phase_probe` 19 站点不变、事件 107 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 402s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，868.7s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/aml_push.log`） |
| 远端更新 | `69679a6..9908cdf  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `9908cdf`；本页回填笔在推送后追加，随下一段推 |
