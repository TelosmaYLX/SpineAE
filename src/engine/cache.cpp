#include "sae/engine.h"
#include <algorithm>
#include <condition_variable>
#include <exception>
#include <list>
#include <map>
#include <set>
#include <tuple>

namespace sae {
namespace {
using PathKey=fs::path::string_type;
PathKey normPath(const fs::path& p) {
    if (p.empty()) return {};
    auto s=fs::absolute(p).lexically_normal().native();
#ifdef _WIN32
    for (auto& c : s) if (c>=L'A' && c<=L'Z') c+=L'a'-L'A';
#endif
    return s;
}
struct NormLinks {
    PathKey atlas;
    std::map<std::string,PathKey> images;
    std::string skeleton;
    bool autoPaired() const { return atlas.empty() && images.empty(); }
    bool operator==(const NormLinks& o) const { return skeleton==o.skeleton && atlas==o.atlas && images==o.images; }
    bool operator<(const NormLinks& o) const { return std::tie(skeleton,atlas,images)<std::tie(o.skeleton,o.atlas,o.images); }
};
NormLinks normLinks(const AssetLinks& links) {
    NormLinks out;
    out.skeleton=links.skeleton;
    out.atlas=normPath(links.atlas);
    for (auto& [key,path] : links.images) out.images.emplace(key,normPath(path));
    return out;
}
NormLinks effectiveLinks(const Asset& asset,const std::string& skeleton) {
    NormLinks out;
    out.skeleton=skeleton;
    out.atlas=normPath(asset.atlas);
    for (auto& tex : asset.textures)
        if (!tex.path.empty() && tex.available()) out.images.emplace(tex.key,normPath(tex.path));
    return out;
}
struct Entry {
    PathKey path, requestPath;
    NormLinks links;
    bool autoPaired=false;
    uint64_t generation=0;
    std::shared_ptr<Source> source;
};
struct FlightKey {
    PathKey path;
    NormLinks links;
    uint64_t generation=0;
    bool operator<(const FlightKey& o) const {
        return std::tie(path,links,generation)<std::tie(o.path,o.links,o.generation);
    }
};
struct Flight {
    std::mutex mutex;
    std::condition_variable cv;
    bool done=false;
    std::shared_ptr<Source> source;
    std::exception_ptr error;
};
struct Cache {
    std::mutex mutex;
    std::list<Entry> entries;
    std::map<FlightKey,std::shared_ptr<Flight>> flights;
    uint64_t epoch=0;
};
Cache& cache() { static Cache pool; return pool; }
}

std::shared_ptr<Source> openSource(const fs::path& path,uint64_t generation,const AssetLinks& links) {
    auto& pool=cache();
    auto key=fs::absolute(path).lexically_normal();
    auto reqPath=normPath(key);
    auto reqLinks=normLinks(links);
    FlightKey flightKey{reqPath,reqLinks,generation};
    auto match=[&](const Entry& e) {
        if (e.generation!=generation || e.links.skeleton!=reqLinks.skeleton) return false;
        if (reqLinks.autoPaired()) return e.autoPaired && (e.path==reqPath || e.requestPath==reqPath);
        return e.path==reqPath && e.links==reqLinks;
    };

    std::shared_ptr<Flight> flight;
    uint64_t startEpoch=0;
    for (;;) {
        std::unique_lock lock(pool.mutex);
        auto& entries=pool.entries;
        auto it=std::find_if(entries.begin(),entries.end(),match);
        if (it!=entries.end()) {
            auto candidate=it->source;
            entries.splice(entries.begin(),entries,it);
            lock.unlock();
            if (candidate->asset().fileRevision()==candidate->asset().revision) return candidate;
            lock.lock();
            auto again=std::find_if(entries.begin(),entries.end(),match);
            if (again!=entries.end() && again->source!=candidate) continue;
        }
        auto existing=pool.flights.find(flightKey);
        if (existing!=pool.flights.end()) {
            flight=existing->second;
            lock.unlock();
            std::unique_lock waitLock(flight->mutex);
            flight->cv.wait(waitLock,[&]{ return flight->done; });
            if (flight->error) std::rethrow_exception(flight->error);
            return flight->source;
        }
        flight=std::make_shared<Flight>();
        pool.flights.emplace(flightKey,flight);
        startEpoch=pool.epoch;
        break;
    }

    // Only requests for this exact asset wait for disk I/O, decoding and parsing.
    std::shared_ptr<Source> source;
    std::exception_ptr error;
    try {
        auto asset=loadAsset(key,links);
        asset.generation=generation;
        if (asset.warmup) {
            std::vector<std::shared_ptr<Source>> candidates;
            {
                std::lock_guard lock(pool.mutex);
                for (auto& entry:pool.entries)
                    if (entry.source->asset().warmup) candidates.push_back(entry.source);
            }
            for (auto& prior:candidates) if (asset.reuseAtlas(prior->asset())) break;
        }
        source=std::make_shared<Source>(std::move(asset));
    } catch (...) {
        error=std::current_exception();
    }

    {
        std::list<Entry> retired;
        std::lock_guard lock(pool.mutex);
        auto active=pool.flights.find(flightKey);
        if (active!=pool.flights.end() && active->second==flight) pool.flights.erase(active);
        if (!error && pool.epoch==startEpoch) {
            auto& asset=source->asset();
            auto actualPath=normPath(asset.path);
            auto actualLinks=reqLinks.autoPaired()?effectiveLinks(asset,reqLinks.skeleton):reqLinks;
            auto& entries=pool.entries;
            for (auto it=entries.begin();it!=entries.end();) {
                bool same=it->generation==generation && it->links.skeleton==reqLinks.skeleton &&
                    ((it->path==actualPath && it->links==actualLinks) ||
                     (reqLinks.autoPaired() && it->autoPaired && (it->path==actualPath || it->requestPath==reqPath)));
                if (same) {
                    auto next=std::next(it);
                    retired.splice(retired.end(),entries,it);
                    it=next;
                } else ++it;
            }
            entries.push_front({actualPath,reqPath,std::move(actualLinks),reqLinks.autoPaired(),generation,source});
            // Region residency changes on every draw. Account it separately
            // so adding another layer doesn't throw away whole animated rigs.
            constexpr size_t budget=512ull*1024*1024;
            size_t bytes=0,count=0;
            std::set<const TextureWarmup*> streams;
            for (auto it=entries.begin();it!=entries.end();++it) {
                auto& cached=it->source->asset();
                bytes+=cached.memory(false)+it->source->runtimeBytes();
                if (++count>24 || (count>1 && bytes>budget)) {
                    retired.splice(retired.end(),entries,it,entries.end());
                    break;
                }
                if (cached.warmup) streams.insert(cached.warmup.get());
            }
            for (auto& entry:entries) entry.source->asset().shareRegionCache(streams.size());
        }
    }
    {
        std::lock_guard lock(flight->mutex);
        flight->source=source;
        flight->error=error;
        flight->done=true;
    }
    flight->cv.notify_all();
    if (error) std::rethrow_exception(error);
    return source;
}
void purgeSources() {
    auto& pool=cache();
    decltype(pool.entries) retired;
    std::lock_guard lock(pool.mutex);
    ++pool.epoch;
    pool.flights.clear();
    retired.swap(pool.entries);
}
size_t cachedBytes() {
    auto& pool=cache();
    std::lock_guard lock(pool.mutex);
    size_t bytes=0;
    for (auto& entry:pool.entries) bytes+=entry.source->asset().memory()+entry.source->runtimeBytes();
    return bytes;
}
}
