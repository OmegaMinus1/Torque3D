//-----------------------------------------------------------------------------
// Copyright (c) 2026 Torque3D contributors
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

// The World Editor's bubble view. While the selection is dragged with the gizmo, a small second view
// pops up in a corner of the editor, the way a phone shows a magnifier above the finger that hides the
// text cursor: one view to work in, and the depth the main view can't show seen side on, without a
// four-view layout.
//
// - When: while the gizmo moves, rotates or scales the selection (bubbleKeep: while anything is
//   selected). It pops in and shrinks away when let go.
// - Where: the corner clear of the mouse and of what is dragged; it hops when either comes under it.
// - The angle: orthographic, along the world axis most across the main view, a side view by choice;
//   never along the axis being dragged, which would hide the move; a ring being turned is seen face on.
//   Framed on the selection, it cuts away what is more than a few frames in front of it.
// - Lining up: where the selection's edges or centre line up with a neighbour's (or its bottom with the
//   terrain), an amber line runs across the bubble and the closest match is named. A move snaps into
//   line when within a few of the bubble's pixels.

#include "platform/platform.h"
#include "gui/worldEditor/worldEditor.h"
#include "gui/worldEditor/gizmo.h"
#include "gui/worldEditor/worldEditorSelection.h"
#include "gui/core/guiCanvas.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxDrawUtil.h"
#include "gfx/gfxDebugEvent.h"
#include "gfx/gfxTransformSaver.h"
#include "gfx/gfxVertexBuffer.h"
#include "gfx/gFont.h"
#include "scene/sceneManager.h"
#include "scene/sceneContainer.h"
#include "collision/collision.h"
#include "T3D/objectTypes.h"
#include "lighting/shadowMap/shadowMapPass.h"

namespace
{
   const S32 kMargin = 14;           // pixels from the editor's edge
   const F32 kSnapPixels = 8.0f;     // a move snaps into line within this many of the bubble's pixels
   const F32 kAlignPixels = 4.0f;    // what counts as lined up, drawn and named
   const F32 kDepthFrames = 4.0f;    // how far in front of the selection it sees, and neighbours count

   Point3F worldAxis(S32 i) { return Point3F(i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f); }

   // The world axis v lies most along.
   S32 axisIndex(const Point3F &v)
   {
      const Point3F a(mFabs(v.x), mFabs(v.y), mFabs(v.z));
      if (a.x >= a.y && a.x >= a.z)
         return 0;
      return a.y >= a.z ? 1 : 2;
   }

   ColorI axisColour(S32 i, F32 bright = 1.0f)
   {
      static const LinearColorF c[3] = { LinearColorF(0.95f, 0.25f, 0.2f), LinearColorF(0.3f, 0.9f, 0.3f), LinearColorF(0.25f, 0.5f, 1.0f) };
      const LinearColorF &k = c[mClamp(i, 0, 2)];
      return ColorI(U8(k.red * bright * 255), U8(k.green * bright * 255), U8(k.blue * bright * 255), 255);
   }

   // part 0 low, 1 centre, 2 high, along world axis k
   String edgeName(S32 k, S32 part)
   {
      if (part == 1)
         return "centre";
      if (k == 2)
         return part == 0 ? "bottom" : "top";
      return String::ToString("%s%c side", part == 0 ? "-" : "+", "XYZ"[k]);
   }

   String objectName(SceneObject *obj)
   {
      if (obj->getName() && obj->getName()[0])
         return obj->getName();
      return String::ToString("%s %d", obj->getClassName(), obj->getId());
   }

   F32 smoothStep(F32 t) { return t * t * (3.0f - 2.0f * t); }
}

//-----------------------------------------------------------------------------

bool WorldEditor::bubbleDragging()
{
   return mMouseDown && mMouseDragged && mUsingAxisGizmo && !mDragSelect;
}

bool WorldEditor::bubbleSubject(Box3F &box)
{
   if (!mBubbleOn || mDisplayType != DisplayTypePerspective || !mSelected || !mSelected->size())
      return false;
   if (!bubbleDragging() && !mBubbleKeep)
      return false;
   if (mSelected->containsGlobalBounds())
      return false;
   box = mSelected->getBoxBounds();
   if (!box.isValidBox() || box.len() < 0.001f)
   {
      const Point3F c = getSelectionCentroid();
      box.set(c - Point3F(0.5f), c + Point3F(0.5f));
   }
   return true;
}

VectorF WorldEditor::bubbleDragAxis()
{
   if (!bubbleDragging() || mGizmoProfile->mode == RotateMode)
      return VectorF::Zero;
   const S32 sel = mGizmo->getSelection();
   if (sel < Gizmo::Axis_X || sel > Gizmo::Axis_Z)
      return VectorF::Zero;
   VectorF axis = mGizmo->getTransform().getColumn3F(sel);
   axis.normalizeSafe();
   return axis;
}

// Which world axis the bubble looks along (and which way), and its up. A side axis wins over the top view
// by a margin; the axis in use stays unless another is clearly better, so it doesn't flicker as the
// camera turns.
void WorldEditor::bubbleAim()
{
   const MatrixF &cam = mLastCameraQuery.cameraMatrix;
   const Point3F fwd = cam.getForwardVector(), right = cam.getRightVector(), camUp = cam.getUpVector();
   const VectorF drag = bubbleDragAxis();
   const S32 sel = mGizmo->getSelection();
   const bool turning = bubbleDragging() && mGizmoProfile->mode == RotateMode && sel >= Gizmo::Axis_X && sel <= Gizmo::Axis_Z;

   S32 best = -1;
   if (turning)
      best = axisIndex(mGizmo->getTransform().getColumn3F(sel));   // the ring face on
   else
   {
      F32 bestScore = F32_MAX, curScore = F32_MAX;
      for (S32 i = 0; i < 3; i++)
      {
         if (mFabs(mDot(drag, worldAxis(i))) >= 0.7f)                 // never straight down the dragged axis
            continue;
         F32 score = mFabs(mDot(fwd, worldAxis(i)));
         if (i == 2)
            score += 0.3f;                                             // side views first
         if (score < bestScore)
         {
            bestScore = score;
            best = i;
         }
         if (i == mBubbleAxis)
            curScore = score;
      }
      if (mBubbleAxis >= 0 && curScore < bestScore + 0.15f)
         best = mBubbleAxis;
      if (best < 0)
         best = 0;
   }

   Point3F d = worldAxis(best);
   if (best == 2)
   {
      // Up and down: a top view, unless the camera clearly looks up (a bottom view is rarely wanted).
      if (best == mBubbleAxis)
         d = mBubbleLook.z > 0.0f ? (fwd.z < 0.2f ? Point3F(0, 0, -1) : Point3F(0, 0, 1)) : (fwd.z > 0.4f ? Point3F(0, 0, 1) : Point3F(0, 0, -1));
      else
         d = fwd.z > 0.3f ? Point3F(0, 0, 1) : Point3F(0, 0, -1);
   }
   else if (best == mBubbleAxis)
   {
      // The same axis: keep its way unless clearly against the camera.
      if (mDot(mBubbleLook, d) < 0.0f)
         d = -d;
      if (mDot(d, fwd) < -0.3f)
         d = -d;
   }
   else
   {
      // A new axis: the way the camera looks, or to its right.
      if (mDot(d, fwd) < -0.01f)
         d = -d;
      if (mFabs(mDot(d, fwd)) <= 0.01f && mDot(d, right) < 0.0f)
         d = -d;
   }
   mBubbleAxis = best;
   mBubbleLook = d;

   if (best == 2)
   {
      // Top or bottom: the camera's forward is up in it.
      Point3F h(fwd.x, fwd.y, 0.0f);
      if (h.len() < 0.05f)
         h.set(camUp.x, camUp.y, 0.0f);
      if (h.len() < 0.05f)
         h.set(0.0f, 1.0f, 0.0f);
      mBubbleUp = mFabs(h.x) > mFabs(h.y) ? Point3F(mSign(h.x), 0, 0) : Point3F(0, mSign(h.y), 0);
   }
   else
      mBubbleUp.set(0.0f, 0.0f, 1.0f);

   const bool positive = d.x + d.y + d.z > 0.0f;
   if (best == 2)
      mBubbleLabel = d.z < 0.0f ? "top view" : "bottom view";
   else
      mBubbleLabel = "side view";
   mBubbleLabel += String::ToString(", looking along %c%c", positive ? '+' : '-', "XYZ"[best]);
   if (turning)
      mBubbleLabel += " (the ring face on)";
}

// The corner of the editor that covers neither the mouse nor what is dragged: chosen when it pops up,
// changed only when one of them comes under it. It grows from that corner as it pops in.
void WorldEditor::bubblePlace(const RectI &ctrlRect)
{
   F32 fullH = ctrlRect.extent.y * mClampF(mBubbleSize, 0.2f, 0.6f);
   F32 fullW = fullH * 4.0f / 3.0f;
   if (fullW > ctrlRect.extent.x * 0.5f)
   {
      fullW = ctrlRect.extent.x * 0.5f;
      fullH = fullW * 0.75f;
   }

   GuiCanvas *canvas = getRoot();
   const Point2F m = canvas ? Point2F(canvas->getCursorPos().x, canvas->getCursorPos().y) : Point2F(-1e6f, -1e6f);
   Point3F t3;
   const Point2F t = project(mBubbleCentre, &t3) ? Point2F(t3.x, t3.y) : Point2F(-1e6f, -1e6f);

   // Controls drawn over the editor (small toolbars and palettes): a corner under one is avoided.
   auto covered = [&](F32 x, F32 y) -> bool
   {
      const RectI r = RectI(S32(x), S32(y), S32(fullW), S32(fullH));
      for (U32 i = 0; i < mBubbleCovers.size(); i++)
         if (mBubbleCovers[i].overlaps(r))
            return true;
      return false;
   };

   auto cost = [&](S32 corner) -> F32
   {
      const F32 x = (corner & 1) ? ctrlRect.point.x + ctrlRect.extent.x - kMargin - fullW : ctrlRect.point.x + kMargin;
      const F32 y = (corner & 2) ? ctrlRect.point.y + ctrlRect.extent.y - kMargin - fullH : ctrlRect.point.y + kMargin;
      const Point2F c(x + fullW * 0.5f, y + fullH * 0.5f);
      F32 k = -((c - m).len() + (c - t).len());                       // far from both is best
      if (m.x > x - 30 && m.x < x + fullW + 30 && m.y > y - 30 && m.y < y + fullH + 30)
         k += 100000.0f;
      if (t.x > x - 30 && t.x < x + fullW + 30 && t.y > y - 30 && t.y < y + fullH + 30)
         k += 50000.0f;
      if (covered(x, y))
         k += 20000.0f;
      return k;
   };

   const S32 corner = (mBubbleRight ? 1 : 0) + (mBubbleBottom ? 2 : 0);
   if (!mBubbleWasUp || cost(corner) > 0.0f)
   {
      S32 best = 0;
      for (S32 k = 1; k < 4; k++)
         if (cost(k) < cost(best))
            best = k;
      mBubbleRight = (best & 1) != 0;
      mBubbleBottom = (best & 2) != 0;
   }

   const F32 s = smoothStep(mBubbleShow);                              // a pop, not a slide
   const S32 w = getMax(S32(fullW * s), 2), h = getMax(S32(fullH * s), 2);
   mBubbleRect.extent.set(w, h);
   mBubbleRect.point.x = mBubbleRight ? ctrlRect.point.x + ctrlRect.extent.x - kMargin - w : ctrlRect.point.x + kMargin;
   mBubbleRect.point.y = mBubbleBottom ? ctrlRect.point.y + ctrlRect.extent.y - kMargin - h : ctrlRect.point.y + kMargin;
}

// A world point in the bubble, in canvas pixels.
Point2F WorldEditor::bubbleToScreen(const Point3F &p) const
{
   const Point3F right = mCross(mBubbleLook, mBubbleUp);
   const F32 w = mBubbleRect.extent.x, h = mBubbleRect.extent.y;
   const F32 halfW = mBubbleHalf * w / h;
   const Point3F d = p - mBubbleCentre;
   return Point2F(mBubbleRect.point.x + w * 0.5f + mDot(d, right) / halfW * w * 0.5f,
      mBubbleRect.point.y + h * 0.5f - mDot(d, mBubbleUp) / mBubbleHalf * h * 0.5f);
}

// Along world axis k: the selection's low edge, centre and high edge against every neighbour's in the
// bubble's frame, and its bottom against the terrain under it. Each pair within tolerance is a match.
void WorldEditor::bubbleMatches(const Box3F &box, S32 k, F32 tolerance, Vector<BubbleMatch> &out)
{
   out.clear();
   SceneObject *first = dynamic_cast<SceneObject*>((*mSelected)[0]);
   SceneContainer *container = first ? first->getContainer() : NULL;
   if (!container)
      return;

   const F32 mine[3] = { box.minExtents[k], (box.minExtents[k] + box.maxExtents[k]) * 0.5f, box.maxExtents[k] };

   // Neighbours: what is in the bubble's frame, not too far in front of or behind the selection.
   const Point3F right = mCross(mBubbleLook, mBubbleUp);
   const F32 halfW = mBubbleHalf * mBubbleRect.extent.x / getMax(mBubbleRect.extent.y, 1);
   Point3F ext;
   for (S32 i = 0; i < 3; i++)
      ext[i] = mFabs(right[i]) * halfW + mFabs(mBubbleUp[i]) * mBubbleHalf + mFabs(mBubbleLook[i]) * mBubbleHalf * kDepthFrames;
   Vector<SceneObject*> found;
   container->findObjectList(Box3F(mBubbleCentre - ext, mBubbleCentre + ext),
      StaticShapeObjectType | StaticObjectType | ShapeBaseObjectType | ItemObjectType, &found);

   for (U32 j = 0; j < found.size(); j++)
   {
      SceneObject *obj = found[j];
      if (obj->getTypeMask() & (TerrainObjectType | WaterObjectType | EnvironmentObjectType | CameraObjectType))
         continue;
      if (obj->isGlobalBounds() || mSelected->objInSet(obj) || obj == getControlObject())
         continue;
      const Box3F &ob = obj->getWorldBox();
      const F32 theirs[3] = { ob.minExtents[k], (ob.minExtents[k] + ob.maxExtents[k]) * 0.5f, ob.maxExtents[k] };
      for (S32 a = 0; a < 3; a++)
         for (S32 b = 0; b < 3; b++)
         {
            const F32 shift = theirs[b] - mine[a];
            if (mFabs(shift) >= tolerance || out.size() >= 30)
               continue;
            BubbleMatch m;
            m.axis = k;
            m.value = theirs[b];
            m.shift = shift;
            m.gap = mFabs(shift);
            m.text = edgeName(k, a) + " = " + objectName(obj) + "'s " + edgeName(k, b);
            out.push_back(m);
         }
   }

   // The terrain under the selection, for its bottom.
   if (k == 2)
   {
      const Point3F c = box.getCenter();
      RayInfo ri;
      if (container->castRay(Point3F(c.x, c.y, box.maxExtents.z + mBubbleHalf), Point3F(c.x, c.y, box.minExtents.z - mBubbleHalf * kDepthFrames),
         TerrainObjectType, &ri))
      {
         const F32 shift = ri.point.z - mine[0];
         if (mFabs(shift) < tolerance)
         {
            BubbleMatch m;
            m.axis = 2;
            m.value = ri.point.z;
            m.shift = shift;
            m.gap = mFabs(shift) + tolerance * 0.9f;                    // named only when nothing else lines up
            m.text = "on the terrain";
            out.push_back(m);
         }
      }
   }
}

// After a gizmo move: along each of the bubble's two directions the drag moves along (a world aligned
// axis, or a plane), the nearest edge or centre within a few of the bubble's pixels pulls the selection
// into line, so what the bubble shows lining up really does.
void WorldEditor::bubbleSnapSelection()
{
   if (!mBubbleOn || !mBubbleSnap || !mBubbleWasUp || mBubbleShow < 1.0f || mBubbleAxis < 0)
      return;
   if (!bubbleDragging() || !mSelected || !mSelected->size() || mSelected->containsGlobalBounds())
      return;

   // What the drag may move along, in world axes.
   const S32 sel = mGizmo->getSelection();
   const MatrixF &gt = mGizmo->getTransform();
   bool movable[3] = { false, false, false };
   auto allow = [&](S32 column)
   {
      VectorF v = gt.getColumn3F(column);
      v.normalizeSafe();
      const S32 i = axisIndex(v);
      if (mFabs(v[i]) > 0.999f)
         movable[i] = true;
   };
   if (sel >= Gizmo::Axis_X && sel <= Gizmo::Axis_Z)
      allow(sel);
   else if (sel == Gizmo::Plane_XY) { allow(0); allow(1); }
   else if (sel == Gizmo::Plane_XZ) { allow(0); allow(2); }
   else if (sel == Gizmo::Plane_YZ) { allow(1); allow(2); }
   else
      return;

   const Box3F box = mSelected->getBoxBounds();
   const F32 tolerance = kSnapPixels * 2.0f * mBubbleHalf / getMax(mBubbleRect.extent.y, 1);
   const S32 dirs[2] = { axisIndex(mCross(mBubbleLook, mBubbleUp)), axisIndex(mBubbleUp) };
   Point3F delta(0, 0, 0);
   Vector<BubbleMatch> matches;
   for (S32 d = 0; d < 2; d++)
   {
      const S32 k = dirs[d];
      if (!movable[k])
         continue;
      bubbleMatches(box, k, tolerance, matches);
      F32 bestGap = tolerance;
      for (U32 i = 0; i < matches.size(); i++)
         if (mFabs(matches[i].shift) < bestGap)
         {
            bestGap = mFabs(matches[i].shift);
            delta[k] = matches[i].shift;
         }
   }
   if (!delta.isZero())
      mSelected->offset(delta);
}

//-----------------------------------------------------------------------------

void WorldEditor::onRender(Point2I offset, const RectI &updateRect)
{
   Parent::onRender(offset, updateRect);
   bubbleRender(bubbleClearRect(RectI(offset, getExtent())), updateRect);
}

// The part of the editor no other control is drawn over. The editor usually fills the window, with
// docked panels, toolbars and a status bar on top of it: a tall panel cuts the clear part's side off, a
// wide bar its top or bottom, and anything smaller is left in mBubbleCovers for bubblePlace to avoid.
RectI WorldEditor::bubbleClearRect(const RectI &ctrlRect)
{
   mBubbleCovers.clear();
   S32 left = ctrlRect.point.x, top = ctrlRect.point.y;
   S32 right = left + ctrlRect.extent.x, bottom = top + ctrlRect.extent.y;
   const Point2I centre = ctrlRect.point + ctrlRect.extent / 2;

   GuiControl *branch = this;
   for (GuiControl *parent = getParent(); parent; branch = parent, parent = parent->getParent())
   {
      // Only what is drawn after the editor's branch is on top of it.
      bool after = false;
      for (SimSet::iterator i = parent->begin(); i != parent->end(); i++)
      {
         GuiControl *c = static_cast<GuiControl*>(*i);
         if (c == branch)
         {
            after = true;
            continue;
         }
         if (!after || !c->isVisible() || !c->isAwake())
            continue;
         const RectI r(c->localToGlobalCoord(Point2I(0, 0)), c->getExtent());
         if (!r.overlaps(ctrlRect))
            continue;
         if (r.extent.x >= ctrlRect.extent.x * 0.9f && r.extent.y >= ctrlRect.extent.y * 0.9f)
            continue;                                                  // (a full window layer, not a panel)
         const Point2I rc = r.point + r.extent / 2;
         if (r.extent.y >= ctrlRect.extent.y * 0.5f)
         {
            if (rc.x > centre.x)
               right = getMin(right, r.point.x);
            else
               left = getMax(left, r.point.x + r.extent.x);
         }
         else if (r.extent.x >= ctrlRect.extent.x * 0.5f)
         {
            if (rc.y > centre.y)
               bottom = getMin(bottom, r.point.y);
            else
               top = getMax(top, r.point.y + r.extent.y);
         }
         else
            mBubbleCovers.push_back(r);
      }
   }
   if (right - left < ctrlRect.extent.x / 4 || bottom - top < ctrlRect.extent.y / 4)
      return ctrlRect;
   return RectI(left, top, right - left, bottom - top);
}

void WorldEditor::bubbleRender(const RectI &ctrlRect, const RectI &updateRect)
{
   const U32 now = Platform::getRealMilliseconds();
   const F32 dt = mBubbleLastTime ? mClampF((now - mBubbleLastTime) / 1000.0f, 0.0f, 0.1f) : 0.0f;
   mBubbleLastTime = now;

   Box3F box;
   const bool up = bubbleSubject(box);
   if (up)
   {
      mBubbleShow = getMin(mBubbleShow + dt * 7.0f, 1.0f);
      mBubbleCentre = box.getCenter();
      mBubbleHalf = getMax(box.len() * 0.5f * 1.6f, 2.5f);           // the selection, and a little round it
      bubbleAim();
   }
   else
      mBubbleShow = getMax(mBubbleShow - dt * 6.0f, 0.0f);
   if (mBubbleShow <= 0.0f || mBubbleAxis < 0)
   {
      mBubbleWasUp = false;
      mBubbleAxis = -1;
      return;
   }
   bubblePlace(ctrlRect);
   mBubbleWasUp = true;

   GFXDEBUGEVENT_SCOPE(WorldEditor_Bubble, ColorI::WHITE);

   // Rendered at full size and drawn stretched while it pops, so its target isn't remade every frame.
   F32 fullH = ctrlRect.extent.y * mClampF(mBubbleSize, 0.2f, 0.6f);
   F32 fullW = fullH * 4.0f / 3.0f;
   if (fullW > ctrlRect.extent.x * 0.5f)
   {
      fullW = ctrlRect.extent.x * 0.5f;
      fullH = fullW * 0.75f;
   }
   const Point2I size(getMax(S32(fullW), 16), getMax(S32(fullH), 16));
   if (mBubbleTex.isNull() || mBubbleTex.getWidth() != size.x || mBubbleTex.getHeight() != size.y)
   {
      mBubbleTex.set(size.x, size.y, GFXFormatR8G8B8A8, &GFXRenderTargetSRGBProfile, avar("%s() - bubble view", __FUNCTION__), 1, 0);
      mBubbleDepth.set(size.x, size.y, GFXFormatD24S8, &GFXZTargetProfile, avar("%s() - bubble view depth", __FUNCTION__), 1, 0);
      mBubbleTarget = GFX->allocRenderToTextureTarget();
      mBubbleTarget->attachTexture(GFXTextureTarget::DepthStencil, mBubbleDepth);
      mBubbleTarget->attachTexture(GFXTextureTarget::Color0, mBubbleTex);
   }

   // The bubble's camera: orthographic along mBubbleLook, framing mBubbleHalf metres above and below the
   // selection, cutting away what is more than a few frames in front of it.
   const F32 halfW = mBubbleHalf * F32(size.x) / F32(size.y);
   const F32 back = mBubbleHalf * kDepthFrames;
   MatrixF cam(true);
   cam.setColumn(0, mCross(mBubbleLook, mBubbleUp));
   cam.setColumn(1, mBubbleLook);
   cam.setColumn(2, mBubbleUp);
   cam.setPosition(mBubbleCentre - mBubbleLook * back);
   const F32 nearPlane = 0.01f;
   const F32 farPlane = getMax(gClientSceneGraph->getVisibleDistance(), back * 2.0f);

   // What the main view's render left for picking and the gizmo, put back after.
   const CameraQuery savedQuery = mLastCameraQuery;
   const MatrixF savedModelview = mSaveModelview, savedProjection = mSaveProjection;
   const RectI savedViewport = mSaveViewport;
   const Frustum savedFrustum = mSaveFrustum;
   const Point2F savedScale = mSaveWorldToScreenScale;
   const F32 savedOrthoW = mOrthoWidth, savedOrthoH = mOrthoHeight, savedReflect = mReflectPriority;
   const S32 savedDisplay = mDisplayType;

   mLastCameraQuery.cameraMatrix = cam;
   mLastCameraQuery.headMatrix = cam;
   mLastCameraQuery.ortho = true;
   mLastCameraQuery.fov = mBubbleHalf;                               // (an ortho query's half height)
   mLastCameraQuery.nearPlane = nearPlane;
   mLastCameraQuery.farPlane = farPlane;
   mReflectPriority = 0.0f;
   mDisplayType = DisplayTypeFront;                                  // the editor's ortho render: no fog, no lighting passes
   mExtraViewPass = true;

   Frustum frustum;
   frustum.set(true, -halfW, halfW, mBubbleHalf, -mBubbleHalf, nearPlane, farPlane);
   const RectI texRect(0, 0, size.x, size.y);
   // No shadow maps for the bubble: an editor side view needs none, and the sun's split culling assumes a
   // perspective frustum (it asserts on an orthographic one). The main view's maps are already drawn.
   const bool savedNoShadows = ShadowMapPass::smDisableShadows;
   ShadowMapPass::smDisableShadows = true;
   {
      GFXTransformSaver saver;
      GFX->pushActiveRenderTarget();
      GFX->setActiveRenderTarget(mBubbleTarget);
      GFX->setViewport(texRect);
      GFX->clear(GFXClearTarget | GFXClearZBuffer | GFXClearStencil, ColorI(40, 44, 52, 255), 0.0f, 0);
      GFX->beginField();
      _internalRender(texRect, texRect, frustum);
      GFX->endField();
      GFX->popActiveRenderTarget();
   }
   ShadowMapPass::smDisableShadows = savedNoShadows;

   mExtraViewPass = false;
   mDisplayType = savedDisplay;
   mReflectPriority = savedReflect;
   mOrthoWidth = savedOrthoW;
   mOrthoHeight = savedOrthoH;
   mSaveWorldToScreenScale = savedScale;
   mSaveFrustum = savedFrustum;
   mSaveViewport = savedViewport;
   mSaveProjection = savedProjection;
   mSaveModelview = savedModelview;
   mLastCameraQuery = savedQuery;

   // Into the editor.
   GFXDrawUtil *draw = GFX->getDrawUtil();
   GFX->setClipRect(updateRect);
   // Opaque: the scene leaves alpha as its passes wrote it (the terrain's is 0), which blended would let
   // the main view show through.
   if (mBubbleSB.isNull())
   {
      GFXStateBlockDesc desc;
      desc.setBlend(false);
      desc.setZReadWrite(false, false);
      desc.setCullMode(GFXCullNone);
      desc.samplersDefined = true;
      desc.samplers[0] = GFXSamplerStateDesc::getClampLinear();
      mBubbleSB = GFX->createStateBlock(desc);
   }
   {
      const F32 l = mBubbleRect.point.x, t = mBubbleRect.point.y;
      const F32 r = l + mBubbleRect.extent.x, b = t + mBubbleRect.extent.y;
      GFXVertexBufferHandle<GFXVertexPCT> verts(GFX, 4, GFXBufferTypeVolatile);
      verts.lock();
      verts[0].point.set(l, t, 0); verts[0].texCoord.set(0, 0);
      verts[1].point.set(r, t, 0); verts[1].texCoord.set(1, 0);
      verts[2].point.set(l, b, 0); verts[2].texCoord.set(0, 1);
      verts[3].point.set(r, b, 0); verts[3].texCoord.set(1, 1);
      for (U32 i = 0; i < 4; i++)
         verts[i].color = ColorI::WHITE;
      verts.unlock();
      GFX->setStateBlock(mBubbleSB);
      GFX->setupGenericShaders(GFXDevice::GSModColorTexture);
      GFX->setTexture(0, mBubbleTex);
      GFX->setVertexBuffer(verts);
      GFX->drawPrimitive(GFXTriangleStrip, 0, 2);
      GFX->setTexture(0, NULL);
   }

   GFX->setClipRect(mBubbleRect);
   auto line = [&](const Point3F &a, const Point3F &b, const ColorI &c)
   {
      draw->drawThickLine(bubbleToScreen(a), bubbleToScreen(b), c, 2.0f);
   };

   // What lines up: for each of its two directions, the closest match named.
   mBubbleAlignLines.clear();
   mBubbleAlignText.clear();
   if (up && mBubbleAlign)
   {
      const S32 rk = axisIndex(mCross(mBubbleLook, mBubbleUp)), uk = axisIndex(mBubbleUp);
      const F32 tolerance = kAlignPixels * 2.0f * mBubbleHalf / getMax(mBubbleRect.extent.y, 1);
      Vector<BubbleMatch> matches;
      for (S32 d = 0; d < 2; d++)
      {
         const S32 k = d == 0 ? rk : uk;
         bubbleMatches(box, k, tolerance, matches);
         const BubbleMatch *best = NULL;
         for (U32 i = 0; i < matches.size(); i++)
         {
            Point3F p = mBubbleCentre;
            p[k] = matches[i].value;
            const Point3F span = d == 0 ? worldAxis(uk) * (mBubbleHalf * 2.0f) : worldAxis(rk) * (halfW * 2.0f);
            mBubbleAlignLines.push_back(p - span);
            mBubbleAlignLines.push_back(p + span);
            if (!best || matches[i].gap < best->gap)
               best = &matches[i];
         }
         if (best)
         {
            if (mBubbleAlignText.isNotEmpty())
               mBubbleAlignText += ";  ";
            mBubbleAlignText += best->text;
         }
      }
      for (U32 i = 0; i + 1 < mBubbleAlignLines.size(); i += 2)
         line(mBubbleAlignLines[i], mBubbleAlignLines[i + 1], ColorI(255, 191, 26, 255));
   }

   // What is dragged: the axis as a long line through it, the plane's axes, the ring being turned, or a
   // small cross when only kept.
   if (up && mBubbleAxisLine)
   {
      const Point3F p = getSelectionCentroid();
      const F32 longLine = mBubbleHalf * 6.0f;
      const S32 sel = mGizmo->getSelection();
      const bool dragging = bubbleDragging();
      if (dragging && mGizmoProfile->mode == RotateMode && sel >= Gizmo::Axis_X && sel <= Gizmo::Axis_Z)
      {
         const S32 a = mBubbleAxis;
         const Point3F u = worldAxis((a + 1) % 3), v = worldAxis((a + 2) % 3);
         const F32 r = mBubbleHalf * 0.6f;
         for (S32 k = 0; k < 32; k++)
            line(p + (u * mCos(k * M_PI_F / 16) + v * mSin(k * M_PI_F / 16)) * r,
               p + (u * mCos((k + 1) * M_PI_F / 16) + v * mSin((k + 1) * M_PI_F / 16)) * r, axisColour(sel));
      }
      else if (dragging && sel >= Gizmo::Axis_X && sel <= Gizmo::Axis_Z)
      {
         VectorF a = mGizmo->getTransform().getColumn3F(sel);
         a.normalizeSafe();
         line(p - a * longLine, p + a * longLine, axisColour(sel));
      }
      else if (dragging && sel >= Gizmo::Plane_XY && sel <= Gizmo::Plane_YZ)
      {
         static const S32 planeAxes[3][2] = { { 0, 1 }, { 0, 2 }, { 1, 2 } };
         for (S32 i = 0; i < 2; i++)
         {
            const S32 c = planeAxes[sel - Gizmo::Plane_XY][i];
            VectorF a = mGizmo->getTransform().getColumn3F(c);
            a.normalizeSafe();
            line(p - a * longLine, p + a * longLine, axisColour(c, 0.8f));
         }
      }
      else
      {
         const F32 r = mBubbleHalf * 0.08f;
         for (S32 i = 0; i < 3; i++)
            line(p - worldAxis(i) * r, p + worldAxis(i) * r, ColorI(255, 230, 51, 255));
      }
   }

   // Its frame and label.
   GFX->setClipRect(updateRect);
   draw->drawRect(mBubbleRect, ColorI(217, 217, 217, 255));
   GFont *font = mProfile ? (GFont*)mProfile->mFont : NULL;
   if (font && mBubbleShow >= 0.9f)
   {
      GFX->setClipRect(mBubbleRect);
      auto text = [&](const Point2I &at, const String &s, const ColorI &c)
      {
         draw->setBitmapModulation(ColorI(0, 0, 0, 200));
         draw->drawText(font, at + Point2I(1, 1), s.c_str());
         draw->setBitmapModulation(c);
         draw->drawText(font, at, s.c_str());
      };
      text(mBubbleRect.point + Point2I(8, 6), mBubbleLabel, ColorI(255, 255, 255, 230));

      // One line a match, from the bottom up.
      S32 y = mBubbleRect.point.y + mBubbleRect.extent.y - 6 - font->getHeight();
      String rest = mBubbleAlignText;
      while (rest.isNotEmpty())
      {
         const S32 cut = rest.find(";  ");
         const String one = cut < 0 ? rest : rest.substr(0, cut);
         rest = cut < 0 ? String() : rest.substr(cut + 3);
         text(Point2I(mBubbleRect.point.x + 8, y), "lined up: " + one, ColorI(255, 204, 51, 255));
         y -= font->getHeight() + 2;
      }
      draw->clearBitmapModulation();
      GFX->setClipRect(updateRect);
   }
}
