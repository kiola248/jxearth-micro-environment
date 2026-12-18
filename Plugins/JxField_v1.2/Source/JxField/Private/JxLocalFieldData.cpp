#include "JxLocalFieldData.h"

#include "Misc/Paths.h"
#include <netcdf>
#include <initializer_list>

namespace JxLocalField
{
    bool Fail(FString& Error, const FString& Message)
    {
        Error = Message;
        return false;
    }

    bool IsValidAxis(const TArray<float>& Axis, const TCHAR* Name, FString& Error)
    {
        for (int32 I = 1; I < Axis.Num(); ++I)
        {
            if (Axis[I] <= Axis[I - 1])
            {
                return Fail(Error, FString::Printf(
                    TEXT("Coordinate %s must be strictly increasing (indices %d and %d)."), Name, I - 1, I));
            }
        }
        return !Axis.IsEmpty();
    }

    bool ReadVariable(const netCDF::NcFile& File, const char* Name,
        std::initializer_list<const char*> DimensionNames,
        std::initializer_list<const TCHAR*> CompatibleUnits,
        int32 ExpectedCount, TArray<float>& Output, FString& Error)
    {
        const FString VariableName = UTF8_TO_TCHAR(Name);
        const auto Variables = File.getVars();
        const auto FoundVariable = Variables.find(Name);
        if (FoundVariable == Variables.end())
        {
            return Fail(Error, FString::Printf(TEXT("Required variable '%s' is missing."), *VariableName));
        }
        const netCDF::NcVar& Variable = FoundVariable->second;
        const auto Dimensions = Variable.getDims();
        if (Dimensions.size() != DimensionNames.size())
        {
            return Fail(Error, FString::Printf(TEXT("Variable '%s' has an unsupported dimension count."), *VariableName));
        }
        int32 DimensionIndex = 0;
        int64 Count = 1;
        for (const char* ExpectedName : DimensionNames)
        {
            const netCDF::NcDim& Dimension = Dimensions[DimensionIndex++];
            if (Dimension.getName() != ExpectedName)
            {
                return Fail(Error, FString::Printf(
                    TEXT("Variable '%s' dimension %d must be '%s', found '%s'."),
                    *VariableName, DimensionIndex - 1, UTF8_TO_TCHAR(ExpectedName),
                    UTF8_TO_TCHAR(Dimension.getName().c_str())));
            }
            const size_t Size = Dimension.getSize();
            if (Size == 0 || Size > static_cast<size_t>(MAX_int32) || Count > MAX_int32 / static_cast<int64>(Size))
            {
                return Fail(Error, FString::Printf(TEXT("Variable '%s' exceeds supported array sizes."), *VariableName));
            }
            Count *= static_cast<int64>(Size);
        }
        if (Count != ExpectedCount)
        {
            return Fail(Error, FString::Printf(TEXT("Variable '%s' does not match the declared grid."), *VariableName));
        }
        const nc_type Type = Variable.getType().getId();
        if (Type != NC_FLOAT && Type != NC_DOUBLE)
        {
            return Fail(Error, FString::Printf(TEXT("Variable '%s' must contain physical floating-point values."), *VariableName));
        }

        const auto Attributes = Variable.getAtts();
        const auto UnitsAttribute = Attributes.find("units");
        if (UnitsAttribute == Attributes.end())
        {
            return Fail(Error, FString::Printf(TEXT("Variable '%s' has no units attribute."), *VariableName));
        }
        std::string UnitsText;
        UnitsAttribute->second.getValues(UnitsText);
        FString Units = UTF8_TO_TCHAR(UnitsText.c_str());
        Units.TrimStartAndEndInline();
        bool bCompatibleUnits = false;
        for (const TCHAR* ExpectedUnits : CompatibleUnits)
        {
            bCompatibleUnits |= Units.Equals(ExpectedUnits, ESearchCase::IgnoreCase);
        }
        if (!bCompatibleUnits)
        {
            return Fail(Error, FString::Printf(TEXT("Variable '%s' has unsupported units '%s'."), *VariableName, *Units));
        }
        // Reading packed data without CF decoding silently changes physical values.
        // The supported exporter stores unpacked float32, so fail explicitly instead.
        for (const char* AttributeName : {"scale_factor", "add_offset"})
        {
            const auto Attribute = Attributes.find(AttributeName);
            if (Attribute != Attributes.end())
            {
                if (Attribute->second.getAttLength() != 1)
                {
                    return Fail(Error, FString::Printf(TEXT("Variable '%s' has an invalid packing attribute."), *VariableName));
                }
                double Value = 0;
                Attribute->second.getValues(&Value);
                const double Identity = std::string(AttributeName) == "scale_factor" ? 1.0 : 0.0;
                if (Value != Identity)
                {
                    return Fail(Error, FString::Printf(TEXT("Variable '%s' uses unsupported packed values (%s)."),
                        *VariableName, UTF8_TO_TCHAR(AttributeName)));
                }
            }
        }

        TArray<float> FillValues;
        FillValues.Add(NC_FILL_FLOAT);
        for (const char* AttributeName : {"_FillValue", "missing_value"})
        {
            const auto Attribute = Attributes.find(AttributeName);
            if (Attribute != Attributes.end())
            {
                const size_t Length = Attribute->second.getAttLength();
                if (Length > static_cast<size_t>(MAX_int32))
                {
                    return Fail(Error, FString::Printf(TEXT("Variable '%s' has too many missing-value markers."), *VariableName));
                }
                TArray<float> Values;
                Values.SetNumUninitialized(static_cast<int32>(Length));
                if (Length > 0)
                {
                    Attribute->second.getValues(Values.GetData());
                    FillValues.Append(Values);
                }
            }
        }

        Output.SetNumUninitialized(ExpectedCount);
        Variable.getVar(Output.GetData());
        for (int32 Index = 0; Index < Output.Num(); ++Index)
        {
            const float Value = Output[Index];
            if (!FMath::IsFinite(Value) || FillValues.Contains(Value))
            {
                return Fail(Error, FString::Printf(TEXT("Variable '%s' has a nonfinite or missing value at flat index %d."),
                    *VariableName, Index));
            }
        }
        return true;
    }
}

bool FJxLocalFieldData::LoadFromNc(const FString& Filename, FString& Error)
{
    *this = FJxLocalFieldData();
    Error.Reset();
    try
    {
        FJxLocalFieldData Loaded;
        const FString FullFilename = FPaths::ConvertRelativePathToFull(Filename);
        const netCDF::NcFile File(TCHAR_TO_UTF8(*FullFilename), netCDF::NcFile::read);
        const auto Dimensions = File.getDims();
        const char* Names[] = {"x", "y", "z", "time"};
        int32* Sizes[] = {&Loaded.Nx, &Loaded.Ny, &Loaded.Nz, &Loaded.Nt};
        int64 TotalCount = 1;
        for (int32 AxisIndex = 0; AxisIndex < 4; ++AxisIndex)
        {
            const auto Dimension = Dimensions.find(Names[AxisIndex]);
            if (Dimension == Dimensions.end())
            {
                return JxLocalField::Fail(Error, FString::Printf(TEXT("Required dimension '%s' is missing."), UTF8_TO_TCHAR(Names[AxisIndex])));
            }
            const size_t Count = Dimension->second.getSize();
            if (Count == 0 || Count > static_cast<size_t>(MAX_int32) || TotalCount > MAX_int32 / static_cast<int64>(Count))
            {
                return JxLocalField::Fail(Error, TEXT("NetCDF grid is empty or exceeds the supported array size."));
            }
            *Sizes[AxisIndex] = static_cast<int32>(Count);
            TotalCount *= static_cast<int64>(Count);
        }

        using namespace JxLocalField;
        if (!ReadVariable(File, "x", {"x"}, {TEXT("m local"), TEXT("m")}, Loaded.Nx, Loaded.X, Error)
            || !ReadVariable(File, "y", {"y"}, {TEXT("m local"), TEXT("m")}, Loaded.Ny, Loaded.Y, Error)
            || !ReadVariable(File, "z", {"z"}, {TEXT("m above ground level"), TEXT("m AGL")}, Loaded.Nz, Loaded.Z, Error)
            || !ReadVariable(File, "time", {"time"}, {TEXT("seconds since simulation start"), TEXT("s")}, Loaded.Nt, Loaded.Times, Error)
            || !IsValidAxis(Loaded.X, TEXT("x"), Error)
            || !IsValidAxis(Loaded.Y, TEXT("y"), Error)
            || !IsValidAxis(Loaded.Z, TEXT("z"), Error)
            || !IsValidAxis(Loaded.Times, TEXT("time"), Error)
            || !ReadVariable(File, "terrain", {"y", "x"}, {TEXT("m")}, Loaded.Nx * Loaded.Ny, Loaded.Terrain, Error)
            || !ReadVariable(File, "pm25", {"time", "z", "y", "x"}, {TEXT("ug m-3"), TEXT("ug/m3")},
                static_cast<int32>(TotalCount), Loaded.Concentration, Error)
            || !ReadVariable(File, "u", {"time", "z", "y", "x"}, {TEXT("m s-1"), TEXT("m/s")},
                static_cast<int32>(TotalCount), Loaded.U, Error)
            || !ReadVariable(File, "v", {"time", "z", "y", "x"}, {TEXT("m s-1"), TEXT("m/s")},
                static_cast<int32>(TotalCount), Loaded.V, Error)
            || !ReadVariable(File, "w", {"time", "z", "y", "x"}, {TEXT("m s-1"), TEXT("m/s")},
                static_cast<int32>(TotalCount), Loaded.W, Error))
        {
            return false;
        }
        Loaded.MinConcentration = Loaded.MaxConcentration = Loaded.Concentration[0];
        for (const float Value : Loaded.Concentration)
        {
            Loaded.MinConcentration = FMath::Min(Loaded.MinConcentration, Value);
            Loaded.MaxConcentration = FMath::Max(Loaded.MaxConcentration, Value);
        }
        const auto Attributes = File.getAtts();
        const auto Signature = Attributes.find("input_signature");
        if (Signature != Attributes.end())
        {
            std::string Text;
            Signature->second.getValues(Text);
            Loaded.InputSignature = UTF8_TO_TCHAR(Text.c_str());
        }
        *this = MoveTemp(Loaded);
        return true;
    }
    catch (const netCDF::exceptions::NcException& Exception)
    {
        return JxLocalField::Fail(Error, FString::Printf(TEXT("NetCDF could not load '%s': %s"), *Filename, UTF8_TO_TCHAR(Exception.what())));
    }
    catch (const std::exception& Exception)
    {
        return JxLocalField::Fail(Error, FString::Printf(TEXT("Could not load '%s': %s"), *Filename, UTF8_TO_TCHAR(Exception.what())));
    }
}

bool FJxLocalFieldData::AxisBracket(const TArray<float>& Axis, double Value,
    int32& A, int32& B, float& Weight)
{
    A = B = 0;
    Weight = 0.f;
    if (Axis.IsEmpty() || !FMath::IsFinite(Value) || Value < Axis[0] || Value > Axis.Last())
    {
        return false;
    }
    if (Axis.Num() == 1)
    {
        return true;
    }
    int32 Low = 0;
    int32 High = Axis.Num() - 1;
    while (High - Low > 1)
    {
        const int32 Middle = Low + (High - Low) / 2;
        if (Value < Axis[Middle])
        {
            High = Middle;
        }
        else
        {
            Low = Middle;
        }
    }
    A = Low;
    B = High;
    Weight = static_cast<float>((Value - Axis[A]) / (static_cast<double>(Axis[B]) - Axis[A]));
    return true;
}

void FJxLocalFieldData::TimeBracket(double Time, int32& A, int32& B, float& Weight) const
{
    A = B = 0;
    Weight = 0.f;
    if (!Times.IsEmpty() && FMath::IsFinite(Time))
    {
        AxisBracket(Times, FMath::Clamp(Time, static_cast<double>(Times[0]), static_cast<double>(Times.Last())), A, B, Weight);
    }
}

bool FJxLocalFieldData::SampleTerrain(double XMetres, double YMetres, float& Height) const
{
    Height = 0.f;
    if (Nx <= 0 || Ny <= 0 || X.Num() != Nx || Y.Num() != Ny || Terrain.Num() != static_cast<int64>(Nx) * Ny)
    {
        return false;
    }
    int32 X0, X1, Y0, Y1;
    float Fx, Fy;
    if (!AxisBracket(X, XMetres, X0, X1, Fx) || !AxisBracket(Y, YMetres, Y0, Y1, Fy))
    {
        return false;
    }
    Height = FMath::Lerp(FMath::Lerp(Terrain[Y0 * Nx + X0], Terrain[Y0 * Nx + X1], Fx),
        FMath::Lerp(Terrain[Y1 * Nx + X0], Terrain[Y1 * Nx + X1], Fx), Fy);
    return true;
}

bool FJxLocalFieldData::Sample(const FVector& AbsolutePositionMeters, double TimeSeconds,
    float& OutConcentration, FVector& OutVelocity) const
{
    OutConcentration = 0.f;
    OutVelocity = FVector::ZeroVector;
    const int64 ExpectedCount = static_cast<int64>(Nx) * Ny * Nz * Nt;
    if (!FMath::IsFinite(TimeSeconds) || Nz <= 0 || Nt <= 0 || Z.Num() != Nz || Times.Num() != Nt
        || Concentration.Num() != ExpectedCount || U.Num() != ExpectedCount
        || V.Num() != ExpectedCount || W.Num() != ExpectedCount)
    {
        return false;
    }
    float Ground;
    if (!SampleTerrain(AbsolutePositionMeters.X, AbsolutePositionMeters.Y, Ground))
    {
        return false;
    }
    int32 X0, X1, Y0, Y1, Z0, Z1, T0, T1;
    float Fx, Fy, Fz, Ft;
    if (!AxisBracket(X, AbsolutePositionMeters.X, X0, X1, Fx)
        || !AxisBracket(Y, AbsolutePositionMeters.Y, Y0, Y1, Fy)
        || !AxisBracket(Z, AbsolutePositionMeters.Z - static_cast<double>(Ground), Z0, Z1, Fz))
    {
        return false;
    }
    TimeBracket(TimeSeconds, T0, T1, Ft);
    const auto Interpolate = [&](const TArray<float>& Values)
    {
        const auto XY = [&](int32 TimeIndex, int32 HeightIndex)
        {
            const int32 Base = (TimeIndex * Nz + HeightIndex) * Ny * Nx;
            return FMath::Lerp(
                FMath::Lerp(Values[Base + Y0 * Nx + X0], Values[Base + Y0 * Nx + X1], Fx),
                FMath::Lerp(Values[Base + Y1 * Nx + X0], Values[Base + Y1 * Nx + X1], Fx), Fy);
        };
        return FMath::Lerp(FMath::Lerp(XY(T0, Z0), XY(T0, Z1), Fz),
            FMath::Lerp(XY(T1, Z0), XY(T1, Z1), Fz), Ft);
    };
    OutConcentration = Interpolate(Concentration);
    OutVelocity = FVector(Interpolate(U), Interpolate(V), Interpolate(W));
    return true;
}
