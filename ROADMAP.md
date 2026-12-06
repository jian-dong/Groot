# Roadmap

## Baseline and dependency migration

- [x] Build Groot 1 from `70973d0` against Qt 5.15.13 and its pinned v3 submodule.
- [x] Run the original editor against the CrossDoor fixture and export SVG.
- [x] Capture the original test crash, inspect the core in REA, and trace the call stack in GDB.
- [x] Move the application to target-based CMake and C++17 with the pinned BehaviorTree.CPP runtime. Use its XML, publisher protocol and log formats throughout the application.
- [x] Require Qt 6 for the Workbench build and verify it with Qt 6.4.2.

## BehaviorTree.CPP 4 and user workflows

- [x] Verify XML format 4 round trips, subtree remapping and execution order with the editor suite and a real BehaviorTree.CPP factory.
- [x] Verify multi-file editing, search, XML preview, side-by-side inspection, undo and redo.
- [x] Verify live discovery, status, Blackboards, recording, reconnection, and debugger state transitions with actual loopback publishers.
- [x] Verify FileLogger2 and SQLite replay, including filtering, variable speed, running time and per-status counts.
- [x] Verify include editing, per-file saves, XML preferences, hierarchy and port diagnostics, themes, shortcuts and graph image export.
- [x] Verify saved debugger hooks, quick breakpoint responses, structured Blackboard entries, and the independent replay timeline and JSON export.
- [x] Verify runtime dummy results and restoration for threaded actions and running branches on the patched 4.11.1 executor.
- [x] Run the Workbench suites directly with GoogleTest in CI, using a pinned test submodule.
- [x] Verify monitor session lifecycle and protocol handling directly with a scripted loopback publisher, alongside the real runtime debugger tests.
- [x] Verify project save scope, retained edits in other files, and recovery after a partial commit.
- [x] Verify playback windows, speed changes, exact stops and reverse seeks directly through the replay timeline.
- [x] Verify shared FileLogger2 headers and transition validation in live recording and replay.

## Distribution

- [x] Verify installation and launch with Qt 6, with and without live monitoring.
- [x] Package the Linux x86-64 executable, desktop entry, original Workbench icon, documentation and dependency notices.
- [x] Exercise editing and live monitoring with over 1,000 nodes, and replay with over 250,000 transitions.

The [verification record](docs/verification.md) describes the tested workflows and environment. The [feature matrix](docs/feature-matrix.md) maps the implemented workflows to the public product capabilities.
