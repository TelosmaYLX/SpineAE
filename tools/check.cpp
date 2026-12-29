#include "sae/engine.h"
#include <nlohmann/json.hpp>
#include <iostream>
#include <windows.h>

using namespace sae;
using Json=nlohmann::json;
bool verifyFrame(const std::shared_ptr<Source>& source);
namespace {
Json inspect(const fs::path& file,bool verify=false) {
    Json report={{"path",file.u8string()}};
    try {
        Asset a=loadAsset(file);
        report["version"]=a.header.tag;
        report["format"]=a.projectVersion.empty()?(a.header.binary?"binary":"json"):"project";
        if (!a.projectVersion.empty()) report["projectVersion"]=a.projectVersion;
        report["atlas"]=a.atlas.filename().u8string();
        report["pages"]=a.textures.size();
        report["missing"]=a.missing;
        auto source=std::make_shared<Source>(std::move(a));
        auto& rig=source->rig();
        report["bones"]=rig.bones.size();
        report["slots"]=rig.slots.size();
        report["points"]=rig.points.size();
        report["physics"]=rig.physics.size();
        report["clips"]=rig.clipping.size();
        report["skins"]=rig.skins;
        report["missing"]=rig.missing;
        report["actions"]=Json::array();
        for (auto& a : rig.actions) {
            report["actions"].push_back({a.name,a.duration});
            for (auto& e:a.events) report["events"].push_back({a.name,e.name,e.time});
        }
        Timeline tl(rig,{});
        auto player=source->checkout();
        auto frame=player.sample(tl,0.31);
        report["draws"]=frame.draw_count;
        report["triangles"]=frame.index_count/3;
        if (verify) report["visible"]=verifyFrame(source);
    } catch (const std::exception& e) { report["error"]=e.what(); }
    return report;
}
}

int renderFile(int argc,wchar_t** argv);
int wmain(int argc,wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetConsoleOutputCP(CP_UTF8);
    if (argc>=2 && std::wstring(argv[1])==L"render") return renderFile(argc,argv);
    if (argc>=2 && std::wstring(argv[1])==L"--batch") {
        for (std::string path; std::getline(std::cin,path);)
            std::cout << inspect(fs::u8path(path),argc==3 && std::wstring(argv[2])==L"--verify")
                .dump(-1,' ',false,Json::error_handler_t::replace) << std::endl;
        return 0;
    }
    if (argc==2) {
        auto report=inspect(argv[1]);
        std::cout << report.dump(2,' ',false,Json::error_handler_t::replace) << '\n';
        return report.contains("error")?1:0;
    }
    std::cerr << "spinecheck <skeleton> | --batch\n";
    return 2;
}
