# 第三十四段推送记录（2026-12-20，X1-T2-a 单继承虚表 / RTTI 直出 + 字节恒等契约纪律五机制）

本段从第三十三段回填之后的远端头 `907bc8a` 起，推 **4 笔**：T2-a 实现批、机制② 首轮修复 +
五个「发现未知」机制的套件与工具、两笔 docs（极简证明内核入蓝图；契约纪律 / 覆盖矩阵 / oracle 设计 /
T2 落地记录）。**cc.c 未动**（20,409 行 / sha16 `4c267358e86acdd3`）。

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头） | `907bc8a`（第三十三段回填之后的 T2 只读盘点） |
| 代码终点 | `d53203f`（`cpp/c` 门禁 + 生产者；`cc/cc.c` 未动） |
| 提交数 | 4 笔 + 本回填笔（docs-only） |

## 二、提交清单

| 笔 | 主题 |
|---|---|
| `65278d2` | **feat: X1-T2-a 单继承虚表 / RTTI 直出**：虚分派（LOAD vptr → LOAD 槽 `9*(k+1)` → `H_CALL sub=1`）、typeid（静态 → `X_ti` 地址；动态 → 接收者 vptr → `__ti`）、dynamic_cast（源单次求值；可接受集 = 目标类 ∪ 派生类；`__dc_N` helper 排在自由函数之后、main 之前）；模块级全局 / 字符串池两段序。同批修模式 0：`DEF-VTBL-OWNSLOT-01` ①②、`DEF-DCAST-MULTI-TI-01`、`DEF-DCAST-TICHAIN-01`（两轨硬报错，动态扩容未做）、`DEF-X1-AGG-INIT-MCALL-01`（手搓 CALL 丢接收者 / 丢虚分派）；虚根源头拒 |
| `d53203f` | **fix: X1 门禁 + 生产者——机制② 首轮**：`DEF-X1-GATE-CVALMEMBER-01`（成员左值的值位置复合赋值被当成全局放行）、`DEF-X1-BASE-DTOR-01`（基类析构不被调用）、`DEF-X1-EMPTYBASE-LAYOUT-01`（空基类占位被平铺成零字段）三处修复；`DEF-HIR-CVAL-DEREF-01` 从严拒（根因在 cc.c 发射器，独立小批）。同笔落五个机制里的三个套件 / 工具：`tests/cpp_ir_gate_negative.py`（71 条拒收理由全登记 + 变异自证）、`tools/prod_handwritten_scan.py`（手搓节点审计）、`tests/cpp_byte_identity_wl.py` + 白名单；三者登记进 `tests/run_all_tests.py` |
| `1adc5a2` | docs: 极简证明内核入蓝图（`M5-pending.md` 全文 + 蓝图 §4.2.1 指针；用户 2026-12-20 裁决：独立模块、C 实现、M5 探索、不阻塞主线） |
| `80b61a3` | docs: 契约纪律——`byte-identity-contract.md`（机制④）、`cpp-coverage-matrix.md`（机制①）、`oracle-design.md`（机制⑤）、`x1-t2-recon.md` §七（T2 落地记录 + 缺陷台账）、`x1-contract.md` 措辞修订 |

## 三、关键数字

- **X1 覆盖**：513/513 = 100.0%（不变；两轨不等 0）。
- **锁**：`cpp_ir_dual` 695 → **872/0**（T2-a：模块集 38/191/3190 → **42/220/3856**，26 条合成正例）
  → **934/0**（机制② 首轮：+2 负例、+10 条合成正例，exit 全部手算）；`hir_dual` **976/0**；
  `x1_preflight` 513/513；`cpp_frontend_e2e` 267/0；`routeb_golden` 20/0；`selfhost_build` L1 PASS；
  `l2_tcc` 77/53/0；`std_lock` 215/0。
- **新套件**：`cpp_ir_gate_negative` **122/0，XFAIL 1**（H2 两轨同错 `DEF-CPP-INT-LIT-01`）；`--red` 34/34
  钉住（摘掉条款后 18 条负例被放行）；`--holes-red` 124/0；手搓扫描 **26 处 / 19 键**全审；白名单
  消费 2/0（白名单为空）；cpp 名下 **27 套 27 过**。
- **T2-a 门禁**：A/B/C/D 四段——gate_fast 483 s（diffid 53 例 52/0 + 4/0 + ASan 0；堆 **23,193,045 = 46.1%**；
  锁 14/34/22；格式 6 文件）；L3 固定点 PASS（stage2 电池 29/0，stage2 ≡ stage1）。
- **堆**：cc.c 未动，沿用 46.1%（T2-a 批 gate_fast 实测 23,193,045；账本见本段条目）。

## 四、过程实录

- **T2-a 的 6 个洞全部落在「语料没有的形态」**（派生类新增虚槽、中间层覆盖、非叶子类 dynamic_cast、
  dynamic_cast 可接受集 ≥16、右值源、非虚类声明在虚类之前）——双轨一致对这些格子什么都没证明。
  用户据此裁决：根因不是「验证不够」，是「验证的假设错了」，T2-b 前先建五个「发现未知」机制。
- **机制② 首轮跑一遍抓到 4 个**：
  1. `DEF-X1-GATE-CVALMEMBER-01`——给「值位置复合赋值」条款配负例时发现：`g_value` 只认 `NK_ID`，
     成员左值（`obj.m` / `p->m` / 引用形参 `c.m`）的成员名查不到帧槽，落到 `LVK_GLOBAL` 被放行；
     裁决器报 `HIRFN 0`。字节相同是巧合。
  2. `DEF-HIR-CVAL-DEREF-01`——给同一条款配**正例**时发现：`(*p += 2)`（p 是局部指针）直出 exit 21、
     旧路径 6。三路对拍（旧路径 / C 前端 HIR 路径 / 直出）证明 C 前端自己的 HIR 路径与直出逐字节
     同形同错——根因 `hr_emit_compound_raw` 按 `a` 的 `op==H_LOCAL` 分支就地更新指针本身。
     `hir_dual` 976 例没有「寄存器常驻指针 + 解引用值位置复合」这一格。
  3. `DEF-X1-BASE-DTOR-01`——XFAIL 登记机制抓到的已知洞，修法镜像 `l_emit_dtor` 的分离形态。
  4. `DEF-X1-EMPTYBASE-LAYOUT-01`——修完 3 之后的残余字节差（`main` 帧差 9）：降级 C 的
     `struct B { struct A __base; … }` 里空结构体成员占 9 tryte，X1 平铺成零字段；两轨 exit 都对、
     字节不同——按契约纪律判 (b) 而不是 (c)（读那块内存 / 依赖那个尺寸就不一致）。
- **从严拒过宽的教训**：`DEF-HIR-CVAL-DEREF-01` 第一版把「解引用左值」一律拒，`cpp_ir_dual` 立刻
  以 `test66_compound_assign`（`*getp() += 5`，golden 65）报红——语料里钉着的合法正例。改成只拒
  「解引用的指针表达式就是变量名」，基址不是变量名的五种形态三路实测后照旧放行。
- **手搓扫描先红后补**：析构修复新加的 `CONV` / `CALL` 手搓点让 `prod_handwritten_scan` 报未审核——
  正是机制③ 该有的行为；补两条镜像审核记录后转绿。
- **如实记、未修**（详见 `arch/x1-t2-recon.md` §7.2）：`DEF-CPP-INT-LIT-01`（>64 位字面量两轨同错，
  XFAIL 登记）、`DEF-HIR-CVAL-DEREF-01` / `DEF-HIR-RET-SRET-CALL-01`（cc.c 发射器，独立小批）、
  `DEF-LOWER-UPBASE-DEREF-01`（模式 0 把 `*this->p` 降级成 `*((struct C *)this_->p)`，两轨都拒）、
  裸 `new D();` 语句模式 0 是 `l_bug` abort（缺诊断）、静态数据成员无定义直出没在源头拒、
  `DEF-DCAST-DOUBLE-EVAL-01` / `DEF-VROOT-01`（T2-b）。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **245 套 / 525.9 s：PASS 245 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（全量日志 `tmp/push-full-20261220-082702.log`；套数 242 → 245 = 三个新登记的套件） |
| 远端更新 | **`907bc8a..80b61a3  cpp-frontend -> cpp-frontend`**（4 笔） |
| 推送后状态 | 队列：cc.c 发射器独立小批（`DEF-HIR-CVAL-DEREF-01`、`DEF-HIR-RET-SRET-CALL-01`）→ T2-b（多基 / thunk / 虚根；落地前 heap probe + 矩阵 ❓ 格子探针）→ X2 → W4；X1 覆盖 513/513 = 100.0% |
| 回填时点 | 2026-12-20 |
