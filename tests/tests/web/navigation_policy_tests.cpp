#include <string_view>
#include <rstd/test/gtest.hpp>

import rstd;
import weweb;

using namespace weweb;

namespace
{
constexpr std::string_view kPage = "file:///home/u/workshop/123/index.html";
}

TEST(NavigationPolicy, WorkshopLoadsItsOwnPageFirst) {
    EXPECT_TRUE(IsNavigationAllowed(PageSource::Workshop, NavigationKind::InitialLoad, kPage, ""));
}

TEST(NavigationPolicy, WorkshopIframesLoadNothing) {
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::SubFrame, "https://example.com/", kPage));
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::SubFrame, "file:///home/u/workshop/123/inner.html", kPage));
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::SubFrame, "data:text/html,<p>x", kPage));
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::SubFrame, "about:srcdoc", kPage));
    EXPECT_FALSE(IsNavigationAllowed(PageSource::Workshop, NavigationKind::SubFrame, kPage, kPage));
    // an iframe without a src is an empty document, which loads nothing
    EXPECT_TRUE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::SubFrame, "about:blank", kPage));
}

TEST(NavigationPolicy, WorkshopPageCannotNavigateAway) {
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::MainFrame, "https://example.com/", kPage));
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::MainFrame, "file:///home/u/workshop/123/other.html", kPage));
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::MainFrame, "about:blank", kPage));
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::MainFrame, "file:///home/u/workshop/123/index.html?x=1", kPage));
    EXPECT_FALSE(IsNavigationAllowed(PageSource::Workshop, NavigationKind::MainFrame, kPage, ""));
}

TEST(NavigationPolicy, WorkshopPageMayChangeFragmentOrReload) {
    EXPECT_TRUE(IsNavigationAllowed(PageSource::Workshop, NavigationKind::MainFrame, kPage, kPage));
    EXPECT_TRUE(IsNavigationAllowed(PageSource::Workshop,
                                    NavigationKind::MainFrame,
                                    "file:///home/u/workshop/123/index.html#section",
                                    kPage));
    EXPECT_TRUE(IsNavigationAllowed(PageSource::Workshop,
                                    NavigationKind::MainFrame,
                                    kPage,
                                    "file:///home/u/workshop/123/index.html#a"));
}

TEST(NavigationPolicy, WorkshopPopupsAreBlocked) {
    EXPECT_FALSE(IsNavigationAllowed(
        PageSource::Workshop, NavigationKind::Popup, "https://example.com/", kPage));
    EXPECT_FALSE(IsNavigationAllowed(PageSource::Workshop, NavigationKind::Popup, "about:blank", kPage));
}

TEST(NavigationPolicy, ManualUrlWallpapersAreNotAffected) {
    for (auto kind : { NavigationKind::InitialLoad,
                       NavigationKind::MainFrame,
                       NavigationKind::SubFrame,
                       NavigationKind::Popup })
        EXPECT_TRUE(IsNavigationAllowed(PageSource::ManualUrl, kind, "https://example.com/", kPage));
}

TEST(NavigationPolicy, WithoutFragment) {
    EXPECT_TRUE(WithoutFragment("a#b#c") == std::string_view("a"));
    EXPECT_TRUE(WithoutFragment("a") == std::string_view("a"));
    EXPECT_TRUE(WithoutFragment("#x") == std::string_view(""));
}
