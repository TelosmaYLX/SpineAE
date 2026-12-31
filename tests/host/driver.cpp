// Test-only idle driver. Never packaged. The production modules contain no scripting hooks.
#include "project/actions.h"
#include "shared/console.h"
#include "scenes.h"
#include <psapi.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <thread>

namespace sae::ae::qa {
struct Run {
    SPBasicSuite* basic;
    AEGP_PluginID id;
    fs::path out;
    std::string scene=getenv("SAE_QA_SCENE");
    int state=0,frameWaits=0;
    bool picking=false;
    std::shared_ptr<const BonePreview> held;
    bool cancelled=false;
    bool busy=false;
    int layerId=0;
    std::string testedComp;
    A_long layersBeforeGuides=0;
    int selectionStep=0;
    AEGP_Command command=0;
    bool invoked=false;
    ULONGLONG next=0;
    bool layersOnly=scene=="layers";
    // The standalone points scene needs only the official sample downloads.
    bool pointsOnly=scene=="points";
    struct Replacement {
        const wchar_t* file;
        const char* action;
        int rows,groups;
    };
    Replacement replacement{L"4.2/spineboy__export/spineboy-pro.json","idle",68,2};
    fs::path samples() const { return fs::path(_wgetenv(L"SAE_SAMPLES")); }
    void trace(const std::string& s) const {
        std::ofstream(out/"trace.txt",std::ios::app) << s << '\n';
    }
    void effectCommand(Param button) const {
        auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
        if (!receiver || !PostMessageW(receiver,actionMessage,button,layerId))
            throw std::runtime_error("Effect command");
    }
    std::string script(const std::string& code) {
        Suite<AEGP_UtilitySuite6> u(basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6);
        AEGP_MemHandle result=nullptr,error=nullptr;
        auto program="(function(){try{"+code+"}catch(e){return 'FAILED '+e.toString()+' line '+e.line;}})()";
        auto err=u->AEGP_ExecuteScript(id,program.c_str(),false,&result,&error);
        auto s=takeScriptText(basic,result),msg=takeScriptText(basic,error);
        if (err || !msg.empty() || s.find("FAILED")==0) throw std::runtime_error(s+" "+msg+" ("+std::to_string(err)+")");
        return s;
    }
    static ReplaceMode keep(const fs::path&,const fs::path&) {return ReplaceMode::keep;}
    static ReplaceMode restart(const fs::path&,const fs::path&) {return ReplaceMode::restart;}
    static std::string bakedLayerName(const std::string& name) {
        return name+tr(" \\u70d8\\u7119"," Baked");
    }
    static std::string influenceRamp(Param influence) {
        return "function ramp(fx,name){var amount=fx("+std::to_string(influence)+"),enabled=fx("+std::to_string(MotionEnabled)+R"JS();
            amount.setValueAtTime(.4,0);amount.setValueAtTime(.5,100);
            enabled.setValue(0);
            c.saveFrameToPng(.5,new File(d+'/'+name+'-off.png'));
            enabled.setValue(1);
            c.saveFrameToPng(.5,new File(d+'/'+name+'.png'));
            amount.removeKey(2);amount.removeKey(1);amount.setValue(100);
        })JS";
    }
    std::string rawData(project::Instance& fx) const {
        project::Value v(fx.host,fx.stream(Data),project::ticks(fx.current()));
        Handles handles(basic,kPFHandleSuite,kPFHandleSuiteVersion1);
        return readHandle(handles,reinterpret_cast<PF_Handle>(v.data.val.arbH));
    }
    std::string receiptGuid(AEGP_FrameReceiptH receipt) const {
        Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
        AEGP_MemHandle guid=nullptr;
        auto err=render->AEGP_GetReceiptGuid(receipt,&guid);
        render->AEGP_CheckinFrame(receipt);
        SAE_CHECK(err);
        if (!guid) return {};
        Suite<AEGP_MemorySuite1> mem(basic,kAEGPMemorySuite,kAEGPMemorySuiteVersion1);
        AEGP_MemSize size=0;
        void* data=nullptr;
        std::string out;
        if (!mem->AEGP_GetMemHandleSize(guid,&size) && size && !mem->AEGP_LockMemHandle(guid,&data)) {
            out.assign(static_cast<const char*>(data),size);
            mem->AEGP_UnlockMemHandle(guid);
        }
        mem->AEGP_FreeMemHandle(guid);
        return out;
    }
    std::string layerReceipt(project::Session& h,AEGP_LayerH layer,double t) const {
        Suite<AEGP_LayerRenderOptionsSuite2> opts(basic,kAEGPLayerRenderOptionsSuite,kAEGPLayerRenderOptionsSuiteVersion2);
        Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
        AEGP_LayerRenderOptionsH ro=nullptr;
        SAE_CHECK(opts->AEGP_NewFromLayer(h.id,layer,&ro));
        AEGP_FrameReceiptH receipt=nullptr;
        auto err=opts->AEGP_SetTime(ro,project::ticks(t));
        if (!err) err=render->AEGP_RenderAndCheckoutLayerFrame(ro,nullptr,nullptr,&receipt);
        opts->AEGP_Dispose(ro);
        SAE_CHECK(err);
        return receiptGuid(receipt);
    }
    std::string compReceipt(project::Session& h,AEGP_ItemH item,double t) const {
        Suite<AEGP_RenderOptionsSuite4> opts(basic,kAEGPRenderOptionsSuite,kAEGPRenderOptionsSuiteVersion4);
        Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
        AEGP_RenderOptionsH ro=nullptr;
        SAE_CHECK(opts->AEGP_NewFromItem(h.id,item,&ro));
        AEGP_FrameReceiptH receipt=nullptr;
        auto err=opts->AEGP_SetTime(ro,project::ticks(t));
        if (!err) err=render->AEGP_RenderAndCheckoutFrame(ro,nullptr,nullptr,&receipt);
        opts->AEGP_Dispose(ro);
        SAE_CHECK(err);
        return receiptGuid(receipt);
    }
    int historyStep=0,pinId=0;
    double pinX=0;
    // Stay in the same test state while AE dispatches each panel request on idle.
    bool checkHistory(const char* operation,bool before,bool after) {
        if (!(historyStep==1?before:after))
            throw std::runtime_error(std::string(operation)+" history step "+std::to_string(historyStep));
        if (historyStep<2) {
            NativePanel().click(historyStep?Control::RedoAction:Control::UndoAction);
            ++historyStep;
            return false;
        }
        trace(std::string(operation)+" panel undo/redo ok");
        historyStep=0;
        return true;
    }
    std::string beforeJsonDrop;
    bool jsonNotice=false;
    void native(project::Session& h) {
        using namespace project;
        if (state==140 && beforeJsonDrop.empty()) {
            auto dir=out/L"素材";
            script("app.project.activeItem.layer(1).remove();");
            FootageSuite api(basic,kAEGPFootageSuite,kAEGPFootageSuiteVersion5);
            for (auto name:{"rig.bytes","unrelated.bytes","unrelated.spine"}) {
                auto file=out/name;
                bool valid=file.stem()=="rig";
                fs::copy_file(dir/(valid?"spineboy-pro.skel":"spineboy.png"),file,fs::copy_options::overwrite_existing);
                AEGP_FootageH foot=nullptr;
                AEGP_ErrReportState quiet{};
                SAE_CHECK(h.util->AEGP_StartQuietErrors(&quiet));
                auto error=api->AEGP_NewFootage(id,unicode(file.wstring()),nullptr,nullptr,
                    AEGP_InterpretationStyle_NO_DIALOG_GUESS,nullptr,&foot);
                SAE_CHECK(h.util->AEGP_EndQuietErrors(false,&quiet));
                if (!error && foot) api->AEGP_DisposeFootage(foot);
                if ((!error && foot)!=valid) throw std::runtime_error("Spine data detection "+file.filename().string());
            }
            trace("AEIO accepted binary data and rejected unrelated .bytes and .spine");
            // AE accepts this as data, but the concurrent Spine load must
            // reject it without adding the pending footage or a layer.
            auto invalid=out/"ordinary.json";
            std::ofstream(invalid)<<R"({"title":"data"})";
            beforeJsonDrop=script("return app.project.numItems;");
            NativePanel().drop(invalid);
            // The notice runs its own modal loop before the next AE idle.
            if (!SetTimer(mainWindow(basic),UINT_PTR(this),50,[](HWND owner,UINT,UINT_PTR id,DWORD) {
                auto w=GetLastActivePopup(owner);
                if (!w || GetWindow(w,GW_OWNER)!=owner || !IsWindowVisible(w)) return;
                wchar_t title[64]{},body[512]{};
                GetWindowTextW(w,title,64);
                if (!wcsstr(title,L"导入动画失败") && !wcsstr(title,L"Animation import failed")) return;
                GetDlgItemTextW(w,50,body,512);
                reinterpret_cast<Run*>(id)->jsonNotice=wcsstr(body,L"JSON") && wcsstr(body,L".spine") && !wcsstr(body,L"ordinary.json");
                KillTimer(owner,id);
                SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
            })) throw std::runtime_error("Cannot watch JSON notice");
            return;
        }
        if (state==140) {
            if (!jsonNotice && ++frameWaits<5) return;
            KillTimer(mainWindow(basic),UINT_PTR(this));
            if (!jsonNotice) throw std::runtime_error("Missing wrong JSON notice");
            if (beforeJsonDrop!=script("return app.project.numItems;") || script("return app.project.activeItem.numLayers;")!="0")
                throw std::runtime_error("Invalid skeleton modified the project");
            trace("Wrong JSON notice dismissed without adding footage or layers");
            auto dir=out/L"素材";
            layerId=importAsset(h,dir/"spineboy-pro.skel",nullptr,true);
            trace("binary imported");
            importAsset(h,dir/"spineboy-pro.json",nullptr,true);
            trace("json imported");
            importAsset(h,dir/"spineboy-pro.json",nullptr,true);
            trace("repeat imported");
            ++state;
        } else if (state==141) {
            trace(script(R"JS(
                var c=app.project.activeItem,a=[],n=0,pre=0;
                for (var i=1;i<=app.project.numItems;i++){
                    var x=app.project.item(i);
                    if(x instanceof FootageItem && x.file){
                        if(!x.usedIn.length) throw Error('unreferenced footage');
                        n++;a.push(x.file.name+':'+x.usedIn.length);
                    }
                    if(x instanceof CompItem && x!=c){pre++;a.push(x.name+'@'+x.numLayers);}
                }
                if (n!=4 || pre!=2 || c.numLayers!=3) throw Error('native item count');
                return n+' '+pre+' '+a.join(',');
            )JS"));
            auto fx=Instance::find(h,Comp(h).find(layerId));
            refreshMedia(h.basic,h.id,MediaScan::force);
            auto b=fx->read();
            auto media=projectMedia(b.media).value();
            trace(media.file.u8string()+" atlas="+media.links.atlas.u8string()+" textures="+std::to_string(media.links.images.size()));
            if (media.links.images.empty() || media.links.atlas.empty()) throw std::runtime_error("media missing");
            trace(script(R"JS(
                var c=app.project.activeItem;
                app.project.save();
                c.saveFrameToPng(.5,new File($.getenv("SAE_QA_OUT")+"/original.png"));
                return "saved";
            )JS"));
            ++state;
        } else if (state==143) {
            refreshMedia(h.basic,h.id,MediaScan::force);
            Comp comp(h);
            for (int i=0;i<3;++i) {
                AEGP_LayerH layer=nullptr;
                SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(comp.comp,i,&layer));
                auto fx=Instance::find(h,layer);
                if (!fx) throw std::runtime_error("missing layer");
                auto b=fx->read();
                auto source=sourceFor(h,b);
                auto& a=source->asset();
                trace(a.path.u8string()+" "+a.atlas.u8string());
                if (a.path.u8string().find("Collected")==std::string::npos || !source->rig().missing.empty())
                    throw std::runtime_error("missing media");
            }
            trace(script("var c=app.project.activeItem;c.saveFrameToPng(.5,new File($.getenv('SAE_QA_OUT')+'/collected.png'));return 'rendered';"));
            ++state;
        } else if (state==144) {
            if (!fs::exists(out/"collected.png")) throw std::runtime_error("Missing collected render");
            trace(script(R"JS(
                for(var i=1;i<=app.project.numItems;i++){
                    var f=app.project.item(i);
                    if(f instanceof FootageItem && f.file && f.file.name=='spineboy.png'){
                        f.replace(new File($.getenv('SAE_QA_OUT')+'/replacement.png'));
                        return 'replaced in project';
                    }
                }
                throw Error('no texture');
            )JS"));
            ++state;
        } else if (state==145) {
            refreshMedia(h.basic,h.id,MediaScan::force);
            AEGP_LayerH layer=nullptr;
            SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(Comp(h).comp,0,&layer));
            auto fx=Instance::find(h,layer);
            auto source=sourceFor(h,fx->read());
            if (source->asset().textures.at(0).path!=out/"replacement.png")
                throw std::runtime_error("wrong texture path");
            trace(script("app.project.activeItem.saveFrameToPng(.5,new File($.getenv('SAE_QA_OUT')+'/replaced.png'));return 'replacement render';"));
            ++state;
        } else if (state==146) {
            trace(script("app.project.activeItem.layer(1).source.layer('Skeleton').remove();return 'removed skeleton reference';"));
            bool missing=false;
            manageFiles(h,Command::checkFiles,{},[&](const std::wstring& report,bool){
                missing=report.find(L"缺少 AE 骨架素材")!=std::wstring::npos;
                return false;
            });
            if (!missing) throw std::runtime_error("Deleted reference reported healthy");
            trace("PASS");state=99;
        } else if (state==142) {
            if (_wgetenv(L"SAE_QA_COLLECT")) {
                trace("Collect Files");
                script("app.endSuppressDialogs(false);app.executeCommand(2482);app.beginSuppressDialogs();");
            }
            trace("PASS");state=99;
        }
    }
    int directJsonLayer=0,directSkelLayer=0;
    void directMode(project::Session& h) {
        using namespace project;
        auto dir=out/L"素材";
        auto accept=[](const std::wstring&,bool confirm){return confirm;};
        if (state==340) {
            script("app.project.activeItem.layer(1).remove();");
            directSkelLayer=importAsset(h,dir/"spineboy-pro.skel",nullptr,false);
            directJsonLayer=importAsset(h,dir/"spineboy-pro.json",nullptr,false);
            trace(script(R"JS(
                var c=app.project.activeItem,files=0,solids=0,pre=0;
                for (var i=1;i<=app.project.numItems;i++){
                    var x=app.project.item(i);
                    if(x instanceof FootageItem){
                        if(x.file) files++;
                        else if(x.comment=='SpineAE solid') solids++;
                    }
                    if(x instanceof CompItem && x!=c) pre++;
                }
                if (files!=0 || solids!=1 || pre!=0 || c.numLayers!=2)
                    throw Error('direct mode count '+files+'/'+solids+'/'+pre+'/'+c.numLayers);
                return 'direct solids='+solids+' files='+files;
            )JS"));
            Comp comp(h);
            auto jsonFx=Instance::find(h,comp.find(directJsonLayer));
            auto skelFx=Instance::find(h,comp.find(directSkelLayer));
            if (!jsonFx || !skelFx || !jsonFx->read().media.empty() || !skelFx->read().media.empty())
                throw std::runtime_error("Expected empty media in direct mode");
            { Undo undo(h,"QA"); jsonFx->number(Scale,36); skelFx->number(Scale,36); skelFx->number(X,-120); jsonFx->number(X,120); }
            auto rig=sourceFor(h,jsonFx->read())->rig();
            split(*jsonFx,{Part{{rig.slots.at(rig.slots.size()/2).name}}});
            auto info=inspectSlotTexture(*jsonFx,rig.slots.back().name);
            createReplacementComp(*jsonFx,info.slotName,std::max(32,info.origWidth),std::max(32,info.origHeight),
                                  info.regionName,true,SA_INHERIT,false);
            bool sawUnimported=false;
            manageFiles(h,Command::checkFiles,{},[&](const std::wstring& report,bool confirm){
                sawUnimported=!confirm && (report.find(L"未导入 AE")!=std::wstring::npos || report.find(L"not in AE")!=std::wstring::npos);
                return false;
            });
            if (!sawUnimported) throw std::runtime_error("checkFiles did not flag unimported direct assets");
            trace("direct checkFiles ok");
            trace(script("app.project.activeItem.saveFrameToPng(0.2,new File($.getenv('SAE_QA_OUT')+'/direct_before.png'));return 'before';"));
            ++state;
        } else if (state==341) {
            auto file=out/"direct_before.png";
            if (!fs::exists(file) || !fs::file_size(file)) {
                if (++frameWaits>10) throw std::runtime_error("Missing direct_before.png");
                return;
            }
            frameWaits=0;
            bool sawPending=false;
            int updated=manageFiles(h,Command::collectFiles,{},[&](const std::wstring& report,bool confirm){
                sawPending=confirm && (report.find(L"待导入 AE")!=std::wstring::npos || report.find(L"To import")!=std::wstring::npos);
                return confirm;
            });
            if (!sawPending || updated!=3) throw std::runtime_error("collectFiles count "+std::to_string(updated));
            trace("collectFiles updated "+std::to_string(updated));
            trace(script(R"JS(
                var files=0,mediaComps=0;
                for (var i=1;i<=app.project.numItems;i++){
                    var x=app.project.item(i);
                    if(x instanceof FootageItem && x.file) files++;
                    if(x instanceof CompItem && x.comment && x.comment.indexOf('SpineAE/')===0) mediaComps++;
                }
                if (files!=4 || mediaComps!=2) throw Error('collected items '+files+'/'+mediaComps);
                return 'collected files='+files+' pre='+mediaComps;
            )JS"));
            Comp comp(h);
            auto jsonFx=Instance::find(h,comp.find(directJsonLayer));
            auto skelFx=Instance::find(h,comp.find(directSkelLayer));
            auto jb=jsonFx->read(),sb=skelFx->read();
            if (jb.media.empty() || sb.media.empty()) throw std::runtime_error("Media still empty after collect");
            auto childFx=Instance::find(h,comp.find(jb.parts.at(0).layer));
            if (!childFx || childFx->read().media!=jb.media) throw std::runtime_error("Split child media not synced");
            int repeat=manageFiles(h,Command::collectFiles,{},accept);
            if (repeat!=0) throw std::runtime_error("Second collectFiles should be a no-op");
            ++state;
        } else if (state==342) {
            trace(script("app.project.activeItem.saveFrameToPng(0.2,new File($.getenv('SAE_QA_OUT')+'/direct_after.png'));return 'after';"));
            ++state;
        } else if (state==343) {
            auto file=out/"direct_after.png";
            if (!fs::exists(file) || !fs::file_size(file)) {
                if (++frameWaits>10) throw std::runtime_error("Missing direct_after.png");
                return;
            }
            frameWaits=0;
            Suite<AEGP_CommandSuite1> commands(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            SAE_CHECK(commands->AEGP_DoCommand(16)); // Undo collectFiles
            ++state;
        } else if (state==344) {
            Comp comp(h);
            auto jsonFx=Instance::find(h,comp.find(directJsonLayer));
            auto skelFx=Instance::find(h,comp.find(directSkelLayer));
            if (!jsonFx->read().media.empty() || !skelFx->read().media.empty())
                throw std::runtime_error("Undo did not restore direct mode");
            trace(script("app.project.activeItem.saveFrameToPng(0.2,new File($.getenv('SAE_QA_OUT')+'/direct_undo.png'));return 'undo';"));
            ++state;
        } else if (state==345) {
            auto file=out/"direct_undo.png";
            if (!fs::exists(file) || !fs::file_size(file)) {
                if (++frameWaits>10) throw std::runtime_error("Missing direct_undo.png");
                return;
            }
            frameWaits=0;
            Suite<AEGP_CommandSuite1> commands(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            SAE_CHECK(commands->AEGP_DoCommand(2035)); // Redo collectFiles
            ++state;
        } else if (state==346) {
            Comp comp(h);
            auto jsonFx=Instance::find(h,comp.find(directJsonLayer));
            if (jsonFx->read().media.empty()) throw std::runtime_error("Redo did not restore media");
            trace(script("app.project.activeItem.saveFrameToPng(0.2,new File($.getenv('SAE_QA_OUT')+'/direct_redo.png'));return 'redo';"));
            ++state;
        } else if (state==347) {
            auto file=out/"direct_redo.png";
            if (!fs::exists(file) || !fs::file_size(file)) {
                if (++frameWaits>10) throw std::runtime_error("Missing direct_redo.png");
                return;
            }
            frameWaits=0;
            Comp comp(h);
            auto jsonFx=Instance::find(h,comp.find(directJsonLayer));
            // Replace with importToAE=false should detach back to the reusable solid.
            auto keep=[](const fs::path&,const fs::path&){return ReplaceMode::keep;};
            if (!replaceFile(*jsonFx,dir/"spineboy-pro.json",keep,{},false))
                throw std::runtime_error("Direct replace failed");
            auto detached=jsonFx->read();
            auto childFx=Instance::find(h,comp.find(detached.parts.at(0).layer));
            if (!detached.media.empty() || !childFx || !childFx->read().media.empty())
                throw std::runtime_error("Replace did not detach media");
            // Reload in direct mode must stay unimported and pick up disk edits.
            extend(dir/"spineboy-pro.json");
            if (!reload(*jsonFx)) throw std::runtime_error("Direct reload failed");
            auto reloaded=jsonFx->read();
            if (!reloaded.media.empty() || reloaded.id("qa_new")<=0)
                throw std::runtime_error("Direct reload did not keep direct mode or load new action");
            trace("detach and direct reload ok");
            trace("PASS");state=99;
        }
    }
    void parentBake(project::Instance& fx,const Link& link) {
        using namespace project;
        auto& h=fx.host;
        Comp comp(h,fx.layer);
        auto layer=comp.find(link.layer);
        auto pose=[&](double seconds) {
            auto t=ticks(seconds);
            A_Matrix4 m{};
            SAE_CHECK(h.layers->AEGP_GetLayerToWorldXform(layer,&t,&m));
            return m;
        };
        std::vector<A_Matrix4> before;
        for (int i=0;i<60;++i) before.push_back(pose(i/30.));
        auto verify=[&] {
            if (!attached(comp,link) || bake(fx,{link.target},{},true)!=1) throw std::runtime_error("Lost baked link");
            for (int i=0;i<60;++i) {
                auto after=pose(i/30.);
                for (int r:{3,0,1}) for (int j=0;j<3;++j)
                    if (std::abs(before[i].mat[r][j]-after.mat[r][j])>.002)
                        throw std::runtime_error("Rebake mismatch "+std::to_string(i)+" row "+std::to_string(r)+" col "+
                            std::to_string(j)+" "+std::to_string(before[i].mat[r][j])+" to "+std::to_string(after.mat[r][j]));
            }
        };
        comp.select(layer);
        script("var c=app.project.activeItem,l=c.selectedLayers[0],p=c.layers.addNull();"
               "p.threeDLayer=l.threeDLayer;p.name='QA parent';p.anchorPoint.setValue([21,39,0]);"
               "p.position.setValueAtTime(0,[127,64,32]);p.position.setValueAtTime(2,[60,100,80]);"
               "p.rotation.setValueAtTime(0,35);p.rotation.setValueAtTime(2,-45);p.scale.setValue([70,70,100]);l.parent=p;");
        verify();
        script("app.project.activeItem.layer('QA parent').remove();");
        verify();
        trace("Rebaked under animated parent and detached");
    }
    std::chrono::steady_clock::time_point dropStart,openStart;
    bool resumePreview=false;
    void playbackTest(project::Session& h) {
        using namespace project;
        using Clock=std::chrono::steady_clock;
        bool cold=scene=="playback-open";
        auto file=_wgetenv(L"SAE_QA_ASSET");
        auto second=_wgetenv(L"SAE_QA_SECOND");
        const auto fps=getenv("SAE_QA_FPS")?std::stoi(getenv("SAE_QA_FPS")):30;
        if (!file || !*file) throw std::runtime_error("Set SAE_QA_ASSET to a skeleton");
        auto ms=[](auto since){return std::chrono::duration<double,std::milli>(Clock::now()-since).count();};
        if (state==152) {
            // A viewer preview between the drops can race the synchronous checkout
            // or cache the frame before the two layers have been positioned.
            if (second && *second)
                resumePreview=script("if(app.disableRendering)return 'off';app.disableRendering=true;return 'paused';")=="paused";
            script("var c=app.project.activeItem;c.layer(1).remove();c.width=1920;c.height=1080;c.duration=12;"
                   "c.frameRate="+std::to_string(fps)+";"
                   "if($.getenv('SAE_QA_4K')=='1'){c.width=3840;c.height=2160;}"
                   "app.project.bitsPerChannel=8;app.project.workingSpace='';");
            dropStart=Clock::now();
            NativePanel().drop(file);
            ++state;
            return;
        }
        if (state==154) {
            if (!cold) script("app.project.save();app.project.close(CloseOptions.DO_NOT_SAVE_CHANGES);");
            openStart=Clock::now();
            trace(script("app.open(new File($.getenv('SAE_QA_OUT')+'/check.aep'));"
                         "for(var i=1;i<=app.project.numItems;i++){var c=app.project.item(i);"
                         "if(c instanceof CompItem && c.name=='QA'){c.openInViewer();return 'reopened';}}"
                         "throw Error('Missing playback comp');"));
            trace("open_ms "+std::to_string(ms(openStart)));
            ++state;
            return;
        }
        bool reopened=state==155;
        if (!reopened) {
            // The panel processes drops on its own idle hook.
            A_long count=0;
            SAE_CHECK(h.layers->AEGP_GetCompNumLayers(Comp(h).comp,&count));
            if (count<(layerId?2:1)) {
                if (++frameWaits>8) throw std::runtime_error("Missing playback import");
                return;
            }
        }
        if (cold) {
            AEGP_LayerH first=nullptr;
            auto comp=Comp(h);
            A_long count=0;
            SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp.comp,&count));
            SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(comp.comp,count-1,&first));
            layerId=h.layerId(first);
        }
        AEGP_LayerH master=nullptr;
        if (layerId) master=Comp(h).find(layerId);
        else SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(Comp(h).comp,0,&master));
        auto fx=Instance::find(h,master);
        if (!fx) throw std::runtime_error("Missing playback layer");
        if (reopened) {
            refreshMedia(basic,id,MediaScan::force);
            auto media=projectMedia(fx->read().media);
            if (!media || !fs::equivalent(media->file,file)) throw std::runtime_error("Lost skeleton link");
        } else {
            trace("drop_to_layer_ms "+std::to_string(ms(dropStart)));
            if (second && *second && !layerId) {
                layerId=h.layerId(fx->layer);
                NativePanel().drop(second);
                return;
            }
            layerId=h.layerId(fx->layer);
            if (second && *second) {
                // Independent sources with offset action clocks, both visible.
                trace(script("var c=app.project.activeItem;if(c.numLayers!=2)throw Error('Missing second layer');"
                             "c.layer(1).position.setValue([.25*c.width,c.height/2]);"
                             "c.layer(2).position.setValue([.75*c.width,c.height/2]);"
                             "c.layer(1).startTime=-.8;return 'paired';"));
            }
            if (auto scale=getenv("SAE_QA_SCALE")) {
                Undo undo(h,"QA");
                fx->number(Scale,std::stod(scale));
            }
            if (getenv("SAE_QA_STATIC")) {
                Undo undo(h,"QA still");
                fx->number(Rate,0);
            }
            if (getenv("SAE_QA_RATE_KEYS")) {
                Undo undo(h,"QA rate keys");
                auto& rate=fx->stream(Rate);
                rate.setKey(ticks(-.25),scalar(50));
                rate.setKey(ticks(.4),scalar(125));
                rate.setKey(ticks(1.0),scalar(75));
            }
            if (auto value=getenv("SAE_QA_SPLITS")) {
                auto source=sourceFor(h,fx->read());
                const auto& slots=source->rig().slots;
                int count=std::stoi(value);
                if (count<0 || size_t(count)>=slots.size()) throw std::runtime_error("Invalid split count");
                Parts parts;
                for (int i=1;i<=count;++i) parts.push_back({{slots[i*slots.size()/(count+1)].name}});
                auto start=Clock::now();
                if (!parts.empty()) split(*fx,std::move(parts));
                trace("split_layers "+std::to_string(count+1)+" setup_ms "+std::to_string(ms(start)));
            }
            if (auto bone=getenv("SAE_QA_BONE")) {
                if (bindBones(*fx,{bone})!=1) throw std::runtime_error("No playback control");
                auto null=Comp(h).find(fx->read().boneDrivers.at(0).layer);
                Stream position(h,null,AEGP_LayerStream_POSITION);
                auto p=Value(h,position,ticks(0)).data.val;
                position.setKey(ticks(0),p);
                p.three_d.x+=80;
                position.setKey(ticks(1),p);
                trace("animated controller");
            }
            trace("drop_to_checkout_ms "+std::to_string(ms(dropStart)));
            trace("scale_percent "+std::to_string(fx->value(Scale,0)));
        }
        Suite<AEGP_RenderOptionsSuite4> opts(basic,kAEGPRenderOptionsSuite,kAEGPRenderOptionsSuiteVersion4);
        Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
        Suite<AEGP_WorldSuite3> worlds(basic,kAEGPWorldSuite,kAEGPWorldSuiteVersion3);
        AEGP_RenderOptionsH o=nullptr;
        SAE_CHECK(opts->AEGP_NewFromItem(id,h.activeCompItem(),&o));
        try {
            SAE_CHECK(opts->AEGP_SetWorldType(o,AEGP_WorldType_8));
            if (getenv("SAE_QA_HALF")) SAE_CHECK(opts->AEGP_SetDownsampleFactor(o,2,2));
            std::ofstream times(out/(cold?"cold.tsv":reopened?"reopened.tsv":"playback.tsv"));
            int count=reopened && !cold?1:getenv("SAE_QA_FRAMES")?std::stoi(getenv("SAE_QA_FRAMES")):240;
            for (int i=0;i<count;++i) {
                SAE_CHECK(opts->AEGP_SetTime(o,{i,A_u_long(fps)}));
                AEGP_FrameReceiptH frame=nullptr;
                auto begin=Clock::now();
                SAE_CHECK(render->AEGP_RenderAndCheckoutFrame(o,nullptr,nullptr,&frame));
                double checkoutMs=ms(begin);
                if (!i) trace(std::string(reopened?"open_to_frame_ms ":"drop_to_frame_ms ")+
                              std::to_string(ms(reopened?openStart:dropStart)));
                AEGP_WorldH world=nullptr;
                PF_Pixel8* data=nullptr;
                A_u_long stride=0;
                uint64_t hash=0;
                std::vector<uint8_t> pixels;
                A_long w=0,height=0;
                try {
                    SAE_CHECK(render->AEGP_GetReceiptWorld(frame,&world));
                    SAE_CHECK(worlds->AEGP_GetBaseAddr8(world,&data));
                    SAE_CHECK(worlds->AEGP_GetRowBytes(world,&stride));
                    SAE_CHECK(worlds->AEGP_GetSize(world,&w,&height));
                    if (!i) {
                        trace("resolution "+std::to_string(w)+"x"+std::to_string(height));
                        int factor=getenv("SAE_QA_HALF")?2:1;
                        if (getenv("SAE_QA_4K") && (w*factor!=3840 || height*factor!=2160))
                            throw std::runtime_error("Unexpected playback resolution");
                    }
                    if (!reopened && !i && getenv("SAE_QA_SPLITS")) {
                        pixels.resize(size_t(w)*height*4);
                        for (int y=0;y<height;++y) {
                            auto row=reinterpret_cast<const PF_Pixel8*>(reinterpret_cast<const uint8_t*>(data)+size_t(y)*stride);
                            for (int x=0;x<w;++x) {
                                auto p=pixels.data()+4*(size_t(y)*w+x);
                                p[0]=row[x].red;p[1]=row[x].green;p[2]=row[x].blue;p[3]=row[x].alpha;
                            }
                        }
                    }
                    if (getenv("SAE_QA_FULL_HASH")) {
                        // Check all four channels, excluding any alignment bytes at the end of a row.
                        for (int y=0;y<height;++y) {
                            auto row=reinterpret_cast<const unsigned char*>(data)+size_t(y)*stride;
                            for (int x=0;x<w;++x) {
                                uint32_t pixel;
                                std::memcpy(&pixel,row+4*x,sizeof(pixel));
                                hash=(hash^pixel)*1099511628211ull;
                            }
                        }
                    } else {
                        for (int y=0;y<height;y+=11) {
                            auto row=reinterpret_cast<const unsigned char*>(data)+size_t(y)*stride;
                            for (int x=0;x<w;x+=11) for (int k=0;k<4;++k) hash=hash*131+row[4*x+k];
                        }
                    }
                } catch (...) {render->AEGP_CheckinFrame(frame);throw;}
                SAE_CHECK(render->AEGP_CheckinFrame(frame));
                times<<i<<'\t'<<checkoutMs<<'\t'<<hash<<std::endl;
                if (!pixels.empty()) writePng(out/"preview.png",w,height,pixels.data());
                if (!hash) throw std::runtime_error("Empty preview");
            }
        } catch (...) {opts->AEGP_Dispose(o);throw;}
        opts->AEGP_Dispose(o);
        if (!reopened) { ++state;return; }
        // Check the actual saved dependency after timing the render.
        auto source=boundSource(fx->read());
        if (!source->asset().projectVersion.empty()) {
            trace(script("var c=app.project.activeItem,s=c.layer(c.numLayers).source.layer('Skeleton').source;"
                         "if(!s.file||s.useProxy)throw Error('Spine project footage');"
                         "return 'original Spine project';"));
        } else if (!source->asset().header.binary) {
            trace(script("var c=app.project.activeItem,s=c.layer(c.numLayers).source.layer('Skeleton').source;"
                         "if(!s.file||!s.useProxy||!(s.proxySource instanceof SolidSource))throw Error('JSON proxy');"
                         "return 'solid proxy with original skeleton';"));
        }
        trace("PASS");state=99;
    }
    void transformTest(project::Session& h) {
        using namespace project;
        if (state==150) {
            script("app.project.activeItem.layer(1).remove();");
            layerId=importAsset(h,out/L"素材/spineboy-pro.json");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            { Undo undo(h,"QA transform"); fx->number(Scale,36); }
            auto rot=std::to_string(Rotation);
            auto setFlip=[&](int mask) {
                Undo undo(h,"QA flip");
                auto b=fx->read();
                b.range(0,0,{0,-1,mask});
                fx->write(b);
            };
            auto capture=[&](const char* backend) {
                auto save=[&](const char* name) {
                    script(std::string("app.project.activeItem.saveFrameToPng(.2,new File($.getenv('SAE_QA_OUT')+'/t_")+
                           name+"_"+backend+".png'));");
                };
                save("base");
                setFlip(1); save("flipx");
                setFlip(2); save("flipy");
                setFlip(0);
                script("app.project.activeItem.layer(1).effect('SpineAE')("+rot+").setValue(45);");
                save("rot45");
                script("app.project.activeItem.layer(1).effect('SpineAE')("+rot+").setValue(0);");
            };
            trace(script(
                "var c=app.project.activeItem,l=c.layer(1),e=l.effect('SpineAE'),info=[];"
                "for (var i="+std::to_string(X)+";i<="+std::to_string(Expand)+";i++) info.push(i+':'+e(i).name+'='+e(i).value);"
                "return info.join(' | ');"));
            capture("gpu");
            script("app.project.gpuAccelType=GpuAccelType.SOFTWARE;");
            capture("cpu");
            trace("cpu ok");
            ++state;
        } else if (state==151) {
            // Exercise separate composition repaints at a fixed time and resolution.
            constexpr double zooms[]={.3333,.292,.219,.50,.219,.3333};
            if (frameWaits<int(std::size(zooms))) {
                if (!frameWaits) {
                    Comp comp(h);
                    comp.selectEffect(comp.find(layerId));
                    script("var c=app.project.activeItem;c.time=.2;c.resolutionFactor=[1,1];c.openInViewer();");
                }
                Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
                AEGP_TimeStamp before{},after{};
                SAE_CHECK(render->AEGP_GetCurrentTimestamp(&before));
                trace(script("var o=app.activeViewer.views[0].options;o.zoom="+
                             std::to_string(zooms[frameWaits])+";return 'zoom '+o.zoom;"));
                SAE_CHECK(render->AEGP_GetCurrentTimestamp(&after));
                if (std::memcmp(&before,&after,sizeof(before)))
                    throw std::runtime_error("Viewer zoom changed project render state");
                ++frameWaits;
                return;
            }
            for (auto view:{"base","flipx","flipy","rot45"}) for (auto backend:{"gpu","cpu"}) {
                auto png=out/(std::string("t_")+view+"_"+backend+".png");
                if (!fs::exists(png) || !fs::file_size(png)) {
                    if (++frameWaits>45) throw std::runtime_error("Missing frame "+png.filename().string());
                    return;
                }
            }
            trace("PASS");
            state=99;
        }
    }
    void visibility(project::Instance& instance,Param p,bool expected) {
        auto& h=instance.host;
        Suite<AEGP_DynamicStreamSuite4> dynamic(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
        AEGP_DynStreamFlags flags{};
        SAE_CHECK(dynamic->AEGP_GetDynamicStreamFlags(instance.stream(p).ref,&flags));
        if (bool(flags&AEGP_DynStreamFlag_HIDDEN)==expected)
            throw std::runtime_error("Visibility "+std::to_string(p)+" state "+std::to_string(state));
    }
    std::vector<uint8_t> controllerPreviews(project::Session& h) {
        std::vector<uint8_t> result;
        Suite<AEGP_RenderOptionsSuite4> opts(basic,kAEGPRenderOptionsSuite,kAEGPRenderOptionsSuiteVersion4);
        Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
        Suite<AEGP_WorldSuite3> worlds(basic,kAEGPWorldSuite,kAEGPWorldSuiteVersion3);
        AEGP_RenderOptionsH o=nullptr;
        SAE_CHECK(opts->AEGP_NewFromItem(id,h.activeCompItem(),&o));
        try {
            SAE_CHECK(opts->AEGP_SetWorldType(o,AEGP_WorldType_8));
            for (int factor:{2,3,4}) {
                SAE_CHECK(opts->AEGP_SetDownsampleFactor(o,factor,factor));
                AEGP_FrameReceiptH frame=nullptr;
                SAE_CHECK(render->AEGP_RenderAndCheckoutFrame(o,nullptr,nullptr,&frame));
                AEGP_WorldH world=nullptr;
                PF_Pixel8* data=nullptr;
                A_u_long stride=0;
                A_long w=0,height=0;
                try {
                    SAE_CHECK(render->AEGP_GetReceiptWorld(frame,&world));
                    SAE_CHECK(worlds->AEGP_GetBaseAddr8(world,&data));
                    SAE_CHECK(worlds->AEGP_GetRowBytes(world,&stride));
                    SAE_CHECK(worlds->AEGP_GetSize(world,&w,&height));
                    auto start=result.size();
                    for (int y=0;y<height;++y) {
                        auto row=reinterpret_cast<uint8_t*>(data)+size_t(y)*stride;
                        result.insert(result.end(),row,row+w*4);
                    }
                    if (std::none_of(result.begin()+start,result.end(),[](uint8_t v){return v!=0;}))
                        throw std::runtime_error("Empty downsampled frame");
                } catch (...) { render->AEGP_CheckinFrame(frame);throw; }
                SAE_CHECK(render->AEGP_CheckinFrame(frame));
            }
        } catch (...) { opts->AEGP_Dispose(o);throw; }
        opts->AEGP_Dispose(o);
        return result;
    }
    std::string initialControl;
    void controllers(project::Session& h) {
        using namespace project;
        if (state==159) {
            script("app.project.activeItem.layer(1).remove();");
            layerId=importAsset(h,out/"points/all.json");
            ++state;
            return;
        }
        if (state==160) refreshMedia(h.basic,h.id,MediaScan::force);
        auto fx=Instance::find(h,Comp(h).find(layerId));
        if (!fx) throw std::runtime_error("Missing controller source");
        if (state==160) {
            Undo undo(h,"QA init");
            fx->write(fx->read());
        }
        auto visibility=[&](Param p,bool expected){this->visibility(*fx,p,expected);};
        if (state==160) {
            for (auto p:{ControlGroup,BoneGroup,IkGroup,SliderGroup,PathGroup,TransformGroup,
                         BoneSlot0,IkSlot0,SliderSlot0,PathSlot0,TransformSlot0,IkMix0,IkMode0,Slider0,BoneMix0,BoneMode0,boneMixParam(31)})
                visibility(p,false);
        }
        if (state==161) bindBones(*fx,{"all"});
        if (state==162) {
            visibility(ControlGroup,true);
            auto before=fx->world(BonePos0,0);
            script("var n=app.project.activeItem.layer(1);n.name='renamed';n.parent.effect(1).name='custom FX';");
            auto after=fx->world(BonePos0,0);
            if (before.z<-900000 || after.z<-900000 || before.x!=after.x || before.y!=after.y)
                throw std::runtime_error("Renamed control failed");
            script("app.project.activeItem.layer(1).parent.effect(1).name='SpineAE';");
            visibility(BoneGroup,true);
            visibility(BoneSlot0,true);
            visibility(boneLayout.group(1),false);
            visibility(IkGroup,false);
            visibility(BoneMix0,true);
            visibility(BoneMode0,true);
            visibility(boneMixParam(1),false);
            visibility(boneMixParam(31),false);
            Comp(h).select(fx->layer);
            NativePanel panel;
            panel.click(Control::Bones);
            trace("Repeated clicks on bone control badge");
            panel.clickControlBadge(L"all");
        }
        if (state==163) {
            if (h.layerId(h.selected())!=fx->read().boneDrivers.at(0).layer)
                throw std::runtime_error("Control badge failed to select the null");
            trace("Control badge selected the correct null");
            Undo undo(h,"QA placement");
            fx->number(X,18);fx->number(Y,-12);fx->number(Scale,125);
            fx->number(Rotation,39);
            auto b=fx->read();b.range(0,0,{0,-1,2});fx->write(b);
        }
        if (state==164) {
            script("app.project.activeItem.layer(1).remove();");
            if (fx->read().boneDrivers.at(0).layer) throw std::runtime_error("Deleted control still linked");
            auto disconnected=controllerPreviews(h);
            unbindBones(*fx,{"all"});
            if (controllerPreviews(h)!=disconnected) throw std::runtime_error("Deleted null changed preview");
            trace("deleted null matched unbound frames at 1/2, 1/3 and 1/4");
            visibility(BoneGroup,false);
            visibility(BoneSlot0,false);
            visibility(BoneMix0,false);
            visibility(BoneMode0,false);
            visibility(ControlGroup,false);
        }
        if (state==165) bindBones(*fx,{"all"});
        if (state==166) {
            auto control=fx->read().boneDrivers.front().layer;
            if (!picking) {
                NativePanel panel;
                panel.click(Control::Bones);
                { Undo undo(h,"QA");fx->number(ShowBones,1); }
                effectCommand(ShowBones);
                auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
                auto picker=reinterpret_cast<PickPanel*>(SendMessageW(receiver,pickMessage,0,layerId));
                if (!picker) throw std::runtime_error("Gizmo activation");
                if (!held && !cancelled) {
                    if (!picker->localAxes) throw std::runtime_error("Default local axes");
                    panel.click(Control::BoneAxes);
                    if (picker->localAxes) throw std::runtime_error("World axes");
                    panel.click(Control::BoneAxes);
                    if (!picker->localAxes) throw std::runtime_error("Local axes");
                    trace("panel toggled local and world axes");
                }
                picker->picked({{"all"}},false);
                BoneEdit move{Grip::move,control,fx->current(),{0,0},{50,0}};
                if (!held && !cancelled) {
                    auto blocked=[&](const char* code) {
                        script(code);
                        if (picker->canEditBone(move)) throw std::runtime_error("Unexpected writable position");
                    };
                    blocked("app.project.activeItem.layer(1).locked=true;");
                    blocked("var n=app.project.activeItem.layer(1);n.locked=false;n.transform.position.expression='value';");
                    blocked("var p=app.project.activeItem.layer(1).transform.position;p.expression='';p.dimensionsSeparated=true;");
                    script("app.project.activeItem.layer(1).transform.position.dimensionsSeparated=false;");
                    if (!picker->canEditBone(move)) throw std::runtime_error("Writable position rejected");
                    trace("gizmo preflight rejected lock, expression and separated dimensions");
                }
                if (!cancelled) {
                    if (!held || held->change.to.x<move.to.x) {
                        if (!held) move.to.x=20;
                        held=picker->previewBone(move);
                        if (!held) throw std::runtime_error("Gizmo preview");
                    } else {
                        held.reset();
                        cancelled=true;
                    }
                    // This test drives the panel directly, outside the host's PF_Event invalidation.
                    bool first=held && held->change.to.x==20;
                    { Undo undo(h,"QA");fx->number(ShowNames,first?1:0);fx->number(ShowPoints,held?1:0); }
                    script("var c=app.project.activeItem;"
                           "c.saveFrameToPng(c.time,new File($.getenv('SAE_QA_OUT')+'/ctrl"+
                           std::string(first?"Moving":held?"Held":"Cancel")+".png'));");
                    return;
                }
                picker->editBone(move);
                picking=true;
                return;
            }
            auto layer=Comp(h).find(control);
            auto value=Value(h,Stream(h,layer,AEGP_LayerStream_POSITION),ticks(0)).data.val.two_d;
            if (std::abs(value.x-388)>.01 || std::abs(value.y-168)>.01)
                throw std::runtime_error("Drag result "+std::to_string(value.x)+" "+std::to_string(value.y));
            NativePanel().actionKey(VK_ESCAPE);
            trace("moved control using gizmo");
        }
        if (state==167) {
            trace(script("var c=app.project.activeItem,n=c.layer(1),g=n.parent,p=c.layers.addNull();"
                         "p.name='custom';p.parent=g;n.parent=p;return 'inserted';"));
        }
        if (state==168) {
            trace(script("var p=app.project.activeItem.layer(1).transform.position;"
                         "var v=p.value;v[0]+=60;p.setValueAtTime(0,v);return 'parent moved';"));
        }
        if (state==169) {
            trace(script("var c=app.project.activeItem,p=c.layer(1),n=c.layer(2);"
                         "var outside=c.layers.addNull();n.parent=outside;return 'outside';"));
        }
        if (state==170) {
            trace(script("var t=app.project.activeItem.layer(1).transform;"
                         "t.rotation.setValue(30);t.scale.setValue([85,85]);return 'parent rotated';"));
        }
        if (state==172) {
            auto control=fx->read().boneDrivers.front().layer;
            Stream position(h,Comp(h).find(control),AEGP_LayerStream_POSITION);
            auto before=Value(h,position,ticks(0)).data.val.two_d;
            editBone(*fx,"all",{Grip::move,control,fx->current(),{0,0},{34,0}});
            auto after=Value(h,position,ticks(0)).data.val.two_d;
            if (std::abs(after.x-before.x-40*std::cos(3.14159265/6))>.001 || std::abs(after.y-before.y+20)>.001)
                throw std::runtime_error("Gizmo parent conversion "+std::to_string(after.x-before.x)+" "+std::to_string(after.y-before.y));
            trace("gizmo movement through rotated parent");
        }
        if (state==176) {
            std::vector<std::string> names={"all","control1"};
            for (size_t i=1;i<=boneDriverSlots;++i) names.push_back("control"+std::to_string(i));
            bool full=false;
            try { bindBones(*fx,names); }
            catch (const std::runtime_error& e) { full=std::string(e.what()).find(std::to_string(boneDriverSlots))!=std::string::npos; }
            if (!full || fx->read().boneDrivers.size()!=1) throw std::runtime_error("Controller preflight");
            script("if(app.project.activeItem.numLayers!=4)throw Error('Partial batch');");
            names.pop_back();
            if (bindBones(*fx,names)!=31) throw std::runtime_error("Wrong batch size");
            script("var c=app.project.activeItem;if(c.numLayers!=35||c.selectedLayers.length!=31)"
                   "throw Error('Created '+c.numLayers+' selected '+c.selectedLayers.length);");
            selectBoneControls(*fx,{"all","control31","all"});
            script("if(app.project.activeItem.selectedLayers.length!=2)throw Error('Selection');");
            visibility(ControlGroup,true);
            visibility(boneMixParam(31),true);
            visibility(boneLayout.group(31),true);
            visibility(boneModeParam(31),true);
            script("var c=app.project.activeItem,p=c.layer(1).transform.position;"
                   "var v=p.value;v[0]+=60;p.setValue(v);"
                   "c.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/ctrl176.png'));");
            unbindBones(*fx,{"control8"});
            visibility(boneLayout.group(8),false);
            visibility(boneMixParam(8),false);
            visibility(boneModeParam(8),false);
            visibility(ControlGroup,true);
            trace("32 controls, freed slot 9");
            auto drivers=fx->read().boneDrivers;
            for (int index:{1,1,30,0,0}) {
                auto& driver=drivers.at(index);
                selectBoneControls(*fx,{driver.bone});
                if (h.layerId(h.selected())!=driver.layer) throw std::runtime_error("Repeated control selection");
            }
            ++state;return;
        }
        if (state==177) {
            fx.reset();
            script("app.project.save(new File($.getenv('SAE_QA_OUT')+'/controls.aep'));");
            ++state;return;
        }
        if (state==178) {
            fx.reset();
            script("var f=app.project.file;app.project.close(CloseOptions.DO_NOT_SAVE_CHANGES);app.open(f);"
                   "for(var i=1;i<=app.project.numItems;i++){var c=app.project.item(i);"
                   "if(c instanceof CompItem&&c.name=='QA'){c.openInViewer();return 'open';}}throw Error('comp');");
            ++state;return;
        }
        if (state==179) {
            visibility(ControlGroup,true);
            visibility(boneModeParam(31),true);
            visibility(boneMixParam(8),false);
            if (bindBones(*fx,{"control32"})!=1 || fx->read().boneDrivers.back().slot!=8) throw std::runtime_error("Slot reuse");
            visibility(boneMixParam(8),true);
            ++state;return;
        }
        if (state==180 || state==181) {
            if (state==181) visibility(boneMixParam(8),false);
            fx.reset();
            script(state==180?"app.executeCommand(16);":"app.executeCommand(2035);");
            ++state;return;
        }
        auto batchControl=[&] {
            for (auto& d:fx->read().boneDrivers) if (d.bone=="control1") return Comp(h).find(d.layer);
            throw std::runtime_error("Missing batch control");
        };
        if (state==182) {
            visibility(boneMixParam(8),true);
            {
                Undo undo(h,"QA");
                Stream pos(h,batchControl(),AEGP_LayerStream_POSITION);
                pos.setKey(ticks(0),vector(100,200,0));
                pos.setKey(ticks(1),vector(150,240,0));
            }
            if (unbindBones(*fx,{"control1","control8","control31","control1"})!=2)
                throw std::runtime_error("Batch unbind");
            ++state;return;
        }
        if (state>=183 && state<=188) {
            bool bound=state==184 || state==186 || state==188;
            visibility(boneMixParam(1),bound);
            visibility(boneModeParam(31),bound);
            visibility(boneMixParam(8),true);
            if (fx->read().boneDrivers.size()!=(bound?32u:30u)) throw std::runtime_error("Batch history");
            auto expected=bound?35:33;
            script("if(app.project.activeItem.numLayers!="+std::to_string(expected)+")throw Error('Layer count');");
            if (state==184) {
                Stream pos(h,batchControl(),AEGP_LayerStream_POSITION);
                if (pos.count()!=2 || Value(h,pos,ticks(0)).data.val.two_d.x!=100 ||
                    Value(h,pos,ticks(1)).data.val.two_d.y!=240) throw std::runtime_error("Lost control keys after undo");
                trace("Batch unbind restored null and position keys on undo");
            }
            if (state==188) {
                for (auto slot:{1,31}) if (fx->value(boneModeParam(slot),fx->current())!=SA_BONE_TAKEOVER)
                    throw std::runtime_error("Takeover mode after redo");
                auto control=fx->read().boneDrivers.front().layer;
                auto layer=Comp(h).find(control);
                Stream rot(h,layer,AEGP_LayerStream_ROTATE_Z),scale(h,layer,AEGP_LayerStream_SCALE);
                auto angle=Value(h,rot,ticks(0)).data.val.one_d;
                auto size=Value(h,scale,ticks(0)).data.val.two_d;
                { Undo undo(h,"QA");rot.setKey(ticks(1),scalar(angle)); }
                editBone(*fx,"all",{Grip::rotate,control,fx->current(),{1,0},{0,1}});
                editBone(*fx,"all",{Grip::scale,control,fx->current(),{10,0},{15,0}});
                auto result=Value(h,scale,ticks(0)).data.val.two_d;
                if (rot.count()!=2 || std::abs(Value(h,rot,ticks(0)).data.val.one_d-angle-90)>.001 ||
                    std::abs(Value(h,rot,ticks(1)).data.val.one_d-angle)>.001 || scale.count() ||
                    std::abs(result.x-size.x*1.5)>.001 || std::abs(result.y-size.y*1.5)>.001)
                    throw std::runtime_error("Gizmo rotation key or uniform scale");
                trace("gizmo keyed rotation and static scale");
                editBone(*fx,"all",{Grip::scaleX,control,fx->current(),{1,0},{2,0}});
                auto wider=Value(h,scale,ticks(0)).data.val.two_d;
                if (std::abs(wider.x-result.x*2)>.001 || wider.y!=result.y)
                    throw std::runtime_error("Gizmo X scale changed Y");
                { Undo undo(h,"QA");scale.setKey(ticks(1),vector(wider.x,wider.y,100)); }
                editBone(*fx,"all",{Grip::scaleY,control,fx->current(),{1,0},{.5f,0}});
                auto shorter=Value(h,scale,ticks(0)).data.val.two_d;
                auto next=Value(h,scale,ticks(1)).data.val.two_d;
                if (scale.count()!=2 || shorter.x!=wider.x || std::abs(shorter.y-wider.y*.5)>.001 ||
                    next.x!=wider.x || next.y!=wider.y) throw std::runtime_error("Gizmo Y scale key");
                trace("gizmo independent X scale and keyed Y scale");
                ++state;return;
            }
            if (state==185) bindBones(*fx,{"control1","control31"},SA_BONE_TAKEOVER);
            else {
                fx.reset();
                script(state==183 || state==186?"app.executeCommand(16);":"app.executeCommand(2035);");
            }
            ++state;return;
        }
        if (state==189) {
            Comp(h).select(fx->layer);
            script("app.project.activeItem.selectedLayers[0].duplicate();");
            ++state;return;
        }
        if (state==190) {
            int control=h.layerId(batchControl());
            if (unbindBones(*fx,{"control1"})!=1 || !Comp(h).find(control))
                throw std::runtime_error("Unbind removed shared control");
            trace("Duplicate keeps shared control");
            auto id=fx->read().boneDrivers.front().layer;
            auto nullLayer=Comp(h).find(id);
            Comp(h).select(nullLayer);
            script("var c=app.project.activeItem,n=c.selectedLayers[0],p=c.layers.addNull();"
                   "n.threeDLayer=true;p.threeDLayer=true;p.transform.yRotation.setValue(60);n.parent=p;");
            Stream pos(h,nullLayer,AEGP_LayerStream_POSITION);
            auto before=Value(h,pos,ticks(0)).data.val.three_d;
            editBone(*fx,"all",{Grip::move,id,fx->current(),{0,0},{40,0}});
            auto after=Value(h,pos,ticks(0)).data.val.three_d;
            if (std::abs(after.x-before.x-20)>.001 || std::abs(std::abs(after.z-before.z)-20*std::sqrt(3.))>.001)
                throw std::runtime_error("3D parent dropped Z movement");
            trace("gizmo 3D movement through tilted parent");
            trace("PASS");state=99;return;
        }
        if (state==162 || state==163 || state==165) {
            auto pose=script("var c=app.project.activeItem,n=c.layer(1),t=n.transform;"
                         "if(c.numLayers!=2)throw Error('Extra control layers');"
                         "var e=n.parent.effect('SpineAE');"
                         "if(t.position.expression||t.rotation.expression||t.scale.expression)"
                         "throw Error('Control transforms must be editable');"
                         "var group=e("+std::to_string(BoneSlot0)+"),mode=e("+std::to_string(BoneMode0)+");"
                         "if(group.name!='all'||(mode.name!='控制模式'&&mode.name!='Control Mode')||mode.value!=1)"
                         "throw Error('controller '+group.name+' / '+mode.name);"
                         "return 'controller '+t.position.value.join(',')+' '+t.rotation.value+' '+t.scale.value.join(',')+' '+mode.name;");
            trace(pose);
            if (state==162) initialControl=pose;
            if (state==163 && pose!=initialControl) throw std::runtime_error("Effect moved the control null");
        }
        int frame=state==171?30:state==172?31:state==173?32:state==174?14:0;
        script("app.project.activeItem.saveFrameToPng("+std::to_string(frame)+"/30,new File($.getenv('SAE_QA_OUT')+'/ctrl"+
               std::to_string(state)+".png'));");
        ++state;
    }
    void constraints(project::Session& h) {
        using namespace project;
        if (state==200) {
            script("app.project.activeItem.layer(1).remove();");
            std::vector<std::string> missing;
            importAsset(h,out/"points/missing.json",&missing);
            if (missing!=std::vector<std::string>{"absent"}) throw std::runtime_error("Single JSON proxy");
            script("app.project.activeItem.layer(1).remove();");
            trace("Single JSON imported without atlas or available images");
            layerId=importAsset(h,out/"points/path.json",&missing);
            if (missing!=std::vector<std::string>{"absent"}) throw std::runtime_error("Missing image report");
            trace("Partial skeleton imported with one missing image");
            state=216;
            return;
        }
        if (state==201) refreshMedia(h.basic,h.id,MediaScan::force);
        auto fx=Instance::find(h,Comp(h).find(layerId));
        if (!fx) throw std::runtime_error("Missing constraint layer");
        if (state==216) {
            initialAction(*fx,"travel");
            script("var c=app.project.activeItem,m=c.layer(1).Masks.addProperty('ADBE Mask Atom');"
                   "m.name='follow';m.maskMode=MaskMode.NONE;");
            Comp comp(h,fx->layer);
            A_Time five{5*comp.frame.value,comp.frame.scale};
            { Undo undo(h,"QA path work area");
              SAE_CHECK(h.comps->AEGP_SetCompWorkAreaStartAndDuration(comp.comp,&five,&five)); }
            changeConstraints(*fx,{{Node::path,"follow"}},true,SA_BONE_ADDITIVE,{true,false});
            ++state;return;
        }
        if (state==217 || state==219) {
            auto b=fx->read();
            auto source=sourceFor(h,b);
            auto driver=fx->playback(b);
            if (!driver.constraints.at(0).mask) throw std::runtime_error("Missing automatic mask");
            Timeline bound(source->rig(),std::move(driver));
            b.pathDrivers.clear();
            Timeline original(source->rig(),fx->playback(b));
            auto player=source->checkout();
            for (int i=0;i<60;++i) {
                double time=i/30.;
                auto expected=player.sample(original,time,SA_POSE).bones[1];
                auto actual=player.sample(bound,time,SA_POSE).bones[1];
                if (i==12 && expected.x<59) throw std::runtime_error("Unanimated path fixture");
                if (!(std::hypot(expected.x-actual.x,expected.y-actual.y)<=.001))
                    throw std::runtime_error("Automatic mask changed pose at frame "+std::to_string(i));
            }
            trace(script("var c=app.project.activeItem,l=c.layer(1),m=l.Masks(2),p=m.maskPath;"
                         "if(l.Masks.numProperties!==2||l.Masks(1).maskPath.numKeys||m.name!='follow 2'||"
                         "l.effect(1)("+std::to_string(PathMask0)+").value!=2)throw Error('mask ownership');"
                         "if("+std::to_string(state)+"==217?(p.numKeys!=5||Math.abs(p.keyTime(1)-c.workAreaStart)>.00001):"
                         "(p.numKeys<=5||p.numKeys>=60||p.keyTime(1)!=0))throw Error('mask keys '+p.numKeys);"
                         "return '60 matching path poses with '+p.numKeys+' mask keys';"));
            fx.reset();
            script("app.executeCommand(16);");
            ++state;return;
        }
        if (state==218 || state==220) {
            if (!fx->read().pathDrivers.empty() || fx->value(PathMask0,0)) throw std::runtime_error("Path binding undo");
            script("if(app.project.activeItem.layer(1).Masks.numProperties!=1)throw Error('Mask bake undo');");
            if (state==218) {
                changeConstraints(*fx,{{Node::path,"follow"}},true,SA_BONE_ADDITIVE,{false,true});
                ++state;return;
            }
            script("var c=app.project.activeItem;c.layer(1).Masks(1).remove();c.workAreaStart=0;c.workAreaDuration=c.duration;");
            initialAction(*fx,"idle");
            state=210;return;
        }
        if (state==210) {
            NativePanel panel;
            panel.click(Control::Constraints);
            panel.click(Control::Expand);
            panel.click(Control::Bones);
            panel.click(Control::Constraints);
            if (panel.rows()!=4) throw std::runtime_error("Constraint folds lost");
            auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
            auto picker=reinterpret_cast<PickPanel*>(SendMessageW(receiver,pickMessage,0,layerId));
            if (!picker || !picker->constraintPage()) throw std::runtime_error("Constraint panel disconnected");
            panel.hoverRow(1);
            if (picker->hoveredGuide().bones!=std::vector<Target>{{"a"},{"b"}})
                throw std::runtime_error("Path bone hover");
            state=213;return;
        }
        if (state==213) {
            trace(script("if(!app.project.activeItem.layer(1).effect(1).selected)throw Error('Constraint overlay inactive');"
                         "return 'Constraint overlay active';"));
            NativePanel panel;
            auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
            auto picker=reinterpret_cast<PickPanel*>(SendMessageW(receiver,pickMessage,0,layerId));
            panel.shortcut('A',true);
            if (!picker || picker->pickedTargets()!=std::vector<Target>{{"a"},{"b"}})
                throw std::runtime_error("Constraint bone selection");
            panel.hoverRow(3);
            if (picker->hoveredGuide().bones!=std::vector<Target>{{"b"}})
                throw std::runtime_error("Transform bone hover");
            if (!panel.visible(Control::UnbindControl)) throw std::runtime_error("Missing unbind button");
            panel.click(Control::BindControl);
            state=211;return;
        }
        if (state==211) {
            auto bindings=fx->read();
            if (bindings.pathDrivers.size()!=1 || bindings.transformDrivers.size()!=1)
                throw std::runtime_error("Mixed constraint batch");
            visibility(*fx,PathSlot0,true);
            visibility(*fx,pathLayout.group(1),false);
            visibility(*fx,TransformSlot0,true);
            if (!fx->value(PathMask0,0)) throw std::runtime_error("Auto path mask not assigned");
            trace(script("var l=app.project.activeItem.layer(1);"
                         "if(l.Masks.numProperties!==1)throw Error('auto mask count '+l.Masks.numProperties);"
                         "var m=l.Masks(1),s=m.maskPath.value;"
                         "if(m.name!=='follow'||m.maskMode!==MaskMode.NONE||!m.maskPath.numKeys||s.closed||s.vertices.length!==2||"
                         "Math.abs(s.outTangents[0][0]-30)>.05||Math.abs(s.inTangents[1][0]+30)>.05)"
                         "throw Error('auto mask shape '+m.name+' '+s.vertices+' '+s.outTangents);"
                         "return 'Auto path mask created and assigned ok';"));
            NativePanel panel;
            if (!panel.visible(Control::BindControl)) throw std::runtime_error("Missing bind button");
            panel.click(Control::UnbindControl);
            state=212;return;
        }
        if (state==212) {
            auto bindings=fx->read();
            if (!bindings.pathDrivers.empty() || !bindings.transformDrivers.empty() || fx->value(PathMask0,0)!=0)
                throw std::runtime_error("Mixed unbind");
            visibility(*fx,PathSlot0,false);
            visibility(*fx,TransformSlot0,false);
            script("app.executeCommand(16);");
            state=201;return;
        }
        if (state==201) {
            auto bindings=fx->read();
            if (bindings.pathDrivers.size()!=1 || bindings.transformDrivers.size()!=1 || !fx->value(PathMask0,0))
                throw std::runtime_error("Mixed undo");
            // Reset PathMask0 and remove the auto mask before testing explicit Align=1 and manual multi-mask setups.
            script("var l=app.project.activeItem.layer(1);l.effect(1)("+std::to_string(PathMask0)+").setValue(0);l.Masks(1).remove();");
            trace("Constraint selection, hover, folds, batch binding, unbinding and undo");
            NativePanel().hoverRow(1,true);
            state=214;return;
        }
        if (state==214) {
            visibility(*fx,PathSlot0,true);
            trace(script("var e=app.project.activeItem.layer(1).effect(1),p=e("+std::to_string(PathMix0)+"),"
                         "path=e("+std::to_string(PathSlot0)+"),transform=e("+std::to_string(TransformSlot0)+");"
                         "if(path.name!='follow'||transform.name!='lock'||!p.selected||"
                         "(p.name!='权重 (%)'&&p.name!='Weight (%)'))"
                         "throw Error('constraint groups '+path.name+' / '+transform.name+' / '+p.name+' selected '+p.selected);"
                         "return 'Selected '+path.name+' / '+p.name+' alongside '+transform.name;"));
            state=201;
            { Undo undo(h,"QA six tracks");
              fx->number(Align,1);
              for (size_t i=1;i<6;++i) {
                  fx->number(trackParams[i].enabled,1);
                  fx->number(trackParams[i].id,1);
              }
            }
            trace("six tracks, markers "+std::to_string(writeMarkers(*fx).written));
            trace(script("var l=app.project.activeItem.layer(1),p=l.marker.keyValue(1).getParameters();"
                         "if(p['6.track']!='5'||p['6.int']!='7'||p['1.float']!='0.125'||p['2.string']!='go'||"
                         "p['1.audio']!='beat.wav'||p['1.volume']!='0.75'||p['1.balance']!='-0.5')throw Error('cue parameters');"
                         "return 'six event payloads';"));
            auto b=fx->read();
            auto source=sourceFor(h,b);
            auto stale=[&]{return markerRevision(*fx,Timeline(source->rig(),fx->playback(b)))!=b.markerRevision;};
            if (stale()) throw std::runtime_error("New markers already stale");
            { Undo undo(h,"QA edit last lane");fx->number(T5Rate,200); }
            if (!stale()) throw std::runtime_error("Marker edit not detected");
            { Undo undo(h,"QA restore lane");fx->number(T5Rate,100); }
            if (stale()) throw std::runtime_error("Marker restoration not detected");
        } else if (state==202) {
            trace(script("var l=app.project.activeItem.layer(1);l.Masks.addProperty('ADBE Mask Atom').maskMode=MaskMode.NONE;"
                         "var m=l.Masks.addProperty('ADBE Mask Atom');"
                         "m.maskMode=MaskMode.NONE;var s=new Shape();s.closed=false;"
                         "s.inTangents=[[0,0],[0,50]];s.outTangents=[[0,-50],[0,0]];"
                         "s.vertices=[[380,240],[380,90]];l.Masks(1).maskPath.setValue(s);"
                         "s.vertices=[[400,240],[400,90]];m.maskPath.setValueAtTime(0,s);"
                         "s.vertices=[[440,240],[440,90]];m.maskPath.setValueAtTime(1,s);"
                         "l.effect(1)("+std::to_string(PathMask0)+").setValue(2);return 'animated mask';"));
            Undo undo(h,"QA path");
            fx->number(TransformMix0,0);
            fx->number(PathPosition0,10);
            fx->number(PathSpacing0,10);
        } else if (state==204) {
            trace("Split mask layer");
            split(*fx,{{{"tile"}}});
            trace("Split mask linked");
            ++state;
            return;
        } else if (state==205) {
            auto child=Instance::find(h,Comp(h).find(fx->read().parts.at(0).layer));
            auto shape=child->mask(PathMask0,0);
            if (shape.vertices.size()!=8 || std::abs(shape.vertices[0]-80)>1) throw std::runtime_error("Mask link");
            trace(script("app.project.activeItem.layer(2).Masks(2).moveTo(1);return 'reorder masks';"));
            trace("linked vertices "+std::to_string(shape.vertices.size())+
                  (shape.vertices.empty()?"":" "+std::to_string(shape.vertices[0])));
        } else if (state==206) {
            auto child=Instance::find(h,Comp(h).find(fx->read().parts.at(0).layer));
            auto shape=child->mask(PathMask0,0);
            if (shape.vertices.size()!=8 || std::abs(shape.vertices[0]-80)>1) throw std::runtime_error("Mask reorder");
            trace(script("app.project.activeItem.layer(2).effect(1)("+std::to_string(PathMask0)+
                         ").setValue(2);return 'switch mask';"));
            ++state;
            return;
        } else if (state==207) {
            auto child=Instance::find(h,Comp(h).find(fx->read().parts.at(0).layer));
            auto shape=child->mask(PathMask0,0);
            if (shape.vertices.size()!=8 || std::abs(shape.vertices[0]-60)>1) throw std::runtime_error("Mask switch");
        } else if (state==208) {
            trace("bake shape layers");
            trace(script("var c=app.project.activeItem;c.workAreaDuration=4*c.frameDuration;"
                         "c.workAreaStart=2*c.frameDuration;return 'four frame work area';"));
            auto compItem=h.activeCompItem();
            auto shapeDataBefore=rawData(*fx);
            auto shapeLayerBefore=layerReceipt(h,fx->layer,.1);
            if (bakeShapes(*fx,{"rail","cut","ring"},{true})!=3) throw std::runtime_error("Shape bake count");
            if (rawData(*fx)!=shapeDataBefore) throw std::runtime_error("Shape bake modified Data");
            if (layerReceipt(h,fx->layer,.1)!=shapeLayerBefore) throw std::runtime_error("Shape bake invalidated layer cache");
            trace("cache after shape bake: Data and layer cache preserved");
            trace("Shape streams written");
            trace(script("var c=app.project.activeItem,l=c.layer('curve'),m=l.parent;"
                         "function path(l){return l.property('ADBE Root Vectors Group')(1)('ADBE Vector Shape');}"
                         "if(!m||m.Masks.numProperties!=2||c.layer('polygon').parent.index!=m.index||"
                         "Math.abs(l.inPoint-c.workAreaStart)>.00001||Math.abs(l.outPoint-l.inPoint-c.workAreaDuration)>.00001)"
                         "throw Error('Shape parenting or range');"
                         "var a=path(l),b=path(c.layer('polygon')),s=a.keyValue(1),p=b.keyValue(1);"
                         "if(a.numKeys!=1||b.numKeys!=4||Math.abs(a.keyTime(1)-c.workAreaStart)>.00001"
                         ")throw Error('Shape keys');"
                         "if(s.closed||s.vertices.length!=2||!p.closed||p.vertices.length!=3"
                         "||Math.abs(s.outTangents[0][0]-30)>.01||Math.abs(s.inTangents[1][0]+30)>.01"
                         "||Math.abs(p.vertices[2][1]-p.vertices[0][1]+20)>.01)throw Error('Shape geometry '+s.vertices+' / '+p.vertices);"
                         "if(b.keyValue(2).vertices.join(',')!='0,0,0,0,0,0'||b.keyValue(2).closed||b.keyValue(3).closed||!b.keyValue(4).closed)"
                         "throw Error('Attachment gap '+b.keyValue(2).vertices);"
                         "var r=path(c.layer('loop')),v=r.keyValue(1);"
                         "if(!v.closed||v.vertices.length!=3||Math.abs(v.inTangents[0][0]+6)>.01"
                         "||Math.abs(v.inTangents[0][1]+4)>.01||Math.abs(v.outTangents[0][0]-10)>.01"
                         "||Math.abs(v.vertices[0][0]-r.keyValue(4).vertices[0][0])<1)"
                         "throw Error('Closed curve '+v.inTangents+' / '+v.outTangents+' / '+v.vertices+' / '+r.keyValue(4).vertices);"
                         "return 'Animated open and closed paths, clipping, work area and tangents ok';"));
            auto links=fx->read().shapes;
            if (links.size()!=3) throw std::runtime_error("Shape links");
            script("var l=app.project.activeItem.layer('curve');l.name='Curve edited';"
                   "l.property('ADBE Root Vectors Group').addProperty('ADBE Vector Graphic - Stroke');"
                   "l.property('ADBE Root Vectors Group').addProperty('ADBE Vector Graphic - Fill');"
                   "l.effect.addProperty('ADBE Slider Control');l.opacity.setValue(37);");
            if (bakeShapes(*fx,{"rail"},{true,false})!=1 || fx->read().shapes.at(0).layer!=links[0].layer)
                throw std::runtime_error("Shape reuse");
            trace(script("var c=app.project.activeItem,l=c.layer('Curve edited');"
                         "if(c.layer('curve')||l.property('ADBE Root Vectors Group').numProperties!=3||"
                         "l.effect.numProperties!=1||l.opacity.value!=37)throw Error('Shape edits lost');"
                         "if(l.property('ADBE Root Vectors Group')(1)('ADBE Vector Shape').numKeys!=4)throw Error('Dense shape');"
                         "l.enabled=false;return 'Shape edits preserved';"));
            auto bakeDataBefore=rawData(*fx);
            auto bakeLayerBefore=layerReceipt(h,fx->layer,.1);
            auto bakeCompBefore=compReceipt(h,compItem,.1);
            if (bake(*fx,{{"root"}},{true,true,false},false,{true})!=1) throw std::runtime_error("Work area bake");
            if (rawData(*fx)!=bakeDataBefore) throw std::runtime_error("Bake modified Data");
            if (layerReceipt(h,fx->layer,.1)!=bakeLayerBefore || compReceipt(h,compItem,.1)!=bakeCompBefore)
                throw std::runtime_error("Bake invalidated AE frame cache");
            auto pin=Comp(h).find(fx->read().links.at(0).layer);
            for (auto type:{AEGP_LayerStream_POSITION,AEGP_LayerStream_ROTATE_Z,AEGP_LayerStream_SCALE})
                if (Stream(h,pin,type).count()!=1) throw std::runtime_error("Static channel");
            if (bake(*fx,{{"root"}},{},true,{true,false})!=1) throw std::runtime_error("Dense rebake");
            if (rawData(*fx)!=bakeDataBefore) throw std::runtime_error("Rebake modified Data");
            if (layerReceipt(h,fx->layer,.1)!=bakeLayerBefore || compReceipt(h,compItem,.1)!=bakeCompBefore)
                throw std::runtime_error("Rebake invalidated AE frame cache");
            trace("cache after bone bake and rebake: Data, layer and comp cache preserved");
            Stream pos(h,pin,AEGP_LayerStream_POSITION);
            if (pos.count()!=4) throw std::runtime_error("Pin range");
            auto times=pos.times();
            pos.setKey(ticks(times.front()),vector(11,22,0));
            pos.setKey(ticks(times.back()),vector(33,44,0));
            script("var c=app.project.activeItem;c.workAreaDuration=2*c.frameDuration;c.workAreaStart=3*c.frameDuration;");
            script("var p=app.project.activeItem.layer('loop').property('ADBE Root Vectors Group')(1)('ADBE Vector Shape');"
                   "var s=p.keyValue(1);s.vertices=[[11,22],[33,44],[55,66]];p.setValueAtKey(1,s);p.setValueAtKey(2,s);p.setValueAtKey(4,s);");
            if (bakeShapes(*fx,{"ring"},{true})!=1) throw std::runtime_error("Partial shape bake");
            trace(script("var p=app.project.activeItem.layer('loop').property('ADBE Root Vectors Group')(1)('ADBE Vector Shape');"
                         "if(p.numKeys!=4||p.keyValue(1).vertices[0][0]!=11||p.keyValue(2).vertices[0][0]==11||"
                         "p.keyValue(4).vertices[0][0]!=11)throw Error('Shape range');return 'Shape range preserved';"));
            {
                // Verify baking mask paths directly onto the Spine master layer (full, reuse, partial work area).
                auto maskDataBefore=rawData(*fx);
                script("var c=app.project.activeItem;c.workAreaDuration=4*c.frameDuration;c.workAreaStart=2*c.frameDuration;");
                if (bakeMasks(*fx,{"rail","cut","ring"},{true})!=3) throw std::runtime_error("Mask bake count");
                if (rawData(*fx)!=maskDataBefore) throw std::runtime_error("Mask bake modified Data");
                trace(script("var c=app.project.activeItem,l=c.layer('path'),w=l.width/2,h=l.height/2;"
                             "if(l.Masks.numProperties!=5||Math.abs(l.inPoint)>1e-5||Math.abs(l.outPoint-c.duration)>1e-5)"
                             "throw Error('Mask count or layer range '+l.Masks.numProperties+' '+l.inPoint+'/'+l.outPoint);"
                             "var mc=l.Masks('curve'),mp=l.Masks('polygon'),ml=l.Masks('loop');"
                             "if(!mc||!mp||!ml||mc.maskMode!==MaskMode.NONE||mp.maskMode!==MaskMode.NONE||ml.maskMode!==MaskMode.NONE)"
                             "throw Error('Baked mask mode');"
                             "var a=mc.maskPath,b=mp.maskPath,r=ml.maskPath,s=a.keyValue(1),p=b.keyValue(1),v=r.keyValue(1);"
                             "if(a.numKeys!=1||b.numKeys!=4||Math.abs(a.keyTime(1)-c.workAreaStart)>.00001)throw Error('Mask keys');"
                             "if(s.closed||s.vertices.length!=2||!p.closed||p.vertices.length!=3"
                             "||Math.abs(s.outTangents[0][0]-30)>.01||Math.abs(s.inTangents[1][0]+30)>.01"
                             "||Math.abs(p.vertices[2][1]-p.vertices[0][1]+20)>.01)throw Error('Mask geometry '+s.vertices+' / '+p.vertices);"
                             "if(b.keyValue(2).vertices.join(',')!='0,0,0,0,0,0'||b.keyValue(2).closed||b.keyValue(3).closed||!b.keyValue(4).closed)"
                             "throw Error('Mask attachment gap '+b.keyValue(2).vertices);"
                             "if(!v.closed||v.vertices.length!=3||Math.abs(v.inTangents[0][0]+6)>.01"
                             "||Math.abs(v.inTangents[0][1]+4)>.01||Math.abs(v.outTangents[0][0]-10)>.01"
                             "||Math.abs(v.vertices[0][0]-r.keyValue(4).vertices[0][0])<1)throw Error('Mask closed curve');"
                             "var z=r.keyValue(1);z.vertices=[[11,22],[33,44],[55,66]];"
                             "r.setValueAtKey(1,z);r.setValueAtKey(2,z);r.setValueAtKey(4,z);"
                             "c.workAreaDuration=2*c.frameDuration;c.workAreaStart=3*c.frameDuration;"
                             "return 'Baked mask paths ok';"));
                if (bakeMasks(*fx,{"ring"},{true})!=1) throw std::runtime_error("Partial mask bake");
                trace(script("var l=app.project.activeItem.layer('path'),r=l.Masks('loop').maskPath;"
                             "if(l.Masks.numProperties!=5||r.numKeys!=4||r.keyValue(1).vertices[0][0]!=11||"
                             "r.keyValue(2).vertices[0][0]==11||r.keyValue(4).vertices[0][0]!=11)throw Error('Mask range');"
                             "return 'Mask reuse and partial work-area rebake ok';"));
            }
            auto n=bake(*fx,{{"root"}},{},true,{true});
            Stream after(h,pin,AEGP_LayerStream_POSITION);
            if (n!=1 || after.times()!=times || Value(h,after,ticks(times.front())).data.val.three_d.x!=11 ||
                Value(h,after,ticks(times.back())).data.val.three_d.x!=33) throw std::runtime_error("Partial rebake");
            trace("Partial rebake preserved outside keys");
            trace(script("var c=app.project.activeItem;c.workAreaStart=0;c.workAreaDuration=8*c.frameDuration;return 'Ramp range '+c.workAreaDuration;"));
            if (bake(*fx,{{"ramp"}},{true,true,true},false,{true})!=1) throw std::runtime_error("Ramp bake");
            auto ramp=Comp(h).find(fx->read().links.back().layer);
            Stream position(h,ramp,AEGP_LayerStream_POSITION);
            trace("Ramp keys "+std::to_string(position.count()));
            if (position.count()!=4 || Stream(h,ramp,AEGP_LayerStream_ROTATE_Z).count()!=1 ||
                Stream(h,ramp,AEGP_LayerStream_SCALE).count()!=1) throw std::runtime_error("Ramp keys");
            auto origin=Value(h,position,ticks(0)).data.val.three_d;
            for (int i=0;i<8;++i) {
                auto v=Value(h,position,ticks(i/30.)).data.val.three_d;
                if (std::abs(v.x-origin.x-10*std::clamp(i-2,0,3))>.001 || std::abs(v.y-origin.y)>.001)
                    throw std::runtime_error("Ramp frame "+std::to_string(i)+" dx "+std::to_string(v.x-origin.x));
            }
            trace("Reduced ramp and holds match all 8 frames");
            {
                // Verify modal dialog handling with Console open and baked nulls/shapes in the comp.
                auto linkIds=[](const std::vector<Link>& list) {
                    std::vector<int> ids;
                    for (auto& l:list) ids.push_back(l.layer);
                    return ids;
                };
                auto bakedBefore=linkIds(fx->read().links);
                if (bakedBefore.size()!=2) throw std::runtime_error("Expected 2 baked links before modal check");
                auto main=mainWindow(basic);
                // Check whether AE bumps AEGP_GetCurrentTimestamp on a comment-only edit.
                Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
                AEGP_TimeStamp ts1{},ts2{};
                SAE_CHECK(render->AEGP_GetCurrentTimestamp(&ts1));
                script("var c=app.project.activeItem;for(var i=1;i<=c.numLayers;i++)if(c.layer(i).nullLayer){var s=c.layer(i).comment;c.layer(i).comment=s+' ';c.layer(i).comment=s;break;}");
                SAE_CHECK(render->AEGP_GetCurrentTimestamp(&ts2));
                trace(std::string("comment edit stamp changed=")+(std::memcmp(&ts1,&ts2,sizeof(ts1))?"1":"0"));
                // 1) Disabled owner defers tag script read without blocking immediate resume.
                {
                    struct Restore { HWND w; ~Restore() { EnableWindow(w,TRUE); } } restore{main};
                    EnableWindow(main,FALSE);
                    if (!modalDialogOpen(basic)) throw std::runtime_error("modalDialogOpen false when main disabled");
                    if (linkIds(fx->read().links)!=bakedBefore) throw std::runtime_error("Cached bake links lost during modal");
                    invalidateCompTags();
                    if (!fx->read().links.empty()) throw std::runtime_error("Tag script ran while modal open");
                }
                if (linkIds(fx->read().links)!=bakedBefore) throw std::runtime_error("Tag read did not resume after modal");
                // 2) Open a real AE modal dialog (Composition Settings) for >2s with Console visible.
                auto ownedPopups=[](DWORD threadId,HWND owner) {
                    std::vector<HWND> out;
                    struct Ctx { HWND owner; std::vector<HWND>* out; } ctx{owner,&out};
                    EnumThreadWindows(threadId,[](HWND w,LPARAM lp)->BOOL {
                        auto& c=*reinterpret_cast<Ctx*>(lp);
                        if (w!=c.owner && IsWindowVisible(w) && GetWindow(w,GW_OWNER)==c.owner)
                            c.out->push_back(w);
                        return TRUE;
                    },LPARAM(&ctx));
                    return out;
                };
                auto beforePopups=ownedPopups(GetCurrentThreadId(),main);
                invalidateCompTags();
                script("app.endSuppressDialogs(false);");
                struct ModalWatch {
                    HWND main=nullptr;
                    DWORD threadId=0;
                    std::atomic<bool> sawDisabled{false};
                    std::atomic<int> popups{0};
                    std::atomic<int> closes{0};
                    std::atomic<bool> closed{false};
                    std::string titles;
                } watch{main,GetCurrentThreadId()};
                std::thread closer([&]{
                    Sleep(2200);
                    watch.sawDisabled=!IsWindowEnabled(watch.main);
                    auto dialogs=ownedPopups(watch.threadId,watch.main);
                    watch.popups=int(dialogs.size());
                    for (HWND w:dialogs) {
                        wchar_t title[256]{};
                        GetWindowTextW(w,title,256);
                        if (!watch.titles.empty()) watch.titles+=" | ";
                        watch.titles+=utf8(title);
                    }
                    for (int attempt=0;attempt<10 && !IsWindowEnabled(watch.main);++attempt) {
                        if (auto top=GetLastActivePopup(watch.main); top && top!=watch.main) {
                            ++watch.closes;
                            PostMessageW(top,WM_COMMAND,IDCANCEL,0);
                            PostMessageW(top,WM_CLOSE,0,0);
                            PostMessageW(top,WM_KEYDOWN,VK_ESCAPE,0);
                        }
                        Sleep(150);
                    }
                    watch.closed=IsWindowEnabled(watch.main)!=FALSE;
                });
                {
                    Suite<AEGP_CommandSuite1> cmds(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
                    SAE_CHECK(cmds->AEGP_DoCommand(2007)); // Composition Settings modal dialog
                }
                closer.join();
                script("app.beginSuppressDialogs();");
                trace("real AE modal disabled="+std::to_string(watch.sawDisabled?1:0)+
                      " before="+std::to_string(beforePopups.size())+
                      " during="+std::to_string(watch.popups)+
                      " closes="+std::to_string(watch.closes)+
                      " closed="+std::to_string(watch.closed?1:0)+
                      " titles=["+watch.titles+"]");
                if (!watch.sawDisabled || watch.popups!=int(beforePopups.size())+1 || watch.closes!=1 || !watch.closed)
                    throw std::runtime_error("Real AE modal check failed");
                if (linkIds(fx->read().links)!=bakedBefore)
                    throw std::runtime_error("Console/tag state broken after real AE modal");
                trace("Real AE modal dialog with Console open passed with 0 script alerts");
            }
            for (auto mode:{PathWeightMode0,TransformWeightMode0}) {
                if (fx->value(mode,0)!=1) throw std::runtime_error("Default weight mode");
                fx->number(mode,2);
            }
            auto drives=fx->playback(fx->read()).constraints;
            if (drives.size()!=2 || drives[0].takeover.value(0)!=1 || drives[1].takeover.value(0)!=1)
                throw std::runtime_error("Absolute weight mode");
            trace("Relative and absolute weight modes");
            trace("unbind path");
            changeConstraints(*fx,{{Node::path,"follow"}},false);
            if (fx->value(PathWeightMode0,0)!=1 || fx->value(PathMask0,0)!=0) throw std::runtime_error("Stale mask");
        } else if (state==209) {
            changeConstraints(*fx,{{Node::transform,"lock"}},false);
            if (fx->value(TransformWeightMode0,0)!=1) throw std::runtime_error("Reset weight mode");
            auto broken=fx->read();
            broken.media="missing-qa-source";
            syncViews(*fx,broken);
            fx->write(broken);
            script("app.project.activeItem.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/missing-source.png'));");
            state=215;return;
        } else if (state==215) {
            auto file=out/"missing-source.png";
            if (!fs::exists(file) || !fs::file_size(file)) {
                if (++frameWaits>10) throw std::runtime_error("Missing diagnostic test frame");
                return;
            }
            auto before=fx->read();
            if (!replaceFile(*fx,before.file,keep)) throw std::runtime_error("Relink failed");
            auto restored=fx->read();
            if (restored.media==before.media || restored.actions!=before.actions || restored.parts!=before.parts ||
                sourceFor(h,restored)->rig().actions.empty()) throw std::runtime_error("Relink lost arrangement");
            trace("Relink restored the skeleton and retained the split");
            auto actorId=importAsset(h,samples()/"4.2/spineboy__export/spineboy-pro.json");
            Comp comp(h);
            auto actor=Instance::find(h,comp.find(actorId));
            auto source=sourceFor(h,actor->read());
            std::vector<ConstraintKey> keys={{Node::ik,source->rig().ik.at(0).name},{Node::ik,source->rig().ik.at(1).name}};
            changeConstraints(*actor,keys,true);
            auto drivers=actor->read().ikDrivers;
            for (int index:{0,0,1,0}) {
                selectControls(*actor,{drivers.at(index).constraint});
                if (h.layerId(h.selected())!=drivers.at(index).layer) throw std::runtime_error("Repeated IK selection");
            }
            auto shared=comp.find(drivers.at(0).layer);
            auto child=comp.nullObject(L"QA child",shared,false);
            changeConstraints(*actor,keys,false);
            if (!comp.find(drivers[0].layer) || comp.find(drivers.at(1).layer) || h.parent(child)!=shared)
                throw std::runtime_error("IK null ownership");
            changeConstraints(*actor,{keys[1]},true);
            auto id=actor->read().ikDrivers.at(0).layer;
            changeConstraints(*actor,{keys[1]},false);
            if (comp.find(id)) throw std::runtime_error("IK null left after rebind");
            trace("IK unbind preserved parent and removed unused controls");
            trace("PASS");state=99;return;
        }
        if (state==202 || state==203) {
            auto t=state==203?1.:0.;
            auto b=fx->read();
            auto source=sourceFor(h,b);
            auto play=fx->playback(b);
            auto player=source->checkout();
            auto frame=player.sample(Timeline(source->rig(),std::move(play)),t,SA_POSE);
            auto& bone=frame.bones[2];
            trace("mask "+std::to_string(fx->value(PathMask0,0))+" pose "+std::to_string(bone.x)+" "+std::to_string(bone.y));
            if (std::abs(bone.x-(t?120:80))>1 || std::abs(bone.y+30)>1) throw std::runtime_error("Mask pose");
        }
        script("app.project.activeItem.saveFrameToPng("+std::to_string(state==203?1:0)+
               ",new File($.getenv('SAE_QA_OUT')+'/constraint"+std::to_string(state-(state>=207?203:state>=205?202:201))+".png'));");
        ++state;
    }
    std::vector<fs::path> pendingFrames;
    void saveFrame(const std::string& name,double time) {
        script("app.project.activeItem.saveFrameToPng("+std::to_string(time)+
               ",new File($.getenv('SAE_QA_OUT')+'/"+name+".png'));");
        pendingFrames.push_back(out/(name+".png"));
        trace(name);
    }
    void reopenProject(const std::string& name) {
        script("var f=new File($.getenv('SAE_QA_OUT')+'/"+name+".aep');app.project.save(f);"
               "app.project.close(CloseOptions.DO_NOT_SAVE_CHANGES);app.open(f);"
               "for(var i=1;i<=app.project.numItems;i++)if(app.project.item(i).name=='QA')app.project.item(i).openInViewer();");
    }
    int kiteLayer=0,projectFootage=0;
    void multi(project::Session& h) {
        using namespace project;
        auto file=out/"multi"/"pair.spine";
        auto check=[&](int layer,bool kite,bool linked=true) {
            auto fx=Instance::find(h,Comp(h).find(layer));
            if (!fx) throw std::runtime_error("Missing project layer");
            auto b=fx->read();
            if (b.media.empty()==linked || b.skeleton!=(kite?"kite":"星星"))
                throw std::runtime_error("Wrong project binding "+b.skeleton);
            AEGP_MemHandle name=nullptr;
            SAE_CHECK(h.layers->AEGP_GetLayerName(h.id,fx->layer,&name,nullptr));
            if (takeText(h.basic,name)!=assetTitle(b)) throw std::runtime_error("Wrong project layer name");
            auto source=sourceFor(h,b);
            const auto& asset=source->asset();
            const auto& actions=source->rig().actions;
            if (asset.skeleton!=b.skeleton || actions.size()!=1 || actions[0].name!=(kite?"glide":"旋转") ||
                asset.textures.size()!=1 || asset.textures[0].path.filename()!=(kite?"kite.png":"star.png"))
                throw std::runtime_error("Wrong project source "+b.skeleton);
            return fx;
        };
        if (state==380 && !projectFootage) {
            script("app.project.activeItem.layer(1).remove();app.project.workingSpace='';app.project.bitsPerChannel=8;");
            projectFootage=std::stoi(script(R"JS(
                var file=new File($.getenv('SAE_QA_OUT')+'/multi/动画.SPINE');
                var f=app.project.importFile(new ImportOptions(file));
                if(!(f instanceof FootageItem)||f.useProxy||f.file.fsName!=file.fsName)throw Error('Native Spine import');
                f.selected=true;
                f.openInViewer();
                return f.id;
            )JS"));
            if (h.activeCompItem()) throw std::runtime_error("Footage viewer did not take focus");
            NativePanel().drop(file.parent_path()/L"动画.SPINE");
            return;
        }
        if (state==380) {
            auto footage="var f=app.project.itemByID("+std::to_string(projectFootage)+");";
            if (script(footage+"return f.usedIn.length;")=="0" && ++frameWaits<8) return;
            trace(script(footage+
                "if(f.usedIn.length!=1||f.usedIn[0].usedIn.length!=1)throw Error('Duplicate Spine project');"
                "var c=f.usedIn[0].usedIn[0];c.openInViewer();"
                "if(c.name!='QA'||c.numLayers!=1||!c.layer(1).effect('SpineAE'))throw Error('Expected one Spine master');"
                "c.layer(1).remove();return 'Panel drop reused native .SPINE footage';"));
            projectFootage=std::stoi(script(R"JS(
                var c=app.project.activeItem,file=new File($.getenv('SAE_QA_OUT')+'/multi/pair.spine');
                var f=app.project.importFile(new ImportOptions(file));
                if(!(f instanceof FootageItem)||f.useProxy||f.file.fsName!=file.fsName||c.numLayers)
                    throw Error('Native Spine project import');
                var l=c.layers.add(f);
                if(l.source.id!=f.id)throw Error('Spine project layer');
                l.remove();
                c.openInViewer();
                return f.id;
            )JS"));
            trace("Native .spine footage imported");
            auto names=projectSkeletons(file);
            if (names!=std::vector<std::string>{"kite","星星"}) throw std::runtime_error("Project order");
            layerId=importAsset(h,file,nullptr,true,names);
            if (!h.selected() || h.layerId(h.selected())!=layerId) throw std::runtime_error("Project selection");
            kiteLayer=std::stoi(script("var c=app.project.activeItem;if(c.numLayers!=2)throw Error('Project layer count');"
                "return c.layer(1).id=="+std::to_string(layerId)+"?c.layer(2).id:c.layer(1).id;"));
            Undo undo(h,"QA project positions");
            check(kiteLayer,true)->number(X,-120);
            check(layerId,false)->number(X,120);
        } else if (state==381) {
            saveFrame("multi_before",.5);
        } else if (state==382) {
            auto fx=check(kiteLayer,true);
            if (!replaceFile(*fx,file,restart,{},true,"星星")) throw std::runtime_error("Same project switch");
        } else if (state==384) {
            Suite<AEGP_CommandSuite1> commands(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            SAE_CHECK(commands->AEGP_DoCommand(16));
        } else if (state==386) {
            reopenProject("multi");
        } else if (state==383 || state==385 || state==387) {
            refreshMedia(basic,id,MediaScan::force);
            if (state==387) trace(script("var c=app.project.activeItem,f=app.project.itemByID("+std::to_string(projectFootage)+");"
                "if(!f||f.footageMissing||f.usedIn.length!=2||c.layer(1).source.layer('Skeleton').source.id!=f.id||"
                "c.layer(2).source.layer('Skeleton').source.id!=f.id)throw Error('Native Spine project link');"
                "return 'Both rigs reuse native .spine footage after reopen';"));
            check(kiteLayer,state!=383);
            check(layerId,false);
            saveFrame(state==383?"multi_switched":state==385?"multi_undo":"multi_open",.5);
        } else if (state==388) {
            fs::copy_file(file.parent_path()/"reverse.spine",file,fs::copy_options::overwrite_existing);
            for (int layer:{kiteLayer,layerId}) {
                auto fx=check(layer,layer==kiteLayer);
                if (!reload(*fx)) throw std::runtime_error("Reordered project reload");
                check(layer,layer==kiteLayer);
            }
            saveFrame("multi_reordered",.5);
        } else if (state==389) {
            int direct=importAsset(h,file,nullptr,false,{"kite"});
            auto fx=check(direct,true,false);
            {
                Undo undo(h,"QA project custom name");
                SAE_CHECK(h.layers->AEGP_SetLayerName(fx->layer,unicode(L"Custom")));
            }
            if (!replaceFile(*fx,file,restart,{},false,"星星")) throw std::runtime_error("Direct project switch");
            AEGP_MemHandle name=nullptr;
            SAE_CHECK(h.layers->AEGP_GetLayerName(h.id,fx->layer,&name,nullptr));
            if (takeText(h.basic,name)!=L"Custom" || sourceFor(h,fx->read())->asset().skeleton!="星星")
                throw std::runtime_error("Direct binding or custom layer name");
            trace("PASS");state=99;return;
        }
        ++state;
    }
    int textureLayer=0;
    std::string cpuFrame;
    double cpuTime=0;
    void textures(project::Session&);
    void placement(project::Session&);
    void audio(project::Session&);
    void controlClicks(project::Session&);
    void nextScene() {
        fs::path request=_wgetenv(L"SAE_QA_NEXT");
        std::ifstream input(request);
        if (!input) return;
        std::string name,folder;
        std::getline(input,name);
        std::getline(input,folder);
        input.close();
        fs::remove(request);
        if (name=="quit") {
            state=100;
            script("app.scheduleTask('app.quit()',100,false);");
            return;
        }
        // The registered hook keeps this address. Discard all per-project state.
        auto output=out.parent_path()/wide(folder);
        if (folder.empty() || folder.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")!=std::string::npos ||
            !fs::is_directory(output)) throw std::runtime_error("Invalid QA report directory");
        // ExtendScript keeps its own environment. Its frame and project paths must follow the driver.
        script("var path=new Folder($.getenv('SAE_QA_OUT')).parent.fsName+'/"+folder+"';"
               "$.setenv('SAE_QA_OUT',path);if($.getenv('SAE_QA_OUT')!=path)throw Error('QA output');");
        Run fresh{basic,id,output,name};
        fresh.command=command;
        fresh.busy=true;
        *this=std::move(fresh);
        trace("start");
    }
    void step() {
        if (state==-1) return nextScene();
        using namespace project;
        Session h(basic,id);
        // Finish asynchronous PNG writes before changing the project or renderer.
        if (state!=99 && !pendingFrames.empty()) {
            for (const auto& file:pendingFrames) {
                if (!fs::exists(file) || !fs::file_size(file)) {
                    if (++frameWaits>10) throw std::runtime_error("Missing "+file.filename().string());
                    return;
                }
            }
            pendingFrames.clear();
            frameWaits=0;
        }
        if (state==206 || state==208 || state==209) {
            auto file=out/(state==206?"constraint3.png":state==208?"constraint4.png":"constraint5.png");
            if (!fs::exists(file) || !fs::file_size(file)) {
                if (++frameWaits>10) throw std::runtime_error("Missing frame "+file.filename().string());
                return;
            }
            frameWaits=0;
        }
        if (state==320 || state==360) {
            trace(script("app.project.activeItem.layer(1).remove();app.project.workingSpace='';"
                         "app.project.bitsPerChannel="+std::to_string(scene=="placement32"?32:8)+
                         ";return app.project.bitsPerChannel+' bpc';"));
            layerId=importAsset(h,out/"rig.json");
            ++state;return;
        }
        if (state>=390) return controlClicks(h);
        if (state>=380) return multi(h);
        if (state>=360) return textures(h);
        if (state>=340) return directMode(h);
        if (state>=320) return placement(h);
        if (state>=310) return audio(h);
        if (state>=300) {
            if (state==300) {
                auto contexts=decode(out/"contexts.jpg",false);
                std::ifstream file(out/"embedded.icc",std::ios::binary);
                std::vector<uint8_t> expected(std::istreambuf_iterator<char>(file),{});
                if (expected.empty() || contexts.icc!=expected) throw std::runtime_error("ICC and EXIF contexts");
                trace(script("app.project.activeItem.layer(1).remove();app.project.bitsPerChannel=32;"
                             "app.project.workingSpace='sRGB IEC61966-2.1';app.project.linearizeWorkingSpace=true;"
                             "return app.project.workingSpace+' linear '+app.project.linearizeWorkingSpace;"));
                for (auto ext:{"png","webp","tga"}) {
                    layerId=importAsset(h,out/ext/"rig.json");
                    auto t=decode(out/ext/(std::string("tile.")+ext),false);
                    if (std::string(ext)!="tga" && t.icc.empty()) throw std::runtime_error("Missing embedded profile");
                    trace(std::string("import ")+ext);
                }
                ++state;return;
            }
            if (state==301 || state==303) {
#ifdef kAEGPColorSettingsSuiteVersion5
                Suite<AEGP_ColorSettingsSuite5> colors(basic,kAEGPColorSettingsSuite,kAEGPColorSettingsSuiteVersion5);
#else
                Suite<AEGP_ColorSettingsSuite2> colors(basic,kAEGPColorSettingsSuite,kAEGPColorSettingsSuiteVersion2);
#endif
                AEGP_ColorProfileP profile=nullptr;
                SAE_CHECK(colors->AEGP_GetNewWorkingSpaceColorProfile(id,Comp(h).comp,&profile));
                if (!profile) throw std::runtime_error("Missing RGB profile");
                A_FpShort gamma=0;
                AEGP_MemHandle text=nullptr;
                SAE_CHECK(colors->AEGP_GetColorProfileApproximateGamma(profile,&gamma));
                SAE_CHECK(colors->AEGP_GetNewColorProfileDescription(id,profile,&text));
                trace(utf8(takeText(basic,text))+" gamma "+std::to_string(gamma));
                colors->AEGP_DisposeColorProfile(profile);
                trace(script("var c=app.project.activeItem;"
                    "if(c.numLayers==3)c.layers.add(app.project.importFile(new ImportOptions(new File($.getenv('SAE_QA_OUT')+'/png/tile.png'))));"
                    "for(var i=1;i<=4;i++){var l=c.layer(i);l.transform.position.setValue([i*100,180]);}"
                    "c.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/color"+std::to_string(state)+".png'));return 'color frame';"));
                ++state;return;
            }
            if (state==302) {
                script("app.project.linearizeWorkingSpace=false;");
                ++state;return;
            }
            trace("PASS");state=99;return;
        }
        if (resumePreview && (state==154 || state==99)) {
            resumePreview=false;
            script("app.disableRendering=false;");
        }
        if (state>=200) return constraints(h);
        if (state>=159) return controllers(h);
        if (state>=152 && state<=155) return playbackTest(h);
        if (state>=150) return transformTest(h);
        if (state>=140) return native(h);
        // saveFrameToPng is asynchronous. Finish the capture before undoing, closing or merging.
        if (state==11 || state==40 || state==115 || state==117) {
            auto file=out/(state==11?"split.png":state==40?"cleared.png":state==115?"beforeOpen.png":"afterOpen.png");
            if (!fs::exists(file) || !fs::file_size(file)) {
                if (++frameWaits>10) throw std::runtime_error("Missing frame "+file.filename().string());
                return;
            }
            frameWaits=0;
        }
        if (state==0) {
            auto version=script("if(!app.project || app.project.numItems) return 'BUSY';"
                                "if(app.setSavePreferencesOnQuit)app.setSavePreferencesOnQuit(false);"
                                "app.beginSuppressDialogs();return app.version;");
            if (version=="BUSY") throw std::runtime_error("Nonempty host");
            trace("AE "+version);
            if (scene=="playback-open") {
                state=154;return;
            }
            if (scene=="collected") {
                trace(script("app.open(new File($.getenv('SAE_QA_OUT')+'/Collected/check.aep'));"
                             "for(var i=1;i<=app.project.numItems;++i){var c=app.project.item(i);"
                             "if(c instanceof CompItem&&c.name=='QA'){c.openInViewer();return 'opened';}}throw Error('comp');"));
                state=143;return;
            }
            if (scene=="open") {
                trace(script("var p=new File($.getenv('SAE_QA_OUT')+'/check.aep');app.open(p);"
                             "for(var i=1;i<=app.project.numItems;++i){var c=app.project.item(i);"
                             "if(c instanceof CompItem&&c.name=='QA'){c.openInViewer();return 'opened';}}throw Error('comp');"));
                state=90;
                return;
            }
            trace(script("var t=app.availableGPUAccelTypes||[];"
                         "if($.getenv('SAE_QA_OPENCL')=='1')app.project.gpuAccelType=GpuAccelType.OPENCL;"
                         "else for(var z=0;z<t.length;z++)if(t[z]===GpuAccelType.CUDA)app.project.gpuAccelType=GpuAccelType.CUDA;"
                         "var r=app.project.gpuAccelType;$.global.spineQaRenderer=r;"
                         "if(r===GpuAccelType.OPENCL)return 'Mercury OpenCL '+r;"
                         "if(r===GpuAccelType.CUDA)return 'Mercury CUDA '+r;"
                         "return 'Mercury Software '+r;"));
            trace(script("var w=app.findMenuCommandId('SpineAE'),i=app.findMenuCommandId('导入 Spine 动画');"
                         "if(!i)i=app.findMenuCommandId('Import Spine Animation');if(!w||!i)throw Error('Spine menu '+w+' '+i); app.executeCommand(w);return 'menus '+w+' '+i;"));
            Suite<AEGP_PanelSuite1> panels(basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
            auto panelId=reinterpret_cast<const A_u_char*>("SpineAE Console");
            A_Boolean shown=false,front=false;
            SAE_CHECK(panels->AEGP_IsShown(panelId,&shown,&front));
            if (!front) SAE_CHECK(panels->AEGP_ToggleVisibility(panelId));
            SAE_CHECK(panels->AEGP_IsShown(panelId,&shown,&front));
            trace("panel "+std::to_string(shown)+" "+std::to_string(front));
            trace(script("var c=app.project.items.addComp('QA',640,360,1,2,30);c.openInViewer();"
                         "var l=c.layers.addSolid([0,0,0],'Spine',640,360,1);"
                         "var fx=l.property('ADBE Effect Parade').addProperty('SpineAE');"
                         "if(fx.matchName!='SpineAE'||fx.name!='SpineAE'||fx(1).name!='SpineAE'||"
                         "(fx(2).name!='主图层'&&fx(2).name!='Main Layer')||"
                         "(fx(3).name!='动画文件'&&fx(3).name!='Animation File'))throw Error('File controls');"
                         "var list=[];for(var i=1;i<fx.numProperties;i++){var p=fx(i);"
                         "if(p.matchName!='SpineAE-'+('000'+i).slice(-4))throw Error('Stream ID '+i);"
                         "list.push(p.name);}"
                         "return fx.name+' '+fx.numProperties+' '+list.join('|');"));
            script("app.project.save(new File($.getenv('SAE_QA_OUT')+'/check.aep'));");
            if (scene=="transform") { state=150;return; }
            if (scene=="playback") { state=152;return; }
            if (scene=="native") { state=140;return; }
            if (scene=="standalone") { state=80;return; }
            if (scene=="update") { state=101;return; }
            if (scene=="direct") { state=340;return; }
            if (scene=="textures") { state=360;return; }
            if (scene=="multi") { state=380;return; }
            if (scene=="placement" || scene=="placement32") { state=320;return; }
            if (scene=="audio") { state=310;return; }
            if (scene=="color") { state=300;return; }
            if (scene=="constraints") { state=200;return; }
            if (scene=="controllers") { state=159;return; }
            if (scene=="control-clicks") { state=390;return; }
            if (scene=="motion") { state=52;return; }
            if (scene=="arrange") { state=60;return; }
            ++state;
        } else if (state==1) {
            trace(script("var c=app.project.activeItem;c.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/empty.png'));"
                         "c.layer(1).remove();return 'empty';"));
            layerId=importAsset(h,out/L"素材/spineboy-pro.json");
            trace("import "+std::to_string(layerId));
            ++state;
        } else if (state==2) {
            auto fx=Instance::find(h,h.selected());
            if (!fx || h.layerId(fx->layer)!=layerId) throw std::runtime_error("active layer mismatch");
            if (fx->value(Loop,0)!=1) throw std::runtime_error("Loop off on import");
            auto b=fx->read();
            if (b.media.empty()) throw std::runtime_error("No native source");
            { Undo undo(h,"QA"); fx->number(Scale,36); }
            initialAction(*fx,"walk");
            setSkins(*fx,{"default"});
            trace(script("var c=app.project.activeItem;c.time=0.5;"
                         "c.saveFrameToPng(0.2,new File($.getenv('SAE_QA_OUT')+'/walk.png'));return 'walk';"));
            ++state;
        } else if (state==3) {
            auto fx=Instance::find(h,h.selected());
            if (!fx) throw std::runtime_error("No selection");
            insertAction(*fx,"run");
            if (fx->times(ActionId).size()!=2) throw std::runtime_error("Missing action keys");
            auto before=fx->read();
            extend(out/L"素材/spineboy-pro.json");
            reload(*fx);
            auto after=fx->read();
            if (after.id("qa_new")!=int(before.actions.size())+1 || before.id("walk")!=after.id("walk")
                || before.id("run")!=after.id("run")) throw std::runtime_error("Reload changed action IDs");
            trace("external edit preserved walk and run");
            // Loop repeats the whole arrangement: 15 frames of Walk plus 24 of Run.
            auto period=fx->playback(after).sequenceDuration();
            trace("sequence period "+std::to_string(period));
            if (std::abs(period-1.3)>1e-4) throw std::runtime_error("Wrong repeat period");
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(0.6,new File($.getenv('SAE_QA_OUT')+'/run.png'));"
                         "c.saveFrameToPng(1.9,new File($.getenv('SAE_QA_OUT')+'/cycle.png'));return 'run';"));
            if (layersOnly) state=9;
            else ++state;
        } else if (state==4) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx) throw std::runtime_error("Lost layer");
            int n=bake(*fx,{{"hip",""},{"crosshair",""}},{true,true,false},false,{false,false});
            if (n!=2) throw std::runtime_error("Pin count");
            trace(script("var c=app.project.activeItem,l=c.layer(1);"
                         "if(c.numLayers!==3 || l.transform.position.numKeys!==60 || !l.nullLayer || l.parent.index!==3)throw Error('pin keys');"
                         "return 'pins '+l.transform.position.numKeys+' '+l.transform.rotation.numKeys+' '+l.transform.scale.numKeys;"));
            ++state;
        } else if (state==5) {
            Suite<AEGP_CommandSuite1> commands(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            SAE_CHECK(commands->AEGP_DoCommand(16));
            ++state;
        } else if (state==6) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx || !fx->read().links.empty()) throw std::runtime_error("Undo links");
            if (fx->times(ActionId).size()!=2 || fx->value(Scale,0)!=36 || fx->read().generation!=2)
                throw std::runtime_error("Undo changed unrelated properties");
            trace(script("if(app.project.activeItem.numLayers!==1)throw Error('undo');return 'undo ok';"));
            bake(*fx,{{"hip",""},{"crosshair",""}},{true,true,true},false,{false,false});
            trace(script("var c=app.project.activeItem,l=c.layer(1);"
                         "if(!l.threeDLayer || l.transform.position.numKeys!==60)throw Error('3D bake');"
                         "l.transform.position.setValueAtKey(1,[19,-7,8]);return 'manual key';"));
            ++state;
        } else if (state==7) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx) throw std::runtime_error("Lost master");
            auto b=fx->read();
            auto source=sourceFor(h,b);
            auto changed=[&]{ return dirty(*fx,b,Timeline(source->rig(),fx->playback(b))); };
            if (changed()) throw std::runtime_error("False dirty");
            { Undo undo(h,"QA"); fx->number(Rate,120); }
            if (!changed()) throw std::runtime_error("Missing dirty");
            if (bake(*fx,{{"hip",""},{"unbaked",""}},{},true)!=1) throw std::runtime_error("Selected bake");
            b=fx->read();
            if (!changed()) throw std::runtime_error("Partial bake cleared pending tracks");
            trace(script("var l=app.project.activeItem.layer(1);"
                         "if(l.transform.position.keyValue(1)[0]!==19)throw Error('Unselected key changed');"
                         "return 'selected bake ok';"));
            if (bake(*fx,{{"crosshair",""}},{},true)!=1) throw std::runtime_error("Second bake");
            b=fx->read();
            if (changed()) throw std::runtime_error("Pending after individual bakes");
            if (bake(*fx,{},{},true,{false,false})!=2) throw std::runtime_error("refresh");
            b=fx->read();
            if (changed()) throw std::runtime_error("dirty after refresh");
            auto hip=Comp(h).find(b.links.front().layer);
            Stream position(h,hip,AEGP_LayerStream_POSITION);
            auto v=Value(h,position,ticks(.7)).data.val.three_d;
            auto player=source->checkout();
            Timeline sampleTimeline(source->rig(),fx->playback(b));
            auto frame=player.sample(sampleTimeline,.7,SA_POSE);
            auto p=decompose(frame.bones[1],fx->placement(.7,fx->width,fx->height,sampleTimeline).matrix(b.reference));
            auto delta=std::hypot(v.x-p.position.x,v.y-p.position.y);
            trace("pin error "+std::to_string(delta));
            if (delta>1e-3) throw std::runtime_error("pin mismatch");
            trace(script("var c=app.project.activeItem,l=c.layer(1);"
                         "if(l.transform.position.keyValue(1)[0]===19 || l.transform.position.numKeys!==60)throw Error('refresh');"
                         "return 'refresh ok';"));
            if (pointsOnly) parentBake(*fx,b.links.front());
            if (pointsOnly) state=26;
            else ++state;
        } else if (state==8) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx) throw std::runtime_error("Lost master");
            trace(script("var c=app.project.activeItem,l=c.layer(c.numLayers);"
                         "l.marker.setValueAtTime(0.05,new MarkerValue('user'));return 'own marker';"));
            auto first=writeMarkers(*fx);
            auto next=writeMarkers(*fx);
            trace("events "+std::to_string(first.written)+" "+std::to_string(next.written));
            if (first.written<1 || first.written!=next.written) throw std::runtime_error("events");
            auto count=Stream(h,fx->layer,AEGP_LayerStream_MARKER).count();
            if (!fx->read().markerRevision) throw std::runtime_error("event revision");
            trace(script("var c=app.project.activeItem,m=c.layer(c.numLayers).marker,found=false;"
                         "for(var i=1;i<=m.numKeys;i++){var p=m.keyValue(i).getParameters();"
                         "if(p['name'] && p['int']!=undefined && p['float']!=undefined)found=true;}"
                         "if(!found)throw Error('missing event parameters');return 'event parameters';"));
            if (count!=next.written+1) throw std::runtime_error("user marker not preserved");
            ++state;
        } else if (state==9) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (layersOnly) {
                trace(script("app.project.bitsPerChannel=8;var c=app.project.activeItem;"
                             "c.saveFrameToPng(0.8,new File($.getenv('SAE_QA_OUT')+'/whole8.png'));"
                             "app.project.bitsPerChannel=32;app.project.gpuAccelType=GpuAccelType.SOFTWARE;"
                             "c.saveFrameToPng(0.8,new File($.getenv('SAE_QA_OUT')+'/wholeCPU.png'));return 'CPU reference';"));
                script("app.project.gpuAccelType=$.global.spineQaRenderer;");
            }
            trace(script("app.project.bitsPerChannel=32;var c=app.project.activeItem;"
                         "c.saveFrameToPng(0.8,new File($.getenv('SAE_QA_OUT')+'/whole.png'));return 'whole';"));
            split(*fx,{{{"mouth"}},{{"gun"}},{{"head"}}});
            trace("split gun / head / mouth");
            ++state;
        } else if (state==10) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto parts=fx->read().parts;
            if (parts.size()!=3 || parts[1].slots.front()!="head") throw std::runtime_error("Cut order");
            auto front=Instance::find(h,Comp(h).find(parts[2].layer));
            if (!front) throw std::runtime_error("Front missing");
            auto code="var c=app.project.activeItem,n=c.numLayers,e=c.layer(n-3).property('ADBE Effect Parade')(1),a=[];"
                      "if(c.layer(n).source.name!='spineboy-pro'||c.layer(n).name!='spineboy-pro')throw Error('source name');"
                      "var slots=['gun','head','mouth'];for(var i=1;i<=3;i++){var l=c.layer(n-i);"
                      "if(l.name!='spineboy-pro_'+slots[i-1]||l.source.id!=c.layer(n).source.id)throw Error('split name/source');}"
                      "for(var j=1;j<=e.numProperties;++j){var p=e(j);if(p.canSetExpression&&p.expressionError)a.push(j+' '+p.expressionError);}"
                      "c.saveFrameToPng(0.8,new File($.getenv('SAE_QA_OUT')+'/split.png'));return 'expressions '+a.length+' '+a.slice(0,2).join('|');";
            trace(script(code));
            if (layersOnly) {
                auto id=std::stoi(script("var c=app.project.activeItem,l=c.layer(c.numLayers).duplicate();"
                    "l.solo=true;c.saveFrameToPng(.8,new File($.getenv('SAE_QA_OUT')+'/duplicate.png'));"
                    "l.solo=false;return String(l.id);"));
                auto copy=Instance::find(h,Comp(h).find(id));
                if (!copy || !copy->read().parts.empty() || fx->read().parts!=parts)
                    throw std::runtime_error("Duplicate owns original splits");
                copy.reset();
                script("var c=app.project.activeItem;c.layer(c.numLayers-1).remove();");
                script("app.project.gpuAccelType=GpuAccelType.SOFTWARE;");
                trace(script("var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT');"
                    "c.saveFrameToPng(.8,new File(d+'/splitCPU.png'));app.project.gpuAccelType=$.global.spineQaRenderer;"
                    "app.project.bitsPerChannel=8;"
                    "for(var j=1;j<=4;j++){var l=c.layer(j);l.solo=true;c.saveFrameToPng(.8,new File(d+'/part'+j+'.png'));l.solo=false;}"
                    "c.saveFrameToPng(.8,new File(d+'/split8.png'));"
                    "app.project.bitsPerChannel=32;return 'four individual renders';"));
            }
            ++state;
        } else if (state==11) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fs::exists(out/"split.png")) throw std::runtime_error("Split PNG missing");
            { Undo undo(h,"QA rate"); fx->number(Scale,26);fx->number(Y,105);
              auto& s=fx->stream(Rate);
              s.setKey(ticks(-.25),scalar(50));s.setKey(ticks(0),scalar(50));s.setKey(ticks(1.25),scalar(150));
              fx->stream(Wind).setKey(ticks(1.25),scalar(.125));
              fx->stream(Gravity).setKey(ticks(.5),scalar(2)); }
            trace(script("var c=app.project.activeItem;c.time=1.0;return 'rate keys';"));
            ++state;
        } else if (state==12) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto front=Instance::find(h,Comp(h).find(fx->read().parts.back().layer));
            if (!front || std::abs(front->value(LinkFirstKey,1)+.25)>.001)
                throw std::runtime_error("Lost negative first key");
            auto checkKeys=[&](double t,double next,std::set<Param> expected) {
                auto key=front->world(LinkKeys,t);
                std::set<Param> actual;
                for (size_t j=0;j<keyChannels[0].size();++j)
                    if (unsigned(j<keyBits?key.y:key.z)&(1u<<(j%keyBits))) actual.insert(keyChannels[0][j]);
                if (std::abs(key.x-next)>.001 || actual!=expected)
                    throw std::runtime_error("Incorrect linked key channels at "+std::to_string(t)+": "+
                        std::to_string(key.x)+" "+std::to_string(key.y)+" "+std::to_string(key.z));
            };
            // The switch from walk to run and the gravity key share a tick.
            checkKeys(.25,.5,{ActionId,Gravity});
            checkKeys(.75,1.25,{Rate,Wind});
            insertAction(*fx,"jump");
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/linked.png'));return 'linked';"));
            ++state;
        } else if (state==13) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            split(*fx,{});
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/combined.png'));return 'combined';"));
            if (layersOnly) state=110;
            else ++state;
        } else if (state==110) {
            trace(script("if(app.project.activeItem.numLayers!=1)throw Error('merge');app.executeCommand(16);return 'undo merge';"));
            ++state;
        } else if (state==111) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->read().parts.size()!=3) throw std::runtime_error("Undo merge lost parts");
            trace(script("if(app.project.activeItem.numLayers!=4)throw Error('undo');app.executeCommand(2035);return 'redo merge';"));
            ++state;
        } else if (state==112) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx->read().parts.empty()) throw std::runtime_error("Redo merge");
            split(*fx,{{{"gun"}},{{"head"}},{{"goggles","mouth"},true,0,"details"}});
            auto parts=fx->read().parts;
            pinId=parts[1].layer;
            trace(script("var c=app.project.activeItem,l=c.layer(2);l.name='user name';"
                         "l.transform.opacity.setValueAtTime(0,90);l.property('ADBE Effect Parade').addProperty('ADBE Slider Control');"
                         "var t=c.layers.addNull();t.name='keep';t.moveAfter(l);return 'interleave';"));
            ++state;
        } else if (state==113) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto parts=fx->read().parts;
            parts[1].slots[0]="eye";
            parts.back().name="new details";
            parts.insert(parts.begin(),Part{{"rear-bracer"}});
            split(*fx,parts);
            if (fx->read().parts.at(2).layer!=pinId) throw std::runtime_error("Lost layer ID");
            trace(script("var c=app.project.activeItem,l=c.layer(2);"
                         "if(c.numLayers!=6||c.layer(1).name!='new details'||l.name!='user name'||c.layer(3).name!='keep'||"
                         "c.layer(4).name!='spineboy-pro_gun'||c.layer(5).name!='spineboy-pro_rear-bracer'||"
                         "l.transform.opacity.numKeys!=1||l.property('ADBE Effect Parade').numProperties!=2)throw Error('lost user edits');"
                         "var e=l.effect(1);e.name='my split';"
                         "var o=e('ADBE Effect Built In Params')('ADBE Effect Mask Opacity');"
                         "o.setValueAtTime(0,30);o.setValueAtTime(1,90);o.setLabelAtKey(1,3);"
                         "o.setTemporalEaseAtKey(1,[new KeyframeEase(0,40)],[new KeyframeEase(0,55)]);"
                         "o.expression='value+2';"
                         "return 'retained ID, custom name, key, effect and interleaved null';"));
            AEGP_MaskIDVal customMask=0;
            auto checkEffect=[&](bool create) {
                auto layer=Comp(h).find(pinId);
                auto effect=h.findEffect(layer);
                if (!effect) throw std::runtime_error("Missing split effect");
                if (create) {
                    LayerMask mask(h,layer,0);
                    SAE_CHECK(mask.api->AEGP_CreateNewMask(layer,&mask.ref,nullptr));
                    SAE_CHECK(mask.api->AEGP_SetMaskMode(mask.ref,PF_MaskMode_NONE));
                    SAE_CHECK(mask.api->AEGP_GetMaskID(mask.ref,&customMask));
                    SAE_CHECK(h.effects->AEGP_AddEffectMask(effect,customMask,nullptr));
                }
                AEGP_MaskIDVal actual=0;
                auto error=h.effects->AEGP_GetEffectMaskID(effect,0,&actual);
                h.effects->AEGP_DisposeEffect(effect);
                if (error || !actual || actual!=customMask) throw std::runtime_error("Lost effect mask");
            };
            checkEffect(true);
            if (bindBones(*fx,{"root"})!=1) throw std::runtime_error("Bind after split");
            auto controlled=fx->read();
            auto child=Instance::find(h,Comp(h).find(pinId));
            if (!child || !child->read().hasDrivers() || controlled.parts.at(2).layer!=pinId)
                throw std::runtime_error("Lost driven band");
            auto root=controlled.boneDrivers.at(0);
            auto p=bonePosParam(root.slot);
            auto point=fx->world(p,.5);
            auto linked=child->world(p,.5);
            if (std::abs(point.x-linked.x)>.001 || std::abs(point.y-linked.y)>.001)
                throw std::runtime_error("Unlinked split controller");
            auto mix=boneMixParam(root.slot);
            fx->stream(mix).setKey(ticks(.25),scalar(20));
            fx->stream(mix).setKey(ticks(.75),scalar(100));
            auto channel=std::find_if(keyChannels.begin(),keyChannels.end(),[&](const auto& ids){
                return std::find(ids.begin(),ids.end(),mix)!=ids.end();
            });
            if (channel==keyChannels.end()) throw std::runtime_error("Unmapped control weight");
            auto checkDriver=[&] {
                auto key=child->world(keyStreams[channel-keyChannels.begin()],0);
                auto weight=child->value(mix,.5);
                if (std::abs(key.x-.25)>.001 || std::abs(weight-60)>.001)
                    throw std::runtime_error("Split control key "+std::to_string(key.x)+" weight "+std::to_string(weight));
                checkEffect(false);
            };
            checkDriver();
            child.reset();
            std::vector<std::string> extra{"hip","crosshair","aim-constraint-target","rear-foot-target"};
            if (bindBones(*fx,extra)!=extra.size()) throw std::runtime_error("Expand split controls");
            child=Instance::find(h,Comp(h).find(pinId));
            if (!child || child->read().boneDrivers.size()!=5) throw std::runtime_error("Missing split drivers");
            visibility(*fx,MasterButton,false);
            visibility(*child,MasterButton,true);
            checkDriver();
            child.reset();
            if (unbindBones(*fx,extra)!=extra.size()) throw std::runtime_error("Compact split controls");
            child=Instance::find(h,Comp(h).find(pinId));
            if (!child) throw std::runtime_error("Lost compact split");
            if (!child->compact() || viewFlags(*child)) throw std::runtime_error("Compact guide flags");
            visibility(*child,MasterButton,true);
            checkDriver();
            child.reset();
            if (unbindBones(*fx,{"root"})!=1 || Comp(h).find(root.layer))
                throw std::runtime_error("Unbind after split");
            child=Instance::find(h,Comp(h).find(pinId));
            if (!child || child->read().hasDrivers()) throw std::runtime_error("Stale split controller");
            checkEffect(false);
            trace(script("var c=app.project.activeItem,l=c.layer(2),e=l.property('ADBE Effect Parade');"
                         "if(c.numLayers!=6||l.name!='user name'||l.transform.opacity.numKeys!=1||"
                         "e.numProperties!=2||e(1).matchName!='SpineAE View'||e(2).matchName!='ADBE Slider Control'||"
                         "(e(1)(2).name!='主图层'&&e(1)(2).name!='Main Layer'))"
                         "throw Error('lost split edits after binding');"
                         "var o=e(1)('ADBE Effect Built In Params')('ADBE Effect Mask Opacity');"
                         "if(e(1).name!='my split'||o.numKeys!=2||o.keyLabel(1)!=3||o.keyValue(1)!=30||"
                         "o.keyValue(2)!=90||o.expression!='value+2'||!o.expressionEnabled||"
                         "Math.abs(o.keyOutTemporalEase(1)[0].influence-55)>.01)throw Error('lost effect options');"
                         "return 'bind/unbind retained effect name, opacity expression, keys, ease and label';"));
            reload(*fx);
            Comp(h).select(Comp(h).find(pinId));
            {
                auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
                if (!receiver || !PostMessageW(receiver,actionMessage,MasterButton,pinId))
                    throw std::runtime_error("Master button command");
            }
            ++state;
        } else if (state==114) {
            if (h.layerId(h.selected())!=layerId) throw std::runtime_error("Locate master button");
            trace("locate master button ok");
            trace(script("var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT'),s=[];"
                         "for(var i=1;i<=c.numLayers;i++){var l=c.layer(i);s.push(l.name+' '+l.enabled+' '+l.solo);"
                         "var effects=l.property('ADBE Effect Parade');if(!effects.numProperties)continue;"
                         "var e=effects(1);for(var j=1;j<=e.numProperties;j++){var a=e(j);"
                         "if(a && a.canSetExpression&&a.expressionError)s.push('error at '+j);}}return s.join('|');"));
            trace(script("var c=app.project.activeItem,p=new File($.getenv('SAE_QA_OUT')+'/beforeOpen.png');"
                         "c.saveFrameToPng(1.3,p);return 'save '+p.fsName+' '+p.exists;"));
            ++state;
        } else if (state==115) {
            trace(script("var p=new File($.getenv('SAE_QA_OUT')+'/check.aep');"
                         "app.project.save(p);app.project.close(CloseOptions.DO_NOT_SAVE_CHANGES);app.open(p);"
                         "for(var i=1;i<=app.project.numItems;i++){var item=app.project.item(i);"
                         "if(item instanceof CompItem && item.name=='QA'){item.openInViewer();return 'reopened layers';}}"
                         "throw Error('reopen comp');"));
            ++state;
        } else if (state==116) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx) throw std::runtime_error("Reopened master missing");
            auto parts=fx->read().parts;
            if (parts.size()!=4 || parts[2].layer!=pinId || !parts.back().fixed ||
                parts.back().slots!=std::vector<std::string>{"goggles","mouth"})
                throw std::runtime_error("Lost bands or fixed group");
            trace(script("var c=app.project.activeItem;if(c.numLayers!=6||c.layer(2).name!='user name'||"
                         "c.layer(1).name!='new details'||c.layer(2).transform.opacity.numKeys!=1)throw Error('reopened edits');"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/afterOpen.png'));return 'reopened edits ok';"));
            ++state;
        } else if (state==117) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto child=Instance::find(h,Comp(h).find(pinId));
            if (!child) throw std::runtime_error("Missing split before unparent test");
            script("var c=app.project.activeItem,l=c.layer(2);l.parent=null;");
            Comp(h).select(child->layer);
            selectMaster(*child);
            if (h.layerId(h.selected())!=layerId) throw std::runtime_error("Locate master fallback");
            child.reset();
            script("var c=app.project.activeItem;c.layer(2).parent=c.layer(c.numLayers);");
            trace("locate master fallback ok");
            split(*fx,{});
            trace(script("var c=app.project.activeItem;if(c.numLayers!=2||c.layer(1).name!='keep')throw Error('removed unrelated layer');"
                         "return 'merged after reload';"));
            trace("PASS");state=99;
        } else if (state==14) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            toggleGuide(*fx);
            trace(script("var c=app.project.activeItem;if(c.numLayers!==3 || !c.layer(1).nullLayer || !c.layer(2).nullLayer)throw Error('guide layer');"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/guides.png'));return 'guides';"));
            ++state;
        } else if (state==15) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            toggleGuide(*fx);
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/without.png'));return 'without';"));
            ++state;
        } else if (state==16) {
            trace(script("var c=app.project.activeItem,l=c.layers.addSolid([1,1,1],'White',32,32,1);"
                         "l.transform.position.setValue([20,20]);"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/white32.png'));return 'white32';"));
            ++state;
        } else if (state==17 || state==18) {
            auto depth=std::to_string(state==17?16:8);
            trace(script("app.project.bitsPerChannel="+depth+";var c=app.project.activeItem;"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/white"+depth+".png'));return 'white"+depth+"';"));
            ++state;
        } else if (state==19) {
            script("app.project.gpuAccelType=GpuAccelType.SOFTWARE;");
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/cpu8.png'));return 'cpu8';"));
            ++state;
        } else if (state==20 || state==21) {
            auto depth=std::to_string(state==20?16:32);
            trace(script("app.project.bitsPerChannel="+depth+";var c=app.project.activeItem;"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/cpu"+depth+".png'));return 'cpu"+depth+"';"));
            ++state;
        } else if (state==22) {
            script("app.project.gpuAccelType=$.global.spineQaRenderer;");
            trace(script("app.project.bitsPerChannel=8;var c=app.project.activeItem;c.layer(1).remove();"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/saved.png'));"
                         "var p=new File($.getenv('SAE_QA_OUT')+'/check.aep');app.project.save(p);return p.fsName;"));
            ++state;
        } else if (state==23) {
            trace(script("var c=app.project.items.addComp('Physics',960,540,1,10,30);c.openInViewer();return 'physics';"));
            ++state;
        } else if (state==24) {
            auto dir=out/"points";
            preparePhysics(dir);
            layerId=importAsset(h,dir/"physics.json");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx) throw std::runtime_error("Missing 4.2 layer");
            physics(*fx);
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(2.2,new File($.getenv('SAE_QA_OUT')+'/physics.png'));return '4.2 auto';"));
            ++state;
        } else if (state==25) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto start=GetTickCount64();
            if (largeBake(*fx)!=20) throw std::runtime_error("Bulk count");
            trace("20 pins x300 "+std::to_string(GetTickCount64()-start)+" ms");
            trace(script("var c=app.project.activeItem;if(c.numLayers!==21)throw Error('bulk layers');"
                         "for(var j=1;j<=20;++j){var l=c.layer(j);if(!l.nullLayer||l.transform.position.numKeys!==300"
                         "||l.transform.rotation.numKeys!==300||l.transform.scale.numKeys!==300)throw Error('bulk keys '+j);}"
                         "return '18000 keys';"));
            script("app.project.gpuAccelType=GpuAccelType.SOFTWARE;");
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(2.2,new File($.getenv('SAE_QA_OUT')+'/physcpu.png'));return '4.2 CPU';"));
            ++state;
        } else if (state==26) {
            if (layerId) script("app.project.gpuAccelType=$.global.spineQaRenderer;");
            trace(script("app.project.save(new File($.getenv('SAE_QA_OUT')+'/advanced.aep'));"
                         "var c=app.project.items.addComp('Pins',480,270,1,2,30);c.openInViewer();return 'points';"));
            ++state;
        } else if (state==27) {
            auto dir=out/"points";
            preparePoints(dir);
            layerId=importAsset(h,dir/"shape.json");
            script("if(app.project.activeItem.layer(1).name!=='shape')throw Error('import name');");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            { Undo undo(h,"QA");fx->number(Scale,440); }
            initialAction(*fx,"move");
            ++state;
        } else if (state==28) {
            NativePanel panel;
            if (!picking) {
                // Import and initialAction finish before the next selection sync on idle.
                if (!panel.visible(Control::Bones)) {
                    if (++frameWaits>4) throw std::runtime_error("Point layer unavailable in panel");
                    trace("waiting for point layer selection");
                    return;
                }
                frameWaits=0;
                panel.click(Control::Bones);
                auto fx=Instance::find(h,Comp(h).find(layerId));
                { Undo undo(h,"QA");fx->number(ShowBones,1);fx->number(ShowPoints,1); }
                effectCommand(ShowPoints);
                picking=true;
                return;
            }
            trace(script("var c=app.project.activeItem,l=c.layer(1);"
                         "if(!l.effect('SpineAE').selected || c.numLayers!==1)throw Error('picker selection');"
                         "return 'picker selected effect without adding layers';"));
            auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
            auto picker=reinterpret_cast<PickPanel*>(SendMessageW(receiver,pickMessage,0,layerId));
            if (!picker) throw std::runtime_error("Picker not active");
            picker->picked({{"target","pin"}},false);
            trace("panel rows "+std::to_string(panel.rows()));
            panel.click(Control::Create);
            ++state;
        } else if (state==29) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            if (b.links.size()!=1 || b.links[0].target.slot!="pin") throw std::runtime_error("Point binding");
            auto target=Comp(h).find(b.links[0].layer);
            auto keyCount=Stream(h,target,AEGP_LayerStream_POSITION).count();
            trace("Point keys from panel "+std::to_string(keyCount));
            if (bakeOptions().simplify?(keyCount<2 || keyCount>=60):keyCount!=60)
                throw std::runtime_error("Panel bake key count");
            if (pointsOnly) parentBake(*fx,b.links[0]);
            selectBaked(*fx,{{"root"},b.links[0].target});
            if (h.selected()!=target) throw std::runtime_error("Baked selection");
            Stream pos(h,target,AEGP_LayerStream_POSITION);
            auto v=Value(h,pos,ticks(.2)).data.val.two_d;
            trace("point "+std::to_string(v.x)+" "+std::to_string(v.y)+" keys "+std::to_string(pos.count()));
            if (std::hypot(v.x-284.,v.y-108.6)>.001) throw std::runtime_error("Point coordinates");
            trace(script("var c=app.project.activeItem,p=c.layer(1);\n"
                         "if(!p.nullLayer||p.name!=='"+bakedLayerName("target")+"')throw Error('point null');\n"
                         "return 'pin ok';"));
            trace(script("var c=app.project.activeItem;"
                         "var fx=c.layers.addSolid([1,1,1],'Follow',12,12,1);return 'dot '+fx.index;"));
            trace(script("var c=app.project.activeItem,prop=c.layer(1).transform.position;"
                         "prop.expression='var target=thisComp.layer(2);target.toComp(target.anchorPoint)';"
                         "if(prop.expressionError)throw Error(prop.expressionError);return 'expression set';"));
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(0.2,new File($.getenv('SAE_QA_OUT')+'/follow.png'));return 'follow';"));
            Comp(h).select(fx->layer);
            ++state;
        } else if (state==30) {
            NativePanel panel;
            panel.click(Control::Skins);
            panel.select(L"red");
            panel.select(L"blue",true);
            panel.click(Control::Apply);
            ++state;
        } else if (state==31) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            trace("skins "+std::to_string(b.skins.size()));
            for (auto name:{"red","blue"})
                if (std::find(b.skins.begin(),b.skins.end(),name)==b.skins.end()) throw std::runtime_error("Skin combo");
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(0.2,new File($.getenv('SAE_QA_OUT')+'/skin.png'));return 'combined skin';"));
            NativePanel panel;
            panel.shortcut(VK_F2,false);
            panel.click(Control::KeySkin);
            panel.click(Control::Actions);
            state=49; // The console reads the timeline on the next AE idle callback.
        } else if (state==49) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            bool keyed=!fx->times(SkinId).empty();
            bool sameLook=b.skinSet(int(fx->value(SkinId,fx->current())))==b.skins;
            if (!checkHistory("Key current skins",!keyed,keyed && sameLook && b.skins.size()==2)) return;
            NativePanel panel;
            panel.replaceMain(L"idle");
            state=32;
        } else if (state==32) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto name=fx->read().action(int(fx->value(ActionId,0)));
            if (!checkHistory("Alt replace",name=="move",name=="idle")) return;
            if (fx->times(ActionId)!=std::vector<double>{0})
                throw std::runtime_error("Alt replacement did not key the original clip");
            trace("Alt replacement at existing clip start ok");
            if (!fx->playback(fx->read()).repeatSequence) throw std::runtime_error("Sequence loop off by default");
            { Undo undo(h,"QA effect loop");fx->number(Loop,0); }
            state=50;
        } else if (state==50) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->playback(fx->read()).repeatSequence || !fx->value(T1Loop,0) || !fx->value(T2Loop,0))
                throw std::runtime_error("Effect sequence loop changed clip loops");
            NativePanel().actionKey(VK_INSERT);
            state=51;
        } else if (state==51) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId).empty()) throw std::runtime_error("Panel key");
            trace("panel action, effect sequence loop and key ok");
            NativePanel().click(Control::Bones);
            NativePanel().click(Control::Refresh);
            state=33;
        } else if (state==33) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            auto source=sourceFor(h,b);
            if (dirty(*fx,b,Timeline(source->rig(),fx->playback(b)))) throw std::runtime_error("Panel refresh");
            trace("panel controls ok");
            trace(script("var c=app.project.activeItem,fx=c.layers.addSolid([0,0,0],'Particles',480,270,1);\n"
                         "var e=fx.property('ADBE Effect Parade').addProperty('CC Particle Systems II');\n"
                         "var t=[];for(var i=1;i<=e.numProperties;i++){var p=e(i);"
                         "if(p.propertyValueType==PropertyValueType.TwoD_SPATIAL||p.propertyValueType==PropertyValueType.TwoD){"
                         "t.push(i+' '+p.matchName+' '+p.name);}}return 'particles '+t.join('|');"));
            ++state;
        } else if (state==34) {
            trace(script("var c=app.project.activeItem,e=c.layer(1).property('ADBE Effect Parade')(1),p=null;\n"
                         "for(var i=1;i<=e.numProperties;i++){if(e(i).propertyValueType==PropertyValueType.TwoD_SPATIAL"
                         "||e(i).propertyValueType==PropertyValueType.TwoD){p=e(i);break;}}\n"
                         "if(!p||!p.canSetExpression)throw Error('No producer');\n"
                         "p.expression='var target=thisComp.layer(3);target.toComp(target.anchorPoint)';\n"
                         "if(p.expressionError)throw Error(p.expressionError);\n"
                         "var a=p.valueAtTime(.2,false),b=p.valueAtTime(.75,false);\n"
                         "if(Math.abs(a[0]-b[0])+Math.abs(a[1]-b[1])<1)throw Error('Producer static');\n"
                         "c.saveFrameToPng(.75,new File($.getenv('SAE_QA_OUT')+'/particles.png'));"
                         "return 'producer '+p.matchName+' x '+a[0]+' to '+b[0];"));
            ++state;
        } else if (state==35) {
            trace(script("var c=app.project.activeItem;c.layer(1).enabled=false;"
                         "c.saveFrameToPng(.75,new File($.getenv('SAE_QA_OUT')+'/plain.png'));return 'no particles';"));
            NativePanel panel;
            panel.click(Control::Order);
            panel.select(L"shape");
            panel.click(Control::AddCut);
            ++state;
        } else if (state==36) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto old=fx->read();
            bool rejected=false;
            try { replaceFile(*fx,out/"missing.json",restart); }
            catch (const std::runtime_error&) { rejected=true; }
            if (!rejected || fx->read().encode()!=old.encode()) throw std::runtime_error("Invalid file changed binding");
            if (!replaceFile(*fx,old.file,keep)) throw std::runtime_error("Keep arrangement");
            if (fx->read().links.size()!=1 || fx->read().skins!=old.skins) throw std::runtime_error("Compatible replacement");
            if (old.parts.size()!=1 || old.parts.front().slots[0]!="shape" || !old.parts.front().layer || !NativePanel().visible(Control::MergeViews))
                throw std::runtime_error("Panel slot split");
            trace("Panel split at shape ok");
            toggleSoloSlots(*fx,{"shape"});
            auto part=Instance::find(h,Comp(h).find(old.parts.front().layer));
            if (fx->read().soloSlots!=std::vector<std::string>{"shape"} || !part || part->read().soloSlots!=std::vector<std::string>{"shape"})
                throw std::runtime_error("Solo split sync");
            toggleSoloSlots(*fx,{"shape"});
            if (!fx->read().soloSlots.empty() || !part->read().soloSlots.empty())
                throw std::runtime_error("Solo reset");
            toggleSoloSlots(*fx,{"shape"});
            setSlotVisibility(*fx,{"shape"});
            if (!fx->read().soloSlots.empty() || !part->read().soloSlots.empty()) throw std::runtime_error("Hidden solo");
            toggleSoloSlots(*fx,{"shape"});
            if (!fx->read().soloSlots.empty()) throw std::runtime_error("Solo on hidden slot");
            setSlotVisibility(*fx,{});
            toggleSoloSlots(*fx,{"shape"});
            toggleSoloSlots(*fx,{"pin"});
            if (fx->read().soloSlots.size()!=2 || part->read().soloSlots!=fx->read().soloSlots)
                throw std::runtime_error("Multi-solo split sync");
            toggleSoloSlots(*fx,{"shape"});
            if (fx->read().soloSlots!=std::vector<std::string>{"pin"} || part->read().soloSlots!=fx->read().soloSlots)
                throw std::runtime_error("Removing one solo cleared another");
            toggleSoloSlots(*fx,{"shape"});
            toggleSoloSlots(*fx,{"pin","shape"});
            if (!fx->read().soloSlots.empty()) throw std::runtime_error("Multi-solo reset");
            trace("Slot solo, multi-solo, reset and visibility synced to split");
            toggleGuide(*fx);
            trace(script("var c=app.project.activeItem;"
                         "if(!c.layer('shape_shape')||c.layer('shape \\u53c2\\u8003\\u7ebf'))throw Error('view names');"
                         "return 'import and view names ok';"));
            { Undo undo(h,"QA");fx->number(Loop,0);fx->number(T1Enabled,1);fx->number(T1Id,old.id("move")); }
            insertAction(*fx,"move");
            script("var c=app.project.activeItem;c.layer(c.numLayers).marker.setValueAtTime(.05,new MarkerValue('own'));");
            auto markerItem=h.activeCompItem();
            auto markerDataBefore=rawData(*fx);
            auto markerLayerBefore=layerReceipt(h,fx->layer,.2);
            auto markerCompBefore=compReceipt(h,markerItem,.2);
            auto written=writeMarkers(*fx).written;
            if (!written) throw std::runtime_error("No fixture events");
            if (rawData(*fx)!=markerDataBefore) throw std::runtime_error("Write markers modified Data");
            if (layerReceipt(h,fx->layer,.2)!=markerLayerBefore || compReceipt(h,markerItem,.2)!=markerCompBefore)
                throw std::runtime_error("Write markers invalidated AE frame cache");
            if (clearMarkers(*fx)!=written || clearMarkers(*fx)!=0) throw std::runtime_error("Clear event count");
            if (rawData(*fx)!=markerDataBefore) throw std::runtime_error("Clear markers modified Data");
            if (layerReceipt(h,fx->layer,.2)!=markerLayerBefore || compReceipt(h,markerItem,.2)!=markerCompBefore)
                throw std::runtime_error("Clear markers invalidated AE frame cache");
            trace("cache after writeMarkers and clearMarkers: Data, layer and comp cache preserved");
            trace(script("var c=app.project.activeItem,m=c.layer(c.numLayers).marker;"
                         "if(m.numKeys!==1 || m.keyValue(1).comment!=='own')throw Error('manual marker');"
                         "return 'cleared events and preserved manual marker';"));
            if (writeMarkers(*fx).written!=written) throw std::runtime_error("Rewrite events");
            if (rawData(*fx)!=markerDataBefore) throw std::runtime_error("Rewrite markers modified Data");
            ++state;
        } else if (state==37) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto prior=fx->read().encode();
            if (replaceFile(*fx,samples()/replacement.file,keep) || fx->read().encode()!=prior)
                throw std::runtime_error("Unconfirmed replacement changed tracks");
            if (!replaceFile(*fx,samples()/replacement.file,restart))
                throw std::runtime_error("Expected fresh replacement");
            auto b=fx->read();
            if (b.action(1)!=replacement.action || fx->value(Loop,0)!=1 || fx->value(T1Enabled,0) || fx->value(T1Id,0)!=1 ||
                !fx->times(ActionId).empty() || !b.parts.empty() || viewFlags(*fx)!=Bones || !b.links.empty())
                throw std::runtime_error("Foreign tracks on replacement");
            trace(script("var c=app.project.activeItem;if(c.numLayers!==4 || !c.layer(3).nullLayer)throw Error('companions');"
                         "if(c.layer(4).marker.numKeys!==1 || c.layer(4).marker.keyValue(1).comment!=='own')throw Error('events');"
                         "c.layer(2).enabled=false;"
                         "return 'replacement kept null';"));
            ++state;
        } else if (state==38) {
            NativePanel panel;
            panel.click(Control::Bones);
            panel.click(Control::Expand);
            if (panel.rows()!=replacement.rows) throw std::runtime_error("Replacement panel");
            panel.click(Control::Constraints);
            if (panel.rows()!=replacement.groups) throw std::runtime_error("Constraint groups");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            clearFile(*fx);
            ++state;
        } else if (state==39) {
            auto fx=Instance::find(h,h.selected());
            if (!fx || h.layerId(fx->layer)!=layerId || !fx->read().file.empty()) throw std::runtime_error("Clear animation");
            trace(script("var c=app.project.activeItem;"
                         "c.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/cleared.png'));return 'cleared';"));
            ++state;
        } else if (state==40) {
            Suite<AEGP_CommandSuite1> commands(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            SAE_CHECK(commands->AEGP_DoCommand(16));
            ++state;
        } else if (state==41) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->read().action(1)!=replacement.action) throw std::runtime_error("Undo clear");
            clearFile(*fx);
            if (!replaceFile(*fx,samples()/L"3.8/spineboy__export/spineboy-pro.skel",{}))
                throw std::runtime_error("Empty effect import");
            if (fx->read().action(1)!="idle" || fx->value(Scale,0)!=440 || fx->value(Loop,0)!=1)
                throw std::runtime_error("Reimport on cleared layer");
            trace("same layer, scale and loop ok");
            state=119;
        } else if (state==119) {
            auto imported=Instance::find(h,Comp(h).find(layerId));
            if (!imported || !sourceFor(h,imported->read())) throw std::runtime_error("Reimported media missing");
            trace("reimported skeleton available");
            testedComp=script("return String(app.project.activeItem.id);");
            // The localized menu can have multiple entries with the effect's
            // display name. Close the console by its registered panel ID.
            Suite<AEGP_PanelSuite1> panels(basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
            auto panelId=reinterpret_cast<const A_u_char*>("SpineAE Console");
            A_Boolean shown=false,front=false;
            SAE_CHECK(panels->AEGP_IsShown(panelId,&shown,&front));
            if (front) SAE_CHECK(panels->AEGP_ToggleVisibility(panelId));
            state=118;
        } else if (state==118) {
            // Let AE finish disposing the old panel before posting the button message.
            trace("console ready to reopen");
            effectCommand(ConsoleButton);
            state=42;
        } else if (state==42 || state==43) {
            Suite<AEGP_PanelSuite1> panels(basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
            A_Boolean shown=false,front=false;
            SAE_CHECK(panels->AEGP_IsShown(reinterpret_cast<const A_u_char*>("SpineAE Console"),&shown,&front));
            if (!shown || !front) {
                if (++frameWaits>4) throw std::runtime_error("Open console");
                return;
            }
            frameWaits=0;
            if (state==42) {
                effectCommand(ConsoleButton);
                ++state;
                return;
            }
            trace("open console twice ok");
            // A matching display name must not redirect the binding to an existing null.
            // Panel focus may leave activeItem null. Return to the tested comp by ID.
            auto bakedName=bakedLayerName("root");
            script("var c=app.project.itemByID("+testedComp+");c.openInViewer();c.layer(3).name='"+bakedName+"';");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (bake(*fx,{{"root",""}},{})!=1) throw std::runtime_error("Create root null");
            script("var c=app.project.activeItem,p=c.layer(1);"
                   "if(!p.nullLayer||p.name!=='"+bakedName+"'||c.layer(4).name!==p.name)throw Error('bone name');"
                   "p.name='custom';");
            if (bake(*fx,{},{},true)!=1) throw std::runtime_error("Refresh root null");
            trace(script("var c=app.project.activeItem;"
                         "if(c.layer(1).name!=='custom'||c.layer(4).name!=='"+bakedName+"')throw Error('refresh name');"
                         "return 'bone name and renamed null ok';"));
            trace("PASS");
            state=99;
        } else if (state==80) {
            // AE may expose the same ICC profile for explicit Rec.709 and None.
            script("app.project.bitsPerChannel=8;app.project.workingSpace='Rec.709 Gamma 2.4';");
            refreshColor(basic,id,Comp(h).comp);
            if (workingSpace()->icc.empty()) throw std::runtime_error("Explicit Rec.709 lost its profile");
            script("app.project.workingSpace='';");
            auto comp=Comp(h).comp;
            auto main=mainWindow(basic);
            if (!IsWindowEnabled(main)) throw std::runtime_error("QA window already disabled");
            {
                // Model the disabled owner of AE's Open Project dialog.
                struct Restore { HWND window; ~Restore() { EnableWindow(window,TRUE); } } restore{main};
                EnableWindow(main,FALSE);
                if (refreshColor(basic,id,comp) || workingSpace()->icc.empty())
                    throw std::runtime_error("Modal color read was not deferred");
            }
            if (!refreshColor(basic,id,comp)) throw std::runtime_error("Color read did not resume");
            trace("Modal color read deferred and resumed");
            if (workingSpace()->revision()) throw std::runtime_error("None enabled a color transform");
            trace("Unmanaged project preserves texture values");
            int x=0;
            for (auto version:{"3.5.51","3.6.32","3.7.90","4.0.31","4.1.17","4.3.75-beta","5.0.00-beta"}) {
                auto tileId=importAsset(h,out/version/"rig.json");
                auto tile=Instance::find(h,Comp(h).find(tileId));
                auto binding=tile->read();
                if (binding.actions.size()>1) {
                    Undo undo(h,"QA");
                    tile->number(T1Enabled,1);
                    tile->number(T1Id,binding.id("plus"));
                    tile->number(T1Weight,50);
                    tile->number(T1Blend,2);
                }
                x+=80;
                script("app.project.activeItem.layer(1).transform.position.setValue(["+std::to_string(x)+",300]);");
            }
            importAsset(h,out/"3.8.99/rig.json");
            script("app.project.activeItem.layer(1).transform.position.setValue([180,180]);");
            layerId=importAsset(h,out/"4.2.43/rig.json");
            ++state;
        } else if (state==81) {
            if (!NativePanel().rows()) throw std::runtime_error("Empty panel");
            trace(script("var c=app.project.activeItem;"
                         "c.layers.addSolid([1,0,0],'red',40,40,1).transform.position.setValue([180,80]);"
                         "c.layers.addSolid([0,1,0],'green',40,40,1).transform.position.setValue([320,80]);"
                         "c.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/standalone.png'));"
                         "c.saveFrameToPng(.2,new File($.getenv('SAE_QA_OUT')+'/phase.png'));"
                         "c.saveFrameToPng(.8,new File($.getenv('SAE_QA_OUT')+'/wrap.png'));"
                         "c.saveFrameToPng(1,new File($.getenv('SAE_QA_OUT')+'/repeat.png'));"
                         "c.saveFrameToPng(1.8,new File($.getenv('SAE_QA_OUT')+'/again.png'));"
                         "return 'mixed runtime tiles';"));
            ++state;
        } else if (state==82) {
            script("var c=app.project.activeItem;c.layers.addSolid([.33,.33,.33],'Gray',640,360,1);");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            SAE_CHECK(h.layers->AEGP_GetCompNumLayers(Comp(h).comp,&layersBeforeGuides));
            if (viewFlags(*fx)!=Bones) throw std::runtime_error("Guide default");
            fx->number(ShowBones,0);
            fx->number(ShowNames,1);
            effectCommand(ShowNames);
            ++state;
        } else if (state==83) {
            trace(script("var c=app.project.activeItem;if(c.numLayers!=="+std::to_string(layersBeforeGuides)+")throw Error('guide layer '+c.numLayers);"
                         "c.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/names.png'));return 'names';"));
            auto fx=Instance::find(h,Comp(h).find(layerId));
            fx->number(ShowNames,0);
            fx->number(ShowPaths,1);
            ++state;
        } else if (state==84) {
            trace(script("app.project.activeItem.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/paths.png'));return 'paths';"));
            auto fx=Instance::find(h,Comp(h).find(layerId));
            for (auto item:guideParams) fx->number(item.param,1);
            ++state;
        } else if (state==85) {
            switch (selectionStep++) {
            case 0:
                trace(script("var c=app.project.activeItem;"
                             "c.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/guides.png'));"
                             "return 'guides';"));
                script("var c=app.project.activeItem,l=c.layer(4);l.effect('SpineAE').selected=false;"
                       "l.selected=true;c.layer(1).selected=true;");
                return;
            case 1:
                trace(script("var c=app.project.activeItem,l=c.layer(4);"
                             "if(c.selectedLayers.length!==2||l.effect('SpineAE').selected)throw Error('multi selection');"
                             "c.layer(1).selected=false;l.transform.position.selected=true;return 'multi selection preserved';"));
                return;
            case 2:
                trace(script("var c=app.project.activeItem,l=c.layer(4);"
                             "if(!l.transform.position.selected||l.effect('SpineAE').selected)throw Error('property selection');"
                             "l.transform.position.selected=false;l.selected=false;c.layer(1).selected=true;return 'property selection preserved';"));
                return;
            case 3: {
                Comp comp(h);
                comp.select(comp.find(layerId));
                return;
            }
            case 4:
                trace(script("var c=app.project.activeItem,l=c.layer(4);"
                             "if(!l.selected||l.effect('SpineAE').selected)throw Error('layer selection hijacked');"
                             "return 'Plain layer selection preserved';"));
                NativePanel().click(Control::Order);
                NativePanel().select(L"slot");
                return;
            case 5: {
                trace(script("var c=app.project.activeItem,l=c.layer(4);"
                             "if(!l.selected||!l.effect('SpineAE').selected)throw Error('panel gizmo focus');"
                             "return 'Gizmo active on panel interaction';"));
                auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
                auto picker=reinterpret_cast<PickPanel*>(SendMessageW(receiver,pickMessage,0,layerId));
                if (!picker || picker->pickedSlots()!=std::vector<std::string>{"slot"})
                    throw std::runtime_error("Slot overlay selection");
                NativePanel panel;
                picker->pickSlot("pin",false);
                if (!picker->slotPage() || picker->pickedSlots()!=std::vector<std::string>{"pin"} || panel.rows()!=4)
                    throw std::runtime_error("Slot pick through filter");
                picker->pickSlot("slot",false);
                panel.hoverRow(3);
                if (picker->hoveredGuide().slot!="slot") throw std::runtime_error("Slot hover");
                panel.click(Control::Bones);
                if (!picker->pickedSlots().empty() || !picker->hoveredGuide().empty())
                    throw std::runtime_error("Slot overlay retained");
                panel.hoverRow(1);
                if (picker->hoveredGuide().pin.name!="root" || !picker->pickedTargets().empty())
                    throw std::runtime_error("Bone hover");
                trace("Slot and bone hover, selection and clearing");
                break;
            }
            }
            auto fx=Instance::find(h,Comp(h).find(layerId));
            for (auto item:guideParams) fx->number(item.param,0);
            effectCommand(ShowBones);
            selectionStep=0;
            ++state;
        } else if (state==86) {
            switch (selectionStep++) {
            case 0: {
                auto fx=Instance::find(h,Comp(h).find(layerId));
                if (viewFlags(*fx)) throw std::runtime_error("Guides still enabled");
                script("app.project.activeItem.saveFrameToPng(0,new File($.getenv('SAE_QA_OUT')+'/without.png'));");
                NativePanel().click(Control::LockTarget);
                script("var c=app.project.activeItem,m=app.project.items.addComp('Main',640,360,1,2,30);"
                       "m.layers.add(c);m.openInViewer();");
                return;
            }
            case 1: {
                NativePanel panel;
                panel.click(Control::Bones);
                auto receiver=static_cast<HWND>(GetPropW(mainWindow(basic),consoleKey));
                auto picker=reinterpret_cast<PickPanel*>(SendMessageW(receiver,pickMessage,0,layerId));
                if (!picker) throw std::runtime_error("Lost locked layer");
                picker->picked({{"root"}},false);
                panel.click(Control::Create);
                return;
            }
            case 2: {
                trace(script("var m=app.project.activeItem;"
                             "if(m.name!='Main'||m.numLayers!=1||m.layer(1).source.numLayers!="+
                             std::to_string(layersBeforeGuides+1)+")throw Error('nested edit');"
                             "return 'nested comp edit ok';"));
                NativePanel().click(Control::LockTarget);
                return;
            }
            case 3:
                if (NativePanel().visible(Control::LockTarget)) throw std::runtime_error("Panel did not unlock");
                NativePanel().drop(out/"4.2.43/rig.json");
                return;
            case 4: {
                auto fx=Instance::find(h,h.selected());
                if (!fx || fx->read().file.filename()!="rig.json") throw std::runtime_error("Drop import failed");
                trace("panel drop import ok");
                trace("PASS");
                state=99;
            }
            }
        } else if (state==52) {
            auto dir=out/"points";
            preparePoints(dir);
            std::ofstream(dir/"shape.json")<<springJson(Version::v42,"4.2.43");
            layerId=importAsset(h,dir/"shape.json");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            initialAction(*fx,"jump");
            Undo undo(h,"Motion QA");
            fx->number(Align,1);
            if (fx->value(MotionEnabled,0)) throw std::runtime_error("Motion influence must default to off");
            fx->number(MotionEnabled,1);
            ++state;
        } else if (state==53) {
            trace(script(influenceRamp(MoveInfluence)+R"JS(
                var c=app.project.activeItem,l=c.layer(1),e=l.effect(1),p=l.transform.position;
                var d=$.getenv('SAE_QA_OUT');
                function save(t,n){c.saveFrameToPng(t,new File(d+'/'+n+'.png'));}
                for(var i=1;i<=e.numProperties;i++) {
                    if(e(i).canSetExpression&&e(i).expressionError)throw Error(i+' '+e(i).expressionError);
                }
                p.setValueAtTime(.4,[320,180]);p.setValueAtTime(.5,[380,180]);
                save(.5,'move');save(.6,'settle');save(.5,'revisit');
                // Only the intervening path changes. Both endpoint transforms stay fixed.
                p.setValueAtTime(.45,[480,180]);save(.5,'detour');
                p.removeKey(2);save(.5,'restored');
                ramp(e,'move-ramp');
                p.setValueAtTime(.4,[380,180]);save(.5,'static');
                p.removeKey(2);p.removeKey(1);p.setValue([320,180]);
                p.expression='[320+linear(time,.4,.5,0,60),180]';
                save(.5,'expression');
                p.expression='';
                var n=c.layers.addNull();n.transform.position.setValue([320,180]);l.parent=n;
                n.transform.position.expression='[320+linear(time,.4,.5,0,60),180]';
                save(.5,'parent');
                return 'world translation';
            )JS"));
            ++state;
        } else if (state==54) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto center=fx->world(WorldCenter,.5);
            trace("AE center "+std::to_string(center.x)+" "+std::to_string(center.y));
            { Undo undo(h,"Move off");fx->number(MoveInfluence,0); }
            trace(script(influenceRamp(TurnInfluence)+R"JS(
                var c=app.project.activeItem,n=c.layer(1),l=c.layer(2),d=$.getenv('SAE_QA_OUT');
                function save(n){c.saveFrameToPng(.5,new File(d+'/'+n+'.png'));}
                save('move-off');
                n.transform.position.expression='';
                n.transform.rotation.expression='linear(time,.4,.5,0,60)';
                save('parent-angle');
                n.transform.rotation.expression='';
                l.transform.rotation.setValueAtTime(.4,0);l.transform.rotation.setValueAtTime(.5,60);
                save('angle');
                ramp(l.effect(1),'turn-ramp');
                return 'world rotation';
            )JS"));
            { Undo undo(h,"Turn off");fx->number(TurnInfluence,0); }
            ++state;
        } else if (state==55) {
            trace(script(R"JS(
                var c=app.project.activeItem,n=c.layer(1),l=c.layer(2),d=$.getenv('SAE_QA_OUT');
                c.saveFrameToPng(.5,new File(d+'/turn-off.png'));
                l.transform.rotation.removeKey(2);l.transform.rotation.removeKey(1);l.transform.rotation.setValue(0);
                var outer=c.layers.addNull();
                outer.transform.position.setValue([320,180]);n.parent=outer;
                outer.transform.position.expression='[320+linear(time,.4,.5,0,60),180]';
                return 'nested parents';
            )JS"));
            auto fx=Instance::find(h,Comp(h).find(layerId));
            { Undo undo(h,"Move on");fx->number(MoveInfluence,100); }
            ++state;
        } else if (state==56) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            split(*fx,{{{"tile"}}});
            trace(script(influenceRamp(MoveInfluence)+R"JS(
                var c=app.project.activeItem,child;
                for(var j=1;j<=c.numLayers;j++){
                    var l=c.layer(j);
                    if(l.parent && l.effect.numProperties && l.parent.effect.numProperties) {
                        l.parent.effect(1).name="Renamed FX";
                        child=l.effect(1);
                        break;
                    }
                }
                if(!child)throw Error("missing child");
                for(var i=1;i<=child.numProperties;i++) {
                    var prop=child(i);
                    if(prop.canSetExpression && prop.expressionEnabled) {
                        prop.valueAtTime(.5,false);
                        if(prop.expressionError)throw Error(prop.expressionError);
                    }
                }

                var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT');
                c.saveFrameToPng(.5,new File(d+'/nested.png'));
                ramp(l.parent.effect(1),'nested-ramp');
                c.layer(1).transform.position.expression='[380,180]';
                c.saveFrameToPng(.5,new File(d+'/nested-static.png'));
                return 'parent edit';
            )JS"));
            ++state;
        } else if (state==57) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            split(*fx,{});
            { Undo undo(h,"Turn on");fx->number(TurnInfluence,100); }
            trace(script(R"JS(
                var c=app.project.activeItem,o=c.layer(1),n=c.layer(2),l=c.layer(3),d=$.getenv('SAE_QA_OUT');
                o.transform.position.expression='';
                n.transform.position.setValue([20,0]);
                o.transform.rotation.expression='linear(time,.4,.5,0,60)';
                c.saveFrameToPng(.5,new File(d+'/orbit.png'));
                o.transform.rotation.expression='';
                n.transform.position.setValue([0,0]);
                l.transform.anchorPoint.setValue([300,180]);
                l.transform.rotation.expression='linear(time,.4,.5,0,60)';
                c.saveFrameToPng(.5,new File(d+'/anchor.png'));
                l.transform.rotation.expression='';
                l.transform.anchorPoint.setValue([320,180]);
                o.transform.position.expression='[320+linear(time,.4,.5,0,60),180]';
                return 'offset pivot';
            )JS"));
            ++state;
        } else if (state==58) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (bake(*fx,{{"spring",""}},{true,true,false})!=1) throw std::runtime_error("Motion bake");
            auto pin=Comp(h).find(fx->read().links.front().layer);
            Stream position(h,pin,AEGP_LayerStream_POSITION);
            auto p=Value(h,position,ticks(.5)).data.val.three_d;
            trace("baked spring "+std::to_string(p.x)+" "+std::to_string(p.y));
            if (!(std::abs(p.x-342)<1 && std::abs(p.y-180)<1)) throw std::runtime_error("Motion bake position");
            auto copy=std::stoi(script(R"JS(
                var c=app.project.activeItem,l=c.layer(1).parent;
                if(Math.abs(l.outPoint-c.duration)>.01)throw Error('initial layer length');
                c.duration+=2;
                var copy=l.duplicate();
                copy.outPoint=c.duration;
                if(copy.source.duration<c.duration || copy.outPoint<c.duration-.01)throw Error('short source');
                return String(copy.id);
            )JS"));
            auto duplicate=Instance::find(h,Comp(h).find(copy));
            if (!duplicate || !duplicate->read().links.empty() || bake(*duplicate,{},{},true)!=0 ||
                bake(*duplicate,{{"spring",""}},{})!=1 || duplicate->read().links.front().layer==h.layerId(pin))
                throw std::runtime_error("Duplicated bake ownership");
            trace("independent duplicate and extended duration");
            auto boy=importAsset(h,out/L"素材/spineboy-pro.json");
            auto actor=Instance::find(h,Comp(h).find(boy));
            auto source=sourceFor(h,actor->read());
            auto& ik=source->rig().ik;
            std::vector<ConstraintKey> batch={{Node::ik,ik.at(0).name},{Node::ik,ik.at(1).name}};
            bool rejected=false;
            try { changeConstraints(*actor,{batch[0],{Node::ik,"missing"}},true); }
            catch (const std::runtime_error&) { rejected=true; }
            if (!rejected || !actor->read().ikDrivers.empty()) throw std::runtime_error("Partial IK bind");
            if (changeConstraints(*actor,batch,true)!=2 || changeConstraints(*actor,batch,true)!=0)
                throw std::runtime_error("Batch IK");
            auto drivers=actor->read().ikDrivers;
            if (drivers.at(0).layer==drivers.at(1).layer || drivers[0].slot==drivers[1].slot)
                throw std::runtime_error("Shared IK control");
            auto slot=drivers.back().slot;
            auto target=actor->world(ikPosParam(slot),0);
            script("var n=app.project.activeItem.layer(1);n.name='renamed IK';"
                   "var copy=n.duplicate();copy.name=n.name;copy.transform.position.setValue([0,0]);");
            auto moved=actor->world(ikPosParam(slot),0);
            if (target.z<-900000 || moved.z<-900000 || target.x!=moved.x || target.y!=moved.y)
                throw std::runtime_error("IK followed a duplicate");
            trace("renamed IK and duplicated null");
            // Keep two distinct histories of one physics rig plus a split and
            // an IK actor for the serial / MFR pixel comparison in farm.py.
            bindBones(*duplicate,{"root"});
            script("var c=app.project.activeItem,n=c.layer(1),p=n.transform.position;"
                   "p.setValueAtTime(0,p.value);p.setValueAtTime(1,[160,120]);");
            split(*duplicate,{{{"tile"}}});
            script("app.project.save(new File($.getenv('SAE_QA_OUT')+'/multi.aep'));");
            bool reported=false;
            auto release=[&](AssetUpdate& update) {
                for (auto& row:update.rows) if (row.kind==Change::ik) reported=true;
                return true;
            };
            if (!replaceFile(*actor,out/"points/shape.json",keep,release) || !reported || !actor->read().ikDrivers.empty())
                throw std::runtime_error("Missing IK conflict");
            A_Boolean enabled=true;
            SAE_CHECK(h.streams->AEGP_GetExpressionState(h.id,actor->stream(ikPosParam(slot)).ref,&enabled));
            if (enabled || Value(h,actor->stream(ikLayerParam(slot)),ticks(0)).data.val.layer_id)
                throw std::runtime_error("IK slot still active");
            trace("released missing IK");
            trace("PASS");state=99;
        } else if (state==101) {
            auto dir=out/"points";
            preparePoints(dir);
            auto original=out/"original";
            fs::create_directories(original);
            for (auto file:{"shape.json","shape.atlas","shape.png"})
                fs::copy_file(dir/file,original/file,fs::copy_options::overwrite_existing);
            layerId=importAsset(h,original/"shape.json");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto accept=[](const std::wstring&,bool confirm){return confirm;};
            if (manageFiles(h,Command::relinkFiles,dir,accept)!=1 || fx->read().file!=dir/"shape.json")
                throw std::runtime_error("Relink assets");
            trace("relinked assets");
            initialAction(*fx,"idle");
            arrange(*fx,{Command::append,layerId,{},{},{"move"}});
            arrange(*fx,{Command::transition,layerId,{},{},{"move"},1,0,0,.1});
            arrange(*fx,{Command::drop,layerId,{},{},{"move"},.5,0,1});
            toggleTrack(*fx,1);
            bake(*fx,{{"joint",""}},{});
            pinId=fx->read().links.at(0).layer;
            pinX=Value(h,Stream(h,Comp(h).find(pinId),AEGP_LayerStream_POSITION),ticks(0)).data.val.three_d.x;
            auto asset=fixture();
            std::string json(reinterpret_cast<const char*>(asset.bytes.data()));
            auto change=[&](std::string a,std::string b) {
                for (size_t i=0;(i=json.find(a,i))!=std::string::npos;i+=b.size()) json.replace(i,a.size(),b);
            };
            change("\"move\"","\"stride\"");
            change("\"joint\"","\"wrist\"");
            change("\"x\":5","\"x\":35");
            change("\"time\":1,\"value\":90","\"time\":0.5,\"value\":90");
            change("\"idle\":","\"extra\":{},\"idle\":");
            std::ofstream(dir/"shape.json",std::ios::binary)<<json;
            state=107;
        } else if (state==107) {
            NativePanel().click(Control::LockTarget);
            script("var c=app.project.activeItem;for(var i=1;i<=c.numLayers;i++)c.layer(i).selected=i==c.numLayers;");
            ++state;
        } else if (state==108) {
            if (!NativePanel().visible(Control::LockTarget) || h.layerId(h.selected())==layerId)
                throw std::runtime_error("Panel did not stay locked");
            NativePanel().click(Control::LockTarget);
            ++state;
        } else if (state==109) {
            if (NativePanel().visible(Control::LockTarget)) throw std::runtime_error("Panel did not unlock");
            Comp comp(h);
            comp.select(comp.find(layerId));
            trace("panel lock and unlock ok");
            state=102;
        } else if (state==102) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto before=fx->read().encode();
            if (reload(*fx,[](AssetUpdate&){return false;}) || before!=fx->read().encode() ||
                fx->times(ActionId)!=std::vector<double>{0,1}) throw std::runtime_error("Cancel changed project");
            trace("cancel preserved tracks and bindings");
            NativePanel().click(Control::Actions);
            if (!reload(*fx,[](AssetUpdate& update) {
                if (update.rows.size()!=3 || update.added!=2) throw std::runtime_error("Update diff");
                update.refresh=true;
                update.cycles=true;
                for (auto& row:update.rows) {
                    auto& options=update.options.at(row.kind);
                    for (size_t i=0;i<options.size();++i)
                        if (options[i].name=="stride" || options[i].name=="wrist") row.choice=int(i);
                }
                return true;
            })) throw std::runtime_error("Review cancelled");
            ++state;
        } else if (state==103) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            auto pin=Comp(h).find(pinId);
            if (!pin || b.links.at(0).layer!=pinId || fx->value(T1Enabled,0)!=0)
                throw std::runtime_error("Lost layer or muted overlay");
            auto x=Value(h,Stream(h,pin,AEGP_LayerStream_POSITION),ticks(0)).data.val.three_d.x;
            bool old=fx->times(ActionId)==std::vector<double>{0,1} && b.links[0].target.name=="joint" &&
                b.transition(0,1)==.1 && std::abs(x-pinX)<.01 && b.action(int(fx->value(T1Id,.5)))=="move";
            bool current=fx->times(ActionId)==std::vector<double>{0,.5} && b.links[0].target.name=="wrist" &&
                b.transition(0,.5)==.1 && std::abs(x-pinX)>1 && b.action(int(fx->value(T1Id,.5)))=="stride" &&
                b.action(int(fx->value(ActionId,.5)))=="stride" && b.id("extra")>0;
            if (!checkHistory("Reload, retime, remap and bake",old,current)) return;
            ++state;
        } else if (state==104) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            preparePoints(out/"points");
            if (!replaceFile(*fx,out/"points"/"shape.json",keep,[](AssetUpdate&){return true;}))
                throw std::runtime_error("Placeholder review");
            auto b=fx->read();
            Timeline tl(sourceFor(h,b)->rig(),fx->playback(b));
            std::vector<SaKey> keys;
            tl.resolve(.8,.75,keys);
            if (!keys.empty() || b.links.at(0).layer!=pinId || fx->times(ActionId)!=std::vector<double>{0,.5})
                throw std::runtime_error("Missing clip lost boundary");
            tl.resolve(.2,.1,keys);
            if (keys.size()!=1) throw std::runtime_error("Valid clip missing");
            trace("missing action and pin preserved, valid clip still plays");
            Undo edit(h,"QA timing");
            fx->number(Rate,75);fx->number(T1Weight,33);fx->number(Scale,145);
            ++state;
        } else if (state==105) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto file=out/L"素材/spineboy-pro.json";
            auto prior=fx->read();
            bool asked=false;
            auto cancel=[&](const fs::path& current,const fs::path& incoming) {
                asked=current==prior.file && incoming==file;
                return ReplaceMode::cancel;
            };
            auto unexpected=[](AssetUpdate&)->bool {throw std::runtime_error("Unexpected compatibility dialog");};
            if (replaceFile(*fx,file,cancel,unexpected) || !asked || fx->read().encode()!=prior.encode() ||
                fx->times(ActionId)!=std::vector<double>{0,.5}) throw std::runtime_error("Cancel replacement");
            if (!replaceFile(*fx,file,restart,unexpected)) throw std::runtime_error("Restart failed");
            ++state;
        } else if (state==106) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            if (!Comp(h).find(pinId) || fx->value(Scale,0)!=145) throw std::runtime_error("Lost null or transform");
            bool old=b.links.size()==1 && b.links.front().layer==pinId && b.file.filename()=="shape.json" &&
                fx->times(ActionId)==std::vector<double>{0,.5} && fx->value(Rate,0)==75 &&
                fx->value(T1Weight,0)==33 && b.transition(0,.5)==.1;
            bool fresh=b.file.filename()=="spineboy-pro.json" && b.links.empty() && b.action(1)=="idle" &&
                fx->times(ActionId).empty() && fx->times(T1Id).empty() && fx->value(T1Enabled,0)==0 &&
                fx->value(Rate,0)==100 && fx->value(T1Weight,0)==100 && b.transition(0,.5)<0;
            if (!checkHistory("Fresh replacement kept null and transform",old,fresh)) return;
            trace("PASS");state=99;
        } else if (state==60) {
            auto dir=out/"points";preparePoints(dir);
            layerId=importAsset(h,dir/"shape.json");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            initialAction(*fx,"idle");
            visibility(*fx,TrackGroup,false);
            setEmptyTrack(*fx,3,true);
            visibility(*fx,TrackGroup,true);
            visibility(*fx,T1Group,false);
            visibility(*fx,T3Group,true);
            setEmptyTrack(*fx,3,false);
            visibility(*fx,T3Group,false);
            visibility(*fx,TrackGroup,false);
            trace("Empty overlay visibility");
            { Undo undo(h,"QA");fx->number(Rate,200);fx->number(Scale,440); }
            ++state;
        } else if (state==61) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto first=fx->switches(fx->read(),0);
            if (first.size()!=1 || std::abs(first.front().range.length-.5)>1e-5)
                throw std::runtime_error("Initial single cycle");
            script("var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT');"
                   "c.saveFrameToPng(.2,new File(d+'/first.png'));"
                   "c.saveFrameToPng(.7,new File(d+'/repeat.png'));"
                   "c.saveFrameToPng(.1,new File(d+'/different.png'));");
            NativePanel().click(Control::Actions);
            ++state;
        } else if (state==62) {
            NativePanel panel;
            auto start=std::chrono::steady_clock::now();
            auto [lift,actual]=panel.resizeTimeline();
            auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start);
            trace("Timeline splitter +"+std::to_string(actual)+"px, 240 moves and 60 repaints in "+std::to_string(elapsed.count())+" ms");
            if (actual!=lift) throw std::runtime_error("Expected timeline growth of "+std::to_string(lift)+"px");
            panel.click(Control::WideTimeline);
            panel.scrubRuler(false);
            state=47;
        } else if (state==47) {
            trace(script("var t=app.project.activeItem.time;if(Math.abs(t-.75)>.034)throw Error('scrub time '+t);return 'ruler held '+t;"));
            NativePanel().scrubRuler(true);
            state=48;
        } else if (state==48) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (std::abs(fx->current()-1.25)>.034 || !fx->times(ActionId).empty())
                throw std::runtime_error("Ruler scrub changed clips or missed layer time");
            trace(script("var t=app.project.activeItem.time;if(Math.abs(t-1.25)>.034)throw Error('comp time');return 'ruler seek '+t;"));
            NativePanel().click(Control::WideTimeline);
            trace("Wide timeline scrub, burst redraw and dock");
            pinX=fx->current();
            NativePanel().shortcut(VK_RIGHT,true);
            state=120;
        } else if (state==120) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (std::abs(fx->current()-pinX-1./30)>1e-5 || !fx->times(ActionId).empty())
                throw std::runtime_error("Frame step changed loop or edits");
            NativePanel().shortcut(VK_LEFT,true,true);
            ++state;
        } else if (state==121) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (std::abs(fx->current()-pinX+9./30)>1e-5 || !fx->times(ActionId).empty())
                throw std::runtime_error("Ten frame seek");
            trace("Ctrl and Ctrl+Shift frame steps preserve actual loop");
            NativePanel panel;
            panel.dragMain(.25,0,.25,0);
            panel.shortcut('D',true);
            ++state;
        } else if (state==122) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId)!=std::vector<double>{0,.5}) throw std::runtime_error("Ctrl+D copy");
            NativePanel().shortcut(VK_RIGHT,false,true,true);
            ++state;
        } else if (state==123) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto t=fx->times(ActionId);
            if (t.size()!=2 || t.front()!=0 || std::abs(t.back()-.5-10./30)>1e-5 || std::abs(fx->current()-pinX+9./30)>1e-5)
                throw std::runtime_error("Alt+Shift nudge copy");
            NativePanel().historyKey(false);
            ++state;
        } else if (state==124) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId)!=std::vector<double>{0,.5}) throw std::runtime_error("Undo nudge");
            NativePanel().historyKey(false);
            ++state;
        } else if (state==125) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (!fx->times(ActionId).empty()) throw std::runtime_error("Undo copy");
            trace("Ctrl+D and Alt+Shift nudge retain original, undo twice ok");
            NativePanel().doubleClickAction(L"move");
            state=46;
        } else if (state==46) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto times=fx->times(ActionId);
            trace("append history "+std::to_string(historyStep)+" keys "+std::to_string(times.size()));
            if (historyStep%2 ? !times.empty() : times!=std::vector<double>{0,.5})
                throw std::runtime_error("Append history");
            if (historyStep<2) NativePanel().click(historyStep?Control::RedoAction:Control::UndoAction);
            else NativePanel().historyKey(historyStep==3);
            if (++historyStep==4) {historyStep=0;state=63;}
        } else if (state==63) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId)!=std::vector<double>{0,.5} || fx->current()!=.5 ||
                fx->value(ActionId,0)!=fx->read().id("idle") || fx->value(ActionId,.5)!=fx->read().id("move"))
                throw std::runtime_error("Panel append");
            auto binding=fx->read();
            Timeline timeline(sourceFor(h,binding)->rig(),fx->playback(binding));
            std::vector<SaKey> keys;
            timeline.resolve(.5,.49,keys);
            if (keys.size()!=1 || keys.back().mix!=0) throw std::runtime_error("Adjacent main clips mixed");
            script("var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT');"
                   "c.saveFrameToPng(1.2,new File(d+'/sequence.png'));");
            trace("double click append at 200% ok");
            arrange(*fx,{Command::drop,layerId,{},{},{"idle"},1.5});
            ++state;
        } else if (state==64) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId)!=std::vector<double>{0,.5,1.5}) throw std::runtime_error("Drop");
            arrange(*fx,{Command::moveSwitch,layerId,{},{},{"move"},1,.5});
            ++state;
        } else if (state==65) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId)!=std::vector<double>{0,1,1.5} || fx->current()!=.5 ||
                fx->value(ActionId,.75)!=fx->read().id("idle") || fx->value(ActionId,1.25)!=fx->read().id("move"))
                throw std::runtime_error("Move switch");
            trace("drop and move ok");
            ++state;
        } else if (state==66) {
            Suite<AEGP_CommandSuite1> commands(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            SAE_CHECK(commands->AEGP_DoCommand(16));
            ++state;
        } else if (state==67) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto times=fx->times(ActionId);
            // Undo move and drop, then redo both. Check the actual keys and values
            // before each next request, including the final return to the drop.
            const bool moved=historyStep==3;
            const auto expected=historyStep==1?std::vector<double>{0,.5}:
                                std::vector<double>{0,moved?1.:.5,1.5};
            if (times!=expected || fx->value(Scale,0)!=440 ||
                fx->value(ActionId,.75)!=fx->read().id(moved?"idle":"move"))
                throw std::runtime_error("Move/drop history step "+std::to_string(historyStep));
            if (historyStep<4) {
                NativePanel panel;
                if (historyStep%2) panel.click(historyStep==1?Control::RedoAction:Control::UndoAction);
                else panel.historyKey(historyStep==2);
                ++historyStep;
                return;
            }
            historyStep=0;
            trace("undo move ok, two-step undo/redo with panel and keyboard ok");
            arrange(*fx,{Command::removeSwitch,layerId,{},{},{"move"},.5});
            ++state;
        } else if (state==68) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId)!=std::vector<double>{0,1.5} || fx->value(ActionId,.75)!=fx->read().id("idle"))
                throw std::runtime_error("Remove switch");
            trace("remove ok");
            NativePanel panel;
            if (panel.visible(Control::Overlay1) || panel.visible(Control::Overlay2))
                throw std::runtime_error("Empty overlays visible");
            panel.click(Control::AddLane);
            if (!panel.visible(Control::Overlay1) || !panel.visible(Control::Close1) || panel.visible(Control::Overlay2) ||
                fx->value(T1Enabled,0) || !fx->times(T1Id).empty()) throw std::runtime_error("Show empty overlay");
            trace("added empty overlay without starting playback");
            { Undo undo(h,"QA muted key");fx->stream(T2Id).setKey(ticks(0),scalar(fx->read().id("move")),true); }
            arrange(*fx,{Command::drop,layerId,{},{},{"move"},.2,0,1});
            ++state;
        } else if (state==69) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            visibility(*fx,TrackGroup,true);
            visibility(*fx,T1Group,true);
            visibility(*fx,T3Group,false);
            if (!fx->value(T1Enabled,0) || fx->times(T1Id)!=std::vector<double>{.2})
                throw std::runtime_error("First overlay drop");
            if (fx->playback(fx->read()).tracks[1].actions.at(0).at!=.2) throw std::runtime_error("Overlay start");
            NativePanel panel;
            if (fx->value(T2Enabled,0) || fx->times(T2Id)!=std::vector<double>{0})
                throw std::runtime_error("Muted overlay stream changed");
            // AE dispatches panel refreshes on idle, after the undo group closes.
            if (!panel.visible(Control::Enable2) || panel.visible(Control::Close2)) {
                if (++frameWaits>4) throw std::runtime_error("Hidden muted overlay key");
                return;
            }
            frameWaits=0;
            { Undo undo(h,"QA clear key");fx->stream(T2Id).clearKeys(); }
            panel.click(Control::Overlay1);panel.select(L"idle");panel.actionKey(VK_RETURN);
            state=44;
        } else if (state==44) {
            NativePanel panel;
            panel.boxFirstClips();
            panel.actionKey(VK_DELETE);
            state=45;
        } else if (state==45) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(ActionId)!=std::vector<double>{1.5} || fx->times(T1Id)!=std::vector<double>{1.2})
                throw std::runtime_error("Marquee delete");
            NativePanel().click(Control::UndoAction);
            state=70;
        } else if (state==70) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(T1Id)!=std::vector<double>{.2,1.2}) throw std::runtime_error("Overlay append");
            if (fx->times(ActionId)!=std::vector<double>{0,1.5}) throw std::runtime_error("Marquee undo");
            trace("marquee delete across tracks and single undo ok");
            NativePanel().click(Control::Close2);
            trace("muted overlay shown until empty and closed");
            script("app.project.activeItem.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/auto-cut.png'));");
            arrange(*fx,{Command::trim,layerId,{},{},{"move"},.2,0,1,-1,0,{1.5,1}});
            state=97;
        } else if (state==97) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            script("app.project.activeItem.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/auto-mix.png'));");
            arrange(*fx,{Command::trim,layerId,{},{},{"move"},.2,0,1,-1,0,{}});
            arrange(*fx,{Command::transition,layerId,{},{},{"idle"},1.2,0,1,.5});
            state=71;
        } else if (state==71) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto playback=fx->playback(fx->read());
            if (playback.tracks[1].actions.at(1).mix!=.5 || playback.tracks[0].actions.at(1).mix!=-1)
                throw std::runtime_error("Isolated mix");
            script("app.project.activeItem.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/mix.png'));");
            arrange(*fx,{Command::transition,layerId,{},{},{"idle"},1.2,0,1,0});
            ++state;
        } else if (state==72) {
            auto mix=Instance::find(h,Comp(h).find(layerId))->read().transition(1,1.2);
            if (!checkHistory("Overlay transition",mix==.5,mix==0)) return;
            script("app.project.activeItem.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/cut.png'));");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            arrange(*fx,{Command::moveSwitch,layerId,{},{},{"idle"},1,1.2,1});
            ++state;
        } else if (state==73) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            if (b.transition(1,1)!=0 || b.transition(1,1.2)>=0) throw std::runtime_error("Move transition");
            arrange(*fx,{Command::drop,layerId,{},{},{"idle"},0,0,2});
            arrange(*fx,{Command::drop,layerId,{},{},{"move"},1,0,2});
            arrange(*fx,{Command::transition,layerId,{},{},{"move"},1,0,2,.3});
            ++state;
        } else if (state==74) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            if (!NativePanel().visible(Control::Enable2)) throw std::runtime_error("Missing populated overlay");
            if (b.transition(1,1)!=0 || b.transition(2,1)!=.3 || !fx->value(T2Enabled,0) ||
                fx->times(ActionId)!=std::vector<double>{0,1.5}) throw std::runtime_error("Overlay mix isolation");
            arrange(*fx,{Command::removeSwitch,layerId,{},{},{"idle"},1,0,1});
            arrange(*fx,{Command::transition,layerId,{},{},{"move"},1,0,2,-1});
            if (fx->read().transition(1,1)>=0 || fx->read().transition(2,1)>=0)
                throw std::runtime_error("Clear transition");
            arrange(*fx,{Command::moveSwitch,layerId,{},{},{"move"},.4,.2,1});
            if (fx->times(T1Id)!=std::vector<double>{.4}) throw std::runtime_error("Move overlay start");
            trace("two overlay tracks and independent transitions ok");
            { Undo undo(h,"QA");fx->number(Warmup,3);fx->number(T1Rate,200); }
            if (fx->playback(fx->read()).warmupCycles!=3) throw std::runtime_error("Warm-up cycles");
            arrange(*fx,{Command::append,layerId,{},{},{"idle","move"},0,0,1});
            ++state;
        } else if (state==75) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            if (fx->times(T1Id).size()!=3 || fx->value(T1Id,1.5)!=fx->read().id("move"))
                throw std::runtime_error("Batch append");
            trace("warm-up cycles and batch append ok");
            arrange(*fx,{Command::moveSwitch,layerId,{},{},{"move"},.9,1.4,1,-1,2});
            if (fx->times(T1Id)!=std::vector<double>{.4,.9,1.9}) throw std::runtime_error("Two cycles");
            trace("two cycles at double speed ok");
            arrange(*fx,{Command::trim,layerId,{},{},{"move"},.4,0,1,-1,0,{.25,0,1}});
            arrange(*fx,{Command::transition,layerId,{},{},{"move"},.4,0,1,.3});
            auto first=fx->playback(fx->read()).tracks[1].actions.front();
            if (first.mix!=.3 || first.range.length!=.25 || first.range.loop) throw std::runtime_error("Trim and fade");
            arrange(*fx,{Command::trim,layerId,{},{},{"idle"},.9,0,1,-1,2});
            auto span=fx->read().range(1,.9);
            if (std::abs(span.length-1)>1e-5 || span.loop!=1) throw std::runtime_error("Repeat span");
            auto saved=fx->read();
            Timeline mirrored(sourceFor(h,saved)->rig(),fx->playback(saved));
            if (!fx->placement(.5,fx->width,fx->height,mirrored).flipX ||
                fx->placement(.8,fx->width,fx->height,mirrored).flipX) throw std::runtime_error("Clip flip");
            trace("clip ranges ok");
            script("var c=app.project.activeItem; c.layers.addNull().selected=true;");
            ++state;
        } else if (state==76) {
            if (!h.selected() || h.layerId(h.selected())==layerId || !NativePanel().animationVisible())
                throw std::runtime_error("Animation panel on unrelated layer");
            script("var c=app.project.activeItem;for(var i=1;i<=c.numLayers;i++)c.layer(i).selected=false;");
            ++state;
        } else if (state==77) {
            if (h.selected() || !NativePanel().animationVisible()) throw std::runtime_error("Animation panel deselected");
            Comp comp(h);
            comp.select(comp.find(layerId));
            ++state;
        } else if (state==78) {
            if (h.layerId(h.selected())!=layerId || !NativePanel().animationVisible())
                throw std::runtime_error("Animation tab lost");
            trace("animation retained through other layer, deselect and reselect");
            layerId=importAsset(h,out/"points"/"shape.json");
            auto fx=Instance::find(h,Comp(h).find(layerId));
            initialAction(*fx,"idle");
            auto speed=[&](double rate) {
                auto span=fx->switches(fx->read(),0).front().range;
                span.rate=rate;
                arrange(*fx,{Command::trim,layerId,{},{},{"idle"},0,0,0,-1,0,span});
                return fx->playback(fx->read()).tracks[0].actions.front().range.length;
            };
            auto duration=fx->switches(fx->read(),0).front().range.length;
            if (duration<=0 || speed(.5)!=duration*2 || speed(1)!=duration)
                throw std::runtime_error("Natural speed edit");
            arrange(*fx,{Command::trim,layerId,{},{},{"idle"},0,0,0,-1,0,{2,1,1}});
            if (std::abs(speed(.5)-4)>1e-5 || std::abs(speed(1)-2)>1e-5)
                throw std::runtime_error("Loop speed edit");
            trace("half speed stretches two seconds to four and restores");
            arrange(*fx,{Command::trim,layerId,{},{},{"idle"},0,0,0,-1,0,{.5,1,1}});
            arrange(*fx,{Command::append,layerId,{},{},{"move"}});
            arrange(*fx,{Command::transition,layerId,{},{},{"move"},.5,0,0,.25});
            state=92;
        } else if (state==92) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            Request op{Command::moveSwitch,layerId,{},{},{"idle"},1,0};
            op.reorder=1;
            arrange(*fx,op);
            ++state;
        } else if (state==93) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto c=fx->switches(fx->read(),0);
            if (c.size()!=2 || c[0].name!="move" || c[0].at!=0 || c[0].mix!=.25 ||
                c[1].at!=1 || c[1].name!="idle" || c[1].range.flip!=1 || c[1].range.length!=.5)
                throw std::runtime_error("Unequal reorder");
            trace("reorder metadata ok");
            ++state;
        } else if (state==94) {
            Suite<AEGP_CommandSuite1> commands(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            SAE_CHECK(commands->AEGP_DoCommand(16));
            ++state;
        } else if (state==95) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto c=fx->switches(fx->read(),0);
            if (c.size()!=2 || c[0].name!="idle" || c[0].range.flip!=1 || c[1].at!=.5 || c[1].mix!=.25)
                throw std::runtime_error("Undo reorder");
            Request op{Command::moveSwitch,layerId,{},{},{"idle"},.2,0};
            op.destination=1;
            arrange(*fx,op);
            ++state;
        } else if (state==96) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto b=fx->read();
            auto source=sourceFor(h,b);
            auto p=fx->playback(b);
            if (p.tracks[0].actions.size()!=1 || p.tracks[0].actions[0].at!=.5 ||
                p.tracks[1].actions.size()!=1 || p.tracks[1].actions[0].at!=.2 ||
                p.tracks[1].actions[0].range.flip!=1) throw std::runtime_error("Transfer");
            std::vector<SaKey> keys;
            Timeline(source->rig(),p).resolve(.1,0,keys);
            if (!keys.empty()) throw std::runtime_error("Leading gap filled");
            arrange(*fx,{Command::replaceClip,layerId,{},{},{"move","idle"},.5});
            auto replaced=fx->switches(fx->read(),0);
            if (replaced.front().name!="idle" || replaced.front().mix!=.25) throw std::runtime_error("Replace selected");
            arrange(*fx,{Command::removeSwitch,layerId,{},{},{"idle"},.5});
            if (!fx->switches(fx->read(),0).empty()) throw std::runtime_error("Empty main");
            arrange(*fx,{Command::append,layerId,{},{},{"move"}});
            auto restored=fx->switches(fx->read(),0);
            if (restored.size()!=1 || restored.front().name!="move" || restored.front().at!=0)
                throw std::runtime_error("Append empty");
            trace("undo reorder, transfer, leading gap, replace, delete and refill ok");
            { Undo undo(h,"QA");fx->number(Rate,200); }
            arrange(*fx,{Command::trim,layerId,{},{},{"move"},0,0,0,-1,0,{.5,0,1}});
            arrange(*fx,{Command::drop,layerId,{},{},{"idle"},1.5});
            state=87;
        } else if (state==87) {
            NativePanel().dragMain(.5,-3,.96,MK_CONTROL|MK_SHIFT);
            ++state;
        } else if (state==88) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto span=fx->read().range(0,0);
            auto count=NativePanel().cycles();
            if (!checkHistory("Trim",std::abs(span.length-.5)<1e-5 && count==L"1",
                              std::abs(span.length-1)<1e-5 && count==L"2")) return;
            if (std::abs(span.length-1)>1e-5 || span.loop!=1 || span.flip!=1)
                throw std::runtime_error("Ctrl+Shift trim with flip at 200%");
            trace("native panel Ctrl+Shift trim two cycles ok");
            NativePanel().dragMain(1.5,0,1,0);
            ++state;
        } else if (state==89) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            auto clips=fx->switches(fx->read(),0);
            if (clips.size()!=2 || clips[0].name!="move" || clips[1].name!="idle" ||
                clips[0].at!=0 || clips[1].at!=1) throw std::runtime_error("Snap across seam");
            trace("native panel seam held without reorder ok");
            script("app.project.items.addComp('Spring',640,360,1,2,30).openInViewer();");
            auto dir=out/"spring";
            fs::create_directories(dir);
            for (auto file:{"shape.png","shape.atlas"})
                fs::copy_file(out/"points"/file,dir/file,fs::copy_options::overwrite_existing);
            auto json=springJson(Version::v42,"4.2.43");
            keySpringCut(json);
            std::ofstream(dir/"shape.json")<<json;
            layerId=importAsset(h,dir/"shape.json");
            auto spring=Instance::find(h,Comp(h).find(layerId));
            initialAction(*spring,"through");
            Undo undo(h,"QA spring");
            spring->number(Align,1);
            spring->number(Warmup,2);
            state=98;
        } else if (state==98) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            script("var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT');"
                   "c.saveFrameToPng(.5,new File(d+'/spring.png'));"
                   "c.saveFrameToPng(.6,new File(d+'/later.png'));");
            initialAction(*fx,"travel");
            arrange(*fx,{Command::trim,layerId,{},{},{"travel"},0,0,0,-1,0,{.5,0}});
            arrange(*fx,{Command::append,layerId,{},{},{"shift"}});
            script("var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT');"
                   "c.saveFrameToPng(.6,new File(d+'/later-cut.png'));"
                   "c.saveFrameToPng(.5,new File(d+'/spring-cut.png'));");
            state=79;
        } else if (state==79) {
            auto fx=Instance::find(h,Comp(h).find(layerId));
            toggleContinuousPhysics(*fx);
            if (fx->read().continuousPhysics) throw std::runtime_error("Physics mode did not persist");
            script("var c=app.project.activeItem,d=$.getenv('SAE_QA_OUT');"
                   "c.saveFrameToPng(.5,new File(d+'/spring-authored.png'));");
            state=59;
        } else if (state==59) {
            trace("PASS");state=99;
        } else if (state==90) {
            trace(script("var c=app.project.activeItem;"
                         "if(c.numLayers!==4||!c.layer(1).parent)throw Error('hierarchy');"
                         "c.saveFrameToPng(1.3,new File($.getenv('SAE_QA_OUT')+'/opened.png'));return 'opened png';"));
            ++state;
        } else if (state==91) {
            if (!fs::exists(out/"opened.png")) throw std::runtime_error("No opened PNG");
            trace("PASS");
            state=99;
        } else if (state==99) {
            script("app.endSuppressDialogs(false);app.project.close(CloseOptions.DO_NOT_SAVE_CHANGES);return 'done';");
            state=-1;
            trace("READY");
        }
    }
};
#include "audio.inl"
#include "control_clicks.inl"
#include "placement.inl"
#include "textures.inl"
static void execute(Run& run) {
    try { run.step(); }
    catch (const std::exception& e) {
        run.trace(std::string("ERROR ")+e.what());
        run.state=run.state==99 || std::string(e.what())=="Nonempty host"?100:99;
    }
}
static A_Err hook(AEGP_GlobalRefcon ref,AEGP_CommandRefcon,AEGP_Command command,AEGP_HookPriority,
                  A_Boolean,A_Boolean* handled) {
    auto& run=*reinterpret_cast<Run*>(ref);
    if (command==run.command) {
        run.invoked=true;
        *handled=true;
        execute(run);
    }
    return A_Err_NONE;
}
static A_Err idle(AEGP_GlobalRefcon ref,AEGP_IdleRefcon,A_long* sleep) {
    auto& run=*reinterpret_cast<Run*>(ref);
    if (run.state==100 || run.busy) return A_Err_NONE;
    if (GetTickCount64()<run.next) { *sleep=5; return A_Err_NONE; }
    run.busy=true;
    if (run.state==-1 || run.state==178 || run.state==142 || run.state==5 || run.state==40 || run.state==46 || run.state==66 || run.state==94 || run.state==0 || run.state==115 || run.state==99) execute(run);
    else {
        run.invoked=false;
        Suite<AEGP_CommandSuite1> cmds(run.basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
        auto err=cmds->AEGP_DoCommand(run.command);
        if (!run.invoked) { run.trace("ERROR command "+std::to_string(err)); run.state=99; }
    }
    run.busy=false;
    // The playback clock spans these two idle callbacks. Don't add a fixed delay to first frame.
    if (run.state==153 || run.state==155) run.next=0;
    else if (run.state==392 || run.state==393) run.next=GetTickCount64()+250;
    else run.next=GetTickCount64()+((run.state>=2 && run.state<=5) || (run.state>=10 && run.state!=99)?1200:120);
    *sleep=1;
    return A_Err_NONE;
}
static A_Err death(AEGP_GlobalRefcon ref,AEGP_DeathRefcon) {
    delete reinterpret_cast<Run*>(ref);
    return A_Err_NONE;
}
}

extern "C" DllExport A_Err EntryPointFunc(SPBasicSuite* basic,A_long,A_long,AEGP_PluginID id,AEGP_GlobalRefcon* ref) {
    using namespace sae;
    using namespace sae::ae;
    auto var=_wgetenv(L"SAE_QA_OUT");
    if (!var || !_wgetenv(L"SAE_QA_TOKEN") || !_wgetenv(L"SAE_QA_NEXT")) return A_Err_NONE;
    try {
        auto run=std::make_unique<qa::Run>(qa::Run{basic,id,fs::path(var)});
        run->trace("start");
        Suite<AEGP_RegisterSuite5> reg(basic,kAEGPRegisterSuite,kAEGPRegisterSuiteVersion5);
        Suite<AEGP_CommandSuite1> cmds(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
        SAE_CHECK(cmds->AEGP_GetUniqueCommand(&run->command));
        SAE_CHECK(cmds->AEGP_InsertMenuCommand(run->command,"Spine QA",AEGP_Menu_IMPORT,AEGP_MENU_INSERT_AT_BOTTOM));
        SAE_CHECK(reg->AEGP_RegisterCommandHook(id,AEGP_HP_BeforeAE,run->command,qa::hook,nullptr));
        SAE_CHECK(reg->AEGP_RegisterIdleHook(id,qa::idle,nullptr));
        SAE_CHECK(reg->AEGP_RegisterDeathHook(id,qa::death,nullptr));
        *ref=reinterpret_cast<AEGP_GlobalRefcon>(run.release());
        return A_Err_NONE;
    } catch (...) { return A_Err_GENERIC; }
}
