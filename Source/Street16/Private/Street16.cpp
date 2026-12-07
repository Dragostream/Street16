#include "Street16.h"

#include "Buildables/FGBuildableFoundation.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "FGConstructDisqualifier.h"
#include "FGRecipeManager.h"
#include "FGSchematicManager.h"
#include "Materials/MaterialInstance.h"
#include "Modules/ModuleManager.h"
#include "UObject/UnrealType.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, Street16)

namespace
{
    constexpr double FoundationSize = 800.0;
    constexpr double MaxSnapDistance = 1800.0;
    constexpr double FreePlacementLift = 2.0;
    const FName DeckName(TEXT("Street16Deck"));

    // Classi native di Street 32 (modulo Strada32), riconosciute dal nome anche nei Blueprint derivati.
    const FName Street32SegmentClass(TEXT("Strada32Segment"));
    const FName Street32FlexibleClass(TEXT("Strada32Flexible"));
    constexpr double Street32MinimumLength = 800.0;   // tratto flessibile valido: almeno 8 m in pianta
    constexpr double Street32MaximumLength = 100000.0; // e al massimo 1 km tra le estremità

    bool HasClassNamed(const AActor* Actor, const FName ClassName)
    {
        for (const UClass* Class = Actor ? Actor->GetClass() : nullptr; Class; Class = Class->GetSuperClass())
        {
            if (Class->GetFName() == ClassName)
            {
                return true;
            }
        }
        return false;
    }

    // Estremità dei pezzi di Street 32, lette per riflessione.
    bool GetStreet32Ports(const AActor* Actor, TArray<FTransform>& Ports)
    {
        const UClass* Class = Actor->GetClass();
        if (HasClassNamed(Actor, Street32FlexibleClass))
        {
            // Come AStrada32Flexible::RebuildRoute: partenza nell'origine verso -X, arrivo in Route.End con Route.EndYaw.
            const FStructProperty* RouteProperty = FindFProperty<FStructProperty>(Class, TEXT("Route"));
            const FStructProperty* EndProperty = RouteProperty
                ? FindFProperty<FStructProperty>(RouteProperty->Struct, TEXT("End")) : nullptr;
            const FFloatProperty* YawProperty = RouteProperty
                ? FindFProperty<FFloatProperty>(RouteProperty->Struct, TEXT("EndYaw")) : nullptr;
            if (!EndProperty || !YawProperty || EndProperty->Struct != TBaseStructure<FVector>::Get())
            {
                return false;
            }
            const void* Route = RouteProperty->ContainerPtrToValuePtr<void>(Actor);
            const FVector End = *EndProperty->ContainerPtrToValuePtr<FVector>(Route);
            const float Yaw = YawProperty->GetPropertyValue_InContainer(Route);
            // Gli stessi limiti di base di FStrada32Route::IsValid (8 m in pianta, 1 km, uscita entro ±120°).
            if (End.ContainsNaN() || !FMath::IsFinite(Yaw) || End.Size2D() < Street32MinimumLength ||
                End.Size() > Street32MaximumLength || End.X <= 0.0 || FMath::Abs(Yaw) > 120.0f)
            {
                return false;
            }
            Ports.Emplace(FRotator(0.0, 180.0, 0.0), FVector::ZeroVector);
            Ports.Emplace(FRotator(0.0, Yaw, 0.0), End);
            return true;
        }
        // Prefabbricati di Street 32: estremità nella proprietà Ports (TArray<FTransform>) di AStrada32Segment.
        const FArrayProperty* PortsProperty = FindFProperty<FArrayProperty>(Class, TEXT("Ports"));
        const FStructProperty* Inner = PortsProperty ? CastField<FStructProperty>(PortsProperty->Inner) : nullptr;
        if (!Inner || Inner->Struct != TBaseStructure<FTransform>::Get())
        {
            return false;
        }
        FScriptArrayHelper Array(PortsProperty, PortsProperty->ContainerPtrToValuePtr<void>(Actor));
        for (int32 Index = 0; Index < Array.Num(); ++Index)
        {
            Ports.Add(*reinterpret_cast<const FTransform*>(Array.GetRawPtr(Index)));
        }
        return !Ports.IsEmpty();
    }
}

bool Street16Roads::IsRoad(const AActor* Actor)
{
    return Cast<AStreet16Segment>(Actor) || HasClassNamed(Actor, Street32SegmentClass);
}

bool Street16Roads::IsSameWidth(double First, double Second)
{
    return FMath::Abs(First - Second) < 1.0;
}

bool Street16Roads::GetPorts(const AActor* Actor, TArray<FTransform>& Ports, TArray<double>* Widths)
{
    Ports.Reset();
    if (Widths)
    {
        Widths->Reset();
    }
    if (const AStreet16Segment* Road = Cast<AStreet16Segment>(Actor))
    {
        Ports = Road->GetPorts();
        if (Widths)
        {
            for (int32 Index = 0; Index < Ports.Num(); ++Index)
            {
                Widths->Add(Road->GetPortWidth(Index));
            }
        }
        return !Ports.IsEmpty();
    }
    if (!HasClassNamed(Actor, Street32SegmentClass) || !GetStreet32Ports(Actor, Ports))
    {
        return false;
    }
    if (Widths)
    {
        Widths->Init(WideWidth, Ports.Num()); // tutte le estremità di Street 32 sono larghe 32 m
    }
    return true;
}

AStreet16Segment::AStreet16Segment()
{
    Deck = CreateDefaultSubobject<UStaticMeshComponent>(DeckName);
    SetRootComponent(Deck);
    Deck->SetMobility(EComponentMobility::Movable);
    Deck->SetCollisionProfileName(TEXT("BlockAll"));
    Deck->SetGenerateOverlapEvents(false);
    PrimaryActorTick.bCanEverTick = false;
    mHologramClass = AStreet16Hologram::StaticClass();
    mSkipBuildEffect = true;
    mAllowColoring = false;
    mAllowPatterning = false;
    mShouldApplyCustomizationData = false;
    mIsConsideredForBaseWeightValue = 0.0f;
}

void AStreet16Segment::PostInitializeComponents()
{
    Deck->SetStaticMesh(RoadMesh);
    Super::PostInitializeComponents();
}

double AStreet16Segment::GetPortWidth(int32 Index) const
{
    return PortWidths.IsValidIndex(Index) && PortWidths[Index] > 0.0f
        ? static_cast<double>(PortWidths[Index]) : Street16Roads::NarrowWidth;
}

void AStreet16Segment::GetClearanceData_Implementation(TArray<FFGClearanceData>& Data) const
{
    Super::GetClearanceData_Implementation(Data);
    for (const FStreet16Clearance& Box : DeckClearance)
    {
        FFGClearanceData& Clearance = Data.AddDefaulted_GetRef();
        Clearance.ClearanceBox = FBox(-Box.HalfSize, Box.HalfSize);
        Clearance.RelativeTransform = FTransform(FRotator(0.0, Box.Yaw, 0.0), Box.Center);
    }
}

AStreet16Hologram::AStreet16Hologram()
{
    Preview = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Street16Preview"));
    if (GetRootComponent())
    {
        Preview->SetupAttachment(GetRootComponent());
    }
    else
    {
        SetRootComponent(Preview);
    }
    Preview->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Preview->SetCastShadow(false);
    Preview->SetRenderCustomDepth(true);
    mSuppressBuildEffect = true;
    mMaxPlacementFloorAngle = 22.0f;
}

const AStreet16Segment* AStreet16Hologram::GetRoadDefaults() const
{
    const TSubclassOf<AActor> BuildClass = GetBuildClass();
    return BuildClass ? Cast<AStreet16Segment>(BuildClass->GetDefaultObject()) : nullptr;
}

void AStreet16Hologram::BeginPlay()
{
    if (const AStreet16Segment* Road = GetRoadDefaults())
    {
        Preview->SetStaticMesh(Road->GetRoadMesh());
        Road->GetClearanceData_Implementation(RoadClearance);
    }
    Super::BeginPlay();
    SetMaterialState(GetHologramMaterialState());
}

USceneComponent* AStreet16Hologram::SetupComponent(USceneComponent* Parent, UActorComponent* Template,
    const FName& Name, const FName& Socket)
{
    return Name == DeckName ? nullptr : Super::SetupComponent(Parent, Template, Name, Socket);
}

void AStreet16Hologram::SetMaterialState(EHologramMaterialState State)
{
    Super::SetMaterialState(State);
    Preview->SetCustomDepthStencilValue(GetStencilForHologramMaterialState(State));
    UMaterialInterface* Material = State == EHologramMaterialState::HMS_ERROR
        ? mInvalidPlacementMaterial.Get()
        : mValidPlacementMaterial.Get();
    if (Material)
    {
        for (int32 Slot = 0; Slot < Preview->GetNumMaterials(); ++Slot)
        {
            Preview->SetMaterial(Slot, Material);
        }
    }
}

bool AStreet16Hologram::IsValidHitResult(const FHitResult& Hit) const
{
    return (Hit.bBlockingHit && Street16Roads::IsRoad(Hit.GetActor()))
        || Super::IsValidHitResult(Hit);
}

void AStreet16Hologram::ScrollRotate(int32 Delta, int32 Step)
{
    const AStreet16Segment* Road = GetRoadDefaults();
    if (mSnappedBuilding && Road && !Road->GetPorts().IsEmpty())
    {
        const int32 Count = Road->GetPorts().Num();
        SelectedPort = ((SelectedPort + Delta) % Count + Count) % Count;
        return;
    }
    Super::ScrollRotate(Delta, Step);
}

bool AStreet16Hologram::TrySnapToActor(const FHitResult& Hit)
{
    mSnappedBuilding = nullptr;
    const AStreet16Segment* Defaults = GetRoadDefaults();
    // Si aggancia alle estremità di Street 16 e di Street 32, ma solo tra estremità della stessa larghezza:
    // un pezzo da 16 m non si attacca a un'estremità da 32 m (lì va un adattatore) e viceversa.
    AFGBuildable* Target = Cast<AFGBuildable>(Hit.GetActor());
    TArray<FTransform> TargetPorts;
    TArray<double> TargetWidths;
    if (!Target || !Defaults || Defaults->GetPorts().IsEmpty()
        || !Street16Roads::GetPorts(Target, TargetPorts, &TargetWidths))
    {
        return false;
    }

    // Estremità di questo pezzo larghe Width, nell'ordine in cui la rotella le propone.
    const TArray<FTransform>& Ports = Defaults->GetPorts();
    const auto PortsWithWidth = [Defaults, &Ports](double Width)
    {
        TArray<int32> Matching;
        for (int32 Index = 0; Index < Ports.Num(); ++Index)
        {
            if (Street16Roads::IsSameWidth(Defaults->GetPortWidth(Index), Width))
            {
                Matching.Add(Index);
            }
        }
        return Matching;
    };

    // L'estremità mirata è la più vicina, di qualunque larghezza: se questo pezzo non ne ha una uguale l'aggancio
    // si rifiuta (ologramma rosso), invece di saltare a un'altra estremità vicina, come il lato stretto di un
    // adattatore corto.
    int32 Closest = INDEX_NONE;
    double ClosestSquared = FMath::Square(MaxSnapDistance);
    for (int32 Index = 0; Index < TargetPorts.Num(); ++Index)
    {
        const FVector Location = Target->GetActorTransform().TransformPosition(TargetPorts[Index].GetLocation());
        const double DistanceSquared = FVector::DistSquared(Hit.ImpactPoint, Location);
        if (DistanceSquared < ClosestSquared)
        {
            Closest = Index;
            ClosestSquared = DistanceSquared;
        }
    }
    if (Closest == INDEX_NONE)
    {
        return false;
    }

    const TArray<int32> Matching = PortsWithWidth(TargetWidths[Closest]);
    if (Matching.IsEmpty())
    {
        return false;
    }
    const FTransform& LocalPort = Ports[Matching[SelectedPort % Matching.Num()]];
    const FTransform WorldPort = TargetPorts[Closest] * Target->GetActorTransform();
    const double Yaw = WorldPort.Rotator().Yaw + 180.0 - LocalPort.Rotator().Yaw;
    const FRotator Rotation(0.0, Yaw, 0.0);
    const FVector Origin = WorldPort.GetLocation() - Rotation.RotateVector(LocalPort.GetLocation());
    SetActorLocationAndRotation(Origin, Rotation);
    mSnappedBuilding = Target;
    bAcceptableSurface = true;
    return true;
}

void AStreet16Hologram::SetHologramLocationAndRotation(const FHitResult& Hit)
{
    const AFGBuildableFoundation* Foundation = Cast<AFGBuildableFoundation>(Hit.GetActor());
    bAcceptableSurface = !Street16Roads::IsRoad(Hit.GetActor()) && Hit.ImpactNormal.Z >= GetMinPlacementFloorZ();
    FVector Origin = Hit.ImpactPoint + FVector(0.0, 0.0, FreePlacementLift);
    double BaseYaw = 0.0;
    if (Foundation)
    {
        const FTransform FoundationTransform = Foundation->GetActorTransform();
        FVector Local = FoundationTransform.InverseTransformPosition(Hit.ImpactPoint);
        Local.X = FMath::GridSnap(Local.X - FoundationSize / 2.0, FoundationSize) + FoundationSize / 2.0;
        Local.Y = FMath::GridSnap(Local.Y - FoundationSize / 2.0, FoundationSize) + FoundationSize / 2.0;
        Origin = FoundationTransform.TransformPosition(Local) + FVector(0.0, 0.0, FreePlacementLift);
        BaseYaw = Foundation->GetActorRotation().Yaw;
    }
    SetActorLocationAndRotation(Origin, FRotator(0.0, ApplyScrollRotationTo(BaseYaw), 0.0));
}

void AStreet16Hologram::CheckValidFloor()
{
    if (!bAcceptableSurface)
    {
        AddConstructDisqualifier(UFGCDInvalidPlacement::StaticClass());
    }
}

void AStreet16Hologram::GetClearanceData(TArray<const FFGClearanceData*>& Data) const
{
    for (const FFGClearanceData& Clearance : RoadClearance)
    {
        Data.Add(&Clearance);
    }
}

UStreet16Schematic::UStreet16Schematic()
{
    mType = ESchematicType::EST_Milestone;
    mTechTier = 2;
    mTimeToComplete = 1.0f;
    RoadUnlock = CreateDefaultSubobject<UStreet16RecipeUnlock>(TEXT("RoadUnlock"));
    mUnlocks.Add(RoadUnlock);
}

void UStreet16Schematic::InitializeUnlock()
{
    RoadUnlock->SetRecipes(RoadRecipes);
}

UStreet16WorldModule::UStreet16WorldModule()
{
    bRootModule = true;
}

void UStreet16WorldModule::DispatchLifecycleEvent(ELifecyclePhase Phase)
{
    if (Phase == ELifecyclePhase::INITIALIZATION)
    {
        for (const TSubclassOf<UFGSchematic>& Schematic : mSchematics)
        {
            if (Schematic)
            {
                if (UStreet16Schematic* Roads = Cast<UStreet16Schematic>(Schematic->GetDefaultObject()))
                {
                    Roads->InitializeUnlock();
                }
            }
        }
    }
    Super::DispatchLifecycleEvent(Phase);
    if (Phase == ELifecyclePhase::POST_INITIALIZATION && GetWorld()->GetNetMode() != NM_Client)
    {
        AFGSchematicManager* Schematics = AFGSchematicManager::Get(GetWorld());
        AFGRecipeManager* Recipes = AFGRecipeManager::Get(GetWorld());
        if (Schematics && Recipes)
        {
            for (const TSubclassOf<UFGSchematic>& Schematic : mSchematics)
            {
                const UStreet16Schematic* Roads = Schematic
                    ? Cast<UStreet16Schematic>(Schematic->GetDefaultObject()) : nullptr;
                if (Roads)
                {
                    Recipes->RemoveAvailableRecipes(Roads->GetRetiredRecipes());
                    if (Schematics->IsSchematicPurchased(Schematic))
                    {
                        Recipes->AddAvailableRecipes(Roads->GetRoadRecipes());
                    }
                }
            }
        }
    }
}
