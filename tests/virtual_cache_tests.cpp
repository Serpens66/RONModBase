#include "mods/virtual_cache.hpp"

#include <MsXml6.h>
#include <wrl/client.h>
#include <array>
#include <fstream>
#include <future>
#include <iostream>

namespace {
namespace fs = std::filesystem;
using rf::mod_settings::cache_virtual_xml;

void check(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

template<class Action>
void rejects(Action action) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Expected virtual cache operation to fail");
}

struct Fixture {
    fs::path root;
    Fixture() {
        root = fs::current_path() / (L"vfs-" + std::to_wstring(GetCurrentProcessId()) + L"-ä");
        check(fs::create_directory(root), "Cannot create isolated cache fixture");
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void parse_pinned_xml(const fs::path& path) {
    check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "Cannot initialize COM");
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    Microsoft::WRL::ComPtr<IXMLDOMDocument2> document;
    check(SUCCEEDED(CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(document.GetAddressOf()))), "Cannot create MSXML6");
    check(SUCCEEDED(document->put_async(VARIANT_FALSE)), "Cannot configure synchronous MSXML");
    VARIANT source{};
    source.vt = VT_BSTR;
    source.bstrVal = SysAllocString(path.c_str());
    check(source.bstrVal != nullptr, "Cannot copy XML filename");
    VARIANT_BOOL loaded = VARIANT_FALSE;
    const auto hr = document->load(source, &loaded);
    VariantClear(&source);
    check(hr == S_OK && loaded == VARIANT_TRUE, "MSXML cannot reopen the pinned XML by filename");
}

void run() {
    Fixture fixture;
    const auto cache = fixture.root / L"private cache";
    const std::string a(64, 'a'), b(64, 'b'), c(64, 'c');
    const std::string xml = "<ROOT value=\"200\"/>";
    const std::string changed = "<ROOT value=\"250\"/>";

    rejects([&] { cache_virtual_xml(cache, "..", xml); });
    rejects([&] { cache_virtual_xml(cache, std::string(63, 'a') + "/", xml); });
    rejects([&] { cache_virtual_xml(cache, a, ""); });
    rejects([&] { cache_virtual_xml(cache, a, std::string("x\0y", 3)); });
    rejects([&] { cache_virtual_xml("relative", a, xml); });
    rejects([&] { cache_virtual_xml(cache / ".." / "escape", a, xml); });
    rejects([&] { cache_virtual_xml(cache / "bad:stream", a, xml); });
    rejects([&] { cache_virtual_xml(cache / "CoM1.dat", a, xml); });
    rejects([&] { cache_virtual_xml(cache / "alias.", a, xml); });
    check(!fs::exists(cache), "Invalid input created a cache folder");

    const auto path = cache / a / "rules.xml";
    {
        const auto first = cache_virtual_xml(cache, a, xml);
        check(first->path == path && first->path.is_absolute(), "Unexpected virtual XML path");
        check(first->hash == rf::file_sha256(path), "Unexpected virtual XML digest");
        parse_pinned_xml(path);
        const auto again = cache_virtual_xml(cache, a, xml);
        check(again->path == first->path && again->hash == first->hash, "Cache hit changed identity");
        rejects([&] { cache_virtual_xml(cache, a, changed); });
        const auto other = cache_virtual_xml(cache, b, changed);
        check(other->path != first->path && other->hash != first->hash, "Package collision");
        rf::Handle write(CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        check(!write && !DeleteFileW(path.c_str()), "Reader pin permits modification");
        check(!MoveFileW(path.parent_path().c_str(), (cache / "renamed").c_str()), "Can rename pinned folder");
    }
    // Same size and timestamp must not hide a changed file.
    const auto stamp = fs::last_write_time(path);
    check(static_cast<bool>(std::ofstream(path, std::ios::binary) << changed), "Cannot alter released fixture");
    fs::last_write_time(path, stamp);
    rejects([&] { cache_virtual_xml(cache, a, xml); });
    check(rf::file_sha256(path) == rf::file_sha256(cache / b / "rules.xml"), "Damaged file was overwritten");
    fs::remove(path);

    const auto source = fixture.root / "source.xml";
    check(static_cast<bool>(std::ofstream(source, std::ios::binary) << xml), "Cannot write original");
    rejects([&] { cache_virtual_xml(source / "nested", a, xml); });
    fs::create_hard_link(source, path);
    rejects([&] { cache_virtual_xml(cache, a, xml); });
    fs::remove(path);
    {
        rf::Handle locked(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        check(static_cast<bool>(locked), "Cannot lock fixture");
        rejects([&] { cache_virtual_xml(cache, a, xml); });
    }
    fs::remove(path);
    const auto restored = cache_virtual_xml(cache, a, xml);
    check(restored->hash == rf::file_sha256(source), "Retry failed or altered original");

    // A previous interrupted write must never count as a published file.
    check(fs::create_directory(cache / c), "Cannot create interrupted fixture");
    const auto partial = cache / c / "interrupted.tmp";
    check(static_cast<bool>(std::ofstream(partial) << "<ROOT"), "Cannot create interrupted file");
    std::array<std::future<std::shared_ptr<const rf::mod_settings::VirtualFile>>, 8> readers;
    std::promise<void> start;
    const auto ready = start.get_future().share();
    try {
        for (auto& reader : readers)
            reader = std::async(std::launch::async, [&, ready] {
                ready.wait();
                return cache_virtual_xml(cache, c, xml);
            });
    } catch (...) {
        start.set_value();
        throw;
    }
    start.set_value();
    for (auto& reader : readers) {
        const auto result = reader.get();
        check(result->hash == restored->hash && result->path == cache / c / "rules.xml",
              "Concurrent publishers observed different files");
    }
    check(fs::file_size(partial) == 5, "Unrelated staging file changed");
    for (const auto& entry : fs::directory_iterator(cache / c))
        check(entry.path() == partial || entry.path().filename() == "rules.xml", "Leaked staging file");
}
}

int main() {
    try { run(); }
    catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
    return 0;
}
