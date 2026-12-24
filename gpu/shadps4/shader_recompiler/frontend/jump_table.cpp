// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdio>
#include <utility>
#include "shader_recompiler/frontend/jump_table.h"

namespace Shader::Gcn {

namespace {

constexpr u32 MaxDepth = 16;
constexpr u32 MaxEntries = 256;
constexpr u32 MaxScan = 1024;
constexpr s64 MaxTableDistance = 1024 * 1024;

std::optional<u32> Constant(const InstOperand& op) {
    const u32 field = static_cast<u32>(op.field);
    if (op.field == OperandField::ConstZero) {
        return 0U;
    }
    if (op.field == OperandField::LiteralConst) {
        return op.code;
    }
    if (field >= SignedConstIntPosMin && field <= SignedConstIntPosMax) {
        return op.code - SignedConstIntPosMin + 1;
    }
    if (field >= SignedConstIntNegMin && field <= SignedConstIntNegMax) {
        return static_cast<u32>(-static_cast<s32>(op.code - SignedConstIntNegMin + 1));
    }
    return std::nullopt;
}

/// SGPRs and VCC as one number, the way instructions encode them.
std::optional<u32> Register(const InstOperand& op) {
    switch (op.field) {
    case OperandField::ScalarGPR:
        return op.code;
    case OperandField::VccLo:
    case OperandField::VccHi:
        return static_cast<u32>(op.field);
    default:
        return std::nullopt;
    }
}

bool IsPlainSgpr(u32 reg) {
    return reg <= ScalarGPRMax;
}

bool Writes(const GcnInst& inst, u32 reg) {
    // These have no destination register.
    if (inst.encoding == InstEncoding::SOPC || inst.encoding == InstEncoding::SOPP ||
        inst.opcode == Opcode::S_SETPC_B64) {
        return false;
    }
    return std::ranges::any_of(inst.dst, [&](const InstOperand& dst) {
        const auto first = Register(dst);
        if (!first) {
            return false;
        }
        u32 count = 1;
        if (inst.encoding == InstEncoding::SMRD) {
            count = std::max<u32>(1, inst.control.smrd.count);
        } else if (dst.type == ScalarType::Uint64 || dst.type == ScalarType::Sint64 ||
                   dst.type == ScalarType::Float64) {
            count = 2;
        }
        return reg >= *first && reg < *first + count;
    });
}

} // Anonymous namespace

JumpResolver::JumpResolver(std::span<const GcnInst> insts_, std::span<const u32> index_to_pc,
                           std::span<const u32> code_, const u32* guest_code_)
    : insts{insts_}, pcs{index_to_pc}, code{code_}, guest_code{guest_code_} {
    for (u32 i = 0; i < insts.size(); i++) {
        const GcnInst& inst = insts[i];
        if (inst.opcode != Opcode::S_SETPC_B64 &&
            (inst.IsUnconditionalBranch() || inst.IsConditionalBranch())) {
            labels.push_back(inst.BranchTarget(pcs[i]));
        }
    }
    std::ranges::sort(labels);
}

std::optional<u32> JumpResolver::FindWriter(u32 index, u32 reg) const {
    while (index-- > 0) {
        if (Writes(insts[index], reg)) {
            return index;
        }
    }
    return std::nullopt;
}

bool JumpResolver::CrossesLabel(u32 from, u32 to) const {
    const auto it = std::ranges::upper_bound(labels, pcs[from]);
    return it != labels.end() && *it <= pcs[to];
}

bool JumpResolver::IsInstruction(s64 pc) const {
    return pc >= 0 && pc < s64(pcs.back()) &&
           std::ranges::binary_search(pcs, static_cast<u32>(pc));
}

std::optional<u32> JumpResolver::ReadCode(s64 pc) const {
    if (pc < 0 || (pc & 3) != 0) {
        return std::nullopt;
    }
    const s64 index = pc / 4;
    if (index < s64(code.size())) {
        return code[index];
    }
    if (!guest_code || pc >= s64(code.size_bytes()) + MaxTableDistance) {
        return std::nullopt;
    }
    return guest_code[index];
}

std::optional<JumpResolver::Address> JumpResolver::EvalAddress(u32 index, u32 reg,
                                                               u32 depth) const {
    const auto writer = FindWriter(index, reg);
    if (!writer || depth > MaxDepth) {
        return std::nullopt;
    }
    const GcnInst& inst = insts[*writer];
    switch (inst.opcode) {
    case Opcode::S_GETPC_B64:
        if (Register(inst.dst[0]) != reg) {
            return std::nullopt; // the high half
        }
        return Address{.pc = s64(pcs[*writer]) + inst.length};
    case Opcode::S_MOV_B32:
    case Opcode::S_MOV_B64: {
        const auto source = Register(inst.src[0]);
        if (!source || Register(inst.dst[0]) != reg) {
            return std::nullopt;
        }
        return EvalAddress(*writer, *source, depth + 1);
    }
    case Opcode::S_SUB_U32:
    case Opcode::S_SUB_I32: {
        const auto source = Register(inst.src[0]);
        const auto value = Constant(inst.src[1]);
        if (!source || !value) {
            return std::nullopt;
        }
        auto address = EvalAddress(*writer, *source, depth + 1);
        if (address) {
            address->pc -= static_cast<s32>(*value);
        }
        return address;
    }
    case Opcode::S_ADD_U32:
    case Opcode::S_ADD_I32:
        for (u32 i = 0; i < 2; i++) {
            const auto source = Register(inst.src[i]);
            if (!source) {
                continue;
            }
            const InstOperand& other = inst.src[i ^ 1];
            if (const auto value = Constant(other)) {
                auto address = EvalAddress(*writer, *source, depth + 1);
                if (address) {
                    address->pc += static_cast<s32>(*value);
                }
                return address;
            }
            const auto offset = Register(other);
            if (!offset || !IsPlainSgpr(*offset)) {
                continue;
            }
            auto address = EvalAddress(*writer, *source, depth + 1);
            if (address && !address->offset_reg) {
                address->offset_reg = *offset;
                address->add_index = *writer;
                return address;
            }
        }
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

JumpResolver::Range JumpResolver::EvalRange(u32 index, u32 reg, u32 depth) const {
    const auto writer = FindWriter(index, reg);
    if (!writer || depth > MaxDepth || CrossesLabel(*writer, index)) {
        return {};
    }
    const GcnInst& inst = insts[*writer];
    const auto inner = [&](const InstOperand& op) -> Range {
        const auto source = Register(op);
        return source ? EvalRange(*writer, *source, depth + 1) : Range{};
    };
    // The constant operand of a commutative instruction and the range of the other one.
    const auto split = [&]() -> std::optional<std::pair<u32, Range>> {
        if (const auto value = Constant(inst.src[1])) {
            return std::pair{*value, inner(inst.src[0])};
        }
        if (const auto value = Constant(inst.src[0])) {
            return std::pair{*value, inner(inst.src[1])};
        }
        return std::nullopt;
    };
    const auto limit = [](u32 max) { return Range{.max = max}; };
    switch (inst.opcode) {
    case Opcode::S_MOV_B32:
        return inner(inst.src[0]);
    case Opcode::S_MIN_U32:
    case Opcode::S_MIN_I32:
        if (const auto value = split()) {
            return limit(value->first);
        }
        return {};
    case Opcode::S_AND_B32:
        if (const auto value = split(); value && (value->first & (value->first + 1)) == 0) {
            return limit(value->first);
        }
        return {};
    case Opcode::S_BFE_U32:
        if (const auto field = Constant(inst.src[1])) {
            const u32 width = (*field >> 16) & 0x7F;
            return width < 16 ? limit((1U << width) - 1) : Range{};
        }
        return {};
    case Opcode::S_LSHL_B32:
        if (const auto shift = Constant(inst.src[1]); shift && *shift < 16) {
            Range range = inner(inst.src[0]);
            range.bias <<= *shift;
            range.step <<= *shift;
            return range;
        }
        return {};
    case Opcode::S_MUL_I32:
        if (const auto value = split(); value && value->first != 0 && value->first < 0x10000) {
            Range range = value->second;
            range.bias *= value->first;
            range.step *= value->first;
            return range;
        }
        return {};
    case Opcode::S_ADD_U32:
    case Opcode::S_ADD_I32:
        if (const auto value = split()) {
            Range range = value->second;
            range.bias += value->first;
            return range;
        }
        return {};
    case Opcode::S_SUB_U32:
    case Opcode::S_SUB_I32:
        if (const auto value = Constant(inst.src[1])) {
            Range range = inner(inst.src[0]);
            range.bias -= *value;
            return range;
        }
        return {};
    default:
        return {};
    }
}

static void AddTarget(JumpTable& table, u32 pc, u32 value) {
    const auto it = std::ranges::find(table.targets, pc, &JumpTable::Target::pc);
    if (it != table.targets.end()) {
        it->values.push_back(value);
    } else {
        table.targets.push_back({pc, {value}});
    }
}

bool JumpResolver::CollectFromTable(JumpTable& table, s64 base, s64 table_pc, u32 entry_size,
                                    const Range& range) const {
    const bool scaled = range.step >= entry_size && range.step % entry_size == 0;
    const u32 bias = scaled ? range.bias : 0;
    const u32 step = scaled ? range.step : entry_size;
    const auto max = scaled ? range.max : std::nullopt;
    if (max && *max >= MaxEntries) {
        return false;
    }
    u32 found = 0;
    for (u32 n = 0; n < (max ? *max + 1 : MaxScan) && found < MaxEntries; n++) {
        const u32 value = bias + n * step;
        const auto low = ReadCode(table_pc + static_cast<s32>(value));
        const auto high = entry_size == 8 ? ReadCode(table_pc + static_cast<s32>(value) + 4) : low;
        if (!low || !high) {
            break;
        }
        const s64 offset = entry_size == 8 ? static_cast<s64>(*low | u64(*high) << 32)
                                           : s64(static_cast<s32>(*low));
        // Offsets are smaller than any shader, so this cannot overflow.
        const bool valid = offset > -s64(MaxTableDistance) * 64 &&
                           offset < s64(MaxTableDistance) * 64 && IsInstruction(base + offset);
        if (valid) {
            AddTarget(table, static_cast<u32>(base + offset), value);
            found++;
        } else if (max || (scaled && found == 0)) {
            return false; // not a table of jump offsets
        } else if (found != 0) {
            break; // end of the table
        }
    }
    return found != 0;
}

bool JumpResolver::CollectDirect(JumpTable& table, s64 base, u32 setpc, const Range& range) const {
    const u32 first = pcs[setpc] + insts[setpc].length;
    if (range.max && range.step >= 4) {
        if (*range.max >= MaxEntries) {
            return false;
        }
        for (u32 n = 0; n <= *range.max; n++) {
            const u32 value = range.bias + n * range.step;
            const s64 target = base + static_cast<s32>(value);
            if (!IsInstruction(target)) {
                return false;
            }
            AddTarget(table, static_cast<u32>(target), value);
        }
        return true;
    }
    // No limit known: the entries follow the jump and all but the last end with a branch to the
    // same place.
    std::optional<u32> exit;
    u32 entry = first;
    for (u32 i = setpc + 1; i < insts.size() && table.targets.size() < MaxEntries; i++) {
        const u32 pc = pcs[i];
        if (exit && pc >= *exit) {
            break;
        }
        const GcnInst& inst = insts[i];
        const u32 next = pc + inst.length;
        const bool jumps = inst.opcode == Opcode::S_BRANCH;
        if (jumps && !exit) {
            exit = inst.BranchTarget(pc);
            if (*exit <= pc) {
                return false;
            }
        }
        const bool ends = jumps && inst.BranchTarget(pc) == *exit;
        if (inst.IsTerminateInstruction() && !ends) {
            return false;
        }
        if (ends || (exit && next == *exit)) {
            AddTarget(table, entry, static_cast<u32>(s64(entry) - base));
            entry = next;
        }
    }
    if (!exit || table.targets.size() < 2 || !IsInstruction(*exit)) {
        return false;
    }
    if (range.step >= 4) {
        // A known scale has to fit the entries.
        for (const auto& target : table.targets) {
            if ((target.values.front() - range.bias) % range.step != 0) {
                return false;
            }
        }
    }
    return true;
}

std::optional<u32> JumpResolver::FixedTarget(u32 setpc) const {
    const auto reg = Register(insts[setpc].src[0]);
    if (!reg) {
        return std::nullopt;
    }
    const auto address = EvalAddress(setpc, *reg);
    if (!address || address->offset_reg || !IsInstruction(address->pc)) {
        return std::nullopt;
    }
    return static_cast<u32>(address->pc);
}

std::optional<JumpTable> JumpResolver::Table(u32 setpc) const {
    const auto reg = Register(insts[setpc].src[0]);
    if (!reg) {
        return std::nullopt;
    }
    const auto address = EvalAddress(setpc, *reg);
    if (!address || !address->offset_reg) {
        return std::nullopt;
    }
    JumpTable table{.offset_reg = *address->offset_reg};
    // Read the register at the jump unless the sum has replaced it.
    const auto last_writer = FindWriter(setpc, table.offset_reg);
    table.sample_index =
        last_writer && *last_writer >= address->add_index ? address->add_index : setpc;

    const auto writer = FindWriter(address->add_index, table.offset_reg);
    const GcnInst* load = writer ? &insts[*writer] : nullptr;
    if (load && load->encoding == InstEncoding::SMRD) {
        const u32 entry_size = load->opcode == Opcode::S_LOAD_DWORDX2  ? 8
                               : load->opcode == Opcode::S_LOAD_DWORD ? 4
                                                                      : 0;
        const auto index_reg = Register(load->src[1]);
        if (entry_size == 0 || load->control.smrd.imm || !index_reg || !IsPlainSgpr(*index_reg) ||
            load->dst[0].code != table.offset_reg) {
            return std::nullopt;
        }
        const auto table_base = EvalAddress(*writer, load->src[0].code * 2);
        if (!table_base || table_base->offset_reg) {
            return std::nullopt;
        }
        table.load = {.index = *writer, .index_reg = *index_reg};
        if (!CollectFromTable(table, address->pc, table_base->pc, entry_size,
                              EvalRange(*writer, *index_reg))) {
            return std::nullopt;
        }
    } else if (!CollectDirect(table, address->pc, setpc,
                              EvalRange(address->add_index, table.offset_reg))) {
        return std::nullopt;
    }
    // The target with the most values needs no compare when it comes last.
    std::ranges::stable_sort(table.targets, {},
                             [](const JumpTable::Target& target) { return target.values.size(); });
    return table;
}

void JumpResolver::Report(u32 setpc) const {
    const s64 end = std::min<s64>(pcs[setpc] / 4 + 16, s64(code.size()));
    const s64 begin = std::max<s64>(0, s64(pcs[setpc] / 4) - 48);
    std::fprintf(stderr, "BAD SHADER jump at 0x%x of 0x%x bytes, code from 0x%llx:\n", pcs[setpc],
                 pcs.back(), static_cast<unsigned long long>(begin * 4));
    for (s64 i = begin; i < end; i += 16) {
        char line[16 * 9 + 1]{};
        for (s64 k = i; k < std::min(i + 16, end); k++) {
            std::snprintf(line + (k - i) * 9, 10, " %08x", code[k]);
        }
        std::fprintf(stderr, "BAD SHADER%s\n", line);
    }
}

} // namespace Shader::Gcn
