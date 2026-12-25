/* trirv_driver.c —— W5.3/S1.4 B3 P0：宿主单入口 C/C++ 模式分派门面（只做路由，不改前端语义）。
 *
 * 语言选择优先级：显式 --lang=c / --lang=c++ > --hir（HIR 消费，走 C 后端 > 输入后缀
 * （.c/.hir→C；.cpp/.cc/.cxx/.C→C++）> argv[0] 兼容名（trirv-cxx* / tricpp* 默认 C++）。
 * 后端二进制可经 TRV_DRIVER_C_BIN / TRV_DRIVER_CPP_BIN 指定，默认 ./cc/bin/trirv_cc / ./tricpp。
 * 透传其余 argv 与环境；返回子进程退出码。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef TRV_UNIFIED_INPROCESS
extern int trirv_cc_main(int argc, char **argv);
extern int trirv_cpp_main(int argc, char **argv);
#endif

enum { LANG_AUTO = 0, LANG_C = 1, LANG_CPP = 2 };

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') {
            b = p + 1;
        }
    }
    return b;
}

static int has_ext(const char *path, const char *ext) {
    size_t n = strlen(path);
    size_t m = strlen(ext);
    return n >= m && !strcmp(path + n - m, ext);
}

static int input_lang(const char *arg) {
    if (has_ext(arg, ".cpp") || has_ext(arg, ".cc") || has_ext(arg, ".cxx") ||
        has_ext(arg, ".C")) {
        return LANG_CPP;
    }
    if (has_ext(arg, ".c") || has_ext(arg, ".hir")) {
        return LANG_C;
    }
    return LANG_AUTO;
}

static int run_child(char **argv) {
#if defined(_WIN32)
    return _spawnvp(_P_WAIT, argv[0], (const char *const *)argv);
#else
    pid_t pid = fork();
    if (pid < 0) {
        return 127;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) {
        return 127;
    }
    if (WIFEXITED(st)) {
        return WEXITSTATUS(st);
    }
    if (WIFSIGNALED(st)) {
        return 128 + WTERMSIG(st);
    }
    return 1;
#endif
}

int main(int argc, char **argv) {
    int lang = LANG_AUTO;
    int hir = 0;
    int na = 1;
    int i;
    char **child = malloc(sizeof(char *) * (size_t)(argc + 2));

    if (child == NULL) {
        fprintf(stderr, "trirv driver: out of memory\n");
        return 2;
    }
    child[0] = NULL;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--lang")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "trirv driver: --lang needs c or c++\n");
                return 2;
            }
            i++;
            if (!strcmp(argv[i], "c")) {
                lang = LANG_C;
            } else if (!strcmp(argv[i], "c++")) {
                lang = LANG_CPP;
            } else {
                fprintf(stderr, "trirv driver: unknown language '%s'\n", argv[i]);
                return 2;
            }
            continue;
        }
        if (!strncmp(argv[i], "--lang=", 7)) {
            if (!strcmp(argv[i] + 7, "c")) {
                lang = LANG_C;
            } else if (!strcmp(argv[i] + 7, "c++")) {
                lang = LANG_CPP;
            } else {
                fprintf(stderr, "trirv driver: unknown language '%s'\n", argv[i] + 7);
                return 2;
            }
            continue;
        }
        if (!strcmp(argv[i], "--hir")) {
            hir = 1;
            child[na++] = argv[i];
            continue;
        }
        child[na++] = argv[i];
    }
    if (hir) {
        lang = LANG_C; /* --hir 恒为 HIR 消费模式（走 C 后端 --hir 入口） */
    } else if (lang == LANG_AUTO) {
        lang = LANG_C;
        {
            const char *bn = base_name(argv[0]);
            const char *inp = NULL;
            if (!strncmp(bn, "tricpp", 6) || !strncmp(bn, "trirv-cxx", 9)) {
                lang = LANG_CPP;
            } else {
                for (i = 1; i < na; i++) {
                    if (!strcmp(child[i], "-l") || !strcmp(child[i], "-I")) {
                        i++;
                        continue;
                    }
                    if (child[i][0] == '-') {
                        continue;
                    }
                    inp = child[i];
                    break;
                }
                if (inp != NULL) {
                    int l = input_lang(inp);
                    if (l == LANG_AUTO) {
                        fprintf(stderr, "trirv driver: cannot infer language from '%s'\n", inp);
                        return 2;
                    }
                    lang = l;
                }
            }
        }
    }
    {
        const char *backend = NULL;
        if (lang == LANG_CPP) {
            backend = getenv("TRV_DRIVER_CPP_BIN");
            if (backend == NULL || !backend[0]) {
                backend = "./tricpp";
            }
        } else {
            backend = getenv("TRV_DRIVER_C_BIN");
            if (backend == NULL || !backend[0]) {
                backend = "./cc/bin/trirv_cc";
            }
        }
        child[0] = (char *)backend;
    }
    child[na] = NULL;
    if (na == 1 && lang != LANG_CPP) {
        fprintf(stderr, "trirv driver: no arguments\n");
        return 2;
    }
#ifdef TRV_UNIFIED_INPROCESS
    if (lang == LANG_CPP) {
        return trirv_cpp_main(na, child);
    }
    return trirv_cc_main(na, child);
#else
    return run_child(child);
#endif
}
