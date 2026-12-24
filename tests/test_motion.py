"""Read only installed MDLs. All conversion results stay in memory."""
from pathlib import Path
import sys,struct,math
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'sdk/python'))
from ysx_content_sdk import motion as M

def reject(f):
    try:
        f()
    except ValueError:
        return
    raise AssertionError('invalid motion was accepted')

def synthetic(leg,arm,tilt=0):
    """Independent numeric test rig, no retail mesh, skeleton or animation data."""
    pack=struct.pack
    def label(name):
        return pack('<B',len(name))+name.encode()
    bones=[('Root',None,(0,0,0)),('Hips','Root',(0,2*leg,0)),
           ('Spine1','Hips',(0,.25,0)),('Spine2','Spine1',(0,.25,0)),
           ('Neck','Spine2',(0,.15,0)),('Head','Neck',(0,.15,0))]
    for side,sign in [('Left',-1),('Right',1)]:
        bones.extend([(side+'UpLeg','Hips',(.1*sign,0,0)),
                      (side+'Leg',side+'UpLeg',(0,-leg,0)),
                      (side+'Foot',side+'Leg',(0,-leg,0)),
                      (side+'Shoulder','Spine2',(.1*sign,0,0)),
                      (side+'Arm',side+'Shoulder',(.1*sign,0,0)),
                      (side+'ForeArm',side+'Arm',(arm*sign,0,0)),
                      (side+'Hand',side+'ForeArm',(arm*sign,0,0))])
    skeleton=bytearray(pack('<I',len(bones)))
    for name,_,pos in bones:
        children=[i for i,(_,parent,_) in enumerate(bones) if parent==name]
        skeleton+=label(name)+pack('<Ii3f4fI3f3f3fI',0,-1,*pos,0,0,0,1,0,
            0,0,tilt if name=='RightArm' else 0,1,1,1,0,0,0,len(children))
        for i in children:
            skeleton+=pack('<I',i)
    anim=bytearray(pack('<I',2))
    for name,kind in [('Root',9),('RightArm',10)]:
        anim+=label(name)+label(name)+pack('<4I',kind,0,0,3)
        for t in (0,.5,1):
            angle=t*math.pi/4
            values=(t,0,0) if kind==9 else (0,0,math.sin(angle),math.cos(angle))
            anim+=pack('<f',t)+pack('<'+'f'*len(values),*values)+bytes(20)
    anim+=pack('<ff',0,1)
    body=pack('<II',2,len(skeleton))+skeleton+pack('<II',3,len(anim))+anim
    return pack('<4sII',b'MDL ',4,len(body))+body+bytes([255])*4


def independent():
    bank=synthetic(.5,.3)
    for leg,arm in ((.35,.4),(.7,.2)):
        model=synthetic(leg,arm)
        raw,meta=M.convert(bank,model,game_build='fixture',events={'impact':.25})
        d=meta['diagnostics']
        assert M.sections(raw)[1][2]==M.sections(model)[1][2]
        assert d['root_delta']==[2*leg,0,0] and d['max_near_floor_step']['Left']==leg
        pos=d['event_poses']['impact']['positions']
        assert pos['Root']==[.5*leg,0,0] and abs(pos['LeftFoot'][1])<1e-5
        expected=(.5*leg+.2+2*arm*math.cos(math.pi/8),2*leg+.5+2*arm*math.sin(math.pi/8),0)
        assert math.dist(pos['RightHand'],expected)<1e-5
        _,ai=M.convert(bank,model,game_build='fixture',root='ai')
        assert ai['diagnostics']['root_delta']==[0,0,0]
        assert ai['diagnostics']['max_near_floor_step']['Right']==0
    reject(lambda:M.convert(bank,model,game_build='fixture',events={'hit':True}))
    reject(lambda:M.convert(bank,synthetic(.5,.3,.2),game_build='fixture'))
    print('PASS two independent proportions, root drivers, foot travel and interpolated hand contact')


def exercise(root):
    independent()
    mods=root/'YsX PN Mod/mods'
    model=next((mods/'whitecat_ys9').rglob('c9010.mdl')).read_bytes()
    bank=next((mods/'whitecat_ys9').rglob('c9010_motion.mdl')).read_bytes()
    dana=next((mods/'dana_karja').rglob('c0010.mdl')).read_bytes()
    karja=(root/'_cn_work/model_inspect/karja_raw/c0010.mdl').read_bytes()
    sets={'base':{'clips':{'run':'common/action.run'}},'hero':{'parent':'base'}}
    assert M.resolve(sets,'hero','run')=='common/action.run'
    assert M.resolve(sets,'hero','run',{'run':'actor/action.run'})=='actor/action.run'
    reject(lambda:M.resolve(sets,'hero','missing'))
    sets['base']['parent']='hero'
    reject(lambda:M.resolve(sets,'hero','run'))
    convert=lambda data,**kw:M.convert(bank,data,game_build='6a1fcd81',**kw)
    original,report=convert(karja)
    assert original==bank and convert(dana)[0]==bank
    output,wc=convert(model)
    assert wc['channels']==23 and wc['extra_bones']==1 and wc['cache_key']!=report['cache_key']
    src=M.sections(bank)[1]
    dst=M.sections(output)[1]
    assert dst[2]==M.sections(model)[1][2] and dst[3]==src[3]
    reject(lambda:convert(model,mapping={'Root':'NoJoint'}))
    reject(lambda:convert(model,events={'impact':99}))
    assert convert(model,mapping={'Root':'Root'})[1]['cache_key']!=wc['cache_key']
    sk=bytearray(src[2])
    for name in ('LeftLeg','RightLeg','LeftFoot','RightFoot'):
        k=bytes([len(name)])+name.encode()
        at=sk.index(k)+len(k)+8
        struct.pack_into('<3f',sk,at,*(x*1.2 for x in struct.unpack_from('<3f',sk,at)))
    def target(sk):
        return bank[:20]+sk+bank[20+len(sk):]
    reject(lambda:convert(target(sk.replace(b'LeftHand',b'MissHand'))))
    scaled,info=convert(target(sk),events={'impact':.5})
    assert math.isclose(info['leg_ratio'],1.2,rel_tol=1e-5)
    assert M.sections(scaled)[1][2]==sk
    ai,_=convert(target(sk),root='ai')
    locations=M.sections(ai)[1][3]
    for name,kind,offset,count,stride in M.tracks(locations):
        if kind==9 and name=='Root':
            bind=M.skeleton(sk)['Root']['pos']
            for j in range(count):
                x,y,z=struct.unpack_from('<3f',locations,offset+j*stride+4)
                assert (x,z)==(bind[0],bind[2])
    from tempfile import TemporaryDirectory
    sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
    from convert_motion import generate
    with TemporaryDirectory() as tmp:
        folder=Path(tmp)
        def build(root,allow_non_coaxial=False):
            return generate(next((mods/'whitecat_ys9').rglob('c9010_motion.mdl')),
                            next((mods/'whitecat_ys9').rglob('c9010.mdl')),folder,'6a1fcd81',root,{}, {},
                            allow_non_coaxial=allow_non_coaxial)
        path,first=build('leg')
        assert first=='built' and build('leg')==(path,'hit')
        assert build('ai')[0]!=path
        assert build('leg',allow_non_coaxial=True)[0]!=path
        path.write_bytes(b'incomplete')
        assert build('leg')==(path,'built') and path.read_bytes()==output

    # M1.3: Non-coaxial bind-pose rotation retargeting & FK world-delta invariance + diagnostics.
    nc_sk=bytearray(src[2])
    # Section 2 row layout after pascal name: I(4) + i(4) + 3f pos(12) + 4f unk(16) + I(4) = 40 bytes -> 3f rotation.
    for bone_name,delta_rpy in (('LeftArm',(0.4,-0.3,0.7)),('LeftForeArm',(-0.25,0.5,-0.15)),('RightUpLeg',(0.2,0.1,-0.3))):
        k=bytes([len(bone_name)])+bone_name.encode()
        rot_off=nc_sk.index(k)+len(k)+40
        r0,p0,y0=struct.unpack_from('<3f',nc_sk,rot_off)
        struct.pack_into('<3f',nc_sk,rot_off,r0+delta_rpy[0],p0+delta_rpy[1],y0+delta_rpy[2])
    nc_target=target(nc_sk)
    reject(lambda:convert(nc_target))
    nc_out,nc_meta=convert(nc_target,allow_non_coaxial=True)
    assert nc_meta['allow_non_coaxial'] is True
    assert set(nc_meta['diagnostics']['non_coaxial_bones'])=={'LeftArm','LeftForeArm','RightUpLeg'}
    assert 'foot_clearance' in nc_meta['diagnostics'] and 'hand_reach' in nc_meta['diagnostics']

    # Verify mathematical world-delta invariance:
    # Q_dst(b, t) * Q_dst_bind(b)^-1 == Q_src(b, t) * Q_src_bind(b)^-1 for every animated bone and sampled key.
    src_rig=M.skeleton(src[2])
    dst_rig=M.skeleton(nc_sk)
    src_lq,src_bwq,_=M._bind_world(src_rig)
    dst_lq,dst_bwq,_=M._bind_world(dst_rig)
    src_ch=list(M.tracks(src[3]))
    dst_ch=list(M.tracks(M.sections(nc_out)[1][3]))
    src_rt,src_pt=M._parse_channel_samples(src[3],src_ch)
    dst_rt,dst_pt=M._parse_channel_samples(M.sections(nc_out)[1][3],dst_ch)
    src_topo=M._topo_order(src_rig)
    dst_topo=M._topo_order(dst_rig)
    sample_ts=[t for ts,_ in list(src_rt.values())[:1] for t in ts[::max(1,len(ts)//25)]]
    for t in sample_ts:
        swq,_=M._eval_world_pose(src_rig,src_topo,src_lq,src_rt,src_pt,t)
        dwq,_=M._eval_world_pose(dst_rig,dst_topo,dst_lq,dst_rt,dst_pt,t)
        for bone in src_rt:
            d_src=M._qnorm(M._qmul(swq[bone],M._qconj(src_bwq[bone])))
            d_dst=M._qnorm(M._qmul(dwq[bone],M._qconj(dst_bwq[bone])))
            assert abs(M._qdot(d_src,d_dst))>0.9999,f'world delta drift on {bone} at t={t}'
    print('PASS MDL roundtrip Karja/Dana, White Cat 23 channels, non-coaxial bind-pose FK invariance, diagnostics, leg scale, AI root, events, cache, missing joint and cycle')

if __name__=='__main__':
    exercise(Path(sys.argv[1]))
