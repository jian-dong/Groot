# Behavior Tree Workbench

Behavior Tree Workbench is a C++ and Qt editor, monitor, debugger, and log viewer for BehaviorTree.CPP, developed from the open-source Groot 1 editor. The [roadmap](ROADMAP.md) tracks verified behavior and the [feature matrix](docs/feature-matrix.md) compares public capabilities. Workbench targets BehaviorTree.CPP 4.11.1 at `365b2e499d34ba1220588188a7aa045158909b0f`.

## Build and test on Linux

Use a C++17 compiler, CMake 3.20 or newer, and Qt 6. The Linux build uses Qt Widgets, XML, SVG and Concurrent, plus SQLite and ZeroMQ for monitoring. Ubuntu 24.04 provides these dependencies.

```sh
sudo apt-get install build-essential cmake git ninja-build libsqlite3-dev \
  libzmq3-dev cppzmq-dev qt6-base-dev qt6-svg-dev

git submodule update --init depend/googletest
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
QT_QPA_PLATFORM=offscreen ./build/test/workbench_tests
```

The GoogleTest executable accepts `--gtest_list_tests` and `--gtest_filter='WorkspaceTest.*'`. Set `-DBUILD_TESTING=OFF` to build just the application without initializing the GoogleTest submodule.

Set `-DGROOT_ENABLE_MONITOR=OFF` to build the editor and replay without the ZeroMQ dependency. CMake fetches the pinned BehaviorTree.CPP source by default. To use a local checkout of the pinned revision, pass `-DGROOT_BTCPP_SOURCE_DIR=/absolute/path/to/BehaviorTree.CPP`.

```sh
./build/bt-workbench --version
./build/bt-workbench --mode editor --file path/to/main.xml
cmake --install build --prefix "$PWD/install"
(cd build && cpack -G TGZ)
```

## Using the application

- **Editor.** Open an XML tree or a `.btproj` with relative `<include>` paths. Each source file declares `BTCPP_format="4"` on its `<root>` element. **Ctrl+S** saves the active tree's source file and **Ctrl+Shift+S** saves the entire project. Select a source in **Project Files** to edit its includes. Use **File → Create Project** to create a manifest and **Move to File** on a tree tab to reorganize it. **View** contains node search, XML preview and a second canvas. **Ctrl+H** lists shortcuts. **Save Image** exports SVG, PNG or JPEG. Add `--output-svg output.svg` to export the primary tree from the command line.
- **Monitor.** Connect to a running `BT::Groot2Publisher`, inspect Blackboard values, apply debugger hooks and record transitions. The Workbench runtime patch enables dummy nodes, including threaded actions. [Monitor and dummy setup](docs/monitor.md)
- **Replay.** Open a FileLogger2 `.btlog` or a SQLite recording using the current logger schema. Seek or zoom through its timeline, filter transitions, export matching rows to JSON, and inspect time spent in `RUNNING` and per-status counts. A log path on the command line opens Replay mode. [Replay and profiling guide](docs/replay.md)

The release archive includes the executable, desktop entry, icon, documentation and license notices. Install the matching Qt 6, SQLite and ZeroMQ system libraries before running the extracted `bin/bt-workbench`. A monitor-disabled build needs Qt 6 and SQLite.

See the [verification record](docs/verification.md), [architecture](ARCHITECTURE.md), [Groot 1 baseline](docs/research/01-baseline.md), [runtime and regression evidence](docs/research/02-runtime-and-regressions.md) and [third-party notices](THIRD_PARTY_NOTICES.md) for implementation and verification details.

## License and acknowledgment

The project inherits the [Groot MIT license](LICENSE). The original Groot project was developed by Davide Faconti at Eurecat as part of [MOOD2Be](https://eurecat.org/es/portfolio-items/mood2be/). MOOD2Be was selected in the RobMoSys first open call and received funding from the European Union's Horizon 2020 Research and Innovation Programme.
