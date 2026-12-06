# Behavior Tree Workbench development

- Work from the public BehaviorTree.CPP source for XML, publisher protocol and log formats. Record the runtime version used for verification.
- Keep the existing Qt scene and editor unless a tested change requires replacement. Keep tree ordering, subtree remappings and runtime UID mapping covered by tests.
- Keep editor data, runtime transport, replay decoding and widgets in their respective modules. Monitor mode is read-only until the user explicitly chooses an execution-control operation.
- After changing behavior, build with CMake and run `QT_QPA_PLATFORM=offscreen ./build/test/workbench_tests`. Include an actual BehaviorTree.CPP runtime in compatibility tests. Use loopback publishers for debugger tests.
- Use REA to investigate relevant open-source binaries and retained evidence. Record the commands, identity, findings and limits in `docs/research/`. The application must run without REA.
- Use only public documentation to compare Groot2 capabilities. Keep proprietary packages, extracted artifacts and runtime captures outside source control. Preserve license notices and never publish on the user's behalf without explicit approval.
- Update `ROADMAP.md`, `ARCHITECTURE.md`, `docs/feature-matrix.md` and `THIRD_PARTY_NOTICES.md` when work changes their claims.
