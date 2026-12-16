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

// A crash on Windows leaves crash.txt (the exception and a stack trace,
// symbolized from the PDB beside the executable when there is one) and
// crash.dmp (a minidump) in the working directory, with no dialog, so
// unattended test runs report where they died. The older TORQUE_MINIDUMP
// path (minidump/winMiniDump.cpp) asks the user for a description first.

#include "platform/tmm_off.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <exception>
#pragma pack(push, 8)
#include <DbgHelp.h>
#pragma pack(pop)
#include "platform/tmm_on.h"

#pragma comment(lib, "dbghelp.lib")

namespace
{
   // The C runtime's own fatal paths (a pure virtual call, an invalid
   // parameter, abort(), an uncaught C++ exception) end in __fastfail, which
   // no exception filter sees. Their handlers raise one of these instead, so
   // the report has the stack where it happened.
   enum : DWORD
   {
      CrashPureCall = 0xE0544301,
      CrashInvalidParameter = 0xE0544302,
      CrashAbort = 0xE0544303,
      CrashTerminate = 0xE0544304,
   };

   const char* crashKind(DWORD code)
   {
      switch (code)
      {
      case CrashPureCall: return " (pure virtual function call)";
      case CrashInvalidParameter: return " (invalid parameter to a C runtime function)";
      case CrashAbort: return " (abort)";
      case CrashTerminate: return " (std::terminate: an uncaught C++ exception)";
      case EXCEPTION_ACCESS_VIOLATION: return " (access violation)";
      case EXCEPTION_STACK_OVERFLOW: return " (stack overflow)";
      default: return "";
      }
   }

   void raiseCrash(DWORD code) { RaiseException(code, EXCEPTION_NONCONTINUABLE, 0, NULL); }
   void __cdecl onPureCall() { raiseCrash(CrashPureCall); }
   void __cdecl onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) { raiseCrash(CrashInvalidParameter); }
   void __cdecl onAbort(int) { raiseCrash(CrashAbort); }
   void onTerminate() { raiseCrash(CrashTerminate); }

   LONG WINAPI torqueCrashFilter(EXCEPTION_POINTERS* info)
   {
      // Only the first crash: a fault inside this handler must not recurse.
      static volatile LONG sEntered = 0;
      if (InterlockedExchange(&sEntered, 1))
         return EXCEPTION_CONTINUE_SEARCH;

      const HANDLE process = GetCurrentProcess();
      FILE* out = fopen("crash.txt", "w");
      if (out)
      {
         const EXCEPTION_RECORD* rec = info->ExceptionRecord;
         fprintf(out, "Torque3D crashed: exception 0x%08lX%s at %p", rec->ExceptionCode, crashKind(rec->ExceptionCode), rec->ExceptionAddress);
         if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2)
            fprintf(out, " (%s address %p)", rec->ExceptionInformation[0] == 1 ? "writing" : rec->ExceptionInformation[0] == 8 ? "executing" : "reading",
                    (void*)rec->ExceptionInformation[1]);
         fprintf(out, ", thread %lu\n\n", GetCurrentThreadId());

         SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
         SymInitialize(process, NULL, TRUE);

         CONTEXT context = *info->ContextRecord;
         STACKFRAME64 frame = {};
         frame.AddrPC.Offset = context.Rip;
         frame.AddrPC.Mode = AddrModeFlat;
         frame.AddrFrame.Offset = context.Rbp;
         frame.AddrFrame.Mode = AddrModeFlat;
         frame.AddrStack.Offset = context.Rsp;
         frame.AddrStack.Mode = AddrModeFlat;

         char symBuffer[sizeof(SYMBOL_INFO) + 512];
         for (int depth = 0; depth < 64; depth++)
         {
            if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context, NULL,
                             SymFunctionTableAccess64, SymGetModuleBase64, NULL) || !frame.AddrPC.Offset)
               break;

            const DWORD64 pc = frame.AddrPC.Offset;
            char module[MAX_PATH] = "?";
            const DWORD64 base = SymGetModuleBase64(process, pc);
            if (base)
            {
               GetModuleFileNameA((HMODULE)base, module, MAX_PATH);
               const char* slash = strrchr(module, '\\');
               if (slash)
                  memmove(module, slash + 1, strlen(slash));
            }

            SYMBOL_INFO* sym = (SYMBOL_INFO*)symBuffer;
            memset(sym, 0, sizeof(SYMBOL_INFO));
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 511;
            DWORD64 symOffset = 0;
            const bool haveSym = SymFromAddr(process, pc, &symOffset, sym) != FALSE;

            IMAGEHLP_LINE64 line = {};
            line.SizeOfStruct = sizeof(line);
            DWORD lineOffset = 0;
            const bool haveLine = SymGetLineFromAddr64(process, pc, &lineOffset, &line) != FALSE;

            fprintf(out, "#%-2d %s!%s+0x%llx", depth, module, haveSym ? sym->Name : "?", (unsigned long long)(haveSym ? symOffset : pc - base));
            if (haveLine)
               fprintf(out, "  %s:%lu", line.FileName, line.LineNumber);
            fprintf(out, "\n");
         }
         fclose(out);
      }

      const HANDLE dump = CreateFileA("crash.dmp", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      if (dump != INVALID_HANDLE_VALUE)
      {
         MINIDUMP_EXCEPTION_INFORMATION dumpInfo;
         dumpInfo.ThreadId = GetCurrentThreadId();
         dumpInfo.ExceptionPointers = info;
         dumpInfo.ClientPointers = FALSE;
         MiniDumpWriteDump(process, GetCurrentProcessId(), dump,
                           (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
                           &dumpInfo, NULL, NULL);
         CloseHandle(dump);
      }

      return EXCEPTION_CONTINUE_SEARCH;
   }

   struct CrashLogInstaller
   {
      CrashLogInstaller()
      {
         SetUnhandledExceptionFilter(torqueCrashFilter);
         _set_purecall_handler(onPureCall);
         _set_invalid_parameter_handler(onInvalidParameter);
         signal(SIGABRT, onAbort);
         std::set_terminate(onTerminate);
      }
   };
   CrashLogInstaller sCrashLogInstaller;
}
