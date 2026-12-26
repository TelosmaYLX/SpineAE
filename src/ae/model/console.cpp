#include "model/console.h"
#include "model/params.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace sae::ae {
namespace {
std::string fold(std::string s) {
    for (auto& c:s) if (c>='A' && c<='Z') c+=32;
    return s;
}
}
double Arrangement::snap(double time) const {
    return frame>0?origin+std::round((time-origin)/frame)*frame:time;
}
ActionSpan Arrangement::editedSpan(const Switch& clip,ActionSpan next) const {
    const auto& old=clip.range;
    // A property edit carries the displayed length. Keep automatic spans automatic
    // so Reader can derive the next period from both the track and clip rates.
    if (next.rate==old.rate || next.length!=old.length || !next.rate) return next;
    if (clip.natural) next.length=0;
    else if (old.length>0 && old.rate && std::abs(old.rate)!=std::abs(next.rate)) {
        double end=snap(clip.at+old.length*std::abs(old.rate/next.rate));
        if (!std::isfinite(end)) throw std::runtime_error(tr("动画速度过低","Clip speed is too low"));
        next.length=std::max(frame,end-clip.at);
    }
    return next;
}
bool ConsoleState::missingAction(const std::string& name) const {
    return rig && std::none_of(rig->actions.begin(),rig->actions.end(),[&](auto& a){return a.name==name;});
}
bool ConsoleState::bound(const Target& target) const {
    return std::any_of(binding.links.begin(),binding.links.end(),[&](auto& l){return l.target==target;});
}
bool ConsoleState::slotSolo(const std::string& name) const {
    return std::find(binding.soloSlots.begin(),binding.soloSlots.end(),name)!=binding.soloSlots.end();
}
bool ConsoleState::soloActive() const {
    return std::any_of(binding.soloSlots.begin(),binding.soloSlots.end(),[&](auto& name){return !slotHidden(name);});
}
bool ConsoleState::slotHidden(const std::string& name) const {
    auto& list=currentHidden();
    return std::find(list.begin(),list.end(),name)!=list.end();
}
const SlotTextureStatus* ConsoleState::slotTexture(const std::string& name) const {
    for (auto& t:slotTextures) if (t.slotName==name) return &t;
    return nullptr;
}
const Constraint* findConstraint(const Rig& rig,const ConstraintKey& key) {
    auto& [kind,name]=key;
    auto& list=kind==Node::ik?rig.ik:kind==Node::path?rig.path:kind==Node::transform?rig.transform:
               kind==Node::physics?rig.physics:rig.slider;
    for (auto& c:list) if (c.name==name) return &c;
    return nullptr;
}
std::vector<Target> ConsoleState::drivenBones(const std::vector<ConstraintKey>& keys) const {
    std::vector<Target> result;
    if (!rig) return result;
    std::set<int> seen;
    for (auto& key:keys) if (auto* c=findConstraint(*rig,key))
        for (int i:c->bones) if (seen.insert(i).second) result.push_back({rig->bones.at(i).name});
    return result;
}
int driverSlot(const Binding& binding,Node kind,const std::string& name) {
    if (kind==Node::slot) {
        for (auto& d:binding.textureReplaces) if (d.slotName==name) return d.slot;
        return -1;
    }
    if (kind==Node::bone) {
        for (auto& d:binding.boneDrivers) if (d.bone==name) return d.slot;
        return -1;
    }
    if (kind==Node::ik) {
        for (auto& d:binding.ikDrivers) if (d.constraint==name) return d.slot;
        return -1;
    }
    if (!effectConstraint(kind)) return -1;
    auto& list=kind==Node::slider?binding.sliderDrivers:kind==Node::path?binding.pathDrivers:binding.transformDrivers;
    for (auto& d:list) if (d.constraint==name) return d.slot;
    return -1;
}

std::string_view Row::label() const {
    std::string_view name=target.name;
    if (folder() || (parent>=0 && (kind==Node::action || kind==Node::skin))) {
        auto slash=name.rfind('/');
        if (slash!=name.npos) name.remove_prefix(slash+1);
        while (!name.empty() && name.front()==' ') name.remove_prefix(1);
        while (!name.empty() && name.back()==' ') name.remove_suffix(1);
    }
    return name.empty()?std::string_view(target.name):name;
}

bool matchesSlotFilter(const ConsoleState& state,Scope scope,const std::string& name) {
    if (scope==Scope::layeredSlots) return partIndex(state.binding.parts,name)>=0;
    if (scope==Scope::replacedSlots) return state.slotTexture(name)!=nullptr;
    return true;
}

std::vector<Row> rows(const ConsoleState& state,Scope scope,std::string query) {
    std::vector<Row> result;
    if (!state.rig) return result;
    auto& rig=*state.rig;
    bool tree=scope==Scope::bones;
    query=fold(std::move(query));
    auto match=[&](const std::string& s){return query.empty() || fold(s).find(query)!=std::string::npos;};
    auto add=[&](Node kind,Target t,int parent=-1,double duration=0,int rigIndex=-1) {
        if (!tree && !match(t.name) && !match(t.slot)) return;
        if (scope==Scope::linked && !state.bound(t)) return;
        if (scope==Scope::controlled && (kind!=Node::bone || state.boneDriverSlot(t.name)<0)) return;
        result.push_back({kind,std::move(t),parent,duration,rigIndex});
    };
    switch (scope) {
    case Scope::bones:case Scope::points:case Scope::controlled:case Scope::linked:
        if (tree) add(Node::root,{state.binding.file.stem().u8string()});
        if (scope!=Scope::points)
            for (int i=0;i<int(rig.bones.size());++i) {
                auto& b=rig.bones[i];
                add(Node::bone,{b.name},tree?b.parent+1:-1,0,i);
            }
        for (auto& p:rig.points) {
            auto& slot=rig.slots.at(p.slot);
            add(Node::point,{p.name,slot.name},tree?slot.bone+1:-1);
        }
        if (tree && !query.empty()) {
            // Parents precede children. Mark matching paths, then remap the retained rows.
            std::vector<int> index(result.size(),-1);
            for (int i=int(result.size())-1;i>0;--i) {
                auto& r=result[i];
                if (index[i]>=0 || match(r.target.name) || match(r.target.slot))
                    index[i]=index[r.parent]=0;
            }
            int count=0;
            for (int i=0;i<int(result.size());++i) if (index[i]>=0) {
                auto& r=result[i];
                if (r.parent>=0) r.parent=index[r.parent];
                index[i]=count;
                if (i!=count) result[count]=std::move(r);
                ++count;
            }
            result.resize(count);
        }
        break;
    case Scope::constraints:case Scope::boundConstraints: {
        auto group=[&](Node kind,Caption title,const std::vector<Constraint>& items) {
            auto label=tr(title.zh,title.en);
            int parent=int(result.size());
            bool all=match(label);
            for (auto& item:items) if (all || match(item.name)) {
                if (scope==Scope::boundConstraints && state.constraintSlot(kind,item.name)<0) continue;
                if (int(result.size())==parent) result.push_back({kind,{label}});
                result.push_back({kind,{item.name},parent});
            }
        };
        group(Node::ik,parameters[IkGroup-1].label,rig.ik);
        group(Node::path,parameters[PathGroup-1].label,rig.path);
        group(Node::physics,{"物理约束","Physics constraints"},rig.physics);
        group(Node::slider,parameters[SliderGroup-1].label,rig.slider);
        group(Node::transform,parameters[TransformGroup-1].label,rig.transform);
        break;
    }
    case Scope::order:case Scope::layeredSlots:case Scope::replacedSlots:
        // Display the frontmost slot first, like AE's layer stack.
        for (int i=int(rig.slots.size())-1;i>=0;--i) {
            auto& name=rig.slots[i].name;
            if (matchesSlotFilter(state,scope,name)) add(Node::slot,{name},-1,0,i);
        }
        break;
    case Scope::skins:case Scope::actions: {
        std::map<std::string,int> folders;
        auto folderKind=scope==Scope::skins?Node::skinFolder:Node::actionFolder;
        auto leaf=[&](Node kind,const std::string& name,double duration=0) {
            if (!match(name)) return;
            int parent=-1;
            for (auto slash=name.find('/');slash!=name.npos;slash=name.find('/',slash+1)) {
                if (!slash || slash+1==name.size() || name[slash-1]=='/') continue;
                auto [it,created]=folders.try_emplace(name.substr(0,slash),int(result.size()));
                if (created) result.push_back({folderKind,{it->first},parent});
                parent=it->second;
            }
            result.push_back({kind,{name},parent,duration});
        };
        if (scope==Scope::skins) for (auto& name:rig.skins) leaf(Node::skin,name);
        else for (auto& a:rig.actions) leaf(Node::action,a.name,a.duration);
        break;
    }
    case Scope::events: for (auto& name:rig.events) add(Node::event,{name});break;
    }
    return result;
}
}
