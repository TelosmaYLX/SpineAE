#include "shared/media.h"
#include "check.h"

using namespace sae;
using namespace sae::ae;

int main() {
    return runTest([] {
        // One BMP code unit, one surrogate pair and a decomposed accent.
        const std::string title=u8"骨\U0001F9B4e\u0301";
        auto decoded=sae::ae::wide(title); // MacTypes.h also declares a global type named wide.
        CHECK(utf8(decoded)==title);
        auto text=unicode(decoded);
        CHECK(text.size()==5);
        CHECK(text.c_str()[1]==0xd83e && text.c_str()[2]==0xddb4);
        CHECK(text.c_str()[5]==0);
        CHECK(utf8(fromUnicode(text))==title);
        CHECK(utf8(fromUnicode(text,3))==u8"骨\U0001F9B4");
        CHECK(fromUnicode(nullptr).empty());
        CHECK(unicode(L"").size()==0);
        CHECK(platformText(title,6,{},65001)=="骨");
        CHECK(platformText(title,7,{},65001)==u8"骨\U0001F9B4");
        char clipped[4]{};
        label(clipped,sizeof(clipped),"abcd");
        CHECK(std::string(clipped)=="abc");

        auto path=fs::u8path(title+".json");
        CHECK(compareFootagePaths(path,path)==0);
#ifdef _WIN32
        CHECK(compareFootagePaths("Folder/A.png","folder/a.png")==0);
#else
        CHECK(compareFootagePaths("Folder/A.png","Folder/a.png")!=0);
        CHECK(commandText(title)==title);
#endif
        auto id=newAssetId();
        CHECK(id.size()==38 && id.front()=='{' && id.back()=='}' && id!=newAssetId());
    });
}
