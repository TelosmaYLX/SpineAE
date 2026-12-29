#pragma once
#include "sae/assets.h"
#include <map>
#include <set>

namespace sae::assets {
struct Page { std::string path; int width = 0, height = 0; std::optional<bool> pma; Sampling sampling; };
struct Atlas {
    fs::path path;
    std::vector<Page> pages;
    std::vector<Region> regions;
};
struct Dependencies {
    std::string folder;
    std::set<std::string> images;
};
std::vector<uint8_t> read(const fs::path& path, size_t limit = 0);
std::string projectVersion(const fs::path&,const std::vector<uint8_t>&);
void readProject(Asset&,const std::string& skeleton);
std::vector<std::string> projectSkeletons(const std::vector<uint8_t>&,std::string& version);
std::string trim(std::string_view v);
std::string lower(std::string s);
Dependencies inspectJson(const std::vector<uint8_t>& bytes);
Atlas parseAtlas(const fs::path&);
Atlas chooseAtlas(const fs::path& file, const Dependencies& deps);
void loadTextures(Asset& asset, Atlas&& atlas, const Dependencies& deps,const AssetLinks&);
std::vector<Texture> decodeBatch(const std::vector<std::pair<fs::path,std::optional<bool>>>& jobs,bool stream=false);
std::shared_ptr<const TextureStream> workingStream(const Texture&,std::shared_ptr<const WorkingSpace>,uint64_t,Alpha);
size_t streamBytes(const Texture&,bool includeRegions);
size_t indexBytes(const Texture&);
void enableWarmup(Asset&);
}
