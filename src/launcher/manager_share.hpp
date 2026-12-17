// Included from manager.cpp. Only local manifests define the bit order and
// numeric domains. A packet never supplies a path, command, approval or URL.
namespace share_codec {
constexpr std::string_view alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
std::string encode(std::string_view bytes) {
    std::string result;
    unsigned bits=0,n=0;
    for (unsigned char c:bytes) {
        bits=(bits<<8)|c; n+=8;
        while (n>=6) { n-=6; result+=alphabet[(bits>>n)&63]; }
    }
    if (n) result+=alphabet[(bits<<(6-n))&63];
    return result;
}
void check(bool valid) {
    if (!valid) throw std::runtime_error("Invalid or incompatible RONModBase profile");
}
struct Reader {
    std::string bytes;
    size_t pos{};
    explicit Reader(std::string_view text) {
        check(!text.empty() && text.size()<=2850);
        unsigned bits=0,n=0;
        for (auto c:text) {
            const auto v=alphabet.find(c);
            check(v!=alphabet.npos);
            bits=(bits<<6)|static_cast<unsigned>(v); n+=6;
            if (n>=8) { n-=8; bytes+=static_cast<char>((bits>>n)&255); }
        }
        check(encode(bytes)==text);
    }
    unsigned byte() { check(pos<bytes.size()); return static_cast<unsigned char>(bytes[pos++]); }
    std::string field() {
        const auto size=byte();
        check(size<=bytes.size()-pos);
        auto s=bytes.substr(pos,size); pos+=size;
        check(s.find_first_of("\r\n\0",0,3)==s.npos);
        return s;
    }
};
bool required(const Row& r) {
    if (r.features.empty() || std::ranges::any_of(r.features,[](const auto& pair){
        return pair.second.networked && pair.second.effective;
    })) return true;
    for (const auto& [plugin,path]:r.package.native_settings) {
        const auto m=mod_settings::load_manifest(path);
        if (std::ranges::any_of(m.options,[&](const auto& o){
            return o.network_mode==additive_mods::NetworkMode::networked &&
                (o.required_feature.empty() || !r.features.contains(o.required_feature) ||
                 r.features.at(o.required_feature).effective);
        })) return true;
    }
    return false;
}
bool shared(const std::string& id,const FeaturePreview& f,bool full) {
    return full || f.networked || id=="multiplayer_fingerprint";
}
bool shared_value(const mod_settings::Option& o,bool full) {
    // A missing classification inherits from the loaded DLL, unavailable in the launcher.
    // Leave such values to manual matching rather than publishing private preferences.
    return full || o.network_mode==additive_mods::NetworkMode::networked;
}
}
std::string Model::share(bool full) const {
    using namespace share_codec;
    std::string bytes;
    auto put=[&](size_t n){check(n<=255); bytes+=static_cast<char>(n);};
    auto field=[&](std::string_view s){put(s.size());bytes+=s;};
    put(full?2:1); put(large_address_aware);
    std::map<std::string,const Row*> ordered;
    for (const auto& r:rows) if (r.selected && (full || required(r))) ordered.emplace(r.package.id,&r);
    put(ordered.size());
    auto pack=[&](const Row& row){
        field(row.package.id); field(row.package.version); field(row.package.digest);
        unsigned bits=0,n=0;
        for (const auto& [id,f]:row.features) if (shared(id,f,full)) {
            if (full?f.requested:f.effective) bits|=1u<<n;
            if (++n==8) {put(bits); bits=n=0;}
        }
        if (n) put(bits);
        for (const auto& [plugin,path]:row.package.native_settings) {
            const auto manifest=mod_settings::load_manifest(path);
            const auto key=std::pair(plugin,manifest.id);
            const auto resolved=values.contains(key)?mod_settings::resolve(manifest,values.at(key)):
                mod_settings::load_preset(manifest,mod_settings::preset_directory(profile,plugin));
            for (const auto& o:manifest.options) if (shared_value(o,full)) {
                // Inactive conditional values do not enter the runtime fingerprint.
                const auto feature=row.features.find(o.required_feature);
                if (!full && feature!=row.features.end() && !feature->second.effective) field({});
                else field(resolved.at(o.id));
            }
        }
    };
    pack(base);
    for (const auto& [id,row]:ordered) pack(*row);
    // Effective switches already resolve suspended alternatives for mandatory-only imports.
    if (full) for (const auto& [cap,mode]:modes) if (mode.providers.size()>1) {
        field(cap);field(mode.selected);
    }
    return encode(bytes);
}

void Model::receive(std::string_view packet,bool full) {
    using namespace share_codec;
    Reader in(packet);
    check(in.byte()==(full?2u:1u));
    auto p=snapshot();
    const auto laa=in.byte();
    check(laa<=1);
    if (large_address_aware!=bool(laa)) p.laa=bool(laa);
    if (full) p.selection.clear();
    std::set<std::string> received, off;
    std::vector<std::string> enabled;
    const auto count=in.byte();
    for (unsigned i=0;i<=count;++i) {
        const auto id=in.field(),version=in.field(),hash=in.field();
        check(additive_mods::valid_mod_id(id) && (i?digest(hash):id=="base" && hash.empty()));
        const Row* target=i?nullptr:&base;
        if (i) for (const auto& row:rows) {
            if (row.package.id!=id || row.package.digest!=hash || !row.can_enable()) continue;
            if (!target || row.selected || (row.approved && !target->approved)) target=&row;
            if (row.selected) break;
        }
        if (!target || target->package.version!=version) {
            check(version.size()<=64 && std::ranges::all_of(version,[](unsigned char c){return c>=32 && c<127;}));
            throw std::runtime_error(std::string(german?"Bitte passende Version installieren: ":"Install the matching version: ")+id+" "+version);
        }
        const auto& row=*target;
        if (i) {
            check(received.insert(id).second);
            p.selection.insert_or_assign(id,Selection{row.source,hash});
        }
        unsigned bits=0,n=0;
        for (const auto& [key,f]:row.features) if (shared(key,f,full)) {
            if (!n) {bits=in.byte(); n=8;}
            const bool on=(bits&1)!=0;
            check(key!="multiplayer_fingerprint" || on);
            if (!full) {
                if (on) enabled.push_back(id+"."+key);
                else off.emplace(id+"."+key);
            }
            if (on!=f.requested) p.switches[{id,row.source}][key]=on;
            bits>>=1; --n;
        }
        check(bits==0);
        for (const auto& [plugin,path]:row.package.native_settings) {
            const auto manifest=mod_settings::load_manifest(path);
            const auto key=std::pair(plugin,manifest.id);
            if (!p.values.contains(key)) p.values[key]=mod_settings::load_preset(manifest,mod_settings::preset_directory(profile,plugin));
            for (const auto& o:manifest.options) if (shared_value(o,full)) {
                const auto value=in.field();
                if (value.empty() && !full && !o.required_feature.empty()) continue;
                p.values[key][o.id]=mod_settings::canonical_value(o,value);
            }
        }
    }
    if (!full) for (const auto& row:rows) {
        if (!row.selected || received.contains(row.package.id) || !required(row)) continue;
        // A mixed package may still be supplying the guest's own zoom or other local options.
        const bool keep=std::ranges::any_of(row.features,[](const auto& pair){
            return !pair.second.networked && pair.second.requested;
        });
        if (!keep) p.selection.erase(row.package.id);
        else for (const auto& [id,f]:row.features) if (f.networked) {
            off.emplace(row.package.id+"."+id);
            if (f.requested) p.switches[{row.package.id,row.source}][id]=false;
        }
    }
    auto draft=*this;
    draft.restore(p);
    if (!full && !off.empty()) {
        // A guest's local group switch must not re-enable a shared feature
        // explicitly disabled by the host. Preserve its other local members.
        auto adjusted=draft;
        split_groups(draft,adjusted,draft.base,off);
        p.switches=std::move(adjusted.feature_overrides);
    }
    if (full) while (in.pos<in.bytes.size()) {
        const auto cap=in.field(),mode=in.field();
        check(draft.modes.contains(cap) && draft.modes.at(cap).providers.contains(mode));
        p.decisions[draft.mode_keys.at(cap)]=mode;
    }
    check(in.pos==in.bytes.size());
    draft.restore(p);
    if (!full) {
        // A shared feature may need a local service (e.g. AI growth needs mod
        // observation). Infer only unambiguous requirements from installed rules.
        // Never import a host's private preferences or choose alternative providers.
        std::set<std::string> visited;
        bool changed=false;
        while (!enabled.empty()) {
            auto key=std::move(enabled.back());
            enabled.pop_back();
            if (!visited.insert(key).second) continue;
            const auto entry=draft.plan.entries.find(key);
            if (entry==draft.plan.entries.end()) continue;
            for (const auto& member:entry->second.includes)
                if (!off.contains(member)) enabled.push_back(member);
            for (const auto& need:entry->second.needs) {
                if (need.find_first_of("+@")!=need.npos || off.contains(need)) continue;
                const auto dep=draft.plan.entries.find(need);
                if (dep==draft.plan.entries.end() || dep->second.required) continue;
                const auto* owner=group_owner(draft,draft.base,need);
                if (!owner) continue;
                enabled.push_back(need);
                const auto& id=dep->second.id;
                const auto& local=owner->features.at(id);
                if (!local.requested && !local.bundled) {
                    p.switches[{owner->package.id,owner->source}][id]=true;
                    changed=true;
                }
            }
        }
        if (changed) draft.restore(p);
    }
    // Re-resolve locally so that bundled features and different defaults cannot
    // silently change the received selection.
    if (draft.share(full)!=packet)
        throw std::runtime_error(german?"Lokale Abhängigkeiten prüfen.":"Check local dependencies.");
    previous=snapshot();
    restore(p);
}

// Recheck the packet against a fresh installation scan after the old process
// exits. Never reuse another player's approvals or overwrite an existing profile.
bool Model::accept_host(std::string_view packet,bool full) {
    auto draft=*this;
    draft.receive(packet,full);
    std::wstring name;
    for (unsigned i=1;i<=10000;++i) {
        name=L"Multiplayer "+std::to_wstring(i);
        if (!fs::exists(game_file(*this,name)) && path_key(name)!=path_key(active_profile)) break;
    }
    check_new_name(*this,name);
    draft.active_profile=name;
    for (auto& row:draft.rows) if (row.selected && !authorize(draft,row,nullptr))
        throw std::runtime_error(german?"Übernahme abgebrochen.":"Import cancelled.");
    draft.validate();
    previous=snapshot();
    restore(draft.snapshot());
    // Playing once without mods, or changing presets in game, can make the
    // freshly read selection differ from the preview the player confirmed.
    if (playing && (!saved || playing->snapshot()!=*saved || playing->large_address_aware!=saved->laa.value_or(config.large_address_aware))) {
        message=t(L"Settings changed during play. Review the imported profile before starting.",
            L"Einstellungen haben sich im Spiel geändert. Prüfe das übernommene Profil vor dem Start.");
        return false;
    }
    return ready() && apply(nullptr);
}
