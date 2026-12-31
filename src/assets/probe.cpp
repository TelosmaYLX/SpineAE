#include "sae/language.h"
#include "internal.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace sae::assets {
std::string trim(std::string_view v) {
    auto begin = v.find_first_not_of(" \t\r\n");
    if (begin == v.npos) return {};
    return std::string(v.substr(begin, v.find_last_not_of(" \t\r\n") - begin + 1));
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

std::vector<uint8_t> read(const fs::path& path, size_t limit) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) throw std::runtime_error(sae::tr("无法读取 ","Cannot read ") + path.filename().u8string());
    auto length = static_cast<size_t>(stream.tellg());
    if (limit) length = std::min(length, limit);
    if (length > INT32_MAX) throw std::runtime_error(sae::tr("骨架文件过大","Skeleton file too large"));
    std::vector<uint8_t> bytes(length);
    if (length && !stream.seekg(0).read(reinterpret_cast<char*>(bytes.data()), length))
        throw std::runtime_error(sae::tr("文件读取不完整","Incomplete file read"));
    return bytes;
}

static bool versionLike(std::string_view tag) {
    return tag.size() >= 3 && isdigit(static_cast<unsigned char>(tag[0])) && tag[1] == '.' &&
           isdigit(static_cast<unsigned char>(tag[2])) &&
           (tag.size() == 3 || tag[3] == '.' || tag[3] == '-') &&
           tag.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-_") == tag.npos;
}

static std::string_view binaryString(std::string_view bytes, size_t& pos) {
    uint32_t length = 0;
    for (int shift = 0; pos < bytes.size() && shift <= 28; shift += 7) {
        uint8_t byte = bytes[pos++];
        length |= uint32_t(byte & 127) << shift;
        if (byte & 128) continue;
        if (!length) return {};
        if (--length > bytes.size() - pos) break;
        pos += length;
        return bytes.substr(pos - length, length);
    }
    pos = bytes.size();
    return {};
}

static Header parse(std::string_view bytes) {
    if (bytes.substr(0,3) == "\xef\xbb\xbf") bytes.remove_prefix(3);
    const auto start = bytes.find_first_not_of(" \t\n\r");
    bool binary = start == bytes.npos || bytes[start] != '{';
    std::string_view tag;
    if (binary) {
        // 4.2 stores an eight-byte hash, 3.8 stores a variable-length string.
        size_t pos = 8;
        tag = binaryString(bytes, pos);
        if (!versionLike(tag)) {
            pos = 0;
            binaryString(bytes, pos);
            tag = binaryString(bytes, pos);
        }
    } else {
        auto s = bytes.find("\"skeleton\"", start);
        auto e = bytes.find('}', s);
        auto k = bytes.find("\"spine\"", s);
        if (k < e) {
            auto colon = bytes.find(':', k + 7);
            auto quote = bytes.find('"', colon);
            if (quote < e) tag = bytes.substr(quote + 1, bytes.find('"', quote + 1) - quote - 1);
        }
    }
    if (!versionLike(tag)) throw MissingSkeletonVersion(sae::tr("未找到 Spine 骨架版本","Spine skeleton version not found"));
    Header header{Version{},std::string(tag),binary};
    auto line = header.line();
#define SAE_LINE(id, name) if (line == name) return {Version::v##id,header.tag,binary};
#include "sae/versions.inc"
#undef SAE_LINE
    throw std::runtime_error(sae::tr("不支持 Spine ","Unsupported Spine version ") + std::string(tag));
}
}

namespace sae {
fs::path spinePath(std::string name) {
    // Windows already accepts both separators. Keep saved binding bytes stable there.
    if constexpr (fs::path::preferred_separator=='/')
        std::replace(name.begin(),name.end(),'\\','/');
    return fs::u8path(name);
}

std::string extension(const fs::path& path) {
    return assets::lower(path.extension().u8string());
}

Header identify(const uint8_t* bytes, size_t size) {
    if (!bytes || size == 0) throw std::runtime_error(sae::tr("骨架为空","Empty skeleton"));
    return assets::parse({reinterpret_cast<const char*>(bytes), size});
}

std::vector<fs::path> discover(const fs::path& folder) {
    std::vector<fs::path> files;
    for (const auto& f : fs::directory_iterator(folder)) {
        if (!f.is_regular_file()) continue;
        auto head = assets::read(f.path(), 8192);
        try {
            if (assets::projectVersion(f.path(),head).empty()) identify(head.data(), head.size());
            files.push_back(f.path());
        } catch (const std::runtime_error&) { /* unrelated file */ }
    }
    std::sort(files.begin(), files.end());
    return files;
}

#ifdef _WIN32
template<class Info>
static uint64_t stampOf(const Info& data) {
    auto time=data.ftLastWriteTime;
    uint64_t stamp=(uint64_t(time.dwHighDateTime)<<32)|time.dwLowDateTime;
    uint64_t size=(uint64_t(data.nFileSizeHigh)<<32)|data.nFileSizeLow;
    return stamp^(size*1099511628211ull);
}
#endif
uint64_t fileStamp(const fs::path& file) {
    // A frame validates every sheet in the atlas. Fetch size and mtime in
    // one query per file, following symlinks via filesystem as before.
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(file.c_str(),GetFileExInfoStandard,&data) &&
        !(data.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)))
        return stampOf(data);
    std::error_code ec;
    auto t = fs::last_write_time(file, ec);
    if (ec) return 0;
    auto size = fs::file_size(file, ec);
    return uint64_t(t.time_since_epoch().count()) ^ (ec ? 0 : size * 1099511628211ull);
#else
    struct stat data{};
    if (::stat(file.c_str(),&data)) return 0;
    auto time=data.st_mtimespec;
    return (uint64_t(time.tv_sec)*1000000000+time.tv_nsec) ^ (uint64_t(data.st_size)*1099511628211ull);
#endif
}

uint64_t Asset::fileRevision() const {
#ifdef _WIN32
    // AE requests each layer several times per frame. Batch the usual case
    // of many sheets in one folder, without caching timestamps across frames.
    std::map<fs::path,uint64_t> sheets;
    if (textures.size()>=12 && !textures.front().path.empty()) {
        auto folder=textures.front().path.parent_path();
        WIN32_FIND_DATAW info{};
        auto handle=FindFirstFileExW((folder/L"*").c_str(),FindExInfoBasic,&info,FindExSearchNameMatch,nullptr,0);
        if (handle!=INVALID_HANDLE_VALUE) {
            struct Close { HANDLE h; ~Close(){ FindClose(h); } } close{handle};
            size_t left=textures.size()*2;
            do {
                if (!(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
                    sheets.emplace(folder/info.cFileName,stampOf(info));
            } while (--left && FindNextFileW(handle,&info));
        }
    }
    auto lookup=[&](const fs::path& file) {
        auto it=sheets.find(file);
        return it==sheets.end()?fileStamp(file):it->second;
    };
#else
    auto lookup=fileStamp;
#endif
    uint64_t result=0;
    auto mix=[&](const fs::path& file) {
        result=result*1099511628211ull ^ fs::hash_value(file) ^ lookup(file);
    };
    mix(path);
    if (!skeleton.empty()) result^=std::hash<std::string>{}(skeleton);
    if (!atlas.empty()) mix(atlas);
    for (auto& tex:textures) mix(tex.path);
    return result;
}

size_t Asset::memory(bool includeRegions) const {
    size_t size = bytes.capacity();
    for (const auto& tex : textures) size += tex.rgba.capacity()+tex.icc.capacity()+assets::streamBytes(tex,includeRegions);
    return size + regions.size() * sizeof(Region);
}

static fs::path sourcePath(const fs::path& file) {
    auto path=fs::absolute(file).lexically_normal();
    auto status=fs::status(path);
    if (!fs::exists(status)) throw std::runtime_error(sae::tr("找不到骨架文件","Skeleton file not found"));
    if (fs::is_directory(status)) {
        auto files = discover(path);
        if (files.empty()) throw std::runtime_error(sae::tr("目录中没有可用的 Spine 骨架","No supported Spine skeleton in folder"));
        if (files.size() > 1) throw std::runtime_error(sae::tr("目录中有多个骨架，请选定文件","Multiple skeletons in folder. Select a file"));
        return files.front();
    }
    return path;
}

std::vector<std::string> projectSkeletons(const fs::path& file) {
    auto path=sourcePath(file);
    if (extension(path)!=".spine") return {};
    auto bytes=assets::read(path);
    auto version=assets::projectVersion(path,bytes);
    if (version.empty()) return {};
    return assets::projectSkeletons(bytes,version);
}

Asset loadAsset(const fs::path& file,const AssetLinks& links) {
    Asset asset;
    asset.path=sourcePath(file);
    auto& bytes = asset.bytes;
    const auto stamp=extension(asset.path)==".spine"?fileStamp(asset.path):0;
    bytes = assets::read(asset.path);
    asset.projectVersion=assets::projectVersion(asset.path,bytes);
    if (!asset.projectVersion.empty()) assets::readProject(asset,links);
    else {
        if (!links.skeleton.empty()) throw std::runtime_error(tr("需要 Spine 工程文件","Expected a Spine project"));
        asset.header = identify(bytes.data(), bytes.size());
        assets::Dependencies deps;
        if (!asset.header.binary) {
            if (bytes[0] == 0xef) bytes.erase(bytes.begin(), bytes.begin() + 3);
            deps = assets::inspectJson(bytes);
        }
        assets::loadTextures(asset,deps,links);
    }
    bytes.push_back(0);
    buildMipmaps(asset);
    asset.revision=asset.fileRevision();
    if (!asset.projectVersion.empty() && fileStamp(asset.path)!=stamp)
        throw std::runtime_error(tr("读取时工程已更新，请重试","Project changed during loading. Try again."));
    return asset;
}
}
