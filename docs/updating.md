# Move to the Python edition

The final native release checks the stable releases of [Umeko Desktop](https://github.com/umeiko/umeko-desktop/releases). Older native builds must install this transition release once to receive the new update destination. In **Settings → About**, download the update for your operating system and CPU. When the Python project has no matching archive, the settings page links to its releases.

After downloading, choose **安装新版本 → 停止并安装**. Umeko saves state and stops its agents once the detached installer reports that it is ready. The installer verifies SHA-256 again, validates the operating system, architecture and packaged runtime, copies the profile data, and replaces the portable program directory. Close a running Python edition first so the installer can lock its profile. The original native profile stays on disk, and the previous program directory is available as `<installation>.previous-<id>` for rollback.

The installer transfers Pi transcripts, historical DSH conversations, project entries, provider and model configuration, and compatible appearance and agent settings. It merges into the active Python data location, including an existing relocated profile. Existing Python settings and credentials take precedence. Enter the native edition's provider keys again in the Python edition. Working files remain at their existing paths. Launch the new executable from the installer and update shortcuts to the former native executable if needed.

## Architecture and packaging

The detached Qt host uses the Python edition's installer UI and shared Node engine. Windows uses the bundled Python process helper when available and falls back to a native process-handle check. The original desktop exits only after the helper is ready and the install handoff is committed. The installer preserves the existing program on cancellation, a failed migration, or a failed replacement.

The target package contains `Umeko/` on Windows and Linux, and `Umeko.app` on macOS. Both the updater and the profile migration modules must be in the native transition package. The updater requires a writable portable installation and enough space for the downloaded archive, copied installer, staging directory and program backup. Source checkouts can check or download an update through the UI and update the source through Git.

## Verification

Run `node --test tests/update-engine.test.mjs` in either repository. It covers archive selection, streamed download verification, checksum sidecars, ZIP/TAR installation, symlink preservation, unsafe paths, changed packages, wrong versions, missing runtime files, failed replacement rollback, helper isolation and cancelled/uncommitted handoffs.

Native: build with CMake and run `ctest --test-dir build --output-on-failure`; `native_update` runs the real installer QML with successful and rejected packages. Python: run `python -m unittest discover -s tests -p 'test_*.py'`, `python tests/about_ui_smoke.py` and `python tests/installer_ui_smoke.py`. Use the project environment and an isolated/offscreen desktop as described in the build guide. Cross-platform CI runs the engine and installer UI tests; each OS still needs a real packaged-app update check for its filesystem permissions, process locks and unsigned-app launch behavior.

## System tray

Closing the main window hides it in the system tray; agents, providers and the API proxy continue running. A Yanami avatar remains in the notification area, and a desktop notification explains that the app is still running. Click the avatar, click the notification, or choose **打开 Umeko** from its right-click menu to restore the window. Choose **退出** from that menu to stop agents, save state and exit. Explicit updater and operating-system quit requests still exit normally. The standalone installer has no tray behavior. On desktops without a system tray the close button minimizes to the taskbar so the running app remains accessible.
