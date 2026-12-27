// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

#include "Malterlib_Core_General.h"

namespace NMib
{
	// Utility to call perform an action at the end of scope:
	// {
	//   auto handle = OpenThingie();
	//   auto cleanup = fg_OnScopeExit( [&]{CloseThingie(handle);})
	//   ... Do stuff
	// } // CloseThinie called here

	template <typename t_FOnExitFunctor, bool t_bNoExcept = true>
	struct [[nodiscard]] DMibKeepsContentWithin DMibEndRunsContent TCOnScopeExit
	{
		TCOnScopeExit(TCOnScopeExit const &_Other) = delete;
		TCOnScopeExit(t_FOnExitFunctor const &_fOnExitFunctor) = delete;

		inline_always TCOnScopeExit(t_FOnExitFunctor &&_fOnExitFunctor);
		inline_always TCOnScopeExit(TCOnScopeExit &&_Other);

		inline_always ~TCOnScopeExit() noexcept(t_bNoExcept);

		TCOnScopeExit operator = (TCOnScopeExit const &_Other) = delete;
		TCOnScopeExit &operator = (TCOnScopeExit &&_Other);

		template <typename ...tfp_CParam>
		void operator () (tfp_CParam && ...p_Params);

		inline_always void f_Clear();
		inline_always void f_ClearFunctor();
		inline_always bool f_IsValid() const;

	private:
		t_FOnExitFunctor mp_fOnExitFunctor;
		DMibTellsContentHeld bool mp_bIsValid;
	};

	template <typename tf_FOnExitFunctor>
	inline_always TCOnScopeExit<NTraits::TCRemoveReferenceStorable<tf_FOnExitFunctor>> fg_OnScopeExit(DMibResultHoldsCopyOfArgument tf_FOnExitFunctor &&_fOnExitFunctor);

	struct COnScopeExitHelper
	{
		template <typename tf_FOnExitFunctor>
		inline_always TCOnScopeExit<NTraits::TCRemoveReferenceStorable<tf_FOnExitFunctor>> operator / (DMibResultHoldsCopyOfArgument tf_FOnExitFunctor &&_fOnExitFunctor) const;
	};

	extern COnScopeExitHelper const &g_OnScopeExit;

	struct COnScopeExitHelperWithException
	{
		template <typename tf_FOnExitFunctor>
		inline_always TCOnScopeExit<NTraits::TCRemoveReferenceStorable<tf_FOnExitFunctor>, false> operator / (DMibResultHoldsCopyOfArgument tf_FOnExitFunctor &&_fOnExitFunctor) const;
	};

	extern COnScopeExitHelperWithException const &g_OnScopeExitWithException;

	// Sets a value for the lifetime of the object and puts the previous value back when the object ends:
	// {
	//   TCScopedValue SetCurrent(o_pCurrent, &Local);
	//   ... Code that reads o_pCurrent
	// } // o_pCurrent is the previous value again here
	// The object keeps a copy of the new value while it lives, so a view of a local in the new value is judged by the
	// object's scope. The copy is made into the target, which the object refers to until it puts the previous value back.
	// The previous value is moved out before the new one is assigned, so the new value can't be made of it.
	template <typename t_CType>
	struct [[nodiscard]] TCScopedValue
	{
		template <typename tf_CNewValue>
		inline_always TCScopedValue(DMibKeepsArgument t_CType &o_Value, DMibKeepsArgument DMibKeepsCopyOfArgument tf_CNewValue &&_NewValue);
		inline_always ~TCScopedValue();

		TCScopedValue(TCScopedValue const &_Other) = delete;
		TCScopedValue &operator = (TCScopedValue const &_Other) = delete;

		inline_always t_CType const &f_GetPrevious() const;

	private:
		t_CType &mp_Value;
		t_CType mp_PreviousValue;
	};

	template <typename t_CType, typename t_CNewValue>
	TCScopedValue(t_CType &o_Value, t_CNewValue &&_NewValue) -> TCScopedValue<t_CType>;
}

#include "Malterlib_Core_OnScopeExit.hpp"
