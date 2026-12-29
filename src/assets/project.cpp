#include "internal.h"
#include "sae/language.h"
#include <mutex>
#include <stdexcept>
#include <windows.h>
#include <winioctl.h>
#include <shlwapi.h>
#include <objbase.h>
#include <zlib.h>

namespace sae::assets {
std::string projectVersion(const fs::path& path,const std::vector<uint8_t>& bytes) {
    if (_wcsicmp(path.extension().c_str(),L".spine")) return {};
    // Project files are raw DEFLATE. Only inflate the header during AEIO
    // verification and directory scans. Kryo marks the last ASCII byte.
    uint8_t head[64]{};
    z_stream z{};
    z.next_in=const_cast<Bytef*>(bytes.data());
    z.avail_in=static_cast<uInt>(bytes.size());
    z.next_out=head;
    z.avail_out=sizeof(head);
    if (inflateInit2(&z,-MAX_WBITS)!=Z_OK) return {};
    int result=inflate(&z,Z_NO_FLUSH);
    inflateEnd(&z);
    if (result<0 || z.total_out<10) return {};
    // 3.4 and 3.5 store the editor tag inside the project, not at the front.
    if (head[0]<=5 && head[1]==1 && head[2]==0x11 && head[3]==4) return "legacy";
    if (memcmp(head+1,"\xb0\x20\xb0\x20",4)) return {};
    if (head[0]<=12 && head[5]==1 && (head[6]==0x11 || head[6]==0x12)) return "legacy";
    if (head[6]!='.' || head[8]!='.') return {};
    for (int i:{5,7,9}) if ((head[i]&127)<'0' || (head[i]&127)>'9') return {};
    std::string tag;
    for (size_t i=5;i<z.total_out;++i) {
        char c=head[i]&127;
        if (c!='.' && c!='-' && !(c>='0' && c<='9') && !(c>='a' && c<='z')) return {};
        tag+=c;
        if (head[i]&128) return tag.size()>=5?tag:std::string{};
    }
    return {};
}

namespace {
struct Close { void operator()(HANDLE h) const { CloseHandle(h); } };
using Handle=std::unique_ptr<void,Close>;

fs::path launcher() {
    if (auto path=_wgetenv(L"SAE_SPINE_CLI"); path && fs::path(path).is_absolute()) return path;
    wchar_t exe[MAX_PATH]{};
    DWORD size=MAX_PATH;
    if (AssocQueryStringW(ASSOCF_INIT_BYEXENAME,ASSOCSTR_EXECUTABLE,L"Spine.exe",L"open",exe,&size)==S_OK)
        return fs::path(exe).replace_extension(L".com");
    return {};
}

[[noreturn]] void failed() {
    throw std::runtime_error(tr("Spine 工程读取失败，请检查工程与编辑器版本",
                                "Cannot read Spine project. Check the project and editor version."));
}

// Stage a snapshot in our own temporary directory. The local file's oplock
// pauses the CLI at its next input until we supply a complete saved project.
// Never place a lock on the user's project or images.
struct Input {
    Handle file,event{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    OVERLAPPED request{};
    explicit Input(const fs::path& path) {
        auto h=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY|FILE_ATTRIBUTE_NOT_CONTENT_INDEXED|FILE_FLAG_OVERLAPPED,nullptr);
        if (h==INVALID_HANDLE_VALUE) failed();
        file.reset(h);
        if (!event) failed();
        request.hEvent=event.get();
        DWORD count=0;
        for (int i=0;;++i) {
            if (DeviceIoControl(h,FSCTL_REQUEST_OPLOCK_LEVEL_1,nullptr,0,nullptr,0,&count,&request)) failed();
            auto error=GetLastError();
            if (error==ERROR_IO_PENDING) break;
            if (error!=ERROR_OPLOCK_NOT_GRANTED || i>=20) failed();
            Sleep(2);
        }
    }
    void supply(const std::vector<uint8_t>& data) {
        OVERLAPPED write{};
        Handle done{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
        write.hEvent=done.get();
        DWORD n=0;
        if (!done || (!WriteFile(file.get(),data.data(),DWORD(data.size()),&n,&write) &&
            (GetLastError()!=ERROR_IO_PENDING || !GetOverlappedResult(file.get(),&write,&n,TRUE))) ||
            n!=data.size()) failed();
    }
    ~Input() {
        CancelIoEx(file.get(),&request);
        DWORD n=0;
        GetOverlappedResult(file.get(),&request,&n,TRUE);
    }
};

struct Session {
    fs::path dir;
    Handle process,output,finished;
    std::unique_ptr<Input> input;
    int remaining=0;
    Session() {
        GUID id{};
        wchar_t name[40]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,name,40)) failed();
        dir=fs::temp_directory_path()/(std::wstring(L"SpineAE-")+name);
        if (!fs::create_directory(dir)) failed();
    }
    ~Session() {
        if (process && WaitForSingleObject(process.get(),0)==WAIT_TIMEOUT) TerminateProcess(process.get(),1);
        input.reset();
        if (process) WaitForSingleObject(process.get(),2000);
        if (finished) WaitForSingleObject(finished.get(),2000);
        std::error_code ec;
        fs::remove_all(dir,ec);
    }
    static const wchar_t* slot(int n) { return n%2?L"b.spine":L"a.spine"; }
    void start(const std::wstring& version) {
        auto exe=launcher();
        // Through 4.2 the CLI finishes each export before opening the next
        // input. 4.3 batches all input reads, so warm up one command at a time.
        remaining=version==L"4.2.xx"?512:1;
        input.reset();
        input=std::make_unique<Input>(dir/slot(remaining));
        auto args=L"\""+exe.wstring()+L"\" -u "+version;
        for (int i=remaining;i>0;--i) args.append(L" -i ").append(slot(i)).append(L" -o out -e json");
        STARTUPINFOEXW si{};
        si.StartupInfo.cb=sizeof(STARTUPINFOW);
        // For a single export, read the CLI's completion line instead of
        // making the renderer wait for JVM shutdown. Inherit only this pipe.
        Handle writer;
        std::vector<BYTE> storage;
        if (remaining==1) {
            HANDLE r,w;
            if (!CreatePipe(&r,&w,nullptr,0)) failed();
            output.reset(r);
            writer.reset(w);
            SIZE_T size=0;
            InitializeProcThreadAttributeList(nullptr,1,0,&size);
            storage.resize(size);
            si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
            si.StartupInfo.cb=sizeof(si);
            si.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
            si.StartupInfo.hStdOutput=si.StartupInfo.hStdError=w;
            if (!SetHandleInformation(w,HANDLE_FLAG_INHERIT,HANDLE_FLAG_INHERIT) ||
                !InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size)) failed();
            if (!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                           &si.StartupInfo.hStdOutput,sizeof(HANDLE),nullptr,nullptr)) {
                DeleteProcThreadAttributeList(si.lpAttributeList);
                failed();
            }
        }
        PROCESS_INFORMATION pi{};
        DWORD flags=CREATE_NO_WINDOW|(writer?EXTENDED_STARTUPINFO_PRESENT:0);
        bool started=!exe.empty() && CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,writer!=nullptr,flags,
                                                    nullptr,dir.c_str(),&si.StartupInfo,&pi);
        if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
        if (!started)
            throw std::runtime_error(tr("请安装并激活 Spine，或设置 SAE_SPINE_CLI 指向 Spine.com",
                                        "Install and activate Spine or set SAE_SPINE_CLI to Spine.com."));
        process.reset(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    void complete() {
        auto deadline=GetTickCount64()+60000;
        std::string tail;
        while (output && WaitForSingleObject(process.get(),2)==WAIT_TIMEOUT) {
            if (GetTickCount64()>=deadline) failed();
            DWORD n=0;
            if (!PeekNamedPipe(output.get(),nullptr,0,nullptr,&n,nullptr)) break;
            if (!n) continue;
            char buf[4096];
            if (!ReadFile(output.get(),buf,sizeof(buf),&n,nullptr)) break;
            tail.append(buf,n);
            if (tail.find("\nComplete.\r\n")!=tail.npos) {
                finished=std::move(process);
                return;
            }
            if (tail.size()>16) tail.erase(0,tail.size()-16);
        }
        DWORD code=1;
        if (WaitForSingleObject(process.get(),60000)!=WAIT_OBJECT_0 ||
            !GetExitCodeProcess(process.get(),&code) || code) failed();
    }
    std::vector<uint8_t> convert(const std::wstring& version,const std::vector<uint8_t>& data) {
        if (!input || WaitForSingleObject(process.get(),0)!=WAIT_TIMEOUT) start(version);
        std::unique_ptr<Input> next;
        if (--remaining) next=std::make_unique<Input>(dir/slot(remaining));
        input->supply(data);
        input=std::move(next);
        if (input) {
            HANDLE wait[]={process.get(),input->event.get()};
            if (WaitForMultipleObjects(2,wait,FALSE,60000)!=WAIT_OBJECT_0+1) failed();
        } else complete();
        fs::remove(dir/slot(remaining+1));
        auto out=dir/L"out";
        fs::path json;
        if (!fs::is_directory(out)) failed();
        for (auto& f:fs::directory_iterator(out)) {
            if (f.path().extension()!=L".json") continue;
            if (!json.empty()) throw std::runtime_error(tr("请选择只导出一个骨架的工程",
                                                          "Choose a project with one exported skeleton."));
            json=f.path();
        }
        if (json.empty()) failed();
        auto bytes=read(json);
        fs::remove(json);
        if (!remaining) start(version);
        return bytes;
    }
};
std::mutex readersMutex;
std::map<std::wstring,std::unique_ptr<Session>> sessions;
}

std::vector<uint8_t> readProject(const std::string& version,const std::vector<uint8_t>& data) {
    std::lock_guard lock(readersMutex);
    auto line=version.substr(0,3);
    std::wstring editor;
    if (version=="legacy" || line<="4.2") editor=L"4.2.xx";
    else if (line=="4.3") editor=L"4.3.xx";
    else if (line=="5.0") editor.assign(version.begin(),version.end());
    else failed();
    auto& session=sessions[editor];
    try {
        if (!session) session=std::make_unique<Session>();
        return session->convert(editor,data);
    } catch (...) {
        session.reset();
        throw;
    }
}
}

void sae::closeProjectReaders() {
    std::lock_guard lock(assets::readersMutex);
    assets::sessions.clear();
}
