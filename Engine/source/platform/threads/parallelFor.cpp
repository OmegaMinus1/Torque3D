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

#include "platform/platform.h"
#include "platform/threads/parallelFor.h"
#include "console/console.h"
#include "console/consoleTypes.h"
#include "core/module.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
   S32 sThreadPref = 0;

   /// The calling thread works too; workers sleep between loops. (Spinning
   /// before sleeping was tried for short loops: on 6 cores it slowed the
   /// main thread more than it saved.)
   struct Pool
   {
      std::vector<std::thread> workers;
      std::mutex m;
      std::condition_variable startCv, doneCv;
      std::atomic<U64> generation{ 0 };
      std::atomic<S32> busy{ 0 };
      bool quit = false;
      ParallelFor::Body fn = nullptr;
      void* ctx = nullptr;
      std::atomic<int64_t> next{ 0 };
      int64_t last = 0, chunk = 1;
      S32 limit = 0;
      std::atomic<bool> running{ false };

      Pool()
      {
         const unsigned n = std::max(1u, std::thread::hardware_concurrency());
         for (unsigned i = 1; i < n; ++i)
            workers.emplace_back([this, i] { loop(S32(i)); });
      }
      ~Pool()
      {
         {
            std::lock_guard<std::mutex> l(m);
            quit = true;
            generation.fetch_add(1);
         }
         startCv.notify_all();
         for (std::thread& t : workers)
            t.join();
      }
      static bool& inPass()
      {
         static thread_local bool b = false;
         return b;
      }
      void work()
      {
         for (;;)
         {
            const int64_t a = next.fetch_add(chunk);
            if (a > last)
               return;
            fn(ctx, S32(a), S32(std::min(last, a + chunk - 1)));
         }
      }
      void loop(S32 me)
      {
         U64 seen = 0;
         inPass() = true;
         for (;;)
         {
            S32 lim;
            {
               std::unique_lock<std::mutex> l(m);
               startCv.wait(l, [&] { return generation.load() != seen; });
               if (quit)
                  return;
               seen = generation.load();
               lim = limit;
            }
            // Only the workers a loop asked for take part, and only they are
            // waited for.
            if (me < lim)
            {
               work();
               if (busy.fetch_sub(1) == 1)
               {
                  std::lock_guard<std::mutex> l(m);
                  doneCv.notify_one();
               }
            }
         }
      }
      S32 threads() const
      {
         const S32 all = S32(workers.size()) + 1;
         return sThreadPref > 0 ? std::min(sThreadPref, all) : all;
      }
      void run(S32 first, S32 lastPass, ParallelFor::Body f, void* c, S32 minPerChunk)
      {
         const int64_t count = int64_t(lastPass) - first + 1;
         const S32 n = S32(std::min<int64_t>(threads(), std::max<int64_t>(1, count / std::max(minPerChunk, 1))));
         bool expected = false;
         // Serial: one thread wanted or worth it, a loop inside a loop's
         // passes, or another thread's loop running.
         if (n <= 1 || inPass() || !running.compare_exchange_strong(expected, true))
         {
            f(c, first, lastPass);
            return;
         }
         inPass() = true;
         {
            std::lock_guard<std::mutex> l(m);
            fn = f;
            ctx = c;
            last = lastPass;
            limit = n;
            // 32 chunks a thread, so passes of uneven cost even out.
            chunk = std::max<int64_t>(std::max(minPerChunk, 1), count / (int64_t(n) * 32));
            next.store(first);
            busy.store(n - 1);
            generation.fetch_add(1, std::memory_order_release);
         }
         startCv.notify_all();
         work();
         if (busy.load() != 0)
         {
            std::unique_lock<std::mutex> l(m);
            doneCv.wait(l, [&] { return busy.load() == 0; });
         }
         inPass() = false;
         running.store(false);
      }
   };

   Pool& pool()
   {
      static Pool p;
      return p;
   }
}

void ParallelFor::run(S32 first, S32 last, Body body, void* context, S32 minPerChunk)
{
   if (sThreadPref == 1)
   {
      body(context, first, last);
      return;
   }
   pool().run(first, last, body, context, minPerChunk);
}

S32 ParallelFor::threadCount()
{
   return sThreadPref == 1 ? 1 : pool().threads();
}

AFTER_MODULE_INIT(Sim)
{
   Con::addVariable("$pref::CPU::parallelThreads", TypeS32, &sThreadPref,
                    "How many threads work on a parallel loop (parallelFor): 0 all, 1 the calling thread only.\n"
                    "@ingroup Platform");
}
