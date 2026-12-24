"""Read unpacked retail #scp files only. Does not infer callback order."""
import struct
import sys
from pathlib import Path


def functions(data):
    assert data[:4] == b'#scp'
    table, size = struct.unpack_from('<II', data, 4)
    result = {}
    for index in range(size):
        start, name = struct.unpack_from('<I24xI', data, table + 32 * index)
        name &= 0x3fffffff
        result[data[name:data.index(b'\0', name)].decode('utf8')] = start
    return result


def check(folder):
    scenes = folder/'scena'
    cmd = (scenes/'scp_cmd.dat').read_bytes()
    entries = functions(cmd)
    for name, signature in [('is_scene_name', '24001801'), ('chr_is_alive', '24014401'),
                            ('event_is_running', '24033300'), ('chr_get_offset_pos', '24014a08')]:
        start = entries[name]
        end = min((n for n in entries.values() if n > start), default=len(cmd))
        assert bytes.fromhex(signature) in cmd[start:end], name
    callbacks = functions((scenes/'system.dat').read_bytes())
    assert {'BeforeLoadMapCallBack', 'AfetrLoadMapCallBack', 'GameOver'} <= callbacks.keys()
    for actor in ('c0000', 'c0010'):
        data = (folder/'ani'/(actor+'.dat')).read_bytes()
        funcs = functions(data)
        assert {'AniDead', 'Common_AniDead'} <= funcs.keys()
        if actor == 'c0000':
            def call(name):
                return struct.pack('<BHBB', 12, list(funcs).index(name), 9, 0)
            assert b'\x00\x04\xfe\xff\xff\x4f' + call('chr_is_alive') in data
            for scene in [b'mp_m1113', b'mp_m1114']:
                offset = data.index(scene+b'\0')
                assert struct.pack('<BBI', 0, 4, 0xc0000000 | offset) + call('is_scene_name') in data
    maps = [functions(p.read_bytes()) for p in scenes.glob('mp_*.dat')]
    assert maps
    print('PASS', folder.name, len(maps), 'maps',
          {key:sum(key in m for m in maps) for key in ('Init', 'EVENT_END_MAP_CHANGE')})


if __name__ == '__main__':
    for locale in ('script', 'script_eng'):
        check(Path(sys.argv[1])/locale)
