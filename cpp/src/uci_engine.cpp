#include "uci_engine.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <thread>

namespace co
{

    namespace
    {

        int elo_to_skill(int elo)
        {
            const int clamped = std::clamp(elo, 800, 2850);
            return static_cast<int>(std::lround((clamped - 800) * 20.0 / (2850.0 - 800.0)));
        }

        std::string trim(const std::string &s)
        {
            const size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos)
                return {};
            const size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        std::wstring exe_dir()
        {
            std::wstring buf(MAX_PATH, L'\0');
            for (;;)
            {
                const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
                if (n == 0)
                    return {};
                if (n < buf.size())
                {
                    buf.resize(n);
                    break;
                }
                buf.resize(buf.size() * 2);
            }
            const size_t slash = buf.find_last_of(L"\\/");
            return slash == std::wstring::npos ? std::wstring{} : buf.substr(0, slash);
        }

        bool is_file(const std::wstring &p)
        {
            const DWORD a = GetFileAttributesW(p.c_str());
            return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
        }

        // First "*stockfish*.exe" in dir (exact "stockfish.exe" preferred), or empty.
        std::wstring stockfish_in(const std::wstring &dir)
        {
            if (dir.empty())
                return {};
            if (is_file(dir + L"\\stockfish.exe"))
                return dir + L"\\stockfish.exe";
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((dir + L"\\*stockfish*.exe").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE)
                return {};
            std::wstring found;
            do
            {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    found = dir + L"\\" + fd.cFileName;
                    break;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            return found;
        }

        // dir itself, then its direct subfolders (e.g. an extracted "stockfish\" release zip).
        std::wstring stockfish_near(const std::wstring &dir)
        {
            if (auto p = stockfish_in(dir); !p.empty())
                return p;
            if (dir.empty())
                return {};
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE)
                return {};
            std::wstring found;
            do
            {
                const std::wstring name = fd.cFileName;
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name != L"." && name != L"..")
                {
                    found = stockfish_in(dir + L"\\" + name);
                    if (!found.empty())
                        break;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            return found;
        }

        // Quote the program path so engine paths with spaces work with CreateProcessW.
        std::wstring quoted_command(const std::wstring &cmd)
        {
            if (cmd.empty() || cmd.front() == L'"')
                return cmd;
            return L"\"" + cmd + L"\"";
        }

        // Directory of an absolute engine path (so the engine finds its NNUE files), or empty.
        std::wstring engine_dir(const std::wstring &cmd)
        {
            std::wstring p = cmd;
            if (!p.empty() && p.front() == L'"')
                p = p.substr(1, p.find(L'"', 1) - 1);
            const size_t slash = p.find_last_of(L"\\/");
            if (slash == std::wstring::npos)
                return {};
            const DWORD a = GetFileAttributesW(p.substr(0, slash).c_str());
            return (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) ? p.substr(0, slash)
                                                                                     : std::wstring{};
        }

    } // namespace

    std::wstring find_stockfish()
    {
        if (auto p = stockfish_near(exe_dir()); !p.empty())
            return p;

        std::wstring cwd(MAX_PATH, L'\0');
        const DWORD n = GetCurrentDirectoryW(static_cast<DWORD>(cwd.size()), cwd.data());
        if (n > 0 && n < cwd.size())
        {
            cwd.resize(n);
            if (auto p = stockfish_near(cwd); !p.empty())
                return p;
        }

        wchar_t buf[MAX_PATH]{};
        if (SearchPathW(nullptr, L"stockfish.exe", nullptr, MAX_PATH, buf, nullptr) > 0)
            return buf;
        return {};
    }

    struct UciEngine::Impl
    {
        HANDLE proc_handle = nullptr;
        HANDLE stdin_write = nullptr;
        HANDLE stdout_read = nullptr;

        std::thread worker;
        mutable std::mutex mtx;
        std::condition_variable cv;

        EngineConfig cfg;
        std::string pending_fen;
        bool has_pending = false;
        bool stop_requested = false;
        std::atomic<bool> alive{false};

        AnalysisResult result;
        std::string name;
        std::wstring err;

        void set_error(std::wstring msg)
        {
            std::lock_guard lk(mtx);
            err = std::move(msg);
        }

        bool write_line(const std::string &line)
        {
            if (!stdin_write)
                return false;
            const std::string payload = line + "\n";
            DWORD written = 0;
            return WriteFile(stdin_write, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) != FALSE;
        }

        // Reads one line from stdout_read with timeout; returns false if pipe closed.
        bool read_line(std::string &out, DWORD timeout_ms = 50)
        {
            out.clear();
            if (!stdout_read)
                return false;
            const ULONGLONG deadline = GetTickCount64() + timeout_ms;
            while (GetTickCount64() <= deadline)
            {
                DWORD avail = 0;
                if (!PeekNamedPipe(stdout_read, nullptr, 0, nullptr, &avail, nullptr))
                {
                    return false; // pipe broken / process exited
                }
                if (avail > 0)
                {
                    char ch = 0;
                    DWORD got = 0;
                    while (avail > 0 && ReadFile(stdout_read, &ch, 1, &got, nullptr) && got == 1)
                    {
                        --avail;
                        if (ch == '\n')
                        {
                            if (!out.empty() && out.back() == '\r')
                                out.pop_back();
                            return true;
                        }
                        out.push_back(ch);
                    }
                }
                else
                {
                    Sleep(2);
                }
            }
            return true; // timed out without full line yet
        }

        void apply_uci_options(const EngineConfig &c)
        {
            write_line("setoption name MultiPV value " + std::to_string(std::clamp(c.multipv, 1, 4)));
            write_line("setoption name Threads value " + std::to_string(std::clamp(c.threads, 1, 32)));
            write_line("setoption name Hash value " + std::to_string(std::clamp(c.hash_mb, 16, 4096)));

            if (c.mode == StrengthMode::SkillLevel)
            {
                write_line("setoption name UCI_LimitStrength value false");
                write_line("setoption name Skill Level value " + std::to_string(elo_to_skill(c.elo)));
            }
            else if (c.mode == StrengthMode::UciElo)
            {
                write_line("setoption name UCI_LimitStrength value true");
                write_line("setoption name UCI_Elo value " + std::to_string(std::clamp(c.elo, 800, 3000)));
            }
            else
            {
                write_line("setoption name UCI_LimitStrength value false");
                write_line("setoption name Skill Level value 20");
            }

            // Extra user UCI options ("Name=Value; Name2=Value2")
            std::istringstream ss(c.extra_uci);
            std::string item;
            while (std::getline(ss, item, ';'))
            {
                const size_t eq = item.find('=');
                if (eq != std::string::npos)
                {
                    const std::string k = trim(item.substr(0, eq));
                    const std::string v = trim(item.substr(eq + 1));
                    if (!k.empty() && !v.empty())
                    {
                        write_line("setoption name " + k + " value " + v);
                    }
                }
            }
            write_line("isready");
        }

        void parse_info_line(const std::string &line, AnalysisResult &current)
        {
            std::istringstream iss(line);
            std::string tok;
            int multipv = 1;
            int depth = 0;
            int cp = 0;
            int mate = 0;
            bool has_score = false;
            std::vector<std::string> pv;

            while (iss >> tok)
            {
                if (tok == "multipv")
                {
                    iss >> multipv;
                }
                else if (tok == "depth")
                {
                    iss >> depth;
                }
                else if (tok == "score")
                {
                    std::string kind;
                    iss >> kind;
                    if (kind == "cp")
                    {
                        iss >> cp;
                        mate = 0;
                        has_score = true;
                    }
                    else if (kind == "mate")
                    {
                        iss >> mate;
                        cp = 0;
                        has_score = true;
                    }
                }
                else if (tok == "pv")
                {
                    std::string m;
                    while (iss >> m)
                        pv.push_back(m);
                    break;
                }
            }

            if (pv.empty())
                return;
            if (multipv == 1)
            {
                if (depth > 0)
                    current.depth = depth;
                if (has_score)
                {
                    current.score_cp = cp;
                    current.mate_in = mate;
                }
                current.best_move = Move::from_uci(pv[0]);
                if (pv.size() >= 2)
                    current.threat_move = Move::from_uci(pv[1]);
            }
            else if (multipv == 2)
            {
                current.second_move = Move::from_uci(pv[0]);
            }
        }

        void worker_loop()
        {
            std::string line;
            while (!stop_requested)
            {
                std::string fen_to_run;
                EngineConfig active_cfg;
                {
                    std::unique_lock lk(mtx);
                    cv.wait(lk, [&]
                            { return stop_requested || has_pending; });
                    if (stop_requested)
                        break;
                    fen_to_run = pending_fen;
                    active_cfg = cfg;
                    has_pending = false;
                }

                AnalysisResult cur;
                cur.fen = fen_to_run;
                {
                    std::lock_guard lk(mtx);
                    result = cur;
                }

                write_line("position fen " + fen_to_run);
                if (active_cfg.mode == StrengthMode::Depth)
                {
                    write_line("go depth " + std::to_string(std::clamp(active_cfg.depth, 1, 40)));
                }
                else
                {
                    write_line("go movetime " + std::to_string(std::clamp(active_cfg.movetime_ms, 20, 10000)));
                }

                bool aborted_for_new_fen = false;
                while (!stop_requested)
                {
                    {
                        std::lock_guard lk(mtx);
                        if (has_pending)
                        {
                            aborted_for_new_fen = true;
                            break;
                        }
                    }
                    if (!read_line(line, 25))
                    {
                        alive = false;
                        set_error(L"UCI engine process terminated unexpectedly.");
                        return;
                    }
                    if (line.empty())
                        continue;

                    if (line.rfind("info ", 0) == 0)
                    {
                        parse_info_line(line, cur);
                        std::lock_guard lk(mtx);
                        if (!has_pending)
                            result = cur;
                    }
                    else if (line.rfind("bestmove ", 0) == 0)
                    {
                        std::istringstream iss(line);
                        std::string tag, bm, ponder_tag, pm;
                        iss >> tag >> bm;
                        if (auto parsed = Move::from_uci(bm))
                            cur.best_move = parsed;
                        if ((iss >> ponder_tag >> pm) && ponder_tag == "ponder")
                        {
                            if (auto parsed_p = Move::from_uci(pm))
                                cur.threat_move = parsed_p;
                        }
                        cur.ready = true;
                        std::lock_guard lk(mtx);
                        if (!has_pending)
                            result = cur;
                        break;
                    }
                }

                if (aborted_for_new_fen)
                {
                    write_line("stop");
                    // Drain until bestmove arrives before starting next position
                    const ULONGLONG drain_limit = GetTickCount64() + 500;
                    while (GetTickCount64() < drain_limit && read_line(line, 20))
                    {
                        if (line.rfind("bestmove ", 0) == 0)
                            break;
                    }
                }
            }
        }

        void cleanup_handles()
        {
            if (stdin_write)
            {
                CloseHandle(stdin_write);
                stdin_write = nullptr;
            }
            if (stdout_read)
            {
                CloseHandle(stdout_read);
                stdout_read = nullptr;
            }
            if (proc_handle)
            {
                TerminateProcess(proc_handle, 0);
                CloseHandle(proc_handle);
                proc_handle = nullptr;
            }
        }
    };

    UciEngine::UciEngine() : impl_(std::make_unique<Impl>()) {}
    UciEngine::~UciEngine() { stop(); }

    bool UciEngine::start(const EngineConfig &cfg)
    {
        stop();
        impl_->cfg = cfg;
        impl_->stop_requested = false;
        impl_->has_pending = false;

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE child_out_read = nullptr, child_out_write = nullptr;
        HANDLE child_in_read = nullptr, child_in_write = nullptr;
        if (!CreatePipe(&child_out_read, &child_out_write, &sa, 0) ||
            !CreatePipe(&child_in_read, &child_in_write, &sa, 0))
        {
            impl_->set_error(L"CreatePipe failed for UCI engine.");
            return false;
        }
        SetHandleInformation(child_out_read, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(child_in_write, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdInput = child_in_read;
        si.hStdOutput = child_out_write;
        si.hStdError = child_out_write;

        PROCESS_INFORMATION pi{};
        std::wstring cmd_mutable = quoted_command(cfg.command);
        const std::wstring work_dir = engine_dir(cfg.command);
        const BOOL ok = CreateProcessW(nullptr, cmd_mutable.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, work_dir.empty() ? nullptr : work_dir.c_str(),
                                       &si, &pi);
        CloseHandle(child_out_write);
        CloseHandle(child_in_read);

        if (!ok)
        {
            CloseHandle(child_out_read);
            CloseHandle(child_in_write);
            impl_->set_error(L"Could not launch UCI engine: " + cfg.command);
            return false;
        }

        CloseHandle(pi.hThread);
        impl_->proc_handle = pi.hProcess;
        impl_->stdout_read = child_out_read;
        impl_->stdin_write = child_in_write;

        // Perform UCI handshake
        impl_->write_line("uci");
        std::string line;
        bool got_uciok = false;
        const ULONGLONG deadline = GetTickCount64() + 3000;
        while (GetTickCount64() < deadline && impl_->read_line(line, 100))
        {
            if (line.rfind("id name ", 0) == 0)
            {
                std::lock_guard lk(impl_->mtx);
                impl_->name = trim(line.substr(8));
            }
            else if (line == "uciok")
            {
                got_uciok = true;
                break;
            }
        }

        if (!got_uciok)
        {
            impl_->cleanup_handles();
            impl_->set_error(L"Engine did not respond with uciok.");
            return false;
        }

        impl_->apply_uci_options(cfg);
        impl_->alive = true;
        impl_->set_error({});
        impl_->worker = std::thread([this]
                                    { impl_->worker_loop(); });
        return true;
    }

    void UciEngine::stop()
    {
        if (!impl_)
            return;
        {
            std::lock_guard lk(impl_->mtx);
            impl_->stop_requested = true;
        }
        impl_->cv.notify_all();
        if (impl_->stdin_write)
            impl_->write_line("quit");
        if (impl_->worker.joinable())
            impl_->worker.join();
        impl_->alive = false;
        impl_->cleanup_handles();
    }

    bool UciEngine::running() const { return impl_->alive; }

    void UciEngine::update_config(const EngineConfig &cfg)
    {
        std::lock_guard lk(impl_->mtx);
        impl_->cfg = cfg;
        if (impl_->alive)
            impl_->apply_uci_options(cfg);
    }

    void UciEngine::analyze(const std::string &fen)
    {
        if (!impl_->alive)
            return;
        {
            std::lock_guard lk(impl_->mtx);
            impl_->pending_fen = fen;
            impl_->has_pending = true;
        }
        impl_->cv.notify_one();
    }

    AnalysisResult UciEngine::latest_result() const
    {
        std::lock_guard lk(impl_->mtx);
        return impl_->result;
    }

    std::string UciEngine::engine_name() const
    {
        std::lock_guard lk(impl_->mtx);
        return impl_->name;
    }

    std::wstring UciEngine::last_error() const
    {
        std::lock_guard lk(impl_->mtx);
        return impl_->err;
    }

} // namespace co