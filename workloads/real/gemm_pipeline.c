/* GEMM pipeline traced for the real-trace path (workloads/real/README.md).
 *
 * usage: gemm_pipeline N ITERATIONS
 *
 * Each iteration is one batch through a CPU -> accelerator -> CPU pipeline:
 * the CPU writes new inputs A and B (N x N floats), gemm_kernel computes
 * C = A x B in the accelerator phase, and the CPU reduces C into row_sum, its
 * own buffer. The kernel runs on the CPU like any other code; only the
 * converter labels its accesses as the accelerator's. Iteration 0 is the
 * warm-up; window "steady" covers the rest.
 *
 * The markers are Valgrind client requests, which print to the Lackey log in
 * order with the memory accesses and do nothing outside Valgrind. Each is also
 * a compiler barrier (its asm clobbers memory), so no buffer access moves
 * across a phase boundary.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <valgrind/valgrind.h>

#define CPU 0
#define ACCELERATOR 1

static float *alloc_buffer(const char *name, size_t bytes, const char *owner) {
    /* Line-aligned, so no line holds two buffers. */
    float *buffer = aligned_alloc(64, (bytes + 63) / 64 * 64);
    if (buffer == NULL) {
        fprintf(stderr, "gemm_pipeline: cannot allocate %s\n", name);
        exit(1);
    }
    VALGRIND_PRINTF("DGC BUF %s %p %zu %s\n", name, (void *)buffer, bytes, owner);
    return buffer;
}

static void gemm_kernel(int n, const float *a, const float *b, float *c) {
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            float sum = 0.0f;
            for (int k = 0; k < n; k++)
                sum += a[i * n + k] * b[k * n + j];
            c[i * n + j] = sum;
        }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: gemm_pipeline N ITERATIONS\n");
        return 2;
    }
    int n = atoi(argv[1]), iterations = atoi(argv[2]);
    if (n < 1 || n > 1024 || iterations < 1) {
        fprintf(stderr, "gemm_pipeline: need 1 <= N <= 1024 and ITERATIONS >= 1\n");
        return 2;
    }
    size_t matrix_bytes = (size_t)n * n * sizeof(float);
    float *a = alloc_buffer("A", matrix_bytes, "shared");
    float *b = alloc_buffer("B", matrix_bytes, "shared");
    float *c = alloc_buffer("C", matrix_bytes, "shared");
    float *row_sum = alloc_buffer("row_sum", (size_t)n * sizeof(float), "0");

    uint32_t seed = 12345;
    double checksum = 0.0;
    for (int it = 0; it < iterations; it++) {
        if (it == 1)
            VALGRIND_PRINTF("DGC WINDOW BEGIN steady\n");
        VALGRIND_PRINTF("DGC PHASE %d\n", CPU);
        for (int i = 0; i < n * n; i++) {
            seed = seed * 1664525u + 1013904223u;
            a[i] = (float)(seed >> 24) / 256.0f;
            b[i] = (float)((seed >> 16) & 0xff) / 256.0f;
        }
        VALGRIND_PRINTF("DGC PHASE %d\n", ACCELERATOR);
        gemm_kernel(n, a, b, c);
        VALGRIND_PRINTF("DGC PHASE %d\n", CPU);
        for (int i = 0; i < n; i++) {
            float sum = 0.0f;
            for (int j = 0; j < n; j++)
                sum += c[i * n + j];
            row_sum[i] = sum;
        }
        for (int i = 0; i < n; i++)
            checksum += row_sum[i];
    }
    if (iterations > 1)
        VALGRIND_PRINTF("DGC WINDOW END steady\n");
    VALGRIND_PRINTF("DGC END\n");
    printf("checksum %.6f\n", checksum);
    free(a);
    free(b);
    free(c);
    free(row_sum);
    return 0;
}
