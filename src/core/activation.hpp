#pragma once

#include "features.hpp"
#include <windows.h>
#include <cstring>

namespace rf::activation {

// A single host writer and its launcher share an unnamed mapping per child.
// Odd sequence numbers denote a write in progress, even ones a complete UTF-8 snapshot.
struct Channel {
    volatile LONG sequence;
    DWORD version, pid, bytes, warnings, blocked;
    char text[1024 * 1024];
};

// EE 2024 also returns 8008 after a normal menu exit. Only the channel
// determines freshness. A process exit code is a separate observation.
inline const char* end_label(DWORD code, bool stale, bool german) noexcept {
    if (stale) return german ? "Status veraltet" : "Status stale";
    if (code != 0 && code != 8008)
        return german ? "Unerwartetes Prozessende" : "Unexpected process exit";
    return german ? "Sitzung beendet" : "Session ended";
}

struct Report {
    std::string text;
    DWORD warnings{}, blocked{};
    std::string first_failure;
};

inline bool publish(Channel& channel, DWORD pid, const Report& report) noexcept {
    if (report.text.empty() || report.text.size() > sizeof channel.text) return false;
    InterlockedIncrement(&channel.sequence);
    channel.version = 1;
    channel.pid = pid;
    channel.bytes = static_cast<DWORD>(report.text.size());
    channel.warnings = report.warnings;
    channel.blocked = report.blocked;
    std::memcpy(channel.text, report.text.data(), report.text.size());
    InterlockedIncrement(&channel.sequence);
    return true;
}

inline bool read(const Channel& channel, DWORD pid, LONG& previous, Report& result) {
    const auto sequence = channel.sequence;
    if (!sequence || sequence == previous || (sequence & 1)) return false;
    MemoryBarrier();
    const auto bytes = channel.bytes;
    if (!bytes || bytes > sizeof channel.text || channel.version != 1 || channel.pid != pid) return false;
    Report current{std::string(channel.text, bytes), channel.warnings, channel.blocked};
    MemoryBarrier();
    if (sequence != channel.sequence) return false;
    previous = sequence;
    result = std::move(current);
    return true;
}

inline bool renderer(std::string_view id) noexcept {
    return id == "graphics_device_diagnostics" || id == "new_worlds_renderer_profile_guard" ||
           id == "new_worlds_renderer_vertex_overflow";
}

// A profile DLL has no expanded launcher plan. Its callback distinguishes a failed
// request (including an implicit group member) from a disabled switch.
inline void observe_profile(Config& plan, const std::string& id, std::uint32_t status) {
    if (status==RF_FEATURE_ACTIVE_VIA_BUNDLE) plan.planned_bundled.insert(id);
    if (status==RF_FEATURE_UNAVAILABLE && plan.planned_required.contains(id))
        plan.fixes[id]=true;
}

// Only confirmed local features can wait for the renderer. Unknown network effects fail closed.
inline Report describe(const Config& plan, const FeatureSnapshot& actual, bool renderer_loaded, bool german,
                       std::string_view inventory) {
    const auto tr = [german](const char* en, const char* de) { return german ? de : en; };
    Report report;
    std::string active, inactive, pending, failures;
    for (const auto& [id, label] : plan.planned_labels) {
        const auto status = actual.status(id);
        const bool required = plan.planned_required.contains(id);
        const bool expected = plan.enabled(id) || plan.planned_bundled.contains(id);
        const bool running = status == RF_FEATURE_ACTIVE || status == RF_FEATURE_ACTIVE_VIA_BUNDLE;
        auto name = label.empty() || label == id ? id : label + " [" + id + "]";
        if (required) name += " (MP)";
        const auto value = plan.planned_values.find(id);
        if (value != plan.planned_values.end() && (expected || running)) name += " = " + value->second;
        if (!required && expected && !renderer_loaded && renderer(id)) {
            pending += std::string(tr("[Waiting for renderer] ", "[Warte auf Grafikmodul] ")) + name + "\r\n";
        } else if (running != expected) {
            if (required) ++report.blocked;
            else ++report.warnings;
            const auto reason = running ? tr("Active despite being disabled", "Trotz Deaktivierung aktiv") :
                status == RF_FEATURE_NOT_READY ? tr("Not ready", "Noch nicht bereit") :
                status == RF_FEATURE_OFF ? tr("Host reports off", "Host meldet aus") :
                status == RF_FEATURE_UNKNOWN ? tr("No confirmation", "Keine Bestätigung") :
                tr("Unavailable, check prerequisites and hook conflicts", "Nicht verfügbar, Voraussetzungen und Hook-Konflikte prüfen");
            const auto detail = name + " - " + reason;
            if (required && report.first_failure.empty()) report.first_failure = detail;
            failures += std::string(required ? tr("[Blocked] ", "[Gesperrt] ") : tr("[Local warning] ", "[Lokale Warnung] ")) +
                detail + "\r\n";
        } else if (running) {
            const bool grouped = plan.planned_bundled.contains(id) || status == RF_FEATURE_ACTIVE_VIA_BUNDLE;
            active += std::string(grouped ? tr("[Group] ", "[Gruppe] ") : tr("[Active] ", "[Aktiv] ")) + name + "\r\n";
        } else if (const auto why = plan.planned_reasons.find(id); why != plan.planned_reasons.end()) {
            inactive += std::string(tr("[Suspended] ", "[Ausgesetzt] ")) + name + " - " + why->second + "\r\n";
        } else {
            inactive += std::string(tr("[Off] ", "[Aus] ")) + name + "\r\n";
        }
    }
    report.text = failures + pending + std::string(inventory) + "\r\n" +
        tr("MP = matching settings required. Changes take effect on restart.",
           "MP = übereinstimmende Einstellungen erforderlich. Änderungen gelten ab dem nächsten Start.") +
        "\r\n\r\n" + active + inactive;
    return report;
}
}
