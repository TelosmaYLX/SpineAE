#pragma once
#include "sae/assets.h"
#ifdef _WIN32
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif

namespace sae::assets {
struct SystemMemory { size_t total=0,available=0; };
SystemMemory systemMemory();
void setDimensions(Texture&,size_t width,size_t height,int channelBytes);

#ifdef _WIN32
struct Apartment {
    HRESULT code = CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment() { if (SUCCEEDED(code)) CoUninitialize(); }
};
#endif
// One decoder per worker. A streamed page may request the header only.
class ImageDecoder {
#ifdef _WIN32
    Apartment apartment;
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
#endif
public:
    void decode(Texture&,std::vector<uint8_t>* encoded,bool header,bool* bgra);
};
}
