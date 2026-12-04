# P8 复核：自有 ELF psABI/loader 与 C23/libc 剩余清单（2026-12-04）

## 1. 结论（一页）

| 项 | 状态 | 证据 |
|---|---|---|
| TriRV 自有 ELF64 ET_REL writer | **闭环** | `tests/trirv_tcc_elfobj.py` PASS；`trirv_tcc_writer.py` PASS |
| TriRV ELF64 ET_REL reader/linker | **闭环** | 两对象链接执行 exit 49；`.o`/`.trvo` 可混合链接 |
| 自有 psABI 结构合法性 | **通过结构检查** | `llvm-readelf` 识别 ELF64/REL/RISC-V(243)/节/symtab/rela |
| ET_EXEC + VM 直接 ELF loader | **未实现，非主线目标** | VM 仅加载 TRV1/TRV2；`.elf` 是检查镜像 |
| 外部 GNU ld/loader 互操作 | **非目标** | e_machine 未注册、reloc type 自定义（readelf 显示 Unknown） |
| C23 目标集（tri-tcc 第二列） | **18/18 PASS** | `tools/c11_c23_probe.py --strict` |
| C23（trirv_cc 主线） | **0/10，缺口清单已固化** | 见 §3.2 |
| c-testsuite | **196 PASS + 24 精确分类 / 0 unexpected** | `tests/c_testsuite_expectations.json` |
| guest libc/ABI 基础 | **通过现有门禁** | musl 48/48、crt 29/29、real musl 11/11、guest ABI 11/11 |

P8 的“复核”结论：**自有 ELF 对象/链接闭环与 tri-tcc C23 目标集已收；
ET_EXEC/VM ELF loader、外部 GNU 互操作、trirv_cc C23 与 libc 剩余项
是明确的后续/非目标清单，不是未审计的黑洞。**

## 2. 自有 ELF psABI / loader

### 2.1 已闭环

```bash
python3 tests/trirv_tcc_elfobj.py     # ELF ET_REL 对象 + reader/linker
python3 tests/trirv_tcc_writer.py     # TRV1 与 ELF 同源双 writer
```

- `-c -o X.o` 无 `main` 也可生成 ET_REL；
- `.text/.rodata/.data/.bss/.symtab/.strtab/.shstrtab/.rela.*` 齐全；
- 两个 `.o` 经 `tri-tcc a.o b.o` 链接后 VM 执行 exit 49；
- `.text` 与 TRV 指令体逐字节一致（writer 契约）。

`llvm-readelf -h -S -s -r` 实测（`tmp/p8/a.o`）：

```
Type: REL (Relocatable file)   Machine: RISC-V   （e_machine=243 占位）
.text PROGBITS AX align4; .data WA; .symtab/.strtab/.shstrtab;
.rela.text 1 entry，Type=Unknown（TriRV 自定义 reloc）
```

### 2.2 未实现 / 非目标

- **ET_EXEC + VM 直接加载 ELF**：VM 只认 `TRV1`/`TRV2`；`.elf`
  当前是 ET_REL 检查/后续 loader 产物，不是执行格式。
  原因：TriRV 自有 psABI 尚未注册 e_machine/reloc；先把 ET_REL +
  本链接器（输出 TRV1）作为执行闭环，避免同时冻结两套可执行格式。
- **外部 GNU ET_REL 互操作**：GNU `ld` 不认识 e_machine=243 与
  custom reloc；`readelf` 显示 `Unknown` 是未注册 ABI 的预期行为。
  该能力需外部标准注册/工具链支持，单仓库不能单方面完成，列为非目标。
- **自有 loader 若要做**：入口应是“自有 ELF ET_EXEC → TRV1 映射”
  的 host 工具，或 VM 增加 ELF program-header 加载器；需先冻结
  e_machine/reloc/段权限，当前不阻塞主线。

## 3. C23 清单

### 3.1 tri-tcc 第二列（目标集）

```bash
python3 tools/c11_c23_probe.py --strict
# C11/C23 目标集: 18 PASS / 0 FAIL
```

已覆盖：`_Static_assert`、`_Generic`、`_Alignas/_Alignof`、匿名
struct/union、灵活数组成员、指定初始化、复合字面量、`typeof`、
`typeof_unqual`、`nullptr`、数字分隔符、二进制字面量、C23 关键字、
`_BitInt(N≤64)`。

显式拒绝（按契约）：`_Complex`（tri-tcc）、`_BitInt(N>64)`、
`_Alignas` 降低对齐。C23 自举仍是独立实验档（`-std=c23`），不混入
当前固定点基线。

### 3.2 trirv_cc 主线（实测缺口）

同一组构造在 `cc/bin/trirv_cc` 上实测（2026-12-04）：

| 特性 | 结果 |
|---|---|
| `_Static_assert` | 未实现（按普通调用链接失败） |
| `_Generic` | 解析失败 |
| `_Alignas` / `_Alignof` | 解析失败 |
| `nullptr` | 未声明标识符 |
| `typeof` / `typeof_unqual` | 解析失败 |
| `constexpr` 对象 | 解析失败 |
| `1'000` 数字分隔符 | 解析失败 |
| `0b101` 二进制字面量 | 词法拆成 `0`+`b101` |
| `[[nodiscard]]` | 解析失败 |
| `_Atomic` | 解析失败 |

结论：**C23 目标集当前由 tri-tcc 第二列承担；trirv_cc 主线 C23 是
后续清单（P8.1 backlog），不得用“语法接受”冒充。** 主线已有 C11/C23
外的基础 C89/C99 子集、VLA（P3）、`_Complex` 加减轻量（P5）。

## 4. libc 剩余清单

c-testsuite 5c727565（220 例）：

- 196 PASS；
- 24 精确分类（0 unexpected）：
  - `target_model_diff` 7：三值位运算/移位目标模型差异；
  - `honest_reject` 2：诚实拒绝；
  - `libc_gap` 10：浮点 printf/数学、FILE 读写、wchar 等；
  - `host_abi_assumption` 5：宿主 ABI 假设。

已通过的大型 libc/ABI 面：musl+busybox 48/48、crt0+musl 29/29、
真 musl 源码 11/11、musl string 7/7、guest ABI（setjmp/va_list/
malloc/qsort/include）11/11、read8/fread8 二进制读。

`libc_gap` 的 10 例是后续清单，不代表编译器/ABI 回归；逐例状态以
`tests/c_testsuite_expectations.json` 为准（runner：
`tools/c99_corpus.py`，门禁：`tests/trirv_c99_corpus.py`）。

## 5. P8 退出判定

- **已完成**：自有 ELF ET_REL psABI 结构 + reader/linker 闭环；
  tri-tcc C23 目标集 18/18；C23 trirv_cc 缺口与 libc 24 分类清单入档。
- **非目标（不阻塞）**：外部 GNU ELF ld/loader 互操作；ET_EXEC 直接
  VM 加载；trirv_cc C23 全特性；`libc_gap` 中涉及宿主 ABI/浮点
  printf/wchar 的用例。
- **可选后续**：ET_EXEC loader 单独立项；trirv_cc C23 逐项实现；
  按 `tests/c_testsuite_expectations.json` 收缩 libc 分类。

复现：

```bash
python3 tests/trirv_tcc_elfobj.py
python3 tests/trirv_tcc_writer.py
python3 tools/c11_c23_probe.py --strict
python3 tests/trirv_c99_corpus.py
python3 tests/run_all_tests.py --jobs 4     # 154 套
```
