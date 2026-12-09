#pragma once
#include <array>
#include "material.hpp"
#include "air.hpp"
#include "plant_actuator.hpp"
#include "plant_mixer_drive.hpp"
#include <memory>
#include <string>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
namespace powder {
// Indices: clear, build, predict, contact(+boundary if fused), velocity(+probe if fused), projection, probe, readback, candidate build.
struct GranularTiming {
 std::array<double,21> gpu_seconds{};
 std::array<std::uint64_t,21> calls{};
 double advance_wall=0,snapshot_wall=0,submit_wall=0,guard_wait_wall=0,profile_collect_wall=0;
 double advance_thread_cpu=0,submit_thread_cpu=0,gpu_batch_span=0,gpu_intercommand_gap=0;
 bool profiling_enabled=false,split_boundaries=false,candidates_enabled=false;
 std::uint64_t candidate_builds=0,candidate_fallback_particle_iterations=0;
 unsigned candidate_capacity=0;
 bool boundary_candidates_enabled=false,kernel_optimize_enabled=false;
 std::uint64_t argument_calls=0,argument_cache_hits=0;
 bool candidate_reuse_enabled=false,candidate_audit_enabled=false;
 std::uint64_t local_particle_updates_saved=0,local_batch_replays=0,displacement_replays=0;
 double candidate_skin_m=0;std::uint64_t reuse_checks=0,candidate_reuses=0;
};
void write_granular_timing(std::ostream& out,const GranularTiming& timing);
struct Grain {float x,y,z,w;};
// Fixed Cartesian field supplied by a gas solver; positions remain on the device.
struct GranularGasField {
 std::array<int,3> cells{2,2,2};std::array<float,3> origin{};float h=.1f,viscosity=1.8e-5f;
 std::vector<Grain> velocity_density; // xyz m/s, w kg/m3
 std::vector<Grain> gradient_epsilon; // xyz Pa/m, w porosity; 0 = solid
};
struct GranularGasExchange {std::vector<Grain> impulse_volume;std::vector<float> drag_rate_kg_s;unsigned steps=0;}; // xyz gas N*s, w time-mean deposited m3
enum class GranularBackend { OpenCL=0, Cuda=1, CudaGraph=2, CudaPtx=3, CudaPtxGraph=4 };
struct GranularConfig {
 // A few trailing spheres are checked directly so they do not enlarge the powder grid.
 unsigned plant_large_spheres=0;
 // Persistent particle IDs index the radii; radius is the broad-phase maximum.
 std::vector<float> plant_particle_radii;
 std::array<float,6> plant_supplier_radii{};
 // Semi-implicit driven-surface contacts for the operator simplified mode.
 PlantMixerStops mixer_stops;bool plant_powered_mixer=false;bool plant_recover_particles=false;bool simplified_plant=false; PlantMixerDriveSettings mixer_drive;bool plant_powered_valves=false; PlantActuatorSettings wh_inlet_valve,rh_inlet_valve;PlantActuatorSettings small_valve,large_valve=PlantActuatorSettings::large();GranularBackend backend=GranularBackend::OpenCL;std::string cuda_ptx_file="SourceAssets/PowderCUDA/plant_sm89.ptx";unsigned plant_wall_mode=0;bool plant_boundary_audit=false;bool plant_triangle_fast=false;bool plant_threaded=false;bool plant=false;std::vector<Grain> plant_data;float cohesion_gamma_j_m2=0,wall_adhesion_gamma_j_m2=0;bool simple_box=false;bool coupled_air=false;GranularAir air;unsigned diagnostic_local_size=128;bool rotation=false;float rolling_friction=0;bool binary_materials=false;std::array<GranularMaterial,2> materials{};float cross_friction=.4f;unsigned count=30000,iterations=16;bool fast_bounds=true,profile=false,test_mixer=false,profile_split=false,candidates=false,candidate_reuse=false,candidate_audit=false,boundary_candidates=false,kernel_optimize=false;float candidate_skin_ratio=.5f;unsigned candidate_capacity=64;float radius=0,dt=.00025f,friction=.4f;
 bool dedicated_supply_drive=false; PlantActuatorSettings supply_drive;
 const PlantActuatorSettings& valve_drive_at(int gate) const {
  const auto phase=plant_data.at(gate+1).x;
  if(phase==0&&dedicated_supply_drive)return supply_drive;
  if(phase==3)return wh_inlet_valve;
  if(phase==4)return rh_inlet_valve;
  return plant_data.at(gate).w>.06f?large_valve:small_valve;
 }
 // Simplified powered plant only: 0 uniform, 1 closed suppliers, 2 all isolated contact islands.
 unsigned plant_local_step_level=2;
 bool plant_sparse_valves=true;
};
// Idealized braked feeder: finite distributed support and viscous resistance in an
// upstream control volume. Not a pressure setting, wall insertion, or particle reset.
struct PlantFeedBrake { Grain region{}; float response_time_s=.001f; bool enabled=false; }; // xy centre, z lower face, w radius
struct PlantWeighingLoad {
 bool supported=false,valid=false;
 double kg=0,window_seconds=0,sample_seconds=0;
};
struct GranularBoundarySample {Grain position,normal,velocity;unsigned plane_tests=0,rotor_tests=0;};
struct GranularCandidates {std::vector<std::vector<unsigned>> neighbors;unsigned overflow_particles=0;};
void validate_granular_initial(GranularConfig config,const std::vector<Grain>& positions);
// Explicit approximate position-contact solver; persistent IDs = vector indices.
// SI units; legacy equal spheres or opt-in binary mass-weighted spheres and rotation.
// Optional contact attraction in simple box only; no full Hertz-DMT/contact-force certification.
class GranularGPU {
public:
 explicit GranularGPU(GranularConfig config);
 GranularGPU(GranularConfig config,const std::vector<Grain>& positions,const std::vector<Grain>& velocities);~GranularGPU();
 GranularGPU(const GranularGPU&)=delete;GranularGPU& operator=(const GranularGPU&)=delete;
 void advance(unsigned steps,float rpm,bool gate_open);
 void update_plant_controls(const std::vector<Grain>&); // Only known gate/flow fields; geometry cannot be replaced.
 void update_plant_field(const std::vector<Grain>&);
 std::vector<PlantActuatorState> plant_valve_states();
 // Mean signed vertical grain reaction over physical time. One worker owns sampling.
 PlantWeighingLoad plant_weighing_load();
 void set_plant_valve_power(unsigned valve,float fraction);
 PlantMixerDriveState plant_mixer_state()const;
 void set_plant_mixer_power(float fraction);
 std::vector<Grain> plant_mixer_contact_snapshot(); // Diagnostic: accelerations followed by reaction ledgers.
 void set_plant_feed_brake(const PlantFeedBrake&, unsigned supplier=0);
 void set_gas_field(const GranularGasField&); // Required before coupled advance. Clears exchange ledger.
 GranularGasExchange gas_exchange(); // Same CIC weights for applied particle impulse and gas reaction.

 const std::vector<unsigned>& quarantined_particles() const;
 std::vector<Grain> snapshot();
 std::vector<Grain> velocity_snapshot();
 // Read-only diagnostic: evaluate the current plant field at the current particle positions.
 std::vector<Grain> plant_air_snapshot();
 std::vector<Grain> angular_velocity_snapshot();
 // Single-threaded owner API. One pending transfer; reset/destruction drain it safely.
 void request_snapshot();
 bool receive_snapshot(std::vector<Grain>& destination,bool wait=false);
 void set_state(const std::vector<Grain>& positions,const std::vector<Grain>& velocities);
 // Diagnostic only (<=4096 particles): rebuild and read the effective candidate sets.
 GranularCandidates inspect_candidates();
 // Isolated boundary evaluation; useful for comparing projection AND wall friction data.
 std::vector<GranularBoundarySample> inspect_boundaries(const std::vector<Grain>& points,float angle,bool gate=false,bool velocity_shell=false);
 std::array<std::uint64_t,4> plant_wall_stats(); // builds, reuses, overflows, exact-result hits
 std::array<std::uint64_t,3> plant_memory_bytes()const; // GPU plant total, acceleration addition, cache
 GranularTiming timing()const;double time()const;float radius()const;float angle()const;std::string device()const;
private:struct Impl;std::unique_ptr<Impl> p;
};
}
