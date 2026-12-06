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

## Earlier BehaviorTree.CPP runtime

A separate fixture linked to the public 4.7.2 tag ticked its own tree on a loopback-only container while an installed Workbench opened the monitor through `--autoconnect`. The fixture then produced a FileLogger2 log that the Workbench opened through its replay entry point. REA returned 79 payload-bearing frames. The capture contains the definition for `EarlierRuntime` and protocol-2 `T`, `S`, and `B` replies from port 47600. Evidence `ev_f8244e31d910c30fbfc65a27d82a79cbfbe0cf533283216fba4cdd654552602b` refers to capture digest `7964190d59e77ddf0f565dd4489c4dba65235c490861722f62deaff9fe4f69eb`.

## Compatibility and scale

`btcpp4_test` exports an edited tree and loads it through a real `BehaviorTreeFactory`. Two subtree instances remap a shared blackboard value, and the final independently executed tree verifies the result and order. The test also checks that invalid XML leaves the active document intact. `workspace_test` verifies that a multi-file save changes only the relevant project file, detects concurrent disk edits and include cycles, and loads and exports a 1,232-node scene. `replay_test` covers legacy logs, genuine FileLogger2 and SQLite logs, and a 1,024-node replay with 262,144 events.

One Qt 6.4.2 run measured about 570 ms to load and serialize the 1,232-node scene, about 700 ms to load the large replay, 32 ms for two seeks, and 40 ms to filter by node name. These measurements reflect one GCC 13 release build under an offscreen Qt session on the development host.

## Linked dependencies

REA `inspect-elf-dependencies` on the Qt 5 and Qt 6 Workbench binaries reported system Qt, ZeroMQ, SQLite and standard platform libraries. The application executable has no Node.js or REA dependency. Evidence records are `ev_dc2366ebfe918d3a8f120ec48ae23bad8999f9e678a5fa9fa4b66328e80433a1` (Qt 5) and `ev_1e022c5f56ce50c4ffe17dc7b2c69cb885b2c93f0c08a190f63d9bc7f7ec9e54` (Qt 6). Later install inspection found the expected ZeroMQ dependency on the monitored build, and the monitor-disabled build had no ZeroMQ `DT_NEEDED` entry. Records `ev_e6813900f9302066278658a5640af43060ee250704abace354fa79a2ea5cb840` and `ev_d2201949d89969d82b18cf0262094f156a8357e7c7703ecf26e39fa3101ad0c1` identify the inspected builds. Packet, core and raw evidence files are kept outside the project source tree.
