/// @file toc.cpp
/// TOC parsing.

#include "ow/ui/toc.hpp"

#include "ow/core/strings.hpp"

#include <algorithm>

namespace ow::ui {

namespace {

constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

std::string_view trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    const auto last = s.find_last_not_of(" \t");
    return s.substr(first, last - first + 1);
}

// `## Key: Value`; anything else after "##" is a comment.
void parseMetadata(std::string_view line, Toc& toc) {
    const std::string_view body = line.substr(2);
    const auto colon = body.find(':');
    if (colon == std::string_view::npos) return;
    const auto key = trim(body.substr(0, colon));
    if (key.empty() || key.contains(' ')) return;
    toc.metadata.emplace_back(key, trim(body.substr(colon + 1)));
}

} // namespace

std::string_view Toc::value(std::string_view key) const {
    const auto it = std::ranges::find_if(metadata, [&](const auto& kv) { return core::iequals(kv.first, key); });
    return it == metadata.end() ? std::string_view{} : std::string_view{it->second};
}

Toc parseToc(std::string_view text) {
    if (text.starts_with(kUtf8Bom)) text.remove_prefix(kUtf8Bom.size());
    Toc toc;
    while (!text.empty()) {
        const auto end = text.find_first_of("\r\n");
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty()) continue;
        if (line.front() == '#') {
            if (line.starts_with("##")) parseMetadata(line, toc);
            continue;
        }
        const auto last = line.find_last_not_of(' ');
        if (last != std::string_view::npos) toc.files.emplace_back(line.substr(0, last + 1));
    }
    return toc;
}

} // namespace ow::ui
