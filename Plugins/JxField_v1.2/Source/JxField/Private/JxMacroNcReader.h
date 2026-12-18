#pragma once
// Engine-independent reader: tests and UE use exactly the same decoding/regridding.
#include <array>
#include <string>
#include <vector>

namespace JxMacroNc
{
struct Bracket { int A = 0, B = 0; double Alpha = 0; };
Bracket FindTime(const std::vector<double>& Times, double UnixSeconds);
std::string CanonicalName(std::string Name);

class Reader
{
public:
    explicit Reader(const std::string& Path, bool Utf8MemoryFile = false);
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    int Nx = 0, Ny = 0, Nz = 0, Nt = 0;
    std::vector<double> Times; // UTC Unix seconds, decoded using the units attribute.
    std::vector<float> LatAxis, LonAxis; // regular target grid, not source coordinate axes
    std::vector<std::string> Variables;
    double South = 0, North = 0, West = 0, East = 0;
    std::string Resolve(const std::string& Requested) const;
    std::string Units(const std::string& Variable) const;
    int Layers(const std::string& Variable) const;
    // NaNs remain invalid. No extrapolation or interpolation across missing contributors.
    std::vector<float> ReadFrame(const std::string& Variable, int Frame) const;
private:
    struct Weight { std::array<int,3> Index{{-1,-1,-1}}; std::array<double,3> Value{}; };
    std::vector<char> FileImage; // owns the Unicode-safe read-only memory file until nc_close
    int File = -1, TimeDim = -1, LayerDim = -1, YDim = -1, XDim = -1;
    std::vector<Weight> Map;
    int VariableId(const std::string& Name) const;
    std::vector<int> Dimensions(int Variable) const;
    std::string TextAttribute(int Variable, const char* Name) const;
    std::vector<double> ReadDecoded(int Variable, const std::vector<size_t>& Start,
        const std::vector<size_t>& Count) const;
    void BuildMap(const std::vector<double>& Lat, const std::vector<double>& Lon);
};
}
