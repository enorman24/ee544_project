Dual-Granularity Directory Coherence for CPU-Accelerator Systems
CSE 548 Project Proposal – Elliot Norman, Joydeep Saha

Problem Setting: Coherence between CPUs and accelerators is becoming increasingly common. However, tracking coherence at cache line granularity is very expensive for programs that have a lot of private data and high data parallelism. Prior work shows that coarser tracking reduces this cost, but it adds false invalidations and overhead on small/irregular shared data. Instead of paying this price, many systems will avoid hardware coherence and will use software to manage it. We ask whether tracking two granularities in one hardware directory can bring some of the benefits of both. The impact is a clearer picture of which workloads need hardware coherence, which work well with software management, which are better with coarser-grain hardware tracking, and if a hybrid approach could be beneficial.
Objectives:
Implement in RTL a parameterized directory with three modes (line-only, region-only, dual-grain).
Evaluate the modes against each other and a software-managed baseline on four workload patterns.
Answer: Which workloads benefit most from hardware-managed coherence? How does the best granularity depend on the workload? Does dual-grain tracking improve directory storage, lookups, false invalidations over line-only and region-only tracking?
Fallback path: A trace-driven model of line-only, region-only, dual-grain, and software-managed coherence. We would still answer the questions that we have proposed with the traffic metrics and directory cost. RTL and verification for line-only directory and if needed would only evaluate coarse and dual grain with the models.
Prior Reading:
Zebchuk, Falsafi, Moshovos. Multi-Grain Coherence Directory. IEEE/ACM International Symposium on Microarchitecture (MICRO), 2013.
Power, Basu, Gu, Puthoor, Beckmann, Hill, Reinhardt, Wood. Heterogeneous System Coherence for Integrated CPU-GPU Systems. MICRO, 2013.
Cantin, Lipasti, Smith. Improving Multiprocessor Performance with Coarse-Grain Coherence Tracking. International Symposium on Computer Architecture (ISCA), 2005.
Alsop, Sinclair, Adve. Spandex: A Flexible Interface for Efficient Heterogeneous Coherence. ISCA, 2018.
Wang et al. Enabling Efficient Transaction Processing on CXL-Based Memory Sharing. arXiv:2502.11046, 2025.
Methodology: Build one directory that tracks coherence at either line or region granularity and splits a region into line entries when another agent accesses a line within it. We will use trace driven CPU/Accelerator agents that have their own private caches to interact with the directory over different workloads (GEMM, CPU to Accelerator data passing, LLM decode weight streaming + KV cache updates, bulk data with some shared lines). We will also create a trace driven model to compare against and as a fallback. We will compare line only, region only, dual grain, and software managed on storage cost, false invalidations, latency, and flushes. We will verify the RTL with a scoreboard, SVA assertions, and C++ reference models, simulated in VCS.
Timeline:
10/19 – Finalize protocol specification. Review resources that we have found.
10/26 – Line-only directory and cache controller skeleton, traffic generators, repo and simulation flow.
11/02 – Line-only working end to end with scoreboard and directed tests. Workload generators. Trace driven model and workload generators of the configurations.
11/09 – Region-only mode with verification and metric counters.
11/16 – Dual-grain mode. Comparison Results.
11/23 – Software-managed baseline. Verification
11/30 – Sweeps over different region sizes, capacity. Plots and visualizations
12/07 – Final report, demo
Deliverables:
RTL: parameterized directory (line-only, region-only, dual-grain), cache controllers, trace-driven CPU-like and accelerator-like agents
Testbench: scoreboard, SVA assertions, directed and random tests
Model and workloads: trace-driven model and workload generators
Results: metrics and plots comparing the four configurations across workloads, demo with traces and waveforms
Stretch Goals: real cores, UVM of the directory
