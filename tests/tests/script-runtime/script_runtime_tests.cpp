#include <cmath>
#include <rstd/test/gtest.hpp>

import rstd.cppstd;
import rstd;
import eigen;
import wescene.json;
import wescene.pkg.parse;
import wescene.types;
import wescene.scene;
import wescene.script;
import wescene.testing.json_builder;

using namespace owe::script;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;

namespace
{

// Build a one-shot FieldScript whose update() returns a host-visible counter.
// The module body schedules timers/intervals that mutate that counter, so we
// can observe the JsRuntime's deferred-callback sweep through FieldScript's
// last_value().
FieldScript* MakeProbe(JsRuntime& rt, const char* sha, const char* src,
                       owe::SceneNode* node = nullptr) {
    return rt.MakeFieldScript(rstd::cppstd::as_str(src).unwrap(),
                              rstd::cppstd::as_str(sha).unwrap(),
                              FieldKind::Scalar,
                              /*properties_config=*/owe::MakeObject(),
                              /*initial_value=*/owe::IntoJson(0),
                              /*node=*/node);
}

double Tick(JsRuntime& rt, double runtime) {
    FrameInputs fi {};
    fi.runtime = float(runtime);
    rt.SetFrameInputs(fi);
    rt.TickAll();
    // last_value() of the last MakeFieldScript'd script — caller must own a
    // pointer, but for this test the call site walks via ForEach.
    return 0.0;
}

double LastScalar(FieldScript* fs) {
    EXPECT_TRUE(fs->last_value().is_Scalar());
    if (! fs->last_value().is_Scalar()) return 0.0;
    return fs->last_value().as_Scalar().value.v;
}

struct ParticleControlState {
    std::array<float, 3> colorn { 1.0f, 1.0f, 1.0f };
    bool                 playing { true };
    int                  resets { 0 };
};

struct ParticleControlProbe {
    Arc<ParticleControlState> state;

    Vec<float> Get(ref<str> field) const {
        Vec<float> out;
        if (field != "colorn"_str) return out;
        for (float value : state->colorn) out.push(float(value));
        return out;
    }
    void Apply(ref<str> field, slice<float> values) {
        if (field != "colorn"_str || values.len() < usize(3)) return;
        state->colorn = { values[usize()], values[usize(1)], values[usize(2)] };
    }
    void Play() {
        state->playing = true;
        state->resets++;
    }
    void Stop() {
        state->playing = false;
        state->resets++;
    }
    void Pause() { state->playing = false; }
    bool IsPlaying() const { return state->playing; }
    void Emit(u32) const {}
};

struct SoundControlState {
    float volume { 1.0f };
    bool  playing { true };
};

struct SoundControlProbe {
    Arc<SoundControlState> state;

    void Play() { state->playing = true; }
    void Stop() { state->playing = false; }
    void Pause() { state->playing = false; }
    bool IsPlaying() const { return state->playing; }
    void SetVolume(float volume) { state->volume = volume; }
};

} // namespace

TEST(ScriptInitialization, UsesSceneOwnerOrderInsteadOfRegistrationOrder) {
    auto root = Arc<owe::SceneNode>::make();

    JsRuntime rt;
    auto*     consumer = rt.MakeFieldScript(
        R"JS(
            let seen = -1;
            export function init() { seen = shared.ready; }
            export function update() { return seen; }
        )JS"_str,
        "test/init_order_consumer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    auto* producer = rt.MakeFieldScript(
        R"JS(
            export function init() { shared.ready = 7; }
            export function update() { return 0; }
        )JS"_str,
        "test/init_order_producer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(consumer, nullptr);
    ASSERT_NE(producer, nullptr);

    rt.SetInitializationOrder(*consumer, 1);
    rt.SetInitializationOrder(*producer, 0);
    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();

    EXPECT_EQ(LastScalar(consumer), 7.0);
}

TEST(ScriptInitialization, DispatchesGeneralSettingsToInitialAndNewScripts) {
    auto      root = Arc<owe::SceneNode>::make();
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            let language = '';
            let events = 0;
            let initialized = false;
            export function applyGeneralSettings(settings) {
                if (settings.hasOwnProperty('language')) language = settings.language;
                events++;
            }
            export function init() { initialized = language === 'en-us'; }
            export function update() {
                return (initialized ? 100 : 0) + (language === 'zh-chs' ? 10 : 0) + events;
            }
        )JS"_str,
        "test/general_settings"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(script, nullptr);
    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();
    EXPECT_EQ(LastScalar(script), 101.0);

    auto changes = rstd::json::Map::make();
    changes.insert("language"_Str, owe::Json::String("zh-chs"_Str));
    rt.SetGeneralSettings(owe::Json::Object(rstd::move(changes)));
    rt.TickAll();
    EXPECT_EQ(LastScalar(script), 112.0);

    auto* later = rt.MakeFieldScript(
        R"JS(
            let language = '';
            export function applyGeneralSettings(settings) { language = settings.language; }
            export function update() { return language === 'zh-chs' ? 1 : 0; }
        )JS"_str,
        "test/general_settings_later"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(later, nullptr);
    rt.TickAll();
    EXPECT_EQ(LastScalar(later), 1.0);
}

TEST(ScriptValueCoercion, PreservesVec4InitialAndReturnValues) {
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            export function update(value) { return value.add(new Vec4(1, 2, 3, 4)); }
        )JS"_str,
        "test/vec4_value"_str,
        FieldKind::Vec4,
        owe::MakeObject(),
        owe::IntoJson("0.5 1.5 2.5 3.5"));
    ASSERT_NE(script, nullptr);

    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_Vec4());
    const auto& value = script->last_value().as_Vec4().value;
    EXPECT_DOUBLE_EQ(value.x, 1.5);
    EXPECT_DOUBLE_EQ(value.y, 3.5);
    EXPECT_DOUBLE_EQ(value.z, 5.5);
    EXPECT_DOUBLE_EQ(value.w, 7.5);
}

// Wallpaper Engine gives a property script its own copy of the value in each
// call; only what the script returns changes the property.
TEST(ScriptValueCoercion, InitChangesWithoutReturnLeaveTheValue) {
    auto root = Arc<owe::SceneNode>::make();

    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            export function init(value) { value.x = 900; }
            export function update(value) { return value; }
        )JS"_str,
        "test/init_without_return"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("300 200 0"));
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_Vec3());
    EXPECT_DOUBLE_EQ(script->last_value().as_Vec3().value.x, 300.0);
}

TEST(ScriptValueCoercion, UpdateChangesWithoutReturnDoNotReachTheNextCall) {
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            let calls = 0;
            export function update(value) {
                if (calls++ === 0) {
                    value.x = 900;
                    return;
                }
                return value;
            }
        )JS"_str,
        "test/update_without_return"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("300 200 0"));
    ASSERT_NE(script, nullptr);

    rt.TickAll();
    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_Vec3());
    EXPECT_DOUBLE_EQ(script->last_value().as_Vec3().value.x, 300.0);
}

TEST(ScriptValueCoercion, ValueKeptFromInitStaysAsItWas) {
    auto root = Arc<owe::SceneNode>::make();

    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            let kept;
            export function init(value) { kept = value; return value; }
            export function update(value) {
                value.x = 900;
                return kept;
            }
        )JS"_str,
        "test/value_kept_from_init"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("300 200 0"));
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();
    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_Vec3());
    EXPECT_DOUBLE_EQ(script->last_value().as_Vec3().value.x, 300.0);
}

TEST(ScriptValueCoercion, InitReturnSetsTheValue) {
    auto root = Arc<owe::SceneNode>::make();

    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            export function init(value) { return new Vec3(900, value.y, value.z); }
            export function update(value) { return value; }
        )JS"_str,
        "test/init_return"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("300 200 0"));
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_Vec3());
    EXPECT_DOUBLE_EQ(script->last_value().as_Vec3().value.x, 900.0);
    EXPECT_DOUBLE_EQ(script->last_value().as_Vec3().value.y, 200.0);
}

TEST(ScriptValueCoercion, ParsesDecimalPrefixesWithoutCStringCopies) {
    struct Case {
        ref<str>  text;
        Vec4Value expected;
    };
    const Case cases[] = {
        { " \t\r\n\v\f+.5 -2e1 3. 4E-1"_str, { .x = .5, .y = -20, .z = 3, .w = .4 } },
        { "1-2+.3.4"_str, { .x = 1, .y = -2, .z = .3, .w = .4 } },
        { "1 2oops 3"_str, { .x = 1, .y = 2, .z = 1, .w = 1 } },
        { "1 2e+ 3"_str, { .x = 1, .y = 2, .z = 1, .w = 1 } },
        { "1,2 3"_str, { .x = 1, .y = 1, .z = 1, .w = 1 } },
        { "1\0 2"_str, { .x = 1, .y = 1, .z = 1, .w = 1 } },
        { "1 2e9999 3"_str, { .x = 1, .y = 1, .z = 1, .w = 1 } },
        { "1 2e-9999 3"_str, { .x = 1, .y = 0, .z = 3, .w = 1 } },
        { "0x1p2 3"_str, {} },
        { "garbage"_str, {} },
        { ""_str, {} },
    };
    for (const auto& test : cases) {
        JsRuntime rt;
        auto*     script = rt.MakeFieldScript("export function update(value) { return value; }"_str,
                                              "test/decimal_prefix"_str,
                                              FieldKind::Vec4,
                                              owe::MakeObject(),
                                              owe::Json::String(String::make(test.text)));
        ASSERT_NE(script, nullptr);
        rt.TickAll();
        ASSERT_TRUE(script->last_value().is_Vec4());
        const auto& value = script->last_value().as_Vec4().value;
        EXPECT_DOUBLE_EQ(value.x, test.expected.x);
        EXPECT_DOUBLE_EQ(value.y, test.expected.y);
        EXPECT_DOUBLE_EQ(value.z, test.expected.z);
        EXPECT_DOUBLE_EQ(value.w, test.expected.w);
    }
}

TEST(ScriptValueCoercion, PreservesPartialVectorAndColorShapes) {
    JsRuntime  rt;
    const auto source = "export function update(value) { return value; }"_str;
    auto*      vec2   = rt.MakeFieldScript(
        source, "test/prefix_vec2"_str, FieldKind::Vec2, owe::MakeObject(), owe::IntoJson("2bad"));
    auto* vec3 = rt.MakeFieldScript(
        source, "test/prefix_vec3"_str, FieldKind::Vec3, owe::MakeObject(), owe::IntoJson("2bad"));
    auto* color = rt.MakeFieldScript(source,
                                     "test/prefix_color"_str,
                                     FieldKind::Color,
                                     owe::MakeObject(),
                                     owe::IntoJson(".1 .2 .3bad .4"));
    ASSERT_NE(vec2, nullptr);
    ASSERT_NE(vec3, nullptr);
    ASSERT_NE(color, nullptr);
    rt.TickAll();
    ASSERT_TRUE(vec2->last_value().is_Vec2());
    EXPECT_DOUBLE_EQ(vec2->last_value().as_Vec2().value.x, 2);
    EXPECT_DOUBLE_EQ(vec2->last_value().as_Vec2().value.y, 0);
    ASSERT_TRUE(vec3->last_value().is_Vec3());
    EXPECT_DOUBLE_EQ(vec3->last_value().as_Vec3().value.x, 2);
    EXPECT_DOUBLE_EQ(vec3->last_value().as_Vec3().value.y, 2);
    EXPECT_DOUBLE_EQ(vec3->last_value().as_Vec3().value.z, 2);
    ASSERT_TRUE(color->last_value().is_Color());
    EXPECT_DOUBLE_EQ(color->last_value().as_Color().value.r, .1);
    EXPECT_DOUBLE_EQ(color->last_value().as_Color().value.g, .2);
    EXPECT_DOUBLE_EQ(color->last_value().as_Color().value.b, .3);
}

TEST(ScriptValueCoercion, AcceptsNativeNonFiniteSpellings) {
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(export function update(value) {
            return new Vec4(value.x === Infinity ? 1 : 0,
                            value.y === -Infinity ? 1 : 0,
                            Number.isNaN(value.z) ? 1 : 0, value.w);
        })JS"_str,
        "test/nonfinite_prefix"_str,
        FieldKind::Vec4,
        owe::MakeObject(),
        owe::IntoJson("+inf -infinity NaN 4"));
    ASSERT_NE(script, nullptr);
    rt.TickAll();
    ASSERT_TRUE(script->last_value().is_Vec4());
    const auto& value = script->last_value().as_Vec4().value;
    EXPECT_DOUBLE_EQ(value.x, 1);
    EXPECT_DOUBLE_EQ(value.y, 1);
    EXPECT_DOUBLE_EQ(value.z, 1);
    EXPECT_DOUBLE_EQ(value.w, 4);
}

TEST(ScriptTimer, SetTimeoutFiresAfterDelay) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/timer_fires",
                         R"JS(
        let fired = 0;
        setTimeout(() => { fired++; }, 100);
        export function update() { return fired; }
    )JS");
    ASSERT_NE(fs, nullptr);

    Tick(rt, 0.05);
    ASSERT_TRUE(fs->last_value().is_Scalar());
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);

    Tick(rt, 0.15);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);

    Tick(rt, 0.30);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptTimer, SetIntervalRepeats) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/interval_repeats",
                         R"JS(
        let n = 0;
        setInterval(() => { n++; }, 100);
        export function update() { return n; }
    )JS");
    ASSERT_NE(fs, nullptr);

    Tick(rt, 0.25);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 2.0);

    Tick(rt, 0.55);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 5.0);
}

TEST(ScriptTimer, ClearTimeoutCancels) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/clear_cancels",
                         R"JS(
        let n = 0;
        let h = setTimeout(() => { n++; }, 100);
        clearTimeout(h);
        export function update() { return n; }
    )JS");
    ASSERT_NE(fs, nullptr);

    Tick(rt, 0.50);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);
}

TEST(ScriptTimer, HandleSelfCallCancels) {
    // Corpus also calls the return value as a function to cancel (e.g.
    // `if (stopTimeout) stopTimeout()`). Both shapes must work.
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/handle_self_call",
                         R"JS(
        let n = 0;
        let h = setTimeout(() => { n++; }, 100);
        h();  // cancel by invoking handle
        export function update() { return n; }
    )JS");
    ASSERT_NE(fs, nullptr);

    Tick(rt, 0.50);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);
}

TEST(ScriptCompat, RegExpLegacyCapturesSurviveTimerCallbacks) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/regexp_legacy_captures",
                         R"JS(
        let n = 0;
        setInterval(() => {
            if (/(H+)/.test('HH:mm')) n = RegExp.$1.length;
        }, 100);
        export function update() { return n; }
    )JS");
    ASSERT_NE(fs, nullptr);

    Tick(rt, 0.15);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 2.0);
}

TEST(ScriptAudio, RegisterAudioBuffersUsesRequestedResolution) {
    JsRuntime   rt;
    FrameInputs fi {};
    for (std::size_t i = 0; i < 16; ++i) {
        fi.audio.bands16.left.data()[i]    = static_cast<float>(i);
        fi.audio.bands16.right.data()[i]   = static_cast<float>(200 + i);
        fi.audio.bands16.average.data()[i] = static_cast<float>(100 + i);
    }
    rt.SetFrameInputs(fi);

    auto* fs = MakeProbe(rt,
                         "test/audio_buffers_resample",
                         R"JS(
        let audio = engine.registerAudioBuffers(16);
        export function update() {
            return audio.left.length * 100000000
                + audio.right.length * 1000000
                + audio.average[15] * 10000
                + audio.left[15] * 100
                + audio.right[15];
        }
    )JS");
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(fs),
                     16.0 * 100000000.0 + 16.0 * 1000000.0 + 115.0 * 10000.0 + 15.0 * 100.0 +
                         215.0);

    for (std::size_t i = 0; i < 16; ++i) {
        fi.audio.bands16.left.data()[i]    = static_cast<float>(100 + i);
        fi.audio.bands16.right.data()[i]   = static_cast<float>(300 + i);
        fi.audio.bands16.average.data()[i] = static_cast<float>(200 + i);
    }
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(fs),
                     16.0 * 100000000.0 + 16.0 * 1000000.0 + 215.0 * 10000.0 + 115.0 * 100.0 +
                         315.0);
}

TEST(ScriptAudio, RegisterAudioBuffersAcceptsResolution64Constant) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);

    auto* fs = MakeProbe(rt,
                         "test/audio_buffers_resolution_64_constant",
                         R"JS(
        const audio = engine.registerAudioBuffers(engine.AUDIO_RESOLUTION_64);
        export function update() { return audio.average.length; }
    )JS");
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(fs), 64.0);
}

TEST(ScriptAudio, RegisterAudioBuffersKeepsMixedResolutionsIndependent) {
    FrameInputs fi {};
    for (std::size_t i = 0; i < 64; ++i) {
        fi.audio.bands64.average.data()[i] = static_cast<float>(100 + i);
    }
    for (std::size_t i = 0; i < 16; ++i) {
        fi.audio.bands16.average.data()[i] = static_cast<float>(100 + i * 4 + 3);
    }

    {
        JsRuntime rt;
        rt.SetFrameInputs(fi);
        auto* low  = MakeProbe(rt,
                               "test/audio_buffers_mixed_low_first",
                               R"JS(
            const audio = engine.registerAudioBuffers(16);
            export function update() { return audio.average.length * 1000 + audio.average[15]; }
        )JS");
        auto* full = MakeProbe(rt,
                               "test/audio_buffers_mixed_full_second",
                               R"JS(
            const audio = engine.registerAudioBuffers(64);
            export function update() { return audio.average.length * 1000 + audio.average[63]; }
        )JS");
        ASSERT_NE(low, nullptr);
        ASSERT_NE(full, nullptr);

        rt.TickAll();
        EXPECT_DOUBLE_EQ(LastScalar(low), 16163.0);
        EXPECT_DOUBLE_EQ(LastScalar(full), 64163.0);

        for (std::size_t i = 0; i < 64; ++i) {
            fi.audio.bands64.average.data()[i] = static_cast<float>(200 + i);
        }
        for (std::size_t i = 0; i < 16; ++i) {
            fi.audio.bands16.average.data()[i] = static_cast<float>(200 + i * 4 + 3);
        }
        rt.SetFrameInputs(fi);
        rt.TickAll();
        EXPECT_DOUBLE_EQ(LastScalar(low), 16263.0);
        EXPECT_DOUBLE_EQ(LastScalar(full), 64263.0);
    }

    {
        JsRuntime rt;
        rt.SetFrameInputs(fi);
        auto* full = MakeProbe(rt,
                               "test/audio_buffers_mixed_full_first",
                               R"JS(
            const audio = engine.registerAudioBuffers(64);
            export function update() { return audio.average.length; }
        )JS");
        auto* low  = MakeProbe(rt,
                               "test/audio_buffers_mixed_low_second",
                               R"JS(
            const audio = engine.registerAudioBuffers(16);
            export function update() { return audio.average.length; }
        )JS");
        ASSERT_NE(full, nullptr);
        ASSERT_NE(low, nullptr);

        rt.TickAll();
        EXPECT_DOUBLE_EQ(LastScalar(full), 64.0);
        EXPECT_DOUBLE_EQ(LastScalar(low), 16.0);
    }
}

TEST(ScriptAudio, RegisterAudioBuffersHoldsOneRuntimeDemandLease) {
    auto              demand = rstd::sync::Arc<owe::AudioResponseDemand>::make();
    std::vector<bool> changes;
    demand->SetCallback([&changes](bool active) {
        changes.push_back(active);
    });
    {
        JsRuntime rt;
        rt.SetAudioResponseDemand(rstd::Some(demand.clone()));
        auto* fs = MakeProbe(rt,
                             "test/audio_demand",
                             R"JS(
            engine.registerAudioBuffers(64);
            engine.registerAudioBuffers(32);
            export function update() { return 1; }
        )JS");
        ASSERT_NE(fs, nullptr);
        EXPECT_TRUE(demand->Active());
    }
    EXPECT_FALSE(demand->Active());
    EXPECT_EQ(changes, (std::vector<bool> { false, true, false }));
}

// ---------------------------------------------------------------------------
// SceneNode wrapper surface

TEST(ScriptNodeSize, ParserSetSizeFlowsToScript) {
    owe::SceneNode node;
    node.SetSize({ 320.0f, 240.0f });

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() { return thisLayer.size.x + thisLayer.size.y * 1000; }
        )JS"_str,
        "test/node_size_real"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 320.0 + 240.0 * 1000);
}

TEST(ScriptNodeParent, CursorCallbackParentChainTerminatesAtUnparentedNode) {
    auto root  = Arc<owe::SceneNode>::make();
    auto child = Arc<owe::SceneNode>::make();
    root->AppendChild(child.clone());
    child->SetTranslate({ 500.0f, 500.0f, 0.0f });
    child->SetSize({ 200.0f, 200.0f });

    JsRuntime   rt;
    FrameInputs fi {};
    fi.canvas_w               = 1920.0f;
    fi.canvas_h               = 1080.0f;
    fi.cursor_in_window       = true;
    fi.cursor_x               = 500.0f / fi.canvas_w;
    fi.cursor_y               = 1.0f - 500.0f / fi.canvas_h;
    fi.mouse_buttons_released = 1u << 0;
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let result = 0;
            export function cursorUp() {
                let layer = thisLayer;
                let depth = 0;
                while (typeof layer !== 'undefined' && layer != null && depth < 8) {
                    depth++;
                    layer = layer.getParent();
                }
                result = typeof layer === 'undefined' ? depth : -depth;
            }
            export function update() { return result; }
        )JS"_str,
        "test/parent_chain_terminates"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        child.as_ptr());
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 2.0);
}

TEST(ScriptNodeParent, DefaultLayerParentIsUndefined) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                return typeof thisLayer.getParent() === 'undefined' ? 1 : 0;
            }
        )JS"_str,
        "test/default_layer_parent"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

// As measured in Wallpaper Engine (script-set-parent): setParent takes a layer, a name or the
// layer's index in the scene; adjustTransforms keeps the layer where it was; the layers keep their
// draw order.
TEST(ScriptLayerParent, SetParentKeepsDrawOrder) {
    owe::Scene scene;
    auto       add = [&](ref<str> name, Eigen::Vector3f origin) {
        auto node = Arc<owe::SceneNode>::make(
            origin, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), name);
        scene.RootMut()->AppendChild(node.clone());
        return node;
    };
    auto kept   = add("kept"_str, { 1150.0f, 700.0f, 0.0f });
    auto moved  = add("moved"_str, { 100.0f, 300.0f, 0.0f });
    auto number = add("by index"_str, { -300.0f, -300.0f, 0.0f });
    auto parent = add("parent"_str, { 1200.0f, 700.0f, 0.0f });
    auto other  = add("other"_str, { 300.0f, 900.0f, 0.0f });

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetScene(&scene);
    rt.SetFrameInputs(fi);
    // the scene's layers, as the scene parser registers them
    for (const auto& layer : scene.RootMut()->GetChildren())
        rt.RegisterInitialLayerConfig(layer.as_ptr(), owe::MakeObject());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const kept = thisScene.getLayer('kept');
                const moved = thisScene.getLayer('moved');
                const number = thisScene.getLayer('by index');
                kept.setParent('parent', true);
                moved.setParent(thisScene.getLayer('parent'), false);
                number.setParent(4);
                const f = (l) => [l.origin.x, l.origin.y, l.getParent().name].join(',');
                const read = [f(kept), f(moved), f(number), thisScene.getLayerIndex('kept')].join(' ');
                return read === '-50,0,parent 100,300,parent -300,-300,other 0' ? 1 : 0;
            }
        )JS"_str,
        "test/set_parent"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        kept.as_ptr());
    ASSERT_NE(fs, nullptr);
    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
    kept->UpdateTrans();
    moved->UpdateTrans();
    EXPECT_NEAR(kept->ModelTrans()(0, 3), 1150.0, 1e-3);
    EXPECT_NEAR(moved->ModelTrans()(0, 3), 1300.0, 1e-3);
    EXPECT_NEAR(moved->ModelTrans()(1, 3), 1000.0, 1e-3);
    // drawn in the scene's order still, under the parent
    const auto& layers = scene.RootMut()->GetChildren();
    ASSERT_EQ(layers.len(), usize(5));
    EXPECT_EQ(layers[usize(0)].as_ptr(), kept.as_ptr());
    EXPECT_EQ(layers[usize(3)].as_ptr(), parent.as_ptr());
    EXPECT_EQ(number->Parent(), other.as_ptr());
}

// As measured in Wallpaper Engine (script-set-parent): lookAt turns the layer's +z towards the
// target (up (0, 1, 0) unless given), lookAtYaw turns it about the up axis only; the angles are the
// layer's own, relative to its parent.
TEST(ScriptLayerLookAt, TurnsForwardTowardsTheTarget) {
    owe::Scene scene;
    auto       add =
        [&](owe::SceneNode& owner, ref<str> name, Eigen::Vector3f origin, Eigen::Vector3f angles) {
            auto node = Arc<owe::SceneNode>::make(origin, Eigen::Vector3f::Ones(), angles, name);
            owner.AppendChild(node.clone());
            return node;
        };
    auto& root = *scene.RootMut();
    auto  look = add(root, "look"_str, { 300.0f, 900.0f, 0.0f }, Eigen::Vector3f::Zero());
    (void)add(root, "look up"_str, { 300.0f, 540.0f, 0.0f }, Eigen::Vector3f::Zero());
    (void)add(root, "yaw"_str, { 300.0f, 420.0f, 0.0f }, Eigen::Vector3f::Zero());
    auto turned = add(root, "turned"_str, Eigen::Vector3f::Zero(), { 0.0f, 1.5707964f, 0.0f });
    (void)add(*turned, "child"_str, Eigen::Vector3f::Zero(), Eigen::Vector3f::Zero());

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetScene(&scene);
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const turn = (name, call) => {
                    const layer = thisScene.getLayer(name);
                    call(layer);
                    return [layer.angles.x, layer.angles.y, layer.angles.z].map(Math.round).join(',');
                };
                const read = [
                    turn('look', (l) => l.lookAt(new Vec3(800, 900, 0))),
                    turn('look up', (l) => l.lookAt(new Vec3(800, 540, 0), new Vec3(0, 0, 1))),
                    turn('yaw', (l) => l.lookAtYaw(new Vec3(800, 420, 500))),
                    turn('child', (l) => l.lookAt(new Vec3(500, 0, 0))),
                ].join(' ');
                return read === '0,90,0 90,0,90 0,45,0 0,0,0' ? 1 : 0;
            }
        )JS"_str,
        "test/look_at"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        look.as_ptr());
    ASSERT_NE(fs, nullptr);
    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptBonePhysics, ImpulsesAndResetsReachTheLayersBones) {
    owe::SceneNode          node;
    JsRuntime               rt;
    Vec<BonePhysicsRequest> requests;
    rt.SetBoneResolvers(
        JsRuntime::BoneIndexResolver::make([](owe::SceneNode*, ref<str> name) -> uint32_t {
            return name == "hair"_str ? 5 : 0;
        }),
        JsRuntime::BoneCountResolver::make([](owe::SceneNode*) -> uint32_t {
            return 0;
        }),
        JsRuntime::BoneTransformResolver::make(
            [](owe::SceneNode*, uint32_t, double) -> Option<BoneTransformData> {
                return None();
            }),
        JsRuntime::BoneSetTransformResolver::make(
            [](owe::SceneNode*, uint32_t, const BoneTransformData&) {
            }));
    rt.SetBonePhysicsHandler(JsRuntime::BonePhysicsHandler::make(
        [&requests](owe::SceneNode* target, const BonePhysicsRequest& request) {
            EXPECT_NE(target, nullptr);
            requests.push(BonePhysicsRequest(request));
        }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.applyBonePhysicsImpulse('hair', new Vec3(1, 2, 3), new Vec3(0, 0, 10));
            thisLayer.applyBonePhysicsImpulse(new Vec3(4, 0, 0), new Vec3(0, 0, -5));
            thisLayer.applyBonePhysicsImpulse('missing', new Vec3(1, 0, 0), new Vec3());
            thisLayer.resetBonePhysicsSimulation(5);
            thisLayer.resetBonePhysicsSimulation();
            export function update() {}
        )JS"_str,
        "test/bone_physics_requests"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    // a bone that is not there is left out; no bone means every bone with physics
    ASSERT_EQ(requests.len(), usize(4));
    const auto& hair = requests[usize(0)];
    ASSERT_TRUE(hair.bone.is_some());
    EXPECT_EQ(*hair.bone, 5u);
    EXPECT_FALSE(hair.reset);
    EXPECT_FLOAT_EQ(hair.directional[usize(1)], 2.0f);
    EXPECT_FLOAT_EQ(hair.angular[usize(2)], 10.0f);
    const auto& every = requests[usize(1)];
    EXPECT_TRUE(every.bone.is_none());
    EXPECT_FLOAT_EQ(every.directional[usize(0)], 4.0f);
    EXPECT_FLOAT_EQ(every.angular[usize(2)], -5.0f);
    EXPECT_TRUE(requests[usize(2)].reset);
    ASSERT_TRUE(requests[usize(2)].bone.is_some());
    EXPECT_EQ(*requests[usize(2)].bone, 5u);
    EXPECT_TRUE(requests[usize(3)].reset);
    EXPECT_TRUE(requests[usize(3)].bone.is_none());
}

TEST(ScriptBones, IndicesCountFromZero) {
    // Wallpaper Engine numbers a layer's bones from 0 and gives -1 for a name it
    // does not have (the empty name included); the resolvers count from 1, with
    // 0 for none.
    owe::SceneNode node;
    JsRuntime      rt;
    uint32_t       asked = 0;
    rt.SetBoneResolvers(
        JsRuntime::BoneIndexResolver::make([](owe::SceneNode*, ref<str> name) -> uint32_t {
            if (name == "root"_str) return 1;
            if (name == ""_str) return 1;
            return name == "hair"_str ? 5 : 0;
        }),
        JsRuntime::BoneCountResolver::make([](owe::SceneNode*) -> uint32_t {
            return 5;
        }),
        JsRuntime::BoneTransformResolver::make(
            [&asked](owe::SceneNode*, uint32_t index, double) -> Option<BoneTransformData> {
                asked = index;
                BoneTransformData bone;
                bone.m[12] = float(index);
                return Some(bone);
            }),
        JsRuntime::BoneSetTransformResolver::make(
            [](owe::SceneNode*, uint32_t, const BoneTransformData&) {
            }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            const results = [
                thisLayer.getBoneIndex('root'),
                thisLayer.getBoneIndex('hair'),
                thisLayer.getBoneIndex('missing'),
                thisLayer.getBoneIndex(''),
                thisLayer.getBoneTransform(0).translation().x,
            ];
            export function update() { return results.join(' ') === '0 4 -1 -1 1' ? 1 : 0; }
        )JS"_str,
        "test/bone_indices"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
    EXPECT_EQ(asked, 1u);
}

TEST(ScriptBones, CountAndParents) {
    // Measured in Wallpaper Engine: the count of a puppet's bones, and a bone's
    // parent numbered from 0, -1 for a root, a missing name or an index past the
    // last bone.
    owe::SceneNode node;
    JsRuntime      rt;
    rt.SetBoneResolvers(
        JsRuntime::BoneIndexResolver::make([](owe::SceneNode*, ref<str> name) -> uint32_t {
            return name == "hair"_str ? 3 : 0;
        }),
        JsRuntime::BoneCountResolver::make([](owe::SceneNode*) -> uint32_t {
            return 3;
        }),
        JsRuntime::BoneTransformResolver::make(
            [](owe::SceneNode*, uint32_t, double) -> Option<BoneTransformData> {
                return None();
            }),
        JsRuntime::BoneSetTransformResolver::make(
            [](owe::SceneNode*, uint32_t, const BoneTransformData&) {
            }));
    // three bones: a root, its child, and that child's child (1-based, 0 for none)
    rt.SetBoneParentsResolver(
        JsRuntime::BoneParentsResolver::make([](owe::SceneNode*) -> Vec<uint32_t> {
            Vec<uint32_t> parents;
            for (uint32_t parent : { 0u, 1u, 2u }) parents.push(uint32_t(parent));
            return parents;
        }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            const results = [
                thisLayer.getBoneCount(),
                thisLayer.getBoneParentIndex(0),
                thisLayer.getBoneParentIndex(2),
                thisLayer.getBoneParentIndex('hair'),
                thisLayer.getBoneParentIndex('missing'),
                thisLayer.getBoneParentIndex(3),
            ];
            export function update() { return results.join(' ') === '3 -1 1 1 -1 -1' ? 1 : 0; }
        )JS"_str,
        "test/bone_count_parents"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptBones, LocalOriginAndAngles) {
    // A bone's origin and angles (radians) relative to its parent, by name or index; setting one
    // keeps the other.
    owe::SceneNode node;
    JsRuntime      rt;
    rt.SetBoneResolvers(
        JsRuntime::BoneIndexResolver::make([](owe::SceneNode*, ref<str> name) -> uint32_t {
            return name == "hand"_str ? 2 : 0;
        }),
        JsRuntime::BoneCountResolver::make([](owe::SceneNode*) -> uint32_t {
            return 0;
        }),
        JsRuntime::BoneTransformResolver::make(
            [](owe::SceneNode*, uint32_t, double) -> Option<BoneTransformData> {
                return None();
            }),
        JsRuntime::BoneSetTransformResolver::make(
            [](owe::SceneNode*, uint32_t, const BoneTransformData&) {
            }));
    BoneLocalPose pose { .origin = { 1.0f, 2.0f, 3.0f }, .angles = { 0.0f, 0.0f, 0.5f } };
    uint32_t      asked = 0, set = 0;
    rt.SetBoneLocalResolvers(
        JsRuntime::BoneLocalGetter::make(
            [&](owe::SceneNode*, uint32_t index, double) -> Option<BoneLocalPose> {
                asked = index;
                if (index != 2) return None();
                return Some(pose);
            }),
        JsRuntime::BoneLocalSetter::make(
            [&](owe::SceneNode*, uint32_t index, BoneLocalPose value, double) {
                set  = index;
                pose = value;
            }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const origin = thisLayer.getLocalBoneOrigin('hand');
                const angles = thisLayer.getLocalBoneAngles(1);
                thisLayer.setLocalBoneAngles('hand', new Vec3(0, 0, 1.5));
                thisLayer.setLocalBoneOrigin(1, new Vec3(4, 5, 6));
                const missing = thisLayer.getLocalBoneOrigin('missing');
                const read = [origin.x, origin.y, origin.z, angles.z, missing.x].join(' ');
                return read === '1 2 3 0.5 0' ? 1 : 0;
            }
        )JS"_str,
        "test/bone_local"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
    EXPECT_EQ(set, 2u);
    EXPECT_FLOAT_EQ(pose.origin.x, 4.0f);
    EXPECT_FLOAT_EQ(pose.origin.z, 6.0f);
    EXPECT_FLOAT_EQ(pose.angles.z, 1.5f);
}

TEST(ScriptAttachments, IndexOriginAndAnglesInTheScene) {
    // Measured in Wallpaper Engine with an attachment ("Head") of a model layer:
    // attachments are numbered from 0, -1 for a name the layer does not have;
    // the origin is the attachment's place in the scene and the angles its turn
    // in the scene, in degrees (here the layer's 58.3 about z on the head's -15.24
    // about x).
    owe::SceneNode node;
    JsRuntime      rt;
    rt.SetAttachmentResolvers(
        JsRuntime::AttachmentIndexResolver::make(
            [](owe::SceneNode*, ref<str> name) -> Option<uint32_t> {
                if (name == "Head"_str) return Some(uint32_t(0));
                return None();
            }),
        JsRuntime::AttachmentTransformResolver::make(
            [](owe::SceneNode*, uint32_t index, double) -> Option<AttachmentTransform> {
                if (index != 0) return None();
                const Eigen::Matrix3f rotation =
                    (Eigen::AngleAxisf(58.3f * 3.14159265f / 180.0f, Eigen::Vector3f::UnitZ()) *
                     Eigen::AngleAxisf(-15.24f * 3.14159265f / 180.0f, Eigen::Vector3f::UnitX()))
                        .toRotationMatrix();
                AttachmentTransform transform { .origin = { 960.0f, 415.0f, 0.0f } };
                for (usize i {}; i < usize(9); ++i) {
                    transform.rotation[i] = rotation.data()[i.to_primitive()];
                }
                return Some(rstd::move(transform));
            }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            const near = (a, b) => Math.abs(a - b) < 0.01;
            const origin = thisLayer.getAttachmentOrigin('Head');
            const angles = thisLayer.getAttachmentAngles(0);
            const checks = [
                thisLayer.getAttachmentIndex('Head') === 0,
                thisLayer.getAttachmentIndex('missing') === -1,
                near(origin.x, 960) && near(origin.y, 415) && near(origin.z, 0),
                near(angles.x, -15.24) && near(angles.y, 0) && near(angles.z, 58.3),
                thisLayer.getAttachmentOrigin(0).x === origin.x,
            ];
            export function update() { return checks.every((ok) => ok) ? 1 : 0; }
        )JS"_str,
        "test/attachments"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
}

// Wallpaper Engine's getTransformMatrix, getBoneTransform, getLocalBoneTransform and
// getAttachmentMatrix give Mat4s (column-major, the translation in m[12..14]), and
// setBoneTransform and setLocalBoneTransform take them.
TEST(ScriptBones, MatricesAreMat4s) {
    owe::SceneNode node;
    node.SetTranslate({ 5.0f, 0.0f, 0.0f });
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    uint32_t          world_bone = 0;
    BoneTransformData set_world;
    rt.SetBoneResolvers(
        JsRuntime::BoneIndexResolver::make([](owe::SceneNode*, ref<str> name) -> uint32_t {
            return name == "hand"_str ? 2 : 0;
        }),
        JsRuntime::BoneCountResolver::make([](owe::SceneNode*) -> uint32_t {
            return 2;
        }),
        // the bone in the scene (upstream's getBoneTransform)
        JsRuntime::BoneTransformResolver::make(
            [](owe::SceneNode*, uint32_t bone, double) -> Option<BoneTransformData> {
                if (bone != 2) return None();
                BoneTransformData world;
                world.m[12] = 10.0f;
                world.m[13] = 20.0f;
                world.m[14] = 30.0f;
                return Some(world);
            }),
        JsRuntime::BoneSetTransformResolver::make(
            [&](owe::SceneNode*, uint32_t bone, const BoneTransformData& matrix) {
                world_bone = bone;
                set_world  = matrix;
            }));
    auto translated = [](float x, float y, float z) {
        JsRuntime::BoneMatrix matrix {};
        for (usize i {}; i < usize(4); ++i) matrix[i * usize(5)] = 1.0f;
        matrix[usize(12)] = x;
        matrix[usize(13)] = y;
        matrix[usize(14)] = z;
        return matrix;
    };
    const auto            local      = translated(1.0f, 2.0f, 3.0f);
    uint32_t              local_bone = 0;
    JsRuntime::BoneMatrix set_local {};
    rt.SetBoneMatrixResolvers(
        JsRuntime::BoneMatrixGetter::make(
            [&](owe::SceneNode*, uint32_t, double) -> Option<JsRuntime::BoneMatrix> {
                return None();
            }),
        JsRuntime::BoneMatrixGetter::make(
            [&](owe::SceneNode*, uint32_t bone, double) -> Option<JsRuntime::BoneMatrix> {
                if (bone != 2) return None();
                return Some(JsRuntime::BoneMatrix(local));
            }),
        JsRuntime::BoneMatrixSetter::make(
            [&](owe::SceneNode*, uint32_t, JsRuntime::BoneMatrix, double) {
            }),
        JsRuntime::BoneMatrixSetter::make(
            [&](owe::SceneNode*, uint32_t bone, JsRuntime::BoneMatrix matrix, double) {
                local_bone = bone;
                set_local  = matrix;
            }));
    rt.SetAttachmentResolvers(
        JsRuntime::AttachmentIndexResolver::make(
            [](owe::SceneNode*, ref<str> name) -> Option<uint32_t> {
                if (name != "Head"_str) return None();
                return Some(uint32_t(0));
            }),
        JsRuntime::AttachmentTransformResolver::make(
            [](owe::SceneNode*, uint32_t, double) -> Option<AttachmentTransform> {
                return Some(AttachmentTransform { .origin = { 7.0f, 8.0f, 9.0f } });
            }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const world = thisLayer.getBoneTransform('hand');
                const local = thisLayer.getLocalBoneTransform(1);
                const layer = thisLayer.getTransformMatrix();
                const head = thisLayer.getAttachmentMatrix('Head');
                thisLayer.setBoneTransform('hand', Mat4.fromTranslation(new Vec3(4, 5, 6)));
                thisLayer.setLocalBoneTransform(1, Mat4.fromTranslation(new Vec3(-1, 0, 0)));
                const checks = [
                    world instanceof Mat4, local instanceof Mat4, layer instanceof Mat4,
                    head instanceof Mat4, world.translation().x === 10, local.m[13] === 2,
                    layer.m[12] === 5, head.translation().z === 9,
                ];
                return checks.every((ok) => ok) ? 1 : 0;
            }
        )JS"_str,
        "test/bone_matrices"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
    EXPECT_EQ(world_bone, 2u);
    EXPECT_FLOAT_EQ(set_world.m[12], 4.0f);
    EXPECT_FLOAT_EQ(set_world.m[14], 6.0f);
    EXPECT_EQ(local_bone, 2u);
    EXPECT_FLOAT_EQ(set_local[usize(12)], -1.0f);
}

TEST(ScriptBones, LocalBonesReadZeroAndTakeNothingInInit) {
    // In a script's init Wallpaper Engine's bones read zero and setting them does nothing
    // (puppet-bone-init); update sees them.
    owe::SceneNode node;
    JsRuntime      rt;
    rt.SetBoneResolvers(
        JsRuntime::BoneIndexResolver::make([](owe::SceneNode*, ref<str>) -> uint32_t {
            return 1;
        }),
        JsRuntime::BoneCountResolver::make([](owe::SceneNode*) -> uint32_t {
            return 0;
        }),
        JsRuntime::BoneTransformResolver::make(
            [](owe::SceneNode*, uint32_t, double) -> Option<BoneTransformData> {
                return None();
            }),
        JsRuntime::BoneSetTransformResolver::make(
            [](owe::SceneNode*, uint32_t, const BoneTransformData&) {
            }));
    BoneLocalPose pose { .origin = { 1.0f, 2.0f, 3.0f }, .angles = { 0.0f, 0.0f, 0.3f } };
    int           sets = 0;
    rt.SetBoneLocalResolvers(JsRuntime::BoneLocalGetter::make(
                                 [&](owe::SceneNode*, uint32_t, double) -> Option<BoneLocalPose> {
                                     return Some(pose);
                                 }),
                             JsRuntime::BoneLocalSetter::make(
                                 [&](owe::SceneNode*, uint32_t, BoneLocalPose value, double) {
                                     ++sets;
                                     pose = value;
                                 }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let atInit = 'unset';
            export function init(value) {
                const angles = thisLayer.getLocalBoneAngles('mid');
                const origin = thisLayer.getLocalBoneOrigin(1);
                atInit = [angles.z, origin.x, origin.y, origin.z].join(' ');
                thisLayer.setLocalBoneAngles('mid', new Vec3(0, 0, 1.5));
                return value;
            }
            export function update() {
                const now = thisLayer.getLocalBoneAngles('mid').z;
                return atInit === '0 0 0 0' && Math.abs(now - 0.3) < 1e-6 ? 1 : 0;
            }
        )JS"_str,
        "test/bone_init"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.SetSceneRoot(&node);
    rt.TickAll();

    EXPECT_EQ(LastScalar(fs), 1.0);
    EXPECT_EQ(sets, 0);
    EXPECT_FLOAT_EQ(pose.angles.z, 0.3f);
}

TEST(ScriptNodeSoftMutation, VisibleAndAlphaWrites) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            // Toggle alpha and visibility from script.
            thisLayer.alpha = 0.25;
            thisLayer.visible = false;
            export function update() {}
        )JS"_str,
        "test/visible_alpha_writes"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_TRUE(node.IsAlphaOverridden());
    EXPECT_EQ(node.UserAlpha(), 0.25f);
    EXPECT_FALSE(node.Visible());
    EXPECT_EQ(node.EffectiveAlpha(), 0.0f); // hidden wins
}

TEST(ScriptNodeSoftMutation, VisibleWritesUseSceneVisibilityOwner) {
    owe::Scene scene;
    auto       node = Arc<owe::SceneNode>::make();
    node->ID()      = rstd::i32(17);
    scene.RegisterNode(*node, Some(owe::WallpaperLayerId { .value = rstd::i32(17) }));
    scene.RootMut()->AppendChild(node.clone());

    JsRuntime rt;
    rt.SetScene(&scene);
    auto* script = rt.MakeFieldScript(
        R"JS(
            export function init() { thisLayer.visible = false; }
            export function update() { return thisLayer.visible ? 1 : 0; }
        )JS"_str,
        "test/scene_owned_visibility"_str,
        FieldKind::Bool,
        owe::MakeObject(),
        owe::IntoJson(true),
        node.as_ptr());
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.TickAll();

    EXPECT_FALSE(node->Visible());
    EXPECT_TRUE(scene.IsLayerVisibilityElidable(owe::WallpaperLayerId { .value = rstd::i32(17) }));
    EXPECT_TRUE(scene.ConsumeRenderGraphDirty());
}

TEST(ScriptNodeSoftMutation, VisibleTrueRestoresUserAlpha) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.alpha = 0.4;
            thisLayer.visible = false;
            thisLayer.visible = true;
            export function update() {}
        )JS"_str,
        "test/visible_restore"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_TRUE(node.Visible());
    EXPECT_FLOAT_EQ(node.EffectiveAlpha(), 0.4f);
}

TEST(ScriptNodeSoftMutation, PerspectiveWritesNodeFlag) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.perspective = true;
            export function update() { return thisLayer.perspective ? 1 : 0; }
        )JS"_str,
        "test/perspective_write"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_TRUE(node.Perspective());
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptNodeSoftMutation, ImageAlignmentDispatchesRegisteredSetter) {
    owe::SceneNode  node;
    JsRuntime       rt;
    String          alignment;
    owe::SceneNode* target { nullptr };
    rt.RegisterImageAlignmentSetter(
        &node,
        "center"_str,
        JsRuntime::ImageAlignmentSetter::make([&](owe::SceneNode* node, ref<str> value) {
            target    = node;
            alignment = String::make(value);
        }));

    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.alignment = 'bottom';
            export function update() { return thisLayer.alignment === 'bottom' ? 1 : 0; }
        )JS"_str,
        "test/image_alignment_write"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_EQ(alignment.as_str(), "bottom"_str);
    EXPECT_EQ(target, &node);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptNodeSoftMutation, ParallaxDepthDispatchesRegisteredAccessors) {
    owe::SceneNode  node;
    JsRuntime       rt;
    Vec2Value       depth { .x = 1.0, .y = 1.0 };
    owe::SceneNode* target { nullptr };
    rt.SetNodeParallaxDepthAccessors(
        JsRuntime::NodeParallaxDepthGetter::make([&depth](owe::SceneNode*) -> Option<Vec2Value> {
            return Some(depth);
        }),
        JsRuntime::NodeParallaxDepthSetter::make(
            [&depth, &target](owe::SceneNode* node, Vec2Value value) {
                target = node;
                depth  = value;
            }));

    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.parallaxDepth = new Vec2(0.25, 0.75);
            export function update() {
                return thisLayer.parallaxDepth.x + thisLayer.parallaxDepth.y;
            }
        )JS"_str,
        "test/parallax_depth_write"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_EQ(target, &node);
    EXPECT_DOUBLE_EQ(depth.x, 0.25);
    EXPECT_DOUBLE_EQ(depth.y, 0.75);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptNodeSoftMutation, RuntimeLayersKeepIndependentPendingParallaxDepth) {
    auto state  = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto first  = Arc<owe::SceneNode>::make();
    auto writer = Arc<owe::SceneNode>::make();
    auto second = Arc<owe::SceneNode>::make();
    state->RegisterNodeParallaxContract(
        *first, i32(-1), owe::wpscene::ParallaxDepthBinding { { 1.0f, 1.0f }, true });
    state->RegisterNodeParallaxContract(
        *writer, i32(-1), owe::wpscene::ParallaxDepthBinding { { 1.0f, 1.0f }, true });
    state->RegisterNodeParallaxContract(
        *second, i32(-2), owe::wpscene::ParallaxDepthBinding { { 1.0f, 1.0f }, true });
    EXPECT_TRUE(state->SetNodeParallaxDepth(*first, { 0.0f, 0.0f }));

    auto first_depth  = state->NodeParallaxDepth(*first);
    auto writer_depth = state->NodeParallaxDepth(*writer);
    auto second_depth = state->NodeParallaxDepth(*second);
    ASSERT_TRUE(first_depth.is_some());
    ASSERT_TRUE(writer_depth.is_some());
    ASSERT_TRUE(second_depth.is_some());
    EXPECT_FLOAT_EQ((*first_depth)[usize()], 0.0f);
    EXPECT_FLOAT_EQ((*first_depth)[usize(1)], 0.0f);
    EXPECT_FLOAT_EQ((*writer_depth)[usize()], 0.0f);
    EXPECT_FLOAT_EQ((*writer_depth)[usize(1)], 0.0f);
    EXPECT_FLOAT_EQ((*second_depth)[usize()], 1.0f);
    EXPECT_FLOAT_EQ((*second_depth)[usize(1)], 1.0f);

    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1920, 1080, -1.0, 1.0));
    auto cameras           = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    auto first_state       = Arc<owe::UniformNodeState>::make(first.clone(), cameras.clone());
    first_state->object_id = i32(-1);
    state->SetNodeState({ .index = u32(1), .generation = u32(1) }, first_state.clone());
    EXPECT_FLOAT_EQ(first_state->parallax.depth[rstd::usize(0)], 0.0f);
    EXPECT_FLOAT_EQ(first_state->parallax.depth[rstd::usize(1)], 0.0f);
}

// A user property bound to a layer's parallax depth can be a slider: its number, or a string of one number, is both
// components (pack 3462491575 logged "Wrong size of the array" for it; a number gave the pair (n, 0)).
TEST(ScriptNodeSoftMutation, ParallaxDepthPropertyTakesAPairOrASlider) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto node  = Arc<owe::SceneNode>::make();
    const owe::wpscene::ParallaxDepthBinding binding { { 1.0f, 1.0f }, true };
    state->RegisterNodeParallaxContract(*node, i32(7), binding);
    auto depth_after = [&](const char* json) {
        EXPECT_TRUE(state->ApplyObjectParallaxDepth(i32(7), rstd::json::from_str(rstd::cppstd::as_str(json).unwrap()).unwrap()));
        auto depth = state->NodeParallaxDepth(*node);
        EXPECT_TRUE(depth.is_some());
        return depth.is_some() ? std::pair<float, float> { (*depth)[usize()], (*depth)[usize(1)] }
                               : std::pair<float, float> { -1.0f, -1.0f };
    };
    EXPECT_EQ(depth_after("2"), (std::pair<float, float> { 2.0f, 2.0f }));
    EXPECT_EQ(depth_after("\"1.5\""), (std::pair<float, float> { 1.5f, 1.5f }));
    EXPECT_EQ(depth_after("\"0.25 0.75\""), (std::pair<float, float> { 0.25f, 0.75f }));
    EXPECT_EQ(depth_after("{\"user\": \"p\", \"value\": \"3.5\"}"), (std::pair<float, float> { 3.5f, 3.5f }));
}

TEST(ScriptNodeSoftMutation, RemovingUniformStatePreservesOtherLayerOwners) {
    auto state  = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto first  = Arc<owe::SceneNode>::make();
    auto writer = Arc<owe::SceneNode>::make();
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1920, 1080, -1.0, 1.0));
    auto                   cameras = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    const owe::SceneNodeId id { .index = u32(1), .generation = u32(1) };
    const owe::wpscene::ParallaxDepthBinding binding { { 1.0f, 1.0f }, true };
    state->RegisterNodeParallaxContract(*first, i32(-1), binding);
    state->RegisterNodeParallaxContract(*writer, i32(-1), binding);
    auto first_state       = Arc<owe::UniformNodeState>::make(first.clone(), cameras.clone());
    first_state->object_id = i32(-1);
    state->SetNodeState(id, first_state.clone());
    EXPECT_TRUE(state->RemoveNodeState(id));
    EXPECT_FALSE(state->RemoveNodeState(id));
    EXPECT_EQ(state->FindNodeState(first.as_ptr().as_raw_ptr()), nullptr);
    EXPECT_TRUE(state->SetObjectParallaxDepth(i32(-1), { 0.25f, 0.5f }));
    EXPECT_FLOAT_EQ(first_state->parallax.depth[usize()], 1.0f);
    auto writer_depth = state->NodeParallaxDepth(*writer);
    ASSERT_TRUE(writer_depth.is_some());
    EXPECT_FLOAT_EQ((*writer_depth)[usize()], 0.25f);
    state->RemoveNodeParallaxContract(*writer);
    auto replacement = Arc<owe::SceneNode>::make();
    state->RegisterNodeParallaxContract(*replacement, i32(-1), binding);
    auto replacement_depth = state->NodeParallaxDepth(*replacement);
    ASSERT_TRUE(replacement_depth.is_some());
    EXPECT_FLOAT_EQ((*replacement_depth)[usize()], 1.0f);
}

TEST(ScriptNodeSoftMutation, RemovingNodeUniformSourcesPreservesSharedAndRetainedSources) {
    owe::Scene scene;
    auto       first     = Arc<owe::SceneNode>::make();
    auto       second    = Arc<owe::SceneNode>::make();
    const auto first_id  = scene.RegisterNode(*first);
    const auto second_id = scene.RegisterNode(*second);
    auto       source    = scene.Register(
        Box<dyn<vrento::UniformSource>>::make(owe::ColorUniformSource(first.clone())));
    auto retained = scene.RetainUniformSource(source);
    ASSERT_TRUE(retained.is_some());
    ASSERT_TRUE(scene.AttachNode(first_id, source));
    ASSERT_TRUE(scene.AttachNode(second_id, source));
    EXPECT_EQ(scene.RemoveNodeUniformSources(first_id), usize(1));
    EXPECT_TRUE(scene.Resolve(source).is_some());
    EXPECT_EQ(scene.RemoveNodeUniformSources(second_id), usize(1));
    EXPECT_TRUE(scene.Resolve(source).is_none());
    EXPECT_TRUE(retained.is_some());
    EXPECT_EQ(scene.RemoveNodeUniformSources(second_id), usize());
}

TEST(ScriptNodeSoftMutation, ImageAlignmentBindingsAreIndependent) {
    owe::SceneNode  source;
    owe::SceneNode  clone;
    JsRuntime       rt;
    String          alignment;
    owe::SceneNode* target { nullptr };
    rt.RegisterImageAlignmentSetter(
        &source,
        "center"_str,
        JsRuntime::ImageAlignmentSetter::make([&](owe::SceneNode* node, ref<str> value) {
            target    = node;
            alignment = String::make(value);
        }));
    rt.RegisterImageAlignmentSetter(
        &clone,
        "center"_str,
        JsRuntime::ImageAlignmentSetter::make([&](owe::SceneNode* node, ref<str> value) {
            target    = node;
            alignment = String::make(value);
        }));
    auto* source_probe = rt.MakeFieldScript(
        "export function update() { return thisLayer.alignment === 'center' ? 1 : 0; }"_str,
        "test/source_image_alignment"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &source);
    ASSERT_NE(source_probe, nullptr);

    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.alignment = 'bottom';
            export function update() { return thisLayer.alignment === 'bottom' ? 1 : 0; }
        )JS"_str,
        "test/image_alignment_write"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &clone);
    ASSERT_NE(fs, nullptr);

    EXPECT_EQ(target, &clone);
    EXPECT_EQ(alignment.as_str(), "bottom"_str);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
    EXPECT_EQ(LastScalar(source_probe), 1.0);
}

TEST(ScriptNodeSoftMutation, OriginDispatchesRegisteredAccessors) {
    owe::SceneNode node;
    JsRuntime      rt;
    Vec3Value      logical_origin { .x = 10.0, .y = 20.0, .z = 0.0 };
    rt.RegisterNodeOriginAccessors(
        &node,
        JsRuntime::NodeOriginGetter::make([&logical_origin]() {
            return logical_origin;
        }),
        JsRuntime::NodeOriginSetter::make([&node, &logical_origin](Vec3Value origin) {
            logical_origin = origin;
            node.SetTranslate({ static_cast<float>(origin.x + 50.0),
                                static_cast<float>(origin.y),
                                static_cast<float>(origin.z) });
        }));

    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.origin = new Vec3(42, 7, 3);
            export function update() {
                const origin = thisLayer.origin;
                return origin.x * 100 + origin.y * 10 + origin.z;
            }
        )JS"_str,
        "test/node_origin_accessors"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_FLOAT_EQ(node.Translate().x(), 92.0f);
    EXPECT_FLOAT_EQ(node.Translate().y(), 7.0f);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 4273.0);
}

TEST(ScriptNodeActuator, AlphaFieldReturnWritesNodeAlpha) {
    auto node = rstd::sync::Arc<owe::SceneNode>::make();

    ScriptScene ss;
    auto*       fs = ss.runtime().MakeFieldScript(
        R"JS(
            export function update() { return 0.125; }
        )JS"_str,
        "test/alpha_field_return"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(1.0),
        node.as_ptr());
    ASSERT_NE(fs, nullptr);
    ss.AddActuator({ fs, MakeNodeAlphaApply(node.clone()) });

    FrameInputs fi {};
    ss.Tick(fi);

    EXPECT_TRUE(node->IsAlphaOverridden());
    EXPECT_FLOAT_EQ(node->UserAlpha(), 0.125f);
    EXPECT_FLOAT_EQ(node->EffectiveAlpha(), 0.125f);
}

TEST(ScriptNodeActuator, ColorFieldReturnWritesNodeColor) {
    auto node = Arc<owe::SceneNode>::make();

    ScriptScene ss;
    auto*       fs = ss.runtime().MakeFieldScript(
        R"JS(
            export function update() { return new Vec3(0.2, 0.4, 0.6); }
        )JS"_str,
        "test/color_field_return"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("1 1 1"),
        node.as_ptr());
    ASSERT_NE(fs, nullptr);
    ss.AddActuator({ fs, MakeNodeColorApply(node.clone()) });

    FrameInputs fi {};
    ss.Tick(fi);

    EXPECT_FLOAT_EQ(node->Color().x(), 0.2f);
    EXPECT_FLOAT_EQ(node->Color().y(), 0.4f);
    EXPECT_FLOAT_EQ(node->Color().z(), 0.6f);
}

TEST(SceneNodeRuntimeAlpha, AlphaSourceContributesOverride) {
    owe::SceneNode source;
    owe::SceneNode composite;
    composite.SetAlphaSource(&source);

    EXPECT_FALSE(composite.IsAlphaOverridden());
    EXPECT_FLOAT_EQ(composite.EffectiveAlpha(), 1.0f);

    source.SetUserAlpha(0.25f);
    EXPECT_TRUE(composite.IsAlphaOverridden());
    EXPECT_FLOAT_EQ(composite.EffectiveAlpha(), 0.25f);

    composite.SetUserAlpha(0.5f);
    EXPECT_FLOAT_EQ(composite.EffectiveAlpha(), 0.125f);

    source.SetVisible(false);
    EXPECT_FLOAT_EQ(composite.EffectiveAlpha(), 0.0f);
}

TEST(ScriptNodeSoftMutation, BrightnessAndColorWrites) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.brightness = 1.5;
            thisLayer.color = new Vec3(1, 0.5, 0);
            export function update() {}
        )JS"_str,
        "test/brightness_color"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_TRUE(node.IsBrightnessOverridden());
    EXPECT_FLOAT_EQ(node.Brightness(), 1.5f);
    EXPECT_TRUE(node.IsColorOverridden());
    EXPECT_FLOAT_EQ(node.Color().x(), 1.0f);
    EXPECT_FLOAT_EQ(node.Color().y(), 0.5f);
    EXPECT_FLOAT_EQ(node.Color().z(), 0.0f);
}

TEST(ScriptNodeSoftMutation, NoWritesLeaveOverridesUnset) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            // Reads only; baked material values should stand.
            let a = thisLayer.alpha;
            let v = thisLayer.visible;
            export function update() {}
        )JS"_str,
        "test/no_writes"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    EXPECT_FALSE(node.IsAlphaOverridden());
    EXPECT_FALSE(node.IsBrightnessOverridden());
    EXPECT_FALSE(node.IsColorOverridden());
}

// ---------------------------------------------------------------------------
// Cursor event dispatch

namespace
{
FrameInputs MakeFi(float canvas_w = 1920.0f, float canvas_h = 1080.0f) {
    FrameInputs fi {};
    fi.canvas_w = canvas_w;
    fi.canvas_h = canvas_h;
    return fi;
}
} // namespace

TEST(ScriptCursor, EnterLeaveAndMove) {
    // A 200×200 layer centered at (500, 500). Cursor at (500/1920, 500/1080)
    // sits inside; (100/1920, 100/1080) sits outside.
    owe::SceneNode node;
    node.SetTranslate({ 500.0f, 500.0f, 0.0f });
    node.SetSize({ 200.0f, 200.0f });

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let enters = 0, leaves = 0, moves = 0;
            export function cursorEnter() { enters++; }
            export function cursorLeave() { leaves++; }
            export function cursorMove()  { moves++;  }
            export function update() { return enters * 1000000 + leaves * 1000 + moves; }
        )JS"_str,
        "test/cursor_enter_leave_move"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    // Outside: no enter, no move.
    auto fi             = MakeFi();
    fi.cursor_in_window = true;
    fi.cursor_x         = 100.0f / 1920.0f;
    fi.cursor_y         = 100.0f / 1080.0f;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);

    // Move inside: 1 enter + 1 move.
    fi.cursor_x = 500.0f / 1920.0f;
    fi.cursor_y = 500.0f / 1080.0f;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'000'001);

    // Neither frame ticks nor repeated input snapshots imply movement.
    for (int frame = 0; frame < 60; ++frame) {
        if (frame % 2 == 0) rt.SetFrameInputs(fi);
        rt.TickAll();
    }
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'000'001);

    // Sub-pixel movement on either axis still dispatches one move.
    fi.cursor_x += 0.25f / fi.canvas_w;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'000'002);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'000'002);
    fi.cursor_y += 0.25f / fi.canvas_h;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'000'003);

    // Move outside: +1 leave (no move when outside).
    fi.cursor_x = 100.0f / 1920.0f;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'001'003);
}

TEST(ScriptCursor, ClickAndDownUpInside) {
    owe::SceneNode node;
    node.SetTranslate({ 500.0f, 500.0f, 0.0f });
    node.SetSize({ 200.0f, 200.0f });

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let down = 0, up = 0, click = 0, last_btn = -9;
            export function cursorDown(e)  { down++;  last_btn = e.button; }
            export function cursorUp(e)    { up++;    last_btn = e.button; }
            export function cursorClick(e) { click++; last_btn = e.button; }
            export function update() {
                return down * 10000 + up * 100 + click + (last_btn + 1) * 1000000;
            }
        )JS"_str,
        "test/cursor_click"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    auto fi             = MakeFi();
    fi.cursor_in_window = true;
    fi.cursor_x         = 500.0f / 1920.0f;
    fi.cursor_y         = 500.0f / 1080.0f;
    // Press left button (bit 0) this frame.
    fi.mouse_buttons_pressed = 1u << 0;
    fi.mouse_buttons_down    = 1u << 0;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    // 1 down, no click yet (it comes with the release), last_btn = 0 → 1*1000000 + 1*10000 = 1010000
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'010'000);

    // Release this frame (no press): 1 up, then the click, last_btn=0.
    fi.mouse_buttons_pressed  = 0;
    fi.mouse_buttons_released = 1u << 0;
    fi.mouse_buttons_down     = 0;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1'010'101);
}

// getAnimationLayer returns the animation layer: its playback controls, and getAnimation for its
// animation (Ocarina of Time: getAnimationLayer("Surprise").getAnimation("surprise").isPlaying()).
TEST(ScriptAnimationLayer, LayerControlsItsAnimation) {
    owe::SceneNode node;
    auto           clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("Surprise"_str),
        .mode = String::make("single"_str),
        .fps  = 30.0f,
        .end  = i32(60),
    });
    auto           playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));
    node.RegisterAnimation(playback.clone());
    auto layer = Arc<owe::SceneAnimationLayer>::make(String::make("Surprise"_str));
    layer->SetPlayback(Some(playback.clone()));
    node.RegisterAnimationLayer(rstd::move(layer));

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const layer = thisLayer.getAnimationLayer("Surprise");
                layer.pause();
                const before = layer.isPlaying();
                layer.play();
                const after = layer.isPlaying();
                return (before ? 10 : 0) + (after ? 1 : 0);
            }
        )JS"_str,
        "test/animation_layer_controls"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Scalar());
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptCursor, ClickRestartsNamedAnimationLayer) {
    owe::SceneNode node;
    node.SetTranslate({ 500.0f, 500.0f, 0.0f });
    node.SetSize({ 200.0f, 200.0f });

    auto clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("Arona Drool"_str),
        .mode = String::make("single"_str),
        .fps  = 30.0f,
        .end  = i32(60),
    });
    auto playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));
    node.RegisterAnimation(playback.clone());
    auto layer = Arc<owe::SceneAnimationLayer>::make(String::make("Arona Drool"_str));
    layer->SetPlayback(Some(playback.clone()));
    node.RegisterAnimationLayer(rstd::move(layer));

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let animation;
            export function init(value) {
                animation = thisLayer.getAnimationLayer("Arona Drool");
                animation.pause();
                return value;
            }
            export function cursorClick() {
                animation.stop();
                animation.play();
            }
            export function update() {
                return animation.getFrame() + (animation.isPlaying() ? 1000 : 0);
            }
        )JS"_str,
        "test/cursor_animation_layer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);
    rt.SetSceneRoot(&node);
    EXPECT_FALSE(playback->IsPlaying());
    playback->SetFrame(i32(17));

    auto fi                  = MakeFi();
    fi.cursor_in_window      = true;
    fi.cursor_x              = 500.0f / 1920.0f;
    fi.cursor_y              = 500.0f / 1080.0f;
    // press and release within the frame: the click comes after the release
    fi.mouse_buttons_pressed  = 1u << 0;
    fi.mouse_buttons_released = 1u << 0;
    rt.SetFrameInputs(fi);
    rt.TickAll();

    EXPECT_TRUE(playback->IsPlaying());
    EXPECT_EQ(playback->Frame(), i32());
    EXPECT_EQ(LastScalar(fs), 1000.0);
}

TEST(ScriptAnimationLayer, GetAnimationGivesNothing) {
    // An animation layer has a getAnimation, but it finds property animations only: a layer with
    // none (the skeletal animation of puppet-layer-getanimation) gives undefined, whatever it is
    // asked, as does a layer's getAnimation(name) for a name no property animation has.
    owe::SceneNode node;
    auto           clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("Arona Drool"_str),
        .mode = String::make("loop"_str),
        .fps  = 30.0f,
        .end  = i32(60),
    });
    auto           playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));
    node.RegisterAnimation(playback.clone());
    auto layer = Arc<owe::SceneAnimationLayer>::make(String::make("Arona Drool"_str));
    layer->SetPlayback(Some(playback.clone()));
    node.RegisterAnimationLayer(rstd::move(layer));

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const layer = thisLayer.getAnimationLayer("Arona Drool");
                return (typeof layer.getAnimation === 'function' ? 1 : 0) +
                       (layer.getAnimation() === undefined ? 10 : 0) +
                       (layer.getAnimation("Arona Drool") === undefined ? 100 : 0) +
                       (thisLayer.getAnimation("nothing") === undefined ? 1000 : 0);
            }
        )JS"_str,
        "test/animation_layer_get_animation"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);
    rt.SetSceneRoot(&node);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1111.0);
}

TEST(ScriptCursor, ClickOutsideIsIgnored) {
    owe::SceneNode node;
    node.SetTranslate({ 500.0f, 500.0f, 0.0f });
    node.SetSize({ 200.0f, 200.0f });

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let click = 0;
            export function cursorClick() { click++; }
            export function update() { return click; }
        )JS"_str,
        "test/cursor_outside_click"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    auto fi                  = MakeFi();
    fi.cursor_in_window      = true;
    fi.cursor_x              = 100.0f / 1920.0f; // outside the AABB
    fi.cursor_y              = 100.0f / 1080.0f;
    fi.mouse_buttons_pressed = 1u << 0;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);
}

TEST(ScriptCursor, CursorOutOfWindowSuppressesEvents) {
    owe::SceneNode node;
    node.SetTranslate({ 500.0f, 500.0f, 0.0f });
    node.SetSize({ 200.0f, 200.0f });

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let n = 0;
            export function cursorEnter() { n++; }
            export function cursorMove()  { n++; }
            export function update() { return n; }
        )JS"_str,
        "test/cursor_out_of_window"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    auto fi             = MakeFi();
    fi.cursor_in_window = false; // outside window: events suppressed
    fi.cursor_x         = 500.0f / 1920.0f;
    fi.cursor_y         = 500.0f / 1080.0f;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);
}

TEST(ScriptCursor, GlobalInputRefreshesFrameFields) {
    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                return input.cursorScreenPosition.x +
                       input.cursorScreenPosition.y * 1000 +
                       (input.cursorLeftDown ? 1000000 : 0) +
                       input.mouseButtonsDown * 10000000;
            }
        )JS"_str,
        "test/global_input_refresh"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(fs, nullptr);

    auto fi               = MakeFi();
    fi.screen_w           = 800.0f;
    fi.screen_h           = 600.0f;
    fi.cursor_x           = 0.25f;
    fi.cursor_y           = 0.5f;
    fi.mouse_buttons_down = 1u << 0;
    fi.cursor_in_window   = true;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 11'300'200.0);

    fi.cursor_x           = 0.5f;
    fi.mouse_buttons_down = 0;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 300'400.0);
}

TEST(ScriptCursor, SavedCursorPositionIsASnapshot) {
    // Scripts keep `input.cursorScreenPosition` and edit it (a drag-to-rotate camera flips its y); the
    // engine's next frame must not move the saved copy, nor may the edit reach the live position.
    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let saved = null;
            export function update() {
                if (! saved) {
                    saved = input.cursorScreenPosition;
                    saved.y = 1000 - saved.y;
                }
                return (input.cursorScreenPosition.x - saved.x) +
                       (input.cursorScreenPosition.y - 100) * 1000;
            }
        )JS"_str,
        "test/cursor_snapshot"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(fs, nullptr);

    auto fi             = MakeFi();
    fi.screen_w         = 800.0f;
    fi.screen_h         = 600.0f;
    fi.cursor_x         = 0.25f; // 200
    fi.cursor_y         = 100.0f / 600.0f;
    fi.cursor_in_window = true;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);

    fi.cursor_x = 0.5f; // 400: moved 200 right of the saved 200
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 200.0);
}

TEST(ScriptCursor, ClicksHitLayersWhereTheyAppearUnderAPerspectiveCamera) {
    // A layer placed in depth (Ocarina of Time's interface panel) is clicked where it is drawn, not where
    // the cursor's ray crosses the z=0 plane.
    owe::Scene scene;
    scene.SetOrtho({ rstd::i32(1000), rstd::i32(1000) });
    auto camera = Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 100.0, 50.0));
    camera->SetLookAt({ 0.0, 0.0, 10.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
    scene.RegisterCamera("default"_Str, camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto button = Arc<owe::SceneNode>::make();
    button->SetTranslate({ 3.0f, 0.0f, -10.0f });
    button->SetSize({ 2.0f, 2.0f });
    scene.RootMut()->AppendChild(button.clone());
    JsRuntime rt;
    rt.SetScene(&scene);
    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let clicks = 0;
            export function cursorClick(event) { clicks++; }
            export function update() { return clicks; }
        )JS"_str,
        "test/perspective_click"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        button.as_ptr());
    ASSERT_NE(fs, nullptr);

    // The button's centre is 20 units from the camera: x = 3 / (20 tan 25 deg) in clip space.
    const double ndc_x = 3.0 / (20.0 * std::tan(25.0 * 3.14159265358979323846 / 180.0));
    auto         fi    = MakeFi(1000, 1000);
    fi.cursor_in_window      = true;
    fi.cursor_y              = 0.5f;
    fi.cursor_x              = static_cast<float>((ndc_x + 1.0) / 2.0);
    fi.mouse_buttons_pressed  = 1;
    fi.mouse_buttons_released = 1;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);

    // Where the cursor's ray meets the z=0 plane inside the button's x range is not on the button.
    const double plane_x_ndc = 3.0 / (10.0 * std::tan(25.0 * 3.14159265358979323846 / 180.0));
    fi.cursor_x              = static_cast<float>((plane_x_ndc + 1.0) / 2.0);
    fi.mouse_buttons_pressed  = 1;
    fi.mouse_buttons_released = 1;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptCursor, WorldPositionFlipsTopDownInputY) {
    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                return new Vec3(
                    input.cursorWorldPosition.x,
                    input.cursorWorldPosition.y,
                    input.cursorScreenPosition.y);
            }
        )JS"_str,
        "test/global_input_world_y"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0.0 0.0 0.0"));
    ASSERT_NE(fs, nullptr);

    auto fi     = MakeFi();
    fi.screen_h = 600.0f;
    fi.cursor_x = 0.25f;
    fi.cursor_y = 0.25f;
    rt.SetFrameInputs(fi);
    rt.TickAll();

    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto& v = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(v.x, 480.0, 0.001);
    EXPECT_NEAR(v.y, 810.0, 0.001);
    EXPECT_NEAR(v.z, 150.0, 0.001);
}

TEST(ScriptCursor, CroppedViewportUsesCameraForInputAndClicks) {
    owe::Scene scene;
    scene.SetOrtho({ rstd::i32(5120), rstd::i32(1440) });
    auto camera_node = Arc<owe::SceneNode>::make();
    camera_node->SetTranslate({ 2560.0f, 720.0f, 0.0f });
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(2560, 1440, -1, 1));
    camera->AttatchNode(camera_node.as_ptr());
    scene.RegisterCamera("default"_Str, camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto button = Arc<owe::SceneNode>::make();
    button->SetTranslate({ 3750.0f, 1380.0f, 0.0f });
    button->SetSize({ 112.0f, 112.0f });
    scene.RootMut()->AppendChild(button.clone());
    JsRuntime rt;
    rt.SetScene(&scene);
    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let clicks = 0;
            export function cursorClick(event) {
                if (Math.abs(event.worldPosition.x - input.cursorWorldPosition.x) < 0.001)
                    clicks++;
            }
            export function update() {
                return new Vec3(input.cursorWorldPosition.x, input.cursorWorldPosition.y, clicks);
            }
        )JS"_str,
        "test/cropped_cursor"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0 0 0"),
        button.as_ptr());
    ASSERT_NE(fs, nullptr);
    auto fi                  = MakeFi(5120, 1440);
    fi.cursor_x              = 1235.0f / 1280.0f;
    fi.cursor_y              = 30.0f / 720.0f;
    fi.cursor_in_window      = true;
    fi.mouse_buttons_pressed  = 1;
    fi.mouse_buttons_released = 1;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto first = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(first.x, 3750.0, 0.001);
    EXPECT_NEAR(first.y, 1380.0, 0.001);
    EXPECT_EQ(first.z, 1.0);

    camera->SetWidth(5120);
    fi.cursor_x = 3750.0f / 5120.0f;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    const auto second = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(second.x, 3750.0, 0.001);
    EXPECT_NEAR(second.y, 1380.0, 0.001);
    EXPECT_EQ(second.z, 2.0);
}

TEST(ScriptCursor, SceneProjectionTracksViewportAndCameraChanges) {
    owe::Scene scene;
    scene.SetOrtho({ rstd::i32(5120), rstd::i32(1440) });
    EXPECT_TRUE(scene.ScreenToWorld({ 0.25f, 0.25f }).isApprox(Eigen::Vector3d(1280, 1080, 0)));
    auto node = Arc<owe::SceneNode>::make();
    node->SetTranslate({ 2560.0f, 720.0f, 0.0f });
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(2560, 1440, -1, 1));
    camera->AttatchNode(node.as_ptr());
    scene.RegisterCamera("default"_Str, camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));
    EXPECT_TRUE(scene.ScreenToWorld({ 0.0f, 0.0f }).isApprox(Eigen::Vector3d(1280, 1440, 0)));
    EXPECT_TRUE(scene.ScreenToWorld({ 1.0f, 1.0f }).isApprox(Eigen::Vector3d(3840, 0, 0)));
    camera->SetWidth(5120);
    camera->SetHeight(2880);
    EXPECT_TRUE(scene.ScreenToWorld({ 0.0f, 0.0f }).isApprox(Eigen::Vector3d(0, 2160, 0)));
    node->SetTranslate({ 100.0f, 200.0f, 0.0f });
    EXPECT_TRUE(scene.ScreenToWorld({ 0.5f, 0.5f }).isApprox(Eigen::Vector3d(100, 200, 0)));
    camera->SetWidth(0);
    EXPECT_TRUE(scene.ScreenToWorld({ 0.25f, 0.25f }).isApprox(Eigen::Vector3d(1280, 1080, 0)));
}

// ---------------------------------------------------------------------------
// Texture animation override

TEST(ScriptTexAnim, SetFramePinsAndStopsPlayback) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let anim = thisLayer.getTextureAnimation();
            anim.setFrame(2);
            export function update() {
                return anim.getFrame() * 10 + (anim.isPlaying() ? 1 : 0);
            }
        )JS"_str,
        "test/texanim_setframe"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(node.TexAnim().current_frame, 2);
    EXPECT_FALSE(node.TexAnim().playing);
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 20.0);
}

TEST(ScriptTexAnim, PlayResumesAutoAdvance) {
    owe::SceneNode node;
    node.TexAnim().current_frame = 5;
    node.TexAnim().playing       = false;

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.getTextureAnimation().play();
            export function update() {}
        )JS"_str,
        "test/texanim_play"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(node.TexAnim().current_frame, -1);
    EXPECT_TRUE(node.TexAnim().playing);
}

TEST(ScriptTexAnim, PauseFreezesAtCurrent) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            thisLayer.getTextureAnimation().pause();
            export function update() {}
        )JS"_str,
        "test/texanim_pause"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_FALSE(node.TexAnim().playing);
    EXPECT_EQ(node.TexAnim().current_frame, -1); // pause keeps auto cursor
}

TEST(ScriptTexAnim, UnboundLayerFallsBackToJsStub) {
    // No node bound — getTextureAnimation() returns the JS-side stub from
    // the bootstrap, which silently accepts setFrame / play / etc.
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let a = thisLayer.getTextureAnimation();
            a.setFrame(7);
            export function update() { return a.getFrame(); }
        )JS"_str,
        "test/texanim_unbound"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    // JS stub records the frame in a closure local; getFrame returns it.
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 7.0);
}

TEST(ScriptVideoTexture, ControlsStableNativePlaybackState) {
    owe::SceneNode node;
    auto           playback = Arc<owe::VideoPlaybackState>::make();
    playback->PublishTime(f64(2.5), Some(f64(10.0)));
    node.SetVideoControl(playback.clone());

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            const video = thisLayer.getVideoTexture();
            video.pause();
            video.rate = 1.5;
            video.setCurrentTime(4);
            export function update() {
                return video.duration + video.getCurrentTime() + (video.isPlaying() ? 1 : 0);
            }
        )JS"_str,
        "test/video_texture_control"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    auto state = playback->Snapshot();
    EXPECT_FALSE(state.playing);
    EXPECT_EQ(state.rate, f64(1.5));
    EXPECT_EQ(state.seek_sequence, u64(1));
    EXPECT_EQ(state.seek_seconds, f64(4.0));
    EXPECT_EQ(LastScalar(fs), 14.0);
}

// ---------------------------------------------------------------------------
// localStorage

namespace
{
std::string MakeTmpLsPath(const char* tag) {
    auto p = std::filesystem::temp_directory_path() / (std::string("owe_ls_") + tag + ".json");
    std::error_code ec;
    std::filesystem::remove(p, ec);
    return p.native();
}
} // namespace

TEST(ScriptLocalStorage, InMemoryWithoutPersistencePath) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            localStorage.set('k', 42);
            localStorage.set('o', { a: 1, b: 'two' });
            export function update() {
                let v = localStorage.get('k');
                let o = localStorage.get('o');
                return v + (o ? o.a + (o.b === 'two' ? 100 : 0) : 0);
            }
        )JS"_str,
        "test/ls_inmemory"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 42 + 1 + 100);
}

TEST(ScriptLocalStorage, RemoveDeletesKey) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            localStorage.set('k', 9);
            localStorage.remove('k');
            export function update() {
                let v = localStorage.get('k');
                return v === undefined ? -1 : v;
            }
        )JS"_str,
        "test/ls_remove"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, -1.0);
}

TEST(ScriptLocalStorage, PersistsAcrossRuntimes) {
    const std::string path = MakeTmpLsPath("persist");

    {
        JsRuntime rt;
        rt.SetPersistence(rstd::path::PathBuf::from(rstd::cppstd::as_str(path).unwrap()));
        FrameInputs fi {};
        rt.SetFrameInputs(fi);
        auto* fs = rt.MakeFieldScript(
            R"JS(
                localStorage.set('count', 7);
                localStorage.set('label', 'hello');
                export function update() {}
            )JS"_str,
            "test/ls_writer"_str,
            FieldKind::Scalar,
            owe::MakeObject(),
            owe::IntoJson(0),
            nullptr);
        ASSERT_NE(fs, nullptr);
    }

    // Fresh runtime reading the same file should see the prior writes.
    {
        JsRuntime rt;
        rt.SetPersistence(rstd::path::PathBuf::from(rstd::cppstd::as_str(path).unwrap()));
        FrameInputs fi {};
        rt.SetFrameInputs(fi);
        auto* fs = rt.MakeFieldScript(
            R"JS(
                export function update() {
                    let c = localStorage.get('count');
                    let l = localStorage.get('label');
                    return (c ?? -1) + (l === 'hello' ? 1000 : 0);
                }
            )JS"_str,
            "test/ls_reader"_str,
            FieldKind::Scalar,
            owe::MakeObject(),
            owe::IntoJson(0),
            nullptr);
        ASSERT_NE(fs, nullptr);
        rt.TickAll();
        EXPECT_EQ(fs->last_value().as_Scalar().value.v, 7 + 1000);
    }

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

TEST(ScriptLocalStorage, PreservesNativePathBytes) {
    auto directory = rstd::fs::TempDir::make("owe-localstorage"_str).unwrap();
    auto raw_name  = rstd::ffi::CStr::from_ptr("storage-\xff.json");
    auto name      = rstd::os::unix::ffi::OsStrExt::from_bytes(raw_name.to_bytes());
    auto path = rstd::path::PathBuf::from(directory.path()).join(rstd::ref<rstd::path::Path>(name));
    {
        JsRuntime rt;
        rt.SetPersistence(path.clone());
        auto* script =
            rt.MakeFieldScript("localStorage.set('count', 17); export function update() {}"_str,
                               "test/native_writer"_str,
                               FieldKind::Scalar,
                               owe::MakeObject(),
                               owe::IntoJson(0),
                               nullptr);
        ASSERT_NE(script, nullptr);
    }
    ASSERT_TRUE(rstd::fs::metadata(path).is_ok());
    {
        JsRuntime rt;
        rt.SetPersistence(path.clone());
        auto* script =
            rt.MakeFieldScript("export function update() { return localStorage.get('count'); }"_str,
                               "test/native_reader"_str,
                               FieldKind::Scalar,
                               owe::MakeObject(),
                               owe::IntoJson(0),
                               nullptr);
        ASSERT_NE(script, nullptr);
        rt.TickAll();
        EXPECT_EQ(script->last_value().as_Scalar().value.v, 17);
    }
}

TEST(ScriptLocalStorage, IndependentRuntimesMergeWritesAndDeletes) {
    auto      directory = rstd::fs::TempDir::make("owe-ls-shared"_str).unwrap();
    auto      path      = rstd::path::PathBuf::from(directory.path()).join("storage.json"_str);
    JsRuntime first;
    JsRuntime second;
    first.SetPersistence(path.clone());
    second.SetPersistence(path.clone());
    ASSERT_NE(MakeProbe(first, "shared/a", "localStorage.set('a', 1);"), nullptr);
    ASSERT_NE(MakeProbe(second, "shared/b", "localStorage.set('b', 2);"), nullptr);
    {
        JsRuntime reader;
        reader.SetPersistence(path.clone());
        auto* probe = MakeProbe(reader, "shared/merged", R"JS(
            export function update() {
                return localStorage.get('a') + localStorage.get('b');
            }
        )JS");
        ASSERT_NE(probe, nullptr);
        reader.TickAll();
        EXPECT_EQ(LastScalar(probe), 3.0);
    }
    ASSERT_NE(MakeProbe(first, "shared/delete", "localStorage.remove('a');"), nullptr);
    ASSERT_NE(MakeProbe(second, "shared/stale", "localStorage.set('c', 4);"), nullptr);
    JsRuntime reader;
    reader.SetPersistence(path.clone());
    auto* probe = MakeProbe(reader, "shared/deleted", R"JS(
        export function update() {
            return localStorage.get('a') === undefined
                ? localStorage.get('b') + localStorage.get('c') : -1;
        }
    )JS");
    ASSERT_NE(probe, nullptr);
    reader.TickAll();
    EXPECT_EQ(LastScalar(probe), 6.0);
}

TEST(ScriptLocalStorage, ConcurrentRuntimesKeepIndependentKeys) {
    auto directory = rstd::fs::TempDir::make("owe-ls-concurrent"_str).unwrap();
    auto path      = rstd::path::PathBuf::from(directory.path()).join("storage.json"_str);
    rstd::sync::atomic::Atomic<usize>   ready {};
    Vec<rstd::thread::JoinHandle<bool>> workers;
    for (usize writer {}; writer < usize(4); ++writer) {
        workers.push(rstd::thread::spawn([&, writer] {
                         JsRuntime runtime;
                         runtime.SetPersistence(path.clone());
                         ready.fetch_add(usize(1));
                         while (ready.load() != usize(4)) rstd::thread::yield_now();
                         auto source = rstd::format(
                             "for (let i = 0; i < 16; ++i) localStorage.set('{}_' + i, 1);",
                             writer);
                         auto name = rstd::format("concurrent/{}", writer);
                         return runtime.MakeFieldScript(source.as_str(),
                                                        name.as_str(),
                                                        FieldKind::Scalar,
                                                        owe::MakeObject(),
                                                        owe::IntoJson(0),
                                                        nullptr) != nullptr;
                     }).unwrap());
    }
    for (auto& worker : workers) EXPECT_TRUE(rstd::move(worker).join().unwrap());
    JsRuntime reader;
    reader.SetPersistence(path.clone());
    auto* probe = MakeProbe(reader, "concurrent/read", R"JS(
        export function update() {
            let count = 0;
            for (let writer = 0; writer < 4; ++writer)
                for (let index = 0; index < 16; ++index)
                    count += localStorage.get(writer + '_' + index) ?? 0;
            return count;
        }
    )JS");
    ASSERT_NE(probe, nullptr);
    reader.TickAll();
    EXPECT_EQ(LastScalar(probe), 64.0);
}

TEST(ScriptLocalStorage, RetriesPendingMutationsAfterLockOrReadFailure) {
    for (bool block_lock : { false, true }) {
        auto      directory = rstd::fs::TempDir::make("owe-ls-retry"_str).unwrap();
        auto      root      = rstd::path::PathBuf::from(directory.path());
        auto      path      = root.join("storage.json"_str);
        auto      lock_path = root.join("storage.json.lock"_str);
        JsRuntime first;
        JsRuntime second;
        first.SetPersistence(path.clone());
        second.SetPersistence(path.clone());
        ASSERT_NE(MakeProbe(first, "retry/seed", "localStorage.set('old', 5);"), nullptr);
        auto committed = rstd::fs::read_to_string(path).unwrap();
        if (block_lock) {
            ASSERT_TRUE(rstd::fs::remove_file(lock_path).is_ok());
            ASSERT_TRUE(rstd::fs::create_dir(lock_path).is_ok());
        } else {
            ASSERT_TRUE(rstd::fs::write_atomic(path, "invalid json"_bytes).is_ok());
        }
        auto* pending = MakeProbe(first, "retry/pending", R"JS(
            localStorage.set('a', 1);
            localStorage.remove('old');
            localStorage.set('a', 3);
            localStorage.set('discard', 9);
            localStorage.remove('discard');
            export function update() {
                return localStorage.get('a') === 3 && localStorage.get('old') === undefined
                    && localStorage.get('discard') === undefined ? 1 : 0;
            }
        )JS");
        ASSERT_NE(pending, nullptr);
        first.TickAll();
        EXPECT_EQ(LastScalar(pending), 1.0);
        if (block_lock) {
            ASSERT_TRUE(rstd::fs::remove_dir(lock_path).is_ok());
        } else {
            ASSERT_TRUE(rstd::fs::write_atomic(path, committed.as_str().as_bytes()).is_ok());
        }
        ASSERT_NE(MakeProbe(second, "retry/remote", "localStorage.set('remote', 42);"), nullptr);
        ASSERT_NE(MakeProbe(first, "retry/recover", "localStorage.set('b', 2);"), nullptr);
        JsRuntime reader;
        reader.SetPersistence(path.clone());
        auto* probe = MakeProbe(reader, "retry/read", R"JS(
            export function update() {
                return localStorage.get('old') === undefined && localStorage.get('discard') === undefined
                    ? localStorage.get('a') + localStorage.get('b') + localStorage.get('remote') : -1;
            }
        )JS");
        ASSERT_NE(probe, nullptr);
        reader.TickAll();
        EXPECT_EQ(LastScalar(probe), 47.0);
        first.TickAll();
        EXPECT_EQ(LastScalar(pending), 1.0);
    }
}

TEST(ScriptLocalStorage, SymlinkAliasesKeepTargetsAndShareMutations) {
    for (bool existing : { false, true }) {
        auto      directory = rstd::fs::TempDir::make("owe-ls-symlink"_str).unwrap();
        auto      root      = rstd::path::PathBuf::from(directory.path());
        auto      target    = root.join("real.json"_str);
        auto      relative  = root.join("relative.json"_str);
        auto      absolute  = root.join("absolute.json"_str);
        JsRuntime direct;
        direct.SetPersistence(target.clone());
        if (existing)
            ASSERT_NE(MakeProbe(direct, "symlink/seed", "localStorage.set('seed', 7);"), nullptr);
        ASSERT_TRUE(rstd::fs::soft_link("real.json"_str, relative).is_ok());
        ASSERT_TRUE(rstd::fs::soft_link(target, absolute).is_ok());
        JsRuntime relative_writer;
        JsRuntime absolute_writer;
        relative_writer.SetPersistence(relative.clone());
        absolute_writer.SetPersistence(absolute.clone());
        ASSERT_NE(MakeProbe(relative_writer, "symlink/relative", "localStorage.set('a', 1);"),
                  nullptr);
        ASSERT_NE(MakeProbe(direct, "symlink/direct", "localStorage.set('b', 2);"), nullptr);
        ASSERT_NE(MakeProbe(absolute_writer, "symlink/absolute", "localStorage.set('c', 4);"),
                  nullptr);
        EXPECT_TRUE(rstd::fs::symlink_metadata(relative).unwrap().is_symlink());
        EXPECT_TRUE(rstd::fs::symlink_metadata(absolute).unwrap().is_symlink());
        EXPECT_FALSE(rstd::fs::exists(root.join("relative.json.lock"_str)).unwrap());
        EXPECT_FALSE(rstd::fs::exists(root.join("absolute.json.lock"_str)).unwrap());
        JsRuntime reader;
        reader.SetPersistence(target.clone());
        auto* probe = MakeProbe(reader, "symlink/read", R"JS(
            export function update() {
                return localStorage.get('a') + localStorage.get('b') + localStorage.get('c');
            }
        )JS");
        ASSERT_NE(probe, nullptr);
        reader.TickAll();
        EXPECT_EQ(LastScalar(probe), 7.0);
    }
}

TEST(ScriptLocalStorage, ObjectRoundTrip) {
    const std::string path = MakeTmpLsPath("obj");

    {
        JsRuntime rt;
        rt.SetPersistence(rstd::path::PathBuf::from(rstd::cppstd::as_str(path).unwrap()));
        FrameInputs fi {};
        rt.SetFrameInputs(fi);
        rt.MakeFieldScript(
            R"JS(
                localStorage.set('pos', { x: 10, y: 20 });
                export function update() {}
            )JS"_str,
            "test/ls_obj_write"_str,
            FieldKind::Scalar,
            owe::MakeObject(),
            owe::IntoJson(0),
            nullptr);
    }
    {
        JsRuntime rt;
        rt.SetPersistence(rstd::path::PathBuf::from(rstd::cppstd::as_str(path).unwrap()));
        FrameInputs fi {};
        rt.SetFrameInputs(fi);
        auto* fs = rt.MakeFieldScript(
            R"JS(
                export function update() {
                    let p = localStorage.get('pos');
                    return (p && p.x === 10 && p.y === 20) ? 1 : 0;
                }
            )JS"_str,
            "test/ls_obj_read"_str,
            FieldKind::Scalar,
            owe::MakeObject(),
            owe::IntoJson(0),
            nullptr);
        rt.TickAll();
        EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

TEST(ScriptNodeChildren, WalksSceneNodeChildren) {
    auto parent = rstd::sync::Arc<owe::SceneNode>::make();
    auto a      = rstd::sync::Arc<owe::SceneNode>::make();
    auto b      = rstd::sync::Arc<owe::SceneNode>::make();
    parent->AppendChild(a.clone());
    parent->AppendChild(b.clone());
    a->SetTranslate({ 10.0f, 0.0f, 0.0f });
    b->SetTranslate({ 20.0f, 0.0f, 0.0f });

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const cs = thisLayer.getChildren();
                return cs.length * 1000 + (cs[0] ? cs[0].origin.x : 0)
                                       + (cs[1] ? cs[1].origin.x : 0);
            }
        )JS"_str,
        "test/getChildren_walk"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        parent.as_ptr());
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 2000 + 10 + 20);
}

TEST(ScriptLayerLookup, MissingLayerHandleResolvesLater) {
    auto root = rstd::sync::Arc<owe::SceneNode>::make();

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    rt.SetSceneRoot(root.as_ptr());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let late;
            export function init() {
                late = thisScene.getLayer("late-sound");
                late.stop();
            }
            export function applyUserProperties(changed) {
                if (changed.go) late.play();
            }
            export function update() { return late.isPlaying() ? 1 : 0; }
        )JS"_str,
        "test/lazy_layer_lookup"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        root.as_ptr());
    ASSERT_NE(fs, nullptr);

    auto late = rstd::sync::Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(),
                                                      Eigen::Vector3f::Ones(),
                                                      Eigen::Vector3f::Zero(),
                                                      "late-sound"_str);
    root->AppendChild(late.clone());
    rt.SetUserProperty("go"_str,
                       rstd::json::from_str(R"({"type":"bool","value":true})"_str).unwrap());
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptLayerLookup, GetEffectVisibleWritesSceneDirty) {
    owe::Scene scene;
    auto       root  = Box<owe::SceneNode>::make();
    auto       layer = rstd::sync::Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(),
                                                             Eigen::Vector3f::Ones(),
                                                             Eigen::Vector3f::Zero(),
                                                             "audio-layer"_str);
    root->AppendChild(layer.clone());
    auto root_pointer = root.get();
    scene.SetRoot(rstd::move(root));

    layer->SetCamera("audio-effect-camera"_str);
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(256, 256, -1.0, 1.0));
    auto effect_layer = Arc<owe::SceneNodeLayer>::make(
        layer.as_ptr(), 256.0f, 256.0f, "_rt_effect_composite_test"_str);
    auto effect             = Arc<owe::SceneImageEffect>::make();
    effect->name            = "audio-color"_Str;
    effect->runtime_visible = true;
    effect_layer->AddEffect(effect);
    layer->AttachLayer(effect_layer.clone());
    scene.RegisterCamera(String::make("audio-effect-camera"_str), rstd::move(camera));

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    rt.SetScene(&scene);
    rt.SetSceneRoot(root_pointer);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const effect = thisScene.getLayer("audio-layer").getEffect("audio-color");
                effect.visible = false;
                return effect.visible ? 1 : 0;
            }
        )JS"_str,
        "test/layer_get_effect_visible"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        root_pointer);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);
    EXPECT_FALSE(effect->runtime_visible);
    EXPECT_TRUE(scene.ConsumeRenderGraphDirty());
    EXPECT_FALSE(scene.ConsumeRenderGraphDirty());
}

TEST(ScriptLayerLookup, EffectIndexAndMaterialWritesUseSceneMaterialOwner) {
    owe::Scene scene;
    auto       root  = Box<owe::SceneNode>::make();
    auto       layer = Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(),
                                                 Eigen::Vector3f::Ones(),
                                                 Eigen::Vector3f::Zero(),
                                                 "color-layer"_str);
    root->AppendChild(layer.clone());
    auto* root_pointer = root.get();
    scene.SetRoot(rstd::move(root));

    layer->SetCamera("color-effect-camera"_str);
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(256, 256, -1.0, 1.0));
    auto effect_layer = Arc<owe::SceneNodeLayer>::make(
        layer.as_ptr(), 256.0f, 256.0f, "_rt_effect_composite_color"_str);
    auto effect                             = Arc<owe::SceneImageEffect>::make();
    effect->name                            = "color"_Str;
    auto                        effect_node = Arc<owe::SceneNode>::make();
    auto                        mesh        = Arc<owe::SceneMesh>::make();
    owe::SceneMaterial          material;
    owe::SceneShaderVariantDesc variant;
    (void)variant.uniform_aliases.insert("color"_Str, "g_TintColor"_Str);
    (void)variant.uniform_aliases.insert("channelMask"_Str, "g_ChannelMask"_Str);
    material.customShader.variant = Some(owe::SceneShaderVariant::from(rstd::move(variant)));
    (void)material.customShader.constValues.insert(
        "g_TintColor"_Str,
        owe::ShaderValue(owe::ShaderValue(rstd::array<float, 3> { 1.0f, 0.0f, 0.0f })));
    (void)material.customShader.constValues.insert(
        "g_ChannelMask"_Str,
        owe::ShaderValue(owe::ShaderValue(rstd::array<float, 4> { 1.0f, 1.0f, 1.0f, 1.0f })));
    mesh->AddMaterial(std::move(material));
    auto* effect_material = mesh->Material();
    effect_node->AddMesh(std::move(mesh));
    effect->AddNode(owe::SceneImageEffectNode {
        .output    = owe::SceneEffectTarget::LayerNext(),
        .sceneNode = effect_node.clone(),
    });
    effect_layer->AddEffect(effect);
    layer->AttachLayer(effect_layer.clone());
    scene.RegisterCamera(String::make("color-effect-camera"_str), rstd::move(camera));

    JsRuntime rt;
    rt.SetScene(&scene);
    rt.SetSceneRoot(root_pointer);
    auto  properties = rstd::json::from_str(R"({"color":"0.2 0.4 0.6"})"_str).unwrap();
    auto* fs         = rt.MakeFieldScript(
        R"JS(
            export var scriptProperties = createScriptProperties()
                .addColor({ name: 'color', value: new Vec3(1, 0, 0) })
                .finish();
            export function update() {
                const effect = thisLayer.getEffect(0);
                effect.getMaterial(0).color = scriptProperties.color;
                effect.getMaterial(0).channelMask = new Vec4(0, 0.25, 0.5, 0.75);
                return thisLayer.getEffectCount() + (effect.name === "color" ? 1 : 0);
            }
        )JS"_str,
        "test/layer_effect_material"_str,
        FieldKind::Scalar,
        properties,
        owe::IntoJson(0),
        layer.as_ptr());
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 2.0);
    ASSERT_NE(effect_material, nullptr);
    auto color = effect_material->customShader.constValues.get("g_TintColor"_str);
    ASSERT_TRUE(color.is_some());
    ASSERT_EQ((**color).size(), usize(3));
    EXPECT_FLOAT_EQ((**color)[usize()], 0.2f);
    EXPECT_FLOAT_EQ((**color)[usize(1)], 0.4f);
    EXPECT_FLOAT_EQ((**color)[usize(2)], 0.6f);
    auto channel_mask = effect_material->customShader.constValues.get("g_ChannelMask"_str);
    ASSERT_TRUE(channel_mask.is_some());
    ASSERT_EQ((**channel_mask).size(), usize(4));
    EXPECT_FLOAT_EQ((**channel_mask)[usize()], 0.0f);
    EXPECT_FLOAT_EQ((**channel_mask)[usize(1)], 0.25f);
    EXPECT_FLOAT_EQ((**channel_mask)[usize(2)], 0.5f);
    EXPECT_FLOAT_EQ((**channel_mask)[usize(3)], 0.75f);
}

TEST(ScriptLayerLookup, InvalidatedEffectAndMaterialsDoNotModifyTheirLayer) {
    owe::Scene scene;
    auto       layer = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "target"_str);
    scene.RootMut()->AppendChild(layer.clone());
    auto layer_effect =
        Arc<owe::SceneNodeLayer>::make(layer.as_ptr(), 64.0f, 64.0f, "_rt_test"_str);
    auto effect                             = Arc<owe::SceneImageEffect>::make();
    effect->name                            = "color"_Str;
    auto                        effect_node = Arc<owe::SceneNode>::make();
    auto                        mesh        = Arc<owe::SceneMesh>::make();
    owe::SceneMaterial          material;
    owe::SceneShaderVariantDesc variant;
    (void)variant.uniform_aliases.insert("color"_Str, "g_TintColor"_Str);
    material.customShader.variant = Some(owe::SceneShaderVariant::from(rstd::move(variant)));
    (void)material.customShader.constValues.insert(
        "g_TintColor"_Str, owe::ShaderValue(rstd::array<float, 3> { 1.0f, 0.0f, 0.0f }));
    mesh->AddMaterial(rstd::move(material));
    auto* effect_material = mesh->Material();
    effect_node->AddMesh(rstd::move(mesh));
    effect->AddNode(owe::SceneImageEffectNode { .output    = owe::SceneEffectTarget::LayerNext(),
                                                .sceneNode = effect_node.clone() });
    layer_effect->AddEffect(effect);
    layer->AttachLayer(layer_effect.clone());

    JsRuntime runtime;
    runtime.SetScene(&scene);
    runtime.SetSceneRoot(scene.RootMut().as_raw_ptr());
    auto* material_script = runtime.MakeFieldScript(
        "export function init() { globalThis.savedMaterial = thisObject; }"_str,
        "test/invalidated_material_owner"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForMaterial(layer.as_ptr(), effect_material, "color"_str));
    ASSERT_NE(material_script, nullptr);
    auto* observer = MakeProbe(runtime, "test/invalidated_effect_observer", R"JS(
        let effect = thisScene.getLayer('target').getEffect(0);
        let material = effect.getMaterial(0);
        export function update() {
            material.color = new Vec3(0, 1, 0);
            globalThis.savedMaterial.color = new Vec3(0, 1, 0);
            effect.visible = false;
            return effect.name === 'color' ? 1 : 0;
        }
    )JS");
    ASSERT_NE(observer, nullptr);
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(observer), 1.0);
    auto effect_ref = scene.FindNodeImageEffect(*layer, usize());
    ASSERT_TRUE(effect_ref.is_some());
    (void)scene.SetImageEffectRuntimeVisible(*effect_ref, true);
    (void)scene.SetMaterialShaderValueByKey(
        *effect_material,
        "color"_str,
        owe::ShaderValue(rstd::array<float, 3> { 1.0f, 0.0f, 0.0f }));
    runtime.InvalidateLayer(*layer);
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(observer), 0.0);
    EXPECT_TRUE(scene.ImageEffectRuntimeVisible(*effect_ref));
    auto color = effect_material->customShader.constValues.get("g_TintColor"_str);
    ASSERT_TRUE(color.is_some());
    EXPECT_FLOAT_EQ((**color)[usize()], 1.0f);
    EXPECT_FLOAT_EQ((**color)[usize(1)], 0.0f);
}

TEST(ScriptLayerLookup, AnotherLayersScriptPlaysAnEffectMaterialAnimationByName) {
    // Ocarina of Time's song text starts the interface's "accept" animation with
    // thisScene.getLayer(...).getEffect(0).getMaterial(0).getAnimation("accept").play(); its end
    // events hand the ocarina back.
    owe::Scene scene;
    auto       layer = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "target"_str);
    scene.RootMut()->AppendChild(layer.clone());
    auto layer_effect =
        Arc<owe::SceneNodeLayer>::make(layer.as_ptr(), 64.0f, 64.0f, "_rt_test"_str);
    auto effect                             = Arc<owe::SceneImageEffect>::make();
    effect->name                            = "color"_Str;
    auto                        effect_node = Arc<owe::SceneNode>::make();
    auto                        mesh        = Arc<owe::SceneMesh>::make();
    owe::SceneMaterial          material;
    owe::SceneShaderVariantDesc variant;
    (void)variant.uniform_aliases.insert("alpha"_Str, "g_Alpha"_Str);
    material.customShader.variant = Some(owe::SceneShaderVariant::from(rstd::move(variant)));
    (void)material.customShader.constValues.insert("g_Alpha"_Str, owe::ShaderValue(1.0f));
    auto clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("accept"_str),
        .mode = String::make("single"_str),
        .fps  = 30.0f,
        .end  = i32(30),
    });
    auto playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip), true);
    auto curve    = Arc<owe::SceneAnimationCurve>::make();
    curve->c0.push({ .frame = i32(), .value = 0.0f });
    curve->c0.push({ .frame = i32(30), .value = 1.0f });
    (void)material.customShader.valueAnimations.insert(
        "g_Alpha"_Str,
        owe::SceneShaderValueAnimation {
            .base  = owe::ShaderValue(1.0f),
            .track = Some(Arc<owe::SceneAnimationTrack>::make(
                owe::SceneAnimationTrack { .curve = curve.clone(), .playback = playback.clone() })) });
    mesh->AddMaterial(rstd::move(material));
    effect_node->AddMesh(rstd::move(mesh));
    effect->AddNode(owe::SceneImageEffectNode { .output    = owe::SceneEffectTarget::LayerNext(),
                                                .sceneNode = effect_node.clone() });
    layer_effect->AddEffect(effect);
    layer->AttachLayer(layer_effect.clone());

    JsRuntime runtime;
    runtime.SetScene(&scene);
    runtime.SetSceneRoot(scene.RootMut().as_raw_ptr());
    auto* other = MakeProbe(runtime, "test/other_layer_plays_accept", R"JS(
        export function update() {
            const animation = thisScene.getLayer('target').getEffect(0).getMaterial(0).getAnimation('accept');
            if (animation === undefined || typeof animation.play !== 'function') return -1;
            animation.play();
            return 2;
        }
    )JS");
    ASSERT_NE(other, nullptr);
    EXPECT_FALSE(playback->IsPlaying());
    runtime.TickAll();
    EXPECT_TRUE(playback->IsPlaying());
    EXPECT_DOUBLE_EQ(LastScalar(other), 2.0);
}

TEST(ScriptLayerLookup, MissingLayerKeepsDefaultTransformShape) {
    auto root = rstd::sync::Arc<owe::SceneNode>::make();

    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    rt.SetSceneRoot(root.as_ptr());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let resolved = -1;
            export function init() {
                const late = thisScene.getLayer("late-sound");
                resolved = late.scale.x + late.origin.x + late.angles.x;
            }
            export function update() { return resolved; }
        )JS"_str,
        "test/lazy_layer_default_transform"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        root.as_ptr());
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptWEMath, SmoothStepCamelCaseAndAliases) {
    // ~165 corpus callsites use camelCase smoothStep; lowercase exists too.
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            import * as M from 'WEMath';
            export function update() {
                // smoothStep(0,1,0.5) → 0.5
                let a = M.smoothStep(0, 1, 0.5);
                let b = M.smoothstep(0, 1, 0.5);
                let c = M.deg2rad(180);   // ≈ π
                let d = M.rad2deg(Math.PI);  // 180
                let e = 180 * M.deg2rad;
                let f = Math.PI * M.rad2deg;
                return Math.round(a * 100) + Math.round(b * 100) * 100
                       + Math.round(c * 1000) * 10000   // π*1000 ≈ 3142
                       + Math.round(d) * 1000000000
                       + Math.round((e - c) * 1000000)
                       + Math.round((f - d) * 1000000);
            }
        )JS"_str,
        "test/wemath_smoothstep"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    // expected: 50 + 50*100 + 3142*10000 + 180*1e9
    EXPECT_EQ(fs->last_value().as_Scalar().value.v,
              50.0 + 50.0 * 100 + 3142.0 * 10000 + 180.0 * 1e9);
}

TEST(ScriptModule, ImportedBindingInitializesTopLevelConstBeforeUpdate) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            import * as WEColor from 'WEColor';
            const colors = {
                blue: WEColor.normalizeColor(new Vec3(110, 168, 255)),
            };
            export function update() {
                return WEColor.expandColor(colors.blue).divide(255);
            }
        )JS"_str,
        "test/module_top_level_import_binding"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0.0 0.0 0.0"),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto& value = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(value.x, 110.0 / 255.0, 0.0001);
    EXPECT_NEAR(value.y, 168.0 / 255.0, 0.0001);
    EXPECT_NEAR(value.z, 1.0, 0.0001);
}

TEST(ScriptWEVector, VectorAngle2UsesDegrees) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            import * as V from 'WEVector';
            export function update() {
                return new Vec3(
                    V.vectorAngle2(new Vec2(1, 0)),
                    V.vectorAngle2(new Vec2(0, 1)),
                    V.vectorAngle2(V.angleVector2(-135)));
            }
        )JS"_str,
        "test/wevector_vector_angle2"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0.0 0.0 0.0"),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto& value = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(value.x, 0.0, 0.001);
    EXPECT_NEAR(value.y, 90.0, 0.001);
    EXPECT_NEAR(value.z, -135.0, 0.001);
}

TEST(ScriptVector, InstanceMixInterpolatesVectors) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update(value) {
                let a = new Vec3(1, 2, 3).mix(new Vec3(5, 6, 7), 0.25);
                let b = new Vec2(2, 6).mix(new Vec2(10, 14), 0.5);
                let c = new Vec3(2).mix(6, 0.25);
                return new Vec3(a.x + b.x, a.y + b.y, a.z + c.z);
            }
        )JS"_str,
        "test/vector_mix"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0.0 0.0 0.0"),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto& v = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(v.x, 8.0, 0.001);
    EXPECT_NEAR(v.y, 13.0, 0.001);
    EXPECT_NEAR(v.z, 7.0, 0.001);
}

TEST(ScriptVector, Vec2ConstructorCopiesVectorComponents) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update(value) {
                let fromVec3 = new Vec2(new Vec3(100, 200, 300));
                let fromObject = new Vec2({ x: 3, y: 4, z: 5 });
                return new Vec3(fromVec3.x, fromVec3.y, fromObject.length());
            }
        )JS"_str,
        "test/vector_vec2_copy_ctor"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0.0 0.0 0.0"),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto& v = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(v.x, 100.0, 0.001);
    EXPECT_NEAR(v.y, 200.0, 0.001);
    EXPECT_NEAR(v.z, 5.0, 0.001);
}

TEST(ScriptVector, LengthSqrMatchesWallpaperEngineVectors) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update(value) {
                return new Vec3(2, 3, 6).lengthSqr() + new Vec2(5, 12).lengthSqr();
            }
        )JS"_str,
        "test/vector_length_sqr"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_NEAR(fs->last_value().as_Scalar().value.v, 218.0, 0.001);
}

TEST(ScriptVector, NormalizeReturnsUnitVectors) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update(value) {
                let a = new Vec3(3, 4, 0).normalize();
                let b = new Vec2(0, 5).normalize();
                let z = new Vec3(0, 0, 0).normalize();
                return new Vec3(a.x, a.y + b.y * 10, z.length());
            }
        )JS"_str,
        "test/vector_normalize"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0.0 0.0 0.0"),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto& v = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(v.x, 0.6, 0.001);
    EXPECT_NEAR(v.y, 10.8, 0.001);
    EXPECT_NEAR(v.z, 0.0, 0.001);
}

TEST(ScriptVector, EngineCanvasSizeSupportsVectorMethods) {
    JsRuntime   rt;
    FrameInputs fi {};
    fi.canvas_w = 3840.0f;
    fi.canvas_h = 2160.0f;
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const v = engine.canvasSize.divide(2);
                return v.x + v.y * 10000;
            }
        )JS"_str,
        "test/canvas_size_vec2_methods"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1920.0 + 1080.0 * 10000);
}

TEST(ScriptScene, InitialLayerConfigPreservesAuthoredEffects) {
    owe::SceneNode node;
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    rt.RegisterInitialLayerConfig(
        &node,
        rstd::json::from_str(
            R"({"name":"Brush","effects":[{"name":"Square"},{"name":"Glider"}]})"_str)
            .unwrap());
    rt.SetSceneRoot(&node);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let seen = -1;
            export function init() {
                const cfg = thisScene.getInitialLayerConfig(thisLayer);
                seen = cfg.name === 'Brush' &&
                       cfg.effects[0].name === 'Square' &&
                       cfg.effects[1].name === 'Glider'
                    ? cfg.effects.length
                    : -1;
            }
            export function update() { return seen; }
        )JS"_str,
        "test/initial_layer_config"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 2.0);
}

TEST(ScriptScene, DestroyLayerDefersRemovalAndReturnsStatus) {
    owe::Scene scene;
    auto*      root  = scene.RootMut().as_raw_ptr();
    auto       child = rstd::sync::Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "coin"_str);
    root->AppendChild(child.clone());

    JsRuntime rt;
    rt.SetScene(&scene);
    rt.RegisterInitialLayerConfig(child.as_ptr(), owe::MakeObject());
    scene.SetLayerRemovalObserver(
        Box<dyn<FnMut<void(owe::SceneNode&)>>>::make([&rt](owe::SceneNode& node) {
            rt.InvalidateLayer(node);
        }));
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    rt.SetSceneRoot(root);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let result = 0;
            export function init() {
                const coin = thisScene.getLayer("coin");
                result = thisScene.destroyLayer(coin) && !thisScene.destroyLayer(coin) &&
                         coin.visible ? 1 : -1;
            }
            export function update() { return result; }
        )JS"_str,
        "test/destroy_layer_deferred"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        root);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
    EXPECT_TRUE(child->Visible());
    scene.ProcessLayerDeletions();
    EXPECT_EQ(child->Parent(), nullptr);
    EXPECT_EQ(root->FindByName("coin"_str), nullptr);
}

TEST(ScriptScene, CameraTransformsRoundTripThroughSceneOwner) {
    owe::Scene scene;
    auto       camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 53.0));
    camera->SetLookAt({ 0.0, 0.0, 250.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 1.0, 0.0 });
    scene.RegisterCamera(String::make("main"_str), rstd::move(camera));
    ASSERT_TRUE(scene.SetActiveCamera("main"_str));

    JsRuntime rt;
    rt.SetScene(&scene);
    auto* script = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const camera = thisScene.getCameraTransforms();
                camera.eye = new Vec3(3, 4, 5);
                camera.center = new Vec3(0, 0, 0);
                thisScene.setCameraTransforms(camera);
                const set = thisScene.getCameraTransforms();
                return set.eye.x * 100 + set.eye.y * 10 + set.eye.z;
            }
        )JS"_str,
        "test/camera_transforms_round_trip"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.TickAll();

    auto transforms = scene.ActiveCameraTransforms();
    ASSERT_TRUE(transforms.is_some());
    EXPECT_TRUE(transforms->eye.isApprox(Eigen::Vector3d { 3.0, 4.0, 5.0 }));
    EXPECT_TRUE(transforms->center.isApprox(Eigen::Vector3d::Zero()));
    EXPECT_TRUE(transforms->up.isApprox(Eigen::Vector3d::UnitY()));
    EXPECT_DOUBLE_EQ(LastScalar(script), 345.0);
}

// Measured in Wallpaper Engine: a script that calls setCameraTransforms in init (and returns its
// value) leaves the camera where the scene put it; the same call in update moves it.
TEST(ScriptScene, CameraTransformsSetInInitAreIgnored) {
    owe::Scene scene;
    auto       camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 53.0));
    camera->SetLookAt({ 0.0, 0.0, 250.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 1.0, 0.0 });
    scene.RegisterCamera(String::make("main"_str), rstd::move(camera));
    ASSERT_TRUE(scene.SetActiveCamera("main"_str));

    JsRuntime rt;
    rt.SetScene(&scene);
    auto* script = rt.MakeFieldScript(
        R"JS(
            export function init(value) {
                const camera = thisScene.getCameraTransforms();
                camera.eye = new Vec3(3, 4, 5);
                camera.center = new Vec3(0, 0, 0);
                thisScene.setCameraTransforms(camera);
                return value;
            }
            export function update(value) {
                return thisScene.getCameraTransforms().eye.z;
            }
        )JS"_str,
        "test/camera_transforms_in_init"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.TickAll();

    auto transforms = scene.ActiveCameraTransforms();
    ASSERT_TRUE(transforms.is_some());
    EXPECT_TRUE(transforms->eye.isApprox(Eigen::Vector3d { 0.0, 0.0, 250.0 }));
    EXPECT_DOUBLE_EQ(LastScalar(script), 250.0);
}

TEST(ScriptScene, OrthographicCameraTransformsUseAttachedNodeCoordinates) {
    owe::Scene scene;
    auto       camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1920.0f, 1080.0f, 0.0f },
                                                       Eigen::Vector3f::Ones(),
                                                       Eigen::Vector3f::Zero());
    auto       camera      = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakeOrthographic(3840.0, 2160.0, -5000.0, 5000.0));
    camera->AttatchNode(camera_node.as_ptr());
    scene.RegisterCamera(String::make("main"_str), rstd::move(camera));
    ASSERT_TRUE(scene.SetActiveCamera("main"_str));

    JsRuntime rt;
    rt.SetScene(&scene);
    auto* script = rt.MakeFieldScript(
        R"JS(
            export function update() {
                const camera = thisScene.getCameraTransforms();
                camera.eye = new Vec3(10, 20, 0);
                camera.center = new Vec3(10, 20, -1);
                thisScene.setCameraTransforms(camera);
                const set = thisScene.getCameraTransforms();
                return set.eye.x * 100 + set.eye.y;
            }
        )JS"_str,
        "test/orthographic_camera_attached_coordinates"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.TickAll();

    auto active = scene.ActiveCamera();
    ASSERT_TRUE(active.is_some());
    auto world = (**active).Transforms();
    EXPECT_TRUE(world.eye.isApprox(Eigen::Vector3d { 1930.0, 1100.0, 0.0 }));
    EXPECT_TRUE(world.center.isApprox(Eigen::Vector3d { 1930.0, 1100.0, -1.0 }));
    EXPECT_TRUE(world.up.isApprox(Eigen::Vector3d::UnitY()));
    EXPECT_DOUBLE_EQ(LastScalar(script), 1020.0);
}

TEST(ScriptScene, CreateLayerRoutesConfigurationAndLayerCloneToFactory) {
    auto root  = Arc<owe::SceneNode>::make();
    auto owner = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "owner"_str);
    auto style = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "Style1"_str);
    root->AppendChild(owner.clone());
    root->AppendChild(style.clone());

    Vec<owe::Json>           configs;
    Vec<Arc<owe::SceneNode>> created;
    JsRuntime                rt;
    rt.RegisterInitialLayerConfig(
        style.as_ptr(),
        rstd::json::from_str(R"({"name":"Style1","text":"template"})"_str).unwrap());
    rt.SetLayerConfigFactory(JsRuntime::LayerConfigFactory::make(
        [&root, &configs, &created](owe::SceneNode*,
                                    owe::Json config) -> Option<Arc<owe::SceneNode>> {
            auto node = Arc<owe::SceneNode>::make();
            root->AppendChild(node.clone());
            configs.push(config.clone());
            created.push(node.clone());
            return Some(rstd::move(node));
        }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let result = 0;
            export function init() {
                const background = thisScene.createLayer({
                    color: new Vec3(0.1, 0.2, 0.3),
                    size: new Vec3(10, 20, 0).toString()
                });
                const text = thisScene.createLayer(thisScene.getLayer('Style1'));
                result = background.visible && text.visible ? 2 : -1;
            }
            export function update() { return result; }
        )JS"_str,
        "test/create_layer_configuration"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        owner.as_ptr());
    ASSERT_NE(fs, nullptr);

    rt.SetSceneRoot(root.as_ptr());
    rt.ClearLayerFactory();
    rt.ClearLayerConfigFactory();
    rt.TickAll();

    ASSERT_EQ(configs.len(), usize(2));
    String color;
    String size;
    String text;
    EXPECT_TRUE(owe::GetJsonValue(configs[usize()], "color"_str, color, false));
    EXPECT_TRUE(owe::GetJsonValue(configs[usize()], "size"_str, size, false));
    EXPECT_TRUE(owe::GetJsonValue(configs[usize(1)], "text"_str, text, false));
    EXPECT_EQ(color, "0.1 0.2 0.3"_str);
    EXPECT_EQ(size, "10 20 0"_str);
    EXPECT_EQ(text, "template"_str);
    EXPECT_DOUBLE_EQ(LastScalar(fs), 2.0);
}

TEST(ScriptScene, CreateLayerRestoresTheCallingFieldScriptBinding) {
    auto root  = Arc<owe::SceneNode>::make();
    auto owner = Arc<owe::SceneNode>::make(Eigen::Vector3f { 344.0f, 328.0f, 0.0f },
                                           Eigen::Vector3f::Ones(),
                                           Eigen::Vector3f::Zero(),
                                           "owner"_str);
    root->AppendChild(owner.clone());

    Vec<Arc<owe::SceneNode>> created;
    JsRuntime                rt;
    rt.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&root, &created, &rt](owe::SceneNode*,
                               LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            auto node = Arc<owe::SceneNode>::make();
            root->AppendChild(node.clone());
            created.push(node.clone());
            auto* nested = rt.MakeFieldScript(R"JS(export function init() {})JS"_str,
                                              "test/create_layer_nested_binding"_str,
                                              FieldKind::Scalar,
                                              owe::MakeObject(),
                                              owe::IntoJson(0),
                                              node.as_ptr());
            EXPECT_NE(nested, nullptr);
            return Some(rstd::move(node));
        }));
    auto* script = rt.MakeFieldScript(
        R"JS(
            let created = false;
            export function update() {
                if (!created) {
                    thisScene.createLayer('models/bar.json');
                    created = true;
                }
                return thisLayer.origin.x;
            }
        )JS"_str,
        "test/create_layer_restores_binding"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        owner.as_ptr());
    ASSERT_NE(script, nullptr);

    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();
    rt.ClearLayerFactory();

    ASSERT_EQ(created.len(), usize(1));
    EXPECT_DOUBLE_EQ(LastScalar(script), 344.0);
}

TEST(ScriptScene, ReentrantSceneRootInitializationDoesNotRepeatActiveScript) {
    auto root  = Arc<owe::SceneNode>::make();
    auto owner = Arc<owe::SceneNode>::make(Eigen::Vector3f { 42.0f, 0.0f, 0.0f },
                                           Eigen::Vector3f::Ones(),
                                           Eigen::Vector3f::Zero(),
                                           "owner"_str);
    root->AppendChild(owner.clone());
    JsRuntime runtime;
    int       factory_calls = 0;
    runtime.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&root, &runtime, &factory_calls](owe::SceneNode*,
                                          LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            ++factory_calls;
            if (factory_calls > 1) return None();
            runtime.SetSceneRoot(root.as_ptr());
            auto node = Arc<owe::SceneNode>::make();
            root->AppendChild(node.clone());
            return Some(rstd::move(node));
        }));
    auto* script = runtime.MakeFieldScript(
        R"JS(
            let calls = 0;
            let position = 0;
            export function init() {
                calls++;
                thisScene.createLayer('models/bar.json');
                position = thisLayer.origin.x;
            }
            export function update() { return calls * 100 + position; }
        )JS"_str,
        "test/reentrant_scene_root_init"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        owner.as_ptr());
    ASSERT_NE(script, nullptr);
    runtime.SetSceneRoot(root.as_ptr());
    runtime.TickAll();
    EXPECT_EQ(factory_calls, 1);
    EXPECT_DOUBLE_EQ(LastScalar(script), 142.0);
}

TEST(ScriptScene, DeferredFieldScriptInitializesAfterItsLayerIsAttached) {
    auto root = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "pending"_str);
    JsRuntime runtime;
    runtime.SetSceneRoot(root.as_ptr());
    auto* script = runtime.MakeFieldScript(
        R"JS(
            let value = 0;
            setTimeout(() => { value += 100; }, 0);
            export function init() { value = thisScene.getLayer('pending') === thisLayer ? 10 : -10; }
            export function applyUserProperties() { value = -100; }
            export function update() { return ++value; }
        )JS"_str,
        "test/deferred_field_init"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        node.as_ptr(),
        FieldScriptInitialization::Deferred);
    ASSERT_NE(script, nullptr);
    EXPECT_TRUE(script->initialization_deferred());
    runtime.SetUserProperty("test"_str, owe::IntoJson(1));
    runtime.SetSceneRoot(root.as_ptr());
    runtime.TickAll();
    EXPECT_TRUE(script->last_value().is_Empty());

    root->AppendChild(node.clone());
    EXPECT_TRUE(runtime.InitializeFieldScript(*script));
    EXPECT_FALSE(script->initialization_deferred());
    EXPECT_FALSE(runtime.InitializeFieldScript(*script));
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(script), 111.0);
}

TEST(ScriptScene, DeferredModuleEvaluationWaitsForItsLayer) {
    auto root = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "pending"_str);
    ScriptScene scene;
    auto&       runtime = scene.runtime();
    runtime.SetSceneRoot(root.as_ptr());
    auto* probe =
        MakeProbe(runtime,
                  "test/deferred_module_probe",
                  "export function update() { return globalThis.__deferredModule ?? 0; }");
    ASSERT_NE(probe, nullptr);
    auto* discarded = runtime.MakeFieldScript("globalThis.__deferredModule = -100;"_str,
                                              "test/discarded_module"_str,
                                              FieldKind::Scalar,
                                              owe::MakeObject(),
                                              owe::IntoJson(0),
                                              node.as_ptr(),
                                              FieldScriptInitialization::Deferred);
    ASSERT_NE(discarded, nullptr);
    scene.Tick(FrameInputs {});
    EXPECT_DOUBLE_EQ(LastScalar(probe), 0.0);
    EXPECT_TRUE(scene.DiscardDeferredFieldScript(*discarded));
    auto* script = runtime.MakeFieldScript(
        R"JS(globalThis.__deferredModule = thisScene.getLayer('pending') === thisLayer ? 42 : -1;
             export function update() { return globalThis.__deferredModule; })JS"_str,
        "test/deferred_module"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        node.as_ptr(),
        FieldScriptInitialization::Deferred);
    ASSERT_NE(script, nullptr);
    scene.Tick(FrameInputs {});
    EXPECT_DOUBLE_EQ(LastScalar(probe), 0.0);
    root->AppendChild(node.clone());
    EXPECT_TRUE(runtime.InitializeFieldScript(*script));
    scene.Tick(FrameInputs {});
    EXPECT_DOUBLE_EQ(LastScalar(probe), 42.0);
    EXPECT_DOUBLE_EQ(LastScalar(script), 42.0);
}

TEST(ScriptScene, DeferredModuleEvaluationRejectsReentrantDiscardAndInitialization) {
    auto        root = Arc<owe::SceneNode>::make();
    ScriptScene scene;
    auto&       runtime = scene.runtime();
    runtime.SetSceneRoot(root.as_ptr());
    auto* other = runtime.MakeFieldScript("export function update() { return 1; }"_str,
                                          "test/other_deferred_module"_str,
                                          FieldKind::Scalar,
                                          owe::MakeObject(),
                                          owe::IntoJson(0),
                                          ScriptBindingContext {},
                                          FieldScriptInitialization::Deferred);
    ASSERT_NE(other, nullptr);
    FieldScript* script = nullptr;
    int          calls  = 0;
    runtime.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&](owe::SceneNode*, LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            ++calls;
            EXPECT_FALSE(runtime.InitializeFieldScript(*script));
            EXPECT_FALSE(scene.DiscardDeferredFieldScript(*script));
            EXPECT_TRUE(scene.DiscardDeferredFieldScript(*other));
            auto child = Arc<owe::SceneNode>::make();
            root->AppendChild(child.clone());
            return Some(rstd::move(child));
        }));
    script = runtime.MakeFieldScript(
        "thisScene.createLayer('models/child.json'); export function update() { return 7; }"_str,
        "test/reentrant_deferred_module"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext {},
        FieldScriptInitialization::Deferred);
    ASSERT_NE(script, nullptr);
    EXPECT_TRUE(runtime.InitializeFieldScript(*script));
    scene.Tick(FrameInputs {});
    EXPECT_EQ(calls, 1);
    EXPECT_DOUBLE_EQ(LastScalar(script), 7.0);
}

TEST(ScriptScene, DiscardsDeferredActuatorDuringActuatorDispatch) {
    auto        root = Arc<owe::SceneNode>::make();
    ScriptScene scene;
    auto&       runtime = scene.runtime();
    runtime.SetSceneRoot(root.as_ptr());
    auto* active   = runtime.MakeFieldScript("export function update() { return 1; }"_str,
                                             "test/dispatch_active"_str,
                                             FieldKind::Scalar,
                                             owe::MakeObject(),
                                             owe::IntoJson(0));
    auto* deferred = runtime.MakeFieldScript("export function update() { return 2; }"_str,
                                             "test/dispatch_deferred"_str,
                                             FieldKind::Scalar,
                                             owe::MakeObject(),
                                             owe::IntoJson(0),
                                             ScriptBindingContext {},
                                             FieldScriptInitialization::Deferred);
    ASSERT_NE(active, nullptr);
    ASSERT_NE(deferred, nullptr);
    int applied = 0;
    scene.AddActuator({ active, [&](const ScriptValue&) {
                           EXPECT_TRUE(scene.DiscardDeferredFieldScript(*deferred));
                       } });
    scene.AddActuator({ deferred, [&](const ScriptValue&) {
                           applied += 100;
                       } });
    scene.AddActuator({ active, [&](const ScriptValue&) {
                           ++applied;
                       } });
    scene.Tick(FrameInputs {});
    EXPECT_EQ(applied, 1);
}

TEST(ScriptScene, ReclaimsInvalidatedScriptsAfterDispatch) {
    auto root = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::SceneNode>::make();
    root->AppendChild(node.clone());
    ScriptScene scene;
    auto&       runtime = scene.runtime();
    runtime.SetSceneRoot(root.as_ptr());
    auto* script = runtime.MakeFieldScript("export function update() { return 1; }"_str,
                                           "test/invalidated_cleanup"_str,
                                           FieldKind::Scalar,
                                           owe::MakeObject(),
                                           owe::IntoJson(0),
                                           node.as_ptr());
    ASSERT_NE(script, nullptr);
    scene.AddActuator({ script, MakeNodeAlphaApply(node.clone()) });
    runtime.InvalidateLayer(*node);
    scene.Tick(FrameInputs {});
    EXPECT_TRUE(scene.empty());
}

TEST(ScriptScene, FailedDeferredModuleCanBeDiscardedWithoutFiringTimers) {
    auto        root = Arc<owe::SceneNode>::make();
    ScriptScene scene;
    auto&       runtime = scene.runtime();
    runtime.SetSceneRoot(root.as_ptr());
    auto* script = runtime.MakeFieldScript(
        R"JS(setTimeout(() => { globalThis.__failedDeferredTimer = 1; }, 0);
             throw new Error('deferred module failure');)JS"_str,
        "test/failed_deferred_module"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext {},
        FieldScriptInitialization::Deferred);
    ASSERT_NE(script, nullptr);
    EXPECT_FALSE(runtime.InitializeFieldScript(*script));
    EXPECT_FALSE(runtime.InitializeFieldScript(*script));
    EXPECT_TRUE(scene.DiscardDeferredFieldScript(*script));
    auto* probe =
        MakeProbe(runtime,
                  "test/failed_deferred_module_probe",
                  "export function update() { return globalThis.__failedDeferredTimer ?? 0; }");
    ASSERT_NE(probe, nullptr);
    scene.Tick(FrameInputs {});
    EXPECT_DOUBLE_EQ(LastScalar(probe), 0.0);
}

TEST(ScriptScene, DeferredNestedInitializationRestoresCallingScript) {
    auto root  = Arc<owe::SceneNode>::make();
    auto owner = Arc<owe::SceneNode>::make(Eigen::Vector3f { 42.0f, 0.0f, 0.0f },
                                           Eigen::Vector3f::Ones(),
                                           Eigen::Vector3f::Zero(),
                                           "owner"_str);
    root->AppendChild(owner.clone());
    JsRuntime runtime;
    runtime.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&root, &runtime](owe::SceneNode*, LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            auto  node  = Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(),
                                                    Eigen::Vector3f::Ones(),
                                                    Eigen::Vector3f::Zero(),
                                                    "child"_str);
            auto* child = runtime.MakeFieldScript(
                R"JS(export function init() {
                    if (thisScene.getLayer('child') === thisLayer)
                        thisLayer.origin = new Vec3(7, 0, 0);
                })JS"_str,
                "test/nested_deferred_child"_str,
                FieldKind::Scalar,
                owe::MakeObject(),
                owe::IntoJson(0),
                node.as_ptr(),
                FieldScriptInitialization::Deferred);
            if (! child) return None();
            root->AppendChild(node.clone());
            EXPECT_TRUE(runtime.InitializeFieldScript(*child));
            EXPECT_FLOAT_EQ(node->Translate().x(), 7.0f);
            return Some(rstd::move(node));
        }));
    auto* parent = runtime.MakeFieldScript(
        R"JS(export function update() {
            let child = thisScene.createLayer('models/child.json');
            return thisLayer.origin.x + child.origin.x;
        })JS"_str,
        "test/nested_deferred_parent"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        owner.as_ptr());
    ASSERT_NE(parent, nullptr);
    runtime.SetSceneRoot(root.as_ptr());
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(parent), 49.0);
}

TEST(ScriptScene, FailedFieldScriptDoesNotLeaveModuleTimers) {
    JsRuntime runtime;
    auto*     failed = runtime.MakeFieldScript(
        R"JS(
            globalThis.__failedTimer = 0;
            setTimeout(() => { globalThis.__failedTimer++; }, 0);
            throw new Error('module failure');
        )JS"_str,
        "test/failed_module_timer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    EXPECT_EQ(failed, nullptr);
    auto* probe = MakeProbe(runtime,
                            "test/failed_module_timer_probe",
                            "export function update() { return globalThis.__failedTimer; }");
    ASSERT_NE(probe, nullptr);
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(probe), 0.0);
}

TEST(ScriptScene, DiscardDeferredScriptRemovesItsTimersAndActuators) {
    auto        root = Arc<owe::SceneNode>::make();
    ScriptScene scene;
    scene.runtime().SetSceneRoot(root.as_ptr());
    auto* script = scene.runtime().MakeFieldScript(
        R"JS(
            globalThis.__discardedTimer = 0;
            setTimeout(() => { globalThis.__discardedTimer++; }, 0);
            export function update() { return 5; }
        )JS"_str,
        "test/discarded_deferred_script"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext {},
        FieldScriptInitialization::Deferred);
    ASSERT_NE(script, nullptr);
    int applied = 0;
    scene.AddActuator({ script, [&](const ScriptValue&) {
                           ++applied;
                       } });
    EXPECT_TRUE(scene.DiscardDeferredFieldScript(*script));
    auto* probe =
        MakeProbe(scene.runtime(),
                  "test/discarded_deferred_timer_probe",
                  "export function update() { return globalThis.__discardedTimer ?? 0; }");
    ASSERT_NE(probe, nullptr);
    scene.Tick(FrameInputs {});
    EXPECT_EQ(applied, 0);
    EXPECT_DOUBLE_EQ(LastScalar(probe), 0.0);
}

TEST(ScriptScene, CreatedLayersCanBeSortedBeforeAnExistingLayer) {
    owe::Scene scene;
    auto       ring = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "ring"_str);
    auto body = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "body"_str);
    scene.AttachRuntimeNode(*scene.RootMut(), ring.clone());
    scene.AttachRuntimeNode(*scene.RootMut(), body.clone());
    (void)scene.ConsumeRenderGraphDirty();

    Vec<Arc<owe::SceneNode>> created;
    JsRuntime                rt;
    rt.SetScene(&scene);
    rt.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&scene, &created](owe::SceneNode*, LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            auto node = Arc<owe::SceneNode>::make();
            scene.AttachRuntimeNode(*scene.RootMut(), node.clone());
            created.push(node.clone());
            return Some(rstd::move(node));
        }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let result = -1;
            export function init() {
                const target = thisScene.getLayerIndex(thisLayer);
                const first = thisScene.createLayer('models/bar.json');
                thisScene.sortLayer(first, target);
                const second = thisScene.createLayer('models/bar.json');
                thisScene.sortLayer(second, target);
                result = thisScene.getLayerIndex(first) * 1000
                       + thisScene.getLayerIndex(second) * 100
                       + thisScene.getLayerIndex(thisLayer) * 10
                       + thisScene.getLayerIndex('body');
            }
            export function update() { return result; }
        )JS"_str,
        "test/sort_created_layers"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ring.as_ptr());
    ASSERT_NE(fs, nullptr);

    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.ClearLayerFactory();
    rt.TickAll();

    ASSERT_EQ(created.len(), usize(2));
    const auto& children = scene.Root()->GetChildren();
    ASSERT_EQ(children.len(), usize(4));
    EXPECT_EQ(children[usize()].as_ptr(), created[usize(1)].as_ptr());
    EXPECT_EQ(children[usize(1)].as_ptr(), created[usize()].as_ptr());
    EXPECT_EQ(children[usize(2)].as_ptr(), ring.as_ptr());
    EXPECT_EQ(children[usize(3)].as_ptr(), body.as_ptr());
    EXPECT_DOUBLE_EQ(LastScalar(fs), 1023.0);
    EXPECT_TRUE(scene.ConsumeRenderGraphDirty());
}

TEST(ScriptScene, RegisteredAssetFactoryDoesNotReusePendingDeletion) {
    owe::Scene               scene;
    auto*                    root = scene.RootMut().as_raw_ptr();
    Vec<Arc<owe::SceneNode>> created;

    JsRuntime rt;
    rt.SetScene(&scene);
    rt.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&root, &created](owe::SceneNode*,
                          LayerAssetReference asset) -> Option<Arc<owe::SceneNode>> {
            if (asset.path != "models/prism.mdl"_str) return None();
            auto node = Arc<owe::SceneNode>::make();
            node->SetVisible(false);
            root->AppendChild(node.clone());
            created.push(node.clone());
            return Some(rstd::move(node));
        }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            const prism = engine.registerAsset('models/prism.mdl');
            let result = 0;
            export function init() {
                const layers = [];
                for (let i = 0; i < 12; ++i) {
                    const layer = thisScene.createLayer(prism);
                    layer.origin = new Vec3(i, 0, 0);
                    layers.push(layer);
                }
                const accepted = thisScene.destroyLayer(layers[0]);
                const replacement = thisScene.createLayer(prism);
                result = accepted && layers[0].visible && replacement !== layers[0] ? 1 : -1;
            }
            export function update() { return result; }
        )JS"_str,
        "test/registered_asset_factory"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        root);
    ASSERT_NE(fs, nullptr);
    ASSERT_EQ(fs->RegisteredAssets().len(), usize(1));

    rt.SetSceneRoot(root);
    rt.ClearLayerFactory();
    rt.TickAll();

    EXPECT_EQ(created.len(), usize(13));
    EXPECT_EQ(root->GetChildren().len(), usize(13));
    EXPECT_DOUBLE_EQ(LastScalar(fs), 1.0);
    EXPECT_TRUE(created[usize()]->Visible());
    scene.ProcessLayerDeletions();
    EXPECT_EQ(root->GetChildren().len(), usize(12));
}

TEST(ScriptScene, DirectWorkshopAssetUsesLayerFactoryWithoutFixedCloneCapacity) {
    auto                     root = Arc<owe::SceneNode>::make();
    Vec<Arc<owe::SceneNode>> created;
    Vec<String>              paths;
    Vec<String>              workshop_ids;

    JsRuntime rt;
    rt.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&root, &created, &paths, &workshop_ids](
            owe::SceneNode*, LayerAssetReference asset) -> Option<Arc<owe::SceneNode>> {
            paths.push(String::make(asset.path));
            if (asset.workshop_id.is_some()) workshop_ids.push(String::make(**asset.workshop_id));
            auto node = Arc<owe::SceneNode>::make();
            node->SetVisible(false);
            root->AppendChild(node.clone());
            created.push(node.clone());
            return Some(rstd::move(node));
        }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export let __workshopId = '3365654061';
            let result = 0;
            export function init() {
                for (let i = 0; i < 127; ++i) {
                    const layer = thisScene.createLayer('models/cav_default_texture.json');
                    if (layer.visible) ++result;
                }
            }
            export function update() { return result; }
        )JS"_str,
        "test/direct_workshop_asset_factory"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        root.as_ptr());
    ASSERT_NE(fs, nullptr);

    rt.SetSceneRoot(root.as_ptr());
    rt.ClearLayerFactory();
    rt.TickAll();

    ASSERT_EQ(created.len(), usize(127));
    ASSERT_EQ(paths.len(), usize(127));
    ASSERT_EQ(workshop_ids.len(), usize(127));
    EXPECT_EQ(paths[usize()], "models/cav_default_texture.json"_str);
    EXPECT_EQ(workshop_ids[usize()], "3365654061"_str);
    EXPECT_DOUBLE_EQ(LastScalar(fs), 127.0);
}

TEST(ScriptScene, ParticleInstanceAndPlaybackUseNodeCapability) {
    auto root  = Arc<owe::SceneNode>::make();
    auto layer = Arc<owe::SceneNode>::make();
    auto state = Arc<ParticleControlState>::make();
    layer->SetParticleControl(
        Arc<dyn<owe::SceneParticleControl>>::make(ParticleControlProbe { state.clone() }));
    root->AppendChild(layer.clone());

    JsRuntime rt;
    auto*     fs = rt.MakeFieldScript(
        R"JS(
            export function init() {
                thisLayer.instance.colorn = new Vec3(0.2, 0.4, 0.8);
                thisLayer.stop();
                thisLayer.play();
            }
            export function update() {
                const color = thisLayer.instance.colorn;
                return color.x * 100 + color.y * 10 + color.z + (thisLayer.isPlaying() ? 1000 : 0);
            }
        )JS"_str,
        "test/particle_instance_control"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        layer.as_ptr());
    ASSERT_NE(fs, nullptr);
    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();

    EXPECT_FLOAT_EQ(state->colorn[0], 0.2f);
    EXPECT_FLOAT_EQ(state->colorn[1], 0.4f);
    EXPECT_FLOAT_EQ(state->colorn[2], 0.8f);
    EXPECT_EQ(state->resets, 2);
    EXPECT_NEAR(LastScalar(fs), 1024.8, 1e-5);
}

TEST(ScriptScene, InvalidatedParticleInstanceDoesNotAccessItsLayer) {
    auto root  = Arc<owe::SceneNode>::make();
    auto layer = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "particle"_str);
    auto state = Arc<ParticleControlState>::make();
    layer->SetParticleControl(
        Arc<dyn<owe::SceneParticleControl>>::make(ParticleControlProbe { state.clone() }));
    root->AppendChild(layer.clone());
    JsRuntime runtime;
    runtime.SetSceneRoot(root.as_ptr());
    auto* observer = MakeProbe(runtime, "test/invalidated_particle_instance", R"JS(
        let instance = thisScene.getLayer('particle').instance;
        export function update() { return instance.colorn === undefined ? 0 : 1; }
    )JS");
    ASSERT_NE(observer, nullptr);
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(observer), 1.0);
    runtime.InvalidateLayer(*layer);
    ASSERT_TRUE(root->RemoveChild(*layer));
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(observer), 0.0);
}

TEST(SceneNodeSound, VisibilityStartsAndStopsTheSoundControl) {
    auto layer = Arc<owe::SceneNode>::make();
    auto state = Arc<SoundControlState>::make();
    layer->SetSoundControl(
        Arc<dyn<owe::SceneSoundControl>>::make(SoundControlProbe { state.clone() }));
    ASSERT_TRUE(state->playing);

    layer->SetVisible(false);
    EXPECT_FALSE(state->playing);

    layer->SetVisible(true);
    EXPECT_TRUE(state->playing);
}

TEST(ScriptScene, SoundVolumeUsesSoundControl) {
    auto root  = Arc<owe::SceneNode>::make();
    auto layer = Arc<owe::SceneNode>::make();
    auto state = Arc<SoundControlState>::make();
    layer->SetSoundControl(
        Arc<dyn<owe::SceneSoundControl>>::make(SoundControlProbe { state.clone() }));
    root->AppendChild(layer.clone());

    JsRuntime rt;
    auto*     fs = rt.MakeFieldScript(
        R"JS(
            export function init() {
                thisLayer.stop();
                thisLayer.volume = 0.25;
                thisLayer.play();
            }
            export function update() {
                return thisLayer.volume + (thisLayer.isPlaying() ? 1 : 0);
            }
        )JS"_str,
        "test/sound_volume_control"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        layer.as_ptr());
    ASSERT_NE(fs, nullptr);
    rt.SetSceneRoot(root.as_ptr());
    rt.TickAll();

    EXPECT_FLOAT_EQ(state->volume, 0.25f);
    EXPECT_TRUE(state->playing);
    EXPECT_DOUBLE_EQ(LastScalar(fs), 1.25);
}

// ---------------------------------------------------------------------------
// Workshop 3327063360 repro: scripted-origin layer should land at canvas
// center when scriptProperties.{x,y} fall back to their declared 0.5.

TEST(ScriptUserProperty, UserPropertyOverridesFallback) {
    // ResolveConfigValue stores the {user, value} wrapper verbatim; the
    // bootstrap getter unwraps at access time. SetUserProperty in
    // between should win.
    JsRuntime rt;
    owe::Json properties = rstd::json::from_str(R"({"x":{"user":"x1","value":0.5}})"_str).unwrap();
    rt.SetUserProperty("x1"_str,
                       rstd::json::from_str(R"({"type":"slider","value":-0.665})"_str).unwrap());
    FrameInputs fi {};
    fi.canvas_w = 3840.0f;
    fi.canvas_h = 2160.0f;
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export var scriptProperties = createScriptProperties()
              .addSlider({ name: 'x', value: 0.5, min: 0, max: 1 })
              .finish();
            export function update() { return scriptProperties.x; }
        )JS"_str,
        "test/user_prop_override"_str,
        FieldKind::Scalar,
        properties,
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    // User value passes through verbatim — WE doesn't clamp, even when the
    // user's slider range (e.g. project.json [-1,1]) exceeds the script's
    // declared range. Workshop 3327063360 relies on this: x1=-0.665 fed
    // into `scriptProperties.x * canvasSize.x` produces a negative offset
    // that shifts the Clock cluster off the master-component origin.
    EXPECT_NEAR(fs->last_value().as_Scalar().value.v, -0.665, 1e-4);
}

TEST(ScriptUserProperty, FallbackWhenUserPropMissing) {
    JsRuntime rt;
    owe::Json properties =
        rstd::json::from_str(R"({"x":{"user":"missing","value":0.5}})"_str).unwrap();
    FrameInputs fi {};
    fi.canvas_w = 3840.0f;
    fi.canvas_h = 2160.0f;
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export var scriptProperties = createScriptProperties()
              .addSlider({ name: 'x', value: 0.5, min: 0, max: 1 })
              .finish();
            export function update() { return scriptProperties.x; }
        )JS"_str,
        "test/user_prop_fallback"_str,
        FieldKind::Scalar,
        properties,
        owe::IntoJson(0),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_NEAR(fs->last_value().as_Scalar().value.v, 0.5, 1e-4);
}

TEST(ScriptUserProperty, ApplyUserPropertiesReceivesUnwrappedValue) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/apply_user_properties_value",
                         R"JS(
        let seen = 0;
        export function applyUserProperties(changed) {
            if (changed.music === "5") seen = 1;
        }
        export function update() { return seen; }
    )JS");
    ASSERT_NE(fs, nullptr);

    rt.SetUserProperty("music"_str,
                       rstd::json::from_str(R"({"type":"combo","value":"5"})"_str).unwrap());
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptUserProperty, DirectReadsReceiveUpdatedComboValue) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/direct_combo_user_property",
                         R"JS(
        export function update() {
            if (engine.userProperties.timeofday != 0) {
                return engine.userProperties.timeofday - 1;
            }
            return -1;
        }
    )JS");
    ASSERT_NE(fs, nullptr);

    rt.SetUserProperty("timeofday"_str,
                       rstd::json::from_str(R"({"type":"combo","value":"1"})"_str).unwrap());
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 0.0);

    rt.SetUserProperty("timeofday"_str,
                       rstd::json::from_str(R"({"type":"combo","value":"2"})"_str).unwrap());
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptUserProperty, TextInputValueRemainsAString) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/apply_text_user_property",
                         R"JS(
        let seen = 0;
        export function applyUserProperties(changed) {
            if (changed.text === "true" && typeof changed.text === "string") seen = 1;
        }
        export function update() { return seen; }
    )JS");
    ASSERT_NE(fs, nullptr);

    rt.SetUserProperty("text"_str,
                       rstd::json::from_str(R"({"type":"textinput","value":"true"})"_str).unwrap());
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptMedia, DispatchesPropertiesPlaybackAndThumbnailEvents) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/media_events",
                         R"JS(
        let props = 0, playback = 0, thumb = 0;
        export function mediaPropertiesChanged(event) {
            if (event.title === "Song" && event.artist === "Artist" &&
                event.album === "Album" && event.albumTitle === "Album" &&
                event.albumArtist === "Album Artist") {
                props = 1;
            }
        }
        export function mediaPlaybackChanged(event) {
            if (event.state === MediaPlaybackEvent.PLAYBACK_PLAYING) playback = 1;
        }
        export function mediaThumbnailChanged(event) {
            thisObject.visible = event.hasThumbnail;
            const colorDelta = event.textColor.subtract(event.tertiaryColor)
                .add(event.highContrastColor);
            if (event.hasThumbnail && event.thumbnail === "/tmp/cover.png" &&
                event.previousThumbnail === "/tmp/previous.png" &&
                event.primaryColor.x === 1 && event.secondaryColor.x === 0 &&
                event.tertiaryColor.x === 0 && colorDelta.lengthSqr() === 0) {
                thumb = 1;
            }
        }
        export function update() { return props && playback && thumb && thisObject.visible ? 1 : 0; }
    )JS");
    ASSERT_NE(fs, nullptr);

    rt.SetMediaStatus(MediaStatus { .state            = 1,
                                    .title            = "Song"_Str,
                                    .artist           = "Artist"_Str,
                                    .album            = "Album"_Str,
                                    .album_artist     = "Album Artist"_Str,
                                    .art_url          = "/tmp/cover.png"_Str,
                                    .previous_art_url = "/tmp/previous.png"_Str });
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptUserProperty, ScriptedOriginLandsAtCenter) {
    JsRuntime   rt;
    FrameInputs fi {};
    fi.canvas_w = 3840.0f;
    fi.canvas_h = 2160.0f;
    rt.SetFrameInputs(fi);

    owe::Json properties =
        rstd::json::from_str(R"({"x":{"user":"x7","value":0.5},"y":{"user":"y8","value":0.5}})"_str)
            .unwrap();

    auto* fs = rt.MakeFieldScript(
        R"JS(
            'use strict';
            export var scriptProperties = createScriptProperties()
              .addSlider({ name: 'x', label: 'X', value: 0.5, min: 0, max: 1 })
              .addSlider({ name: 'y', label: 'Y', value: 0.5, min: 0, max: 1 })
              .finish();
            export function update(value) {
                value.x = scriptProperties.x * engine.canvasSize.x;
                value.y = scriptProperties.y * engine.canvasSize.y;
                return value;
            }
        )JS"_str,
        "test/workshop_3327_repro"_str,
        FieldKind::Vec3,
        properties,
        owe::IntoJson("1315.0 1419.0 0.0"),
        nullptr);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Vec3());
    const auto& v = fs->last_value().as_Vec3().value;
    EXPECT_NEAR(v.x, 1920.0, 0.5);
    EXPECT_NEAR(v.y, 1080.0, 0.5);
}

TEST(ScriptAnimation, AnimatedRotationPassThroughStaysSynchronized) {
    owe::Scene scene;
    auto       node  = Arc<owe::SceneNode>::make();
    auto       peer  = Arc<owe::SceneNode>::make();
    auto       curve = Arc<owe::SceneAnimationCurve>::make();
    curve->c1.push({ .frame = i32(), .value = 0.0f });
    curve->c1.push({ .frame = i32(1), .value = 2.0f * rstd::f32::consts::PI.to_primitive() });
    auto clip          = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("spin"_str),
        .mode = String::make("loop"_str),
        .fps  = 0.1f,
        .end  = i32(1),
    });
    auto playback      = Arc<owe::SceneAnimationPlayback>::make(clip.clone());
    auto peer_playback = Arc<owe::SceneAnimationPlayback>::make(clip.clone());
    node->SetRotationAnimation({ .curve = curve.clone(), .playback = playback.clone() });
    peer->SetRotationAnimation({ .curve = curve.clone(), .playback = peer_playback.clone() });
    scene.RootMut()->AppendChild(node.clone());
    scene.RootMut()->AppendChild(peer.clone());
    JsRuntime rt;
    auto*     fs = rt.MakeFieldScript(
        "export function update(value) { return value; }"_str,
        "test/animated_rotation_passthrough"_str,
        FieldKind::Vec3,
        owe::MakeObject(),
        owe::IntoJson("0 0 0"),
        ScriptBindingContext::ForLayer(node.as_ptr(), "angles"_str, Some(playback.clone())));
    ASSERT_NE(fs, nullptr);
    auto apply = MakeNodeTransformApply(node.clone(), NodeTransformTarget::Rotation);
    for (double delta : { 0.0, 2.5, 2.5, 2.5 }) {
        scene.Runtime().Advance(rstd::f64(delta));
        scene.TickNodeFieldAnimations();
        rt.TickAll();
        apply->operator()(fs->last_value());
        EXPECT_TRUE(node->Rotation().isApprox(peer->Rotation(), 0.00001f));
    }
    playback->Pause();
    peer_playback->Pause();
    scene.Runtime().Advance(rstd::f64(1.0));
    scene.TickNodeFieldAnimations();
    rt.TickAll();
    apply->operator()(fs->last_value());
    EXPECT_TRUE(node->Rotation().isApprox(peer->Rotation(), 0.00001f));
    playback->Stop();
    peer_playback->Stop();
    scene.TickNodeFieldAnimations();
    rt.TickAll();
    apply->operator()(fs->last_value());
    EXPECT_TRUE(node->Rotation().isZero(0.00001f));
    playback->Play();
    peer_playback->Play();
    scene.Runtime().Advance(rstd::f64(1.0));
    scene.TickNodeFieldAnimations();
    rt.TickAll();
    apply->operator()(fs->last_value());
    EXPECT_TRUE(node->Rotation().isApprox(peer->Rotation(), 0.00001f));
    EXPECT_GT(node->Rotation().y(), 0.0f);
}

TEST(ScriptAnimation, AnimatedValueRefreshPrecedesEventOverrides) {
    auto node  = Arc<owe::SceneNode>::make();
    auto curve = Arc<owe::SceneAnimationCurve>::make();
    curve->c0.push({ .frame = i32(), .value = 0.25f });
    auto clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .fps = 1.0f,
        .end = i32(1),
    });
    auto playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));
    node->SetAlphaAnimation({ .curve = rstd::move(curve), .playback = playback.clone() });
    JsRuntime rt;
    auto*     fs = rt.MakeFieldScript(
        "export function animationEvent(event, value) { return value + 0.5; } "
        "export function update(value) { return value; }"_str,
        "test/animated_value_event"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForLayer(node.as_ptr(), "alpha"_str, Some(playback.clone())));
    ASSERT_NE(fs, nullptr);
    Vec<owe::SceneAnimationEventDispatch> events;
    node->TickFieldAnimations(0.0, events);
    events.push({ .node = node.as_ptr(), .event = { .name = String::make("beat"_str) } });
    rt.TickAll(events.as_slice());
    EXPECT_DOUBLE_EQ(LastScalar(fs), 0.75);
    MakeNodeAlphaApply(node.clone())->operator()(fs->last_value());
    events.clear();
    node->TickFieldAnimations(0.5, events);
    rt.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(fs), 0.25);
}

TEST(SceneAnimationPlayback, SharedFieldBindingsAdvanceOnceAndPreserveEventOrder) {
    owe::Scene scene;
    auto       node = Arc<owe::SceneNode>::make();

    Vec<owe::SceneAnimationEvent> authored_events;
    authored_events.push(
        { .frame = i32(2), .order = usize(1), .name = String::make("second"_str) });
    authored_events.push({ .frame = i32(2), .order = usize(), .name = String::make("first"_str) });
    auto clip = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .events = rstd::move(authored_events),
        .mode   = String::make("loop"_str),
        .fps    = 10.0f,
        .end    = i32(10),
    });

    auto playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip), true);
    node->BindFieldAnimation(String::make("origin"_str), playback.clone());
    node->BindFieldAnimation(String::make("alpha"_str), playback.clone());
    auto peer = Arc<owe::SceneNode>::make();
    peer->BindFieldAnimation(String::make("amount"_str), playback.clone());
    scene.RootMut()->AppendChild(node.clone());
    scene.RootMut()->AppendChild(peer.clone());

    scene.Runtime().Advance(rstd::f64(0.2));
    scene.TickNodeFieldAnimations();
    EXPECT_TRUE(scene.ConsumeAnimationEvents().is_empty());
    EXPECT_EQ(playback->Frame(), i32());

    playback->Play();
    scene.Runtime().Advance(rstd::f64(0.2));
    scene.TickNodeFieldAnimations();
    auto events = scene.ConsumeAnimationEvents();
    ASSERT_EQ(events.len(), usize(2));
    EXPECT_EQ(events[usize()].event.name, "first"_str);
    EXPECT_EQ(events[usize()].event.frame, i32(2));
    EXPECT_EQ(events[usize(1)].event.name, "second"_str);
    EXPECT_EQ(events[usize(1)].event.frame, i32(2));
    EXPECT_EQ(playback->Frame(), i32(2));

    playback->Pause();
    scene.Runtime().Advance(rstd::f64(0.3));
    scene.TickNodeFieldAnimations();
    EXPECT_EQ(playback->Frame(), i32(2));

    playback->SetFrame(i32(4));
    playback->SetRate(2.0f);
    playback->Play();
    scene.Runtime().Advance(rstd::f64(0.1));
    scene.TickNodeFieldAnimations();
    EXPECT_EQ(playback->Frame(), i32(6));

    playback->SetFrame(i32(10));
    scene.Runtime().Advance(rstd::f64(0.1));
    scene.TickNodeFieldAnimations();
    EXPECT_EQ(playback->Frame(), i32(2));
}

TEST(ScriptAnimation, BroadcastsMarkersAndControlsSharedPlayback) {
    owe::SceneNode layer;
    owe::SceneNode other_layer;

    auto clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("main"_str),
        .mode = String::make("loop"_str),
        .fps  = 6.0f,
        .end  = i32(12),
    });
    auto playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));

    auto secondary_clip = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("secondary"_str),
        .mode = String::make("loop"_str),
        .fps  = 8.0f,
        .end  = i32(16),
    });
    auto secondary      = Arc<owe::SceneAnimationPlayback>::make(rstd::move(secondary_clip));
    layer.BindFieldAnimation(String::make("scale"_str), secondary.clone());
    layer.BindFieldAnimation(String::make("origin"_str), playback.clone());

    JsRuntime rt;
    auto*     controller = rt.MakeFieldScript(
        R"JS(
            const animation = thisObject.getAnimation();
            const secondary = thisLayer.getAnimation("secondary");
            export function animationEvent(event, value) {
                return event.name === "beat" ? value + event.frame : -1000;
            }
            export function update(value) {
                animation.setFrame(4);
                animation.rate = 2;
                animation.pause();
                secondary.setFrame(3);
                secondary.pause();
                const metadata = animation.name === "main" && animation.fps === 6 &&
                    animation.frameCount === 12 && animation.duration === 2 &&
                    secondary.name === "secondary" ? 100 : 0;
                return value + animation.getFrame() + animation.rate + secondary.getFrame() + metadata;
            }
        )JS"_str,
        "test/animation_controller"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForLayer(&layer, "origin"_str, Some(playback.clone())));
    auto* peer = rt.MakeFieldScript(
        R"JS(
            export function animationEvent(event) { return event.frame + 1; }
            export function update(value) { return value; }
        )JS"_str,
        "test/animation_peer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &layer);
    auto* unrelated = rt.MakeFieldScript(
        R"JS(
            export function animationEvent() { return 99; }
            export function update(value) { return value; }
        )JS"_str,
        "test/animation_unrelated"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &other_layer);
    ASSERT_NE(controller, nullptr);
    ASSERT_NE(peer, nullptr);
    ASSERT_NE(unrelated, nullptr);

    Vec<owe::SceneAnimationEventDispatch> events;
    events.push(
        { .node  = &layer,
          .event = { .frame = i32(3), .order = usize(), .name = String::make("beat"_str) } });
    rt.TickAll(events.as_slice());

    EXPECT_EQ(LastScalar(controller), 112.0);
    EXPECT_EQ(LastScalar(peer), 4.0);
    EXPECT_EQ(LastScalar(unrelated), 0.0);
    EXPECT_EQ(playback->Frame(), i32(4));
    EXPECT_FLOAT_EQ(playback->Rate(), 2.0f);
    EXPECT_FALSE(playback->IsPlaying());
    EXPECT_EQ(secondary->Frame(), i32(3));
    EXPECT_FALSE(secondary->IsPlaying());
}

TEST(ScriptAnimation, SeparatesLayerAndCurrentPropertyLookup) {
    owe::SceneNode layer;
    auto           clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("layer-track"_str),
        .fps  = 12.0f,
        .end  = i32(24),
    });
    auto           playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));
    layer.BindFieldAnimation(String::make("origin"_str), playback.clone());

    JsRuntime rt;
    auto*     unanimated = rt.MakeFieldScript(
        R"JS(
            const propertyAnimation = thisObject.getAnimation();
            const layerAnimation = thisLayer.getAnimation("layer-track");
            export function update() {
                return thisObject !== thisLayer && propertyAnimation.frameCount === 1 &&
                    layerAnimation.frameCount === 24 ? 1 : 0;
            }
        )JS"_str,
        "test/animation_property_scope"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForLayer(&layer, "alpha"_str));
    ASSERT_NE(unanimated, nullptr);

    owe::SceneMaterial material;
    auto*              material_property = rt.MakeFieldScript(
        R"JS(
            const animation = thisObject.getAnimation();
            export function update() {
                return thisObject !== thisLayer && animation.name === "layer-track" ? 1 : 0;
            }
        )JS"_str,
        "test/animation_material_property_scope"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForMaterial(&layer, &material, "amount"_str, Some(playback.clone())));
    ASSERT_NE(material_property, nullptr);

    auto* scene_property = rt.MakeFieldScript(
        R"JS(
            const animation = thisObject.getAnimation();
            export function update() {
                return thisObject !== thisLayer && animation.name === "layer-track" ? 1 : 0;
            }
        )JS"_str,
        "test/animation_scene_property_scope"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForLayer(nullptr, "camerashake"_str, Some(playback.clone())));
    ASSERT_NE(scene_property, nullptr);

    rt.TickAll();
    EXPECT_EQ(LastScalar(unanimated), 1.0);
    EXPECT_EQ(LastScalar(material_property), 1.0);
    EXPECT_EQ(LastScalar(scene_property), 1.0);
}

TEST(ScriptAnimation, NamedPuppetLayerUsesFieldPlaybackAndSample) {
    auto root = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::SceneNode>::make();
    root->AppendChild(node.clone());
    auto clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("surprise"_str),
        .fps  = 10.0f,
        .end  = i32(10),
    });
    auto playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));
    auto curve    = Arc<owe::SceneAnimationCurve>::make();
    curve->c0.push({ .frame = i32(), .value = 0.0f });
    curve->c0.push({ .frame = i32(10), .value = 1.0f });
    auto layer = Arc<owe::SceneAnimationLayer>::make(String::make("Surprise"_str));
    layer->RegisterFieldAnimation(String::make("blend"_str),
                                  { .curve = rstd::move(curve), .playback = playback.clone() });
    node->RegisterAnimationLayer(layer.clone());

    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            export function update(value) {
                // an animation layer's getAnimation finds the property animations it has
                // (Ocarina of Time: getAnimationLayer("Surprise").getAnimation("surprise").play()
                // hands the ocarina back after a song), and the layer's own getAnimation finds
                // those of its animation layers
                const layer     = thisLayer.getAnimationLayer('Surprise');
                const animation = layer.getAnimation('surprise');
                return value + (animation !== undefined && typeof animation.play === 'function' ? 1 : 0) +
                       (layer.getAnimation('nothing') === undefined ? 10 : 0) +
                       (thisLayer.getAnimation('surprise') !== undefined ? 100 : 0);
            }
        )JS"_str,
        "test/puppet_animation_layer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForAnimationLayer(
            node.as_ptr(), "blend"_str, layer.clone(), Some(playback.clone())));
    ASSERT_NE(script, nullptr);
    rt.SetSceneRoot(root.as_ptr());
    playback->SetFrame(5.0f);
    layer->SampleFields();
    rt.TickAll();
    EXPECT_FLOAT_EQ(layer->Blend(), 0.5f);
    EXPECT_DOUBLE_EQ(LastScalar(script), 111.5);
}

TEST(ScriptAnimation, TimerKeepsCurrentPropertyAnimation) {
    owe::SceneNode layer;
    auto           clip     = Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
        .name = String::make("timer-track"_str),
        .fps  = 10.0f,
        .end  = i32(20),
    });
    auto           playback = Arc<owe::SceneAnimationPlayback>::make(rstd::move(clip));

    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            let observed = 0;
            export function init(value) {
                setTimeout(() => {
                    const animation = thisObject.getAnimation();
                    observed = animation.name === "timer-track" ? animation.frameCount : -1;
                }, 10);
                return value;
            }
            export function update() { return observed; }
        )JS"_str,
        "test/animation_timer_property_scope"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        ScriptBindingContext::ForLayer(&layer, "origin"_str, Some(rstd::move(playback))));
    ASSERT_NE(script, nullptr);
    rt.SetSceneRoot(&layer);

    FrameInputs inputs {};
    inputs.runtime = 0.02f;
    rt.SetFrameInputs(inputs);
    rt.TickAll();
    EXPECT_EQ(LastScalar(script), 20.0);
}

TEST(SceneNodeTrans, SetTranslateRecomputesModelTrans) {
    owe::SceneNode parent;
    parent.SetTranslate({ 100.0f, 200.0f, 0.0f });
    auto child = rstd::sync::Arc<owe::SceneNode>::make();
    child->SetTranslate({ 10.0f, 20.0f, 0.0f });
    parent.AppendChild(child.clone());

    child->UpdateTrans();
    Eigen::Matrix4d m1 = child->ModelTrans();
    EXPECT_DOUBLE_EQ(m1(0, 3), 110.0); // world x
    EXPECT_DOUBLE_EQ(m1(1, 3), 220.0); // world y

    // Mutate the parent and re-read the child without explicit dirty.
    parent.SetTranslate({ 500.0f, 600.0f, 0.0f });
    child->UpdateTrans();
    Eigen::Matrix4d m2 = child->ModelTrans();
    EXPECT_DOUBLE_EQ(m2(0, 3), 510.0);
    EXPECT_DOUBLE_EQ(m2(1, 3), 620.0);
}

TEST(SceneNodeTrans, SetScaleAndRotationMarkDirty) {
    owe::SceneNode n;
    n.UpdateTrans();
    // After first UpdateTrans the cache is clean.
    n.SetScale({ 2.0f, 2.0f, 1.0f });
    n.UpdateTrans();
    Eigen::Matrix4d m = n.ModelTrans();
    EXPECT_DOUBLE_EQ(m(0, 0), 2.0);
    EXPECT_DOUBLE_EQ(m(1, 1), 2.0);
}

TEST(ScriptNodeSize, UnsetFallsBackTo100x100) {
    owe::SceneNode node; // m_size defaults to (0,0)
    JsRuntime      rt;
    FrameInputs    fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() { return thisLayer.size.x + thisLayer.size.y * 1000; }
        )JS"_str,
        "test/node_size_unset"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);

    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 100.0 + 100.0 * 1000);
}

TEST(ScriptTimer, ClearIntervalStops) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/clear_interval",
                         R"JS(
        let n = 0;
        let h = setInterval(() => { n++; }, 100);
        export function update() {
            if (n >= 2) clearInterval(h);
            return n;
        }
    )JS");
    ASSERT_NE(fs, nullptr);

    Tick(rt, 0.25); // fires at 0.1, 0.2 → n=2
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 2.0);

    Tick(rt, 1.50); // would have fired many more, but update cleared it
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 2.0);
}

TEST(ScriptActuator, OwnsMoveOnlyMutableCapture) {
    auto     owner = Box<int>::make(0);
    auto*    count = owner.get();
    Actuator actuator(nullptr, [owner = rstd::move(owner)](const ScriptValue&) mutable {
        ++*owner;
    });
    actuator.apply->operator()(ScriptValue::Empty());
    actuator.apply->operator()(ScriptValue::Empty());
    EXPECT_EQ(*count, 2);
}

TEST(ScriptActuator, DefersActuatorsAddedDuringApply) {
    ScriptScene scene;
    auto*       script =
        MakeProbe(scene.runtime(), "actuator/reentrant", "export function update() { return 1; }");
    ASSERT_NE(script, nullptr);

    int initial_count = 0;
    int added_count   = 0;
    scene.AddActuator({ script, [&](const ScriptValue&) {
                           ++initial_count;
                           if (initial_count != 1) return;
                           for (int i = 0; i < 64; ++i) {
                               scene.AddActuator({ script, [&](const ScriptValue&) {
                                                      ++added_count;
                                                  } });
                           }
                       } });
    scene.Tick(FrameInputs {});
    EXPECT_EQ(initial_count, 1);
    EXPECT_EQ(added_count, 0);
    scene.Tick(FrameInputs {});
    EXPECT_EQ(initial_count, 2);
    EXPECT_EQ(added_count, 64);
}

TEST(ScriptEnumeration, DefersScriptsAddedDuringEnumeration) {
    JsRuntime runtime;
    ASSERT_NE(MakeProbe(runtime, "enumeration/first", "export function update() { return 1; }"),
              nullptr);
    struct State {
        JsRuntime* runtime;
        int        count;
    };
    State state { &runtime, 0 };
    runtime.ForEachScript(
        [](FieldScript*, void* opaque) {
            auto& state = *static_cast<State*>(opaque);
            ++state.count;
            for (int i = 0; i < 64; ++i) {
                auto key = std::to_string(i);
                EXPECT_NE(MakeProbe(*state.runtime,
                                    key.c_str(),
                                    "export function update() { return 2; }"),
                          nullptr);
            }
        },
        &state);
    EXPECT_EQ(state.count, 1);
    state.count = 0;
    runtime.ForEachScript(
        [](FieldScript*, void* opaque) {
            ++static_cast<State*>(opaque)->count;
        },
        &state);
    EXPECT_EQ(state.count, 65);
}

TEST(ScriptSource, AcceptsBorrowedSubstringWithoutTerminator) {
    JsRuntime runtime;
    auto      storage = "export function update() { return 42; }trailing invalid source"_Str;
    auto      source =
        storage.as_str().get(usize(), "export function update() { return 42; }"_str.len()).unwrap();
    auto* script = runtime.MakeFieldScript(
        source, "bounded-source"_str, FieldKind::Scalar, owe::MakeObject(), owe::IntoJson(0));
    ASSERT_NE(script, nullptr);
    runtime.TickAll();
    ASSERT_TRUE(script->last_value().is_Scalar());
    EXPECT_EQ(script->last_value().as_Scalar().value.v, 42.0);
}

namespace
{
struct LayerQueryScene {
    Arc<owe::SceneNode> root  = Arc<owe::SceneNode>::make();
    Arc<owe::SceneNode> first = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "first"_str);
    Arc<owe::SceneNode> nested = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "nested"_str);
    Arc<owe::SceneNode> last = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "0"_str);
    JsRuntime rt;

    LayerQueryScene() {
        first->AppendChild(nested.clone());
        // The parser also attaches internal camera nodes to the scene root.
        root->AppendChild(Arc<owe::SceneNode>::make());
        root->AppendChild(first.clone());
        root->AppendChild(last.clone());
        rt.RegisterInitialLayerConfig(first.as_ptr(), owe::MakeObject());
        rt.RegisterInitialLayerConfig(nested.as_ptr(), owe::MakeObject());
        rt.RegisterInitialLayerConfig(last.as_ptr(), owe::MakeObject());
        rt.SetFrameInputs(FrameInputs {});
        rt.SetSceneRoot(root.as_ptr());
    }
};
} // namespace

TEST(ScriptScene, IndexedLayerQueriesExcludeInternalNodes) {
    LayerQueryScene scene;
    auto*           fs = MakeProbe(scene.rt, "test/indexed_scene_layers", R"JS(
        export function update() {
            const layers = thisScene.enumerateLayers();
            return thisScene.getLayerCount() === 3 && layers.length === 3 &&
                   thisScene.getLayer(0).name === 'first' &&
                   thisScene.getLayer(1).name === 'nested' &&
                   thisScene.getLayer(2).name === '0' &&
                   thisScene.getLayer('0').name === '0';
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, NumericLayerLookupRejectsInvalidIndexes) {
    LayerQueryScene scene;
    auto*           fs = MakeProbe(scene.rt, "test/invalid_layer_indexes", R"JS(
        export function update() {
            return [-1, 3, 0.5, NaN, Infinity, -Infinity, 1e100].every(
                index => thisScene.getLayer(index) === null);
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, LayerQueriesPreserveThisLayerIdentity) {
    LayerQueryScene scene;
    auto*           fs = MakeProbe(scene.rt,
                                   "test/layer_query_identity",
                                   R"JS(
        export function update() {
            const layers = thisScene.enumerateLayers();
            return thisScene.getLayer(0) === thisLayer &&
                   thisScene.getLayer('first') === thisLayer &&
                   layers[0] === thisLayer &&
                   layers.every((layer, index) => thisScene.getLayer(index) === layer);
        }
    )JS",
                                   scene.first.as_ptr());
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, IndexedLayerWritesReachTheSelectedNode) {
    LayerQueryScene scene;
    auto*           fs = MakeProbe(scene.rt, "test/indexed_layer_visibility", R"JS(
        export function update() {
            thisScene.getLayer(1).visible = false;
            return thisScene.getLayerCount();
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 3.0);
    EXPECT_FALSE(scene.nested->Visible());
    EXPECT_TRUE(scene.first->Visible());
    EXPECT_TRUE(scene.last->Visible());
}

TEST(ScriptScene, IndexedQueriesIncludeLayersPendingDeletion) {
    LayerQueryScene scene;
    owe::Scene      owner;
    owner.RootMut()->AppendChild(scene.root.clone());
    scene.rt.SetScene(&owner);
    Vec<Arc<owe::SceneNode>> created;
    scene.rt.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&scene, &created](owe::SceneNode*, LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            auto node = Arc<owe::SceneNode>::make();
            scene.root->AppendChild(node.clone());
            created.push(node.clone());
            return Some(rstd::move(node));
        }));
    auto* fs = MakeProbe(scene.rt,
                         "test/indexed_created_layer",
                         R"JS(
        let result = 0;
        export function init() {
            const asset = engine.registerAsset('models/prism.mdl');
            const layer = thisScene.createLayer(asset);
            if (thisScene.getLayerCount() !== 4 || thisScene.getLayer(3) !== layer) return;
            if (!thisScene.destroyLayer(layer) || !layer.visible) return;
            const replacement = thisScene.createLayer(asset);
            result = replacement !== layer && replacement.visible &&
                     thisScene.getLayerCount() === 5 &&
                     thisScene.enumerateLayers()[3] === layer &&
                     thisScene.enumerateLayers()[4] === replacement;
        }
        export function update() { return result; }
    )JS",
                         scene.first.as_ptr());
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
    EXPECT_EQ(created.len(), usize(2));
    owner.ProcessLayerDeletions();
    EXPECT_EQ(scene.root->GetChildren().len(), usize(4));
}

TEST(ScriptScene, IndexedQueriesFollowLayerSorting) {
    LayerQueryScene scene;
    owe::Scene      owner;
    scene.rt.SetScene(&owner);
    auto* fs = MakeProbe(scene.rt, "test/indexed_sorted_layer", R"JS(
        export function update() {
            const layer = thisScene.getLayer(2);
            thisScene.sortLayer(layer, 0);
            return thisScene.getLayer(0) === layer &&
                   thisScene.enumerateLayers()[0] === layer &&
                   thisScene.getLayerCount() === 3;
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, LayerQueriesFollowSceneRootReplacement) {
    LayerQueryScene scene;
    auto*           before = MakeProbe(scene.rt, "test/layer_before_root_change", R"JS(
        globalThis.oldLayer = thisScene.getLayer(0);
        export function update() { return 1; }
    )JS");
    ASSERT_NE(before, nullptr);
    auto root        = Arc<owe::SceneNode>::make();
    auto replacement = Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(),
                                                 Eigen::Vector3f::Ones(),
                                                 Eigen::Vector3f::Zero(),
                                                 "replacement"_str);
    root->AppendChild(replacement.clone());
    scene.rt.RegisterInitialLayerConfig(replacement.as_ptr(), owe::MakeObject());
    scene.rt.SetSceneRoot(root.as_ptr());
    auto* after = MakeProbe(scene.rt,
                            "test/layer_after_root_change",
                            R"JS(
        export function update() {
            return thisScene.getLayerCount() === 1 &&
                   thisScene.getLayer(0).name === 'replacement' &&
                   thisScene.getLayer(0) === thisLayer &&
                   thisScene.getLayer(0) !== globalThis.oldLayer;
        }
    )JS",
                            replacement.as_ptr());
    ASSERT_NE(after, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(after), 1.0);
}

TEST(ScriptScene, EmptySceneHasNoIndexedLayers) {
    auto      root = Arc<owe::SceneNode>::make();
    JsRuntime rt;
    rt.SetFrameInputs(FrameInputs {});
    rt.SetSceneRoot(root.as_ptr());
    auto* fs = MakeProbe(rt, "test/empty_scene_layers", R"JS(
        export function update() {
            return thisScene.getLayerCount() === 0 &&
                   thisScene.enumerateLayers().length === 0 &&
                   thisScene.getLayer(0) === null;
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, UnboundSceneLayerQueriesUseEmptyDefaults) {
    JsRuntime rt;
    rt.SetFrameInputs(FrameInputs {});
    auto* fs = MakeProbe(rt, "test/unbound_scene_layers", R"JS(
        const count = thisScene.getLayerCount();
        export function update() {
            return count === 0 && thisScene.enumerateLayers().length === 0 &&
                   thisScene.getLayer(0) === null && thisScene.getLayer('future') !== null;
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, SceneRootReplacementPreservesRetainedLayerIdentity) {
    LayerQueryScene scene;
    auto*           fs = MakeProbe(scene.rt,
                                   "test/retained_layer_identity",
                                   R"JS(
        globalThis.retainedLayer = thisScene.getLayer(0);
        export function update() {
            return thisScene.getLayerCount() === 2 &&
                   thisScene.getLayer(0) === globalThis.retainedLayer &&
                   thisScene.getLayer(0) === thisLayer;
        }
    )JS",
                                   scene.first.as_ptr());
    ASSERT_NE(fs, nullptr);
    auto root = Arc<owe::SceneNode>::make();
    ASSERT_TRUE(scene.root->RemoveChild(*scene.first));
    root->AppendChild(scene.first.clone());
    scene.rt.SetSceneRoot(root.as_ptr());
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, InvalidatedLayerHandlesDoNotReviveOnPointerReuse) {
    auto root = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 7.0f, 0.0f, 0.0f },
                                          Eigen::Vector3f::Ones(),
                                          Eigen::Vector3f::Zero(),
                                          "victim"_str);
    root->AppendChild(node.clone());
    JsRuntime runtime;
    auto*     owner = MakeProbe(runtime,
                                "test/invalidated_layer_owner",
                                R"JS(
        export function init() { globalThis.oldObject = thisObject; }
        export function update() { return 1; }
    )JS",
                                node.as_ptr());
    ASSERT_NE(owner, nullptr);
    auto* observer = MakeProbe(runtime, "test/invalidated_layer_observer", R"JS(
        let saved;
        export function init() { saved = thisScene.getLayer('victim'); }
        export function update() {
            return saved.origin.x + globalThis.oldObject.origin.x * 10 +
                   thisScene.getLayer('victim').origin.x * 100;
        }
    )JS");
    ASSERT_NE(observer, nullptr);
    runtime.SetSceneRoot(root.as_ptr());
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(observer), 777.0);

    runtime.InvalidateLayer(*node);
    EXPECT_FALSE(owner->alive());
    ASSERT_TRUE(root->RemoveChild(*node));
    root->AppendChild(node.clone());
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(observer), 700.0);
}

TEST(ScriptScene, SceneRootReplacementInvalidatesRemovedLayerScriptsAndHandles) {
    auto         next_root = Arc<owe::SceneNode>::make();
    JsRuntime    runtime;
    FieldScript* observer = nullptr;
    {
        auto root = Arc<owe::SceneNode>::make();
        auto node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 7.0f, 0.0f, 0.0f },
                                              Eigen::Vector3f::Ones(),
                                              Eigen::Vector3f::Zero(),
                                              "old"_str);
        root->AppendChild(node.clone());
        runtime.SetSceneRoot(root.as_ptr());
        auto* owner = MakeProbe(runtime,
                                "test/replaced_root_old_owner",
                                "export function update() { return thisLayer.origin.x; }",
                                node.as_ptr());
        ASSERT_NE(owner, nullptr);
        observer = MakeProbe(runtime, "test/replaced_root_old_reference", R"JS(
            let saved = thisScene.getLayer('old');
            export function update() { return saved.origin.x; }
        )JS");
        ASSERT_NE(observer, nullptr);
        runtime.TickAll();
        EXPECT_DOUBLE_EQ(LastScalar(observer), 7.0);
        runtime.SetSceneRoot(next_root.as_ptr());
        EXPECT_FALSE(owner->alive());
    }
    runtime.TickAll();
    EXPECT_DOUBLE_EQ(LastScalar(observer), 0.0);
}

TEST(ScriptScene, CreatingFirstDynamicLayerPreservesStandaloneTreeQueries) {
    auto root     = Arc<owe::SceneNode>::make();
    auto existing = Arc<owe::SceneNode>::make(
        Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero(), "existing"_str);
    root->AppendChild(existing.clone());
    Vec<Arc<owe::SceneNode>> created;
    JsRuntime                rt;
    rt.SetFrameInputs(FrameInputs {});
    rt.SetSceneRoot(root.as_ptr());
    rt.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&root, &created](owe::SceneNode*, LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            auto node = Arc<owe::SceneNode>::make();
            root->AppendChild(node.clone());
            created.push(node.clone());
            return Some(rstd::move(node));
        }));
    auto* fs = MakeProbe(rt,
                         "test/first_dynamic_layer_membership",
                         R"JS(
        let result = 0;
        export function init() {
            const existing = thisScene.getLayer(0);
            if (thisScene.getLayerCount() !== 1 || existing.name !== 'existing') return;
            const created = thisScene.createLayer('models/prism.mdl');
            result = thisScene.getLayerCount() === 2 &&
                     thisScene.getLayer(0) === existing &&
                     thisScene.getLayer(1) === created &&
                     thisScene.enumerateLayers().length === 2;
        }
        export function update() { return result; }
    )JS",
                         existing.as_ptr());
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
    EXPECT_EQ(root->GetChildren().len(), usize(2));
}

TEST(ScriptScene, EmptyRegisteredLayerSetDoesNotExposeInternalNodes) {
    LayerQueryScene scene;
    auto            root = Arc<owe::SceneNode>::make();
    root->AppendChild(Arc<owe::SceneNode>::make());
    scene.rt.SetSceneRoot(root.as_ptr());
    auto* fs = MakeProbe(scene.rt, "test/empty_registered_layer_membership", R"JS(
        export function update() {
            return thisScene.getLayerCount() === 0 &&
                   thisScene.enumerateLayers().length === 0 &&
                   thisScene.getLayer(0) === null;
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, LayerListIncludesExcludesInternalNodesAndRoot) {
    LayerQueryScene scene;
    auto*           fs = MakeProbe(scene.rt, "test/filtered_layer_membership", R"JS(
        export function update() {
            const layers = thisScene.enumerateLayers();
            const camera = thisScene.getChildren()[0];
            return layers.includes(thisScene.getLayer(0)) &&
                   !layers.includes(camera) && !layers.includes(thisScene);
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
}

TEST(ScriptScene, CreatedLayerIsQueryableDuringNestedScriptInitialization) {
    LayerQueryScene          scene;
    Vec<Arc<owe::SceneNode>> created;
    FieldScript*             nested = nullptr;
    scene.rt.SetLayerFactory(JsRuntime::LayerFactory::make(
        [&scene, &created, &nested](owe::SceneNode*,
                                    LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
            auto node = Arc<owe::SceneNode>::make();
            scene.root->AppendChild(node.clone());
            created.push(node.clone());
            nested = MakeProbe(scene.rt,
                               "test/created_layer_nested_init",
                               R"JS(
                const topLevelVisible = thisScene.getLayerCount() === 4 &&
                                        thisScene.getLayer(3) === thisLayer;
                let result = 0;
                export function init() {
                    result = topLevelVisible && thisScene.getLayerCount() === 4 &&
                             thisScene.getLayer(3) === thisLayer &&
                             thisScene.enumerateLayers().includes(thisLayer);
                }
                export function update() { return result; }
            )JS",
                               node.as_ptr());
            return Some(rstd::move(node));
        }));
    auto* caller = MakeProbe(scene.rt,
                             "test/created_layer_caller",
                             R"JS(
        export function init() { thisScene.createLayer('models/prism.mdl'); }
        export function update() { return 1; }
    )JS",
                             scene.first.as_ptr());
    ASSERT_NE(caller, nullptr);
    ASSERT_NE(nested, nullptr);
    scene.rt.TickAll();
    EXPECT_EQ(LastScalar(nested), 1.0);
    EXPECT_EQ(created.len(), usize(1));
}

TEST(ScriptVector, StringsAndShorterOperandsBehaveAsInWallpaperEngine) {
    // Measured in Wallpaper Engine: vectors are built from "x y z" strings; the
    // arguments after a vector are ignored; and arithmetic with a shorter vector
    // leaves the components it lacks as they are.
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            const same = (v, ...c) => c.every((x, i) => v[['x', 'y', 'z', 'w'][i]] === x);
            const checks = [
                ['string3', () => same(new Vec3('600 900 0'), 600, 900, 0)],
                ['string2', () => same(new Vec2('3 4'), 3, 4)],
                ['string4', () => same(new Vec4('1 2 3 4'), 1, 2, 3, 4)],
                ['vec2then', () => same(new Vec4(new Vec2(1, 2), 3, 4), 1, 2, 0, 0)],
                ['vec2z', () => same(new Vec3(new Vec2(1, 2), 7), 1, 2, 0)],
                ['add', () => same(new Vec3(500, 500, 0).add(new Vec2(100, 0)), 600, 500, 0)],
                ['subtract', () => same(new Vec3(5, 5, 5).subtract(new Vec2(1, 1)), 4, 4, 5)],
                ['multiply', () => same(new Vec3(5, 5, 5).multiply(new Vec2(2, 2)), 10, 10, 5)],
                ['divide', () => same(new Vec3(5, 5, 10).divide(new Vec2(1, 1)), 5, 5, 10)],
                ['vec4', () => same(new Vec4(1, 2, 3, 4).multiply(new Vec3(2, 2, 2)), 2, 4, 6, 4)],
            ];
            const failed = checks.filter(([name, check]) => {
                try { return check() !== true; } catch (e) { return true; }
            }).map(([name]) => name);
            export function update() { return failed.join(' '); }
        )JS"_str,
        "test/vector_operands"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(script, nullptr);

    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_String());
    const auto failed = script->last_value().as_String().value.s.as_str();
    EXPECT_EQ(failed, ""_str) << "failed: " << rstd::cppstd::as_string_view(failed);
}

TEST(ScriptVector, MethodsFollowTheSceneScriptReference) {
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            function near(a, b, e) { return Math.abs(a - b) < (e === undefined ? 1e-4 : e); }
            function nearV(v, ...c) {
                const k = [v.x, v.y, v.z, v.w];
                return c.every((x, i) => near(k[i], x));
            }
            const checks = [
                ["Vec.dot", () => { return (typeof new Vec3(1, 2, 3).dot(new Vec3(4, 5, 6)) === 'number' && new Vec3(1, 2, 3).dot(new Vec3(4, 5, 6)) === 32 && new Vec2(1, 2).dot(new Vec2(3, 4)) === 11); }],
                ["Vec.cross", () => { return (nearV(new Vec3(1, 0, 0).cross(new Vec3(0, 1, 0)), 0, 0, 1) && nearV(new Vec3(0, 0, -1).cross(new Vec3(0, 1, 0)), 1, 0, 0)); }],
                ["Vec.length", () => { return (new Vec3(3, 4, 0).length() === 5 && new Vec3(1, 2, 2).lengthSqr() === 9 && new Vec2(3, 4).length() === 5); }],
                ["Vec.normalize", () => { return (nearV(new Vec3(0, 0, -5).normalize(), 0, 0, -1) && nearV(new Vec2(3, 4).normalize(), 0.6, 0.8)); }],
                ["Vec.subtract", () => { return (nearV(new Vec3(5, 5, 5).subtract(new Vec3(1, 2, 3)), 4, 3, 2) && nearV(new Vec2(5, 5).subtract(1), 4, 4)); }],
                ["Vec.divide", () => { return (nearV(new Vec3(8, 6, 4).divide(new Vec3(2, 3, 4)), 4, 2, 1)); }],
                ["Vec.minMax", () => { return (nearV(new Vec3(1, 5, 3).min(new Vec3(2, 2, 2)), 1, 2, 2) && nearV(new Vec3(1, 5, 3).max(new Vec3(2, 2, 2)), 2, 5, 3)); }],
                ["Vec.rounding", () => { return (nearV(new Vec3(-1.5, 2.4, 2.6).abs(), 1.5, 2.4, 2.6) && nearV(new Vec3(-1.5, 0, 2).sign(), -1, 0, 1) && nearV(new Vec3(1.4, 1.6, -1.4).round(), 1, 2, -1) && nearV(new Vec3(1.5, -1.5, 2).floor(), 1, -2, 2) && nearV(new Vec3(1.5, -1.5, 2).ceil(), 2, -1, 2)); }],
                ["Vec.mix", () => { return (nearV(new Vec3(0, 0, 0).mix(new Vec3(10, 20, 30), 0.5), 5, 10, 15)); }],
                ["Vec.equalsCopy", () => { return (new Vec3(1, 2, 3).equals(new Vec3(1, 2, 3)) && !new Vec3(1, 2, 3).equals(new Vec3(1, 2, 4)) && nearV(new Vec3(1, 2, 3).copy(), 1, 2, 3)); }],
                ["Vec2.distance", () => { return (new Vec2(0, 0).distance(new Vec2(3, 4)) === 5); }],
                ["Vec2.distanceSqr", () => { return (new Vec2(0, 0).distanceSqr(new Vec2(3, 4)) === 25); }],
                ["Vec2.isFinite", () => { return (new Vec2(1, 2).isFinite() === true && new Vec2(1, Infinity).isFinite() === false); }],
                ["Vec2.negate", () => { return (nearV(new Vec2(1, -2).negate(), -1, 2)); }],
                ["Vec2.reflect", () => { return (nearV(new Vec2(1, -1).reflect(new Vec2(0, 1)), 1, 1)); }],
                ["Vec2.perpendicular", () => { return (nearV(new Vec2(1, 0).perpendicular(), 0, -1) && nearV(new Vec2(1, 2).perpendicular(), 2, -1)); }],
                ["Vec2.project", () => { return (nearV(new Vec2(2, 2).project(new Vec2(1, 0)), 2, 0)); }],
                ["Vec2.angle", () => { return (near(new Vec2(0, 1).angle(), 90)); }],
                ["Vec2.angleBetween", () => { return (near(new Vec2(1, 0).angleBetween(new Vec2(0, 1)), 90) && near(new Vec2(0, 1).angleBetween(new Vec2(1, 0)), -90)); }],
                ["Vec2.rotate", () => { return (nearV(new Vec2(1, 0).rotate(90), 0, 1)); }],
                ["Vec2.mix.vector", () => { return (nearV(new Vec2(0, 0).mix(new Vec2(10, 10), new Vec2(0.5, 1)), 5, 10)); }],
                ["Vec2.mix.number", () => { return (nearV(new Vec2(0, 0).mix(new Vec2(10, 10), 0.5), 5, 5)); }],
                ["Vec2.clamp", () => { return (nearV(new Vec2(-1, 5).clamp(0, 2), 0, 2) && nearV(new Vec2(-1, 5).clamp(new Vec2(0, 0), new Vec2(1, 9)), 0, 5)); }],
                ["Vec2.fract", () => { return (nearV(new Vec2(1.25, -0.25).fract(), 0.25, 0.75)); }],
                ["Vec2.mod", () => { return (nearV(new Vec2(5.5, -1).mod(2), 1.5, 1) && nearV(new Vec2(5, 5).mod(new Vec2(2, 3)), 1, 2)); }],
                ["Vec2.step", () => { return (nearV(new Vec2(0.2, 0.8).step(0.5), 0, 1)); }],
                ["Vec2.smoothStep", () => { return (nearV(new Vec2(0.5, 2).smoothStep(0, 1), 0.5, 1)); }],
                ["Vec2.ctor.empty", () => { return (nearV(new Vec2(), 0, 0)); }],
                ["Vec2.ctor.number", () => { return (nearV(new Vec2(4), 4, 4)); }],
                ["Vec2.ctor.xy", () => { return (nearV(new Vec2(1, 2), 1, 2)); }],
                ["Vec2.ctor.vec3", () => { return (nearV(new Vec2(new Vec3(1, 2, 3)), 1, 2)); }],
                ["Vec2.arithmetic", () => { return (nearV(new Vec2(1, 2).add(1), 2, 3) && nearV(new Vec2(1, 2).multiply(new Vec2(2, 3)), 2, 6) && nearV(new Vec2(4, 6).divide(2), 2, 3)); }],
                ["Vec3.distance", () => { return (new Vec3(1, 1, 1).distance(new Vec3(1, 1, 4)) === 3 && new Vec3(1, 1, 1).distanceSqr(new Vec3(1, 1, 4)) === 9); }],
                ["Vec3.isFinite", () => { return (new Vec3(1, 2, 3).isFinite() && !new Vec3(NaN, 0, 0).isFinite()); }],
                ["Vec3.negate", () => { return (nearV(new Vec3(1, -2, 3).negate(), -1, 2, -3)); }],
                ["Vec3.reflect", () => { return (nearV(new Vec3(1, -1, 0).reflect(new Vec3(0, 1, 0)), 1, 1, 0)); }],
                ["Vec3.refract", () => { return (nearV(new Vec3(0, -1, 0).refract(new Vec3(0, 1, 0), 1), 0, -1, 0) && nearV(new Vec3(0.9, -0.1, 0).normalize().refract(new Vec3(0, 1, 0), 1.5), 0, 0, 0)); }],
                ["Vec3.project", () => { return (nearV(new Vec3(2, 3, 4).project(new Vec3(0, 0, 1)), 0, 0, 4)); }],
                ["Vec3.angleBetween", () => { return (near(new Vec3(1, 0, 0).angleBetween(new Vec3(0, 1, 0)), 90) && near(new Vec3(1, 0, 0).angleBetween(new Vec3(-1, 0, 0)), 180)); }],
                ["Vec3.fromSpherical", () => { return (nearV(Vec3.fromSpherical(2, 90, 0), 2, 0, 0) && nearV(Vec3.fromSpherical(3, 0, 0), 0, 3, 0) && nearV(Vec3.fromSpherical(1, 90, 90), 0, 0, 1)); }],
                ["Vec3.toSpherical", () => { const s = new Vec3(0, 0, 5).toSpherical(); return nearV(s, 5, 90, 90); }],
                ["Vec3.mix.vector", () => { return (nearV(new Vec3(0, 0, 0).mix(new Vec3(10, 10, 10), new Vec3(0.5, 1, 0)), 5, 10, 0)); }],
                ["Vec3.clamp", () => { return (nearV(new Vec3(-1, 5, 1).clamp(0, 2), 0, 2, 1)); }],
                ["Vec3.fract", () => { return (nearV(new Vec3(1.5, 2.25, -0.5).fract(), 0.5, 0.25, 0.5)); }],
                ["Vec3.mod", () => { return (nearV(new Vec3(5, 5, 5).mod(new Vec3(2, 3, 4)), 1, 2, 1)); }],
                ["Vec3.step", () => { return (nearV(new Vec3(0.2, 0.8, 0.5).step(0.5), 0, 1, 1)); }],
                ["Vec3.smoothStep", () => { return (nearV(new Vec3(0, 0.5, 1).smoothStep(0, 1), 0, 0.5, 1)); }],
                ["Vec3.ctor.number", () => { return (nearV(new Vec3(7), 7, 7, 7)); }],
                ["Vec3.ctor.xy", () => { return (nearV(new Vec3(1, 2), 1, 2, 0)); }],
                ["Vec3.ctor.vec2", () => { return (nearV(new Vec3(new Vec2(1, 2)), 1, 2, 0)); }],
                ["Vec4.methods", () => { return (nearV(new Vec4(1, 2, 3, 4).negate(), -1, -2, -3, -4) && near(new Vec4(0, 0, 0, 0).distance(new Vec4(1, 2, 2, 0)), 3) && nearV(new Vec4(-1, 5, 1, 9).clamp(0, 2), 0, 2, 1, 2)); }],
                ["Vec4.ctor.vec3", () => { return (nearV(new Vec4(new Vec3(1, 2, 3)), 1, 2, 3, 0)); }],
            ];
            const failed = checks.filter(([name, check]) => {
                try { return check() !== true; } catch (e) { return true; }
            }).map(([name]) => name);
            export function update() { return failed.join(' '); }
        )JS"_str,
        "test/vector_methods"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(script, nullptr);

    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_String());
    const auto failed = script->last_value().as_String().value.s.as_str();
    EXPECT_EQ(failed, ""_str) << "failed: " << rstd::cppstd::as_string_view(failed);
}

TEST(ScriptAnimation, AnAnglesScriptReturningANumberTurnsEveryAxisByThatManyRadians) {
    // Wallpaper Engine spreads a number returned for angles over x, y and z and takes it as
    // radians, not the degrees a vector is in (script-return-type: its 200 px square returning 30
    // covers exactly the area (30, 30, 30) radians gives)
    auto      node = Arc<owe::SceneNode>::make();
    JsRuntime rt;
    auto*     fs =
        rt.MakeFieldScript("export function update(value) { return 30; }"_str,
                           "test/angles_number"_str,
                           FieldKind::Vec3,
                           owe::MakeObject(),
                           owe::IntoJson("0 0 0"),
                           ScriptBindingContext::ForLayer(node.as_ptr(), "angles"_str, None()));
    ASSERT_NE(fs, nullptr);
    auto apply = MakeNodeTransformApply(node.clone(), NodeTransformTarget::Rotation);
    rt.TickAll();
    apply->operator()(fs->last_value());
    EXPECT_TRUE(node->Rotation().isApprox(Eigen::Vector3f(30.0f, 30.0f, 30.0f), 0.0001f));
}

TEST(ScriptMatrices, Mat3AndMat4FollowTheSceneScriptReference) {
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            function near(a, b, e) { return Math.abs(a - b) < (e === undefined ? 1e-4 : e); }
            function nearV(v, ...c) {
                const k = [v.x, v.y, v.z, v.w];
                return c.every((x, i) => near(k[i], x));
            }
            function nearM(m, ...c) {
                return c.length === m.m.length && c.every((x, i) => near(m.m[i], x));
            }
            const checks = [
                ["Mat4.identity", () => { return (nearM(new Mat4(), 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1) && nearM(Mat4.identity(), 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1)); }],
                ["Mat4.fromTranslation", () => { return (nearV(Mat4.fromTranslation(new Vec3(1, 2, 3)).transformPoint(new Vec3(1, 1, 1)), 2, 3, 4) && nearV(Mat4.fromTranslation(new Vec2(1, 2)).translation(), 1, 2, 0)); }],
                ["Mat4.fromScale", () => { return (nearV(Mat4.fromScale(2).transformPoint(new Vec3(1, 2, 3)), 2, 4, 6) && nearV(Mat4.fromScale(new Vec3(1, 2, 3)).transformPoint(new Vec3(1, 1, 1)), 1, 2, 3)); }],
                ["Mat4.fromRotation", () => { return (nearV(Mat4.fromRotation(90, new Vec3(0, 0, 1)).transformDirection(new Vec3(1, 0, 0)), 0, 1, 0)); }],
                ["Mat4.fromEuler", () => { return (nearV(Mat4.fromEuler(0, 0, 90).transformDirection(new Vec3(1, 0, 0)), 0, 1, 0) && nearV(Mat4.fromEuler(new Vec3(0, 90, 0)).transformDirection(new Vec3(0, 0, 1)), 1, 0, 0) && nearV(Mat4.fromEuler(90, 0, 0).transformDirection(new Vec3(0, 1, 0)), 0, 0, 1)); }],
                ["Mat4.fromBasis", () => { return (nearV(Mat4.fromBasis(new Vec3(0, 1, 0), new Vec3(-1, 0, 0), new Vec3(0, 0, 1)).transformDirection(new Vec3(1, 0, 0)), 0, 1, 0)); }],
                ["Mat4.lookAt", () => { const v = Mat4.lookAt(new Vec3(0, 0, 5), new Vec3(0, 0, 0), new Vec3(0, 1, 0)); return nearV(v.transformPoint(new Vec3(0, 0, 5)), 0, 0, 0) && nearV(v.transformPoint(new Vec3(0, 0, 0)), 0, 0, -5); }],
                ["Mat4.compose", () => { return (nearV(Mat4.compose(new Vec3(10, 0, 0), new Vec3(0, 0, 90), new Vec3(2, 2, 2)).transformPoint(new Vec3(1, 0, 0)), 10, 2, 0)); }],
                ["Mat4.decompose", () => { const d = Mat4.compose(new Vec3(1, 2, 3), new Vec3(10, 20, 30), new Vec3(2, 3, 4)).decompose(); return nearV(d.translation, 1, 2, 3) && nearV(d.rotation, 10, 20, 30) && nearV(d.scale, 2, 3, 4); }],
                ["Mat4.extractEuler", () => { return (nearV(Mat4.fromEuler(10, 20, 30).extractEuler(), 10, 20, 30)); }],
                ["Mat4.translation.set", () => { const m = new Mat4(); m.translation(new Vec3(4, 5, 6)); return nearV(m.translation(), 4, 5, 6); }],
                ["Mat4.axes", () => { const m = Mat4.fromEuler(0, 0, 90); return nearV(m.right(), 0, 1, 0) && nearV(m.up(), -1, 0, 0) && nearV(m.forward(), 0, 0, 1); }],
                ["Mat4.multiply.matrix", () => { return (nearV(Mat4.fromTranslation(new Vec3(1, 0, 0)).multiply(Mat4.fromScale(2)).transformPoint(new Vec3(1, 0, 0)), 3, 0, 0)); }],
                ["Mat4.multiply.vec4", () => { const r = Mat4.fromTranslation(new Vec3(1, 2, 3)).multiply(new Vec4(1, 1, 1, 1)); return nearV(r, 2, 3, 4, 1); }],
                ["Mat4.multiply.scalar", () => { return (nearM(Mat4.identity().multiply(2), 2,0,0,0, 0,2,0,0, 0,0,2,0, 0,0,0,2)); }],
                ["Mat4.addSubtract", () => { return (nearM(Mat4.identity().add(Mat4.identity()), 2,0,0,0, 0,2,0,0, 0,0,2,0, 0,0,0,2) && nearM(Mat4.identity().subtract(Mat4.identity()), 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0)); }],
                ["Mat4.rightMultiplies", () => { return (nearV(Mat4.fromScale(2).translate(new Vec3(1, 0, 0)).translation(), 2, 0, 0) && nearV(Mat4.fromTranslation(new Vec3(1, 0, 0)).scale(2).transformPoint(new Vec3(1, 0, 0)), 3, 0, 0) && nearV(new Mat4().rotate(90, new Vec3(0, 0, 1)).transformDirection(new Vec3(1, 0, 0)), 0, 1, 0)); }],
                ["Mat4.transpose", () => { return (nearM(Mat4.fromTranslation(new Vec3(1, 2, 3)).transpose(), 1,0,0,1, 0,1,0,2, 0,0,1,3, 0,0,0,1)); }],
                ["Mat4.inverse", () => { const m = Mat4.compose(new Vec3(1, 2, 3), new Vec3(10, 20, 30), new Vec3(2, 3, 4)); return m.multiply(m.inverse()).equals(Mat4.identity()); }],
                ["Mat4.determinant", () => { return (near(Mat4.fromScale(new Vec3(2, 3, 4)).determinant(), 24)); }],
                ["Mat4.normalMatrix", () => { const n = Mat4.fromScale(new Vec3(2, 1, 1)).normalMatrix(); return n.m.length === 9 && near(n.m[0], 0.5) && near(n.m[4], 1); }],
                ["Mat4.copyEquals", () => { const a = Mat4.fromScale(2); const b = a.copy(); b.m[0] = 5; return a.m[0] === 2 && !a.equals(b) && a.equals(a.copy()); }],
                ["Mat4.toString", () => { return (typeof Mat4.identity().toString() === 'string' && Mat4.identity().toString().split(' ').length === 16); }],
                ["Mat3.identity", () => { return (nearM(new Mat3(), 1,0,0, 0,1,0, 0,0,1) && nearM(Mat3.identity(), 1,0,0, 0,1,0, 0,0,1)); }],
                ["Mat3.fromTranslation", () => { return (nearV(Mat3.fromTranslation(new Vec2(1, 2)).transformPoint(new Vec2(1, 1)), 2, 3) && nearV(Mat3.fromTranslation(new Vec2(1, 2)).transformDirection(new Vec2(1, 1)), 1, 1)); }],
                ["Mat3.fromScale", () => { return (nearV(Mat3.fromScale(2).transformPoint(new Vec2(1, 2)), 2, 4) && nearV(Mat3.fromScale(new Vec2(2, 3)).transformPoint(new Vec2(1, 1)), 2, 3)); }],
                ["Mat3.fromRotation", () => { return (nearV(Mat3.fromRotation(90).transformDirection(new Vec2(1, 0)), 0, 1) && near(Mat3.fromRotation(90).angle(), 180)); }],
                ["Mat3.fromBasis", () => { return (nearV(Mat3.fromBasis(new Vec2(0, 1), new Vec2(-1, 0)).transformDirection(new Vec2(1, 0)), 0, 1)); }],
                ["Mat3.fromMat4", () => { return (nearV(Mat3.fromMat4(Mat4.fromEuler(0, 0, 90)).transformDirection(new Vec2(1, 0)), 0, 1)); }],
                ["Mat3.compose", () => { return (nearV(Mat3.compose(new Vec2(10, 0), 90, new Vec2(2, 2)).transformPoint(new Vec2(1, 0)), 10, 2)); }],
                ["Mat3.decompose", () => { const d = Mat3.compose(new Vec2(1, 2), 30, new Vec2(2, 3)).decompose(); return nearV(d.translation, 1, 2) && near(d.rotation, 30) && nearV(d.scale, 2, 3); }],
                ["Mat3.translation.set", () => { const m = new Mat3(); m.translation(new Vec2(4, 5)); return nearV(m.translation(), 4, 5); }],
                ["Mat3.multiply", () => { return (nearV(Mat3.fromTranslation(new Vec2(1, 0)).multiply(Mat3.fromScale(2)).transformPoint(new Vec2(1, 0)), 3, 0) && nearV(Mat3.fromTranslation(new Vec2(1, 2)).multiply(new Vec3(1, 1, 1)), 2, 3, 1) && nearM(Mat3.identity().multiply(2), 2,0,0, 0,2,0, 0,0,2)); }],
                ["Mat3.rightMultiplies", () => { return (nearV(Mat3.fromScale(2).translate(new Vec2(1, 0)).translation(), 2, 0) && nearV(new Mat3().rotate(90).transformDirection(new Vec2(1, 0)), 0, 1) && nearV(Mat3.fromTranslation(new Vec2(1, 0)).scale(2).transformPoint(new Vec2(1, 0)), 3, 0)); }],
                ["Mat3.inverseTranspose", () => { const m = Mat3.compose(new Vec2(1, 2), 30, new Vec2(2, 3)); return m.multiply(m.inverse()).equals(Mat3.identity()) && near(Mat3.fromScale(new Vec2(2, 3)).determinant(), 6) && nearM(Mat3.fromTranslation(new Vec2(1, 2)).transpose(), 1,0,1, 0,1,2, 0,0,1); }],
                ["Mat3.addSubtractCopy", () => { return (nearM(Mat3.identity().add(Mat3.identity()), 2,0,0, 0,2,0, 0,0,2) && nearM(Mat3.identity().subtract(Mat3.identity()), 0,0,0, 0,0,0, 0,0,0) && Mat3.identity().copy().equals(Mat3.identity())); }],
                ["Mat3.toString", () => { return (Mat3.identity().toString().split(' ').length === 9); }],
            ];
            const failed = checks.filter(([name, check]) => {
                try { return check() !== true; } catch (e) { return true; }
            }).map(([name]) => name);
            export function update() { return failed.join(' '); }
        )JS"_str,
        "test/matrices"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(script, nullptr);

    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_String());
    const auto failed = script->last_value().as_String().value.s.as_str();
    EXPECT_EQ(failed, ""_str) << "failed: " << rstd::cppstd::as_string_view(failed);
}

// Where Wallpaper Engine's scripts (measured in the VM with the script-math-probe wallpaper) differ from the documentation: a zero vector normalizes to NaN, equals() with nothing
// or a vector of another size is false, a Vec2's perpendicular is (y, -x), Mat3's angle is atan2(m0, -m1), its right,
// up and forward are the first three rows of m, and every vector and matrix has toConfigString.
TEST(ScriptVector, ZeroNormalizeEqualsAndConfigStringAsWallpaperEngine) {
    JsRuntime rt;
    auto*     script = rt.MakeFieldScript(
        R"JS(
            const f = (v) => '(' + [v.x, v.y, v.z, v.w].filter((c) => c !== undefined).map((c) => Number.isNaN(c) ? 'NaN' : c).join(',') + ')';
            const checks = [
                ["Vec2.normalize.zero", () => f(new Vec2(0, 0).normalize()) === '(NaN,NaN)'],
                ["Vec3.normalize.zero", () => f(new Vec3(0, 0, 0).normalize()) === '(NaN,NaN,NaN)'],
                ["Vec4.normalize.zero", () => f(new Vec4(0, 0, 0, 0).normalize()) === '(NaN,NaN,NaN,NaN)'],
                ["Vec2.perpendicular", () => f(new Vec2(1, 2).perpendicular()) === '(2,-1)'],
                ["equals.noArgument", () => new Vec2(1, 2).equals() === false && new Vec3(1, 2, 3).equals() === false && new Vec4(1, 2, 3, 4).equals() === false],
                ["equals.otherSize", () => new Vec2(1, 2).equals(new Vec3(1, 2, 3)) === false && new Vec3(1, 1, 1).equals(1) === false],
                ["equals.same", () => new Vec2(1, 2).equals(new Vec2(1, 2)) && new Vec4(1, 2, 3, 4).equals(new Vec4(1, 2, 3, 4))],
                ["Vec.toConfigString", () => new Vec2(1, 2).toConfigString() === '1 2' && new Vec3(1, 2, 3).toConfigString() === '1 2 3' && new Vec4(1, 2, 3, 4).toConfigString() === '1 2 3 4'],
                ["Mat3.axes", () => { const m = new Mat3([1, 2, 3, 4, 5, 6, 7, 8, 9]); return f(m.right()) === '(1,2,3)' && f(m.up()) === '(4,5,6)' && f(m.forward()) === '(7,8,9)'; }],
                ["Mat3.angle", () => new Mat3().angle() === 90 && Math.abs(Mat3.fromRotation(30).angle() - 120) < 1e-4],
                ["Mat.toConfigString", () => new Mat3().toConfigString() === '1 0 0 0 1 0 0 0 1' && Mat4.fromTranslation(new Vec3(1, 2, 3)).toConfigString() === '1 0 0 0 0 1 0 0 0 0 1 0 1 2 3 1'],
            ];
            const failed = checks.filter(([name, check]) => {
                try { return check() !== true; } catch (e) { return true; }
            }).map(([name]) => name);
            export function update() { return failed.join(' '); }
        )JS"_str,
        "test/vector_we_edges"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(script, nullptr);

    rt.TickAll();

    ASSERT_TRUE(script->last_value().is_String());
    const auto failed = script->last_value().as_String().value.s.as_str();
    EXPECT_EQ(failed, ""_str) << "failed: " << rstd::cppstd::as_string_view(failed);
}

// getAnimationLayer takes an index as well as a name, below getAnimationLayerCount (measured in
// Wallpaper Engine).
TEST(ScriptAnimationLayer, ByIndexAndCount) {
    owe::SceneNode node;
    auto           make = [](ref<str> name) {
        return Arc<owe::SceneAnimationPlayback>::make(
            Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
                .name = String::make(name),
                .mode = String::make("loop"_str),
                .fps  = 30.0f,
                .end  = i32(60),
            }));
    };
    node.RegisterAnimation(make("material"_str));
    for (auto name : { "Idle"_str, "Wave"_str }) {
        auto layer = Arc<owe::SceneAnimationLayer>::make(String::make(name));
        layer->SetPlayback(Some(make(name)));
        node.RegisterAnimationLayer(rstd::move(layer));
    }

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            export function update() {
                thisLayer.getAnimationLayer(1).pause();
                const idle = thisLayer.getAnimationLayer("Idle").isPlaying();
                const wave = thisLayer.getAnimationLayer("Wave").isPlaying();
                return thisLayer.getAnimationLayerCount() * 100 + (idle ? 10 : 0) + (wave ? 1 : 0);
            }
        )JS"_str,
        "test/animation_layer_by_index"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    ASSERT_TRUE(fs->last_value().is_Scalar());
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 210.0);
}

// The times an animation gets to its end: every loop, or the end of a single play.
TEST(SceneAnimationPlayback, CountsEachEnd) {
    auto make = [](ref<str> mode) {
        return Arc<owe::SceneAnimationPlayback>::make(
            Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
                .name = String::make("Wave"_str),
                .mode = String::make(mode),
                .fps  = 30.0f,
                .end  = i32(30),
            }));
    };
    Vec<owe::SceneAnimationEvent> events;
    auto                          loop = make("loop"_str);
    loop->Advance(0.0, events);
    loop->Advance(0.5, events);
    EXPECT_EQ(loop->EndedCount(), u64(0));
    loop->Advance(2.5, events);
    EXPECT_EQ(loop->EndedCount(), u64(2));

    auto single = make("single"_str);
    single->Advance(0.0, events);
    single->Advance(1.5, events);
    single->Advance(3.0, events);
    EXPECT_EQ(single->EndedCount(), u64(1));
}

// addEndedCallback: called every time the animation layer gets to its end.
TEST(ScriptAnimationLayer, EndedCallbacksFireEachTimeTheLayerEnds) {
    owe::SceneNode node;
    auto           playback = Arc<owe::SceneAnimationPlayback>::make(
        Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
            .name = String::make("Wave"_str),
            .mode = String::make("loop"_str),
            .fps  = 30.0f,
            .end  = i32(30),
        }));
    auto layer = Arc<owe::SceneAnimationLayer>::make(String::make("Wave"_str));
    layer->SetPlayback(Some(playback.clone()));
    node.RegisterAnimationLayer(rstd::move(layer));

    JsRuntime rt;
    rt.SetFrameInputs(MakeFi());
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let ended = 0;
            export function init() {
                thisLayer.getAnimationLayer(0).addEndedCallback(() => { ended++; });
            }
            export function update() { return ended; }
        )JS"_str,
        "test/animation_layer_ended"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);
    rt.SetSceneRoot(&node);
    Vec<owe::SceneAnimationEvent> events;
    playback->Advance(0.0, events);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 0.0);
    playback->Advance(2.5, events);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 2.0);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 2.0);
}

// createAnimationLayer (an animation's name, or a layer's settings), destroyAnimationLayer (a
// layer, its name or its index) and playSingleAnimation, whose layer goes once it has played.
TEST(ScriptAnimationLayer, CreateDestroyAndPlaySingle) {
    owe::SceneNode                        node;
    Vec<JsRuntime::AnimationLayerRequest> requests;
    usize                                 destroyed {};
    JsRuntime                             rt;
    rt.SetFrameInputs(MakeFi());
    rt.SetAnimationLayerResolvers(
        JsRuntime::AnimationLayerCreator::make(
            [&](owe::SceneNode*                  owner,
                JsRuntime::AnimationLayerRequest request) -> Option<Arc<owe::SceneAnimationLayer>> {
                if (request.animation != "wave"_str) return None();
                auto playback = Arc<owe::SceneAnimationPlayback>::make(
                    Arc<owe::SceneAnimationClip>::make(owe::SceneAnimationClipSpec {
                        .name = String::make("wave"_str),
                        .mode = String::make(request.single ? "single"_str : "loop"_str),
                        .fps  = 30.0f,
                        .end  = i32(30),
                    }));
                auto layer = Arc<owe::SceneAnimationLayer>::make(String::make("wave"_str));
                layer->SetPlayback(Some(rstd::move(playback)));
                owner->RegisterAnimationLayer(layer.clone());
                requests.push(rstd::move(request));
                return Some(rstd::move(layer));
            }),
        JsRuntime::AnimationLayerDestroyer::make(
            [&](owe::SceneNode* owner, const owe::SceneAnimationLayer& layer) {
                destroyed += usize(1);
                return owner->UnregisterAnimationLayer(layer);
            }));
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let single;
            export function update() {
                if (single) return 100 + thisLayer.getAnimationLayerCount();
                const made = thisLayer.createAnimationLayer('wave');
                const missing = thisLayer.createAnimationLayer('missing');
                thisLayer.createAnimationLayer({ animation: 'wave', rate: 2, blend: 0.5, visible: false });
                const count = thisLayer.getAnimationLayerCount();
                const removed = thisLayer.destroyAnimationLayer(made);
                const again = thisLayer.destroyAnimationLayer(made);
                single = thisLayer.playSingleAnimation('wave');
                const read = [made !== undefined, missing === undefined, count, removed, again,
                              thisLayer.getAnimationLayerCount()].join(' ');
                return read === 'true true 2 true false 2' ? 1 : 0;
            }
        )JS"_str,
        "test/animation_layer_create"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        &node);
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 1.0);
    ASSERT_EQ(requests.len(), usize(3));
    EXPECT_FALSE(requests[usize(0)].single);
    EXPECT_DOUBLE_EQ(requests[usize(1)].rate, 2.0);
    EXPECT_DOUBLE_EQ(requests[usize(1)].blend, 0.5);
    EXPECT_FALSE(requests[usize(1)].visible);
    EXPECT_TRUE(requests[usize(2)].single);

    // the single play's layer goes when it gets to its end
    auto single_layer = node.AnimationLayer(usize(1));
    ASSERT_TRUE(single_layer.is_some());
    auto single = (*single_layer)->Playback();
    ASSERT_TRUE(single.is_some());
    Vec<owe::SceneAnimationEvent> events;
    (*single)->Advance(0.0, events);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 102.0);
    (*single)->Advance(2.0, events);
    rt.TickAll();
    EXPECT_EQ(LastScalar(fs), 101.0);
    EXPECT_EQ(destroyed, usize(3));
}

// --- engine behaviour that must not depend on which JavaScript engine runs the scripts (QuickJS or SpiderMonkey) ----

TEST(ScriptEngine, RegExpLegacyStaticsFollowAMatch) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/engine_regexp_statics",
                         R"JS(
        export function update() {
            /(\d+)-(\d+)/.exec('range 12-34 end');
            return Number(RegExp.$1) * 100 + Number(RegExp.$2) + (RegExp.leftContext === 'range ' ? 10000 : 0);
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    Tick(rt, 0.1);
    EXPECT_EQ(LastScalar(fs), 10000.0 + 1200.0 + 34.0);
}

// The QuickJS backend runs with an unlimited stack (its limit is relative to the creating thread), so runaway
// recursion there overflows the native stack. The SpiderMonkey backend bounds it.
#ifdef OWE_JS_SPIDERMONKEY
TEST(ScriptEngine, RunawayRecursionIsARangeErrorAndRecovers) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/engine_recursion",
                         R"JS(
        let state = 0;
        function runaway() { return runaway() + 1; }
        export function update() {
            try { runaway(); state = 1; }
            catch (e) { state = (e instanceof RangeError) ? 2 : 3; }
            return state;
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    Tick(rt, 0.1);
    EXPECT_EQ(LastScalar(fs), 2.0);
    Tick(rt, 0.2);  // the engine is still usable after the overflow
    EXPECT_EQ(LastScalar(fs), 2.0);
}
#endif

TEST(ScriptEngine, ModerateRecursionDepthIsAllowed) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/engine_depth",
                         R"JS(
        function depth(n) { return n === 0 ? 0 : 1 + depth(n - 1); }
        export function update() { return depth(3000); }
    )JS");
    ASSERT_NE(fs, nullptr);
    Tick(rt, 0.1);
    EXPECT_EQ(LastScalar(fs), 3000.0);
}

TEST(ScriptEngine, ThrownErrorInOneFrameDoesNotBreakTheNext) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/engine_throw_recovers",
                         R"JS(
        let calls = 0;
        export function update() {
            calls++;
            if (calls === 1) throw new TypeError('first frame fails');
            return calls;
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    Tick(rt, 0.1);
    Tick(rt, 0.2);
    EXPECT_EQ(LastScalar(fs), 2.0);
}

TEST(ScriptEngine, TopLevelAwaitSettlesBeforeTheFirstUpdate) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/engine_top_level_await",
                         R"JS(
        let steps = 0;
        await Promise.resolve();
        steps++;
        await new Promise((resolve) => resolve());
        steps++;
        export function update() { return steps; }
    )JS");
    ASSERT_NE(fs, nullptr);
    Tick(rt, 0.1);
    EXPECT_EQ(LastScalar(fs), 2.0);
}

TEST(ScriptEngine, ManyShortLivedObjectsDoNotExhaustTheHeap) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = MakeProbe(rt,
                         "test/engine_garbage",
                         R"JS(
        export function update() {
            let sum = 0;
            for (let i = 0; i < 20000; i++) { const o = { i, a: [i, i + 1], s: 'x' + i }; sum += o.a[1] - o.i; }
            return sum;
        }
    )JS");
    ASSERT_NE(fs, nullptr);
    for (int frame = 1; frame <= 40; ++frame) Tick(rt, 0.05 * frame);
    EXPECT_EQ(LastScalar(fs), 20000.0);
}

// cursorClick comes after cursorUp, and only when the button was pressed and released on the same layer (Wallpaper
// Engine's documentation of the cursor events).
namespace
{
// A script on a layer at (500, 500) that logs its cursor callbacks, and the frame that moves the cursor and presses or
// releases the left button
struct CursorLog {
    owe::SceneNode node;
    JsRuntime      rt;
    FieldScript*   fs { nullptr };
    FrameInputs    fi;

    CursorLog(const char* sha, const char* source) {
        node.SetTranslate({ 500.0f, 500.0f, 0.0f });
        node.SetSize({ 200.0f, 200.0f });
        rt.SetFrameInputs(MakeFi());
        fs = rt.MakeFieldScript(rstd::cppstd::as_str(source).unwrap(),
                                rstd::cppstd::as_str(sha).unwrap(),
                                FieldKind::String,
                                owe::MakeObject(),
                                owe::IntoJson(""),
                                &node);
    }

    void frame(float x, float y, bool pressed, bool released) {
        fi.cursor_in_window       = true;
        fi.cursor_x               = x / 1920.0f;
        fi.cursor_y               = y / 1080.0f;
        fi.mouse_buttons_pressed  = pressed ? 1u : 0u;
        fi.mouse_buttons_released = released ? 1u : 0u;
        fi.mouse_buttons_down     = pressed ? 1u : 0u;
        rt.SetFrameInputs(fi);
        rt.TickAll();
    }

    std::string log() {
        if (fs == nullptr || ! fs->last_value().is_String()) return "<none>";
        return std::string(rstd::cppstd::as_string_view(fs->last_value().as_String().value.s.as_str()));
    }
};

const char* kCursorLogScript = R"JS(
    let log = '';
    export function cursorDown() { log += 'D'; }
    export function cursorUp() { log += 'U'; }
    export function cursorClick() { log += 'C'; }
    export function update() { return log; }
)JS";
} // namespace

TEST(ScriptCursor, ClickFollowsUpWhenPressedAndReleasedOnTheLayer) {
    CursorLog c("test/cursor_click_order", kCursorLogScript);
    ASSERT_NE(c.fs, nullptr);
    c.frame(500, 500, true, false);
    c.frame(500, 500, false, true);
    EXPECT_EQ(c.log(), "DUC");
    // a press and release within one frame are in the same order
    c.frame(500, 500, true, true);
    EXPECT_EQ(c.log(), "DUCDUC");
}

TEST(ScriptCursor, NoClickWhenReleasedOrPressedElsewhere) {
    CursorLog c("test/cursor_click_elsewhere", kCursorLogScript);
    ASSERT_NE(c.fs, nullptr);
    // pressed on the layer, released off it: a down, nothing else
    c.frame(500, 500, true, false);
    c.frame(100, 100, false, true);
    EXPECT_EQ(c.log(), "D");
    // pressed off the layer, released on it: an up, no click
    c.frame(100, 100, true, false);
    c.frame(500, 500, false, true);
    EXPECT_EQ(c.log(), "DU");
    // the earlier press is forgotten: a bare release is an up only
    c.frame(500, 500, false, true);
    EXPECT_EQ(c.log(), "DUU");
}

// A script that exports cursorHitTest decides itself where its layer is hit
TEST(ScriptCursor, HitTestCallbackDecidesTheHit) {
    CursorLog c("test/cursor_hit_test", R"JS(
        let log = '';
        export function cursorHitTest(event) { return event.x > 0 || true; }
        export function cursorEnter() { log += 'E'; }
        export function cursorLeave() { log += 'L'; }
        export function update() { return log; }
    )JS");
    ASSERT_NE(c.fs, nullptr);
    c.frame(100, 100, false, false); // far from the layer, but the script says it is hit
    EXPECT_EQ(c.log(), "E");
}

TEST(ScriptMedia, StatusAtStartTimelineAndTheUsersToggle) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let log = [];
            export function mediaStatusChanged(e) { log.push('S' + e.enabled); }
            export function mediaTimelineChanged(e) { log.push('T' + e.position + '/' + e.duration); }
            export function update() { return log.join(' '); }
        )JS"_str,
        "test/media_status_timeline"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(fs, nullptr);
    owe::SceneNode root;
    rt.SetSceneRoot(&root);
    rt.TickAll();
    // Wallpaper Engine tells a script at the start that media integration is on
    EXPECT_EQ(fs->last_value().as_String().value.s.as_str(), "Strue"_str)
        << rstd::cppstd::as_string_view(fs->last_value().as_String().value.s.as_str());

    MediaStatus status;
    status.position = 12.5;
    status.duration = 200;
    rt.SetMediaStatus(status);
    status.position = 13.5;
    rt.SetMediaStatus(status);
    status.enabled = false;
    rt.SetMediaStatus(status);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_String().value.s.as_str(), "Strue T12.5/200 T13.5/200 Sfalse"_str)
        << rstd::cppstd::as_string_view(fs->last_value().as_String().value.s.as_str());
}

TEST(ScriptEvents, ResizeScreenGetsTheNewSizeNotTheFirstOne) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            let log = [];
            export function resizeScreen(size) { log.push(size.x + 'x' + size.y); }
            export function update() { return log.join(' '); }
        )JS"_str,
        "test/resize_screen"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_String().value.s.as_str(), ""_str);
    fi.screen_w = 2560;
    fi.screen_h = 1440;
    rt.SetFrameInputs(fi);
    rt.TickAll();
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_String().value.s.as_str(), "2560x1440"_str);
}

TEST(ScriptEvents, DestroyRunsWhenTheRuntimeEnds) {
    const std::string path = MakeTmpLsPath("destroy");
    {
        JsRuntime rt;
        rt.SetPersistence(rstd::path::PathBuf::from(rstd::cppstd::as_str(path).unwrap()));
        FrameInputs fi {};
        rt.SetFrameInputs(fi);
        auto* fs = rt.MakeFieldScript(
            R"JS(
                export function destroy() { localStorage.set('destroyed', 1); }
                export function update() { return 0; }
            )JS"_str,
            "test/destroy"_str,
            FieldKind::Scalar,
            owe::MakeObject(),
            owe::IntoJson(0));
        ASSERT_NE(fs, nullptr);
        owe::SceneNode root;
        rt.SetSceneRoot(&root);
        rt.TickAll();
    }
    JsRuntime rt;
    rt.SetPersistence(rstd::path::PathBuf::from(rstd::cppstd::as_str(path).unwrap()));
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        "export function update() { return localStorage.get('destroyed') ?? -1; }"_str,
        "test/destroy_reader"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_Scalar().value.v, 1.0);
}

TEST(ScriptEngine, DeviceQueriesAndFeatureRequest) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            engine.requestFeatures(['audio']);
            let late = 'none';
            export function update() {
                try { engine.requestFeatures(['audio']); } catch (e) { late = e.message; }
                return [engine.isPortrait(), engine.isLandscape(), engine.isMobileDevice(), engine.isDesktopDevice(),
                        engine.isWallpaper(), engine.isScreensaver(), engine.isObjectValid(thisLayer),
                        engine.isObjectValid(null), engine.openUserShortcut('x'), late].join(' ');
            }
        )JS"_str,
        "test/engine_queries"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_String().value.s.as_str(),
              "false true false true true false true false false requestFeatures can only be called from global scope."_str)
        << rstd::cppstd::as_string_view(fs->last_value().as_String().value.s.as_str());
}

TEST(ScriptEngine, PortraitScreen) {
    JsRuntime   rt;
    FrameInputs fi {};
    fi.screen_w = 1080;
    fi.screen_h = 1920;
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        "export function update() { return engine.isPortrait() + ' ' + engine.isLandscape(); }"_str,
        "test/engine_portrait"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_String().value.s.as_str(), "true false"_str);
}

TEST(ScriptLocalStorage, LocationsDeleteAndClear) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript(
        R"JS(
            const S = localStorage.LOCATION_SCREEN, G = localStorage.LOCATION_GLOBAL;
            export function update() {
                const out = [S, G];
                localStorage.set('k', 1);
                localStorage.set('k', 2, G);
                out.push(localStorage.get('k'), localStorage.get('k', S), localStorage.get('k', G));
                out.push(localStorage.delete('k', G), localStorage.delete('k', G), localStorage.get('k', G), localStorage.get('k'));
                localStorage.set('a', 1); localStorage.set('b', 2, G);
                localStorage.clear(G);
                out.push(localStorage.get('a'), localStorage.get('b', G));
                localStorage.clear();
                out.push(localStorage.get('a'));
                return out.join(' ');
            }
        )JS"_str,
        "test/ls_locations"_str,
        FieldKind::String,
        owe::MakeObject(),
        owe::IntoJson(""));
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    EXPECT_EQ(fs->last_value().as_String().value.s.as_str(),
              "screen global 1 1 2 true false  1 1  "_str);
}

// A script that throws is logged and skipped; it does not end the process (the test binary had no logger, and the
// log call aborted it).
TEST(ScriptEngine, UncaughtErrorInUpdateIsLoggedNotFatal) {
    JsRuntime   rt;
    FrameInputs fi {};
    rt.SetFrameInputs(fi);
    auto* fs = rt.MakeFieldScript("export function update() { throw new Error('on purpose'); }"_str,
                                  "test/update_throws"_str,
                                  FieldKind::Scalar,
                                  owe::MakeObject(),
                                  owe::IntoJson(0));
    ASSERT_NE(fs, nullptr);
    rt.TickAll();
    rt.TickAll();
}

// --- createLayer(configuration, index) and duplicateLayer (Wallpaper Engine 2.9) -----------------------------

namespace
{
struct IndexScene {
    owe::Scene               scene;
    static Arc<owe::SceneNode> Named(const char* name) {
        return Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(),
                                         Eigen::Vector3f::Zero(), rstd::cppstd::as_str(name).unwrap());
    }
    Arc<owe::SceneNode>      a = Named("a"), b = Named("b"), c = Named("c");
    Vec<Arc<owe::SceneNode>> created;
    Vec<owe::Json>           configs;
    JsRuntime                rt;

    IndexScene() {
        scene.AttachRuntimeNode(*scene.RootMut(), a.clone());
        scene.AttachRuntimeNode(*scene.RootMut(), b.clone());
        scene.AttachRuntimeNode(*scene.RootMut(), c.clone());
        rt.SetScene(&scene);
        // the authored layers (what thisScene.getLayer(index) counts), each with its configuration
        rt.RegisterInitialLayerConfig(a.as_ptr(), rstd::json::from_str(R"({"name":"a","id":1})"_str).unwrap());
        rt.RegisterInitialLayerConfig(c.as_ptr(), rstd::json::from_str(R"({"name":"c","id":3})"_str).unwrap());
        rt.RegisterInitialLayerConfig(
            b.as_ptr(), rstd::json::from_str(R"({"name":"b","id":2})"_str).unwrap());
        rt.SetLayerFactory(JsRuntime::LayerFactory::make(
            [this](owe::SceneNode*, LayerAssetReference) -> Option<Arc<owe::SceneNode>> {
                auto node = Named("made");
                scene.AttachRuntimeNode(*scene.RootMut(), node.clone());
                created.push(node.clone());
                return Some(rstd::move(node));
            }));
        rt.SetLayerConfigFactory(JsRuntime::LayerConfigFactory::make(
            [this](owe::SceneNode*, owe::Json config) -> Option<Arc<owe::SceneNode>> {
                configs.push(rstd::move(config));
                auto node = Named("copy");
                scene.AttachRuntimeNode(*scene.RootMut(), node.clone());
                created.push(node.clone());
                return Some(rstd::move(node));
            }));
    }
    // The root's children, by name, in order.
    std::string Order() {
        std::string out;
        for (const auto& child : scene.Root()->GetChildren()) {
            if (! out.empty()) out += ",";
            const auto name = child->Name();
            for (usize i {}; i < name.len(); ++i) out += char(name[i].to_primitive());
        }
        return out;
    }
};
} // namespace

namespace
{
// Runs a script (bound to layer b) in the three-layer scene; the script's init writes into `result`.
std::string RunIndexScript(const char* sha, const char* body, double* result = nullptr, IndexScene* out = nullptr) {
    IndexScene local;
    IndexScene& s = out != nullptr ? *out : local;
    // statements that end in `export function update(){}` run in init(), once the scene is there
    std::string source(body);
    const std::string empty_update = "export function update(){}";
    if (const auto at = source.find(empty_update); at != std::string::npos)
        source = "export function init() { " + source.substr(0, at) + " } " + empty_update;
    auto* fs = s.rt.MakeFieldScript(rstd::cppstd::as_str(source.c_str()).unwrap(), rstd::cppstd::as_str(sha).unwrap(),
                                    FieldKind::Scalar, owe::MakeObject(), owe::IntoJson(0), s.b.as_ptr());
    EXPECT_NE(fs, nullptr);
    s.rt.SetSceneRoot(s.scene.RootMut().as_raw_ptr());
    s.rt.TickAll();
    if (result != nullptr && fs != nullptr) *result = LastScalar(fs);
    return s.Order();
}
} // namespace

TEST(ScriptScene, CreateLayerWithANumberInsertsAtThatIndex) {
    EXPECT_EQ(RunIndexScript("test/create_index_1", "thisScene.createLayer('models/bar.json', 1); export function update(){}"),
              "a,made,b,c");
    EXPECT_EQ(RunIndexScript("test/create_index_0", "thisScene.createLayer('models/bar.json', 0); export function update(){}"),
              "made,a,b,c");
    EXPECT_EQ(RunIndexScript("test/create_index_3", "thisScene.createLayer('models/bar.json', 3); export function update(){}"),
              "a,b,c,made");
}

TEST(ScriptScene, CreateLayerIndexAtOrPastTheEndOrNegativeAppends) {
    EXPECT_EQ(RunIndexScript("test/create_index_past", "thisScene.createLayer('models/bar.json', 99); export function update(){}"),
              "a,b,c,made");
    EXPECT_EQ(RunIndexScript("test/create_index_neg", "thisScene.createLayer('models/bar.json', -1); export function update(){}"),
              "a,b,c,made");
    EXPECT_EQ(RunIndexScript("test/create_index_default", "thisScene.createLayer('models/bar.json'); export function update(){}"),
              "a,b,c,made");
}

TEST(ScriptScene, CreateLayerIndexAppliesToConfigurationsToo) {
    EXPECT_EQ(RunIndexScript("test/create_index_config",
                             "thisScene.createLayer({color: new Vec3(1, 0, 0)}, 2); export function update(){}"),
              "a,b,copy,c");
    EXPECT_EQ(RunIndexScript("test/create_index_undefined_config",
                             "thisScene.createLayer(undefined, 1); export function update(){}"),
              "a,copy,b,c");
}

TEST(ScriptScene, CreateLayerBeforeAndAfterTheScriptsOwnLayer) {
    EXPECT_EQ(RunIndexScript("test/create_before",
                             "thisScene.createLayer('models/bar.json', IScene.BEFORE); export function update(){}"),
              "a,made,b,c");
    EXPECT_EQ(RunIndexScript("test/create_after",
                             "thisScene.createLayer('models/bar.json', IScene.AFTER); export function update(){}"),
              "a,b,made,c");
}

TEST(ScriptScene, CreateLayerWithAnyOtherIndexReturnsNullAndCreatesNothing) {
    IndexScene s;
    double     result = 0;
    const auto order  = RunIndexScript("test/create_bad_index",
                                       "let r; export function init() { r = thisScene.createLayer('models/bar.json', 'sideways'); }"
                                       "export function update(){ return r === null ? 1 : 0; }",
                                       &result, &s);
    EXPECT_EQ(order, "a,b,c");
    EXPECT_EQ(s.created.len(), usize(0));
    EXPECT_EQ(result, 1.0);
}

TEST(ScriptScene, CreateLayerIndexIsInPlaceInInit) {
    double result = 0;
    RunIndexScript("test/create_index_in_init",
                   "let r = -1; export function init() { const l = thisScene.createLayer('models/bar.json', 1);"
                   " r = thisScene.getLayerIndex(l); } export function update(){ return r; }",
                   &result);
    EXPECT_EQ(result, 1.0);
}

TEST(ScriptScene, DuplicateLayerPlacesTheCopyRightAfterTheOriginal) {
    IndexScene s;
    double     result = 0;
    const auto order  = RunIndexScript("test/duplicate_layer",
                                       "let r = -1; export function init() { const copy = thisScene.duplicateLayer(thisLayer);"
                                       " r = copy ? thisScene.getLayerIndex(copy) : -2; } export function update(){ return r; }",
                                       &result, &s);
    EXPECT_EQ(order, "a,b,copy,c");
    EXPECT_EQ(result, 2.0);
    ASSERT_EQ(s.configs.len(), usize(1));
    String name;
    EXPECT_TRUE(owe::GetJsonValue(s.configs[usize()], "name"_str, name, false));
    EXPECT_EQ(name, "b"_str);
}

TEST(ScriptScene, DuplicateLayerTakesANameOrAnIndexAndTheCopyCanBeDuplicated) {
    EXPECT_EQ(RunIndexScript("test/duplicate_by_name",
                             "thisScene.duplicateLayer('b'); export function update(){}"),
              "a,b,copy,c");
    EXPECT_EQ(RunIndexScript("test/duplicate_by_index",
                             "thisScene.duplicateLayer(1); export function update(){}"),
              "a,b,copy,c");
    // a copy keeps its original's configuration, so it can be duplicated again, right after itself
    EXPECT_EQ(RunIndexScript("test/duplicate_twice",
                             "const c = thisScene.duplicateLayer(thisLayer); thisScene.duplicateLayer(c); export function update(){}"),
              "a,b,copy,copy,c");
}

TEST(ScriptScene, DuplicateLayerReturnsNullWhenThereIsNoSuchLayer) {
    IndexScene s;
    double     result = 0;
    const auto order  = RunIndexScript("test/duplicate_missing",
                                       "let r, q; export function init() { r = thisScene.duplicateLayer('nope'); q = thisScene.duplicateLayer(99); }"
                                       "export function update(){ return r === null && q === null ? 1 : 0; }",
                                       &result, &s);
    EXPECT_EQ(order, "a,b,c");
    EXPECT_EQ(result, 1.0);
}
