"""Build private, symbol-isolated copies of the official 3.5 and 3.6 C runtimes."""
from pathlib import Path
import re
import sys

source, output = map(Path, sys.argv[1:])
version = output.name.replace('.', '')
prefix = 'sae' + version + '_'


def write(name, text):
    dst = output / name
    dst.parent.mkdir(exist_ok=True, parents=True)
    if not dst.exists() or dst.read_text('utf8') != text:
        dst.write_bytes(text.encode())


def patch(text, old, new):
    if old not in text:
        raise ValueError(f'{version}: missing {old}')
    return text.replace(old, new)


# Prefix the C API and all generated array types before token pasting.
files = list((source / 'include/spine').glob('*.h')) + list((source / 'src/spine').glob('*.[ch]'))
symbols = {'saMalloc', 'saRealloc', 'saFree', 'saInvalid', 'saMissing', 'saAdditive'}
if version == '35':
    symbols.update('_malloc _calloc _free _setMalloc _setDebugMalloc _setFree _readFile'.split())
for file in files:
    text = file.read_text('utf8')
    symbols.update(re.findall(r'\b(?:_?sp[A-Z]|_?Json_|_Entry_|_SkinHashTableEntry_)\w*', text))
    if file.suffix == '.c':
        symbols.update(re.findall(r'^(?!static )[\w ]+\**\s+(\w+) *\([^;\n]*\) *\{', text, re.M))
write('include/prefix.h', ''.join(f'#define {s} {prefix}{s}\n' for s in sorted(symbols)))
preamble = """#include <stddef.h>
#include <prefix.h>
void *saMalloc(size_t);
void *saRealloc(void *, size_t);
void saFree(void *);
void saInvalid(void);
"""

for file in files:
    text = file.read_text('utf8')
    name = file.name
    if name == 'PathConstraint.h':
        text = patch(text, 'float position, spacing,', 'int saeCount, saeClosed; float position, spacing,')
    if name == 'PathConstraint.c':
        guard = '(attachment == 0) || (attachment->super.super.type != SP_ATTACHMENT_PATH)'
        text = patch(text, guard, f'!self->saeCount && ({guard})')
        text = patch(text, 'verticesLength = path->super.worldVerticesLength',
                     'verticesLength = self->saeCount ? self->saeCount : path->super.worldVerticesLength')
        text = patch(text, 'closed = path->closed;', 'closed = self->saeCount ? self->saeClosed : path->closed;')
        text = patch(text, 'if (!path->constantSpeed)', 'if (!self->saeCount && !path->constantSpeed)')
        text = patch(text, '\n\tif (closed) {', """
    if (self->saeCount) {
        world = self->world;
        verticesLength = self->saeCount;
        curveCount = (verticesLength - 2) / 6;
    } else if (closed) {""")
    if name == 'extension.c':
        for old, new in [('malloc', 'saMalloc'), ('free', 'saFree'), ('realloc', 'saRealloc')]:
            if old != 'realloc' or version == '36':
                text = patch(text, ') = ' + old + ';', ') = ' + new + ';')
    if name == 'Skeleton.c':
        if version == '35':
            text = patch(text, 'if (attachment->type == SP_ATTACHMENT_PATH)',
                         'if (attachment && attachment->type == SP_ATTACHMENT_PATH)')
        text = text.replace(')realloc(', ')saRealloc(')
    if name == 'Animation.c':
        # AnimationState has a fixed 128-entry event buffer. The engine schedules
        # events directly from timelines, so skip the redundant callback collection.
        text = patch(text, 'if (!firedEvents) return;', 'if (!firedEvents || *eventsCount >= 128) return;')
        text = patch(text, 'firedEvents[*eventsCount] = self->events[frame];',
                     'if (*eventsCount >= 128) return;\n\t\tfiredEvents[*eventsCount] = self->events[frame];')
    if name == 'AnimationState.c':
        # Keep the native interruption and fade clocks. Redirect only additive entries
        # (userData is the adapter instance) before the legacy overwrite path runs.
        text = patch(text, 'if (mix == 1) {', """
        if (current->userData) {
            saAdditive(current, skeleton, animationTime, mix, 0);
        } else if (mix == 1) {""")
        weight = 'alpha' if version == '35' else 'alphaMix'
        op = ('alpha = from->alpha * entry->mixAlpha * (1 - mix);' if version == '35'
              else 'alphaMix = alphaDip * (1 - mix);')
        text = patch(text, op, op + """
        if (from->userData) {
            saAdditive(from, skeleton, animationTime, """ + weight + """, 1);
            timelineCount = 0;
        }""")
        text = ('#include <spine/AnimationState.h>\n'
                'void saAdditive(spTrackEntry*, struct spSkeleton*, float, float, int);\n' + text)
        # No empty tracks in the adapter. Never share a global allocated on an instance heap.
        start = text.index('if (!SP_EMPTY_ANIMATION) {')
        text = text[:start] + text[text.index('}', start)+1:]
    if name == 'VertexAttachment.c' and version == '36':
        # Parallel 3.6 imports must not race on the shared vertex ID.
        text = patch(text, 'static int nextID = 0;', """
#ifdef _MSC_VER
#include <intrin.h>
static volatile long nextID = 0;
#define SAE_NEXT_ID() _InterlockedExchangeAdd(&nextID, 1)
#else
#include <stdatomic.h>
static atomic_int nextID = 0;
#define SAE_NEXT_ID() atomic_fetch_add(&nextID, 1)
#endif""")
        text = patch(text, 'nextID++', 'SAE_NEXT_ID()')
    if name == 'Json.c':
        # Keep the parser error cursor local to each 3.5/3.6 import thread.
        text = patch(text, 'static const char* ep;', """
#ifdef _MSC_VER
static __declspec(thread) const char* ep;
#else
static _Thread_local const char* ep;
#endif""")
    if name == 'BoneData.h':
        text = patch(text, 'float length;', 'float length; unsigned int rgba;')
    if name == 'PathAttachment.h':
        text = patch(text, 'int lengthsLength;', 'int lengthsLength; unsigned int rgba;')
    if name == 'SkeletonJson.c':
        op = 'path->closed = Json_getInt(attachmentMap, "closed", 0);'
        text = patch(text, op, op + """
        {
            const char *c = Json_getString(attachmentMap, "color", 0);
            path->rgba = c && strlen(c) == 8 ? (unsigned int)strtoul(c, NULL, 16) : 0xff7f00ffu;
        }""")
        # The editor hash is optional. MALLOC_STR calls strlen on its argument.
        text = patch(text, 'Json_getString(skeleton, "hash", 0)', 'Json_getString(skeleton, "hash", "")')
        if version == '35':
            # Do not change the AE process locale.
            text = re.sub(r'^.*(?:oldLocale|setlocale\().*\n', '', text, flags=re.M)
        op = 'data->length = Json_getFloat(boneMap, "length", 0) * self->scale;'
        text = patch(text, op, op + """
        {
            const char *tint = Json_getString(boneMap, "color", 0);
            if (tint && strlen(tint) == 8) data->rgba = (unsigned int)strtoul(tint, NULL, 16);
        }""")
    if name == 'SkeletonBinary.c':
        start = text.index('path->closed = readBoolean(input);')
        skip = 'if (nonessential) readInt(input); /* Skip color. */'
        pos = text.index(skip, start)
        text = text[:pos] + 'path->rgba = nonessential ? (unsigned int)readInt(input) : 0xff7f00ffu;' + text[pos+len(skip):]
        text = patch(text, 'return *input->cursor++;', 'if (input->cursor >= input->end) saInvalid();\n\treturn *input->cursor++;')
        op = 'string = MALLOC(char, length);'
        text = patch(text, op, 'if (length < 1 || length - 1 > input->end - input->cursor) saInvalid();\n\t' + op)
        text = patch(text, 'readInt(input); /* Skip bone color. */', 'data->rgba = (unsigned int)readInt(input);')
    if name == 'Skin.c':
        # Composite skins clear borrowed references before being freed.
        text = patch(text, 'spAttachment_dispose(self->attachment);', 'if (self->attachment) spAttachment_dispose(self->attachment);')
    if name == 'AtlasAttachmentLoader.c':
        text = patch(text, 'spAtlasRegion* region = spAtlas_findRegion(self->atlas, path);',
                     'extern spAtlasRegion* saMissing(spAtlas*, const char*);\n'
                     '\t\tspAtlasRegion* region = spAtlas_findRegion(self->atlas, path);\n'
                     '\t\tif (!region) region = saMissing(self->atlas, path);')
    if file.suffix == '.c':
        text = preamble + text
    write(('include/spine/' if file.parent.parent.name == 'include' else 'src/') + name, text)
