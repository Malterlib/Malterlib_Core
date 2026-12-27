// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

// Annotations that the malterlib-* clang-tidy checks read and verify. They expand to nothing for other compilers.
//
// They also expand to nothing where no check reads them, because the LLVM binaries make code for them: an annotated data member or parameter goes
// through a call that keeps the optimizer from seeing what it holds. Who reads them: clang-tidy, which defines __clang_analyzer__, the compiler
// plugin, for which the build defines DMibTidyAnnotations with MalterlibTidyInBuild (Shared_Compile_MalterlibTidy.MSettings), and clangd, for which
// Tools/ClangD/.clangd defines it. So a build with the plugin makes slower programs than one without it.
// TODO: Remove the condition on __clang_analyzer__ and DMibTidyAnnotations once the LLVM binaries make no code for annotations that start with
// "malterlib-". The compiler has that change, but the binaries must be built from it first.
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
// DMibKeepsArgumentIf(Condition), DMibKeepsArgumentItselfIf(Condition): as DMibKeepsArgument where the constant condition is true, for
//   a template whose keep depends on its arguments: the first keeps what a copy of the argument can refer to, the second the argument
//   object itself.
// DMibKeepsCopyOfArgument: a reference parameter of which the function keeps a copy, not the object it is given: what the copy refers to
//   is kept.
// DMibResultHoldsCopyOfArgument: a parameter of which the function's result holds a copy, not the object it is given, like a handle made
//   from parameters: what the copy refers to is held by the result.
// DMibKeepsContentWithin: a class whose objects keep what they hold: no member function gives that, or an address of the object or of a
//   part of it, to anything outside, and a constructor or an assignment puts what it is given only into the object. Verified in each
//   member function's own body. Not of its bases, nor of a class derived from it.
// DMibEndRunsContent: a class whose end runs what the object still holds, and is done with it when it returns, like a scope guard. What
//   that refers to has to be there until then. Verified in the destructor's own body: each member that can be called is called on every
//   way, but where it is null or a DMibTellsContentHeld member says that nothing is held.
// DMibTellsContentHeld: a bool member of such a class that is true while the object holds what its end has to run. Verified in the bodies
//   that put something into the object: they set it.
// DMibKeepsEntriesIf(Condition): as DMibKeepsEntries where the constant condition is true, and as if nothing were declared where it is not,
//   for a member function with an explicit object that takes the entries out of an object given as an rvalue.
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
// DMibNotGivenBack: a pointer, reference or view parameter whose argument the function never gives back, by its result, a part of it
//   or what is reached through it, and never stores where it can be read after the call. A lookup whose key parameter is declared
//   so is credited where it is called. Verified in the function's own body, at each return and each such store.
// DMibRunsGivenFunctionInPlace: a callable parameter that the function only calls before it returns, keeping no copy of it. A
//   closure written at such a call is judged as a lambda called in place there. Verified in the function's own body.
// DMibRunsGivenFunctionBeforeCompletion: a parameter of a coroutine that it uses only until the future it returns has completed, like
//   a function it runs on other actors and joins. A caller that awaits the call directly keeps nothing it gives there; one that
//   keeps or drops the future does.
// DMibReturnsAsyncDestroy: a function whose result, or what its future gives, is the awaiter of an async destroy, like
//   fg_AsyncDestroy's. Its calls are checked as those of fg_AsyncDestroy are: awaited where made, the guard kept in a named local.
// DMibRunsAtScopeEnd: the callable parameter of such a function that is the cleanup, run when the scope ends: what it captures by
//   reference is checked as fg_AsyncDestroy's cleanup is.
// DMibReadAtScopeEnd: a reference parameter of such a function whose argument the guard uses when the scope ends. The argument
//   must then be a local of the function that awaits the guard, not a member, a reference parameter or a temporary.
// DMibUncheckedAddress: an integer parameter that holds an address whose origin the checks don't follow, like fg_UncheckedAddress's
//   (Malterlib_Core_General.h): the platform layer's explicit conversion of a native handle or address. A caller gives it any integer.
// DMibUnverified: a function whose declarations are taken as given: its body isn't checked against them by the flow rules
//   (the returned part, keeping, const removal, integer and pointer conversions). Its callers are checked against its declarations
//   as any function's. Only for the few lines the checks can't follow by construction (a cast past a header, a tagged link,
//   container_of, placement storage); each use is listed in UNVERIFIED-FUNCTIONS.md.
// DMibOwnedPart: a pointer data member whose target (of a buffer every element, of a node pointer the node) belongs to the object
//   and lives at least as long as the object holds it, by unique or shared ownership: a part of the object for every rule.
// DMibReturnsReachable: on a function (the object form) or a parameter: what the function returns is reachable from that object,
//   through any members, pointers and links, and valid while it is, but not a part of it: an intrusive collection's lookups.
// DMibOwnsLinked: a by-value intrusive collection member whose linked objects belong to the object that holds it: what its
//   DMibReturnsReachable accessors give, and what is linked into it, is a part of that object.
// DMibSharedPart: a pointer member whose pointee the class keeps alive by a reference count that its copies share, like a string's
//   shared block: a copy of the object takes a share.
// DMibEntryView: a class whose objects designate an entry of a collection and remove nothing, like the result of a map's insert or
//   find: the entry can outlive the object.
// DMibUnlinksEntry: the entry parameter of an intrusive collection's linking member: linking the entry into this collection unlinks
//   it from wherever its link had it, and an owner declared DMibOwnsLinked gains it as a part.
// DMibForwardsArgument: a parameter that the function gives back as it is, a forward, like a promise's await_transform its
//   awaitable: the result designates what the argument designates.
// DMibReleasesOwned: a member function of an owner that gives up what it owns without destroying it, like f_Detach: what the owner
//   owned no longer ends with it.
// DMibWaitsForCompletion: a member function of a result (a future, a bound actor call) that returns only after its object has
//   completed, like f_CallSync without a timeout: a closure given to a DMibRunsGivenFunctionBeforeCompletion parameter of the call
//   that made the result has run to completion when such a member is called on the result in the same full expression.
// DMibNotCoroutine: a function whose result has a promise (a TCFuture, a TCWrapped) but that is no coroutine, it only gives the result:
//   what it and its parameters are declared is credited, like DMibRunsGivenFunctionInPlace. Without it such a function is taken to be
//   a coroutine, which returns at its first suspension. Checked where it is defined: no co_await, co_yield or co_return in its body.
// DMibRunsGivenFunctionToCompletion: a parameter that the function calls and, when the call gives a future or is a coroutine, waits
//   for to finish before it returns, like a test framework running an asynchronous category: a coroutine closure given to it
//   does not outlive the call.
// DMibFreshStorage: a function whose result is newly obtained storage, like an allocation: it designates nothing of any
//   argument or of the object.
// DMibAdvancesWithin: a reference (or pointer) to pointer parameter that the function moves within what it points to, like a
//   parser's cursor: what the function leaves in it is a part of what it held when called.
// DMibReplacesHeldValue: a member function that ends or replaces a value the object holds by value, like an optional's f_Clear or a
//   variant's f_Set (not operator = or a destructor, known by their kind, nor a container's removing member: DMibRemovesEntries).
// DMibCastsAwayConst: a parameter, or on a const member function its object, from whose pointee or referent the function may take
//   const away. The callers are then judged at the call for what they give: a pointer or reference to what they hold as const is
//   reported there. Without it, const may be taken away only from what the function itself holds without const.
// DMibDropsAnnotation: a function whose result is what it is given without the annotation of what that names, like fg_Unannotated
//   (Malterlib_Core_General.h): the explicit way to bind a non-const reference or pointer to a declaration annotated DMibStaticStorage,
//   DMibActorEntriesOf, DMibActorEntryCleared or DMibSetInConstructor where the annotation isn't kept.
//
// The declarations of a container, by which DMibActorEntries collections of it are judged:
// DMibEntryContainer(Parameter): a container class template whose elements are of the template parameter Parameter. Its member
//   functions then say what they do to the entries, and its own code is judged at the calls of those functions, not in its bodies.
// DMibEntryIterator: an iterator class of such a container: what it designates is an entry of the container it was taken from.
// DMibRemovesEntries: a member function that may destroy or move entries (a removal, a clear, a reallocating insertion), or a
//   parameter given a collection that loses entries.
// DMibGivesEntry: a member function whose result refers to an entry (a lookup, an iterator).
// DMibGivesEntryKey: a member function whose result is the key of an entry.
// DMibGivesView: a member function whose result is a view of the entries.
// DMibAddsEntry: a member function that adds an entry and keeps every entry where it is.
// DMibKeepsEntries: a non-const member function that keeps every entry where it is (an iterator's step, a list's relinking sort).
//   On a reference parameter: the function does so with the container it is given, as a member function of it would (the range loop's begin and end).
// DMibOnlyCompared: a parameter of a lookup or a comparison that the function only compares: no address of what it is given gets out.
// DMibGivenEntryComparer: a parameter that is given what the function compares entries by. What such a class or closure is given to compare, it
//   doesn't keep; it may return a part of it, a key. Verified in its call operators.
// DMibLinkedBeside: a parameter that is given an entry of an intrusive collection, or its link, that the function links another entry beside:
//   nothing of any other entry gets into it, and no address of it is kept but by the links. Verified in the function's own body.
// DMibActorEntryKey(Member): a variable, parameter or data member that holds the key of an entry the code added to Member, a
//   DMibActorEntries(..., Owner) collection, so a removal by that key is the adding call's own.
//
// The declarations of a helper, on a parameter, or on a member function for its object:
// DMibEndsArgument: the function ends what the argument designates (a destructor call, a delete). Its body isn't judged for that;
//   each call is, as an end of what it is given.
// DMibMovesFromArgument: the function moves from what the argument designates. Judged at each call alike.
// DMibRawStorage: a member that is an array of bytes or a pointer to bytes, or a pointer parameter: the storage holds no object until one is
//   constructed in it, so making one there is a first construction. A function that returns a part of it hands that on.
// DMibConstructsInPlace: the function makes an object in the storage the argument designates, which replaces what was there.
//   Judged at each call alike.

#if defined(__clang__) && (defined(__clang_analyzer__) || defined(DMibTidyAnnotations))
#	define DMibActorEntries(...) [[clang::annotate("malterlib-actor-entries", #__VA_ARGS__)]]
#	define DMibActorEntriesOf(d_Member) [[clang::annotate("malterlib-actor-entries-of", #d_Member)]]
#	define DMibActorEntryCleared(d_Member) [[clang::annotate("malterlib-actor-entry-cleared", #d_Member)]]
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
#	define DMibKeepsArgumentIf(...) [[clang::annotate("malterlib-keeps-argument-if", bool(__VA_ARGS__))]]
#	define DMibKeepsArgumentItselfIf(...) [[clang::annotate("malterlib-keeps-argument-itself-if", bool(__VA_ARGS__))]]
#	define DMibKeepsCopyOfArgument [[clang::annotate("malterlib-keeps-copy-of-argument")]]
#	define DMibResultHoldsCopyOfArgument [[clang::annotate("malterlib-result-holds-copy-of-argument")]]
#	define DMibKeepsContentWithin [[clang::annotate("malterlib-keeps-content-within")]]
#	define DMibEndRunsContent [[clang::annotate("malterlib-end-runs-content")]]
#	define DMibTellsContentHeld [[clang::annotate("malterlib-tells-content-held")]]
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
#	define DMibNotGivenBack [[clang::annotate("malterlib-not-given-back")]]
#	define DMibRunsGivenFunctionInPlace [[clang::annotate("malterlib-runs-given-function-in-place")]]
#	define DMibRunsGivenFunctionBeforeCompletion [[clang::annotate("malterlib-runs-given-function-before-completion")]]
#	define DMibReturnsAsyncDestroy [[clang::annotate("malterlib-returns-async-destroy")]]
#	define DMibRunsAtScopeEnd [[clang::annotate("malterlib-runs-at-scope-end")]]
#	define DMibReadAtScopeEnd [[clang::annotate("malterlib-read-at-scope-end")]]
#	define DMibCastsAwayConst [[clang::annotate("malterlib-casts-away-const")]]
#	define DMibUncheckedAddress [[clang::annotate("malterlib-unchecked-address")]]
#	define DMibUnverified [[clang::annotate("malterlib-unverified")]]
#	define DMibOwnedPart [[clang::annotate("malterlib-owned-part")]]
#	define DMibSharedPart [[clang::annotate("malterlib-shared-part")]]
#	define DMibReplacesHeldValue [[clang::annotate("malterlib-replaces-held-value")]]
#	define DMibReturnsReachable() [[clang::annotate("malterlib-returns-reachable")]]
#	define DMibOwnsLinked [[clang::annotate("malterlib-owns-linked")]]
#	define DMibUnlinksEntry [[clang::annotate("malterlib-unlinks-entry")]]
#	define DMibForwardsArgument [[clang::annotate("malterlib-forwards-argument")]]
#	define DMibReleasesOwned [[clang::annotate("malterlib-releases-owned")]]
#	define DMibWaitsForCompletion [[clang::annotate("malterlib-waits-for-completion")]]
#	define DMibNotCoroutine [[clang::annotate("malterlib-not-coroutine")]]
#	define DMibRunsGivenFunctionToCompletion [[clang::annotate("malterlib-runs-given-function-to-completion")]]
#	define DMibFreshStorage [[clang::annotate("malterlib-fresh-storage")]]
#	define DMibAdvancesWithin [[clang::annotate("malterlib-advances-within")]]
#	define DMibDropsAnnotation [[clang::annotate("malterlib-drops-annotation")]]
#	define DMibEntryContainer(d_Parameter) [[clang::annotate("malterlib-entry-container", #d_Parameter)]]
#	define DMibEntryIterator [[clang::annotate("malterlib-entry-iterator")]]
#	define DMibEntryView [[clang::annotate("malterlib-entry-view")]]
#	define DMibRemovesEntries [[clang::annotate("malterlib-removes-entries")]]
#	define DMibGivesEntry [[clang::annotate("malterlib-gives-entry")]]
#	define DMibGivesEntryKey [[clang::annotate("malterlib-gives-entry-key")]]
#	define DMibGivesView [[clang::annotate("malterlib-gives-view")]]
#	define DMibAddsEntry [[clang::annotate("malterlib-adds-entry")]]
#	define DMibOnlyCompared [[clang::annotate("malterlib-only-compared")]]
#	define DMibLinkedBeside [[clang::annotate("malterlib-linked-beside")]]
#	define DMibGivenEntryComparer [[clang::annotate("malterlib-entry-comparer")]]
#	define DMibKeepsEntries [[clang::annotate("malterlib-keeps-entries")]]
#	define DMibKeepsEntriesIf(...) [[clang::annotate("malterlib-keeps-entries-if", bool(__VA_ARGS__))]]
#	define DMibActorEntryKey(d_Member) [[clang::annotate("malterlib-actor-entry-key", #d_Member)]]
#	define DMibEndsArgument [[clang::annotate("malterlib-ends-argument")]]
#	define DMibMovesFromArgument [[clang::annotate("malterlib-moves-from-argument")]]
#	define DMibConstructsInPlace [[clang::annotate("malterlib-constructs-in-place")]]
#	define DMibRawStorage [[clang::annotate("malterlib-raw-storage")]]
#else
#	define DMibActorEntries(...)
#	define DMibActorEntriesOf(d_Member)
#	define DMibActorEntryCleared(d_Member)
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
#	define DMibKeepsArgumentIf(...)
#	define DMibKeepsArgumentItselfIf(...)
#	define DMibKeepsCopyOfArgument
#	define DMibResultHoldsCopyOfArgument
#	define DMibKeepsContentWithin
#	define DMibEndRunsContent
#	define DMibTellsContentHeld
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
#	define DMibNotGivenBack
#	define DMibRunsGivenFunctionInPlace
#	define DMibRunsGivenFunctionBeforeCompletion
#	define DMibReturnsAsyncDestroy
#	define DMibRunsAtScopeEnd
#	define DMibReadAtScopeEnd
#	define DMibCastsAwayConst
#	define DMibUncheckedAddress
#	define DMibUnverified
#	define DMibOwnedPart
#	define DMibSharedPart
#	define DMibReplacesHeldValue
#	define DMibReturnsReachable()
#	define DMibOwnsLinked
#	define DMibUnlinksEntry
#	define DMibForwardsArgument
#	define DMibReleasesOwned
#	define DMibWaitsForCompletion
#	define DMibNotCoroutine
#	define DMibRunsGivenFunctionToCompletion
#	define DMibFreshStorage
#	define DMibAdvancesWithin
#	define DMibDropsAnnotation
#	define DMibEntryContainer(d_Parameter)
#	define DMibEntryIterator
#	define DMibEntryView
#	define DMibRemovesEntries
#	define DMibGivesEntry
#	define DMibGivesEntryKey
#	define DMibGivesView
#	define DMibAddsEntry
#	define DMibOnlyCompared
#	define DMibLinkedBeside
#	define DMibGivenEntryComparer
#	define DMibKeepsEntries
#	define DMibKeepsEntriesIf(...)
#	define DMibActorEntryKey(d_Member)
#	define DMibEndsArgument
#	define DMibMovesFromArgument
#	define DMibConstructsInPlace
#	define DMibRawStorage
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
