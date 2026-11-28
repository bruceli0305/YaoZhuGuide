#pragma once

#include "Catalog.h"
#include <filesystem>
#include <map>

namespace yaozhu {

struct CatalogSnapshot {
    std::vector<CatalogRow> collections;
    std::map<std::string, std::vector<CatalogRow>, std::less<>> videos;
    int64_t checkedAt = 0;
};

class OfflineCatalog {
public:
    void Start(std::filesystem::path cacheFile, std::string_view seed);
    void Refresh();
    void Stop();
    std::shared_ptr<const CatalogSnapshot> Snapshot() const { return snapshot_.load(); }
    bool Loading() const { return loading_.load(); }

private:
    void Run(std::stop_token stop, const std::filesystem::path& cacheFile, std::string_view seed);

    std::atomic<std::shared_ptr<const CatalogSnapshot>> snapshot_;
    std::atomic_bool loading_ = true;
    std::mutex mutex_;
    std::condition_variable_any ready_;
    bool refreshRequested_ = false;
    std::jthread worker_;
};

}
