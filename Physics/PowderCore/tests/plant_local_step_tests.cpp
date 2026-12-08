#include "powder/plant_pressure.hpp"
#include <cmath>
#include <iostream>

// Small deterministic fixtures accompany the 20k transfer comparison.
using namespace powder;
namespace {
void check(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}

struct Trial {
 std::vector<Grain> positions;
 GranularTiming timing;
 std::vector<PlantActuatorState> valves;
 double time;
};
Trial run(GranularConfig config,bool open,bool backdrive,unsigned iterations=2){
 auto& d=config.plant_data;
 const auto gates=plant_supplier_gates(d);
 const Grain a=d[gates[0]];
 for(unsigned j=0;j<unsigned(d[5].y);++j)d[int(d[5].x)+2*j+1].z=1;
 d[4].y=1;d[gates[0]+1].y=open?1.f:0.f;
 if(backdrive)config.small_valve.external_torque_nm=12.f;
 config.iterations=iterations;
 // An isolated airborne grain above A, one in WH and a fast pair in the straight transfer tube.
 std::vector<Grain> p{{a.x,a.y,a.z+.15f,0},{0,0,1.1f,1},
                      {2.3f,0,2.682f,0},{2.307f,0,2.682f,1}};
 std::vector<Grain> v(p.size());v[2].x=6.f;
 config.count=unsigned(p.size());GranularGPU gpu(config,p,v);
 gpu.update_plant_controls(d);gpu.advance(16,0,false);
 return {gpu.snapshot(),gpu.timing(),gpu.plant_valve_states(),gpu.time()};
}
void compare(const Trial& a,const Trial& b,float tolerance){
 check(std::abs(a.time-b.time)<1.e-7,"window time mismatch");
 for(size_t i=0;i<a.positions.size();++i){
  auto p=a.positions[i],q=b.positions[i];
  check(p.w==q.w && std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)<tolerance,"contact island displacement or ID mismatch");
 }
}
// Two distant clusters share a compact hash bucket. Overflow must preserve all
// contacts within each cluster and the distance test must discard its remote aliases.
void packed_neighbors(GranularConfig c){
 c.count=54;c.iterations=2;
 const float width=4.01f*c.radius;
 auto lower=[&](float p,float offset){return std::floor((p+offset)/width)*width-offset;};
 std::vector<Grain> initial(c.count),touching(c.count),zero(c.count);
 for(unsigned i=0;i<c.count;++i){
  const unsigned point=i%27;
  const float offset=i<27?0.f:16*width;
  float x=float(point%3),y=float((point/3)%3),z=float(point/9);
  initial[i]={offset+x*.008f,y*.008f,1.1f+z*.008f,float(i%2)};
  touching[i]={offset+lower(0,.46f)+.0005f+x*.003f,lower(0,.26f)+.0005f+y*.003f,
               lower(1.1f,.61f)+.0005f+z*.003f,initial[i].w};
 }
 std::vector<Grain> reference;
 for(unsigned mode:{0u,2u}){
  c.plant_local_step_level=mode;GranularGPU gpu(c,initial,zero);
  gpu.set_state(touching,zero);gpu.advance(1,0,false);auto actual=gpu.snapshot();
  if(!mode)reference=actual;
  else for(size_t i=0;i<actual.size();++i){
   auto p=actual[i],q=reference[i];
   check(p.w==q.w && std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)<2.e-6f,"packed bucket lost or duplicated contact");
  }
 }
}
// An ordinary grain and two 40 mm spheres approach across several powder cells.
void two_large_spheres(GranularConfig c){
 const auto gate=c.plant_data[plant_supplier_gates(c.plant_data)[0]];
 const float z=gate.z+.4f;
 std::vector<Grain> p{{gate.x-.0221f,gate.y,z,0},{gate.x,gate.y,z,0},{gate.x+.0401f,gate.y,z,1}};
 std::vector<Grain> v(p.size());v[0].x=.6f;v[2].x=-.4f;
 c.count=unsigned(p.size());c.radius=.02f;c.plant_particle_radii={.002f,.02f,.02f};
 for(unsigned level:{0u,2u}){
  c.plant_local_step_level=level;c.plant_large_spheres=0;
  GranularGPU reference(c,p,v);reference.advance(4,0,false);
  c.plant_large_spheres=2;
  GranularGPU sparse(c,p,v);sparse.advance(4,0,false);
  const auto expected=reference.snapshot(),actual=sparse.snapshot();
  const auto expected_v=reference.velocity_snapshot(),actual_v=sparse.velocity_snapshot();
  check(actual_v[0].x<.5f && actual_v[1].x<-.001f,"sphere/grain or sphere/sphere impulse missing");
  for(size_t i=0;i<p.size();++i){
   check(actual[i].w==expected[i].w && std::hypot(actual[i].x-expected[i].x,actual[i].y-expected[i].y,actual[i].z-expected[i].z)<3e-6f,
         "sphere broad phase lost or duplicated a contact");
   check(std::hypot(actual_v[i].x-expected_v[i].x,actual_v[i].y-expected_v[i].y,actual_v[i].z-expected_v[i].z)<.005f,"sphere contact velocity mismatch");
  }
 }
}
// A 40 mm sphere pushes a powder grain against a closed supply disc. Compare
// the sparse and full reaction ledgers and check the grain stays on the inlet side.
void loaded_disc(GranularConfig c){
 const auto gate=c.plant_data[plant_supplier_gates(c.plant_data)[0]];
 const float face=gate.z+plant_valve_disc_half_thickness_m;
 c.count=2;c.radius=.02f;c.plant_large_spheres=1;c.plant_particle_radii={.002f,.02f};
 std::vector<Grain> p{{gate.x,gate.y+.005f,face+.0021f,0},{gate.x,gate.y+.005f,face+.025f,0}};
 std::vector<Grain> v(2);v[1].z=-.7f;
 float reference=0;
 for(bool sparse:{false,true}){
  c.plant_sparse_valves=sparse;GranularGPU gpu(c,p,v);
  float peak=0;
  for(int i=0;i<12;++i){
   gpu.advance(2,0,false);
   check(gpu.snapshot()[0].z>=face+.0011f,"large sphere forced a powder grain through the disc");
   peak=std::max(peak,float(gpu.plant_valve_states()[0].normal_n));
  }
  check(peak>0,"missing loaded-disc reaction");
  if(sparse)check(std::abs(peak-reference)<.01f,"sparse loaded-disc reaction mismatch");
  reference=peak;
 }
}
// A valid contact with the closed disc accelerates a resting grain abruptly.
void displacement_replay(GranularConfig c){
 auto gates=plant_supplier_gates(c.plant_data);
 auto gate=c.plant_data[gates[0]];
 c.count=1;c.iterations=3;
 c.plant_data[gates[1]+1].y=1;
 std::vector<Grain> p{{gate.x,gate.y,gate.z+.0035f,0}},v(1);
 for(unsigned level:{0u,2u}){
  c.plant_local_step_level=level;
  GranularGPU gpu(c,p,v);gpu.advance(1,15,false);
  auto retries=gpu.timing().displacement_replays;
  check(retries>0 && retries<=4,"displacement fixture did not retry");
  const unsigned n=1u<<retries;
  auto fine=c;fine.dt=c.dt/n;
  GranularGPU reference(fine,p,v);reference.advance(n,15,false);
  check(reference.timing().displacement_replays==0,"unexpected subdivision in fine reference");
  auto a=gpu.snapshot()[0], b=reference.snapshot()[0];
  check(a.w==b.w && std::hypot(a.x-b.x,a.y-b.y,a.z-b.z)<1.e-7f &&
        std::abs(gpu.velocity_snapshot()[0].z-reference.velocity_snapshot()[0].z)<1.e-5f,
        "displacement replay differs from fine reference");
  check(std::abs(gpu.time()-reference.time())<1.e-9 &&
        std::abs(gpu.plant_valve_states()[1].energy_j-reference.plant_valve_states()[1].energy_j)<1.e-7 &&
        std::abs(gpu.plant_mixer_state().energy_j-reference.plant_mixer_state().energy_j)<1.e-7,
        "rejected window advanced the clock or drives twice");
  p[0].z=gate.z+.0031f;gpu.set_state(p,v);
  bool rejected=false;try{gpu.advance(1,15,false);}catch(const std::runtime_error&){rejected=true;}
  check(rejected && gpu.timing().displacement_replays==0,"penetration guard retried or bypassed");
  p[0].z=gate.z+.0035f;
 }
}
void sparse_load(GranularConfig c){
 auto a=c.plant_data[plant_supplier_gates(c.plant_data)[0]];
 // IDs 31 and 32 straddle mask words. ID 64 is the last, partially occupied word.
 std::vector<Grain> p(65);for(unsigned i=0;i<p.size();++i)p[i]={0.f+(i%9)*.006f,(i/9)*.006f,1.1f,0};
 p[31]={a.x,a.y+.012f,a.z+.0048f,0};p[32]={a.x,a.y-.012f,a.z-.0048f,1};
 p[64]={a.x+.012f,a.y,a.z+.0048f,0};c.count=unsigned(p.size());c.plant_local_step_level=0;
 std::vector<Grain> v(p.size());std::array<PlantActuatorState,2> state;
 for(int sparse=0;sparse<2;++sparse){
  c.plant_sparse_valves=sparse!=0;GranularGPU gpu(c,p,v);gpu.advance(1,0,false);state[sparse]=gpu.plant_valve_states()[0];
  auto away=p;for(auto& q:away)q.z+=.03f;
  gpu.set_state(away,v);gpu.advance(1,0,false);
  check(gpu.plant_valve_states()[0].normal_n==0,"stale contact after reset");
 }
 check(state[0].normal_n>0 && std::abs(state[1].normal_n-state[0].normal_n)<1.e-5f &&
       std::abs(state[1].contact_nm-state[0].contact_nm)<1.e-6f,"sparse drive reaction differs");
}
}
int main(int argc,char** argv){try{
 check(argc==2,"expected plant data directory");GranularConfig c;
 c.plant_data=read_plant_data(std::string(argv[1])+"/runtime.plant");
 c.plant=c.plant_threaded=c.kernel_optimize=c.simplified_plant=c.plant_powered_valves=c.plant_powered_mixer=true;
 c.radius=.002f;c.dt=.0005f;c.plant_wall_mode=5;
 c.plant_local_step_level=0;auto uniform=run(c,false,false);
 c.plant_local_step_level=1;auto closed=run(c,false,false);compare(closed,uniform,3.e-5f);
 check(closed.timing.local_particle_updates_saved>0,"closed supplier never used local steps");
 check(run(c,true,false).timing.local_particle_updates_saved==0,"opening command retained closed-supplier schedule");
 c.plant_local_step_level=2;auto routes=run(c,false,false);compare(routes,uniform,3.e-5f);
 check(routes.timing.local_particle_updates_saved>closed.timing.local_particle_updates_saved,"isolated WH region never used local steps");
 auto odd=run(c,false,false,3);c.plant_local_step_level=0;compare(odd,run(c,false,false,3),3.e-5f);
 c.plant_local_step_level=2;
 auto retry=run(c,false,true);c.plant_local_step_level=0;auto reference=run(c,false,true);
 check(retry.timing.local_batch_replays==1,"backdriven closed disc did not retry in lockstep");
 compare(retry,reference,2.e-6f);
 check(std::abs(retry.valves[0].angle_rad-reference.valves[0].angle_rad)<1.e-6f,"replay advanced drive twice");
 packed_neighbors(c);sparse_load(c);displacement_replay(c);two_large_spheres(c);loaded_disc(c);
 std::cout<<"PASS local contacts, valve change, odd sweeps, rollback, IDs, clock and sparse reaction\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
