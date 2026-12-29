/* host-only, binary shift: 本文件在宿主上构建/运行，<< >> 与 & | ^ 是宿主二进制语义，不进入 guest 自举路径。 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

/* 5 trits (each 0,1,2) -> 1 byte; 3^5 = 243 < 256, lossless */
static uint8_t pack5(const int t[5]) {
    int b = 0;
    for (int i = 0; i < 5; i++) b = b * 3 + t[i];      /* b in [0,242] */
    return (uint8_t)(((b * 256) + 242) / 243);        /* scale into [0,255] */
}

static void unpack5(uint8_t byte, int t[5]) {
    int b = byte;
    for (int i = 0; i < 5; i++) {
        b = b * 3;
        t[i] = b >> 8;        /* 0..2, no division */
        b &= 0xFF;
    }
}

/* 40-trit word = 8 trytes = 8 bytes（ADR-01 v2） */
static void pack40(const int t[40], uint8_t out[8]) {
    for (int g = 0; g < 8; g++) out[g] = pack5(t + 5 * g);
}
static void unpack40(const uint8_t in[8], int t[40]) {
    for (int g = 0; g < 8; g++) unpack5(in[g], t + 5 * g);
}

/* trit-level adder for unbalanced ternary (0,1,2) */
static int trit_add(int a, int b, int *carry) {
    int s = a + b + *carry;
    *carry = (s >= 3) ? 1 : 0;
    if (*carry) s -= 3;
    return s;
}

int main(void) {
    int fail = 0;

    printf("=== Test 1: 5-trit <-> byte lossless (exhaustive 3^5=243) ===\n");
    uint8_t seen[256] = {0};
    int used = 0, collisions = 0, err = 0;
    for (int b = 0; b < 243; b++) {
        int t[5], v = b;
        for (int i = 4; i >= 0; i--) { t[i] = v % 3; v /= 3; }
        uint8_t p = pack5(t);
        if (seen[p]) collisions++; else { seen[p] = 1; used++; }
        int u[5]; unpack5(p, u);
        if (memcmp(t, u, sizeof t) != 0) {
            if (err < 3)
                printf("  FAIL %d%d%d%d%d -> byte %u -> %d%d%d%d%d\n",
                       t[0],t[1],t[2],t[3],t[4],p,u[0],u[1],u[2],u[3],u[4]);
            err++;
        }
    }
    printf("  combos=243  failed=%d  collisions=%d  bytes_used=%d/256\n",
           err, collisions, used);
    fail += err + collisions;

    printf("\n=== Test 2: sample mappings ===\n");
    int samples[][5] = {{0,0,0,0,0},{0,0,0,0,1},{0,0,0,1,2},
                        {0,0,1,0,0},{0,1,2,0,1},{1,1,1,1,1},{2,2,2,2,2}};
    for (int i = 0; i < 7; i++) {
        uint8_t p = pack5(samples[i]);
        int u[5]; unpack5(p, u);
        printf("  %d%d%d%d%d -> byte %3u -> %d%d%d%d%d  %s\n",
               samples[i][0],samples[i][1],samples[i][2],samples[i][3],samples[i][4],
               p, u[0],u[1],u[2],u[3],u[4],
               memcmp(samples[i],u,sizeof u)==0 ? "OK":"FAIL");
    }

    printf("\n=== Test 3: 40-trit word (8 trytes) roundtrip ===\n");
    int t40[40], u40[40];
    uint8_t b8[8];
    for (int i = 0; i < 40; i++) t40[i] = (i * i + 1) % 3;
    pack40(t40, b8);
    unpack40(b8, u40);
    int e40 = memcmp(t40, u40, sizeof t40) != 0;
    printf("  40 trits -> 8 bytes -> 40 trits: %s\n", e40 ? "FAIL" : "PASS");
    printf("  packed bytes:"); for (int i = 0; i < 8; i++) printf(" %3u", b8[i]); printf("\n");
    fail += e40;

    printf("\n=== Test 4: trit adder with carry (unbalanced 0,1,2) ===\n");
    int carry = 0;
    for (int i = 0; i < 6; i++) {
        int a = i % 3, b = (i * 2) % 3, cin = carry;
        int s = trit_add(a, b, &carry);
        printf("  %d + %d + carry(%d) = %d, cout=%d\n", a, b, cin, s, carry);
    }

    printf("\n=== RESULT: %s (%d failures) ===\n", fail ? "FAIL" : "ALL PASS", fail);
    return fail ? 1 : 0;
}
