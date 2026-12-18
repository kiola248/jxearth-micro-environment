#pragma once

#include "CoreMinimal.h"

class UStaticMeshComponent;

namespace JxLocalGround
{
/** Endpoint-aligned XY grid; heights are absolute UE world Z centimetres. */
struct FRasterResult
{
    TArray<float> Heights;
    TArray<float> Mask;
    float MinWorldZCm = 0.f;
    float MaxWorldZCm = 0.f;
    float CoveragePercent = 0.f;
    int64 TriangleCount = 0;
};

/**
 * Deterministic highest surface from the supplied terrain components.
 * In the editor, prefer HiRes/source LOD0 with asset build scale applied;
 * otherwise use CPU render LOD0. This avoids simplified Nanite fallback meshes.
 * This is a game-thread editor preparation operation, independent of Nanite
 * streaming, camera orientation, render target depth and collision meshes.
 * The caller filters Components to terrain assets; buildings are not inferred.
 * OriginCm maps (0,0) NC metres to UE XY. Bounds=(xmin,ymin,xmax,ymax) metres.
 * Node (0,0) is exactly (xmin,ymin); node (Nx-1,Ny-1) is (xmax,ymax).
 * Missing support has Mask=0, Height=0. Out is published only on success.
 * Cooked meshes must retain CPU geometry; otherwise an actionable error returns.
 */
bool RasterizeTerrain(const TArray<UStaticMeshComponent*>& Components,
    const FVector& OriginCm, const FVector4& BoundsXYMetres,
    int32 Nx, int32 Ny, FRasterResult& Out, FString& Error);
}
