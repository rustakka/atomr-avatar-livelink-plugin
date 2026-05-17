// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

DECLARE_LOG_CATEGORY_EXTERN(LogAtomrAvatar, Log, All);

/**
 * Runtime module entry point for the Atomr Avatar Live Link plugin.
 *
 * On StartupModule() we register the source factory so operators can
 * add the UDP source from the Live Link panel; on ShutdownModule()
 * we unregister it and tear down any running sources so the engine
 * can hot-reload the module cleanly.
 */
class FAtomrAvatarLiveLinkModule : public IModuleInterface
{
public:
	// IModuleInterface
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
	virtual bool SupportsDynamicReloading() override { return true; }

	/** Returns the loaded module instance, asserting it is loaded. */
	static FAtomrAvatarLiveLinkModule& Get()
	{
		return FModuleManager::LoadModuleChecked<FAtomrAvatarLiveLinkModule>(TEXT("AtomrAvatarLiveLink"));
	}

	/** Returns true if the module is loaded into memory. */
	static bool IsAvailable()
	{
		return FModuleManager::Get().IsModuleLoaded(TEXT("AtomrAvatarLiveLink"));
	}
};
