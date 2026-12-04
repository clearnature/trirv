// test69f_switch_ptr_cond —— 第一档反例：switch 控制表达式须整型
int main() {
    int a = 1;
    int* p = &a;
    switch (p) {         // E0：指针不能作控制表达式
    case 1:
        return 1;
    default:
        return 0;
    }
}
