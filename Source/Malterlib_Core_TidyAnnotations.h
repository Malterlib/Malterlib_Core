// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

// Annotations that the malterlib-* clang-tidy checks read and verify. They expand to nothing for other compilers.
//
// The phases of the life of an actor. Once an actor is in a phase it stays in it, because the flags that tell are only ever set:
//   Destroy: the actor is destroyed. fp_DestroyInternal sets the flag f_IsDestroyed() returns, then runs fp_Destroy.
//   StopApp: the app stops. f_StopApp sets m_bStoppingApp, then runs fp_StopApp.
//
// DMibActorEntries(Phases...): the entries of a collection are only removed in the phases, and with Owner by the call that added
//   them with a fresh key. A coroutine may then keep a reference to an entry across a suspension, with a guard of the phases alive.
// DMibActorEntriesOf(Member): a collection member that holds entries of Member, a DMibActorEntries member of the same object, like
//   an intrusive free list of the entries a pool owns; or a pointer member, or a pointer or reference parameter of a member function,
//   that points to one, or a member function of its result. What is taken from it is then kept as an entry of Member. Verified
//   function by function against declarations: only null, a lookup into Member, or a value declared so is put in it.
// DMibActorEntryCleared(Member): a pointer member that holds null or an entry of Member, a collection member of the same object that
//   may lose entries at any time, because every removal from Member clears it, when it points to the removed entry, in the same
//   synchronous step. Verified at each removal and each store: only null or an entry looked up in the same step is put in it. Not
//   together with DMibActorEntriesOf or DMibStaticStorage.
// DMibRemovesNoEntries: a non-const member function of a collection class that removes no entry of its object and gives no
//   non-const view of it away, so a call of it on a DMibActorEntries member isn't a removal. Verified where its body is seen.
// DMibActorPhase(Phases...): a function that only runs in one of the phases. Overrides inherit it.
// DMibActorPhaseEntry(Phase): sets the flag of the phase, then runs it.
// DMibActorPhaseFlag(Phase): the flag of the phase, or what returns it.
// DMibActorPhaseGuard(Phases...): ends the coroutine on resume once the actor is in one of the phases, while its result lives.
//
// DMibRunsToCompletion: a function, or the member functions of a class that isn't an actor, that only ends by finishing, never by
//   being aborted, because it only suspends on concurrent actors. Its callers join it, so it may refer to their data.
// DMibRunsToCompletionEntry: where running to completion begins, by switching to a concurrent actor before it first suspends.
//
// DMibResultEndsBeforeObject: a member function whose result must not outlive its object, like a guard whose lambda uses the
//   object when the guard is destroyed. Its lambda may use the object until it first suspends, and each caller keeps the result
//   in a local declared after the object, itself a local, in the same block, which destroys the result first.
// DMibNamedAsMemberFunction: a static member function named as if it weren't static, as it shares its name with the non-static
//   functions of the same interface, like f_Alloc and f_Free of the allocators. A function of the same name in a derived class
//   takes it from the base.
//
// DMibRunsGivenFunction: a function that calls its first callable argument with its remaining arguments, and keeps both until the
//   result of that call is done. The parameters of a closure given to it are initialized from those arguments.
// DMibKeepsArgument: a parameter whose pointer, reference or view the function keeps after it returns. The object a constructor
//   makes keeps it, and uses it where the object is used or destroyed.
// DMibSetByOwnClass: a pointer or reference member that only points where the constructors and member functions of its class point
//   it. Without it, what such a member points to can't be told.
// DMibSetInConstructor: a member that only the constructors and the destructor of its class change, like a const member. A coroutine
//   of an actor that holds it by value may then keep a reference into it across a suspension. Verified function by function against
//   declarations, as const would be: elsewhere it is only given to what takes it by value or as const, or to a const member
//   function or one with a declared const twin; a cast that takes const away, ending or remaking it and writing its bytes aren't
//   followed.
// DMibKeepsGivenFunction: a parameter whose callable the function keeps alive for as long as what it starts from it runs, or only
//   runs on an actor. Also on a function, constructor or operator with exactly one parameter that can hold a callable (a template
//   parameter type, a function pointer or reference, a class with a call operator; a parameter pack doesn't count), which it names;
//   with none or several, put it on the parameter. On a class, for its constructors and operators: an axiom about the objects of
//   the class, each keeping the callable it was constructed from, or given by operator= or an operator, alive for as long as what
//   it starts from it runs, wherever the object lives and also across its own destruction (a local keeper, a temporary); its copy
//   and move constructors copy a keeper and don't vouch for a callable of the class itself. Only a closure given as that
//   parameter's argument is credited. Verified in the body of a function declared so itself, against declarations (a class's
//   constructors and operators are trusted): the callable is only given on to what is declared so, or called in a coroutine that
//   holds it by value and awaited in the same expression.
// DMibStaticStorage: a pointer or reference parameter, member or variable, or a function of its result, that points or refers to
//   what is null or has static storage duration. Coroutines may then keep it across suspensions. Verified function by function
//   against declarations: only null, the address of a static object, a string literal, or a value declared so may flow into it.
// DMibReturnsThreadLocal: a function whose result, by reference, pointer or view, is data of the thread that calls it, whatever it
//   is given. The thread-local checks then know what its callers get from its declaration. Verified function by function against
//   declarations: each return gives a thread_local variable, what a function declared so gives, or a part of those.
// DMibReturnsGivenThreadLocal: a function whose result is thread-local data of the thread its arguments name, not the caller's,
//   like fg_SystemThreadLocal(_ThreadID). Verified the same way: each return gives what a function declared so gives, or a part of it.
// DMibReturnsPart(): a parameter, or a member function for the object it is called on, whose part the function returns: what it
//   returns, by pointer, reference, view or iterator, is that argument or object or a part of it by containment, or null (of a
//   coroutine, what its future gives). What a call gives is then what that argument is: stable, thread-local data or an entry when
//   it is, which no check reads from the function's body. DMibReturnsPart(Member) on a member function: a part of that member of
//   the object, credited as a lookup into Member written at the call. Verified at each return against declarations.
// DMibIntrusiveLink: a class whose objects hold only the links of an intrusive collection: they refer to the other objects linked
//   into that collection and never to a value they were given. A member of such a class then doesn't make what holds it able to
//   carry what a coroutine borrows from a parameter declared DMibStaticStorage. Trusted, not verified (a body can't show it).
// DMibIntrusiveCollection: a collection class (or class template) that links the objects it is given and never copies or owns
//   them: what it holds of an object is the object itself, threaded through the object's links. An annotated member of such a
//   collection whose element type is the object type itself is then an intrusive collection of entries. Trusted, not verified.
// DMibKeepsThis: an owner parameter of a member function that owns the object the function runs on. Without it, an owner parameter
//   doesn't keep the object alive. On a member function: its result owns the object the function runs on.
// DMibDistinct: a parameter that refers to, and owns, no object any other parameter of the function refers to or owns, nor the object
//   a member function runs on. Without it, two parameters of one type, or a parameter and that object, may be the same object.
// DMibReturnsNew: a function whose result owns a new object each time it is called. Without it, the results of two calls of a
//   function whose body isn't seen may own the same object.
// DMibOwnActor: a pointer or reference parameter, or a pointer or reference data member, that is the actor its function or object
//   works for, like the m_pThis of a CActorInternal. Verified where it is given: each argument of a call or construction, and each
//   value stored into the member, is the own object of the code that gives it (this, or what is proven to be it), what that object
//   holds by value, or null.

#if defined(__clang__)
#	define DMibActorEntries(...) [[clang::annotate("malterlib-actor-entries", #__VA_ARGS__)]]
#	define DMibActorEntriesOf(d_Member) [[clang::annotate("malterlib-actor-entries-of", #d_Member)]]
#	define DMibActorEntryCleared(d_Member) [[clang::annotate("malterlib-actor-entry-cleared", #d_Member)]]
#	define DMibRemovesNoEntries [[clang::annotate("malterlib-removes-no-entries")]]
#	define DMibActorPhase(...) [[clang::annotate("malterlib-actor-phase", #__VA_ARGS__)]]
#	define DMibActorPhaseEntry(...) [[clang::annotate("malterlib-actor-phase-entry", #__VA_ARGS__)]]
#	define DMibActorPhaseFlag(...) [[clang::annotate("malterlib-actor-phase-flag", #__VA_ARGS__)]]
#	define DMibActorPhaseGuard(...) [[clang::annotate("malterlib-actor-phase-guard", #__VA_ARGS__)]]
#	define DMibRunsToCompletion [[clang::annotate("malterlib-runs-to-completion")]]
#	define DMibRunsToCompletionEntry [[clang::annotate("malterlib-runs-to-completion-entry")]]
#	define DMibResultEndsBeforeObject [[clang::annotate("malterlib-result-ends-before-object")]]
#	define DMibNamedAsMemberFunction [[clang::annotate("malterlib-named-as-member-function")]]
#	define DMibRunsGivenFunction [[clang::annotate("malterlib-runs-given-function")]]
#	define DMibKeepsArgument [[clang::annotate("malterlib-keeps-argument")]]
#	define DMibSetByOwnClass [[clang::annotate("malterlib-set-by-own-class")]]
#	define DMibSetInConstructor [[clang::annotate("malterlib-set-in-constructor")]]
#	define DMibStaticStorage [[clang::annotate("malterlib-static-storage")]]
#	define DMibKeepsGivenFunction [[clang::annotate("malterlib-keeps-given-function")]]
#	define DMibReturnsThreadLocal [[clang::annotate("malterlib-returns-thread-local")]]
#	define DMibReturnsGivenThreadLocal [[clang::annotate("malterlib-returns-given-thread-local")]]
#	define DMibReturnsPart(...) [[clang::annotate("malterlib-returns-part", #__VA_ARGS__)]]
#	define DMibIntrusiveLink [[clang::annotate("malterlib-intrusive-link")]]
#	define DMibIntrusiveCollection [[clang::annotate("malterlib-intrusive-collection")]]
#	define DMibKeepsThis [[clang::annotate("malterlib-keeps-this")]]
#	define DMibDistinct [[clang::annotate("malterlib-distinct")]]
#	define DMibReturnsNew [[clang::annotate("malterlib-returns-new")]]
#	define DMibOwnActor [[clang::annotate("malterlib-own-actor")]]
#else
#	define DMibActorEntries(...)
#	define DMibActorEntriesOf(d_Member)
#	define DMibActorEntryCleared(d_Member)
#	define DMibRemovesNoEntries
#	define DMibActorPhase(...)
#	define DMibActorPhaseEntry(...)
#	define DMibActorPhaseFlag(...)
#	define DMibActorPhaseGuard(...)
#	define DMibRunsToCompletion
#	define DMibRunsToCompletionEntry
#	define DMibResultEndsBeforeObject
#	define DMibNamedAsMemberFunction
#	define DMibRunsGivenFunction
#	define DMibKeepsArgument
#	define DMibSetByOwnClass
#	define DMibSetInConstructor
#	define DMibStaticStorage
#	define DMibKeepsGivenFunction
#	define DMibReturnsThreadLocal
#	define DMibReturnsGivenThreadLocal
#	define DMibReturnsPart(...)
#	define DMibIntrusiveLink
#	define DMibIntrusiveCollection
#	define DMibKeepsThis
#	define DMibDistinct
#	define DMibReturnsNew
#	define DMibOwnActor
#endif

// MAL-250 validation only: the annotations of that work switched off, to compare its build with the one before it.
#ifdef MAL250_ANNOTATIONS_OFF
#	undef DMibActorEntriesOf
#	undef DMibStaticStorage
#	undef DMibKeepsGivenFunction
#	undef DMibReturnsThreadLocal
#	undef DMibReturnsGivenThreadLocal
#	undef DMibReturnsPart
#	undef DMibIntrusiveLink
#	undef DMibIntrusiveCollection
#	define DMibActorEntriesOf(d_Member)
#	define DMibStaticStorage
#	define DMibKeepsGivenFunction
#	define DMibReturnsThreadLocal
#	define DMibReturnsGivenThreadLocal
#	define DMibReturnsPart(...)
#	define DMibIntrusiveLink
#	define DMibIntrusiveCollection
#endif
