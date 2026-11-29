/* Shared hash index: 4 CPU threads run a YCSB-style mix of GETs and in-place
 * PUTs on one open-addressing hash table; the accelerator (a lookup engine,
 * Widx-style) runs GET batches on the same table. Keys follow a Zipf
 * distribution (YCSB's skew 0.99 by default). Only the 16 B index entries are
 * traced, not the values a real key-value store would hold.
 *
 * usage: hash_index SLOTS OPS_PER_TURN TURNS PUT_PERCENT ZIPF_THETA ACCEL_GETS_PER_TURN SEED
 * Agents 0-3 are CPUs, 4 the accelerator (a CPU loop, relabeled). SEED picks
 * the keys each agent draws.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "baton.h"

#define CPUS 4
#define AGENTS 5
typedef struct { uint64_t key, value; } slot_t;   /* 16 B: 4 slots per line */

static slot_t *table;
static uint64_t slots, keys, run_seed;
static int ops_per_turn, turns, put_percent, accel_gets;
static double *zipf_cdf;   /* over key ranks; private to the generator, not traced */
static uint64_t *results;  /* the accelerator's GET results, private to it */

static uint64_t hash(uint64_t k) { k ^= k >> 33; k *= 0xff51afd7ed558ccdULL; k ^= k >> 33; return k; }

static uint64_t next_rand(uint64_t *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }

static uint64_t zipf_key(uint64_t *s) {
    double u = (next_rand(s) >> 11) * (1.0 / 9007199254740992.0);
    uint64_t lo = 0, hi = keys - 1;
    while (lo < hi) { uint64_t mid = (lo + hi) / 2; if (zipf_cdf[mid] < u) lo = mid + 1; else hi = mid; }
    /* Scatter ranks over the key space so hot keys are not adjacent. */
    return hash(lo + 1) % (keys * 4) + 1;
}

static slot_t *find(uint64_t key) {
    for (uint64_t i = hash(key) % slots;; i = (i + 1) % slots)
        if (table[i].key == key || table[i].key == 0) return &table[i];
}

static void *worker(void *arg) {
    int a = (int)(long)arg;
    volatile uint64_t sink = 0;   /* on the stack, so not traced */
    /* Distinct per agent and per SEED; the xorshift state must not be 0. */
    uint64_t rng = (0x9E3779B97F4A7C15ULL * (a + 1) ^ hash(run_seed)) | 1;
    for (int t = 0; t < turns; t++) {
        baton_take(a);
        if (a < CPUS) {
            for (int i = 0; i < ops_per_turn; i++) {
                uint64_t key = zipf_key(&rng);
                slot_t *s = find(key);
                if ((int)(next_rand(&rng) % 100) < put_percent) { s->key = key; s->value += key; }
                else if (s->key == key) sink += s->value;   /* GET */
            }
        } else {
            for (int i = 0; i < accel_gets; i++) {
                slot_t *s = find(zipf_key(&rng));
                results[i % 512] = s->value;
            }
        }
        baton_give(a, t == turns - 1);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 8) {
        fprintf(stderr, "usage: hash_index SLOTS OPS_PER_TURN TURNS PUT_PERCENT ZIPF_THETA "
                        "ACCEL_GETS_PER_TURN SEED\n");
        return 2;
    }
    slots = strtoull(argv[1], 0, 10); ops_per_turn = atoi(argv[2]); turns = atoi(argv[3]);
    put_percent = atoi(argv[4]); double theta = atof(argv[5]); accel_gets = atoi(argv[6]);
    run_seed = strtoull(argv[7], 0, 10);
    keys = slots / 2;   /* load factor 0.5 when every key is present */
    zipf_cdf = malloc(keys * sizeof(double));
    double sum = 0;
    for (uint64_t r = 0; r < keys; r++) sum += 1.0 / pow((double)(r + 1), theta);
    double acc = 0;
    for (uint64_t r = 0; r < keys; r++) { acc += 1.0 / pow((double)(r + 1), theta) / sum; zipf_cdf[r] = acc; }
    zipf_cdf[keys - 1] = 1.0;
    table = aligned_alloc(4096, slots * sizeof(slot_t));
    results = aligned_alloc(4096, 512 * sizeof(uint64_t));
    VALGRIND_PRINTF("DGC BUF table %p %zu shared\n", (void *)table, (size_t)(slots * sizeof(slot_t)));
    VALGRIND_PRINTF("DGC BUF results %p %zu 4\n", (void *)results, (size_t)(512 * sizeof(uint64_t)));
    VALGRIND_PRINTF("DGC PHASE 0\n");   /* CPU 0 loads every key once */
    for (uint64_t i = 0; i < slots; i++) table[i].key = table[i].value = 0;
    for (uint64_t k = 1; k <= keys; k++) { uint64_t key = hash(k) % (keys * 4) + 1; slot_t *s = find(key); s->key = key; s->value = k; }
    VALGRIND_PRINTF("DGC PHASE 4\n");
    for (int i = 0; i < 512; i++) results[i] = 0;
    int agent_of_thread[AGENTS] = {0, 1, 2, 3, 4};
    baton_init(AGENTS, agent_of_thread);
    pthread_t th[AGENTS];
    for (long a = 0; a < AGENTS; a++) pthread_create(&th[a], 0, worker, (void *)a);
    for (int a = 0; a < AGENTS; a++) pthread_join(th[a], 0);
    VALGRIND_PRINTF("DGC END\n");
    uint64_t check = 0;
    for (uint64_t i = 0; i < slots; i++) check += table[i].value;
    printf("checksum %llu\n", (unsigned long long)check);
    return 0;
}
