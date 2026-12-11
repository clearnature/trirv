# ADR-55：`ALND` 对齐侧表改堆上翻容（DEF-ALND-01）

- 状态：已落地（2026-12-11，批 5；用户裁决「二选一：扩容或硬失败，写 ADR」）
- 相关：`G-1` / `G-M3-3` / `INVARIANTS.md` G-1 表；架构页 `arch/m3-fixed-table-lifecycle.md`
- 机检：`tests/trirv_cc_alnd.py`（26 项 / `--red` 32）

## 上下文

局部声明的 `_Alignas` 侧表 `ALND` 用「声明节点 + 声明符下标」当键，值是需要保留的对齐量。
局部 static 提升为全局时由 `alnd_of` 取回、写进 `Global.align`，再在 `assign_glob_addrs` 里做
`addr = ceil(pos / align) * align`。它不给 `Node` 加字段（自举对结构布局敏感）。

旧实现是 `AlignDecl ALND[256]` + `if(SYM.NALND<256){ 写入 }`——**满了就不写**，
违反 G-1「定长表超限只有动态扩容或硬报错两条路」。实测：一个函数里 300 个
`_Alignas(18) static int`，第 257 个起被静默退回默认 9 对齐；VM 逐步取址判定在第 296 个失败。
这是静默错编——编译器既不报错，产物也不满足源码声明的对齐契约。

## 决策

取**堆上按需翻容**（与 DEF-PARAM-01 的 `VOLP` 同一模式），不取硬报错：

1. `sym_t.ALND` 从 `AlignDecl[256]` 改成 `AlignDecl *ALND`，加 `CAPALND` 与 `ALND_PEAK`。
2. `alnd_add` 在 `NALND >= CAPALND` 时 `realloc` 翻倍（首次 256）；内存不足走
   `cx_errorf("internal: _Alignas side table out of memory")`，绝不静默吞。
3. `ALND_PEAK` 只给 `TRV_TABLE_DEBUG` 观测——`ALND` 每个函数 hoist 后清尾
   （键是局部声明 `Node*`，随后 AST 释放会复用地址，跨函数留会误命中），所以 parse-end
   时 `NALND` 恒为 0，必须另存高水位才能看见超限。
4. `alnd_of` 的读法、`Global.align` 的落址规则、`SYM.NALND=0` 的清尾纪律**全部不动**。

## 为什么不选硬报错

`_Alignas` 的合法用法没有数量上限；256 是本实现的历史实现上限，不是语言能力边界。
报错会把合法 C 打红，与项目「合法 C 不许被门禁打红」的既定方向相反（`DEF-DECL-MIX-01`
按 PARTIAL、H-8 永不 REJECT 都是同一原则）。扩容在内存上可控：侧表元素只有三个标量，
翻倍到 512 / 1024 的成本远低于一次静默错编的排查代价。

## 后果与验收

- 源码：`cc/trirv_cc.c` 的 `sym_t`、`alnd_add`、`TRV_TABLE_DEBUG` 输出。
- 观测面：新字段 `ALND peak=N`；表行 `ALND=<NALND>/<CAPALND>`。
- 机检：`tests/trirv_cc_alnd.py` —— 8 / 256 / 257 / 300 / 513 个 `_Alignas(18)` static
  逐个用 `(&a / 18) * 18 == &a` 验地址（Python VM 实跑 `main` 返回值），峰值探针断言
  `ALND peak >= n` 与容量翻倍序列；降对齐请求仍必须被拒绝（扩容不放宽 C11 约束）。
- 红自证三例：扩容退回归定长 256（静默丢弃复现、`VM exit` 非 0）、摘掉真正换指针 + 涨容量
  的赋值、去掉 `ALND_PEAK` 更新（峰值观测失效）。每例先验「变异真的生效」。
- 堆：本笔只改侧表容量策略，不新增常驻结构；堆峰值由账本记录实测值。
