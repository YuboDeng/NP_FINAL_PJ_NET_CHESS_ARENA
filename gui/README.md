# Reference desktop GUI
Python 3 / Tkinter UI above the C++17 POSIX client process. No direct socket,
DB or Stockfish access. Linux/WSL with WSLg or X display, python3-tk and
DejaVu fonts. From root: make -C client && python3 gui/app.py.
Connect and login as guest. Open Lobby, Room, Training or Replay. Click-click
or drag-release pieces, choose promotion. Local analysis uses a distinct
C++ board and cannot submit official moves. This toolkit is a prototype
choice, not a mandate for the team's final native C++ GUI.
