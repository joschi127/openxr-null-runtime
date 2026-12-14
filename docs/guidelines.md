# Project guidelines

Guidelines for everyone working on `openxr-null-runtime`: human contributors and AI coding agents
alike. Agent entry files (`AGENTS.md`, `CLAUDE.md`, `.junie/guidelines.md`,
`.github/copilot-instructions.md`) point here; keep project rules in this file.

## Language

Code, documentation, comments, commit messages, and filenames in this repository are always in
English.

## Skills

Reusable multi-step agent workflows live under `.agents/skills/<name>/SKILL.md` (English names and
contents). For developing new features or fixes, prefer running the `autonomous-session` workflow
(`.agents/skills/autonomous-session/SKILL.md`): run a technical pre-check, align scope and approvals
once upfront, then execute autonomously and report results, assumptions, and follow-up questions at
the end.

## Build, test, and packaging

- Build and test both architectures before committing behavioral changes:
  - `cmake --preset x64 && cmake --build --preset x64-release && ctest --preset x64-release`
  - `cmake --preset x86 && cmake --build --preset x86-release && ctest --preset x86-release`
- Both `x64` and `x86` must build cleanly without warnings under `/W4` and pass `ctest`.
- Use `scripts/package-release.ps1` to produce the Windows release ZIP and SHA-256 checksum.

## Data hygiene and git workflow

- Never commit build outputs (`build/`, `dist/`), logs, local machine paths, credentials, or exact
  hardware identification.
- Keep commits small, self-contained, and authored by the repository owner only (no AI attribution
  in commit messages, tags, or PR descriptions).
- Ask the maintainer before pushes, tag/release creation, or deleting tracked files unless
  pre-approved in an `autonomous-session` dialog.
