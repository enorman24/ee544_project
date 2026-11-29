# Mode comparison: agents4-tiny

Synthetic workloads, model only (`backend: model`); not application executions. Counts are per 1,000 READ+WRITE records, median over seeds. Tracking bits are provisioned storage of the active tables ([metrics](../../docs/metrics.md#configured-metadata-storage)). Min, max, and ratios to line mode are in summary.csv.

Coherence-caused misses are every miss cause except cold, the agent's own cache replacement, and its own shared grant. Bypass-eligible lookups are an upper bound on the lookups a region permission buffer could skip, not lookups saved. Owner-region lookups are dual lookups that find the requester's own region entry, whatever its presence bit: what an owner bypass with conservative presence could skip. The smallest sufficient budget is the smallest budget from which every larger one keeps coherence-caused misses within 5% of the mode's largest budget ([comparison summaries](../../docs/metrics.md#comparison-summaries)).

Software mode has no directory, so it runs once per workload and seed, with no budget and no read grant (`-` below).

Command: `python scripts/compare_modes.py --experiment configs/experiments/agents4-tiny.yml --binary build/model/model_runner --build-info build/model/model_runner.build.json --jobs 4 --work-root runs/compare --results-root results`

## partitioned_reuse-tiny

Trace statistics (median over seeds, 4-line regions): lines touched 22, lines touched by both 2, regions touched 10, regions touched by both 2, regions touched by both without shared line 0, mean lines per region 2.2, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 96 / - | 2784 | 265 | 80 | 0 | 75 | 75 | 265 | 75 | 0 | 125 | 0 | 0 |
| exclusive | x2 | region | - / 100 | 2700 | 270 | 85 | 0 | 75 | 75 | 270 | 75 | 0 | 130 | 60 | 0 |
| exclusive | x2 | dual | 44 / 48 | 2664 | 265 | 80 | 0 | 75 | 75 | 265 | 75 | 0 | 125 | 0 | 60 |
| exclusive | x1 | line | 48 / - | 1440 | 265 | 80 | 0 | 75 | 75 | 265 | 75 | 0 | 125 | 0 | 0 |
| exclusive | x1 | region | - / 48 | 1344 | 270 | 85 | 0 | 75 | 75 | 270 | 75 | 0 | 130 | 60 | 0 |
| exclusive | x1 | dual | 20 / 24 | 1316 | 265 | 80 | 0 | 75 | 75 | 265 | 75 | 0 | 125 | 0 | 60 |
| exclusive | x0.5 | line | 24 / - | 744 | 300 | 130 | 0 | 75 | 130 | 300 | 130 | 55 | 160 | 0 | 0 |
| exclusive | x0.5 | region | - / 24 | 696 | 270 | 85 | 0 | 75 | 75 | 270 | 75 | 0 | 130 | 60 | 0 |
| exclusive | x0.5 | dual | 8 / 12 | 616 | 265 | 80 | 0 | 75 | 75 | 265 | 75 | 0 | 125 | 0 | 60 |
| exclusive | x0.25 | line | 12 / - | 384 | 470 | 365 | 0 | 70 | 345 | 470 | 345 | 300 | 330 | 0 | 0 |
| exclusive | x0.25 | region | - / 12 | 360 | 270 | 85 | 0 | 75 | 75 | 270 | 75 | 0 | 130 | 60 | 0 |
| exclusive | x0.25 | dual | 4 / 4 | 256 | 555 | 455 | 0 | 75 | 445 | 555 | 445 | 265 | 415 | 0 | 105 |
| - | - | software | - / - | 0 | 0 | 85 | 0 | 0 | 75 | 210 | 75 | 0 | 70 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (125; x2: 125) | x0.25 (130; x2: 130 vs line 125) | x0.5 (125; x2: 125 vs line 125) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x2 | region | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x2 | dual | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x1 | line | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x1 | region | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x1 | dual | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x0.5 | line | 140 | 0 | 55 | 0 | 45 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x0.5 | region | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x0.5 | dual | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x0.25 | line | 140 | 0 | 25 | 0 | 260 | 0 | 0 | 0 | 0 | 0 | 40 | 0 |
| exclusive | x0.25 | region | 140 | 0 | 55 | 0 | 0 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| exclusive | x0.25 | dual | 140 | 0 | 55 | 0 | 290 | 0 | 0 | 0 | 5 | 0 | 60 | 0 |
| - | - | software | 140 | 0 | 0 | 0 | 0 | 0 | 70 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 135, HANDOFF invalidations 85, HANDOFF flushes 75. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.07692 | 0.56 | 1.0625 | 1 | 0.792453 | 1 |
| exclusive | x1 | 1.07692 | 0.56 | 1.0625 | 1 | 0.792453 | 1 |
| exclusive | x0.5 | 0.893617 | 0.4375 | 0.653846 | 0.576923 | 0.7 | 0.576923 |
| exclusive | x0.25 | 0.488372 | 0.212121 | 0.232877 | 0.217391 | 0.446809 | 0.217391 |

## llm_serve_paged-tiny

Trace statistics (median over seeds, 4-line regions): lines touched 26, lines touched by both 24, regions touched 12, regions touched by both 11, regions touched by both without shared line 0, mean lines per region 2.25, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 96 / - | 2784 | 480.892 | 321.656 | 0 | 162.5 | 265.625 | 480.892 | 265.625 | 0 | 209.375 | 0 | 0 |
| exclusive | x2 | region | - / 100 | 2700 | 477.707 | 334.395 | 140.127 | 184.713 | 275 | 477.707 | 275 | 0 | 242.424 | 171.975 | 0 |
| exclusive | x2 | dual | 44 / 48 | 2664 | 503.185 | 356.688 | 0 | 162.5 | 271.875 | 503.185 | 271.875 | 18.75 | 212.5 | 0 | 42.4242 |
| exclusive | x1 | line | 48 / - | 1440 | 493.631 | 343.949 | 0 | 165.625 | 265.625 | 493.631 | 265.625 | 18.75 | 215.625 | 0 | 0 |
| exclusive | x1 | region | - / 48 | 1344 | 477.707 | 334.395 | 140.127 | 184.713 | 275 | 477.707 | 275 | 0 | 242.424 | 171.975 | 0 |
| exclusive | x1 | dual | 20 / 24 | 1316 | 506.369 | 359.873 | 0 | 184.375 | 268.75 | 506.369 | 268.75 | 42.4242 | 259.375 | 0 | 45.4545 |
| exclusive | x0.5 | line | 24 / - | 744 | 578.125 | 471.875 | 0 | 184.375 | 281.25 | 578.125 | 281.25 | 153.125 | 315.625 | 0 | 0 |
| exclusive | x0.5 | region | - / 24 | 696 | 477.707 | 334.395 | 140.127 | 184.713 | 275 | 477.707 | 275 | 0 | 242.424 | 171.975 | 0 |
| exclusive | x0.5 | dual | 8 / 12 | 616 | 608.28 | 512.739 | 0 | 209.375 | 268.75 | 608.28 | 268.75 | 181.25 | 365.625 | 0 | 87.5 |
| exclusive | x0.25 | line | 12 / - | 384 | 681.529 | 611.465 | 0 | 193.75 | 296.875 | 681.529 | 296.875 | 324.242 | 423.567 | 0 | 0 |
| exclusive | x0.25 | region | - / 12 | 360 | 551.515 | 412.121 | 140.127 | 200 | 271.875 | 551.515 | 271.875 | 34.375 | 306.25 | 203.03 | 0 |
| exclusive | x0.25 | dual | 4 / 4 | 256 | 743.75 | 715.152 | 0 | 181.818 | 300 | 743.75 | 300 | 342.424 | 493.75 | 0 | 175.159 |
| - | - | software | - / - | 0 | 0 | 296.178 | 0 | 0 | 268.75 | 433.121 | 268.75 | 0 | 143.75 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x1 (215.625; x2: 209.375) | x0.5 (242.424; x2: 242.424 vs line 209.375) | x2 (212.5; x2: 212.5 vs line 209.375) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 226.115 | 68.75 | 165.625 | 0 | 0 | 0 | 0 | 0 | 34.375 | 0 | 12.1212 | 0 |
| exclusive | x2 | region | 226.115 | 56.25 | 96.875 | 92.3567 | 0 | 0 | 0 | 0 | 37.5 | 0 | 6.25 | 3.0303 |
| exclusive | x2 | dual | 226.115 | 68.75 | 162.5 | 0 | 0 | 18.1818 | 0 | 0 | 31.25 | 0 | 12.1212 | 0 |
| exclusive | x1 | line | 226.115 | 65.625 | 159.375 | 0 | 12.5 | 0 | 0 | 0 | 34.375 | 0 | 12.1212 | 0 |
| exclusive | x1 | region | 226.115 | 56.25 | 96.875 | 92.3567 | 0 | 0 | 0 | 0 | 37.5 | 0 | 6.25 | 3.0303 |
| exclusive | x1 | dual | 226.115 | 50.9554 | 162.5 | 0 | 0 | 47.7707 | 0 | 0 | 31.25 | 0 | 12.1212 | 0 |
| exclusive | x0.5 | line | 226.115 | 21.875 | 137.5 | 0 | 143.75 | 0 | 0 | 0 | 28.125 | 0 | 12.1212 | 0 |
| exclusive | x0.5 | region | 226.115 | 56.25 | 96.875 | 92.3567 | 0 | 0 | 0 | 0 | 37.5 | 0 | 6.25 | 3.0303 |
| exclusive | x0.5 | dual | 226.115 | 18.75 | 137.5 | 0 | 0 | 196.875 | 0 | 0 | 21.875 | 0 | 12.1212 | 0 |
| exclusive | x0.25 | line | 226.115 | 6.25 | 103.125 | 0 | 331.21 | 0 | 0 | 0 | 12.5 | 0 | 9.09091 | 0 |
| exclusive | x0.25 | region | 226.115 | 37.5 | 93.75 | 92.3567 | 65.625 | 0 | 0 | 0 | 36.3636 | 0 | 6.25 | 3.0303 |
| exclusive | x0.25 | dual | 226.115 | 9.375 | 73.2484 | 0 | 149.682 | 229.299 | 0 | 0 | 3.0303 | 0 | 6.06061 | 0 |
| - | - | software | 226.115 | 93.75 | 0 | 0 | 0 | 0 | 143.75 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 203.03, HANDOFF invalidations 153.125, HANDOFF flushes 242.038. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.00741 | 0.686567 | 0.920792 | 1.01176 | 0.900662 | 1.01176 |
| exclusive | x1 | 0.971429 | 0.666667 | 0.861111 | 1.01176 | 0.877419 | 1.01176 |
| exclusive | x0.5 | 0.796544 | 0.455446 | 0.627663 | 0.955556 | 0.749182 | 0.955556 |
| exclusive | x0.25 | 0.655642 | 0.33938 | 0.484375 | 0.905263 | 0.635514 | 0.905263 |

## agentic_colocate-tiny

Trace statistics (median over seeds, 4-line regions): lines touched 21, lines touched by both 5, regions touched 11, regions touched by both 5, regions touched by both without shared line 1, mean lines per region 1.90909, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 96 / - | 2784 | 503.876 | 310.078 | 0 | 139.535 | 139.535 | 503.876 | 139.535 | 0 | 271.318 | 0 | 0 |
| exclusive | x2 | region | - / 100 | 2700 | 674.419 | 426.357 | 124.031 | 248.062 | 232.558 | 674.419 | 232.558 | 0 | 441.86 | 85.2713 | 0 |
| exclusive | x2 | dual | 44 / 48 | 2664 | 503.876 | 310.078 | 0 | 139.535 | 139.535 | 503.876 | 139.535 | 0 | 271.318 | 0 | 54.2636 |
| exclusive | x1 | line | 48 / - | 1440 | 503.876 | 310.078 | 0 | 139.535 | 139.535 | 503.876 | 139.535 | 0 | 271.318 | 0 | 0 |
| exclusive | x1 | region | - / 48 | 1344 | 674.419 | 426.357 | 124.031 | 248.062 | 232.558 | 674.419 | 232.558 | 0 | 441.86 | 85.2713 | 0 |
| exclusive | x1 | dual | 20 / 24 | 1316 | 503.876 | 310.078 | 0 | 139.535 | 139.535 | 503.876 | 139.535 | 0 | 271.318 | 0 | 54.2636 |
| exclusive | x0.5 | line | 24 / - | 744 | 511.628 | 325.581 | 0 | 139.535 | 148.438 | 511.628 | 148.438 | 15.5039 | 279.07 | 0 | 0 |
| exclusive | x0.5 | region | - / 24 | 696 | 674.419 | 426.357 | 124.031 | 248.062 | 232.558 | 674.419 | 232.558 | 0 | 441.86 | 85.2713 | 0 |
| exclusive | x0.5 | dual | 8 / 12 | 616 | 503.876 | 310.078 | 0 | 139.535 | 139.535 | 503.876 | 139.535 | 0 | 271.318 | 0 | 54.2636 |
| exclusive | x0.25 | line | 12 / - | 384 | 534.884 | 395.349 | 0 | 139.535 | 170.543 | 534.884 | 170.543 | 100.775 | 302.326 | 0 | 0 |
| exclusive | x0.25 | region | - / 12 | 360 | 674.419 | 426.357 | 124.031 | 248.062 | 232.558 | 674.419 | 232.558 | 0 | 441.86 | 85.2713 | 0 |
| exclusive | x0.25 | dual | 4 / 4 | 256 | 573.643 | 472.868 | 0 | 139.535 | 210.938 | 573.643 | 210.938 | 139.535 | 341.085 | 0 | 54.2636 |
| - | - | software | - / - | 0 | 0 | 302.326 | 0 | 0 | 139.535 | 488.372 | 139.535 | 0 | 255.814 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x0.5 (279.07; x2: 271.318) | x0.25 (441.86; x2: 441.86 vs line 271.318) | x0.5 (271.318; x2: 271.318 vs line 271.318) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 232.558 | 0 | 255.814 | 0 | 0 | 0 | 0 | 0 | 15.5039 | 0 | 0 | 0 |
| exclusive | x2 | region | 232.558 | 0 | 255.814 | 93.0233 | 0 | 0 | 0 | 0 | 15.5039 | 23.2558 | 0 | 54.2636 |
| exclusive | x2 | dual | 232.558 | 0 | 255.814 | 0 | 0 | 0 | 0 | 0 | 15.5039 | 0 | 0 | 0 |
| exclusive | x1 | line | 232.558 | 0 | 255.814 | 0 | 0 | 0 | 0 | 0 | 15.5039 | 0 | 0 | 0 |
| exclusive | x1 | region | 232.558 | 0 | 255.814 | 93.0233 | 0 | 0 | 0 | 0 | 15.5039 | 23.2558 | 0 | 54.2636 |
| exclusive | x1 | dual | 232.558 | 0 | 255.814 | 0 | 0 | 0 | 0 | 0 | 15.5039 | 0 | 0 | 0 |
| exclusive | x0.5 | line | 232.558 | 0 | 255.814 | 0 | 0 | 0 | 0 | 0 | 15.5039 | 0 | 0 | 0 |
| exclusive | x0.5 | region | 232.558 | 0 | 255.814 | 93.0233 | 0 | 0 | 0 | 0 | 15.5039 | 23.2558 | 0 | 54.2636 |
| exclusive | x0.5 | dual | 232.558 | 0 | 255.814 | 0 | 0 | 0 | 0 | 0 | 15.5039 | 0 | 0 | 0 |
| exclusive | x0.25 | line | 232.558 | 0 | 255.814 | 0 | 31.0078 | 0 | 0 | 0 | 7.8125 | 0 | 0 | 0 |
| exclusive | x0.25 | region | 232.558 | 0 | 255.814 | 93.0233 | 0 | 0 | 0 | 0 | 15.5039 | 23.2558 | 0 | 54.2636 |
| exclusive | x0.25 | dual | 232.558 | 0 | 248.062 | 0 | 46.5116 | 46.5116 | 0 | 0 | 7.75194 | 0 | 0 | 0 |
| - | - | software | 232.558 | 7.75194 | 0 | 0 | 0 | 0 | 255.814 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 325.581, HANDOFF invalidations 263.566, HANDOFF flushes 139.535. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1 | 0.942857 | 0.975 | 1 | 0.969231 | 1 |
| exclusive | x1 | 1 | 0.942857 | 0.975 | 1 | 0.969231 | 1 |
| exclusive | x0.5 | 0.984375 | 0.916667 | 0.928571 | 0.940024 | 0.954545 | 0.940024 |
| exclusive | x0.25 | 0.940299 | 0.846154 | 0.764706 | 0.818182 | 0.913043 | 0.818182 |

## taskq_steal-tiny

Trace statistics (median over seeds, 4-line regions): lines touched 14, lines touched by both 13, regions touched 5, regions touched by both 4, regions touched by both without shared line 0, mean lines per region 2.8, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 96 / - | 2784 | 263.689 | 190.202 | 0 | 86.4553 | 145.533 | 263.689 | 145.533 | 0 | 157.061 | 0 | 0 |
| exclusive | x2 | region | - / 100 | 2700 | 288.184 | 208.895 | 111.86 | 135.447 | 157.061 | 288.184 | 157.061 | 0 | 187.311 | 92.145 | 0 |
| exclusive | x2 | dual | 44 / 48 | 2664 | 263.689 | 190.202 | 0 | 86.4553 | 145.533 | 263.689 | 145.533 | 0 | 157.061 | 0 | 15.1057 |
| exclusive | x1 | line | 48 / - | 1440 | 263.689 | 190.202 | 0 | 86.4553 | 145.533 | 263.689 | 145.533 | 0 | 157.061 | 0 | 0 |
| exclusive | x1 | region | - / 48 | 1344 | 288.184 | 208.895 | 111.86 | 135.447 | 157.061 | 288.184 | 157.061 | 0 | 187.311 | 92.145 | 0 |
| exclusive | x1 | dual | 20 / 24 | 1316 | 263.689 | 190.202 | 0 | 86.4553 | 145.533 | 263.689 | 145.533 | 0 | 157.061 | 0 | 15.1057 |
| exclusive | x0.5 | line | 24 / - | 744 | 263.689 | 190.202 | 0 | 86.4553 | 145.533 | 263.689 | 145.533 | 0 | 157.061 | 0 | 0 |
| exclusive | x0.5 | region | - / 24 | 696 | 288.184 | 208.895 | 111.86 | 135.447 | 157.061 | 288.184 | 157.061 | 0 | 187.311 | 92.145 | 0 |
| exclusive | x0.5 | dual | 8 / 12 | 616 | 265.13 | 198.113 | 0 | 79.2507 | 146.974 | 265.13 | 146.974 | 37.7358 | 165.706 | 0 | 24.4957 |
| exclusive | x0.25 | line | 12 / - | 384 | 263.689 | 195.418 | 0 | 74.928 | 148.415 | 263.689 | 148.415 | 29.6496 | 161.383 | 0 | 0 |
| exclusive | x0.25 | region | - / 12 | 360 | 288.184 | 208.895 | 111.86 | 135.447 | 157.061 | 288.184 | 157.061 | 0 | 187.311 | 92.145 | 0 |
| exclusive | x0.25 | dual | 4 / 4 | 256 | 257.925 | 216.138 | 0 | 51.2129 | 157.061 | 257.925 | 157.061 | 109.51 | 178.674 | 0 | 40.3458 |
| - | - | software | - / - | 0 | 0 | 191.643 | 0 | 0 | 159.942 | 226.225 | 159.942 | 0 | 116.715 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x0.25 (161.383; x2: 157.061) | x0.25 (187.311; x2: 187.311 vs line 157.061) | x1 (157.061; x2: 157.061 vs line 157.061) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 66.4653 | 44.4744 | 103.746 | 0 | 0 | 0 | 0 | 0 | 3.02115 | 0 | 47.5504 | 0 |
| exclusive | x2 | region | 66.4653 | 36.3881 | 43.2277 | 74.124 | 0 | 0 | 0 | 0 | 0 | 2.88184 | 40.3458 | 22.9111 |
| exclusive | x2 | dual | 66.4653 | 44.4744 | 103.746 | 0 | 0 | 0 | 0 | 0 | 3.02115 | 0 | 47.5504 | 0 |
| exclusive | x1 | line | 66.4653 | 44.4744 | 103.746 | 0 | 0 | 0 | 0 | 0 | 3.02115 | 0 | 47.5504 | 0 |
| exclusive | x1 | region | 66.4653 | 36.3881 | 43.2277 | 74.124 | 0 | 0 | 0 | 0 | 0 | 2.88184 | 40.3458 | 22.9111 |
| exclusive | x1 | dual | 66.4653 | 44.4744 | 103.746 | 0 | 0 | 0 | 0 | 0 | 3.02115 | 0 | 47.5504 | 0 |
| exclusive | x0.5 | line | 66.4653 | 44.4744 | 103.746 | 0 | 0 | 0 | 0 | 0 | 3.02115 | 0 | 47.5504 | 0 |
| exclusive | x0.5 | region | 66.4653 | 36.3881 | 43.2277 | 74.124 | 0 | 0 | 0 | 0 | 0 | 2.88184 | 40.3458 | 22.9111 |
| exclusive | x0.5 | dual | 66.4653 | 36.3881 | 86.4553 | 0 | 0 | 24.2588 | 0 | 0 | 3.02115 | 0 | 44.6686 | 0 |
| exclusive | x0.25 | line | 66.4653 | 42.2961 | 92.219 | 0 | 20.2156 | 0 | 0 | 0 | 3.02115 | 0 | 43.1267 | 0 |
| exclusive | x0.25 | region | 66.4653 | 36.3881 | 43.2277 | 74.124 | 0 | 0 | 0 | 0 | 0 | 2.88184 | 40.3458 | 22.9111 |
| exclusive | x0.25 | dual | 66.4653 | 17.2911 | 60.6469 | 0 | 0 | 76.3689 | 0 | 0 | 0 | 0 | 30.9973 | 0 |
| - | - | software | 66.4653 | 47.5504 | 0 | 0 | 0 | 0 | 116.715 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 129.683, HANDOFF invalidations 136.888, HANDOFF flushes 129.683. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.07534 | 0.743119 | 1.00758 | 1.09901 | 0.857923 | 1.09901 |
| exclusive | x1 | 1.07534 | 0.743119 | 1.00758 | 1.09901 | 0.857923 | 1.09901 |
| exclusive | x0.5 | 1.07534 | 0.743119 | 1.00758 | 1.09901 | 0.857923 | 1.09901 |
| exclusive | x0.25 | 1.03974 | 0.723214 | 0.980682 | 1.07767 | 0.857923 | 1.07767 |

## embed_zipf-tiny

Trace statistics (median over seeds, 4-line regions): lines touched 17, lines touched by both 13, regions touched 6, regions touched by both 6, regions touched by both without shared line 0, mean lines per region 2.83333, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 96 / - | 2784 | 147.727 | 54.5455 | 0 | 54.5455 | 59.0909 | 147.727 | 59.0909 | 0 | 54.5455 | 0 | 0 |
| exclusive | x2 | region | - / 100 | 2700 | 147.727 | 79.5455 | 38.6364 | 68.1818 | 72.7273 | 147.727 | 72.7273 | 0 | 63.6364 | 38.6364 | 0 |
| exclusive | x2 | dual | 44 / 48 | 2664 | 147.727 | 54.5455 | 0 | 54.5455 | 59.0909 | 147.727 | 59.0909 | 0 | 54.5455 | 0 | 22.7273 |
| exclusive | x1 | line | 48 / - | 1440 | 147.727 | 54.5455 | 0 | 54.5455 | 59.0909 | 147.727 | 59.0909 | 0 | 54.5455 | 0 | 0 |
| exclusive | x1 | region | - / 48 | 1344 | 147.727 | 79.5455 | 38.6364 | 68.1818 | 72.7273 | 147.727 | 72.7273 | 0 | 63.6364 | 38.6364 | 0 |
| exclusive | x1 | dual | 20 / 24 | 1316 | 147.727 | 54.5455 | 0 | 54.5455 | 59.0909 | 147.727 | 59.0909 | 0 | 54.5455 | 0 | 22.7273 |
| exclusive | x0.5 | line | 24 / - | 744 | 147.727 | 54.5455 | 0 | 54.5455 | 59.0909 | 147.727 | 59.0909 | 0 | 54.5455 | 0 | 0 |
| exclusive | x0.5 | region | - / 24 | 696 | 147.727 | 79.5455 | 38.6364 | 68.1818 | 72.7273 | 147.727 | 72.7273 | 0 | 63.6364 | 38.6364 | 0 |
| exclusive | x0.5 | dual | 8 / 12 | 616 | 145.455 | 72.7273 | 0 | 52.2727 | 63.6364 | 145.455 | 63.6364 | 18.1818 | 56.8182 | 0 | 22.7273 |
| exclusive | x0.25 | line | 12 / - | 384 | 147.727 | 68.1818 | 0 | 50 | 68.1818 | 147.727 | 68.1818 | 25 | 56.8182 | 0 | 0 |
| exclusive | x0.25 | region | - / 12 | 360 | 147.727 | 79.5455 | 38.6364 | 68.1818 | 72.7273 | 147.727 | 72.7273 | 0 | 63.6364 | 38.6364 | 0 |
| exclusive | x0.25 | dual | 4 / 4 | 256 | 152.273 | 93.1818 | 0 | 50 | 68.1818 | 152.273 | 68.1818 | 31.8182 | 61.3636 | 0 | 27.2727 |
| - | - | software | - / - | 0 | 0 | 111.364 | 0 | 0 | 77.2727 | 131.818 | 77.2727 | 0 | 45.4545 | 0 | 0 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | x0.25 (56.8182; x2: 54.5455) | x0.25 (63.6364; x2: 63.6364 vs line 54.5455) | x0.5 (56.8182; x2: 54.5455 vs line 54.5455) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | line | 88.6364 | 2.27273 | 25 | 0 | 0 | 0 | 0 | 0 | 13.6364 | 0 | 15.9091 | 0 |
| exclusive | x2 | region | 88.6364 | 2.27273 | 22.7273 | 4.54545 | 0 | 0 | 0 | 0 | 11.3636 | 0 | 15.9091 | 2.27273 |
| exclusive | x2 | dual | 88.6364 | 2.27273 | 25 | 0 | 0 | 0 | 0 | 0 | 13.6364 | 0 | 15.9091 | 0 |
| exclusive | x1 | line | 88.6364 | 2.27273 | 25 | 0 | 0 | 0 | 0 | 0 | 13.6364 | 0 | 15.9091 | 0 |
| exclusive | x1 | region | 88.6364 | 2.27273 | 22.7273 | 4.54545 | 0 | 0 | 0 | 0 | 11.3636 | 0 | 15.9091 | 2.27273 |
| exclusive | x1 | dual | 88.6364 | 2.27273 | 25 | 0 | 0 | 0 | 0 | 0 | 13.6364 | 0 | 15.9091 | 0 |
| exclusive | x0.5 | line | 88.6364 | 2.27273 | 25 | 0 | 0 | 0 | 0 | 0 | 13.6364 | 0 | 15.9091 | 0 |
| exclusive | x0.5 | region | 88.6364 | 2.27273 | 22.7273 | 4.54545 | 0 | 0 | 0 | 0 | 11.3636 | 0 | 15.9091 | 2.27273 |
| exclusive | x0.5 | dual | 88.6364 | 2.27273 | 22.7273 | 0 | 0 | 6.81818 | 0 | 0 | 13.6364 | 0 | 13.6364 | 0 |
| exclusive | x0.25 | line | 88.6364 | 0 | 25 | 0 | 2.27273 | 0 | 0 | 0 | 15.9091 | 0 | 15.9091 | 0 |
| exclusive | x0.25 | region | 88.6364 | 2.27273 | 22.7273 | 4.54545 | 0 | 0 | 0 | 0 | 11.3636 | 0 | 15.9091 | 2.27273 |
| exclusive | x0.25 | dual | 88.6364 | 0 | 20.4545 | 0 | 2.27273 | 11.3636 | 0 | 0 | 11.3636 | 0 | 11.3636 | 0 |
| - | - | software | 88.6364 | 0 | 0 | 0 | 0 | 0 | 45.4545 | 0 | 0 | 0 | 0 | 0 |

Software per 1,000 records: handoffs 104.545, HANDOFF invalidations 111.364, HANDOFF flushes 77.2727. Software over line mode (blank where line mode's median is 0). Software has no permission misses, so the data-miss ratio leaves out line mode's permission misses:

| line grant | line budget | data misses only | coherence-caused misses | invalidated | dirty writebacks | mem reads | mem writes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | x2 | 1.13725 | 0.833333 | 2.04167 | 1.30769 | 0.892308 | 1.30769 |
| exclusive | x1 | 1.13725 | 0.833333 | 2.04167 | 1.30769 | 0.892308 | 1.30769 |
| exclusive | x0.5 | 1.13725 | 0.833333 | 2.04167 | 1.30769 | 0.892308 | 1.30769 |
| exclusive | x0.25 | 1.13725 | 0.8 | 1.63333 | 1.13333 | 0.892308 | 1.13333 |
