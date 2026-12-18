// Copyright Epic Games, Inc. All Rights Reserved.

#include "JxField.h"

#include "Misc/Paths.h"
#include "ShaderCore.h"

#include "Interfaces/IPluginManager.h"

#define LOCTEXT_NAMESPACE "FJxFieldModule"


DEFINE_LOG_CATEGORY(LogJxField)

void FJxFieldModule::StartupModule()
{
	
	FString PluginShaderDir = FPaths::Combine(IPluginManager::Get().FindPlugin(TEXT("JxField"))->GetBaseDir(), TEXT("Shaders"));
	AddShaderSourceDirectoryMapping(TEXT("/Plugin/JxField"), PluginShaderDir);
}

void FJxFieldModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FJxFieldModule, JxField)