# M4-08 前置评估：`cpp/src` 退役的真实依赖面（2026-12-14）

结论先说：**现在不能退役 `cpp/src`。** 可行性报告 §五写的「只有两个文件引用 Python 前端」
不完整——真正的阻塞是 `cpp/transpiler.py` 作为 C 移植的**字节恒等 oracle** 被门禁使用。

## 一、实测依赖面（`grep -rIl 'cpp/src'`，排除冻结列）

| 文件 | 性质 | 退役影响 |
|---|---|---|
| `tools/audit_iter.py` | `sys.path.insert(0, ROOT + "/cpp/src")` | 审计工具；退役时改为直接读 `cpp/c` 或删除 |
| `cpp/transpiler.py` | 从 `cpp/src` 导入 parser/sema/lower | **阻塞项**：它是 `tests/cpp_cport_lower.py` 的对照产线 |
| `tests/cpp_cport_lower.py` | 经 `tools/lower_diff.sh` 调 `transpiler.py` vs `tricpp` 逐字节比对 | 退役后 oracle 消失 |
| `cpp/c/cpp_lexer.h`、`cpp/c/cpp_types.h` | 注释里指向前身 | 改注释 |
| `docs/*`（6 份） | 规划/历史 | 文档同步 |

`cpp/src` 本体 7 个模块（lexer/parser/sema/lower/emit/mangle/types），合计约 6.3k 行。

## 二、为什么 `transpiler.py` 是阻塞项

`lower_diff.sh` 的判据是「Python 原型产物 vs C 移植产物逐字节相同」。C 移植的字节恒等历史
全靠这条对照线；直接把 oracle 删掉，`cpp_cport_lower` 就只剩「自己和自己比」。
Golden 冻结物（`tests/golden/routeb-449962d.json`）只存**降级 C 的 SHA256**，能核对最终产物，
但不能定位差异来源。

## 三、建议的退役顺序（X1 之后，S3 之后）

1. **先冻结 oracle 输出**：把 130 条语料的 Python 降级 C 文本按 SHA256 落一份冻结清单
   （与 Golden 同格式），`lower_diff` 改为比对冻结件；`transpiler.py` 不再参与门禁。
2. **X1–X2 用 IR 直出替换 C 文本**：等 M3-06c/F2-b 的发射面覆盖到降级 C 用到的形状，
   IR 直出与 C 文本路径逐字节对拍（X1），再按 T0–T2 分级开闸（X2）。
3. **最后删目录**：`cpp/src`、`transpiler.py`、`audit_iter.py` 的引用一并退役；
   蓝图 M4 行与 `M4-pending` 的 W4 条目销项。

## 四、对并行纪律的影响

- 本页是**只读评估**，不改任何代码；`cpp/src` 在 X1 前保持冻结。
- M4 线本批只做评估与文档；X0 已完成（`8b35678`），下一项 X1 依赖 M3 的 IR 发射面。
- 退役批（含删目录）必须单独成批、单独全量，不与 M3 的 F2 批次混。

## 五、一句话

退役 `cpp/src` 的阻塞不是「两个工具脚本」，而是 `transpiler.py` 作为字节恒等 oracle 的
门禁地位；先冻结 oracle 输出、再让 IR 直出接替、最后删目录，顺序不能倒。
