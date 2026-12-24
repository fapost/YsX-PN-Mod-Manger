"""Convert an unpacked humanoid motion-only MDL into a separate SDK cache."""
from pathlib import Path
import argparse
import hashlib
import json
import sys
import tempfile

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'sdk/python'))
from ysx_content_sdk import motion, motion_slice


def generate(bank,target,cache,build,mode,mapping,events,interval=None,allow_non_coaxial=False):
    return _generate(bank.read_bytes(),target.read_bytes(),cache,build,mode,mapping,events,interval,allow_non_coaxial)


def _generate(src,rig,cache,build,mode,mapping,events,interval,allow_non_coaxial):
    if interval is not None:
        source_hash=hashlib.sha256(src).hexdigest()
        src,events=motion_slice.trim(src,*interval,events=events)
    _,chunks=motion.sections(rig)
    key=motion.cache_key(src,chunks[2],game_build=build,root=mode,mapping=mapping,events=events,
                         allow_non_coaxial=allow_non_coaxial)
    if interval is not None:
        provenance=dict(source=source_hash,interval=list(interval),slicer=1)
        key=hashlib.sha256((key+json.dumps(provenance,sort_keys=True)).encode()).hexdigest()
    cache.mkdir(parents=True,exist_ok=True)
    out=cache/(key+'.mdl')
    manifest=cache/(key+'.json')
    if out.is_file() and manifest.is_file():
        try:
            meta=json.loads(manifest.read_text('utf8'))
            if (meta['cache_key']==key and meta['events']==events
                    and (interval is None or meta['slice']==provenance) and meta['sha256']==hashlib.sha256(out.read_bytes()).hexdigest()):
                return out,'hit'
        except (ValueError,KeyError,TypeError):
            pass
    raw,meta=motion.convert(src,rig,game_build=build,root=mode,mapping=mapping,events=events,
                            allow_non_coaxial=allow_non_coaxial)
    if interval is not None:
        meta['slice']=provenance
        meta['cache_key']=key
    assert key==meta['cache_key']
    meta['sha256']=hashlib.sha256(raw).hexdigest()
    with tempfile.TemporaryDirectory(dir=cache) as stage:
        tmp=Path(stage)/'bank.mdl'
        tmp.write_bytes(raw)
        tmp.replace(out)
        tmp=Path(stage)/'report.json'
        tmp.write_text(json.dumps(meta,indent=2,sort_keys=True),encoding='utf8')
        tmp.replace(manifest)
    return out,'built'


def sequence(bank,target,cache,build,mode,mapping,events,cuts,allow_non_coaxial=False):
    src,rig=bank.read_bytes(),target.read_bytes()
    parts=motion_slice.partition(src,cuts,events)
    clips,seams=[],[]
    previous=None
    for start,end,subset in parts:
        out,status=_generate(src,rig,cache,build,mode,mapping,subset,(start,end),allow_non_coaxial)
        data=out.read_bytes()
        meta=json.loads(out.with_suffix('.json').read_text('utf8'))
        if previous is not None:
            seams.append(dict(at=start,**motion_slice.seam(previous,data)))
        clips.append(dict(file=out.name,status=status,interval=[start,end],events=meta['events']))
        previous=data
    return dict(clips=clips,seams=seams,event_count=len(events))


def unique_fields(pairs):
    result={}
    for k,v in pairs:
        if k in result:
            raise ValueError('duplicate key '+k)
        result[k]=v
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('bank','target','cache'):
        parser.add_argument(name,type=Path)
    parser.add_argument('--build',required=True)
    parser.add_argument('--root',choices=['keep','ai','leg'],default='leg')
    parser.add_argument('--mapping',type=Path)
    parser.add_argument('--events',type=Path)
    group=parser.add_mutually_exclusive_group()
    group.add_argument('--cuts',type=float,nargs='+',help='ordered shared boundaries including first and last')
    group.add_argument('--slice',type=float,nargs=2,metavar=('START','END'),help='shared source key times in seconds')
    parser.add_argument('--allow-non-coaxial',action='store_true',help='retarget joints whose bind-pose Euler axes differ')
    group.add_argument('--list-keys',action='store_true',help='show valid cut positions without writing files')
    args=parser.parse_args()
    if args.list_keys:
        print(json.dumps(motion_slice.boundaries(args.bank.read_bytes())))
        sys.exit(0)
    load=lambda p:json.loads(p.read_text('utf-8-sig'),object_pairs_hook=unique_fields) if p else {}
    if args.cuts:
        result=sequence(args.bank,args.target,args.cache,args.build,args.root,load(args.mapping),
                        load(args.events),args.cuts,args.allow_non_coaxial)
        print(json.dumps(result,indent=2))
        sys.exit(0)
    file,status=generate(args.bank,args.target,args.cache,args.build,args.root,load(args.mapping),load(args.events),
                         args.slice,allow_non_coaxial=args.allow_non_coaxial)
    print(status,file)
