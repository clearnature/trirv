# BASE-A2 v2 暴露清单（legacy_strip_source 缺陷修复后新显露 78 处）

状态：**技术债登记（2026-12-25，Commit 1；未在本批压降）**。口径：`tests/unsafe_block_lock.py`
v2 单遍 C 词法扫描器；基线快照 `5fe9dfe`（未迁 SPLIT-1b，42 个扫描文件，40 个有命中）。

## 1. 双口径留痕

| 口径 | unbounded_strfmt | fixed_char_buf | raw_ptr_cast | 合计 | 说明 |
|---|---:|---:|---:|---:|---|
| 旧扫描器 `legacy_strip_source`（`bec9aff`/`5fe9dfe`） | 30 | 164 | 136 | **330** | 正则顺序错误（先字符串后字符字面量）导致大量代码被误吞；**历史前基线，保留不改写** |
| 新扫描器 v2（同上未迁源） | **35** | **198** | **175** | **408** | 单遍 C 词法状态机（续行/注释/字符串/字符字面量/转义）；零余量棘轮新基线 |
| 差 | **+5** | **+34** | **+39** | **+78** | 不是 SPLIT-1b 引入的新债；迁移前后按 v2 必须恒等 408 |

> 迁移实验（旧扫描器 + 搬出 lex/pp）= 33/187/174=394（+64 为遮蔽失效）；修扫描器再 +14 至 408；
> 因而 408 是 **legacy_strip_source 掩盖的存量**。旧 353（31/182/140）是更早 `c0e7561` 的历史基线，
> 亦保留于 `docs/arch/unsafe-surface.md` 历史表，不涂改。

## 2. 误报复核

- `+5 unbounded_strfmt`：全部是真实代码调用——`cc/cc.c:1028`（`pp_expand` 两次 `strcat(vatext,...)`）
  与 `incomplete_agg` 三处 `strcpy(out,"1")`（2622/2626/2636）；0 误报。
- `+34 fixed_char_buf`：全部是真实 `char <name>[<N>]` 声明（`pp_*`/`incomplete_agg`/`parse_type_adt` 等）；
  0 误报（无字符串/注释内命中）。
- `+39 raw_ptr_cast`：按既有正则口径命中（多为 `(Node*)`/`(Type*)` 等文本，包含 `sizeof(Node*)` 与
  真实强转）；它们是旧扫描器隐藏的存量，`unsafe_block_lock` 正则口径未变；不声称全是语义强转。

## 2.1 同类扫描器 grep/对账（2026-12-25，Commit 1）

- **已修**：`tests/musl_boundary_lock.py::strip_c_literals` 与旧 `unsafe_block_lock::strip_source` 同一正则顺序
  bug（先删注释/字符串、后删字符字面量）；改为复用 `unsafe_block_lock.strip_source` 单遍状态机；修后
  `musl_boundary_lock` **8/0**，不改变 BASE-A2 v2 计数（其不参与 408 统计）。
- **已核对无同类顺序 bug（边界样例均通过：`'"'`/`'\''`/`'\\'`、字符串内 `/* */`/`//`、注释内引号、行续行）**：
  `_bootstrap._blank_noncode`、`selfhost_std_lock.strip_c`、`cc_fparse_edge.strip_c`、
  `hir_ast_boundary_lock.strip_comments_strings`、`tools/cpp_ctype_census.strip_c`、`tools/field_audit.strip`、
  `tools/hir_fallback_survey.mask`。`cc_float_parse.strip_c` 仅剥块注释（其断言范围不依赖字符串边界），未改；
  `hir_backend_purity_lock`/`emitf_text_lock`/`slot_walk_merge_lock`/`hir_type_annot_lock` 为仅剥注释的简化
  辅助，未发现本类顺序错误，未改。
- 若后续修复上述简化辅助引入更多暴露，另立技术债条目，不回写本 v2 基线。
- 单遍状态机加固（2026-12-25 后续小批）：无 `\\` 续行的跨行字符串/字符字面量直接 `ValueError`
  硬报错（不再带着错误状态吞后文）；输出强制等长且换行数不变量（`len==len`、`\n` 数相等），
  `unsafe_block_lock --red` **46/0**（含两项新增自证），实测仍 `35/198/175=408`。

## 3. P0：unbounded_strfmt（+5，30→35，优先压降）

| 文件:行 | 函数 | 类型 | 命中片段 | 源码行摘要 |
|---|---|---|---|---|
| `cc/cc.c:1028` | `pp_expand` | `unbounded_strfmt` | `strcat(` | `for(int i=m->nparams;i<na;i++){ if(i>m->nparams) strcat(vatext,", "); strcat(vatext,args[i]); }` |
| `cc/cc.c:1028` | `pp_expand` | `unbounded_strfmt` | `strcat(` | `for(int i=m->nparams;i<na;i++){ if(i>m->nparams) strcat(vatext,", "); strcat(vatext,args[i]); }` |
| `cc/cc.c:2622` | `incomplete_agg` | `unbounded_strfmt` | `strcpy(` | `cx_errorf("L%d: array size must be a constant expression\n",dln); strcpy(out,"1"); return;` |
| `cc/cc.c:2626` | `incomplete_agg` | `unbounded_strfmt` | `strcpy(` | `cx_errorf("L%d: array size %s outside [1, %d]\n",dln,vs,TRI_MAX_OBJ_BYTES); strcpy(out,"1"); return;` |
| `cc/cc.c:2636` | `incomplete_agg` | `unbounded_strfmt` | `strcpy(` | `tok_line(t),vs,TRI_MAX_OBJ_BYTES); strcpy(out,"1"); return;` |

## 4. P1：fixed_char_buf（+34，164→198）

| 文件:行 | 函数 | 类型 | 命中片段 | 源码行摘要 |
|---|---|---|---|---|
| `cc/cc.c:767` | `pp_hash_param` | `fixed_char_buf` | `char name[256]` | `if(len<255){ char name[256]; memcpy(name,q,(size_t)len); name[len]=0;` |
| `cc/cc.c:928` | `pp_tail_funclike` | `fixed_char_buf` | `char nm[256]` | `char nm[256]; memcpy(nm,s+b,(size_t)(e-b)); nm[e-b]=0;` |
| `cc/cc.c:1079` | `pp_primary` | `fixed_char_buf` | `char nm[256]` | `char nm[256]; int len=(int)(q-p); if(len>255)len=255; memcpy(nm,p,len); nm[len]=0;` |
| `cc/cc.c:1165` | `pp_open_inc` | `fixed_char_buf` | `char nm[2048]` | `char nm[2048];` |
| `cc/cc.c:1172` | `pp_include_exists` | `fixed_char_buf` | `char full[2048]` | `char full[2048];` |
| `cc/cc.c:1187` | `pp_has_op` | `fixed_char_buf` | `char arg[512]` | `char arg[512]; int k=0;` |
| `cc/cc.c:1226` | `pp_eval` | `fixed_char_buf` | `char nb[32]` | `{ char nb[32]; snprintf(nb,sizeof(nb),"%lld",r); pp_puts(&buf,&n,&cap,nb); }` |
| `cc/cc.c:1234` | `pp_eval` | `fixed_char_buf` | `char nm[256]` | `char nm[256]; int len=(int)(q-s2); if(len>255)len=255; memcpy(nm,s2,len); nm[len]=0;` |
| `cc/cc.c:1265` | `pp_do_include` | `fixed_char_buf` | `char path[1024]` | `char path[1024]; int pn=0;` |
| `cc/cc.c:1270` | `pp_do_include` | `fixed_char_buf` | `char full[2048]` | `char full[2048]; FILE*fp=NULL;` |
| `cc/cc.c:1497` | `pp_process` | `fixed_char_buf` | `char fn[1024]` | `char fn[1024]; int k=0; e++;` |
| `cc/cc.c:2501` | `tok_desc` | `fixed_char_buf` | `char nb[48]` | `static char nb[48];` |
| `cc/cc.c:2591` | `tri_wide_dec` | `fixed_char_buf` | `char tmp[64]` | `char tmp[64]; int n=0, neg=v<0;` |
| `cc/cc.c:2625` | `incomplete_agg` | `fixed_char_buf` | `char vs[64]` | `char vs[64]; tri_wide_dec(dv,vs,sizeof(vs));` |
| `cc/cc.c:2634` | `incomplete_agg` | `fixed_char_buf` | `char vs[64]` | `char vs[64]; tri_wide_dec(v,vs,sizeof(vs));` |
| `cc/cc.c:2814` | `tag_new` | `fixed_char_buf` | `char ub[112]` | `if(SYM.NSCOPE-1>=0){ char ub[112]; snprintf(ub,sizeof(ub),"%s@%d",name,SYM.TAG_SEQ++); e->uname=strdup(ub); }` |
| `cc/cc.c:2962` | `spec_abstract_arrays` | `fixed_char_buf` | `char cnt[32]` | `char cnt[32]=""; long long alen=-1;   /* 空维度 [] = 不完整数组类型（int[]） */` |
| `cc/cc.c:3193` | `parse_type_adt` | `fixed_char_buf` | `char aname[128]` | `char aname[128];` |
| `cc/cc.c:3197` | `parse_type_adt` | `fixed_char_buf` | `char anm[32]` | `char anm[32]; snprintf(anm,sizeof(anm),"__anon%d",LEX.ANON_SEQ++);` |
| `cc/cc.c:3289` | `parse_type_adt` | `fixed_char_buf` | `char buf[256]` | `char buf[256]; snprintf(buf,sizeof(buf),"%.*s[%ld]%s",(int)(b-ty),ty,rows,b+2);` |
| `cc/cc.c:3773` | `parse_type_adt` | `fixed_char_buf` | `char dim[32]` | `typedef struct { int kind; const char *name; char dim[32]; int len;` |
| `cc/cc.c:3832` | `parse_type_adt` | `fixed_char_buf` | `char dims[8]` | `char dims[8][32];` |
| `cc/cc.c:4051` | `parse_type_adt` | `fixed_char_buf` | `char buf[256]` | `char buf[256];` |
| `cc/cc.c:4167` | `parse_type_adt` | `fixed_char_buf` | `char op[4]` | `char op[4]; strncpy(op,cs[i],strlen(cs[i])-1); op[strlen(cs[i])-1]=0;` |
| `cc/cc.c:4762` | `parse_type_adt` | `fixed_char_buf` | `char ltbase[256]` | `char ltbase[256];                 /* 吸收星号之前的说明符串：其余声明符的基类型 */` |
| `cc/cc.c:4785` | `parse_type_adt` | `fixed_char_buf` | `char base[256]` | `char base[256];` |
| `cc/cc.c:4825` | `parse_type_adt` | `fixed_char_buf` | `char buf[256]` | `char buf[256];` |
| `cc/cc.c:4892` | `parse_type_adt` | `fixed_char_buf` | `char cnt[32]` | `take(); char cnt[32]="";` |
| `cc/cc.c:4980` | `parse_type_adt` | `fixed_char_buf` | `char tmp[256]` | `char tmp[256]; snprintf(tmp,sizeof(tmp),"%s",dty);` |
| `cc/cc.c:4982` | `parse_type_adt` | `fixed_char_buf` | `char buf2[320]` | `char buf2[320];` |
| `cc/cc.c:5095` | `parse_type_adt` | `fixed_char_buf` | `char buf[256]` | `char buf[256]; snprintf(buf,sizeof(buf),"%s*",base);` |
| `cc/cc.c:5320` | `parse_type_adt` | `fixed_char_buf` | `char a[40]` | `char a[40], b[40], msg[96];` |
| `cc/cc.c:5369` | `parse_type_adt` | `fixed_char_buf` | `char ex[48]` | `char ex[48]; snprintf(ex,sizeof(ex)," on '%s'",float_name_of(t));` |
| `cc/cc.c:5568` | `parse_type_adt` | `fixed_char_buf` | `char opb[8]` | `char opb[8]; snprintf(opb,sizeof(opb),"%s=",n->r->s);` |

## 5. P2：raw_ptr_cast（+39，136→175）

| 文件:行 | 函数 | 类型 | 命中片段 | 源码行摘要 |
|---|---|---|---|---|
| `cc/cc.c:2031` | `lex_more` | `raw_ptr_cast` | `(char*)` | `if(op){ t.kind=TK_OP; t.s=(char*)op; tok_push(t); p+=strlen(op); continue; } }` |
| `cc/cc.c:2460` | `vmt_add_multi` | `raw_ptr_cast` | `(VmtEntry*)` | `VmtEntry *na=(VmtEntry*)realloc(SYM.VMT,(size_t)nc*sizeof(VmtEntry));` |
| `cc/cc.c:3478` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `do { n->cx->args=grow(n->cx->args,&cap,n->cx->nargs,sizeof(Node*));` |
| `cc/cc.c:3498` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `do { n->cx->args=grow(n->cx->args,&cap,n->cx->nargs,sizeof(Node*));` |
| `cc/cc.c:3537` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `do { call->cx->args=grow(call->cx->args,&cap,call->cx->nargs,sizeof(Node*));` |
| `cc/cc.c:3859` | `parse_type_adt` | `raw_ptr_cast` | `(Type*)` | `Type **np=realloc(f->params,(size_t)nc*sizeof(Type*));` |
| `cc/cc.c:4336` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `h->lx->items=malloc(sizeof(Node*));` |
| `cc/cc.c:4376` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `vals=malloc(sizeof(Node*)*(size_t)(ni?ni:1));` |
| `cc/cc.c:4412` | `parse_type_adt` | `raw_ptr_cast` | `(Node**)` | `ent=calloc((size_t)nk,sizeof(Node**)); ecap=calloc((size_t)nk,sizeof(int));` |
| `cc/cc.c:4413` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `ene=calloc((size_t)nk,sizeof(int)); out=calloc((size_t)nk,sizeof(Node*));` |
| `cc/cc.c:4419` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `g=grow(ent[k],&ecap[k],ene[k],sizeof(Node*));` |
| `cc/cc.c:4421` | `parse_type_adt` | `raw_ptr_cast` | `(Node**)` | `ent[k]=(Node**)g;` |
| `cc/cc.c:4452` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `Node**out=malloc(sizeof(Node*)*(size_t)(ni?ni:1));` |
| `cc/cc.c:4480` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `J->lx->items=malloc(sizeof(Node*));` |
| `cc/cc.c:4496` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `g=grow(J->lx->items,&jcap,J->lx->nitems,sizeof(Node*));` |
| `cc/cc.c:4498` | `parse_type_adt` | `raw_ptr_cast` | `(Node**)` | `J->lx->items=(Node**)g;` |
| `cc/cc.c:4586` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `w->lx->items=malloc(sizeof(Node*));` |
| `cc/cc.c:4636` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `cf->list->lx->items=grow(cf->list->lx->items,&icap,cf->list->lx->nitems,sizeof(Node*));` |
| `cc/cc.c:4643` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->lx->items=grow(n->lx->items,&cap,n->lx->nitems,sizeof(Node*));` |
| `cc/cc.c:4713` | `parse_type_adt` | `raw_ptr_cast` | `(char*)` | `n->dx->dnames    =realloc(n->dx->dnames,    sizeof(char*)*(size_t)k);` |
| `cc/cc.c:4714` | `parse_type_adt` | `raw_ptr_cast` | `(char*)` | `n->dx->dtypes    =realloc(n->dx->dtypes,    sizeof(char*)*(size_t)k);` |
| `cc/cc.c:4715` | `parse_type_adt` | `raw_ptr_cast` | `(Type*)` | `n->dx->dtypes_adt=realloc(n->dx->dtypes_adt,sizeof(Type*)*(size_t)k);` |
| `cc/cc.c:4716` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->dx->dinit     =realloc(n->dx->dinit,     sizeof(Node*)*(size_t)k);` |
| `cc/cc.c:4815` | `parse_type_adt` | `raw_ptr_cast` | `(char*)` | `n->dx->dnames=malloc(sizeof(char*)*64);` |
| `cc/cc.c:4816` | `parse_type_adt` | `raw_ptr_cast` | `(char*)` | `n->dx->dtypes=malloc(sizeof(char*)*64);` |
| `cc/cc.c:4817` | `parse_type_adt` | `raw_ptr_cast` | `(Type*)` | `n->dx->dtypes_adt=malloc(sizeof(Type*)*64);` |
| `cc/cc.c:4818` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->dx->dinit =malloc(sizeof(Node*)*64);` |
| `cc/cc.c:4864` | `parse_type_adt` | `raw_ptr_cast` | `(char*)` | `name=(char*)di.name; dty=di.lty;` |
| `cc/cc.c:5077` | `parse_type_adt` | `raw_ptr_cast` | `(char*)` | `n->dx->dnames=malloc(sizeof(char*));` |
| `cc/cc.c:5078` | `parse_type_adt` | `raw_ptr_cast` | `(char*)` | `n->dx->dtypes=malloc(sizeof(char*));` |
| `cc/cc.c:5079` | `parse_type_adt` | `raw_ptr_cast` | `(Type*)` | `n->dx->dtypes_adt=malloc(sizeof(Type*));` |
| `cc/cc.c:5080` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->dx->dinit=calloc(1,sizeof(Node*));` |
| `cc/cc.c:5081` | `parse_type_adt` | `raw_ptr_cast` | `(Node**)` | `n->dx->dvla_dims=malloc(sizeof(Node**));` |
| `cc/cc.c:5093` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `dims=realloc(dims,sizeof(Node*)*(size_t)(nd+1)); dims[nd++]=d;` |
| `cc/cc.c:5236` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->lx->items=malloc(sizeof(Node*)*scap);` |
| `cc/cc.c:5248` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));` |
| `cc/cc.c:5252` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));` |
| `cc/cc.c:5255` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));` |
| `cc/cc.c:5723` | `parse_type_adt` | `raw_ptr_cast` | `(Node*)` | `n->lx->items=grow(n->lx->items,&cap,n->lx->nitems,sizeof(Node*));` |

## 6. 处置纪律

- 本批（Commit 1/SPLIT-1b）**不消债**：消除必须独立缺陷/清理子批，并同批下调 `BASELINE`（零余量；
  不允许只删不减基线留余量）。
- 压降优先级：unbounded +5 **P0** → fixed +34 **P1** → raw +39 **P2**；每项修复须保留/新增行为锁。
- 行号/函数以 `5fe9dfe`/`4b13371` 的 `cc/cc.c` 未迁快照为准；SPLIT-1b 后 lex/pp 段已迁至
  `cc/lex/lex_pp.c`，SPLIT-2b 后 ISA/编码与 asm/obj/writer 段已迁至 `cc/cg/`（4 个 unity 片段文件，扫描面 47）；
  总数与清单仍 408（对账 0 diff），迁移条目的新路径在下一次清理时同步。

## 7. C 阶段登记：cc_driver 36B 退出期泄漏（**已清，2026-12-27 P0 清债批**）

- 位置：`cc/driver/cc_driver.c:335-336`（2026-12-27 ASan 提速批前为 :215-216）的
  `sizes` / `bufs` 两个 malloc 数组；正常路径未释放，
  `-l needs file` 提前返回路径也漏。ASan 实测 **36B / 2 allocations**。
- 分类：**纯 LSan 泄漏**（无 UAF/越界；`cc_param_count` 的 ASan+UBSan 列已确认）。
- 本批处置：为保持 `S:cc/cc.c` / `S:cc/main.c` 的 out `a77de651…` 与自举 `064dc0ce…`，C 阶段
  不补 `free()`；`tests/cc_param_count.py` 的 ASan 列保留泄漏检测，只放行这一精确签名
  （36B/2 allocations + `cc_driver.c:335/336`），其他泄漏、UAF/越界、UBSan 仍红。
  LSan suppression 只匹配函数/文件/模块名；本泄漏分配栈唯一用户帧是 `main`，`leak:main`
  会把 `main` 下所有泄漏一起静音（实测），故不使用 suppression 文件。
- **已清**：正常路径（`bufs[i]` 释放块尾补 `free(sizes); free(bufs);`）与 `-l needs file`
  提前返回路径均已补 `free()`；`known_cc_driver_leak()` 白名单已拆除（`cc_param_count`
  ASan sweep 恢复最严口径 23/0）；台账 `probe_min` 条目移除（45 条重录）。
- 完整 Linux LSan 泄漏台账（含本 36B 与既有退出期泄漏）见
  [lsan-leaks-ubuntu.md](lsan-leaks-ubuntu.md)。
