# VovaCommander TODO

## Implementation and regression tests

Use disposable folders, run the Qt suite and inspect widget captures for each UI change.

- [ ] Handle a standalone `.` in the command line with the desktop folder opener. Check the active directory, paths with spaces, launch failure and ordinary dot-prefixed commands.
- [ ] Repair Linux Ctrl+C and Ctrl+V file exchange. Test local URI lists in both directions, multiple files, Unicode, spaces, unsupported URLs and text editing.
- [ ] Preserve cursor position through inline rename. Test files and folders across sort changes, cancellation and name conflicts. Clarify whether to follow the item or the row.
- [ ] Insert the current basename with extension into the command field on Ctrl+Enter. Test both Enter keys, existing text, spaces, marks and parent rows. Confirm quoting preference.
- [ ] Repair outgoing file drags to external apps. Check single and marked files, URI encoding, cancellation, internal drops and incoming drops.
- [ ] Route plain Delete through F8. Test confirmation, cancellation, Shift+Delete and text editing.

## Windows implementation and tests

- [ ] Profile denied entries during delete planning and Space folder measurements on NTFS and a slow share. Keep scans responsive with cancellable background work or a shorter timeout. Test mixed readable and denied trees, partial totals, cancellation and safe deletion. Determine which call stalls before choosing a timeout.
- [ ] Identify the exact Windows attribute on representative Cortex XDR files. Add an optional skip setting once confirmed. Test enabled and disabled behavior, normal hidden/system files, scan totals and skipped entries. Confirm which operations should honor it.

## Desktop acceptance

- [ ] On Windows x64 build Release with MSVC and Qt 6.10.3, run CTest and use install/VovaCommander.exe with disposable fixtures.
- [ ] Check `.` opens the active folder in Explorer from either pane, including a mapped drive.
- [ ] Exchange clipboard files with Explorer both ways and drag files to Explorer and an editor. Check cancellation and source retention.
- [ ] Verify rename cursor behavior, Ctrl+Enter insertion and Delete versus F8 in both panes. Verify Shift+Delete separately and check editing focus.
- [ ] On Linux verify clipboard exchange and outbound drag with a native file manager and editor. Record desktop, session and target applications if problems persist.
