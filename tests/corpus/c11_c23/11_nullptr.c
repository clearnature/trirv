#include <stddef.h>
int main(void) {
    nullptr_t n = nullptr;
    void *p = nullptr;
    if (n) return 1;
    if (p) return 2;
    if (sizeof(nullptr) != 9) return 3;
    if (p != nullptr) return 4;
    return 0;
}
