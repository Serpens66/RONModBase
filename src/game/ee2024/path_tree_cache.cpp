#include "game/ee2024/path_tree_cache.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <stdexcept>

namespace rf {
namespace {
using Address = std::uintptr_t;
constexpr auto feature = "path_tree_cache";
constexpr std::size_t storage_limit = 128u * 1024 * 1024;
constexpr unsigned tree_slots = 1u << 16;
constexpr unsigned tree_probes = 24;
constexpr unsigned first_capacity = 64;
constexpr Address reusable_record = 1; // Native tree objects are aligned.
std::atomic<PathTreeCache*> active{};

template <class T = Address>
T read(Address address, unsigned offset) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

template <class T>
void write(Address address, unsigned offset, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address + offset), &value, sizeof value);
}

std::uint32_t hash(std::uint32_t key) noexcept {
    key ^= key >> 16;
    key *= 0x7feb352du;
    key ^= key >> 15;
    key *= 0x846ca68bu;
    return key ^ (key >> 16);
}
}

struct PathTreeCache::State {
    struct Slot { Address node{}; std::uint32_t key{}; };
    struct Tree {
        Address address{};
        std::unique_ptr<Slot[]> slots;
        unsigned capacity{}, used{};
        Tree* previous{};
        Tree* next{};
    };

    std::mutex mutex;
    std::array<Tree, tree_slots> trees{};
    Tree* oldest{};
    Tree* newest{};
    std::size_t slot_limit{};
    std::size_t slot_bytes{};
    RONModBasePathTreeCacheStatsV1 stats{sizeof stats};
    std::uint64_t observed_inserts{}, empty_lookups{}, discarded_indexes{}, memory_refusals{};

    explicit State(std::size_t limit)
        : slot_limit(limit ? std::min(limit, storage_limit - sizeof(State)) : storage_limit - sizeof(State)) {}

    static unsigned home(Address tree) noexcept { return hash(tree >> 2) & (tree_slots - 1); }

    Tree* find(Address tree) noexcept {
        if (!tree) return nullptr;
        const auto start = home(tree);
        for (unsigned i = 0; i != tree_probes; ++i) {
            auto& candidate = trees[(start + i) & (tree_slots - 1)];
            if (candidate.address == tree) return &candidate;
            if (!candidate.address) break;
        }
        return nullptr;
    }

    void unlink(Tree& tree) noexcept {
        if (tree.previous) tree.previous->next = tree.next;
        else oldest = tree.next;
        if (tree.next) tree.next->previous = tree.previous;
        else newest = tree.previous;
    }

    void append(Tree& tree) noexcept {
        tree.previous = newest;
        tree.next = nullptr;
        if (newest) newest->next = &tree;
        else oldest = &tree;
        newest = &tree;
    }

    void touch(Tree& tree) noexcept {
        if (&tree == newest) return;
        unlink(tree);
        append(tree);
    }

    void drop(Tree& tree, bool evicted = false) noexcept {
        ++discarded_indexes;
        if (evicted) ++stats.evictions;
        unlink(tree);
        slot_bytes -= tree.capacity * sizeof(Slot);
        tree = {};
        tree.address = reusable_record;
        --stats.indexed_trees;
    }

    Tree& start(Address address) noexcept {
        const auto start = home(address);
        auto* slot = &trees[start];
        for (unsigned i = 0; i != tree_probes; ++i) {
            auto& candidate = trees[(start + i) & (tree_slots - 1)];
            if (candidate.address > reusable_record) continue;
            slot = &candidate;
            break;
        }
        if (slot->address > reusable_record) drop(*slot, true);
        slot->address = address;
        append(*slot);
        ++stats.indexed_trees;
        return *slot;
    }

    static Slot& lookup(Slot* slots, unsigned capacity, std::uint32_t key) noexcept {
        const auto mask = capacity - 1;
        auto index = hash(key) & mask;
        while (slots[index].node && slots[index].key != key) index = (index + 1) & mask;
        return slots[index];
    }

    bool grow(Tree& tree) noexcept {
        const auto capacity = tree.capacity ? tree.capacity * 2 : first_capacity;
        const auto bytes = static_cast<std::size_t>(capacity) * sizeof(Slot);
        if (bytes > slot_limit - tree.capacity * sizeof(Slot)) return false;

        // The cap includes the old and new arrays while a table is being rebuilt.
        while (bytes > slot_limit - slot_bytes && oldest != &tree) drop(*oldest, true);
        auto next = std::unique_ptr<Slot[]>(new (std::nothrow) Slot[capacity]{});
        if (!next) return false;
        for (unsigned i = 0; i != tree.capacity; ++i) {
            const auto& slot = tree.slots[i];
            if (slot.node) lookup(next.get(), capacity, slot.key) = slot;
        }
        slot_bytes += bytes - tree.capacity * sizeof(Slot);
        tree.slots = std::move(next);
        tree.capacity = capacity;
        return true;
    }

    void invalidate(Address address) noexcept {
        std::lock_guard lock(mutex);
        if (auto* tree = find(address)) drop(*tree);
    }

    void record(Address address, std::uint32_t key, bool was_empty) noexcept {
        std::lock_guard lock(mutex);
        ++observed_inserts;
        auto* tree = find(address);
        if (was_empty) {
            if (tree) drop(*tree);
            tree = &start(address);
        }
        if (!tree) return;
        const auto current = read(address, 0x10);
        if (!current || read<std::uint32_t>(current, 0x10) != key || !read(address, 0x0c)) {
            drop(*tree);
            return;
        }
        touch(*tree);
        if (tree->capacity) {
            auto& previous = lookup(tree->slots.get(), tree->capacity, key);
            if (previous.node) {
                previous.node = current;
                return;
            }
        }
        if (tree->used == tree->capacity / 2 && !grow(*tree)) {
            ++memory_refusals;
            drop(*tree, true);
            return;
        }
        lookup(tree->slots.get(), tree->capacity, key) = {current, key};
        ++tree->used;
    }

    // Return 2 only to the adapter to request the original traversal.
    int seek(Address address, std::uint32_t key) noexcept {
        std::lock_guard lock(mutex);
        const auto root = read(address, 0x0c);
        auto* tree = find(address);
        if (!root || !tree) {
            if (!root) ++empty_lookups;
            if (tree) drop(*tree);
            ++stats.native_lookups;
            return 2;
        }
        touch(*tree);
        const auto node = lookup(tree->slots.get(), tree->capacity, key).node;
        const auto parent = node ? read(node, 8) : 0;
        if (node && (read<std::uint32_t>(node, 0x10) != key || (!parent && node != root))) {
            drop(*tree);
            ++stats.native_lookups;
            return 2;
        }
        if (!node || read<std::uint8_t>(node, 0x15)) {
            write(address, 0x10, Address{});
            write(address, 0x14, Address{});
            ++stats.indexed_misses;
            return 0;
        }
        write(address, 0, read(node, 0x0c));
        write(address, 4, key);
        write(address, 0x10, node);
        write(address, 0x14, parent);
        ++stats.indexed_hits;
        return 1;
    }
};

PathTreeCache::PathTreeCache() = default;

PathTreeCache::~PathTreeCache() {
    auto* expected = this;
    active.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

void PathTreeCache::attach(std::size_t slot_limit) {
    if (active.load(std::memory_order_acquire)) throw std::logic_error("Path tree cache already attached");
    state_.reset(new (std::nothrow) State(slot_limit));
    active.store(this, std::memory_order_release);
}

int __fastcall PathTreeCache::seek_hook(void* tree, void*, std::uint32_t key) {
    auto& owner = *active.load(std::memory_order_acquire);
    if (owner.state_) {
        const auto result = owner.state_->seek(reinterpret_cast<Address>(tree), key);
        if (result != 2) return result;
    }
    using Native = int (__thiscall *)(void*, std::uint32_t);
    return reinterpret_cast<Native>(owner.original_seek_)(tree, key);
}

template <unsigned Type>
void __fastcall PathTreeCache::insert_hook(void* tree, void*, std::uint32_t value, std::uint32_t key) {
    auto& owner = *active.load(std::memory_order_acquire);
    const auto address = reinterpret_cast<Address>(tree);
    const bool empty = owner.state_ && !read(address, 0x0c);
    using Native = void (__thiscall *)(void*, std::uint32_t, std::uint32_t);
    reinterpret_cast<Native>(owner.original_insert_[Type])(tree, value, key);
    if (owner.state_) owner.state_->record(address, key, empty);
}

void PathTreeCache::invalidate_hook(safetyhook::Context& context) noexcept {
    auto& owner = *active.load(std::memory_order_acquire);
    if (owner.state_) owner.state_->invalidate(context.ecx);
}

std::vector<HookRequest> PathTreeCache::plans() {
    return {
        {"search_tree_seek", 0x79b90, {0x55,0x8b,0xec,0x8b,0xd1}, HookKind::inline_hook,
         reinterpret_cast<void*>(seek_hook), &original_seek_, feature, "ronmodbase"},
        {"search_tree_queue_insert", 0x79920, {0x55,0x8b,0xec,0x53,0x56}, HookKind::inline_hook,
         reinterpret_cast<void*>(insert_hook<0>), &original_insert_[0], feature, "ronmodbase"},
        {"search_tree_node_insert", 0x79c00, {0x55,0x8b,0xec,0x53,0x56}, HookKind::inline_hook,
         reinterpret_cast<void*>(insert_hook<1>), &original_insert_[1], feature, "ronmodbase"},
        {"search_tree_passability_insert", 0x79ef0, {0x55,0x8b,0xec,0x53,0x56}, HookKind::inline_hook,
         reinterpret_cast<void*>(insert_hook<2>), &original_insert_[2], feature, "ronmodbase"},
        {"search_tree_queue_clear", 0x6db10, {0x56,0x8b,0xf1,0x8b,0x46,0x0c}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_hook), nullptr, feature, "ronmodbase"},
        {"search_tree_node_clear", 0x6db80, {0x56,0x8b,0xf1,0x8b,0x46,0x0c}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_hook), nullptr, feature, "ronmodbase"},
        {"search_tree_passability_clear", 0x6de10, {0x56,0x8b,0xf1,0x8b,0x46,0x0c}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_hook), nullptr, feature, "ronmodbase"},
        {"search_tree_queue_close", 0x53eb0, {0x56,0x8b,0xf1,0x8b,0x46,0x0c}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_hook), nullptr, feature, "ronmodbase"},
        {"search_tree_node_close", 0x53f20, {0x56,0x8b,0xf1,0x8b,0x46,0x0c}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_hook), nullptr, feature, "ronmodbase"},
        {"search_tree_passability_close", 0x54000, {0x56,0x8b,0xf1,0x8b,0x46,0x0c}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_hook), nullptr, feature, "ronmodbase"},
    };
}

bool PathTreeCache::read_stats(RONModBasePathTreeCacheStatsV1& result) noexcept {
    const auto* owner = active.load(std::memory_order_acquire);
    if (!owner || !owner->state_ || result.size != sizeof result) return false;
    auto& state = *owner->state_;
    std::lock_guard lock(state.mutex);
    result = state.stats;
    result.storage_bytes = sizeof(State) + state.slot_bytes;
    return true;
}

bool PathTreeCache::read_stats(RONModBasePathTreeCacheStatsV2& result) noexcept {
    const auto* owner = active.load(std::memory_order_acquire);
    if (!owner || !owner->state_ || result.size != sizeof result) return false;
    auto& state = *owner->state_;
    std::lock_guard lock(state.mutex);
    result = {sizeof result, state.stats, state.observed_inserts, state.empty_lookups,
              state.discarded_indexes, state.memory_refusals, state.slot_bytes};
    result.base.storage_bytes = sizeof(State) + result.table_bytes;
    return true;
}
}
