"""Read-only installed assets, with conversion output in a temporary directory."""
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import struct
import sys
repo=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(repo/'sdk/python'),str(repo/'scripts')]
from ysx_content_sdk import motion as M, motion_slice as S, font_metrics as F
from convert_motion import generate, sequence, unique_fields


def reject(fn):
    try:
        fn()
    except ValueError:
        return
    raise AssertionError('accepted an invalid input')


def metrics(folder):
    font=folder/'test.fnt'
    header=bytearray(40)
    header[:8]=b'FCV\0\x02\0 \0'
    struct.pack_into('<I',header,8,2)
    header[32:36]=b'FLTI'
    struct.pack_into('<I',header,36,48)
    data=header+struct.pack('<I18xhI18xh',65,10,66,4)
    font.write_bytes(data)
    fonts={'ui':F.advances(font),'message':{'A':20,'B':9}}
    lines=F.inspect({'item.a.name':'AB','talk':'AB\nA{actor}C'},fonts,{'ui':14,'talk':28})
    assert lines[0]['advance']==14 and not lines[0]['overflow']
    assert lines[1]['advance']==29 and lines[1]['overflow']
    assert lines[2]['missing']==['C'] and lines[2]['controls']==['{actor}']
    assert F.inspect({'talk':'A'},fonts)[0]['overflow'] is None
    reject(lambda:F.inspect({'talk':'A'},fonts,{'typo':1}))
    dynamic={'talk':'A{actor}\n%s%s#1C'}
    result=F.inspect(dynamic,fonts,{'message':29},{'talk':['B','B','AA','']})
    assert [r['advance'] for r in result]==[29,49]
    assert [r['overflow'] for r in result]==[False,True]
    partial=F.inspect(dynamic,fonts,{'message':100},{'talk':[None,'B','C','']})
    assert partial[0]['unresolved']==['{actor}'] and partial[1]['missing']==['C']
    assert all(not r['complete'] and r['overflow'] is None for r in partial)
    assert F.inspect({'talk':'AA%s'},fonts,{'message':30})[0]['overflow']
    for bad in ({'bad':[]},{'talk':[]},{'talk':[True]*4},{'talk':['A\n']*4},[]):
        reject(lambda:F.inspect(dynamic,fonts,samples=bad))
    for bad in (data[:-1],data+b'x',b'bad',data[:64]+data[40:64]):
        font.write_bytes(bad)
        reject(lambda:F.advances(font))
    print('PASS FCV metrics, limits, controls, missing glyphs and malformed fonts')


def samples(raw,lo,hi):
    data=M.sections(raw)[1][3]
    for bone,kind,pos,n,stride in M.tracks(data):
        rows=[]
        for i in range(pos,pos+n*stride,stride):
            t,=struct.unpack_from('<f',data,i)
            if lo<=t<=hi:
                rows.append((struct.pack('<f',t-lo),data[i+4:i+stride]))
        yield bone,kind,rows


def slices(folder,game):
    mod=game/'YsX PN Mod/mods/whitecat_ys9'
    path=next(mod.rglob('c9010_motion.mdl'))
    target=next(mod.rglob('c9010.mdl'))
    bank=path.read_bytes()
    keys=S.boundaries(bank)
    assert len(keys)==27
    assert S.trim(bank,keys[0],keys[-1])[0]==bank
    for lo,hi in zip(keys,keys[1:]):
        cut,events=S.trim(bank,lo,hi,{'first':lo,'last':hi})
        assert events=={'first':0,'last':struct.unpack('<f',struct.pack('<f',hi-lo))[0]}
        assert M.sections(cut)[1][2]==M.sections(bank)[1][2]
        assert list(samples(cut,0,float('inf')))==list(samples(bank,lo,hi))
    for lo,hi in [(0,0),(10,0),(0,.01),(float('nan'),10),(0,100)]:
        reject(lambda:S.trim(bank,lo,hi))
    reject(lambda:S.trim(bank,10,20,{'impact':9}))
    def build(interval):
        return generate(path,target,folder,'test','leg',{}, {'impact':12},interval)
    out,status=build((10,20))
    assert status=='built' and build((10,20))==(out,'hit')
    assert build((0,20))[0]!=out
    meta=json.loads(out.with_suffix('.json').read_text())
    assert meta['events']=={'impact':2} and meta['duration']==[0,10]
    assert meta['slice']['interval']==[10,20]
    stamps={'start':0,'early':9.999,'edge':10,'same':10,'end':20}
    def batch():
        return sequence(path,target,folder,'test','leg',{},stamps,[0,10,20])
    report=batch()
    a,b=report['clips']
    assert a['events']=={'start':0,'early':9.999} and b['events']=={'edge':0,'same':0,'end':10}
    assert report['event_count']==5 and all(x['status']=='hit' for x in batch()['clips'])
    join=report['seams'][0]
    assert join['channels']==23 and join['max_translation']==0 and join['max_degrees']<1e-4
    manifest=(folder/b['file']).with_suffix('.json')
    changed=json.loads(manifest.read_text())
    changed['events']={}
    manifest.write_text(json.dumps(changed))
    assert batch()['clips'][1]['status']=='built'
    for cuts in ([0],[10,0],[0,10,10],[0,0.001],[0,False]):
        reject(lambda:S.partition(bank,cuts,{}))
    for t in (-1,21,None,True,float('inf')):
        reject(lambda:S.partition(bank,[0,20],{'bad':t}))
    reject(lambda:unique_fields([('event',1),('event',2)]))
    print('PASS shared-key event ownership, seam continuity and cache repair')
    print('PASS 26 intervals x 23 channels, full-bank identity, event offsets and cache isolation')


if __name__=='__main__':
    with TemporaryDirectory() as d:
        metrics(Path(d))
        slices(Path(d),Path(sys.argv[1]))
