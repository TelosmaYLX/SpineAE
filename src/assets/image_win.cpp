#include "sae/language.h"
#include "image_io.h"
#include <algorithm>

namespace sae {
using Microsoft::WRL::ComPtr;
namespace {
void checkWic(HRESULT hr,const fs::path& file) {
    if (FAILED(hr)) throw std::runtime_error(sae::tr("图片读写失败 ","Image I/O failed for ") + file.filename().u8string());
}
ComPtr<IWICImagingFactory> makeFactory(const fs::path& file) {
    ComPtr<IWICImagingFactory> factory;
    checkWic(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)),file);
    return factory;
}
}

assets::SystemMemory assets::systemMemory() {
    MEMORYSTATUSEX memory{sizeof(memory)};
    if (!GlobalMemoryStatusEx(&memory)) return {};
    return {memory.ullTotalPhys,std::min(memory.ullAvailPhys,memory.ullAvailPageFile)};
}

void assets::ImageDecoder::decode(Texture& tex,std::vector<uint8_t>* bytes,bool header,bool* bgra) {
    auto& path=tex.path;
    if (!factory) factory=makeFactory(path);
    ComPtr<IWICStream> input;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (bytes) {
        checkWic(factory->CreateStream(&input),path);
        checkWic(input->InitializeFromMemory(bytes->data(),DWORD(bytes->size())),path);
        checkWic(factory->CreateDecoderFromStream(input.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder),path);
    } else checkWic(factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder),path);
    checkWic(decoder->GetFrame(0,&frame),path);
    UINT width=0,height=0;
    checkWic(frame->GetSize(&width,&height),path);
    WICPixelFormatGUID format{};
    checkWic(frame->GetPixelFormat(&format),path);
    bool deep=format==GUID_WICPixelFormat64bppRGBA || format==GUID_WICPixelFormat64bppPRGBA ||
              format==GUID_WICPixelFormat48bppRGB || format==GUID_WICPixelFormat16bppGray ||
              format==GUID_WICPixelFormat64bppBGRA || format==GUID_WICPixelFormat48bppBGR;
    setDimensions(tex,width,height,deep?2:1);
    if (header) return;
    IWICBitmapSource* pixels=frame.Get();
    if (bgra && format==GUID_WICPixelFormat32bppBGRA) {
        // A streamed PNG is mostly empty. Swizzle the occupied crop below.
        *bgra=true;
    } else {
        checkWic(factory->CreateFormatConverter(&converter),path);
        auto dest=deep?GUID_WICPixelFormat64bppRGBA:GUID_WICPixelFormat32bppRGBA;
        checkWic(converter->Initialize(frame.Get(),dest,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom),path);
        pixels=converter.Get();
    }
    tex.rgba.resize(tex.baseBytes());
    checkWic(pixels->CopyPixels(nullptr,width*4*tex.channelBytes,UINT(tex.rgba.size()),tex.rgba.data()),path);
    UINT count=0;
    if (SUCCEEDED(frame->GetColorContexts(0,nullptr,&count)) && count) {
        std::vector<ComPtr<IWICColorContext>> contexts(count);
        std::vector<IWICColorContext*> raw(count);
        for (UINT i=0;i<count;++i) {
            checkWic(factory->CreateColorContext(&contexts[i]),path);
            raw[i]=contexts[i].Get();
        }
        if (FAILED(frame->GetColorContexts(count,raw.data(),&count))) return;
        for (auto ctx:raw) {
            UINT size=0;
            if (FAILED(ctx->GetProfileBytes(0,nullptr,&size)) || !size) continue;
            tex.icc.resize(size);
            checkWic(ctx->GetProfileBytes(size,tex.icc.data(),&size),path);
            break;
        }
    }
}

void writePng(const fs::path& path, int width, int height, const uint8_t* rgba) {
    assets::Apartment apartment;
    auto factory=makeFactory(path);
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    checkWic(factory->CreateStream(&stream),path);
    checkWic(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE),path);
    checkWic(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder),path);
    checkWic(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache),path);
    checkWic(encoder->CreateNewFrame(&frame,nullptr),path);
    checkWic(frame->Initialize(nullptr),path);
    checkWic(frame->SetSize(width,height),path);
    auto format=GUID_WICPixelFormat32bppBGRA;
    checkWic(frame->SetPixelFormat(&format),path);
    if (format!=GUID_WICPixelFormat32bppBGRA) throw std::runtime_error(sae::tr("PNG 编码格式无效","Invalid PNG encoding"));
    std::vector<BYTE> row(width*4);
    for (int y=0;y<height;++y) {
        std::copy_n(rgba+size_t(y)*row.size(),row.size(),row.data());
        for (int x=0;x<width;++x) std::swap(row[4*x],row[4*x+2]);
        checkWic(frame->WritePixels(1,UINT(row.size()),UINT(row.size()),row.data()),path);
    }
    checkWic(frame->Commit(),path);
    checkWic(encoder->Commit(),path);
}
}
