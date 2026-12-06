# Third-party notices

The Workbench source inherits the MIT license of Groot. The attribution and full upstream grant from the Groot README are in [LICENSE](LICENSE). Dependencies and inherited assets retain their own notices.

The Workbench's Groot2 feature comparison uses the vendor's public documentation. Editor, debugger and replay additions are implemented in the Workbench on the existing Qt editor and public BehaviorTree.CPP interfaces.

| Component | Role | License or notice |
| --- | --- | --- |
| Groot 1, checkout `70973d0` | Original editor, controls, resources and fixtures | MIT, Copyright 2018–2019 FUNDACIO EURECAT. The upstream README and ROS package metadata at `70973d0` record the original license. The historical `bt_editor/package.xml.disabled` belongs to an older package and is outside the release archive. |
| QtNodeEditor | Vendored, compiled into the application | BSD 3-Clause. Copyright 2017 Dmitry Pinaev. See `QtNodeEditor/LICENSE` in the source or `licenses/QtNodeEditor-BSD-3-Clause.txt` in the archive. |
| BehaviorTree.CPP 4.11.1, commit `365b2e499d34ba1220588188a7aa045158909b0f` | Node manifests, XML, and log/runtime interfaces. Monitoring builds apply a Workbench patch for dummy execution. | MIT. See the [upstream license](https://github.com/BehaviorTree/BehaviorTree.CPP/blob/365b2e499d34ba1220588188a7aa045158909b0f/LICENSE). The release archive includes the patch under `patches/`. |
| BehaviorTree.CPP bundled dependencies | Headers and static objects selected by the CMake configuration | TinyXML2 (zlib), minitrace (MIT), minicoro (MIT or Unlicense), FlatBuffers (Apache-2.0), nlohmann/json and magic_enum (MIT), plus any-lite and expected-lite (BSL-1.0). The pinned checkout retains associated notices. The release archive includes [the FlatBuffers Apache-2.0 license](licenses/FlatBuffers-Apache-2.0.txt). |
| Qt 6 | Dynamically linked system libraries | Qt Base and Qt SVG have component-specific licensing. Use the notices supplied with the exact system packages or SDK. Qt shared libraries are installed separately for the documented Linux build. |
| GoogleTest 1.18.0, submodule `063de7e9578f82b369302001269680b4b1553359` | Test runner and assertions in `workbench_tests` | BSD 3-Clause. See the [submodule license](https://github.com/google/googletest/blob/063de7e9578f82b369302001269680b4b1553359/LICENSE). |
| cppzmq and libzmq | C++ headers and dynamically linked ZeroMQ library | MIT for cppzmq and MPL-2.0 for the verified libzmq 4.3.5 package. See the `cppzmq-dev` and `libzmq3-dev` distribution notices. |
| SQLite | Dynamically linked system library for log databases | SQLite core is public domain. System package notices cover distribution packaging separately. |
| REA | Development and verification tool | Installed separately. Neither packaged nor linked by the Workbench. |

The CMake installer includes this notice and the dependency license files under `licenses/`. Qt 6, libzmq and SQLite are system shared libraries. A build with a different dependency checkout should include notices for the versions it uses.

## Contributed headers with MIT licensing

- nlohmann/json. Copyright 2013–2023 Niels Lohmann. Bundled preprocessor portability code copyright 2016–2021 Evan Nemerson. Floating-point conversion code includes work copyright 2009 Florian Loitsch. The JSON source also credits Bjoern Hoehrmann for its UTF-8 DFA.
- magic_enum. Copyright 2019–2024 Daniil Goncharov.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the “Software”), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
