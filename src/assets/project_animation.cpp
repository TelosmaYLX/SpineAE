#include "project.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace sae::assets::project {
namespace {
// 3.x stores a registered class ID for each keyed property. Later files
// number these properties directly. Keep the latter IDs throughout.
enum Track {
    Rotate, Translate, Scale, Shear, Color, Attachment, Deform, Ik, Transform,
    Position, Spacing, PathMix, Event, DrawOrder, TranslateX, TranslateY,
    ScaleX, ScaleY, ShearX, ShearY, RGB, Alpha, Sequence,
    PhysicsInertia, PhysicsReset = 30, GlobalReset, GlobalInertia, GlobalMix = 38, Inherit,
    SliderMix, SliderTime
};

int legacyTrack(int value) {
    switch (value) {
    case 26: return Rotate;
    case 25: return Translate;
    case 24: return Scale;
    case 68: return Shear;
    case 28: case 81: return Color;
    case 27: return Attachment;
    case 51: return Deform;
    case 57: return Ik;
    case 67: return Transform;
    case 73: return Spacing;
    case 74: return Position;
    case 75: return PathMix;
    case 36: return Event;
    case 40: return DrawOrder;
    default: return -1;
    }
}

bool isAxis(int kind) { return kind >= TranslateX && kind <= ShearY; }

int channels(int kind) {
    if (isAxis(kind)) return 1;
    switch (kind) {
    case Translate: case Scale: case Shear: return 2;
    case Color: return 7;
    case Ik: return 5;
    case Transform: case RGB: return 6;
    case PathMix: case Sequence: case Inherit: return 3;
    case Deform: case Event: case Attachment: case DrawOrder: case PhysicsReset: case GlobalReset: return 0;
    default: return 1;
    }
}

int curves(int kind) {
    if (kind == Ik) return 2;
    if (kind == Sequence || kind == Inherit) return 0;
    if (kind == Deform) return 1;
    return channels(kind);
}

Json floats(Reader& r, int count) {
    Json data = Json::array();
    for (int i = 0; i < count; ++i) data.push_back(r.f32());
    return data;
}

void timeline(Reader& r, Node& t) {
    if (r.schema < 72) r.obj(t, 0, 19);
    int kind = r.var();
    t.fields[9] = kind;
    auto* save = r.timeline;
    r.timeline = &t;
    r.obj(t, 2, 15);
    r.timeline = save;
    switch (kind) {
    case Attachment: case Color: case RGB: case Alpha:
        r.obj(t, 3, 13);
        break;
    case Sequence: r.obj(t, 3, 13); [[fallthrough]];
    case Deform: r.obj(t, 5); break;
    case Event: r.obj(t, 4, 35); break;
    case Ik: r.obj(t, 6, 56); break;
    case Transform: r.obj(t, 7, 65); break;
    case Position: case Spacing: case PathMix: r.obj(t, 8, 72); break;
    case SliderMix: case SliderTime: r.obj(t, 12, 147); break;
    default:
        if (kind >= PhysicsInertia && kind <= PhysicsReset) r.obj(t, 11, 121);
        break;
    }
}

// Packed timelines (4.2+) omit field tags and the arrays' lengths. Each
// frame gets its value and control-point counts from its owning timeline.
void frame(Reader& r, Node& key) {
    auto* owner = r.timeline;
    if (!owner || owner->type != 132) r.fail();
    int kind = owner->get(9).get<int>();
    if (r.schema < 72) {
        r.obj(key, 0, 19);
        r.obj(key, 1, 132);
    }
    key.fields[2] = r.f32();
    key.fields[3] = floats(r, channels(kind));
    if (r.schema < 72) key.fields[4] = floats(r, 5 * curves(kind));
    key.fields[5] = r.var();
    if (r.schema >= 72) {
        // Recent saves omit handles unless either adjoining span is Bezier.
        if (owner->value == true || key.get(5) == 1)
            key.fields[4] = floats(r, 5 * curves(kind));
        owner->value = key.get(5) == 1;
    }
    switch (kind) {
    case Attachment: r.obj(key, 6); break;
    case Event: r.obj(key, 7, EventValue); break;
    case DrawOrder: r.obj(key, 8, 15); break;
    case Deform: r.obj(key, 9, 107); break;
    }
}
} // namespace

bool animationData(Reader& r, Node& n) {
    switch (n.type) {
    case CurveFlags: {
        int length = r.var();
        if (length < 1 || size_t(length-1) > r.data.size()-r.pos) r.fail();
        r.pos += length-1;
        break;
    }
    case Property: case 112:
        n.fields[0] = r.var();
        break;
    case 116: { // Per-bone axis settings. Tracks themselves hold the axis.
        int count = r.var();
        if (count < 0 || size_t(count) > r.data.size()-r.pos) r.fail();
        for (int i = 0; i < count; ++i) {
            r.read();
            r.u8();
        }
        break;
    }
    case 107: {
        // Zero blocks in a sparse deformation carry no floats.
        int count = r.var(), blocks = r.var();
        if (count < 0 || count > 1000000 || blocks < 0 || blocks > (count + 127) / 128) r.fail();
        Json data = Json::array();
        for (int b = 0; b < blocks; ++b) {
            int size = (std::min)(128, count - 128*b);
            int used = r.u8();
            if (used > size) r.fail();
            for (int i = 0; i < size; ++i) data.push_back(used ? r.f32() : 0.f);
        }
        n.value = std::move(data);
        break;
    }
    case 132: timeline(r, n); break;
    case 133: frame(r, n); break;
    default: return false;
    }
    return true;
}

bool animationField(Reader& r, Node& n, int tag) {
    auto obj = [&](int type = 0) { r.obj(n, tag, type); };
    auto byte = [&] { n.fields[tag] = r.u8(); };
    auto f32 = [&] { n.fields[tag] = r.f32(); };
    auto str = [&] { n.fields[tag] = r.str(); };
    switch (n.type) {
    case 18: // animation
        if (tag == 0) obj(11);
        else if (tag == 1) str();
        else if (tag == 2 || tag == 7 || tag == 8 || tag == 10) obj();
        else if (tag == 3 || tag == 5 || tag == 6 || tag == 9) byte();
        else return false;
        break;
    case 19: // timeline group
        if (tag == 0) obj(18);
        else if (tag == 1) obj(12);
        else if (tag == 2 || tag == 6 || (r.schema == 0 && tag == 3)) obj();
        else if (tag == 4) byte();
        else if (tag == 7) obj(Property);
        else return false;
        break;
    case 20: // tagged timeline
        if (tag == 0) obj(19);
        else if (tag == 1) obj(Property);
        else if (tag == 3) obj(13);
        else if (tag == 4) obj(35);
        else if (tag == 2 || (tag >= 5 && tag <= 11)) obj();
        else return false;
        break;
    case 22: // pre-3.6 key
        if (tag == 0) obj(19);
        else if (tag == 1) obj(20);
        else if (tag == 2 || tag == 3 || tag == 4 || tag == 19 || tag == 20) f32();
        else if (tag == 12) f32();
        else if (tag == 13 || tag == 14) byte();
        else if (tag == 5) obj(FloatArray);
        else if (tag == 8) obj(Property);
        else if (tag == 9) obj(EventValue);
        else if (tag == 6 || tag == 7 || tag == 10 || tag == 11) obj();
        else return false;
        break;
    case 82: // 3.6–3.8 key
        if (tag == 0) obj(19);
        else if (tag == 1) obj(20);
        else if (tag == 2 || (tag >= 4 && tag <= 11) || tag == 17) f32();
        else if (tag == 3) obj(Property);
        else if (tag == 14) obj(EventValue);
        else if (tag >= 12 && tag <= 16) obj();
        else return false;
        break;
    case 110: case 115: // Early 4.0 beta and 4.0–4.1 keys
        if (tag == 0) obj(19);
        else if (tag == 1) obj(20);
        else if (tag == 2) f32();
        else if (tag == 3 || tag == 4) obj(FloatArray);
        else if (tag == 5) obj(Property);
        else if (tag == 7) obj(EventValue);
        else if (tag == 6 || tag == 8 || tag == 9) obj();
        else if (tag == 10 && n.type == 110) obj(CurveFlags);
        else return false;
        break;
    case 35: // event definition
        if (tag == 0) obj(11);
        else if (tag == 1 || tag == 7) byte();
        else if (tag == 2 || tag == 5 || tag == 6) str();
        else if (tag == 3) n.fields[tag] = r.zig();
        else if (tag == 4 || tag == 8 || tag == 9) f32();
        else if (tag == 10) obj();
        else return false;
        break;
    case EventValue:
        if (tag == 1) obj(35);
        else if (tag == 2) n.fields[tag] = r.zig();
        else if (tag == 3 || tag == 5 || tag == 6) f32();
        else if (tag == 4) str();
        else return false;
        break;
    case 39: // draw order offset
        if (tag == 0) obj(13);
        else if (tag == 1) n.fields[tag] = r.zig();
        else return false;
        break;
    default: return false;
    }
    return true;
}

namespace {
const Json& array(const Node& n, int tag) {
    const auto* a = n.ref(tag);
    return a ? a->value : n.get(tag);
}

int number(const Node& n, int tag) {
    const auto* ref = n.ref(tag);
    if (!ref) return n.get(tag).get<int>();
    return (ref->value.is_number() ? ref->value : ref->get(0)).get<int>();
}

// Normalize tagged and packed frames without modifying shared timeline nodes.
struct Key {
    float time;
    int curve;
    std::array<float, 7> values{};
    const Node& node;
    bool sharedMix = false;

    // Older constraints share translation and scale mixes between X and Y.
    // The same channel mapping applies to both values and Bezier handles.
    int channel(int index) const { return sharedMix ? (index+1)/2 : index; }

    Key(const Node& n, int kind) : time(n.get(2).get<float>()), curve(0), node(n) {
        if (n.type == 22 || n.type == 82) {
            curve = number(n, n.type == 22 ? 8 : 3) - 1;
            for (int i = 0; i < 4; ++i) {
                auto& field = n.get(n.type == 22 ? (i < 2 ? i+3 : i+17) : 8+i);
                if (field.is_number()) values[i] = field.get<float>();
            }
            if (kind == Color && n.type == 22 && n.ref(7)) {
                auto rgba = n.ref(7)->value.get<std::string>();
                for (int i = 0; i < 4; ++i)
                    values[i] = std::stoi(rgba.substr(i*2,2), nullptr, 16) / 255.f;
            }
            if (kind == Color && n.type == 82) {
                // Old keys pack RGBA and the second tint as ABGR float bits.
                uint32_t light, dark;
                std::memcpy(&light, &values[0], 4);
                std::memcpy(&dark, &values[1], 4);
                for (int i = 0; i < 7; ++i)
                    values[i] = (((i < 4 ? light : dark) >> ((i % 4)*8)) & 255) / 255.f;
                if (light >> 24 == 254) values[3] = 1;
            } else if (kind == Ik) {
                values[4] = values[1];
                values[1] = n.get(17).is_number() ? n.get(17).get<float>() : 0;
            }
            sharedMix = kind == Transform || kind == PathMix;
        } else {
            curve = number(n, 5) - (n.type == 110 || n.type == 115);
            const Json& v = array(n, 3);
            sharedMix = (kind == Transform && v.size() == 4) || (kind == PathMix && v.size() == 2);
            for (size_t i = 0; v.is_array() && i < (std::min)(v.size(), values.size()); ++i)
                values[i] = v.at(i).get<float>();
        }
        if (sharedMix)
            for (int i = channels(kind)-1; i >= 2; --i) values[i] = values[channel(i)];
    }
};

void setCurve(const Key& a, const Key& b, int kind, int count, const Reader& r, Json& key) {
    if (!count) return;
    float fps = r.fps;
    bool legacy = a.node.type == 22 || a.node.type == 82;
    bool constant = kind != Deform && std::equal(a.values.begin(), a.values.begin()+count, b.values.begin());
    if (a.curve == 2 || (constant && (legacy || a.curve == 0))) {
        key["curve"] = "stepped";
        return;
    }
    if (a.curve != 1) return;
    Json curve = Json::array();
    if (legacy) {
        // 3.x uses normalized time/value pairs for the entire segment.
        // 4.x instead expects one absolute Bezier per component.
        float p[4];
        for (int i = 0; i < 4; ++i)
            p[i] = (a.node.type == 22 ? array(a.node,5).at(i) : a.node.get(i+4)).get<float>();
        for (int c = 0; c < count; ++c) {
            float v = a.values[c], d = b.values[c] - v;
            if (kind == Deform) { v = 0; d = 1; }
            for (int i : {0, 2}) {
                curve.push_back((a.time + (b.time - a.time)*p[i]) / fps);
                curve.push_back(v + d*p[i+1]);
            }
        }
    } else {
        const Json& left = array(a.node,4);
        const Json& right = array(b.node,4);
        const int stride = a.node.type == 110 ? 4 : 5;
        for (int c = 0; c < count; ++c) {
            int i = a.channel(c)*stride, j = b.channel(c)*stride;
            if (left.at(i+3) != a.values[c] || right.at(j+1) != b.values[c]) constant = false;
            curve.push_back(left.at(i+2).get<float>() / fps);
            curve.push_back(left.at(i+3).get<float>() / (kind == SliderTime ? r.sliderUnits() : 1));
            curve.push_back(right.at(j).get<float>() / fps);
            curve.push_back(right.at(j+1).get<float>() / (kind == SliderTime ? r.sliderUnits() : 1));
        }
        if (constant) {
            key["curve"] = "stepped";
            return;
        }
    }
    key["curve"] = std::move(curve);
}

std::string tint(const Key& key, int start, int count) {
    const char* hex = "0123456789abcdef";
    std::string s;
    for (int i = start; i < start+count; ++i) {
        int channel = int(std::clamp(key.values[i], 0.f, 1.f)*255.f + 0.5f);
        s += hex[channel >> 4];
        s += hex[channel & 15];
    }
    return s;
}

Json eventValues(const Node& node, bool definition) {
    int base = definition ? 3 : 2;
    Json data{{"int", node.get(base)}, {"float", node.get(base+1)}, {"string", node.get(base+2)}};
    if (definition && node.get(6).is_string() && node.get(6) != "") data["audio"] = node.get(6);
    int volume = definition ? 8 : 5;
    if (node.get(volume).is_number()) {
        data["volume"] = node.get(volume);
        data["balance"] = node.get(volume+1);
    }
    return data;
}

Json& track(Reader& r, Json& out, const Node& group, const Node& t, int kind, bool dark) {
    static const char* boneTypes[] = {"rotate","translate","scale","shear"};
    static const char* axisTypes[] = {"translatex","translatey","scalex","scaley","shearx","sheary"};
    static const char* physicsTypes[] = {"inertia","strength","damping","mass","wind","gravity","mix","reset"};
    auto name = [&](Node* n) { if (!n) r.fail(); return n->name(); };
    if (kind >= Rotate && kind <= Shear)
        return out["bones"][name(group.ref(1))][boneTypes[kind]];
    if (isAxis(kind))
        return out["bones"][name(group.ref(1))][axisTypes[kind-TranslateX]];
    if (kind >= PhysicsInertia && kind <= PhysicsReset)
        return out["physics"][name(t.ref(11))][physicsTypes[kind-PhysicsInertia]];
    if (kind >= GlobalInertia && kind <= GlobalMix)
        return out["physics"][""][physicsTypes[kind-GlobalInertia]];
    switch (kind) {
    case GlobalReset: return out["physics"][""]["reset"];
    case Inherit: return out["bones"][name(group.ref(1))]["inherit"];
    case Event: return out["events"];
    case DrawOrder: return out["drawOrder"];
    case Attachment: return out["slots"][name(t.ref(3))]["attachment"];
    case Color: return out["slots"][name(t.ref(3))][dark ? "rgba2" : "rgba"];
    case RGB: return out["slots"][name(t.ref(3))][dark ? "rgb2" : "rgb"];
    case Alpha: return out["slots"][name(t.ref(3))]["alpha"];
    case Ik: return out["ik"][name(t.ref(6))];
    case Transform: return out["transform"][name(t.ref(7))];
    case SliderMix: case SliderTime:
        return out["slider"][name(t.ref(12))][kind == SliderTime ? "time" : "mix"];
    case Position: case Spacing: case PathMix:
        return out["path"][name(t.ref(8))][kind == Position ? "position" : kind == Spacing ? "spacing" : "mix"];
    case Deform: case Sequence: {
        Node* attachment = t.ref(10) ? t.ref(10) : t.ref(5);
        if (!attachment) r.fail();
        auto skin = attachment->ref(32) ? attachment->ref(32)->name() : "default";
        auto slot = name(attachment->ref(0));
        auto key = name(attachment->ref(4) ? attachment->ref(4) : attachment);
        return out["attachments"][skin][slot][key][kind == Sequence ? "sequence" : "deform"];
    }
    default: r.fail();
    }
}

void emit(Reader& r, const Node& group, const Node& t, Json& out) {
    int kind = t.ref(1) ? legacyTrack(number(t,1)) : number(t,9);
    if (kind < 0) r.fail();
    if ((kind == Deform || kind == Sequence) && t.ref(5) && t.ref(5)->get(5) == false) return;
    bool dark = t.ref(3) && t.ref(3)->get(12) == true && t.ref(3)->ref(11);
    int count = curves(kind);
    if (!dark && kind == Color) count = 4;
    if (!dark && kind == RGB) count = 3;
    std::vector<Key> frames;
    frames.reserve(t.list(2).size());
    for (auto* node : t.list(2)) {
        Key current(*node,kind);
        // Old rotate timelines interpolated through the shortest arc.
        // Current runtimes interpolate the unwrapped angle directly.
        if (kind == Rotate && r.line < 40 && !frames.empty()) {
            float previous = frames.back().values[0];
            current.values[0] = previous + std::remainder(current.values[0] - previous, 360.f);
        }
        frames.push_back(current);
    }
    if (frames.empty()) return;
    auto& list = track(r, out, group, t, kind, dark);
    for (size_t i = 0; i < frames.size(); ++i) {
        const Key& current = frames[i];
        const Node& frame = current.node;
        const auto& v = current.values;
        Json key = Json::object();
        switch (kind) {
        case Translate: case Scale: case Shear:
            key = {{"x",v[0]}, {"y",v[1]}};
            break;
        case Inherit:
            // Stored as three independent rotate, scale and reflection flags.
            key["inherit"] = v[0] == 0 ? (v[1] == 0 ? "onlyTranslation" : "noRotationOrReflection")
                : v[1] != 0 ? "normal" : v[2] != 0 ? "noScale" : "noScaleOrReflection";
            break;
        case Attachment: {
            auto* attachment = frame.ref(frame.type == 82 ? 13 : 6);
            key["name"] = attachment && attachment->get(5) != false ? Json(attachment->name()) : Json(nullptr);
            break;
        }
        case Color: case RGB:
            key[dark ? "light" : "color"] = tint(current, 0, kind == Color ? 4 : 3);
            if (dark) key["dark"] = tint(current,kind == Color ? 4 : 3,3);
            break;
        case Deform: {
            auto& data = array(frame, frame.type == 22 ? 11 : frame.type == 82 ? (frame.ref(16) ? 16 : 12) : 9);
            if (data.is_array() && !data.empty()) {
                key["vertices"] = data;
                deformVertices(r, key["vertices"], t.ref(5));
            }
            break;
        }
        case Sequence: {
            static const char* modes[] = {"hold","once","loop","pingpong","onceReverse","loopReverse","pingpongReverse"};
            if (!(v[0] >= 0 && v[0] < 7)) r.fail();
            key = {{"mode",modes[int(v[0])]}, {"index",v[1]}, {"delay",v[2]}};
            break;
        }
        case Event: {
            auto* event = frame.ref(frame.type == 22 ? 9 : frame.type == 82 ? 14 : 7);
            if (!event || !event->ref(1)) r.fail();
            key = eventValues(*event,false);
            key["name"] = event->ref(1)->name();
            break;
        }
        case DrawOrder:
            for (auto* item : frame.list(frame.type == 22 ? 10 : frame.type == 82 ? 15 : 8)) {
                if (!item->ref(0)) r.fail();
                key["offsets"].push_back({{"slot",item->ref(0)->name()}, {"offset",item->get(1)}});
            }
            break;
        case Ik:
            key = {{"mix",v[0]}, {"softness",v[1]}, {"stretch",v[2]!=0}, {"compress",v[3]!=0}, {"bendPositive",v[4]>0}};
            break;
        case Transform:
            key = {{"mixRotate",v[0]}, {"mixX",v[1]}, {"mixY",v[2]}, {"mixScaleX",v[3]}, {"mixScaleY",v[4]}, {"mixShearY",v[5]}};
            break;
        case PathMix:
            key = {{"mixRotate",v[0]}, {"mixX",v[1]}, {"mixY",v[2]}};
            break;
        case PhysicsReset: case GlobalReset: break;
        case SliderTime: key["value"] = v[0]/r.sliderUnits(); break;
        default: key["value"] = v[0]; break;
        }
        key["time"] = current.time/r.fps;
        if (i+1 < frames.size()) setCurve(current,frames[i+1],kind,count,r,key);
        list.push_back(std::move(key));
    }
}
} // namespace

void animations(Reader& r, Node& skeleton, Json& out) {
    if (!(r.fps > 0)) r.fail();
    for (auto* event : skeleton.list(10))
        out["events"][event->name()] = eventValues(*event,true);
    auto& data = out["animations"] = Json::object();
    for (auto* anim : skeleton.list(7)) {
        if (anim->get(5) == 0) continue;
        Json result = Json::object();
        for (auto* group : anim->list(2))
            for (auto* timeline : group->list(2)) emit(r,*group,*timeline,result);
        // Projects group event keys by definition, runtimes use one time-sorted track.
        if (auto events = result.find("events"); events != result.end())
            std::stable_sort(events->begin(), events->end(), [](const Json& a,const Json& b) {
                return a.at("time") < b.at("time");
            });
        data[anim->name()] = std::move(result);
    }
}
} // namespace sae::assets::project
