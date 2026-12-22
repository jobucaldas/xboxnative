// SPDX-License-Identifier: GPL-3.0-or-later
// Pure shader-dump/trace formatting, mkdirs.txt path planning, present-pacing
// log formatting, frametimes.csv & 10-second stutter summary aggregation, and
// software framebuffer primitives
// No Win32, WinRT or Winsock headers: main.cpp runs every file and OS call
#pragma once

#include "host/d3d12_sm_cap.h"
#include "overlay_menu.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace shader_trace {

// D3D12 shader model cap and trace line formatting
inline std::string format_d3d12_sm_cap(const char* text, size_t bytes) {
    const int minor = d3d12_sm_cap::parse(text, bytes);
    if (minor < 0) return {};
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "6.%d", minor);
    return buf;
}

inline const char* d3d12_sm_cap_label(const char* cap) {
    return (cap && *cap) ? cap : "off";
}

inline std::string format_d3d12_trace_cap(const char* cap) {
    return std::string("d3d12 sm-cap=") + d3d12_sm_cap_label(cap);
}

// D3D11 / D3D12 shader dump payload checks and filename formatting
inline bool valid_dump_payload(const char* name, const void* data, size_t bytes) {
    return name && *name && data && bytes > 0u;
}

inline std::string format_d3d11_dump_filename(const char* stage, uint64_t hash) {
    if (!stage || !*stage) return {};
    char buf[128]{};
    std::snprintf(buf, sizeof(buf), "%s_%016llx.dxbc", stage,
                  static_cast<unsigned long long>(hash));
    return buf;
}

// Present pacing log line matching main.cpp's GuestSurface output
inline std::string format_present_pacing_log(bool enabled, bool syncSet,
                                             uint32_t sync, uint32_t fpscap) {
    if (!enabled) return "present pacing: off";
    std::string desc;
    if (syncSet) desc += "sync=" + std::to_string(sync);
    if (fpscap != 0u) {
        if (!desc.empty()) desc.push_back(' ');
        desc += "fpscap=" + std::to_string(fpscap);
    }
    return "present pacing: " + desc;
}

// QPC present-silence calculation: treats clock skew (now < last) as fresh (0.0)
inline double present_silence_seconds(uint64_t nowTick, uint64_t lastPresentTick,
                                      uint64_t ticksPerSecond, double fallbackSilence) {
    if (ticksPerSecond == 0u) return 0.0;
    if (lastPresentTick == 0u) return fallbackSilence;
    if (nowTick < lastPresentTick) return 0.0;
    return static_cast<double>(nowTick - lastPresentTick) / static_cast<double>(ticksPerSecond);
}

// mkdirs.txt line normalization, rejection counting and relative segment splitting
struct MkdirsPlan {
    std::vector<std::string> paths;
    int rejected = 0;
};

inline bool sanitize_mkdir_line(std::string line, std::string& out, bool& wasEmpty) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
        line.pop_back();
    }
    size_t start = 0;
    while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) ++start;
    line.erase(0, start);
    if (line.empty()) {
        wasEmpty = true;
        out.clear();
        return false;
    }
    wasEmpty = false;
    for (char& ch : line) {
        if (ch == '/') ch = '\\';
    }
    bool bad = line.size() > 240u || line[0] == '\\' ||
               line.find(':') != std::string::npos ||
               line.find("..") != std::string::npos;
    if (!bad) {
        for (char ch : line) {
            const unsigned char c = static_cast<unsigned char>(ch);
            if (c < 32u || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
                bad = true;
                break;
            }
        }
    }
    if (bad) {
        out.clear();
        return false;
    }
    out = std::move(line);
    return true;
}

inline MkdirsPlan plan_mkdirs(const std::string& content) {
    MkdirsPlan plan;
    size_t pos = 0;
    while (pos <= content.size()) {
        size_t end = content.find('\n', pos);
        if (end == std::string::npos) end = content.size();
        const std::string raw = content.substr(pos, end - pos);
        pos = end + 1u;
        std::string normalized;
        bool wasEmpty = false;
        if (sanitize_mkdir_line(raw, normalized, wasEmpty)) {
            plan.paths.push_back(std::move(normalized));
        } else if (!wasEmpty) {
            ++plan.rejected;
        }
    }
    return plan;
}

inline std::vector<std::string> split_rel_segments(const std::string& normalizedRelPath) {
    std::vector<std::string> segs;
    size_t p = 0;
    while (p < normalizedRelPath.size()) {
        size_t q = normalizedRelPath.find('\\', p);
        if (q == std::string::npos) q = normalizedRelPath.size();
        if (q > p) segs.push_back(normalizedRelPath.substr(p, q - p));
        p = q + 1u;
    }
    return segs;
}

// Frame-time CSV formatting and 10-second stutter summary aggregation
struct FrameSample {
    double atMs = 0.0;
    double frameMs = 0.0;
    double presentMs = 0.0;
};

inline std::string format_frametimes_csv(const std::vector<FrameSample>& frames, bool writeHeader) {
    std::string out;
    if (writeHeader) out += "at_ms,frame_ms,present_ms\n";
    char line[96]{};
    for (const auto& f : frames) {
        std::snprintf(line, sizeof(line), "%.1f,%.2f,%.2f\n", f.atMs, f.frameMs, f.presentMs);
        out += line;
    }
    return out;
}

inline double percentile_sorted(const std::vector<double>& sorted, size_t q) {
    if (sorted.empty()) return 0.0;
    const size_t idx = sorted.size() * q / 100u;
    const size_t last = sorted.size() - 1u;
    return sorted[idx < last ? idx : last];
}

struct SampleStats {
    uint32_t n = 0;
    double avg = 0.0;
    double p50 = 0.0;
    double p99 = 0.0;
    double max = 0.0;
    uint32_t over25 = 0;
    uint32_t over50 = 0;
};

inline SampleStats compute_sample_stats(std::vector<double> samples) {
    SampleStats st;
    st.n = static_cast<uint32_t>(samples.size());
    if (samples.empty()) return st;
    std::sort(samples.begin(), samples.end());
    double sum = 0.0;
    for (double x : samples) {
        sum += x;
        if (x > 25.0) ++st.over25;
        if (x > 50.0) ++st.over50;
    }
    st.avg = sum / static_cast<double>(samples.size());
    st.p50 = percentile_sorted(samples, 50u);
    st.p99 = percentile_sorted(samples, 99u);
    st.max = samples.back();
    return st;
}

struct IntervalStats {
    uint32_t n = 0;
    double avg = 0.0;
    double p50 = 0.0;
    double p99 = 0.0;
    uint32_t over25 = 0;
};

inline IntervalStats compute_interval_stats(const std::vector<double>& atMs) {
    IntervalStats out;
    if (atMs.size() < 2u) return out;
    std::vector<double> deltas;
    deltas.reserve(atMs.size() - 1u);
    for (size_t i = 1u; i < atMs.size(); ++i) {
        deltas.push_back(atMs[i] - atMs[i - 1u]);
    }
    const SampleStats st = compute_sample_stats(std::move(deltas));
    out.n = st.n;
    out.avg = st.avg;
    out.p50 = st.p50;
    out.p99 = st.p99;
    out.over25 = st.over25;
    return out;
}

struct FrameWindow {
    double nextFlush = 0.0;
    double nextSummary = 0.0;
    std::vector<FrameSample> samples;

    bool flush_due(double t) const { return t >= nextFlush; }
    void mark_flushed(double t) { nextFlush = t + 2.0; }

    void append(const std::vector<FrameSample>& batch) {
        samples.insert(samples.end(), batch.begin(), batch.end());
    }

    bool build_summary_if_due(double t, unsigned resizes, unsigned lastResizeW,
                              unsigned lastResizeH, unsigned lastResizeCount,
                              unsigned long lastResizeHr, std::string& lineOut) {
        if (t < nextSummary || samples.empty()) return false;
        nextSummary = t + 10.0;

        std::vector<double> frameMs;
        std::vector<double> atMs;
        frameMs.reserve(samples.size());
        atMs.reserve(samples.size());
        double presentSum = 0.0;
        for (const auto& s : samples) {
            frameMs.push_back(s.frameMs);
            atMs.push_back(s.atMs);
            presentSum += s.presentMs;
        }
        const SampleStats fr = compute_sample_stats(std::move(frameMs));
        const IntervalStats pi = compute_interval_stats(atMs);
        const overlay_menu::FrameSummaryArgs args{
            fr.n, fr.avg, fr.p50, fr.p99, fr.max, fr.over25, fr.over50,
            presentSum / static_cast<double>(fr.n),
            pi.n, pi.avg, pi.p50, pi.p99, pi.over25,
            resizes, lastResizeW, lastResizeH, lastResizeCount, lastResizeHr};
        lineOut = overlay_menu::format_frame_summary(args);
        samples.clear();
        return true;
    }
};

// Software framebuffer primitives (BGRA/ARGB32) used by font-fallback paths
inline uint32_t fb_c3(int r, int g, int b) {
    return 0xFF000000u |
           (static_cast<uint32_t>(r & 0xFF) << 16) |
           (static_cast<uint32_t>(g & 0xFF) << 8) |
           static_cast<uint32_t>(b & 0xFF);
}

inline void fb_fill(uint32_t* fb, int width, int height,
                    int x, int y, int w, int h, uint32_t color) {
    if (!fb || width <= 0 || height <= 0 || w <= 0 || h <= 0) return;
    const int x0 = x > 0 ? x : 0;
    const int y0 = y > 0 ? y : 0;
    const int x1 = (x + w) < width ? (x + w) : width;
    const int y1 = (y + h) < height ? (y + h) : height;
    for (int j = y0; j < y1; ++j) {
        uint32_t* row = fb + static_cast<size_t>(j) * static_cast<size_t>(width);
        for (int i = x0; i < x1; ++i) row[i] = color;
    }
}

template <class GlyphTable>
inline void fb_text8(uint32_t* fb, int width, int height, const GlyphTable& font8x8,
                     int x, int y, const std::string& text, int scale, uint32_t color) {
    if (!fb || width <= 0 || height <= 0 || scale <= 0) return;
    for (size_t k = 0; k < text.size(); ++k) {
        unsigned char ch = static_cast<unsigned char>(text[k]);
        if (ch >= 128u) ch = '?';
        for (int r = 0; r < 8; ++r) {
            const unsigned char row = static_cast<unsigned char>(font8x8[ch][r]);
            for (int b = 0; b < 8; ++b) {
                if ((row & static_cast<unsigned char>(1u << b)) != 0u) {
                    fb_fill(fb, width, height,
                            x + static_cast<int>(k) * 8 * scale + b * scale,
                            y + r * scale, scale, scale, color);
                }
            }
        }
    }
}

}  // namespace shader_trace
