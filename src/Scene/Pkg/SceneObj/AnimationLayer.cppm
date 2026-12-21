module;

export module wescene.pkg.scene_obj:animation_layer;
import rstd;
import wescene.json;
export import wescene.pkg.puppet;
export import :field_binding;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace owe::wpscene
{

struct PuppetAnimationLayer {
    PuppetLayer::AnimationLayer playback;
    FieldBindings               field_bindings;
};

inline void ReadPuppetAnimationLayers(const owe::Json& json, Vec<PuppetAnimationLayer>& out) {
    auto layers = json.get("animationlayers"_str);
    if (layers.is_none()) return;
    auto array = (*layers)->as_array();
    if (array.is_none()) return;
    for (const auto& jLayer : **array) {
        PuppetAnimationLayer entry;
        auto&                layer = entry.playback;
        AbsorbAllFieldBindings(jLayer, entry.field_bindings);
        // WE 2.9: a layer plays an animation, a blend animation (by its id) or a state machine
        double blend_animation_id {};
        double state_machine_id {};
        if (owe::GetJsonValue(jLayer, "blendanimation"_str, blend_animation_id, false)) {
            layer.blend_animation    = true;
            layer.blend_animation_id = blend_animation_id;
        } else if (owe::GetJsonValue(jLayer, "statemachine"_str, state_machine_id, false)) {
            layer.state_machine    = true;
            layer.state_machine_id = state_machine_id;
            layer.has_target       = owe::GetJsonValue(jLayer, "target"_str, layer.target_id, false);
        } else {
            owe::GetJsonValue(jLayer, "animation"_str, layer.id);
        }
        if (layer.blend_animation || layer.state_machine) {
            auto parameters = jLayer.get("parameters"_str);
            if (parameters.is_some()) {
                auto array = (*parameters)->as_array();
                if (array.is_some()) {
                    for (const auto& jParameter : **array) {
                        PuppetLayer::AnimationLayer::ParameterValue given;
                        if (owe::GetJsonValue(jParameter, "id"_str, given.id, false) &&
                            owe::GetJsonValue(jParameter, "value"_str, given.value, false))
                            layer.parameters.push(rstd::move(given));
                    }
                }
            }
        }
        owe::GetJsonValue(jLayer, "blend"_str, layer.blend);
        owe::GetJsonValue(jLayer, "rate"_str, layer.rate);
        owe::GetJsonValue(jLayer, "visible"_str, layer.visible, false);
        owe::GetJsonValue(jLayer, "id"_str, layer.layer_id, false);
        owe::GetJsonValue(jLayer, "name"_str, layer.name, false);
        owe::GetJsonValue(jLayer, "additive"_str, layer.additive, false);
        owe::GetJsonValue(jLayer, "blendin"_str, layer.blendin, false);
        owe::GetJsonValue(jLayer, "blendout"_str, layer.blendout, false);
        owe::GetJsonValue(jLayer, "blendtime"_str, layer.blendtime, false);
        out.push(rstd::move(entry));
    }
}

} // namespace owe::wpscene
