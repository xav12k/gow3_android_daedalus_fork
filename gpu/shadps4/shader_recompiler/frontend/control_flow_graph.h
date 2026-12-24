// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/intrusive/set.hpp>

#include "common/assert.h"
#include "common/object_pool.h"
#include "common/types.h"
#include "shader_recompiler/frontend/instruction.h"
#include "shader_recompiler/ir/condition.h"

namespace Shader::IR {
class Block;
}

namespace Shader::Gcn {

using Hook =
    boost::intrusive::set_base_hook<boost::intrusive::link_mode<boost::intrusive::normal_link>>;

enum class EndClass {
    Branch,         ///< Block ends with a (un)conditional branch.
    Exit,           ///< Block ends with an exit instruction.
    IndirectBranch, ///< Block ends with an S_SETPC_B64 through a jump table.
};

/// gow3: S_SETPC_B64 through a jump table, resolved at compile time. The idea of reading the table
/// and turning the jump into compares is from shadPS4 PR #5580 (TrapEmAll); the resolver here
/// follows the register values instead of one fixed instruction sequence.
struct JumpTable {
    struct Target {
        u32 pc;
        std::vector<u32> values; ///< Contents of offset_reg that lead to pc.
    };
    struct Load {
        u32 index;     ///< Instruction index of the table read.
        u32 index_reg; ///< SGPR with the byte offset of the table entry.
    };
    u32 offset_reg{};    ///< SGPR that selects the target.
    u32 sample_index{};  ///< offset_reg is read right before this instruction.
    std::optional<Load> load{}; ///< Set when offset_reg comes from a table in shader memory.
    std::vector<Target> targets{}; ///< The last one is taken when no other matches.
};

/// A block represents a linear range of instructions.
struct Block : Hook {
    [[nodiscard]] bool Contains(u32 pc) const noexcept;

    bool operator<(const Block& rhs) const noexcept {
        return begin < rhs.begin;
    }

    u32 begin;
    u32 end;
    u32 begin_index;
    u32 end_index;
    u32 num_predecessors{};
    IR::Condition cond{};
    GcnInst end_inst{};
    EndClass end_class{};
    Block* branch_true{};
    Block* branch_false{};
    IR::Block* ir_block{};
    bool is_dummy{};
    const JumpTable* jump_table{};    ///< gow3: only with EndClass::IndirectBranch.
    std::vector<Block*> table_targets; ///< gow3: blocks of jump_table->targets, same order.
};

class CFG {
    using Label = u32;
    using BlockList = boost::intrusive::set<Block>;
    using iterator = BlockList::iterator;

public:
    /// gow3: code is the shader, guest_code the same shader in guest memory (or null): jump tables
    /// are stored behind the end of the shader.
    explicit CFG(Common::ObjectPool<Block>& block_pool, std::span<const GcnInst> inst_list,
                 std::span<const u32> code = {}, const u32* guest_code = nullptr);

    [[nodiscard]] iterator begin() {
        return blocks.begin();
    }
    [[nodiscard]] iterator end() {
        return blocks.end();
    }

    [[nodiscard]] std::string Dot() const;

    /// gow3: the jump table whose entry is read by this instruction, if any.
    [[nodiscard]] const JumpTable* TableLoadedAt(u32 index) const {
        const auto it = table_loads.find(index);
        return it != table_loads.end() ? it->second : nullptr;
    }

private:
    void EmitLabels();
    void EmitBlocks();
    void LinkBlocks();
    void SplitDivergenceScopes();
    void RemoveUnreachableBlocks();

    void AddLabel(Label address) {
        const auto it = std::ranges::find(labels, address);
        if (it == labels.end()) {
            labels.push_back(address);
        }
    }

    size_t GetIndex(Label label) {
        if (label == 0) {
            return 0ULL;
        }
        const auto it_index = std::ranges::lower_bound(index_to_pc, label);
        ASSERT(it_index != index_to_pc.end() || label > index_to_pc.back());
        return std::distance(index_to_pc.begin(), it_index);
    }

public:
    Common::ObjectPool<Block>& block_pool;
    std::span<const GcnInst> inst_list;
    std::span<const u32> code;
    const u32* guest_code;
    std::map<u32, u32> jump_targets;       ///< gow3: S_SETPC_B64 index -> fixed target.
    std::map<u32, JumpTable> jump_tables;  ///< gow3: S_SETPC_B64 index -> table.
    std::map<u32, const JumpTable*> table_loads;
    std::vector<u32> index_to_pc;
    boost::container::small_vector<Label, 16> labels;
    BlockList blocks;
};

} // namespace Shader::Gcn
