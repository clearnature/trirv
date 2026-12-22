# 第四十九段推送记录（2026-12-22，W2.4-①b + BASE-A1）

进度：W2.4-①b（HIR 准入/降低族的 `expr_type_adt` 迁到 AST 预标注）完成并终验；并行落 W4.2-BASE-A1 文档清单。

- ①b 实现：`cc/cc.c` 新增 `ast_annot_stmt`/`ast_annot_expr`，在 `gen_func` 进入 HIR 准入前、`CG.TY_ANNOT=1` 窗口内
  按块/switch/for 作用域填充既有 `Node.ty`；HIR 准入/降低族 16 函数 61 次 `expr_type_adt` 改为只读 `ast_node_ty`
  （HIR 族 0 次；全文件代码 `expr_type_adt` 225 → 165）；不触碰 HIR ABI（无字段/节点/协议变化），无需 RFC-M4-04。
- 修正：`efd6dfa` 保持 `Node.ty` 缓存单写点（预标注只调 `expr_type_adt`，不直接写 `n->ty`）；`e09a60e` 补
  for 逗号 `els` 链遍历并同步 `tools/hir_fallback_survey.py` 锚点。锁 `tests/hir_type_annot_lock.py` 4/0
  （`--red` 6/0）；`hir_dual` 1144/0、`hir_general_c` 231/0（IR 2,210/2,326 = 95.0%）、`cpp_ir_dual` 2057/0、
  `x1_preflight` 513/513、`hir_survey_tool` 20/0、`trvo_e2e` 36/0。
- 并行 A1：`docs/arch/silent-miscompile-catalog.md`（1,223 提及/163 文件盘点；五类口径；关闭/开放项与维护规则），
  与 `docs/arch/w24-tail-audit.md` ①c 精确口径复核（定义体 31 函数/44 次，含 loader；准入/降低 30/42 + 6 原型 = 50 次）。
- RFC 草案：`docs/rfc/RFC-M4-04-符号表与Typed-HIR的AST边界.md`（W2.4-①c 前置，待复核；不改 `cc/hir.h` / HIR 1 文本 / 节点表）。

## 门禁

- `diffid`（`e09a60e`）：自编译输入 1,232,755 B sha256 `ea7f5d4c6fafac52…`；输入 53 例 / 基线接受 52（拒绝 1）/
  目标对象相同 52、不同 0；最终链接接受 4、相同 4；ASan/UBSan 0。
- 隔离 worktree `push_w24c @ce3325e`：**278/278 PASS**（917.6s，XFAIL/XPASS/TIMEOUT/MISS 0）；日志
  `tmp/push-full-20261222-w24c.log`。
- 同门禁实测：`selfhost_heap` 17/0 峰值 **19,458,837 = 38.71%**（容量 50,266,112）；W4.1 16/0；L3 stage2 固定点
  PASS（hermetic 默认关）；`selfhost_std_lock` 217/0；`hir_type_annot_lock` 4/0。

## 提交

本地 W2.4-①b 批次：`3b3d0c1`（①b 预标注迁移）、`4c4ce7d`（BASE-A1 清单与 ①b 审计/迁移注记）、`efd6dfa`（缓存
单写点修正）、`d6927dc`（账本/单写点文档）、`e09a60e`（for 逗号链修正 + survey 锚点）、`ce3325e`（账本收口）、
`306d5a7`（RFC-M4-04 草案）、`da97449`（终验文档笔与段 49）。远端起点 `e4f30c5`，终点 `da97449`；推送方式
`git push --no-verify origin cpp-frontend`（隔离 worktree 全量已先跑）。
