module;

#include <string>
#include <string_view>

#if defined(__unix__) || defined(__APPLE__)
#    include <signal.h>
#endif

module weweb;

import rstd;
import rstd.cppstd;

import :cef;
import :cef_internal;
import :navigation_policy;

using namespace rstd::prelude;
using rstd::cppstd::as_str;
using rstd::cppstd::to_string;
using rstd::io::eprintln;
using rstd::sync::atomic::Ordering;

namespace weweb
{

ClientHandler::ClientHandler(owe::Json user_props, CefRefPtr<OsrRenderHandler> render_handler,
                             bool initially_muted, ClientOptions options)
    : user_props_(rstd::move(user_props)),
      options_(options),
      render_handler_(rstd::move(render_handler)),
      audio_muted_(initially_muted) {}

void ClientHandler::SetAudioDemandCallback(Option<AudioDemandCallback> cb) {
    if (IsClosing()) return;
    audio_demand_cb_ = rstd::move(cb);
    if (auto callback = audio_demand_cb_.clone(); callback) (*callback)->operator()(audio_demand_);
}

void ClientHandler::SetAudioMuted(bool muted) {
    audio_muted_ = muted;
    if (auto browser = GetBrowser()) browser->GetHost()->SetAudioMuted(muted);
}

bool ClientHandler::IsClosing() const {
    return state_ == State::Closing || state_ == State::Closed;
}

bool ClientHandler::IsClosed() const { return state_ == State::Closed; }

CefRefPtr<CefBrowser> ClientHandler::GetBrowser() const { return IsClosing() ? nullptr : browser_; }

void ClientHandler::SetPaused(bool paused) {
    want_paused_ = paused;
#if defined(__unix__) || defined(__APPLE__)
    // a stopped renderer continues before the page hears it can run again
    if (! paused && stopped_renderer_ > 0) {
        (void)::kill(stopped_renderer_, SIGCONT);
        stopped_renderer_ = 0;
    }
#endif
}

void ClientHandler::RequestClose() {
    if (IsClosing()) return;
    SetPaused(false);
    state_ = State::Closing;
    render_handler_->SetAcceleratedPaintCallback(None());
    render_handler_->SetCpuPaintCallback(None());
    audio_demand_ = false;
    if (auto callback = audio_demand_cb_.take()) (*callback)->operator()(false);

    pending_close_.reserve(browsers_.len());
    for (const auto& browser : browsers_) pending_close_.push(CefRefPtr<CefBrowser>(browser));
    FinishClose();
}

void ClientHandler::CloseBrowsers() {
    // Do not destroy a newly created browser from its OnAfterCreated callback.
    auto closing = rstd::move(pending_close_);
    for (const auto& browser : closing)
        if (browser->IsValid()) browser->GetHost()->CloseBrowser(true);
}

void ClientHandler::FinishClose() {
    if (state_ == State::Closing && ! creation_pending_ && pending_popups_ == usize() &&
        browsers_.is_empty())
        state_ = State::Closed;
}

void ClientHandler::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
    if (browser->IsPopup()) {
        if (pending_popups_ > usize()) --pending_popups_;
    } else {
        creation_pending_ = false;
        browser_          = browser;
    }
    browsers_.push(CefRefPtr<CefBrowser>(browser));
    if (IsClosing()) {
        pending_close_.push(CefRefPtr<CefBrowser>(browser));
        return;
    }
    state_ = State::Open;
    browser->GetHost()->SetAudioMuted(audio_muted_);
}

bool ClientHandler::OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request, bool, bool) {
    if (! frame || ! request) return false;
    const bool main = frame->IsMain();
    // the first main frame navigation is the project's own index.html
    auto kind = ! main ? NavigationKind::SubFrame
              : ! main_frame_loaded_ ? NavigationKind::InitialLoad
                                     : NavigationKind::MainFrame;
    if (main) main_frame_loaded_ = true;
    const std::string target  = request->GetURL().ToString();
    const std::string current = browser && browser->GetMainFrame() ? browser->GetMainFrame()->GetURL().ToString()
                                                                   : std::string();
    if (IsNavigationAllowed(options_.source, kind, target, current)) return false;
    eprintln("weweb: blocked {} to {}",
             as_str(main ? "navigation" : "iframe load").unwrap(),
             as_str(target).unwrap());
    return true;
}

bool ClientHandler::OnOpenURLFromTab(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                                     const CefString& target_url, cef_window_open_disposition_t,
                                     bool) {
    return ! IsNavigationAllowed(
        options_.source, NavigationKind::Popup, target_url.ToString(), std::string_view());
}

bool ClientHandler::OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int,
                                  const CefString& target_url, const CefString&,
                                  cef_window_open_disposition_t, bool, const CefPopupFeatures&,
                                  CefWindowInfo&, CefRefPtr<CefClient>&, CefBrowserSettings&,
                                  CefRefPtr<CefDictionaryValue>&, bool*) {
    if (IsClosing()) return true;
    if (! IsNavigationAllowed(
            options_.source, NavigationKind::Popup, target_url.ToString(), std::string_view())) {
        eprintln("weweb: blocked popup to {}", as_str(target_url.ToString()).unwrap());
        return true;
    }
    ++pending_popups_;
    return false;
}

void ClientHandler::OnBeforePopupAborted(CefRefPtr<CefBrowser>, int) {
    if (pending_popups_ > usize()) --pending_popups_;
    FinishClose();
}

bool ClientHandler::DoClose(CefRefPtr<CefBrowser> /*browser*/) {
    return false; // proceed with the default close
}

void ClientHandler::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
    for (usize index {}; index < browsers_.len(); ++index) {
        if (browsers_[index]->IsSame(browser)) {
            (void)browsers_.remove(index);
            break;
        }
    }
    if (browser_ && browser_->IsSame(browser)) {
        browser_ = nullptr;
        RequestClose();
    }
    FinishClose();
}

bool ClientHandler::OnProcessMessageReceived(CefRefPtr<CefBrowser> /*browser*/,
                                             CefRefPtr<CefFrame> /*frame*/,
                                             CefProcessId                 source_process,
                                             CefRefPtr<CefProcessMessage> message) {
    if (source_process == PID_RENDERER && message && message->GetName() == "weweb.pause-ack") {
#if defined(__unix__) || defined(__APPLE__)
        auto args = message->GetArgumentList();
        // (a resume that came first leaves the renderer running)
        if (want_paused_ && ! IsClosing() && args && args->GetSize() >= 1 && args->GetInt(0) > 1 &&
            stopped_renderer_ == 0) {
            stopped_renderer_ = args->GetInt(0);
            (void)::kill(stopped_renderer_, SIGSTOP);
        }
#endif
        return true;
    }
    if (source_process != PID_RENDERER || ! message || message->GetName() != "weweb.audio-demand")
        return false;
    if (IsClosing()) return true;
    auto args = message->GetArgumentList();
    if (! args || args->GetSize() < 2) return true;
    const int generation = args->GetInt(0);
    if (generation < audio_context_generation_) return true;
    if (generation > audio_context_generation_) {
        audio_context_generation_ = generation;
        if (audio_demand_) {
            audio_demand_ = false;
            if (auto callback = audio_demand_cb_.clone(); callback) (*callback)->operator()(false);
        }
    }
    // a page that doesn't declare audio processing hears nothing, as in Wallpaper Engine
    const bool active = args->GetBool(1) && options_.audio_allowed;
    if (active != audio_demand_) {
        audio_demand_ = active;
        if (auto callback = audio_demand_cb_.clone(); callback) (*callback)->operator()(active);
    }
    return true;
}

void ClientHandler::OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                              int /*httpStatusCode*/) {
    if (IsClosing() || ! frame || ! frame->IsMain() || ! browser_ || ! browser_->IsSame(browser))
        return;
    bool expected = false;
    if (! property_injected_.compare_exchange_strong(
            expected, true, Ordering::SeqCst, Ordering::SeqCst))
        return;
    if (auto main = browser->GetMainFrame(); main)
        main->ExecuteJavaScript(to_string(BuildPausePseudoAnimationsSnippet().as_str()),
                                "weweb://internal/pause_pseudo_animations.js",
                                0);
    // as Wallpaper Engine hands them: project.json's with its own flip and colour options added
    InjectUserProperties(browser, WithWallpaperEngineProperties(user_props_));
    if (options_.general_fps > 0) {
        if (auto main = browser->GetMainFrame(); main)
            main->ExecuteJavaScript(
                to_string(BuildGeneralPropertiesSnippet(options_.general_fps).as_str()),
                "weweb://internal/apply_general_properties.js",
                0);
    }
    if (property_overrides_.is_object() && ! property_overrides_.as_object().unwrap()->is_empty()) {
        auto handed = AsPropertyValues(property_overrides_);
        ApplyOwnProperties(frame, handed);
        frame->ExecuteJavaScript(to_string(BuildPropertiesPatchSnippet(handed).as_str()),
                                 "weweb://internal/apply_user_properties.js",
                                 0);
    }
}

void ClientHandler::SetPropertyOverrides(owe::Json properties) {
    property_overrides_ = rstd::move(properties);
}

bool ClientHandler::ApplyOwnProperties(CefRefPtr<CefFrame> frame, const owe::Json& properties) {
    auto object = properties.as_object();
    if (object.is_none()) return false;
    bool any = false;
    (*object)->iter().for_each([&](auto entry) {
        auto [key, property] = entry;
        any |= own_.Apply(key->as_str(), *property);
    });
    if (any && frame)
        frame->ExecuteJavaScript(
            to_string(own_.StyleSnippet().as_str()), "weweb://internal/own_properties.js", 0);
    return any;
}

bool ClientHandler::OnConsoleMessage(CefRefPtr<CefBrowser> /*browser*/, cef_log_severity_t level,
                                     const CefString& message, const CefString& source, int line) {
    const char* level_str = "info";
    // LOGSEVERITY_VERBOSE and LOGSEVERITY_DEBUG share the same numeric
    // value in CEF; only one needs a case label.
    switch (level) {
    case LOGSEVERITY_DEBUG: level_str = "debug"; break;
    case LOGSEVERITY_INFO: level_str = "info"; break;
    case LOGSEVERITY_WARNING: level_str = "warn"; break;
    case LOGSEVERITY_ERROR: level_str = "error"; break;
    case LOGSEVERITY_FATAL: level_str = "fatal"; break;
    default: break;
    }
    eprintln("weweb [{}] {} ({}:{})",
             as_str(level_str).unwrap(),
             as_str(message.ToString()).unwrap(),
             as_str(source.ToString()).unwrap(),
             line);
    return false; // also let CEF's default handler log
}

} // namespace weweb
