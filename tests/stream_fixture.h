#pragma once
#include "fixture.h"
#include <chrono>
#include <fstream>

// Reuse a compressed sheet to reach 256 MiB of declared pixels without
// allocating that much test data. Only two regions ever enter the draw list.
inline sae::Asset streamFixture(bool split,bool sparse=false,uint8_t blue=0) {
    using namespace sae;
    auto dir=fs::temp_directory_path()/("sae-stream-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(dir)) throw std::runtime_error("Temporary fixture already exists");
    auto source=fixture();
    auto path=dir/"rig.json";
    std::ofstream(path,std::ios::binary).write(reinterpret_cast<const char*>(source.bytes.data()),source.bytes.size()-1);
    std::vector<uint8_t> pixels(1024*1024*4);
    for (int y=0;y<1024;++y) for (int x=0;x<1024;++x) {
        if (sparse && x<512 && !(x>=90 && x<193 && y>=49 && y<121)) continue;
        auto* p=pixels.data()+4*(1024*y+x);
        p[x<512?0:1]=uint8_t(150+(x+y)%90);
        p[2]=blue;
        p[3]=uint8_t(200+(x^y)%56);
    }
    AssetLinks links;
    links.atlas=dir/"rig.atlas";
    auto image=dir/"sheet.png";
    writePng(image,1024,1024,pixels.data());
    std::ofstream atlas(links.atlas);
    for (int i=0;i<64;++i) {
        auto name=std::to_string(i)+".png";
        links.images[name]=image;
        atlas<<name<<"\nsize:1024,1024\npma:false\nfilter:Linear,Linear\n";
        if (i==0) atlas<<"tile01\nbounds:17,20,"<<(sparse?"257,129":"65,33")<<"\n";
        if (i==(split?63:0)) atlas<<"tile02\nbounds:672,15,65,33\nrotate:90\n";
        atlas<<"\n";
    }
    atlas.close();
    auto a=loadAsset(path,links);
    // Deferred frames must keep reading the snapshot taken at import.
    fs::remove_all(dir);
    return a;
}
