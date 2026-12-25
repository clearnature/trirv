// clang-format off
/* be_standalone.h — SPLIT-CC SPLIT-2c 2c-0：独立编译（selfhost_std_lock A）用 extern 声明。
 *
 * 只放 extern 状态/函数原型，不放任何 struct/typedef 定义；类型唯一来源是
 * be_shared.h + be_cg_types.h + be_link_types.h。仅 #ifndef TRV_BE_ASM_OBJ_UNITY 包含。 */
#ifndef TRV_BE_STANDALONE_H
#define TRV_BE_STANDALONE_H

extern int HIR_STR_BASE;
extern SymState SYM;
#ifndef TRV_BE_VIEW_NO_CG
extern CgState CG;
#endif
#ifndef TRV_BE_VIEW_NO_LINK
extern LinkState LINK;
#endif
#ifndef TRV_BE_VIEW_NO_PG
extern uint32_t *PG_BLK[PG_MAXC];
extern int PG_N;
#endif

#ifndef TRV_BE_VIEW_NO_ATOM
extern void atom_hash_clear(void);
extern int atom_intern(const char*s);
extern const char* atom_name(int id);
#endif

#ifdef TRV_BE_VIEW_PROTOS_COMMON
extern Global *global_find(const char*s);
extern int find_label(const char*n);
extern int prev_label(const char*n);
extern void add_label(const char*n,int idx);
extern void asm_undef(const char*lab);
extern uint32_t asm_line(const char*line,int idx);
extern int labels_settled(void);
extern int rec_a(long long r);
extern int rec_b(long long r);
extern int rec_b0(long long r);
extern int rec_c(long long r);
extern long long rec_getv(int i);
extern int rec_kind(long long r);
extern void rec_text(long long r,char*buf,int cap);
extern int rec_is_load(const char*n);
extern int rec_is_store(const char*n);
#endif

#ifdef TRV_BE_VIEW_PROTOS_WRITE
extern int find_label(const char*n);
extern int prev_label(const char*n);
extern void add_label(const char*n,int idx);
extern void asm_undef(const char*lab);
extern uint32_t asm_line(const char*line,int idx);
extern const char*alias_follow(const char*n);
extern int labels_settled(void);
extern void lh_build(LHash*h,int t,int n);
extern int lh_get(LHash*h,int t,const char*n);
extern void lh_put(LHash*h,int t,int i);
extern Label *lt_at(int t,int i);
extern int sym_emit(uint32_t*prog,int idx,int rd,long long v);
extern int sym_emit_seg(uint32_t*prog,int idx,int rd,long long n);
extern int sym_parse(const char*line,char*sym,int symcap,long long*val,int*rd);
extern int sym_parse_lbl(const char*line,char*sym,int symcap,long long*val,int*rd,int*is_lbl);
extern int asm_txt_count(const char*s,int idx,int add);
extern uint32_t rec_encode(long long r,int idx);
extern int rec_is_jump(const InstDef*d);
extern void rlx_decide_pass(void);
extern int pg_alloc(int cap);
extern void pg_zero(void);
extern void pg_putn(int idx,const uint32_t*w,int used);
extern int rec_a(long long r);
extern int rec_b(long long r);
extern int rec_b0(long long r);
extern int rec_c(long long r);
extern long long rec_getv(int i);
extern int rec_kind(long long r);
extern void rec_text(long long r,char*buf,int cap);
extern int rec_is_load(const char*n);
extern int rec_is_store(const char*n);
extern int rec_label_slot(int atomid,int allow_prev);
extern Global *global_find(const char*s);
extern const char* atom_name(int id);
extern void rec_view_drop_step(int*s,int*n);
#endif

#ifdef TRV_BE_VIEW_PROTOS_STATE
extern int gcl_lowered, gcl_anon_seq;
extern Type *expr_type_adt(Node*n);
extern Node *nnew(NodeKind k);
extern Global *global_find(const char*s);
extern Global *global_add(const char*name,char*ty,int size,Node*init,Type *adt);
extern char *ty_print(Type *t);
extern int align_effective(const char*name,int align,int natural,int line);
extern int amp_reserved(const char*n);
extern int ty_align_of(Type *adt);
extern void global_init_data(Type*adt,Node*init,unsigned char**out_data,int size,int*strinit);
extern void enc_word(tri_wide v,unsigned char*d,int nbytes);
extern int is_known_fn(const char*name);
extern int find_label(const char*n);
#ifndef GBASE
#define GBASE 200
#endif
#ifndef AMP_SHARED_SZ
#define AMP_SHARED_SZ 64
#endif
#endif

#ifdef TRV_BE_VIEW_PROTOS_RECORD
extern const char *alias_follow(const char *n);
extern void cx_errorf(const char *fmt, ...);
extern int declmix_partial;
extern Type *expr_type_adt(Node *n);
extern void *ext_alloc(size_t n);
extern Type *fn_param_adt_now(const char *name,int i);
extern int gcl_lowered;
extern Global *global_find(const char *s);
extern Type *slot_adt(StructDef *sd,int mi);
extern StructDef *struct_of(Type *t);
extern char *symfn_name(int i);
#endif

#ifdef TRV_BE_VIEW_PROTOS_EVAL
extern tri_wide bitint_pow2(int n);
extern const char *binop_insn(const char *op);
extern int cexpr_find(const char *name,tri_wide *out);
extern void chk_off(int off);
extern int conv_classify(Type *from,Type *to);
extern void copy_words(int dstReg,int srcReg,int bytes);
extern int dstof(int src);
extern void emit0(const char *op);
extern void emit_branch(const char *op,int rs1,int rs2,const char *label);
extern void emit_ri(const char *op,int rd,int rs1,long long imm);
extern void emit_ri_sym(const char *op,int rd,int rs1,const char *nm);
extern void emit_rr(const char *op,int rd,int rs1,int rs2);
extern void emit_rr1(const char *op,int rd,int rs1);
extern void emit_jal(int rd,const char *label);
extern void emit_jalr0(int rd,int rs1);
extern void emit_ldst(const char *op,int r,int imm,int base);
extern void emit_rel_u(const char *op,int dst,int a,int b,int uns);
extern void emit_shl_k(int dst,int aR,long long k);
extern void emit_shr_k(int dst,int aR,long long k,int uns);
extern void emit_tlit(int k,int rd,int rs1);
extern int emit_farith_v(const char *op,int fd,int fs1,int fs2);
extern int emit_fcmp_v(const char *op,int rd,int fs1,int fs2);
extern int emit_fcvt_raw(int v,int to_float,int d0);
extern int emit_fincdec(int oldv,int d0,int dec);
extern int emit_flw_v(const char *op,int fd,int base,int imm);
extern int emit_fneg_raw(int v,int d0);
extern int emit_fsw_v(const char *op,int fs,int base,int imm);
extern int emit_ftruth(int v,int d0);
extern int facq(void);
extern void frel(void);
extern LocVar *findloc(const char *name);
extern LocVar *findloc_at(const char *name,int scope);
extern LocVar *findloc_exact(const char *name,int scope);
extern int float_conv_ok(Node *fn,Type *fty,Node *tn,Type *tty);
extern Global *global_find(const char *name);
extern int init_item_whole(Node *it,Type *subadt);
extern int init_list_expand(Type *adt,int off,Node *list);
extern int init_str_check(Type *tgt,Node *str);
extern int in_tpool(int r);
extern int is_char_t(Type *t);
extern int is_known_fn(const char *name);
extern int is_narrow_int_type(Type *t);
extern int is_ptr(const char *ty);
extern void lbl(const char *s);
extern void load_imm(int reg,long long n);
extern void load_imm128(int reg,tri_wide n);
extern LocVar *loc_new(void);
extern char *newlbl(const char *tag);
extern Node *nnew(NodeKind k);
extern void pointee(const char *ty,char *buf,size_t cap);
extern Type *ptype_find_adt(const char *name);
extern int rwcopy(int src);
extern int scope_new(int parent);
extern StructDef *struct_of(Type *t);
extern char *symfn_name(int i);
extern int symfn_nparams(int i);
extern Type **symfn_ptypes_adt(int i);
extern Type *symfn_ret_adt(int i);
extern int symfn_variadic(int i);
extern int syscall_no(const char *name);
extern int tacq(void);
extern void too_deep(int off);
extern int ty_bytes(const char *ty);
extern int type_is_float_t(Type *t);
extern VmtVar *vmt_var_of(LocVar *v);
extern const int SCRATCH;
#ifndef AST_DEPTH_MAX
#define AST_DEPTH_MAX 4320
#endif
#ifndef CMPD_MAX_SITES
#define CMPD_MAX_SITES 1020
#endif
#ifndef CONV_I2F
#define CONV_I2F 1
#endif
#ifndef CONV_F2I
#define CONV_F2I 2
#endif
#ifndef TRV_FLT_MARK
#define TRV_FLT_MARK "F"
#endif
#endif

#ifdef TRV_BE_VIEW_PROTOS_HIR
extern void addr_add_off(int dst,int base,int off);
extern void ast_annot_stmt(Node *n,int scope);
extern Type *ast_node_ty(Node *n);
extern void bitint_canon_t(Type *ty,int d);
extern Type *bitint_result_t(Type *a,Type *b);
extern int bool_canon_value(Type *ty,int v);
extern void call_argblk_walk(Node *n,int depth,int *maxd);
extern Type *call_param_adt(Node *n,int i);
extern Type *call_ret_adt(Node *n);
extern void collect_decls(Node *n,int scope);
extern int collect_fn_consts(Node *n,int collect_consts);
extern Type *cond_arm_type(Type *t);
extern int ends_with_return(Node *n);
extern int eval(Node *n);
extern int float_truth_ok(const char *opt,Type *lt,Type *rt);
extern int fn_is_variadic(const char *name);
extern int fn_proto_sig(const char *name,int *np,int *var);
extern void gen_stmt(Node *n);
extern int has_call(Node *n);
extern int has_any_call(Node *n);
extern int is_char_array_t(Type *t);
extern int is_va_list_t(Type *t);
extern void load_glob(int dst,Global *g);
extern void load_mem(int dst,int base,int off,Type *ty);
extern void load_off(int dst,int base,int off,Type *ty);
extern int max_args(Node *n);
extern void mod_floor_imm(int d,long long m);
extern int mul_chain_cost(long long c);
extern void mul_const_into(int dst,int src,long long c);
extern int num_fits_ll(Node *n);
extern void ngtlbl(char tab[][64],const char *s);
extern void pp_set(int leaf,int nparams);
extern int reg_alloc_persistent(void);
extern void reg_take(int r);
extern int ret_narrow_needed(void);
extern int rt_stride_off(LocVar *v,int depth);
extern Node *scalar_init_item(Node *init);
extern Type *slot_char_t(void);
extern Type *slot_int_t(void);
extern void store_glob(int src,Global *g);
extern void store_mem(int src,int base,int off,Type *ty);
extern void store_off(int src,int base,int off,Type *ty);
extern Type *type_apply_volatile(Type *t);
extern int type_is_ptr_t(Type *t);
extern int type_is_rec_t(Type *t);
extern int type_is_uint_t(Type *t);
extern void untyped_agg_walk(Node *n,Type *fnret,int line,int *sret_cur,int validate);
extern int vmt_index_depth(Node *l,LocVar **out,int *depth);
extern int vol_param_of(Node *fn,int idx);
extern long TRV_HIR_FN_TOTAL, TRV_HIR_FN_IR;
extern const int SCRATCH;
#ifndef TRV_FLT_MARK
#define TRV_FLT_MARK "F"
#endif
#endif

#endif /* TRV_BE_STANDALONE_H */
// clang-format on
