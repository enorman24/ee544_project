# Repository Scaffold Implementation Plan

> **For agentic workers:** Use superpowers:executing-plans to execute this plan.

**Goal:** Create the component-oriented repository scaffold requested by the user.

**Architecture:** Follow the layout in `AGENTS.md`. Populate source directories
with concise responsibility guides; document open protocol choices without
introducing unreviewed controller behavior. Provide only working utility targets.

**Tech Stack:** Markdown, GNU Make, Python 3 standard library; future
SystemVerilog/SVA, C++, and VCS components remain unimplemented.

**Spec:** `AGENTS.md` and `PROPOSAL.md` at the repository root.

## Global Constraints

- Preserve `PROPOSAL.md` and existing user work.
- Keep the model independent of a simulator license.
- Do not present proposed model or RTL commands as working commands.
- Keep generated build products and bulk run output out of version control.
- Make unresolved protocol choices explicit.

## Review Focus

- Broken relative documentation links: `make check` must report them.
- Invocation outside the repository: resolve checker paths from its own location.
- Running the default Make target: display help without launching simulations.
- Missing simulator/model implementation: describe current status explicitly.
- Generated output: ignore `build/`, `runs/`, Python caches, and VCS artifacts.

## Task 1: Create and verify the scaffold

**Files:** Root `README.md`, `.gitignore`, `Makefile`, component README files,
`docs/{protocol,trace-format,metrics}.md`, `scripts/check_docs.py`, and `AGENTS.md`.

**Interfaces:** `make help` lists current commands; `make check` validates local
Markdown links; `make dirs` creates disposable output directories.

- [x] Create component guides and initial design notes matching the agreed tree.
- [x] Add the Makefile, local documentation checker, and ignore rules.
- [x] Update `AGENTS.md` to distinguish the scaffold from future implementations.
- [x] Run `make`, `make check`, and `make dirs`; inspect the resulting file tree.
- [x] Verify the checker from outside the repo, and check ignore behavior with
      an isolated temporary Git index without initializing this workspace.

This is a reversible scaffold change; use direct command checks rather than a
new unit test suite. No model or RTL behavioral claims are part of verification.

## Verification record

The Make targets and invocation from outside the repository succeeded. The link
checker rejected a broken link and accepted it after repair in a temporary
fixture. Ignore rules were checked using a temporary bare Git directory; no Git
repository was initialized in this workspace. Generated artifacts were ignored
while sample source, configuration, result, and report paths remained eligible
for tracking. Content and scope were reviewed directly.
