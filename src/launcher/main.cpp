#include "core/api.hpp"
#include "mods/virtual_rules.hpp"
#include "core/launcher_language.hpp"
#include "core/config.hpp"
#include "core/managed_plan.hpp"
#include "core/platform.hpp"
#include "core/xml_temp.hpp"
#include "game/ee2024/build.hpp"
#include "mods/artifact_sidecar.hpp"
#include "game_arguments.hpp"
#include "manager_ui.hpp"
#include "session_status.hpp"
#include "laa_executable.hpp"
#include <tlhelp32.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition,const char* description) {
    if(!condition) throw std::runtime_error(std::string(description)+" (Win32="+std::to_string(GetLastError())+")");
}
struct Child {
    PROCESS_INFORMATION info{};
    bool detached=false,finished=false;
    ~Child() {
        if(info.hProcess && !finished) {
            TerminateProcess(info.hProcess,125);
            if(!detached) {
                // Termination itself generates events; consume them instead of waiting
                // on a process which the debugger is still holding at EXIT_PROCESS.
                const auto deadline=GetTickCount64()+5000;
                while(GetTickCount64()<deadline) {
                    DEBUG_EVENT event{};
                    if(!WaitForDebugEvent(&event,50)) continue;
                    if(event.dwDebugEventCode==LOAD_DLL_DEBUG_EVENT && event.u.LoadDll.hFile) CloseHandle(event.u.LoadDll.hFile);
                    ContinueDebugEvent(event.dwProcessId,event.dwThreadId,DBG_CONTINUE);
                    if(event.dwDebugEventCode==EXIT_PROCESS_DEBUG_EVENT) break;
                }
            }
            WaitForSingleObject(info.hProcess,1000);
            rf::xml_temp::cleanup_completed(info.hProcess);
        }
        if(info.hThread) CloseHandle(info.hThread);
        if(info.hProcess) CloseHandle(info.hProcess);
    }
};
struct RemoteBuffer {
    HANDLE process; void* pointer{};
    RemoteBuffer(HANDLE p,const void* data,std::size_t size) : process(p) {
        pointer=VirtualAllocEx(p,nullptr,size,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
        require(pointer!=nullptr,"VirtualAllocEx"); SIZE_T written{};
        if(!WriteProcessMemory(p,pointer,data,size,&written) || written!=size) { VirtualFreeEx(p,pointer,0,MEM_RELEASE); pointer=nullptr; throw std::runtime_error("WriteProcessMemory buffer failed"); }
    }
    ~RemoteBuffer(){ if(pointer) VirtualFreeEx(process,pointer,0,MEM_RELEASE); }
};
void close_event_handles(const DEBUG_EVENT& event,const PROCESS_INFORMATION&) {
    if(event.dwDebugEventCode==LOAD_DLL_DEBUG_EVENT && event.u.LoadDll.hFile) CloseHandle(event.u.LoadDll.hFile);
    if(event.dwDebugEventCode==CREATE_PROCESS_DEBUG_EVENT) {
        if(event.u.CreateProcessInfo.hFile) CloseHandle(event.u.CreateProcessInfo.hFile);
    }
    // Windows owns event process/thread handles and closes them on continued exit
    // events. Closing them here permits handle reuse and a later double-close.
}
DWORD continue_status(const DEBUG_EVENT& event) {
    return event.dwDebugEventCode==EXCEPTION_DEBUG_EVENT ? DBG_EXCEPTION_NOT_HANDLED : DBG_CONTINUE;
}
void write_code(HANDLE process,void* pointer,const void* bytes,std::size_t size) {
    DWORD previous{}; require(VirtualProtectEx(process,pointer,size,PAGE_EXECUTE_READWRITE,&previous)!=FALSE,"VirtualProtectEx code");
    SIZE_T written{}; bool copied=WriteProcessMemory(process,pointer,bytes,size,&written) && written==size;
    DWORD unused{}; bool restored=VirtualProtectEx(process,pointer,size,previous,&unused)!=FALSE;
    require(copied && restored,"Write/restore code"); require(FlushInstructionCache(process,pointer,size)!=FALSE,"FlushInstructionCache");
}
// Run loader initialization, but stop at the PE entry point before application code/UI.
void pause_at_entry(Child& child,std::uint32_t entry_rva) {
    void* entry=nullptr; std::uint8_t original{}; bool initial_break_seen=false;
    auto deadline=GetTickCount64()+30000;
    while(GetTickCount64()<deadline) {
        DEBUG_EVENT event{};
        if(!WaitForDebugEvent(&event,100)) { require(GetLastError()==ERROR_SEM_TIMEOUT,"WaitForDebugEvent"); continue; }
        DWORD status=continue_status(event);
        if(event.dwDebugEventCode==CREATE_PROCESS_DEBUG_EVENT) {
            entry=static_cast<std::uint8_t*>(event.u.CreateProcessInfo.lpBaseOfImage)+entry_rva;
            SIZE_T got{}; require(ReadProcessMemory(child.info.hProcess,entry,&original,1,&got)&&got==1,"Read entry point");
            std::uint8_t trap=0xcc; write_code(child.info.hProcess,entry,&trap,1);
        }
        if(event.dwDebugEventCode==EXCEPTION_DEBUG_EVENT && event.u.Exception.ExceptionRecord.ExceptionCode==EXCEPTION_BREAKPOINT) {
            if(entry && event.u.Exception.ExceptionRecord.ExceptionAddress==entry && event.dwThreadId==child.info.dwThreadId) {
                write_code(child.info.hProcess,entry,&original,1);
                CONTEXT context{}; context.ContextFlags=CONTEXT_CONTROL;
                require(GetThreadContext(child.info.hThread,&context)!=FALSE,"Get entry context");
                context.Eip=static_cast<DWORD>(reinterpret_cast<std::uintptr_t>(entry));
                require(SetThreadContext(child.info.hThread,&context)!=FALSE,"Restore entry context");
                require(SuspendThread(child.info.hThread)!=static_cast<DWORD>(-1),"Suspend entry thread");
                close_event_handles(event,child.info);
                require(ContinueDebugEvent(event.dwProcessId,event.dwThreadId,DBG_CONTINUE)!=FALSE,"Continue entry event");
                return;
            }
            // Handle only the expected loader's initial breakpoint, never arbitrary exceptions.
            if(!initial_break_seen && event.dwThreadId==child.info.dwThreadId) { initial_break_seen=true; status=DBG_CONTINUE; }
        }
        const bool exited=event.dwDebugEventCode==EXIT_PROCESS_DEBUG_EVENT;
        close_event_handles(event,child.info);
        require(ContinueDebugEvent(event.dwProcessId,event.dwThreadId,status)!=FALSE,"Continue startup event");
        if(exited) throw std::runtime_error("Child exited before entry gate");
    }
    throw std::runtime_error("Timed out before entry gate");
}
std::uintptr_t remote_module(DWORD pid,std::wstring_view name) {
    rf::Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE|TH32CS_SNAPMODULE32,pid));
    require(static_cast<bool>(snapshot),"Module snapshot"); MODULEENTRY32W module{}; module.dwSize=sizeof(module);
    if(Module32FirstW(snapshot.get(),&module)) do {
        if(_wcsicmp(module.szModule,std::wstring(name).c_str())==0) return reinterpret_cast<std::uintptr_t>(module.modBaseAddr);
    } while(Module32NextW(snapshot.get(),&module));
    throw std::runtime_error("Remote module not found: "+rf::utf8(name));
}
void* remote_load_library(DWORD pid) {
    auto local=GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"LoadLibraryW"); require(local!=nullptr,"Resolve LoadLibraryW");
    HMODULE owner{};
    require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(local),&owner)!=FALSE,"Resolve actual export owner");
    auto name=std::filesystem::path(rf::module_path(owner)).filename().wstring();
    auto offset=reinterpret_cast<std::uintptr_t>(local)-reinterpret_cast<std::uintptr_t>(owner);
    return reinterpret_cast<void*>(remote_module(pid,name)+offset);
}
DWORD run_remote(Child& child,void* start,void* argument) {
    rf::Handle thread(CreateRemoteThread(child.info.hProcess,nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(start),argument,0,nullptr));
    require(static_cast<bool>(thread),"CreateRemoteThread");
    const auto thread_id=GetThreadId(thread.get()); require(thread_id!=0,"Get bootstrap thread ID");
    auto deadline=GetTickCount64()+30000;
    while(GetTickCount64()<deadline) {
        DEBUG_EVENT event{};
        if(!WaitForDebugEvent(&event,50)) { require(GetLastError()==ERROR_SEM_TIMEOUT,"Wait remote debug event"); continue; }
        bool exited=event.dwDebugEventCode==EXIT_PROCESS_DEBUG_EVENT;
        const bool bootstrap_exited=event.dwDebugEventCode==EXIT_THREAD_DEBUG_EVENT && event.dwThreadId==thread_id;
        const auto result=bootstrap_exited ? event.u.ExitThread.dwExitCode : 0;
        auto status=continue_status(event); close_event_handles(event,child.info);
        require(ContinueDebugEvent(event.dwProcessId,event.dwThreadId,status)!=FALSE,"Continue remote loader event");
        if(exited) throw std::runtime_error("Child exited during bootstrap");
        // Thread-handle signaling races debug-event delivery. The exact exit event
        // must be continued before the debugger can detach reliably.
        if(bootstrap_exited) return result;
    }
    throw std::runtime_error("Remote bootstrap timed out");
}
void copy_path(wchar_t (&destination)[1024],const std::filesystem::path& path) {
    auto value=std::filesystem::absolute(path).wstring();
    if(value.size()>=1024) throw std::runtime_error("Bootstrap path too long");
    std::copy(value.begin(),value.end(),destination);
}
struct GameResult {
    DWORD exit;
    std::wstring restart_command;
    bool bootstrap_failed{};
    bool confirmed{};
};

std::wstring bootstrap_diagnostic(const std::filesystem::path& log, std::uintmax_t offset, DWORD status) {
    std::ifstream input(log, std::ios::binary);
    input.seekg(static_cast<std::streamoff>(offset));
    std::string line, reason;
    while (std::getline(input, line)) {
        if (line.starts_with("Plugin preflight rejected:") || line.starts_with("Plugin startup rejected:") ||
            line.starts_with("Configuration rejected:")) reason = line;
    }
    if (!reason.empty()) return rf::manager::wide(reason);
    return L"RONModBase: " + std::to_wstring(status);
}

GameResult run_game(const std::filesystem::path& game, const std::filesystem::path& dll,
                    const std::filesystem::path& config, const std::filesystem::path& log,
                    const rf::BuildIdentity& identity, const rf::BuildIdentity& dll_identity,
                    rf::Log& logger, std::wstring& command, bool restarted, bool observe_artifacts,
                    HANDLE workshop_mapping, bool large_address_aware, HANDLE installation_lock) {
    rf::Handle mapping;
    std::unique_ptr<rf::PendingRestart, decltype(&UnmapViewOfFile)> restart(nullptr, &UnmapViewOfFile);
    rf::Handle artifact_mapping;
    std::unique_ptr<const rf::mods::ArtifactOutbox, decltype(&UnmapViewOfFile)> artifacts(nullptr, &UnmapViewOfFile);
    if (rf::is_ee2024(identity)) {
        mapping = rf::Handle(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                               sizeof(rf::PendingRestart), nullptr));
        require(static_cast<bool>(mapping), "Create managed restart channel");
        restart.reset(static_cast<rf::PendingRestart*>(
            MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, sizeof(rf::PendingRestart))));
        require(static_cast<bool>(restart), "Map managed restart channel");
    }
    if (observe_artifacts) {
        artifact_mapping = rf::Handle(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            sizeof(rf::mods::ArtifactOutbox), nullptr));
        if (artifact_mapping) artifacts.reset(static_cast<const rf::mods::ArtifactOutbox*>(
            MapViewOfFile(artifact_mapping.get(), FILE_MAP_READ, 0, 0, sizeof(rf::mods::ArtifactOutbox))));
        if (!artifacts) logger.write("MODARTIFACT outbox unavailable");
    }

    const DWORD creation_flags = DEBUG_ONLY_THIS_PROCESS | (restarted ? DETACHED_PROCESS : 0);
    Child child; STARTUPINFOW startup{}; startup.cb=sizeof(startup);
    require(CreateProcessW(game.c_str(),command.data(),nullptr,nullptr,FALSE,creation_flags,nullptr,game.parent_path().c_str(),&startup,&child.info)!=FALSE,"CreateProcessW");
    // The named lock must also outlive a launcher crash after detaching.
    if (installation_lock)
        require(rf::launcher::retain_installation_lock(installation_lock,child.info.hProcess),
                "Hold manager lock until child exit");
    logger.write("OWNED_PID="+std::to_string(child.info.dwProcessId));
    require(DebugSetProcessKillOnExit(FALSE)!=FALSE,"DebugSetProcessKillOnExit");
    pause_at_entry(child,identity.entry_rva); logger.write("ENTRY_GATE: application entry point not executed");
    auto library_path=dll.wstring();
    RemoteBuffer remote_path(child.info.hProcess,library_path.c_str(),(library_path.size()+1)*sizeof(wchar_t));
    auto loaded=run_remote(child,remote_load_library(child.info.dwProcessId),remote_path.pointer);
    if(!loaded) throw std::runtime_error("Remote LoadLibraryW returned null");
    auto remote_base=remote_module(child.info.dwProcessId,dll.filename().wstring());
    auto local=LoadLibraryExW(dll.c_str(),nullptr,DONT_RESOLVE_DLL_REFERENCES); require(local!=nullptr,"Map initializer export");
    auto exported=GetProcAddress(local,"RoNFixesInitialize");
    auto offset=exported ? reinterpret_cast<std::uintptr_t>(exported)-reinterpret_cast<std::uintptr_t>(local) : 0;
    FreeLibrary(local); if(!offset || offset>=dll_identity.image_size) throw std::runtime_error("Initializer export missing/forwarded");
    rf::BootstrapRequest request; copy_path(request.config_path,config); copy_path(request.log_path,log);
    if (mapping) {
        HANDLE remote_mapping{};
        require(DuplicateHandle(GetCurrentProcess(), mapping.get(), child.info.hProcess,
                                &remote_mapping, 0, FALSE, DUPLICATE_SAME_ACCESS) != FALSE,
                "Duplicate restart channel into the owned game");
        request.restart_mapping = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(remote_mapping));
    }
    if (artifacts) {
        HANDLE remote_mapping{};
        if (DuplicateHandle(GetCurrentProcess(), artifact_mapping.get(), child.info.hProcess,
                            &remote_mapping, 0, FALSE, DUPLICATE_SAME_ACCESS))
            request.artifact_mapping = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(remote_mapping));
        else
            logger.write("MODARTIFACT could not duplicate outbox");
    }
    if (workshop_mapping) {
        HANDLE remote_workshop{};
        require(DuplicateHandle(GetCurrentProcess(), workshop_mapping, child.info.hProcess,
                               &remote_workshop, FILE_MAP_READ, FALSE, 0) != FALSE,
                "Duplicate approved Workshop selection into the owned game");
        request.workshop_mapping = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(remote_workshop));
    }
    rf::launcher::SessionStatus session(config, logger, large_address_aware);
    if (mapping) session.connect(child.info.hProcess, child.info.dwProcessId, request);
    std::error_code status_error;
    const auto status_offset = std::filesystem::file_size(log, status_error);
    RemoteBuffer remote_request(child.info.hProcess,&request,sizeof(request));
    auto status=run_remote(child,reinterpret_cast<void*>(remote_base+offset),remote_request.pointer);
    logger.write("INITIALIZATION_STATUS="+std::to_string(status));
    if(status!=static_cast<DWORD>(rf::Status::ok)) {
        session.failed(rf::utf8(bootstrap_diagnostic(log, status_error ? 0 : status_offset, status)));
        std::cerr<<"RONModBase refused initialization (status "<<status<<"). See "<<rf::utf8(log.wstring())<<"\n"; return {status,{},true};
    }
    session.start();
    require(DebugActiveProcessStop(child.info.dwProcessId)!=FALSE,"Detach bootstrap debugger"); child.detached=true;
    require(ResumeThread(child.info.hThread)!=static_cast<DWORD>(-1),"Resume application");
    logger.write("APPLICATION_RELEASED");
    require(session.wait(child.info.hProcess),"Wait application");
    DWORD exit{}; require(GetExitCodeProcess(child.info.hProcess,&exit)!=FALSE,"Get application exit");
    child.finished=true;
    session.finish(exit);
    if (const auto removed = rf::xml_temp::cleanup_completed(child.info.hProcess))
        logger.write("XML_TEMP_DIRECTORIES_REMOVED=" + std::to_string(removed));
    if (artifacts) rf::mods::drain_artifact_outbox(*artifacts);
    const auto length = restart ? restart->length : 0;
    if (length == 0) {
        logger.write("APPLICATION_EXIT="+std::to_string(exit));
        return {exit,{},false,session.confirmed()};
    }
    if (exit != 8008 || length < 0 || static_cast<std::size_t>(length) >= rf::restart_command_capacity ||
        restart->command_line[length] != L'\0')
        throw std::runtime_error("Invalid managed restart from the owned game");
    logger.write("APPLICATION_RESTART="+std::to_string(child.info.dwProcessId));
    return {exit,std::wstring(restart->command_line, static_cast<std::size_t>(length)),false,session.confirmed()};
}

// Keep double-click discovery, payload verification and the Steam environment in
// one place. The installed script returns here with explicit --game arguments.
int start_interactive(const std::filesystem::path& root, const std::wstring& lobby = {}) {
    const auto starter = root / L"Start-RONModBase.ps1";
    if (!std::filesystem::is_regular_file(starter))
        throw std::runtime_error("Start-RONModBase.ps1 is missing.");
    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    require(length && length < MAX_PATH, "GetSystemDirectoryW");
    const auto powershell = std::filesystem::path(system) / L"WindowsPowerShell\\v1.0\\powershell.exe";
    auto command = rf::quote_argument(powershell.wstring()) +
        L" -NoProfile -STA -ExecutionPolicy Bypass -File " + rf::quote_argument(starter.wstring()) + L" -DirectStart";
    if (!lobby.empty()) command += L" -ConnectLobby " + lobby;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    require(CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                           nullptr, root.c_str(), &startup, &process), "Start Windows PowerShell");
    rf::Handle handle(process.hProcess), thread(process.hThread);
    require(WaitForSingleObject(handle.get(), INFINITE) == WAIT_OBJECT_0, "Wait for Windows starter");
    DWORD result{};
    require(GetExitCodeProcess(handle.get(), &result), "Read starter result");
    // The starter has already shown the supported and detected Steam builds.
    if (result == static_cast<DWORD>(rf::Status::unsupported_build)) return static_cast<int>(result);
    if (result) throw std::runtime_error("Start-RONModBase.ps1 / Exit " + std::to_string(result));
    return 0;
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        auto root=std::filesystem::path(rf::module_path()).parent_path();
        if (argc == 1) return start_interactive(root);
        if (std::wstring_view(argv[1]) == L"--steam") {
            const std::vector<std::wstring> steam_args(argv + 2, argv + argc);
            return start_interactive(root, rf::launcher::steam_lobby(steam_args));
        }
        std::filesystem::path game,dll=root/L"RONModBase.dll",config=root/L"RONModBase.ini",log=root/L"logs"/L"RONModBase.log";
        std::vector<std::wstring> arguments;
        rf::WorkshopRequest workshop_request;
        bool managed = false;
        for(int i=1;i<argc;++i) {
            std::wstring_view arg=argv[i];
            if(arg==L"--") { for(++i;i<argc;++i) arguments.emplace_back(argv[i]); break; }
            if (arg == L"--manage-mods") { managed = true; continue; }
            if (arg == L"--no-workshop" || arg == L"--workshop-status" ||
                arg == L"--workshop-approve" || arg == L"--workshop-revoke") {
                if (workshop_request.action != rf::WorkshopAction::start)
                    throw std::runtime_error("Choose only one Workshop mode");
                if (arg == L"--no-workshop") workshop_request.action = rf::WorkshopAction::disabled;
                else if (arg == L"--workshop-status") workshop_request.action = rf::WorkshopAction::status;
                else {
                    if (i + 1 >= argc) throw std::runtime_error("Expected a Workshop item selection");
                    workshop_request.action = arg == L"--workshop-approve"
                        ? rf::WorkshopAction::approve : rf::WorkshopAction::revoke;
                    workshop_request.selection = argv[++i];
                }
                continue;
            }
            if(i+1>=argc) throw std::runtime_error("Expected --game EXE [--dll DLL] [--config INI] [--log LOG] [-- game arguments]");
            if(arg==L"--game") game=rf::host_path(argv[++i]); else if(arg==L"--dll") dll=rf::host_path(argv[++i]);
            else if(arg==L"--config") config=rf::host_path(argv[++i]); else if(arg==L"--log") log=rf::host_path(argv[++i]);
            else throw std::runtime_error("Unknown launcher argument");
        }
        if(game.empty()) throw std::runtime_error("--game is required");
        game=std::filesystem::absolute(game); dll=std::filesystem::absolute(dll);
        const auto source_game = game;
        auto identity=rf::inspect_binary(game); auto dll_identity=rf::inspect_binary(dll);
        bool large_address_aware = false;
        try { large_address_aware = rf::load_config(config).large_address_aware; }
        catch (const std::exception&) { /* Preserve the bootstrap's normal configuration error path. */ }
        if(dll_identity.machine!=IMAGE_FILE_MACHINE_I386) throw std::runtime_error("DLL must be x86");
        rf::Log logger(log); logger.write("Launcher " RONMODBASE_RELEASE_VERSION "; "+rf::environment_description()+"; game="+rf::utf8(game.wstring()));
        rf::WorkshopSession workshop;
        std::optional<rf::Config> managed_profile;
        if (managed && rf::is_ee2024(identity) &&
            (workshop_request.action == rf::WorkshopAction::start || workshop_request.action == rf::WorkshopAction::disabled)) {
            managed_profile = rf::load_config(config);
        } else if (rf::is_ee2024(identity) && workshop_request.action != rf::WorkshopAction::disabled) {
            std::optional<rf::Config> profile;
            try { profile = rf::load_config(config); }
            catch (const std::exception&) {
                if (workshop_request.action != rf::WorkshopAction::start) throw;
                // The bootstrap reports invalid profiles in its normal error path.
            }
            if (profile && !workshop.prepare(workshop_request, game, *profile, logger)) {
                logger.write("WORKSHOP_COMMAND_STATUS=0");
                return 0;
            }
        } else if (workshop_request.action != rf::WorkshopAction::start &&
                   workshop_request.action != rf::WorkshopAction::disabled) {
            throw std::runtime_error("Workshop discovery requires the supported game build");
        }
        std::wstring command;
        bool restarted = false;
        rf::Handle managed_guard;
        std::wstring managed_failure;
        bool choose_mods = managed_profile.has_value();
        for (;;) {
            if (choose_mods) {
                if (!rf::manage_mods(std::filesystem::absolute(config).parent_path(), game, log, config, *managed_profile,
                    logger, workshop_request.action == rf::WorkshopAction::disabled, managed_failure, managed_guard, workshop, large_address_aware)) {
                    logger.write("MOD_MANAGER_CANCELLED");
                    return 0;
                }
                choose_mods = false;
            }
            const bool recovering = managed_profile && rf::manager::recovery_intervened();
            const bool once = managed_profile && rf::manager::recovery_launch();
            if (recovering) {
                arguments.clear();
                command.clear();
                restarted=false;
                rf::manager::pending_share.clear();
                logger.write(once ? "XMLRECOVERY mode=once arguments=cleared" :
                                    "XMLRECOVERY mode=review arguments=cleared");
            }
            if (once) {
                for (auto key : {L"RONMODBASE_VIRTUAL_DIGEST",L"RONMODBASE_VIRTUAL_PACKAGE",
                                 L"RONMODBASE_VIRTUAL_PRESET_DIR"})
                    if (GetEnvironmentVariableW(key,nullptr,0))
                        require(SetEnvironmentVariableW(key,nullptr)!=FALSE,"Clear virtual selection");
#ifdef RONMODBASE_LOAD_PROBE
                rf::xml_load_test::disable_probe();
#endif
            }
            auto prepared = rf::launcher::select_game_executable(source_game, large_address_aware);
            game = prepared.path;
            identity = prepared.identity;
            if (large_address_aware) {
                logger.write(std::string("ENGINE_MODE=large_address_aware; derivative=") +
                    (prepared.created ? "created" : "reused") + "; game=" + rf::utf8(game.wstring()) + "; SHA256=" + identity.sha256);
            } else {
                logger.write("ENGINE_MODE=stock; game=" + rf::utf8(game.wstring()) + "; SHA256=" + identity.sha256);
            }
            if (!restarted) {
                command = rf::launcher::game_command(game.wstring(), arguments,
                    rf::is_ee2024(identity) && identity.sha256 == rf::ee2024_hash,recovering);
            }
            bool observe_artifacts = false;
            if (managed_profile && workshop.mapping()) {
                // A user-confirmed dependency may change observation in either direction.
                // Keep the launcher's artifact channel aligned with the host on every restart.
                auto effective = *managed_profile;
                rf::apply_managed_plan(effective, &workshop.plan());
                observe_artifacts = effective.enabled("mod_observation");
            } else if (rf::is_ee2024(identity)) {
                try { observe_artifacts = rf::load_config(config).enabled("mod_observation"); }
                catch (const std::exception&) {
                    // The bootstrap reports invalid profiles in its normal error path.
                }
            }
            if (observe_artifacts) rf::configure_runtime_log(log);
            std::error_code log_error;
            const auto offset = managed_profile ? std::filesystem::file_size(log, log_error) : 0;
            rf::mod_settings::pilot_launch(game.parent_path(),config,managed_profile && rf::manager::recovery_launch(),logger);
#ifdef RONMODBASE_LOAD_PROBE
            if (rf::xml_load_test::pilot_enabled() && (!managed_profile || rf::manager::recovery_launch()))
                throw std::runtime_error("Virtual XML test requires a monitored managed launch");
#endif
            if (managed_profile) rf::manager::begin_monitored_launch();
            auto result = run_game(game, dll, config, log, identity, dll_identity, logger, command, restarted, observe_artifacts, workshop.mapping(), large_address_aware, managed_guard.get());
            bool before_import=true;
#ifdef RONMODBASE_LOAD_PROBE
            auto& monitor=rf::xml_load_test::launch_monitor;
            if (monitor.enabled())
                before_import=monitor.result.stage==rf::xml_load_test::Stage::ready &&
                              rf::xml_load_test::valid_snapshot(monitor.result);
#endif
            if (managed_profile && (!result.restart_command.empty() || !rf::manager::pending_share.empty())) {
                // Both kinds of handoff require the same confirmed, completed predecessor.
                if (!result.bootstrap_failed &&
                    rf::launcher::permit_handoff(result.exit,result.confirmed,recovering,before_import) &&
                    rf::manager::authorize_handoff()) {
#ifdef RONMODBASE_LOAD_PROBE
                    monitor={};
#endif
                } else {
                    logger.write("MANAGED_HANDOFF_REFUSED");
                    rf::manager::pending_share.clear();
                    result.restart_command.clear();
                }
            }
            if (result.bootstrap_failed && managed_profile) {
                rf::manager::pending_share.clear();
                if (recovering) return static_cast<int>(result.exit);
#ifdef RONMODBASE_LOAD_PROBE
                if (monitor.enabled()) return static_cast<int>(result.exit);
#endif
                managed_failure = bootstrap_diagnostic(log, log_error ? 0 : offset, result.exit);
                workshop = {};
                command.clear();
                restarted = false;
                choose_mods = true;
                continue;
            }
            if (managed_profile && result.exit==8008 && result.restart_command.empty() && !rf::manager::pending_share.empty()) {
                workshop={};
                managed_failure.clear();
                command.clear();
                restarted=false;
                choose_mods=true;
                continue;
            }
            rf::manager::pending_share.clear();
            if (result.restart_command.empty()) {
                if (managed_profile) rf::manager::finish_monitored_launch(result.exit,result.confirmed);
                return static_cast<int>(result.exit);
            }
            // CreateProcessW receives the exact native line and explicit
            // application path, including the original WinMain argument tail.
            command = std::move(result.restart_command);
            restarted = true;
        }
    } catch (const std::exception& ex) {
        std::cerr << "RONModBaseLauncher: " << ex.what() << "\n";
        if (argc == 1) {
            const bool german = rf::launcher_german();
            const auto hint = german ?
                L"RONModBase konnte nicht gestartet werden. Bitte die Meldung im Konsolenfenster beachten. "
                L"Steam muss laufen und der komplette Paketordner inklusive Start-RONModBase.ps1 muss vorhanden sein." :
                L"RONModBase could not start. Check the message in the console window. "
                L"Steam must be running and the entire package including Start-RONModBase.ps1 must be present.";
            const auto text = std::wstring(hint) + L"\r\n\r\n" + rf::manager::wide(ex.what());
            MessageBoxW(nullptr, text.c_str(), L"RONModBase", MB_OK | MB_ICONERROR);
        }
        return 125;
    }
}
