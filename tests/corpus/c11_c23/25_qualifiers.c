/* restrict（C99）及其 GNU 拼写、_Noreturn（C11）、__typeof__（GNU）：语法接受 */
void cp(int * restrict d, const int * restrict s, int n) { int i; for (i = 0; i < n; i++) d[i] = s[i]; }
char * __restrict gp;
struct S { char * __restrict__ p; };
_Noreturn void die(void) { while (1) ; }
int main(void) {
    int a[3] = { 1, 2, 3 }, b[3];
    int * const restrict p = b;
    struct S s; char c = 4; __typeof__(c) d = c;
    cp(b, a, 3);
    gp = &c; s.p = gp;
    (void)p; (void)die;
    return b[0] + b[1] + b[2] + *s.p + d;
}
