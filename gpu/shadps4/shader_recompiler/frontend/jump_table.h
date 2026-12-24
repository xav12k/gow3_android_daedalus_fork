// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <span>
#include <vector>
#include "common/types.h"
#include "shader_recompiler/frontend/control_flow_graph.h"
#include "shader_recompiler/frontend/instruction.h"

namespace Shader::Gcn {

/// gow3: finds where S_SETPC_B64 can go. PS4 compilers use it for
///  - long jumps: the program counter plus a constant;
///  - switch statements: an offset read from a table behind the shader is added to the program
///    counter (s_load_dwordx2 or s_load_dword with a register index);
///  - reads of a register chosen at run time: a scaled index is added to the program counter and
///    lands in a row of equally built entries (v_mov_b32 + s_branch).
/// Registers are followed backwards, so the order of the instructions does not matter.
class JumpResolver {
public:
    explicit JumpResolver(std::span<const GcnInst> insts, std::span<const u32> index_to_pc,
                          std::span<const u32> code, const u32* guest_code);

    /// Target of a jump to a constant address.
    std::optional<u32> FixedTarget(u32 setpc) const;
    /// All targets of a jump that depends on a register.
    std::optional<JumpTable> Table(u32 setpc) const;
    /// Writes the code around a jump that was not understood to the log.
    void Report(u32 setpc) const;

private:
    /// Address made of the program counter, constants and at most one unknown register.
    struct Address {
        s64 pc;
        std::optional<u32> offset_reg{};
        u32 add_index{}; ///< Instruction that adds offset_reg.
    };
    /// bias + step * n with n <= max.
    struct Range {
        u32 bias{0};
        u32 step{1};
        std::optional<u32> max{};
    };

    std::optional<u32> FindWriter(u32 index, u32 reg) const;
    std::optional<Address> EvalAddress(u32 index, u32 reg, u32 depth = 0) const;
    Range EvalRange(u32 index, u32 reg, u32 depth = 0) const;
    bool CrossesLabel(u32 from, u32 to) const;
    bool IsInstruction(s64 pc) const;
    std::optional<u32> ReadCode(s64 pc) const;
    bool CollectFromTable(JumpTable& table, s64 base, s64 table_pc, u32 entry_size,
                          const Range& range) const;
    bool CollectDirect(JumpTable& table, s64 base, u32 setpc, const Range& range) const;

    std::span<const GcnInst> insts;
    std::span<const u32> pcs;
    std::span<const u32> code;
    const u32* guest_code;
    std::vector<u32> labels; ///< Sorted targets of the ordinary branches.
};

} // namespace Shader::Gcn
