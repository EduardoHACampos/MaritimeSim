// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class MaritimeSim : ModuleRules
{
	public MaritimeSim(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
	
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput", "ProceduralMeshComponent", "CableComponent", "Sockets", "Networking" });

		// lets code include headers by folder, e.g. "Environment/OceanSubsystem.h"
		PublicIncludePaths.Add(ModuleDirectory);

		PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });	// scenario menu and objective panel (UI/)
		PrivateDependencyModuleNames.Add("ApplicationCore");	// input device ids for the playtest robot (Tests/MaritimePlaytest)
		PrivateDependencyModuleNames.AddRange(new string[] { "HTTP", "Json" });	// real weather from Open-Meteo (Environment/RealWeather)

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });
		
		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
