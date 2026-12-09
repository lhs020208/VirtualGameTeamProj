#include <cstring>
#define CL_TARGET_OPENCL_VERSION 120
#include "powder/granular.hpp"
#ifdef POWDER_WITH_CUDA
#include "powder/plant_cuda.hpp"
#endif
#include "powder/plant.hpp"
#include "powder/plant_empty.hpp"
#include "powder/plant_candidates.hpp"
#include <CL/cl.h>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <map>
#include <algorithm>
#include <stdexcept>
#include <ostream>
#include <iomanip>
#include <sstream>
namespace powder {
namespace {
using Clock=std::chrono::steady_clock;using V=std::array<double,4>;
double elapsed(Clock::time_point t){return std::chrono::duration<double>(Clock::now()-t).count();}
double thread_cpu_seconds(){FILETIME created,exited,kernel,user;if(!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))throw std::runtime_error("thread CPU timer unavailable");ULARGE_INTEGER k,u;k.LowPart=kernel.dwLowDateTime;k.HighPart=kernel.dwHighDateTime;u.LowPart=user.dwLowDateTime;u.HighPart=user.dwHighDateTime;return double(k.QuadPart+u.QuadPart)*1.e-7;}
void require(bool b,const char* s){if(!b)throw std::invalid_argument(s);}
void check(cl_int code,const char* op){if(code)throw std::runtime_error(std::string(op)+" OpenCL error "+std::to_string(code));}
#include "granular_mx301_cpu.inc"
const char* source=R"CLC(
#ifdef PLANT_FAULT_SLOT
inline void particle_fault(__global int* error,int bit){
 atomic_cmpxchg(error+PLANT_FAULT_SLOT,0,(int)get_global_id(0)+1);
 atomic_or(error,bit);
}
#define FROZEN(p) ((p).w==-1.f)
#else
#define particle_fault(error,bit) atomic_or(error,bit)
#define FROZEN(p) (0)
#endif
)CLC"
#include "granular_mx301_cl.inc"

#include "granular_valves_cl.inc"
#include "granular_plant_cl.inc"
#include "granular_mixer_drive_cl.inc"
#include "granular_kernels.inc"
;
#define GPU_API(X) X(clGetPlatformIDs) X(clGetDeviceIDs) X(clGetDeviceInfo) X(clCreateContext) X(clCreateCommandQueue) X(clCreateProgramWithSource) X(clBuildProgram) X(clGetProgramBuildInfo) X(clCreateKernel) X(clCreateBuffer) X(clSetKernelArg) X(clEnqueueWriteBuffer) X(clEnqueueCopyBuffer) X(clEnqueueReadBuffer) X(clEnqueueNDRangeKernel) X(clFinish) X(clFlush) X(clWaitForEvents) X(clGetEventInfo) X(clGetEventProfilingInfo) X(clReleaseEvent) X(clReleaseMemObject) X(clReleaseKernel) X(clReleaseProgram) X(clReleaseCommandQueue) X(clReleaseContext)
struct Api {
 HMODULE module=nullptr;
 #define DECLARE(name) decltype(&::name) name=nullptr;
 GPU_API(DECLARE)
 #undef DECLARE
 Api(bool enabled=true){if(!enabled)return;module=LoadLibraryExW(L"OpenCL.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);if(!module)throw std::runtime_error("system OpenCL runtime unavailable");
 #define LOAD(name) name=reinterpret_cast<decltype(name)>(GetProcAddress(module,#name));if(!name){FreeLibrary(module);module=nullptr;throw std::runtime_error("missing OpenCL entry " #name);}
 GPU_API(LOAD)
 #undef LOAD
 }
 ~Api(){if(module)FreeLibrary(module);}
};
}
void validate_granular_initial(GranularConfig c,const std::vector<Grain>& p){
 if(c.plant)validate_plant_data(c.plant_data);
 require(c.count==p.size()&&c.count>0&&c.count<=1000000,"external initial count mismatch");
 require(c.plant_particle_radii.empty() || (c.plant && c.plant_particle_radii.size()==p.size()),"plant radius count mismatch");
 for(float r:c.plant_particle_radii)require(std::isfinite(r)&&r>=.001f&&r<=c.radius,"invalid plant particle radius");
 const auto radius_at=[&](size_t i){return c.plant_particle_radii.empty()?c.radius:c.plant_particle_radii[i];};
 const float maxr=c.binary_materials?float(std::max(c.materials[0].radius_m,c.materials[1].radius_m)):c.radius;
 if(c.binary_materials)for(auto& m:c.materials)m.validate();
 const float rmax=maxr;require(std::isfinite(rmax)&&(c.plant?rmax>=.001f:rmax>.001f)&&rmax<.03f,"external radius outside GPU range");
 require(c.plant_large_spheres<=p.size() && (!c.plant_large_spheres || c.plant_particle_radii.size()==p.size()),"invalid initial sphere count");
 const size_t bulk_count=p.size()-c.plant_large_spheres;
 const float grid_radius=c.plant_large_spheres&&bulk_count
   ? *std::max_element(c.plant_particle_radii.begin(),c.plant_particle_radii.begin()+bulk_count) : maxr;
 std::map<std::array<int,3>,std::vector<std::size_t>> grid;const double pitch=2*double(grid_radius),tol=1.e-6;
 for(std::size_t i=0;i<p.size();++i){auto a=p[i];float x=a.x,y=a.y,z=a.z;
  const float r=c.binary_materials?float(c.materials[a.w==0?0:1].radius_m):radius_at(i);
  require(std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z)&&(c.plant?(a.w>=0&&a.w<32&&std::floor(a.w)==a.w):(a.w==0||a.w==1)),"invalid external position or group");
  if(c.plant){require(x>=c.plant_data[2].x&&y>=c.plant_data[2].y&&z>=c.plant_data[2].z&&x<=c.plant_data[3].x&&y<=c.plant_data[3].y&&z<=c.plant_data[3].z,"initial plant particle outside bounds");}else if(c.simple_box){require(std::abs(x)<=.8-r+tol&&std::abs(y)<=.5-r+tol&&std::abs(z)<=.5-r+tol,"initial particle outside coupled box");}else if(c.test_mixer){
   for(int j=0;j<133;++j){auto plane=mxplanes[j];require(plane[0]*x+plane[1]*y+plane[2]*z-plane[3]<=-r+tol,"initial particle outside MX301 vessel");}
   for(auto& part:mxparts){double d=-1.e9;for(int j=int(part[0]);j<int(part[0]+part[1]);++j){auto plane=mxplanes[j];d=std::max(d,double(plane[0]*x+plane[1]*y+plane[2]*z-plane[3]));}require(d>=r-tol,"initial particle overlaps MX301 rotor");}
  }else{
   require(std::abs(x)<=.45-r+tol&&std::abs(y)<=.25-r+tol&&z>=r-tol&&z<=.4-r+tol,"initial particle outside reference vessel");
   require(std::hypot(y,z-.21f)>=.025f+r-tol,"initial particle overlaps shaft");
   for(unsigned k=0;k<6;k++){float angle=k*1.04719755f,co=std::cos(angle),si=std::sin(angle);float lx=x-(-.375f+k*.15f),ly=co*y+si*(z-.21f)-.095f,lz=-si*y+co*(z-.21f);float beta=k%2?-.4f:.4f;float tx=std::cos(beta)*lx+std::sin(beta)*ly,ty=-std::sin(beta)*lx+std::cos(beta)*ly;float dx=std::max(0.f,std::abs(tx)-.045f),dy=std::max(0.f,std::abs(ty)-.07f),dz=std::max(0.f,std::abs(lz)-.012f);require(dx*dx+dy*dy+dz*dz>=(r-tol)*(r-tol),"initial particle overlaps paddle");}
  }
  std::array<int,3> key{int(std::floor(x/pitch)),int(std::floor(y/pitch)),int(std::floor(z/pitch))};
  // The two trailing outliers may overlap an earlier sphere or powder several cells away.
  const int span=i<bulk_count?1:int(std::ceil((double(r)+maxr)/pitch));
  for(int dz=-span;dz<=span;dz++)for(int dy=-span;dy<=span;dy++)for(int dx=-span;dx<=span;dx++){auto it=grid.find({key[0]+dx,key[1]+dy,key[2]+dz});if(it==grid.end())continue;for(auto j:it->second){double ax=x-p[j].x,ay=y-p[j].y,az=z-p[j].z;require(ax*ax+ay*ay+az*az>=std::pow(double(r)+(c.binary_materials?c.materials[p[j].w==0?0:1].radius_m:radius_at(j))-tol,2),"initial particles overlap (including between emitters)");}}
  grid[key].push_back(i);
 }
}
struct GranularGPU::Impl {
#ifdef POWDER_WITH_CUDA
 std::unique_ptr<PlantCuda> cuda;
#endif
 std::unique_ptr<EmptyPlantDrive> empty;bool empty_read_pending=false;
 Api api;cl_device_id device=nullptr;cl_context context=nullptr;cl_command_queue queue=nullptr;cl_program program=nullptr;
 std::array<std::array<std::vector<unsigned char>,28>,24> argument_cache;
 cl_event read_event=nullptr;std::vector<Grain> read_buffer;
 static constexpr std::size_t peak_group_size=128;
 std::size_t peak_groups=0;
 std::vector<float> batch_summary;
 size_t fault_slot=0;
 std::vector<unsigned> quarantined;
 std::vector<float> quarantine_species;
 float adaptive_peak2=0,minimum_radius=0;
 PlantWeighingLoad weighing_load;
 double weighing_sample_time=0;
 std::vector<float> weighing_groups;
 std::array<cl_kernel,24> kernels{};std::array<cl_mem,34> buffers{};GranularGasField gas_field;bool cohesive=false;bool gas_ready=false;unsigned gas_steps=0;
 std::array<PlantFeedBrake,6> feed_brakes;
 PlantMixerDriveState mixer_state;std::vector<Grain> mixer_initial;
 size_t valve_offset=0,valve_scratch=0;Grain valve_header{};size_t plant_buffer_bytes=0,plant_extra_bytes=0;std::vector<std::pair<size_t,Grain>> plant_upload_patches;Grain plant_thread_header{},plant_cache_header{};size_t plant_cache_offset=0,plant_cache_particles=0;GranularConfig c;int nx=0,ny=0,nz=0,cells=0;float cell=0,angle=0;double time=0;std::string name;bool poisoned=false;GranularTiming timing;std::vector<std::pair<cl_event,unsigned>> events;
 struct BatchRejected : std::runtime_error {
  int bits;
  BatchRejected(int mask,const std::string& message):std::runtime_error(message),bits(mask){}
 };
#include "granular_local_steps.inc"
 Impl(GranularConfig cfg,const std::vector<Grain>* external=nullptr,const std::vector<Grain>* velocity=nullptr):api(cfg.backend==GranularBackend::OpenCL&&!(cfg.plant&&cfg.count==0)),c(cfg){try{
 require(!c.simplified_plant||(c.plant&&c.backend==GranularBackend::OpenCL),"simplified contacts require an OpenCL plant");
 c.mixer_stops.validate();require(!c.mixer_stops.enabled||(c.plant&&c.plant_powered_mixer&&c.backend==GranularBackend::OpenCL),"fixed mixer obstacles require powered OpenCL plant");
 weighing_load.supported=c.plant&&c.backend==GranularBackend::OpenCL&&!c.profile_split&&
     c.plant_data.size()>=16&&c.plant_data[10].x==2&&c.plant_data[11].w==1;
 if(c.plant&&c.count==0){weighing_load.valid=weighing_load.supported;require(external&&velocity&&external->empty()&&velocity->empty(),"empty equipment requires explicit empty state");validate_plant_data(c.plant_data);empty=std::make_unique<EmptyPlantDrive>(c);name="CPU equipment only (no particles / no GPU allocation)";mixer_state=empty->mixer;return;}
 require(!c.plant_powered_mixer||(c.plant&&c.backend==GranularBackend::OpenCL),"powered mixer requires OpenCL plant");
 require(!c.plant_powered_valves||(c.plant&&c.backend==GranularBackend::OpenCL),"powered valves require OpenCL plant");
 if(c.backend!=GranularBackend::OpenCL){
#ifdef POWDER_WITH_CUDA
 require(external&&velocity,"CUDA requires explicit plant state");cuda=std::make_unique<PlantCuda>(c,*external,*velocity);return;
#else
 throw std::runtime_error("CUDA backend was not built");
#endif
 }
 require(!c.plant||(external&&!c.binary_materials&&!c.rotation&&!c.candidates&&!c.coupled_air&&!c.air.enabled&&!c.boundary_candidates&&c.plant_data.size()>=16&&c.plant_data.size()<4000000),"unsupported plant configuration");
 require(c.plant_wall_mode<=6,"invalid plant wall mode");
 if(c.plant)validate_plant_data(c.plant_data);
 require(!c.coupled_air||(c.binary_materials&&!c.air.enabled),"coupled gas requires binary materials and excludes prescribed air");if(c.coupled_air){GranularAir contract;contract.enabled=true;for(const auto& m:c.materials)contract.validate_material(m);}
 require(!c.simple_box||c.test_mixer,"simple box uses the extended test coordinate domain");
 for(float gamma:{c.cohesion_gamma_j_m2,c.wall_adhesion_gamma_j_m2})require(std::isfinite(gamma)&&gamma>=0&&gamma<=10,"cohesion gamma must be 0..10 J/m2");cohesive=c.cohesion_gamma_j_m2>0||c.wall_adhesion_gamma_j_m2>0;require(!cohesive||!c.profile_split,"cohesive path does not support split-boundary diagnostics");require(!cohesive||(c.binary_materials&&c.simple_box),"GPU contact attraction currently requires binary simple box");
 c.air.validate();require(!c.air.enabled||c.binary_materials,"prescribed air requires binary materials with explicit density");
 if(c.air.enabled)for(const auto& m:c.materials)c.air.validate_material(m);
 require(c.diagnostic_local_size==64||c.diagnostic_local_size==128||c.diagnostic_local_size==256,"diagnostic workgroup must be 64, 128 or 256");
 require(!c.rotation||c.binary_materials,"rotation requires binary materials");require(std::isfinite(c.rolling_friction)&&c.rolling_friction>=0&&c.rolling_friction<=1,"invalid rolling friction");
 require(!c.boundary_candidates||c.test_mixer,"boundary candidates currently require MX301 test geometry");
 require(!c.candidate_reuse||c.candidates,"reuse requires candidates");
 require(!c.candidate_audit||(c.candidates&&c.count<=4096),"all-pairs audit requires candidates and <=4096 particles");
 require(std::isfinite(c.candidate_skin_ratio)&&c.candidate_skin_ratio>=.01f&&c.candidate_skin_ratio<=2.f,"skin ratio must be .01..2");
 require(c.candidate_capacity>=1&&c.candidate_capacity<=256,"candidate capacity must be 1..256");
 require(!c.profile_split||c.profile,"split diagnostic requires profiling");
 require(c.count>=1&&c.count<=1000000&&c.iterations>=2&&c.iterations<=32,"granular count/iterations outside contract");
 if(c.binary_materials){for(auto& m:c.materials)m.validate();require(std::isfinite(c.cross_friction)&&c.cross_friction>=0&&c.cross_friction<=1,"invalid cross friction");c.radius=float(std::max(c.materials[0].radius_m,c.materials[1].radius_m));}
 if(c.radius==0)c.radius=static_cast<float>(std::cbrt(.054/(c.count*4.188790204786391)));
 require(std::isfinite(c.radius)&&(c.plant?c.radius>=.001f:c.radius>.001f)&&c.radius<.03f&&std::isfinite(c.dt)&&c.dt>0&&c.dt<=.001f&&std::isfinite(c.friction)&&c.friction>=0&&c.friction<=1,"invalid granular configuration");
 minimum_radius=c.plant_particle_radii.empty()?c.radius:*std::min_element(c.plant_particle_radii.begin(),c.plant_particle_radii.end());
 cl_uint count=0;check(api.clGetPlatformIDs(0,nullptr,&count),"platform count");std::vector<cl_platform_id> platforms(count);check(api.clGetPlatformIDs(count,platforms.data(),nullptr),"platforms");
 for(auto platform:platforms){cl_uint n=0;if(api.clGetDeviceIDs(platform,CL_DEVICE_TYPE_GPU,0,nullptr,&n)||!n)continue;std::vector<cl_device_id> ids(n);check(api.clGetDeviceIDs(platform,CL_DEVICE_TYPE_GPU,n,ids.data(),nullptr),"devices");device=ids[0];break;}require(device!=nullptr,"no OpenCL GPU");
 char text[256]{};check(api.clGetDeviceInfo(device,CL_DEVICE_NAME,sizeof(text),text,nullptr),"device name");name=text;
 cl_int err=0;context=api.clCreateContext(nullptr,1,&device,nullptr,nullptr,&err);check(err,"context");queue=api.clCreateCommandQueue(context,device,c.profile?CL_QUEUE_PROFILING_ENABLE:0,&err);check(err,"queue");
 program=api.clCreateProgramWithSource(context,1,&source,nullptr,&err);check(err,"program");std::string options=std::string("-cl-std=CL1.2 -DGRANULAR_BOUNDS_FAST=")+(c.fast_bounds?"1":"0")+" -DGRANULAR_MX301="+(c.test_mixer?"1":"0")+" -DGRANULAR_PROFILE_SPLIT="+(c.profile_split?"1":"0")+" -DGRANULAR_CANDIDATES="+(c.candidates?"1":"0")+" -DGRANULAR_REUSE="+(c.candidate_reuse?"1":"0")+" -DGRANULAR_BOUNDARY_CANDIDATES="+(c.boundary_candidates?"1":"0")+" -DGRANULAR_KERNEL_OPTIMIZE="+(c.kernel_optimize?"1":"0");std::ostringstream defines;defines<<std::scientific<<std::setprecision(9);
 float grid_radius=c.radius;
 if(c.plant_large_spheres){
  require(c.plant&&c.simplified_plant&&!c.candidates&&!c.rotation&&!cohesive&&c.plant_large_spheres<=c.count&&c.plant_particle_radii.size()==c.count,"invalid large sphere grid");
  const unsigned first=c.count-c.plant_large_spheres;
  if(first)grid_radius=*std::max_element(c.plant_particle_radii.begin(),c.plant_particle_radii.begin()+first);
  defines<<" -DPLANT_SPHERE_FIRST="<<first<<" -DPLANT_SPHERE_END="<<c.count;
 }
 defines<<" -DGRANULAR_COHESION="<<(cohesive?1:0)<<" -DCOHESION_GAMMA="<<c.cohesion_gamma_j_m2<<"f -DWALL_GAMMA="<<c.wall_adhesion_gamma_j_m2<<"f";
 defines<<" -DPLANT_WEIGHING="<<int(weighing_load.supported);
 defines<<" -DPLANT_POWERED_MIXER="<<(c.plant_powered_mixer?1:0);
 defines<<" -DPLANT_POWERED_VALVES="<<(c.plant_powered_valves?1:0);
 defines<<" -DGRANULAR_PLANT="<<(c.plant?1:0);
 defines<<" -DGRANULAR_SIMPLE_BOX="<<(c.simple_box?1:0);
 defines<<" -DGRANULAR_COUPLED_AIR="<<(c.coupled_air?1:0);
 defines<<" -DGRANULAR_AIR="<<(c.air.enabled?1:0);
 if(c.air.enabled){defines<<" -DAIR_RHO="<<float(c.air.density_kg_m3)<<"f -DAIR_MU="<<float(c.air.viscosity_pa_s)<<"f";
  for(int k=0;k<3;++k)defines<<" -DAIR_U"<<k<<"="<<float(c.air.velocity_m_s[k])<<"f";
 }
 if(c.air.enabled||c.coupled_air)for(int g=0;g<2;++g)defines<<" -DAIR_SOLID_RHO"<<g<<"="<<float(c.materials[g].density_kg_m3)<<"f";
 defines<<" -DGRANULAR_ROTATION="<<(c.rotation?1:0)<<" -DMAT_ROLL="<<c.rolling_friction<<"f";
 const bool reuse_wall_normal=c.simplified_plant && c.plant_powered_mixer && !c.profile_split;
 require(c.plant_local_step_level<=2,"invalid plant local step level");
 local_enabled=reuse_wall_normal&&c.plant_powered_valves&&c.plant_local_step_level>0&&c.plant_data[10].x==2;
 const bool sparse_valves=c.simplified_plant&&c.plant_powered_valves&&c.plant_sparse_valves;
 if(sparse_valves)defines<<" -DPLANT_SPARSE_VALVES=1";
 // Size the packed grid to the charge. Eight parity classes stay distinct;
 // distant cells that hash to the same bucket use its full overflow chain.
 constexpr int max_plant_cells=262144;
 int plant_cells=max_plant_cells;
 if(local_enabled){
  plant_cells=64;
  while(plant_cells<max_plant_cells && unsigned(plant_cells)<c.count)plant_cells*=2;
  defines<<" -DPLANT_LOCAL_STEPS=1 -DPLANT_HASH_TILES="<<(plant_cells/8);
 }
 if(reuse_wall_normal)defines<<" -DPLANT_FINAL_WALL=1";
 if(c.simplified_plant)defines<<" -DPLANT_IMPLICIT_CONTACT=1";
 defines<<" -DPLANT_WALL_MODE="<<c.plant_wall_mode;
 defines<<" -DPLANT_BOUNDARY_AUDIT="<<(c.plant_boundary_audit?1:0);
 defines<<" -DPLANT_TRIANGLE_FAST="<<(c.plant_triangle_fast?1:0)<<" -DPLANT_THREADED="<<(c.plant_threaded?1:0);
 defines<<" -DGRANULAR_BINARY="<<(c.binary_materials?1:0);
 for(int g=0;g<2;++g){const auto& m=c.materials[g];defines<<" -DMAT_R"<<g<<"="<<float(m.radius_m)<<"f -DMAT_M"<<g<<"="<<float(m.mass_kg())<<"f -DMAT_MU"<<g<<"="<<float(m.particle_friction)<<"f -DMAT_W"<<g<<"="<<float(m.wall_friction)<<"f";}
 defines<<" -DMAT_CROSS="<<c.cross_friction<<"f";if(c.plant_recover_particles){
  require(c.plant&&!c.profile_split,"particle recovery requires an integrated plant solver");
  fault_slot=c.simplified_plant?1+(c.count+127)/128+(c.plant_powered_mixer?28:0):1;
  defines<<" -DPLANT_FAULT_SLOT="<<fault_slot;
 }
 options+=defines.str();
 err=api.clBuildProgram(program,1,&device,options.c_str(),nullptr,nullptr);if(err){std::size_t size=0;api.clGetProgramBuildInfo(program,device,CL_PROGRAM_BUILD_LOG,0,nullptr,&size);std::string log(size,' ');api.clGetProgramBuildInfo(program,device,CL_PROGRAM_BUILD_LOG,size,log.data(),nullptr);throw std::runtime_error(log);}
 const char* names[]={"cleargrid","grid","predict","solve","velocity","project_boundary","probe_boundary"};for(unsigned k=0;k<(c.profile_split?7u:5u);k++){kernels[k]=api.clCreateKernel(program,names[k],&err);check(err,"kernel");}
 if(c.candidates){kernels[8]=api.clCreateKernel(program,"build_candidates",&err);check(err,"candidate kernel");}
 if(c.candidate_reuse){kernels[9]=api.clCreateKernel(program,"reuse_begin",&err);check(err,"reuse begin kernel");kernels[10]=api.clCreateKernel(program,"reuse_check",&err);check(err,"reuse check kernel");}
 if(c.candidate_audit){kernels[11]=api.clCreateKernel(program,"audit_candidates",&err);check(err,"candidate audit kernel");}
 cell=(c.simplified_plant?4.01f:2.f)*grid_radius+(c.candidate_reuse?c.radius*c.candidate_skin_ratio:0);nx=static_cast<int>(std::ceil((c.test_mixer?1.6:(c.fast_bounds?.92:1.2))/cell));ny=static_cast<int>(std::ceil((c.test_mixer?1.0:(c.fast_bounds?.52:.8))/cell));nz=static_cast<int>(std::ceil((c.test_mixer?1.0:(c.fast_bounds?1.02:1.2))/cell));cells=nx*ny*nz;if(c.plant){nx=ny=nz=1;cells=plant_cells;}
 if(c.simplified_plant){
  peak_groups=(c.count+peak_group_size-1)/peak_group_size;
  batch_summary.resize(1+peak_groups+(c.plant_powered_mixer?28:0));
 }
 for(unsigned i=0;i<(c.profile_split?10u:8u);i++){
  std::size_t bytes=(i<4 || i>=7)?c.count*sizeof(Grain):i==4?cells*sizeof(int):i==5?c.count*sizeof(int):sizeof(int);
  if(i==6 && c.simplified_plant)bytes=batch_summary.size()*sizeof(float);
  if(i==6&&fault_slot)bytes=(fault_slot+1)*sizeof(int);
  buffers[i]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,bytes,nullptr,&err);check(err,"buffer");
 }
 if(c.simplified_plant||fault_slot){
  const size_t records=2*size_t(c.count)+(c.plant_powered_valves?6*size_t(c.plant_data[5].y):0)
                      +(c.plant_powered_mixer?7:0)+(weighing_load.supported?size_t(c.count):0);
  buffers[33]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,records*sizeof(Grain),nullptr,&err);
  check(err,"adaptive window checkpoint");local_bytes+=records*sizeof(Grain);
 }
 if(c.simplified_plant){
  kernels[21]=api.clCreateKernel(program,"peak_speed_squared",&err);check(err,"peak speed kernel");
  const cl_uint n=c.count;
  check(api.clSetKernelArg(kernels[21],0,sizeof(cl_mem),&buffers[2]),"peak velocity input");
  check(api.clSetKernelArg(kernels[21],1,sizeof(n),&n),"peak particle count");
  check(api.clSetKernelArg(kernels[21],2,sizeof(cl_mem),&buffers[6]),"peak speed and guard output");
 }
 if(local_enabled){
  kernels[23]=api.clCreateKernel(program,"local_particle_sweep",&err);check(err,"local particle sweep");
  std::vector<int> bucket_storage(size_t(cells)*9,-1);
  buffers[32]=api.clCreateBuffer(context,CL_MEM_READ_WRITE|CL_MEM_COPY_HOST_PTR,bucket_storage.size()*sizeof(int),bucket_storage.data(),&err);
  check(err,"packed particle buckets");
  arg(2,24,buffers[4]);arg(2,25,buffers[5]);arg(2,26,buffers[32]);arg(2,27,cell);
  arg(1,11,buffers[32]);arg(3,weighing_load.supported?22:21,buffers[32]);
  buffers[30]=api.clCreateBuffer(context,CL_MEM_READ_ONLY,c.count*sizeof(Grain),nullptr,&err);check(err,"local window schedule");
  local_bytes+=bucket_storage.size()*sizeof(int)+size_t(c.count)*sizeof(Grain);
 }
 if(weighing_load.supported){
  weighing_groups.resize((c.count+127)/128);
  buffers[28]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,size_t(c.count)*sizeof(Grain),nullptr,&err);check(err,"weighing impulses");
  buffers[29]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,weighing_groups.size()*sizeof(float),nullptr,&err);check(err,"weighing reduction");
  kernels[22]=api.clCreateKernel(program,"read_weighing_impulses",&err);check(err,"weighing reduction kernel");
  arg(3,reuse_wall_normal?18:16,buffers[28]);arg(4,reuse_wall_normal?14:13,buffers[28]);
  const int grain_count=int(c.count);
  check(api.clSetKernelArg(kernels[22],0,sizeof(cl_mem),&buffers[28]),"weighing grains");
  check(api.clSetKernelArg(kernels[22],1,sizeof(cl_mem),&buffers[29]),"weighing groups");
  check(api.clSetKernelArg(kernels[22],2,sizeof(grain_count),&grain_count),"weighing count");
 }
 if(reuse_wall_normal){
  buffers[8]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,c.count*sizeof(Grain),nullptr,&err);
  check(err,"plant wall normals");arg(3,16,buffers[8]);arg(4,13,buffers[8]);
 }
 if(c.candidates){for(unsigned i=10;i<13;++i){std::size_t bytes=i==10?std::size_t(c.count)*c.candidate_capacity*sizeof(int):i==11?std::size_t(c.count)*sizeof(int):2*sizeof(cl_uint);buffers[i]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,bytes,nullptr,&err);check(err,"candidate buffer allocation");}}
 if(c.candidate_reuse){buffers[13]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,c.count*sizeof(Grain),nullptr,&err);check(err,"reference positions");buffers[14]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,6*sizeof(cl_uint),nullptr,&err);check(err,"reuse control");arg(0,2,buffers[14]);arg(1,9,buffers[14]);}
 if(c.boundary_candidates){kernels[12]=api.clCreateKernel(program,"init_boundary_groups",&err);check(err,"boundary group kernel");buffers[15]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,44*sizeof(Grain),nullptr,&err);check(err,"boundary group buffer");arg(12,0,buffers[15]);run(12,22);}
 if(c.plant){auto upload=c.plant_threaded?plant_threaded_upload(c.plant_data):c.plant_data;plant_thread_header=upload[8];
 if(c.plant_wall_mode>=4){auto originalSize=upload.size();plant_candidate_upload(upload,c.plant_wall_mode);plant_extra_bytes=(upload.size()-originalSize)*sizeof(Grain);for(size_t i=0;i<c.plant_data.size();++i)if(std::memcmp(&upload[i],&c.plant_data[i],sizeof(Grain))!=0)plant_upload_patches.push_back({i,upload[i]});}

 if(c.plant_powered_valves){
  float mass=4.188790204786391f*c.radius*c.radius*c.radius*c.plant_data[1].w;
  c.small_valve.validate(c.dt,mass,c.simplified_plant);c.large_valve.validate(c.dt,mass,c.simplified_plant);
  valve_offset=upload.size();int valveCount=int(upload[5].y);upload[5].z=float(valve_offset);
  const auto inlets=plant_process_inlets(c.plant_data);
  for(int j=0;j<valveCount;++j){const auto& v=c.valve_drive_at(int(upload[5].x)+2*j);v.validate(c.dt,mass,c.simplified_plant);
   upload.push_back({v.torque_nm,v.electrical_w,1.57079632679f/v.travel_seconds,v.inertia_kg_m2});
   const float locked_angle=c.plant_data[int(upload[5].x)+2*j+1].x==4.f?1.57079632679f:0.f;
   upload.push_back({locked_angle,0,locked_angle,v.supply_fraction});upload.push_back({0,0,0,0});upload.push_back({0,0,v.trip_seconds,0});
   upload.push_back({v.voltage,v.stiffness_n_m,v.damping_ratio,v.holding_nm});const bool inlet=!inlets.empty()&&j>=valveCount-int(inlets.size());
   const float half=inlet?c.plant_data[int(upload[5].x)+2*valveCount+j-(valveCount-int(inlets.size()))].x:plant_valve_disc_half_thickness_m;
   upload.push_back({v.external_torque_nm,half,0,0});
  }
  valve_scratch=upload.size();upload[5].w=float(valve_scratch);valve_header=upload[5];upload.resize(upload.size()+size_t(c.count)*(valveCount+1+(c.plant_large_spheres?1:0)));
  kernels[17]=api.clCreateKernel(program,"valve_contacts",&err);check(err,"valve contacts kernel");
  kernels[18]=api.clCreateKernel(program,"valve_drive",&err);check(err,"valve drive kernel");
  if(sparse_valves){
   std::vector<cl_uint> masks(size_t(valveCount)*((c.count+31)/32));
   buffers[31]=api.clCreateBuffer(context,CL_MEM_READ_WRITE|CL_MEM_COPY_HOST_PTR,masks.size()*sizeof(cl_uint),masks.data(),&err);check(err,"valve contact masks");local_bytes+=masks.size()*sizeof(cl_uint);
   arg(17,local_enabled?10:8,buffers[31]);arg(18,local_enabled?5:4,buffers[31]);
   if(c.plant_large_spheres){
    const unsigned velocity_mask_arg=13u+unsigned(reuse_wall_normal)+unsigned(weighing_load.supported)+(local_enabled?2u:0u);
    arg(4,velocity_mask_arg,buffers[31]);
   }
  }
 }
 if(c.plant_wall_mode>=2&&upload[10].x==2&&upload[13].z>0){plant_cache_offset=upload.size();plant_cache_particles=std::min(size_t(c.count),size_t(65536));upload[10].z=float(plant_cache_offset);upload[10].w=float(plant_cache_particles);upload.resize(upload.size()+plant_cache_particles*139);}
 plant_buffer_bytes=upload.size()*sizeof(Grain);require(upload.size()<16777216,"plant GPU indices exceed exact float range");plant_cache_header=upload[10];buffers[15]=api.clCreateBuffer(context,(plant_cache_offset||c.plant_powered_valves)?CL_MEM_READ_WRITE:CL_MEM_READ_ONLY,upload.size()*sizeof(Grain),nullptr,&err);check(err,"plant buffer");check(api.clEnqueueWriteBuffer(queue,buffers[15],CL_TRUE,0,upload.size()*sizeof(Grain),upload.data(),0,nullptr,nullptr),"plant geometry upload");}
 if(c.plant_powered_mixer){
  const auto& m=c.mixer_drive;m.validate(c.dt,4.188790204786391f*c.radius*c.radius*c.radius*c.plant_data[1].w,c.simplified_plant);
  mixer_initial={{m.input_w,m.torque_nm,m.efficiency,m.inertia_kg_m2},{0,0,0,m.supply_fraction},{0,0,0,0},{0,0,m.trip_seconds,m.brake_nm},{m.stiffness_n_m,m.damping_ratio,m.bearing_nm_s,1.57079632679f/m.ramp_seconds},{m.test_resisting_nm,0,0,0},{0,0,0,0}};
  auto upload=mixer_initial;upload.resize(7+2*size_t(c.count));buffers[27]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,upload.size()*sizeof(Grain),nullptr,&err);check(err,"mixer state buffer");
  check(api.clEnqueueWriteBuffer(queue,buffers[27],CL_TRUE,0,upload.size()*sizeof(Grain),upload.data(),0,nullptr,nullptr),"mixer state upload");
  if(c.simplified_plant)check(api.clSetKernelArg(kernels[21],3,sizeof(cl_mem),&buffers[27]),"peak kernel mixer telemetry");
  kernels[19]=api.clCreateKernel(program,"mixer_contacts",&err);check(err,"mixer contacts kernel");kernels[20]=api.clCreateKernel(program,"mixer_drive",&err);check(err,"mixer drive kernel");
  int stops=c.mixer_stops.enabled?1:0;arg(20,5,stops);arg(20,6,c.mixer_stops.lower_rad);arg(20,7,c.mixer_stops.upper_rad);
 }
 arg(3,c.candidates?17:14,buffers[15]);arg(3,c.candidates?18:15,buffers[6]);arg(4,c.profile_split?14:12,buffers[15]);if(c.profile_split){arg(5,5,buffers[15]);arg(6,7,buffers[15]);}
 if(cohesive){kernels[16]=api.clCreateKernel(program,"adhesive_loads",&err);check(err,"adhesive kernel");buffers[25]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,c.count*sizeof(Grain),nullptr,&err);check(err,"adhesive acceleration");buffers[26]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,c.count*sizeof(Grain),nullptr,&err);check(err,"contact correction impulse");}
 if(c.coupled_air){kernels[14]=api.clCreateKernel(program,"clear_gas",&err);check(err,"clear gas kernel");kernels[15]=api.clCreateKernel(program,"reduce_gas",&err);check(err,"reduce gas kernel");buffers[22]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,2*c.count*sizeof(Grain),nullptr,&err);check(err,"gas particle impulse");buffers[24]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,c.count*sizeof(int),nullptr,&err);check(err,"gas particle links");}
 if(c.rotation){for(unsigned b=16;b<19;++b){buffers[b]=api.clCreateBuffer(context,CL_MEM_READ_WRITE,c.count*sizeof(Grain),nullptr,&err);check(err,"angular buffer");}}
 if(external){validate_granular_initial(c,*external);require(velocity!=nullptr,"missing external velocities");set(*external,*velocity);return;}
 std::vector<Grain> initial;initial.reserve(c.count);float pitch=2.04f*c.radius;
 if(!c.test_mixer)for(float z=c.radius;z<.4f-c.radius&&initial.size()<c.count;z+=pitch)for(float y=-.25f+c.radius;y<.25f-c.radius&&initial.size()<c.count;y+=pitch)for(float x=-.45f+c.radius;x<.45f-c.radius&&initial.size()<c.count;x+=pitch){
  bool hit=std::hypot(y,z-.21f)<.025f+c.radius;
  for(unsigned k=0;k<6;k++){float a=k*1.04719755f,co=std::cos(a),si=std::sin(a);float lx=x-(-.375f+k*.15f),ly=co*y+si*(z-.21f)-.095f,lz=-si*y+co*(z-.21f);float beta=k%2?-.4f:.4f;float tx=std::cos(beta)*lx+std::sin(beta)*ly,ty=-std::sin(beta)*lx+std::cos(beta)*ly;float dx=std::max(0.f,std::abs(tx)-.045f),dy=std::max(0.f,std::abs(ty)-.07f),dz=std::max(0.f,std::abs(lz)-.012f);hit=hit||dx*dx+dy*dy+dz*dz<c.radius*c.radius;}
  if(!hit)initial.push_back({x,y,z,x<0?0.f:1.f});
 }
 if(c.test_mixer){for(float z=-.325f+c.radius;z<.325f-c.radius&&initial.size()<c.count;z+=pitch)for(float y=-.45f+c.radius;y<.45f-c.radius&&initial.size()<c.count;y+=pitch)for(float x=-.75f+c.radius;x<.75f-c.radius&&initial.size()<c.count;x+=pitch){
  bool hit=false;for(int j=0;j<133;j++){auto a=mxplanes[j];if(a[0]*x+a[1]*y+a[2]*z-a[3]>-c.radius){hit=true;break;}}
  if(!hit)for(auto& part:mxparts){float distance=-1.e9f;for(int j=int(part[0]);j<int(part[0]+part[1]);j++){auto a=mxplanes[j];distance=std::max(distance,a[0]*x+a[1]*y+a[2]*z-a[3]);}if(distance<c.radius){hit=true;break;}}
  if(!hit)initial.push_back({x,y,z,x<0?0.f:1.f});
 }}
 require(initial.size()==c.count,"initial charge does not fit vessel");
 // MX301 charge is generated bottom-to-top: red lower half, blue upper half.
 // Keep positions and equal material counts; only the interface layer may share both groups.
 if(c.test_mixer)for(std::size_t i=0;i<initial.size();++i)initial[i].w=i<initial.size()/2?0.f:1.f;
 std::vector<Grain> v(c.count);set(initial,v);
 }catch(...){release();throw;}}
 void drain_read(){if(read_event){api.clWaitForEvents(1,&read_event);api.clReleaseEvent(read_event);read_event=nullptr;}}
 void release(){drain_read();for(auto e:events)if(e.first)api.clReleaseEvent(e.first);events.clear();for(auto k:kernels)if(k)api.clReleaseKernel(k);for(auto b:buffers)if(b)api.clReleaseMemObject(b);if(program)api.clReleaseProgram(program);if(queue)api.clReleaseCommandQueue(queue);if(context)api.clReleaseContext(context);}
 ~Impl(){release();}
 template<class T>void arg(unsigned k,unsigned i,const T& v){
 auto& cached=argument_cache.at(k).at(i);
 if(c.kernel_optimize&&cached.size()==sizeof(v)&&std::memcmp(cached.data(),&v,sizeof(v))==0){++timing.argument_cache_hits;return;}
 check(api.clSetKernelArg(kernels[k],i,sizeof(v),&v),"arg");++timing.argument_calls;
 if(c.kernel_optimize){cached.resize(sizeof(v));std::memcpy(cached.data(),&v,sizeof(v));}
 }
 void run(unsigned k,std::size_t n,std::size_t first=0){if(!n)return;std::size_t local=(k==18||k==20)?128:c.diagnostic_local_size,global=(n+local-1)/local*local;cl_event event=nullptr;check(api.clEnqueueNDRangeKernel(queue,kernels[k],1,first?&first:nullptr,&global,&local,0,nullptr,c.profile?&event:nullptr),"dispatch");if(event)events.push_back({event,k==23?3u:k});}
 int read_batch_guard(){
  int error=0;
  if(!c.simplified_plant){
   check(api.clEnqueueReadBuffer(queue,buffers[6],CL_TRUE,0,sizeof(error),&error,0,nullptr,nullptr),"guard");
   return error;
  }
  const std::size_t global=peak_groups*peak_group_size;
  check(api.clEnqueueNDRangeKernel(queue,kernels[21],1,nullptr,&global,&peak_group_size,0,nullptr,nullptr),"peak speed dispatch");
  check(api.clEnqueueReadBuffer(queue,buffers[6],CL_TRUE,0,batch_summary.size()*sizeof(float),batch_summary.data(),0,nullptr,nullptr),"batch guard and telemetry");
  static_assert(sizeof(error)==sizeof(float) && sizeof(Grain)==4*sizeof(float),"unexpected OpenCL word layout");
  std::memcpy(&error,batch_summary.data(),sizeof(error));
  adaptive_peak2=*std::max_element(batch_summary.begin()+1,batch_summary.begin()+1+peak_groups);
  return error;
 }
 void clear_plant_cache(){if(plant_cache_offset){std::vector<Grain> zero(plant_cache_particles*139);check(api.clEnqueueWriteBuffer(queue,buffers[15],CL_TRUE,plant_cache_offset*sizeof(Grain),zero.size()*sizeof(Grain),zero.data(),0,nullptr,nullptr),"reset plant wall cache");}}
 std::vector<float> species;
 void restore_species(std::vector<Grain>& positions)const{
  for(size_t i=0;i<species.size();++i)positions[i].w=species[i];
  if(species.empty())for(size_t j=0;j<quarantined.size();++j)positions[quarantined[j]].w=quarantine_species[j];
 }
 void set(const std::vector<Grain>& state,const std::vector<Grain>& vel){
 if(empty){require(state.empty()&&vel.empty(),"empty equipment cannot accept particles without reinitialization");empty->reset();mixer_state=empty->mixer;time=angle=0;poisoned=false;return;}
#ifdef POWDER_WITH_CUDA
 if(cuda){cuda->set(state,vel);return;}
#endif
require(state.size()==c.count&&vel.size()==c.count,"state count mismatch");for(unsigned i=0;i<c.count;i++)for(float v:{state[i].x,state[i].y,state[i].z,state[i].w,vel[i].x,vel[i].y,vel[i].z})require(std::isfinite(v),"nonfinite input state");
 for(const auto& a:state)require(c.plant?(a.w>=0&&a.w<32&&std::floor(a.w)==a.w):(a.w==0||a.w==1),"invalid group ID");
 quarantined.clear();quarantine_species.clear();
 std::vector<Grain> device_state;
 if(!c.plant_particle_radii.empty()){
  device_state=state;species.resize(state.size());
  for(size_t i=0;i<state.size();++i){species[i]=state[i].w;device_state[i].w=-c.plant_particle_radii[i];}
 }
 // An explicit state reset supplies host velocities before the first GPU batch.
 if(c.simplified_plant){
  adaptive_peak2=0;
  for(const auto& v:vel)adaptive_peak2=std::max(adaptive_peak2,(v.x*v.x+v.y*v.y)+v.z*v.z);
 }
 if(c.plant_powered_mixer){check(api.clEnqueueWriteBuffer(queue,buffers[27],CL_TRUE,0,mixer_initial.size()*sizeof(Grain),mixer_initial.data(),0,nullptr,nullptr),"reset mixer drive");mixer_state={};mixer_state.supported=true;mixer_state.power_fraction=c.mixer_drive.supply_fraction;}
 if(weighing_load.supported){
  std::vector<Grain> zeros(c.count);
  check(api.clEnqueueWriteBuffer(queue,buffers[28],CL_TRUE,0,zeros.size()*sizeof(Grain),zeros.data(),0,nullptr,nullptr),"reset weighing impulses");
  weighing_load={true,false,0,0};weighing_sample_time=0;
 }
 gas_ready=false;gas_steps=0;for(auto& brake:feed_brakes)brake.enabled=false;drain_read();clear_plant_cache();check(api.clEnqueueWriteBuffer(queue,buffers[0],CL_TRUE,0,state.size()*sizeof(Grain),device_state.empty()?state.data():device_state.data(),0,nullptr,nullptr),"state write");check(api.clEnqueueWriteBuffer(queue,buffers[2],CL_TRUE,0,vel.size()*sizeof(Grain),vel.data(),0,nullptr,nullptr),"velocity write");time=0;angle=0;poisoned=false;for(auto e:events)if(e.first)api.clReleaseEvent(e.first);events.clear();timing={};timing.profiling_enabled=c.profile;timing.split_boundaries=c.profile_split;timing.candidates_enabled=c.candidates;timing.candidate_capacity=c.candidates?c.candidate_capacity:0;timing.boundary_candidates_enabled=c.boundary_candidates;timing.kernel_optimize_enabled=c.kernel_optimize;timing.candidate_reuse_enabled=c.candidate_reuse;timing.candidate_audit_enabled=c.candidate_audit;timing.candidate_skin_m=c.candidate_reuse?c.radius*c.candidate_skin_ratio:0;
 if(c.rotation){std::vector<Grain> zeros(c.count);for(unsigned b=16;b<19;++b)check(api.clEnqueueWriteBuffer(queue,buffers[b],CL_TRUE,0,zeros.size()*sizeof(Grain),zeros.data(),0,nullptr,nullptr),"reset angular state");}
 if(c.candidate_reuse){cl_uint control[6]{};check(api.clEnqueueWriteBuffer(queue,buffers[14],CL_TRUE,0,sizeof(control),control,0,nullptr,nullptr),"reset reuse state");}}
 void collect(){auto begin=Clock::now();cl_ulong first=0,last=0;for(auto& e:events){cl_ulong start=0,end=0;check(api.clGetEventProfilingInfo(e.first,CL_PROFILING_COMMAND_START,sizeof(start),&start,nullptr),"profile start");check(api.clGetEventProfilingInfo(e.first,CL_PROFILING_COMMAND_END,sizeof(end),&end,nullptr),"profile end");require(end>=start,"invalid GPU timestamps");if(!first)first=start;if(last&&start>last)timing.gpu_intercommand_gap+=(start-last)*1.e-9;last=end;timing.gpu_seconds[e.second]+=(end-start)*1.e-9;++timing.calls[e.second];api.clReleaseEvent(e.first);e.first=nullptr;}events.clear();if(first)timing.gpu_batch_span+=(last-first)*1.e-9;if(c.profile)timing.profile_collect_wall+=elapsed(begin);}
 void build_candidates(){int n=static_cast<int>(c.count),capacity=static_cast<int>(c.candidate_capacity);
  arg(8,0,buffers[0]);arg(8,1,buffers[4]);arg(8,2,buffers[5]);arg(8,3,n);arg(8,4,c.radius);arg(8,5,cell);arg(8,6,nx);arg(8,7,ny);arg(8,8,nz);arg(8,9,buffers[10]);arg(8,10,buffers[11]);arg(8,11,capacity);arg(8,12,buffers[12]);if(c.candidate_reuse){float skin=c.radius*c.candidate_skin_ratio;arg(8,13,buffers[13]);arg(8,14,buffers[14]);arg(8,15,skin);}run(8,c.count);if(!c.candidate_reuse)++timing.candidate_builds;
 }
 void check_reuse(){int n=static_cast<int>(c.count);float skin=c.radius*c.candidate_skin_ratio;
 arg(9,0,buffers[14]);run(9,1);arg(10,0,buffers[0]);arg(10,1,buffers[13]);arg(10,2,n);arg(10,3,skin);arg(10,4,buffers[14]);arg(10,5,cell);arg(10,6,nx);arg(10,7,ny);arg(10,8,nz);arg(10,9,buffers[6]);run(10,c.count);
 }
 void audit_candidates(){int n=static_cast<int>(c.count),capacity=static_cast<int>(c.candidate_capacity);
 arg(11,0,buffers[0]);arg(11,1,n);arg(11,2,c.radius);arg(11,3,buffers[10]);arg(11,4,buffers[11]);arg(11,5,capacity);arg(11,6,buffers[4]);arg(11,7,buffers[5]);arg(11,8,cell);arg(11,9,nx);arg(11,10,ny);arg(11,11,nz);arg(11,12,buffers[6]);run(11,c.count);
 }
 void advance(unsigned steps,float rpm,bool gate){
 if(empty){require(!poisoned&&steps>0&&steps<=1000&&std::isfinite(rpm)&&std::abs(rpm)<=60,"invalid empty equipment advance");for(unsigned i=0;i<steps;++i){empty->advance(c.dt,rpm);time+=c.dt;}mixer_state=empty->mixer;angle=float(mixer_state.angle_rad);return;}
#ifdef POWDER_WITH_CUDA
 if(cuda){cuda->advance(steps,rpm,gate);return;}
#endif
auto begin=Clock::now();const double cpuBegin=thread_cpu_seconds();require(!poisoned,"reset required after rejected GPU batch");require(!c.simple_box||!gate,"simple box is closed; gate is unsupported");require(!c.coupled_air||gas_ready,"coupled gas field must be supplied before advance");require(steps>0&&steps<=1000&&std::isfinite(rpm)&&std::abs(rpm)<=60,"invalid granular control");static const int zero=0;
 if(fault_slot)check(api.clEnqueueWriteBuffer(queue,buffers[6],CL_FALSE,fault_slot*sizeof(int),sizeof(int),&zero,0,nullptr,nullptr),"clear particle fault ID");
 check(api.clEnqueueWriteBuffer(queue,buffers[6],CL_FALSE,0,sizeof(int),&zero,0,nullptr,nullptr),"clear error");cl_ulong zeroOverflow=0;if(c.candidates)check(api.clEnqueueWriteBuffer(queue,buffers[12],CL_FALSE,0,sizeof(zeroOverflow),&zeroOverflow,0,nullptr,nullptr),"clear candidate overflow");if(c.candidate_reuse)check(api.clEnqueueWriteBuffer(queue,buffers[14],CL_FALSE,3*sizeof(cl_uint),2*sizeof(cl_uint),&zeroOverflow,0,nullptr,nullptr),"clear reuse counters");int n=static_cast<int>(c.count),g=gate?1:0;float omega=rpm*.104719755f;
 for(unsigned s=0;s<steps;s++){
  ActiveRange active{0,c.count};
  if(local_stride>1){
   active=active_ranges[(s+1)%local_stride];if(active.end==0)active.first=0;
  }
  const size_t active_count=active.end-active.first;
  if(local_enabled){
   // Zero phase selects the uniform reference path without accessing the schedule.
   int tick=local_stride>1?int(s+1):0;
   arg(1,9,buffers[30]);arg(1,10,tick);
   arg(2,22,buffers[30]);arg(2,23,tick);
   arg(0,0,buffers[4]);arg(0,1,cells);run(0,cells);
   unsigned a=weighing_load.supported?19:18;
   arg(3,a,buffers[30]);arg(3,a+1,tick);arg(3,a+2,local_limit2);
   a=weighing_load.supported?15:14;arg(4,a,buffers[30]);arg(4,a+1,tick);
   arg(17,8,buffers[30]);arg(17,9,tick);arg(18,4,tick);
  }
  if(!c.plant_powered_mixer)angle+=omega*c.dt;if(c.coupled_air){arg(14,0,buffers[23]);int count=int(gas_field.velocity_density.size());arg(14,1,count);run(14,count);}
  if(cohesive){if(c.cohesion_gamma_j_m2>0){if(c.candidate_reuse)check_reuse();arg(0,0,buffers[4]);arg(0,1,cells);run(0,cells);arg(1,0,buffers[0]);arg(1,1,buffers[4]);arg(1,2,buffers[5]);arg(1,3,n);arg(1,4,cell);arg(1,5,nx);arg(1,6,ny);arg(1,7,nz);arg(1,8,buffers[6]);run(1,c.count);if(c.candidates)build_candidates();}arg(16,0,buffers[0]);arg(16,1,buffers[4]);arg(16,2,buffers[5]);arg(16,3,n);arg(16,4,c.radius);arg(16,5,cell);arg(16,6,nx);arg(16,7,ny);arg(16,8,nz);arg(16,9,buffers[25]);arg(16,10,buffers[6]);if(c.candidates){int cap=int(c.candidate_capacity);arg(16,11,buffers[10]);arg(16,12,buffers[11]);arg(16,13,cap);}run(16,c.count);}

  if(c.plant_powered_valves){arg(17,0,buffers[0]);arg(17,1,buffers[2]);arg(17,2,buffers[15]);arg(17,3,n);arg(17,4,c.radius);arg(17,5,c.dt);arg(17,6,c.friction);arg(17,7,buffers[6]);run(17,c.count);}
  if(c.plant_powered_mixer){arg(19,0,buffers[0]);arg(19,1,buffers[2]);arg(19,2,buffers[15]);arg(19,3,buffers[27]);arg(19,4,n);arg(19,5,c.radius);arg(19,6,c.dt);arg(19,7,c.friction);arg(19,8,buffers[6]);run(19,c.count);arg(2,21,buffers[27]);}
  arg(2,0,buffers[0]);arg(2,1,buffers[1]);arg(2,2,buffers[2]);arg(2,3,n);arg(2,4,c.dt);arg(2,5,c.radius);arg(2,6,buffers[6]);arg(2,7,buffers[7]);if(c.plant){arg(2,8,buffers[15]);for(unsigned i=0;i<feed_brakes.size();++i){const auto& brake=feed_brakes[i];arg(2,9+2*i,brake.region);float rate=brake.enabled?1.f/brake.response_time_s:0.f;arg(2,10+2*i,rate);}}if(c.rotation){arg(2,8,buffers[16]);arg(2,9,buffers[18]);}if(c.coupled_air){unsigned a=c.rotation?10:8;for(unsigned j=0;j<3;++j)arg(2,a+j,buffers[19+j]);Grain origin{gas_field.origin[0],gas_field.origin[1],gas_field.origin[2],0};std::array<int,4> dims{gas_field.cells[0],gas_field.cells[1],gas_field.cells[2],0};arg(2,a+3,origin);arg(2,a+4,dims);arg(2,a+5,gas_field.h);arg(2,a+6,gas_field.viscosity);arg(2,a+7,buffers[22]);arg(2,a+8,buffers[23]);arg(2,a+9,buffers[24]);}if(cohesive){unsigned a=(c.rotation?10:8)+(c.coupled_air?10:0);arg(2,a,buffers[25]);arg(2,a+1,buffers[26]);}run(2,active_count,active.first);
  if(c.coupled_air){arg(15,0,buffers[23]);arg(15,1,buffers[24]);arg(15,2,buffers[1]);arg(15,3,buffers[22]);arg(15,4,buffers[21]);arg(15,5,buffers[20]);Grain origin{gas_field.origin[0],gas_field.origin[1],gas_field.origin[2],0};std::array<int,4> dims{gas_field.cells[0],gas_field.cells[1],gas_field.cells[2],0};arg(15,6,origin);arg(15,7,dims);arg(15,8,gas_field.h);arg(15,9,buffers[6]);arg(15,10,n);run(15,gas_field.velocity_density.size());}
  for(unsigned it=0;it<c.iterations;it++){
   if(c.simplified_plant && c.plant_powered_mixer && !c.profile_split){int final_sweep=it+1==c.iterations;arg(3,17,final_sweep);}
   if(c.candidate_reuse)check_reuse();
   // The local predictor built the first grid. Later sweeps index the corrected positions.
   if(!local_enabled || it>0){
    arg(0,0,buffers[4]);arg(0,1,cells);run(0,cells);
    arg(1,0,buffers[0]);arg(1,1,buffers[4]);arg(1,2,buffers[5]);arg(1,3,n);arg(1,4,cell);arg(1,5,nx);arg(1,6,ny);arg(1,7,nz);arg(1,8,buffers[6]);run(1,active_count,active.first);
   }
   if(c.candidates){build_candidates();int capacity=static_cast<int>(c.candidate_capacity);arg(3,14,buffers[10]);arg(3,15,buffers[11]);arg(3,16,capacity);}
   if(c.candidate_audit)audit_candidates();
   if(local_enabled && it+1<c.iterations){
    arg(23,0,buffers[0]);arg(23,1,buffers[1]);arg(23,2,buffers[3]);
    arg(23,3,buffers[4]);arg(23,4,buffers[5]);arg(23,5,buffers[32]);arg(23,6,n);
    arg(23,7,c.radius);arg(23,8,cell);arg(23,9,c.friction);arg(23,10,buffers[30]);
    int tick=local_stride>1?int(s+1):0;arg(23,11,tick);arg(23,12,local_limit2);arg(23,13,buffers[6]);
    if(c.iterations%2)run(23,c.count);else run(23,active_count,active.first);
    std::swap(buffers[0],buffers[3]);continue;
   }
   arg(3,0,buffers[0]);arg(3,1,buffers[1]);arg(3,2,buffers[3]);arg(3,3,buffers[4]);arg(3,4,buffers[5]);arg(3,5,n);arg(3,6,c.radius);arg(3,7,cell);arg(3,8,nx);arg(3,9,ny);arg(3,10,nz);arg(3,11,angle);arg(3,12,g);arg(3,13,c.friction);if(c.rotation){unsigned a=c.candidates?19:16;arg(3,a,buffers[16]);arg(3,a+1,buffers[17]);}if(cohesive)arg(3,(c.candidates?19:16)+(c.rotation?2:0),buffers[26]);
   if(c.iterations%2)run(3,c.count);else run(3,active_count,active.first);
   if(c.profile_split){arg(5,0,buffers[3]);arg(5,1,n);arg(5,2,c.radius);arg(5,3,angle);arg(5,4,g);run(5,c.count);}
   std::swap(buffers[0],buffers[3]);if(c.rotation)std::swap(buffers[16],buffers[17]);
  }
  if(c.profile_split){arg(6,0,buffers[0]);arg(6,1,n);arg(6,2,c.radius);arg(6,3,angle);arg(6,4,g);arg(6,5,buffers[8]);arg(6,6,buffers[9]);run(6,c.count);arg(4,12,buffers[8]);arg(4,13,buffers[9]);}
  arg(4,0,buffers[0]);arg(4,1,buffers[1]);arg(4,2,buffers[2]);arg(4,3,n);arg(4,4,c.dt);arg(4,5,c.radius);arg(4,6,angle);arg(4,7,omega);arg(4,8,g);arg(4,9,c.friction);arg(4,10,buffers[6]);arg(4,11,buffers[7]);if(c.rotation){unsigned a=c.profile_split?15:13;arg(4,a,buffers[16]);arg(4,a+1,buffers[18]);}if(cohesive)arg(4,(c.profile_split?15:13)+(c.rotation?2:0),buffers[26]);run(4,active_count,active.first);
  if(c.plant_powered_valves){arg(18,0,buffers[15]);arg(18,1,n);arg(18,2,c.dt);arg(18,3,buffers[6]);run(18,size_t(c.plant_data[5].y)*128);}
  if(c.plant_powered_mixer){arg(20,0,buffers[27]);arg(20,1,n);arg(20,2,c.dt);arg(20,3,omega);arg(20,4,buffers[6]);run(20,128);}
 }
 timing.submit_wall+=elapsed(begin);timing.submit_thread_cpu+=thread_cpu_seconds()-cpuBegin;auto guardBegin=Clock::now();
 const int error=read_batch_guard();timing.guard_wait_wall+=elapsed(guardBegin);
 if(c.candidates){cl_ulong overflow=0;check(api.clEnqueueReadBuffer(queue,buffers[12],CL_TRUE,0,sizeof(overflow),&overflow,0,nullptr,nullptr),"candidate fallback count");timing.candidate_fallback_particle_iterations+=overflow;}
 if(c.candidate_reuse){cl_uint counts[2]{};check(api.clEnqueueReadBuffer(queue,buffers[14],CL_TRUE,3*sizeof(cl_uint),sizeof(counts),counts,0,nullptr,nullptr),"reuse counters");timing.candidate_builds+=counts[0];timing.reuse_checks+=counts[1];timing.candidate_reuses+=counts[1]-counts[0];}
 if(c.plant_powered_mixer){Grain d[7];
  if(c.simplified_plant)std::memcpy(d,batch_summary.data()+1+peak_groups,sizeof(d));
  else check(api.clEnqueueReadBuffer(queue,buffers[27],CL_TRUE,0,sizeof(d),d,0,nullptr,nullptr),"mixer telemetry");
  auto& m=mixer_state;m.supported=true;m.angle_rad=double(d[6].x)*6.283185307179586+double(d[1].x);m.omega_rad_s=d[1].y;m.target_rad_s=d[1].z;m.power_fraction=d[1].w;m.motor_nm=d[2].x;m.contact_nm=d[2].y;m.electrical_w=d[2].z;m.energy_j=d[2].w;m.stalled_seconds=d[3].x;m.tripped=d[3].y!=0;m.normal_n=d[5].z;m.penetration_m=d[5].w;angle=float(m.angle_rad);}
 collect();timing.advance_wall+=elapsed(begin);timing.advance_thread_cpu+=thread_cpu_seconds()-cpuBegin;
 if(error&&local_stride>1)throw BatchRejected(error,"local window requires uniform replay");
 if(error){std::ostringstream details;if(c.plant){std::vector<Grain> state(c.count),velocity(c.count);if(api.clEnqueueReadBuffer(queue,buffers[0],CL_TRUE,0,state.size()*sizeof(Grain),state.data(),0,nullptr,nullptr)==CL_SUCCESS&&api.clEnqueueReadBuffer(queue,buffers[2],CL_TRUE,0,velocity.size()*sizeof(Grain),velocity.data(),0,nullptr,nullptr)==CL_SUCCESS){size_t fastest=0;double speed=-1;for(size_t i=0;i<velocity.size();++i){double v=std::hypot(velocity[i].x,velocity[i].y,velocity[i].z);if(v>speed){speed=v;fastest=i;}}auto a=state[fastest],v=velocity[fastest];details<<" fastest_id="<<fastest<<" p="<<a.x<<","<<a.y<<","<<a.z<<" v="<<v.x<<","<<v.y<<","<<v.z<<" max_speed="<<speed;}}throw BatchRejected(error,"granular safety rejection bits="+std::to_string(error)+" (1=domain,2=step displacement,4=nonfinite,8=missing candidate,16=excessive mass-weighted correction,32=air Re/slip/relaxation outside contract,128=valve penetration,256=valve angular step,512=mixer penetration,1024=mixer drive step,4096=unresolved wall penetration); reset required"+details.str());}time+=steps*c.dt;if(c.coupled_air)gas_steps+=steps;
 }
};
GranularGPU::GranularGPU(GranularConfig c):p(std::make_unique<Impl>(c)){}
GranularGPU::GranularGPU(GranularConfig c,const std::vector<Grain>& a,const std::vector<Grain>& b):p(std::make_unique<Impl>(c,&a,&b)){}
GranularGPU::~GranularGPU()=default;
void GranularGPU::advance(unsigned steps,float rpm,bool gate){
 const float nominal=p->c.dt;
 try{
  if((!p->c.simplified_plant&&!p->fault_slot) || p->empty){p->advance(steps,rpm,gate);return;}
  require(!p->poisoned && steps>0 && steps<=1000,"invalid simplified batch or reset required");
  while(steps){
   // Re-evaluate displacement before each short batch, including after a valve opens.
   const unsigned batch=std::min(steps,16u);
   const float peak2=p->adaptive_peak2;
   const float duration=batch*nominal;
   const float safe=p->minimum_radius*.38f/(std::sqrt(peak2)+.25f+9.81f*duration);
   const float required=std::ceil(duration/safe);
   require(std::isfinite(required) && double(required)<double(std::numeric_limits<unsigned>::max())-1000,"invalid adaptive substep count");
   const unsigned uniform=p->c.simplified_plant?std::max(batch,static_cast<unsigned>(required)):batch;
   unsigned stride=1;
   if(p->local_enabled&&uniform<=996)for(unsigned k=2;k<=4 && k*batch<=uniform;k*=2)stride=k;
   unsigned fine=((uniform+stride-1)/stride)*stride;
   bool local=stride>1 && p->prepare_local(fine,stride,duration);
   // A valve or dense contact can accelerate grains during this window, after
   // the peak used to choose dt was sampled. Keep the last accepted state.
   const auto saved_mixer=p->mixer_state;
   const float saved_angle=p->angle;
   const double saved_time=p->time;
   p->copy_window_state(false);
   auto rollback=[&]{
    p->copy_window_state(true);p->clear_plant_cache();p->local_stride=1;
    p->time=saved_time;p->angle=saved_angle;p->mixer_state=saved_mixer;p->adaptive_peak2=peak2;
   };
   if(local){
    p->c.dt=duration/fine;
    try{
     p->advance(fine,rpm,gate);
     p->timing.local_particle_updates_saved+=p->local_savings;
    }catch(const Impl::BatchRejected&){
     // A previously slow island can accelerate. Discard all particle, drive and
     // load-cell state from the speculative window before replaying in lockstep.
     rollback();++p->timing.local_batch_replays;local=false;
    }
    p->local_stride=1;
   }
   if(!local){
    unsigned divisions=uniform;
    std::vector<unsigned> velocity_reset;
    for(unsigned retry=0;;++retry){
     p->c.dt=duration/divisions;
     try{
      for(unsigned remaining=divisions;remaining;){
       const unsigned part=std::min(1000u,remaining);
       p->advance(part,rpm,gate);remaining-=part;
      }
      break;
     }catch(const Impl::BatchRejected& rejection){
      // In a charged hopper the heavy sphere can load a closed disc during a
      // window. Rewind before the contact and resolve it with shorter steps.
      const int retryable = p->c.plant_large_spheres ? (2 | 128) : 2;
      if(!p->fault_slot){
       if((rejection.bits & ~retryable)||retry>=4)throw;
       rollback();divisions*=2;++p->timing.displacement_replays;continue;
      }
      // Drive, device and unlocalized faults cannot be attributed to one grain.
      if(rejection.bits & ~(1|2|4|16|32|128|512|4096))throw;
      int reported=0;
      check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[6],CL_TRUE,p->fault_slot*sizeof(int),sizeof(int),&reported,0,nullptr,nullptr),"read rejecting particle");
      if(reported<1||unsigned(reported)>p->c.count)throw;
      rollback();
      if(retry<4){divisions*=2;++p->timing.displacement_replays;continue;}
      const unsigned id=unsigned(reported-1);
      std::vector<Grain> point(1),zero(1);
      p->read_grains(0,id,point);
      if(point[0].w==-1.f)throw;
      p->write_grains(2,id,zero);
      if(std::find(velocity_reset.begin(),velocity_reset.end(),id)==velocity_reset.end()){
       // Retry from the last accepted position with the bad impulse removed.
       velocity_reset.push_back(id);
      }else{
       p->quarantine_species.push_back(point[0].w);
       p->quarantined.push_back(id);
       point[0].w=-1.f;
       p->write_grains(0,id,point);
       if(p->weighing_load.supported)p->write_grains(28,id,zero);
       // The frozen ID is skipped on every following replay.
      }
      p->copy_window_state(false);
     }
    }
   }
   steps-=batch;
  }
  p->c.dt=nominal;
 }catch(...){p->c.dt=nominal;p->poisoned=true;throw;}
}
void GranularGPU::set_gas_field(const GranularGasField& f){
 require(p->c.coupled_air&&!p->poisoned,"coupled gas unavailable or solver invalid");std::size_t count=1;for(int n:f.cells){require(n>=2&&n<=64,"gas grid dimensions must be 2..64");count*=n;}
 require(std::isfinite(f.h)&&f.h>0&&2*p->c.radius<=.5f*f.h,"gas grid requires particle diameter <= h/2");require(std::isfinite(f.viscosity)&&f.viscosity>=1e-7f&&f.viscosity<=1e-3f,"invalid gas viscosity");for(float x:f.origin)require(std::isfinite(x),"invalid gas origin");require(f.velocity_density.size()==count&&f.gradient_epsilon.size()==count,"gas grid field size mismatch");
 for(std::size_t i=0;i<count;++i){auto a=f.velocity_density[i],b=f.gradient_epsilon[i];for(float x:{a.x,a.y,a.z,a.w,b.x,b.y,b.z,b.w})require(std::isfinite(x),"nonfinite gas field");require(a.w>=.01f&&a.w<=100.f&&std::hypot(a.x,a.y,a.z)<=100.f&&(b.w==0||(b.w>=.35f&&b.w<=1)),"gas field outside density/speed/porosity contract");}
 if(p->gas_ready&&p->gas_field.velocity_density.size()==count){std::vector<Grain> zero(2*count);const void* data[]={f.velocity_density.data(),f.gradient_epsilon.data(),zero.data()};try{for(unsigned i=0;i<3;++i)check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[19+i],i==2?CL_TRUE:CL_FALSE,0,(i==2?2:1)*count*sizeof(Grain),data[i],0,nullptr,nullptr),"gas field refresh");}catch(...){p->api.clFinish(p->queue);p->poisoned=true;throw;}p->gas_field=f;p->gas_steps=0;return;}
 std::array<cl_mem,4> next{};std::vector<Grain> zero(2*count);try{cl_int err=0;for(unsigned i=0;i<4;++i){next[i]=p->api.clCreateBuffer(p->context,CL_MEM_READ_WRITE,(i==2?2:1)*count*sizeof(Grain),nullptr,&err);check(err,"gas buffer");}const void* data[]={f.velocity_density.data(),f.gradient_epsilon.data(),zero.data()};for(unsigned i=0;i<3;++i)check(p->api.clEnqueueWriteBuffer(p->queue,next[i],CL_TRUE,0,(i==2?2:1)*count*sizeof(Grain),data[i],0,nullptr,nullptr),"gas field upload");}catch(...){for(auto b:next)if(b)p->api.clReleaseMemObject(b);throw;}
 if(p->buffers[23])p->api.clReleaseMemObject(p->buffers[23]);p->buffers[23]=next[3];
 for(unsigned i=0;i<3;++i){if(p->buffers[19+i])p->api.clReleaseMemObject(p->buffers[19+i]);p->buffers[19+i]=next[i];}p->gas_field=f;p->gas_ready=true;p->gas_steps=0;
}
GranularGasExchange GranularGPU::gas_exchange(){require(p->c.coupled_air&&p->gas_ready&&!p->poisoned,"valid coupled exchange unavailable");GranularGasExchange result;result.steps=p->gas_steps;std::size_t n=p->gas_field.velocity_density.size();std::vector<Grain> raw(n*2);check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[21],CL_TRUE,0,raw.size()*sizeof(Grain),raw.data(),0,nullptr,nullptr),"gas exchange readback");result.impulse_volume.assign(raw.begin(),raw.begin()+n);result.drag_rate_kg_s.resize(n);for(std::size_t i=0;i<n;++i){result.drag_rate_kg_s[i]=result.steps?raw[i+n].x/result.steps:0;if(result.steps)result.impulse_volume[i].w/=result.steps;}return result;}

const std::vector<unsigned>& GranularGPU::quarantined_particles() const{return p->quarantined;}
std::vector<Grain> GranularGPU::snapshot(){
 if(p->empty)return {};
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->snapshot();
#endif
auto begin=Clock::now();std::vector<Grain> result(p->c.count);cl_event event=nullptr;check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[0],CL_TRUE,0,result.size()*sizeof(Grain),result.data(),0,nullptr,p->c.profile?&event:nullptr),"snapshot");if(event){p->events.push_back({event,7});p->collect();}p->restore_species(result);p->timing.snapshot_wall+=elapsed(begin);return result;}
PlantWeighingLoad GranularGPU::plant_weighing_load(){
 require(!p->poisoned,"weighing sample from invalid solver");
 auto& reading=p->weighing_load;
 const double interval=p->time-p->weighing_sample_time;
 if(!reading.supported||p->empty||interval<.05)return reading;
 const size_t local=128,global=p->weighing_groups.size()*local;
 check(p->api.clEnqueueNDRangeKernel(p->queue,p->kernels[22],1,nullptr,&global,&local,0,nullptr,nullptr),"weighing reduction");
 check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[29],CL_TRUE,0,p->weighing_groups.size()*sizeof(float),p->weighing_groups.data(),0,nullptr,nullptr),"weighing group read");
 double dv=0;
 for(float group:p->weighing_groups)dv+=group;
 const double radius=p->c.radius,mass=4.188790204786391*radius*radius*radius*p->c.plant_data[1].w;
 reading.kg=mass*dv/(9.81*interval);reading.valid=std::isfinite(reading.kg);
 reading.window_seconds=interval;reading.sample_seconds=p->weighing_sample_time=p->time;
 return reading;
}
std::vector<Grain> GranularGPU::velocity_snapshot(){
 if(p->empty)return {};
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->snapshot(true);
#endif
require(!p->poisoned,"invalid solver");std::vector<Grain> v(p->c.count);check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[2],CL_TRUE,0,v.size()*sizeof(Grain),v.data(),0,nullptr,nullptr),"velocity snapshot");return v;}
std::vector<Grain> GranularGPU::plant_air_snapshot(){
 if(p->empty)return {};
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->air_snapshot();
#endif
 require(p->c.plant&&!p->poisoned,"plant air diagnostic requires a valid plant solver");
 cl_kernel kernel=nullptr;cl_mem output=nullptr;
 try{
  cl_int error=0;kernel=p->api.clCreateKernel(p->program,"inspect_plant_air",&error);check(error,"plant air diagnostic kernel");
  std::vector<Grain> result(p->c.count);const size_t bytes=result.size()*sizeof(Grain),global=result.size();const int n=int(result.size());
  output=p->api.clCreateBuffer(p->context,CL_MEM_WRITE_ONLY,bytes,nullptr,&error);check(error,"plant air diagnostic allocation");
  check(p->api.clSetKernelArg(kernel,0,sizeof(cl_mem),&p->buffers[0]),"plant air diagnostic positions");
  check(p->api.clSetKernelArg(kernel,1,sizeof(int),&n),"plant air diagnostic count");
  check(p->api.clSetKernelArg(kernel,2,sizeof(cl_mem),&p->buffers[15]),"plant air diagnostic field");
  check(p->api.clSetKernelArg(kernel,3,sizeof(cl_mem),&output),"plant air diagnostic output");
  check(p->api.clEnqueueNDRangeKernel(p->queue,kernel,1,nullptr,&global,nullptr,0,nullptr,nullptr),"plant air diagnostic launch");
  check(p->api.clEnqueueReadBuffer(p->queue,output,CL_TRUE,0,bytes,result.data(),0,nullptr,nullptr),"plant air diagnostic read");
  p->api.clReleaseMemObject(output);p->api.clReleaseKernel(kernel);return result;
 }catch(...){if(output)p->api.clReleaseMemObject(output);if(kernel)p->api.clReleaseKernel(kernel);throw;}
}
 std::vector<Grain> GranularGPU::angular_velocity_snapshot(){require(p->c.rotation&&!p->poisoned,"angular state unavailable");std::vector<Grain> v(p->c.count);check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[18],CL_TRUE,0,v.size()*sizeof(Grain),v.data(),0,nullptr,nullptr),"angular snapshot");return v;}
 void GranularGPU::request_snapshot(){
 if(p->empty){require(!p->empty_read_pending,"snapshot pending");p->empty_read_pending=true;return;}
#ifdef POWDER_WITH_CUDA
 require(!p->cuda,"CUDA asynchronous snapshot API not implemented; use snapshot");
#endif

 require(!p->poisoned&&!p->read_event,"snapshot pending or solver invalid");auto begin=Clock::now();p->read_buffer.resize(p->c.count);
 check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[0],CL_FALSE,0,p->read_buffer.size()*sizeof(Grain),p->read_buffer.data(),0,nullptr,&p->read_event),"async snapshot");
 check(p->api.clFlush(p->queue),"snapshot flush");p->timing.snapshot_wall+=elapsed(begin);
}
bool GranularGPU::receive_snapshot(std::vector<Grain>& destination,bool wait){
 if(p->empty){if(!p->empty_read_pending)return false;destination.clear();p->empty_read_pending=false;return true;}
 if(!p->read_event)return false;auto begin=Clock::now();
 if(wait)check(p->api.clWaitForEvents(1,&p->read_event),"snapshot wait");
 cl_int status=0;check(p->api.clGetEventInfo(p->read_event,CL_EVENT_COMMAND_EXECUTION_STATUS,sizeof(status),&status,nullptr),"snapshot status");require(status>=0,"async snapshot failed");
 if(status!=CL_COMPLETE){p->timing.snapshot_wall+=elapsed(begin);return false;}
 if(p->c.profile){cl_ulong start=0,end=0;check(p->api.clGetEventProfilingInfo(p->read_event,CL_PROFILING_COMMAND_START,sizeof(start),&start,nullptr),"snapshot profile start");check(p->api.clGetEventProfilingInfo(p->read_event,CL_PROFILING_COMMAND_END,sizeof(end),&end,nullptr),"snapshot profile end");p->timing.gpu_seconds[7]+=(end-start)*1.e-9;++p->timing.calls[7];}
 p->api.clReleaseEvent(p->read_event);p->read_event=nullptr;destination.swap(p->read_buffer);p->restore_species(destination);p->timing.snapshot_wall+=elapsed(begin);return true;
}
void GranularGPU::set_state(const std::vector<Grain>& a,const std::vector<Grain>& b){p->set(a,b);}
GranularCandidates GranularGPU::inspect_candidates(){
 require(p->c.candidates&&!p->poisoned&&p->c.count<=4096,"candidate inspection requires enabled healthy solver and <=4096 particles");
 int zero=0,n=static_cast<int>(p->c.count);check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[6],CL_TRUE,0,sizeof(zero),&zero,0,nullptr,nullptr),"diagnostic clear guard");cl_ulong zeroOverflow=0;check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[12],CL_TRUE,0,sizeof(zeroOverflow),&zeroOverflow,0,nullptr,nullptr),"diagnostic clear overflow");
 if(p->c.candidate_reuse){cl_uint control[6]{1,1,0,0,0,1};check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[14],CL_TRUE,0,sizeof(control),control,0,nullptr,nullptr),"diagnostic force rebuild");++p->timing.candidate_builds;}
 p->arg(0,0,p->buffers[4]);p->arg(0,1,p->cells);p->run(0,p->cells);
 p->arg(1,0,p->buffers[0]);p->arg(1,1,p->buffers[4]);p->arg(1,2,p->buffers[5]);p->arg(1,3,n);p->arg(1,4,p->cell);p->arg(1,5,p->nx);p->arg(1,6,p->ny);p->arg(1,7,p->nz);p->arg(1,8,p->buffers[6]);p->run(1,n);p->build_candidates();
 auto read=[&](unsigned index,std::vector<int>& data){check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[index],CL_TRUE,0,data.size()*sizeof(int),data.data(),0,nullptr,nullptr),"candidate inspection");};
 std::vector<int> error(1),counts(n),ids(std::size_t(n)*p->c.candidate_capacity),head(p->cells),links(n);read(6,error);require(!error[0],"candidate inspection outside domain");read(11,counts);read(10,ids);read(4,head);read(5,links);auto positions=snapshot();p->collect();GranularCandidates result;result.neighbors.resize(n);
 for(int i=0;i<n;++i){auto& out=result.neighbors[i];if(counts[i]>=0){for(int k=0;k<counts[i];++k)out.push_back(ids[p->c.kernel_optimize?std::size_t(k)*n+i:std::size_t(i)*p->c.candidate_capacity+k]);continue;}
  ++result.overflow_particles;auto a=positions[i];int qx=int(std::floor((a.x+(p->c.test_mixer?.8f:p->c.fast_bounds?.46f:.6f))/p->cell)),qy=int(std::floor((a.y+(p->c.test_mixer?.5f:p->c.fast_bounds?.26f:.4f))/p->cell)),qz=int(std::floor((a.z+(p->c.test_mixer?.5f:p->c.fast_bounds?.61f:.65f))/p->cell));
  for(int z=qz-1;z<=qz+1;++z)for(int y=qy-1;y<=qy+1;++y)for(int x=qx-1;x<=qx+1;++x){if(x<0||y<0||z<0||x>=p->nx||y>=p->ny||z>=p->nz)continue;for(int j=head[(z*p->ny+y)*p->nx+x];j>=0;j=links[j])if(j!=i)out.push_back(j);}
 }
 return result;
}
std::vector<GranularBoundarySample> GranularGPU::inspect_boundaries(const std::vector<Grain>& points,float angle,bool gate,bool shell){
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->inspect(points,angle,gate,shell);
#endif

 require(!p->empty,"particle boundary diagnostics unavailable in empty equipment mode");
 require(!p->poisoned&&!points.empty()&&points.size()<=65536&&std::isfinite(angle),"invalid boundary diagnostic request");
 for(auto a:points)for(float v:{a.x,a.y,a.z,a.w})require(std::isfinite(v),"nonfinite boundary diagnostic point");
 std::array<cl_mem,4> temp{};try{
 for(auto& entry:p->argument_cache[13])entry.clear(); // temporary diagnostic buffers may reuse handle addresses
 cl_int err=0;if(!p->kernels[13]){p->kernels[13]=p->api.clCreateKernel(p->program,"inspect_boundaries",&err);check(err,"boundary diagnostic kernel");}
 const auto bytes=points.size()*sizeof(Grain);for(auto& b:temp){b=p->api.clCreateBuffer(p->context,CL_MEM_READ_WRITE,bytes,nullptr,&err);check(err,"boundary diagnostic allocation");}
 check(p->api.clEnqueueWriteBuffer(p->queue,temp[0],CL_TRUE,0,bytes,points.data(),0,nullptr,nullptr),"boundary diagnostic upload");
 int n=static_cast<int>(points.size()),g=gate?1:0;float r=p->c.radius*(shell?1.002f:1.f);
 p->arg(13,0,temp[0]);p->arg(13,1,n);p->arg(13,2,r);p->arg(13,3,angle);p->arg(13,4,g);p->arg(13,5,p->buffers[15]);for(unsigned i=1;i<4;++i)p->arg(13,i+5,temp[i]);p->run(13,points.size());
 std::array<std::vector<Grain>,3> data;for(unsigned i=0;i<3;++i){data[i].resize(points.size());check(p->api.clEnqueueReadBuffer(p->queue,temp[i+1],CL_TRUE,0,bytes,data[i].data(),0,nullptr,nullptr),"boundary diagnostic read");}p->collect();
 std::vector<GranularBoundarySample> result(points.size());for(unsigned i=0;i<points.size();++i){result[i]={data[0][i],data[1][i],data[2][i],static_cast<unsigned>(data[1][i].w),static_cast<unsigned>(data[2][i].w)};result[i].normal.w=0;result[i].velocity.w=0;}
 for(auto b:temp)p->api.clReleaseMemObject(b);return result;
 }catch(...){for(auto b:temp)if(b)p->api.clReleaseMemObject(b);throw;}
}
std::array<std::uint64_t,3> GranularGPU::plant_memory_bytes()const{
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->memory();
#endif
return {p->plant_buffer_bytes+p->local_bytes,p->plant_extra_bytes+p->local_bytes,p->plant_cache_particles*139*sizeof(Grain)};}
std::array<std::uint64_t,4> GranularGPU::plant_wall_stats(){
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->stats();
#endif
std::array<std::uint64_t,4> result{};if(!p->plant_cache_offset)return result;std::vector<Grain> cache(p->plant_cache_particles*139);check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[15],CL_TRUE,p->plant_cache_offset*sizeof(Grain),cache.size()*sizeof(Grain),cache.data(),0,nullptr,nullptr),"plant cache statistics");for(size_t i=0;i<p->plant_cache_particles;++i){std::uint32_t counts[4];std::memcpy(counts,&cache[i*139+138],sizeof(counts));for(int j=0;j<4;++j)result[j]+=counts[j];}return result;}
GranularTiming GranularGPU::timing()const{
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->timing();
#endif
return p->timing;}
double GranularGPU::time()const{
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->time();
#endif
return p->time;}
float GranularGPU::radius()const{return p->c.radius;}
float GranularGPU::angle()const{
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->angle();
#endif
return p->angle;}
std::string GranularGPU::device()const{
#ifdef POWDER_WITH_CUDA
 if(p->cuda)return p->cuda->device();
#endif
return p->name;}
void write_granular_timing(std::ostream& out,const GranularTiming& t){
 out<<std::setprecision(12)<<"{\"schema\":6,\"profiling_enabled\":"<<(t.profiling_enabled?"true":"false")<<",\"split_boundaries\":"<<(t.split_boundaries?"true":"false")
 <<",\"advance_wall_s\":"<<t.advance_wall<<",\"snapshot_wall_s\":"<<t.snapshot_wall<<",\"submit_wall_s\":"<<t.submit_wall<<",\"guard_wait_wall_s\":"<<t.guard_wait_wall<<",\"profile_collect_wall_s\":"<<t.profile_collect_wall;
 out<<",\"advance_thread_cpu_s\":"<<t.advance_thread_cpu<<",\"submit_thread_cpu_s\":"<<t.submit_thread_cpu<<",\"gpu_batch_span_s\":"<<t.gpu_batch_span<<",\"gpu_intercommand_gap_s\":"<<t.gpu_intercommand_gap;
 out<<",\"candidates_enabled\":"<<(t.candidates_enabled?"true":"false")<<",\"candidate_capacity\":"<<t.candidate_capacity<<",\"candidate_builds\":"<<t.candidate_builds<<",\"candidate_fallback_particle_iterations\":"<<t.candidate_fallback_particle_iterations;
 out<<",\"candidate_reuse_enabled\":"<<(t.candidate_reuse_enabled?"true":"false")<<",\"candidate_audit_enabled\":"<<(t.candidate_audit_enabled?"true":"false")<<",\"candidate_skin_m\":"<<t.candidate_skin_m<<",\"reuse_checks\":"<<t.reuse_checks<<",\"candidate_reuses\":"<<t.candidate_reuses;
 out<<",\"kernel_optimize_enabled\":"<<(t.kernel_optimize_enabled?"true":"false")<<",\"argument_calls\":"<<t.argument_calls<<",\"argument_cache_hits\":"<<t.argument_cache_hits;
 out<<",\"local_particle_updates_saved\":"<<t.local_particle_updates_saved<<",\"local_batch_replays\":"<<t.local_batch_replays<<",\"displacement_replays\":"<<t.displacement_replays;
 out<<",\"boundary_candidates_enabled\":"<<(t.boundary_candidates_enabled?"true":"false");
 const char* names[]={"grid_clear","grid_build","predict",t.split_boundaries?"particle_contact":"contact_and_boundary",t.split_boundaries?"velocity":"velocity_and_boundary_probe","boundary_projection","boundary_probe","snapshot_readback","candidate_build","reuse_begin","reuse_check","candidate_audit","boundary_group_init","boundary_inspect","gas_clear","gas_reduce","adhesive_loads","valve_contacts","valve_drive","mixer_contacts","mixer_drive"};
 for(unsigned i=0;i<21;++i)out<<",\""<<names[i]<<"_gpu_s\":"<<t.gpu_seconds[i]<<",\""<<names[i]<<"_calls\":"<<t.calls[i];
 out<<"}";
}

}

namespace powder {void GranularGPU::update_plant_field(const std::vector<Grain>& data){
 if(p->empty){require(!p->poisoned&&data.size()==p->c.plant_data.size(),"invalid empty plant controls");p->empty->controls(data);return;}
#ifdef POWDER_WITH_CUDA
 if(p->cuda){p->cuda->update(data);return;}
#endif
require(p->c.plant&&!p->poisoned&&data.size()==p->c.plant_data.size(),"plant field size mismatch");validate_plant_data(data);for(size_t i=0;i<data.size();++i){auto a=data[i],b=p->c.plant_data[i];if(i==4){a=b;}else if(i>=size_t(data[5].x)&&i<size_t(data[5].x+2*data[5].y)&&(i-size_t(data[5].x))%2==1&&b.x<=3){a.y=b.y;a.z=b.z;}else if(i>=size_t(data[0].z)&&i<size_t(data[0].z+3*data[0].w)&&(i-size_t(data[0].z))%3==2)a.x=b.x;require(std::memcmp(&a,&b,sizeof(Grain))==0,"plant geometry is immutable during simulation");}p->drain_read();auto upload=data;for(auto patch:p->plant_upload_patches)upload[patch.first]=patch.second;if(p->c.plant_threaded)upload[8]=p->plant_thread_header;upload[10]=p->plant_cache_header;if(p->c.plant_powered_valves)upload[5]=p->valve_header;if(!p->c.plant_powered_valves){p->clear_plant_cache();check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[15],CL_TRUE,0,upload.size()*sizeof(Grain),upload.data(),0,nullptr,nullptr),"plant field update");}
 else {for(size_t i=0;i<data.size();++i)if(std::memcmp(&data[i],&p->c.plant_data[i],sizeof(Grain))!=0)check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[15],CL_TRUE,i*sizeof(Grain),sizeof(Grain),&upload[i],0,nullptr,nullptr),"plant changed field record");p->c.plant_data=data;}}}

namespace powder {
void GranularGPU::set_plant_feed_brake(const PlantFeedBrake& brake,unsigned supplier){
 if(supplier>=p->feed_brakes.size())throw std::invalid_argument("unsupported feed brake supplier");
 require(p->c.plant&&!p->poisoned,"feed brake requires a valid plant solver");
 for(float v:{brake.region.x,brake.region.y,brake.region.z,brake.region.w,brake.response_time_s})require(std::isfinite(v),"invalid feed brake input");
 require(!brake.enabled||(brake.region.w>p->c.radius&&brake.response_time_s>=p->c.dt&&brake.response_time_s<=1.f),"invalid feed brake geometry/response");
 // No position/velocity buffers are written. The next GPU integration step applies the force law.
#ifdef POWDER_WITH_CUDA
 if(p->cuda){p->cuda->set_feed_brake(brake,supplier);return;}
#endif
 p->feed_brakes[supplier]=brake;
}
}

namespace powder {
std::vector<PlantActuatorState> GranularGPU::plant_valve_states(){
 if(p->empty)return p->empty->valves;
 if(!p->c.plant_powered_valves)return {};size_t n=size_t(p->c.plant_data[5].y);std::vector<Grain>d(n*6);
 check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[15],CL_TRUE,p->valve_offset*sizeof(Grain),d.size()*sizeof(Grain),d.data(),0,nullptr,nullptr),"valve telemetry");
 std::vector<PlantActuatorState> result;for(size_t j=0;j<n;++j){auto a=d[j*6+1],b=d[j*6+2],f=d[j*6+3],c=d[j*6+4],l=d[j*6+5];PlantActuatorState v;
 v.angle_rad=a.x;v.omega_rad_s=a.y;v.target_rad=a.z;v.power_fraction=a.w;v.motor_nm=b.x;v.contact_nm=b.y;v.electrical_w=b.z;v.energy_j=b.w;v.stalled_seconds=f.x;v.tripped=f.y!=0;v.normal_n=l.z;v.penetration_m=l.w;v.voltage=c.x;result.push_back(v);}return result;
}
void GranularGPU::set_plant_valve_power(unsigned valve,float fraction){require(p->c.plant_powered_valves&&valve<unsigned(p->c.plant_data[5].y)&&std::isfinite(fraction)&&fraction>=0&&fraction<=1,"invalid valve power");
 if(p->empty){p->empty->valves.at(valve).power_fraction=fraction;return;}
 check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[15],CL_TRUE,(p->valve_offset+6*valve+1)*sizeof(Grain)+3*sizeof(float),sizeof(float),&fraction,0,nullptr,nullptr),"valve supply");
}
}

namespace powder {
void GranularGPU::update_plant_controls(const std::vector<Grain>& data){
 if(p->empty){require(!p->poisoned&&data.size()==p->c.plant_data.size(),"invalid empty plant controls");p->empty->controls(data);return;}
 require(p->c.plant_powered_valves&&!p->poisoned&&data.size()==p->c.plant_data.size(),"powered valve controls shape mismatch");
 auto& old=p->c.plant_data;const size_t first=size_t(old[0].z),count=size_t(old[0].w),gate=size_t(old[5].x),gates=size_t(old[5].y);
 require(data[4].x>=0&&data[4].x<=2&&data[4].y==1&&std::isfinite(data[4].z)&&std::isfinite(data[4].w),"invalid pressure control header");
 for(size_t i=0;i<count;++i)require(std::isfinite(data[first+3*i+2].x),"invalid flow control");
 for(size_t i=0;i<gates;++i){auto v=data[gate+2*i+1];require(valid_plant_valve_target(old[gate+2*i+1].x,v.y)&&v.z==1,"invalid actuator target");}
 p->drain_read();old[4]=data[4];for(size_t i=0;i<count;++i)old[first+3*i+2].x=data[first+3*i+2].x;
 for(size_t i=0;i<gates;++i){old[gate+2*i+1].y=data[gate+2*i+1].y;old[gate+2*i+1].z=1;}
 check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[15],CL_TRUE,4*sizeof(Grain),sizeof(Grain),&old[4],0,nullptr,nullptr),"pressure header");
 check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[15],CL_TRUE,first*sizeof(Grain),3*count*sizeof(Grain),old.data()+first,0,nullptr,nullptr),"pressure cells");
 check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[15],CL_TRUE,gate*sizeof(Grain),2*gates*sizeof(Grain),old.data()+gate,0,nullptr,nullptr),"valve targets");
}
}

namespace powder {
PlantMixerDriveState GranularGPU::plant_mixer_state()const{return p->mixer_state;}
void GranularGPU::set_plant_mixer_power(float fraction){require(p->c.plant_powered_mixer&&!p->poisoned&&std::isfinite(fraction)&&fraction>=0&&fraction<=1,"invalid mixer supply");if(p->empty){p->empty->mixer.power_fraction=fraction;return;}check(p->api.clEnqueueWriteBuffer(p->queue,p->buffers[27],CL_TRUE,sizeof(Grain)+3*sizeof(float),sizeof(float),&fraction,0,nullptr,nullptr),"mixer supply");}
std::vector<Grain> GranularGPU::plant_mixer_contact_snapshot(){require(p->c.plant_powered_mixer&&!p->poisoned,"mixer contacts unavailable");if(p->empty)return {};std::vector<Grain> v(2*size_t(p->c.count));check(p->api.clEnqueueReadBuffer(p->queue,p->buffers[27],CL_TRUE,7*sizeof(Grain),v.size()*sizeof(Grain),v.data(),0,nullptr,nullptr),"mixer contacts read");return v;}
}
