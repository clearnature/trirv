# 第三十八段推送记录（2026-12-20，X1-T2-b-2a 非嵌套带虚多基直出 + 四个既有缺陷各自成笔 + M5 内核定位审计更正）

本段从段 37 回填头 `e50975c` / 盘点笔 `e05dac8` 起，推 **6 笔**：T2-b-2a（非嵌套带虚多基直出）一笔 + **四个既有缺陷各自
成笔**四笔（每笔先铺红锁、在 HEAD 基线二进制上见红再修）+ M5 证明内核定位的审计更正一笔（docs-only）；外加本回填笔
（docs-only）。cc.c **20,409 行不变**（sha16 `0f9646be6a4f87db`；账本 227 不动）。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `e05dac8`（T2-b-2 盘点笔；段 37 回填 `e50975c` 之后） |
| 代码终点 | `633a989` |
| 提交数 | 6 笔 + 本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 |
|---|---|
| `e3a3e9e` | **fix: DEF-X1-PMEMBER-RECV-01**（提交 A）——方法体内指针成员作调用接收者 `p->m()`，X1 传了成员地址而非值（**单继承即有**的 X1 静默错编：虚调用把指针值当 vptr，exit 0 对 20；被调读成员 18 对 7 / 36 对 8）。T2-b-2a 的补充探针扫到，先于 2a 单独成笔；红锁 3 条合成正例 |
| `1d0fa5f` | **feat: X1-T2-b-2a**（提交 B）——非嵌套的带虚多基直出：附加虚表 `GLOB X_vt<seq>`、thunk（逐类方法之后，void 用 EVAL）、ctor 附加表块、`__dc_N` owner 形、虚调用接收者调到虚根子对象、`ir_typed_base`；虚根判据收紧为「有槽不在任何附加表里」。嵌套虚根与「目标不在偏移 0 的 owner 形」留给 T2-b-2b |
| `98814aa` | **fix: DEF-MB-ISANCESTOR-01**（提交 C）——`l_is_ancestor` 只沿位 0 链：`dynamic_cast` 可接受集与 `catch (T&)` 匹配集漏掉经位 i>0 基派生的类；改全基深度优先，三处读者同修 |
| `363c207` | **docs: 证明内核审计更正**（M5 探索项，纯文档）——用户两次审计裁决：可计算见证是 Sovereign 路线的灵魂；`_Proof` 分断言型 / 见证型 `_Witness`；`witness_extractor`；提取保留原结构；TCB 诚实标注 |
| `ae818cd` | **fix: DEF-LOWER-STORE-SHADOW-01**（提交 E）——降级的存储表只登记 RAII 对象，内层同名普通声明 / catch 形参被解析到外层 RAII 存储（**单继承、无异常、静默算错**）；`l_decl_local` 让每个声明在所在层登记 store；X1 的 for 条件门禁挪到初始化语句之后 |
| `633a989` | **fix: DEF-EH-CM-DROP-01**（提交 D）——catch 匹配 helper 的两张定长表超限静默丢条（匹配集 16 条 / 单个 try 的类引用臂 32 个）；两处改前端硬报错 |

## 三、关键数字

- **`cpp_ir_dual` 1484 → 1688/0**：MODULES **45 文件 / 245 函数 / 4305 节点**（test44 / test53 入模块集）；SYNTH +22 带虚多基
  （2a，裁决器全走 HIR 钉）+ 3 指针成员接收者（A）+ 7 同名遮蔽（E）。X1 覆盖 513/513 = 100.0%（`x1_preflight` 77 文件全 IR、
  两轨不等 0）。
- **`cpp_mode0_golden` 64 → 92 例 367/0**：X1 去向钉 71 放行 / 21 拒收（12 例嵌套虚根 → T2-b-2b；6 例带异常处理的 TU；
  3 例 C 前端 HIR 路径自己回退）；抛对象的 6 例在 ③ 面显式 SKIP（见下）；`HARD_ERRORS` 2 例；E0 止血 2 例。新增 28 例 =
  13 带虚多基（B）+ 5 ISANCESTOR（C：2 dynamic_cast + 3 catch）+ 8 同名遮蔽（E）+ 2 定长表「恰满」边界（D）。四笔缺陷修复在 **HEAD 基线二进制上各见红**（A：X1 exit 0 对 20；
  C：5 红；E：19 红；D：2 红）。
- **门禁负例**：114/0 XFAIL 1 不变（`--red` 145/0、`--holes-red` 116/0；本段无条款增删——撤的是 `cpp_ir_emit.c` /
  `cpp_ir_stmt.c` 里的形态拒收）。`prod_handwritten_scan` 28 → 32/32（2a 新增四处手搓 CONV / CALL 的审核登记）。
- **既有锁（每笔提交前复跑，全部不变）**：cport lower 77/0 / sema 77/0 / e2e 76/0；`cpp_frontend_e2e` 267/0；
  `cpp_semantics_fuzz` REAL_DIFF 0；`routeb_golden` 20/0；`selfhost_build` PASS；`selfhost_l2_tcc` 77/53/0；
  `hir_dual` 1141/0（快车道）。
- **逐字节**：四笔缺陷修复与 2a 各自对 HEAD 比语料降级 C——130/130 逐字节相同（改的都是语料没有的形态）。
- **堆**：**23,188,977 / 50,266,112 = 46.1%**（与段 37 相同——cc.c 未动，`docs/progress-ledger.json` 不新增条目）。

## 四、缺陷账本（本段新增，全部登记在 `docs/arch/cpp-coverage-matrix.md` #78–#92）

| 缺陷 | 归类 | 处置 |
|---|---|---|
| `DEF-X1-PMEMBER-RECV-01` | (b) 镜像不全，X1 静默错编 | **已修** `e3a3e9e`（#87） |
| `DEF-MB-ISANCESTOR-01` | (a) 模式 0 错，X1 镜像同一函数 | **已修** `98814aa`（#88） |
| `DEF-LOWER-STORE-SHADOW-01` | (a) 模式 0 错，X1 共用同一张表（两轨字节相同一起错） | **已修** `ae818cd`（#91） |
| `DEF-EH-CM-DROP-01` | 模式 0，定长表纪律 | **已修** `633a989`（#92）。**一笔修了两处**（用户 2026-12-20 确认不拆）：① `l_cm_add` 的匹配集上限 16 条（`cm_chain_17`）；② `cpp_lower_eh_stmt.c` 单个 try 的类引用 catch 臂上限 32 个（`cm_arms_33`）——同族同修法（定长表静默丢条 → 前端硬报错），两条硬报错锁在 HEAD 基线上都红 |
| 2a 实现期核出的 5 个 X1 面 | (b) 镜像不全 | 随 2a 同批修（#78–#82） |
| `DEF-DCAST-NULLSRC-01` | (a)，单继承即有 | 另案（要改 helper 形状 = 动冻结的 Python oracle） |
| `DEF-EH-CATCH-POLY-01` | 模式 0，单继承即有 | 另案（匹配 helper 要改成比 `vptr->__ti`） |
| `DEF-EH-CATCH-OFFSET-01` | 模式 0，ISANCESTOR 修复后才可达 | 另案（同上；**没有门禁钉**） |
| `DEF-IMPMEMBER-OBJ-01` / `DEF-SEMA-DUPBASE-01` / `(new D())->gb()` abort | 见 #64–#77 | 另案（沿段 37） |

## 五、过程实录

- **每个缺陷单独成笔，红锁先行**：四笔修复都是「先在 HEAD 基线二进制上把红锁跑红，再修，再对读逐套件结果」。
  提交 E 的回归链退出码 0 之后没有直接提交——逐套件读完全绿、并在最终树上复跑受文字改动影响的两个套件才提交。
- **修掉一层缺陷后要对新可达的面立刻再探**：ISANCESTOR 修完，`catch (T&)` 首臂才命中，露出绑定偏移
  （`DEF-EH-CATCH-OFFSET-01`）；ISANCESTOR 的 EH 面核对「可接受集变大后定长表够不够」，露出 `DEF-EH-CM-DROP-01`；
  给 ISANCESTOR 铺 catch 对照例时踩到同名遮蔽（`DEF-LOWER-STORE-SHADOW-01`，单继承无异常的静默错编，X1 两轨字节相同
  一起错）。
- **黄金 ③ 面对抛对象的例子不可运行**：降级 C 把异常对象地址存在 `int` 里，64 位宿主上 `(int)指针` 截断（实测
  `0x1041c8000 → 0x41c8000`，退出 245）——目标口径，不是语义缺陷；显式 `HOST_C_SKIP`、不计 PASS。
- **共用代码的两轨一致不是证据**（写进 `byte-identity-contract.md`）：X1 的名字查找直接用模式 0 的 store 链；这类错
  双轨对拍结构上看不见，只能靠宿主 oracle。
- **文档里「按码读」的结论要实测后才能落笔**：D 最初把「33 个臂 → 链接期未定义」写成读码推断，实测（tricpp 退出 0、
  降级 C 照写、trirv_cc 链接期报 `__cm_33` 未定义）后改写，并顺带把这一处也改成前端硬报错。

## 六、M5 证明内核定位的审计更正（`363c207`，docs-only，不阻塞主线）

第一版（段 34 `1adc5a2`）把 kernel 定位成「编译期依赖类型子集」、`_Proof` 全部编译期消失——用户两次审计判定为把 proof
term 降级成 `static_assert`，丢了 Sovereign 路线的实质。改后：编译期依赖类型断言 + 可计算见证提取；`_Proof` 分断言型
（Prop，检查后消失）/ 见证型 `_Witness`（Type，带计算内容；proof term 里的函数定义降级到 HIR，走原有 codegen）；
`witness_extractor` 是 kernel 的出口之一（一遍检查 + 分流）；**提取保留原结构**（Sigma → pair、`Bool.rec` → if；拆成
`witness_t` / `witness_s` 两个函数是 extraction 语义错误）；验收 = 结构对账 + 数值对账；见证型 term 必须构造性 + 结构递归，
fuel 是编译期常量；三进制原语表 `static const` 嵌入内核；TCB 差异明写（不做元验证）。**仓库里没有内核代码**——审计文稿里
的示例未入库。落点 `docs/M5-pending.md` 该节 + 蓝图 §4.2.1。实现是 M5 阶段的事，不提前开工。

## 七、推送结果

| 项 | 值 |
|---|---|
| pre-commit fast（A / B / C / E / D） | 226 套：306.7 s / 299.0 s / 298.3 s / 323.1 s / 312.4 s，均 **PASS 226 / FAIL 0**（M5 文档笔纯 docs，跳过 fast） |
| pre-push 全量 | **246 套 / 637.5 s：PASS 246 / FAIL 0**（日志 `tmp/push-full-20261220-143234.log`；堆峰值套件 352.28 s、深度 / 栈安全 216.47 s、cpp strict oracle 142.53 s） |
| 远端更新 | **`e05dac8..633a989  cpp-frontend -> cpp-frontend`**（6 笔） |
| 缺口矩阵 | `cpp/c/SELFHOST-GAP-MATRIX.md` 由全量门禁重生成，与 HEAD 相同（全量跑完后工作树无 diff） |
| 推送树复测 | 门禁漏放扫描 **0**（黄金 92 例 + 补充形态 32 例，放行而回退 0、任何回退 0；`tmp/x1gateneg/arb_all.py all`）；`x1_preflight` 77 文件 513/513 两轨不等 0 |
| 推送后状态 | 队列：T2-b-2b（嵌套虚根 + owner 形目标路径；开工前只读盘点已备）→ T2-b-3（虚根，布局口径待裁决）→ T2-b-4（dynamic_cast 右值源）→ X2 → W4；X1 覆盖 513/513 = 100.0% |
| 回填时点 | 2026-12-20 |
