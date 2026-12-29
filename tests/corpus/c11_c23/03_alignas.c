_Alignas(8) static int a8;
_Alignas(16) static int a16;
_Alignas(8) static char c8;
_Alignas(4) static char c4;
struct S { char c; _Alignas(8) char x; char y; };
struct T { char c; _Alignas(8) char x; };
int main(void) {
    struct S s;
    struct T t;
    if (_Alignof(int) != 8) return 1;
    if (((long)&a8) % 8 != 0) return 2;
    if (((long)&a16) % 16 != 0) return 3;      /* lcm(8,16) */
    if (((long)&c8) % 8 != 0) return 4;
    if (((long)&c4) % 4 != 0) return 5;
    if (((long)&s.x - (long)&s) != 8) return 6; /* lcm(8,8) */
    if (((long)&t.x - (long)&t) != 8) return 7;
    if (sizeof(struct S) % 8 != 0) return 8;
    if (sizeof(struct T) % 8 != 0) return 9;
    return 0;
}
