module;

#include <string_view>

export module weweb:navigation_policy;

export namespace weweb
{

// Where a page came from. Wallpaper Engine 2.9 ("App hardening") removed iframes and page redirects from
// Workshop wallpapers; the manual "Open URL" wallpapers a user adds themselves are not affected.
enum class PageSource
{
    Workshop, // a project.json of type "web" in a Workshop/local project directory
    ManualUrl // a URL the user added by hand (owe has no such mode yet; kept so the rule is in one place)
};

enum class NavigationKind
{
    InitialLoad, // the first load of the main frame: the project's own index.html
    MainFrame,   // any later main frame navigation: location.href/assign/replace, meta refresh, a link, a form
    SubFrame,    // an iframe/frame loading a document
    Popup        // window.open, target="_blank", ctrl-click
};

// Open question: whether Wallpaper Engine leaves a blocked <iframe> element in the page (loading nothing) or
// removes it is unknown. We leave the element and load nothing. Flip this to allow about:blank only/none.
inline constexpr bool kWorkshopIframesLoadNothing = true;

// May `target_url` load? `current_url` is the main frame's url (what a main frame navigation leaves).
// A Workshop page may only load its own index.html first; afterwards it can only change its own fragment
// or reload itself (the same document): no iframe loads, no popup, no navigation elsewhere.
bool IsNavigationAllowed(PageSource source, NavigationKind kind, std::string_view target_url,
                         std::string_view current_url);

// `url` without its #fragment
std::string_view WithoutFragment(std::string_view url);

} // namespace weweb
