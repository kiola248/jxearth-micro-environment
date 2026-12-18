// UE defaults to fast floating-point optimizations. NaN masks require IEEE comparisons.
#if defined(_MSC_VER)
#pragma float_control(precise, on, push)
#endif
#include "JxMacroNcReader.h"
#include <netcdf.h>
#include <netcdf_mem.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <cstdint>

namespace JxMacroNc
{
namespace
{
void Check(int Result) { if (Result != NC_NOERR) throw std::runtime_error(nc_strerror(Result)); }
void Require(bool Condition, const std::string& Message) { if (!Condition) throw std::runtime_error(Message); }
size_t Product(const std::vector<size_t>& Values)
{
    size_t Result = 1;
    for (size_t V : Values) {
        Require(V > 0 && Result <= static_cast<size_t>(INT32_MAX) / V, "NC array exceeds supported size");
        Result *= V;
    }
    return Result;
}
// Gregorian days since 1970-01-01, independent of process timezone.
int64_t Days(int Y, unsigned M, unsigned D)
{
    Y -= M <= 2; const int Era = (Y >= 0 ? Y : Y - 399) / 400;
    const unsigned Year = static_cast<unsigned>(Y - Era * 400);
    const unsigned Day = (153 * (M > 2 ? M - 3 : M + 9) + 2) / 5 + D - 1;
    return Era * 146097LL + Year * 365 + Year / 4 - Year / 100 + Day - 719468;
}
double TimeOrigin(const std::string& Units, double& Multiplier)
{
    const size_t At = Units.find(" since ");
    Require(At != std::string::npos, "Time must declare CF '<unit> since <UTC date>' units");
    const std::string Unit = Units.substr(0,At);
    if (Unit == "seconds" || Unit == "second" || Unit == "s") Multiplier = 1;
    else if (Unit == "hours" || Unit == "hour") Multiplier = 3600;
    else if (Unit == "days" || Unit == "day") Multiplier = 86400;
    else if (Unit == "minutes" || Unit == "minute") Multiplier = 60;
    else throw std::runtime_error("Unsupported time units: " + Units);
    std::string Date = Units.substr(At + 7); std::replace(Date.begin(),Date.end(),'T',' ');
    int Y=0,M=0,D=0,H=0,Min=0; double S=0;
    const int Parsed = std::sscanf(Date.c_str(), "%d-%d-%d %d:%d:%lf", &Y,&M,&D,&H,&Min,&S);
    Require(Parsed >= 3 && M>=1 && M<=12 && D>=1 && D<=31 && H>=0 && H<24 && Min>=0 && Min<60 && S>=0 && S<60,
        "Invalid CF time origin: " + Date);
    Require(Date.find('+') == std::string::npos && Date.find('-',10) == std::string::npos,
        "Time origins with non-UTC offsets are unsupported");
    return Days(Y,M,D)*86400.0 + H*3600 + Min*60 + S;
}
}
std::string CanonicalName(std::string Name)
{
    std::string Out;
    for (unsigned char Ch : Name) if (std::isalnum(Ch)) Out += static_cast<char>(std::toupper(Ch));
    if (Out == "PM2P5" || Out == "PM2POINT5") Out = "PM25";
    if (Out == "TEMP" || Out == "TEMPERATURE" || Out == "AIRTEMPERATURE") Out = "T";
    return Out;
}
Bracket FindTime(const std::vector<double>& Times, double T)
{
    Require(!Times.empty() && std::isfinite(T), "Empty or invalid time axis");
    if (T <= Times.front()) return {0,0,0};
    if (T >= Times.back()) { const int Last=static_cast<int>(Times.size())-1; return {Last,Last,0}; }
    const int B = static_cast<int>(std::upper_bound(Times.begin(),Times.end(),T)-Times.begin());
    return {B-1,B,(T-Times[B-1])/(Times[B]-Times[B-1])};
}
int Reader::VariableId(const std::string& Name) const
{
    int Id=-1; Check(nc_inq_varid(File,Name.c_str(),&Id)); return Id;
}
std::vector<int> Reader::Dimensions(int Variable) const
{
    int N=0; Check(nc_inq_varndims(File,Variable,&N)); std::vector<int> Out(N);
    Check(nc_inq_vardimid(File,Variable,Out.data())); return Out;
}
std::string Reader::TextAttribute(int Variable,const char* Name) const
{
    nc_type Type; size_t Size=0; const int Result=nc_inq_att(File,Variable,Name,&Type,&Size);
    if (Result == NC_ENOTATT) return {};
    Check(Result);
    if (Type == NC_CHAR && Size == 0) return {};
    if (Type == NC_CHAR) { std::string Out(Size,'\0'); Check(nc_get_att_text(File,Variable,Name,&Out[0])); return Out; }
    if (Type == NC_STRING && Size == 1) { char* Text=nullptr; Check(nc_get_att_string(File,Variable,Name,&Text));
        std::string Out(Text ? Text : ""); nc_free_string(1,&Text); return Out; }
    throw std::runtime_error(std::string("Expected text attribute: ")+Name);
}
std::vector<double> Reader::ReadDecoded(int Variable,const std::vector<size_t>& Start,const std::vector<size_t>& Count) const
{
    Require(Start.size()==Dimensions(Variable).size() && Count.size()==Start.size(),"NC slice rank mismatch");
    std::vector<double> Out(Product(Count)); Check(nc_get_vara_double(File,Variable,Start.data(),Count.data(),Out.data()));
    auto Numeric = [&](const char* Name) {
        size_t N=0; const int Result=nc_inq_attlen(File,Variable,Name,&N);
        if (Result==NC_ENOTATT) return std::vector<double>{};
        Check(Result); std::vector<double> A(N); Check(nc_get_att_double(File,Variable,Name,A.data())); return A;
    };
    auto Fill=Numeric("_FillValue"); const auto Missing=Numeric("missing_value"); Fill.insert(Fill.end(),Missing.begin(),Missing.end());
    nc_type Type; Check(nc_inq_vartype(File,Variable,&Type));
    if (Type==NC_FLOAT) Fill.push_back(NC_FILL_FLOAT);
    if (Type==NC_DOUBLE) Fill.push_back(NC_FILL_DOUBLE);
    const auto Scale=Numeric("scale_factor"), Offset=Numeric("add_offset");
    Require(Scale.size()<=1 && Offset.size()<=1,"Invalid packing attributes");
    const double S=Scale.empty()?1:Scale[0], O=Offset.empty()?0:Offset[0];
    Require(std::isfinite(S)&&std::isfinite(O),"Nonfinite packing attributes");
    const auto Range=Numeric("valid_range"), Min=Numeric("valid_min"), Max=Numeric("valid_max");
    Require(Range.empty()||Range.size()==2,"Invalid valid_range");
    const double Lo=Range.empty()?(Min.empty()?-std::numeric_limits<double>::infinity():Min[0]):Range[0];
    const double Hi=Range.empty()?(Max.empty()?std::numeric_limits<double>::infinity():Max[0]):Range[1];
    for (double& V:Out) {
        bool Valid=std::isfinite(V)&&V>=Lo&&V<=Hi;
        for (double F:Fill) if (V==F || (std::isnan(F)&&std::isnan(V))) Valid=false;
        V=Valid ? V*S+O : std::numeric_limits<double>::quiet_NaN();
    }
    return Out;
}
Reader::Reader(const std::string& Path, bool Utf8MemoryFile)
{
    if (Utf8MemoryFile) {
        // Windows NetCDF builds disagree on narrow path encoding. Open Unicode with C++,
        // then keep this read-only image alive for HDF5/NetCDF until the reader closes.
        std::ifstream Input(std::filesystem::u8path(Path),std::ios::binary|std::ios::ate);
        Require(Input.good(),"Cannot open NC file through Unicode-safe file access");
        const auto Length=Input.tellg();Require(Length>0,"Empty NC file");
        FileImage.resize(static_cast<size_t>(Length));Input.seekg(0);
        Input.read(FileImage.data(),Length);Require(Input.good(),"Cannot read complete NC file");
        Check(nc_open_mem("macro.nc",NC_NOWRITE,FileImage.size(),FileImage.data(),&File));
    } else Check(nc_open(Path.c_str(),NC_NOWRITE,&File));
    try {
        int NVars=0; Check(nc_inq_nvars(File,&NVars));
        int TimeVar=-1,LatVar=-1,LonVar=-1;
        for (int V=0;V<NVars;++V) {
            char Name[NC_MAX_NAME+1]; Check(nc_inq_varname(File,V,Name)); const std::string Key=CanonicalName(Name);
            if (Key=="TIME"||Key=="VALIDTIME") TimeVar=V;
            if (Key=="LAT"||Key=="LATITUDE") LatVar=V;
            if (Key=="LON"||Key=="LONGITUDE") LonVar=V;
            const auto D=Dimensions(V); if (D.size()==4||D.size()==3) Variables.emplace_back(Name);
        }
        Require(TimeVar>=0&&LatVar>=0&&LonVar>=0,"NC requires time, latitude and longitude coordinates");
        const auto TD=Dimensions(TimeVar), LD=Dimensions(LatVar), OD=Dimensions(LonVar);
        Require(TD.size()==1,"Time coordinate must be one-dimensional"); TimeDim=TD[0];
        const bool Curved=LD.size()==2&&LD==OD;
        Require(Curved||(LD.size()==1&&OD.size()==1),"Coordinates must be matching 2D grids or separate 1D axes");
        YDim=LD[0]; XDim=Curved?LD[1]:OD[0];
        auto Length=[&](int D) { size_t N=0; Check(nc_inq_dimlen(File,D,&N)); Require(N>0&&N<=INT32_MAX,"Invalid dimension size"); return static_cast<int>(N); };
        Nx=Length(XDim);Ny=Length(YDim);Nt=Length(TimeDim);Require(Nx>=2&&Ny>=2,"Horizontal grid needs at least 2x2 points");
        for (const auto& Name:Variables) {
            const auto D=Dimensions(VariableId(Name));
            if (D.size()==4&&D[0]==TimeDim&&D[2]==YDim&&D[3]==XDim) { LayerDim=D[1]; break; }
        }
        Require(LayerDim>=0,"No [time,layer,y,x] field found"); Nz=Length(LayerDim);Product({static_cast<size_t>(Nx),static_cast<size_t>(Ny),static_cast<size_t>(Nz)});
        Variables.erase(std::remove_if(Variables.begin(),Variables.end(),[&](const std::string& Name) {
            const auto D=Dimensions(VariableId(Name));return D!=std::vector<int>{TimeDim,LayerDim,YDim,XDim}&&D!=std::vector<int>{TimeDim,YDim,XDim};
        }),Variables.end());
        Times=ReadDecoded(TimeVar,{0},{static_cast<size_t>(Nt)});
        double Multiplier=1;const double Origin=TimeOrigin(TextAttribute(TimeVar,"units"),Multiplier);
        const auto Calendar=TextAttribute(TimeVar,"calendar");Require(Calendar.empty()||Calendar=="standard"||Calendar=="gregorian"||Calendar=="proleptic_gregorian","Unsupported calendar");
        const auto Zone=TextAttribute(TimeVar,"timezone");Require(Zone.empty()||Zone=="UTC"||Zone=="Etc/UTC","Time coordinate timezone must be UTC");
        for (int T=0;T<Nt;++T) { Times[T]=Origin+Times[T]*Multiplier;Require(std::isfinite(Times[T])&&(T==0||Times[T]>Times[T-1]),"Time coordinate must increase strictly"); }
        Require(TextAttribute(LatVar,"units")=="degrees_north"&&TextAttribute(LonVar,"units")=="degrees_east","Coordinates must use degrees_north/degrees_east");
        std::vector<double> Lat,Lon;
        if (Curved) { Lat=ReadDecoded(LatVar,{0,0},{static_cast<size_t>(Ny),static_cast<size_t>(Nx)});Lon=ReadDecoded(LonVar,{0,0},{static_cast<size_t>(Ny),static_cast<size_t>(Nx)}); }
        else {const auto LA=ReadDecoded(LatVar,{0},{static_cast<size_t>(Ny)}),LO=ReadDecoded(LonVar,{0},{static_cast<size_t>(Nx)});
            Lat.resize(Nx*Ny);Lon.resize(Nx*Ny);for(int Y=0;Y<Ny;++Y)for(int X=0;X<Nx;++X){Lat[Y*Nx+X]=LA[Y];Lon[Y*Nx+X]=LO[X];}}
        for(size_t I=0;I<Lat.size();++I)Require(std::isfinite(Lat[I])&&std::isfinite(Lon[I])&&std::abs(Lat[I])<=90&&std::abs(Lon[I])<=180,"Invalid horizontal coordinate");
        South=*std::min_element(Lat.begin(),Lat.end());North=*std::max_element(Lat.begin(),Lat.end());West=*std::min_element(Lon.begin(),Lon.end());East=*std::max_element(Lon.begin(),Lon.end());
        Require(North>South&&East>West&&East-West<180,"Degenerate or dateline-crossing grid is unsupported");
        LatAxis.resize(Ny);LonAxis.resize(Nx);
        for(int Y=0;Y<Ny;++Y)LatAxis[Y]=static_cast<float>(South+(North-South)*Y/(Ny-1));
        for(int X=0;X<Nx;++X)LonAxis[X]=static_cast<float>(West+(East-West)*X/(Nx-1));
        BuildMap(Lat,Lon);
    } catch (...) {nc_close(File);File=-1;throw;}
}
Reader::~Reader(){if(File>=0)nc_close(File);}
std::string Reader::Resolve(const std::string& Requested) const
{
    for(const auto& V:Variables)if(CanonicalName(V)==CanonicalName(Requested))return V;
    throw std::runtime_error("Variable not found (no silent fallback): "+Requested);
}
std::string Reader::Units(const std::string& Variable) const {return TextAttribute(VariableId(Resolve(Variable)),"units");}
int Reader::Layers(const std::string& Variable) const {return Dimensions(VariableId(Resolve(Variable))).size()==4?Nz:1;}
void Reader::BuildMap(const std::vector<double>& Lat,const std::vector<double>& Lon)
{
    Map.resize(Nx*Ny);
    auto Triangle=[&](int A,int B,int C) {
        const double X0=Lon[A],Y0=Lat[A],X1=Lon[B],Y1=Lat[B],X2=Lon[C],Y2=Lat[C];
        const double Den=(Y1-Y2)*(X0-X2)+(X2-X1)*(Y0-Y2);if(std::abs(Den)<1e-14)return;
        const double SX=(Nx-1)/(East-West),SY=(Ny-1)/(North-South);
        const int MinX=std::max(0,static_cast<int>(std::floor((std::min({X0,X1,X2})-West)*SX))-1);
        const int MaxX=std::min(Nx-1,static_cast<int>(std::ceil((std::max({X0,X1,X2})-West)*SX))+1);
        const int MinY=std::max(0,static_cast<int>(std::floor((std::min({Y0,Y1,Y2})-South)*SY))-1);
        const int MaxY=std::min(Ny-1,static_cast<int>(std::ceil((std::max({Y0,Y1,Y2})-South)*SY))+1);
        for(int Y=MinY;Y<=MaxY;++Y)for(int X=MinX;X<=MaxX;++X) {
            auto& W=Map[Y*Nx+X];if(W.Index[0]>=0)continue;
            // Evaluate at the exact float coordinates consumed by the GPU.
            const double PX=LonAxis[X],PY=LatAxis[Y];
            const double WA=((Y1-Y2)*(PX-X2)+(X2-X1)*(PY-Y2))/Den;
            const double WB=((Y2-Y0)*(PX-X2)+(X0-X2)*(PY-Y2))/Den; const double WC=1-WA-WB;
            if(WA>=-1e-7&&WB>=-1e-7&&WC>=-1e-7){W.Index={{A,B,C}};W.Value={{std::max(0.0,WA),std::max(0.0,WB),std::max(0.0,WC)}};const double Sum=W.Value[0]+W.Value[1]+W.Value[2];for(double& V:W.Value)V/=Sum;}
        }
    };
    for(int Y=0;Y<Ny-1;++Y)for(int X=0;X<Nx-1;++X){const int A=Y*Nx+X;Triangle(A,A+1,A+Nx+1);Triangle(A,A+Nx+1,A+Nx);}
}
std::vector<float> Reader::ReadFrame(const std::string& Variable,int Frame) const
{
    Require(Frame>=0&&Frame<Nt,"Time index outside NC support");const int V=VariableId(Resolve(Variable)); const int Z=Layers(Variable);
    std::vector<double> Raw;
    if(Dimensions(V).size()==4)Raw=ReadDecoded(V,{static_cast<size_t>(Frame),0,0,0},{1,static_cast<size_t>(Z),static_cast<size_t>(Ny),static_cast<size_t>(Nx)});
    else Raw=ReadDecoded(V,{static_cast<size_t>(Frame),0,0},{1,static_cast<size_t>(Ny),static_cast<size_t>(Nx)});
    const int Plane=Nx*Ny;std::vector<float> Out(Z*Plane,std::numeric_limits<float>::quiet_NaN());
    for(int K=0;K<Z;++K)for(int I=0;I<Plane;++I){const auto& W=Map[I];if(W.Index[0]<0)continue;double Value=0;bool Valid=true;
        for(int J=0;J<3;++J)if(W.Value[J]>1e-12){const double R=Raw[K*Plane+W.Index[J]];if(!std::isfinite(R)){Valid=false;break;}Value+=W.Value[J]*R;}
        if(Valid&&std::isfinite(Value)&&std::abs(Value)<=std::numeric_limits<float>::max())Out[K*Plane+I]=static_cast<float>(Value);
    }
    return Out;
}
}

#if defined(_MSC_VER)
#pragma float_control(pop)
#endif
