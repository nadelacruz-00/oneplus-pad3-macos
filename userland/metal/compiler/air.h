// SPDX-License-Identifier: BSD-2-Clause-Patent
// The entry point of an AIR module as its metadata describes it. Nothing else reads that metadata.
#pragma once
#include "../shader_abi.h"

#include <llvm/ADT/MapVector.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Metadata.h>
#include <optional>
#include <stdexcept>
#include <vector>

namespace compiler {

// Something this compiler does not translate. The text is one sentence that names it, for the application's NSError.
struct Refusal : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// One input or output of the entry point: a kind, then keys, some followed by integers.
class Item {
public:
    explicit Item(const llvm::MDNode *node, unsigned kindAt) : node(node), kindAt(kindAt) {}
    llvm::StringRef kind() const;                              // without its "air." prefix, like every key
    bool has(llvm::StringRef key) const { return position(key) != 0; }
    int64_t integer(unsigned afterKind) const;
    std::optional<int64_t> value(llvm::StringRef key, unsigned nth = 0) const;
    llvm::StringRef text(llvm::StringRef key) const;
    llvm::StringRef semantic() const;                          // the name that connects a varying of the two stages
    unsigned location() const { return value("location_index").value_or(0); }
    unsigned count() const { return value("location_index", 1).value_or(1); }
    std::string name() const;

private:
    unsigned position(llvm::StringRef key) const;

    const llvm::MDNode *node;
    unsigned kindAt;
};

struct Input : Item {
    Input(const Item &item, llvm::Argument *argument) : Item(item), argument(argument) {}
    llvm::Argument *argument;
};

struct EntryPoint {
    shader::Stage stage;
    llvm::Function *function;
    std::vector<Input> inputs;                         // absent ones left out
    std::vector<std::optional<Item>> outputs;          // by member of the returned structure; empty where absent
    llvm::MapVector<const llvm::Value *, shader::SamplerState> samplers;         // constexpr samplers
    bool earlyFragmentTests = false;
    uint16_t threads[3] = {};                          // [[required_threads_per_threadgroup]]
    unsigned maxTotalThreads = 0;                      // [[max_total_threads_per_threadgroup]]
    unsigned patchVertices = 0;                        // post-tessellation vertex functions: 3 or 4, of the domain
    std::vector<const llvm::Function *> constructors;  // compute the program-scope constants that nothing folded
    std::vector<const llvm::Function *> linked;        // visible functions, by name; a function pointer is a place in here
};

EntryPoint readEntryPoint(llvm::Module &);
bool samplesIntegers(llvm::StringRef function);

}  // namespace compiler
