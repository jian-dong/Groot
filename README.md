# Behavior Tree Workbench

Behavior Tree Workbench is a C++ and Qt editor, monitor, debugger, and log viewer for BehaviorTree.CPP, developed from the open-source Groot 1 editor. The [roadmap](ROADMAP.md) tracks verified behavior and the [feature matrix](docs/feature-matrix.md) compares public capabilities. The current reference runtime is BehaviorTree.CPP 4.11.1.

## Build and test on Linux

Use a C++17 compiler and CMake 3.20 or newer. The Linux build uses Qt Widgets, XML and SVG, SQLite, and ZeroMQ for monitoring. Ubuntu 24.04 provides the dependencies for either Qt configuration.

```sh
sudo apt-get install build-essential cmake ninja-build libsqlite3-dev \
  libzmq3-dev cppzmq-dev qtbase5-dev libqt5svg5-dev

git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGROOT_QT_MAJOR=5
cmake --build build --parallel 4
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

For Qt 6, install `qt6-base-dev` and `qt6-svg-dev` and use `-DGROOT_QT_MAJOR=6` with a separate build directory. Set `-DGROOT_ENABLE_MONITOR=OFF` to build the editor and replay without the ZeroMQ dependency. CMake fetches the pinned BehaviorTree.CPP source by default. For an existing checkout, pass `-DGROOT_BTCPP_SOURCE_DIR=/absolute/path/to/BehaviorTree.CPP`.

```sh
./build/bt-workbench --version
./build/bt-workbench --mode editor --file path/to/main.xml
cmake --install build --prefix "$PWD/install"
(cd build && cpack -G TGZ)
```

## Using the application

- **Editor.** Open an XML tree or a `.btproj` with relative `<include>` paths. Save writes edited trees to their project files. Use **File → Create Project** to create a manifest and **Move to File** on a tree tab to reorganize it. **View** contains node search, XML preview and a second canvas. New diagrams use BehaviorTree.CPP 4 format. Existing legacy diagrams keep their format. Add `--output-svg output.svg` to export the primary tree from the command line.
- **Monitor.** Connect to a running `BT::Groot2Publisher`, inspect Blackboard values, apply debugger hooks and record transitions. Legacy publishers use the v3 protocol selector. [Monitor setup and version support](docs/monitor.md)
- **Replay.** Open a `.btlog`, SQLite recording or historical `.fbl`. Seek through its timeline, filter transitions, and inspect time spent in `RUNNING` and per-status counts. A log path on the command line opens Replay mode. [Replay and profiling guide](docs/replay.md)

The release archive includes the executable, desktop entry, icon, documentation and license notices. Install the matching Qt, SQLite and ZeroMQ system libraries before running the extracted `bin/bt-workbench`. A monitor-disabled build needs Qt and SQLite.

See the [verification record](docs/verification.md), [architecture](ARCHITECTURE.md), [Groot 1 baseline](docs/research/01-baseline.md), [runtime and regression evidence](docs/research/02-runtime-and-regressions.md) and [third-party notices](THIRD_PARTY_NOTICES.md) for implementation and verification details.

## License and acknowledgment

The project inherits the [Groot MIT license](LICENSE). The original Groot project was developed by Davide Faconti at Eurecat as part of [MOOD2Be](https://eurecat.org/es/portfolio-items/mood2be/). MOOD2Be was selected in the RobMoSys first open call and received funding from the European Union's Horizon 2020 Research and Innovation Programme.
