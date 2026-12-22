// SPDX-License-Identifier: GPL-3.0-or-later
// Pure parser and validators for LocalState\cmd.txt, cmd2.txt and autotest.txt
// No Win32, WinRT or Winsock headers: main.cpp runs every side effect
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace cmd_parse {

enum class Kind {
    unknown,
    open,
    sleep,
    authcode,
    gdead,
    galive,
    gmenu,
    gquit,
    gforce,
    gfps,
    gtab,
    stacks,
    key,
    gpad,
    gpadseq,
    sort,
    filters,
    search,
    type,
    profile,
    menu,
    pick,
    button,
    view_noop,
};

enum class Button {
    none,
    a,
    b,
    x,
    y,
    up,
    down,
    left,
    right,
    lb,
    rb,
    l3,
};

struct Command {
    Kind kind = Kind::unknown;
    Button button = Button::none;
    uint32_t appid = 0;
    double sleepSec = 0.0;
    int tab = 0;
    std::string arg;
};

// Closed only while the Steam QR screen is visible
inline bool accept_cmd_screen(int screen, int loginScreen, bool steamLoginFlow) {
    return !(screen == loginScreen && steamLoginFlow);
}

// Redact the credential tail after `authcode <store> ` before logging
inline std::string redact_for_log(const std::string& line) {
    if (line.rfind("authcode ", 0) != 0) return line;
    const size_t e = line.find(' ', 9);
    const std::string store = line.substr(9, e == std::string::npos ? std::string::npos : e - 9);
    return "authcode " + store + " <redacted>";
}

// Reject empty names, separators and dots so gpadseq stays inside LocalState\gpadseq
inline bool valid_gpadseq_name(const std::string& name) {
    if (name.empty()) return false;
    return name.find('/') == std::string::npos &&
           name.find('\\') == std::string::npos &&
           name.find('.') == std::string::npos;
}

inline Command parse_command(const std::string& c) {
    Command cmd;
    if (c.rfind("open ", 0) == 0) {
        cmd.kind = Kind::open;
        cmd.appid = static_cast<uint32_t>(std::strtoul(c.c_str() + 5, nullptr, 10));
        return cmd;
    }
    if (c.rfind("sleep ", 0) == 0) {
        cmd.kind = Kind::sleep;
        cmd.sleepSec = std::min(600.0, std::atof(c.c_str() + 6));
        return cmd;
    }
    if (c.rfind("authcode ", 0) == 0) {
        cmd.kind = Kind::authcode;
        cmd.arg = c.substr(9);
        return cmd;
    }
    if (c == "gdead") { cmd.kind = Kind::gdead; return cmd; }
    if (c == "galive") { cmd.kind = Kind::galive; return cmd; }
    if (c == "gmenu") { cmd.kind = Kind::gmenu; cmd.arg = "toggle"; return cmd; }
    if (c == "gquit") { cmd.kind = Kind::gquit; cmd.arg = "quit"; return cmd; }
    if (c == "gforce") { cmd.kind = Kind::gforce; cmd.arg = "force"; return cmd; }
    if (c == "gfps") { cmd.kind = Kind::gfps; cmd.arg = "fps"; return cmd; }
    if (c.rfind("gtab ", 0) == 0) {
        cmd.kind = Kind::gtab;
        cmd.tab = std::atoi(c.c_str() + 5);
        return cmd;
    }
    if (c == "stacks") { cmd.kind = Kind::stacks; return cmd; }
    if (c.rfind("key ", 0) == 0) {
        cmd.kind = Kind::key;
        cmd.arg = c.substr(4);
        return cmd;
    }
    if (c.rfind("gpad ", 0) == 0 || c == "gpad") {
        cmd.kind = Kind::gpad;
        cmd.arg = c.size() > 4 ? c.substr(4) : std::string();
        return cmd;
    }
    if (c.rfind("gpadseq", 0) == 0 && (c.size() == 7 || c[7] == ' ')) {
        cmd.kind = Kind::gpadseq;
        cmd.arg = c.size() > 8 ? c.substr(8) : std::string();
        return cmd;
    }
    if (c == "sort") { cmd.kind = Kind::sort; return cmd; }
    if (c == "filters") { cmd.kind = Kind::filters; return cmd; }
    if (c == "search") { cmd.kind = Kind::search; return cmd; }
    if (c.rfind("type", 0) == 0 && (c.size() == 4 || c[4] == ' ')) {
        cmd.kind = Kind::type;
        cmd.arg = c.size() > 5 ? c.substr(5) : std::string();
        return cmd;
    }
    if (c == "profile") { cmd.kind = Kind::profile; return cmd; }
    if (c == "menu") { cmd.kind = Kind::menu; return cmd; }
    if (c.rfind("pick ", 0) == 0) {
        cmd.kind = Kind::pick;
        cmd.arg = c;
        return cmd;
    }
    if (c == "view") { cmd.kind = Kind::view_noop; return cmd; }

    Button b = Button::none;
    if (c == "press" || c == "a") b = Button::a;
    else if (c == "back" || c == "b") b = Button::b;
    else if (c == "up") b = Button::up;
    else if (c == "down") b = Button::down;
    else if (c == "left") b = Button::left;
    else if (c == "right") b = Button::right;
    else if (c == "lb") b = Button::lb;
    else if (c == "rb") b = Button::rb;
    else if (c == "x") b = Button::x;
    else if (c == "y") b = Button::y;
    else if (c == "l3") b = Button::l3;
    if (b != Button::none) {
        cmd.kind = Kind::button;
        cmd.button = b;
    }
    return cmd;
}

struct ButtonMasks {
    uint32_t a = 0;
    uint32_t b = 0;
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t up = 0;
    uint32_t down = 0;
    uint32_t left = 0;
    uint32_t right = 0;
    uint32_t lb = 0;
    uint32_t rb = 0;
    uint32_t l3 = 0;
};

inline uint32_t button_to_mask(Button btn, const ButtonMasks& m) {
    switch (btn) {
    case Button::a: return m.a;
    case Button::b: return m.b;
    case Button::x: return m.x;
    case Button::y: return m.y;
    case Button::up: return m.up;
    case Button::down: return m.down;
    case Button::left: return m.left;
    case Button::right: return m.right;
    case Button::lb: return m.lb;
    case Button::rb: return m.rb;
    case Button::l3: return m.l3;
    default: return 0;
    }
}

// Count explicit `down` lines in LocalState\autotest.txt (capped at maxCount)
inline unsigned parse_autotest_downs(const std::string& text, unsigned maxCount = 64) {
    unsigned count = 0;
    size_t pos = 0;
    while (pos <= text.size() && count < maxCount) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        if (line == "down" || line == "down\r") ++count;
    }
    return count;
}

}  // namespace cmd_parse
