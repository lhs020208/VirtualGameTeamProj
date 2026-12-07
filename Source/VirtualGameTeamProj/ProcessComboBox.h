#pragma once

#include "Components/ComboBoxString.h"
#include "ProcessComboBox.generated.h"

// Shared by the process diagram, equipment controls and recipe editor.
UCLASS()
class UProcessComboBox : public UComboBoxString
{
    GENERATED_BODY()

public:
    UProcessComboBox(const FObjectInitializer& ObjectInitializer);
};
