#import <AppKit/AppKit.h>
#include "shared/host.h"
#include "model/labels.h"

namespace sae::ae {
HostText::HostText(std::wstring_view text) {
    auto str=nsText(text);
    units.resize(str.length+1);
    [str getCharacters:units.data() range:NSMakeRange(0,str.length)];
}
std::wstring fromUnicode(const A_UTF16Char* text,size_t limit) {
    if (!text) return {};
    size_t n=0;
    while (n<limit && text[n]) ++n;
    return wideText([NSString stringWithCharacters:text length:n]);
}
std::string newAssetId() {
    return std::string("{")+NSUUID.UUID.UUIDString.UTF8String+"}";
}

NativeWindow mainWindow(SPBasicSuite*) {
    return (__bridge void*)NSApp.mainWindow.contentView;
}
bool windowVisible(NativeWindow view) {
    NSView* panel=(__bridge NSView*)view;
    return panel.window.visible && !panel.hiddenOrHasHiddenAncestor;
}
float uiScale(NativeWindow) { return 1.f; } // NSView coordinates are in points.
bool modalDialogOpen(NativeWindow,NativeWindow view) {
    // The host can replace the main window while refloating a panel.
    NSView* panel=(__bridge NSView*)view;
    return NSApp.modalWindow || NSApp.mainWindow.attachedSheet || panel.window.attachedSheet;
}

fs::path chooseFile(NativeWindow parent,const wchar_t* folderTitle) {
    auto panel=[NSOpenPanel openPanel];
    panel.title=folderTitle?nsText(folderTitle):nsText(labels::importAnimation());
    panel.canChooseDirectories=YES;
    panel.canChooseFiles=!folderTitle;
    if ([panel runModal]!=NSModalResponseOK) return {};
    fs::path path(panel.URL.fileSystemRepresentation);
    return !folderTitle && panel.URL.hasDirectoryPath?chooseSkeletonIn(parent,path):path;
}
fs::path chooseTextureFile(NativeWindow) {
    auto panel=[NSOpenPanel openPanel];
    panel.title=nsText(tr("选择替换贴图文件","Choose Replacement Texture"));
    if ([panel runModal]!=NSModalResponseOK) return {};
    return fs::path(panel.URL.fileSystemRepresentation);
}
}
