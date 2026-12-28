void Run::textures(project::Session& h) {
    using namespace project;
    auto render=[&](const std::string& name,double time,bool gpu,int depth=8) {
        script("var renderer="+std::string(gpu?"$.global.spineQaRenderer":"GpuAccelType.SOFTWARE")+
               ",depth="+std::to_string(depth)+";app.project.bitsPerChannel=depth;"
               "if($.global.spineQaRenderer==GpuAccelType.SOFTWARE)throw Error('GPU unavailable');"
               "app.project.gpuAccelType=renderer;"
               "if(app.project.gpuAccelType!=renderer || app.project.bitsPerChannel!=depth)"
               "throw Error('Texture render settings');");
        saveFrame(name+(gpu?"_gpu":"_cpu"),time);
    };
    if (!cpuFrame.empty()) {
        render(cpuFrame,cpuTime,false);
        cpuFrame.clear();
        return;
    }
    auto pair=[&](const std::string& name,double time) {
        render(name,time,true);
        cpuFrame=name;
        cpuTime=time;
    };
    auto fx=Instance::find(h,Comp(h).find(layerId));
    if (!fx) throw std::runtime_error("Missing master");
    if (state==361) {
        {
            Undo undo(h,"QA texture sampling");
            fx->number(Align,1);
            // Match the atlas's nearest filtering when sampling the reference precomp.
            fx->number(Filtering,2);
        }
        pair("orig",.2);
    } else if (state==362) {
        auto info=inspectSlotTexture(*fx,"back");
        if (info.origWidth!=120 || info.origHeight!=120 || info.regionName!="back")
            throw std::runtime_error("Missing untrimmed reference region");
        textureLayer=createReplacementComp(*fx,"back",info.origWidth,info.origHeight,info.regionName,
                                           true,SA_INHERIT,false);
        pair("ref",.2);
    } else if (state==363) {
        script("var tex=app.project.layerByID("+std::to_string(textureLayer)+").source;" R"JS(
            if(tex.numLayers!=1)throw Error("Missing reference layer");
            tex.layer(1).remove();
            tex.duration=1.5;
            var red=tex.layers.addSolid([1,0,0],"Red",32,32,1);
            red.transform.position.setValueAtTime(.2,[18,18]);
            red.transform.position.setValueAtTime(1,[60,60]);
        )JS");
        pair("uncrop02",.2);
    } else if (state==364) {
        pair("uncrop10",1);
    } else if (state==365) {
        pair("oor",1.8);
    } else if (state==366) {
        render("bpc16",.2,false,16);
    } else if (state==367) {
        render("bpc32",.2,false,32);
    } else if (state==368) {
        bindSlotTexture(*fx,"back",textureLayer,SA_TRIMMED,true);
        pair("trim02",.2);
    } else if (state==369) {
        pair("trim10",1);
    } else if (state==370) {
        unbindSlotTextures(*fx,{"back"});
        pair("restored",.2);
    } else if (state==371) {
        bindSlotTexture(*fx,"back",textureLayer,SA_INHERIT,true);
        split(*fx,{{{"front"}}});
        auto parts=fx->read().parts;
        if (parts.size()!=1 || !parts[0].layer) throw std::runtime_error("Missing foreground split");
        pair("split02",.2);
    } else if (state==372) {
        bindSlotTexture(*fx,"deform",textureLayer,SA_INHERIT,true);
        pair("mesh10",1);
    } else if (state==373) {
        fx.reset();
        reopenProject("textures");
        pair("reopened10",1);
    } else {trace("PASS");state=99;return;}
    ++state;
}
