// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
#include "AtomrAvatarLiveLinkModule.h"

#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY(LogAtomrAvatar);

#define LOCTEXT_NAMESPACE "FAtomrAvatarLiveLinkModule"

void FAtomrAvatarLiveLinkModule::StartupModule()
{
	UE_LOG(LogAtomrAvatar, Log,
		TEXT("AtomrAvatarLiveLink: StartupModule (PostEngineInit). "
		     "Add the source from Window > Virtual Production > Live Link "
		     "(Source: Atomr Avatar UDP, default port 6666)."));

	// NOTE: The source factory (`UAtomrAvatarLiveLinkSourceFactory`) is a
	// UObject and is auto-discovered by the Live Link editor module — no
	// manual registration call is required in UE5.x.
	//
	// If a future engine version requires it, register here via:
	//     IModularFeatures::Get().RegisterModularFeature(
	//         ILiveLinkSourceFactory::ModularFeatureName,
	//         &SourceFactoryInstance);
	// TODO: verify against UE 5.7 headers — auto-discovery via UCLASS scan
	// has been the documented path since 4.23, but confirm before shipping.
}

void FAtomrAvatarLiveLinkModule::ShutdownModule()
{
	UE_LOG(LogAtomrAvatar, Log, TEXT("AtomrAvatarLiveLink: ShutdownModule."));
	// Running sources are owned by the Live Link client; the client calls
	// RequestSourceShutdown() on each before unloading the module. We do
	// not need to walk them here ourselves.
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FAtomrAvatarLiveLinkModule, AtomrAvatarLiveLink)
