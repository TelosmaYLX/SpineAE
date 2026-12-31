#include "model/files.h"
#include "model/update.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace sae::ae {
namespace {
size_t existingFileCount(const Asset& a) {
    std::set<fs::path> files{a.path};
    if (!a.atlas.empty()) files.insert(a.atlas);
    for (auto& tex:a.textures)
        if (!tex.path.empty() && fs::is_regular_file(tex.path)) files.insert(tex.path);
    return files.size();
}
// Inspect disk directly. A cached preview may survive deletion of its source.
size_t inspectFile(const fs::path& path,const std::vector<Binding>& references,const AssetLinks& links) {
    if (!fs::is_regular_file(path)) throw std::runtime_error(tr("找不到骨架","Skeleton not found"));
    Source source(loadAsset(path,links));
    auto& a=source.asset();
    auto& rig=source.rig();
    auto& missing=rig.missing;
    if (!missing.empty()) {
        std::string error=tr("缺少贴图或图集区域","Missing texture or atlas region");
        for (auto& name:missing) error+="\n    "+name;
        throw std::runtime_error(error);
    }
    for (auto& b:references) {
        if (!AssetUpdate(b,{},rig).rows.empty())
            throw std::runtime_error(tr("皮肤、烘焙目标或分层不匹配，请单独替换","Skins, bake targets or splits differ. Replace individually."));
        for (auto& [name,duration]:b.durations) {
            auto action=std::find_if(rig.actions.begin(),rig.actions.end(),[&key=name](auto& item){return item.name==key;});
            if (action==rig.actions.end() || std::abs(action->duration-duration)>1e-5)
                throw std::runtime_error(tr("动画或时长有变化，请单独更新 ","Animation or duration changed. Update individually  ")+name);
        }
    }
    return existingFileCount(a);
}
}
bool assetNeedsLinks(const Asset& asset,const AssetLinks& links) {
    if (!asset.atlas.empty() && links.atlas.empty()) return true;
    for (const auto& tex:asset.textures)
        if (!tex.path.empty() && fs::is_regular_file(tex.path) && !links.images.count(tex.key)) return true;
    return false;
}
FileKey FilePlan::add(const Binding& b,const fs::path& current,AssetLinks links) {
    if (b.owner || b.file.empty()) return {};
    const bool linked=!b.media.empty();
    const bool missing=linked && current.empty();
    FileKey key{current.empty()?b.file:current,b.skeleton};
    auto& g=groups[key];
    g.missingSource|=missing;
    if (!linked || missing) ++g.unimported;
    const bool trackLinks=linked || !links.atlas.empty() || !links.images.empty();
    if (trackLinks && !missing) {
        links.skeleton=b.skeleton;
        if (g.hasLinks && !(g.links==links)) g.conflict=true;
        g.links=std::move(links);
        g.hasLinks=true;
    }
    g.references.push_back(b);
    return key;
}
void FilePlan::inspect(Command command,const fs::path& folder) {
    bool relink=command==Command::relinkFiles;
    bool collect=command==Command::collectFiles;
    // Two rigs in the same project point to one unambiguous relocation target.
    std::map<fs::path,std::set<fs::path>> sources;
    for (auto& [key,g]:groups) sources[key.path.filename()].insert(key.path);
    std::map<fs::path,std::vector<fs::path>> matches;
    if (relink) {
        for (auto& entry:fs::recursive_directory_iterator(folder,fs::directory_options::skip_permission_denied))
            if (sources.count(entry.path().filename()) && entry.is_regular_file()) matches[entry.path().filename()].push_back(entry.path());
    }
    for (auto& [key,g]:groups) {
        const auto& file=key.path;
        g.ready=false;
        g.target.clear();
        if (g.conflict) {g.status=tr("同一骨架引用了不同素材，请单独替换","Skeleton uses different assets. Replace individually.");continue;}
        if (collect) {
            bool pending=g.needsImport || g.unimported>0 || g.missingSource;
            try {
                if (!fs::is_regular_file(file)) throw std::runtime_error(tr("找不到骨架","Skeleton not found"));
                Source source(loadAsset(file,(!pending && g.hasLinks)?g.links:key.diskLinks()));
                if (!pending && assetNeedsLinks(source.asset(),g.links)) pending=true;
                auto count=existingFileCount(source.asset());
                g.ready=true;
                g.needsImport=pending;
                g.status=(pending?tr("待导入 AE · ","To import · "):tr("已导入 AE · ","In AE · "))
                    +std::to_string(count)+tr(" 个文件"," files");
                auto missing=source.rig().missing.size();
                if (missing) g.status+=tr("（缺少 "," (")+std::to_string(missing)+tr(" 项贴图）"," missing)");
            } catch (const fs::filesystem_error& e) {
                g.needsImport=false;
                g.status=tr("文件访问失败 ","Cannot access file  ")+e.path1().u8string();
            } catch (const std::exception& e) {
                g.needsImport=false;
                g.status=e.what();
            }
            continue;
        }
        g.needsImport=false;
        if (!relink && g.missingSource) {g.status=tr("缺少 AE 骨架素材，请重定位或替换文件","Missing AE skeleton. Relink or replace it.");continue;}
        auto path=file;
        if (relink) {
            auto& found=matches[file.filename()];
            if (found.empty()) {g.status=tr("未找到同名文件","No matching filename");continue;}
            if (found.size()!=1 || sources[file.filename()].size()!=1) {g.status=tr("存在同名素材，请单独替换","Duplicate filenames. Replace individually.");continue;}
            path=found.front();
        }
        try {
            auto count=inspectFile(path,g.references,(relink || !g.hasLinks)?key.diskLinks():g.links);
            if (relink) g.target=path;
            g.ready=true;
            g.status=tr("完整 · ","Ready · ")+std::to_string(count)+tr(" 个文件"," files");
            if (!relink && g.unimported) {
                g.status+=g.unimported==g.references.size()
                    ?tr("（未导入 AE）"," (not in AE)")
                    :tr("（部分未导入 AE）"," (partially in AE)");
            }
        } catch (const fs::filesystem_error& e) {
            g.status=tr("文件访问失败 ","Cannot access file  ")+e.path1().u8string();
        } catch (const std::exception& e) {g.status=e.what();}
    }
}
}
