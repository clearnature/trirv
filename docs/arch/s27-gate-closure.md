# S27 gate 0 收口记录（2026-12-23）

状态：**S27-0 只读收口完成**；本批目标数 = **0**，不改 `cc/cc.c`。基线 HEAD `21c6da4`
（S26-5 门禁镜像修正；`cc/cc.c` 与 S26-4 同为 22,435 行 / sha16 `da11ffff46764cdb`）；全表
`tmp/w24/s26_survey_after.json`：**2,412 函数 / IR 2,399 = 99.5% / 回退 13**。

## 一、gate 桶现状（0 个）

全表 13 个残余回退逐条核对 `hb` / `rk`（`cases/tools/hir_fallback_survey.py` sidecar）：

| 组 | 函数数 | `hb` | `rk` | 类别 |
|---|---:|---|---|---|
| `_Complex` 边界 | 7（`90_reject_complex:main` + `aggregate_init.c` 的 `sh_static_complex_scalar`/`sh_static_complex_nested`/`sh_static_complex_array`/`sh_bnd_static_complex_sibling`/`sh_bnd_static_complex_union`/`sh_bnd_local_static_complex`） | 全 `11111` | 7 | 非 gate：FLOAT/COMPLEX 准入边界（当前永久保留） |
| enum-VLA 6（`cpp/c`：`ir_call`/`ir_ctor_after_new`/`ir_hoist_one`/`ir_stmt1`/`ir_emit_thunks`/`ir_emit_ctors`） | 6 | 全 `11111` | 19/7/0 | 非 gate：VLA 准入边界（S28） |

`hb=10111` / `11011` / `11101` 等函数级闸门拒绝在下表中为 **0**：
- S18 已用既有 FLOAT/CONV 节点清掉 2 个 double 返回 gate；
- S20 并入 `cc/cc.c:main`（回退 55→48），S21–S26 逐片清掉准入类，当前无 gate 函数；
- S24 `tests/hir_variadic_def.py` 27/0 钉住 `hbase` 变参函数定义；`hir_float.py` 60/0 钉住 FLOAT 边界。
- `git grep` 已核对 `hir_fallback_survey` 当前 `gate_cat` 分类无事件命中；`hbase` 仍保留
  `!hvmt`、`TRV_HIR_EXPR=0` 与 VMT/返回类型 gate 的防回退守卫。

## 二、结论与下一步

- S27 无目标、无代码改动、无新增测试；本页作为 gate 0 的只读收口。S26-5 隔离全量
  295/295（`tmp/routeb/step10/s26 @ 21c6da4`，869.5 s）已覆盖当前全部 295 套门禁。
- 下一步仅剩 **S28 enum-VLA 6**：按用户自治红线先做低风险/diffid 0 评估；若需改
  legacy parser（会改 `cpp/c/*.c` 模式 0 输出、触发 diffid 差异）或引入 VLA HIR 实现
  （超出低风险），按硬红线停手并出 RFC，不硬闯。
- **2026-12-23 用户裁决**：RFC-M4-07 方案 B 否决、方案 A 暂缓至 RFC-M4-06 Phase 2 裁决后；
  当前维持 13 边界（`_Complex` 7 + enum-VLA 6），不宣称 100%。堆 32.44% 已临界（余量 0.56 点
  < 单次 `add_label` 294,912 tryte），W5.2 前必须先腾堆（见 `w22-remaining-reorder.md` §15）；
  **2026-12-23 W4.1b 后堆已降至 14,984,109 = 29.81%**（见 `s29-w41b-heap-result.md`）。
