#include "effect/effect.h"
#include "shared/console.h"
#include "shared/media.h"
#include <algorithm>
#include <cmath>

namespace sae::ae::effect {
static const char* caption(Caption text) { return pfText(text.zh,text.en); }
static bool physicsSwitch(Param p) { return p==Physics || p==MotionEnabled || p==Loop; }

void setup(PF_InData& in,PF_OutData& out,bool view) {
    static const auto labels=[] {
        std::array<std::string,Count> result;
        for (auto& spec:parameters) result[spec.param]=platformText(caption(spec.options));
        return result;
    }();
    Handles handles(in.pica_basicP,kPFHandleSuite,kPFHandleSuiteVersion1);
    for (auto& spec:parameters) {
        if (view && !viewIndex(spec.param)) continue;
        PF_ParamDef def{};
        def.uu.id=spec.param;
        if ((spec.param>=WorldCenter && spec.param<=LinkSummary) ||
            (view && spec.param!=ConsoleButton && spec.param!=MasterButton))
            def.ui_flags=PF_PUI_NO_ECW_UI|PF_PUI_INVISIBLE;
        else if ((!view && spec.param==MasterButton) ||
                 (spec.param>=ControlGroup && spec.param<ControlEnd && spec.kind!=Kind::end) ||
                 (spec.param>=TextureGroup && spec.param<TextureEnd && spec.kind!=Kind::end) ||
                 (spec.kind==Kind::group && spec.param>=TrackGroup && spec.param<TrackEnd))
            def.ui_flags=PF_PUI_INVISIBLE;
        label(def.PF_DEF_NAME,sizeof(def.PF_DEF_NAME),caption(spec.label));
        if (!spec.animated) def.flags|=PF_ParamFlag_CANNOT_TIME_VARY;
        switch (spec.kind) {
        case Kind::data:
            def.param_type=PF_Param_ARBITRARY_DATA;
            def.ui_flags=PF_PUI_NO_ECW_UI|PF_PUI_INVISIBLE;
            def.u.arb_d.id=A_short(spec.param);
            def.u.arb_d.dephault=makeHandle(handles,"{}");
            break;
        case Kind::mask:
            def.param_type=PF_Param_PATH;
            if (!view) def.flags|=PF_ParamFlag_SUPERVISE;
            break;
        case Kind::layer:
            def.param_type=PF_Param_LAYER;
            def.u.ld.dephault=PF_LayerDefault_NONE;
            if (!view && isTextureLayer(spec.param)) def.flags|=PF_ParamFlag_SUPERVISE;
            break;
        case Kind::point3D: def.param_type=PF_Param_POINT_3D;break;
        case Kind::action:
            def.param_type=PF_Param_SLIDER;
            def.ui_flags=PF_PUI_NO_ECW_UI;
            def.flags|=PF_ParamFlag_CANNOT_INTERP;
            def.u.sd.value=def.u.sd.dephault=int(spec.value);
            def.u.sd.valid_min=def.u.sd.slider_min=int(spec.lo);
            def.u.sd.valid_max=int(spec.hi);
            def.u.sd.slider_max=100;
            break;
        case Kind::button:
            def.param_type=PF_Param_BUTTON;
            def.flags|=PF_ParamFlag_SUPERVISE;
            def.u.button_d.u.PF_DEF_NAMESPTR=labels[spec.param].c_str();
            break;
        case Kind::number: {
            def.param_type=PF_Param_FLOAT_SLIDER;
            auto& slider=def.u.fs_d;
            slider.value=slider.dephault=float(spec.value);
            slider.valid_min=float(spec.lo); slider.valid_max=float(spec.hi);
            bool force=spec.param==Wind || spec.param==Gravity;
            bool percent=isDriverControl(spec.param) && spec.lo>=-1000;
            slider.slider_min=float(force?-20.:percent?0.:std::max(spec.lo,-500.));
            slider.slider_max=float(force?20.:percent?100.:std::min(spec.hi,500.));
            slider.precision=spec.param==Warmup?PF_Precision_INTEGER:PF_Precision_HUNDREDTHS;
            break;
        }
        case Kind::angle:
            def.param_type=PF_Param_ANGLE;
            // Start collapsed; expanded hidden angle dials leak into AE's ECW on setup.
            def.flags|=PF_ParamFlag_START_COLLAPSED;
            def.u.ad.value=def.u.ad.dephault=PF_Fixed(std::llround(spec.value*65536.));
            break;
        case Kind::check:
            def.param_type=PF_Param_CHECKBOX;
            if (physicsSwitch(spec.param) || guideControl(spec.param)) def.flags|=PF_ParamFlag_SUPERVISE;
            def.u.bd.value=def.u.bd.dephault=spec.value!=0;
            def.u.bd.u.PF_DEF_NAMEPTR="";
            break;
        case Kind::popup:
            def.param_type=PF_Param_POPUP;
            if (!view && isTextureControl(spec.param)) def.flags|=PF_ParamFlag_SUPERVISE;
            def.u.pd.num_choices=A_short(spec.hi);
            def.u.pd.value=def.u.pd.dephault=A_short(spec.value);
            def.u.pd.u.PF_DEF_NAMESPTR=labels[spec.param].c_str();
            break;
        case Kind::group:
            def.param_type=PF_Param_GROUP_START;
            if (spec.param!=PositionGroup && spec.param!=ControlGroup && !(spec.param>=TextureGroup && spec.param<TextureEnd))
                def.flags=PF_ParamFlag_START_COLLAPSED;
            break;
        case Kind::end: def.param_type=PF_Param_GROUP_END; break;
        }
        SAE_CHECK(PF_ADD_PARAM(&in,-1,&def));
    }
    if (!view) {
        PF_CustomUIInfo ui{};
        ui.events=PF_CustomEFlag_COMP;
        SAE_CHECK(in.inter.register_ui(in.effect_ref,&ui));
    }
    out.num_params=view?viewIndex(Count):Count;
}

void update(PF_InData& in,PF_ParamDef** params) {
    Handles handles(in.pica_basicP,kPFHandleSuite,kPFHandleSuiteVersion1);
    auto b=Binding::decode(readHandle(handles,params[Data]->u.arb_d.value));
    Suite<PF_ParamUtilsSuite3> ui(in.pica_basicP,kPFParamUtilsSuite,kPFParamUtilsSuiteVersion3);
    auto control=[&](Param p,std::string_view name={},bool disabled=false) {
        auto def=*params[p];
        if (disabled || b.owner || (b.file.empty() && p!=FileButton)) def.ui_flags|=PF_PUI_DISABLED;
        else def.ui_flags&=~PF_PUI_DISABLED;
        auto title=caption(parameters[p-1].label);
        label(def.PF_DEF_NAME,sizeof(def.PF_DEF_NAME),name.empty()?title:name,title);
        SAE_CHECK(ui->PF_UpdateParamUI(in.effect_ref,p,&def));
    };
    control(FileButton,b.file.filename().u8string());
    control(ResetTransform);
    bool physicsOff=!params[Physics]->u.bd.value;
    for (auto p:{MotionGroup,MotionEnabled,Wind,Gravity}) control(p,{},physicsOff);
    control(Warmup,{},physicsOff || !params[Loop]->u.bd.value);
    for (auto p:{MoveInfluence,TurnInfluence}) control(p,{},physicsOff || !params[MotionEnabled]->u.bd.value);
    for (auto item:guideParams) control(item.param);
    // Visibility is set on the AE streams by the binding operation. Only
    // refresh labels for active controls, regardless of the slot capacity.
    if (!b.owner && !b.file.empty()) {
        notifyConsoleTime(in);
        visitDriverGroups(b,[&](const DriverLayout& layout,int slot,const auto& name) {
            control(layout.group(slot),name);
        });
        for (auto& d:b.textureReplaces) if (size_t(d.slot)<textureReplaceSlots)
            control(textureSlotGroup(d.slot),d.slotName);
    }
    if (b.file.empty()) {
        for (auto& track:trackParams) control(track.button);
        return;
    }
    for (size_t i=0;i<std::size(trackParams);++i) {
        auto& track=trackParams[i];
        if (i && b.keyedStart[i]) {
            PF_KeyIndex keys=0;
            SAE_CHECK(ui->PF_GetKeyframeCount(in.effect_ref,track.id,&keys));
            control(track.enabled,{},keys<=0);
            if (keys<=0) {
                control(track.button,pfText("空轨道","Empty Track"),true);
                continue;
            }
        }
        int index=params[track.id]->u.sd.value;
        if (index>0 && index<=int(b.actions.size()))
            control(track.button,b.action(index));
    }
}

void changed(PF_InData& in,PF_ParamDef** params,Param id) {
    if (physicsSwitch(id)) return;
    if (id==ConsoleButton || id==MasterButton) return requestConsole(in,id);
    Handles handles(in.pica_basicP,kPFHandleSuite,kPFHandleSuiteVersion1);
    auto& handle=params[Data]->u.arb_d.value;
    auto b=Binding::decode(readHandle(handles,handle));
    if (parameters[id-1].kind==Kind::mask) {
        if (!b.owner && !b.parts.empty() && ownsParts(b,in)) requestConsole(in,id);
        return;
    }
    if (isTextureControl(id)) {
        if (!b.owner) requestConsole(in,id);
        return;
    }
    if (b.owner) throw std::runtime_error(tr("请在 Spine 主图层调整","Edit the main Spine layer"));
    if (id==ResetTransform) {
        // Let AE apply all changes at the current time in the button's undo step.
        auto reset=[&](Param p,auto& field) {
            if (field.value==field.dephault) return;
            field.value=field.dephault;
            params[p]->uu.change_flags|=PF_ChangeFlag_CHANGED_VALUE;
        };
        for (auto p:{X,Y,Scale}) reset(p,params[p]->u.fs_d);
        reset(Rotation,params[Rotation]->u.ad);
        reset(Align,params[Align]->u.pd);
        reset(Expand,params[Expand]->u.bd);
        return;
    }
    if (id==FileButton || guideControl(id)) return requestConsole(in,id);
    auto track=std::find_if(std::begin(trackParams),std::end(trackParams),[&](auto& t){return t.button==id;});
    if (b.file.empty() || track==std::end(trackParams)) return;
    auto window=mainWindow(in.pica_basicP);
    auto source=boundSource(b);
    auto& rig=source->rig();
    Param target=track->id;
    std::vector<std::string> choices;
    int active=-1;
    for (auto& a:rig.actions) {
        if (a.name==b.action(params[target]->u.sd.value)) active=int(choices.size());
        choices.push_back(a.name);
    }
    int index=chooseItem(window,choices,active);
    if (index<0) return;
    params[target]->u.sd.value=b.id(choices[index]);
    params[target]->uu.change_flags|=PF_ChangeFlag_CHANGED_VALUE;
}
}
