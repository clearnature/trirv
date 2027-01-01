# C 代码风格与格式硬门禁（CODING-STYLE）

2026-12-14 用户裁决。适用于编译器与前端两份 C 源码（`cc/`、`cpp/c/`）。风格不是建议，
是门禁：格式层由 `clang-format` / `tools/c_style_format.py` 机检，语法层由实现标准锁的词法锁管，
语义层由既有套件管。三层缺一不算绿。

依据：[平台宪章](TRIRV-PLATFORM-AND-BOOTSTRAP.md) §3（自举子集）、[蓝图](ARCH-ROUTE-B-BLUEPRINT.md)、
[并行策略](M3-M4-PARALLEL.md) §十-6、实现标准锁（`tests/selfhost_std_lock.py`）。

## 一、四组硬规则

### R1 零非标准扩展

| 禁止 | 替代 |
|---|---|
| `__int128` / `__int128_t` / `unsigned __int128` | 高低两半结构体（字面量内核 `TrvDlOut.hi/lo`、契约 `HirWord.hi/lo`），或目标字 `tri_wide` |
| `typeof` / `__typeof__` / `typeof_unqual` | 显式写出类型；确需分派用 `_Generic` |
| 嵌套函数 | 文件内 `static` 函数 |
| 变长数组 | 堆上分配（`arena` 或 `malloc`），或定长上限 + 显式拒绝 |
| `__attribute__((...))` | 标准拼写：`_Noreturn`、`_Alignas`、`_Static_assert`；无标准对应物的不写 |
| `#pragma` 扩展 | 不写 |

在册例外（只减不增，标准锁红线③机检）：`cc/cc.c:527–528` 的 `tri_wide` / `tri_uw`
两行。清除需要把宽整数算术改成可移植实现，属逻辑改动，单独成批，不混进格式化。

### R2 格式

1. 缩进 4 空格，不用 Tab。
2. 左大括号不换行（K&R；函数、`struct`、`enum`、`if`、循环一律 `) {`）。
3. 条件与循环的单语句体必须带大括号：`if (x) y;` → `if (x) { y; }`。`else if` 链不重复套。
4. 二元运算符两侧各一个空格；逗号、分号之后一个空格；一元运算符与操作数之间不留空格。
5. 行宽不设上限，不折行（自举堆对行数敏感，见 §四）。

### R3 命名

| 类别 | 规则 | 例 |
|---|---|---|
| 函数、变量、形参、结构体字段 | `snake_case` | `hir_conv_classify`、`frame_slot` |
| 宏、枚举值、常量 | `SCREAMING_SNAKE_CASE` | `FUNC_LEN_CAP`、`H_S_IF`、`TQ_CONST` |
| typedef 类型 | CamelCase 或 `_t` 后缀 | `HirNode`、`HirSlot`、`Type` |
| 新接口前缀 | 沿现有族：`hir_*` / `Hir*` / `H_*`；`type_*` / `Type*` / `TY_*`；`CG.` / `SYM.`；`cpp_*` / `CType`（M4 期间 `CTY_*`） | —— |

不改名的存量：既有函数名与表名（`eval_r`、`gen_stmt_r`、`expr_type_adt` 等）保持原样，
改名等于大范围锚点重排，单独成批、不进格式化批。

### R4 禁隐式转换与魔法数字

1. 指针与整数之间必须显式强转（`(long)p`、`(char *)0`）。
2. 不把任意整数当布尔用：条件表达式里写比较（`if (n != 0)`），不用 `if (n)`。存量按批收敛，
   新代码零新增。
3. 除 `0`、`1` 外的字面量必须有名字：`enum`、`#define` 或 `const`。三进制结构常数（3 的幂、
   2187、9 tryte 字宽、45 trit 上限）一律宏或枚举，且注释写出来源。
4. `switch` 必须有 `default`；不得用 `default: break;` 掩盖未知种类——未知即报错。

## 一½、文件命名规范（2026-12-14 用户裁决）

**原则**：目录名 = 命名空间，文件名 = 模块名。文件名内不重复项目名。

| # | 规则 |
|---|---|
| 1 | 目录已经表达项目 / 子系统，文件名不再加项目前缀（`trirv_`、`triv_` 等） |
| 2 | 文件名小写 + 下划线分词，不用大写、不用连字符 |
| 3 | 编译器入口用 `cc.c`（不是 `main.c`），表明这是编译器入口 |
| 4 | 子模块文件用职责名（`lex.c`、`parse.c`、`sem.c`、`eval.c`、`emit.c`、`rec.c`、`asm.c`） |
| 5 | 库文件在库目录下直接叫功能名（`libc-musl/musl/strtod.c`） |
| 6 | 头文件名与 `.c` 同名（`type.c` ↔ `type.h`） |

反例：`cc/trirv_cc.c`（前缀冗余，历史名）、`cc/triv_declit.c`（前缀不一致，历史名）、
`cc/cc_v2.c`（版本号入文件名）。正例：`cc/cc.c`、`cc/lex.c`、`cc/type.c`。

**改名已全量完成**（`494443b` 核心、`510f5cd` 运行时/Python、`4b55d7f` tests / libc-musl / 根链接）：

- `trirv_` 项目前缀在**文件名中为 0**——含 `tests/` 238 个套件与 4 个白盒语料（文件名直接说职责：
  `cc_e2e.py`、`selfhost_l3.py`、`type_whitebox.c`）；
- `libc-musl/musl/`、`musl/arch/`、`musl/stdio/` 去掉目录级 `_tri`，文件去 `tri_` 前缀；
- 根目录兼容符号链接删除，仓内一律用真实路径。

**保留的 `tri`/`trit` 不是项目前缀**：`trit` 是三值数字的单位名（等同 `bit`，如 `p_trit_lab`、
`verify_trit`、`tritlogic`）；`tri-tcc` 与 `tri-isa.h` 是 ADR-17 冻结的第三方工具与生成的 ISA 头
（`tri_isa_guard` / `tri_musl_e2e` / `tri_tcc_e2e` 按它命名）。**二进制程序名**（`trirv_cc`、
`trirv_vm`、`tri-tcc`）不随源文件名改名。剩余只有 `cc/` 内部拆分（Wave 6，见
[`SPLIT-CC-PLAN.md`](SPLIT-CC-PLAN.md)）。

## 二、编译档

新代码与存量改动都按最严档自检，0 警告：

```sh
gcc  -std=c23 -pedantic -Wall -Wextra -Werror -I cpp/c/port_host -c cc/<file>.c
clang -std=c23 -pedantic -Wall -Wextra -Werror -I cpp/c/port_host -c cc/<file>.c
```

自举两列（`tri-tcc`、`trirv_cc`）仍按各自列的既有档位构建；严格档是宿主侧的第一道网，
不替代标准锁与 L3。

## 三、执行：三层防线

| 层 | 管什么 | 工具 | 触发 |
|---|---|---|---|
| 格式层 | 空格、大括号、缩进、命名外的排版 | 新文件：`clang-format --style=file --dry-run --Werror`；存量：`tools/c_style_format.py --check` | pre-commit（暂存文件）+ 快车道 ⑤ |
| 语法层 | 非标准扩展、禁词、函数行数、类型串棘轮 | `tests/selfhost_std_lock.py`（词法锁，扫全部 `cc/trirv_*.c/.h` 与依赖闭包） | 每次提交与快车道 |
| 语义层 | 产物恒等、转换、堆 | `tools/diffid.py`、`tools/gate_fast.sh`、L3、冷全量 | 快车道 / 同步点 / 里程碑 |

格式层「新文件强制、存量渐进」——不在一次提交里重排 16,444 行（见 §四）。

### 3.1 新文件（强制）

- 仓库根 `.clang-format`：LLVM 基底、4 空格、K&R、`InsertBraces`、不折行（`ColumnLimit: 0`）、
  不改注释换行、不对齐连续赋值与尾注释。
- 新源文件写完后先 `clang-format -i` 一次，再提交。pre-commit 对**新增**（`A`）的 `cc/`、`cpp/`
  下 `.c/.h` 自动跑 `--dry-run --Werror`；另有一张显式清单 `tools/clang_format_files.txt`
  管已经纳入格式门的文件（现含 `cc/hir.h`）。
- 仓里没有 `clang-format` 时该步打印 SKIP（本机 23.1.5 已装；CI 机器必须装，否则格式层失守）。

### 3.2 存量文件（渐进）

`cc/cc.c`（16,444 行）**不能**用 clang-format：按最小配置实跑后 25,336 行（+54%），
用标准锁自己的量法 `main` 718、`parse_program` 628、`lex` 504 行，三个函数新超 500 行硬上限。
过锁要拆函数=改逻辑。

改用 `tools/c_style_format.py`：只做三件事——单语句体补大括号、运算符/逗号/分号后补空格、
左大括号归位——**行数不变**。副本实测：补 2,228 对括号、行数 16,444 不变、token 证明通过
（去大括号后逐词相同）、严格编译诊断逐行相同、语料 55 个输入产物逐字节相同。

落地（FMT-01）作为**独立静态窗口批**，排在各并行波次之后（避免 46 个测试的锚点重映射与
两线改造互相踩踏）。落地内容：格式化 → 重映射 `tests/` 里读源码文本的 57 个套件（含 46 个
锚点变异）与标准锁 `FLOOR_SITES` / `TY_STRCHR` 行锚 → 账本新指纹 → 堆探针 → L3 → diffid →
标准锁 → 冷全量。新文件从出生起就过格式门，不欠新债。

## 四、为什么行数是硬约束（实测）

自举堆峰值对源码形状敏感（`trirv_heap_shape_cliff` 的教训）：源码每行约 2,400 tryte，
`Token` 63 tryte。行数 +54% 不是一个排版偏好问题，是把堆预算直接吃掉一大块，并撞 500 行
函数上限与堆暂停带。所以格式化的第一验收是**行数不变**，第二才是观感。

## 五、全仓扩展排查（2026-12-14 实测）

| 位置 | 状况 | 处置 |
|---|---|---|
| `cc/cc.c` | 仅 `:527–528` 两行 `tri_wide`（在册，词法锁红线③） | 逻辑批单独清除，不在格式化批 |
| `cpp/c/cpp_sema.h:80`、`cpp_lower.h:71`、`cpp_types.h:38` | 3 处 `__attribute__((noreturn))` | 改为 `_Noreturn`（trirv_cc 与 tri-tcc 均已识别），随 M4 W1a 落地 |
| `cc/hir.h` | v1 起草时曾用 `typedef __int128 HirWord;`，被标准锁打红（207/1） | 已改高低两半结构体，锁复跑 208/0 |
| `vm/c/vm.c` | 宿主模拟器全文件使用 128 位整数 | **待用户裁决**：不在自举集，改会拖慢模拟器；并行期不动 |
| `tinycc/` | 冻结列（ADR-17） | 不碰 |

## 六、新增文件清单（一次说清）

新建 C 文件时同时做四件事：

1. `clang-format -i`；
2. 加进 `tools/clang_format_files.txt`（若属长期纳管文件）；
3. 若文件会被 `trirv_cc` 编译（`cc/` 下、自举集内），按 R1 自检并跑标准锁——`cc/` 下新增
   `trirv_*.h/.c` 会自动进锁的扫描面；
4. 若是共享契约文件（`cc/type.[ch]`、`cc/hir.[ch]`），修改必须走
   [`docs/rfc/`](rfc/README.md)。

## 七、实施记录

| 日期 | 变更 | 证据 |
|---|---|---|
| 2026-12-14 | 立规；`.clang-format`、`tools/c_style_format.py` 落地；`cc/hir.h` 过首轮格式门 | `clang-format --dry-run --Werror cc/hir.h` rc=0；标准锁 208/0 |
