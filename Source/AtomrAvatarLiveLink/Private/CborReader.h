// Copyright atomr-agents contributors. SPDX-License-Identifier: Apache-2.0 OR MIT
//
// Minimal CBOR (RFC 8949) decoder, header-only. Hand-written to avoid
// a third-party dependency. Handles the subset emitted by ciborium for
// the atomr-agents WireFrame:
//
//   Major 0  unsigned int  (u8/u16/u32/u64 — we accept up to u64 but
//                            most fields read as u32)
//   Major 1  negative int  (decoded but rarely used; we expose as i64)
//   Major 2  byte string   (definite length only — accepted for any
//                            field that ciborium might encode this way;
//                            currently NOT used for samples_s16le
//                            because serde derive on Vec<u8> emits a
//                            sequence, not a byte string)
//   Major 3  text string   (definite length only — UTF-8)
//   Major 4  array         (definite + indefinite length)
//   Major 5  map           (definite + indefinite length)
//   Major 6  semantic tag  (skipped — value is the next item)
//   Major 7  simple/float  (false/true/null/undefined, f16/f32/f64,
//                            indefinite-break marker)
//
// Design:
//   - Single FCborReader struct that walks a const uint8* buffer.
//   - All read functions return bool for success and set bError on
//     failure. After an error the reader refuses further work.
//   - Helpers SkipValue(), ReadMapHeader(), ReadArrayHeader() let the
//     source code walk a map order-tolerantly.
//
// What this is NOT:
//   - Not a streaming decoder. We require the full payload up front.
//   - Not a validator beyond what is required to consume the bytes.
//   - Does not allocate; consumers copy substrings out themselves.
//
// References: RFC 8949 §3 (encoding); ciborium-ll source for the exact
// byte patterns it emits.

#pragma once

#include "CoreMinimal.h"
#include "HAL/UnrealMemory.h"

namespace AtomrAvatar
{

enum class ECborMajor : uint8
{
	UnsignedInt = 0,
	NegativeInt = 1,
	ByteString  = 2,
	TextString  = 3,
	Array       = 4,
	Map         = 5,
	Tag         = 6,
	Simple      = 7,
};

/** Sentinel used to indicate an indefinite-length container. */
static constexpr uint64 CBOR_INDEFINITE_LEN = UINT64_MAX;

/** Reader for one in-memory CBOR document. */
class FCborReader
{
public:
	FCborReader(const uint8* InData, int64 InSize)
		: Data(InData), Size(InSize), Pos(0), bError(false) {}

	bool HasError() const { return bError; }
	int64 Tell() const { return Pos; }
	bool AtEnd() const { return Pos >= Size; }

	/** Peek the major type of the next item without advancing. */
	bool PeekMajor(ECborMajor& OutMajor) const
	{
		if (bError || Pos >= Size) return false;
		OutMajor = static_cast<ECborMajor>((Data[Pos] >> 5) & 0x07);
		return true;
	}

	/** Peek the low-5-bit additional info of the next item. */
	bool PeekAdditional(uint8& OutAi) const
	{
		if (bError || Pos >= Size) return false;
		OutAi = Data[Pos] & 0x1F;
		return true;
	}

	/** True if the next byte is the indefinite-length break (0xFF). */
	bool IsBreak() const
	{
		return !bError && Pos < Size && Data[Pos] == 0xFF;
	}

	/** Consume the indefinite-length break marker. */
	bool ConsumeBreak()
	{
		if (!IsBreak()) { Fail(); return false; }
		++Pos;
		return true;
	}

	/**
	 * Read a map header. Sets OutLen to the entry count, or
	 * CBOR_INDEFINITE_LEN for an indefinite-length map (caller then
	 * loops until IsBreak() is true and finishes with ConsumeBreak()).
	 */
	bool ReadMapHeader(uint64& OutLen)
	{
		return ReadContainerHeader(ECborMajor::Map, OutLen);
	}

	/** Read an array header. See ReadMapHeader for indefinite-length semantics. */
	bool ReadArrayHeader(uint64& OutLen)
	{
		return ReadContainerHeader(ECborMajor::Array, OutLen);
	}

	bool ReadUInt64(uint64& OutValue)
	{
		uint8 Major, Ai;
		uint64 Arg;
		if (!ReadHead(Major, Ai, Arg)) return false;
		if (Major != static_cast<uint8>(ECborMajor::UnsignedInt))
		{
			Fail();
			return false;
		}
		OutValue = Arg;
		return true;
	}

	bool ReadUInt32(uint32& OutValue)
	{
		uint64 V;
		if (!ReadUInt64(V)) return false;
		if (V > TNumericLimits<uint32>::Max()) { Fail(); return false; }
		OutValue = static_cast<uint32>(V);
		return true;
	}

	bool ReadUInt16(uint16& OutValue)
	{
		uint64 V;
		if (!ReadUInt64(V)) return false;
		if (V > TNumericLimits<uint16>::Max()) { Fail(); return false; }
		OutValue = static_cast<uint16>(V);
		return true;
	}

	bool ReadUInt8(uint8& OutValue)
	{
		uint64 V;
		if (!ReadUInt64(V)) return false;
		if (V > TNumericLimits<uint8>::Max()) { Fail(); return false; }
		OutValue = static_cast<uint8>(V);
		return true;
	}

	/**
	 * Read a small unsigned int regardless of whether it was encoded
	 * as major-0 or, surprisingly, as a negative int (we coerce). Used
	 * for the audio samples array where each element is a u8 but
	 * defensive code wants to accept both.
	 */
	bool ReadByteFromInt(uint8& OutValue)
	{
		uint8 Major, Ai;
		uint64 Arg;
		const int64 Start = Pos;
		if (!ReadHead(Major, Ai, Arg)) return false;
		if (Major == static_cast<uint8>(ECborMajor::UnsignedInt))
		{
			if (Arg > 255) { Pos = Start; Fail(); return false; }
			OutValue = static_cast<uint8>(Arg);
			return true;
		}
		// Reject anything else.
		Pos = Start;
		Fail();
		return false;
	}

	bool ReadBool(bool& OutValue)
	{
		uint8 Major, Ai;
		uint64 Arg;
		if (!ReadHead(Major, Ai, Arg)) return false;
		if (Major != static_cast<uint8>(ECborMajor::Simple)) { Fail(); return false; }
		if (Ai == 20) { OutValue = false; return true; }
		if (Ai == 21) { OutValue = true;  return true; }
		Fail();
		return false;
	}

	/** Reads f16/f32/f64 and widens to f32. */
	bool ReadFloat32(float& OutValue)
	{
		double D;
		if (!ReadFloat64(D)) return false;
		OutValue = static_cast<float>(D);
		return true;
	}

	bool ReadFloat64(double& OutValue)
	{
		if (bError || Pos >= Size) { Fail(); return false; }
		const uint8 Initial = Data[Pos];
		const uint8 Major = (Initial >> 5) & 0x07;
		const uint8 Ai    = Initial & 0x1F;
		if (Major != static_cast<uint8>(ECborMajor::Simple)) { Fail(); return false; }
		++Pos;
		if (Ai == 25) // f16
		{
			uint16 Bits;
			if (!ReadFixedBE(reinterpret_cast<uint8*>(&Bits), 2)) return false;
			OutValue = HalfToFloat(Bits);
			return true;
		}
		if (Ai == 26) // f32
		{
			uint32 Bits;
			if (!ReadFixedBE(reinterpret_cast<uint8*>(&Bits), 4)) return false;
			float F;
			FMemory::Memcpy(&F, &Bits, 4);
			OutValue = static_cast<double>(F);
			return true;
		}
		if (Ai == 27) // f64
		{
			uint64 Bits;
			if (!ReadFixedBE(reinterpret_cast<uint8*>(&Bits), 8)) return false;
			double D;
			FMemory::Memcpy(&D, &Bits, 8);
			OutValue = D;
			return true;
		}
		Fail();
		return false;
	}

	/** Read a text string into an FString (UTF-8 → TCHAR). */
	bool ReadTextString(FString& Out)
	{
		uint8 Major, Ai;
		uint64 Arg;
		if (!ReadHead(Major, Ai, Arg)) return false;
		if (Major != static_cast<uint8>(ECborMajor::TextString)) { Fail(); return false; }
		if (Ai == 31)
		{
			// Indefinite-length text string: concatenation of chunks.
			Out.Reset();
			while (!IsBreak())
			{
				FString Chunk;
				if (!ReadTextString(Chunk)) return false;
				Out.Append(Chunk);
			}
			return ConsumeBreak();
		}
		if (Arg > static_cast<uint64>(Size - Pos)) { Fail(); return false; }
		// UTF-8 → TCHAR. UTF8_TO_TCHAR needs a NUL-terminated input,
		// so we copy into a temporary buffer first.
		StringFCstr Tmp(reinterpret_cast<const ANSICHAR*>(Data + Pos),
		                static_cast<int32>(Arg));
		Out = FString(UTF8_TO_TCHAR(Tmp.c_str_local()));
		Pos += static_cast<int64>(Arg);
		return true;
	}

	/** Read a byte string into Out (resized). Definite-length only. */
	bool ReadByteString(TArray<uint8>& Out)
	{
		uint8 Major, Ai;
		uint64 Arg;
		if (!ReadHead(Major, Ai, Arg)) return false;
		if (Major != static_cast<uint8>(ECborMajor::ByteString)) { Fail(); return false; }
		if (Ai == 31)
		{
			// Indefinite-length byte string: concatenation of chunks.
			Out.Reset();
			while (!IsBreak())
			{
				TArray<uint8> Chunk;
				if (!ReadByteString(Chunk)) return false;
				Out.Append(Chunk);
			}
			return ConsumeBreak();
		}
		if (Arg > static_cast<uint64>(Size - Pos)) { Fail(); return false; }
		Out.SetNumUninitialized(static_cast<int32>(Arg));
		FMemory::Memcpy(Out.GetData(), Data + Pos, static_cast<int32>(Arg));
		Pos += static_cast<int64>(Arg);
		return true;
	}

	/** Skip an arbitrary value (used to ignore unknown map entries). */
	bool SkipValue()
	{
		uint8 Major, Ai;
		uint64 Arg;
		const int64 Start = Pos;
		if (!ReadHead(Major, Ai, Arg)) return false;
		switch (static_cast<ECborMajor>(Major))
		{
		case ECborMajor::UnsignedInt:
		case ECborMajor::NegativeInt:
			return true;
		case ECborMajor::ByteString:
		case ECborMajor::TextString:
		{
			if (Ai == 31)
			{
				while (!IsBreak()) { if (!SkipValue()) return false; }
				return ConsumeBreak();
			}
			if (Arg > static_cast<uint64>(Size - Pos)) { Pos = Start; Fail(); return false; }
			Pos += static_cast<int64>(Arg);
			return true;
		}
		case ECborMajor::Array:
		{
			if (Ai == 31)
			{
				while (!IsBreak()) { if (!SkipValue()) return false; }
				return ConsumeBreak();
			}
			for (uint64 i = 0; i < Arg; ++i) { if (!SkipValue()) return false; }
			return true;
		}
		case ECborMajor::Map:
		{
			if (Ai == 31)
			{
				while (!IsBreak()) { if (!SkipValue()) return false; if (!SkipValue()) return false; }
				return ConsumeBreak();
			}
			for (uint64 i = 0; i < Arg; ++i)
			{
				if (!SkipValue()) return false; // key
				if (!SkipValue()) return false; // value
			}
			return true;
		}
		case ECborMajor::Tag:
			// Tag: the tagged value follows, recurse.
			return SkipValue();
		case ECborMajor::Simple:
			// ReadHead already advanced past the f16/f32/f64 payload
			// (via its fixed-arg dispatch on Ai==25/26/27). For
			// false/true/null/undefined (Ai==20..23) only the head byte
			// was consumed, which is also correct. Nothing more to do.
			return true;
		}
		Fail();
		return false;
	}

private:
	const uint8* Data;
	int64        Size;
	int64        Pos;
	bool         bError;

	void Fail() { bError = true; }

	/**
	 * Read a CBOR head (initial byte + length argument bytes).
	 * For indefinite-length (Ai==31) sets Arg = CBOR_INDEFINITE_LEN.
	 * Does NOT consume the payload that follows (string/array/map
	 * bodies, float bits, etc.).
	 */
	bool ReadHead(uint8& OutMajor, uint8& OutAi, uint64& OutArg)
	{
		if (bError || Pos >= Size) { Fail(); return false; }
		const uint8 Initial = Data[Pos++];
		OutMajor = (Initial >> 5) & 0x07;
		OutAi    = Initial & 0x1F;
		if (OutAi < 24) { OutArg = OutAi; return true; }
		if (OutAi == 24) // 1-byte arg
		{
			if (Pos + 1 > Size) { Fail(); return false; }
			OutArg = Data[Pos++];
			return true;
		}
		if (OutAi == 25) // 2-byte arg (BE)
		{
			if (Pos + 2 > Size) { Fail(); return false; }
			uint16 V;
			if (!ReadFixedBE(reinterpret_cast<uint8*>(&V), 2)) return false;
			OutArg = V;
			return true;
		}
		if (OutAi == 26) // 4-byte arg
		{
			if (Pos + 4 > Size) { Fail(); return false; }
			uint32 V;
			if (!ReadFixedBE(reinterpret_cast<uint8*>(&V), 4)) return false;
			OutArg = V;
			return true;
		}
		if (OutAi == 27) // 8-byte arg
		{
			if (Pos + 8 > Size) { Fail(); return false; }
			uint64 V;
			if (!ReadFixedBE(reinterpret_cast<uint8*>(&V), 8)) return false;
			OutArg = V;
			return true;
		}
		if (OutAi == 31) // indefinite-length marker (containers/strings) or break (handled elsewhere)
		{
			OutArg = CBOR_INDEFINITE_LEN;
			return true;
		}
		Fail(); // 28..30 are reserved
		return false;
	}

	bool ReadContainerHeader(ECborMajor Expected, uint64& OutLen)
	{
		uint8 Major, Ai;
		uint64 Arg;
		if (!ReadHead(Major, Ai, Arg)) return false;
		if (Major != static_cast<uint8>(Expected)) { Fail(); return false; }
		OutLen = (Ai == 31) ? CBOR_INDEFINITE_LEN : Arg;
		return true;
	}

	/** Read N bytes big-endian into Dst (Dst is little-endian native). */
	bool ReadFixedBE(uint8* Dst, int32 N)
	{
		if (Pos + N > Size) { Fail(); return false; }
		// Byte-swap from BE on wire to native (LE on x86/x64/arm64-linux).
		for (int32 i = 0; i < N; ++i)
		{
			Dst[N - 1 - i] = Data[Pos + i];
		}
		Pos += N;
		return true;
	}

	static double HalfToFloat(uint16 H)
	{
		// IEEE 754 binary16 → binary64.
		const uint32 Sign = (H >> 15) & 0x1;
		const uint32 Exp  = (H >> 10) & 0x1F;
		const uint32 Mant = H & 0x3FF;
		uint32 Bits;
		if (Exp == 0)
		{
			if (Mant == 0) // ±0
			{
				Bits = Sign << 31;
			}
			else // subnormal
			{
				uint32 E = 1;
				uint32 M = Mant;
				while ((M & 0x400) == 0) { M <<= 1; ++E; }
				M &= 0x3FF;
				Bits = (Sign << 31) | ((127 - 15 - E + 1) << 23) | (M << 13);
			}
		}
		else if (Exp == 31) // inf / nan
		{
			Bits = (Sign << 31) | (0xFFu << 23) | (Mant << 13);
		}
		else
		{
			Bits = (Sign << 31) | ((Exp - 15 + 127) << 23) | (Mant << 13);
		}
		float F;
		FMemory::Memcpy(&F, &Bits, 4);
		return static_cast<double>(F);
	}

	// Tiny in-place ASCII/UTF-8 holder for ReadTextString's UTF8_TO_TCHAR
	// path. We allocate a small stack buffer that survives long enough
	// to call FString::ConstructFromUtf8 via UTF8_TO_TCHAR.
	struct StringFCstr
	{
		TArray<ANSICHAR> Buf;
		StringFCstr(const ANSICHAR* Src, int32 Len)
		{
			Buf.SetNumUninitialized(Len + 1);
			FMemory::Memcpy(Buf.GetData(), Src, Len);
			Buf[Len] = '\0';
		}
		const ANSICHAR* c_str_local() const { return Buf.GetData(); }
	};
};

} // namespace AtomrAvatar
