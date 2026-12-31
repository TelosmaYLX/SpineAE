#include "shared/host.h"
#include "model/labels.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <objbase.h>
#include <algorithm>

using Microsoft::WRL::ComPtr;
namespace sae::ae {
HostText::HostText(std::wstring_view text) : units(text.begin(),text.end()) {
    static_assert(sizeof(wchar_t)==sizeof(A_UTF16Char));
    units.push_back(0);
}
std::wstring fromUnicode(const A_UTF16Char* text,size_t limit) {
    if (!text) return {};
    auto str=reinterpret_cast<const wchar_t*>(text);
    return {str,wcsnlen(str,limit)};
}
std::string newAssetId() {
    GUID guid{};
    wchar_t buffer[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid,buffer,40))
        throw std::runtime_error(tr("生成素材标识失败","Cannot create asset ID"));
    return utf8(buffer);
}
bool windowVisible(HWND view) { return view && IsWindowVisible(view); }
float uiScale(HWND view) { return view?std::max(1.f,GetDpiForWindow(view)/96.f):1.f; }

HWND mainWindow(SPBasicSuite* basic) {
    Suite<AEGP_UtilitySuite6> util(basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6);
    HWND window=nullptr;
    util->AEGP_GetMainHWND(&window);
    return window;
}

bool modalDialogOpen(HWND main,HWND panel) {
    if (main && IsWindow(main) && !IsWindowEnabled(main)) return true;
    if (panel && IsWindow(panel))
        if (auto root=GetAncestor(panel,GA_ROOT); root && root!=main && !IsWindowEnabled(root)) return true;
    if (auto active=GetActiveWindow())
        if (auto owner=GetWindow(active,GW_OWNER); owner && !IsWindowEnabled(owner)) return true;
    return false;
}

namespace {
struct FolderChoice : IFileDialogEvents,IFileDialogControlEvents {
    IFileOpenDialog* dialog;
    ComPtr<IShellItem> folder;
    explicit FolderChoice(IFileOpenDialog* d) : dialog(d) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** dest) override {
        if (id==IID_IUnknown || id==IID_IFileDialogEvents) *dest=static_cast<IFileDialogEvents*>(this);
        else if (id==IID_IFileDialogControlEvents) *dest=static_cast<IFileDialogControlEvents*>(this);
        else { *dest=nullptr; return E_NOINTERFACE; }
        AddRef(); return S_OK;
    }
    // The sink is scoped to the synchronous Show/Unadvise pair.
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE OnButtonClicked(IFileDialogCustomize*,DWORD) override {
        if (SUCCEEDED(dialog->GetFolder(&folder))) dialog->Close(S_OK);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnItemSelected(IFileDialogCustomize*,DWORD,DWORD) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnCheckButtonToggled(IFileDialogCustomize*,DWORD,BOOL) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnControlActivating(IFileDialogCustomize*,DWORD) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnFileOk(IFileDialog*) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnFolderChanging(IFileDialog*,IShellItem*) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnFolderChange(IFileDialog*) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnSelectionChange(IFileDialog*) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnShareViolation(IFileDialog*,IShellItem*,FDE_SHAREVIOLATION_RESPONSE* r) override {
        *r=FDESVR_DEFAULT;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnTypeChange(IFileDialog*) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE OnOverwrite(IFileDialog*,IShellItem*,FDE_OVERWRITE_RESPONSE* r) override {
        *r=FDEOR_DEFAULT;return S_OK;
    }
};
}
fs::path chooseFile(HWND parent,const wchar_t* folderTitle) {
    ComPtr<IFileOpenDialog> file;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&file))))
        throw std::runtime_error(tr("无法打开文件选择器","Cannot open file picker"));
    COMDLG_FILTERSPEC filters[]={{tr(L"Spine 骨架或工程",L"Spine skeleton or project"),L"*.json;*.skel;*.bytes;*.spine"},{tr(L"所有文件",L"All files"),L"*.*"}};
    if (!folderTitle) file->SetFileTypes(2,filters);
    file->SetOptions(FOS_FORCEFILESYSTEM|(folderTitle?FOS_PICKFOLDERS:FOS_FILEMUSTEXIST)|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR);
    file->SetTitle(folderTitle?folderTitle:wide(labels::importAnimation()).c_str());
    FolderChoice choice(file.Get());
    DWORD cookie=0;
    ComPtr<IFileDialogCustomize> controls;
    if (!folderTitle && SUCCEEDED(file.As(&controls)) && SUCCEEDED(file->Advise(&choice,&cookie)))
        controls->AddPushButton(1,tr(L"导入当前文件夹",L"Import this folder"));
    auto result=file->Show(parent);
    if (cookie) file->Unadvise(cookie);
    if (FAILED(result)) return {};
    ComPtr<IShellItem> item=choice.folder;
    if (!item && FAILED(file->GetResult(&item))) return {};
    PWSTR name=nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&name))) return {};
    fs::path path(name);
    CoTaskMemFree(name);
    return choice.folder?chooseSkeletonIn(parent,path):path;
}
fs::path chooseTextureFile(HWND parent) {
    ComPtr<IFileOpenDialog> file;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&file))))
        throw std::runtime_error(tr("无法打开文件选择器","Cannot open file picker"));
    COMDLG_FILTERSPEC filters[]={
        {tr(L"图像与视频",L"Images and video"),L"*.png;*.jpg;*.jpeg;*.webp;*.psd;*.ai;*.tif;*.tiff;*.tga;*.bmp;*.gif;*.mov;*.mp4"},
        {tr(L"所有文件",L"All files"),L"*.*"}
    };
    file->SetFileTypes(2,filters);
    file->SetOptions(FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR);
    file->SetTitle(tr(L"选择替换贴图文件",L"Choose Replacement Texture"));
    if (FAILED(file->Show(parent))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(file->GetResult(&item))) return {};
    PWSTR name=nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&name))) return {};
    fs::path path(name);
    CoTaskMemFree(name);
    return path;
}
}
