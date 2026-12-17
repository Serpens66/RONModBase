const Leaf* selection(HWND window, const ManagerDialog& dialog) {
    const auto tree = GetDlgItem(window, IDC_FEATURE_TREE);
    TVITEMW item{};
    item.mask = TVIF_PARAM;
    item.hItem = TreeView_GetSelection(tree);
    if (!item.hItem || !TreeView_GetItem(tree, &item) || item.lParam <= 0 ||
        static_cast<std::size_t>(item.lParam) > dialog.leaves.size()) return nullptr;
    return &dialog.leaves[item.lParam - 1];
}

bool editable(const Model& model, const Row& row) {
    return &row == &model.base || row.can_enable();
}

std::wstring source_label(const Model& model, const Row& row) {
    if (row.source.starts_with("workshop:")) {
        const auto item = row.source.substr(9);
        return item.empty() ? L"Steam Workshop" : L"Steam Workshop #" + wide(item);
    }
    return model.t(L"Local", L"Lokal");
}

struct Destination {
    int index;
    std::string id;
    std::wstring name;
    bool values{};
};

std::vector<Destination> related(const Model& model, const Row& row, const Leaf* leaf) {
    std::vector<Destination> result;
    const auto add = [&](const std::string& package, const std::string& id, const wchar_t* kind) {
        for (int i = 0; i <= static_cast<int>(model.rows.size()); ++i) {
            const auto& target = *row_at(model, i);
            if (target.package.id != package) continue;
            const auto value = id.find('@') != std::string::npos;
            std::wstring name = target.name;
            if (value) {
                if (target.values.empty()) continue;
                name += L" / " + wide(id);
            } else if (!id.empty()) {
                const auto feature = target.features.find(id);
                if (feature == target.features.end()) continue;
                name += L" / " + title(model, id, feature->second);
            }
            if (i > 0) name += L"  (" + source_label(model, target) + L")";
            result.push_back({i, id, kind + std::wstring(L"   ") + name, value});
        }
    };
    if (leaf && !leaf->id.empty()) {
        const auto rule = row.package.rules.find(leaf->id);
        if (rule != row.package.rules.end()) {
            const auto links = [&](const auto& groups, const wchar_t* kind) {
                for (const auto& group : groups)
                    for (const auto& alternative : workshop::parts(group, '+')) {
                        const auto key = workshop::qualify(row.package.id, alternative);
                        const auto separator = key.rfind('.');
                        add(key.substr(0, separator), key.substr(separator + 1), kind);
                    }
            };
            links(rule->second.needs, model.t(L"Requires", L"Benötigt"));
            links(rule->second.includes, model.t(L"Includes", L"Enthält"));
            links(rule->second.conflicts, model.t(L"Conflicts with", L"Konflikt mit"));
        }
        if (const auto requirement = row.package.prerequisites.find(leaf->id); requirement != row.package.prerequisites.end())
            for (const auto& option : model.rows)
                for (const auto& [id, claim] : option.package.claims)
                    if (claim.capability == requirement->second.capability && claim.mode == requirement->second.mode)
                        add(option.package.id, id, model.t(L"Requires", L"Benötigt"));
    }
    for (const auto& package : row.package.requires_ids) add(package, {}, model.t(L"Requires", L"Benötigt"));
    for (const auto& package : row.package.conflicts) add(package, {}, model.t(L"Conflicts with", L"Konflikt mit"));
    return result;
}

HTREEITEM add_item(HWND tree, HTREEITEM parent, const std::wstring& text, std::size_t index) {
    TVINSERTSTRUCTW item{};
    item.hParent = parent;
    item.hInsertAfter = TVI_LAST;
    item.itemex.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE | TVIF_INTEGRAL;
    item.itemex.iIntegral = index ? 2 : 1;
    item.item.pszText = const_cast<wchar_t*>(text.c_str());
    item.item.lParam = static_cast<LPARAM>(index);
    item.item.stateMask = TVIS_BOLD;
    item.item.state = index ? 0 : TVIS_BOLD;
    return TreeView_InsertItem(tree, &item);
}

struct Redraw {
    HWND window;
    explicit Redraw(HWND target) : window(target) { SendMessageW(window, WM_SETREDRAW, FALSE, 0); }
    ~Redraw() {
        SendMessageW(window, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    }
};


void list_translate(HWND window, const Model& model) {
    choices(window, IDC_FEATURE_STATUS, {model.t(L"All settings", L"Alle Einstellungen"),
        model.t(L"On", L"An"), model.t(L"Off", L"Aus"), model.t(L"Needs attention", L"Probleme"),
        model.t(L"Changed", L"Geändert"), model.t(L"Multiplayer", L"Mehrspieler"),
        model.t(L"Mod settings", L"Mod-Einstellungen"), model.t(L"Only for you", L"Nur für dich"),
        model.t(L"Advanced", L"Erweitert")});
    label(window, IDC_MARK_MORE, model.t(L"More ▾", L"Mehr ▾"));
    label(window, IDC_MARK_CLEAR, L"×");
    label(window, IDC_MARK_MENU, model.t(L"Selection ▾", L"Auswahl ▾"));
    label(window, IDC_MARK_ON, model.t(L"Enable", L"Einschalten"));
    label(window, IDC_MARK_OFF, model.t(L"Disable", L"Ausschalten"));
    RECT unit{0, 0, 0, 14};
    MapDialogRect(window, &unit);
    TreeView_SetItemHeight(GetDlgItem(window, IDC_FEATURE_TREE), unit.bottom);
}

bool diagnostic(const Row& row, const std::string& id) {
    const auto rule = row.package.rules.find(id);
    return rule != row.package.rules.end() && rule->second.category == "Diagnostics";
}

const wchar_t* feature_status(const Model& m, const Row& row, const FeaturePreview& f) {
    if (!row.selected && f.requested) return m.t(L"Mod off", L"Mod aus");
    if (f.blocking)
        return m.t(L"Problem", L"Problem");
    if (attention(f)) return m.t(L"Paused", L"Pausiert");
    if (f.bundled) return m.t(L"On · Group", L"An · Gruppe");
    return f.effective ? m.t(L"ON", L"AN") : m.t(L"OFF", L"AUS");
}

// A radio group has one selectable header. Keep the underlying feature IDs
// for bulk operations, so enabling a category still goes through the planner.
std::vector<std::string> mark_ids(const Model& m, const Row& row, const Leaf& leaf) {
    std::vector<std::string> ids;
    if (leaf.option || leaf.id.empty()) return ids;
    if (leaf.cap.empty()) {
        if (row.package.fixes.contains(leaf.id)) ids.push_back(leaf.id);
    } else if (m.alternatives.contains(leaf.cap) && !m.alternatives.at(leaf.cap).shared) {
        for (const auto& [id,f] : row.features)
            if (f.alternatives.contains(leaf.cap) && row.package.fixes.contains(id)) ids.push_back(id);
    }
    return ids;
}

std::size_t visible_marks(const ManagerDialog& d) {
    const auto& m=d.model;
    for (int i=0;i<=static_cast<int>(m.rows.size());++i) {
        const auto& row=*row_at(m,i);
        if (d.mark_owner!=row.package.id+"\n"+row.source+"\n"+row.package.digest) continue;
        std::set<std::string> found;
        for (const auto& leaf:d.leaves)
            for (const auto& id:mark_ids(m,row,leaf)) if (d.marks.contains(id)) found.insert(id);
        return found.size();
    }
    return 0;
}

std::vector<Leaf> radio_rows(const Model& m,const Leaf& header) {
    const auto& group=m.alternatives.at(header.cap);
    std::vector<Leaf> options;
    Leaf original=header;
    original.option=true;
    original.caption=m.t(L"Original behaviour",L"Originalverhalten");
    original.explanation=m.t(L"Use the game's default behaviour without these changes.",
                             L"Verwende das Verhalten des Spiels ohne diese Änderungen.");
    if (!group.shared) options.push_back(original);
    for (const auto& [key,ids]:group.members) {
        if (group.shared && (!m.modes.contains(header.cap) || !m.modes.at(header.cap).providers.contains(key))) continue;
        Leaf option=header;
        option.option=true;
        option.mode=key;
        option.caption=mode_name(m,key);
        option.explanation.clear();
        std::set<std::wstring> sources;
        for (const auto& id:ids) {
            const auto dot=id.rfind('.');
            if (dot==std::string::npos) continue;
            const auto local=id.substr(dot+1);
            for (int i=0;i<=static_cast<int>(m.rows.size());++i) {
                const auto& owner=*row_at(m,i);
                if (owner.package.id!=id.substr(0,dot) || !owner.features.contains(local)) continue;
                const auto& f=owner.features.at(local);
                if (!f.alternatives.contains(header.cap)) continue;
                sources.insert(owner.name);
                if (!group.shared && group.capability!="camera_zoom" && !f.name.empty()) option.caption=f.name;
                if (group.shared) {
                    if (!option.explanation.empty()) option.explanation+=L", ";
                    option.explanation+=title(m,local,f);
                } else option.explanation=f.description;
                break;
            }
        }
        if (group.capability=="path_search_work" && key=="fixed_250")
            option.explanation=m.t(L"Every search can take longer. This may use more processing time.",
                L"Jede Suche darf länger dauern. Das kann mehr Rechenzeit kosten.");
        if (group.capability=="path_search_work" && key=="quota_250_4")
            option.explanation=m.t(L"Four searches per game step can take longer. Further searches stay short.",
                L"Pro Spielschritt dürfen vier Suchen länger dauern. Weitere Suchen bleiben kurz.");
        if (group.capability!="path_search_work")
            for (const auto& name:sources) option.caption+=L" · "+name;
        options.push_back(std::move(option));
    }
    return options;
}

Leaf radio_header(const Model& m,const std::string& cap,const std::string& local) {
    const auto& group=m.alternatives.at(cap);
    Leaf header{local};
    header.cap=cap;
    header.caption=capability_name(m,group.capability);
    const bool path=group.capability=="path_search_work";
    if (path) header.caption=m.t(L"Pathfinding",L"Wegsuche");
    if (group.pending) {
        if (path) header.caption=m.t(L"Which pathfinding method do you want?",L"Welche Wegsuche möchtest du verwenden?");
        header.explanation=m.t(L"Choose one option.",L"Wähle eine Möglichkeit.");
    } else {
        for (const auto& option:radio_rows(m,header))
            if (option.mode==group.selected) header.explanation=option.caption;
    }
    return header;
}

void mark_controls(HWND window, const ManagerDialog& d) {
    const auto& m=d.model;
    const auto hidden=d.marks.size()-visible_marks(d);
    auto count=std::to_wstring(d.marks.size())+m.t(L" selected",L" markiert");
    if (hidden) count+=L" · "+std::to_wstring(hidden)+m.t(L" hidden",L" verdeckt");
    label(window,IDC_MARK_COUNT,count.c_str());
    const bool visible=!d.marks.empty();
    for (int id:{IDC_MARK_COUNT,IDC_MARK_ON,IDC_MARK_OFF,IDC_MARK_MORE,IDC_MARK_CLEAR}) {
        auto item=GetDlgItem(window,id);
        if (!visible && GetFocus()==item) SetFocus(GetDlgItem(window,IDC_FEATURE_TREE));
        ShowWindow(item,visible?SW_SHOWNA:SW_HIDE);
    }
    d.layout.resize(window,true);
}

void feature_details(HWND window, const ManagerDialog& d) {
    const auto& m=d.model;
    const auto row=row_at(m,selected(window));
    const auto leaf=selection(window,d);
    const auto separator=m.t(L"\r\n\r\n────  Technical details  ────\r\n",L"\r\n\r\n────  Technische Details  ────\r\n");
    std::wstring text;
    if (row && leaf && !leaf->cap.empty()) {
        text=leaf->caption+L"\r\n"+leaf->explanation;
        if (auto alt=m.alternatives.find(leaf->cap);alt!=m.alternatives.end()) {
            const auto& group=alt->second;
            std::wstring names;
            bool shared=false;
            for (const auto& [mode,ids]:group.members) {
                if (leaf->option && !leaf->mode.empty() && mode!=leaf->mode) continue;
                for (const auto& id:ids) {
                    if (!names.empty()) names+=L"\r\n";
                    names+=wide(id);
                    for (const auto& r:m.rows) if (id.starts_with(r.package.id+".")) {
                        auto f=r.features.find(id.substr(r.package.id.size()+1));
                        if (f!=r.features.end() && f->second.alternatives.contains(leaf->cap)) {
                            shared|=f->second.networked;
                            if (group.capability=="path_search_work" && leaf->option && !leaf->mode.empty())
                                names+=L"\r\n"+f->second.description;
                        }
                    }
                }
            }
            text+=shared?m.t(L"\r\nMust match in multiplayer",L"\r\nIm Mehrspieler für alle gleich"):
                m.t(L"\r\nOnly for you",L"\r\nNur für dich");
            text+=separator+wide(group.capability)+L"\r\n"+names;
        }
    } else if (row && leaf && row->features.contains(leaf->id)) {
        const auto& f=row->features.at(leaf->id);
        text=title(m,leaf->id,f)+L"    ·    "+feature_status(m,*row,f);
        if (!f.reason.empty()) text+=L"\r\n"+f.reason;
        text+=L"\r\n"+(f.description.empty()?std::wstring(m.t(L"No description provided.",L"Für diese Einstellung fehlt eine Beschreibung.")):f.description);
        if (f.bundled) text+=m.t(L"\r\nTurning this off also disables the group.",L"\r\nAusschalten deaktiviert auch die Gruppe.");
        if (!row->selected) text+=m.t(L"\r\nEnable this mod to use these settings.",L"\r\nAktiviere die Mod, damit die Einstellungen wirken.");
        text+=f.networked?m.t(L"\r\nMust match in multiplayer",L"\r\nIm Mehrspieler für alle gleich"):m.t(L"\r\nOnly for you",L"\r\nNur für dich");
        text+=separator+wide(row->package.id+"."+leaf->id);
        text+=m.t(L"\r\nRequested: ",L"\r\nGewünscht: ");
        text+=state_text(m,f.requested);
        text+=m.t(L"   Effective: ",L"   Wirksam: ");
        text+=state_text(m,f.effective);
        text+=m.t(L"   Default: ",L"   Standard: ");
        text+=state_text(m,f.inherited);
        if (!f.details.empty()) text+=L"\r\n"+f.details;
    } else if (row && leaf && leaf->id.empty() && leaf->value<row->values.size()) {
        const auto& [name,value]=row->values.at(leaf->value);
        text=name+L"\r\n"+value;
        if (row->invalid_values.contains(leaf->value)) text+=L"\r\n"+row->problem;
    } else if (row) {
        text=d.leaves.empty()?m.t(L"No matching settings.",L"Keine passenden Einstellungen."):
            m.t(L"Click a category to select its matches. Ctrl adds or removes items. Shift selects a range.",
                L"Klicke auf eine Kategorie für alle Treffer darin. Strg ergänzt oder entfernt Einträge, Umschalt wählt einen Bereich.");
    }
    label(window,IDC_FEATURE_DETAILS,text.c_str());
    const auto links=row && (!leaf || leaf->cap.empty())?related(m,*row,leaf):std::vector<Destination>{};
    if (!links.empty()) label(window,IDC_REQUIREMENT,links.size()==1?(L"→ "+links.front().name).c_str():
        m.t(L"→ Show related settings…",L"→ Verknüpfte Einstellungen anzeigen…"));
    ShowWindow(GetDlgItem(window,IDC_REQUIREMENT),links.empty()?SW_HIDE:SW_SHOWNA);
    d.layout.resize(window,true);
}

void fill_tree(HWND window, ManagerDialog& d, std::string_view keep = {}) {
    const auto tree = GetDlgItem(window, IDC_FEATURE_TREE);
    const auto& m = d.model;
    const auto row = row_at(m, selected(window));
    const auto needle = query(window, IDC_FEATURE_SEARCH);
    const auto filter = SendDlgItemMessageW(window, IDC_FEATURE_STATUS, CB_GETCURSEL, 0, 0);
    using Entry = std::pair<std::wstring, Leaf>;
    using Group = std::pair<bool, std::wstring>;
    std::map<Group, std::vector<Entry>> groups;
    const auto key = row ? row->package.id + "\n" + row->source + "\n" + row->package.digest : std::string{};
    const auto new_mod = key != d.mark_owner;
    if (new_mod || !row || !editable(m, *row)) {
        d.mark_owner = key;
        d.marks.clear();
        d.anchor.clear();
        d.collapsed.clear();
    }
    const auto identify = [&](HTREEITEM item) {
        return !new_mod && d.tree_keys.contains(item) ? d.tree_keys.at(item) : std::string{};
    };
    const auto old_top = !new_mod && !d.all_problems && !d.previous_top.empty() ?
        d.previous_top : identify(TreeView_GetFirstVisible(tree));
    const auto old_focus = !new_mod && !d.all_problems && !d.previous_focus.empty() ?
        d.previous_focus : identify(TreeView_GetSelection(tree));
    if (!d.all_problems) { d.previous_top.clear(); d.previous_focus.clear(); }
    const auto old_position = GetScrollPos(tree, SB_VERT);
    const auto wanted = keep.empty() ? old_focus : "f/" + std::string(keep);
    std::set<std::string> displayed;
    const auto global = d.all_problems && filter==3;
    if (row) {
        for (const auto& [id, f] : row->features) {
            const bool advanced = diagnostic(*row, id);
            const std::wstring group = advanced ? m.t(L"Advanced · Diagnostics", L"Erweitert · Diagnose") :
                f.category.empty() ? m.t(L"Settings", L"Einstellungen") : f.category;
            const auto name = title(m, id, f);
            const bool include=matches(name, needle) || matches(wide(id), needle) || matches(group, needle) ||
                matches(f.description, needle) || matches(f.reason, needle) || matches(f.details, needle);
            bool grouped=false;
            for (const auto& [cap,mode] : f.alternatives) {
                if (!m.alternatives.contains(cap)) continue;
                const auto& g=m.alternatives.at(cap);
                if (global && cap!=g.capability) { grouped=true; continue; }
                if (!g.shared) grouped=true;
                else if (!m.modes.contains(cap) || m.modes.at(cap).providers.size()<2) continue;
                if (displayed.contains(cap) || (filter==1 && (g.selected.empty() || g.pending)) ||
                    (filter==2 && !g.selected.empty() && !g.pending) || (filter==3 && !g.pending) ||
                    (filter==4 && !m.changed(*row,id)) || (filter==5 && !f.networked) || filter==6 ||
                    (filter==7 && f.networked) || (filter==8 && !advanced)) continue;
                const auto header=radio_header(m,cap,id);
                if (!include && !matches(header.caption,needle) && !matches(header.explanation,needle) &&
                    !std::ranges::any_of(radio_rows(m,header),[&](const Leaf& l){
                        return matches(l.caption,needle) || matches(l.explanation,needle);
                    })) continue;
                displayed.insert(cap);
                groups[{advanced,group}].emplace_back(header.caption+L"    "+header.explanation,header);
            }
            if (grouped || !include || (filter == 1 && !f.effective) || (filter == 2 && f.effective) ||
                (filter == 3 && !attention(f)) || (filter == 4 && !m.changed(*row, id)) ||
                (filter == 5 && !f.networked) || filter == 6 || (filter == 7 && f.networked) ||
                (filter == 8 && !advanced)) continue;
            groups[{advanced,group}].emplace_back(name + L"    " + feature_status(m,*row,f), Leaf{id});
        }
        if (global) {
            for (const auto& [cap,g] : m.alternatives) if (cap==g.capability && g.pending && !displayed.contains(cap)) {
                const auto header=radio_header(m,cap,{});
                groups[{false,m.t(L"Other mods",L"Weitere Mods")}].emplace_back(header.caption,header);
            }
        }
        if (filter == 0 || filter == 6 || filter==3) {
            const std::wstring group = m.t(L"Mod settings", L"Mod-Einstellungen");
            for (std::size_t i = 0; i < row->values.size(); ++i) {
                if (filter==3 && !row->invalid_values.contains(i)) continue;
                const auto& [name, value] = row->values[i];
                if (matches(name, needle) || matches(value, needle) || matches(group, needle))
                    groups[{false,group}].emplace_back(name + L"    " + value, Leaf{{}, i});
            }
        }
    }
    struct Rebuild {
        bool& active;
        explicit Rebuild(bool& flag) : active(flag) { active = true; }
        ~Rebuild() { active = false; }
    } rebuilding(d.filling);
    const Redraw redraw(tree);
    TreeView_DeleteAllItems(tree);
    d.leaves.clear();
    d.tree_keys.clear();
    d.problems.clear();
    HTREEITEM target{}, top{}, first{};
    const auto remember = [&](HTREEITEM item, const std::string& id) {
        d.tree_keys.emplace(item,id);
        if (id == wanted) target = item;
        if (id == old_top) top = item;
    };
    for (const auto& [category, entries] : groups) {
        const auto& [advanced, group] = category;
        const auto enabled = std::ranges::count_if(entries,[&](const Entry& entry){
            const auto& l=entry.second;
            if (!l.cap.empty()) return !m.alternatives.at(l.cap).selected.empty();
            return !l.id.empty() && row->features.at(l.id).effective;
        });
        const auto& id = entries.front().second.id;
        const auto rule = row->package.rules.find(id);
        const auto group_key = id.empty() ? std::string(entries.front().second.cap.empty()?"values":"external") : "group/" +
            (rule == row->package.rules.end() ? std::string{} : rule->second.category);
        const auto blocked=[&](const Leaf& leaf) {
            if (!leaf.cap.empty()) return m.alternatives.at(leaf.cap).pending;
            return leaf.id.empty() ? row->invalid_values.contains(leaf.value) : row->features.at(leaf.id).blocking;
        };
        const auto issues = std::ranges::count_if(entries,[&](const Entry& entry){return blocked(entry.second);});
        auto label_text = issues ? L"! " + std::to_wstring(issues) + m.t(L" blocked · ",L" blockiert · ") : std::wstring{};
        const auto pending=std::ranges::count_if(entries,[&](const Entry& entry){
            return !entry.second.cap.empty() && blocked(entry.second);
        });
        if (pending) label_text=std::to_wstring(pending)+(pending==1 ?
            m.t(L" decision needed · ",L" Entscheidung offen · ") :
            m.t(L" decisions needed · ",L" Entscheidungen offen · "));
        label_text += group + L"   ";
        if (!id.empty()) label_text += std::to_wstring(enabled) + L" / ";
        label_text += std::to_wstring(entries.size());
        const auto branch = add_item(tree, TVI_ROOT, label_text, 0);
        remember(branch,group_key);
        if (issues) d.problems.insert(branch);
        if (new_mod && (advanced || (!d.leaves.empty() && row->features.size() > 15)))
            d.collapsed.insert(group_key);
        bool expand = filter || !needle.empty() || !d.collapsed.contains(group_key);
        for (const auto& [text, leaf] : entries) {
            d.leaves.push_back(leaf);
            const auto item = add_item(tree, branch, text, d.leaves.size());
            if (blocked(leaf)) d.problems.insert(item);
            if (!leaf.cap.empty()) {
                const auto radio_key="a/"+leaf.cap;
                remember(item,radio_key);
                if (!keep.empty() && row->features.contains(keep) &&
                    row->features.find(keep)->second.alternatives.contains(leaf.cap)) target=item;
                const auto& g=m.alternatives.at(leaf.cap);
                if (g.pending) expand=true;
                for (const auto& option:radio_rows(m,leaf)) {
                    d.leaves.push_back(option);
                    const bool chosen=!g.pending && g.selected==option.mode;
                    const auto caption=(chosen?m.t(L"Selected · ",L"Gewählt · "):L"")+option.caption;
                    const auto radio=add_item(tree,item,caption,d.leaves.size());
                    remember(radio,radio_key+"/"+option.mode);
                }
                if (filter || !needle.empty() || g.pending || !d.collapsed.contains(radio_key))
                    TreeView_Expand(tree,item,TVE_EXPAND);
            } else remember(item,leaf.id.empty() ? "v/" + std::to_string(leaf.value) : "f/" + leaf.id);
            if (expand && !first) first = item;
        }
        if (expand) TreeView_Expand(tree, branch, TVE_EXPAND);
    }
    if (!top && !new_mod && !old_top.empty()) {
        // A filter can remove the old top row. Stay near its old position.
        top = TreeView_GetRoot(tree);
        for (int i=0; top && i<old_position; ) {
            const auto next = TreeView_GetNextVisible(tree,top);
            if (!next) break;
            i += TreeView_GetParent(tree,top) ? 2 : 1;
            top = next;
        }
    }
    if (!target) target = top ? top : first;
    if (target) TreeView_SelectItem(tree, target);
    if (top) TreeView_SelectSetFirstVisible(tree,top);
    if (target && !keep.empty() && wanted != old_focus) TreeView_EnsureVisible(tree,target);
    mark_controls(window,d);
    feature_details(window,d);
    refresh_footer(window,d);
}

const Leaf* leaf_at(HWND tree, HTREEITEM item, const ManagerDialog& d) {
    TVITEMW info{};
    info.hItem = item;
    info.mask = TVIF_PARAM;
    if (!item || !TreeView_GetItem(tree, &info) || info.lParam <= 0 ||
        static_cast<std::size_t>(info.lParam) > d.leaves.size()) return nullptr;
    return &d.leaves[info.lParam - 1];
}

// Category operations affect matches in this view, never hidden search results.
std::vector<std::string> category_ids(HWND tree, HTREEITEM branch, const Row& row, const ManagerDialog& d) {
    std::vector<std::string> result;
    for (auto item = TreeView_GetChild(tree, branch); item; item = TreeView_GetNextSibling(tree, item)) {
        if (const auto leaf = leaf_at(tree,item,d))
            for (const auto& id:mark_ids(d.model,row,*leaf)) result.push_back(id);
    }
    return result;
}

void mark_item(HWND window, ManagerDialog& d, HTREEITEM item) {
    const auto tree = GetDlgItem(window, IDC_FEATURE_TREE);
    const auto row = row_at(d.model,selected(window));
    if (!row || !item || !editable(d.model,*row)) return;
    const auto leaf=leaf_at(tree,item,d);
    if (leaf && leaf->option) return;
    const bool add = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool range = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (!add) d.marks.clear();
    auto ids=leaf ? mark_ids(d.model,*row,*leaf) : category_ids(tree,item,*row,d);
    bool extended=false;
    const auto key=d.tree_keys.at(item);
    if (range && leaf && !ids.empty() && !d.anchor.empty()) {
        std::vector<HTREEITEM> visible;
        for (auto it=TreeView_GetRoot(tree);it;it=TreeView_GetNextVisible(tree,it)) {
            if (const auto l=leaf_at(tree,it,d); l && !l->option && !l->id.empty() &&
                diagnostic(*row,l->id)==diagnostic(*row,leaf->id)) visible.push_back(it);
        }
        const auto a=std::ranges::find_if(visible,[&](auto it){return d.tree_keys.at(it)==d.anchor;});
        const auto b=std::ranges::find(visible,item);
        if (a!=visible.end() && b!=visible.end()) {
            for (auto i=(std::min)(a,b);i<=(std::max)(a,b);++i)
                for (const auto& id:mark_ids(d.model,*row,*leaf_at(tree,*i,d))) d.marks.insert(id);
            extended=true;
        }
    }
    if (!extended) {
        const bool clear = add && std::ranges::all_of(ids,[&](const auto& id){return d.marks.contains(id);});
        for (const auto& id : ids) {
            if (clear) d.marks.erase(id);
            else d.marks.insert(id);
        }
        d.anchor=leaf ? key : std::string{};
    }
    mark_controls(window,d);
    InvalidateRect(tree,nullptr,FALSE);
}

enum MarkAction { mark_all = 1, mark_matches, mark_inverse, mark_none, mark_defaults };
void mark_set(HWND window, ManagerDialog& d, int action) {
    const auto index = selected(window);
    const auto row = row_at(d.model,index);
    if (!row || !editable(d.model,*row)) return;
    const auto advanced = SendDlgItemMessageW(window, IDC_FEATURE_STATUS, CB_GETCURSEL, 0, 0) == 8;
    if (action == mark_none || action == mark_matches) d.marks.clear();
    if (action == mark_all) {
        d.marks.clear();
        for (const auto& [id, value] : row->package.fixes)
            if (!diagnostic(*row,id)) d.marks.insert(id);
    } else if (action == mark_matches || action == mark_inverse) {
        std::set<std::string> ids;
        for (const auto& leaf : d.leaves)
            for (const auto& id:mark_ids(d.model,*row,leaf))
                if (diagnostic(*row,id)==advanced) ids.insert(id);
        for (const auto& id:ids) if (action == mark_matches || !d.marks.erase(id)) d.marks.insert(id);
    } else if (action != mark_none) {
        FeatureOverrides changes;
        for (const auto& id : d.marks) if (row->package.fixes.contains(id))
            changes[id] = action == mark_defaults ? row->features.at(id).inherited : action == IDC_MARK_ON;
        if (!changes.empty()) {
            d.model.confirm_edit(window,*row,changes,false,action==IDC_MARK_ON);
            fill(window,d,index);
        }
        return;
    }
    d.anchor.clear();
    mark_controls(window,d);
    InvalidateRect(GetDlgItem(window,IDC_FEATURE_TREE),nullptr,FALSE);
}

bool list_command(HWND window, ManagerDialog& d, int command) {
    if (command == IDC_MARK_CLEAR) mark_set(window,d,mark_none);
    else if (command == IDC_MARK_MENU || command == IDC_MARK_MORE) {
        struct Menu {
            HMENU handle = CreatePopupMenu();
            ~Menu() { if (handle) DestroyMenu(handle); }
        } menu;
        if (!menu.handle) throw std::runtime_error("Cannot open selection menu");
        const auto& m = d.model;
        const auto advanced = SendDlgItemMessageW(window, IDC_FEATURE_STATUS, CB_GETCURSEL, 0, 0) == 8;
        AppendMenuW(menu.handle, MF_STRING, mark_all, m.t(L"All gameplay settings", L"Alle Spielfunktionen"));
        AppendMenuW(menu.handle, MF_STRING, mark_matches, advanced ?
            m.t(L"All diagnostic matches\tCtrl+A", L"Alle Diagnosetreffer\tStrg+A") :
            m.t(L"All matches except diagnostics\tCtrl+A", L"Alle Treffer ohne Diagnose\tStrg+A"));
        AppendMenuW(menu.handle, MF_STRING, mark_inverse, advanced ?
            m.t(L"Invert diagnostic matches", L"Diagnosetreffer umkehren") :
            m.t(L"Invert matches except diagnostics", L"Treffer ohne Diagnose umkehren"));
        AppendMenuW(menu.handle, MF_STRING, mark_none, m.t(L"Clear selection", L"Auswahl aufheben"));
        AppendMenuW(menu.handle, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu.handle, d.marks.empty() ? MF_GRAYED : MF_STRING, mark_defaults,
            m.t(L"Restore defaults for selection", L"Auswahl auf Standard setzen"));
        RECT box{};
        AppendMenuW(menu.handle, MF_STRING, IDC_FEATURE_RESET, m.t(L"Reset this mod's switches",L"Schalter dieser Mod zurücksetzen"));
        GetWindowRect(GetDlgItem(window,command),&box);
        const auto action = TrackPopupMenu(menu.handle, TPM_RETURNCMD | TPM_NONOTIFY, box.left,box.bottom,0,window,nullptr);
        if (action==IDC_FEATURE_RESET) PostMessageW(window,WM_COMMAND,IDC_FEATURE_RESET,0);
        else if (action) mark_set(window,d,action);
    } else if (command == IDC_MARK_ON || command == IDC_MARK_OFF) mark_set(window,d,command);
    else return false;
    return true;
}

// Keep the native tree for keyboard navigation and accessibility. Paint only the
// label area, retaining the native expand/collapse button and indentation.
RECT status_bounds(HWND tree, const RECT& item) {
    RECT box{};
    GetClientRect(tree,&box);
    const auto unit = static_cast<LONG>(TreeView_GetItemHeight(tree));
    box.right -= unit/3;
    box.left = box.right - 5*unit;
    box.top = item.top + (item.bottom-item.top-unit)/2;
    box.bottom = box.top+unit;
    return box;
}

void paint_setting(HWND window, const ManagerDialog& d, const NMTVCUSTOMDRAW& draw) {
    const auto tree = draw.nmcd.hdr.hwndFrom;
    const auto item = reinterpret_cast<HTREEITEM>(draw.nmcd.dwItemSpec);
    const auto row = row_at(d.model,selected(window));
    RECT rect{};
    if (!row || !TreeView_GetItemRect(tree,item,&rect,TRUE)) return;
    const auto dc = draw.nmcd.hdc;
    const auto leaf = leaf_at(tree,item,d);
    // A native selection notification can paint the old tree before the new mod is populated.
    if (leaf && !leaf->id.empty() && !row->features.contains(leaf->id)) return;
    const auto current = TreeView_GetSelection(tree) == item;
    const auto unit = static_cast<LONG>(TreeView_GetItemHeight(tree));
    const auto chip = status_bounds(tree,rect);
    rect.right = chip.right + unit/3;
    const auto saved = SaveDC(dc);
    if (!saved) return;
    const auto blocked = d.problems.contains(item);
    const auto ids=leaf ? mark_ids(d.model,*row,*leaf) : category_ids(tree,item,*row,d);
    const auto marked_row=leaf && std::ranges::any_of(ids,[&](const auto& id){return d.marks.contains(id);});
    const auto radio=leaf && !leaf->cap.empty();
    if (radio && !d.model.alternatives.contains(leaf->cap)) { RestoreDC(dc,saved); return; }
    const auto background = blocked ? RGB(255,230,212) : marked_row ? RGB(190,232,225) : current ? RGB(225,243,240) : leaf ? RGB(255,255,255) : RGB(239,244,248);
    const auto navy = RGB(24,51,75);
    const auto muted = RGB(73,98,115);
    const auto teal = RGB(0,109,98);
    const auto paint = [&](RECT bounds,COLORREF color) {
        SetDCBrushColor(dc,color);
        FillRect(dc,&bounds,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto backdrop=rect;
    if(leaf && (!radio || leaf->option)) backdrop.left=0;
    paint(backdrop,background);
    SetBkMode(dc,TRANSPARENT);
    const auto line = [&](RECT bounds, const std::wstring& text, HFONT font, COLORREF ink, bool center=false) {
        if (font) SelectObject(dc,font);
        SetTextColor(dc,ink);
        DrawTextW(dc,text.c_str(),-1,&bounds,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:DT_LEFT));
    };
    RECT text = rect;
    text.left += unit/4;
    {
        const auto marked = static_cast<std::size_t>(std::ranges::count_if(ids,[&](const auto& id){return d.marks.contains(id);}));
        if (!ids.empty()) {
            const auto top = rect.top+(rect.bottom-rect.top-unit*2/3)/2;
            RECT mark{text.left,top,text.left+unit*2/3,top+unit*2/3};
            DrawFrameControl(dc,&mark,DFC_BUTTON,DFCS_FLAT | (marked && marked < ids.size() ? DFCS_BUTTON3STATE : DFCS_BUTTONCHECK) |
                (marked ? DFCS_CHECKED : 0));
        }
        text.left += unit;
    }
    if (radio) {
        const auto& g=d.model.alternatives.at(leaf->cap);
        const bool chosen=leaf->option && !g.pending && g.selected==leaf->mode;
        if (leaf->option) {
            const auto top=rect.top+(rect.bottom-rect.top-unit*2/3)/2;
            RECT button{rect.left+unit/4,top,rect.left+unit/4+unit*2/3,top+unit*2/3};
            DrawFrameControl(dc,&button,DFC_BUTTON,DFCS_BUTTONRADIO | (chosen?DFCS_CHECKED:0));
        }
        const auto middle=(rect.top+rect.bottom)/2;
        const auto color=blocked ? RGB(150,40,9) : chosen ? teal : navy;
        line({text.left,rect.top,text.right-unit/4,middle},leaf->caption,d.bold,color);
        line({text.left,middle,text.right-unit/4,rect.bottom},leaf->explanation,d.small,blocked ? color : muted);
    } else if (!leaf) {
        wchar_t caption[512]{};
        TVITEMW info{};
        info.mask = TVIF_TEXT;
        info.hItem = item;
        info.pszText = caption;
        info.cchTextMax = 512;
        if (TreeView_GetItem(tree,&info)) line(text,caption,d.bold,blocked ? RGB(150,40,9) : navy);
    } else {
        const auto& m = d.model;
        const auto split = (rect.top + rect.bottom)/2;
        const RECT upper{text.left,rect.top,chip.left-unit/4,split};
        const RECT lower{text.left,split,chip.left-unit/4,rect.bottom};
        if (!leaf->id.empty()) {
            const auto& f = row->features.at(leaf->id);
            auto caption = title(m,leaf->id,f);
            if (m.changed(*row,leaf->id)) caption += m.t(L"   · Changed",L"   · Geändert");
            line(upper,caption,d.bold,navy);
            const auto issue = !f.reason.empty();
            const auto warning = f.blocking ? RGB(166,40,40) : RGB(141,72,3);
            line(lower,issue ? f.reason : f.description.empty() ?
                std::wstring(m.t(L"No description provided.",L"Keine Beschreibung vorhanden.")) : f.description,
                d.small, issue ? warning : muted);
            const auto color = issue ? warning : f.effective ? teal : muted;
            paint(chip, color);
            line(chip,feature_status(m,*row,f),d.bold,RGB(255,255,255),true);
        } else if (leaf->value < row->values.size()) {
            const auto& value = row->values[leaf->value];
            line(upper,blocked ? L"! " + value.first : value.first,d.bold,blocked ? RGB(150,40,9) : navy);
            line(lower,value.second,d.small,muted);
            line(chip,m.t(L"Edit…",L"Ändern…"),d.bold,teal,true);
        }
    }
    if (current && GetFocus()==tree) DrawFocusRect(dc,&rect);
    RestoreDC(dc,saved);
}

void list_space(HWND window, ManagerDialog& d) {
    const auto tree = GetDlgItem(window, IDC_FEATURE_TREE);
    const auto item = TreeView_GetSelection(tree);
    if (!item) return;
    const auto leaf=selection(window,d);
    if (!leaf || (!leaf->option && (!leaf->cap.empty() || (GetKeyState(VK_CONTROL) & 0x8000))))
        mark_item(window,d,item);
    else PostMessageW(window,WM_COMMAND,IDC_FEATURE_TOGGLE,0);
}

INT_PTR list_notify(HWND window, ManagerDialog& d, const NMHDR& header) {
    const auto tree = header.hwndFrom;
    const auto owner=row_at(d.model,selected(window));
    if (!owner || d.mark_owner!=owner->package.id+"\n"+owner->source+"\n"+owner->package.digest)
        return FALSE;
    if (header.code == NM_CUSTOMDRAW) {
        const auto& draw = reinterpret_cast<const NMTVCUSTOMDRAW&>(header);
        LRESULT result = CDRF_DODEFAULT;
        if (draw.nmcd.dwDrawStage == CDDS_PREPAINT) result = CDRF_NOTIFYITEMDRAW;
        if (draw.nmcd.dwDrawStage == CDDS_ITEMPREPAINT) result = CDRF_NOTIFYPOSTPAINT;
        if (draw.nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT) paint_setting(window,d,draw);
        SetWindowLongPtrW(window,DWLP_MSGRESULT,result);
        return TRUE;
    }
    if (header.code == TVN_SELCHANGEDW || header.code == TVN_SELCHANGEDA)
        feature_details(window,d);
    if (header.code == TVN_ITEMEXPANDEDW || header.code == TVN_ITEMEXPANDEDA) {
        const auto& event = reinterpret_cast<const NMTREEVIEWW&>(header);
        if (d.tree_keys.contains(event.itemNew.hItem)) {
            const auto& key=d.tree_keys.at(event.itemNew.hItem);
            if (event.action & TVE_COLLAPSE) d.collapsed.insert(key);
            else d.collapsed.erase(key);
        }
    }
    if (header.code == TVN_KEYDOWN) {
        const auto key = reinterpret_cast<const NMTVKEYDOWN&>(header).wVKey;
        if (key == VK_SPACE) list_space(window,d);
        if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            mark_set(window,d,mark_matches);
        }
    }
    if (header.code == NM_CLICK || header.code == NM_DBLCLK) {
        TVHITTESTINFO hit{};
        const auto point = GetMessagePos();
        hit.pt = {static_cast<short>(LOWORD(point)),static_cast<short>(HIWORD(point))};
        ScreenToClient(tree,&hit.pt);
        TreeView_HitTest(tree,&hit);
        RECT rect{};
        if (!hit.hItem || (hit.flags & TVHT_ONITEMBUTTON) ||
            !TreeView_GetItemRect(tree,hit.hItem,&rect,TRUE)) return FALSE;
        const auto leaf = leaf_at(tree,hit.hItem,d);
        const auto chip = status_bounds(tree,rect);
        const bool on_switch = leaf && (leaf->option || (leaf->cap.empty() && PtInRect(&chip,hit.pt)));
        if (header.code == NM_CLICK) {
            SetFocus(tree);
            TreeView_SelectItem(tree,hit.hItem);
            if (on_switch) {
                PostMessageW(window,WM_COMMAND,IDC_FEATURE_TOGGLE,0);
            } else mark_item(window,d,hit.hItem);
        }
        SetWindowLongPtrW(window,DWLP_MSGRESULT,TRUE);
        return TRUE;
    }
    return FALSE;
}
