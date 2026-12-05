# Chess Overlay

A native Windows tool that recognises a chess board on your screen, follows the game move by move, and shows the evaluation and best moves of a local UCI engine (such as Stockfish) as a transparent overlay on top of the board.

It runs entirely on your machine. It only **looks** at the screen through the standard Windows capture API and never clicks, types or reads other programs' memory.

> **Fair play:** Use it to study: analyse your own games afterwards, follow broadcasts or videos, review positions, or play against an offline engine. Using engine help in live games against other people breaks the rules of every chess site (Lichess, Chess.com, …) and gets accounts closed.

## Features

- **Board recognition.** Finds the 8×8 board in any window automatically. You can also click its 4 corners yourself.
- **Your colour is detected automatically** from the starting position, and the board is flipped to match.
- **Move tracking.** Every position seen on screen is checked against the legal moves of the game, so a stray frame cannot be read as a move. The tracker:
  - waits out animations, dragged pieces and site markers (such as Lichess's move dots);
  - catches up on up to 4 missed plies, for example after switching browser tabs;
  - corrects a move it misread earlier;
  - recognises a new game, including a rematch with the colours swapped.
- **Engine analysis** with any local UCI engine:
  - evaluation bar, best move, second-best move and the opponent's threat, shown as arrows on the board;
  - strength set by Skill Level, by fixed depth, or by `UCI_Elo`;
  - adjustable threads and hash size;
  - analysis can be paused.
- **Stockfish is found automatically** when `stockfish.exe` is next to the program, in a subfolder, or in `PATH`.
- **Move list** in standard notation (`Nf3`, `O-O`, `exd6`, `e8=Q+`). You can copy it or save it as PGN.
- **Settings are remembered** in a portable `chess_overlay.ini`: engine, strength, overlay options, window position and the last captured window.
- **Click-through overlay.** The overlay never captures clicks. The program captures the source window itself, so its own arrows never end up in the recognition.

## Requirements

- Windows 10 (version 2004 or newer) or Windows 11
- A UCI engine, for example [Stockfish](https://stockfishchess.org/download/)
- To build: Visual Studio 2022 with the *Desktop development with C++* workload, CMake 3.20 or newer, and the Windows SDK

Dear ImGui is downloaded automatically during the CMake configure step. No other libraries are needed.

## Building

### VS Code (CMake Tools extension)

1. Open the repository folder. The CMake source directory is `cpp/`, as set in `.vscode/settings.json`.
2. Pick a Visual Studio 2022 kit.
3. In the status bar, switch the build variant from **Debug** to **Release**. Debug builds are much slower and can miss moves.
4. Build with **F7**. The program ends up in `build/Release/chess_overlay.exe`.

### Command line

From a *x64 Native Tools Command Prompt for VS 2022*:

```bat
cmake -S cpp -B cpp/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build cpp/build
```

If a `stockfish.exe` sits in the repository root, every build copies it next to `chess_overlay.exe`.

## Usage

1. Put `stockfish.exe` (or another UCI engine) in the same folder as `chess_overlay.exe` and start the program. The engine is found and started automatically. Otherwise choose it in the **Engine** tab.
2. In the **Capture** tab, choose the window that shows the board and click **Start capture**.
3. Show the **starting position**. The board is calibrated from it, and you see *Board ready* in the header.
4. Play or step through the game. Recognised moves appear in the **Moves** tab, and the arrows follow the position.

To share the program, `chess_overlay.exe` plus `stockfish.exe` in one folder is all that is needed.

### Keyboard shortcuts (global)

| Shortcut | Action |
|---|---|
| `Ctrl+Shift+O` | Show / hide the overlay |
| `Ctrl+Shift+P` | Pause / resume the analysis |
| `Ctrl+Shift+R` | New game (back to the starting position) |
| `Ctrl+Shift+Q` | Quit |

### Command-line options

| Option | Meaning |
|---|---|
| `--window <text>` | Start capturing the first window whose title contains `<text>` |
| `--engine <path>` | Use this UCI engine instead of the automatic search |
| `--snapshot <file>` | Save the first captured frame as BMP |
| `--seconds <n>` | Quit after `n` seconds (for smoke tests) |

### Files next to the exe

| File | Contents |
|---|---|
| `chess_overlay.ini` | Saved settings. Delete it, or use *App → Reset to defaults*, to start fresh. |
| `chess_overlay.log` | Tracking log of the current run: calibration, every confirmed move, resyncs, and why tracking was lost. Rewritten on every start. |
| `snapshots/` | Snapshots saved from the *Capture* tab |

## Troubleshooting

- **"Tracking lost":** the picture no longer matches the tracked game.
  - The tracker catches up by itself when it can.
  - Otherwise press **New game** (`Ctrl+Shift+R`) and show the starting position.
  - At the end of a game, result pop-ups covering the board cause this too. The next starting position is recognised automatically.
- **Board not found:** use **Find board again**, or **Click 4 corners** in the *Board* tab to set the board by hand.
- **Wrong colour:** switch off *Detect my colour automatically* and choose *I play Black* by hand.
- **Something else looks wrong:** `chess_overlay.log` lists every tracking decision. When tracking is lost, it also lists each differing square, for example `f3(seen black, expected empty)`.

## How it works

```
Windows.Graphics.Capture (source window only)
  → board detection & calibration from the starting position
  → per-square occupancy (empty / white / black)
  → matching against legal moves (with debounce, take-back and resync)
  → UCI engine on a worker thread
  → Direct2D overlay (layered, click-through window) + Dear ImGui control window
```

| Source file | Role |
|---|---|
| `capture.*` | Window capture into a CPU BGRA buffer |
| `vision.*` | Board detection, calibration, occupancy, move tracking and resync |
| `chess.*` | Board representation, legal move generation, FEN |
| `game_record.*` | Move list, SAN notation, PGN export |
| `uci_engine.*` | Engine process, UCI protocol, Stockfish auto-detection |
| `overlay.*` | Transparent click-through overlay (Direct2D) |
| `settings_window.*` | Control window (Dear ImGui on Direct3D 11) |
| `app_settings.*` | `chess_overlay.ini` load / save |
| `main.cpp` | Main loop that ties everything together |

### Design rules

- **Read-only.** No synthetic input (`SendInput`, `PostMessage` to other apps), no memory reading, no hooks, no network access.
- **Visible.** The overlay is never hidden from screenshots, recordings or screen sharing.

## License

[MIT](LICENSE). Third-party parts keep their own licenses:

- [Dear ImGui](https://github.com/ocornut/imgui) (MIT) is downloaded during the build.
- [Stockfish](https://stockfishchess.org/) (GPLv3) is **not** part of this repository. Download it separately. If you distribute it together with this program, its GPLv3 terms apply to the Stockfish binary, including making its source available.
