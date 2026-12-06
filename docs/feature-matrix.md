# Feature matrix

Workbench requires Qt 6. The Groot2 column reflects the [public product page](https://www.behaviortree.dev/groot/). The [verification record](verification.md) describes the Workbench test scope.

| Function | Groot 1 | Workbench | Public Groot2 capability |
| --- | --- | --- | --- |
| Drag-and-drop tree editing, automatic layout, custom palette and undo | Available | Existing scene operations, subtree editing and SVG export | Drag-and-drop editor |
| BehaviorTree.CPP versions | 3.x | Legacy XML, 4.x manifests and XML, legacy and v4 publishers, and legacy and v4 logs | 3 and 4 |
| Multi-file projects | Single-document editor | `.btproj`, nested includes, project navigation and per-file saving | Multi-file projects |
| XML preview, node search, second tree view | Basic palette filtering | Live XML preview, node navigation across trees and a second canvas | Live XML, large-tree search and split view |
| Appearance, help, image export | SVG export | Light, dark, darker and custom palettes, keyboard shortcut dialog, and SVG, PNG and JPEG export | Themes, shortcuts and graph images |
| Real-time monitoring | Legacy publisher and v3 snapshots | Runtime subtree instances, status, structured Blackboard scopes and `.btlog` recording | Runtime execution, Blackboard and recording |
| Execution control | None | Breakpoints, return-status replacement, hook presets, optional zoom, and quick Continue/Success/Failure controls | Breakpoints, fault injection and dummy substitutions |
| Replay and profiling | Legacy `.fbl` replay | `.fbl`, `.btlog` and SQLite replay, speed control, include/exclude and time filters, JSON export, timeline zoom, running durations and status counts | Replay speeds, transition filters, query export, timeline zoom and running duration |
| Large trees and logs | No measured performance baseline | Automated cases exceed 1,000 tree nodes and 250,000 transitions | Large-tree search and monitoring |
