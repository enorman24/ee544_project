# Mode comparison: workloads-v2

Synthetic workloads, model only (`backend: model`); not application executions. Counts are per 1,000 READ+WRITE records, median over seeds. Tracking bits are provisioned storage of the active tables ([metrics](../../docs/metrics.md#configured-metadata-storage)). Min, max, and ratios to line mode are in summary.csv.

Coherence-caused misses are every miss cause except cold, the agent's own cache replacement, and its own shared grant. Bypass-eligible lookups are an upper bound on the lookups a region permission buffer could skip, not lookups saved. Owner-region lookups are dual lookups that find the requester's own region entry, whatever its presence bit: what an owner bypass with conservative presence could skip. The smallest sufficient budget is the smallest budget from which every larger one keeps coherence-caused misses within 5% of the mode's largest budget ([comparison summaries](../../docs/metrics.md#comparison-summaries)).

Software mode has no directory, so it runs once per workload and seed, with no budget and no read grant (`-` below).

Command: `python scripts/compare_modes.py --experiment configs/experiments/workloads-v2.yml --binary build/model/model_runner --build-info build/model/model_runner.build.json --jobs 4 --work-root runs/compare --results-root results`

## partitioned_reuse-small

Trace statistics (median over seeds, 4-line regions): lines touched 96, lines touched by both 8, regions touched 27, regions touched by both 3, regions touched by both without shared line 0, mean lines per region 3.55556, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 90.5 | 55.125 | 36.625 | 54.875 | 38.875 | 90.5 | 38.875 | 0 | 77.5 | 40.875 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 8.375 |
| exclusive | x1 | line | 128 / - | 3328 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 90.5 | 55.125 | 36.625 | 54.875 | 38.875 | 90.5 | 38.875 | 0 | 77.5 | 40.875 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 8.375 |
| exclusive | x0.5 | line | 64 / - | 1728 | 348 | 317.625 | 0 | 32 | 305 | 348 | 305 | 285.875 | 335 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 90.5 | 55.125 | 36.625 | 54.875 | 38.875 | 90.5 | 38.875 | 0 | 77.5 | 40.875 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 8.375 |
| exclusive | x0.25 | line | 32 / - | 896 | 490.5 | 475.75 | 0 | 25.125 | 451.25 | 490.5 | 451.25 | 450.75 | 477.5 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 90.5 | 55.125 | 36.625 | 54.875 | 38.875 | 90.5 | 38.875 | 0 | 77.5 | 40.875 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 458.625 | 418.375 | 0 | 34.625 | 417.75 | 458.625 | 417.75 | 168.25 | 445.625 | 0 | 217.25 |
| exclusive | x0.125 | line | 16 / - | 464 | 512.375 | 499.875 | 0 | 25.125 | 475.875 | 512.375 | 475.875 | 475.375 | 499.375 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 489.75 | 473.5 | 11.625 | 29.375 | 444.25 | 489.75 | 444.25 | 201 | 476.75 | 258 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 515.5 | 492.875 | 0 | 25.5 | 476 | 515.5 | 476 | 346.75 | 502.5 | 0 | 121.5 |
| - | - | software | - / - | 0 | 0 | 58 | 0 | 0 | 39.5 | 71 | 39.5 | 0 | 58 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (68; x2: 68) | x0.25 (77.5; x2: 77.5 vs line 68) | x0.5 (68; x2: 68 vs line 68) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x2 | region | 13 | 0 | 18.5 | 36 | 0 | 0 | 0 | 0 | 1.125 | 0.125 | 17.375 | 4.125 |
| exclusive | x2 | dual | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x1 | line | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x1 | region | 13 | 0 | 18.5 | 36 | 0 | 0 | 0 | 0 | 1.125 | 0.125 | 17.375 | 4.125 |
| exclusive | x1 | dual | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x0.5 | line | 13 | 0 | 21.25 | 0 | 291.25 | 0 | 0 | 0 | 3.25 | 0 | 17.625 | 0 |
| exclusive | x0.5 | region | 13 | 0 | 18.5 | 36 | 0 | 0 | 0 | 0 | 1.125 | 0.125 | 17.375 | 4.125 |
| exclusive | x0.5 | dual | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x0.25 | line | 13 | 0 | 10.125 | 0 | 456.75 | 0 | 0 | 0 | 0 | 0 | 10.5 | 0 |
| exclusive | x0.25 | region | 13 | 0 | 18.5 | 36 | 0 | 0 | 0 | 0 | 1.125 | 0.125 | 17.375 | 4.125 |
| exclusive | x0.25 | dual | 13 | 0 | 33.625 | 0 | 377.875 | 0 | 0 | 0 | 8.25 | 0 | 25.75 | 0 |
| exclusive | x0.125 | line | 13 | 0 | 10.125 | 0 | 479.625 | 0 | 0 | 0 | 0 | 0 | 10.5 | 0 |
| exclusive | x0.125 | region | 13 | 0 | 6.75 | 11.375 | 447.5 | 0 | 0 | 0 | 0 | 0 | 7 | 4.125 |
| exclusive | x0.125 | dual | 13 | 0 | 21.75 | 0 | 443.25 | 17.5 | 0 | 0 | 3.875 | 0 | 18.125 | 0 |
| - | - | software | 13 | 0 | 0 | 0 | 0 | 0 | 58 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 9.875, HANDOFF invalidations 58, HANDOFF flushes 39.5. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.51872 | 0.852941 | 1.69343 | 1.13669 | 0.876543 | 1.13669 |
| exclusive | x1 | 1.51872 | 0.852941 | 1.69343 | 1.13669 | 0.876543 | 1.13669 |
| exclusive | x0.5 | 0.217875 | 0.173134 | 0.182605 | 0.129508 | 0.204023 | 0.129508 |
| exclusive | x0.25 | 0.147917 | 0.121466 | 0.121913 | 0.0875346 | 0.14475 | 0.0875346 |
| exclusive | x0.125 | 0.141364 | 0.116145 | 0.116029 | 0.083005 | 0.13857 | 0.083005 |

## partitioned_reuse-small-mixed

Trace statistics (median over seeds, 4-line regions): lines touched 96, lines touched by both 8, regions touched 26, regions touched by both 4, regions touched by both without shared line 0, mean lines per region 3.69231, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 107.5 | 66.375 | 47.625 | 73.75 | 59.375 | 107.5 | 59.375 | 0 | 94.5 | 45.625 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 8.25 |
| exclusive | x1 | line | 128 / - | 3328 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 107.5 | 66.375 | 47.625 | 73.75 | 59.375 | 107.5 | 59.375 | 0 | 94.5 | 45.625 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 8.25 |
| exclusive | x0.5 | line | 64 / - | 1728 | 344.125 | 318.625 | 0 | 28.625 | 301.125 | 344.125 | 301.125 | 290.5 | 331.125 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 107.5 | 66.375 | 47.625 | 73.75 | 59.375 | 107.5 | 59.375 | 0 | 94.5 | 45.625 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 81 | 34.25 | 0 | 34.75 | 34.75 | 81 | 34.75 | 0 | 68 | 0 | 8.25 |
| exclusive | x0.25 | line | 32 / - | 896 | 489.625 | 475 | 0 | 25.125 | 450.5 | 489.625 | 450.5 | 450 | 476.625 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 107.5 | 66.375 | 47.625 | 73.75 | 59.375 | 107.5 | 59.375 | 0 | 94.5 | 45.625 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 456.375 | 416.5 | 0 | 34.625 | 416.5 | 456.375 | 416.5 | 171.875 | 443.375 | 0 | 216.25 |
| exclusive | x0.125 | line | 16 / - | 464 | 512.25 | 499.75 | 0 | 25.125 | 475.75 | 512.25 | 475.75 | 475.25 | 499.25 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 495.125 | 473.25 | 18.375 | 34.875 | 446.375 | 495.125 | 446.375 | 198.25 | 482.125 | 256.875 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 515.625 | 492.75 | 0 | 25.375 | 475.75 | 515.625 | 475.75 | 346.625 | 502.625 | 0 | 123.375 |
| - | - | software | - / - | 0 | 0 | 57 | 0 | 0 | 39.5 | 70 | 39.5 | 0 | 57 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (68; x2: 68) | x0.25 (94.5; x2: 94.5 vs line 68) | x0.5 (68; x2: 68 vs line 68) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x2 | region | 13 | 0 | 18.375 | 46.625 | 0 | 0 | 0 | 0 | 0.375 | 2.5 | 18.25 | 8.875 |
| exclusive | x2 | dual | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x1 | line | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x1 | region | 13 | 0 | 18.375 | 46.625 | 0 | 0 | 0 | 0 | 0.375 | 2.5 | 18.25 | 8.875 |
| exclusive | x1 | dual | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x0.5 | line | 13 | 0 | 16.875 | 0 | 297.125 | 0 | 0 | 0 | 2.5 | 0 | 15.125 | 0 |
| exclusive | x0.5 | region | 13 | 0 | 18.375 | 46.625 | 0 | 0 | 0 | 0 | 0.375 | 2.5 | 18.25 | 8.875 |
| exclusive | x0.5 | dual | 13 | 0 | 33.75 | 0 | 0 | 0 | 0 | 0 | 8.375 | 0 | 25.75 | 0 |
| exclusive | x0.25 | line | 13 | 0 | 10.125 | 0 | 456 | 0 | 0 | 0 | 0 | 0 | 10.5 | 0 |
| exclusive | x0.25 | region | 13 | 0 | 18.375 | 46.625 | 0 | 0 | 0 | 0 | 0.375 | 2.5 | 18.25 | 8.875 |
| exclusive | x0.25 | dual | 13 | 0 | 33.625 | 0 | 375.625 | 0 | 0 | 0 | 8.25 | 0 | 25.75 | 0 |
| exclusive | x0.125 | line | 13 | 0 | 10.125 | 0 | 479.25 | 0 | 0 | 0 | 0 | 0 | 10.5 | 0 |
| exclusive | x0.125 | region | 13 | 0 | 7.125 | 18 | 441.25 | 0 | 0 | 0 | 0 | 0.375 | 7.375 | 8.625 |
| exclusive | x0.125 | dual | 13 | 0 | 20.625 | 0 | 443.5 | 17.625 | 0 | 0 | 3.875 | 0 | 17.375 | 0 |
| - | - | software | 13 | 0 | 0 | 0 | 0 | 0 | 57 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 19.375, HANDOFF invalidations 57, HANDOFF flushes 39.5. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.49733 | 0.838235 | 1.66423 | 1.13669 | 0.864198 | 1.13669 |
| exclusive | x1 | 1.49733 | 0.838235 | 1.66423 | 1.13669 | 0.864198 | 1.13669 |
| exclusive | x0.5 | 0.214067 | 0.17214 | 0.178894 | 0.131175 | 0.203414 | 0.131175 |
| exclusive | x0.25 | 0.1461 | 0.119591 | 0.12 | 0.0876804 | 0.142967 | 0.0876804 |
| exclusive | x0.125 | 0.139408 | 0.114171 | 0.114057 | 0.0830268 | 0.136652 | 0.0830268 |

## llm_serve_paged-small

Trace statistics (median over seeds, 4-line regions): lines touched 124, lines touched by both 120, regions touched 31, regions touched by both 30, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 343.153 | 210.95 | 0 | 130.929 | 193.338 | 343.153 | 193.338 | 0 | 302.538 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 264.93 | 216.227 | 137.938 | 177.956 | 218.839 | 264.93 | 218.839 | 0 | 226.913 | 153.364 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 342.886 | 211.346 | 0 | 130.929 | 192.612 | 342.886 | 192.612 | 0.334001 | 302.605 | 0 | 15.7548 |
| exclusive | x1 | line | 128 / - | 3328 | 343.22 | 211.478 | 0 | 130.194 | 193.338 | 343.22 | 193.338 | 2.47161 | 304.008 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 264.93 | 216.227 | 137.938 | 177.956 | 218.839 | 264.93 | 218.839 | 0 | 226.913 | 153.364 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 344.657 | 216.887 | 0 | 130.862 | 195.449 | 344.657 | 195.449 | 7.7777 | 311.478 | 0 | 21.504 |
| exclusive | x0.5 | line | 64 / - | 1728 | 388.978 | 259.323 | 0 | 127.188 | 210.888 | 388.978 | 210.888 | 81.1673 | 373.213 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 267.282 | 219.789 | 137.876 | 177.956 | 218.839 | 267.282 | 218.839 | 0 | 229.343 | 154.09 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 365.172 | 240.843 | 0 | 130.194 | 208.707 | 365.172 | 208.707 | 36.0965 | 332.652 | 0 | 38.3567 |
| exclusive | x0.25 | line | 32 / - | 896 | 639.38 | 570.875 | 0 | 114.295 | 278.269 | 639.38 | 278.269 | 424.182 | 623.285 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 265.331 | 216.566 | 137.672 | 177.221 | 219.637 | 265.331 | 219.637 | 1.13009 | 227.722 | 153.507 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 427.989 | 322.378 | 0 | 123.58 | 228.524 | 427.989 | 228.524 | 106.53 | 411.757 | 0 | 98.33 |
| exclusive | x0.125 | line | 16 / - | 464 | 908.047 | 901.319 | 0 | 72.0317 | 314.299 | 908.047 | 314.299 | 804.826 | 891.953 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 365.685 | 320.481 | 128.897 | 170.185 | 246.293 | 365.685 | 246.293 | 45.5361 | 349.465 | 219.305 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 766.802 | 743.934 | 0 | 103.628 | 292.986 | 766.802 | 292.986 | 291.029 | 750.582 | 0 | 386.039 |
| - | - | software | - / - | 0 | 0 | 213.16 | 0 | 0 | 217.776 | 221.109 | 217.776 | 0 | 181.697 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (304.008; x2: 302.538) | x0.25 (227.722; x2: 226.913 vs line 302.538) | x1 (311.478; x2: 302.605 vs line 302.538) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 16.095 | 24.8497 | 177.309 | 0 | 0 | 0 | 0 | 0 | 121.309 | 0 | 5.18514 | 0 |
| exclusive | x2 | region | 16.095 | 23.2465 | 49.6042 | 135.412 | 0 | 0 | 0 | 0 | 30.2605 | 10.4208 | 0.797713 | 0 |
| exclusive | x2 | dual | 16.095 | 24.5157 | 177.243 | 0 | 0 | 0.267201 | 0 | 0 | 121.042 | 0 | 4.91923 | 0 |
| exclusive | x1 | line | 16.095 | 23.6148 | 177.243 | 0 | 1.26921 | 0 | 0 | 0 | 121.109 | 0 | 4.98571 | 0 |
| exclusive | x1 | region | 16.095 | 23.2465 | 49.6042 | 135.412 | 0 | 0 | 0 | 0 | 30.2605 | 10.4208 | 0.797713 | 0 |
| exclusive | x1 | dual | 16.095 | 20.8417 | 175.989 | 0 | 0 | 6.71409 | 0 | 0 | 121.176 | 0 | 5.05218 | 0 |
| exclusive | x0.5 | line | 16.095 | 0 | 171.109 | 0 | 76.7799 | 0 | 0 | 0 | 119.327 | 0 | 4.05504 | 0 |
| exclusive | x0.5 | region | 16.095 | 23.2465 | 49.6702 | 134.96 | 0 | 0 | 0 | 0 | 30.2605 | 10.4208 | 0.797713 | 0 |
| exclusive | x0.5 | dual | 16.095 | 16.7001 | 169.272 | 0 | 0.935204 | 37.6919 | 0 | 0 | 119.172 | 0 | 4.4539 | 0 |
| exclusive | x0.25 | line | 16.095 | 0 | 91.7168 | 0 | 465.665 | 0 | 0 | 0 | 58.9178 | 0 | 1.2024 | 0 |
| exclusive | x0.25 | region | 16.095 | 21.8437 | 49.6042 | 135.146 | 1.6619 | 0 | 0 | 0 | 30.2605 | 10.4208 | 0.997142 | 0 |
| exclusive | x0.25 | dual | 16.095 | 0.131926 | 144.222 | 0 | 66.2659 | 111.347 | 0 | 0 | 99.7996 | 0 | 1.32952 | 0 |
| exclusive | x0.125 | line | 16.095 | 0 | 26.9205 | 0 | 861.741 | 0 | 0 | 0 | 5.8499 | 0 | 0 | 0 |
| exclusive | x0.125 | region | 16.095 | 0 | 48.153 | 126.903 | 133.152 | 0 | 0 | 0 | 29.6174 | 9.41884 | 0.531809 | 0 |
| exclusive | x0.125 | dual | 16.095 | 0 | 52.505 | 0 | 467.201 | 197.595 | 0 | 0 | 23.5805 | 0 | 0 | 0 |
| - | - | software | 16.095 | 24.2084 | 0 | 0 | 0 | 0 | 181.697 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 61.1222, HANDOFF invalidations 183.3, HANDOFF flushes 212.158. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.01916 | 0.600574 | 1.01048 | 1.1264 | 0.644345 | 1.1264 |
| exclusive | x1 | 1.01699 | 0.597671 | 1.00795 | 1.1264 | 0.64422 | 1.1264 |
| exclusive | x0.5 | 0.837186 | 0.486844 | 0.821984 | 1.03266 | 0.568436 | 1.03266 |
| exclusive | x0.25 | 0.385781 | 0.291515 | 0.373391 | 0.782609 | 0.345818 | 0.782609 |
| exclusive | x0.125 | 0.244958 | 0.203707 | 0.236497 | 0.692893 | 0.243499 | 0.692893 |

## agentic_colocate-small

Trace statistics (median over seeds, 4-line regions): lines touched 310, lines touched by both 14, regions touched 85, regions touched by both 9, regions touched by both without shared line 0, mean lines per region 3.64706, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 118.618 | 68.9074 | 0 | 43.9176 | 43.9176 | 118.618 | 43.9176 | 0 | 84.7366 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 118.685 | 69.1095 | 1.83175 | 46.4098 | 45.6689 | 118.685 | 45.6689 | 0 | 84.804 | 26.1194 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 118.618 | 68.9074 | 0 | 43.9176 | 43.9176 | 118.618 | 43.9176 | 0 | 84.7366 | 0 | 22.9691 |
| exclusive | x1 | line | 128 / - | 3328 | 120.975 | 71.3997 | 0 | 43.9176 | 46.073 | 120.975 | 46.073 | 4.34637 | 88.5087 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 118.685 | 69.1095 | 1.83175 | 46.4098 | 45.6689 | 118.685 | 45.6689 | 0 | 84.804 | 26.1194 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 118.618 | 68.9074 | 0 | 43.9176 | 43.9176 | 118.618 | 43.9176 | 0 | 84.7366 | 0 | 22.9691 |
| exclusive | x0.5 | line | 64 / - | 1728 | 151.489 | 105.954 | 0 | 43.9176 | 73.9593 | 151.489 | 73.9593 | 62.239 | 129.665 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 119.628 | 69.7157 | 1.83175 | 46.5445 | 46.3424 | 119.628 | 46.3424 | 0.200602 | 86.6227 | 26.1194 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 125.354 | 75.7106 | 0 | 43.9176 | 49.9798 | 125.354 | 49.9798 | 3.83942 | 93.089 | 0 | 27.6842 |
| exclusive | x0.25 | line | 32 / - | 896 | 857.573 | 852.491 | 0 | 43.8502 | 185.49 | 857.573 | 185.49 | 809.829 | 835.908 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 133.302 | 83.7936 | 1.56038 | 46.4098 | 59.4773 | 133.302 | 59.4773 | 11.7203 | 111.074 | 35.5495 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 161.188 | 113.566 | 0 | 43.9176 | 77.7987 | 161.188 | 77.7987 | 20.7463 | 139.364 | 0 | 52.27 |
| exclusive | x0.125 | line | 16 / - | 464 | 926.73 | 925.645 | 0 | 43.3787 | 190.018 | 926.73 | 190.018 | 882.046 | 904.749 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 209.417 | 168.598 | 0.881954 | 45.6015 | 97.0632 | 209.417 | 97.0632 | 48.2958 | 187.593 | 78.5397 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 927.583 | 885.791 | 0 | 43.0419 | 190.085 | 927.583 | 190.085 | 413.708 | 905.918 | 0 | 431.026 |
| - | - | software | - / - | 0 | 0 | 68.9748 | 0 | 0 | 47.3528 | 76.9231 | 47.3528 | 0 | 42.9745 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (88.5087; x2: 84.7366) | x0.5 (86.6227; x2: 84.804 vs line 84.7366) | x1 (84.7366; x2: 84.7366 vs line 84.7366) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 21.8241 | 12.0571 | 42.9745 | 0 | 0 | 0 | 0 | 0 | 41.792 | 0 | 0 | 0 |
| exclusive | x2 | region | 21.8241 | 12.0571 | 41.6274 | 1.42469 | 0 | 0 | 0 | 0 | 40.9538 | 0.875657 | 0 | 0 |
| exclusive | x2 | dual | 21.8241 | 12.0571 | 42.9745 | 0 | 0 | 0 | 0 | 0 | 41.792 | 0 | 0 | 0 |
| exclusive | x1 | line | 21.8241 | 10.6426 | 42.6377 | 0 | 3.07589 | 0 | 0 | 0 | 41.792 | 0 | 0 | 0 |
| exclusive | x1 | region | 21.8241 | 12.0571 | 41.6274 | 1.42469 | 0 | 0 | 0 | 0 | 40.9538 | 0.875657 | 0 | 0 |
| exclusive | x1 | dual | 21.8241 | 12.0571 | 42.9745 | 0 | 0 | 0 | 0 | 0 | 41.792 | 0 | 0 | 0 |
| exclusive | x0.5 | line | 21.8241 | 0 | 40.9538 | 0 | 47.6896 | 0 | 0 | 0 | 41.0212 | 0 | 0 | 0 |
| exclusive | x0.5 | region | 21.8241 | 11.1815 | 41.6274 | 1.42469 | 0.200602 | 0 | 0 | 0 | 41.1559 | 1.07773 | 0 | 0 |
| exclusive | x0.5 | dual | 21.8241 | 10.4405 | 42.9745 | 0 | 8.35242 | 0 | 0 | 0 | 41.8589 | 0 | 0 | 0 |
| exclusive | x0.25 | line | 21.8241 | 0 | 2.94216 | 0 | 830.023 | 0 | 0 | 0 | 2.94216 | 0 | 0 | 0 |
| exclusive | x0.25 | region | 21.8241 | 1.08548 | 41.0212 | 1.22117 | 26.6065 | 0 | 0 | 0 | 41.0212 | 1.21245 | 0 | 0 |
| exclusive | x0.25 | dual | 21.8241 | 0 | 42.3683 | 0 | 53.1456 | 0.668673 | 0 | 0 | 42.5704 | 0 | 0 | 0 |
| exclusive | x0.125 | line | 21.8241 | 0 | 0 | 0 | 904.749 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.125 | region | 21.8241 | 0 | 36.7776 | 0.678426 | 112.488 | 0 | 0 | 0 | 36.7776 | 0.814111 | 0 | 0 |
| exclusive | x0.125 | dual | 21.8241 | 0 | 40.4149 | 0 | 821.433 | 4.17621 | 0 | 0 | 40.4149 | 0 | 0 | 0 |
| - | - | software | 21.8241 | 12.1245 | 0 | 0 | 0 | 0 | 42.9745 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 22.565, HANDOFF invalidations 43.1766, HANDOFF flushes 47.3528. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.00088 | 0.507154 | 1.00098 | 1.07822 | 0.648495 | 1.07822 |
| exclusive | x1 | 0.970263 | 0.48554 | 0.966038 | 1.02778 | 0.635857 | 1.02778 |
| exclusive | x0.5 | 0.696341 | 0.331429 | 0.650985 | 0.640255 | 0.507781 | 0.640255 |
| exclusive | x0.25 | 0.0900074 | 0.0514106 | 0.0809097 | 0.255285 | 0.0896986 | 0.255285 |
| exclusive | x0.125 | 0.0830048 | 0.0474989 | 0.0745154 | 0.249202 | 0.0830048 | 0.249202 |

## taskq_steal-small

Trace statistics (median over seeds, 4-line regions): lines touched 42, lines touched by both 41, regions touched 12, regions touched by both 12, regions touched by both without shared line 0, mean lines per region 3.5, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 117.487 | 57.8701 | 0 | 58.4883 | 58.4883 | 117.487 | 58.4883 | 0 | 115.256 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 110.257 | 73.6749 | 47.0111 | 92.3019 | 79.8301 | 110.257 | 79.8301 | 0 | 108.026 | 35.909 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 117.487 | 57.8701 | 0 | 58.4883 | 58.4883 | 117.487 | 58.4883 | 0 | 115.256 | 0 | 0.669093 |
| exclusive | x1 | line | 128 / - | 3328 | 117.487 | 57.8701 | 0 | 58.4883 | 58.4883 | 117.487 | 58.4883 | 0 | 115.256 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 110.257 | 73.6749 | 47.0111 | 92.3019 | 79.8301 | 110.257 | 79.8301 | 0 | 108.026 | 35.909 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 117.487 | 57.8701 | 0 | 58.4883 | 58.4883 | 117.487 | 58.4883 | 0 | 115.256 | 0 | 0.669093 |
| exclusive | x0.5 | line | 64 / - | 1728 | 117.487 | 57.8701 | 0 | 58.4883 | 58.4883 | 117.487 | 58.4883 | 0 | 115.256 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 110.257 | 73.6749 | 47.0111 | 92.3019 | 79.8301 | 110.257 | 79.8301 | 0 | 108.026 | 35.909 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 122.164 | 67.6809 | 0 | 56.4455 | 63.8019 | 122.164 | 63.8019 | 10.429 | 119.933 | 0 | 5.34889 |
| exclusive | x0.25 | line | 32 / - | 896 | 152.312 | 114.442 | 0 | 42.9023 | 87.4906 | 152.312 | 87.4906 | 69.1575 | 150.091 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 110.257 | 73.6749 | 47.0111 | 92.3019 | 79.8301 | 110.257 | 79.8301 | 0 | 108.026 | 35.909 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 124.264 | 85.5873 | 0 | 48.8973 | 70.3618 | 124.264 | 70.3618 | 32.9371 | 122.043 | 0 | 21.2673 |
| exclusive | x0.125 | line | 16 / - | 464 | 181.324 | 166.921 | 0 | 15.9512 | 108.661 | 181.324 | 108.661 | 150.548 | 179.103 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 110.257 | 73.6749 | 47.0111 | 92.3019 | 79.8301 | 110.257 | 79.8301 | 0 | 108.026 | 35.909 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 161.604 | 144.781 | 0 | 24.7016 | 100.502 | 161.604 | 100.502 | 66.2559 | 159.341 | 0 | 60.1011 |
| - | - | software | - / - | 0 | 0 | 77.6802 | 0 | 0 | 82.8335 | 79.398 | 82.8335 | 0 | 77.1349 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x0.5 (115.256; x2: 115.256) | x0.125 (108.026; x2: 108.026 vs line 115.256) | x0.5 (119.933; x2: 115.256 vs line 115.256) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 2.23094 | 0 | 57.3863 | 0 | 0 | 0 | 0 | 0 | 26.2337 | 0 | 31.715 | 0 |
| exclusive | x2 | region | 2.23094 | 0 | 26.5025 | 46.2853 | 0 | 0 | 0 | 0 | 8.64468 | 3.38673 | 16.9321 | 6.70738 |
| exclusive | x2 | dual | 2.23094 | 0 | 57.3863 | 0 | 0 | 0 | 0 | 0 | 26.2337 | 0 | 31.715 | 0 |
| exclusive | x1 | line | 2.23094 | 0 | 57.3863 | 0 | 0 | 0 | 0 | 0 | 26.2337 | 0 | 31.715 | 0 |
| exclusive | x1 | region | 2.23094 | 0 | 26.5025 | 46.2853 | 0 | 0 | 0 | 0 | 8.64468 | 3.38673 | 16.9321 | 6.70738 |
| exclusive | x1 | dual | 2.23094 | 0 | 57.3863 | 0 | 0 | 0 | 0 | 0 | 26.2337 | 0 | 31.715 | 0 |
| exclusive | x0.5 | line | 2.23094 | 0 | 57.3863 | 0 | 0 | 0 | 0 | 0 | 26.2337 | 0 | 31.715 | 0 |
| exclusive | x0.5 | region | 2.23094 | 0 | 26.5025 | 46.2853 | 0 | 0 | 0 | 0 | 8.64468 | 3.38673 | 16.9321 | 6.70738 |
| exclusive | x0.5 | dual | 2.23094 | 0 | 53.7683 | 0 | 0 | 13.0362 | 0 | 0 | 21.8124 | 0 | 30.9924 | 0 |
| exclusive | x0.25 | line | 2.23094 | 0 | 39.2089 | 0 | 74.2426 | 0 | 0 | 0 | 8.59116 | 0 | 27.8384 | 0 |
| exclusive | x0.25 | region | 2.23094 | 0 | 26.5025 | 46.2853 | 0 | 0 | 0 | 0 | 8.64468 | 3.38673 | 16.9321 | 6.70738 |
| exclusive | x0.25 | dual | 2.23094 | 0 | 40.7752 | 0 | 0 | 43.3526 | 0 | 0 | 10.7784 | 0 | 26.5764 | 0 |
| exclusive | x0.125 | line | 2.23094 | 0 | 13.8101 | 0 | 151.355 | 0 | 0 | 0 | 0.161273 | 0 | 13.4086 | 0 |
| exclusive | x0.125 | region | 2.23094 | 0 | 26.5025 | 46.2853 | 0 | 0 | 0 | 0 | 8.64468 | 3.38673 | 16.9321 | 6.70738 |
| exclusive | x0.125 | dual | 2.23094 | 0 | 22.0308 | 0 | 81.143 | 39.9989 | 0 | 0 | 0.510698 | 0 | 15.5142 | 0 |
| - | - | software | 2.23094 | 0 | 0 | 0 | 0 | 0 | 77.1349 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 22.5782, HANDOFF invalidations 77.6802, HANDOFF flushes 82.8335. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.3318 | 0.669246 | 1.34232 | 1.41624 | 0.6758 | 1.41624 |
| exclusive | x1 | 1.3318 | 0.669246 | 1.34232 | 1.41624 | 0.6758 | 1.41624 |
| exclusive | x0.5 | 1.3318 | 0.669246 | 1.34232 | 1.41624 | 0.6758 | 1.41624 |
| exclusive | x0.25 | 0.686401 | 0.513921 | 0.678775 | 0.946769 | 0.521284 | 0.946769 |
| exclusive | x0.125 | 0.474267 | 0.430674 | 0.465371 | 0.762313 | 0.437878 | 0.762313 |

## embed_zipf-small

Trace statistics (median over seeds, 4-line regions): lines touched 130, lines touched by both 125, regions touched 35, regions touched by both 35, regions touched by both without shared line 0, mean lines per region 3.71429, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 57.7266 | 32.3002 | 0 | 24.1217 | 26.1584 | 57.7266 | 26.1584 | 0 | 42.0061 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 62.1499 | 36.8826 | 12.3473 | 46.1749 | 27.2403 | 62.1499 | 27.2403 | 0 | 50.6937 | 16.9297 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 57.6948 | 32.2683 | 0 | 24.249 | 26.1265 | 57.6948 | 26.1265 | 0.0636456 | 42.0698 | 0 | 5.05983 |
| exclusive | x1 | line | 128 / - | 3328 | 57.3765 | 31.8865 | 0 | 24.1853 | 26.0947 | 57.3765 | 26.0947 | 0.159114 | 42.1334 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 62.1499 | 36.8826 | 12.3473 | 46.1749 | 27.2403 | 62.1499 | 27.2403 | 0 | 50.6937 | 16.9297 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 58.4585 | 33.7004 | 0 | 24.9809 | 26.222 | 58.4585 | 26.222 | 4.10514 | 45.9203 | 0 | 6.10998 |
| exclusive | x0.5 | line | 64 / - | 1728 | 61.7681 | 39.2057 | 0 | 23.5489 | 26.6675 | 61.7681 | 26.6675 | 16.0705 | 53.4623 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 62.1499 | 36.8826 | 12.3473 | 46.1749 | 27.2403 | 62.1499 | 27.2403 | 0 | 50.6937 | 16.9297 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 63.2001 | 40.0649 | 0 | 25.9992 | 26.572 | 63.2001 | 26.572 | 9.89689 | 51.9348 | 0 | 9.13315 |
| exclusive | x0.25 | line | 32 / - | 896 | 72.556 | 54.8307 | 0 | 21.7032 | 27.4949 | 72.556 | 27.4949 | 33.3185 | 64.3457 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 62.2136 | 37.2963 | 11.7744 | 50.0255 | 27.3358 | 62.2136 | 27.3358 | 1.30474 | 51.7439 | 16.1023 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 74.6563 | 56.931 | 0 | 22.0214 | 27.5586 | 74.6563 | 27.5586 | 27.9404 | 66.446 | 0 | 9.96054 |
| exclusive | x0.125 | line | 16 / - | 464 | 85.5079 | 74.72 | 0 | 20.0802 | 28.0677 | 85.5079 | 28.0677 | 55.7217 | 77.3931 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 81.4664 | 65.9687 | 6.1418 | 27.0812 | 27.9404 | 81.4664 | 27.9404 | 30.2953 | 73.1925 | 14.3839 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 87.3218 | 79.3661 | 0 | 17.9162 | 28.2587 | 87.3218 | 28.2587 | 53.6851 | 79.3024 | 0 | 9.70596 |
| - | - | software | - / - | 0 | 0 | 59.5723 | 0 | 0 | 28.3859 | 61.9908 | 28.3859 | 0 | 50.821 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (42.1334; x2: 42.0061) | x0.25 (51.7439; x2: 50.6937 vs line 42.0061) | x2 (42.0698; x2: 42.0698 vs line 42.0061) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 8.11482 | 7.63747 | 20.653 | 0 | 0 | 0 | 0 | 0 | 19.3483 | 0 | 1.87755 | 0 |
| exclusive | x2 | region | 8.11482 | 3.24593 | 18.9664 | 10.5334 | 0 | 0 | 0 | 0 | 16.0387 | 2.67312 | 1.55932 | 0.859216 |
| exclusive | x2 | dual | 8.11482 | 7.51018 | 20.653 | 0 | 0 | 0.0636456 | 0 | 0 | 19.3801 | 0 | 1.8139 | 0 |
| exclusive | x1 | line | 8.11482 | 7.60565 | 20.5894 | 0 | 0.159114 | 0 | 0 | 0 | 19.2846 | 0 | 1.87755 | 0 |
| exclusive | x1 | region | 8.11482 | 3.24593 | 18.9664 | 10.5334 | 0 | 0 | 0 | 0 | 16.0387 | 2.67312 | 1.55932 | 0.859216 |
| exclusive | x1 | dual | 8.11482 | 4.51884 | 20.112 | 0 | 0 | 4.45519 | 0 | 0 | 17.9481 | 0 | 2.38671 | 0 |
| exclusive | x0.5 | line | 8.11482 | 0.127291 | 19.5074 | 0 | 14.0657 | 0 | 0 | 0 | 17.4071 | 0 | 2.80041 | 0 |
| exclusive | x0.5 | region | 8.11482 | 3.24593 | 18.9664 | 10.5334 | 0 | 0 | 0 | 0 | 16.0387 | 2.67312 | 1.55932 | 0.859216 |
| exclusive | x0.5 | dual | 8.11482 | 3.18228 | 19.1892 | 0 | 0.381874 | 11.6153 | 0 | 0 | 15.6568 | 0 | 4.48702 | 0 |
| exclusive | x0.25 | line | 8.11482 | 0 | 16.3251 | 0 | 31.5046 | 0 | 0 | 0 | 12.7291 | 0 | 3.69145 | 0 |
| exclusive | x0.25 | region | 8.11482 | 2.60947 | 18.4891 | 10.4697 | 2.00484 | 0 | 0 | 0 | 15.7523 | 2.83223 | 1.36838 | 0.79557 |
| exclusive | x0.25 | dual | 8.11482 | 0.0636456 | 15.7841 | 0 | 20.0484 | 14.1612 | 0 | 0 | 11.679 | 0 | 4.23243 | 0 |
| exclusive | x0.125 | line | 8.11482 | 0 | 10.056 | 0 | 57.2174 | 0 | 0 | 0 | 5.05983 | 0 | 4.55066 | 0 |
| exclusive | x0.125 | region | 8.11482 | 0.0636456 | 11.5835 | 5.66446 | 41.2424 | 0 | 0 | 0 | 7.44654 | 0.763747 | 3.85056 | 1.62296 |
| exclusive | x0.125 | dual | 8.11482 | 0 | 7.38289 | 0 | 40.6377 | 23.3579 | 0 | 0 | 4.20061 | 0 | 3.24593 | 0 |
| - | - | software | 8.11482 | 3.11864 | 0 | 0 | 0 | 0 | 50.821 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 6.39638, HANDOFF invalidations 54.1942, HANDOFF flushes 26.3493. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.70429 | 1.20985 | 1.84433 | 1.08516 | 1.07387 | 1.08516 |
| exclusive | x1 | 1.72542 | 1.20619 | 1.86826 | 1.0878 | 1.08042 | 1.0878 |
| exclusive | x0.5 | 1.4825 | 0.950595 | 1.51948 | 1.06444 | 1.00361 | 1.06444 |
| exclusive | x0.25 | 1.10619 | 0.789812 | 1.08648 | 1.03241 | 0.854386 | 1.03241 |
| exclusive | x0.125 | 0.822288 | 0.656661 | 0.797274 | 1.01134 | 0.724972 | 1.01134 |

## flag_queue-small

Trace statistics (median over seeds, 4-line regions): lines touched 258, lines touched by both 258, regions touched 65, regions touched by both 65, regions touched by both without shared line 0, mean lines per region 3.96923, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 131.783 | 124.122 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 0 | 7.63081 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 131.783 | 127.968 | 8.41812 | 71.9174 | 65.8612 | 131.783 | 65.8612 | 0 | 11.4462 | 89.6621 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 131.783 | 124.122 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 0 | 7.63081 | 0 | 44.6342 |
| exclusive | x1 | line | 128 / - | 3328 | 131.783 | 124.122 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 0.030281 | 7.66109 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 131.783 | 127.968 | 8.41812 | 71.9174 | 65.8612 | 131.783 | 65.8612 | 0 | 11.4462 | 89.6621 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 131.783 | 124.727 | 0 | 65.5584 | 65.8612 | 131.783 | 65.8612 | 60.2895 | 80.5172 | 0 | 44.4828 |
| exclusive | x0.5 | line | 64 / - | 1728 | 131.783 | 126.03 | 0 | 65.8006 | 65.8612 | 131.783 | 65.8612 | 62.0155 | 111.919 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 131.783 | 127.968 | 8.41812 | 71.9174 | 65.8612 | 131.783 | 65.8612 | 0 | 11.4462 | 89.6621 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 131.783 | 130.057 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 65.0133 | 116.158 | 0 | 44.8462 |
| exclusive | x0.25 | line | 32 / - | 896 | 131.783 | 129.996 | 0 | 58.1395 | 65.8612 | 131.783 | 65.8612 | 72.6744 | 116.158 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 131.783 | 127.968 | 8.32728 | 72.4019 | 65.8612 | 131.783 | 65.8612 | 1.36265 | 13.5962 | 89.6621 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 131.783 | 131.026 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 65.4978 | 116.158 | 0 | 44.8462 |
| exclusive | x0.125 | line | 16 / - | 464 | 131.783 | 131.298 | 0 | 3.84569 | 65.8612 | 131.783 | 65.8612 | 127.453 | 116.158 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 131.783 | 128.27 | 7.75194 | 73.3406 | 65.8612 | 131.783 | 65.8612 | 15.2919 | 116.158 | 89.6621 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 131.783 | 131.389 | 0 | 46.4208 | 65.8612 | 131.783 | 65.8612 | 57.9578 | 116.158 | 0 | 57.2917 |
| - | - | software | - / - | 0 | 0 | 124.122 | 0 | 0 | 65.8915 | 127.968 | 65.8915 | 0 | 3.81541 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (7.66109; x2: 7.63081) | x0.5 (11.4462; x2: 11.4462 vs line 7.63081) | x2 (7.63081; x2: 7.63081 vs line 7.63081) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 15.625 | 108.527 | 3.81541 | 0 | 0 | 0 | 0 | 0 | 3.81541 | 0 | 0 | 0 |
| exclusive | x2 | region | 15.625 | 104.712 | 3.60344 | 7.84278 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x2 | dual | 15.625 | 108.527 | 3.81541 | 0 | 0 | 0 | 0 | 0 | 3.81541 | 0 | 0 | 0 |
| exclusive | x1 | line | 15.625 | 108.497 | 3.81541 | 0 | 0.030281 | 0 | 0 | 0 | 3.81541 | 0 | 0 | 0 |
| exclusive | x1 | region | 15.625 | 104.712 | 3.60344 | 7.84278 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x1 | dual | 15.625 | 35.6407 | 3.84569 | 0 | 0 | 72.9167 | 0 | 0 | 3.75484 | 0 | 0 | 0 |
| exclusive | x0.5 | line | 15.625 | 4.23934 | 1.87742 | 0 | 108.103 | 0 | 0 | 0 | 1.93798 | 0 | 0 | 0 |
| exclusive | x0.5 | region | 15.625 | 104.712 | 3.60344 | 7.84278 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.5 | dual | 15.625 | 0 | 0.030281 | 0 | 0 | 116.128 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.25 | line | 15.625 | 0 | 0 | 0 | 116.158 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.25 | region | 15.625 | 102.562 | 3.27035 | 7.75194 | 2.57389 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.25 | dual | 15.625 | 0 | 0.030281 | 0 | 0 | 116.128 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.125 | line | 15.625 | 0 | 0 | 0 | 116.158 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.125 | region | 15.625 | 0 | 3.11894 | 7.23716 | 105.802 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.125 | dual | 15.625 | 0 | 0 | 0 | 34.0661 | 82.0918 | 0 | 0 | 0 | 0 | 0 | 0 |
| - | - | software | 15.625 | 108.527 | 0 | 0 | 0 | 0 | 3.81541 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 19.3798, HANDOFF invalidations 3.84569, HANDOFF flushes 65.8915. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1 | 0.5 | 1 | 1.00046 | 0.971048 | 1.00046 |
| exclusive | x1 | 1 | 0.498024 | 1 | 1.00046 | 0.971048 | 1.00046 |
| exclusive | x0.5 | 0.985541 | 0.0340909 | 0.984863 | 1.00046 | 0.971048 | 1.00046 |
| exclusive | x0.25 | 0.971048 | 0.0328467 | 0.95481 | 1.00046 | 0.971048 | 1.00046 |
| exclusive | x0.125 | 0.971048 | 0.0328467 | 0.945341 | 1.00046 | 0.971048 | 1.00046 |

## read_shared-small

Trace statistics (median over seeds, 4-line regions): lines touched 48, lines touched by both 48, regions touched 12, regions touched by both 12, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 5.50459 |
| exclusive | x1 | line | 128 / - | 3328 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 5.50459 |
| exclusive | x0.5 | line | 64 / - | 1728 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 118.502 | 108.563 | 0 | 58.7156 | 9.17431 | 118.502 | 9.17431 | 54.1284 | 103.823 | 0 | 31.1927 |
| exclusive | x0.25 | line | 32 / - | 896 | 125.688 | 114.526 | 0 | 58.7156 | 9.17431 | 125.688 | 9.17431 | 60.7034 | 111.009 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 118.043 | 113.761 | 0 | 58.7156 | 9.17431 | 118.043 | 9.17431 | 56.8807 | 103.364 | 0 | 31.6514 |
| exclusive | x0.125 | line | 16 / - | 464 | 126.3 | 120.489 | 0 | 58.7156 | 9.17431 | 126.3 | 9.17431 | 64.2202 | 111.621 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 121.254 | 119.878 | 0 | 58.7156 | 9.17431 | 121.254 | 9.17431 | 59.0214 | 106.575 | 0 | 33.945 |
| - | - | software | - / - | 0 | 0 | 1.83486 | 0 | 0 | 9.17431 | 16.5138 | 9.17431 | 0 | 1.83486 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x0.5 (3.66972; x2: 3.66972) | x0.125 (9.17431; x2: 9.17431 vs line 3.66972) | x1 (3.66972; x2: 3.66972 vs line 3.66972) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | x2 | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| exclusive | x2 | dual | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | x1 | line | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | x1 | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| exclusive | x1 | dual | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | x0.5 | line | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | x0.5 | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| exclusive | x0.5 | dual | 14.6789 | 0 | 1.37615 | 0 | 0 | 101.07 | 0 | 0 | 1.37615 | 0 | 0 | 0 |
| exclusive | x0.25 | line | 14.6789 | 0 | 1.37615 | 0 | 108.41 | 0 | 0 | 0 | 1.37615 | 0 | 0 | 0 |
| exclusive | x0.25 | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| exclusive | x0.25 | dual | 14.6789 | 0 | 0.611621 | 0 | 0 | 102.141 | 0 | 0 | 0.611621 | 0 | 0 | 0 |
| exclusive | x0.125 | line | 14.6789 | 0 | 0.917431 | 0 | 109.786 | 0 | 0 | 0 | 0.917431 | 0 | 0 | 0 |
| exclusive | x0.125 | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| exclusive | x0.125 | dual | 14.6789 | 0 | 0.152905 | 0 | 3.66972 | 102.599 | 0 | 0 | 0.152905 | 0 | 0 | 0 |
| - | - | software | 14.6789 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 1.98777, HANDOFF invalidations 1.83486, HANDOFF flushes 9.17431. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1 | 0.5 | 1 | 1 | 0.9 | 1 |
| exclusive | x1 | 1 | 0.5 | 1 | 1 | 0.9 | 1 |
| exclusive | x0.5 | 1 | 0.5 | 1 | 1 | 0.9 | 1 |
| exclusive | x0.25 | 0.132841 | 0.0165289 | 0.0160214 | 1 | 0.131387 | 1 |
| exclusive | x0.125 | 0.131707 | 0.0164384 | 0.0152284 | 1 | 0.130751 | 1 |

## handoff-small

Trace statistics (median over seeds, 4-line regions): lines touched 640, lines touched by both 640, regions touched 160, regions touched by both 160, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 256 / - | 6400 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 0 | 0 |
| exclusive | x2 | region | - / 276 | 6348 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 93.75 | 0 |
| exclusive | x2 | dual | 116 / 128 | 6332 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 0 | 75 |
| exclusive | x1 | line | 128 / - | 3328 | 125 | 121.875 | 0 | 24.3164 | 62.5 | 125 | 62.5 | 0.830078 | 0.830078 | 0 | 0 |
| exclusive | x1 | region | - / 136 | 3264 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 93.75 | 0 |
| exclusive | x1 | dual | 56 / 64 | 3232 | 125 | 122.266 | 0 | 25 | 62.5 | 125 | 62.5 | 14.0625 | 12.8906 | 0 | 75 |
| exclusive | x0.5 | line | 64 / - | 1728 | 125 | 121.899 | 0 | 12.3047 | 62.5 | 125 | 62.5 | 100.562 | 85.4248 | 0 | 0 |
| exclusive | x0.5 | region | - / 68 | 1700 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 93.75 | 0 |
| exclusive | x0.5 | dual | 28 / 32 | 1676 | 125 | 123.633 | 0 | 18.0664 | 62.5 | 125 | 62.5 | 14.3311 | 20.7764 | 0 | 80.2002 |
| exclusive | x0.25 | line | 32 / - | 896 | 125 | 124.219 | 0 | 0 | 62.5 | 125 | 62.5 | 124.219 | 93.75 | 0 | 0 |
| exclusive | x0.25 | region | - / 32 | 832 | 125 | 121.875 | 0 | 18.0664 | 62.5 | 125 | 62.5 | 3.2959 | 10.6445 | 93.75 | 0 |
| exclusive | x0.25 | dual | 12 / 16 | 808 | 125 | 124.414 | 0 | 12.4268 | 62.5 | 125 | 62.5 | 35.3516 | 71.6064 | 0 | 84.375 |
| exclusive | x0.125 | line | 16 / - | 464 | 125 | 124.609 | 0 | 0 | 62.5 | 125 | 62.5 | 124.609 | 93.75 | 0 | 0 |
| exclusive | x0.125 | region | - / 16 | 432 | 125 | 121.899 | 0 | 12.3047 | 62.5 | 125 | 62.5 | 27.7344 | 90.1855 | 93.75 | 0 |
| exclusive | x0.125 | dual | 4 / 8 | 356 | 125 | 124.219 | 0 | 0 | 62.5 | 125 | 62.5 | 31.0547 | 93.75 | 0 | 93.75 |
| - | - | software | - / - | 0 | 0 | 121.875 | 0 | 0 | 62.5 | 125 | 62.5 | 0 | 0 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x2 (0; x2: 0) | x0.5 (0; x2: 0 vs line 0) | x2 (0; x2: 0 vs line 0) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x2 | region | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x2 | dual | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x1 | line | 31.25 | 92.9199 | 0 | 0 | 0.830078 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x1 | region | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x1 | dual | 31.25 | 80.8594 | 0 | 0 | 0 | 12.8906 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.5 | line | 31.25 | 8.3252 | 0 | 0 | 85.4248 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.5 | region | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.5 | dual | 31.25 | 72.9736 | 0 | 0 | 5.37109 | 15.4053 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.25 | line | 31.25 | 0 | 0 | 0 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.25 | region | 31.25 | 83.1055 | 0 | 0 | 10.6445 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.25 | dual | 31.25 | 22.1436 | 0 | 0 | 56.2988 | 15.3076 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.125 | line | 31.25 | 0 | 0 | 0 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.125 | region | 31.25 | 3.56445 | 0 | 0 | 90.1855 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | x0.125 | dual | 31.25 | 0 | 0 | 0 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| - | - | software | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 0.390625, HANDOFF invalidations 0, HANDOFF flushes 25. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1 |  | 1 | 1 | 1 | 1 |
| exclusive | x1 | 1 | 0 | 1 | 1 | 1 | 1 |
| exclusive | x0.5 | 1 | 0 | 0.9998 | 1 | 1 | 1 |
| exclusive | x0.25 | 1 | 0 | 0.981132 | 1 | 1 | 1 |
| exclusive | x0.125 | 1 | 0 | 0.978056 | 1 | 1 | 1 |
