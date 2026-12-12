#include "game_language.hpp"
#include "workshop_strings.hpp"
#include "core/platform.hpp"

#include <MsXml6.h>
#include <array>
#include <atomic>
#include <memory>
#include <string>

namespace rf::game_language {
namespace {
constexpr std::uintptr_t global_help_xml = 0xab19e0;
constexpr std::uintptr_t get_game_language = 0x642940;
constexpr std::size_t msxml_element = 0x20;
constexpr std::array language_codes{"de", "en", "es", "fr", "it"};

std::atomic<const char*> published{};
std::atomic_bool logged_workshop_fallback{};
std::uintptr_t executable{};
void* original_help_init{};
void* original_help_lookup{};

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

const workshop_strings::Help* lookup_key(const void* path) {
    constexpr std::wstring_view prefix = L"WORKSHOPWIN/";
    const auto size = *reinterpret_cast<const std::uint16_t*>(static_cast<const std::byte*>(path) + 8);
    if (size <= prefix.size() || size > 100) return nullptr;
    const auto text = reinterpret_cast<const wchar_t*(__thiscall*)(const void*)>(executable + 0x61f0a0)(path);
    if (!text) return nullptr;
    auto key = std::wstring_view(text, size);
    if (!same_name(key.substr(0, prefix.size()), prefix)) return nullptr;
    key.remove_prefix(prefix.size());
    const auto slash = key.find(L'/');
    if (slash == std::wstring_view::npos) return nullptr;
    for (const auto& help : workshop_strings::help)
        if (same_name(key.substr(0, slash), help.category) && same_name(key.substr(slash + 1), help.id))
            return &help;
    return nullptr;
}

ComPtr<IXMLDOMElement> make_fallback_entry(const workshop_strings::Help& help, std::string_view language) {
    // Vanilla can save the active help DOM when generating unrelated missing
    // help entries. Give its tooltip reader a separate entry that cannot be
    // written back to the original document.
    IXMLDOMDocument2* document{};
    const auto co = CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IXMLDOMDocument2), reinterpret_cast<void**>(&document));
    const ComPtr<IXMLDOMDocument2> doc(document);
    if (FAILED(co) || !doc) return {};
    doc->put_resolveExternals(VARIANT_FALSE);
    const auto xml = std::wstring(L"<ENTRY name='") + help.id + L"'><STRING>" +
        help.text.for_language(language) + L"</STRING></ENTRY>";
    const Bstr serialized(SysAllocString(xml.c_str()));
    VARIANT_BOOL loaded{};
    if (!serialized || FAILED(doc->loadXML(serialized.get(), &loaded)) || loaded != VARIANT_TRUE) return {};
    IXMLDOMElement* entry{};
    doc->get_documentElement(&entry);
    return ComPtr<IXMLDOMElement>(entry);
}

void* __fastcall help_lookup(void* self, void*, void* result, const void* path, int create, int flag) {
    if (reinterpret_cast<std::uintptr_t>(self) == executable + global_help_xml && path && !create && !flag) {
        try {
            if (const auto key = lookup_key(path)) {
                const auto root = *reinterpret_cast<IXMLDOMElement**>(static_cast<std::byte*>(self) + msxml_element);
                const auto query = std::wstring(L"WORKSHOPWIN/") + key->category + L"/ENTRY[@name='" +
                    key->id + L"']/STRING";
                const auto native = root ? find(root, query.c_str()) : ComPtr<IXMLDOMNode>{};
                if (!native || needs_help(native.get())) {
                    const auto code = published.load(std::memory_order_acquire);
                    if (auto entry = make_fallback_entry(*key, code ? code : "en")) {
                        if (!logged_workshop_fallback.exchange(true, std::memory_order_relaxed))
                            runtime_event(std::string("workshop_help: localized fallback active (") +
                                          (code ? code : "en") + ")");
                        // This constructor consumes one COM reference and
                        // acquires a second for its XMLNode base.
                        return reinterpret_cast<void*(__thiscall*)(void*, IXMLDOMElement*)>(
                            executable + 0x6248c0)(result, entry.release());
                    }
                }
            }
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
    }
    return reinterpret_cast<void*(__thiscall*)(void*, void*, const void*, int, int)>(
        original_help_lookup)(self, result, path, create, flag);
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
    std::vector<HookRequest> plan{
        {"game_language_help_init", 0x52d250, {0x55,0x8b,0xec,0x64,0xa1,0x00,0x00,0x00,0x00},
            HookKind::inline_hook, reinterpret_cast<void*>(help_init), &original_help_init}
    };
    if (patch_workshop_help)
        plan.push_back({"workshop_help_lookup", 0x52d340, {0x55,0x8b,0xec,0x6a,0xff},
            HookKind::inline_hook, reinterpret_cast<void*>(help_lookup), &original_help_lookup});
    return plan;
}

const char* active() noexcept { return published.load(std::memory_order_acquire); }

}

extern "C" const char* WINAPI RoNModBaseGetGameLanguageV1() noexcept {
    return rf::game_language::active();
}
