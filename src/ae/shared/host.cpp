#include "shared/host.h"
#include "model/labels.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>

using Microsoft::WRL::ComPtr;
namespace sae::ae {
// AE 26.5 already expects UTF-8 for AEGP menu and undo titles. An invalid
// title can prevent a whole edit from being undone. PF control labels remain ANSI.
std::string commandText(std::string_view text,std::string_view fallback) {
    static const bool utf8Titles=[] {
        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr,path,DWORD(std::size(path)));
        DWORD unused=0;
        std::vector<BYTE> data(GetFileVersionInfoSizeW(path,&unused));
        VS_FIXEDFILEINFO* info=nullptr;
        UINT n=0;
        if (GetFileVersionInfoW(path,0,DWORD(data.size()),data.data()) &&
            VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&info),&n))
            return HIWORD(info->dwFileVersionMS)>26 ||
                   (HIWORD(info->dwFileVersionMS)==26 && LOWORD(info->dwFileVersionMS)>=5);
        return false;
    }();
    return utf8Titles?std::string(text):platformText(text,SIZE_MAX,fallback);
}
template<class Char>
static std::basic_string<Char> takeString(SPBasicSuite* basic,AEGP_MemHandle handle) {
    if (!handle) return {};
    Suite<AEGP_MemorySuite1> memory(basic,kAEGPMemorySuite,kAEGPMemorySuiteVersion1);
    void* ptr=nullptr;
    std::basic_string<Char> path;
    if (!memory->AEGP_LockMemHandle(handle,&ptr)) {
        if (ptr) path=static_cast<Char*>(ptr);
        memory->AEGP_UnlockMemHandle(handle);
    }
    memory->AEGP_FreeMemHandle(handle);
    return path;
}

std::wstring takeText(SPBasicSuite* basic,AEGP_MemHandle handle) {
    return takeString<wchar_t>(basic,handle);
}
std::string takeScriptText(SPBasicSuite* basic,AEGP_MemHandle handle) {
    return takeString<char>(basic,handle);
}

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

bool modalDialogOpen(SPBasicSuite* basic,HWND panel) {
    return modalDialogOpen(mainWindow(basic),panel);
}

ScriptResult runScript(SPBasicSuite* basic,AEGP_PluginID id,const char* code,bool wantResult) {
    Suite<AEGP_UtilitySuite6> util(basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6);
    AEGP_MemHandle result=nullptr,error=nullptr;
    ScriptResult out;
    out.err=util->AEGP_ExecuteScript(id,code,false,wantResult?&result:nullptr,&error);
    out.hasValue=result!=nullptr;
    out.value=takeScriptText(basic,result);
    out.error=takeScriptText(basic,error);
    return out;
}

AEGP_LayerIDVal effectLayerId(PF_InData& in) {
    Suite<AEGP_PFInterfaceSuite1> effect(in.pica_basicP,kAEGPPFInterfaceSuite,kAEGPPFInterfaceSuiteVersion1);
    Suite<AEGP_LayerSuite8> layers(in.pica_basicP,kAEGPLayerSuite,kAEGPLayerSuiteVersion8);
    AEGP_LayerH layer=nullptr;
    AEGP_LayerIDVal layerId=0;
    SAE_CHECK(effect->AEGP_GetEffectLayer(in.effect_ref,&layer));
    SAE_CHECK(layers->AEGP_GetLayerID(layer,&layerId));
    return layerId;
}

bool ownsParts(const Binding& b,const AEGP_LayerSuite8& layers,AEGP_LayerH layer) {
    if (b.splitMaster) {
        AEGP_LayerIDVal id=0;
        SAE_CHECK(layers.AEGP_GetLayerID(layer,&id));
        return id==b.splitMaster;
    }
    // Legacy split: Ctrl+D copied the original child IDs verbatim.
    AEGP_CompH comp=nullptr;
    SAE_CHECK(layers.AEGP_GetLayerParentComp(layer,&comp));
    for (auto& part:b.parts) {
        AEGP_LayerH child=nullptr,parent=nullptr;
        if (!layers.AEGP_GetLayerFromLayerID(comp,part.layer,&child) && child &&
            !layers.AEGP_GetLayerParent(child,&parent) && parent==layer) return true;
    }
    return false;
}
bool ownsParts(const Binding& b,PF_InData& in) {
    Suite<AEGP_PFInterfaceSuite1> effect(in.pica_basicP,kAEGPPFInterfaceSuite,kAEGPPFInterfaceSuiteVersion1);
    Suite<AEGP_LayerSuite8> layers(in.pica_basicP,kAEGPLayerSuite,kAEGPLayerSuiteVersion8);
    AEGP_LayerH layer=nullptr;
    SAE_CHECK(effect->AEGP_GetEffectLayer(in.effect_ref,&layer));
    return ownsParts(b,*layers.operator->(),layer);
}

void requestConsole(PF_InData& in,Param id) {
    auto window=static_cast<HWND>(GetPropW(mainWindow(in.pica_basicP),consoleKey));
    if (!window) throw std::runtime_error(tr("请启用 SpineAE 插件","Enable SpineAE"));
    PostMessageW(window,actionMessage,id,effectLayerId(in));
}

void notifyConsoleTime(PF_InData& in,HWND receiver,AEGP_LayerIDVal layer) {
    if (in.time_scale<=0) return;
    try {
        if (!receiver) {
            auto main=mainWindow(in.pica_basicP);
            if (!main) return;
            receiver=static_cast<HWND>(GetPropW(main,consoleKey));
        }
        if (!receiver) return;
        if (!layer) layer=effectLayerId(in);
        double sec=double(in.current_time)/in.time_scale;
        static_assert(sizeof(WPARAM)>=sizeof(double));
        WPARAM bits=0;
        std::memcpy(&bits,&sec,sizeof(sec));
        PostMessageW(receiver,timeMessage,bits,layer);
    } catch (...) {}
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
    if (!choice.folder) return path;
    auto files=discover(path);
    if (files.empty()) throw std::runtime_error(tr("目录中没有可用的 Spine 骨架","No Spine skeleton in this folder"));
    if (files.size()==1) return files.front();
    std::vector<std::string> names;
    for (auto& f:files) names.push_back(f.filename().u8string());
    int index=chooseItem(parent,names);
    return index<0?fs::path{}:files[index];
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
