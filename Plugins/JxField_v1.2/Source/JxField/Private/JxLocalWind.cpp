#include "JxLocalPollutantVolumeActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Async/ParallelFor.h"

void AJxLocalPollutantVolumeActor::Respawn(FParticle& Particle, int32 Index)
{
    Particle.Valid = false;
    Particle.Age = 0.f;
    if (Field.Nx < 1 || Field.Ny < 1 || Field.Nz < 1 || Field.Nt < 1)
    {
        return;
    }
    // Stratification guarantees representation across every exported height layer.
    // Adjacent layer midpoints delimit each stratum; the data support is never enlarged.
    const int32 Layer = Index % Field.Nz;
    const float Bottom = Layer == 0 ? Field.Z[0] : .5f * (Field.Z[Layer - 1] + Field.Z[Layer]);
    const float Top = Layer == Field.Nz - 1 ? Field.Z.Last() : .5f * (Field.Z[Layer] + Field.Z[Layer + 1]);
    for (int32 Attempt = 0; Attempt < 32; ++Attempt)
    {
        const double X = FMath::Lerp(Field.X[0], Field.X.Last(), Random.FRand());
        const double Y = FMath::Lerp(Field.Y[0], Field.Y.Last(), Random.FRand());
        float NcGround, UeGround;
        if (!Field.SampleTerrain(X, Y, NcGround) || !GroundAt(X, Y, UeGround))
        {
            continue;
        }
        Particle.Position = FVector(X, Y, static_cast<double>(NcGround) + FMath::Lerp(Bottom, Top, Random.FRand()));
        Particle.Previous = Particle.Position;
        Particle.Age = Random.FRand() * 180.f;
        Particle.Valid = true;
        return;
    }
}

void AJxLocalPollutantVolumeActor::ResetWind()
{
    Random.Initialize(20261015);
    const int32 Count = FMath::Clamp(WindParticleCount, 0, 20000);
    Particles.SetNum(Count);
    StrokeTransforms.SetNum(Count);
    WindUpdateAccumulator = 0;
    for (int32 Index = 0; Index < Count; ++Index)
    {
        Respawn(Particles[Index], Index);
    }
    UpdateWindInstances();
}

void AJxLocalPollutantVolumeActor::AdvanceWind(double FromTime, double ToTime)
{
    if (!ShowWind || Particles.IsEmpty() || !FMath::IsFinite(FromTime) || !FMath::IsFinite(ToTime) || ToTime <= FromTime)
    {
        return;
    }
    double MinimumLayerSpacing = TNumericLimits<double>::Max();
    for (int32 Layer = 1; Layer < Field.Nz; ++Layer)
    {
        MinimumLayerSpacing = FMath::Min(MinimumLayerSpacing, static_cast<double>(Field.Z[Layer]) - Field.Z[Layer - 1]);
    }
    if (Field.Nz <= 1)
    {
        MinimumLayerSpacing = 1.0;
    }
    // Random respawn stays on the game thread. Workers read immutable field/ground
    // arrays and write only their own particle, so RK2 can use independent cores.
    for (int32 Index = 0; Index < Particles.Num(); ++Index)
    {
        if (!Particles[Index].Valid)
        {
            Respawn(Particles[Index], Index);
        }
    }
    ParallelFor(Particles.Num(), [&](int32 Index)
    {
        FParticle& Particle = Particles[Index];
        double Time = FromTime;
        while (Particle.Valid && Time < ToTime)
        {
            float Concentration;
            FVector Velocity;
            if (!Field.Sample(Particle.Position, Time, Concentration, Velocity))
            {
                Particle.Valid = false;
                break;
            }
            // Integrate the original absolute-height field, including unmodified W.
            // UE ground conformity is applied only when creating display transforms.
            double Step = FMath::Min(1.0, ToTime - Time);
            Step = FMath::Min(Step, .5 * MinimumLayerSpacing / FMath::Max(Velocity.Size(), 1.e-6));
            const FVector Midpoint = Particle.Position + Velocity * (.5 * Step);
            FVector MidpointVelocity;
            if (!Field.Sample(Midpoint, Time + .5 * Step, Concentration, MidpointVelocity))
            {
                Particle.Valid = false;
                break;
            }
            const FVector Next = Particle.Position + MidpointVelocity * Step;
            // The endpoint needs domain validation only; sampling four complete
            // fields here would add a third interpolation with unused values.
            float SourceGround, DisplayGround;
            if (!FMath::IsFinite(Next.Z) || !Field.SampleTerrain(Next.X, Next.Y, SourceGround)
                || Next.Z - static_cast<double>(SourceGround) < Field.Z[0]
                || Next.Z - static_cast<double>(SourceGround) > Field.Z.Last()
                || !GroundAt(Next.X, Next.Y, DisplayGround))
            {
                Particle.Valid = false;
                break;
            }
            Particle.Previous = Particle.Position;
            Particle.Position = Next;
            Particle.Age += static_cast<float>(Step);
            Time += Step;
            if (Particle.Age > 180.f)
            {
                Particle.Valid = false;
                break;
            }
        }
    });
    for (int32 Index = 0; Index < Particles.Num(); ++Index)
    {
        if (!Particles[Index].Valid)
        {
            Respawn(Particles[Index], Index);
        }
    }
}

void AJxLocalPollutantVolumeActor::UpdateWindInstances()
{
    if (!WindStrokes)
    {
        return;
    }
    WindStrokes->SetVisibility(ShowWind);
    if (!ShowWind)
    {
        return;
    }
    StrokeTransforms.SetNum(Particles.Num());
    const FTransform Hidden(FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector);
    for (int32 Index = 0; Index < Particles.Num(); ++Index)
    {
        StrokeTransforms[Index] = Hidden;
        FParticle& Particle = Particles[Index];
        if (!Particle.Valid)
        {
            continue;
        }
        float Concentration;
        FVector Velocity;
        if (!Field.Sample(Particle.Position, SimulationTimeSeconds, Concentration, Velocity))
        {
            continue;
        }
        bool bHeadValid = false;
        const FVector Head = DisplayPosition(Particle.Position, bHeadValid);
        if (!bHeadValid)
        {
            continue;
        }
        double TrailSeconds = FMath::Clamp(static_cast<double>(WindTrailSeconds), 1.0, 40.0);
        FVector Tail;
        bool bTailValid = false;
        for (int32 Attempt = 0; Attempt < 8; ++Attempt)
        {
            const FVector PreviousPhysicalPosition = Particle.Position - Velocity * TrailSeconds;
            float PreviousConcentration;
            FVector PreviousVelocity;
            if (Field.Sample(PreviousPhysicalPosition, SimulationTimeSeconds - TrailSeconds, PreviousConcentration, PreviousVelocity))
            {
                Tail = DisplayPosition(PreviousPhysicalPosition, bTailValid);
                if (bTailValid)
                {
                    Particle.Previous = PreviousPhysicalPosition;
                    break;
                }
            }
            TrailSeconds *= .5;
        }
        if (!bTailValid)
        {
            continue;
        }
        const FVector Direction = Head - Tail;
        const double LengthCm = Direction.Size();
        if (LengthCm < 1.e-3)
        {
            continue;
        }
        // Engine BasicShapes/Cube is 100 cm wide. Its local X axis follows velocity.
        const double WidthScale = FMath::Max(static_cast<double>(WindStrokeWidthMeters), .01);
        StrokeTransforms[Index] = FTransform(Direction.Rotation().Quaternion(), (Head + Tail) * .5,
            FVector(LengthCm / 100.0, WidthScale, WidthScale));
    }
    if (WindStrokes->GetInstanceCount() != StrokeTransforms.Num())
    {
        WindStrokes->ClearInstances();
        if (!StrokeTransforms.IsEmpty())
        {
            WindStrokes->AddInstances(StrokeTransforms, false, true);
        }
    }
    else if (!StrokeTransforms.IsEmpty())
    {
        WindStrokes->BatchUpdateInstancesTransforms(0, StrokeTransforms, true, true, true);
    }
}
