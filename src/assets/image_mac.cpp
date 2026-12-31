#include "sae/language.h"
#include "internal.h"
#include "image_io.h"
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <png.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>

namespace sae {
assets::SystemMemory assets::systemMemory() {
    SystemMemory memory;
    size_t length=sizeof(memory.total);
    sysctlbyname("hw.memsize",&memory.total,&length,nullptr,0);
    auto host=mach_host_self();
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count=HOST_VM_INFO64_COUNT;
    vm_size_t page=0;
    if (host_page_size(host,&page)==KERN_SUCCESS &&
        host_statistics64(host,HOST_VM_INFO64,reinterpret_cast<host_info64_t>(&vm),&count)==KERN_SUCCESS)
        memory.available=(size_t(vm.free_count)+vm.inactive_count)*page;
    mach_port_deallocate(mach_task_self(),host);
    return memory;
}

namespace {
[[noreturn]] void imageError(const fs::path& path) {
    throw std::runtime_error(tr("图片读写失败 ","Image I/O failed for ")+path.filename().u8string());
}

// Quartz associates alpha while drawing. Read PNG samples directly to preserve
// authored PMA, RGB under zero alpha, 16-bit precision and the original ICC.
struct PngReader {
    png_structp png=png_create_read_struct(PNG_LIBPNG_VER_STRING,nullptr,nullptr,nullptr);
    png_infop info=png?png_create_info_struct(png):nullptr;
    ~PngReader() { png_destroy_read_struct(&png,&info,nullptr); }
};
void readPng(Texture& t,const std::vector<uint8_t>& bytes,bool header) {
    PngReader reader;
    auto png=reader.png;
    auto info=reader.info;
    if (!info) throw std::bad_alloc();
    if (setjmp(png_jmpbuf(png))) imageError(t.path);
    struct Input { const uint8_t* p; size_t size; } input{bytes.data(),bytes.size()};
    png_set_read_fn(png,&input,[](png_structp png,png_bytep dst,png_size_t n) {
        auto& in=*static_cast<Input*>(png_get_io_ptr(png));
        if (n>in.size) png_error(png,"Truncated PNG");
        std::memcpy(dst,in.p,n);
        in.p+=n;
        in.size-=n;
    });
    png_read_info(png,info);
    bool deep=png_get_bit_depth(png,info)==16;
    assets::setDimensions(t,png_get_image_width(png,info),png_get_image_height(png,info),deep?2:1);
    if (header) return;
    png_charp name=nullptr;
    png_bytep profile=nullptr;
    int compression=0;
    png_uint_32 length=0;
    if (png_get_iCCP(png,info,&name,&compression,&profile,&length)) t.icc.assign(profile,profile+length);
    int color=png_get_color_type(png,info);
    png_set_expand(png);
    if (!(color&PNG_COLOR_MASK_COLOR)) png_set_gray_to_rgb(png);
    if (!(color&PNG_COLOR_MASK_ALPHA) && !png_get_valid(png,info,PNG_INFO_tRNS))
        png_set_add_alpha(png,deep?65535:255,PNG_FILLER_AFTER);
    if (deep) png_set_swap(png); // Native order on arm64 and x86_64.
    int passes=png_set_interlace_handling(png);
    png_read_update_info(png,info);
    size_t stride=size_t(t.width)*4*t.channelBytes;
    if (png_get_rowbytes(png,info)!=stride) imageError(t.path);
    t.rgba.resize(t.baseBytes());
    for (int pass=0;pass<passes;++pass)
        for (int y=0;y<t.height;++y) png_read_row(png,t.rgba.data()+y*stride,nullptr);
    png_read_end(png,nullptr);
}

template<class T> auto owned(T p) {
    return std::unique_ptr<std::remove_pointer_t<T>,decltype(&CFRelease)>(p,CFRelease);
}
template<class T> void unassociate(Texture& t) {
    auto* data=reinterpret_cast<T*>(t.rgba.data());
    constexpr unsigned max=std::numeric_limits<T>::max();
    for (size_t i=0;i<t.rgba.size()/sizeof(T);i+=4) {
        unsigned a=data[i+3];
        if (a && a!=max)
            for (int k=0;k<3;++k) data[i+k]=T(std::min(max,(data[i+k]*max+a/2)/a));
    }
}
void readImage(Texture& t,const std::vector<uint8_t>& bytes,bool header) {
    auto data=owned(CFDataCreateWithBytesNoCopy(nullptr,bytes.data(),bytes.size(),kCFAllocatorNull));
    if (!data) imageError(t.path);
    auto source=owned(CGImageSourceCreateWithData(data.get(),nullptr));
    if (!source) imageError(t.path);
    auto image=owned(CGImageSourceCreateImageAtIndex(source.get(),0,nullptr));
    if (!image) imageError(t.path);
    bool deep=CGImageGetBitsPerComponent(image.get())>8;
    assets::setDimensions(t,CGImageGetWidth(image.get()),CGImageGetHeight(image.get()),deep?2:1);
    if (header) return;
    auto space=CGImageGetColorSpace(image.get());
    bool rgb=space && CGColorSpaceGetModel(space)==kCGColorSpaceModelRGB;
    auto srgb=owned(rgb?nullptr:CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    if (!rgb) space=srgb.get();
    if (!space) imageError(t.path);
    auto properties=owned(CGImageSourceCopyPropertiesAtIndex(source.get(),0,nullptr));
    if (rgb && properties && CFDictionaryContainsKey(properties.get(),kCGImagePropertyProfileName)) {
        auto profile=owned(CGColorSpaceCopyICCData(space));
        if (profile) {
            auto p=CFDataGetBytePtr(profile.get());
            t.icc.assign(p,p+CFDataGetLength(profile.get()));
        }
    }
    t.rgba.resize(t.baseBytes());
    auto format=(deep?kCGBitmapByteOrder16Host:kCGBitmapByteOrder32Big)|kCGImageAlphaPremultipliedLast;
    auto context=owned(CGBitmapContextCreate(t.rgba.data(),t.width,t.height,8*t.channelBytes,
                                           size_t(t.width)*4*t.channelBytes,space,format));
    if (!context) imageError(t.path);
    CGContextSetBlendMode(context.get(),kCGBlendModeCopy);
    CGContextDrawImage(context.get(),CGRectMake(0,0,t.width,t.height),image.get());
    context.reset();
    if (deep) unassociate<uint16_t>(t);
    else unassociate<uint8_t>(t);
}
}

void assets::ImageDecoder::decode(Texture& t,std::vector<uint8_t>* encoded,bool header,bool*) {
    auto local=encoded?std::vector<uint8_t>{}:read(t.path);
    auto& bytes=encoded?*encoded:local;
    if (bytes.size()>=8 && !png_sig_cmp(bytes.data(),0,8)) readPng(t,bytes,header);
    else readImage(t,bytes,header);
}

void writePng(const fs::path& path,int width,int height,const uint8_t* rgba) {
    png_image image{};
    image.version=PNG_IMAGE_VERSION;
    image.width=width;
    image.height=height;
    image.format=PNG_FORMAT_RGBA;
    auto ok=png_image_write_to_file(&image,path.c_str(),0,rgba,0,nullptr);
    png_image_free(&image);
    if (!ok) imageError(path);
}
}
