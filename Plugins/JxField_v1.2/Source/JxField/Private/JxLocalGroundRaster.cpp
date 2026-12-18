#include "JxLocalGroundRaster.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "StaticMeshResources.h"
#if WITH_EDITOR
#include "MeshDescription.h"
#include "StaticMeshCompiler.h"
#endif

namespace JxLocalGround
{
namespace
{
bool Fail(FString& Error, const FString& Message)
{
    Error = Message;
    return false;
}

double Cross2(double AX, double AY, double BX, double BY)
{
    return AX * BY - AY * BX;
}

bool Finite(const FVector3d& V)
{
    return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
}
}

bool RasterizeTerrain(const TArray<UStaticMeshComponent*>& Components,
    const FVector& OriginCm, const FVector4& BoundsXYMetres,
    int32 Nx, int32 Ny, FRasterResult& Out, FString& Error)
{
    Out = FRasterResult();
    Error.Reset();
    if (!IsInGameThread())
        return Fail(Error, TEXT("Terrain rasterization must run on the game thread."));
    if (Components.IsEmpty())
        return Fail(Error, TEXT("No terrain mesh components were supplied."));
    if (Nx < 2 || Ny < 2 || Nx > 8192 || Ny > 8192)
        return Fail(Error, TEXT("Terrain grid dimensions must be between 2 and 8192."));
    const double XMin = BoundsXYMetres.X, YMin = BoundsXYMetres.Y;
    const double XMax = BoundsXYMetres.Z, YMax = BoundsXYMetres.W;
    if (!FMath::IsFinite(XMin) || !FMath::IsFinite(YMin) ||
        !FMath::IsFinite(XMax) || !FMath::IsFinite(YMax) ||
        XMax <= XMin || YMax <= YMin || !Finite(FVector3d(OriginCm)))
        return Fail(Error, TEXT("Terrain XY bounds and origin must be finite and increasing."));

#if WITH_EDITOR
    // Complete these mesh builds before examining source or render geometry.
    // The viewport/Nanite streaming state is intentionally not involved.
    TArray<UStaticMesh*> PendingMeshes;
    for (UStaticMeshComponent* Component : Components)
    {
        if (IsValid(Component) && Component->GetStaticMesh() && Component->GetStaticMesh()->IsCompiling())
            PendingMeshes.AddUnique(Component->GetStaticMesh());
    }
    if (!PendingMeshes.IsEmpty())
        FStaticMeshCompilingManager::Get().FinishCompilation(PendingMeshes);
#endif

    const double GridStartX = OriginCm.X + XMin * 100.0;
    const double GridStartY = OriginCm.Y + YMin * 100.0;
    const double InvStepX = (Nx - 1.0) / ((XMax - XMin) * 100.0);
    const double InvStepY = (Ny - 1.0) / ((YMax - YMin) * 100.0);
    const int32 Count = Nx * Ny;
    FRasterResult Result;
    Result.Heights.Init(0.f, Count);
    Result.Mask.Init(0.f, Count);
    constexpr double EdgeTolerance = 1.0e-10;
    constexpr double BoundsTolerance = 1.0e-7;

    for (UStaticMeshComponent* Component : Components)
    {
        if (!IsValid(Component) || !IsValid(Component->GetStaticMesh()))
            return Fail(Error, TEXT("A supplied terrain component or static mesh is invalid."));
        UStaticMesh* Mesh = Component->GetStaticMesh();
        const FTransform Transform = Component->GetComponentTransform();
        TArray<FVector3d> Vertices;
        TArray<uint32> TriangleIndices;
        auto ToGrid = [&](const FVector& Local) -> FVector3d
        {
            const FVector World = Transform.TransformPosition(Local);
            return FVector3d((World.X - GridStartX) * InvStepX,
                (World.Y - GridStartY) * InvStepY, World.Z);
        };

#if WITH_EDITOR
        // Nanite render LOD0 may be a simplified fallback. Prefer the same
        // maximum-quality source geometry that GeometryScript's MaxAvailable
        // uses, so terrain height does not depend on Nanite fallback settings.
        const FMeshDescription* Source = nullptr;
        FVector BuildScale = FVector::OneVector;
        if (Mesh->IsHiResMeshDescriptionValid())
        {
            Source = Mesh->GetHiResMeshDescription();
            BuildScale = Mesh->GetHiResSourceModel().BuildSettings.BuildScale3D;
        }
        else if (Mesh->GetNumSourceModels() > 0 && Mesh->IsMeshDescriptionValid(0))
        {
            Source = Mesh->GetMeshDescription(0);
            BuildScale = Mesh->GetSourceModel(0).BuildSettings.BuildScale3D;
        }
        if (Source && Source->Triangles().Num() > 0)
        {
            if (!Finite(FVector3d(BuildScale)))
                return Fail(Error, FString::Printf(TEXT("Terrain mesh %s has non-finite build scale."), *Mesh->GetPathName()));
            // MeshDescription IDs can contain holes. Preserve their array
            // indices rather than assuming a dense range of vertex IDs.
            Vertices.SetNumZeroed(Source->Vertices().GetArraySize());
            for (FVertexID ID : Source->Vertices().GetElementIDs())
            {
                Vertices[ID.GetValue()] = ToGrid(FVector(Source->GetVertexPosition(ID)) * BuildScale);
                if (!Finite(Vertices[ID.GetValue()]))
                    return Fail(Error, FString::Printf(TEXT("Terrain mesh %s contains a non-finite source vertex or transform."), *Mesh->GetPathName()));
            }
            TriangleIndices.Reserve(Source->Triangles().Num() * 3);
            for (FTriangleID ID : Source->Triangles().GetElementIDs())
                for (FVertexID VertexID : Source->GetTriangleVertices(ID))
                    TriangleIndices.Add(static_cast<uint32>(VertexID.GetValue()));
        }
#endif
        if (TriangleIndices.IsEmpty())
        {
            const FStaticMeshRenderData* RenderData = Mesh->GetRenderData();
            if (!RenderData || !RenderData->LODResources.IsValidIndex(0))
                return Fail(Error, FString::Printf(TEXT("Terrain mesh %s has no LOD0 render geometry."), *Mesh->GetPathName()));

            // Hold the LOD resource while reading it, so streamed LOD disposal cannot
            // invalidate the source geometry during this preparation operation.
            const TRefCountPtr<const FStaticMeshLODResources> LODRef(&RenderData->LODResources[0]);
            const FStaticMeshLODResources& LOD = *LODRef;
            const FPositionVertexBuffer& Positions = LOD.VertexBuffers.PositionVertexBuffer;
            if (!Positions.GetVertexData() || Positions.GetNumVertices() == 0 ||
                LOD.IndexBuffer.GetIndexDataSize() == 0)
            {
                return Fail(Error, FString::Printf(
                    TEXT("Terrain mesh %s has no CPU LOD0 positions/indices. Bake in the editor after loading it, or retain Allow CPU Access for cooked baking."),
                    *Mesh->GetPathName()));
            }
            const FIndexArrayView Indices = LOD.IndexBuffer.GetArrayView();
            if (Indices.Num() < 3 || Indices.Num() % 3 != 0)
                return Fail(Error, FString::Printf(TEXT("Terrain mesh %s has an invalid triangle index buffer."), *Mesh->GetPathName()));

            Vertices.SetNumUninitialized(Positions.GetNumVertices());
            for (int32 I = 0; I < Vertices.Num(); ++I)
            {
                Vertices[I] = ToGrid(FVector(Positions.VertexPosition(I)));
                if (!Finite(Vertices[I]))
                    return Fail(Error, FString::Printf(TEXT("Terrain mesh %s contains a non-finite vertex or transform."), *Mesh->GetPathName()));
            }
            TriangleIndices.Reserve(Indices.Num());
            for (int32 I = 0; I < Indices.Num(); ++I)
                TriangleIndices.Add(Indices[I]);
        }

        for (int32 T = 0; T < TriangleIndices.Num(); T += 3)
        {
            const uint32 IA = TriangleIndices[T], IB = TriangleIndices[T + 1], IC = TriangleIndices[T + 2];
            if (IA >= static_cast<uint32>(Vertices.Num()) || IB >= static_cast<uint32>(Vertices.Num()) || IC >= static_cast<uint32>(Vertices.Num()))
                return Fail(Error, FString::Printf(TEXT("Terrain mesh %s references an out-of-range vertex."), *Mesh->GetPathName()));
            const FVector3d& A = Vertices[IA];
            const FVector3d& B = Vertices[IB];
            const FVector3d& C = Vertices[IC];
            const double ABX = B.X - A.X, ABY = B.Y - A.Y;
            const double ACX = C.X - A.X, ACY = C.Y - A.Y;
            const double Determinant = Cross2(ABX, ABY, ACX, ACY);
            // A vertical wall or degenerate triangle has no terrain XY area.
            if (FMath::Abs(Determinant) <= 1.0e-12)
                continue;
            ++Result.TriangleCount;

            const double MinX = FMath::Min3(A.X, B.X, C.X), MaxX = FMath::Max3(A.X, B.X, C.X);
            const double MinY = FMath::Min3(A.Y, B.Y, C.Y), MaxY = FMath::Max3(A.Y, B.Y, C.Y);
            if (MaxX < -BoundsTolerance || MaxY < -BoundsTolerance ||
                MinX > Nx - 1.0 + BoundsTolerance || MinY > Ny - 1.0 + BoundsTolerance)
                continue;
            // Clamp in floating point before converting, protecting conversions
            // from source vertices far outside this NC footprint.
            const int32 X0 = FMath::CeilToInt(FMath::Max(0.0, MinX - BoundsTolerance));
            const int32 X1 = FMath::FloorToInt(FMath::Min(Nx - 1.0, MaxX + BoundsTolerance));
            const int32 Y0 = FMath::CeilToInt(FMath::Max(0.0, MinY - BoundsTolerance));
            const int32 Y1 = FMath::FloorToInt(FMath::Min(Ny - 1.0, MaxY + BoundsTolerance));
            const double InverseDeterminant = 1.0 / Determinant;
            for (int32 Y = Y0; Y <= Y1; ++Y)
            {
                const double PY = Y - A.Y;
                for (int32 X = X0; X <= X1; ++X)
                {
                    const double PX = X - A.X;
                    const double WB = Cross2(PX, PY, ACX, ACY) * InverseDeterminant;
                    const double WC = Cross2(ABX, ABY, PX, PY) * InverseDeterminant;
                    const double WA = 1.0 - WB - WC;
                    if (WA < -EdgeTolerance || WB < -EdgeTolerance || WC < -EdgeTolerance)
                        continue;
                    const double WorldZ = WA * A.Z + WB * B.Z + WC * C.Z;
                    if (!FMath::IsFinite(WorldZ))
                        continue;
                    const int32 I = Y * Nx + X;
                    // Both windings are accepted; overlapping terrain meshes
                    // resolve to the highest surface, like a vertical ray cast.
                    if (Result.Mask[I] == 0.f || WorldZ > Result.Heights[I])
                    {
                        Result.Heights[I] = static_cast<float>(WorldZ);
                        Result.Mask[I] = 1.f;
                    }
                }
            }
        }
    }

    int32 ValidCount = 0;
    Result.MinWorldZCm = TNumericLimits<float>::Max();
    Result.MaxWorldZCm = TNumericLimits<float>::Lowest();
    for (int32 I = 0; I < Count; ++I)
    {
        if (Result.Mask[I] > 0.f)
        {
            ++ValidCount;
            Result.MinWorldZCm = FMath::Min(Result.MinWorldZCm, Result.Heights[I]);
            Result.MaxWorldZCm = FMath::Max(Result.MaxWorldZCm, Result.Heights[I]);
        }
    }
    if (ValidCount == 0)
        return Fail(Error, TEXT("No terrain triangles cover the requested NC XY grid."));
    Result.CoveragePercent = 100.f * static_cast<float>(ValidCount) / static_cast<float>(Count);
    Out = MoveTemp(Result);
    return true;
}
}
