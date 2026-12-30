// Included from manager.cpp in rf::manager. A profile stores intentions, never trust.
namespace {
using GameSelection=Model::Snapshot;
bool valid_profile_name(std::wstring_view name) {
    return !name.empty() && name.size()<=64 && !iswspace(name.front()) && !iswspace(name.back()) &&
        std::ranges::none_of(name,[](wchar_t c){ return c<32; });
}

auto trust_key(const Row& row) { return std::tuple(row.package.id,row.source,row.package.digest); }

bool authorize(Model& model,Row& row,HWND owner) {
    const bool version_changed=model.choices.at(row.package.id).digest!=row.package.digest;
    if ((version_changed || !row.approved) && !model.consent.contains(trust_key(row))) {
        if (!confirm_trust(owner,row,model.german)) return false;
        model.consent.insert(trust_key(row));
    }
    model.choices.at(row.package.id).digest=row.package.digest;
    return true;
}

fs::path game_folder(const Model& m) { return m.state / feature_preferences(m).stem(); }
fs::path game_file(const Model& m,const std::wstring& name) {
    return game_folder(m)/(path_key(name)+".cfg");
}

fs::path switch_folder(const Model& m,const Row& row) {
    return game_folder(m)/L"switches"/path_key(wide(row.package.id+" "+row.source));
}

fs::path switch_file(const Model& m,const Row& row,const std::wstring& name) {
    return switch_folder(m,row)/(path_key(name)+".cfg");
}

std::string encode_profile(const GameSelection& p) {
    std::ostringstream s;
    s<<"game-v1 "<<utf8(p.name)<<"\r\n";
    if (p.laa) s<<"laa "<<*p.laa<<"\r\n";
    for (const auto& [id,choice]:p.selection)
        s<<"mod "<<id<<' '<<choice.source<<' '<<choice.digest<<"\r\n";
    for (const auto& [key,group]:p.switches)
        for (const auto& [id,on]:group)
            s<<"option "<<key.first<<' '<<key.second<<' '<<id<<' '<<on<<"\r\n";
    for (const auto& [id,decision]:p.decisions) s<<"mode "<<id<<' '<<decision<<"\r\n";
    for (const auto& [key,values]:p.values)
        for (const auto& [id,value]:values) {
            if (key.first.empty()) s<<"data-value "<<key.second<<' '<<id<<' '<<std::quoted(value)<<"\r\n";
            else s<<"value "<<key.first<<' '<<key.second<<' '<<id<<' '<<std::quoted(value)<<"\r\n";
        }
    if (p.bhs_order.size()>1) for (const auto& entry:p.bhs_order) {
        s<<"bhs ";
        automatic_scripts::write_entry(s,entry);
        s<<"\r\n";
    }
    return s.str();
}

GameSelection decode_profile(const fs::path& file) {
    const auto require=[](bool valid){ if (!valid) throw std::runtime_error("Invalid game profile"); };
    require(fs::file_size(file)<=4*1024*1024);
    std::ifstream input(file);
    std::string line;
    require(std::getline(input,line) && line.starts_with("game-v1 "));
    GameSelection p;
    p.bhs_order.clear();
    p.name=wide(line.substr(8));
    require(valid_profile_name(p.name));
    while (std::getline(input,line)) {
        std::istringstream s(line);
        std::string type,a,b,c,d,tail;
        bool flag{};
        require(bool(s>>type));
        if (type=="bhs") {
            automatic_scripts::read_entry(s,p.bhs_order);
            require(!(s>>tail));
            continue;
        }
        require(bool(s>>a));
        if (type=="laa") {
            require(!p.laa && (a=="0" || a=="1"));
            p.laa=a=="1";
        } else if (type=="mode") {
            require(s>>b && valid_feature_id(a) && valid_feature_id(b) && p.decisions.emplace(a,b).second);
        } else if (type=="data-value") {
            require(s>>c>>std::quoted(d) && a.size()<=80 && additive_mods::valid_mod_id(a) &&
                    valid_feature_id(c) && p.values[{"",a}].emplace(c,d).second);
        } else if (type=="value") {
            require(s>>b>>c>>std::quoted(d) && valid_feature_id(a) && b.size()<=80 &&
                additive_mods::valid_mod_id(b) && valid_feature_id(c) && p.values[{a,b}].emplace(c,d).second);
        } else {
            require(s>>b>>c && a.size()<=80 && additive_mods::valid_mod_id(a) && valid_source(b));
            if (type=="mod") require(digest(c) && p.selection.emplace(a,Selection{b,c}).second);
            else require(type=="option" && s>>flag && valid_feature_id(c) && p.switches[{a,b}].emplace(c,flag).second);
        }
        require(!(s>>tail));
    }
    require(input.eof());
    automatic_scripts::complete(p.bhs_order);
    return p;
}

void check_new_name(const Model& m,const std::wstring& name) {
    if (!valid_profile_name(name) || path_key(name)==path_key(L"Standard") ||
        path_key(name)==path_key(m.active_profile) || fs::exists(game_file(m,name)))
        throw std::runtime_error((m.german ?
            "Bitte einen neuen Profilnamen mit 1 bis 64 Zeichen eingeben." :
            "Enter a unique profile name with 1 to 64 characters."));
}

// Only installed manifests supply filesystem paths. Never trust a profile's plugin ID as a path.
using Manifests=std::map<std::pair<std::string,std::string>,mod_settings::Manifest>;
fs::path profile_presets(const Model& m,const std::string& plugin) {
    return plugin.empty() ? mod_settings::pilot_presets(m.profile) : mod_settings::preset_directory(m.profile,plugin);
}

Manifests known_settings(const Model& m,bool opening=false) {
    Manifests result;
    auto add=[&](const auto& plugin,const fs::path& path) {
        try {
            auto manifest=mod_settings::load_manifest(path);
            if (manifest.plugin==plugin) {
                const auto key=std::pair(plugin,manifest.id);
                result.emplace(key,std::move(manifest));
            }
        } catch (const std::exception& e) { m.log.write("Profile skipped invalid manifest: "+std::string(e.what())); }
    };
    for (const auto& row:m.rows)
        for (const auto& [plugin,path]:row.package.native_settings) add(plugin,path);
    for (const auto& [plugin,on]:m.config.plugins) {
        const auto dll=m.profile.parent_path()/L"plugins"/(plugin+".dll");
        const auto path=mod_settings::native_source(m.profile,plugin,dll);
        if (fs::is_regular_file(path)) add(plugin,path);
    }
    if (mod_settings::pilot_mode()==mod_settings::PilotMode::solo) {
        try {
            // Validate the entire selection before admitting any data profile key. IDs share one preset folder.
            Manifests data;
            const auto packages=mod_settings::pilot_packages();
            if (packages.empty()) throw std::runtime_error("Missing virtual XML package");
            for (const auto& package:packages) {
                const auto path=package/mod_settings::manifest_filename;
                if (!mod_settings::virtual_package_root(m.game.parent_path(),package))
                    throw std::runtime_error("Invalid virtual XML package folder");
                for (const auto& input:{package.parent_path(),package,package/L"Data",path}) {
                    const auto flags=GetFileAttributesW(input.c_str());
                    if (flags==INVALID_FILE_ATTRIBUTES || (flags & (FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                        static_cast<bool>(flags & FILE_ATTRIBUTE_DIRECTORY)!=(input!=path))
                        throw std::runtime_error("Missing or redirected virtual XML profile input");
                }
                auto manifest=mod_settings::load_manifest(path);
                if (!manifest.plugin.empty() || manifest.bindings.empty() ||
                    std::ranges::any_of(manifest.bindings,[](const auto& b){return b.kind==mod_settings::BindingKind::bhs_integer;}))
                    throw std::runtime_error("Expected a data XML settings manifest");
                const auto key=std::pair(manifest.plugin,manifest.id);
                if (!data.emplace(key,std::move(manifest)).second)
                    throw std::runtime_error("Duplicate virtual XML settings ID: "+key.second);
            }
            result.merge(data);
        } catch (const std::exception& e) {
            // Recovery and the manager must still open. Recheck strictly before any profile change.
            if (!opening) throw;
            m.log.write("Cannot open virtual XML profile settings: "+std::string(e.what()));
        }
    }
    return result;
}

// Pin inherited choices for independent copies, including requested switches that
// a conflict temporarily suspended. Never grant approval from a saved copy.
GameSelection profile_copy(const Model& model) {
    auto copy=model.snapshot();
    copy.laa=model.large_address_aware;
    const auto pin=[&](const Row& row) {
        for (const auto& [id,feature]:row.features)
            copy.switches[{row.package.id,row.source}][id]=feature.requested;
    };
    pin(model.base);
    for (const auto& row:model.rows) if (row.selected) pin(row);
    return copy;
}

// Roll back writes in reverse order if any subsequent preset or selection cannot be saved.
struct ProfileTransaction {
    std::vector<std::pair<fs::path,std::optional<std::string>>> backups;
    void remember(const fs::path& file) {
        std::optional<std::string> bytes;
        if (fs::exists(file)) {
            const auto length=fs::file_size(file);
            if (length>4*1024*1024) throw std::runtime_error("Settings file too large");
            std::ifstream input(file,std::ios::binary);
            bytes.emplace(static_cast<size_t>(length),'\0');
            if (!input.read(bytes->data(),static_cast<std::streamsize>(length)))
                throw std::runtime_error("Cannot back up settings");
        }
        backups.emplace_back(file,std::move(bytes));
    }
    void rollback() {
        bool ok=true;
        for (auto it=backups.rbegin();it!=backups.rend();++it) {
            try {
                if (it->second) atomic_preferences(it->first,*it->second);
                else if (fs::is_regular_file(it->first)) fs::remove(it->first);
            } catch (...) { ok=false; }
        }
        if (!ok) throw std::runtime_error("Could not restore all settings. Check file permissions before playing.");
    }
};
}

Model::Snapshot Model::snapshot() const {
    return {active_profile,choices,feature_overrides,mode_choices,large_address_aware_override,values,consent,bhs_order};
}

void Model::begin_preview() {
    const auto installed=known_settings(*this,true);
    // Keep unselected packages dormant when this profile is edited outside Solo mode.
    const auto file=game_file(*this,active_profile);
    if (fs::is_regular_file(file)) {
        try {
            const auto prior=decode_profile(file);
            if (prior.name==active_profile)
                for (const auto& [key,group]:prior.values)
                    if (key.first.empty() && !installed.contains(key)) values[key]=group;
        } catch (const std::exception& e) { log.write("Cannot read inactive data settings: "+std::string(e.what())); }
    }
    for (const auto& [key,manifest]:installed) {
        try { values[key]=mod_settings::load_preset(manifest,profile_presets(*this,key.first)); }
        catch (const std::exception& e) { log.write("Cannot load preset: "+std::string(e.what())); }
    }
    remember_baseline();
    saved=snapshot();
    previous.reset();
}

void Model::restore(const Snapshot& p) {
    automatic_changes=0;
    active_profile=p.name;
    choices=p.selection;
    feature_overrides=p.switches;
    mode_choices=p.decisions;
    large_address_aware_override=p.laa;
    large_address_aware=p.laa.value_or(config.large_address_aware);
    values=p.values;
    consent=p.consent;
    bhs_order=p.bhs_order;
    // Loading or undoing a profile must not lose blockers when the selected mod is absent.
    std::erase_if(rows,[](const Row& row){return row.missing;});
    for (const auto& [id,choice]:choices) {
        if (no_workshop && choice.source.starts_with("workshop:")) continue;
        if (std::ranges::any_of(rows,[&](const Row& row) {
                return row.package.id==id && row.source==choice.source;
            })) continue;
        workshop::Package package;
        package.id=id;
        rows.push_back(Row{std::move(package),choice.source,wide(id),{},{},true,true});
    }
    validate();
}

void Model::discard() {
    if (saved) restore(*saved);
    previous.reset();
}

void Model::undo() {
    if (previous) restore(*previous);
    previous.reset();
}

void Model::finish_values() {
    if (editing==values) return;
    previous=snapshot();
    automatic_changes=0;
    values.swap(editing);
    validate();
}

void Model::remember_baseline() {
    baseline.clear();
    const auto capture=[&](const Row& row) {
        auto& current=baseline[{row.package.id,row.source}];
        for (const auto& [id,f]:row.features) current[id]=row.selected && f.effective;
    };
    capture(base);
    for (const auto& row:rows) capture(row);
}

bool Model::changed(const Row& row,std::string_view id) const {
    if (!saved) return false;
    const auto it=row.features.find(id);
    if (it==row.features.end()) return false;
    const auto old=saved->switches.find({row.package.id,row.source});
    const auto before=old!=saved->switches.end() && old->second.contains(id) ?
        old->second.find(id)->second : it->second.inherited;
    const auto start=baseline.find({row.package.id,row.source});
    return before!=it->second.requested || (start!=baseline.end() && start->second.contains(id) &&
        start->second.find(id)->second!=(row.selected && it->second.effective));
}

std::wstring Model::changes() const {
    std::wstring text;
    if (!saved) return text;
    const auto append=[&](const std::wstring& name,bool on) {
        text+=name+(on?t(L"   On\r\n",L"   An\r\n"):t(L"   Off\r\n",L"   Aus\r\n"));
    };
    if (saved->name!=active_profile) text+=t(L"Profile: ",L"Profil: ")+active_profile+L"\r\n";
    if (saved->laa!=large_address_aware_override) append(L"LAA",large_address_aware);
    if (saved->bhs_order!=bhs_order) text+=t(L"Always-active scripts\r\n",L"Dauerhaft aktive Skripte\r\n");
    const auto describe=[&](const Row& row) {
        const auto old=saved->selection.find(row.package.id);
        const bool selected=old!=saved->selection.end() && old->second.source==row.source;
        if (&row!=&base && row.selected!=selected) append(row.name,row.selected);
        for (const auto& [id,f]:row.features) if (changed(row,id))
            append(row.name+L" / "+f.name,row.selected ? f.effective : f.requested);
    };
    describe(base);
    for (const auto& r:rows) describe(r);
    for (const auto& [key,mode]:mode_choices)
        if (!saved->decisions.contains(key) || saved->decisions.at(key)!=mode)
            text+=mode_name(*this,mode)+L"\r\n";
    for (const auto& [key,group]:values)
        for (const auto& [id,value]:group)
            if (!saved->values.contains(key) || !saved->values.at(key).contains(id) || saved->values.at(key).at(id)!=value)
                text+=wide((key.first.empty()?key.second+" / ":"")+id+" = "+value)+L"\r\n";
    if (text.empty() && dirty()) text=t(L"Updated preferences\r\n",L"Neue Auswahl\r\n");
    return text;
}

std::size_t Model::change_count() const { return std::ranges::count(changes(),L'\n'); }

std::vector<std::wstring> Model::profiles() const {
    std::vector<std::wstring> names{L"Standard"};
    if (fs::exists(game_folder(*this))) {
        for (const auto& file:fs::directory_iterator(game_folder(*this))) {
            if (file.path().extension()!=L".cfg") continue;
            try {
                const auto p=decode_profile(file.path());
                if (p.name!=L"Standard" && file.path()==game_file(*this,p.name)) names.push_back(p.name);
            } catch (const std::exception& e) { log.write("Skipping profile: "+std::string(e.what())); }
        }
    }
    if (std::ranges::find(names,active_profile)==names.end()) names.push_back(active_profile);
    std::sort(names.begin()+1,names.end());
    return names;
}

std::vector<std::wstring> Model::switch_presets(const Row& row) const {
    std::vector<std::wstring> names;
    const auto folder=switch_folder(*this,row);
    if (!fs::exists(folder)) return names;
    for (const auto& file:fs::directory_iterator(folder)) {
        if (file.path().extension()!=L".cfg" || !file.is_regular_file()) continue;
        try {
            const auto p=decode_profile(file.path());
            if (file.path()==switch_file(*this,row,p.name)) names.push_back(p.name);
        } catch (const std::exception& e) { log.write("Skipping switch preset: "+std::string(e.what())); }
    }
    std::sort(names.begin(),names.end());
    return names;
}

void Model::save_switch_preset(const Row& row,const std::wstring& name) const {
    if (!valid_profile_name(name) || row.features.empty() || fs::exists(switch_file(*this,row,name)))
        throw std::runtime_error(german?"Bitte einen neuen Vorlagennamen eingeben.":"Enter a unique preset name.");
    Snapshot p;
    p.name=name;
    auto& switches=p.switches[{row.package.id,row.source}];
    for (const auto& [id,f]:row.features) switches[id]=f.requested;
    atomic_preferences(switch_file(*this,row,name),encode_profile(p));
}

void Model::load_switch_preset(const Row& row,const std::wstring& name) {
    const auto p=decode_profile(switch_file(*this,row,name));
    const auto key=std::pair(row.package.id,row.source);
    const auto found=p.switches.find(key);
    if (p.name!=name || found==p.switches.end() || found->second.size()!=row.features.size() ||
        !std::ranges::all_of(found->second,[&](const auto& item){return row.features.contains(item.first);}))
        throw std::runtime_error(german?"Die Schalter dieser Mod haben sich geändert.":"This mod's switches have changed.");
    // Import only this source's requests. Normal validation reports missing providers
    // without enabling a package, copying approval, or changing another mod's choices.
    if (!saved) begin_preview();
    previous=snapshot();
    automatic_changes=0;
    feature_overrides[key]=found->second;
    validate();
}

void Model::delete_switch_preset(const Row& row,const std::wstring& name) const {
    const auto path=switch_file(*this,row,name);
    if (decode_profile(path).name!=name || !fs::remove(path))
        throw std::runtime_error(german?"Vorlage konnte nicht gelöscht werden.":"Could not delete preset.");
}

void Model::new_profile(const std::wstring& name) {
    check_new_name(*this,name);
    Snapshot p;
    p.name=name;
    for (const auto& [key,manifest]:known_settings(*this)) p.values[key]=mod_settings::resolve(manifest);
    previous=snapshot();
    restore(p);
}

void Model::load_profile(const std::wstring& name,HWND owner) {
    if (active_profile==name) return;
    auto p=decode_profile(game_file(*this,name));
    if (name!=p.name) throw std::runtime_error("Incorrect profile name");
    preview_profile(std::move(p),owner);
}

std::string Model::recovery_snapshot() const {
    auto bytes=encode_profile(profile_copy(*this));
    if (bytes.size()>4*1024*1024) throw std::runtime_error("Recovery profile is too large");
    return bytes;
}

bool Model::restore_recovery(HWND owner,const fs::path& file) {
    auto p=decode_profile(file);
    // Recovery edits the current preview. Leave the original named profile intact.
    p.name=active_profile;
    return preview_profile(std::move(p),owner);
}

bool Model::preview_profile(Snapshot p,HWND owner) {
    // A mod update may remove options or narrow ranges. Keep every still-valid value,
    // including settings for disabled mods, and leave the stored profile untouched until Apply.
    std::size_t removed{},reset{};
    for (const auto& [key,manifest]:known_settings(*this)) {
        // A pre-XML profile does not request changes to a newly selected data package.
        if (key.first.empty() && !p.values.contains(key) && values.contains(key)) p.values[key]=values.at(key);
        auto& existing=p.values[key];
        auto normalized=mod_settings::resolve(manifest);
        for (const auto& [id,value]:existing) {
            const auto option=std::ranges::find(manifest.options,id,&mod_settings::Option::id);
            if (option==manifest.options.end()) {
                ++removed;
                continue;
            }
            try { normalized.at(id)=mod_settings::canonical_value(*option,value); }
            catch (const std::runtime_error&) { ++reset; }
        }
        existing.swap(normalized);
    }
    auto draft=*this;
    draft.restore(p);
    for (auto& row:draft.rows)
        if (row.selected && row.can_enable() && !authorize(draft,row,owner)) return false;
    if (removed || reset) {
        const auto warning=std::wstring(t(L"Some settings in this profile no longer match the installed mods.",
            L"Einige Einstellungen im Profil passen nicht mehr zu den installierten Mods."))+
            t(L"\nRemoved options ignored: ",L"\nEntfernte Optionen ignoriert: ")+std::to_wstring(removed)+
            t(L"\nInvalid values reset to defaults: ",L"\nUng\u00fcltige Werte zur\u00fcckgesetzt: ")+std::to_wstring(reset)+
            t(L"\nYou can review these changes before applying them.",L"\nDu kannst die \u00c4nderungen vor dem Übernehmen pr\u00fcfen.");
        log.write(utf8(warning));
        if (owner) MessageBoxW(owner,warning.c_str(),L"RONModBase",MB_OK|MB_ICONINFORMATION);
    }
    previous=snapshot();
    restore(draft.snapshot());
    return true;
}

bool Model::apply(HWND) {
    if (!dirty()) return true;
    const auto pending=snapshot();
    const auto installed=known_settings(*this);
    ProfileTransaction tx;
    const auto write=[&](const Snapshot& snapshot) {
        const auto file=game_file(*this,snapshot.name);
        const auto bytes=encode_profile(snapshot);
        if (bytes.size()>4*1024*1024) throw std::runtime_error("Game profile is too large");
        tx.remember(file);
        atomic_preferences(file,bytes);
    };
    try {
        if (saved->name!=active_profile) {
            // A preset edited in game belongs to the live selection. Switching away must not
            // silently replace the explicit data snapshot that was saved under this name.
            auto leaving=*saved;
            const auto prior=game_file(*this,leaving.name);
            if (fs::is_regular_file(prior)) {
                const auto existing=decode_profile(prior);
                if (existing.name!=leaving.name) throw std::runtime_error("Incorrect profile name");
                for (const auto& [key,group]:existing.values)
                    if (key.first.empty()) leaving.values[key]=group;
            }
            write(leaving);
        }
        write(pending);
        for (const auto& [key,manifest]:installed) {
            if (!values.contains(key) || (saved->values.contains(key) && values.at(key)==saved->values.at(key))) continue;
            const auto directory=profile_presets(*this,key.first);
            tx.remember(directory/("package-"+manifest.id+".ini"));
            mod_settings::save_preset(manifest,directory,values.at(key));
        }
        tx.remember(feature_preferences(*this));
        save_feature_preferences();
        auto staging=*this;
        staging.saved.reset();
        tx.remember(state/L"Launcher.ini");
        staging.save();
        for (const auto& row:rows) {
            if (!row.selected || !consent.contains(trust_key(row))) continue;
            const auto root=approval_state(*this,row);
            const auto file=(row.package.local?"local-"+row.package.id:row.package.item_id)+".txt";
            tx.remember(root/L"approvals"/file);
            workshop::approve(row.package,root);
        }
    } catch (...) {
        tx.rollback();
        throw;
    }
    for (auto& row:rows)
        if (row.selected && consent.contains(trust_key(row))) row.approved=true;
    automatic_changes=0;
    consent.clear();
    remember_baseline();
    saved=snapshot();
    previous.reset();
    validate();
    return true;
}

bool Model::save_as(HWND owner,const std::wstring& name) {
    check_new_name(*this,name);
    const auto original=snapshot();
    auto copy=profile_copy(*this);
    copy.name=name;
    try {
        restore(copy);
        if (apply(owner)) return true;
    } catch (...) { restore(original); throw; }
    restore(original);
    return false;
}

void Model::rename_profile(const std::wstring& name) {
    if (active_profile==L"Standard" || dirty()) throw std::runtime_error("Cannot rename this profile");
    const auto old=game_file(*this,active_profile);
    if (save_as(nullptr,name)) fs::remove(old);
}

bool Model::trusted(const Row& row) const {
    return row.approved || consent.contains(trust_key(row));
}

void Model::delete_profile(HWND owner) {
    if (active_profile==L"Standard" || dirty()) throw std::runtime_error("Cannot delete this profile");
    const auto old=game_file(*this,active_profile);
    load_profile(L"Standard",owner);
    if (active_profile==L"Standard" && apply(nullptr)) fs::remove(old);
}
