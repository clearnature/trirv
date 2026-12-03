int g = 7;
void bump(void) { g = g + 5; }
int main(void) { bump(); bump(); return g; }
