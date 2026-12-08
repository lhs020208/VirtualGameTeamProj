#pragma once
#include "CoreMinimal.h"
#include "powder/plant.hpp"

// Two ordinary solver spheres, in A/B order after all counted powder grains.
namespace PlantForeignCharge {
constexpr float RadiusM = .020f;
constexpr int Count = 2;

inline TArray<FVector> Centres(const std::vector<powder::Grain>& points, size_t powderCount)
{
 TArray<FVector> centres;
 for (size_t i = powderCount; i < points.size(); ++i) {
  const auto& p = points[i];
  centres.Add(FVector(p.x, -p.y, p.z) * 100.);
 }
 return centres;
}

inline void Append(powder::GranularConfig& config, std::vector<powder::Grain>& points,
 const std::vector<powder::PlantRoute>& routes, const TArray<int32>& suppliers)
{
 const size_t powderCount = points.size();
 if (config.plant_particle_radii.empty()) config.plant_particle_radii.assign(powderCount, config.radius);
 const auto gates = powder::plant_supplier_gates(config.plant_data);
 int supplier = 0;
 for (const auto& route : routes) {
  if (route.phase != 0) continue;
  const auto gate = config.plant_data.at(gates.at(supplier));
  powder::Grain top{}, bottom{};
  double volume = 0;
  for (int k : route.cells) {
   auto a = config.plant_data[k], b = config.plant_data[k+1], m = config.plant_data[k+2];
   if (m.z != 0 || m.w != 0 || b.z <= gate.z || a.z <= b.z ||
       std::hypot(a.x-b.x,a.y-b.y) > 1e-5 || std::abs(a.w-b.w) > 1e-5) continue;
   const double v = a.w*a.w*(a.z-b.z);
   if (v > volume) { volume = v; top = a; bottom = b; }
  }
  if (volume <= 0 || top.w <= RadiusM) throw std::runtime_error("no supply barrel for 40 mm sphere");
  const double clearance = RadiusM + .001;
  double z = gate.z + clearance;
  for (size_t i = 0; i < powderCount; ++i)
   if (suppliers[int32(i)] == supplier)
    z = FMath::Max(z, points[i].z + config.plant_particle_radii[i] + clearance);

  // A cone must fit the sphere even at its lowest point. Otherwise use the barrel.
  bool fits = false;
  for (int k : route.cells) {
   auto a = config.plant_data[k], b = config.plant_data[k+1], m = config.plant_data[k+2];
   if (m.z != 0 || m.w != 0 || a.z <= b.z || std::hypot(a.x-top.x,a.y-top.y) > 1e-5 ||
       std::hypot(b.x-top.x,b.y-top.y) > 1e-5 || z-clearance < b.z || z+clearance > a.z) continue;
   const double taper = (a.w-b.w)/(a.z-b.z);
   const double lower = b.w+(z-clearance-b.z)*taper, upper = b.w+(z+clearance-b.z)*taper;
   if (FMath::Min(lower,upper) > clearance) { fits = true; break; }
  }
  if (!fits) z = FMath::Max(z, bottom.z+clearance);
  if (z+clearance >= top.z) throw std::runtime_error("no headspace for 40 mm sphere");
  points.push_back({top.x,top.y,float(z),float(supplier)});
  config.plant_particle_radii.push_back(RadiusM);
  if (++supplier == Count) break;
 }
 if (supplier != Count) throw std::runtime_error("sphere charge requires supply A and B");
 config.radius = std::max(config.radius, RadiusM);
 config.count = unsigned(points.size());
 config.plant_large_spheres = Count;
}
}
