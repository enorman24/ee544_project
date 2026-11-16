# Why the current workloads don't separate the modes (measured)

From results/mode-compare/raw.csv, line mode, full budget, exclusive grant,
seed 1. Caches are 64 lines per agent; 2 agents (1 CPU, 1 accelerator).
Every directory demand lookup is a cache miss that goes to memory.

| workload | records | lookups | lines touched | evicted by own cache replacement | coherence invalidations | downgrades |
|---|---|---|---|---|---|---|
| handoff | 40,976 | 5,120 | 640 | 4,992 | 0 | 1,024 |
| bulk_shared | 66,819 | 4,637 | 1,040 | 4,213 | 148 | 148 |
| gemm | 40,453 | 2,528 | 416 | 2,384 | 16 | 160 |
| llm_decode | 49,953 | 6,240 | 392 | 5,992 | 60 | 188 |
| sparse_gather | 28,817 | 10,584 | 2,064 | 10,213 | 242 | 328 |
| flag_queue | 33,664 | 4,352 | 258 | 3,526 | 367 | 2,175 |
| read_shared | 6,553 | 120 | 48 | 0 | 12 | 60 |

Most misses happen because the agent's own small cache evicted the line
(capacity/conflict), and that part is identical in every directory mode, so
the modes can differ only in the small coherence share and in directory
evictions. Only flag_queue and read_shared have a sizeable coherence share.
Also: generators only emit traces that are correct under software handoffs,
so no trace "needs" hardware coherence; for 5 of 9 workloads the seed
changes only written values (no spread across seeds).
