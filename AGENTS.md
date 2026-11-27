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
