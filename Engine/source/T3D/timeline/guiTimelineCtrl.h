//-----------------------------------------------------------------------------
// The timeline panel's drawing and mouse control: a ruler, one row per track
// of a Timeline, keys as diamonds, clips as blocks, a playhead and a loop
// region. See DESIGN.md section 7 next to this file.
//-----------------------------------------------------------------------------

#ifndef _GUITIMELINECTRL_H_
#define _GUITIMELINECTRL_H_

#ifndef _GUICONTROL_H_
#include "gui/core/guiControl.h"
#endif
#ifndef _TIMELINE_H_
#include "T3D/timeline/timeline.h"
#endif

/// Draws a bound Timeline and edits its keys and clips in time. Keys and
/// clips are the tracks' key<n> and clip<n> dynamic fields; an item is named
/// by its track, its slot number n and whether it's a key or a clip.
class GuiTimelineCtrl : public GuiControl
{
   typedef GuiControl Parent;

public:
   struct Item
   {
      S32 slot;
      bool clip;
      S32 time;
      S32 length;
      String what;
   };

   struct Sel
   {
      SimObjectPtr<TimelineTrack> track;
      S32 slot;
      bool clip;
   };

protected:
   // Fields.
   S32 mLabelWidth;
   S32 mRowHeight;
   S32 mRulerHeight;
   S32 mSnapMs;
   S32 mLoopStart;
   S32 mLoopEnd;
   F32 mMsPerPixel;
   F32 mViewStart;

   SimObjectPtr<Timeline> mTimeline;
   SimObjectPtr<TimelineTrack> mSelectedTrack;
   S32 mPlayhead;
   S32 mFirstRow;
   Vector<Sel> mSelection;

   enum DragMode
   {
      DragNone,
      DragScrub,
      DragItems,
      DragBox,
      DragPan,
      DragLoop
   };
   DragMode mDrag;
   Point2I mDragStart;
   Point2I mDragNow;
   S32 mDragDelta;
   bool mDragCopy;
   bool mDragAdd;
   F32 mPanStart;
   Vector<String> mDragOld;   ///< the selection's field values when the drag began

   /// Objects a preview has moved, with their values from before it.
   struct Snapshot
   {
      SimObjectPtr<SimObject> object;
      bool hasTransform;
      MatrixF transform;
      Point3F scale;
      Vector<StringTableEntry> fields;
      Vector<String> values;
      bool nested;    ///< set by a sub-timeline's preview: put back before each preview
      bool hasAnim;   ///< a shape's animation threads, saved by TimelineTrack::saveAnimation
      String anim;
   };
   Vector<Snapshot> mSnapshots;
   Vector<SimObjectPtr<TimelineTrack> > mPreviewTracks;   ///< Animation and Path tracks a preview has run
   bool mPreviewing;

   void gatherTracks(Vector<TimelineTrack*>& out);
   static void gatherItems(TimelineTrack* track, Vector<Item>& out);
   static StringTableEntry slotName(bool clip, S32 slot);

   RectI trackArea();
   S32 timeToX(S32 ms);
   S32 xToTime(S32 x);
   S32 snap(S32 ms);
   S32 rowAt(S32 y);
   bool hitItem(const Point2I& local, Sel& out);
   bool isSelected(TimelineTrack* track, S32 slot, bool clip);
   void select(TimelineTrack* track, S32 slot, bool clip, bool add);
   void pruneSelection();
   void scrubTo(S32 x);

   void beginMove(bool copy);
   void applyMove(S32 delta);
   void finishMove();

   void snapshot(SimObject* object, TimelineTrack* track, bool nested = false);
   void snapshotField(SimObject* object, StringTableEntry field);
   void addPreviewTrack(TimelineTrack* track);
   static void restore(Snapshot& snap);

   void drawDiamond(const Point2I& at, S32 r, const ColorI& fill, const ColorI& edge);
   void drawRuler(const RectI& r);

public:
   GuiTimelineCtrl();
   DECLARE_CONOBJECT(GuiTimelineCtrl);
   DECLARE_CATEGORY("Gui Editor");
   DECLARE_DESCRIPTION("Draws a Timeline's tracks, keys and clips and edits them in time.");

   DECLARE_CALLBACK(void, onScrub, (S32 ms));
   DECLARE_CALLBACK(void, onSelectionChanged, ());
   DECLARE_CALLBACK(void, onTrackSelected, (S32 track));
   DECLARE_CALLBACK(void, onKeysMoved, (const char* changes, bool copied));
   DECLARE_CALLBACK(void, onItemOpened, (S32 track, S32 slot, const char* kind));
   DECLARE_CALLBACK(void, onLoopChanged, (S32 start, S32 end));
   DECLARE_CALLBACK(void, onMuteClicked, (S32 track));
   DECLARE_CALLBACK(void, onDeleteSelection, ());

   static void initPersistFields();

   void onRender(Point2I offset, const RectI& updateRect) override;
   void onMouseDown(const GuiEvent& event) override;
   void onMouseDragged(const GuiEvent& event) override;
   void onMouseUp(const GuiEvent& event) override;
   void onRightMouseDown(const GuiEvent& event) override;
   void onRightMouseDragged(const GuiEvent& event) override;
   void onRightMouseUp(const GuiEvent& event) override;
   bool onMouseWheelUp(const GuiEvent& event) override;
   bool onMouseWheelDown(const GuiEvent& event) override;
   bool onKeyDown(const GuiEvent& event) override;

   void setTimeline(Timeline* timeline);
   Timeline* getTimeline() { return mTimeline; }
   void setPlayhead(S32 ms) { mPlayhead = getMax(0, ms); }
   S32 getPlayhead() const { return mPlayhead; }
   String getSelection();
   void clearSelection() { mSelection.clear(); }
   bool selectItem(TimelineTrack* track, S32 slot, bool clip, bool add);
   void setSelectedTrack(TimelineTrack* track) { mSelectedTrack = track; }
   TimelineTrack* getSelectedTrack() { return mSelectedTrack; }
   void fitView();
   void zoom(F32 factor, S32 aroundX);

   /// Move the selection in time as a drag does, and report it.
   void moveSelection(S32 deltaMs, bool copy);

   static S32 nextSlot(TimelineTrack* track, bool clip);
   static S32 slotAt(TimelineTrack* track, bool clip, S32 ms);

   /// Previewing: the timeline's targets are set to their values at a time,
   /// and put back as they were when the preview ends.
   void previewTime(S32 ms);
   void endPreview();
   bool isPreviewing() const { return mPreviewing; }
};

#endif
