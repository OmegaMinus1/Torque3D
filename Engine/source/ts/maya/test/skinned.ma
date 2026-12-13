//Maya ASCII 2020 scene
//Name: skinned.ma
//Written by hand for the Torque3D .ma loader test: a two-segment column skinned to two joints, one blend shape,
//and a short animation (joint1 rises, joint2 bends and returns, the blend shape weight goes 0 -> 1)
requires maya "2020";
currentUnit -l centimeter -a degree -t film;
fileInfo "application" "maya";
createNode transform -s -n "persp";
	setAttr ".v" no;
	setAttr ".t" -type "double3" 300 200 300 ;
createNode camera -s -n "perspShape" -p "persp";
	setAttr -k off ".v" no;
createNode joint -n "joint1";
	setAttr ".uoc" 1;
	setAttr ".t" -type "double3" 0 0 0 ;
	setAttr ".jo" -type "double3" 0 0 0 ;
	setAttr ".bps" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1;
	setAttr ".radi" 2;
createNode joint -n "joint2" -p "joint1";
	setAttr ".t" -type "double3" 0 50 0 ;
	setAttr ".jo" -type "double3" 0 0 0 ;
	setAttr ".bps" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 50 0 1;
	setAttr ".radi" 2;
createNode transform -n "column";
	setAttr -l on ".tx";
	setAttr -l on ".ty";
	setAttr -l on ".tz";
createNode mesh -n "columnShape" -p "column";
	setAttr -k off ".v";
	setAttr -s 4 ".iog[0].og";
	setAttr ".vir" yes;
	setAttr ".vif" yes;
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr ".cuvs" -type "string" "map1";
createNode mesh -n "columnShapeOrig" -p "column";
	setAttr -k off ".v";
	setAttr ".io" yes;
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 12 ".uvst[0].uvsp[0:11]" -type "float2" 0 0 0.25 0 0.5 0 0.75 0
		 0 0.5 0.25 0.5 0.5 0.5 0.75 0.5 0 1 0.25 1 0.5 1 0.75 1;
	setAttr ".cuvs" -type "string" "map1";
	setAttr -s 12 ".vt[0:11]"  -10 0 10 10 0 10 10 0 -10 -10 0 -10
		 -10 50 10 10 50 10 10 50 -10 -10 50 -10
		 -10 100 10 10 100 10 10 100 -10 -10 100 -10;
	setAttr -s 20 ".ed[0:19]"  0 1 1 1 2 1 2 3 1 3 0 1
		 4 5 1 5 6 1 6 7 1 7 4 1
		 8 9 1 9 10 1 10 11 1 11 8 1
		 0 4 1 1 5 1 2 6 1 3 7 1
		 4 8 1 5 9 1 6 10 1 7 11 1;
	setAttr -s 10 -ch 40 ".fc[0:9]" -type "polyFaces"
		f 4 0 13 -5 -13
		mu 0 4 0 1 5 4
		f 4 1 14 -6 -14
		mu 0 4 1 2 6 5
		f 4 2 15 -7 -15
		mu 0 4 2 3 7 6
		f 4 3 12 -8 -16
		mu 0 4 3 0 4 7
		f 4 4 17 -9 -17
		mu 0 4 4 5 9 8
		f 4 5 18 -10 -18
		mu 0 4 5 6 10 9
		f 4 6 19 -11 -19
		mu 0 4 6 7 11 10
		f 4 7 16 -12 -20
		mu 0 4 7 4 8 11
		f 4 -4 -3 -2 -1
		mu 0 4 0 3 2 1
		f 4 8 9 10 11
		mu 0 4 8 9 10 11;
createNode skinCluster -n "skinCluster1";
	setAttr -s 12 ".wl";
	setAttr ".wl[0:11].w"
		1 0 1
		1 0 1
		1 0 1
		1 0 1
		2 0 0.5 1 0.5
		2 0 0.5 1 0.5
		2 0 0.5 1 0.5
		2 0 0.5 1 0.5
		1 1 1
		1 1 1
		1 1 1
		1 1 1;
	setAttr -s 2 ".pm";
	setAttr ".pm[0]" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1;
	setAttr ".pm[1]" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 -50 0 1;
	setAttr ".gm" -type "matrix" 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1;
	setAttr -s 2 ".ma";
	setAttr -s 2 ".dpf[0:1]"  4 4;
	setAttr -s 2 ".lw";
	setAttr -s 2 ".lw";
	setAttr ".mmi" yes;
	setAttr ".mi" 4;
	setAttr ".ucm" yes;
createNode blendShape -n "blendShape1";
	addAttr -ci true -h true -sn "aal" -ln "attributeAliasList" -dt "attributeAlias";
	setAttr ".w[0]"  0;
	setAttr ".it[0].itg[0].iti[6000].ipt" -type "pointArray" 4 -5 0 5 1 5 0 5 1 5 0 -5 1 -5
		 0 -5 1 ;
	setAttr ".it[0].itg[0].iti[6000].ict" -type "componentList" 1 "vtx[4:7]";
	setAttr ".aal" -type "attributeAlias" {"bulge","weight[0]"} ;
createNode lambert -n "columnMat";
	setAttr ".c" -type "float3" 0.3 0.6 0.3 ;
createNode shadingEngine -n "columnMatSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
createNode animCurveTA -n "joint2_rotateZ";
	setAttr ".tan" 18;
	setAttr ".wgt" no;
	setAttr -s 3 ".ktv[0:2]"  1 0 12 45 24 0;
createNode animCurveTL -n "joint1_translateY";
	setAttr ".tan" 2;
	setAttr ".wgt" no;
	setAttr -s 2 ".ktv[0:1]"  1 0 24 20;
createNode animCurveTU -n "blendShape1_bulge";
	setAttr ".tan" 18;
	setAttr ".wgt" no;
	setAttr -s 2 ".ktv[0:1]"  1 0 24 1;
createNode script -n "sceneConfigurationScriptNode";
	setAttr ".b" -type "string" "playbackOptions -min 1 -max 24 -ast 1 -aet 48 ";
	setAttr ".st" 6;
select -ne :time1;
	setAttr ".o" 1;
connectAttr "joint1.s" "joint2.is";
connectAttr "joint2_rotateZ.o" "joint2.rz";
connectAttr "joint1_translateY.o" "joint1.ty";
connectAttr "blendShape1_bulge.o" "blendShape1.w[0]";
connectAttr "skinCluster1.og[0]" "columnShape.i";
connectAttr "joint1.wm" "skinCluster1.ma[0]";
connectAttr "joint2.wm" "skinCluster1.ma[1]";
connectAttr "joint1.liw" "skinCluster1.lw[0]";
connectAttr "joint2.liw" "skinCluster1.lw[1]";
connectAttr "blendShape1.og[0]" "skinCluster1.ip[0].ig";
connectAttr "columnShapeOrig.w" "blendShape1.ip[0].ig";
connectAttr "columnMat.oc" "columnMatSG.ss";
connectAttr "columnShape.iog" "columnMatSG.dsm" -na;
// End of skinned.ma
