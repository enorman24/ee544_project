/* Jacobi 5-point stencil with a 2D block decomposition. The upper half of the
 * grid is split into 4 CPU tiles side by side (column blocks, as Ocean's
 * non-contiguous subgrids); the accelerator owns the lower half. Each agent
 * sweeps its own tile; neighbours read each other's halo.
 *
 * usage: stencil_tiles ROWS COLS PAD_DOUBLES SWEEPS ROWS_PER_TURN
 *   PAD_DOUBLES: unused doubles at the end of each grid row, so a row is
 *     COLS + PAD_DOUBLES doubles apart from the next (0 = packed rows).
 *   ROWS_PER_TURN: tile rows an agent computes per baton turn (the
 *     interleaving quantum).
 * Agents 0-3 are CPUs, 4 the accelerator (a CPU loop, relabeled).
 */
#include <stdio.h>
#include <stdlib.h>
#include "baton.h"

#define CPUS 4
#define AGENTS 5
static int rows, cols, row_stride, sweeps, rows_per_turn;   /* row_stride: doubles per grid row */
static double *grid[2];
static int r_lo[AGENTS], r_hi[AGENTS], c_lo[AGENTS], c_hi[AGENTS];

static double *alloc_buffer(const char *name, size_t bytes) {
    double *b = aligned_alloc(4096, (bytes + 4095) / 4096 * 4096);
    VALGRIND_PRINTF("DGC BUF %s %p %zu shared\n", name, (void *)b, bytes);
    return b;
}

static void sweep(const double *in, double *out, int r0, int r1, int c0, int c1) {
    for (int i = r0; i < r1; i++) {
        if (i == 0 || i == rows - 1) continue;
        for (int j = c0; j < c1; j++) {
            if (j == 0 || j == cols - 1) continue;
            out[i * row_stride + j] = 0.2 * (in[i * row_stride + j] + in[(i - 1) * row_stride + j] +
                                             in[(i + 1) * row_stride + j] + in[i * row_stride + j - 1] +
                                             in[i * row_stride + j + 1]);
        }
    }
}

static void *worker(void *arg) {
    int a = (int)(long)arg;
    baton_take(a);   /* first-touch initialization of the agent's own tile in both grids */
    for (int i = r_lo[a]; i < r_hi[a]; i++)
        for (int j = c_lo[a]; j < c_hi[a]; j++)
            grid[0][i * row_stride + j] = grid[1][i * row_stride + j] =
                ((i * cols + j) * 7919) % 1000 / 1000.0;
    baton_give(a, 0);
    int tile_rows = r_hi[a] - r_lo[a];
    int turns = (rows / 2 + rows_per_turn - 1) / rows_per_turn;   /* same for every agent: a barrier per sweep */
    int per_turn = (tile_rows + turns - 1) / turns;
    for (int s = 0; s < sweeps; s++) {
        const double *in = grid[s & 1];
        double *out = grid[(s + 1) & 1];
        for (int t = 0; t < turns; t++) {
            baton_take(a);
            int r0 = r_lo[a] + t * per_turn, r1 = r0 + per_turn;
            if (r1 > r_hi[a]) r1 = r_hi[a];
            if (r0 < r1) sweep(in, out, r0, r1, c_lo[a], c_hi[a]);
            baton_give(a, s == sweeps - 1 && t == turns - 1);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 6) {
        fprintf(stderr, "usage: stencil_tiles ROWS COLS PAD_DOUBLES SWEEPS ROWS_PER_TURN\n");
        return 2;
    }
    rows = atoi(argv[1]); cols = atoi(argv[2]); row_stride = cols + atoi(argv[3]);
    sweeps = atoi(argv[4]); rows_per_turn = atoi(argv[5]);
    for (int a = 0; a < CPUS; a++) {
        r_lo[a] = 0; r_hi[a] = rows / 2;
        c_lo[a] = a * cols / CPUS; c_hi[a] = (a + 1) * cols / CPUS;
    }
    r_lo[CPUS] = rows / 2; r_hi[CPUS] = rows; c_lo[CPUS] = 0; c_hi[CPUS] = cols;
    size_t bytes = (size_t)rows * row_stride * sizeof(double);
    grid[0] = alloc_buffer("grid0", bytes);
    grid[1] = alloc_buffer("grid1", bytes);
    int agent_of_thread[AGENTS] = {0, 1, 2, 3, 4};
    baton_init(AGENTS, agent_of_thread);
    pthread_t th[AGENTS];
    for (long a = 0; a < AGENTS; a++) pthread_create(&th[a], 0, worker, (void *)a);
    for (int a = 0; a < AGENTS; a++) pthread_join(th[a], 0);
    VALGRIND_PRINTF("DGC END\n");
    double sum = 0;
    for (int i = 0; i < rows; i++)
        for (int j = 0; j < cols; j++) sum += grid[sweeps & 1][i * row_stride + j];
    printf("checksum %.6f\n", sum);
    return 0;
}
