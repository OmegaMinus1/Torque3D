//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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
#include "gfx/video/videoCapture.h"
#include "gfx/video/movieAudio.h"
#include "sfx/sfxSystem.h"

#include "console/console.h"
#include "core/strings/stringFunctions.h"
#include "core/util/journal/journal.h"
#include "core/module.h"
#include "gui/core/guiCanvas.h"
#include "gfx/gfxTextureManager.h"
#include "console/engineAPI.h"


Vector<VideoCapture::EncoderFactory> VideoCapture::mEncoderFactoryFnList;

MODULE_BEGIN( VideoCapture )

   MODULE_INIT_BEFORE( GFX )
   MODULE_SHUTDOWN_BEFORE( GFX )

   MODULE_INIT
   {
      ManagedSingleton< VideoCapture >::createSingleton();
   }
   
   MODULE_SHUTDOWN
   {
      VIDCAP->end();
      ManagedSingleton< VideoCapture >::deleteSingleton();
   }

MODULE_END;

VideoCapture::VideoCapture() :
   mCapturedFramePos(-1.0f),
   mEncoder(NULL),
   mFrameGrabber(NULL),
   mCanvas(NULL),
   mIsRecording(false),
   mVideoCaptureStartTime(0),
   mNextFramePosition(0.0f),
   mFrameRate(30.0f),
   mMsPerFrame(1000.0f / mFrameRate),
   mResolution(0,0),
   mWaitingForCanvas(false),
   mFrameTaken(false),
   mStepDrawn(false),
   mHoldStart(0),
   mAudioOn(false),
   mBitmapsPushed(0),
   mWav(NULL),
   mEncoderName("THEORA"),
   mMsPerFrameError(0),
   mFileName("")
{     
}

S32 VideoCapture::getMsPerFrame()
{
   //Add accumulated error to ms per frame before rounding
   F32 roundTime = mFloor(mMsPerFrame + mMsPerFrameError + 0.5f);

   //Accumulate the rounding errors
   mMsPerFrameError += mMsPerFrame - roundTime;
      
   return (S32)roundTime;
}

void VideoCapture::begin( GuiCanvas* canvas )
{
   // No longer waiting for a canvas
   mWaitingForCanvas = false;

   // No specified file
   if (mFileName.isEmpty())
   {
      Con::errorf("VideoCapture: no file specified!");
      return;
   }

   // No framegrabber, cannot capture
   if (mFrameGrabber == NULL)
   {
      Con::errorf("VideoCapture: cannot capture without a VideoFrameGrabber! One should be created in the GFXDevice initialization!");
      return;
   }

   // Set the active encoder
   if (!initEncoder(mEncoderName))
      return;

   // Store the canvas, so we know which one to capture from
   mCanvas = canvas;

   // If the resolution is zero, get the current video mode
   if (mResolution.isZero())
      mResolution = mCanvas->getPlatformWindow()->getVideoMode().resolution;

   // Set the encoder file, framerate and resolution
   mEncoder->setFile(mFileName);
   mEncoder->setFramerate( &mFrameRate );   
   mEncoder->setResolution( &mResolution );   

   // The frame grabber must know about the resolution as well, since it'll do the resizing for us
   mFrameGrabber->setOutResolution( mResolution );
   
   // Calculate the ms per frame
   mMsPerFrame = 1000.0f / mFrameRate;

   // Sound with it, if the sound system is mixing for the movie (MovieAudio, movieAudioBegin)
   mAudioOn = MovieAudio::isActive();
   mBitmapsPushed = 0;
   if (mAudioOn)
   {
      // A sound the sim starts during a step comes into the mix at the step's start, the frame before
      // the first one that shows it; and the grabber's pictures can come out frames late. Delayed by
      // both, a sound lands on the first frame showing what made it.
      MovieAudio::resetTrack((1.0 + mFrameGrabber->getLatencyFrames()) / mFrameRate);
      mEncoder->setAudio(MovieAudio::getRate());
   }

   // Start the encoder
   if (!mEncoder->begin())
   {
      delete mEncoder;
      mEncoder = NULL;
      mAudioOn = false;
      return;
   }

   if (mAudioOn)
   {
      mWav = new MovieAudio::WavWriter();
      const String wavPath = mEncoder->getAudioPath();
      if (!mWav->open(wavPath, 2, MovieAudio::getRate(), Con::getBoolVariable("$pref::MovieMaker::audioFloat", false)))
      {
         delete mWav;
         mWav = NULL;
      }
      Con::printf("VideoCapture: sound to %s", wavPath.c_str());
   }

   // We're now recording
   mIsRecording = true;
   mNextFramePosition = 0.0f;
   mFrameTaken = false;
   mStepDrawn = false;
   mHoldStart = 0;
   getFrameAdvanceSignal().trigger();
}

bool VideoCapture::isFrameReady()
{
   bool ready = true;
   getFrameReadySignal().trigger(ready);
   if (ready)
   {
      mHoldStart = 0;
      return true;
   }
   const U32 now = Platform::getRealMilliseconds();
   if (mHoldStart == 0)
      mHoldStart = getMax(now, 1u);
   else if (now - mHoldStart > kMaxHoldMs)
   {
      Con::warnf("VideoCapture: a frame was held over %u s waiting to be ready; captured as it is.", kMaxHoldMs / 1000);
      mHoldStart = 0;
      return true;
   }
   return false;
}

S32 VideoCapture::stepTime()
{
   if (!mFrameTaken)
      return 0;
   mFrameTaken = false;
   mStepDrawn = false;
   getFrameAdvanceSignal().trigger();
   const S32 ms = getMsPerFrame();
   // The sound's clock steps with the game's (its mix is taken as the next frame is captured).
   if (mAudioOn)
      SFXSystem::advanceMovieClock((U32)ms);
   return ms;
}

void VideoCapture::mixAudioTo( F32 frames, bool last )
{
   if (!mAudioOn || !MovieAudio::isActive())
      return;
   const U32 n = MovieAudio::mixTo((F64)frames / (F64)mFrameRate, mAudioChunk, last);
   if (n == 0)
      return;
   if (mWav)
      mWav->write(mAudioChunk.address(), n);
   if (mEncoder)
      mEncoder->pushAudio(mAudioChunk.address(), n);
}

void VideoCapture::end()
{
   if (!mIsRecording)
      return;

   // The sound to the last picture's end, as many frames as the video holds.
   if (mAudioOn)
   {
      const S32 videoFrames = mEncoder ? mEncoder->finishFrames() : -1;
      mixAudioTo((F32)(videoFrames >= 0 ? (U32)videoFrames : mBitmapsPushed), true);
      if (mWav)
      {
         const F32 peak = MovieAudio::getPeak();
         Con::printf("VideoCapture: %.2f s of sound, peak %.1f dB%s", (F32)MovieAudio::getSeconds(),
            peak > 0.0f ? 20.0f * mLog(peak) / mLog(10.0f) : -144.0f, peak > 1.0f ? " (clipped in a 16-bit WAV)" : "");
         mWav->close();
         delete mWav;
         mWav = NULL;
      }
      mAudioOn = false;
   }

   if (mEncoder && !mEncoder->end())
      Con::errorf("VideoCapture: an error has ocurred while closing the video stream");

   // Garbage collect the processed bitmaps
   deleteProcessedBitmaps();
   
   delete mEncoder;
   mEncoder = NULL;

   mIsRecording = false;
}

void VideoCapture::capture()
{   
   // The canvas asks before it draws, so the back buffer holds what the last loop drew. After a step
   // that is the time before it, unless the frame was held (a path traced frame waiting for its
   // samples is drawn again meanwhile): the first loop after each step only draws, so every frame
   // is read as drawn at its own time, held or not, and the sound's timing is the same either way.
   if (!mStepDrawn)
   {
      mStepDrawn = true;
      return;
   }

   // A frame not ready yet (game time holds still meanwhile, see stepTime) isn't captured.
   if (!isFrameReady())
      return;
   mFrameTaken = true;

   // The sound up to this frame's time (the steps since the last one were mixed by the sim's
   // sounds as they played): frame k shows time k / fps.
   mixAudioTo(mNextFramePosition);

   // Game time steps one frame for each frame captured (stepTime), so each capture is the next
   // frame. (Placing it by the virtual clock went wrong: steps are whole milliseconds, 33, 34, 33 at
   // 30 fps, so frame 1 came at 0.99 frames, made nothing, and the next capture made frames 1 and 2
   // from the same picture: one frame in three a frame late, the sound with it a frame off.)
   if (!Journal::IsPlaying())
   {
      mFrameGrabber->captureBackBuffer();
      mFrameGrabber->makeBitmap();
      mNextFramePosition++;
   }
   else
   {
      // Replaying a journal, game time runs on its own: frames are placed by the virtual clock.
      // If this is the first frame, capture and encode it right away
      if (mNextFramePosition == 0.0f)
      {
         mVideoCaptureStartTime = Platform::getVirtualMilliseconds();
         mCapturedFramePos = -1.0f;
      }

      // Calculate the frame position for this captured frame
      U32 frameTimeMs = Platform::getVirtualMilliseconds() - mVideoCaptureStartTime;
      F32 framePosition = (F32)frameTimeMs / mMsPerFrame;

      // Repeat until the current frame is captured
      while (framePosition > mCapturedFramePos)
      {
         // If the frame position is closer to the next frame position
         // than the previous one capture it
         if ( mFabs(framePosition - mNextFramePosition) < mFabs(mCapturedFramePos - mNextFramePosition) )
         {
            mFrameGrabber->captureBackBuffer();
            mCapturedFramePos  = framePosition;
         }

         // If the new frame position is greater or equal than the next frame time
         // tell the framegrabber to make bitmaps out from the last captured backbuffer until the video catches up
         while ( framePosition >= mNextFramePosition )
         {
            mFrameGrabber->makeBitmap();
            mNextFramePosition++;
         }
      }
   }

   // Fetch bitmaps from the framegrabber and encode them
   GBitmap *bitmap = NULL;
   while ( (bitmap = mFrameGrabber->fetchBitmap()) != NULL )
   {     
      //mEncoder->pushProcessedBitmap(bitmap);                 
      mBitmapsPushed++;
      if (!mEncoder->pushFrame(bitmap))
      {
          Con::errorf("VideoCapture: an error occurred while encoding a frame. Recording aborted.");
          end();
          break;
      }
   }

   // Garbage collect the processed bitmaps
   deleteProcessedBitmaps();
}


void VideoCapture::registerEncoder( const char* name, VideoEncoderFactoryFn factoryFn )
{
   mEncoderFactoryFnList.increment();
   mEncoderFactoryFnList.last().name = name;
   mEncoderFactoryFnList.last().factory = factoryFn;
}


bool VideoCapture::initEncoder( const char* name )
{
   if ( mEncoder )
   {
      Con::errorf("VideoCapture:: cannot change video encoder while capturing! Stop the capture first!");
      return false;
   }

   // Try creating an encoder based on the name
   for (U32 i=0; i<mEncoderFactoryFnList.size(); i++)
   {
      if (dStricmp(name, mEncoderFactoryFnList[i].name) == 0)
      {
         mEncoder = mEncoderFactoryFnList[i].factory();
         return true;
      }
   }

   //If we got here there's no encoder matching the speficied name
   Con::errorf("\"%s\" isn't a valid encoder!", name);
   return false;
}

void VideoCapture::deleteProcessedBitmaps()
{
   if (mEncoder == NULL)
      return;

   //Grab bitmaps processed by our encoder
   GBitmap* bitmap = NULL;
   while ( (bitmap = mEncoder->getProcessedBitmap()) != NULL )
      mBitmapDeleteList.push_back(bitmap);

   //Now delete them (or not... se below)
   while ( mBitmapDeleteList.size() )
   {
      bitmap = mBitmapDeleteList[0];
      mBitmapDeleteList.pop_front();

      // Delete the bitmap only if it's the different than the next one (or it's the last one).
      // This is done because repeated frames re-use the same GBitmap object
      // and thus their pointers will appearl multiple times in the list      
      if (mBitmapDeleteList.size() == 0 || bitmap != mBitmapDeleteList[0])
         delete bitmap;
   }
}

///----------------------------------------------------------------------

///----------------------------------------------------------------------

void VideoEncoder::setFile( const char* path )
{
   mPath = path;
}

GBitmap* VideoEncoder::getProcessedBitmap()
{
   GBitmap* bitmap = NULL;
   if (mProcessedBitmaps.tryPopFront(bitmap))
      return bitmap;   
   return NULL;
}

void VideoEncoder::pushProcessedBitmap( GBitmap* bitmap )
{
   mProcessedBitmaps.pushBack(bitmap);
}

///----------------------------------------------------------------------

///----------------------------------------------------------------------

GBitmap* VideoFrameGrabber::fetchBitmap()
{
   if (mBitmapList.size() == 0)
      return NULL;
   
   GBitmap *bitmap = mBitmapList.first();
   mBitmapList.pop_front();
   return bitmap;
}

VideoFrameGrabber::VideoFrameGrabber()
{
   GFXTextureManager::addEventDelegate( this, &VideoFrameGrabber::_onTextureEvent );
}

VideoFrameGrabber::~VideoFrameGrabber()
{
   GFXTextureManager::removeEventDelegate( this, &VideoFrameGrabber::_onTextureEvent );
}

void VideoFrameGrabber::_onTextureEvent(GFXTexCallbackCode code)
{
   if ( code == GFXZombify )
      releaseTextures();
}

///----------------------------------------------------------------------

///----------------------------------------------------------------------
//WLE - Vince
//Changing the resolution to Point2I::Zero instead of the Point2I(0,0) better to use constants.
DefineEngineFunction( getVideoCaptureFrames, S32, (),,
   "Frames captured so far by the video capture under way (0 when none is).\n"
   "@see startVideoCapture\n"
   "@ingroup Rendering\n" )
{
   return (S32)VIDCAP->getFrameCount();
}

DefineEngineFunction( startVideoCapture, void, 
   ( GuiCanvas *canvas, const char *filename, const char *encoder, F32 framerate, Point2I resolution ),
   ( "THEORA", 30.0f, Point2I::Zero ),
   "Begins a video capture session.\n"
   "@see stopVideoCapture\n"
   "@ingroup Rendering\n" )
{
#ifdef TORQUE_DEBUG
   Con::errorf("Recording video is disabled in debug!");
#else
   if ( !canvas )
   {
      Con::errorf("startVideoCapture -Please specify a GuiCanvas object to record from!");
      return;
   }

   VIDCAP->setFilename( filename );   
   VIDCAP->setEncoderName( encoder );   
   VIDCAP->setFramerate( framerate );
   
   if ( !resolution.isZero() )
      VIDCAP->setResolution(resolution);

   VIDCAP->begin(canvas);
#endif
}

DefineEngineFunction( stopVideoCapture, void, (),,
   "Stops the video capture session.\n"
   "@see startVideoCapture\n"   
   "@ingroup Rendering\n" )
{
   VIDCAP->end();
}

DefineEngineFunction( playJournalToVideo, void, 
   ( const char *journalFile, const char *videoFile, const char *encoder, F32 framerate, Point2I resolution ),
   ( nullAsType<const char*>(), "THEORA", 30.0f, Point2I::Zero ),
   "Load a journal file and capture it video.\n"
   "@ingroup Rendering\n" )
{
   if ( !videoFile )
      videoFile = journalFile;

   VIDCAP->setFilename( Torque::Path( videoFile ).getFileName() );   
   VIDCAP->setEncoderName( encoder );   
   VIDCAP->setFramerate( framerate );

   if ( !resolution.isZero() )
      VIDCAP->setResolution(resolution);

   VIDCAP->waitForCanvas();

   Journal::Play( journalFile );
}
