# VovaCommander TODO

## Work we can implement on Linux

### Network shares

- [ ] When a pane first opens a shared folder successfully, add a server button alongside the drives in both panes. For example, opening `\\uranus.fp.local\share\folder` adds `\\uranus.fp.local`. Reuse one button across shares on the same server. Clicking it should show the server's shares in that pane and leave the other pane unchanged.
- [ ] Discover connected shares at startup and update the drive bar as connections change. Merge discovered servers with first-visit buttons. Keep first-visit shortcuts working even when the OS cannot list a connection.
  - On Linux, check `/proc/self/mountinfo` for network mounts and investigate GIO volume monitoring for desktop mounts and unmounts.
- [ ] Show the free space available to the current user on each pane's open share in the existing path row. Include total capacity when reported. Query the specific share, since shares on one server can have different limits.
  - Refresh in the background. Clear stale values when switching shares or losing a connection. Distinguish unavailable space information from zero bytes free.
  - Verify Linux network mounts, including two panes browsing different shares on the same server.

### File operations

- [ ] Stream ZIP entries directly to the destination folder. Avoid a second copy and the need for enough space in the temporary directory for all uncompressed files (for example, on C: when extracting to another drive).
  - Let F2 queue the entire operation before extraction begins. Support cancellation during extraction and remove incomplete output without damaging existing files.
  - Count all selected files, including those inside selected folders, and calculate their total uncompressed size. Use the regular copy dialog to show current-file and overall progress, files completed and bytes extracted against their totals, and speed in MB/s.

## Linux and shared desktop checks

- [ ] On a real two-volume SD card, verify both drive bars and Alt+F1/Alt+F2 show root and both volumes without Snap mounts. Unmount one via its context menu. It should remain visible but disabled while the other stays accessible. Check remount, busy errors and removal.

- [ ] Verify the cursor follows renamed files and folders across sort changes and stays on the same screen row when possible. Check name conflicts and cancellation. Verify Ctrl+Enter insertion and Delete versus F8 in both panes. Verify Shift+Delete separately and check editing focus.
- [ ] On Linux check marked file drags to a native file manager, cancellation, internal copies and moves, and incoming drops. Repeat clipboard and drag checks on Wayland. Record desktop, session and target applications if problems persist.
- [ ] Check mount navigation, default applications, F9 terminal launch and trash behavior across Linux desktops and distributions.

## Windows implementation and tests

- [ ] Detect active SMB connections with or without mapped drive letters. Compare results with `Get-SmbConnection`. Verify server buttons and per-share free space on UNC paths and mapped drives, including two panes on different shares of one server.
- [ ] Profile denied entries during delete planning and Space folder measurements on NTFS and a slow share. Keep scans responsive with cancellable background work or a shorter timeout. Test mixed readable and denied trees, partial totals, cancellation and safe deletion. Determine which call stalls before choosing a timeout.
- [ ] Identify the exact Windows attribute on representative Cortex XDR files. Add an optional skip setting once confirmed. Test enabled and disabled behavior, normal hidden/system files, scan totals and skipped entries. Confirm which operations should honor it.

### Windows desktop acceptance

- [ ] On Windows x64 build Release with MSVC and Qt 6.10.3, run CTest and use install/VovaCommander.exe with disposable fixtures.
- [ ] Check `.` opens the active folder in Explorer from either pane, including a mapped drive. Verify that launch failure leaves the command editable and that dot-prefixed commands still run.
- [ ] Exchange clipboard files with Explorer both ways and drag files to Explorer and an editor. Check cancellation and source retention.
