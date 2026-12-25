# M3 线程文档（现场指针 / 原子任务 / 门禁）

**开工先读**：本页 + [`progress-ledger.json`](progress-ledger.json) 末条 + [`M3-M4-PARALLEL.md`](M3-M4-PARALLEL.md) §十二看板。
每片提交后同步更新本页「现场指针」、看板叙述段与账本条目；文档任务不虚报代码验证。

## 一、现场指针（2026-12-19，X1-test66 实现批收口；2026-12-20 完成度审核校准，见 [`arch/m3-m4-completion-audit.md`](arch/m3-m4-completion-audit.md)）

| 项 | 值 |
|---|---|
| 分支 / HEAD | `cpp-frontend` / 本笔（X1-test66 值位置复合赋值 CADD/CSUB；段 32 已推 `b68d41d`） |
| 远端 | `origin/cpp-frontend` = `b68d41d`（第二十九段聚合体 ABI 收官 + 第三十段 T1 单继承 + 第三十一段 RFC-M4-03 + 第三十二段 T1p，各 242/242） |
| 编译器源码 | `cc/cc.c` 20,409 行，sha16 `4c267358e86acdd3`（cc/hir.c 486 行、cc/hir.h 323 行注释契约） |
| 自举堆峰值 | **23,192,730 = 46.1%**（heap probe 实测；较账本 224 降 238,248——hr_emit_store_stmt 拆分与单次求值重构改变分配形状；48% 触发线余 1.9 点） |
| C 前端 IR 路径对降级 C 的覆盖（原「X1 覆盖」） | **513/513 = 100.0%**（test66 main 解锁；两轨不等 0；2026-12-20 复测不变）。**这不是 X1 的整文件直出覆盖率**——三个口径分开写（[`arch/m3-m4-completion-audit.md`](arch/m3-m4-completion-audit.md) §二）：C++ 整文件直出 57 / 77；C 前端 IR 路径对一般 C 源码 606 / 2,006 = 30.2% |
| 门禁现状 | `hir_dual` **976/0**；`cpp_ir_dual` **695/0**（PIN 38 文件/191 函数/3190 节点：+test66_compound_assign 65/4/144，四文件与 8 SYNTH 节点数去孤儿改钉）；`std_lock` 215/0；`selfhost_heap` 16/0（23,192,730 = 46.1%）；`selfhost_build` L1 PASS；L3 + 固定点 PASS |
| 已落地切片 | F3-a 前十三片 + 缺陷批 A + `off[]` 悬崖 + 降堆批 A + P2 + F3-b 三片 + F3-a-14 GLOBAL-ARRAY + F3-a-15 GLOBAL-UNKNOWN + F3-a-16 SMALL-1 + F3-a-17 CALL-POS + F3-a-18 SMALL-3 + F3-a-19 SMALL-4 + F3-a-20 SMALL-2 + F3-a-21 TERNARY + F3-a-22 DEREF-WRITE + F3-a-23 FOR-CONT + F3-a-24 AGG-ADDR + F3-a-25 SIZEOF + F3-a-26 ADDR-MEMBER-LOCAL + F3-a-27 INDEX + F3-a-28 PTRINT-CAST + F3-a-29 ARRAY-DECAY + F3-a-30 CALL-ARG-GLOBAL + F3-a-31 ADDR-DEREF + F3-a-32 MEMBER-DOT-LOCAL + **F3-a-33 ABI-1a**；**X1-T0a（RFC-M4-02 首批，T0a 楔子）**；**X1-T0b-1（HIR 1 模块装载器 + gen_func_hir + 生产者 13 文件/61 函数）**；**X1-T0b-2（生产者 14 文件/63 函数 + 准入门禁 cpp_ir_gate.c + 装载器形态检查 hirl_shape_ok）**；**段 27 审计响应（②①③④ 四缺陷根因修复 + 五条陈旧规则放宽 + leaf-ok 收口，五笔；X1 覆盖 97.5%）** |
| 未推 | 本笔（X1-test66 实现批：cc/cc.c、cc/hir.c/hir.h、cpp/c 生产者三文件、tests 双锁）+ 段 33 回填笔（docs-only，随下一段推） |

**REC_SLAB 2187→729 记档（G-ALLOC-CLIFF 修复，F3-a-15）**：请求 19,701 → 6,579 落进既有空洞；副作用：slab 数 113→338、头开销 +4k、`rec_getv` 索引次数增（访问路径多一次两级索引）。若后续性能成瓶颈（如编译时间显著变长），再评估是否回到 2187 + 在 `rec_view_new` 里预分配足够大的连续块。**记档不行动。**

**已知现场规则**（记忆与看板同源）：`docs/progress-ledger.json` 末条贴当前 `cc/cc.c` 指纹；改 `cc/cc.c` 必补一条（`tests/selfhost_std_lock.py` L3 检查）；`commit` 写 `本笔（<片名>）`，下一批回填；三类预算数字同写（绝对峰值 % / 累计增量 / 总增量，基线 23,454,855 = 46.66%，换算 `峰值% = 基线% + 总增量 / 50,266,112 × 100`）；**堆验收用绝对峰值 ≤48.5% + 相对片前峰值增量预算**（不用「基线 + 增量」口径）。

## 二、原子任务表（当前队列）

| ID | 任务 | 状态 | 验收 / 备注 |
|---|---|---|---|
| M3-F3a-5 | **GLOBAL-ARRAY**（全局数组名退化为首地址） | **已落地** | `hir_dual` 523/0；X1 覆盖不变 355/513 = 69.2%；堆 44.99%（Δ −18,810）；分类器 UNKNOWN 0 |
| M3-F3a-6 | **GLOBAL-UNKNOWN**（`var:unknown`：函数名作值） | **已落地** | `hir_dual` 535/0；X1 375/513=73.1%（+20 符合预测）；堆 43.74%；分类器 UNKNOWN 0 |
| M3-F3a-6a/6b（候选） | ADDR-AGG 家族（`addr:agg` 303 + `call-arg-expr:addr` 267，拆两批） | 待裁决 | 最大单一根因；每批 ≤500k；先只读盘点 `&局部聚合体` / 聚合体实参 / 成员地址形态 |
| M3-F3a-17 | **CALL-POS**（表达式位置的调用） | **已落地** | `hir_dual` 565/0；X1 385/513=75.0%（+8，预测 +10 偏离 −2）；堆 43.80%（Δ +5,598） |
| M3-F3a-16 | **SMALL-1（&&/||）** | **已落地** | `hir_dual` 550/0；X1 377/513=73.5%（+2 符合预测）；堆 43.81%（Δ +33,903） |
| M3-F3a-18 | **SMALL-3（incdec）** | **已落地** | `hir_dual` 580/0；X1 388/513=75.6%（+3）；堆 42.54%（Δ −643,653）；值位置/指针 ++ 仍回退 |
| M3-F3a-19 | **SMALL-4（indirect）** | **已落地** | `hir_dual` 589/0；X1 389/513=75.8%（+1）；堆 42.56%（Δ +8,775） |
| M3-F3a-20 | **SMALL-2（member:self）** | **已落地** | `hir_dual` 595/0；X1 390/513=76.0%（+1）；堆 42.56%（Δ +1,314）；复合赋值仍回退 |
| M3-F3a-21 | **TERNARY（值语境三目）** | **已落地** | `hir_dual` 637/0；X1 394/513=76.8%（+4：test68 pick/sign、test71 countb、test72 pick__int）；堆 42.70%（Δ +69,615）；顺带根修 7 处 HEAD 既有谓词闭合漏洞（浮点字面量/全局字标量/解引用/下标/成员/强转/无符号发射） |
| M3-F3a-22 | **DEREF-WRITE（解引用左值显式赋值）** | **已落地** | `hir_dual` 652/0；X1 397/513=77.4%（+3：test05 bump、test09 add1、test66 bump）；堆 42.71%（Δ +3,555）；复合 `*p += 1` 与 double 指针写仍回退；DEREF-WRITE 切片行清零 |
| M3-F3a-23 | **FOR-CONT（`for` 体内 `continue`）** | **已落地** | `hir_dual` 664/0；X1 398/513=77.6%（+1：test71 main）；堆 42.66%（Δ −21,672）；`for:own-continue` 标签清空；撤 `hir_has_own_cont`（DEF-FOR-ALIGN-01 后限制已过时，只读探针五形态两轨相同） |
| M3-F3a-24 | **AGG-ADDR（局部聚合体声明 + `&局部聚合体`）** | **已落地** | `hir_dual` 682/0；X1 428/513=83.4%（+30，无丢失；全函数走 IR 9→33）；堆 42.66%（Δ −1,413）；`addr:agg`/`decl:agg` 标签清零；数组仍回退 |
| M3-F3a-25 | **SIZEOF（编译期折叠 sizeof）** | **已落地** | `hir_dual` 706/0；X1 434/513=84.6%（+6：test15/19/24/27/30/33 的 main；无丢失；全函数走 IR 33→39）；堆 42.68%（Δ +10,017）；H_CONST+sub=-1 标记 + 全部 H_CONST 快路径守卫；VLA/VMT 运行期 sizeof 仍回退；sizeof 标签清零 |
| M3-F3a-26 | **ADDR-MEMBER-LOCAL（`&局部结构体.成员`）** | **已落地** | `hir_dual` 715/0；X1 438/513=85.4%（+4：test43/44/45/53；无丢失；全函数走 IR 39→42）；堆 42.69%（Δ +4,689）；`addr:member-dot-base` 标签清零；值语境/左值点号成员仍回退 |
| M3-F3a-27 | **INDEX（运行期下标读写）** | **已落地** | `hir_dual` 739/0；X1 455/513=88.7%（+17 个 `__ex_snap`；无丢失）；堆 42.72%（Δ +17,100）；`INDEX-RUNTIME`/`INDEX-WRITE` 切片清零；复合下标赋值 / VLA 基址仍回退 |
| M3-F3a-28 | **PTRINT-CAST（指针↔整数显式强转）** | **已落地** | `hir_dual` 757/0；X1 456/513=88.9%（+1：test31_casts main；无丢失；全函数走 IR 42→43）；堆 42.73%（Δ +1,575）；`cast:ptr-class` 21→17（余 17 个 `__throw_obj` 仍带 `cast:conv-class`：`(int*)__ex_buf` 源为数组）；F2I/I2F 仍回退 |
| M3-F3a-29 | **ARRAY-DECAY（数组名退化为首地址）** | **已落地** | `hir_dual` 778/0；X1 483/513=94.2%（+27：17 个 `__throw_obj`、9 个 `main`、`_Z5inneri`；无丢失；全函数走 IR 43→53）；堆 42.75%（Δ +11,412）；`PTR-CAST`/`TERNARY`/`INDEX-*`/`DEREF-WRITE` 切片清零；VLA/static 数组仍回退 |
| M3-F3a-30 | **CALL-ARG-GLOBAL（全局标量作实参）** | **已落地** | `hir_dual` 790/0；X1 485/513=94.5%（+2：test38 `_Z7throweri`/`main`）；堆 42.75%（Δ +1,125）；`call-arg:global` 3→1 |
| M3-F3a-31 | **ADDR-DEREF（`&*p`）** | **已落地** | `hir_dual` 802/0；X1 486/513=94.7%（+1：test32_typeid main）；堆 42.77%（Δ +3,735）；`addr:non-var` 2→1 |
| M3-F3a-32 | **MEMBER-DOT-LOCAL（局部/形参结构体点号成员）** | **已落地** | `hir_dual` 820/0；X1 489/513=95.3%（+3：test02 `_ZN6Vector3dotE6Vector`、test57 `_Z4peek6Holder`、test47e main；无丢失；全函数走 IR 55→56）；堆 42.77%（Δ +6,156）；`member:dot-base` 清零；**X1 覆盖率达成 ≥95% 门槛** |
| M3-F3a-33 | **ABI-1a（显式聚合体拷贝赋值）** | **已落地（已推）** | `hir_dual` 829/0（红锁 827/2）；X1 491/513=95.7%（+2：test23_ops_ptr main、test29_copy main；无丢失；全函数走 IR 56→58）；回退 22、UNKNOWN 0；`var-local:agg` 8→6、`assign-lvalue:deref:agg` 1→0；堆 42.81%（Δ +19,386）；`H_S_COPY` 发射镜像 `eval_store` `type_is_rec_t` 分支 |
| S3 合流 | 已于 2026-12-17 完成：联合门禁全绿（gate_fast 409s、std_lock 215/0、Golden 20/0、l2_tcc 77/53、census C0/D0、L3 29/0×2+固定点）+ 四本账校准（69.2%→95.3%）+ S3 记录 | **已落地**（docs） | 见 M3-M4-PARALLEL.md §十二「S3 合流记录」；剩余 24 回退见 `arch/abi-stability-status.md` / `arch/x1-fallback-classify.md` |
| M3-F3a-MULLIT | mul-lit-chain 独立片 | 待单独确认 | `mul_chain_cost>12` 阈值与设计性回退（不随 SMALL 顺带） |
| M3-F3a 收尾 | 每片重测 `x1_fallback_classify` 后按实测边际重排剩余切片 → X1 预检 ≥95% → S3 合流 | 待开 | F3 剩余退出判据：三 walker 槽表化取代；第二生产者 ≥12 函数 |
| M3-09 余 | 三个 walker 槽表化取代 | 待开 | 帧槽表 `HirFunction.slots` 已就位（`6e085e3`） |
| M3-10 | F4 类型关口 + N-M4-1…4 + U3 | **已完成（2026-12-22，W2.4-F4）**：落 T6/T7/T8/T12（锁 `tests/cc_hir_f4_lock.py` 25/0；红锁 `a919c89` / 实现 `b9e4c92`）；M3 终验 `push_w24d @a943feb` **280/280 PASS（2026-12-22）** | 见 `hard-gates.md`；历史 2026-12-20 快照见 `arch/m3-m4-completion-audit.md` 页首更新 |
| DEF-HIR-LOOPIDX-SUM-01 / DEF-HIR-STORE-NULLVAL-01（+ #105 / #106） | 2026-12-20 审核核出的 C 前端 IR 路径缺陷（矩阵 #103 静默错编、#104 段错误；只读排查另核出 #105 静默丢语句、#106 准入判据漏洞） | **已修**（修复批次，各成一笔，已随段 41 推送，远端 `b6013f4`：H1 `ef2e857` / H3 `7150c6c` / H2 `320df03`；红锁 `tests/hir_ptrarith.py` 273 / 0、`tests/hir_fallback.py` 257 / 0，均登记全量车道） | 见 [`arch/m3-m4-completion-audit.md`](arch/m3-m4-completion-audit.md) §六、§十 |

### M3-F3a-5 五步（每片同一模板）

| 步 | 动作 | 产物 / 判据 |
|---|---|---|
| 5-1 | 只读盘点：`tools/x1_fallback_classify.py` + `rows_p2.json` 的 56 个被阻断函数形态 | 分类报告段（主形态 `Shape_vt.__ti = Shape_ti` 类全局数组名作值；共阻断分布：20 与 GLOBAL-UNKNOWN、34 与 INDEX-RUNTIME/INDEX-WRITE、17 含 PTR-CAST） |
| 5-2 | 红锁先行：`tests/hir_dual.py` 新增 GLOBAL-ARRAY 用例（`want_ir=True` + 回退对照 `want_ir=False`） | 未改 `cc/cc.c` 时启用断言必红（`fn["f"]==0`），两轨仍逐字节相同；记录红锁读数 |
| 5-3 | GREEN：`cc/cc.c` `hir_expr_tree` 的 N_VAR 全局分支放行 `TY_ARRAY`；`hr_lower` 对全局数组名返回 `H_SYM`（镜像 `addr_of` 的 `tacq()+ADDI r,ZERO,name`，不走 `H_LOAD`） | `struct`/`union` 仍拒；不扩到聚合体；改分类器 SLICES（GLOBAL-ARRAY 入 landed 名单） |
| 5-4 | 四闸门 + 定向 + 重测 | diffid 48/0 + 4/4 + ASan 0；L3 29/0×2 + 固定点；`hir_dual` 全绿含 `ir>0`；`std_lock` 215/0 + 三契约锁；`x1_preflight` 两轨不等 0；classifier **UNKNOWN 0 + 回退总数如实报**（标签未清不等于失败：仍被其他片共阻断就保留；只剩本片阻断的应被清掉）；`selfhost_heap.py` 峰值 ≤48.5% 且相对片前增量 ≤100k + `heap_phase_probe.py` 阶段/站点表；`gate_fast.sh f3a5` 六类 |
| 5-5/5-6 | 落账（`progress-ledger.json` 新条 + 看板叙述 + 分类报告 + 本页）+ 独立提交 | `src_sha256_16`/`lines`/`heap_peak_tryte` 入账；不混其他批 |

## 三、门禁（每片必带）

| 门 | 判据 | 失败处置 |
|---|---|---|
| diffid | 48/0 + 4/4 + ASan/UBSan 0 | 立即回滚 |
| L3 | stage1/2 各 29/0 + 固定点 PASS | 立即回滚 |
| `hir_dual` | 全绿 + 逐例 `ir>0` 启用断言 + mode 0 的 `ir==0` 防真空 | 立即回滚 |
| `std_lock` | 215/0（含 L14）；verify/spec/ownership 31/14/22 | 修锁不回滚（除非结构性破） |
| 堆 | **绝对峰值 ≤48.5%**（49% 暂停带留 0.5% 缓冲；当前 F3-a-32 后 42.77% = 21,499,596，余量 3,130,798）；每片增量预算按**片前实测峰值**比较：GLOBAL-ARRAY/CALL-POS ≤100k、ADDR-AGG 每批 ≤500k（不用「46.66% 基线 + 增量」口径）；`heap_phase_probe.py` 与 `selfhost_heap.py` 同批跑、读数入账 | 增量 >100k（或超批预算）**立即停**，先跑 `heap_phase_probe` 看是不是新的大请求跨空洞边界，按 G-ALLOC-CLIFF 处理，不硬上；撞带同 |
| 快车道 | `sh tools/gate_fast.sh <tag>` 六类全绿（类型/VMT/diffid/堆/契约锁/格式） | 红即停 |
| 全量 | 只在推送前（pre-push 钩子按变更面分流）或同步点 | — |

**持续生效的规则**：G-NOT-VACUOUS（双轨两侧各走各的路；变异必真红）；G-SCOPE-TIMING（谓词/钩子与 `CG.CUR_SCOPE` 同步，单语句块由 `hir_body_stmt` 解包）；G-ALLOC-CLIFF（>64KB 单次请求先评估、记录 `margin_min`/`grew_n`、不依赖刚好的空洞）；G-BRK-MONOTONIC（guest `brk` 只增不减，先占后放无效，降堆只在峰值前请求上做）；预算三类数字不得混用。

## 四、更新规则

1. 每片提交前：更新本页「现场指针」、看板 M3-08 行与该片叙述段、账本末条、`docs/arch/x1-fallback-classify.md`（重测段）。
2. 每片之后：重跑 `tools/x1_fallback_classify.py`，按实测边际决定下一片（不沿用旧贪心顺序）。
3. 结构性决定（新规则/新不变量）→ `docs/hard-gates.md` / `docs/INVARIANTS.md` 同批入册。
4. 论文级/跨线复盘 → `docs/arch/parallel-retro-s3.md`（S3）与 `docs/PUSH-SEGMENT-*.md`（推送边界）。
5. 提交信息正文按 `docs/TRIRV-PLATFORM-AND-BOOTSTRAP.md` §0.1 惯例；本地提交用 `--no-verify`，推送由 pre-push 跑全量。
