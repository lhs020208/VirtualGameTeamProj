#pragma once
#include "CoreMinimal.h"
#include "PlantSimulationMode.generated.h"

UENUM(BlueprintType)
enum class EPlantForeignCharge : uint8
{
    None,
    Spheres40mmAB
};

/** Operator choice, independent of legacy demo and CUDA backend settings. */
UENUM(BlueprintType)
enum class EPlantSimulationMode : uint8
{
    Formal UMETA(DisplayName="정식 시뮬레이션 (OpenCL)"),
    Simplified UMETA(DisplayName="간이 시뮬레이션")
};
