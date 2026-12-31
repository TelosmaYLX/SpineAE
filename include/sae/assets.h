#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace sae {
namespace fs = std::filesystem;
enum class Version {
#define SAE_LINE(id, line) v##id = id,
#include "sae/versions.inc"
#undef SAE_LINE
};
enum class Alpha { automatic, premultiplied, straight };
struct Header {
    Version version;
    std::string tag;
    bool binary;
    std::string line() const { return tag.substr(0,3); }
};
// Filter bits are shared with the device sampler via PageView.
struct Sampling {
    unsigned repeat=0; // bit 0: U, bit 1: V
    bool minNearest=false,magNearest=false,mipNearest=false,mip=true;
    float scale=1;
};
struct TextureStream;
struct TextureWarmup;
struct WorkingSpace;
struct Texture {
    fs::path path;
    int width = 0, height = 0;
    bool pma = false;
    std::vector<uint8_t> rgba;
    std::string key;
    Sampling sampling;
    int channelBytes=1; // 1 = UNORM8, 2 = UNORM16, 4 = float
    std::vector<uint8_t> icc;
    std::shared_ptr<const TextureStream> stream;
    unsigned blockShift=0; // Packed texels, preceded by a block-to-texel index. Zero means dense.
    size_t baseBytes() const { return size_t(width)*height*4*channelBytes; }
    bool available() const { return stream || !rgba.empty(); }
    bool sharesPixels(const std::weak_ptr<const TextureStream>&) const;
    std::shared_ptr<const Texture> region(int x,int y,int w,int h) const;
};
struct Region {
    std::string name;
    int page = 0;
    int x = 0, y = 0, width = 0, height = 0;
    int originalWidth = 0, originalHeight = 0, offsetX = 0, offsetY = 0;
    int degrees = 0, index=-1;
    uint32_t mip=0; // First reduced level in texels, zero if unavailable.
};
struct Asset {
    Header header{};
    fs::path path, atlas;
    std::string skeleton; // Persistent project selection, empty for unqualified sources.
    std::string projectVersion; // Saved editor version, independent of the runtime data in bytes.
    std::vector<uint8_t> bytes;
    std::vector<Texture> textures;
    std::vector<Region> regions;
    std::vector<std::string> missing;
    uint64_t revision=0,generation=0;
    uint64_t fileRevision() const;
    // An explicit reload can replace pixels without changing size or mtime.
    // Keep the file fingerprint independent for subsequent disk checks.
    uint64_t textureRevision() const { return revision^(generation*0x9e3779b97f4a7c15ull); }
    size_t memory(bool includeRegions=true) const;
    void shareRegionCache(size_t sources) const;
    bool reuseAtlas(const Asset&);
    std::shared_ptr<TextureWarmup> warmup;
    void warmTextures(const WorkingSpace&,Alpha) const;
};
struct MissingSkeletonVersion : std::runtime_error {
    using std::runtime_error::runtime_error;
};
Header identify(const uint8_t* bytes, size_t size);
std::vector<fs::path> discover(const fs::path& folder);
// Spine page/attachment names remain stable when a host moves or renames files.
struct AssetLinks {
    fs::path atlas;
    std::map<std::string,fs::path> images;
    std::string skeleton;
    bool operator==(const AssetLinks& rhs) const {
        return atlas==rhs.atlas && images==rhs.images && skeleton==rhs.skeleton;
    }
};
bool isSpineData(const fs::path& file);
// Paths stored in Spine documents are UTF-8 and may use Windows separators.
fs::path spinePath(std::string name);
std::string extension(const fs::path& path);
// In project order. Exported skeleton files have no project selection.
std::vector<std::string> projectSkeletons(const fs::path& file);
struct WorkingSpace {
    std::vector<uint8_t> icc;
    std::string ocio,config,configText;
    uint64_t configStamp=0;
    bool linear=false;
    uint64_t revision() const;
};
void buildMipmaps(Asset&);
Asset workingTextures(const Asset&,const WorkingSpace&,Alpha,uint64_t revision);
Asset loadAsset(const fs::path& file,const AssetLinks& links={});
uint64_t fileStamp(const fs::path& file);
Texture decode(const fs::path& path, std::optional<bool> declared);
void writePng(const fs::path& path, int width, int height, const uint8_t* rgba);
}
