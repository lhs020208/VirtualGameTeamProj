R"CLC(
#if PLANT_IMPLICIT_CONTACT
// Solve F = k*(overlap - dt*v_next) - damping*v_next, v_next = vn + dt*F/m.
// Return the unilateral force for both the particle and the opposite drive torque.
float implicit_normal_force(float overlap,float vn,float stiffness,float damping,float mass,float dt){
 float resistance=damping+stiffness*dt;
 return fmax(0.f,(stiffness*overlap-resistance*vn)/(1.f+dt*resistance/mass));
}
#endif
#if GRANULAR_PLANT && PLANT_POWERED_VALVES
// SI Blender world X; the UE visual uses the reflected-Y equivalent (-world-X).
float3 valve_rotate(float3 p,float a){float s=sin(a),c=cos(a);return (float3)(p.x,c*p.y-s*p.z,s*p.y+c*p.z);}
float3 valve_turn(float3 v,float3 shaft,float a){
 return v*cos(a)+cross(shaft,v)*sin(a)+shaft*dot(shaft,v)*(1.f-cos(a));
}
float valve_distance(float3 p,float radius,float halfthickness,float3* normal){
 float radial=length(p.xy);float2 axis=radial>1.e-9f?p.xy/radial:(float2)(1,0);
 float dr=radial-radius,dz=fabs(p.z)-halfthickness;float2 outside=fmax((float2)(dr,dz),(float2)(0));
 float distance=length(outside)+fmin(fmax(dr,dz),0.f);
 if(dr>0&&dz>0)*normal=(float3)(axis*outside.x,copysign(outside.y,p.z))/length(outside);
 else if(dr>dz)*normal=(float3)(axis,0);else *normal=(float3)(0,0,copysign(1.f,p.z));
 return distance;
}
#ifdef PLANT_SPHERE_FIRST
// The pressure from a heavy sphere can move a small grain into a disc during
// the Jacobi sweeps, after its spring force was sampled. Resolve only the
// excess compression and charge the opposite impulse to the same actuator.
float3 limit_disc_compression(float3 p,float3 previous,float r,float dt,__global float4* d,int n,int i,float* weighing_shift
#if PLANT_SPARSE_VALVES
 ,__global uint* touched
#endif
){
 int count=(int)d[5].y,scratch=(int)d[5].w,base=(int)d[5].z,gates=(int)d[5].x;
 int candidate=(int)d[scratch+(count+1)*n+i].x;
 if(candidate==-1)return p;
 float mass=4.188790204786391f*r*r*r*d[1].w;
 for(int j=candidate>=0?candidate:0;j<(candidate>=0?candidate+1:count);++j){
  float4 g=d[gates+2*j],command=d[gates+2*j+1];
  float3 offset=p-g.xyz;
  float reach=g.w+r+.006f;
  if(dot(offset,offset)>reach*reach)continue;
  int k=base+6*j;float angle=d[k+1].x,halfwidth=d[k+5].y;
  float3 shaft=command.x==4.f?(float3)(0,0,1):command.x==3.f?(float3)(cos(command.w),sin(command.w),0):(float3)(1,0,0);
  float3 disc_point=valve_turn(offset,shaft,-angle);
  float3 old=valve_turn(previous-g.xyz,shaft,-angle);
  if(command.x==4.f){disc_point=disc_point.yzx;old=old.yzx;}
  float3 normal;float distance=valve_distance(disc_point,g.w,halfwidth,&normal);
  // Both the integrated disc force and its damping stay active inside this margin.
  float correction=.65f*r-distance;
  if(disc_point.z*old.z<0.f && length(disc_point.xy)<g.w && length(old.xy)<g.w){
   normal=(float3)(0,0,copysign(1.f,old.z));correction=.65f*r+halfwidth-dot(disc_point,normal);
  }
  if(correction<=0.f)continue;
  if(command.x==4.f)normal=normal.zxy;
  normal=valve_turn(normal,shaft,angle);
  float3 shift=normal*correction;p+=shift;
  float force=mass*correction/(dt*dt);
  int entry=scratch+(j+1)*n+i;
  d[entry].x-=dot(cross(offset,force*normal),shaft);
  d[entry].y+=force;d[entry].z=fmax(d[entry].z,fmax(0.f,r-distance));
  if(command.x==1.f)*weighing_shift+=shift.z;
#if PLANT_SPARSE_VALVES
  atomic_or(touched+j*((n+31)/32)+i/32,1u<<(i%32));
#endif
 }
 return p;
}
#endif
// One particle owns its force and each ledger entry: no floating atomic races.
// Soft normal spring/dashpot + Coulomb friction. Reaction is exactly -r x F.
__kernel void valve_contacts(__global const float4* pos,__global const float4* vel,__global float4* d,int n,float r,float dt,float mu,__global int* error
#if PLANT_LOCAL_STEPS
 ,__global const float4* schedule,int tick
#endif
#if PLANT_SPARSE_VALVES
 ,__global uint* touched
#endif
) {
 int i=get_global_id(0);if(i>=n)return;int count=(int)d[5].y,base=(int)d[5].z,scratch=(int)d[5].w;
 if(FROZEN(pos[i])){
  d[scratch+i]=(float4)(0);
  for(int j=0;j<count;++j)d[scratch+n+j*n+i]=(float4)(0);
  return;
 }
 if(pos[i].w<0.f)r=-pos[i].w;
#if PLANT_LOCAL_STEPS
 int stride=tick?(int)schedule[i].w:1;dt*=stride;
#endif
 float mass=4.188790204786391f*r*r*r*d[1].w;float3 acceleration=(float3)(0);float weighing_acceleration=0;
#ifdef PLANT_SPHERE_FIRST
 int candidate=-1;
#endif
 for(int j=0;j<count;++j){int k=base+6*j;float4 g=d[(int)d[5].x+2*j],state=d[k+1],cfg=d[k+4];float3 offset=pos[i].xyz-g.xyz;
  float4 ledger=(float4)(0);
#ifdef PLANT_SPHERE_FIRST
  float broad=g.w+4*r+.02f;
  if(dot(offset,offset)<broad*broad){
   candidate=candidate==-1?j:-2;
#if PLANT_SPARSE_VALVES
   d[scratch+n+j*n+i]=(float4)(0);
#endif
  }
#endif
  if(dot(offset,offset)<(g.w+r+.006f)*(g.w+r+.006f)){
   float4 command=d[(int)d[5].x+2*j+1];
   float3 shaft=command.x==3.f?(float3)(cos(command.w),sin(command.w),0.f):(float3)(1,0,0);
   // BV122 closes across a +X pipe and turns from +X normal towards +Y about +Z.
   if(command.x==4.f)shaft=(float3)(0,0,1);
   float3 discPosition=valve_turn(offset,shaft,-state.x);
   if(command.x==4.f)discPosition=discPosition.yzx;
   float3 normal;float distance=valve_distance(discPosition,g.w,d[k+5].y,&normal);float penetration=r-distance;
   if(penetration>0){
#if PLANT_LOCAL_STEPS
    if(stride>1 && (state.x!=0 || state.y!=0 || d[(int)d[5].x+2*j+1].y!=0))atomic_or(error,2048);
#endif
    if(command.x==4.f)normal=normal.zxy;
    normal=valve_turn(normal,shaft,state.x);float3 arm=offset-normal*r;
    float3 wall=cross(shaft,arm)*state.y,relative=vel[i].xyz-wall;
    float vn=dot(relative,normal);float damping=2*cfg.z*sqrt(cfg.y*mass);
    #if PLANT_IMPLICIT_CONTACT
    float fn=implicit_normal_force(penetration,vn,cfg.y,damping,mass,dt);
#else
    float fn=fmax(0.f,cfg.y*penetration-damping*vn);
#endif
    float3 tangent=relative-vn*normal;float speed=length(tangent);
    float3 force=fn*normal;if(speed>1.e-9f)force-=tangent*(fmin(mu*fn,mass*speed/dt)/speed);
    #if PLANT_WEIGHING
    if(d[(int)d[5].x+2*j+1].x==1.f)weighing_acceleration=force.z/mass;
#endif
    acceleration+=force/mass;ledger=(float4)(-dot(cross(arm,force),shaft),fn,penetration,0);
    // Never silently tunnel through a driven disc or conceal an invalid contact step.
    if(penetration>r*.8f)particle_fault(error,128);
   }
  }
#if PLANT_SPARSE_VALVES
  // Retain penetration even when the separating velocity makes normal force zero.
  if(ledger.z>0.f){
   d[scratch+n+j*n+i]=ledger;
   atomic_or(touched+j*((n+31)/32)+i/32,1u<<(i%32));
  }
#else
  d[scratch+n+j*n+i]=ledger;
#endif
 }
 d[scratch+i]=(float4)(acceleration,weighing_acceleration);
#ifdef PLANT_SPHERE_FIRST
 d[scratch+(count+1)*n+i]=(float4)((float)candidate,0,0,0);
#endif
}
// One workgroup per actuator. In-order dispatch gives a complete contact reduction.
__kernel void valve_drive(__global float4* d,int n,float dt,__global int* error
#if PLANT_LOCAL_STEPS
 ,int tick
#endif
#if PLANT_SPARSE_VALVES
 ,__global uint* touched
#endif
){
 int j=get_group_id(0),lane=get_local_id(0),k=(int)d[5].z+6*j,scratch=(int)d[5].w+n+j*n;
 float4 sum=(float4)(0);
#if PLANT_SPARSE_VALVES
 int words=(n+31)/32;
 for(int word=lane;word<words;word+=128){
  uint bits=touched[j*words+word];
  if(bits)touched[j*words+word]=0; // One lane owns each word; next contact dispatch is ordered.
  while(bits){
   int bit=31-(int)clz(bits & (0u-bits));bits&=bits-1;
   float4 v=d[scratch+32*word+bit];sum.xy+=v.xy;sum.z=fmax(sum.z,v.z);
  }
 }
#else
 for(int i=lane;i<n;i+=128){float4 v=d[scratch+i];sum.x+=v.x;sum.y+=v.y;sum.z=fmax(sum.z,v.z);}
#endif
 __local float4 loads[128];loads[lane]=sum;barrier(CLK_LOCAL_MEM_FENCE);
 for(int stride=64;stride>0;stride/=2){if(lane<stride){loads[lane].xy+=loads[lane+stride].xy;loads[lane].z=fmax(loads[lane].z,loads[lane+stride].z);}barrier(CLK_LOCAL_MEM_FENCE);}
 if(lane)return;if(error[0])return;
 float4 cfg=d[k],s=d[k+1],e=d[k+2],fault=d[k+3],contact=d[k+4],detail=d[k+5];
 float4 command=d[(int)d[5].x+2*j+1];
 if(command.x==4.f){
  // Locked at the open stop. Particle contact against the disc remains active.
  d[k+2]=(float4)(0,loads[0].x,0,e.w);
  detail.z=loads[0].y;detail.w=loads[0].z;d[k+5]=detail;
  return;
 }
 float target=command.y*1.57079632679f;
 if(target!=s.z||s.w==0){fault.x=0;fault.y=0;}s.z=target;
 float load=loads[0].x+detail.x,err=target-s.x;float cap=cfg.x*s.w;
 int powered=s.w>0&&fault.y==0&&fabs(err)>.00001f;
 float desired=copysign(fmin(cfg.z,sqrt(2*cfg.x/cfg.w*fabs(err))),err),gain=cfg.x/(.15f*cfg.z);
 // Implicit bounded torque/speed servo; power cap is mechanical eta*P, not P/0.
 float lo=s.y-dt*(cfg.x+contact.w+fabs(load))/cfg.w,hi=s.y+dt*(cfg.x+contact.w+fabs(load))/cfg.w;
 float motor=0,omega=s.y;for(int it=0;it<30;++it){omega=(lo+hi)*.5f;
  if(powered){float limit=fmin(cap,.35f*cfg.y*s.w/fmax(fabs(omega),1.e-6f));motor=clamp(gain*(desired-omega),-limit,limit);}
  else motor=clamp(-gain*omega,-contact.w,contact.w); // finite passive gearbox holding torque
  float residual=cfg.w*(omega-s.y)/dt-motor-load;if(residual>0)hi=omega;else lo=omega;
 }
 if(!powered&&fabs(s.y)<cfg.z*.001f&&fabs(load)<=contact.w){omega=0;motor=-load;}
 float angle=s.x+omega*dt;
 if(angle<=0){angle=0;omega=fmax(0.f,omega);}if(angle>=1.57079632679f){angle=1.57079632679f;omega=fmin(0.f,omega);}
 if(powered&&fabs(err)>.02f&&fabs(omega)<cfg.z*.02f&&fabs(motor)>cap*.95f)fault.x+=dt;else fault.x=0;
 if(fault.x>=fault.z)fault.y=1;
 float watts=powered?fmin(cfg.y*s.w,cfg.y*s.w*(.2f+.8f*pown(fabs(motor)/fmax(cap,1.e-6f),2))+fmax(0.f,motor*omega)/.35f):0.f;
 if(!isfinite(angle)||!isfinite(omega)||fabs(omega)*dt>.01f){atomic_or(error,256);return;}
#if PLANT_LOCAL_STEPS
 if(tick && target==0 && s.x==0 && angle>0)atomic_or(error,2048);
#endif
 s.x=angle;s.y=omega;e=(float4)(motor,loads[0].x,watts,e.w+watts*dt);detail.z=loads[0].y;detail.w=loads[0].z;
 d[k+1]=s;d[k+2]=e;d[k+3]=fault;d[k+5]=detail;
}
#endif
)CLC"
