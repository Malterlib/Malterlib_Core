// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Core/Core>
#include <Mib/Core/PlatformSpecific/MacOSObjC>
#include <Mib/Test/Test>

namespace
{
	using namespace NMib;

	struct CMacOSString_Tests : NTest::CTest
	{
		void f_DoTests();
	};

	void CMacOSString_Tests::f_DoTests()
	{
		DMibTestSuite("UnpairedSurrogate")
		{
			CAutoReleasePool ARPool;

			NStr::CStr const Replacement("\xEF\xBF\xBD");

			auto fExpectConversions = [](NSString *_pString, NStr::CStr const &_Expected)
				{
					CFStringRef pCFString = (__bridge CFStringRef)_pString;

					DMibExpect(NPlatform::fg_MacOS_GetString(_pString), ==, _Expected);
					DMibExpect(NStr::CStr(NPlatform::fg_MacOS_GetStringUntracked(_pString)), ==, _Expected);
					DMibExpect(NPlatform::fg_MacOS_GetString(pCFString), ==, _Expected);
					DMibExpect(NStr::CStr(NPlatform::fg_MacOS_GetStringUntracked(pCFString)), ==, _Expected);
				}
			;

			{
				DMibTestPath("High");

				unichar const Units[] = {'a', 0xD800, 'b'};
				NSString *pString = [NSString stringWithCharacters: Units length: 3];

				fExpectConversions(pString, NStr::CStr("a") + Replacement + "b");
			}

			{
				DMibTestPath("Low And Pair");

				// Only the middle pair encodes U+1F600. The low and high surrogates at the ends are unpaired.
				unichar const Units[] = {0xDC00, 'x', 0xD83D, 0xDE00, 0xD83D};
				NSString *pString = [NSString stringWithCharacters: Units length: 5];

				fExpectConversions(pString, Replacement + "x\xF0\x9F\x98\x80" + Replacement);
			}

			{
				DMibTestPath("Ends At NUL");

				unichar const Units[] = {'a', 0xD800, 0, 'b'};
				NSString *pString = [NSString stringWithCharacters: Units length: 4];

				fExpectConversions(pString, NStr::CStr("a") + Replacement);
			}

			{
				DMibTestPath("Nil");

				fExpectConversions(nil, NStr::CStr());
			}

			{
				DMibTestPath("Valid");

				fExpectConversions(@"åäö", NStr::CStr("åäö"));
			}
		};
	}
}

DMibTestRegister(CMacOSString_Tests, Malterlib::Core);
