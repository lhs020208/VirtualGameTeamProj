// Included inside GranularGPU::Impl. Each window ends with every particle at the same time.
 bool local_enabled=false;
 std::vector<Grain> local_pos,local_vel,local_reference,local_valves;
 size_t local_bytes=0;
 float local_limit2=0;
 unsigned local_stride=1;
 struct ActiveRange {size_t first,end;};
 std::array<ActiveRange,4> active_ranges;
 uint64_t local_savings=0;
 void read_grains(unsigned b,size_t offset,std::vector<Grain>& v){
  if(!v.empty())check(api.clEnqueueReadBuffer(queue,buffers[b],CL_TRUE,offset*sizeof(Grain),v.size()*sizeof(Grain),v.data(),0,nullptr,nullptr),"local window read");
 }
 void write_grains(unsigned b,size_t offset,const std::vector<Grain>& v){
  if(!v.empty())check(api.clEnqueueWriteBuffer(queue,buffers[b],CL_TRUE,offset*sizeof(Grain),v.size()*sizeof(Grain),v.data(),0,nullptr,nullptr),"local window restore");
 }
 struct LocalCell {int address,parent;float peak2=0;bool eligible=true;unsigned stride=1;Grain lo,hi;};
 std::vector<LocalCell> occupied;
 std::vector<int> membership,tile_index;
 bool prepare_local(unsigned fine,unsigned stride,float duration){
  local_stride=1;local_savings=0;
  const float fine_dt=duration/fine;
  const float margin=.25f+9.81f*duration;
  const float pitch=std::max(.05f,4*c.radius+2.8f*(std::sqrt(adaptive_peak2)+margin)*duration);
  const auto lower=c.plant_data[2],upper=c.plant_data[3];
  // The padding lets the 13 predecessor addresses below be indexed without wraparound.
  auto extent=[&](float lo,float hi){return std::ceil((double(hi)-lo)/pitch)+4.;};
  const double sx=extent(lower.x,upper.x),sy=extent(lower.y,upper.y),sz=extent(lower.z,upper.z);
  if(sx*sy*sz>2000000.)return false; // A very large sparse domain still has the uniform solver.
  const int width=int(sx),plane=width*int(sy);
  tile_index.assign(size_t(plane)*int(sz),-1);occupied.clear();membership.resize(c.count);
  local_pos.resize(c.count);local_vel.resize(c.count);local_valves.resize(6*size_t(c.plant_data[5].y));
  read_grains(0,0,local_pos);read_grains(2,0,local_vel);read_grains(15,valve_offset,local_valves);
  // Distinct islands are separated by an empty tile. Check every prediction and
  // projection on device, including the fast island, before accepting this window.
  const float travel=.48f*(pitch-2*c.radius);local_limit2=travel*travel;
  for(size_t i=0;i<c.count;++i){
   auto point=local_pos[i],v=local_vel[i];
   if(point.x<lower.x||point.x>upper.x||point.y<lower.y||point.y>upper.y||point.z<lower.z||point.z>upper.z)return false;
   int x=1+int((point.x-lower.x)/pitch),y=1+int((point.y-lower.y)/pitch),z=1+int((point.z-lower.z)/pitch);
   int address=x+width*y+plane*z;
   int& idx=tile_index[address];
   if(idx<0){idx=int(occupied.size());occupied.push_back({address,idx,0,true,1,point,point});}
   membership[i]=idx;auto& t=occupied[idx];
   t.lo.x=std::min(t.lo.x,point.x);t.lo.y=std::min(t.lo.y,point.y);t.lo.z=std::min(t.lo.z,point.z);
   t.hi.x=std::max(t.hi.x,point.x);t.hi.y=std::max(t.hi.y,point.y);t.hi.z=std::max(t.hi.z,point.z);
   t.peak2=std::max(t.peak2,v.x*v.x+v.y*v.y+v.z*v.z);
  }
  const size_t gates=size_t(c.plant_data[5].x),count=local_valves.size()/6;
  auto root=[&](int i){while(occupied[i].parent!=i){occupied[i].parent=occupied[occupied[i].parent].parent;i=occupied[i].parent;}return i;};
  const int rotor_root=int(c.plant_data[12].y);
  auto rotor_lo=c.plant_data[rotor_root],rotor_hi=c.plant_data[rotor_root+1],pivot=c.plant_data[1];
  const float rotor_radius=std::hypot(std::max(std::abs(rotor_lo.y-pivot.y),std::abs(rotor_hi.y-pivot.y)),
                                     std::max(std::abs(rotor_lo.z-pivot.z),std::abs(rotor_hi.z-pivot.z)));
  auto gap=[](float value,float lo,float hi){return std::max({lo-value,value-hi,0.f});};
  auto farthest=[](float value,float lo,float hi){return std::max(std::abs(value-lo),std::abs(value-hi));};
  for(size_t i=0;i<occupied.size();++i){
   auto& t=occupied[i];bool in_closed_supply=false,near_gate=false;
   for(size_t j=0;j<count;++j){
    auto g=c.plant_data[gates+2*j],command=c.plant_data[gates+2*j+1],state=local_valves[6*j+1];
    if(command.y==0 && state.x==0 && state.y==0){
     if(c.plant_local_step_level==1 && command.x==0 && t.lo.z>=g.z-.005f){
      // Use an interior seed below half the nearest supplier spacing. The graph
      // and travel guard determine isolation independently of this eligibility test.
      float separation=1.f;
      for(size_t k=0;k<count;++k)if(k!=j && c.plant_data[gates+2*k+1].x==0){
       auto h=c.plant_data[gates+2*k];separation=std::min(separation,std::hypot(g.x-h.x,g.y-h.y));
      }
      if(std::hypot(farthest(g.x,t.lo.x,t.hi.x),farthest(g.y,t.lo.y,t.hi.y))<.45f*separation)in_closed_supply=true;
     }
    }else{
     float dx=gap(g.x,t.lo.x,t.hi.x),dy=gap(g.y,t.lo.y,t.hi.y),dz=gap(g.z,t.lo.z,t.hi.z);
     float reach=g.w+c.radius+travel+.006f;if(dx*dx+dy*dy+dz*dz<reach*reach)near_gate=true;
    }
   }
   const float reach=travel+c.radius;
   bool near_rotor=t.hi.x>=rotor_lo.x-reach && t.lo.x<=rotor_hi.x+reach &&
       std::hypot(gap(pivot.y,t.lo.y,t.hi.y),gap(pivot.z,t.lo.z,t.hi.z))<=rotor_radius+reach;
   t.eligible=(in_closed_supply || c.plant_local_step_level==2) && !near_gate && !near_rotor;
   for(int z=-1;z<=0;++z)for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
    int offset=x+width*y+plane*z;if(offset>=0)continue;
    int neighbor=tile_index[t.address+offset];if(neighbor>=0)occupied[root(neighbor)].parent=root(int(i));
   }
  }
  for(size_t i=0;i<occupied.size();++i){auto& group=occupied[root(int(i))];group.eligible&=occupied[i].eligible;group.peak2=std::max(group.peak2,occupied[i].peak2);}
  for(auto& tile:occupied)if(tile.eligible){
   float safe=minimum_radius*.38f/(std::sqrt(tile.peak2)+margin);
   for(unsigned k=2;k<=stride && fine_dt*k<=safe;k*=2)tile.stride=k;
  }
  local_reference=local_pos;active_ranges.fill({c.count,0});
  for(size_t i=0;i<c.count;++i){
   unsigned k=occupied[root(membership[i])].stride;local_reference[i].w=float(k);local_savings+=fine-fine/k;
   for(unsigned phase=0;phase<stride;phase+=k){
    auto& range=active_ranges[phase];range.first=std::min(range.first,i);range.end=i+1;
   }
  }
  if(!local_savings)return false;
  local_stride=stride;
  write_grains(30,0,local_reference);
  return true;
 }
 // Only persistent state is saved. Contact scratch and sparse masks are rebuilt
 // by the next ordered dispatch; the wall cache is invalidated on rollback.
 void copy_window_state(bool restore){
  size_t cursor=0;
  auto copy=[&](unsigned b,size_t offset,size_t records){
   const size_t at=cursor*sizeof(Grain),device_offset=offset*sizeof(Grain);
   check(api.clEnqueueCopyBuffer(queue,buffers[restore?33:b],buffers[restore?b:33],
       restore?at:device_offset,restore?device_offset:at,records*sizeof(Grain),
       0,nullptr,nullptr),"adaptive window state copy");
   cursor+=records;
  };
  copy(0,0,c.count);copy(2,0,c.count);
  if(c.plant_powered_valves)copy(15,valve_offset,6*size_t(c.plant_data[5].y));
  if(c.plant_powered_mixer)copy(27,0,7);
  if(weighing_load.supported)copy(28,0,c.count);
 }
