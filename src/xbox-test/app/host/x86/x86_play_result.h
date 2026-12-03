// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>
#include "../../gap_summary.h"

namespace x86 {
struct PlayResult {
    bool loaded = false;        // the PE32 image mapped and its imports were bound
    bool finished = false;      // the guest called ExitProcess (or its entry returned)
    uint32_t exit_code = 0;
    uint64_t instructions = 0;
    bool dbt_enabled = false;
    std::string dbt_reason;
    uint64_t translated_blocks = 0, interpreted_blocks = 0;
    std::string fault;          // empty when finished; else the Fault text
    std::string fault_kind;     // AccessViolation, Unsupported, UnresolvedImport, ...
    uint32_t fault_eip = 0;
    uint32_t base = 0, entry = 0;
    uint8_t peb_being_debugged = 0;
    uint32_t peb_nt_global_flag = 0;
    unsigned imports = 0, bound = 0, relocations = 0;
    std::vector<std::string> unresolved;   // "dll!symbol", in IAT order
    std::vector<std::tuple<std::string,std::string,gap_summary::Outcome>> gap_imports;
};
} // namespace x86
