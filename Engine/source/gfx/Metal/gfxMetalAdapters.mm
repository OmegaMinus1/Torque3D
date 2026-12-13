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

// Adapter enumeration: the only part of the Metal skeleton that calls Metal,
// in Objective-C++ (built on Apple platforms only), so the rest of the
// backend has no Apple headers until it needs them.

#include "platform/platform.h"
#include "gfx/Metal/gfxMetalDevice.h"
#include "console/console.h"

#include "platform/tmm_off.h"
#import <Metal/Metal.h>
#include <SDL.h>
#include "platform/tmm_on.h"

void GFXMetalDevice::enumerateAdapters(Vector<GFXAdapter*>& adapterList)
{
#ifdef TORQUE_TESTS_ENABLED
   return;
#endif

   @autoreleasepool
   {
      // Every GPU on a Mac (one on Apple silicon); the system default
      // elsewhere. Both calls return a retained object.
#if TARGET_OS_OSX
      NSArray<id<MTLDevice>>* devices = MTLCopyAllDevices();
#else
      id<MTLDevice> systemDevice = MTLCreateSystemDefaultDevice();
      NSArray<id<MTLDevice>>* devices = systemDevice ? [[NSArray alloc] initWithObjects:systemDevice, nil] : nil;
#if !__has_feature(objc_arc)
      [systemDevice release];
#endif
#endif

      for (NSUInteger i = 0; i < devices.count; i++)
      {
         id<MTLDevice> device = devices[i];

         // Metal 3 is the floor: Apple silicon, and the last AMD and Intel
         // Macs. Ray tracing is checked by the device, not here.
         if (![device supportsFamily:MTLGPUFamilyMetal3])
            continue;

         GFXAdapter* toAdd = new GFXAdapter;
         toAdd->mType = Metal;
         toAdd->mIndex = (U32)i;
         toAdd->mCreateDeviceInstanceDelegate = mCreateDeviceInstance;
         toAdd->mShaderModel = 6.0f;
         dSprintf(toAdd->mName, sizeof(toAdd->mName), "%s (Metal)", device.name.UTF8String);

         // Full-screen modes of the main display, from SDL as on Vulkan.
         if (SDL_WasInit(SDL_INIT_VIDEO))
         {
            const int count = SDL_GetNumDisplayModes(0);
            for (int m = 0; m < count; m++)
            {
               SDL_DisplayMode mode;
               if (SDL_GetDisplayMode(0, m, &mode) != 0)
                  continue;
               GFXVideoMode vm;
               vm.resolution.set(mode.w, mode.h);
               vm.refreshRate = mode.refresh_rate;
               vm.bitDepth = 32;
               vm.wideScreen = (mode.w * 3) > (mode.h * 4);
               vm.fullScreen = true;
               toAdd->mAvailableModes.push_back(vm);
            }
         }

         Con::printf("Metal: found %s%s", toAdd->mName,
                     device.supportsRaytracing ? ", ray tracing supported" : "");
         adapterList.push_back(toAdd);
      }

#if !__has_feature(objc_arc)
      [devices release];
#endif
   }
}
