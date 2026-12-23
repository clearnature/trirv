# Day1 只读评估：RFC-M4-06 Phase 2/3（删 legacy）能释放多少堆（2026-12-24）

状态：**只读评估完成；不改产线源码、不删 legacy、不宣称可执行 Phase 3**。
基线：`cpp-frontend = f4f62d7`，`cc/cc.c` 22,502 行 / 1,223,085 B / 测量源码 sha16
`e3f2c4e01c54d462`（Day1 只改 `atom_hash_clear` 调用点注释字节，同字节/同行后 sha 变为
`460d40a053938c44`；heap 复测 14,984,136 = 29.81%，+27 tryte 同百分比）；S29/W4.1b 自举峰值
**14,984,109 / 50,266,112 = 29.81%**。
目标（用户 2026-12-24 裁决）：W5.2 实质启动线 **≤28%**（释放 ≥909,598 tryte / ≥1.81 点）。

## 一、测法与读数

- 在当前源码的仓库内只读副本 `tmp/s29_day1_phase3_probe/cc/` 中，仅把 15 个纯 legacy 函数体
  替换为等签名存根（`eval_leaf`/`eval_narrow_src`/`eval_cast`/`eval_compound`/`eval_bin`/
  `eval_store`/`eval_call`/`eval_r` + `gen_init_list_node`/`gen_init_at`/`gen_brfalse`/
  `gen_brtrue`/`gen_vla_decl`/`gen_stmt`/`gen_stmt_r`）；保留 `gen_func` HIR 分派、`fsem`、
  `s_static`/`s_ival`、parser/类型/HIR 链路。
- 变体 `cc.c`：20,864 行（**−1,638 行**）/ 1,132,912 B（**−90,173 B**）。
- `tests/selfhost_heap.py --src-root tmp/s29_day1_phase3_probe --tag s29_day1_p3`
  （日志 `tmp/w24/s29_day1_p3_heap.log`）：17/0 PASS，自编译成功产出 TRV2（520 s），
  base 16,777,216 / parsed 31,121,056 / compiled 31,277,089 → 峰值
  **14,499,873 / 50,266,112 = 28.85%**（解析 14,343,840 = 28.5%）。

| 口径 | 当前基线 | Phase2/3 存根变体 | 差值 |
|---|---:|---:|---:|
| 自举峰值 | 14,984,109 = 29.81% | 14,499,873 = 28.85% | **−484,236 tryte / −0.96 点** |
| 解析完成 | 14,767,236 = 29.4% | 14,343,840 = 28.5% | −423,396 tryte |
| 距 28% 线（14,074,511） | 909,598 tryte | 还差 **425,362 tryte / 0.85 点** | 未达 ≥2 点门槛 |
| 旧 S26 基线同法（参照） | 16,305,714 = 32.44% | 15,537,546 = 30.91% | −768,168 / −1.53 点 |

## 二、为什么只有 0.96 点（且生产不可直接执行）

1. **重叠释放**：W4.1b 已经把 atom/标签序细块、RECF 流式拼接、拼接前 atom 哈希归还等大项
   压掉；15 函数删掉后只再降 ~42 万（解析）/ ~48 万（峰值），相对旧基线的 1.53 点明显收窄。
2. **仍不是完整 Phase 3 改动**：本轮只存根 15 个体函数。生产删除还要清掉 parser→Typed-AST
   直读链路残留（当前静态检索命中 `expr_type_adt` 167 行、`Node *`/`Node*` 473 行、
   `s_static`/`s_ival`/`fsem` 191 行）与后续 legacy 回落；改动量远大于 1,638 行。
3. **红线阻断（未解）**：13 回退边界（`_Complex` 7 + enum-VLA 6）、`hir_dual` 1144/0、
   `hir_general_c` 237/0、`hir_default_gate` 13/0 等 mode 0 双轨 oracle 仍依赖
   `TRV_HIR_EXPR=0`/这些 legacy 函数；删掉它们会在修复/重写 parser 前直接触全量 FAIL 或
   13 边界破坏（须 RFC/产品裁决，不可按纯堆优化硬做）。
4. AST 规模参照：当前 `tools/ir_heap_probe.py` 全输入 **145,700 节点 / 1,374 函数**；
   15 个 legacy 函数约 9.5k 节点（旧探针 9,524，约 6.5%）。

## 三、裁决建议（按用户授权规则）

- **Phase 2/3 独立路径不达 ≥2 点门槛**（只读上限仅 0.96 点，且生产被 13 边界/oracle 阻断）。
- 按用户“Phase 2/3 <2 点 → 自主转 W4.1c”的规则：**不执行 Phase 2/3 删除**，转 W4.1c
  评估；若 W4.1c 单独也不足 2 点，再把 Phase 2/3 作为组合候选（须先立 RFC/parser 重写与
  边界裁决，不能直接删码）。
- 本页所有数字为只读变体实测，不构成“Phase 2/3 已完成/可删”的声明。
