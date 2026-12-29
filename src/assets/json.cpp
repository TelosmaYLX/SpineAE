#include "sae/language.h"
#include "internal.h"
#include "project.h"
#include <stdexcept>

namespace sae::assets {
using Json = nlohmann::json;

template<class J> static void validateMesh(const J& a, size_t bones) {
    if (!a.contains("uvs")) return; // linked mesh
    const auto& uv = a.at("uvs");
    const auto& vertices = a.at("vertices");
    const auto& triangles = a.at("triangles");
    if (uv.size() % 2 || triangles.size() % 3) throw std::runtime_error(sae::tr("网格数据不完整","Incomplete mesh data"));
    for (auto& i : triangles)
        if (!i.is_number_integer() || i.template get<size_t>() >= uv.size()/2)
            throw std::runtime_error(sae::tr("网格索引越界","Mesh index out of range"));
    if (vertices.size() == uv.size()) return;
    size_t p = 0;
    for (size_t i = 0; i < uv.size()/2; ++i) {
        int count = vertices.at(p++).template get<int>();
        if (count <= 0 || count > int(bones)) throw std::runtime_error(sae::tr("网格权重无效","Invalid mesh weights"));
        for (int j = 0; j < count; ++j, p += 4)
            if (vertices.at(p).template get<size_t>() >= bones) throw std::runtime_error(sae::tr("网格骨骼索引越界","Mesh bone index out of range"));
    }
    if (p != vertices.size()) throw std::runtime_error(sae::tr("网格顶点数量不匹配","Incorrect mesh vertex count"));
}

template<class J> static void gather(const J& skin, size_t bones, Dependencies& deps) {
    for (const auto& slot : skin) {
        for (const auto& [key, a] : slot.items()) {
            auto type = a.value("type", "region");
            if (type != "region" && type != "mesh" && type != "linkedmesh") continue;
            if (type == "mesh") validateMesh(a, bones);
            auto name = a.value("path", a.value("name", key));
            if (!a.contains("sequence")) {
                deps.images.insert(name);
                continue;
            }
            auto& seq = a.at("sequence");
            int start = seq.value("start",1), count = seq.at("count").template get<int>(), digits = seq.value("digits",0);
            if (count < 1 || count > 100000 || digits < 0 || digits > 32 || seq.value("setupIndex",0) < 0)
                throw std::runtime_error(sae::tr("序列帧参数无效","Invalid image sequence settings"));
            deps.sequencePixels += a.value("width",0.) * a.value("height",0.) * count;
            for (int i = 0; i < count; ++i) {
                auto n = std::to_string(int64_t(start)+i);
                if (n.size() < size_t(digits)) n.insert(0, digits-n.size(), '0');
                deps.images.insert(name+n);
            }
        }
    }
}

template<class J> static Dependencies inspect(const J& data) {
    Dependencies deps;
    auto& header = data.at("skeleton");
    auto& bones = data.at("bones");
    if (!bones.is_array() || bones.empty()) throw std::runtime_error(sae::tr("缺少根骨骼","Missing root bone"));
    std::set<std::string> names;
    for (auto& bone : bones) {
        if (bone.contains("parent") && !names.count(bone.at("parent").template get<std::string>()))
            throw std::runtime_error(sae::tr("未找到父骨骼","Parent bone not found"));
        if (!names.insert(bone.at("name").template get<std::string>()).second)
            throw std::runtime_error(sae::tr("骨骼重名","Duplicate bone name"));
    }
    if (data.contains("slots")) for (auto& slot : data.at("slots"))
        if (!names.count(slot.at("bone").template get<std::string>())) throw std::runtime_error(sae::tr("插槽骨骼不存在","Slot bone not found"));
    if (data.contains("physics")) for (auto& c : data.at("physics"))
        if (c.value("fps",60.0) <= 0) throw std::runtime_error(sae::tr("物理频率无效","Invalid physics frequency"));
    deps.folder = header.value("images", "");
    if (data.contains("skins"))
        for (auto& skin : data.at("skins")) {
            if (data.at("skins").is_object()) gather(skin, bones.size(), deps);
            else if (skin.contains("attachments")) gather(skin.at("attachments"), bones.size(), deps);
        }
    return deps;
}

Dependencies project::inspectProject(const project::Json& data) { return inspect(data); }

Dependencies inspectJson(const std::vector<uint8_t>& bytes) {
    try {
        // Keep syntax validation for the entire document. Decline the
        // animation subtree at its opening token so no keyframe DOM is built.
        bool animation=false;
        const auto data = Json::parse(bytes.begin(),bytes.end(),[&](int depth,Json::parse_event_t event,Json& value) {
            using Event=Json::parse_event_t;
            if (depth==1 && event==Event::key) animation=value=="animations";
            if (depth==1 && animation && (event==Event::object_start || event==Event::array_start)) {
                animation=false;
                return false;
            }
            return true;
        });
        return inspect(data);
    } catch (const Json::exception& e) {
        throw std::runtime_error(std::string(sae::tr("无法读取骨架文件，请检查文件是否损坏\nJSON 错误码 ","Cannot read skeleton. Check for file corruption.\nJSON error code ")) + std::to_string(e.id));
    }
}
}
