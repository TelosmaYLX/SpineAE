#pragma once
#include "model/picker.h"
#include <set>
#include <string_view>

namespace sae::ae {
struct Inherit { bool rotate=true,scale=false,threeD=false; };
enum class Command {
    importFile, reload, replace, relink, clear, report, events, clearMarkers, split, guide, syncGuides, syncMasks, create, refresh, bakeShapes, bakeMasks, insert,
    skins, skinKey, clearSkinKeys, slotVisibility, soloSlot, slotVisKey, clearSlotVisKeys,
    bindConstraints, unbindConstraints, selectControl, revealDriver, bindBone, unbindBone, selectBoneControl, selectMaster, show,
    checkFiles, relinkFiles, collectFiles, continuousPhysics, warmupCycles, append, seek, preview, drop, moveSwitch, removeSwitch, addTrack, closeTrack, enableTrack,
    transition, trim, trimIn, replaceClip, historyUndo, historyRedo, editBone, pickGuide, selectBaked, arrangeAudio,
    syncTextures, replaceSlotTexture, restoreSlotTexture, resetSlotTextureTransform, selectTextureLayer, openTextureComp, selectSplitLayer
};
struct LayerChoice {
    int id=0;
    int layerNumber=0;
    std::wstring name;
    bool precomp=false;
    int width=0,height=0;
    bool visible=true;
};
struct SlotTextureInfo {
    std::string slotName;
    int origWidth=0,origHeight=0;
    std::string regionName;
    bool hasReplacement=false;
    int currentLayer=0;
    int currentMode=SA_INHERIT;
    std::vector<LayerChoice> candidates;
};
struct SlotTextureStatus {
    std::string slotName;
    int slot=0,layer=0,layerNumber=0;
    std::wstring layerName;
    bool precomp=false;
    bool operator==(const SlotTextureStatus& o) const {
        return slotName==o.slotName && slot==o.slot && layer==o.layer &&
               layerNumber==o.layerNumber && layerName==o.layerName && precomp==o.precomp;
    }
};
struct LaneChange {
    size_t track;
    std::vector<Switch> before,after;
    bool fresh=false;
};
using ClipSet=std::set<std::pair<size_t,int>>;
struct ClipEdit {
    std::vector<LaneChange> changes;
    int selected=-1;
    std::string error;
    ClipSet selection;
    const LaneChange* lane(size_t track) const {
        for (auto& c:changes) if (c.track==track) return &c;
        return nullptr;
    }
};
struct LayerEdit { Parts before,after; };
enum class Node { root, bone, point, ik, path, physics, slider, transform, slot, skin, event, action, skinFolder, actionFolder };
inline bool effectConstraint(Node kind) {
    return kind==Node::slider || kind==Node::transform || kind==Node::path;
}
using ConstraintKey=std::pair<Node,std::string>;
int driverSlot(const Binding&,Node,const std::string& name);
const Constraint* findConstraint(const Rig&,const ConstraintKey&);
struct Request {
    Command command;
    int layer=0;
    std::vector<Target> targets;
    Inherit inherit;
    std::vector<std::string> names;
    double at=0,from=0;
    size_t track=0;
    double mix=-1;
    int passes=0;
    ActionSpan range;
    int destination=-1,reorder=-1;
    bool copy=false;
    std::shared_ptr<const ClipEdit> edit;
    ClipSet group;
    std::shared_ptr<const LayerEdit> layers;
    int frameStep=0; // Relative AE time, independent of the folded sequence clock.
    SaBoneMode boneMode=SA_BONE_ADDITIVE;
    std::shared_ptr<const BonePreview> boneEdit;
    std::vector<ConstraintKey> constraints;
    int compId=0;
    fs::path importPath;
    size_t targetTrack() const { return destination<0?track:size_t(destination); }
};
struct Arrangement {
    std::vector<Switch> clips;
    double start=0,end=0,now=0,origin=0,frame=0;
    std::string action;
    double rate=100;
    bool enabled=true,loop=true,keyedStart=false;
    bool uniform=false;
    double snap(double time) const;
    ActionSpan editedSpan(const Switch& clip,ActionSpan next) const;
    bool contains(double time) const { return time>=start && time<end; }
    void setTime(double time) {
        now=time;
        int index=current();
        if (index>=0) action=clips[index].name;
        else action.clear();
    }
    int current() const {
        for (int i=int(clips.size())-1;i>=0;--i)
            if (clips[i].at<=now+1e-8) return clips[i].ended(now)?-1:i;
        return -1;
    }
    bool operator==(const Arrangement& b) const {
        return start==b.start && end==b.end && now==b.now && origin==b.origin && frame==b.frame && clips==b.clips &&
            action==b.action && rate==b.rate && enabled==b.enabled && loop==b.loop && keyedStart==b.keyedStart && uniform==b.uniform;
    }
};
using Lanes=std::array<Arrangement,Binding::trackCount>;
ClipEdit planEdit(const Lanes&,const Request&);
struct ConsoleState {
    unsigned guides=0;
    int layer=0,compId=0;
    std::wstring layerName;
    Binding binding;
    std::shared_ptr<const Rig> rig;
    std::string version,error;
    Lanes lanes;
    double period=0;
    bool dirty=false,eventsDirty=false,retained=false;
    uint64_t revision=0;
    int skinId=0;
    std::vector<std::string> activeHidden;
    std::vector<SlotTextureStatus> slotTextures;
    bool skinKeyed=false,visKeyed=false;
    const std::vector<std::string>& currentSkins() const {
        return skinKeyed || skinId>0?binding.skinSet(skinId):binding.skins;
    }
    const std::vector<std::string>& currentHidden() const { return visKeyed?activeHidden:binding.hiddenSlots; }
    bool slotHidden(const std::string& name) const;
    bool slotSolo(const std::string& name) const;
    bool soloActive() const;
    const SlotTextureStatus* slotTexture(const std::string& name) const;
    std::vector<Target> drivenBones(const std::vector<ConstraintKey>&) const;
    int constraintSlot(Node kind,const std::string& name) const { return driverSlot(binding,kind,name); }
    int boneDriverSlot(const std::string& name) const { return driverSlot(binding,Node::bone,name); }
    bool bound(const Target&) const;
    bool missingAction(const std::string& name) const;
};
enum class Scope { bones, constraints, boundConstraints, order, layeredSlots, replacedSlots, skins, events, actions, points, controlled, linked };
bool matchesSlotFilter(const ConsoleState&,Scope,const std::string& name);

struct Row {
    Node kind;
    Target target;
    int parent=-1;
    double duration=0;
    int rigIndex=-1;
    bool folder() const { return kind==Node::skinFolder || kind==Node::actionFolder; }
    std::string_view label() const;
    bool pin() const { return kind==Node::bone || kind==Node::point; }
};
std::vector<Row> rows(const ConsoleState&,Scope scope=Scope::bones,std::string query={});
}
