# Progress

What has been accomplished, newest first.

## 2026-12-29

- Added a Clear button to the notch, beside a new Finished jobs heading. It empties the list of
  finished jobs and leaves running and queued ones alone. The service hides the records instead of
  deleting them, so repeated requests and late releases still work. All 13 CTest suites and the smoke
  test passed. It needs an hm-service started from this build; with an older one the jobs come back at
  the next sample. The list was checked in an offscreen render. Unverified: clicking it on a real notch.

## 2026-12-28

- Added a Disable limits button to the notch. While limits are off, every queued job starts when its
  owner next asks, whatever the CPU, memory pressure, disk, GPU, or other jobs. The button turns
  orange until limits are enabled again. All 13 CTest suites and the smoke test passed, and the panel
  was checked in an offscreen render. It needs an hm-service started from this build; the button is
  hidden with an older one. Unverified: clicking it on a real notch.

- CI asks for five macOS runners per run instead of eight. All four CI runs of the day failed because
  GitHub never supplied a runner for some jobs. The two sanitizer builds now share a runner, and so
  do the Swift and clang-tidy checks, and the Debug and Release builds. No check was removed. This
  makes a shortage less likely to fail a run, but cannot rule it out.

- Swap now appears in the notch, in GB. The core already read it, but never passed it to the UI.
  The expanded System slide shows the amount in use and the amount macOS has allocated, and Swap can
  be turned on beside the collapsed notch in Settings. The collector reads the same `vm.swapusage`
  value as `sysctl`. The memory detail is shortened to "12.4 of 16.0 GB", because six stats cut it
  off. This replaces the percentage version on `feature/external-drive-tracking`, which will conflict
  when merged. All 13 CTest suites and the smoke test passed, and the stats were checked in an
  offscreen render. It needs an hm-service started from this build; an older one shows a dash.
  Unverified: the layout on a real notch.

- Stuck jobs no longer block the queue until the service restarts. `hm-run` reports its command's
  process group, and once heartbeats stop and that group is gone, the service frees the slot and
  lists the job as abandoned. Unresponsive jobs in the notch have a Release button for the rest, such
  as MCP jobs. Both need an hm-service started from this build. All 13 CTest suites, clang-tidy, and the
  smoke test passed. With a private copy of the service, killing `hm-run` left the slot held while its
  command ran, and the next job started once the command ended. The button was checked in an
  offscreen render. Unverified: clicking it on a real notch.

- Merged `main` into PR #33 and resolved its conflicts with the process monitoring from PR #32. The
  notch lists registered jobs, then finished ones, then observed processes, in one scroll view, and
  queued jobs keep their drag handles. All 13 CTest suites, the 10-second smoke test, the Swift
  format and lint checks, and clang-tidy on `bridge.cpp`, `run.cpp`, and `coordinator.cpp` passed.
  An offscreen render of the combined list with sample data was checked. Unverified: the list and
  dragging on a real notch.

- `hm-run` now says why it is waiting. It used to repeat "waiting for resources" with no reason. It
  prints the reason and the job holding the slot, again when that changes or a minute passes, and a
  summary of how long each reason lasted when the wait ends. The coordinator also returns
  `waiting_reason` in `request_lease` and `get_request` replies, for MCP agents. All 12 CTest suites
  and the smoke test passed, and real waits, including an interrupted one, printed their reasons.
  The `hm-run` messages need no service restart, but the MCP replies carry the reason only once a
  running hm-service is restarted. That restart was left until the
  queue was empty and done later the same day.

- Fixed the queue never moving. macOS had been reporting a memory-pressure warning continuously, and
  the coordinator blocked all work during one. A warning now admits one job at a time, and critical
  memory pressure or CPU at 90% still blocks. In the notch, running jobs show a spinner and green
  text, and queued jobs say what they wait for, using the new `waiting_reason` in job snapshots. The
  row drag state moved from `@State`, which this toolchain cannot compile, into `NotchState`.
  Built and tested once outside the queue with the owner's approval, then restarted `hm-service`,
  which ended the jobs that were waiting. All 12 CTest suites and the smoke test passed, and live
  jobs ran in turn under a real warning. Unverified: the new row's appearance on the notch.

- Queued jobs can be reordered in the notch by dragging them, and every job now has a border: green
  for running, orange for unresponsive, slate otherwise. The new order is the order the coordinator
  admits jobs in. Tests cover the reordering in the core and the drag arithmetic in Swift. Unverified:
  the drag itself with a real pointer on the notch. An hm-service that is already running needs a
  restart before it accepts moves; until then a dragged job returns to its old place.

- Removed the coordinator's RAM-percentage limits and raised its CPU limit to 90%, at the owner's
  request. RAM requests of any size are admitted, for every project, so the `hugin_munin`
  exemption was removed. `coordinator_test` covers the new limits.

- Added job history to the notch. Finished jobs stay in the Jobs list below the active ones, dimmed,
  with their run time and how long ago they ended. The coordinator records when each job finished and
  keeps its agent and project names, which were lost once the agent unregistered, and its elapsed
  time now stops at release. Agents reading capacity do not receive the history. An hm-service that
  is already running keeps its old code, so history appears only after that service is restarted.
  All 12 CTest suites passed, the app stayed running for the 10-second smoke test, and an offscreen
  render of the expanded panel was checked. Unverified: the panel on a real notch.

## 2026-12-14

- Resolved PR #32's conflict with the newer metric-order progress entry while preserving both
  changes and the CPU/GPU/memory/disk/fan order from `main`. The merged source built locally,
  all 13 CTest suites passed, and the app stayed running for the 10-second smoke test. Swift
  formatting/lint, whitespace checks, and full C++ lint (local clang-tidy 23.1.5) passed. Local
  build/test and C++ lint ran through separate one-core `hm-run` leases. The original CI's
  Debug and ASan/UBSan jobs also passed; Release, C++ lint, TSan, and coverage never reached
  checkout because GitHub could not acquire macOS hosted runners. Restarted validation on the
  merged branch; hosted results, including the pinned clang-tidy 23.1.4 check, remain pending.

- Implemented opt-in global agent registration setup for Codex, Claude Code, and OpenCode in
  Settings, preserving existing instructions and backing them up. Added saved executable-name
  selection and per-user macOS process snapshots with PID, interval CPU, and resident memory.
  The notch distinguishes observed processes from registered jobs. `hm-run --agent` identifies
  the originating client. Added temporary-home configuration and process-accounting tests.
  Swift formatting/lint and whitespace checks passed locally. The resource service held the
  local build under CPU pressure, so its queued runner was cancelled without starting work;
  build, test, sanitizer, and launch checks are being validated through PR CI instead. No real
  global agent instructions were changed during implementation.

- Added a reusable Hugin & Munin agent skill and a managed repository instruction template
  for `AGENTS.md` and `CLAUDE.md`. It requires registration for heavy local tasks through
  `hm-run` or a heartbeating MCP client and explains the limits of instruction-based
  compliance. No command hook or automatic installer was added; no runtime code changed.

- Investigated why a running backtest was absent from the notch Jobs list. The live process
  tree showed a directly launched `research.last9m.sweep screen` command with six busy Python
  workers. Confirmed in the bridge and Swift sources that the panel displays coordination
  registrations rather than enumerating OS processes. Documented this visibility limit and
  how to register future runs with `hm-run`. No runtime code changed or tests run.

- Stopped rebuilds from asking for every permission again. The build was signed ad hoc, and macOS
  tied each grant to that build's hash (`designated => cdhash …`). The new
  `scripts/create_signing_identity.sh` creates a self-signed "Hugin Munin Local Signing" code
  signing identity. CMake uses it automatically when it exists (or `HM_CODESIGN_IDENTITY` when
  set), and otherwise signs ad hoc as before. With the identity, the designated requirement is
  the bundle identifier plus the certificate, so it stays the same across builds. Verified: the
  script created the identity in this Mac's login keychain, configure picked it up, and two
  rebuilds produced the same requirement (`identifier "com.anilorhundemiroglu.HuginMunin" and
  certificate leaf = H"5b7c…"`). `codesign --verify --deep --strict` passed, all 12 CTest suites
  passed, and the app stayed running for the 10-second smoke test. A build folder configured
  before this change can hold an older cached value; `-DHM_CODESIGN_IDENTITY=` clears it.
  Unverified: Full Disk Access persisting across a rebuild, which needs the grant in System
  Settings first.

## 2026-12-13

- Reordered the metrics beside the collapsed notch to CPU, GPU, memory, disk, then fan. The
  settings menu and the expanded System slide use the same order. Fan
  stays off by default, and on this MacBook Pro it was turned on in the user's own preferences.

## 2026-12-12

- Added fan speed to the notch (issue #29). The core reads each fan's current, minimum, and
  maximum speed from the SMC through IOKit and reports the busiest fan as a percentage of its
  range. The expanded System slide shows a Fan stat on Macs with fans, and Fan can be turned on
  beside the collapsed notch in Settings, where it is off by default. The fan count, key types,
  and limits are read once, which cut a fan read from about 1.5 ms to about 0.4 ms. This work was
  started on 2026-12-10 and finished today. On this MacBook Pro (Mac14,10) both fans read
  correctly through the collector and the C bridge (stopped at idle, so 0%; limits 1350–5349 and
  1458–5777 RPM). The app built, all 12 CTest suites passed, clang-format, clang-tidy, SwiftFormat,
  and SwiftLint passed, and the app stayed running for the 10-second smoke test. Unverified: a
  non-zero reading with the fans spinning, the expanded panel's layout with five stats, the
  notch wing with Fan turned on, and a Mac without fans.

## 2026-12-09

- Made the notch buttons more visible (issue #26). A shared `NotchButtonStyle` in
  `ui/macos/Style.swift` gives each button a tinted fill and a 1-point border in the same color.
  The colors are muted after a first try with the accent color looked too bright: footer
  actions use a desaturated slate blue, and Quit and the file shelf's remove button use a dusty
  red, with a low-opacity fill and a softened border.
  The app built, all 12 CTest suites passed, the app stayed running for the 10-second smoke
  test, and SwiftFormat lint passed. The look on a real notch, in light and dark appearance,
  is unverified.

## 2026-11-24

- Added a drive icon beside the collapsed physical notch during disk scans and live progress
  on either expanded tab for internal and external drives. The Disk slide shows the internal
  disk's last scan time or scan error. The app built, all 12 CTest suites passed, the app stayed
  running for the 10-second smoke test, and Swift lint and formatting passed. Interactive
  notch layout and progress during a real scan remain unverified.

## 2026-11-24

- Made the expanded notch footer actions easier to identify with bordered buttons and a
  System / Disk segmented control that highlights the active slide. Swift formatting, lint,
  and syntax checks passed. The resource coordinator held the local build in its queue, so
  the build, tests, launch smoke test, and interactive notch behavior are unverified locally.

## 2026-11-22

- Closed the remaining gap in issue #17. CI and the release workflow now pack the macOS 26
  Release build and run it unchanged on `macos-15`, the oldest GitHub-hosted runner, after GitHub
  retired macOS 14 runners on 2026-11-02. Added `scripts/package_build.sh` and
  `scripts/downlevel_check.sh`, which runs metadata, all CTest suites, `mcp_integration`, and the
  launch check from a prebuilt tree. Releases now publish from a separate job only after the
  macOS 15 job passes. Rewrote the macOS 14 procedure around the same script and added a table
  of what is checked automatically, by hand, or not at all.
  Verified locally on macOS 27 only: a Release build packed into a 2.3 MB archive, unpacked in
  place, and passed all 11 CTest suites, `mcp_integration`, and the ten-second launch check.
  The `macos-15` jobs have not run yet, and macOS 14 runtime behavior remains unverified.

- Prepared the external-drive tracking change for a pull request on top of current `main`,
  separating pre-existing signing, permission-guide, and workspace-cleanup edits from the feature.
  Retained the completed build, 12-suite test, lint, smoke, and real external APFS validation
  results recorded below; no runtime changes or additional builds were needed for PR preparation.

## 2026-11-21

- Implemented external volume discovery, UUID-based tracking, per-volume version 2 history,
  capacity, serialized scheduling, offline reports, reconnect handling, and drive selection in
  the existing disk tracker window. Preserved internal version 1 history and the notch's internal
  summary. Added synthetic regression coverage and bridge/live discovery checks. At the user's
  explicit direction, bypassed the constrained resource queue for a one-job validation run.
  The full build and all 12 CTest suites passed; the app stayed running for the 10-second smoke
  test. C++ lint on changed sources, C++/Swift formatting, Swift lint, and diff checks passed.
  A temporary fixture on the connected external APFS drive completed two real scans and reported
  12 MiB of growth with independent capacity/history; removed all fixture files afterward.
  External rename/unplug, exFAT, and interactive Finder/permission behavior remain unverified.

## 2026-11-17

- Added a separate Clang C++/Objective-C++ coverage preset and local report script, plus CI
  summary/HTML/JSON artifacts. All 11 instrumented C++ suite entries pass. The first report
  identified gaps in atomic history-file replacement and UTF-8 bridge previews; added and
  verified focused failure/recovery and Unicode round-trip tests. Recorded the core/bridge
  baseline (88.89% lines, 76.97% branches), exclusions and LLVM missing-profile limitations.
  Hosted coverage publication remains unverified until its new CI job runs.

- Added a proposed external-drive disk tracking plan covering stable volume identity, separate
  histories and capacity, disconnect/reconnect handling, legacy history, UI changes, and validation.
  Planning only; no runtime code changed and no build or tests were run.

- Merged current `main` into the issue-cleanup branch, preserving Swift behavior tests and the
  coordinator's self-build exemption. Resolved documentation conflicts while retaining both
  sets of entries and restored the pre-existing local signing/disk-plan edits. The updated
  Release build, all 12 tests and the ten-second launch smoke check pass; all 12 tracked
  production Swift files pass the pinned formatting/lint checks.

- Clipboard saves retain unsaved revisions on failure, retry automatically with bounded backoff,
  and offer explicit recovery without a new copy. Failed clear/disable deletions stay pending;
  disabling persistence still stops saves. Added content-free C bridge status and Settings
  warnings plus Retry History Storage. Added deterministic core/bridge recovery and concurrent
  mutation tests. All 11 Release tests, the clipboard test under ThreadSanitizer, formatting,
  changed-source static analysis and a ten-second launch smoke check pass; interactive failure
  warnings have not been exercised through the UI. Local LLVM checks used 23.1.5 (CI pins 23.1.4).

- Added minimum-macOS metadata checks for all bundled executables, a macOS 14 runtime release
  checklist, an opt-in synthetic clipboard benchmark and a JSON CPU/RSS sampler for existing
  app/service processes. macOS 14 runtime, real image/UI and controlled ten-minute app
  measurements remain unverified. Recorded an exploratory 30-second-per-workload Release
  core baseline on M2 Pro/macOS 27.0.1, including 500 entries / 46.875 MiB of synthetic image
  payloads. The process sampler completed a ten-second diagnostic; uncontrolled app state
  prevents treating it as a baseline. Minimum-OS metadata and the launch smoke check pass.
  The owner authorized a two-job coordinator bypass after memory pressure blocked admission.

- Added pinned SwiftFormat 0.64.7 and SwiftLint 0.65.1, checksummed tool downloads, local
  check/format commands and a dedicated CI job. Formatted five Swift files without behavior
  changes. All 11 tracked Swift sources pass; a deliberately invalid scratch source fails.
  The integrated Release build, all 11 tests and a ten-second launch smoke test pass on
  macOS 27.0.1; the hosted CI run remains unverified.
- Resolved PR #18 merge conflicts with `main` in the decision and progress logs, preserving
  both the Swift behavior test entries and the coordinator RAM exemption entries. Checked
  the merged diff and conflict markers; no build or runtime tests were rerun for this
  documentation-only conflict resolution.

## 2026-11-14

- Exempted this repository's own builds, jobs from agents registered with project `hugin_munin`,
  from the coordinator's RAM-percentage limits, at the owner's request. The coordinator now keeps
  a second pressure state with its own recovery hysteresis that ignores the 82% RAM rule, and
  drops the "80% RAM minus current use" cap from those jobs' memory budget. Heartbeats only ask
  them to yield for the remaining rules. Other projects are unchanged.
  - Added `coordinator_test` cases at 88% RAM: another project waits and the own build runs.
    Critical RAM, macOS warning pressure, and 85% CPU still hold or yield the own build.
  - clang-format (Homebrew 23.1.5, not CI's 23.1.4) and clang-tidy on the changed files are
    clean. Built with `-j 2` without a lease, since the old service would have queued it. 10 of
    11 tests passed and the smoke test passed. `bridge_test` was skipped because it replaces the
    system clipboard. Sanitizer presets and CI were not run.
  - The running `hm-service` is still the old build. The change applies once `main` is rebuilt
    and that service is restarted.

- Issue #13: brought the Swift behavior tests to `main`. PR #9 had merged them into
  `feature/resource-coordination-main` after #7 merged, so they never reached `main`, and they had
  never been compiled. Applied that work on `09b0607` in branch `test/swift-behavior-main`.
  - Added checks for modifier release (now `ClipboardPreviewSession.modifiersReleased`, shared by
    the panel's flags handler and release timer), and for the real sampler and clipboard watcher:
    repeated `start`/`stop`, no sample after `stop` returns, and both receivers released.
  - Replaced the 1 ms polling loops with a 15-second deadline helper, and raised the CTest timeout
    to 60 seconds.
  - Built locally with `-j 2` and without a coordinator lease when the owner asked for the build, after
    three lease requests stayed queued under constrained memory pressure for about 95 minutes.
    The coordinator treats 82% RAM use as constrained, which this 16 GB Mac is at most of the time.
  - 11 of 12 tests passed, `swift_behavior_test` among them. `bridge_test` was skipped locally
    because it replaces the system clipboard while the owner's app was running. The smoke test
    passed. Sanitizer presets, clang-tidy, and CI were not run.
  - Broke ten tested behaviors one at a time, including Cmd+A recording, paste after a failed
    restore, double paste, Escape, Control release, a leaked or unstopped sampler, shortcut
    migration, injected defaults, and idle recording. The test failed for each, and passes again
    with the code restored.
  - Real focus, Carbon hot keys, Accessibility, paste delivery, full screen, drag and drop, and the
    notch still need the manual checklists.

## 2026-11-09

- Moved `feature/disk_track` onto `origin/main` (`3091895`), which added the resource coordinator,
  the new C++ style, the empty-shelf panel, and the clipboard preview outside the notch.
  - The slides now sit above the jobs list, and the clipboard parameters left the notch code.
  - The disk tracker's C++ follows the new style. `bridge_test` runs its disk scan last, because that
    scan moves `HOME` and the sampler now reaches the per-user coordinator service.
  - Format, `clang-tidy`, all 11 tests, the ASan and UBSan and TSan presets, and the launch smoke test
    pass. A temporary copy forced open showed the System slide, jobs list, and footer fitting the
    319-point panel.
  - Not tested: a real swipe, real clicks on the labels and Disk Tracker button, the Disk slide
    beside the jobs list, a full home-folder scan with its privacy prompts, and the 6-hour schedule.

- Investigated a report that a `.qmd` file could be added to the shelf but not moved out. No
  file-type cause was found: AppKit gives `.qmd`, `.md`, and `.pdf` URLs the same pasteboard data,
  mouse events reach the drag view through the SwiftUI stack, and the existence check still
  succeeded for an app without privacy access to the file. The original failure was not reproduced,
  because that needs a real drag, so this report remains open.
- Fixed a related defect found while reading the code: the panel accepted its own outgoing drags,
  so releasing an item over it could remove the entry without moving the file. Real-drag behavior
  of this fix is unverified. Added unified-log entries for refused drags and final operations.
- Hid the file shelf while it is empty. The expanded panel is now 319 points instead of 446 in that
  state, keeping the jobs list at its height, and the window resizes with it so no invisible area catches the pointer. The empty-shelf
  hint is gone, so dropping on the notch is undocumented in the UI until an item exists.

## 2026-11-08

- Resolved PR #7 conflicts with current `main`, retaining the resource coordinator and adopting
  the new C++ formatting style plus Objective-C++ sanitizer/lint coverage. The merged build,
  all eight tests, formatting, clang-tidy for all C++/Objective-C++ sources, and the 10-second
  app launch smoke test pass. Uncommitted work in the original checkout was left untouched.

- Ported the MCP resource coordination utilities onto current `main`, preserving clipboard
  history, its separate preview, and the file shelf. Jobs appear above the shelf in the hover panel.
  The combined build, all eight tests, formatting, clang-tidy on changed C++ sources, and the
  10-second app launch smoke test pass. The expanded hover layout remains visually unverified.

- Extended both sanitizer presets to Objective-C++, so the macOS pasteboard backend receives
  the same instrumentation as C++. CI and the documented clang-tidy command now include `.mm`.
- Fixed the newly exposed pasteboard lint findings by merging the text condition and checking
  the nullable UTF-8 conversion before constructing a string.
- clang-tidy 23.1.4 passes for all tracked C++ and Objective-C++ sources. All six test programs
  pass under ASan/UBSan and TSan; the changed pasteboard source passes clang-format.

- Replaced the root `.clang-format` with a new style and reformatted all C++ and Objective-C++ to
  it. The style uses a 2-space indent, 80 columns, no short blocks, functions, or loops on one line,
  and braces on their own line after functions and enums. The requested file also set
  `Language: Cpp`, which was left out because clang-format then refuses `pasteboard.mm` and the CI
  Format job fails. The change is formatting only. Local clang-format and clang-tidy 23.1.4, a
  Debug build, all six tests, and the launch smoke check pass. Open branches will need to be
  reformatted or will conflict when they merge this.
- Moved the clipboard preview out of the notch into a window in the middle of the screen, at
  Flycut's size, with scroll and double click as in Flycut. The notch now has no clipboard content
  and returned to its 238-point panel. Clipboard controls moved to a Clipboard section in Settings,
  with new Keep history after quitting and Clear History controls.
- The clipboard history now survives restarts, text and images, in an owner-only unencrypted file.
  The core loads it at start and saves after each change. Clear and turning saving off delete it.
- CI's clang-tidy flagged an empty `catch` in the bridge and an ignored save result. The bridge
  call now reports failure, and the save result is kept with a note on why it is not retried.
- The build, all six test programs, clang-format, the 10-second launch smoke test, and
  `clipboard_test` under ThreadSanitizer pass, and the running app wrote its history file with
  owner-only permissions. clang-tidy was not run because it is not installed locally. The
  preview window, the Settings layout, keyboard handling, focus, and paste have not been exercised
  on a real desktop; the checklist is in `development.md`. Hosted Swift 6.3.3 is unverified until
  CI runs.

- Made the clipboard behave like Flycut with its default settings, checked against Flycut's
  published source.
  - Tapping the shortcut key while holding the modifiers now walks to older entries. It did
    nothing before.
  - The core owns a stack position that persists between previews and resets on a new copy.
    Pasting no longer moves an entry to the front, and a repeat of an older entry is a new entry.
  - The preview is now a keyboard-only card at Flycut's 500 by 320 size with the entry and "N of
    M", replacing the full panel with metrics and buttons. Text previews grew to 4095 bytes.
  - Added Flycut's keys: arrows, J and K, Home, End, Page Up, Page Down, number keys, Delete,
    Return to paste, and keypad Enter to copy. Number keys match by key code, so they also work
    with Shift held, which Flycut's do not.
  - Clicking a history row now pastes. Paste uses Flycut's 0.2 s delay and HID event route.
  - Fixed focus staying on the notch after the preview closed. The old code called `resignKey`
    directly, which does not give up key status. An invisible key panel now takes the keyboard.
  - Copies marked with Flycut's default private pasteboard types are no longer recorded.
  - Not ported: favorites, save to file, search, the source app label, scroll and double click on
    the preview, and history kept across restarts.
  - Build, all six test programs, clang-format, and the 10-second launch smoke test pass.
    clang-tidy is not installed locally, so it was not run. Keyboard, focus, and paste behavior
    have not been exercised on a real desktop; the checklist is in `development.md`.
  - macOS denied reading the owner's Flycut preferences, so only Flycut's defaults are matched.

- Moved `feature/disk_track` onto `origin/main` (`b7fe0ad`), which added the file shelf, GPU, and the
  clipboard history.
  - The slides now sit at the top of the larger panel, above the clipboard and shelf, and the System
    slide shows all four metrics. A swipe only changes slide when the pointer is over the slides,
    because the file shelf below scrolls sideways itself.
  - Fixed the 30 `clang-tidy` findings in the disk tracker code that CI on `main` would have failed.
    Three are suppressed with a reason: one recursion and two thread-safety checks that do not apply.
  - Added the disk tracker to `doc/architecture.md`.
  - Format, `clang-tidy`, all nine test programs, the ASan and UBSan and TSan presets, and the launch
    smoke test pass. Both slides fit the panel in a temporary copy with seeded history.
  - Not tested: a real swipe, including that one over the file shelf leaves the slides alone, and
    real clicks on the labels and the Disk Tracker button.

- Merged main’s clang-tidy CI setup into the clipboard branch, retaining both documentation
  changes. Made the formatter language-neutral so Objective-C++ remains supported, and
  fixed clipboard findings under the new lint checks (unsigned byte masks, size arithmetic,
  explicit/nodiscard declarations, scoped locks, and a const value preventing a move).
  Local clang-tidy 23.1.4, formatting, build, all six tests, and launch smoke check pass.

- Changed the keyboard preview to hold-to-browse: release all shortcut modifiers to restore the
  selection, dismiss, and send Cmd+V to the original app. Escape and focus loss cancel.
  Automatic paste requires Accessibility permission, requested through Settings; without it,
  release still copies and closes. Delivery is skipped if the original app is no longer active.
  The preview background is now 70% opaque and the file shelf is hidden while previewing.
- Release-to-paste local validation: Swift build, all six tests, and the 10-second launch
  smoke check pass. Interactive permission, focus, and paste delivery remain unverified
  on a physical desktop session.

- Changed the default clipboard shortcut to Cmd+Shift+V and migrated the former default while
  retaining custom shortcuts. The shortcut opens a keyboard-focused preview inside the notch:
  left/right browse a selected text/image, Return restores it, and Escape closes. Keyboard mode
  stays open independently of pointer hover and dismisses on focus loss. Browsing preserves
  selection by entry id when new copies arrive, falling back to the newest if an entry is evicted.
- Keyboard preview validation: local Swift build, all six tests, and the 10-second launch smoke
  test pass. Physical keyboard interaction and focus return remain unverified; a manual
  checklist was added to `development.md`.

- Merged main’s file shelf into the clipboard branch, retaining both features in the notch
  and extending the panel to fit both. The combined build, all six tests, formatting, and
  the 10-second app launch smoke test pass. Interactive shelf and clipboard layout remains
  unverified on a physical notch display.

- Fixed PR CI formatting violations using the same clang-format 23.1.4 version as CI.
- Replaced the launch-at-login binding's method reference with an explicit closure to avoid
  the Swift 6.3.3 compiler's crashing isolated Boolean callback reabstraction thunk.
  Local build, all five tests, formatting check, and the 10-second app launch smoke test pass
  with Swift 6.4. Verification on the hosted Swift 6.3.3 toolchain remains pending.
## 2026-11-06

- Added bundled C++23 `hm-service`, `hm-mcp`, and `hm-run` utilities. A private per-user service
  now owns sampling and advisory CPU/RAM/disk/GPU reservations shared by the app and MCP clients.
- Added registration, FIFO job admission, application-supplied and revised estimates, heartbeats,
  conservative orphan holds, ownership checks, bounded history, memory pressure, and freshness.
- Expanded the existing notch hover panel with a scrollable jobs list, states, app estimates,
  and pause/resume admission control. Kept the four metrics and settings UI.
- Added utility setup/usage documentation and removed the excluded connection-diagnostic scope
  from the accepted plan. The full staged plan still includes future work; current limitations
  are documented explicitly in `resource-coordination.md`.
- Verification: normal and ASan/UBSan builds each pass all six tests, including two independent
  MCP clients sharing one service. C++ formatting passes. The app stays running in its 10-second
  smoke test. The UI tool exposed only the transparent hover-catcher window, so the expanded
  layout was not visually verified on the Mac.
- A live runner smoke test initially remained queued under system pressure and exposed a queue
  admission issue after the test client exited. Fixed admission to require an owning-client
  request/poll, added a regression check, and cleared the isolated test reservation after
  confirming no test command survived. A subsequent registered `/usr/bin/true` command completed
  through `hm-run` with exit status 0. Sustained workload calibration is still future work.

- Investigated a Swift 6.3.3 CI compiler crash generating an isolated Boolean callback wrapper.
  Shelf callback annotations and then direct notch state access did not resolve it. Located a
  remaining bound-method conversion in the Launch at login binding and replaced it with an
  explicit closure. Local Swift 6.4 build, tests, and smoke test pass. All five CI checks passed
  on commit `ced4a04`, including Debug and Release builds on Swift 6.3.3.

- Added a temporary file/folder shelf to the expanded notch, with drops onto the collapsed trigger
  opening the panel. Shelf entries show file icons, support dragging to external destinations,
  and have a remove button that leaves originals intact.
- Added C++ shelf membership and a C bridge, including normalization and duplicate rejection.
- Built the app, passed all five test programs, and passed the 10-second launch smoke test.
- Real Finder drag/drop, copy/move, cancellation, scrolling, and physical notch interactions
  remain unverified; the manual checklist is in `development.md`.

- Added a Disk slide to the expanded notch panel, beside a System slide with the existing readout.
  It shows the free space, how it changed, and the top three things that grew. A trackpad swipe or
  the System and Disk labels in the footer move between the slides.
- Verified in a temporary copy of the app with seeded history and the panel forced open:
  - Both slides line up on first open. Reopening keeps the chosen slide, with the right content.
  - Synthetic swipe events moved one slide each way, and a swipe with two deltas moved only one.
    That test removed the check that the event is over the panel, because synthetic events have no
    window.
  - The unmodified app stayed running for 10 s, and all seven test programs pass.
- Not tested:
  - A real trackpad swipe, a real mouse wheel, or a real click on the labels.
  - The slide's other states, shown when there are no scans, nothing grew, or a scan is running.
- Fixed two disk tracker defects found by an independent code review, on `feature/disk_track`.
  - A failed first save stopped scheduled scans for good, because the attempt was forgotten when no
    history existed. `disk_tracker_test` now checks that the schedule continues.
  - The window kept showing the old report when a second scan finished within the same second as
    the first. No test covers this, because the tests do not reach Swift.
- Left as they are, from the same review:
  - A folder under 10 MB that becomes unreadable still counts toward its parent's earlier size, so
    the parent can show a false loss of up to 10 MB. This is below the 50 MB needed for a row.
  - Quitting while a report is being built waits for it to finish, which is brief at these snapshot
    sizes.
- Merged `main` into the GPU and CI branch. The first CI run of the branch failed in both builds
  with the Swift 6.3.3 compiler crash described below, because the branch predated the fix to the
  login toggle in `ced4a04`. The merge brings that fix in, and it needed no other Swift change.
  The merged shelf code had one clang-tidy warning, fixed with `[[nodiscard]]`.
- Added `clang-tidy` to the project and to CI.
  - `.clang-tidy` covers bug-finding and modernization checks, `tests/.clang-tidy` turns off three
    checks that do not fit test code, and style-only checks stay off.
  - A new Lint job runs clang-tidy 23.1.4 and fails on any warning.
  - `.clang-format` now names the language and the latest C++ standard. No file changed format.
  - `third_party/.clang-format` turns formatting off for vendored code.
  - Fixed the 9 warnings in the committed code, with no change in behavior: an `explicit`
    constructor, `std::scoped_lock`, a `stop_token` passed by reference, an explicit `void *` cast,
    and clearer declarations.
- Investigated a Swift 6.3.3 CI compiler crash generating an isolated Boolean callback wrapper.
  Shelf callback annotations and then direct notch state access did not resolve it. Located a
  remaining bound-method conversion in the Launch at login binding and replaced it with an
  explicit closure. Local Swift 6.4 build, tests, and smoke test pass. All five CI checks passed
  on commit `ced4a04`, including Debug and Release builds on Swift 6.3.3.

- Added a temporary file/folder shelf to the expanded notch, with drops onto the collapsed trigger
  opening the panel. Shelf entries show file icons, support dragging to external destinations,
  and have a remove button that leaves originals intact.
- Added C++ shelf membership and a C bridge, including normalization and duplicate rejection.
- Built the app, passed all five test programs, and passed the 10-second launch smoke test.
- Real Finder drag/drop, copy/move, cancellation, scrolling, and physical notch interactions
  remain unverified; the manual checklist is in `development.md`.

## 2026-11-05

- Added the disk tracker, on the `feature/disk_track` branch, in a separate window opened from a
  new Disk Tracker button in the expanded notch panel.
  - The core scans folders on a background thread at low priority, saves a snapshot of sizes, and
    compares two snapshots. It names the projects, folders, and files that grew, and sets that
    against the change in free space on the startup volume.
  - New platform boundary `disk_walk.hpp`, with the macOS walker built on `fts`. It stays on one
    volume, does not follow symlinks, counts hard links once, and does not download cloud files.
  - The window shows the summary, a folder tree, a list of large files, the folders to scan, and
    progress. Scans repeat every 6 hours once the user has asked for the first one.
- Verified:
  - All seven test programs pass, and under ASan and UBSan and under TSan. The sanitizers ran
    through CMake flags, because the branch was cut from `42a4dea`, before the sanitizer presets.
  - Scan sizes against `du`: `/Applications` matched exactly (41,487,492 KiB, 210,041 files).
    `~/Documents/workspace` was within 0.15% (3.5 million files), and it took 123 s at low priority
    against 90 s for `du`. Its snapshot was 178 KB.
  - Ran the window in a temporary copy of the app that opened it at launch and scanned a test
    folder with `HOME` redirected. Empty state, summary, Large files, and the unreadable count all
    rendered with correct figures. The listed changes added up to the +884 MB shown.
  - The unmodified app stayed running for 10 s and wrote no history before a scan was asked for.
- Not tested:
  - Clicking in the window. No test drove the notch button, row expansion, the context menu, Allow
    Access, or the Folders popover.
  - A full scan of the real home folder from the app, or any of the macOS privacy prompts it raises.
  - A scheduled scan after 6 real hours, which is only covered by `disk_tracker_test` with a fake
    clock.
  - The cloud storage setting, on a real cloud folder.
- Found along the way: `@State` does not compile in this CMake build because the SwiftUI macro
  plugin is not found, so window state lives in an `@Observable` class like the other settings.
- Added the copy/paste buffer: a clipboard history of text and images, restored on click.
  - The core keeps a bounded history (`core/src/clipboard.cpp`): 50 entries by default, 1 to 500
    in Settings, and at most 64 MiB of payload in total, evicting the oldest first. Content equal
    to an existing entry reuses it and moves it to the front, so each distinct payload appears
    once, most recent first. Ids are never reused.
  - The pasteboard sits behind a second platform boundary (`core/include/hm/pasteboard.hpp`),
    implemented for macOS in `core/src/platform/macos/pasteboard.mm` with `NSPasteboard`: text is
    preferred when both are present, images are kept as TIFF, and PNG is converted. The watcher
    polls the change count every 0.5 s, because there is no event API for other processes' copies
    without privileges. Its own writes are marked seen, so a restore is not recorded as a copy.
  - The bridge grew the `hm_clipboard_*` C API: a malloc'd deep-copy snapshot with a 255-byte
    UTF-8 text preview per entry, capacity changes while running, restore, and clear.
  - The notch panel now shows the history below the metrics: click an entry to put it back on the
    clipboard, then paste with Cmd+V. Rows show a thumbnail, the preview, the byte size, and a
    relative time; a Clear button empties the history. The expanded panel grew from 112 to 320
    points to fit the list.
  - A global shortcut opens the history by expanding the notch: Cmd+Shift+C by default, editable
    in Settings through a key recorder, saved in UserDefaults with the capacity. It is registered
    with Carbon's `RegisterEventHotKey`, which needs no Accessibility permission.
  - Restoring writes the entry back to the pasteboard and moves it to the front. Pasting into the
    frontmost app automatically would need Accessibility permission, so the user pastes with
    Cmd+V; this is the documented semantic.
- Fixed during testing: a poll can land inside another process's pasteboard write, between the
  clear and the new contents, when the change count has already moved but the data is not there.
  The first version marked such a count as seen and lost the copy forever; `bridge_test` failed
  about two runs in three because of it. The tracker now retries an empty or failed read once on
  the next poll before treating the count as settled.
- Tests:
  - `clipboard_test` drives the core with a fake pasteboard: history and dedup rules, capacity
    clamps and eviction, the byte budget, image and kind handling, the poll's retry for mid-write
    and failed reads, own-write suppression, and the watcher thread's notifications, restore,
    live capacity change, and clear.
  - `bridge_test` gained a live pasteboard round trip: start, two text copies, restore, image
    bytes across the bridge, clear, stop. It temporarily replaces the clipboard's contents, which
    is unavoidable behind the C interface.
- Verified on macOS 27.0.1 (Apple clang 21, Swift 6):
  - All five test programs pass in Debug, and under ASan with UBSan. `clipboard_test` and
    `bridge_test` pass under TSan; TSan first flagged a race in the test's own fake pasteboard,
    fixed by giving the fake a mutex, like the system gives the real one.
    `bridge_test` was run five more times to check the mid-write fix holds.
  - `clang-format` is clean, and the check now covers `*.mm` in CI and the docs, because the
    pasteboard backend is Objective-C++.
  - `scripts/smoke_test.sh` passes: the app stays running for 10 s. Launched by hand, it also
    stayed alive through two real copies made with `pbcopy`.
- Not verified by hand: the notch list itself and the Cmd+Shift+C shortcut on a real keyboard, as
  that needs an interactive session on a Mac with a notch. A shortcut that another app already
  registered is silently unavailable; the register call's result is not surfaced in the UI. The
  list also has no keyboard navigation, and its relative timestamps refresh only when the
  history changes.
- Added GPU usage and put CPU, memory, disk, and GPU side by side in the notch and its panel.
  - Ported GPU reading from `resource_visualizer`, keeping only utilization and core count. With
    several GPUs, the notch shows the busiest one.
  - Replaced the left and right pickers in Settings with a checkbox per metric. The wings and their
    hover area resize to fit. The panel widened from 480 to 640 points and always shows all four.
- Verified on a MacBook Pro with an M2 Pro:
  - All four test programs pass.
  - GPU core count matched the system (19). Under a sustained Metal load, GPU read 99%, the same as
    `ioreg`, then fell back afterwards. A read takes about 25 µs.
  - The app showed all four metrics, with two per side. Three metrics split as two and one. Two
    metrics narrowed the notch live.
  - With two metrics, hovering inside the narrower wing expanded the panel 5 of 5 times, and
    hovering at the old outer edge did not, 5 of 5 times.
- Known issues:
  - The driver seems to report GPU activity since the last read, so a second read within
    milliseconds returns 0. With `ioreg`, whichever ran second read 0. Another tool polling the GPU
    at the same moment could make this app briefly show 0%.
  - One hover inside the wing failed to expand the panel during testing. It did not happen again in
    the 7 later attempts on the same code, and the cause is unknown.
  - The wider notch covers more of the menu bar, so it can hide menu bar items. This was not
    checked with a full menu bar.
- Published the project to https://github.com/oorhunn/hugin_munin as a public repository.
- Added the settings menu UI and the README icon.
  - A Settings button in the expanded notch panel opens a small window with the update interval,
    the metric on each side of the notch, and launch at login.
  - `start_sampling` became a `Sampler` class so that the interval can change while it runs.
  - The second sample now arrives within a second whatever the interval, because CPU showed as
    unknown for a full interval after launch. Found while testing a 5 second interval.
  - Added the icon at `doc/media/icon.png`, resized from 1254 to 512 pixels. It reads well on light
    and dark backgrounds.
- Verified on the real app:
  - All four test programs pass, and `sampler_test` and `bridge_test` pass under TSan.
  - Saved settings load at launch, and changes are saved.
  - The interval changes live: over 3 seconds the notch showed 1 distinct image at 10 s and 7 at
    0.5 s.
  - Changing a side of the notch updates it live.
  - Launch at login registered with macOS and unregistered again, with no error.
- Not tested: an actual login. A login item is tied to the app's location, so one enabled from
  `build/` stops working if that folder is deleted.
- Added the first runnable app, `build/HuginMunin.app`, built entirely through CMake.
  - `start_sampling` reads CPU and memory every second and disk every 60 seconds on a background
    thread. A failed memory or disk read keeps the last value, and a failed CPU read shows as
    unknown.
  - Added the C bridge (`hm_bridge.h`) that the Swift UI uses.
  - Ported the notch from `resource_visualizer`: window handling and hover are unchanged. The
    expanded panel shows CPU, memory, disk, and a Quit button. It has no GPU, process list, chip
    view, or dashboard link. The old app's menu bar pill for screens with no notch came across
    with this code, but that behaviour is still postponed and was not tested.
- Verified on a MacBook Pro with an M2 Pro, with an external display as the main screen:
  - All four test programs pass in Debug and Release, and under ASan and UBSan. `sampler_test` and
    `bridge_test` also pass under TSan.
  - Ran the real app: it picked the built-in display, showed live values, expanded on hover,
    collapsed when the pointer left, and exited through Quit with no crash report.
  - The panel's disk figures matched Foundation (70.6 GB free, 85% used).
  - Used about 51 MB of memory and 0.53 s of CPU time over its first 54 s.
- Problems fixed along the way:
  - The app crashed on launch because the C callback inherited `@MainActor` isolation and trapped
    on the sampling thread. All tests passed anyway, because they do not cover Swift. The callback
    is now a nonisolated top-level function.
  - `swiftc` leaves dependency files inside the bundle, which breaks signing, and they have
    different names in Debug and Release. The build now deletes both.
  - Incremental Swift builds failed on relink with `cannotResolveTempPath`, so the app now always
    builds in whole-module mode. This raised the minimum CMake version to 3.29.
- Not done: an app icon and Ubuntu support. The bundle is signed ad hoc only, so it is not ready to
  distribute.
- Added the C++23 core (`hm_core`), ported from `resource_visualizer`, with a CMake build and tests.
  - CPU per-core ticks, usage, and average, and system memory, ported from its C++ backend.
  - Disk usage for the startup volume, rewritten in C++ using CoreFoundation because the original
    was in Swift. Purgeable space counts as free, as before.
  - Collectors now return `std::expected` instead of throwing.
  - Not ported: processes, GPU, and P/E core topology.
- Verified on macOS 27.0.1 (Apple clang 21):
  - Both test programs pass, including under ASan and UBSan.
  - Sampled at the same time, CPU average was within about 2 points of `top` and wired memory
    within 10 pages of `vm_stat`.
  - Memory total, core count, swap, and compressed memory matched system tools exactly. Disk total
    matched Foundation exactly, and free space was within 0.3% across separate readings.
  - `collect_disk` takes about 8 to 10 ms. Memory and CPU together take about 23 µs.
- Set up the project rules and documentation: `README.md`, `CLAUDE.md`, `AGENTS.md` (points to
  `CLAUDE.md`), and `doc/`.
