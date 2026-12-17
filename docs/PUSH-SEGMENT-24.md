# 第二十四段推送记录（2026-12-17，ABI-1a 显式聚合体拷贝赋值；X1-T0 预备 + RFC-M4-02 草案）

本段从第二十三段远端头 `7899e79` 起，推出 S3 同步点回填笔之后的 ABI-1a（显式聚合体拷贝赋值，
F3-a-33）与 X1-T0 预备/ RFC-M4-02 文档（docs-only）。**X1 覆盖率 489/513 = 95.3% → 491/513 = 95.7%。**
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第二十三段远端头，S3 校准） | `7899e79` |
| 代码终点 | `1b6821c`（ABI-1a + X1-T0 plan/RFC-M4-02；`cc/cc.c` 18,501 行 / sha16 `02628050feb50188`） |
| 提交数 | 1 笔（`7899e79..1b6821c`）+ 本回填笔 1 笔 |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `1b6821c` | feat(f3a): explicit aggregate copy assignment in the dual track (ABI-1a) + X1-T0 plan and RFC-M4-02 |
| 本回填笔 | docs: record push segment 24 (241/241 in 834.1s, 7899e79..1b6821c) |

## 三、本段关键数字

- **ABI-1a**（`1b6821c`，双轨并行轨道 B）：显式聚合体拷贝赋值 `q = p`（局部结构体左值）与
  `*p = s`（解引用结构体左值）进双轨。`hir_agg_copy_rhs_ok` 放行落栈/非 volatile/非 static/非 VLA 局部
  struct/union 右值；`hir_assign_stmt_ok` 放行 N_VAR 与 N_DEREF 聚合体分支（与标量分支互斥）；
  `hir_expr_chain_lower` 降为 `H_S_COPY(dst,src)`（局部 `dst=H_FRAME`、解引用 `dst=H_BIN sub=-2 rwcopy`）；
  `hr_emit_expr` 新增 `H_S_COPY` 发射逐条镜像 `eval_store` 的 `type_is_rec_t` 分支（dst→src→
  `copy_words` 9-tryte 字 LW/SW→`tacq`→`dst!=r` 时 `ADDI r,dst,0`→`TDN=0`）；分类器 `xw_assign`
  新增聚合体分支。`hir_dual` 红锁 827 PASS / 2 FAIL → 绿 **829/0**（+2 启用 + 1 回退对照 `q = *p`）；
  X1 **489/513 = 95.3% → 491/513 = 95.7%**（+2：test23_ops_ptr main、test29_copy main；无丢失；全函数
  走 IR 56→58）；回退 24→22、UNKNOWN 0；`var-local:agg` 8→6、`assign-lvalue:deref:agg` 1→0。
  提交信息中 `var-local:agg` 9→7 为误写，账本与本记录按实测 8→6。
- **X1-T0 预备 / RFC-M4-02**（docs-only，双轨并行轨道 A）：`docs/arch/x1-t0-plan.md` +
  `docs/rfc/RFC-M4-02-Typed-HIR输入边界.md`（草案，待 M3 复核；命名按 `RFC-<来源线>-<NN>`，非
  RFC-X1-01）。结论：`tricpp` 只发 C 文本、`trirv_cc` 无外部 HIR 消费边界（`hr_*`/`gen_func` 全
  `static`、`HirModule` 无生产者/消费者、无序列化 HIR/`--hir` 模式、`cc/hir.c` 未链入 `tricpp`、
  `hir_verify` 为 stub），只在 `cpp/` 加 `TRV_CPP_IR=1` 是空壳（G-NOT-VACUOUS）。建议方案：规范文本
  `HIR 1` + `trirv_cc --hir`，T0 分级 T0a（test48_div_zero 楔子）→ T0b（27 文件/124 函数）→ T0c
  （18 回退函数收口）→ T1→T1p→T2→T3；RFC 范围按用户清单纳入 `hir_verify` 最小真实现与 CC 侧 `--hir`
  开关对应。无代码/测试改动；`routeb_golden` 20/0。
- **堆**：峰值 **21,518,982 = 42.81%**（片前 21,499,596 = 42.77%，Δ +19,386；49% 暂停带余量
  3,111,412、50% 红线余量 3,614,074）；自举 16/0。
- **四道门**（独立复核重编重跑）：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `hir_dual` 829/0；`std_lock` 215/0（含 L14，补账本后）；verify 31/0、spec 14/0、ownership 22/0；
  `routeb_golden` 20/0。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，834.1s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/abi1a_push.log`） |
| 远端更新 | `7899e79..1b6821c  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `1b6821c`；本页回填笔在推送后追加，随下一段推 |
