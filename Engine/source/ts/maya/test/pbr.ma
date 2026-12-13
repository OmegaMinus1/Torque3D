//Maya ASCII 2020 scene
//Name: pbr.ma
//Written by hand for the Torque3D .ma loader test: three quads, each with a PBR material wired a different way.
//  panelMat (aiStandardSurface): base colour, a tangent-space normal map through bump2d, roughness and metalness
//    from two channels of one packed file, and an emission map; the normal map's path names a .tga that only
//    exists as a .png
//  Hero_Skin_mtrl (lambert): only a base colour, on a Windows path on another machine, as models often arrive;
//    a height bump (not a normal map) and a transparency map. Its other maps are found beside the base colour.
//  stingrayMat (StingrayPBS): colour, normal and AO maps
requires maya "2020";
requires "mtoa" "4.0.0";
currentUnit -l centimeter -a degree -t film;
fileInfo "application" "maya";
createNode transform -n "panel";
	setAttr ".t" -type "double3" -150 0 0 ;
createNode mesh -n "panelShape" -p "panel";
	setAttr -k off ".v";
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 4 ".uvst[0].uvsp[0:3]" -type "float2" 0 0 1 0 1 1 0 1;
	setAttr -s 4 ".vt[0:3]"  -50 0 50 50 0 50 50 0 -50 -50 0 -50;
	setAttr -s 4 ".ed[0:3]"  0 1 0 1 2 0 2 3 0 3 0 0;
	setAttr -s 1 -ch 4 ".fc[0]" -type "polyFaces"
		f 4 0 1 2 3
		mu 0 4 0 1 2 3;
createNode transform -n "skin";
createNode mesh -n "skinShape" -p "skin";
	setAttr -k off ".v";
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 4 ".uvst[0].uvsp[0:3]" -type "float2" 0 0 1 0 1 1 0 1;
	setAttr -s 4 ".vt[0:3]"  -50 0 50 50 0 50 50 0 -50 -50 0 -50;
	setAttr -s 4 ".ed[0:3]"  0 1 0 1 2 0 2 3 0 3 0 0;
	setAttr -s 1 -ch 4 ".fc[0]" -type "polyFaces"
		f 4 0 1 2 3
		mu 0 4 0 1 2 3;
createNode transform -n "stingray";
	setAttr ".t" -type "double3" 150 0 0 ;
createNode mesh -n "stingrayShape" -p "stingray";
	setAttr -k off ".v";
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 4 ".uvst[0].uvsp[0:3]" -type "float2" 0 0 1 0 1 1 0 1;
	setAttr -s 4 ".vt[0:3]"  -50 0 50 50 0 50 50 0 -50 -50 0 -50;
	setAttr -s 4 ".ed[0:3]"  0 1 0 1 2 0 2 3 0 3 0 0;
	setAttr -s 1 -ch 4 ".fc[0]" -type "polyFaces"
		f 4 0 1 2 3
		mu 0 4 0 1 2 3;
createNode aiStandardSurface -n "panelMat";
createNode shadingEngine -n "panelMatSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
createNode file -n "panelColor";
	setAttr ".ftn" -type "string" "panel_albedo.png";
	setAttr ".cs" -type "string" "sRGB";
createNode file -n "panelNormalFile";
	setAttr ".ftn" -type "string" "sourceimages/panel_normal.tga";
	setAttr ".cs" -type "string" "Raw";
createNode bump2d -n "panelBump";
	setAttr ".bi" 1;
	setAttr ".vc1" -type "float3" 0 0.000003 0 ;
createNode file -n "panelPacked";
	setAttr ".ftn" -type "string" "C:/art/panel_orm.png";
	setAttr ".cs" -type "string" "Raw";
createNode file -n "panelGlow";
	setAttr ".ftn" -type "string" "panel_emissive.png";
createNode lambert -n "Hero_Skin_mtrl";
createNode shadingEngine -n "Hero_Skin_mtrlSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
createNode file -n "skinColor";
	setAttr ".ftn" -type "string" "D:\\Work\\Clients\\Hero\\Hero_Skin_mtrl_BaceColor.png";
	setAttr ".cs" -type "string" "sRGB";
createNode file -n "skinHeight";
	setAttr ".ftn" -type "string" "D:\\Work\\Clients\\Hero\\Hero_Skin_height.png";
createNode bump2d -n "skinBump";
	setAttr ".bd" 0.2;
createNode file -n "skinCutout";
	setAttr ".ail" yes;
	setAttr ".ftn" -type "string" "D:\\Work\\Clients\\Hero\\Hero_Skin_mtrl_Opacity.png";
createNode StingrayPBS -n "stingrayMat";
	setAttr ".use_color_map" 1;
	setAttr ".use_normal_map" 1;
	setAttr ".use_ao_map" 1;
createNode shadingEngine -n "stingrayMatSG";
	setAttr ".ihi" 0;
	setAttr ".ro" yes;
createNode file -n "stingrayColor";
	setAttr ".ftn" -type "string" "stingray/crate_color.png";
createNode file -n "stingrayNormal";
	setAttr ".ftn" -type "string" "stingray/crate_normal.png";
createNode file -n "stingrayAO";
	setAttr ".ftn" -type "string" "stingray/crate_ao.png";
createNode place2dTexture -n "place2dTexture1";
connectAttr "place2dTexture1.o" "panelColor.uv";
connectAttr "panelColor.oc" "panelMat.base_color";
connectAttr "panelNormalFile.oa" "panelBump.bv";
connectAttr "panelBump.o" "panelMat.n";
connectAttr "panelPacked.ocg" "panelMat.specular_roughness";
connectAttr "panelPacked.ocb" "panelMat.metalness";
connectAttr "panelGlow.oc" "panelMat.emission_color";
connectAttr "panelMat.out" "panelMatSG.ss";
connectAttr "panelShape.iog" "panelMatSG.dsm" -na;
connectAttr "skinColor.oc" "Hero_Skin_mtrl.c";
connectAttr "skinHeight.oa" "skinBump.bv";
connectAttr "skinBump.o" "Hero_Skin_mtrl.n";
connectAttr "skinCutout.ot" "Hero_Skin_mtrl.it";
connectAttr "Hero_Skin_mtrl.oc" "Hero_Skin_mtrlSG.ss";
connectAttr "skinShape.iog" "Hero_Skin_mtrlSG.dsm" -na;
connectAttr "stingrayColor.oc" "stingrayMat.TEX_color_map";
connectAttr "stingrayNormal.oc" "stingrayMat.TEX_normal_map";
connectAttr "stingrayAO.oc" "stingrayMat.TEX_ao_map";
connectAttr "stingrayMat.oc" "stingrayMatSG.ss";
connectAttr "stingrayShape.iog" "stingrayMatSG.dsm" -na;
// End of pbr.ma
