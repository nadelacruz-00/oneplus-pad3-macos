// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "air.h"

#include <llvm/ADT/APFloat.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>

namespace compiler {
namespace {

llvm::StringRef stringOf(const llvm::Metadata *metadata) {
    auto *string = llvm::dyn_cast_or_null<llvm::MDString>(metadata);
    return string ? string->getString() : llvm::StringRef();
}

// A kind or key without its prefix. The names a shader's author chose stand among them and have none.
llvm::StringRef keyOf(const llvm::Metadata *metadata) {
    auto string = stringOf(metadata);
    return string.consume_front("air.") ? string : llvm::StringRef();
}

const llvm::Metadata *operandOf(const llvm::MDNode *node, unsigned at) { return at < node->getNumOperands() ? node->getOperand(at).get() : nullptr; }

const llvm::MDNode *nodeOf(const llvm::Metadata *metadata) {
    auto *node = llvm::dyn_cast_or_null<llvm::MDNode>(metadata);
    if (!node) throw Refusal("The function's metadata cannot be read");
    return node;
}

// An integer operand, or the value of a global that a function constant initialized.
std::optional<int64_t> integerOf(const llvm::Metadata *metadata) {
    auto *constant = llvm::dyn_cast_or_null<llvm::ConstantAsMetadata>(metadata);
    if (!constant) return std::nullopt;
    const llvm::Constant *value = constant->getValue();
    if (auto *global = llvm::dyn_cast<llvm::GlobalVariable>(value)) value = global->hasInitializer() ? global->getInitializer() : nullptr;
    auto *integer = llvm::dyn_cast_or_null<llvm::ConstantInt>(value);
    return integer ? std::optional(integer->getSExtValue()) : std::nullopt;
}

// The kind follows an input's index and an optional function_constant key; nothing when that constant removed the item.
std::optional<Item> item(const llvm::MDNode *node, unsigned at) {
    if (keyOf(operandOf(node, at)) == "function_constant") {
        auto *value = operandOf(node, at + 1);
        auto *predicate = llvm::dyn_cast_or_null<llvm::MDNode>(value);
        auto present = integerOf(predicate ? operandOf(predicate, 0) : value);
        if (!present.value_or(0)) return std::nullopt;
        at += 2;
    }
    return Item(node, at);
}

float half(uint64_t bits) {
    llvm::APFloat value(llvm::APFloat::IEEEhalf(), llvm::APInt(16, bits & 0xffff));
    bool exact;
    value.convert(llvm::APFloat::IEEEsingle(), llvm::APFloat::rmNearestTiesToEven, &exact);
    return value.convertToFloat();
}

// constexpr sampler: one word, or two since AIR 2.7. Low to high: s, t, r address (3 bits each), mag, min and mip filter (2),
// pixel coordinates (1), compare function (4), anisotropy - 1 (4), LOD minimum and maximum (16-bit float), border colour (2),
// reduction (2); the second word is the LOD bias (16-bit float).
shader::SamplerState samplerState(uint64_t low, uint64_t high) {
    auto field = [&](unsigned at, unsigned width) { return unsigned(low >> at & ((1u << width) - 1)); };
    unsigned border = field(56, 2), mip = field(13, 2);
    auto address = [&](unsigned at) -> uint8_t {
        static constexpr VkSamplerAddressMode modes[] = {VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                         VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT};
        if (field(at, 3) > 3) throw Refusal("A constexpr sampler has an unknown address mode");
        return modes[field(at, 3)];
    };
    auto filter = [&](unsigned at) -> uint8_t {
        static_assert(VK_FILTER_NEAREST == 0 && VK_FILTER_LINEAR == 1 && shader::filterCubic == 2);
        if (field(at, 2) > 2) throw Refusal("A constexpr sampler has an unknown filter");
        return field(at, 2);
    };
    static constexpr VkCompareOp compares[] = {VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_LESS_OR_EQUAL,
                                               VK_COMPARE_OP_GREATER, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_EQUAL,
                                               VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_ALWAYS, VK_COMPARE_OP_NEVER};
    static constexpr VkBorderColor borders[] = {VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
                                                VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE};
    static constexpr VkSamplerReductionMode reductions[] = {VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE, VK_SAMPLER_REDUCTION_MODE_MIN,
                                                            VK_SAMPLER_REDUCTION_MODE_MAX};
    if (field(16, 4) > 8 || border > 2 || field(58, 2) > 2 || mip > 2) throw Refusal("A constexpr sampler has an unknown state");
    shader::SamplerState state{};
    state.addressU = address(0);
    state.addressV = address(3);
    state.addressW = address(6);
    state.magFilter = filter(9);
    state.minFilter = filter(11);
    state.mipmapMode = mip == 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    state.mipmapped = mip != 0;
    state.unnormalized = field(15, 1);
    state.compareOp = compares[field(16, 4)];
    state.maxAnisotropy = field(20, 4) + 1;
    state.lodMin = half(low >> 24);
    state.lodMax = half(low >> 40);
    state.lodBias = half(high);
    state.borderColor = borders[border];
    state.reduction = reductions[field(58, 2)];
    return state;
}

shader::SamplerState samplerState(const llvm::GlobalVariable *global) {
    auto *value = global->hasInitializer() ? global->getInitializer() : nullptr;
    auto word = [](const llvm::Constant *c) {
        auto *integer = llvm::dyn_cast_or_null<llvm::ConstantInt>(c);
        if (!integer) throw Refusal("A constexpr sampler is not constant");
        return integer->getZExtValue();
    };
    if (!value || value->getType()->isIntegerTy(64)) return samplerState(word(value), 0);
    return samplerState(word(value->getAggregateElement(0u)), word(value->getAggregateElement(1u)));
}

void readAttribute(EntryPoint &entry, const llvm::Metadata *metadata) {
    if (stringOf(metadata) == "early_fragment_tests") entry.earlyFragmentTests = true;
    auto *node = llvm::dyn_cast_or_null<llvm::MDNode>(metadata);
    if (!node) return;
    auto key = keyOf(operandOf(node, 0));
    auto number = [&](unsigned at) { return integerOf(operandOf(node, at)).value_or(0); };
    if (key == "work_group_size")
        for (int i = 0; i < 3; ++i) entry.threads[i] = number(1 + i);
    else if (key == "max_work_group_size")
        entry.maxTotalThreads = number(1);
    else if (key == "patch")
        entry.patchVertices = stringOf(operandOf(node, 1)) == "triangle" ? 3 : 4;
}

}  // namespace

llvm::StringRef Item::kind() const { return keyOf(operandOf(node, kindAt)); }

int64_t Item::integer(unsigned afterKind) const { return integerOf(operandOf(node, kindAt + 1 + afterKind)).value_or(0); }

unsigned Item::position(llvm::StringRef key) const {
    for (unsigned i = kindAt + 1; i < node->getNumOperands(); ++i)
        if (keyOf(node->getOperand(i)) == key) return i;
    return 0;
}

std::optional<int64_t> Item::value(llvm::StringRef key, unsigned nth) const {
    unsigned at = position(key);
    return at ? integerOf(operandOf(node, at + 1 + nth)) : std::nullopt;
}

llvm::StringRef Item::text(llvm::StringRef key) const {
    unsigned at = position(key);
    return at ? stringOf(operandOf(node, at + 1)) : llvm::StringRef();
}

llvm::StringRef Item::semantic() const { return stringOf(operandOf(node, kindAt + 1)); }

std::string Item::name() const {
    auto given = text("arg_name");
    return (given.empty() ? kind() : given).str();
}

EntryPoint readEntryPoint(llvm::Module &module) {
    EntryPoint entry;
    const llvm::MDNode *found = nullptr;
    static constexpr std::pair<const char *, shader::Stage> lists[] = {
        {"air.vertex", shader::Stage::Vertex}, {"air.fragment", shader::Stage::Fragment}, {"air.kernel", shader::Stage::Compute}};
    for (auto [name, stage] : lists)
        if (auto *list = module.getNamedMetadata(name); list && list->getNumOperands()) {
            if (found || list->getNumOperands() > 1) throw Refusal("The module has more than one entry point");
            found = list->getOperand(0);
            entry.stage = stage;
        }
    if (!found) throw Refusal("The module has no vertex, fragment or kernel function");
    auto *function = llvm::dyn_cast_or_null<llvm::ValueAsMetadata>(operandOf(found, 0));
    entry.function = function ? llvm::dyn_cast<llvm::Function>(function->getValue()) : nullptr;
    if (!entry.function || entry.function->isDeclaration()) throw Refusal("The entry point has no body");

    for (auto &operand : nodeOf(operandOf(found, 1))->operands()) entry.outputs.push_back(item(nodeOf(operand), 0));
    for (auto &operand : nodeOf(operandOf(found, 2))->operands()) {
        auto *node = nodeOf(operand);
        unsigned index = integerOf(operandOf(node, 0)).value_or(~0u);
        if (index >= entry.function->arg_size()) throw Refusal("The entry point's metadata does not match its parameters");
        if (auto input = item(node, 1)) entry.inputs.emplace_back(*input, entry.function->getArg(index));
    }
    for (unsigned i = 3; i < found->getNumOperands(); ++i) readAttribute(entry, found->getOperand(i));
    if (auto *states = module.getNamedMetadata("air.sampler_states"))
        for (auto *node : states->operands())
            if (auto *value = llvm::dyn_cast_or_null<llvm::ValueAsMetadata>(operandOf(node, 1)))
                if (auto *global = llvm::dyn_cast<llvm::GlobalVariable>(value->getValue())) entry.samplers[global] = samplerState(global);
    if (auto *list = module.getNamedGlobal("llvm.global_ctors"); list && list->hasInitializer())
        for (auto &item : list->getInitializer()->operands())
            if (auto *function = llvm::dyn_cast<llvm::Function>(llvm::cast<llvm::Constant>(item)->getAggregateElement(1)->stripPointerCasts())) entry.constructors.push_back(function);
    if (auto *visible = module.getNamedMetadata("air.visible"))
        for (auto *node : visible->operands())
            if (auto *value = llvm::dyn_cast_or_null<llvm::ValueAsMetadata>(operandOf(node, 0)))
                if (auto *function = llvm::dyn_cast<llvm::Function>(value->getValue()); function && !function->isDeclaration()) entry.linked.push_back(function);
    llvm::sort(entry.linked, [](auto *x, auto *y) { return x->getName() < y->getName(); });
    return entry;
}

bool samplesIntegers(llvm::StringRef function) { return function.starts_with("air.sample_") && (function.contains(".u.") || function.contains(".s.")); }

}  // namespace compiler
