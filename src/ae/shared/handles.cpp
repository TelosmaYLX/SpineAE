#include "shared/host.h"
#include <atomic>
#include <cstring>

namespace sae::ae {
static std::atomic<bool> warmupMigration{false};
bool takeWarmupMigration() { return warmupMigration.exchange(false); }

PF_Handle makeHandle(const Handles& handles,std::string_view bytes) {
    auto h=handles->host_new_handle(bytes.size()+1);
    if (!h) throw std::bad_alloc();
    auto ptr=static_cast<char*>(handles->host_lock_handle(h));
    if (!ptr) { handles->host_dispose_handle(h); throw std::bad_alloc(); }
    std::memcpy(ptr,bytes.data(),bytes.size());
    ptr[bytes.size()]=0;
    handles->host_unlock_handle(h);
    return h;
}
std::string readHandle(const Handles& handles,PF_Handle h) {
    if (!h) return "{}";
    auto size=handles->host_get_handle_size(h);
    if (!size) return "{}";
    std::string text(size,0);
    auto ptr=static_cast<const char*>(handles->host_lock_handle(h));
    if (!ptr) throw std::bad_alloc();
    std::memcpy(text.data(),ptr,size);
    handles->host_unlock_handle(h);
    text.resize(std::strlen(text.c_str()));
    return text;
}

PF_Err arbitrary(SPBasicSuite* basic,PF_ArbParamsExtra& extra) {
    Handles h(basic,kPFHandleSuite,kPFHandleSuiteVersion1);
    auto& u=extra.u;
    auto make=[&](std::string_view text){return makeHandle(h,text);};
    auto read=[&](PF_Handle handle){return readHandle(h,handle);};
    switch (extra.which_function) {
    case PF_Arbitrary_NEW_FUNC:
        *u.new_func_params.arbPH=make("{}"); break;
    case PF_Arbitrary_DISPOSE_FUNC:
        if (auto handle=u.dispose_func_params.arbH) h->host_dispose_handle(handle);
        break;
    case PF_Arbitrary_COPY_FUNC:
        *u.copy_func_params.dst_arbPH=make(read(u.copy_func_params.src_arbH)); break;
    case PF_Arbitrary_FLAT_SIZE_FUNC:
        *u.flat_size_func_params.flat_data_sizePLu=A_u_long(read(u.flat_size_func_params.arbH).size()+1);
        break;
    case PF_Arbitrary_FLATTEN_FUNC: {
        auto& f=u.flatten_func_params;
        auto bytes=read(f.arbH);
        if (bytes.size()+1>f.buf_sizeLu) return PF_Err_INTERNAL_STRUCT_DAMAGED;
        std::memcpy(f.flat_dataPV,bytes.c_str(),bytes.size()+1);
        break;
    }
    case PF_Arbitrary_UNFLATTEN_FUNC: {
        auto& f=u.unflatten_func_params;
        auto p=static_cast<const char*>(f.flat_dataPV);
        auto bytes=std::string_view(p,strnlen(p,f.buf_sizeLu));
        *f.arbPH=make(bytes);
        // Unflatten can run on a worker. Only the AEGP idle hook writes streams.
        if (!warmupMigration && bytes.size()>2) {
            try {
                if (Binding::decode(bytes).legacyWarmupCycles) warmupMigration=true;
            } catch (const std::exception&) {} // Keep unreadable data for the normal error display.
        }
        break;
    }
    case PF_Arbitrary_INTERP_FUNC: {
        auto& f=u.interp_func_params;
        *f.interpPH=make(read(f.tF<1?f.left_arbH:f.right_arbH));
        break;
    }
    case PF_Arbitrary_COMPARE_FUNC: {
        auto& f=u.compare_func_params;
        *f.compareP=read(f.a_arbH)==read(f.b_arbH)?PF_ArbCompare_EQUAL:PF_ArbCompare_NOT_EQUAL;
        break;
    }
    case PF_Arbitrary_PRINT_SIZE_FUNC:
        *u.print_size_func_params.print_sizePLu=A_u_long(read(u.print_size_func_params.arbH).size()+1);
        break;
    case PF_Arbitrary_PRINT_FUNC: {
        auto& f=u.print_func_params;
        auto value=read(f.arbH);
        if (value.size()+1>f.print_sizeLu) return PF_Err_INTERNAL_STRUCT_DAMAGED;
        std::memcpy(f.print_bufferPC,value.c_str(),value.size()+1);
        break;
    }
    case PF_Arbitrary_SCAN_FUNC: {
        auto& f=u.scan_func_params;
        try {
            auto b=Binding::decode(std::string_view(f.bufPC,strnlen(f.bufPC,f.bytes_to_scanLu)));
            *f.arbPH=make(b.encode());
        } catch (const std::exception&) { return PF_Err_CANNOT_PARSE_KEYFRAME_TEXT; }
        break;
    }
    }
    return PF_Err_NONE;
}
}
