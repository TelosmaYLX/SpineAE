#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sae {
struct EventValues {
    int integer=0;
    float number=0;
    std::string text,audio;
    float volume=0,balance=0;
};
struct Event { std::string name; double time; EventValues values; };
struct Action { std::string name; double duration; std::vector<Event> events; };
struct Bone { std::string name; int parent; float length; uint32_t rgba=0; };
struct Slot { std::string name; int bone, blend; bool hidden=false,hasPath=false,missingImage=false; };
struct Point { std::string name; int slot; };
struct ClipRange { int start, end; };
struct Constraint { std::string name; float step=0; int target=-1; std::vector<int> bones; }; // Step is physics step or slider duration; target is IK target bone, path target slot, or source-driven flag.
struct Rig {
    std::vector<Action> actions;
    std::vector<std::string> skins;
    std::vector<Bone> bones;
    std::vector<Slot> slots;
    std::vector<Point> points;
    std::vector<std::string> events;
    std::vector<Constraint> ik,transform,path,physics,slider;
    std::vector<ClipRange> clipping;
    std::vector<std::string> missing;
    float x=0, y=0, width=0, height=0;
    std::string audioDirectory;
};
}
