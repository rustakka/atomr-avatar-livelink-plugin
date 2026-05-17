// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
#include "AtomrAvatarLiveLinkSource.h"
#include "AtomrAvatarLiveLinkModule.h"
#include "CborReader.h"

#include "ILiveLinkClient.h"
#include "LiveLinkTypes.h"             // FLiveLinkSubjectKey, FLiveLinkStaticDataStruct, FLiveLinkFrameDataStruct, FLiveLinkWorldTime
#include "Roles/LiveLinkBasicRole.h"   // ULiveLinkBasicRole
#include "Roles/LiveLinkBasicTypes.h"  // FLiveLinkBaseStaticData, FLiveLinkBaseFrameData
// TODO: verify against UE 5.7 headers — on some 5.x revisions the base
// static/frame data types live in LiveLinkTypes.h directly rather than
// Roles/LiveLinkBasicTypes.h. Pulling both is harmless either way.

#include "Common/UdpSocketBuilder.h"
#include "Common/UdpSocketReceiver.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Serialization/ArrayReader.h"

#include "Misc/QualifiedFrameTime.h"
#include "Misc/FrameRate.h"
#include "Misc/Timecode.h"

#include "Async/Async.h"

// ---------------------------------------------------------------------------
// Canonical ARKit-52 name table. Order MUST match the Rust
// `ArkitBlendshape` enum in atomr-agents (avatar-core/src/blendshape.rs).
// ---------------------------------------------------------------------------
static constexpr int32 kArkitCount = 52;

static const FName GArkitNames[kArkitCount] = {
	FName(TEXT("eyeBlinkLeft")),     FName(TEXT("eyeLookDownLeft")),  FName(TEXT("eyeLookInLeft")),
	FName(TEXT("eyeLookOutLeft")),   FName(TEXT("eyeLookUpLeft")),    FName(TEXT("eyeSquintLeft")),
	FName(TEXT("eyeWideLeft")),      FName(TEXT("eyeBlinkRight")),    FName(TEXT("eyeLookDownRight")),
	FName(TEXT("eyeLookInRight")),   FName(TEXT("eyeLookOutRight")),  FName(TEXT("eyeLookUpRight")),
	FName(TEXT("eyeSquintRight")),   FName(TEXT("eyeWideRight")),
	FName(TEXT("jawForward")),       FName(TEXT("jawLeft")),          FName(TEXT("jawRight")),
	FName(TEXT("jawOpen")),
	FName(TEXT("mouthClose")),       FName(TEXT("mouthFunnel")),      FName(TEXT("mouthPucker")),
	FName(TEXT("mouthLeft")),        FName(TEXT("mouthRight")),
	FName(TEXT("mouthSmileLeft")),   FName(TEXT("mouthSmileRight")),
	FName(TEXT("mouthFrownLeft")),   FName(TEXT("mouthFrownRight")),
	FName(TEXT("mouthDimpleLeft")),  FName(TEXT("mouthDimpleRight")),
	FName(TEXT("mouthStretchLeft")), FName(TEXT("mouthStretchRight")),
	FName(TEXT("mouthRollLower")),   FName(TEXT("mouthRollUpper")),
	FName(TEXT("mouthShrugLower")),  FName(TEXT("mouthShrugUpper")),
	FName(TEXT("mouthPressLeft")),   FName(TEXT("mouthPressRight")),
	FName(TEXT("mouthLowerDownLeft")),FName(TEXT("mouthLowerDownRight")),
	FName(TEXT("mouthUpperUpLeft")), FName(TEXT("mouthUpperUpRight")),
	FName(TEXT("browDownLeft")),     FName(TEXT("browDownRight")),    FName(TEXT("browInnerUp")),
	FName(TEXT("browOuterUpLeft")),  FName(TEXT("browOuterUpRight")),
	FName(TEXT("cheekPuff")),        FName(TEXT("cheekSquintLeft")),  FName(TEXT("cheekSquintRight")),
	FName(TEXT("noseSneerLeft")),    FName(TEXT("noseSneerRight")),
	FName(TEXT("tongueOut")),
};

// Subject name registered with Live Link.
const FName FAtomrAvatarLiveLinkSource::SubjectName(TEXT("AtomrAvatar"));

// ---------------------------------------------------------------------------
// Construction / teardown.
// ---------------------------------------------------------------------------

FAtomrAvatarLiveLinkSource::FAtomrAvatarLiveLinkSource(uint16 InListenPort)
	: ListenPort(InListenPort)
{
	ISocketSubsystem* Subsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!Subsystem)
	{
		UE_LOG(LogAtomrAvatar, Error, TEXT("AtomrAvatar: no SocketSubsystem; source disabled."));
		return;
	}

	// 4 MiB recv buffer keeps us safely above one ~50 kB frame at 60 Hz
	// even if the game thread stalls briefly. Tune downward if memory is
	// tight; tune upward if you see drops under load.
	Socket = FUdpSocketBuilder(TEXT("AtomrAvatarUDP"))
		.AsNonBlocking()
		.AsReusable()
		.BoundToAddress(FIPv4Address::Any)
		.BoundToPort(ListenPort)
		.WithReceiveBufferSize(4 * 1024 * 1024)
		.Build();

	if (!Socket)
	{
		UE_LOG(LogAtomrAvatar, Error,
		       TEXT("AtomrAvatar: failed to bind UDP socket on 0.0.0.0:%u"), ListenPort);
		return;
	}

	// FUdpSocketReceiver runs its own thread; the wait time below is how
	// long the loop blocks in select() between checking the stop flag.
	const FTimespan WaitTime = FTimespan::FromMilliseconds(100);
	Receiver = new FUdpSocketReceiver(Socket, WaitTime, TEXT("AtomrAvatarUDPRecv"));
	Receiver->OnDataReceived().BindRaw(this, &FAtomrAvatarLiveLinkSource::OnDatagramReceived);
	Receiver->Start();

	UE_LOG(LogAtomrAvatar, Log,
	       TEXT("AtomrAvatar: listening for CBOR WireFrame datagrams on 0.0.0.0:%u"),
	       ListenPort);
}

FAtomrAvatarLiveLinkSource::~FAtomrAvatarLiveLinkSource()
{
	// Idempotent shutdown: RequestSourceShutdown is the "official" path
	// but the Live Link client doesn't always call it on hot reload, so
	// we make the destructor safe too.
	bShuttingDown = true;

	if (Receiver)
	{
		Receiver->Stop();
		delete Receiver;
		Receiver = nullptr;
	}
	if (Socket)
	{
		Socket->Close();
		if (ISocketSubsystem* Sub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))
		{
			Sub->DestroySocket(Socket);
		}
		Socket = nullptr;
	}

	FScopeLock Lock(&ClientLock);
	Client = nullptr;
}

// ---------------------------------------------------------------------------
// ILiveLinkSource overrides.
// ---------------------------------------------------------------------------

void FAtomrAvatarLiveLinkSource::ReceiveClient(ILiveLinkClient* InClient, FGuid InSourceGuid)
{
	FScopeLock Lock(&ClientLock);
	Client     = InClient;
	SourceGuid = InSourceGuid;
	bStaticDataPushed = false;

	UE_LOG(LogAtomrAvatar, Log,
	       TEXT("AtomrAvatar: Live Link client attached, source GUID %s."),
	       *SourceGuid.ToString());
}

bool FAtomrAvatarLiveLinkSource::IsSourceStillValid() const
{
	return Socket != nullptr && !bShuttingDown;
}

bool FAtomrAvatarLiveLinkSource::RequestSourceShutdown()
{
	bShuttingDown = true;

	if (Receiver)
	{
		Receiver->Stop();
		delete Receiver;
		Receiver = nullptr;
	}
	if (Socket)
	{
		Socket->Close();
		if (ISocketSubsystem* Sub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))
		{
			Sub->DestroySocket(Socket);
		}
		Socket = nullptr;
	}

	FScopeLock Lock(&ClientLock);
	Client = nullptr;
	return true;
}

FText FAtomrAvatarLiveLinkSource::GetSourceType() const
{
	return NSLOCTEXT("AtomrAvatarLiveLink", "SourceType", "Atomr Avatar UDP");
}

FText FAtomrAvatarLiveLinkSource::GetSourceMachineName() const
{
	return FText::FromString(FString::Printf(TEXT("0.0.0.0:%u"), ListenPort));
}

FText FAtomrAvatarLiveLinkSource::GetSourceStatus() const
{
	uint64 RX, DR;
	{
		FScopeLock Lock(&StatsLock);
		RX = FramesReceived;
		DR = FramesDropped;
	}
	if (!IsSourceStillValid())
	{
		return NSLOCTEXT("AtomrAvatarLiveLink", "StatusOffline", "Offline");
	}
	return FText::FromString(FString::Printf(
		TEXT("Listening — %llu frames OK, %llu dropped"),
		static_cast<unsigned long long>(RX),
		static_cast<unsigned long long>(DR)));
}

// ---------------------------------------------------------------------------
// UDP receive path.
// ---------------------------------------------------------------------------

void FAtomrAvatarLiveLinkSource::OnDatagramReceived(const TSharedPtr<FArrayReader, ESPMode::ThreadSafe>& Data,
                                                    const FIPv4Endpoint& /*Source*/)
{
	if (bShuttingDown || !Data.IsValid()) return;
	const int32 Len = Data->Num();
	if (Len <= 0) return;

	const bool bOK = ParseAndPush(Data->GetData(), Len);
	FScopeLock Lock(&StatsLock);
	if (bOK) { ++FramesReceived; } else { ++FramesDropped; }
}

bool FAtomrAvatarLiveLinkSource::ParseAndPush(const uint8* Buf, int32 Len)
{
	using namespace AtomrAvatar;

	// ---- 1) Length-prefix check.
	if (Len < 4)
	{
		UE_LOG(LogAtomrAvatar, Verbose, TEXT("AtomrAvatar: short datagram (%d bytes)"), Len);
		return false;
	}
	const uint32 PrefixLen = static_cast<uint32>(Buf[0])
	                       | (static_cast<uint32>(Buf[1]) << 8)
	                       | (static_cast<uint32>(Buf[2]) << 16)
	                       | (static_cast<uint32>(Buf[3]) << 24);

	if (PrefixLen == 0 || PrefixLen > static_cast<uint32>(Len - 4))
	{
		UE_LOG(LogAtomrAvatar, Warning,
		       TEXT("AtomrAvatar: bad length prefix %u in %d-byte datagram"),
		       PrefixLen, Len);
		return false;
	}

	// ---- 2) Walk top-level CBOR map.
	FCborReader R(Buf + 4, static_cast<int64>(PrefixLen));

	uint64 NumEntries = 0;
	if (!R.ReadMapHeader(NumEntries))
	{
		UE_LOG(LogAtomrAvatar, Warning, TEXT("AtomrAvatar: top-level CBOR is not a map"));
		return false;
	}

	// Outputs we'll fill while traversing.
	bool   bHaveVersion = false;  uint16 WireVersion = 0;
	bool   bHaveTC = false;       uint8  TcH=0, TcM=0, TcS=0, TcF=0, TcRate=30;
	bool   bHaveWeights = false;
	TArray<float> Weights;        Weights.SetNumZeroed(kArkitCount);
	TArray<uint8> AudioSamples;
	uint32 AudioSampleRate = 0;
	uint8  AudioChannels   = 0;
	bool   bHaveAudio = false;

	auto ReadEntry = [&]() -> bool
	{
		FString Key;
		if (!R.ReadTextString(Key)) return false;

		if (Key == TEXT("version"))
		{
			if (!R.ReadUInt16(WireVersion)) return false;
			bHaveVersion = true;
		}
		else if (Key == TEXT("timecode"))
		{
			uint64 TcEntries = 0;
			if (!R.ReadMapHeader(TcEntries)) return false;
			auto ReadTcEntry = [&]() -> bool
			{
				FString TKey;
				if (!R.ReadTextString(TKey)) return false;
				if      (TKey == TEXT("hours"))      return R.ReadUInt8(TcH);
				else if (TKey == TEXT("minutes"))    return R.ReadUInt8(TcM);
				else if (TKey == TEXT("seconds"))    return R.ReadUInt8(TcS);
				else if (TKey == TEXT("frames"))     return R.ReadUInt8(TcF);
				else if (TKey == TEXT("frame_rate")) return R.ReadUInt8(TcRate);
				return R.SkipValue();
			};
			if (TcEntries == CBOR_INDEFINITE_LEN)
			{
				while (!R.IsBreak()) { if (!ReadTcEntry()) return false; }
				if (!R.ConsumeBreak()) return false;
			}
			else
			{
				for (uint64 i = 0; i < TcEntries; ++i) { if (!ReadTcEntry()) return false; }
			}
			bHaveTC = true;
		}
		else if (Key == TEXT("audio"))
		{
			uint64 AEntries = 0;
			if (!R.ReadMapHeader(AEntries)) return false;
			auto ReadAudioEntry = [&]() -> bool
			{
				FString AKey;
				if (!R.ReadTextString(AKey)) return false;
				if (AKey == TEXT("samples_s16le"))
				{
					// ciborium + serde derive on Vec<u8> encodes as a
					// CBOR sequence (major 4), NOT a byte string. We
					// accept either form for robustness against future
					// senders that might use serde_bytes::ByteBuf.
					AtomrAvatar::ECborMajor Major;
					if (!R.PeekMajor(Major)) return false;
					if (Major == AtomrAvatar::ECborMajor::ByteString)
					{
						return R.ReadByteString(AudioSamples);
					}
					if (Major == AtomrAvatar::ECborMajor::Array)
					{
						uint64 NumSamples = 0;
						if (!R.ReadArrayHeader(NumSamples)) return false;
						if (NumSamples == CBOR_INDEFINITE_LEN)
						{
							AudioSamples.Reset();
							while (!R.IsBreak())
							{
								uint8 Byte;
								if (!R.ReadByteFromInt(Byte)) return false;
								AudioSamples.Add(Byte);
							}
							return R.ConsumeBreak();
						}
						AudioSamples.SetNumUninitialized(static_cast<int32>(NumSamples));
						for (uint64 i = 0; i < NumSamples; ++i)
						{
							uint8 Byte;
							if (!R.ReadByteFromInt(Byte)) return false;
							AudioSamples[static_cast<int32>(i)] = Byte;
						}
						return true;
					}
					return R.SkipValue(); // unknown encoding — tolerate, drop audio
				}
				if (AKey == TEXT("sample_rate_hz")) return R.ReadUInt32(AudioSampleRate);
				if (AKey == TEXT("channels"))       return R.ReadUInt8(AudioChannels);
				return R.SkipValue();
			};
			if (AEntries == CBOR_INDEFINITE_LEN)
			{
				while (!R.IsBreak()) { if (!ReadAudioEntry()) return false; }
				if (!R.ConsumeBreak()) return false;
			}
			else
			{
				for (uint64 i = 0; i < AEntries; ++i) { if (!ReadAudioEntry()) return false; }
			}
			bHaveAudio = true;
		}
		else if (Key == TEXT("weights"))
		{
			uint64 NumW = 0;
			if (!R.ReadArrayHeader(NumW)) return false;
			if (NumW != static_cast<uint64>(kArkitCount) && NumW != CBOR_INDEFINITE_LEN)
			{
				UE_LOG(LogAtomrAvatar, Warning,
				       TEXT("AtomrAvatar: weights array length %llu (expected %d)"),
				       static_cast<unsigned long long>(NumW), kArkitCount);
				return false;
			}
			if (NumW == CBOR_INDEFINITE_LEN)
			{
				int32 Idx = 0;
				while (!R.IsBreak())
				{
					if (Idx >= kArkitCount) { R.SkipValue(); continue; }
					float V;
					if (!R.ReadFloat32(V)) return false;
					Weights[Idx++] = V;
				}
				if (!R.ConsumeBreak()) return false;
			}
			else
			{
				for (int32 i = 0; i < kArkitCount; ++i)
				{
					float V;
					if (!R.ReadFloat32(V)) return false;
					Weights[i] = V;
				}
			}
			bHaveWeights = true;
		}
		else
		{
			// emotion, body, future fields — tolerate but skip for now.
			// TODO: route emotion into a follow-up Live Link subject if
			// the project needs it; route body curves into a body
			// subject named "AtomrAvatarBody".
			return R.SkipValue();
		}
		return true;
	};

	if (NumEntries == CBOR_INDEFINITE_LEN)
	{
		while (!R.IsBreak()) { if (!ReadEntry()) return false; }
		if (!R.ConsumeBreak()) return false;
	}
	else
	{
		for (uint64 i = 0; i < NumEntries; ++i)
		{
			if (!ReadEntry()) return false;
		}
	}

	if (R.HasError())
	{
		UE_LOG(LogAtomrAvatar, Warning, TEXT("AtomrAvatar: CBOR decode failed"));
		return false;
	}

	// ---- 3) Validate.
	if (!bHaveVersion || WireVersion != 1)
	{
		UE_LOG(LogAtomrAvatar, Warning,
		       TEXT("AtomrAvatar: unsupported wire version %u (expected 1)"), WireVersion);
		return false;
	}
	if (!bHaveWeights)
	{
		UE_LOG(LogAtomrAvatar, Warning, TEXT("AtomrAvatar: frame missing weights"));
		return false;
	}

	// ---- 4) Push to Live Link.
	FScopeLock Lock(&ClientLock);
	if (!Client || bShuttingDown) return false;

	EnsureStaticDataPushed();

	FLiveLinkFrameDataStruct FrameData(FLiveLinkBaseFrameData::StaticStruct());
	FLiveLinkBaseFrameData* Base = FrameData.Cast<FLiveLinkBaseFrameData>();
	check(Base);

	// PropertyValues order MUST match the PropertyNames we sent at
	// static-data time — i.e. GArkitNames in canonical ARKit order.
	Base->PropertyValues.Reset(kArkitCount);
	Base->PropertyValues.Append(Weights);

	// World time stamps the moment of reception; the timecode payload
	// independently records the upstream frame counter so downstream
	// consumers can do drift correction.
	Base->WorldTime = FLiveLinkWorldTime(FPlatformTime::Seconds());

	if (bHaveTC)
	{
		// We assume non-drop-frame, matching `SmpteTimecode` in Rust.
		const FFrameRate FR(static_cast<uint32>(TcRate == 0 ? 30u : TcRate), 1u);
		const FTimecode  TC(TcH, TcM, TcS, TcF, /*bInDropFrameFormat=*/false);
		Base->MetaData.SceneTime = FQualifiedFrameTime(TC, FR);
	}

	const FLiveLinkSubjectKey SubjKey(SourceGuid, SubjectName);
	Client->PushSubjectFrameData_AnyThread(SubjKey, MoveTemp(FrameData));

	// ---- 5) Audio handoff (best effort, never blocks the recv thread).
	if (bHaveAudio && AudioSamples.Num() > 0)
	{
		EnqueueAudio(AudioSamples, AudioSampleRate, AudioChannels);
	}

	return true;
}

// ---------------------------------------------------------------------------
// Live Link static (per-subject) data — sent exactly once.
// ---------------------------------------------------------------------------

void FAtomrAvatarLiveLinkSource::EnsureStaticDataPushed()
{
	// Caller already holds ClientLock and verified Client.
	if (bStaticDataPushed) return;

	FLiveLinkStaticDataStruct StaticData(FLiveLinkBaseStaticData::StaticStruct());
	FLiveLinkBaseStaticData*  Base = StaticData.Cast<FLiveLinkBaseStaticData>();
	check(Base);

	Base->PropertyNames.Reset(kArkitCount);
	for (int32 i = 0; i < kArkitCount; ++i)
	{
		Base->PropertyNames.Add(GArkitNames[i]);
	}

	const FLiveLinkSubjectKey SubjKey(SourceGuid, SubjectName);
	Client->PushSubjectStaticData_AnyThread(
		SubjKey,
		ULiveLinkBasicRole::StaticClass(),
		MoveTemp(StaticData));

	bStaticDataPushed = true;
	UE_LOG(LogAtomrAvatar, Log,
	       TEXT("AtomrAvatar: pushed static data for subject %s (%d ARKit curves)."),
	       *SubjectName.ToString(), kArkitCount);
}

// ---------------------------------------------------------------------------
// Audio enqueue — currently a stub.
// ---------------------------------------------------------------------------

void FAtomrAvatarLiveLinkSource::EnqueueAudio(const TArray<uint8>& SamplesS16Le,
                                              uint32 SampleRateHz,
                                              uint8  Channels)
{
	// TODO: audio playback requires game-thread marshal.
	//
	// To wire this up end-to-end:
	//
	//   1) Add a UPROPERTY USoundWaveProcedural* member on a singleton
	//      UObject (e.g. a UAtomrAvatarAudioBridge subsystem) created
	//      on PostEngineInit. Configure SampleRate, NumChannels,
	//      Duration=INDEFINITELY_LOOPING_DURATION.
	//   2) From this receiver thread, marshal to the game thread:
	//
	//      AsyncTask(ENamedThreads::GameThread,
	//                [Bytes = MoveTemp(SamplesS16Le)]() mutable
	//      {
	//          if (UAtomrAvatarAudioBridge* Bridge = ...)
	//          {
	//              Bridge->Wave->QueueAudio(Bytes.GetData(), Bytes.Num());
	//          }
	//      });
	//
	//   3) The bridge subsystem also spawns a hidden AAudioComponent in
	//      the first loaded UWorld and points it at the procedural
	//      wave, so PIE/Standalone both play out the same audio.
	//
	// Until that bridge exists this function is intentionally a no-op
	// so we don't pretend to deliver audio we're dropping. The
	// blendshapes still flow through, which is what the demo needs
	// first.
	(void)SamplesS16Le; (void)SampleRateHz; (void)Channels;
}
