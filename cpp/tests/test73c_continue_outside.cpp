// test73c_continue_outside —— 第一档反例：continue 须在循环内（switch 不算）
int main() {
    int s = 0;
    switch (s) {
    case 0:
        continue;          // E0：switch 内但无循环
        break;
    default:
        break;
    }
    return s;
}
