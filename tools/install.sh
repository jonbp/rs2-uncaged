#!/bin/sh
# Adds the game to your app menu. It is copied to ~/.local; to remove it again: ./install.sh --remove
set -e
here=$(cd "$(dirname "$0")" && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}
app=$data/rs2-recomp
rm -rf "$app"
rm -f "$data/applications/rs2-recomp.desktop" "$data"/icons/hicolor/*/apps/rs2-recomp.png "$data/icons/hicolor/scalable/apps/rs2-recomp.svg"
if [ "$1" = --remove ]; then
    echo "Removed. Your settings, mods and saved games are still in $data/rs2"
    exit
fi
mkdir -p "$app" "$data/applications" "$data/icons/hicolor/scalable/apps"
cp -R "$here/rs2-recomp" "$here/mods" "$here/licenses" "$here/LICENSE" "$app/"
for png in "$here"/icons/*.png; do
    size=$(basename "$png" .png)
    mkdir -p "$data/icons/hicolor/${size}x$size/apps"
    cp "$png" "$data/icons/hicolor/${size}x$size/apps/rs2-recomp.png"
done
cp "$here/icons/icon.svg" "$data/icons/hicolor/scalable/apps/rs2-recomp.svg"
sed "s|^Exec=.*|Exec=\"$app/rs2-recomp\"|" "$here/rs2-recomp.desktop" > "$data/applications/rs2-recomp.desktop"
echo "Installed. Look for Rollcage Stage II in your app menu."
