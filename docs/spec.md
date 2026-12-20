# VovaCommander product specification

## Windows v0.4.2

### Distribution

GitHub Releases provide an unsigned portable Windows x64 ZIP. Extract the entire archive and run VovaCommander.exe. The release includes Qt plugins, Microsoft runtime DLLs and license notices. Optional graphics fallback libraries and a local copy of Windows ICU are excluded. Matching Qt source archives and SHA-256 checksums are separate release assets.

The release workflow builds a version tag with MSVC and Qt 6.10.3. Publication requires passing CTest, a matching CMake version, verified Qt sources, a successful launch and shutdown from the extracted ZIP with a system-only PATH, and native ZIP tests against the packaged runtime. A separate job checks hashes and the tag commit before creating the release.

VovaCommander is a keyboard-oriented desktop file manager. Two side-by-side panes let the user browse a source and destination at the same time. Each pane restores its last opened folder at startup and uses the home directory on first launch. Clicking a pane or pressing Tab or Shift+Tab changes the active pane. Its entire path row, including available and total space, has the application icon’s orange background (`#C5590B`), white text and the same font weight as the inactive pane. The path row uses the same one-pixel frame as the file list. The application palette uses the icon orange for text selection and accents, and focused framed line edits use the same exact orange border. While the path is being edited, the borderless text field uses the theme’s normal background and text, with icon-orange selection matching inline rename and the create-file dialog. The capacity label alone retains its orange background. Moving focus away returns to the path label and discards unsubmitted edits. File and folder list items use demi-bold text. The main window uses compact margins and a 3-pixel draggable divider between panes.

### ZIP archives

The same C++ reader and pane navigation are enabled on all platforms. Qt provides seekable file I/O and background execution. Statically linked miniz 3.1.2 reads the central directory and streams stored and deflated files. F5 snapshots the archive path, current prefix and member metadata so a queued job can run after the pane leaves the ZIP. The worker counts selected files recursively and includes implicit and empty folders. It opens the archive once, checks each file by index, name, size and CRC, and streams blocks directly to the destination file. The normal copy conflict rules apply. An extraction error removes the incomplete output.

Press Enter or double-click a ZIP to browse it in the current pane. The reader checks that the archive is seekable and reads the directory without unpacking the files. Enter opens a subfolder. To open a file, extract it with F5 first. Backspace or the parent row goes up one level. Escape leaves the archive. Startup always restores the containing filesystem folder.

F5 extracts selected files and folders directly on the destination drive. Press F2 in the destination prompt to queue the job before extraction starts. The copy dialog shows current-file and overall progress, file counts, uncompressed bytes and speed in MB/s. Cancel removes the unfinished file and keeps completed files and folders.

Opening or editing an archived file, Ctrl+C and Ctrl+V show a reminder to use F5. Browsing never extracts files into temporary storage. ZIP panes are read-only. Creating, renaming, deleting, moving and pasting into them are disabled. Unsafe paths are skipped. Encrypted or unsupported compression methods may prevent extraction.

### Search results

Alt+F7 shows filename and folder path in separate columns. A plain filename fragment such as `zip` matches anywhere in the filename, ignoring case. Explicit wildcard patterns such as `*.zip` still match the whole filename. Name, size and date searches show the number of files checked in a single pass. Text searches count candidates that match the other filters and show processed / total while reading them. **Files to listbox** opens the results in the active pane. The full path follows the cursor below the selection totals. Mark files and copy with F5 or Ctrl+C. Enter opens the containing folder and selects the file. Escape or Backspace restores the previous folder and its marks.

### Compare files

Mark two to five UTF-8 text files in the active pane and choose **Commands > Compare files**. Each column shows one file with its original line numbers. Scroll all columns together or use **Previous** and **Next** to step through changed lines. A shaded cell without a number marks a missing line. Drag a column boundary to adjust its width or hover over a line to see its full text.

Comparison is read-only. LF and CRLF are equivalent, but a missing final newline is shown. Each file can contain up to 100,000 lines and 8 MiB. Very different inputs may exceed the alignment limit.

### Multi-rename

Choose **Commands > Multi-rename** or Ctrl+M for the selection. Preview name and extension patterns using [N] for the name, [N1-3] for a character range, [E] for the extension and [C] for a padded counter with adjustable start and step. Literal find and replace and case conversion apply to the resulting names. Duplicate and occupied names are protected. Swaps use temporary names and a failed or canceled batch attempts to restore the originals.

### Transfer selection and deletion

Ctrl+C followed by Ctrl+V in the same folder creates a numbered copy, such as `report (2).txt`, using the next available number. In a different folder, a matching filename opens the standard overwrite dialog with options to rename the incoming or existing file.

On Windows, when a move is blocked by a read-only file, choose **Move**, **Move all**, **Skip** or **Skip all**. The choice applies only to read-only conflicts in this operation. A moved read-only file keeps its flag. A successful direct rename needs no extra prompt.

After a copy, move, move to trash or permanent deletion, one scrollable dialog lists all skipped items and failures. Each line starts with the reason followed by the full source path. Both **Skip** and **Skip all** are included. Overwrite conflicts, read-only conflicts and errors have independent **Skip all** choices.

During copy, move and ZIP extraction, each source mark clears as its item finishes. Skipped, failed and unfinished items stay marked, including folders with skipped files. Foreground transfers keep both folder listings steady until progress closes. Pressing F2 to continue in the background resumes live updates.

Deleting one nonempty folder asks for a second confirmation before sending it to the trash or deleting it permanently. Yes is the default on both prompts. Escape cancels, including after choosing F2 Queue.

### File operation queue

Choose **F2 Queue** in a copy, move or delete confirmation to run in the background, or press F2 during progress. Further operations wait in order. The queue strip offers Pause, Resume, Cancel current and Clear waiting. Pausing takes effect at the next file operation checkpoint after the current system call. Finish or cancel work before closing.

### Desktop integration

Each pane highlights its current drive button with the application icon’s orange background (`#C5590B`) and white text.

On Linux, both drive bars and the Alt+F1 and Alt+F2 menus show `/` and separate volumes for mounted disks and SD cards. Snap mounts are hidden. Right-click a mounted removable volume and choose **Unmount** to unmount just that volume. It stays visible but disabled until remounted or disconnected. The lists refresh automatically. Disk detection uses the system's `lsblk` utility and unmounting uses `udisksctl` (UDisks2).

On Windows, drive buttons and the Alt+F1 and Alt+F2 menus show the letter and volume name. Unlabeled mapped drives use the share name when available. Labels load in the background. Narrow buttons shorten long names and keep the full label in the tooltip and menu. Ctrl+\ opens the active drive or share root. Each path row shows available and total space in decimal units. Startup restores the last normal window size. Position, maximization, splitter widths and sorting reset each launch. Each pane fits column widths to the current listing whenever it enters a folder or finishes calculating a folder size until the user resizes a column by dragging a header boundary. After that, the pane retains the manually adjusted column widths for the session. Resizing the window or moving the pane divider scales column widths proportionally.

Right-click a row or empty space for the classic Windows Explorer menu. Installed shell extensions determine the available verbs. Drag files between panes or into applications that accept file URLs, such as VzLogView. Dropping into a pane copies into its current folder. Holding Shift during an internal drop requests a move. External drops use copy.

### Browse

- Each pane shows its current path as a label. Click the label to edit, copy, or paste the path. Enter opens an absolute path or resolves a relative path against the displayed folder. Escape cancels editing.
- Alt+F1 opens the left drive menu and Alt+F2 opens the right one. On Windows, press a drive letter in either menu to select it immediately. Drive buttons and menus reuse the other pane's folder if it is on the selected drive. Otherwise they open the folder most recently visited on that drive in the current session, or its root on the first visit.
- Ctrl+Left and Ctrl+Right put the opposite pane's folder in the named pane and keep keyboard focus in the current pane. A cursor on a subfolder opens that subfolder, and a cursor on `..` opens the parent folder. Ctrl+U exchanges the panes' folders.
- Alt+Left and Alt+Right move backward and forward through visits in the active pane. Each pane keeps its own session history. Opening a new folder after going back discards that pane's forward history.
- Each pane shows Name, Ext, Size and Date Modified in that order. Windows filesystem panes and search results append the sortable Attr column. The four positions represent read-only, archive, hidden and system in lowercase, with a dash for each unset flag (for example, `ra--`). Unreadable attributes display `????`. Navigation rows have blank attributes. The Name column displays files without their final extension, which appears in Ext. Folder names retain all dots. Date Modified uses the local time in `yyyy-MM-dd HH:mm:ss` format, such as `2026-12-16 14:42:12`. Folder names, including the parent row, are displayed in brackets. The Size cell shows `<DIR>` for folders until their size is measured. The Ext cell is blank for folders and extensionless names. Executable files use green text across all columns, adapted to the current palette (`#176A32` on light backgrounds and `#79D98A` on dark backgrounds). Windows recognizes executable and script extensions case-insensitively (`exe`, `com`, `bat`, `cmd`, `scr`, `ps1`, `vbs`, `vbe`, `js`, `jse`, `wsf`, `wsh`, `msc`). Linux uses any filesystem execute permission bit for filesystem files. ZIP members have no filesystem execute permissions while browsing the archive. Marked items use orange text. Rows support multiple selection.
- Each pane starts with files sorted by extension and keeps its chosen order for the session. Ctrl+F3 sorts files by name, Ctrl+F4 by extension, Ctrl+F5 by modification time, and Ctrl+F6 by size. Press the same shortcut again to reverse the file order. Folders stay alphabetically ordered above the files. On both platforms, filenames beginning with `lib` and ending in `.so` or `.so` followed by dot-separated numeric components display the entire `so` suffix in Ext. Extension sorting groups them under `so`, compares library base names and then compares version components numerically, with the unversioned name first in ascending order.
- Enter or double-click opens a folder, browses a ZIP or launches another file through the operating system. Backspace in the file list goes to the parent folder. Changing directories clears the pane's selection. On Linux, Enter or double-click runs an extensionless file directly if you have execute permission. The program starts in the active folder. Without execute permission, the file opens with its default application.
- Opening a folder places the cursor on `..` when available. Going up puts the cursor back on the folder just left. Directory links and Windows junctions open their target paths.
- The file list stays blank during navigation and appears as a complete listing. Folder loads that take a second show a cancelable progress dialog on local and network drives. Cancel returns to the previous listing.
- If an existing folder cannot be enumerated, its path stays visible. The pane shows `..` when a parent exists and a nonselectable `<read failed>` row with the reason in its tooltip. Enter on the failure row or Ctrl+R retries. The warning includes a per-user option to suppress future folder-read warnings, which can be re-enabled in Settings. The failure row contributes to neither marks nor totals.
- The `..` row stays first in every folder with a parent and opens that parent. File operations ignore this navigation row.
- Hidden and system files and folders are always included in the listing.
- Insert and Shift+Down toggle selection on the current row and move down. Shift+Up toggles selection on the current row and moves up. The row still toggles when the cursor reaches either end and cannot move further. Space toggles files and folders. Shift+click selects a range, and Ctrl+click adds a row. A plain click, Home, End and Page Up/Down move the cursor without changing the selection. Selected rows use the application icon’s orange text (`#C5590B`) without a selection background. Each pane always shows selected/total files, folders and exact bytes below the list, including zeros. The totals count the visible listing, excluding the parent row. Search results and ZIP folders use their own rows. ZIP files contribute their uncompressed sizes. Folder contents are not scanned automatically.
- Size values show exact byte counts, with a space between every three digits and no unit label. Linux symbolic links have an orange curved-arrow overlay with a black outline and show their own byte length followed by the target size in parentheses, for example `34 (23 234 234)`. Shared-library symlinks show only the link’s own byte length. Directory targets show `<DIR>` until measured and unavailable targets show `?`. The same format is used in pane totals and Quick View.
- Selecting a folder with Space queues a fresh recursive size calculation. Deselecting with Space cancels pending work for that folder. External links trigger a choice to include their targets, defaulting to No. Internal links are skipped and repeated resolved paths count once. Its Size cell shows `?` while queued or running. A measured size contributes to the listing total while cached and to the selected bytes while the folder is marked. Leaving the directory cancels that pane's current scan and clears its queue.
- Alt plus a character starts a case-insensitive prefix search in that pane. The search field appears between the file list and the pane totals. Opening or closing it leaves the top of the list in place and preserves all rows and marks. Typing with or without Alt moves the cursor to the first match and scrolls it into view. Up and Down cycle through matches. Enter opens the current matching folder or file. Backspace edits the search, and Escape closes it and returns focus to the file list.

### Selection, search and refresh

Ctrl+R reloads the active listing, clears cached folder sizes and preserves the cursor and marks by name. Ctrl+A selects all. Num + and Num - add or remove files and folders matching a case-insensitive wildcard, including ZIP entries, while excluding the parent row. Num * inverts file marks and leaves folder marks intact.

Alt+F7 searches the active folder recursively, including hidden files and skipping links. Filter by case-insensitive filename fragment or wildcard, literal case-sensitive UTF-8 text, inclusive byte limits and inclusive local modification dates. A plain fragment such as `zip` matches any filename containing it. Explicit wildcards such as `*.zip` keep whole-filename matching. An empty filter matches every filename. Stop cancels the search. Activate a result to open its containing folder with the file highlighted.

In a file pane, Ctrl+X puts the selected files and folders on the clipboard for moving. The originals stay in place until you paste into another folder. A same-folder cut and paste does nothing. Vova Commander keeps skipped items available to retry and leaves newer clipboard content alone. Ctrl+C still copies.

Windows uses the Shell file list and Preferred DropEffect for moves. Linux publishes file URLs, GNOME copied-files data and the KDE cut flag. Vova Commander treats a Linux clipboard without the cut flag as a copy.

### Manage files

F7 and Shift+F4 preselect the full name of the file or folder under the cursor, including any extension. Start typing to replace it. The field opens empty on `..` or when there is no current item.

| Key | Operation | Behavior |
| --- | --- | --- |
| F4 | Edit | Opens one selected file using the configured editor or automatic editor selection. |
| Shift+F4 | Create or edit | Prompts for a name in the active folder. Opens an existing file without truncating it. |
| F5 | Copy | Copies selected regular files and folders to an editable destination. Folder copies include nested, hidden, and empty entries. |
| Shift+F5 | Duplicate | Opens the copy dialog with only the current filename selected, regardless of marks. A new name creates a sibling copy. |
| F6 | Move | Moves selected files and folders recursively to the opposite pane after confirmation. |
| Shift+F6 | Rename | Edits one item's name in place. The base name is selected with the caret before its displayed extension. Folder names and names without an extension are selected in full. Enter saves and Escape or leaving the editor cancels. Existing names are protected. The cursor follows the renamed item in sort order and stays on the same screen row when possible. |
| F7 | New folder | Creates one folder in the active pane and places the cursor on it so Enter opens it. |
| F8 / Delete | Delete | Sends the selection to the system trash after confirmation. Plain Delete applies only in the file list. |
| Shift+Delete | Permanently delete | Deletes the selection directly, including the contents of selected folders. Directory links are removed as links. |
| Ctrl+N | Copy paths | Copies the full paths of selected files and folders to the clipboard, one per line. |
| Ctrl+Q | Quick View | Shows the current item's preview in the opposite pane. Press again to restore the other file list. |

When destination files overlap, choose Overwrite, Skip, Rename incoming, Rename destination, or Abort. A multi-file operation offers Overwrite all and Skip all, and the auto-rename choices apply to the remaining conflicts. Auto-rename adds a numbered suffix before the extension and preserves both files. Copying into an existing folder merges its contents and prompts only for overlapping files. Move and delete confirmations default to Yes. F8 uses the operating system's trash API and reports any failures.

The conflict dialog initially focuses Overwrite for one file and Overwrite all for a batch. Arrow keys move focus to the adjacent button in the indicated direction and stop at the edges. The shortcuts are Y for Overwrite, N for Skip, L for Overwrite all, E for Skip all, R for Rename incoming, D for Rename destination, and A or Escape for Abort.

The F5 destination defaults to the opposite pane's folder with a trailing separator for multiple items. For one item, it includes the item's name. Relative paths resolve from the source pane, so a bare new name makes a copy in the same folder. For a single item, a destination ending in a separator keeps the original name. The destination folder must exist.

Both deletion commands collect file and byte totals before removing items. The progress dialog shows the current item, overall progress, completed totals, and the average logical removal rate over the last second in MB/s. A folder sent to the Recycle Bin updates its totals when the system finishes processing that folder. Cancel stops before the next removal.

When the destination folder is absent, moves first try a single rename without scanning the tree. Merges and cross-volume moves plan the tree, including empty folders, then resolve conflicts one file at a time. Each file moves by direct rename when possible. Otherwise the application writes directly to the destination and removes the source only after successfully closing the copy. Only empty source folders are removed. Cancel leaves completed moves in the destination and unprocessed files in the source. Empty folders can remain. Source removal failures are reported and can leave two complete copies.

Copies build the full transfer list in the background before writing. The dialog shows the current file's progress, overall byte progress, completed files out of the planned file count, transferred bytes out of the planned size, and average transfer speed over the last second in MB/s. Unsupported and skipped items are excluded from the totals. All copies and moves show the dialog after one second if still running, including during planning. Direct renames count toward logical progress. Cancel stops the current copy and skips the remaining items. Completed files and folders remain in place.

Copies, cross-volume moves and F5 extractions write directly to their final paths. **Overwrite removes the old destination file before writing.** Cancellation or failure removes the unfinished file and keeps completed files and folders. It cannot restore the overwritten file. Overlapping source and destination trees in either direction are rejected.

On Linux the first symbolic link prompts once per copy. Copy as links (default) preserves the stored target path. Follow links copies target contents under the link name, including external targets. Broken links, ancestor cycles and overlapping target folders raise errors when followed. Abort stops planning. Moves preserve links and deletion removes the link itself. Windows rejects links and junctions during per-entry transfers. A whole-folder rename leaves its contents intact.

Copy, move and deletion errors show the path and reason. Skip continues, Skip all suppresses further error prompts for that operation, and Abort stops the operation. Error decisions are independent of name conflicts. Skipping a failed directory skips its subtree. Permanent deletion keeps parents of skipped children. Trash skips the entire containing selection item if planning was incomplete.

The final dialog counts skipped and failed items, including conflicts inside merged folders. It excludes items never attempted after Abort. The entire list is selectable in the dialog. Successful operations show no summary. Reports are removed on application exit. The next queued job waits for the summary to close.

**Options → Settings** saves the program choices per user. The editor receives the selected file’s absolute path as one argument. On Windows, automatic selection checks for `Notepad++/notepad++.exe` under Program Files and Program Files (x86), then searches `PATH` for `notepad++.exe`. If detection or launch fails, it uses the Windows default app for `.txt` files regardless of the file extension. An explicit editor takes priority and reports launch failures without switching apps. On Linux, automatic selection prefers Sublime Text (`subl` on PATH) and falls back to the file’s default application. The terminal starts in the active folder. Leave a field blank to restore automatic selection.

**File** contains Exit. On Windows, **File > Change attributes...** edits read-only, archive, hidden and system on marked filesystem items in the active pane, falling back to the current item. Mixed states leave individual values unchanged. The operation preserves other attributes and does not recurse into folders. Both panes showing the same folder refresh after changes. **Commands** contains Multi-rename (Ctrl+M) and Compare files. **Help** contains the shortcuts dialog (also available with F1), About VovaCommander, and About Qt. Rename uses Shift+F6.

Controls and headers use the desktop UI font. File rows use the same family and size at weight 600. Quick View and Compare share the system fixed-font size. On Windows they prefer Cascadia Mono at weight 500, then Consolas, then the system fixed font. Other platforms retain the system fixed font.

Quick View reads up to 64 KiB of a file and shows `<binary content>` for binary data. For folders, Ctrl+Q displays recursive subfolder, file and byte totals from the first counted entry and refreshes them about every 100 ms as more entries are counted. The final totals replace the running counts and the counting message disappears. Moving the cursor cancels the previous preview and ignores late updates. Folder scans include hidden entries and skip linked targets.

### Run a command

Plain typing in the file list starts entering a command. Enter or Run launches it as a separate process in the active pane's folder. Commands have no embedded output panel. Enter `.` alone to open the active folder in Windows Explorer or the default Linux file manager. Typing `cmd` opens a new Command Prompt window. A drive command such as `U:` behaves like clicking that drive. Escape returns focus to the file list.

In the file list or command field, Ctrl+Enter (including keypad Enter) inserts the name under the cursor at the command caret, replacing selected text. It includes the extension, wraps names containing spaces in double quotes and ignores marked items elsewhere. The parent row and an empty cursor have no effect. The command stays editable.

The command line remembers up to 10,000 recent commands. Ctrl+Down lists up to 20 matches for the current prefix, newest first. The first match is highlighted immediately without changing or submitting the input. A `cd` command completes folder names relative to the active directory or from an absolute path. On Windows it also accepts paths without a separating space, including `cd\\server\share`, `cdC:\folder` and `cd..`. An extra leading separator in a UNC path is normalized. A single compatible match completes inline. Multiple matches appear in a list. In both history and path completion lists, arrow keys highlight a suggestion. Enter inserts and runs the highlighted command immediately. Tab and mouse clicks insert the suggestion for further editing. Tab in the command field starts name completion when no list is open. It matches executable files for the first token, files and folders for later arguments, and only folders after `cd `. Prefix matching ignores case on Windows and respects case on Linux. Linux adds `./` for local programs. A single match fills in immediately. Lists start with the first item selected. Completing an argument preserves the rest of the command. Tab in a file pane still switches panes. Submitting `cd` changes the active pane's folder.

Other Windows commands use a detached `cmd.exe` with standard streams closed. Network folders need a mapped drive for these commands.

F9 opens an interactive terminal in the active folder. Windows uses Git Bash when available and otherwise opens Command Prompt. Linux tries the desktop default terminal via `xdg-terminal-exec` or `x-terminal-emulator`; Linux validation is pending.

### Network operations

On Windows, open `..` or press Backspace at a UNC share root to list that PC's visible disk shares. Go up again to **Network** for PCs remembered from successful visits and connections reported by Windows. Enter opens a PC or share. Ctrl+R refreshes the list. You can also enter `\\server` directly. Hidden shares ending in `$` remain accessible by full path.

Each pane queries available space for your account and total capacity on its own share in the background. The path row clears when leaving a share and shows **Space unavailable** if the query fails.

Browsing Windows network shares and mapped network drives, previews, folder size counts, path completion, file commands, and launching programs from network folders run in the background. If an operation takes at least one second, a progress dialog offers Cancel. Cancel stops further work when the current system call returns. Network copies and moves also check for cancellation during the transfer. External programs and the Windows shell manage any work they start after launch.

### Verification

Build with MSVC and Qt 6.10.3. The Windows x64 Release build recreates `install` through CMake install. Verify that a copied folder launches with its own Qt plugins and runtime DLLs.

On Linux, the default Release build recreates `install/` with the executable at the root, a relative library path (`$ORIGIN/lib`), Qt plugins and `qt.conf`. Debug builds skip packaging.

The Linux portable folder includes `install-desktop.sh` and a PNG of the application icon. Running the script from an extracted release registers `VovaCommander.desktop` and the icon in the user's XDG data directory. The desktop entry uses the absolute path of that release and the stable VovaCommander desktop ID and X11 window class. Running the script from a new release or after moving a folder replaces the same launcher. Direct executable launches remain available.

Use disposable source and destination folders to check pane switching, folder navigation, copy, move, rename, and new folder. Reuse a destination filename to verify its contents are preserved. Verify cancellation keeps the original item before checking Recycle Bin behavior on a disposable file.

Check that a fast same-volume move completes without a progress dialog. Use a destination that requires copying to verify that the transfer dialog reports the copy and the original is removed after success.

## Follow-up scope

- Linux validation on other distributions and desktops, including mount navigation, default applications and trash behavior.

### Linux verification record

2026-12-18 · Current drive highlighting passed all 35 Linux Qt 6.10.3 Release tests on XCB with the test-only D-Bus machine ID. Checked exact orange pixels before and after switching drives and confirmed disabled volumes stay unhighlighted. Inspected light and dark widget captures at 1100 × 640 and 880 × 540 in `build/drive-orange/`. Windows verification remains pending.

2026-12-18 · Linux Qt 6.10.3 Release passed all 35 tests on XCB with the test-only D-Bus machine ID. Verified F2 queueing across ZIP navigation, nested files, empty folders, zero-byte files, byte and file counts, and preservation of existing content on mid-file cancellation and changed archive metadata. Inspected the regular copy dialog at two widths in `build/volumes/zip-progress*.png`. The portable install opened and closed at 1100 × 640 (`build/volumes/smoke/build/version-040.png`). Windows MSVC verification remains pending.

2026-12-18 · Linux Qt 6.10.3 Release, offscreen and XCB with a test-only D-Bus machine ID. Simulated two SD partitions and a Snap mount. Verified pane navigation, disabled buttons and menu entries after unmounting, busy errors and removal. Ctrl+Down selected the newest match without submitting and Tab inserted it. Inspected widget captures in `build/volumes`. Physical devices, a live UDisks session and Windows remain unverified.

Delete shortcut (2026-12-17) passed on Linux Qt 6.10.3 Release with XCB and the test-only D-Bus machine ID. F8 and Delete showed the trash prompt, Shift+Delete showed the permanent prompt, cancellation kept the fixture, and Delete edited the inline name. Inspected the help and confirmation captures under `build/delete/`.

External drag (2026-12-17) passed Qt 6.10.3 Release CTest on XCB with the test-only D-Bus machine ID. On Xephyr X11, VzLogView previously received an empty URL list on drop. With Qt managing the drag lifetime, the installed VzLogView received and opened `sample test.bin` from the installed file manager. The dummy file had no valid log header. Inspected `build/interop/source.png`.

Ctrl+Enter (2026-12-17) passed Qt 6.10.3 Linux Release XCB tests with the test-only D-Bus machine ID. Both Enter keys inserted names from the list and command field without submitting. Inspected command and shortcut captures in `build/command-name/`.

Inline rename (2026-12-17) passed the Qt 6.10.3 Linux Release XCB suite with the test-only D-Bus machine ID. Temporary files and folders covered Escape and moving 40 rows in sorted order while retaining the cursor position on screen. Inspected both captures under `build/rename/`.

Linux clipboard (2026-12-17) passed Qt 6.10.3 Release CTest on XCB with the test-only D-Bus machine ID. Verified two marked names, URI and GNOME formats, paste from Cut with source retained and command text paste. Inspected `build/clipboard/clipboard.png`. A follow-up Xephyr X11 test verified clipboard file exchange in both directions with Nautilus.

Standalone dot command (2026-12-17) passed the Linux Qt 6.10.3 Release XCB suite with the test-only D-Bus machine ID. A file URL handler verified the active folder with spaces and both panes retained their paths. Inspected `build/dot/dot-command.png`. Native Explorer testing remains in TODO.md.

Version 0.4.0 (2026-12-17) built on Linux with Qt 6.10.3 Release and passed all 28 Qt Test cases on XCB with the test-only D-Bus machine ID. The refreshed portable install opened and closed with the title `Vova Commander v0.4.0`. Inspected `build/version-040.png`. Windows release build and packaging verification are pending the tagged workflow.

Black symbolic-link outline (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected the unchanged-size orange arrows with black outlines in light and dark captures under `build/black-link-outline`. Automated tests were skipped following the user’s preceding instruction.

Compact symbolic-link arrow (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. The orange overlay was reduced from 75% to 60% of the icon width and its stem widened. Inspected file and folder link icons in light and dark captures at 1100 × 640 and 880 × 540 under `build/smaller-link`. Automated tests were skipped following the user’s preceding instruction.

Orange symbolic-link arrows and folder-size auto-fitting (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected both themes at 1100 × 640 and 880 × 540 under `build/orange-link`. Confirmed curved orange arrows, library link sizes of 15 and 18 bytes, ordinary link size with its target size and a full size for the regular library. Measuring a 12,345,678,901-byte folder grew the automatic Size column from 57 to 110 pixels. After dragging it to 95 pixels, measuring a larger folder kept the manual width at 95 pixels. Automated tests were skipped following the user’s preceding instruction. Windows verification is pending.

Unified orange accent and path frame (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected path, rename and Shift+F4 create edits in light and dark themes at 1100 × 640 and 880 × 540 under `build/unified-orange`. Captured selection backgrounds and straight focused edit border pixels matched RGB (197, 89, 11). Path and file-list frame pixels matched each other in both themes, with the orange path background starting one pixel inside the frame. The path editor remained borderless. Automated tests were skipped following the user’s preceding instruction. Windows verification is pending.

Borderless path editing (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected light and dark captures at 1100 × 640 and 880 × 540 under `build/path-borderless`. The path editor has no orange border or surround, the active capacity label remains orange during edits, and the full orange path row returns on label restoration. Automated tests were skipped following the user’s preceding instruction. Windows verification is pending.

Path row text and native selection (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected `build/path-white` captures in light and dark themes at 1100 × 640 and 880 × 540. The active path and capacity text are white with regular font weight, the editor uses native QLineEdit colors, and focus loss restores the label. Automated tests were skipped following the user’s preceding instruction. Windows verification is pending.

Command completion activation (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. With two matching `cd` suggestions, Down then Tab inserted the highlighted command and kept focus in the edit, clicking the other suggestion inserted it without navigation, and Down then Enter submitted the selected command and opened its folder. Enter also submitted a Ctrl+Down history suggestion. Inspected the popup and main window captures at 1100 × 640 and 880 × 540 under `build/command-completion`. Automated tests were skipped following the user’s preceding instruction. Windows verification is pending.

Path editing colors and focus (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected partial text selection in the native light and dark edit backgrounds at 1100 × 640 and 880 × 540 under `build/path-edit-color`. Moving focus to the other pane hid the editor and restored its path label in both themes. Automated tests were skipped following the user’s preceding instruction. Windows verification is pending.

Symbolic-link presentation (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected the curved-arrow badge and byte counts in light and dark themes at 1100 × 640 and 880 × 540 under `build/symlink-display`. Relative and absolute links, a two-link chain, a directory link and a broken link showed their own `lstat` sizes with the target size, `<DIR>` or `?`. The regular library displayed its own size without a badge. Automated tests were skipped following the user’s preceding instruction. Windows desktop verification is pending.

Shared-library extension grouping (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected `build/library-sorting` at 1100 × 640 and 880 × 540. The ascending Ext listing grouped `libalpha.so`, `.so.2`, `.so.6`, `.so.6.73` and `.so.10` before the `libbeta` versions. A non-numeric suffix, non-library filename and dotted folder retained ordinary extension handling. Automated tests were skipped following the user’s preceding instruction. Windows verification remains pending.

Resizable pane columns (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected `build/column-sizing` captures at 1100 × 640 and 880 × 540. Entering a folder with a longer extension and larger file changed the automatic column widths. Dragging Name from 154 to 119 pixels preserved the four widths on parent navigation. Resizing the pane from 543 to 433 pixels scaled the widths from 119/136/102/151 to 95/108/82/120, and restoring the window restored the original widths. The opposite pane retained its independent automatic layout. The automated suite was skipped following the user’s preceding instruction. Windows and ZIP desktop verification remain pending.

Executable color (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected all four columns in light and dark themes at 1100 × 640 and 880 × 540 under `build/executable-color`. The fixtures showed green text for executable files with and without extensions, normal text for non-executable `.exe` and `.sh` files and an `.exe` folder, and orange text for a marked executable. Tests were skipped following the user’s preceding instruction. Windows extension detection remains unverified on Windows.

Extension column layout (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected Name, Ext, Size and Date Modified in both panes at 1100 × 640 and 880 × 540 in `build/ext-columns`, including a dotted folder, a multi-extension file, a hidden name and an extensionless file. File operations retain full filenames through the filename role. Tests were skipped following the user’s preceding instruction. ZIP, network folder and Windows desktop verification remain pending.

Folder display (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected bracketed parent and folder names, `<DIR>` sizes and ordinary file sizes at 1100 × 640 and 880 × 540 in `build/folder-display`. The filename role retains the real name for renaming and navigation. Tests were skipped following the user’s preceding instruction. ZIP, network folder and Windows desktop verification remain pending.

Demi-bold pane list text (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected marked and unmarked items, regular-weight column headers and full modification times in QWidget captures at 1100 × 640 and 880 × 540 under `build/bold-list`. Tests were skipped following the user’s preceding instruction. Windows verification is pending.

Icon color matching (2026-12-17) built with Qt 6.10.3 Linux Release and refreshed the portable install. Inspected the active path row and marked file and folder text in QWidget captures at 1100 × 640 and 880 × 540 under `build/icon-orange`. The test suite was skipped at the user’s request. Windows verification is pending.

F3 removal and automatic editor selection (2026-12-17) passed the Qt 6.10.3 Linux Release build and all 28 Qt Test cases on XCB with the test-only D-Bus machine ID. Verified F3 is unbound, F4 prefers a fixture `subl` executable, manual editor selection takes precedence, an unavailable configured editor reports failure, and automatic selection with no `subl` uses the default application handler. Verified ZIP member contents through the same default application handler and removal of the legacy viewer preference on saving Settings. Inspected the toolbar at 1100 × 640 and 880 × 540, Settings, shortcut dialog and portable launch captures under `build/editor-check`. The portable application opened and closed normally. Actual Sublime Text and Windows desktop verification remain pending.

Version 0.3.6 (2026-12-17) built on Linux with Qt 6.10.3 Release and passed all 27 Qt test cases on XCB with the test-only D-Bus machine ID. The refreshed portable install opened and closed with the title `Vova Commander v0.3.6`. Inspected `build/version-036.png`. Windows verification is pending.

Ubuntu GNOME on X11, Qt 6.10.3 Release, 2026-12-17. The portable package includes the desktop registration script and a 256-pixel PNG derived from the existing application icon. CTest passed. Validated the generated desktop entry, checked GTK icon lookup, and launched a relocated copy with spaces in its path through `gtk-launch VovaCommander`. X11 reported both window class values as VovaCommander and the process executable resolved to the relocated copy. Re-registration replaced the existing entry. Also checked launch quoting with a fixture containing quotes, a dollar sign, a backslash, a backtick and a percent sign, and rejection of an incomplete package. Inspected the 1100 × 640 QWidget capture in `build/desktop-check/window.png`. Registration used an isolated XDG data directory. Dock pinning, Wayland and the Windows build remain unverified for this change.

The local 0.3.4 Linux Release build passed all 23 Qt tests on XCB with Qt 6.10.3 and a test-only D-Bus machine ID. The installed application opened with the title `Vova Commander v0.3.4`. Inspected `build/version-034.png`. Windows packaging remains unverified for this version.

Extensionless launch passed the Qt 6.10.3 Release suite on XCB (23 cases, test-only D-Bus machine ID). Enter ran a temporary script with a space in its name in the pane directory. Removing execute permission routed the same path to a test desktop URL handler. A missing interpreter produced the inspected warning in build/search/run-failed.png. No Windows build was run for this Linux change.

Qt 6.10.3 Release on XCB passed all 22 Qt Test cases with a temporary test-only D-Bus machine ID. Fixtures covered preserving relative and broken links, following file and folder links, rejecting cycles, aborting link handling, moving and deleting an external directory link, nested copy and move failures, deletion errors, Skip, Skip all and Abort. Verified the first ten entries and the full 12-entry UTF-8 report with a stand-in editor. Inspected default and resized prompt and summary captures under build/search. Windows, cross-volume moves, live trash failures and a desktop editor remain unverified for this change.

F7 and Shift+F4 dialog tests cover a folder, a filename with multiple dots, the parent row and no current item. Qt 6.10.3 XCB checks include selection, replacement typing and cancellation. Captures are in build/search. Windows verification is pending.

Alt+character search passed the Qt 6.10.3 Release suite on XCB with a temporary test-only D-Bus machine ID. Verified placement above pane totals, stable list position and Escape focus restoration. Inspected captures in build/search at 1100 × 640 and 880 × 540. Windows verification is pending.

Compare files passed the XCB Qt tests for five-column alignment, gaps, navigation, identical and empty inputs, newline differences and binary rejection. Inspected widget captures at 1180 × 700 and 810 × 460. Alignment adds files in selection order and stops above 4,096 insertion/deletion steps per nonempty merge to bound memory. Windows comparison checks remain pending.

Ubuntu 24.04 x86-64, GCC 12.4 and Qt 6.10.3, 2026-12-16. The Release build and Qt tests passed with XCB. A copy in a path containing spaces opened a 1100 × 640 window from an unrelated working directory. Process mappings confirmed that Qt, ICU and the XCB platform plugin loaded from the copy. Wayland and a second machine remain untested.

### Windows verification record

Version 0.4.1 (2026-12-19) passed the Windows x64 MSVC Release build with Qt 6.10.3 and CTest with the release workflow's 0.8 scale factor and 25 ms key delay. The rename test now sends Escape and Return through the window so delayed key releases survive editor disposal. With only Windows system directories on PATH, the portable app opened as `Vova Commander v0.4.1` and closed normally. ZIP packaging is left to the tagged workflow.

Windows x64 Release with Qt 6.10.3, 2026-12-16. Temporary NTFS fixtures covered ancestor and descendant rejection, folder copies, merged moves with Skip and Overwrite all, empty folders, colliding numbered names, and cancellation during a 2,000-file move. Each file retained its original bytes in exactly one location. A test build forced the copy fallback and slowed its progress callback. Canceling both a copy and a move during transfer preserved the source and left no partial destination or staging directory.

The same kit passed checks for Space rescans, both external junction choices, refresh with marks retained, Ctrl+A, keypad selection, wildcard and text search across a 64 KiB boundary, size and date filters, and result navigation. Ctrl+C and Ctrl+V passed with an isolated Qt clipboard. Inspected widget captures under build/ including resized search and shortcut dialogs. Real cross-volume transfers, Windows Explorer clipboard interchange, remote shares and network enumeration failures remain unverified.

Windows desktop checks covered root navigation, restoration after closing maximized, a synthetic file URL drop and QWidget captures at 1100 x 640 and 880 x 540. The harness confirmed that Windows opened native popup menus for both a file and the folder background. Individual third-party verbs and external application drag sessions still need manual verification.

Qt Test and CTest passed with VOVACOMMANDER_TESTS enabled for moves, overlap rejection, queue ordering, pause and cancellation, and normal window restoration. A portable-build harness also exercised F2 in copy, move, permanent deletion and progress dialogs. Inspected the queue strip and dialogs under build/.

Multi-rename checks covered counter and substring expansion, duplicate, invalid and occupied names, a two-file swap, cancellation rollback and default/resized preview captures.

ZIP tests covered unsafe path rejection and selective extraction from an archive containing a deflated member, an unsupported bzip2 member and a parent traversal entry. The extracted bytes matched and the unselected file was absent. Inspected default and resized ZIP tree captures.

### Source map for file operations

CommanderWindow captures the paths and confirmation choices. OperationQueue serializes work. OperationProgress owns the dialog, background worker and pause checkpoints. FileTransfer plans and executes copies and moves, FileConflicts handles name conflicts, and FileRemoval plans and performs deletions. FileOperations_p.h is the private interface between the workers and progress UI. The Windows Release build, Qt tests and portable smoke checks passed after this split.

Drive label verification on Windows 11 covered both drive menus, mnemonic activation, local volumes and a mapped share. Inspected QWidget captures of both menus and the main window at 1100 x 640 and 880 x 540. The MSVC x64 Qt 6.10.3 Release package launched and the Qt Test suite passed.

Alt+F7 verification covered single-pass file counts, text progress totals, duplicate filenames in separate directories, Files to listbox, mixed-folder F5 copy, Backspace, Escape and Enter selection. Inspected default and resized results, Commands and Options captures under build/.

In-pane ZIP verification covered opening a mixed-method archive, navigating into a subfolder and back, extracting a single member, F5 copying a folder, disabled write actions and restarting in the containing directory. Inspected default and resized pane captures. The packaged Windows app launched and all Qt tests passed. External clipboard consumers and launching the configured viewer from an archive were not exercised.

Local Windows release verification (2026-12-16) passed with MSVC x64 and Qt 6.10.3. CTest and actionlint passed. Packaging rejected a mismatched version, verified the three Qt archives and passed the extracted application and ZIP reader checks. A clean Windows machine was not tested.

[Windows release run 49911389739](https://github.com/VolodymyrZibarov/VovaCommander/actions/runs/49911389739) built and published [v0.3.1](https://github.com/VolodymyrZibarov/VovaCommander/releases/tag/v0.3.1) from the existing tag. The hosted search test passed after allowing 25 ms between simulated key events. Only the test process uses the 0.8 scale factor and key delay. The downloaded Windows ZIP matched the published SHA-256 checksum, launched and closed with a system-only PATH, and passed the ZipReader listing check.

Windows 0.3.2 verification used MSVC x64 and Qt 6.10.3. CTest passed with native ZIP browsing and F5 extraction. Tests covered UTF-8 paths, empty files and folders, stored and deflated content, unsafe paths, changed metadata, cancellation, corrupt data and a truncated directory. The portable ZIP passed checksum, startup and isolated ZIP tests with only VovaCommander.exe and the runtime files shipped. The miniz license is in notices/miniz.txt.

The [Ubuntu 24.04 ZIP check](https://github.com/VolodymyrZibarov/VovaCommander/actions/runs/49914944912) built the application with Qt 6.10.3 and passed nativeZip, archivePaths and selectiveZip under Xvfb and Openbox. Full Linux desktop integration and packaging remain pending.

Pane totals verification (2026-12-17) passed Windows x64 CTest and the packaged runtime checks. Fixtures covered zero selections, an empty opposite pane, marking files and folders, Space size measurement, clearing marks, live file removal, search results and ZIP rows. Inspected QWidget captures under build/totals at 1100 x 640 and 880 x 540, plus smaller ZIP and results views.

Windows 0.3.4 verification (2026-12-17) fixed the `creationNames` test timeout from [release run 49927755461](https://github.com/VolodymyrZibarov/VovaCommander/actions/runs/49927755461). The test now waits for the input dialog before checking its preselected name, including when Qt Test delays key events by 25 ms. MSVC x64 Release with Qt 6.10.3 passed all 22 Qt test cases and three consecutive CTest runs with the release runner settings. The extracted portable app launched and closed with a system-only PATH and passed the ZIP and pane totals tests. Inspected creation dialog, prefix search, comparison and operation error captures under `build/windows-034-captures`. Full release asset packaging and hosted CI verification remain pending.

Command navigation, Home/End and filename-fragment search verification (2026-12-17) passed MSVC x64 Release with Qt 6.10.3 and all 24 Qt test cases. The local UNC fixture used the Windows administrative share over SMB and opened from a no-space `cd` command with three leading separators. Local absolute and relative navigation, completion, and independence of the other pane also passed. Folder and search-result navigation preserved zero and existing marks. Filename tests covered a plain fragment, case-insensitive matches, explicit wildcards, an empty filter and no matches. The copied portable install launched and closed and passed the affected tests, native ZIP and pane totals with a system-only PATH. Inspected window and dialog captures under `build/cd-selection-search`, including resized search results. The named remote server and Linux were not exercised.

Compact pane layout and wildcard selection verification (2026-12-17) passed the Windows MSVC x64 Release build with Qt 6.10.3, all 26 Qt test cases and CTest with the release runner settings. Inspected light and dark `QWidget::grab()` captures under `build/compact-pane-light` and `build/compact-pane-dark` at 1100 × 640 and 880 × 540. Tab, path editing, splitter dragging and Quick View preserved the active orange row and legible capacity text. Num + and Num - matched regular files and folders case-insensitively, skipped the parent row, honored cancellation and worked in ZIP views. The copied portable install launched and closed and passed the affected regression and ZIP tests with a system-only PATH. Linux desktop verification remains pending.

Windows 0.3.5 folder-read failure verification (2026-12-17) passed MSVC x64 Release with Qt 6.10.3 and all 27 Qt test cases. An NTFS fixture denied directory enumeration and verified parent navigation, the nonselectable failure row, zero totals, Enter retry, persistent warning suppression, re-enabling warnings in Settings and recovery after restoring access. Inspected the warning, Settings, and main window at 1100 × 640 and 880 × 540 under `build/read-failed`. The copied portable build opened the actual restricted Font Driver Host folder, displayed the warning, and closed normally. It also passed the restricted-folder, local SMB navigation, ZIP and pane totals tests with a system-only PATH. Linux and remote share enumeration failures remain unverified.

Windows editor selection (2026-12-19) passed the MSVC x64 Qt 6.10.3 Release build, portable startup and shutdown, all 33 Qt tests and CTest on rerun. Fixtures checked both Program Files folders, PATH, missing Notepad++ and a missing configured editor. Inspected build/editor-win/editor-settings.png. The deleteShortcut test now sends Escape through the window to avoid releasing a key on a destroyed edit control. One subsequent suite failure did not reproduce with logging. Live external editor launches were not tested.

Windows test stability (2026-12-19). The v0.4.1 release crashed in deleteShortcut before the Escape fix on main. A separate operationErrors timeout reproduced twice in 15 attempts. Restricting scripted clicks to visible, enabled buttons in the active dialog passed 30 repetitions, all 33 Qt tests and CTest with the Windows release settings.

Direct transfers (2026-12-19). Windows x64 MSVC Release with Qt 6.10.3 passed 34 Qt tests and CTest with the release settings. The portable app opened as Vova Commander v0.4.1 and closed normally with a system-only PATH. Tests covered ZIP navigation and blocked actions, queued F5, cancellation after overwrite, corrupt ZIP cleanup, exclusive file creation, direct copy cancellation, merges and a whole-folder rename. Inspected the archive pane at both sizes and the notice under build/transfer-captures. A physical cross-volume move and Linux desktop checks remain pending.

Version 0.4.2 (2026-12-19) passed all 34 Qt tests and CTest on Windows x64 with MSVC, Qt 6.10.3 Release, scale factor 0.8 and a 25 ms key delay. With only Windows system directories on PATH, the portable app opened as Vova Commander v0.4.2 and closed normally with exit code zero.

Transfer marks and folder deletion (2026-12-20). Windows x64 MSVC Release with Qt 6.10.3 passed all 38 Qt tests and CTest with the release settings. The first hidden test launch timed out waiting for focus in unreadableDirectory. It passed in isolation and on the full visible rerun. Inspected QWidget captures in build/transfer-marks for foreground copy and move, F2 queued copy and cancellation of the second permanent deletion prompt. A conflict held each transfer open while the tests checked marks and listing contents. The portable app opened as Vova Commander v0.4.2 and exited normally with a system-only PATH. Switching an active progress dialog to the queue, the second trash prompt and Linux desktop behavior were not separately exercised.

Windows network navigation (2026-12-20). MSVC x64 Qt 6.10.3 Release passed all 40 Qt tests, CTest and portable startup and shutdown with a system-only PATH. Loopback SMB tests navigated from a share root to its PC and Network and back, checked independent capacities on two shares, and created, renamed, copied, moved and removed temporary files under the local shared folder. Inspected build/network-navigation captures at 1100 × 640 and 880 × 540. Remote server browsing, disconnects and mapped drive capacity remain unverified.

Shift+F5 and folder confirmation (2026-12-20). Windows MSVC x64 Qt 6.10.3 Release passed all 42 tests, CTest and portable startup and shutdown. Checked duplicate-file contents with an unrelated mark, Yes as default and Escape cancellation for trash and permanent deletion. Inspected build/duplicate-delete captures. The first run lost focus in creationNames and stalled in the queued copy test. Both passed in isolation. The queue test now clicks the visible F2 Queue button to avoid depending on shortcut focus.

Clipboard paste (2026-12-20). Windows MSVC x64 Qt 6.10.3 Release passed 43 tests, CTest and portable startup and shutdown with a system-only PATH. Two same-folder pastes produced numbered siblings. A paste into another folder offered the standard conflict dialog and Rename incoming file preserved both originals. Inspected build/paste-checks/paste-conflict.png. The first run of unreadableDirectory timed out returning to the parent after retry. It passed in isolation and on both full reruns. External clipboard applications and Linux were not tested.

Command completion (2026-12-20). The user verified that a lone dot opens the active folder in Explorer and dot-prefixed executables still run. MSVC x64 Qt 6.10.3 Release passed all 44 logged tests, CTest on retry and portable startup and shutdown. Confirmed Tab filtering by token and prefix, executable extensions, quoted paths, cursor placement, first selection, Tab insertion and Enter submission. Inspected build/tab-completion captures. Two CTest runs with captures failed without identifying a case. The pane layout, creation names, command insertion and completion cases passed in isolation, followed by the full logged suite and CTest without captures. Linux remains unverified.

Clipboard cut (2026-12-20). Windows x64 MSVC Qt 6.10.3 Release passed all 45 Qt tests, CTest and portable startup and shutdown with a system-only PATH. Verified native CF_HDROP availability and a Preferred DropEffect DWORD of 2, same-folder no-op, conflict skip with source retained, retry and successful move with clipboard cleanup. Inspected build/cut-files/delete-help.png. Pasting in Explorer and Linux desktop behavior were not exercised.

Live Quick View totals (2026-12-20). Windows x64 MSVC Qt 6.10.3 Release passed all 46 logged tests, the isolated live-count test, CTest on retry and portable startup and shutdown. The first CTest run failed without identifying a case. Inspected running and final totals at default size and the smaller final view under build/live-counts. Verified cancellation during enumeration and switching to a file preview. Linux and slow remote folders were not tested.

Preview fonts (2026-12-20). Windows x64 MSVC Qt 6.10.3 Release built successfully. Verified Segoe UI Regular for controls, Segoe UI Semibold for file rows and Cascadia Mono at weight 500 for Quick View and Compare. The fixed text stayed at 9 pt on this machine. Inspected Qt captures at both window sizes, including Ukrainian text, in build/preview-fonts. The logged suite passed 44 cases including the affected views. Both clipboard cases failed with OpenClipboard errors, reproduced in isolation while the desktop was unavailable. After unlocking the desktop, both clipboardTransfer cases passed in isolation, all 46 logged tests passed and CTest exited with code zero. The portable app opened as Vova Commander v0.4.2 with only Windows system directories on PATH and closed normally with exit code zero. Linux remains unverified.

Read-only moves (2026-12-20). Windows MSVC x64 Qt 6.10.3 Release passed 52 tests, CTest and portable startup and shutdown. Tests covered read-only replacements, C: to D: moves, all four decisions, restoring a locked file after failure, and a 12-path Skip all summary during a folder merge. Inspected build/move-checks captures. The first overwrite retry held the destination open and the test timed out. Closing the handle before retry fixed it. A subsequent creationNames failure passed in isolation and on rerun. Linux and remote read-only moves remain unverified.

Windows attributes (2026-12-20). MSVC x64 Qt 6.10.3 Release passed all 53 logged tests and CTest. Verified fixed positions, mixed edits, cancellation, preserved marks and unchanged folder contents. Inspected the dialog and both window sizes in build/attr-checks. At the smaller width the date may truncate. An initial insertCommandName focus failure passed in isolation and on rerun. The portable app opened as Vova Commander v0.4.2 on a system-only PATH and closed with exit code zero. Remote attribute editing and Linux were not tested.

Complete skip reports (2026-12-20). Windows x64 MSVC Qt 6.10.3 Release passed 55 logged tests, CTest and portable startup and shutdown. Verified single skips, independent read-only and overwrite choices, a 14-entry move report, a 13-entry copy report and 12 missing paths for both trash and permanent deletion. Inspected default and resized captures in build/skip-checks. Linux and failures from the live recycle bin service were not tested.
