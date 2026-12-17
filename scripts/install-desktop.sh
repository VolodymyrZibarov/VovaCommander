#!/usr/bin/env bash
set -euo pipefail

release_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
executable="$release_dir/VovaCommander"
icon="$release_dir/vovacommander.png"

if [[ ! -x "$executable" || ! -f "$icon" ]]; then
    echo "Run this script from the extracted VovaCommander portable package." >&2
    exit 1
fi

data_dir=${XDG_DATA_HOME:-"$HOME/.local/share"}
if [[ "$data_dir" != /* ]]; then
    data_dir="$HOME/.local/share"
fi
applications="$data_dir/applications"
icons="$data_dir/icons/hicolor/256x256/apps"

# Quote the executable for the desktop entry's Exec field, including
# both the command-line quoting and the desktop entry string escaping.
if [[ "$executable" == *$'\n'* || "$executable" == *$'\r'* || "$executable" == *=* ]]; then
    echo "The release path contains a newline, carriage return or equals sign, which is unsupported by the desktop launcher." >&2
    exit 1
fi
exec_value=${executable//\\/\\\\}
exec_value=${exec_value//\"/\\\"}
exec_value=${exec_value//\$/\\\$}
exec_value=${exec_value//\`/\\\`}
exec_value=${exec_value//%/%%}
exec_value=${exec_value//\\/\\\\}
exec_value=${exec_value//$'\t'/\\t}

mkdir -p -- "$applications" "$icons"
install -m 644 -- "$icon" "$icons/vovacommander.png"

desktop_file="$applications/VovaCommander.desktop"
temporary=$(mktemp "$applications/.VovaCommander.XXXXXX")
trap 'rm -f -- "$temporary"' EXIT
cat > "$temporary" <<DESKTOP
[Desktop Entry]
Type=Application
Name=VovaCommander
Comment=Two-pane file manager
Exec=/usr/bin/env "$exec_value"
Icon=vovacommander
Terminal=false
Categories=System;FileTools;FileManager;
StartupWMClass=VovaCommander
DESKTOP
chmod 644 "$temporary"
mv -f -- "$temporary" "$desktop_file"

echo "Registered VovaCommander from $release_dir"
echo "Launch VovaCommander from the applications menu or pin it to the dock."
