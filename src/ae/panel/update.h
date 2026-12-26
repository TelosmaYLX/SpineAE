#pragma once
#include "model/update.h"
#include <windows.h>

namespace sae::ae::panel {
ReplaceMode chooseReplacement(HWND owner,const fs::path& current,const fs::path& incoming);
bool reviewUpdate(HWND owner,AssetUpdate&);
}
