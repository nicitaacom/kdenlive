# Local Kdenlive build and installation

- After every application change, build the latest source and install it to the
  local Kdenlive installation before reporting the work complete. A build alone
  does not update the application launched by the user.
- Use the configured build and install paths and validation guidance in
  `dev_readme.md`: `/home/kali/.cache/kdenlive-compact-build` and
  `/home/kali/.local/kdenlive-compact`. Preserve the user's profile, projects,
  and saved layouts.
- A running Kdenlive process continues to use its loaded code after installation.
  Do not discard an open project or unsaved work to restart it. Report whether
  the updated build is installed and whether the running process needs a restart.
- Every test instance must use its own `TMPDIR` as well as isolated configuration,
  data and cache directories. Kdenlive's startup crash marker is stored in the
  temporary directory; sharing it with the user's editor can cause a misleading
  recovery prompt. Do not remove another instance's startup marker.
- Never read or otherwise access `.env.local` files or their contents. Exclude
  `.env.local` and `.env.local.*` from searches, snapshots, and archives.


## Auto-commit
Use the edit tool (`apply_patch`) to make file changes. Do not use Python scripts to edit files.

Before every commit, including automatic commits, amendments, and rebases.

Automatically commit completed task changes. Put separate, unrelated changes in separate commits.
If a requested change updates the same work already committed, amend that commit or use a rebase to
fold the change into it. Preserve unrelated work and commits.

Only show an auto-commit block when you made a commit. Indent each commit entry by four spaces,
and put the complete block in a fenced `text` block so Markdown preserves that indentation. Use four
literal space characters before every commit entry; do not rely on indentation outside a code fence.
Check that the rendered entry visibly starts with four spaces. For example:

```text
**🏁 auto-commit:** Auto-committed: 2
    fix: block (2026-10-08_at_21-50)
```
