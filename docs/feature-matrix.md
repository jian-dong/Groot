# Feature matrix

Workbench targets Linux with Qt 6. The comparison covers publicly documented editor, monitor, and replay workflows. [Groot2 product page](https://www.behaviortree.dev/groot/) · [Public changelog](https://github.com/BehaviorTree/Groot2/blob/main/README.md) · [Beta 4 notes](https://www.behaviortree.dev/blog/beta4/) · [Beta 5 notes](https://www.behaviortree.dev/blog/beta5/)

| Function | Groot 1 | Workbench | Public Groot2 capability |
| --- | --- | --- | --- |
| Drag-and-drop tree editing, automatic layout, custom palette and undo | Available | Existing scene operations, subtree editing and SVG export | Drag-and-drop editor |
| BehaviorTree.CPP versions | 3.x | Legacy XML, 4.x manifests and XML, legacy and v4 publishers, and legacy and v4 logs | 3 and 4 |
| Multi-file projects | Single-document editor | `.btproj`, include-only entry files, include editing, recent projects, per-file and project saves | Multi-file projects and include editing |
| XML preview, node search, second tree view | Basic palette filtering | Live XML preview, node navigation across trees and drag-and-drop selection in a second canvas | Live XML, large-tree search and split view |
| XML options and diagnostics | Legacy XML syntax | Legacy tag-style export preference, empty-port omission, configurable port checks, script editor, and subtree cycle and missing-reference diagnostics | Legacy syntax, XML preferences, pre/post scripts, and hierarchy warnings |
| Appearance, help, image export | SVG export | Light, dark, darker and custom palettes, keyboard shortcut dialog, and SVG, PNG and JPEG export | Themes, shortcuts and graph images |
| Real-time monitoring | Legacy publisher and v3 snapshots | Runtime subtree instances, status, structured Blackboard scopes and `.btlog` recording | Runtime execution, Blackboard and recording |
| Execution control | None | Breakpoints, return-status replacement, hook presets, optional zoom, and quick Continue/Success/Failure controls | Breakpoints, fault injection and dummy substitutions |
| Replay and profiling | Legacy `.fbl` replay | `.fbl`, `.btlog` and SQLite replay, speed control, include/exclude and time filters, JSON export, timeline zoom, running durations and status counts | Replay speeds, transition filters, query export, timeline zoom and running duration |
| Large trees and logs | No measured performance baseline | Automated cases exceed 1,000 tree nodes and 250,000 transitions | Large-tree search and monitoring |

Executor versions determine the available debugger phases and recording support. The stock threaded action in 4.11.1 bypasses the publisher hook callbacks. [Monitor guide](monitor.md)

The comparison excludes the vendor's activation and subscription services. Workbench supplies built-in log readers. The public changelog previewed a third-party plugin API without publishing its interface. [Verification record](verification.md)
