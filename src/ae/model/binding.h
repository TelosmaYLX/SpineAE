#pragma once
#include "model/language.h"
#include "sae/engine.h"
#include "sae/geometry.h"
#include "sae/render.h"
#include <string_view>
#include <map>
#include <optional>

namespace sae::ae {
inline constexpr char matchName[]="SpineAE";
inline constexpr char viewMatchName[]="SpineAE View";
inline constexpr auto& effectName=matchName;
inline constexpr char bakeTagPrefix[]="SpineAE bake/";
inline constexpr char shapeTagPrefix[]="SpineAE shape/";
inline constexpr int maxWarmupCycles=10;
struct Target {
    std::string name,slot; // Empty slot denotes a bone.
    bool operator==(const Target& rhs) const { return name==rhs.name && slot==rhs.slot; }
};
struct ShapeLink {
    Target target;
    int layer=0,master=0;
};
struct Link {
    Target target;
    int layer=0;
    bool rotate=true,scale=false,threeD=false;
    uint64_t baked=0;
    int master=0;
};
// The master owns the AE layer IDs. Dynamic cuts precede isolated slot groups.
// Position in this list selects a depth band; names never identify an AE layer.
struct Part {
    std::vector<std::string> slots;
    bool fixed=false;
    int layer=0;
    std::string name;
    std::string layerName(const fs::path& file) const {
        if (!name.empty()) return name;
        auto title=file.stem().u8string()+"_"+slots.at(0);
        if (slots.size()>1) title+=" +"+std::to_string(slots.size()-1);
        return title;
    }
    bool operator==(const Part& other) const {
        return slots==other.slots && fixed==other.fixed && layer==other.layer && name==other.name;
    }
};
using Parts=std::vector<Part>;
void validateParts(const Parts&);
int partIndex(const Parts&,const std::string& slot);
struct IkDriver {
    std::string constraint;
    int layer=0;
    int slot=0;
    // Bind-time skeleton-space target position, used as the zero point in additive mode.
    float refX=0,refY=0;
    bool operator==(const IkDriver& other) const {
        return constraint==other.constraint && layer==other.layer && slot==other.slot &&
               refX==other.refX && refY==other.refY;
    }
};
struct SlotDriver {
    std::string constraint;
    int slot=0;
    // Limit an automatically baked path to the source frames it represents.
    int bakedMask=0;
    std::vector<std::pair<double,double>> maskRanges;
    bool operator==(const SlotDriver& other) const {
        return constraint==other.constraint && slot==other.slot && bakedMask==other.bakedMask && maskRanges==other.maskRanges;
    }
};
struct BoneDriver {
    std::string bone;
    int layer=0;
    int slot=0;
    // Bind-time skeleton-space pose, used as the zero point in additive mode.
    float refX=0,refY=0,refA=1,refB=0,refC=0,refD=1;
    bool operator==(const BoneDriver& other) const {
        return bone==other.bone && layer==other.layer && slot==other.slot &&
               refX==other.refX && refY==other.refY &&
               refA==other.refA && refB==other.refB && refC==other.refC && refD==other.refD;
    }
};
struct SlotReplace {
    std::string slotName;
    int layer=0;
    int slot=0;
    bool operator==(const SlotReplace& other) const {
        return slotName==other.slotName && layer==other.layer && slot==other.slot;
    }
};
struct Binding {
    fs::path file;
    std::string media;
    std::string skeleton; // Selected skeleton in a multi-skeleton project.
    std::string refRegion; // Non-empty for a static attachment reference layer inside a replacement precomp.
    std::vector<std::string> actions,skins;
    std::vector<std::vector<std::string>> skinSets;
    std::vector<std::string> soloSlots;
    std::vector<std::string> hiddenSlots;
    std::vector<std::vector<std::string>> hiddenSets;
    std::vector<IkDriver> ikDrivers;
    std::vector<SlotDriver> sliderDrivers,pathDrivers,transformDrivers;
    std::vector<BoneDriver> boneDrivers;
    std::vector<SlotReplace> textureReplaces;
    std::map<std::string,double> durations;
    static constexpr size_t trackCount=std::tuple_size_v<decltype(Playback::tracks)>;
    std::array<std::map<double,double>,trackCount> transitions;
    std::array<std::map<double,ActionSpan>,trackCount> ranges;
    ActionSpan range(size_t track,double at) const;
    void range(size_t track,double at,ActionSpan value);
    std::array<bool,trackCount> keyedStart{};
    double transition(size_t track,double at) const;
    void transition(size_t track,double at,double duration);
    std::vector<Link> links;
    std::vector<ShapeLink> shapes;
    Bounds reference;
    uint64_t generation=0,markerRevision=0;
    Parts parts;
    int splitMaster=0; // Layer that created these parts. Older projects only stored child IDs.
    int owner=0;      // parent layer for a slice
    size_t output=0;  // 0 = master, 1..parts.size() = child
    bool continuousPhysics=true;
    // Schema 5 stored seconds on the stream, optionally overridden by a cycle count.
    std::optional<int> legacyWarmupCycles;
    int warmupCount(double streamValue) const;
    bool hasDrivers() const {
        return !ikDrivers.empty() || !boneDrivers.empty() || !sliderDrivers.empty() ||
               !pathDrivers.empty() || !transformDrivers.empty();
    }
    int id(std::string_view name) const;
    const std::string& action(int id) const;
    int skinId(const std::vector<std::string>& names);
    const std::vector<std::string>& skinSet(int id) const;
    int hiddenId(std::vector<std::string> names);
    const std::vector<std::string>& hiddenSet(int id) const;
    void locate(const fs::path& path);
    void attach(Source& source,bool replace);
    std::string encode() const;
    static Binding decode(std::string_view data);
};
int slotIndex(const Rig& rig,const std::string& name);
int findTarget(const Rig&,const Target&);
int targetIndex(const Rig& rig,const Target& target);
std::string encodeBakeTag(const Link&);
std::optional<Link> decodeBakeTag(std::string_view);
std::string encodeShapeTag(const ShapeLink&);
std::optional<ShapeLink> decodeShapeTag(std::string_view);
}
