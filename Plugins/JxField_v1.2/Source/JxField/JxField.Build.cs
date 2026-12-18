// Copyright Epic Games, Inc. All Rights Reserved.

using System.IO;
using UnrealBuildTool;

public class JxField : ModuleRules
{
    public JxField(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
        // bUsePrecompiled = true;
        bEnableExceptions = true;
        // bEnableUndefinedIdentifierWarnings = false;
        var thirdPartyPath = Path.Combine(ModuleDirectory, "../ThirdParty");
        CppStandard = CppStandardVersion.Cpp20;
        ShadowVariableWarningLevel = WarningLevel.Off;

        var netcdfLibs = Directory.GetFiles(Path.Combine(thirdPartyPath, "netcdf-cxx4/lib"), "*.lib");
        PublicAdditionalLibraries.AddRange(netcdfLibs);

        var netcdfDlls = Directory.GetFiles(Path.Combine(thirdPartyPath, "netcdf-cxx4/bin"), "*.dll");
        var binariesDir = Path.Combine(Target.ProjectFile!.Directory.ToString(), "Binaries", Target.Platform.ToString());
        foreach (var netcdfDll in netcdfDlls)
        {
            if (File.Exists(netcdfDll))
            {
                // CesiumJx already stages the shared GDAL/NetCDF dependencies to this destination.
                var sharedDll = Path.Combine(ModuleDirectory, "../../../CesiumJx/Source/ThirdParty/bin/gdal", Path.GetFileName(netcdfDll));
                if (!File.Exists(sharedDll))
                    RuntimeDependencies.Add(Path.Combine(binariesDir, Path.GetFileName(netcdfDll)), netcdfDll);
                PublicDelayLoadDLLs.Add(Path.GetFileName(netcdfDll));
            }
        }


        PublicIncludePaths.AddRange(
            new string[]
            {
                // ... add public include paths required here ...
                Path.Combine(thirdPartyPath, "netcdf-cxx4"),
                Path.Combine(thirdPartyPath, "netcdf-cxx4/include"),
            }
        );


        PrivateIncludePaths.AddRange(
            new string[]
            {
                // ... add other private include paths required here ...
            }
        );


        PublicDependencyModuleNames.AddRange(
            new string[]
            {
                "Core",
                "RenderCore",
                "RHI",
                "Projects",
                "Niagara",
                "NiagaraCore",
                "Json",
                "JsonUtilities",
                "WebSockets"
                // ... add other public dependencies that you statically link with here ...
            }
        );


        PrivateDependencyModuleNames.AddRange(
            new string[]
            {
                "CoreUObject",
                "Engine",
                "Slate",
                "SlateCore",
                "ProceduralMeshComponent",
                "UMG",
                "SunPosition"
                // ... add private dependencies that you statically link with here ...    
            }
        );


        DynamicallyLoadedModuleNames.AddRange(
            new string[]
            {
                // ... add any modules that your module loads dynamically here ...
            }
        );
        if (Target.bBuildEditor)
        {
            PrivateDependencyModuleNames.Add("MeshDescription");
            PrivateDependencyModuleNames.Add("UnrealEd");
        }
    }
}