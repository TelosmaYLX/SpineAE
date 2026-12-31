#include "sae/language.h"
#include "internal.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace sae::assets {
static std::array<int,4> numbers(std::string_view line, int count) {
    std::array<int,4> out{};
    for (int i=0; i<count; ++i) {
        auto pos = line.find(',');
        auto token = trim(line.substr(0, pos));
        auto end = token.data()+token.size();
        auto value = std::from_chars(token.data(), end, out[i]);
        if (value.ec != std::errc() || value.ptr != end || (pos == line.npos && i+1<count))
            throw std::runtime_error(sae::tr("图集坐标无效","Invalid atlas coordinates"));
        line.remove_prefix(pos == line.npos ? line.size() : pos + 1);
    }
    return out;
}

Atlas parseAtlas(const fs::path& path) {
    auto bytes = read(path);
    std::string text(bytes.begin(),bytes.end());
    if (text.compare(0,3,"\xef\xbb\xbf")==0) text.erase(0,3);
    std::istringstream stream(text);
    Atlas result;
    result.path = path;
    Page* page = nullptr;
    Region* region = nullptr;
    for (std::string line; std::getline(stream,line); ) {
        if (!line.empty() && line.back()=='\r') line.pop_back();
        auto original = line;
        line = trim(line);
        if (line.empty()) { page=nullptr; region=nullptr; continue; }
        auto colon = line.find(':');
        if (!page) {
            if (colon != line.npos) continue;
            page = &result.pages.emplace_back();
            page->path = line;
        } else if (colon == line.npos) {
            region = &result.regions.emplace_back();
            // Whitespace can be part of a Spine attachment key, including a trailing space.
            region->name = original;
            region->page = int(result.pages.size())-1;
        } else {
            auto k = trim(line.substr(0,colon));
            auto v = trim(line.substr(colon+1));
            if (!region) {
                if (k=="size") {
                    auto n=numbers(v,2); page->width=n[0]; page->height=n[1];
                } else if (k=="pma") page->pma = v=="true";
                else if (k=="repeat") page->sampling.repeat=(v.find('x')!=v.npos?1:0)|(v.find('y')!=v.npos?2:0);
                else if (k=="scale") {
                    auto& scale=page->sampling.scale;
                    // Floating-point from_chars isn't available on older Apple libc++.
                    std::istringstream number(v);
                    number.imbue(std::locale::classic());
                    if (!(number>>scale) || !number.eof() || !(scale>0) || !std::isfinite(scale))
                        throw std::runtime_error(sae::tr("图集缩放无效","Invalid atlas scale"));
                } else if (k=="filter") {
                    auto comma=v.find(',');
                    auto min=lower(trim(v.substr(0,comma))),mag=lower(trim(v.substr(comma+1)));
                    auto& s=page->sampling;
                    s.minNearest=min=="nearest" || min.find("mipmapnearest")==0;
                    s.magNearest=mag=="nearest";
                    s.mip=min!="nearest";
                    s.mipNearest=min=="mipmapnearestnearest" || min=="mipmaplinearnearest";
                }
            } else if (k=="index") region->index=numbers(v,1)[0];
            else if (k=="rotate") {
                region->degrees = v=="true" ? 90 : v=="false" ? 0 : numbers(v,1)[0];
            } else if (k=="bounds" || k=="xy") {
                auto n=numbers(v,k=="bounds" ? 4 : 2);
                region->x=n[0]; region->y=n[1];
                if (k=="bounds") { region->width=n[2]; region->height=n[3]; }
            } else if (k=="size") {
                auto n=numbers(v,2); region->width=n[0]; region->height=n[1];
            } else if (k=="orig") {
                auto n=numbers(v,2); region->originalWidth=n[0]; region->originalHeight=n[1];
            } else if (k=="offsets" || k=="offset") {
                auto n=numbers(v,k=="offsets" ? 4 : 2);
                region->offsetX=n[0]; region->offsetY=n[1];
                if (k=="offsets") { region->originalWidth=n[2]; region->originalHeight=n[3]; }
            }
        }
    }
    for (auto& r : result.regions) {
        if (!r.originalWidth) r.originalWidth = r.width;
        if (!r.originalHeight) r.originalHeight = r.height;
        if (r.width <= 0 || r.height <= 0 || r.originalWidth <= 0 || r.originalHeight <= 0)
            throw std::runtime_error(sae::tr("图集尺寸无效 ","Invalid atlas dimensions for ") + r.name);
    }
    // Spine's packer may strip the underscore and frame number from a region name.
    std::set<std::string> keys;
    for (auto& r:result.regions) keys.insert(r.name);
    auto count=result.regions.size();
    for (size_t i=0;i<count;++i) if (result.regions[i].index>=0) {
        auto r=result.regions[i];
        r.name+="_"+std::to_string(r.index);
        if (keys.insert(r.name).second) result.regions.push_back(std::move(r));
    }
    return result;
}

static std::string stem(const fs::path& path) {
    auto name = lower(path.filename().u8string());
    for (auto suffix : {".atlas",".skel",".json",".bytes",".txt"}) {
        auto pos = name.find(suffix);
        if (pos!=name.npos) name.erase(pos);
    }
    return name;
}

static fs::path relativeImage(const fs::path& dir, const std::string& name);

static bool compatiblePage(const fs::path& dir,const Page& page) {
    auto path=relativeImage(dir,page.path);
    if (path.empty() || !fs::is_regular_file(path)) return false;
    auto header=read(path,24);
    if (!page.width || !page.height || header.size()!=24 || header[0]!=137 || header[1]!='P') return true;
    auto dimension=[&](size_t i) {
        return (uint32_t(header[i])<<24) | (header[i+1]<<16) | (header[i+2]<<8) | header[i+3];
    };
    return dimension(16)==page.width && dimension(20)==page.height;
}

static bool atlasHeader(const std::vector<uint8_t>& bytes) {
    std::string_view head(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    if (head.find('\0')!=head.npos || head.find('{')!=head.npos) return false;
    return head.find("bounds:")!=head.npos || head.find("xy:")!=head.npos ||
           (head.find("size:")!=head.npos && head.find("filter:")!=head.npos);
}

static Atlas chooseAtlas(const fs::path& file, const Dependencies& deps, bool project=false) {
    std::vector<fs::path> paths;
    auto collect=[&](const fs::path& dir,bool shared) {
        for (const auto& entry : fs::directory_iterator(dir,fs::directory_options::skip_permission_denied)) {
            if (!entry.is_regular_file() || entry.path()==file) continue;
            if (shared && extension(entry.path())!=".atlas") continue;
            auto bytes=read(entry.path(),2048);
            if (!bytes.empty() && atlasHeader(bytes)) paths.push_back(entry.path());
        }
    };
    collect(file.parent_path(),false);
    auto shared=relativeImage(file.parent_path(),deps.folder);
    if (paths.empty() && !deps.folder.empty() && !shared.empty() && shared!=file.parent_path() &&
        fs::is_directory(shared)) collect(shared,true);
    std::sort(paths.begin(), paths.end());
    std::vector<Atlas> candidates;
    int64_t rank = -1;
    auto skeleton = stem(file);
    auto base = skeleton;
    if (base.size()>=4 && (base.substr(base.size()-4)=="-pro" || base.substr(base.size()-4)=="-ess"))
        base.resize(base.size()-4);
    size_t best=0;
    for (auto& path : paths) {
        Atlas atlas;
        try { atlas=parseAtlas(path); }
        catch (const std::runtime_error&) {
            if (project) continue;
            throw;
        }
        if (atlas.regions.empty()) continue;
        auto name = stem(path);
        size_t prefix = 0;
        while (prefix < name.size() && prefix < skeleton.size() && name[prefix]==skeleton[prefix]) ++prefix;
        int64_t score = int64_t(prefix)*4 + (name.find("-pma")==name.npos);
        if (skeleton == name) score += 10000;
        else if (base == name) score += 5000;
        if (!deps.images.empty()) {
            std::set<std::string> matches;
            for (auto& r : atlas.regions) if (deps.images.count(r.name)) matches.insert(r.name);
            if (project && matches.size()!=deps.images.size()) continue;
            if (matches.empty() && skeleton != name) continue;
            score += int64_t(matches.size())*100000;
        }
        if (score>rank) { best=candidates.size(); rank=score; }
        candidates.push_back(std::move(atlas));
    }
    if (candidates.empty()) return {};
    auto usable=[&](const Atlas& a) {
        return std::all_of(a.pages.begin(),a.pages.end(),[&](auto& page){
            return compatiblePage(a.path.parent_path(),page);
        });
    };
    auto& selected=candidates[best];
    if (project && (candidates.size()!=1 || !usable(selected))) return {};
    if (candidates.size()>1 && !usable(selected)) {
        // Some exports share a single PNG between multiple differently packed atlases.
        // Accept another packing only if every original attachment is present.
        for (auto& other : candidates) {
            if (&other==&selected || !usable(other)) continue;
            std::set<std::string> keys;
            for (auto& r : other.regions) keys.insert(r.name);
            if (std::all_of(selected.regions.begin(),selected.regions.end(),[&](auto& r){return keys.count(r.name);}))
                return std::move(other);
        }
    }
    return std::move(selected);
}

static fs::path relativeImage(const fs::path& dir, const std::string& name) {
    auto rel = spinePath(name).lexically_normal();
    if (rel.has_root_path()) return {};
    return (dir / rel).lexically_normal();
}

static fs::path looseFile(const fs::path& dir, const std::string& name) {
    auto path = relativeImage(dir,name);
    if (!path.empty()) {
        if (fs::is_regular_file(path)) return path;
        for (auto ext : {".png", ".jpg", ".jpeg", ".webp", ".tga", ".tif", ".tiff"}) {
            auto p = fs::path(path).concat(ext);
            if (fs::is_regular_file(p)) return p;
        }
    }
    return {};
}

void loadTextures(Asset& asset,const Dependencies& deps,const AssetLinks& links) {
    const bool project=!asset.projectVersion.empty();
    auto atlas=!links.atlas.empty()?parseAtlas(links.atlas):
        links.images.empty() && !project?chooseAtlas(asset.path,deps):Atlas{};
    const auto dir = asset.path.parent_path();
    std::vector<std::pair<fs::path,std::optional<bool>>> jobs;
    // Packed sheets and loose sequences can both span gigabytes of pixels.
    // Keep compressed snapshots once the base level reaches 256 MiB.
    auto decodeImages=[&](double pixels) {
        bool stream=pixels>=(64ull<<20);
        if (stream) enableWarmup(asset);
        return decodeBatch(jobs,stream);
    };
    auto loadPacked=[&] {
        asset.atlas=atlas.path;
        asset.regions=std::move(atlas.regions);
        std::vector<size_t> slots;
        const auto atlasDir=atlas.path.parent_path();
        asset.textures.resize(atlas.pages.size());
        for (size_t i=0;i<atlas.pages.size();++i) {
            auto& page=atlas.pages[i];
            auto found=links.images.find(page.path);
            auto path=found==links.images.end()?relativeImage(atlasDir,page.path):found->second;
            if (!path.empty() && fs::is_regular_file(path)) {
                jobs.emplace_back(std::move(path),page.pma);
                slots.push_back(i);
            } else {
                asset.missing.push_back(page.path);
                asset.textures[i]={path,std::max(1,page.width),std::max(1,page.height),false,{},page.path,page.sampling};
            }
        }
        uint64_t pixels=0;
        for (auto& page:atlas.pages)
            if (page.width>0 && page.height>0) pixels+=uint64_t(page.width)*page.height;
        auto decoded=decodeImages(pixels);
        for (size_t j=0;j<decoded.size();++j) {
            auto i=slots[j];
            auto& page=atlas.pages[i];
            auto& tex=decoded[j];
            if (page.width && page.height && (tex.width!=page.width || tex.height!=page.height))
                throw std::runtime_error(sae::tr("贴图尺寸与图集不符 ","Texture dimensions do not match the atlas for ") + page.path);
            tex.key=page.path;
            tex.sampling=page.sampling;
            asset.textures[i]=std::move(tex);
        }
    };
    if (!atlas.pages.empty()) return loadPacked();
    const auto folder=spinePath(deps.folder);
    auto images = project?(dir/folder).lexically_normal():relativeImage(dir,deps.folder);
    // A moved project can retain an absolute path to its old image folder.
    bool external=folder.is_absolute() || (deps.folder.size()>1 && deps.folder[1]==':');
    if (project && external && !fs::is_directory(images)) {
        auto leaf=images.has_filename()?images.filename():images.parent_path().filename();
        if (!leaf.empty()) images=dir/leaf;
    }
    if (images.empty() || !fs::is_directory(images) || deps.folder.empty()) images = dir / "images";
    auto names = deps.images;
    if (asset.header.binary) for (auto& [name,path]:links.images) names.insert(name);
    if (asset.header.binary && links.images.empty() && fs::is_directory(images)) {
        for (const auto& f : fs::recursive_directory_iterator(images,fs::directory_options::skip_permission_denied)) {
            if (!f.is_regular_file()) continue;
            auto ext = extension(f.path());
            if (ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".webp" || ext==".tga" || ext==".tif" || ext==".tiff")
                names.insert(f.path().lexically_relative(images).replace_extension().generic_u8string());
        }
    }
    std::vector<std::string> keys;
    for (auto& name : names) {
        auto found=links.images.find(name);
        auto path=found==links.images.end()?looseFile(images,name):found->second;
        if (found==links.images.end() && path.empty()) path=looseFile(dir,name);
        if (path.empty() || !fs::is_regular_file(path)) { asset.missing.push_back(name); continue; }
        jobs.emplace_back(std::move(path),false);
        keys.push_back(name);
    }
    // Only a unique, complete atlas can replace an entirely absent set of
    // loose images. Never override an AE binding or mix two texture sources.
    if (project && jobs.empty() && !names.empty() && links.atlas.empty() && links.images.empty()) {
        atlas=chooseAtlas(asset.path,deps,true);
        if (!atlas.pages.empty()) {
            asset.missing.clear();
            return loadPacked();
        }
    }
    auto decoded=decodeImages(deps.sequencePixels);
    asset.textures.reserve(decoded.size());
    for (size_t i=0;i<decoded.size();++i) {
        auto& tex=decoded[i];
        tex.key=keys[i];
        asset.regions.push_back({keys[i],int(asset.textures.size()),0,0,tex.width,tex.height,tex.width,tex.height});
        asset.textures.push_back(std::move(tex));
    }
}
}

namespace sae {
bool isSpineData(const fs::path& file) {
    try {
        auto bytes=assets::read(file,8192);
        return !bytes.empty() && (assets::atlasHeader(bytes) || !assets::projectVersion(file,bytes).empty() ||
                                  identify(bytes.data(),bytes.size()).binary);
    } catch (const std::exception&) {return false;}
}
}
