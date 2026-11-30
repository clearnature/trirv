# TriRV 二进制读 ABI（octet ↔ 2 tryte）

> 0.1.36。对应 8-bit 视图层读通道；写通道已在 0.1.20（`write8`）落地。

## 1. 问题

guest `char` 是 1 tryte（0..242），**无法无损容纳 octet 243..255**。
标准 C 的 `fread(void *p, size_t size, size_t n, FILE*)` 以 1 tryte/byte
写入目标缓冲，因此在二进制文件上对 243..255 必然损坏。不能用
`char` 缓冲假装 8-bit。

## 2. 唯一无损表示

每个 octet `o` 编码为两个 tryte：

```
[lo, hi] = [o % 243, o / 243]        # hi ∈ {0,1}
o = lo + 243 * hi
```

这与 VM `write8`/`read8` 及 TRV 容器头部编码一致。

## 3. syscall

| 号 | 名称 | 参数 | 语义 |
|---|---|---|---|
| 5000 | `read8(fd, buf, n)` | fd=0 stdin / fd≥3 vdisk 文件 | 读至多 n octets，每 octet 写 2 trytes；返回 octet 数 |
| 5001 | `write8(fd, buf, n)` | fd=1/2 标准输出/错误，fd≥3 文件 | 每 2 trytes 解 1 octet 写出 |

- fd≥3 的路径仍来自沙箱 `openat`，不扩大访问面。
- 双 VM（C/PyVM）必须同构：文件通道、部分读、EOF 返回 0、错误 -5。

## 4. guest stdio

- **`fgetc`**：`"rb"` 下内部 `read8` 1 octet 并解码为 0..255 的 int；
  EOF 返回 `-1`。文本模式保持 1 tryte 行为。
- **`fread8(FILE *f, void *p, int n_octets)`**（guest 扩展）：
  读至多 n octets，按 `[lo,hi]` 对写入 `p`（调用方须分配 `2*n` 字节），
  返回 octet 数；不足 n 置 EOF。这是二进制块读的唯一无损 API。
- **`fread`**：文本语义不变；二进制模式**不应期望 243..255 无损**
  （1 tryte/byte 的结构性限制），完整 octets 请用 `fread8`。
- `fwrite` 对称：guest char 0..242 逐 octet 写；写 243..255 用
  `fputc(int)`（内部走 `[lo,hi]`）。

## 5. 验收

`tests/trirv_cc_binread.py`：宿主文件字节 0..255 →
`fgetc` 逐 octet 校验 + `fread8` 2-tryte 回解 + EOF；
C VM、PyVM、trirv_cc 与 tri-tcc 第二列（syscall shim）全过。
