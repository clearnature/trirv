# 第三十段推送记录（2026-12-19，X1-T1 单继承收官；拆两推的第 1 轮）

本段从第二十九段回填之后的远端头 `ea2fea5` 起，推 **1 笔**（T1 实现批，用户裁决
「拆两推」：第 1 轮 = T1 收尾拿干净基线，第 2 轮 = RFC-M4-03 新节点独立推）。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `ea2fea5`（第二十九段回填） |
| 代码终点 | `1427df9`（`cc/cc.c` 20,161 行 / sha16 `5970f146172e1d07`——本笔 cc.c 未改） |
| 提交数 | 1 笔 + 本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 |
|---|---|
| `1427df9` | **X1-T1 单继承收官**：`ir_class` 改判 `nvslots>0`（虚表仍拒）；`ir_member_offset` 基类完整尺寸累计 + 继承成员递归基类查询（位 0 零调整）；STRUCT 行平铺字段（`ir_struct_fields` 递归，基类成员在前）；基类构造链 SP_BASE 步骤（首实参 `CONV(NONE)` 包裹的 `(Base*)this_` 上转——裸 LOCAL 会走消费端 fast 与 legacy cast-arg 慢路径差一序，test31 红锁）；`ir_check_owner` 单继承链放行（test28 的 `((Gadget*)this_)->prot`）；`ir_recv` NK_THIS 支 `CONV(NONE)` 包裹（test09 红锁）；test03/09/28/31 钉进 MODULES（PIN **35 文件/172 函数/2878 节点**，test31 入 LIBC_FILES）+「单继承」从 OUT_OF_SCOPE 迁 SYNTH |

## 三、关键数字

- **门禁**：`hir_dual` 955 → **961/0**（+inherit_base_ctor_chain / inherit_this_upcast 两红锁）；
  `cpp_ir_dual` 631 → **660/0**（四文件钉入 + 单继承正例）；`x1_preflight` **510/513 = 99.4%**
  **不变**（如实报：preflight 量 M3 侧降级 C 全 IR——T1 四文件的降级 C 批 C 前已全 IR，
  T1 的门只在生产者侧；剩余 3 = test66/67/73，其中 test66 的阻塞是**值位置复合赋值**
  非 ++/--，归后续小批）。
- **堆**：cc.c 本笔未改 → 沿用批 C 实测 **23,390,820 = 46.5%**（账本 218–220 同值；
  用户堆纪律 ≤47% ✓）。
- **勘误采纳**（用户裁决文档 §一）：残余回退 = **7**（513−506 的旧口径）；笔数以
  `git rev-list --count` 实测；「T1 后 506→509」预期作废（T1 不动 preflight——agent 修正对）。

## 四、过程实录

- test31 的 MODULES 对拍需链运行库（`new Box31`）→ 入 `LIBC_FILES`（机制沿用 test15/19/30）。
- zsh 未分词 `$LIBS` 导致 test31 双轨比到 stale 产物（`-l tmp/...` 被并成单参数）——
  全新对拍（z0/z1）证明字节恒等；教训记入 [[zsh-bash-tool-gotchas]]。
- 扫掠 ok 桶计数疑点已解：四文件本就在 ok 桶（13 = 9+4），无计数漂移。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | ****242 套，616.3s：PASS 242 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/x1neg/push30.log`）**（日志 `tmp/x1neg/push30.log`） |
| 远端更新 | **`ea2fea5..ed82907  cpp-frontend -> cpp-frontend`** |
| 推送后状态 | 第 2 轮 = RFC-M4-03（H_INCDEC 新节点，独立推；盘点报告已入库 `docs/arch/x1-m4-03-recon.md`） |
| 回填时点 | 2026-12-19 |
