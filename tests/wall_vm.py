"""Execute just the new, non-yielding predicates in the two published #scp images.
The scene, actor and event inputs are simulated. This does not run the game."""
import struct
from pathlib import Path
import sys


def integer(b,p):
    return struct.unpack_from('<I',b,p)[0]


def evaluate(b,site,scene,pos,bell,alive=True,event=False,hard_deny=False):
    stack=[-7]*9
    pc=site
    reg=None
    def read(fmt):
        nonlocal pc
        value,=struct.unpack_from('<'+fmt,b,pc)
        pc+=struct.calcsize(fmt)
        return value
    for _ in range(800):
        if pc==site+14:
            assert len(stack)==10 and stack[:9]==[-7]*9
            return bool(stack[-1])
        if pc==evaluate.abort:
            assert stack==[-7]*9
            return 'aborted'
        op=read('B')
        if op==0:
            assert read('B')==4
            val=read('I')
            tag=val>>30
            val&=0x3fffffff
            if tag==2:
                val,=struct.unpack('<f',struct.pack('<I',val<<2))
            elif tag==3:
                val=b[val:b.index(b'\0',val)].decode('ascii')
            else:
                assert tag==1
            stack.append(val)
        elif op==1:
            del stack[-(read('B')//4):]
        elif op in (2,4):
            idx=len(stack)+read('i')//4
            assert 9<=idx<12
            stack.append(stack[idx] if op==2 else idx)
        elif op==9:
            assert read('B')==0
            stack.append(reg)
        elif op in (11,14,15):
            dest=read('I')
            if op==11 or bool(stack.pop())==(op==14):
                pc=dest
        elif op in (0x17,0x19):
            right=stack.pop()
            left=stack.pop()
            stack.append(left>right if op==0x17 else left<right)
        elif op==0x24:
            cmd=(read('B'),read('B'),read('B'))
            if cmd==(0,0x18,1):
                reg=scene==stack[-1]
            elif cmd==(1,0x44,1):
                assert stack[-1]==0xffffffe
                reg=alive
            elif cmd==(3,0x33,0):
                reg=event
            elif cmd==(0,0,1):
                assert stack[-1] in (0x11000001,0x11000002)
                reg=not hard_deny and (bell or stack[-1]==0x11000002)
            elif cmd==(1,74,8):
                assert stack[-8:]==[1,11,10,9,0,0,0,0xffffffe]
                for j,value in zip(stack[-5:-8:-1],pos):
                    stack[j]=value
            else:
                raise AssertionError(cmd)
        else:
            raise AssertionError((hex(op),pc))
    raise AssertionError('predicate did not terminate')


def exercise(folder):
    bindings=(folder/'YsX PN Mod/mods/mod_test_arena/animation_bindings.ini').read_text('utf-8-sig')
    total=0
    for locale in ['script','script_eng']:
        img=(folder/(locale+'.out')).read_bytes()
        line=next(s for s in bindings.splitlines() if s.startswith(locale+'/ani/c0000.dat=system.wall_run|'))
        sites=[int(s)-2 for s in line.partition('|')[2].split(',')]
        assert len(sites)==20
        for i,site in enumerate(sites):
            assert img[site]==11 and img[site+14]==15
            evaluate.abort=integer(img,sites[int(i>0)]+15)
            scene='mp_mod_arena'
            train=(18,-4,217)
            for name,point,earned,alive,event,deny,want in [
                ('mp_s0001',train,False,True,False,False,False),
                (scene,train,False,True,False,False,True),
                (scene,train,False,True,False,True,False),
                (scene,(18,-4,193),True,True,False,False,False),
                (scene,(18,-4,193),False,True,False,False,False),
                (scene,(25,-4,217),False,True,False,False,False),
                (scene,(25,-4,217),True,True,False,False,True),
                (scene,(35,-4,217),True,True,False,False,False),
                (scene,(23,-4,217),False,True,False,False,False),
                (scene,(18,80,217),False,True,False,False,False),
                (scene,(18,-4,270),False,True,False,False,False),
                (scene,train,False,False,False,False,'aborted'),
                (scene,train,True,True,True,False,'aborted'),
                ('mp_s0001',train,False,True,False,False,False),
                ('mp_s0001',train,True,True,False,False,True),
                (scene,train,False,True,False,False,True),
            ]:
                got=evaluate(img,site,name,point,earned,alive,event,deny)
                assert got==want,(locale,i,point,got,want)
                total+=1
        for mode in ('training','puzzle'):
            image=(folder/(locale+'.'+mode+'.out')).read_bytes()
            for i,site in enumerate(sites):
                evaluate.abort=integer(image,sites[int(i>0)]+15)
                for earned in (False,True):
                    for name,alive,event,deny,want in [
                        (scene,True,False,False,mode=='training'),
                        (scene,True,False,True,False),
                        (scene,False,False,False,'aborted'),
                        (scene,True,True,False,'aborted'),
                        ('mp_s0001',True,False,False,earned),
                    ]:
                        assert evaluate(image,site,name,train,earned,alive,event,deny)==want
                        total+=1
    print('PASS',total,'predicate cases including stack balance, exit, death, replay, deny and overlap')


if __name__=='__main__':
    exercise(Path(sys.argv[1]))
