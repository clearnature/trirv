# A1 审计报告：seed guest strlen 调用返回垃圾（OOM 根因链）
2026-12-30，tcc-40，tree-fb5ac78191bd0470

## 结论
host 链接层的"strlen 符号绑定错误"假设**证伪**；缺陷收窄为：
**tccpp.c cstr_cat → strlen 调用点在 binary_int 方言下的调用序列/参数传递
（a2=len=-1 或返回值读取）产生垃圾**，与 B1（_BinInt 窄化/参数族 8 例）、
B2（_BitInt(4) 窄化 -4≠-7）、fcvt_roundtrip（binary_int 下 long double
常量 rodata 编码成 ±2.33×3^628）同属"binary_int 方言下 _BinInt(32) 字语义"
根因族，建议统一立项（binary_int 语义域审计），非零敲碎打可修。

## 证据链（全部实测）
1. host 链接层证伪：26040 条文本补丁全量 dump——0 非 4 对齐、0 真 2 槽重叠
   （kind 区分 JAL_SLOT=1 槽 / LUI_ABS=2 槽）、44 个 strlen 补丁 tgt 一致
   =709288（strlen 唯一定义，port_rt.c，by-name 解析 elf_idx=0→idx=2994）。
2. guest 反汇编：cstr_cat 调用点 JAL（imm=174642）→ 恰好 strlen@710124 ✓；
   strlen prolog（SW/SW/ADDI x8,x2+56/ADDI x2,x2+40）✓。
3. 运行时：strlen 入口可达（SLENDBG 标记×5）；cstr_cat 内
   `len = strlen(str)+1+(-1)` = -1379913776，而紧随其后的
   `strlen(str)` 重调用 = 18 正确、str[18]=0 完好——
   同一函数同一指针两次调用结果不同 ⇒ 该调用点的调用序列（参数 a0/a2
   寄存器约定）在 binary_int 下被破坏，strlen 本体无恙。
4. 旁证：libtcc.c strlen 探针（"/usr"→4）正确 = 同一 strlen 符号在另一
   调用点正确。→ 调用点相关，与符号绑定无关。

## 复现
TRV_BINARY_INT=1 trirv-tcc（seed 同 flags）编译任意含 cstr_cat 的程序
（即 build_selfhost.sh --seed），运行至 tcc_set_output_type 即 OOM
（malloc n=1793657727 / need=224207218 字）。

## 建议下一步
guest 反汇编 tcc_split_path 完整函数体（本次已证实 JAL/参数 LW 指令无误，
需继续追 a2=-1 常量装载与其后的寄存器存活），或以 binary_int 语义域
（_BinInt(32) 常量装载/参数传递/窄化）统一审计。

## 追加实证（2026-12-30 二轮，A1_DUMP 全补丁 dump）
cstr_cat 体 [11300,11800] 补丁序列（binary_int 编译，seed40）：
```
11308 __bin_canon   11324 tcc_realloc
11472 __bin_cmps    11500 strlen     ← 仅 debug 块的 sl2 调用有补丁
11512 __bin_add     11524 __bin_canon
11536 __bin_add     11548 __bin_canon
11572 __bin_add     11584 __bin_canon
11612 __bin_cmps    11636 cstr_realloc
11672 __bin_to_native  11704 __bin_mul
11716 __bin_canon   11732 memmove
```
**11424（cstr_cat 起）至 11472 之间零补丁**：源码第一处
`len = strlen(str)+1+len` 的 strlen 调用被发射为 **间接 JALR（无地址
装载、无补丁）**——gcall_or_jmp 走了 `vtop->r < VT_CONST` 寄存器路径，
而该寄存器的地址装载（tri_lui_load → LUI_ABS 补丁）缺失 → JALR 跳
残留寄存器 → strlen"返回"垃圾 → cstr.size 污染 → 1.79GB 野 malloc。
（debug 块的 sl2=11500 调用点有正常 strlen 补丁，故二次调用正确。）

## 修复方向（P0-1 接力者）
tri-gen gcall_or_jmp：binary_int 下 BinInt 混合表达式的函数调用被归入
寄存器间接路径且地址装载补丁缺失。需审计 gexpr/gen_binop 对调用结果
操作数的 gv 路径，或 gcall_or_jmp 对 `vtop->r < VT_CONST && VT_SYM`
的组合补挂 LUI_ABS 补丁。最小复现：binary_int 下
`int len = strlen("abc") + 1 + len_param;` 形态。

---

## 终局定性（2026-12-30 15:0x，tcc-40 三轮递进取证后）

1. 绑定层证伪维持：26,040 条补丁 0 非对齐、0 真 2 槽重叠、44 个 strlen 补丁 tgt 一致。
2. cstr_cat 调用点 JAL_SLOT 补丁正确（out[7309]=JAL −4453 → cstr_cat@11424）——"调用序列破坏"假设亦证伪。
3. 运行时指针追踪实锤：strlen 5 次调用中 3 次收到越界指针 67042848/67042816 = 4×(16760712/16760704)（>16MiB 上界），head 字节 [11,10,11,4] 为三值 word 的 tryte 字节（非 ASCII）→ 永不见 NUL → 垃圾返回 → cstr.size 污染 → malloc(1.79GB) OOM。
4. **定性：tryte 地址被 ×4 二次换算**（word/tryte 单位混淆 + binary_c char=2-tryte 步长双重应用）。port_rt.c/mem_bytes.c 字符串/指针操作按旧 1-tryte-char 模型编写，与 binary_c 桥接不匹配。45 时代旧 seed 产物 OOM 逐字节同现象 → **预存在缺陷，非 trit-40 迁移回归**。
5. 修复路径（独立 P0）：port_rt.c 全套字符串函数按 binary_c char 模型重写，或改链 bchar_libc.c 系（mem_bytes 的 mem* 排他约定一并处理）；fcvt_roundtrip（long double rodata ±2.33×3^628）同属 binary_c 桥接族，随本立项覆盖。

---

## W2 阶段记录（2026-12-30，用户裁决 W2→W1→W3 串行）

已落盘（域安全修复，不动 expr_const 域守卫）：
- tccpp.c：TRI_BIG_MOD=(3^40-1)+1（域外常量）→ TRI_BIG_MAX=3^40-1，消费点 MOD-(1+t) ≡ MAX-t 等价改写；
- tccgen.c：TRI_FOLD_MOD 同形 → TRI_FOLD_MAX + tri_fold_mod() 运行期合成（lazy，u128 域内）。

binary_int 模式 seed 构建 rc=0（760044B）✓——W2 的 binary_int 侧已闭合；
native 模式（无 -D__TRIRV_BINARY__）仍红于第二层：expr_const32 拒 val=-558778513335778557
(hex 0xf83ed1e714800303，报点 tccpp.c:82)，为折叠产物而非源码字面量——未再深挖（熔断纪律），
留 W2-native 后续工作包（新会话专攻，调试方法=tccgen expr_const 处打印 val/wc 即可复现）。
