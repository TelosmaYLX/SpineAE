#pragma once
#include "shared/host.h"

namespace sae::ae::project {
inline double seconds(A_Time t) { return double(t.value)/t.scale; }
A_Time ticks(double time);
inline const A_UTF16Char* unicode(const std::wstring& text) {
    return reinterpret_cast<const A_UTF16Char*>(text.c_str());
}

// Scoped to one main-thread command or inspection. Never retain a layer or stream across idle calls.
struct Session {
    SPBasicSuite* basic;
    AEGP_PluginID id;
    Suite<AEGP_ItemSuite9> items{basic,kAEGPItemSuite,kAEGPItemSuiteVersion9};
    Suite<AEGP_CompSuite10> comps{basic,kAEGPCompSuite,kAEGPCompSuiteVersion10};
    Suite<AEGP_LayerSuite8> layers{basic,kAEGPLayerSuite,kAEGPLayerSuiteVersion8};
    Suite<AEGP_EffectSuite4> effects{basic,kAEGPEffectSuite,kAEGPEffectSuiteVersion4};
    Suite<AEGP_StreamSuite5> streams{basic,kAEGPStreamSuite,kAEGPStreamSuiteVersion5};
    Suite<AEGP_KeyframeSuite4> keys{basic,kAEGPKeyframeSuite,kAEGPKeyframeSuiteVersion4};
    Suite<AEGP_UtilitySuite6> util{basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6};
    Session(SPBasicSuite* basic,AEGP_PluginID id) : basic(basic),id(id) {}
    AEGP_ItemH activeCompItem() const;
    int compId(AEGP_LayerH) const;
    AEGP_LayerH resolve(int layer,int compId,bool searchProject=true) const;
    double layerTime(AEGP_LayerH layer) const;
    double playbackTime(AEGP_LayerH layer,bool* previewing=nullptr) const;
    AEGP_LayerH selected() const;
    int layerId(AEGP_LayerH) const;
    AEGP_LayerH parent(AEGP_LayerH) const;
    AEGP_LayerFlags flags(AEGP_LayerH) const;
    AEGP_EffectRefH findEffect(AEGP_LayerH,int* index=nullptr,bool* view=nullptr) const;
    AEGP_InstalledEffectKey installed(bool view=false) const;
};

struct ParentSpace { Vector3 u,v,origin; };
ParentSpace parentSpace(const Session&,AEGP_LayerH master,AEGP_LayerH parent,A_Time time);

struct Undo {
    const Session& host;
    const std::string title;
    Undo(const Session&,const char* name);
    ~Undo() { host.util->AEGP_EndUndoGroup(); }
    Undo(const Undo&)=delete;
};

struct Comp {
    const Session& host;
    AEGP_CompH comp=nullptr;
    A_Time duration{},frame{};
    A_long width=0,height=0;
    double fps=0;
    Comp(const Session&,AEGP_LayerH layer=nullptr,bool panelDrop=false);
    AEGP_LayerH find(int id) const;
    void selectEffect(AEGP_LayerH layer) const;
    void select(const std::vector<AEGP_LayerH>& layers,int effectIndex=-1) const;
    void select(AEGP_LayerH layer) const { select(std::vector<AEGP_LayerH>{layer}); }
    AEGP_LayerH nullObject(const std::wstring&,AEGP_LayerH parent,bool threeD) const;
};

struct LayerMask {
    Suite<AEGP_MaskSuite6> api;
    AEGP_MaskRefH ref=nullptr;
    A_long index=-1;
    LayerMask(const Session&,AEGP_LayerH,AEGP_MaskIDVal);
    ~LayerMask(){ if (ref) api->AEGP_DisposeMask(ref); }
};

class Stream {
    const Session& host;
public:
    AEGP_StreamRefH ref=nullptr;
    explicit Stream(const Session& h):host(h) {}
    Stream(const Session&,AEGP_MaskRefH);
    Stream(const Session&,AEGP_LayerH,AEGP_LayerStream);
    Stream(const Session&,AEGP_EffectRefH,Param);
    Stream(const Stream&)=delete;
    ~Stream();
    A_long count() const;
    std::vector<double> times() const;
    void set(AEGP_StreamVal2 value) const;
    void setKey(A_Time time,AEGP_StreamVal2 value,bool hold=false) const;
    void clearKeys() const;
    void copyScalarTo(const Stream&) const;
};

struct Value {
    const Session& host;
    AEGP_StreamValue2 data{};
    Value(const Session&,const Stream&,A_Time,bool preExpression=false);
    Value(const Session&,const Stream&,AEGP_KeyframeIndex);
    Value(const Value&)=delete;
    ~Value() { host.streams->AEGP_DisposeStreamValue(&data); }
};

class Instance final : public Reader {
    std::array<std::unique_ptr<Stream>,Count> channels{};
    AEGP_EffectRefH effect;
    bool view;
    double now=0;
public:
    const Session& host;
    AEGP_LayerH layer;
    A_long width=0,height=0;
    Instance(const Session&,AEGP_LayerH,AEGP_EffectRefH,bool view=false);
    Instance(const Instance&)=delete;
    ~Instance();
    static std::unique_ptr<Instance> find(const Session&,AEGP_LayerH);
    bool compact() const { return view; }
    static std::unique_ptr<Instance> create(const Comp&,const std::wstring& name,AEGP_ItemH source,bool view=false);
    Stream& stream(Param);
    double value(Param,double) override;
    CubicPath mask(Param,double) override;
    Vector3 world(Param,double) override;
    std::vector<double> times(Param) override;
    double current() const override { return now; }
    double timeScale() const;
    double frameDuration() const override;
    int layerHeight() const override { return int(height); }
    void enableDrivers(Playback&,const Binding&,const Rig&);
    void number(Param,double,bool key=false);
    Binding read();
    void migrateWarmup(std::optional<Undo>&);
    void write(const Binding&);
    void updateView(Instance& master,const Binding&);
};
AEGP_StreamVal2 scalar(double n);
AEGP_StreamVal2 vector(double x,double y,double z=0);
void setLayerComments(const Session&,int compId,const std::vector<std::pair<int,std::string>>& updates);
void invalidateCompTags(int compId=0);
int findBakeMaster(const Session&,AEGP_LayerH nullLayer);
}
