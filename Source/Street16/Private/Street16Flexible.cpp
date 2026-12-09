#include "Street16Flexible.h"

#include "Components/SplineMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Buildables/FGBuildableFoundation.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Volume.h"
#include "TimerManager.h"
#include "FGBlueprintFunctionLibrary.h"
#include "FGConstructDisqualifier.h"
#include "FGFactoryColoringTypes.h"
#include "FGGameState.h"
#include "FGTimeSubsystem.h"
#include "Net/UnrealNetwork.h"

DEFINE_LOG_CATEGORY_STATIC(LogStreet16, Log, All);

namespace
{
    // Street 16: una corsia da 14 m e bordi rialzati da 1 m, 16 m in tutto (Street 32: 32 m).
    constexpr double DeckWidth = 1600.0;
    constexpr double SectionLength = 1600.0;
    constexpr double MinimumLength = 800.0;
    constexpr double MaximumLength = 100000.0;   // 1 km tra le estremità
    constexpr double MaximumGrade = 0.40;          // nel punto più ripido
    constexpr double MaximumRaise = 30000.0;       // partenza e arrivo sollevabili fino a 300 m
    constexpr double RaiseStep = 100.0;            // altezza a passi di 1 m
    constexpr double MinimumRadius = 1600.0;       // raggio dell'asse; il bordo interno resta a 8 m come su Street 32
    constexpr double SnapRange = 1800.0;

    constexpr double LampSpacing = 3200.0;         // lampioni a cubi della 0.1.0 (a coppie)
    constexpr double StreetLightSpacing = 4800.0;  // lampioni del gioco, alternati: uno ogni 48 m (scelta dell'utente)
    constexpr double LampOffset = 750.0;           // pali al centro dei bordi rialzati (7-8 m dall'asse)
    constexpr double CurbHeight = 18.0;            // i bordi rialzati sono 18 cm sopra l'asfalto
    constexpr double PierSpacing = 4000.0;
    constexpr double PierColumnOffset = 300.0;     // distanza delle colonne dall'asse
    constexpr double PierCapLength = 9.0;          // traversa lunga 9 m (scala Y sul cubo da 1 m)
    constexpr double PierCapHalfHeight = 70.0;     // traversa: scala Z 1,4 su un cubo da 1 m
    constexpr double PierMinimumColumn = 100.0;    // sotto 1 m di colonna visibile la colonna non si mette
    constexpr double PierFootSink = 50.0;          // la colonna entra nel terreno
    constexpr double PierTraceLift = 100.0;        // la misura parte 1 m sopra il piano stradale
    constexpr double PierMaximumDrop = 60000.0;    // oltre 600 m senza terreno: colonna fissa da 12 m
    constexpr float PierNoGround = -1.0e7f;        // nessun terreno trovato sotto la colonna
    constexpr int32 PierMaximumValues = 64;        // 1 km / 40 m = 25 piloni, 50 valori
    constexpr double PierBuriedCheck = 5000.0;     // terreno entro 50 m sopra la colonna: colonna sepolta
    constexpr double PierPlinthHalfWidth = 150.0;  // plinto: scala 3 su un cubo da 1 m
    constexpr double PierPlinthMaximumStep = 300.0;

    bool IsActorOfClassNamed(const AActor* Actor, const FName ClassName)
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

    // Edifici dei giocatori: quelli leggeri (fondazioni e simili) appartengono all'attore che gestisce le istanze.
    bool IsBuildingActor(const AActor* Actor)
    {
        static const FName ManagerName(TEXT("AbstractInstanceManager"));
        return Cast<AFGBuildable>(Actor) || IsActorOfClassNamed(Actor, ManagerName);
    }

    // Il paesaggio è un campo di altezze: non ha sporgenze, quindi se è sopra un punto, il punto è sottoterra.
    bool IsLandscapeActor(const AActor* Actor)
    {
        static const FName LandscapeName(TEXT("LandscapeProxy"));
        return IsActorOfClassNamed(Actor, LandscapeName);
    }

    struct FFurnitureFrame
    {
        FVector Center;
        FRotator Rotation;
        double Pitch = 0.0;   // inclinazione della strada in quel punto (per la traversa dei piloni)
        FVector Right;
    };

    // Punti equidistanti lungo il tratto in cui stanno lampioni o piloni.
    TArray<FFurnitureFrame> FurnitureFrames(const FStreet16Route& Route, double Spacing)
    {
        TArray<FFurnitureFrame> Frames;
        constexpr int32 Samples = 256;  // un campione ogni 4 m circa su 1 km
        double Distances[Samples + 1] = {};
        FVector Previous = FVector::ZeroVector;
        for (int32 Index = 1; Index <= Samples; ++Index)
        {
            const FVector Point = Route.Position(double(Index) / Samples);
            Distances[Index] = Distances[Index - 1] + FVector::Distance(Point, Previous);
            Previous = Point;
        }
        const double Length = Distances[Samples];
        const int32 Count = FMath::Max(1, FMath::CeilToInt(Length / Spacing));
        int32 Upper = 1;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            const double Target = Length * (Index + 0.5) / Count;
            while (Distances[Upper] < Target && Upper < Samples)
            {
                ++Upper;
            }
            const double Fraction = (Target - Distances[Upper - 1]) / (Distances[Upper] - Distances[Upper - 1]);
            const double Alpha = (Upper - 1 + Fraction) / Samples;
            FFurnitureFrame& Frame = Frames.AddDefaulted_GetRef();
            Frame.Center = Route.Position(Alpha);
            const FRotator Direction = Route.Tangent(Alpha).Rotation();
            Frame.Rotation = FRotator(0, Direction.Yaw, 0);
            Frame.Pitch = Direction.Pitch;
            Frame.Right = Frame.Rotation.RotateVector(FVector::RightVector);
        }
        return Frames;
    }

    double PierCapZ(const FStreet16Route& Route, const FVector& Center)
    {
        const double DeckDepth = 100.0 * (1 << FMath::Min<int32>(Route.ThicknessIndex, 2));
        return Center.Z - (DeckDepth + 35.0);
    }

    void SanitizePierGround(TArray<float>& Values)
    {
        if (Values.Num() > PierMaximumValues)
        {
            Values.SetNum(PierMaximumValues);
        }
        for (float& Value : Values)
        {
            Value = FMath::IsFinite(Value) ? FMath::Clamp(Value, PierNoGround, 100000.0f) : PierNoGround;
        }
    }

    FVector ExitDirection(const FStreet16Route& Route)
    {
        return FRotator(0.0, Route.EndYaw, 0.0).Vector();
    }

    // Dalla 0.1.3 (come Street 32 0.5.3): i pezzi della strada finita, gli arredi e i lampioni hanno un nome fisso
    // (uguale su server e client) e sono indirizzabili in rete, come fa il gioco in FGSplineMeshGenerationLibrary
    // (SplineCollision_%i + SetNetAddressable). Chi cammina sulla strada ha come base un pezzo Movable:
    // CharacterMovement manda al server la posizione relativa al pezzo e il riferimento al pezzo. Con i nomi
    // automatici il riferimento arrivava nullo (log: "SupportsObject ... NOT Supported", "could not resolve the new
    // relative movement base") e il giocatore a piedi veniva riportato indietro o spinto di lato. Gli ologrammi
    // restano senza nome: non si replicano e nessuno ci cammina sopra.
    FName BuiltComponentName(bool bPreview, const TCHAR* Prefix, int32 Index)
    {
        return bPreview ? FName(NAME_None) : FName(*FString::Printf(TEXT("%s_%d"), Prefix, Index));
    }

    // Prima di distruggere un componente con nome fisso si libera il nome, altrimenti un nuovo NewObject con lo stesso
    // nome troverebbe l'oggetto in distruzione.
    void DestroyNamedComponent(UActorComponent* Component)
    {
        if (!Component)
        {
            return;
        }
        Component->Rename(nullptr, nullptr, REN_DontCreateRedirectors | REN_NonTransactional | REN_DoNotDirty);
        Component->DestroyComponent();
    }

    enum class EPortSearch : uint8
    {
        None,       // nessuna estremità entro SnapRange
        Found,      // estremità da 16 m: ci si aggancia
        WrongWidth, // l'estremità più vicina è larga 32 m (Street 32 o lato largo di un adattatore)
    };

    // Estremità di Street 16 o di Street 32 più vicina al punto mirato. La strada flessibile è larga 16 m, quindi
    // si aggancia solo a estremità da 16 m; per passare a Street 32 serve un adattatore.
    EPortSearch FindPort(const FHitResult& Hit, FTransform& Result)
    {
        const AActor* Road = Hit.GetActor();
        TArray<FTransform> Ports;
        TArray<double> Widths;
        if (!Cast<AFGBuildable>(Road) || !Street16Roads::GetPorts(Road, Ports, &Widths))
        {
            return EPortSearch::None;
        }
        double Best = FMath::Square(SnapRange);
        int32 Closest = INDEX_NONE;
        for (int32 Index = 0; Index < Ports.Num(); ++Index)
        {
            const FTransform WorldPort = Ports[Index] * Road->GetActorTransform();
            const double Distance = FVector::DistSquared(WorldPort.GetLocation(), Hit.ImpactPoint);
            if (Distance < Best)
            {
                Result = WorldPort;
                Best = Distance;
                Closest = Index;
            }
        }
        if (Closest == INDEX_NONE)
        {
            return EPortSearch::None;
        }
        return Street16Roads::IsSameWidth(Widths[Closest], DeckWidth) ? EPortSearch::Found : EPortSearch::WrongWidth;
    }

    void UpdatePieces(AActor& Owner, UStaticMesh* Mesh, UMaterialInterface* Asphalt, const FStreet16Route& Route, bool bPreview,
        TArray<TObjectPtr<USplineMeshComponent>>& Pieces)
    {
        const int32 Count = Mesh && Route.IsValid() ? Route.GetPieceCount() : 0;
        while (Pieces.Num() > Count)
        {
            DestroyNamedComponent(Pieces.Pop());
        }

        for (int32 Index = 0; Index < Count; ++Index)
        {
            if (Index == Pieces.Num())
            {
                USplineMeshComponent* Piece = NewObject<USplineMeshComponent>(&Owner,
                    BuiltComponentName(bPreview, TEXT("Street16Piece"), Index));
                if (!bPreview)
                {
                    Piece->SetNetAddressable();
                }
                Owner.AddInstanceComponent(Piece);
                Piece->SetupAttachment(Owner.GetRootComponent());
                Piece->SetMobility(EComponentMobility::Movable);
                Piece->SetForwardAxis(ESplineMeshAxis::X, false);
                Piece->SetGenerateOverlapEvents(false);
                Piece->SetCollisionProfileName(bPreview ? TEXT("NoCollision") : TEXT("BlockAll"));
                Piece->SetCastShadow(!bPreview);
                Piece->SetRenderCustomDepth(bPreview);
                Pieces.Add(Piece);
            }
            const double Start = double(Index) / Count;
            const double End = double(Index + 1) / Count;
            USplineMeshComponent* Piece = Pieces[Index];
            if (Piece->GetStaticMesh() != Mesh)
            {
                Piece->SetStaticMesh(Mesh);
                const int32 Slot = Mesh->GetMaterialIndex(TEXT("Asphalt"));
                if (Asphalt && Slot != INDEX_NONE)
                {
                    Piece->SetMaterial(Slot, Asphalt);
                }
            }
            Piece->SetStartAndEnd(Route.Position(Start), Route.Tangent(Start) / Count,
                Route.Position(End), Route.Tangent(End) / Count, false);
            if (Piece->IsRegistered())
            {
                Piece->UpdateMesh();
            }
            else
            {
                Piece->RegisterComponent();
            }
        }
    }

    void AddFurnitureMesh(AActor& Owner, UStaticMesh* Mesh, UMaterialInterface* Material, bool bPreview,
        FStreet16RoadFurniture& Furniture, int32& Index, const FTransform& Transform)
    {
        if (Index == Furniture.Meshes.Num())
        {
            UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(&Owner,
                BuiltComponentName(bPreview, TEXT("Street16Furniture"), Index));
            if (!bPreview)
            {
                Component->SetNetAddressable();
            }
            Owner.AddInstanceComponent(Component);
            Component->SetupAttachment(Owner.GetRootComponent());
            Component->SetMobility(EComponentMobility::Movable);
            Component->SetStaticMesh(Mesh);
            if (Material)
            {
                Component->SetMaterial(0, Material);
            }
            Component->SetGenerateOverlapEvents(false);
            Component->SetCollisionProfileName(bPreview ? TEXT("NoCollision") : TEXT("BlockAll"));
            Component->SetRenderCustomDepth(bPreview);
            Furniture.Meshes.Add(Component);
        }
        UStaticMeshComponent* Component = Furniture.Meshes[Index++];
        Component->SetRelativeTransform(Transform);
        // L'occlusione ambientale a campo di distanza (DFAO, attiva quando l'illuminazione globale non è Lumen)
        // moltiplica la distanza fuori dal pezzo per la sua scala più piccola (DistanceFieldScreenGridLighting.usf):
        // sopra una colonna 2 x 2 x N la strada sembra N/2 volte più vicina e si scurisce con un quadrato di 2 m.
        // Lo stesso vale lungo l'asse lungo della traversa e degli altri pezzi allungati, che quindi restano
        // fuori dal campo di distanza. I componenti si riusano per pezzi diversi: si imposta ogni volta.
        const FVector Scale = Transform.GetScale3D().GetAbs();
        Component->SetAffectDistanceFieldLighting(Scale.GetMax() <= 2.0 * Scale.GetMin());
        if (!Component->IsRegistered())
        {
            Component->RegisterComponent();
        }
    }

    // Lampione del gioco (Street Light): forma letta dai limiti della mesh, perché la mesh vera c'è solo in partita
    // (nel progetto starter è un cubo segnaposto). Il braccio è sull'asse orizzontale verso cui i limiti sono spostati.
    struct FLampShape
    {
        FVector Arm = FVector::ZeroVector;  // direzione del braccio nella mesh; zero se la mesh è simmetrica
        double Reach = 0.0;                 // dal palo alla punta del braccio
        double Top = 1000.0;
        double Bottom = 0.0;
    };

    FLampShape MeasureLamp(const UStaticMesh& Mesh)
    {
        FLampShape Shape;
        const FBoxSphereBounds Bounds = Mesh.GetBounds();
        const FVector Min = Bounds.Origin - Bounds.BoxExtent;
        const FVector Max = Bounds.Origin + Bounds.BoxExtent;
        Shape.Top = Max.Z;
        Shape.Bottom = Min.Z;
        const double X = Bounds.Origin.X;
        const double Y = Bounds.Origin.Y;
        if (FMath::Max(FMath::Abs(X), FMath::Abs(Y)) >= 30.0)
        {
            if (FMath::Abs(X) >= FMath::Abs(Y))
            {
                Shape.Arm = FVector(X > 0.0 ? 1.0 : -1.0, 0.0, 0.0);
                Shape.Reach = X > 0.0 ? Max.X : -Min.X;
            }
            else
            {
                Shape.Arm = FVector(0.0, Y > 0.0 ? 1.0 : -1.0, 0.0);
                Shape.Reach = Y > 0.0 ? Max.Y : -Min.Y;
            }
        }
        return Shape;
    }

    // Lampione con la base sul bordo rialzato (Curb, già all'altezza del bordo) e il braccio verso Inward.
    // OutLight: punto della luce, 60 cm sotto la cima e 50 cm prima della punta del braccio.
    FTransform PlaceLamp(const UStaticMesh& Mesh, const FVector& Curb, const FVector& Inward, FVector& OutLight)
    {
        const FLampShape Shape = MeasureLamp(Mesh);
        static bool bLogged = false;
        if (!bLogged)
        {
            bLogged = true;
            UE_LOG(LogStreet16, Log, TEXT("Street 16: lampione %s alto %.0f cm (base %.0f), braccio %s lungo %.0f cm."),
                *Mesh.GetName(), Shape.Top, Shape.Bottom, *Shape.Arm.ToCompactString(), Shape.Reach);
        }
        const FVector Foot = Curb - FVector(0.0, 0.0, Shape.Bottom);
        const double InwardYaw = Inward.Rotation().Yaw;
        FRotator Rotation(0.0, InwardYaw, 0.0);
        OutLight = Foot + FVector(0.0, 0.0, Shape.Top - 60.0);
        if (!Shape.Arm.IsZero())
        {
            Rotation = FRotator(0.0, FMath::UnwindDegrees(InwardYaw - Shape.Arm.Rotation().Yaw), 0.0);
            OutLight += Inward * FMath::Max(0.0, Shape.Reach - 50.0);
        }
        return FTransform(Rotation, Foot);
    }

    // I lampioni del gioco tengono il loro materiale: componenti a parte rispetto agli arredi a cubi.
    void AddLampMesh(AActor& Owner, UStaticMesh* Mesh, bool bPreview, FStreet16RoadFurniture& Furniture, int32& Index,
        const FTransform& Transform)
    {
        if (Index == Furniture.Lamps.Num())
        {
            UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(&Owner,
                BuiltComponentName(bPreview, TEXT("Street16Lamp"), Index));
            if (!bPreview)
            {
                Component->SetNetAddressable();
            }
            Owner.AddInstanceComponent(Component);
            Component->SetupAttachment(Owner.GetRootComponent());
            Component->SetMobility(EComponentMobility::Movable);
            Component->SetGenerateOverlapEvents(false);
            Component->SetCollisionProfileName(bPreview ? TEXT("NoCollision") : TEXT("BlockAll"));
            Component->SetRenderCustomDepth(bPreview);
            Furniture.Lamps.Add(Component);
        }
        UStaticMeshComponent* Component = Furniture.Lamps[Index++];
        if (Component->GetStaticMesh() != Mesh)
        {
            Component->SetStaticMesh(Mesh);
        }
        Component->SetRelativeTransform(Transform);
        if (!Component->IsRegistered())
        {
            Component->RegisterComponent();
        }
    }

    void AddLampLight(AActor& Owner, FStreet16RoadFurniture& Furniture, int32& Index, const FVector& Position)
    {
        if (Owner.GetNetMode() == NM_DedicatedServer)
        {
            return;
        }
        if (Index == Furniture.Lights.Num())
        {
            UPointLightComponent* Light = NewObject<UPointLightComponent>(&Owner);
            Owner.AddInstanceComponent(Light);
            Light->SetupAttachment(Owner.GetRootComponent());
            Light->SetMobility(EComponentMobility::Movable);
            Light->SetIntensity(9000.0f);
            Light->SetAttenuationRadius(2400.0f);
            Light->SetVisibility(false);
            Light->SetLightColor(FLinearColor(1.0, 0.88, 0.70));
            Light->SetCastShadows(false);
            Furniture.Lights.Add(Light);
        }
        UPointLightComponent* Light = Furniture.Lights[Index++];
        Light->SetRelativeLocation(Position);
        if (!Light->IsRegistered())
        {
            Light->RegisterComponent();
        }
    }
}

FVector FStreet16Route::Position(double Alpha) const
{
    const double Length = End.Size2D();
    return FMath::CubicInterp(FVector::ZeroVector, FVector(Length, 0.0, 0.0),
        End, ExitDirection(*this) * Length, Alpha);
}

FVector FStreet16Route::Tangent(double Alpha) const
{
    const double Length = End.Size2D();
    return FMath::CubicInterpDerivative(FVector::ZeroVector, FVector(Length, 0.0, 0.0),
        End, ExitDirection(*this) * Length, Alpha);
}

bool FStreet16Route::IsValid() const
{
    const double Length = End.Size2D();
    if (End.ContainsNaN() || !FMath::IsFinite(EndYaw) ||
        Length < MinimumLength || End.Size() > MaximumLength || End.X <= 0.0 || FMath::Abs(EndYaw) > 120.0)
    {
        return false;
    }

    const FVector StartDerivative(Length, 0.0, 0.0);
    const FVector EndDerivative = ExitDirection(*this) * Length;
    const FVector FirstAcceleration = 6.0 * End - 4.0 * StartDerivative - 2.0 * EndDerivative;
    const FVector LastAcceleration = -6.0 * End + 2.0 * StartDerivative + 4.0 * EndDerivative;
    for (int32 Sample = 0; Sample <= 24; ++Sample)
    {
        const double Alpha = Sample / 24.0;
        const FVector Velocity = Tangent(Alpha);
        const FVector Acceleration = FMath::Lerp(FirstAcceleration, LastAcceleration, Alpha);
        const double Speed = Velocity.Size2D();
        const double Cross = FMath::Abs(Velocity.X * Acceleration.Y - Velocity.Y * Acceleration.X);
        if (Speed < Length * 0.25 || FMath::Abs(Velocity.Z) > MaximumGrade * Speed ||
            Cross * MinimumRadius > Speed * Speed * Speed)
        {
            return false;
        }
    }
    return true;
}

int32 FStreet16Route::GetPieceCount() const
{
    double Length = 0.0;
    FVector Previous = FVector::ZeroVector;
    for (int32 Index = 1; Index <= 16; ++Index)
    {
        const FVector Point = Position(Index / 16.0);
        Length += FVector::Distance(Point, Previous);
        Previous = Point;
    }
    return FMath::Max(1, FMath::CeilToInt(Length / SectionLength));
}

void FStreet16Route::MakeClearance(TArray<FFGClearanceData>& Data) const
{
    const int32 Count = FMath::Max(2, GetPieceCount() * 4);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const FVector Start = Position(double(Index) / Count);
        const FVector Finish = Position(double(Index + 1) / Count);
        const FVector Delta = Finish - Start;
        const double HalfWidth = DeckWidth * 0.5 - 15.0;
        FVector Center = (Start + Finish) * 0.5;
        double Pull = 0.0;
        if (Index == 0 || Index == Count - 1)
        {
            // I box seguono la corda: in curva la prima e l'ultima corda girano rispetto al raccordo e gli
            // angoli sporgerebbero oltre l'estremità, dentro l'ingombro della strada vicina. Si arretra solo la
            // faccia verso il raccordo; quella verso il box successivo resta dov'era.
            const FVector Port = Tangent(Index == 0 ? 0.0 : 1.0).GetSafeNormal2D();
            Pull = HalfWidth * FMath::Abs(FVector::CrossProduct(Delta.GetSafeNormal2D(), Port).Z);
            Center += Delta.GetSafeNormal() * (Index == 0 ? Pull * 0.5 : -Pull * 0.5);
        }
        const FVector Extent(FMath::Max(5.0, Delta.Size() * 0.5 - 12.0 - Pull * 0.5), HalfWidth, 15.0);
        FFGClearanceData& Box = Data.AddDefaulted_GetRef();
        Box.ClearanceBox = FBox(-Extent, Extent);
        Box.RelativeTransform = FTransform(Delta.Rotation(), Center + FVector(0, 0, 18));
    }
}

AStreet16Flexible::AStreet16Flexible()
{
    mHologramClass = AStreet16FlexibleHologram::StaticClass();
    bReplicates = true;
}

void AStreet16Flexible::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AStreet16Flexible, Route);
}

void AStreet16Flexible::BeginPlay()
{
    Super::BeginPlay();
    if (bHasLamps && GetNetMode() != NM_DedicatedServer)
    {
        if (AFGTimeOfDaySubsystem* Time = AFGTimeOfDaySubsystem::Get(this))
        {
            Time->mOnDayStateDelegate.AddUniqueDynamic(this, &AStreet16Flexible::OnDayStateChanged);
        }
    }
    RebuildRoute();
}

void AStreet16Flexible::EndPlay(const EEndPlayReason::Type Reason)
{
    if (bHasLamps && GetNetMode() != NM_DedicatedServer)
    {
        if (AFGTimeOfDaySubsystem* Time = AFGTimeOfDaySubsystem::Get(this))
        {
            Time->mOnDayStateDelegate.RemoveDynamic(this, &AStreet16Flexible::OnDayStateChanged);
        }
    }
    Super::EndPlay(Reason);
}

void AStreet16Flexible::OnDayStateChanged(bool bIsDay)
{
    ApplyLampLights(!bIsDay);
}

void AStreet16Flexible::ApplyLampLights(bool bLightsOn)
{
    for (UPointLightComponent* Light : Furniture.Lights)
    {
        Light->SetVisibility(bLightsOn);
    }
    if (Furniture.Lamps.IsEmpty())
    {
        return;
    }
    // Colori del gioco e lampada: i materiali del gioco leggono i dati personalizzati della primitiva, e l'indice
    // "ha corrente" accende la lampada. Come Street Rail 0.2.1.
    FFactoryCustomizationData Data = GetCustomizationData_Native();
    if (!Data.IsInitialized())
    {
        if (AFGGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AFGGameState>() : nullptr)
        {
            Data.Initialize(GameState);
        }
    }
    if (Data.IsInitialized())
    {
        Data.HasPower = bLightsOn ? 1 : 0;
        Data.UpdateHasPowerData();
    }
    for (UStaticMeshComponent* Lamp : Furniture.Lamps)
    {
        if (Data.IsInitialized())
        {
            UFGBlueprintFunctionLibrary::ApplyCustomizationPrimitiveDataToComponent(Lamp, Data);
        }
        Lamp->SetCustomPrimitiveDataFloat(static_cast<int32>(BuildableColorConstants::EColorDataIndices::CDI_HasPower),
            bLightsOn ? 1.0f : 0.0f);
    }
}

void AStreet16Flexible::PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion)
{
    Super::PostLoadGame_Implementation(SaveVersion, GameVersion);
    RebuildRoute();
}

void AStreet16Flexible::PostSerializedFromBlueprint(bool isBlueprintWorld)
{
    Super::PostSerializedFromBlueprint(isBlueprintWorld);
    // Le quote salvate nel progetto valgono per il luogo in cui è stato creato: si rimisurano quando
    // il progetto viene posato nel mondo (non nel Designer), al tick successivo, così gli altri edifici
    // del progetto hanno già le loro collisioni. Il tratto aggiornato arriva ai client per replica.
    if (bHasPiers && HasAuthority() && !isBlueprintWorld)
    {
        GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]()
        {
            const TArray<float> Previous = Route.PierGround;
            MeasurePierGround(*this, Route);
            if (Route.PierGround != Previous)
            {
                RebuildRoute();
                // Gli edifici sono spesso dormienti in rete: senza questo i client terrebbero le quote vecchie.
                FlushNetDormancy();
                ForceNetUpdate();
            }
        }));
    }
}

void AStreet16Flexible::SetRoute(const FStreet16Route& NewRoute)
{
    Route = NewRoute;
    RebuildRoute();
}

void AStreet16Flexible::RebuildRoute()
{
    // Spessori 1, 2 e 4 m: un valore più alto (dati alterati) darebbe soletta da 1 m e piloni da 4 m.
    Route.ThicknessIndex = FMath::Min<uint8>(Route.ThicknessIndex, 2);
    RoutePorts.Reset();
    if (Route.IsValid())
    {
        RoutePorts.Emplace(FRotator(0, 180, 0), FVector::ZeroVector);
        RoutePorts.Emplace(FRotator(0, Route.EndYaw, 0), Route.End);
    }
    UpdatePieces(*this, GetSection(Route.ThicknessIndex), AsphaltOverride, Route, false, Pieces);
    UpdateFurniture(*this, Route, false, Furniture);
    if (bHasLamps && GetNetMode() != NM_DedicatedServer)
    {
        const AFGTimeOfDaySubsystem* Time = AFGTimeOfDaySubsystem::Get(this);
        ApplyLampLights(Time && Time->IsNight());
    }
}

UStaticMesh* AStreet16Flexible::GetSection(uint8 ThicknessIndex) const
{
    return ThicknessSections.IsValidIndex(ThicknessIndex) ? ThicknessSections[ThicknessIndex].Get() : SplineSection.Get();
}

void AStreet16Flexible::UpdateFurniture(AActor& TargetActor, const FStreet16Route& CurrentRoute, bool bPreview,
    FStreet16RoadFurniture& Objects) const
{
    int32 MeshIndex = 0;
    int32 LampIndex = 0;
    int32 LightIndex = 0;
    if (CurrentRoute.IsValid() && bHasLamps && LampMesh)
    {
        // Dalla 0.1.1 il lampione del gioco (Street Light), alternato sui due bordi rialzati e uno ogni 48 m al
        // massimo (con 32 m l'utente li trovava troppo fitti): il braccio da 7 m arriva sopra il centro della
        // corsia, quindi due lampioni affiancati si toccherebbero. Come i lampioni di Street Rail.
        const TArray<FFurnitureFrame> Frames = FurnitureFrames(CurrentRoute, StreetLightSpacing);
        // L'alternanza segue una direzione fissa del mondo, non il verso di posa: due strade affiancate posate in
        // versi opposti hanno così lo stesso schema e non mettono due lampioni nello stesso punto del bordo in
        // comune (il retro del lampione sporge 2 m oltre il palo). Riferimento a 7 gradi dall'asse X, perché le
        // strade sulla griglia delle fondazioni non gli siano mai perpendicolari.
        const FVector Reference(FMath::Cos(FMath::DegreesToRadians(7.0)), FMath::Sin(FMath::DegreesToRadians(7.0)), 0.0);
        const FVector Chord = TargetActor.GetActorTransform().TransformVectorNoScale(CurrentRoute.End).GetSafeNormal2D();
        const bool bReversed = FVector::DotProduct(Chord, Reference) < 0.0;
        for (int32 Index = 0; Index < Frames.Num(); ++Index)
        {
            const FFurnitureFrame& Frame = Frames[Index];
            const int32 Station = bReversed ? Frames.Num() - 1 - Index : Index;
            const double Side = (Station % 2 == 0 ? 1.0 : -1.0) * (bReversed ? -1.0 : 1.0);
            const FVector Curb = Frame.Center + Frame.Right * (Side * LampOffset) + FVector(0.0, 0.0, CurbHeight);
            FVector LightAt;
            AddLampMesh(TargetActor, LampMesh, bPreview, Objects, LampIndex,
                PlaceLamp(*LampMesh, Curb, Frame.Right * -Side, LightAt));
            if (!bPreview)
            {
                AddLampLight(TargetActor, Objects, LightIndex, LightAt);
            }
        }
    }
    if (FurnitureMesh && (bHasLamps || bHasPiers) && CurrentRoute.IsValid())
    {
        // Lampioni e piloni hanno passi diversi: ognuno ha i suoi punti lungo il tratto. Gli indici dei
        // piloni restano quelli di MeasurePierGround (stesso passo), anche quando ci sono i lampioni.
        // Lampioni a cubi della 0.1.0 solo se manca la mesh del lampione del gioco.
        if (bHasLamps && !LampMesh)
        {
            for (const FFurnitureFrame& Frame : FurnitureFrames(CurrentRoute, LampSpacing))
            {
                const FVector& Center = Frame.Center;
                const FVector& Right = Frame.Right;
                const auto Place = [&](const FVector& Position, const FVector& Scale)
                {
                    AddFurnitureMesh(TargetActor, FurnitureMesh, FurnitureMaterial, bPreview, Objects, MeshIndex,
                        FTransform(Frame.Rotation, Position, Scale));
                };
                for (const double Side : {-1.0, 1.0})
                {
                    const FVector Foot = Center + Right * (Side * LampOffset);
                    Place(Foot + FVector(0, 0, 493), FVector(0.32, 0.32, 9.5));
                    const FVector Arm = Foot - Right * (Side * 125.0) + FVector(0, 0, 955);
                    Place(Arm, FVector(0.30, 2.8, 0.24));
                    const FVector Head = Arm - Right * (Side * 130.0);
                    Place(Head, FVector(0.95, 0.75, 0.30));
                    if (!bPreview)
                    {
                        AddLampLight(TargetActor, Objects, LightIndex, Head - FVector(0, 0, 20));
                    }
                }
            }
        }
        if (bHasPiers)
        {
            const TArray<FFurnitureFrame> Frames = FurnitureFrames(CurrentRoute, PierSpacing);
            for (int32 Index = 0; Index < Frames.Num(); ++Index)
            {
                const FVector& Center = Frames[Index].Center;
                const FVector& Right = Frames[Index].Right;
                const auto Place = [&](const FVector& Position, const FVector& Scale)
                {
                    AddFurnitureMesh(TargetActor, FurnitureMesh, FurnitureMaterial, bPreview, Objects, MeshIndex,
                        FTransform(Frames[Index].Rotation, Position, Scale));
                };
                const FVector Cap(Center.X, Center.Y, PierCapZ(CurrentRoute, Center));
                const double CapBottom = Cap.Z - PierCapHalfHeight;
                // Per ogni lato: niente colonna, colonna fissa da 12 m (quota non misurata o nessun
                // terreno sotto) oppure colonna fino al terreno con plinto.
                enum class EColumn { None, Legacy, Ground };
                EColumn Columns[2];
                double Ground[2] = {};
                bool bAnyColumn = false;
                for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
                {
                    const int32 Slot = Index * 2 + SideIndex;
                    if (!CurrentRoute.PierGround.IsValidIndex(Slot) || CurrentRoute.PierGround[Slot] <= PierNoGround * 0.5f)
                    {
                        Columns[SideIndex] = EColumn::Legacy;
                    }
                    else
                    {
                        Ground[SideIndex] = CurrentRoute.PierGround[Slot];
                        // Valori fuori dal campo misurabile (dati alterati): colonna fissa da 12 m.
                        Columns[SideIndex] = Ground[SideIndex] > CapBottom - PierMinimumColumn ? EColumn::None
                            : Ground[SideIndex] < CapBottom - PierMaximumDrop - 1000.0 ? EColumn::Legacy
                            : EColumn::Ground;
                    }
                    bAnyColumn |= Columns[SideIndex] != EColumn::None;
                }
                if (!bAnyColumn)
                {
                    continue; // il tratto poggia sul terreno: il pilone non serve
                }
                // La traversa segue la pendenza: con il 40% una traversa orizzontale si staccherebbe dalla soletta.
                AddFurnitureMesh(TargetActor, FurnitureMesh, FurnitureMaterial, bPreview, Objects, MeshIndex,
                    FTransform(FRotator(Frames[Index].Pitch, Frames[Index].Rotation.Yaw, 0), Cap, FVector(2.6, PierCapLength, 1.4)));
                for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
                {
                    const double Side = SideIndex == 0 ? -1.0 : 1.0;
                    const FVector Foot = Cap + Right * (Side * PierColumnOffset);
                    if (Columns[SideIndex] == EColumn::Legacy)
                    {
                        Place(Foot - FVector(0, 0, 620), FVector(2.0, 2.0, 12.0));
                    }
                    else if (Columns[SideIndex] == EColumn::Ground)
                    {
                        const double Bottom = Ground[SideIndex] - PierFootSink;
                        Place(FVector(Foot.X, Foot.Y, (Cap.Z + Bottom) * 0.5), FVector(2.0, 2.0, (Cap.Z - Bottom) / 100.0));
                        Place(FVector(Foot.X, Foot.Y, Ground[SideIndex] + 15.0), FVector(3.0, 3.0, 0.9));
                    }
                }
            }
        }
    }
    while (Objects.Meshes.Num() > MeshIndex)
    {
        DestroyNamedComponent(Objects.Meshes.Pop());
    }
    while (Objects.Lamps.Num() > LampIndex)
    {
        DestroyNamedComponent(Objects.Lamps.Pop());
    }
    while (Objects.Lights.Num() > LightIndex)
    {
        Objects.Lights.Pop()->DestroyComponent();
    }
}

void AStreet16Flexible::MeasurePierGround(const AActor& Origin, FStreet16Route& CurrentRoute) const
{
    CurrentRoute.PierGround.Reset();
    const UWorld* World = Origin.GetWorld();
    if (!bHasPiers || !World || !CurrentRoute.IsValid())
    {
        return;
    }
    const FTransform& Transform = Origin.GetActorTransform();
    // Solo oggetti statici (terreno, rocce, edifici): personaggi e veicoli hanno altri tipi di oggetto.
    // I pezzi dell'ologramma non hanno collisioni e l'ologramma stesso è escluso.
    const FCollisionQueryParams Params(SCENE_QUERY_STAT(Street16PierGround), false, &Origin);
    const FCollisionObjectQueryParams Objects(ECC_WorldStatic);
    // Prima superficie solida lungo il segmento: si scartano vegetazione e superfici che bloccano solo
    // la pistola da costruzione (non bloccano WorldStatic), i volumi invisibili e i punti di partenza
    // già dentro un oggetto.
    const auto FirstSolid = [&](const FVector& From, const FVector& To, FHitResult& Result, bool bSkipBuildings = false)
    {
        TArray<FHitResult> Hits;
        World->LineTraceMultiByObjectType(Hits, From, To, Objects, Params);
        bool bFound = false;
        for (const FHitResult& Hit : Hits)
        {
            const UPrimitiveComponent* Component = Hit.GetComponent();
            const AActor* Owner = Hit.GetActor();
            if (Hit.bStartPenetrating || !Component || (Owner && Owner->IsA<AVolume>()) ||
                Component->GetCollisionResponseToChannel(ECC_WorldStatic) != ECR_Block ||
                (bSkipBuildings && IsBuildingActor(Owner)))
            {
                continue;
            }
            if (!bFound || Hit.Distance < Result.Distance)
            {
                Result = Hit;
                bFound = true;
            }
        }
        return bFound;
    };
    for (const FFurnitureFrame& Frame : FurnitureFrames(CurrentRoute, PierSpacing))
    {
        const double CapZ = PierCapZ(CurrentRoute, Frame.Center);
        const double Drop = PierTraceLift + (Frame.Center.Z - CapZ) + PierMaximumDrop;
        const FVector Forward = Frame.Rotation.Vector();
        for (const double Side : {-1.0, 1.0})
        {
            const FVector Local = Frame.Center + Frame.Right * (Side * PierColumnOffset) + FVector(0, 0, PierTraceLift);
            const FVector Start = Transform.TransformPosition(Local);
            float Ground = PierNoGround;
            FHitResult Hit;
            // Colonna sepolta: la strada attraversa un pendio e il punto della colonna è dentro il terreno
            // (gli edifici non contano). Il valore resta sopra la traversa, quindi la colonna non si mette.
            // Serve una superficie sopra il punto (scendendo da 50 m più in alto) e, salendo dal punto,
            // la prima superficie incontrata deve essere il paesaggio visto da sotto (il campo di altezze
            // si colpisce da entrambi i lati) oppure nessuna (dentro una roccia le facce si vedono solo da
            // fuori). Sotto un arco, una sporgenza o il soffitto di una grotta, anche sotto una collina,
            // salendo si incontra la faccia inferiore della roccia: la colonna si misura normalmente.
            bool bBuried = false;
            FHitResult Above;
            const FVector High = Start + FVector(0, 0, PierBuriedCheck);
            if (FirstSolid(High, Start, Above, true))
            {
                FHitResult Ceiling;
                bBuried = !FirstSolid(Start, High, Ceiling, true) || IsLandscapeActor(Ceiling.GetActor());
            }
            if (bBuried)
            {
                Ground = float(Local.Z);
            }
            else if (FirstSolid(Start, Start - FVector(0, 0, Drop), Hit))
            {
                // Il plinto è largo 3 m: sul terreno scende fino al punto più basso tra centro e angoli,
                // ignorando gli angoli che cadono oltre un dirupo. Su un edificio poggia dove cade il centro.
                double Lowest = Hit.ImpactPoint.Z;
                const bool bOnBuilding = IsBuildingActor(Hit.GetActor());
                for (const FVector Corner : {Forward + Frame.Right, Forward - Frame.Right, -Forward + Frame.Right, -Forward - Frame.Right})
                {
                    if (bOnBuilding)
                    {
                        break;
                    }
                    const FVector CornerStart = Transform.TransformPosition(Local + Corner * PierPlinthHalfWidth);
                    FHitResult CornerHit;
                    if (FirstSolid(CornerStart, CornerStart - FVector(0, 0, Drop), CornerHit) &&
                        CornerHit.ImpactPoint.Z > Hit.ImpactPoint.Z - PierPlinthMaximumStep)
                    {
                        Lowest = FMath::Min(Lowest, CornerHit.ImpactPoint.Z);
                    }
                }
                Ground = float(Transform.InverseTransformPosition(FVector(Hit.ImpactPoint.X, Hit.ImpactPoint.Y, Lowest)).Z);
            }
            CurrentRoute.PierGround.Add(Ground);
        }
    }
    SanitizePierGround(CurrentRoute.PierGround);
}

void AStreet16Flexible::GetClearanceData_Implementation(TArray<FFGClearanceData>& Data) const
{
    Super::GetClearanceData_Implementation(Data);
    if (Route.IsValid())
    {
        Route.MakeClearance(Data);
    }
}

AStreet16FlexibleHologram::AStreet16FlexibleHologram()
{
    if (!GetRootComponent())
    {
        SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("RouteRoot")));
    }
    mSuppressBuildEffect = true;
}

bool AStreet16FlexibleHologram::IsValidHitResult(const FHitResult& Hit) const
{
    if (bRaisingStart || bRaisingEnd)
    {
        return true; // mentre si alza un'estremità conta solo la direzione dello sguardo, anche verso il cielo
    }
    const AStreet16Flexible* Defaults = GetFlexibleDefaults();
    const bool bFreeStart = Defaults && !Defaults->ThicknessSections.IsEmpty() && Hit.ImpactNormal.Z >= 0.7;
    return (Hit.bBlockingHit && (bStartLocked || bFreeStart || Street16Roads::IsRoad(Hit.GetActor())))
        || Super::IsValidHitResult(Hit);
}

void AStreet16FlexibleHologram::OnInvalidHitResult()
{
    if (bRaisingStart || bRaisingEnd)
    {
        return;
    }
    bValidStart = false;
    bHasEndGround = false;
    Route.End = FVector::ZeroVector;
    UpdatePreview();
    Super::OnInvalidHitResult();
}

bool AStreet16FlexibleHologram::TrySnapToActor(const FHitResult& Hit)
{
    if (bRaisingStart || bRaisingEnd)
    {
        return false;
    }
    FTransform Port;
    if (FindPort(Hit, Port) != EPortSearch::Found)
    {
        mSnappedBuilding = nullptr;
        return false;
    }
    mSnappedBuilding = Cast<AFGBuildable>(Hit.GetActor());
    if (bStartLocked)
    {
        UpdateRoute(Port.GetLocation(), Port.Rotator().Yaw + 180.0);
    }
    else
    {
        SetActorLocationAndRotation(Port.GetLocation(), FRotator(0, Port.Rotator().Yaw, 0));
        bValidStart = true;
        UpdateRoute(GetActorLocation() + GetActorForwardVector() * SectionLength, GetActorRotation().Yaw);
        RefreshStartPreview();
    }
    return true;
}

void AStreet16FlexibleHologram::SetHologramLocationAndRotation(const FHitResult& Hit)
{
    if (bRaisingStart || bRaisingEnd)
    {
        UpdateRaise(Hit);
        return;
    }
    // Su un'estremità larga 32 m né la partenza né l'arrivo si appoggiano liberi sulla strada: lì va un adattatore.
    FTransform NearestPort;
    const bool bWrongWidthEnd = FindPort(Hit, NearestPort) == EPortSearch::WrongWidth;
    if (!bStartLocked)
    {
        const AStreet16Flexible* Defaults = GetFlexibleDefaults();
        bValidStart = !bWrongWidthEnd && Defaults && !Defaults->ThicknessSections.IsEmpty()
            && Hit.ImpactNormal.Z >= 0.7;
        if (bValidStart)
        {
            const AFGBuildableFoundation* Foundation = Cast<AFGBuildableFoundation>(Hit.GetActor());
            const FVector Aim = Hit.TraceEnd - Hit.TraceStart;
            const double BaseYaw = Foundation ? Foundation->GetActorRotation().Yaw
                : FMath::GridSnap(Aim.Rotation().Yaw, 15.0);
            RaiseBaseYaw = BaseYaw;
            const double Yaw = FMath::UnwindDegrees(BaseYaw + FreeStartYaw);
            SetActorLocationAndRotation(Hit.ImpactPoint + FVector(0, 0, 2), FRotator(0, Yaw, 0));
            UpdateRoute(GetActorLocation() + GetActorForwardVector() * SectionLength, Yaw);
            RefreshStartPreview();
        }
        else
        {
            Route.End = FVector::ZeroVector;
            UpdatePreview();
        }
        return;
    }
    if (bWrongWidthEnd)
    {
        bHasEndGround = false;
        Route.End = FVector::ZeroVector;
        UpdatePreview();
        return;
    }
    // Passo 3: il punto mirato sul terreno si potrà alzare al passo 4. Se da lì la strada sarebbe troppo
    // ripida, l'anteprima la mostra alla quota raggiungibile più vicina a quella della partenza, così il
    // clic per passare al passo 4 non viene rifiutato.
    EndGround = Hit.ImpactPoint + FVector(0, 0, 2.0);
    bHasEndGround = true;
    AimEnd(ReachableEnd(EndGround));
}

double AStreet16FlexibleHologram::ExitYawFor(const FVector& End) const
{
    // L'uscita è simmetrica all'ingresso rispetto alla direzione partenza-arrivo, più la rotazione della rotella.
    const double Heading = (End - GetActorLocation()).Rotation().Yaw;
    const double StartYaw = GetActorRotation().Yaw;
    return StartYaw + 2.0 * FMath::FindDeltaAngleDegrees(StartYaw, Heading) + ExitYawOffset;
}

bool AStreet16FlexibleHologram::IsRouteValidTo(const FVector& End) const
{
    FStreet16Route Test = Route;
    Test.End = GetActorTransform().InverseTransformPosition(End);
    Test.EndYaw = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, ExitYawFor(End));
    return Test.IsValid();
}

FVector AStreet16FlexibleHologram::ReachableEnd(const FVector& Ground) const
{
    if (IsRouteValidTo(Ground))
    {
        return Ground;
    }
    const FVector Level(Ground.X, Ground.Y, FMath::Clamp(GetActorLocation().Z, Ground.Z, Ground.Z + MaximumRaise));
    return IsRouteValidTo(Level) ? Level : Ground;
}

void AStreet16FlexibleHologram::AimEnd(const FVector& End)
{
    UpdateRoute(End, ExitYawFor(End));
}

bool AStreet16FlexibleHologram::GetPlayerView(FVector& Origin, FRotator& Rotation) const
{
    if (const APawn* Pawn = GetConstructionInstigator())
    {
        if (const AController* Controller = Pawn->GetController())
        {
            Controller->GetPlayerViewPoint(Origin, Rotation);
            return true;
        }
    }
    return false;
}

double AStreet16FlexibleHologram::RaiseHeightFromView(const FHitResult& Hit, const FVector& RaiseAnchor) const
{
    // Come l'altezza dei piloni dei nastri: il punto della verticale sopra il punto cliccato che lo sguardo
    // sfiora di più. Si usa la vista del giocatore, così funziona anche mirando al cielo.
    FVector Origin = Hit.TraceStart;
    FVector Direction = Hit.TraceEnd - Hit.TraceStart;
    FRotator ViewRotation;
    if (GetPlayerView(Origin, ViewRotation))
    {
        Direction = ViewRotation.Vector();
    }
    const FVector Flat(Direction.X, Direction.Y, 0.0);
    const FVector ToAnchor(RaiseAnchor.X - Origin.X, RaiseAnchor.Y - Origin.Y, 0.0);
    const double FlatSquared = Flat.SizeSquared();
    const double Along = FlatSquared > UE_KINDA_SMALL_NUMBER ? FVector::DotProduct(ToAnchor, Flat) / FlatSquared : -1.0;
    if (Along <= 0.0 || !FMath::IsFinite(Along))
    {
        return RaiseHeight; // si guarda dall'altra parte o in verticale: l'altezza resta quella di prima
    }
    const double Height = Origin.Z + Direction.Z * Along - RaiseAnchor.Z;
    return FMath::Clamp(FMath::GridSnap(Height, RaiseStep), 0.0, MaximumRaise);
}

void AStreet16FlexibleHologram::UpdateRaise(const FHitResult& Hit)
{
    const FVector& Anchor = bRaisingStart ? StartGround : EndGround;
    if (bRaiseFrozen)
    {
        FVector Origin;
        FRotator View;
        if (!bRaisingStart || !GetPlayerView(Origin, View) || !View.Equals(RaiseFrozenView, 0.5)
            || FVector::DistSquared(Origin, RaiseFrozenOrigin) > FMath::Square(50.0))
        {
            bRaiseFrozen = false;
        }
    }
    if (!bRaiseFrozen)
    {
        RaiseHeight = RaiseHeightFromView(Hit, Anchor);
    }
    const FVector Point = Anchor + FVector(0.0, 0.0, RaiseHeight);
    if (bRaisingStart)
    {
        const double Yaw = FMath::UnwindDegrees(RaiseBaseYaw + FreeStartYaw);
        SetActorLocationAndRotation(Point, FRotator(0, Yaw, 0));
        UpdateRoute(Point + GetActorForwardVector() * SectionLength, Yaw);
        RefreshStartPreview();
    }
    else
    {
        AimEnd(Point);
    }
}

float AStreet16FlexibleHologram::GetBuildGunRangeOverride_Implementation() const
{
    return bStartLocked ? MaximumLength : Super::GetBuildGunRangeOverride_Implementation();
}

void AStreet16FlexibleHologram::ScrollRotate(int32 Delta, int32 Step)
{
    if (bStartLocked && !mSnappedBuilding)
    {
        ExitYawOffset = FMath::Clamp(ExitYawOffset + Delta * 5.0, -90.0, 90.0);
    }
    else if (!bStartLocked && !mSnappedBuilding)
    {
        FreeStartYaw = FMath::UnwindDegrees(FreeStartYaw + Delta * 15.0);
    }
}

bool AStreet16FlexibleHologram::DoMultiStepPlacement(bool IsRelease)
{
    if (IsRelease)
    {
        return false;
    }
    bRaiseFrozen = false;
    // Quattro clic: partenza, altezza della partenza, arrivo, altezza dell'arrivo. Sulle estremità delle
    // strade la quota è già data e il passo dell'altezza si salta.
    if (bRaisingEnd || (bStartLocked && mSnappedBuilding))
    {
        bPlacementDone = Route.IsValid();
        return bPlacementDone;
    }
    if (bStartLocked)
    {
        if (!bHasEndGround || Route.End.Size2D() < MinimumLength)
        {
            return false;
        }
        bRaisingEnd = true;
        RaiseHeight = 0.0;
        return false;
    }
    if (bRaisingStart)
    {
        bRaisingStart = false;
        bStartLocked = true;
        bHasEndGround = false;
        return false;
    }
    if (!bValidStart)
    {
        return false;
    }
    bStartWasFree = !mSnappedBuilding;
    if (!bStartWasFree)
    {
        bStartLocked = true;
        bHasEndGround = false;
        return false;
    }
    bRaisingStart = true;
    StartGround = GetActorLocation();
    RaiseHeight = 0.0;
    return false;
}

void AStreet16FlexibleHologram::ResetPlacement()
{
    bRaiseFrozen = false;
    bPlacementDone = false;
    bRaisingStart = false;
    bRaisingEnd = false;
    bStartLocked = false;
    bValidStart = false;
    bHasEndGround = false;
    RaiseHeight = 0.0;
    ExitYawOffset = 0.0;
    Route.End = FVector::ZeroVector;
    UpdatePreview();
}

bool AStreet16FlexibleHologram::HandleReset()
{
    // Dopo la costruzione si riparte da capo; altrimenti si annulla un passo alla volta.
    if (bPlacementDone)
    {
        ResetPlacement();
        return true;
    }
    if (bRaisingEnd)
    {
        bRaisingEnd = false;
        RaiseHeight = 0.0;
        return true;
    }
    if (bStartLocked && bStartWasFree)
    {
        // Dal passo 3 si torna all'altezza della partenza, che resta quella scelta finché non si muove la mira.
        bStartLocked = false;
        bRaisingStart = true;
        bValidStart = true; // la partenza era valida quando è stata cliccata e non è cambiata
        mSnappedBuilding = nullptr; // un'eventuale estremità agganciata al passo 3 non vale più
        bHasEndGround = false;
        ExitYawOffset = 0.0;
        RaiseHeight = GetActorLocation().Z - StartGround.Z;
        bRaiseFrozen = GetPlayerView(RaiseFrozenOrigin, RaiseFrozenView);
        UpdateRoute(GetActorLocation() + GetActorForwardVector() * SectionLength, GetActorRotation().Yaw);
        return true;
    }
    if (bStartLocked || bRaisingStart)
    {
        ResetPlacement();
        return true;
    }
    return Super::HandleReset();
}

bool AStreet16FlexibleHologram::IsChanged() const
{
    return bRaisingStart || bStartLocked || Super::IsChanged();
}

void AStreet16FlexibleHologram::SetupPendingConstructionHologram(AFGHologram* FromHologram)
{
    Super::SetupPendingConstructionHologram(FromHologram);
    // Copia sul client in attesa che il server costruisca: riceve il tratto dal messaggio di costruzione ma
    // la pistola non la muove, quindi pezzi e arredi si creano qui. Le quote dei piloni sono già nel tratto.
    const AStreet16FlexibleHologram* Source = Cast<AStreet16FlexibleHologram>(FromHologram);
    if (!Route.IsValid() && Source && Source->Route.IsValid())
    {
        Route = Source->Route;
    }
    bStartLocked = true;
    bPlacementDone = true;
    LastPreviewTransform = GetActorTransform();
    RouteClearance.Reset();
    if (Route.IsValid())
    {
        Route.MakeClearance(RouteClearance);
    }
    if (const AStreet16Flexible* Defaults = GetFlexibleDefaults())
    {
        UpdatePieces(*this, Defaults->GetSection(Route.ThicknessIndex), Defaults->AsphaltOverride, Route, true, Pieces);
        Defaults->UpdateFurniture(*this, Route, true, Furniture);
    }
    SetMaterialState(GetHologramMaterialState());
}

void AStreet16FlexibleHologram::SerializeConstructMessage(FArchive& Archive, FNetConstructionID Id)
{
    Super::SerializeConstructMessage(Archive, Id);
    Archive << Route.End << Route.EndYaw;
    const AStreet16Flexible* Defaults = GetFlexibleDefaults();
    if (Defaults && !Defaults->ThicknessSections.IsEmpty())
    {
        Archive << Route.ThicknessIndex;
        Route.ThicknessIndex = FMath::Min<uint8>(Route.ThicknessIndex, 2);
    }
    if (Defaults && Defaults->bHasPiers)
    {
        // Le quote del terreno misurate dal client viaggiano con la posa: il server non rifà la misura.
        Archive << Route.PierGround;
        SanitizePierGround(Route.PierGround);
    }
    if (Archive.IsLoading())
    {
        bStartLocked = true;
        bPlacementDone = true; // copia sul server o in attesa di conferma: la posa è finita, l'ingombro va controllato
        RouteClearance.Reset();
        if (Route.IsValid())
        {
            Route.MakeClearance(RouteClearance);
        }
    }
}

void AStreet16FlexibleHologram::CheckValidFloor()
{
    if (!Route.IsValid() || (!bStartLocked && !bValidStart))
    {
        AddConstructDisqualifier(UFGCDInvalidPlacement::StaticClass());
    }
}

void AStreet16FlexibleHologram::ConfigureActor(AFGBuildable* Building) const
{
    Super::ConfigureActor(Building);
    if (AStreet16Flexible* Road = Cast<AStreet16Flexible>(Building))
    {
        Road->SetRoute(Route);
    }
}

int32 AStreet16FlexibleHologram::GetBaseCostMultiplier() const
{
    const int32 Sections = Route.IsValid() ? Route.GetPieceCount() : 1;
    return Sections * (1 << FMath::Min<uint8>(Route.ThicknessIndex, 2));
}

const AStreet16Flexible* AStreet16FlexibleHologram::GetFlexibleDefaults() const
{
    const TSubclassOf<AActor> BuildClass = GetBuildClass();
    return BuildClass ? Cast<AStreet16Flexible>(BuildClass->GetDefaultObject()) : nullptr;
}

void AStreet16FlexibleHologram::GetSupportedBuildModes_Implementation(
    TArray<TSubclassOf<UFGBuildGunModeDescriptor>>& Modes) const
{
    const AStreet16Flexible* Defaults = GetFlexibleDefaults();
    if (!Defaults || Defaults->ThicknessModes.IsEmpty())
    {
        Super::GetSupportedBuildModes_Implementation(Modes);
        return;
    }
    for (const TSubclassOf<UFGHologramBuildModeDescriptor>& Mode : Defaults->ThicknessModes)
    {
        Modes.Add(Mode);
    }
}

void AStreet16FlexibleHologram::OnBuildModeChanged(TSubclassOf<UFGHologramBuildModeDescriptor> Mode)
{
    Super::OnBuildModeChanged(Mode);
    if (const AStreet16Flexible* Defaults = GetFlexibleDefaults())
    {
        const int32 Index = Defaults->ThicknessModes.IndexOfByKey(Mode);
        if (Index != INDEX_NONE && Route.ThicknessIndex != Index)
        {
            Route.ThicknessIndex = Index;
            UpdatePreview();
        }
    }
}

TSubclassOf<UFGHologramBuildModeDescriptor> AStreet16FlexibleHologram::SampleBuildGunMode(AFGBuildable* Building) const
{
    const AStreet16Flexible* Road = Cast<AStreet16Flexible>(Building);
    if (Road && Road->ThicknessModes.IsValidIndex(Road->Route.ThicknessIndex))
    {
        return Road->ThicknessModes[Road->Route.ThicknessIndex];
    }
    return Super::SampleBuildGunMode(Building);
}

void AStreet16FlexibleHologram::GetClearanceData(TArray<const FFGClearanceData*>& Data) const
{
    // Al passo 3 la quota dell'arrivo non è ancora decisa: l'ingombro si controlla al passo 4, oppure subito
    // se l'arrivo è agganciato a un'estremità di strada (lì il clic costruisce).
    if (bRaisingEnd || bPlacementDone || (bStartLocked && mSnappedBuilding))
    {
        for (const FFGClearanceData& Box : RouteClearance)
        {
            Data.Add(&Box);
        }
    }
}

void AStreet16FlexibleHologram::SetMaterialState(EHologramMaterialState State)
{
    Super::SetMaterialState(State);
    for (USplineMeshComponent* Piece : Pieces)
    {
        Piece->SetCustomDepthStencilValue(GetStencilForHologramMaterialState(State));
    }
    for (UStaticMeshComponent* Component : Furniture.Meshes)
    {
        Component->SetCustomDepthStencilValue(GetStencilForHologramMaterialState(State));
    }
    for (UStaticMeshComponent* Component : Furniture.Lamps)
    {
        Component->SetCustomDepthStencilValue(GetStencilForHologramMaterialState(State));
    }
}

void AStreet16FlexibleHologram::UpdateRoute(const FVector& End, double WorldYaw)
{
    const FVector LocalEnd = GetActorTransform().InverseTransformPosition(End);
    const float LocalYaw = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, WorldYaw);
    if (!Route.End.Equals(LocalEnd, 0.05) || !FMath::IsNearlyEqual(Route.EndYaw, LocalYaw, 0.01f))
    {
        Route.End = LocalEnd;
        Route.EndYaw = LocalYaw;
        UpdatePreview();
    }
}

void AStreet16FlexibleHologram::RefreshStartPreview()
{
    // Prima del primo clic il tratto locale non cambia mentre l'ologramma si sposta: per i piloni
    // la misura del terreno va rifatta quando cambia il punto di partenza.
    const AStreet16Flexible* Defaults = GetFlexibleDefaults();
    if (Defaults && Defaults->bHasPiers &&
        (!GetActorLocation().Equals(LastPreviewTransform.GetLocation(), 1.0) ||
         !FMath::IsNearlyZero(FRotator::NormalizeAxis(GetActorRotation().Yaw - LastPreviewTransform.Rotator().Yaw), 0.1)))
    {
        UpdatePreview();
    }
}

void AStreet16FlexibleHologram::UpdatePreview()
{
    LastPreviewTransform = GetActorTransform();
    RouteClearance.Reset();
    if (Route.IsValid())
    {
        Route.MakeClearance(RouteClearance);
    }
    const AStreet16Flexible* Defaults = GetFlexibleDefaults();
    if (Defaults)
    {
        if (Defaults->bHasPiers && IsLocalHologram())
        {
            Defaults->MeasurePierGround(*this, Route);
        }
        UpdatePieces(*this, Defaults->GetSection(Route.ThicknessIndex), Defaults->AsphaltOverride, Route, true, Pieces);
        Defaults->UpdateFurniture(*this, Route, true, Furniture);
    }
    SetMaterialState(GetHologramMaterialState());
}
