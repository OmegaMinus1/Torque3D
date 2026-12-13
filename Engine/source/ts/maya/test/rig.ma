//Maya ASCII 2020 scene
//Name: rig.ma
//Written by hand for the Torque3D .ma loader test: a quad skinned to a joint chain that a control rig drives.
//  hip has its own values. knee's translate and rotate come from constraints (nodes the reader doesn't run), so
//  the file stores no values for them, only knee's bind pose (.bps). ankle is on the skinCluster but carries no
//  weight, so the mesh should not keep it.
requires maya "2020";
currentUnit -l centimeter -a degree -t film;
fileInfo "application" "maya";
createNode joint -n "hip";
	setAttr ".t" -type "double3" 0 100 0 ;
	setAttr ".bps" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 100 0 1;
createNode joint -n "knee" -p "hip";
	setAttr ".bps" -type "matrix" 0 1 0 0 -1 0 0 0 0 0 1 0 10 50 0 1;
createNode joint -n "ankle" -p "knee";
	setAttr ".t" -type "double3" -50 0 0 ;
	setAttr ".bps" -type "matrix" 0 1 0 0 -1 0 0 0 0 0 1 0 10 0 0 1;
createNode transform -n "ctrl";
	setAttr ".t" -type "double3" 10 50 0 ;
createNode pointConstraint -n "knee_pointConstraint1" -p "knee";
createNode orientConstraint -n "knee_orientConstraint1" -p "knee";
createNode transform -n "leg";
createNode mesh -n "legShape" -p "leg";
	setAttr -k off ".v";
	setAttr ".io" yes;
createNode mesh -n "legShapeDeformed" -p "leg";
	setAttr -k off ".v";
createNode mesh -n "legShapeOrig" -p "leg";
	setAttr -k off ".v";
	setAttr ".io" yes;
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 4 ".uvst[0].uvsp[0:3]" -type "float2" 0 0 1 0 1 1 0 1;
	setAttr -s 4 ".vt[0:3]"  0 40 0 20 40 0 20 60 0 0 60 0;
	setAttr -s 4 ".ed[0:3]"  0 1 0 1 2 0 2 3 0 3 0 0;
	setAttr -s 1 -ch 4 ".fc[0]" -type "polyFaces"
		f 4 0 1 2 3
		mu 0 4 0 1 2 3;
createNode skinCluster -n "skinCluster1";
	setAttr -s 4 ".wl";
	setAttr ".wl[0:3].w"
		1 0 1
		1 0 1
		2 0 0.5 1 0.5
		2 0 0.5 1 0.5;
	setAttr -s 3 ".pm";
	setAttr ".pm[0]" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 -100 0 1;
	setAttr ".pm[1]" -type "matrix" 0 -1 0 0 1 0 0 0 0 0 1 0 -50 10 0 1;
	setAttr ".pm[2]" -type "matrix" 0 -1 0 0 1 0 0 0 0 0 1 0 0 10 0 1;
	setAttr ".gm" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1;
	setAttr -s 3 ".ma";
	setAttr -s 3 ".dpf[0:2]"  4 4 4;
createNode lambert -n "legMat";
createNode shadingEngine -n "legMatSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
connectAttr "ctrl.t" "knee_pointConstraint1.tg[0].tt";
connectAttr "knee_pointConstraint1.ctx" "knee.tx";
connectAttr "knee_pointConstraint1.cty" "knee.ty";
connectAttr "knee_pointConstraint1.ctz" "knee.tz";
connectAttr "knee_orientConstraint1.crx" "knee.rx";
connectAttr "knee_orientConstraint1.cry" "knee.ry";
connectAttr "knee_orientConstraint1.crz" "knee.rz";
connectAttr "hip.wm" "skinCluster1.ma[0]";
connectAttr "knee.wm" "skinCluster1.ma[1]";
connectAttr "ankle.wm" "skinCluster1.ma[2]";
connectAttr "legShapeOrig.w" "skinCluster1.ip[0].ig";
connectAttr "skinCluster1.og[0]" "legShapeDeformed.i";
connectAttr "legMat.oc" "legMatSG.ss";
connectAttr "legShapeDeformed.iog" "legMatSG.dsm" -na;
// End of rig.ma
