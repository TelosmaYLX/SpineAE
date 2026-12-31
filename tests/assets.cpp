#include "check.h"
#include "sae/assets.h"
#include "sae/entrypoint.h"
#include <algorithm>
#include <fstream>

using namespace sae;
static Header probe(const std::string& text) {
    return identify(reinterpret_cast<const uint8_t*>(text.data()),text.size());
}

static void imageFormats(const fs::path& dir) {
    // Never round-trip PNG through premultiplied 8-bit context storage.
    auto png=dir/fs::u8path("透明🌙.PNG");
    const std::vector<uint8_t> rgba{251,19,217,0,1,127,93,2,88,54,33,66,0,43,255,255};
    writePng(png,2,2,rgba.data());
    for (bool pma:{true,false}) {
        auto image=decode(png,pma);
        CHECK(image.width==2 && image.height==2 && image.pma==pma && image.rgba==rgba);
    }
    fs::resize_file(png,10);
    expectError([&]{ decode(png,false); },"透明🌙.PNG");
    fs::remove(png);
    // Uncompressed RGB TIFF. Check vertical orientation and component order
    // in the system decoder, independent of PNG decoding.
    const uint8_t tiff[]={
        73,73,42,0,8,0,0,0,10,0,0,1,4,0,1,0,0,0,2,0,0,0,1,1,4,0,1,0,
        0,0,2,0,0,0,2,1,3,0,3,0,0,0,134,0,0,0,3,1,3,0,1,0,0,0,1,0,
        0,0,6,1,3,0,1,0,0,0,2,0,0,0,17,1,4,0,1,0,0,0,140,0,0,0,21,1,
        3,0,1,0,0,0,3,0,0,0,22,1,4,0,1,0,0,0,2,0,0,0,23,1,4,0,1,0,
        0,0,12,0,0,0,28,1,3,0,1,0,0,0,1,0,0,0,0,0,0,0,8,0,8,0,8,0,
        255,0,0,0,255,0,0,0,255,255,255,0
    };
    auto file=dir/"corners.tif";
    std::ofstream(file,std::ios::binary).write(reinterpret_cast<const char*>(tiff),sizeof(tiff));
    const std::vector<uint8_t> corners{255,0,0,255,0,255,0,255,0,0,255,255,255,255,0,255};
    CHECK(decode(file,false).rgba==corners);
}

int SAE_MAIN {
    return runTest([&]{
        const auto j = probe("\xef\xbb\xbf \n{\"skeleton\":{\"spine\":\"3.8-from-4.2.43\"}}");
        CHECK(!j.binary && j.version==Version::v38 && j.tag=="3.8-from-4.2.43");
        auto binary = probe(std::string(8,'\0') + "\x07" "4.2.43");
        CHECK(binary.binary && binary.version==Version::v42);
        CHECK(probe("\x01\x07" "3.8.99").version==Version::v38);
        expectError([]{ probe("{\"skeleton\":{\"spine\":\"3.4.99\"}}"); }, "3.4");
        expectError([]{ probe("\xff\xff\xff\xff\xff"); }, "版本");
        expectError([]{ probe("{\"skeleton\":{\"spine\":\"4.20\"}}"); }, "版本");
        {
            auto dir=fs::temp_directory_path()/L"sae_test_assets_probe";
            fs::create_directories(dir);
            imageFormats(dir);
            auto write=[&](const fs::path& name,const std::string& text) {
                auto p=dir/name;
                std::ofstream(p,std::ios::binary) << text;
                return p;
            };
            auto spineJson=write(L"rig.json",R"({"skeleton":{"spine":"3.8.99"},"bones":[{"name":"root"}]})");
            auto plainJson=write(L"data.json",R"({"title":"demo","items":[1,2,3]})");
            CHECK(!isSpineData(spineJson) && !isSpineData(plainJson));
            CHECK(loadAsset(spineJson).header.version==Version::v38); // A static rig is valid.
            try { loadAsset(plainJson); CHECK(false); }
            catch (const MissingSkeletonVersion&) {}
            try { probe(R"({"skeleton":{"spine":"9.9.0"}})"); CHECK(false); }
            catch (const MissingSkeletonVersion&) { CHECK(false); }
            catch (const std::runtime_error& e) { CHECK(std::string(e.what()).find("9.9.0")!=std::string::npos); }
            auto broken=write(L"broken.json",R"({"skeleton":{"spine":"4.2.43"},"bones":[)");
            expectError([&]{loadAsset(broken);},"无法读取骨架文件，请检查文件是否损坏\nJSON 错误码 101");
            write(L"broken.json",R"({"skeleton":{"spine":"4.2.43"},"animations":{"idle":[1,]}})");
            expectError([&]{loadAsset(broken);},"无法读取骨架文件，请检查文件是否损坏\nJSON 错误码 101");
            auto reordered=write(L"reordered.json",
                R"({"skeleton":{"spine":"4.2.43"},"animations":{"idle":{"bones":{"root":{"rotate":[{"time":1}]}}}},"bones":[{"name":"root"}]})");
            CHECK(!loadAsset(reordered).bytes.empty());
            fs::remove(reordered);
            fs::remove(broken);
            expectError([&]{loadAsset(broken);},"找不到骨架文件");
            // Multi-image batch decode must match individual decode pixel-for-pixel.
            std::vector<uint8_t> red(16,0),blue(16,0);
            for (int i=0;i<4;++i) { red[4*i]=255; red[4*i+3]=255; blue[4*i+2]=255; blue[4*i+3]=255; }
            auto images=dir/L"images";
            fs::create_directories(images);
            CHECK(extension(fs::u8path("角色.SPiNe"))==".spine");
            CHECK(spinePath(R"(素材\角色\立绘.PNG)").generic_u8string()=="素材/角色/立绘.PNG");
            writePng(images/L"a.png",2,2,red.data());
            writePng(images/L"b.png",2,2,blue.data());
            auto noisy=dir/L"noise.png";
            std::vector<uint8_t> samples(64*4,32);
            for (int i=1;i<=8;++i) {
                samples[4*(i-1)]=255;
                writePng(noisy,64,1,samples.data());
                CHECK(decode(noisy,{}).pma==(i<8));
                CHECK(!decode(noisy,false).pma);
            }
            writePng(noisy,1,1,samples.data());
            CHECK(!decode(noisy,{}).pma);
            auto looseRig=write(L"multi.json",
                R"({"skeleton":{"spine":"3.8.99","images":".\\images\\"},"bones":[{"name":"root"}],)"
                R"("slots":[{"name":"a","bone":"root","attachment":"a"},{"name":"b","bone":"root","attachment":"b"}],)"
                R"("skins":[{"name":"default","attachments":{"a":{"a":{"width":2,"height":2}},"b":{"b":{"width":2,"height":2}}}}]})");
            auto loaded=loadAsset(looseRig);
            CHECK(loaded.textures.size()==2 && loaded.missing.empty());
            auto refA=decode(images/L"a.png",false),refB=decode(images/L"b.png",false);
            CHECK(loaded.textures[0].baseBytes()==refA.rgba.size() &&
                  std::equal(refA.rgba.begin(),refA.rgba.end(),loaded.textures[0].rgba.begin()));
            CHECK(loaded.textures[1].baseBytes()==refB.rgba.size() &&
                  std::equal(refB.rgba.begin(),refB.rgba.end(),loaded.textures[1].rgba.begin()));
            // A large loose sequence should keep compressed frame snapshots.
            auto sequence=write(L"sequence.json",
                R"({"skeleton":{"spine":"4.3.26"},"bones":[{"name":"root"}],)"
                R"("slots":[{"name":"fx","bone":"root","attachment":"fire"}],)"
                R"("skins":[{"name":"default","attachments":{"fx":{"fire":{"width":1024,"height":1024,"sequence":{"count":64}}}}}]})");
            auto sheet=images/L"frame.png";
            std::vector<uint8_t> pixels(1024*1024*4);
            pixels[0]=pixels[3]=255;
            writePng(sheet,1024,1024,pixels.data());
            AssetLinks frames;
            for (int i=1;i<=64;++i) frames.images["fire"+std::to_string(i)]=sheet;
            auto streamed=loadAsset(sequence,frames);
            CHECK(streamed.textures.size()==64 && streamed.missing.empty() && streamed.warmup);
            fs::remove(sheet);
            auto& last=streamed.textures.back();
            CHECK(last.stream && last.rgba.empty() && last.region(0,0,1,1)->rgba.at(0)==255);
            // A large atlas may also contain relinked and missing sheets.
            // Batched file stats must produce the same revision after edits.
            for (int i=0;i<14;++i) {
                auto file=images/(std::to_wstring(i)+L".png");
                if (i) writePng(file,2,2,red.data());
                loaded.textures.push_back({file});
            }
            loaded.textures.push_back({plainJson});
            auto revision=[&] {
                uint64_t expected=fs::hash_value(loaded.path)^fileStamp(loaded.path);
                for (auto& tex:loaded.textures)
                    expected=expected*1099511628211ull ^ fs::hash_value(tex.path) ^ fileStamp(tex.path);
                CHECK(expected==loaded.fileRevision());
                return expected;
            };
            auto before=revision();
            writePng(images/L"0.png",2,2,blue.data());
            auto restored=revision();
            CHECK(before!=restored);
            std::ofstream(images/L"9.png",std::ios::app|std::ios::binary)<<"changed";
            CHECK(revision()!=restored);
            // Synthetic packaging checks: $0 suffix atlas pairing, single-skeleton folder with PMA,
            // missing texture reporting, and lightweight editor project discovery.
            auto stemDir=dir/L"stem_pair";
            fs::create_directories(stemDir);
            writePng(stemDir/L"unit.png",2,2,red.data());
            std::ofstream(stemDir/L"unit.atlas",std::ios::binary)
                << "\nunit.png\nsize: 2,2\nfilter: Linear,Linear\npma: true\nscale: 0.5\n"
                   "tile\n  bounds: 0,0,2,2\n";
            std::ofstream(stemDir/L"unit$0.json",std::ios::binary)
                << R"({"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"}],)"
                   R"("slots":[{"name":"s","bone":"root","attachment":"tile"}],)"
                   R"("skins":[{"name":"default","attachments":{"s":{"tile":{"width":2,"height":2}}}}]})";
            auto packed=loadAsset(stemDir/L"unit$0.json");
            CHECK(packed.atlas.filename()==L"unit.atlas" && packed.textures.at(0).pma);
            CHECK(packed.textures[0].sampling.scale==.5f);
            auto fromDir=loadAsset(stemDir);
            CHECK(fromDir.header.version==Version::v42 && fromDir.textures.at(0).pma);
            auto badDir=dir/L"missing_tex";
            fs::create_directories(badDir);
            std::ofstream(badDir/L"missing.json",std::ios::binary)
                << R"({"skeleton":{"spine":"3.8.99","images":"./images/"},"bones":[{"name":"root"}],)"
                   R"("slots":[{"name":"s","bone":"root","attachment":"absent"}],)"
                   R"("skins":[{"name":"default","attachments":{"s":{"absent":{"width":2,"height":2}}}}]})";
            CHECK(!loadAsset(badDir/L"missing.json").missing.empty());
            auto editorFile=write(L"project.SPINE","editor-project");
            CHECK(!isSpineData(editorFile));
            expectError([&]{ loadAsset(editorFile); }, "版本");
            // Raw DEFLATE header samples. Discovery never launches the editor.
            auto projectDir=dir/L"projects";
            fs::create_directories(projectDir);
            using namespace std::string_literals;
            auto project=write(fs::u8path("projects/工程.SPINE"),"\xf3\xd8\xa0\xb0\x41\xc1\x44\xcf\x58\xcf\x68\x1b\x23\xa3\x34\x03\x00"s);
            CHECK(isSpineData(project) && discover(projectDir)==std::vector<fs::path>{project});
            auto old=write(L"projects/old.spine","\x63\x65\x14\x64\x61\x14\x66\x60\xd7\x64\x04\x00"s);
            CHECK(isSpineData(old) && discover(projectDir).size()==2);
            auto pre36=write(L"projects/v35.spine","\xe3\xdc\xa0\xb0\x41\x81\x51\x88\x81\x9f\x91\x91\x9b\x51\x92\x81\x09\x00"s);
            CHECK(isSpineData(pre36) && discover(projectDir).size()==3);
            expectError([&]{ loadAsset(projectDir); }, "多个骨架");
            auto renamed=write(L"rig.spine",R"({"skeleton":{"spine":"3.8.99"},"bones":[{"name":"root"}]})");
            CHECK(loadAsset(renamed).projectVersion.empty());
            fs::remove_all(dir);
        }
        if (argc < 2) return;
        auto root = fs::path(argv[1]);
        auto boy38 = root/L"3.8/spineboy__export";
        auto a = loadAsset(boy38/L"spineboy-pro.skel");
        auto b = loadAsset(boy38/L"spineboy-pro.json");
        CHECK(a.header.binary && !b.header.binary);
        CHECK(isSpineData(a.path) && isSpineData(a.atlas) && !isSpineData(b.path));
        CHECK(a.atlas==boy38/L"spineboy.atlas" && b.atlas==a.atlas);
        CHECK(a.textures.size()==1 && !a.textures[0].pma);
        CHECK(a.textures[0].rgba==b.textures[0].rgba);
        CHECK(discover(boy38).size()>=2);
        auto boy42 = loadAsset(root/L"4.2/spineboy__export/spineboy-pro.json");
        CHECK(boy42.header.version==Version::v42 && boy42.missing.empty() && boy42.textures.size()==1);
        expectError([&]{ loadAsset(boy38); }, "多个骨架");
    });
}
