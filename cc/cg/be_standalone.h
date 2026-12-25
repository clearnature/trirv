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

#endif /* TRV_BE_STANDALONE_H */
// clang-format on
