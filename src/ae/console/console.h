#pragma once
#include "panel/view.h"
#include "project/actions.h"
#include <deque>
#include <optional>

namespace sae::ae::console {
inline constexpr auto& panelName=effectName;
inline const auto panelId=reinterpret_cast<const A_u_char*>("SpineAE Console");
using Commands=Suite<AEGP_CommandSuite1>;

void registerData(SPBasicSuite*,AEGP_PluginID);

struct Controller {
    SPBasicSuite* basic;
    AEGP_PluginID id;
    AEGP_Command window=0,import=0,dispatch=0;
    NativeWindow main=nullptr;
#ifdef _WIN32
    HWND receiver=nullptr;
#endif
    std::optional<Suite<AEGP_UtilitySuite6>> util;
    std::unique_ptr<panel::View> view;
    std::deque<Request> queue;
    uint64_t next=0,nextTime=0;
    int lastActiveLayer=0;
    A_long lastComp=0;
    A_Time lastTime{};
    std::optional<AEGP_TimeStamp> panelStamp;
    uint64_t nextFiles=0;
    bool lastTimeline=false,lastLock=false;
    bool busy=false,previewing=false,idleRequested=false;
    Controller(SPBasicSuite* b,AEGP_PluginID i) : basic(b),id(i) {}
    ~Controller();
    void install();
    void showPanel();
    void connect();
    void wakeIdle();
    void submit(Request);
    void execute(Request);
    void update();
    void updateTime();
    void notify(const std::string& message,bool error=false);
};
}
