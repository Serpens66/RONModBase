#include "tooltip_game.hpp"
#include "game_language.hpp"
#include "tooltip_values.hpp"
#include "tooltip_bindings.hpp"
#include "hooks/xml_path.hpp"
#include "core/platform.hpp"
#include <array>
#include <atomic>
#include <cstring>
#include <intrin.h>
#include <memory>
#include <optional>
#include <utility>

namespace rf::tooltip_game {
namespace {
constexpr std::uint32_t parse_numbers = 0x8c4b50;
constexpr std::uint32_t parse_strings = 0xad7150;
constexpr std::size_t first_custom_position = 7;
// Scene::set_help_type clears the list before this call. Other native callers
// may add help to an already formatted list and retain their original parse flag.
constexpr std::uint32_t scene_main_help_return = 0x4bfa9d;

std::uintptr_t executable{};
std::atomic<const TooltipValues*> providers{};
std::atomic<std::shared_ptr<const tooltip_bindings::File>> xml_bindings;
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

struct ParseContext {
    void* list;
    std::wstring_view key;
    const TooltipValues* registry;
    const tooltip_bindings::Slots* bindings;
    bool native_parse;
};
thread_local const ParseContext* current_help{};
thread_local bool resolving_provider{};

template<class T> struct RestoreValue {
    T& value;
    T saved;
    ~RestoreValue() { value = saved; }
};

bool unit_help(std::wstring_view key) noexcept {
    constexpr std::wstring_view prefix = L"UNITS/";
    return key.size() > prefix.size() && CompareStringOrdinal(key.data(), static_cast<int>(prefix.size()),
        prefix.data(), static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
}

void __fastcall load_help(void* scene, void*, void* list, const NativeString* key, int parse) {
    const auto original = reinterpret_cast<void(__thiscall*)(void*, void*, const NativeString*, int)>(
        original_load_help);
    const auto registry = providers.load(std::memory_order_acquire);
    const auto bindings = xml_bindings.load(std::memory_order_acquire);
    const auto name = key && !resolving_provider && (bindings || (registry && !registry->empty())) ?
        text_of(*key) : std::wstring_view{};
    const auto xml = bindings && !name.empty() ? bindings->find(name) : nullptr;
    const bool registered = registry && !name.empty() && registry->contains(name);
    const bool main_help = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == executable + scene_main_help_return;
    const bool force_parse = main_help && (xml || (registered && unit_help(name)));
    const bool inject = (xml || registered) && (parse || force_parse);
    const ParseContext context{list, name, registered ? registry : nullptr, xml, parse != 0};
    const RestoreValue restore{current_help, std::exchange(current_help, inject ? &context : nullptr)};
    original(scene, list, key, inject && !parse ? 1 : parse);
}

TooltipValues::Values resolve_values(const ParseContext& context) {
    auto values = context.registry ? context.registry->resolve(context.key, game_language::active())
                                      .value_or(TooltipValues::Values{}) : TooltipValues::Values{};
    if (context.bindings) tooltip_bindings::fill_unclaimed(values, *context.bindings, executable);
    return values;
}

class ParseValues {
    std::int32_t* numbers_ = at<std::int32_t*>(parse_numbers);
    NativeString* strings_ = at<NativeString*>(parse_strings);
    std::array<std::optional<std::int32_t>, 10> saved_numbers_;
    std::array<std::optional<OwnedString>, 10> saved_strings_;

    void number(std::size_t i, std::int32_t value) {
        saved_numbers_[i] = numbers_[i];
        numbers_[i] = value;
    }

    void string(std::size_t i, const wchar_t* text) {
        saved_strings_[i].emplace(strings_[i]);
        const OwnedString value(text);
        value.assign_to(strings_[i]);
    }

public:
    void apply(const TooltipValues::Values& values, bool native_parse) {
        if (!native_parse) {
            // Vanilla did not initialize slots for this text. Keep dormant values
            // from other tooltips out of the newly enabled parse.
            for (std::size_t i = 0; i < saved_numbers_.size(); ++i) {
                if (i < first_custom_position || !values.number_present[i - first_custom_position]) number(i, 0);
                if (i < first_custom_position || !values.string_present[i - first_custom_position]) string(i, L"");
            }
        }
        for (std::size_t i = 0; i < values.numbers.size(); ++i) {
            const auto slot = first_custom_position + i;
            if (values.number_present[i]) number(slot, values.numbers[i]);
            if (values.string_present[i]) string(slot, values.strings[i].data());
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
    const auto context = current_help;
    if (!context || context->list != list || resolving_provider) return original(list);

    // Resolve providers before borrowing Vanilla's shared slots.
    const RestoreValue guard{resolving_provider, std::exchange(resolving_provider, true)};
    const auto values = resolve_values(*context);
    ParseValues scope;
    scope.apply(values, context->native_parse);
    original(list);
}
}

std::vector<HookRequest> hooks(std::uintptr_t image) {
    executable = image;
    constexpr auto prologue = std::array<std::uint8_t, 5>{0x55, 0x8b, 0xec, 0x6a, 0xff};
    return {
        {"tooltip_load_help", 0x4bd7f0, {prologue.begin(), prologue.end()}, HookKind::inline_hook,
            reinterpret_cast<void*>(load_help), &original_load_help},
        {"tooltip_parse_list", 0x629650, {prologue.begin(), prologue.end()}, HookKind::inline_hook,
            reinterpret_cast<void*>(parse_list), &original_parse_list},
    };
}

void reload_bindings(const char* language) noexcept {
    // HelpXML::init runs at startup, after loading/unloading game data, and
    // on language changes. No filesystem access is needed during rendering.
    xml_bindings.store({}, std::memory_order_release);
    try {
        const auto package = active_xml_package();
        if (package.empty()) return;
        const std::string_view code = language ? language : "en";
        const wchar_t* suffix = code == "de" ? L".7" : code == "es" ? L".10" :
            code == "fr" ? L".12" : code == "it" ? L".16" : L"";
        auto file = package / L"Data" / L"tooltip_values.xml";
        const auto localized = std::filesystem::path(file.native() + suffix);
        if (*suffix && std::filesystem::is_regular_file(localized)) file = localized;
        if (!std::filesystem::is_regular_file(file)) return;
        auto bindings = tooltip_bindings::read(file);
        if (!bindings.empty()) {
            xml_bindings.store(std::make_shared<const tooltip_bindings::File>(std::move(bindings)),
                               std::memory_order_release);
        }
    } catch (const std::exception& error) {
        runtime_event(error.what());
    } catch (...) {
        runtime_event("Tooltip values: could not read selected mod bindings");
    }
}

void publish(const TooltipValues& values) noexcept {
    providers.store(&values, std::memory_order_release);
}
}
