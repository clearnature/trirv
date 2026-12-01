/* M14 基准: 12×12 矩阵乘法（schoolbook 1728 乘）——三进制 VM 实测上界 */
int A[144]; int B[144]; int C[144];
int main(){
  int i = 0;
  while (i < 144) { A[i] = i*3 + 1; B[i] = i*2 + 7; i = i + 1; }
  i = 0;
  while (i < 12) {
    int j = 0;
    while (j < 12) {
      int k = 0; int s = 0;
      while (k < 12) { s = s + A[i*12+k]*B[k*12+j]; k = k + 1; }
      C[i*12+j] = s; j = j + 1;
    }
    i = i + 1;
  }
  int s2 = 0; i = 0;
  while (i < 144) { s2 = s2 + C[i]; i = i + 1; }
  return s2 & 255;
}
