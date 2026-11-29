# Mode comparison: mode-compare

Synthetic workloads, model only (`backend: model`); not application executions. Counts are per 1,000 READ+WRITE records, median over seeds. Tracking bits are provisioned storage of the active tables ([metrics](../../docs/metrics.md#configured-metadata-storage)). Min, max, and ratios to line mode are in summary.csv.

Coherence-caused misses are every miss cause except cold, the agent's own cache replacement, and its own shared grant. Bypass-eligible lookups are an upper bound on the lookups a region permission buffer could skip, not lookups saved. Owner-region lookups are dual lookups that find the requester's own region entry, whatever its presence bit: what an owner bypass with conservative presence could skip. The smallest sufficient budget is the smallest budget from which every larger one keeps coherence-caused misses within 5% of the mode's largest budget ([comparison summaries](../../docs/metrics.md#comparison-summaries)).

Command: `python scripts/compare_modes.py --experiment configs/experiments/mode-compare.yml --binary build/model/model_runner --build-info build/model/model_runner.build.json --jobs 4 --work-root runs/compare --results-root results`

## handoff-small

Trace statistics (median over seeds, 4-line regions): lines touched 640, lines touched by both 640, regions touched 160, regions touched by both 160, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 93.75 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 0 | 75 |
| shared | full | line | 128 / - | 3968 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 93.75 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 0 | 75 |
| exclusive | half | line | 64 / - | 1984 | 125 | 121.875 | 0 | 12.5 | 62.5 | 125 | 62.5 | 23.4375 | 18.75 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 93.75 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 125 | 123.438 | 0 | 25 | 62.5 | 125 | 62.5 | 18.75 | 23.4375 | 0 | 75 |
| shared | half | line | 64 / - | 1984 | 125 | 121.875 | 0 | 12.5 | 62.5 | 125 | 62.5 | 23.4375 | 18.75 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 125 | 121.875 | 0 | 25 | 62.5 | 125 | 62.5 | 0 | 0 | 93.75 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 125 | 123.438 | 0 | 25 | 62.5 | 125 | 62.5 | 18.75 | 23.4375 | 0 | 75 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (0; full: 0) | half (0; full: 0 vs line 0) | full (0; full: 0 vs line 0) |
| shared | full (0; full: 0) | half (0; full: 0 vs line 0) | full (0; full: 0 vs line 0) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | full | region | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | full | dual | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | line | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | region | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | dual | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | line | 31.25 | 75 | 0 | 0 | 18.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | region | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | dual | 31.25 | 70.3125 | 0 | 0 | 0 | 23.4375 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | line | 31.25 | 75 | 0 | 0 | 18.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | region | 31.25 | 93.75 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | dual | 31.25 | 70.3125 | 0 | 0 | 0 | 23.4375 | 0 | 0 | 0 | 0 | 0 | 0 |

## bulk_shared-small

Trace statistics (median over seeds, 4-line regions): lines touched 1040, lines touched by both 16, regions touched 260, regions touched by both 260, regions touched by both without shared line 256, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 69.366 | 65.3846 | 0 | 2.07332 | 65.3846 | 69.366 | 65.3846 | 0 | 4.04147 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 90.625 | 68.6749 | 37.4099 | 38.8071 | 68.6749 | 90.625 | 68.6749 | 0 | 51.5775 | 33.113 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 69.396 | 65.5349 | 0 | 1.96815 | 65.5349 | 69.396 | 65.5349 | 9.49519 | 11.0877 | 0 | 16.5865 |
| shared | full | line | 128 / - | 3968 | 134.585 | 65.3846 | 0 | 2.07332 | 65.3846 | 134.585 | 65.3846 | 0 | 1.96815 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 106.295 | 68.6749 | 37.4099 | 38.8071 | 68.6749 | 106.295 | 68.6749 | 0 | 30.604 | 33.113 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 101.292 | 65.5349 | 0 | 1.96815 | 65.5349 | 101.292 | 65.5349 | 9.49519 | 8.87921 | 0 | 16.5865 |
| exclusive | half | line | 64 / - | 1984 | 69.6965 | 67.3528 | 0 | 1.36719 | 67.3528 | 69.6965 | 67.3528 | 65.9255 | 53.8311 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 90.625 | 68.6749 | 37.4099 | 38.8071 | 68.6749 | 90.625 | 68.6749 | 0 | 51.5775 | 33.113 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 69.6665 | 66.5114 | 0 | 1.71274 | 66.5114 | 69.6665 | 66.5114 | 47.9117 | 51.5775 | 0 | 17.473 |
| shared | half | line | 64 / - | 1984 | 136.629 | 67.3528 | 0 | 1.36719 | 67.3528 | 136.629 | 67.3528 | 65.9255 | 52.4489 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 106.295 | 68.6749 | 37.4099 | 38.8071 | 68.6749 | 106.295 | 68.6749 | 0 | 30.604 | 33.113 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 100.436 | 66.5114 | 0 | 1.71274 | 66.5114 | 100.436 | 66.5114 | 47.9117 | 49.9399 | 0 | 17.473 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (4.04147; full: 4.04147) | half (51.5775; full: 51.5775 vs line 4.04147) | full (11.0877; full: 11.0877 vs line 4.04147) |
| shared | full (1.96815; full: 1.96815) | half (30.604; full: 30.604 vs line 1.96815) | full (8.87921; full: 8.87921 vs line 1.96815) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 15.8654 | 49.4591 | 1.96815 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 2.07332 | 0 |
| exclusive | full | region | 15.8654 | 23.1821 | 1.42728 | 29.2969 | 0 | 0 | 0 | 0 | 0 | 0 | 1.5024 | 19.5162 |
| exclusive | full | dual | 15.8654 | 42.6983 | 1.84796 | 0 | 0 | 7.01623 | 0 | 0 | 0 | 0 | 1.96815 | 0 |
| shared | full | line | 15.8654 | 49.4591 | 1.96815 | 0 | 0 | 0 | 0 | 67.2927 | 0 | 0 | 0 | 0 |
| shared | full | region | 15.8654 | 23.1821 | 1.42728 | 29.2969 | 0 | 0 | 0 | 36.6587 | 0 | 0 | 0 | 0 |
| shared | full | dual | 15.8654 | 42.6983 | 1.84796 | 0 | 0 | 7.01623 | 0 | 33.8642 | 0 | 0 | 0 | 0 |
| exclusive | half | line | 15.8654 | 0 | 1.29207 | 0 | 51.1569 | 0 | 0 | 0 | 0 | 0 | 1.36719 | 0 |
| exclusive | half | region | 15.8654 | 23.1821 | 1.42728 | 29.2969 | 0 | 0 | 0 | 0 | 0 | 0 | 1.5024 | 19.5162 |
| exclusive | half | dual | 15.8654 | 2.17849 | 1.59255 | 0 | 24.1887 | 24.4591 | 0 | 0 | 0 | 0 | 1.71274 | 0 |
| shared | half | line | 15.8654 | 0 | 1.29207 | 0 | 51.1569 | 0 | 0 | 68.3143 | 0 | 0 | 0 | 0 |
| shared | half | region | 15.8654 | 23.1821 | 1.42728 | 29.2969 | 0 | 0 | 0 | 36.6587 | 0 | 0 | 0 | 0 |
| shared | half | dual | 15.8654 | 2.17849 | 1.59255 | 0 | 24.1887 | 24.4591 | 0 | 32.6172 | 0 | 0 | 0 | 0 |

## bulk_shared-small-interleave0

Trace statistics (median over seeds, 4-line regions): lines touched 1040, lines touched by both 16, regions touched 260, regions touched by both 4, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 69.366 | 65.3846 | 0 | 2.07332 | 65.3846 | 69.366 | 65.3846 | 0 | 4.04147 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 71.7398 | 66.241 | 3.98137 | 5.21334 | 66.241 | 71.7398 | 66.241 | 0 | 8.50361 | 48.5877 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 69.366 | 65.3846 | 0 | 2.07332 | 65.3846 | 69.366 | 65.3846 | 0 | 4.04147 | 0 | 47.2356 |
| shared | full | line | 128 / - | 3968 | 134.585 | 65.3846 | 0 | 2.07332 | 65.3846 | 134.585 | 65.3846 | 0 | 1.96815 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 87.8005 | 66.241 | 3.98137 | 5.21334 | 66.241 | 87.8005 | 66.241 | 0 | 4.85276 | 48.5877 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 70.5228 | 65.3846 | 0 | 2.07332 | 65.3846 | 70.5228 | 65.3846 | 0 | 1.96815 | 0 | 47.2356 |
| exclusive | half | line | 64 / - | 1984 | 69.6965 | 67.3528 | 0 | 1.36719 | 67.3528 | 69.6965 | 67.3528 | 65.9255 | 53.8311 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 71.7398 | 66.241 | 3.98137 | 5.21334 | 66.241 | 71.7398 | 66.241 | 0 | 8.50361 | 48.5877 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 69.2308 | 65.4447 | 0 | 2.23858 | 65.4447 | 69.2308 | 65.4447 | 11.884 | 33.3383 | 0 | 46.86 |
| shared | half | line | 64 / - | 1984 | 136.629 | 67.3528 | 0 | 1.36719 | 67.3528 | 136.629 | 67.3528 | 65.9255 | 52.4489 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 87.8005 | 66.241 | 3.98137 | 5.21334 | 66.241 | 87.8005 | 66.241 | 0 | 4.85276 | 48.5877 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 70.2825 | 65.4447 | 0 | 2.23858 | 65.4447 | 70.2825 | 65.4447 | 11.884 | 30.9645 | 0 | 46.86 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (4.04147; full: 4.04147) | half (8.50361; full: 8.50361 vs line 4.04147) | full (4.04147; full: 4.04147 vs line 4.04147) |
| shared | full (1.96815; full: 1.96815) | half (4.85276; full: 4.85276 vs line 1.96815) | full (1.96815; full: 1.96815 vs line 1.96815) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 15.8654 | 49.4591 | 1.96815 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 2.07332 | 0 |
| exclusive | full | region | 15.8654 | 47.3708 | 1.17188 | 3.71094 | 0 | 0 | 0 | 0 | 0 | 0 | 1.247 | 2.35877 |
| exclusive | full | dual | 15.8654 | 49.4591 | 1.96815 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 2.07332 | 0 |
| shared | full | line | 15.8654 | 49.4591 | 1.96815 | 0 | 0 | 0 | 0 | 67.2927 | 0 | 0 | 0 | 0 |
| shared | full | region | 15.8654 | 47.3708 | 1.17188 | 3.71094 | 0 | 0 | 0 | 19.6815 | 0 | 0 | 0 | 0 |
| shared | full | dual | 15.8654 | 49.4591 | 1.96815 | 0 | 0 | 0 | 0 | 3.20012 | 0 | 0 | 0 | 0 |
| exclusive | half | line | 15.8654 | 0 | 1.29207 | 0 | 51.1569 | 0 | 0 | 0 | 0 | 0 | 1.36719 | 0 |
| exclusive | half | region | 15.8654 | 47.3708 | 1.17188 | 3.71094 | 0 | 0 | 0 | 0 | 0 | 0 | 1.247 | 2.35877 |
| exclusive | half | dual | 15.8654 | 20.5829 | 2.04327 | 0 | 28.741 | 0 | 0 | 0 | 0 | 0 | 2.23858 | 0 |
| shared | half | line | 15.8654 | 0 | 1.29207 | 0 | 51.1569 | 0 | 0 | 68.3143 | 0 | 0 | 0 | 0 |
| shared | half | region | 15.8654 | 47.3708 | 1.17188 | 3.71094 | 0 | 0 | 0 | 19.6815 | 0 | 0 | 0 | 0 |
| shared | half | dual | 15.8654 | 20.5829 | 2.04327 | 0 | 28.741 | 0 | 0 | 3.125 | 0 | 0 | 0 | 0 |

## gemm-small

Trace statistics (median over seeds, 4-line regions): lines touched 416, lines touched by both 416, regions touched 104, regions touched by both 104, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 62.5 | 59.3354 | 0 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 62.5 | 59.3354 | 0.296677 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 43.1171 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 62.5 | 59.3354 | 0 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 0 | 35.9968 |
| shared | full | line | 128 / - | 3968 | 62.5 | 59.3354 | 0 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 62.5 | 59.3354 | 0.296677 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 43.1171 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 62.5 | 59.3354 | 0 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 0 | 35.9968 |
| exclusive | half | line | 64 / - | 1984 | 62.5 | 60.9177 | 0 | 0 | 18.1962 | 62.5 | 18.1962 | 6.32911 | 3.16456 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 62.5 | 59.3354 | 0.296677 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 43.1171 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 61.4369 | 58.9646 | 0 | 0.865309 | 18.1962 | 61.4369 | 18.1962 | 9.37006 | 13.8449 | 0 | 39.285 |
| shared | half | line | 64 / - | 1984 | 62.5 | 60.9177 | 0 | 0 | 18.1962 | 62.5 | 18.1962 | 6.32911 | 3.16456 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 62.5 | 59.3354 | 0.296677 | 3.9557 | 18.1962 | 62.5 | 18.1962 | 0 | 0.39557 | 43.1171 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 61.4369 | 58.9646 | 0 | 0.865309 | 18.1962 | 61.4369 | 18.1962 | 9.37006 | 13.8449 | 0 | 39.285 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (0.39557; full: 0.39557) | half (0.39557; full: 0.39557 vs line 0.39557) | full (0.39557; full: 0.39557 vs line 0.39557) |
| shared | full (0.39557; full: 0.39557) | half (0.39557; full: 0.39557 vs line 0.39557) | full (0.39557; full: 0.39557 vs line 0.39557) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 20.5696 | 41.5348 | 0.39557 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | full | region | 20.5696 | 41.5348 | 0.0988924 | 0.296677 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | full | dual | 20.5696 | 41.5348 | 0.39557 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | line | 20.5696 | 41.5348 | 0.39557 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | region | 20.5696 | 41.5348 | 0.0988924 | 0.296677 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | dual | 20.5696 | 41.5348 | 0.39557 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | line | 20.5696 | 38.7658 | 0 | 0 | 3.16456 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | region | 20.5696 | 41.5348 | 0.0988924 | 0.296677 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | dual | 20.5696 | 27.0223 | 0.0494462 | 0 | 13.7955 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | line | 20.5696 | 38.7658 | 0 | 0 | 3.16456 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | region | 20.5696 | 41.5348 | 0.0988924 | 0.296677 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | dual | 20.5696 | 27.0223 | 0.0494462 | 0 | 13.7955 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

## llm_decode-small

Trace statistics (median over seeds, 4-line regions): lines touched 392, lines touched by both 264, regions touched 98, regions touched by both 66, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 125 | 121.234 | 0 | 3.76603 | 10.1763 | 125 | 10.1763 | 0 | 2.40385 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 124.099 | 121.234 | 0.901442 | 3.76603 | 10.1763 | 124.099 | 10.1763 | 0 | 1.5024 | 92.8486 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 125 | 121.234 | 0 | 3.76603 | 10.1763 | 125 | 10.1763 | 0 | 2.40385 | 0 | 76.5024 |
| shared | full | line | 128 / - | 3968 | 125 | 121.234 | 0 | 3.76603 | 10.1763 | 125 | 10.1763 | 0 | 2.40385 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 124.099 | 121.234 | 0.901442 | 3.76603 | 10.1763 | 124.099 | 10.1763 | 0 | 1.5024 | 92.8486 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 125 | 121.234 | 0 | 3.76603 | 10.1763 | 125 | 10.1763 | 0 | 2.40385 | 0 | 76.5024 |
| exclusive | half | line | 64 / - | 1984 | 125 | 123.638 | 0 | 2.5641 | 10.1763 | 125 | 10.1763 | 5.04808 | 3.6859 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 124.099 | 121.234 | 0.901442 | 3.76603 | 10.1763 | 124.099 | 10.1763 | 0 | 1.5024 | 92.8486 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 125 | 121.955 | 0 | 3.76603 | 10.1763 | 125 | 10.1763 | 0.801282 | 2.96474 | 0 | 83.774 |
| shared | half | line | 64 / - | 1984 | 125 | 123.638 | 0 | 2.5641 | 10.1763 | 125 | 10.1763 | 5.04808 | 3.6859 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 124.099 | 121.234 | 0.901442 | 3.76603 | 10.1763 | 124.099 | 10.1763 | 0 | 1.5024 | 92.8486 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 125 | 121.955 | 0 | 3.76603 | 10.1763 | 125 | 10.1763 | 0.801282 | 2.96474 | 0 | 83.774 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (2.40385; full: 2.40385) | half (1.5024; full: 1.5024 vs line 2.40385) | full (2.40385; full: 2.40385 vs line 2.40385) |
| shared | full (2.40385; full: 2.40385) | half (1.5024; full: 1.5024 vs line 2.40385) | full (2.40385; full: 2.40385 vs line 2.40385) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 13.141 | 109.455 | 1.20192 | 0 | 0 | 0 | 0 | 0 | 1.20192 | 0 | 0 | 0 |
| exclusive | full | region | 13.141 | 109.455 | 0.300481 | 0.901442 | 0 | 0 | 0 | 0 | 0.300481 | 0 | 0 | 0 |
| exclusive | full | dual | 13.141 | 109.455 | 1.20192 | 0 | 0 | 0 | 0 | 0 | 1.20192 | 0 | 0 | 0 |
| shared | full | line | 13.141 | 109.455 | 1.20192 | 0 | 0 | 0 | 0 | 0 | 1.20192 | 0 | 0 | 0 |
| shared | full | region | 13.141 | 109.455 | 0.300481 | 0.901442 | 0 | 0 | 0 | 0 | 0.300481 | 0 | 0 | 0 |
| shared | full | dual | 13.141 | 109.455 | 1.20192 | 0 | 0 | 0 | 0 | 0 | 1.20192 | 0 | 0 | 0 |
| exclusive | half | line | 13.141 | 108.173 | 0 | 0 | 3.6859 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | region | 13.141 | 109.455 | 0.300481 | 0.901442 | 0 | 0 | 0 | 0 | 0.300481 | 0 | 0 | 0 |
| exclusive | half | dual | 13.141 | 108.894 | 1.20192 | 0 | 0 | 0.641026 | 0 | 0 | 1.12179 | 0 | 0 | 0 |
| shared | half | line | 13.141 | 108.173 | 0 | 0 | 3.6859 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | region | 13.141 | 109.455 | 0.300481 | 0.901442 | 0 | 0 | 0 | 0 | 0.300481 | 0 | 0 | 0 |
| shared | half | dual | 13.141 | 108.894 | 1.20192 | 0 | 0 | 0.641026 | 0 | 0 | 1.12179 | 0 | 0 | 0 |

## sparse_gather-small

Trace statistics (median over seeds, 4-line regions): lines touched 2064, lines touched by both 2023, regions touched 516, regions touched by both 516, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 367.901 | 363.377 | 0 | 11.4839 | 82.1269 | 367.901 | 82.1269 | 0 | 8.42149 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 367.901 | 363.377 | 6.36832 | 12.7714 | 82.3357 | 367.901 | 82.3357 | 0 | 8.52589 | 90.5136 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 368.179 | 364.421 | 0 | 9.67428 | 82.2661 | 368.179 | 82.2661 | 21.7845 | 24.1509 | 0 | 76.7678 |
| shared | full | line | 128 / - | 3968 | 367.901 | 363.377 | 0 | 11.4839 | 82.1269 | 367.901 | 82.1269 | 0 | 8.42149 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 367.901 | 363.377 | 6.36832 | 12.7714 | 82.3357 | 367.901 | 82.3357 | 0 | 8.52589 | 90.5136 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 368.179 | 364.421 | 0 | 9.67428 | 82.2661 | 368.179 | 82.2661 | 21.7845 | 24.1509 | 0 | 76.7678 |
| exclusive | half | line | 64 / - | 1984 | 367.97 | 365.152 | 0 | 9.01308 | 82.3357 | 367.97 | 82.3357 | 17.7478 | 14.6854 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 368.11 | 365.291 | 3.58435 | 10.0919 | 82.3357 | 368.11 | 82.3357 | 32.0504 | 34.382 | 90.2004 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 371.555 | 360.663 | 0 | 8.97829 | 82.3357 | 371.555 | 82.3357 | 268.2 | 227.206 | 0 | 67.1979 |
| shared | half | line | 64 / - | 1984 | 367.97 | 365.152 | 0 | 9.01308 | 82.3357 | 367.97 | 82.3357 | 17.7478 | 14.6854 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 368.11 | 365.291 | 3.58435 | 10.0919 | 82.3357 | 368.11 | 82.3357 | 32.0504 | 34.382 | 90.2004 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 371.555 | 360.663 | 0 | 8.97829 | 82.3357 | 371.555 | 82.3357 | 268.2 | 227.206 | 0 | 67.1979 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (8.42149; full: 8.42149) | full (8.52589; full: 8.52589 vs line 8.42149) | full (24.1509; full: 24.1509 vs line 8.42149) |
| shared | full (8.42149; full: 8.42149) | full (8.52589; full: 8.52589 vs line 8.42149) | full (24.1509; full: 24.1509 vs line 8.42149) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 142.226 | 217.254 | 8.35189 | 0 | 0 | 0 | 0 | 0 | 0.0347996 | 0 | 0 | 0 |
| exclusive | full | region | 142.226 | 217.184 | 2.08797 | 6.36832 | 0 | 0 | 0 | 0 | 0 | 0.0347996 | 0 | 0 |
| exclusive | full | dual | 142.226 | 201.768 | 8.35189 | 0 | 15.7642 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | line | 142.226 | 217.254 | 8.35189 | 0 | 0 | 0 | 0 | 0 | 0.0347996 | 0 | 0 | 0 |
| shared | full | region | 142.226 | 217.184 | 2.08797 | 6.36832 | 0 | 0 | 0 | 0 | 0 | 0.0347996 | 0 | 0 |
| shared | full | dual | 142.226 | 201.768 | 8.35189 | 0 | 15.7642 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | line | 142.226 | 211.407 | 0.0347996 | 0 | 14.6158 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | region | 142.226 | 190.945 | 1.21798 | 3.58435 | 29.6144 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | dual | 142.226 | 2.08797 | 8.35189 | 0 | 210.503 | 0 | 0 | 0 | 8.35189 | 0 | 0 | 0 |
| shared | half | line | 142.226 | 211.407 | 0.0347996 | 0 | 14.6158 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | region | 142.226 | 190.945 | 1.21798 | 3.58435 | 29.6144 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | dual | 142.226 | 2.08797 | 8.35189 | 0 | 210.503 | 0 | 0 | 0 | 8.35189 | 0 | 0 | 0 |

## flag_queue-small

Trace statistics (median over seeds, 4-line regions): lines touched 258, lines touched by both 258, regions touched 65, regions touched by both 65, regions touched by both without shared line 0, mean lines per region 3.96923, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 131.783 | 117.884 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 0 | 21.1361 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 131.783 | 127.968 | 8.41812 | 71.9174 | 65.8612 | 131.783 | 65.8612 | 0 | 9.81105 | 89.6621 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 131.783 | 125.151 | 0 | 65.1344 | 65.8612 | 131.783 | 65.8612 | 44.6039 | 60.7437 | 0 | 43.5441 |
| shared | full | line | 128 / - | 3968 | 131.783 | 117.884 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 0 | 21.1361 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 131.783 | 127.968 | 8.41812 | 71.9174 | 65.8612 | 131.783 | 65.8612 | 0 | 9.81105 | 89.6318 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 131.783 | 125.151 | 0 | 65.1344 | 65.8612 | 131.783 | 65.8612 | 44.6039 | 60.7437 | 0 | 43.5441 |
| exclusive | half | line | 64 / - | 1984 | 131.783 | 126.09 | 0 | 64.9528 | 65.8612 | 131.783 | 65.8612 | 62.8634 | 112.433 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 131.783 | 127.968 | 8.41812 | 71.9174 | 65.8612 | 131.783 | 65.8612 | 0 | 9.81105 | 89.6621 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 131.783 | 129.815 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 64.8922 | 114.371 | 0 | 44.8462 |
| shared | half | line | 64 / - | 1984 | 131.783 | 126.09 | 0 | 64.9528 | 65.8612 | 131.783 | 65.8612 | 62.8634 | 112.433 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 131.783 | 127.968 | 8.41812 | 71.9174 | 65.8612 | 131.783 | 65.8612 | 0 | 9.81105 | 89.6318 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 131.783 | 129.815 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 64.8922 | 114.371 | 0 | 44.8462 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (21.1361; full: 21.1361) | half (9.81105; full: 9.81105 vs line 21.1361) | full (60.7437; full: 60.7437 vs line 21.1361) |
| shared | full (21.1361; full: 21.1361) | half (9.81105; full: 9.81105 vs line 21.1361) | full (60.7437; full: 60.7437 vs line 21.1361) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 15.625 | 95.0218 | 11.0828 | 0 | 0 | 0 | 0 | 0 | 10.0533 | 0 | 0 | 0 |
| exclusive | full | region | 15.625 | 106.347 | 1.96827 | 7.84278 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | full | dual | 15.625 | 55.4142 | 4.1485 | 0 | 0 | 53.3551 | 0 | 0 | 3.24007 | 0 | 0 | 0 |
| shared | full | line | 15.625 | 95.0218 | 11.0828 | 0 | 0 | 0 | 0 | 0 | 10.0533 | 0 | 0 | 0 |
| shared | full | region | 15.625 | 106.347 | 1.96827 | 7.84278 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | dual | 15.625 | 55.4142 | 4.1485 | 0 | 0 | 53.3551 | 0 | 0 | 3.24007 | 0 | 0 | 0 |
| exclusive | half | line | 15.625 | 3.72456 | 1.93798 | 0 | 108.588 | 0 | 0 | 0 | 1.9077 | 0 | 0 | 0 |
| exclusive | half | region | 15.625 | 106.347 | 1.96827 | 7.84278 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | dual | 15.625 | 1.78658 | 0.030281 | 0 | 0 | 114.341 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | line | 15.625 | 3.72456 | 1.93798 | 0 | 108.588 | 0 | 0 | 0 | 1.9077 | 0 | 0 | 0 |
| shared | half | region | 15.625 | 106.347 | 1.96827 | 7.84278 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | dual | 15.625 | 1.78658 | 0.030281 | 0 | 0 | 114.341 | 0 | 0 | 0 | 0 | 0 | 0 |

## flag_queue-small-separate

Trace statistics (median over seeds, 4-line regions): lines touched 258, lines touched by both 258, regions touched 65, regions touched by both 65, regions touched by both without shared line 0, mean lines per region 3.96923, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 131.783 | 117.884 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 0 | 21.1361 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 131.783 | 127.937 | 3.84569 | 67.7689 | 65.8612 | 131.783 | 65.8612 | 0 | 5.75339 | 93.0535 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 131.783 | 125.151 | 0 | 64.5591 | 65.8612 | 131.783 | 65.8612 | 39.8195 | 53.9002 | 0 | 45.7243 |
| shared | full | line | 128 / - | 3968 | 131.783 | 117.884 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 0 | 21.1361 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 131.783 | 127.937 | 3.84569 | 67.7689 | 65.8612 | 131.783 | 65.8612 | 0 | 5.75339 | 93.0233 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 131.783 | 125.151 | 0 | 64.5591 | 65.8612 | 131.783 | 65.8612 | 39.8195 | 53.9002 | 0 | 45.7243 |
| exclusive | half | line | 64 / - | 1984 | 131.783 | 126.09 | 0 | 64.9528 | 65.8612 | 131.783 | 65.8612 | 62.8634 | 112.433 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 131.783 | 127.937 | 3.84569 | 67.7689 | 65.8612 | 131.783 | 65.8612 | 0 | 5.75339 | 93.0535 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 131.783 | 129.815 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 64.8922 | 114.371 | 0 | 46.5419 |
| shared | half | line | 64 / - | 1984 | 131.783 | 126.09 | 0 | 64.9528 | 65.8612 | 131.783 | 65.8612 | 62.8634 | 112.433 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 131.783 | 127.937 | 3.84569 | 67.7689 | 65.8612 | 131.783 | 65.8612 | 0 | 5.75339 | 93.0233 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 131.783 | 129.815 | 0 | 65.8612 | 65.8612 | 131.783 | 65.8612 | 64.8922 | 114.371 | 0 | 46.5419 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | full (21.1361; full: 21.1361) | half (5.75339; full: 5.75339 vs line 21.1361) | full (53.9002; full: 53.9002 vs line 21.1361) |
| shared | full (21.1361; full: 21.1361) | half (5.75339; full: 5.75339 vs line 21.1361) | full (53.9002; full: 53.9002 vs line 21.1361) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 15.625 | 95.0218 | 11.0828 | 0 | 0 | 0 | 0 | 0 | 10.0533 | 0 | 0 | 0 |
| exclusive | full | region | 15.625 | 110.405 | 1.93798 | 3.81541 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | full | dual | 15.625 | 62.2578 | 4.11822 | 0 | 0 | 46.5419 | 0 | 0 | 3.24007 | 0 | 0 | 0 |
| shared | full | line | 15.625 | 95.0218 | 11.0828 | 0 | 0 | 0 | 0 | 0 | 10.0533 | 0 | 0 | 0 |
| shared | full | region | 15.625 | 110.405 | 1.93798 | 3.81541 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | full | dual | 15.625 | 62.2578 | 4.11822 | 0 | 0 | 46.5419 | 0 | 0 | 3.24007 | 0 | 0 | 0 |
| exclusive | half | line | 15.625 | 3.72456 | 1.93798 | 0 | 108.588 | 0 | 0 | 0 | 1.9077 | 0 | 0 | 0 |
| exclusive | half | region | 15.625 | 110.405 | 1.93798 | 3.81541 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| exclusive | half | dual | 15.625 | 1.78658 | 0.030281 | 0 | 0 | 114.341 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | line | 15.625 | 3.72456 | 1.93798 | 0 | 108.588 | 0 | 0 | 0 | 1.9077 | 0 | 0 | 0 |
| shared | half | region | 15.625 | 110.405 | 1.93798 | 3.81541 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shared | half | dual | 15.625 | 1.78658 | 0.030281 | 0 | 0 | 114.341 | 0 | 0 | 0 | 0 | 0 | 0 |

## read_shared-small

Trace statistics (median over seeds, 4-line regions): lines touched 48, lines touched by both 48, regions touched 12, regions touched by both 12, regions touched by both without shared line 0, mean lines per region 4, max lines per region 4.

| grant | budget | mode | L / E | tracking bits | demand lookups | invalidated | false inval. | downgrades | dirty writebacks | mem reads | mem writes | dir. evictions | coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 128 / - | 3968 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 0 |
| exclusive | full | region | - / 136 | 3944 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| exclusive | full | dual | 64 / 66 | 3964 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 5.50459 |
| shared | full | line | 128 / - | 3968 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 0 |
| shared | full | region | - / 136 | 3944 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| shared | full | dual | 64 / 66 | 3964 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 5.50459 |
| exclusive | half | line | 64 / - | 1984 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 0 |
| exclusive | half | region | - / 68 | 1972 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| exclusive | half | dual | 32 / 33 | 1982 | 118.807 | 107.645 | 0 | 58.7156 | 9.17431 | 118.807 | 9.17431 | 53.8226 | 104.128 | 0 | 31.4985 |
| shared | half | line | 64 / - | 1984 | 18.3486 | 1.83486 | 0 | 9.17431 | 9.17431 | 18.3486 | 9.17431 | 0 | 3.66972 | 0 | 0 |
| shared | half | region | - / 68 | 1972 | 23.8532 | 7.33945 | 5.50459 | 14.6789 | 9.17431 | 23.8532 | 9.17431 | 0 | 9.17431 | 16.5138 | 0 |
| shared | half | dual | 32 / 33 | 1982 | 118.807 | 107.645 | 0 | 58.7156 | 9.17431 | 118.807 | 9.17431 | 53.8226 | 104.128 | 0 | 31.4985 |

Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, and line mode's there). A mode's sufficient budget says where its own misses stop falling, not that it beats line mode: compare the misses.

| grant | line | region | dual |
| --- | --- | --- | --- |
| exclusive | half (3.66972; full: 3.66972) | half (9.17431; full: 9.17431 vs line 3.66972) | full (3.66972; full: 3.66972 vs line 3.66972) |
| shared | half (3.66972; full: 3.66972) | half (9.17431; full: 9.17431 vs line 3.66972) | full (3.66972; full: 3.66972 vs line 3.66972) |

Miss causes:

| grant | budget | mode | data: cold | data: cache replacement | data: coherence | data: false invalidation | data: directory replacement | data: split replacement | data: software | perm.: shared grant | perm.: coherence | perm.: collateral downgrade | perm.: sharer present | perm.: region sharer |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| exclusive | full | line | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | full | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| exclusive | full | dual | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| shared | full | line | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| shared | full | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| shared | full | dual | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | half | line | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| exclusive | half | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| exclusive | half | dual | 14.6789 | 0 | 1.37615 | 0 | 0 | 101.376 | 0 | 0 | 1.37615 | 0 | 0 | 0 |
| shared | half | line | 14.6789 | 0 | 1.83486 | 0 | 0 | 0 | 0 | 0 | 1.83486 | 0 | 0 | 0 |
| shared | half | region | 14.6789 | 0 | 1.83486 | 5.50459 | 0 | 0 | 0 | 0 | 0.458716 | 1.22324 | 0 | 0 |
| shared | half | dual | 14.6789 | 0 | 1.37615 | 0 | 0 | 101.376 | 0 | 0 | 1.37615 | 0 | 0 | 0 |
