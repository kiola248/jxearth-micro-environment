#include "../Source/JxField/Private/JxMacroNcReader.h"
#include <netcdf.h>
#include <cassert>
#include <cmath>
#include <iostream>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <windows.h>
void Check(int R){if(R)throw std::runtime_error(nc_strerror(R));}
std::string Short(const char* Path){char B[32768];if(!GetShortPathNameA(Path,B,sizeof(B)))throw std::runtime_error("short path failed");return B;}
void Text(int F,int V,const char* Key,const char* Value){Check(nc_put_att_text(F,V,Key,strlen(Value),Value));}
void Fixture(const char* Path)
{
    int F;Check(nc_create(Path,NC_CLOBBER,&F));int T,Z,Y,X;Check(nc_def_dim(F,"time",3,&T));Check(nc_def_dim(F,"layer",2,&Z));Check(nc_def_dim(F,"y",3,&Y));Check(nc_def_dim(F,"x",3,&X));
    int TV,LA,LO,A,P,Zero;int XY[]={Y,X},TZYX[]={T,Z,Y,X};
    Check(nc_def_var(F,"time",NC_DOUBLE,1,&T,&TV));Text(F,TV,"units","hours since 2025-12-12 14:00:00");
    Check(nc_def_var(F,"latitude",NC_DOUBLE,2,XY,&LA));Text(F,LA,"units","degrees_north");Check(nc_def_var(F,"longitude",NC_DOUBLE,2,XY,&LO));Text(F,LO,"units","degrees_east");
    Check(nc_def_var(F,"PM25",NC_DOUBLE,4,TZYX,&A));Text(F,A,"units","ugm-3");
    Check(nc_def_var(F,"CO",NC_SHORT,4,TZYX,&P));Text(F,P,"units","mgm-3");short Fill=-9999;Check(nc_put_att_short(F,P,"_FillValue",NC_SHORT,1,&Fill));double Scale=2,Offset=10;Check(nc_put_att_double(F,P,"scale_factor",NC_DOUBLE,1,&Scale));Check(nc_put_att_double(F,P,"add_offset",NC_DOUBLE,1,&Offset));
    Check(nc_def_var(F,"O3",NC_FLOAT,4,TZYX,&Zero));Text(F,Zero,"units","ugm-3");Check(nc_enddef(F));
    double Time[]={0,2,5},Lat[9],Lon[9],Data[54];short Packed[54];float Zeros[54]={};
    for(int J=0;J<3;++J)for(int I=0;I<3;++I){Lat[J*3+I]=J;Lon[J*3+I]=I+.2*J;}
    for(int H=0;H<3;++H)for(int K=0;K<2;++K)for(int J=0;J<3;++J)for(int I=0;I<3;++I){int N=((H*2+K)*3+J)*3+I;Data[N]=I+5*J+20*K+40*H;Packed[N]=static_cast<short>(Data[N]);}
    Packed[4]=Fill;Check(nc_put_var_double(F,TV,Time));Check(nc_put_var_double(F,LA,Lat));Check(nc_put_var_double(F,LO,Lon));Check(nc_put_var_double(F,A,Data));Check(nc_put_var_short(F,P,Packed));Check(nc_put_var_float(F,Zero,Zeros));Check(nc_close(F));
}
int main(int argc,char** argv)
{
    try {
        const char* File="macro_nc_fixture.nc";Fixture(File);
        {JxMacroNc::Reader R(File,true);assert(R.Resolve("pm2_5")=="PM25");assert(R.Resolve("co")=="CO");assert(R.Times[1]-R.Times[0]==7200);assert(R.Times[2]-R.Times[1]==10800);
        auto B=JxMacroNc::FindTime(R.Times,R.Times[1]+5400);assert(B.A==1&&B.B==2&&B.Alpha==.5);
        auto A=R.ReadFrame("PM25",0),P=R.ReadFrame("co",0),Z=R.ReadFrame("O3",0);
        assert(std::abs(A[4]-6)<1e-5);assert(std::abs(A[13]-26)<1e-5);assert(std::isnan(A[3]));assert(std::isnan(P[4]));assert(std::abs(P[13]-62)<1e-5);assert(Z[4]==0);
        auto Last=R.ReadFrame("PM25",2);assert(std::abs(Last[4]-86)<1e-5);
        bool Failed=false;try{R.Resolve("unknown");}catch(...){Failed=true;}assert(Failed);Failed=false;try{R.ReadFrame("PM25",3);}catch(...){Failed=true;}assert(Failed);
        std::cout<<"PASS synthetic: curved grid, outside support, aliases, packing, missing mask, valid zero, irregular UTC time, layer order\n";}
        std::filesystem::remove(File);
        for(int I=1;I<argc;++I){JxMacroNc::Reader R(Short(argv[I]));assert(R.Nx==501&&R.Ny==414&&R.Nz==12&&R.Nt==10);assert(R.Times.front()==1765548000&&R.Times.back()==1765580400);
            std::cout<<"FILE "<<argv[I]<<" grid="<<R.Nx<<"x"<<R.Ny<<" layers="<<R.Nz<<" times="<<R.Nt<<"\n";
            for(const auto& V:R.Variables){std::cout<<V<<" units="<<R.Units(V)<<" layers="<<R.Layers(V);
                for(int T:{0,R.Nt-1}){auto A=R.ReadFrame(V,T);size_t Valid=0;float Min=INFINITY,Max=-INFINITY;for(float X:A)if(std::isfinite(X)){++Valid;Min=std::min(Min,X);Max=std::max(Max,X);}assert(Valid>0&&Valid<A.size());std::cout<<" t"<<T<<" valid="<<Valid<<" range=["<<Min<<","<<Max<<"]";}
                std::cout<<"\n";
            }
        }
        std::cout<<"ALL TESTS PASSED\n";
    }catch(const std::exception& E){std::cerr<<E.what()<<"\n";return 1;}
}
