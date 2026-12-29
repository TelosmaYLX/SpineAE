#pragma once
#include "model/console.h"
#include <tuple>

namespace sae::ae {
bool assetNeedsLinks(const Asset&,const AssetLinks&);
struct FileKey {
    fs::path path;
    std::string skeleton;
    FileKey()=default;
    FileKey(const fs::path& file,const std::string& name={}):path(file),skeleton(name) {}
    bool operator<(const FileKey& other) const {
        return std::tie(path,skeleton)<std::tie(other.path,other.skeleton);
    }
    AssetLinks diskLinks() const {
        AssetLinks links;
        links.skeleton=skeleton;
        return links;
    }
};
struct FileGroup {
    std::vector<Binding> references;
    AssetLinks links;
    fs::path target;
    std::string status;
    bool ready=false,missingSource=false,conflict=false,hasLinks=false,needsImport=false;
    size_t unimported=0;
};
struct FilePlan {
    std::map<FileKey,FileGroup> groups;
    FileKey add(const Binding&,const fs::path& current,AssetLinks links={});
    void inspect(Command,const fs::path& folder);
};
}
