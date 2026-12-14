//-----------------------------------------------------------------------------
// The timeline panel's control. See guiTimelineCtrl.h and DESIGN.md.
//-----------------------------------------------------------------------------

#include "platform/platform.h"
#include "T3D/timeline/guiTimelineCtrl.h"

#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxDrawUtil.h"
#include "gui/core/guiCanvas.h"
#include "math/mMathFn.h"
#include "scene/sceneObject.h"
#include "T3D/lightBase.h"

namespace
{
   /// Whether an object is of a class or one derived from it, by name.
   inline bool isOfClass(SimObject* object, const char* className)
   {
      AbstractClassRep* rep = AbstractClassRep::findClassRep(className);
      return object && rep && object->getClassRep()->isClass(rep);
   }
}

IMPLEMENT_CONOBJECT(GuiTimelineCtrl);

ConsoleDocClass(GuiTimelineCtrl,
   "@brief Draws a Timeline: a time ruler, a row per track, keys as diamonds and clips as blocks, a playhead and "
   "a loop region. Keys and clips drag in time; the panel's script does the rest.\n\n"
   "An item is named by its track, its slot (the n of key<n> or clip<n>) and its kind, \"key\" or \"clip\".\n\n"
   "@ingroup Timeline\n");

IMPLEMENT_CALLBACK(GuiTimelineCtrl, onScrub, void, (S32 ms), (ms),
   "The ruler was clicked or dragged; the playhead is at this time.\n");
IMPLEMENT_CALLBACK(GuiTimelineCtrl, onSelectionChanged, void, (), (),
   "The selected keys and clips changed.\n");
IMPLEMENT_CALLBACK(GuiTimelineCtrl, onTrackSelected, void, (S32 track), (track),
   "A track was picked, by its label or one of its keys.\n");
IMPLEMENT_CALLBACK(GuiTimelineCtrl, onKeysMoved, void, (const char* changes, bool copied), (changes, copied),
   "Keys or clips were dragged in time. The changes are records (lines) of "
   "\"track TAB field TAB old value TAB new value\"; an old value of \"\" is a new copy.\n");
IMPLEMENT_CALLBACK(GuiTimelineCtrl, onItemOpened, void, (S32 track, S32 slot, const char* kind), (track, slot, kind),
   "A key or clip was double-clicked.\n");
IMPLEMENT_CALLBACK(GuiTimelineCtrl, onLoopChanged, void, (S32 start, S32 end), (start, end),
   "The loop region was dragged on the ruler with the right button; -1 -1 when cleared.\n");
IMPLEMENT_CALLBACK(GuiTimelineCtrl, onMuteClicked, void, (S32 track), (track),
   "A track's mute box was clicked.\n");
IMPLEMENT_CALLBACK(GuiTimelineCtrl, onDeleteSelection, void, (), (),
   "Delete was pressed with keys or clips selected.\n");

namespace
{
   S32 slotIndex(const char* slotName, const char* prefix)
   {
      const U32 len = dStrlen(prefix);
      if (dStrnicmp(slotName, prefix, len) != 0)
         return -1;
      const char* digits = slotName + len;
      if (!*digits)
         return -1;
      for (const char* d = digits; *d; d++)
         if (*d < '0' || *d > '9')
            return -1;
      return dAtoi(digits);
   }

   // The first word and the rest of a key or clip value.
   void splitFirst(const char* value, String& first, String& rest)
   {
      const char* p = value;
      while (*p == ' ' || *p == '\t')
         p++;
      const char* start = p;
      while (*p && *p != ' ' && *p != '\t')
         p++;
      first = String(start, p - start);
      rest = String(p);
   }

   const char* nthWord(const char* value, S32 n, String& out)
   {
      const char* p = value;
      for (S32 i = 0; i <= n; i++)
      {
         while (*p == ' ' || *p == '\t')
            p++;
         const char* start = p;
         while (*p && *p != ' ' && *p != '\t')
            p++;
         if (i == n)
         {
            out = String(start, p - start);
            return out.c_str();
         }
      }
      out = String();
      return out.c_str();
   }

   // What follows the first n words.
   const char* afterWords(const char* value, S32 n)
   {
      const char* p = value;
      for (S32 i = 0; i < n; i++)
      {
         while (*p == ' ' || *p == '\t')
            p++;
         while (*p && *p != ' ' && *p != '\t')
            p++;
      }
      while (*p == ' ' || *p == '\t')
         p++;
      return p;
   }

   String timeLabel(S32 ms)
   {
      if (mAbs(ms) < 1000)
         return String::ToString("%dms", ms);
      if (ms % 1000 == 0)
         return String::ToString("%ds", ms / 1000);
      return String::ToString("%gs", ms / 1000.0f);
   }

   const ColorI cBack(36, 36, 39, 255);
   const ColorI cLabelBack(46, 46, 50, 255);
   const ColorI cRowA(42, 42, 46, 255);
   const ColorI cRowB(38, 38, 41, 255);
   const ColorI cRowSel(58, 62, 80, 255);
   const ColorI cRuler(28, 28, 30, 255);
   const ColorI cTick(140, 140, 145, 255);
   const ColorI cMinor(80, 80, 85, 255);
   const ColorI cGrid(52, 52, 56, 255);
   const ColorI cText(210, 210, 210, 255);
   const ColorI cTextDim(120, 120, 120, 255);
   const ColorI cKey(110, 170, 230, 255);
   const ColorI cKeySel(255, 200, 60, 255);
   const ColorI cEdge(15, 15, 18, 255);
   const ColorI cClip(80, 135, 90, 255);
   const ColorI cClipSel(220, 170, 60, 255);
   const ColorI cSub(110, 90, 160, 255);
   const ColorI cSubAlong(80, 80, 120, 255);
   const ColorI cWait(170, 110, 60, 255);
   const ColorI cAnim(70, 130, 150, 255);
   const ColorI cPath(60, 140, 120, 255);
   const ColorI cScript(120, 120, 140, 255);
   const ColorI cPlayhead(235, 60, 60, 255);
   const ColorI cLoop(80, 120, 210, 70);
   const ColorI cLoopEdge(110, 150, 240, 255);
   const ColorI cEnd(160, 160, 160, 120);
   const ColorI cBox(255, 230, 60, 255);
   const ColorI cBoxFill(255, 230, 60, 30);
}

GuiTimelineCtrl::GuiTimelineCtrl()
   : mLabelWidth(150),
     mRowHeight(20),
     mRulerHeight(22),
     mSnapMs(10),
     mLoopStart(-1),
     mLoopEnd(-1),
     mMsPerPixel(10.0f),
     mViewStart(-80.0f),
     mPlayhead(0),
     mFirstRow(0),
     mDrag(DragNone),
     mDragDelta(0),
     mDragCopy(false),
     mDragAdd(false),
     mPanStart(0.0f),
     mPreviewing(false)
{
}

void GuiTimelineCtrl::initPersistFields()
{
   docsURL;
   addGroup("Timeline");
   addField("labelWidth", TypeS32, Offset(mLabelWidth, GuiTimelineCtrl), "The width of the track labels.");
   addField("rowHeight", TypeS32, Offset(mRowHeight, GuiTimelineCtrl), "The height of a track's row.");
   addField("rulerHeight", TypeS32, Offset(mRulerHeight, GuiTimelineCtrl), "The height of the time ruler.");
   addField("snapMs", TypeS32, Offset(mSnapMs, GuiTimelineCtrl), "Dragged times snap to this many ms.");
   addField("loopStart", TypeS32, Offset(mLoopStart, GuiTimelineCtrl), "The loop region's start, or -1.");
   addField("loopEnd", TypeS32, Offset(mLoopEnd, GuiTimelineCtrl), "The loop region's end, or -1.");
   addField("msPerPixel", TypeF32, Offset(mMsPerPixel, GuiTimelineCtrl), "The zoom: milliseconds per pixel.");
   addField("viewStart", TypeF32, Offset(mViewStart, GuiTimelineCtrl), "The time at the left of the rows.");
   endGroup("Timeline");
   Parent::initPersistFields();
}

//-----------------------------------------------------------------------------
// Tracks and items
//-----------------------------------------------------------------------------

void GuiTimelineCtrl::gatherTracks(Vector<TimelineTrack*>& out)
{
   out.clear();
   if (mTimeline.isNull())
      return;
   for (SimSetIterator it(mTimeline); *it; ++it)
   {
      TimelineTrack* track = dynamic_cast<TimelineTrack*>(*it);
      if (track && track->getGroup() == mTimeline)
         out.push_back(track);
   }
}

void GuiTimelineCtrl::gatherItems(TimelineTrack* track, Vector<Item>& out)
{
   out.clear();
   SimFieldDictionary* fields = track ? track->getFieldDictionary() : NULL;
   if (!fields)
      return;
   const TimelineTrack::Kind kind = track->getKind();
   String word;
   for (SimFieldDictionaryIterator it(fields); *it; ++it)
   {
      SimFieldDictionary::Entry* entry = *it;
      if (!entry->value || !*entry->value)
         continue;
      Item item;
      item.slot = slotIndex(entry->slotName, "key");
      item.clip = false;
      if (item.slot < 0)
      {
         item.slot = slotIndex(entry->slotName, "clip");
         item.clip = true;
      }
      if (item.slot < 0)
         continue;
      item.time = dAtoi(nthWord(entry->value, 0, word));
      item.length = item.clip ? getMax(0, dAtoi(nthWord(entry->value, 1, word))) : 0;
      if (item.clip)
         item.what = nthWord(entry->value, 2, word);
      if (item.clip && kind == TimelineTrack::KindSub && dStricmp(item.what, "sub") == 0)
      {
         // A sub clip shows its child's name, as long as the child plays.
         String name;
         bool isInline = true;
         item.length = Timeline::subClipLength(afterWords(entry->value, 3), &name, &isInline);
         item.what = isInline ? name : name + " (alongside)";
      }
      else if (item.clip && kind == TimelineTrack::KindWait)
         item.what = String("wait ") + afterWords(entry->value, 3);
      else if (item.clip && (kind == TimelineTrack::KindAnimation || kind == TimelineTrack::KindPath))
      {
         // As long as it plays or walks, labelled with the sequence or the path.
         const String what = item.what;
         const char* args = afterWords(entry->value, 3);
         item.length = track->clipLength(item.time, item.length, what.c_str(), args);
         String first;
         nthWord(args, 0, first);
         item.what = what + " " + first;
      }
      else if (item.clip && kind == TimelineTrack::KindScript)
         item.what = String("call ") + afterWords(entry->value, 3);
      out.push_back(item);
   }
   // Earlier first, keys before clips at a time.
   for (S32 i = 1; i < out.size(); i++)
      for (S32 j = i; j > 0 && out[j - 1].time > out[j].time; j--)
      {
         Item t = out[j - 1]; out[j - 1] = out[j]; out[j] = t;
      }
}

StringTableEntry GuiTimelineCtrl::slotName(bool clip, S32 slot)
{
   return StringTable->insert(String::ToString(clip ? "clip%d" : "key%d", slot).c_str());
}

S32 GuiTimelineCtrl::nextSlot(TimelineTrack* track, bool clip)
{
   Vector<Item> items;
   gatherItems(track, items);
   S32 next = 0;
   for (S32 i = 0; i < items.size(); i++)
      if (items[i].clip == clip)
         next = getMax(next, items[i].slot + 1);
   return next;
}

S32 GuiTimelineCtrl::slotAt(TimelineTrack* track, bool clip, S32 ms)
{
   Vector<Item> items;
   gatherItems(track, items);
   for (S32 i = 0; i < items.size(); i++)
      if (items[i].clip == clip && items[i].time == ms)
         return items[i].slot;
   return -1;
}

//-----------------------------------------------------------------------------
// Layout
//-----------------------------------------------------------------------------

RectI GuiTimelineCtrl::trackArea()
{
   return RectI(mLabelWidth, mRulerHeight, getMax(1, getWidth() - mLabelWidth), getMax(1, getHeight() - mRulerHeight));
}

S32 GuiTimelineCtrl::timeToX(S32 ms)
{
   return mLabelWidth + S32(mFloor((ms - mViewStart) / mMsPerPixel + 0.5f));
}

S32 GuiTimelineCtrl::xToTime(S32 x)
{
   return S32(mFloor(mViewStart + (x - mLabelWidth) * mMsPerPixel + 0.5f));
}

S32 GuiTimelineCtrl::snap(S32 ms)
{
   if (mSnapMs <= 1)
      return ms;
   return S32(mFloor(F32(ms) / mSnapMs + 0.5f)) * mSnapMs;
}

S32 GuiTimelineCtrl::rowAt(S32 y)
{
   if (y < mRulerHeight)
      return -1;
   return mFirstRow + (y - mRulerHeight) / getMax(1, mRowHeight);
}

bool GuiTimelineCtrl::hitItem(const Point2I& local, Sel& out)
{
   Vector<TimelineTrack*> tracks;
   gatherTracks(tracks);
   const S32 row = rowAt(local.y);
   if (row < 0 || row >= tracks.size() || local.x < mLabelWidth)
      return false;

   Vector<Item> items;
   gatherItems(tracks[row], items);
   // Keys first, the nearest; then clips, the last drawn on top.
   S32 best = -1, bestDist = 7;
   for (S32 i = 0; i < items.size(); i++)
      if (!items[i].clip)
      {
         const S32 d = mAbs(timeToX(items[i].time) - local.x);
         if (d <= bestDist)
         {
            best = i;
            bestDist = d;
         }
      }
   if (best < 0)
      for (S32 i = items.size() - 1; i >= 0; i--)
         if (items[i].clip)
         {
            const S32 x0 = timeToX(items[i].time);
            const S32 x1 = getMax(timeToX(items[i].time + items[i].length), x0 + 6);
            if (local.x >= x0 - 2 && local.x <= x1 + 2)
            {
               best = i;
               break;
            }
         }
   if (best < 0)
      return false;
   out.track = tracks[row];
   out.slot = items[best].slot;
   out.clip = items[best].clip;
   return true;
}

bool GuiTimelineCtrl::isSelected(TimelineTrack* track, S32 slot, bool clip)
{
   for (S32 i = 0; i < mSelection.size(); i++)
      if (mSelection[i].track == track && mSelection[i].slot == slot && mSelection[i].clip == clip)
         return true;
   return false;
}

void GuiTimelineCtrl::select(TimelineTrack* track, S32 slot, bool clip, bool add)
{
   if (!add)
      mSelection.clear();
   if (isSelected(track, slot, clip))
      return;
   Sel s;
   s.track = track;
   s.slot = slot;
   s.clip = clip;
   mSelection.push_back(s);
}

void GuiTimelineCtrl::pruneSelection()
{
   for (S32 i = mSelection.size() - 1; i >= 0; i--)
   {
      Sel& s = mSelection[i];
      const char* value = s.track.isNull() ? "" : s.track->getDataField(slotName(s.clip, s.slot), NULL);
      if (s.track.isNull() || s.track->getGroup() != mTimeline || !value || !*value)
         mSelection.erase(i);
   }
   if (!mSelectedTrack.isNull() && mSelectedTrack->getGroup() != mTimeline)
      mSelectedTrack = NULL;
}

void GuiTimelineCtrl::setTimeline(Timeline* timeline)
{
   if (timeline != mTimeline)
   {
      mSelection.clear();
      mSelectedTrack = NULL;
      mFirstRow = 0;
   }
   mTimeline = timeline;
}

String GuiTimelineCtrl::getSelection()
{
   pruneSelection();
   String out;
   for (S32 i = 0; i < mSelection.size(); i++)
   {
      if (i)
         out += "\t";
      out += String::ToString("%d %d %s", mSelection[i].track->getId(), mSelection[i].slot,
                              mSelection[i].clip ? "clip" : "key");
   }
   return out;
}

bool GuiTimelineCtrl::selectItem(TimelineTrack* track, S32 slot, bool clip, bool add)
{
   if (!track)
      return false;
   const char* value = track->getDataField(slotName(clip, slot), NULL);
   if (!value || !*value)
      return false;
   select(track, slot, clip, add);
   return true;
}

void GuiTimelineCtrl::fitView()
{
   const S32 length = mTimeline.isNull() ? 0 : mTimeline->getLength();
   const S32 width = getMax(50, getWidth() - mLabelWidth - 20);
   mMsPerPixel = mClampF(getMax(length, 1000) * 1.05f / width, 0.1f, 1000.0f);
   mViewStart = -10.0f * mMsPerPixel;
}

void GuiTimelineCtrl::zoom(F32 factor, S32 aroundX)
{
   const F32 at = mViewStart + (aroundX - mLabelWidth) * mMsPerPixel;
   mMsPerPixel = mClampF(mMsPerPixel * factor, 0.1f, 1000.0f);
   mViewStart = at - (aroundX - mLabelWidth) * mMsPerPixel;
}

//-----------------------------------------------------------------------------
// Moving keys and clips
//-----------------------------------------------------------------------------

void GuiTimelineCtrl::beginMove(bool copy)
{
   pruneSelection();
   mDragCopy = copy;
   mDragDelta = 0;
   mDragOld.clear();
   for (S32 i = 0; i < mSelection.size(); i++)
      mDragOld.push_back(String(mSelection[i].track->getDataField(slotName(mSelection[i].clip, mSelection[i].slot), NULL)));
}

void GuiTimelineCtrl::applyMove(S32 delta)
{
   // Nothing moves before 0.
   for (S32 i = 0; i < mSelection.size() && i < mDragOld.size(); i++)
   {
      String first, rest;
      splitFirst(mDragOld[i].c_str(), first, rest);
      delta = getMax(delta, -dAtoi(first.c_str()));
   }
   mDragDelta = delta;
   for (S32 i = 0; i < mSelection.size() && i < mDragOld.size(); i++)
   {
      Sel& s = mSelection[i];
      if (s.track.isNull())
         continue;
      String first, rest;
      splitFirst(mDragOld[i].c_str(), first, rest);
      const String value = String::ToString("%d", dAtoi(first.c_str()) + delta) + rest;
      s.track->setDataField(slotName(s.clip, s.slot), NULL, value.c_str());
   }
}

void GuiTimelineCtrl::finishMove()
{
   if (mDragDelta == 0 || mSelection.empty())
   {
      // Put back anything a drag touched and report nothing.
      for (S32 i = 0; i < mSelection.size() && i < mDragOld.size(); i++)
         if (!mSelection[i].track.isNull())
            mSelection[i].track->setDataField(slotName(mSelection[i].clip, mSelection[i].slot), NULL, mDragOld[i].c_str());
      mDragOld.clear();
      return;
   }

   String changes;
   Vector<Sel> copies;
   for (S32 i = 0; i < mSelection.size() && i < mDragOld.size(); i++)
   {
      Sel& s = mSelection[i];
      if (s.track.isNull())
         continue;
      StringTableEntry field = slotName(s.clip, s.slot);
      const String moved(s.track->getDataField(field, NULL));
      String line;
      if (mDragCopy)
      {
         // The original stays; the moved value goes into a new slot.
         s.track->setDataField(field, NULL, mDragOld[i].c_str());
         Sel copy;
         copy.track = s.track;
         copy.clip = s.clip;
         copy.slot = nextSlot(s.track, s.clip);
         s.track->setDataField(slotName(copy.clip, copy.slot), NULL, moved.c_str());
         copies.push_back(copy);
         line = String::ToString("%d\t%s\t\t", s.track->getId(), slotName(copy.clip, copy.slot)) + moved;
      }
      else
         line = String::ToString("%d\t%s\t", s.track->getId(), field) + mDragOld[i] + "\t" + moved;
      if (!changes.isEmpty())
         changes += "\n";
      changes += line;
   }
   if (mDragCopy)
      mSelection = copies;
   mDragOld.clear();
   onKeysMoved_callback(changes.c_str(), mDragCopy);
   onSelectionChanged_callback();
}

void GuiTimelineCtrl::moveSelection(S32 deltaMs, bool copy)
{
   beginMove(copy);
   applyMove(snap(deltaMs));
   finishMove();
}

//-----------------------------------------------------------------------------
// Preview
//-----------------------------------------------------------------------------

void GuiTimelineCtrl::snapshot(SimObject* object, TimelineTrack* track, bool nested)
{
   Snapshot* snap = NULL;
   for (S32 i = 0; i < mSnapshots.size(); i++)
      if (mSnapshots[i].object == object)
         snap = &mSnapshots[i];
   if (!snap)
   {
      mSnapshots.increment();
      snap = &mSnapshots.last();
      snap->object = object;
      snap->nested = false;
      snap->hasAnim = false;
      SceneObject* so = dynamic_cast<SceneObject*>(object);
      snap->hasTransform = so != NULL;
      if (so)
      {
         snap->transform = so->getTransform();
         snap->scale = so->getScale();
      }
   }

   if (nested)
      snap->nested = true;
   const TimelineTrack::Kind snapKind = track->getKind();
   if ((snapKind == TimelineTrack::KindAnimation || snapKind == TimelineTrack::KindPath) && !snap->hasAnim)
   {
      snap->hasAnim = true;
      snap->anim = TimelineTrack::saveAnimation(object);
   }
   Vector<StringTableEntry> fields;
   switch (track->getKind())
   {
      case TimelineTrack::KindLight:
         fields.push_back(StringTable->insert("brightness"));
         fields.push_back(StringTable->insert("color"));
         fields.push_back(StringTable->insert(object->getClassRep()->findField(StringTable->insert("radius")) ? "radius" : "range"));
         break;
      case TimelineTrack::KindField:
      {
         const char* field = track->getDataField(StringTable->insert("field"), NULL);
         if (field && *field)
            fields.push_back(StringTable->insert(field));
         break;
      }
      default:
         break;
   }
   for (S32 f = 0; f < fields.size(); f++)
   {
      bool have = false;
      for (S32 i = 0; i < snap->fields.size(); i++)
         if (snap->fields[i] == fields[f])
            have = true;
      if (have)
         continue;
      snap->fields.push_back(fields[f]);
      snap->values.push_back(String(object->getDataField(fields[f], NULL)));
   }
}

void GuiTimelineCtrl::previewTime(S32 ms)
{
   if (mTimeline.isNull())
      return;
   mPreviewing = true;
   Vector<TimelineTrack*> tracks;
   gatherTracks(tracks);
   for (S32 i = 0; i < tracks.size(); i++)
   {
      const TimelineTrack::Kind kind = tracks[i]->getKind();
      if (kind == TimelineTrack::KindEvents || kind == TimelineTrack::KindScript)
         continue;
      if (kind == TimelineTrack::KindScene)
      {
         // The level's time of day, fog, wind and sky, as they were.
         Vector<SimObject*> objects;
         Vector<StringTableEntry> fields;
         tracks[i]->sceneFields(objects, fields);
         for (S32 k = 0; k < objects.size(); k++)
            snapshotField(objects[k], fields[k]);
         continue;
      }
      SimObject* target = tracks[i]->getTarget();
      if (target)
         snapshot(target, tracks[i]);
      addPreviewTrack(tracks[i]);
   }
   // Sub-timelines' targets: put back first, so a child that hasn't started
   // at this time leaves its objects as they were.
   Vector<Timeline::PreviewTarget> nested;
   mTimeline->previewSubs(ms, false, &nested);
   for (S32 i = 0; i < nested.size(); i++)
      if (!nested[i].track.isNull() && !nested[i].target.isNull())
      {
         snapshot(nested[i].target, nested[i].track, true);
         addPreviewTrack(nested[i].track);
      }
   for (S32 i = 0; i < mSnapshots.size(); i++)
      if (mSnapshots[i].nested)
         restore(mSnapshots[i]);
   mPlayhead = getMax(0, ms);
   // Sequences are posed at the playhead, not played.
   TimelineTrack::smPreview = true;
   mTimeline->setTime(ms);
   // Then the children at their times, retargeted. Nothing fires.
   mTimeline->previewSubs(ms, true, NULL);
   TimelineTrack::smPreview = false;
}

void GuiTimelineCtrl::addPreviewTrack(TimelineTrack* track)
{
   const TimelineTrack::Kind kind = track->getKind();
   if (kind != TimelineTrack::KindAnimation && kind != TimelineTrack::KindPath)
      return;
   for (S32 i = 0; i < mPreviewTracks.size(); i++)
      if (mPreviewTracks[i].getObject() == track)
         return;
   mPreviewTracks.push_back(track);
}

void GuiTimelineCtrl::restore(Snapshot& snap)
{
   if (snap.object.isNull())
      return;
   SceneObject* so = dynamic_cast<SceneObject*>(snap.object.getObject());
   if (so && snap.hasTransform)
   {
      so->setTransform(snap.transform);
      so->setScale(snap.scale);
   }
   for (S32 f = 0; f < snap.fields.size(); f++)
      snap.object->setDataField(snap.fields[f], NULL, snap.values[f].c_str());
   if (!snap.fields.empty() && !isOfClass(snap.object, "TimeOfDay"))
      snap.object->inspectPostApply();
   if (snap.hasAnim)
      TimelineTrack::restoreAnimation(snap.object, snap.anim);
}

void GuiTimelineCtrl::snapshotField(SimObject* object, StringTableEntry field)
{
   Snapshot* snap = NULL;
   for (S32 i = 0; i < mSnapshots.size(); i++)
      if (mSnapshots[i].object == object)
         snap = &mSnapshots[i];
   if (!snap)
   {
      mSnapshots.increment();
      snap = &mSnapshots.last();
      snap->object = object;
      snap->nested = false;
      snap->hasAnim = false;
      snap->hasTransform = false;
   }
   for (S32 i = 0; i < snap->fields.size(); i++)
      if (snap->fields[i] == field)
         return;
   snap->fields.push_back(field);
   snap->values.push_back(String(object->getDataField(field, NULL)));
}

void GuiTimelineCtrl::endPreview()
{
   for (S32 i = mSnapshots.size() - 1; i >= 0; i--)
      restore(mSnapshots[i]);
   mSnapshots.clear();
   // Animation and Path tracks forget the preview, so the next one starts
   // from the objects as they are.
   for (S32 i = 0; i < mPreviewTracks.size(); i++)
      if (!mPreviewTracks[i].isNull())
         mPreviewTracks[i]->resetState();
   mPreviewTracks.clear();
   mPreviewing = false;
}

//-----------------------------------------------------------------------------
// Mouse and keys
//-----------------------------------------------------------------------------

void GuiTimelineCtrl::scrubTo(S32 x)
{
   mPlayhead = getMax(0, snap(xToTime(x)));
   onScrub_callback(mPlayhead);
}

void GuiTimelineCtrl::onMouseDown(const GuiEvent& event)
{
   if (!mActive)
      return;
   setFirstResponder();
   const Point2I local = globalToLocalCoord(event.mousePoint);
   mDragStart = mDragNow = local;
   mDrag = DragNone;

   if (local.y < mRulerHeight)
   {
      if (local.x >= mLabelWidth)
      {
         mDrag = DragScrub;
         mouseLock();
         scrubTo(local.x);
      }
      return;
   }

   Vector<TimelineTrack*> tracks;
   gatherTracks(tracks);
   const S32 row = rowAt(local.y);

   if (local.x < mLabelWidth)
   {
      if (row < 0 || row >= tracks.size())
         return;
      if (local.x >= mLabelWidth - 20 && local.x < mLabelWidth - 4)
      {
         onMuteClicked_callback(tracks[row]->getId());
         return;
      }
      mSelectedTrack = tracks[row];
      onTrackSelected_callback(tracks[row]->getId());
      return;
   }

   const bool shift = (event.modifier & SI_SHIFT) != 0;
   Sel hit;
   if (hitItem(local, hit))
   {
      if (shift && isSelected(hit.track, hit.slot, hit.clip))
      {
         for (S32 i = 0; i < mSelection.size(); i++)
            if (mSelection[i].track == hit.track && mSelection[i].slot == hit.slot && mSelection[i].clip == hit.clip)
            {
               mSelection.erase(i);
               break;
            }
         onSelectionChanged_callback();
         return;
      }
      if (!isSelected(hit.track, hit.slot, hit.clip))
         select(hit.track, hit.slot, hit.clip, shift);
      if (mSelectedTrack != hit.track)
      {
         mSelectedTrack = hit.track;
         onTrackSelected_callback(hit.track->getId());
      }
      onSelectionChanged_callback();

      if (event.mouseClickCount >= 2)
      {
         onItemOpened_callback(hit.track->getId(), hit.slot, hit.clip ? "clip" : "key");
         return;
      }
      mDrag = DragItems;
      beginMove((event.modifier & SI_ALT) != 0);
      mouseLock();
      return;
   }

   // Empty space: a box select.
   mDrag = DragBox;
   mDragAdd = shift;
   if (!shift && !mSelection.empty())
   {
      mSelection.clear();
      onSelectionChanged_callback();
   }
   mouseLock();
}

void GuiTimelineCtrl::onMouseDragged(const GuiEvent& event)
{
   const Point2I local = globalToLocalCoord(event.mousePoint);
   mDragNow = local;
   switch (mDrag)
   {
      case DragScrub:
         scrubTo(local.x);
         break;
      case DragItems:
         applyMove(snap(S32((local.x - mDragStart.x) * mMsPerPixel)));
         break;
      default:
         break;
   }
}

void GuiTimelineCtrl::onMouseUp(const GuiEvent& event)
{
   const Point2I local = globalToLocalCoord(event.mousePoint);
   mDragNow = local;
   const DragMode mode = mDrag;
   mDrag = DragNone;
   mouseUnlock();

   if (mode == DragItems)
      finishMove();
   else if (mode == DragBox)
   {
      Vector<TimelineTrack*> tracks;
      gatherTracks(tracks);
      const S32 x0 = getMin(mDragStart.x, local.x), x1 = getMax(mDragStart.x, local.x);
      const S32 y0 = getMin(mDragStart.y, local.y), y1 = getMax(mDragStart.y, local.y);
      if (x1 - x0 < 3 && y1 - y0 < 3)
         return;
      Vector<Item> items;
      for (S32 r = 0; r < tracks.size(); r++)
      {
         const S32 cy = mRulerHeight + (r - mFirstRow) * mRowHeight + mRowHeight / 2;
         if (r < mFirstRow || cy < y0 || cy > y1)
            continue;
         gatherItems(tracks[r], items);
         for (S32 i = 0; i < items.size(); i++)
         {
            const S32 ix0 = timeToX(items[i].time);
            const S32 ix1 = items[i].clip ? timeToX(items[i].time + items[i].length) : ix0;
            if (ix1 >= x0 && ix0 <= x1)
               select(tracks[r], items[i].slot, items[i].clip, true);
         }
      }
      onSelectionChanged_callback();
   }
}

void GuiTimelineCtrl::onRightMouseDown(const GuiEvent& event)
{
   const Point2I local = globalToLocalCoord(event.mousePoint);
   mDragStart = mDragNow = local;
   if (local.x < mLabelWidth)
      return;
   if (local.y < mRulerHeight)
   {
      mDrag = DragLoop;
      mLoopStart = mLoopEnd = getMax(0, snap(xToTime(local.x)));
   }
   else
   {
      mDrag = DragPan;
      mPanStart = mViewStart;
   }
   mouseLock();
}

void GuiTimelineCtrl::onRightMouseDragged(const GuiEvent& event)
{
   const Point2I local = globalToLocalCoord(event.mousePoint);
   mDragNow = local;
   if (mDrag == DragLoop)
      mLoopEnd = getMax(0, snap(xToTime(local.x)));
   else if (mDrag == DragPan)
   {
      mViewStart = mPanStart - (local.x - mDragStart.x) * mMsPerPixel;
   }
}

void GuiTimelineCtrl::onRightMouseUp(const GuiEvent& event)
{
   const DragMode mode = mDrag;
   mDrag = DragNone;
   mouseUnlock();
   if (mode != DragLoop)
      return;
   if (mLoopEnd < mLoopStart)
   {
      const S32 t = mLoopStart; mLoopStart = mLoopEnd; mLoopEnd = t;
   }
   if (mLoopEnd - mLoopStart < getMax(mSnapMs, 1))
      mLoopStart = mLoopEnd = -1;
   onLoopChanged_callback(mLoopStart, mLoopEnd);
}

bool GuiTimelineCtrl::onMouseWheelUp(const GuiEvent& event)
{
   const Point2I local = globalToLocalCoord(event.mousePoint);
   if (event.modifier & SI_SHIFT)
      mViewStart -= 60.0f * mMsPerPixel;
   else if (event.modifier & SI_CTRL)
      mFirstRow = getMax(0, mFirstRow - 1);
   else
      zoom(1.0f / 1.25f, getMax(local.x, mLabelWidth));
   return true;
}

bool GuiTimelineCtrl::onMouseWheelDown(const GuiEvent& event)
{
   const Point2I local = globalToLocalCoord(event.mousePoint);
   if (event.modifier & SI_SHIFT)
      mViewStart += 60.0f * mMsPerPixel;
   else if (event.modifier & SI_CTRL)
   {
      Vector<TimelineTrack*> tracks;
      gatherTracks(tracks);
      mFirstRow = mClamp(mFirstRow + 1, 0, getMax(0, tracks.size() - 1));
   }
   else
      zoom(1.25f, getMax(local.x, mLabelWidth));
   return true;
}

bool GuiTimelineCtrl::onKeyDown(const GuiEvent& event)
{
   if ((event.keyCode == KEY_DELETE || event.keyCode == KEY_BACKSPACE) && event.modifier == 0)
   {
      pruneSelection();
      if (!mSelection.empty())
      {
         onDeleteSelection_callback();
         return true;
      }
   }
   return Parent::onKeyDown(event);
}

//-----------------------------------------------------------------------------
// Drawing
//-----------------------------------------------------------------------------

void GuiTimelineCtrl::drawDiamond(const Point2I& at, S32 r, const ColorI& fill, const ColorI& edge)
{
   GFXDrawUtil* draw = GFX->getDrawUtil();
   draw->setBitmapModulation(fill);
   draw->draw2DSquare(Point2F(at.x + 0.5f, at.y + 0.5f), r * 1.4142f, M_PI_F / 4.0f);
   draw->clearBitmapModulation();
   draw->drawLine(Point2I(at.x - r, at.y), Point2I(at.x, at.y - r), edge);
   draw->drawLine(Point2I(at.x, at.y - r), Point2I(at.x + r, at.y), edge);
   draw->drawLine(Point2I(at.x + r, at.y), Point2I(at.x, at.y + r), edge);
   draw->drawLine(Point2I(at.x, at.y + r), Point2I(at.x - r, at.y), edge);
}

void GuiTimelineCtrl::onRender(Point2I offset, const RectI& updateRect)
{
   GFXDrawUtil* draw = GFX->getDrawUtil();
   const RectI bounds(offset, getExtent());
   const RectI oldClip = GFX->getClipRect();
   GFont* font = mProfile ? (GFont*)mProfile->mFont : NULL;
   const S32 fontH = font ? font->getHeight() : 12;

   draw->drawRectFill(bounds, cBack);

   Vector<TimelineTrack*> tracks;
   gatherTracks(tracks);
   pruneSelection();
   mFirstRow = mClamp(mFirstRow, 0, getMax(0, tracks.size() - 1));

   const S32 areaX = offset.x + mLabelWidth;
   const S32 areaW = getWidth() - mLabelWidth;
   const S32 rowsTop = offset.y + mRulerHeight;
   const S32 bottom = offset.y + getHeight();

   // The rows' backgrounds and labels.
   Vector<Item> items;
   for (S32 r = mFirstRow; r < tracks.size(); r++)
   {
      const S32 y = rowsTop + (r - mFirstRow) * mRowHeight;
      if (y >= bottom)
         break;
      TimelineTrack* track = tracks[r];
      const bool selected = track == mSelectedTrack;
      const RectI rowRect(areaX, y, areaW, mRowHeight);
      draw->drawRectFill(rowRect, selected ? cRowSel : ((r & 1) ? cRowB : cRowA));
      draw->drawRectFill(RectI(offset.x, y, mLabelWidth, mRowHeight), selected ? cRowSel : cLabelBack);
      draw->drawLine(Point2I(offset.x, y + mRowHeight - 1), Point2I(offset.x + getWidth(), y + mRowHeight - 1), cGrid);

      const bool muted = dAtob(track->getDataField(StringTable->insert("mute"), NULL));
      if (font)
      {
         String label(track->getDataField(StringTable->insert("label"), NULL));
         if (label.isEmpty())
         {
            const char* kind = track->getDataField(StringTable->insert("kind"), NULL);
            SimObject* target = track->getTarget();
            String who = target && target->getName() ? String(target->getName()) :
               String(track->getDataField(StringTable->insert("target"), NULL));
            if (track->getKind() == TimelineTrack::KindField)
               who += String(".") + track->getDataField(StringTable->insert("field"), NULL);
            if (who.isEmpty())
               who = track->getKind() == TimelineTrack::KindCamera ? "the cutscene camera" : "(none)";
            label = String(kind) + ": " + who;
            if (track->getKind() == TimelineTrack::KindSub)
               label = "Sub-timelines";
            else if (track->getKind() == TimelineTrack::KindWait)
               label = "Waits";
            else if (track->getKind() == TimelineTrack::KindScript)
               label = "Script";
            else if (track->getKind() == TimelineTrack::KindScene && !track->getTarget())
               label = "Scene";
         }
         // Trim to the label column.
         const S32 room = mLabelWidth - 28;
         U32 n = label.length();
         while (n > 0 && (S32)font->getStrNWidth((const UTF8*)label.c_str(), n) > room)
            n--;
         draw->setBitmapModulation(muted ? cTextDim : cText);
         draw->drawTextN(font, Point2I(offset.x + 6, y + (mRowHeight - fontH) / 2), label.c_str(), n);
         draw->clearBitmapModulation();
      }
      // The mute box.
      const RectI muteBox(offset.x + mLabelWidth - 18, y + mRowHeight / 2 - 6, 12, 12);
      draw->drawRectFill(muteBox, muted ? ColorI(200, 90, 60, 255) : ColorI(60, 60, 64, 255), 1.0f, cEdge);
   }
   draw->drawLine(Point2I(areaX - 1, offset.y), Point2I(areaX - 1, bottom), cEdge);

   // The rows' contents, clipped to the area right of the labels.
   RectI area(areaX, offset.y, areaW, getHeight());
   if (area.intersect(oldClip))
   {
      GFX->setClipRect(area);

      const S32 length = mTimeline.isNull() ? 0 : mTimeline->getLength();

      // The loop region.
      if (mLoopStart >= 0 && mLoopEnd > mLoopStart)
      {
         const S32 lx0 = offset.x + timeToX(mLoopStart), lx1 = offset.x + timeToX(mLoopEnd);
         draw->drawRectFill(RectI(lx0, rowsTop, getMax(1, lx1 - lx0), bottom - rowsTop), ColorI(80, 120, 210, 25));
      }

      for (S32 r = mFirstRow; r < tracks.size(); r++)
      {
         const S32 y = rowsTop + (r - mFirstRow) * mRowHeight;
         if (y >= bottom)
            break;
         TimelineTrack* track = tracks[r];
         gatherItems(track, items);
         const S32 cy = y + mRowHeight / 2;
         // Clips under keys. Sub clips are violet (alongside ones darker),
         // waits orange with their condition beside them.
         const TimelineTrack::Kind kind = track->getKind();
         for (S32 i = 0; i < items.size(); i++)
         {
            if (!items[i].clip)
               continue;
            const S32 x0 = offset.x + timeToX(items[i].time);
            const S32 x1 = getMax(offset.x + timeToX(items[i].time + items[i].length), x0 + 6);
            const bool sel = isSelected(track, items[i].slot, true);
            const RectI block(x0, y + 3, x1 - x0, mRowHeight - 6);
            ColorI fill = cClip;
            if (kind == TimelineTrack::KindSub)
               fill = items[i].what.find(" (alongside)") != String::NPos ? cSubAlong : cSub;
            else if (kind == TimelineTrack::KindWait)
               fill = cWait;
            else if (kind == TimelineTrack::KindAnimation)
               fill = cAnim;
            else if (kind == TimelineTrack::KindPath)
               fill = cPath;
            else if (kind == TimelineTrack::KindScript)
               fill = cScript;
            draw->drawRectFill(block, sel ? cClipSel : fill, 1.0f, cEdge);
            if (!font)
               continue;
            const S32 textW = (S32)font->getStrWidth(items[i].what.c_str());
            if (textW + 6 < block.extent.x)
            {
               draw->setBitmapModulation(sel ? cEdge : cText);
               draw->drawText(font, Point2I(x0 + 3, y + (mRowHeight - fontH) / 2), items[i].what.c_str());
               draw->clearBitmapModulation();
            }
            else if (kind == TimelineTrack::KindWait || kind == TimelineTrack::KindSub || kind == TimelineTrack::KindScript ||
                     kind == TimelineTrack::KindAnimation || kind == TimelineTrack::KindPath)
            {
               draw->setBitmapModulation(sel ? cClipSel : cText);
               draw->drawText(font, Point2I(x1 + 3, y + (mRowHeight - fontH) / 2), items[i].what.c_str());
               draw->clearBitmapModulation();
            }
         }
         // Lines between keys, then the keys.
         S32 lastX = -100000;
         for (S32 i = 0; i < items.size(); i++)
         {
            if (items[i].clip)
               continue;
            const S32 x = offset.x + timeToX(items[i].time);
            if (lastX > -100000)
               draw->drawLine(Point2I(lastX, cy), Point2I(x, cy), ColorI(90, 110, 140, 255));
            lastX = x;
         }
         for (S32 i = 0; i < items.size(); i++)
         {
            if (items[i].clip)
               continue;
            const bool sel = isSelected(track, items[i].slot, false);
            drawDiamond(Point2I(offset.x + timeToX(items[i].time), cy), sel ? 6 : 5, sel ? cKeySel : cKey, cEdge);
         }
      }

      // The end of the timeline.
      if (length > 0)
      {
         const S32 ex = offset.x + timeToX(length);
         draw->drawLine(Point2I(ex, rowsTop), Point2I(ex, bottom), cEnd);
      }

      // The ruler.
      drawRuler(RectI(areaX, offset.y, areaW, mRulerHeight));

      // The box select.
      if (mDrag == DragBox)
      {
         const Point2I a = offset + mDragStart, b = offset + mDragNow;
         const RectI box(Point2I(getMin(a.x, b.x), getMin(a.y, b.y)), Point2I(mAbs(a.x - b.x), mAbs(a.y - b.y)));
         draw->drawRectFill(box, cBoxFill);
         draw->drawRect(box, cBox);
      }

      // The playhead.
      const S32 px = offset.x + timeToX(mPlayhead);
      draw->drawLine(Point2I(px, offset.y), Point2I(px, bottom), cPlayhead);
      draw->drawLine(Point2I(px + 1, offset.y), Point2I(px + 1, bottom), cPlayhead);
      draw->drawRectFill(RectI(px - 5, offset.y + mRulerHeight - 9, 12, 9), cPlayhead);

      GFX->setClipRect(oldClip);
   }

   // The top-left corner: the playhead's time.
   draw->drawRectFill(RectI(offset.x, offset.y, mLabelWidth, mRulerHeight), cRuler);
   if (font)
   {
      String text = String::ToString("%d ms", mPlayhead);
      if (!mTimeline.isNull())
         text += String::ToString(" / %d", mTimeline->getLength());
      draw->setBitmapModulation(cText);
      draw->drawText(font, Point2I(offset.x + 6, offset.y + (mRulerHeight - fontH) / 2), text.c_str());
      draw->clearBitmapModulation();
      if (tracks.empty())
      {
         draw->setBitmapModulation(cTextDim);
         draw->drawText(font, Point2I(areaX + 10, rowsTop + 8),
            mTimeline.isNull() ? "No timeline. Pick one or press New." : "No tracks. Select an object and press Add track.");
         draw->clearBitmapModulation();
      }
   }
   draw->drawRect(bounds, cEdge);

   renderChildControls(offset, updateRect);
}

void GuiTimelineCtrl::drawRuler(const RectI& r)
{
   GFXDrawUtil* draw = GFX->getDrawUtil();
   GFont* font = mProfile ? (GFont*)mProfile->mFont : NULL;
   draw->drawRectFill(r, cRuler);

   // The loop region on the ruler.
   const S32 ox = r.point.x - mLabelWidth;
   if (mLoopStart >= 0 && mLoopEnd > mLoopStart)
   {
      const S32 lx0 = ox + timeToX(mLoopStart), lx1 = ox + timeToX(mLoopEnd);
      draw->drawRectFill(RectI(lx0, r.point.y, getMax(1, lx1 - lx0), r.extent.y), cLoop);
      draw->drawLine(Point2I(lx0, r.point.y), Point2I(lx0, r.point.y + r.extent.y), cLoopEdge);
      draw->drawLine(Point2I(lx1, r.point.y), Point2I(lx1, r.point.y + r.extent.y), cLoopEdge);
   }

   // A step that leaves room for labels.
   static const S32 steps[] = { 10, 20, 50, 100, 200, 250, 500, 1000, 2000, 5000, 10000, 15000, 30000, 60000, 120000, 300000, 600000 };
   S32 step = steps[0];
   for (U32 i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
   {
      step = steps[i];
      if (step / mMsPerPixel >= 70.0f)
         break;
   }
   const S32 minor = step / 5;
   const S32 t0 = xToTime(mLabelWidth);
   const S32 t1 = xToTime(mLabelWidth + r.extent.x);
   const S32 bottom = r.point.y + r.extent.y - 1;

   if (minor > 0 && minor / mMsPerPixel >= 6.0f)
      for (S32 t = getMax(0, (t0 / minor) * minor); t <= t1; t += minor)
      {
         const S32 x = ox + timeToX(t);
         draw->drawLine(Point2I(x, bottom - 4), Point2I(x, bottom), cMinor);
      }
   for (S32 t = getMax(0, (t0 / step) * step); t <= t1; t += step)
   {
      const S32 x = ox + timeToX(t);
      draw->drawLine(Point2I(x, bottom - 10), Point2I(x, bottom), cTick);
      if (font)
      {
         draw->setBitmapModulation(cTick);
         draw->drawText(font, Point2I(x + 3, r.point.y + 1), timeLabel(t).c_str());
         draw->clearBitmapModulation();
      }
   }
   draw->drawLine(Point2I(r.point.x, bottom), Point2I(r.point.x + r.extent.x, bottom), cEdge);
}

//-----------------------------------------------------------------------------
// Script
//-----------------------------------------------------------------------------

namespace
{
   TimelineTrack* findTrack(const char* name)
   {
      return dynamic_cast<TimelineTrack*>(Sim::findObject(name));
   }
}

DefineEngineMethod(GuiTimelineCtrl, setTimeline, void, (const char* timeline), ,
   "Show a timeline; \"\" or 0 for none.\n")
{
   object->setTimeline(dynamic_cast<Timeline*>(Sim::findObject(timeline)));
}

DefineEngineMethod(GuiTimelineCtrl, getTimeline, S32, (), , "The timeline shown, or 0.\n")
{
   Timeline* timeline = object->getTimeline();
   return timeline ? timeline->getId() : 0;
}

DefineEngineMethod(GuiTimelineCtrl, setPlayhead, void, (S32 ms), , "Move the playhead (only the drawing).\n")
{
   object->setPlayhead(ms);
}

DefineEngineMethod(GuiTimelineCtrl, getPlayhead, S32, (), , "The playhead's time in ms.\n")
{
   return object->getPlayhead();
}

DefineEngineMethod(GuiTimelineCtrl, getSelection, String, (), ,
   "The selected keys and clips: tab-separated \"track slot kind\", kind being key or clip.\n")
{
   return object->getSelection();
}

DefineEngineMethod(GuiTimelineCtrl, clearSelection, void, (), , "Select no keys or clips.\n")
{
   object->clearSelection();
}

DefineEngineMethod(GuiTimelineCtrl, selectItem, bool, (const char* track, S32 slot, const char* kind, bool add), (false),
   "Select a key or clip; add keeps the rest of the selection. False if there's no such item.\n")
{
   return object->selectItem(findTrack(track), slot, dStricmp(kind, "clip") == 0, add);
}

DefineEngineMethod(GuiTimelineCtrl, getSelectedTrack, S32, (), , "The picked track, or 0.\n")
{
   TimelineTrack* track = object->getSelectedTrack();
   return track ? track->getId() : 0;
}

DefineEngineMethod(GuiTimelineCtrl, setSelectedTrack, void, (const char* track), , "Pick a track.\n")
{
   object->setSelectedTrack(findTrack(track));
}

DefineEngineMethod(GuiTimelineCtrl, refresh, void, (), ,
   "Drop selected items that no longer exist; call after editing keys from script.\n")
{
   object->setTimeline(object->getTimeline());
   object->getSelection();
}

DefineEngineMethod(GuiTimelineCtrl, fitView, void, (), , "Zoom to show the whole timeline.\n")
{
   object->fitView();
}

DefineEngineMethod(GuiTimelineCtrl, moveSelection, void, (S32 deltaMs, bool copy), (false),
   "Move the selected keys and clips in time as a drag does, snapped (copy as an Alt-drag does), "
   "calling onKeysMoved.\n")
{
   object->moveSelection(deltaMs, copy);
}

DefineEngineMethod(GuiTimelineCtrl, nextSlot, S32, (const char* track, const char* kind), ,
   "The first free key or clip number on a track after its last.\n")
{
   TimelineTrack* t = findTrack(track);
   return t ? GuiTimelineCtrl::nextSlot(t, dStricmp(kind, "clip") == 0) : 0;
}

DefineEngineMethod(GuiTimelineCtrl, slotAt, S32, (const char* track, const char* kind, S32 ms), ,
   "The number of a track's key or clip at a time, or -1.\n")
{
   TimelineTrack* t = findTrack(track);
   return t ? GuiTimelineCtrl::slotAt(t, dStricmp(kind, "clip") == 0, ms) : -1;
}

DefineEngineMethod(GuiTimelineCtrl, previewTime, void, (S32 ms), ,
   "Set the timeline's targets to their values at a time, first remembering how they were. Clips don't fire.\n")
{
   object->previewTime(ms);
}

DefineEngineMethod(GuiTimelineCtrl, endPreview, void, (), ,
   "Put everything a preview moved back as it was.\n")
{
   object->endPreview();
}

DefineEngineMethod(GuiTimelineCtrl, isPreviewing, bool, (), , "Whether a preview has moved things.\n")
{
   return object->isPreviewing();
}
