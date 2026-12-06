# Monitor and debug a live tree

Keep a BehaviorTree.CPP publisher alive while your application ticks the tree. For example, with BehaviorTree.CPP 4.11.1 and `BTCPP_GROOT_INTERFACE` enabled, create a publisher with a loopback listener.

```cpp
#include <behaviortree_cpp/loggers/groot2_publisher.h>

BT::Groot2Publisher publisher(tree, 1667, "127.0.0.1");
// Tick the tree in the executor while the publisher is alive.
```

In Workbench choose **Monitor**, enter the host and server port, then choose **Connect**. Workbench uses the server port for requests and the following port for notifications. Status changes appear on the canvas as the executor ticks. The **History** tab shows the latest 200 changes observed in status polls. Select a row to locate its node. Use recording when you need the execution transition log. Each runtime subtree instance has a separate tab, even when several instances share a definition.

Select **Blackboard**, then pick an instance to see its exported values. Expand arrays to see entries by index and expand objects to see their fields. Publishers that expose an external global Blackboard display it under **ROOT**. Custom C++ types need a JSON converter in the executor to appear.

Use **Debug** to find the runtime node by name, tree, or UID. A pre-tick breakpoint pauses before the node runs. A post-tick breakpoint pauses after it runs. Select **Continue** to run the pre-tick node or keep the post-tick result. Select **Success** or **Failure** to supply that result immediately. Clear **Zoom to breakpoint on hit** to keep the canvas view in place when a breakpoint pauses. Workbench remembers this preference.

Use **Replace result** to return a selected status on each hit. A pre-tick replacement skips the original tick on nodes that execute the publisher's callbacks, including synchronous and stateful actions, conditions, control nodes, decorators, and subtree nodes in the reference runtime. The stock `BT::ThreadedAction` implementation at `365b2e49` bypasses these debugger callbacks. Choose **Remove after one hit** for a one-time hook. [BehaviorTree.CPP callback implementation](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/tree_node.cpp) · [Threaded action implementation](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/src/action_node.cpp)

Use **Save hooks…** to export the current executor's breakpoints and replacement hooks to a `.bthooks` file. After connecting to an executor with the same tree structure, choose **Load hooks…** to apply that file. Workbench resolves saved node locations to the connected executor's UIDs. It checks the complete configuration before applying it and rejects a different tree, invalid hook phases, and conflicting changes to paused or externally installed hooks.

Choose **Start recording…**, select a destination, and leave the executor running while Workbench collects transitions. Choose **Stop recording** to finish the `.btlog` file, then open it in [Replay](replay.md). Disconnect through Workbench or close its window to finish an active recording and remove hooks installed by the current connection. If the connection drops, Workbench saves the batches it already received. The publisher has a heartbeat timeout for debugger hooks when contact is lost.

Monitor uses the protocol and capabilities of the pinned BehaviorTree.CPP 4.11.1 source. The publisher reports the protocol ID and the `BTCPP_version` attribute. The Workbench expects the current protocol and version `4.11` because the publisher reports only the major and minor version.

```sh
bt-workbench --mode monitor --address localhost --server_port 1667 --autoconnect
```

The publisher accepts debugging commands from clients that can reach its port. Use a listener and network appropriate for the executor you are testing.
