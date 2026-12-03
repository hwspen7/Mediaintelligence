# Desktop application

The desktop target uses the shared source manifest `sources.cmake` in both production and standalone UI builds.

- `shell`: window composition, navigation and command ribbon.
- `components`: title bar, icons and chart rendering.
- `views`: page construction, settings and overview presentation.
- `services`: task execution, review queries and operation bindings.
- `theme`: embedded Qt stylesheet.
- `tests`: desktop self-test with named failure checkpoints.

The first decomposition retains the `Window` coordinator and the original native command and transaction contracts. Service translation units are not yet independent controller classes. No native algorithms or transaction approval rules are changed.

Run `desktop_smoke` and `desktop_review_self_test` through CTest. To retain the self-test result on Windows, set `MEDIA_DESKTOP_TEST_REPORT` to an absolute writable file path before invoking the test. A failed assertion reports its source location and checkpoint name.

Windows developer builds deploy the selected Qt SDK automatically beside the executable, with plugins under `qt-plugins` and an application-local `qt.conf`. The smoke test opens an in-memory SQLite database and executes a real query. The standalone UI workflow runs without adding the Qt SDK to PATH. The developer machine still requires the appropriate MSVC runtime; installer packaging is a separate release task.
