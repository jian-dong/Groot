# Verification

The reference build uses BehaviorTree.CPP 4.11.1 at `365b2e499d34ba1220588188a7aa045158909b0f`. The verification environment was Linux x86-64 on Ubuntu 24.04 with GCC 13 and Qt 6.4.2.

| Workflow | Evidence |
| --- | --- |
| Groot 1 editor compatibility | `editor_test` exercises original XML fixtures, node and subtree editing, palette changes, ordering, and undo/redo. The installed binary exports SVG from an original CrossDoor XML fixture. |
| BehaviorTree.CPP 4 XML | `btcpp4_test` exports a tree with scripts and repeated remapped subtrees, then ticks it in the actual 4.11.1 factory and checks the Blackboard value. |
| Multi-file editing and workspace | `workspace_test` edits an included subtree using the GUI, checks search, live XML and a second canvas, saves the owning file, and ticks the saved project in the factory. It exercises background project opening, cycle rejection, external-edit protection and file moves. It also checks the initial viewport geometry and loads and exports a tree with 1,232 scene nodes. |
| Live publisher and debugger | `monitor_test` uses a real 4.11.1 publisher over loopback. It checks status, Blackboard, break/resume, pre-tick replacement, post-tick result override, live recording, disconnect cleanup, and connecting to a replacement publisher. It also checks recent status history and canvas updates with a real 1,024-leaf publisher. |
| Historic live publishers | Loopback witnesses use an actual 4.1.1 publisher for protocol-1 status and breakpoint operations and the original bundled v3 publisher for tree and status reception. [Workflow and publisher capabilities](monitor.md) |
| Replay and profiling | `replay_test` exercises real 4.11.1 FileLogger2 and SQLite logs and an original Groot `.fbl`. It checks background log opening, playback timing, reverse seeking, range and name filtering, per-status totals, running-time accumulation, and SQLite session selection. Its large fixture has 1,024 nodes and 262,144 transitions. Genuine 4.3.8 binary and SQLite logs were also generated and read back. [Replay guide](replay.md) |
| Linux distribution | Install smoke checks launch the installed executable. CPack builds a relocatable Linux archive with the executable, icon, desktop entry, notices and documentation. Required Qt 6, SQLite and ZeroMQ shared libraries come from the target system. |

Run the suites with `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`. The default Qt 6 build passed five suites. The build with `-DGROOT_ENABLE_MONITOR=OFF` passed four suites and reports the unavailable mode from the CLI. Both builds used a local checkout of the pinned BehaviorTree.CPP commit. In a separate Qt 5-only environment, CMake stopped at the required Qt 6 dependency. See the [ELF inspection](research/02-runtime-and-regressions.md#linked-dependencies) for the new binaries' declared Qt dependencies.

On the Qt 6 build, loading and serializing the 1,232-node tree took 464 ms. The large replay fixture took 605 ms to load, 28 ms for two distant seeks and 35 ms to apply its node-name filter. These are measurements from a verification run, with performance dependent on tree structure, log contents and hardware.


The installed application connected to a separate BehaviorTree.CPP 4.7.2 fixture and opened the `.btlog` it produced. REA recovered the older publisher’s tree XML, status replies, and blackboard replies from its loopback capture. See [runtime evidence](research/02-runtime-and-regressions.md).
