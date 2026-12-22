// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Core/Core>

#include "Malterlib_Core_Platform_MacOS_ObjC.h"

// The runtime's pool entry points are what @autoreleasepool compiles to; they are not declared
// by the SDK headers, and NSAutoreleasePool cannot be named under ARC
extern "C" void *objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void *_pPool);

namespace NMib
{
	CAutoReleasePool::CAutoReleasePool()
		: mp_pPool(objc_autoreleasePoolPush())
	{
	}

	CAutoReleasePool::~CAutoReleasePool()
	{
		objc_autoreleasePoolPop(mp_pPool);
	}

	namespace NPlatform
	{
		namespace
		{
			// Write directly into the result so untracked conversions never need a temporary on the tracked heap.
			template <typename tf_CStr>
			tf_CStr fg_FromUTF16Repaired(CFStringRef _pString)
			{
				CFIndex nUnits = CFStringGetLength(_pString);

				CFStringInlineBuffer Units;
				CFStringInitInlineBuffer(_pString, &Units, CFRangeMake(0, nUnits));

				// Allow three UTF-8 bytes per UTF-16 code unit plus the terminator. A surrogate pair needs only four bytes.
				if (umint(nUnits) > (NMib::TCLimitsInt<umint>::mc_Max - 1) / 3)
					DMibError("The UTF-8 buffer size would overflow for this UTF-16 string");

				tf_CStr Result;
				ch8 *pOutput = Result.f_GetStr(umint(nUnits) * 3 + 1);
				umint iOutput = 0;

				for (CFIndex iUnit = 0; iUnit < nUnits; ++iUnit)
				{
					uint32 Codepoint = CFStringGetCharacterFromInlineBuffer(&Units, iUnit);
					if (!Codepoint)
						break;

					if (Codepoint >= 0xD800 && Codepoint <= 0xDBFF && iUnit + 1 < nUnits)
					{
						uint32 Low = CFStringGetCharacterFromInlineBuffer(&Units, iUnit + 1);
						if (Low >= 0xDC00 && Low <= 0xDFFF)
						{
							Codepoint = 0x10000 + ((Codepoint - 0xD800) << 10) + (Low - 0xDC00);
							++iUnit;
						}
					}

					if (Codepoint >= 0xD800 && Codepoint <= 0xDFFF)
						Codepoint = 0xFFFD;

					if (Codepoint < 0x80)
						pOutput[iOutput++] = ch8(Codepoint);
					else if (Codepoint < 0x800)
					{
						pOutput[iOutput++] = ch8(0xC0 | (Codepoint >> 6));
						pOutput[iOutput++] = ch8(0x80 | (Codepoint & 0x3F));
					}
					else if (Codepoint < 0x10000)
					{
						pOutput[iOutput++] = ch8(0xE0 | (Codepoint >> 12));
						pOutput[iOutput++] = ch8(0x80 | ((Codepoint >> 6) & 0x3F));
						pOutput[iOutput++] = ch8(0x80 | (Codepoint & 0x3F));
					}
					else
					{
						pOutput[iOutput++] = ch8(0xF0 | (Codepoint >> 18));
						pOutput[iOutput++] = ch8(0x80 | ((Codepoint >> 12) & 0x3F));
						pOutput[iOutput++] = ch8(0x80 | ((Codepoint >> 6) & 0x3F));
						pOutput[iOutput++] = ch8(0x80 | (Codepoint & 0x3F));
					}
				}

				pOutput[iOutput] = 0;
				Result.f_TrimSize();

				return Result;
			}
		}

		NSString *fg_MacOS_GetString(NStr::CStr const &_Str)
		{
			return [[NSString alloc] initWithUTF8String: _Str.f_GetStr()];
		}

		// Return an empty string for nil. Conversion stops at U+0000 and replaces each unpaired UTF-16 surrogate with U+FFFD.
		NStr::CStr fg_MacOS_GetString(NSString *_pStr)
		{
			if (!_pStr)
				return {};

			auto pString = _pStr.UTF8String;
			if (!pString)
				return fg_FromUTF16Repaired<NStr::CStr>((__bridge CFStringRef)_pStr);

			NStr::CStr Return(pString);

			return Return;
		}

		// Use the same conversion as fg_MacOS_GetString(NSString *) without allocating on the tracked heap.
		NStr::CStrNonTracked fg_MacOS_GetStringUntracked(NSString *_pStr)
		{
			if (!_pStr)
				return {};

			auto pString = _pStr.UTF8String;
			if (!pString)
				return fg_FromUTF16Repaired<NStr::CStrNonTracked>((__bridge CFStringRef)_pStr);

			NStr::CStrNonTracked Return(pString);

			return Return;
		}

		// Return an empty string for a null reference. As for NSString, stop at U+0000 and replace unpaired surrogates with U+FFFD.
		NStr::CStr fg_MacOS_GetString(CFStringRef _pKey)
		{
			if (!_pKey)
				return {};

			umint MaxNeededSize = umint(CFStringGetLength(_pKey)) * 4u + 1u;

			auto pUTF8 = CFStringGetCStringPtr(_pKey, kCFStringEncodingUTF8);
			if (pUTF8)
				return NStr::CStr(pUTF8);

			NStr::CStr Return;
			if (!CFStringGetCString(_pKey, Return.f_GetStr(MaxNeededSize), MaxNeededSize, kCFStringEncodingUTF8))
			{
				// Avoid holding two full conversion buffers at once.
				Return.f_Clear();

				return fg_FromUTF16Repaired<NStr::CStr>(_pKey);
			}

			Return.f_TrimSize();

			return Return;
		}

		// Use the same conversion as fg_MacOS_GetString(CFStringRef) without allocating on the tracked heap.
		NStr::CStrNonTracked fg_MacOS_GetStringUntracked(CFStringRef _pKey)
		{
			if (!_pKey)
				return {};

			umint MaxNeededSize = umint(CFStringGetLength(_pKey)) * 4u + 1u;

			auto pUTF8 = CFStringGetCStringPtr(_pKey, kCFStringEncodingUTF8);
			if (pUTF8)
				return NStr::CStrNonTracked(pUTF8);

			NStr::CStrNonTracked Return;
			if (!CFStringGetCString(_pKey, Return.f_GetStr(MaxNeededSize), MaxNeededSize, kCFStringEncodingUTF8))
			{
				// Avoid holding two full conversion buffers at once.
				Return.f_Clear();

				return fg_FromUTF16Repaired<NStr::CStrNonTracked>(_pKey);
			}

			Return.f_TrimSize();

			return Return;
		}
	}
}
