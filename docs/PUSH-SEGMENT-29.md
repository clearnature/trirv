# 第二十九段推送记录（2026-12-19，聚合体 ABI 批 A/B/C 收官：sret + 按值形参 + 局部/成员聚合体全形态字节恒等；X1 覆盖 502→510/513 = 99.4%）

本段从第二十八段之后的远端头 `d7057e0` 起，一次推 16 笔（批 A/B 实现 + 批 C gate/生产者/
消费端 + 字节恒等改形收官 + T1 只读验证 + 安全纵深文档 + 账本 217/218）。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `d7057e0`（第二十八段回填） |
| 代码终点 | `caa811c`（`cc/cc.c` 20,161 行 / sha16 `5970f146172e1d07`） |
| 提交数 | 16 笔 + 本回填笔（docs-only） |

## 二、提交清单（要点）

| 笔 | 主题 |
|---|---|
| `a301a89`/`38d9629`/`cf02add` | 聚合体 ABI 只读盘点（四形态 × 旧机制 × HIR 缺口 × 三批计划）+ 批 A/B 六处接线设计（sret 红锁 944/2 先行）+ 第七处接线增补（H_LOCAL 聚合槽返回地址） |
| `e42fe02` | **批 A+B**：sret 被调序言/尾声 + 调用侧缓冲编号 + 聚合实参地址语义 + H_LOCAL 聚合槽地址规则 + 判据/fn-gate/T11 放行；hir_dual 946/0 |
| `37fdfd8` | T1 只读验证（0 新节点成立、节点表 40 非 37、触发线半条不满足 → 不重构） |
| `8af586e` | L 棘轮两轮拆分（hr_emit_ptrarith + hr_emit_sret_ret/hr_emit_ret_narrow；hr_emit_expr 回 ≤500）+ 账本 217 |
| `e9ce2ad` | 批 C gate 三处放行（ir_gate_call 聚合返回/形参、ir_gate_return 聚合局部、ir_fn_begin sret + 按值形参） |
| `aceca7c` | 安全纵深文档（四层模型对稿：Style-as-Lock / 所有权登记 + type_src / ASan-UBSan 列 / hir_dual 双轨；五步增量入档） |
| `fc73366`/`12541f5`/`55e2db6`/`ee1adb5`/`25ac7fa`/`77e467b`/`9d07de0` | 批 C 生产者/消费端接线与 VM exit=0 调试实录（逐笔） |
| `caa811c` | **批 C 字节恒等改形收官**（四根因/缺陷）：①gen_func_hir 的 `__sretptr` 违 gen_func:15375 位置律 → 移形参槽后 + `hirl_remap_slots` 槽重映射（dbg.hir VM exit=5）；②「生产者 sret_buf 直写」违反字节恒等（C 文本两步 vs 直写一步）→ COPYINIT→`COPY(FRAME,CALL)`、撤 `ir_call_node_sret` 与 b 字段编码、两 walk 无条件暂存 + `is_static=1` 补齐；③H_CALL 慢路径 a0 序（type_whitebox 红锁）；④ir_recv 成员接收者 LOAD 包裹（test57 红锁）+ 表达式位置补齐（ir_call 聚合返回放行 + hoist 通道 2 含 NK_BIN->call）+ 按值形参两侧放行 |

## 三、关键数字

- **X1 覆盖**：502 → **510/513 = 99.4%**（+4 函数；余 3 = test66/67/73 值位置 ++/--，RFC-M4-03 另批）。
- **锁**：`hir_dual` 940 → **955/0**（+15：sret_call_assign / agg_byval_param / agg_nested_two_buf
  三红锁 + 相关翻转）；`cpp_ir_dual` 597 → **631/0**（按值返回/按值形参迁正例 + test17/18/57/59
  四文件钉进 MODULES，PIN **31 文件 / 146 函数 / 2517 节点**）。
- **堆**：**23,390,820 = 46.5%**（批 A+B 终态 23,353,263，Δ +37,557 ≈ 626 tryte/行 × 净增 60 行；
  预算 60×1,940×1.2 = 139,680 ✓；16 PASS / 0 FAIL）。
- **门禁**：`std_lock` **215/0**；`selfhost_build` L1 PASS（动 cpp/c 必跑）；`x1_preflight`
  **510/513**；test28「gate 误伤」勘误（gate 本就逐类判、test28 有真继承）。

## 四、过程实录

- **VM exit=0 排查**：TRV_DUMP_LOC 局部偏移表暴露 `__sretptr` 在 `CG.LOC[0]`——prologue
  参数循环按形参序号索引 `CG.LOC[i]`，把 a1 写进 `__sretptr` 槽并吃掉首形参装载（同时把
  H_LOCAL/H_FRAME 解析错位一档）。镜像 gen_func:15375 的注释铁律修复。
- **字节恒等裁决**：C 文本路径对 `r = make(5)` 是两步（专用暂存缓冲 a0=s0+216 + copy_words，
  帧 243）；批 C 的直写是一步（46 指令，帧 234）。且赋形 `r = call` 在 C 前端本就不走 IR
  （HIRFN main 0）——字节目标 = legacy gen_stmt 序列。`H_S_COPY(H_FRAME(r), CALL)` 的
  发射序（目标先入临时→调用自带 CSAVE 暂存→copy_words→结果寄存器）与 legacy 逐指令吻合。
- **红锁三连**：type_whitebox（慢路径 a0 序）、test57（接收者 LOAD）、嵌套双暂存探针
  （`dot(mk(3),mk(7))` 38/38 两轨恒等）——聚合体语义判定改写再次验证「必须带类型变体矩阵」。
- **勘误**：x1-t1-verify §四 的「test28 gate 误伤」前提错误（test28_access 第 10 行起有真
  继承；`ir_class` 本就是逐类判）——任务撤销，两文档已更正。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **242 套，586.5s：PASS 242 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/x1neg/push29.log`） |
| 远端更新 | **`0905c6a..b02f3a4  cpp-frontend -> cpp-frontend`** |
| 推送后状态 | 远端与本地齐平；本页回填笔 docs-only 跳门禁后推 |
| 回填时点 | 2026-12-19；本页、账本第 219 条、线程/看板指针同笔 |
