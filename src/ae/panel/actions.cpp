#include "panel/view.h"
#include "panel/dialog.h"
#include "panel/update.h"
#include "shared/text.h"
#include <algorithm>
#include <iterator>

namespace sae::ae::panel {
void View::send(Command cmd,std::vector<std::string> names) {
    // Selecting a control must not also refocus the master effect on the next idle.
    if (cmd==Command::selectBoneControl || cmd==Command::selectControl) focusRequested=false;
    submit({cmd,state.layer,selected,inherit,std::move(names),0,0,activeTrack});
}
bool View::constraintPicked(const Row& row) const {
    return constraintPage() && row.parent>=0 &&
        std::find(constraints.begin(),constraints.end(),ConstraintKey{row.kind,row.target.name})!=constraints.end();
}
void View::selectIKControls() {
    if (ikControls.empty()) return;
    send(Command::selectControl,ikControls);
}
void View::requestConstraints(bool bind,SaBoneMode mode) {
    Request request{bind?Command::bindConstraints:Command::unbindConstraints,state.layer};
    request.constraints=bind?toBind:toUnbind;
    request.boneMode=mode;
    if (request.constraints.empty()) return;
    if (bind && std::any_of(toBind.begin(),toBind.end(),[](auto& k){return k.first==Node::ik;}))
        focusRequested=false;
    submit(std::move(request));
}
void View::requestBoneControls(SaBoneMode mode) {
    Request req{Command::bindBone,state.layer};
    req.names=uncontrolledBones;
    req.boneMode=mode;
    submit(std::move(req));
}
void View::appendActions() {
    if (actions.empty() || (!currentLane().enabled && !currentLane().clips.empty())) return;
    group.clear();selectedClip=-2;
    send(Command::append,actions);
}
bool View::canReplace(size_t track,int index) const {
    auto& lane=state.lanes[track];
    return index>=0 && index<int(lane.clips.size()) && lane.contains(lane.clips[index].at) &&
           actions.size()==1 && actions.front()!=lane.clips[index].name;
}
int View::selectedControl() const {
    if (!bonePage() || selected.size()!=1 || !selected.front().slot.empty()) return 0;
    for (auto& d:state.binding.boneDrivers) if (d.bone==selected.front().name) return d.layer;
    return 0;
}
std::shared_ptr<const BonePreview> View::previewBone(const BoneEdit& change) {
    if (selected.size()!=1 || !selected.front().slot.empty()) return {};
    return BonePreview::begin(state.binding,state.layer,selected.front().name,change);
}
void View::editBone(const BoneEdit& change) {
    if (selected.size()!=1 || !selected.front().slot.empty()) return;
    Request request{Command::editBone,state.layer,selected};
    request.boneEdit=previewBone(change);
    if (!request.boneEdit) return;
    submit(std::move(request));
}
void View::revealDriver(const Row& row) {
    focusRequested=false;
    Request request{Command::revealDriver,state.layer};
    request.constraints.emplace_back(row.kind,row.target.name);
    submit(std::move(request));
}
bool View::available(const Parts& parts,const std::vector<std::string>& names,bool fixed) {
    auto freeSlot=[&](const auto& name){return partIndex(parts,name)<0;};
    if (fixed) return !names.empty() && std::all_of(names.begin(),names.end(),freeSlot);
    return std::any_of(names.begin(),names.end(),freeSlot);
}
void View::addParts(bool fixed) {
    const auto& parts=state.binding.parts;
    if (!available(parts,slots,fixed)) return;
    auto next=parts;
    if (fixed) next.push_back({slots,true});
    else {
        auto at=std::find_if(next.begin(),next.end(),[](auto& p){return p.fixed;});
        Parts additions;
        for (auto& slot:slots)
            if (partIndex(parts,slot)<0) additions.push_back({{slot}});
        next.insert(at,std::make_move_iterator(additions.begin()),std::make_move_iterator(additions.end()));
    }
    editParts(std::move(next));
}
void View::renamePart(int i) {
    if (i<0 || i>=int(state.binding.parts.size())) return;
    auto next=state.binding.parts;
    auto& part=next[i];
    auto name=wide(part.layerName(state.binding.file));
    if (editLayerName(window(),name)) {
        part.name=utf8(name);
        editParts(std::move(next));
    }
}
void View::removeParts(const std::vector<std::string>& names) {
    auto next=state.binding.parts;
    for (auto& part:next) {
        auto& members=part.slots;
        members.erase(std::remove_if(members.begin(),members.end(),[&](auto& member){
            return std::find(names.begin(),names.end(),member)!=names.end();
        }),members.end());
    }
    next.erase(std::remove_if(next.begin(),next.end(),[](auto& p){return p.slots.empty();}),next.end());
    editParts(std::move(next));
}

void View::toggleSlots(const std::vector<std::string>& names) {
    if (names.empty()) return;
    auto next=state.currentHidden();
    bool anyVisible=std::any_of(names.begin(),names.end(),[&](auto& s){
        return std::find(next.begin(),next.end(),s)==next.end();
    });
    for (auto& name:names) {
        auto it=std::find(next.begin(),next.end(),name);
        if (anyVisible && it==next.end()) next.push_back(name);
        else if (!anyVisible && it!=next.end()) next.erase(it);
    }
    send(Command::slotVisibility,std::move(next));
}

bool View::listsTarget(const Target& target) const {
    return std::any_of(data.begin(),data.end(),[&](const Row& row){return row.pin() && row.target==target;});
}
bool View::flattenRows() {
    visible.clear();
    std::vector<std::vector<int>> children(data.size()+1);
    for (size_t i=0;i<data.size();++i) children.at(data[i].parent+1).push_back(int(i));
    bool branches=false;
    auto walk=[&](auto& self,int parent,int depth)->void {
        for (int i:children[parent+1]) {
            auto& row=data[i];
            int branch=int(children[i+1].size());
            branches|=branch!=0;
            visible.push_back({i,depth,branch});
            if (branch && !folds().count({row.kind,row.target.name})) self(self,i,depth+1);
        }
    };
    walk(walk,-1,0);
    return branches;
}
void View::driverChoices() {
    uncontrolledBones.clear();
    controlledBones.clear();
    for (auto& target:selected) {
        if (!target.slot.empty()) continue;
        auto& names=state.boneDriverSlot(target.name)<0?uncontrolledBones:controlledBones;
        names.push_back(target.name);
    }
}
void View::bindingChoices() {
    toBind.clear();toUnbind.clear();ikControls.clear();
    for (auto& key:constraints) {
        auto& [kind,name]=key;
        if (kind!=Node::ik && !effectConstraint(kind)) continue;
        bool bound=state.constraintSlot(kind,name)>=0;
        (bound?toUnbind:toBind).push_back(key);
        if (bound && kind==Node::ik) ikControls.push_back(name);
    }
}
std::wstring textureLayerLabel(int number,const std::wstring& name) {
    return std::to_wstring(number)+L". "+name;
}
std::wstring updateTarget(const Target& t) {
    return wide(t.slot.empty()?t.name:t.slot+" / "+t.name);
}
const wchar_t* updateType(Change kind) {
    const wchar_t* types[]={tr(L"缺失动画",L"Animation"),tr(L"时长变化",L"Duration"),tr(L"缺失骨骼",L"Bone"),tr(L"缺失点附件",L"Point"),tr(L"缺失皮肤",L"Skin"),tr(L"分层插槽",L"Split slot"),tr(L"固定插槽",L"Fixed slot"),tr(L"缺失 IK",L"IK"),tr(L"缺失滑块",L"Slider"),tr(L"缺失路径约束",L"Path"),tr(L"缺失变换约束",L"Transform"),tr(L"贴图替换",L"Texture slot")};
    return types[int(kind)];
}
const wchar_t* updateDefault(Change kind) {
    return kind==Change::fixed?tr(L"请选择固定插槽",L"Select a fixed slot"):kind==Change::split?tr(L"请选择分层插槽",L"Select a split slot"):kind==Change::action?tr(L"保留占位",L"Keep placeholder"):
                      kind==Change::texture?labels::restoreTexture():
                      kind==Change::ik || kind==Change::slider || kind==Change::path || kind==Change::transform?labels::unbindConstraint():
                      kind==Change::skin?tr(L"保留名称，暂不使用",L"Keep name and skip"):tr(L"保留原空对象和关键帧",L"Keep null and keyframes");
}
}
