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

#ifndef _GFXMETALNATIVE_H_
#define _GFXMETALNATIVE_H_

// The Metal objects behind the device and its window targets, for the
// backend's Objective-C++ files (.mm, built with ARC) only. The C++ headers
// hold pointers to these structs and never see an Apple header.
//
// Include it before any Torque header: core/util/delegate.h defines a macro
// "Delegate" that breaks Apple's headers when it comes first.

#if !defined(__OBJC__) || !__has_feature(objc_arc)
#error "gfxMetalNative.h is for the Metal backend's Objective-C++ files, built with -fobjc-arc"
#endif

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <SDL.h>
#include <atomic>

/// Frames the CPU may record ahead of the GPU, as on Vulkan.
static const long GFXMetalFramesInFlight = 2;

/// The device's Metal objects.
struct GFXMetalNative
{
   id<MTLDevice> device;
   id<MTLCommandQueue> queue;
   /// One count a frame in flight: taken when a frame's command buffer is
   /// made, given back when the GPU has finished it.
   dispatch_semaphore_t frames;
   /// This frame's command buffer, from the first thing the frame records
   /// until the window target presents (or the next frame starts).
   id<MTLCommandBuffer> commands;
   /// A command buffer failed: its error, set on Metal's completion thread
   /// (text first, then the flag), reported on the main thread.
   NSString* gpuErrorText;
   std::atomic<bool> gpuFailed{ false };
};

/// A window target's Metal objects.
struct GFXMetalWindowNative
{
   SDL_MetalView view = NULL;
   CAMetalLayer* layer = nil;
   /// This frame's drawable, taken when the frame first draws to the window.
   id<CAMetalDrawable> drawable = nil;
};

/// The GPUs Metal offers, in the order the adapters are numbered
/// (gfxMetalAdapters.mm): every GPU on a Mac, the system default elsewhere.
NSArray<id<MTLDevice>>* GFXMetalCopyDevices();

#endif // _GFXMETALNATIVE_H_
