#pragma once
#include "project/session.h"
#include "shared/media.h"
#include "model/update.h"

namespace sae::ae::project {
int manageFiles(const Session&,Command,const fs::path&,const std::function<bool(const std::wstring&,bool)>&,
                std::optional<bool> importToAE=std::nullopt);
std::wstring assetTitle(const Binding&);
void bindMedia(Instance&,Binding&,const Asset&);
void detachMedia(Instance&);
void replaceSource(Instance&,AEGP_ItemH);
int importAsset(const Comp&,const fs::path& file,std::vector<std::string>* missing=nullptr,
                std::optional<bool> importToAE=std::nullopt,const std::vector<std::string>& skeletons={""});
using Review=std::function<bool(AssetUpdate&)>;
bool reload(Instance&,const Review& review={});
using ChooseMode=std::function<ReplaceMode(const fs::path&,const fs::path&)>;
bool replaceFile(Instance&,const fs::path& file,const ChooseMode&,const Review& review={},
                 std::optional<bool> importToAE=std::nullopt,const std::string& skeleton={});
void clearFile(Instance&);
void insertAction(Instance&,const std::string& name,size_t track=0);
bool unusedOverlay(Instance&,size_t track);
Arrangement arrangement(Instance&,const Comp&,std::vector<Switch> clips);
void arrange(Instance&,const Request&);
void toggleContinuousPhysics(Instance&);
void setWarmupCycles(Instance&,int count);
void setEmptyTrack(Instance&,size_t track,bool open);
void toggleTrack(Instance&,size_t track);
void setSkins(Instance&,const std::vector<std::string>& names,bool key=false);
void clearSkinKeys(Instance&);
void toggleSoloSlots(Instance&,std::vector<std::string> names);
void setSlotVisibility(Instance&,std::vector<std::string> hidden,bool key=false);
void clearSlotVisKeys(Instance&);
void setControlLayer(Instance&,Param,int layer);
void resetConstraint(Instance&,Node,size_t slot);
size_t changeConstraints(Instance&,const std::vector<ConstraintKey>&,bool bind,SaBoneMode mode=SA_BONE_ADDITIVE,BakeOptions={});
void revealDriver(Instance&,const ConstraintKey&);
void selectControls(Instance&,const std::vector<std::string>& constraints);
size_t bindBones(Instance&,const std::vector<std::string>& bones,SaBoneMode mode=SA_BONE_ADDITIVE);
size_t unbindBones(Instance&,const std::vector<std::string>& bones);
void editBone(Instance&,const std::string& name,const BoneEdit&,bool checkOnly=false);
void selectBoneControls(Instance&,const std::vector<std::string>& bones);
std::shared_ptr<Source> sourceFor(const Session&,const Binding&);
void neutral(const Session&,AEGP_LayerH,bool threeD);
bool attached(const Comp&,const Link&);
bool dirty(Instance&,const Binding&,const Timeline&);
using WritePins=std::function<int(Binding&)>;
WritePins prepareBake(Instance&,const Binding&,Source&,Playback,std::vector<Link> jobs,bool refresh,BakeOptions);
void selectBaked(Instance&,const std::vector<Target>&);
int bake(Instance&,const std::vector<Target>& selected,Inherit,bool refresh=false,BakeOptions={});
struct BakeGrid {
    BakeOptions options;
    A_Time start{},duration{},end{};
    std::vector<A_Time> times;
    std::vector<double> local;
    BakeGrid(Instance&,const Comp&,BakeOptions);
    void fit(const Session&,AEGP_LayerH,bool partial) const;
    A_long clear(const Session&,const Stream&,bool partial) const;
};
struct PathBind {
    size_t driver;
    int targetSlot;
};
using WritePathMasks=std::function<void(Binding&)>;
WritePathMasks preparePathMasks(Instance&,const Comp&,const Binding&,Source&,std::vector<PathBind>,BakeOptions);
int bakeShapes(Instance&,const std::vector<std::string>& slots,BakeOptions);
int bakeMasks(Instance&,const std::vector<std::string>& slots,BakeOptions);
struct MarkerResult { int written=0,skipped=0,removed=0; };
uint64_t markerRevision(Instance&,const Timeline&);
uint64_t readMarkerRevision(const Session&,AEGP_LayerH,uint64_t legacyRevision=0);
std::pair<double,double> eventRange(Instance&);
std::map<fs::path,A_long> importSounds(const Session&,const fs::path&,const std::set<fs::path>&);
int arrangeAudio(Instance&,const std::vector<std::string>& names={});
MarkerResult writeMarkers(Instance&,const std::vector<std::string>& names={});
int clearEventMarkers(Instance&);
int clearMarkers(Instance&,const std::vector<std::string>& names={});
void split(Instance&,Parts parts);
void selectSplitLayer(Instance&,const std::string& slotName);
void toggleGuide(Instance&);
unsigned viewFlags(Instance&);
void bindWorld(Instance&);
std::string worldAxis(const std::string& layer,int x,int y);
void setExpression(Instance&,Param,const std::string&);
void clearExpression(Instance&,Param);
void syncMasks(Instance&);
void syncTextures(Instance&);
void linkTextureLayer(Instance& master,Instance& child,Param,bool active);
void linkTextureMode(Instance& master,Instance& child,Param,bool active);
std::vector<SlotTextureStatus> readSlotTextures(Instance&,const Binding&);
SlotTextureInfo inspectSlotTexture(Instance&,const std::string& slotName);
void bindSlotTexture(Instance&,const std::string& slotName,int targetLayerId,int textureMode,bool hideTarget);
int bindSlotTextureFile(Instance&,const std::string& slotName,const fs::path& file,int textureMode,bool hideTarget);
int createReplacementComp(Instance&,const std::string& slotName,int width,int height,const std::string& regionName,
                          bool includeReference,int textureMode,bool openComp);
size_t unbindSlotTextures(Instance&,const std::vector<std::string>& slotNames);
void resetSlotTextureTransform(Instance&,const std::string& slotName);
void selectTextureLayer(Instance&,const std::string& slotName);
void openTextureComp(Instance&,const std::string& slotName);
void resetTextureSlot(Instance&,size_t slot);
void syncViews(Instance&,const Binding&);
void removeViews(Instance&,const Binding&);
void selectMaster(Instance&);
}
