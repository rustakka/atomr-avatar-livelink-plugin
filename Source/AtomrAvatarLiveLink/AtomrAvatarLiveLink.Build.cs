// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
//
// Build rules for the AtomrAvatarLiveLink runtime module.

using UnrealBuildTool;

public class AtomrAvatarLiveLink : ModuleRules
{
	public AtomrAvatarLiveLink(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;

		PublicIncludePaths.AddRange(new string[] {
			// Public/ is on the include path automatically by convention.
		});

		PrivateIncludePaths.AddRange(new string[] {
			// Private/ is on the include path automatically by convention.
		});

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"LiveLink",
			"LiveLinkInterface",
			"LiveLinkAnimationCore",
			"Networking",
			"Sockets",
			"AudioMixer",
			"AudioPlatformConfiguration",
			"TimeManagement",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Projects",
			"InputCore",
			"Slate",
			"SlateCore",
			"Messaging",
		});

		// LiveLink source factories are editor-side; gate the UI bits.
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[]
			{
				"UnrealEd",
				"EditorStyle",
				"LiveLinkEditor",
			});
		}
	}
}
