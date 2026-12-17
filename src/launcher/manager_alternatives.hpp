// Included by manager.cpp. Keep the display catalog separate from the active
// plan: disabled providers must be discoverable without entering the runtime.
namespace {
struct VariantCatalog {
    Model& model;
    struct Provider {
        Row* row;
        FeaturePreview* feature;
        std::string label;
    };
    using Key=std::pair<std::string,std::string>;
    std::map<Key,Provider> providers;
    std::map<std::string,std::set<Key>> conflicts;

    void record(const std::string& scope,const std::string& cap,const std::string& value,const std::string& key) {
        auto& group=model.alternatives[scope+cap];
        group.capability=cap;
        auto& refs=group.members[value];
        if (std::ranges::find(refs,key)==refs.end()) refs.push_back(key);
    }
    void add(Row& row,const std::string& key,const managed::Entry& entry) {
        // Preferences of an inactive second installation must never edit the active copy.
        const std::string scope=row.selected?"":row.package.id+"@"+row.source+"/";
        providers[{scope,key}]={&row,&row.features.at(entry.id),entry.label};
        for (const auto& claim:entry.claims) {
            const auto parts=workshop::parts(claim,':');
            record(scope,parts[0],parts[1],key);
        }
        for (const auto& other:entry.conflicts)
            conflicts[scope].emplace(std::min(key,other),std::max(key,other));
    }
    void finish() {
        for (const auto& [scope,pairs]:conflicts) for (const auto& [a,b]:pairs) {
            if (!providers.contains({scope,a}) || !providers.contains({scope,b})) continue;
            const auto first=a.substr(a.rfind('.')+1), second=b.substr(b.rfind('.')+1);
            const auto cap="choice_"+first+"_"+second;
            record(scope,cap,first,a);
            record(scope,cap,second,b);
        }
        std::erase_if(model.alternatives,[](const auto& pair){return pair.second.members.size()<2;});
        for (auto& [id,group]:model.alternatives) {
            const auto scope=id.substr(0,id.size()-group.capability.size());
            std::string identity=group.capability;
            std::set<std::string> requested;
            for (const auto& [mode,refs]:group.members) {
                group.shared|=refs.size()>1;
                for (const auto& ref:refs) {
                    const auto& provider=providers.at({scope,ref});
                    auto& feature=*provider.feature;
                    feature.alternatives[id]=mode;
                    group.providers[mode].push_back(wide(provider.label));
                    if (feature.requested || feature.bundled) requested.insert(mode);
                    identity+="\n"+ref+"="+mode+"@"+provider.row->source+"/"+provider.row->package.version;
                }
            }
            group.token="v_"+sha256({reinterpret_cast<const std::uint8_t*>(identity.data()),identity.size()}).substr(0,48);
            if (scope.empty() && model.modes.contains(id))
                group.selected=model.modes.at(id).selected;
            else if (requested.size()==1)
                group.selected=*requested.begin();
            group.pending=requested.size()>1 && group.selected.empty();
        }
    }
};
}

bool Model::select_variant(HWND owner,const Row& row,std::string_view capability,std::string_view mode) {
    const auto found=alternatives.find(capability);
    if (found==alternatives.end()) return false;
    const auto& group=found->second;
    if (!saved) begin_preview();
    if (group.shared) {
        const auto active=modes.find(capability);
        if (active==modes.end() || !active->second.providers.contains(mode) || active->second.selected==mode) return false;
        choose_mode(capability,mode);
        return true;
    }
    if (!mode.empty() && !group.members.contains(mode)) return false;
    auto draft=*this;
    const bool inactive=group.capability!=capability;
    std::set<std::string> off;
    for (const auto& [variant,refs]:group.members) for (const auto& ref:refs) {
        const auto package=ref.substr(0,ref.rfind('.')), feature=ref.substr(ref.rfind('.')+1);
        const Row* target=nullptr;
        if (inactive) target=&row;
        else if (package=="base") target=&base;
        else for (const auto& candidate:rows)
            if (candidate.selected && candidate.package.id==package) {target=&candidate;break;}
        if (!target || target->package.id!=package || !target->features.contains(feature) ||
            !target->features.at(feature).alternatives.contains(capability)) return false;
        const bool on=variant==mode;
        draft.feature_overrides[{package,target->source}][feature]=on;
        if (!on) off.emplace(ref);
    }
    // Explicit original behaviour differs from a choice the player has not made.
    if (mode.empty()) draft.mode_choices[group.token]="original";
    else draft.mode_choices.erase(group.token);
    if (!inactive) return commit_selection(owner,draft,row,std::move(off),false,false);
    if (snapshot()==draft.snapshot()) return false;
    previous=snapshot();
    feature_overrides.swap(draft.feature_overrides);
    mode_choices.swap(draft.mode_choices);
    automatic_changes=0;
    validate();
    return true;
}
