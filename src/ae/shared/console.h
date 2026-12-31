#pragma once
#include "shared/host.h"
#include "model/picker.h"

namespace sae::ae {
// Only PF UI callbacks use this channel. Project writes stay on the AEGP idle queue.
PickPanel* consolePanel(PF_InData&,AEGP_LayerIDVal);
void pickGuide(PF_InData&,AEGP_LayerIDVal,const std::vector<Target>&);
void requestConsole(PF_InData&,Param);
void notifyConsoleTime(PF_InData&,AEGP_LayerIDVal layer=0) noexcept;

#ifdef _WIN32
inline constexpr wchar_t consoleKey[]=L"SAE.SpineConsole.Requests";
inline constexpr UINT actionMessage=WM_APP+38,pickMessage=WM_APP+39,timeMessage=WM_APP+40;
#endif
}
