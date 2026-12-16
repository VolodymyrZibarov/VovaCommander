# VovaCommander product specification

## Windows v0.1

VovaCommander is a keyboard-oriented desktop file manager. Two side-by-side panes let the user browse a source and destination at the same time. Both panes open at the home directory. Clicking a pane or pressing Tab or Shift+Tab changes the active pane. Its path appears in bold.

### Browse

- Each pane shows its current path as a label. Click the label to edit, copy, or paste the path. Enter opens an absolute path or resolves a relative path against the displayed folder. Escape cancels editing.
- Drive buttons and the Alt+F1/F2 drive menus reuse the other pane's folder if it is on the selected drive. Otherwise they open the folder most recently visited on that drive in the current session, or its root on the first visit.
- Ctrl+Left and Ctrl+Right put the opposite pane's folder in the named pane. If the opposite pane's cursor is on a folder, the shortcut opens that subfolder instead. Ctrl+U exchanges the panes' folders.
- Each pane shows sortable name, size, type, and modification time columns. Rows support multiple selection.
- Enter or double-click opens a folder or launches a file through the operating system. Backspace in the file list goes to the parent folder. Changing directories clears the pane's selection.
- Opening a folder places the cursor on `..` when available. Going up puts the cursor back on the folder just left. Directory links and Windows junctions open their target paths.
- The `..` row stays first in every folder with a parent and opens that parent. File operations ignore this navigation row.
- Hidden and system files and folders are always included in the listing.
- Insert toggles the current row and advances. Space toggles the current row. Shift+Up/Down extends the selection. The active pane's selection count and combined file size appear in the status bar.
- Space on a folder also queues a recursive size calculation. Its Size cell shows `?` while queued or running. Leaving the directory cancels that pane's current scan and clears its queue.
- Alt plus a character in the file list starts a case-insensitive name filter in that pane. Further typing narrows the list by substring. Enter opens the first match, skipping `..`. Escape clears the filter and returns focus to the file list.

### Manage files

| Key | Operation | Behavior |
| --- | --- | --- |
| F3 | View | Opens one selected file using the configured viewer or the Windows default app for `.txt` files. |
| F4 | Edit | Opens one selected file using the configured editor or the Windows default app for `.txt` files. |
| Shift+F4 | Create or edit | Prompts for a name in the active folder. Opens an existing file without truncating it. |
| F5 | Copy | Copies selected regular files to the opposite pane after confirmation. |
| F6 | Move | Moves selected regular files to the opposite pane after confirmation. |
| Shift+F6 | Rename | Renames one selected file or folder in the same directory. Existing names are protected. |
| F7 | New folder | Creates one folder in the active pane. |
| F8 | Delete | Sends the selection to the system trash after confirmation. |
| Ctrl+N | Copy paths | Copies the full paths of selected files and folders to the clipboard, one per line. |
| Ctrl+Q | Quick View | Shows the current item's preview in the opposite pane. Press again to restore the other file list. |

Copy and move skip unsupported entries and destination conflicts, continue with the rest of the selection, and report any failures. Operations run synchronously. Delete uses the operating system's trash API and reports failures without falling back to permanent removal.

**Options → Configure viewer and editor** saves the two program choices per user. Each program takes the selected file's absolute path as one argument. Leave a field blank to restore its default.

**File** contains Exit. **Help** contains the shortcuts dialog (also available with F1), About VovaCommander, and About Qt. Rename uses Shift+F6.

Quick View reads up to 64 KiB of a file and shows `<binary content>` for binary data. For folders it counts subfolders and files recursively in the background. Moving the cursor cancels the previous preview. Folder scans include hidden entries and skip linked targets.

### Run a command

Plain typing in the file list starts entering a command. Enter or Run launches it as a separate process in the active pane's folder. Commands have no embedded output panel. Typing `cmd` opens a new Command Prompt window. A drive command such as `U:` behaves like clicking that drive. Escape returns focus to the file list.

Other Windows commands use a detached `cmd.exe` with standard streams closed. Network folders need a mapped drive for these commands.

F9 opens an interactive terminal in the active folder. Windows uses Git Bash when available and otherwise opens Command Prompt. Linux tries the desktop default terminal via `xdg-terminal-exec` or `x-terminal-emulator`; Linux validation is pending.

### Verification

Build with MSVC and Qt 6.10.3. The Windows x64 Release build recreates `install` through CMake install. Verify that a copied folder launches with its own Qt plugins and runtime DLLs.

Use disposable source and destination folders to check pane switching, folder navigation, copy, move, rename, and new folder. Reuse a destination filename to verify its contents are preserved. Verify cancellation keeps the original item before checking Recycle Bin behavior on a disposable file.

## Follow-up scope

- Recursive folder transfers with explicit handling for links, junctions, and nested destinations.
- Background transfers with progress and cancellation.
- Linux build and packaging validation, including drive or mount navigation, default applications, and trash behavior.
