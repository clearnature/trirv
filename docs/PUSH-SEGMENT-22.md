# 第二十二段推送记录（2026-12-17，ADDR-DEREF `&*p` 对解引用取地址）

本段从第二十一段远端头 `7048406` 起，推出第二十一段回填笔与 ADDR-DEREF（`&*p`，F3-a-31）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第二十一段远端头） | `7048406` |
| 代码终点 | `1f5bb46`（ADDR-DEREF；`cc/cc.c` 18,418 行 / sha16 `b49f559c2bad654f`） |
| 提交数 | 2 笔（`7048406..1f5bb46` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `a304ee4` | docs: record push segment 21 (241/241 in 834.0s, 2bb6cac..7048406) |
| `1f5bb46` | feat(f3a): address of dereference (&*p) in the dual track (ADDR-DEREF) |

## 三、本段关键数字

- **ADDR-DEREF**（`1f5bb46`）：`hir_expr_tree` 的 `N_ADDR` 放行 `N_DEREF` 形态（指针表达式须可降级）；
  `hr_lower` 的 `N_ADDR(N_DEREF)` 降为 `H_BIN + sub=-2` 标记的 rwcopy 包装；`hr_emit_expr` 的 `H_BIN`
  入口优先认 `sub==-2` → `return rwcopy(hr_emit_expr(n->a))`（镜像旧 `addr_of` N_DEREF 的
  `rwcopy(eval(lv->e))`：常驻寄存器先 `ADDI t, src, 0` 拷临时、tpool 原样返回）；分类器 `N_ADDR` 同步。
  `hir_dual` +4 例（4 启用：int* `&*p`、`(&(*p))->a`、全局 int* `&*p`、struct* `&(*p)`），红 799/3 →
  绿 **802/0**；X1 485/513=94.5% → **486/513=94.7%**（+1：test32_typeid main；无丢失；全函数走 IR
  54→55）；回退 28→27、UNKNOWN 0；`addr:non-var` 2→1。
- **堆**：峰值 **21,493,440 = 42.77%**（Δ +3,735；49% 暂停带余量 3,136,954，50% 红线余量
  3,639,616）；`heap_phase_probe` 19 站点不变、事件 107 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 377s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，811.7s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/addr_push.log`） |
| 远端更新 | `7048406..1f5bb46  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `1f5bb46`；本页回填笔在推送后追加，随下一段推 |
