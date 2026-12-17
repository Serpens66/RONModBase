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
            if (target.package.id != package || (package==row.package.id && &target!=&row)) continue;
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
            if (const auto current=row.features.find(leaf->id);current!=row.features.end())
                links(current->second.parents,model.t(L"Group",L"Gruppe"));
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
        model.t(L"Changed", L"Geändert"), model.t(L"Shared settings", L"Gemeinsame Einstellungen"),
        model.t(L"Mod settings", L"Mod-Einstellungen"), model.t(L"Personal settings", L"Persönliche Einstellungen"),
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
    if (!row.selected && switch_selected(f)) return m.t(L"Mod off", L"Mod aus");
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
    if (leaf.context || leaf.option || leaf.id.empty()) return ids;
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
    d.layout.arrange(window,true);
}

// A local preset can still enable simulation rules that every player must share.
struct PlayerScope {
    bool required{}, personal{};
    bool mixed() const { return required && personal; }
};

PlayerScope player_scope(const Model& m,const Row& row,const FeaturePreview& feature) {
    PlayerScope scope;
    const auto verifier=m.base.features.find("multiplayer_fingerprint");
    std::set<const FeaturePreview*> seen;
    std::vector<std::pair<const Row*,const FeaturePreview*>> pending{{&row,&feature}};
    while (!pending.empty()) {
        const auto [owner,f]=pending.back();
        pending.pop_back();
        if (!seen.insert(f).second) continue;
        if (f->networked || (verifier!=m.base.features.end() && f==&verifier->second)) scope.required=true;
        else scope.personal=true;
        for (const auto& ref:f->includes) {
            const auto* child=group_owner(m,*owner,ref);
            if (!child) { scope.required=true; continue; }
            auto entry=child->features.find(ref.substr(ref.rfind('.')+1));
            if (entry==child->features.end()) scope.required=true;
            else pending.emplace_back(child,&entry->second);
        }
    }
    return scope;
}

bool shared_setting(const Model& m,const Row& row,const FeaturePreview& f) {
    return player_scope(m,row,f).required;
}

const wchar_t* multiplayer_hint(const Model& m,PlayerScope scope) {
    if (scope.mixed()) return m.t(
        L"\r\nMultiplayer: This group includes settings that must match for all players.",
        L"\r\nMehrspieler: Diese Gruppe enthält Einstellungen, die bei allen Spielern übereinstimmen müssen.");
    if (scope.required) return m.t(L"\r\nMultiplayer: Must match for all players.",
                                   L"\r\nMehrspieler: Muss bei allen Spielern übereinstimmen.");
    if (scope.personal) return m.t(L"\r\nMultiplayer: Each player can choose independently.",
                                   L"\r\nMehrspieler: Jeder Spieler kann diese Einstellung selbst wählen.");
    return m.t(L"\r\nMultiplayer: The mod determines whether this value must match.",
               L"\r\nMehrspieler: Die Mod legt fest, ob dieser Wert übereinstimmen muss.");
}

void feature_details(HWND window, const ManagerDialog& d) {
    const auto& m=d.model;
    const auto row=row_at(m,selected(window));
    const auto leaf=selection(window,d);
    const auto separator=m.t(L"\r\n\r\n────  Technical details  ────\r\n",L"\r\n\r\n────  Technische Details  ────\r\n");
    std::wstring text;
    if (row && leaf && !leaf->cap.empty()) {
        text=leaf->caption;
        if (leaf->mode.empty()) text+=L"\r\n"+leaf->explanation;
        if (auto alt=m.alternatives.find(leaf->cap);alt!=m.alternatives.end()) {
            const auto& group=alt->second;
            std::wstring names;
            // A click on a radio row commits the choice to the draft. Let players
            // compare the effects on the group heading before choosing one.
            PlayerScope scope;
            bool explained=false;
            for (const auto& [mode,ids]:group.members) {
                if (leaf->option && !leaf->mode.empty() && mode!=leaf->mode) continue;
                for (const auto& id:ids) {
                    if (!names.empty()) names+=L"\r\n";
                    names+=wide(id);
                    for (const auto& r:m.rows) if (id.starts_with(r.package.id+".")) {
                        auto f=r.features.find(id.substr(r.package.id.size()+1));
                        if (f!=r.features.end() && f->second.alternatives.contains(leaf->cap)) {
                            const bool offered=!group.shared || (m.modes.contains(leaf->cap) &&
                                m.modes.at(leaf->cap).providers.contains(mode));
                            if (offered) {
                                const auto participant=player_scope(m,r,f->second);
                                scope.required|=participant.required;
                                scope.personal|=participant.personal;
                            }
                            if (offered && (!leaf->option || !leaf->mode.empty()) && !f->second.description.empty()) {
                                if (!leaf->option || group.shared)
                                    text+=L"\r\n\r\n"+r.name+L" · "+f->second.name;
                                text+=L"\r\n"+player_help(f->second.description);
                                explained=true;
                            }
                        }
                    }
                }
            }
            if (!explained && !leaf->mode.empty()) text+=L"\r\n"+leaf->explanation;
            text+=multiplayer_hint(m,scope);
            text+=separator+wide(group.capability)+L"\r\n"+names;
        }
    } else if (row && leaf && row->features.contains(leaf->id)) {
        const auto& f=row->features.at(leaf->id);
        text=title(m,leaf->id,f)+L"    ·    ";
        if (!f.includes.empty()) {
            const auto [count,total]=m.group_counts(*row,leaf->id);
            if (count && (!switch_selected(f) || count!=total) && !f.blocking)
                text+=m.t(L"Custom",L"Individuell");
            else text+=feature_status(m,*row,f);
            text+=L"  "+std::to_wstring(count)+L" / "+std::to_wstring(total);
        } else text+=feature_status(m,*row,f);
        if (!f.reason.empty()) text+=L"\r\n"+f.reason;
        text+=L"\r\n"+(f.description.empty()?std::wstring(m.t(L"No description provided.",L"Für diese Einstellung fehlt eine Beschreibung.")):player_help(f.description));
        if (leaf->context && !f.includes.empty())
            text+=m.t(L"\r\nThis checkbox changes the whole group, including hidden settings.",
                      L"\r\nDieses Kästchen schaltet die ganze Gruppe einschließlich ausgeblendeter Einstellungen.");
        if (!row->selected) text+=m.t(L"\r\nEnable this mod to use these settings.",L"\r\nAktiviere die Mod, damit die Einstellungen wirken.");
        if (row==&m.base && leaf->id=="multiplayer_fingerprint")
            text+=m.t(L"\r\nMultiplayer: All players must enable this check.",
                      L"\r\nMehrspieler: Alle Spieler müssen diesen Abgleich einschalten.");
        else text+=multiplayer_hint(m,player_scope(m,*row,f));
        for (const auto& ref:f.parents) {
            const auto* owner=group_owner(m,*row,ref);
            if (!owner) continue;
            const auto parent=owner->features.find(ref.substr(ref.rfind('.')+1));
            if (parent==owner->features.end()) continue;
            const bool supplied=f.bundled && switch_selected(parent->second);
            text+=supplied?m.t(L"\r\nEnabled by group: ",L"\r\nAktiviert durch Gruppe: "):
                m.t(L"\r\nGroup: ",L"\r\nGruppe: ");
            if (owner!=row) text+=owner->name+L" · ";
            text+=title(m,parent->first,parent->second);
        }
        if (const auto rule=row->package.rules.find(leaf->id);rule!=row->package.rules.end()) {
            for (const auto& need:rule->second.needs) {
                std::wstring options;
                for (const auto& part:workshop::parts(need,'+')) {
                    const auto ref=workshop::qualify(row->package.id,part);
                    const auto* owner=group_owner(m,*row,ref);
                    const auto key=ref.substr(ref.rfind('.')+1);
                    if (!options.empty()) options+=m.t(L" or ",L" oder ");
                    if (!owner || !owner->features.contains(key)) options+=wide(part);
                    else {
                        if (owner!=row) options+=owner->name+L" · ";
                        options+=title(m,key,owner->features.at(key));
                    }
                }
                text+=m.t(L"\r\nRequires: ",L"\r\nBenötigt: ")+options;
            }
        }
        text+=separator+wide(row->package.id+"."+leaf->id);
        text+=m.t(L"\r\nRequested: ",L"\r\nGewünscht: ");
        text+=state_text(m,f.requested);
        text+=m.t(L"   Effective: ",L"   Wirksam: ");
        text+=state_text(m,f.effective);
        text+=m.t(L"   Default: ",L"   Standard: ");
        text+=state_text(m,f.inherited);
        if (!f.details.empty()) text+=L"\r\n"+f.details;
    } else if (row && leaf && leaf->id.empty() && leaf->value<row->values.size()) {
        const auto& [name,value,help,network_mode]=row->values.at(leaf->value);
        text=name+L"\r\n"+value;
        if (!help.empty()) text+=L"\r\n"+player_help(help);
        text+=multiplayer_hint(m,{network_mode==additive_mods::NetworkMode::networked,
                                  network_mode==additive_mods::NetworkMode::clientside});
        if (row->invalid_values.contains(leaf->value)) text+=L"\r\n"+row->problem;
    } else if (row) {
        text=d.leaves.empty()?m.t(L"No matching settings.",L"Keine passenden Einstellungen."):
            m.t(L"Click a checkbox to switch settings on or off. Click a name to select rows in blue. Ctrl adds individual rows, Shift selects a range.",
                L"Das Kästchen schaltet ein oder aus. Ein Klick auf den Namen markiert die Zeile blau. Strg ergänzt einzelne Zeilen, Umschalt markiert einen Bereich.");
    }
    label(window,IDC_FEATURE_DETAILS,text.c_str());
    const auto links=row && (!leaf || leaf->cap.empty())?related(m,*row,leaf):std::vector<Destination>{};
    if (!links.empty()) label(window,IDC_REQUIREMENT,links.size()==1?(L"→ "+links.front().name).c_str():
        m.t(L"→ Show related settings…",L"→ Verknüpfte Einstellungen anzeigen…"));
    ShowWindow(GetDlgItem(window,IDC_REQUIREMENT),links.empty()?SW_HIDE:SW_SHOWNA);
    d.layout.arrange(window,true);
}

// Qualify includes against the current source, not a second installation of
// the same mod. A child included twice is shown under the narrower subgroup.
struct SettingHierarchy {
    std::map<std::string,std::string> parent;
    std::map<std::string,std::vector<std::string>> children;

    explicit SettingHierarchy(const Row& row) {
        const auto prefix=row.package.id+".";
        for (const auto& [id,f]:row.features) {
            for (const auto& ref:f.includes) {
                if (!ref.starts_with(prefix)) continue;
                const auto child=ref.substr(prefix.size());
                if (child==id || !row.features.contains(child) || diagnostic(row,id)!=diagnostic(row,child)) continue;
                if (parent.contains(child) && row.features.at(parent.at(child)).includes.size()<=f.includes.size()) continue;
                auto root=id;
                while (parent.contains(root) && root!=child) root=parent.at(root);
                if (root!=child) parent[child]=id;
            }
        }
        for (const auto& [child,id]:parent) children[id].push_back(child);
    }
};

// Group changes also affect unlisted descendants. Never keep a group ID
// when Ctrl, Shift or filtering has excluded any member of its subtree.
bool complete_group(const Row& row,const std::string& id,const std::set<std::string>& selected_ids) {
    if (!selected_ids.contains(id)) return false;
    const auto prefix=row.package.id+".";
    std::vector<std::string> pending=row.features.at(id).includes;
    std::set<std::string> visited;
    while (!pending.empty()) {
        auto ref=std::move(pending.back());
        pending.pop_back();
        if (!visited.insert(ref).second) continue;
        if (!ref.starts_with(prefix)) return false;
        const auto child=ref.substr(prefix.size());
        if (!selected_ids.contains(child) || !row.features.contains(child) ||
            diagnostic(row,id)!=diagnostic(row,child)) return false;
        const auto& children=row.features.at(child).includes;
        pending.insert(pending.end(),children.begin(),children.end());
    }
    return true;
}

void prune_groups(const Row& row,ManagerDialog& d) {
    // Collect first. Every check must observe the same set of selected IDs.
    std::vector<std::string> remove;
    for (const auto& id:d.marks)
        if (!row.features.contains(id) || (!row.features.at(id).includes.empty() && !complete_group(row,id,d.marks)))
            remove.push_back(id);
    for (const auto& id:remove) d.marks.erase(id);
}

enum class CheckState { off, partial, on };

CheckState check_state(const Model& m,const Row& row,const std::string& id) {
    const auto& f=row.features.at(id);
    const bool active=row.selected ? f.effective : switch_selected(f);
    if (f.includes.empty()) return active ? CheckState::on : CheckState::off;
    const auto [count,total]=m.group_counts(row,id);
    if (active && count==total) return CheckState::on;
    if (count || active) return CheckState::partial;
    return CheckState::off;
}

CheckState aggregate_state(const Model& m,const Row& row,const std::vector<std::string>& ids) {
    bool any=false, all=true;
    std::set<std::string> seen;
    for (const auto& id:ids) {
        const auto& feature=row.features.at(id);
        if (!feature.alternatives.empty()) {
            const auto& cap=feature.alternatives.begin()->first;
            const auto& group=m.alternatives.at(cap);
            if (!group.shared) {
                if (!seen.insert(cap).second) continue;
                any|=group.pending || !group.selected.empty();
                all&=!group.pending && !group.selected.empty();
                continue;
            }
        }
        const auto state=check_state(m,row,id);
        any|=state!=CheckState::off;
        all&=state==CheckState::on;
    }
    return !any ? CheckState::off : all ? CheckState::on : CheckState::partial;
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
    auto old_top = !new_mod && !d.all_problems && !d.previous_top.empty() ?
        d.previous_top : identify(TreeView_GetFirstVisible(tree));
    auto old_focus = !new_mod && !d.all_problems && !d.previous_focus.empty() ?
        d.previous_focus : identify(TreeView_GetSelection(tree));
    if (!d.all_problems) { d.previous_top.clear(); d.previous_focus.clear(); }
    const auto filtered=filter!=0 || !needle.empty();
    if (new_mod) {
        d.filtered=false;
        d.unfiltered_top.clear();
        d.unfiltered_focus.clear();
    }
    if (filtered && !d.filtered) {
        d.unfiltered_top=old_top;
        d.unfiltered_focus=old_focus;
    } else if (!filtered && d.filtered && keep.empty()) {
        old_top=d.unfiltered_top;
        old_focus=d.unfiltered_focus;
    }
    d.filtered=filtered;
    const auto old_position = GetScrollPos(tree, SB_VERT);
    const auto wanted = keep.empty() ? old_focus : "f/" + std::string(keep);
    std::set<std::string> displayed;
    const SettingHierarchy hierarchy(row ? *row : m.base);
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
                    (filter==4 && !m.changed(*row,id)) || (filter==5 && !shared_setting(m,*row,f)) || filter==6 ||
                    (filter==7 && shared_setting(m,*row,f)) || (filter==8 && !advanced)) continue;
                const auto header=radio_header(m,cap,id);
                if (!include && !matches(header.caption,needle) && !matches(header.explanation,needle) &&
                    !std::ranges::any_of(radio_rows(m,header),[&](const Leaf& l){
                        return matches(l.caption,needle) || matches(l.explanation,needle);
                    })) continue;
                displayed.insert(cap);
                groups[{advanced,group}].emplace_back(header.caption+L"    "+header.explanation,header);
            }
            const bool checked=row->selected ? f.effective : switch_selected(f);
            if (grouped || !include || (filter == 1 && !checked) || (filter == 2 && checked) ||
                (filter == 3 && !attention(f)) || (filter == 4 && !m.changed(*row, id)) ||
                (filter == 5 && !shared_setting(m,*row,f)) || filter == 6 || (filter == 7 && shared_setting(m,*row,f)) ||
                (filter == 8 && !advanced)) continue;
            groups[{advanced,group}].emplace_back(name + L"    " + feature_status(m,*row,f), Leaf{id});
        }
        if (global) {
            for (const auto& [cap,g] : m.alternatives) if (cap==g.capability && g.pending && !displayed.contains(cap)) {
                const auto header=radio_header(m,cap,{});
                groups[{false,m.t(L"Other mods",L"Weitere Mods")}].emplace_back(header.caption,header);
            }
        }
        if (filter == 0 || filter == 6 || filter==3 || filter==5 || filter==7) {
            const std::wstring group = m.t(L"Mod settings", L"Mod-Einstellungen");
            for (std::size_t i = 0; i < row->values.size(); ++i) {
                if (filter==3 && !row->invalid_values.contains(i)) continue;
                const auto& [name, value, help, network_mode] = row->values[i];
                if ((filter==5 && network_mode!=additive_mods::NetworkMode::networked) ||
                    (filter==7 && network_mode!=additive_mods::NetworkMode::clientside)) continue;
                if (matches(name, needle) || matches(value, needle) || matches(help, needle) || matches(group, needle))
                    groups[{false,group}].emplace_back(name + L"    " + value, Leaf{{}, i});
            }
        }
        // Keep matching children visible inside their parent even if only
        // the child matched. Context-only parents never enter filtered batches.
        std::map<std::string,Entry> nested;
        std::set<std::string> matched;
        for (auto& [category,entries]:groups) {
            std::erase_if(entries,[&](const Entry& entry){
                const auto& leaf=entry.second;
                if (!leaf.cap.empty() || leaf.id.empty()) return false;
                nested.emplace(leaf.id,entry);
                matched.insert(leaf.id);
                return true;
            });
        }
        for (auto id:matched) {
            while (hierarchy.parent.contains(id)) {
                id=hierarchy.parent.at(id);
                const auto& f=row->features.at(id);
                nested.try_emplace(id,title(m,id,f),Leaf{id});
            }
        }
        for (auto& [id,entry]:nested) {
            const auto& f=row->features.at(id);
            if (!f.includes.empty()) {
                const auto [on,total]=m.group_counts(*row,id);
                entry.second.context=!complete_group(*row,id,matched);
                entry.second.caption=title(m,id,f)+L"   "+std::to_wstring(on)+L"/"+std::to_wstring(total)+m.t(L" active",L" aktiv");
                if (check_state(m,*row,id)==CheckState::partial)
                    entry.second.caption+=m.t(L" · Custom",L" · Individuell");
                if (entry.second.context) entry.second.caption+=m.t(L" · Entire group",L" · Ganze Gruppe");
                entry.first=entry.second.caption;
            }
        }
        for (const auto& [id,entry]:nested) {
            if (hierarchy.parent.contains(id)) continue;
            const auto& f=row->features.at(id);
            const auto advanced=diagnostic(*row,id);
            const std::wstring name=advanced ? m.t(L"Advanced · Diagnostics",L"Erweitert · Diagnose") :
                f.category.empty() ? m.t(L"Settings",L"Einstellungen") : f.category;
            auto& target=groups[{advanced,name}];
            std::vector<std::string> pending{id};
            while (!pending.empty()) {
                auto next=pending.back();
                pending.pop_back();
                target.push_back(nested.at(next));
                if (!hierarchy.children.contains(next)) continue;
                const auto& children=hierarchy.children.at(next);
                for (auto it=children.rbegin();it!=children.rend();++it)
                    if (nested.contains(*it)) pending.push_back(*it);
            }
        }
        std::erase_if(groups,[](const auto& pair){return pair.second.empty();});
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
            if (l.id.empty() || l.context) return false;
            const auto& feature=row->features.at(l.id);
            return row->selected ? feature.effective : switch_selected(feature);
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
        const auto total=std::ranges::count_if(entries,[](const Entry& entry){return !entry.second.context;});
        if (total && !id.empty()) label_text += std::to_wstring(enabled) + L" / ";
        if (total) label_text += std::to_wstring(total);
        const auto branch = add_item(tree, TVI_ROOT, label_text, 0);
        remember(branch,group_key);
        if (issues) d.problems.insert(branch);
        if (new_mod && (advanced || (!d.leaves.empty() && row->features.size() > 15)))
            d.collapsed.insert(group_key);
        bool expand = issues || filter || !needle.empty() || !d.collapsed.contains(group_key);
        std::map<std::string,HTREEITEM> positions;
        for (const auto& [text, leaf] : entries) {
            d.leaves.push_back(leaf);
            auto parent=branch;
            if (leaf.cap.empty() && hierarchy.parent.contains(leaf.id)) {
                const auto& owner=hierarchy.parent.at(leaf.id);
                if (positions.contains(owner)) parent=positions.at(owner);
            }
            const auto item = add_item(tree, parent, text, d.leaves.size());
            if (!leaf.id.empty() && leaf.cap.empty()) positions[leaf.id]=item;
            if (blocked(leaf)) {
                for (auto p=item;p;p=TreeView_GetParent(tree,p)) d.problems.insert(p);
            }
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
        for (const auto& [feature,item]:positions)
            if (TreeView_GetChild(tree,item) && (filtered || d.problems.contains(item) || !d.collapsed.contains("f/"+feature)))
                TreeView_Expand(tree,item,TVE_EXPAND);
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
    if (row) prune_groups(*row,d);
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
    std::set<std::string> result;
    std::vector<HTREEITEM> nodes{branch};
    while (!nodes.empty()) {
        auto parent=nodes.back();
        nodes.pop_back();
        for (auto item=TreeView_GetChild(tree,parent);item;item=TreeView_GetNextSibling(tree,item)) {
            if (const auto leaf=leaf_at(tree,item,d))
                for (const auto& id:mark_ids(d.model,row,*leaf)) result.insert(id);
            if (TreeView_GetChild(tree,item)) nodes.push_back(item);
        }
    }
    return {result.begin(),result.end()};
}

void toggle_category(HWND window,ManagerDialog& d,const Row& row) {
    auto tree=GetDlgItem(window,IDC_FEATURE_TREE);
    const auto item=TreeView_GetSelection(tree);
    if (!item || !editable(d.model,row)) return;
    const auto ids=category_ids(tree,item,row,d);
    if (ids.empty()) return;
    // Pending, paused or intentionally skipped variants can leave the display
    // mixed even after every possible feature has already been requested.
    const bool enable=std::ranges::any_of(ids,[&](const auto& id) {
        return !switch_selected(row.features.at(id)) && !d.model.bulk_protected(row,id);
    });
    FeatureOverrides changes;
    for (const auto& id:ids) changes[id]=enable;
    const auto index=selected(window);
    d.model.confirm_edit(window,row,changes,false,enable);
    fill(window,d,index);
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
    if (leaf && leaf->cap.empty() && TreeView_GetChild(tree,item)) {
        const auto children=category_ids(tree,item,*row,d);
        ids.insert(ids.end(),children.begin(),children.end());
    }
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
    prune_groups(*row,d);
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
    prune_groups(*row,d);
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

RECT setting_box(HWND tree,const RECT& row) {
    const auto unit=static_cast<LONG>(TreeView_GetItemHeight(tree));
    const auto top=row.top+(row.bottom-row.top-unit*2/3)/2;
    const auto left=row.left+unit/4;
    return {left,top,left+unit*2/3,top+unit*2/3};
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
    const bool marked_row=!ids.empty() && (leaf ? std::ranges::any_of(ids,[&](const auto& id){return d.marks.contains(id);}) :
        std::ranges::all_of(ids,[&](const auto& id){return d.marks.contains(id);}));
    const auto radio=leaf && !leaf->cap.empty();
    if (radio && !d.model.alternatives.contains(leaf->cap)) { RestoreDC(dc,saved); return; }
    const auto background = marked_row ? RGB(196,224,255) : blocked ? RGB(255,230,212) : current ? RGB(230,241,255) : leaf ? RGB(255,255,255) : RGB(239,244,248);
    const auto navy = RGB(24,51,75);
    const auto muted = RGB(73,98,115);
    const auto teal = RGB(0,109,98);
    const auto paint = [&](RECT bounds,COLORREF color) {
        SetDCBrushColor(dc,color);
        FillRect(dc,&bounds,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto backdrop=rect;
    if(leaf && !TreeView_GetChild(tree,item)) backdrop.left=0;
    paint(backdrop,background);
    SetBkMode(dc,TRANSPARENT);
    const auto line = [&](RECT bounds, const std::wstring& text, HFONT font, COLORREF ink, bool center=false) {
        if (font) SelectObject(dc,font);
        SetTextColor(dc,ink);
        DrawTextW(dc,text.c_str(),-1,&bounds,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:DT_LEFT));
    };
    RECT text = rect;
    text.left += unit/4;
    const auto checkable=leaf ? (!radio && !leaf->id.empty()) : !ids.empty();
    if (checkable) {
        const auto state=leaf ? check_state(d.model,*row,leaf->id) : aggregate_state(d.model,*row,ids);
        auto box=setting_box(tree,rect);
        DrawFrameControl(dc,&box,DFC_BUTTON,DFCS_FLAT|DFCS_BUTTONCHECK|
            (state==CheckState::on?DFCS_CHECKED:0)|(!editable(d.model,*row)?DFCS_INACTIVE:0));
        if (state==CheckState::partial) {
            InflateRect(&box,-(box.right-box.left)/5,-(box.bottom-box.top)/3);
            paint(box,RGB(14,86,158));
        }
    }
    if (checkable || (leaf && leaf->option)) text.left+=unit;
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
        line({text.left,middle,text.right-unit/4,rect.bottom},player_help(leaf->explanation,true),d.small,blocked ? color : muted);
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
        const auto end=(leaf->id.empty()?chip.left:rect.right)-unit/4;
        const RECT upper{text.left,rect.top,end,split};
        const RECT lower{text.left,split,end,rect.bottom};
        if (!leaf->id.empty()) {
            const auto& f = row->features.at(leaf->id);
            auto caption=leaf->caption.empty()?title(m,leaf->id,f):leaf->caption;
            const bool issue=attention(f) || (!row->selected && switch_selected(f));
            const auto warning = blocked ? RGB(166,40,40) : RGB(141,72,3);
            if (issue) caption=std::wstring(feature_status(m,*row,f))+L" · "+caption;
            if (m.changed(*row,leaf->id)) caption += m.t(L"   · Changed",L"   · Geändert");
            line(upper,caption,d.bold,issue||blocked?warning:navy);
            line(lower,!f.reason.empty() ? f.reason : f.description.empty() ?
                std::wstring(m.t(L"No description provided.",L"Keine Beschreibung vorhanden.")) : player_help(f.description,true),
                d.small, issue ? warning : muted);
        } else if (leaf->value < row->values.size()) {
            const auto& value = row->values[leaf->value];
            line(upper,blocked ? L"! " + value.name : value.name,d.bold,blocked ? RGB(150,40,9) : navy);
            line(lower,value.value,d.small,muted);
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
    if (GetKeyState(VK_CONTROL) & 0x8000) mark_item(window,d,item);
    else if (leaf && !leaf->cap.empty() && !leaf->option) TreeView_Expand(tree,item,TVE_TOGGLE);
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
        if (!d.filtered && d.tree_keys.contains(event.itemNew.hItem)) {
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
        auto box=setting_box(tree,rect);
        InflateRect(&box,3,3);
        const bool on_switch = leaf && leaf->option ? true :
            leaf && leaf->cap.empty() && leaf->id.empty() ? PtInRect(&chip,hit.pt)!=FALSE :
            (!leaf || leaf->cap.empty()) && PtInRect(&box,hit.pt);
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
