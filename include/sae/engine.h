#pragma once
#include "sae/assets.h"
#include "sae/time.h"
#include <atomic>
#include <memory>
#include <mutex>

namespace sae {
class Player;
class Source : public std::enable_shared_from_this<Source> {
public:
    explicit Source(Asset asset);
    ~Source();
    Source(const Source&)=delete;
    Source& operator=(const Source&)=delete;
    const Asset& asset() const { return asset_; }
    size_t runtimeBytes() const { return imported_*instances_.load(std::memory_order_relaxed); }
    const Rig& rig() const { return rig_; }
    Player checkout(const Timeline* timeline=nullptr);
private:
    friend class Player;
    SaRuntime* create() const;
    void recycle(SaRuntime*,uint64_t);
    const Asset asset_;
    const SaApi& api_;
    Rig rig_;
    std::mutex mutex_;
    struct Idle { SaRuntime* runtime; uint64_t revision; };
    std::vector<Idle> pool_;
    size_t imported_=0,slots_=1;
    std::atomic<size_t> instances_{1};
};

// A lease has exclusive use of a runtime, even when two requests use the same thread.
class Player {
public:
    Player(const Player&)=delete;
    Player& operator=(const Player&)=delete;
    ~Player();
    // Views remain valid until the next evaluation on this lease.
    SaFrame sample(const Timeline& timeline,double seconds,SaSampleMode mode=SA_DRAW,const std::string& previewSlot={},
                   const std::vector<SaTexturePlacement>& placements={});
private:
    friend class Source;
    Player(std::shared_ptr<Source> owner,SaRuntime* runtime);
    std::shared_ptr<Source> owner_;
    SaRuntime* runtime_;
    uint64_t revision_=0;
    std::vector<SaKey> keys_;
    std::vector<SaIkTarget> iks_;
    std::vector<SaSlider> sliders_;
    std::vector<SaBoneControl> bones_;
};

std::shared_ptr<Source> openSource(const fs::path& path,uint64_t generation=0,const AssetLinks& links={});
Playback initialPlayback(Source& source);
void purgeSources();
size_t cachedBytes();
}
