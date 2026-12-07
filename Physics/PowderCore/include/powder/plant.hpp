#pragma once
#include "granular.hpp"
#include <cmath>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <algorithm>
#include <set>
namespace powder {
// Packed source-mesh BVHs, route cells and valve locations. SI, Blender XYZ.
inline bool valid_plant_valve_target(float phase,float value){
 return phase==3 ? (value>=0&&value<=1) : (value==0||value==1);
}
inline void validate_plant_data(const std::vector<Grain>& d){
 auto need=[](bool ok){if(!ok)throw std::invalid_argument("invalid plant geometry/flow data");};
 need(d.size()>=16&&d.size()<4000000);
 for(auto a:d)for(float v:{a.x,a.y,a.z,a.w})need(std::isfinite(v));
 auto index=[&](float f){need(f>=0&&f<d.size()&&std::floor(f)==f);return int(f);};
 need(d[1].w>=100&&d[1].w<=10000);need(d[2].x<d[3].x&&d[2].y<d[3].y&&d[2].z<d[3].z);
 need(d[4].x>=0&&d[4].x<=2&&std::floor(d[4].x)==d[4].x);
 need(d[10].x==0||d[10].x==1||d[10].x==2);need(d[11].x>=0&&d[11].x<=4&&std::floor(d[11].x)==d[11].x);
 if(d[10].x==1){
  for(int group=0;group<2;++group){int start=index(group?d[9].z:d[9].x);float nf=group?d[9].w:d[9].y;need(nf>=0&&nf<=4096&&std::floor(nf)==nf);int n=int(nf);need(start>=16&&start+4*n<=d.size());if(!group)need(n>0);
   for(int j=0;j<n;++j){int k=start+4*j;for(int a=1;a<=3;++a){auto u=d[k+a];need(u.w>.0013f&&u.w<10);need(std::abs(u.x*u.x+u.y*u.y+u.z*u.z-1)<1e-4);for(int b=a+1;b<=3;++b){auto v=d[k+b];need(std::abs(u.x*v.x+u.y*v.y+u.z*v.z)<1e-4);}}}
  }
 }
 if(d[10].x==2){
  need(d[10].z==0&&d[10].w==0); // GPU-only cache pointers must not come from assets.
  need(d[14].x<d[14].y&&d[15].x<d[15].y&&d[14].w>0);
  for(int tree=0;tree<2;++tree){int root=index(tree?d[12].y:d[12].x),end=index(tree?d[13].y:d[13].x);need(root>=16&&end>root&&(end-root)%2==0);size_t shapes=0;
   for(int at=root;at<end;at+=2){auto lo=d[at],hi=d[at+1];need(lo.x<=hi.x&&lo.y<=hi.y&&lo.z<=hi.z);
    if(lo.w>=0){need(index(lo.w)==at+2&&hi.w>at+2&&hi.w<=end&&std::floor(hi.w)==hi.w&&(int(hi.w)-root)%2==0);}
    else {need(-lo.w>=1&&-lo.w<=8&&std::floor(lo.w)==lo.w);int refs=index(hi.w);need(refs>=end&&refs+int(-lo.w)<=d.size());shapes+=size_t(-lo.w);
     for(int j=0;j<int(-lo.w);++j){auto ref=d[refs+j];int k=index(ref.x);need(ref.y==1||ref.y==2||ref.y==3||ref.y==4);need(k>=16&&k+((ref.y==1||ref.y==4)?3:ref.y==2?4:5)<=root);
      if(ref.y==3){int edges=index(d[k+4].x);float n=d[k+4].y;need(n>=3&&n<=100000&&std::floor(n)==n&&edges+int(n)<=root);for(int edgeIndex=0;edgeIndex<int(n);++edgeIndex){auto e=d[edges+edgeIndex];need(std::hypot(e.x-e.z,e.y-e.w)>1e-9);}}
      if(ref.y==3&&d[k+4].w!=0){
       int eroot=index(d[k+4].z),eend=index(d[k+4].w);need(eroot>=k+5&&eend>eroot&&eend<=root&&(eend-eroot)%2==0);std::set<int> edgeIds;
       for(int en=eroot;en<eend;en+=2){auto el=d[en],eh=d[en+1];need(el.x<=eh.x&&el.y<=eh.y);
        if(el.w>=0)need(index(el.w)==en+2&&eh.w>en+2&&eh.w<=eend&&std::floor(eh.w)==eh.w&&(int(eh.w)-eroot)%2==0);
        else {need(-el.w>=1&&-el.w<=8&&std::floor(el.w)==el.w);int refsStart=index(eh.w);need(refsStart>=eend&&refsStart+int(-el.w)<=root);for(int ei=0;ei<int(-el.w);++ei){float id=d[refsStart+ei].x;need(id>=0&&id<d[k+4].y&&std::floor(id)==id&&edgeIds.insert(int(id)).second);}}
       }need(edgeIds.size()==size_t(d[k+4].y));
      }
      if(ref.y==4){auto u=d[k+1];need(u.w>0&&u.w<10&&std::abs(u.x*u.x+u.y*u.y+u.z*u.z-1)<1e-4&&d[k+2].x>0&&d[k+2].y>d[k+2].x);}
      if(ref.y==2||ref.y==3)for(int a=1;a<=3;++a){auto u=d[k+a];need(u.w>1e-7&&u.w<10&&std::abs(u.x*u.x+u.y*u.y+u.z*u.z-1)<1e-4);for(int b=a+1;b<=3;++b){auto v=d[k+b];need(std::abs(u.x*v.x+u.y*v.y+u.z*v.z)<1e-4);}}
     }
    }
   }
   float auxiliary=tree?d[13].w:d[13].z;
   if(auxiliary!=0){int header=index(auxiliary),aroot=index(d[header].x),aend=index(d[header].y);need(aroot==header+1&&aend>aroot&&(aend-aroot)%3==0);std::vector<int> original;for(int at=root;at<end;at+=2)if(d[at].w<0)original.push_back(at);need(d[header].z==original.size());std::set<int> ids;
    auto contains=[&](int outer,int inner){auto a=d[outer],b=d[outer+1],x=d[inner],y=d[inner+1];need(a.x<=x.x&&a.y<=x.y&&a.z<=x.z&&b.x>=y.x&&b.y>=y.y&&b.z>=y.z);};
    for(int at=aroot;at<aend;at+=3){auto lo=d[at],hi=d[at+1],rank=d[at+2];need(lo.x<=hi.x&&lo.y<=hi.y&&lo.z<=hi.z&&rank.x>=0&&rank.y<original.size()&&rank.x<=rank.y);
     if(lo.w>=0){int left=index(lo.w);need(left==at+3);int right=d[left].w>=0?index(d[left+1].w):left+3;need(right<aend);int escape=d[right].w>=0?int(d[right+1].w):right+3;need(hi.w==escape&&escape<=aend);contains(at,left);contains(at,right);need(rank.x==std::min(d[left+2].x,d[right+2].x)&&rank.y==std::max(d[left+2].y,d[right+2].y));}
     else {need(-lo.w>=1&&-lo.w<=4&&std::floor(lo.w)==lo.w);int refs=index(hi.w);need(refs>=aend&&refs+int(-lo.w)<=d.size());for(int j=0;j<int(-lo.w);++j){auto ref=d[refs+j];need(ref.y>=0&&ref.y<original.size()&&std::floor(ref.y)==ref.y&&ref.x==original[int(ref.y)]&&ids.insert(int(ref.y)).second&&ref.y>=rank.x&&ref.y<=rank.y);contains(at,int(ref.x));}}
    }need(ids.size()==original.size());
   }
   need(shapes==size_t(tree?d[12].w:d[12].z));
  }
 }
 std::set<int> visited;
 std::function<void(int,int)> walk=[&](int at,int depth){need(at>=16&&at+1<d.size()&&depth<60&&visited.insert(at).second);auto lo=d[at],hi=d[at+1];need(lo.x<=hi.x&&lo.y<=hi.y&&lo.z<=hi.z);
  if(lo.w>=0){walk(index(lo.w),depth+1);walk(index(hi.w),depth+1);}
  else {need(-lo.w<=16&&std::floor(lo.w)==lo.w);int start=index(hi.w);need(start>=16&&start+int(-lo.w)*3<=d.size());for(int j=0;j<int(-lo.w);++j){auto a=d[start+3*j],b=d[start+3*j+1],c=d[start+3*j+2];double x=(b.y-a.y)*(c.z-a.z)-(b.z-a.z)*(c.y-a.y),y=(b.z-a.z)*(c.x-a.x)-(b.x-a.x)*(c.z-a.z),z=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);need(x*x+y*y+z*z>1e-24);}}
 };
 for(float root:{d[0].x,d[0].y})if(root!=-1)walk(index(root),0);
 int start=index(d[0].z),count=int(d[0].w);need(count>=0&&count==d[0].w&&start+3*count<=d.size());
 for(int j=0;j<count;++j){auto a=d[start+3*j],b=d[start+3*j+1],q=d[start+3*j+2];need(a.w>.001&&b.w>.001&&a.w<2&&b.w<2);need(std::hypot(std::hypot(b.x-a.x,b.y-a.y),b.z-a.z)>1e-7);need(q.w>=0&&q.w<=2&&std::floor(q.w)==q.w);need(std::abs(q.x)/(3.141592653589793*std::pow(std::min(a.w,b.w),2))<=80);}
 int gates=index(d[5].x),n=int(d[5].y);need(n>=0&&n==d[5].y&&gates+2*n<=d.size());for(int i=0;i<n;++i){need(d[gates+2*i].w>0);float phase=d[gates+2*i+1].x;need(phase>=0&&phase<=4&&std::floor(phase)==phase);auto control=d[gates+2*i+1];need(valid_plant_valve_target(phase,control.y)&&(control.z==0||control.z==1));}
 int grid=index(d[6].x),size=1;for(float v:{d[6].y,d[6].z,d[6].w}){need(v>=1&&v<=256&&std::floor(v)==v);size*=int(v);}need(size<=1000000&&grid+size<=d.size()&&d[7].w>0);
 for(int i=grid;i<grid+size;++i){int entries=int(d[i].y);need(entries>=0&&entries==d[i].y);if(!entries)continue;int at=index(d[i].x);need(at+entries<=d.size());for(int j=0;j<entries;++j){int cell=index(d[at+j].x);need(cell>=start&&cell<start+3*int(d[0].w)&&(cell-start)%3==0);}}
}
// GPU-only threaded nodes reference original triangles. Right-first preorder
// matches the legacy LIFO stack's projection order exactly.
inline std::vector<Grain> plant_threaded_upload(const std::vector<Grain>& source){
 validate_plant_data(source);auto out=source;
 std::function<int(int)> emit=[&](int old){int at=int(out.size());auto lo=source[old],hi=source[old+1];out.push_back(lo);out.push_back(hi);
  if(lo.w>=0){int first=emit(int(hi.w));emit(int(lo.w));out[at].w=float(first);out[at+1].w=float(out.size());}
  return at;
 };
 int a=source[0].x<0?-1:emit(int(source[0].x)),ae=int(out.size());
 int b=source[0].y<0?-1:emit(int(source[0].y)),be=int(out.size());
 if(out.size()>=4000000)throw std::invalid_argument("threaded plant data too large");
 out[8]={float(a),float(ae),float(b),float(be)};return out;
}
inline std::vector<Grain> read_plant_data(const std::string& path){std::ifstream f(path,std::ios::binary);std::uint32_t n=0;f.read(reinterpret_cast<char*>(&n),4);if(!f||n<16||n>=4000000)throw std::runtime_error("plant file header invalid");std::vector<Grain>d(n);f.read(reinterpret_cast<char*>(d.data()),n*sizeof(Grain));if(!f||f.peek()!=EOF)throw std::runtime_error("plant file length invalid");validate_plant_data(d);return d;}
// Incompressible, quasi-steady 1D pipe cells: Darcy-Weisbach + minor losses.
// One-way dilute carrier gas only. No resolved turbulence or powder pressure feedback.
inline double plant_cell_loss(double q,double length,double radius,double minor=0,double area_override=0){
 if(!std::isfinite(q)||!std::isfinite(length)||!std::isfinite(radius)||length<=0||radius<=0||minor<0)throw std::invalid_argument("invalid pipe cell");
 double u=std::abs(q)/(area_override>0?area_override:3.141592653589793*radius*radius),re=1.2*u*2*radius/1.81e-5;
 if(re==0)return 0;double lam=64/re,turb=.3164/std::pow(std::max(re,1.),.25),w=std::clamp((re-2300)/1700.,0.,1.);
 double loss=((lam*(1-w)+turb*w)*length/(2*radius)+minor)*.5*1.2*u*u;return std::copysign(loss,q);
}
// Test valve schedule, not a mass-loss tolerance: retained grains stay simulated.
inline bool plant_discharge_ready(int received,int total,double elapsed,double fraction=.98,double wait=2.){
 if(total<=0||received<0||received>total||!std::isfinite(elapsed)||elapsed<0||!std::isfinite(fraction)||fraction<=0||fraction>1||!std::isfinite(wait)||wait<0)throw std::invalid_argument("invalid plant discharge schedule");
 return received==total||(elapsed>=wait&&double(received)/total>=fraction);
}
struct PlantRoute {int phase=0;std::vector<int> cells;};
inline std::vector<PlantRoute> read_plant_routes(const std::string& path){std::ifstream f(path);int n; if(!(f>>n)||n<1||n>32)throw std::runtime_error("invalid route file");std::vector<PlantRoute> routes(n);for(auto&r:routes){int count;if(!(f>>r.phase>>count)||r.phase<0||r.phase>2||count<1||count>10000)throw std::runtime_error("invalid route header");r.cells.resize(count);for(auto&c:r.cells)if(!(f>>c))throw std::runtime_error("invalid route cell");}return routes;}
inline void solve_plant_pressure(std::vector<Grain>&d,const std::vector<PlantRoute>& routes,double drop){
 if(!std::isfinite(drop)||drop<0||drop>3000)throw std::invalid_argument("test pressure drop must be 0..3000 Pa");
 for(const auto&r:routes){double hi=1;auto loss=[&](double q){double sum=0;for(int i:r.cells){if(i<int(d[0].z)||i+2>=d.size()||(i-int(d[0].z))%3||d[i+2].w!=r.phase)throw std::invalid_argument("route index mismatch");auto a=d[i],b=d[i+1];double l=std::hypot(std::hypot(b.x-a.x,b.y-a.y),b.z-a.z),rad=std::min(a.w,b.w);if(d[i+2].z==1)sum+=plant_cell_loss(q,l,2*a.w*b.w/(a.w+b.w),d[i+2].y,4*a.w*b.w);else sum+=plant_cell_loss(q,l,rad,d[i+2].y);}return sum;};double lo=0;
  for(int k=0;k<80;++k){double q=(lo+hi)/2;if(loss(q)>drop)hi=q;else lo=q;}
  double q=r.phase==2?0.:(lo+hi)/2;for(int i:r.cells)d[i+2].x=float(q);
 }validate_plant_data(d);
}
inline std::vector<int> plant_supplier_gates(const std::vector<Grain>& d){
 std::vector<int> result;for(int j=0;j<int(d[5].y);++j){int k=int(d[5].x)+2*j;if(d[k+1].x==0)result.push_back(k);}if(result.empty()||result.size()>32)throw std::invalid_argument("supplier count must be 1..32");return result;
}
// In the six-inlet layout the outlet indices remain stable. The appended
// phase-3 records follow the supplier route order. Old files have no such records.
inline std::vector<int> plant_process_inlets(const std::vector<Grain>& d){
 std::vector<int> inlets;
 const int base=int(d[5].x), count=int(d[5].y);
 for(int j=0;j<count;++j){
  const int k=base+2*j;
  if(d[k+1].x==4){
   if(j!=14||count!=15||inlets.size()!=6)throw std::invalid_argument("invalid BV122 position");
  }else if(d[k+1].x!=3)continue;
  if(j!=8+int(inlets.size()))throw std::invalid_argument("invalid WH inlet valve order");
  inlets.push_back(k);
 }
 if(!inlets.empty()&&((inlets.size()!=6&&inlets.size()!=7)||count!=8+int(inlets.size())||plant_supplier_gates(d).size()!=6))
  throw std::invalid_argument("incomplete WH inlet valve bank");
 if(!inlets.empty()){
  const size_t first=base+2*count;
  if(first+inlets.size()>d.size())
   throw std::invalid_argument("missing WH inlet disc dimensions");
  for(size_t i=0;i<inlets.size();++i){
   const auto dim=d[first+i];
   if(!(dim.x>0&&dim.x<d[inlets[i]].w&&dim.y>=d[inlets[i]].w))
    throw std::invalid_argument("invalid WH inlet disc or bore");
  }
 }
 return inlets;
}
// Closing an occupied disk waits; never insert a new wall through a particle.
inline bool plant_supplier_closure_clear(Grain gate,const std::vector<Grain>& particles,float radius){
 for(auto p:particles){double radial=std::hypot(p.x-gate.x,p.y-gate.y)-gate.w,axial=std::abs(p.z-gate.z)-.003;
  double distance=std::hypot(std::max(radial,0.),std::max(axial,0.))+std::min(std::max(radial,axial),0.);
  if(distance<radius+.00002)return false;
 }return true;
}
inline void plant_set_supplier_valves(std::vector<Grain>& d,const std::vector<PlantRoute>& routes,double drop,std::uint32_t open_mask,std::uint32_t air_mask){
 auto gates=plant_supplier_gates(d);solve_plant_pressure(d,routes,drop);size_t supplier=0;
 for(size_t i=0;i<gates.size();++i){d[gates[i]+1].y=(open_mask&(std::uint32_t(1)<<i))?1.f:0.f;d[gates[i]+1].z=1.f;}
 for(const auto&r:routes)if(r.phase==0){if(supplier>=gates.size())throw std::invalid_argument("supplier route count mismatch");if(!(air_mask&(std::uint32_t(1)<<supplier))||d[4].x!=0)for(int at:r.cells)d[at+2].x=0;++supplier;}
 if(supplier!=gates.size())throw std::invalid_argument("supplier route count mismatch");validate_plant_data(d);
}

inline int plant_weighing_gate(const std::vector<Grain>& d){
 int result=-1;for(int j=0;j<int(d[5].y);++j){int k=int(d[5].x)+2*j;if(d[k+1].x==1){if(result>=0)throw std::invalid_argument("ambiguous weighing gate");result=k;}}
 if(result<0)throw std::invalid_argument("missing weighing gate");return result;
}
inline int plant_receiver_gate(const std::vector<Grain>& d){
 int result=-1;for(int j=0;j<int(d[5].y);++j){int k=int(d[5].x)+2*j;if(d[k+1].x==2){if(result>=0)throw std::invalid_argument("ambiguous receiver gate");result=k;}}
 if(result<0)throw std::invalid_argument("missing receiver gate");return result;
}
inline void plant_set_receiver_valve(std::vector<Grain>& d,bool open){int k=plant_receiver_gate(d);d[k+1].y=open?1.f:0.f;d[k+1].z=1.f;validate_plant_data(d);}
// Manual topology: atmospheric suppliers -> weighing node -> ideal receiver suction.
// With weighing outlet closed, its dedicated suction holds -drop instead.
// With outlet open, that dedicated suction is isolated (test operating assumption).
inline void plant_set_manual_valves(std::vector<Grain>& d,const std::vector<PlantRoute>& routes,double drop,std::uint32_t suppliers,std::uint32_t supplier_air,bool hopper,bool hopper_air){
 if(!std::isfinite(drop)||drop<0||drop>3000)throw std::invalid_argument("invalid network pressure");
 // Independent section tests. Fixed reservoir boundaries replace removed plant.
 int section=int(d[11].x);
 if(section>=1&&section<=4){
  solve_plant_pressure(d,routes,drop);auto gates=plant_supplier_gates(d);size_t supplier=0;
  for(const auto&r:routes){bool enabled=false;if(r.phase==0){enabled=section==1&&(suppliers&supplier_air&(std::uint32_t(1)<<supplier));++supplier;}else enabled=r.phase==1&&section==2&&hopper&&hopper_air;
   if(!enabled)for(int at:r.cells)d[at+2].x=0;
  }
  for(size_t i=0;i<gates.size();++i){d[gates[i]+1].y=section==1&&(suppliers&(std::uint32_t(1)<<i))?1.f:0.f;d[gates[i]+1].z=1;}
  int gate=plant_weighing_gate(d);d[gate+1].y=section==2&&hopper?1.f:0.f;d[gate+1].z=1;
  d[4].y=1;d[4].z=section==1?float(-drop):0.f;d[4].w=section==2?float(-drop):0.f;validate_plant_data(d);return;
 }

 auto gates=plant_supplier_gates(d);std::vector<const PlantRoute*> inputs;const PlantRoute* output=nullptr;
 for(const auto&r:routes){if(r.phase==0)inputs.push_back(&r);else if(r.phase==1){if(output)throw std::invalid_argument("multiple receiver routes");output=&r;}else if(r.phase==2){for(int at:r.cells){if(at<int(d[0].z)||at+2>=int(d.size())||d[at+2].w!=2)throw std::invalid_argument("invalid discharge route");d[at+2].x=0;}}else throw std::invalid_argument("unsupported network route");}
 if(inputs.size()!=gates.size()||!output)throw std::invalid_argument("network route mismatch");
 auto loss=[&](const PlantRoute&r,double q){double sum=0;for(int at:r.cells){if(at<int(d[0].z)||at+2>=int(d.size())||(at-int(d[0].z))%3||d[at+2].w!=r.phase)throw std::invalid_argument("network cell mismatch");auto a=d[at],b=d[at+1],v=d[at+2];double len=std::hypot(std::hypot(b.x-a.x,b.y-a.y),b.z-a.z);sum+=v.z==1?plant_cell_loss(q,len,2*a.w*b.w/(a.w+b.w),v.y,4*a.w*b.w):plant_cell_loss(q,len,std::min(a.w,b.w),v.y);}return sum;};
 auto flow=[&](const PlantRoute&r,double dp){if(dp<=0)return 0.;double lo=0,hi=1;for(int n=0;n<55;++n){double q=(lo+hi)/2;if(loss(r,q)>dp)hi=q;else lo=q;}return (lo+hi)/2;};
 const auto mask=suppliers&supplier_air;double suction=drop;
 if(hopper&&hopper_air){
  double lo=0,hi=drop;for(int n=0;n<50;++n){double p=(lo+hi)/2,in=0;for(size_t i=0;i<inputs.size();++i)if(mask&(std::uint32_t(1)<<i))in+=flow(*inputs[i],p);double out=flow(*output,drop-p);if(in>out)hi=p;else lo=p;}suction=(lo+hi)/2;
 }
 double total=0;for(size_t i=0;i<inputs.size();++i){double q=(mask&(std::uint32_t(1)<<i))?flow(*inputs[i],suction):0;total+=q;for(int at:inputs[i]->cells)d[at+2].x=float(q);d[gates[i]+1].y=(suppliers&(std::uint32_t(1)<<i))?1.f:0.f;d[gates[i]+1].z=1;}
 for(int at:output->cells)d[at+2].x=hopper&&hopper_air?float(total):0;
 int k=plant_weighing_gate(d);d[k+1].y=hopper?1.f:0.f;d[k+1].z=1;
 d[4].y=1; // Explicit network mode; legacy staged benchmarks retain y=0.
 d[4].z=float(-suction);d[4].w=float(-drop);
 validate_plant_data(d);
}

}
