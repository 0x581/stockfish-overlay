// Asynchronous local UCI engine runner via Win32 anonymous pipes (port of engines.py / engine_service.py).
// Starts a local chess engine binary (e.g., stockfish.exe, lc0.exe, maia3-uci) with CREATE_NO_WINDOW,
// configures UCI options (Skill Level / UCI_Elo / Threads / Hash), and returns best + ponder/second move.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX  // keep <windows.h> min/max macros from breaking std::min/std::max
#endif
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "chess.h"

namespace co
{

    enum class StrengthMode : int
    {
        SkillLevel = 0, // Stockfish "Skill Level" (0..20)
        Depth = 1,      // Fixed search depth
        UciElo = 2      // UCI_LimitStrength + UCI_Elo
    };

    struct EngineConfig
    {
        std::wstring command = L"stockfish.exe";
        StrengthMode mode = StrengthMode::SkillLevel;
        int elo = 1500;        // mapped to Skill Level 0..20 or passed as UCI_Elo
        int depth = 12;        // used when mode == Depth
        int movetime_ms = 250; // used when mode != Depth
        int threads = 1;
        int hash_mb = 64;
        int multipv = 2;       // 2 to also capture second-best move
        std::string extra_uci; // semicolon-separated "Name=Value; Name2=Value2"
    };

    struct AnalysisResult
    {
        std::string fen;
        std::optional<Move> best_move;
        std::optional<Move> second_move;
        std::optional<Move> threat_move; // ponder move from PV
        int score_cp = 0;                // centipawns from side-to-move perspective
        int mate_in = 0;                 // != 0 if mate found (positive = winning)
        int depth = 0;
        bool ready = false;
    };

    class UciEngine
    {
    public:
        UciEngine();
        ~UciEngine();
        UciEngine(const UciEngine &) = delete;
        UciEngine &operator=(const UciEngine &) = delete;

        // Starts (or restarts) the engine process and initializes UCI handshake.
        bool start(const EngineConfig &cfg);
        void stop();
        bool running() const;

        // Updates strength / search options on the fly.
        void update_config(const EngineConfig &cfg);

        // Queues a FEN position for asynchronous evaluation (cancels any active search).
        void analyze(const std::string &fen);

        // Retrieves the latest completed or in-progress evaluation result.
        AnalysisResult latest_result() const;

        std::string engine_name() const;
        std::wstring last_error() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    // Looks for a Stockfish binary ("stockfish.exe" or "*stockfish*.exe") next to this program,
    // in its subfolders, in the working directory, then in PATH. Returns the full path or empty.
    std::wstring find_stockfish();

} // namespace co