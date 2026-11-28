#pragma once

#include "../BrowserMediaTransport.h"
#include <optional>
#include <string_view>

namespace yaozhu {

enum class Page { Collections, Videos, Detail };

struct CatalogRow {
    std::string id;
    std::string title;
    unsigned count = 0;
    bool operator==(const CatalogRow&) const = default;
};

struct VideoPart {
    unsigned number;
    std::string title;
};

struct VideoDetail {
    std::string title, description, bvid, creator, publishedAt;
    std::vector<VideoPart> parts;
};

struct CatalogData {
    std::vector<CatalogRow> rows;
    std::optional<VideoDetail> detail;
};

struct CatalogRead : atlas_browser::MediaRead {
    Page page = Page::Collections;
    std::string category, slug;
    CatalogData data;
};

std::shared_ptr<CatalogRead> Request(atlas_browser::MediaTransport& transport, Page page,
    std::string_view category = {}, std::string_view slug = {}, bool supersede = true);
CatalogData ParseCatalog(Page page, std::string_view json,
    std::string_view category = {}, std::string_view slug = {});
bool Matches(std::string_view title, std::string_view query);
std::wstring WatchUrl(std::string_view bvid, unsigned part);

}
