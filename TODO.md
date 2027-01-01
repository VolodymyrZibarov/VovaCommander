# VovaCommander TODO

## Work we can implement on Linux

### Network shares

- [ ] On Linux, check Connect to server against a real Windows PC and a NAS, including a domain login, a guest share and a server that goes offline while a share is open. Check a share mounted through `cifs`.
- [ ] On Windows, add File > Connect to server and a button for each server with a connected share. Linux already has both.

## Linux and shared desktop checks

- [ ] On a real two-volume SD card, verify both drive bars and Alt+F1/Alt+F2 show root and both volumes without Snap mounts. Unmount one via its context menu. It should remain visible and clickable for remounting while the other stays accessible. Check remount, busy errors and removal.
- [ ] Verify the cursor follows renamed files and folders across sort changes and stays on the same screen row when possible. Check name conflicts and cancellation. Verify Ctrl+Enter insertion and Delete versus F8 in both panes. Verify Shift+Delete separately and check editing focus.
- [ ] On Linux check marked file drags to a native file manager, cancellation, internal copies and moves, and incoming drops. Repeat clipboard and drag checks on Wayland. Record desktop, session and target applications if problems persist.
- [ ] Check mount navigation, default applications, F9 terminal launch and trash behavior across Linux desktops and distributions.

## Windows implementation and tests

- [ ] Detect active SMB connections with or without mapped drive letters. Compare results with `Get-SmbConnection`. Verify server buttons and per-share free space on UNC paths and mapped drives, including two panes on different shares of one server.

### Windows desktop acceptance

- [ ] Verify that a failed Explorer launch leaves the command editable.
- [ ] Exchange clipboard files with Explorer both ways and drag files to Explorer and an editor. Check cancellation and source retention.
