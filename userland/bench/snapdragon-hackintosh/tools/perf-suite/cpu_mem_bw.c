/*
 * cpu_mem_bw.c - Cross-platform multi-threaded CPU memory bandwidth benchmark
 *                (macOS / Linux / Windows ARM64, identical kernel & accounting).
 *
 * Measures sustained DRAM bandwidth (Read, Write, Copy, Triad) across a working
 * set larger than all CPU caches + LLCC (default 256 MiB total per test).
 *
 * Build:
 *   Linux:   cc -O3 -o cpu_mem_bw cpu_mem_bw.c -lpthread
 *   macOS:   clang -O3 -o cpu_mem_bw cpu_mem_bw.c -lpthread
 *   Win11:   clang -O3 -o cpu_mem_bw.exe cpu_mem_bw.c
 *            or cl /O2 /Fe:cpu_mem_bw.exe cpu_mem_bw.c
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#endif

static double now_sec(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER cnt;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return (double)cnt.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

static void *alloc_aligned(size_t align, size_t bytes)
{
#ifdef _WIN32
    return _aligned_malloc(bytes, align);
#else
    void *p = NULL;
    if (posix_memalign(&p, align, bytes) != 0) return NULL;
    return p;
#endif
}

static void free_aligned(void *p)
{
#ifdef _WIN32
    _aligned_free(p);
#else
    free(p);
#endif
}

typedef enum {
    OP_READ = 0,
    OP_WRITE = 1,
    OP_COPY = 2,
    OP_TRIAD = 3
} op_t;

typedef struct {
    volatile uint64_t *a;
    volatile uint64_t *b;
    volatile uint64_t *c;
    size_t start_idx;
    size_t end_idx;
    int iters;
    op_t op;
    uint64_t sink;
    /* Barrier sync */
#ifdef _WIN32
    SYNCHRONIZATION_BARRIER *bar;
#else
    pthread_mutex_t *mtx;
    pthread_cond_t *cv;
    int *arrived;
    int *gen;
    int nthreads;
#endif
} worker_arg_t;

static void sync_barrier(worker_arg_t *w)
{
#ifdef _WIN32
    EnterSynchronizationBarrier(w->bar, 0);
#else
    pthread_mutex_lock(w->mtx);
    int g = *w->gen;
    if (++(*w->arrived) == w->nthreads) {
        *w->arrived = 0;
        (*w->gen)++;
        pthread_cond_broadcast(w->cv);
    } else {
        while (*w->gen == g) pthread_cond_wait(w->cv, w->mtx);
    }
    pthread_mutex_unlock(w->mtx);
#endif
}

static void run_kernel(worker_arg_t *w)
{
    uint64_t *a = (uint64_t *)(uintptr_t)w->a;
    uint64_t *b = (uint64_t *)(uintptr_t)w->b;
    uint64_t *c = (uint64_t *)(uintptr_t)w->c;
    size_t s = w->start_idx;
    size_t e = w->end_idx & ~(size_t)7;
    uint64_t acc0 = 0, acc1 = 0, acc2 = 0, acc3 = 0;

    if (w->op == OP_READ) {
        for (int it = 0; it < w->iters; ++it) {
            for (size_t i = s; i < e; i += 8) {
                acc0 += a[i + 0] + a[i + 4];
                acc1 += a[i + 1] + a[i + 5];
                acc2 += a[i + 2] + a[i + 6];
                acc3 += a[i + 3] + a[i + 7];
            }
        }
        w->sink = acc0 + acc1 + acc2 + acc3;
    } else if (w->op == OP_WRITE) {
        for (int it = 0; it < w->iters; ++it) {
            uint64_t v = (uint64_t)it + 0x123456789abcdef0ULL;
            for (size_t i = s; i < e; i += 8) {
                a[i + 0] = v; a[i + 1] = v; a[i + 2] = v; a[i + 3] = v;
                a[i + 4] = v; a[i + 5] = v; a[i + 6] = v; a[i + 7] = v;
            }
        }
        w->sink = a[s];
    } else if (w->op == OP_COPY) {
        for (int it = 0; it < w->iters; ++it) {
            for (size_t i = s; i < e; i += 8) {
                a[i + 0] = b[i + 0]; a[i + 1] = b[i + 1];
                a[i + 2] = b[i + 2]; a[i + 3] = b[i + 3];
                a[i + 4] = b[i + 4]; a[i + 5] = b[i + 5];
                a[i + 6] = b[i + 6]; a[i + 7] = b[i + 7];
            }
        }
        w->sink = a[s];
    } else {
        const uint64_t k = 3ULL;
        for (int it = 0; it < w->iters; ++it) {
            for (size_t i = s; i < e; i += 8) {
                a[i + 0] = b[i + 0] + k * c[i + 0];
                a[i + 1] = b[i + 1] + k * c[i + 1];
                a[i + 2] = b[i + 2] + k * c[i + 2];
                a[i + 3] = b[i + 3] + k * c[i + 3];
                a[i + 4] = b[i + 4] + k * c[i + 4];
                a[i + 5] = b[i + 5] + k * c[i + 5];
                a[i + 6] = b[i + 6] + k * c[i + 6];
                a[i + 7] = b[i + 7] + k * c[i + 7];
            }
        }
        w->sink = a[s];
    }
}

#ifdef _WIN32
static DWORD WINAPI worker_fn(LPVOID p)
{
    worker_arg_t *w = (worker_arg_t *)p;
    sync_barrier(w);
    run_kernel(w);
    sync_barrier(w);
    return 0;
}
#else
static void *worker_fn(void *p)
{
    worker_arg_t *w = (worker_arg_t *)p;
    sync_barrier(w);
    run_kernel(w);
    sync_barrier(w);
    return NULL;
}
#endif

static int cmp_double(const void *x, const void *y)
{
    double a = *(const double *)x, b = *(const double *)y;
    return (a > b) - (a < b);
}

static void bench_op(op_t op, const char *name, uint64_t *a, uint64_t *b, uint64_t *c,
                     size_t n_u64, int nthreads, int iters, int reps)
{
    double bytes_factor = (op == OP_READ || op == OP_WRITE) ? 1.0 :
                          (op == OP_COPY ? 2.0 : 3.0);
    double total_bytes = bytes_factor * (double)(n_u64 * sizeof(uint64_t)) * (double)iters;
    double samples[32];
    if (reps > 32) reps = 32;

    worker_arg_t args[64];
    if (nthreads > 64) nthreads = 64;

#ifdef _WIN32
    SYNCHRONIZATION_BARRIER bar;
    InitializeSynchronizationBarrier(&bar, nthreads, -1);
    HANDLE th[64];
#else
    pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
    int arrived = 0, gen = 0;
    pthread_t th[64];
#endif

    size_t chunk = (n_u64 / (size_t)nthreads) & ~(size_t)7;
    volatile uint64_t anti_opt = 0;

    for (int r = -1; r < reps; ++r) { /* r = -1 is warm-up */
        for (int t = 0; t < nthreads; ++t) {
            args[t].a = a;
            args[t].b = b;
            args[t].c = c;
            args[t].start_idx = (size_t)t * chunk;
            args[t].end_idx = (t == nthreads - 1) ? (n_u64 & ~(size_t)7) : ((size_t)(t + 1) * chunk);
            args[t].iters = (r < 0) ? 1 : iters;
            args[t].op = op;
            args[t].sink = 0;
#ifdef _WIN32
            args[t].bar = &bar;
            if (t > 0) th[t] = CreateThread(NULL, 0, worker_fn, &args[t], 0, NULL);
#else
            args[t].mtx = &mtx;
            args[t].cv = &cv;
            args[t].arrived = &arrived;
            args[t].gen = &gen;
            args[t].nthreads = nthreads;
            if (t > 0) pthread_create(&th[t], NULL, worker_fn, &args[t]);
#endif
        }

        /* Sync start: main thread acts as worker 0 (never > nthreads runnable threads) */
        sync_barrier(&args[0]);
        double t0 = now_sec();
        run_kernel(&args[0]);
        sync_barrier(&args[0]);
        double dt = now_sec() - t0;

        anti_opt ^= args[0].sink;
        for (int t = 1; t < nthreads; ++t) {
#ifdef _WIN32
            WaitForSingleObject(th[t], INFINITE);
            CloseHandle(th[t]);
#else
            pthread_join(th[t], NULL);
#endif
            anti_opt ^= args[t].sink;
        }

        if (r >= 0) {
            samples[r] = total_bytes / dt / 1e9; /* GB/s (10^9 B/s) */
        }
    }

#ifdef _WIN32
    DeleteSynchronizationBarrier(&bar);
#endif

    qsort(samples, (size_t)reps, sizeof(double), cmp_double);
    double med = samples[reps / 2];
    double best = samples[reps - 1];
    double worst = samples[0];
    printf("  %-6s (%2dT): best = %7.2f GB/s | med = %7.2f GB/s | min = %7.2f GB/s  (%.2f GiB/s best)\n",
           name, nthreads, best, med, worst, best * (1e9 / (1024.0 * 1024.0 * 1024.0)));
    if (anti_opt == 0xdeadbeefcafebabeULL) fprintf(stderr, ".");
}

int main(int argc, char **argv)
{
    size_t mb = 256; /* per array; Triad touches 3 * 256 = 768 MiB */
    int iters = 4;
    int reps = 5;
    int tlist[8] = {1, 4, 8, 12};
    int tn = 4;

    for (int i = 1; i < argc; ++i) {
        if (!strncmp(argv[i], "--mb=", 5)) mb = (size_t)strtoull(argv[i] + 5, NULL, 10);
        else if (!strncmp(argv[i], "--iters=", 8)) iters = atoi(argv[i] + 8);
        else if (!strncmp(argv[i], "--reps=", 7)) reps = atoi(argv[i] + 7);
        else if (!strncmp(argv[i], "--threads=", 10)) {
            tn = 0;
            for (char *p = argv[i] + 10; *p && tn < 8;) {
                tlist[tn++] = (int)strtol(p, &p, 10);
                if (*p == ',') p++;
            }
        }
    }

    size_t bytes = mb * 1024ULL * 1024ULL;
    size_t n_u64 = bytes / sizeof(uint64_t);

    uint64_t *a = (uint64_t *)alloc_aligned(4096, bytes);
    uint64_t *b = (uint64_t *)alloc_aligned(4096, bytes);
    uint64_t *c = (uint64_t *)alloc_aligned(4096, bytes);
    if (!a || !b || !c) {
        fprintf(stderr, "Allocation failed for 3 x %zu MiB\n", mb);
        return 1;
    }

    /* Touch every page to fault in before timing */
    for (size_t i = 0; i < n_u64; i += 512) {
        a[i] = i + 1;
        b[i] = i + 2;
        c[i] = i + 3;
    }

#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    printf("cpu_mem_bw: OS=Windows pagesize=%lu array=%zu MiB (Triad=3x=%zu MiB) iters=%d reps=%d\n",
           (unsigned long)si.dwPageSize, mb, mb * 3, iters, reps);
#elif defined(__APPLE__)
    printf("cpu_mem_bw: OS=macOS pagesize=%ld array=%zu MiB (Triad=3x=%zu MiB) iters=%d reps=%d\n",
           sysconf(_SC_PAGESIZE), mb, mb * 3, iters, reps);
#else
    printf("cpu_mem_bw: OS=Linux pagesize=%ld array=%zu MiB (Triad=3x=%zu MiB) iters=%d reps=%d\n",
           sysconf(_SC_PAGESIZE), mb, mb * 3, iters, reps);
#endif

    for (int i = 0; i < tn; ++i) {
        int t = tlist[i];
        printf("=== %d thread(s) ===\n", t);
        bench_op(OP_READ,  "Read",  a, b, c, n_u64, t, iters, reps);
        bench_op(OP_WRITE, "Write", a, b, c, n_u64, t, iters, reps);
        bench_op(OP_COPY,  "Copy",  a, b, c, n_u64, t, iters, reps);
        bench_op(OP_TRIAD, "Triad", a, b, c, n_u64, t, iters, reps);
        fflush(stdout);
    }

    free_aligned(a);
    free_aligned(b);
    free_aligned(c);
    return 0;
}
