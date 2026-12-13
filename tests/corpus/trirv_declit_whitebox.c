/* trirv_declit 白盒探针（B4.5-0′，2026-12-13）——单 TU，自己 #include 被测内核 cc/trirv_declit.c。
 * 只在宿主编译运行（tests/trirv_declit_unit.py：gcc 严格档 + clang ASan/UBSan 两列）；guest 一侧
 * 由 tests/trirv_float_libc_e2e.py 的 strtod 列覆盖。stdin 每行一条命令，stdout 每行一个结果，
 * 输入输出都是十进制 / 文本，便于 Python 侧用大整数独立核对。
 *
 *   mul <十进制> <f>          a ×= f
 *   pow3 <十进制> <k>         a ×= 3^k
 *   pow10 <十进制> <k>        a ×= 10^k
 *   sub <a> <b>               a − b
 *   mac <a> <f> <shift>       f × a × 2^(32·shift)
 *   div <a> <b>               小商除法："q rem"
 *   lit <字面量文本>          trv_declit（允许数字分隔符）："hi lo rc kind consumed path werr"
 *   lib <文本>                trv_declit（len < 0、不允许分隔符，strtod 口径）："hi lo rc kind consumed path werr has_digit neg"
 *   nowin <0|1>               窗口路径开关（0 关、1 开）
 *   kmax <n>                  进大数的有效数字上限
 *   win <v0> <f1> [<f2> …]    窗口模式的乘法链：自 v0 起依次 ×= f，每步一行 "n sh err M abs"
 *   cmp <Ma> <sha> <erra> <Mb> <shb> <errb>    带误差界的比较 trv_dl_wcmp
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../cc/trirv_declit.c"

#define POOL 4096
static trv_dl_limb *pool;

static TrvDlBig mk(int slot){ TrvDlBig b; trv_dl_init(&b,pool+slot*POOL,POOL); return b; }

/* 十进制串 → 大数（按位 ×10 + d）。 */
static TrvDlBig num(const char *dec,int slot){
    TrvDlBig a=mk(slot); int i;
    for(i=0;dec[i];i++){
        if(trv_dl_mul_small(&a,10)||trv_dl_add_small(&a,(trv_dl_u64)(dec[i]-'0'))){ fprintf(stderr,"BUILD CAP\n"); exit(9); }
    }
    return a;
}

/* 大数 → 十进制。 */
static void dec(const TrvDlBig *x){
    trv_dl_limb t[POOL]; TrvDlBig b; int out[4600],k=0,i;
    trv_dl_init(&b,t,POOL); trv_dl_copy(&b,x);
    if(b.n==0){ printf("0"); return; }
    while(b.n>0){
        trv_dl_u64 r=0;
        for(i=b.n-1;i>=0;i--){ trv_dl_u64 cur=r*TRV_DL_BASE+b.w[i]; b.w[i]=(trv_dl_limb)(cur/1000000000ULL); r=cur%1000000000ULL; }
        out[k++]=(int)r; trv_dl_trim(&b);
    }
    printf("%d",out[k-1]); for(i=k-2;i>=0;i--) printf("%09d",out[i]);
}

static void out_lit(const char *s,int len,int allow_sep,int ext){
    TrvDlOut o; int rc;
    rc=trv_declit(s,len,allow_sep,&o);
    printf("%llu %llu %d %d %d %d %d",(unsigned long long)o.hi,(unsigned long long)o.lo,rc,o.kind,o.consumed,o.path,o.werr);
    if(ext) printf(" %d %d",o.has_digit,o.neg);
}

/* 窗口模式的乘法链：每步打印 n / sh / err / 现有 limb 的值 M / 绝对误差界（相对界折算）。 */
static void win_chain(char *args){
    trv_dl_limb w[2*TRV_DL_WIN+3]; TrvDlBig a,ab,full;
    char *tok=strtok(args," \t\n"); 
    if(!tok) return;
    full=num(tok,0);                                 /* 真值由调用方的 Python 侧独立跟踪；这里只管窗口里的数 */
    trv_dl_init(&a,w,TRV_DL_WIN); a.drop=1;
    trv_dl_top(&a,&full);                            /* 放不下就取顶 TRV_DL_WIN 个 limb（字面量的有效数字大数 → 窗口）*/
    trv_dl_init(&ab,w+TRV_DL_WIN,TRV_DL_WIN+3); trv_dl_errbig(&ab,&a);
    printf("%d %d %llu ",a.n,a.sh,(unsigned long long)a.err); dec(&a); printf(" "); dec(&ab); printf("\n");
    while((tok=strtok(NULL," \t\n"))!=NULL){
        trv_dl_u64 f=strtoull(tok,NULL,10);
        if(trv_dl_mul_small(&a,f)){ printf("CAP\n"); return; }
        if(trv_dl_errbig(&ab,&a)){ printf("CAP\n"); return; }
        printf("%d %d %llu ",a.n,a.sh,(unsigned long long)a.err); dec(&a); printf(" "); dec(&ab); printf("\n");
    }
}

/* 带误差界的比较：操作数由 limb 值 M、sh、相对界计数 err 直接给定。 */
static void wcmp_cmd(char *args){
    static const char *sep=" \t\n";
    char *t=strtok(args,sep); TrvDlBig a,b,ma,mb; trv_dl_limb wm[2][TRV_DL_WIN+3];
    if(!t) return; a=num(t,0);
    t=strtok(NULL,sep); if(!t) return; a.sh=atoi(t);
    t=strtok(NULL,sep); if(!t) return; a.err=strtoull(t,NULL,10);
    t=strtok(NULL,sep); if(!t) return; b=num(t,1);
    t=strtok(NULL,sep); if(!t) return; b.sh=atoi(t);
    t=strtok(NULL,sep); if(!t) return; b.err=strtoull(t,NULL,10);
    trv_dl_init(&ma,wm[0],TRV_DL_WIN+3); trv_dl_init(&mb,wm[1],TRV_DL_WIN+3);
    if(trv_dl_errbig(&ma,&a)||trv_dl_errbig(&mb,&b)){ printf("CAP\n"); return; }
    printf("%d ",trv_dl_wcmp(&a,&b)); dec(&ma); printf(" "); dec(&mb); printf("\n");
}

int main(void){
    static char line[400000],cmd[16],a[9000],b[9000];
    pool=(trv_dl_limb*)malloc(sizeof(trv_dl_limb)*8*POOL);
    if(!pool) return 9;
    while(fgets(line,(int)sizeof line,stdin)){
        unsigned f; int sh; trv_dl_u64 q=0; TrvDlBig x,y,vn,r,rem; char *rest;
        if(line[0]=='#'||line[0]=='\n') continue;
        if(sscanf(line,"%15s",cmd)!=1) continue;
        rest=line+strlen(cmd);
        if(!strcmp(cmd,"mul")){ sscanf(line,"%*s %8999s %u",a,&f); x=num(a,0); trv_dl_mul_small(&x,(trv_dl_u64)f); dec(&x); }
        else if(!strcmp(cmd,"pow3")){ sscanf(line,"%*s %8999s %u",a,&f); x=num(a,0); trv_dl_mul_pow3(&x,f); dec(&x); }
        else if(!strcmp(cmd,"pow10")){ sscanf(line,"%*s %8999s %u",a,&f); x=num(a,0); trv_dl_mul_pow10(&x,f); dec(&x); }
        else if(!strcmp(cmd,"sub")){ sscanf(line,"%*s %8999s %8999s",a,b); x=num(a,0); y=num(b,1); trv_dl_sub(&x,&y); dec(&x); }
        else if(!strcmp(cmd,"mac")){ sscanf(line,"%*s %8999s %u %d",a,&f,&sh); x=num(a,0); y=mk(3); trv_dl_zero(&y); trv_dl_mac(&y,&x,(trv_dl_limb)f,sh); dec(&y); }
        else if(!strcmp(cmd,"div")){
            sscanf(line,"%*s %8999s %8999s",a,b); x=num(a,2); y=num(b,3); vn=mk(4); r=mk(5); rem=mk(6);
            if(trv_dl_divmod(&x,&y,&vn,&r,&rem,&q)) printf("ERR"); else { printf("%llu ",(unsigned long long)q); dec(&rem); }
        }
        else if(!strcmp(cmd,"lit")){
            int n;
            while(*rest==' ') rest++;
            n=(int)strlen(rest);
            while(n>0&&(rest[n-1]=='\n'||rest[n-1]=='\r')) rest[--n]=0;
            out_lit(rest,n,1,0);
        }
        else if(!strcmp(cmd,"lib")){                /* 命令名后恰好一个空格，其余原样（前导空白是要测的输入）*/
            if(*rest==' ') rest++;
            { int n=(int)strlen(rest);
              while(n>0&&(rest[n-1]=='\n'||rest[n-1]=='\r')) rest[--n]=0;
              out_lit(rest,-1,0,1); }
        }
        else if(!strcmp(cmd,"nowin")){ sscanf(line,"%*s %d",&sh); trv_dl_window=sh?1:0; printf("%d",trv_dl_window); }
        else if(!strcmp(cmd,"kmax")){ sscanf(line,"%*s %d",&sh); trv_dl_kmax=sh; printf("%d",trv_dl_kcap()); }
        else if(!strcmp(cmd,"win")){ while(*rest==' ') rest++; win_chain(rest); continue; }
        else if(!strcmp(cmd,"cmp")){ while(*rest==' ') rest++; wcmp_cmd(rest); continue; }
        else continue;
        printf("\n"); fflush(stdout);
    }
    return 0;
}
