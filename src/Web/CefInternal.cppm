module weweb:cef_internal;

import rstd;

import wescene.json;

import :cef;
import :frame;
import :navigation_policy;

using namespace rstd::prelude;
using rstd::collections::HashMap;
using rstd::sync::Mutex;
using rstd::sync::atomic::Atomic;

namespace weweb
{

class AppHandler : public CefApp, public CefBrowserProcessHandler, public CefRenderProcessHandler {
public:
    AppHandler();

    AppHandler(const AppHandler&)            = delete;
    AppHandler& operator=(const AppHandler&) = delete;

    void SetMuteAudio(bool m) { m_mute_audio = m; }
    void SetSharedTextureEnabled(bool enabled) { m_shared_texture_enabled = enabled; }
    void SetRenderNodeOverride(ref<str> path) { m_render_node_override = String::make(path); }

    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
    CefRefPtr<CefRenderProcessHandler>  GetRenderProcessHandler() override { return this; }
    void                                OnBeforeCommandLineProcessing(const CefString&          process_type,
                                                                      CefRefPtr<CefCommandLine> cmd) override;

    void OnContextInitialized() override;
    void OnContextCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefV8Context> context) override;
    void OnContextReleased(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefV8Context> context) override;

    void AddRef() const override { ref_count_.AddRef(); }
    bool Release() const override {
        if (ref_count_.Release()) {
            delete this;
            return true;
        }
        return false;
    }
    bool HasOneRef() const override { return ref_count_.HasOneRef(); }
    bool HasAtLeastOneRef() const override { return ref_count_.HasAtLeastOneRef(); }

private:
    bool                          m_mute_audio { false };
    bool                          m_shared_texture_enabled { true };
    String                        m_render_node_override;
    int                           m_next_audio_context_generation { 1 };
    HashMap<rstd::uintptr_t, int> m_audio_context_generations;
    CefRefCount                   ref_count_;
};

class OsrRenderHandler : public CefRenderHandler {
public:
    OsrRenderHandler() = default;

    OsrRenderHandler(const OsrRenderHandler&)            = delete;
    OsrRenderHandler& operator=(const OsrRenderHandler&) = delete;

    void SetViewSize(int width, int height);
    void SetDeviceScaleFactor(float scale);
    void SetAcceleratedPaintCallback(Option<AcceleratedPaintCallback> cb);
    void SetCpuPaintCallback(Option<CpuPaintCallback> cb);

    void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) override;
    void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects,
                 const void* buffer, int width, int height) override;
    void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser, PaintElementType type,
                            const RectList&                dirtyRects,
                            const CefAcceleratedPaintInfo& info) override;
    bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& info) override;

    void AddRef() const override { ref_count_.AddRef(); }
    bool Release() const override {
        if (ref_count_.Release()) {
            delete this;
            return true;
        }
        return false;
    }
    bool HasOneRef() const override { return ref_count_.HasOneRef(); }
    bool HasAtLeastOneRef() const override { return ref_count_.HasAtLeastOneRef(); }

private:
    struct State {
        int                              view_w { 1280 };
        int                              view_h { 720 };
        float                            device_scale_factor { 1.0f };
        Option<AcceleratedPaintCallback> accel_cb;
        Option<CpuPaintCallback>         cpu_cb;
    };
    Mutex<State> state_;
    CefRefCount  ref_count_;
};

// What the page is given besides its user properties, as Wallpaper Engine gives it.
struct ClientOptions {
    // the page's audio listeners are fed (project.json general.supportsaudioprocessing)
    bool audio_allowed { true };
    // applyGeneralProperties({fps}) after the page loads; 0 leaves it out
    int general_fps { 0 };
    // where the page came from: a Workshop page gets no iframes, popups or redirects (Wallpaper Engine 2.9)
    PageSource source { PageSource::Workshop };
};

// Wallpaper Engine's own properties of a web wallpaper: its horizontal flip and colour options,
// which it applies to the page itself with CSS on <html> (read over DevTools in the VM,
// web-color-adjust-*). Off by default; project.json can't set them, only the user (applyProperties).
struct OwnProperties {
    bool flip { false };
    bool colour { false };
    double brightness { 50.0 };
    double contrast { 50.0 };
    double saturation { 50.0 };
    double hue { 50.0 };

    // `property` is {"value": ...} or the value itself; false when `key` isn't one of them
    bool Apply(ref<str> key, const owe::Json& property);
    // the flip or the colour options are on: <html> is styled
    bool Active() const;
    // "contrast(c) brightness(b) saturate(s) hue-rotate(hdeg)" with the colour options on, else ""
    String Filter() const;
    // sets <html>'s filter, transform and overflow-y to these values
    String StyleSnippet() const;
};

// What Wallpaper Engine hands applyUserProperties: project.json's properties with its own added
owe::Json WithWallpaperEngineProperties(const owe::Json& props);
// values set as Wallpaper Engine's applyProperties sets them (key -> value), as the page gets them:
// key -> {"value": value} (an entry that already has a "value" is kept)
owe::Json AsPropertyValues(const owe::Json& values);

class ClientHandler : public CefClient,
                      public CefLifeSpanHandler,
                      public CefLoadHandler,
                      public CefRequestHandler,
                      public CefDisplayHandler {
public:
    explicit ClientHandler(owe::Json user_props, CefRefPtr<OsrRenderHandler> render_handler,
                           bool initially_muted, ClientOptions options = {});

    ClientHandler(const ClientHandler&)            = delete;
    ClientHandler& operator=(const ClientHandler&) = delete;

    void SetAudioDemandCallback(Option<AudioDemandCallback> cb);
    void SetAudioMuted(bool muted);
    void RequestClose();
    // Wallpaper Engine's pause: the page runs setPaused(true), then its renderer is stopped
    // (SIGSTOP) once the page says so (weweb.pause-ack); resuming continues it first. Where
    // processes can't be stopped, the page is hidden.
    void                  SetPaused(bool paused);
    void                  CloseBrowsers();
    bool                  IsClosing() const;
    bool                  IsClosed() const;
    CefRefPtr<CefBrowser> GetBrowser() const;
    // user properties set before the page loads, handed to it after project.json's in a second
    // applyUserProperties call, as Wallpaper Engine's applyProperties does
    void SetPropertyOverrides(owe::Json properties);
    // records Wallpaper Engine's own properties among `properties` (key -> {"value": ...}) and
    // restyles the page; true when there were any
    bool ApplyOwnProperties(CefRefPtr<CefFrame> frame, const owe::Json& properties);

    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefLoadHandler>     GetLoadHandler() override { return this; }
    CefRefPtr<CefRequestHandler>  GetRequestHandler() override { return this; }
    CefRefPtr<CefDisplayHandler>  GetDisplayHandler() override { return this; }
    CefRefPtr<CefRenderHandler>   GetRenderHandler() override { return render_handler_; }

    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
    bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
                       const CefString& target_url, const CefString& target_frame_name,
                       cef_window_open_disposition_t target_disposition, bool user_gesture,
                       const CefPopupFeatures& popup_features, CefWindowInfo& window_info,
                       CefRefPtr<CefClient>& client, CefBrowserSettings& settings,
                       CefRefPtr<CefDictionaryValue>& extra_info,
                       bool*                          no_javascript_access) override;
    void OnBeforePopupAborted(CefRefPtr<CefBrowser> browser, int popup_id) override;
    // navigation policy (NavigationPolicy.cppm): cancels what a Workshop page may not load
    bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefRequest> request, bool user_gesture,
                        bool is_redirect) override;
    bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          const CefString& target_url, cef_window_open_disposition_t disposition,
                          bool user_gesture) override;
    bool DoClose(CefRefPtr<CefBrowser> browser) override;
    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

    void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                   int httpStatusCode) override;

    bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level,
                          const CefString& message, const CefString& source, int line) override;
    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                  CefProcessId                 source_process,
                                  CefRefPtr<CefProcessMessage> message) override;

    void AddRef() const override { ref_count_.AddRef(); }
    bool Release() const override {
        if (ref_count_.Release()) {
            delete this;
            return true;
        }
        return false;
    }
    bool HasOneRef() const override { return ref_count_.HasOneRef(); }
    bool HasAtLeastOneRef() const override { return ref_count_.HasAtLeastOneRef(); }

private:
    enum class State
    {
        Creating,
        Open,
        Closing,
        Closed
    };

    void FinishClose();

    owe::Json                   user_props_;
    ClientOptions               options_;
    CefRefPtr<OsrRenderHandler> render_handler_;
    CefRefPtr<CefBrowser>       browser_;
    Vec<CefRefPtr<CefBrowser>>  browsers_;
    Vec<CefRefPtr<CefBrowser>>  pending_close_;
    State                       state_ { State::Creating };
    bool                        creation_pending_ { true };
    bool                        main_frame_loaded_ { false };
    usize                       pending_popups_ {};
    Option<AudioDemandCallback> audio_demand_cb_;
    int                         audio_context_generation_ { 0 };
    bool                        audio_demand_ { false };
    bool                        audio_muted_ { false };
    Atomic<bool>                property_injected_ { false };
    owe::Json                   property_overrides_ { owe::Json::Null() };
    OwnProperties               own_;
    bool                        want_paused_ { false };
    int                         stopped_renderer_ { 0 };
    CefRefCount                 ref_count_;
};

String BuildPropertyListenerSnippet(const owe::Json& props);
String BuildPropertyPatchSnippet(ref<str> key, const owe::Json& value);
String BuildPropertiesPatchSnippet(const owe::Json& properties);
String BuildAudioResponseSnippet(slice<float> data);
String BuildGeneralPropertiesJson(int fps);
String BuildGeneralPropertiesSnippet(int fps);
String BuildPageApiSnippet();
String BuildAudioApiSnippet();
String BuildPausePseudoAnimationsSnippet();
String BuildPausedSnippet(bool paused);
void   InjectUserProperties(CefRefPtr<CefBrowser> browser, const owe::Json& props);

} // namespace weweb
