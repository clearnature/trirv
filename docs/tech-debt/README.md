# 技术债与放宽台账（`docs/tech-debt/`）

职责：放置**技术债登记、已知放宽/基线台账**。它们是放行与管理依据，不是“已修好”的证明；消费方（测试/工具）按路径读取时，移动文件必须同批改消费方。

| 文件 | 内容 | 消费方/备注 |
|---|---|---|
| [`base-a2-v2-exposure.md`](base-a2-v2-exposure.md) | BASE-A2 v2 暴露清单（`legacy_strip_source` 修复后新显露 78 处） | 与 `docs/arch/unsafe-surface.md` 的 v2 扫描口径配套；具体门禁见 `tests/unsafe_block_lock.py` |
| [`lsan-leaks-ubuntu.md`](lsan-leaks-ubuntu.md) | Linux LSan 泄漏台账（Ubuntu + Clang 23 + glibc） | `tests/lsan_audit.py` 读取的机器可读台账（已知泄漏放行） |

现行口径/总索引见 [`../README.md`](../README.md)；门禁规则见 [`../hard-gates.md`](../hard-gates.md)。新增台账先登记此表，并在对应测试/工具注释里标注读取路径。
