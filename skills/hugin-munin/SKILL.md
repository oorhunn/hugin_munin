---
name: hugin-munin
description: Register resource-intensive local tasks with the Hugin & Munin app before execution.
---

# Hugin & Munin task registration

Before starting builds, tests, backtests, data processing, or other resource-intensive local
work, register it with Hugin & Munin. Reading files, editing code, and remote model calls do
not need a reservation.

## Preferred command workflow

Use the absolute `hm-run` path and project supplied by the repository instructions:

```sh
/absolute/path/to/hm-run --project REPO_NAME --title "Task description" \
  --cpu 2 --memory-mb 1024 -- COMMAND ARGUMENTS
```

Choose CPU and peak memory requests for the actual workload; the values above are examples.
Set explicit worker flags to fit the requested CPU count. Supply `--estimate-seconds` only
when a duration estimate is known. The runner waits for admission, registers the job, renews
its lease, and releases it after the command and its process group exit. Keep long-running
work attached to the runner; do not daemonize it or bypass it with a detached child.
While queued, the runner prints the reason on stderr, and a summary when the wait ends. Keep
stderr visible and quote that reason when reporting a long wait.

Do not start the command directly if registration fails. Report the failure and stop that
work. Do not start a duplicate of an already-running task just to make it visible.

## MCP alternative

When Hugin & Munin MCP tools are connected, agents may instead:

1. `register_agent` with an agent name and the repository project.
2. `request_lease` with CPU cores, peak memory bytes, a unique request key, a title, and
   an estimated duration only when known. A capacity read is not a reservation.
3. If queued, poll `get_request` at its retry interval; `waiting_reason` says why. Start work only
   in `running` state.
4. Keep execution within the grant. The client integration must send `heartbeat` every
   30 seconds, including while commands block. If it cannot, use `hm-run` instead.
5. Obey pressure/yield instructions at safe boundaries. Release the lease only after the
   work and descendants stop, then unregister the agent.

Use either the runner or a directly managed lease for a workload; do not reserve twice.
Each simultaneous workload needs its own reservation or an explicit subdivision of a parent
grant. System metrics include unregistered work, but the app's Jobs list does not discover it.
