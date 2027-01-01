# 归档文档（`docs/archive/`）

状态：**归档区（2027-01-01 建立）**
这里的文档**已完成、被取代或是一次性证据**，保留只为追溯，不再作为现行契约维护。现行口径看 [`../isa/`](../isa/README.md)、[`../DECISIONS.md`](../DECISIONS.md)、[`../hard-gates.md`](../hard-gates.md) 与实现源码。

规则：
1. 归档文档尽量保持原文与文件名（便于 commit/链接检索）；不再更新结论；若要更正，在现行文档/本索引加说明。
2. 引用归档文档时用相对路径 `docs/archive/...`；不要把它当作“已实现/当前规范”的证据，除非同时核对代码与现行测试。
3. 恢复维护/重新启用：先从归档移回对应专题目录，补充新状态与依据，再在总索引 `../README.md` §五登记。

归档判据与迁移规则见 [`../README.md`](../README.md) §3.3/§3.4。

## 分组

| 目录 | 内容 | 说明 |
|---|---|---|
| [`push-segments/`](push-segments/) | 推送段记录（51） | 按序号保留 2026-12-14..2026-12-22 的推送/收尾记录；含每段改动、验收与提交。 |
| [`handoffs/`](handoffs/) | 工作交接（2） | 会话交接/移交给下一轮的历史记录。 |
| [`audits/`](audits/) | 已完成审计/报告（5） | 一次性审计与外部语料报告：A1 strlen、P8、TCC 进制中立性、C99 语料。 |
| [`snapshots/`](snapshots/) | 历史快照（2） | 覆盖率/指令覆盖矩阵快照；非最新口径，现行读数见对应代码/门禁。 |
| [`abi/`](abi/) | 已完成/早期 ABI 规范（2） | 早期 ABI 设计；现行 ABI 见 `docs/isa/trirv-unified-memory-abi.md`、`docs/isa/TRIRV-ELF-ABI.md`。 |

## 推送段记录（51） — `push-segments/`

按序号保留 2026-12-14..2026-12-22 的推送/收尾记录；含每段改动、验收与提交。

| 文件 | 标题 |
|---|---|
| [PUSH-SEGMENT-1.md](push-segments/PUSH-SEGMENT-1.md) | 第一段推送清单（已推送，2026-12-14） |
| [PUSH-SEGMENT-2.md](push-segments/PUSH-SEGMENT-2.md) | 第二段推送记录（2026-12-14，Wave 1–3） |
| [PUSH-SEGMENT-3.md](push-segments/PUSH-SEGMENT-3.md) | 第三段推送记录（2026-12-14，M3-06 与并行第二程） |
| [PUSH-SEGMENT-4.md](push-segments/PUSH-SEGMENT-4.md) | 第四段推送记录（2026-12-15，F2-b / F3-a 语句 IR 与分配悬崖规则） |
| [PUSH-SEGMENT-5.md](push-segments/PUSH-SEGMENT-5.md) | 第五段推送记录（2026-12-15，F3-a 十三片 / F3-b 三片 / 降堆批 / S3 复盘） |
| [PUSH-SEGMENT-6.md](push-segments/PUSH-SEGMENT-6.md) | 第六段推送记录（2026-12-15，只读降堆审计 / A1·A2 回滚 / G-BRK-MONOTONIC / P2 RECF slab 视图） |
| [PUSH-SEGMENT-7.md](push-segments/PUSH-SEGMENT-7.md) | 第七段推送记录（2026-12-15/16，线程文档 / M4 状态校准 / F3-a-14 GLOBAL-ARRAY） |
| [PUSH-SEGMENT-8.md](push-segments/PUSH-SEGMENT-8.md) | 第八段推送记录（2026-12-16，GLOBAL-UNKNOWN / REC_SLAB 悬崖修复 / SMALL 盘点 / SMALL-1） |
| [PUSH-SEGMENT-9.md](push-segments/PUSH-SEGMENT-9.md) | 第九段推送记录（2026-12-16，CALL-POS / SMALL-3） |
| [PUSH-SEGMENT-10.md](push-segments/PUSH-SEGMENT-10.md) | 第十段推送记录（2026-12-16，SMALL-4 间接调用） |
| [PUSH-SEGMENT-11.md](push-segments/PUSH-SEGMENT-11.md) | 第十一段推送记录（2026-12-16，SMALL-2 成员显式自赋值） |
| [PUSH-SEGMENT-12.md](push-segments/PUSH-SEGMENT-12.md) | 第十二段推送记录（2026-12-16，TERNARY 值语境三目 + 谓词闭包根修） |
| [PUSH-SEGMENT-13.md](push-segments/PUSH-SEGMENT-13.md) | 第十三段推送记录（2026-12-16，DEREF-WRITE 解引用左值显式赋值） |
| [PUSH-SEGMENT-14.md](push-segments/PUSH-SEGMENT-14.md) | 第十四段推送记录（2026-12-16，FOR-CONT `for` 体内 `continue`） |
| [PUSH-SEGMENT-15.md](push-segments/PUSH-SEGMENT-15.md) | 第十五段推送记录（2026-12-16，AGG-ADDR 局部聚合体声明 + `&局部聚合体`） |
| [PUSH-SEGMENT-16.md](push-segments/PUSH-SEGMENT-16.md) | 第十六段推送记录（2026-12-16，SIZEOF 编译期折叠 `sizeof`） |
| [PUSH-SEGMENT-17.md](push-segments/PUSH-SEGMENT-17.md) | 第十七段推送记录（2026-12-16，ADDR-MEMBER-LOCAL `&局部结构体.成员`） |
| [PUSH-SEGMENT-18.md](push-segments/PUSH-SEGMENT-18.md) | 第十八段推送记录（2026-12-16，INDEX 运行期下标读写） |
| [PUSH-SEGMENT-19.md](push-segments/PUSH-SEGMENT-19.md) | 第十九段推送记录（2026-12-16，PTRINT-CAST 指针↔整数显式强转） |
| [PUSH-SEGMENT-20.md](push-segments/PUSH-SEGMENT-20.md) | 第二十段推送记录（2026-12-16/17，ARRAY-DECAY 数组名退化为首地址） |
| [PUSH-SEGMENT-21.md](push-segments/PUSH-SEGMENT-21.md) | 第二十一段推送记录（2026-12-17，CALL-ARG-GLOBAL 全局标量/指针作实参） |
| [PUSH-SEGMENT-22.md](push-segments/PUSH-SEGMENT-22.md) | 第二十二段推送记录（2026-12-17，ADDR-DEREF `&*p` 对解引用取地址） |
| [PUSH-SEGMENT-23.md](push-segments/PUSH-SEGMENT-23.md) | 第二十三段推送记录（2026-12-17，MEMBER-DOT-LOCAL 局部/形参结构体点号成员；X1 达 ≥95%） |
| [PUSH-SEGMENT-24.md](push-segments/PUSH-SEGMENT-24.md) | 第二十四段推送记录（2026-12-17，ABI-1a 显式聚合体拷贝赋值；X1-T0 预备 + RFC-M4-02 草案） |
| [PUSH-SEGMENT-25.md](push-segments/PUSH-SEGMENT-25.md) | 第二十五段推送记录（2026-12-17，X1-T0a `--hir` 唯一入口 + `hir_verify` 最小真实现 + T0a 楔子；G-NOT-VACUOUS `--red` 锚点修复） |
| [PUSH-SEGMENT-26.md](push-segments/PUSH-SEGMENT-26.md) | 第二十六段推送记录（2026-12-18，X1-T0b-1 + X1-T0b-2：HIR 1 模块装载器 + 通用 gen_func_hir + C++ 前端直出生产者两批 + 准入门禁 + 装载器形态检查；ADR-57 R-2 根因修复） |
| [PUSH-SEGMENT-27.md](push-segments/PUSH-SEGMENT-27.md) | 第二十七段推送记录（2026-12-18，X1-T0b-2 审计响应：C 前端四处缺陷根因修复 + 五条陈旧规则放宽 + leaf-ok 收口 + T0c 只读盘点；X1 覆盖 491 → 500/513 = 97.5%） |
| [PUSH-SEGMENT-28.md](push-segments/PUSH-SEGMENT-28.md) | 第二十八段推送记录（2026-12-18 深夜，T0c-2 三片收口 + 聚合体 ABI 重分类 + RFC-M4-03 草案 + 两处捷径双口径修复；X1 覆盖 491→502/513 = 97.9%） |
| [PUSH-SEGMENT-29.md](push-segments/PUSH-SEGMENT-29.md) | 第二十九段推送记录（2026-12-19，聚合体 ABI 批 A/B/C 收官：sret + 按值形参 + 局部/成员聚合体全形态字节恒等；X1 覆盖 502→510/513 = 99.4%） |
| [PUSH-SEGMENT-30.md](push-segments/PUSH-SEGMENT-30.md) | 第三十段推送记录（2026-12-19，X1-T1 单继承收官；拆两推的第 1 轮） |
| [PUSH-SEGMENT-31.md](push-segments/PUSH-SEGMENT-31.md) | 第三十一段推送记录（2026-12-19，RFC-M4-03 H_INCDEC；拆两推的第 2 轮——新节点独立推） |
| [PUSH-SEGMENT-32.md](push-segments/PUSH-SEGMENT-32.md) | 第三十二段推送记录（2026-12-19，X1-T1p char/bool 结构体成员） |
| [PUSH-SEGMENT-33.md](push-segments/PUSH-SEGMENT-33.md) | 第三十三段推送记录（2026-12-19，X1-test66 值位置复合赋值；X1 全覆盖收口） |
| [PUSH-SEGMENT-34.md](push-segments/PUSH-SEGMENT-34.md) | 第三十四段推送记录（2026-12-20，X1-T2-a 单继承虚表 / RTTI 直出 + 字节恒等契约纪律五机制） |
| [PUSH-SEGMENT-35.md](push-segments/PUSH-SEGMENT-35.md) | 第三十五段推送记录（2026-12-20，cc.c 发射器小批 ①② + 覆盖矩阵 ❓ 格子探针） |
| [PUSH-SEGMENT-36.md](push-segments/PUSH-SEGMENT-36.md) | 第三十六段推送记录（2026-12-20，X1-T2-b-0 模式 0 多基根修） |
| [PUSH-SEGMENT-37.md](push-segments/PUSH-SEGMENT-37.md) | 第三十七段推送记录（2026-12-20，X1-T2-b-0b + X1-T2-b-1 非虚多基直出） |
| [PUSH-SEGMENT-38.md](push-segments/PUSH-SEGMENT-38.md) | 第三十八段推送记录（2026-12-20，X1-T2-b-2a 非嵌套带虚多基直出 + 四个既有缺陷各自成笔 + M5 内核定位审计更正） |
| [PUSH-SEGMENT-39.md](push-segments/PUSH-SEGMENT-39.md) | 第三十九段推送记录（2026-12-20，「只沿位 0 链」族收尾：三笔误拒各自成笔） |
| [PUSH-SEGMENT-41.md](push-segments/PUSH-SEGMENT-41.md) | 第四十一段推送记录（2026-12-20，修复批次：C 前端 IR 路径 #103 / #104 / #105 / #106 + 文档收尾，四笔） |
| [PUSH-SEGMENT-42.md](push-segments/PUSH-SEGMENT-42.md) | 第四十二段推送记录（2026-12-21，W1.6 + W2.1 + W2.2 前四片 S1–S4 + 插队缺陷 #109 / #110：22 笔） |
| [PUSH-SEGMENT-43.md](push-segments/PUSH-SEGMENT-43.md) | 第四十三段推送记录（2026-12-21，插队缺陷 #107 DEF-LEX-ESCAPE-01：四笔 + diffid 基线前移 + 文档三笔） |
| [PUSH-SEGMENT-44.md](push-segments/PUSH-SEGMENT-44.md) | 第四十四段推送记录（2026-12-21，探针模型修正：tools 一笔 + 文档一笔） |
| [PUSH-SEGMENT-45.md](push-segments/PUSH-SEGMENT-45.md) | 第四十五段推送记录（2026-12-21，测试脚本路径纪律：红锁 + 修复 + 文档，三笔） |
| [PUSH-SEGMENT-46.md](push-segments/PUSH-SEGMENT-46.md) | 第四十六段推送记录（2026-12-21，W4.1 RFC 草案：实测结论与建议，单笔 docs-only） |
| [PUSH-SEGMENT-47.md](push-segments/PUSH-SEGMENT-47.md) | 第四十七段推送记录（2026-12-21，W4.1 细块视图：红锁 + 实现 + 文档 + 维护项，四笔） |
| [PUSH-SEGMENT-48.md](push-segments/PUSH-SEGMENT-48.md) | 第四十八段推送记录（2026-12-22，W2.4 M3 尾账批） |
| [PUSH-SEGMENT-49.md](push-segments/PUSH-SEGMENT-49.md) | 第四十九段推送记录（2026-12-22，W2.4-①b + BASE-A1） |
| [PUSH-SEGMENT-50.md](push-segments/PUSH-SEGMENT-50.md) | 第五十段推送记录（2026-12-22，W2.4-①c + BASE-A2/A3 + W3/W5 裁决落档） |
| [PUSH-SEGMENT-51.md](push-segments/PUSH-SEGMENT-51.md) | 第五十一段推送记录（2026-12-22，W5.1 token 段内存治理实现） |
| [PUSH-SEGMENT-52.md](push-segments/PUSH-SEGMENT-52.md) | 第五十二段记录（2026-12-22，W5.1a/W5.1b 分期落档 + W4.1 eager 红自证 + W2.4-1a 确认 + G2 许可） |

## 工作交接（2） — `handoffs/`

会话交接/移交给下一轮的历史记录。

| 文件 | 标题 |
|---|---|
| [HANDOFF-2026-11-22-ecvt.md](handoffs/HANDOFF-2026-11-22-ecvt.md) | 工作交接：ecvt 调用面批次（2026-11-22 会话收尾） |
| [HANDOFF-mul45-mod-fast.md](handoffs/HANDOFF-mul45-mod-fast.md) | 移交：mul45_mod_fast——45-trit MUL 无卷积快速取模（2026-12-29） |

## 已完成审计/报告（5） — `audits/`

一次性审计与外部语料报告：A1 strlen、P8、TCC 进制中立性、C99 语料。

| 文件 | 标题 |
|---|---|
| [C99-CORPUS-REPORT.md](audits/C99-CORPUS-REPORT.md) | c-testsuite single-exec 外部 C 语料报告（2026-12-04） |
| [P0-1-strlen-audit-round3.md](audits/P0-1-strlen-audit-round3.md) | A1 审计报告：seed guest strlen 调用返回垃圾（OOM 根因链） |
| [P0-1-strlen-audit.md](audits/P0-1-strlen-audit.md) | A1 审计报告：seed guest strlen 调用返回垃圾（OOM 根因链） |
| [P8-AUDIT.md](audits/P8-AUDIT.md) | P8 复核：自有 ELF psABI/loader 与 C23/libc 剩余清单（2026-12-04；§3 于 2026-12-05 更新） |
| [TCC-RADIX-AUDIT.md](audits/TCC-RADIX-AUDIT.md) | TCC 后端进制中立性审计（2026-12-01） |

## 历史快照（2） — `snapshots/`

覆盖率/指令覆盖矩阵快照；非最新口径，现行读数见对应代码/门禁。

| 文件 | 标题 |
|---|---|
| [COVERAGE_MATRIX.md](snapshots/COVERAGE_MATRIX.md) | 指令覆盖矩阵（批次 1.11 快照，2026-11-23） |
| [P2-STRICT-COVERAGE.md](snapshots/P2-STRICT-COVERAGE.md) | P2 strict 主路线覆盖率快照（2026-12-04） |

## 已完成/早期 ABI 规范（2） — `abi/`

早期 ABI 设计；现行 ABI 见 `docs/isa/trirv-unified-memory-abi.md`、`docs/isa/TRIRV-ELF-ABI.md`。

| 文件 | 标题 |
|---|---|
| [GUEST-ABI-PHASE-S-V.md](abi/GUEST-ABI-PHASE-S-V.md) | Guest ABI Phase S/V 与 A2/A3 收口（2026-12-03） |
| [ternary-abi-minimal.md](abi/ternary-abi-minimal.md) | ternary-abi-minimal |
