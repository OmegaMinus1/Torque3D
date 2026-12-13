//Maya ASCII 2020 scene
//Name: face.ma
//Written by hand for the Torque3D .ma loader test: a face rig's controls drive blend shape weights through set
//driven keys, as facial rigs do. A quad (the "face") has four targets:
//  smile: from the slider attribute faceCtrl.smile (added with addAttr, set to 0.5), keys 0 -> 0, 1 -> 1
//  raise: from browCtrl.ty, keys 0 -> 0, 2 -> 1; browCtrl.ty is keyed over time 0 at frame 1, 2 at frame 25
//  mix:   a blendWeighted sum of two driven curves, smile (weight 1) and browCtrl.ty / 2 (weight 0.5)
//  turn:  from faceCtrl.rz (45 degrees) through a unitConversion to radians, keys 0 -> 0, pi/2 -> 1
requires maya "2020";
currentUnit -l centimeter -a degree -t film;
fileInfo "application" "maya";
createNode transform -n "face";
createNode mesh -n "faceShape" -p "face";
	setAttr -k off ".v";
createNode mesh -n "faceShapeOrig" -p "face";
	setAttr -k off ".v";
	setAttr ".io" yes;
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 4 ".uvst[0].uvsp[0:3]" -type "float2" 0 0 1 0 1 1 0 1;
	setAttr -s 4 ".vt[0:3]"  -10 0 0 10 0 0 10 20 0 -10 20 0;
	setAttr -s 4 ".ed[0:3]"  0 1 0 1 2 0 2 3 0 3 0 0;
	setAttr -s 1 -ch 4 ".fc[0]" -type "polyFaces"
		f 4 0 1 2 3
		mu 0 4 0 1 2 3;
createNode transform -n "faceCtrl";
	addAttr -ci true -k true -sn "smile" -ln "smile" -min 0 -max 1 -at "double";
	addAttr -ci true -k true -sn "frown" -ln "frown" -min 0 -max 1 -dv 0.25 -at "double";
	setAttr ".rz" 45;
	setAttr -k on ".smile" 0.5;
createNode transform -n "browCtrl";
createNode blendShape -n "faceBS";
	addAttr -ci true -h true -sn "aal" -ln "attributeAliasList" -dt "attributeAlias";
	setAttr -s 4 ".w[0:3]"  0 0 0 0;
	setAttr ".it[0].itg[0].iti[6000].ipt" -type "pointArray" 1 0 2 0 1 ;
	setAttr ".it[0].itg[0].iti[6000].ict" -type "componentList" 1 "vtx[0]";
	setAttr ".it[0].itg[1].iti[6000].ipt" -type "pointArray" 1 0 3 0 1 ;
	setAttr ".it[0].itg[1].iti[6000].ict" -type "componentList" 1 "vtx[1]";
	setAttr ".it[0].itg[2].iti[6000].ipt" -type "pointArray" 1 0 0 4 1 ;
	setAttr ".it[0].itg[2].iti[6000].ict" -type "componentList" 1 "vtx[2]";
	setAttr ".it[0].itg[3].iti[6000].ipt" -type "pointArray" 1 5 0 0 1 ;
	setAttr ".it[0].itg[3].iti[6000].ict" -type "componentList" 1 "vtx[3]";
	setAttr ".aal" -type "attributeAlias" {"smile","weight[0]","raise","weight[1]","mix","weight[2]","turn","weight[3]"} ;
createNode animCurveUU -n "faceBS_smile";
	setAttr ".tan" 2;
	setAttr -s 2 ".ktv[0:1]"  0 0 1 1;
createNode animCurveUU -n "faceBS_raise";
	setAttr ".tan" 2;
	setAttr -s 2 ".ktv[0:1]"  0 0 2 1;
createNode animCurveUU -n "mix_fromSmile";
	setAttr ".tan" 2;
	setAttr -s 2 ".ktv[0:1]"  0 0 1 1;
createNode animCurveUU -n "mix_fromBrow";
	setAttr ".tan" 2;
	setAttr -s 2 ".ktv[0:1]"  0 0 2 1;
createNode blendWeighted -n "mix_sum";
	setAttr -s 2 ".i";
	setAttr -s 2 ".w[0:1]"  1 0.5;
createNode unitConversion -n "turn_toRadians";
	setAttr ".cf" 0.017453292519943295;
createNode animCurveUU -n "faceBS_turn";
	setAttr ".tan" 2;
	setAttr -s 2 ".ktv[0:1]"  0 0 1.5707963267948966 1;
createNode animCurveTL -n "browCtrl_translateY";
	setAttr ".tan" 2;
	setAttr -s 2 ".ktv[0:1]"  1 0 25 2;
createNode lambert -n "faceMat";
createNode shadingEngine -n "faceMatSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
createNode script -n "sceneConfigurationScriptNode";
	setAttr ".b" -type "string" "playbackOptions -min 1 -max 25 -ast 1 -aet 25 ";
	setAttr ".st" 6;
connectAttr "faceCtrl.smile" "faceBS_smile.i";
connectAttr "faceBS_smile.o" "faceBS.w[0]";
connectAttr "browCtrl_translateY.o" "browCtrl.ty";
connectAttr "browCtrl.ty" "faceBS_raise.i";
connectAttr "faceBS_raise.o" "faceBS.w[1]";
connectAttr "faceCtrl.smile" "mix_fromSmile.i";
connectAttr "browCtrl.translateY" "mix_fromBrow.i";
connectAttr "mix_fromSmile.o" "mix_sum.i[0]";
connectAttr "mix_fromBrow.o" "mix_sum.i[1]";
connectAttr "mix_sum.o" "faceBS.w[2]";
connectAttr "faceCtrl.rz" "turn_toRadians.i";
connectAttr "turn_toRadians.o" "faceBS_turn.i";
connectAttr "faceBS_turn.o" "faceBS.w[3]";
connectAttr "faceShapeOrig.w" "faceBS.ip[0].ig";
connectAttr "faceBS.og[0]" "faceShape.i";
connectAttr "faceMat.oc" "faceMatSG.ss";
connectAttr "faceShape.iog" "faceMatSG.dsm" -na;
// End of face.ma
