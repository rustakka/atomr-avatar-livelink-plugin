// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
#pragma once

#include "CoreMinimal.h"
#include "LiveLinkSourceFactory.h"
#include "AtomrAvatarLiveLinkSourceFactory.generated.h"

/**
 * Source factory registered with Live Link's editor UI. Auto-discovered
 * by the engine via UCLASS scan when the plugin module is loaded.
 *
 * ConnectionString format: "port=<u16>" (defaults to 6666 if absent
 * or malformed). Future fields are tolerated.
 */
UCLASS()
class UAtomrAvatarLiveLinkSourceFactory : public ULiveLinkSourceFactory
{
	GENERATED_BODY()

public:
	// ULiveLinkSourceFactory --------------------------------------------
	virtual FText  GetSourceDisplayName() const override;
	virtual FText  GetSourceTooltip()     const override;
	virtual EMenuType GetMenuType()       const override;

	/**
	 * Build the optional Slate "creation panel" shown when an operator
	 * picks this source. Returning SNullWidget::NullWidget tells Live
	 * Link to just call CreateSource() immediately with an empty
	 * connection string.
	 *
	 * For now we skip the custom panel — operators get the default
	 * port (6666). If you need to change the port at runtime, edit
	 * the saved connection string in the .ini, or fork this and add
	 * a SSpinBox<int32>.
	 */
	virtual TSharedPtr<SWidget> BuildCreationPanel(FOnLiveLinkSourceCreated InOnSourceCreated) const override;

	virtual TSharedPtr<ILiveLinkSource> CreateSource(const FString& InConnectionString) const override;
};
