#pragma once
#include "model/console.h"

namespace sae::ae {
bool assetNeedsLinks(const Asset&,const AssetLinks&);
struct FileGroup {
    std::vector<Binding> references;
    AssetLinks links;
    fs::path target;
    std::string status;
    bool ready=false,missingSource=false,conflict=false,hasLinks=false,needsImport=false;
    size_t unimported=0;
};
struct FilePlan {
    std::map<fs::path,FileGroup> groups;
    fs::path add(const Binding&,const fs::path& current,const AssetLinks& links={});
    void inspect(Command,const fs::path& folder);
};
}
