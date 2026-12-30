# P0-1 模型注记：binary_c 字符/指针模型（trit-40 seed 桥接）
2026-12-30，tcc-40。先注记后动代码（VMT stride 教训）。

## 1. guest binary_c 档的存储模型（TRV_BINARY_INT=1 / -D__TRIRV_BINARY__=1）
- `char` = _BinChar，**size = 2 tryte**（8-bit 值 0..255 需 2 tryte 承载；
  mem_bytes.c 头注与 tcc binchar 映射一致）。
- `char*` 指针算术：`p + n` = **n×2 tryte**（编译器按元素尺寸换算）。
- `s[n]` 读/写：自动按 2-tryte 步长取第 n 个字符——**任何用 `s[n]` 形态
  写的字符串函数（strlen/strcpy/strcmp…）步长自动正确，与实现无关**。
- `int` = _BinInt(32)，size = 8 tryte；`int*` +1 = +8 tryte。
- 指针值本身 = 40-trit word = tryte 地址（无额外换算）。

## 2. word↔tryte 换算点（出错面）
- malloc 块：`tri_need(n) = align8(n)/8 + 2`——**n 的单位必须是 char 数**
  （不是 tryte 数）才能满足"n 字节 + 2 字头（word）"。binary_c 下
  sizeof(char)=2 ⇒ n 个 char 占 2n tryte；现 tri_need 按 n/8 算 = 少算
  一半 ⇒ 块数据区截半 ⇒ strcpy 写越界 ⇒ 踩坏后续块/相邻串。
- `mem_bytes.c` mem*：按 **1-tryte 单位**循环（__tryte）——对 binary_c
  的 char 串（2-tryte/char）只搬一半 ⇒ 字符串截断/读错。
- 栈/帧偏移：编译器按各自类型尺寸生成，无需手改。

## 3. seed OOM 复盘套用
tcc_set_lib_path → strdup(malloc(19))：19 个 char 应占 38 tryte + 2 字头
×8 = 16 tryte ⇒ 块应 54 tryte；现 tri_need(19)=19/8+2=4 字=32 tryte，
数据区仅 16 tryte ⇒ strcpy 写 19 char=38 tryte 越界 22 tryte ⇒
踩坏后续块头/相邻串 ⇒ 后续 strlen 得垃圾指针 → cstr_cat 的 strlen
返回垃圾 → cstr.size 污染 → malloc(1.79GB) OOM。
（注：4×16760712 垃圾指针 = 被踩块头的字序列误作指针，×4 为 word→tryte
 换算残迹。）

## 4. 修复裁决
- **路径 A'（最小）**：`tri_need`/malloc 按 char 尺寸×2 换算块大小；
  `mem_bytes.c` mem* 改 **char 步长**（char* 循环，2-tryte/char）。
- port_rt.c / libc.c 的字符串函数（s[n] 形态）**不改**（步长自动）。
- mem_bytes ↔ bchar_libc mem* 排他约定保持（-D__TRIRV_MEM_BYTES__ 排除）。
