# Engine findings from writing the descriptions

Bugs and doc mistakes noticed while reading the C++ for `descriptions/*.json`.
Each batch adds its own section (28 batches, about 350 bugs and 230 doc mistakes). ✔ = checked against the source by a second reader.

Items marked **Fixed.** have been fixed (the crash-class bugs, the clear-cut logic bugs, and the doc mistakes); everything unmarked is still open. **Needs a code change:** marks a doc mistake whose fix is a code change, and **Not a bug:** a finding that turned out to be wrong. Items marked **Partly fixed:** describe more than one problem; the note says which part is fixed and which is still open.

## Batch 1: gameObjects

### Bugs
1. ✔ `T3D/projectile.cpp:175-176`: `activateSeq` and `maintainSeq` are never looked up in the
   projectile shape; they stay -1, so the "activate" and "maintain" animations never play
   (the code at :850 and :1353 that would play them is dead).
2. **Fixed.** `T3D/staticShape.cpp:185-191`: `mPowered` isn't initialised in the constructor;
   `getPoweredState` returns garbage until `setPoweredState` is called.
3. `T3D/turret/aiTurretShape.cpp:223, 306, 347`: `AITurretShapeData.stateScan` is stored and sent
   to clients, but the state machine never reads it.
4. ✔ `T3D/proximityMine.cpp:455-485`: the trigger loop keeps going after the mine is triggered, so
   one tick can re-trigger it (sound and callback again), and `onTriggered` gets `sql.mList[0]`
   instead of `sql.mList[i]`, the object that set it off.
5. `T3D/trigger.cpp:762, 810`: `mTripped` is set even when `tripIf` is false, so with TripOnce a
   failed condition on the first entry uses up the only trip.
6. **Fixed.** `T3D/trigger.cpp:717-722, 815-820`: inverted check (`objectName != NULL` where `== NULL` was meant);
   unnamed triggers pass NULL to a "%s".
7. `T3D/trigger.cpp`: TripOnce, TrippedBy and tripIf aren't networked, so client-side triggers
   (`TriggerData.clientSide`) always use the defaults.
8. **Fixed.** `scene/sceneObject.cpp:642` (`soMountRange(-1, NumMountPoints)`) and `T3D/shapeImage.cpp:595`
   (`mountRange`): both accept 32, but mount points are 0-31; `mountNode` is packed in 5 bits
   (sceneObject.cpp:937), so 32 arrives on clients as 0.
9. `T3D/shapeBase.cpp:476`: AIRepairNode is 31, so slot 31 is overwritten and a `mount31` node is
   never used.
10. **Fixed.** `scene/sceneObject.cpp:1972`: `SceneObject::detachChild` doesn't check the object is a child of
    this one; it detaches it from whatever parent it has.
11. `ts/assimp/assimpShapeLoader.cpp:211-214`: `aiProcess_ConvertToLeftHanded & ~aiProcess_MakeLeftHanded`
    is always in the flags, which turns FlipUVs and FlipWindingOrder on for every import, so
    `flipUVCoords=false` and `reverseWindingOrder=false` do nothing. `invertNormals` maps to
    `aiProcess_FixInfacingNormals`, which doesn't reverse all normals.
12. **Fixed.** `T3D/player.cpp:3455`: `PlayerData.maxUnderwaterForwardSpeed` divides the water drag, but its
    validator allows 0. `ShapeBaseData.maxDamage` can also be 0 and divides in `getDamagePercent`.
13. Scripts: `core/clientServer/scripts/server/connectionToClient.tscript:296` checks
    `isObject(controlMap)` on the server; ActionMaps are client objects, so on a dedicated server
    the map is probably never sent.

### Doc mistakes in the engine
- **Fixed.** `T3D/proximityMine.cpp:95`: TriggerSoundAsset is documented as "Arming sound" (copy-paste).
- **Fixed.** `console/simObject.cpp:48`: GameTypeMasksType says "The type of animation effect to apply to this
  material" and is in `@ingroup GFX`.
- **Fixed.** `T3D/lighting/reflectionProbe.cpp:74, 81`: ReflectProbeType and ReflectionModeEnum are both documented
  as "Type of mesh data available in a shape"; `:187` ReflectionProbe.radius says "The name of the
  material used to render the mesh"; `:207, :216` the probe variables describe light frustums.
- **Fixed.** `materials/materialDefinition.cpp:484-500`: footstepSoundId and impactSoundId list IDs 0-17; the code
  accepts 0-3 (`player.cpp:7388, 7426`).
- **Fixed.** `T3D/projectile.h:176`: says "= 231 ms"; 7 ticks × 32 ms is 224 ms.
- **Fixed.** `T3D/vehicles/vehicle.cpp:333, 338`: the `controlMap` field is added twice.

## Batch 2: GuiCore

### Bugs

- **Fixed.** Engine/source/gui/containers/guiWindowCtrl.cpp:1746 — `mHorizSizing != horizResizeWindowRelative || mHorizSizing != vertResizeWindowRelative` tests mHorizSizing twice (both enum values are 8), so mVertSizing is never checked; a window with horizSizing "windowRelative" takes the window-relative path whatever its vertSizing.
- **Fixed.** Engine/source/gui/core/guiControl.cpp:1402, 1411, 1417 — the aspectLeft/aspectRight/aspectCenter branches guard on `oldParentRect.extent.x != 0` but divide by `oldParentRect.extent.y`; the vertical aspect branches (1441 on) guard on y and divide by x. A parent with zero old height (or width) divides by zero.
- Engine/source/gui/core/guiCanvas.cpp:631 — `cursorNudge` ends with an extra `processMouseEvent(inputEvent)` after the per-axis calls, so the last axis that moved is applied twice (the Y move, or the X move if only X changed). If neither axis passes the 0.1 threshold, an event with objInst/action/fValue left at their defaults is sent.
- **Fixed.** Engine/source/gui/core/guiCanvas.cpp:2051-2055 — the cursor is drawn when `!mPlatformWindow->getCursorController()` without checking `mouseCursor`, then `mouseCursor->getHotSpot()` is called; with no cursor controller and no GuiCursor set (no default cursor and none from the control) this dereferences NULL.
- **Fixed.** Engine/source/gui/core/guiCanvas.cpp:1633-1642 — `popDialogControl(S32 layer)` leaves `ctrl` pointing at the first child when no child has that layer, so `popLayer(n)` for a layer with no controls pops the bottom control (normally the content control).
- Engine/source/gui/core/guiCanvas.cpp:1456-1464 — the "remove all dialogs on layer 0" loop in `setContentControl` calls `Sim::getGuiGroup()->addObject(ctrl)` for every control it visits, including the new content control and dialogs on other layers; for those it also increments `index`, so the control that shifts into that slot is skipped. Which dialogs survive `setContent` depends on their order.
- **Fixed.** Engine/source/gui/controls/guiConsole.cpp:110 — `mFilteredLog.size() != size` compares the filtered line count to the full log size; with any filter off they differ, so the log is re-filtered and `onNewMessage` is called every frame from `onPreRender`.
- **Fixed.** Engine/source/gui/editor/guiMenuBar.cpp:645 — `getMenu(index)` calls `->getId()` on the result of `GuiMenuBar::getMenu`, which returns NULL for an out-of-range index (including negative values cast to U32): crash.
- Engine/source/gui/editor/guiMenuBar.cpp:577, 581 — `GuiMenuBar::remove` logs "GuiMenuBar::insert() - attempted to insert ..." (copy-paste of insert's messages).
- **Partly fixed:** rate 0 no longer divides by zero; the -1 and positive-rate behaviour is unchanged. Engine/source/gui/controls/guiMLTextCtrl.cpp:495 — typeout sound condition `(rate <= 0 && index == 1) || index % rate > 0` mixes U32 and S32: the default rate -1 becomes 0xFFFFFFFF so `index % rate > 0` is true for every character (sound plays every character, not once); rate 0 divides by zero; a positive rate N plays on every character except multiples of N (inverted).
- **Fixed.** Engine/source/gui/game/guiFadeinBitmapCtrl.cpp:190-199 — once the cycle ends, the done branch runs on every render, so `onDone` is called every frame, not once.
- **Fixed.** Engine/source/gui/controls/guiGradientCtrl.cpp:609, 626 — `getColorCount` and `getColor` test `pHorizColorRange` in both the if and the else-if; the second should be `pHorizAlphaRange`, so in HorizAlpha mode getColorCount returns 0 and getColor returns "1 1 1 1".
- Engine/source/gui/core/guiTypes.cpp:232-252, 307-313 — `mBorderColorSEL` and `mBorderColorERR` are neither initialized in the constructor list (they stay "0 0 0 0") nor copied from GuiDefaultProfile, unlike every other profile color.
- Engine/source/gui/core/guiTypes.cpp:389 — `borderColorERR` is stored but never read anywhere in the engine.

### Doc mistakes in the engine

- **Fixed.** Engine/source/gui/core/guiTypes.cpp:419 — `fontColorERR` doc says "Font color for links in text"; it is the error-state font color (fontColors[10] is right).
- **Fixed.** Engine/source/gui/core/guiTypes.cpp:454 — `SoundButtonOverAsset` doc says "The sound button down."; it is the sound played when the mouse moves onto the button.
- **Fixed.** Engine/source/gui/core/guiTypes.h:394 — `mModal` comment says true means a modeless dialog that passes input through; the code does the opposite (modal = takes mouse input, false = passes through; guiControl.cpp:1973, guiCanvas.cpp:1204).
- **Fixed.** Engine/source/gui/buttons/guiIconButtonCtrl.cpp:137 — `textMargin` doc "Margin between the icon and the text"; the code uses it as the distance from the button's left or bottom edge (and in autoSize), not the icon-text gap.
- **Fixed.** Engine/source/gui/editor/guiMenuBar.cpp:118 — `onMenuSelect` doc says menuId is the "Index id of the clicked menu"; the engine passes the PopupMenu object's ID.
- **Fixed.** Engine/source/gui/editor/guiMenuBar.cpp:659 — `remove` usage string "(object, pos)"; the method takes no position.
- **Fixed.** Engine/source/gui/editor/guiMenuBar.cpp:620 — `attachToCanvas(canvas, pos)`: pos is accepted but never used.
- **Fixed.** Engine/source/gui/core/guiCanvas.cpp:2327 — popLayer doc fragment "Removes the top most layer of dialogs"; it removes only the top-most control on the given layer (default 0), and with no argument that is layer 0, not the top layer.
- **Fixed.** Engine/source/gui/core/guiCanvas.cpp:2362 — cursorOff brief "Turns on the mouse off."; it also only stops GUI mouse input and does not hide the cursor.
- **Fixed.** Engine/source/gui/core/guiCanvas.cpp:2576 — findFirstMatchingMonitor's @return was copied from getMonitorCount ("The number of monitors attached..."); it returns a monitor index ("monoitor" typo in both).
- **Partly fixed:** -1 now plays once at the start, as documented; a positive rate N still plays on every character except multiples of N, and 1 never plays. Engine/source/gui/controls/guiMLTextCtrl.cpp:316 — `typeoutSoundRate` doc says -1 plays the sound once at the start; because of the bug at line 495 it plays on every character.
- **Fixed.** Engine/source/gui/game/guiFadeinBitmapCtrl.cpp:34 — class doc describes "a black square ... will fade out, then fade back in"; the overlay color is `fadeColor` (black only by default).

## Batch 3: afxXMods

Paths relative to Engine/source/afx/.

### Bugs

- xm/afxXM_WaveColor.cpp:141-143 — `createInterp` allocates `afxXM_WaveInterp_Color_Add` for OP_ADD and then `return 0;` instead of `break;`. The interpolator leaks, no error is printed there, and `create()` returns 0, so afxXM_WaveColorData / afxXM_WaveRiderColorData with op "add" (the default) are never created (afxEffectWrapper.cpp:788-791 asserts/logs).
- xm/afxXM_WaveColor.cpp:77-78 and 81-82 — `pulse()` uses `rand_t = randF()*2` with `LinearColorF::interpolate(-var, var, rand_t)`, which clamps factors >= 1 to the second color (core/color.h:444). Half of all picks are exactly +var; the scalar version (afxXM_WaveScalar.cpp:76-80) gets the intended uniform [-var, +var). Should be `randF()` without the `*2`.
- xm/afxXM_WaveBase.cpp:74 — copy constructor sets `speed_vari = other.speed;` (should be `other.speed_vari`). Temp clones made for field substitutions get speedVariance = speed.
- xm/afxXM_WaveBase.cpp:87 and :364 — copy constructors set `local_axis = true;` instead of copying `other.local_axis`, so axisIsLocal = false is lost in substituted clones.
- xm/afxXM_WaveBase.cpp:522 — static `last_was_pulsed` is set true at the first pulse change and only reset in the afxXM_WaveBase constructor (:488). Wave riders (:587-588) then call `interpolator->pulse()` on every update, re-randomizing a/b each frame when variances are set.
- xm/afxXM_WaveBase.cpp:501 with :562 and :484 — `updateParams` subtracts `db->delay` from `elapsed`, then passes that reduced value to `calc_weight_factor`, whose start time is already `delay` (afxXfmMod.cpp:307), so the weight starts at 2×delay. `cur_pulse_time` is also initialized to `db->delay` (:484) while `elapsed` is delay-relative, so the first pulse runs `delay` seconds longer than set.
- **Fixed.** xm/afxXM_WaveScalar.cpp:70-71 — `set()` assigns `mA = a; mA = b;` (second should be `mB = b`). Currently harmless because the constructors call `pulse()` right after, which recomputes mA/mB.
- xm/afxXM_Oscillate.cpp:283, :307, :328, :340 — position/position2 oscillation passes `t = sin(...)` in [-1, 1] straight to `mLerp(min, max, t)`, so the offset swings from 2·min − max to max. Scale and orientation (:239, :261, :346, :356) correctly use `(t + 1) / 2`.
- xm/afxXM_OscillateZodiacColor.cpp:134-144 — looks up fields "liveColor" and "liveColorFactor" via `fxw->getClassRep()`, but afxEA_Zodiac's `DECLARE_CONOBJECT`/`IMPLEMENT_CONOBJECT` are commented out (ea/afxEA_Zodiac.cpp:79, :83), so its fields are never registered and the class rep is afxEffectWrapper's. Both pointers stay null and the xmod does nothing. Even if registered, liveColorFactor is TypeRangedF32 (ea/afxEA_Zodiac.cpp:402) and the check at :141 requires TypeF32.
- xm/afxXM_VelocityOffset.cpp:290 and :367 — fixed-weight variants call `vel_vec.normalize(offset_factor)` and then multiply by `offset_factor` again, giving a length of offsetFactor² (the weighted variants at :251/:328 normalize to 1).
- xm/afxXM_RandomRot.cpp:93 vs :114 — default `theta_max = 360` is outside the field's PosDegreeRangeHalf validator (0–180); any script value is clamped to 180 but the default stays 360.

### Doc mistakes in the engine

- **Fixed.** xm/afxXM_PathConform.cpp:184, :190, :209, :221, :232, :253 — warnings/errors from afxXM_PathConformData::onAdd/preload are prefixed "afxEffectWrapperData(%s)", naming the wrong class.
- **Fixed.** xm/afxXM_WaveBase.cpp:90, :100, :137 — the three wave enums use `@ingroup afxXM_WaveBase`, a group that doesn't exist (the classes use afxXMods).

## Batch 4: GuiControls

### Bugs

- **Fixed.** Engine/source/gui/controls/guiPopUpCtrl.cpp:524 and guiPopUpCtrlEx.cpp:739 — `clearEntry` calls `mEntries.erase(i)` even when no entry has the ID (i == size). Debug builds assert; release builds destruct past the end and drop the last entry, and on an empty list the element count underflows.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrl.cpp:535 — `clearEntry` compares the removed entry's ID with `mSelIndex` (a list index) to decide whether to adjust the selection, so the selection index is wrong whenever IDs don't equal positions.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrlEx.cpp:751-757 — Ex `clearEntry` compares the ID with `mSelIndex` and otherwise decrements `mSelIndex` unconditionally, even when the removed entry came after the selection.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrl.cpp:1071 and guiPopUpCtrlEx.cpp:1242 — the closed control calls `getColoredBox(boxColor, mSelIndex)`, but `getColoredBox` looks entries up by ID, so the color box drawn next to the shown text belongs to the entry whose ID equals the selected index.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrl.cpp:776 and guiPopUpCtrlEx.cpp:975 — `setSelected` remaps the found index with `mRevNum`, which keeps its value after a reversed popup closes (only reset in onAction/clear), so after the list has once opened reversed, `setSelected(id)` selects the mirrored entry.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrl.cpp:611 and :625 — `sort`/`sortID` test `getSelected() != -1`, but `getSelected` returns 0 (never -1) when nothing is selected, so sorting with no selection selects the entry with ID 0 (or clears the text).
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrlEx.cpp:834 and :847 — Ex `sort`/`sortID` renumber every entry's ID to its new position but leave `mSelIndex` unchanged, so the selection now refers to whatever entry moved into that slot while the shown text is the old one.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrlEx.cpp:892-895 — Ex `addEntry` assumes three '|' separators once it finds one; text like "name|255" dereferences the NULL from `dStrchr` and crashes. (The non-Ex version checks each step.)
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrlEx.cpp:1025 — Ex `setFirstSelected` calls onSelect regardless of its scriptCallback argument (only the command respects it).
- Engine/source/gui/controls/guiPopUpCtrl.cpp:312 and guiPopUpCtrlEx.cpp:785 (`_setBitmaps`) — the setter looks up "<value>_n"/"<value>_d" into both elements and then returns true, so the plain value is written over the element that was set, discarding the "_n" (or "_d") asset just assigned.
- **Fixed.** Engine/source/gui/controls/guiTextListCtrl.cpp:739 — `getRowId` only checks `index >= count`; a negative index reads `mList[index]` out of bounds.
- Engine/source/gui/controls/guiTextListCtrl.cpp:867 — `setRowActive(rowNum, active)` passes the row number to `setEntryActive`, which looks the row up by ID; it acts on the row whose ID equals the number given.
- **Fixed.** Engine/source/gui/controls/guiDirectoryFileListCtrl.cpp:176 — `bufSize` is a function-level `static const` initialised from the first call's selection count, so later calls with more selected files use a too-small buffer.
- **Fixed.** Engine/source/gui/controls/guiDirectoryFileListCtrl.cpp:199 — `dStrcat(returnBuffer, itemBuffer, itemBufSize)` passes the 256-byte item buffer size as the destination size, not `bufSize`, so it can write past the return buffer.
- **Fixed.** Engine/source/gui/controls/guiBitmapCtrl.cpp:159 — `setBitmap("")` clears the asset ref but never clears `mBitmap`, so the old image keeps drawing until the control sleeps.
- **Fixed.** Engine/source/gui/controls/guiTextEditCtrl.cpp:281 — `setText(const UTF8*)` with an empty string doesn't call `Parent::setText`, so the inherited `text` field (read via `GuiTextCtrl::getText`/mText) keeps the old string; the UTF16 overload at :294 does clear it.
- **Partly fixed:** children are drawn once now, but `invisible` still doesn't hide them; Engine/source/gui/editor/guiSeparatorCtrl.cpp:92 and :141 — `onRender` calls `GuiControl::onRender`, which already renders children, then calls `renderChildControls` again, so children draw twice; and the `invisible` early return doesn't hide them.
- **Fixed.** Engine/source/gui/editor/guiShapeEdPreview.cpp:276, :289, :298, :306 — threadDirection/threadPingPong getters and setters check `mActiveThread >= 0` but not `< mThreads.size()`; `activeThread` is a plain field, so a script value past the end indexes out of bounds.
- **Fixed.** Engine/source/gui/editor/guiShapeEdPreview.cpp:562, :722, :767-829 — `removeThread`, `setMountNode`, `unmountShape` and the mount-thread helpers check `slot < size()` but not `slot >= 0`; a negative slot indexes out of bounds.
- Engine/source/gui/editor/guiShapeEdPreview.cpp:1381 — `mPixelSize` reads the global `TSShapeInstance::smLastPixelSize`, which `setDetailFromDistance` doesn't update when the shape uses screen-error detail selection or is below the smallest visible size (tsShapeInstance.cpp:667-688), so it can show a stale value from another shape.

### Doc mistakes in the engine

- **Fixed.** Engine/source/gui/controls/guiPopUpCtrl.cpp:365 — `getSelected` says "Gets the selected index"; it returns the selected entry's ID, and 0 (not -1) when nothing is selected.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrlEx.cpp:353 — `maxPopupHeight` is documented as "Length of menu when it extends", but the field is never read in either popup class.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrlEx.cpp:660 and :668 — `replaceText` and `setSearchText` share the doc "Flag that causes each new text addition to replace the current entry"; replaceText controls whether selecting changes the shown text, and setSearchText's copy is plainly wrong.
- **Fixed.** Engine/source/gui/controls/guiPopUpCtrlEx.cpp:532, :546, :549 — the setFirstSelected fragment gives the signature as `setSelected(bool scriptCallback=true)`, and the setSelected/setFirstSelected fragments start with "brief" missing its '@'.
- **Fixed.** Engine/source/gui/controls/guiTextListCtrl.cpp:589 — `setSelectedRow` doc starts "@briefSelects" (missing space), so the brief tag is not parsed.
- **Fixed.** Engine/source/gui/controls/guiTextListCtrl.cpp:853 — `setRowActive` documents `rowNum` as a row number, but the code treats it as a row ID.
- **Fixed.** Engine/source/gui/controls/guiTextEditCtrl.cpp:175 — `placeholderText` reuses `GuiTextCtrl.text`'s doc "The text to show on the control."; it is hint text shown only while the control is empty and unfocused.
- **Fixed.** Engine/source/gui/controls/guiTextEditCtrl.cpp:1728, :1736, :1742 — `invalidText`, `validText` and `isValidText` docs contain literal "nn"/"n" where "\n\n"/"\n" were meant, and isValidText uses "@Return".
- **Fixed.** Engine/source/gui/editor/guiShapeEdPreview.cpp:154 and :156 — the docs of `sunDiffuse` ("Ambient color for the sun") and `sunAmbient` ("Diffuse color for the sun") are swapped.
- **Fixed.** Engine/source/gui/controls/guiBitmapCtrl.cpp:45 — the class doc says the image is stored in the `GuiBitmapCtrl::bitmap` field; that field is a deprecated, hidden, never-saved alias of `bitmapAsset`.

## Batch 5: Other-3

### Bugs

- **Fixed.** Engine/source/gui/editor/popupMenu.cpp:216, 225, 260, 278 — `removeItem`, `enableItem`, `isItemChecked` and `getItemText` reject an index only when `size() < pos`, so an index equal to the item count goes through and reads or writes past the end of `mMenuItems`. `checkItem` (line 233) uses the correct `<=`.
- **Partly fixed:** `mCheckGroup` is now initialised to -1, so `radioSelection` reliably does nothing; nothing sets it yet. Engine/source/gui/editor/popupMenu.cpp:149-168 (with popupMenu.h:44) — `MenuItem::mCheckGroup` is never initialized or set anywhere, yet `checkItem` (lines 236-241) reads it to decide radio behaviour. That makes `PopupMenu.radioSelection` depend on uninitialized memory.
- **Fixed.** Engine/source/gui/editor/popupMenu.cpp:247-256 — `checkRadioItem` unchecks every item whose ID is in [firstPos, lastPos] but never checks the `checkPos` item, so the argument is ignored.
- **Fixed.** Engine/source/gui/editor/popupMenu.cpp:181-185 — `insertSubMenu` uses the `pos` returned by `insertItem` as an index into `mMenuItems`, but `insertItem` always appends and only stores `pos` as the ID. Any `pos` other than the current item count marks the wrong item as the submenu, or indexes out of range.
- **Fixed.** Engine/source/util/undo.cpp:318-319, 340-341, 471-472 — when a stack goes over `mNumLevels`, `undo`, `redo` and `addAction` call `pop_front()` and drop the oldest action without deleting it, so it leaks. `clampStack()` (line 243), which does delete, is never called.
- **Fixed.** Engine/source/util/undo.cpp:409 vs 430 — `getRedoName(index)` counts from the top of the redo stack (`getRedoCount() - index - 1`), but `getRedoAction(index)` counts from the bottom, so the same index names one action and returns another.
- Engine/source/navigation/navPath.cpp:219-232 — `NavPath`'s allowWalk/Jump/Drop/Swim/Ledge/Climb/Teleport fields are stored in `mLinkTypes` but never copied into `mFilter` (used at lines 426, 433 and 441), so they have no effect on the search.
- Engine/source/navigation/navMesh.cpp:647-651 — the body of the `deleteLinks` console method is commented out, so it does nothing even though its doc says it deletes all links.
- Engine/source/navigation/navMesh.cpp:697 — `build()` overwrites `mMaxPolysPerTile` from the tile count, so the `maxPolysPerTile` field's value is ignored and the field is changed by every build.
- **Fixed.** Engine/source/navigation/navMesh.cpp:1889-1891 (and 675) — `load()` and `build()` free `nm` without freeing `mQuery`, which still points at the freed mesh. After `build()` the stale query lasts until the next tile is built (line 862). After `load()` with an existing query it is never replaced, because line 950 only creates a query when `mQuery` is NULL. NavPaths then use a dangling query.
- **Fixed.** Engine/source/navigation/navMesh.cpp:1449-1450 — `createCoverPoints()` allocates a `dtNavMeshQuery` and never frees it, so it leaks on every call.
- Engine/source/T3D/AI/AICover.cpp:80-85 — `findCover` calls `setCover` and marks the cover point occupied even when `setPathDestination` fails. The script method then returns -1, but the point stays occupied.
- Engine/source/T3D/AI/AIController.cpp:713-728, 784-790 — the `AIControllerData` allow* flags and `areaCosts` are copied into `mFilter` only in `unpackData`. A server's own datablock is never unpacked on a dedicated server, so its filter keeps the constructor defaults (lines 612-616) and paths ignore these fields.
- **Fixed.** Engine/source/T3D/AI/AIController.cpp:776-790 — `unpackData` resizes `mAreaCosts` to the received count, then reads `mAreaCosts[i]` for every i < `NumAreas` (4). An `areaCosts` value with fewer than 4 entries reads out of bounds.
- **Fixed.** Engine/source/environment/editors/guiRoadEditorCtrl.cpp:957-967 — `setSelectedRoad` assigns `mSelRoad = road` and only afterwards tests `if ( mSelRoad != road )`, which is always false, so the selected node is never reset when the road changes.
- **Fixed.** Engine/source/environment/editors/guiRoadEditorCtrl.cpp:1109-1112 with 911 — the `deleteRoad` console method calls `deleteSelectedRoad()` without checking for a selection. With no road selected it hits an AssertFatal, and in a release build `mSelRoad` (NULL) is dereferenced.
- **Fixed.** Engine/source/environment/editors/guiRoadEditorCtrl.cpp:927-933 — when EUndoManager isn't found, `deleteSelectedRoad` logs an error and returns without deleting the road, although the comment says "Couldn't find it? Well just delete the road."
- **Fixed.** Engine/source/assets/assetManager_ScriptBinding.h:797, 806, 815 (and the other loaded/max count methods after it) — `getDeclaredAssetCount`, `getReferencedAssetCount` and the loaded-asset count methods are declared to return `bool`, so scripts get 0/1 instead of the count.
- **Fixed.** Engine/source/assets/assetManager.cpp:1151-1157 — `compileModuleAssets` loops `while (moduleAssets.size() > 0)` and compiles `*moduleAssets.begin()`, but never removes or advances. It loops forever unless that first compile fails.
- **Fixed.** Engine/source/assets/assetManager.cpp:520-521 — `removeDeclaredAsset` dereferences `netId->value` before checking `netId != mAssetToNetId.end()`.
- **Fixed.** Engine/source/assets/assetManager.cpp:367 — the `addPrivateAsset` warning formats the asset ID string with `%d`.
- **Fixed.** Engine/source/assets/assetManager.cpp:849-965 — `renameDeclaredAsset` doesn't update `mAssetToNetId`/`mNetIdToAsset`. Afterwards, `packDataAsset`/`packUpdateAsset` (lines 1019-1021, 1044-1046) find the new ID declared, but `mAssetToNetId.find(newId)` returns `end()`, which is then dereferenced.
- Engine/source/environment/editors/guiRoadEditorCtrl.cpp:165 — the `HoverNodeColor` field (`mHoverNodeColor`) is stored but never read; `_drawRoadControlNodes` doesn't use it.
- Engine/source/afx/arcaneFX.cpp:140 — `$pref::AFX::interiorZodiacZBias` (`sInteriorZodiacZBias`) is registered but never read by any renderer.
- Engine/source/afx/arcaneFX.cpp:196 — `$pref::Audio::usePlayerCentricListener` is registered, but its accessor `arcaneFX::usePlayerCentricListener()` (arcaneFX.h:160) is never called.

### Doc mistakes in the engine

- **Fixed.** Engine/source/T3D/AI/AIController.cpp:393-394 — `AIController::isInAir` doc says "is the player moving?"; it returns the in-air flag.
- **Fixed.** Engine/source/T3D/AI/AIController.cpp:359-365 — `AIController::setMoveSpeed` doc says the speed is "between 0.0 and 1.0" and scales the PlayerData movement rates, but nothing clamps it (it multiplies the move vector), and its "@see getMoveDestination()" is unrelated.
- **Fixed.** Engine/source/T3D/AI/AIController.cpp:671-676 and 687-692 — the `followTolerance` and `HeightTolerance` docs are copies of the `moveTolerance` doc ("Distance from destination before stopping ... By default it is set to 0.25"). Their defaults are 1.0 and 0.1, and HeightTolerance is a vertical ground-check distance.
- **Fixed.** Engine/source/navigation/navPath.cpp:742-743 — `NavPath::getFlags` doc says "Get a specified node along the path."; it returns the node's polygon flags.
- **Fixed.** Engine/source/gui/worldEditor/guiConvexShapeEditorCtrl.cpp:3057-3058 — `GuiConvexEditorCtrl::getGridSnap` doc says "set grid snapping state."; it returns the state.
- **Fixed.** Engine/source/gui/worldEditor/guiConvexShapeEditorCtrl.cpp:2905 onward, 3063, 3074 — `getSelectedFaceUVOffset`, `getSelectedFaceUVScale`, `setSelectedFaceUVOffset`, `setGridSnapSize`, `getGridSnapSize` and others carry a pasted "Mount objB to this object at the desired slot..." doc with objB/slot/txfm parameters they don't have.
- **Fixed.** Engine/source/assets/assetManager_ScriptBinding.h:293-294 and 304-305 — `renameDeclaredAsset` and `renameReferencedAsset` document `@param assetIdFrom` twice; the second should be `assetIdTo`.
- **Fixed.** Engine/source/assets/assetManager_ScriptBinding.h:797-799, 806-808 — the docs say these return the number of declared/referenced assets, but the methods return bool (see bugs).
- **Fixed.** Engine/source/gui/editor/popupMenu.cpp:484 — the `insertItem` usage string "(pos[, title]...)" implies pos is a position; it is only stored as the item's ID, and the item is always appended.
- **Fixed.** Engine/source/gui/editor/popupMenu.cpp:505 — the `setItem` usage string "(pos, title[, accelerator][, cmd])" shows accelerator as optional, but it has no default; only cmd does. The method also finds the item by title, not by pos.
- **Fixed.** Engine/source/navigation/navMesh.cpp:647-648 — the `deleteLinks` doc says "Deletes all off-mesh links on this NavMesh." but the body is commented out (see bugs).

## Batch 6: GuiContainers

### Bugs

- Engine/source/gui/containers/guiContainer.cpp:362 — `anchorControl` returns early unless docking is exactly `dockInvalid`, but its callers (`GuiContainer::parentResized` :171-179, `GuiWindowCtrl::parentResized` guiWindowCtrl.cpp:1909-1914) only call it when docking is a real dock mode. The anchor code below never runs, so `anchorTop/Bottom/Left/Right` have no effect.
- **Fixed.** Engine/source/gui/containers/guiWindowCtrl.cpp:1669 — `selectWindow` dereferences `parent->end()` (one past the last child) to test whether the window is already in front. Should be `last()`.
- **Fixed.** Engine/source/gui/containers/guiWindowCtrl.cpp:1966 — script method `attachTo` passes `window` to `moveToCollapseGroup` without a NULL check; `moveToCollapseGroup` dereferences it at :270. The static `attach` (:1975) does check.
- **Fixed.** Engine/source/gui/containers/guiSplitContainer.cpp:492 — vertical splitter, first panel collapsed: `Point2I( splitterSize, mSplitPoint.x )` puts the x value into y; should be `mSplitPoint.y`. (The matching horizontal case at :465 also tests `mFixedPanel == SecondPanel` where this one tests `FirstPanel`.)
- **Fixed.** Engine/source/gui/containers/guiSplitContainer.cpp:439-440 — second panel is docked using `panelOne->getDocking()`, and its visibility test checks `mFixedPanel == FirstPanel` with `panelTwo`; both look copy-pasted from the panelOne lines above (should be panelTwo / SecondPanel).
- **Fixed.** Engine/source/gui/containers/guiFrameCtrl.cpp:227 and :240 — `getColumnOffset` / `getRowOffset` range check uses `index > size()`, so `index == size()` reads one element past the end of the offsets vector.
- Engine/source/gui/containers/guiFrameCtrl.cpp:1107 — `frameBorder` stores the per-frame `FrameDetail::mBorderEnable`, but nothing ever reads it (only the frameset-wide value is checked at :479 and :1080), so `frameBorder` has no effect.
- **Fixed.** Engine/source/gui/containers/guiCtrlArrayCtrl.cpp:158-159 — when a `colSizes` entry is -1 the loop `break`s, leaving `sizes[]`/`offsets[]` for later columns uninitialized; children in those columns are then resized with garbage values (:172-173).
- Engine/source/gui/containers/guiRolloutCtrl.cpp:160-165 with :321-330 — `addObject` calls `sizeToContents`, which always `instantExpand`s when there is a child. Fields are applied before children are added during object creation, so `expanded = "0"` in a .gui/script declaration is undone as soon as the child is added.
- Engine/source/gui/containers/guiStackCtrl.cpp:204-212 — with `stackingType = Dynamic`, a stack whose width equals its height matches neither branch and is not stacked at all.
- **Fixed.** Engine/source/T3D/vehicles/guiSpeedometer.cpp:189 — `mSpeed / mMaxSpeed` divides by `maxSpeed`, whose validator (`PositiveFloat`, :114) allows 0.
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:4017-4019 — `renderTooltip` points `tipText` at a local `char buf[2048]` declared inside the `if`, then uses it after the block ends (:4028), a dangling pointer.
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:1907-1908 — `buildIconTable` copies at most 1023 chars but writes the terminator at `buf[len]`, overflowing `buf` when an entry is 1024 chars or longer.
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:3881-3883 — `mScriptInfo.mNormalImage/mExpandedImage` (set straight from `insertItem` arguments) index `mIconTable[MaxIcons=32]` with no range check.
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:5037-5039 — `addChildSelectionByValue` dereferences `parentItem` and `child` without checking for NULL (bad parent id or no matching child crashes).
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:2553 — `getItemValue` calls `mInspectorInfo.mObject->getIdString()` with no NULL check, though the object pointer of an inspector item can be cleared when the object is deleted.
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:2345 and :2423-2424 — `setItemSelected(id, true)` pushes the id into `mSelected` before calling `addSelection`, which then calls `onItemSelected` because `mSelected.size() == 1`; `setItemSelected` then calls `onItemSelected` again, so `selectItem` on an empty selection fires `onSelect` (and `onInspect`) twice.

### Doc mistakes in the engine

- **Fixed.** Engine/source/gui/containers/guiWindowCtrl.cpp:72 — `onMouseDragged` is documented as "Called when the height has changed"; it is called after every drag step that moves or resizes the window (:1037).
- **Fixed.** Engine/source/gui/containers/guiRolloutCtrl.cpp:110 — `hideHeader` note says "If this is false, the user cannot toggle..."; it is when it is true (header height becomes 0).
- **Fixed.** Engine/source/T3D/vehicles/guiSpeedometer.cpp:119 and :123 — `minAngle`/`maxAngle` say radians, but the value is converted with `mDegToRad` (:190) and validated with `DegreeRange`; they are degrees.
- **Fixed.** Engine/source/gui/containers/guiTabBookCtrl.cpp:63 — `onTabUnSelected` says it is called when a tab page is unselected; `selectPage` (:878-881) calls it for every page other than the newly selected one, each time a page is selected.
- **Fixed.** Engine/source/gui/containers/guiFrameCtrl.cpp:122 — `frameBorder` claims to override `borderEnable` for a frame, but the stored per-frame value is never read (see bugs).
- **Fixed.** Engine/source/gui/containers/guiContainer.cpp:34, guiCtrlArrayCtrl.cpp:30 — class brief is the placeholder "Brief Desc."; guiTabBookCtrl.cpp:36-39 has brief "A container" and an example that is only the comment "// Create".
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:5768 (`getTabLevel`) — doc is copied from `getItemAtPosition` ("Get the tree item at the passed in position", `@param position`).
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:5737 (`reparentItem`) — doc is copied from `isItemSelected` ("Check whether the given item is currently selected").
- **Fixed.** Engine/source/gui/controls/guiTreeViewCtrl.cpp:5680, :5690, :5700, :5710 (`setFilterChildren`, `setItemFilterException`, `setItemHidden`, `clearHiddenItems`) — all carry the `setFilterText` doc ("Set the pattern by which to filter items in the tree").
- **Fixed.** Engine/source/gui/containers/guiFrameCtrl.cpp:77-82 — `GuiFrameState` values are undocumented, and `alwaysOn` and `dynamic` behave identically (code only tests for `FRAME_STATE_OFF`).

## Batch 7: AFX

### Bugs

- Engine/source/afx/afxMagicMissile.cpp:533-546, 1057-1059, 1105-1106: `afxMagicMissileData::projectileShape` is never assigned from `projectileShapeAssetRef` (preload only builds and deletes a dummy instance from the asset's resource). `afxMagicMissile::onAdd` checks `mDataBlock->projectileShape`, which stays NULL, so the missile never draws a shape and its object box is always zero-sized. Broken since the asset conversion (the original code assigned `projectileShape` in preload).
- Engine/source/afx/afxMagicMissile.cpp:381: `followTerrainHeight` is registered as `TypeRangedS32` with an `FRangeValidator`, but the member is `F32` (afxMagicMissile.h:166). Setting it writes an integer bit pattern into a float (2 becomes ~2.8e-45), so script values are lost and the missile uses the 0.05 floor; reading it back returns the float's bits as an int.
- Engine/source/afx/afxMagicMissile.cpp:382: same mismatch for `followTerrainAdjustRate` (`F32` member, afxMagicMissile.h:167, registered as `TypeRangedS32`). Any whole-number value reads as a tiny float, the 0.05..FLT_MAX validator logs an error and clamps it to 0.05.
- Engine/source/afx/afxMagicMissile.cpp:581-690: `packData`/`unpackData` don't send `followTerrain`, `followTerrainHeight`, `followTerrainAdjustRate` or `followTerrainAdjustDelay`. The client-side missile (created separately by afxMagicSpell::init_missile_c) uses the client's copy of the datablock, so on a remote client it never follows terrain while the server's missile does.
- Engine/source/afx/afxMagicMissile.cpp:416: `onlyKeepClearSubstitutions("sound")` names a field that no longer exists (the field is `ProjectileSoundAsset`), so the call silently does nothing and the sound field gets no substitution restriction.
- Engine/source/afx/arcaneFX.cpp:579-585: `getRandomDir` defaults `axis` to "0 0 0"; `MathUtils::randomDir` rotates the axis itself, so calling it with the default axis always returns "0 0 0".
- Engine/source/afx/afxMagicMissile.cpp:211 with arcaneFX.cpp:109: `collisionMask` defaults to `$pref::AFX::missileCollisionMask`, which is 0 and not set by any shipped script, so a missile datablock that doesn't set `collisionMask` hits nothing (when no physics plugin is active) and only ends at its lifetime.

### Doc mistakes in the engine

- **Fixed.** Engine/source/afx/afxMagicMissile.cpp:84: the `afxMagicMissileData` class example sets `velInheritFactor`, which is not a field of this class (it is commented out in afxMagicMissile.h:90).
- **Fixed.** Engine/source/afx/afxMagicMissile.cpp:93: the same example sets `launchOnServerSignal`, which is a field of `afxMagicSpellData` (afxMagicSpell.cpp:268), not of `afxMagicMissileData`.
- **Fixed.** Engine/source/afx/arcaneFX.cpp:532-551: `afxEndMissionNotify`, `afxGetVersion` and `afxGetEngine` have "..." as their whole doc string.

## Batch 8: misc-1

### Bugs

- **Fixed.** Engine/source/console/persistenceManager.cpp:2405 — `getDirtyObject` warns with `"Index (%s) out of range."` but passes the S32 `index`; a `%s` reading an int is undefined behaviour and can crash on an out-of-range index.
- **Fixed.** Engine/source/console/simSerialize.cpp:197 — in `Sim::loadObjectStream`, when the created object isn't a SimObject it does `delete simObj;` where `simObj` is NULL, so `conObj` leaks; it should delete `conObj`.
- **Fixed.** Engine/source/afx/ui/afxSpellButton.cpp:364-365 — `afxSpellButton::getSpellDescription` returns `formatDesc(buf, 1024)` where `buf` is a local stack array, so script gets a dangling pointer (the placeholder/normal paths return `buffer`).
- **Fixed.** Engine/source/afx/afxSpellBook.cpp:68-71, 91, 119, 131 — `spellsPerPage` and `pagesPerBook` are never clamped to MAX_SPELLS_PER_PAGE / MAX_PAGES_PER_BOOK (12); preload/packData/unpackData loop `pages_per_book*spells_per_page` times over 144-element arrays, so larger values read and write past them.
- Engine/source/T3D/aiClient.cpp:274-280 — after yawDiff is wrapped to [0, 2pi), the "take the short way around" block tests `> M_2PI_F` / `< -M_2PI_F`, which can never be true, so the bot always turns in the positive yaw direction, even when the other way is shorter.
- Engine/source/T3D/aiClient.cpp:289-295 — pitch uses `Point2F(mAimLocation.x, mAimLocation.y).len()` and `mAimLocation.z`, i.e. the aim point's absolute world coordinates rather than its offset from the bot, so the pitch is wrong anywhere but the world origin.
- Engine/source/T3D/aiClient.cpp:358-370 — the line-of-sight test casts to `mMoveDestination` (marked "Change this"), not the target object, and `mTargetInLOS` is never set to true, so `onTargetEnterLOS` is thrown every tick the line is clear and `onTargetExitLOS` never fires.
- **Fixed.** Engine/source/T3D/aiClient.cpp:566-568 — `AIClient::moveForward` dereferences `player` from `dynamic_cast<ShapeBase*>(getControlObject())` without a null check; crashes if the client has no control object.
- Engine/source/T3D/aiPlayer.cpp:1031-1036 — `AIPlayer::findCover` marks the chosen cover point occupied and stores it even when `setPathDestination` fails; script gets -1 but the cover point stays occupied until the AI's cover is cleared.
- **Fixed.** Engine/source/gfx/video/videoCapture.cpp:126-127 — if `mEncoder->begin()` fails, `begin()` returns with `mEncoder` still set and `mIsRecording` false; `end()` returns early when not recording, so the encoder is never freed and every later `startVideoCapture` fails in `initEncoder` ("cannot change video encoder while capturing").
- **Fixed.** Engine/source/util/sampler.cpp:331, 337 — the frame counter `gCurrentFrameDelta` is only reset when it equals `$Sampler::frequency`; lowering the frequency below the current count during a session (or setting it to 0 or less) stops sampling for good.

### Doc mistakes in the engine

- **Fixed.** Engine/source/console/simSet.cpp:1035 and :961 — `SimSet::getObject` and `SimSet::getRandom` say they return -1 when out of range / empty; a NULL SimObject* is returned to script as "" (engineAPI.h:455-458).
- **Fixed.** Engine/source/console/simObject.cpp:3165 — `SimObject::save` doc uses `@param True on success, false on failure.`; it should be `@return`.
- **Fixed.** Engine/source/console/simSerialize.cpp:226 — `loadObject` says the file is a "text file"; `saveObject`/`loadObject` use a binary stream format. The `@param` also has no parameter name.
- **Fixed.** Engine/source/T3D/aiPlayer.cpp:1181 — `AIPlayer::setMoveSpeed` doc says `@see getMoveDestination()`; should be `getMoveSpeed()`.
- **Fixed.** Engine/source/postFx/postEffect.cpp:2141 — `PostEffect::getAspectRatio` says "of the backbuffer"; the code uses `GFX->getActiveRenderTarget()`, whatever target is active at the time.
- **Fixed.** Engine/source/afx/afxCamera.cpp:523 — `afxCamera::setThirdPersonAngle` names its parameter `distance`; it is an angle in degrees.
- **Fixed.** Engine/source/console/scriptObjects.cpp:130 — `callOnAdvanceTime` doc misspells the callback as "onAdvaceTime()".
- **Fixed.** Engine/source/scene/sceneManager.cpp:82-88 — `$Scene::occluderMinWidthPercentage` / `occluderMinHeightPercentage` are documented as "TODO"; they are fractions (default 0.1), not percentages.

## Batch 9: Other-4

### Bugs

- **Partly fixed:** it returns the `alwaysActive` flag now, but the name is still misspelled; Engine/source/T3D/gameMode.cpp:137 — `GameMode::isALwaysActive` returns `object->isActive()` instead of `isAlwaysActive()`, so it reports the `active` flag. The method name is also misspelled ("ALways").
- **Fixed.** Engine/source/T3D/SubScene.cpp:112 — `$SubScene::UnloadTimeoutMS` is registered as `TypeBool` over an `S32` (`mUnloadTimeoutMs`), and nothing ever reads the variable: Engine/source/T3D/Scene.cpp:336 hardcodes the 5000 ms unload delay.
- Engine/source/T3D/SubScene.cpp:100 — `onLoadCommand` is stored but never executed; `SubScene::load()` (SubScene.cpp:425-456) has no counterpart to the `onUnloadCommand` evaluation in `unload()`.
- **Fixed.** Engine/source/T3D/SubScene.cpp:273 and :277 — `evaluateCondition()` uses `!= NULL` where `== NULL` is meant, so a named object/group gets its ID in the error context and an unnamed one passes a NULL `%s` to `String::ToString`.
- **Fixed.** Engine/source/T3D/SubScene.cpp:88 and :98 — `tickPeriodMS` is registered twice (in the SubScene and LoadingManagement groups), producing a duplicate field.
- Engine/source/T3D/assets/LevelAsset.cpp:459 — `getDecalsPath` fallback builds `getPath() + getFileName()` without the "/" separator that the other getters use, so the fallback path is wrong.
- **Fixed.** Engine/source/T3D/assets/LevelAsset.cpp:428, 445, 465, 482, 499 — `Con::getReturnBuffer(path.size())` allocates no room for the terminator, then `dSprintf(returnBuffer, 256, ...)` writes size+1 bytes (and is told the buffer is 256), overflowing by one byte.
- **Fixed.** Engine/source/gui/controls/guiAnimBitmapCtrl.cpp:224 — `1000 / mFramesPerSec` is an integer divide by zero when `fps` is 0; `fps` has no validator.
- **Fixed.** Engine/source/gui/controls/guiAnimBitmapCtrl.cpp:135 — `ptSetFrame` wraps with `len = mNumFrames`, which is the last index (count - 1), so wrapped values are off by one (e.g. 4 frames: setting 4 gives 1, not 0).
- **Fixed.** Engine/source/gui/controls/guiColorPicker.cpp:624, 642, 659, 676 — `setSelectedHue/Brightness/Saturation/Alpha` take `const U32&`, so the `< 0` checks are dead and a negative S32 from script becomes a huge value that clamps to the maximum (setSelectedHue(-10) gives 360).
- **Fixed.** Engine/source/gui/controls/guiGradientCtrl.cpp:609 and :626 — `getColorCount` and `getColor` test `pHorizColorRange` in both branches, so HorizAlpha mode always returns 0 / "1 1 1 1"; the `else` branch was meant to test `pHorizAlphaRange`.
- **Fixed.** Engine/source/gui/controls/guiGradientCtrl.cpp:529 — `addColorRange` bounds check uses `&&` between "left of box" and "right of box", which can never both be true, so out-of-range positions are never rejected.
- Engine/source/gui/controls/guiGradientCtrl.cpp:291 — `actionOnMove` depends on `mPositionChanged`, which is only set by `updateColor()`, and nothing calls `updateColor()`; the field has no effect.
- **Fixed.** Engine/source/gui/core/guiOffscreenCanvas.cpp:15 — the constructor doesn't initialize `mCanInteract` or `mMaxInteractDistance`; GuiCrossHairHud (Engine/source/T3D/fps/guiCrossHairHud.cpp:191) reads them, so a canvas that doesn't set both fields has undefined behaviour.
- **Fixed.** Engine/source/gui/worldEditor/guiDecalEditorCtrl.cpp:822, 844, 853, 862, 882 — `getDecalTransform`, `getDecalLookupName`, `selectDecal`, `editDecalDetails` and `getDecalFrame` index `mDecalInstanceVec[id]` with no range check; `getDecalFrame` also dereferences without a NULL check, and deleted decals leave NULL slots (decalManager.cpp:533).
- **Fixed.** Engine/source/gui/editor/guiParticleGraphCtrl.cpp:1109-1205 — `isExistingPoint`, `getPlotPoint`, `getPlotIndex`, `getGraphColor`, `getGraphMin`, `getGraphMax` and `getGraphName` log "Invalid plotID." but don't return, then index `mPlots[plotID]` out of range; no method checks for negative plot IDs (e.g. `clearGraph(-1)`).
- **Fixed.** Engine/source/module/moduleManager.cpp:1360 — `ModuleManager::renameModule` (returns bool) does `return StringTable->EmptyString();`, which converts to true when the module isn't registered with this manager.
- **Fixed.** Engine/source/module/moduleManager_ScriptBinding.h:309 — the `renameModule` binding returns `""` from a bool method when the source definition isn't found, which is true.
- **Fixed.** Engine/source/module/moduleManager_ScriptBinding.h:59 — `unregisterModule` declares `versionId` as `bool`, so any version other than 0 becomes 1; versions above 1 can't be unregistered from script.
- Engine/source/gui/containers/guiFormCtrl.cpp:358 — `mMouseMovingWin` is set from `mCanMove` on a title-bar click and never reset, and there's no drag handler; with `movable` on, the form never moves and from then on stops forwarding mouse-downs to its child.
- **Fixed.** Engine/source/gui/controls/gui3DProjectionCtrl.cpp:288 — `setAttachedTo` has a null default argument but ignores null (`if(target)`), so a control can't be detached from its object.

### Doc mistakes in the engine

- **Fixed.** Engine/source/T3D/gameMode.cpp:138 — `isALwaysActive` doc says "Returns if the GameMode is currently active" (copied from `isActive`).
- **Fixed.** Engine/source/T3D/gameMode.cpp:145 — `setAlwaysActive` doc says "Sets the active state of the GameMode" and documents a parameter named `active`; it sets the always-active flag and the parameter is `alwaysActive`.
- **Fixed.** Engine/source/T3D/SubScene.cpp:112 — `$SubScene::UnloadTimeoutMS` doc says it sets the unload delay; the variable is never read (see bugs).
- **Fixed.** Engine/source/T3D/SubScene.cpp:100 — `onLoadCommand` doc says the command runs when the subscene loads; it never runs.
- **Fixed.** Engine/source/T3D/SubScene.cpp:24-27 — `onLoaded`/`onUnloaded` docs say "has game mode implications"; they are called on every load/unload regardless of game modes.
- **Fixed.** Engine/source/T3D/assets/LevelAsset.cpp:410 — `getPreviewImageAsset` doc says it returns the full path of the preview image file; it returns the preview image asset ID.
- **Fixed.** Engine/source/module/moduleManager_ScriptBinding.h:51-52 — `registerModule` doc lists `@param moduleId` and `@param versionId`; the arguments are the module folder path and module file name.
- **Fixed.** Engine/source/gui/editor/guiParticleGraphCtrl.cpp:1158 — `getGraphColor` doc says the color is returned as "R G B"; it returns a LinearColorF, "r g b a".
- **Fixed.** Engine/source/gui/worldEditor/guiDecalEditorCtrl.cpp:796 — `deleteDecalDatablock` doc names the method `deleteSelectedDecalDatablock`.

## Batch 10: misc-4

### Bugs

- **Fixed.** Engine/source/gui/buttons/guiBitmapButtonCtrl.cpp:637-638 — `masked` hit test sets `fileXRange = bmp->getHeight(0)` and `fileYRange = bmp->getWidth(0)` (swapped), so the alpha lookup is wrong for any non-square image. Also `bmp` is dereferenced without a null check after the `setBitmap` retry at :632.
- **Fixed.** Engine/source/forest/forest.cpp:386 — `Forest::regenCells` calls `object->getData()->regenCells()` with no null check (`isDirty` at :381 does check), so it crashes on a forest with no data loaded.
- Engine/source/forest/editor/forestBrushTool.cpp:451 — `slope = mRadToDeg( mDot( right, normalVector ) )` converts a dot product (a sine of the slope), not an angle, to degrees; the `slopeMin`/`slopeMax` comparisons at :454-457 are therefore not in degrees (max about 57.3).
- **Fixed.** Engine/source/terrain/terrData.cpp:473,499 — `TerrainBlock::saveAsset` clears and writes dependency fields named "terrainMaterailAsset" (typo), while `TerrainAsset::setDataField` (T3D/assets/TerrainAsset.cpp:148) and terrData.cpp:1011 use "terrainMaterialAsset"; saved material dependencies are not recognised on load and old correctly-named ones are never cleared.
- **Fixed.** Engine/source/terrain/terrImport.cpp:164 — `TerrainBlock::import` uses `opacityMap->getWidth()` on the result of `ResourceManager::get().load( fileName )` without checking it loaded; a missing opacity file crashes.
- **Fixed.** Engine/source/terrain/terrImport.cpp:246-253 / :285-288 — when `terrainObjectId` is not an existing TerrainBlock, a new one is created, its `import()` return value is ignored, and it is registered and added to the scene even though `import()` returned false (no TerrainAsset for the generated levels/<name>.ter path), leaving a terrain with no file.
- Engine/source/T3D/guiObjectView.cpp:230-232,246 — `onStaticModified` checks for "orbitDistance", "minOrbitDistance", "maxOrbitDistance", but the fields are registered as "orbitDiststance", "minOrbitDiststance", "maxOrbitDiststance" (:183-188), so setting them never calls `setOrbitDistance` and the clamp is skipped.
- Engine/source/T3D/guiObjectView.cpp:336 — right-drag zoom does `mOrbitDist += delta * mCameraSpeed` with no clamp to min/max orbit distance, so the camera can zoom through or behind the model (negative distance).
- **Fixed.** Engine/source/T3D/guiObjectView.cpp:390,448 — `setObjectShape` / `setMountedShape` allocate a new `TSShapeInstance` without deleting the previous one, and the destructor never deletes either instance; every shape change leaks.
- **Fixed.** Engine/source/T3D/guiObjectView.cpp:141,160 — the alias fields `modelAsset` and `mountedModelAsset` have no `onSet`, so setting them stores the asset ID without loading a shape; a later `setShape`/`setMountedShape` with the same ID then returns early (:369, :428) and never creates the instance.
- **Fixed.** Engine/source/gui/utility/guiRenderTargetVizCtrl.cpp:102-104 — `dynamic_cast<Camera*>(mCameraObject)` is dereferenced without a null check, so a `cameraObject` that is not a Camera crashes in `onRender`.
- Engine/source/gui/controls/guiSliderCtrl.cpp:386 — fill bar width is `getWidth() * mValue`, using the raw value rather than its position within `range`; wrong for any range other than 0..1.
- **Fixed.** Engine/source/gui/editor/guiGraphCtrl.cpp:323 (also :340,:368,:383,:400) — range check `plotId > object->MaxPlots` lets plotId == 6 and negative IDs through to arrays of size 6 (only an AssertFatal guards it in debug builds).
- Engine/source/gui/buttons/guiIconButtonCtrl.cpp:381-440 — `onRender` has branches for Right, Left, Center and Bottom text but none for `TextLocTop`, so textLocation "Top" draws no text.
- **Fixed.** Engine/source/gui/theora/guiTheoraCtrl.cpp:229 — with `loop` on, `onRender` calls `play()` whenever the video is ready but neither playing nor paused, so `stop()` on a looping control is undone on the next frame.
- Engine/source/afx/forces/afxXM_Force.cpp:134 — `packData` writes `update_dt` only when it is negative (`writeFlag(update_dt < 0.0f)`), i.e. the condition is inverted; a positive `updateDT` never reaches clients, which fall back to -1 (1/30 s).
- Engine/source/afx/forces/afxXM_Force.cpp:263 — `pos_local += velocity` adds the velocity without multiplying by the step time, while acceleration is scaled by the step time; displacement therefore depends on the update rate.

### Doc mistakes in the engine

- **Fixed.** Engine/source/terrain/terrData.cpp:1308 — `baseTexSize` doc says "Size of base texture size per meter"; it is the total width/height in pixels of the base texture.
- **Fixed.** Engine/source/terrain/terrData.cpp:180-185 / :1310-1312 — `baseTexFormat` enum doc is the placeholder "Description" with "@ingroup ?", and the field doc is empty.
- **Fixed.** Engine/source/terrain/terrData.cpp:1504-1508 — `TerrainBlock::saveAsset` doc says it saves "to the specified file name" and documents a `fileName` parameter; the method takes no arguments and saves to the asset's own terrain file.
- **Fixed.** Engine/source/T3D/guiObjectView.cpp:185-188 — `minOrbitDiststance` and `maxOrbitDiststance` docs are swapped (min says "Maximum distance ... zoomed out", max says "Minimum distance ...").
- **Fixed.** Engine/source/T3D/guiObjectView.cpp:884-891 — `getMountedShape` example calls `getMounteShape()` (no such method) and the brief says it returns an id; it returns the asset ID. `getShape` example (:858) calls `getModel()` instead of `getShape()`.
- **Fixed.** Engine/source/gui/utility/guiRenderTargetVizCtrl.cpp:37-51 — class doc is copied from a button class ("The most widely used button class", example uses `buttonType` and `command`); the control shows a render target and has no button behaviour.
- **Fixed.** Engine/source/gui/game/guiChunkedBitmapCtrl.cpp:41-44,76-77 — class doc and `useVariable` doc describe showing the image named by a variable; `mUseVariable` is stored but never read.
- **Fixed.** Engine/source/gui/controls/guiSliderCtrl.cpp:126-129 — `useFillBar` and `fillBarColor` docs both say "Whether to render the tick marks." (copied from `renderTicks`).
- **Fixed.** Engine/source/gui/controls/guiSliderCtrl.cpp:120 — `ticks` doc says "Spacing between tick marks in pixels"; the code uses it as the number of tick marks (step = range / (ticks + 1)).
- **Fixed.** Engine/source/T3D/camera.cpp:1945 — `setTrackObject` doc says the offset is "added to the camera's position"; TrackObject mode never uses `mOffset` (only the orbit modes do). Enum doc at :56 says TrackObject keeps "a distance to remain from the object"; the camera does not move in that mode.
- **Fixed.** Engine/source/app/game.cpp:188-190 — `saveJournal` doc says "Save the journal to the specified file"; it calls `Journal::Record`, which starts recording to that file (and fails after canvas/connection creation).
- **Fixed.** Engine/source/app/mainLoop.cpp:258 — `$timeScale` doc says "Animation time scale"; it scales all simulation time (server, client and Sim events), not just animation.
- **Fixed.** Engine/source/platformSDL/sdlInputManager.cpp:1369 — `GameControllerMappingForIndex` doc says it returns NULL when out of range; it returns an empty string.
- **Fixed.** Engine/source/math/mathTypes.cpp:903 — `VectorDiv` example comment writes the division formula as "a * b = ( ax / bx, ... )".
- **Fixed.** Engine/source/console/consoleFunctions.cpp:2196,2211 — `displaySplashWindow`/`closeSplashWindow` say "only implemented on Windows"; there is an SDL implementation in windowManager/sdl/sdlSplashScreen.cpp.
- **Fixed.** Engine/source/T3D/decal/decalData.cpp:58 — `DecalData` class example sets `material = "DECAL_BulletHole";`, a field that no longer exists (it is `materialAsset`).
- **Fixed.** Engine/source/renderInstance/renderPassStateToken.cpp:40,46 (also renderFormatChanger.cpp:44) — refer to "game/core/scripts/client/renderManager"; the script is core/rendering/scripts/renderManager.tscript.

## Batch 11: Other-7

### Bugs

- **Fixed.** Engine/source/T3D/physics/physicsPlugin.cpp:192 — `physicsGetTimeScale` returns `PHYSICSMGR && PHYSICSMGR->getTimeScale()`, a bool, so script only ever gets 1 or 0 instead of the time scale (e.g. 0.25 comes back as 1).
- **Fixed.** Engine/source/math/mConsoleFunctions.cpp:474 — `mDecToBin` returns `ret.c_str()` of a local `String` that is destroyed on return (dangling pointer); it should copy into `Con::getReturnBuffer`.
- **Fixed.** Engine/source/math/mathTypes.cpp:1390 — `mDivS32` divides with no check for v2 == 0 (crash) or INT_MIN / -1; `mAddS32`/`mSubS32`/`mMulS32` (1364, 1372, 1381) also rely on signed overflow, which is undefined in C++.
- **Fixed.** Engine/source/gfx/gl/gfxGLDevice.cpp:1246 — `cycleResources` does `static_cast<GFXGLDevice*>(GFX)` without checking the active device type; on a D3D11 device (Windows builds with both renderers) it calls GL methods on a D3D object.
- **Fixed.** Engine/source/ts/loader/tsShapeLoader.cpp:38 and 1338 — `TSShapeLoader::isSupportedFormat` (and the `isSupportedFormat` console function) only search `smFormats`, and the only `addFormat` call anywhere registers "dts"; COLLADA and Assimp formats register through `TSShape::getRegistrations()` instead, so the function returns false for dae/fbx/gltf/obj.
- **Fixed.** Engine/source/app/net/serverQuery.cpp:2166 — when reading the server info string, the update test checks `si->statusString` instead of `si->infoString`, so `infoString` is only refreshed when `statusString` is NULL or different from the new info text.
- Engine/source/T3D/aiPlayer.cpp:1002 and Engine/source/T3D/AI/AICover.cpp:53 — `score += (p->getSize() + 1) / CoverPoint::NumSizes;` is integer division, so Prone and Crouch cover add 0 and only Stand adds 1; the intended 1/3, 2/3, 1 weighting is lost.
- **Fixed.** Engine/source/console/simManager.cpp:219-233 — `Sim::getScheduleDuration` and `Sim::getTimeSinceStart` walk `gEventQueue` without locking `gEventQueueMutex`, unlike `isEventPending`/`getEventTimeLeft`/`cancelEvent` beside them.
- **Fixed.** Engine/source/app/game.cpp:111 — `strToPlayerName` loops on `dStrlen(ret)` while `ret` (a fresh return buffer) is only partly written; it reads uninitialized bytes and only stops correctly because `ret[15]` and `ret[16]` were pre-set to 0. Counting `rptr - ret` would be correct.

### Doc mistakes in the engine

- **Fixed.** Engine/source/persistence/taml/taml_ScriptBinding.h:234 — `TamlWrite` says `compressed` "Defaults to 'true'", but the default argument at line 229 is `false`. It also says format "Can be set to 'binary'" and omits "json", which `_TamlFormatMode` supports.
- **Fixed.** Engine/source/core/color.cpp:577 and 594 — `getStockColorF`/`getStockColorI` say they return nothing for an unknown name; the `StringTable->EmptyString()` return converts through the `const char*` color constructors to `StockColor::colorF/colorI("")`, which warns and returns White.
- **Fixed.** Engine/source/console/consoleFunctions.cpp:2819 — `getTimestamp` documents "YYYY-mm-DD_hh-MM-ss", but the code builds the string with `String::ToString` and no zero padding (e.g. "2026-3-7_9-5-2").
- **Fixed.** Engine/source/math/mathTypes.cpp:1122 — `toEuler` says "get the rotation of a matrix", but it returns `_in.getForwardVector()`, not Euler angles.
- **Fixed.** Engine/source/math/mConsoleFunctions.cpp:477 and 482 — `mEulDegToAng` is documented "convert euler to degrees" and `mAngToEul` "convert degrees to euler"; they convert Euler degrees to axis-angle and axis-angle to Euler degrees.
- **Fixed.** Engine/source/T3D/physics/physicsPlugin.cpp:175 — `physicsSimulationEnabled`'s usage string is "physicsStopSimulation( String worldName )" (copy-paste); it takes no arguments.
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:79-87 — `WorldEditorAlignmentType` values say "Snap towards the higher/lower position on the X plane", but the only use (worldEditor.cpp:1015-1043) picks a fixed rotation applied when orienting the selection to the snapped surface normal; it does not move the snap position.
- **Fixed.** Engine/source/lighting/shadowManager.cpp:57 — `setShadowManager` is documented only by its parameter name, but its body is entirely commented out and it always returns true.

## Batch 12: Other-5

### Bugs

- **Fixed.** Engine/source/forest/editor/forestEditorCtrl.cpp:345-350 — `deleteMeshSafe` builds `elementAction` (an MEDeleteUndoAction that deletes the brush elements and the ForestItemData immediately) but never adds it to `compoundAction`, so it leaks and that part of the delete can't be undone.
- **Fixed.** Engine/source/forest/editor/forestEditorCtrl.cpp:333-338 (error at 336) — if ForestBrushSet isn't found, `deleteMeshSafe` returns after the forest items were already removed by the ForestDeleteUndoAction, leaking `compoundAction` and leaving the removal off the undo stack. The error text names `ForestBrushTool::_collectElements()` (copy-paste).
- **Fixed.** Engine/source/forest/editor/forestSelectionTool.cpp:205 — `deleteSelection` dereferences `mForest` (`mForest->getData()`) without a null check; only `mEditor` is checked.
- Engine/source/forest/forestRender.cpp:67-73 — the code that counts `smTotalCells` is commented out ("TODO: Fix stats"), so `$Forest::totalCells` is always 0 (and the profiler shows "Cells: 0").
- Engine/source/forest/forestRender.cpp:133 — `smAverageItemsPerCell` is reset at the start of every `prepRenderImage`, so `$Forest::averageCellItems` reflects only the last forest/render pass, unlike the other per-frame counters.
- Engine/source/renderInstance/renderImposterMgr.cpp:241-352 — the inner `for ( ; i < binSize; )` loop advances `i` inside `while (setupMat->setupPass(...))`, so after the first pass `i` is already past the material's instances and any further passes of a multi-pass imposter material draw nothing.
- **Fixed.** Engine/source/gui/editor/guiFilterCtrl.cpp:76 — `getValue` calls `dStrcat(buffer, value, 32)`; the size argument is the destination size (strlcat semantics), so the result is cut off at 31 characters (about four values) instead of using `sizeof(buffer)` (512).
- **Fixed.** Engine/source/gui/editor/inspector/field.cpp:793-799 — `setEditControl` (script default argument null) passes a null `mEdit` to `addObject`; `GuiControl::addObject` calls `object->getGroup()` first (guiControl.cpp:1889), so `setEditControl()` with no argument crashes.
- **Fixed.** Engine/source/gui/editor/guiInspector.cpp:341-347 and 368-398 — `inspectObject` fires `onPreInspectObject` and `onPostInspectObject`, then calls `addInspectObject`, which fires both again, so inspecting a new object calls each callback twice. Also both pass `mTargets[0]` only when `mTargets.size() > 1`, so `onPreInspectObject` gets NULL whenever zero or one object was being inspected (looks like `> 0` was meant).
- **Fixed.** Engine/source/gui/editor/guiInspector.cpp:1089 — `getInspectedGroup` indexes `getGroups()[key]` with no bounds check.
- **Fixed.** Engine/source/T3D/Scene.cpp:450-451 — `saveScene` uses the result of `AssetDatabase.acquireAsset<LevelAsset>` without a null check.
- **Fixed.** Engine/source/T3D/assets/ImageAsset.cpp:180 — `Con::warnf("(TypeImageAssetRef) - Failed to set asset Id '%d'.", pFieldValue)` passes a `const char*` to `%d`.
- **Fixed.** Engine/source/T3D/assets/ImageAsset.h:247 — `writeGenMips` writes `useMips` only when it is true, but the default is true, so `useMips = false` is never saved.
- **Fixed.** Engine/source/assets/assetBase_ScriptBinding.h:93 — `getStatusString` calls `object->getAssetErrstrn(...)`, which is a static (non-virtual) function, so it always uses AssetBase's table; type-specific codes (e.g. ImageAsset `TooManyMips` = 9) come back as "UnKnown" or "undefined error".
- **Fixed.** Engine/source/assets/assetTagsManifest.cpp:306-316 — `renameTag` copies the old tag's asset IDs into the new tag's `mAssets` but never adds `mAssetToTagDatabase` entries for the new tag, while `deleteTag` removes the old entries; per-asset queries (`hasTag`, `getAssetTag`, `getAssetTagCount`) then miss the tag, and `onTamlCustomWrite` (which writes from `mAssetToTagDatabase`) drops it on save.
- **Fixed.** Engine/source/assets/assetTagsManifest_ScriptBinding.h:81 and 110 — `getTag` and `getAssetTag` check only `tagIndex >= count`; a negative index is not rejected.
- **Fixed.** Engine/source/navigation/navMeshTools/navMeshTestTool.cpp:269-270 — `on3DMouseDown` calls `sbo->getAIController()` without checking `sbo`; `mPlayer` can be any SceneObject spawned by `spawnPlayer` (navMeshTestTool.cpp:43-60), so a non-ShapeBase spawn crashes on the next ground click.
- **Fixed.** Engine/source/gui/worldEditor/guiMissionArea.cpp:87 and 156 — `mBitmap` (the 256x256 render target) is created only in the constructor and set to NULL in `onSleep`; after the control has slept once, `updateLevelBitmap` (line 344) attaches a null texture and the map is gone for good.
- **Fixed.** Engine/source/gui/editor/guiDebugger.cpp:89 — `getCurrentLine` uses `dSprintf(ret, sizeof(ret), ...)` where `ret` is a `char*`, so the "file\tline" result is cut to 7 characters.
- **Fixed.** Engine/source/gui/editor/guiDebugger.cpp:519-521 and 526-528 — `setBreakPosition` and `setBreakPointStatus` (`setBreak`/`removeBreak`) only check `line > size`; line 0 indexes `mFileView[-1]` (U32 wrap).
- **Fixed.** Engine/source/postFx/postEffectVis.cpp:304 — `onWindowClosed` runs `Con::evaluate("%i.schedule( 1, \"delete\" );")` without ever substituting the window ID, so the closed window is never deleted (and a broken statement is evaluated).
- **Fixed.** Templates/BaseGame/game/tools/forestEditor/forestEditToolbar.ed.gui:318 (shipped script, not engine) — the hardness slider command has an extra ")" (`$ThisControl.getValue() / 100);`), so it doesn't parse.

### Doc mistakes in the engine

- **Fixed.** Engine/source/navigation/guiNavEditorCtrl.cpp:122-123 — `getMesh` is documented as "Select a NavMesh object."; it returns the selected mesh's ID.
- **Fixed.** Engine/source/navigation/guiNavEditorCtrl.cpp:352-353 — `setDrawMode` is documented as "Deselect whatever is currently selected in the editor."
- **Fixed.** Engine/source/gui/editor/inspector/field.cpp:1091 — `setEditControl` is documented as "Reset to default value." (copied from `reset`).
- **Fixed.** Engine/source/T3D/Scene.cpp:750, 783, 790, 797 — `getObjectsByClass`, `dumpUtilizedAssets`, `getOriginatingFile` and `getLevelAsset` all carry the copied doc "Get the root Scene object that is loaded" and a wrong `@return`.
- **Fixed.** Engine/source/T3D/Scene.cpp:804-806 — `Scene::save` uses `@param True on success...` where `@return` is meant, and `saveSubScenes` is undocumented.
- **Fixed.** Engine/source/T3D/Scene.cpp:683-684 — `getScene` says it gets the root scene, but it takes a scene index.
- **Fixed.** Engine/source/T3D/Scene.cpp:107 — the `Scene::onSaving` callback is documented as called when a scene is saved, but `onSaving_callback` is never invoked; `saveScene` only calls `onSaving` on the scene's child objects (Scene.cpp:422-428).
- **Fixed.** Engine/source/environment/VolumetricFog.cpp:1308-1350 — the `SetFog*` method docs read "@brief ...\n\n." (stray period on its own paragraph) and use `@params`, which isn't a Doxygen command, so the parameter docs are lost.
- **Fixed.** Engine/source/gui/editor/guiDebugger.cpp:106-108 — `setBreakPosition` is documented as "Set a breakpoint at the specified line." (same as `setBreak`); it only marks a line where a breakpoint can be set.
- **Fixed.** Engine/source/app/banList.cpp:215 — the `addAbsolute` example passes `$pref::Server::KickBanTime` (a duration) as the absolute ban-end time.
- **Fixed.** Engine/source/app/banList.cpp:120-147, 251-283 — `removeBan` and `isBanned` document a `transportAddress` parameter, but the implementation ignores it and matches only `uniqueId` (`isTAEq` is never called).
- **Fixed.** Engine/source/assets/assetTagsManifest_ScriptBinding.h:34-37 — `renameTag` documents `@param tagName` but the parameter is `oldTagName`; `getTag`/`getAssetTag` say they return NULL when invalid but return an empty string.
- **Fixed.** Engine/source/postFx/postEffectVis.cpp:311 — the error message says the window "was found" where "was not found" is meant.
- **Fixed.** Engine/source/util/settings.cpp:489-725 — Settings method docs are only usage lines (e.g. "settingObj.endGroup();"); `findFirstValue`/`findNextValue` return setting names, not values, despite their names.
- **Fixed.** Engine/source/T3D/assets/ImageAsset.cpp:278-279 — `useMips` ("Generate mip maps?") and `isHDRImage` ("HDR Image?") are documented as if they affect loading, but nothing reads them when textures are created.
- **Fixed.** Engine/source/T3D/assets/ShapeAnimationAsset.cpp:135, 141-142 — `isBlend` is documented as a blend flag but is never read; `padRotation`/`padTransforms` are passed to `addSequence` but can't take effect because the asset copies a sequence within the same shape (defaults never differ).

## Batch 13: FX

### Bugs

- Engine/source/T3D/fx/lightning.cpp:246 — `LightningData::numThunders` is set to 0 in the constructor and never assigned anywhere else (only read at :560, :582, :652), so `scheduleThunder` always returns early and no `ThunderSoundAsset` ever plays.
- Engine/source/T3D/fx/splash.cpp:393 — `mDelayMS` is computed from `delayMS`/`delayVariance` but never read, so SplashData.delayMS and delayVariance have no effect.
- Engine/source/T3D/fx/splash.cpp:397 — `mHeight` is copied from SplashData.height but never read; the field does nothing.
- Engine/source/T3D/fx/splash.cpp:694-703 — the splash sound is played inside `spawnExplosion()`, after `if( !mDataBlock->explosion ) return;`, so SplashData.SoundAsset is silent unless SplashData.Explosion is also set.
- Engine/source/T3D/fx/particleEmitter.cpp:1636 (and afx/ce/afxParticleEmitter.cpp:1141, :1223, :1453, :1592) — the billboard start angle from ParticleData.angle/angleVariance is stored in `orientDir.x`, but `setupBillboard` (particleEmitter.cpp:2059) never reads it, so both fields have no visible effect.
- **Partly fixed:** only the gathered particles are drawn now (no uninitialised vertices); emitters with one fade flag are still dropped. Engine/source/afx/util/afxParticlePool_T3D.cpp:178 and :201 — the first loop skips emitters unless both poolDepthFade and poolRadialFade are set (`!a || !b`), the second skips emitters with either set; an emitter with exactly one flag set is in neither, so its particles are dropped, yet `n_parts*4` vertices (including the unfilled part of tempBuff) are still copied and drawn (:256, :460). The first test was probably meant to be `!a && !b`.
- Engine/source/afx/util/afxParticlePool_T3D.cpp:185-188 — `min_d` starts at 0 and is only lowered by `else if (dist < min_d)`, which can never be true for a distance, so the depth range always starts at 0.
- **Fixed.** Engine/source/T3D/fx/explosion.cpp:1349 — `numDebris` is a U32 computed as `debrisNum + randI(-debrisNumVariance, debrisNumVariance)`; onAdd (:586-593) only clamps each to 1000 and never enforces variance <= debrisNum, so variance > debrisNum can wrap to a huge count.
- **Fixed.** Engine/source/T3D/fx/explosion.cpp:1363 — debris always uses `debrisList[0]`, though `hasDebris` (:1324-1331) checks all slots; with slot 0 empty and another slot set this dereferences null.
- Engine/source/forest/forestWindEmitter.cpp:113 — `if ( mLastGustTime < simTime + turbFreq*1000 )` sits inside `if ( mLastGustTime < simTime )` and is therefore always true, so turbulenceFrequency has no effect and turbulence is just added at every gust.
- Engine/source/forest/forestWindMgr.cpp:229-236 — `getGlobalWind()` returns the first non-radial emitter without checking `isEnabled()`, so a disabled (windEnabled = 0) global ForestWindEmitter still sets the particle wind velocity (:128-135).

### Doc mistakes in the engine

- **Fixed.** Engine/source/T3D/fx/particle.cpp:735 — documented as "Reloads this particle." but the body of `ParticleData::reload` is entirely commented out; it does nothing.
- **Fixed.** Engine/source/T3D/fx/splash.cpp:111 — SoundAsset doc "Sound to play when splash, splashes." omits that it only plays when an explosion is set (see bug above), and is garbled.
- **Fixed.** Engine/source/T3D/fx/splash.cpp:115-116 — delayMS is documented as delaying the start of the effect; the value is never used.
- **Fixed.** Engine/source/T3D/fx/splash.cpp:122 — height "Height for the splash to reach." — the value is never used.
- **Fixed.** Engine/source/T3D/fx/lightning.cpp:263-265 — ThunderSoundAsset "Sounds for thunder." — they never play (numThunders bug).
- **Fixed.** Engine/source/T3D/fx/particleEmitter.cpp:303-304 — textureName doc says it overrides "ParticleData::textureName"; that field no longer exists (it is ParticleData.textureAsset).
- **Fixed.** Engine/source/T3D/fx/particle.cpp:161-162 — lifetimeVarianceMS says "from 0 - lifetimeMS", but onAdd (:476-479) forces it below lifetimeMS (lifetimeMS - 1).
- **Fixed.** Engine/source/forest/forestWindEmitter.cpp:251 — gustFrequency "The frequency of gusting in seconds" — it is the interval between gusts (`simTime + gustFrequency*1000`), not a frequency.
- **Fixed.** Engine/source/T3D/fx/explosion.cpp:442-443 — debrisNumVariance says "must be from 0 - debrisNum" but nothing enforces it (see bug).

## Batch 14: Other-6

### Bugs

- **Fixed.** `Engine/source/math/util/tResponseCurve.cpp:54` — `SimResponseCurve::addPoint(value, time)` calls `mCurve.addPoint(value, time)`, but `ResponseCurve::addPoint` takes `(position, value)`. The script's `value` becomes the key and `time` becomes the stored value, so `getValue(time)` looks up the wrong axis.
- `Engine/source/T3D/AI/AICover.cpp:53` and `Engine/source/T3D/aiPlayer.cpp:1002` — `score += (p->getSize() + 1) / CoverPoint::NumSizes;` is integer division: Prone and Crouch add 0 and only Stand adds 1, not the intended 1/3, 2/3, 1.
- **Fixed.** `Engine/source/T3D/pathShape.cpp:108` — `if(!Parent::onAdd() && !mDataBlock) return false;` uses `&&`. A failed parent onAdd is ignored when a datablock exists, and a missing datablock gets past the check and is then dereferenced (`mDataBlock->mUseEase`, line ~121).
- **Fixed.** `Engine/source/T3D/pathShape.cpp:235` and `:361` — `onNode()` gets the absolute knot number `int(mPosition)`, but `mSpline.getKnot(node)` indexes relative to the window (`mNodeBase`). Once knots have been popped or pushed past the window, the wrong knot's hit command runs, or the index is out of range.
- **Fixed.** `Engine/source/gui/editor/inspector/dynamicGroup.cpp:247` — `Con::evaluatef("%d.dynamicField = \"defaultValue\";", target->getId(), buf)` ignores `buf`. The field is always named `dynamicField`, while `onFieldAdded` is told the generated unique name (`dynamicField001`, ...).
- **Fixed.** `Engine/source/gui/editor/inspector/dynamicField.cpp:207` — `"%d.apply("");%d.inspectGroup();"` has two `%d` but three arguments. `newFieldName` (a string pointer) fills the second `%d`, so the delete button's command calls `inspectGroup()` on a garbage ID. The `""` also concatenates away, so the command is `apply()` with no argument.
- `Engine/source/gui/editor/inspector/dynamicGroup.cpp:267` — `GuiInspectorDynamicGroup::removeDynamicField` has an empty body. It's exposed to script but does nothing.
- **Fixed.** `Engine/source/gui/controls/guiDecoyCtrl.cpp:140` — `onMouseMove` checks `if (parent)` before calling `parent->onMouseMove`, then calls `parent->globalToLocalCoord` unconditionally, so a null parent is dereferenced.
- **Fixed.** `Engine/source/T3D/gameMode.cpp:355` — `GuiInspectorTypeGameModeList::setValue` only ever ticks checkboxes (`setStateOn(true)`) and never clears them. When the field shows a different value, boxes from the previous value stay ticked.
- **Fixed.** `Engine/source/T3D/assets/GameObjectAsset.cpp:164` — `setScriptFile` compares the new path against `mTAMLFile` instead of `mScriptFile`. Setting scriptFile to the TAML file's path is ignored, and setting it to its current value still refreshes.
- **Fixed.** `Engine/source/T3D/assets/GUIAsset.cpp:186` — `getAssetIdByGUIName` allocates `new AssetQuery()` and never deletes it, so every call leaks it.
- `Engine/source/T3D/assets/ScriptAsset.cpp:214` — `execScript` calls `acquireAsset` and returns without `releaseAsset`. Each call leaks an acquisition, so the asset can never auto-unload.
- **Fixed.** `Engine/source/T3D/gameBase/gameConnection.cpp:1576` — `play3D` with a null transform calls `play2D(assetId)` but doesn't return. It then posts a second event and, when there's a control object, dereferences the null `transform` (`transform->getColumn`). Only reachable from C++; the script binding always passes a matrix.
- **Fixed.** `Engine/source/gui/worldEditor/worldEditor.cpp:1743` — the NotesObject text fade is `fade = -((dist - 50) / 50)`, which is negative between 50 and 100 units. `noteTextColor.alpha = 255 * fade` then wraps to a large U8 instead of fading. It was probably meant to be `1 - (...)`.
- `Engine/source/renderInstance/renderTerrainMgr.cpp:158` — in the shadow-pass branch, the `inst` iterator is declared outside `while (overideMat->setupPass(...))`. After the first pass it is at `end()`, so later passes of a multi-pass override material draw nothing (and add nothing to `$TerrainBlock::overrideCells`).
- **Fixed.** `Engine/source/gui/controls/guiBitmapBarCtrl.cpp:80` — the destination size comes from `updateRect` (the dirty/clip rect) instead of the control's extent. When only part of the control is redrawn, the bar is drawn at the wrong size.
- **Fixed.** `Engine/source/assets/assetQuery_ScriptBinding.h:77` and `:80` — `getAsset` only checks `resultIndex >= size()`, so the default `-1` or any negative index reads out of bounds. The out-of-bounds warning also passes an S32 to `%s`.
- **Fixed.** `Engine/source/persistence/taml/taml.cpp:170` — the `JSONStrict` field is bound to `Offset(mBinaryCompression, Taml)`. Setting JSONStrict changes binary compression, and reading it returns the compression flag.
- **Fixed.** `Engine/source/persistence/taml/taml.cpp:549` — the binary auto-format check uses `pEndOfFilename - xmlExtensionLength` instead of `binaryExtensionLength`. It only works while both extensions have the same length (the defaults "taml"/"baml").
- **Fixed.** `Engine/source/module/moduleDefinition.cpp:94` — the `CriticalMerge` field's setter is `&setDeprecated`. Setting CriticalMerge in a module file sets `Deprecated` instead, and `mCriticalMerge` can't be set from script or TAML.
- **Fixed.** `Engine/source/module/moduleDefinition.cpp:115` — the `Priority` field has offset 0 with `defaultProtectedGetFn`. Reading `%module.Priority` interprets the first bytes of the object (the vtable pointer) as an F32 instead of returning `mPriority`.
- **Fixed.** `Engine/source/module/moduleManager.cpp:1742` — `if ( criticalMergeOnly && pSourceModuleDefinition->getCriticalMerge() ) continue;` is inverted. The comment says to skip modules *not* flagged critical, but it skips the critical ones and merges the rest.
- **Fixed.** `Engine/source/forest/editor/forestBrushElement.cpp:231` — `ForestBrushGroup::onAdd` logs an error when `ForestBrushSet` isn't found and then calls `forestBrushSet->addObject(this)` on the null pointer anyway.
- **Fixed.** `Engine/source/navigation/navMeshTools/offMeshConnTool.cpp:69` — new links are created with `addLink(start, end, mBiDir, mLinkRadius)`, so their flags default to 0. The flags set through `setLinkProperties` (`mLinkCache`) are ignored, even though `onLinkSelected` then reports `mLinkCache`'s flags for the new link.
- `Engine/source/T3D/AI/AIController.cpp:923` — `mMax((db->maxSteeringAngle - mFabs(movePtr->yaw) / db->maxSteeringAngle), 0.75f)`. Because of operator precedence this is `max - |yaw|/max`, not `(max - |yaw|)/max`. With typical steering angles (< 1 rad) forward speed is always cut to about maxSteeringAngle even when driving straight, and with angles above 1 it can exceed 1.

### Doc mistakes in the engine

- **Fixed.** `Engine/source/util/undo.cpp:527` — `UndoAction::redo` doc says "Reo action contained in undo." (typo; it also says "in undo" for redo).
- **Fixed.** `Engine/source/T3D/assets/CubemapAsset.cpp:119-123` — CubemapAsset's componentName/componentClass/friendlyName/componentType/description docs describe a "component". They were copied from the component asset, and the engine never reads these fields.
- **Fixed.** `Engine/source/T3D/assets/TerrainMaterialAsset.cpp:527`, `:534`, `:545` — `getScriptPath`, `getMaterial` and `getFXMaterialDefinition` all reuse `getAssetIdByMaterialName`'s doc ("Queries the Asset Database ... @return The AssetId ..."), which is wrong for all three.
- **Fixed.** `Engine/source/T3D/assets/ShapeAsset.cpp:226` — `constuctorFileName` (field name also misspelled) is documented as "Path to the shape file we want to render"; it's the constructor script file.
- **Fixed.** `Engine/source/T3D/assets/GameObjectAsset.cpp:117` — `gameObjectName` doc says it "Defines the created object's class", but `mGameObjectName` is never read.
- **Fixed.** `Engine/source/persistence/taml/taml_ScriptBinding.h:234` — `TamlWrite` doc says `compressed` defaults to 'true'; the default in the binding is `false` (line 229).
- **Fixed.** `Engine/source/gfx/gfxCardProfile.cpp:244` — `GFXCardProfilerAPI::getBestDepthFormat` doc says "Returns the card name."; it returns "GFXFormatD16" or "GFXFormatD24S8".
- **Fixed.** `Engine/source/T3D/gameBase/gameConnectionEvents.cpp:71` — `SetMissionCRCEvent` doc says it is used "to send a 3D sound event over the network" (copied from Sim3DAudioEvent).
- **Fixed.** `Engine/source/console/simDatablock.cpp:43` — `SimDataBlock`'s ConsoleDocClass is an empty skeleton: blank `@brief`, blank `@ingroup` and two empty `@section`s.
- **Fixed.** `Engine/source/gui/editor/guiRectHandles.cpp:61` — `handleColor` reuses `useCustomColor`'s doc ("Use given custom color for handles."); it's the color itself.
- **Fixed.** `Engine/source/T3D/assets/TerrainAsset.cpp:461` — `GuiInspectorTypeTerrainAssetPtr` doc says "Inspector field type for Material Asset Objects".
- **Fixed.** `Engine/source/T3D/assets/SubSceneAsset.cpp:129` — the SubScene asset field's "create new" button has the tooltip "Test play this sound" (copied from the sound asset field).

## Batch 15: SFX

### Bugs

- Engine/source/sfx/sfxEnvironment.cpp:241 and :270 — `packData`/`unpackData` skip `reflectionsPan` and `lateReverbPan`, so a client that receives an SFXEnvironment datablock from the server always gets 0 0 0 pans.
- **Fixed.** Engine/source/sfx/sfxEnvironment.cpp:57 — `SFXEnvironment::REVERB_REFLECTIONSDELAYSCALE` is registered with `&sReverbFlagReflectionsScale` (0x002) instead of the 0x004 value, so it equals `REVERB_REFLECTIONSSCALE`.
- Engine/source/sfx/sfxSystem.cpp:259 — `getProviderNameFromType` lists names as OpenAL, DirectSound, XAudio, but the enum (sfxCommon.h:57) is OpenAL=0, XAudio=1, DirectSound=2. `$pref::SFX::provider = "XAudio"` therefore selects the DirectSound type (and vice versa) in `getBestProviderChoice` (line 318), and the device line printed at :682 shows the wrong name.
- Engine/source/sfx/sfxSource.cpp:551 — fade-in/fade-out overlap midpoint is `mFadeOutPoint + ( mFadeInPoint - mFadeOutPoint / 2 )`; operator precedence makes it not the midpoint (should be `( mFadeInPoint + mFadeOutPoint ) / 2`).
- **Fixed.** Engine/source/scene/mixin/scenePolyhedralObject.impl.h:363 — `_setPoint` calls `dSscanf( data, "%g %g %g %g", ...)` with only three destination pointers; a "point" string with four numbers writes through a missing argument (undefined behavior).
- **Fixed.** Engine/source/scene/mixin/scenePolyhedralObject.impl.h:47-58 — `plane`, `point`, `edge` are registered with offset 0, TypeRealString and `defaultProtectedGetFn`, so reading `%obj.point` from script (SimObject::getDataField, simObject.cpp:1294) makes the console read the object's first bytes (vtable) as a String.
- Templates/BaseGame/game/core/sfx/scripts/audioEnvironments.tscript:120 and :174 — `reflectionsPan = "0.2 0.0 -0.2";` style assignments set only element [0] of the 3-element array field (TypeRangedF32 parses one float, consoleTypes.cpp:488), so the y and z pans are never set.
- Engine/source/sfx/openal/sfxALDevice.cpp:823 — `reconnectDevice` is never called anywhere, so the only engine read of `$pref::SFX::frequency` (line 849) is dead; the device is opened with a NULL attribute list (line 492) and the pref is just overwritten with the device rate (line 523).
- **Fixed.** Engine/source/sfx/sfxDevice.h:163 — `SFXDevice::getName()` returns a reference to the temporary String returned by `mProvider->getName()` (gcc warns -Wreturn-local-addr), so the caller reads a destroyed string. (Found while fixing the batch bugs.)

### Doc mistakes in the engine

- **Fixed.** Engine/source/sfx/sfxEnvironment.cpp:157 — `reverbGainLF` doc says "Reverb Gain to high frequencies"; it is the low-frequency gain.
- **Fixed.** Engine/source/sfx/sfxEnvironment.cpp:163 — `reverbDecayLFRatio` doc says "High frequency decay time ratio"; it is the low-frequency ratio.
- **Fixed.** Engine/source/sfx/sfxEnvironment.cpp:183 — `reverbModDepth` doc says "Reverb Modulation time."; it is modulation depth.
- **Fixed.** Engine/source/sfx/sfxEnvironment.cpp:48-97 — the REVERB_* constant docs refer to `SFXEnvironment::flags`, `envSize`, `airAbsorptionHF` and `decayHFRatio`; SFXEnvironment has no flags or envSize field, and the real fields are `airAbsorbtionGainHF` and `reverbDecayHFRatio`. Nothing reads these constants.
- **Fixed.** Engine/source/sfx/sfxSource.cpp:1687 — `getParameter` doc says `0<=index<=getParameterCount()`; the valid range is `index < getParameterCount()`.
- **Fixed.** Engine/source/sfx/sfxPlayList.cpp:343 — `repeatCount` doc "Number of times to loop this slot" is off by one: the slot plays repeatCount times in total (sfxController.cpp:610-618), so 2 plays twice, and 0 and 1 both play once.
- **Fixed.** Engine/source/sfx/sfxSystem.cpp:1441 — `sfxGetProviderType` doc lists "Null" but the enum value name is "NullProvider".
- **Fixed.** Engine/source/sfx/sfxDevice.cpp:43 — `$pref::SFX::bitrate` doc "The devices bitrate." implies a setting; the engine only writes it (sfxALDevice.cpp:524) and never reads it. Templates/BaseGame/game/data/defaults.tscript:100-112 comments likewise say frequency/bitrate set the mixing buffer format, which they don't.

## Batch 16: Other-2

### Bugs

- **Fixed.** Engine/source/gui/editor/guiEditCtrl.cpp:2696 and :2726 — `readGuides`/`writeGuides` log an invalid axis with `'%s'` but pass the S32 `axis`; undefined behaviour (likely crash) on a bad axis. `clearGuides` (:2746) correctly uses `%i`.
- **Fixed.** Engine/source/gui/editor/guiEditCtrl.cpp:1338 — `loadSelection` returns on "could not find 'guiClipboard'" before restoring `$Con::redefineBehavior` (:1343), leaving it set to "renameNew" for the rest of the session.
- **Fixed.** Engine/source/gui/editor/guiEditCtrl.cpp:1186 and :1191 — justify right/bottom use `maxX - width + 1` / `maxY - height + 1` where `maxX`/`maxY` are already exclusive (left + width), so every control, including the outermost one, ends up one pixel further right/down.
- Engine/source/gui/editor/guiEditCtrl.cpp:2408 and :2416 — `controlInspectPreApply`/`controlInspectPostApply` have no callers anywhere in the engine, so the `onControlInspectPreApply`/`onControlInspectPostApply` callbacks never fire, although the shipped GUI editor (guiEditorUndo.ed.tscript:601, :610) implements them for undo.
- **Fixed.** Engine/source/environment/editors/guiMeshRoadEditorCtrl.cpp:1543 — `setSelectedRoad` tests `mSelRoad != road` right after assigning `mSelRoad = road`, so it is always false and the selected node index is never reset when the road changes. Same at guiRiverEditorCtrl.cpp:1205 (`setSelectedRiver`).
- **Fixed.** Engine/source/environment/editors/guiMeshRoadEditorCtrl.cpp:1463 — `deleteSelectedNode` deletes a node without setting `mIsDirty` (the River editor's version does, guiRiverEditorCtrl.cpp:1123), so deleting a node from a road (that keeps 3+ nodes) doesn't mark the level as needing a save.
- Engine/source/environment/editors/guiMeshRoadEditorCtrl.cpp:219 and guiRiverEditorCtrl.cpp:177 — `HoverNodeColor` is registered but never read; its only use is commented out (guiMeshRoadEditorCtrl.cpp:1368, guiRiverEditorCtrl.cpp:1065).
- Engine/source/gui/worldEditor/gizmo.cpp:250-251, :257 — `GizmoProfile.allowSnapScale`, `scaleSnap` and `renderSolid` are registered but never read (renderSolid's use at :1873 is commented out).
- Engine/source/gui/worldEditor/gizmo.cpp:1091 — `mProfile->forceSnapRotations && event.modifier | SI_SHIFT`: `|` makes the right side always non-zero. It behaves as "always snap when forced" only by accident; almost certainly meant `&` or no modifier test.
- Engine/source/T3D/assets/SoundAsset.cpp:594-628 — `buildDescription` copies `mFadeInEase` (:625) but never `mFadeOutEase`, so `SoundAsset.fadeOutEase` has no effect. (It also assigns `mSourceGroup` twice and never copies `mParameters`.)
- **Fixed.** Engine/source/T3D/assets/SoundAsset.cpp:458 — `_onResourceChanged` returns as soon as the path differs from any slot, so for an asset with fewer than 12 identical slots (every real asset) a changed sound file never triggers `refreshAsset()`; hot reload is dead.
- Engine/source/T3D/assets/SoundAsset.cpp:299 and :305 — `fadeTimeIn`/`fadeTimeOut` use `PositiveFloat`, which clamps -1 to 0, but the docs (and the constructor default of -1 at :193-194) say -1 means "use the track's own fade time". Setting -1 from script/inspector is impossible.

### Doc mistakes in the engine

- **Not a bug:** per-sound rolloff is passed to the voice (sfxSound.cpp) and used by OpenAL, as the doc says. Engine/source/sfx/sfxDescription.cpp:357-361 — `rolloffFactor` doc says per-sound rolloff is supported on OpenAL; no code reads `SFXDescription::mRolloffFactor` (sfxSource.cpp:919 and the AL voice use the global/device rolloff), so it has no effect on any device.
- **Fixed.** Engine/source/sfx/sfxDescription.cpp:247-252 — `useHardware` doc says the sound system will try to allocate the voice in hardware; the per-description flag is only copied and networked, never read by a device (OpenAL uses its own device-level `mUseHardware`).
- **Fixed.** Engine/source/T3D/assets/SoundAsset.cpp:337-338 (and sfxPlayList.cpp:342-343) — `repeatCount` "Number of times to loop this slot": the controller (sfxController.cpp:177-181, :608-622) uses it as the total play count (3 plays the slot 3 times; 0 or 1 plays it once), not extra loops.

## Batch 17: afxEffects

### Bugs

- Engine/source/afx/afxEffectVector.cpp:161,182 — `use_inherited_timing` is initialised to false and never set, so the inherited timing built from `inheritGroupTiming` is never selected. Even if it were, it is only used for the `requiresStop` test; `afxEffectWrapper::ew_create` still copies `ewd->ewd_timing`. `inheritGroupTiming` and the group's delay/lifetime/fadeInTime/fadeOutTime therefore have no effect.
- Engine/source/afx/afxEffectWrapper.cpp:441,513 with afxEffectDefs.h:108 — `inherit_timing` is packed with `TIMING_BITS` = 2 bits, but its flags go up to `TIMING_FADE_OUT` = BIT(3), so the fade-in and fade-out bits are lost on clients.
- **Fixed.** Engine/source/afx/afxEffectVector.cpp:178 — `Con::warnf("... %s::inheritGroupTiming ...")` has a `%s` with no argument (undefined behaviour); presumably meant `ewd->getName()`.
- **Fixed.** Engine/source/afx/afxEffectVector.cpp:149-199 — a temp-clone wrapper datablock (made for substitutions) is only deleted when `effect_enabled` is false. If it is enabled but fails the ranking, LOD, exec-condition or will_stop test, no wrapper takes ownership and the clone leaks.
- Engine/source/afx/afxEffectWrapper.cpp:243 (and afxEffectGroup.cpp:155) — `lifetime` uses the `PositiveFloat` validator, so setting it to `$AFX::INFINITE_TIME` (-1, arcaneFX.cpp:164) is clamped to 0 with an error. The "run until stopped" lifetime (constructor default -1) can no longer be set from script, e.g. to override an inherited value.
- Engine/source/afx/afxEffectWrapper.cpp:1019,1028 — the orientation and aim (posConstraint2) constraints are sampled with `pos_cons_def.mHistory_time`, so a `#history(...)` on orientConstraint or posConstraint2 is ignored and the position constraint's history age is used instead.
- **Fixed.** Engine/source/afx/ea/afxEA_CollisionEvent.cpp:170-171 — `Con::getArgBuffer(64)` is followed by `dSprintf(arg_buf, 256, ...)`; the size passed is larger than the buffer.
- Engine/source/afx/ea/afxEA_Projectile.cpp:95 — `impacted` is only ever set to false (lines 77, 226), so a projectile effect without isConstraintSrc/ghostIsConstraintSrc never reports done from `isDone()` and stays until the choreographer ends it.
- Engine/source/afx/afxResidueMgr.cpp:183 — interior zodiac residue builds its vertical range as `(vrange_dn, vrange_dn)`; the second value should be `vrange_up` (stored at line 433).
- Engine/source/afx/ea/afxEA_Model.cpp:144-147 with afxResidueMgr.cpp:451 — the model is handed to `afxResidueMgr::add` and the effect drops its pointer, but `add` returns without taking it when residues are disabled (`m_max_residue_objs == 0`) or there is no manager, so the afxModel is leaked and stays in the scene.
- **Fixed.** Engine/source/afx/ce/afxParticleEmitter.cpp:1353,1357,1470 — `init_paths` pushes to `epaths` only for paths with points, but fills `epath_points[i]` by datablock index; `sub_preCompute` reads `epath_points[i]` with the `epaths` index. A path datablock with no points before others shifts the two out of step (wrong points, or a null dereference).
- Engine/source/afx/ea/afxEA_SpotLight_T3D.cpp:94,110 — `mRange` is clamped to at least 0.05 but `mLight->setRange()` is given the unclamped `db->mRange`, so a range of 0 still reaches the light.

### Doc mistakes in the engine

- **Fixed.** Engine/source/afx/ce/afxAnimClip.cpp:142-145 — `ignoreDisabled` is documented as "A synonym for ignoreLiving" but writes `ignore_disabled` (same as `ignoreCorpse`); `ignoreEnabled` says "A synonym for ignoreCorpse" but writes `ignore_enabled` (same as `ignoreLiving`). The two are swapped.
- **Fixed.** Engine/source/afx/ce/afxModel.cpp:212-215 — `forceOnMaterialFlags` and `forceOffMaterialFlags` are documented as "deprecated", but they are still applied to the model's material list (afxModel.cpp:499-513). The other "Deprecated" group fields, and `fogMult`, are never read.
- **Fixed.** Engine/source/afx/afxConstraint.cpp:94-106 — the comment listing constraint spec forms says `object.NAME`, `effect.NAME`, but the parser uses `#scene.NAME` and `#effect.NAME` (lines 49-51, 219-238).
- **Fixed.** Engine/source/afx/ce/afxPlayerMovement.cpp:72 — enum doc has `@ingroup afxPlayerMovemen` (typo, missing "t").
- **Fixed.** Engine/source/afx/ce/afxZodiac.cpp:211-214 — `interiorIgnoreOpaque` and `interiorIgnoreTransparent` have empty docs; their flags (`INTERIOR_OPAQUE_IGNORE`, `INTERIOR_TRANSP_IGNORE`) are never tested by any zodiac renderer, so the fields do nothing.

## Batch 18: misc-3

### Bugs

- **Fixed.** Engine/source/util/messaging/messageForwarder.cpp:80 — `MessageForwarder::onMessageReceived` re-dispatches to `queue` (the queue it received on) instead of `mToQueue`, so with `toQueue` set every plain message is sent back to the forwarder's own queue without end (unbounded recursion). `onMessageObjectReceived` (line 87) correctly uses `mToQueue`.
- Engine/source/T3D/lightDescription.cpp:207-226 — `LightDescription::submitLight` only passes `brightness` to the light inside the `if ( animationData )` branch; without an `animationType` the projectile light always uses LightInfo's default brightness of 1 and the `brightness` field has no effect.
- Engine/source/T3D/lightDescription.cpp:122 — `LightManager::initLightFields()` adds the advanced-lighting fields (iesProfile, texSize, overDarkFactor, shadowSoftness, shadowType, cookie, ...) to LightDescription, but their setters/getters (lighting/advanced/advancedLightManager.cpp:200-260) `dynamic_cast` the object to ISceneLight, which a SimDataBlock never is, so setting them is silently dropped and reading returns "".
- Engine/source/T3D/spotLight.cpp:102-103 — `innerAngle`/`outerAngle` use `CommonValidators::DegreeRangeQuarter` (-90..90), but `_conformLights` (line 135) allows an outer cone angle up to 179; the validator clamps valid wide cones to 90 and accepts negative angles.
- Engine/source/T3D/lighting/reflectionProbe.cpp:278 — `_setRadius` sets `mObjScale` from `mRadius` before the new value is stored (the setter returns true and the field write happens afterwards), so a sphere probe's scale always lags one assignment behind its radius.
- **Fixed.** Engine/source/T3D/examples/renderShapeExample.cpp:192-199 — `createShape` falls back to the NoShape asset when `mShapeAssetRef.assetPtr` is null, then dereferences `mShapeAssetRef.assetPtr->preloadMaterialList()` on the client anyway (null dereference).
- Engine/source/environment/waterObject.cpp:110 — `$foamOpacity` handle is fetched but never set, and `mFoamOpacity` is neither packed nor read anywhere, so the `foamOpacity` field does nothing.
- Engine/source/T3D/vehicles/wheeledVehicle.cpp:495, 948-952 — `downforce` is a plain TypeF32 with no validator; a negative value makes `mSqrt(speed² × downforce)` NaN, and `NaN < 1` is false, so NaN goes into gravity and spring forces.
- Engine/source/afx/ce/afxParticleEmitter.cpp:772 — transform paths push `pd->mult` into `tpath_mults`, but `tpath_mults` is never read, so `afxPathData.mult` has no effect on `pathsTransform` paths (emitter paths do use `epath_mults`, line 1473).
- Engine/source/afx/xm/afxXM_PathConform.cpp:329, 335 — with `times` set, `pd_delay` is already `delay*time_factor` and `buildPath(..., pd_delay, time_factor)` multiplies `(time + offset)` by `time_factor` again (afxPath3D.cpp:225), so the delay is scaled twice when the time factor isn't 1.
- Engine/source/afx/ui/afxStatusBar.cpp:156-162 — `onRender` overwrites `fraction` from the shape every frame and draws nothing without a shape, so `setProgress` has no visible effect; it also writes `rgba_fill.alpha = 1`, permanently changing the `fillColor` field.
- **Fixed.** Engine/source/afx/ui/afxSpellButton.cpp:105 — `sSpellCooldownBitmaps` is initialised to `ST_NULLSTRING`, never NULL, so the `!= NULL` check always passes and with no pref set every button tries to load 36 textures named "_00".."_35".
- **Fixed.** Engine/source/util/messaging/eventManager.cpp:367, 389 — `remove`/`removeAll` use `erase_fast`, which moves the last subscriber into the removed slot, breaking the priority order that `subscribe` maintains (higher priority first).
- **Fixed.** Engine/source/util/messaging/eventManager.cpp:142-158 — `setMessageQueue("")` unregisters the old queue but never clears `mQueue`, so `queue` still reads the old name and `postEvent`'s "no queue" check passes, dispatching to an unregistered queue.
- **Fixed.** Engine/source/util/messaging/dispatcher.cpp:254-255, 280-282 — `dispatchMessage`/`dispatchMessageObject` log an error for an unknown queue but return true (and also true if the mutex lock fails), contradicting their "false for failure" contract.
- **Partly fixed:** `meta` is now NULL outside shader generation, so `addVariable`/`writeLine` log an error instead of crashing; nothing adds the feature to a material yet. Engine/source/shaderGen/customShaderFeature.cpp (whole file) — nothing in the engine adds a CustomShaderFeatureData (or CustomFeatureHLSL/GLSL) to any material or shadergen path, so `processVert`/`processPix` never run; the script methods then work on `meta`, which is uninitialised (customFeatureHLSL.h:90), so `addVariable` with a default value or `writeLine` called from script dereference a garbage pointer.
- **Fixed.** Engine/source/shaderGen/HLSL/customFeatureHLSL.cpp:334-354 (GLSL: customFeatureGLSL.cpp:317-337) — `writeLine` only handles 0-5 variable arguments; with 6 or more the switch has no case and the line is silently dropped.

### Doc mistakes in the engine

- **Fixed.** Engine/source/util/messaging/eventManager.cpp:134 — `EventManager.queue` is documented as "List of events currently waiting"; it is the name of the message queue the manager registers and posts to.
- **Fixed.** Engine/source/util/messaging/eventManager.cpp:468 — `postEvent` doc starts with a stray "~" ("~Trigger an event.").
- **Fixed.** Engine/source/shaderGen/customShaderFeature.cpp:235-238 — `CustomShaderFeatureData::writeLine` doc is copied from `SimObject::call` ("Dynamically call a method on an object", `@param method`, `@return The result of the method call`); it appends a line of shader code and returns nothing.
- **Fixed.** Engine/source/T3D/lighting/reflectionProbe.cpp:188 — `ReflectionProbe.radius` is documented as "The name of the material used to render the mesh."
- **Fixed.** Engine/source/T3D/lighting/reflectionProbe.cpp:208, 217 — `$Light::renderReflectionProbes` and `$Light::renderPreviewProbes` are documented as toggling light-frustum rendering for shadow-mapped lights (copied text); they toggle probe rendering and the editor probe preview.
- **Fixed.** Engine/source/T3D/rigidShape.cpp:157 — `onEnterLiquid` says coverage is a "percentage"; it is a 0-1 fraction (waterPlane.cpp:916-931).
- **Fixed.** Engine/source/afx/ui/afxSpellCastBar.cpp:157 and afx/ui/afxStatusBar.cpp:182 — `setProgress` says "progress percentage", but the value is clamped to 0-1 as a fraction.
- **Fixed.** Engine/source/T3D/vehicles/vehicle.cpp:333, 338 — `controlMap` is registered twice (Movement and Steering groups), so it appears twice in the API and inspector.
- **Fixed.** Engine/source/T3D/vehicles/hoverVehicle.cpp:248, 269, 271, 283 — `addGroup("Particle Effects")` is closed with `endGroup("Sounds")` twice, so the hover vehicle's sound asset fields are listed under "Particle Effects".
- **Fixed.** Engine/source/environment/waterObject.cpp:310, 326 — `rippleTexScale`/`foamTexScale` docs are broken string concatenations; `foamTexScale` reads only "applied to the surface." and the other foam fields (foamDir, foamSpeed, foamOpacity, overallFoamOpacity, foamMaxDepth, foamAmbientLerp, foamRippleInfluence) have empty docs.
- **Fixed.** Engine/source/T3D/vehicles/wheeledVehicle.cpp:306 and T3D/rigidShape.cpp:226 — `WheelImpactSoundAsset` and `WakeAsset` are documented as live sound slots, but nothing ever plays them; `WheeledVehicleTire.restitution` (line 134) and `RigidShapeData.maxDrag`/`minRollSpeed` (lines 588, 602) are also stored but never read, and only the tire's doc says so.

## Batch 19: GuiGame

### Bugs

- Engine/source/T3D/fps/guiClockHud.cpp:159-170: in reversed (countdown) mode the `else if (time > mSignificantTime)` branch still applies, so a countdown that starts above `significantTime` calls onSignificantTimeReached on the first frame it draws.
- Engine/source/T3D/fps/guiClockHud.cpp:211-212: unpausing calls `setTime(mPausedTime)`, which sets `mTimeReversed = false`, so a paused countdown clock resumes counting up.
- Engine/source/T3D/fps/guiClockHud.cpp:195-202: `getTime()` ignores `mIsPaused`, so `getTime` keeps advancing while the display is frozen on the paused time.
- **Fixed.** Engine/source/afx/ui/afxGuiTextHud.cpp:109-119, 282: the static `text_items` list is only cleared by `reset()` at the end of `onRender`; the early returns (no GuiTSCtrl parent, no server connection, no control object) skip it, and with no awake afxGuiTextHud nothing clears it, so afxEA_GuiText::ea_update keeps appending every tick.
- **Fixed.** Engine/source/T3D/fps/guiShapeNameHud.cpp:309: `drawName` writes the distance opacity into `mTextColor.alpha`, overwriting the `textColor` field's alpha.
- **Fixed.** Engine/source/T3D/fps/guiCrossHairHud.cpp:237: `drawDamage` overwrites the alpha of the `damageFillColor` and `damageFrameColor` fields with `opacity` (always 1 at the only call, line 221).
- **Fixed.** Engine/source/T3D/fps/guiHealthBarHud.cpp:175-185: the pulse writes into `mDamageFillColor.alpha` (the `damageFillColor` field), and forces it to 1 whenever pulseRate is non-zero and the value is above the threshold, discarding the user's alpha.
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:536-542: `removeRow` erases the `Row*` from `mRows` without deleting it (leak), and doesn't adjust `mSelected`/`mHighlighted` or the control height.
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:1033-1044: `clearRows` calls `mRows.clear()` without deleting the `Row*` objects (leak; the destructor at 54-60 does delete them).
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:648-655: with no row selected (`mSelected == -1`), `delta = mSelected + 1 = 0`, so `changeRow(0)` starts from -1, wraps to the last row and selects it instead of the clicked row.
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:1373-1400 vs 379-404: keybind click hit-test puts the button at `columnSplit + columnSplit/2`, but it is drawn at `columnSplit + columnSplit/2.5`, so the click area doesn't match the drawn button.
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:1396 (and guiGameSettingsCtrl.cpp:798, 509): callbacks are tested against `StringTable->EmptyString()`, but `addRow`/`set` store NULL for an empty callback (guiGameListMenuCtrl.cpp:468, guiGameSettingsCtrl.cpp:429), so the test passes and NULL is passed to `Con::executef` / `Con::isFunction`.
- **Fixed.** Engine/source/gui/controls/guiGameSettingsCtrl.cpp:563-566, 582-590: `clear()` empties `mOptions` but leaves `mSelectedOption`; `getCurrentOptionKey` (unlike `getCurrentOption`) doesn't check for an empty list and indexes `mOptions[mSelectedOption]` out of range.
- Engine/source/gui/controls/guiGameSettingsCtrl.cpp:892-908: `callbackOnA/B/X/Y`, `callbackOnInputs` and `consumeKeyInputEvents` are stored but never read anywhere in the class, and `onInputEvent`/`onAxisEvent` (859-871) are never called; GuiGameSettingsCtrl has no key/input handler.

### Doc mistakes in the engine

- **Fixed.** Engine/source/T3D/fps/guiClockHud.cpp:240, 254: "(IE: 00:02 would be 120)" -- 120 seconds is displayed as 02:00 (mm:ss, line 146).
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:1518: addRow `mode` doc says "0 = Default, 1 = OptionList, 2 == Keybind"; the enum (guiGameListMenuCtrl.h:64-70) is 2 = Slider, 3 = Keybind.
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:1582-1594: `clearRows` and `refresh` docs are copied from getSelectedRow ("Gets the index of the currently selected row", "@return Index").
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:1611-1640: `addSliderRow` and `addKeybindRow` docs list `options`/`wrapOptions` params they don't have and omit defaultValue/increment/range/bitmapName/tooltip.
- **Fixed.** Engine/source/gui/controls/guiGameSettingsCtrl.cpp:994-1018: same copy-paste in `setSliderSetting` and `setKeybindSetting` docs (`options`, `wrapOptions`).
- **Fixed.** Engine/source/gui/controls/guiGameSettingsCtrl.cpp:836-853: class example sets `debugRender`, which GuiGameSettingsCtrl doesn't have (it's a GuiGameListMenuCtrl field); the description also talks about rows, which this single-setting control doesn't have.
- **Fixed.** Engine/source/gui/controls/guiGameListOptionsCtrl.cpp:493-498: `clearOptions` doc says "Sets the list of options on the given row" with row/optionsList params; it takes no arguments and calls `clearRows()`.
- **Fixed.** Engine/source/gui/controls/guiGameListMenuCtrl.cpp:1603, guiGameSettingsCtrl.cpp:987: option-list `callback` doc says it is used "when this control/row is activated"; in list mode it is called on option change with "LEFT"/"RIGHT".
- **Fixed.** Engine/source/T3D/fps/guiHealthBarHud.cpp:74-78 and guiHealthTextHud.cpp:71-76: class docs say the control object must be a PlayerObjectType; the code (guiHealthBarHud.cpp:152-155, guiHealthTextHud.cpp:154-157) uses the control object's own control object if any and accepts PlayerObjectType or VehicleObjectType.

## Batch 20: misc-2

### Bugs

- gui/core/guiScriptNotifyControl.h:60 (cpp:149) — `childResized(GuiScriptNotifyCtrl*)` does not override `GuiControl::childResized(GuiControl*)` (different parameter type), so `onChildResized` never fires even with `notifyOnChildResized` on. Same mistake for `onMessage(GuiScriptNotifyCtrl*, S32)` at h:108.
- gui/core/guiScriptNotifyControl.cpp:167-192 — the `onLoseFirstResponder`/`onGainFirstResponder` callbacks have the same script names as GuiControl's own (guiControl.cpp:2252, 2262). `Parent::onLoseFirstResponder()` already calls the script method (no args), then this class calls it again with the ID; gaining focus through `setFirstResponder()` likewise reaches GuiCanvas::setFirstResponder -> onGainFirstResponder before the notify call. The script method runs twice.
- gui/shiny/guiAudioCtrl.cpp:207 — when `playIf` turns false while the sound exists, `_update()` deletes the sound and calls `setProcessTicks(false)`, so the control never re-evaluates `playIf` again until it is woken again; the sound can't come back when the condition turns true.
- **Fixed.** gui/game/guiMessageVectorCtrl.cpp:90 — the `attach` error path passes `item`, which is NULL there, to a `%s` format.
- **Fixed.** gui/game/guiMessageVectorCtrl.cpp:373-387 — `createSpecialMarkers` lower-cases the message but compares it with `mAllowedMatches[i]` as given, so any `allowedMatches` entry with an upper-case letter never matches.
- **Fixed.** gui/containers/guiDragAndDropCtrl.cpp:261-280 — with `useWholeCanvas`, `findDragTarget` hides the original parent, then the `return dropControl` inside the loop skips the restore, and the restore at :280 calls `setVisible(true)` on the root, not on the parent it hid. The parent can be left hidden.
- **Fixed.** gui/containers/guiDragAndDropCtrl.cpp:219 — a debug `Con::printf` prints "enterTarget" to the console on every mouse-drag event while over a target.
- **Fixed.** math/mRotation.cpp:242 — `RotationF::asAxisAngle` converts the angle with `mDegToRad` when the requested format is Radians, and doesn't convert when Degrees is requested (condition inverted). Axis-angle results from `AddRotation` (returnType not "Euler") get a wrong angle, and any axis-angle RotationF is printed to script with its angle in radians (e.g. `InterpolateRotation`) though input is parsed as degrees.
- math/mRotation.h:206-226 (and `operator-` below it) — when the left rotation is Euler, `+`/`-` add/subtract the right operand's raw x/y/z, even when the right operand is axis-angle (whose x/y/z are an axis, not angles). Affects `AddRotation`/`SubtractRotation`.
- **Fixed.** math/mRotation.cpp:381, :392 — `setRotationRightVector`/`setRotationUpVector` call `setColumn` on the temporary returned by `rot.asMatrixF()` and return `rot` unchanged; both are no-ops.
- **Fixed.** console/SimXMLDocument.cpp:534 — `popElement` calls `m_paNode.pop_back()` with no empty check; on an empty stack that is an AssertFatal in debug and an element-count underflow in release.
- **Fixed.** core/util/zip/zipObject.cpp:190-203 — `addFile`, `extractFile` and `deleteFile` dereference `mZipArchive` without a NULL check; calling them with no archive open crashes.
- **Partly fixed:** the unchecked `destinationFile` dereference is fixed; the skipped-copy return value is not. core/volume.cpp:576-578 — `MountSystem::copyFile` returns true when it skips the copy because the destination exists and noOverwrite is set (so `pathCopy` reports success without copying); :590-591 dereferences `destinationFile` without checking that the open for write succeeded.
- **Fixed.** environment/sun.cpp:214 — `Sun::inspectPostApply` doesn't call `Parent::inspectPostApply()`, so the `onInspectPostApply` script callback never fires for Sun (and `Sun::apply`).
- platform/nativeDialogs/fileDialog.cpp:152 — `FileDialog.title` is stored but never passed to NFD; the only code that reads it (platformWin32/nativeDialogs/fileDialog.cpp:329) is never compiled because TORQUE_SDL is always on and that folder isn't added (Engine/source/CMakeLists.txt:43, :277).
- **Fixed.** console/arrayObject.cpp:343 — `erase` doesn't adjust `mCurrentIndex`, and `pop_back`/`pop_front` (:317, :330) set it to -1 when the array empties; `getCurrent` can then return an index past the end or -1.

### Doc mistakes in the engine

- **Fixed.** gui/utility/messageVector.cpp:176 — `insertLine` brief says "Push a line onto the back of the list"; it inserts at insertPos (and the insertPos param is undocumented).
- **Fixed.** gui/utility/messageVector.cpp:373-379 — `getLineTag` example calls `%tag.delete()` on a tag number and always reads line 1.
- **Fixed.** gui/game/guiMessageVectorCtrl.cpp:74-85 — `attach` brief "Push a line onto the back of the list", "@param item The GUI element being pushed", "@return Value": copy-paste placeholders; it attaches a MessageVector.
- **Fixed.** gui/game/guiMessageVectorCtrl.cpp:113-115 — `detach` doc contains template placeholders "Detailed description" and "@param param Description".
- **Fixed.** gui/core/guiScriptNotifyControl.cpp:44-47 — class example sets `onChildAdded`, `onChildRemoved`, `onChildResized`, `onParentResized`; the fields are `notifyOnChildAdded` etc.
- **Fixed.** gui/shiny/guiAudioCtrl.cpp:34-35 — class doc is a placeholder ("Brief Description. Audio PLayback.").
- **Fixed.** gui/shiny/guiAudioCtrl.cpp:121-122 — `tickPeriodMS` doc refers to onTick()/onTickTrigger(), which GuiAudioCtrl doesn't have; :125-126 `useTrackDescriptionOnly` refers to #playOnAdd and #track (copied from SFXEmitter; this class has SoundAsset).
- **Fixed.** math/mConsoleFunctions.cpp:245-258 — `mAsin`/`mAcos` say "Input Value (in radians)"; the input is a ratio from -1 to 1 and the result is in radians.
- **Fixed.** math/mConsoleFunctions.cpp:199 — `mPow` says "Calculate b raised to the p-th power"; the parameter is v.
- **Fixed.** math/mRotation.cpp:374-378 — `setRotationRightVector` documents its vector as "New up vector"; params of both setRotation*Vector are unnamed.
- **Fixed.** console/scriptFilename.cpp:346 — `expandFilename` says it "Grabs the full path of a specified file" / "full filepath on disk"; it only expands "./", "~/" and "^" prefixes and returns other paths unchanged.
- **Fixed.** console/fileSystemFunctions.cpp:590-591 — `compareFileTimes` documents both params as `fileName`; they are fileA and fileB.
- **Fixed.** postFx/postEffectManager.cpp:63 — "eanbled" typo in `$pref::enablePostEffects`.
- **Fixed.** T3D/gameBase/moveManager.cpp:107-118 — `$mvYawLeftSpeed`/`$mvYawRightSpeed` and `$mvPitchUpSpeed`/`$mvPitchDownSpeed` are described as left/right and up/down, but the shipped bindings use the opposite names (turnRight sets $mvYawLeftSpeed, panDown sets $mvPitchUpSpeed; data/ExampleModule/scripts/client/inputCommands.tscript:77-95).

## Batch 21: enviroMisc

### Bugs

- Engine/source/environment/timeOfDay.cpp:277-289 — `TimeOfDay::processTick` animation can't wrap past midnight. When `animate()` is given a target lower than the current time (time x 360), the first tick computes `next = current + step`, which is already `>= mAnimateTime`, so the time jumps straight to the target and onAnimateDone fires at once.
- Engine/source/environment/timeOfDay.cpp:144 + 333 — `azimuthOverride` is clamped as degrees (`PosDegreeRange`, 0-360) but assigned directly to `mAzimuth`, which is radians (header line 182; `getAzimuthDegrees()` applies `mRadToDeg`). The default of 1 gives a sun azimuth of 57.3 degrees, and values above 2*PI wrap.
- **Fixed.** Engine/source/environment/timeOfDay.cpp:115-124 + 134 — setting `dayLength` to a negative value: the protected setter accepts it (it only rejects 0), then the `PositiveFloat` validator clamps the stored value to 0. `processTick` then divides by `mDayLen` (line 310), giving inf/NaN time of day.
- **Fixed.** Engine/source/scene/mixin/scenePolyhedralObject.impl.h:363 — `_setPoint` calls `dSscanf(data, "%g %g %g %g", ...)` with only three output pointers; a value with four numbers writes through a missing argument (undefined behaviour).
- **Fixed.** Engine/source/scene/mixin/scenePolyhedralObject.impl.h:173 (also the point and edge counts below it, and the reads in unpackUpdate) — plane/point/edge counts and edge indices are networked with 8 bits, so a polyhedron with more than 255 planes/points/edges is silently truncated on clients.
- **Fixed.** Engine/source/T3D/convexShape.cpp:1414 — `mSurfaceBuffers[mSurfaceUVs[i].matID]` has no bounds check. `mSurfaceBuffers` has `surfaceTexture count + 1` entries, so a `surface` line whose material index exceeds the number of `surfaceTexture` entries indexes past the end.
- **Partly fixed:** the script method now sends the new material to clients, but it still always returns true; Engine/source/T3D/convexShape.cpp:2120-2124 — `ConvexShape::setMaterial` only stores the asset ID: no `setMaskBits(UpdateMask)` and no `_updateMaterial()`, so calling it on the server doesn't reach clients (assigning the `MaterialAsset` field does, via `.network(UpdateMask)`). It also always returns true.
- Engine/source/T3D/convexShape.cpp:225/239 — the per-face UV rotation (`zRot`) is parsed and saved but never networked (packUpdate 591-603) or used to build UVs.
- **Fixed.** Engine/source/T3D/physicalZone.cpp:453-460 — `unpackUpdate` reads a new `appliedForce`/`forceType` but doesn't recompute `force_mag` (only `onAdd` line 197 and `onStaticModified` line 592 do). For spherical/cylindrical zones, a change made after the client object was added leaves the client using the old strength, so client prediction disagrees with the server.
- **Fixed.** Engine/source/T3D/accumulationVolume.cpp:246 — `unpackUpdate` stores the new texture asset but doesn't call `refreshVolumes()` (the `setTexture` call is commented out), so objects already inside the volume keep the old texture on the client until something else triggers a refresh.
- Engine/source/T3D/levelInfo.cpp:371 — `setLevelAccuTexture` only assigns `gLevelAccuMap` when the new texture is non-null, so clearing `AccuTextureAsset` leaves the previous level accumulation texture in use.

### Doc mistakes in the engine

- **Fixed.** Engine/source/environment/timeOfDay.cpp:41 — class doc says "with a Sub object or ScatterSky"; should be Sun.
- **Fixed.** Engine/source/environment/timeOfDay.cpp:51 — class example sets `azimuthOverride = "572.958"`, outside the field's 0-360 validator range (it gets clamped with a console error).
- **Fixed.** Engine/source/environment/timeOfDay.cpp:65-67 — constructor comments: `mAxisTilt( 23.44f ) // 35 degree tilt` (it's 23.44), and `mStartTimeOfDay( 0.5f ) // High noon` (with the default azimuthOverride, 0.5 is elevation 180 degrees, i.e. the horizon).
- **Fixed.** Engine/source/T3D/zone.cpp:50-51 — class doc sentence "A portal overlapping with a zone" stops mid-sentence.
- **Fixed.** Engine/source/T3D/missionMarker.cpp:201-214 — WayPoint doc says it adds "two variables: markerName and team" and the example sets `team = "1"`, but WayPoint has no team field. It also says every WayPoint is added to WayPointSet; only client-side objects are (line 248-249).
- **Fixed.** Engine/source/scene/simPath.cpp:120 — Path doc says "Paths can be assigned a speed"; the `Speed` field is stored but never read (nor are `spawnCount`, `minDelay`, `maxDelay`, `mPathShape`).
- **Fixed.** Engine/source/scene/simPath.cpp:144 — Path class doc has "@see Path" pointing at itself.
- **Fixed.** Engine/source/scene/simPath.cpp:210 — `Path::onAdd` callback doc says "Called when this ScriptGroup is added to the system."
- **Fixed.** Engine/source/terrain/terrMaterial.cpp:229 — comment says `setDiffuseMap` "tries to set the asset and failing that attempts a flat file reference"; the setters (terrMaterial.h:115-132) only store the asset ID.
- **Fixed.** Engine/source/T3D/physicalZone.cpp:74, 88 — `PhysicalZone::activate`/`deactivate` docs are tagged `@ingroup Datablocks`; PhysicalZone is not a datablock.

## Batch 22: Other

### Bugs

- **Fixed.** Engine/source/gui/worldEditor/terrainEditor.cpp:382, 447, 579, 583 — The brush render list is sized `mSize.x*mSize.y` but indexed `x*mSize.x+y`. For a brush wider than it is tall (`setBrushSize(w, h)` with w > h) the index runs past the end of the vector (out-of-bounds write in BoxBrush/EllipseBrush::rebuild). It should be `x*mSize.y+y`.
- **Fixed.** Engine/source/gui/editor/guiFilterCtrl.cpp:270-275 — `Filter::getValue(1.0f)` gives `i1 = size-1`, `i2 = size`, and reads `*(begin()+i2)` one past the end. softSelect (terrainActions.cpp:160) calls it with `dist / radius`, which reaches exactly 1.0 for points on the radius.
- **Fixed.** Engine/source/gui/worldEditor/terrainEditor.cpp:343-348 with 427/547 — `Brush::setPosition(Point2I)` (used by `TerrainEditor::setBrushPos`) only sets `mGridPoint.gridPos`, but BoxBrush/EllipseBrush::rebuild place their points around `getMousePos()`, so the area the brush covers doesn't move. The editor's brush-nudge script (Templates/BaseGame/game/tools/worldEditor/scripts/editors/terrainEditor.ed.tscript:324-325) relies on it moving.
- Engine/source/gui/worldEditor/terrainEditor.cpp:2904 — `#define AUTOPAINT_UNDO` is followed by `#ifndef AUTOPAINT_UNDO` blocks, so `autoMaterialLayer` never records an undo step. It also never calls `setDirty()`, so the terrain-save check (`ETerrainEditor.isDirty`) doesn't see the change.
- **Partly fixed:** it returns the material's index (or -1) now, but it still adds no undo step; Engine/source/gui/worldEditor/terrainEditor.cpp:2658-2670 — `TerrainEditor::addMaterial` is declared to return S32 but returns `false`/`true` (0/1), not the new material's index. It also adds no undo step, unlike removeMaterial.
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:683 — In `dropSelection`, case DropAtCamera, `sel->getBoxBottomCenter();` discards its result (missing `center =`), so `dropAtBounds` has no effect for the atCamera drop type.
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:1743, 1749 — Note text fade is `fade = -((dist - 50) / 50)`, which is 0 to -1 between 50 and 100 units, so `noteTextColor.alpha = 255 * fade` gets a negative value converted to U8. It should be `1 - (...)`.
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:3067 — `alignByBounds` starts its search loop at `i=1`, so the first selected object's bounds are never considered as the extreme; if it is the farthest out, it gets moved inward to match another object.
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:3494, 3503 — `alignByBounds` / `alignByAxis` warnings pass an S32 to a `'%s'` format specifier (undefined behaviour / garbage or crash when an invalid axis is given).
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:213-219 — `parseObjectFormat` passes `obj->getName()` to `%s` for `$name$`, and for `$name|internal$` when the object has neither a name nor an internal name; `getName()` is NULL for unnamed objects (simObject.cpp:120).

### Doc mistakes in the engine

- **Fixed.** Engine/source/gui/worldEditor/terrainEditor.cpp:2635 — `setTerraformOverlay` is documented as "sets the terraformer current heightmap to draw as an overlay", but its body is empty ("XA: This one needs to be implemented").
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:79-88 — `WorldEditorAlignmentType` values are described as "Snap towards the higher/lower position on the X plane" etc., but the code (worldEditor.cpp around 847 and 1015) uses them to rotate the selection so that axis faces along the surface normal.
- **Fixed.** Engine/source/gui/worldEditor/worldEditor.cpp:3597-3616 — `softSnapRender`, `softSnapRenderTriangle` and `softSnapDebugRender` document their parameter as "True to ..., false to ..." but take an F32.
- **Fixed.** Engine/source/gui/worldEditor/terrainEditor.cpp:2808 — `renderBorder` is commented "Not currently used", but it is read in renderScene (line 1311); what is unused is `renderBorder()` itself, whose body is commented out (starting at line 1539). The other border fields' "Not currently used" comments are accurate.

## Batch 23: Editors

### Bugs

- **Fixed.** Engine/source/gui/worldEditor/editTSCtrl.h:194 — `isRightMouseDown()` returns `mLeftMouseDown`, so `EditTSCtrl::isRightMouseDown` reports the left button's state.
- **Fixed.** Engine/source/gui/worldEditor/editTSCtrl.cpp:1331-1344 — `renderCircle` fills with `GFXTriangleStrip` starting at the center vertex; a strip gives one correct wedge and then slivers between consecutive edge points, so the disc isn't covered (needs a fan or a triangle list).
- Engine/source/gui/worldEditor/editTSCtrl.cpp:1246-1260 — `renderSphere` resolves `sphereLevel` (falling back to `consoleSphereLevel`) and then never uses it; `drawSphere` gets no subdivision level, so both the argument and the field have no effect.
- Engine/source/gui/worldEditor/editTSCtrl.cpp:1399-1403 (also 1314, 1369) — `renderLine` resolves `lineWidth` (falling back to `consoleLineWidth`) and never applies it; `consoleLineWidth` is never applied anywhere (TODO comments).
- Engine/source/gui/worldEditor/editTSCtrl.cpp:228 — `gridOriginColor` (`mGridPlaneOriginColor`) is stored but never read by any drawing code.
- **Fixed.** Engine/source/gui/worldEditor/editTSCtrl.cpp:606 vs 622 — wheel-up zoom is gated on `isOrthoDisplayType()` (excludes isometric) while wheel-down uses `mDisplayType != DisplayTypePerspective` (includes isometric), so in the isometric view the wheel zooms out but never in.
- Engine/source/environment/river.cpp:670 — `$River::showNodes` (`River::smShowNodes`) is registered but never read anywhere in the engine.

### Doc mistakes in the engine

- **Fixed.** Engine/source/gui/worldEditor/editTSCtrl.cpp:1208-1218 — `getOrthoFOV`/`setOrthoFOV` call the value an "FOV", but in orthographic views GuiTSCtrl uses it as half the visible height in world units (guiTSControl.cpp:689), not an angle; setOrthoFOV's text also has a typo ("Set the FOV for to use").
- **Fixed.** Engine/source/gui/worldEditor/editTSCtrl.cpp:271-275 — `$pref::WorldEditor::visibleDistanceScale` and `$pref::WorldEditor::cameraFOV` docs end with an empty `@ingroup `.

## Batch 24: GFX

### Bugs

- Engine/source/materials/processedShaderMaterial.cpp:398 — `if ( mMaterial->mNormalMapAtlas )` tests the array (decays to a non-null pointer), not `mNormalMapAtlas[stageNum]`, so it's always true: any stage with a non-zero `cellLayout` gets MFT_NormalMapAtlas and `bumpAtlas` has no effect.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:740 — `Material::getAnimFlags` gets a buffer from `Con::getReturnBuffer(512)` (a ring buffer, not zeroed) and then tests `String::compare(animFlags, "") == 0` on it. Leftover bytes make it skip the first flag or return stale text, and with no flags it returns whatever was in the buffer.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:738 and :781 — `getAnimFlags`/`setAnimFlags` index `mAnimFlags[id]` (and `mScrollOffset`, `mRotPos`, `mWavePos`) with a script-supplied id and no check against MAX_STAGES (4): out-of-bounds read/write.
- Engine/source/lighting/advanced/hlsl/deferredShadingFeaturesHLSL.cpp:219 (GLSL: deferredShadingFeaturesGLSL.cpp:224) — ORMConfigVars writes `ORMConfig.b = roughness` before the MFT_InvertRoughness `roughness = 1.0-roughness` line, so `invertRoughness` has no effect on the value written to the G-buffer when the stage has no ORM map.
- Engine/source/gfx/sim/cubemapData.cpp:186 — `CubemapData::updateFaces` calls `mCubemap.set(w, h, GFXFormatR16G16B16A16F, profile, desc, mCubeMapFaceTex->getFormat())`; the last parameter is `numMipLevels`, so it passes a GFXFormat enum as the mip count. It also forces R16G16B16A16F whatever the face format, unlike `createMap` (line 142), which uses the face format and mip count.
- **Fixed.** Engine/source/gfx/sim/cubemapData.cpp:287 — `if(!finalName.endsWith(".dds") || !finalName.endsWith(".DDS"))` is always true, so `CubemapData::save` always appends ".dds", even to a name that already ends in it.
- Engine/source/gfx/gl/gfxGLEnumTranslate.cpp:94 and :97 — GFXAddressMirror and GFXAddressMirrorOnce map to GL_REPEAT, so mirrored addressing doesn't mirror on OpenGL (D3D11 and Vulkan do mirror).
- Engine/source/gfx/D3D11/gfxD3D11StateBlock.cpp:170-187 — the filter if/else chain only matches Point/Linear combinations; anything with GFXTextureFilterNone (for example mip filter None) falls to the `else` and becomes D3D11_FILTER_ANISOTROPIC. MaxLOD stays FLT_MAX (line 166), so mip filter None doesn't limit sampling to the top level as it does on GL and Vulkan (the Vulkan comment at gfxVulkanDevice.cpp:2537 says "as in D3D11", which the D3D11 code doesn't do).

### Doc mistakes in the engine

- **Fixed.** Engine/source/materials/materialDefinition.cpp:263 — `TileScale` is documented as "The scale factor for the detail map." It actually scales the main texture coordinates (shaderFeatureHLSL.cpp getOutTexCoord, `texCoord * tileScale`); the detail map uses `detailScale`.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:302 and :308 — `roughMapAsset` "(also needs MetalMap)" and `metalMapAsset` "(also needs RoughMap)": processedMaterial.cpp:467 builds the ORM texture when any one of the AO, rough or metal maps is set; missing ones are filled with defaults.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:291 — `invertRoughness` doc "Treat Roughness as Roughness" says nothing; it flips roughness to 1 - value.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:261 — `diffuseMapSRGB` ("Enable sRGB for the diffuse color texture map") is stored but never read; `getDiffuseMap` (materialDefinition.h:222) always uses GFXStaticTextureSRGBProfile.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:830 — `Material::getAutogeneratedFile` is documented as "Get filename of autogenerated shader file" but returns `getFilename()`, the script file of the material, same as `getFilename`.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:518 — `ImpactFXIndex` doc says "For a list of IDs, see #impactFXId"; there is no such field.
- **Fixed.** Engine/source/gfx/sim/cubemapData.cpp:278 — `CubemapData::save` doc is copied from `getFilename` ("Returns the script filename of where the CubemapData object was defined"); it actually saves the cubemap to a .dds file in the given format.
- **Fixed.** Engine/source/gfx/sim/cubemapData.cpp:85-90 — the `cubeMapFaceAsset` doc and the class example (line 66) still use the old `cubeFace[n]` field name.
- **Fixed.** Engine/source/gfx/sim/gfxStateBlockData.cpp:262 — the GFXSamplerStateData example sets `textureColorOp = GFXTOPModulate`, a field that no longer exists.
- **Fixed.** Engine/source/gfx/sim/gfxStateBlockData.cpp:318 — `borderColor` has an empty doc string.
- **Fixed.** Engine/source/materials/materialDefinition.cpp:446 — `planarReflection` is stored but never read anywhere (only `@internal` in the docs).

## Batch 25: afxChoreographers

### Bugs

- Engine/source/afx/afxMagicSpell.cpp:223,234,247 / 225,236,249; afxSelectron.cpp:156-167,183-187; afxEffectron.cpp:114: the stage durations use `CommonValidators::PositiveFloat` (clamps to >= 0) and the spell/selectron loop counts use `NaturalNumber` (clamps to >= 1). AFX defines `$AFX::INFINITE_TIME` = -1 and `$AFX::INFINITE_REPEATS` = -1 (arcaneFX.cpp:166-167), and afxPhrase treats a negative duration as "never expires" (afxPhrase.cpp:81,137) and negative loops as "repeat forever" (afxPhrase.cpp:152). Script can no longer set either, so you can't make a stage or selectron last until it's stopped. Only the internal `mDelivery_dur = -1` (afxMagicSpell.cpp:291) and effectron `numLoops` (NegDefaultInt) still reach the infinite paths.
- **Fixed.** Engine/source/afx/afxChoreographer.cpp:1032: `remapTransformConstraint()` checks `cons_type != POINT_CONSTRAINT` where it should check TRANSFORM_CONSTRAINT. A real transform constraint is always rejected, and a point constraint would pass, so `*dyn_def->cons_obj.xfm = xfm` (line 1038) writes a 64-byte MatrixF into the 12-byte Point3F allocated at line 681. Script can't reach it today; the client reaches it only if the server sends a transform remap.
- Engine/source/afx/afxChoreographer.cpp:1062-1067: `remapConstraint()` with a position or transform source does nothing (the calls are commented out) but returns true, so `afxChoreographer::remapConstraint` logs no error.
- **Fixed.** Engine/source/afx/afxChoreographer.cpp:892,899,906: `setTriggerBit`/`clearTriggerBit`/`testTriggerBit` compute `1 << bit_num` on a U32 without checking the range. A bit number of 32 or more is undefined behaviour.
- Engine/source/afx/afxSelectron.cpp:621,629: the select and deselect phrases are always set up with duration -1 and 1 loop. `selectDur`, `deselectDur`, `selectRepeats` and `deselectRepeats` (and the deprecated `numSelectLoops`/`numDeselectLoops`) are packed and sent (lines 225-230) but never read.
- **Fixed.** Engine/source/afx/afxMagicSpell.cpp:622: `CastingPhrase_C::stop()` tests `mCastbar_progress` (a float) instead of `mNotify_castbar`. If casting ends before the first progress update (under 0.5% of the stage, e.g. `interruptStage` right away), the client gets onCastingStart but never onCastingEnd.
- **Partly fixed:** the `%s` warning is fixed; `use_inherited_timing` is not. Engine/source/afx/afxEffectVector.cpp:161,182: `use_inherited_timing` is never set to true, so the inherited timing built at lines 163-175 is never used and `afxEffectWrapperData.inheritGroupTiming` has no effect. The `Con::warnf` at line 178 has a `%s` with no argument (undefined behaviour). This is outside the batch, but I saw it while reading.

### Doc mistakes in the engine

- **Fixed.** Engine/source/afx/afxMagicSpell.cpp:108-110: `onDeactivate` says it's "Called when the spell ends naturally". It's also called after an interrupted spell's cleanup: `enter_done_state_s()` (line 1852) runs for interrupts too (line 1856) and calls it at line 1886.
- **Fixed.** Engine/source/afx/afxMagicSpell.cpp:112-114: `onInterrupt` says it's called when the spell ends because of an interruption. It's only called when the casting stage is interrupted (`leave_casting_state_s`, lines 1929-1933). Interrupting delivery or linger doesn't call it.
- **Fixed.** Engine/source/afx/afxChoreographer.cpp:1076-1077: the `remapConstraint` doc says the source can be a 3-valued position or a 7-valued transform. Those two cases do nothing (lines 1062-1067).

## Batch 26: Foliage

### Bugs

- Engine/source/T3D/fx/fxShapeReplicator.h:47-50 — `fxShapeReplicatedStatic` derives from `TSStatic` but declares `typedef SceneObject Parent;`. Its console class rep therefore reports `SceneObject` as the parent (scriptapi.json shows parent SceneObject), so `isMemberOfClass("TSStatic")` is false, and its `setTransform` override calls `SceneObject::setTransform`, skipping `TSStatic::setTransform` (mask bits, physics rep, accumulation update).
- Engine/source/T3D/fx/fxFoliageReplicator.cpp:1332-1336 — `onGhostAlwaysDone()` calls `CreateFoliage()` without setting `mClientReplicationStarted`, so the first `renderObject()` (line 1502) warns "tried to render a non replicated fxFoliageReplicator" and calls `StartUp()`, placing all the foliage a second time.
- **Fixed.** Engine/source/T3D/fx/fxFoliageReplicator.cpp:977-985 — the index buffer is built with `for (U16 i = 0; i < mFieldData.mFoliageCount; i++)` and `U16 vertOffset = i*4`. `FoliageCount` is validated only as 1..S32_MAX: above 16383 the vertex offsets wrap, and at 65536 or more the loop never ends (and writes past `indices`).
- **Fixed.** Engine/source/T3D/fx/fxFoliageReplicator.cpp:670 and fxShapeReplicator.cpp:355 — retries loop `while(!CollisionResult && --RelocationRetry)` on a U32. `FoliageRetries` allows 0 (PositiveInt validator) and `ShapeRetries` has no validator, so a value of 0 decrements to 4294967295 and retries effectively forever when no spot is valid.
- Engine/source/T3D/fx/fxFoliageReplicator.cpp:749-768 — each billboard's culling box (`FoliageBox`) uses `pFoliageItem->Height` as the Z offset for both minExtents and maxExtents, so the box is flat at the billboard's top instead of spanning base to top; quad-tree culling can drop billboards whose top is off-screen while their lower part is visible.
- Engine/source/T3D/fx/groundCover.cpp:321 and 1311-1318 — shape placements are rotated with `EulerF(normal.x, normal.y, rotation)`: with `conformToNormal` the terrain normal's X/Y components are used directly as Euler angles about X and Y (a slope whose normal leans along +X produces a rotation about the X axis, i.e. a tilt along Y), and `minRotX`/`maxRotX`/`minRotY`/`maxRotY` (DegreeRange validator, degrees) are added to these radian angles without `mDegToRad`.
- Engine/source/T3D/fx/groundCover.cpp:1583-1589 (reset at 1585) — the `$GroundCover::rendered*` stats are reset inside each GroundCover object's `prepRenderImage`, so with several GroundCover objects they only reflect the last one drawn. Also `smStatRenderedCells` is incremented in both the billboard path (line 419) and the shape path (line 1726), so a cell can be counted twice.

### Doc mistakes in the engine

- **Fixed.** Engine/source/T3D/fx/fxFoliageReplicator.cpp:380 — `FixAspectRatio` doc says it maintains the image's aspect ratio and ignores MaxWidth; the code (lines 713-730) sets width equal to height (square billboards) and ignores both MinWidth and MaxWidth.
- **Fixed.** Engine/source/T3D/fx/groundCover.cpp:609 — `clumpRadius` doc says "maximum clump radius"; the code (lines 1230-1231) offsets clump members by `(rand - 0.5) * clumpRadius`, so they spread at most half of it from the clump center on each axis (it acts as a width, not a radius).
- **Fixed.** Engine/source/T3D/fx/groundCover.cpp:593 — `conformToNormal` doc ("Use the terrain's slope for angle") doesn't say it only affects shape types; billboards ignore it because `foliageProcessVert` (core/rendering/shaders/foliage.hlsl) overwrites the normal with (0,0,1).
- **Fixed.** Engine/source/T3D/fx/groundCover.cpp:587 — `windScale` doc ("The wind effect scale.") doesn't say shapes are never affected; only billboard vertices carry `windAmplitude`.
- **Fixed.** Engine/source/T3D/fx/fxShapeReplicator.cpp:105 (and tsStatic.cpp:190-191) — `fxShapeReplicatedStatic` field docs are inherited from TSStatic, e.g. shapeAsset "Model to use for this TSStatic", though on this class the value is set by the replicator.
- **Fixed.** Engine/source/T3D/fx/fxFoliageReplicator.cpp:403 — typo "Minumum sway cycle time".

## Batch 27: misc-5

### Bugs

- **Fixed.** Engine/source/core/strings/findMatch.cpp:98 — `IsCharMatch` returns `(caseSensitive && e == s) || (dToupper(e) == dToupper(s))`; the second clause applies regardless of `caseSensitive`, so `strIsMatchExpr` / `strIsMatchMultipleExpr` (and `FindMatch` users) always match case-insensitively.
- **Fixed.** Engine/source/console/consoleFunctions.cpp:89-161 — `isFloat` computes `start` to skip leading spaces but the main loop starts at 0, so " 1.5" returns false (a leading space hits the trailing-whitespace branch). It also never requires a digit, so "-", ".", "e" (with sciOk) and an all-space string return true.
- **Fixed.** Engine/source/i18n/lang.cpp:292-303 — `LangTable::setDefaultLanguage` calls `deactivateLanguage()` on the previous default even when that language is also the current one, freeing the current language's strings; `getString` then silently falls back to the new default.
- **Fixed.** Engine/source/afx/ui/afxSpellButton.cpp:361-366 — `afxSpellButton::getSpellDescription` formats into a local `char buf[1024]` and returns a pointer to it (dangling stack memory returned to the console).
- Engine/source/T3D/rigidShape.cpp:226 — the `Wake` water sound slot (field `WakeAsset`) is loaded and networked but never played anywhere.
- Engine/source/T3D/vehicles/wheeledVehicle.cpp:306 — the `WheelImpactSound` slot (field `WheelImpactSoundAsset`) is loaded and networked but never played anywhere.
- **Fixed.** Engine/source/T3D/vehicles/hoverVehicle.cpp:248/269 and 271/283 — `addGroup("Particle Effects")` is closed with `endGroup("Sounds")`, twice; the JetSoundAsset/EngineSoundAsset/FloatSoundAsset fields end up in the "Particle Effects" group (as scriptapi.json shows).
- Engine/source/ts/assimp/assimpShapeLoader.cpp:494-501 and 555-562 — `processAnimations` overwrites `ColladaUtils::getOptions().animTiming` from auto-detection whenever the scene has animations, so `TSShapeConstructor.animTiming` never takes effect (the .dae loader doesn't read it at all).
- Engine/source/T3D/gameFunctions.cpp:184 — `CameraAndFOV::sDefaultFov` (set by `setDefaultFov`) is never read anywhere except the comparison in `setDefaultFov` itself; the stored default is dead data.

### Doc mistakes in the engine

- **Fixed.** Engine/source/i18n/lang.cpp:330-335 — `LangTable::addLanguage` doc says "@return True If file was successfully found"; it returns the new language ID or -1. The doc string also starts with a stray usage string "(string filename, [string languageName])" (same pattern on setDefaultLanguage:364, whose `@param language` doesn't match the argument name `langId`).
- **Fixed.** Engine/source/console/consoleFunctions.cpp:816 — `strIsMatchMultipleExpr` example passes space-separated patterns ("*.tscript *.gui *.mis"), but patterns are split only on tabs (core/strings/findMatch.cpp:156, comment at 152 says spaces are no longer supported), so the example returns false, not true.
- **Fixed.** Engine/source/console/consoleFunctions.cpp:1197-1198 — `isFloat` doc has no newline between the `@param sciOk` text and `@return`, so they run together ("(ex. 1.2e+14)@return ...").
- **Fixed.** Engine/source/ts/tsShapeConstruct.cpp:236-239 — `lodType` doc says DetectDTS is "The default value", but the constructor sets TrailingNumber (line 151); it also lists a "DEFAULT" value (copied from upAxis) that isn't in `TSShapeConstructorLodType`.
- **Fixed.** Engine/source/afx/ce/afxBillboard.cpp:108-110 — `blendStyle` doc lists a 'user' value, but `afxBillboard_BlendStyle` (lines 84-89) has no "user" entry; BlendUser is only reached by leaving blendStyle unset and setting both blend factors (preload, line 167).
- **Fixed.** Engine/source/terrain/terrData.cpp:180-181 — `baseTexFormat` enum doc is the placeholder "Description" with "@ingroup ?"; the `TerrainBlock.baseTexFormat` field (line 1310) has an empty doc.
- **Fixed.** Engine/source/app/version.cpp:93,99 — `getVersionNumber` / `getAppVersionNumber` docs say "as a string" but both return S32.

## Batch 28: gameObjects-2

### Bugs
1. **Partly fixed:** one or two numbers are accepted now, and one number gives height 0; the order differs from the doc as before. `ts/tsMeshFit.cpp:889`: `addPrimitive` capsule reads `"%g %g"` into radius then height but only accepts
   a return of 1, so the documented two-number form always fails, and one number leaves `height`
   uninitialised. The read order (radius, height) is also the reverse of the doc (`:851`).
2. **Fixed.** `ts/tsShapeConstruct.cpp:905`: `setNodeParent` doesn't check for cycles; making a node its own parent
   or a child of its descendant makes `TSShape::getNodeWorldTransform` (`ts/tsShape.cpp:432`) loop forever.
3. **Fixed.** `ts/tsShapeConstruct.cpp:1958, 1962`: `getSequenceGroundSpeed` reads ground frame `first + 1` whenever
   `numGroundFrames > 0`, so a sequence with one ground frame reads the next sequence's frame or past
   the array. `:1963` subtracts the two quaternions component-wise (`r2 -= r1`), which isn't a rotation
   difference, so the returned rotation is meaningless.
4. **Fixed.** `ts/tsShapeEdit.cpp:1920` vs `ts/tsShapeConstruct.cpp:2223` and `ts/tsShapeEdit.cpp:1914`: `addTrigger`
   stores `pos = keyframe / (numKeyframes-1)`, but `getTrigger` and the insertion sort convert back with
   `pos * numKeyframes`; a trigger on the last keyframe is reported by `getTrigger` as frame `numKeyframes`
   (out of range), and other frames can round differently than `removeTrigger` (`:1977`, which uses
   `numKeyframes-1`).
5. **Fixed.** `T3D/player.cpp:3491` with `T3D/shapeBase.cpp:1795`: `updatePos` → `updateContainer` has already set
   `mLiquidType` to the empty default when no water overlaps, so `PlayerData::onLeaveLiquid` always gets
   type "".
6. **Fixed.** `T3D/shapeBase.cpp:2080-2087` with `:5520`: `ShapeBase::getNodeTransform` returns without writing
   `outMat` if the shape or shape instance is missing; the script method's `MatrixF mat` is not
   initialised (`MatrixF(bool identity=false)`), so it returns garbage. `getNodeVector`/`getNodePoint`
   (`:2108, :2116`) inherit this.
7. `T3D/item.cpp:532-539`: `Item::applyImpulse` replaces the item's velocity with `vec / mass` instead of
   adding to it (Player adds, `T3D/player.cpp:6292-6310`).
8. `T3D/rigidShape.h`: RigidShape (and so every Vehicle) overrides `getVelocity` and `applyImpulse` but not
   `setVelocity`, so `ShapeBase::setVelocity` on a vehicle hits the empty `ShapeBase::setVelocity`
   (`T3D/shapeBase.cpp:2329`) and silently does nothing while returning true.

### Doc mistakes in the engine
- **Fixed.** `T3D/shapeBase.cpp:114-115`: `ShapeBaseData::onDamage` lists `@param obj` twice; delta is described as
  "damage received" but is negative for repairs (called from `:1452` during repair).
- **Fixed.** `T3D/shapeBase.cpp:5518`: `getNodeTransform` says "@return the node position"; it returns the full
  transform. The `@param` lines of getNodeTransform/Vector/Point (`:5517, 5528, 5540`) are "node/bone name"
  rather than `nodeName`.
- **Fixed.** `T3D/shapeBase.cpp:4893`: `setWhiteOut` says level is 0-1; `setWhiteOut` clamps to 0-1.5 (`:2311`).
- **Fixed.** `ts/tsShapeConstruct.cpp:931`: `getNodeChildName` says the range is 0 - getNodeChildName()-1; should be
  getNodeChildCount().
- **Fixed.** `ts/tsShapeConstruct.cpp:1715, 1719`: `setDetailLevelSize` documents its first argument as an index,
  but it is passed to `TSShape::setDetailSize(oldSize, newSize)` (`ts/tsShapeEdit.cpp:1229`) and the shape
  editor passes a size (`shapeEditorActions.ed.tscript:830`).
- **Fixed.** `ts/tsMeshFit.cpp:843`: `addPrimitive` says a mesh name without a detail size gets 2; `TSShape::addMesh`
  uses 999 (`ts/tsShapeEdit.cpp:969`).
- **Fixed.** `T3D/player.cpp:270`: `PlayerData::onEnterLiquid` coverage is described as a percentage; it is a 0-1
  fraction (`environment/waterBlock.cpp:705`, `environment/waterPlane.cpp:925`).
- **Fixed.** `T3D/turret/aiTurretShape.cpp:1347`: `getTarget` says "the target's current target"; it is the turret's.
- **Fixed.** `T3D/item.cpp:1191, 1216`: `isStatic`/`isRotating` examples call them on `%itemData` (a datablock);
  they are Item methods.

## Found while fixing the doc mistakes

### Bugs

- **Fixed.** `T3D/Scene.cpp`: `Scene::getObjectsByClass` doesn't pass `checkSubscenes` on when it recurses into child scenes. The script method also leaked its result list, and its return buffer had no room for the separating spaces, so long lists were cut short.
- **Fixed.** `console/torquescript/compiledEval.cpp` `OP_ADD_OBJECT`: when `new` fails (register or datablock preload), the object is deleted but the interpreter still points at it, so a later `Name.field` read on a missing object read freed memory. Reproduce: `new VehicleData(TV) { controlMap = "x"; };` (preload fails without a shape), then `echo(TV.controlMap);`.
- `T3D/assets/ShapeAsset.cpp`: the field `constuctorFileName` is misspelled; renaming it would break saved assets, so it needs a compatibility alias.
- `environment/waterObject.cpp`: the `foamOpacity` shader constant handle is fetched but never set, so the field does nothing.
- `afx/ce/afxZodiac.cpp`: `interiorIgnoreOpaque` and `interiorIgnoreTransparent` are read by no zodiac renderer.
- `afx/afxCamera.cpp`: `setThirdPersonAngle`'s parameter is named `distance` but is an angle in degrees.
- `util/settings.cpp`: `beginGroup`'s second parameter is named `includeDefaults` but clears the group stack first.

### Doc mistakes

- `T3D/AI/AIController.cpp`: `isStopped` has the same "is the player moving?" doc as `isInAir`.
- `sfx/sfxSystem.h:90-98`: the comment on the SFX bitrate and frequency prefs repeats the mistake fixed in `sfxDevice.cpp`.
- `persistence/taml/taml_ScriptBinding.h:269`: `TamlRead` says the format "Can be set to 'binary'" and leaves out 'json'.
- `T3D/assets/SoundAsset.cpp`: the `useHardware` field doc has the same problem as the one fixed in `sfxDescription.cpp`.
