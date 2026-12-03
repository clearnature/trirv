_Alignas(1) static char buf[8];
int main(void) {
    _Alignas(1) char local[8];
    buf[0] = 1;
    local[0] = 2;
    return (buf[0] == 1 && local[0] == 2) ? 0 : 1;
}
