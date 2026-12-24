"""M1 human clips, MDL 2/4. Coaxial by default; opt-in non-coaxial bind-pose retargeting + FK diagnostics."""
from pathlib import Path
import hashlib
import json
import math
import struct
from io import BytesIO

VERSION='m1.5'
SIDES=('Left','Right')
REQUIRED=('Root','Spine1','Spine2','Neck','Head')+tuple(
    side+name for side in SIDES for name in ('UpLeg','Leg','Foot','Shoulder','Arm','ForeArm','Hand'))
WIDTH={9:3,10:4,11:3,12:1,13:2}


def resolve(sets, actor, clip, overrides=None):
    """Overrides, character, then explicit parent sets. Validate even shadowed cycles."""
    seen=set()
    found=(overrides or {}).get(clip)
    while actor:
        if actor in seen or actor not in sets:
            raise ValueError('cycle or missing action set '+actor)
        seen.add(actor)
        current=sets[actor]
        found=found or current.get('clips',{}).get(clip)
        actor=current.get('parent')
    if not found:
        raise ValueError('missing clip '+clip)
    return found


def sections(raw):
    magic,ver,_=struct.unpack_from('<4sII',raw)
    if magic!=b'MDL ' or ver not in (2,4):
        raise ValueError('expected unpacked MDL v2/v4')
    chunks={}
    i=12
    while i+8<=len(raw):
        key,n=struct.unpack_from('<II',raw,i)
        if key in chunks or n>len(raw)-i-8:
            raise ValueError('invalid MDL section')
        chunks[key]=raw[i+8:i+8+n]
        i+=8+n
    if raw[i:]!=b'\xff'*4 or 2 not in chunks:
        raise ValueError('missing skeleton or terminator')
    return ver,chunks


def get(stream,fmt):
    return struct.unpack('<'+fmt,stream.read(struct.calcsize('<'+fmt)))


def string(stream):
    return stream.read(get(stream,'B')[0]).decode('utf8')


def skeleton(chunk):
    f=BytesIO(chunk)
    count,=get(f,'I')
    names=[];data=[];parents={}
    for i in range(count):
        names.append(string(f))
        row=get(f,'Ii3f4fI3f3f3fI')
        if not all(map(math.isfinite,row)):
            raise ValueError('invalid bind pose')
        data.append(dict(pos=row[2:5],rotation=row[10:13],scale=row[13:16]))
        for _ in range(row[-1]):
            j,=get(f,'I')
            if j>=count or j in parents or j==i:
                raise ValueError('invalid joint hierarchy')
            parents[j]=i
    if f.read():
        raise ValueError('invalid skeleton length')
    result={}
    for i,name in enumerate(names):
        seen=set()
        j=i
        while j in parents:
            if j in seen:
                raise ValueError('joint cycle')
            seen.add(j)
            j=parents[j]
        if name in result:
            raise ValueError('ambiguous joint '+name)
        result[name]=dict(data[i],parent=names[parents[i]] if i in parents else None)
    return result


def tracks(chunk):
    f=BytesIO(chunk)
    n,=get(f,'I')
    for _ in range(n):
        name,bone=string(f),string(f)
        kind,a,b,count=get(f,'4I')
        if kind not in WIDTH or not count:
            raise ValueError('unsupported channel '+name)
        stride=6+WIDTH[kind]
        pos=f.tell()
        prev=-math.inf
        for _ in range(count):
            sample=get(f,str(stride)+'f')
            if not all(map(math.isfinite,sample)) or sample[0]<prev:
                raise ValueError('invalid keys '+name)
            prev=sample[0]
        yield bone,kind,pos,count,4*stride
    lo,hi=get(f,'2f')
    if f.read() or not math.isfinite(lo+hi) or lo>hi:
        raise ValueError('invalid animation duration')


# --- Quaternion & 3D FK helpers (Falcom Kuro/Ys X MDL Euler RPY + wxyz internal) ---

def _qnorm(q):
    n=math.sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3])
    if n<1e-12:
        return (1.0,0.0,0.0,0.0)
    return (q[0]/n,q[1]/n,q[2]/n,q[3]/n)


def _qmul(a,b):
    aw,ax,ay,az=a
    bw,bx,by,bz=b
    return (
        aw*bw-ax*bx-ay*by-az*bz,
        aw*bx+ax*bw+ay*bz-az*by,
        aw*by-ax*bz+ay*bw+az*bx,
        aw*bz+ax*by-ay*bx+az*bw,
    )


def _qconj(q):
    return (q[0],-q[1],-q[2],-q[3])


def _qdot(a,b):
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]+a[3]*b[3]


def _qrot(q,v):
    w,qx,qy,qz=q
    vx,vy,vz=v
    tx=2.0*(qy*vz-qz*vy)
    ty=2.0*(qz*vx-qx*vz)
    tz=2.0*(qx*vy-qy*vx)
    return (
        vx+w*tx+(qy*tz-qz*ty),
        vy+w*ty+(qz*tx-qx*tz),
        vz+w*tz+(qx*ty-qy*tx),
    )


def _rpy2quat(rot):
    r,p,y=float(rot[0]),float(rot[1]),float(rot[2])
    cr,sr=math.cos(r*0.5),math.sin(r*0.5)
    cp,sp=math.cos(p*0.5),math.sin(p*0.5)
    cy,sy=math.cos(y*0.5),math.sin(y*0.5)
    return _qnorm((
        cr*cp*cy+sr*sp*sy,
        sr*cp*cy-cr*sp*sy,
        cr*sp*cy+sr*cp*sy,
        cr*cp*sy-sr*sp*cy,
    ))


def _qslerp(a,b,alpha):
    d=_qdot(a,b)
    if d<0.0:
        b=(-b[0],-b[1],-b[2],-b[3])
        d=-d
    if d>0.999995:
        return _qnorm(tuple(a[i]+alpha*(b[i]-a[i]) for i in range(4)))
    theta=math.acos(min(1.0,max(-1.0,d)))
    sin_t=math.sin(theta)
    s0=math.sin((1.0-alpha)*theta)/sin_t
    s1=math.sin(alpha*theta)/sin_t
    return _qnorm(tuple(s0*a[i]+s1*b[i] for i in range(4)))


def _topo_order(rig):
    order=[]
    seen=set()
    def visit(name):
        if name in seen:
            return
        parent=rig[name]['parent']
        if parent is not None and parent in rig:
            visit(parent)
        seen.add(name)
        order.append(name)
    for name in rig:
        visit(name)
    return order


def _bind_world(rig):
    local_q={}
    world_q={}
    world_p={}
    for name in _topo_order(rig):
        lq=_rpy2quat(rig[name]['rotation'])
        local_q[name]=lq
        parent=rig[name]['parent']
        pos=rig[name]['pos']
        if parent is None:
            world_q[name]=lq
            world_p[name]=pos
        else:
            pq=world_q[parent]
            pp=world_p[parent]
            rp=_qrot(pq,pos)
            world_q[name]=_qnorm(_qmul(pq,lq))
            world_p[name]=(pp[0]+rp[0],pp[1]+rp[1],pp[2]+rp[2])
    return local_q,world_q,world_p


def _parse_channel_samples(animation, channels):
    rot_tracks={}
    pos_tracks={}
    for bone,kind,pos,n,stride in channels:
        times=[]
        vals=[]
        for i in range(n):
            off=pos+i*stride
            t,=struct.unpack_from('<f',animation,off)
            times.append(t)
            if kind==10:
                x,y,z,w=struct.unpack_from('<4f',animation,off+4)
                vals.append(_qnorm((w,x,y,z)))
            elif kind==9:
                vals.append(struct.unpack_from('<3f',animation,off+4))
        if kind==10:
            rot_tracks[bone]=(times,vals)
        elif kind==9:
            pos_tracks[bone]=(times,vals)
    return rot_tracks,pos_tracks


def _sample_rot(track,t):
    times,vals=track
    if t<=times[0]:
        return vals[0]
    if t>=times[-1]:
        return vals[-1]
    lo,hi=0,len(times)-1
    while lo+1<hi:
        mid=(lo+hi)//2
        if times[mid]<=t:
            lo=mid
        else:
            hi=mid
    if abs(times[lo]-t)<=1e-6:
        return vals[lo]
    if abs(times[hi]-t)<=1e-6:
        return vals[hi]
    dt=times[hi]-times[lo]
    alpha=(t-times[lo])/dt if dt>0 else 0.0
    return _qslerp(vals[lo],vals[hi],alpha)


def _sample_pos(track,t):
    times,vals=track
    if t<=times[0]:
        return vals[0]
    if t>=times[-1]:
        return vals[-1]
    lo,hi=0,len(times)-1
    while lo+1<hi:
        mid=(lo+hi)//2
        if times[mid]<=t:
            lo=mid
        else:
            hi=mid
    dt=times[hi]-times[lo]
    alpha=(t-times[lo])/dt if dt>0 else 0.0
    a,b=vals[lo],vals[hi]
    return (a[0]+alpha*(b[0]-a[0]),a[1]+alpha*(b[1]-a[1]),a[2]+alpha*(b[2]-a[2]))


def _eval_world_pose(rig, topo, bind_local_q, rot_tracks, pos_tracks, t):
    wq={}
    wp={}
    for name in topo:
        lq=bind_local_q[name]
        if name in rot_tracks:
            lq=_qnorm(_qmul(lq,_sample_rot(rot_tracks[name],t)))
        pos=_sample_pos(pos_tracks[name],t) if name in pos_tracks else rig[name]['pos']
        parent=rig[name]['parent']
        if parent is None:
            wq[name]=lq
            wp[name]=pos
        else:
            pq=wq[parent]
            pp=wp[parent]
            rp=_qrot(pq,pos)
            wq[name]=_qnorm(_qmul(pq,lq))
            wp[name]=(pp[0]+rp[0],pp[1]+rp[1],pp[2]+rp[2])
    return wq,wp


def legs(rig):
    return sum(math.dist((0,0,0),rig[s+k]['pos']) for s in SIDES for k in ('Leg','Foot'))/2


def arms(rig):
    return sum(math.dist((0,0,0),rig[s+k]['pos']) for s in SIDES for k in ('ForeArm','Hand'))/2


def compatibility(src,dst,mapping,*,allow_non_coaxial=False):
    if any(k not in src or v not in dst for k,v in mapping.items()):
        raise ValueError('invalid explicit mapping')
    remap=lambda k:mapping.get(k,k)
    if len(set(map(remap,src)))!=len(src):
        raise ValueError('duplicate destination')
    if 'Hips' in src and remap('Hips') not in dst:
        raise ValueError('missing required joint Hips')
    for k in REQUIRED:
        if k not in src or remap(k) not in dst:
            raise ValueError('missing required joint '+k)
    non_coaxial=[]
    for k in REQUIRED:
        a,b=src[k],dst[remap(k)]
        if remap(a['parent'])!=b['parent']:
            raise ValueError('parent mismatch '+k)
        if math.dist(a['scale'],b['scale'])>1e-5:
            raise ValueError('local axes differ '+k)
        if math.dist(a['rotation'],b['rotation'])>1e-5:
            if not allow_non_coaxial:
                raise ValueError('local axes differ '+k)
            non_coaxial.append(k)
    if not legs(src):
        raise ValueError('zero leg length')
    ratio=legs({k:dst[remap(k)] for k in REQUIRED})/legs(src)
    if not .25<=ratio<=4:
        raise ValueError('unverified leg ratio')
    return ratio


def _diagnostics(src, dst, mapping, src_anim, src_channels, dst_anim, dst_channels, leg_ratio, non_coaxial_bones, events):
    remap=lambda k:mapping.get(k,k)
    src_topo=_topo_order(src)
    dst_topo=_topo_order(dst)
    src_lq,_,src_bp=_bind_world(src)
    dst_lq,_,dst_bp=_bind_world(dst)
    src_rot,src_pos=_parse_channel_samples(src_anim,src_channels)
    dst_rot,dst_pos=_parse_channel_samples(dst_anim,dst_channels)

    all_times=sorted({t for ts,_ in list(src_rot.values())+list(src_pos.values()) for t in ts})
    if len(all_times)>64:
        step=(len(all_times)-1)/63.0
        sample_times=[all_times[round(i*step)] for i in range(64)]
    else:
        sample_times=all_times or [0.0]

    src_floor=min(src_bp['LeftFoot'][1],src_bp['RightFoot'][1])
    dst_floor=min(dst_bp[remap('LeftFoot')][1],dst_bp[remap('RightFoot')][1])
    src_arm=arms(src)
    dst_arm=arms({k:dst[remap(k)] for k in REQUIRED})
    arm_ratio=(dst_arm/src_arm) if src_arm>1e-6 else 1.0

    src_min_fy=math.inf
    dst_min_fy=math.inf
    dst_max_fy=-math.inf
    src_max_reach=0.0
    dst_max_reach=0.0
    grip_drift_max=0.0
    hips_src='Hips' if 'Hips' in src else 'Root'
    hips_dst=remap(hips_src)
    lh_dst,rh_dst=remap('LeftHand'),remap('RightHand')
    lf_dst,rf_dst=remap('LeftFoot'),remap('RightFoot')

    # Include author events even if uniform subsampling skips the contact key.
    sample_times=sorted(set(sample_times).union(events.values(),struct.unpack_from('<ff',src_anim,len(src_anim)-8)))
    named={}
    for name,stamp in events.items():
        named.setdefault(stamp,[]).append(name)
    event_poses={}
    previous={}
    drift={side:0.0 for side in SIDES}
    near_floor=max(1e-6,legs({k:dst[remap(k)] for k in REQUIRED})*0.01)
    first_root=None
    for t in sample_times:
        _,swp=_eval_world_pose(src,src_topo,src_lq,src_rot,src_pos,t)
        _,dwp=_eval_world_pose(dst,dst_topo,dst_lq,dst_rot,dst_pos,t)
        root=dwp[remap('Root')]
        if first_root is None:
            first_root=root
        for side in SIDES:
            foot=dwp[remap(side+'Foot')]
            if abs(foot[1]-dst_floor)<=near_floor:
                if side in previous:
                    old=previous[side]
                    drift[side]=max(drift[side],math.hypot(foot[0]-old[0],foot[2]-old[2]))
                previous[side]=foot
            else:
                previous.pop(side,None)
        for name in named.get(t,()):
            event_poses[name]=dict(time=t, positions={
                k:[round(x,6) for x in dwp[remap(k)]]
                for k in ('Root','LeftFoot','RightFoot','LeftHand','RightHand')})
        src_min_fy=min(src_min_fy,swp['LeftFoot'][1],swp['RightFoot'][1])
        dst_min_fy=min(dst_min_fy,dwp[lf_dst][1],dwp[rf_dst][1])
        dst_max_fy=max(dst_max_fy,dwp[lf_dst][1],dwp[rf_dst][1])
        for sh,dh in (('LeftHand',lh_dst),('RightHand',rh_dst)):
            sr=math.dist(swp[hips_src],swp[sh])
            dr=math.dist(dwp[hips_dst],dwp[dh])
            src_max_reach=max(src_max_reach,sr)
            dst_max_reach=max(dst_max_reach,dr)
            grip_drift_max=max(grip_drift_max,abs(dr-sr*arm_ratio))

    return dict(
        sample_count=len(sample_times),
        root_delta=[round(b-a,6) for a,b in zip(first_root,root)],
        event_poses=event_poses,
        near_floor_band=round(near_floor,6),
        max_near_floor_step={k:round(v,6) for k,v in drift.items()},
        non_coaxial_bones=sorted(non_coaxial_bones),
        arm_ratio=round(arm_ratio,6),
        foot_clearance=dict(
            bind_floor_y=round(dst_floor,6),
            min_foot_y=round(dst_min_fy,6),
            max_foot_y=round(dst_max_fy,6),
            min_clearance=round(dst_min_fy-dst_floor,6),
            max_penetration=round(max(0.0,dst_floor-dst_min_fy),6),
            source_min_clearance=round(src_min_fy-src_floor,6),
        ),
        hand_reach=dict(
            source_max=round(src_max_reach,6),
            target_max=round(dst_max_reach,6),
            grip_drift_max=round(grip_drift_max,6),
        ),
    )


def cache_key(bank, skeleton_bytes, *, game_build, root, mapping, events, allow_non_coaxial=False):
    params=dict(mapping=mapping,root=root,events=events,build=game_build,converter=VERSION)
    if allow_non_coaxial:
        params['allow_non_coaxial']=True
    return hashlib.sha256(hashlib.sha256(bank).digest()+hashlib.sha256(skeleton_bytes).digest()+
                          json.dumps(params,sort_keys=True,allow_nan=False).encode()).hexdigest()


def convert(bank, target, *, game_build, mapping=None, root='leg', events=None, allow_non_coaxial=False):
    """Return native MDL bytes and a content-addressed report. Translation
    channels use absolute local positions, rotation channels use bind deltas."""
    mapping=dict(mapping or {})
    events={} if events is None else events
    if not isinstance(events,dict):
        raise ValueError('invalid animation events')
    if not game_build or root not in ('leg','keep','ai'):
        raise ValueError('missing build or invalid root policy')
    version,source=sections(bank)
    target_version,destination=sections(target)
    if version!=target_version or set(source)!={2,3}:
        raise ValueError('expected a motion-only bank matching the target version')
    src,dst=skeleton(source[2]),skeleton(destination[2])
    ratio=compatibility(src,dst,mapping,allow_non_coaxial=allow_non_coaxial)
    animation=source[3]
    channels=list(tracks(animation))
    lo,hi=struct.unpack_from('<2f',animation,len(animation)-8)
    for key,stamp in events.items():
        if not isinstance(key,str) or not key or type(stamp) not in (int,float) or not lo<=stamp<=hi:
            raise ValueError('out-of-range animation event '+str(key))
    params=dict(mapping=mapping,root=root,events=events,build=game_build,converter=VERSION)
    if allow_non_coaxial:
        params['allow_non_coaxial']=True
    digest=cache_key(bank,destination[2],game_build=game_build,root=root,mapping=mapping,events=events,
                     allow_non_coaxial=allow_non_coaxial)

    if not channels:
        raise ValueError("no motion channels")
    # Pre-check animated channels and collect any bones with differing local bind rotations.
    non_coaxial_bones=set()
    seen=set()
    for bone,kind,pos,n,stride in channels:
        new=mapping.get(bone,bone)
        if bone not in src or new not in dst or kind not in (9,10) or (new,kind) in seen:
            raise ValueError('unverified channel '+bone)
        seen.add((new,kind))
        a,b=src[bone],dst[new]
        if mapping.get(a['parent'],a['parent'])!=b['parent'] or math.dist(a['scale'],b['scale'])>1e-5:
            raise ValueError('bind mismatch '+bone)
        if math.dist(a['rotation'],b['rotation'])>1e-5:
            if not allow_non_coaxial:
                raise ValueError('bind mismatch '+bone)
            non_coaxial_bones.add(bone)

    # Check non-animated ancestors of animated bones as well (their bind orientation affects world delta).
    src_bind_lq,src_bind_wq,_=_bind_world(src)
    dst_bind_lq,dst_bind_wq,_=_bind_world(dst)
    needs_world_retarget=False
    if allow_non_coaxial:
        for bone in src:
            new=mapping.get(bone,bone)
            if new in dst and math.dist(src[bone]['rotation'],dst[new]['rotation'])>1e-5:
                non_coaxial_bones.add(bone)
        needs_world_retarget=bool(non_coaxial_bones)

    if needs_world_retarget:
        src_topo=_topo_order(src)
        src_rot_tracks,src_pos_tracks=_parse_channel_samples(animation,channels)
        inv_map={mapping.get(k,k):k for k in src if mapping.get(k,k) in dst}
        dst_topo=_topo_order(dst)

        dst_wq_cache={}
        def eval_retargeted_dst_world(t):
            cached=dst_wq_cache.get(t)
            if cached is not None:
                return cached
            src_wq,_=_eval_world_pose(src,src_topo,src_bind_lq,src_rot_tracks,src_pos_tracks,t)
            dst_wq={}
            for db in dst_topo:
                sb=inv_map.get(db)
                if sb is not None and sb in src_wq:
                    delta_w=_qnorm(_qmul(src_wq[sb],_qconj(src_bind_wq[sb])))
                    dst_wq[db]=_qnorm(_qmul(delta_w,dst_bind_wq[db]))
                else:
                    p=dst[db]['parent']
                    lq=dst_bind_lq[db]
                    dst_wq[db]=lq if p is None else _qnorm(_qmul(dst_wq[p],lq))
            dst_wq_cache[t]=dst_wq
            return dst_wq

    output=bytearray(animation[:4])
    offset=4
    for bone,kind,pos,n,stride in channels:
        new=mapping.get(bone,bone)
        a,b=src[bone],dst[new]
        name_end=offset+1+animation[offset]
        new_name=new.encode()
        output.extend(animation[offset:name_end])
        output.extend(struct.pack('B',len(new_name))+new_name+animation[pos-16:pos])
        rows=bytearray(animation[pos:pos+n*stride])
        if kind==9:
            if bone not in ('Root','Hips'):
                raise ValueError('unsupported translation '+bone)
            p_src=a['parent']
            p_dst=b['parent']
            same_parent_axes=(not needs_world_retarget) or (
                p_src is None and p_dst is None
            ) or (
                p_src is not None and p_dst is not None and
                abs(_qdot(src_bind_wq[p_src],dst_bind_wq[p_dst]))>1.0-1e-6
            )
            for i in range(n):
                xyz=original_xyz=struct.unpack_from('<3f',rows,i*stride+4)
                scale=ratio if root=='leg' else 1
                if root=='ai' and bone=='Root':
                    xyz=(a['pos'][0],xyz[1],a['pos'][2])
                if not same_parent_axes:
                    delta=(xyz[0]-a['pos'][0],xyz[1]-a['pos'][1],xyz[2]-a['pos'][2])
                    w_delta=_qrot(src_bind_wq[p_src],delta) if p_src is not None else delta
                    w_scaled=(w_delta[0]*scale,w_delta[1]*scale,w_delta[2]*scale)
                    d_local=_qrot(_qconj(dst_bind_wq[p_dst]),w_scaled) if p_dst is not None else w_scaled
                    struct.pack_into('<3f',rows,i*stride+4,*(base+d for base,d in zip(b['pos'],d_local)))
                elif scale!=1 or a['pos']!=b['pos'] or xyz!=original_xyz:
                    struct.pack_into('<3f',rows,i*stride+4,*(base+(v-old)*scale for v,old,base in zip(xyz,a['pos'],b['pos'])))
        elif kind==10 and needs_world_retarget:
            prev_q=None
            p_dst=b['parent']
            inv_bind_l=_qconj(dst_bind_lq[new])
            for i in range(n):
                t,=struct.unpack_from('<f',rows,i*stride)
                dst_wq=eval_retargeted_dst_world(t)
                q_target_w=dst_wq[new]
                q_local=q_target_w if p_dst is None else _qmul(_qconj(dst_wq[p_dst]),q_target_w)
                q_ani=_qnorm(_qmul(inv_bind_l,q_local))
                if prev_q is not None and _qdot(prev_q,q_ani)<0.0:
                    q_ani=(-q_ani[0],-q_ani[1],-q_ani[2],-q_ani[3])
                prev_q=q_ani
                # Pack wxyz -> xyzw for Ys X MDL channel 10
                struct.pack_into('<4f',rows,i*stride+4,q_ani[1],q_ani[2],q_ani[3],q_ani[0])
        output.extend(rows)
        offset=pos+n*stride
    output.extend(animation[-8:])
    body=struct.pack('<II',2,len(destination[2]))+destination[2]+struct.pack('<II',3,len(output))+output
    result=struct.pack('<4sII',b'MDL ',version,len(body))+body+b'\xff'*4
    reread=sections(result)[1]
    out_channels=list(tracks(reread[3]))
    if len(out_channels)!=len(channels):
        raise ValueError('channel count changed')
    diag=_diagnostics(src,dst,mapping,animation,channels,reread[3],out_channels,ratio,non_coaxial_bones,events)
    return result,dict(params,cache_key=digest,leg_ratio=ratio,channels=len(channels),
                       duration=[lo,hi],identical=result==bank,extra_bones=len(dst)-len(src),
                       diagnostics=diag)
