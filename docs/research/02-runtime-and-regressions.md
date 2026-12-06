# Runtime and regression evidence

## Loopback publisher

`monitor_test` drives the monitor against an actual BehaviorTree.CPP 4.11.1 `Groot2Publisher`. The fixture binds to `127.0.0.1`, instantiates the same subtree twice, seeds an integer blackboard entry, and registers a local action with a tick counter. The test exercises discovery, live statuses, blackboard display, a pre-tick breakpoint, status replacement, transition recording, and cleanup when disconnecting. A replacement publisher on the same TCP port exercises rediscovery after a disconnect. Execution mutations are confined to the fixture.

A separate run of that workflow was captured on `lo` inside a container with external networking disabled. `tcpdump` recorded 199 packets. REA 7.0.0 used TShark 4.2.2 to read the capture through EOF and returned all 106 payload-bearing packets. The capture digest is `cb5e396af1a6357e91b2772e84819308fa32a1bd07ffad6c2e0eedfe4f1a872c` and the evidence ID is `ev_6ac178960bd532598f352b2a0d654d55dd7be90eaeca515a0e57c18da8722f79`.

```sh
REA_TSHARK_COMMAND=/absolute/path/to/tshark rea inspect-packet-capture capture.pcap \
  --fields tcp.srcport --fields tcp.dstport --fields tcp.len --fields tcp.payload \
  --display_filter 'tcp.len > 0' --all_matches --json
```

A local post-processing check on the REA packet fields matched 35 request/reply headers on the control port by request ID and operation. The observed operations included status, blackboard, hook insertion, hook dump, breakpoint resume, hook removal, recording toggle, and transition retrieval. All decoded replies in this recording carried one runtime UUID. This check recognizes the short ZeroMQ message headers according to public BehaviorTree.CPP source. It does not reconstruct every TCP segment or decode all message bodies. The captured run predates the replacement-publisher assertion.

## Earlier BehaviorTree.CPP runtime (historical)

A separate fixture linked to the public 4.7.2 tag ticked its own tree on a loopback-only container while an installed Workbench opened the monitor through `--autoconnect`. The fixture then produced a FileLogger2 log that the Workbench opened through its replay entry point. REA returned 79 payload-bearing frames. The capture contains the definition for `EarlierRuntime` and protocol-2 `T`, `S`, and `B` replies from port 47600. Evidence `ev_f8244e31d910c30fbfc65a27d82a79cbfbe0cf533283216fba4cdd654552602b` refers to capture digest `7964190d59e77ddf0f565dd4489c4dba65235c490861722f62deaff9fe4f69eb`.

## Public workflow verification

REA 7.0.0 used `capture_process_scenario` to run a network-disabled Linux container with Qt 6.4.2 and this Workbench build. The runner invoked `bt-workbench --file greenhouse.btproj --output-svg greenhouse-delivery.svg` and observed exit code 0 and a new 91,857-byte SVG. The run used an include-only project entry and two XML files.

| Item | Identifier |
| --- | --- |
| Workbench SHA-256 | `b24ddeb41939b7e50091cf774feca10e62482c2f52794eac359a35328883cb09` |
| SVG SHA-256 | `8e56017fad702b39e8db6a3467703653d19e49fa36ed54ad402f93f77e3b2fd1` |
| REA evidence | `ev_3352abbf8a504645b0e4cabb2c7472cb7f9e7dc3f5c16447958b28e17015b5a8` |

The capture covers terminal output and a before/after snapshot of the SVG. The X11 recording and the Qt integration tests cover the interactive workflows. The recording uses a stock BehaviorTree.CPP 4.11.1 publisher and a FileLogger2 log from the same greenhouse example.

## Compatibility and scale

`btcpp4_test` exports an edited tree and loads it through a real `BehaviorTreeFactory`. Two subtree instances remap a shared blackboard value, and the final independently executed tree verifies the result and order. The test also checks that invalid XML leaves the active document intact. `workspace_test` verifies that a multi-file save changes only the relevant project file, detects concurrent disk edits and include cycles, and loads and exports a 1,232-node scene. The replay suite before the runtime cleanup covered legacy logs. It also exercises genuine FileLogger2 and SQLite logs, and a 1,024-node replay with 262,144 events.

One Qt 6.4.2 run measured about 570 ms to load and serialize the 1,232-node scene, about 700 ms to load the large replay, 32 ms for two seeks, and 40 ms to filter by node name. These measurements reflect one GCC 13 release build under an offscreen Qt session on the development host.

## Linked dependencies

Before the switch to Qt 6, REA `inspect-elf-dependencies` reported system Qt, ZeroMQ, SQLite and standard platform libraries for the Workbench. Historical records are `ev_dc2366ebfe918d3a8f120ec48ae23bad8999f9e678a5fa9fa4b66328e80433a1` (Qt 5) and `ev_1e022c5f56ce50c4ffe17dc7b2c69cb885b2c93f0c08a190f63d9bc7f7ec9e54` (Qt 6). Later install inspections are `ev_e6813900f9302066278658a5640af43060ee250704abace354fa79a2ea5cb840` and `ev_d2201949d89969d82b18cf0262094f156a8357e7c7703ecf26e39fa3101ad0c1`.

For fresh Qt 6.4.2 release builds with BehaviorTree.CPP 4.11.1 at `365b2e49`, REA ran `inspect_elf_dependencies` with `detail: summary` on each `bt-workbench` executable. `inspect_analysis_view` retrieved the full `elf-dependencies` collection `needed` from each retained record.

| Build | SHA-256 | REA evidence |
| --- | --- | --- |
| Default | `b96dbaab9d2bec878fb5e13b2da9e12bc93258b0c9da6bb4d95d80b2fd9b514e` | `ev_31d04f1b5a723faa0bdbbf63148bcd38e17607e6db3b6d9286f568ab921d86c1` |
| Monitor disabled | `2c11858191b4bef332dd46351ea7bfb991058b39721cf7db3be0736456fcd78b` | `ev_e4990ad723f954f23b465e4bb5d452be6b7b2193ecda6b83b48f08b92c9ac227` |

Both Linux x86-64 executables declare Qt 6 Widgets, SVG, GUI, XML and Core, and neither declares a Qt 5 library, Node.js or REA. Only the default build declares `libzmq.so.5`. This inspection covers direct ELF `DT_NEEDED` entries. It does not resolve transitive dependencies or observe plug-in loading. Packet, core and exported evidence files are kept outside the project source tree.

## Current-runtime-only builds

`git ls-remote` identified `365b2e499d34ba1220588188a7aa045158909b0f` as the public BehaviorTree.CPP `master` revision. That source reports 4.11.1. Its `groot2_protocol.h` defines protocol 2, `xml_parsing.cpp` writes the runtime major and minor version, and its FileLogger2 and SQLite logger sources define the accepted log schemas.

REA `inspect_elf_dependencies` with `detail: summary` inspected the rebuilt release executables. `inspect_analysis_view` retrieved the complete `elf-dependencies` collection `needed` for each one.

| Build | SHA-256 | REA evidence |
| --- | --- | --- |
| Default | `e603ad988119ee1f210ff94adf15589cf6e8de8da9cdf1df1245e90172477fcf` | `ev_077bd1fea8febbdfe3b3e7b3c0afa7c980fe56080dd68c409aa2b26e39594b9f` |
| Monitor disabled | `8972a075b4c44b56ab6b04263752463567be000ffd0ba9e9a4eec60ef3643688` | `ev_7ec569e10ea51cefb0865af7e904cb324c3ec2da03c50843eaa158888baa6aa0` |

Both executables declare Qt 6 and SQLite. The default executable also declares `libzmq.so.5`. No BehaviorTree.CPP shared library appears in either list. These static observations do not identify the revision of statically linked objects or prove wire compatibility. The CMake pin and the real-runtime CTest fixtures cover those checks.

## Runtime dummy hooks

The monitor-enabled build used public BehaviorTree.CPP 4.11.1 at `365b2e499d34ba1220588188a7aa045158909b0f` with the [Workbench patch](../../patches/behavior-tree-cpp-dummy.patch). The source checkout passed `git apply --check` and remained clean after configuration. The no-monitor build used the same revision without the patch.

`nm -C` and `readelf --debug-dump=frames` located the corresponding function names and unwind row indices in the rebuilt `monitor_test` executable. REA `inspect_elf_unwind_ranges` examined the same ELF at offsets 2564 and 3565 with a limit of one row per call. The executable SHA-256 was `3187bcfd715b6dd7c4d1bd91a9a1f99505928d99ed94e49be39a17a69c306713`.

| Function found in `.eh_frame` | REA evidence |
| --- | --- |
| `BT::ThreadedAction::executeTickImpl()` | `ev_9230f599dd45e396cbb1d9d8ed18cb22f78bdb3730f8a7168f0d6350e00ff372` |
| `BT::TreeNode::executeTick()` | `ev_3b3589744d6492c991699c22909e99762b1f262b85eadadda207621751993355` |

The ELF inspection identifies linked functions. The `nodeReplacement` and `dummyStopsRunningBranch` cases establish behavior over a real loopback publisher, including cancellation of an active threaded action, restoration and output remapping. The fixtures use cooperating actions and do not measure cancellation latency for other executors.

## Monitor session extraction

The monitor-enabled build used BehaviorTree.CPP 4.11.1 at `365b2e499d34ba1220588188a7aa045158909b0f` with the Workbench dummy patch. In the rebuilt `workbench_tests`, `nm -C` and `readelf --debug-dump=frames` located the functions moved into `MonitorSession`. The executable SHA-256 was `d7ad5cb21bb7e129ecce09ab54154fde9154ba47c96b022e8b1641f33e90b6ce`.

| Function found in `.eh_frame` | REA `inspect_elf_unwind_ranges` offset, limit | Evidence |
| --- | --- | --- |
| `MonitorSession::disconnectGracefully()` | `3534`, `1` | `ev_3268c8fad7b7abcb6e513e1c0f7a1213b8adae8e9b999d8a845042a25e9c7e46` |
| `MonitorSession::processRequest()` | `3571`, `1` | `ev_ab3eefeb90a390e1f640a23b6418bca014d01db245cd6dc4b7c2ed277dc2316f` |

The ELF evidence identifies linked functions. Tests run with `QT_QPA_PLATFORM=offscreen ./build/test/workbench_tests --gtest_filter='*Monitor*'` exercise direct session calls with a scripted loopback publisher and exercise the Qt adapter with the real publisher. Their coverage includes reply validation and command ordering on loopback.

## Project saving, replay timeline and FileLogger2

The monitor-enabled build used BehaviorTree.CPP 4.11.1 at `365b2e499d34ba1220588188a7aa045158909b0f` with the Workbench dummy patch. The public `src/loggers/bt_file_logger_v2.cpp` and `src/loggers/groot2_publisher.cpp` define the transition representation. On the verified little-endian Linux build, each record is nine bytes with a 48-bit relative timestamp in microseconds, a 16-bit runtime UID and an 8-bit node status.

`nm -C` and `readelf --debug-dump=frames` located the functions in `workbench_tests`. The executable SHA-256 was `e30c5b8ae84db48bbd05a4130f12b2c21bddd312f68f0fd2c48d48ef5ecf0e3a`.

| Function found in `.eh_frame` | REA `inspect_elf_unwind_ranges` offset, limit | Evidence |
| --- | --- | --- |
| `TreeProject::save()` | `3085`, `1` | `ev_fbc8ae3578dc86b240a195317606a00e01c324e4cf6a273406fd6be68e9359f5` |
| `Replay::Timeline::advance()` | `3280`, `1` | `ev_dc4aa5bc3235268d626e4d0ac65ceb377fc1a895bef25dfeac5d03cb4963eb00` |
| `BtLog::Transitions::visit()` | `3219`, `1` | `ev_3f48a7d9e52cc95d0376c9fafc695ecf0c5751d4026acd59e2e44d39f1c8cb84` |

REA confirms the functions are linked. The offscreen GoogleTest suites verify save rollback, deterministic playback and the shared format using real 4.11.1 logs and both real and scripted loopback publishers.
