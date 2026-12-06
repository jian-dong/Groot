# Replay and profile an execution

Open **Replay** mode and choose **Load Log**. Workbench can read binary `.btlog` files from BehaviorTree.CPP 4 and its live monitor, SQLite `.btdb` and `.db3` recordings, and Groot 1 `.fbl` logs. For a database with multiple recordings, select a session by its ID and date. Workbench opens the database read-only.

The table lists recorded status changes. Select a row to show its state on the canvas and open the tab for that node's subtree instance. Use the slider or transition number to seek. You can play and pause the recording at speeds from 0.25× through 8×.

Enter part of a node name or registration ID and set **From** and **Through** to filter rows. The endpoints are inclusive. Time is relative to recording start for `.btlog` and to the first recorded transition for SQLite and `.fbl`. Playback uses the complete recorded state while the table and **Node profile** show the filtered results.

**Node profile** reports how long each matching node spent in RUNNING during the selected interval and how many times it entered each recorded status. Running intervals are clipped to the selected time range and to the final logged event. The tree instance and UID distinguish nodes with identical names. A SQLite transition can have an annotation from the executor, which appears when you hover over its node name.

## Record from a BehaviorTree.CPP 4 executor

Instantiate a logger after creating the tree and keep it alive while the executor ticks the tree.

```cpp
#include <behaviortree_cpp/loggers/bt_file_logger_v2.h>

BT::FileLogger2 recording(tree, "execution.btlog");
tree.tickWhileRunning();
```

For SQLite, enable `BTCPP_SQLITE_LOGGING` when building the executor and use `BT::SqliteLogger` from `behaviortree_cpp/loggers/bt_sqlite_logger.h`. Its third constructor argument appends a new session when it is `true`.

The `replay_test` suite exercises both BehaviorTree.CPP 4.11.1 loggers, the legacy fixture, subtree navigation, variable-speed playback, filtering, and running-time statistics. A separate compatibility check built both loggers from BehaviorTree.CPP 4.3.8 and recovered all 13 transitions across two instances of the same subtree from each format.
