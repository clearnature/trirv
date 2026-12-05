/* ecvt_tri —— ecvt 薄单元（T9 拆分）：共享核心 ec_core_tri（TRVO 导入）。
 * musl src/stdlib/ecvt.c 的三进制原生改编；语义契约见 ec_core_tri.c 与
 * float_libc 契约套件。 */
/* TRV-TEMP-FLOAT-GUARD: lift when TF45 lands post-M3
 * 浮点接口单元：double 形参在本 ABI 是 TF45 raw 载体（9 tryte）。本单元只搬运——经指针别名取位型，
 * 不做浮点算术 / 比较 / 整浮转换；trirv_cc 的临时浮点拦截（语义层）放行这种同类型搬运。 */
extern void ec_big_init(void);
extern int *ec_core(int raw, int n, int *decpt, int *sign);
extern int g_ec_buf[17];

char *ecvt(double value, int n, int *decpt, int *sign)
{
    int raw;
    ec_big_init();
    raw = *(int *)&value;
    return (char *)ec_core(raw, n, decpt, sign);
}
