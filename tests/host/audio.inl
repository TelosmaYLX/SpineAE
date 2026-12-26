void Run::audio(project::Session& h) {
    using namespace project;
    if (state==310) {
        script("app.project.activeItem.layer(1).remove();");
        layerId=importAsset(h,out/"rig.json");
        script("app.project.activeItem.layer(1).startTime=.1;");
    } else if (state==311) {
        auto fx=Instance::find(h,Comp(h).find(layerId));
        if (!fx) throw std::runtime_error("Missing master");
        // tap and soft share a time. Only tap has a second occurrence per loop.
        if (writeMarkers(*fx,{"tap"}).written!=4) throw std::runtime_error("Single event write");
        trace(script(R"JS(
            var m=app.project.activeItem.layer(1).marker;
            if(m.numKeys!=4)throw Error("single count "+m.numKeys);
            for(var i=1;i<=4;++i)if(m.keyValue(i).comment!="tap")throw Error("single event");
            return "single event on both loops";
        )JS"));
        for (int i=0;i<2;++i)
            if (writeMarkers(*fx,{"soft","silent"}).written!=4) throw std::runtime_error("Multi-event write");
        trace(script(R"JS(
            var m=app.project.activeItem.layer(1).marker,p=m.keyValue(1).getParameters();
            if(m.numKeys!=6 || p["1.name"]!="tap" || p["1.balance"]!="-0.5" || p["2.name"]!="soft" ||
               p["2.audio"]!="click" || p["3.name"] || m.keyValue(2).comment!="silent")throw Error("merged "+p.toSource());
            return "selective rewrite merged shared markers";
        )JS"));
        auto revision=fx->read().markerRevision;
        { Undo undo(h,"QA single loop");fx->number(Loop,0); }
        if (writeMarkers(*fx,{"tap"}).written!=2 || fx->read().markerRevision==revision)
            throw std::runtime_error("Partial update lost the change in loop count");
        trace(script(R"JS(
            var m=app.project.activeItem.layer(1).marker;
            if(m.numKeys!=5 || m.keyValue(4).comment!="soft" || m.keyValue(5).comment!="silent")
                throw Error("unselected loop markers");
            return "selective update left other events on their original loops";
        )JS"));
        if (clearMarkers(*fx,{"tap"})!=2 || fx->read().markerRevision!=revision)
            throw std::runtime_error("Remaining cues lost their original revision");
        { Undo undo(h,"QA restore loop");fx->number(Loop,1); }
        if (writeMarkers(*fx).written!=6) throw std::runtime_error("Write all markers");
        if (clearMarkers(*fx,{"tap","silent"})!=6 || clearMarkers(*fx,{"tap"})!=0)
            throw std::runtime_error("Selective clear");
        trace(script(R"JS(
            var m=app.project.activeItem.layer(1).marker,p=m.keyValue(1).getParameters();
            if(m.numKeys!=2 || m.keyValue(1).comment!="soft" || p.name!="soft" || p.balance!="1" ||
               p.audio!="click" || p["1.name"])throw Error("remaining cue "+p.toSource());
            m.setValueAtTime(m.keyTime(1),new MarkerValue("manual"));
            return "shared marker kept remaining event and parameters";
        )JS"));
        auto merged=writeMarkers(*fx,{"tap"});
        if (merged.skipped!=1 || merged.written!=3 || clearMarkers(*fx)!=3)
            throw std::runtime_error("Overlapping manual marker");
        auto count=arrangeAudio(*fx,{"tap","soft"});
        trace("cues "+std::to_string(count));
        if (count!=6) throw std::runtime_error("Expected six cues");
        if (arrangeAudio(*fx)!=6 || arrangeAudio(*fx,{"silent"})!=0)
            throw std::runtime_error("Full arrangement or silent selection");
        NativePanel panel;
        panel.click(Control::Events);
        panel.select(L"soft");
        panel.click(Control::WriteMarkers);
    } else if (state==312) {
        trace(script("var m=app.project.activeItem.layer(1).marker;"
                     "if(m.numKeys!=2||m.keyValue(1).comment!='manual'||m.keyValue(2).comment!='soft')"
                     "throw Error('panel event write '+m.numKeys);return 'panel event write';"));
        NativePanel().click(Control::ClearMarkers);
        trace(script(R"JS(
            var c=app.project.activeItem,src=c.layer(2).source.id,seen={},soft,tap,other;
            if(c.numLayers!=7)throw Error("layer count "+c.numLayers);
            for(var i=2;i<=7;i++){
                var l=c.layer(i),v=l.audio.audioLevels.value,t=Math.round(10*l.startTime);
                if(l.source.id!=src || !l.audioEnabled || Math.abs(l.startTime-t/10)>.001)throw Error("source or time");
                var key=t+":"+Math.round(v[0])+":"+Math.round(v[1]);
                seen[key]=true;
                if(t==3 && v[0]<-100)soft=l;
                else if(t==3)tap=l;
                else if(t==7)other=l;
            }
            for(var t=3;t<=13;t+=10)
                if(!seen[t+":-6:-12"] || !seen[t+":-192:0"] || !seen[(t+4)+":-12:-12"])
                    throw Error("levels "+seen.toSource());
            soft.name="renamed";
            var copy=soft.duplicate();
            copy.name="manual";
            copy.moveToEnd();
            tap.name="locked tap";
            tap.locked=true;
            other.name="adjusted tap";
            other.startTime=.8;
            return "simultaneous, repeated, offset, stereo levels and source reuse";
        )JS"));
    } else if (state==313) {
        trace(script("var m=app.project.activeItem.layer(1).marker;"
                     "if(m.numKeys!=1||m.keyValue(1).comment!='manual')throw Error('panel event clear');"
                     "return 'panel event clear kept manual marker';"));
        auto fx=Instance::find(h,Comp(h).find(layerId));
        bool blocked=false;
        try { arrangeAudio(*fx); }
        catch (const std::exception& e) { blocked=std::string(e.what()).find("解锁")!=std::string::npos; }
        if (!blocked) throw std::runtime_error("Locked layer");
        script("if(app.project.activeItem.numLayers!=8)throw Error('locked');");
    } else if (state==314) {
        NativePanel panel;
        panel.click(Control::Events);
        panel.click(Control::ArrangeAudio);
    } else if (state==315) {
        trace(script(R"JS(
            var c=app.project.activeItem;
            if(c.numLayers!=8 || c.layer("renamed") || !c.layer("manual") || !c.layer("locked tap").locked ||
               Math.abs(c.layer("adjusted tap").startTime-.8)>.001)throw Error("selective replace");
            return "soft replaced, locked and adjusted tap layers and manual copy preserved";
        )JS"));
        script("app.executeCommand(16);");
    } else if (state==316) {
        trace(script("var c=app.project.activeItem;if(c.numLayers!=8||!c.layer('renamed'))throw Error('undo');return 'undo';"));
        script("app.executeCommand(2035);");
    } else if (state==317) {
        layerId=std::stoi(script("var c=app.project.activeItem;if(c.numLayers!=8||c.layer('renamed'))throw Error('redo');"
                                 "return c.layer(1).duplicate().id;"));
    } else if (state==318) {
        auto fx=Instance::find(h,Comp(h).find(layerId));
        if (!fx || arrangeAudio(*fx)!=6) throw std::runtime_error("Duplicate master");
        trace(script("var c=app.project.activeItem;if(c.numLayers!=15||!c.layer('manual'))throw Error('ownership');"
                     "return 'redo and independent duplicate';"));
        initialAction(*fx,"unavailable");
    } else if (state==319) {
        auto fx=Instance::find(h,Comp(h).find(layerId));
        bool missing=false;
        try { arrangeAudio(*fx); }
        catch (const std::exception& e) { missing=std::string(e.what()).find("not-present.wav")!=std::string::npos; }
        if (!missing) throw std::runtime_error("Missing audio not reported");
        trace(script("if(app.project.activeItem.numLayers!=15)throw Error('lost cues');return 'missing file preserved layers';"));
        if (!arrangeAudio(*fx,{"tap"})) throw std::runtime_error("Unselected missing file blocked tap");
        trace("PASS");
        state=99;
        return;
    }
    ++state;
}
