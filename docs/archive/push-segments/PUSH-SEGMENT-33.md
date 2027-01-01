# 第三十三段推送记录（2026-12-19，X1-test66 值位置复合赋值；X1 全覆盖收口）

本段从第三十二段回填之后的远端头 `b68d41d` 起，推 **1 笔**（test66 实现批——
CADD/CSUB 值节点是本批的新编码（H_BIN 私有 sub -3/-4），随批同推装载器/校验器/
门禁三面）。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `b68d41d`（第三十二段回填） |
| 代码终点 | 本笔（`cc/cc.c` 20,409 行 / sha16 `4c267358e86acdd3`；`cc/hir.c` 486 行） |
| 提交数 | 1 笔 + 本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 |
|---|---|
| 本笔 | **X1-test66 值位置复合赋值（CADD/CSUB，H_BIN sub=-3/-4）**：生产者 NK_ASSIGN
  三分支单次求值重构（`o/v/b` 复用，`e->a/e->b` 各只降一遍——多求必出孤儿节点，
  装载器可达性检查拒收）；CADD 的 a=左值地址节点（hir_lvalue_addr 同面：
  LOCAL/SYM/解引用操作数地址），ty=左值对象类型，u.slot=__cmpd 槽（判据镜像
  collect_decls 的非 ID 左值）；语句/值位分档（stmt_pos）——语句位置全算子走
  STORE+BIN（指针 ± 整型须走 T0c-2 片 2b 缩放通路，裸 CADD 不缩放）；消费端
  `hr_emit_compound_raw` 落栈分支去就地 ADDI（legacy 的 x=x±c 捷径只对寄存器常驻，
  落栈恒走 BIN 路径 `[LW; ADDI t1,c; ADD; SW]`、无 -c 取反）；装载器 __cmpd 槽
  落栈标记（hirl_mark_frames，cv3 以 h->off 走帧偏移）；hir_verify T2 镜像
  T0c-2 片 2b 三分支（恰一侧指针 ±/ptr-ptr 的 - 放行）；hr_emit_store_stmt 拆出
  （hr_emit_expr 509 → 422，棘轮 ≤500 恢复）；诊断行去 atoll（不在自举链接单元，
  L3 实证）+ 坏 NODE 行全 token dump |

## 三、关键数字

- **X1 覆盖**：512 → **513/513 = 100.0%**（test66 main 解锁；两轨不等 0）。
- **锁**：`cpp_ir_dual` 689 → **695/0**（test66_compound_assign 钉入 65/4/144，
  VM exit=65 == golden；PIN 37/187/3065 → **38/191/3190**；四文件 + 8 个 SYNTH
  节点数按去孤儿实测改钉）；`hir_dual` **976/0** 无回归。
- **堆**：heap probe 实测 **23,192,730 = 46.1%**（解析 34.9% → 峰值 46.1%）；
  较账本 224 的 23,430,978 **降 238,248**——本批 cc.c 净增 ~197 行、hir.c 净增
  ~27 行，但 hr_emit_store_stmt 拆分与单次求值重构改变分配形状（峰值对程序形状
  敏感），峰值反降；账本 225；距 48% 触发线 1.9 点（48% 预案留 T2 期评估）。
- **门禁**：`selfhost_build` L1 PASS（units 15/0）；`std_lock` 补账本条目后重测
  （hr_emit_expr 棘轮 509 → 422 修复）；L3 固定点重测（atoll 修复后）。

## 四、过程实录

- 装载器可达性拒收暴露三个真实缺陷：①值面分支重降 e->a（SYM/CALL 孤儿）+
  普通赋值尾部重降 e->b（整棵 RHS 树成对）——根因是三分支未复用第一次求值；
  ②CADD a 误发 LOAD 值节点（cv1/cv3 按 a->op 分派会错编）；
  ③解引用漏 __cmpd 槽（cv3 读 CG.LOC[-1]）。
- 字节差 1 条指令（`s += (k += 10)` 的内层落栈复合）：legacy 的 x=x±c 捷径只对
  寄存器常驻，落栈目标恒走 BIN 路径常量经新临时——cv0 落栈分支曾在就地临时上
  ADDI。
- hir_verify T2 的全盘「同型整数」在 X1 装载器路径拒 ptr±int——M3 --hir 路径
  不跑 hir_verify（实证），T0c-2 片 2b 发射器本就收这些形态；按发射器三分支
  镜像放宽（ptr+ptr 与两侧数组仍拒）。
- hr_emit_expr 棘轮超线（509 > 500）：H_S_STORE 语句发射整体拆出
  （hr_emit_store_stmt），块体逐行原样搬移。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **全部通过**（pre-push 钩子全量车道；输出经 `tail -3` 截断，套数/秒数未落盘——fast 车道六类日志 `tmp/x1neg/s33_gatefast.log` 供证：①类型 16/0+覆盖率 8/0 ②VMT 36/0 ③diffid 52/0+4/0+ASan/UBSan 0 ④堆 16/0 ⑤契约锁 14/0+34/0+22/0；⑥格式门三 cpp 文件红——全量车道不含格式门） |
| 远端更新 | **`fb72df3..283fd84  cpp-frontend -> cpp-frontend`**（前会话 4 笔 docs/recon `dc4d373..fb72df3` 由排队推送先行落远端，纯文档面按钩子分流跳过门禁） |
| 推送后状态 | 队列：T2（虚表/RTTI）→ X2 → W4；X1 全覆盖收口 513/513 = 100.0% |
| 随后笔 | cpp 三文件 clang-format 修正（`cpp_ir_expr/stmt/gate`，gate_fast ⑥ 红；全量车道不含格式门，随本回填笔入库） |
| 回填时点 | 2026-12-19 |
