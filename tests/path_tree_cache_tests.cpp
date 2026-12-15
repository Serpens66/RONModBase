#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/path_tree_cache.hpp"

#include <RoNFixes/path_tree_cache.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
constexpr unsigned seek_rva = 0x79b90;
constexpr unsigned tombstone_rva = 0x287a77;
constexpr unsigned tombstone_resume_rva = 0x287a7e;
constexpr unsigned image_preferred_base = 0x400000;
constexpr unsigned node_count = 96;
constexpr unsigned pool_capacity = node_count + 1;
constexpr unsigned high = 0x80000000;
constexpr unsigned missing = 0x90000007;

struct TreeNode {
    TreeNode* left{};
    TreeNode* right{};
    TreeNode* parent{};
    unsigned payload{};
    unsigned key{};
    std::uint8_t red{};
    std::uint8_t tombstone{};
    std::uint16_t tail{};
    friend bool operator==(const TreeNode&, const TreeNode&) = default;
};

struct Tree {
    unsigned payload{};
    unsigned key{};
    unsigned count{};
    TreeNode* root{};
    TreeNode* cursor{};
    TreeNode* cursor_parent{};
    friend bool operator==(const Tree&, const Tree&) = default;
};

static_assert(sizeof(Tree) == 0x18 && offsetof(Tree, cursor_parent) == 0x14);
static_assert(sizeof(TreeNode) == 0x18 && offsetof(TreeNode, tombstone) == 0x15);

struct Kind {
    unsigned insert, clear, close, delete_children, node_pop, node_push, tree_pop, node_pool, tree_pool;
};

constexpr std::array kinds{
    Kind{0x79920, 0x6db10, 0x53eb0, 0x55160, 0x7a750, 0x553e0, 0x7a2c0, 0x88d820, 0x88d950},
    Kind{0x79c00, 0x6db80, 0x53f20, 0x55200, 0x7a550, 0x55420, 0x7a160, 0x88d870, 0x88d860},
    Kind{0x79ef0, 0x6de10, 0x54000, 0x55340, 0x7a600, 0x55460, 0x7a210, 0x88d8c0, 0x88d880},
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
T load(const void* address) {
    T value{};
    std::memcpy(&value, address, sizeof(value));
    return value;
}

template<class T>
void write_mapped(std::uint8_t* image, unsigned rva, T value) {
    auto* address = image + rva;
    DWORD protection{};
    require(VirtualProtect(address, sizeof(value), PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
            "Could not make a private fixture page writable");
    std::memcpy(address, &value, sizeof(value));
    DWORD previous{};
    require(VirtualProtect(address, sizeof(value), protection, &previous) &&
            FlushInstructionCache(GetCurrentProcess(), address, sizeof(value)),
            "Could not publish private fixture bytes");
}

bool tested_recycler_operand(unsigned rva) {
    const auto contains = [rva](unsigned begin, unsigned size) {
        return rva >= begin && rva - begin < size;
    };
    return std::any_of(kinds.begin(), kinds.end(), [&](const auto& kind) {
        return contains(kind.clear, 0x62) || contains(kind.close, 0x62) ||
            contains(kind.delete_children, 0x9d) || contains(kind.node_pop, 0xa4) ||
            contains(kind.node_push, 0x34) || contains(kind.tree_pop, 0xa6);
    });
}

void rebase_fixture(std::uint8_t* image, const std::uint8_t* file) {
    // Limit relocation writes to the verified native recycler paths. SEC_IMAGE
    // can expose a system relocation delta other than this particular view's base.
    const auto dos = load<IMAGE_DOS_HEADER>(file);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file + dos.e_lfanew);
    const auto* sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(
        reinterpret_cast<const std::uint8_t*>(&nt->OptionalHeader) + nt->FileHeader.SizeOfOptionalHeader);
    const auto* end = sections + nt->FileHeader.NumberOfSections;
    const auto file_at = [&](unsigned rva) {
        const auto* section = std::find_if(sections, end, [rva](const auto& item) {
            return rva >= item.VirtualAddress && rva - item.VirtualAddress < item.SizeOfRawData;
        });
        require(section != end, "Expected RVA has no raw image data");
        return file + section->PointerToRawData + rva - section->VirtualAddress;
    };
    require(nt->OptionalHeader.ImageBase == image_preferred_base, "Unexpected preferred image base");
    constexpr unsigned first_operand = 0x7a56c;
    const auto mapped_delta = load<unsigned>(image + first_operand) - load<unsigned>(file_at(first_operand));
    const auto target_delta = reinterpret_cast<std::uintptr_t>(image) - image_preferred_base;
    const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    const auto* relocations = file_at(directory.VirtualAddress);
    unsigned touched = 0;
    for (unsigned offset = 0; offset < directory.Size;) {
        const auto block = load<IMAGE_BASE_RELOCATION>(relocations + offset);
        require(block.SizeOfBlock >= sizeof(block) && block.SizeOfBlock <= directory.Size - offset,
                "Invalid relocation block in mapped fixture");
        for (auto entry = static_cast<unsigned>(sizeof(block)); entry < block.SizeOfBlock; entry += 2) {
            const auto code = load<std::uint16_t>(relocations + offset + entry);
            const auto rva = block.VirtualAddress + (code & 0x0fff);
            if ((code >> 12) != IMAGE_REL_BASED_HIGHLOW || !tested_recycler_operand(rva)) continue;
            const auto original = load<unsigned>(file_at(rva));
            require(load<unsigned>(image + rva) == original + mapped_delta,
                    "Unexpected original operand in the private image");
            if (mapped_delta != target_delta) write_mapped(image, rva, original + target_delta);
            ++touched;
        }
        offset += block.SizeOfBlock;
    }
    require(touched == 132, "Native recycler relocation footprint changed");
}

__declspec(naked) void return_to_fixture() { __asm ret }

void stop_tombstone(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(return_to_fixture);
}

__declspec(naked) void __cdecl invoke_tombstone(void*, Tree*, TreeNode*) {
    __asm {
        mov eax, [esp+8]
        mov ecx, [esp+12]
        call dword ptr [esp+4]
        ret
    }
}

struct Snapshot {
    int result{};
    Tree tree{};
    std::array<TreeNode, node_count> nodes{};
    std::array<TreeNode*, pool_capacity> pool{};
    unsigned pool_length{};
    friend bool operator==(const Snapshot&, const Snapshot&) = default;
};

using Trace = std::vector<Snapshot>;

class Fixture {
public:
    explicit Fixture(std::uint8_t* image) : image_(image) {}

    void reset(const Kind& kind) {
        kind_ = &kind;
        nodes_ = {};
        trees_ = {};
        node_slots_ = {};
        tree_slots_ = {};
        for (unsigned index = 0; index < nodes_.size(); ++index) node_slots_[index] = &nodes_[index];
        write_mapped(image_, kind.node_pool, node_slots_.data());
        write_mapped(image_, kind.node_pool + 4, pool_capacity);
        write_mapped(image_, kind.node_pool + 8, node_count);
        write_mapped(image_, kind.tree_pool, tree_slots_.data());
        write_mapped(image_, kind.tree_pool + 4, static_cast<unsigned>(tree_slots_.size()));
        write_mapped(image_, kind.tree_pool + 8, 0U);
    }

    Tree& tree(unsigned index = 0) { return trees_[index]; }

    void seed_unknown(Tree& item, unsigned payload, unsigned key) {
        // Model a complete tree that existed when the group attached, without
        // ever passing its root insertion through any hook in this run.
        auto* const root = node_slots_[node_count - 1];
        write_mapped(image_, kind_->node_pool + 8, node_count - 1);
        root->key = key;
        root->payload = payload;
        item = {payload, key, 1, root, root, nullptr};
    }

    int seek(Tree& item, unsigned key) {
        using Native = int (__thiscall *)(Tree*, unsigned);
        return reinterpret_cast<Native>(image_ + seek_rva)(&item, key);
    }

    void insert(Tree& item, unsigned payload, unsigned key) {
        const auto free = load<unsigned>(image_ + kind_->node_pool + 8);
        require(free > 0 && free <= node_count, "Fixture would exhaust the native recycler");
        using Native = void (__thiscall *)(Tree*, unsigned, unsigned);
        reinterpret_cast<Native>(image_ + kind_->insert)(&item, payload, key);
    }

    void erase(Tree& item) {
        require(item.cursor && !item.cursor->tombstone && item.count, "Expected a live native cursor");
        auto* const removed = item.cursor;
        const auto before = item.count;
        invoke_tombstone(image_ + tombstone_rva, &item, removed);
        require(removed->tombstone == 1 && item.count + 1 == before, "Native logical removal did not mark and decrement");
    }

    void clear(Tree& item) { clean(item, kind_->clear); }
    void close(Tree& item) { clean(item, kind_->close); }

    Tree* repop(Tree& item) {
        tree_slots_.front() = &item;
        write_mapped(image_, kind_->tree_pool + 8, 1U);
        using Native = Tree* (__cdecl*)();
        return reinterpret_cast<Native>(image_ + kind_->tree_pop)();
    }

    void capture(Trace& trace, const Tree& item, int result = -1) const {
        trace.push_back({result, item, nodes_, node_slots_, load<unsigned>(image_ + kind_->node_pool + 8)});
    }

private:
    void clean(Tree& item, unsigned rva) {
        using Native = void (__thiscall *)(Tree*);
        reinterpret_cast<Native>(image_ + rva)(&item);
    }

    std::uint8_t* image_;
    const Kind* kind_{};
    std::array<TreeNode, node_count> nodes_{};
    std::array<Tree, 2> trees_{};
    std::array<TreeNode*, pool_capacity> node_slots_{};
    std::array<Tree*, 2> tree_slots_{};
};

RONModBasePathTreeCacheStatsV1 stats() {
    RONModBasePathTreeCacheStatsV1 result{};
    result.size = sizeof(result);
    rf::PathTreeCache::read_stats(result);
    return result;
}

void seek_and_capture(Fixture& fixture, Trace& trace, Tree& tree, unsigned key, int expected) {
    const auto result = fixture.seek(tree, key);
    require(result == expected, "Native seek result differs at a tested key");
    fixture.capture(trace, tree, result);
}

Trace run_sequence(Fixture& fixture, const Kind& kind, bool indexed) {
    fixture.reset(kind);
    Trace trace;
    auto& tree = fixture.tree();

    const auto before_unknown = stats();
    fixture.seed_unknown(tree, 0x13572468, high);
    seek_and_capture(fixture, trace, tree, high, 1);
    fixture.insert(tree, 0xabcdef01, 0xffffffff);
    fixture.capture(trace, tree);
    seek_and_capture(fixture, trace, tree, 0xffffffff, 1);
    seek_and_capture(fixture, trace, tree, missing, 0);
    if (indexed) {
        const auto after_unknown = stats();
        require(after_unknown.native_lookups >= before_unknown.native_lookups + 3 &&
                after_unknown.indexed_hits == before_unknown.indexed_hits &&
                after_unknown.indexed_misses == before_unknown.indexed_misses,
                "A preexisting tree was treated as complete");
    }
    auto* const initial_root = tree.root;
    fixture.clear(tree);
    fixture.capture(trace, tree);
    tree.cursor_parent = initial_root;
    const auto empty = tree;
    seek_and_capture(fixture, trace, tree, high, 0);
    require(tree == empty, "Empty seek changed saved cursor fields");

    const auto before_indexed = stats();
    constexpr std::array keys{0U, 0x7fffffffU, high, high + 1, 0xfffffffeU, 0xffffffffU};
    TreeNode* first_root{};
    for (unsigned index = 0; index < keys.size(); ++index) {
        fixture.insert(tree, 0x76540000 + index, keys[index]);
        if (index == 0) first_root = tree.root;
        fixture.capture(trace, tree);
    }
    require(tree.root && tree.root != first_root, "Native insertion sequence did not rotate the root");
    for (const auto key : keys) {
        seek_and_capture(fixture, trace, tree, key, 1);
        require(tree.cursor && tree.cursor_parent == tree.cursor->parent, "Seek kept a stale parent across rotation");
    }
    seek_and_capture(fixture, trace, tree, missing, 0);
    if (indexed) {
        const auto after_indexed = stats();
        require(after_indexed.indexed_hits >= before_indexed.indexed_hits + keys.size() &&
                after_indexed.indexed_misses >= before_indexed.indexed_misses + 1 &&
                after_indexed.native_lookups == before_indexed.native_lookups,
                "Known-empty initialization did not lead to indexed hits and misses");
    }

    seek_and_capture(fixture, trace, tree, 0, 1);
    auto* const retained_parent = tree.cursor_parent;
    auto* const root = tree.root;
    require(retained_parent != nullptr && retained_parent != root->parent, "Duplicate cursor case lacks a distinct parent");
    const auto before_duplicate = tree.count;
    fixture.insert(tree, 0x13579bdf, root->key);
    fixture.capture(trace, tree);
    require(tree.cursor == root && tree.cursor_parent == retained_parent && tree.count == before_duplicate + 1,
            "Duplicate native insert changed cursor identity, retained parent or count");

    seek_and_capture(fixture, trace, tree, high, 1);
    auto* const tombstone = tree.cursor;
    fixture.erase(tree);
    fixture.capture(trace, tree);
    seek_and_capture(fixture, trace, tree, high, 0);
    require(tree.cursor == nullptr && tree.cursor_parent == nullptr, "Tombstone seek did not clear the cursor");
    fixture.insert(tree, 0x2468ace0, high);
    fixture.capture(trace, tree);
    require(tree.cursor == tombstone && !tombstone->tombstone, "Reactivation allocated a different node");
    seek_and_capture(fixture, trace, tree, high, 1);

    auto* const prior_root = tree.root;
    const auto old_root_key = prior_root->key;
    fixture.clear(tree);
    fixture.capture(trace, tree);
    fixture.insert(tree, 0x10101010, 0x10203040);
    fixture.capture(trace, tree);
    require(tree.root == prior_root, "Native node recycler did not reuse the previous root address");
    seek_and_capture(fixture, trace, tree, old_root_key, 0);
    seek_and_capture(fixture, trace, tree, 0x10203040, 1);
    fixture.erase(tree);
    fixture.capture(trace, tree);
    require(tree.count == 0 && tree.root == prior_root, "Logical zero unexpectedly reset the native tree");
    fixture.insert(tree, 0x90909090, 0x80000022);
    fixture.capture(trace, tree);
    seek_and_capture(fixture, trace, tree, 0x10203040, 0);
    seek_and_capture(fixture, trace, tree, 0x80000022, 1);
    fixture.insert(tree, 0x32323232, 0x10203040);
    fixture.capture(trace, tree);
    require(tree.cursor == prior_root, "Logical zero discarded the prior structural node");
    seek_and_capture(fixture, trace, tree, 0x10203040, 1);

    auto* const reused = tree.root;
    fixture.close(tree);
    fixture.capture(trace, tree);
    tree.cursor_parent = reused;
    const auto prior_payload = tree.payload;
    const auto prior_key = tree.key;
    require(fixture.repop(tree) == &tree && tree.cursor_parent == reused &&
            tree.payload == prior_payload && tree.key == prior_key,
            "Native tree pop did not return the same address with its saved fields");
    fixture.capture(trace, tree);
    seek_and_capture(fixture, trace, tree, high, 0);
    fixture.insert(tree, 0x42424242, 0x10203040);
    fixture.capture(trace, tree);
    require(tree.root == reused, "Reused tree did not receive the last recycled root node");
    seek_and_capture(fixture, trace, tree, 0x10203040, 1);
    seek_and_capture(fixture, trace, tree, 0x80000022, 0);
    fixture.close(tree);
    fixture.capture(trace, tree);
    return trace;
}

enum class GrowthMode { vanilla, indexed, denied };

Trace run_growth(Fixture& fixture, GrowthMode mode) {
    fixture.reset(kinds.front());
    Trace trace;
    auto& tree = fixture.tree();
    const auto initial = stats();
    // These keys, including the absent key, hash to slot zero at 64, 128 and
    // 256 slots. Interleave them so old probe chains survive both rehashes.
    constexpr std::array colliding{0U, high + 0x24d, 0x200U, high + 0x398,
                                   0x312U, high + 0x437, 0x5c4U};
    constexpr unsigned colliding_miss = high + 0x4c8;
    std::array<unsigned, 80> keys{};
    for (unsigned index = 0; index < keys.size(); ++index) {
        const auto key = index % 12 == 0 ? colliding[index / 12] :
            0x10000U + index + ((index & 1) ? high : 0);
        keys[index] = key;
        fixture.insert(tree, 0x12340000 + index, key);
        const auto count = index + 1;
        if (count != 32 && count != 33 && count != 64 && count != 65 && count != keys.size()) continue;

        const auto before = stats();
        for (unsigned found = 0; found < count; ++found) {
            seek_and_capture(fixture, trace, tree, keys[found], 1);
            require(tree.payload == 0x12340000 + found && tree.cursor_parent == tree.cursor->parent,
                    "Rehashed search returned the wrong payload or parent");
        }
        seek_and_capture(fixture, trace, tree, colliding_miss, 0);

        const auto after = stats();
        if (mode == GrowthMode::indexed || (mode == GrowthMode::denied && count == 32)) {
            const unsigned slot_bytes = count <= 32 ? 512 : count <= 64 ? 1024 : 2048;
            require(after.indexed_trees == 1 && after.storage_bytes == initial.storage_bytes + slot_bytes &&
                    after.evictions == initial.evictions && after.native_lookups == before.native_lookups &&
                    after.indexed_hits == before.indexed_hits + count &&
                    after.indexed_misses == before.indexed_misses + 1,
                    "Rehash lost a complete index or used native traversal unexpectedly");
        } else if (mode == GrowthMode::denied) {
            require(after.indexed_trees == 0 && after.storage_bytes == initial.storage_bytes &&
                    after.evictions == initial.evictions + 1 &&
                    after.native_lookups == before.native_lookups + count + 1 &&
                    after.indexed_hits == before.indexed_hits && after.indexed_misses == before.indexed_misses,
                    "Denied growth did not discard the index and retain native traversal");
        }
    }
    fixture.close(tree);
    fixture.capture(trace, tree);
    return trace;
}

void run_eviction(Fixture& fixture) {
    fixture.reset(kinds.front());
    auto& first = fixture.tree();
    auto& second = fixture.tree(1);
    const auto before = stats();
    fixture.insert(first, 1111, high);
    require(fixture.seek(first, high) == 1 && first.payload == 1111, "First retained index seek failed");
    fixture.insert(second, 2222, 0xffffffff);
    const auto pressure = stats();
    require(pressure.storage_bytes >= before.storage_bytes &&
            pressure.storage_bytes - before.storage_bytes <= 512 && pressure.indexed_trees == 1 &&
            pressure.evictions > before.evictions, "Small cache limit did not evict an index");
    require(fixture.seek(first, high) == 1 && first.payload == 1111 && first.cursor_parent == nullptr &&
            fixture.seek(first, missing) == 0 && first.cursor == nullptr && first.cursor_parent == nullptr,
            "An evicted index changed native hit or miss state");
    const auto fallback = stats();
    require(fallback.native_lookups >= pressure.native_lookups + 2, "Evicted tree did not use native fallback");
    require(fixture.seek(second, 0xffffffff) == 1 && second.payload == 2222,
            "Retained second index returned a foreign node");
    fixture.close(first);
    fixture.close(second);
}

void cancelled_group(rf::HookManager& manager, rf::PathTreeCache& cache, std::uint8_t* image) {
    auto plans = cache.plans();
    require(plans.size() == 10, "Shared cache must own all seek/insert/clear/close sites");
    const auto blocked = std::find_if(plans.begin(), plans.end(), [](const auto& item) { return item.rva == kinds.back().close; });
    require(blocked != plans.end(), "Shared cache does not guard the integer close site");
    auto competitor = *blocked;
    competitor.kind = rf::HookKind::guard;
    competitor.destination = nullptr;
    competitor.original_out = nullptr;
    manager.install_additional("occupied tree cache span", std::span(&competitor, 1));
    cache.attach();
    bool rejected = false;
    try { manager.install_additional("cancelled tree cache", plans); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected && !manager.has_group("cancelled tree cache"), "A conflicting tree cache was partially installed");
    for (const auto& site : plans)
        require(std::equal(site.expected.begin(), site.expected.end(), image + site.rva),
                "A cancelled tree cache changed native bytes");
    require(manager.remove("occupied tree cache span"), "Could not remove the competing fixture claim");
}

void require_rollback(const auto& plans, const std::uint8_t* image) {
    for (const auto& site : plans)
        require(std::equal(site.expected.begin(), site.expected.end(), image + site.rva),
                "Tree cache rollback did not restore native bytes");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original Steam EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(file.get() && file.get() != INVALID_HANDLE_VALUE, "Could not open fixture executable");
        const rf::Handle mapped(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        const rf::Handle raw(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
        require(mapped && raw, "Could not create fixture mappings");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapped.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        const std::unique_ptr<std::uint8_t, decltype(unmap)> source(
            static_cast<std::uint8_t*>(MapViewOfFile(raw.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(image && source, "Could not map fixture images");
        rebase_fixture(image.get(), source.get());

        Fixture fixture(image.get());
        const rf::HookRequest tombstone_probe{"observe native tree tombstone", tombstone_resume_rva,
            {0x8b, 0xc3, 0x8b, 0x4d, 0xf4}, rf::HookKind::mid_hook, reinterpret_cast<void*>(stop_tombstone)};
        rf::HookManager manager(image.get(), identity.image_size);
        manager.install("fixture tombstone probe", std::span(&tombstone_probe, 1));
        std::array<Trace, kinds.size()> vanilla;
        for (unsigned index = 0; index < kinds.size(); ++index)
            vanilla[index] = run_sequence(fixture, kinds[index], false);
        const auto vanilla_growth = run_growth(fixture, GrowthMode::vanilla);

        {
            rf::PathTreeCache cancelled;
            rf::HookManager cache_manager(image.get(), identity.image_size);
            cancelled_group(cache_manager, cancelled, image.get());
        }
        {
            rf::PathTreeCache cache;
            rf::HookManager cache_manager(image.get(), identity.image_size);
            const auto plans = cache.plans();
            cache.attach();
            cache_manager.install("shared path tree cache", plans);
            require(cache_manager.count() == plans.size() && cache_manager.recheck() == 0,
                    "Path tree hook group did not install intact");
            for (unsigned index = 0; index < kinds.size(); ++index)
                require(run_sequence(fixture, kinds[index], true) == vanilla[index],
                        "Indexed seek diverged from native tree, node or recycler state");
            require(run_growth(fixture, GrowthMode::indexed) == vanilla_growth,
                    "Cache growth changed the native differential baseline");
            RONModBasePathTreeCacheStatsV2 extended{sizeof extended};
            require(rf::PathTreeCache::read_stats(extended) && extended.observed_inserts &&
                    extended.discarded_indexes && extended.empty_lookups &&
                    extended.empty_lookups <= extended.base.native_lookups && !extended.memory_refusals,
                    "Extended statistics lost insert, empty seek or invalidation events");
            const auto baseline = stats();
            require(extended.base.size == sizeof baseline && extended.base.indexed_hits == baseline.indexed_hits &&
                    extended.base.indexed_misses == baseline.indexed_misses &&
                    extended.base.native_lookups == baseline.native_lookups &&
                    extended.base.storage_bytes == baseline.storage_bytes &&
                    extended.base.storage_bytes > extended.table_bytes,
                    "V2 statistics changed the V1 snapshot contract");
            require(cache_manager.remove("shared path tree cache"), "Cache group rollback failed");
            require_rollback(plans, image.get());
        }
        {
            rf::PathTreeCache bounded;
            rf::HookManager cache_manager(image.get(), identity.image_size);
            const auto plans = bounded.plans();
            bounded.attach(512);
            cache_manager.install("bounded path tree cache", plans);
            run_eviction(fixture);
            require(run_growth(fixture, GrowthMode::denied) == vanilla_growth,
                    "Denied cache growth changed the native differential baseline");
            RONModBasePathTreeCacheStatsV2 extended{sizeof extended};
            require(rf::PathTreeCache::read_stats(extended) && extended.memory_refusals &&
                    extended.table_bytes <= 512 && extended.discarded_indexes >= extended.base.evictions,
                    "Extended statistics did not report bounded table growth and reclamation");
            extended.size = 0;
            const auto preserved = extended.memory_refusals;
            require(!rf::PathTreeCache::read_stats(extended) && extended.memory_refusals == preserved,
                    "Invalid extended snapshot size changed the output");
            require(cache_manager.remove("bounded path tree cache"), "Bounded cache rollback failed");
            require_rollback(plans, image.get());
        }
        for (unsigned index = 0; index < kinds.size(); ++index)
            require(run_sequence(fixture, kinds[index], false) == vanilla[index],
                    "Rollback changed the native differential baseline");
        require(manager.remove("fixture tombstone probe") && manager.count() == 0, "Fixture rollback failed");
        require_rollback(std::span(&tombstone_probe, 1), image.get());
        std::cout << "PASS native tree cache differential, unsigned keys, cursor and parent, rotation and reuse\n"
                  << "PASS two native-equivalent rehashes, denied growth and live-tree fallback\n"
                  << "PASS incomplete index, tombstone/reactivation, eviction, conflict and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

