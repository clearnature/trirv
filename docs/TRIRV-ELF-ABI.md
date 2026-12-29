# TriRV ELF64 ET_REL 对象 ABI（R6，2026-12-04）


> **ADR-01 v2 字长修订注记（2026-12-29）**：XLEN 已由 45 trit 冻结为 **40 trit**（tryte/word 9→8、MOD 3^45→3^40、TF40→TF40 重推），冻结参数表与影响面盘点见 `docs/ADR-01-v2-trit40.md`、`docs/trit40-inventory.md`。本文中 45-trit / 9 tryte / 3^45 等表述属 trit-45 时期历史叙述，暂不改写；凡涉及现行参数处一律以 ADR-01 v2 为准。

## 1. 定位

- `trirv-tcc -c -o X.o`：输出 **ELF64 ET_REL** TriRV 自定义对象；
- `.trvo`：TriRV 原生 TRVOBJ v2（自举/并行链使用）；
- `.elf`：由完整镜像生成的最终 ELF 检查镜像（非 VM 直载）；
- 本链接器 `tri_link_driver` 可直接读取 `.o`/`.elf`/`.trvo` 并链接为 TRV1。

`e_machine = 243` 暂用 EM_RISCV 占位；TriRV 尚无注册号。

## 2. 对象布局

```
.text        SHT_PROGBITS, AX, align 4, 4-tryte 指令字（20 trit）
.rodata      SHT_PROGBITS, A
.data        SHT_PROGBITS, WA
.bss         SHT_NOBITS, WA
.symtab      Elf64_Sym，null + 全部 local/global/UNDEF
.strtab      符号名
.shstrtab    节名
.rela.text   Elf64_Rela
.rela.rodata Elf64_Rela
.rela.data   Elf64_Rela
```

符号：`st_value` 为节内 tryte 偏移；`st_shndx` 映射到上述节。

## 3. 重定位编码

`r_info = (symbol_index << 32) | type`：

| type | 含义 |
|---:|---|
| `0x100 \| (1<<5) \| rd` | LUI 绝对地址补丁（rd 5 trit） |
| `0x100 \| (2<<5) \| rd` | JAL 槽偏移补丁（rd 5 trit） |
| `3` | 数据指针（9 tryte base-243） |
| `4` | 数据 32 位（保留） |

`r_offset` 为节内偏移；`r_addend` 为符号加数。custom type 在 GNU
`readelf` 中显示 `Unknown`，这是未注册 ABI 的预期行为；本仓库
`tests/tcc_elfobj.py` 用自有 parser 验证，`llvm-readelf` 可识别
ELF 头/节/symtab/`.rela` 结构。

## 4. 验证

- `tests/tcc_elfobj.py`：
  - `-c .o` 无 main 可生成；
  - `.text/.rela.text/.data/.symtab/...` 存在；
  - 两个对象 `tri-tcc -o prog a.o b.o` 链接执行 exit 49；
  - `llvm-readelf -h -S -s -r` 结构检查（人工/外部证据）。
- `.elf` 最终镜像仍由 `tests/tcc_writer.py` 覆盖。

## 5. 未完成的外部互操作

- e_machine 未注册、reloc type 未提交标准；
- 未实现外部 ELF loader / GNU ld 兼容；
- 若这些成为发布要求，需要单独的 ELF 标准 ABI 与 loader 项目。
