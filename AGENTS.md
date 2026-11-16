# Repository guidance

Dual-granularity directory coherence for CPU–accelerator systems, by Elliot
Norman and Joydeep Saha. The course is CSE 548 as stated in the proposal; the
`ee544` directory name is not a reason to change that attribution.

This file is the only instruction source for Codex and Claude Code. Codex reads it
directly. Claude Code reads [CLAUDE.md](CLAUDE.md), which contains only
`@AGENTS.md`, an import of this file; keep it that way. Durable project rules go
here, not in `CLAUDE.md` or one tool's private memory.

## Read first

1. [docs/tasks.md](docs/tasks.md): current state, open decisions, and the running
   log.
2. [docs/proposal.md](docs/proposal.md): scope, deliverables, fallback, and
   timeline. Read it before changing project scope.
3. [docs/](docs/README.md): the project specifications. [Protocol](docs/protocol.md),
   [trace format](docs/trace-format.md), [configuration](docs/configuration.md),
   and [metrics](docs/metrics.md) define behavior; this file does not restate it.

## Working with Elliot

Elliot is still learning cache coherence, memory consistency, and memory-system
design generally. A main goal of this project is to build that understanding,
not just the artifacts. As we build:

- Explain why a protocol behavior is correct, tied to a concrete trace or
  message sequence, not just what the code does.
- Say whether a choice is standard practice or a project simplification, and
  what a real system would do differently.
- Distinguish coherence (one address) from consistency (ordering across
  addresses) when it matters.
- Offer a short check-your-understanding question or a pointer to reading when
  useful: the proposal's papers, or Nagarajan, Sorin, Hill, and Wood, *A Primer
  on Memory Consistency and Cache Coherence* (2nd ed.).

Teaching should speed the work up, not block it. Keep explanations short unless
asked to go deeper.

Never mention missed deadlines, schedule slips, or whether a milestone is at
risk (Elliot). State what is done and what remains, without
commentary on the schedule.

## Engineering principles

- Prioritize correctness, readability, and simplicity.
- Prefer the simplest correct solution that fits the existing architecture.
- Avoid unnecessary abstractions, wrappers, helper functions, configuration
  layers, and speculative extensibility. No empty code stubs or framework for
  features the project does not yet need.
- Follow existing project conventions unless there is a clear reason to improve
  them.
- Keep code easy to trace, debug, and modify, with descriptive names and
  straightforward control flow.
- Do not refactor unrelated code without a specific reason.
- Do not optimize for minimum lines of code at the expense of clarity.

**Comments** explain why, not what obvious code already communicates.

- Preserve explanations of important assumptions, invariants, edge cases, and
  non-obvious decisions.
- Avoid excessively verbose comments, decorative banners, and line-by-line
  narration.
- Prefer clearer code over a long explanation of confusing code.
- Keep dates, task references, and process history out of source comments.

## Documentation

- Maintain useful technical documentation, especially for architectural
  decisions, subsystem interfaces, dependencies, and non-obvious behavior.
- Favor concise, structured, easy-to-scan documents. Keep detail when it
  materially helps future agents or human developers.
- Avoid duplicating information across documents or restating what is obvious
  from the code.
- Update existing documents instead of creating new Markdown for every change.
  [Where information goes](docs/README.md#where-information-goes) says what
  belongs where.
- Implementation summaries and debugging histories belong only in
  [docs/tasks.md](docs/tasks.md) and `docs/task-log/`, never in other documents.
- Keep documentation accurate and synchronized with the implementation.

## Readability

- Use plain, specific words in code, docs, and replies: "test trace," not
  "fixture"; "run details," not "provenance"; "result JSON," not "envelope."
  Keep standard coherence terms and explain them on first use.
- Lead with what something does. Cut filler, repeated explanations, and invented
  labels. Prefer descriptive names over abbreviations that need comments.
- Document current behavior. Keep each rule in one place and link to it;
  put approval dates and implementation history in the task log.
- Before adding code or documentation, identify the current need it serves.
  Do not add layers, options, or process for hypothetical future needs.

## Tasks

Keep [docs/tasks.md](docs/tasks.md) current; it is the shared running record for every
agent and both authors.

- Read it at the start of a session. Move items between sections as work
  starts, finishes, or blocks.
- Record everything you do under Done with the date, what changed, the exact
  commands run, and their outcomes, including failures and skipped checks.
- Put open questions under Blocked / needs decision instead of guessing. Record
  findings, gotchas, and learning notes under Notes. A durable finding also goes
  in the document that owns the subject.
- Keep entries short. Move old Done entries to `docs/task-log/` when the file
  gets long.

## Concurrent agents

- Before editing, read the specifications for the area and
  [what must change together](docs/README.md#change-these-together).
- Claim your work and its files under Now in [docs/tasks.md](docs/tasks.md). Do
  not edit files another agent has claimed without coordinating.
- A separate worktree or branch is best for overlapping work when the base is
  current. It starts from the last commit, so check `git status` first: it lacks
  uncommitted work, untracked documents, and `.venv`. Agents cannot commit, so its
  result returns to Elliot as a diff.
- In one checkout, run one regression or one `make sim` at a time: `runs/<TEST>/` is
  replaced per run and `build/vcs/<TEST>/` is shared. `make rtl-test`, `make sim`
  and `make line-rtl-test` take a lock and refuse while another holds it.
  Simulations run in parallel only in `make rtl-test`'s governed pool, which never
  uses more than 8 cores ([tb/sim/](tb/sim/README.md)); keep other parallel work,
  such as `COMPARE_JOBS`, at 8 or fewer. Do not run `make clean` or `make sv-format`
  while others are working. `MODEL_BUILD_DIR`, `MODEL_RUN_ROOT`, and `WORKLOAD_ROOT`
  isolate model runs.
- Put bulky scratch (model builds, compare work directories, simulation runs,
  saved reference runs, downloads) under `~/claude-scratch/ee544/` in your home
  directory, outside the repository, so `make clean` can't remove it. `/tmp` is
  a shared tmpfs held in RAM on the lab machines; keep only small files there and
  check `df -h /tmp` before writing much.
- Change an interface and its owning document together. Note assumptions or effects
  on other work in [docs/tasks.md](docs/tasks.md).
- Keep handoffs and temporary notes in [docs/tasks.md](docs/tasks.md) or the session
  scratchpad, separate from specifications and decisions.
- When integrating, reconcile documentation with the final code and clear temporary
  notes that are finished with.

## Design rules

- Implement only behavior the docs specify. Each doc carries a status; do not
  build on rules marked proposed or unspecified without the authors' acceptance.
  Resolve ambiguities in the docs before they spread across model, RTL, and
  scoreboard.
- One C++ functional model serves both standalone fallback experiments and RTL
  reference checking. Keep protocol logic separate from trace parsing, metrics,
  and the DPI-C adapter. Use exactly one trace parser.
- All modes consume the same trace semantics and configuration schema. Keep
  workload-specific logic in generators and configs, not directory controllers.
- Keep agent count and outstanding requests small and explicit. Add concurrency
  only with matching protocol rules and verification.
- Per mode, bring up the model before the RTL, and keep an end-to-end path
  working. If the fallback is needed, label model-only results clearly and
  preserve verified line-only RTL.

## Workflow and verification

- Inspect the relevant code and documentation first, then identify the smallest
  reasonable implementation. For significant architectural choices, consider
  simpler alternatives before adding complexity.
- Before finishing, review the diff for unnecessary abstractions, redundant code,
  excessive comments, and documentation bloat. Simplify without compromising
  correctness.
- For behavioral changes, run the smallest relevant model or RTL test, then the
  affected regression. Documentation-only changes need a consistency review and
  `make check`.
- Report the actual command and outcome. Never describe an unrun simulation as
  passing; say which tools were unavailable.
- Use a data scoreboard as well as metadata checks. Compare model and RTL at the
  completion boundary in [the protocol](docs/protocol.md); if concurrency is
  added, check the observed legal order or permitted outcomes, not internal
  event order.
- Preserve seeds and minimized failing traces for random tests.
- Follow [metrics](docs/metrics.md) for counter definitions, storage-budget
  versus entry-count reporting, false invalidation, run details, and the rule
  that synthetic workloads are described as synthetic.

## Tooling

- GNU Make is the entry point for everything: `make help` lists every target, and
  the [README](README.md#running-it) and [tb/sim/](tb/sim/README.md) explain the
  main ones. Add new targets to `make help` and `README.md` when they work. Keep
  simulator flags in `tb/sim/vcs.mk` and tool paths in `mk/env.mk`; per-user
  overrides go in the ignored `mk/local.mk`.
- C++17 for the model (system g++ 8.5). SystemVerilog and SVA for RTL and assertions. Python for
  generators, orchestration, and plots.
- Run all Python from the project `.venv` (`make venv`; Make targets use
  `.venv/bin/python` with `PYTHONPATH` cleared). Add dependencies to
  `requirements.txt` with pinned versions, never to the system Python.
- Run configurations are flat-subset YAML (`.yml`) per
  [configuration](docs/configuration.md); only Python reads full-YAML sweep files.
- VCS Q-2020.03-SP1 and Verdi on the UW ECE lab machines; the model integrates
  through DPI-C. The standalone model must build and run without a license.
- `docs/protocol.md`, `docs/configuration.md`, `docs/trace-format.md`,
  `docs/metrics.md`, and decision 0002 are model build inputs (`model/model.mk`):
  editing one rebuilds the model.
- When writing RTL, follow the local copy of the
  [lowRISC Verilog style guide](docs/style-guides/VerilogCodingStyle.md); when
  writing testbench code, follow its
  [DV guide](docs/style-guides/DVCodingStyle.md)
  (Elliot). Justify any exception with a brief comment, as the guide
  requires; [0003](docs/decisions/0003-line-rtl-interface.md) lists the accepted
  ones. Run `make sv-lint` and `make sv-format-check` on SystemVerilog changes.
  Verible checks layout, port suffixes and name styles, but not `_d`/`_q` naming
  or FSM structure, so review those.
- Do not launch Verdi or other GUIs from an agent shell; use `make -n view`.
- Avoid filesystem-wide `find /` on the lab machines; NFS makes it hang.

## Git

- Do not stage or push Markdown files (docs, READMEs, notes, this file,
  `CLAUDE.md`) unless Elliot names them; Elliot decides which docs go on GitHub.
  Ask before staging `configs/` files too.
- Commit source, small test traces, and curated report artifacts. Never commit
  `build/`, `runs/`, waveforms, VCS products, or large generated traces;
  preserve the config, seed, and run details needed to regenerate them.
- Never run `git commit` or `git push`. Agents may only stage files with
  `git add` (and unstage with `git restore --staged`); Elliot commits and pushes.
  Show what is staged when done.
- Preserve existing user work and keep changes scoped to the requested
  milestone.
