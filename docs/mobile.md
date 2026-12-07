# AirTop on air/OS Mobile

AirTop declares the Mobile Kit (`MOBV` resource in `resources/AirTop.rdef`).
Under the MobileShell, the monitor window hides its menu bar and the
dashboard and shows a touch activity monitor instead. Back on the desktop,
the dashboard returns with its saved frame fitted to the current screen.
Both views share the sampler, its interval and its history.

## Layout

**Top bar**

- Pause / resume (the sampler keeps running; the view freezes).
- The title.
- The sampling interval. Tapping it offers 0.25, 0.5, 1 or 2 s in an action
  sheet.

Choose a section from the tabs. In a narrow or short window, use the section menu in the top bar. The graph and its table scroll together.

| Section | Card | Table |
|---------|------|-------|
| CPU | load over the last two minutes, one bar per core | usage, model, cores, frequency, teams, threads, page faults, per-core load |
| Memory | memory in use over two minutes | in use, available, total, cache, block cache, swap |
| Processes | — | search field, sort (CPU, memory, name), one row per team |
| Disks | used space per volume | free space, file system and mount point of each volume |
| Network | download and upload over two minutes | address, current rate and totals per interface |
| System | temperature over two minutes (when there is a sensor) | host, OS, processor, graphics, uptime, temperature, sampling cost |

The cards use the auxiliary panel’s dark palette, and the graphs fill the window's
width. As on the desktop, they draw one sampling interval behind collection,
so their edge never extrapolates.

**Processes**

- The search field filters by name or command while you type.
- Tapping a process opens its page: CPU, resident and virtual memory,
  threads, priority, team and user IDs, and the command.
- **Quit** sends `B_QUIT_REQUESTED` to the team's application. A process
  that is not an application says so, and points to Kill.
- **Kill** calls `kill_team()`.
- Both ask first in an action sheet (Kill in red). A toast confirms the
  result, and the page closes.

**Phone or tablet**

The layout follows the window's size and changes again whenever the window
is resized:

- **Phone**: narrower than 17 × `TargetSize()` or shorter than
  9 × `TargetSize()`. It shows one section at a time, including Processes.
- **Tablet**: everything larger. The section's card and table are on the
  left and the process list is always on the right, so the segments are
  CPU, Memory, Disks, Network and System. Graphs are taller.

## Code

| File | Role |
|------|------|
| `src/MobileMonitor.cpp/.h` | the touch view: bars, sections, graph cards, process list and process page |
| `src/Dashboard.cpp` (`MonitorWindow`) | `PrepareWindow`, `B_MOBILE_VIEW_CHANGED`, switching views and fitting the desktop window |
| `vendor/mobile-kit/MobileKit.h` | vendored Mobile Kit header (identical to the SDK's) |

## Testing

In a VM with the MobileShell running:

1. Quit any installed AirTop, then copy the build to
   `~/config/non-packaged/apps/AirTop/`.
2. Run it at 720×1280 and at 1280×800 (`screenmode`).
3. Start a throwaway process (`sleep 100000 &`). Search for it, open it and
   kill it. Quit a disposable application (StyledEdit) from its page.
4. Quit the shell and check that the dashboard comes back.

## Known gaps

- The process list has no per-thread view, and no priority changes.
- GPU load is not exposed by the display API, so the System section names
  the adapter only.
