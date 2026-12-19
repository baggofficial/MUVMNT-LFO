"""Rebuild the self-contained Max Audio Effect with Python 3."""
import json
from pathlib import Path
import struct

root = Path(__file__).parent
boxes, lines = [], []


def box(text, x, y, ins=1, outs=1, kind='newobj', w=130, h=22, **props):
    identifier = 'obj-' + str(len(boxes) + 1)
    if text:
        props['text'] = text
    boxes.append(dict(box=dict(id=identifier, maxclass=kind, numinlets=ins,
                               numoutlets=outs, patching_rect=[x, y, w, h], **props)))
    return identifier


def connect(src, outlet, dest, inlet=0):
    lines.append(dict(patchline=dict(source=[src, outlet], destination=[dest, inlet])))


def label(text, y, size, colour, bold=0):
    return box(text, 20, y, outs=0, kind='comment', w=254, h=24, presentation=1,
               presentation_rect=[14, y, 254, 24], fontsize=size, fontface=bold,
               fontname='Arial', textcolor=colour)


mint = [0.39, 0.91, 0.78, 1.]
white = [0.95, 0.96, 1., 1.]
muted = [0.68, 0.73, 0.8, 1.]
label('MUVMNT   /   LIVE SYNC', 9, 12, mint, 1)
status = label('Waiting for Live', 41, 16, white, 1)
detail = label('Reading the Set…', 67, 12, muted)
label('SYNC ONLY     •     AUDIO PASSES THROUGH', 133, 10, muted, 1)
label('Turn off before removing this device', 101, 12, white)
audio = dict(ins=2, outs=2, outlettype=['signal', 'signal'])
source = box('plugin~', 310, 20, **audio)
sink = box('plugout~', 310, 110, **audio)
for ch in range(2):
    connect(source, ch, sink, ch)
ready = box('live.thisdevice', 500, 20, outs=3)
defer = box('deferlow', 500, 80)
connect(ready, 0, defer)
js = box('', 20, 200, ins=1, outs=4, kind='v8.codebox', w=780, h=240,
         filename='none', code=(root / 'companion.js').read_text(encoding='utf8'),
         outlettype=[''] * 4, saved_object_attributes=dict(parameter_enable=0))
connect(defer, 0, js)
connect(js, 2, status)
connect(js, 3, detail)

# Static slots avoid modifying the patch while Live is processing audio.
count = 32
route = 'route ' + ' '.join(map(str, range(count)))
mapping = box(route, 20, 480, count + 1, count + 1, w=760)
values = box(route, 20, 520, count + 1, count + 1, w=760)
connect(js, 0, mapping)
connect(js, 1, values)
for i in range(count):
    x, y = 20 + i % 4 * 246, 590 + i // 4 * 90
    prefix = box('prepend id', x + 84, y)
    remote = box('live.remote~ @normalized 1 @smoothing 0', x, y + 34, 2, 1, w=236)
    connect(mapping, i, prefix)
    connect(prefix, 0, remote, 1)
    connect(values, i, remote)

patch = dict(fileversion=1, appversion=dict(major=9, minor=0, revision=0,
             architecture='x64', modernui=1), classnamespace='box',
             rect=[100, 100, 1020, 740], openrect=[0, 0, 276, 169], devicewidth=276.,
             openinpresentation=1, bgcolor=[0.075, 0.1, 0.14, 1.],
             boxes=boxes, lines=lines, autosave=0)
data = json.dumps(dict(patcher=patch), indent=2).encode() + b'\n\0'
header = struct.pack('<4sI4s4sII4sI', b'ampf', 4, b'aaaa', b'meta', 4, 0, b'ptch', len(data))
(root / 'MUVMNT Live Sync.amxd').write_bytes(header + data)
