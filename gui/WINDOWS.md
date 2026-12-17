# Native Windows x64 client deployment

This branch adds a native Windows build of the official Qt 6 Widgets GUI, not the
legacy SFML client. The server (including SQLite and Stockfish) remains a Linux/WSL
program. TCP and the NDJSON wire format are unchanged. The Linux GUI Makefile is
unchanged; the CMake build chooses the native Winsock implementation only on
Windows. This is a release candidate until CI and physical LAN acceptance pass.

## Download for players

Open the repository **Actions** tab, choose **Windows client release**, and open a
successful run of `feature/windows-client-release`. Download the
`NetChess_Arena_Windows_x64` artifact, extract it, and double-click
`NetChess.exe`. A repository collaborator may download it and share the complete
ZIP privately with ordinary players who do not have repository access. Artifact
downloads require GitHub access and expire.

Players do not need Git, Qt, Make, a compiler, WSL, Stockfish or SQLite. Keep the
EXE and accompanying DLLs/plugins together. Enter the running server's reachable
IPv4 address and default TCP port 8080 in the login form. 127.0.0.1 is not the
remote server address. Use throwaway credentials on a trusted LAN; the protocol
does not use TLS.

## Build locally (developers only)

In MSYS2's UCRT64 shell, from the repository root:

```sh
pacman -Syu
# Reopen the UCRT64 terminal if pacman requests a restart, then repeat -Syu.
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-qt6-base mingw-w64-ucrt-x86_64-nlohmann-json
cmake -S gui -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build/windows --parallel 2
ctest --test-dir build/windows --output-on-failure
bash scripts/package_windows.sh build/windows/arena.exe
```

The output folder is `dist/NetChess_Arena_Windows_x64/`. ZIP that entire folder
for delivery. See the included package and source manifests/license notices;
review redistribution requirements before publishing outside the team.

On the Linux/WSL server machine:

```sh
make server
./server/server 8080
```

Ensure TCP 8080 is reachable from the test PC (Windows host/WSL NAT or mirrored
networking and firewall rules as applicable). Do not expose the unencrypted
test server to the public internet.

## Acceptance checklist

| Check | Evidence |
|---|---|
| Linux existing tests | CI: make test and client TCP framing test |
| Windows compilation | CI: native x64 Qt/MinGW build |
| GUI mock | CI: CTest gui_mock |
| Real TCP framing | CI: CTest net_framing, shared POSIX/Windows test |
| Dependencies | CI: packaged executable --help with clean Windows PATH |
| Clean Windows machine | Manual: unpack, double-click, login form visible |
| Physical LAN | Manual: two separate devices, guest/login, create/join, rated and casual game, spectator, chat |
| AI/data | Manual: training, hint, history/replay, rankings; server-side only |
| Recovery | Manual: brief disconnect/reconnect, no duplicate move, correct position |

The Windows test_gui executable runs the mock only; the existing real-server GUI
fault injection scans POSIX file descriptors and is intentionally retained on
Linux. Windows native TCP is exercised independently by the shared loopback
framing test. Native Windows real-server behavior and clean-PC installation
remain manual acceptance steps, not implied by a successful CI build.
