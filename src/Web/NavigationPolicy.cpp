module;

#include <string_view>

module weweb;

import :navigation_policy;

namespace weweb
{

std::string_view WithoutFragment(std::string_view url) {
    auto hash = url.find('#');
    return hash == std::string_view::npos ? url : url.substr(0, hash);
}

bool IsNavigationAllowed(PageSource source, NavigationKind kind, std::string_view target_url,
                         std::string_view current_url) {
    if (source == PageSource::ManualUrl) return true;
    switch (kind) {
    case NavigationKind::InitialLoad: return true;
    case NavigationKind::MainFrame:
        // a fragment change or a reload stays on the same document
        return ! current_url.empty() && WithoutFragment(target_url) == WithoutFragment(current_url);
    case NavigationKind::SubFrame:
        // an iframe without a src is an empty about:blank document: nothing to load
        return kWorkshopIframesLoadNothing && target_url == "about:blank";
    case NavigationKind::Popup: return false;
    }
    return false;
}

} // namespace weweb
