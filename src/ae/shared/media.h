#pragma once
#include "shared/host.h"

namespace sae::ae {
using FootageSuite=Suite<AEGP_FootageSuite5>;
fs::path footagePath(SPBasicSuite*,const FootageSuite&,AEGP_ItemH);
int compareFootagePaths(const fs::path&,const fs::path&);
inline constexpr char mediaPrefix[]="SpineAE/";
inline constexpr char solidTag[]="SpineAE solid";
inline constexpr std::string_view skeletonName="Skeleton",atlasName="Atlas",imagePrefix="Image: ";
struct Media {
    fs::path file;
    AssetLinks links;
    bool operator==(const Media& other) const {return file==other.file && links==other.links;}
};
std::string mediaTag(SPBasicSuite*,const Suite<AEGP_ItemSuite9>&,AEGP_ItemH);
bool refreshColor(SPBasicSuite*,AEGP_PluginID,AEGP_CompH);
std::shared_ptr<const WorkingSpace> workingSpace();
void publishMedia(const std::string& tag,Media media);
enum class MediaScan { idle, sequence, force };
void refreshMedia(SPBasicSuite*,AEGP_PluginID,MediaScan scan=MediaScan::idle);
std::optional<Media> projectMedia(const std::string& tag);
std::optional<Media> resolveMedia(const Binding&);
std::shared_ptr<Source> boundSource(const Binding&,bool reload=false);
std::shared_ptr<Source> frameSource(const Binding&,double time);
}
