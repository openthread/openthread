/*
 *  Copyright (c) 2026, The OpenThread Authors.
 *  All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions are met:
 *  1. Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *  2. Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *  3. Neither the name of the copyright holder nor the
 *     names of its contributors may be used to endorse or promote products
 *     derived from this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 *  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 *  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 *  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 *  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 *  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 *  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 *  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 *  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 */

#include <openthread/config.h>

#include "test_platform.h"
#include "test_util.hpp"

#include "common/callback.hpp"
#include "common/error.hpp"

namespace ot {

struct CallbackContext
{
    CallbackContext(void)
        : mCallCount(0)
        , mArg1(0)
        , mArg2(0)
        , mFirstPtr(nullptr)
        , mSecondPtr(nullptr)
    {
    }

    uint32_t mCallCount;
    uint32_t mArg1;
    uint16_t mArg2;
    void    *mFirstPtr;
    void    *mSecondPtr;
};

class MoveOnlyValue
{
public:
    explicit MoveOnlyValue(uint32_t aValue)
        : mValue(aValue)
    {
    }

    MoveOnlyValue(const MoveOnlyValue &)            = delete;
    MoveOnlyValue &operator=(const MoveOnlyValue &) = delete;

    MoveOnlyValue(MoveOnlyValue &&aOther)
        : mValue(aOther.mValue)
    {
        aOther.mValue = 0;
    }

    MoveOnlyValue &operator=(MoveOnlyValue &&) = delete;

    uint32_t GetValue(void) const { return mValue; }

private:
    uint32_t mValue;
};

using FirstVoidHandler     = void (*)(void *aContext, uint32_t aArg1, uint16_t aArg2);
using LastVoidHandler      = void (*)(uint32_t aArg1, uint16_t aArg2, void *aContext);
using FirstRetHandler      = uint32_t (*)(void *aContext, uint32_t aArg1, uint16_t aArg2);
using LastRetHandler       = Error (*)(uint32_t aArg1, uint16_t aArg2, void *aContext);
using FirstMoveOnlyHandler = MoveOnlyValue (*)(void *aContext, MoveOnlyValue &&aArg);
using LastMoveOnlyHandler  = MoveOnlyValue (*)(MoveOnlyValue &&aArg, void *aContext);
using FirstRefHandler      = uint32_t &(*)(void *aContext, uint32_t &aRef);
using LastRefHandler       = uint32_t &(*)(uint32_t &aRef, void *aContext);
using ZeroArgVoidHandler   = void (*)(void *aContext);
using ZeroArgRetHandler    = uint32_t (*)(void *aContext);
using TwoVoidPtrHandler    = void (*)(void *aFirst, void *aSecond);
using TwoVoidPtrRetHandler = void *(*)(void *aFirst, void *aSecond);

template <typename HandlerType> struct ResettableContext
{
    ResettableContext(Callback<HandlerType> &aCallback, CallbackContext *aNextContext)
        : mCallback(&aCallback)
        , mNextContext(aNextContext)
        , mCallCount(0)
        , mArg1(0)
        , mArg2(0)
        , mWasClearedBeforeCall(false)
    {
    }

    Callback<HandlerType> *mCallback;
    CallbackContext       *mNextContext;
    uint32_t               mCallCount;
    uint32_t               mArg1;
    uint16_t               mArg2;
    bool                   mWasClearedBeforeCall;
};

static void HandleFirstVoid(void *aContext, uint32_t aArg1, uint16_t aArg2)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;
    context->mArg1 = aArg1;
    context->mArg2 = aArg2;
}

static void HandleFirstVoidAlt(void *aContext, uint32_t aArg1, uint16_t aArg2)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount += 10;
    context->mArg1 = aArg1 + 1;
    context->mArg2 = static_cast<uint16_t>(aArg2 + 1);
}

static void HandleLastVoid(uint32_t aArg1, uint16_t aArg2, void *aContext)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;
    context->mArg1 = aArg1;
    context->mArg2 = aArg2;
}

static void HandleLastVoidAlt(uint32_t aArg1, uint16_t aArg2, void *aContext)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount += 10;
    context->mArg1 = aArg1 + 1;
    context->mArg2 = static_cast<uint16_t>(aArg2 + 1);
}

static void HandleFirstResetting(void *aContext, uint32_t aArg1, uint16_t aArg2)
{
    ResettableContext<FirstVoidHandler> *context = static_cast<ResettableContext<FirstVoidHandler> *>(aContext);

    context->mCallCount++;
    context->mArg1                 = aArg1;
    context->mArg2                 = aArg2;
    context->mWasClearedBeforeCall = !context->mCallback->IsSet();

    if (context->mNextContext != nullptr)
    {
        context->mCallback->Set(HandleFirstVoid, context->mNextContext);
    }
}

static void HandleLastResetting(uint32_t aArg1, uint16_t aArg2, void *aContext)
{
    ResettableContext<LastVoidHandler> *context = static_cast<ResettableContext<LastVoidHandler> *>(aContext);

    context->mCallCount++;
    context->mArg1                 = aArg1;
    context->mArg2                 = aArg2;
    context->mWasClearedBeforeCall = !context->mCallback->IsSet();

    if (context->mNextContext != nullptr)
    {
        context->mCallback->Set(HandleLastVoid, context->mNextContext);
    }
}

static uint32_t HandleFirstRet(void *aContext, uint32_t aArg1, uint16_t aArg2)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;
    context->mArg1 = aArg1;
    context->mArg2 = aArg2;

    return aArg1 + aArg2;
}

static Error HandleLastRet(uint32_t aArg1, uint16_t aArg2, void *aContext)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;
    context->mArg1 = aArg1;
    context->mArg2 = aArg2;

    return (aArg1 == aArg2) ? kErrorNone : kErrorInvalidArgs;
}

static MoveOnlyValue HandleFirstMoveOnly(void *aContext, MoveOnlyValue &&aArg)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);
    MoveOnlyValue    local(static_cast<MoveOnlyValue &&>(aArg));

    context->mCallCount++;
    context->mArg1 = local.GetValue();

    return MoveOnlyValue(local.GetValue() * 2);
}

static MoveOnlyValue HandleLastMoveOnly(MoveOnlyValue &&aArg, void *aContext)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);
    MoveOnlyValue    local(static_cast<MoveOnlyValue &&>(aArg));

    context->mCallCount++;
    context->mArg1 = local.GetValue();

    return MoveOnlyValue(local.GetValue() * 3);
}

static uint32_t &HandleFirstRef(void *aContext, uint32_t &aRef)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;
    aRef += 5;

    return aRef;
}

static uint32_t &HandleLastRef(uint32_t &aRef, void *aContext)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;
    aRef += 7;

    return aRef;
}

static void HandleZeroArgVoid(void *aContext)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;
}

static uint32_t HandleZeroArgRet(void *aContext)
{
    CallbackContext *context = static_cast<CallbackContext *>(aContext);

    context->mCallCount++;

    return context->mCallCount * 11;
}

static void HandleTwoVoidPtrFirstAsContext(void *aFirst, void *aSecond)
{
    CallbackContext *context = static_cast<CallbackContext *>(aFirst);

    context->mCallCount++;
    context->mFirstPtr  = aFirst;
    context->mSecondPtr = aSecond;
}

static void HandleTwoVoidPtrLastAsContext(void *aFirst, void *aSecond)
{
    CallbackContext *context = static_cast<CallbackContext *>(aSecond);

    context->mCallCount++;
    context->mFirstPtr  = aFirst;
    context->mSecondPtr = aSecond;
}

static void *HandleTwoVoidPtrRetFirst(void *aFirst, void *aSecond)
{
    CallbackContext *context = static_cast<CallbackContext *>(aFirst);

    context->mCallCount++;
    context->mFirstPtr  = aFirst;
    context->mSecondPtr = aSecond;

    return aSecond;
}

static void *HandleTwoVoidPtrRetLast(void *aFirst, void *aSecond)
{
    CallbackContext *context = static_cast<CallbackContext *>(aSecond);

    context->mCallCount++;
    context->mFirstPtr  = aFirst;
    context->mSecondPtr = aSecond;

    return aFirst;
}

void TestCallbackTraits(void)
{
    static_assert(Callback<FirstVoidHandler>::kContextPosition == kContextAsFirstArg,
                  "FirstVoidHandler context position should be kContextAsFirstArg");
    static_assert(Callback<LastVoidHandler>::kContextPosition == kContextAsLastArg,
                  "LastVoidHandler context position should be kContextAsLastArg");
    static_assert(Callback<FirstRetHandler>::kContextPosition == kContextAsFirstArg,
                  "FirstRetHandler context position should be kContextAsFirstArg");
    static_assert(Callback<LastRetHandler>::kContextPosition == kContextAsLastArg,
                  "LastRetHandler context position should be kContextAsLastArg");
    static_assert(Callback<ZeroArgVoidHandler>::kContextPosition == kContextAsFirstArg,
                  "ZeroArgVoidHandler context position should be kContextAsFirstArg");
    static_assert(Callback<ZeroArgVoidHandler, kContextAsLastArg>::kContextPosition == kContextAsLastArg,
                  "Explicit kContextAsLastArg should be preserved");
    static_assert(Callback<TwoVoidPtrHandler>::kContextPosition == kContextAsFirstArg,
                  "TwoVoidPtrHandler default position should be kContextAsFirstArg");
    static_assert(Callback<TwoVoidPtrHandler, kContextAsFirstArg>::kContextPosition == kContextAsFirstArg,
                  "Explicit kContextAsFirstArg should be preserved");
    static_assert(Callback<TwoVoidPtrHandler, kContextAsLastArg>::kContextPosition == kContextAsLastArg,
                  "Explicit kContextAsLastArg should be preserved");

    static_assert(TypeTraits::IsSame<Callback<FirstVoidHandler>::ReturnType, void>::kValue,
                  "FirstVoidHandler ReturnType should be void");
    static_assert(TypeTraits::IsSame<Callback<LastVoidHandler>::ReturnType, void>::kValue,
                  "LastVoidHandler ReturnType should be void");
    static_assert(TypeTraits::IsSame<Callback<FirstRetHandler>::ReturnType, uint32_t>::kValue,
                  "FirstRetHandler ReturnType should be uint32_t");
    static_assert(TypeTraits::IsSame<Callback<LastRetHandler>::ReturnType, Error>::kValue,
                  "LastRetHandler ReturnType should be Error");
    static_assert(TypeTraits::IsSame<Callback<FirstMoveOnlyHandler>::ReturnType, MoveOnlyValue>::kValue,
                  "FirstMoveOnlyHandler ReturnType should be MoveOnlyValue");
    static_assert(TypeTraits::IsSame<Callback<LastMoveOnlyHandler>::ReturnType, MoveOnlyValue>::kValue,
                  "LastMoveOnlyHandler ReturnType should be MoveOnlyValue");

    printf("TestCallbackTraits() passed\n");
}

void TestCallbackOperations(void)
{
    Callback<FirstVoidHandler> cb1;
    Callback<FirstVoidHandler> cb2;
    CallbackContext            ctx1;
    CallbackContext            ctx2;

    VerifyOrQuit(!cb1.IsSet());
    VerifyOrQuit(cb1.GetHandler() == nullptr);
    VerifyOrQuit(cb1.GetContext() == nullptr);
    VerifyOrQuit(cb1.Matches(nullptr, nullptr));
    VerifyOrQuit(!cb1.Matches(HandleFirstVoid, &ctx1));
    VerifyOrQuit(cb1 == cb2);

    cb1.Set(HandleFirstVoid, &ctx1);
    VerifyOrQuit(cb1.IsSet());
    VerifyOrQuit(cb1.GetHandler() == HandleFirstVoid);
    VerifyOrQuit(cb1.GetContext() == &ctx1);
    VerifyOrQuit(cb1.Matches(HandleFirstVoid, &ctx1));
    VerifyOrQuit(!cb1.Matches(HandleFirstVoid, &ctx2));
    VerifyOrQuit(!cb1.Matches(HandleFirstVoidAlt, &ctx1));
    VerifyOrQuit(!(cb1 == cb2));

    cb2.Set(HandleFirstVoid, &ctx1);
    VerifyOrQuit(cb1 == cb2);

    cb2.Set(HandleFirstVoid, &ctx2);
    VerifyOrQuit(!(cb1 == cb2));

    cb2.Set(HandleFirstVoidAlt, &ctx1);
    VerifyOrQuit(!(cb1 == cb2));

    cb1.Clear();
    VerifyOrQuit(!cb1.IsSet());
    VerifyOrQuit(cb1.GetHandler() == nullptr);
    VerifyOrQuit(cb1.GetContext() == &ctx1);
    VerifyOrQuit(cb1.Matches(nullptr, &ctx1));

    cb1.Set(nullptr, nullptr);
    VerifyOrQuit(!cb1.IsSet());
    VerifyOrQuit(cb1.GetHandler() == nullptr);
    VerifyOrQuit(cb1.GetContext() == nullptr);

    printf("TestCallbackOperations() passed\n");
}

void TestCallbackVoidHandlers(void)
{
    Callback<FirstVoidHandler>          firstCb;
    const Callback<FirstVoidHandler>   &constFirstCb = firstCb;
    Callback<LastVoidHandler>           lastCb;
    const Callback<LastVoidHandler>    &constLastCb = lastCb;
    CallbackContext                     firstCtx;
    CallbackContext                     lastCtx;
    CallbackContext                     nextFirstCtx;
    CallbackContext                     nextLastCtx;
    ResettableContext<FirstVoidHandler> resetFirstCtx(firstCb, &nextFirstCtx);
    ResettableContext<LastVoidHandler>  resetLastCtx(lastCb, &nextLastCtx);

    firstCb.InvokeIfSet(10, 20);
    firstCb.InvokeAndClearIfSet(10, 20);
    lastCb.InvokeIfSet(30, 40);
    lastCb.InvokeAndClearIfSet(30, 40);
    VerifyOrQuit(!firstCb.IsSet());
    VerifyOrQuit(!lastCb.IsSet());

    firstCb.Set(HandleFirstVoid, &firstCtx);
    constFirstCb.Invoke(100, 7);
    VerifyOrQuit(firstCtx.mCallCount == 1);
    VerifyOrQuit(firstCtx.mArg1 == 100);
    VerifyOrQuit(firstCtx.mArg2 == 7);

    constFirstCb.InvokeIfSet(200, 9);
    VerifyOrQuit(firstCtx.mCallCount == 2);
    VerifyOrQuit(firstCtx.mArg1 == 200);
    VerifyOrQuit(firstCtx.mArg2 == 9);
    VerifyOrQuit(firstCb.IsSet());

    firstCb.Set(HandleFirstResetting, &resetFirstCtx);
    firstCb.InvokeAndClearIfSet(300, 11);
    VerifyOrQuit(resetFirstCtx.mCallCount == 1);
    VerifyOrQuit(resetFirstCtx.mArg1 == 300);
    VerifyOrQuit(resetFirstCtx.mArg2 == 11);
    VerifyOrQuit(resetFirstCtx.mWasClearedBeforeCall);
    VerifyOrQuit(firstCb.Matches(HandleFirstVoid, &nextFirstCtx));

    firstCb.InvokeAndClearIfSet(400, 13);
    VerifyOrQuit(nextFirstCtx.mCallCount == 1);
    VerifyOrQuit(nextFirstCtx.mArg1 == 400);
    VerifyOrQuit(nextFirstCtx.mArg2 == 13);
    VerifyOrQuit(!firstCb.IsSet());

    lastCb.Set(HandleLastVoid, &lastCtx);
    constLastCb.Invoke(500, 15);
    VerifyOrQuit(lastCtx.mCallCount == 1);
    VerifyOrQuit(lastCtx.mArg1 == 500);
    VerifyOrQuit(lastCtx.mArg2 == 15);

    constLastCb.InvokeIfSet(600, 17);
    VerifyOrQuit(lastCtx.mCallCount == 2);
    VerifyOrQuit(lastCtx.mArg1 == 600);
    VerifyOrQuit(lastCtx.mArg2 == 17);
    VerifyOrQuit(lastCb.IsSet());

    lastCb.Set(HandleLastResetting, &resetLastCtx);
    lastCb.InvokeAndClearIfSet(700, 19);
    VerifyOrQuit(resetLastCtx.mCallCount == 1);
    VerifyOrQuit(resetLastCtx.mArg1 == 700);
    VerifyOrQuit(resetLastCtx.mArg2 == 19);
    VerifyOrQuit(resetLastCtx.mWasClearedBeforeCall);
    VerifyOrQuit(lastCb.Matches(HandleLastVoid, &nextLastCtx));

    lastCb.InvokeAndClearIfSet(800, 21);
    VerifyOrQuit(nextLastCtx.mCallCount == 1);
    VerifyOrQuit(nextLastCtx.mArg1 == 800);
    VerifyOrQuit(nextLastCtx.mArg2 == 21);
    VerifyOrQuit(!lastCb.IsSet());

    lastCb.Set(HandleLastVoidAlt, &lastCtx);
    lastCb.Invoke(10, 2);
    VerifyOrQuit(lastCtx.mCallCount == 12);
    VerifyOrQuit(lastCtx.mArg1 == 11);
    VerifyOrQuit(lastCtx.mArg2 == 3);

    printf("TestCallbackVoidHandlers() passed\n");
}

void TestCallbackReturnValuesAndForwarding(void)
{
    Callback<FirstRetHandler>      firstRetCb;
    Callback<LastRetHandler>       lastRetCb;
    Callback<FirstMoveOnlyHandler> firstMoveCb;
    Callback<LastMoveOnlyHandler>  lastMoveCb;
    Callback<FirstRefHandler>      firstRefCb;
    Callback<LastRefHandler>       lastRefCb;
    CallbackContext                ctx;
    uint32_t                       value = 10;

    firstRetCb.Set(HandleFirstRet, &ctx);
    VerifyOrQuit(firstRetCb.Invoke(1000, 234) == 1234);
    VerifyOrQuit(ctx.mCallCount == 1);
    VerifyOrQuit(ctx.mArg1 == 1000);
    VerifyOrQuit(ctx.mArg2 == 234);

    ctx = CallbackContext();
    lastRetCb.Set(HandleLastRet, &ctx);
    VerifyOrQuit(lastRetCb.Invoke(42, 42) == kErrorNone);
    VerifyOrQuit(lastRetCb.Invoke(42, 43) == kErrorInvalidArgs);
    VerifyOrQuit(ctx.mCallCount == 2);
    VerifyOrQuit(ctx.mArg1 == 42);
    VerifyOrQuit(ctx.mArg2 == 43);

    ctx = CallbackContext();
    firstMoveCb.Set(HandleFirstMoveOnly, &ctx);
    {
        MoveOnlyValue input(21);
        MoveOnlyValue result = firstMoveCb.Invoke(static_cast<MoveOnlyValue &&>(input));

        VerifyOrQuit(input.GetValue() == 0);
        VerifyOrQuit(result.GetValue() == 42);
        VerifyOrQuit(ctx.mCallCount == 1);
        VerifyOrQuit(ctx.mArg1 == 21);
    }

    ctx = CallbackContext();
    lastMoveCb.Set(HandleLastMoveOnly, &ctx);
    {
        MoveOnlyValue input(15);
        MoveOnlyValue result = lastMoveCb.Invoke(static_cast<MoveOnlyValue &&>(input));

        VerifyOrQuit(input.GetValue() == 0);
        VerifyOrQuit(result.GetValue() == 45);
        VerifyOrQuit(ctx.mCallCount == 1);
        VerifyOrQuit(ctx.mArg1 == 15);
    }

    ctx = CallbackContext();
    firstRefCb.Set(HandleFirstRef, &ctx);
    {
        uint32_t &returned = firstRefCb.Invoke(value);

        VerifyOrQuit(&returned == &value);
        VerifyOrQuit(value == 15);
        VerifyOrQuit(ctx.mCallCount == 1);
    }

    ctx = CallbackContext();
    lastRefCb.Set(HandleLastRef, &ctx);
    {
        uint32_t &returned = lastRefCb.Invoke(value);

        VerifyOrQuit(&returned == &value);
        VerifyOrQuit(value == 22);
        VerifyOrQuit(ctx.mCallCount == 1);
    }

    printf("TestCallbackReturnValuesAndForwarding() passed\n");
}

void TestCallbackZeroArgHandlers(void)
{
    Callback<ZeroArgVoidHandler>                    firstVoidCb;
    Callback<ZeroArgVoidHandler, kContextAsLastArg> lastVoidCb;
    Callback<ZeroArgRetHandler>                     firstRetCb;
    Callback<ZeroArgRetHandler, kContextAsLastArg>  lastRetCb;
    CallbackContext                                 ctx;

    firstVoidCb.InvokeIfSet();
    firstVoidCb.InvokeAndClearIfSet();
    VerifyOrQuit(ctx.mCallCount == 0);

    firstVoidCb.Set(HandleZeroArgVoid, &ctx);
    firstVoidCb.Invoke();
    firstVoidCb.InvokeIfSet();
    firstVoidCb.InvokeAndClearIfSet();
    VerifyOrQuit(ctx.mCallCount == 3);
    VerifyOrQuit(!firstVoidCb.IsSet());

    lastVoidCb.Set(HandleZeroArgVoid, &ctx);
    lastVoidCb.Invoke();
    lastVoidCb.InvokeIfSet();
    lastVoidCb.InvokeAndClearIfSet();
    VerifyOrQuit(ctx.mCallCount == 6);
    VerifyOrQuit(!lastVoidCb.IsSet());

    ctx = CallbackContext();
    firstRetCb.Set(HandleZeroArgRet, &ctx);
    VerifyOrQuit(firstRetCb.Invoke() == 11);

    lastRetCb.Set(HandleZeroArgRet, &ctx);
    VerifyOrQuit(lastRetCb.Invoke() == 22);
    VerifyOrQuit(ctx.mCallCount == 2);

    printf("TestCallbackZeroArgHandlers() passed\n");
}

void TestCallbackExplicitContextPosition(void)
{
    Callback<TwoVoidPtrHandler>                        defaultCb;
    Callback<TwoVoidPtrHandler, kContextAsFirstArg>    explicitFirstCb;
    Callback<TwoVoidPtrHandler, kContextAsLastArg>     explicitLastCb;
    Callback<TwoVoidPtrRetHandler, kContextAsFirstArg> retFirstCb;
    Callback<TwoVoidPtrRetHandler, kContextAsLastArg>  retLastCb;
    CallbackContext                                    ctx;
    uint32_t                                           payload = 0x12345678;

    defaultCb.Set(HandleTwoVoidPtrFirstAsContext, &ctx);
    defaultCb.Invoke(&payload);
    VerifyOrQuit(ctx.mCallCount == 1);
    VerifyOrQuit(ctx.mFirstPtr == &ctx);
    VerifyOrQuit(ctx.mSecondPtr == &payload);

    ctx = CallbackContext();
    explicitFirstCb.Set(HandleTwoVoidPtrFirstAsContext, &ctx);
    explicitFirstCb.InvokeIfSet(&payload);
    VerifyOrQuit(ctx.mCallCount == 1);
    VerifyOrQuit(ctx.mFirstPtr == &ctx);
    VerifyOrQuit(ctx.mSecondPtr == &payload);

    ctx = CallbackContext();
    explicitLastCb.Set(HandleTwoVoidPtrLastAsContext, &ctx);
    explicitLastCb.Invoke(&payload);
    VerifyOrQuit(ctx.mCallCount == 1);
    VerifyOrQuit(ctx.mFirstPtr == &payload);
    VerifyOrQuit(ctx.mSecondPtr == &ctx);

    explicitLastCb.InvokeAndClearIfSet(&payload);
    VerifyOrQuit(ctx.mCallCount == 2);
    VerifyOrQuit(ctx.mFirstPtr == &payload);
    VerifyOrQuit(ctx.mSecondPtr == &ctx);
    VerifyOrQuit(!explicitLastCb.IsSet());

    ctx = CallbackContext();
    retFirstCb.Set(HandleTwoVoidPtrRetFirst, &ctx);
    VerifyOrQuit(retFirstCb.Invoke(&payload) == &payload);
    VerifyOrQuit(ctx.mCallCount == 1);
    VerifyOrQuit(ctx.mFirstPtr == &ctx);
    VerifyOrQuit(ctx.mSecondPtr == &payload);

    ctx = CallbackContext();
    retLastCb.Set(HandleTwoVoidPtrRetLast, &ctx);
    VerifyOrQuit(retLastCb.Invoke(&payload) == &payload);
    VerifyOrQuit(ctx.mCallCount == 1);
    VerifyOrQuit(ctx.mFirstPtr == &payload);
    VerifyOrQuit(ctx.mSecondPtr == &ctx);

    printf("TestCallbackExplicitContextPosition() passed\n");
}

} // namespace ot

int main(void)
{
    ot::TestCallbackTraits();
    ot::TestCallbackOperations();
    ot::TestCallbackVoidHandlers();
    ot::TestCallbackReturnValuesAndForwarding();
    ot::TestCallbackZeroArgHandlers();
    ot::TestCallbackExplicitContextPosition();

    printf("All tests passed\n");
    return 0;
}
