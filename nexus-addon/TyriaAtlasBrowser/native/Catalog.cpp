#include "Catalog.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace yaozhu {
namespace {

using winrt::Windows::Data::Json::JsonObject;
using atlas_browser::CatalogApiUrl;

std::wstring Path(std::string_view category, std::string_view slug = {})
{
    std::wstring path = L"/catalog";
    if (!category.empty()) path += L"/" + std::wstring(winrt::to_hstring(category));
    if (!slug.empty()) path += L"/" + std::wstring(winrt::to_hstring(slug));
    return path;
}

std::string Text(const JsonObject& row, const wchar_t* key, size_t limit = 300)
{
    const auto input = row.GetNamedString(key, L"");
    auto length = std::min(input.size(), static_cast<uint32_t>(limit));
    if (length > 0 && input[length - 1] >= 0xD800 && input[length - 1] <= 0xDBFF) --length;
    std::wstring value(input.data(), length);
    for (auto& ch : value) {
        if (ch < L' ' && ch != L'\r' && ch != L'\n' && ch != L'\t') ch = L' ';
    }
    return winrt::to_string(value);
}

char Lower(char ch)
{
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

bool IsBvid(std::string_view value)
{
    return value.size() == 12 && value.starts_with("BV")
        && std::all_of(value.begin() + 2, value.end(), [](char ch) {
            return (Lower(ch) >= 'a' && Lower(ch) <= 'z') || (ch >= '0' && ch <= '9');
        });
}

void Project(atlas_browser::MediaRead& raw)
{
    auto& read = static_cast<CatalogRead&>(raw);
    winrt::init_apartment();
    struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
    read.data = ParseCatalog(read.page,
        {reinterpret_cast<const char*>(read.result.bytes.data()), read.result.bytes.size()},
        read.category, read.slug);
    read.result.bytes = {};
}

}

CatalogData ParseCatalog(Page page, std::string_view json, std::string_view category, std::string_view slug)
{
    const auto root = JsonObject::Parse(winrt::to_hstring(json));
    CatalogData data;
    if (page == Page::Detail) {
        if (Text(root, L"category") != category || Text(root, L"slug") != slug
            || Text(root, L"sourceType") != "bilibili-authorized")
            throw std::invalid_argument("Guide identity does not match");
        const auto source = root.GetNamedObject(L"bilibili");
        VideoDetail detail{Text(root, L"title"), Text(root, L"description", 2000),
            Text(source, L"bvid"), Text(source, L"creatorName"), Text(source, L"publicationTime"), {}};
        std::string expected = "bilibili-" + detail.bvid;
        std::transform(expected.begin(), expected.end(), expected.begin(), Lower);
        if (detail.title.empty() || !IsBvid(detail.bvid) || expected != slug)
            throw std::invalid_argument("Video identity does not match");
        const auto rows = source.GetNamedArray(L"parts");
        if (rows.Size() > 1000) throw std::length_error("Too many video parts");
        for (const auto& row : rows) {
            const auto part = row.GetObject();
            const auto number = part.GetNamedNumber(L"partNo");
            if (!(number >= 1 && number <= 1000 && number == std::floor(number)))
                throw std::invalid_argument("Invalid video part");
            const auto index = static_cast<unsigned>(number);
            if (!detail.parts.empty() && index <= detail.parts.back().number)
                throw std::invalid_argument("Unordered video parts");
            detail.parts.push_back({index, Text(part, L"partTitle")});
        }
        data.detail = std::move(detail);
        return data;
    }

    const bool directory = page == Page::Collections;
    const auto rows = root.GetNamedArray(directory ? L"categories" : L"entries");
    if (rows.Size() > (directory ? 500u : 5000u)) throw std::length_error("Catalog too large");
    data.rows.reserve(rows.Size());
    for (const auto& row : rows) {
        const auto entry = row.GetObject();
        auto entryCategory = Text(entry, L"category");
        auto title = Text(entry, L"title");
        if (entryCategory.empty() || title.empty()) continue;
        auto entrySlug = directory ? std::string{} : Text(entry, L"slug");
        if (!directory && (entryCategory != category || entrySlug.empty())) continue;
        if (CatalogApiUrl(Path(entryCategory, entrySlug)).empty()) continue;
        const auto count = directory ? std::clamp(entry.GetNamedNumber(L"count", 0), 0.0, 100000.0) : 0;
        data.rows.push_back({directory ? std::move(entryCategory) : std::move(entrySlug),
            std::move(title), static_cast<unsigned>(count)});
    }
    return data;
}

std::shared_ptr<CatalogRead> Request(atlas_browser::MediaTransport& transport, Page page,
    std::string_view category, std::string_view slug, bool supersede)
{
    if (supersede) transport.Cancel();
    auto read = std::make_shared<CatalogRead>();
    read->page = page;
    read->category = category;
    read->slug = slug;
    read->generation = transport.Generation();
    read->catalog = true;
    read->url = CatalogApiUrl(Path(category, slug));
    read->project = Project;
    if (read->url.empty() || !transport.Submit(read)) {
        read->result.failure = read->url.empty() ? "url-policy" : "submit";
        read->complete = true;
    }
    return read;
}

bool Matches(std::string_view title, std::string_view query)
{
    while (!query.empty() && query.front() == ' ') query.remove_prefix(1);
    while (!query.empty() && query.back() == ' ') query.remove_suffix(1);
    return query.empty() || std::search(title.begin(), title.end(), query.begin(), query.end(),
        [](char a, char b) { return Lower(a) == Lower(b); }) != title.end();
}

std::wstring WatchUrl(std::string_view bvid, unsigned part)
{
    if (!IsBvid(bvid) || part < 1 || part > 1000) return {};
    return L"https://www.bilibili.com/video/" + std::wstring(winrt::to_hstring(bvid))
        + L"?p=" + std::to_wstring(part);
}

}
