# Test Fixtures

- `test_sans.ttf`: Unmodified copy of upstream **Liberation Sans Regular Version 2.00.3** (SHA-256 `76873290c85776efc7250836d3b5609ea198dcbd55e315691b785eec687c58fa`; **SIL Open Font License 1.1**, see [OFL-1.1.txt](OFL-1.1.txt)). Only the filename differs; internal OpenType `name` table entries are unmodified.
- Used strictly by automated headless test suites (`ctest`) and optional development/size probe executables (`nuski_minimal`, `bench_wayland_spike`). Never linked into `Nuski::*` libraries, never installed by `cmake --install`, and excluded from the Nuski Commercial License grant. Any downstream redistribution requires independent compliance with SIL OFL 1.1.
