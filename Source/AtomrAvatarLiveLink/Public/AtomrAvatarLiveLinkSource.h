// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
#pragma once

#include "CoreMinimal.h"
#include "ILiveLinkSource.h"
#include "HAL/CriticalSection.h"
#include "HAL/ThreadSafeBool.h"
#include "Serialization/ArrayReader.h"

class FSocket;
class FUdpSocketReceiver;
class ILiveLinkClient;
struct FIPv4Endpoint;

/**
 * Live Link source that listens for length-prefixed CBOR `WireFrame`
 * datagrams from the atomr-agents avatar harness and pushes them into
 * Live Link as a single face subject named "AtomrAvatar".
 *
 * Threading model:
 *   - Constructor (game thread): opens UDP socket, wires up the
 *     FUdpSocketReceiver, kicks off its receive thread.
 *   - OnDatagramReceived (receiver thread): parses one datagram and
 *     calls Client->PushSubjectFrameData_AnyThread, which the docs
 *     guarantee is safe off the game thread.
 *   - RequestSourceShutdown (game thread): tears down the receiver and
 *     drops the socket; sets Client=nullptr so any in-flight callback
 *     is a no-op.
 */
class FAtomrAvatarLiveLinkSource :
	public ILiveLinkSource,
	public TSharedFromThis<FAtomrAvatarLiveLinkSource, ESPMode::ThreadSafe>
{
public:
	/** Default subject name registered with Live Link. */
	static const FName SubjectName;
	/** Default UDP listen port (used when no explicit port given). */
	static constexpr uint16 DefaultListenPort = 6666;

	explicit FAtomrAvatarLiveLinkSource(uint16 InListenPort = DefaultListenPort);
	virtual ~FAtomrAvatarLiveLinkSource() override;

	// ILiveLinkSource ----------------------------------------------------
	virtual void ReceiveClient(ILiveLinkClient* InClient, FGuid InSourceGuid) override;
	virtual bool IsSourceStillValid() const override;
	virtual bool RequestSourceShutdown() override;
	virtual FText GetSourceType()    const override;
	virtual FText GetSourceMachineName() const override;
	virtual FText GetSourceStatus()  const override;

private:
	/** UDP receive callback (runs on the FUdpSocketReceiver thread).
	 *  Uses the raw TSharedPtr typedef rather than `FArrayReaderPtr` so
	 *  we don't need to drag Networking/UdpSocketReceiver.h into this
	 *  public header. The two are the same type. */
	void OnDatagramReceived(const TSharedPtr<FArrayReader, ESPMode::ThreadSafe>& Data,
	                        const FIPv4Endpoint& Source);

	/** Decode one length-prefixed CBOR frame; returns false on error. */
	bool ParseAndPush(const uint8* Buf, int32 Len);

	/** Lazy: send the static (per-subject) data the first time we know it. */
	void EnsureStaticDataPushed();

	/** Enqueue PCM samples to whatever audio sink the user wires up. */
	void EnqueueAudio(const TArray<uint8>& SamplesS16Le,
	                  uint32 SampleRateHz,
	                  uint8  Channels);

private:
	ILiveLinkClient* Client = nullptr;
	FGuid            SourceGuid;
	uint16           ListenPort = DefaultListenPort;

	FSocket*             Socket = nullptr;
	FUdpSocketReceiver*  Receiver = nullptr;

	FThreadSafeBool      bStaticDataPushed{false};
	FCriticalSection     ClientLock;          // guards Client teardown vs receiver thread
	FThreadSafeBool      bShuttingDown{false};

	/** Last successful decode count, exposed via GetSourceStatus. */
	mutable FCriticalSection StatsLock;
	uint64                   FramesReceived = 0;
	uint64                   FramesDropped  = 0;
};
