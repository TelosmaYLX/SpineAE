// One asymmetric source, one deforming mesh, two placements.
void Run::placement(project::Session& h) {
    using namespace project;
    auto fx=Instance::find(h,Comp(h).find(layerId));
    if (!fx) throw std::runtime_error("Missing master");
    constexpr auto slot="deform";
    if (state==321) {
        int source=createReplacementComp(*fx,slot,144,48,"",false,SA_FREE,false);
        script(R"JS(
            var c=app.project.activeItem;
            for(var i=1;i<=c.numLayers;++i) {
                var tex=c.layer(i).source;
                if(!(tex instanceof CompItem) || tex.width!=144)continue;
                tex.name="Arrow source";
                var arrow=tex.layers.addSolid([1,0,0],"arrow",tex.width,tex.height,1);
                var s=new Shape();s.closed=true;
                s.vertices=[[0,14],[100,14],[100,0],[144,24],[100,48],[100,34],[0,34]];
                arrow.Masks.addProperty("ADBE Mask Atom").maskPath.setValue(s);
                return "arrow";
            }
            throw Error("Missing texture comp");
        )JS");
        auto checkName=[&](const std::wstring& expected) {
            auto info=inspectSlotTexture(*fx,slot);
            auto status=readSlotTextures(*fx,fx->read());
            auto it=std::find_if(info.candidates.begin(),info.candidates.end(),
                                 [&](const auto& c){return c.id==source;});
            if (info.currentLayer!=source || it==info.candidates.end()) throw std::runtime_error("Wrong source");
            if (it->name!=expected || status.at(0).layerName!=expected)
                throw std::runtime_error("Texture names: "+utf8(it->name)+" / "+utf8(status.at(0).layerName));
        };
        checkName(L"Arrow source");
        SAE_CHECK(h.layers->AEGP_SetLayerName(Comp(h).find(source),unicode(L"替换箭头")));
        checkName(L"替换箭头");
        // Same name above the excluded master and the bound precomp below it.
        script("var c=app.project.activeItem;var n=c.layer(c.numLayers).name;c.layers.addShape().name=n;");
        auto choices=inspectSlotTexture(*fx,slot);
        const auto& layers=choices.candidates;
        if (layers.size()!=2 || layers[0].name!=layers[1].name || layers[0].precomp || !layers[1].precomp ||
            layers[0].layerNumber!=1 || layers[1].layerNumber!=3 || layers[1].id!=source ||
            choices.currentLayer!=source || readSlotTextures(*fx,fx->read()).at(0).layerNumber!=3)
            throw std::runtime_error("Wrong texture layer order or number");
        script("app.project.activeItem.layer(1).remove();");
        if (readSlotTextures(*fx,fx->read()).at(0).layerNumber!=2)
            throw std::runtime_error("Stale texture layer number");
        auto index=fx->read().textureReplaces.at(0).slot;
        visibility(*fx,TextureGroup,true);
        visibility(*fx,textureSlotGroup(index),true);
        for (auto p:textureTransforms(index)) visibility(*fx,p,true);
#ifdef kAEGPStreamSuiteVersion7
        {
            Suite<AEGP_StreamSuite7> s7(h.basic,kAEGPStreamSuite,kAEGPStreamSuiteVersion7,true);
            if (s7) {
                AEGP_StreamValue2 val{};
                AEGP_LayerParamStage stage=AEGP_LayerParamStage_SOURCE;
                SAE_CHECK(s7->AEGP_GetStreamLayerParamAndStageValue(h.id,fx->stream(textureLayerParam(index)).ref,&val,&stage));
                h.streams->AEGP_DisposeStreamValue(&val);
                if (stage!=AEGP_LayerParamStage_ALL_EFFECTS)
                    throw std::runtime_error("Expected ALL_EFFECTS default stage");
            }
        }
#endif
        saveFrame("free",.5);
        saveFrame("freeRest",0);
    } else if (state==322) {
        NativePanel panel;
        panel.click(Control::Order);
        panel.click(Control::ReplacedSlots);
        if (panel.rows()!=1) throw std::runtime_error("Expected a single replacement");
        panel.click(Control::LayeredSlots);
        if (panel.rows()!=0) throw std::runtime_error("Unexpected split");
        panel.click(Control::LayeredSlots);
        if (panel.rows()!=int(sourceFor(h,fx->read())->rig().slots.size())) throw std::runtime_error("Lost slots");
        trace("Order filters OK");
        auto info=inspectSlotTexture(*fx,slot);
        if (info.currentMode!=SA_FREE) throw std::runtime_error("Wrong free mode");
        bindSlotTexture(*fx,slot,info.currentLayer,SA_ADAPTIVE,true);
        saveFrame("adaptive",.5);
    } else if (state==323) {
        auto binding=fx->read();
        auto index=binding.textureReplaces.at(0).slot;
        Undo undo(h,"Placement keys");
        for (auto [param,end]:{std::pair<Param,double>{TextureX0,12},{TextureY0,32},
                {TextureScaleX0,80},{TextureScaleY0,160},{TextureRotation0,70},
                {TextureAnchorX0,30},{TextureAnchorY0,70}}) {
            auto p=textureParam(index,param);
            auto& s=fx->stream(p);
            s.setKey(ticks(0),scalar(parameters[p-1].value));
            s.setKey(ticks(1),scalar(end));
            if (s.count()!=2 || std::abs(fx->value(p,.5)-.5*(parameters[p-1].value+end))>.01)
                throw std::runtime_error("Interpolation "+std::to_string(p));
        }
        saveFrame("keyed",.5);
    } else if (state==324) {
        script("var c=app.project.activeItem;c.time=.5;"
               "app.project.save(new File($.getenv('SAE_QA_OUT')+'/demo.aep'));");
        split(*fx,{{{slot}}});
        saveFrame("split",.5);
    } else if (state==325) {
        NativePanel panel;
        panel.click(Control::LayeredSlots);
        if (panel.rows()!=1) throw std::runtime_error("Missing split");
        panel.click(Control::LayeredSlots);
        fx.reset();
        reopenProject("placement");
        saveFrame("reopen",.5);
    } else if (state==326) {
        auto binding=fx->read();
        auto index=binding.textureReplaces.at(0).slot;
        for (auto p:textureTransforms(index))
            if (fx->stream(p).count()!=2) throw std::runtime_error("Lost keys");
        resetSlotTextureTransform(*fx,slot);
        for (auto p:textureTransforms(index))
            if (fx->stream(p).count() || fx->value(p,0)!=parameters[p-1].value)
                throw std::runtime_error("Reset transform failed");
        int importedLayer=bindSlotTextureFile(*fx,"front",out/"rig.png",SA_FREE,true);
        if (!importedLayer || !inspectSlotTexture(*fx,"front").hasReplacement)
            throw std::runtime_error("Direct file texture bind failed");
        unbindSlotTextures(*fx,{slot,"front"});
        visibility(*fx,TextureGroup,false);
        visibility(*fx,textureSlotGroup(index),false);
        for (auto p:textureTransforms(index))
            if (fx->stream(p).count() || fx->value(p,0)!=parameters[p-1].value)
                throw std::runtime_error("Stale transform");
        saveFrame("restore",.5);
    } else {trace("PASS");state=99;return;}
    ++state;
}
