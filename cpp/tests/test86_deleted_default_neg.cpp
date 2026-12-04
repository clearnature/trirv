struct N { int i; N(int v) : i(v) {} };
struct U { int i; N n; };
int main() {
    U u;
    return u.i;
}
