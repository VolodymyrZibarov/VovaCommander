# VovaCommander agent instructions

## Scope

- Read `AGENTS.local.md` in the repository root when present. Its local workflow overrides take precedence over the defaults below.

- Read [README.md](README.md) for build commands and [docs/spec.md](docs/spec.md) for the current behavior and deferred work.
- Build on the current host platform only: on Linux, use the Linux Qt 6.10.3 kit; on Windows, build the Windows x64 application with MSVC and exactly Qt 6.10.3. Do not substitute one platform's build for the other's. Keep shared code portable through Qt where practical. Report each platform's verification separately.
- Use Qt Widgets and native desktop conventions. Keep the two panes independent. Apply file commands to the active pane and use the other pane as the transfer destination.
- For each new user-facing command, propose a keyboard shortcut and check it against existing bindings. When adding a binding, update the menu, F1 shortcut help, README and specification together.
- Preserve the MIT license. Check the license of any proposed dependency or imported asset before adding it.

## Workflow

For build-only requests, including "pull and build", stop after the build command finishes. Report the build result without launching the app, running tests, or performing any other verification unless the user explicitly asks for it.

1. Check Git status, recent commits, and applicable repository instructions before editing. Preserve existing user changes.
2. Implement work in substantial, independently reviewable changes. Update the spec and README in the same change when visible behavior, shortcuts, or build steps change.
3. Build with the documented kit for the current host platform and verify the behavior you changed there. The Release build recreates the portable `install` folder through CMake install. Use that copy for smoke tests and temporary fixtures for file operations. Cover failure paths relevant to the change and disclose any skipped checks.
4. Group related work into descriptive commits at task boundaries. Keep review corrections and small edits together until the user moves to another task or asks for a commit. When doing several tasks in sequence, commit verified batches as you go. Remove completed tasks from `TODO.md` instead of leaving checked entries. Keep any unfinished work or verification steps. Include TODO and documentation updates with the related work. Keep commits and tags local unless the user explicitly requests a push. This applies to all branches and releases. Use the configured remote without force-pushing or rewriting published history. If the push is rejected, diagnose it and report any unresolved blocker.

For UI changes, capture the affected Qt widget window with `QWidget::grab()` and inspect the screenshot before committing. Check the default window size and a resized window when spacing or resizing behavior changes. Save captures under `build/`.

Record what actually shipped and what was verified so the next session can resume from the repository.

## Windows tests

- Follow [Windows tests in the README](README.md#windows-tests) on an unlocked interactive desktop. Run one suite at a time and leave keyboard and mouse focus to Qt. Use the release workflow's test-only settings `QT_SCALE_FACTOR=0.8` and `QTEST_KEYEVENT_DELAY=25`.
- During development, run only tests related to the change. From `build/`, pass their names to `CommanderTests.exe` with `-o qt-tests.txt,txt`, inspect the log and check the exit code. Preserve failures before retrying and rerun the affected cases after fixes. Report intermittent failures. Reserve the full Qt suite and CTest for pre-release verification.
- Before a release, log the first full run with Qt Test's `-o qt-tests.txt,txt` from `build/` before running CTest. Check both exit codes. Preserve failing logs before retrying, isolate the failing test with the same settings and rerun the full suite after a fix. Report intermittent failures even when a retry passes.
- When a key can destroy the focused widget (such as Escape or Return during inline rename), send the key through `QTest::keyClick(window.windowHandle(), key)` so the delayed release has a live target. Wait for focus and state changes with `QTRY_VERIFY` or `QTRY_COMPARE`.
- Smoke-test the portable app visibly with only Windows system directories on PATH. Wait for the main window, check its title and close it normally. A hidden launch can leave `MainWindowHandle` at zero.

## Version increments

When the user requests a version increment, update the version in CMake, README and the product specification, build and verify it, and commit the changes. Create an annotated `v<version>` tag on the release commit. Only when the user explicitly requests a push, send `main` and that tag to GitHub together to trigger the release workflow. For example, run `git push origin main v0.3.6` for version 0.3.6.

On Linux, follow any push restrictions in `AGENTS.local.md`. When pushing is restricted, create the commit and annotated tag locally and give the user the exact command to push `main` and the new tag together. Never move an existing published tag.
