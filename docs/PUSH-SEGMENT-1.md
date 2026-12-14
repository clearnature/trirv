# 第一段推送清单（已推送，2026-12-14）

本页是 M3.5 执行表 ⑤ E3 的产物：**冻结**第一段允许推送的提交范围、验证基线与终点。
本页不执行推送；推送需用户授权后按本清单整段执行，**推送后只修不回滚**。

## 一、边界

| 项 | 值 |
|---|---|
| 起点 | `origin/cpp-frontend` = `e0a9fdf` |
| 代码/测试终点 | `04b2313`（B4-e 账本笔） |
| 本冻结笔 | 本文件所在提交（第 45 笔；只含 docs/账本，不改 `cc/`） |
| 提交数 | 44 笔已列于 §二 + 本笔 = 45 |
| 源码指纹 | `f341e77c952b1f6c`，16,444 行（与 B4-e 账本 124 一致） |

## 二、提交清单（`git log --reverse --oneline e0a9fdf..04b2313`）

| 提交 | 主题（截断） |
|---|---|
| `70458d1` | feat(b3-4/u1-0): 解封批次3-B3-4第一防御笔——浮点常量折叠切断(账本102)——六笔串行U1-0→U4开工首笔,按先立红锁再动源码的TDD纪律: … |
| `e54edf1` | feat(b3-4/u1-1): 解封批次3-B3-4第二原子笔——三进制原生浮点字面量解析+词法解封(账本103,方案2纯整数走位)——U1-0→U4串行第二笔,先纠… |
| `4d72017` | feat(b3-4/u1-2): 解封批次3-B3-4第三原子笔——浮点字面量三列逐位对拍+XFAIL/XPASS归零+ADR权威口径回归D3(账本104,纯测试+文档… |
| `4acf7d3` | B3-4/U2: 同类型浮点四则接 F 后端生产面 + ADR-57 防御性编码物理约束门禁 |
| `72f4fc6` | ADR-58: 门禁规模策略裁决 + 测试脚本级 impact 精准分流 |
| `c2dbd70` | feat(b3-4/u3): 混合类型与 FCVT 整浮转换接生产面 + 战术收缩令（拒窄化/复数延后/补 i2f）——账本106 |
| `53224fa` | feat(b3-4/u4a): 窄化整浮转换接生产面 + 三列对拍 + XPASS 归零——账本107 |
| `e8c283f` | feat(b3-4/u4b): 复数载体 ABI 对齐（含嵌套）+ type_has_complex 环检测 + depth 实证订正——账本108 |
| `9df72cd` | B4-0: 修复赋值语句整浮转换两个真 bug（判据反转 + 发射缺失） |
| `5c83ef0` | B4-a: F 比较发射地基 + eval_bin 值上下文浮点比较接生产 |
| `5793928` | B4-b: 浮点真值上下文放行 + 条件比较假绿修复——账本111 |
| `4a29d7c` | ARCH-TRAMPO: TRV2 JAL 长跳转跳板（veneer-in-place）——imm13 架构瓶颈独立批 |
| `5da4258` | B4-c: 一元负 `-a`（TF45 符号 trit 翻转）+ emit_ftruth 升级 FEQ(a,+0.0) + -0.0 精确语义——账本113 |
| `789253c` | B4-d: 浮点复合赋值 += -= *= /= 与 ++/--（展开 a=a op b）+ 放行判据收紧（两操作数都是算术标量）——账本114 |
| `1a4089e` | B4.5-0′: 浮点字面量内核的架构级重写（DEF-FPARSE-01）——cc/trirv_declit.c 一份源码两处包含、精确有理数、舍入半升、窗口快速路径；… |
| `87905c6` | gate: 门禁静默绿堵死——tools/diffid.py 入库（两层接受数下限 + 基线由 2e3241b 前移到 789253c + 九项故障注入）、gate_f… |
| `c974333` | test: trampo / fcompound 两套门禁不再依赖堆探针的 leftover 产物——冷缓存全量首跑即红（231 套 229/2） |
| `4795732` | docs: B4.5-0′ 冷缓存全量结果回填——第一遍 231 套 229/2（两套门禁依赖堆探针 leftover），修后第二遍 231/231；账本115、ADR… |
| `198f87b` | docs: 定案纯三进制平台宪章、双域验收与 M3.5 近期原子任务，限定 LLVM 只读预研 |
| `1b2186d` | fix: stabilize assembler layout before relaxation decisions |
| `4347419` | fix: preserve compact trampoline low-part relocation |
| `f7fa8d7` | gate: advance diffid baseline past assembler self-miscompile |
| `b5877bc` | fix: encode static TF45 initializers by target type |
| `c8c1d33` | docs: record B4.5-a cold-cache validation |
| `8e318df` | fix: reject integer literals beyond the 45-trit word |
| `a96d2db` | fix: type conditional expressions by both arms |
| `be87132` | gate: advance diffid baseline to typed conditional fix |
| `bc25c21` | fix: type comparisons and logical results as int |
| `1bfe5b1` | gate: advance diffid baseline to comparison typing fix |
| `28e4ee9` | fix: convert floating values to _Bool by truthiness |
| `0349cb7` | fix: reject compound assignment to aggregate lvalues |
| `d866ef2` | docs: record DEF-TRVO-PARAM-01 as fixed in the fixed-table lifecycle page |
| `dfc140f` | docs: register the two narrowing cast defects in M4-pending |
| `b208d46` | test(b4e): add the float contract reconciliation lock (red) |
| `253594f` | fix: propagate floatness from unary minus in the semantic walk |
| `44cd872` | fix: test each && / || operand by its own type |
| `9693022` | test: expect the aggregate-compound diagnostic in fcompound R10 |
| `f69ba95` | fix: convert scalar numeric values on return |
| `027ebf5` | fix: convert scalar numeric arguments at call sites |
| `c94593f` | fix: convert the selected ternary arm to the result type |
| `fa8dec1` | test(b4e): close the float contract and shrink the old guard lock |
| `794cc9b` | test: accept the int-to-double argument conversion in the TRVO e2e lock |
| `d205878` | fix: keep _Complex compound assignment legal |
| `04b2313` | docs(b4e): record the float contract closure and ledger 124 |

复现：`git log --reverse --format='%h %s' e0a9fdf..04b2313`。

## 三、验证基线

| 项 | 结果 |
|---|---|
| 差分恒等（G-DIFFID） | 基线 `bc25c21` 从源码重建；输入 49、基线接受 48、目标 48/48、最终链接 4/4、ASan/UBSan 0（`tools/gate_fast.sh b4efinal`） |
| 快车道 | rc=0，317 秒：类型 16/0（495 项）、覆盖率 8/0、VMT 36/0、堆 16/0（23,415,525 = 46.6%） |
| 契约锁 | `trirv_cc_b4e_contract.py` 43/0、`--red` 6/6（基线 21/43，含已知签名函数指针整数实参的静默错传） |
| 浮点旧锁收缩 | `trirv_cc_float_guard.py` 60/60 |
| 定向回归 | compound_agg 19/0（`--red` 22/0）、compound_lvalue 27/0、trvo_e2e 36/0、float 系列 12 套全绿、模块矩阵 135/0 |
| 锁外扫掠 | 旧=0349cb7：49 输入中两侧接受 48、旧拒新收 0、旧收新拒 0、产物不同 0 |
| L3 | 冒烟 PASS、oracle 23 例一致、stage1/stage2 电池 29/0、固定点 stage2≡stage1 PASS |
| 实现标准锁 | 207 PASS / 0 FAIL |
| 冷缓存全量 | detached worktree @`04b2313`，`TRV_CC_STRICT=1`，**239 套 239 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS**，742.8s（日志 `tmp/routeb/b4e/wt_cold3/tmp/routeb/b4e/cold.log`） |

冷跑前补齐 worktree 缺失的 gitignore 产物（vm/bin 与根符号链接、tinycc 整树、musl/wasm 语料、c-testsuite 子模块）；
前五次尝试均因这些产物缺失在对应套件失败，补齐后一次全绿——环境缺口不计为代码失败。

## 四、推送规则

1. 本段是**第一段**，终点为 B4-e 账本/冻结笔；之后 ⑥ 降级方言、⑦ HIR L2、⑧ U4-a′ 各自成段，另行冻结。
2. 推送前核对：授权存在、清单与 `git log` 一致、工作树干净、整轮结果未过期（冷全量有日志）。
3. 推送后只允许向前修复；不回滚、不改写已推历史。
4. 本页与账本 124 是推送前的最后证据入口。

## 五、推送实录（2026-12-14 用户裁决授权执行）

- **用户裁决**：授权推送 46 笔（`e0a9fdf..5fe25c1`，在冻结的 45 笔上加第 46 笔纯文档提交 `5fe25c1` 降级方言边界盘点），不为凑 45 笔截断。
- **执行**：未提交的并行草案文件先暂存隔离，对干净工作树执行 `git push origin cpp-frontend`。
- **推送前钩子**（`.githooks/pre-push` 实跑全量 `tools/ci_local.sh`）：239 套 **239 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS**，耗时 793.9s。
- **结果**：`e0a9fdf..5fe25c1  cpp-frontend -> cpp-frontend` 推送成功，远端与本地齐平（领先 0 笔）。之后恢复草案文件继续本地工作。
