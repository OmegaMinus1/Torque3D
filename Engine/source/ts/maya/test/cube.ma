//Maya ASCII 2020 scene
//Name: cube.ma
//Written by hand for the Torque3D .ma loader test: a unit cube with UVs, two materials (one textured) and hard edges
requires maya "2020";
currentUnit -l centimeter -a degree -t film;
fileInfo "application" "maya";
createNode transform -s -n "persp";
	setAttr ".v" no;
	setAttr ".t" -type "double3" 28 21 28 ;
	setAttr ".r" -type "double3" -27.9 45 0 ;
createNode camera -s -n "perspShape" -p "persp";
	setAttr -k off ".v" no;
	setAttr ".fl" 34.999999999999993;
createNode transform -n "crate";
	setAttr ".t" -type "double3" 0 50 0 ;
	setAttr ".r" -type "double3" 0 45 0 ;
	setAttr ".s" -type "double3" 100 100 100 ;
createNode mesh -n "crateShape" -p "crate";
	setAttr -k off ".v";
	setAttr -s 2 ".iog[0].og";
	setAttr ".vir" yes;
	setAttr ".vif" yes;
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 14 ".uvst[0].uvsp[0:13]" -type "float2" 0.375 0 0.625 0 0.375 0.25
		 0.625 0.25 0.375 0.5 0.625 0.5 0.375 0.75 0.625 0.75 0.375 1 0.625 1 0.875 0 0.875
		 0.25 0.125 0 0.125 0.25;
	setAttr ".cuvs" -type "string" "map1";
	setAttr -s 8 ".vt[0:7]"  -0.5 -0.5 0.5 0.5 -0.5 0.5 -0.5 0.5 0.5 0.5 0.5 0.5
		 -0.5 0.5 -0.5 0.5 0.5 -0.5 -0.5 -0.5 -0.5 0.5 -0.5 -0.5;
	setAttr -s 12 ".ed[0:11]"  0 1 0 2 3 0 4 5 0 6 7 0 0 2 0 1 3 0 2 4 0 3 5 0
		 4 6 0 5 7 0 6 0 0 7 1 0;
	setAttr -s 6 -ch 24 ".fc[0:5]" -type "polyFaces"
		f 4 0 5 -2 -5
		mu 0 4 0 1 3 2
		f 4 1 7 -3 -7
		mu 0 4 2 3 5 4
		f 4 2 9 -4 -9
		mu 0 4 4 5 7 6
		f 4 3 11 -1 -11
		mu 0 4 6 7 9 8
		f 4 -12 -10 -8 -6
		mu 0 4 1 10 11 3
		f 4 10 4 6 8
		mu 0 4 12 0 2 13;
	setAttr ".cd" -type "dataPolyComponent" Index_Data Edge 0 ;
createNode lambert -n "crateMat";
	setAttr ".c" -type "float3" 0.80000001 0.5 0.2 ;
createNode shadingEngine -n "crateMatSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
createNode file -n "crateFile";
	setAttr ".ftn" -type "string" "C:/projects/crate/sourceimages/crate_diffuse.png";
createNode blinn -n "trimMat";
	setAttr ".c" -type "float3" 0.1 0.2 0.7 ;
createNode shadingEngine -n "trimMatSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
createNode groupId -n "groupId1";
	setAttr ".ihi" 0;
createNode groupParts -n "groupParts1";
	setAttr ".ihi" 0;
	setAttr ".ic" -type "componentList" 1 "f[0:4]";
createNode groupId -n "groupId2";
	setAttr ".ihi" 0;
createNode groupParts -n "groupParts2";
	setAttr ".ihi" 0;
	setAttr ".ic" -type "componentList" 1 "f[5]";
createNode script -n "sceneConfigurationScriptNode";
	setAttr ".b" -type "string" "playbackOptions -min 1 -max 120 -ast 1 -aet 200 ";
	setAttr ".st" 6;
select -ne :time1;
	setAttr ".o" 1;
connectAttr "crateFile.oc" "crateMat.c";
connectAttr "crateMat.oc" "crateMatSG.ss";
connectAttr "trimMat.oc" "trimMatSG.ss";
connectAttr "groupId1.id" "crateShape.iog.og[0].gid";
connectAttr "crateMatSG.mwc" "crateShape.iog.og[0].gco";
connectAttr "groupId2.id" "crateShape.iog.og[1].gid";
connectAttr "trimMatSG.mwc" "crateShape.iog.og[1].gco";
connectAttr "groupId1.id" "groupParts1.gi";
connectAttr "groupId2.id" "groupParts2.gi";
connectAttr "groupParts1.og" "groupParts2.ig";
connectAttr "crateShape.iog.og[0]" "crateMatSG.dsm" -na;
connectAttr "crateShape.iog.og[1]" "trimMatSG.dsm" -na;
connectAttr "groupId1.msg" "crateMatSG.gn" -na;
connectAttr "groupId2.msg" "trimMatSG.gn" -na;
// End of cube.ma
