# Global agent registration and process monitoring

Open **Settings** from the expanded notch. These choices apply to your account on this Mac,
across repositories. Both features are off until selected. Settings scrolls to accommodate
agent registration, process selection, and the existing clipboard controls.

## Agent registration

Enable **Codex**, **Claude Code**, or **OpenCode** under **Agent registration on this Mac**.
The app installs a clearly marked instruction block in that client's global instruction file:

| Client | Default file |
| --- | --- |
| Codex | `~/.codex/AGENTS.md`, or the existing nonempty `AGENTS.override.md` |
| Claude Code | `~/.claude/CLAUDE.md` |
| OpenCode | `~/.config/opencode/AGENTS.md` |

Codex's `CODEX_HOME` and OpenCode's `XDG_CONFIG_HOME` are honored when present in Hugin & Munin's
launch environment. Custom client configurations outside these locations need manual setup.
The path for each integration is available in its toggle's tooltip.

Existing instructions are preserved. Before the first modification of an existing file, a
sibling `.hugin-munin-backup` copy is kept; subsequent edits do not replace that backup. Disabling
an integration removes only its marked block, preserving unrelated edits. Malformed or repeated
markers and symlink instruction files produce an error instead of being overwritten.

Restart agent sessions after enabling or disabling registration. The global instructions require
heavy local commands to use the bundled `hm-run`, with a task title, project, CPU and peak memory
request. The runner handles admission, registration, heartbeats, and cleanup. The Jobs list shows
the actual client name through the new `--agent` option. File reads, edits and remote model calls
do not need reservations. No duration estimate is fabricated.

This setup guides cooperative agents; it does not intercept commands or enforce an OS quota.
Repository overrides or a client that ignores global instructions can bypass it. No client hooks
or MCP configuration are overwritten. Each block explicitly applies only to its selected client,
so OpenCode's Claude instruction fallback does not opt OpenCode in when only Claude is enabled.
Keep the app at its installed path. If it moves, **Update setup** appears for enabled integrations
when Settings is reopened; use it to update the runner path before starting new agent sessions.
Uninstalling the app does not remove global instructions: disable integrations first.

The global file locations and instruction loading behavior are documented by
[Codex](https://developers.openai.com/codex/guides/agents-md/),
[Claude Code](https://code.claude.com/docs/en/memory), and
[OpenCode](https://opencode.ai/docs/rules/).

## Observed processes

Under **Observe processes**, enter comma-separated parts of executable names, such as
`python, node, cargo`, and click **Save process selection**. Matching ignores case. Empty input
disables monitoring. Up to 32 filters of 128 characters each are supported. These are plain
substrings of executable names, not shell patterns, paths, or searches of command arguments.

The expanded notch displays matching processes owned by your account in a separate **Observed
processes · no reservation** group. Each row has an executable name, PID, CPU usage, and resident
memory. Existing processes appear without restarting them. Python multiprocessing workers appear
as individual rows. CPU is measured between samples and can exceed 100% for multithreaded work;
the first sample displays “Sampling CPU…”. PID/start-time identities prevent CPU history from
being reused by a different process. Exited processes disappear on the next sample.

Observation does not register a lease, estimate remaining duration, pause, restart, or kill a
process. **Pause new jobs** affects coordinated admissions only. A process launched through
`hm-run` may also appear here when its executable matches; its observed row and registered job
represent different information and must not be added together as reservations.

Selection is saved in `~/Library/Application Support/HuginMunin/process-monitoring.json`.
The C++ core handles configuration and matching, the macOS backend reads per-user process
statistics with libproc, and Swift only displays the snapshots. Command arguments, environment
variables and process paths are not collected into the snapshot. Enumeration is skipped when
selection is empty. Exited or inaccessible processes are omitted; enumeration/configuration
failures are shown in the panel without hiding registered jobs or system metrics.

## Validation

`monitoring_test` uses a temporary home and never changes the real agent instruction files. It
covers preservation, backups, idempotency, uninstall behavior, malformed markers, symlink refusal,
Codex overrides, process-filter persistence, CPU deltas, process exit, and PID reuse. The existing
Swift and bridge behavior suites cover sample decoding and callback lifetimes. End-to-end agent
compliance still depends on the selected client's instruction loading and must be checked in a
new client session after enabling an integration.
