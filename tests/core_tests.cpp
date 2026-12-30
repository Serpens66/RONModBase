#include "core/config.hpp"
#include "launcher/game_arguments.hpp"
#include "fixes/local_mod_startup/workshop_start.hpp"
#include "core/activation.hpp"
#include <memory>
#include "core/object_capacity_claims.hpp"
#include "core/features.hpp"
#include "core/module.hpp"
#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "hooks/manager.hpp"
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>

static void check(bool value,const char* label) { if(!value) throw std::runtime_error(label); }
template<class F> static void rejects(F&& f,const char* label) { bool failed=false; try { f(); } catch(const std::exception&) { failed=true; } check(failed,label); }
static DWORD WINAPI replacement() { return 99; }
static void mid(safetyhook::Context& context) { context.eax=41; }
// The game image has a random low address. With nothing free below it and only unaligned free starts above it, the
// pinned SafetyHook finds no place for its trampolines although nearly the whole address space is free.
static void verify_scarce_address_space() {
    constexpr std::uintptr_t block = 0x10000;
    std::vector<void*> held;
    struct Release { std::vector<void*>& all; ~Release() { for (auto* p : all) VirtualFree(p, 0, MEM_RELEASE); } } release{held};
    held.reserve(0x10000);
    auto* const code = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    check(code != nullptr, "Allocate scarce fixture");
    held.push_back(code);
    const std::vector<std::uint8_t> body{0xb8, 7, 0, 0, 0, 0xc3};
    std::copy(body.begin(), body.end(), code);
    std::copy(body.begin(), body.end(), code + 64);
    MEMORY_BASIC_INFORMATION region{};
    for (std::uintptr_t p = block; VirtualQuery(reinterpret_cast<void*>(p), &region, sizeof(region));) {
        const auto end = p + region.RegionSize;
        if (end <= p) break;
        const auto start = (p + block - 1) & ~(block - 1);
        if (region.State == MEM_FREE && start < end) {
            const bool below = start < reinterpret_cast<std::uintptr_t>(code);
            if (auto* taken = VirtualAlloc(reinterpret_cast<void*>(start), below ? end - start : 4096, MEM_RESERVE, PAGE_NOACCESS))
                held.push_back(taken);
        }
        p = end;
    }
    check(!safetyhook::InlineHook::create(code, reinterpret_cast<void*>(replacement), safetyhook::InlineHook::StartDisabled),
          "The scarce fixture reproduces the search failure");
    rf::HookManager manager(code, 4096, "scarce.exe");
    void* original{};
    std::array hooks{rf::HookRequest{"inline", 0, body, rf::HookKind::inline_hook, reinterpret_cast<void*>(replacement), &original},
                     rf::HookRequest{"middle", 64, body, rf::HookKind::mid_hook, reinterpret_cast<void*>(mid)}};
    manager.install("scarce", hooks);
    const auto call = [&](int offset) { return reinterpret_cast<DWORD(WINAPI*)()>(code + offset)(); };
    check(call(0) == 99 && reinterpret_cast<DWORD(WINAPI*)()>(original)() == 7, "Hook works in a scarce address space");
    call(64);
    check(manager.remove("scarce") && call(0) == 7 && call(64) == 7, "Scarce hooks are removed");
}
static void verify_activation_status() {
    using namespace rf::activation;
    check(std::string_view(end_label(8008,false,true))=="Sitzung beendet" &&
          std::string_view(end_label(0,false,false))=="Session ended" &&
          std::string_view(end_label(8008,true,false))=="Status stale" &&
          std::string_view(end_label(0xffffffff,false,false))=="Unexpected process exit",
          "Process termination and report freshness must be independent");
    rf::Config plan;
    plan.planned_labels = {{"camera","Zoom"}, {"sim","Population"}, {"bundle", "Turns"},
        {"new_worlds_renderer_profile_guard","Renderer"}, {"disabled","RNG"}};
    plan.planned_values["camera"] = "2";
    plan.planned_reasons["disabled"] = "chosen alternative";
    plan.planned_bundled.insert("bundle");
    plan.planned_required.insert("sim");
    plan.fixes["camera"] = plan.fixes["sim"] = plan.fixes["new_worlds_renderer_profile_guard"] = true;
    rf::FeatureSnapshot status(plan);
    status.set("bundle",RF_FEATURE_ACTIVE_VIA_BUNDLE);
    const auto rejected = describe(plan,status,false,false,"Mod v1");
    check(rejected.blocked == 1 && rejected.warnings == 1 && rejected.first_failure.contains("Population") &&
        rejected.text.contains("chosen alternative") && rejected.text.contains("Renderer") &&
        rejected.text.contains("= 2") && rejected.text.contains("[Group]"), "Explain all activation differences");
    status.set("sim",RF_FEATURE_ACTIVE);
    const auto allowed = describe(plan,status,false,false,"Mod v1");
    check(!allowed.blocked && allowed.warnings == 1 && describe(plan,status,true,false,"").warnings == 2,
        "An unavailable local feature warns, a pending renderer waits for its event");
    status.set("camera",RF_FEATURE_ACTIVE);
    status.set("new_worlds_renderer_profile_guard",RF_FEATURE_ACTIVE);
    const auto active = describe(plan,status,true,true,"Mod v1");
    check(!active.blocked && !active.warnings && active.text.contains("[Aktiv]"), "Confirm a late renderer");
    plan.fixes["sim"] = false;
    check(describe(plan,status,true,false,"").blocked == 1, "Reject unexpected simulation activation");
    status.set("sim",RF_FEATURE_OFF);
    observe_profile(plan,"sim",status.status("sim"));
    check(!describe(plan,status,true,false,"").blocked,"An off profile switch is not a failure");
    status.set("sim",RF_FEATURE_UNAVAILABLE);
    observe_profile(plan,"sim",status.status("sim"));
    check(describe(plan,status,true,false,"").blocked==1,"Reject failed implicit profile requirement");
    plan.fixes["sim"]=false;
    status.set("sim",RF_FEATURE_ACTIVE_VIA_BUNDLE);
    observe_profile(plan,"sim",status.status("sim"));
    check(!describe(plan,status,true,false,"").blocked,"Admit confirmed profile group members");
    auto channel = std::make_unique<Channel>();
    LONG seen{};
    Report received;
    check(publish(*channel, 8, rejected) && !read(*channel, 9, seen, received) &&
        read(*channel, 8, seen, received) && received.text == rejected.text && received.blocked == 1 &&
        !read(*channel, 8, seen, received), "Isolate the child and read each snapshot once");
    check(publish(*channel, 8, active) && read(*channel, 8, seen, received) && !received.blocked &&
        received.text == active.text, "New snapshot replaces stale state");
    InterlockedIncrement(&channel->sequence);
    check(!read(*channel, 8, seen, received), "Ignore an interrupted publication");
    InterlockedIncrement(&channel->sequence);
    channel->bytes = sizeof(channel->text) + 1;
    check(!read(*channel, 8, seen, received), "Reject oversized snapshots");
}

static void verify_object_capacity_claims() {
    using namespace rf::object_capacity;
    static_assert(sizeof(RONModBaseObjectCapacityProfileV1) == 8);
    check(valid_profile({2000,1000}) && valid_profile({31000,1000}) && valid_profile({2000,30000}),
        "Accept the object-capacity boundaries");
    check(!valid_profile({1999,1000}) && !valid_profile({31001,1000}) &&
        !valid_profile({2000,999}) && !valid_profile({15000,17001}) &&
        !valid_profile({UINT32_MAX,1000}) && !valid_profile({2000,UINT32_MAX}),
        "Reject small, excessive, overflowing and oversized combined profiles");
    Claims claims;
    RONModBaseObjectCapacityClaimV1 result{};
    const RONModBaseObjectCapacityProfileV1 profile{15000,3000};
    unsigned reserves{};
    const auto reserve = [&](RONModBaseHookConflictV1*) { ++reserves; return std::uint32_t{RONMODBASE_HOOK_GROUP_OK}; };
    check(claims.request("first", {1999,1000}, &result, true, reserve) == RONMODBASE_HOOK_GROUP_REFUSED &&
        !claims.effective() && !reserves, "Invalid profile reserves nothing");
    check(claims.request("first", profile, &result, false, reserve) == RONMODBASE_HOOK_GROUP_UNAVAILABLE &&
        !claims.effective() && !reserves && claims.fingerprint().empty(),
        "A disabled replay provider cannot reserve or fingerprint a profile");
    check(claims.request("first", profile, &result, true, [&](RONModBaseHookConflictV1* conflict) {
        ++reserves;
        std::memcpy(conflict->owner.owner, "native_owner", sizeof("native_owner"));
        conflict->owner.rva = 0x1234;
        return std::uint32_t{RONMODBASE_HOOK_GROUP_CONFLICT};
    }) == RONMODBASE_HOOK_GROUP_CONFLICT && !claims.effective() &&
        std::strcmp(result.owner,"native_owner") == 0 && result.hook_conflict.owner.rva == 0x1234 &&
        claims.fingerprint().empty(), "A hook overlap reports its owner without accepting a partial profile");
    check(claims.request("first", profile, &result, true, reserve) == RONMODBASE_HOOK_GROUP_OK &&
        reserves == 2 && result.effective.units_per_player == 15000 &&
        result.effective.buildings_per_player == 3000 && std::strcmp(result.owner,"first") == 0,
        "The first complete object-capacity request owns its profile");
    check(claims.request("second", profile, &result, true, reserve) == RONMODBASE_HOOK_GROUP_OK &&
        reserves == 2 && std::strcmp(result.owner,"first") == 0,
        "Identical object capacities share the earlier reservation");
    check(claims.request("third", {16000,3000}, &result, true, reserve) == RONMODBASE_HOOK_GROUP_CONFLICT &&
        reserves == 2 && result.effective.units_per_player == 15000 && std::strcmp(result.owner,"first") == 0 &&
        !result.hook_conflict.owner.rva, "A different profile loses without disabling independent groups");
    check(claims.fingerprint() == "engine:object_capacity=v2/15000/3000\n",
        "Fingerprint the effective unit and building counts with a versioned contract");
    check(claims.request("fourth", profile, nullptr, true, reserve) == RONMODBASE_HOOK_GROUP_OK && reserves == 2,
        "Claims do not require a report buffer");
}
int wmain(int argc,wchar_t** argv) {
    try {
        verify_activation_status();
        verify_object_capacity_claims();
        check(rf::sha256({})=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","SHA256 empty");
        const auto config = rf::parse_config("\xef\xbb\xbf[fixes]\r\nlocal_mod_scripts=true\r\nexample_option=true\r\n");
        check(config.enabled("local_mod_scripts"), "Enable platform feature");
        check(config.enabled("example_option"), "Consumer option is available");
        check(!config.enabled("game_restart"), "Unspecified option is off");
        rejects([] { rf::parse_config("[fixes]\nlocal_mod_scripts=yes"); }, "Reject malformed boolean");
        rejects([] { rf::parse_config("[fixes]\ninvalid-id=true"); }, "Reject invalid setting key");
        rejects([] { rf::parse_config("[fixes]\nexample=true\nexample=false"); }, "Reject duplicate setting");
        rejects([] { rf::parse_config("[plugins]\nexample=true\nexample=false"); }, "Reject duplicate plugin");
        rejects([] { rf::parse_config("[plugin_priority]\nfirst=32\n"); }, "Priority is no longer a configuration mechanism");
        for(auto arg:{L"",L"a b",L"x\"y",L"trailing\\",L"\\\\\"",L"Grüße"}) {
            int count{}; auto command=L"fixture "+rf::quote_argument(arg);
            auto parsed=CommandLineToArgvW(command.c_str(),&count);
            check(parsed!=nullptr,"Parse quoted argument"); bool correct=count==2 && std::wstring(parsed[1])==arg; LocalFree(parsed); check(correct,"Roundtrip argument");
        }
        {
            using rf::local_mod_startup::WorkshopStart;
            using rf::local_mod_startup::workshop_entry_matches;
            std::array<unsigned char,10> entry{0x55,0x8b,0xec,0x6a,0xff,0x68,0x68,0x07,0xa8,0x00};
            check(workshop_entry_matches(entry.data(),0x400000), "Preferred Workshop address");
            check(!workshop_entry_matches(entry.data(),0x1400000), "Unrelocated Workshop handler");
            entry.back() = 1;
            check(workshop_entry_matches(entry.data(),0x1400000), "Relocated Workshop handler");
            for (auto& byte : entry) {
                byte ^= 1;
                check(!workshop_entry_matches(entry.data(),0x1400000), "Changed Workshop entry");
                byte ^= 1;
            }
            WorkshopStart direct, menu, changed;
            check(!direct.claim_direct(4,true) && !direct.claim_direct(3,true), "Other multiplayer routes");
            check(direct.claim_direct(5,true) && !direct.claim_direct(5,true) && !direct.claim_menu(),
                  "Direct Workshop startup is exclusive");
            check(menu.claim_menu() && !menu.claim_direct(5,true), "Normal startup owns Workshop");
            check(!changed.claim_direct(5,false) && changed.claim_menu(), "Changed target preserves menu startup");
        }
        {
            using Args = std::vector<std::wstring>;
            const auto command = [](const Args& args, bool stock = true) {
                return rf::launcher::game_command(L"C:\\Test Game\\rise.exe", args, stock);
            };
            const std::wstring exe = L"\"C:\\Test Game\\rise.exe\"";
            using rf::launcher::steam_lobby;
            check(steam_lobby(Args{L"C:\\RoN Game\\patriots.exe"}).empty(), "Steam normal launch");
            check(steam_lobby(Args{L"C:\\RoN Game\\RiseOfNations.exe",L"+connect_lobby",L"123"}) == L"123",
                  "Steam invitation forwarding");
            rejects([&] { steam_lobby(Args{}); }, "Missing Steam command");
            rejects([&] { steam_lobby(Args{L"other.exe"}); }, "Unexpected Steam command");
            rejects([&] { steam_lobby(Args{L"patriots.exe",L"+connect_lobby",L"42 43"}); }, "Multiple IDs");
            rejects([&] { steam_lobby(Args{L"patriots.exe",L"--game",L"42"}); }, "Launcher flags from Steam");
            rejects([&] { steam_lobby(Args{L"patriots.exe",L"+connect_lobby",L"42",L"extra"}); }, "Extra Steam argument");
            const Args invite{L"+connect_lobby", L"12345678901234567"};
            check(rf::launcher::game_command(L"C:\\Test Game\\rise.exe",invite,true,true)==exe,
                  "Recovery forwarded a stale invitation");
            for (const auto code : {0u,125u,8008u})
                for (unsigned flags=0;flags<8;++flags)
                    check(rf::launcher::permit_handoff(code,flags&1,flags&2,flags&4)==(code==8008 && flags==5),
                          "Unsafe managed handoff");
            check(command(invite) == exe + L" +connect_lobby 12345678901234567", "Raw Steam invitation");
            check(command(invite, false) == exe + L" \"+connect_lobby\" \"12345678901234567\"", "Other builds");
            check(command({}) == exe && command({L"a b", L""}) == exe + L" \"a b\" \"\"", "Ordinary game arguments");
            check(command({L"+connect_lobby",L"18446744073709551615"}) ==
                  exe + L" +connect_lobby 18446744073709551615", "Full decimal range");
            for (auto bad : {L"", L"0", L"01", L"-1", L"+2", L"1 2", L"1\"", L"2\t", L"1+test", L"\u0661",
                             L"18446744073709551616", L"100000000000000000000"})
                rejects([&] { command({L"+connect_lobby", bad}); }, "Malformed lobby ID");
            rejects([&] { command({L"+connect_lobby"}); }, "Missing lobby ID");
            rejects([&] { command({L"+connect_lobby", L"123", L"extra"}); }, "Extra invitation argument");
        }
        auto own=rf::read_file(rf::module_path()); auto identity=rf::inspect_pe(own);
        check(identity.machine==IMAGE_FILE_MACHINE_I386 && !identity.guid.empty(),"PE32 fixture parse");
        check(!rf::is_ee2024(identity),"Unknown host rejected");
        rf::BuildIdentity known{rf::ee2024_hash,rf::ee2024_guid,1,IMAGE_FILE_MACHINE_I386};
        check(rf::is_ee2024(known),"Known complete identity");
        auto laa = known;
        laa.sha256 = rf::ee2024_laa_hash;
        check(rf::is_ee2024(laa) && laa.sha256 != known.sha256, "Exact LAA identity accepted without normalizing its raw hash");
        for (auto which : {0, 1, 2}) {
            auto bad = laa;
            if (which == 0) bad.sha256[0] = '0';
            if (which == 1) bad.guid[0] = '0';
            if (which == 2) bad.age = 2;
            check(!rf::is_ee2024(bad), "LAA hash/GUID/age mismatch rejected");
        }
        check(!rf::parse_config("").large_address_aware &&
            rf::parse_config("[launcher]\nlarge_address_aware=true\n").large_address_aware,
            "LAA is explicit and off by default");
        rejects([] { rf::parse_config("[launcher]\nlarge_address_aware=true\nlarge_address_aware=false\n"); },
            "Duplicate launcher mode rejected");
        rejects([] { rf::parse_config("[launcher]\nlarge_address_aware=maybe\n"); }, "Invalid launcher mode rejected");
        rejects([] { rf::parse_config("[launcher]\nother=true\n"); }, "Unknown launcher option rejected");
        for(auto which:{0,1,2}) { auto bad=known; if(which==0) bad.sha256[0]='0'; if(which==1) bad.guid[0]='0'; if(which==2) bad.age=2; check(!rf::is_ee2024(bad),"Hash/GUID/age mismatch rejected"); }
        rejects([&]{rf::inspect_pe(std::span(own).first(20));},"Truncated PE rejected");
        auto corrupted=own; corrupted[0]=0; rejects([&]{rf::inspect_pe(corrupted);},"Malformed header rejected");
        verify_scarce_address_space();
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const auto page_size = static_cast<std::uint32_t>(system.dwPageSize);
        auto code=static_cast<std::uint8_t*>(VirtualAlloc(nullptr,2 * page_size,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
        check(code!=nullptr,"Allocate fixture code");
        struct Free { void* p; ~Free(){VirtualFree(p,0,MEM_RELEASE);} } release{code};
        const std::vector<std::uint8_t> first{0xb8,7,0,0,0,0xc3}, second{0xb8,11,0,0,0,0xc3};
        std::copy(first.begin(),first.end(),code); std::copy(second.begin(),second.end(),code+64);
        const std::array<std::uint8_t,11> third{0xb8,7,0,0,0,0x90,0x90,0x90,0x90,0x90,0xc3};
        std::copy(third.begin(),third.end(),code+128); check(FlushInstructionCache(GetCurrentProcess(),code,4096)!=FALSE,"Flush fixture");
        auto call=[&](int offset) { return reinterpret_cast<DWORD(WINAPI*)()>(code+offset)(); };
        rf::HookManager manager(code,2 * page_size,"fixture.exe");
        rf::HookRequest one{"one",0,first,rf::HookKind::inline_hook,reinterpret_cast<void*>(replacement)};
        rf::HookRequest two{"two",64,second,rf::HookKind::inline_hook,reinterpret_cast<void*>(replacement)};
        one.feature_id="feature_one";
        two.feature_id="feature_two";
        const auto diagnostic = [&](std::span<const rf::HookRequest> requests) {
            try { manager.validate(requests); }
            catch(const std::runtime_error& error) { return std::string(error.what()); }
            return std::string{};
        };
        auto mismatch=two; mismatch.expected[1]=6;
        const std::array mismatching_plan{one, mismatch};
        const auto mismatch_reason=diagnostic(mismatching_plan);
        check(mismatch_reason.starts_with("Instruction bytes differ") &&
              mismatch_reason.contains("fixture.exe [feature_two] two at RVA 0x40"),
              "Byte mismatch identifies the binary, feature, hook and RVA");
        auto overlap=one;
        overlap.name="overlap";
        overlap.feature_id="feature_overlap";
        const std::array overlapping_plan{one, overlap};
        const auto overlap_reason=diagnostic(overlapping_plan);
        check(overlap_reason.starts_with("Overlapping requested hook contracts") &&
              overlap_reason.contains("fixture.exe [feature_one] one at RVA 0x0") &&
              overlap_reason.contains("fixture.exe [feature_overlap] overlap at RVA 0x0"),
              "Overlap identifies both hooks and their features");
        check(std::memcmp(code,first.data(),first.size())==0 &&
              std::memcmp(code+64,second.data(),second.size())==0 && manager.count()==0,
              "Rejected plans leave both hook sites untouched");
        manager.prepare("changed_after_prepare", std::span(&one, 1));
        code[1] = 8;
        rejects([&]{ manager.activate(); }, "Live validation rechecks after preparation");
        check(manager.count() == 0 && code[1] == 8, "An external byte is left intact");
        code[1] = first[1];
        std::array pair{one,two};
        rejects([&]{manager.install_test_failure("rollback",pair,1);},"Simulated second activation failure");
        check(call(0)==7 && call(64)==11 && manager.count()==0,"All enabled hooks rolled back");
        check(std::memcmp(code,first.data(),first.size())==0,"Original bytes restored");
        void* original=nullptr; one.original_out=&original;
        auto shares_receiver = two;
        shares_receiver.original_out = &original;
        const std::array duplicate_receivers{one, shares_receiver};
        rejects([&]{ manager.install("duplicate_receivers", duplicate_receivers); },
                "Distinct hooks cannot publish to the same original trampoline receiver");
        check(manager.count() == 0 && !original && call(0) == 7 && call(64) == 11,
              "Invalid receiver plan leaves code and original pointer untouched");
        manager.install("a",std::span(&one,1)); check(call(0)==99,"Real inline hook active");
        check(original && reinterpret_cast<DWORD(WINAPI*)()>(original)()==7,"Published original trampoline callable");
        const auto installed_reason=diagnostic(std::span(&overlap,1));
        check(installed_reason.starts_with("Hook conflicts with installed hook") &&
              installed_reason.contains("fixture.exe [feature_one] one at RVA 0x0") &&
              installed_reason.contains("fixture.exe [feature_overlap] overlap at RVA 0x0"),
              "Installed overlap identifies both hooks and their features");
        check(call(0)==99 && manager.count()==1,"Existing module retained after conflict");
        const auto entries = manager.overlapping(5, 1);
        check(entries.size() == 1 && entries[0].length == 6 && entries[0].displaced == 5 &&
              manager.overlapping(6, 1).empty(), "Registry distinguishes audited, displaced and adjacent ranges");
        const auto installed_byte = code[0];
        code[0] = 0xcc;
        check(manager.recheck() == 1 && !manager.remove("a") && code[0] == 0xcc && original,
              "Foreign overwrite is observed and prevents physical rollback");
        code[0] = installed_byte;
        check(manager.recheck() == 0 && !manager.remove("unknown"), "Restored patch and unknown ownership");
        manager.remove("a"); check(call(0)==7 && manager.count()==0 && !original,"Removal restores original and clears receiver");
        rf::HookRequest middle{"middle",133,{0x90,0x90,0x90,0x90,0x90,0xc3},rf::HookKind::mid_hook,reinterpret_cast<void*>(mid)};
        manager.install("mid",std::span(&middle,1)); check(call(128)==41,"Real MidHook register edit");
        manager.remove("mid"); check(call(128)==7,"MidHook restore");
        const rf::HookRequest raw{"operand", 65, {11}, rf::HookKind::bytes, nullptr,
                                  nullptr, "fixture_operand", "fixture", {37}};
        const std::array mixed{raw, one};
        rejects([&]{ manager.install_test_failure("mixed", mixed, 1); }, "Rollback a byte patch when a later hook fails");
        check(manager.count() == 0 && !original && call(64) == 11, "Mixed rollback restores the operand");
        manager.install("mixed", mixed);
        check(call(0) == 99 && call(64) == 37, "A named byte patch and detour can share one group");
        const auto raw_range = manager.overlapping(65, 1);
        check(raw_range.size() == 1 && raw_range[0].kind == rf::HookKind::bytes &&
              raw_range[0].owner == "fixture" && raw_range[0].length == 1, "Byte patches own their exact span");
        rejects([&]{ manager.install("conflicting_hook", std::span(&two, 1)); },
                "Registered byte patch conflicts with an overlapping detour");
        code[65] = 38;
        check(manager.recheck() == 1 && !manager.remove("mixed") && call(0) == 99 && call(64) == 38,
              "Foreign edit prevents rollback of the whole byte-patch group");
        code[65] = 37;
        check(manager.remove("mixed") && !original && call(0) == 7 && call(64) == 11,
              "Mixed removal restores both sites");
        manager.install_additional("late_owner", std::span(&raw, 1));
        manager.install_additional("late_owner", std::span(&one, 1));
        check(manager.remove("late_owner") && !original && call(0) == 7 && call(64) == 11,
              "Removal includes all separately installed groups owned by the plugin");

        const std::array capacity_raw{
            rf::HookRequest{"first operand", 1, {7}, rf::HookKind::bytes, nullptr, nullptr, "capacity", "fixture", {17}},
            rf::HookRequest{"second operand", 65, {11}, rf::HookKind::bytes, nullptr, nullptr, "capacity", "fixture", {21}},
        };
        manager.install("layout", capacity_raw);
        manager.install_additional("layout", std::span(&middle, 1));
        auto updated = capacity_raw;
        updated[0].expected = {17};
        updated[0].replacement = {27};
        updated[1].expected = {21};
        updated[1].replacement = {31};
        check(!manager.rewrite_byte_group_test_failure("layout", "capacity", updated, 1) &&
              call(0) == 17 && call(64) == 21 && call(128) == 41 && manager.recheck() == 0,
              "Restore the previous live state after a later write fails");
        check(!manager.rewrite_byte_group("layout", "capacity", std::span(updated).first(1)),
              "Reject a partial retarget of an owned group");
        auto duplicate = updated;
        duplicate[1] = duplicate[0];
        check(!manager.rewrite_byte_group("layout", "capacity", duplicate),
              "Each owned span can appear only once in a retarget transaction");
        code[65] = 22;
        check(!manager.rewrite_byte_group("layout", "capacity", updated) && call(0) == 17 && call(64) == 22,
              "An unknown writer at a later site prevents all writes");
        code[65] = 21;
        check(manager.rewrite_byte_group("layout", "capacity", updated) &&
              call(0) == 27 && call(64) == 31 && call(128) == 41 && manager.recheck() == 0,
              "Retarget both owned sites while leaving the other feature intact");
        check(!manager.rewrite_byte_group("layout", "capacity", updated) && call(0) == 27 && call(64) == 31,
              "Replaying an obsolete plan leaves the new layout intact");
        check(manager.remove("layout") && call(0) == 7 && call(64) == 11 && call(128) == 7,
              "Removal after a retarget restores the actual stock bytes and the adjacent feature");

        DWORD old_protection{};
        check(VirtualProtect(code + page_size, page_size, PAGE_READONLY, &old_protection) != FALSE,
              "Set the fixture's second page to read-only");
        const rf::HookRequest across_pages{"across_pages", page_size - 1, {0, 0}, rf::HookKind::bytes,
                                           nullptr, nullptr, {}, {}, {12, 34}};
        manager.install("pages", std::span(&across_pages, 1));
        check(code[page_size - 1] == 12 && code[page_size] == 34, "Byte writes can cross a protection boundary");
        MEMORY_BASIC_INFORMATION first_page{}, second_page{};
        check(VirtualQuery(code, &first_page, sizeof(first_page)) &&
              VirtualQuery(code + page_size, &second_page, sizeof(second_page)) &&
              first_page.Protect == PAGE_EXECUTE_READWRITE && second_page.Protect == PAGE_READONLY,
              "Byte patches restore the original protection of each page");
        check(manager.remove("pages") && code[page_size - 1] == 0 && code[page_size] == 0,
              "Byte patch removal restores bytes across both pages");
        check(rf::ranges_overlap(0xfffffff0,32,0xfffffffc,8),"Overlap arithmetic does not wrap");
        if(argc==2) {
            auto game=rf::inspect_binary(argv[1]); check(rf::is_ee2024(game),"Actual 2024 file identity");
            std::cout<<"Actual EE2024 hash/GUID/age matched (read-only)\n";
        }
        std::cout<<"PASS: config, quoting, PE, identity, audit gate, real hooks, conflict and activation rollback\n";
        return 0;
    } catch(const std::exception& ex) { std::cerr<<"FAIL: "<<ex.what()<<"\n"; return 1; }
}
