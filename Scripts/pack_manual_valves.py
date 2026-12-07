"""Convert the shipped indexed collision data in place, using source mesh identities.
Run export_manual_valve_geometry.py first. Only reachable triangles of the named
fixed discs are removed, in both collision representations. Surviving references
keep their order, bounds and original flow cell addresses.
"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import struct
import numpy as np

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--directory', type=Path, default=root/'SourceAssets/PlantRevision1125/Simulation')
parser.add_argument('--receiver-inlet', action='store_true', help='Include BV122 after the drive specification is selected')
args = parser.parse_args()
geometry = json.loads((root/'Intermediate/ManualValveSource/geometry.json').read_text())
path = args.directory/'runtime.plant'
manifest_path = args.directory/'manifest.json'
manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
buf = bytearray(path.read_bytes())
data = np.frombuffer(buf, dtype='<f4', offset=4).reshape(-1, 4)
assert struct.unpack_from('<I', buf)[0] == len(data)
base, old_count = map(int, data[5, :2])
new_count = 15 if args.receiver_inlet else 14
if old_count not in (8, 14) or new_count <= old_count:
    raise ValueError('Select the 8-valve source or upgrade the 14-valve source to 15')

discs = ['V102'+c+'_Disc' for c in 'ABCDEF'] + ['BV122_210_Disc']
bank = data[base:base+16].tolist()
dimensions = []
sources = {}
gates = {}
for i, name in enumerate(discs):
    vertices = np.asarray(geometry[name]['vertices'])
    centre = (vertices.max(axis=0)+vertices.min(axis=0))/2
    if i < 6:
        axis = np.asarray(geometry[name]['matrix'])[:3,0].copy()
        axis /= np.linalg.norm(axis)
        radius = max(np.hypot((vertices-centre)@axis,(vertices-centre)[:,2]))
        half = max(abs((vertices-centre)@np.cross([0,0,1],axis)))
        # Use the bore from the actual route segment at the gate centre.
        routes = (args.directory/'runtime.routes').read_text().splitlines()
        cells = [int(x) for x in routes[i+1].split()[2:]]
        endpoints = [data[k+j] for k in cells for j in (0,1)]
        p = min(endpoints, key=lambda q: np.linalg.norm(q[:3]-centre))
        assert np.linalg.norm(p[:3]-centre)<1e-4
        bore = float(p[3])
        phase, yaw = 3, math.atan2(axis[1],axis[0])
    else:
        shaft = np.asarray(geometry['BV122_211_Shaft']['vertices'])
        marks = [np.mean(geometry['BV122_PS'+s]['vertices'],axis=0)-centre
                 for s in ('415_Closed_mark','416_Open_mark')]
        assert np.ptp(shaft,axis=0).argmax()==2 and np.cross(*marks)[2]>0
        axis = np.array([0,0,1])
        radius = max(np.hypot((vertices-centre)[:,0],(vertices-centre)[:,2]))
        half = max(abs((vertices-centre)[:,1]))
        transfer_route, = (line for line in routes[1:] if line.split()[0] == "1")
        cells = list(map(int, transfer_route.split()[2:]))
        cell = next(k for k in cells if data[k,0]<=centre[0]<=data[k+1,0] and
                    np.linalg.norm(data[k,1:3]-centre[1:3])<1e-4)
        bore = float(min(data[cell,3],data[cell+1,3]))
        phase, yaw = 4, 0
    assert 0 < half < radius <= bore
    gates[name] = dict(centre_m=centre.tolist(), shaft=axis.tolist(), radius_m=radius,
                       half_thickness_m=half, bore_radius_m=bore)
    if i < new_count-8:
        bank.extend([[*centre, radius],[phase,0,1,yaw]])
        dimensions.append([half,bore,0,0])
    sources[name] = vertices

if old_count==8:
    # Imported FBX and the archived collision export differ by sub-micron
    # coordinate rounding. All THREE vertices must belong to the same named mesh.
    def owner(points):
        for name, vs in sources.items():
            if np.all(np.min(np.max(np.abs(points[:,None,:]-vs[None,:,:]),axis=2),axis=1)<2.e-6):
                return name
        return None

    # Classify only triangles within a source disc bounding box.
    boxes = [(v.min(0)-2e-6,v.max(0)+2e-6) for v in sources.values()]
    def packet_owners(starts):
        candidates = np.zeros(len(starts), dtype=bool)
        origin = data[starts,:3]
        for lo,hi in boxes:
            candidates |= np.all((origin>=lo)&(origin<=hi),axis=1)
        return {int(k):n for k in starts[candidates] if (n:=owner(data[k:k+3,:3]))}

    def inside_bounds(at):
        return any((lo<=data[at+1,:3]).all() and (hi>=data[at,:3]).all() for lo,hi in boxes)

    removed_reference, removed_hybrid = Counter(), Counter()
    def filter_reference(at):
        if not inside_bounds(at): return at
        left, right = int(data[at,3]), int(data[at+1,3])
        if left>=0:
            a,b = filter_reference(left),filter_reference(right)
            if a is None or b is None: return a if b is None else b
            data[at,3],data[at+1,3]=a,b
        else:
            starts=np.arange(right,right-left*3,3)
            matches=packet_owners(starts)
            removed_reference.update(matches.values())
            keep=[k for k in starts if k not in matches]
            if not keep:return None
            if matches:
                data[right:right+len(keep)*3]=np.vstack([data[k:k+3].copy() for k in keep])
                data[at,3]=-len(keep)
        return at
    data[0,0]=filter_reference(int(data[0,0]))
    # A pruned stackless hierarchy retains preorder. Rebuild its escape pointers;
    # collapse empty children. Geometry payloads and all unaffected refs stay put.
    def prune_tree(root_at, stride, filter_leaf):
        emitted=[]; leaves={}
        def collect(at):
            left=int(data[at,3]); end=int(data[at+1,3])
            header=data[at:at+stride].copy()
            if left<0:
                refs=filter_leaf(at,data[end:end-left].copy())
                if not len(refs): return None
                data[end:end+len(refs)]=refs
                header[0,3]=-len(refs)
                return (at,header,None,None)
            sibling=int(data[left+1,3]) if data[left,3]>=0 else left+stride
            a,b=collect(left),collect(sibling)
            if a is None or b is None:return a if b is None else b
            return (at,header,a,b)
        def emit(node):
            old,h,a,b=node
            addr=root_at+len(emitted)*stride
            emitted.append(h)
            if a is None:
                leaves[old]=(addr,len(leaves))
                if stride==3:
                    rows=data[int(h[1,3]):int(h[1,3])-int(h[0,3]),1]
                    h[2,:2]=rows.min(),rows.max()
            else:
                emit(a);emit(b)
                h[0,3],h[1,3]=addr+stride,root_at+len(emitted)*stride
                if stride==3:h[2,:2]=min(a[1][2,0],b[1][2,0]),max(a[1][2,1],b[1][2,1])
        emit(collect(root_at))
        end=root_at+len(emitted)*stride
        data[root_at:end]=np.vstack(emitted)
        return end,leaves
    def hybrid_leaf(at,refs):
        if not inside_bounds(at):return refs
        found=packet_owners(refs[refs[:,1]==1,0].astype(int))
        removed_hybrid.update(found.values())
        return [r for r in refs if int(r[0]) not in found]
    data[13,0],leaves=prune_tree(int(data[12,0]),2,hybrid_leaf)
    def ordered_refs(at,refs):
        for r in refs:
            if int(r[0]) in leaves:r[:2]=leaves[int(r[0])]
            else:r[0]=-1
        return refs[refs[:,0]>=0]
    index=int(data[13,2])
    data[index,1],_=prune_tree(int(data[index,0]),3,ordered_refs)
    data[index,2]=len(leaves)
    assert removed_reference==removed_hybrid and all(removed_hybrid[n]>0 for n in discs[:6])
    assert removed_hybrid[discs[6]]==0  # BV122 was already omitted from collision.
    data[12,2]-=sum(removed_hybrid.values())
    manifest['static_shapes']=int(data[12,2])
    manifest['source_static_triangles']-=sum(removed_reference.values())
    manifest['ordered_leaf_index'][0]=dict(original_leaves=len(leaves), spatial_nodes=int(data[index,1]-data[index,0])//3)
    manifest['removed_fixed_disc_triangles']=dict(removed_hybrid)

data[5,:2]=len(data), new_count
payload=np.asarray(bank+dimensions,dtype='<f4').tobytes()
struct.pack_into('<I',buf,0,len(data)+len(payload)//16)
manifest.pop('fixed_open_inlet_discs',None)
manifest.update(gate_count=new_count, moving_wh_inlets=discs[:6], receiver_inlet_enabled=args.receiver_inlet,
                manual_valve_geometry=gates)
tmp=path.with_suffix('.plant.tmp')
with tmp.open('wb') as dst:dst.write(buf);dst.write(payload)
tmp.replace(path)
manifest_path.write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
print(new_count,manifest['removed_fixed_disc_triangles'])
