// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Pure non-WinRT helpers extracted from launch.h:
// JSON escaping and launch payload formatting, PE header inspection,
// Steam Cloud known-hash serialization and status messaging, and diagnostics
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace launch_helpers {

inline uint16_t read_u16le(const unsigned char* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_u32le(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Escapes a string for embedding inside a JSON string literal
inline std::string json_escape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o += '\\';
            o += static_cast<char>(c);
        } else if (c < 32) {
            o += ' ';
        } else {
            o += static_cast<char>(c);
        }
    }
    return o;
}

// Reads IMAGE_FILE_MACHINE_* from a PE header buffer (0 when unreadable or not PE)
inline uint16_t pe_machine_from_header(const unsigned char* h, size_t n) {
    if (!h || n < 0x40 || h[0] != 'M' || h[1] != 'Z') return 0;
    const uint32_t o = read_u32le(h + 0x3c);
    if (o > n || n - o < 6 || std::memcmp(h + o, "PE\0\0", 4) != 0) return 0;
    return read_u16le(h + o + 4);
}

// Returns true when a PE header declares a ".bind" section (SteamStub DRM wrapper)
inline bool pe_has_bind_section(const unsigned char* h, size_t n) {
    if (!h || n < 0x40 || h[0] != 'M' || h[1] != 'Z') return false;
    const uint32_t o = read_u32le(h + 0x3c);
    if (o > n || n - o < 24 || std::memcmp(h + o, "PE\0\0", 4) != 0) return false;
    const uint16_t sections = read_u16le(h + o + 6);
    const uint16_t optional = read_u16le(h + o + 20);
    const size_t table = static_cast<size_t>(o) + 24 + static_cast<size_t>(optional);
    if (table > n) return false;
    const size_t avail = n - table;
    for (uint16_t i = 0; i < sections && static_cast<size_t>(i + 1) * 40 <= avail; ++i) {
        if (std::memcmp(h + table + static_cast<size_t>(i) * 40, ".bind\0", 6) == 0) return true;
    }
    return false;
}

// Parses "<40-hex-sha1>\t<name>\n" lines from cloud_state.txt into raw 20-byte hashes
inline std::map<std::string, std::string> cloud_known_parse(const std::string& text) {
    std::map<std::string, std::string> k;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        const size_t tab = line.find('\t');
        if (tab != 40) continue;
        std::string sha;
        sha.reserve(20);
        for (size_t i = 0; i < 40; i += 2) {
            sha += static_cast<char>(std::strtoul(line.substr(i, 2).c_str(), nullptr, 16));
        }
        k[line.substr(41)] = std::move(sha);
    }
    return k;
}

// Formats raw 20-byte cloud SHA-1 baselines back to "<hex>\t<name>\n" lines
inline std::string cloud_known_format(const std::map<std::string, std::string>& k) {
    std::string text;
    static const char* hex = "0123456789abcdef";
    for (const auto& entry : k) {
        const std::string& name = entry.first;
        const std::string& sha = entry.second;
        if (sha.size() != 20 || name.find('\n') != std::string::npos) continue;
        for (unsigned char c : sha) {
            text += hex[c >> 4];
            text += hex[c & 15];
        }
        text += '\t';
        text += name;
        text += '\n';
    }
    return text;
}

inline std::string cloud_plural(unsigned n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

struct CloudSummary {
    bool ran = false;
    unsigned downloaded = 0;
    unsigned uploaded = 0;
    unsigned newer = 0;
    unsigned conflict = 0;
    unsigned failed = 0;
    std::string why;
};

struct CloudStatusView {
    int phase = 0;
    std::string text;
    int tone = 0;   // 0 dim, 1 ok, 2 attention
};

// Formats the game detail page's cloud status line and tone from download/upload outcomes
inline CloudStatusView cloud_status_describe(bool sync, const CloudSummary& down, const CloudSummary& up,
                                             const std::string& nowTimeText,
                                             const std::string& lastSyncedTimeText,
                                             bool hasLastSynced) {
    if (!down.ran) return {2, "Cloud: not synced (" + down.why + ")", 2};
    const unsigned upConflict = up.ran ? up.conflict : 0u;
    const unsigned conflict = down.conflict > upConflict ? down.conflict : upConflict;
    if (conflict) {
        return {2, "Cloud: " + cloud_plural(conflict, "save differs", "saves differ") +
                   " here and in the cloud. LB: use cloud, RB: keep Xbox", 2};
    }
    if (sync) {
        if (!up.ran) {
            return {2, "Cloud: not synced (" + (up.why.empty() ? std::string("upload skipped") : up.why) + ")", 2};
        }
        const unsigned failed = down.failed + up.failed;
        if (failed) {
            return {2, "Cloud: not synced (" + cloud_plural(failed, "file", "files") + " failed; see the launch log)", 2};
        }
        return {2, "Cloud: synced " + nowTimeText + " (" + std::to_string(down.downloaded) +
                   " down, " + std::to_string(up.uploaded) + " up)", 1};
    }
    if (down.newer) {
        return {2, "Cloud: " + cloud_plural(down.newer, "file is", "files are") + " newer in the cloud", 2};
    }
    if (down.failed) {
        return {2, "Cloud: not synced (" + cloud_plural(down.failed, "file", "files") +
                   " could not be checked; see the launch log)", 2};
    }
    if (hasLastSynced) return {2, "Cloud: synced " + lastSyncedTimeText, 1};
    return {2, "Cloud: up to date", 1};
}

// Splits PE32 guest console output on '\n' and truncates each line to `maxLen` bytes
inline std::vector<std::string> split_tee_lines(const std::string& s, size_t maxLen = 400) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < s.size()) {
        size_t nl = s.find('\n', start);
        if (nl == std::string::npos) nl = s.size();
        std::string row = s.substr(start, nl - start);
        if (row.size() > maxLen) row.resize(maxLen);
        lines.push_back(std::move(row));
        start = nl + 1;
    }
    return lines;
}

// Builds launch_result.json payload shared by normal progress/terminal writes and cancellation
inline std::string launch_result_json(uint32_t appid, const std::string& attempt,
                                      const std::string& timeIso, const std::string& status,
                                      bool terminal, bool ok, int mapped, int total,
                                      bool executed, bool hasExitCode, uint32_t exitCode,
                                      const std::string& lastEvent, const std::string& result) {
    return "{\"appid\":" + std::to_string(appid) +
           ",\"attemptId\":\"" + json_escape(attempt) +
           "\",\"time\":\"" + json_escape(timeIso) +
           "\",\"stage\":\"" + (executed ? "guest-execution" : "loader") +
           "\",\"state\":\"" + json_escape(status) +
           "\",\"terminal\":" + (terminal ? "true" : "false") +
           ",\"ok\":" + (ok ? "true" : "false") +
           ",\"mapped\":" + std::to_string(mapped) +
           ",\"total\":" + std::to_string(total) +
           ",\"gameCodeExecuted\":" + (executed ? "true" : "false") +
           ",\"exitCode\":" + (hasExitCode ? std::to_string(exitCode) : "null") +
           ",\"lastEvent\":\"" + json_escape(lastEvent) +
           "\",\"result\":\"" + json_escape(result) + "\"}\n";
}

// Builds one single-line entry for LocalState\launch_history.log
inline std::string launch_history_line(const std::string& timeIso, uint32_t appid,
                                       const std::string& attempt, const std::string& status,
                                       bool ok, bool executed, int mapped, int total,
                                       const std::string& result) {
    std::string line = timeIso + " appid=" + std::to_string(appid) +
                       " attempt=" + attempt + " state=" + status +
                       " ok=" + (ok ? "1" : "0") +
                       " gameCodeExecuted=" + (executed ? "1" : "0") +
                       " mapped=" + std::to_string(mapped) + "/" + std::to_string(total) +
                       " result=" + result;
    for (char& ch : line) {
        if (ch == '\r' || ch == '\n') ch = ' ';
    }
    line += '\n';
    return line;
}

// Builds LocalState\launch_request.json payload
inline std::string launch_request_json(uint32_t appid, const std::string& attempt,
                                       const std::string& name, const std::string& installDir,
                                       const std::string& timeIso, const std::string& exe,
                                       const std::string& args, const std::string& workingDir,
                                       const std::string& via) {
    return "{\"appid\":" + std::to_string(appid) +
           ",\"attemptId\":\"" + json_escape(attempt) +
           "\",\"name\":\"" + json_escape(name) +
           "\",\"installDir\":\"" + json_escape(installDir) +
           "\",\"time\":\"" + json_escape(timeIso) +
           "\",\"exe\":\"" + json_escape(exe) +
           "\",\"args\":\"" + json_escape(args) +
           "\",\"workingDir\":\"" + json_escape(workingDir) +
           "\",\"via\":\"" + json_escape(via) + "\"}\n";
}

struct FinishPlan {
    std::string result;
    std::string status;
};

inline FinishPlan launch_finish_plan(const std::string& result, bool ok,
                                     const char* explicitStatus,
                                     bool guestExited, bool quitRequested) {
    if (!explicitStatus && guestExited && quitRequested) {
        return {"guest exited after quit request: " + result, "quit"};
    }
    return {result, explicitStatus ? explicitStatus : (ok ? "completed" : "failed")};
}

inline std::string watchdog_timeout_text(bool loaderStarted, const std::string& snapshot) {
    if (loaderStarted) {
        return "watchdog timeout 120 s; last event: " +
               (snapshot.empty() ? std::string("preparing guest loader") : snapshot);
    }
    return "watchdog timeout 600 s preparing Steam before the game started; the game was not started";
}

inline std::string missing_target_text(bool dirEmpty, bool hasInstRoot, const std::string& drivePrefix,
                                       bool driveAbsent, bool payloadBroken,
                                       const std::string& joinedRoot, const std::string& fallbackWhy) {
    if (dirEmpty) return "install directory unknown";
    if (hasInstRoot && driveAbsent) {
        return "the drive holding this game (" + drivePrefix + ") is not connected";
    }
    if (payloadBroken) {
        return "the install files are missing from " + joinedRoot + " (reinstall from the game page)";
    }
    return fallbackWhy.empty() ? std::string("no runnable executable found") : fallbackWhy;
}

inline std::string launch_fault_text(bool noFault, const std::string& fault,
                                     const std::string& failName, const std::string& snapshot) {
    if (noFault) return fault.empty() ? failName : fault;
    return "loader SEH exception; last event: " +
           (snapshot.empty() ? std::string("loader not entered") : snapshot);
}

}  // namespace launch_helpers
