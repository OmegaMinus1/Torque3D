//-----------------------------------------------------------------------------
// Copyright (c) Torque3D contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//-----------------------------------------------------------------------------

#ifndef _PARALLELFOR_H_
#define _PARALLELFOR_H_

#include "platform/types.h"

/// A loop's passes on all the CPU's cores, for loops whose passes don't
/// depend on one another (each writes only its own outputs).
///
/// One pool, made the first time it's used: a worker per core but one, as
/// the calling thread works too. Passes are handed out in chunks from one
/// counter, so passes that cost more don't leave cores idle. One loop runs
/// at a time; a parallel loop started inside another one's passes, or from
/// another thread while one runs, runs its passes in order on its own
/// thread.
///
/// $pref::CPU::parallelThreads sets how many threads work on a loop: 0 (the
/// default) all of them, 1 none but the caller (every loop serial).
namespace ParallelFor
{
   typedef void (*Body)(void* context, S32 first, S32 last);

   /// Runs body(context, from, to) over [first, last] in chunks; minPerChunk
   /// keeps chunks from getting so small that handing them out costs more
   /// than the work.
   void run(S32 first, S32 last, Body body, void* context, S32 minPerChunk);

   /// How many threads take part in a loop now (1: serial).
   S32 threadCount();
}

/// parallelFor(first, last, [&](S32 from, S32 to) { for (S32 i = from; i <= to; i++) ... });
/// Passes from first to last, inclusive.
template <class F>
inline void parallelFor(S32 first, S32 last, F&& body, S32 minPerChunk = 16)
{
   if (last < first)
      return;
   ParallelFor::run(first, last, [](void* c, S32 a, S32 b) { (*static_cast<F*>(c))(a, b); }, &body, minPerChunk);
}

#endif // _PARALLELFOR_H_
