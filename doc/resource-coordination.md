# Resource coordination utilities

The app includes three C++23 utilities: `hm-mcp`, `hm-service`, and `hm-run`. CMake builds them
beside the app and copies them into `HuginMunin.app/Contents/MacOS/`. This is the first working
coordination implementation; reservations are advisory, not OS-enforced CPU or RAM quotas.

For machine-wide setup through Settings and automatic observation of selected executable names,
see [Global monitoring](global-monitoring.md). Observed processes are separate from reservations.

## Connect an agent

Configure your MCP client with the absolute path to `hm-mcp`:

```json
{
  "mcpServers": {
    "hugin-munin": {
      "command": "/absolute/path/to/HuginMunin.app/Contents/MacOS/hm-mcp"
    }
  }
}
```

Use `build/hm-mcp` during development. Keep the sibling `hm-service` executable with it.
The adapter implements the 2025-11-25 stdio MCP lifecycle, tools, and read-only resources.
Clients supporting newer protocols must negotiate this supported version. No HTTP port is opened.

Each adapter connects to one per-user service. The app also uses that service for its samples,
so multiple clients cannot create independent reservation pools or duplicate the GPU reader.
The service starts on demand, samples every second, and remains running after the app or adapter
closes. Its socket and singleton lock live in `~/Library/Application Support/HuginMunin/`, with
owner-only directory/socket access and peer-user checks. There is no launch-at-login requirement
for the utilities. Quit closes the UI; it does not cancel registered work.

## Agent workflow

### Require registration in a repository

The reusable instruction skill is [`skills/hugin-munin/SKILL.md`](../skills/hugin-munin/SKILL.md).
Add the following managed block to the target repository's `AGENTS.md` and `CLAUDE.md`,
preserving their existing instructions. Replace the three placeholders with absolute paths
and a stable project name. If the block already exists, replace it rather than appending
another copy. Use the same block in both files so Codex and Claude receive the requirement.

```markdown
<!-- hugin-munin:start -->
Before resource-intensive local work, read and follow /ABS/PATH/hugin_munin/skills/hugin-munin/SKILL.md.
Registration with Hugin & Munin is mandatory for builds, tests, backtests, and data processing.
Runner: /ABS/PATH/hugin_munin/build/hm-run
Project: REPO_NAME
Do not bypass registration if the runner or service is unavailable.
<!-- hugin-munin:end -->
```

Start a new agent session after installing the instructions. No MCP connection is required
when using the runner; connect `hm-mcp` as described above for the direct tool workflow.
This is instruction-based cooperation, like a repository block directing agents to a
codebase exploration skill. It does not intercept shell commands or enforce compliance.
For enforcement, the agent client's command permissions or execution hooks must separately
reject commands that bypass the runner. Existing running processes are not adopted.

### Direct MCP lifecycle

1. Call `register_agent` with `name` and `project`. Keep the returned `agent_token` private.
2. Inspect `get_capacity`, then call `request_lease`. Only the atomic reservation grants work.
3. Supply `request_key` (unique per workload), `title`, `cpu_cores`, `memory_bytes`, and optionally
   `disk_bytes`, `gpu_slots`, and `estimated_duration_seconds`. Reuse the same key only for retries
   of the same workload. CPU units are full-core equivalents; memory/disk units are bytes.
4. If queued, call `get_request` no faster than the returned retry guidance (currently 5 seconds).
   While queued, `waiting_reason` in each reply says why, such as “another job is running”.
   Wait until `state` is `running` before starting expensive local work. Admission happens only
   on an owning-client request/poll; status readers cannot start abandoned queued work.
5. Match tool parallelism to the grant. During execution, call `heartbeat` every 30 seconds.
   Optional `remaining_seconds` replaces the application's remaining-time estimate.
6. Obey `yield_when_safe` by reducing work or finishing the current safe unit before doing more.
7. Stop all work and descendants, then `release_lease`. Finally `unregister_agent`.

Nested agents must request their own additional capacity or subdivide an existing grant, never
count it twice. A remote model request alone does not need a local build-sized reservation.
The integration, rather than the model, must heartbeat during a blocking command.

`list_jobs` returns active jobs, and adds a `history` array of finished ones only when called with
`include_history: true`, which the notch uses and the MCP tool schema leaves out; `hugin-munin://status` exposes the same read-only snapshot through
MCP resources. Tool results contain structured JSON and text. Tokens are omitted from snapshots.
Estimated queue wait is explicitly unknown; a supplied duration is not a forecast or guarantee.

## Run commands with registration and automatic heartbeats

```sh
build/hm-run --agent "My agent" --cpu 2 --memory-mb 1024 --estimate-seconds 90 \
  --title "Build project" --project "my-project" -- cmake --build build
```

The runner waits for a grant, starts a separate process group, lowers the child's priority, and
sets `CMAKE_BUILD_PARALLEL_LEVEL`, `CTEST_PARALLEL_LEVEL`, and `OMP_NUM_THREADS` to the granted
whole-core count (at least one). It renews the lease every 20 seconds, forwards interrupt and
termination signals to the group, and releases after the command and process group exit.
Command output remains on stdout; coordination messages go to stderr.

While queued, the runner prints why, naming the job that holds the slot. It prints again when the
reason changes and once a minute otherwise. When the wait ends it prints how long each reason lasted:

```text
Hugin & Munin: waiting for resources: another job is running ("Build" from my-project) (0s so far)
Hugin & Munin: started after waiting 95s: another job is running ("Build" from my-project) 70s; system is settling 25s
```

The reason is checked every five seconds, so the times are approximate.

These environment variables are hints: explicit job flags and arbitrary tools may ignore them.
The runner does not cap memory, enforce GPU utilization, suspend jobs, or kill work because of
pressure. Pressure warnings require cooperation. Processes that deliberately escape their group
cannot be tracked by this runner; do not use daemonizing commands through it.

## Hover over the notch

The expanded panel keeps the four metrics and adds a scrollable registered-jobs list. Each row
shows title, agent, project, state, and the app's duration/remaining estimate. Queued jobs show
estimated duration, when known, and what they wait for, such as “Waiting: another job is running”.
Running jobs show a spinner, green state text, and remaining time. Missing estimates show
“No estimate”; elapsed estimates show “Estimate exceeded”; missing heartbeats show “Heartbeat
overdue”. Estimates update at the display refresh interval and are labeled as supplied by apps.
The footer groups bordered Settings, Pause new jobs (or Resume jobs), and Disk Tracker buttons
on the left, with Quit on the right. The System / Disk segmented control highlights the current
metrics view and stays in sync when you swipe the metrics. Pausing admissions leaves existing
jobs running.

Disable limits, just above the footer, turns off the whole admission policy described below: one job at a time,
queue order, CPU, memory pressure, free disk, and GPU. Every queued job then starts when its owner
next asks, within about five seconds for `hm-run`, so many heavy jobs can run at once. The button
turns orange and reads Enable limits while they are off. Enabling them again stops nothing: new jobs
wait until the running ones finish. Pause new jobs works either way. The setting is kept in the
service's memory, so restarting the service turns the limits back on. A request above 90% of the
cores is still refused, because it could never start once limits return, and running jobs are still
asked to yield under pressure. The app sends `set_limits_enabled`, which is not in the MCP tool
list. The button is missing while the running service is too old to support it.

Each job has a border: green while running, orange when unresponsive, and slate otherwise. When two
or more jobs are queued, they show a handle and can be dragged up or down; a job dragged to the top
of the queue is the next one considered. Running jobs stay first and are never interrupted. The front
job still has to fit the available capacity and be polled by its owner, and later jobs wait behind it.
The app sends the move to the service as `move_job`, which is not in the MCP tool list. Agents should
not call it, although the service does not reject them.

Finished jobs stay below the active ones, dimmed, with the most recent first. A completed job shows
how long it ran and how long ago it ended; a job cancelled while queued, or
abandoned by its owner, shows only when it ended.
The list holds the last 20, kept in the service's memory, so quitting the app keeps them and
restarting the service clears them. “Completed” means that the lease was released: the service is
not told a command's exit status, so a failed build also shows as completed.

Clear, beside the Finished jobs heading, empties that list. Running and queued jobs stay, and jobs
that finish later are listed again. The service only hides the records, so a repeated request or late
release from a job's owner still works. The app sends `clear_job_history`, which is not in the MCP
tool list. With a service too old to support it, the jobs come back at the next sample.

Processes selected in Settings appear below all of these, without a border.

The jobs are not a system process list: commands started directly in a shell do not appear
unless their launcher registers a lease. Their CPU and memory usage still contributes to
the system metrics. For example, a Python backtest with multiprocessing workers can keep
several cores busy while the panel lists no job for it. Launch future runs through
`hm-run` (or integrate the agent workflow above) to show a named job. The runner starts new
commands; it does not attach to an already-running process.

## Initial policy and failure behavior

The policy admits one active resource job at a time, FIFO unless the
owner reorders the queue in the notch. CPU reservations fit within 90% of
cores and within measured CPU headroom below 90% utilization. RAM has no percentage limit: a
request of any size is admitted, and `memory_bytes` in the capacity reply is physical memory, for
information only. Scratch disk requests leave 10 GiB free. GPU requests use one slot and require
known utilization below 50%. GPU workloads must include their unified-memory demand in
`memory_bytes`.

Memory pressure comes from the macOS pressure level. A macOS warning is reported as `warning`, but
still admits one job at a time and does not ask it to yield. CPU at 90% constrains new
work; critical macOS memory pressure or CPU at 95% triggers critical state. The same rules apply
to every project. Recovery from a blocking state needs five samples that would admit work. Missing memory pressure/CPU/fresh memory or a service
sample older than three seconds blocks new admissions. Disk collector failures prevent new disk
reservations. GPU readings may be unavailable; no GPU slot is granted in that case.

Reservations are conservatively counted alongside observed usage because per-job attribution is
not implemented. This can underutilize the machine. Thresholds are implementation defaults,
not calibrated guarantees, and are not yet configurable in Settings. They can only be turned off
together, in the notch. Disk capacity does not
measure disk I/O contention; thermal and swap-rate feedback are not implemented yet.

Leases expire after 90 seconds without renewal. A queued lease is cancelled; a running lease
becomes unresponsive and retains its budget until its owner releases it, its processes are gone, or
you release it. `hm-run` reports the process group it started, as `process_group` in `heartbeat`. When
an unresponsive job's group no longer exists, the service frees the slot and records the job as
abandoned. While any process of the group remains, the slot stays held. A reused group number also
keeps it held, which errs on the safe side. MCP clients do not report a group, so their jobs need a
manual release: unresponsive jobs in the notch have a Release button. It frees the slot but stops
no process, so check that the work has ended first. It calls `release_stuck_job`, which refuses any
other job and is not in the MCP tool list. Unregistering does not silently free running work. This avoids admitting another workload
while an orphan process still consumes resources. Unknown/failed service calls never grant work.

State is in memory. Restarting the service invalidates tokens and loses the registry; actual
system load still constrains admission, but process reconciliation across restart is not yet
implemented. Stop registered work before manually restarting the service, then re-register.
Idle registrations are pruned after five minutes. History is bounded to 512 jobs and 128 agents;
old completed records are evicted when needed, so idempotency lasts only while retained.

## Verification and remaining work

`coordinator_test` checks shared accounting, idempotency, ownership, estimates, expiry/orphan
holds, pause, disabled limits, freshness, and pressure recovery with injected time. `mcp_integration` exercises
two actual stdio clients against the shared service and checks discovery, job visibility,
ownership, estimate updates, resources, and malformed JSON. Existing sampler tests verify
collector freshness. The bridge test and app smoke test cover startup and callback lifetime.

Future work from the accepted plan includes machine-specific calibration, configurable budgets,
per-process attribution, durable recovery, lease resizing/minimum offers, queue wait forecasting,
priority aging, disk I/O/thermal/swap-rate signals, and stronger platform-specific process controls.
