#pragma once
#include <nlohmann/json.hpp>
#include <deque>
#include <map>

namespace sae::assets { struct Dependencies; }
namespace sae::assets::project {
using Json=nlohmann::ordered_json;
Dependencies inspectProject(const Json& data);
// Static fields omit their class ID. Give their serializers private IDs
// outside the range of dynamic classes found in the stream.
enum { Project=10, Enum=1000, Empty, FloatArray, Bounds, StringArray, EnumArray,
       Property, EventValue, Ranges, CurveFlags };
struct Node {
    int type=0;
    Json value;
    std::map<int,Json> fields;
    std::map<int,Node*> links;
    std::vector<Node*> items;
    const Json& get(int tag) const {
        static const Json none;
        auto it=fields.find(tag);
        return it==fields.end()?none:it->second;
    }
    Node* ref(int tag) const {
        auto it=links.find(tag);
        return it==links.end()?nullptr:it->second;
    }
    const std::vector<Node*>& list(int tag) const {
        static const std::vector<Node*> none;
        auto* a=ref(tag);
        return a?a->items:none;
    }
    std::string name() const;
};

struct Reader {
    const std::vector<uint8_t>& data;
    size_t pos=0;
    int line=0,schema=0;
    Node* timeline=nullptr;
    float fps=30;
    // Early 4.3 betas store slider values in seconds. Later saves use frames.
    float sliderUnits() const { return schema<=59?1.f:fps; }
    // The project graph can be cyclic. Keep addresses stable while reading.
    std::deque<Node> nodes;
    std::vector<Node*> refs{nullptr,nullptr},values{nullptr,nullptr};
    int depth=0,kind=0,field=0;
    [[noreturn]] void fail() const;
    int u8();
    int var();
    int zig();
    float f32();
    std::string text();
    std::string str();
    Node* obj(Node& n,int tag,int type=0);
    Node* read(int type=0);
    void parse(Node& n,int tag);
};
bool constraintData(Reader&,Node&);
bool constraintField(Reader&,Node&,int tag);
void constraints(Reader&,Node&,Json&);
bool skinField(Reader&,Node&,int tag);
void deformVertices(Reader&,Json& vertices,Node* attachment);
void skins(Reader&,Node&,Json&);
bool animationField(Reader&,Node&,int tag);
bool animationData(Reader&,Node&);
void animations(Reader&,Node&,Json&);
}
