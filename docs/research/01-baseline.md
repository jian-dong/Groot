# Groot 1 baseline and REA evidence

## Reproduction

- Groot commit `70973d0` with the BehaviorTree.CPP v3 gitlink at `73e10fb8b2a7088521352d6d11fcd8633ba6036c`.
- Ubuntu 24.04 container, GCC 13.2, CMake 3.28.3, Qt 5.15.13, Linux x86-64.
- Configured and built the original tree out of source in release mode. `Groot --help` ran, and `QT_QPA_PLATFORM=offscreen Groot --mode editor --file test_data/crossdoor_with_subtree.xml --output-svg crossdoor.svg` wrote a nonempty 78,746-byte SVG.
- Original `editor_test` and `replay_test` both reached test initialization and then crashed under the offscreen Qt platform. The baseline records the failure as well as the successful CLI editor path.

## Analysis

REA 7.0.0 on Node.js 24.23.0 passed its Codex registration and skill checks. An MCP initialization and tools listing against the configured launcher returned 274 tools. Ghidra and Hopper were unavailable for native decompilation.

`rea inspect-elf-dependencies <original-build>/Groot --detail summary --evidence_output <file> --json` inspected the original executable, SHA-256 `5ca00d63fb5350d96328ce6c0a6bcf1a1d1668f804ab563847d5efdfa605df94`. The ELF observation lists `libbehavior_tree_editor.so` and Qt5 Widgets, Gui and Core as direct dependencies. The parent evidence record is `ev_4a6a04d028642bffe8d4f580e7c478d49faa6421d68484f8a00951d35e0054ad`.

GDB reproduced the original `replay_test basicLoad` crash and saved a core from the open-source build. `rea inspect-recorded-crash <core> --producer-limits '{"input_bytes":41943040}' --json` inspected the core using an isolated Python environment with pwntools 4.15.0, pyelftools 0.33 and Unicorn 2.1.2. REA record `ev_3e854ba64c6240802ecb7933681c6e173b686230a0db61f094adcb2d557b4092` reports signal 11 and a fault address of `0x18`. The GDB stack locates the crash in Qt's `QGraphicsItem::isSelected()` via `NodePainter::drawNodeRect()` and `NodePainter::paint()`. The source exposes the paintable graphics item to the scene from its constructor, before `FlowScene` attaches the item to its `Node`. Registration now occurs after both objects are linked and the node is in the scene's map. REA export inspection of the original `libbehavior_tree_editor.so` independently locates `QtNodes::NodePainter::drawNodeRect()` at ELF symbol value `0x100ac0`, with a size of 735 bytes. The export evidence is `ev_7cb2d0ce7bdf1c4c1ed3591e20782ecd82d4bbf35fd3a4f4bb75e46cf4bda580`. The original core and local tool outputs are retained outside the source tree.

## Selected public specifications

The local BehaviorTree.CPP 4.11.1 checkout at `365b2e499d34ba1220588188a7aa045158909b0f` is the specification for `WriteTreeToXML`, `Groot2Publisher`, `FileLogger2` and SQLite recording. The runtime generates instance XML with `_uid` and `_fullpath` attributes. Multiple instances of a reusable subtree require independent scene and blackboard mappings. A status byte from 10 through 14 represents a transition to idle with the previous state encoded. The publisher's transition stream and FileLogger2 use nine-byte records. The public Groot2 product page supplies user-facing capabilities for the [feature matrix](../feature-matrix.md).
