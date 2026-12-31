#include "sae/engine.h"
#include "sae/render.h"
#include <chrono>
#include <iostream>
#include <iomanip>
#include <stdexcept>

using namespace sae;
int renderFile(int argc,fs::path::value_type** argv) {
    try {
        if (argc<4) throw std::runtime_error("spinecheck render <file> <out.png> [seconds] [action] [width] [height] [AA] [skin] [skeleton]");
        AssetLinks links;
        if (argc>10) links.skeleton=fs::path(argv[10]).u8string();
        auto source=openSource(argv[2],0,links);
        auto& rig=source->rig();
        Playback playback;
        playback.hiddenSlots=initialPlayback(*source).hiddenSlots;
        double seconds=argc>4?std::stod(argv[4]):.3;
        if (argc>5 && *argv[5]) playback.tracks[0].actions={{0,fs::path(argv[5]).u8string()}};
        int w=argc>6?std::stoi(argv[6]):960, h=argc>7?std::stoi(argv[7]):720;
        Options options;
        options.samples=argc>8?std::stoi(argv[8]):2;
        if (argc>9 && *argv[9]) playback.skins.push_back(fs::path(argv[9]).u8string());
        Timeline timeline(rig,playback);
        auto player=source->checkout();
        auto frame=player.sample(timeline,seconds);
        auto b=measure(frame);
        if (!b.valid()) throw std::runtime_error("当前帧无可见附件，请检查皮肤和贴图");
        Plan plan(w,h,options);
        auto transform=fit(b,w,h);
        plan.add(frame,transform);
        plan.bin();
        std::vector<SaColor> pixels(size_t(w)*h);
        auto start=std::chrono::steady_clock::now();
        renderCpu(plan,source->asset().textures,{pixels.data(),w,h,w*16,Format::rgba32f});
        auto end=std::chrono::steady_clock::now();
        writePng(argv[3],w,h,straightRgba(pixels).data());
        std::cout << std::setprecision(9) << "matrix " << transform.a << " " << transform.x
                  << " " << transform.y << " " << source->asset().textures.front().pma << '\n';
        std::cout << "bounds " << b.width() << " x " << b.height() << ", " << frame.draw_count
                  << " draws, " << plan.triangles.size() << " triangles, CPU "
                  << std::chrono::duration<double,std::milli>(end-start).count() << " ms, missing "
                  << rig.missing.size() << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
