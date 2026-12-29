"""Apply narrow compatibility fixes to build copies for Spine C++. Never edit the archive."""
from pathlib import Path
import sys

source, output = map(Path, sys.argv[1:])


def write(name, data):
    dst = output / name
    dst.parent.mkdir(exist_ok=True, parents=True)
    if not dst.exists() or dst.read_bytes() != data:
        dst.write_bytes(data)


def patch(text, original, replacement):
    if original not in text:
        raise RuntimeError(f"Unsupported runtime snapshot at {source}: missing {original}")
    return text.replace(original, replacement)


line = output.name
legacy = line in ('3.7', '3.8')
modern = line in ('4.3', '5.0')
for header in (source / 'include/spine').glob('*.h'):
    data = header.read_bytes()
    # 3.7 has neither a mutable atlas accessor nor skin-required bones.
    if line == '3.7' and header.name == 'Atlas.h':
        data = patch(data.decode(), 'Vector<AtlasRegion *> _regions;',
                     'Vector<AtlasRegion *> _regions; public: auto &getRegions() { return _regions; } private:').encode()
    if line == '3.7' and header.name == 'Bone.h':
        data = patch(data.decode(), 'public:', 'public: bool isActive() const { return true; }').encode()
    # 4.3+ hides the persistent physics state. Give only the adapter snapshot code access.
    if modern and header.name == 'PhysicsConstraint.h':
        data = ('namespace adapter { struct Snapshots; }\n' + patch(data.decode(), 'bool _reset;',
                'friend struct ::adapter::Snapshots; bool _reset;')).encode()
    if legacy and header.name in ('BoneData.h', 'PathAttachment.h'):
        text = patch(data.decode(), 'public:', 'public:\n\tColor &getColor() { return _color; }')
        text = patch(text, 'private:', 'private:\n\tColor _color;')
        data = ('#include <spine/Color.h>\n' + text).encode()
    if line == '4.3' and header.name == 'SkeletonBinary.h':
        text = data.decode()
        for cast in ('signed', 'unsigned'):
            op = f'return ({cast} char) *cursor++;'
            text = patch(text, op, 'if (cursor >= end) throw std::runtime_error("Truncated Spine binary");\n' + op)
        op = 'string = SpineExtension::alloc<char>(length, __FILE__, __LINE__);'
        text = patch(text, op, 'if (length < 1 || length - 1 > end - cursor) '
                     'throw std::runtime_error("Invalid Spine string length");\n' + op)
        data = ('#include <stdexcept>\n' + text).encode()
    if header.name in ('Vector.h', 'Array.h'):
        # Release builds remove assert(). Keep checks for indices supplied by exported files.
        text = patch(data.decode(), 'assert(inIndex < _size);',
                     'if (inIndex >= _size) throw std::out_of_range("Spine index");')
        data = ('#include <stdexcept>\n' + text).encode()
    if modern and header.name == 'Slider.h':
        data = patch(data.decode(), 'Slider(SliderData &data, Skeleton &skeleton);',
                     'float saeTime = 0, saeWeight = 0; bool saeAdditive = false;\n'
                     '        Slider(SliderData &data, Skeleton &skeleton);').encode()
    if header.name == 'PathConstraint.h':
        data = data.replace(b'PathAttachment& path', b'PathAttachment &path')
        data = patch(data.decode(), 'PathAttachment &path,', 'PathAttachment *path,').encode()
        data = patch(data.decode(), '_world;', """_world;
    public:
        int saeCount = 0;
        bool saeClosed = false;
        auto &saeWorld() { return _world; }
    private:""").encode()
    write('include/spine/' + header.name, data)

binary = (source / 'src/spine/SkeletonBinary.cpp').read_text(encoding='utf8')
if not modern:
    binary = patch(binary, 'return *input->cursor++;',
                   'if (input->cursor >= input->end) throw std::runtime_error("Truncated Spine binary");\n'
                   '\treturn *input->cursor++;')
    binary = patch(binary, 'string = SpineExtension::alloc<char>(length, __FILE__, __LINE__);',
                   'if (length < 1 || length - 1 > input->end - input->cursor) '
                   'throw std::runtime_error("Invalid Spine string length");\n'
                   '\tstring = SpineExtension::alloc<char>(length, __FILE__, __LINE__);')
# 3.8 discards the optional editor tint. Expose it through the same API as 4.2.
json = (source / 'src/spine/SkeletonJson.cpp').read_text(encoding='utf8')
if line == '3.7':
    binary = patch(binary, '/* Skip bone color. */\n\t\t\treadInt(input);', 'readColor(input, data->getColor());')
if line == '3.8':
    binary = patch(binary, 'readInt(input); /* Skip bone color. */', 'readColor(input, data->getColor());')
    # 3.8 getBoolean falls back to the default for JSON literals, leaving
    # skin-required bones and constraints active without their skin.
    reader = (source / 'src/spine/Json.cpp').read_text(encoding='utf8')
    number = 'if (value->_type == JSON_NUMBER) return value->_valueFloat != 0;'
    reader = patch(reader, number, number + '''
        if (value->_type == JSON_FALSE) return false;
        if (value->_type == JSON_TRUE) return true;''')
    write('Json.cpp', reader.encode())
    # 3.8.75 uses the same JSON and binary schema as other 3.8 exports; upstream rejects the tag string only.
    binary = patch(binary, 'if ("3.8.75" == skeletonData->_version)', 'if (false)')
    json = patch(json, 'if ("3.8.75" == skeletonData->_version)', 'if (false)')
    # 3.8 dereferences the attachments map even for skins without attachments.
    json = patch(json, 'attachmentsMap = Json::getItem(skinMap, "attachments")->_child',
                 'attachmentsMap = (item = Json::getItem(skinMap, "attachments")) ? item->_child : nullptr')
# Early beta exports kept the preceding line's field names.
if line == '4.0':
    rgba = 'strcmp(timelineMap->_name, "rgba") == 0'
    json = patch(json, rgba, rgba + ' || strcmp(timelineMap->_name, "color") == 0')
    # 4.0.05-beta shared rotation, translation, scale and shear property names with 3.x.
    for key, old in [('mixRotate', 'rotateMix'), ('mixX', 'translateMix'),
                     ('mixScaleX', 'scaleMix'), ('mixShearY', 'shearMix')]:
        for entry in ('constraintMap', 'keyMap', 'nextMap'):
            json = patch(json, f'Json::getFloat({entry}, "{key}", 1)',
                         f'Json::getFloat({entry}, "{key}", Json::getFloat({entry}, "{old}", 1))')
if line == '4.2':
    json = patch(json, 'Json::getString(boneMap, "inherit", "normal")',
                 'Json::getString(boneMap, "inherit", Json::getString(boneMap, "transform", "normal"))')
    # 4.2 beta sometimes qualified slots but omitted folders in skins and timelines.
    # Prefer exact names and reject ambiguous short names.
    anchor = 'using namespace spine;'
    # 4.2.32-beta through 4.2.43-beta omit 500 in both export formats.
    # By 4.2.61-beta, the omitted limit is 5000. Explicit values always win.
    limit = anchor + """
static float defaultPhysicsLimit(const String &version) {
    const char *tag = version.buffer();
    return tag && version.length() == 11 && strcmp(tag + 6, "-beta") == 0 &&
        strcmp(tag, "4.2.32-beta") >= 0 && strcmp(tag, "4.2.43-beta") <= 0 ? 500.f : 5000.f;
}
"""
    binary = patch(binary, anchor, limit)
    binary = patch(binary, 'readFloat(input) : 5000)', 'readFloat(input) : defaultPhysicsLimit(skeletonData->getVersion()))')
    json = patch(json, 'Json::getFloat(constraintMap, "limit", 5000)',
                 'Json::getFloat(constraintMap, "limit", defaultPhysicsLimit(skeletonData->getVersion()))')
    json = patch(json, anchor, limit + """
static SlotData *findJsonSlot(SkeletonData *data, const String &name) {
    if (!name.length()) return nullptr;
    SlotData *match = data->findSlot(name);
    const char *version = data->getVersion().buffer();
    if (match || !version || !strstr(version, "-beta")) return match;
    auto &slots = data->getSlots();
    for (size_t i = 0; i < slots.size(); ++i) {
        const char *path = slots[i]->getName().buffer();
        const char *slash = path ? strrchr(path, '/') : nullptr;
        if (slash && strcmp(name.buffer(), slash + 1) == 0) {
            if (match) return nullptr;
            match = slots[i];
        }
    }
    return match;
}
""")
    json = patch(json, 'SlotData *slot = skeletonData->findSlot(attachmentsMap->_name);', """
                    SlotData *slot = findJsonSlot(skeletonData, attachmentsMap->_name);
                    if (!slot) {
                        delete skeletonData;
                        setError(root, "Slot not found: ", attachmentsMap->_name);
                        return NULL;
                    }""")
    json = patch(json, 'int slotIndex = ContainerUtil::findIndexWithName(skeletonData->getSlots(), slotName);',
                 'SlotData *slot = findJsonSlot(skeletonData, slotName);\n    int slotIndex = slot ? slot->getIndex() : -1;')
if line == '4.3':
    json = patch(json, 'Json::getString(map, "source", NULL)',
                 'Json::getString(map, "source", Json::getString(map, "parent", NULL))')
if legacy:
    skin = 'data->_length = Json::getFloat(boneMap, "length", 0) * _scale;'
    json = patch(json, skin, skin + """
        if (const char *c = Json::getString(boneMap, "color", 0))
            data->getColor().set(toColor(c, 0), toColor(c, 1), toColor(c, 2), toColor(c, 3));""")
    # These runtimes discard optional path colors in both formats.
    op = 'pathAttatchment->_closed ='
    json = patch(json, op, """
        pathAttatchment->getColor().set(1, 127.f/255, 0, 1);
        if (const char *c = Json::getString(attachmentMap, "color", 0))
            pathAttatchment->getColor().set(toColor(c, 0), toColor(c, 1), toColor(c, 2), toColor(c, 3));
        """ + op)
    skip = binary.index('/* Skip color. */', binary.index('path->_lengths[i]'))
    end = binary.index('readInt(input);', skip) + len('readInt(input);')
    binary = binary[:skip] + 'readColor(input, path->getColor());' + binary[end:]

# Set the editor default before reading optional RGBA, preserving explicit transparent colors.
for_json = 'path->setClosed(' if modern else 'pathAttatchment->_closed ='
for_binary = 'path->setClosed(' if modern else 'path->_closed ='
init = '->getColor().set(1, 127.f/255, 0, 1);\n'
if not legacy:
    json = patch(json, for_json, ('path' if modern else 'pathAttatchment') + init + for_json)
binary = patch(binary, for_binary, 'path' + init + for_binary)
write('SkeletonJson.cpp', json.encode())
write('SkeletonBinary.cpp', ('#include <stdexcept>\n' + binary).encode())

# Independent MFR loads share counters. In 5.0 IDs moved to Attachment
# and shape geometry gained its own version counter.
def atomic_counter(unit, name):
    text = (source / 'src/spine' / unit).read_text(encoding='utf8')
    text = patch(text, f'static int {name} = 0;', f'static std::atomic<int> {name}{{0}};')
    write(unit, ('#include <atomic>\n' + text).encode())


if line == '5.0':
    atomic_counter('Attachment.cpp', 'nextID')
    atomic_counter('ShapeAttachment.cpp', 'nextVersion')
else:
    atomic_counter('VertexAttachment.cpp', 'nextID')

# 4.3+ also assigns sequence IDs when loading ordinary image attachments.
if modern:
    sequence = (source / 'src/spine/Sequence.cpp').read_text(encoding='utf8')
    sequence = patch(sequence, 'return _nextID++;', 'static std::atomic<int> id{0}; return id++;')
    write('Sequence.cpp', ('#include <atomic>\n' + sequence).encode())

# Supply world-space cubics to the runtime's constant-speed solver. The original
# attachment and its weighted vertices remain untouched, even on shared slots.
path = (source / 'src/spine/PathConstraint.cpp').read_text(encoding='utf8')
path = patch(path, 'bool closed = path.', 'bool closed = saeCount ? saeClosed : path.')
speed = 'getConstantSpeed' if modern else 'isConstantSpeed'
path = patch(path, f'if (!path.{speed}())', f'if (!saeCount && !path.{speed}())')
path = patch(path, '\n\tif (closed) {', """
    if (saeCount) {
        verticesLength = saeCount;
        curveCount = (verticesLength - 2) / 6;
    } else if (closed) {""")
if legacy:
    # Fixed distances in 3.7/3.8 are scaled by the attachment's authored length.
    # A replacement mask has its own segment count and no setup-length table.
    scale = 'position *= pathLength / path.getLengths()[curveCount - 1];'
    path = patch(path, scale, 'if (!saeCount) ' + scale)
# Mask cubics are already in world space. No attachment or influence bones are needed.
guard = 'baseAttachment == NULL || !baseAttachment->getRTTI().instanceOf(PathAttachment::rtti)'
path = patch(path, guard, f'!saeCount && ({guard})')
path = patch(path, 'static_cast<PathAttachment *>(baseAttachment)', 'saeCount ? NULL : static_cast<PathAttachment *>(baseAttachment)')
if line == '5.0':
    path = patch(path, 'if (pathAttachment->getUnweightedVertexCount()', 'if (!saeCount) {\n\tif (pathAttachment->getUnweightedVertexCount()')
    path = patch(path, 'size_t boneCount = _bones.size();', '}\n\tsize_t boneCount = _bones.size();')
path = patch(path, 'PathAttachment &path,', 'PathAttachment *path,')
path = patch(path, '*pathAttachment, (int) spacesCount' if modern else '*attachment, ',
             'pathAttachment, (int) spacesCount' if modern else 'attachment, ')
path = patch(path, 'path.getWorldVerticesLength()', '(saeCount ? saeCount : path.getWorldVerticesLength())')
path = patch(path, 'path.', 'path->')
write('PathConstraint.cpp', path.encode())

if modern:
    # Blend after source evaluation, without modifying the pose reused by the IK pass.
    slider = (source / 'src/spine/Slider.cpp').read_text(encoding='utf8')
    pose = 'p.' if line == '4.3' else 'p->'
    condition = '_bone != NULL' if line == '4.3' else '_bone != NULL || slot != NULL'
    slider = patch(slider, f'if ({condition}) {{', f'if ((saeAdditive || saeWeight < 1) && ({condition})) {{')
    slider = patch(slider, f'animation->apply(skeleton, {pose}_time, {pose}_time,',
                   f'float time = {pose}_time;\n'
                   '    if (saeWeight) time += (saeAdditive ? saeTime : saeTime - time) * saeWeight;\n'
                   '    animation->apply(skeleton, time, time,')
    write('Slider.cpp', slider.encode())
