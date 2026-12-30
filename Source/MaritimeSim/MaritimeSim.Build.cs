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

		// The packaged game opens the telemetry console in a cmd window like Play in the editor does
		// (Data/TelemetrySubsystem), so it ships the script and a minimal copy of the engine's bundled Python
		// (interpreter, the two extension modules the script needs, the plain standard library modules: ~13 MB),
		// staged at the same relative paths the editor uses. Nothing to install on the player's machine.
		if (Target.Type == TargetType.Game && Target.Platform == UnrealTargetPlatform.Win64)
		{
			RuntimeDependencies.Add("$(ProjectDir)/Tools/telemetry_console.py", StagedFileType.NonUFS);
			const string Python = "Binaries/ThirdParty/Python3/Win64/";
			foreach (string File in new string[] { "python.exe", "python3.dll", "python311.dll", "vcruntime140.dll", "vcruntime140_1.dll",
				"LICENSE.txt", "DLLs/_socket.pyd", "DLLs/select.pyd" })
			{
				RuntimeDependencies.Add("$(EngineDir)/" + Python + File, StagedFileType.NonUFS);
			}
			// Listed one by one: a "Lib/*.py" wildcard also matches every subfolder (tests, site-packages: 52 MB).
			foreach (string Folder in new string[] { "Lib", "Lib/encodings", "Lib/collections" })
			{
				foreach (string File in System.IO.Directory.GetFiles(System.IO.Path.Combine(EngineDirectory, Python + Folder), "*.py"))
				{
					RuntimeDependencies.Add("$(EngineDir)/" + Python + Folder + "/" + System.IO.Path.GetFileName(File), StagedFileType.NonUFS);
				}
			}
		}

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });
		
		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
