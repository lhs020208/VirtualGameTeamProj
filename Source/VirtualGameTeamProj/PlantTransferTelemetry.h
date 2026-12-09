#pragma once

#include "PlantSimulationSnapshot.h"
#include "powder/plant.hpp"

enum class EPlantMassRegion : uint8 { Outside, Weighing, Pipe, Receiver, Invalid };

/** Worker-owned observer. No writes to particles, geometry, flow, valves or the GPU. */
class FPlantTransferTelemetry
{
public:
    FPlantTransferTelemetry(const powder::GranularConfig& Config, const std::vector<powder::PlantRoute>& Routes,
        const FPlantTransferSettings& Settings);
    EPlantMassRegion Classify(const powder::Grain& Position) const;
    void ResetConnection(int64 Connection);
    // Must be called on a synchronous GPU snapshot BEFORE applying closed -> open.
    void Begin(const std::vector<powder::Grain>& Positions, double Time, int64 Revision, bool ReceiverOpen);
    void Observe(const std::vector<powder::Grain>& Positions, double Time, bool OutletOpen, bool ReceiverOpen);
    void ReceiverDischarging();
    void Publish(FPlantSimulationSnapshot& Snapshot) const;
    // Separate physical inventories from the IDs an automatic transfer must still deliver.
    enum class ELeg : uint8 { None, Supply, Receiver, Mixer };
    bool MovingToReceiver(int32 Id) const {return Transfer.State==EPlantTransferState::Moving&&Membership.IsValidIndex(Id)&&Membership[Id]==1;}
    bool Excluded(int32 Id) const {return Disposition.IsValidIndex(Id)&&Disposition[Id]!=0;}
    bool Quarantined(int32 Id) const {return Disposition.IsValidIndex(Id)&&Disposition[Id]==2;}
    void Quarantine(int32 Id);
    void TrackMotion(int32 Id,const powder::Grain& P,double Time,ELeg Leg);
    void ResetMotion();
    int32 StrandedCount=0,QuarantinedCount=0;
    double ParticleMassKg = 0;
    TArray<double> SupplierMassKg;
    double ForId(int32 Id) const {return IdMassKg.IsValidIndex(Id)?IdMassKg[Id]:ParticleMassKg;}
    double ForSource(int32 Source) const {return SupplierMassKg.IsValidIndex(Source)?SupplierMassKg[Source]:ParticleMassKg;}
private:
    struct FMotion {FVector3d Anchor=FVector3d::ZeroVector;double Since=0;ELeg Leg=ELeg::None;};
    TArray<FMotion> Motion;
    TArray<uint8> Disposition;
    TArray<double> IdMassKg;
    int32 RegionCounts[3]{};
private:
    struct FTube { FVector3d A, B; double RA, RB; };
    TArray<FTube> Pipes;
    FBox3d PipeBounds{ForceInit};
    double WeighingGateZ = .6, ReceiverGateZ = 2.16;
    bool LowPolyReceiver = false;
    powder::Grain ReceiverInletEnd{2.77f,0,2.682f,.061f};
    size_t ParticleCount = 0;
    FString GeometryError;
    TArray<EPlantMassRegion> Regions;
    TArray<uint8> Membership; // 1 = this transfer; 2 = pre-existing receiver inventory.
    TArray<uint8> AdditionalSeen; // Sticky unique inflow IDs; recrossings never inflate the diagnostic count.
    FPlantMassValue Weighing, Pipe, Receiver;
    FPlantTransferSnapshot Transfer;
    FPlantTransferSettings Criteria;
    int64 NextId = 0;
    double StableSince = -1, LastTime = -1;
    bool Collect(const std::vector<powder::Grain>& Positions);
    void Indeterminate(const FString& Reason);
};
