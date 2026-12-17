// Included by manager.cpp. An inactive source owns its own preferences even
// when another package with the same ID is active.
namespace {
void index_groups(Model& model,const std::vector<Row*>& all) {
    std::vector<std::pair<Row*,std::string>> inactive;
    for (auto* row:all) for (auto& [id,f]:row->features) {
        const auto key=row->package.id+"."+id;
        for (const auto& member:f.includes) {
            auto* target=group_owner(model,*row,member);
            const auto leaf=member.substr(member.rfind('.')+1);
            if (target && target->features.contains(leaf))
                target->features.at(leaf).parents.push_back(key);
        }
        if (!row->selected && f.requested) inactive.emplace_back(row,id);
    }
    // Show inherited selections for disabled mods without putting them in the plan.
    while (!inactive.empty()) {
        auto [row,id]=inactive.back();
        inactive.pop_back();
        for (const auto& ref:row->features.at(id).includes) {
            if (group_owner(model,*row,ref)!=row) continue;
            const auto child=row->features.find(ref.substr(ref.rfind('.')+1));
            if (child==row->features.end() || child->second.requested || child->second.bundled) continue;
            child->second.bundled=true;
            inactive.emplace_back(row,child->first);
        }
    }
}

std::set<std::string> descendants(const Model& model,const Row& row,std::string_view id) {
    std::set<std::string> seen;
    const auto root=row.package.id+"."+std::string(id);
    std::vector<std::string> queue{root};
    while (!queue.empty()) {
        const auto key=queue.back();
        queue.pop_back();
        if (!seen.insert(key).second) continue;
        const auto* target=group_owner(model,row,key);
        if (!target) continue;
        const auto child=target->features.find(key.substr(key.rfind('.')+1));
        if (child==target->features.end()) continue;
        const auto& includes=child->second.includes;
        queue.insert(queue.end(),includes.begin(),includes.end());
    }
    seen.erase(root);
    return seen;
}

// Turning off a member breaks its parent contract. Materialize the other
// branches before removing the parent, including indirect and shared children.
void split_groups(const Model& model,Model& draft,const Row& origin,std::set<std::string>& off) {
    std::vector<std::string> queue(off.begin(),off.end());
    std::set<std::string> keep;
    for (std::size_t i=0;i<queue.size();++i) {
        const auto* target=group_owner(model,origin,queue[i]);
        if (!target) continue;
        const auto child=target->features.find(queue[i].substr(queue[i].rfind('.')+1));
        if (child==target->features.end()) continue;
        for (const auto& key:child->second.parents) {
            const auto* owner=group_owner(model,origin,key);
            if (!owner) continue;
            const auto id=key.substr(key.rfind('.')+1);
            const auto& parent=owner->features.at(id);
            if (!parent.requested && !parent.bundled) continue;
            if (off.insert(key).second) queue.push_back(key);
            draft.feature_overrides[{owner->package.id,owner->source}][id]=false;
            keep.insert(parent.includes.begin(),parent.includes.end());
        }
    }
    for (const auto& key:keep) if (!off.contains(key)) {
        const auto* owner=group_owner(model,origin,key);
        if (!owner) continue;
        const auto id=key.substr(key.rfind('.')+1);
        const auto f=owner->features.find(id);
        if (f!=owner->features.end() && f->second.bundled)
            draft.feature_overrides[{owner->package.id,owner->source}][id]=true;
    }
}
}

std::pair<std::size_t,std::size_t> Model::group_counts(const Row& row,std::string_view id) const {
    const auto members=descendants(*this,row,id);
    std::size_t active=0;
    for (const auto& key:members) {
        const auto* owner=group_owner(*this,row,key);
        if (!owner) continue;
        const auto f=owner->features.find(key.substr(key.rfind('.')+1));
        if (f==owner->features.end()) continue;
        if (owner->selected?f->second.effective:(f->second.requested || f->second.bundled)) ++active;
    }
    return {active,members.size()};
}

bool Model::group_edit(HWND owner,const Row& row,std::string_view id,bool on) {
    const auto target=row.features.find(id);
    if (target==row.features.end() || target->second.includes.empty()) return false;
    return confirm_edit(owner,row,{{target->first,on}},false);
}
