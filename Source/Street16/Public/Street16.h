#pragma once

#include "Buildables/FGBuildable.h"
#include "FGRecipe.h"
#include "FGSchematic.h"
#include "Hologram/FGBuildableHologram.h"
#include "Module/GameWorldModule.h"
#include "Resources/FGBuildingDescriptor.h"
#include "Unlocks/FGUnlockRecipe.h"
#include "Street16.generated.h"

class UStaticMesh;
class UStaticMeshComponent;

// Strade a cui i pezzi di Street 16 si agganciano: le proprie e quelle di Street 32 (mod Strada32).
// Street 16 non dipende da Street 32 (scelta dell'utente): le classi di Street 32 si riconoscono dal nome
// e le loro estremità si leggono per riflessione (proprietà Ports dei prefabbricati, Route delle flessibili).
// Due estremità si agganciano solo se la strada ha la stessa larghezza: 16 m (Street 16) o 32 m (Street 32
// e l'estremità larga degli adattatori), così tra le due strade si passa sempre da un adattatore.
namespace Street16Roads
{
    constexpr double NarrowWidth = 1600.0;
    constexpr double WideWidth = 3200.0;

    bool IsRoad(const AActor* Actor);
    // Estremità nel sistema locale dell'attore; l'asse X locale di ognuna punta fuori dal pezzo.
    // Widths, se c'è, riceve la larghezza della strada a ogni estremità (cm), nello stesso ordine.
    bool GetPorts(const AActor* Actor, TArray<FTransform>& Ports, TArray<double>* Widths = nullptr);
    bool IsSameWidth(double First, double Second);
}

USTRUCT(BlueprintType)
struct FStreet16Clearance
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street 16")
    FVector Center = FVector::ZeroVector;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street 16")
    FVector HalfSize = FVector::OneVector;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Street 16")
    float Yaw = 0.0f;
};

UCLASS(Blueprintable)
class STREET16_API AStreet16Segment : public AFGBuildable
{
    GENERATED_BODY()

public:
    AStreet16Segment();
    virtual void PostInitializeComponents() override;
    virtual void GetClearanceData_Implementation(TArray<FFGClearanceData>& Data) const override;
    virtual bool ManagedByLightweightBuildableSubsystem() const override { return false; }

    UStaticMesh* GetRoadMesh() const { return RoadMesh; }
    virtual const TArray<FTransform>& GetPorts() const { return Ports; }
    // Larghezza della strada all'estremità Index (cm): PortWidths, altrimenti 16 m (prefabbricati e flessibili).
    double GetPortWidth(int32 Index) const;

protected:
    UPROPERTY(EditDefaultsOnly, Category="Street 16")
    TObjectPtr<UStaticMesh> RoadMesh;

    // Positions are on the driving surface. Each local X axis points out of the piece.
    UPROPERTY(EditDefaultsOnly, Category="Street 16")
    TArray<FTransform> Ports;

    // Road width at each port, in the same order as Ports (cm). 32 m at the wide end of the adapters.
    UPROPERTY(EditDefaultsOnly, Category="Street 16")
    TArray<float> PortWidths;

    UPROPERTY(EditDefaultsOnly, Category="Street 16")
    TArray<FStreet16Clearance> DeckClearance;

private:
    UPROPERTY()
    TObjectPtr<UStaticMeshComponent> Deck;
};

UCLASS()
class STREET16_API AStreet16Hologram : public AFGBuildableHologram
{
    GENERATED_BODY()

public:
    AStreet16Hologram();
    virtual void BeginPlay() override;
    virtual bool IsValidHitResult(const FHitResult& Hit) const override;
    virtual bool TrySnapToActor(const FHitResult& Hit) override;
    virtual void ScrollRotate(int32 Delta, int32 Step) override;
    virtual void SetHologramLocationAndRotation(const FHitResult& Hit) override;
    virtual void CheckValidFloor() override;
    virtual void GetClearanceData(TArray<const FFGClearanceData*>& Data) const override;
    virtual bool CanNudgeHologram() const override { return false; }

protected:
    virtual int32 GetRotationStep() const override { return 90; }
    virtual void SetMaterialState(EHologramMaterialState State) override;
    virtual USceneComponent* SetupComponent(USceneComponent* Parent, UActorComponent* Template,
        const FName& Name, const FName& Socket) override;

private:
    const AStreet16Segment* GetRoadDefaults() const;

    UPROPERTY()
    TObjectPtr<UStaticMeshComponent> Preview;

    TArray<FFGClearanceData> RoadClearance;
    int32 SelectedPort = 0;
    bool bAcceptableSurface = true;
};

UCLASS(Blueprintable)
class STREET16_API UStreet16Descriptor : public UFGBuildingDescriptor
{
    GENERATED_BODY()
};

UCLASS(Blueprintable)
class STREET16_API UStreet16Recipe : public UFGRecipe
{
    GENERATED_BODY()
};

UCLASS()
class STREET16_API UStreet16RecipeUnlock : public UFGUnlockRecipe
{
    GENERATED_BODY()

public:
    void SetRecipes(const TArray<TSubclassOf<UFGRecipe>>& Recipes) { mRecipes = Recipes; }
};

UCLASS(Blueprintable)
class STREET16_API UStreet16Schematic : public UFGSchematic
{
    GENERATED_BODY()

public:
    UStreet16Schematic();
    void InitializeUnlock();
    const TArray<TSubclassOf<UFGRecipe>>& GetRoadRecipes() const { return RoadRecipes; }
    const TArray<TSubclassOf<UFGRecipe>>& GetRetiredRecipes() const { return RetiredRecipes; }

protected:
    UPROPERTY(EditDefaultsOnly, Category="Street 16")
    TArray<TSubclassOf<UFGRecipe>> RoadRecipes;

    UPROPERTY(EditDefaultsOnly, Category="Street 16")
    TArray<TSubclassOf<UFGRecipe>> RetiredRecipes;

private:
    UPROPERTY(Instanced)
    TObjectPtr<UStreet16RecipeUnlock> RoadUnlock;
};

UCLASS(Abstract, Blueprintable)
class STREET16_API UStreet16WorldModule : public UGameWorldModule
{
    GENERATED_BODY()

public:
    UStreet16WorldModule();
    virtual void DispatchLifecycleEvent(ELifecyclePhase Phase) override;
};
