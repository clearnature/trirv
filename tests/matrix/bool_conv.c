/* tests/matrix/bool_conv.c —— 模块形态矩阵：浮点值转 _Bool（非零即真）。

C23 6.3.1.2：任何标量转 _Bool，结果 = 「值是否与 0 不等」。0.5、1e-10、-0.5 为真，
±0.0 为假；-0.0 的 TF45 raw 非零，所以判真必须走真值比较而不是 raw != 0 或先截断。
期望值 = clang -std=c11 编译本文件跑出的读数（宿主 oracle，不手写）。
穷举版套件：tests/trirv_cc_f2bool.py（DEF-F2BOOL-CAST-01，I-35）。
*/
struct S { _Bool b; };

#define MATRIX_SHAPES(X) \
    X(pos_cast_half,     sh_cast_half) \
    X(pos_decl_small,    sh_decl_small) \
    X(pos_param_arg,     sh_param_arg) \
    X(bnd_neg_zero,      sh_neg_zero) \
    X(bnd_return_half,   sh_return_half) \
    X(bnd_member_half,   sh_member_half)

static int take_bool(_Bool b){ return b; }
static _Bool make_half(void){ return 0.5; }

static int sh_cast_half(void){ return (int)(_Bool)0.5; }
static int sh_decl_small(void){ _Bool b = 1e-10; return b; }
static int sh_param_arg(void){ return take_bool(0.5); }
static int sh_neg_zero(void){
    _Bool a = (_Bool)-0.0;
    _Bool b = (_Bool)0.0;
    return a * 10 + b;
}
static int sh_return_half(void){ return make_half(); }
static int sh_member_half(void){
    struct S s = { 0.5 };
    return s.b;
}

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
