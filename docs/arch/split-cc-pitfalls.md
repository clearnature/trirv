# SPLIT-CC 避坑清单（2026-12-26）

> 目的：把 SPLIT-CC 迁移期实测到的「一碰就改产物 / 一碰就假绿」的坑固定在
> `docs/arch/`，后续抽公共头、改 include 顺序、迁 driver / fe_cpp 前先对照。

## 1. `__anonN` 匿名结构体序号悬崖（必须保持位置锚定）

- **现象**：`.trvo` 里匿名 typedef 的符号名 `struct __anonN` 按**解析序**分配。
  SPLIT-2c 2c-0 曾把 `LocVar/VmtVar/RecBlock/CgState` 与 `LinkState` 等匿名 typedef
  从原位提前到一个文件顶部公共头，导致后续 `__anonN` 整体偏移；实测
  `S:cc/cc.c` golden out 从 `a77de651…` 变为 `993c8f30…`（必须保住 out，不能重冻）。
- **规则**：
  1. 共享类型头必须**位置锚定**：`be_shared.h`（`cc/cc.c:44` 原位）、
     `be_cg_types.h`（原 CgState 块原位）、`be_link_types.h`（**保持 `be_asm.c`
     原 Label 位置，不提前到 cc.c 顶部**）、`be_standalone.h`（仅 standalone extern）。
  2. 任何「抽公共头 / 改 include 顺序 / 合并头文件」改动，先做
     `clang -std=c23 -E -P` unity 源文本 diff 或 golden out 比对；out 变即停手，
     不重冻、不静默接受。
  3. 新模块仍用「原位单次 `#include` + `TRV_*_UNITY` 包裹 standalone 分支」；
     不把匿名 typedef 搬出原物理位置。
- **参照**：`docs/arch/split-cc-be-codegen-design.md` §3.1（2c-0 实测记录）。

## 2. 其他迁移期实测坑（附记）

- `cc/cc.c` 的 unity 依赖必须带 `-I cc`：`cc/lex/lex_pp.c`、`cc/cg/*.c`、`cc/hir/*.c`
  以引号 include 根头（`wide.h`/`ctx.h`/`type.c` 等）；直接 `gcc cc/cc.c` 漏 `-I cc`
  会被陈旧二进制掩盖。
- 源码扫描测试优先走 `tests/_ccsrc.read_unity`；直接读 raw `cc/cc.c` 的锚点会在
  模块搬迁后失配（`is_enum_const_visible`、`init_str_check` 等实证）。
- 模块文件首行 `// clang-format off` 会被 `tools/hir_fallback_survey.py` 的
  `mask()` 行注释状态机吞掉后续行；`mask()` 已按行复位，新增扫描器勿假定无 `//`。
- standalone 编译失败不要靠 `-Wno-...` 放宽全局；用 `#ifndef TRV_*_UNITY` 内的
  `extern`/pragma 最小隔离（见 `cc/fe_c/fe_c.c`、`cc/hir/hir_loader.c`）。
