# Open engine bugs whose fix changes behaviour

Each of these is a clear bug, but fixing it changes how existing levels, effects or game content look, sound or play. They are listed in `engine-findings.md` too. Pick which ones to fix.

1. `T3D/projectile.cpp`: activateSeq/maintainSeq never looked up — *Projectile activate/maintain animations would start playing*
2. `T3D/trigger.cpp`: mTripped set even when tripIf is false (TripOnce used up by a failed condition) — *TripOnce triggers with tripIf that never fired could start firing*
3. `T3D/trigger.cpp`: TripOnce/TrippedBy/tripIf not networked — *Client-side triggers would start honouring these fields*
4. `ts/assimp/assimpShapeLoader.cpp`: ConvertToLeftHanded always forces FlipUVs/FlipWindingOrder; invertNormals maps to FixInfacingNormals — *Re-imported shapes would change UVs/winding/normals*
5. `gui/core/guiCanvas.cpp`: cursorNudge applies the last axis twice (and sends an empty event) — *Gamepad cursor speed on one axis would halve*
6. `gui/controls/guiMLTextCtrl.cpp`: typeout sound: -1 plays every char; positive rate inverted — *Typeout sounds would play once / on different characters*
7. `gui/core/guiTypes.cpp`: borderColorSEL/ERR not initialised from defaults nor copied from GuiDefaultProfile — *GUI borders in SEL/ERR states would change colour*
8. `afx/xm/afxXM_WaveColor.cpp`: OP_ADD returns 0 instead of break; add-mode wave color xmods never created — *Effects using add (default) wave colour would start animating*
9. `afx/xm/afxXM_WaveColor.cpp`: pulse rand*2 clamps half the picks to +var — *Colour pulse variation distribution changes*
10. `afx/xm/afxXM_WaveBase.cpp`: copy ctors: speed_vari = other.speed; local_axis forced true — *Substituted wave xmods would get different speed variance/axis*
11. `afx/xm/afxXM_WaveBase.cpp`: static last_was_pulsed never reset; riders re-pulse every frame — *Wave rider randomisation changes*
12. `afx/xm/afxXM_WaveBase.cpp`: delay applied twice to weight; first pulse longer by delay — *Wave effect timing changes*
13. `afx/xm/afxXM_Oscillate.cpp`: position oscillation lerps with t in [-1,1] — *Position oscillation range changes*
14. `afx/xm/afxXM_VelocityOffset.cpp`: fixed-weight variants give offsetFactor^2 length — *Offset distance changes*
15. `afx/xm/afxXM_RandomRot.cpp`: default theta_max 360 outside 0-180 validator — *Default random rotation range would change*
16. `gui/controls/guiPopUpCtrl.cpp`: _setBitmaps: plain value overwrites the _n/_d element set by setBitmap — *Popups would start using the _n bitmap variant*
17. `T3D/AI/AICover.cpp`: findCover marks cover occupied even when path fails — *AI cover allocation changes (point freed for others)*
18. `T3D/aiPlayer.cpp`: AIPlayer::findCover same occupied-on-failure bug — *AI cover allocation changes*
19. `navigation/navPath.cpp`: NavPath allow* flags never copied into mFilter — *Path searches would start respecting allow flags*
20. `T3D/AI/AIController.cpp`: AIControllerData allow*/areaCosts only applied in unpackData (not on dedicated server) — *Server pathfinding would change*
21. `gui/containers/guiContainer.cpp`: anchorControl returns early so anchorTop/Bottom/Left/Right never work — *GUI layouts would change on resize*
22. `gui/containers/guiRolloutCtrl.cpp`: expanded=0 undone when children are added — *Rollouts declared collapsed would start collapsed*
23. `afx/afxMagicMissile.cpp`: projectileShape never assigned from the asset — *Magic missiles would start drawing their shape*
24. `afx/afxMagicMissile.cpp`: followTerrainHeight/AdjustRate registered TypeRangedS32 over F32 — *Script values would start taking effect*
25. `T3D/aiClient.cpp`: yaw short-way test dead; pitch uses absolute coords; LOS uses move destination — *AIClient aiming/LOS behaviour changes*
26. `T3D/SubScene.cpp`: onLoadCommand never executed — *SubScene load commands would start running*
27. `T3D/assets/LevelAsset.cpp`: getDecalsPath fallback missing '/' — *Levels relying on the fallback would start loading (and saving) decals at a different path*
28. `gui/controls/guiSliderCtrl.cpp`: fill bar uses raw value not position in range — *Slider fill bars with range != 0..1 would look different*
29. `gui/buttons/guiIconButtonCtrl.cpp`: no TextLocTop branch — *Buttons with textLocation Top would start showing text*
30. `afx/forces/afxXM_Force.cpp`: update_dt packed only when negative — *Clients would use the server's updateDT*
31. `afx/forces/afxXM_Force.cpp`: velocity added without step time — *Force displacement changes*
32. `T3D/aiPlayer.cpp / T3D/AI/AICover.cpp`: cover score (size+1)/NumSizes integer division — *Cover scoring changes*
33. `renderInstance/renderImposterMgr.cpp`: multi-pass imposter materials draw only first pass — *Imposter rendering changes*
34. `T3D/fx/lightning.cpp`: numThunders always 0 — *Thunder sounds would start playing*
35. `T3D/fx/splash.cpp`: delayMS/delayVariance and height never used — *Splash timing/height fields would take effect*
36. `T3D/fx/splash.cpp`: splash sound only plays if explosion set — *Splash sounds would start playing*
37. `T3D/fx/particleEmitter.cpp (+afxParticleEmitter.cpp)`: particle angle/angleVariance never applied — *Particles would start rotated*
38. `afx/util/afxParticlePool_T3D.cpp`: emitters with one fade flag dropped — *Those particles would start drawing*
39. `afx/util/afxParticlePool_T3D.cpp`: min_d starts at 0 — *Pool depth fade range changes*
40. `forest/forestWindEmitter.cpp`: turbulenceFrequency has no effect — *Wind turbulence timing changes*
41. `forest/forestWindMgr.cpp`: disabled global wind emitter still drives particle wind — *Particle wind would stop for disabled emitters*
42. `renderInstance/renderTerrainMgr.cpp`: shadow pass iterator exhausted after first pass — *Terrain shadows with multi-pass override materials change*
43. `T3D/AI/AIController.cpp`: steering speed cut precedence bug — *Vehicle AI speed changes*
44. `sfx/sfxEnvironment.cpp`: reflectionsPan/lateReverbPan not networked — *Client reverb panning would change*
45. `sfx/sfxSystem.cpp`: provider name table order wrong (XAudio/DirectSound swapped) — *Which audio backend people get changes*
46. `sfx/sfxSource.cpp`: fade overlap midpoint precedence bug — *Fade timings change*
47. `Templates/BaseGame/game/core/sfx/scripts/audioEnvironments.tscript`: 3-value pans set only element 0 — *Reverb pans would change*
48. `T3D/assets/SoundAsset.cpp`: fadeOutEase not copied (also mSourceGroup twice, mParameters not copied) — *Sound fade-out easing/parameters would change*
49. `T3D/assets/SoundAsset.cpp`: fadeTimeIn/Out validator clamps -1 to 0 — *Saved -1 values would mean 'track fade' again*
50. `afx/afxEffectVector.cpp (+afxEffectWrapper.cpp 441,513)`: inheritGroupTiming never used; timing flags packed in 2 bits — *AFX effect timing changes*
51. `afx/afxEffectWrapper.cpp (+afxEffectGroup.cpp)`: lifetime validator clamps -1 (infinite) — *Infinite lifetimes would become settable/change*
52. `afx/afxEffectWrapper.cpp`: orient/aim constraints use position constraint's history time — *Effect orientation history changes*
53. `afx/ea/afxEA_Projectile.cpp`: impacted never set true; isDone never true — *Projectile effects would end earlier*
54. `afx/afxResidueMgr.cpp`: zodiac residue vrange uses vrange_dn twice — *Residue zodiac vertical range changes*
55. `afx/ea/afxEA_Model.cpp`: model leaked and stays in scene when residues disabled — *Those models would disappear*
56. `afx/ea/afxEA_SpotLight_T3D.cpp`: light gets unclamped range — *Spotlights with range < 0.05 change*
57. `T3D/lightDescription.cpp`: brightness only applied with animation — *Projectile light brightness changes*
58. `T3D/spotLight.cpp`: angle validator clamps to 90 — *Wide spot cones would widen*
59. `T3D/lighting/reflectionProbe.cpp`: sphere probe scale lags radius by one set — *Probe sizes in levels change*
60. `environment/waterObject.cpp`: foamOpacity never used — *Water foam would change*
61. `afx/ce/afxParticleEmitter.cpp`: path mult ignored for transform paths — *Particle path speeds change*
62. `afx/xm/afxXM_PathConform.cpp`: delay scaled twice by time factor — *Path effect timing changes*
63. `afx/ui/afxStatusBar.cpp`: setProgress ignored; fillColor alpha forced to 1 — *Status bar display changes*
64. `gui/core/guiScriptNotifyControl.h`: childResized/onMessage don't override (wrong param type) — *onChildResized callbacks would start firing*
65. `gui/shiny/guiAudioCtrl.cpp`: playIf false stops ticking for good — *Sounds could start replaying when condition returns*
66. `environment/timeOfDay.cpp`: animate can't wrap past midnight — *Time-of-day animations change*
67. `environment/timeOfDay.cpp`: azimuthOverride degrees assigned to radians member — *Sun azimuth in levels changes*
68. `T3D/convexShape.cpp`: per-face zRot parsed but not networked/used — *ConvexShape UVs would rotate*
69. `materials/processedShaderMaterial.cpp`: mNormalMapAtlas array tested instead of element — *Materials with cellLayout change*
70. `lighting/advanced/hlsl/deferredShadingFeaturesHLSL.cpp (+GLSL)`: invertRoughness applied after ORMConfig.b written — *Material roughness changes*
71. `gfx/sim/cubemapData.cpp`: updateFaces passes a format as mip count and forces R16G16B16A16F — *Dynamic cubemaps change*
72. `gfx/gl/gfxGLEnumTranslate.cpp`: Mirror addressing maps to GL_REPEAT — *Mirrored textures change on GL*
73. `gfx/D3D11/gfxD3D11StateBlock.cpp`: filter None becomes anisotropic; MaxLOD not limited — *D3D11 sampling changes*
74. `afx/afxMagicSpell.cpp, afxSelectron.cpp, afxEffectron.cpp`: stage durations/loops validators block -1 infinite — *Infinite stages/loops become possible; clamped values change*
75. `afx/afxSelectron.cpp`: select/deselect durations and repeats never read — *Selectron timing changes*
76. `T3D/fx/fxShapeReplicator.h`: replicated static Parent typedef is SceneObject — *setTransform/physics/class membership change*
77. `T3D/fx/fxFoliageReplicator.cpp`: foliage placed twice on first render — *Foliage count/placement changes*
78. `T3D/fx/fxFoliageReplicator.cpp`: culling box flat at top — *Foliage culling changes*
79. `T3D/fx/groundCover.cpp`: normal components used as Euler angles; rot degrees not converted — *Ground cover shape orientation changes*
80. `T3D/rigidShape.cpp`: Wake sound never played — *Wake sounds would start playing*
81. `T3D/vehicles/wheeledVehicle.cpp`: WheelImpactSound never played — *Wheel impact sounds would start playing*
82. `ts/assimp/assimpShapeLoader.cpp`: animTiming overwritten by auto-detect — *Imported animation timing changes*
83. `T3D/item.cpp`: applyImpulse replaces velocity — *Item physics changes*
84. `T3D/rigidShape.h`: setVelocity not overridden for RigidShape/Vehicle — *setVelocity on vehicles would start working*
85. `T3D/fps/guiClockHud.cpp`: countdown fires onSignificantTimeReached at once when it starts above significantTime; unpausing a countdown resumes counting up; getTime ignores pause — *moved from A: changes runtime/editor behaviour*
86. `gui/worldEditor/terrainEditor.cpp`: autoMaterialLayer: AUTOPAINT_UNDO #define + #ifndef means no undo and no setDirty — *moved from A: the define may be intentional*
87. `forest/editor/forestBrushTool.cpp`: slope = mRadToDeg(dot) converts a sine to 'degrees' (editor brush slope limits) — *moved from A: changes runtime/editor behaviour*
88. `T3D/proximityMine.cpp`: trigger loop keeps going after triggering (sound/callback can repeat in one tick); onTriggered gets sql.mList[0] — *moved from A: changes runtime/editor behaviour*
89. `afx/afxMagicMissile.cpp`: afxMagicMissile followTerrain* fields not packed to clients — *moved from A: remote missiles would start following terrain*
