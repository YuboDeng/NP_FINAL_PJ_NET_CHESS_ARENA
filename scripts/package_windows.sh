#!/usr/bin/env bash
# Run from the repository root in MSYS2 UCRT64 after the Windows CMake build.
set -euo pipefail

if [[ "$MSYSTEM" != UCRT64 ]]; then
    echo "Run in the MSYS2 UCRT64 shell." >&2
    exit 1
fi
binary="$(realpath "$1")"
out="dist/NetChess_Arena_Windows_x64"
prefix="/ucrt64"
test -f "$binary"
rm -rf -- "$out"
mkdir -p "$out/licenses"
cp "$binary" "$out/NetChess.exe"

# The executable location may differ between MSYS2 Qt package versions.
deploy=""
for candidate in "$prefix/bin/windeployqt6.exe" "$prefix/bin/windeployqt.exe" \
                 "$prefix/share/qt6/bin/windeployqt.exe" "$prefix/share/qt6/bin/windeployqt6.exe"; do
    if [[ -f "$candidate" ]]; then
        deploy="$candidate"
        break
    fi
done
if [[ -z "$deploy" ]]; then
    deploy="$(find "$prefix" -iname 'windeployqt*.exe' -print -quit)"
fi
test -n "$deploy"
"$deploy" --release --no-translations --dir "$out" "$out/NetChess.exe"

# Qt deploy collects modules/plugins. Also resolve transitive imports of
# MSYS2 DLLs (e.g. ICU, libstdc++, zlib). Never copy Windows system DLLs.
changed=1
while [[ "$changed" -eq 1 ]]; do
    changed=0
    while IFS= read -r -d '' pe; do
        deps="$(objdump -p "$pe" | awk '/DLL Name:/ {print $3}')"
        while IFS= read -r dll; do
            [[ -n "$dll" ]] || continue
            if [[ -f "$prefix/bin/$dll" && ! -f "$out/$dll" ]]; then
                cp "$prefix/bin/$dll" "$out/$dll"
                changed=1
            fi
        done <<< "$deps"
    done < <(find "$out" -type f \( -iname '*.exe' -o -iname '*.dll' \) -print0)
done

cp docs/GAME_RULES.md "$out/GAME_RULES.md"
cp server/third_party/chess/LICENSE "$out/licenses/chess-LICENSE.txt"
if [[ -d "$prefix/share/licenses" ]]; then
    cp -R "$prefix/share/licenses" "$out/licenses/msys2"
fi
pacman -Q > "$out/licenses/msys2-package-manifest.txt"
if [[ -n "${GITHUB_SHA:-}" ]]; then
    # Actions checkout uses this exact revision; Git may be absent in MSYS2.
    printf '%s\n' "$GITHUB_SHA" > "$out/BUILD_COMMIT.txt"
else
    git rev-parse HEAD > "$out/BUILD_COMMIT.txt"
fi
cat > "$out/README.txt" <<'EOF'
NetChess Arena - Windows x64
1. Extract the entire archive to a folder; do not run the EXE inside the ZIP.
2. Double-click NetChess.exe. No compiler, Qt installation, WSL, database,
   or Stockfish installation is required on the player's PC.
3. Enter the server's reachable LAN IPv4 address and TCP port (default 8080).
4. Sign in, register with a throwaway test password, or play as a guest.
   A local default of 127.0.0.1 only works if the server is on this computer.

Keep all DLLs and platform plugins beside the executable.
The server must already be running. The TCP protocol is not encrypted:
use a trusted LAN and do not reuse real account passwords.
The included GAME_RULES.md explains the game and rooms.
BUILD_COMMIT.txt identifies the source revision.
Qt and MSYS2 runtime libraries are third-party components; see licenses/
and https://packages.msys2.org/ and https://www.qt.io/licensing/.
EOF
echo "Packaged: $out"
