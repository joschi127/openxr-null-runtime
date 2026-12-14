---
name: autonomous-session
description: >-
  Workflow for running an autonomous multi-step work session in this repository:
  collect approvals and open decisions upfront in one bundled dialog, execute
  independently using documented assumptions, stop only on critical blockers,
  and report results plus assumptions and follow-up questions at the end.
---

# Autonomous Session

Use this workflow when the maintainer asks for an autonomous work session.

## Phase 1: Technical pre-check and bundled upfront alignment

Before opening the alignment dialog or making changes, run a quick read-only
**technical pre-check**:

- Inspect the relevant source code, existing backends/extensions, build/test
  setup, and constraints.
- Verify technical feasibility, identify concrete implementation paths and
  trade-offs, and surface any real blockers or ambiguities so the dialog is
  grounded in facts rather than guesses.

Then gather all open decisions and approvals in **one** concise `ask_question`
dialog:

1. **Scope & deliverables:** concrete features, fixes, or release tasks.
2. **Pre-approved side effects:** explicitly confirm which actions are allowed
   without asking again during the session (e.g. local x64/x86 builds, `ctest`,
   packaging, local `git commit`, `git push`, GitHub repo/release creation).

## Phase 2: Autonomous execution

Once the upfront dialog is answered:

1. Track progress with `update_steps` and execute end-to-end without stopping
   for minor decisions.
2. **Non-critical ambiguities:** choose the simplest, safest, spec-compliant
   default, record the assumption, and continue.
3. **Stop and ask ONLY on critical points:**
   - Unapproved destructive or external side effects (deletes, unapproved
     pushes, force-pushes, or publishing unintended files).
   - Hard blockers (missing credentials, unresolvable build/test failures,
     severe spec incompatibilities).
   - High-impact, hard-to-reverse API or licensing changes outside the agreed
     scope.
4. **Repository hygiene:**
   - Keep `x64` and `x86` builds warning-free and passing `ctest`.
   - Never commit build artifacts, logs, local machine paths, or exact hardware
     identification.
   - Never include AI attribution in commit messages, tags, or PR descriptions.

## Phase 3: Final summary, assumptions, and follow-up questions

When the session finishes (or hits a critical stop), provide a concise summary
in the user's language containing:

1. **What was completed** (commits, tags, builds, tests, artifacts).
2. **Assumptions made** during autonomous execution so the maintainer can review
   or override any of them.
3. **Follow-up questions** (only non-blocking items deferred until after
   completion).
