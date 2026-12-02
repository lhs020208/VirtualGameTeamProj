#include "powder/plant_pressure.hpp"
#include <cmath>
#include <iostream>

namespace {
void check(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

powder::PlantWeighingLoad sample(powder::GranularGPU& gpu) {
    for (int i = 0; i < 8; ++i) gpu.advance(64, 0, false);
    return gpu.plant_weighing_load();
}
}

int main(int argc, char** argv) {
    try {
        check(argc == 2, "expected plant data directory");
        const std::string directory = argv[1];
        powder::GranularConfig config;
        config.plant = config.plant_threaded = config.kernel_optimize = true;
        config.plant_wall_mode = 5;
        config.plant_data = powder::read_plant_data(directory + "/runtime.plant");
        const auto routes = powder::read_plant_routes(directory + "/runtime.routes");
        config.radius = .002f;
        config.dt = .0001f;
        config.iterations = 4;
        const double grain_mass = 4.188790204786391 * std::pow(double(config.radius), 3) * config.plant_data[1].w;

        config.count = 0;
        powder::GranularGPU empty(config, {}, {});
        check(empty.plant_weighing_load().valid && empty.plant_weighing_load().kg == 0, "empty hopper tare");

        // Two grains land on one another above the WH discharge disc. The third rests in the downstream U-pipe.
        std::vector<powder::Grain> initial{{0,0,.68f,0},{0,0,.685f,1},{.35f,0,.37f,0}};
        const std::vector<powder::Grain> velocities(initial.size());
        config.count = unsigned(initial.size());
        for (bool powered : {false, true}) {
            config.plant_powered_valves = config.plant_powered_mixer = config.simplified_plant = powered;
            powder::plant_set_regulated_pressures(config.plant_data, routes, {}, 0, 0, false, false, false);
            powder::GranularGPU gpu(config, initial, velocities);
            check(!gpu.plant_weighing_load().valid, "initial nonempty reading should wait for a sample");
            const auto air = sample(gpu);
            check(air.valid && std::abs(air.kg) < grain_mass * .001, "airborne or pipe grains weighed on hopper");
            double peak = 0;
            powder::PlantWeighingLoad stable;
            for (int i = 0; i < 8; ++i) {
                stable = sample(gpu);
                peak = std::max(peak,stable.kg / grain_mass);
            }
            std::cout << "powered=" << powered << " freefall=" << air.kg / grain_mass << " impact_peak=" << peak
                      << " settled_pair=" << stable.kg / grain_mass << " grain masses" << std::endl;
            check(peak > 2.1, "missing landing impulse");
            check(stable.valid && std::abs(stable.kg / grain_mass - 2) < .1, "two supported grains and one in U-pipe");

            if (!powered) {
                powder::plant_set_regulated_pressures(config.plant_data, routes, {}, 0, 0, true, true, false);
                gpu.update_plant_field(config.plant_data);
                sample(gpu); sample(gpu);
                check(std::abs(sample(gpu).kg) < grain_mass * .05, "discharged grains still weigh on hopper");
            }
            // The lid is carried by the cell even outside the inventory counting volume.
            // Both other grains are now carried by the downstream pipe.
            gpu.set_state({{-.25f,.1f,1.84f,0},{.35f,0,.37f,0},{.29f,0,.37f,1}}, velocities);
            check(!gpu.plant_weighing_load().valid, "reset retained old reaction");
            for (int i = 0; i < 5; ++i) stable = sample(gpu);
            std::cout << "supported_by_lid=" << stable.kg / grain_mass << " grain masses" << std::endl;
            check(stable.valid && std::abs(stable.kg / grain_mass - 1) < .05, "one grain on tagged stationary shell");
        }
        // Both grains rest on the weighed lid. With the same density the
        // smaller grain contributes one eighth of the larger grain's load.
        const std::vector<powder::Grain> lid_grains{{-.25f, .1f, 1.84f, 0}, {-.23f, .1f, 1.84f, 1}};
        config.count = unsigned(lid_grains.size());
        config.plant_particle_radii = {config.radius, config.radius * .5f};
        config.plant_local_step_level = 2;
        powder::GranularGPU mixed(config, lid_grains, std::vector<powder::Grain>(config.count));
        powder::PlantWeighingLoad mixed_load;
        for (int i = 0; i < 6; ++i) mixed_load = sample(mixed);
        const auto state = mixed.snapshot();
        check(state[0].w == 0 && state[1].w == 1, "mixed radii changed species");
        std::cout << "supported_mixed_pair=" << mixed_load.kg / grain_mass << " large grain masses" << std::endl;
        check(mixed_load.valid && std::abs(mixed_load.kg / grain_mass - 1.125) < .06, "mixed radii load-cell mass");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
