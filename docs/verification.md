# Verification

The reference build uses BehaviorTree.CPP 4.11.1 at `365b2e499d34ba1220588188a7aa045158909b0f`. The verification environment was Linux x86-64 on Ubuntu 24.04 with GCC 13 and Qt 6.4.2.

| Workflow | Evidence |
| --- | --- |
| Editor regression coverage | `editor_test` exercises format 4 fixtures, node and subtree editing, palette changes, ordering, and undo/redo. The installed binary exports SVG from the migrated CrossDoor XML fixture. |
| BehaviorTree.CPP 4 XML | `btcpp4_test` verifies node scripts, `Finally`, port diagnostics and repair, and repeated remapped subtrees. It exports trees, ticks them in the 4.11.1 factory and checks result and Blackboard values. It also checks that XML without format 4 leaves the active tree intact. |
| Multi-file editing and workspace | `workspace_test` edits includes and saves one source file while preserving another source's pending edits. It exercises search, live XML, split view, theme preferences, shortcuts, hierarchy warnings, PNG and JPEG, background opening, external-edit protection and file moves. It checks the initial viewport and loads and exports a tree with 1,232 scene nodes. |
| Live publisher and debugger | `monitor_test` runs a real 4.11.1 publisher over loopback. It checks nested Blackboard values, hook presets, quick breakpoint responses, auto-zoom, replacement and recording, reconnect and cleanup. The large fixture uses a real 1,024-leaf publisher. The handshake tests reject previous protocol versions and older or unversioned publishers. |
| Replay and profiling | `replay_test` exercises real 4.11.1 FileLogger2 and SQLite logs. It checks timing, seeking, include/exclude and time filtering, independent timeline bounds, filtered JSON, per-status totals and running-time accumulation. Its large fixture has 1,024 nodes and 262,144 transitions. [Replay guide](replay.md) |
| Linux distribution | Install smoke checks launch the installed executable. CPack builds a relocatable Linux archive with the executable, icon, desktop entry, notices and documentation. Required Qt 6, SQLite and ZeroMQ shared libraries come from the target system. |

Run the suites with `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`. The default Qt 6 build passed five suites. The build with `-DGROOT_ENABLE_MONITOR=OFF` passed four suites and reports the unavailable mode from the CLI. Both builds used a local checkout of the pinned BehaviorTree.CPP commit. A separate configure run exercised CMake's default dependency fetch through a local Git mirror. See the [ELF inspection](research/02-runtime-and-regressions.md#current-runtime-only-builds) for the rebuilt binaries' declared dependencies.

On the Qt 6 build, loading and serializing the 1,232-node tree took 464 ms. The large replay fixture took 605 ms to load, 28 ms for two distant seeks and 35 ms to apply its node-name filter. These are measurements from a verification run, with performance dependent on tree structure, log contents and hardware.
