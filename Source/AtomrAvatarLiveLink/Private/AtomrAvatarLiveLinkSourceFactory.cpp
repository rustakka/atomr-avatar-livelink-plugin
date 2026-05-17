// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
#include "AtomrAvatarLiveLinkSourceFactory.h"
#include "AtomrAvatarLiveLinkSource.h"
#include "AtomrAvatarLiveLinkModule.h"

#include "Widgets/SNullWidget.h"

#define LOCTEXT_NAMESPACE "AtomrAvatarLiveLinkFactory"

FText UAtomrAvatarLiveLinkSourceFactory::GetSourceDisplayName() const
{
	return LOCTEXT("AtomrAvatarUDP", "Atomr Avatar UDP");
}

FText UAtomrAvatarLiveLinkSourceFactory::GetSourceTooltip() const
{
	return LOCTEXT("AtomrAvatarUDPTooltip",
		"Receives CBOR-framed avatar frames (ARKit-52 blendshapes + audio + "
		"timecode) from the atomr-agents harness over UDP. Default port 6666. "
		"Pass 'port=NNNN' as connection string to override.");
}

ULiveLinkSourceFactory::EMenuType UAtomrAvatarLiveLinkSourceFactory::GetMenuType() const
{
	// SubPanel: shown in Live Link's "Add Source" menu under a sub-menu.
	// We don't supply a creation panel widget, so picking the entry
	// invokes CreateSource() immediately with an empty connection string.
	return EMenuType::SubPanel;
}

TSharedPtr<SWidget> UAtomrAvatarLiveLinkSourceFactory::BuildCreationPanel(FOnLiveLinkSourceCreated /*InOnSourceCreated*/) const
{
	// No UI for now — see header comment. Operators get the default port.
	// TODO: verify against UE 5.7 headers — some 5.x revisions made this
	// pure virtual; if BuildCreationPanel is gone, we'll need to switch
	// to BuildCreationPanel-less menu flow (EMenuType::MenuEntry).
	return SNullWidget::NullWidget;
}

TSharedPtr<ILiveLinkSource> UAtomrAvatarLiveLinkSourceFactory::CreateSource(const FString& InConnectionString) const
{
	uint16 Port = FAtomrAvatarLiveLinkSource::DefaultListenPort;

	// Parse "port=NNNN". Tolerant of whitespace and missing value.
	if (!InConnectionString.IsEmpty())
	{
		FString Key, Value;
		FString Working = InConnectionString;
		Working.TrimStartAndEndInline();
		if (Working.Split(TEXT("="), &Key, &Value))
		{
			Key.TrimStartAndEndInline();
			Value.TrimStartAndEndInline();
			if (Key.Equals(TEXT("port"), ESearchCase::IgnoreCase))
			{
				const int32 Parsed = FCString::Atoi(*Value);
				if (Parsed > 0 && Parsed <= 65535)
				{
					Port = static_cast<uint16>(Parsed);
				}
				else
				{
					UE_LOG(LogAtomrAvatar, Warning,
					       TEXT("AtomrAvatar: ignoring out-of-range port '%s', using %u"),
					       *Value, Port);
				}
			}
		}
	}

	UE_LOG(LogAtomrAvatar, Log,
	       TEXT("AtomrAvatar: factory creating UDP source on port %u (conn='%s')"),
	       Port, *InConnectionString);

	return MakeShared<FAtomrAvatarLiveLinkSource, ESPMode::ThreadSafe>(Port);
}

#undef LOCTEXT_NAMESPACE
