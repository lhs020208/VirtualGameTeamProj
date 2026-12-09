#pragma once
#include "plant.hpp"
#include <array>
namespace powder {
// Ideal regulated reservoirs, gauge Pa relative to 101325 Pa. Test limits only.
inline double plant_valve_resistance(double radius,double aperture){
 if(!(radius>0&&aperture>0&&aperture<=1))throw std::invalid_argument("invalid open valve geometry");
 const double area=3.141592653589793*radius*radius;
 return .6*std::max(0.,1/(aperture*aperture)-1)/(area*area*.62*.62);
}
struct PlantPressureTargets {double supply=0,weighing=0,receiver=0;
 bool individual=false;
 std::array<double,6> sources{};
 double source(size_t index) const {return individual?sources.at(index):supply;}
};
inline void validate_plant_pressure_targets(PlantPressureTargets p){
 if(p.individual)for(double pa:p.sources)if(!std::isfinite(pa)||pa < -1000||pa>1000)
  throw std::invalid_argument("supplier gauge pressure outside [-1000,1000] Pa");
 if(!std::isfinite(p.supply)||!std::isfinite(p.weighing)||!std::isfinite(p.receiver)||p.supply < -1000||p.supply>1000||p.weighing < -1000||p.weighing>1000||p.receiver < -1000||p.receiver>0)
  throw std::invalid_argument("test gauge pressure outside supply/WH [-1000,1000], receiver [-1000,0] Pa");
}
inline PlantPressureTargets plant_pressure_preset(int stage){
 switch(stage){case 0:case 2:case 4:case 5:return {};case 1:return {500,-500,0};case 3:return {0,500,-1000};default:throw std::invalid_argument("invalid pressure stage");}
}
// A gas-only ideal pressure boundary at the first complete cell below the selected supplier's shut gate.
// The existing WH ideal regulator is the exhaust sink; no closed-gate gas bypass is introduced.
struct PlantSupplyAPurge {bool enabled=false;double gauge_pa=0;unsigned supplier=0;};
struct PlantSupplyAPurgePath {size_t route=0,first_cell=0;Grain inlet{};};
inline PlantSupplyAPurgePath plant_supply_purge_path(const std::vector<Grain>&d,const std::vector<PlantRoute>&routes,unsigned supplier){
 auto gates=plant_supplier_gates(d);
 if(gates.size()!=6||supplier>=6)throw std::invalid_argument("purge requires six-supplier topology");
 const auto gate=d[gates[supplier]];unsigned branch=0;
 for(size_t ri=0;ri<routes.size();++ri)if(routes[ri].phase==0){
  if(branch++!=supplier)continue;
  for(size_t ci=0;ci<routes[ri].cells.size();++ci){int at=routes[ri].cells[ci];
   if(at<int(d[0].z)||size_t(at)+2>=d.size())throw std::invalid_argument("purge route index invalid");
   auto a=d[at],b=d[at+1];
   if(a.z<gate.z&&b.z<a.z){
    if(std::abs(a.x-gate.x)>1e-5f||std::abs(a.y-gate.y)>1e-5f||std::abs(b.x-gate.x)>1e-5f||std::abs(b.y-gate.y)>1e-5f)
     throw std::invalid_argument("purge downstream gate/route mismatch");
    return {ri,ci,a};
   }
  }break;
 }
 throw std::invalid_argument("purge downstream route unavailable");
}
inline PlantSupplyAPurgePath plant_supply_a_purge_path(const std::vector<Grain>&d,const std::vector<PlantRoute>&routes){return plant_supply_purge_path(d,routes,0);}
inline void validate_plant_supply_a_purge(PlantSupplyAPurge p){
 if(p.supplier>=6||!std::isfinite(p.gauge_pa)||p.gauge_pa<0||p.gauge_pa>1000)
  throw std::invalid_argument("A purge trial boundary must be finite 0..1000 gauge Pa");
}
// Spring-return isolation, with a closed and an open limit switch. Stroke time
// and motive pressure are prototype settings, not a vessel pressure rating.
struct PlantReceiverAirSelector {
 double position=0;
 static constexpr double stroke_s=.25;
 bool closed() const {return position==0;}
 bool open() const {return position==1;}
 bool advance(double dt,bool request_vacuum){
  const bool was_closed=closed(),was_open=open();
  position=std::clamp(position+(request_vacuum?dt:-dt)/stroke_s,0.,1.);
  return closed()!=was_closed||open()!=was_open;
 }
};
struct PlantReceiverAirPermit {
 bool run=true,healthy=true;
 const PlantReceiverAirSelector* selector=nullptr; // null for steady-state network calculations
 bool discharge_requested=false;
};
struct PlantPressureState {
 bool discharge_air_fitted=false,vacuum_active=false,vacuum_isolated=true;
 double discharge_m3s=0;
 std::array<double,6> supply_m3s{};
 PlantPressureTargets applied;double weighing_regulator_m3s=0,transfer_m3s=0;
 PlantSupplyAPurge purge;double purge_m3s=0;
};
// The ideal WH regulator supplies q_out - sum(q_in); negative means extraction.
// This explicitly accounts for a reservoir source/sink, not a closed-node imbalance.
inline PlantPressureState plant_set_regulated_pressures(std::vector<Grain>&d,const std::vector<PlantRoute>&routes,PlantPressureTargets target,std::uint32_t suppliers,std::uint32_t supplier_air,bool hopper,bool hopper_air,bool receiver_open,PlantSupplyAPurge purge={},const std::vector<double>* apertures=nullptr,PlantReceiverAirPermit permit={}){
 validate_plant_pressure_targets(target);validate_plant_supply_a_purge(purge);
 if(d.size()<16||d[11].x!=0)throw std::invalid_argument("regulated pressure requires full plant");
 auto gates=plant_supplier_gates(d);int wh=plant_weighing_gate(d),rh=plant_receiver_gate(d);
 const auto inlets=plant_process_inlets(d);
 if(apertures){if(apertures->size()!=gates.size()+2+inlets.size())throw std::invalid_argument("valve aperture count mismatch");for(double a:*apertures)if(!std::isfinite(a)||a<0||a>1)throw std::invalid_argument("invalid valve aperture");}
 PlantPressureState state;state.applied=target;
 const auto discharge_routes=std::count_if(routes.begin(),routes.end(),[](const PlantRoute& r){return r.phase==2;});
 if(discharge_routes>1)throw std::invalid_argument("multiple RH discharge air routes");
 state.discharge_air_fitted=discharge_routes==1;
 const double outlet=apertures?(*apertures)[gates.size()+1]:double(receiver_open);
 const double wh_open=apertures?(*apertures)[gates.size()]:double(hopper);
 bool blow=false;
 if(state.discharge_air_fitted){
  const bool suction=permit.run&&permit.healthy&&target.receiver<0&&!receiver_open&&outlet==0;
  state.vacuum_active=suction&&(!permit.selector||permit.selector->open());
  state.vacuum_isolated=permit.selector?permit.selector->closed():!suction;
  state.applied.receiver=state.vacuum_active?target.receiver:0.;
  // The isolated motive line injects into the receiver cone above BV272. Never energize on
  // a partial/jammed discharge stroke, upstream transfer or pending suction.
  blow=permit.discharge_requested&&permit.run&&permit.healthy&&state.vacuum_isolated&&target.receiver==0&&receiver_open&&
       outlet>=.9998&&!hopper&&!hopper_air&&wh_open==0&&!purge.enabled;
 }else state.applied.receiver*=1-outlet;
 PlantSupplyAPurgePath purge_path;
 if(purge.enabled||purge.gauge_pa!=0)purge_path=plant_supply_purge_path(d,routes,purge.supplier);
 if(purge.enabled&&(suppliers||supplier_air||hopper||purge.gauge_pa<=target.weighing))
  throw std::invalid_argument("A purge requires closed suppliers/WH outlet and inlet pressure above WH");
 state.purge=purge;
 std::vector<std::vector<double>> flows;size_t branch=0,outputs=0,route_index=0;double input=0;
 for(const auto&r:routes){
  if(r.cells.empty()||(r.phase<0||r.phase>2))throw std::invalid_argument("invalid regulated route");
  bool enabled;double dp;
  if(r.phase==0){if(branch>=gates.size())throw std::invalid_argument("too many supplier routes");enabled=(suppliers&supplier_air&(std::uint32_t(1)<<branch))!=0;dp=target.source(branch)-target.weighing;++branch;}
  else if(r.phase==1){++outputs;enabled=hopper&&hopper_air;dp=target.weighing-state.applied.receiver;}
  else{enabled=blow;dp=500.;} // regulated motive air to a vented mixer, Pa(g)
  double opening=1,gate_radius=d[wh].w;
  if(apertures&&r.phase!=2){size_t index=r.phase==0?branch-1:gates.size();opening=(*apertures)[index];enabled=opening>1.e-8;gate_radius=r.phase==0?d[gates[index]].w:d[wh].w;}
  const bool purging=purge.enabled&&route_index==purge_path.route;
  const size_t first=purging?purge_path.first_cell:0;
  if(purging){enabled=true;dp=purge.gauge_pa-target.weighing;opening=1;}
  // Both valves restrict the same series branch. Purge starts after V101
  // but still passes through V102. All other supply routes are independent.
  double inletResistance=0;
  if((r.phase==0&&!inlets.empty())||(r.phase==1&&inlets.size()==7)){
   const size_t inlet=r.phase==0?branch-1:6;
   const int at=inlets[inlet];
   const double aperture=d[at+1].x==4.f?1.:(apertures?(*apertures)[gates.size()+2+inlet]:d[at+1].y);
   if(aperture<=1.e-8)enabled=false;
   else{
    const double bore=d[int(d[5].x)+2*int(d[5].y)+inlet].y;
    inletResistance=plant_valve_resistance(bore,aperture);
   }
  }
  auto loss=[&](double q){double sum=0;for(size_t ci=first;ci<r.cells.size();++ci){int at=r.cells[ci];if(at<int(d[0].z)||at+2>=int(d.size())||(at-int(d[0].z))%3||d[at+2].w!=r.phase)throw std::invalid_argument("regulated route cell mismatch");auto a=d[at],b=d[at+1],v=d[at+2];double length=std::hypot(std::hypot(b.x-a.x,b.y-a.y),b.z-a.z);sum+=v.z==1?plant_cell_loss(q,length,2*a.w*b.w/(a.w+b.w),v.y,4*a.w*b.w):plant_cell_loss(q,length,std::min(a.w,b.w),v.y);}if(r.phase==2)sum+=plant_cell_loss(q,.025,.008,1.5); // equivalent area of the annular jets and non-return inlet
   if(apertures&&r.phase!=2&&opening>1.e-8)sum+=q*q*plant_valve_resistance(gate_radius,opening);
   return sum+inletResistance*q*q;};
  loss(0);double q=0;
  if(enabled&&dp!=0){double lo=0,hi=1;if(loss(hi)<std::abs(dp))throw std::invalid_argument("pressure flow bracket exceeded");for(int n=0;n<55;++n){double mid=(lo+hi)/2;if(loss(mid)>std::abs(dp))hi=mid;else lo=mid;}q=std::copysign((lo+hi)/2,dp);}
  for(int at:r.cells){double radius=std::min(d[at].w,d[at+1].w);if(std::abs(q)/(3.141592653589793*radius*radius)>80)throw std::invalid_argument("pressure produces carrier speed above model limit");}
  std::vector<double> values(r.cells.size(),0);
  for(size_t ci=first;ci<values.size();++ci)values[ci]=q;
  flows.push_back(std::move(values));if(r.phase==0){input+=q;state.supply_m3s[branch-1]=q;}else if(r.phase==1)state.transfer_m3s=q;else state.discharge_m3s=q;
  if(purging)state.purge_m3s=q;
  ++route_index;
 }
 if(branch!=gates.size()||outputs!=1)throw std::invalid_argument("regulated route topology mismatch");
 // Commit only after every setting/route/flow passed validation.
 for(size_t i=0;i<routes.size();++i)for(size_t j=0;j<routes[i].cells.size();++j)d[routes[i].cells[j]+2].x=float(flows[i][j]);
 for(size_t i=0;i<gates.size();++i){d[gates[i]+1].y=(suppliers&(std::uint32_t(1)<<i))?1.f:0.f;d[gates[i]+1].z=1;}
 d[wh+1].y=hopper?1.f:0.f;d[wh+1].z=1;d[rh+1].y=receiver_open?1.f:0.f;d[rh+1].z=1;
 d[4].y=1;d[4].z=float(target.weighing);d[4].w=float(state.applied.receiver);state.weighing_regulator_m3s=state.transfer_m3s-input;
 return state;
}
}
