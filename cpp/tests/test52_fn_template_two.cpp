// test52_fn_template_two —— 0.1.33 T5：函数模板双类型参数 + 按需实例化
template<typename T, typename U>
int sum3(T a, U b, int k) {
    return a + b + k;
}
int main() {
    int r; r = sum3(3, 4, 0);     // 7（int/int 实例）
    char c = 65;
    int s; s = sum3(c, 7, 1);     // 65+7+1 = 73（char/int 实例）
    return r + s;                 // 80
}
