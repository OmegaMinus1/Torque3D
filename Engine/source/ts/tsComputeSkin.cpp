//-----------------------------------------------------------------------------
// Copyright (c) Torque3D contributors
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

#include "platform/platform.h"
#include "ts/tsComputeSkin.h"

#include "ts/tsMesh.h"
#include "ts/tsDualQuat.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxAccelStructure.h"
#include "materials/shaderData.h"
#include "console/console.h"
#include "console/simBase.h"
#include "core/util/tDictionary.h"
#include "platform/profiler.h"

bool TSComputeSkin::smEnabled = true;
U32 TSComputeSkin::smDispatches = 0;

namespace
{
   /// A mesh's rest pose and influences, as skinC.hlsl's skinInput takes them.
   struct Input
   {
      GFXStorageBufferRef buffer;
      U32 headerOffset = 0;
      U32 influenceOffset = 0;
      U32 vertCount = 0;
   };

   /// How dispatches reach their buffers on this device.
   enum Mode
   {
      ModeNone,      ///< no compute skinning
      ModeAddress,   ///< by device address (skinC.hlsl)
      ModeBuffer,    ///< bound by slot (skinBufC.hlsl; D3D11)
   };

   Mode getMode()
   {
      if (!GFXDevice::devicePresent())
         return ModeNone;
      if (GFX->supportsCompute() && GFX->getRayTracingCaps().bufferDeviceAddress)
         return ModeAddress;
      if (GFX->supportsBufferCompute())
         return ModeBuffer;
      return ModeNone;
   }

   S32 sActive = -1;
   bool sShaderFailed = false;
   /// ModeBuffer: this dispatch's bones and morphed rest pose, rewritten for every dispatch.
   GFXStorageBufferRef sBones;
   GFXStorageBufferRef sRest;
   bool sHooked = false;
   GFXShaderRef sShader;
   GFXShaderConstBufferRef sConsts;
   Map<TSMesh*, Input> sInputs;
   U32 sFrame = 1;
   U32 sWriteFrame = 0;

   void onMeshDestroyed(TSMesh* mesh)
   {
      sInputs.erase(mesh);
   }

   bool onDeviceEvent(GFXDevice::GFXDeviceEventType type)
   {
      if (type == GFXDevice::deStartOfFrame)
         sFrame++;
      else if (type == GFXDevice::deDestroy)
         TSComputeSkin::clear();
      return true;
   }

   void hook()
   {
      if (sHooked)
         return;
      sHooked = true;
      TSMesh::getDestroySignal().notify(&onMeshDestroyed);
      GFXDevice::getDeviceEventSignal().notify(&onDeviceEvent);
   }

   Point2I addressConst(U64 address)
   {
      return Point2I((S32)(U32)address, (S32)(U32)(address >> 32));
   }

   /// The mesh's input, built the first time.
   const Input* getInput(TSSkinMesh* mesh)
   {
      Map<TSMesh*, Input>::Iterator found = sInputs.find(mesh);
      if (found != sInputs.end())
         return found->value.buffer ? &found->value : NULL;

      found = sInputs.insert(mesh, Input());
      Input& input = found->value;
      const TSSkinMesh::BatchData& batch = mesh->batchData;
      const U32 vertCount = batch.initialVerts.size();
      if (!batch.initialized || !vertCount || batch.initialNorms.size() != vertCount)
         return NULL;

      Vector<U32> header;
      header.setSize(vertCount * 2);
      dMemset(header.address(), 0, header.memSize());
      Vector<U32> influences;
      const S32 boneCount = batch.nodeIndex.size();
      for (U32 i = 0; i < batch.vertexBatchOperations.size(); i++)
      {
         const TSSkinMesh::BatchData::BatchedVertex& bv = batch.vertexBatchOperations[i];
         if (bv.vertexIndex < 0 || (U32)bv.vertexIndex >= vertCount)
            continue;
         header[bv.vertexIndex * 2] = influences.size() / 2;
         U32 count = 0;
         for (S32 t = 0; t < bv.transformCount; t++)
         {
            const TSSkinMesh::BatchData::TransformOp& op = bv.transform[t];
            if (op.transformIndex < 0 || op.transformIndex >= boneCount)
               continue;
            influences.push_back((U32)op.transformIndex);
            U32 w;
            dMemcpy(&w, &op.weight, sizeof(w));
            influences.push_back(w);
            count++;
         }
         header[bv.vertexIndex * 2 + 1] = count;
      }

      // 48 bytes a vertex: position, normal, tangent and its w, uv.
      input.headerOffset = vertCount * 48;
      input.influenceOffset = input.headerOffset + header.memSize();
      Vector<U8> data;
      data.setSize(input.influenceOffset + getMax(influences.memSize(), (dsize_t)8));
      dMemset(data.address(), 0, data.size());
      const bool hasVertexData = mesh->mVertexData.isReady() && mesh->mVertexData.size() >= (S32)vertCount;
      for (U32 v = 0; v < vertCount; v++)
      {
         const Point3F& p = batch.initialVerts[v];
         const Point3F& n = batch.initialNorms[v];
         const Point4F t = hasVertexData ? mesh->mVertexData.getBase(v).tangent()
                           : (v < mesh->mTangents.size() ? mesh->mTangents[v] : Point4F(0, 0, 0, 0));
         const Point2F uv = hasVertexData ? mesh->mVertexData.getBase(v).tvert()
                            : (v < mesh->mTverts.size() ? mesh->mTverts[v] : Point2F(0, 0));
         const F32 values[12] = { p.x, p.y, p.z, n.x, n.y, n.z, t.x, t.y, t.z, t.w, uv.x, uv.y };
         dMemcpy(data.address() + v * 48, values, sizeof(values));
      }
      dMemcpy(data.address() + input.headerOffset, header.address(), header.memSize());
      if (!influences.empty())
         dMemcpy(data.address() + input.influenceOffset, influences.address(), influences.memSize());
      input.buffer = getMode() == ModeBuffer ? GFX->createComputeInput(data.address(), data.size(), false)
                                             : GFX->createStorageBuffer(data.address(), data.size());
      input.vertCount = vertCount;
      return input.buffer ? &input : NULL;
   }
}

bool TSComputeSkin::isActive()
{
   if (sActive < 0)
   {
      if (!GFXDevice::devicePresent())
         return false;
      const Mode mode = getMode();
      sActive = smEnabled && mode != ModeNone ? 1 : 0;
      // Bound by slot, the shader is compiled here: if it can't be, shapes keep hardware skinning (their
      // materials are compiled for whatever this decides).
      if (sActive && mode == ModeBuffer && !initShader())
         sActive = 0;
      if (sActive)
         Con::printf("TSComputeSkin - shape instances skin in a compute shader ($pref::TS::computeSkinning)%s",
                     mode == ModeBuffer ? ", DirectCompute with bound buffers" : "");
   }
   return sActive > 0;
}

bool TSComputeSkin::usesAddresses()
{
   return isActive() && getMode() == ModeAddress;
}

bool TSComputeSkin::initShader()
{
   if (sShader)
      return true;
   if (sShaderFailed || !GFXDevice::devicePresent())
      return false;
   sShaderFailed = true;
   const Mode mode = getMode();
   if (mode == ModeNone)
      return false;
   if (mode == ModeBuffer)
   {
      // Not a ShaderData: those build compute shaders only where supportsCompute(), and this one is for
      // devices without it.
      const String file = String(Con::getVariable("$Core::CommonShaderPath", "core/rendering/shaders")) + "/skinBufC.hlsl";
      GFXShader* shader = GFX->createShader();
      shader->setShaderStageFile(GFXShaderStage::COMPUTE_SHADER, file);
      const Vector<GFXShaderMacro> macros;
      const Vector<String> samplers;
      sShader = shader;
      if (!shader->init(0.0f, macros, samplers) || !shader->isComputeShader())
      {
         Con::errorf("TSComputeSkin - %s didn't compile as a compute shader; meshes skin on the CPU", file.c_str());
         sShader = NULL;
         return false;
      }
      sConsts = sShader->allocConstBuffer();
      sShaderFailed = false;
      hook();
      return true;
   }
   ShaderData* data = NULL;
   if (Sim::findObject("SkinComputeShader", data))
      sShader = data->getShader();
   if (!sShader || !sShader->isComputeShader())
   {
      Con::errorf("TSComputeSkin - SkinComputeShader didn't compile as a compute shader; meshes skin on the CPU");
      sShader = NULL;
      return false;
   }
   sConsts = sShader->allocConstBuffer();
   sShaderFailed = false;
   hook();
   return true;
}

void TSComputeSkin::clear()
{
   sInputs.clear();
   sBones = NULL;
   sRest = NULL;
   sConsts = NULL;
   sShader = NULL;
   sShaderFailed = false;
}

void TSComputeSkin::getBones(TSSkinMesh* mesh, const Vector<MatrixF>& nodeTransforms, Vector<MatrixF>& outBones)
{
   const TSSkinMesh::BatchData& batch = mesh->batchData;
   outBones.setSize(batch.nodeIndex.size());
   for (U32 b = 0; b < outBones.size(); b++)
   {
      const S32 node = batch.nodeIndex[b];
      if (node < 0 || node >= nodeTransforms.size())
         outBones[b] = batch.initialTransforms[b];
      else
         outBones[b].mul(nodeTransforms[node], batch.initialTransforms[b]);
   }
}

bool TSComputeSkin::dispatch(TSSkinMesh* mesh, const Vector<MatrixF>& bones, const Vector<Point3F>* restVerts,
                             const Vector<Point3F>* restNorms, const Output& out)
{
   PROFILE_SCOPE(TSComputeSkin_dispatch);
   // Bound by slot there is only the drawing output, in a vertex buffer.
   const bool bound = getMode() == ModeBuffer;
   if (bound ? (!out.rasterBuffer || out.rt) : (!out.raster && !out.rt))
      return false;
   if (!initShader())
      return false;
   const Input* input = getInput(mesh);
   if (!input)
      return false;
   const U32 vertCount = input->vertCount;

   // This frame's bones: the rows of each matrix, or dual quaternions packed as the vertex shaders take them.
   static Vector<F32> boneData;
   boneData.setSize(getMax(bones.size(), 1) * 12);
   dMemset(boneData.address(), 0, boneData.memSize());
   const bool dualQuat = mesh->usesDualQuatSkinning();
   for (U32 b = 0; b < bones.size(); b++)
   {
      MatrixF m = bones[b];
      if (dualQuat)
      {
         TSDualQuat dq;
         dq.set(bones[b]);
         dq.pack(m);
      }
      dMemcpy(boneData.address() + b * 12, (const F32*)m, 12 * sizeof(F32));
   }

   // The morphed rest pose, if there is one: position and normal a vertex.
   static Vector<F32> rest;
   const bool hasRest = restVerts && restNorms && restVerts->size() == vertCount && restNorms->size() == vertCount;
   if (hasRest)
   {
      rest.setSize(vertCount * 6);
      for (U32 v = 0; v < vertCount; v++)
      {
         const Point3F& p = (*restVerts)[v];
         const Point3F& n = (*restNorms)[v];
         F32* r = rest.address() + v * 6;
         r[0] = p.x; r[1] = p.y; r[2] = p.z; r[3] = n.x; r[4] = n.y; r[5] = n.z;
      }
   }

   if (bound)
   {
      // skinBufC.hlsl: one bones buffer and one rest pose buffer, rewritten for each dispatch (the device
      // keeps each dispatch's copy), grown as meshes need.
      const auto fill = [](GFXStorageBufferRef& buffer, const Vector<F32>& values) -> bool
      {
         const U32 size = values.memSize();
         if (!buffer || buffer->getSize() < size)
         {
            buffer = GFX->createComputeInput(NULL, getMax(getNextPow2(size), 4096u), true);
            if (!buffer)
               return false;
         }
         return GFX->updateComputeInput(buffer, values.address(), size);
      };
      if (!fill(sBones, boneData) || (hasRest && !fill(sRest, rest)))
         return false;

      GFX->setShader(sShader);
      sConsts->setSafe(sShader->getShaderConstHandle("$skinLayout"),
                       Point4I(vertCount, input->headerOffset, input->influenceOffset, out.rasterOffset));
      sConsts->setSafe(sShader->getShaderConstHandle("$skinDualQuat"), dualQuat ? 1 : 0);
      sConsts->setSafe(sShader->getShaderConstHandle("$skinHasRest"), hasRest ? 1 : 0);
      sConsts->setSafe(sShader->getShaderConstHandle("$skinRasterStride"), (S32)out.rasterStride);
      GFX->setShaderConstBuffer(sConsts);
      GFX->setComputeInput(0, input->buffer);
      GFX->setComputeInput(1, sBones);
      GFX->setComputeInput(2, hasRest ? sRest.getPointer() : NULL);
      GFX->setComputeOutput(0, out.rasterBuffer);
      GFX->dispatch((vertCount + 63) / 64, 1, 1);
      smDispatches++;
      return true;
   }

   const U64 boneAddress = GFX->allocFrameStorage(boneData.address(), boneData.memSize());
   if (!boneAddress)
      return false;

   U64 restAddress = 0;
   if (hasRest)
   {
      restAddress = GFX->allocFrameStorage(rest.address(), rest.memSize());
      if (!restAddress)
         return false;
   }

   // Work submitted before (last frame's draws and rays) reads what this frame's dispatches rewrite. Within
   // a frame a mesh is skinned once, before it is drawn.
   if (sWriteFrame != sFrame)
   {
      GFX->storageBufferWriteBarrier();
      sWriteFrame = sFrame;
   }

   GFX->setShader(sShader);
   sConsts->setSafe(sShader->getShaderConstHandle("$skinInput"), addressConst(input->buffer->getAddress()));
   sConsts->setSafe(sShader->getShaderConstHandle("$skinRest"), addressConst(restAddress));
   sConsts->setSafe(sShader->getShaderConstHandle("$skinBones"), addressConst(boneAddress));
   sConsts->setSafe(sShader->getShaderConstHandle("$skinOutput"), addressConst(out.rt));
   sConsts->setSafe(sShader->getShaderConstHandle("$skinLayout"),
                    Point4I(vertCount, input->headerOffset, input->influenceOffset, out.rtAttrOffset));
   sConsts->setSafe(sShader->getShaderConstHandle("$skinDualQuat"), dualQuat ? 1 : 0);
   sConsts->setSafe(sShader->getShaderConstHandle("$skinRaster"), addressConst(out.raster));
   sConsts->setSafe(sShader->getShaderConstHandle("$skinRasterStride"), (S32)out.rasterStride);
   GFX->setShaderConstBuffer(sConsts);
   GFX->dispatch((vertCount + 63) / 64, 1, 1);
   // for the draws, the structure builds and the rays that read it
   GFX->storageBufferBarrier();
   smDispatches++;
   return true;
}
