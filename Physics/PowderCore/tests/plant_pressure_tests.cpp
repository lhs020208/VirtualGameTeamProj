#include "powder/plant_pressure.hpp"
#include <iostream>
#include <cstring>
#include <limits>
int main(int argc,char**argv){try{
 if(argc!=2)throw std::runtime_error("data directory");std::string root=argv[1];auto d=powder::read_plant_data(root+"/runtime.plant"),original=d;auto routes=powder::read_plant_routes(root+"/runtime.routes");
 unsigned cases=0;
 for(auto p:{powder::PlantPressureTargets{NAN,0,0},{0,INFINITY,0},{1501,0,0},{0,-1501,0},{0,0,1},{0,0,-1501}}){bool rejected=false;try{powder::plant_set_regulated_pressures(d,routes,p,3,3,true,true,false);}catch(const std::invalid_argument&){rejected=true;}if(!rejected||std::memcmp(d.data(),original.data(),d.size()*sizeof(d[0])))throw std::runtime_error("invalid input changed state");++cases;}
 // The added inlet valves are in series with the legacy outlets. Verify their
 // closed state, then open them for the existing outlet/pressure sweep.
 const auto inlets=powder::plant_process_inlets(d);
 if(!inlets.empty()){
  powder::plant_set_regulated_pressures(d,routes,{500,0,-500},63,63,true,true,false);
  for(const auto& r:routes)if((r.phase==0||(r.phase==1&&inlets.size()==7))&&d[r.cells.front()+2].x!=0)throw std::runtime_error("closed process inlet leaked");
  for(int inlet:inlets)d[inlet+1].y=1;
 }
 for(int stage=0;stage<6;++stage)for(unsigned mask:{0u,1u,2u,3u,63u})for(bool wh:{false,true})for(bool rh:{false,true}){
  auto p=powder::plant_pressure_preset(stage);auto state=powder::plant_set_regulated_pressures(d,routes,p,mask,mask,wh,wh,rh);double in=0,out=0;unsigned supplier=0;
  if(state.applied.receiver!=(rh?0:p.receiver))throw std::runtime_error("receiver vent override");
  for(const auto&r:routes){if(r.phase==2)continue;double q=d[r.cells[0]+2].x,dp=r.phase==0?p.supply-p.weighing:p.weighing-state.applied.receiver;bool open=r.phase==0?(mask&(1u<<supplier++))!=0:wh;
   if((!open||dp==0)?q!=0:q*dp<=0)throw std::runtime_error("flow direction / closed valve");
   for(int at:r.cells)if(d[at+2].x!=q)throw std::runtime_error("route continuity");if(r.phase==0)in+=q;else out=q;
  }
  if(std::abs(in+state.weighing_regulator_m3s-out)>1e-7)throw std::runtime_error("regulated reservoir balance");++cases;
 }
 // Pending closure cuts the carrier flow before the occupied physical disk closes.
 auto pending=powder::plant_set_regulated_pressures(d,routes,{500,-500,-1000},3,0,true,false,false);for(const auto&r:routes)if(d[r.cells.front()+2].x!=0)throw std::runtime_error("pending closure flow");
 for(auto p:{powder::PlantPressureTargets{1000,-1000,-1000},{-1000,1000,0}}){powder::plant_set_regulated_pressures(d,routes,p,63,63,true,true,false);powder::validate_plant_data(d);++cases;}
 powder::GranularConfig c;c.plant=true;c.plant_threaded=true;c.kernel_optimize=true;c.plant_wall_mode=5;c.radius=.002f;c.dt=.00001f;c.iterations=8;c.count=1;c.plant_data=d;
 std::vector<powder::Grain> seed{{2.3f,0,2.682f,0}},zero(1);powder::GranularGPU gpu(c,seed,zero);
 double vx[3]{};for(int i=0;i<3;++i){powder::PlantPressureTargets p{0,i==0?500.:i==1?-500.:0.,0};powder::plant_set_regulated_pressures(d,routes,p,0,0,true,true,false);gpu.update_plant_field(d);gpu.set_state(seed,zero);gpu.advance(16,0,false);vx[i]=gpu.velocity_snapshot()[0].x;}
 if(!(vx[0]>0&&vx[1]<0&&std::abs(vx[2])<1e-7))throw std::runtime_error("pressure did not drive signed GPU drag");
 for(int i=0;i<30;++i){auto p=powder::plant_pressure_preset(i%6);powder::plant_set_regulated_pressures(d,routes,p,3,3,i%2!=0,i%2!=0,i%3==0);gpu.update_plant_field(d);gpu.set_state(seed,zero);gpu.advance(16,0,false);auto a=gpu.snapshot()[0];if(!std::isfinite(a.x+a.y+a.z))throw std::runtime_error("repeated GPU update");}
 if(routes.back().phase==2){
  const auto& jet=routes.back();std::vector<double> angles(static_cast<size_t>(d[5].y),0);
  powder::PlantReceiverAirSelector selector;powder::PlantReceiverAirPermit permit{true,true,&selector,true};
  auto apply=[&](double vacuum,bool wh,bool rh){
   auto s=powder::plant_set_regulated_pressures(d,routes,{0,0,vacuum},0,0,wh,wh,rh,{},&angles,permit);
   if(!s.discharge_air_fitted||(s.vacuum_active&&s.discharge_m3s>0))throw std::runtime_error("simultaneous air sources");
   for(int cell:jet.cells)if(std::abs(d[cell+2].x-s.discharge_m3s)>1e-8||d[cell+1].z>=d[cell].z)
    throw std::runtime_error("inconsistent discharge air direction");
   return s;
  };
  selector.advance(.25,true);if(!apply(-500,false,false).vacuum_active)throw std::runtime_error("suction not applied");
  angles[7]=1;selector.advance(.1,false);
  if(apply(0,false,true).discharge_m3s!=0)throw std::runtime_error("upper isolation not seated");
  selector.advance(.2,false);
  if(apply(-500,false,true).discharge_m3s!=0)throw std::runtime_error("pending vacuum conflict");
  for(double opening:{0.,.5,.98}){angles[7]=opening;if(apply(0,false,true).discharge_m3s!=0)throw std::runtime_error("partial opening");}
  angles[7]=1;angles[6]=.1;
  if(apply(0,false,true).discharge_m3s!=0)throw std::runtime_error("WH still travelling");
  angles[6]=0;if(apply(0,true,true).discharge_m3s!=0)throw std::runtime_error("upstream opening");
  permit.healthy=false;if(apply(0,false,true).discharge_m3s!=0)throw std::runtime_error("actuator fault");
  permit.healthy=true;permit.run=false;if(apply(0,false,true).discharge_m3s!=0)throw std::runtime_error("paused assist");
  permit.run=true;permit.discharge_requested=false;
  if(apply(0,false,true).discharge_m3s!=0)throw std::runtime_error("open valve with solenoid off");
  permit.discharge_requested=true;const auto blowing=apply(0,false,true);
  if(!(blowing.discharge_m3s>0&&blowing.vacuum_isolated&&blowing.applied.receiver==0&&blowing.transfer_m3s==0))
   throw std::runtime_error("discharge boundary");
  gpu.update_plant_field(d);
  for(auto probe:{powder::Grain{3,0,1.33f,0},powder::Grain{3,0,2.06f,0},powder::Grain{3,0,2.33f,0},powder::Grain{3,0,2.42f,0},powder::Grain{3.31f,0,3.537f,0}}){
   gpu.set_state({probe},zero);auto gas=gpu.plant_air_snapshot().front();
   if(probe.z<2.36 ? !(gas.z<0&&std::abs(gas.x)+std::abs(gas.y)<1e-6) : (gas.x!=0||gas.y!=0||gas.z!=0))
    throw std::runtime_error("wrong gas velocity at neck, above ring or vacuum spool");
  }
  // Same particle and position in the mixer neck, with and without motive air.
  auto neck_velocity=[&](){
   gpu.update_plant_field(d);
   gpu.set_state({powder::Grain{3,0,1.33f,0}},zero);
   gpu.advance(16,0,false);
   return gpu.velocity_snapshot().front().z;
  };
  const double assisted_vz=neck_velocity();
  // Follow one grain from the reducer through the 44 mm neck into MX301.
  gpu.set_state({powder::Grain{3,0,1.375f,0}},zero);
  const double start=gpu.time();
  double grain_z=1.375;
  while(grain_z>1.29 && gpu.time()-start<.2){
   gpu.advance(64,0,false);
   grain_z=gpu.snapshot().front().z;
  }
  if(!std::isfinite(grain_z)||grain_z>1.29)throw std::runtime_error("grain did not cross the mixer inlet");
  std::cout<<"RH reducer to mixer, grain z="<<grain_z<<" m in "<<gpu.time()-start<<" s\n";
  if(apply(0,false,false).discharge_m3s!=0)throw std::runtime_error("closing command failed to cut motive air");
  permit.discharge_requested=false;
  if(apply(0,false,true).discharge_m3s!=0)throw std::runtime_error("manual stop with valve still open");
  const double gravity_vz=neck_velocity();
  if(!(assisted_vz<gravity_vz && gravity_vz<0))throw std::runtime_error("downward air did not accelerate the grain");
  std::cout<<"RH neck grain vz (m/s) assisted="<<assisted_vz<<" gravity="<<gravity_vz<<'\n';
  std::cout<<"PASS RH interlock, seat travel, reversal, pause and fault; OpenCL downward bore & zero upper gas, flow L/s="<<1000*blowing.discharge_m3s<<'\n';
 }
 std::cout<<"PASS CPU cases="<<cases<<"; invalid atomic rejection, presets, signed flow, closed/pending valves, receiver vent, regulator balance; GPU vx="<<vx[0]<<","<<vx[1]<<","<<vx[2]<<"; 30 repeated updates\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
