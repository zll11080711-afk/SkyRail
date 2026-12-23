#pragma once
#include "CoreMinimal.h"

class ASkyRailTerminal;
class AFGLocomotive;
class AFGTrainStationIdentifier;
namespace SkyRailPlan { struct Flight; }

namespace SkyRailRouting
{
    void Install();
    // Recheck the downstream route on arrival, even after loading a save.
    ASkyRailTerminal* ExitFor(ASkyRailTerminal* Here,AFGLocomotive* Engine,
        AFGTrainStationIdentifier* Destination,SkyRailPlan::Flight& Flight,FString& Why);
}
