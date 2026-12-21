export module viewer.common:arg;

export import rstd;
import rstd.argparse;
import wescene.cli;

using namespace rstd::prelude;
using namespace rstd::argparse;
using namespace rstd::literals;
using rstd::path::PathBuf;

export namespace viewer
{

struct Resolution {
    unsigned w;
    unsigned h;
};

struct SceneViewerArgs {
    PathBuf     assets_dir;
    PathBuf     scene_path;
    PathBuf     cache_path;
    PathBuf     user_properties_path;
    PathBuf     audio_spectrum_path;
    PathBuf     camera_eye_log;
    String      mouse_position;
    String      load_bench_output;
    String      texture_memory_output;
    String      capture_output;
    u32         capture_frame;
    Option<u64> random_seed;
    String      shadow_quality;
    String      ssao;
    Option<f64> script_clock;
    Option<f32> script_start;
    Option<f32> camera_path_delay;
    PathBuf     frame_times_path;
    Resolution  resolution;
    String      fill_mode;
    i32         fps;
    u32         msaa_samples;
    bool        enable_valid_layer;
    bool        async_pipelines;
    bool        texture_system;
    bool        graphviz;
    bool        capture_realtime;
    bool        stdin_json;
};

SceneViewerArgs ParseSceneViewerArgs(int argc, char** argv);
auto            ParseMousePosition(ref<str>) -> Option<array<double, 2>>;

} // namespace viewer

namespace viewer
{

template<typename T>
const T& Value(const Matches& matches, const ArgKey<T>& key) {
    auto value = matches.get_one(key);
    if (value.is_err() || value->is_none()) rstd::unreachable();
    return ***value;
}

bool Flag(const Matches& matches, const ArgKey<bool>& key) {
    auto value = matches.get_one(key);
    if (value.is_err()) rstd::unreachable();
    return value->is_some() && ***value;
}

template<typename T>
auto OptionalValue(const Matches& matches, const ArgKey<T>& key) -> Option<T> {
    auto value = matches.get_one(key);
    if (value.is_err()) rstd::unreachable();
    if (value->is_none()) return None();
    return Some(T(***value));
}

auto ResolutionParser(ref<rstd::ffi::OsStr> raw) -> Result<Resolution, ValueError> {
    auto text = raw.to_str();
    if (text.is_none()) return Err(ValueError::InvalidUtf8());

    auto parts = text->split_once("x"_str);
    if (! parts) return Ok(Resolution { 1280, 720 });
    auto [width_text, height_text] = *parts;
    if (width_text.starts_with("+"_str) || height_text.starts_with("+"_str))
        return Ok(Resolution { 1280, 720 });
    auto width  = rstd::from_str<u32>(width_text);
    auto height = rstd::from_str<u32>(height_text);
    if (width.is_err() || height.is_err()) return Ok(Resolution { 1280, 720 });
    return Ok(Resolution { width->to_primitive(), height->to_primitive() });
}

auto ParseMousePosition(ref<str> input) -> Option<array<double, 2>> {
    auto parts = input.split_once(","_str);
    if (! parts) return None();
    auto [xs, ys] = *parts;
    auto x        = rstd::from_str<f64>(xs);
    auto y        = rstd::from_str<f64>(ys);
    if (x.is_err() || y.is_err() || ! x->is_finite() || ! y->is_finite()) return None();
    // not clamped: Wallpaper Engine follows the pointer outside its window too (a reference taken
    // with the pointer parked in the screen's corner saw 1.19, 1.16)
    return Some(array<double, 2> { x->to_primitive(), y->to_primitive() });
}

SceneViewerArgs ParseSceneViewerArgs(int argc, char** argv) {
    auto command         = Command::make("scene-viewer"_str);
    auto assets          = command.add_arg(Arg<String>::value("assets"_str, string_parser())
                                               .value_name("ASSETS"_str)
                                               .help("assets folder"_str)
                                               .required());
    auto scene           = command.add_arg(Arg<String>::value("scene"_str, string_parser())
                                               .value_name("SCENE"_str)
                                               .help("scene file"_str)
                                               .required());
    auto fps             = command.add_arg(Arg<i32>::value("fps"_str, from_str_parser<i32>())
                                               .short_name(u8('f'))
                                               .long_name("fps"_str)
                                               .help("fps"_str)
                                               .default_value("15"_str));
    auto valid_layer     = command.add_arg(Arg<bool>::flag("valid-layer"_str)
                                               .short_name(u8('V'))
                                               .long_name("valid-layer"_str)
                                               .help("enable vulkan valid layer"_str));
    auto async_pipelines = command.add_arg(Arg<bool>::flag("async-pipelines"_str)
                                               .long_name("async-pipelines"_str)
                                               .help("prepare new pipelines asynchronously"_str));
    auto graphviz =
        command.add_arg(Arg<bool>::flag("graphviz"_str)
                            .short_name(u8('G'))
                            .long_name("graphviz"_str)
                            .help("generate graphviz of render graph, output to 'graph.dot'"_str));
    auto stdin_json = command.add_arg(
        Arg<bool>::flag("stdin-json"_str)
            .long_name("stdin-json"_str)
            .help("read set_user_property and set_mpris JSONL commands from stdin"_str));
    auto cache_path = command.add_arg(Arg<String>::value("cache-path"_str, string_parser())
                                          .short_name(u8('C'))
                                          .long_name("cache-path"_str)
                                          .help("shader cache directory"_str)
                                          .default_value(""_str));
    auto msaa =
        command.add_arg(Arg<u32>::value("msaa"_str, from_str_parser<u32>())
                            .short_name(u8('M'))
                            .long_name("msaa"_str)
                            .help("MSAA samples for screen RT (1/2/4/8/16; default 1=off)"_str)
                            .default_value("1"_str));
    auto user_properties = command.add_arg(
        Arg<String>::value("user-properties"_str, string_parser())
            .short_name(u8('P'))
            .long_name("user-properties"_str)
            .help(
                "Path to a JSON file mapping project.json property keys to user-edited values"_str)
            .default_value(""_str));
    auto audio_spectrum = command.add_arg(
        Arg<String>::value("audio-spectrum"_str, string_parser())
            .long_name("audio-spectrum"_str)
            .help("Hold the audio spectrum still instead of listening: a JSON file of bands, "
                  "{\"16\": {\"left\": [...], \"right\": [...]}} (16, 32 and/or 64)"_str)
            .default_value(""_str));
    auto camera_eye_log = command.add_arg(
        Arg<String>::value("camera-eye-log"_str, string_parser())
            .long_name("camera-eye-log"_str)
            .help(
                "Write the scene clock and the camera's eye (\"t x y z\") of every frame to this file"_str)
            .default_value(""_str));
    auto mouse_position = command.add_arg(
        Arg<String>::value("mouse-position"_str, string_parser())
            .long_name("mouse-position"_str)
            .help(
                "Set initial normalized mouse position, e.g. 0,1 (outside 0..1: outside the window)"_str)
            .default_value(""_str));
    auto script_clock = command.add_arg(
        Arg<f64>::value("script-clock"_str, from_str_parser<f64>())
            .long_name("script-clock"_str)
            .help(
                "Run the scripts' Date from this moment (milliseconds since 1970) as the scene starts"_str));
    auto random_seed    = command.add_arg(Arg<u64>::value("random-seed"_str, from_str_parser<u64>())
                                              .long_name("random-seed"_str)
                                              .help("Set the scene random seed"_str));
    auto shadow_quality = command.add_arg(
        Arg<String>::value("shadow-quality"_str, string_parser())
            .long_name("shadow-quality"_str)
            .help("Shadows as Wallpaper Engine's setting: low, medium, high, ultra"_str)
            .default_value("medium"_str));
    auto ssao = command.add_arg(
        Arg<String>::value("ssao"_str, string_parser())
            .long_name("ssao"_str)
            .help("Ambient occlusion as Wallpaper Engine 2.9's setting: disabled, low, medium, high, ultra "
                  "(low does nothing there either)"_str)
            .default_value("disabled"_str));
    auto script_start = command.add_arg(
        Arg<f32>::value("script-start"_str, from_str_parser<f32>())
            .long_name("script-start"_str)
            .help("Start scripts at SECONDS of the scene's clock (Wallpaper Engine can start them "
                  "late, as a wallpaper loads)"_str)
            .value_name("SECONDS"_str));
    auto camera_path_delay = command.add_arg(
        Arg<f32>::value("camera-path-delay"_str, from_str_parser<f32>())
            .long_name("camera-path-delay"_str)
            .help("Start camera paths SECONDS after the scene's clock and run them that much "
                  "behind it (as Wallpaper Engine does after loading)"_str)
            .value_name("SECONDS"_str));
    auto frame_times = command.add_arg(
        Arg<String>::value("frame-times"_str, string_parser())
            .long_name("frame-times"_str)
            .help("Step frame N by the Nth time of FILE (a JSON array of seconds, e.g. a reference's "
                  "recorded frames) instead of 1 / fps, then 1 / fps after the list"_str)
            .default_value(""_str));
    auto load_bench_output =
        command.add_arg(Arg<String>::value("load-bench-output"_str, string_parser())
                            .long_name("load-bench-output"_str)
                            .help("Write scene load probe report to FILE"_str)
                            .value_name("FILE"_str)
                            .default_value(""_str));
    auto resolution = command.add_arg(
        Arg<Resolution>::value("resolution"_str, parse_with<Resolution>(ResolutionParser))
            .short_name(u8('R'))
            .long_name("resolution"_str)
            .help("Set the resolution, eg. 1920x1080"_str)
            .default_value("1280x720"_str));

    auto fill_mode = command.add_arg(
        Arg<String>::value("fill-mode"_str, string_parser())
            .long_name("fill-mode"_str)
            .help("How the scene fills the window: cover (crop to fill), fit (show all of it), stretch, "
                  "or extend (keep the authored height and widen the view to the window's aspect)"_str)
            .value_name("MODE"_str)
            .default_value("cover"_str));

    auto texture_system = command.add_arg(
        Arg<bool>::flag("texture-system"_str)
            .long_name("texture-system"_str)
            .help("Use the system allocator instead of mmap for texture CPU buffers"_str));
    auto texture_memory_output =
        command.add_arg(Arg<String>::value("texture-memory-output"_str, string_parser())
                            .long_name("texture-memory-output"_str)
                            .help("Write texture CPU allocation statistics to FILE on exit"_str)
                            .default_value(""_str));

    auto capture = command.add_arg(
        Arg<String>::value("capture"_str, string_parser())
            .long_name("capture"_str)
            .value_name("FILE"_str)
            .help("Render offscreen, write frame --capture-frame to FILE (binary PPM) and exit"_str)
            .default_value(""_str));
    auto capture_frame = command.add_arg(
        Arg<u32>::value("capture-frame"_str, from_str_parser<u32>())
            .long_name("capture-frame"_str)
            .value_name("N"_str)
            .help("The frame --capture writes, counted from 0: it shows the scene at N / fps s"_str)
            .default_value("0"_str));

    auto capture_realtime =
        command.add_arg(Arg<bool>::flag("capture-realtime"_str)
                            .long_name("capture-realtime"_str)
                            .help("With --capture, wait 1 / fps between frames as a window would "
                                  "(by default a capture draws as fast as "
                                  "frames finish: its clock is frame-exact either way)"_str));

    auto parsed = owe::cli::ParseArgs(rstd::move(command), argc, argv);
    if (parsed.is_err()) rstd::process::exit(i32(parsed.unwrap_err().code));
    auto matches = rstd::move(parsed).unwrap();

    return SceneViewerArgs {
        .assets_dir            = PathBuf::from(Value(matches, assets).as_str()),
        .scene_path            = PathBuf::from(Value(matches, scene).as_str()),
        .cache_path            = PathBuf::from(Value(matches, cache_path).as_str()),
        .user_properties_path  = PathBuf::from(Value(matches, user_properties).as_str()),
        .audio_spectrum_path   = PathBuf::from(Value(matches, audio_spectrum).as_str()),
        .camera_eye_log        = PathBuf::from(Value(matches, camera_eye_log).as_str()),
        .mouse_position        = Value(matches, mouse_position).clone(),
        .load_bench_output     = Value(matches, load_bench_output).clone(),
        .texture_memory_output = Value(matches, texture_memory_output).clone(),
        .capture_output        = Value(matches, capture).clone(),
        .capture_frame         = Value(matches, capture_frame),
        .random_seed           = OptionalValue(matches, random_seed),
        .shadow_quality        = Value(matches, shadow_quality).clone(),
        .ssao                  = Value(matches, ssao).clone(),
        .script_clock          = OptionalValue(matches, script_clock),
        .script_start          = OptionalValue(matches, script_start),
        .camera_path_delay     = OptionalValue(matches, camera_path_delay),
        .frame_times_path      = PathBuf::from(Value(matches, frame_times).as_str()),
        .resolution            = Value(matches, resolution),
        .fill_mode             = Value(matches, fill_mode).clone(),
        .fps                   = Value(matches, fps),
        .msaa_samples          = Value(matches, msaa),
        .enable_valid_layer    = Flag(matches, valid_layer),
        .async_pipelines       = Flag(matches, async_pipelines),
        .texture_system        = Flag(matches, texture_system),
        .graphviz              = Flag(matches, graphviz),
        .capture_realtime      = Flag(matches, capture_realtime),
        .stdin_json            = Flag(matches, stdin_json),
    };
}

} // namespace viewer
