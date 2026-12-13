#pragma once

#include "manager.hpp"
#include <map>

namespace rf::manager {
struct Selection {
    std::string source, digest;
};
struct Row {
    workshop::Package package;
    std::string source;
    std::wstring name, note, problem;
    bool selected{}, missing{}, approved{};
    bool can_enable() const;
};

struct Model {
    const std::filesystem::path installation, game, log_path, state;
    const Config& config;
    Log& log;
    const bool no_workshop, german;
    bool quick{};
    std::wstring message;
    std::map<std::string, Selection, std::less<>> choices;
    std::vector<Row> rows;

    const wchar_t* t(const wchar_t* english, const wchar_t* deutsch) const;
    void read();
    void save() const;
    void scan();
    void validate();
    void toggle(std::size_t row, HWND owner, bool disable = false);
    bool ready() const;
    void stage(WorkshopSession& session) const;
};

std::wstring wide(std::string_view text);
enum class Action { cancel, play, manage, base_only };
Action show_manager(Model& model);
Action show_countdown(const Model& model);
}
