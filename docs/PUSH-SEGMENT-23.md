# 第二十三段推送记录（2026-12-17，MEMBER-DOT-LOCAL 局部/形参结构体点号成员；X1 达 ≥95%）

本段从第二十二段远端头 `1f5bb46` 起，推出第二十二段回填笔与 MEMBER-DOT-LOCAL（局部/形参结构体
点号成员读/写，F3-a-32）。**X1 覆盖率到达 489/513 = 95.3% ≥ 95% 门槛。** **推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第二十二段远端头） | `1f5bb46` |
| 代码终点 | `a9c3a66`（MEMBER-DOT-LOCAL；`cc/cc.c` 18,436 行 / sha16 `838d86f6ecbffafa`） |
| 提交数 | 2 笔（`1f5bb46..a9c3a66` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `3b59e18` | docs: record push segment 22 (241/241 in 811.7s, 7048406..1f5bb46) |
| `a9c3a66` | feat(f3a): dot-member access on local/parameter structs in the dual track (MEMBER-DOT-LOCAL) |

## 三、本段关键数字

- **MEMBER-DOT-LOCAL**（`a9c3a66`）：`hir_expr_tree` 的 `N_MEMBER` 点号分支在全局 struct 之外接受
  落栈局部/形参 struct（`lv->spilled && type_kind==TY_STRUCT`）；`hr_lower` 的 `N_MEMBER` 点号基址
  对本地结构体用 `H_FRAME`（`ty=type_ptr(struct)`，全局仍 `H_SYM`）；`hir_assign_stmt_ok` 的成员
  点号左值基址同样放行本地落栈 struct（显式 `s.a = v`；复合 `s.a += 2` 共享同一 N_MEMBER 节点仍
  回退）；分类器 `member:dot-base` / `assign-lvalue:member:dot-base` 同步；嵌套 `o.a.id` 仍回退。
  `hir_dual` 旧 `member_dot_local_fallback` 改判启用 + 新增 6 例（3 启用 + 3 回退），红 816/4 →
  绿 **820/0**；X1 486/513=94.7% → **489/513=95.3%**（+3：test02 `_ZN6Vector3dotE6Vector`、test57
  `_Z4peek6Holder`、test47e main；无丢失；全函数走 IR 55→56）；回退 27→24、UNKNOWN 0；`member:dot-base`
  清零；**X1 覆盖率达成 ≥95% 门槛**。
- **堆**：峰值 **21,499,596 = 42.77%**（Δ +6,156；49% 暂停带余量 3,130,798，50% 红线余量
  3,633,460）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 388s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，804.9s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/mdl_push.log`） |
| 远端更新 | `1f5bb46..a9c3a66  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `a9c3a66`；本页回填笔在推送后追加，随下一段推 |
