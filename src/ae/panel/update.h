#pragma once
#include "model/update.h"
#include "shared/window.h"

namespace sae::ae::panel {
std::wstring updateTarget(const Target&);
const wchar_t* updateType(Change);
const wchar_t* updateDefault(Change);
ReplaceMode chooseReplacement(NativeWindow owner,const fs::path& current,const fs::path& incoming,
                              const std::string& currentRig={},const std::string& incomingRig={});
bool reviewUpdate(NativeWindow owner,AssetUpdate&);
}
