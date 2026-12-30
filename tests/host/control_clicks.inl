// Each burst goes through the real panel. Check the result on a later AE idle turn.
void Run::controlClicks(project::Session& h) {
    using namespace project;
    auto memory=[&](const std::string& phase) {
        PROCESS_MEMORY_COUNTERS_EX usage{};
        if (!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&usage),sizeof(usage)))
            throw std::runtime_error("Read AE memory usage");
        trace(phase+" private_MiB "+std::to_string(usage.PrivateUsage>>20));
        MEMORYSTATUSEX status{sizeof(status)};
        if (GlobalMemoryStatusEx(&status) && status.ullAvailPageFile<(4ull<<30))
            throw std::runtime_error("Stopping control clicks with less than 4 GiB of commit available");
    };
    if (state==390) {
        auto file=_wgetenv(L"SAE_QA_ASSET");
        if (!file || !*file) throw std::runtime_error("Set SAE_QA_ASSET to a skeleton with two active bones");
        script("app.project.activeItem.layer(1).remove();");
        memory("before import");
        layerId=importAsset(h,file);
        ++state;
        return;
    }
    Comp comp(h);
    auto fx=Instance::find(h,comp.find(layerId));
    if (!fx) throw std::runtime_error("Missing control test layer");
    if (state==391) {
        memory("after import");
        auto source=sourceFor(h,fx->read());
        auto& bones=source->rig().bones;
        if (!source->rig().actions.empty()) initialAction(*fx,source->rig().actions.front().name);
        if (bones.size()<2 || bindBones(*fx,{bones[0].name,bones[1].name})!=2)
            throw std::runtime_error("Expected two bone controls");
        comp.selectEffect(fx->layer);
        ++state;
        return;
    }
    auto drivers=fx->read().boneDrivers;
    auto target=[&](int step)->const auto& { return drivers.at((step/2)%2); };
    if (!selectionStep) NativePanel().click(Control::Bones);
    else if (state==392) {
        if (h.layerId(h.selected())!=target(selectionStep-1).layer)
            throw std::runtime_error("Wrong control after burst "+std::to_string(selectionStep));
        if (selectionStep%4==0 && selectionStep<32) {
            comp.selectEffect(fx->layer);
            state=393;return;
        }
    } else {
        if (h.selected()!=fx->layer) throw std::runtime_error("Missing master selection");
        state=392;
    }
    // Revisit frames after the first pass to separate cache growth from repeated selection.
    compReceipt(h,h.activeCompItem(),(selectionStep%16)/10.);
    memory("burst "+std::to_string(selectionStep));
    if (selectionStep==32) {
        trace("PASS");state=99;return;
    }
    NativePanel().clickControlBadge(wide(target(selectionStep).bone).c_str());
    ++selectionStep;
}
