"""Exact-key trimming of verified motion-only MDLs. No resampling."""
from bisect import bisect_right
import math
import struct
from . import motion


def _channels(raw):
    version, chunks = motion.sections(raw)
    if set(chunks) != {2, 3}:
        raise ValueError('expected a motion-only bank')
    rig = motion.skeleton(chunks[2])
    data = chunks[3]
    channels = list(motion.tracks(data))
    start, end = struct.unpack_from('<ff', data, len(data)-8)
    seen = set()
    common = None
    for bone, kind, offset, count, stride in channels:
        if bone not in rig or kind not in (9, 10) or (bone, kind) in seen:
            raise ValueError('invalid channel '+bone)
        seen.add((bone, kind))
        times = [struct.unpack_from('<f', data, offset+i*stride)[0] for i in range(count)]
        if len(set(times)) != count or times[0] < start or times[-1] > end:
            raise ValueError('ambiguous or out-of-range timestamp '+bone)
        common = set(times) if common is None else common.intersection(times)
    if not common or len(common)<2:
        raise ValueError('no shared key interval')
    return version, chunks, channels, sorted(common)


def boundaries(raw):
    return _channels(raw)[3]


def trim(raw, start, end, events=None):
    """Keep both endpoints. Events use absolute source seconds, output uses clip seconds."""
    version, chunks, channels, keys = _channels(raw)
    start, end = _snap(keys,start), _snap(keys,end)
    if start>=end:
        raise ValueError('empty or reversed interval')
    duration = struct.unpack('<f',struct.pack('<f',end-start))[0]
    rebased = {}
    for name, t in (events or {}).items():
        if (not isinstance(name,str) or not name or type(t) not in (int,float)
                or not math.isfinite(t) or not start-0.000005<=t<=end+0.000005):
            raise ValueError('event outside slice '+str(name))
        rebased[name] = duration if t >= end else max(0.0, min(duration,t-start))
    data = chunks[3]
    output = bytearray(data[:4])
    cursor = 4
    for bone, kind, offset, count, stride in channels:
        output.extend(data[cursor:offset-4])
        rows = bytearray()
        for i in range(count):
            pos = offset+i*stride
            t, = struct.unpack_from('<f',data,pos)
            if start<=t<=end:
                rows.extend(struct.pack('<f',t-start))
                rows.extend(data[pos+4:pos+stride])
        output.extend(struct.pack('<I',len(rows)//stride))
        output.extend(rows)
        cursor = offset+count*stride
    output.extend(struct.pack('<ff',0,end-start))
    body = struct.pack('<II',2,len(chunks[2]))+chunks[2]+struct.pack('<II',3,len(output))+output
    result = struct.pack('<4sII',b'MDL ',version,len(body))+body+b'\xff'*4
    _, _, check, verified = _channels(result)
    if len(check)!=len(channels) or verified[0]!=0 or verified[-1]!=duration:
        raise ValueError('failed slice verification')
    return result, rebased


def _snap(keys, value):
    if type(value) not in (int,float) or not math.isfinite(value):
        raise ValueError('invalid boundary')
    matched = [k for k in keys if abs(k-value)<=0.000005]
    if len(matched)!=1:
        raise ValueError('boundary must match a shared key')
    return matched[0]


def partition(raw, cuts, events):
    """Closed pose intervals, right-owned events at internal seams. Keep source times."""
    keys = boundaries(raw)
    points = [_snap(keys,t) for t in cuts]
    if len(points)<2 or any(a>=b for a,b in zip(points,points[1:])):
        raise ValueError('need strictly increasing shared keys')
    if not isinstance(events,dict):
        raise ValueError('events must be a name to seconds mapping')
    parts = [(a,b,{}) for a,b in zip(points,points[1:])]
    for name,t in events.items():
        if not isinstance(name,str) or not name or type(t) not in (int,float) or not math.isfinite(t):
            raise ValueError('invalid event '+str(name))
        # Snap decimal representations of float32 boundary times, once per event.
        nearby = [p for p in points if abs(t-p)<=0.000005]
        if len(nearby)>1:
            raise ValueError('ambiguous event '+name)
        stamp = nearby[0] if nearby else t
        if not points[0]<=stamp<=points[-1]:
            raise ValueError('event outside sequence '+name)
        index = min(bisect_right(points,stamp)-1,len(parts)-1)
        parts[index][2][name] = stamp
    return parts


def seam(left, right):
    """Check translation and rotation continuity of two converted clips."""
    def endpoints(raw,last):
        _,chunks,channels,keys = _channels(raw)
        rows = {}
        for bone,kind,pos,n,stride in channels:
            off = pos+(n-1)*stride if last else pos
            t, = struct.unpack_from('<f',chunks[3],off)
            if t!=keys[-1 if last else 0]:
                raise ValueError('unaligned endpoint '+bone)
            rows[bone,kind] = struct.unpack_from('<3f' if kind==9 else '<4f',chunks[3],off+4)
        return rows
    a,b = endpoints(left,True),endpoints(right,False)
    if a.keys()!=b.keys():
        raise ValueError('channel mismatch at seam')
    distance,rotation = 0.0,0.0
    for key,v in a.items():
        if key[1]==9:
            distance=max(distance,math.dist(v,b[key]))
        else:
            dot=abs(motion._qdot(motion._qnorm(v),motion._qnorm(b[key])))
            rotation=max(rotation,math.degrees(2*math.acos(min(1.0,dot))))
    return dict(channels=len(a),max_translation=distance,max_degrees=rotation)
