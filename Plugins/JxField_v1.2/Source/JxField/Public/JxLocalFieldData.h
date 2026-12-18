#pragma once

#include "CoreMinimal.h"

/**
 * Physical values from a local-metre, terrain-following OpenFOAM NetCDF export.
 * Field arrays use C order: ((time * Nz + z) * Ny + y) * Nx + x.
 * X/Y are local metres, Z is metres above the NC terrain, Times is seconds.
 * No display scaling, background subtraction, or concentration clipping is applied.
 */
struct JXFIELD_API FJxLocalFieldData
{
    int32 Nx = 0;
    int32 Ny = 0;
    int32 Nz = 0;
    int32 Nt = 0;

    TArray<float> X, Y, Z, Times;
    TArray<float> Terrain, Concentration, U, V, W;
    float MinConcentration = 0.f;
    float MaxConcentration = 0.f;
    FString InputSignature;

    /** On failure the object is reset to an empty state and Error describes the problem. */
    bool LoadFromNc(const FString& Filename, FString& Error);

    /**
     * Sample in the ORIGINAL NC Cartesian frame, with absolute elevation in metres.
     * Converts absolute elevation to AGL using bilinear NC terrain, then interpolates
     * nonuniform height levels and time. Time clamps to available endpoints; spatial
     * coordinates outside sample-centre support return false and zero both outputs.
     */
    bool Sample(const FVector& AbsolutePositionMeters, double TimeSeconds,
        float& OutConcentration, FVector& OutVelocity) const;

    /** Bilinear NC terrain elevation, in metres; returns false outside X/Y support. */
    bool SampleTerrain(double XMetres, double YMetres, float& Height) const;

    /** Clamped time interpolation; empty data returns A = B = 0 and Weight = 0. */
    void TimeBracket(double Time, int32& A, int32& B, float& Weight) const;

    /** Inclusive sample-centre support on a strictly increasing, finite axis. */
    static bool AxisBracket(const TArray<float>& Axis, double Value,
        int32& A, int32& B, float& Weight);
};
