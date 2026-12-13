#include "tooltip_game.hpp"
#include "game_language.hpp"
#include "tooltip_templates.hpp"
#include "tooltip_values.hpp"
#include "core/platform.hpp"
#include <array>
#include <atomic>
#include <cstring>
#include <optional>
#include <utility>

namespace rf::tooltip_game {
namespace {
constexpr std::uint32_t parse_numbers = 0x8c4b50;
constexpr std::uint32_t parse_strings = 0xad7150;
constexpr std::int32_t capitalism_type = 0x325;
constexpr std::size_t type_index_offset = 4;
constexpr std::size_t description_offset = 0xd8;
constexpr std::size_t first_custom_position = 7;

std::uintptr_t executable{};
std::atomic<const TooltipValues*> providers{};
void* original_description{};
void* original_load_help{};
void* original_parse_list{};

template<class T> T at(std::uint32_t rva) noexcept {
    return reinterpret_cast<T>(executable + rva);
}

struct alignas(4) NativeString {
    std::array<std::byte, 20> data;
};
static_assert(sizeof(NativeString) == 20 && sizeof(wchar_t) == 2);

class OwnedString {
    NativeString value_{};
public:
    explicit OwnedString(const NativeString& source) {
        at<void*(__thiscall*)(NativeString*, const NativeString*)>(0x61d590)(&value_, &source);
    }
    explicit OwnedString(const wchar_t* text) {
        at<void*(__thiscall*)(NativeString*, const wchar_t*, int)>(0x61f0d0)(&value_, text, 0);
    }
    ~OwnedString() { at<void(__thiscall*)(NativeString*)>(0x61cf40)(&value_); }
    OwnedString(const OwnedString&) = delete;
    OwnedString& operator=(const OwnedString&) = delete;
    void assign_to(NativeString& target) const {
        at<void*(__thiscall*)(NativeString*, const NativeString*)>(0x61eeb0)(&target, &value_);
    }
};

std::wstring_view text_of(const NativeString& value) {
    std::uint16_t size{};
    std::memcpy(&size, value.data.data() + 8, sizeof(size));
    if (!size) return {};
    const auto text = at<const wchar_t*(__thiscall*)(const NativeString*)>(0x61f0a0)(&value);
    return text ? std::wstring_view(text, size) : std::wstring_view{};
}

struct RestoreString {
    NativeString& target;
    OwnedString saved;
    ~RestoreString() { saved.assign_to(target); }
};

NativeString* __fastcall description(void* self, void*, NativeString* result) {
    const auto original = reinterpret_cast<NativeString*(__thiscall*)(void*, NativeString*)>(original_description);
    const auto object = static_cast<std::byte*>(self);
    std::int32_t type{};
    std::memcpy(&type, object + type_index_offset, sizeof(type));
    if (type != capitalism_type) return original(self, result);

    auto& source = *reinterpret_cast<NativeString*>(object + description_offset);
    std::optional<std::wstring> replacement;
    try { replacement = tooltip_templates::capitalism(text_of(source)); }
    catch (const std::exception& error) { runtime_event(error.what()); }
    if (!replacement) return original(self, result);

    // Let Vanilla populate its two number slots and parse the temporary template.
    const RestoreString restore{source, OwnedString(source)};
    const OwnedString text(replacement->c_str());
    text.assign_to(source);
    return original(self, result);
}

struct ParseContext {
    void* list;
    std::wstring_view key;
};
thread_local const ParseContext* current_help{};
thread_local bool resolving_provider{};

template<class T> struct RestoreValue {
    T& value;
    T saved;
    ~RestoreValue() { value = saved; }
};

void __fastcall load_help(void* scene, void*, void* list, const NativeString* key, int parse) {
    const auto original = reinterpret_cast<void(__thiscall*)(void*, void*, const NativeString*, int)>(
        original_load_help);
    const auto registry = providers.load(std::memory_order_acquire);
    const ParseContext context{list,
        registry && !registry->empty() && key && parse && !resolving_provider ? text_of(*key) : std::wstring_view{}};
    const RestoreValue restore{current_help, std::exchange(current_help, context.key.empty() ? nullptr : &context)};
    original(scene, list, key, parse);
}

class ParseValues {
    std::int32_t* numbers_ = at<std::int32_t*>(parse_numbers) + first_custom_position;
    NativeString* strings_ = at<NativeString*>(parse_strings) + first_custom_position;
    std::array<std::optional<std::int32_t>, 3> saved_numbers_;
    std::array<std::optional<OwnedString>, 3> saved_strings_;
public:
    void apply(const TooltipValues::Values& values) {
        for (std::size_t i = 0; i < saved_numbers_.size(); ++i) {
            if (values.number_present[i]) {
                saved_numbers_[i] = numbers_[i];
                numbers_[i] = values.numbers[i];
            }
            if (values.string_present[i]) {
                saved_strings_[i].emplace(strings_[i]);
                const OwnedString value(values.strings[i].data());
                value.assign_to(strings_[i]);
            }
        }
    }
    ~ParseValues() {
        for (std::size_t i = 0; i < saved_numbers_.size(); ++i) {
            if (saved_numbers_[i]) numbers_[i] = *saved_numbers_[i];
            if (saved_strings_[i]) saved_strings_[i]->assign_to(strings_[i]);
        }
    }
};

void __fastcall parse_list(void* list, void*) {
    const auto original = reinterpret_cast<void(__thiscall*)(void*)>(original_parse_list);
    if (!current_help || current_help->list != list || resolving_provider) return original(list);

    // Resolve providers before borrowing Vanilla's shared slots. This list is the
    // one passed by Scene::load_help_key, including its native verbosity entries.
    const RestoreValue guard{resolving_provider, std::exchange(resolving_provider, true)};
    const auto values = providers.load(std::memory_order_acquire)->resolve(
        current_help->key, game_language::active());
    if (!values) return original(list);
    ParseValues scope;
    scope.apply(*values);
    original(list);
}
}

std::vector<HookRequest> hooks(std::uintptr_t image) {
    executable = image;
    constexpr auto prologue = std::array<std::uint8_t, 5>{0x55, 0x8b, 0xec, 0x6a, 0xff};
    return {
        {"tooltip_bonus_description", 0x2626e0, {prologue.begin(), prologue.end()}, HookKind::inline_hook,
            reinterpret_cast<void*>(description), &original_description},
        {"tooltip_load_help", 0x4bd7f0, {prologue.begin(), prologue.end()}, HookKind::inline_hook,
            reinterpret_cast<void*>(load_help), &original_load_help},
        {"tooltip_parse_list", 0x629650, {prologue.begin(), prologue.end()}, HookKind::inline_hook,
            reinterpret_cast<void*>(parse_list), &original_parse_list},
    };
}

void publish(const TooltipValues& values) noexcept {
    providers.store(&values, std::memory_order_release);
}
}
