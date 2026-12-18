# VovaCommander TODO

## Command line

- [ ] Pressing Ctrl+Down in the command line should highlight the first autocomplete suggestion immediately, without requiring an extra Down press or running the command.

## Drive bar and network shares

- [ ] When a pane first opens a shared folder successfully, add a server button alongside the drives in both panes. For example, opening `\\uranus.fp.local\share\folder` adds `\\uranus.fp.local`. Reuse one button across shares on the same server. Clicking it should show the server's shares in that pane and leave the other pane unchanged.
- [ ] Discover connected shares at startup and update the drive bar as connections change. Merge discovered servers with first-visit buttons. Keep first-visit shortcuts working even when the OS cannot list a connection.
  - On Windows, detect active SMB connections with or without mapped drive letters. Compare results with `Get-SmbConnection`.
  - On Linux, check `/proc/self/mountinfo` for network mounts and investigate GIO volume monitoring for desktop mounts and unmounts.
- [ ] Show the free space available to the current user on each pane's open share in the existing path row. Include total capacity when reported. Query the specific share, since shares on one server can have different limits.
  - Refresh in the background. Clear stale values when switching shares or losing a connection. Distinguish unavailable space information from zero bytes free.
  - Verify Windows UNC paths, mapped drives and Linux network mounts, including two panes browsing different shares on the same server.

## File operations

- [ ] Stream ZIP entries directly to the destination folder. Eliminate the full extraction to `%TEMP%` and the second copy, so extracting to another drive does not require the full uncompressed size on C:.
  - Let F2 queue the entire operation before extraction begins. Support cancellation during extraction and remove incomplete output without damaging existing files.
  - Count all selected files, including those inside selected folders, and calculate their total uncompressed size. Use the regular copy dialog to show current-file and overall progress, files completed and bytes extracted against their totals, and speed in MB/s.

## Windows implementation and tests

- [ ] Profile denied entries during delete planning and Space folder measurements on NTFS and a slow share. Keep scans responsive with cancellable background work or a shorter timeout. Test mixed readable and denied trees, partial totals, cancellation and safe deletion. Determine which call stalls before choosing a timeout.
- [ ] Identify the exact Windows attribute on representative Cortex XDR files. Add an optional skip setting once confirmed. Test enabled and disabled behavior, normal hidden/system files, scan totals and skipped entries. Confirm which operations should honor it.

## Desktop acceptance

- [ ] On Windows x64 build Release with MSVC and Qt 6.10.3, run CTest and use install/VovaCommander.exe with disposable fixtures.
- [ ] Check `.` opens the active folder in Explorer from either pane, including a mapped drive. Verify that launch failure leaves the command editable and that dot-prefixed commands still run.
- [ ] Exchange clipboard files with Explorer both ways and drag files to Explorer and an editor. Check cancellation and source retention.
- [ ] Verify the cursor follows renamed files and folders across sort changes and stays on the same screen row when possible. Check name conflicts and cancellation. Verify Ctrl+Enter insertion and Delete versus F8 in both panes. Verify Shift+Delete separately and check editing focus.
- [ ] On Linux check marked file drags to a native file manager, cancellation, internal copies and moves, and incoming drops. Repeat clipboard and drag checks on Wayland. Record desktop, session and target applications if problems persist.
