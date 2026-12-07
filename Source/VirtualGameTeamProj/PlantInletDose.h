#pragma once

#include "PlantSupplyABatch.h"
#include "powder/plant_pressure.hpp"

// Observer owned by the solver thread. Only the returned close decision can change a drive target.
class FPlantInletDose
{
public:
    void Sync(const FPlantInletDoseTarget& Target, int64 Connection, int64 RecoveryTicket);
    void Observe(const powder::GranularConfig& Config, int Gate, double Flow,
        const powder::PlantPressureState& Pressure, const powder::PlantActuatorState& Supply,
        const powder::PlantActuatorState& Inlet, const powder::PlantWeighingLoad& Load, double Time,
        FPlantSupplyABatch& Batch, const FPlantTransferTelemetry& Mass,
        const FPlantFeedPreparation& Preparation, const FPlantTransferSettings& Criteria,
        const std::vector<powder::Grain>& Points, const std::vector<powder::Grain>& Velocities, bool MayClose, bool TraceSupplyClose=false);
    bool Current(int64 Capture,int32 Supplier) const {return Capture>0&&Scope.Capture==Capture&&Scope.Supplier==Supplier;}
    bool Closing=false, Fault=false, LoadReady=false;
    double PairedTime=-1;
    FString Reason;
private:
    struct FResidence { FVector3d Anchor; double Since; };
    TMap<int32,FResidence> Residence;
    TArray<int32> AtRequest, PreviousPassed;
    FPlantInletDoseTarget Scope;
    int64 ConnectionId=0, Ticket=0, StableSet=-1;
    double ArmedSeconds=-1, StableSince=-1, LastLoad=0, LastReport=-1;
    TOptional<double> LastSupplyPa;
    double LastWHPa=0,LastDrivingPa=0;
    bool LoggedSeat=false;
};
