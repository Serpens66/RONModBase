#include "game_language.hpp"
#include "tooltip_templates.hpp"
#include "workshop_strings.hpp"
#include "core/platform.hpp"

#include <MsXml6.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace rf::game_language {
namespace {
constexpr std::uintptr_t global_help_xml = 0xab19e0;
constexpr std::uintptr_t global_help_box = 0xacfcc0;
constexpr std::uintptr_t graph_sys_pointer = 0xa335a0;
constexpr std::uintptr_t get_game_language = 0x642940;
constexpr std::size_t msxml_element = 0x20;
constexpr std::size_t native_window_id = 0x10;
constexpr std::size_t help_base_key = 0x270;
constexpr std::size_t scaled_screen_width = 0x360;
constexpr std::array language_codes{"de", "en", "es", "fr", "it"};

std::atomic<const char*> published{};
std::atomic_bool logged_workshop_fallback{};
std::uintptr_t executable{};
bool workshop_help_enabled{};
void* original_help_init{};
void* original_help_lookup{};
void* original_button_move{};
void* original_help_set{};
void* original_adjust_rect{};
thread_local const workshop_strings::Help* disabled_button{};
thread_local bool mirror_workshop_list{};

template<class T>
struct RestoreValue {
    T& value;
    T original;
    ~RestoreValue() { value = original; }
};

struct ComRelease {
    template<class T> void operator()(T* object) const noexcept {
        if (object) object->Release();
    }
};
template<class T> using ComPtr = std::unique_ptr<T, ComRelease>;

struct FreeBstr {
    void operator()(wchar_t* value) const noexcept { SysFreeString(value); }
};
using Bstr = std::unique_ptr<wchar_t, FreeBstr>;

ComPtr<IXMLDOMNode> find(IXMLDOMNode* parent, const wchar_t* query) {
    const Bstr name(SysAllocString(query));
    IXMLDOMNode* child{};
    if (name) parent->selectSingleNode(name.get(), &child);
    return ComPtr<IXMLDOMNode>(child);
}

bool needs_help(IXMLDOMNode* node) {
    BSTR raw{};
    if (FAILED(node->get_text(&raw))) return false;
    const Bstr value(raw);
    auto text = std::wstring_view(value ? value.get() : L"");
    const auto first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) return true;
    text.remove_prefix(first);
    return text.starts_with(L"Text needed for ");
}

bool same_name(std::wstring_view a, std::wstring_view b) noexcept {
    return a.size() == b.size() && CompareStringOrdinal(a.data(), static_cast<int>(a.size()),
        b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::wstring_view native_key(const void* value) noexcept {
    if (!value) return {};
    const auto size = *reinterpret_cast<const std::uint16_t*>(static_cast<const std::byte*>(value) + 8);
    if (!size || size > 100) return {};
    const auto text = reinterpret_cast<const wchar_t*(__thiscall*)(const void*)>(executable + 0x61f0a0)(value);
    return text ? std::wstring_view(text, size) : std::wstring_view{};
}

const workshop_strings::Help* lookup_key(std::wstring_view key) {
    constexpr std::wstring_view prefix = L"WORKSHOPWIN/";
    if (key.size() <= prefix.size()) return nullptr;
    if (!same_name(key.substr(0, prefix.size()), prefix)) return nullptr;
    key.remove_prefix(prefix.size());
    const auto slash = key.find(L'/');
    if (slash == std::wstring_view::npos) return nullptr;
    for (const auto& help : workshop_strings::help)
        if (same_name(key.substr(0, slash), help.category) && same_name(key.substr(slash + 1), help.id))
            return &help;
    return nullptr;
}

ComPtr<IXMLDOMElement> clone_with_reason(IXMLDOMNode& entry, const wchar_t* reason) {
    IXMLDOMNode* raw_copy{};
    if (FAILED(entry.cloneNode(VARIANT_TRUE, &raw_copy))) return {};
    const ComPtr<IXMLDOMNode> copy(raw_copy);
    if (!copy) return {};
    const auto last_string = find(copy.get(), L"STRING[last()]");
    BSTR raw_text{};
    if (!last_string || FAILED(last_string->get_text(&raw_text))) return {};
    const Bstr old_text(raw_text);
    const auto joined = std::wstring(old_text ? old_text.get() : L"") + L" (" + reason + L")";
    const Bstr new_text(SysAllocString(joined.c_str()));
    if (!new_text || FAILED(last_string->put_text(new_text.get()))) return {};
    IXMLDOMElement* result{};
    copy->QueryInterface(__uuidof(IXMLDOMElement), reinterpret_cast<void**>(&result));
    return ComPtr<IXMLDOMElement>(result);
}

ComPtr<IXMLDOMElement> make_fallback_entry(const workshop_strings::Help& help, std::string_view language,
                                           const wchar_t* reason) {
    // Vanilla can save the active help DOM when generating unrelated missing
    // help entries. Give its tooltip reader a separate entry that cannot be
    // written back to the original document.
    IXMLDOMDocument2* document{};
    const auto co = CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IXMLDOMDocument2), reinterpret_cast<void**>(&document));
    const ComPtr<IXMLDOMDocument2> doc(document);
    if (FAILED(co) || !doc) return {};
    doc->put_resolveExternals(VARIANT_FALSE);
    auto xml = std::wstring(L"<ENTRY name='") + help.id + L"'><STRING>" + help.text.for_language(language);
    if (reason) xml += std::wstring(L" (") + reason + L")";
    xml += L"</STRING></ENTRY>";
    const Bstr serialized(SysAllocString(xml.c_str()));
    VARIANT_BOOL loaded{};
    if (!serialized || FAILED(doc->loadXML(serialized.get(), &loaded)) || loaded != VARIANT_TRUE) return {};
    IXMLDOMElement* entry{};
    doc->get_documentElement(&entry);
    return ComPtr<IXMLDOMElement>(entry);
}

bool append_discount(IXMLDOMNode& entry, const wchar_t* text) {
    IXMLDOMDocument* raw_document{};
    if (FAILED(entry.get_ownerDocument(&raw_document)) || !raw_document) return false;
    const ComPtr<IXMLDOMDocument> document(raw_document);
    const Bstr bullet_name(SysAllocString(L"BULLET"));
    const Bstr sentence(SysAllocString(text));
    if (!bullet_name || !sentence) return false;
    IXMLDOMElement* raw_bullet{};
    if (FAILED(document->createElement(bullet_name.get(), &raw_bullet)) || !raw_bullet) return false;
    const ComPtr<IXMLDOMElement> bullet(raw_bullet);
    IXMLDOMText* raw_text{};
    if (FAILED(document->createTextNode(sentence.get(), &raw_text)) || !raw_text) return false;
    const ComPtr<IXMLDOMText> line(raw_text);
    IXMLDOMNode* inserted{};
    const auto bullet_status = entry.appendChild(bullet.get(), &inserted);
    if (inserted) inserted->Release();
    if (FAILED(bullet_status)) return false;
    inserted = nullptr;
    const auto line_status = entry.appendChild(line.get(), &inserted);
    if (inserted) inserted->Release();
    return SUCCEEDED(line_status);
}

ComPtr<IXMLDOMNodeList> select_nodes(IXMLDOMNode& node, const wchar_t* query) {
    const Bstr path(SysAllocString(query));
    IXMLDOMNodeList* raw_nodes{};
    if (path) node.selectNodes(path.get(), &raw_nodes);
    return ComPtr<IXMLDOMNodeList>(raw_nodes);
}

ComPtr<IXMLDOMNode> node_at(IXMLDOMNodeList& nodes, long index) {
    IXMLDOMNode* node{};
    nodes.get_item(index, &node);
    return ComPtr<IXMLDOMNode>(node);
}

ComPtr<IXMLDOMElement> wonder_entry(IXMLDOMNode& root, std::wstring_view key) {
    const bool pyramids = key == L"BUILDINGS/PYRAMIDS";
    const auto entry = find(&root, pyramids ? L"BUILDINGS/ENTRY[@name='PYRAMIDS']"
                                         : L"BUILDINGS/ENTRY[@name='HANGINGGARDENS']");
    const auto strings = entry ? select_nodes(*entry, L"STRING") : ComPtr<IXMLDOMNodeList>{};
    long string_count{};
    if (!strings || FAILED(strings->get_length(&string_count)) || string_count != 1) return {};
    const auto first_string = node_at(*strings, 0);
    BSTR raw_text{};
    if (!first_string || FAILED(first_string->get_text(&raw_text))) return {};
    const Bstr full_text(raw_text);
    if (!full_text) return {};
    const auto known = tooltip_templates::wonder_template(key, {full_text.get(), SysStringLen(full_text.get())});
    if (!known.recognized) return {};

    // Unknown or extended entries stay on Vanilla's path, without a DOM copy.
    IXMLDOMNode* raw_copy{};
    if (FAILED(entry->cloneNode(VARIANT_TRUE, &raw_copy)) || !raw_copy) return {};
    const ComPtr<IXMLDOMNode> copy(raw_copy);
    const auto str = find(copy.get(), L"STRING");
    if (!str) return {};
    if (known.added_line) {
        if (!append_discount(*str, known.added_line)) return {};
    } else {
        const auto copied_nodes = select_nodes(*str, L"text()");
        long count{};
        if (!copied_nodes || FAILED(copied_nodes->get_length(&count))) return {};
        bool changed = false;
        for (long index = 0; index < count; ++index) {
            const auto node = node_at(*copied_nodes, index);
            BSTR raw_segment{};
            if (!node || FAILED(node->get_text(&raw_segment))) return {};
            const Bstr text(raw_segment);
            if (!text) continue;
            const auto replacement = tooltip_templates::wonder_text(key, {text.get(), SysStringLen(text.get())});
            if (!replacement) continue;
            const Bstr new_text(SysAllocString(replacement->c_str()));
            if (changed || !new_text || FAILED(node->put_text(new_text.get()))) return {};
            changed = true;
        }
        if (!changed) return {};
    }
    IXMLDOMElement* element{};
    copy->QueryInterface(__uuidof(IXMLDOMElement), reinterpret_cast<void**>(&element));
    return ComPtr<IXMLDOMElement>(element);
}

void* __fastcall help_lookup(void* self, void*, void* result, const void* path, int create, int flag) {
    if (reinterpret_cast<std::uintptr_t>(self) == executable + global_help_xml && path && !create && !flag) {
        try {
            const auto native_path = native_key(path);
            if (const auto key = workshop_help_enabled ? lookup_key(native_path) : nullptr) {
                const auto root = *reinterpret_cast<IXMLDOMElement**>(static_cast<std::byte*>(self) + msxml_element);
                const auto query = std::wstring(L"WORKSHOPWIN/") + key->category + L"/ENTRY[@name='" +
                    key->id + L"']";
                const auto native = root ? find(root, query.c_str()) : ComPtr<IXMLDOMNode>{};
                const auto existing = native ? find(native.get(), L"STRING") : ComPtr<IXMLDOMNode>{};
                const auto code = published.load(std::memory_order_acquire);
                const auto language = code ? code : "en";
                const auto reason = disabled_button == key ? key->disabled.for_language(language) : nullptr;
                const bool missing = !existing || needs_help(existing.get());
                auto entry = missing ? make_fallback_entry(*key, language, reason)
                                     : reason ? clone_with_reason(*native, reason) : ComPtr<IXMLDOMElement>{};
                if (entry) {
                    if (missing && !logged_workshop_fallback.exchange(true, std::memory_order_relaxed))
                        runtime_event(std::string("workshop_help: localized fallback active (") + language + ")");
                    // This constructor consumes one COM reference and
                    // acquires a second for its XMLNode base.
                    return reinterpret_cast<void*(__thiscall*)(void*, IXMLDOMElement*)>(
                        executable + 0x6248c0)(result, entry.release());
                }
            }
            for (const std::wstring_view key : {L"BUILDINGS/PYRAMIDS", L"BUILDINGS/HANGINGGARDENS"}) {
                if (!same_name(native_path, key)) continue;
                const auto root = *reinterpret_cast<IXMLDOMElement**>(static_cast<std::byte*>(self) + msxml_element);
                auto entry = root ? wonder_entry(*root, key) : ComPtr<IXMLDOMElement>{};
                if (entry) return reinterpret_cast<void*(__thiscall*)(void*, IXMLDOMElement*)>(
                    executable + 0x6248c0)(result, entry.release());
                break;
            }
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
    }
    return reinterpret_cast<void*(__thiscall*)(void*, void*, const void*, int, int)>(
        original_help_lookup)(self, result, path, create, flag);
}

void __fastcall button_move(void* self, void*, const void* button) {
    const auto original = reinterpret_cast<void(__thiscall*)(void*, const void*)>(original_button_move);
    const workshop_strings::Help* reason{};
    if (button) {
        const auto id = native_key(static_cast<const std::byte*>(button) + native_window_id);
        for (const auto& help : workshop_strings::help) {
            if (!help.disabled.en || !same_name(id, help.id)) continue;
            if (!reinterpret_cast<int(__thiscall*)(const void*)>(executable + 0x2a390)(button)) reason = &help;
            break;
        }
    }
    // The full Workshop key is checked again inside help_lookup.
    const RestoreValue restore{disabled_button, std::exchange(disabled_button, reason)};
    original(self, button);
}

int __fastcall help_set(void* self, void*, const void* key, const void* rect,
                        const void* second_key, int parse, int timing) {
    const auto targeted = reinterpret_cast<std::uintptr_t>(self) == executable + global_help_box &&
        same_name(native_key(static_cast<const std::byte*>(self) + help_base_key), L"WORKSHOPWIN") &&
        same_name(native_key(key), L"LISTBOX/LISTBOX-INSTALLEDMODS");
    const RestoreValue restore{mirror_workshop_list, std::exchange(mirror_workshop_list, targeted)};
    return reinterpret_cast<int(__thiscall*)(void*, const void*, const void*, const void*, int, int)>(
        original_help_set)(self, key, rect, second_key, parse, timing);
}

void __fastcall adjust_rect(std::int16_t* rect) {
    reinterpret_cast<void(__fastcall*)(std::int16_t*)>(original_adjust_rect)(rect);
    if (!mirror_workshop_list) return;
    const auto graph = *reinterpret_cast<const std::byte**>(executable + graph_sys_pointer);
    if (!graph) return;
    const auto screen_width = *reinterpret_cast<const int*>(graph + scaled_screen_width);
    const int width = rect[1] - rect[0];
    if (screen_width <= 10 || screen_width > std::numeric_limits<std::int16_t>::max() || width <= 0 ||
        screen_width - 10 < width || rect[0] + rect[1] <= screen_width) return;
    // Reflect the native horizontal bounds, keeping the native vertical
    // placement and leaving an already-left tooltip where the game put it.
    const auto left = std::clamp(screen_width - rect[1], 5, screen_width - width - 5);
    rect[0] = static_cast<std::int16_t>(left);
    rect[1] = static_cast<std::int16_t>(left + width);
}

void __fastcall help_init(void* self, void*, const void* explicit_name) {
    reinterpret_cast<void(__thiscall*)(void*, const void*)>(original_help_init)(self, explicit_name);
    if (reinterpret_cast<std::uintptr_t>(self) != executable + global_help_xml) return;

    // The global help document is rebuilt on initial menu setup, language
    // change and game data reload. Query native preferences on this thread only.
    const auto language = reinterpret_cast<unsigned(__cdecl*)()>(executable + get_game_language)();
    const auto code = language < language_codes.size() ? language_codes[language] : nullptr;
    published.store(code, std::memory_order_release);
    logged_workshop_fallback.store(false, std::memory_order_relaxed);
}
}

std::vector<HookRequest> hooks(bool patch_workshop_help) {
    executable = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    workshop_help_enabled = patch_workshop_help;
    std::vector<HookRequest> plan{
        {"game_language_help_init", 0x52d250, {0x55,0x8b,0xec,0x64,0xa1,0x00,0x00,0x00,0x00},
            HookKind::inline_hook, reinterpret_cast<void*>(help_init), &original_help_init},
        {"workshop_help_lookup", 0x52d340, {0x55,0x8b,0xec,0x6a,0xff},
            HookKind::inline_hook, reinterpret_cast<void*>(help_lookup), &original_help_lookup}
    };
    if (patch_workshop_help) {
        plan.push_back({"workshop_help_disabled_button", 0x43f1b0, {0x55,0x8b,0xec,0x6a,0xff},
            HookKind::inline_hook, reinterpret_cast<void*>(button_move), &original_button_move});
        plan.push_back({"workshop_help_set", 0x3b9840, {0x55,0x8b,0xec,0x6a,0xff},
            HookKind::inline_hook, reinterpret_cast<void*>(help_set), &original_help_set});
        plan.push_back({"workshop_help_adjust_rect", 0x3b9250, {0x55,0x8b,0xec,0x83,0xec,0x0c},
            HookKind::inline_hook, reinterpret_cast<void*>(adjust_rect), &original_adjust_rect});
    }
    return plan;
}

const char* active() noexcept { return published.load(std::memory_order_acquire); }

}

extern "C" const char* WINAPI RoNModBaseGetGameLanguageV1() noexcept {
    return rf::game_language::active();
}
