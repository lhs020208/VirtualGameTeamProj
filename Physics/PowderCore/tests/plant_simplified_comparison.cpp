#include "powder/plant_charge.hpp"
#include "powder/plant_pressure.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>
#ifdef _MSC_VER
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#endif

namespace {
using Clock = std::chrono::steady_clock;
constexpr unsigned particle_count = 20000;
constexpr float radius = .002f;

powder::PlantCharge make_charge(const std::string& root, const std::vector<powder::Grain>& data,
                                const std::vector<powder::PlantRoute>& routes) {
    std::ifstream file(root + "/test_charge.csv");
    std::string line;
    std::getline(file, line);
    std::vector<powder::Grain> initial;
    std::vector<int> suppliers;
    while (std::getline(file, line)) {
        std::replace(line.begin(), line.end(), ',', ' ');
        std::istringstream row(line);
        unsigned id, type;
        std::string supplier;
        float x, y, z, r, density;
        if (!(row >> id >> type >> supplier >> x >> y >> z >> r >> density) ||
            id != initial.size() || std::abs(r-radius) > 1.e-8f || density != 1200)
            throw std::runtime_error("invalid plant charge");
        initial.push_back({x, y, z, float(type)});
        suppliers.push_back(supplier.back()-'A');
    }
    return powder::resize_plant_charge(data, routes, initial, suppliers, {10000,10000,0,0,0,0}, radius);
}
// Hot transfer benchmark. Bring the real powered disc to its stop before starting
// the sample, then reuse the original charge so each mode starts at the same aperture.
void pressure_trial(powder::GranularGPU& gpu,const powder::GranularConfig& c,const powder::PlantCharge& charge,
                    std::vector<powder::Grain>& d,const std::vector<powder::PlantRoute>& routes,const std::string& path){
    auto gates=powder::plant_supplier_gates(d);
    const float wh_floor=d[powder::plant_weighing_gate(d)].z;
    auto controls=[&](double pa){
        powder::plant_set_regulated_pressures(d,routes,{pa,0.,0.},1,1,false,false,false);
        gpu.update_plant_controls(d);
    };
    auto paced=[](auto start){
        auto elapsed=Clock::now()-start;
        std::this_thread::sleep_until(start+std::chrono::duration_cast<Clock::duration>(elapsed/.65));
    };
    controls(0);
    for(int i=0;i<1625 && !gpu.plant_valve_states()[0].open();++i){
        auto begin=Clock::now();gpu.advance(16,0,false);paced(begin);
    }
    if(!gpu.plant_valve_states()[0].open())throw std::runtime_error("powered test valve did not open");
    gpu.set_state(charge.particles,std::vector<powder::Grain>(c.count));controls(500);
    std::vector<bool> passed(c.count);
    std::ofstream trace(path+".csv");trace<<"sim_s,wall_s,A_out,B_out,WH_count,WH_kg,WH_sample_s,A_angle_rad,B_angle_rad,B_normal_N\n";
    auto start=Clock::now();
    for(int i=1;i<=200;++i){
        auto begin=Clock::now();gpu.advance(16,0,false);
        auto load=gpu.plant_weighing_load();auto valves=gpu.plant_valve_states();
        if(i%5==0){
            auto p=gpu.snapshot();int discharged[2]{},in_wh=0;
            for(size_t id=0;id<p.size();++id){
                int src=charge.suppliers[id];auto q=p[id],g=d[gates[src]];
                if(!std::isfinite(q.x+q.y+q.z)||q.w!=charge.particles[id].w)throw std::runtime_error("invalid grain ID or position");
                if(q.z<g.z-g.w-radius)passed[id]=true;
                if(passed[id])++discharged[src];
                const double bore=q.z<.7?.022:(q.z<.95?.022+(q.z-.7)*(.35-.022)/.25:.35);
                if(q.z>=wh_floor && q.z<1.8 && q.x*q.x+q.y*q.y<=bore*bore)++in_wh;
            }
            if(discharged[1] || !valves[1].closed() || !valves[0].open())throw std::runtime_error("closed supplier leak or valve position changed");
            trace<<std::setprecision(10)<<gpu.time()<<','<<std::chrono::duration<double>(Clock::now()-start).count()<<','
                 <<discharged[0]<<','<<discharged[1]<<','<<in_wh<<','<<load.kg<<','<<load.sample_seconds<<','
                 <<valves[0].angle_rad<<','<<valves[1].angle_rad<<','<<valves[1].normal_n<<'\n';
        }
        paced(begin);
    }
    std::cout<<"physical_s="<<gpu.time()<<" wall_s="<<std::chrono::duration<double>(Clock::now()-start).count()<<std::endl;
    std::ofstream profile(path+".json");powder::write_granular_timing(profile,gpu.timing());
    if(!trace || !profile)throw std::runtime_error("could not write pressure benchmark");
}

// Track individual supplier IDs crossing the downstream face of their own gate.
void discharge(powder::GranularGPU& gpu, const powder::GranularConfig& c,
               std::vector<powder::Grain>& data, const std::vector<powder::PlantRoute>& routes,
               const powder::PlantCharge& charge, const std::string& output, bool capped) {
    const auto gates=powder::plant_supplier_gates(data);
    auto previous=charge.particles;
    const auto hopper_floor=data[powder::plant_weighing_gate(data)].z;
    const unsigned steps_per_sample=unsigned(std::lround(.04 / c.dt));
    std::vector<bool> passed(charge.particles.size()), cleared(charge.particles.size());
    std::ofstream trace(output + ".csv");
    if (!trace) throw std::runtime_error("could not open discharge trace");
    trace<<"sim_s,wall_s,angle_rad,closed,tripped,a_passed,b_passed,a_below,b_below,a_cleared,b_cleared,a_in_wh,b_in_wh,a_off_bore,b_off_bore,normal_n"<<std::endl;
    int cumulative[2]{}, downstream[2]{}, off_bore[2]{};
    const auto start=Clock::now();
    auto cap_deadline=start;
    for (unsigned sample=0; sample<=360; ++sample) {
        if (sample==0 || sample==8 || sample==180) {
            const bool open=sample==8;
            data[gates.front()+1].y=open ? 1.f : 0.f;
            powder::plant_set_regulated_pressures(data,routes,{0.,0.,0.},open?1u:0u,0,false,false,false);
            gpu.update_plant_controls(data);
        }
        auto pos=gpu.snapshot();
        if (pos.size()!=particle_count) throw std::runtime_error("unexpected particle count");
        int below[2]{}, in_hopper[2]{};
        for (unsigned i=0; i<pos.size(); ++i) {
            const int source=charge.suppliers[i];
            const auto& q=pos[i];
            if (!std::isfinite(q.x+q.y+q.z) || q.w!=charge.particles[i].w)
                throw std::runtime_error("invalid discharge particle");
            const auto& gate=data[gates[source]];
            const double plane=gate.z-gate.w-radius;
            if (q.z<plane && !cleared[i]) {
                const auto& prior=previous[i];
                if (prior.z<plane) throw std::runtime_error("initial charge below discharge plane");
                const double fraction=(prior.z-plane)/(prior.z-q.z);
                const double x=prior.x+fraction*(q.x-prior.x)-gate.x;
                const double y=prior.y+fraction*(q.y-prior.y)-gate.y;
                if (std::hypot(x,y)<=gate.w+radius) ++downstream[source];
                else ++off_bore[source];
                cleared[i]=true;
            }
            // WH101 centre ownership, as in FPlantTransferTelemetry::Classify.
            if (q.z>=hopper_floor && q.z<1.8f) {
                const double bore=q.z<.7?.022:(q.z<.95?.022+(q.z-.7)*(.35-.022)/.25:.35);
                if (double(q.x)*q.x+double(q.y)*q.y<=bore*bore) ++in_hopper[source];
            }
            if (q.z < gate.z - .005f) {
                ++below[source];
                if (!passed[i]) { passed[i]=true; ++cumulative[source]; }
            }
        }
        const auto valve=gpu.plant_valve_states().front();
        trace<<std::setprecision(10)<<gpu.time()<<','<<std::chrono::duration<double>(Clock::now()-start).count()
             <<','<<valve.angle_rad<<','<<valve.closed()<<','<<valve.tripped<<','<<cumulative[0]<<','<<cumulative[1]
             <<','<<below[0]<<','<<below[1]<<','<<downstream[0]<<','<<downstream[1]
             <<','<<in_hopper[0]<<','<<in_hopper[1]<<','<<off_bore[0]<<','<<off_bore[1]<<','<<valve.normal_n<<std::endl;
        if (!trace) throw std::runtime_error("could not write discharge trace");
        if (sample==360) break;
        previous.swap(pos);
        // Short bursts and a proportional idle window let other GPU workloads progress.
        for (unsigned i=0; i<steps_per_sample; ) {
            const unsigned n=std::min(c.simplified_plant?16u:64u,steps_per_sample-i);
            auto begin=Clock::now();
            gpu.advance(n,15,false);
            const auto solve_time=Clock::now()-begin;
            auto deadline=begin+std::chrono::duration_cast<Clock::duration>(solve_time/.65);
            if (capped) {
                cap_deadline=std::max(cap_deadline,begin-std::chrono::milliseconds(250));
                cap_deadline+=std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(n*double(c.dt)/.2));
                deadline=std::max(deadline,cap_deadline);
            }
            std::this_thread::sleep_until(deadline);
            i+=n;
        }
    }
}

}

int main(int argc, char** argv) {
#ifdef _MSC_VER
    struct TimerResolution {
        TimerResolution() { timeBeginPeriod(1); }
        ~TimerResolution() { timeEndPeriod(1); }
    } timer;
#endif
    try {
        if (argc != 5) throw std::runtime_error("usage: plant_simplified_comparison data formal|simplified|simplified-capped|uniform|closed|regions|runtime|runtime-uniform discharge|hopper|mixer|pipe-forward|pipe-reverse|pressure|isolated-pipe output-prefix");
        const std::string root=argv[1], mode=argv[2], scene=argv[3], output=argv[4];
        const bool capped=mode=="simplified-capped";
        const bool pressure=scene=="pressure",isolated=scene=="isolated-pipe";
        const bool runtime=mode=="runtime" || mode=="runtime-uniform";
        const bool uniform=mode=="uniform" || mode=="runtime-uniform",closed=mode=="closed",regions=mode=="regions";
        if (mode!="formal" && mode!="simplified" && !((pressure||isolated) && (uniform||closed||regions||runtime)) && !(capped && scene=="discharge")) throw std::runtime_error("invalid mode");
        const bool pipe=isolated || scene=="pipe-forward" || scene=="pipe-reverse";
        if (scene!="discharge" && scene!="hopper" && scene!="mixer" && !pipe && !pressure) throw std::runtime_error("invalid scene");
        auto data=powder::read_plant_data(root+"/runtime.plant");
        auto routes=powder::read_plant_routes(root+"/runtime.routes");
        auto charge=make_charge(root,data,routes);
        auto& points=charge.particles;
        if (scene=="mixer") {
            // Same local drop fixture as plant_revision1125_test; retain all other particles and IDs.
            for (int i=0;i<12;++i) points[i]={3.f+(i%3-1)*.006f,(i/3-1.5f)*.006f,1.25f,points[i].w};
            for (int i=0;i<24;++i) points[12+i]={2.32f+.125f*(i%12),i<12?-.2f:.2f,1.15f,points[12+i].w};
        }
        if (pipe) {
            // Place a small grid of real particles in a straight section of the pressure line.
            for (int i=0;i<16;++i)
                points[i]={2.3f+(i%4-1.5f)*.006f,(i/4-1.5f)*.006f,2.682f,points[i].w};
        }
        powder::GranularConfig c;
        c.plant=true; c.plant_threaded=true; c.kernel_optimize=true; c.plant_wall_mode=5;
        c.plant_powered_mixer=true; c.plant_powered_valves=true; c.plant_data=data;
        c.simplified_plant=mode!="formal";
        if(pressure||isolated){if(!c.simplified_plant)throw std::runtime_error("pressure comparison requires simplified mode");
            c.profile=!runtime;c.plant_local_step_level=uniform?0:(closed?1:2);c.plant_sparse_valves=mode=="simplified" || mode=="runtime";}
        c.count=particle_count; c.radius=radius;
        c.dt=c.simplified_plant?.0005f:.00001f; c.iterations=c.simplified_plant?2:8;
        std::vector<powder::Grain> velocities(particle_count);
        if(isolated)for(unsigned i=0;i<16;++i)velocities[i].x=4.f;
        powder::GranularGPU gpu(c,points,velocities);
        gpu.advance(16,0,false);
        gpu.set_state(points,velocities);
        for (int j=0;j<int(data[5].y);++j) {
            auto& gate=data[int(data[5].x)+2*j+1];
            gate.z=1; gate.y=0;
        }
        if(pressure){data[powder::plant_supplier_gates(data).front()+1].y=1;data[4].y=1;
            pressure_trial(gpu,c,charge,data,routes,output);return 0;}
        if (scene=="discharge") {
            data[4].y=1;
            discharge(gpu,c,data,routes,charge,output,capped);
            return 0;
        }
        data[powder::plant_supplier_gates(data).front()+1].y=isolated?0.f:1.f;
        data[4].y=1;
        if (pipe) {
            const double pressure=scene=="pipe-reverse"?-500.:500.;
            powder::plant_set_regulated_pressures(data,routes,{0.,pressure,0.},0,0,true,true,false);
        }
        gpu.update_plant_controls(data);
        const double duration=pipe?.12:(scene=="mixer"?.192:.8);
        const unsigned steps=unsigned(std::lround(duration/c.dt));
        auto start=Clock::now();
        for (unsigned i=0;i<steps;i+=16) {
            auto begin=Clock::now();
            gpu.advance(std::min(16u,steps-i),15,false);
            std::this_thread::sleep_for((Clock::now()-begin)*(.35/.65));
        }
        const double wall=std::chrono::duration<double>(Clock::now()-start).count();
        auto pos=gpu.snapshot(); auto vel=gpu.velocity_snapshot();
        for (unsigned i=0;i<particle_count;++i) {
            if (pos[i].w!=points[i].w || !std::isfinite(pos[i].x+pos[i].y+pos[i].z+vel[i].x+vel[i].y+vel[i].z))
                throw std::runtime_error("invalid particle result");
        }
        if (pipe) {
            const int direction=scene=="pipe-reverse"?-1:1;
            for (unsigned i=0;i<16;++i) {
                const auto& point=pos[i];
                if ((point.x-points[i].x)*direction<=0 || std::hypot(point.y,point.z-2.682f)>.061f)
                    throw std::runtime_error("pipe direction or confinement failed");
            }
        }
        std::ofstream binary(output+".bin",std::ios::binary);
        binary.write(reinterpret_cast<const char*>(&particle_count),sizeof(particle_count));
        binary.write(reinterpret_cast<const char*>(pos.data()),sizeof(pos[0])*pos.size());
        binary.write(reinterpret_cast<const char*>(vel.data()),sizeof(vel[0])*vel.size());
        const auto valve=gpu.plant_valve_states().front();
        std::ofstream report(output+".json");
        report<<std::setprecision(12)<<"{\"count\":"<<particle_count<<",\"sim_s\":"<<gpu.time()
              <<",\"wall_s\":"<<wall<<",\"rate\":"<<gpu.time()/wall<<",\"valve_angle_rad\":"<<valve.angle_rad
              <<",\"valve_normal_N\":"<<valve.normal_n<<",\"valve_penetration_m\":"<<valve.penetration_m
              <<",\"mixer_rpm\":"<<gpu.plant_mixer_state().rpm()<<"}\n";
        if (!binary || !report) throw std::runtime_error("could not write benchmark");
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<"\n";
        return 1;
    }
}
