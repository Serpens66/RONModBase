#include "core/config.hpp"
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
int wmain(int argc,wchar_t** argv) {
    try {
        check(rf::sha256({})=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","SHA256 empty");
        const auto config = rf::parse_config("\xef\xbb\xbf[fixes]\r\nlocal_mod_scripts=true\r\nexample_option=true\r\n");
        check(config.enabled("local_mod_scripts"), "Enable platform feature");
        check(config.enabled("example_option"), "Consumer option is available");
        check(!config.enabled("game_restart"), "Unspecified option is off");
        rejects([] { rf::parse_config("[fixes]\nlocal_mod_scripts=yes"); }, "Reject malformed boolean");
        rejects([] { rf::parse_config("[fixes]\ninvalid-id=true"); }, "Reject invalid setting key");
        rejects([] { rf::parse_config("[fixes]\nexample=true\nexample=false"); }, "Reject duplicate setting");
        rejects([] { rf::parse_config("[plugins]\nexample=true\nexample=false"); }, "Reject duplicate plugin");
        for(auto arg:{L"",L"a b",L"x\"y",L"trailing\\",L"\\\\\"",L"Grüße"}) {
            int count{}; auto command=L"fixture "+rf::quote_argument(arg);
            auto parsed=CommandLineToArgvW(command.c_str(),&count);
            check(parsed!=nullptr,"Parse quoted argument"); bool correct=count==2 && std::wstring(parsed[1])==arg; LocalFree(parsed); check(correct,"Roundtrip argument");
        }
        auto own=rf::read_file(rf::module_path()); auto identity=rf::inspect_pe(own);
        check(identity.machine==IMAGE_FILE_MACHINE_I386 && !identity.guid.empty(),"PE32 fixture parse");
        check(!rf::is_ee2024(identity),"Unknown host rejected");
        rf::BuildIdentity known{rf::ee2024_hash,rf::ee2024_guid,1,IMAGE_FILE_MACHINE_I386};
        check(rf::is_ee2024(known),"Known complete identity");
        for(auto which:{0,1,2}) { auto bad=known; if(which==0) bad.sha256[0]='0'; if(which==1) bad.guid[0]='0'; if(which==2) bad.age=2; check(!rf::is_ee2024(bad),"Hash/GUID/age mismatch rejected"); }
        rejects([&]{rf::inspect_pe(std::span(own).first(20));},"Truncated PE rejected");
        auto corrupted=own; corrupted[0]=0; rejects([&]{rf::inspect_pe(corrupted);},"Malformed header rejected");
        auto code=static_cast<std::uint8_t*>(VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
        check(code!=nullptr,"Allocate fixture code");
        struct Free { void* p; ~Free(){VirtualFree(p,0,MEM_RELEASE);} } release{code};
        const std::vector<std::uint8_t> first{0xb8,7,0,0,0,0xc3}, second{0xb8,11,0,0,0,0xc3};
        std::copy(first.begin(),first.end(),code); std::copy(second.begin(),second.end(),code+64);
        const std::array<std::uint8_t,11> third{0xb8,7,0,0,0,0x90,0x90,0x90,0x90,0x90,0xc3};
        std::copy(third.begin(),third.end(),code+128); check(FlushInstructionCache(GetCurrentProcess(),code,4096)!=FALSE,"Flush fixture");
        auto call=[&](int offset) { return reinterpret_cast<DWORD(WINAPI*)()>(code+offset)(); };
        rf::HookManager manager(code,4096,"fixture.exe");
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
        check(rf::ranges_overlap(0xfffffff0,32,0xfffffffc,8),"Overlap arithmetic does not wrap");
        if(argc==2) {
            auto game=rf::inspect_binary(argv[1]); check(rf::is_ee2024(game),"Actual 2024 file identity");
            std::cout<<"Actual EE2024 hash/GUID/age matched (read-only)\n";
        }
        std::cout<<"PASS: config, quoting, PE, identity, audit gate, real hooks, conflict and activation rollback\n";
        return 0;
    } catch(const std::exception& ex) { std::cerr<<"FAIL: "<<ex.what()<<"\n"; return 1; }
}
